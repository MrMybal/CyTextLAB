#include "internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cstdio>

namespace cytextlab::ui::detail {
namespace {

int resize_string(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto& text = *static_cast<std::string*>(data->UserData);
        text.resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text.data();
    }
    return 0;
}

std::string decimal(double value, int digits) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.*f", digits, value);
    std::string result = text;
    if (cyui::locale() == "fr") {
        std::ranges::replace(result, '.', ',');
    }
    return result;
}

void letter_chart(const LetterStatistics& statistics, std::string_view language) {
    const auto& expected = letter_frequencies(language);
    const auto& p = cyui::palette();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = cyui::dp(110);
    const auto origin = ImGui::GetCursorScreenPos();
    const float label_height = ImGui::GetTextLineHeight();
    ImGui::InvisibleButton("##letters", ImVec2(width, height + label_height + cyui::dp(2)));
    const bool hovered = ImGui::IsItemHovered();
    const auto mouse = ImGui::GetMousePos();
    auto* list = ImGui::GetWindowDrawList();
    double largest = 0.0;
    for (std::size_t letter = 0; letter < 26; ++letter) {
        const double observed = statistics.letters ? static_cast<double>(statistics.counts[letter]) / static_cast<double>(statistics.letters) : 0.0;
        largest = std::max({largest, observed, expected[letter]});
    }
    largest = std::max(largest, 1e-6);
    const float slot = width / 26.0f;
    for (std::size_t letter = 0; letter < 26; ++letter) {
        const float x = origin.x + slot * static_cast<float>(letter);
        const double observed = statistics.letters ? static_cast<double>(statistics.counts[letter]) / static_cast<double>(statistics.letters) : 0.0;
        const float top = origin.y + height * static_cast<float>(1.0 - observed / largest);
        list->AddRectFilled(ImVec2(x + slot * 0.18f, top), ImVec2(x + slot * 0.82f, origin.y + height), p.accent, cyui::dp(2));
        const float reference = origin.y + height * static_cast<float>(1.0 - expected[letter] / largest);
        list->AddLine(ImVec2(x + slot * 0.08f, reference), ImVec2(x + slot * 0.92f, reference), p.text, cyui::dp(2));
        const char name[2]{static_cast<char>('A' + letter), 0};
        list->AddText(ImVec2(x + (slot - ImGui::CalcTextSize(name).x) * 0.5f, origin.y + height + cyui::dp(2)), p.textDim, name);
        if (hovered && mouse.x >= x && mouse.x < x + slot) {
            ImGui::SetTooltip("%c  %s %s %%  ·  %s %s %%", static_cast<char>('A' + letter), tr("observed").c_str(),
                              decimal(observed * 100.0, 1).c_str(), tr("expected").c_str(),
                              decimal(expected[letter] * 100.0, 1).c_str());
        }
    }
}

} // namespace

void draw_crypto(State& state, const Analysis& analysis) {
    page_header(tr("Cryptanalysis").c_str(),
                tr("Study a classical cipher: letter frequencies, index of coincidence, Caesar shifts and Vigenère keys. "
                   "Work on the document, on the passage selected in the viewer, or on a text you paste.").c_str());
    static constexpr const char* sources[] = {"Whole document", "Viewer selection", "Other text"};
    cyui::segmented("##crypto_source", sources, 3, &state.crypto_source);
    ImGui::SameLine();
    static constexpr const char* languages[] = {"French", "English"};
    cyui::segmented("##crypto_language", languages, 2, &state.crypto_language);
    const std::string_view language = state.crypto_language == 1 ? "en" : "fr";

    std::string_view text = analysis.document.text();
    if (state.crypto_source == 1) {
        if (state.viewer.selection && state.viewer.selection->end <= text.size()) {
            text = text.substr(state.viewer.selection->begin, state.viewer.selection->end - state.viewer.selection->begin);
        } else {
            cyui::callout(cyui::Tone::info, tr("Select a passage in another view first: a finding, a sentence or a "
                                               "concordance line. The whole document is used meanwhile.").c_str());
        }
    } else if (state.crypto_source == 2) {
        ImGui::InputTextMultiline("##cipher", state.crypto_text.data(), state.crypto_text.capacity() + 1,
                                  ImVec2(-FLT_MIN, cyui::dp(90)), ImGuiInputTextFlags_CallbackResize, resize_string,
                                  &state.crypto_text);
        text = state.crypto_text;
    }
    if (text.size() > 400000) {
        text = text.substr(0, 400000);
    }
    const auto key = mix_key(std::hash<std::string_view>{}(text), static_cast<std::uint64_t>(state.crypto_language) + 17);
    if (key != state.crypto.key) {
        state.crypto.letters = letter_statistics(text, language);
        state.crypto.caesar = caesar_candidates(text, language);
        state.crypto.lengths = vigenere_key_lengths(text, 20, language);
        state.crypto.key = key;
        state.crypto_selected = -1;
    }
    const auto& letters = state.crypto.letters;
    cyui::space(4);
    if (letters.letters < 20) {
        cyui::callout(cyui::Tone::info, tr("There are too few letters to analyze: at least a few dozen are needed.").c_str());
        return;
    }

    const auto language_ioc = language_index_of_coincidence(language);
    if (ImGui::BeginTable("##crypto_metrics", 4, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        metric("##letters", tr("Letters").c_str(), format_count(letters.letters));
        ImGui::TableNextColumn();
        metric("##ioc", tr("Index of coincidence").c_str(), decimal(letters.index_of_coincidence, 4),
               (tr("language") + " " + decimal(language_ioc, 4) + "  ·  " + tr("random") + " 0,0385").c_str());
        ImGui::TableNextColumn();
        metric("##chi", tr("Distance to the language").c_str(), decimal(letters.chi_squared, 1), tr("chi-squared").c_str());
        ImGui::TableNextColumn();
        const auto best = state.crypto.caesar.empty() ? std::string("—") : state.crypto.caesar.front().key;
        metric("##best", tr("Best Caesar key").c_str(), best);
        ImGui::EndTable();
    }
    const char* reading = letters.index_of_coincidence >= language_ioc - 0.008
        ? "Close to the language: plain text, a transposition or a single substitution alphabet. A Caesar shift is likely if the letters are displaced."
        : letters.index_of_coincidence <= 0.048
        ? "Close to random letters: probably a polyalphabetic cipher such as Vigenère, or random data."
        : "Between the language and random letters: possibly a Vigenère cipher with a short key.";
    ImGui::PushTextWrapPos(0.0f);
    cyui::callout(cyui::Tone::info, tr(reading).c_str());
    ImGui::PopTextWrapPos();

    if (cyui::beginCard("##frequencies_card", tr("Letter frequencies").c_str())) {
        cyui::textFaint("%s", tr("Bars: this text. Lines: the language.").c_str());
        letter_chart(letters, language);
    }
    cyui::endCard();
    cyui::space(6);

    if (ImGui::BeginTable("##crypto_columns", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        if (cyui::beginCard("##caesar", tr("Caesar shifts").c_str())) {
            if (ImGui::BeginTable("##caesar_rows", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn(tr("Key").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(60));
                ImGui::TableSetupColumn(tr("Distance").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
                ImGui::TableSetupColumn(tr("Beginning").c_str(), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();
                const auto shown = std::min<std::size_t>(state.crypto.caesar.size(), 6);
                for (std::size_t index = 0; index < shown; ++index) {
                    const auto& candidate = state.crypto.caesar[index];
                    const cyui::ScopedID id(static_cast<int>(index));
                    if (selectable_row(candidate.key.c_str(), state.crypto_selected == static_cast<int>(index))) {
                        state.crypto_selected = static_cast<int>(index);
                        state.crypto_output = candidate.plaintext;
                        state.crypto_output_label = tr("Caesar, key") + " " + candidate.key;
                    }
                    ImGui::TableNextColumn();
                    unformatted(decimal(candidate.score, 1));
                    ImGui::TableNextColumn();
                    cyui::textDim("%s", excerpt(candidate.plaintext, 70).c_str());
                }
                ImGui::EndTable();
            }
        }
        cyui::endCard();
        ImGui::TableNextColumn();
        if (cyui::beginCard("##vigenere", tr("Vigenère").c_str())) {
            cyui::textFaint("%s", tr("Likely key lengths: the closer to the language index, the likelier.").c_str());
            if (ImGui::BeginTable("##lengths", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn(tr("Length").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(60));
                ImGui::TableSetupColumn(tr("Index").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
                ImGui::TableSetupColumn("##bar", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableHeadersRow();
                const auto shown = std::min<std::size_t>(state.crypto.lengths.size(), 5);
                for (std::size_t index = 0; index < shown; ++index) {
                    const auto& length = state.crypto.lengths[index];
                    const cyui::ScopedID id(static_cast<int>(index) + 100);
                    if (selectable_row(std::to_string(length.length).c_str(), state.vigenere_length == static_cast<int>(length.length))) {
                        state.vigenere_length = static_cast<int>(length.length);
                        const auto broken = vigenere_break(text, length.length, language);
                        std::snprintf(state.vigenere_key.data(), state.vigenere_key.size(), "%s", broken.key.c_str());
                        state.crypto_output = broken.plaintext;
                        state.crypto_output_label = tr("Vigenère, key") + " " + broken.key;
                    }
                    ImGui::TableNextColumn();
                    unformatted(decimal(length.index_of_coincidence, 4));
                    ImGui::TableNextColumn();
                    inline_bar(static_cast<float>(std::clamp(length.index_of_coincidence / language_ioc, 0.0, 1.0)),
                               ImGui::GetContentRegionAvail().x, cyui::palette().accentDim);
                }
                ImGui::EndTable();
            }
            cyui::space(4);
            cyui::textField("##vigenere_key", state.vigenere_key.data(), static_cast<int>(state.vigenere_key.size()),
                            tr("Key").c_str(), cyui::dp(140));
            ImGui::SameLine();
            {
                const cyui::ScopedDisabled disabled(state.vigenere_key[0] == '\0');
                if (cyui::button(trLabel("Decrypt with this key").c_str())) {
                    state.crypto_output = vigenere_decrypt(text, state.vigenere_key.data());
                    state.crypto_output_label = tr("Vigenère, key") + " " + state.vigenere_key.data();
                }
            }
        }
        cyui::endCard();
        ImGui::EndTable();
    }
    cyui::space(6);
    if (cyui::beginCard("##transforms", tr("Other transforms").c_str())) {
        if (cyui::button(trLabel("Atbash").c_str())) {
            state.crypto_output = atbash(text);
            state.crypto_output_label = "Atbash";
        }
        ImGui::SameLine();
        if (cyui::button(trLabel("ROT13").c_str())) {
            state.crypto_output = caesar_shift(text, 13);
            state.crypto_output_label = "ROT13";
        }
        ImGui::SameLine();
        if (cyui::button(trLabel("Reverse").c_str())) {
            std::string forward(text);
            state.crypto_output.clear();
            // Reverse by code points so that accented letters stay intact.
            std::vector<std::string_view> characters;
            for (std::size_t index = 0; index < forward.size();) {
                std::size_t length = 1;
                while (index + length < forward.size() && (static_cast<unsigned char>(forward[index + length]) & 0xc0) == 0x80) {
                    ++length;
                }
                characters.emplace_back(text.substr(index, length));
                index += length;
            }
            for (auto character = characters.rbegin(); character != characters.rend(); ++character) {
                state.crypto_output += *character;
            }
            state.crypto_output_label = tr("Reversed text");
        }
    }
    cyui::endCard();
    if (!state.crypto_output.empty()) {
        cyui::space(6);
        if (cyui::beginCard("##crypto_output", state.crypto_output_label.c_str(), 0.0f, cyui::Tone::accent)) {
            ImGui::InputTextMultiline("##plaintext", state.crypto_output.data(), state.crypto_output.size() + 1,
                                      ImVec2(-FLT_MIN, cyui::dp(140)), ImGuiInputTextFlags_ReadOnly);
            if (cyui::ghostButton(trLabel("Copy").c_str())) {
                ImGui::SetClipboardText(state.crypto_output.c_str());
                cyui::notify(tr("Copied to the clipboard").c_str(), cyui::Tone::success);
            }
        }
        cyui::endCard();
    }
}

} // namespace cytextlab::ui::detail
