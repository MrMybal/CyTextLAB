#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cytextlab {

// Positions are half-open byte ranges in the document's extracted UTF-8 text.
struct Span {
    std::size_t begin{};
    std::size_t end{};
    bool operator==(const Span&) const = default;
};

enum class TextFormat { plain, markdown };
enum class TokenKind { word, number };

struct Token {
    Span span;
    std::string normalized;
    TokenKind kind;
};

enum class BlockKind { paragraph, heading, list_item, quotation, code };

struct Block {
    Span span;
    BlockKind kind;
    unsigned level{};
};

struct SourceLocation {
    Span span;
    std::string locator;
};

// A property read from the source file: author, creation date, producer, e-mail header...
struct MetadataEntry {
    std::string key;
    std::string value;
    bool operator==(const MetadataEntry&) const = default;
};

struct SourceInfo {
    std::string name;
    std::string sha256;
    std::string encoding;
    std::string extractor;
    std::string extractor_version;
    std::vector<SourceLocation> locations;
    std::vector<MetadataEntry> metadata;
    // Content the extractor skipped or could only approximate (scanned pages, encrypted parts...).
    std::vector<std::string> warnings;
};

struct DocumentOptions {
    std::string locale{"fr"};
    TextFormat format{TextFormat::plain};
};

struct ExtractedText {
    std::string utf8;
    std::string encoding;
    std::vector<SourceLocation> locations;
    std::vector<MetadataEntry> metadata;
    std::vector<std::string> warnings;
};

class TextExtractor {
public:
    virtual ~TextExtractor() = default;
    virtual std::string id() const = 0;
    virtual std::string version() const = 0;
    virtual ExtractedText extract(std::string_view original_bytes) const = 0;
};

class Document {
public:
    static Document from_text(std::string utf8, DocumentOptions options = {}, std::string name = {});
    static Document from_file(const std::filesystem::path& path, DocumentOptions options = {});
    static Document from_file(const std::filesystem::path& path, const TextExtractor& extractor,
                              DocumentOptions options = {});

    [[nodiscard]] std::string_view original_bytes() const noexcept { return original_; }
    [[nodiscard]] std::string_view text() const noexcept { return text_; }
    [[nodiscard]] std::string_view view(Span span) const;
    [[nodiscard]] const SourceInfo& source() const noexcept { return source_; }
    [[nodiscard]] const DocumentOptions& options() const noexcept { return options_; }
    [[nodiscard]] const std::vector<Token>& tokens() const noexcept { return tokens_; }
    [[nodiscard]] const std::vector<Span>& sentences() const noexcept { return sentences_; }
    [[nodiscard]] const std::vector<Block>& blocks() const noexcept { return blocks_; }

private:
    Document(std::string original, ExtractedText extracted, SourceInfo source, DocumentOptions options);
    std::string original_;
    std::string text_;
    SourceInfo source_;
    DocumentOptions options_;
    std::vector<Token> tokens_;
    std::vector<Span> sentences_;
    std::vector<Block> blocks_;
};

[[nodiscard]] std::string unicode_version();
// The Unicode character name, or an extended label such as "<control-0007>". Empty when unknown.
[[nodiscard]] std::string unicode_name(char32_t code_point);

struct Distribution {
    std::size_t count{};
    std::size_t minimum{};
    std::size_t maximum{};
    double mean{};
    double median{};
    double standard_deviation{};
};

struct TextStatistics {
    std::size_t bytes{};
    std::size_t code_points{};
    std::size_t graphemes{};
    std::size_t words{};
    std::size_t unique_words{};
    std::size_t sentences{};
    std::size_t paragraphs{};
    std::size_t punctuation{};
    double type_token_ratio{};
    std::optional<double> mattr;
    Distribution sentence_lengths;
    Distribution word_lengths;
};

[[nodiscard]] TextStatistics statistics(const Document& document, std::size_t mattr_window = 50);

enum class FindingKind { control, bidi_control, invisible, unusual_space, mixed_scripts, confusable };

struct UnicodeFinding {
    FindingKind kind;
    Span span;
    char32_t code_point{};
    std::optional<Span> related;
};

[[nodiscard]] std::vector<UnicodeFinding> inspect_unicode(const Document& document);

struct LinguisticToken {
    Span span;
    std::string lemma;
    std::string universal_pos;
    std::string dependency;
    // Zero-based index in LinguisticAnalysis::tokens. Empty for a root or an unknown head.
    std::optional<std::size_t> head;
};

struct NamedEntity {
    Span span;
    std::string label;
};

struct LinguisticAnalysis {
    std::vector<LinguisticToken> tokens;
    std::vector<NamedEntity> entities;
};

class LinguisticAnalyzer {
public:
    virtual ~LinguisticAnalyzer() = default;
    virtual std::string id() const = 0;
    virtual std::string version() const = 0;
    virtual LinguisticAnalysis analyze(const Document& document) const = 0;
};

enum class ConlluOffsets { code_points, utf8_bytes };

// Reads CoNLL-U with document-level TokenRange offsets and the basic dependency tree.
[[nodiscard]] LinguisticAnalysis import_conllu(const Document& document, std::string_view annotations,
                                               ConlluOffsets offsets = ConlluOffsets::code_points);

[[nodiscard]] std::vector<Span> topic_segments(const Document& document, std::size_t context_blocks = 2,
                                              double minimum_change = 0.35);

} // namespace cytextlab
