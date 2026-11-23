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

struct DiffOp {
    DiffKind kind;
    std::size_t i, ni, j, nj; // half-open piece ranges in the left and right sequences
};

// Myers' O((N+M)·D) difference algorithm, linear-space variant: the middle snake found by a forward and a
// backward search splits the problem in two (as in Myers 1986, section 4b). Every diagonal visited and every
// element compared costs one unit of work; the search gives up once the budget is spent.
class MyersDiff {
public:
    MyersDiff(const std::vector<std::uint32_t>& a, const std::vector<std::uint32_t>& b, std::size_t budget)
        : a_(a), b_(b), budget_(budget) {}

    // Appends the edit script to ops; false when the budget ran out.
    bool run(std::vector<DiffOp>& ops) {
        ops_ = &ops;
        return compare(0, static_cast<std::ptrdiff_t>(a_.size()), 0, static_cast<std::ptrdiff_t>(b_.size()));
    }

private:
    enum class Outcome { split, disjoint, over_budget };
    struct Split {
        Outcome outcome;
        std::ptrdiff_t x{}, y{};
    };

    bool spend(std::size_t units) {
        if (units > budget_ - std::min(budget_, work_)) {
            work_ = budget_ + 1;
            return false;
        }
        work_ += units;
        return true;
    }

    void push(DiffKind kind, std::ptrdiff_t i, std::ptrdiff_t ni, std::ptrdiff_t j, std::ptrdiff_t nj) {
        if (i != ni || j != nj) {
            ops_->push_back({kind, static_cast<std::size_t>(i), static_cast<std::size_t>(ni),
                             static_cast<std::size_t>(j), static_cast<std::size_t>(nj)});
        }
    }

    bool compare(std::ptrdiff_t a0, std::ptrdiff_t a1, std::ptrdiff_t b0, std::ptrdiff_t b1) {
        auto start_a = a0, start_b = b0;
        while (a0 < a1 && b0 < b1 && a_[static_cast<std::size_t>(a0)] == b_[static_cast<std::size_t>(b0)]) {
            ++a0;
            ++b0;
        }
        auto end_a = a1, end_b = b1;
        while (a1 > a0 && b1 > b0 && a_[static_cast<std::size_t>(a1 - 1)] == b_[static_cast<std::size_t>(b1 - 1)]) {
            --a1;
            --b1;
        }
        if (!spend(static_cast<std::size_t>((a0 - start_a) + (end_a - a1)) + 1)) {
            return false;
        }
        push(DiffKind::equal, start_a, a0, start_b, b0);
        if (a0 == a1 || b0 == b1) {
            push(DiffKind::removed, a0, a1, b0, b0);
            push(DiffKind::inserted, a1, a1, b0, b1);
        } else {
            const auto split = bisect(a0, a1, b0, b1);
            if (split.outcome == Outcome::over_budget) {
                return false;
            }
            if (split.outcome == Outcome::disjoint) {
                push(DiffKind::removed, a0, a1, b0, b0);
                push(DiffKind::inserted, a1, a1, b0, b1);
            } else if (!compare(a0, a0 + split.x, b0, b0 + split.y) || !compare(a0 + split.x, a1, b0 + split.y, b1)) {
                return false;
            }
        }
        push(DiffKind::equal, a1, end_a, b1, end_b);
        return true;
    }

    Split bisect(std::ptrdiff_t a0, std::ptrdiff_t a1, std::ptrdiff_t b0, std::ptrdiff_t b1) {
        const auto n = a1 - a0;
        const auto m = b1 - b0;
        const auto same = [&](std::ptrdiff_t x, std::ptrdiff_t y) {
            return a_[static_cast<std::size_t>(a0 + x)] == b_[static_cast<std::size_t>(b0 + y)];
        };
        // Each round of d costs at least one unit, so the search never needs more rounds than the budget left.
        const auto remaining = static_cast<std::ptrdiff_t>(
            std::min<std::size_t>(budget_ - std::min(budget_, work_), static_cast<std::size_t>(n + m)));
        const auto max_d = std::min((n + m + 1) / 2, remaining + 1);
        const auto offset = max_d;
        const auto length = 2 * max_d + 2;
        std::vector<std::ptrdiff_t> forward(static_cast<std::size_t>(length), -1);
        std::vector<std::ptrdiff_t> backward(static_cast<std::size_t>(length), -1);
        const auto at = [](std::vector<std::ptrdiff_t>& v, std::ptrdiff_t index) -> std::ptrdiff_t& {
            return v[static_cast<std::size_t>(index)];
        };
        at(forward, offset + 1) = 0;
        at(backward, offset + 1) = 0;
        const auto delta = n - m;
        const bool odd = delta % 2 != 0;
        std::ptrdiff_t k1_start{}, k1_end{}, k2_start{}, k2_end{};
        for (std::ptrdiff_t d = 0; d < max_d; ++d) {
            if (!spend(1)) {
                return {Outcome::over_budget};
            }
            for (auto k1 = -d + k1_start; k1 <= d - k1_end; k1 += 2) {
                const auto k1_offset = offset + k1;
                auto x1 = k1 == -d || (k1 != d && at(forward, k1_offset - 1) < at(forward, k1_offset + 1))
                    ? at(forward, k1_offset + 1)
                    : at(forward, k1_offset - 1) + 1;
                auto y1 = x1 - k1;
                const auto x_start = x1;
                while (x1 < n && y1 < m && same(x1, y1)) {
                    ++x1;
                    ++y1;
                }
                if (!spend(static_cast<std::size_t>(x1 - x_start) + 1)) {
                    return {Outcome::over_budget};
                }
                at(forward, k1_offset) = x1;
                if (x1 > n) {
                    k1_end += 2;
                } else if (y1 > m) {
                    k1_start += 2;
                } else if (odd) {
                    const auto k2_offset = offset + delta - k1;
                    if (k2_offset >= 0 && k2_offset < length && at(backward, k2_offset) != -1 &&
                        x1 >= n - at(backward, k2_offset)) {
                        return {Outcome::split, x1, y1};
                    }
                }
            }
            for (auto k2 = -d + k2_start; k2 <= d - k2_end; k2 += 2) {
                const auto k2_offset = offset + k2;
                auto x2 = k2 == -d || (k2 != d && at(backward, k2_offset - 1) < at(backward, k2_offset + 1))
                    ? at(backward, k2_offset + 1)
                    : at(backward, k2_offset - 1) + 1;
                auto y2 = x2 - k2;
                const auto x_start = x2;
                while (x2 < n && y2 < m && same(n - x2 - 1, m - y2 - 1)) {
                    ++x2;
                    ++y2;
                }
                if (!spend(static_cast<std::size_t>(x2 - x_start) + 1)) {
                    return {Outcome::over_budget};
                }
                at(backward, k2_offset) = x2;
                if (x2 > n) {
                    k2_end += 2;
                } else if (y2 > m) {
                    k2_start += 2;
                } else if (!odd) {
                    const auto k1_offset = offset + delta - k2;
                    if (k1_offset >= 0 && k1_offset < length && at(forward, k1_offset) != -1) {
                        const auto x1 = at(forward, k1_offset);
                        if (x1 >= n - x2) {
                            return {Outcome::split, x1, x1 - (k1_offset - offset)};
                        }
                    }
                }
            }
        }
        // Without enough budget the search stops early; otherwise the sequences share nothing.
        return {max_d < (n + m + 1) / 2 ? Outcome::over_budget : Outcome::disjoint};
    }

    const std::vector<std::uint32_t>& a_;
    const std::vector<std::uint32_t>& b_;
    std::size_t budget_;
    std::size_t work_{};
    std::vector<DiffOp>* ops_{};
};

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
    const auto fallback = [&] {
        emit(DiffKind::removed, prefix, a_end, prefix, prefix);
        emit(DiffKind::inserted, a_end, a_end, prefix, b_end);
    };
    if (a_end == prefix || b_end == prefix) {
        fallback();
    } else {
        // Pieces become integer identifiers so that the search compares numbers, not strings.
        std::unordered_map<std::string_view, std::uint32_t> ids;
        const auto identify = [&](const Document& document, const std::vector<Span>& pieces, std::size_t end) {
            std::vector<std::uint32_t> result;
            result.reserve(end - prefix);
            for (auto i = prefix; i < end; ++i) {
                result.push_back(ids.try_emplace(document.view(pieces[i]), static_cast<std::uint32_t>(ids.size()))
                                     .first->second);
            }
            return result;
        };
        const auto left_ids = identify(left, a, a_end);
        const auto right_ids = identify(right, b, b_end);
        std::vector<DiffOp> ops;
        if (!MyersDiff(left_ids, right_ids, max_matrix_cells).run(ops)) {
            result.exact = false;
            fallback();
        } else {
            // Within each run of changes, removals come before insertions.
            for (std::size_t first = 0; first < ops.size();) {
                if (ops[first].kind == DiffKind::equal) {
                    emit(DiffKind::equal, prefix + ops[first].i, prefix + ops[first].ni, prefix + ops[first].j,
                         prefix + ops[first].nj);
                    ++first;
                    continue;
                }
                auto last = first;
                while (last < ops.size() && ops[last].kind != DiffKind::equal) {
                    ++last;
                }
                const auto i = prefix + ops[first].i, j = prefix + ops[first].j;
                const auto ni = prefix + ops[last - 1].ni, nj = prefix + ops[last - 1].nj;
                emit(DiffKind::removed, i, ni, j, j);
                emit(DiffKind::inserted, ni, ni, j, nj);
                first = last;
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
