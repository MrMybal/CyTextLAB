#include "cytextlab/attribution.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace cytextlab {
namespace {

struct WordCounts {
    std::unordered_map<std::string, std::size_t> counts;
    std::size_t total{};

    void add(const Document& document) {
        for (const auto& token : document.tokens()) {
            if (token.kind == TokenKind::word) {
                ++counts[token.normalized];
                ++total;
            }
        }
    }

    [[nodiscard]] double rate(const std::string& word) const {
        if (!total) {
            return 0.0;
        }
        const auto found = counts.find(word);
        return found == counts.end() ? 0.0 : static_cast<double>(found->second) / static_cast<double>(total);
    }
};

} // namespace

AttributionResult attribute_author(const Document& questioned, std::span<const AttributionCandidate> candidates,
                                   std::size_t most_frequent_words) {
    AttributionResult result;
    WordCounts query;
    query.add(questioned);
    result.questioned_words = query.total;
    if (candidates.size() < 2) {
        result.warnings.push_back("Attribution needs at least two candidate authors.");
        return result;
    }
    std::vector<WordCounts> profiles(candidates.size());
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        for (const auto* sample : candidates[index].samples) {
            if (sample) {
                profiles[index].add(*sample);
            }
        }
    }
    if (!query.total || std::ranges::any_of(profiles, [](const WordCounts& profile) { return profile.total == 0; })) {
        result.warnings.push_back("Every text needs words to compare.");
        for (std::size_t index = 0; index < candidates.size(); ++index) {
            result.ranking.push_back({candidates[index].label, profiles[index].total, std::nullopt, std::nullopt});
        }
        return result;
    }

    // The most frequent words over every text, each text weighted by its own word rates.
    std::unordered_map<std::string, double> weight;
    const auto accumulate = [&](const WordCounts& profile) {
        for (const auto& [word, count] : profile.counts) {
            weight[word] += static_cast<double>(count) / static_cast<double>(profile.total);
        }
    };
    accumulate(query);
    for (const auto& profile : profiles) {
        accumulate(profile);
    }
    std::vector<std::pair<std::string, double>> ranked(weight.begin(), weight.end());
    std::ranges::sort(ranked, [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
    if (most_frequent_words && ranked.size() > most_frequent_words) {
        ranked.resize(most_frequent_words);
    }

    // z-scores of each word over the candidates (Burrows 2002).
    const auto n = static_cast<double>(profiles.size());
    std::vector<double> query_z;
    std::vector<std::vector<double>> candidate_z(profiles.size());
    for (const auto& [word, unused] : ranked) {
        double mean = 0.0;
        for (const auto& profile : profiles) {
            mean += profile.rate(word);
        }
        mean /= n;
        double squares = 0.0;
        for (const auto& profile : profiles) {
            const auto difference = profile.rate(word) - mean;
            squares += difference * difference;
        }
        const auto deviation = std::sqrt(squares / (n - 1.0));
        if (!(deviation > 0.0)) {
            continue;
        }
        result.features.push_back(word);
        query_z.push_back((query.rate(word) - mean) / deviation);
        for (std::size_t index = 0; index < profiles.size(); ++index) {
            candidate_z[index].push_back((profiles[index].rate(word) - mean) / deviation);
        }
    }

    for (std::size_t index = 0; index < candidates.size(); ++index) {
        AttributionScore score{candidates[index].label, profiles[index].total, std::nullopt, std::nullopt};
        if (!query_z.empty()) {
            double delta = 0.0;
            double dot = 0.0;
            double left = 0.0;
            double right = 0.0;
            for (std::size_t feature = 0; feature < query_z.size(); ++feature) {
                const auto a = query_z[feature];
                const auto b = candidate_z[index][feature];
                delta += std::abs(a - b);
                dot += a * b;
                left += a * a;
                right += b * b;
            }
            score.delta = delta / static_cast<double>(query_z.size());
            if (left > 0.0 && right > 0.0) {
                score.cosine_distance = 1.0 - std::clamp(dot / std::sqrt(left * right), -1.0, 1.0);
            }
        }
        result.ranking.push_back(std::move(score));
    }
    std::ranges::stable_sort(result.ranking, [](const AttributionScore& a, const AttributionScore& b) {
        if (a.delta.has_value() != b.delta.has_value()) {
            return a.delta.has_value();
        }
        return a.delta && b.delta && *a.delta < *b.delta;
    });

    if (result.features.empty()) {
        result.warnings.push_back("No word varies between the candidates: attribution is impossible.");
    }
    if (query.total < 1000) {
        result.warnings.push_back("The questioned text has fewer than 1,000 words: the attribution is unreliable.");
    }
    for (std::size_t index = 0; index < candidates.size(); ++index) {
        if (profiles[index].total < 2000) {
            result.warnings.push_back("Candidate \"" + candidates[index].label +
                                      "\" has fewer than 2,000 words of samples.");
        }
    }
    if (candidates.size() < 3) {
        result.warnings.push_back("With two candidates the z-scores are weak: add more candidate authors if you can.");
    }
    return result;
}

} // namespace cytextlab
