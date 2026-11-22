#pragma once

#include "cytextlab/text.hpp"

#include <map>
#include <span>

namespace cytextlab {

struct FrequencyOptions {
    std::size_t min_count{1};
    std::size_t limit{};
    std::vector<std::string> exclude;
    bool case_sensitive{};
};

struct Frequency {
    std::string term;
    std::size_t count{};
    double per_thousand{};
};

[[nodiscard]] std::vector<Frequency> frequencies(const Document& document, const FrequencyOptions& options = {});
[[nodiscard]] std::vector<Frequency> frequencies(std::span<const Document> documents,
                                                const FrequencyOptions& options = {});
[[nodiscard]] std::vector<Frequency> lemma_frequencies(const LinguisticAnalysis& analysis,
                                                      const FrequencyOptions& options = {});
[[nodiscard]] std::vector<Frequency> ngrams(const Document& document, std::size_t n,
                                          const FrequencyOptions& options = {});

struct Concordance {
    Span left;
    Span match;
    Span right;
};

[[nodiscard]] std::vector<Concordance> concordance(const Document& document, std::string_view query,
                                                  std::size_t context_words = 5, bool case_sensitive = false);
[[nodiscard]] std::vector<Frequency> collocates(const Document& document, std::string_view query,
                                              std::size_t context_words = 5,
                                              const FrequencyOptions& options = {});

struct KeyTerm {
    std::string term;
    std::size_t target_count{};
    std::size_t reference_count{};
    double target_per_thousand{};
    double reference_per_thousand{};
    double signed_g2{};
};

[[nodiscard]] std::vector<KeyTerm> keyness(std::span<const Document> target, std::span<const Document> reference,
                                           const FrequencyOptions& options = {});

enum class DiffUnit { line, token };
enum class DiffKind { equal, removed, inserted };

struct DiffHunk {
    DiffKind kind;
    Span left;
    Span right;
};

struct DiffResult {
    std::vector<DiffHunk> hunks;
    bool exact{true};
};

[[nodiscard]] DiffResult diff(const Document& left, const Document& right, DiffUnit unit = DiffUnit::line,
                             std::size_t max_matrix_cells = 4'000'000);

struct SharedPassage {
    Span left;
    Span right;
    std::size_t words{};
};

struct SharedPassages {
    std::vector<SharedPassage> passages;
    bool truncated{};
};

[[nodiscard]] SharedPassages shared_passages(const Document& left, const Document& right,
                                             std::size_t min_words = 5, std::size_t max_comparisons = 500'000);

struct StyleOptions {
    std::vector<std::string> function_words;
    std::size_t character_ngram_size{3};
};

struct StyleProfile {
    std::map<std::string, double> features;
    std::size_t words{};
};

[[nodiscard]] StyleProfile style_profile(const Document& document, const StyleOptions& options = {});
[[nodiscard]] std::optional<double> style_distance(const StyleProfile& left, const StyleProfile& right);
[[nodiscard]] std::optional<double> burrows_delta(const StyleProfile& query, const StyleProfile& candidate,
                                                 std::span<const StyleProfile> reference,
                                                 std::span<const std::string> features);

struct StyleChange {
    Span before;
    Span after;
    double distance{};
};

[[nodiscard]] std::vector<StyleChange> style_changes(const Document& document, std::size_t window_words,
                                                    std::size_t step_words, const StyleOptions& options = {});

} // namespace cytextlab
