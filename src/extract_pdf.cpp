#include "extract_detail.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>

#include <unicode/uchar.h>
#include <unicode/utf8.h>
#include <unordered_map>
#include <unordered_set>

namespace cytextlab {
namespace {

using namespace extraction;

constexpr int max_nesting = 64;
constexpr std::size_t max_stream_bytes = 64 * 1024 * 1024;
constexpr std::size_t max_total_decoded = 512 * 1024 * 1024;
constexpr std::size_t max_pages = 100000;

// ---------------------------------------------------------------------------------------------------------------
// Objects

struct Object;
using Array = std::vector<Object>;
using Dict = std::vector<std::pair<std::string, Object>>;

struct Object {
    enum class Type { null, boolean, number, string, name, array, dict, ref, stream, keyword };
    Type type = Type::null;
    bool boolean{};
    double number{};
    bool integer{};
    std::string text; // string bytes, name without '/', keyword
    std::shared_ptr<Array> array;
    std::shared_ptr<Dict> dict; // dictionary, or a stream's dictionary
    int num{};
    int gen{};
    std::string_view data; // raw stream bytes

    [[nodiscard]] bool is(Type t) const noexcept { return type == t; }
    [[nodiscard]] bool is_dict() const noexcept { return (type == Type::dict || type == Type::stream) && dict; }
    [[nodiscard]] bool is_keyword(std::string_view word) const noexcept { return type == Type::keyword && text == word; }
    [[nodiscard]] const Object* get(std::string_view key) const {
        if (!is_dict()) {
            return nullptr;
        }
        for (const auto& [name, value] : *dict) {
            if (name == key) {
                return &value;
            }
        }
        return nullptr;
    }
};

const Object null_object{};

bool is_white(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\0'; }
bool is_delimiter(char c) {
    return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' ||
           c == '%';
}
bool is_regular(char c) { return !is_white(c) && !is_delimiter(c); }

int hex_value(char c) {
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

class Lexer {
public:
    explicit Lexer(std::string_view data, std::size_t start = 0) : data_(data), pos(std::min(start, data.size())) {}

    void skip_space() {
        while (pos < data_.size()) {
            if (is_white(data_[pos])) {
                ++pos;
            } else if (data_[pos] == '%') {
                while (pos < data_.size() && data_[pos] != '\n' && data_[pos] != '\r') {
                    ++pos;
                }
            } else {
                break;
            }
        }
    }

    [[nodiscard]] bool at_end() {
        skip_space();
        return pos >= data_.size();
    }

    // Reads one object; operators and unknown words come back as keywords. Always consumes at least one byte
    // unless at the end.
    Object read(int depth = 0) {
        if (depth > max_nesting) {
            throw std::invalid_argument("PDF objects are nested too deeply");
        }
        skip_space();
        Object result;
        if (pos >= data_.size()) {
            result.type = Object::Type::keyword;
            return result;
        }
        const char c = data_[pos];
        if (c == '/') {
            ++pos;
            result.type = Object::Type::name;
            while (pos < data_.size() && is_regular(data_[pos])) {
                if (data_[pos] == '#' && pos + 2 < data_.size() && hex_value(data_[pos + 1]) >= 0 &&
                    hex_value(data_[pos + 2]) >= 0) {
                    result.text += static_cast<char>(hex_value(data_[pos + 1]) * 16 + hex_value(data_[pos + 2]));
                    pos += 3;
                } else {
                    result.text += data_[pos++];
                }
            }
            return result;
        }
        if (c == '(') {
            result.type = Object::Type::string;
            result.text = literal_string();
            return result;
        }
        if (c == '<') {
            if (pos + 1 < data_.size() && data_[pos + 1] == '<') {
                pos += 2;
                result.type = Object::Type::dict;
                result.dict = std::make_shared<Dict>();
                for (;;) {
                    skip_space();
                    if (pos >= data_.size()) {
                        break;
                    }
                    if (data_.substr(pos, 2) == ">>") {
                        pos += 2;
                        break;
                    }
                    auto key = read(depth + 1);
                    if (key.type == Object::Type::keyword) {
                        if (key.text.empty() || key.text == "endobj" || key.text == "stream" || key.text == "obj") {
                            break; // unterminated dictionary
                        }
                        continue;
                    }
                    if (key.type != Object::Type::name) {
                        continue;
                    }
                    skip_space();
                    if (data_.substr(pos, 2) == ">>") {
                        result.dict->emplace_back(std::move(key.text), Object{});
                        continue;
                    }
                    auto value = read(depth + 1);
                    if (value.type == Object::Type::keyword && (value.text == "endobj" || value.text == "stream")) {
                        break;
                    }
                    result.dict->emplace_back(std::move(key.text), std::move(value));
                }
                return result;
            }
            ++pos;
            result.type = Object::Type::string;
            int high = -1;
            while (pos < data_.size() && data_[pos] != '>') {
                const auto digit = hex_value(data_[pos++]);
                if (digit < 0) {
                    continue;
                }
                if (high < 0) {
                    high = digit;
                } else {
                    result.text += static_cast<char>(high * 16 + digit);
                    high = -1;
                }
            }
            if (high >= 0) {
                result.text += static_cast<char>(high * 16);
            }
            pos = std::min(pos + 1, data_.size());
            return result;
        }
        if (c == '[') {
            ++pos;
            result.type = Object::Type::array;
            result.array = std::make_shared<Array>();
            for (;;) {
                skip_space();
                if (pos >= data_.size()) {
                    break;
                }
                if (data_[pos] == ']') {
                    ++pos;
                    break;
                }
                auto value = read(depth + 1);
                if (value.type == Object::Type::keyword &&
                    (value.text.empty() || value.text == "endobj" || value.text == "stream")) {
                    break;
                }
                result.array->push_back(std::move(value));
            }
            return result;
        }
        if (c == ')' || c == '>' || c == ']' || c == '{' || c == '}') {
            ++pos;
            result.type = Object::Type::keyword;
            result.text = std::string(1, c);
            if (c == '>' && pos < data_.size() && data_[pos] == '>') {
                ++pos;
                result.text = ">>";
            }
            return result;
        }
        if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
            const auto start = pos;
            while (pos < data_.size() && ((data_[pos] >= '0' && data_[pos] <= '9') || data_[pos] == '.' ||
                                          data_[pos] == '-' || data_[pos] == '+')) {
                ++pos;
            }
            result.type = Object::Type::number;
            auto token = data_.substr(start, pos - start);
            // Tolerate "--5" and "5-" written by some producers.
            while (token.size() > 1 && (token[0] == '+' || (token[0] == '-' && token[1] == '-'))) {
                token.remove_prefix(1);
            }
            result.integer = token.find('.') == std::string_view::npos;
            double value = 0;
            const auto [end, error] = std::from_chars(token.data(), token.data() + token.size(), value);
            (void)end;
            result.number = error == std::errc{} && std::isfinite(value) ? value : 0.0;
            if (result.integer && result.number >= 0 && result.number < 1e9) {
                // "12 0 R": an indirect reference.
                const auto save = pos;
                skip_space();
                const auto gen_start = pos;
                while (pos < data_.size() && data_[pos] >= '0' && data_[pos] <= '9') {
                    ++pos;
                }
                if (pos > gen_start && pos - gen_start < 7) {
                    const auto generation = data_.substr(gen_start, pos - gen_start);
                    skip_space();
                    if (pos < data_.size() && data_[pos] == 'R' && (pos + 1 >= data_.size() || !is_regular(data_[pos + 1]))) {
                        ++pos;
                        result.type = Object::Type::ref;
                        result.num = static_cast<int>(result.number);
                        int gen = 0;
                        std::from_chars(generation.data(), generation.data() + generation.size(), gen);
                        result.gen = gen;
                        return result;
                    }
                }
                pos = save;
            }
            return result;
        }
        const auto start = pos;
        while (pos < data_.size() && is_regular(data_[pos])) {
            ++pos;
        }
        if (pos == start) {
            ++pos;
        }
        const auto word = data_.substr(start, pos - start);
        if (word == "true" || word == "false") {
            result.type = Object::Type::boolean;
            result.boolean = word == "true";
        } else if (word == "null") {
            result.type = Object::Type::null;
        } else {
            result.type = Object::Type::keyword;
            result.text = std::string(word);
        }
        return result;
    }

    // Reads an unsigned integer token, or nothing.
    std::optional<std::uint64_t> integer() {
        skip_space();
        const auto start = pos;
        std::uint64_t value = 0;
        while (pos < data_.size() && data_[pos] >= '0' && data_[pos] <= '9' && pos - start < 18) {
            value = value * 10 + static_cast<std::uint64_t>(data_[pos] - '0');
            ++pos;
        }
        if (pos == start) {
            return std::nullopt;
        }
        return value;
    }

    bool keyword(std::string_view word) {
        skip_space();
        if (data_.substr(pos, word.size()) == word &&
            (pos + word.size() >= data_.size() || !is_regular(data_[pos + word.size()]))) {
            pos += word.size();
            return true;
        }
        return false;
    }

    [[nodiscard]] std::string_view data() const noexcept { return data_; }

private:
    std::string literal_string() {
        std::string result;
        ++pos;
        int depth = 1;
        while (pos < data_.size()) {
            const char c = data_[pos++];
            if (c == '(') {
                ++depth;
                result += c;
            } else if (c == ')') {
                if (--depth == 0) {
                    break;
                }
                result += c;
            } else if (c == '\\') {
                if (pos >= data_.size()) {
                    break;
                }
                const char e = data_[pos++];
                switch (e) {
                case 'n': result += '\n'; break;
                case 'r': result += '\r'; break;
                case 't': result += '\t'; break;
                case 'b': result += '\b'; break;
                case 'f': result += '\f'; break;
                case '\r':
                    if (pos < data_.size() && data_[pos] == '\n') {
                        ++pos;
                    }
                    break;
                case '\n': break;
                default:
                    if (e >= '0' && e <= '7') {
                        int value = e - '0';
                        for (int i = 0; i < 2 && pos < data_.size() && data_[pos] >= '0' && data_[pos] <= '7'; ++i) {
                            value = value * 8 + (data_[pos++] - '0');
                        }
                        result += static_cast<char>(value & 0xFF);
                    } else {
                        result += e;
                    }
                }
            } else if (c == '\r') {
                result += '\n'; // an end of line in a string is a line feed
                if (pos < data_.size() && data_[pos] == '\n') {
                    ++pos;
                }
            } else {
                result += c;
            }
        }
        return result;
    }

    std::string_view data_;

public:
    std::size_t pos;
};

// ---------------------------------------------------------------------------------------------------------------
// Filters

std::string ascii_hex(std::string_view data) {
    std::string result;
    int high = -1;
    for (const auto c : data) {
        if (c == '>') {
            break;
        }
        const auto digit = hex_value(c);
        if (digit < 0) {
            continue;
        }
        if (high < 0) {
            high = digit;
        } else {
            result += static_cast<char>(high * 16 + digit);
            high = -1;
        }
    }
    if (high >= 0) {
        result += static_cast<char>(high * 16);
    }
    return result;
}

std::string ascii85(std::string_view data) {
    std::string result;
    std::uint32_t tuple = 0;
    int count = 0;
    auto start = data.find("<~");
    data = start == std::string_view::npos ? data : data.substr(start + 2);
    for (std::size_t i = 0; i < data.size(); ++i) {
        const char c = data[i];
        if (c == '~') {
            break;
        }
        if (is_white(c)) {
            continue;
        }
        if (c == 'z' && count == 0) {
            result.append(4, '\0');
            continue;
        }
        if (c < '!' || c > 'u') {
            continue;
        }
        tuple = tuple * 85 + static_cast<std::uint32_t>(c - '!');
        if (++count == 5) {
            for (int shift = 24; shift >= 0; shift -= 8) {
                result += static_cast<char>((tuple >> shift) & 0xFF);
            }
            tuple = 0;
            count = 0;
        }
    }
    if (count > 1) {
        for (int i = count; i < 5; ++i) {
            tuple = tuple * 85 + 84;
        }
        for (int i = 0; i < count - 1; ++i) {
            result += static_cast<char>((tuple >> (24 - 8 * i)) & 0xFF);
        }
    }
    return result;
}

std::string run_length(std::string_view data) {
    std::string result;
    for (std::size_t i = 0; i < data.size();) {
        const auto length = static_cast<unsigned char>(data[i++]);
        if (length == 128) {
            break;
        }
        if (length < 128) {
            const auto count = std::min<std::size_t>(length + 1U, data.size() - i);
            result.append(data.substr(i, count));
            i += count;
        } else if (i < data.size()) {
            result.append(257U - length, data[i++]);
        }
        if (result.size() > max_stream_bytes) {
            break;
        }
    }
    return result;
}

std::string lzw(std::string_view data, bool early_change) {
    std::string result;
    std::vector<std::string> table;
    const auto reset = [&] {
        table.clear();
        for (int i = 0; i < 256; ++i) {
            table.emplace_back(1, static_cast<char>(i));
        }
        table.emplace_back();
        table.emplace_back();
    };
    reset();
    int bits = 9;
    std::uint32_t buffer = 0;
    int buffered = 0;
    std::optional<std::size_t> previous;
    for (const auto byte : data) {
        buffer = (buffer << 8) | static_cast<unsigned char>(byte);
        buffered += 8;
        while (buffered >= bits) {
            const auto code = static_cast<std::size_t>((buffer >> (buffered - bits)) & ((1U << bits) - 1));
            buffered -= bits;
            if (code == 256) {
                reset();
                bits = 9;
                previous.reset();
                continue;
            }
            if (code == 257) {
                return result;
            }
            std::string entry;
            if (code < table.size()) {
                entry = table[code];
            } else if (code == table.size() && previous) {
                entry = table[*previous] + table[*previous][0];
            } else {
                return result; // damaged stream
            }
            result += entry;
            if (previous && table.size() < 4096) {
                table.push_back(table[*previous] + entry[0]);
            }
            previous = code;
            const auto size = table.size() + (early_change ? 1 : 0);
            bits = size >= 4096 ? 12 : size >= 2048 ? 12 : size >= 1024 ? 11 : size >= 512 ? 10 : 9;
            if (result.size() > max_stream_bytes) {
                return result;
            }
        }
    }
    return result;
}

double number_of(const Object* object, double fallback) {
    return object && object->is(Object::Type::number) ? object->number : fallback;
}

// PNG (10-15) and TIFF (2) predictors for 8-bit samples.
std::string unpredict(std::string data, const Object& parms) {
    const auto predictor = static_cast<int>(number_of(parms.get("Predictor"), 1));
    if (predictor < 2) {
        return data;
    }
    const auto colors = std::clamp(static_cast<int>(number_of(parms.get("Colors"), 1)), 1, 32);
    const auto bits = std::clamp(static_cast<int>(number_of(parms.get("BitsPerComponent"), 8)), 1, 16);
    const auto columns = std::clamp(static_cast<long long>(number_of(parms.get("Columns"), 1)), 1LL, 1LL << 24);
    const auto bpp = static_cast<std::size_t>(std::max(1, colors * bits / 8));
    const auto row = static_cast<std::size_t>((colors * bits * columns + 7) / 8);
    if (predictor == 2) {
        if (bits != 8) {
            return data;
        }
        for (std::size_t start = 0; start < data.size(); start += row) {
            for (std::size_t i = start + bpp; i < std::min(start + row, data.size()); ++i) {
                data[i] = static_cast<char>(data[i] + data[i - bpp]);
            }
        }
        return data;
    }
    std::string result;
    std::string previous(row, '\0');
    for (std::size_t start = 0; start + 1 <= data.size(); start += row + 1) {
        const auto type = static_cast<unsigned char>(data[start]);
        std::string current(data.substr(start + 1, row));
        current.resize(row, '\0');
        for (std::size_t i = 0; i < row; ++i) {
            const auto left = i >= bpp ? static_cast<unsigned char>(current[i - bpp]) : 0U;
            const auto up = static_cast<unsigned char>(previous[i]);
            const auto upper_left = i >= bpp ? static_cast<unsigned char>(previous[i - bpp]) : 0U;
            auto value = static_cast<unsigned char>(current[i]);
            switch (type) {
            case 1: value = static_cast<unsigned char>(value + left); break;
            case 2: value = static_cast<unsigned char>(value + up); break;
            case 3: value = static_cast<unsigned char>(value + (left + up) / 2); break;
            case 4: {
                const int p = static_cast<int>(left) + static_cast<int>(up) - static_cast<int>(upper_left);
                const int pa = std::abs(p - static_cast<int>(left));
                const int pb = std::abs(p - static_cast<int>(up));
                const int pc = std::abs(p - static_cast<int>(upper_left));
                value = static_cast<unsigned char>(value + (pa <= pb && pa <= pc ? left : pb <= pc ? up : upper_left));
                break;
            }
            default: break;
            }
            current[i] = static_cast<char>(value);
        }
        result += current;
        previous = std::move(current);
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------
// Character encodings

constexpr std::array<char32_t, 32> windows_1252_high{
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178};

constexpr std::array<char32_t, 128> mac_roman_high{
    0xC4, 0xC5, 0xC7, 0xC9, 0xD1, 0xD6, 0xDC, 0xE1, 0xE0, 0xE2, 0xE4, 0xE3, 0xE5, 0xE7, 0xE9, 0xE8,
    0xEA, 0xEB, 0xED, 0xEC, 0xEE, 0xEF, 0xF1, 0xF3, 0xF2, 0xF4, 0xF6, 0xF5, 0xFA, 0xF9, 0xFB, 0xFC,
    0x2020, 0xB0, 0xA2, 0xA3, 0xA7, 0x2022, 0xB6, 0xDF, 0xAE, 0xA9, 0x2122, 0xB4, 0xA8, 0x2260, 0xC6, 0xD8,
    0x221E, 0xB1, 0x2264, 0x2265, 0xA5, 0xB5, 0x2202, 0x2211, 0x220F, 0x3C0, 0x222B, 0xAA, 0xBA, 0x3A9, 0xE6, 0xF8,
    0xBF, 0xA1, 0xAC, 0x221A, 0x192, 0x2248, 0x2206, 0xAB, 0xBB, 0x2026, 0xA0, 0xC0, 0xC3, 0xD5, 0x152, 0x153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0xF7, 0x25CA, 0xFF, 0x178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0xB7, 0x201A, 0x201E, 0x2030, 0xC2, 0xCA, 0xC1, 0xCB, 0xC8, 0xCD, 0xCE, 0xCF, 0xCC, 0xD3, 0xD4,
    0xF8FF, 0xD2, 0xDA, 0xDB, 0xD9, 0x131, 0x2C6, 0x2DC, 0xAF, 0x2D8, 0x2D9, 0x2DA, 0xB8, 0x2DD, 0x2DB, 0x2C7};

// Adobe StandardEncoding where it differs from ISO Latin-1 / ASCII.
const std::unordered_map<unsigned, char32_t>& standard_encoding_differences() {
    static const std::unordered_map<unsigned, char32_t> table{
        {0x27, 0x2019}, {0x60, 0x2018}, {0xA1, 0xA1}, {0xA2, 0xA2}, {0xA3, 0xA3}, {0xA4, 0x2044}, {0xA5, 0xA5},
        {0xA6, 0x192}, {0xA7, 0xA7}, {0xA8, 0xA4}, {0xA9, 0x27}, {0xAA, 0x201C}, {0xAB, 0xAB}, {0xAC, 0x2039},
        {0xAD, 0x203A}, {0xAE, 0xFB01}, {0xAF, 0xFB02}, {0xB1, 0x2013}, {0xB2, 0x2020}, {0xB3, 0x2021},
        {0xB4, 0xB7}, {0xB6, 0xB6}, {0xB7, 0x2022}, {0xB8, 0x201A}, {0xB9, 0x201E}, {0xBA, 0x201D}, {0xBB, 0xBB},
        {0xBC, 0x2026}, {0xBD, 0x2030}, {0xBF, 0xBF}, {0xC1, 0x60}, {0xC2, 0xB4}, {0xC3, 0x2C6}, {0xC4, 0x2DC},
        {0xC5, 0xAF}, {0xC6, 0x2D8}, {0xC7, 0x2D9}, {0xC8, 0xA8}, {0xCA, 0x2DA}, {0xCB, 0xB8}, {0xCD, 0x2DD},
        {0xCE, 0x2DB}, {0xCF, 0x2C7}, {0xD0, 0x2014}, {0xE1, 0xC6}, {0xE3, 0xAA}, {0xE8, 0x141}, {0xE9, 0xD8},
        {0xEA, 0x152}, {0xEB, 0xBA}, {0xF1, 0xE6}, {0xF5, 0x131}, {0xF8, 0x142}, {0xF9, 0xF8}, {0xFA, 0x153},
        {0xFB, 0xDF}};
    return table;
}

enum class BaseEncoding { standard, win_ansi, mac_roman, pdf_doc };

char32_t base_encoding(BaseEncoding encoding, unsigned code) {
    switch (encoding) {
    case BaseEncoding::standard: {
        const auto& table = standard_encoding_differences();
        if (const auto found = table.find(code); found != table.end()) {
            return found->second;
        }
        return code < 0x7F ? code : 0;
    }
    case BaseEncoding::mac_roman:
        return code < 0x80 ? code : mac_roman_high[code - 0x80];
    case BaseEncoding::pdf_doc: {
        static constexpr std::array<char32_t, 8> low{0x2D8, 0x2C7, 0x2C6, 0x2D9, 0x2DD, 0x2DB, 0x2DA, 0x2DC};
        static constexpr std::array<char32_t, 33> high{
            0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x192, 0x2044, 0x2039, 0x203A, 0x2212, 0x2030,
            0x201E, 0x201C, 0x201D, 0x2018, 0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x141, 0x152, 0x160,
            0x178, 0x17D, 0x131, 0x142, 0x153, 0x161, 0x17E, 0, 0x20AC};
        if (code >= 0x18 && code < 0x20) {
            return low[code - 0x18];
        }
        if (code >= 0x80 && code <= 0xA0) {
            return high[code - 0x80];
        }
        return code;
    }
    case BaseEncoding::win_ansi:
    default:
        if (code >= 0x80 && code < 0xA0) {
            return windows_1252_high[code - 0x80];
        }
        return code;
    }
}

// Adobe glyph names for Latin text. Single-letter names and uniXXXX / uXXXX forms are handled in code.
const std::unordered_map<std::string_view, char32_t>& glyph_names() {
    static const std::unordered_map<std::string_view, char32_t> table{
        {"space", 0x20}, {"exclam", 0x21}, {"quotedbl", 0x22}, {"numbersign", 0x23}, {"dollar", 0x24},
        {"percent", 0x25}, {"ampersand", 0x26}, {"quotesingle", 0x27}, {"quoteright", 0x2019},
        {"parenleft", 0x28}, {"parenright", 0x29}, {"asterisk", 0x2A}, {"plus", 0x2B}, {"comma", 0x2C},
        {"hyphen", 0x2D}, {"period", 0x2E}, {"slash", 0x2F}, {"zero", 0x30}, {"one", 0x31}, {"two", 0x32},
        {"three", 0x33}, {"four", 0x34}, {"five", 0x35}, {"six", 0x36}, {"seven", 0x37}, {"eight", 0x38},
        {"nine", 0x39}, {"colon", 0x3A}, {"semicolon", 0x3B}, {"less", 0x3C}, {"equal", 0x3D}, {"greater", 0x3E},
        {"question", 0x3F}, {"at", 0x40}, {"bracketleft", 0x5B}, {"backslash", 0x5C}, {"bracketright", 0x5D},
        {"asciicircum", 0x5E}, {"underscore", 0x5F}, {"grave", 0x60}, {"quoteleft", 0x2018}, {"braceleft", 0x7B},
        {"bar", 0x7C}, {"braceright", 0x7D}, {"asciitilde", 0x7E}, {"exclamdown", 0xA1}, {"cent", 0xA2},
        {"sterling", 0xA3}, {"currency", 0xA4}, {"yen", 0xA5}, {"brokenbar", 0xA6}, {"section", 0xA7},
        {"dieresis", 0xA8}, {"copyright", 0xA9}, {"ordfeminine", 0xAA}, {"guillemotleft", 0xAB},
        {"guillemetleft", 0xAB}, {"logicalnot", 0xAC}, {"registered", 0xAE}, {"macron", 0xAF}, {"degree", 0xB0},
        {"plusminus", 0xB1}, {"twosuperior", 0xB2}, {"threesuperior", 0xB3}, {"acute", 0xB4}, {"mu", 0xB5},
        {"paragraph", 0xB6}, {"periodcentered", 0xB7}, {"cedilla", 0xB8}, {"onesuperior", 0xB9},
        {"ordmasculine", 0xBA}, {"guillemotright", 0xBB}, {"guillemetright", 0xBB}, {"onequarter", 0xBC},
        {"onehalf", 0xBD}, {"threequarters", 0xBE}, {"questiondown", 0xBF}, {"Agrave", 0xC0}, {"Aacute", 0xC1},
        {"Acircumflex", 0xC2}, {"Atilde", 0xC3}, {"Adieresis", 0xC4}, {"Aring", 0xC5}, {"AE", 0xC6},
        {"Ccedilla", 0xC7}, {"Egrave", 0xC8}, {"Eacute", 0xC9}, {"Ecircumflex", 0xCA}, {"Edieresis", 0xCB},
        {"Igrave", 0xCC}, {"Iacute", 0xCD}, {"Icircumflex", 0xCE}, {"Idieresis", 0xCF}, {"Eth", 0xD0},
        {"Ntilde", 0xD1}, {"Ograve", 0xD2}, {"Oacute", 0xD3}, {"Ocircumflex", 0xD4}, {"Otilde", 0xD5},
        {"Odieresis", 0xD6}, {"multiply", 0xD7}, {"Oslash", 0xD8}, {"Ugrave", 0xD9}, {"Uacute", 0xDA},
        {"Ucircumflex", 0xDB}, {"Udieresis", 0xDC}, {"Yacute", 0xDD}, {"Thorn", 0xDE}, {"germandbls", 0xDF},
        {"agrave", 0xE0}, {"aacute", 0xE1}, {"acircumflex", 0xE2}, {"atilde", 0xE3}, {"adieresis", 0xE4},
        {"aring", 0xE5}, {"ae", 0xE6}, {"ccedilla", 0xE7}, {"egrave", 0xE8}, {"eacute", 0xE9},
        {"ecircumflex", 0xEA}, {"edieresis", 0xEB}, {"igrave", 0xEC}, {"iacute", 0xED}, {"icircumflex", 0xEE},
        {"idieresis", 0xEF}, {"eth", 0xF0}, {"ntilde", 0xF1}, {"ograve", 0xF2}, {"oacute", 0xF3},
        {"ocircumflex", 0xF4}, {"otilde", 0xF5}, {"odieresis", 0xF6}, {"divide", 0xF7}, {"oslash", 0xF8},
        {"ugrave", 0xF9}, {"uacute", 0xFA}, {"ucircumflex", 0xFB}, {"udieresis", 0xFC}, {"yacute", 0xFD},
        {"thorn", 0xFE}, {"ydieresis", 0xFF}, {"Euro", 0x20AC}, {"euro", 0x20AC}, {"quotesinglbase", 0x201A},
        {"florin", 0x192}, {"quotedblbase", 0x201E}, {"ellipsis", 0x2026}, {"dagger", 0x2020},
        {"daggerdbl", 0x2021}, {"circumflex", 0x2C6}, {"perthousand", 0x2030}, {"Scaron", 0x160},
        {"guilsinglleft", 0x2039}, {"OE", 0x152}, {"Zcaron", 0x17D}, {"quotedblleft", 0x201C},
        {"quotedblright", 0x201D}, {"bullet", 0x2022}, {"endash", 0x2013}, {"emdash", 0x2014}, {"tilde", 0x2DC},
        {"trademark", 0x2122}, {"scaron", 0x161}, {"guilsinglright", 0x203A}, {"oe", 0x153}, {"zcaron", 0x17E},
        {"Ydieresis", 0x178}, {"dotlessi", 0x131}, {"Lslash", 0x141}, {"lslash", 0x142}, {"ogonek", 0x2DB},
        {"caron", 0x2C7}, {"ring", 0x2DA}, {"breve", 0x2D8}, {"dotaccent", 0x2D9}, {"hungarumlaut", 0x2DD},
        {"fraction", 0x2044}, {"minus", 0x2212}, {"nbspace", 0xA0}, {"nonbreakingspace", 0xA0},
        {"sfthyphen", 0xAD}, {"softhyphen", 0xAD}, {"uni00A0", 0xA0}, {"Abreve", 0x102}, {"abreve", 0x103},
        {"Aogonek", 0x104}, {"aogonek", 0x105}, {"Cacute", 0x106}, {"cacute", 0x107}, {"Ccaron", 0x10C},
        {"ccaron", 0x10D}, {"Dcaron", 0x10E}, {"dcaron", 0x10F}, {"Eogonek", 0x118}, {"eogonek", 0x119},
        {"Ecaron", 0x11A}, {"ecaron", 0x11B}, {"Nacute", 0x143}, {"nacute", 0x144}, {"Ncaron", 0x147},
        {"ncaron", 0x148}, {"Rcaron", 0x158}, {"rcaron", 0x159}, {"Sacute", 0x15A}, {"sacute", 0x15B},
        {"Tcaron", 0x164}, {"tcaron", 0x165}, {"Uring", 0x16E}, {"uring", 0x16F}, {"Zacute", 0x179},
        {"zacute", 0x17A}, {"Zdotaccent", 0x17B}, {"zdotaccent", 0x17C}, {"Ohungarumlaut", 0x150},
        {"ohungarumlaut", 0x151}, {"Uhungarumlaut", 0x170}, {"uhungarumlaut", 0x171}, {"Gbreve", 0x11E},
        {"gbreve", 0x11F}, {"Idotaccent", 0x130}, {"Scedilla", 0x15E}, {"scedilla", 0x15F},
        {"lessequal", 0x2264}, {"greaterequal", 0x2265}, {"notequal", 0x2260}, {"infinity", 0x221E},
        {"approxequal", 0x2248}, {"arrowright", 0x2192}, {"arrowleft", 0x2190}, {"partialdiff", 0x2202},
        {"summation", 0x2211}, {"product", 0x220F}, {"radical", 0x221A}, {"integral", 0x222B},
        {"lozenge", 0x25CA}, {"Delta", 0x2206}, {"Omega", 0x2126}, {"pi", 0x3C0}, {"apple", 0xF8FF},
        {"quotereversed", 0x201B}, {"figuredash", 0x2012}, {"twodotenleader", 0x2025}, {"exclamdbl", 0x203C},
        {"numero", 0x2116}, {"afii61352", 0x2116}, {"estimated", 0x212E}, {"ff", 0xFB00}, {"fi", 0xFB01},
        {"fl", 0xFB02}, {"ffi", 0xFB03}, {"ffl", 0xFB04}};
    return table;
}

std::optional<char32_t> glyph_unicode(std::string_view name) {
    if (const auto dot = name.find('.'); dot != std::string_view::npos && dot > 0) {
        name = name.substr(0, dot); // "a.sc", "one.oldstyle"
    }
    if (name.size() == 1 && ((name[0] >= 'a' && name[0] <= 'z') || (name[0] >= 'A' && name[0] <= 'Z'))) {
        return static_cast<char32_t>(name[0]);
    }
    const auto& table = glyph_names();
    if (const auto found = table.find(name); found != table.end()) {
        return found->second;
    }
    const auto hex = [](std::string_view digits) -> std::optional<char32_t> {
        if (digits.empty() || digits.size() > 6) {
            return std::nullopt;
        }
        char32_t value = 0;
        for (const auto c : digits) {
            const auto d = hex_value(c);
            if (d < 0) {
                return std::nullopt;
            }
            value = value * 16 + static_cast<char32_t>(d);
        }
        return value;
    };
    if (name.starts_with("uni") && name.size() >= 7) {
        return hex(name.substr(3, 4));
    }
    if (name.starts_with("u") && name.size() >= 5 && name.size() <= 7) {
        return hex(name.substr(1));
    }
    return std::nullopt;
}

// Ligature presentation forms read better as letters for word analysis.
void append_text(std::string& out, char32_t point) {
    static constexpr std::array<std::string_view, 7> ligatures{"ff", "fi", "fl", "ffi", "ffl", "st", "st"};
    if (point >= 0xFB00 && point <= 0xFB06) {
        out += ligatures[point - 0xFB00];
    } else if (point != 0 && point != 0xFFFF && point != 0xFEFF) {
        append_utf8(out, point);
    }
}

std::string utf16be_to_utf8(std::string_view bytes) {
    std::string result;
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        char32_t unit = (static_cast<unsigned char>(bytes[i]) << 8) | static_cast<unsigned char>(bytes[i + 1]);
        if (unit >= 0xD800 && unit <= 0xDBFF && i + 3 < bytes.size()) {
            const char32_t low = (static_cast<unsigned char>(bytes[i + 2]) << 8) | static_cast<unsigned char>(bytes[i + 3]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        append_text(result, unit);
    }
    return result;
}

// Text strings outside content streams (Info dictionary, outlines).
std::string text_string(std::string_view bytes) {
    if (bytes.starts_with("\xFE\xFF")) {
        return utf16be_to_utf8(bytes.substr(2));
    }
    if (bytes.starts_with("\xFF\xFE")) {
        std::string swapped;
        for (std::size_t i = 2; i + 1 < bytes.size(); i += 2) {
            swapped += bytes[i + 1];
            swapped += bytes[i];
        }
        return utf16be_to_utf8(swapped);
    }
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        return sanitize_utf8(bytes.substr(3));
    }
    std::string result;
    for (const auto byte : bytes) {
        append_text(result, base_encoding(BaseEncoding::pdf_doc, static_cast<unsigned char>(byte)));
    }
    return result;
}

// "D:20240131143000+01'00'" -> "2024-01-31T14:30:00+01:00".
std::string pdf_date(std::string_view value) {
    auto text = trim_ascii(value);
    if (text.starts_with("D:")) {
        text.remove_prefix(2);
    }
    std::size_t digits = 0;
    while (digits < text.size() && digits < 14 && text[digits] >= '0' && text[digits] <= '9') {
        ++digits;
    }
    if (digits < 4) {
        return std::string(value);
    }
    std::string result(text.substr(0, 4));
    const std::array<std::string_view, 5> separators{"-", "-", "T", ":", ":"};
    const std::array<std::string_view, 5> defaults{"01", "01", "00", "00", "00"};
    for (std::size_t i = 0; i < 5; ++i) {
        const auto at = 4 + 2 * i;
        result += separators[i];
        result += at + 2 <= digits ? text.substr(at, 2) : defaults[i];
    }
    auto zone = text.substr(digits);
    if (zone.starts_with("Z")) {
        result += 'Z';
    } else if (zone.starts_with("+") || zone.starts_with("-")) {
        std::string hours;
        std::string minutes;
        std::size_t i = 1;
        while (i < zone.size() && hours.size() < 2 && zone[i] >= '0' && zone[i] <= '9') {
            hours += zone[i++];
        }
        while (i < zone.size() && (zone[i] == '\'' || zone[i] == ':')) {
            ++i;
        }
        while (i < zone.size() && minutes.size() < 2 && zone[i] >= '0' && zone[i] <= '9') {
            minutes += zone[i++];
        }
        if (hours.size() == 2) {
            result += zone[0] + hours + ":" + (minutes.size() == 2 ? minutes : "00");
        }
    }
    return result;
}

// ---------------------------------------------------------------------------------------------------------------
// Document structure

class Pdf {
public:
    explicit Pdf(std::string_view data) : data_(data) {
        const auto header = data.substr(0, 1024).find("%PDF-");
        if (header == std::string_view::npos) {
            throw std::invalid_argument("Not a PDF file");
        }
        version = std::string(trim_ascii(data.substr(header + 5, 3)));
        bool loaded = false;
        try {
            loaded = load_xref_chain();
        } catch (const std::invalid_argument&) {
            loaded = false;
        } catch (const std::length_error&) {
            loaded = false;
        }
        if (trailer_.get("Encrypt")) {
            throw std::invalid_argument("Encrypted PDF files are not supported");
        }
        if (!loaded || !resolve(*trailer_.get("Root")).is_dict()) {
            reconstruct();
            warnings.push_back("The cross-reference table is damaged; objects were located by scanning the file.");
        }
        if (trailer_.get("Encrypt")) {
            throw std::invalid_argument("Encrypted PDF files are not supported");
        }
        if (!trailer_.get("Root") || !resolve(*trailer_.get("Root")).is_dict()) {
            throw std::invalid_argument("The PDF file is damaged beyond reading (no document catalog)");
        }
    }

    [[nodiscard]] const Object& trailer() const noexcept { return trailer_; }

    Object resolve(const Object& object) {
        if (!object.is(Object::Type::ref)) {
            return object;
        }
        return get(object.num);
    }

    Object get(int num) {
        if (const auto cached = cache_.find(num); cached != cache_.end()) {
            return cached->second;
        }
        if (depth_ > 32 || loading_.contains(num)) {
            return {};
        }
        const auto entry = xref_.find(num);
        if (entry == xref_.end()) {
            return {};
        }
        loading_.insert(num);
        ++depth_;
        Object result;
        try {
            result = entry->second.compressed ? load_compressed(entry->second) : load_at(entry->second.offset, num);
        } catch (const std::invalid_argument&) {
            result = {};
        }
        --depth_;
        loading_.erase(num);
        if (cache_.size() < 200000) {
            cache_.emplace(num, result);
        }
        return result;
    }

    // Decoded stream data, or empty with `ok` false when a filter is unsupported or the data is damaged.
    std::string decode(const Object& stream, bool& ok, std::string* unsupported = nullptr) {
        ok = true;
        if (!stream.is(Object::Type::stream)) {
            ok = false;
            return {};
        }
        std::string data(stream.data);
        auto filters = resolve(stream.get("Filter") ? *stream.get("Filter") : null_object);
        auto parms = resolve(stream.get("DecodeParms") ? *stream.get("DecodeParms") : null_object);
        std::vector<Object> filter_list;
        std::vector<Object> parm_list;
        if (filters.is(Object::Type::name)) {
            filter_list.push_back(filters);
            parm_list.push_back(parms);
        } else if (filters.is(Object::Type::array)) {
            for (std::size_t i = 0; i < filters.array->size(); ++i) {
                filter_list.push_back(resolve((*filters.array)[i]));
                parm_list.push_back(parms.is(Object::Type::array) && i < parms.array->size() ? resolve((*parms.array)[i])
                                                                                               : Object{});
            }
        }
        for (std::size_t i = 0; i < filter_list.size() && i < 8; ++i) {
            const auto& name = filter_list[i].text;
            const auto& parm = parm_list[i];
            if (name == "FlateDecode" || name == "Fl") {
                const bool zlib = data.size() >= 2 && (static_cast<unsigned char>(data[0]) & 0x0F) == 8 &&
                                  ((static_cast<unsigned char>(data[0]) << 8) | static_cast<unsigned char>(data[1])) % 31 == 0;
                bool complete = false;
                data = inflate(data, zlib, std::min(max_stream_bytes, max_total_decoded - std::min(max_total_decoded, decoded_)),
                               complete);
                ok = ok && (complete || !data.empty());
                data = unpredict(std::move(data), parm);
            } else if (name == "LZWDecode" || name == "LZW") {
                data = unpredict(lzw(data, number_of(parm.get("EarlyChange"), 1) != 0), parm);
            } else if (name == "ASCIIHexDecode" || name == "AHx") {
                data = ascii_hex(data);
            } else if (name == "ASCII85Decode" || name == "A85") {
                data = ascii85(data);
            } else if (name == "RunLengthDecode" || name == "RL") {
                data = run_length(data);
            } else if (name == "Crypt") {
                // Identity crypt filter.
            } else {
                ok = false;
                if (unsupported) {
                    *unsupported = sanitize_utf8(name);
                }
                return {};
            }
        }
        decoded_ += data.size();
        if (decoded_ > max_total_decoded) {
            throw std::invalid_argument("The PDF expands beyond the size limit");
        }
        return data;
    }

    std::string version;
    std::vector<std::string> warnings;
    std::size_t xref_sections{};

private:
    struct Entry {
        bool compressed{};
        std::uint64_t offset{};
        int stream{};
        int index{};
    };
    struct ObjectStream {
        std::string data;
        std::vector<std::pair<int, std::size_t>> offsets;
        std::size_t first{};
    };

    bool load_xref_chain() {
        const auto startxref = data_.rfind("startxref");
        if (startxref == std::string_view::npos) {
            return false;
        }
        Lexer lexer(data_, startxref + 9);
        auto offset = lexer.integer();
        std::set<std::uint64_t> visited;
        while (offset && visited.size() < 256 && visited.insert(*offset).second) {
            if (*offset >= data_.size()) {
                return false;
            }
            auto prev = load_xref_section(static_cast<std::size_t>(*offset));
            ++xref_sections;
            if (!prev) {
                break;
            }
            offset = prev;
        }
        return trailer_.get("Root") != nullptr;
    }

    // Returns the /Prev offset.
    std::optional<std::uint64_t> load_xref_section(std::size_t offset) {
        Lexer lexer(data_, offset);
        Object dict;
        if (lexer.keyword("xref")) {
            for (;;) {
                if (lexer.keyword("trailer")) {
                    break;
                }
                const auto first = lexer.integer();
                const auto count = lexer.integer();
                if (!first || !count) {
                    throw std::invalid_argument("Damaged cross-reference table");
                }
                if (*count > (data_.size() - std::min(data_.size(), lexer.pos)) / 18 + 1) {
                    throw std::invalid_argument("Damaged cross-reference table");
                }
                for (std::uint64_t i = 0; i < *count; ++i) {
                    const auto position = lexer.integer();
                    const auto generation = lexer.integer();
                    const auto type = lexer.read();
                    if (!position || !generation || !type.is(Object::Type::keyword)) {
                        throw std::invalid_argument("Damaged cross-reference table");
                    }
                    const auto num = *first + i;
                    if (type.text == "n" && num < 10000000 && *position > 0) {
                        xref_.try_emplace(static_cast<int>(num), Entry{false, *position, 0, 0});
                    }
                }
            }
            dict = lexer.read();
            if (!dict.is_dict()) {
                throw std::invalid_argument("Damaged trailer");
            }
            // Hybrid files: a cross-reference stream completes the table.
            if (const auto* stream = dict.get("XRefStm"); stream && stream->is(Object::Type::number) &&
                                                         stream->number > 0 && stream->number < static_cast<double>(data_.size())) {
                try {
                    load_xref_section(static_cast<std::size_t>(stream->number));
                } catch (const std::invalid_argument&) {
                }
            }
        } else {
            const auto stream = parse_indirect(lexer, -1);
            if (!stream.is(Object::Type::stream) || !stream.get("Type") || stream.get("Type")->text != "XRef") {
                throw std::invalid_argument("Damaged cross-reference stream");
            }
            dict = stream;
            load_xref_stream(stream);
        }
        if (!trailer_.is_dict()) {
            trailer_ = dict;
            trailer_.type = Object::Type::dict;
        } else {
            for (const auto key : {"Root", "Info", "Encrypt", "ID"}) {
                if (!trailer_.get(key) && dict.get(key)) {
                    trailer_.dict->emplace_back(key, *dict.get(key));
                }
            }
        }
        if (const auto* prev = dict.get("Prev"); prev && prev->is(Object::Type::number) && prev->number >= 0) {
            return static_cast<std::uint64_t>(prev->number);
        }
        return std::nullopt;
    }

    void load_xref_stream(const Object& stream) {
        bool ok = false;
        const auto data = decode(stream, ok);
        const auto* w = stream.get("W");
        if (!w || !w->is(Object::Type::array) || w->array->size() < 3) {
            throw std::invalid_argument("Damaged cross-reference stream");
        }
        std::array<std::size_t, 3> widths{};
        for (std::size_t i = 0; i < 3; ++i) {
            widths[i] = static_cast<std::size_t>(std::clamp(number_of(&(*w->array)[i], 0), 0.0, 8.0));
        }
        const auto row = widths[0] + widths[1] + widths[2];
        if (row == 0) {
            throw std::invalid_argument("Damaged cross-reference stream");
        }
        std::vector<std::pair<std::uint64_t, std::uint64_t>> ranges;
        if (const auto* index = stream.get("Index"); index && index->is(Object::Type::array)) {
            for (std::size_t i = 0; i + 1 < index->array->size(); i += 2) {
                ranges.emplace_back(static_cast<std::uint64_t>(std::max(0.0, number_of(&(*index->array)[i], 0))),
                                    static_cast<std::uint64_t>(std::max(0.0, number_of(&(*index->array)[i + 1], 0))));
            }
        } else {
            ranges.emplace_back(0, static_cast<std::uint64_t>(std::max(0.0, number_of(stream.get("Size"), 0))));
        }
        std::size_t at = 0;
        const auto field = [&](std::size_t width, std::uint64_t fallback) {
            if (width == 0) {
                return fallback;
            }
            std::uint64_t value = 0;
            for (std::size_t i = 0; i < width; ++i) {
                value = (value << 8) | static_cast<unsigned char>(data[at++]);
            }
            return value;
        };
        for (const auto& [first, count] : ranges) {
            for (std::uint64_t i = 0; i < count && at + row <= data.size(); ++i) {
                const auto type = field(widths[0], 1);
                const auto second = field(widths[1], 0);
                const auto third = field(widths[2], 0);
                const auto num = first + i;
                if (num >= 10000000) {
                    continue;
                }
                if (type == 1 && second > 0) {
                    xref_.try_emplace(static_cast<int>(num), Entry{false, second, 0, 0});
                } else if (type == 2 && second < 10000000) {
                    xref_.try_emplace(static_cast<int>(num), Entry{true, 0, static_cast<int>(second), static_cast<int>(std::min<std::uint64_t>(third, 1000000))});
                }
            }
        }
    }

    // Parses "num gen obj ... endobj" at the lexer position.
    Object parse_indirect(Lexer& lexer, int expected) {
        const auto num = lexer.integer();
        const auto gen = lexer.integer();
        if (!num || !gen || !lexer.keyword("obj") || (expected >= 0 && *num != static_cast<std::uint64_t>(expected))) {
            throw std::invalid_argument("Damaged object");
        }
        auto object = lexer.read();
        if (object.is_dict() && lexer.keyword("stream")) {
            auto start = lexer.pos;
            // "stream" is followed by CRLF or LF (sometimes a lone CR).
            if (start < data_.size() && data_[start] == '\r') {
                ++start;
            }
            if (start < data_.size() && data_[start] == '\n') {
                ++start;
            }
            std::optional<std::size_t> length;
            if (const auto* declared = object.get("Length")) {
                const auto value = resolve(*declared);
                if (value.is(Object::Type::number) && value.number >= 0 &&
                    value.number <= static_cast<double>(data_.size() - start)) {
                    length = static_cast<std::size_t>(value.number);
                    Lexer check(data_, start + *length);
                    if (!check.keyword("endstream")) {
                        length.reset();
                    }
                }
            }
            if (!length) {
                auto end = data_.find("endstream", start);
                if (end == std::string_view::npos) {
                    end = data_.size();
                }
                auto stop = end;
                if (stop > start && data_[stop - 1] == '\n') {
                    --stop;
                }
                if (stop > start && data_[stop - 1] == '\r') {
                    --stop;
                }
                length = stop - start;
            }
            object.type = Object::Type::stream;
            object.data = data_.substr(start, *length);
        }
        return object;
    }

    Object load_at(std::uint64_t offset, int num) {
        if (offset >= data_.size()) {
            return {};
        }
        Lexer lexer(data_, static_cast<std::size_t>(offset));
        return parse_indirect(lexer, num);
    }

    Object load_compressed(const Entry& entry) {
        auto found = streams_.find(entry.stream);
        if (found == streams_.end()) {
            if (streams_.size() > 10000) {
                return {};
            }
            ObjectStream parsed;
            const auto stream = get(entry.stream);
            if (stream.is(Object::Type::stream)) {
                bool ok = false;
                parsed.data = decode(stream, ok);
                parsed.first = static_cast<std::size_t>(std::max(0.0, number_of(stream.get("First"), 0)));
                const auto count = static_cast<std::size_t>(std::clamp(number_of(stream.get("N"), 0), 0.0, 1000000.0));
                Lexer header(parsed.data);
                for (std::size_t i = 0; i < count; ++i) {
                    const auto num = header.integer();
                    const auto offset = header.integer();
                    if (!num || !offset) {
                        break;
                    }
                    parsed.offsets.emplace_back(static_cast<int>(std::min<std::uint64_t>(*num, 10000000)),
                                                static_cast<std::size_t>(std::min<std::uint64_t>(*offset, parsed.data.size())));
                }
            }
            found = streams_.emplace(entry.stream, std::move(parsed)).first;
        }
        const auto& stream = found->second;
        if (entry.index < 0 || static_cast<std::size_t>(entry.index) >= stream.offsets.size()) {
            return {};
        }
        const auto position = stream.first + stream.offsets[static_cast<std::size_t>(entry.index)].second;
        if (position >= stream.data.size()) {
            return {};
        }
        Lexer lexer(stream.data, position);
        auto object = lexer.read();
        if (object.is(Object::Type::keyword)) {
            return {};
        }
        return object;
    }

    // Rebuilds the cross-reference table from the "n g obj" markers in the file.
    void reconstruct() {
        xref_.clear();
        cache_.clear();
        streams_.clear();
        trailer_ = {};
        xref_sections = 0;
        for (auto at = data_.find("obj"); at != std::string_view::npos; at = data_.find("obj", at + 3)) {
            if (at + 3 < data_.size() && is_regular(data_[at + 3])) {
                continue;
            }
            auto cursor = at;
            const auto skip_back_space = [&] {
                while (cursor > 0 && is_white(data_[cursor - 1])) {
                    --cursor;
                }
            };
            const auto skip_back_digits = [&] {
                const auto end = cursor;
                while (cursor > 0 && data_[cursor - 1] >= '0' && data_[cursor - 1] <= '9' && end - cursor < 10) {
                    --cursor;
                }
                return end - cursor;
            };
            skip_back_space();
            if (skip_back_digits() == 0) {
                continue;
            }
            const auto before = cursor;
            skip_back_space();
            if (cursor == before) {
                continue;
            }
            if (skip_back_digits() == 0) {
                continue;
            }
            if (cursor > 0 && is_regular(data_[cursor - 1])) {
                continue;
            }
            Lexer lexer(data_, cursor);
            const auto num = lexer.integer();
            if (num && *num < 10000000) {
                xref_[static_cast<int>(*num)] = Entry{false, cursor, 0, 0};
            }
        }
        // Objects inside object streams.
        std::vector<int> numbers;
        for (const auto& [num, entry] : xref_) {
            numbers.push_back(num);
        }
        std::sort(numbers.begin(), numbers.end());
        std::optional<Object> catalog;
        for (const auto num : numbers) {
            const auto object = get(num);
            const auto* type = object.get("Type");
            if (!type) {
                continue;
            }
            if (type->text == "ObjStm" && object.is(Object::Type::stream)) {
                bool ok = false;
                const auto data = decode(object, ok);
                Lexer header(data);
                const auto count = static_cast<std::size_t>(std::clamp(number_of(object.get("N"), 0), 0.0, 1000000.0));
                for (std::size_t i = 0; i < count; ++i) {
                    const auto member = header.integer();
                    const auto offset = header.integer();
                    if (!member || !offset || *member >= 10000000) {
                        break;
                    }
                    xref_.try_emplace(static_cast<int>(*member), Entry{true, 0, num, static_cast<int>(i)});
                }
            } else if (type->text == "XRef" && object.is(Object::Type::stream) && !trailer_.is_dict()) {
                trailer_ = object;
                trailer_.type = Object::Type::dict;
            } else if (type->text == "Catalog") {
                catalog = Object{};
                catalog->type = Object::Type::ref;
                catalog->num = num;
            }
        }
        cache_.clear();
        const auto trailer = data_.rfind("trailer");
        if (trailer != std::string_view::npos) {
            Lexer lexer(data_, trailer + 7);
            auto dict = lexer.read();
            if (dict.is_dict() && dict.get("Root")) {
                trailer_ = dict;
            }
        }
        if (!trailer_.is_dict()) {
            trailer_.type = Object::Type::dict;
            trailer_.dict = std::make_shared<Dict>();
        }
        if ((!trailer_.get("Root") || !resolve(*trailer_.get("Root")).is_dict()) && catalog) {
            auto copy = std::make_shared<Dict>(*trailer_.dict);
            copy->erase(std::remove_if(copy->begin(), copy->end(), [](const auto& item) { return item.first == "Root"; }),
                        copy->end());
            copy->emplace_back("Root", *catalog);
            trailer_.dict = copy;
        }
    }

    std::string_view data_;
    std::unordered_map<int, Entry> xref_;
    std::unordered_map<int, Object> cache_;
    std::unordered_map<int, ObjectStream> streams_;
    std::unordered_set<int> loading_;
    Object trailer_;
    int depth_{};
    std::size_t decoded_{};
};

// ---------------------------------------------------------------------------------------------------------------
// Fonts

struct CodeRange {
    std::size_t length;
    std::uint32_t low;
    std::uint32_t high;
};

struct Font {
    std::string name;
    bool composite{};
    bool utf16_codes{}; // predefined Uni...-UCS2 / UTF16 CMaps
    bool has_unicode{};  // ToUnicode or a usable encoding
    std::vector<CodeRange> codespace;
    std::unordered_map<std::uint32_t, std::string> to_unicode;
    std::array<std::string, 256> simple;
    // Glyph widths in thousandths of an em.
    std::vector<std::tuple<std::uint32_t, std::uint32_t, double>> widths;
    double default_width{};
    std::size_t missing{};

    [[nodiscard]] double width(std::uint32_t code) const {
        auto found = std::upper_bound(widths.begin(), widths.end(), code,
                                      [](std::uint32_t value, const auto& range) { return value < std::get<0>(range); });
        if (found != widths.begin()) {
            --found;
            if (code >= std::get<0>(*found) && code <= std::get<1>(*found)) {
                return std::get<2>(*found);
            }
        }
        return default_width;
    }
};

std::uint32_t code_value(std::string_view bytes) {
    std::uint32_t value = 0;
    for (const auto byte : bytes.substr(0, 4)) {
        value = (value << 8) | static_cast<unsigned char>(byte);
    }
    return value;
}

// Unicode text of a CMap destination (UTF-16BE), optionally offset on its last unit.
std::string cmap_destination(std::string bytes, std::uint32_t offset) {
    if (offset > 0 && bytes.size() >= 2) {
        auto last = (static_cast<unsigned char>(bytes[bytes.size() - 2]) << 8) | static_cast<unsigned char>(bytes.back());
        last += static_cast<int>(offset);
        bytes[bytes.size() - 2] = static_cast<char>((last >> 8) & 0xFF);
        bytes.back() = static_cast<char>(last & 0xFF);
    } else if (offset > 0 && bytes.size() == 1) {
        bytes[0] = static_cast<char>(static_cast<unsigned char>(bytes[0]) + offset);
    }
    if (bytes.size() == 1) {
        bytes.insert(bytes.begin(), '\0');
    }
    return utf16be_to_utf8(bytes);
}

void parse_cmap(std::string_view data, Font& font, bool unicode) {
    Lexer lexer(data);
    std::vector<Object> operands;
    std::size_t entries = 0;
    while (!lexer.at_end() && entries < 200000) {
        auto object = lexer.read();
        if (!object.is(Object::Type::keyword)) {
            operands.push_back(std::move(object));
            if (operands.size() > 3000) {
                operands.erase(operands.begin(), operands.begin() + 1000);
            }
            continue;
        }
        const auto& word = object.text;
        if (word == "begincodespacerange" || word == "beginbfchar" || word == "beginbfrange" ||
            word == "begincidrange" || word == "begincidchar") {
            operands.clear();
        } else if (word == "endcodespacerange") {
            for (std::size_t i = 0; i + 1 < operands.size(); i += 2) {
                const auto& low = operands[i].text;
                const auto& high = operands[i + 1].text;
                if (!low.empty() && low.size() <= 4 && low.size() == high.size()) {
                    font.codespace.push_back({low.size(), code_value(low), code_value(high)});
                }
            }
            operands.clear();
        } else if (word == "endbfchar" && unicode) {
            for (std::size_t i = 0; i + 1 < operands.size(); i += 2, ++entries) {
                if (operands[i].is(Object::Type::string)) {
                    const auto& destination = operands[i + 1];
                    if (destination.is(Object::Type::string)) {
                        font.to_unicode[code_value(operands[i].text)] = cmap_destination(destination.text, 0);
                    } else if (destination.is(Object::Type::name)) {
                        if (const auto point = glyph_unicode(destination.text)) {
                            std::string text;
                            append_text(text, *point);
                            font.to_unicode[code_value(operands[i].text)] = text;
                        }
                    }
                }
            }
            operands.clear();
        } else if (word == "endbfrange" && unicode) {
            for (std::size_t i = 0; i + 2 < operands.size(); i += 3) {
                if (!operands[i].is(Object::Type::string) || !operands[i + 1].is(Object::Type::string)) {
                    continue;
                }
                const auto low = code_value(operands[i].text);
                const auto high = code_value(operands[i + 1].text);
                if (high < low || high - low > 65535) {
                    continue;
                }
                const auto& destination = operands[i + 2];
                for (std::uint32_t code = low; code <= high && entries < 200000; ++code, ++entries) {
                    if (destination.is(Object::Type::string)) {
                        font.to_unicode[code] = cmap_destination(destination.text, code - low);
                    } else if (destination.is(Object::Type::array) && code - low < destination.array->size()) {
                        const auto& item = (*destination.array)[code - low];
                        if (item.is(Object::Type::string)) {
                            font.to_unicode[code] = cmap_destination(item.text, 0);
                        }
                    }
                }
            }
            operands.clear();
        } else if (word == "endcidrange" || word == "endcidchar" || word == "def" || word == "usecmap") {
            operands.clear();
        }
    }
}

class FontCache {
public:
    explicit FontCache(Pdf& pdf) : pdf_(pdf) {}

    Font& get(const Object& reference, const std::string& resource_name) {
        const auto key = reference.is(Object::Type::ref) ? reference.num : -(static_cast<int>(direct_.size()) + 1);
        if (reference.is(Object::Type::ref)) {
            if (const auto found = fonts_.find(key); found != fonts_.end()) {
                return *found->second;
            }
        } else if (direct_.size() >= 1000) {
            return *direct_.back();
        }
        auto font = std::make_unique<Font>();
        font->name = resource_name;
        build(pdf_.resolve(reference), *font);
        auto& result = *font;
        if (reference.is(Object::Type::ref)) {
            fonts_.emplace(key, std::move(font));
        } else {
            direct_.push_back(std::move(font));
        }
        return result;
    }

    template<class Visit>
    void each(Visit visit) const {
        for (const auto& [key, font] : fonts_) {
            visit(*font);
        }
        for (const auto& font : direct_) {
            visit(*font);
        }
    }

private:
    void build(const Object& dict, Font& font) {
        if (!dict.is_dict()) {
            return;
        }
        const auto subtype = pdf_.resolve(dict.get("Subtype") ? *dict.get("Subtype") : null_object).text;
        if (const auto* base = dict.get("BaseFont")) {
            const auto name = pdf_.resolve(*base).text;
            if (!name.empty()) {
                font.name = name.substr(name.find('+') == 6 ? 7 : 0);
            }
        }
        font.composite = subtype == "Type0";
        bool ok = false;
        if (const auto* to_unicode = dict.get("ToUnicode")) {
            const auto stream = pdf_.resolve(*to_unicode);
            if (stream.is(Object::Type::stream)) {
                const auto data = pdf_.decode(stream, ok);
                parse_cmap(data, font, true);
                font.has_unicode = !font.to_unicode.empty();
            }
        }
        const auto encoding = pdf_.resolve(dict.get("Encoding") ? *dict.get("Encoding") : null_object);
        if (font.composite) {
            font.codespace.clear(); // the ToUnicode codespace does not define the code lengths
            if (encoding.is(Object::Type::name)) {
                const auto& name = encoding.text;
                font.utf16_codes = name.starts_with("Uni") && (name.find("UCS2") != std::string::npos ||
                                                               name.find("UTF16") != std::string::npos);
            } else if (encoding.is(Object::Type::stream)) {
                Font scratch;
                parse_cmap(pdf_.decode(encoding, ok), scratch, false);
                font.codespace = std::move(scratch.codespace);
            }
            font.has_unicode = font.has_unicode || font.utf16_codes;
            font.default_width = 1000;
            const auto descendants = pdf_.resolve(dict.get("DescendantFonts") ? *dict.get("DescendantFonts") : null_object);
            if (descendants.is(Object::Type::array) && !descendants.array->empty()) {
                const auto descendant = pdf_.resolve(descendants.array->front());
                font.default_width = number_of(descendant.get("DW"), 1000);
                const auto w = pdf_.resolve(descendant.get("W") ? *descendant.get("W") : null_object);
                if (w.is(Object::Type::array)) {
                    const auto& items = *w.array;
                    for (std::size_t i = 0; i + 1 < items.size() && font.widths.size() < 100000;) {
                        const auto first = static_cast<std::uint32_t>(std::max(0.0, number_of(&items[i], 0)));
                        const auto second = pdf_.resolve(items[i + 1]);
                        if (second.is(Object::Type::array)) {
                            for (std::size_t k = 0; k < second.array->size(); ++k) {
                                const auto code = first + static_cast<std::uint32_t>(k);
                                font.widths.emplace_back(code, code, number_of(&(*second.array)[k], font.default_width));
                            }
                            i += 2;
                        } else if (i + 2 < items.size()) {
                            const auto last = static_cast<std::uint32_t>(std::max(0.0, number_of(&second, 0)));
                            font.widths.emplace_back(first, std::max(first, last), number_of(&items[i + 2], font.default_width));
                            i += 3;
                        } else {
                            break;
                        }
                    }
                }
            }
        } else {
            auto base = subtype == "Type1" || subtype == "MMType1" ? BaseEncoding::standard : BaseEncoding::win_ansi;
            const auto base_name = encoding.is(Object::Type::name)
                                       ? encoding.text
                                       : pdf_.resolve(encoding.get("BaseEncoding") ? *encoding.get("BaseEncoding") : null_object).text;
            if (base_name == "WinAnsiEncoding") {
                base = BaseEncoding::win_ansi;
            } else if (base_name == "MacRomanEncoding") {
                base = BaseEncoding::mac_roman;
            } else if (base_name == "StandardEncoding") {
                base = BaseEncoding::standard;
            }
            for (unsigned code = 0; code < 256; ++code) {
                append_text(font.simple[code], base_encoding(base, code));
            }
            if (const auto* differences = encoding.get("Differences")) {
                const auto list = pdf_.resolve(*differences);
                if (list.is(Object::Type::array)) {
                    long code = 0;
                    for (const auto& item : *list.array) {
                        if (item.is(Object::Type::number)) {
                            code = static_cast<long>(item.number);
                        } else if (item.is(Object::Type::name)) {
                            if (code >= 0 && code < 256) {
                                font.simple[static_cast<std::size_t>(code)].clear();
                                if (const auto point = glyph_unicode(item.text)) {
                                    append_text(font.simple[static_cast<std::size_t>(code)], *point);
                                } else if (item.text.find('_') != std::string::npos) {
                                    // "f_f_i": a ligature of named glyphs.
                                    std::string_view rest = item.text;
                                    while (!rest.empty()) {
                                        const auto underscore = rest.find('_');
                                        if (const auto part = glyph_unicode(rest.substr(0, underscore))) {
                                            append_text(font.simple[static_cast<std::size_t>(code)], *part);
                                        }
                                        rest = underscore == std::string_view::npos ? std::string_view{} : rest.substr(underscore + 1);
                                    }
                                }
                            }
                            ++code;
                        }
                    }
                }
            }
            font.has_unicode = true;
            const auto first = static_cast<std::uint32_t>(std::clamp(number_of(dict.get("FirstChar"), 0), 0.0, 255.0));
            const auto widths = pdf_.resolve(dict.get("Widths") ? *dict.get("Widths") : null_object);
            const auto descriptor = pdf_.resolve(dict.get("FontDescriptor") ? *dict.get("FontDescriptor") : null_object);
            font.default_width = number_of(descriptor.get("MissingWidth"), 0);
            if (widths.is(Object::Type::array)) {
                for (std::size_t k = 0; k < widths.array->size() && k < 256; ++k) {
                    const auto code = first + static_cast<std::uint32_t>(k);
                    const auto width = pdf_.resolve((*widths.array)[k]);
                    font.widths.emplace_back(code, code, number_of(&width, font.default_width));
                }
            }
            if (subtype == "Type3") {
                // Type 3 widths are in glyph space scaled by /FontMatrix.
                const auto matrix = pdf_.resolve(dict.get("FontMatrix") ? *dict.get("FontMatrix") : null_object);
                const double scale = matrix.is(Object::Type::array) && !matrix.array->empty()
                                         ? number_of(&matrix.array->front(), 0.001) * 1000
                                         : 1.0;
                for (auto& item : font.widths) {
                    std::get<2>(item) *= scale;
                }
            }
        }
        std::sort(font.widths.begin(), font.widths.end());
        if (font.default_width <= 0) {
            font.default_width = 500; // unknown: half an em
        }
    }

    Pdf& pdf_;
    std::map<int, std::unique_ptr<Font>> fonts_;
    std::vector<std::unique_ptr<Font>> direct_;
};

// ---------------------------------------------------------------------------------------------------------------
// Content streams

struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    [[nodiscard]] Matrix operator*(const Matrix& m) const {
        return {a * m.a + b * m.c, a * m.b + b * m.d, c * m.a + d * m.c, c * m.b + d * m.d, e * m.a + f * m.c + m.e,
                e * m.b + f * m.d + m.f};
    }
};

struct GraphicsState {
    Matrix ctm;
    Font* font{};
    double font_size{12};
    double char_spacing{};
    double word_spacing{};
    double scale{1};
    double leading{};
};

class PageText {
public:
    PageText(Pdf& pdf, FontCache& fonts, std::vector<std::string>& unsupported)
        : pdf_(pdf), fonts_(fonts), unsupported_(unsupported) {}

    void run(std::string_view content, const Object& resources, int depth) {
        if (depth > 8 || ++forms_ > 2000) {
            return;
        }
        Lexer lexer(content);
        std::vector<Object> operands;
        while (!lexer.at_end()) {
            auto object = lexer.read();
            if (!object.is(Object::Type::keyword)) {
                operands.push_back(std::move(object));
                if (operands.size() > 512) {
                    operands.erase(operands.begin(), operands.begin() + 256);
                }
                continue;
            }
            operate(object.text, operands, resources, depth, lexer);
            operands.clear();
        }
    }

    // The page text. Visual line wraps inside a paragraph become spaces: a line that continues the previous one
    // (about one line height below it, not indented, and the previous line full up to the paragraph's right edge)
    // is joined to it. Other line breaks stay; a deliberate break after a sentence end becomes a paragraph break.
    std::string text() {
        for (auto& line : lines_) {
            while (!line.text.empty() && (line.text.back() == ' ' || line.text.back() == '\t')) {
                line.text.pop_back();
            }
        }
        // Right edge of each paragraph run (lines linked by wraps).
        std::vector<double> right(lines_.size());
        for (std::size_t begin = 0; begin < lines_.size();) {
            auto end = begin + 1;
            while (end < lines_.size() && !lines_[end].paragraph_before) {
                ++end;
            }
            double edge = lines_[begin].end;
            for (auto i = begin; i < end; ++i) {
                edge = std::max(edge, lines_[i].end);
            }
            std::fill(right.begin() + static_cast<std::ptrdiff_t>(begin), right.begin() + static_cast<std::ptrdiff_t>(end), edge);
            begin = end;
        }
        std::string result;
        for (std::size_t i = 0; i < lines_.size(); ++i) {
            const auto& line = lines_[i];
            if (line.text.empty()) {
                continue;
            }
            if (result.empty()) {
                result = line.text;
                continue;
            }
            while (!result.empty() && (result.back() == ' ' || result.back() == '\t')) {
                result.pop_back();
            }
            const auto& previous = lines_[i - 1];
            if (line.paragraph_before || previous.text.empty()) {
                result += "\n\n";
                result += line.text;
                continue;
            }
            const auto height = std::max(line.height, previous.height);
            const bool indented = line.start - previous.start > height;
            // Would the first word of this line have fitted at the end of the previous one?
            const auto first_word = std::min(line.text.find(' '), line.text.size());
            std::size_t first_word_chars = 0;
            for (std::size_t k = 0; k < first_word; ++k) {
                first_word_chars += (static_cast<unsigned char>(line.text[k]) & 0xC0) != 0x80;
            }
            const auto character = line.glyphs > 0 ? std::max(0.0, line.end - line.start) / static_cast<double>(line.glyphs)
                                                   : 0.5 * height;
            const bool fitted = right[i] - previous.end > static_cast<double>(first_word_chars + 2) * character;
            if (indented || fitted) {
                static constexpr std::array<std::string_view, 9> endings{".", "!", "?", ":", "»", "\"", "”", "…", ";"};
                const bool sentence_end = std::any_of(endings.begin(), endings.end(),
                                                      [&](std::string_view ending) { return result.ends_with(ending); });
                result += indented || sentence_end ? "\n\n" : "\n";
                result += line.text;
                continue;
            }
            // A wrap. A word cut by a hyphenation mark is rejoined; an ordinary hyphen is kept ("co-intéressés",
            // "fortune--que") because it is usually part of the word.
            UChar32 next = 0;
            {
                const auto* units = reinterpret_cast<const uint8_t*>(line.text.data());
                int32_t index = 0;
                U8_NEXT(units, index, static_cast<int32_t>(std::min<std::size_t>(line.text.size(), 8)), next);
            }
            const bool lower = next > 0 && u_islower(next);
            if (lower && (result.ends_with("\xC2\xAD") || result.ends_with("\xE2\x80\x90"))) {
                result.resize(result.size() - (result.ends_with("\xC2\xAD") ? 2 : 3));
            } else if (!(lower && result.ends_with("-"))) {
                result += ' ';
            }
            result += line.text;
        }
        return result;
    }

private:
    static double num(const std::vector<Object>& operands, std::size_t from_end) {
        if (from_end == 0 || from_end > operands.size()) {
            return 0;
        }
        return number_of(&operands[operands.size() - from_end], 0);
    }

    void set_text_matrix(const Matrix& m) { text_matrix_ = line_matrix_ = m; }

    void move_line(double tx, double ty) {
        line_matrix_ = Matrix{1, 0, 0, 1, tx, ty} * line_matrix_;
        text_matrix_ = line_matrix_;
    }

    void operate(const std::string& op, std::vector<Object>& operands, const Object& resources, int depth, Lexer& lexer) {
        auto& gs = state_;
        if (op == "q") {
            if (stack_.size() < 256) {
                stack_.push_back(gs);
            }
        } else if (op == "Q") {
            if (!stack_.empty()) {
                gs = stack_.back();
                stack_.pop_back();
            }
        } else if (op == "cm" && operands.size() >= 6) {
            gs.ctm = Matrix{num(operands, 6), num(operands, 5), num(operands, 4), num(operands, 3), num(operands, 2),
                            num(operands, 1)} * gs.ctm;
        } else if (op == "BT") {
            set_text_matrix({});
        } else if (op == "Tf" && operands.size() >= 2) {
            gs.font_size = num(operands, 1);
            const auto& name = operands[operands.size() - 2];
            gs.font = nullptr;
            const auto fonts = pdf_.resolve(resources.get("Font") ? *resources.get("Font") : null_object);
            if (name.is(Object::Type::name)) {
                if (const auto* reference = fonts.get(name.text)) {
                    gs.font = &fonts_.get(*reference, name.text);
                }
            }
        } else if (op == "Tc" && !operands.empty()) {
            gs.char_spacing = num(operands, 1);
        } else if (op == "Tw" && !operands.empty()) {
            gs.word_spacing = num(operands, 1);
        } else if (op == "Tz" && !operands.empty()) {
            gs.scale = num(operands, 1) / 100.0;
        } else if (op == "TL" && !operands.empty()) {
            gs.leading = num(operands, 1);
        } else if (op == "Td" && operands.size() >= 2) {
            move_line(num(operands, 2), num(operands, 1));
        } else if (op == "TD" && operands.size() >= 2) {
            gs.leading = -num(operands, 1);
            move_line(num(operands, 2), num(operands, 1));
        } else if (op == "Tm" && operands.size() >= 6) {
            set_text_matrix({num(operands, 6), num(operands, 5), num(operands, 4), num(operands, 3), num(operands, 2),
                             num(operands, 1)});
        } else if (op == "T*") {
            move_line(0, -gs.leading);
        } else if (op == "Tj" && !operands.empty()) {
            show(operands.back().text);
        } else if (op == "'" && !operands.empty()) {
            move_line(0, -gs.leading);
            show(operands.back().text);
        } else if (op == "\"" && operands.size() >= 3) {
            gs.word_spacing = num(operands, 3);
            gs.char_spacing = num(operands, 2);
            move_line(0, -gs.leading);
            show(operands.back().text);
        } else if (op == "TJ" && !operands.empty() && operands.back().is(Object::Type::array)) {
            for (const auto& item : *operands.back().array) {
                if (item.is(Object::Type::string)) {
                    show(item.text);
                } else if (item.is(Object::Type::number)) {
                    const auto tx = -item.number / 1000.0 * gs.font_size * gs.scale;
                    text_matrix_ = Matrix{1, 0, 0, 1, tx, 0} * text_matrix_;
                }
            }
        } else if (op == "Do" && !operands.empty() && operands.back().is(Object::Type::name)) {
            const auto xobjects = pdf_.resolve(resources.get("XObject") ? *resources.get("XObject") : null_object);
            const auto* reference = xobjects.get(operands.back().text);
            if (!reference) {
                return;
            }
            if (reference->is(Object::Type::ref) && active_forms_.contains(reference->num)) {
                return;
            }
            const auto form = pdf_.resolve(*reference);
            const auto* subtype = form.get("Subtype");
            if (!form.is(Object::Type::stream) || !subtype || subtype->text != "Form") {
                return;
            }
            bool ok = false;
            std::string filter;
            const auto content = pdf_.decode(form, ok, &filter);
            if (!filter.empty()) {
                unsupported_.push_back(filter);
            }
            const auto saved = gs;
            const auto saved_text = text_matrix_;
            const auto saved_line = line_matrix_;
            const auto saved_stack = stack_.size();
            const auto matrix = pdf_.resolve(form.get("Matrix") ? *form.get("Matrix") : null_object);
            if (matrix.is(Object::Type::array) && matrix.array->size() >= 6) {
                const auto& m = *matrix.array;
                gs.ctm = Matrix{number_of(&m[0], 1), number_of(&m[1], 0), number_of(&m[2], 0), number_of(&m[3], 1),
                                number_of(&m[4], 0), number_of(&m[5], 0)} * gs.ctm;
            }
            auto form_resources = pdf_.resolve(form.get("Resources") ? *form.get("Resources") : null_object);
            if (reference->is(Object::Type::ref)) {
                active_forms_.insert(reference->num);
            }
            run(content, form_resources.is_dict() ? form_resources : resources, depth + 1);
            if (reference->is(Object::Type::ref)) {
                active_forms_.erase(reference->num);
            }
            stack_.resize(std::min(stack_.size(), saved_stack));
            state_ = saved;
            text_matrix_ = saved_text;
            line_matrix_ = saved_line;
        } else if (op == "BI") {
            // Inline image: skip the dictionary, then the binary data up to "EI".
            for (int guard = 0; guard < 1000 && !lexer.at_end(); ++guard) {
                const auto item = lexer.read();
                if (item.is_keyword("ID")) {
                    break;
                }
            }
            const auto data = lexer.data();
            auto at = lexer.pos + 1;
            for (;;) {
                const auto found = data.find("EI", at);
                if (found == std::string_view::npos) {
                    lexer.pos = data.size();
                    break;
                }
                if ((found == 0 || is_white(data[found - 1])) && (found + 2 >= data.size() || !is_regular(data[found + 2]))) {
                    lexer.pos = found + 2;
                    break;
                }
                at = found + 2;
            }
        }
    }

    void show(std::string_view bytes) {
        auto& gs = state_;
        Font* font = gs.font;
        const auto trm = text_matrix_ * gs.ctm;
        const auto height = std::max(1e-6, std::hypot(trm.c, trm.d) * std::abs(gs.font_size));
        const auto dx_norm = std::hypot(trm.a, trm.b);
        const double dir_x = dx_norm > 1e-9 ? trm.a / dx_norm : 1;
        const double dir_y = dx_norm > 1e-9 ? trm.b / dx_norm : 0;
        std::string text;
        double advance = 0;
        std::size_t i = 0;
        while (i < bytes.size()) {
            std::size_t length = 1;
            if (font && font->composite) {
                length = 2;
                for (std::size_t candidate = 1; candidate <= 4 && !font->codespace.empty(); ++candidate) {
                    if (i + candidate > bytes.size()) {
                        break;
                    }
                    const auto value = code_value(bytes.substr(i, candidate));
                    const bool match = std::any_of(font->codespace.begin(), font->codespace.end(), [&](const CodeRange& range) {
                        return range.length == candidate && value >= range.low && value <= range.high;
                    });
                    if (match) {
                        length = candidate;
                        break;
                    }
                }
                length = std::min(length, bytes.size() - i);
            }
            const auto code = code_value(bytes.substr(i, length));
            i += length;
            if (font) {
                if (const auto found = font->to_unicode.find(code); found != font->to_unicode.end()) {
                    text += found->second;
                } else if (!font->composite) {
                    text += font->simple[code & 0xFF];
                } else if (font->utf16_codes) {
                    append_text(text, code);
                } else {
                    ++font->missing;
                }
            } else {
                append_text(text, base_encoding(BaseEncoding::win_ansi, code & 0xFF));
            }
            const double width = font ? font->width(code) : 500;
            const bool space = length == 1 && code == 32;
            advance += (width / 1000.0 * gs.font_size + gs.char_spacing + (space ? gs.word_spacing : 0)) * gs.scale;
        }
        // Separators from the distance to the previous text, in the direction of the current line.
        const double x = trm.e;
        const double y = trm.f;
        const auto along = [&](double px, double py) { return px * dir_x + py * dir_y; };
        if (!text.empty()) {
            bool new_line = !has_last_;
            bool paragraph = false;
            if (has_last_) {
                const double gap_x = along(x - last_x_, y - last_y_);
                const double gap_y = -(x - last_x_) * dir_y + (y - last_y_) * dir_x;
                const auto line_height = std::max(height, last_height_);
                if (std::abs(gap_y) > 0.5 * line_height) {
                    new_line = true;
                    // A larger gap, or a move up (next column, text out of order), ends the paragraph.
                    paragraph = gap_y < -1.8 * line_height || gap_y > 0;
                } else if (gap_x > 0.18 * line_height && !lines_.back().text.empty() && lines_.back().text.back() != ' ' &&
                           text.front() != ' ') {
                    lines_.back().text += ' ';
                    ++lines_.back().glyphs;
                }
            }
            if (new_line) {
                Line line;
                line.start = along(x, y);
                line.end = line.start;
                line.paragraph_before = paragraph;
                lines_.push_back(std::move(line));
            }
            auto& line = lines_.back();
            line.text += text;
            for (const auto c : text) {
                line.glyphs += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
            }
            line.height = std::max(line.height, height);
        }
        text_matrix_ = Matrix{1, 0, 0, 1, advance, 0} * text_matrix_;
        if (!text.empty()) {
            const auto end = text_matrix_ * gs.ctm;
            last_x_ = end.e;
            last_y_ = end.f;
            last_height_ = height;
            has_last_ = true;
            lines_.back().end = std::max(lines_.back().end, along(end.e, end.f));
        }
    }

    struct Line {
        std::string text;
        double start{};
        double end{};
        double height{};
        std::size_t glyphs{};
        bool paragraph_before{};
    };

    Pdf& pdf_;
    FontCache& fonts_;
    std::vector<std::string>& unsupported_;
    GraphicsState state_;
    std::vector<GraphicsState> stack_;
    Matrix text_matrix_;
    Matrix line_matrix_;
    std::set<int> active_forms_;
    std::vector<Line> lines_;
    double last_x_{};
    double last_y_{};
    double last_height_{};
    bool has_last_{};
    int forms_{};
};

// ---------------------------------------------------------------------------------------------------------------
// XMP packet values: <tag>value</tag> or tag="value".

std::string xmp_value(std::string_view xml, std::string_view tag) {
    const auto open = "<" + std::string(tag);
    for (auto at = xml.find(open); at != std::string_view::npos; at = xml.find(open, at + 1)) {
        const auto after = at + open.size();
        if (after < xml.size() && (xml[after] == '>' || is_white(xml[after]))) {
            const auto gt = xml.find('>', after);
            if (gt == std::string_view::npos || xml[gt - 1] == '/') {
                continue;
            }
            const auto close = xml.find("</" + std::string(tag), gt);
            if (close == std::string_view::npos) {
                continue;
            }
            auto value = xml.substr(gt + 1, close - gt - 1);
            // rdf:Alt / rdf:Seq: the first rdf:li.
            if (const auto li = value.find("<rdf:li"); li != std::string_view::npos) {
                const auto li_end = value.find('>', li);
                const auto li_close = value.find("</rdf:li>", li);
                if (li_end != std::string_view::npos && li_close != std::string_view::npos && li_close > li_end) {
                    value = value.substr(li_end + 1, li_close - li_end - 1);
                }
            }
            if (value.find('<') == std::string_view::npos) {
                return std::string(trim_ascii(value));
            }
        }
    }
    const auto attribute = std::string(tag) + "=";
    for (auto at = xml.find(attribute); at != std::string_view::npos; at = xml.find(attribute, at + 1)) {
        if (at > 0 && !is_white(xml[at - 1])) {
            continue;
        }
        const auto quote_at = at + attribute.size();
        if (quote_at >= xml.size() || (xml[quote_at] != '"' && xml[quote_at] != '\'')) {
            continue;
        }
        const auto end = xml.find(xml[quote_at], quote_at + 1);
        if (end != std::string_view::npos) {
            return std::string(trim_ascii(xml.substr(quote_at + 1, end - quote_at - 1)));
        }
    }
    return {};
}

std::string xml_unescape(std::string value) {
    std::string result;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '&') {
            const auto end = value.find(';', i);
            if (end != std::string::npos && end - i <= 6) {
                const auto name = std::string_view(value).substr(i + 1, end - i - 1);
                const char replacement = name == "amp" ? '&' : name == "lt" ? '<' : name == "gt" ? '>'
                                       : name == "quot" ? '"' : name == "apos" ? '\'' : '\0';
                if (replacement) {
                    result += replacement;
                    i = end;
                    continue;
                }
            }
        }
        result += value[i];
    }
    return result;
}

class PdfExtractor final : public TextExtractor {
public:
    std::string id() const override { return "pdf"; }
    std::string version() const override { return "1"; }

    ExtractedText extract(std::string_view bytes) const override {
        Pdf pdf(bytes);
        if (pdf.trailer().get("Encrypt") && !pdf.resolve(*pdf.trailer().get("Encrypt")).is(Object::Type::null)) {
            throw std::invalid_argument("Encrypted PDF files are not supported");
        }
        ExtractedText result;
        result.encoding = "PDF";
        const auto catalog = pdf.resolve(*pdf.trailer().get("Root"));

        // Pages in document order, with inherited resources.
        std::vector<std::pair<Object, Object>> pages;
        std::set<int> visited;
        const std::function<void(const Object&, const Object&, int)> walk = [&](const Object& node_ref, const Object& inherited,
                                                                                 int depth) {
            if (depth > 64 || pages.size() >= max_pages) {
                return;
            }
            if (node_ref.is(Object::Type::ref) && !visited.insert(node_ref.num).second) {
                return;
            }
            const auto node = pdf.resolve(node_ref);
            if (!node.is_dict()) {
                return;
            }
            const auto* own = node.get("Resources");
            const auto resources = own ? pdf.resolve(*own) : inherited;
            const auto kids = pdf.resolve(node.get("Kids") ? *node.get("Kids") : null_object);
            const auto* type = node.get("Type");
            if (kids.is(Object::Type::array) && !(type && type->text == "Page")) {
                for (const auto& kid : *kids.array) {
                    walk(kid, resources, depth + 1);
                }
            } else {
                pages.emplace_back(node, resources);
            }
        };
        walk(catalog.get("Pages") ? *catalog.get("Pages") : null_object, Object{}, 0);

        FontCache fonts(pdf);
        std::vector<std::string> unsupported;
        Blocks blocks;
        std::vector<std::size_t> empty_pages;
        for (std::size_t index = 0; index < pages.size(); ++index) {
            const auto& [page, resources] = pages[index];
            PageText text(pdf, fonts, unsupported);
            const auto contents = pdf.resolve(page.get("Contents") ? *page.get("Contents") : null_object);
            std::vector<Object> streams;
            if (contents.is(Object::Type::array)) {
                for (const auto& item : *contents.array) {
                    streams.push_back(pdf.resolve(item));
                }
            } else {
                streams.push_back(contents);
            }
            std::string content;
            for (const auto& stream : streams) {
                bool ok = false;
                std::string filter;
                content += pdf.decode(stream, ok, &filter);
                content += '\n';
                if (!filter.empty()) {
                    unsupported.push_back(filter);
                }
            }
            try {
                text.run(content, resources, 0);
            } catch (const std::invalid_argument&) {
                add_warning(result, "Page " + std::to_string(index + 1) + " has a damaged content stream; its text may be incomplete.");
            }
            auto page_text = text.text();
            if (trim_ascii(page_text).empty()) {
                empty_pages.push_back(index + 1);
            } else {
                blocks.emplace_back(std::move(page_text), "page " + std::to_string(index + 1));
            }
        }
        assemble(result, blocks);

        // Metadata: Info dictionary, then XMP.
        add_metadata(result, "pdf_version", catalog.get("Version") ? pdf.resolve(*catalog.get("Version")).text : pdf.version);
        add_metadata(result, "pages", std::to_string(pages.size()));
        const auto info = pdf.resolve(pdf.trailer().get("Info") ? *pdf.trailer().get("Info") : null_object);
        static const std::array<std::pair<std::string_view, std::string_view>, 8> keys{{
            {"Title", "title"}, {"Author", "author"}, {"Subject", "subject"}, {"Keywords", "keywords"},
            {"Creator", "creator"}, {"Producer", "producer"}, {"CreationDate", "created"}, {"ModDate", "modified"}}};
        for (const auto& [name, key] : keys) {
            if (const auto* value = info.get(name)) {
                const auto resolved = pdf.resolve(*value);
                if (resolved.is(Object::Type::string)) {
                    auto text = text_string(resolved.text);
                    if (key == "created" || key == "modified") {
                        text = pdf_date(text);
                    }
                    add_metadata(result, std::string(key), text);
                }
            }
        }
        if (const auto* metadata = catalog.get("Metadata")) {
            const auto stream = pdf.resolve(*metadata);
            bool ok = false;
            const auto xml = sanitize_utf8(pdf.decode(stream, ok));
            static const std::array<std::pair<std::string_view, std::string_view>, 6> xmp{{
                {"xmp:CreatorTool", "xmp_creator_tool"}, {"xmp:CreateDate", "xmp_created"},
                {"xmp:ModifyDate", "xmp_modified"}, {"pdf:Producer", "xmp_producer"},
                {"xmpMM:DocumentID", "document_id"}, {"xmpMM:InstanceID", "instance_id"}}};
            for (const auto& [tag, key] : xmp) {
                add_metadata(result, std::string(key), xml_unescape(xmp_value(xml, tag)));
            }
        }
        const auto linearized = pdf.xref_sections > 1 && bytes.substr(0, 2048).find("/Linearized") != std::string_view::npos;
        if (const auto updates = pdf.xref_sections - (linearized ? 1 : 0); pdf.xref_sections > 0 && updates > 1) {
            add_metadata(result, "incremental_updates", std::to_string(updates - 1));
        }

        // Warnings.
        for (auto& warning : pdf.warnings) {
            add_warning(result, std::move(warning));
        }
        if (pages.empty()) {
            add_warning(result, "The PDF has no readable page.");
        }
        for (std::size_t i = 0; i < empty_pages.size() && i < 20; ++i) {
            add_warning(result, "Page " + std::to_string(empty_pages[i]) + " has no text layer (scanned image?)");
        }
        if (empty_pages.size() > 20) {
            add_warning(result, std::to_string(empty_pages.size() - 20) + " more pages have no text layer (scanned images?)");
        }
        for (const auto& filter : unsupported) {
            add_warning(result, "A content stream uses the unsupported filter " + filter + "; its text is missing.");
        }
        fonts.each([&](const Font& font) {
            if (font.missing > 0) {
                add_warning(result, "The font " + sanitize_utf8(font.name) + " has no Unicode mapping; " +
                                        std::to_string(font.missing) + " characters could not be read.");
            }
        });
        return result;
    }
};

} // namespace

std::unique_ptr<TextExtractor> make_pdf_extractor() { return std::make_unique<PdfExtractor>(); }

} // namespace cytextlab
