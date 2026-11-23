#include "cytextlab/forensics.hpp"

#include <unicode/normalizer2.h>
#include <unicode/uchar.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <stdexcept>

namespace cytextlab {
namespace {

// Published single-letter frequencies, in percent, with accented letters counted as their base letter.
// French: the classic table used in French cryptography courses (Wikipedia, "Fréquence d'apparition des lettres").
// English: Lewand, "Cryptological Mathematics" (2000).
constexpr std::array<double, 26> french_percent{7.636, 0.901, 3.260, 3.669, 14.715, 1.066, 0.866, 0.737, 7.529,
                                                0.613, 0.074, 5.456, 2.968, 7.095, 5.796, 2.521, 1.362, 6.693,
                                                7.948, 7.244, 6.311, 1.838, 0.049, 0.427, 0.128, 0.326};
constexpr std::array<double, 26> english_percent{8.167, 1.492, 2.782, 4.253, 12.702, 2.228, 2.015, 6.094, 6.966,
                                                 0.153, 0.772, 4.025, 2.406, 6.749, 7.507, 1.929, 0.095, 5.987,
                                                 6.327, 9.056, 2.758, 0.978, 2.360, 0.150, 1.974, 0.074};

std::array<double, 26> normalized(const std::array<double, 26>& percent) {
    const auto total = std::accumulate(percent.begin(), percent.end(), 0.0);
    std::array<double, 26> result{};
    std::transform(percent.begin(), percent.end(), result.begin(), [total](double value) { return value / total; });
    return result;
}

bool english(std::string_view language) {
    return language.size() >= 2 && (language[0] == 'e' || language[0] == 'E') &&
           (language[1] == 'n' || language[1] == 'N') && (language.size() == 2 || language[2] == '-' || language[2] == '_');
}

// Up to two letters (0–25) a code point folds to; count 0 when it is not a Latin letter.
struct Folded {
    std::array<int, 2> letters{};
    int count{};
    bool upper{};
};

Folded fold(UChar32 point) {
    Folded result;
    if (point < 0x80) {
        if (point >= 'a' && point <= 'z') {
            result.letters[0] = static_cast<int>(point - 'a');
            result.count = 1;
        } else if (point >= 'A' && point <= 'Z') {
            result.letters[0] = static_cast<int>(point - 'A');
            result.count = 1;
            result.upper = true;
        }
        return result;
    }
    const auto pair = [&](char first, char second, bool upper) {
        result.letters = {first - 'a', second - 'a'};
        result.count = 2;
        result.upper = upper;
        return result;
    };
    switch (point) {
    case 0x0153: return pair('o', 'e', false); // œ
    case 0x0152: return pair('o', 'e', true);  // Œ
    case 0x00E6: return pair('a', 'e', false); // æ
    case 0x00C6: return pair('a', 'e', true);  // Æ
    case 0x00DF: return pair('s', 's', false); // ß
    case 0x1E9E: return pair('s', 's', true);  // ẞ
    default: break;
    }
    if (!u_isalpha(point)) {
        return result;
    }
    UErrorCode status = U_ZERO_ERROR;
    const auto* nfd = icu::Normalizer2::getNFDInstance(status);
    if (U_FAILURE(status)) {
        return result;
    }
    icu::UnicodeString decomposition;
    if (!nfd->getDecomposition(point, decomposition) || decomposition.isEmpty()) {
        return result;
    }
    const auto base = decomposition.char32At(0);
    if (base >= 'a' && base <= 'z') {
        result.letters[0] = static_cast<int>(base - 'a');
        result.count = 1;
    } else if (base >= 'A' && base <= 'Z') {
        result.letters[0] = static_cast<int>(base - 'A');
        result.count = 1;
        result.upper = true;
    }
    return result;
}

template<class Action>
void each_point(std::string_view text, Action action) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(text.data());
    const auto length = static_cast<int32_t>(std::min<std::size_t>(text.size(), INT32_MAX));
    for (int32_t index = 0; index < length;) {
        const auto begin = index;
        UChar32 point;
        U8_NEXT(bytes, index, length, point);
        if (point < 0) {
            throw std::invalid_argument("Invalid UTF-8");
        }
        action(point, text.substr(static_cast<std::size_t>(begin), static_cast<std::size_t>(index - begin)));
    }
}

std::vector<int> letters_of(std::string_view text) {
    std::vector<int> result;
    each_point(text, [&](UChar32 point, std::string_view) {
        const auto folded = fold(point);
        for (int i = 0; i < folded.count; ++i) {
            result.push_back(folded.letters[static_cast<std::size_t>(i)]);
        }
    });
    return result;
}

int modulo(int value) {
    return ((value % 26) + 26) % 26;
}

// Replaces every letter by transform(letter, index), index counting letters from 0; keeps the case.
template<class Transform>
std::string map_letters(std::string_view text, Transform transform) {
    std::string result;
    result.reserve(text.size());
    std::size_t index{};
    each_point(text, [&](UChar32 point, std::string_view bytes) {
        const auto folded = fold(point);
        if (folded.count == 0) {
            result.append(bytes);
            return;
        }
        for (int i = 0; i < folded.count; ++i) {
            const auto letter = modulo(transform(folded.letters[static_cast<std::size_t>(i)], index++));
            result.push_back(static_cast<char>((folded.upper ? 'A' : 'a') + letter));
        }
    });
    return result;
}

double chi_squared(const std::array<std::size_t, 26>& counts, std::size_t letters, std::string_view language) {
    if (letters == 0) {
        return 0;
    }
    const auto& expected = letter_frequencies(language);
    double sum{};
    for (std::size_t i = 0; i < 26; ++i) {
        const auto e = expected[i] * static_cast<double>(letters);
        const auto delta = static_cast<double>(counts[i]) - e;
        sum += delta * delta / e;
    }
    return sum;
}

double index_of_coincidence(const std::array<std::size_t, 26>& counts, std::size_t letters) {
    if (letters < 2) {
        return 0;
    }
    double pairs{};
    for (const auto count : counts) {
        pairs += static_cast<double>(count) * (static_cast<double>(count) - 1);
    }
    return pairs / (static_cast<double>(letters) * (static_cast<double>(letters) - 1));
}

std::string key_letter(int shift) {
    return std::string(1, static_cast<char>('A' + modulo(shift)));
}

} // namespace

const std::array<double, 26>& letter_frequencies(std::string_view language) {
    static const auto french = normalized(french_percent);
    static const auto english_table = normalized(english_percent);
    return english(language) ? english_table : french;
}

double language_index_of_coincidence(std::string_view language) {
    return english(language) ? 0.0667 : 0.0778;
}

LetterStatistics letter_statistics(std::string_view text, std::string_view language) {
    LetterStatistics result;
    for (const auto letter : letters_of(text)) {
        ++result.counts[static_cast<std::size_t>(letter)];
        ++result.letters;
    }
    result.index_of_coincidence = index_of_coincidence(result.counts, result.letters);
    result.chi_squared = chi_squared(result.counts, result.letters, language);
    return result;
}

std::string caesar_shift(std::string_view text, int shift) {
    const auto normalized_shift = modulo(shift);
    return map_letters(text, [normalized_shift](int letter, std::size_t) { return letter + normalized_shift; });
}

std::string vigenere_decrypt(std::string_view text, std::string_view key) {
    const auto shifts = letters_of(key);
    if (shifts.empty()) {
        return caesar_shift(text, 0);
    }
    return map_letters(text, [&](int letter, std::size_t index) { return letter - shifts[index % shifts.size()]; });
}

std::string atbash(std::string_view text) {
    return map_letters(text, [](int letter, std::size_t) { return 25 - letter; });
}

std::vector<Decryption> caesar_candidates(std::string_view text, std::string_view language) {
    std::vector<Decryption> result;
    result.reserve(26);
    for (int shift = 0; shift < 26; ++shift) {
        auto plaintext = caesar_shift(text, -shift);
        const auto score = letter_statistics(plaintext, language).chi_squared;
        result.push_back({"caesar", key_letter(shift), std::move(plaintext), score});
    }
    std::stable_sort(result.begin(), result.end(),
                     [](const Decryption& a, const Decryption& b) { return a.score < b.score; });
    return result;
}

std::vector<KeyLength> vigenere_key_lengths(std::string_view text, std::size_t max_length, std::string_view language) {
    const auto letters = letters_of(text);
    std::vector<KeyLength> lengths;
    for (std::size_t length = 1; length <= max_length && length <= std::max<std::size_t>(1, letters.size() / 2);
         ++length) {
        std::vector<std::array<std::size_t, 26>> columns(length);
        std::vector<std::size_t> sizes(length);
        for (std::size_t i = 0; i < letters.size(); ++i) {
            ++columns[i % length][static_cast<std::size_t>(letters[i])];
            ++sizes[i % length];
        }
        double sum{};
        std::size_t used{};
        for (std::size_t column = 0; column < length; ++column) {
            if (sizes[column] >= 2) {
                sum += index_of_coincidence(columns[column], sizes[column]);
                ++used;
            }
        }
        lengths.push_back({length, used ? sum / static_cast<double>(used) : 0.0});
    }
    if (lengths.empty()) {
        return lengths;
    }
    // Columns of the right length look like the language: aim at its index, and treat values above it like
    // values below it so that small noisy columns do not win.
    const auto target = language_index_of_coincidence(language);
    std::vector<double> scores(lengths.size());
    for (std::size_t i = 0; i < lengths.size(); ++i) {
        scores[i] = -std::abs(lengths[i].index_of_coincidence - target);
    }
    // A multiple of the true key length scores as well as the key length itself: penalise it.
    for (std::size_t i = 0; i < lengths.size(); ++i) {
        const auto length = lengths[i].length;
        for (std::size_t divisor = 1; divisor < length; ++divisor) {
            if (length % divisor == 0 && scores[divisor - 1] >= scores[i] - 0.006) {
                scores[i] -= 0.01;
                break;
            }
        }
    }
    // Most likely first; near ties go to the shorter length.
    std::vector<KeyLength> result;
    std::vector<bool> taken(lengths.size());
    for (std::size_t round = 0; round < lengths.size(); ++round) {
        double best = -1e300;
        for (std::size_t i = 0; i < lengths.size(); ++i) {
            if (!taken[i]) {
                best = std::max(best, scores[i]);
            }
        }
        for (std::size_t i = 0; i < lengths.size(); ++i) {
            if (!taken[i] && scores[i] >= best - 0.002) {
                taken[i] = true;
                result.push_back(lengths[i]);
                break;
            }
        }
    }
    return result;
}

Decryption vigenere_break(std::string_view text, std::size_t key_length, std::string_view language) {
    if (key_length == 0) {
        throw std::invalid_argument("The Vigenère key length must be positive");
    }
    const auto letters = letters_of(text);
    std::string key;
    for (std::size_t column = 0; column < key_length; ++column) {
        std::size_t size{};
        for (auto i = column; i < letters.size(); i += key_length) {
            ++size;
        }
        int best_shift{};
        double best_score = INFINITY;
        for (int shift = 0; shift < 26; ++shift) {
            std::array<std::size_t, 26> counts{};
            for (auto i = column; i < letters.size(); i += key_length) {
                ++counts[static_cast<std::size_t>(modulo(letters[i] - shift))];
            }
            const auto score = chi_squared(counts, size, language);
            if (score < best_score) {
                best_score = score;
                best_shift = shift;
            }
        }
        key += key_letter(best_shift);
    }
    auto plaintext = vigenere_decrypt(text, key);
    const auto score = letter_statistics(plaintext, language).chi_squared;
    return {"vigenere", std::move(key), std::move(plaintext), score};
}

} // namespace cytextlab
