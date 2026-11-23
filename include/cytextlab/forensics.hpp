#pragma once

#include "cytextlab/text.hpp"

#include <array>

namespace cytextlab {

// ---- Hidden payloads ----------------------------------------------------------------------------------

enum class PayloadScheme {
    unicode_tags,      // U+E0020–U+E007E "tag" characters that mirror ASCII (ASCII smuggling)
    zero_width_binary, // runs of two zero-width characters used as 0 and 1 bits
    variation_selectors, // U+FE00–U+FE0F / U+E0100–U+E01EF carrying one byte each
    whitespace_binary,   // trailing spaces and tabs at line ends used as bits (SNOW-like)
};

struct HiddenPayload {
    PayloadScheme scheme;
    Span span;                // from the first to the last carrier character
    std::size_t carriers{};   // characters that carry the message
    std::string decoded;      // UTF-8 when printable, otherwise hexadecimal bytes
    bool printable{};
    std::string encoding;     // how the bits were read, e.g. "ZWSP=0 ZWNJ=1, MSB first"
};

// Decodes messages hidden with invisible characters. A run is reported only when it decodes to at least
// two bytes; printable results come first.
[[nodiscard]] std::vector<HiddenPayload> hidden_payloads(const Document& document);

// ---- Encoding anomalies -----------------------------------------------------------------------------

enum class AnomalyKind {
    byte_order_mark,       // a BOM at the start of the original bytes, or U+FEFF inside the text
    mixed_line_endings,    // CRLF, LF and CR together
    replacement_character, // U+FFFD: bytes lost in an earlier conversion
    mojibake,              // UTF-8 read as Windows-1252, such as "Ã©" or "â€™"
    null_character,        // U+0000
    mixed_normalization,   // both composed (NFC) and decomposed (NFD) accents
    legacy_encoding,       // the file was not valid UTF-8 and was decoded as Windows-1252
};

struct EncodingAnomaly {
    AnomalyKind kind;
    std::vector<Span> spans; // occurrences in the text (empty for whole-file anomalies)
    std::string detail;      // short English description with counts, e.g. "12 CRLF, 3 LF"
};

[[nodiscard]] std::vector<EncodingAnomaly> encoding_anomalies(const Document& document);

// ---- Typography -------------------------------------------------------------------------------------

struct TypographyVariant {
    std::string label;       // English: "straight apostrophe", "typographic apostrophe"...
    std::string sample;      // the character(s) as UTF-8
    std::vector<Span> spans; // every occurrence
};

// One typographic habit and the variants used in the document. Several variants of one habit can reveal
// text assembled from different sources or authors.
struct TypographyGroup {
    std::string id;    // "apostrophe", "quotation", "ellipsis", "dash", "space_before_punctuation", "numbers"
    std::string label; // English
    std::vector<TypographyVariant> variants; // only variants that occur
    bool mixed{};      // more than one variant occurs
};

[[nodiscard]] std::vector<TypographyGroup> typography(const Document& document);

// ---- Encoded blocks ---------------------------------------------------------------------------------

struct EncodedBlock {
    Span span;
    std::string encoding; // "base64", "hex", "url", "binary", "decimal"
    std::string decoded;  // UTF-8 when printable, otherwise hexadecimal bytes
    bool printable{};
};

// Runs that decode as base64 (≥ 16 characters), hexadecimal (≥ 16 digits), percent-encoding, 8-bit binary
// groups or decimal byte lists. Only decodings with mostly printable text, or at least 8 bytes, are kept.
[[nodiscard]] std::vector<EncodedBlock> encoded_blocks(const Document& document);

// ---- Cryptanalysis ----------------------------------------------------------------------------------

// Letters are folded to A–Z (accents removed, case ignored); other characters are ignored.
struct LetterStatistics {
    std::array<std::size_t, 26> counts{};
    std::size_t letters{};
    double index_of_coincidence{}; // 0 when fewer than two letters
    double chi_squared{};          // against the language's letter frequencies
};

// language: "fr" or "en"; other values use French.
[[nodiscard]] LetterStatistics letter_statistics(std::string_view text, std::string_view language = "fr");
// Expected letter frequencies (sum 1) and index of coincidence of a language.
[[nodiscard]] const std::array<double, 26>& letter_frequencies(std::string_view language);
[[nodiscard]] double language_index_of_coincidence(std::string_view language);

struct Decryption {
    std::string method; // "caesar", "vigenere", "atbash"
    std::string key;    // shift as a letter ("D" = 3) or the Vigenère key
    std::string plaintext;
    double score{};     // chi-squared of the plaintext: lower looks more like the language
};

// Decryption transforms keep case, accents are folded to their base letter, other characters are unchanged.
[[nodiscard]] std::string caesar_shift(std::string_view text, int shift);
[[nodiscard]] std::string vigenere_decrypt(std::string_view text, std::string_view key);
[[nodiscard]] std::string atbash(std::string_view text);
// The 26 Caesar shifts, most language-like first.
[[nodiscard]] std::vector<Decryption> caesar_candidates(std::string_view text, std::string_view language = "fr");
struct KeyLength {
    std::size_t length{};
    double index_of_coincidence{}; // mean over the columns
};
// Candidate Vigenère key lengths 1..max_length, the most likely first.
[[nodiscard]] std::vector<KeyLength> vigenere_key_lengths(std::string_view text, std::size_t max_length = 20,
                                                         std::string_view language = "fr");
// Recovers the key of the given length column by column.
[[nodiscard]] Decryption vigenere_break(std::string_view text, std::size_t key_length, std::string_view language = "fr");

} // namespace cytextlab
