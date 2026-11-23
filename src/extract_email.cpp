#include "extract_detail.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>

namespace cytextlab {
namespace {

using namespace extraction;

constexpr int max_depth = 16;
constexpr std::size_t max_parts = 2000;

using Headers = std::vector<std::pair<std::string, std::string>>; // lower-case name, unfolded raw value

struct Entity {
    Headers headers;
    std::string_view body;
};

int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool is_space(char c) { return c == ' ' || c == '\t'; }

// Splits headers from the body. Folded lines are joined; the line break is removed and the whitespace kept.
Entity parse_entity(std::string_view data, bool top_level) {
    Entity entity;
    std::size_t pos = 0;
    bool first = true;
    while (pos < data.size()) {
        auto end = data.find('\n', pos);
        const auto next = end == std::string_view::npos ? data.size() : end + 1;
        auto line = data.substr(pos, (end == std::string_view::npos ? data.size() : end) - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            pos = next;
            break;
        }
        if (first && top_level && line.starts_with("From ")) { // mbox separator
            pos = next;
            first = false;
            continue;
        }
        first = false;
        if (is_space(line[0]) && !entity.headers.empty()) {
            entity.headers.back().second += line;
            pos = next;
            continue;
        }
        const auto colon = line.find(':');
        const auto name = colon == std::string_view::npos ? std::string_view{} : trim_ascii(line.substr(0, colon));
        const bool valid = !name.empty() && std::all_of(name.begin(), name.end(), [](char c) {
            return c > 32 && c < 127 && c != ':';
        });
        if (!valid) {
            break; // not a header: the body starts without a blank line
        }
        entity.headers.emplace_back(lower_ascii(name), std::string(line.substr(colon + 1)));
        pos = next;
    }
    entity.body = data.substr(std::min(pos, data.size()));
    return entity;
}

const std::string* header(const Headers& headers, std::string_view name) {
    for (const auto& [key, value] : headers) {
        if (key == name) {
            return &value;
        }
    }
    return nullptr;
}

std::string base64_decode(std::string_view text) {
    std::string result;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const auto c : text) {
        int value;
        if (c >= 'A' && c <= 'Z') {
            value = c - 'A';
        } else if (c >= 'a' && c <= 'z') {
            value = c - 'a' + 26;
        } else if (c >= '0' && c <= '9') {
            value = c - '0' + 52;
        } else if (c == '+' || c == '-') {
            value = 62;
        } else if (c == '/' || c == '_') {
            value = 63;
        } else if (c == '=') {
            break;
        } else {
            continue;
        }
        buffer = (buffer << 6) | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result += static_cast<char>((buffer >> bits) & 0xFF);
        }
    }
    return result;
}

std::string quoted_printable(std::string_view text, bool header_q) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '=' ) {
            if (i + 1 < text.size() && (text[i + 1] == '\n' || text[i + 1] == '\r')) {
                // Soft line break.
                ++i;
                if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') {
                    ++i;
                }
                continue;
            }
            // "=  \r\n": a soft break followed by transport padding.
            auto j = i + 1;
            while (j < text.size() && is_space(text[j])) {
                ++j;
            }
            if (j > i + 1 && (j == text.size() || text[j] == '\r' || text[j] == '\n')) {
                i = j < text.size() && text[j] == '\r' && j + 1 < text.size() && text[j + 1] == '\n' ? j + 1 : j;
                continue;
            }
            if (i + 2 < text.size() && hex_digit(text[i + 1]) >= 0 && hex_digit(text[i + 2]) >= 0) {
                result += static_cast<char>(hex_digit(text[i + 1]) * 16 + hex_digit(text[i + 2]));
                i += 2;
                continue;
            }
            result += c;
        } else if (header_q && c == '_') {
            result += ' ';
        } else if (!header_q && (c == ' ' || c == '\t')) {
            // Trailing whitespace before a line break was added in transport.
            auto j = i;
            while (j < text.size() && is_space(text[j])) {
                ++j;
            }
            if (j < text.size() && (text[j] == '\r' || text[j] == '\n')) {
                i = j - 1;
                continue;
            }
            result.append(text.substr(i, j - i));
            i = j - 1;
        } else {
            result += c;
        }
    }
    return result;
}

// Bytes outside encoded words: UTF-8 when valid (RFC 6532), else Windows-1252.
std::string raw_header_text(std::string_view bytes) { return valid_utf8(bytes) ? std::string(bytes) : windows_1252(bytes); }

std::string decode_charset(std::string_view bytes, std::string_view charset) {
    if (auto converted = convert_charset(bytes, charset)) {
        return std::move(*converted);
    }
    return raw_header_text(bytes);
}

// RFC 2047 encoded words; the whitespace between two adjacent encoded words is dropped.
std::string decode_header(std::string_view value) {
    std::string result;
    std::size_t pos = 0;
    bool previous_encoded = false;
    while (pos < value.size()) {
        const auto start = value.find("=?", pos);
        if (start == std::string_view::npos) {
            result += raw_header_text(value.substr(pos));
            break;
        }
        const auto charset_end = value.find('?', start + 2);
        const auto encoding_end = charset_end == std::string_view::npos ? std::string_view::npos : value.find('?', charset_end + 1);
        const auto end = encoding_end == std::string_view::npos ? std::string_view::npos : value.find("?=", encoding_end + 1);
        if (end == std::string_view::npos || encoding_end != charset_end + 2 || end - start > 1000) {
            result += raw_header_text(value.substr(pos, start + 2 - pos));
            pos = start + 2;
            previous_encoded = false;
            continue;
        }
        const auto between = value.substr(pos, start - pos);
        if (!(previous_encoded && trim_ascii(between).empty())) {
            result += raw_header_text(between);
        }
        const auto charset = value.substr(start + 2, charset_end - start - 2);
        const auto encoding = value[charset_end + 1];
        const auto text = value.substr(encoding_end + 1, end - encoding_end - 1);
        std::string bytes;
        if (encoding == 'B' || encoding == 'b') {
            bytes = base64_decode(text);
        } else if (encoding == 'Q' || encoding == 'q') {
            bytes = quoted_printable(text, true);
        } else {
            result += raw_header_text(value.substr(start, end + 2 - start));
            pos = end + 2;
            previous_encoded = false;
            continue;
        }
        result += decode_charset(bytes, charset);
        pos = end + 2;
        previous_encoded = true;
    }
    // Collapse the whitespace left by unfolding.
    std::string clean;
    bool space = false;
    for (const auto c : result) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            space = true;
        } else {
            if (space && !clean.empty()) {
                clean += ' ';
            }
            space = false;
            clean += c;
        }
    }
    return clean;
}

struct ContentType {
    std::string value; // "text/plain", "attachment"...
    std::map<std::string, std::string> parameters;
};

// "type/subtype; name=value; name*=utf-8''%C3%A9; name*0*=..." with RFC 2231 continuations and charsets.
ContentType parse_parameters(std::string_view text, std::string_view fallback) {
    ContentType result;
    std::vector<std::string> fields;
    std::string current;
    char quote = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quote) {
            if (c == '\\' && i + 1 < text.size()) {
                current += text[++i];
            } else if (c == '"') {
                quote = 0;
                current += '\x01'; // marks a quoted value end; removed below
            } else {
                current += c;
            }
        } else if (c == '"') {
            quote = c;
            current += '\x01';
        } else if (c == ';') {
            fields.push_back(std::move(current));
            current.clear();
        } else {
            current += c;
        }
    }
    fields.push_back(std::move(current));
    const auto unquote = [](std::string value) {
        value.erase(std::remove(value.begin(), value.end(), '\x01'), value.end());
        return std::string(trim_ascii(value));
    };
    result.value = lower_ascii(unquote(fields.front()));
    if (result.value.empty()) {
        result.value = std::string(fallback);
    }
    struct Segment {
        std::string value;
        bool encoded{};
    };
    std::map<std::string, std::map<int, Segment>> segments;
    for (std::size_t i = 1; i < fields.size(); ++i) {
        const auto equals = fields[i].find('=');
        if (equals == std::string::npos) {
            continue;
        }
        auto name = lower_ascii(trim_ascii(std::string_view(fields[i]).substr(0, equals)));
        auto value = unquote(fields[i].substr(equals + 1));
        bool encoded = false;
        int index = 0;
        if (name.ends_with("*")) {
            encoded = true;
            name.pop_back();
        }
        if (const auto star = name.find('*'); star != std::string::npos) {
            const auto digits = name.substr(star + 1);
            if (!digits.empty() && digits.size() < 4 && digits.find_first_not_of("0123456789") == std::string::npos) {
                index = std::stoi(digits);
            }
            name.resize(star);
        }
        segments[name][index] = {std::move(value), encoded};
    }
    for (auto& [name, parts] : segments) {
        std::string charset;
        std::string bytes;
        bool any_encoded = false;
        for (auto& [index, segment] : parts) {
            auto value = std::string_view(segment.value);
            if (segment.encoded) {
                any_encoded = true;
                if (index == 0) {
                    const auto first = value.find('\'');
                    const auto second = first == std::string_view::npos ? std::string_view::npos : value.find('\'', first + 1);
                    if (second != std::string_view::npos) {
                        charset = std::string(value.substr(0, first));
                        value = value.substr(second + 1);
                    }
                }
                for (std::size_t i = 0; i < value.size(); ++i) {
                    if (value[i] == '%' && i + 2 < value.size() && hex_digit(value[i + 1]) >= 0 &&
                        hex_digit(value[i + 2]) >= 0) {
                        bytes += static_cast<char>(hex_digit(value[i + 1]) * 16 + hex_digit(value[i + 2]));
                        i += 2;
                    } else {
                        bytes += value[i];
                    }
                }
            } else {
                bytes += value;
            }
        }
        result.parameters[name] = any_encoded && !charset.empty() ? decode_charset(bytes, charset) : decode_header(bytes);
    }
    return result;
}

std::string decode_transfer(std::string_view body, const Headers& headers) {
    const auto* encoding = header(headers, "content-transfer-encoding");
    const auto name = encoding ? lower_ascii(trim_ascii(*encoding)) : std::string{};
    if (name == "base64") {
        return base64_decode(body);
    }
    if (name == "quoted-printable") {
        return quoted_printable(body, false);
    }
    return std::string(body);
}

std::string normalize_newlines(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            result += '\n';
            if (i + 1 < text.size() && text[i + 1] == '\n') {
                ++i;
            }
        } else {
            result += text[i];
        }
    }
    return result;
}

// RFC 3676: a line ending with a space continues on the next one.
std::string unflow(std::string_view text, bool delete_space) {
    std::string result;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        auto end = text.find('\n', pos);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        auto line = text.substr(pos, end - pos);
        if (line.starts_with(" ")) {
            line.remove_prefix(1); // space-stuffing
        }
        const bool flowed = line.ends_with(" ") && line != "-- ";
        if (flowed && delete_space) {
            line.remove_suffix(1);
        }
        result += line;
        if (!flowed && end < text.size()) {
            result += '\n';
        }
        pos = end + 1;
    }
    return result;
}

struct Context {
    Blocks blocks;
    ExtractedText* result{};
    std::string encoding;
    std::size_t parts{};
    bool undeclared_legacy{}; // 8-bit text without a charset that is not UTF-8
};

std::vector<std::string_view> split_multipart(std::string_view body, std::string_view boundary) {
    std::vector<std::string_view> parts;
    const auto delimiter = "--" + std::string(boundary);
    std::optional<std::size_t> part_start;
    std::size_t pos = 0;
    while (pos < body.size() && parts.size() < max_parts) {
        auto end = body.find('\n', pos);
        const auto next = end == std::string_view::npos ? body.size() : end + 1;
        auto line = body.substr(pos, (end == std::string_view::npos ? body.size() : end) - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        while (!line.empty() && is_space(line.back())) {
            line.remove_suffix(1);
        }
        if (line.starts_with(delimiter)) {
            const auto rest = line.substr(delimiter.size());
            if (rest.empty() || rest == "--") {
                if (part_start) {
                    // The line break before the delimiter belongs to the delimiter.
                    auto stop = pos;
                    if (stop > *part_start && body[stop - 1] == '\n') {
                        --stop;
                    }
                    if (stop > *part_start && body[stop - 1] == '\r') {
                        --stop;
                    }
                    parts.push_back(body.substr(*part_start, stop - *part_start));
                }
                if (rest == "--") {
                    return parts;
                }
                part_start = next;
            }
        }
        pos = next;
    }
    if (part_start && *part_start < body.size()) {
        parts.push_back(body.substr(*part_start)); // missing closing delimiter
    }
    return parts;
}

std::string part_name(const ContentType& type, const ContentType& disposition) {
    if (const auto found = disposition.parameters.find("filename"); found != disposition.parameters.end() && !found->second.empty()) {
        return found->second;
    }
    if (const auto found = type.parameters.find("name"); found != type.parameters.end() && !found->second.empty()) {
        return found->second;
    }
    return {};
}

void process(const Entity& entity, const std::string& path, int depth, Context& context);

void process_text(std::string_view body, const Headers& headers, const ContentType& type, const std::string& path,
                  Context& context) {
    const auto bytes = decode_transfer(body, headers);
    const auto charset_found = type.parameters.find("charset");
    const auto charset = charset_found == type.parameters.end() ? std::string{} : charset_found->second;
    std::string text;
    std::string label;
    const bool valid = valid_utf8(bytes);
    const bool eight_bit = std::any_of(bytes.begin(), bytes.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
    if (auto converted = convert_charset(bytes, charset.empty() ? "us-ascii" : charset)) {
        text = std::move(*converted);
        label = charset.empty() ? "US-ASCII" : charset_label(charset);
        if (label == "US-ASCII" || label == "ISO-8859-1" || label == "Windows-1252") {
            // Latin labels keep valid UTF-8 as UTF-8 (mislabelled mail is common).
            if (valid && eight_bit) {
                label = "UTF-8";
            } else if (!valid && label == "US-ASCII") {
                label = "Windows-1252";
                context.undeclared_legacy = true;
            }
        }
    } else {
        text = raw_header_text(bytes);
        label = valid_utf8(bytes) ? "UTF-8" : "Windows-1252";
        add_warning(*context.result, "Unknown charset \"" + sanitize_utf8(charset) + "\" in part " + path +
                                         "; it was decoded as " + label + ".");
    }
    if (context.encoding.empty()) {
        context.encoding = label;
    }
    text = normalize_newlines(text);
    if (type.value == "text/html") {
        std::size_t hidden = 0;
        text = html_to_text(text, hidden);
        if (hidden > 0) {
            add_warning(*context.result, std::to_string(hidden) +
                                             " hidden HTML elements (hidden attribute or display:none) are not included.");
        }
    } else if (const auto format = type.parameters.find("format");
               format != type.parameters.end() && lower_ascii(format->second) == "flowed") {
        const auto delsp = type.parameters.find("delsp");
        text = unflow(text, delsp != type.parameters.end() && lower_ascii(delsp->second) == "yes");
    }
    context.blocks.emplace_back(std::move(text), path.empty() ? "body" : "part " + path);
}

int score(const Entity& entity) {
    const auto* value = header(entity.headers, "content-type");
    const auto type = parse_parameters(value ? *value : std::string_view{}, "text/plain").value;
    if (type == "text/plain") {
        return 3;
    }
    if (type.starts_with("multipart/")) {
        return 2;
    }
    if (type == "text/html") {
        return 1;
    }
    return 0;
}

void process(const Entity& entity, const std::string& path, int depth, Context& context) {
    if (depth > max_depth || ++context.parts > max_parts) {
        add_warning(*context.result, "The message is nested too deeply; some parts were not read.");
        return;
    }
    const auto* type_header = header(entity.headers, "content-type");
    const auto type = parse_parameters(type_header ? *type_header : std::string_view{}, "text/plain");
    const auto* disposition_header = header(entity.headers, "content-disposition");
    const auto disposition = parse_parameters(disposition_header ? *disposition_header : std::string_view{}, "");
    const auto name = part_name(type, disposition);
    const auto child_path = [&](std::size_t index) {
        return (path.empty() ? "" : path + ".") + std::to_string(index + 1);
    };

    if (type.value.starts_with("multipart/")) {
        const auto boundary = type.parameters.find("boundary");
        if (boundary == type.parameters.end() || boundary->second.empty()) {
            add_warning(*context.result, "A multipart part has no boundary; it was read as plain text.");
            ContentType plain{"text/plain", {}};
            process_text(entity.body, entity.headers, plain, path, context);
            return;
        }
        const auto parts = split_multipart(entity.body, boundary->second);
        std::vector<Entity> children;
        for (const auto part : parts) {
            children.push_back(parse_entity(part, false));
        }
        if (type.value == "multipart/alternative" && !children.empty()) {
            std::size_t best = 0;
            for (std::size_t i = 1; i < children.size(); ++i) {
                if (score(children[i]) > score(children[best])) {
                    best = i;
                }
            }
            process(children[best], child_path(best), depth + 1, context);
            return;
        }
        for (std::size_t i = 0; i < children.size(); ++i) {
            process(children[i], child_path(i), depth + 1, context);
        }
        return;
    }

    const bool text = type.value == "text/plain" || type.value == "text/html" ||
                      (type.value.starts_with("text/") && type.value != "text/calendar" && type.value != "text/x-vcard" &&
                       type.value != "text/vcard" && type.value != "text/csv");
    const bool attachment = disposition.value == "attachment" || !text || (!name.empty() && type.value != "text/plain" &&
                                                                           type.value != "text/html");
    if (attachment) {
        const auto size = decode_transfer(entity.body, entity.headers).size();
        add_warning(*context.result, "Attachment not analyzed: " + (name.empty() ? std::string("unnamed") : sanitize_utf8(name)) +
                                         " (" + sanitize_utf8(type.value) + ", " + std::to_string(size) +
                                         (size == 1 ? " byte)" : " bytes)"));
        return;
    }
    process_text(entity.body, entity.headers, type, path, context);
}

std::string metadata_key(std::string_view name) {
    static const std::array<std::pair<std::string_view, std::string_view>, 26> keys{{
        {"from", "from"}, {"to", "to"}, {"cc", "cc"}, {"bcc", "bcc"}, {"reply-to", "reply_to"},
        {"sender", "sender"}, {"return-path", "return_path"}, {"date", "date"}, {"subject", "subject"},
        {"message-id", "message_id"}, {"in-reply-to", "in_reply_to"}, {"references", "references"},
        {"received", "received"}, {"x-mailer", "x_mailer"}, {"user-agent", "user_agent"},
        {"x-originating-ip", "x_originating_ip"}, {"organization", "organization"},
        {"authentication-results", "authentication_results"}, {"received-spf", "received_spf"},
        {"dkim-signature", "dkim_signature"}, {"delivered-to", "delivered_to"}, {"thread-topic", "thread_topic"},
        {"x-priority", "x_priority"}, {"importance", "importance"}, {"content-language", "language"},
        {"x-ms-has-attach", "x_ms_has_attach"}}};
    for (const auto& [header_name, key] : keys) {
        if (name == header_name) {
            return std::string(key);
        }
    }
    return {};
}

class EmailExtractor final : public TextExtractor {
public:
    std::string id() const override { return "email"; }
    std::string version() const override { return "1"; }

    ExtractedText extract(std::string_view bytes) const override {
        auto data = bytes;
        if (data.starts_with("\xEF\xBB\xBF")) {
            data.remove_prefix(3);
        }
        const auto message = parse_entity(data, true);
        static constexpr std::array<std::string_view, 9> typical{"from", "to", "date", "subject", "message-id",
                                                                 "received", "mime-version", "return-path", "delivered-to"};
        const bool email = std::any_of(message.headers.begin(), message.headers.end(), [](const auto& item) {
            return std::find(typical.begin(), typical.end(), item.first) != typical.end();
        });
        if (!email) {
            throw std::invalid_argument("Not an e-mail message (no RFC 5322 headers)");
        }
        ExtractedText result;
        for (const auto& [name, value] : message.headers) {
            const auto key = metadata_key(name);
            if (key.empty()) {
                continue;
            }
            if (key == "received" || key == "dkim_signature" || key == "authentication_results" || key == "received_spf") {
                std::string compact;
                bool space = false;
                for (const auto c : raw_header_text(value)) {
                    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        space = true;
                    } else {
                        if (space && !compact.empty()) {
                            compact += ' ';
                        }
                        space = false;
                        compact += c;
                    }
                }
                add_metadata(result, key, compact);
            } else {
                add_metadata(result, key, decode_header(value));
            }
        }
        Context context;
        context.result = &result;
        process(message, "", 0, context);
        assemble(result, context.blocks);
        result.encoding = context.encoding.empty() ? "US-ASCII" : context.encoding;
        if (context.undeclared_legacy) {
            result.warnings.push_back("The message is not valid UTF-8 and was decoded as Windows-1252.");
        }
        return result;
    }
};

} // namespace

std::unique_ptr<TextExtractor> make_email_extractor() { return std::make_unique<EmailExtractor>(); }

} // namespace cytextlab
