#include "internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cytextlab::ui::detail {
namespace {

std::string number(double value, int decimals = 2) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", decimals, value);
    std::string result = text;
    if (cyui::locale() == "fr") {
        std::ranges::replace(result, '.', ',');
    }
    return result;
}

std::string percent(double fraction) { return number(fraction * 100.0, 1) + " %"; }

std::size_t words_in(const Document& document, Span span) {
    const auto& tokens = document.tokens();
    const auto by_begin = [](const Token& token, std::size_t value) { return token.span.begin < value; };
    const auto first = std::lower_bound(tokens.begin(), tokens.end(), span.begin, by_begin);
    const auto last = std::lower_bound(first, tokens.end(), span.end, by_begin);
    return static_cast<std::size_t>(std::distance(first, last));
}

// The end of a text, clipped on a UTF-8 boundary, for right-aligned left contexts.
std::string tail(std::string_view text, std::size_t max_bytes) {
    if (text.size() > max_bytes) {
        auto start = text.size() - max_bytes;
        while (start < text.size() && (static_cast<unsigned char>(text[start]) & 0xc0) == 0x80) {
            ++start;
        }
        return "\xe2\x80\xa6" + excerpt(text.substr(start), max_bytes + 4);
    }
    return excerpt(text, max_bytes + 4);
}

void right_aligned(const std::string& text, ImU32 colour) {
    const float width = ImGui::CalcTextSize(text.c_str()).x;
    const float room = ImGui::GetContentRegionAvail().x;
    if (width < room) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - width);
    }
    cyui::textColoured(colour, "%s", text.c_str());
}

void property_text(const char* label, const std::string& value, const char* help = nullptr) {
    cyui::property(tr(label).c_str(), help ? tr(help).c_str() : nullptr);
    unformatted(value);
}

void sentence_histogram(const Analysis& analysis) {
    constexpr std::size_t bins = 13;
    std::array<std::size_t, bins> counts{};
    for (const auto words : analysis.sentence_words) {
        ++counts[std::min<std::size_t>(words == 0 ? 0 : (words - 1) / 5, bins - 1)];
    }
    const auto largest = std::max<std::size_t>(1, *std::ranges::max_element(counts));
    const auto& p = cyui::palette();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = cyui::dp(84);
    const auto origin = ImGui::GetCursorScreenPos();
    auto* list = ImGui::GetWindowDrawList();
    const float gap = cyui::dp(3);
    const float bar = (width - gap * (bins - 1)) / static_cast<float>(bins);
    ImGui::InvisibleButton("##histogram", ImVec2(width, height + ImGui::GetTextLineHeight()));
    const bool hovered = ImGui::IsItemHovered();
    const auto mouse = ImGui::GetMousePos();
    for (std::size_t index = 0; index < bins; ++index) {
        const float x = origin.x + static_cast<float>(index) * (bar + gap);
        const float fraction = static_cast<float>(counts[index]) / static_cast<float>(largest);
        const float top = origin.y + height * (1.0f - fraction);
        const bool over = hovered && mouse.x >= x && mouse.x < x + bar + gap;
        list->AddRectFilled(ImVec2(x, origin.y), ImVec2(x + bar, origin.y + height), cyui::alpha(p.bg3, 0.5f), cyui::dp(2));
        if (counts[index]) {
            list->AddRectFilled(ImVec2(x, std::min(top, origin.y + height - cyui::dp(2))), ImVec2(x + bar, origin.y + height),
                                over ? p.accentHover : p.accent, cyui::dp(2));
        }
        if (over) {
            const auto low = index * 5 + 1;
            if (index + 1 == bins) {
                ImGui::SetTooltip("%s %zu+ %s: %s", tr("Sentences of").c_str(), low, tr("words").c_str(),
                                  format_count(counts[index]).c_str());
            } else {
                ImGui::SetTooltip("%s %zu–%zu %s: %s", tr("Sentences of").c_str(), low, low + 4, tr("words").c_str(),
                                  format_count(counts[index]).c_str());
            }
        }
    }
    const cyui::ScopedFont font(nullptr, 0.8f);
    list->AddText(ImVec2(origin.x, origin.y + height + cyui::dp(2)), p.textFaint, "1");
    const char* last = "60+";
    list->AddText(ImVec2(origin.x + width - ImGui::CalcTextSize(last).x, origin.y + height + cyui::dp(2)), p.textFaint, last);
    const auto caption = tr("words per sentence");
    list->AddText(ImVec2(origin.x + (width - ImGui::CalcTextSize(caption.c_str()).x) * 0.5f, origin.y + height + cyui::dp(2)),
                  p.textFaint, caption.c_str());
}

} // namespace

// ---- Overview -------------------------------------------------------------------------------------

void draw_overview(State& state, const Analysis& analysis) {
    const auto& document = analysis.document;
    const auto& source = document.source();
    const auto& stats = analysis.stats;
    const auto title = source.name.empty() ? tr("Pasted text") : source.name;
    const auto subtitle = tr(document.options().format == TextFormat::markdown ? "Markdown" : "Plain text") + "  ·  " +
                          document.options().locale + "  ·  " + source.encoding + "  ·  " + tr("analyzed in") + " " +
                          number(analysis.milliseconds, 0) + " ms";
    page_header(title.c_str(), subtitle.c_str());
    if (state.stale) {
        cyui::callout(cyui::Tone::warning, tr("The source text changed after this analysis.").c_str());
    }

    if (ImGui::BeginTable("##metrics", 6, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        metric("##m_words", tr("Words").c_str(), format_count(stats.words));
        ImGui::TableNextColumn();
        metric("##m_unique", tr("Distinct words").c_str(), format_count(stats.unique_words));
        ImGui::TableNextColumn();
        metric("##m_sentences", tr("Sentences").c_str(), format_count(stats.sentences));
        ImGui::TableNextColumn();
        metric("##m_paragraphs", tr("Paragraphs").c_str(), format_count(stats.paragraphs));
        ImGui::TableNextColumn();
        metric("##m_characters", tr("Characters").c_str(), format_count(stats.graphemes));
        ImGui::TableNextColumn();
        const auto findings = analysis.findings.size();
        metric("##m_findings", tr("Suspicious characters").c_str(), format_count(findings), nullptr,
               findings ? cyui::Tone::warning : cyui::Tone::success);
        ImGui::EndTable();
    }
    cyui::space(6);

    for (const auto& warning : source.warnings) {
        cyui::callout(cyui::Tone::warning, warning.c_str());
    }
    if (cyui::beginCard("##alerts", tr("Forensic alerts").c_str())) {
        const auto other_alert = [&](const char* id, std::size_t count, cyui::Tone tone, const char* name, const char* help, int view) {
            if (!count) {
                return;
            }
            const cyui::ScopedID scope(id);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            cyui::badge(format_count(count).c_str(), tone);
            ImGui::SameLine();
            unformatted(tr(name));
            ImGui::TableNextColumn();
            ImGui::PushTextWrapPos(0.0f);
            cyui::textDim("%s", tr(help).c_str());
            ImGui::PopTextWrapPos();
            ImGui::TableNextColumn();
            if (cyui::button(trLabel("Inspect").c_str())) {
                state.hidden_view = view;
                state.go(Page::unicode);
            }
        };
        std::size_t mixed_typography{};
        for (const auto& group : analysis.typography) {
            mixed_typography += group.mixed ? 1 : 0;
        }
        const bool clean = analysis.findings.empty() && analysis.payloads.empty() && analysis.anomalies.empty() &&
                           analysis.encoded.empty() && mixed_typography == 0;
        if (clean) {
            cyui::callout(cyui::Tone::success, tr("No hidden, invisible or look-alike characters were found.").c_str());
        } else if (ImGui::BeginTable("##alert_rows", 3, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("kind", ImGuiTableColumnFlags_WidthFixed, cyui::dp(190));
            ImGui::TableSetupColumn("help", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthFixed, cyui::dp(90));
            other_alert("payloads", analysis.payloads.size(), cyui::Tone::error, "Hidden messages",
                        "The text carries data hidden in invisible characters.", 1);
            other_alert("anomalies", analysis.anomalies.size(), cyui::Tone::warning, "Encoding",
                        "Conversion traces: mixed line endings, lost bytes, mojibake or several encodings.", 2);
            other_alert("typography", mixed_typography, cyui::Tone::info, "Typography",
                        "Several typographic conventions are mixed: the text may assemble different sources.", 3);
            other_alert("encoded", analysis.encoded.size(), cyui::Tone::info, "Encoded data",
                        "Runs of base64, hexadecimal or other encodings that decode to readable data.", 4);
            ImGui::EndTable();
        }
        if (!clean && !analysis.findings.empty() && ImGui::BeginTable("##alert_rows_characters", 3, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("kind", ImGuiTableColumnFlags_WidthFixed, cyui::dp(190));
            ImGui::TableSetupColumn("help", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("action", ImGuiTableColumnFlags_WidthFixed, cyui::dp(90));
            for (std::size_t kind = 0; kind < finding_kinds; ++kind) {
                const auto count = analysis.finding_counts[kind];
                if (!count) {
                    continue;
                }
                const auto finding = static_cast<FindingKind>(kind);
                const cyui::ScopedID id(static_cast<int>(kind));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                cyui::badge(format_count(count).c_str(), finding_tone(finding));
                ImGui::SameLine();
                unformatted(tr(finding_name(finding)));
                ImGui::TableNextColumn();
                ImGui::PushTextWrapPos(0.0f);
                cyui::textDim("%s", tr(finding_help(finding)).c_str());
                ImGui::PopTextWrapPos();
                ImGui::TableNextColumn();
                if (cyui::button(trLabel("Inspect").c_str())) {
                    state.finding_filter.fill(false);
                    state.finding_filter[kind] = true;
                    state.finding_selected = -1;
                    state.hidden_view = 0;
                    state.go(Page::unicode);
                }
            }
            ImGui::EndTable();
        }
    }
    cyui::endCard();
    cyui::space(6);

    if (ImGui::BeginTable("##cards", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        if (cyui::beginCard("##lexical", tr("Vocabulary").c_str())) {
            if (cyui::beginProperties("##lexical_props", 0.0f)) {
                property_text("Type-token ratio", number(stats.type_token_ratio, 3),
                              "Distinct words divided by words. It falls as a text grows longer.");
                property_text("MATTR (50 words)", stats.mattr ? number(*stats.mattr, 3) : tr("Text too short"),
                              "Moving-average type-token ratio over 50-word windows: comparable across text lengths.");
                property_text("Words used once", format_count(analysis.hapax) + "  (" +
                              percent(stats.unique_words ? static_cast<double>(analysis.hapax) / static_cast<double>(stats.unique_words) : 0.0) + ")",
                              "Hapax legomena, as a share of distinct words.");
                property_text("Mean word length", number(stats.word_lengths.mean, 2) + " " + tr("characters"));
                property_text("Longest word", format_count(stats.word_lengths.maximum) + " " + tr("characters"));
                property_text("Punctuation marks", format_count(stats.punctuation));
                cyui::endProperties();
            }
        }
        cyui::endCard();
        ImGui::TableNextColumn();
        if (cyui::beginCard("##sentences", tr("Sentence lengths").c_str())) {
            const auto& lengths = stats.sentence_lengths;
            if (cyui::beginProperties("##sentence_props", 0.0f)) {
                property_text("Mean", number(lengths.mean, 1) + " " + tr("words"));
                property_text("Median", number(lengths.median, 1) + " " + tr("words"));
                property_text("Shortest / longest", format_count(lengths.minimum) + " / " + format_count(lengths.maximum) + " " + tr("words"));
                property_text("Standard deviation", number(lengths.standard_deviation, 1),
                              "A high deviation mixes short and long sentences; generated text is often more regular.");
                cyui::endProperties();
            }
            if (!analysis.sentence_words.empty()) {
                cyui::space(4);
                sentence_histogram(analysis);
            }
        }
        cyui::endCard();

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        cyui::space(6);
        if (cyui::beginCard("##provenance", tr("Provenance").c_str())) {
            if (cyui::beginProperties("##provenance_props", 0.0f)) {
                property_text("Name", source.name.empty() ? tr("Pasted text") : source.name);
                cyui::property("SHA-256", tr("Fingerprint of the original bytes. Any change to the file changes it.").c_str());
                ImGui::PushTextWrapPos(0.0f);
                cyui::textMono("%s", source.sha256.c_str());
                ImGui::PopTextWrapPos();
                if (ImGui::IsItemClicked()) {
                    ImGui::SetClipboardText(source.sha256.c_str());
                    cyui::notify(tr("SHA-256 copied").c_str(), cyui::Tone::success);
                }
                cyui::tooltip(tr("Click to copy").c_str());
                property_text("Encoding", source.encoding);
                property_text("Extractor", source.extractor + " " + source.extractor_version);
                property_text("Size", format_count(stats.bytes) + " " + tr("bytes") + "  ·  " +
                              format_count(stats.code_points) + " " + tr("code points"));
                property_text("Unicode version", unicode_version());
                for (const auto& entry : source.metadata) {
                    cyui::property(metadata_label(entry.key).c_str());
                    ImGui::PushTextWrapPos(0.0f);
                    unformatted(entry.value);
                    ImGui::PopTextWrapPos();
                }
                cyui::endProperties();
            }
        }
        cyui::endCard();
        ImGui::TableNextColumn();
        cyui::space(6);
        if (cyui::beginCard("##top_words", tr("Most frequent words").c_str())) {
            const auto count = std::min<std::size_t>(analysis.words.size(), 10);
            if (!count) {
                cyui::textDim("%s", tr("No words in the source.").c_str());
            }
            const auto largest = count ? static_cast<double>(analysis.words.front().count) : 1.0;
            if (count && ImGui::BeginTable("##top_rows", 3, ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("term", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("bar", ImGuiTableColumnFlags_WidthStretch, 1.2f);
                ImGui::TableSetupColumn("count", ImGuiTableColumnFlags_WidthFixed, cyui::dp(60));
                for (std::size_t index = 0; index < count; ++index) {
                    const auto& row = analysis.words[index];
                    const cyui::ScopedID id(static_cast<int>(index));
                    if (selectable_row(row.term.c_str(), false)) {
                        state.frequency_mode = 0;
                        state.frequency_selected = row.term;
                        state.go(Page::frequencies);
                    }
                    ImGui::TableNextColumn();
                    inline_bar(static_cast<float>(row.count / largest), ImGui::GetContentRegionAvail().x, cyui::palette().accentDim);
                    ImGui::TableNextColumn();
                    right_aligned(format_count(row.count), cyui::palette().textDim);
                }
                ImGui::EndTable();
            }
        }
        cyui::endCard();
        ImGui::EndTable();
    }
}

// ---- Frequencies -----------------------------------------------------------------------------------

void draw_frequencies(State& state, const Analysis& analysis) {
    page_header(tr("Frequencies").c_str(),
                tr("Count words and word sequences. Select a row to highlight every occurrence in the document.").c_str());
    const auto& document = analysis.document;
    static constexpr const char* modes[] = {"Words", "2-word sequences", "3-word sequences", "4-word sequences"};
    cyui::segmented("##frequency_mode", modes, 4, &state.frequency_mode);
    flow(switch_width("Case sensitive"));
    cyui::toggleSwitch(trLabel("Case sensitive").c_str(), &state.frequency_case);
    flow(switch_width("Hide function words"));
    cyui::toggleSwitch(trLabel("Hide function words").c_str(), &state.frequency_hide_function);
    cyui::tooltip(tr("Leave out articles, prepositions, pronouns and other grammatical words.").c_str());

    cyui::searchField("##frequency_filter", state.frequency_filter.data(), static_cast<int>(state.frequency_filter.size()),
                      tr("Filter terms").c_str(), cyui::dp(220));
    flow(ImGui::CalcTextSize(tr("Minimum count").c_str()).x + cyui::dp(110));
    cyui::textDim("%s", tr("Minimum count").c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(cyui::dp(96));
    if (ImGui::InputInt("##frequency_min", &state.frequency_min)) {
        state.frequency_min = std::clamp(state.frequency_min, 1, 1000000);
    }

    const auto key = mix_key(mix_key(mix_key(mix_key(state.revision, static_cast<std::uint64_t>(state.frequency_mode)),
                                            state.frequency_case), state.frequency_hide_function), static_cast<std::uint64_t>(state.frequency_min));
    if (key != state.frequency_key) {
        FrequencyOptions options{static_cast<std::size_t>(state.frequency_min), 0, {}, state.frequency_case};
        if (state.frequency_hide_function) {
            options.exclude = function_words(document.options().locale);
        }
        state.frequency_rows = state.frequency_mode == 0 ? frequencies(document, options)
                                                          : ngrams(document, static_cast<std::size_t>(state.frequency_mode) + 1, options);
        state.frequency_key = key;
    }
    const auto& rows = state.frequency_rows;
    const std::string filter = cyui::foldFilterText(state.frequency_filter.data());
    std::vector<std::size_t> visible;
    visible.reserve(rows.size());
    std::size_t total{};
    for (std::size_t index = 0; index < rows.size(); ++index) {
        total += rows[index].count;
        if (filter.empty() || cyui::foldFilterText(rows[index].term).find(filter) != std::string::npos) {
            visible.push_back(index);
        }
    }

    flow(cyui::buttonWidth(trLabel("Open in concordance").c_str()) + ImGui::GetFrameHeight() + cyui::dp(16));
    {
        const bool any = !state.frequency_selected.empty();
        const cyui::ScopedDisabled disabled(!any);
        const auto label = trLabel("Open in concordance");
        cyui::alignRight(cyui::buttonWidth(label.c_str()) + ImGui::GetFrameHeight() + cyui::dp(8) + ImGui::GetStyle().ItemSpacing.x);
        if (cyui::button(label.c_str())) {
            std::snprintf(state.query.data(), state.query.size(), "%s", state.frequency_selected.c_str());
            state.concordance_key = ~0ull;
            state.query_case = state.frequency_case;
            state.go(Page::concordance);
        }
    }
    ImGui::SameLine();
    {
        const cyui::ScopedDisabled disabled(!state.actions || !state.actions->save_text || rows.empty());
        if (cyui::iconButton(cyui::icon::exportFile, tr("Export this table as CSV").c_str())) {
            save_text(state, frequencies_csv(rows), state.frequency_mode ? "CyTextLab-ngrams.csv" : "CyTextLab-frequencies.csv");
        }
    }
    cyui::textFaint("%s %s  ·  %s %s", format_count(rows.size()).c_str(), tr("distinct terms").c_str(),
                    format_count(total).c_str(), tr("occurrences").c_str());

    state.set_marks(mix_key(mix_key(key, 0xF0), std::hash<std::string>{}(state.frequency_selected)), [&](auto& marks, auto&) {
        if (state.frequency_selected.empty()) {
            return;
        }
        for (const auto& match : concordance(document, state.frequency_selected, 0, state.frequency_case)) {
            marks.push_back({match.match, cyui::palette().accent, {}});
        }
    });

    if (rows.empty()) {
        cyui::emptyState(tr("Nothing to count").c_str(), tr("No term reaches the minimum count with these settings.").c_str());
        return;
    }
    const auto largest = static_cast<double>(rows.front().count);
    if (ImGui::BeginTable("##frequencies", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, cyui::dp(52));
        ImGui::TableSetupColumn(tr("Term").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableSetupColumn(tr("Count").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(80));
        ImGui::TableSetupColumn(tr("Per thousand").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(96));
        ImGui::TableSetupColumn(tr("Share").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(visible.size()));
        while (clipper.Step()) {
            for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; ++line) {
                const auto index = visible[static_cast<std::size_t>(line)];
                const auto& row = rows[index];
                const cyui::ScopedID id(static_cast<int>(index));
                const auto rank = std::to_string(index + 1);
                if (selectable_row(rank.c_str(), row.term == state.frequency_selected)) {
                    state.frequency_selected = row.term == state.frequency_selected ? std::string{} : row.term;
                    state.clear_selection();
                }
                ImGui::TableNextColumn();
                unformatted(row.term);
                ImGui::TableNextColumn();
                right_aligned(format_count(row.count), cyui::palette().text);
                ImGui::TableNextColumn();
                right_aligned(number(row.per_thousand, 2), cyui::palette().textDim);
                ImGui::TableNextColumn();
                inline_bar(static_cast<float>(row.count / largest), ImGui::GetContentRegionAvail().x, cyui::palette().accentDim);
            }
        }
        ImGui::EndTable();
    }
}

// ---- Concordance -----------------------------------------------------------------------------------

void draw_concordance(State& state, const Analysis& analysis) {
    page_header(tr("Concordance").c_str(),
                tr("Find a word or a phrase and read each occurrence in its context. Select a line to locate it in the document.").c_str());
    const auto& document = analysis.document;
    const auto& p = cyui::palette();
    cyui::searchField("##query", state.query.data(), static_cast<int>(state.query.size()), tr("Word or phrase").c_str(),
                      cyui::dp(280));
    flow(ImGui::CalcTextSize(tr("Context").c_str()).x + cyui::dp(170));
    cyui::textDim("%s", tr("Context").c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(cyui::dp(150));
    const auto context_format = "%d " + tr("words");
    ImGui::SliderInt("##context", &state.context_words, 1, 20, context_format.c_str());
    flow(switch_width("Case sensitive"));
    cyui::toggleSwitch(trLabel("Case sensitive").c_str(), &state.query_case);

    const std::string query = state.query.data();
    const auto key = mix_key(mix_key(mix_key(state.revision, std::hash<std::string>{}(query)),
                                     static_cast<std::uint64_t>(state.context_words)), state.query_case);
    if (key != state.concordance_key) {
        state.concordance_rows.clear();
        state.collocate_rows.clear();
        if (!query.empty()) {
            const auto context = static_cast<std::size_t>(state.context_words);
            state.concordance_rows = concordance(document, query, context, state.query_case);
            state.collocate_rows = collocates(document, query, context, {1, 40, function_words(document.options().locale),
                                                                         state.query_case});
        }
        state.concordance_key = key;
        state.concordance_selected = -1;
    }
    const auto& rows = state.concordance_rows;
    state.set_marks(mix_key(key, 0xC0), [&](auto& marks, auto&) {
        for (const auto& row : rows) {
            marks.push_back({row.match, p.accent, {}});
        }
    });
    if (query.empty()) {
        cyui::emptyState(tr("Type a word or a phrase").c_str(),
                         tr("Every occurrence appears with the words around it.").c_str(), cyui::icon::search);
        return;
    }
    if (rows.empty()) {
        cyui::emptyState(tr("No occurrence").c_str(), tr("The text does not contain this word or phrase.").c_str(),
                         cyui::icon::search);
        return;
    }
    cyui::textFaint("%s %s", format_count(rows.size()).c_str(), tr(rows.size() == 1 ? "occurrence" : "occurrences").c_str());
    ImGui::SameLine();
    const auto copy_label = trLabel("Copy as TSV");
    cyui::alignRight(cyui::buttonWidth(copy_label.c_str()));
    if (cyui::ghostButton(copy_label.c_str())) {
        std::string tsv = "line\tleft\tmatch\tright\n";
        for (const auto& row : rows) {
            tsv += std::to_string(analysis.position(row.match.begin).first) + '\t' + excerpt(document, row.left, 4096) + '\t' +
                   excerpt(document, row.match, 4096) + '\t' + excerpt(document, row.right, 4096) + '\n';
        }
        ImGui::SetClipboardText(tsv.c_str());
        cyui::notify(tr("Copied to the clipboard").c_str(), cyui::Tone::success);
    }

    const float collocates_height = state.collocate_rows.empty() ? 0.0f : cyui::dp(190);
    if (ImGui::BeginTable("##kwic", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                          ImVec2(0, std::max(cyui::dp(120), ImGui::GetContentRegionAvail().y - collocates_height)))) {
        ImGui::TableSetupColumn(tr("Line").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(56));
        ImGui::TableSetupColumn(tr("Before").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("Match").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(130));
        ImGui::TableSetupColumn(tr("After").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& row = rows[static_cast<std::size_t>(index)];
                const cyui::ScopedID id(index);
                const auto line = std::to_string(analysis.position(row.match.begin).first);
                if (selectable_row(line.c_str(), state.concordance_selected == index)) {
                    state.concordance_selected = index;
                    state.select(row.match, Span{row.left.begin, row.right.end});
                }
                ImGui::TableNextColumn();
                right_aligned(tail(document.view(row.left), 90), p.textDim);
                ImGui::TableNextColumn();
                {
                    const cyui::ScopedFont font(cyui::boldFont());
                    cyui::textColoured(p.accent, "%s", excerpt(document, row.match, 80).c_str());
                }
                ImGui::TableNextColumn();
                cyui::textColoured(p.textDim, "%s", excerpt(document, row.right, 90).c_str());
            }
        }
        ImGui::EndTable();
    }
    if (!state.collocate_rows.empty()) {
        cyui::space(6);
        cyui::sectionTitle(tr("Collocates: words that occur near the query").c_str());
        const auto largest = static_cast<double>(state.collocate_rows.front().count);
        if (ImGui::BeginTable("##collocates", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY,
                              ImVec2(0, ImGui::GetContentRegionAvail().y))) {
            ImGui::TableSetupColumn(tr("Term").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn(tr("Count").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
            ImGui::TableSetupColumn(tr("Share").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            for (std::size_t index = 0; index < state.collocate_rows.size(); ++index) {
                const auto& row = state.collocate_rows[index];
                const cyui::ScopedID id(static_cast<int>(index));
                if (selectable_row(row.term.c_str(), false)) {
                    std::snprintf(state.query.data(), state.query.size(), "%s", row.term.c_str());
                }
                cyui::tooltip(tr("Search for this word").c_str());
                ImGui::TableNextColumn();
                right_aligned(format_count(row.count), p.text);
                ImGui::TableNextColumn();
                inline_bar(static_cast<float>(row.count / largest), ImGui::GetContentRegionAvail().x, p.accentDim);
            }
            ImGui::EndTable();
        }
    }
}

// ---- Structure --------------------------------------------------------------------------------------

void draw_structure(State& state, const Analysis& analysis) {
    page_header(tr("Structure").c_str(),
                tr("Blocks, sentences and topic segments of the document. Sort sentences by length to find outliers.").c_str());
    const auto& document = analysis.document;
    static constexpr const char* modes[] = {"Blocks", "Sentences", "Topic segments"};
    if (cyui::segmented("##structure_mode", modes, 3, &state.structure_mode)) {
        state.structure_selected = -1;
        state.clear_selection();
    }
    state.set_marks(mix_key(state.revision, 0x5700), [](auto&, auto&) {});
    static constexpr std::array kinds{"Paragraph", "Heading", "List item", "Quotation", "Code"};
    const auto& p = cyui::palette();

    if (state.structure_mode == 0) {
        const auto& blocks = document.blocks();
        if (blocks.empty()) {
            cyui::emptyState(tr("No blocks").c_str(), tr("The document is empty.").c_str());
            return;
        }
        if (ImGui::BeginTable("##blocks", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                              ImVec2(0, ImGui::GetContentRegionAvail().y))) {
            ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, cyui::dp(48));
            ImGui::TableSetupColumn(tr("Block").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(130));
            ImGui::TableSetupColumn(tr("Words").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(64));
            ImGui::TableSetupColumn(tr("Beginning").c_str(), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(blocks.size()));
            while (clipper.Step()) {
                for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                    const auto& block = blocks[static_cast<std::size_t>(index)];
                    const cyui::ScopedID id(index);
                    if (selectable_row(std::to_string(index + 1).c_str(), state.structure_selected == index)) {
                        state.structure_selected = index;
                        state.select(block.span);
                    }
                    ImGui::TableNextColumn();
                    auto kind = tr(kinds.at(static_cast<std::size_t>(block.kind)));
                    if (block.kind == BlockKind::heading && block.level) {
                        kind += " " + std::to_string(block.level);
                    }
                    cyui::badge(kind.c_str(), block.kind == BlockKind::heading ? cyui::Tone::accent : cyui::Tone::neutral);
                    ImGui::TableNextColumn();
                    right_aligned(format_count(words_in(document, block.span)), p.textDim);
                    ImGui::TableNextColumn();
                    unformatted(excerpt(document, block.span, 140));
                }
            }
            ImGui::EndTable();
        }
        return;
    }

    if (state.structure_mode == 1) {
        const auto& sentences = document.sentences();
        if (sentences.empty()) {
            cyui::emptyState(tr("No sentences").c_str(), tr("The document is empty.").c_str());
            return;
        }
        if (cyui::toggleSwitch(trLabel("Longest first").c_str(), &state.sentences_by_length) ||
            state.sentence_order.size() != sentences.size()) {
            state.sentence_order.resize(sentences.size());
            for (std::size_t index = 0; index < sentences.size(); ++index) {
                state.sentence_order[index] = index;
            }
            if (state.sentences_by_length) {
                std::ranges::stable_sort(state.sentence_order, [&](std::size_t a, std::size_t b) {
                    return analysis.sentence_words[a] > analysis.sentence_words[b];
                });
            }
        }
        const auto mean = analysis.stats.sentence_lengths.mean;
        const auto deviation = analysis.stats.sentence_lengths.standard_deviation;
        if (ImGui::BeginTable("##sentence_rows", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                              ImVec2(0, ImGui::GetContentRegionAvail().y))) {
            ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, cyui::dp(56));
            ImGui::TableSetupColumn(tr("Words").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(64));
            ImGui::TableSetupColumn(tr("Sentence").c_str(), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(sentences.size()));
            while (clipper.Step()) {
                for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; ++line) {
                    const auto index = state.sentence_order[static_cast<std::size_t>(line)];
                    const auto span = sentences[index];
                    const cyui::ScopedID id(static_cast<int>(index));
                    if (selectable_row(std::to_string(index + 1).c_str(), state.structure_selected == static_cast<int>(index))) {
                        state.structure_selected = static_cast<int>(index);
                        state.select(span);
                    }
                    ImGui::TableNextColumn();
                    const auto words = analysis.sentence_words[index];
                    const bool outlier = deviation > 0 && std::abs(static_cast<double>(words) - mean) > 2.0 * deviation;
                    right_aligned(format_count(words), outlier ? p.warning : p.textDim);
                    if (outlier) {
                        cyui::tooltip(tr("More than two standard deviations from the mean length.").c_str());
                    }
                    ImGui::TableNextColumn();
                    unformatted(excerpt(document, span, 180));
                }
            }
            ImGui::EndTable();
        }
        return;
    }

    if (state.topics_revision != state.revision) {
        state.topics = topic_segments(document);
        state.topics_revision = state.revision;
    }
    ImGui::PushTextWrapPos(0.0f);
    cyui::textDim("%s", tr("Topic segments group neighbouring blocks that share vocabulary. A boundary marks a change of "
                           "subject, which can also reveal an inserted or assembled passage.").c_str());
    ImGui::PopTextWrapPos();
    if (state.topics.empty()) {
        cyui::emptyState(tr("No topic segments").c_str(), tr("The document is too short to segment.").c_str());
        return;
    }
    if (ImGui::BeginTable("##topics", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, cyui::dp(48));
        ImGui::TableSetupColumn(tr("Words").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
        ImGui::TableSetupColumn(tr("Beginning").c_str(), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (std::size_t index = 0; index < state.topics.size(); ++index) {
            const auto span = state.topics[index];
            const cyui::ScopedID id(static_cast<int>(index));
            if (selectable_row(std::to_string(index + 1).c_str(), state.structure_selected == static_cast<int>(index))) {
                state.structure_selected = static_cast<int>(index);
                state.select(span);
            }
            ImGui::TableNextColumn();
            right_aligned(format_count(words_in(document, span)), p.textDim);
            ImGui::TableNextColumn();
            unformatted(excerpt(document, span, 180));
        }
        ImGui::EndTable();
    }
}

} // namespace cytextlab::ui::detail
