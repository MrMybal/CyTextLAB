#include "cytextlab/plugin.h"
#include "cytextlab/text.hpp"

#include <unicode/locid.h>
#include <unicode/uchar.h>
#include <unicode/utf8.h>

#include <algorithm>
#include <exception>
#include <iomanip>
#include <locale>
#include <sstream>
#include <utility>

namespace {

bool is_vowel(UChar32 point) {
    constexpr std::u32string_view vowels = U"aeiouyàâäéèêëîïôöùûüÿæœ";
    return vowels.find(static_cast<char32_t>(point)) != std::u32string_view::npos;
}

std::size_t syllables_in(std::string_view word) {
    if (word.ends_with("es")) {
        word.remove_suffix(2);
    } else if (word.ends_with('e')) {
        word.remove_suffix(1);
    }

    const auto* bytes = reinterpret_cast<const uint8_t*>(word.data());
    const auto length = static_cast<int32_t>(word.size());
    std::size_t groups = 0;
    UChar32 previous = 0;
    for (int32_t offset = 0; offset < length;) {
        UChar32 point;
        U8_NEXT(bytes, offset, length, point);
        if (point == 'u' && previous == 'q' && offset < length && bytes[offset] == '\'') {
            continue; // Elision in qu'il, jusqu'à, and related forms.
        }
        constexpr std::u32string_view diaeresis = U"äëïöüÿ";
        const bool hiatus = diaeresis.find(static_cast<char32_t>(point)) != std::u32string_view::npos ||
                            previous == U'é' || (point == U'é' && previous != 'i' && previous != 'u');
        if (is_vowel(point) && (!is_vowel(previous) || hiatus)) {
            ++groups;
        }
        previous = point;
    }
    return std::max(groups, std::size_t{1});
}

bool has_more_than_six_letters(std::string_view word) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(word.data());
    const auto length = static_cast<int32_t>(word.size());
    std::size_t letters = 0;
    for (int32_t offset = 0; offset < length;) {
        UChar32 point;
        U8_NEXT(bytes, offset, length, point);
        if (u_isalpha(point) && ++letters == 7) {
            return true;
        }
    }
    return false;
}

enum class WordMeasure { syllables, letters };

struct Counts {
    std::size_t words{};
    std::size_t sentences{};
    std::size_t syllables{};
    std::size_t words_over_three_syllables{};
    std::size_t words_over_six_letters{};
};

template <WordMeasure measure>
Counts count(const cytextlab::Document& document) {
    Counts counts;
    auto sentence = document.sentences().begin();
    const auto end = document.sentences().end();
    bool counted_sentence = false;
    for (const auto& token : document.tokens()) {
        if (token.kind != cytextlab::TokenKind::word) {
            continue;
        }
        ++counts.words;
        if constexpr (measure == WordMeasure::letters) {
            counts.words_over_six_letters += has_more_than_six_letters(document.view(token.span));
        } else {
            const auto syllables = syllables_in(token.normalized);
            counts.syllables += syllables;
            counts.words_over_three_syllables += syllables > 3;
        }
        while (sentence != end && sentence->end <= token.span.begin) {
            ++sentence;
            counted_sentence = false;
        }
        if (sentence != end && sentence->begin <= token.span.begin && !counted_sentence) {
            ++counts.sentences;
            counted_sentence = true;
        }
    }
    return counts;
}

std::string kandel_moles_json(Counts counts, std::string_view reason) {
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(10) << "{\"method\":\"kandel_moles\",\"words\":" << counts.words
         << ",\"sentences\":" << counts.sentences << ",\"estimated_syllables\":" << counts.syllables;
    if (reason.empty()) {
        const auto words_per_sentence = static_cast<double>(counts.words) / static_cast<double>(counts.sentences);
        const auto syllables_per_word = static_cast<double>(counts.syllables) / static_cast<double>(counts.words);
        const auto score = 207.0 - 1.015 * words_per_sentence - 73.6 * syllables_per_word;
        json << ",\"words_per_sentence\":" << words_per_sentence << ",\"syllables_per_word\":" << syllables_per_word
             << ",\"score\":" << score;
    } else {
        json << ",\"words_per_sentence\":null,\"syllables_per_word\":null,\"score\":null,\"reason\":\"" << reason << '"';
    }
    json << '}';
    return std::move(json).str();
}

std::string gunning_conquet_json(Counts counts, std::string_view reason) {
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(10) << "{\"method\":\"gunning_conquet\",\"words\":" << counts.words
         << ",\"sentences\":" << counts.sentences << ",\"words_over_three_syllables\":" << counts.words_over_three_syllables;
    if (reason.empty()) {
        const auto words_per_sentence = static_cast<double>(counts.words) / static_cast<double>(counts.sentences);
        const auto percent_long_words = 100.0 * static_cast<double>(counts.words_over_three_syllables) /
                                        static_cast<double>(counts.words);
        const auto score = 0.4 * (words_per_sentence + percent_long_words);
        json << ",\"words_per_sentence\":" << words_per_sentence
             << ",\"percent_words_over_three_syllables\":" << percent_long_words << ",\"score\":" << score;
    } else {
        json << ",\"words_per_sentence\":null,\"percent_words_over_three_syllables\":null,\"score\":null,\"reason\":\""
             << reason << '"';
    }
    json << '}';
    return std::move(json).str();
}

std::string lix_json(Counts counts, std::string_view reason) {
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(10) << "{\"method\":\"lix\",\"words\":" << counts.words
         << ",\"sentences\":" << counts.sentences << ",\"words_over_six_letters\":" << counts.words_over_six_letters;
    if (reason.empty()) {
        const auto words_per_sentence = static_cast<double>(counts.words) / static_cast<double>(counts.sentences);
        const auto percent_long_words = 100.0 * static_cast<double>(counts.words_over_six_letters) /
                                        static_cast<double>(counts.words);
        json << ",\"words_per_sentence\":" << words_per_sentence << ",\"percent_words_over_six_letters\":"
             << percent_long_words << ",\"score\":" << words_per_sentence + percent_long_words;
    } else {
        json << ",\"words_per_sentence\":null,\"percent_words_over_six_letters\":null,\"score\":null,\"reason\":\""
             << reason << '"';
    }
    json << '}';
    return std::move(json).str();
}

template <auto result_json, WordMeasure measure = WordMeasure::syllables>
int32_t CYTEXTLAB_PLUGIN_CALL analyze(CyTextLabUtf8V1 text, CyTextLabUtf8V1 locale, CyTextLabUtf8V1,
                                     CyTextLabWriteV1 write, void* output) noexcept {
    try {
        auto language_tag = std::string(locale.data, locale.size);
        const auto resolved = icu::Locale::createCanonical(language_tag.c_str());
        if (std::string_view(resolved.getLanguage()) != "fr") {
            const auto json = result_json({}, "unsupported_locale");
            return write(output, json.data(), json.size());
        }
        const auto document = cytextlab::Document::from_text(std::string(text.data, text.size), {std::move(language_tag)});
        const auto counts = count<measure>(document);
        const auto json = result_json(counts, counts.sentences ? "" : "no_words");
        return write(output, json.data(), json.size());
    } catch (const std::exception& error) {
        const std::string_view message = error.what();
        write(output, message.data(), message.size());
        return 1;
    } catch (...) {
        constexpr std::string_view message = "Échec du calcul de lisibilité";
        write(output, message.data(), message.size());
        return 1;
    }
}

constexpr CyTextLabToolV1 tools[] = {
    {"readability.fr", "Lisibilité du français", "Indice de Kandel–Moles", analyze<kandel_moles_json>},
    {"readability.fr.gunning_conquet", "Lisibilité du français (Gunning–Conquet)",
     "Indice de difficulté selon l’adaptation française de Gunning", analyze<gunning_conquet_json>},
    {"readability.fr.lix", "Lisibilité du français (LIX)", "Indice de difficulté d’après les phrases et les mots longs",
     analyze<lix_json, WordMeasure::letters>},
};
constexpr CyTextLabPluginV1 plugin{CYTEXTLAB_PLUGIN_ABI_V1, "cytextlab.readability", "1.2.0", 3, tools};

} // namespace

extern "C" CYTEXTLAB_PLUGIN_EXPORT const CyTextLabPluginV1* CYTEXTLAB_PLUGIN_CALL cytextlab_plugin_v1() {
    return &plugin;
}
