#pragma once

#include "cytextlab/corpus.hpp"

namespace cytextlab {

// Writing samples of one candidate author.
struct AttributionCandidate {
    std::string label;
    std::vector<const Document*> samples;
};

struct AttributionScore {
    std::string label;
    std::size_t words{};
    std::optional<double> delta;           // Burrows's Delta: lower is closer
    std::optional<double> cosine_distance; // over the same features: lower is closer
};

struct AttributionResult {
    std::vector<AttributionScore> ranking; // closest candidate first
    std::vector<std::string> features;     // the most frequent words used
    std::size_t questioned_words{};
    std::vector<std::string> warnings;     // English, e.g. too few words
};

// Compares a questioned text with candidate authors on the most frequent words of all texts (Burrows's
// Delta, z-scores over the candidates). Needs at least two candidates.
[[nodiscard]] AttributionResult attribute_author(const Document& questioned,
                                                 std::span<const AttributionCandidate> candidates,
                                                 std::size_t most_frequent_words = 150);

} // namespace cytextlab
