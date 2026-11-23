#include "cytextlab/text.hpp"

#include "cytextlab/models.hpp"
#include "detail.hpp"

#include <unicode/normalizer2.h>
#include <unicode/ubrk.h>
#include <unicode/uchar.h>
#include <unicode/uscript.h>
#include <unicode/uspoof.h>
#include <unicode/utext.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <unordered_map>

namespace cytextlab {
namespace {

constexpr auto max_bytes = static_cast<std::size_t>(std::numeric_limits<int32_t>::max());

void check(UErrorCode status) {
    if (U_FAILURE(status)) {
        throw std::runtime_error(std::string("ICU: ") + u_errorName(status));
    }
}

template<class Action>
void code_points(std::string_view text, Action action) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(text.data());
    const auto length = static_cast<int32_t>(text.size());
    for (int32_t index = 0; index < length;) {
        auto begin = index;
        UChar32 point;
        U8_NEXT(bytes, index, length, point);
        if (point < 0) {
            throw std::invalid_argument("Invalid UTF-8");
        }
        action(point, Span{static_cast<std::size_t>(begin), static_cast<std::size_t>(index)});
    }
}

// Hard-wrapped text (plain-text exports, e-mails, Project Gutenberg) breaks lines inside sentences, and ICU
// ends a sentence at every line break. For sentence boundaries only, a single line break inside a paragraph
// reads as a space. Blank lines, indented lines, list items, quotations, headings and dialogue lines keep
// their break. The copy has the same length, so every byte offset stays valid.
std::string unwrap_lines(std::string_view text) {
    std::string result(text);
    const auto starts_block = [&](std::size_t at) {
        if (at >= text.size()) {
            return true;
        }
        const auto rest = text.substr(at);
        const char first = rest.front();
        if (first == '\n' || first == '\r' || first == ' ' || first == '\t' || first == '-' || first == '*' ||
            first == '+' || first == '>' || first == '#' || first == '|' || first == '=' || first == '_') {
            return true;
        }
        if (rest.starts_with("\xe2\x80\x94") || rest.starts_with("\xe2\x80\x93") || rest.starts_with("\xe2\x80\xa2") ||
            rest.starts_with("\xc2\xab")) {
            return true;
        }
        std::size_t digits = 0;
        while (digits < rest.size() && rest[digits] >= '0' && rest[digits] <= '9') {
            ++digits;
        }
        return digits && digits + 1 < rest.size() && (rest[digits] == '.' || rest[digits] == ')') && rest[digits + 1] == ' ';
    };
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] != '\n') {
            continue;
        }
        auto line_end = index;
        while (line_end > 0 && text[line_end - 1] == '\r') {
            --line_end;
        }
        if (line_end == 0 || text[line_end - 1] == '\n' || starts_block(index + 1)) {
            continue;
        }
        // A short line (a title, a signature, a verse) ends where the author ended it.
        auto line_start = text.rfind('\n', line_end - 1);
        line_start = line_start == std::string_view::npos ? 0 : line_start + 1;
        std::size_t characters = 0;
        for (auto at = line_start; at < line_end; ++at) {
            characters += (static_cast<unsigned char>(text[at]) & 0xc0) != 0x80 ? 1 : 0;
        }
        if (characters < 40) {
            continue;
        }
        for (auto at = line_end; at <= index; ++at) {
            result[at] = ' ';
        }
    }
    return result;
}

template<class Action>
void boundaries(std::string_view text, const std::string& locale, UBreakIteratorType type, Action action) {
    UErrorCode status = U_ZERO_ERROR;
    UText input = UTEXT_INITIALIZER;
    utext_openUTF8(&input, text.empty() ? "" : text.data(), static_cast<int64_t>(text.size()), &status);
    const std::unique_ptr<UText, decltype(&utext_close)> input_guard(&input, &utext_close);
    check(status);
    const std::unique_ptr<UBreakIterator, decltype(&ubrk_close)> iterator(
        ubrk_open(type, locale.c_str(), nullptr, 0, &status), &ubrk_close);
    check(status);
    ubrk_setUText(iterator.get(), &input, &status);
    check(status);
    auto begin = ubrk_first(iterator.get());
    for (auto end = ubrk_next(iterator.get()); end != UBRK_DONE; end = ubrk_next(iterator.get())) {
        action(Span{static_cast<std::size_t>(begin), static_cast<std::size_t>(end)}, ubrk_getRuleStatus(iterator.get()));
        begin = end;
    }
}

Span trim(std::string_view text, Span span) {
    Span result{span.end, span.end};
    code_points(text.substr(span.begin, span.end - span.begin), [&](UChar32 point, Span bytes) {
        if (!u_isUWhiteSpace(point)) {
            result.begin = std::min(result.begin, span.begin + bytes.begin);
            result.end = span.begin + bytes.end;
        }
    });
    return result;
}

ExtractedText decode(std::string_view bytes) {
    const auto utf8_or_legacy = [](std::string_view text, const char* encoding) -> ExtractedText {
        if (text.size() > max_bytes) {
            throw std::length_error("Input file exceeds ICU's byte-offset range");
        }
        const auto* units = reinterpret_cast<const uint8_t*>(text.data());
        const auto length = static_cast<int32_t>(text.size());
        bool valid = true;
        for (int32_t index = 0; valid && index < length;) {
            UChar32 point;
            U8_NEXT(units, index, length, point);
            valid = point >= 0;
        }
        if (valid) {
            return {std::string(text), encoding, {}};
        }
        // Legacy Western files: every byte maps to a character, so the text stays readable.
        const icu::UnicodeString legacy(text.data(), length, "windows-1252");
        if (legacy.isBogus()) {
            throw std::runtime_error("ICU: the windows-1252 converter is unavailable");
        }
        ExtractedText result{{}, "Windows-1252", {}};
        legacy.toUTF8String(result.utf8);
        result.warnings.push_back("The file is not valid UTF-8 and was decoded as Windows-1252.");
        return result;
    };
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        return utf8_or_legacy(bytes.substr(3), "UTF-8 BOM");
    }
    const bool little = bytes.starts_with("\xFF\xFE");
    if (!little && !bytes.starts_with("\xFE\xFF")) {
        return utf8_or_legacy(bytes, "UTF-8");
    }
    if (bytes.size() % 2 != 0) {
        throw std::invalid_argument("Invalid UTF-16 byte count");
    }
    icu::UnicodeString utf16;
    bool expect_trail = false;
    for (std::size_t offset = 2; offset < bytes.size(); offset += 2) {
        const auto first = static_cast<unsigned char>(bytes[offset]);
        const auto second = static_cast<unsigned char>(bytes[offset + 1]);
        const auto unit = static_cast<char16_t>(little ? (second << 8) | first : (first << 8) | second);
        if (expect_trail != static_cast<bool>(U16_IS_TRAIL(unit))) {
            throw std::invalid_argument("Invalid UTF-16 surrogate sequence");
        }
        expect_trail = U16_IS_LEAD(unit);
        utf16.append(unit);
    }
    if (expect_trail) {
        throw std::invalid_argument("Incomplete UTF-16 surrogate sequence");
    }
    std::string utf8;
    utf16.toUTF8String(utf8);
    return {std::move(utf8), little ? "UTF-16LE" : "UTF-16BE", {}};
}

std::vector<Block> parse_blocks(std::string_view text, TextFormat format) {
    std::vector<Block> blocks;
    std::optional<Span> paragraph;
    std::optional<Span> code;
    char fence{};
    std::size_t fence_length{};
    const auto finish_paragraph = [&] {
        if (paragraph) {
            blocks.push_back({*paragraph, BlockKind::paragraph});
            paragraph.reset();
        }
    };

    for (std::size_t start = 0; start < text.size();) {
        auto end = text.find_first_of("\r\n", start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        auto content = trim(text, {start, end});
        auto line = text.substr(content.begin, content.end - content.begin);
        const char first = line.empty() ? '\0' : line.front();
        auto run = line.find_first_not_of(first);
        run = std::min(run, line.size());
        const bool markdown = format == TextFormat::markdown;
        const auto line_kind = [&]() -> BlockKind {
            if (!markdown || line.empty()) {
                return BlockKind::paragraph;
            }
            if (first == '#' && run <= 6 && (run == line.size() || line[run] == ' ' || line[run] == '\t')) {
                return BlockKind::heading;
            }
            if (first == '>') {
                return BlockKind::quotation;
            }
            const auto digits = line.find_first_not_of("0123456789");
            if ((line.size() > 1 && (first == '-' || first == '*' || first == '+') &&
                 (line[1] == ' ' || line[1] == '\t')) ||
                (digits > 0 && digits <= 9 && digits + 1 < line.size() &&
                 (line[digits] == '.' || line[digits] == ')') &&
                 (line[digits + 1] == ' ' || line[digits + 1] == '\t'))) {
                return BlockKind::list_item;
            }
            return BlockKind::paragraph;
        }();

        if (code) {
            code->end = end;
            if (first == fence && run >= fence_length && run == line.size()) {
                blocks.push_back({*code, BlockKind::code});
                code.reset();
            }
        } else if (markdown && (first == '`' || first == '~') && run >= 3) {
            finish_paragraph();
            code = Span{content.begin, end};
            fence = first;
            fence_length = run;
        } else if (line_kind != BlockKind::paragraph) {
            finish_paragraph();
            blocks.push_back({content, line_kind,
                              line_kind == BlockKind::heading ? static_cast<unsigned>(run) : 0U});
        } else if (line.empty()) {
            finish_paragraph();
        } else if (paragraph) {
            paragraph->end = content.end;
        } else {
            paragraph = content;
        }
        start = end;
        if (start < text.size() && text[start++] == '\r' && start < text.size() && text[start] == '\n') {
            ++start;
        }
    }
    finish_paragraph();
    if (code) {
        blocks.push_back({*code, BlockKind::code});
    }
    return blocks;
}

Distribution summarize(std::vector<std::size_t> values) {
    if (values.empty()) {
        return {};
    }
    std::sort(values.begin(), values.end());
    const auto size = values.size();
    const double n = static_cast<double>(size);
    const auto mean = std::accumulate(values.begin(), values.end(), 0.0) / n;
    const auto median = (static_cast<double>(values[(size - 1) / 2]) + values[size / 2]) / 2.0;
    const auto squares = std::accumulate(values.begin(), values.end(), 0.0, [mean](double sum, std::size_t value) {
        const auto delta = static_cast<double>(value) - mean;
        return sum + delta * delta;
    });
    return {size, values.front(), values.back(), mean, median, std::sqrt(squares / n)};
}

std::optional<FindingKind> point_finding(UChar32 point) {
    if (u_hasBinaryProperty(point, UCHAR_BIDI_CONTROL)) {
        return FindingKind::bidi_control;
    }
    if (u_hasBinaryProperty(point, UCHAR_DEFAULT_IGNORABLE_CODE_POINT)) {
        return FindingKind::invisible;
    }
    if (u_charType(point) == U_CONTROL_CHAR && point != '\r' && point != '\n' && point != '\t') {
        return FindingKind::control;
    }
    if (u_charType(point) == U_SPACE_SEPARATOR && point != ' ') {
        return FindingKind::unusual_space;
    }
    return std::nullopt;
}

std::string skeleton(const USpoofChecker* checker, const std::string& term) {
    UErrorCode status = U_ZERO_ERROR;
    const auto length = static_cast<int32_t>(term.size());
    auto required = uspoof_getSkeletonUTF8(checker, 0, term.data(), length, nullptr, 0, &status);
    if (status == U_BUFFER_OVERFLOW_ERROR) {
        status = U_ZERO_ERROR;
    }
    check(status);
    std::string result(static_cast<std::size_t>(required), '\0');
    uspoof_getSkeletonUTF8(checker, 0, term.data(), length, result.data(), required, &status);
    check(status);
    return result;
}

} // namespace

namespace detail {

std::string normalize(std::string_view value, bool case_sensitive) {
    if (value.size() > max_bytes) {
        throw std::length_error("Text exceeds ICU's byte-offset range");
    }
    icu::UnicodeString unicode;
    code_points(value, [&](UChar32 point, Span) {
        unicode.append(!case_sensitive && (point == 0x2019 || point == 0x02BC) ? UChar32{0x27} : point);
    });
    if (!case_sensitive) {
        unicode.foldCase();
    }
    UErrorCode status = U_ZERO_ERROR;
    auto nfc = icu::Normalizer2::getNFCInstance(status);
    check(status);
    icu::UnicodeString normalized;
    nfc->normalize(unicode, normalized, status);
    check(status);
    std::string result;
    normalized.toUTF8String(result);
    return result;
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("Could not open the input file");
    }
    std::string result;
    char buffer[64 * 1024];
    while (file.read(buffer, sizeof buffer) || file.gcount() > 0) {
        const auto read = static_cast<std::size_t>(file.gcount());
        if (read > max_bytes - result.size()) {
            throw std::length_error("Input file exceeds ICU's byte-offset range");
        }
        result.append(buffer, read);
    }
    if (file.bad() || !file.eof()) {
        throw std::runtime_error("Could not read the input file");
    }
    return result;
}

} // namespace detail

Document::Document(std::string original, ExtractedText extracted, SourceInfo source, DocumentOptions options)
    : original_(std::move(original)), text_(std::move(extracted.utf8)), source_(std::move(source)),
      options_(std::move(options)) {
    if (text_.size() > max_bytes) {
        throw std::length_error("Text exceeds ICU's byte-offset range");
    }
    source_.sha256 = sha256(original_);
    source_.encoding = std::move(extracted.encoding);
    source_.locations = std::move(extracted.locations);
    source_.metadata = std::move(extracted.metadata);
    source_.warnings = std::move(extracted.warnings);
    code_points(text_, [](UChar32, Span) {});
    const auto is_boundary = [&](std::size_t position) {
        return position == text_.size() || !U8_IS_TRAIL(static_cast<uint8_t>(text_[position]));
    };
    for (const auto& location : source_.locations) {
        auto span = location.span;
        if (span.begin > span.end || span.end > text_.size() || !is_boundary(span.begin) || !is_boundary(span.end)) {
            throw std::invalid_argument("Extractor location is not a valid UTF-8 span");
        }
    }
    boundaries(text_, options_.locale, UBRK_WORD, [&](Span span, int32_t rule) {
        if (rule >= UBRK_WORD_NUMBER) {
            tokens_.push_back({span, detail::normalize(view(span)),
                               rule < UBRK_WORD_NUMBER_LIMIT ? TokenKind::number : TokenKind::word});
        }
    });
    const auto unwrapped = unwrap_lines(text_);
    boundaries(unwrapped, options_.locale, UBRK_SENTENCE, [&](Span span, int32_t) {
        span = trim(text_, span);
        if (span.begin < span.end) {
            sentences_.push_back(span);
        }
    });
    blocks_ = parse_blocks(text_, options_.format);
}

Document Document::from_text(std::string utf8, DocumentOptions options, std::string name) {
    ExtractedText extracted{utf8, "UTF-8", {}};
    return Document(std::move(utf8), std::move(extracted), {std::move(name), {}, {}, "plain", "1", {}},
                    std::move(options));
}

Document Document::from_file(const std::filesystem::path& path, DocumentOptions options) {
    auto bytes = detail::read_file(path);
    auto extracted = decode(bytes);
    const auto name = path.filename().u8string();
    return Document(std::move(bytes), std::move(extracted),
                    {std::string(name.begin(), name.end()), {}, {}, "plain", "1", {}}, std::move(options));
}

Document Document::from_file(const std::filesystem::path& path, const TextExtractor& extractor,
                             DocumentOptions options) {
    auto bytes = detail::read_file(path);
    auto extracted = extractor.extract(bytes);
    const auto name = path.filename().u8string();
    return Document(std::move(bytes), std::move(extracted),
                    {std::string(name.begin(), name.end()), {}, {}, extractor.id(), extractor.version(), {}},
                    std::move(options));
}

std::string_view Document::view(Span span) const {
    if (span.begin > span.end || span.end > text_.size()) {
        throw std::out_of_range("Text span is outside the document");
    }
    return text().substr(span.begin, span.end - span.begin);
}

std::string unicode_version() {
    UVersionInfo version;
    u_getUnicodeVersion(version);
    char text[U_MAX_VERSION_STRING_LENGTH];
    u_versionToString(version, text);
    return text;
}

std::string unicode_name(char32_t code_point) {
    UErrorCode status = U_ZERO_ERROR;
    char name[128];
    const auto length = u_charName(static_cast<UChar32>(code_point), U_EXTENDED_CHAR_NAME, name,
                                   static_cast<int32_t>(sizeof(name)), &status);
    if (U_FAILURE(status) || length <= 0) {
        return {};
    }
    return {name, static_cast<std::size_t>(std::min<int32_t>(length, static_cast<int32_t>(sizeof(name) - 1)))};
}

TextStatistics statistics(const Document& document, std::size_t mattr_window) {
    TextStatistics result;
    result.bytes = document.text().size();
    result.sentences = document.sentences().size();
    result.words = document.tokens().size();
    result.paragraphs = static_cast<std::size_t>(std::count_if(document.blocks().begin(), document.blocks().end(),
        [](const Block& block) { return block.kind == BlockKind::paragraph; }));
    code_points(document.text(), [&](UChar32 point, Span) {
        ++result.code_points;
        result.punctuation += u_ispunct(point) != 0;
    });
    const auto& tokens = document.tokens();
    std::vector<std::size_t> word_lengths(tokens.size());
    std::size_t current_word{};
    boundaries(document.text(), document.options().locale, UBRK_CHARACTER, [&](Span span, int32_t) {
        ++result.graphemes;
        while (current_word < tokens.size() && span.begin >= tokens[current_word].span.end) {
            ++current_word;
        }
        if (current_word < tokens.size() && span.begin >= tokens[current_word].span.begin) {
            ++word_lengths[current_word];
        }
    });
    std::vector<std::size_t> sentence_lengths;
    std::unordered_map<std::string_view, std::size_t> counts;
    for (const auto& token : tokens) {
        ++counts[token.normalized];
    }
    auto token = tokens.begin();
    for (const auto sentence : document.sentences()) {
        std::size_t count{};
        while (token != tokens.end() && token->span.begin < sentence.end) {
            count += token->span.begin >= sentence.begin;
            ++token;
        }
        sentence_lengths.push_back(count);
    }
    result.unique_words = counts.size();
    if (result.words != 0) {
        result.type_token_ratio = static_cast<double>(counts.size()) / result.words;
    }
    if (mattr_window != 0 && mattr_window <= tokens.size()) {
        counts.clear();
        double sum{};
        for (std::size_t i = 0; i < tokens.size(); ++i) {
            ++counts[tokens[i].normalized];
            if (i >= mattr_window) {
                auto leaving = counts.find(tokens[i - mattr_window].normalized);
                if (--leaving->second == 0) {
                    counts.erase(leaving);
                }
            }
            if (i + 1 >= mattr_window) {
                sum += static_cast<double>(counts.size()) / mattr_window;
            }
        }
        result.mattr = sum / (tokens.size() - mattr_window + 1);
    }
    result.word_lengths = summarize(std::move(word_lengths));
    result.sentence_lengths = summarize(std::move(sentence_lengths));
    return result;
}

std::vector<UnicodeFinding> inspect_unicode(const Document& document) {
    std::vector<UnicodeFinding> findings;
    code_points(document.text(), [&](UChar32 point, Span span) {
        if (const auto kind = point_finding(point)) {
            findings.push_back({*kind, span, static_cast<char32_t>(point), std::nullopt});
        }
    });
    UErrorCode status = U_ZERO_ERROR;
    const std::unique_ptr<USpoofChecker, decltype(&uspoof_close)> checker(uspoof_open(&status), &uspoof_close);
    check(status);
    struct Seen {
        const Token* token;
        bool ascii;
    };
    std::unordered_map<std::string, Seen> seen;
    std::unordered_map<std::string_view, std::string> cached_skeletons;
    for (const auto& token : document.tokens()) {
        UScriptCode script = USCRIPT_COMMON;
        bool mixed = false;
        bool ascii = true;
        code_points(document.view(token.span), [&](UChar32 point, Span) {
            UErrorCode script_status = U_ZERO_ERROR;
            auto current = uscript_getScript(point, &script_status);
            check(script_status);
            ascii = ascii && point < 128;
            if (current != USCRIPT_COMMON && current != USCRIPT_INHERITED) {
                // Han is written together with kana in Japanese and with Hangul in Korean.
                const auto east_asian = [](UScriptCode value) {
                    return value == USCRIPT_HAN || value == USCRIPT_HIRAGANA || value == USCRIPT_KATAKANA ||
                           value == USCRIPT_HANGUL || value == USCRIPT_BOPOMOFO;
                };
                mixed = mixed || (script != USCRIPT_COMMON && script != current && !(east_asian(script) && east_asian(current)));
                script = current;
            }
        });
        if (mixed) {
            findings.push_back({FindingKind::mixed_scripts, token.span, 0, std::nullopt});
        }
        auto [cached, inserted] = cached_skeletons.try_emplace(token.normalized);
        if (inserted) {
            cached->second = skeleton(checker.get(), token.normalized);
        }
        auto [match, first] = seen.try_emplace(cached->second, Seen{&token, ascii});
        if (!first && match->second.token->normalized != token.normalized && (!ascii || !match->second.ascii)) {
            findings.push_back({FindingKind::confusable, token.span, 0, match->second.token->span});
        }
    }
    std::stable_sort(findings.begin(), findings.end(), [](const UnicodeFinding& a, const UnicodeFinding& b) {
        return a.span.begin < b.span.begin;
    });
    return findings;
}

std::vector<Span> topic_segments(const Document& document, std::size_t context_blocks, double minimum_change) {
    if (context_blocks == 0 || !std::isfinite(minimum_change) || minimum_change < 0 || minimum_change > 1) {
        throw std::invalid_argument("Invalid topic segmentation settings");
    }
    if (document.text().empty()) {
        return {};
    }
    const auto& blocks = document.blocks();
    const auto& tokens = document.tokens();
    std::vector<std::size_t> starts;
    starts.reserve(blocks.size());
    auto token = tokens.begin();
    for (const auto& block : blocks) {
        token = std::lower_bound(token, tokens.end(), block.span.begin,
                                 [](const Token& word, std::size_t position) { return word.span.begin < position; });
        starts.push_back(static_cast<std::size_t>(token - tokens.begin()));
    }
    starts.push_back(tokens.size());
    std::vector<double> scores(blocks.size());
    for (std::size_t index = 1; index < blocks.size(); ++index) {
        const auto left = index - std::min(context_blocks, index);
        const auto right = index + std::min(context_blocks, blocks.size() - index);
        std::unordered_map<std::string_view, double> before;
        std::unordered_map<std::string_view, double> after;
        for (auto i = starts[left]; i < starts[index]; ++i) {
            ++before[tokens[i].normalized];
        }
        for (auto i = starts[index]; i < starts[right]; ++i) {
            ++after[tokens[i].normalized];
        }
        double dot{}, before_norm{}, after_norm{};
        for (const auto& [term, count] : before) {
            before_norm += count * count;
            if (auto found = after.find(term); found != after.end()) {
                dot += count * found->second;
            }
        }
        for (const auto& [term, count] : after) {
            after_norm += count * count;
        }
        if (before_norm > 0 && after_norm > 0) {
            scores[index] = 1.0 - std::clamp(dot / std::sqrt(before_norm * after_norm), 0.0, 1.0);
        }
    }
    std::vector<Span> result;
    std::size_t begin{};
    for (std::size_t index = 1; index < blocks.size(); ++index) {
        const auto next = index + 1 < scores.size() ? scores[index + 1] : 0.0;
        // A plateau of equal scores still marks a boundary at each of its blocks.
        if (scores[index] > 0 && scores[index] >= minimum_change && scores[index] >= scores[index - 1] &&
            scores[index] >= next) {
            const auto end = blocks[index].span.begin;
            result.push_back({begin, end});
            begin = end;
        }
    }
    result.push_back({begin, document.text().size()});
    return result;
}

} // namespace cytextlab
