#include "extract_detail.hpp"

#include "detail.hpp"
#include "miniz_tinfl.h"

#include <unicode/ucnv.h>
#include <unicode/unistr.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <unordered_map>

// Helpers shared by the extractors (declared again in extract_office.cpp, extract_pdf.cpp and extract_email.cpp).
namespace cytextlab::extraction {

using Blocks = std::vector<std::pair<std::string, std::string>>;

std::string lower_ascii(std::string_view text) {
    std::string result(text);
    for (auto& c : result) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return result;
}

std::string_view trim_ascii(std::string_view text) {
    constexpr std::string_view spaces = " \t\r\n\f\v";
    const auto begin = text.find_first_not_of(spaces);
    if (begin == std::string_view::npos) {
        return {};
    }
    return text.substr(begin, text.find_last_not_of(spaces) - begin + 1);
}

void append_utf8(std::string& out, char32_t point) {
    if (point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)) {
        point = 0xFFFD;
    }
    if (point < 0x80) {
        out += static_cast<char>(point);
    } else if (point < 0x800) {
        out += static_cast<char>(0xC0 | (point >> 6));
        out += static_cast<char>(0x80 | (point & 0x3F));
    } else if (point < 0x10000) {
        out += static_cast<char>(0xE0 | (point >> 12));
        out += static_cast<char>(0x80 | ((point >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (point & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (point >> 18));
        out += static_cast<char>(0x80 | ((point >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((point >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (point & 0x3F));
    }
}

namespace {

constexpr auto max_icu = static_cast<std::size_t>(std::numeric_limits<int32_t>::max());

void check_size(std::string_view text) {
    if (text.size() > max_icu) {
        throw std::length_error("Text exceeds ICU's byte-offset range");
    }
}

} // namespace

bool valid_utf8(std::string_view text) {
    check_size(text);
    const auto* units = reinterpret_cast<const uint8_t*>(text.data());
    const auto length = static_cast<int32_t>(text.size());
    for (int32_t index = 0; index < length;) {
        UChar32 point;
        U8_NEXT(units, index, length, point);
        if (point < 0) {
            return false;
        }
    }
    return true;
}

// Replaces every invalid UTF-8 sequence with U+FFFD.
std::string sanitize_utf8(std::string_view text) {
    check_size(text);
    std::string result;
    result.reserve(text.size());
    const auto* units = reinterpret_cast<const uint8_t*>(text.data());
    const auto length = static_cast<int32_t>(text.size());
    for (int32_t index = 0; index < length;) {
        const auto begin = index;
        UChar32 point;
        U8_NEXT(units, index, length, point);
        if (point < 0) {
            append_utf8(result, 0xFFFD);
        } else {
            result.append(text.substr(static_cast<std::size_t>(begin), static_cast<std::size_t>(index - begin)));
        }
    }
    return result;
}

// A display name for a charset label: "UTF-8", "Windows-1252", "ISO-8859-15"...
std::string charset_label(std::string_view charset) {
    auto name = lower_ascii(trim_ascii(charset));
    if (name.empty() || name == "utf-8" || name == "utf8") {
        return "UTF-8";
    }
    if (name == "windows-1252" || name == "cp1252" || name == "x-cp1252") {
        return "Windows-1252";
    }
    if (name == "iso-8859-1" || name == "iso8859-1" || name == "latin1" || name == "l1" || name == "iso_8859-1" ||
        name == "iso-ir-100") {
        return "ISO-8859-1";
    }
    if (name == "us-ascii" || name == "ascii") {
        return "US-ASCII";
    }
    std::string result(trim_ascii(charset));
    for (auto& c : result) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return result;
}

std::string windows_1252(std::string_view bytes) {
    check_size(bytes);
    const icu::UnicodeString unicode(bytes.data(), static_cast<int32_t>(bytes.size()), "windows-1252");
    if (unicode.isBogus()) {
        throw std::runtime_error("ICU: the windows-1252 converter is unavailable");
    }
    std::string result;
    unicode.toUTF8String(result);
    return result;
}

// Converts bytes in a declared charset to UTF-8. Labels that WHATWG treats as Windows-1252 (Latin-1, ASCII)
// keep valid UTF-8 as is, since mislabelled UTF-8 is common in mail. Empty for an unknown charset.
std::optional<std::string> convert_charset(std::string_view bytes, std::string_view charset) {
    std::string name(trim_ascii(charset));
    if (const auto star = name.find('*'); star != std::string::npos) {
        name.resize(star); // RFC 2231 language suffix: "utf-8*fr"
    }
    if (name.size() >= 2 && (name.front() == '"' || name.front() == '\'') && name.back() == name.front()) {
        name = name.substr(1, name.size() - 2);
    }
    const auto label = charset_label(name);
    if (label == "UTF-8") {
        return sanitize_utf8(bytes);
    }
    if (label == "Windows-1252" || label == "ISO-8859-1" || label == "US-ASCII") {
        return valid_utf8(bytes) ? std::string(bytes) : windows_1252(bytes);
    }
    check_size(bytes);
    UErrorCode status = U_ZERO_ERROR;
    const std::unique_ptr<UConverter, decltype(&ucnv_close)> converter(ucnv_open(name.c_str(), &status), &ucnv_close);
    if (U_FAILURE(status) || !converter) {
        return std::nullopt;
    }
    const icu::UnicodeString unicode(bytes.data(), static_cast<int32_t>(bytes.size()), converter.get(), status);
    if (U_FAILURE(status) || unicode.isBogus()) {
        return std::nullopt;
    }
    std::string result;
    unicode.toUTF8String(result);
    return result;
}

// Inflates a zlib or raw DEFLATE stream into at most `limit` bytes. `complete` is false when the stream is
// damaged, truncated or larger than the limit; the bytes decoded so far are returned.
std::string inflate(std::string_view input, bool zlib, std::size_t limit, bool& complete) {
    complete = false;
    const std::unique_ptr<tinfl_decompressor, decltype(&tinfl_decompressor_free)> state(tinfl_decompressor_alloc(),
                                                                                       &tinfl_decompressor_free);
    if (!state) {
        throw std::bad_alloc();
    }
    tinfl_init(state.get());
    std::string output;
    output.resize(std::min(limit, std::max<std::size_t>(4096, input.size() * 4)));
    std::size_t in_offset = 0;
    std::size_t out_offset = 0;
    const auto flags = static_cast<mz_uint32>((zlib ? TINFL_FLAG_PARSE_ZLIB_HEADER : 0) |
                                              TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    for (;;) {
        auto in_size = input.size() - in_offset;
        auto out_size = output.size() - out_offset;
        auto* out_start = reinterpret_cast<mz_uint8*>(output.data());
        const auto status = tinfl_decompress(state.get(), reinterpret_cast<const mz_uint8*>(input.data()) + in_offset,
                                             &in_size, out_start, out_start + out_offset, &out_size, flags);
        in_offset += in_size;
        out_offset += out_size;
        if (status == TINFL_STATUS_DONE) {
            complete = true;
            break;
        }
        if (status != TINFL_STATUS_HAS_MORE_OUTPUT) {
            complete = status == TINFL_STATUS_ADLER32_MISMATCH;
            break;
        }
        if (output.size() >= limit) {
            break;
        }
        output.resize(std::min(limit, output.size() * 2));
    }
    output.resize(out_offset);
    return output;
}

// Trims each block and joins the non-empty ones with a blank line, one location per block.
void assemble(ExtractedText& result, const Blocks& blocks) {
    for (const auto& [text, locator] : blocks) {
        auto clean = sanitize_utf8(trim_ascii(text));
        if (clean.empty()) {
            continue;
        }
        if (!result.utf8.empty()) {
            result.utf8 += "\n\n";
        }
        const auto begin = result.utf8.size();
        result.utf8 += clean;
        result.locations.push_back({{begin, result.utf8.size()}, locator});
    }
}

void add_metadata(ExtractedText& result, std::string key, std::string_view value) {
    auto clean = sanitize_utf8(trim_ascii(value));
    if (!clean.empty()) {
        result.metadata.push_back({std::move(key), std::move(clean)});
    }
}

void add_warning(ExtractedText& result, std::string warning) {
    if (std::find(result.warnings.begin(), result.warnings.end(), warning) == result.warnings.end()) {
        result.warnings.push_back(std::move(warning));
    }
}

namespace {

const std::unordered_map<std::string_view, char32_t>& html_entities() {
    static const auto table = [] {
        std::unordered_map<std::string_view, char32_t> entities{
            {"quot", 34}, {"amp", 38}, {"apos", 39}, {"lt", 60}, {"gt", 62}, {"OElig", 338}, {"oelig", 339},
            {"Scaron", 352}, {"scaron", 353}, {"Yuml", 376}, {"fnof", 402}, {"circ", 710}, {"tilde", 732},
            {"ensp", 8194}, {"emsp", 8195}, {"thinsp", 8201}, {"zwnj", 8204}, {"zwj", 8205}, {"lrm", 8206},
            {"rlm", 8207}, {"hyphen", 8208}, {"dash", 8208}, {"ndash", 8211}, {"mdash", 8212}, {"lsquo", 8216},
            {"rsquo", 8217}, {"sbquo", 8218}, {"ldquo", 8220}, {"rdquo", 8221}, {"bdquo", 8222}, {"dagger", 8224},
            {"Dagger", 8225}, {"bull", 8226}, {"hellip", 8230}, {"permil", 8240}, {"prime", 8242},
            {"Prime", 8243}, {"lsaquo", 8249}, {"rsaquo", 8250}, {"oline", 8254}, {"frasl", 8260},
            {"euro", 8364}, {"trade", 8482}, {"larr", 8592}, {"uarr", 8593}, {"rarr", 8594}, {"darr", 8595},
            {"harr", 8596}, {"minus", 8722}, {"infin", 8734}, {"asymp", 8776}, {"ne", 8800}, {"le", 8804},
            {"ge", 8805}, {"alpha", 945}, {"beta", 946}, {"gamma", 947}, {"delta", 948}, {"epsilon", 949},
            {"lambda", 955}, {"mu", 956}, {"pi", 960}, {"sigma", 963}, {"tau", 964}, {"phi", 966},
            {"omega", 969}, {"Delta", 916}, {"Sigma", 931}, {"Omega", 937}, {"Tab", 9}, {"NewLine", 10},
            {"nbsp", 160}, {"shy", 173}, {"check", 10003}, {"hearts", 9829}, {"copy", 169}, {"reg", 174},
        };
        static constexpr std::array<std::string_view, 96> latin1{
            "nbsp", "iexcl", "cent", "pound", "curren", "yen", "brvbar", "sect", "uml", "copy", "ordf", "laquo",
            "not", "shy", "reg", "macr", "deg", "plusmn", "sup2", "sup3", "acute", "micro", "para", "middot",
            "cedil", "sup1", "ordm", "raquo", "frac14", "frac12", "frac34", "iquest", "Agrave", "Aacute",
            "Acirc", "Atilde", "Auml", "Aring", "AElig", "Ccedil", "Egrave", "Eacute", "Ecirc", "Euml", "Igrave",
            "Iacute", "Icirc", "Iuml", "ETH", "Ntilde", "Ograve", "Oacute", "Ocirc", "Otilde", "Ouml", "times",
            "Oslash", "Ugrave", "Uacute", "Ucirc", "Uuml", "Yacute", "THORN", "szlig", "agrave", "aacute",
            "acirc", "atilde", "auml", "aring", "aelig", "ccedil", "egrave", "eacute", "ecirc", "euml", "igrave",
            "iacute", "icirc", "iuml", "eth", "ntilde", "ograve", "oacute", "ocirc", "otilde", "ouml", "divide",
            "oslash", "ugrave", "uacute", "ucirc", "uuml", "yacute", "thorn", "yuml"};
        for (std::size_t i = 0; i < latin1.size(); ++i) {
            entities.emplace(latin1[i], static_cast<char32_t>(160 + i));
        }
        return entities;
    }();
    return table;
}

// HTML maps numeric references in 0x80-0x9F to Windows-1252.
constexpr std::array<char32_t, 32> c1_windows_1252{
    0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D,
    0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A,
    0x0153, 0x9D, 0x017E, 0x0178};

} // namespace

// Decodes character references. XML knows only the five predefined entities; HTML also knows common names.
std::string decode_entities(std::string_view text, bool html) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') {
            result += text[i];
            continue;
        }
        const auto end = text.find(';', i + 1);
        if (end == std::string_view::npos || end - i > 40) {
            result += '&';
            continue;
        }
        const auto name = text.substr(i + 1, end - i - 1);
        std::optional<char32_t> point;
        if (name.size() > 1 && name[0] == '#') {
            const bool hex = name[1] == 'x' || name[1] == 'X';
            const auto digits = name.substr(hex ? 2 : 1);
            if (!digits.empty() && digits.size() <= 8) {
                char32_t value = 0;
                bool ok = true;
                for (const auto c : digits) {
                    unsigned digit;
                    if (c >= '0' && c <= '9') {
                        digit = static_cast<unsigned>(c - '0');
                    } else if (hex && c >= 'a' && c <= 'f') {
                        digit = static_cast<unsigned>(c - 'a' + 10);
                    } else if (hex && c >= 'A' && c <= 'F') {
                        digit = static_cast<unsigned>(c - 'A' + 10);
                    } else {
                        ok = false;
                        break;
                    }
                    value = value * (hex ? 16 : 10) + digit;
                }
                if (ok) {
                    if (html && value >= 0x80 && value <= 0x9F) {
                        value = c1_windows_1252[value - 0x80];
                    }
                    point = value == 0 ? char32_t{0xFFFD} : value;
                }
            }
        } else if (html) {
            const auto& entities = html_entities();
            if (const auto found = entities.find(name); found != entities.end()) {
                point = found->second;
            }
        } else if (name == "lt") {
            point = '<';
        } else if (name == "gt") {
            point = '>';
        } else if (name == "amp") {
            point = '&';
        } else if (name == "quot") {
            point = '"';
        } else if (name == "apos") {
            point = '\'';
        }
        if (point) {
            append_utf8(result, *point);
            i = end;
        } else {
            result += '&';
        }
    }
    return result;
}

namespace {

struct HtmlContent {
    std::vector<std::string> paragraphs;
    std::string title;
    std::string language;
    std::vector<MetadataEntry> metadata;
    std::size_t hidden{};
};

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

bool is_block(std::string_view tag) {
    static constexpr std::array<std::string_view, 44> blocks{
        "address", "article", "aside", "blockquote", "body", "caption", "center", "dd", "details", "dialog",
        "dir", "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4",
        "h5", "h6", "header", "hgroup", "hr", "html", "legend", "li", "main", "menu", "nav", "ol", "p", "pre",
        "section", "summary", "table", "tbody", "tfoot", "thead", "tr"};
    return std::find(blocks.begin(), blocks.end(), tag) != blocks.end() || tag == "ul" || tag == "option" ||
           tag == "textarea";
}

bool is_void(std::string_view tag) {
    static constexpr std::array<std::string_view, 16> voids{"area", "base", "br", "col", "embed", "hr", "img",
                                                           "input", "keygen", "link", "meta", "param", "source",
                                                           "track", "wbr", "basefont"};
    return std::find(voids.begin(), voids.end(), tag) != voids.end();
}

std::string metadata_key(std::string_view name) {
    const auto lower = lower_ascii(name);
    static const std::unordered_map<std::string, std::string> keys{
        {"author", "author"}, {"dc.creator", "author"}, {"dcterms.creator", "author"}, {"description", "description"},
        {"dc.description", "description"}, {"keywords", "keywords"}, {"generator", "generator"},
        {"creator", "creator"}, {"publisher", "publisher"}, {"dc.publisher", "publisher"}, {"date", "date"},
        {"dc.date", "date"}, {"dcterms.created", "created"}, {"dcterms.modified", "modified"},
        {"article:published_time", "published"}, {"article:modified_time", "modified"},
        {"article:author", "author"}, {"og:site_name", "site_name"}, {"copyright", "copyright"},
        {"dc.language", "language"}, {"progid", "generator"}, {"originator", "generator"}};
    const auto found = keys.find(lower);
    return found == keys.end() ? std::string{} : found->second;
}

HtmlContent parse_html(std::string_view html) {
    HtmlContent content;
    std::string current;
    bool pending_space = false;
    std::vector<std::string> stack;
    std::optional<std::size_t> skip_level; // stack size when a hidden subtree started
    std::size_t pre_depth = 0;
    const auto skipping = [&] { return skip_level.has_value(); };
    const auto end_paragraph = [&] {
        auto text = trim_ascii(current);
        if (!text.empty()) {
            content.paragraphs.emplace_back(text);
        }
        current.clear();
        pending_space = false;
    };
    const auto pop_to = [&](std::size_t size) {
        while (stack.size() > size) {
            const auto& top = stack.back();
            if ((top == "pre" || top == "listing" || top == "plaintext") && pre_depth > 0) {
                --pre_depth;
            }
            stack.pop_back();
        }
        if (skip_level && stack.size() <= *skip_level) {
            skip_level.reset();
        }
    };
    const auto append_text = [&](std::string_view raw) {
        if (skipping()) {
            return;
        }
        const auto text = decode_entities(raw, true);
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char c = text[i];
            if (pre_depth > 0) {
                if (c == '\r') {
                    current += '\n';
                    if (i + 1 < text.size() && text[i + 1] == '\n') {
                        ++i;
                    }
                } else {
                    current += c;
                }
            } else if (is_space(c)) {
                pending_space = true;
            } else {
                if (pending_space && !current.empty() && !is_space(current.back())) {
                    current += ' ';
                }
                pending_space = false;
                current += c;
            }
        }
    };
    const auto line_break = [&] {
        if (skipping()) {
            return;
        }
        while (!current.empty() && (current.back() == ' ' || current.back() == '\t')) {
            current.pop_back();
        }
        current += '\n';
        pending_space = false;
    };

    std::size_t pos = 0;
    const auto starts = [&](std::string_view prefix) {
        return html.size() - pos >= prefix.size() && lower_ascii(html.substr(pos, prefix.size())) == prefix;
    };
    while (pos < html.size()) {
        const auto lt = html.find('<', pos);
        if (lt != pos) {
            const auto end = lt == std::string_view::npos ? html.size() : lt;
            append_text(html.substr(pos, end - pos));
            pos = end;
            continue;
        }
        if (starts("<!--")) {
            const auto end = html.find("-->", pos + 4);
            pos = end == std::string_view::npos ? html.size() : end + 3;
            continue;
        }
        if (starts("<![cdata[")) {
            const auto end = html.find("]]>", pos + 9);
            const auto stop = end == std::string_view::npos ? html.size() : end;
            append_text(html.substr(pos + 9, stop - pos - 9));
            pos = end == std::string_view::npos ? html.size() : end + 3;
            continue;
        }
        if (starts("<!") || starts("<?")) {
            const auto end = html.find('>', pos);
            pos = end == std::string_view::npos ? html.size() : end + 1;
            continue;
        }
        const bool closing = pos + 1 < html.size() && html[pos + 1] == '/';
        auto name_begin = pos + (closing ? 2 : 1);
        auto name_end = name_begin;
        while (name_end < html.size() && (std::isalnum(static_cast<unsigned char>(html[name_end])) ||
                                          html[name_end] == '-' || html[name_end] == ':' || html[name_end] == '_')) {
            ++name_end;
        }
        if (name_end == name_begin || !std::isalpha(static_cast<unsigned char>(html[name_begin]))) {
            if (closing) { // "</ >" or "</3": a bogus comment
                const auto end = html.find('>', pos);
                pos = end == std::string_view::npos ? html.size() : end + 1;
            } else {
                append_text("<");
                ++pos;
            }
            continue;
        }
        const auto tag = lower_ascii(html.substr(name_begin, name_end - name_begin));
        // Attributes, honouring quotes so that ">" inside a value does not end the tag.
        std::vector<std::pair<std::string, std::string>> attributes;
        auto cursor = name_end;
        bool self_closing = false;
        while (cursor < html.size() && html[cursor] != '>') {
            if (is_space(html[cursor])) {
                ++cursor;
                continue;
            }
            if (html[cursor] == '/') {
                self_closing = cursor + 1 < html.size() && html[cursor + 1] == '>';
                ++cursor;
                continue;
            }
            const auto attr_begin = cursor;
            while (cursor < html.size() && !is_space(html[cursor]) && html[cursor] != '=' && html[cursor] != '>' &&
                   !(html[cursor] == '/' && cursor + 1 < html.size() && html[cursor + 1] == '>')) {
                ++cursor;
            }
            auto attr_name = lower_ascii(html.substr(attr_begin, cursor - attr_begin));
            if (cursor == attr_begin) {
                ++cursor;
                continue;
            }
            while (cursor < html.size() && is_space(html[cursor])) {
                ++cursor;
            }
            std::string value;
            if (cursor < html.size() && html[cursor] == '=') {
                ++cursor;
                while (cursor < html.size() && is_space(html[cursor])) {
                    ++cursor;
                }
                if (cursor < html.size() && (html[cursor] == '"' || html[cursor] == '\'')) {
                    const auto quote = html[cursor];
                    const auto end = html.find(quote, cursor + 1);
                    const auto stop = end == std::string_view::npos ? html.size() : end;
                    value = decode_entities(html.substr(cursor + 1, stop - cursor - 1), true);
                    cursor = end == std::string_view::npos ? html.size() : end + 1;
                } else {
                    const auto value_begin = cursor;
                    while (cursor < html.size() && !is_space(html[cursor]) && html[cursor] != '>') {
                        ++cursor;
                    }
                    value = decode_entities(html.substr(value_begin, cursor - value_begin), true);
                }
            }
            attributes.emplace_back(std::move(attr_name), std::move(value));
        }
        pos = cursor < html.size() ? cursor + 1 : html.size();
        const auto attribute = [&](std::string_view name) -> const std::string* {
            for (const auto& [key, value] : attributes) {
                if (key == name) {
                    return &value;
                }
            }
            return nullptr;
        };

        if (closing) {
            if (tag == "br") {
                line_break();
                continue;
            }
            for (auto i = stack.size(); i-- > 0;) {
                if (stack[i] == tag) {
                    pop_to(i);
                    break;
                }
            }
            if (is_block(tag) || tag == "td" || tag == "th") {
                if (tag == "td" || tag == "th") {
                    if (!skipping()) {
                        current += '\t';
                    }
                } else {
                    end_paragraph();
                }
            }
            continue;
        }

        // Raw text elements: their content is not markup.
        if (tag == "script" || tag == "style" || tag == "title" || tag == "textarea" || tag == "xmp" ||
            tag == "noembed" || tag == "noframes" || tag == "iframe" || tag == "template") {
            std::size_t content_end = html.size();
            std::size_t after = html.size();
            if (!self_closing) {
                for (auto search = pos; search < html.size();) {
                    const auto found = html.find("</", search);
                    if (found == std::string_view::npos) {
                        break;
                    }
                    if (lower_ascii(html.substr(found + 2, tag.size())) == tag) {
                        content_end = found;
                        const auto gt = html.find('>', found);
                        after = gt == std::string_view::npos ? html.size() : gt + 1;
                        break;
                    }
                    search = found + 2;
                }
            } else {
                content_end = after = pos;
            }
            const auto raw = html.substr(pos, content_end - pos);
            if (tag == "title" && content.title.empty()) {
                std::string title;
                bool space = false;
                for (const auto c : decode_entities(raw, true)) {
                    if (is_space(c)) {
                        space = true;
                    } else {
                        if (space && !title.empty()) {
                            title += ' ';
                        }
                        space = false;
                        title += c;
                    }
                }
                content.title = title;
            } else if (tag == "textarea" && !skipping()) {
                end_paragraph();
                ++pre_depth;
                append_text(raw);
                --pre_depth;
                end_paragraph();
            }
            pos = after;
            continue;
        }

        if (tag == "meta") {
            const auto* value = attribute("content");
            const auto* name = attribute("name");
            if (!name) {
                name = attribute("property");
            }
            if (value && name) {
                if (auto key = metadata_key(*name); !key.empty()) {
                    content.metadata.push_back({std::move(key), std::string(trim_ascii(*value))});
                }
            }
            continue;
        }
        if (tag == "html") {
            if (const auto* lang = attribute("lang"); lang && content.language.empty()) {
                content.language = *lang;
            }
        }
        if (tag == "br") {
            line_break();
            continue;
        }
        if (tag == "body") { // a missing </head>
            for (auto i = stack.size(); i-- > 0;) {
                if (stack[i] == "head") {
                    pop_to(i);
                    break;
                }
            }
        }
        if (tag == "img") {
            continue;
        }

        // Implied end tags for elements that cannot nest.
        static constexpr std::array<std::string_view, 8> self_ending{"p", "li", "dt", "dd", "tr", "td", "th", "option"};
        if (!stack.empty() && std::find(self_ending.begin(), self_ending.end(), tag) != self_ending.end()) {
            const bool same = stack.back() == tag || (tag == "dt" && stack.back() == "dd") ||
                              (tag == "dd" && stack.back() == "dt") || (tag == "td" && stack.back() == "th") ||
                              (tag == "th" && stack.back() == "td");
            if (same) {
                pop_to(stack.size() - 1);
            }
        }
        if (!stack.empty() && stack.back() == "p" && is_block(tag)) {
            pop_to(stack.size() - 1);
        }
        if (is_block(tag)) {
            end_paragraph();
        } else if ((tag == "td" || tag == "th") && !skipping() && !current.empty() && current.back() != '\t') {
            current += '\t';
        }
        if (is_void(tag) || self_closing) {
            if (tag == "hr") {
                end_paragraph();
            }
            continue;
        }
        stack.push_back(tag);
        if (tag == "pre" || tag == "listing" || tag == "plaintext") {
            ++pre_depth;
        }
        if (!skipping()) {
            bool hidden = attribute("hidden") != nullptr;
            if (const auto* style = attribute("style")) {
                std::string compact;
                for (const auto c : lower_ascii(*style)) {
                    if (!is_space(c)) {
                        compact += c;
                    }
                }
                hidden = hidden || compact.find("display:none") != std::string::npos ||
                         compact.find("visibility:hidden") != std::string::npos;
            }
            if (tag == "head" || tag == "svg" || tag == "math" || tag == "object" || tag == "select" ||
                tag == "datalist" || tag == "audio" || tag == "video" || tag == "canvas" || tag == "map") {
                skip_level = stack.size() - 1;
            } else if (hidden) {
                skip_level = stack.size() - 1;
                ++content.hidden;
            }
        }
    }
    end_paragraph();
    return content;
}

class HtmlExtractor final : public TextExtractor {
public:
    std::string id() const override { return "html"; }
    std::string version() const override { return "1"; }
    ExtractedText extract(std::string_view bytes) const override {
        ExtractedText result;
        std::string utf8;
        if (bytes.starts_with("\xEF\xBB\xBF")) {
            utf8 = sanitize_utf8(bytes.substr(3));
            result.encoding = "UTF-8";
        } else if (bytes.starts_with("\xFF\xFE") || bytes.starts_with("\xFE\xFF")) {
            const bool little = bytes[0] == '\xFF';
            utf8 = convert_charset(bytes.substr(2), little ? "UTF-16LE" : "UTF-16BE").value_or("");
            result.encoding = little ? "UTF-16LE" : "UTF-16BE";
        } else {
            // <meta charset="..."> or <meta http-equiv="Content-Type" content="text/html; charset=...">.
            const auto head = lower_ascii(bytes.substr(0, 4096));
            std::string declared;
            for (auto at = head.find("charset"); at != std::string::npos; at = head.find("charset", at + 7)) {
                auto cursor = at + 7;
                while (cursor < head.size() && is_space(head[cursor])) {
                    ++cursor;
                }
                if (cursor >= head.size() || head[cursor] != '=') {
                    continue;
                }
                ++cursor;
                while (cursor < head.size() && (is_space(head[cursor]) || head[cursor] == '"' || head[cursor] == '\'')) {
                    ++cursor;
                }
                const auto begin = cursor;
                while (cursor < head.size() && (std::isalnum(static_cast<unsigned char>(head[cursor])) ||
                                                head[cursor] == '-' || head[cursor] == '_' || head[cursor] == ':' ||
                                                head[cursor] == '.')) {
                    ++cursor;
                }
                declared = head.substr(begin, cursor - begin);
                if (!declared.empty()) {
                    break;
                }
            }
            auto label = charset_label(declared);
            if (declared.empty() || label == "UTF-8") {
                if (valid_utf8(bytes)) {
                    utf8 = std::string(bytes);
                    result.encoding = "UTF-8";
                } else if (!declared.empty()) {
                    utf8 = sanitize_utf8(bytes);
                    result.encoding = "UTF-8";
                    result.warnings.push_back("The file declares UTF-8 but contains invalid sequences, replaced with U+FFFD.");
                } else {
                    utf8 = windows_1252(bytes);
                    result.encoding = "Windows-1252";
                    result.warnings.push_back("The file is not valid UTF-8 and was decoded as Windows-1252.");
                }
            } else if (label == "UTF-16LE" || label == "UTF-16BE" || label == "UTF-16") {
                // A UTF-16 declaration in a file that is readable as ASCII is wrong; keep the bytes.
                utf8 = valid_utf8(bytes) ? std::string(bytes) : windows_1252(bytes);
                result.encoding = valid_utf8(bytes) ? "UTF-8" : "Windows-1252";
            } else if (auto converted = convert_charset(bytes, declared)) {
                utf8 = std::move(*converted);
                const bool latin = label == "US-ASCII" || label == "ISO-8859-1" || label == "Windows-1252";
                result.encoding = latin && valid_utf8(bytes) ? (label == "US-ASCII" ? label : "UTF-8")
                                  : latin ? (label == "US-ASCII" ? "Windows-1252" : label)
                                          : label;
            } else {
                utf8 = valid_utf8(bytes) ? std::string(bytes) : windows_1252(bytes);
                result.encoding = valid_utf8(bytes) ? "UTF-8" : "Windows-1252";
                result.warnings.push_back("Unknown charset \"" + sanitize_utf8(declared) + "\"; the file was decoded as " +
                                          result.encoding + ".");
            }
        }
        auto content = parse_html(utf8);
        Blocks blocks;
        for (auto& paragraph : content.paragraphs) {
            blocks.emplace_back(std::move(paragraph), "paragraph " + std::to_string(blocks.size() + 1));
        }
        assemble(result, blocks);
        add_metadata(result, "title", content.title);
        add_metadata(result, "language", content.language);
        for (const auto& entry : content.metadata) {
            add_metadata(result, entry.key, entry.value);
        }
        if (content.hidden > 0) {
            result.warnings.push_back(std::to_string(content.hidden) +
                                      " hidden HTML elements (hidden attribute or display:none) are not included.");
        }
        return result;
    }
};

} // namespace

// Visible text of an HTML part (e-mail bodies): paragraphs separated by a blank line.
std::string html_to_text(std::string_view utf8, std::size_t& hidden_elements) {
    auto content = parse_html(utf8);
    hidden_elements = content.hidden;
    std::string result;
    for (const auto& paragraph : content.paragraphs) {
        if (!result.empty()) {
            result += "\n\n";
        }
        result += paragraph;
    }
    return result;
}

} // namespace cytextlab::extraction

namespace cytextlab {

std::unique_ptr<TextExtractor> make_html_extractor() { return std::make_unique<extraction::HtmlExtractor>(); }

namespace {

std::string extension_of(const std::filesystem::path& path) {
    const auto extension = path.extension().u8string();
    return extraction::lower_ascii(std::string_view(reinterpret_cast<const char*>(extension.data()), extension.size()));
}

} // namespace

std::unique_ptr<TextExtractor> extractor_for(const std::filesystem::path& path, std::string_view head) {
    const auto extension = extension_of(path);
    // The content wins over a misleading extension for the binary formats.
    if (head.substr(0, 1024).find("%PDF-") != std::string_view::npos) {
        return make_pdf_extractor();
    }
    if (head.starts_with("PK\x03\x04")) {
        if (head.find("application/vnd.oasis.opendocument.text") != std::string_view::npos || extension == ".odt" ||
            extension == ".ott") {
            return make_odt_extractor();
        }
        return make_docx_extractor();
    }
    if (extension == ".pdf") {
        return make_pdf_extractor();
    }
    if (extension == ".docx" || extension == ".docm" || extension == ".dotx" || extension == ".dotm") {
        return make_docx_extractor();
    }
    if (extension == ".odt" || extension == ".ott") {
        return make_odt_extractor();
    }
    if (extension == ".eml") {
        return make_email_extractor();
    }
    if (extension == ".html" || extension == ".htm" || extension == ".xhtml") {
        return make_html_extractor();
    }
    if (extension == ".txt" || extension == ".md" || extension == ".markdown" || extension == ".text") {
        return nullptr;
    }
    auto start = head;
    if (start.starts_with("\xEF\xBB\xBF")) {
        start.remove_prefix(3);
    }
    const auto lowered = extraction::lower_ascii(extraction::trim_ascii(start.substr(0, 512)));
    if (lowered.starts_with("<!doctype html") || lowered.starts_with("<html")) {
        return make_html_extractor();
    }
    return nullptr;
}

Document open_document(const std::filesystem::path& path, DocumentOptions options) {
    std::string head(4096, '\0');
    {
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            throw std::runtime_error("Could not open the input file");
        }
        file.read(head.data(), static_cast<std::streamsize>(head.size()));
        head.resize(static_cast<std::size_t>(file.gcount()));
    }
    if (const auto extractor = extractor_for(path, head)) {
        options.format = TextFormat::plain;
        return Document::from_file(path, *extractor, std::move(options));
    }
    const auto extension = extension_of(path);
    if (extension == ".md" || extension == ".markdown") {
        options.format = TextFormat::markdown;
    }
    return Document::from_file(path, std::move(options));
}

const std::vector<std::string>& supported_extensions() {
    static const std::vector<std::string> extensions{".txt", ".md", ".markdown", ".html", ".htm", ".xhtml", ".docx",
                                                     ".docm", ".odt", ".pdf", ".eml"};
    return extensions;
}

} // namespace cytextlab
