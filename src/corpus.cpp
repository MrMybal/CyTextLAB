#include "cytextlab/corpus.hpp"

#include "detail.hpp"

#include <unicode/uchar.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace cytextlab {
namespace {

using Counts = std::unordered_map<std::string, std::size_t>;

struct CountedTerms {
    Counts counts;
    std::size_t total{};
};

std::string term(const Document& document, const Token& token, bool case_sensitive) {
    return case_sensitive ? detail::normalize(document.view(token.span), true) : token.normalized;
}

std::unordered_set<std::string> exclusions(const FrequencyOptions& options) {
    std::unordered_set<std::string> result;
    for (const auto& word : options.exclude) {
        result.insert(detail::normalize(word, options.case_sensitive));
    }
    return result;
}

double per_thousand(std::size_t count, std::size_t total) {
    return total == 0 ? 0 : 1000.0 * count / total;
}

CountedTerms count_words(std::span<const Document> documents, bool case_sensitive) {
    CountedTerms result;
    for (const auto& document : documents) {
        result.total += document.tokens().size();
        for (const auto& token : document.tokens()) {
            ++result.counts[term(document, token, case_sensitive)];
        }
    }
    return result;
}

std::vector<Frequency> frequency_table(const CountedTerms& terms, const FrequencyOptions& options) {
    const auto exclude = exclusions(options);
    std::vector<Frequency> result;
    for (const auto& [term, count] : terms.counts) {
        if (count >= options.min_count && !exclude.contains(term)) {
            result.push_back({term, count, per_thousand(count, terms.total)});
        }
    }
    std::sort(result.begin(), result.end(), [](const Frequency& a, const Frequency& b) {
        return a.count != b.count ? a.count > b.count : a.term < b.term;
    });
    if (options.limit && result.size() > options.limit) {
        result.resize(options.limit);
    }
    return result;
}

std::vector<std::size_t> matches(const Document& document, const Document& query, bool case_sensitive) {
    std::vector<std::size_t> result;
    const auto& wanted = query.tokens();
    const auto& tokens = document.tokens();
    if (wanted.empty() || wanted.size() > tokens.size()) {
        return result;
    }
    std::vector<std::string> names;
    for (const auto& token : wanted) {
        names.push_back(term(query, token, case_sensitive));
    }
    // The prefix table avoids re-scanning long or repetitive queries.
    std::vector<std::size_t> prefix(names.size());
    for (std::size_t i = 1, j = 0; i < names.size(); ++i) {
        while (j && names[i] != names[j]) {
            j = prefix[j - 1];
        }
        prefix[i] = j += names[i] == names[j];
    }
    for (std::size_t i = 0, j = 0; i < tokens.size(); ++i) {
        const auto key = term(document, tokens[i], case_sensitive);
        while (j && key != names[j]) {
            j = prefix[j - 1];
        }
        j += key == names[j];
        if (j == names.size()) {
            result.push_back(i + 1 - j);
            j = prefix[j - 1];
        }
    }
    return result;
}

double g2_cell(double observed, double expected) {
    return observed == 0 ? 0 : observed * std::log(observed / expected);
}

double g2(std::size_t ta, std::size_t tb, std::size_t na, std::size_t nb) {
    const auto target = static_cast<double>(ta);
    const auto reference = static_cast<double>(tb);
    const auto target_size = static_cast<double>(na);
    const auto reference_size = static_cast<double>(nb);
    const auto proportion = (target + reference) / (target_size + reference_size);
    const auto value = 2.0 * (g2_cell(target, target_size * proportion) +
                              g2_cell(reference, reference_size * proportion) +
                              g2_cell(target_size - target, target_size * (1 - proportion)) +
                              g2_cell(reference_size - reference, reference_size * (1 - proportion)));
    return std::max(0.0, value);
}

std::vector<Span> diff_pieces(const Document& document, DiffUnit unit) {
    std::vector<Span> result;
    const auto text = document.text();
    std::size_t begin{};
    if (unit == DiffUnit::line) {
        while (begin < text.size()) {
            auto end = text.find_first_of("\r\n", begin);
            if (end == std::string_view::npos) {
                end = text.size();
            } else if (text[end++] == '\r' && end < text.size() && text[end] == '\n') {
                ++end;
            }
            result.push_back({begin, end});
            begin = end;
        }
        return result;
    }
    for (const auto& token : document.tokens()) {
        if (begin < token.span.begin) {
            result.push_back({begin, token.span.begin});
        }
        result.push_back(token.span);
        begin = token.span.end;
    }
    if (begin < text.size()) {
        result.push_back({begin, text.size()});
    }
    return result;
}

std::vector<std::size_t> code_point_offsets(std::string_view text) {
    std::vector<std::size_t> offsets;
    const auto* bytes = reinterpret_cast<const uint8_t*>(text.data());
    const auto size = static_cast<int32_t>(text.size());
    for (int32_t i = 0; i < size;) {
        offsets.push_back(static_cast<std::size_t>(i));
        U8_FWD_1(bytes, i, size);
    }
    offsets.push_back(text.size());
    return offsets;
}

void append_style_terms(StyleProfile& profile, const Counts& counts, const std::string& prefix, std::size_t total) {
    for (const auto& [term, count] : counts) {
        profile.features.emplace(prefix + term, static_cast<double>(count) / total);
    }
}

StyleProfile profile_range(const Document& document, std::span<const Token> tokens, Span range,
                           const StyleOptions& options) {
    StyleProfile profile;
    profile.words = tokens.size();
    if (tokens.empty()) {
        return profile;
    }
    std::unordered_set<std::string> words;
    for (const auto& word : options.function_words) {
        words.insert(detail::normalize(word));
    }
    Counts lengths, ngrams, frequencies, punctuation;
    std::size_t grams{};
    for (const auto& token : tokens) {
        const auto& value = token.normalized;
        const auto offsets = code_point_offsets(value);
        const auto count = offsets.size() - 1;
        ++lengths[std::to_string(std::min<std::size_t>(count, 15))];
        if (words.contains(value)) {
            ++frequencies[value];
        }
        const auto n = options.character_ngram_size;
        if (n && n <= count) {
            for (std::size_t i = 0; i <= count - n; ++i) {
                ++ngrams[value.substr(offsets[i], offsets[i + n] - offsets[i])];
                ++grams;
            }
        }
    }
    const auto raw = document.view(range);
    const auto* bytes = reinterpret_cast<const uint8_t*>(raw.data());
    const auto length = static_cast<int32_t>(raw.size());
    for (int32_t i = 0; i < length;) {
        const auto start = i;
        UChar32 point;
        U8_NEXT(bytes, i, length, point);
        if (u_ispunct(point)) {
            ++punctuation[std::string(raw.substr(start, i - start))];
        }
    }
    append_style_terms(profile, lengths, "length:", tokens.size());
    append_style_terms(profile, frequencies, "word:", tokens.size());
    append_style_terms(profile, punctuation, "punctuation:", tokens.size());
    append_style_terms(profile, ngrams, "character:", grams);
    return profile;
}

double feature(const StyleProfile& profile, const std::string& key) {
    const auto where = profile.features.find(key);
    return where == profile.features.end() ? 0.0 : where->second;
}

} // namespace

std::vector<Frequency> frequencies(const Document& document, const FrequencyOptions& options) {
    return frequencies(std::span<const Document>(&document, 1), options);
}

std::vector<Frequency> frequencies(std::span<const Document> documents, const FrequencyOptions& options) {
    return frequency_table(count_words(documents, options.case_sensitive), options);
}

std::vector<Frequency> lemma_frequencies(const LinguisticAnalysis& analysis, const FrequencyOptions& options) {
    CountedTerms terms;
    for (const auto& token : analysis.tokens) {
        if (!token.lemma.empty()) {
            ++terms.counts[detail::normalize(token.lemma, options.case_sensitive)];
            ++terms.total;
        }
    }
    return frequency_table(terms, options);
}

std::vector<Frequency> ngrams(const Document& document, std::size_t n, const FrequencyOptions& options) {
    const auto& tokens = document.tokens();
    if (n == 0 || n > tokens.size()) {
        return {};
    }
    const auto exclude = exclusions(options);
    CountedTerms terms;
    terms.total = tokens.size() - n + 1;
    std::vector<std::string> keys;
    for (const auto& token : tokens) {
        keys.push_back(term(document, token, options.case_sensitive));
    }
    for (std::size_t i = 0; i < terms.total; ++i) {
        std::string group;
        bool allowed = true;
        for (std::size_t j = i; j < i + n; ++j) {
            if (exclude.contains(keys[j])) {
                allowed = false;
                break;
            }
            if (j != i) {
                group += ' ';
            }
            group += keys[j];
        }
        if (allowed) {
            ++terms.counts[std::move(group)];
        }
    }
    return frequency_table(terms, options);
}

std::vector<Concordance> concordance(const Document& document, std::string_view query, std::size_t context_words,
                                    bool case_sensitive) {
    const auto needle = Document::from_text(std::string(query), document.options());
    const auto& tokens = document.tokens();
    std::vector<Concordance> result;
    for (const auto index : matches(document, needle, case_sensitive)) {
        const auto after = index + needle.tokens().size();
        const auto begin = tokens[index].span.begin;
        const auto end = tokens[after - 1].span.end;
        const auto left = index - std::min(context_words, index);
        const auto right = after + std::min(context_words, tokens.size() - after);
        result.push_back({{tokens[left].span.begin, begin}, {begin, end},
                          {end, right == after ? end : tokens[right - 1].span.end}});
    }
    return result;
}

std::vector<Frequency> collocates(const Document& document, std::string_view query, std::size_t context_words,
                                 const FrequencyOptions& options) {
    const auto needle = Document::from_text(std::string(query), document.options());
    const auto& tokens = document.tokens();
    CountedTerms contexts;
    for (const auto index : matches(document, needle, options.case_sensitive)) {
        const auto after = index + needle.tokens().size();
        const auto first = index - std::min(context_words, index);
        const auto end = after + std::min(context_words, tokens.size() - after);
        for (auto i = first; i < index; ++i) {
            ++contexts.counts[term(document, tokens[i], options.case_sensitive)];
        }
        for (auto i = after; i < end; ++i) {
            ++contexts.counts[term(document, tokens[i], options.case_sensitive)];
        }
        contexts.total += index - first + end - after;
    }
    return frequency_table(contexts, options);
}

std::vector<KeyTerm> keyness(std::span<const Document> target, std::span<const Document> reference,
                             const FrequencyOptions& options) {
    auto a = count_words(target, options.case_sensitive);
    auto b = count_words(reference, options.case_sensitive);
    if (a.total == 0 || b.total == 0) {
        return {};
    }
    const auto exclude = exclusions(options);
    std::vector<KeyTerm> result;
    for (const auto& [name, count] : b.counts) {
        a.counts.try_emplace(name, 0);
    }
    for (const auto& [name, count] : a.counts) {
        const auto found = b.counts.find(name);
        const auto other = found == b.counts.end() ? 0 : found->second;
        if (count + other < options.min_count || exclude.contains(name)) {
            continue;
        }
        const auto left_rate = per_thousand(count, a.total);
        const auto right_rate = per_thousand(other, b.total);
        const auto significance = g2(count, other, a.total, b.total);
        result.push_back({name, count, other, left_rate, right_rate, left_rate < right_rate ? -significance : significance});
    }
    std::sort(result.begin(), result.end(), [](const KeyTerm& lhs, const KeyTerm& rhs) {
        const auto left = std::abs(lhs.signed_g2);
        const auto right = std::abs(rhs.signed_g2);
        return left != right ? left > right : lhs.term < rhs.term;
    });
    if (options.limit && result.size() > options.limit) {
        result.resize(options.limit);
    }
    return result;
}

DiffResult diff(const Document& left, const Document& right, DiffUnit unit, std::size_t max_matrix_cells) {
    const auto a = diff_pieces(left, unit);
    const auto b = diff_pieces(right, unit);
    const auto same = [&](std::size_t i, std::size_t j) { return left.view(a[i]) == right.view(b[j]); };
    std::size_t prefix{};
    while (prefix < a.size() && prefix < b.size() && same(prefix, prefix)) {
        ++prefix;
    }
    std::size_t a_end = a.size(), b_end = b.size();
    while (a_end > prefix && b_end > prefix && same(a_end - 1, b_end - 1)) {
        --a_end;
        --b_end;
    }
    DiffResult result;
    const auto emit = [&](DiffKind kind, std::size_t i, std::size_t ni, std::size_t j, std::size_t nj) {
        if (i == ni && j == nj) {
            return;
        }
        const auto ap = i == a.size() ? left.text().size() : a[i].begin;
        const auto bp = j == b.size() ? right.text().size() : b[j].begin;
        const auto ae = ni == i ? ap : a[ni - 1].end;
        const auto be = nj == j ? bp : b[nj - 1].end;
        if (!result.hunks.empty() && result.hunks.back().kind == kind) {
            result.hunks.back().left.end = ae;
            result.hunks.back().right.end = be;
        } else {
            result.hunks.push_back({kind, {ap, ae}, {bp, be}});
        }
    };
    emit(DiffKind::equal, 0, prefix, 0, prefix);
    const auto rows = a_end - prefix + 1;
    const auto columns = b_end - prefix + 1;
    if (rows == 1 || columns == 1 || rows > max_matrix_cells / columns) {
        result.exact = rows == 1 || columns == 1;
        emit(DiffKind::removed, prefix, a_end, prefix, prefix);
        emit(DiffKind::inserted, a_end, a_end, prefix, b_end);
    } else {
        std::vector<std::uint32_t> lcs(rows * columns);
        const auto at = [&](std::size_t i, std::size_t j) -> std::uint32_t& {
            return lcs[(i - prefix) * columns + (j - prefix)];
        };
        for (auto i = a_end; i > prefix;) {
            --i;
            for (auto j = b_end; j > prefix;) {
                --j;
                at(i, j) = same(i, j) ? 1 + at(i + 1, j + 1) : std::max(at(i + 1, j), at(i, j + 1));
            }
        }
        auto i = prefix;
        auto j = prefix;
        while (i < a_end || j < b_end) {
            if (i < a_end && j < b_end && same(i, j)) {
                emit(DiffKind::equal, i, i + 1, j, j + 1);
                ++i;
                ++j;
            } else if (i < a_end && (j == b_end || at(i + 1, j) >= at(i, j + 1))) {
                emit(DiffKind::removed, i, i + 1, j, j);
                ++i;
            } else {
                emit(DiffKind::inserted, i, i, j, j + 1);
                ++j;
            }
        }
    }
    emit(DiffKind::equal, a_end, a.size(), b_end, b.size());
    return result;
}

SharedPassages shared_passages(const Document& left, const Document& right, std::size_t min_words,
                               std::size_t max_comparisons) {
    SharedPassages result;
    const auto& a = left.tokens();
    const auto& b = right.tokens();
    if (min_words == 0 || min_words > a.size() || min_words > b.size()) {
        return result;
    }
    std::unordered_map<std::string_view, std::vector<std::size_t>> positions;
    for (std::size_t j = 0; j <= b.size() - min_words; ++j) {
        positions[b[j].normalized].push_back(j);
    }
    for (std::size_t i = 0; i <= a.size() - min_words && !result.truncated; ++i) {
        const auto found = positions.find(a[i].normalized);
        if (found == positions.end()) {
            continue;
        }
        for (const auto j : found->second) {
            if (max_comparisons == 0) {
                result.truncated = true;
                break;
            }
            --max_comparisons;
            if (i && j && a[i - 1].normalized == b[j - 1].normalized) {
                continue;
            }
            std::size_t count = 1;
            const auto limit = std::min(a.size() - i, b.size() - j);
            while (count < limit) {
                if (!max_comparisons) {
                    result.truncated = true;
                    break;
                }
                --max_comparisons;
                if (a[i + count].normalized != b[j + count].normalized) {
                    break;
                }
                ++count;
            }
            if (count >= min_words) {
                result.passages.push_back({{a[i].span.begin, a[i + count - 1].span.end},
                                           {b[j].span.begin, b[j + count - 1].span.end}, count});
            }
            if (result.truncated) {
                break;
            }
        }
    }
    std::sort(result.passages.begin(), result.passages.end(), [](const SharedPassage& lhs, const SharedPassage& rhs) {
        if (lhs.words != rhs.words) {
            return lhs.words > rhs.words;
        }
        return lhs.left.begin != rhs.left.begin ? lhs.left.begin < rhs.left.begin : lhs.right.begin < rhs.right.begin;
    });
    return result;
}

StyleProfile style_profile(const Document& document, const StyleOptions& options) {
    return profile_range(document, document.tokens(), {0, document.text().size()}, options);
}

std::optional<double> style_distance(const StyleProfile& left, const StyleProfile& right) {
    double left_norm{}, right_norm{}, dot{};
    for (const auto& [key, rate] : left.features) {
        left_norm += rate * rate;
        dot += rate * feature(right, key);
    }
    for (const auto& [key, rate] : right.features) {
        right_norm += rate * rate;
    }
    if (left_norm == 0 || right_norm == 0) {
        return std::nullopt;
    }
    return 1.0 - std::clamp(dot / std::sqrt(left_norm * right_norm), -1.0, 1.0);
}

std::optional<double> burrows_delta(const StyleProfile& query, const StyleProfile& candidate,
                                   std::span<const StyleProfile> reference, std::span<const std::string> features) {
    if (reference.size() < 2 || !query.words || !candidate.words ||
        std::any_of(reference.begin(), reference.end(), [](const StyleProfile& p) { return p.words == 0; })) {
        return std::nullopt;
    }
    double sum{};
    std::size_t count{};
    for (const auto& key : features) {
        double mean{};
        double squares{};
        std::size_t n{};
        for (const auto& profile : reference) {
            const auto x = feature(profile, key);
            const auto difference = x - mean;
            mean += difference / ++n;
            squares += difference * (x - mean);
        }
        if (squares > 0) {
            sum += std::abs(feature(query, key) - feature(candidate, key)) / std::sqrt(squares / (n - 1));
            ++count;
        }
    }
    return count ? std::optional(sum / count) : std::nullopt;
}

std::vector<StyleChange> style_changes(const Document& document, std::size_t window_words, std::size_t step_words,
                                      const StyleOptions& options) {
    if (!window_words || !step_words) {
        throw std::invalid_argument("Style windows and steps must be nonzero");
    }
    std::vector<StyleChange> result;
    const std::span<const Token> tokens = document.tokens();
    if (window_words > tokens.size() / 2) {
        return result;
    }
    const auto last = tokens.size() - 2 * window_words;
    for (std::size_t index = 0;;) {
        const auto split = index + window_words;
        const auto end = split + window_words;
        const auto middle = tokens[split].span.begin;
        const Span before{index ? tokens[index].span.begin : 0, middle};
        const Span after{middle, end == tokens.size() ? document.text().size() : tokens[end].span.begin};
        const auto p = profile_range(document, tokens.subspan(index, window_words), before, options);
        const auto q = profile_range(document, tokens.subspan(split, window_words), after, options);
        if (const auto distance = style_distance(p, q)) {
            result.push_back({before, after, *distance});
        }
        if (step_words > last - index) {
            break;
        }
        index += step_words;
    }
    return result;
}

} // namespace cytextlab
