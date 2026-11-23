#include "cytextlab/forensics.hpp"

#include <unicode/normalizer2.h>
#include <unicode/uchar.h>
#include <unicode/unistr.h>
#include <unicode/uscript.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace cytextlab {
namespace {

// ---- Shared helpers ---------------------------------------------------------------------------------

struct Point {
    UChar32 cp;
    Span span;
};

std::vector<Point> points(std::string_view text) {
    std::vector<Point> result;
    result.reserve(text.size());
    const auto* bytes = reinterpret_cast<const uint8_t*>(text.data());
    const auto length = static_cast<int32_t>(text.size());
    for (int32_t index = 0; index < length;) {
        const auto begin = index;
        UChar32 point;
        U8_NEXT(bytes, index, length, point);
        if (point < 0) {
            throw std::invalid_argument("Invalid UTF-8");
        }
        result.push_back({point, {static_cast<std::size_t>(begin), static_cast<std::size_t>(index)}});
    }
    return result;
}

void append_utf8(std::string& out, UChar32 cp) {
    const auto value = static_cast<std::uint32_t>(cp);
    if (value < 0x80) {
        out += static_cast<char>(value);
    } else if (value < 0x800) {
        out += static_cast<char>(0xC0 | (value >> 6));
        out += static_cast<char>(0x80 | (value & 0x3F));
    } else if (value < 0x10000) {
        out += static_cast<char>(0xE0 | (value >> 12));
        out += static_cast<char>(0x80 | ((value >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (value & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (value >> 18));
        out += static_cast<char>(0x80 | ((value >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((value >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (value & 0x3F));
    }
}

std::string utf8(UChar32 cp) {
    std::string result;
    append_utf8(result, cp);
    return result;
}

bool printable_point(UChar32 cp) {
    return cp == '\t' || cp == '\n' || cp == '\r' || (u_isprint(cp) && cp != 0xFFFD);
}

std::string hex(std::string_view bytes) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (const auto c : bytes) {
        if (!result.empty()) {
            result += ' ';
        }
        const auto byte = static_cast<unsigned char>(c);
        result += digits[byte >> 4];
        result += digits[byte & 0x0F];
    }
    return result;
}

struct Inspection {
    std::string readable; // the bytes, with '.' for invalid or non-printable characters
    double ratio{};       // share of bytes that belong to valid, printable UTF-8 characters
};

Inspection inspect_bytes(std::string_view bytes) {
    Inspection result;
    if (bytes.empty()) {
        return result;
    }
    const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
    const auto length = static_cast<int32_t>(bytes.size());
    std::size_t good{};
    for (int32_t index = 0; index < length;) {
        const auto begin = index;
        UChar32 point;
        U8_NEXT(data, index, length, point);
        if (point >= 0 && printable_point(point)) {
            good += static_cast<std::size_t>(index - begin);
            result.readable.append(bytes.substr(static_cast<std::size_t>(begin), static_cast<std::size_t>(index - begin)));
        } else {
            result.readable += '.';
        }
    }
    result.ratio = static_cast<double>(good) / static_cast<double>(bytes.size());
    return result;
}

struct Rendered {
    std::string text;
    bool printable{};
};

// UTF-8 when at least `threshold` of the bytes are printable text, otherwise hexadecimal bytes.
Rendered render(std::string_view bytes, double threshold = 1.0) {
    auto inspection = inspect_bytes(bytes);
    if (!bytes.empty() && inspection.ratio >= threshold) {
        return {std::move(inspection.readable), true};
    }
    return {hex(bytes), false};
}

bool ascii_alnum(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return c - 'A' + 10;
}

bool horizontal_space(UChar32 cp) {
    return cp == ' ' || cp == 0x00A0 || cp == 0x202F;
}

// ---- Hidden payloads --------------------------------------------------------------------------------

bool zero_width(UChar32 cp) {
    return cp == 0x200B || cp == 0x200C || cp == 0x200D || cp == 0x2060 || cp == 0xFEFF;
}

const char* zero_width_name(UChar32 cp) {
    switch (cp) {
    case 0x200B: return "ZWSP";
    case 0x200C: return "ZWNJ";
    case 0x200D: return "ZWJ";
    case 0x2060: return "WJ";
    default: return "ZWNBSP";
    }
}

bool variation_selector(UChar32 cp) {
    return (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0xE0100 && cp <= 0xE01EF);
}

bool pictographic(UChar32 cp) {
    return u_hasBinaryProperty(cp, UCHAR_EXTENDED_PICTOGRAPHIC);
}

// What may precede the ZWJ of an emoji sequence: a pictograph, a skin tone modifier or an emoji selector.
bool emoji_end(UChar32 cp) {
    return pictographic(cp) || u_hasBinaryProperty(cp, UCHAR_EMOJI_MODIFIER) || cp == 0xFE0F || cp == 0x20E3;
}

// A letter of a script that legitimately uses ZWJ and ZWNJ (Arabic, Persian, Indic scripts...).
bool joining_script_letter(UChar32 cp) {
    if (!u_isalpha(cp)) {
        return false;
    }
    UErrorCode status = U_ZERO_ERROR;
    const auto script = uscript_getScript(cp, &status);
    return U_SUCCESS(status) && script != USCRIPT_LATIN && script != USCRIPT_COMMON && script != USCRIPT_INHERITED &&
           script != USCRIPT_GREEK && script != USCRIPT_CYRILLIC;
}

struct Candidate {
    std::string bytes;
    std::string encoding;
    double ratio{-2};
};

// Keeps the reading with the most printable result; `penalty` lowers readings that leave carriers unused.
void consider(Candidate& best, std::string bytes, std::string encoding, double penalty) {
    if (bytes.size() < 2) {
        return;
    }
    const auto ratio = inspect_bytes(bytes).ratio - penalty;
    if (ratio > best.ratio) {
        best = {std::move(bytes), std::move(encoding), ratio};
    }
}

std::optional<Candidate> decode_zero_width(const std::vector<UChar32>& symbols) {
    std::vector<std::pair<std::size_t, UChar32>> counts;
    for (const auto cp : symbols) {
        auto found = std::find_if(counts.begin(), counts.end(), [cp](const auto& item) { return item.second == cp; });
        if (found == counts.end()) {
            counts.push_back({1, cp});
        } else {
            ++found->first;
        }
    }
    if (counts.size() < 2) {
        return std::nullopt;
    }
    std::stable_sort(counts.begin(), counts.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    Candidate best;
    // Two symbols as bits, 8-bit groups, most significant bit first.
    for (const bool swap : {false, true}) {
        const auto zero = counts[swap ? 1 : 0].second;
        const auto one = counts[swap ? 0 : 1].second;
        std::string bytes;
        unsigned value{};
        int bits{};
        std::size_t ignored{};
        for (const auto cp : symbols) {
            if (cp != zero && cp != one) {
                ++ignored;
                continue;
            }
            value = (value << 1) | (cp == one ? 1U : 0U);
            if (++bits == 8) {
                bytes += static_cast<char>(value);
                value = 0;
                bits = 0;
            }
        }
        const auto penalty = static_cast<double>(ignored) / static_cast<double>(symbols.size()) + (bits != 0 ? 0.1 : 0.0);
        consider(best, std::move(bytes),
                 std::string(zero_width_name(zero)) + "=0 " + zero_width_name(one) + "=1, MSB first, 8 bits per byte",
                 penalty);
    }
    // Three symbols: one separates characters, the two others give each character's code in binary.
    if (counts.size() >= 3) {
        for (std::size_t separator = 0; separator < 3; ++separator) {
            std::array<UChar32, 2> bit_symbols{};
            std::size_t n{};
            for (std::size_t i = 0; i < 3; ++i) {
                if (i != separator) {
                    bit_symbols[n++] = counts[i].second;
                }
            }
            const auto split = counts[separator].second;
            for (const bool swap : {false, true}) {
                const auto zero = bit_symbols[swap ? 1 : 0];
                const auto one = bit_symbols[swap ? 0 : 1];
                std::string text;
                bool valid = true;
                std::uint32_t value{};
                int bits{};
                const auto flush = [&] {
                    if (bits == 0) {
                        return;
                    }
                    if (bits > 21 || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
                        valid = false;
                    } else {
                        append_utf8(text, static_cast<UChar32>(value));
                    }
                    value = 0;
                    bits = 0;
                };
                for (const auto cp : symbols) {
                    if (cp == split) {
                        flush();
                    } else if (cp == zero || cp == one) {
                        value = (value << 1) | (cp == one ? 1U : 0U);
                        ++bits;
                    }
                }
                flush();
                if (valid) {
                    consider(best, std::move(text),
                             std::string(zero_width_name(zero)) + "=0 " + zero_width_name(one) + "=1, " +
                                 zero_width_name(split) + " separates characters, MSB first",
                             static_cast<double>(symbols.size() - counts[0].first - counts[1].first - counts[2].first) /
                                 static_cast<double>(symbols.size()));
                }
            }
        }
    }
    if (best.ratio < -1) {
        return std::nullopt;
    }
    return best;
}

HiddenPayload make_payload(PayloadScheme scheme, Span span, std::size_t carriers, std::string_view bytes,
                           std::string encoding) {
    auto rendered = render(bytes);
    return {scheme, span, carriers, std::move(rendered.text), rendered.printable, std::move(encoding)};
}

void unicode_tag_payloads(const std::vector<Point>& pts, std::vector<HiddenPayload>& result) {
    const auto tag = [](UChar32 cp) { return cp >= 0xE0000 && cp <= 0xE007F; };
    for (std::size_t i = 0; i < pts.size();) {
        if (!tag(pts[i].cp)) {
            ++i;
            continue;
        }
        auto j = i;
        std::string bytes;
        std::size_t carriers{};
        while (j < pts.size() && tag(pts[j].cp)) {
            if (pts[j].cp != 0xE0001 && pts[j].cp != 0xE007F) {
                bytes += static_cast<char>(pts[j].cp - 0xE0000);
                ++carriers;
            }
            ++j;
        }
        // Emoji subdivision flags (England, Scotland, Wales...) are a black flag, a short lowercase region code
        // in tag characters and a cancel tag.
        const bool flag = i > 0 && pts[i - 1].cp == 0x1F3F4 && pts[j - 1].cp == 0xE007F && bytes.size() <= 7 &&
                          std::all_of(bytes.begin(), bytes.end(),
                                      [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); });
        if (!flag && bytes.size() >= 2) {
            result.push_back(make_payload(PayloadScheme::unicode_tags, {pts[i].span.begin, pts[j - 1].span.end}, carriers,
                                          bytes, "tag character = ASCII code + U+E0000"));
        }
        i = j;
    }
}

void zero_width_payloads(const std::vector<Point>& pts, std::vector<HiddenPayload>& result) {
    // Zero-width characters that have an ordinary role are left out: ZWJ inside emoji sequences, ZWJ and ZWNJ
    // between letters of joining scripts, and a byte order mark at the very start.
    std::vector<std::size_t> carriers;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const auto cp = pts[i].cp;
        if (!zero_width(cp) || (cp == 0xFEFF && i == 0)) {
            continue;
        }
        if ((cp == 0x200D || cp == 0x200C) && i > 0 && i + 1 < pts.size()) {
            const auto before = pts[i - 1].cp, after = pts[i + 1].cp;
            if ((cp == 0x200D && emoji_end(before) && pictographic(after)) ||
                (joining_script_letter(before) && joining_script_letter(after))) {
                continue;
            }
        }
        carriers.push_back(i);
    }
    const auto symbols_of = [&](std::size_t from, std::size_t to) {
        std::vector<UChar32> symbols;
        for (auto k = from; k < to; ++k) {
            symbols.push_back(pts[carriers[k]].cp);
        }
        return symbols;
    };
    // Contiguous runs.
    std::size_t runs{}, reported{};
    for (std::size_t first = 0; first < carriers.size();) {
        auto last = first + 1;
        while (last < carriers.size() && carriers[last] == carriers[last - 1] + 1) {
            ++last;
        }
        ++runs;
        if (last - first >= 8) {
            if (const auto decoded = decode_zero_width(symbols_of(first, last))) {
                const auto rendered = render(decoded->bytes);
                // Undecodable runs are kept only when long enough to be deliberate.
                if (rendered.printable || last - first >= 32) {
                    reported += last - first;
                    result.push_back({PayloadScheme::zero_width_binary,
                                      {pts[carriers[first]].span.begin, pts[carriers[last - 1]].span.end}, last - first,
                                      rendered.text, rendered.printable, decoded->encoding});
                }
            }
        }
        first = last;
    }
    // The characters may also be spread through the text: read all of them in order as one stream.
    // Skipped when the runs already reported hold most of the characters.
    if (runs > 1 && carriers.size() >= 16 && reported * 2 < carriers.size()) {
        if (const auto decoded = decode_zero_width(symbols_of(0, carriers.size()))) {
            const auto rendered = render(decoded->bytes);
            if (rendered.printable) {
                result.push_back({PayloadScheme::zero_width_binary,
                                  {pts[carriers.front()].span.begin, pts[carriers.back()].span.end}, carriers.size(),
                                  rendered.text, true, decoded->encoding + ", read across the whole text"});
            }
        }
    }
}

void variation_selector_payloads(const std::vector<Point>& pts, std::vector<HiddenPayload>& result) {
    for (std::size_t i = 0; i < pts.size();) {
        if (!variation_selector(pts[i].cp)) {
            ++i;
            continue;
        }
        auto j = i;
        std::string bytes;
        while (j < pts.size() && variation_selector(pts[j].cp)) {
            const auto cp = pts[j].cp;
            bytes += static_cast<char>(cp <= 0xFE0F ? cp - 0xFE00 : cp - 0xE0100 + 16);
            ++j;
        }
        if (bytes.size() >= 2) {
            auto payload = make_payload(PayloadScheme::variation_selectors, {pts[i].span.begin, pts[j - 1].span.end},
                                        j - i, bytes, "VS1-VS16 = bytes 0-15, VS17-VS256 = bytes 16-255");
            // Doubled emoji selectors happen by accident; undecodable runs must be long to count.
            if (payload.printable || bytes.size() >= 8) {
                result.push_back(std::move(payload));
            }
        }
        i = j;
    }
}

void whitespace_payloads(std::string_view text, std::vector<HiddenPayload>& result) {
    std::vector<Span> runs;
    for (std::size_t start = 0; start <= text.size();) {
        auto end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        auto content_end = end;
        if (content_end > start && text[content_end - 1] == '\r') {
            --content_end;
        }
        auto run_begin = content_end;
        while (run_begin > start && (text[run_begin - 1] == ' ' || text[run_begin - 1] == '\t')) {
            --run_begin;
        }
        if (run_begin < content_end) {
            runs.push_back({run_begin, content_end});
        }
        if (end == text.size()) {
            break;
        }
        start = end + 1;
    }
    if (runs.size() < 8) {
        return;
    }
    std::string bytes;
    unsigned value{};
    int bits{};
    bool spaces{}, tabs{};
    std::size_t characters{};
    for (const auto run : runs) {
        characters += run.end - run.begin;
        for (auto k = run.begin; k < run.end; ++k) {
            const bool one = text[k] == '\t';
            (one ? tabs : spaces) = true;
            value = (value << 1) | (one ? 1U : 0U);
            if (++bits == 8) {
                bytes += static_cast<char>(value);
                value = 0;
                bits = 0;
            }
        }
    }
    if (!spaces || !tabs || bytes.size() < 2) {
        return;
    }
    auto payload = make_payload(PayloadScheme::whitespace_binary, {runs.front().begin, runs.back().end}, characters,
                                bytes, "trailing space=0 tab=1, MSB first, 8 bits per byte");
    // Editors leave stray trailing whitespace: undecodable bits must be plentiful to count.
    if (payload.printable || (runs.size() >= 16 && bytes.size() >= 8)) {
        result.push_back(std::move(payload));
    }
}

// ---- Encoding anomalies -----------------------------------------------------------------------------

// The Windows-1252 byte that displays as this code point, if any (undefined bytes map to C1 controls).
std::optional<unsigned char> windows_1252_byte(UChar32 cp) {
    if (cp < 0x80 || (cp >= 0xA0 && cp <= 0xFF) || cp == 0x81 || cp == 0x8D || cp == 0x8F || cp == 0x90 ||
        cp == 0x9D) {
        return static_cast<unsigned char>(cp);
    }
    static constexpr std::array<std::pair<UChar32, unsigned char>, 27> table{{
        {0x20AC, 0x80}, {0x201A, 0x82}, {0x0192, 0x83}, {0x201E, 0x84}, {0x2026, 0x85}, {0x2020, 0x86},
        {0x2021, 0x87}, {0x02C6, 0x88}, {0x2030, 0x89}, {0x0160, 0x8A}, {0x2039, 0x8B}, {0x0152, 0x8C},
        {0x017D, 0x8E}, {0x2018, 0x91}, {0x2019, 0x92}, {0x201C, 0x93}, {0x201D, 0x94}, {0x2022, 0x95},
        {0x2013, 0x96}, {0x2014, 0x97}, {0x02DC, 0x98}, {0x2122, 0x99}, {0x0161, 0x9A}, {0x203A, 0x9B},
        {0x0153, 0x9C}, {0x017E, 0x9E}, {0x0178, 0x9F},
    }};
    for (const auto& [point, byte] : table) {
        if (point == cp) {
            return byte;
        }
    }
    return std::nullopt;
}

// Characters that UTF-8 mojibake typically stands for: Latin letters, punctuation, symbols and emoji.
bool plausible_mojibake_target(UChar32 cp) {
    return (cp >= 0xA0 && cp <= 0x24F) || (cp >= 0x2000 && cp <= 0x206F) || cp == 0x20AC ||
           (cp >= 0x2100 && cp <= 0x214F) || (cp >= 0x1F000 && cp <= 0x1FAFF);
}

std::string join_counts(const std::vector<std::pair<std::string, std::size_t>>& counts) {
    std::string result;
    for (const auto& [name, count] : counts) {
        if (count == 0) {
            continue;
        }
        if (!result.empty()) {
            result += ", ";
        }
        result += std::to_string(count) + " " + name;
    }
    return result;
}

std::string plural(std::size_t count, std::string_view singular, std::string_view plural_form) {
    return std::to_string(count) + " " + std::string(count == 1 ? singular : plural_form);
}

// ---- Typography -------------------------------------------------------------------------------------

struct GroupBuilder {
    TypographyGroup group;
    GroupBuilder(std::string id, std::string label, std::vector<std::pair<std::string, std::string>> variants) {
        group.id = std::move(id);
        group.label = std::move(label);
        for (auto& [variant_label, sample] : variants) {
            group.variants.push_back({std::move(variant_label), std::move(sample), {}});
        }
    }
    void add(std::size_t variant, Span span) { group.variants[variant].spans.push_back(span); }
    void finish(std::vector<TypographyGroup>& result) {
        std::erase_if(group.variants, [](const TypographyVariant& variant) { return variant.spans.empty(); });
        if (!group.variants.empty()) {
            group.mixed = group.variants.size() > 1;
            result.push_back(std::move(group));
        }
    }
};

bool ascii_digit(UChar32 cp) {
    return cp >= '0' && cp <= '9';
}

// ---- Encoded blocks ---------------------------------------------------------------------------------

struct Claims {
    std::vector<Span> spans;
    [[nodiscard]] bool overlaps(Span span) const {
        return std::any_of(spans.begin(), spans.end(),
                           [span](Span other) { return span.begin < other.end && other.begin < span.end; });
    }
};

// A run boundary: not an ASCII letter or digit, and not part of a non-ASCII word.
bool boundary_before(std::string_view text, std::size_t position) {
    if (position == 0) {
        return true;
    }
    const auto c = text[position - 1];
    return !ascii_alnum(c) && (static_cast<unsigned char>(c) < 0x80);
}

bool boundary_after(std::string_view text, std::size_t position) {
    if (position >= text.size()) {
        return true;
    }
    const auto c = text[position];
    return !ascii_alnum(c) && (static_cast<unsigned char>(c) < 0x80);
}

std::optional<std::string> base64_decode(std::string_view digits, bool url_safe) {
    const auto value = [url_safe](char c) -> int {
        if (c >= 'A' && c <= 'Z') {
            return c - 'A';
        }
        if (c >= 'a' && c <= 'z') {
            return c - 'a' + 26;
        }
        if (c >= '0' && c <= '9') {
            return c - '0' + 52;
        }
        if (c == (url_safe ? '-' : '+')) {
            return 62;
        }
        if (c == (url_safe ? '_' : '/')) {
            return 63;
        }
        return -1;
    };
    if (digits.size() % 4 == 1) {
        return std::nullopt;
    }
    std::string bytes;
    std::uint32_t buffer{};
    int bits{};
    for (const auto c : digits) {
        const auto v = value(c);
        if (v < 0) {
            return std::nullopt;
        }
        buffer = (buffer << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes += static_cast<char>((buffer >> bits) & 0xFF);
        }
    }
    return bytes;
}

bool inside_url(std::string_view text, std::size_t position) {
    auto start = position;
    while (start > 0 && text[start - 1] != ' ' && text[start - 1] != '\n' && text[start - 1] != '\t' &&
           text[start - 1] != '\r') {
        --start;
    }
    const auto word = text.substr(start, position - start);
    return word.find("://") != std::string_view::npos || word.find("www.") != std::string_view::npos;
}

void url_blocks(std::string_view text, Claims& claims, std::vector<EncodedBlock>& result) {
    for (std::size_t i = 0; i < text.size();) {
        const auto visible = [&](std::size_t k) {
            const auto c = static_cast<unsigned char>(text[k]);
            return c > 0x20 && c < 0x7F;
        };
        if (!visible(i)) {
            ++i;
            continue;
        }
        auto j = i;
        while (j < text.size() && visible(j)) {
            ++j;
        }
        auto end = j;
        while (end > i && std::string_view(".,;:!?)").find(text[end - 1]) != std::string_view::npos) {
            --end;
        }
        std::size_t escapes{};
        std::string bytes;
        for (auto k = i; k < end; ++k) {
            if (text[k] == '%' && k + 2 < end && hex_digit(text[k + 1]) && hex_digit(text[k + 2])) {
                bytes += static_cast<char>(hex_value(text[k + 1]) * 16 + hex_value(text[k + 2]));
                ++escapes;
                k += 2;
            } else {
                bytes += text[k];
            }
        }
        if (escapes >= 3) {
            auto rendered = render(bytes);
            const Span span{i, end};
            if (!claims.overlaps(span)) {
                claims.spans.push_back(span);
                result.push_back({span, "url", std::move(rendered.text), rendered.printable});
            }
        }
        i = j;
    }
}

void binary_blocks(std::string_view text, Claims& claims, std::vector<EncodedBlock>& result) {
    const auto bit = [](char c) { return c == '0' || c == '1'; };
    for (std::size_t i = 0; i < text.size();) {
        if (!bit(text[i]) || !boundary_before(text, i)) {
            ++i;
            continue;
        }
        auto j = i;
        while (j < text.size() && bit(text[j])) {
            ++j;
        }
        std::string bytes;
        auto end = i;
        if (j - i == 8) {
            // Space-separated groups of eight bits.
            auto k = i;
            while (k + 8 <= text.size() && std::all_of(text.begin() + static_cast<std::ptrdiff_t>(k),
                                                       text.begin() + static_cast<std::ptrdiff_t>(k + 8), bit) &&
                   boundary_after(text, k + 8)) {
                unsigned value{};
                for (auto b = k; b < k + 8; ++b) {
                    value = (value << 1) | (text[b] == '1' ? 1U : 0U);
                }
                bytes += static_cast<char>(value);
                end = k + 8;
                auto next = end;
                while (next < text.size() && text[next] == ' ') {
                    ++next;
                }
                if (next == end || next >= text.size() || !bit(text[next])) {
                    break;
                }
                k = next;
            }
            if (bytes.size() < 4) {
                bytes.clear();
            }
        } else if (j - i >= 32 && (j - i) % 8 == 0 && boundary_after(text, j)) {
            for (auto k = i; k < j; k += 8) {
                unsigned value{};
                for (auto b = k; b < k + 8; ++b) {
                    value = (value << 1) | (text[b] == '1' ? 1U : 0U);
                }
                bytes += static_cast<char>(value);
            }
            end = j;
        }
        if (!bytes.empty()) {
            auto rendered = render(bytes);
            const Span span{i, end};
            if ((rendered.printable || bytes.size() >= 8) && !claims.overlaps(span)) {
                claims.spans.push_back(span);
                result.push_back({span, "binary", std::move(rendered.text), rendered.printable});
            }
            i = end;
        } else {
            i = j;
        }
    }
}

void decimal_blocks(std::string_view text, Claims& claims, std::vector<EncodedBlock>& result) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    for (std::size_t i = 0; i < text.size();) {
        if (!digit(text[i]) || !boundary_before(text, i) || (i > 0 && (text[i - 1] == '.' || text[i - 1] == ','))) {
            ++i;
            continue;
        }
        std::vector<unsigned> values;
        auto k = i;
        auto end = i;
        while (k < text.size() && digit(text[k])) {
            auto j = k;
            unsigned value{};
            while (j < text.size() && digit(text[j]) && j - k < 4) {
                value = value * 10 + static_cast<unsigned>(text[j] - '0');
                ++j;
            }
            if (j - k > 3 || (j < text.size() && (digit(text[j]) || !boundary_after(text, j))) || value < 32 ||
                value > 126) {
                break;
            }
            values.push_back(value);
            end = j;
            // Separator: optional spaces, an optional comma, optional spaces; at least one character.
            auto next = j;
            while (next < text.size() && text[next] == ' ') {
                ++next;
            }
            if (next < text.size() && text[next] == ',') {
                ++next;
                while (next < text.size() && text[next] == ' ') {
                    ++next;
                }
            }
            if (next == j) {
                break;
            }
            k = next;
        }
        if (values.size() >= 6) {
            // Sorted lists (page numbers, ages, scores) are numbers, not messages.
            const bool increasing = std::is_sorted(values.begin(), values.end());
            const bool decreasing = std::is_sorted(values.rbegin(), values.rend());
            std::string bytes;
            std::size_t letters{};
            for (const auto value : values) {
                bytes += static_cast<char>(value);
                letters += ascii_alnum(static_cast<char>(value)) || value == ' ';
            }
            const Span span{i, end};
            if (!increasing && !decreasing && letters * 2 >= values.size() && !claims.overlaps(span)) {
                claims.spans.push_back(span);
                result.push_back({span, "decimal", bytes, true});
            }
        }
        i = std::max(end, i + 1);
    }
}

void hex_blocks(std::string_view text, Claims& claims, std::vector<EncodedBlock>& result) {
    for (std::size_t i = 0; i < text.size();) {
        if (!hex_digit(text[i]) || !boundary_before(text, i)) {
            ++i;
            continue;
        }
        auto j = i;
        while (j < text.size() && hex_digit(text[j])) {
            ++j;
        }
        if (!boundary_after(text, j)) {
            i = j;
            while (i < text.size() && ascii_alnum(text[i])) {
                ++i;
            }
            continue;
        }
        std::string digits;
        auto end = i;
        if (j - i == 2) {
            // Byte pairs separated by single spaces.
            auto k = i;
            std::string pairs;
            while (true) {
                pairs.append(text.substr(k, 2));
                end = k + 2;
                if (end + 3 <= text.size() && text[end] == ' ' && hex_digit(text[end + 1]) && hex_digit(text[end + 2]) &&
                    boundary_after(text, end + 3)) {
                    k = end + 1;
                } else {
                    break;
                }
            }
            if (pairs.size() >= 16) {
                digits = std::move(pairs);
            }
        } else if (j - i >= 16 && (j - i) % 2 == 0) {
            digits = std::string(text.substr(i, j - i));
            end = j;
        }
        const bool has_digit = std::any_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
        const bool has_letter = std::any_of(digits.begin(), digits.end(), [](char c) { return c > '9'; });
        if (!digits.empty() && has_digit) {
            std::string bytes;
            for (std::size_t k = 0; k + 1 < digits.size(); k += 2) {
                bytes += static_cast<char>(hex_value(digits[k]) * 16 + hex_value(digits[k + 1]));
            }
            auto rendered = render(bytes);
            const Span span{i, end};
            // Long plain numbers (phone, card, account numbers) are kept only if they decode to text.
            if ((rendered.printable || has_letter) && !claims.overlaps(span)) {
                claims.spans.push_back(span);
                result.push_back({span, "hex", std::move(rendered.text), rendered.printable});
            }
            i = std::max(end, j);
        } else {
            i = std::max(end, j);
        }
    }
}

void base64_blocks(std::string_view text, Claims& claims, std::vector<EncodedBlock>& result) {
    const auto alphabet = [](char c) { return ascii_alnum(c) || c == '+' || c == '/' || c == '-' || c == '_'; };
    for (std::size_t i = 0; i < text.size();) {
        if (!alphabet(text[i])) {
            ++i;
            continue;
        }
        auto j = i;
        while (j < text.size() && alphabet(text[j])) {
            ++j;
        }
        auto k = j;
        while (k < text.size() && text[k] == '=' && k - j < 2) {
            ++k;
        }
        const auto run = text.substr(i, j - i);
        const auto padding = k - j;
        const auto next = i == j ? i + 1 : k;
        const bool before_ok = i == 0 || static_cast<unsigned char>(text[i - 1]) < 0x80;
        const bool after_ok = k >= text.size() ||
                              (static_cast<unsigned char>(text[k]) < 0x80 && !alphabet(text[k]) && text[k] != '=');
        if (!before_ok || !after_ok || run.size() < 16 || claims.overlaps({i, k})) {
            i = next;
            continue;
        }
        const bool standard = run.find_first_of("+/") != std::string_view::npos;
        const bool url_safe = run.find_first_of("-_") != std::string_view::npos;
        const bool has_digit = run.find_first_of("0123456789") != std::string_view::npos;
        const bool has_upper = std::any_of(run.begin(), run.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
        const bool has_lower = std::any_of(run.begin(), run.end(), [](char c) { return c >= 'a' && c <= 'z'; });
        const bool all_hex = std::all_of(run.begin(), run.end(), hex_digit);
        // Ordinary words and identifiers lack mixed case or decode to noise; hexadecimal has its own detector.
        if ((standard && url_safe) || all_hex || !has_upper || !has_lower ||
            (padding > 0 && (run.size() + padding) % 4 != 0)) {
            i = next;
            continue;
        }
        const auto bytes = base64_decode(run, url_safe);
        if (!bytes || bytes->size() < 4) {
            i = next;
            continue;
        }
        const auto inspection = inspect_bytes(*bytes);
        const bool text_like = inspection.ratio >= 0.85;
        // Binary content needs stronger evidence: canonical length, digits, and not a URL path.
        const bool binary_like = !text_like && bytes->size() >= 8 && has_digit && run.size() >= 24 &&
                                 (run.size() + padding) % 4 == 0 && !inside_url(text, i);
        if (text_like || binary_like) {
            const Span span{i, k};
            claims.spans.push_back(span);
            result.push_back({span, "base64", text_like ? inspection.readable : hex(*bytes), text_like});
        }
        i = next;
    }
}

} // namespace

// ---- Public functions -------------------------------------------------------------------------------

std::vector<HiddenPayload> hidden_payloads(const Document& document) {
    const auto text = document.text();
    const auto pts = points(text);
    std::vector<HiddenPayload> result;
    unicode_tag_payloads(pts, result);
    zero_width_payloads(pts, result);
    variation_selector_payloads(pts, result);
    whitespace_payloads(text, result);
    std::stable_sort(result.begin(), result.end(), [](const HiddenPayload& a, const HiddenPayload& b) {
        if (a.printable != b.printable) {
            return a.printable;
        }
        return a.span.begin < b.span.begin;
    });
    return result;
}

std::vector<EncodingAnomaly> encoding_anomalies(const Document& document) {
    const auto text = document.text();
    const auto original = document.original_bytes();
    const auto pts = points(text);
    std::vector<EncodingAnomaly> result;

    // Byte order marks.
    {
        std::string file_bom;
        if (original.starts_with("\xEF\xBB\xBF")) {
            file_bom = "UTF-8";
        } else if (original.starts_with("\xFF\xFE")) {
            file_bom = "UTF-16LE";
        } else if (original.starts_with("\xFE\xFF")) {
            file_bom = "UTF-16BE";
        }
        std::vector<Span> spans;
        for (const auto& point : pts) {
            if (point.cp == 0xFEFF) {
                spans.push_back(point.span);
            }
        }
        if (!file_bom.empty() || !spans.empty()) {
            std::string detail;
            if (!file_bom.empty()) {
                detail = file_bom + " byte order mark at the start of the file";
            }
            if (!spans.empty()) {
                if (!detail.empty()) {
                    detail += "; ";
                }
                detail += plural(spans.size(), "U+FEFF character", "U+FEFF characters") + " in the text";
            }
            result.push_back({AnomalyKind::byte_order_mark, std::move(spans), std::move(detail)});
        }
    }

    // Line endings.
    {
        std::array<std::vector<Span>, 3> kinds; // CRLF, LF, CR
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '\r') {
                if (i + 1 < text.size() && text[i + 1] == '\n') {
                    kinds[0].push_back({i, i + 2});
                    ++i;
                } else {
                    kinds[2].push_back({i, i + 1});
                }
            } else if (text[i] == '\n') {
                kinds[1].push_back({i, i + 1});
            }
        }
        const auto used = std::count_if(kinds.begin(), kinds.end(), [](const auto& spans) { return !spans.empty(); });
        if (used >= 2) {
            std::size_t majority{};
            for (std::size_t k = 1; k < 3; ++k) {
                if (kinds[k].size() > kinds[majority].size()) {
                    majority = k;
                }
            }
            std::vector<Span> spans;
            for (std::size_t k = 0; k < 3; ++k) {
                if (k != majority) {
                    spans.insert(spans.end(), kinds[k].begin(), kinds[k].end());
                }
            }
            std::sort(spans.begin(), spans.end(), [](Span a, Span b) { return a.begin < b.begin; });
            if (spans.size() > 500) {
                spans.resize(500);
            }
            result.push_back({AnomalyKind::mixed_line_endings, std::move(spans),
                              join_counts({{"CRLF", kinds[0].size()}, {"LF", kinds[1].size()}, {"CR", kinds[2].size()}})});
        }
    }

    // Replacement characters.
    {
        std::vector<Span> spans;
        for (const auto& point : pts) {
            if (point.cp == 0xFFFD) {
                spans.push_back(point.span);
            }
        }
        if (!spans.empty()) {
            auto detail = plural(spans.size(), "replacement character", "replacement characters") + " (U+FFFD)";
            result.push_back({AnomalyKind::replacement_character, std::move(spans), std::move(detail)});
        }
    }

    // Mojibake: characters whose Windows-1252 bytes form a UTF-8 sequence for a common character.
    {
        std::vector<Span> spans;
        std::string example;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const auto lead = windows_1252_byte(pts[i].cp);
            if (!lead || *lead < 0xC2 || *lead > 0xF4) {
                continue;
            }
            const std::size_t needed = *lead < 0xE0 ? 1 : *lead < 0xF0 ? 2 : 3;
            std::string bytes(1, static_cast<char>(*lead));
            auto j = i + 1;
            while (j < pts.size() && j - i <= needed) {
                const auto next = windows_1252_byte(pts[j].cp);
                if (!next || *next < 0x80 || *next > 0xBF) {
                    break;
                }
                bytes += static_cast<char>(*next);
                ++j;
            }
            bool found = false;
            std::string target;
            if (bytes.size() == needed + 1) {
                const auto* data = reinterpret_cast<const uint8_t*>(bytes.data());
                int32_t index = 0;
                UChar32 cp;
                U8_NEXT(data, index, static_cast<int32_t>(bytes.size()), cp);
                if (cp >= 0 && index == static_cast<int32_t>(bytes.size()) && plausible_mojibake_target(cp)) {
                    found = true;
                    target = utf8(cp);
                }
            } else if (*lead == 0xE2 && bytes.size() == 2 && static_cast<unsigned char>(bytes[1]) == 0x80) {
                // "â€" whose third byte was lost (often 0x9D, undefined in Windows-1252).
                found = true;
                target = "\xE2\x80\x9D";
                j = i + 2;
            }
            if (found) {
                const Span span{pts[i].span.begin, pts[j - 1].span.end};
                if (example.empty()) {
                    example = "\"" + std::string(text.substr(span.begin, span.end - span.begin)) + "\" for \"" + target +
                              "\"";
                }
                spans.push_back(span);
                i = j - 1;
            }
        }
        if (!spans.empty()) {
            auto detail = plural(spans.size(), "mojibake sequence", "mojibake sequences") +
                          " (UTF-8 read as Windows-1252), e.g. " + example;
            result.push_back({AnomalyKind::mojibake, std::move(spans), std::move(detail)});
        }
    }

    // Null characters.
    {
        std::vector<Span> spans;
        for (const auto& point : pts) {
            if (point.cp == 0) {
                spans.push_back(point.span);
            }
        }
        if (!spans.empty()) {
            auto detail = plural(spans.size(), "null character", "null characters") + " (U+0000)";
            result.push_back({AnomalyKind::null_character, std::move(spans), std::move(detail)});
        }
    }

    // Mixed normalization.
    {
        UErrorCode status = U_ZERO_ERROR;
        const auto* nfc = icu::Normalizer2::getNFCInstance(status);
        const auto* nfd = icu::Normalizer2::getNFDInstance(status);
        if (U_SUCCESS(status)) {
            std::vector<Span> composed, decomposed;
            for (const auto& token : document.tokens()) {
                const auto word = document.view(token.span);
                if (std::all_of(word.begin(), word.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; })) {
                    continue;
                }
                const auto unicode = icu::UnicodeString::fromUTF8(icu::StringPiece(word.data(), static_cast<int32_t>(word.size())));
                UErrorCode check = U_ZERO_ERROR;
                if (!nfc->isNormalized(unicode, check)) {
                    decomposed.push_back(token.span);
                } else if (!nfd->isNormalized(unicode, check)) {
                    composed.push_back(token.span);
                }
            }
            if (!composed.empty() && !decomposed.empty()) {
                auto detail = plural(composed.size(), "word", "words") + " with composed accents (NFC), " +
                              plural(decomposed.size(), "word", "words") + " with decomposed accents (NFD)";
                result.push_back({AnomalyKind::mixed_normalization,
                                  decomposed.size() <= composed.size() ? std::move(decomposed) : std::move(composed),
                                  std::move(detail)});
            }
        }
    }

    if (document.source().encoding == "Windows-1252") {
        result.push_back({AnomalyKind::legacy_encoding, {},
                          "the file is not valid UTF-8 and was decoded as Windows-1252"});
    }
    return result;
}

std::vector<TypographyGroup> typography(const Document& document) {
    const auto text = document.text();
    const auto pts = points(text);
    const auto cp_at = [&](std::size_t i) -> UChar32 { return i < pts.size() ? pts[i].cp : 0; };
    std::vector<TypographyGroup> result;

    // Apostrophes between letters.
    {
        GroupBuilder group("apostrophe", "apostrophe",
                           {{"straight apostrophe", "'"}, {"typographic apostrophe", "\xE2\x80\x99"},
                            {"modifier letter apostrophe", "\xCA\xBC"}});
        for (std::size_t i = 1; i + 1 < pts.size(); ++i) {
            const auto cp = pts[i].cp;
            const auto variant = cp == '\'' ? 0 : cp == 0x2019 ? 1 : cp == 0x02BC ? 2 : -1;
            if (variant >= 0 && u_isalpha(pts[i - 1].cp) && u_isalpha(pts[i + 1].cp)) {
                group.add(static_cast<std::size_t>(variant), pts[i].span);
            }
        }
        group.finish(result);
    }

    // Quotation marks.
    {
        enum { guillemets, english_double, low_double, straight_double, single_curly, single_guillemets };
        GroupBuilder group("quotation", "quotation marks",
                           {{"French guillemets", "\xC2\xAB \xC2\xBB"},
                            {"English double quotes", "\xE2\x80\x9C \xE2\x80\x9D"},
                            {"low double quotes", "\xE2\x80\x9E \xE2\x80\x9C"},
                            {"straight double quotes", "\""},
                            {"single typographic quotes", "\xE2\x80\x98 \xE2\x80\x99"},
                            {"single guillemets", "\xE2\x80\xB9 \xE2\x80\xBA"}});
        bool low_open = false, single_open = false;
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const auto cp = pts[i].cp;
            const auto span = pts[i].span;
            switch (cp) {
            case 0x00AB:
            case 0x00BB: group.add(guillemets, span); break;
            case 0x2039:
            case 0x203A: group.add(single_guillemets, span); break;
            case 0x201E:
                group.add(low_double, span);
                low_open = true;
                break;
            case 0x201C:
            case 0x201D:
                group.add(low_open ? low_double : english_double, span);
                low_open = false;
                break;
            case '"': group.add(straight_double, span); break;
            case 0x2018:
            case 0x201A:
                group.add(single_curly, span);
                single_open = true;
                break;
            case 0x2019:
                if (single_open && !(i > 0 && u_isalpha(pts[i - 1].cp) && u_isalpha(cp_at(i + 1)))) {
                    group.add(single_curly, span);
                    single_open = false;
                }
                break;
            default: break;
            }
        }
        group.finish(result);
    }

    // Ellipsis.
    {
        GroupBuilder group("ellipsis", "ellipsis", {{"ellipsis character", "\xE2\x80\xA6"}, {"three dots", "..."}});
        for (std::size_t i = 0; i < pts.size(); ++i) {
            if (pts[i].cp == 0x2026) {
                group.add(0, pts[i].span);
            } else if (pts[i].cp == '.') {
                auto j = i;
                while (j < pts.size() && pts[j].cp == '.') {
                    ++j;
                }
                if (j - i == 3) {
                    group.add(1, {pts[i].span.begin, pts[j - 1].span.end});
                }
                i = j - 1;
            }
        }
        group.finish(result);
    }

    // Dashes.
    {
        GroupBuilder group("dash", "dash",
                           {{"em dash", "\xE2\x80\x94"}, {"en dash", "\xE2\x80\x93"}, {"spaced hyphen", " - "},
                            {"double hyphen", "--"}});
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const auto cp = pts[i].cp;
            const auto before = i > 0 ? pts[i - 1].cp : 0;
            if (cp == 0x2014) {
                group.add(0, pts[i].span);
            } else if (cp == 0x2013) {
                // A range such as 1990–2000 is not a dash.
                if (!(ascii_digit(before) && ascii_digit(cp_at(i + 1)))) {
                    group.add(1, pts[i].span);
                }
            } else if (cp == '-') {
                auto j = i;
                while (j < pts.size() && pts[j].cp == '-') {
                    ++j;
                }
                const auto after = cp_at(j);
                if (j - i == 1 && horizontal_space(before) && horizontal_space(after)) {
                    group.add(2, pts[i].span);
                } else if (j - i == 2) {
                    // "word -- word" or "word--word", but not a command-line option such as "--verbose".
                    const bool ends = j == pts.size() || u_isUWhiteSpace(after);
                    if (ends || (u_isalpha(before) && u_isalpha(after))) {
                        group.add(3, {pts[i].span.begin, pts[j - 1].span.end});
                    }
                }
                i = j - 1;
            }
        }
        group.finish(result);
    }

    // Spaces before French high punctuation and inside guillemets.
    if (document.options().locale.starts_with("fr")) {
        GroupBuilder group("space_before_punctuation", "space before French punctuation",
                           {{"no space", ""}, {"ordinary space", " "}, {"no-break space", "\xC2\xA0"},
                            {"narrow no-break space", "\xE2\x80\xAF"}});
        const auto variant_of = [](UChar32 space) -> int {
            if (space == ' ') {
                return 1;
            }
            if (space == 0x00A0) {
                return 2;
            }
            if (space == 0x202F) {
                return 3;
            }
            return u_isUWhiteSpace(space) || u_charType(space) == U_CONTROL_CHAR ? -1 : 0;
        };
        const auto high = [](UChar32 cp) { return cp == ';' || cp == ':' || cp == '!' || cp == '?'; };
        for (std::size_t i = 0; i < pts.size(); ++i) {
            const auto cp = pts[i].cp;
            if (high(cp) || cp == 0x00BB) {
                if (i == 0 || high(pts[i - 1].cp)) {
                    continue;
                }
                if (high(cp)) {
                    // The mark must end a phrase: this skips URLs, times, ratios, "::" and smileys.
                    const auto after = cp_at(i + 1);
                    const bool ends = i + 1 == pts.size() || u_isUWhiteSpace(after) || high(after) || after == 0x00BB ||
                                      after == 0x201D || after == '"' || after == ')' || after == ']' || after == 0x2019 ||
                                      after == '\'' || after == 0x2026;
                    if (!ends) {
                        continue;
                    }
                }
                const auto variant = variant_of(pts[i - 1].cp);
                if (variant == 0) {
                    group.add(0, pts[i].span);
                } else if (variant > 0) {
                    group.add(static_cast<std::size_t>(variant), {pts[i - 1].span.begin, pts[i].span.end});
                }
            } else if (cp == 0x00AB && i + 1 < pts.size()) {
                const auto variant = variant_of(pts[i + 1].cp);
                if (variant == 0) {
                    group.add(0, pts[i].span);
                } else if (variant > 0) {
                    group.add(static_cast<std::size_t>(variant), {pts[i].span.begin, pts[i + 1].span.end});
                }
            }
        }
        group.finish(result);
    }

    // Thousands separators. Commas and dots count only when unambiguous: several groups (1,234,567) or a
    // different decimal mark after the group (1.234,5). Decimal marks themselves are not classified, since
    // version and section numbers (1.2) look the same.
    {
        GroupBuilder group("numbers", "thousands separator",
                           {{"space as thousands separator", " "},
                            {"no-break space as thousands separator", "\xC2\xA0"},
                            {"narrow no-break space as thousands separator", "\xE2\x80\xAF"},
                            {"comma as thousands separator", ","},
                            {"dot as thousands separator", "."}});
        const auto separator_variant = [](UChar32 cp) -> int {
            switch (cp) {
            case ' ': return 0;
            case 0x00A0: return 1;
            case 0x202F: return 2;
            case ',': return 3;
            case '.': return 4;
            default: return -1;
            }
        };
        for (std::size_t i = 0; i < pts.size(); ++i) {
            if (!ascii_digit(pts[i].cp)) {
                continue;
            }
            const auto before = i > 0 ? pts[i - 1].cp : 0;
            const auto before2 = i > 1 ? pts[i - 2].cp : 0;
            auto j = i;
            while (j < pts.size() && ascii_digit(pts[j].cp)) {
                ++j;
            }
            if (u_isalpha(before) || (separator_variant(before) >= 0 && ascii_digit(before2)) || j - i > 3) {
                i = j - 1;
                continue;
            }
            int kind = -1;
            std::size_t groups{};
            auto end = j;
            while (end < pts.size()) {
                const auto separator = separator_variant(pts[end].cp);
                if (separator < 0 || (kind >= 0 && separator != kind)) {
                    break;
                }
                if (!(ascii_digit(cp_at(end + 1)) && ascii_digit(cp_at(end + 2)) && ascii_digit(cp_at(end + 3)) &&
                      !ascii_digit(cp_at(end + 4)))) {
                    break;
                }
                kind = separator;
                ++groups;
                end += 4;
            }
            if (groups > 0) {
                bool accepted = kind <= 2;
                if (!accepted) {
                    const auto other = kind == 3 ? '.' : ',';
                    accepted = groups >= 2 || (cp_at(end) == static_cast<UChar32>(other) && ascii_digit(cp_at(end + 1)));
                }
                if (accepted && !u_isalpha(cp_at(end))) {
                    group.add(static_cast<std::size_t>(kind), {pts[i].span.begin, pts[end - 1].span.end});
                }
                i = end - 1;
            } else {
                i = j - 1;
            }
        }
        group.finish(result);
    }
    return result;
}

std::vector<EncodedBlock> encoded_blocks(const Document& document) {
    const auto text = document.text();
    Claims claims;
    std::vector<EncodedBlock> result;
    url_blocks(text, claims, result);
    binary_blocks(text, claims, result);
    decimal_blocks(text, claims, result);
    hex_blocks(text, claims, result);
    base64_blocks(text, claims, result);
    std::sort(result.begin(), result.end(),
              [](const EncodedBlock& a, const EncodedBlock& b) { return a.span.begin < b.span.begin; });
    return result;
}

} // namespace cytextlab
