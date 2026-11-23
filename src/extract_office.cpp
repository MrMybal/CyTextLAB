#include "extract_detail.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>

namespace cytextlab {
namespace {

using namespace extraction;

// ---------------------------------------------------------------------------------------------------------------
// ZIP archive reader: central directory, stored and DEFLATE entries, ZIP64 sizes.

constexpr std::uint64_t max_archive_expansion = 256ULL * 1024 * 1024;
// DEFLATE cannot compress better than about 1:1032; a larger declared ratio is a forged size.
constexpr std::uint64_t max_deflate_ratio = 1100;

std::uint32_t crc32(std::string_view data) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            auto c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? 0xEDB88320U ^ (c >> 1) : c >> 1;
            }
            values[i] = c;
        }
        return values;
    }();
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const auto byte : data) {
        crc = table[(crc ^ static_cast<unsigned char>(byte)) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFU;
}

class Zip {
public:
    explicit Zip(std::string_view data) : data_(data) {
        if (data.starts_with("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1")) {
            throw std::invalid_argument(
                "The file is an OLE compound document (encrypted Office file or legacy .doc), which is not supported");
        }
        if (data.size() < 22) {
            throw std::invalid_argument("Not a ZIP archive");
        }
        std::size_t eocd = std::string_view::npos;
        const auto lowest = data.size() > 22 + 65535 ? data.size() - 22 - 65535 : 0;
        for (auto i = data.size() - 22 + 1; i-- > lowest;) {
            if (data.substr(i, 4) == "PK\x05\x06") {
                eocd = i;
                break;
            }
        }
        if (eocd == std::string_view::npos) {
            throw std::invalid_argument("Not a ZIP archive (no central directory)");
        }
        std::uint64_t count = u16(eocd + 10);
        std::uint64_t directory_size = u32(eocd + 12);
        std::uint64_t directory_offset = u32(eocd + 16);
        if (count == 0xFFFF || directory_offset == 0xFFFFFFFF || directory_size == 0xFFFFFFFF) {
            if (eocd < 20 || data.substr(eocd - 20, 4) != "PK\x06\x07") {
                throw std::invalid_argument("Damaged ZIP64 archive");
            }
            const auto record = u64(eocd - 20 + 8);
            if (record + 56 > data.size() || data.substr(static_cast<std::size_t>(record), 4) != "PK\x06\x06") {
                throw std::invalid_argument("Damaged ZIP64 archive");
            }
            const auto at = static_cast<std::size_t>(record);
            count = u64(at + 32);
            directory_size = u64(at + 40);
            directory_offset = u64(at + 48);
        }
        if (directory_offset > data.size() || directory_size > data.size() - directory_offset) {
            throw std::invalid_argument("Damaged ZIP archive (central directory out of range)");
        }
        auto cursor = static_cast<std::size_t>(directory_offset);
        const auto end = cursor + static_cast<std::size_t>(directory_size);
        count = std::min<std::uint64_t>(count, 200000);
        for (std::uint64_t i = 0; i < count; ++i) {
            if (cursor + 46 > end || data.substr(cursor, 4) != "PK\x01\x02") {
                throw std::invalid_argument("Damaged ZIP archive (bad central directory entry)");
            }
            Entry entry;
            entry.flags = u16(cursor + 8);
            entry.method = u16(cursor + 10);
            entry.crc = u32(cursor + 16);
            entry.compressed = u32(cursor + 20);
            entry.size = u32(cursor + 24);
            const std::size_t name_length = u16(cursor + 28);
            const std::size_t extra_length = u16(cursor + 30);
            const std::size_t comment_length = u16(cursor + 32);
            entry.offset = u32(cursor + 42);
            if (cursor + 46 + name_length + extra_length + comment_length > end) {
                throw std::invalid_argument("Damaged ZIP archive (bad central directory entry)");
            }
            entry.name = std::string(data.substr(cursor + 46, name_length));
            // ZIP64 extended information: the 0xFFFFFFFF fields, in order.
            for (auto extra = cursor + 46 + name_length; extra + 4 <= cursor + 46 + name_length + extra_length;) {
                const auto id = u16(extra);
                const std::size_t size = u16(extra + 2);
                if (extra + 4 + size > cursor + 46 + name_length + extra_length) {
                    break;
                }
                if (id == 1) {
                    auto field = extra + 4;
                    const auto take = [&](std::uint64_t& value) {
                        if (value == 0xFFFFFFFF && field + 8 <= extra + 4 + size) {
                            value = u64(field);
                            field += 8;
                        }
                    };
                    take(entry.size);
                    take(entry.compressed);
                    take(entry.offset);
                }
                extra += 4 + size;
            }
            cursor += 46 + name_length + extra_length + comment_length;
            std::replace(entry.name.begin(), entry.name.end(), '\\', '/');
            auto key = lower_ascii(entry.name);
            while (key.starts_with("/")) {
                key.erase(0, 1);
            }
            if (key.find("../") != std::string::npos || key.starts_with("..") || key.find(':') != std::string::npos) {
                warnings.push_back("The archive contains a suspicious entry name: " + sanitize_utf8(entry.name) + ".");
                continue;
            }
            if (std::any_of(entries_.begin(), entries_.end(), [&](const Entry& other) { return other.key == key; })) {
                warnings.push_back("The archive contains several entries named " + sanitize_utf8(entry.name) +
                                   "; the first one was read.");
                continue;
            }
            entry.key = std::move(key);
            entries_.push_back(std::move(entry));
        }
    }

    // Part names are case-insensitive in Office packages.
    [[nodiscard]] bool contains(std::string_view name) const { return find(name) != nullptr; }

    [[nodiscard]] std::vector<std::string> names() const {
        std::vector<std::string> result;
        for (const auto& entry : entries_) {
            result.push_back(entry.key);
        }
        return result;
    }

    std::optional<std::string> read(std::string_view name) {
        const auto* entry = find(name);
        if (!entry) {
            return std::nullopt;
        }
        if (entry->flags & 1) {
            throw std::invalid_argument("Encrypted ZIP entries are not supported");
        }
        if (entry->offset > data_.size() - std::min<std::size_t>(30, data_.size()) ||
            data_.substr(static_cast<std::size_t>(entry->offset), 4) != "PK\x03\x04") {
            throw std::invalid_argument("Damaged ZIP archive (bad local header for " + sanitize_utf8(entry->name) + ")");
        }
        const auto local = static_cast<std::size_t>(entry->offset);
        const auto start = local + 30 + u16(local + 26) + u16(local + 28);
        if (start > data_.size() || entry->compressed > data_.size() - start) {
            throw std::invalid_argument("Damaged ZIP archive (" + sanitize_utf8(entry->name) + " is truncated)");
        }
        if (entry->size > budget_) {
            throw std::invalid_argument("The archive expands beyond the size limit (possible ZIP bomb)");
        }
        const auto raw = data_.substr(start, static_cast<std::size_t>(entry->compressed));
        std::string content;
        if (entry->method == 0) {
            content = std::string(raw.substr(0, static_cast<std::size_t>(std::min(entry->size, entry->compressed))));
        } else if (entry->method == 8) {
            if (entry->size > entry->compressed * max_deflate_ratio + 4096) {
                throw std::invalid_argument("The archive declares an impossible compression ratio (possible ZIP bomb)");
            }
            bool complete = false;
            content = inflate(raw, false, static_cast<std::size_t>(entry->size), complete);
            if (!complete || content.size() != entry->size) {
                warnings.push_back("The archive entry " + sanitize_utf8(entry->name) +
                                   " is damaged; only part of it could be read.");
            }
        } else {
            throw std::invalid_argument("Unsupported ZIP compression method " + std::to_string(entry->method));
        }
        if (content.size() == entry->size && crc32(content) != entry->crc) {
            warnings.push_back("The archive entry " + sanitize_utf8(entry->name) + " fails its CRC check.");
        }
        budget_ -= std::min<std::uint64_t>(budget_, content.size());
        return content;
    }

    std::vector<std::string> warnings;

private:
    struct Entry {
        std::string name;
        std::string key;
        std::uint16_t flags{};
        std::uint16_t method{};
        std::uint32_t crc{};
        std::uint64_t compressed{};
        std::uint64_t size{};
        std::uint64_t offset{};
    };

    [[nodiscard]] const Entry* find(std::string_view name) const {
        const auto key = lower_ascii(name);
        for (const auto& entry : entries_) {
            if (entry.key == key) {
                return &entry;
            }
        }
        return nullptr;
    }
    [[nodiscard]] std::uint16_t u16(std::size_t at) const {
        if (at + 2 > data_.size()) {
            throw std::invalid_argument("Damaged ZIP archive");
        }
        return static_cast<std::uint16_t>(static_cast<unsigned char>(data_[at]) |
                                          (static_cast<unsigned char>(data_[at + 1]) << 8));
    }
    [[nodiscard]] std::uint32_t u32(std::size_t at) const {
        return static_cast<std::uint32_t>(u16(at)) | (static_cast<std::uint32_t>(u16(at + 2)) << 16);
    }
    [[nodiscard]] std::uint64_t u64(std::size_t at) const {
        return static_cast<std::uint64_t>(u32(at)) | (static_cast<std::uint64_t>(u32(at + 4)) << 32);
    }

    std::string_view data_;
    std::vector<Entry> entries_;
    std::uint64_t budget_ = max_archive_expansion;
};

// ---------------------------------------------------------------------------------------------------------------
// Minimal namespace-aware XML pull reader. No DTD processing, so no entity expansion attacks.

std::string xml_to_utf8(std::string_view bytes) {
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        return sanitize_utf8(bytes.substr(3));
    }
    if (bytes.starts_with("\xFF\xFE") || bytes.starts_with("\xFE\xFF")) {
        return convert_charset(bytes.substr(2), bytes[0] == '\xFF' ? "UTF-16LE" : "UTF-16BE").value_or("");
    }
    if (bytes.starts_with("<?xml")) {
        const auto end = bytes.find("?>");
        const auto declaration = lower_ascii(bytes.substr(0, end == std::string_view::npos ? 0 : end));
        if (const auto at = declaration.find("encoding"); at != std::string::npos) {
            const auto quote = declaration.find_first_of("\"'", at);
            if (quote != std::string::npos) {
                const auto close = declaration.find(declaration[quote], quote + 1);
                const auto name = declaration.substr(quote + 1, close == std::string::npos ? 0 : close - quote - 1);
                if (!name.empty() && name != "utf-8" && name != "utf8") {
                    if (auto converted = convert_charset(bytes, name)) {
                        return std::move(*converted);
                    }
                }
            }
        }
    }
    return sanitize_utf8(bytes);
}

class XmlReader {
public:
    enum class Kind { start, end, text };

    explicit XmlReader(std::string_view xml) : xml_(xml) { scopes_.push_back({}); }

    bool next() {
        if (pending_end_) {
            pending_end_ = false;
            kind_ = Kind::end;
            pop();
            return true;
        }
        while (pos_ < xml_.size()) {
            if (xml_[pos_] != '<') {
                auto end = xml_.find('<', pos_);
                if (end == std::string_view::npos) {
                    end = xml_.size();
                }
                text_ = decode_entities(xml_.substr(pos_, end - pos_), false);
                pos_ = end;
                kind_ = Kind::text;
                return true;
            }
            const auto rest = xml_.substr(pos_);
            if (rest.starts_with("<!--")) {
                skip_past("-->");
                continue;
            }
            if (rest.starts_with("<![CDATA[")) {
                const auto end = xml_.find("]]>", pos_ + 9);
                const auto stop = end == std::string_view::npos ? xml_.size() : end;
                text_ = std::string(xml_.substr(pos_ + 9, stop - pos_ - 9));
                pos_ = end == std::string_view::npos ? xml_.size() : end + 3;
                kind_ = Kind::text;
                return true;
            }
            if (rest.starts_with("<?")) {
                skip_past("?>");
                continue;
            }
            if (rest.starts_with("<!")) {
                int brackets = 0;
                for (++pos_; pos_ < xml_.size(); ++pos_) {
                    if (xml_[pos_] == '[') {
                        ++brackets;
                    } else if (xml_[pos_] == ']') {
                        --brackets;
                    } else if (xml_[pos_] == '>' && brackets <= 0) {
                        ++pos_;
                        break;
                    }
                }
                continue;
            }
            if (rest.starts_with("</")) {
                auto end = xml_.find('>', pos_);
                if (end == std::string_view::npos) {
                    end = xml_.size();
                }
                const auto qname = trim_ascii(xml_.substr(pos_ + 2, end - pos_ - 2));
                pos_ = std::min(end + 1, xml_.size());
                resolve_element(qname);
                kind_ = Kind::end;
                pop();
                return true;
            }
            return start_tag();
        }
        return false;
    }

    [[nodiscard]] Kind kind() const noexcept { return kind_; }
    [[nodiscard]] const std::string& uri() const noexcept { return uri_; }
    [[nodiscard]] const std::string& local() const noexcept { return local_; }
    [[nodiscard]] const std::string& text() const noexcept { return text_; }
    // Depth of the current element (1 for the root); for a text event, the depth of its parent.
    [[nodiscard]] std::size_t depth() const noexcept { return scopes_.size() - 1 + (kind_ == Kind::end ? 1 : 0); }
    [[nodiscard]] bool is(std::string_view uri, std::string_view local) const { return local_ == local && uri_ == uri; }

    [[nodiscard]] std::optional<std::string> attribute(std::string_view uri, std::string_view local) const {
        for (const auto& [prefix, name, value] : attributes_) {
            if (name == local && (prefix.empty() ? uri.empty() : resolve(prefix) == uri)) {
                return value;
            }
        }
        return std::nullopt;
    }

private:
    struct Scope {
        std::vector<std::pair<std::string, std::string>> namespaces;
    };
    struct Attribute {
        std::string prefix;
        std::string local;
        std::string value;
    };

    void skip_past(std::string_view marker) {
        const auto end = xml_.find(marker, pos_);
        pos_ = end == std::string_view::npos ? xml_.size() : end + marker.size();
    }

    void pop() {
        if (scopes_.size() > 1) {
            scopes_.pop_back();
        }
    }

    [[nodiscard]] std::string resolve(std::string_view prefix) const {
        if (prefix == "xml") {
            return "http://www.w3.org/XML/1998/namespace";
        }
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            for (const auto& [name, uri] : scope->namespaces) {
                if (name == prefix) {
                    return uri;
                }
            }
        }
        return {};
    }

    void resolve_element(std::string_view qname) {
        const auto colon = qname.find(':');
        const auto prefix = colon == std::string_view::npos ? std::string_view{} : qname.substr(0, colon);
        local_ = std::string(colon == std::string_view::npos ? qname : qname.substr(colon + 1));
        uri_ = resolve(prefix);
    }

    static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

    bool start_tag() {
        auto cursor = pos_ + 1;
        const auto name_begin = cursor;
        while (cursor < xml_.size() && !is_space(xml_[cursor]) && xml_[cursor] != '>' && xml_[cursor] != '/') {
            ++cursor;
        }
        const auto qname = xml_.substr(name_begin, cursor - name_begin);
        Scope scope;
        attributes_.clear();
        bool self_closing = false;
        while (cursor < xml_.size()) {
            const char c = xml_[cursor];
            if (is_space(c)) {
                ++cursor;
            } else if (c == '>') {
                ++cursor;
                break;
            } else if (c == '/') {
                self_closing = cursor + 1 < xml_.size() && xml_[cursor + 1] == '>';
                cursor += self_closing ? 2 : 1;
                if (self_closing) {
                    break;
                }
            } else {
                const auto attr_begin = cursor;
                while (cursor < xml_.size() && xml_[cursor] != '=' && !is_space(xml_[cursor]) && xml_[cursor] != '>' &&
                       xml_[cursor] != '/') {
                    ++cursor;
                }
                const auto name = xml_.substr(attr_begin, cursor - attr_begin);
                while (cursor < xml_.size() && is_space(xml_[cursor])) {
                    ++cursor;
                }
                std::string value;
                if (cursor < xml_.size() && xml_[cursor] == '=') {
                    ++cursor;
                    while (cursor < xml_.size() && is_space(xml_[cursor])) {
                        ++cursor;
                    }
                    if (cursor < xml_.size() && (xml_[cursor] == '"' || xml_[cursor] == '\'')) {
                        const auto quote = xml_[cursor];
                        const auto end = xml_.find(quote, cursor + 1);
                        const auto stop = end == std::string_view::npos ? xml_.size() : end;
                        value = decode_entities(xml_.substr(cursor + 1, stop - cursor - 1), false);
                        cursor = end == std::string_view::npos ? xml_.size() : end + 1;
                    }
                }
                if (name.empty()) {
                    ++cursor;
                    continue;
                }
                if (name == "xmlns") {
                    scope.namespaces.emplace_back("", value);
                } else if (name.starts_with("xmlns:")) {
                    scope.namespaces.emplace_back(std::string(name.substr(6)), value);
                } else {
                    const auto colon = name.find(':');
                    attributes_.push_back({std::string(colon == std::string_view::npos ? std::string_view{} : name.substr(0, colon)),
                                           std::string(colon == std::string_view::npos ? name : name.substr(colon + 1)),
                                           std::move(value)});
                }
            }
        }
        pos_ = std::min(cursor, xml_.size());
        scopes_.push_back(std::move(scope));
        resolve_element(qname);
        kind_ = Kind::start;
        pending_end_ = self_closing;
        return true;
    }

    std::string_view xml_;
    std::size_t pos_{};
    std::vector<Scope> scopes_;
    std::vector<Attribute> attributes_;
    Kind kind_{Kind::text};
    std::string uri_;
    std::string local_;
    std::string text_;
    bool pending_end_{};
};

bool truthy(const std::optional<std::string>& value) {
    return !value || (*value != "0" && *value != "false" && *value != "off");
}

std::string minutes(std::uint64_t value) { return std::to_string(value) + (value == 1 ? " minute" : " minutes"); }

void add_unique(std::vector<std::string>& values, const std::optional<std::string>& value) {
    if (value && !trim_ascii(*value).empty() &&
        std::find(values.begin(), values.end(), *value) == values.end()) {
        values.push_back(*value);
    }
}

std::string plural(std::size_t count, std::string_view one, std::string_view many) {
    return std::to_string(count) + " " + std::string(count == 1 ? one : many);
}

// Simple flat property parts (docProps/core.xml, docProps/app.xml): the text of each child of the root.
template<class Handle>
void read_properties(std::string_view xml, Handle handle) {
    XmlReader reader(xml);
    std::string name;
    std::string uri;
    std::string value;
    while (reader.next()) {
        if (reader.kind() == XmlReader::Kind::start && reader.depth() == 2) {
            name = reader.local();
            uri = reader.uri();
            value.clear();
        } else if (reader.kind() == XmlReader::Kind::text && reader.depth() == 2 && !name.empty()) {
            value += reader.text();
        } else if (reader.kind() == XmlReader::Kind::end && reader.depth() == 2 && !name.empty()) {
            handle(uri, name, value);
            name.clear();
        }
    }
}

// ---------------------------------------------------------------------------------------------------------------
// DOCX

constexpr std::string_view w_ns = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
constexpr std::string_view w_strict_ns = "http://purl.oclc.org/ooxml/wordprocessingml/main";
constexpr std::string_view mc_ns = "http://schemas.openxmlformats.org/markup-compatibility/2006";

struct WordStatistics {
    std::size_t insertions{};
    std::size_t deletions{};
    std::size_t hidden_runs{};
    std::vector<std::string> authors;
};

enum class WordPart { body, footnotes, endnotes };

void read_word_part(std::string_view xml, WordPart part, Blocks& blocks, WordStatistics& stats) {
    XmlReader reader(xml);
    std::string current;
    std::optional<std::size_t> skip_depth;
    std::size_t text_depth = 0;  // inside <w:t>
    std::size_t run_depth = 0;   // inside <w:r>
    std::size_t table_depth = 0;
    std::size_t tables = 0;
    std::size_t rows = 0;
    std::size_t paragraphs = 0;
    std::size_t note = 0;
    bool run_hidden = false;
    const auto is_w = [&] { return reader.uri() == w_ns || reader.uri() == w_strict_ns; };
    const auto locator = [&]() -> std::string {
        if (part == WordPart::footnotes) {
            return "footnote " + std::to_string(note);
        }
        if (part == WordPart::endnotes) {
            return "endnote " + std::to_string(note);
        }
        return "paragraph " + std::to_string(++paragraphs);
    };
    const auto flush = [&](std::string where) {
        if (!trim_ascii(current).empty()) {
            blocks.emplace_back(std::move(current), std::move(where));
        } else if (part == WordPart::body && where.starts_with("paragraph")) {
            --paragraphs;
        }
        current.clear();
    };
    while (reader.next()) {
        const auto depth = reader.depth();
        if (reader.kind() == XmlReader::Kind::text) {
            if (!skip_depth && text_depth > 0) {
                if (run_hidden) {
                    continue;
                }
                current += reader.text();
            }
            continue;
        }
        if (reader.kind() == XmlReader::Kind::end) {
            if (skip_depth && depth == *skip_depth) {
                skip_depth.reset();
                continue;
            }
            if (skip_depth || !is_w()) {
                continue;
            }
            const auto& name = reader.local();
            if (name == "t" && text_depth == depth) {
                text_depth = 0;
            } else if (name == "r" && run_depth == depth) {
                run_depth = 0;
                run_hidden = false;
            } else if (name == "p") {
                if (table_depth > 0) {
                    if (!current.empty() && current.back() != '\t' && current.back() != ' ') {
                        current += ' ';
                    }
                } else {
                    flush(locator());
                }
            } else if (name == "tc" && table_depth == 1) {
                while (!current.empty() && current.back() == ' ') {
                    current.pop_back();
                }
                current += '\t';
            } else if (name == "tr" && table_depth == 1) {
                while (!current.empty() && (current.back() == '\t' || current.back() == ' ')) {
                    current.pop_back();
                }
                flush("table " + std::to_string(tables) + ", row " + std::to_string(++rows));
            } else if (name == "tbl" && table_depth > 0) {
                --table_depth;
                if (table_depth == 0) {
                    flush("table " + std::to_string(tables));
                }
            }
            continue;
        }
        // Start tags.
        if (skip_depth) {
            if (is_w() && reader.local() == "vanish" && run_depth > 0 && depth == run_depth + 2 &&
                truthy(reader.attribute(reader.uri(), "val"))) {
                run_hidden = true; // <w:r><w:rPr><w:vanish/>: hidden text
                ++stats.hidden_runs;
            }
            continue;
        }
        if (reader.uri() == mc_ns && reader.local() == "Fallback") {
            skip_depth = depth;
            continue;
        }
        if (!is_w()) {
            continue;
        }
        const auto& name = reader.local();
        const auto ns = reader.uri();
        if (name.size() > 2 && name.ends_with("Pr")) { // pPr, rPr, sectPr, tblPr...: properties, no text
            skip_depth = depth;
        } else if (name == "t") {
            text_depth = depth;
        } else if (name == "r") {
            run_depth = depth;
            run_hidden = false;
        } else if (name == "del" || name == "moveFrom") {
            ++stats.deletions;
            add_unique(stats.authors, reader.attribute(ns, "author"));
            skip_depth = depth;
        } else if (name == "ins" || name == "moveTo") {
            ++stats.insertions;
            add_unique(stats.authors, reader.attribute(ns, "author"));
        } else if (name == "instrText" || name == "delText" || name == "delInstrText") {
            skip_depth = depth;
        } else if (name == "tab" && run_depth > 0) {
            current += '\t';
        } else if ((name == "br" || name == "cr") && run_depth > 0) {
            current += '\n';
        } else if (name == "noBreakHyphen") {
            append_utf8(current, 0x2011);
        } else if (name == "softHyphen") {
            append_utf8(current, 0x00AD);
        } else if (name == "tbl") {
            if (++table_depth == 1) {
                if (!current.empty()) {
                    flush(locator());
                }
                ++tables;
                rows = 0;
            }
        } else if ((name == "footnote" && part == WordPart::footnotes) ||
                   (name == "endnote" && part == WordPart::endnotes)) {
            const auto type = reader.attribute(ns, "type");
            if (type && *type != "normal") { // separator, continuationSeparator, continuationNotice
                skip_depth = depth;
            } else {
                ++note;
            }
        }
    }
    flush(part == WordPart::body ? locator() : "note");
}

// Relationship targets of a part, by relationship type suffix ("/officeDocument", "/footnotes"...).
std::vector<std::pair<std::string, std::string>> relationships(Zip& zip, const std::string& rels_name,
                                                               const std::string& base) {
    std::vector<std::pair<std::string, std::string>> result;
    const auto xml = zip.read(rels_name);
    if (!xml) {
        return result;
    }
    const auto utf8 = xml_to_utf8(*xml);
            XmlReader reader(utf8);
    while (reader.next()) {
        if (reader.kind() != XmlReader::Kind::start || reader.local() != "Relationship") {
            continue;
        }
        const auto type = reader.attribute("", "Type");
        auto target = reader.attribute("", "Target");
        const auto mode = reader.attribute("", "TargetMode");
        if (!type || !target || (mode && *mode == "External")) {
            continue;
        }
        std::string path = target->starts_with("/") ? target->substr(1) : base + *target;
        // Resolve "../" against the base directory.
        std::vector<std::string> parts;
        for (std::size_t start = 0; start <= path.size();) {
            auto slash = path.find('/', start);
            if (slash == std::string::npos) {
                slash = path.size();
            }
            const auto piece = path.substr(start, slash - start);
            if (piece == "..") {
                if (!parts.empty()) {
                    parts.pop_back();
                }
            } else if (!piece.empty() && piece != ".") {
                parts.push_back(piece);
            }
            start = slash + 1;
        }
        std::string resolved;
        for (const auto& piece : parts) {
            resolved += (resolved.empty() ? "" : "/") + piece;
        }
        const auto slash = type->rfind('/');
        result.emplace_back(slash == std::string::npos ? *type : type->substr(slash + 1), resolved);
    }
    return result;
}

std::string find_relationship(const std::vector<std::pair<std::string, std::string>>& rels, std::string_view type,
                              std::string fallback) {
    for (const auto& [kind, target] : rels) {
        if (kind == type) {
            return target;
        }
    }
    return fallback;
}

class DocxExtractor final : public TextExtractor {
public:
    std::string id() const override { return "docx"; }
    std::string version() const override { return "1"; }

    ExtractedText extract(std::string_view bytes) const override {
        Zip zip(bytes);
        const auto package = relationships(zip, "_rels/.rels", "");
        const auto main = find_relationship(package, "officeDocument", "word/document.xml");
        if (!zip.contains(main)) {
            throw std::invalid_argument("Not a DOCX file (no word/document.xml)");
        }
        const auto slash = main.rfind('/');
        const auto directory = slash == std::string::npos ? std::string{} : main.substr(0, slash + 1);
        const auto file = slash == std::string::npos ? main : main.substr(slash + 1);
        const auto document_rels = relationships(zip, directory + "_rels/" + file + ".rels", directory);

        ExtractedText result;
        result.encoding = "UTF-8";
        Blocks blocks;
        WordStatistics stats;
        read_word_part(xml_to_utf8(zip.read(main).value_or("")), WordPart::body, blocks, stats);
        for (const auto& [type, part] :
             {std::pair{std::string_view("footnotes"), WordPart::footnotes}, std::pair{std::string_view("endnotes"), WordPart::endnotes}}) {
            const auto name = find_relationship(document_rels, type, directory + std::string(type) + ".xml");
            if (auto xml = zip.read(name)) {
                read_word_part(xml_to_utf8(*xml), part, blocks, stats);
            }
        }
        assemble(result, blocks);

        // Comments: counted and attributed, not included.
        std::size_t comments = 0;
        std::vector<std::string> comment_authors;
        if (auto xml = zip.read(find_relationship(document_rels, "comments", directory + "comments.xml"))) {
            const auto utf8 = xml_to_utf8(*xml);
            XmlReader reader(utf8);
            while (reader.next()) {
                if (reader.kind() == XmlReader::Kind::start && reader.local() == "comment" &&
                    (reader.uri() == w_ns || reader.uri() == w_strict_ns)) {
                    ++comments;
                    add_unique(comment_authors, reader.attribute(reader.uri(), "author"));
                }
            }
        }

        read_core_properties(zip, package, result);
        if (auto xml = zip.read(find_relationship(package, "extended-properties", "docProps/app.xml"))) {
            read_properties(xml_to_utf8(*xml), [&](const std::string&, const std::string& name, const std::string& value) {
                static const std::array<std::pair<std::string_view, std::string_view>, 11> keys{{
                    {"Application", "application"}, {"AppVersion", "application_version"}, {"Company", "company"},
                    {"Manager", "manager"}, {"Template", "template"}, {"Pages", "pages"}, {"Words", "words"},
                    {"Characters", "characters"}, {"CharactersWithSpaces", "characters_with_spaces"},
                    {"Paragraphs", "paragraphs"}, {"Lines", "lines"}}};
                if (name == "TotalTime") {
                    const auto text = trim_ascii(value);
                    if (!text.empty() && text.find_first_not_of("0123456789") == std::string_view::npos && text.size() < 12) {
                        add_metadata(result, "total_editing_time", minutes(std::stoull(std::string(text))));
                    }
                    return;
                }
                for (const auto& [element, key] : keys) {
                    if (name == element) {
                        add_metadata(result, std::string(key), value);
                    }
                }
            });
        }
        // Each w:rsid is a distinct editing session saved into the file.
        if (auto xml = zip.read(find_relationship(document_rels, "settings", directory + "settings.xml"))) {
            const auto utf8 = xml_to_utf8(*xml);
            XmlReader reader(utf8);
            std::size_t rsids = 0;
            while (reader.next()) {
                if (reader.kind() == XmlReader::Kind::start && reader.local() == "rsid" &&
                    (reader.uri() == w_ns || reader.uri() == w_strict_ns)) {
                    ++rsids;
                }
            }
            if (rsids > 0) {
                add_metadata(result, "editing_sessions", std::to_string(rsids));
            }
        }
        for (const auto& author : stats.authors) {
            add_metadata(result, "change_author", author);
        }
        for (const auto& author : comment_authors) {
            add_metadata(result, "comment_author", author);
        }

        if (stats.insertions > 0) {
            result.warnings.push_back(plural(stats.insertions, "tracked insertion is", "tracked insertions are") +
                                      " included as accepted text.");
        }
        if (stats.deletions > 0) {
            result.warnings.push_back(plural(stats.deletions, "tracked deletion is", "tracked deletions are") +
                                      " not included.");
        }
        if (comments > 0) {
            result.warnings.push_back(plural(comments, "comment is", "comments are") + " not included.");
        }
        if (stats.hidden_runs > 0) {
            result.warnings.push_back(plural(stats.hidden_runs, "run of hidden text is", "runs of hidden text are") +
                                      " not included.");
        }
        const auto lower_directory = lower_ascii(directory);
        std::size_t embedded = 0;
        bool macros = false;
        bool headers = false;
        for (const auto& name : zip.names()) {
            embedded += name.starts_with(lower_directory + "embeddings/");
            macros = macros || name.ends_with("vbaproject.bin");
            headers = headers || ((name.find("/header") != std::string::npos || name.find("/footer") != std::string::npos) &&
                                  name.ends_with(".xml") && name.find("_rels") == std::string::npos);
        }
        if (macros) {
            result.warnings.push_back("The document contains VBA macros, which were not analyzed.");
        }
        if (embedded > 0) {
            result.warnings.push_back(plural(embedded, "embedded object was", "embedded objects were") + " not analyzed.");
        }
        if (headers) {
            result.warnings.push_back("Page headers and footers are not included.");
        }
        for (auto& warning : zip.warnings) {
            add_warning(result, std::move(warning));
        }
        return result;
    }

private:
    static void read_core_properties(Zip& zip, const std::vector<std::pair<std::string, std::string>>& package,
                                     ExtractedText& result) {
        const auto xml = zip.read(find_relationship(package, "core-properties", "docProps/core.xml"));
        if (!xml) {
            return;
        }
        static const std::array<std::pair<std::string_view, std::string_view>, 15> keys{{
            {"title", "title"}, {"subject", "subject"}, {"creator", "author"}, {"keywords", "keywords"},
            {"description", "description"}, {"lastModifiedBy", "last_modified_by"}, {"revision", "revision"},
            {"created", "created"}, {"modified", "modified"}, {"lastPrinted", "last_printed"},
            {"category", "category"}, {"contentStatus", "status"}, {"language", "language"},
            {"identifier", "identifier"}, {"version", "version"}}};
        read_properties(xml_to_utf8(*xml), [&](const std::string&, const std::string& name, const std::string& value) {
            for (const auto& [element, key] : keys) {
                if (name == element) {
                    add_metadata(result, std::string(key), value);
                }
            }
        });
    }
};

// ---------------------------------------------------------------------------------------------------------------
// ODT

constexpr std::string_view text_ns = "urn:oasis:names:tc:opendocument:xmlns:text:1.0";
constexpr std::string_view office_ns = "urn:oasis:names:tc:opendocument:xmlns:office:1.0";
constexpr std::string_view table_ns = "urn:oasis:names:tc:opendocument:xmlns:table:1.0";
constexpr std::string_view meta_ns = "urn:oasis:names:tc:opendocument:xmlns:meta:1.0";
constexpr std::string_view dc_ns = "http://purl.org/dc/elements/1.1/";
constexpr std::string_view svg_ns = "urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0";

// "PT1H30M12S" or "P1DT2H" in minutes.
std::optional<std::uint64_t> iso_duration_minutes(std::string_view value) {
    if (!value.starts_with("P")) {
        return std::nullopt;
    }
    double total = 0;
    double number = 0;
    bool digits = false;
    bool time = false;
    double fraction = 0;
    for (const auto c : value.substr(1)) {
        if (c >= '0' && c <= '9') {
            if (fraction > 0) {
                number += (c - '0') * fraction;
                fraction /= 10;
            } else {
                number = number * 10 + (c - '0');
            }
            digits = true;
            if (number > 1e12) {
                return std::nullopt;
            }
        } else if (c == '.' || c == ',') {
            fraction = 0.1;
        } else if (c == 'T') {
            time = true;
        } else if (digits) {
            const double factor = c == 'D' ? 1440 : c == 'H' ? 60 : (c == 'M' && time) ? 1 : c == 'S' ? 1.0 / 60
                                  : c == 'W' ? 10080 : -1;
            if (factor < 0) {
                return std::nullopt;
            }
            total += number * factor;
            number = 0;
            fraction = 0;
            digits = false;
        } else {
            return std::nullopt;
        }
    }
    return static_cast<std::uint64_t>(total);
}

class OdtExtractor final : public TextExtractor {
public:
    std::string id() const override { return "odt"; }
    std::string version() const override { return "1"; }

    ExtractedText extract(std::string_view bytes) const override {
        Zip zip(bytes);
        if (const auto mimetype = zip.read("mimetype")) {
            const auto type = trim_ascii(*mimetype);
            if (!type.starts_with("application/vnd.oasis.opendocument.text")) {
                throw std::invalid_argument("Not an OpenDocument text file (" + sanitize_utf8(type.substr(0, 80)) + ")");
            }
        }
        if (const auto manifest = zip.read("META-INF/manifest.xml");
            manifest && manifest->find("encryption-data") != std::string::npos) {
            throw std::invalid_argument("Encrypted OpenDocument files are not supported");
        }
        const auto content = zip.read("content.xml");
        if (!content) {
            throw std::invalid_argument("Not an OpenDocument text file (no content.xml)");
        }
        ExtractedText result;
        result.encoding = "UTF-8";
        Blocks blocks;
        Blocks notes;
        std::size_t deletions = 0;
        std::size_t insertions = 0;
        std::size_t comments = 0;
        std::size_t hidden = 0;
        std::vector<std::string> comment_authors;
        read_content(xml_to_utf8(*content), blocks, notes, deletions, insertions, comments, hidden, comment_authors);
        blocks.insert(blocks.end(), std::make_move_iterator(notes.begin()), std::make_move_iterator(notes.end()));
        assemble(result, blocks);

        if (const auto meta = zip.read("meta.xml")) {
            read_meta(xml_to_utf8(*meta), result);
        }
        for (const auto& author : comment_authors) {
            add_metadata(result, "comment_author", author);
        }
        if (insertions > 0) {
            result.warnings.push_back(plural(insertions, "tracked insertion is", "tracked insertions are") +
                                      " included as accepted text.");
        }
        if (deletions > 0) {
            result.warnings.push_back(plural(deletions, "tracked deletion is", "tracked deletions are") + " not included.");
        }
        if (comments > 0) {
            result.warnings.push_back(plural(comments, "comment is", "comments are") + " not included.");
        }
        if (hidden > 0) {
            result.warnings.push_back(plural(hidden, "hidden paragraph or section is", "hidden paragraphs or sections are") +
                                      " not included.");
        }
        bool macros = false;
        std::size_t objects = 0;
        for (const auto& name : zip.names()) {
            macros = macros || name.starts_with("basic/") || name.starts_with("scripts/");
            objects += name.starts_with("object ") && name.ends_with("/content.xml");
        }
        if (macros) {
            result.warnings.push_back("The document contains macros, which were not analyzed.");
        }
        if (objects > 0) {
            result.warnings.push_back(plural(objects, "embedded object was", "embedded objects were") + " not analyzed.");
        }
        for (auto& warning : zip.warnings) {
            add_warning(result, std::move(warning));
        }
        return result;
    }

private:
    static void read_content(std::string_view xml, Blocks& blocks, Blocks& notes, std::size_t& deletions,
                             std::size_t& insertions, std::size_t& comments, std::size_t& hidden,
                             std::vector<std::string>& comment_authors) {
        XmlReader reader(xml);
        std::string body;
        std::string note_text;
        std::optional<std::size_t> skip_depth;
        std::size_t paragraph_depth = 0; // nesting of text:p / text:h
        std::size_t note_depth = 0;      // depth of the text:note-body being read
        std::size_t annotation_depth = 0;
        std::size_t creator_depth = 0;
        std::string creator;
        std::size_t table_depth = 0;
        std::size_t tables = 0;
        std::size_t rows = 0;
        std::size_t paragraphs = 0;
        std::size_t footnotes = 0;
        std::size_t endnotes = 0;
        std::string note_locator;
        bool in_tracked_changes = false;
        std::size_t tracked_depth = 0;
        const auto current = [&]() -> std::string& { return note_depth > 0 ? note_text : body; };
        const auto flush = [&](std::string where) {
            auto& text = current();
            if (!trim_ascii(text).empty()) {
                (note_depth > 0 ? notes : blocks).emplace_back(std::move(text), std::move(where));
            }
            text.clear();
        };
        while (reader.next()) {
            const auto depth = reader.depth();
            const auto kind = reader.kind();
            if (in_tracked_changes) {
                // Deleted text lives in text:tracked-changes; only count the changes there.
                if (kind == XmlReader::Kind::start && reader.uri() == text_ns) {
                    deletions += reader.local() == "deletion";
                    insertions += reader.local() == "insertion";
                } else if (kind == XmlReader::Kind::end && depth == tracked_depth) {
                    in_tracked_changes = false;
                }
                continue;
            }
            if (annotation_depth > 0) {
                if (kind == XmlReader::Kind::start && reader.is(dc_ns, "creator")) {
                    creator_depth = depth;
                    creator.clear();
                } else if (kind == XmlReader::Kind::text && creator_depth > 0) {
                    creator += reader.text();
                } else if (kind == XmlReader::Kind::end && creator_depth == depth) {
                    creator_depth = 0;
                    add_unique(comment_authors, std::string(trim_ascii(creator)));
                } else if (kind == XmlReader::Kind::end && depth == annotation_depth) {
                    annotation_depth = 0;
                }
                continue;
            }
            if (kind == XmlReader::Kind::text) {
                if (!skip_depth && paragraph_depth > 0) {
                    current() += reader.text();
                }
                continue;
            }
            if (kind == XmlReader::Kind::end) {
                if (skip_depth) {
                    if (depth == *skip_depth) {
                        skip_depth.reset();
                    }
                    continue;
                }
                if (reader.uri() == text_ns && (reader.local() == "p" || reader.local() == "h")) {
                    if (paragraph_depth > 0) {
                        --paragraph_depth;
                    }
                    if (note_depth > 0) {
                        flush(note_locator);
                    } else if (table_depth > 0) {
                        if (!body.empty() && body.back() != '\t' && body.back() != ' ') {
                            body += ' ';
                        }
                    } else if (paragraph_depth == 0) {
                        flush("paragraph " + std::to_string(++paragraphs));
                        if (blocks.empty() || blocks.back().second != "paragraph " + std::to_string(paragraphs)) {
                            --paragraphs;
                        }
                    }
                } else if (reader.uri() == text_ns && reader.local() == "note-body" && note_depth == depth) {
                    note_depth = 0;
                } else if (reader.uri() == table_ns && note_depth == 0) {
                    if (reader.local() == "table-cell" && table_depth == 1) {
                        while (!body.empty() && body.back() == ' ') {
                            body.pop_back();
                        }
                        body += '\t';
                    } else if (reader.local() == "table-row" && table_depth == 1) {
                        while (!body.empty() && (body.back() == '\t' || body.back() == ' ')) {
                            body.pop_back();
                        }
                        flush("table " + std::to_string(tables) + ", row " + std::to_string(++rows));
                    } else if (reader.local() == "table" && table_depth > 0) {
                        --table_depth;
                    }
                }
                continue;
            }
            // Start tags.
            if (skip_depth) {
                continue;
            }
            const auto& name = reader.local();
            if (reader.uri() == text_ns) {
                if (name == "p" || name == "h") {
                    ++paragraph_depth;
                } else if (name == "tracked-changes") {
                    in_tracked_changes = true;
                    tracked_depth = depth;
                } else if (name == "tab") {
                    current() += '\t';
                } else if (name == "s") {
                    auto count = std::size_t{1};
                    if (const auto c = reader.attribute(text_ns, "c")) {
                        const auto digits = trim_ascii(*c);
                        if (!digits.empty() && digits.size() < 5 &&
                            digits.find_first_not_of("0123456789") == std::string_view::npos) {
                            count = std::stoul(std::string(digits));
                        }
                    }
                    current().append(count, ' ');
                } else if (name == "line-break") {
                    current() += '\n';
                } else if (name == "note") {
                    const auto type = reader.attribute(text_ns, "note-class");
                    note_locator = type && *type == "endnote" ? "endnote " + std::to_string(++endnotes)
                                                               : "footnote " + std::to_string(++footnotes);
                } else if (name == "note-citation" || name == "sequence-decls" || name == "variable-decls" ||
                           name == "user-field-decls") {
                    skip_depth = depth;
                } else if (name == "note-body") {
                    note_depth = depth;
                    note_text.clear();
                } else if (name == "hidden-paragraph" || name == "hidden-text") {
                    ++hidden;
                    skip_depth = depth;
                } else if (name == "section") {
                    if (const auto display = reader.attribute(text_ns, "display"); display && *display == "none") {
                        ++hidden;
                        skip_depth = depth;
                    }
                } else if (name == "change-start" || name == "change") {
                    // Positions of tracked changes in the body; counted from text:tracked-changes.
                }
            } else if (reader.uri() == office_ns) {
                if (name == "annotation") {
                    ++comments;
                    annotation_depth = depth;
                } else if (name == "forms" || name == "scripts" || name == "event-listeners") {
                    skip_depth = depth;
                }
            } else if (reader.uri() == svg_ns && (name == "title" || name == "desc")) {
                skip_depth = depth;
            } else if (reader.uri() == table_ns && note_depth == 0) {
                if (name == "table") {
                    if (++table_depth == 1) {
                        ++tables;
                        rows = 0;
                    }
                } else if (name == "table-header-columns" || name == "table-columns") {
                    // Column definitions hold no text.
                }
            }
        }
        flush("paragraph " + std::to_string(paragraphs + 1));
    }

    static void read_meta(std::string_view xml, ExtractedText& result) {
        XmlReader reader(xml);
        std::size_t element_depth = 0;
        std::string name;
        std::string uri;
        std::string value;
        std::string user_field;
        while (reader.next()) {
            const auto kind = reader.kind();
            if (kind == XmlReader::Kind::start && element_depth == 0 && reader.depth() == 3) {
                element_depth = 3;
                name = reader.local();
                uri = reader.uri();
                value.clear();
                user_field = reader.attribute(meta_ns, "name").value_or("");
                if (uri == meta_ns && name == "document-statistic") {
                    for (const auto& [attribute, key] :
                         std::array<std::pair<std::string_view, std::string_view>, 5>{{{"page-count", "pages"},
                                                                                     {"word-count", "words"},
                                                                                     {"character-count", "characters"},
                                                                                     {"paragraph-count", "paragraphs"},
                                                                                     {"table-count", "tables"}}}) {
                        if (const auto count = reader.attribute(meta_ns, attribute)) {
                            add_metadata(result, std::string(key), *count);
                        }
                    }
                } else if (uri == meta_ns && name == "template") {
                    if (const auto href = reader.attribute("http://www.w3.org/1999/xlink", "href")) {
                        add_metadata(result, "template", *href);
                    }
                }
            } else if (kind == XmlReader::Kind::text && element_depth == 3 && reader.depth() == 3) {
                value += reader.text();
            } else if (kind == XmlReader::Kind::end && element_depth == 3 && reader.depth() == 3) {
                element_depth = 0;
                const auto text = trim_ascii(value);
                if (uri == meta_ns) {
                    if (name == "initial-creator") {
                        add_metadata(result, "author", text);
                    } else if (name == "creation-date") {
                        add_metadata(result, "created", text);
                    } else if (name == "editing-cycles") {
                        add_metadata(result, "revision", text);
                    } else if (name == "editing-duration") {
                        if (const auto total = iso_duration_minutes(text)) {
                            add_metadata(result, "total_editing_time", minutes(*total));
                        } else {
                            add_metadata(result, "total_editing_time", text);
                        }
                    } else if (name == "generator") {
                        add_metadata(result, "application", text);
                    } else if (name == "keyword") {
                        add_metadata(result, "keywords", text);
                    } else if (name == "print-date") {
                        add_metadata(result, "last_printed", text);
                    } else if (name == "printed-by") {
                        add_metadata(result, "printed_by", text);
                    } else if (name == "user-defined" && !user_field.empty() && !text.empty()) {
                        add_metadata(result, "custom", user_field + ": " + std::string(text));
                    }
                } else if (uri == dc_ns) {
                    if (name == "creator") {
                        add_metadata(result, "last_modified_by", text);
                    } else if (name == "date") {
                        add_metadata(result, "modified", text);
                    } else if (name == "title" || name == "subject" || name == "description" || name == "language") {
                        add_metadata(result, name, text);
                    }
                }
            }
        }
    }
};

} // namespace

std::unique_ptr<TextExtractor> make_docx_extractor() { return std::make_unique<DocxExtractor>(); }
std::unique_ptr<TextExtractor> make_odt_extractor() { return std::make_unique<OdtExtractor>(); }

} // namespace cytextlab
