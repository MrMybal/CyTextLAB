#include "internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <unordered_set>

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

void right_aligned(const std::string& text, ImU32 colour) {
    const float width = ImGui::CalcTextSize(text.c_str()).x;
    const float room = ImGui::GetContentRegionAvail().x;
    if (width < room) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room - width);
    }
    cyui::textColoured(colour, "%s", text.c_str());
}

std::size_t words_in(const Document& document, Span span) {
    const auto& tokens = document.tokens();
    const auto by_begin = [](const Token& token, std::size_t value) { return token.span.begin < value; };
    const auto first = std::lower_bound(tokens.begin(), tokens.end(), span.begin, by_begin);
    const auto last = std::lower_bound(first, tokens.end(), span.end, by_begin);
    return static_cast<std::size_t>(std::distance(first, last));
}

std::size_t line_of(const Document& document, std::size_t offset) {
    const auto text = document.text().substr(0, std::min(offset, document.text().size()));
    return 1 + static_cast<std::size_t>(std::ranges::count(text, '\n'));
}

// Words covered by the union of spans.
std::size_t covered_words(const Document& document, std::vector<Span> spans) {
    std::ranges::sort(spans, {}, &Span::begin);
    std::size_t words{};
    std::optional<Span> current;
    for (const auto span : spans) {
        if (current && span.begin <= current->end) {
            current->end = std::max(current->end, span.end);
            continue;
        }
        if (current) {
            words += words_in(document, *current);
        }
        current = span;
    }
    if (current) {
        words += words_in(document, *current);
    }
    return words;
}

std::size_t count_lines(std::string_view text) {
    if (text.empty()) {
        return 0;
    }
    return static_cast<std::size_t>(std::ranges::count(text, '\n')) + (text.back() == '\n' ? 0 : 1);
}

StyleOptions style_options(const Document& document) {
    return {function_words(document.options().locale), 3};
}

} // namespace

// ---- Hidden characters -------------------------------------------------------------------------------

void draw_unicode(State& state, const Analysis& analysis) {
    page_header(tr("Hidden characters").c_str(),
                tr("What the eye does not see: invisible characters, hidden messages, conversion traces, mixed "
                   "typographic habits and encoded data.").c_str());
    hidden_tabs(state, analysis);
    ImGui::PushTextWrapPos(0.0f);
    cyui::textDim("%s", tr("Control, invisible, bidirectional and look-alike characters. They are hard or impossible to "
                           "see, yet they change how a text is stored, searched or displayed.").c_str());
    ImGui::PopTextWrapPos();
    const auto& document = analysis.document;
    const auto& findings = analysis.findings;
    const auto& p = cyui::palette();
    if (findings.empty()) {
        cyui::callout(cyui::Tone::success, tr("No hidden, invisible or look-alike characters were found.").c_str());
        state.set_marks(mix_key(state.revision, 0xE0), [](auto&, auto&) {});
        cyui::emptyState(tr("Nothing suspicious").c_str(),
                         tr("The text uses only ordinary characters of a single script per word.").c_str(), cyui::icon::check);
        return;
    }

    for (std::size_t kind = 0; kind < finding_kinds; ++kind) {
        const auto count = analysis.finding_counts[kind];
        if (!count) {
            continue;
        }
        const auto finding = static_cast<FindingKind>(kind);
        const auto label = tr(finding_name(finding)) + "  " + format_count(count) + "###kind" + std::to_string(kind);
        if (kind) {
            flow(ImGui::CalcTextSize(label.c_str(), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 3.0f);
        }
        bool on = state.finding_filter[kind];
        if (cyui::toggleButton(label.c_str(), &on, cyui::alpha(cyui::toneColour(finding_tone(finding)), 0.85f))) {
            state.finding_filter[kind] = on;
            state.finding_selected = -1;
        }
        cyui::tooltip(tr(finding_help(finding)).c_str());
    }
    const auto all_label = trLabel("Show all");
    flow(cyui::buttonWidth(all_label.c_str()));
    if (cyui::ghostButton(all_label.c_str())) {
        state.finding_filter.fill(true);
    }

    std::vector<std::size_t> visible;
    std::uint64_t filter_key = 0;
    for (std::size_t kind = 0; kind < finding_kinds; ++kind) {
        filter_key = filter_key * 2 + (state.finding_filter[kind] ? 1 : 0);
    }
    for (std::size_t index = 0; index < findings.size(); ++index) {
        if (state.finding_filter[static_cast<std::size_t>(findings[index].kind)]) {
            visible.push_back(index);
        }
    }
    state.set_marks(mix_key(mix_key(state.revision, 0xE1), filter_key), [&](auto& marks, auto&) {
        for (const auto index : visible) {
            const auto& finding = findings[index];
            marks.push_back({finding.span, cyui::toneColour(finding_tone(finding.kind)),
                             tr(finding_name(finding.kind)) + "\n" + finding_subject(document, finding) + "  " +
                                 finding_detail(document, finding)});
        }
    });

    if (state.finding_selected >= 0 && static_cast<std::size_t>(state.finding_selected) < findings.size()) {
        const auto& finding = findings[static_cast<std::size_t>(state.finding_selected)];
        cyui::callout(finding_tone(finding.kind), tr(finding_help(finding.kind)).c_str());
    }

    cyui::textFaint("%s / %s %s", format_count(visible.size()).c_str(), format_count(findings.size()).c_str(),
                    tr("findings shown").c_str());
    ImGui::SameLine();
    const auto copy_label = trLabel("Copy as TSV");
    cyui::alignRight(cyui::buttonWidth(copy_label.c_str()));
    if (cyui::ghostButton(copy_label.c_str())) {
        std::string tsv = "kind\tcode_point\tname\tline\tcolumn\tbyte\n";
        for (const auto index : visible) {
            const auto& finding = findings[index];
            const auto [line, column] = analysis.position(finding.span.begin);
            tsv += std::string(finding_name(finding.kind)) + '\t' + finding_subject(document, finding) + '\t' +
                   finding_detail(document, finding) + '\t' + std::to_string(line) + '\t' + std::to_string(column) + '\t' +
                   std::to_string(finding.span.begin) + '\n';
        }
        ImGui::SetClipboardText(tsv.c_str());
        cyui::notify(tr("Copied to the clipboard").c_str(), cyui::Tone::success);
    }

    if (ImGui::BeginTable("##findings", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH |
                                             ImGuiTableFlags_Resizable,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn(tr("Position").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(84));
        ImGui::TableSetupColumn(tr("Type").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(168));
        ImGui::TableSetupColumn(tr("Code point").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(78));
        ImGui::TableSetupColumn(tr("Character name").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("Context").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(visible.size()));
        while (clipper.Step()) {
            for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; ++line) {
                const auto index = visible[static_cast<std::size_t>(line)];
                const auto& finding = findings[index];
                const cyui::ScopedID id(static_cast<int>(index));
                const auto [row, column] = analysis.position(finding.span.begin);
                const auto where = std::to_string(row) + ":" + std::to_string(column);
                if (selectable_row(where.c_str(), state.finding_selected == static_cast<int>(index))) {
                    state.finding_selected = static_cast<int>(index);
                    state.select(finding.span, finding.related);
                }
                ImGui::TableNextColumn();
                cyui::badge(tr(finding_name(finding.kind)).c_str(), finding_tone(finding.kind));
                ImGui::TableNextColumn();
                cyui::textMono("%s", finding_subject(document, finding).c_str());
                ImGui::TableNextColumn();
                cyui::textDim("%s", finding_detail(document, finding).c_str());
                ImGui::TableNextColumn();
                const auto text = document.text();
                const auto before_start = finding.span.begin > 32 ? finding.span.begin - 32 : 0;
                auto start = before_start;
                while (start < finding.span.begin && (static_cast<unsigned char>(text[start]) & 0xc0) == 0x80) {
                    ++start;
                }
                const auto after_end = std::min(text.size(), finding.span.end + 32);
                cyui::textDim("%s", excerpt(text.substr(start, finding.span.begin - start), 64).c_str());
                ImGui::SameLine(0, 0);
                cyui::textColoured(cyui::toneColour(finding_tone(finding.kind)), "[%s]", finding_subject(document, finding).c_str());
                ImGui::SameLine(0, 0);
                cyui::textDim("%s", excerpt(text.substr(finding.span.end, after_end - finding.span.end), 40).c_str());
            }
        }
        ImGui::EndTable();
    }
    (void)p;
}

// ---- Stylometry --------------------------------------------------------------------------------------------

namespace {

void start_style(State& state, const std::shared_ptr<const Analysis>& analysis) {
    const auto window = static_cast<std::size_t>(state.style_window);
    const auto step = static_cast<std::size_t>(state.style_step);
    state.style_error.clear();
    state.style_task.start(state.revision, [analysis, window, step] {
        StyleResult result;
        const auto options = style_options(analysis->document);
        result.profile = style_profile(analysis->document, options);
        result.changes = style_changes(analysis->document, window, step, options);
        result.window = window;
        result.step = step;
        return result;
    });
}

void style_chart(State& state, const Analysis& analysis, const StyleResult& style) {
    const auto& changes = style.changes;
    double mean = 0.0;
    for (const auto& change : changes) {
        mean += change.distance;
    }
    mean /= static_cast<double>(changes.size());
    double variance = 0.0;
    for (const auto& change : changes) {
        variance += (change.distance - mean) * (change.distance - mean);
    }
    const double deviation = std::sqrt(variance / static_cast<double>(changes.size()));
    const double threshold = mean + 2.0 * deviation;
    const auto size = static_cast<double>(std::max<std::size_t>(1, analysis.document.text().size()));
    std::vector<cyui::Point> curve;
    std::vector<cyui::Point> peaks;
    std::vector<std::size_t> peak_index;
    double largest = 0.0;
    for (std::size_t index = 0; index < changes.size(); ++index) {
        const cyui::Point point{100.0 * static_cast<double>(changes[index].after.begin) / size, changes[index].distance};
        curve.push_back(point);
        largest = std::max(largest, point.y);
        if (deviation > 0 && point.y > threshold) {
            peaks.push_back(point);
            peak_index.push_back(index);
        }
    }
    const auto label_distance = tr("Style distance");
    const auto label_peaks = tr("Shifts above the threshold");
    const std::vector<cyui::PlotSeries> series{
        {1, label_distance.c_str(), cyui::ArrayView<cyui::Point>(curve), cyui::PlotStyle::line, 0},
        {2, label_peaks.c_str(), cyui::ArrayView<cyui::Point>(peaks), cyui::PlotStyle::points, 1},
    };
    cyui::PlotOptions options;
    options.crosshair = false;
    options.formatX = [](double value) { return decimal_text(value, 0) + " %"; };
    options.formatY = [](double value) { return decimal_text(value, 3); };
    options.drawBackground = [threshold](const cyui::Rect& rect, const cyui::PlotState& view) {
        auto* list = ImGui::GetWindowDrawList();
        const auto y = rect.max.y - static_cast<float>(view.y.fraction(threshold)) * (rect.max.y - rect.min.y);
        for (float x = rect.min.x; x < rect.max.x; x += cyui::dp(8)) {
            list->AddLine(ImVec2(x, y), ImVec2(std::min(rect.max.x, x + cyui::dp(4)), y), cyui::alpha(cyui::palette().warning, 0.7f),
                          cyui::dp(1));
        }
    };
    auto& chart = state.charts[chart_style];
    const auto key = mix_key(state.revision, style.window * 131 + style.step);
    const cyui::Axis x{{0, 100}, false};
    const cyui::Axis y{{0, std::max(largest * 1.1, 1e-6)}, false};
    if (chart.key != key) {
        chart.x = x;
        chart.y = y;
        chart.state.x = x;
        chart.state.y = y;
        chart.key = key;
    }
    {
        const cyui::ScopedFont font(nullptr, 0.85f);
        cyui::textFaint("%s", tr("Style distance (0 = identical)").c_str());
    }
    const auto result = cyui::plot("##style_chart", chart.state, cyui::ArrayView<cyui::PlotSeries>(series), ImVec2(-1, cyui::dp(180)), options);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        chart.state.x = chart.x;
        chart.state.y = chart.y;
    }
    std::size_t nearest = 0;
    double best = DBL_MAX;
    for (std::size_t index = 0; index < curve.size(); ++index) {
        const auto distance = std::abs(curve[index].x - result.mouse.x);
        if (distance < best) {
            best = distance;
            nearest = index;
        }
    }
    if (result.series == 2 && result.index < peak_index.size()) {
        nearest = peak_index[result.index];
    }
    if (result.hovered && nearest < changes.size()) {
        const auto& change = changes[nearest];
        ImGui::SetTooltip("%s %zu  ·  %s %s\n%s", tr("Line").c_str(), analysis.position(change.after.begin).first,
                          tr("distance").c_str(), decimal_text(change.distance, 3).c_str(), tr("Click to show this shift").c_str());
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            state.style_selected = static_cast<int>(nearest);
            state.select(change.after, change.before);
        }
    }
    const cyui::ScopedFont font(nullptr, 0.85f);
    const auto caption = tr("Position in the text (%)");
    cyui::alignRight(ImGui::CalcTextSize(caption.c_str()).x);
    cyui::textFaint("%s", caption.c_str());
    cyui::textFaint("%s", tr("Dashed line: mean + 2 standard deviations. Wheel: zoom · double-click: reset.").c_str());
}

} // namespace

void draw_stylometry(State& state, const Analysis& analysis) {
    page_header(tr("Stylometry").c_str(),
                tr("Measure writing style and find where it changes. A sudden shift can reveal a second author, a pasted "
                   "passage or a rewritten section.").c_str());
    const auto words = analysis.stats.words;
    if (state.style_window <= 0) {
        state.style_window = static_cast<int>(std::clamp<std::size_t>(words / 12, 40, 1000));
        state.style_step = std::max(10, state.style_window / 2);
    }
    const auto snapshot = state.analysis;
    if (!state.style && !state.style_task.running() && state.style_error.empty() && snapshot) {
        start_style(state, snapshot);
    }

    if (cyui::beginProperties("##style_settings", 150.0f)) {
        cyui::property(tr("Window").c_str(), tr("Words compared on each side of a point. Larger windows are steadier but "
                                                "locate shifts less precisely.").c_str());
        ImGui::SetNextItemWidth(cyui::dp(120));
        if (ImGui::InputInt("##window", &state.style_window, 10, 100)) {
            state.style_window = std::clamp(state.style_window, 10, 20000);
        }
        cyui::property(tr("Step").c_str(), tr("Words between two measurement points.").c_str());
        ImGui::SetNextItemWidth(cyui::dp(120));
        if (ImGui::InputInt("##step", &state.style_step, 10, 100)) {
            state.style_step = std::clamp(state.style_step, 1, 20000);
        }
        cyui::endProperties();
    }
    const bool changed = state.style && (state.style->window != static_cast<std::size_t>(state.style_window) ||
                                         state.style->step != static_cast<std::size_t>(state.style_step));
    if (state.style_task.running()) {
        cyui::spinner("##style_spinner");
        ImGui::SameLine();
        cyui::textDim("%s", tr("Measuring style…").c_str());
    } else if (changed || !state.style) {
        if (cyui::primaryButton(trLabel("Measure style changes").c_str()) && snapshot) {
            start_style(state, snapshot);
        }
    }
    if (!state.style_error.empty()) {
        cyui::callout(cyui::Tone::error, state.style_error.c_str());
    }
    state.set_marks(mix_key(state.revision, 0x57), [](auto&, auto&) {});
    if (!state.style) {
        return;
    }
    const auto& style = *state.style;
    cyui::space(4);
    if (style.changes.empty()) {
        cyui::callout(cyui::Tone::info, tr("The text is too short for this window: it needs at least twice as many words. "
                                           "Reduce the window.").c_str());
    } else {
        cyui::sectionTitle(tr("Style distance along the document").c_str());
        style_chart(state, analysis, style);
        cyui::space(6);
        cyui::sectionTitle(tr("Strongest shifts").c_str());
        std::vector<std::size_t> order(style.changes.size());
        std::iota(order.begin(), order.end(), std::size_t{});
        std::ranges::sort(order, [&](std::size_t a, std::size_t b) { return style.changes[a].distance > style.changes[b].distance; });
        order.resize(std::min<std::size_t>(order.size(), 12));
        const auto largest = style.changes[order.front()].distance;
        if (ImGui::BeginTable("##shifts", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn(tr("Line").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(56));
            ImGui::TableSetupColumn(tr("Distance").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
            ImGui::TableSetupColumn("##bar", ImGuiTableColumnFlags_WidthFixed, cyui::dp(90));
            ImGui::TableSetupColumn(tr("Text after the shift").c_str(), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (const auto index : order) {
                const auto& change = style.changes[index];
                const cyui::ScopedID id(static_cast<int>(index));
                if (selectable_row(std::to_string(analysis.position(change.after.begin).first).c_str(),
                                   state.style_selected == static_cast<int>(index))) {
                    state.style_selected = static_cast<int>(index);
                    state.select(change.after, change.before);
                }
                ImGui::TableNextColumn();
                right_aligned(number(change.distance, 3), cyui::palette().text);
                ImGui::TableNextColumn();
                inline_bar(static_cast<float>(largest > 0 ? change.distance / largest : 0.0), ImGui::GetContentRegionAvail().x,
                           cyui::palette().warning);
                ImGui::TableNextColumn();
                unformatted(excerpt(analysis.document, change.after, 140));
            }
            ImGui::EndTable();
        }
        const cyui::ScopedFont font(nullptr, 0.88f);
        ImGui::PushTextWrapPos(0.0f);
        cyui::textFaint("%s", tr("Distance is 1 − cosine similarity of the style features on each side (word lengths, "
                                 "function words, punctuation, character trigrams): 0 means identical. In the viewer, "
                                 "the text before the point is blue and the text after it is orange.").c_str());
        ImGui::PopTextWrapPos();
    }

    cyui::space(8);
    if (cyui::beginSection(tr("Style profile of the whole document").c_str(), false)) {
        static constexpr const char* groups[] = {"Function words", "Punctuation", "Word lengths", "Character trigrams"};
        static constexpr std::array prefixes{"word:", "punctuation:", "length:", "character:"};
        cyui::segmented("##feature_group", groups, 4, &state.style_feature_group);
        const std::string prefix = prefixes.at(static_cast<std::size_t>(state.style_feature_group));
        std::vector<std::pair<std::string, double>> features;
        for (const auto& [name, value] : style.profile.features) {
            if (name.starts_with(prefix)) {
                features.emplace_back(name.substr(prefix.size()), value);
            }
        }
        if (prefix == "length:") {
            std::ranges::sort(features, [](const auto& a, const auto& b) { return std::stoi(a.first) < std::stoi(b.first); });
        } else {
            std::ranges::sort(features, [](const auto& a, const auto& b) { return a.second > b.second; });
            features.resize(std::min<std::size_t>(features.size(), 40));
        }
        double largest = 0;
        for (const auto& feature : features) {
            largest = std::max(largest, feature.second);
        }
        if (ImGui::BeginTable("##features", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn(tr("Feature").c_str(), ImGuiTableColumnFlags_WidthStretch, 0.8f);
            ImGui::TableSetupColumn(tr("Per thousand").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(96));
            ImGui::TableSetupColumn("##bar", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableHeadersRow();
            for (const auto& [name, value] : features) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (prefix == "length:") {
                    unformatted(name + (name == "15" ? "+ " : " ") + tr("characters"));
                } else if (prefix == "character:") {
                    cyui::textMono("\"%s\"", name.c_str());
                } else {
                    unformatted(name);
                }
                ImGui::TableNextColumn();
                right_aligned(number(value * 1000.0, 2), cyui::palette().textDim);
                ImGui::TableNextColumn();
                inline_bar(static_cast<float>(largest > 0 ? value / largest : 0), ImGui::GetContentRegionAvail().x,
                           cyui::palette().accentDim);
            }
            ImGui::EndTable();
        }
        cyui::endSection();
    }
}

// ---- Comparison ----------------------------------------------------------------------------------------------

void start_comparison(State& state) {
    if (!state.analysis || !state.comparison) {
        return;
    }
    state.compared.reset();
    state.comparison_error.clear();
    state.comparison_selected = -1;
    const auto left = state.analysis;
    const auto right = state.comparison;
    const auto min_words = static_cast<std::size_t>(std::max(2, state.shared_min_words));
    state.comparison_task.start(state.comparison_key(), [left, right, min_words] {
        const auto& a = left->document;
        const auto& b = right->document;
        ComparisonResult result;
        result.min_words = min_words;
        result.lines = diff(a, b, DiffUnit::line);
        result.words = diff(a, b, DiffUnit::token);
        for (const auto& hunk : result.lines.hunks) {
            if (hunk.kind == DiffKind::removed) {
                result.removed_lines += count_lines(a.view(hunk.left));
            } else if (hunk.kind == DiffKind::inserted) {
                result.inserted_lines += count_lines(b.view(hunk.right));
            }
        }
        for (const auto& hunk : result.words.hunks) {
            if (hunk.kind == DiffKind::removed) {
                result.removed_words += words_in(a, hunk.left);
            } else if (hunk.kind == DiffKind::inserted) {
                result.inserted_words += words_in(b, hunk.right);
            }
        }
        result.passages = shared_passages(a, b, min_words);
        const auto options = style_options(a);
        result.style_distance = style_distance(style_profile(a, options), style_profile(b, options));
        result.key_terms = keyness(std::span(&a, 1), std::span(&b, 1), {2, 300, {}, false});
        std::unordered_set<std::string_view> vocabulary_a;
        std::unordered_set<std::string_view> vocabulary_b;
        for (const auto& token : a.tokens()) {
            vocabulary_a.insert(token.normalized);
        }
        for (const auto& token : b.tokens()) {
            vocabulary_b.insert(token.normalized);
        }
        std::size_t common{};
        for (const auto& word : vocabulary_a) {
            common += vocabulary_b.contains(word) ? 1 : 0;
        }
        const auto all = vocabulary_a.size() + vocabulary_b.size() - common;
        result.vocabulary_overlap = all ? static_cast<double>(common) / static_cast<double>(all) : 0.0;
        std::vector<Span> left_spans;
        std::vector<Span> right_spans;
        for (const auto& passage : result.passages.passages) {
            left_spans.push_back(passage.left);
            right_spans.push_back(passage.right);
        }
        result.coverage_left = a.tokens().empty() ? 0.0
            : static_cast<double>(covered_words(a, left_spans)) / static_cast<double>(a.tokens().size());
        result.coverage_right = b.tokens().empty() ? 0.0
            : static_cast<double>(covered_words(b, right_spans)) / static_cast<double>(b.tokens().size());
        return result;
    });
}

void open_comparison_dialog(State& state) {
    if (!state.actions || !state.actions->choose_document) {
        return;
    }
    const auto path = state.actions->choose_document();
    if (!path) {
        return;
    }
    auto options = state.options;
    auto extension = path->extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    options.format = extension == ".md" || extension == ".markdown" ? TextFormat::markdown : TextFormat::plain;
    state.comparison = std::make_shared<const Comparison>(Comparison{cytextlab::open_document(*path, options)});
    state.comparison_unsaved = false;
    state.comparison_name = state.comparison->document.source().name;
    ++state.comparison_revision;
    state.viewer_right = {};
    start_comparison(state);
    state.go(Page::comparison);
}

void paste_comparison(State& state) {
    const char* clipboard = ImGui::GetClipboardText();
    if (!clipboard || !*clipboard) {
        cyui::notify(tr("The clipboard holds no text.").c_str(), cyui::Tone::warning);
        return;
    }
    state.comparison = std::make_shared<const Comparison>(Comparison{Document::from_text(clipboard, state.options)});
    state.comparison_unsaved = true;
    state.comparison_name.clear();
    ++state.comparison_revision;
    state.viewer_right = {};
    start_comparison(state);
    state.go(Page::comparison);
}

namespace {

void document_card(const char* id, const char* title, const Document& document, const std::string& name) {
    if (cyui::beginCard(id, title)) {
        const auto shown = name.empty() ? tr("Pasted text") : name;
        {
            const cyui::ScopedFont font(cyui::boldFont());
            unformatted(shown);
        }
        cyui::textDim("%s %s  ·  %s %s", format_count(document.tokens().size()).c_str(), tr("words").c_str(),
                      format_count(document.text().size()).c_str(), tr("bytes").c_str());
        cyui::textMono("SHA-256 %s…", document.source().sha256.substr(0, 24).c_str());
        cyui::tooltip(document.source().sha256.c_str());
    }
    cyui::endCard();
}

void comparison_summary(State& state, const ComparisonResult& result) {
    if (ImGui::BeginTable("##comparison_metrics", 4, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        const auto distance = result.style_distance;
        const auto tone = !distance ? cyui::Tone::neutral : *distance < 0.08 ? cyui::Tone::success
                          : *distance < 0.2 ? cyui::Tone::info : cyui::Tone::warning;
        metric("##c_style", tr("Style distance").c_str(), distance ? number(*distance, 3) : "—",
               tr("0 = same style").c_str(), tone);
        ImGui::TableNextColumn();
        metric("##c_vocabulary", tr("Shared vocabulary").c_str(), percent(result.vocabulary_overlap),
               tr("of all distinct words").c_str());
        ImGui::TableNextColumn();
        metric("##c_passages", tr("Shared passages").c_str(), format_count(result.passages.passages.size()),
               (tr("of") + " " + std::to_string(result.min_words) + "+ " + tr("words")).c_str(),
               result.passages.passages.empty() ? cyui::Tone::neutral : cyui::Tone::warning);
        ImGui::TableNextColumn();
        metric("##c_changes", tr("Changed lines").c_str(),
               "−" + format_count(result.removed_lines) + "  +" + format_count(result.inserted_lines),
               (format_count(result.removed_words) + " / " + format_count(result.inserted_words) + " " + tr("words")).c_str());
        ImGui::EndTable();
    }
    cyui::space(6);
    if (cyui::beginCard("##reading", tr("Reading the comparison").c_str())) {
        if (cyui::beginProperties("##coverage", 210.0f)) {
            cyui::property(tr("Document A in shared passages").c_str());
            inline_bar(static_cast<float>(result.coverage_left), cyui::dp(160), cyui::palette().warning);
            ImGui::SameLine();
            unformatted(percent(result.coverage_left));
            cyui::property(tr("Document B in shared passages").c_str());
            inline_bar(static_cast<float>(result.coverage_right), cyui::dp(160), cyui::palette().warning);
            ImGui::SameLine();
            unformatted(percent(result.coverage_right));
            cyui::endProperties();
        }
        ImGui::PushTextWrapPos(0.0f);
        if (result.coverage_left > 0.5 || result.coverage_right > 0.5) {
            cyui::callout(cyui::Tone::warning, tr("More than half of one document appears word for word in the other: one "
                                                  "is probably derived from the other.").c_str());
        } else if (!result.passages.passages.empty()) {
            cyui::callout(cyui::Tone::info, tr("The documents share some passages word for word. Open Shared passages to "
                                               "review them.").c_str());
        } else {
            cyui::callout(cyui::Tone::neutral, tr("No long passage is shared word for word.").c_str());
        }
        cyui::textFaint("%s", tr("Style distance compares word lengths, function words, punctuation and character trigrams. "
                                 "It is indicative: genre, subject and length also change style.").c_str());
        ImGui::PopTextWrapPos();
    }
    cyui::endCard();
    (void)state;
}

void comparison_differences(State& state, const Comparison& comparison, const Analysis& analysis, const ComparisonResult& result) {
    static constexpr const char* units[] = {"Lines", "Words"};
    if (cyui::segmented("##diff_unit", units, 2, &state.diff_unit)) {
        state.comparison_selected = -1;
    }
    ImGui::SameLine();
    cyui::toggleSwitch(trLabel("Show unchanged text").c_str(), &state.diff_unchanged);
    const auto& diff_result = state.diff_unit == 0 ? result.lines : result.words;
    if (!diff_result.exact) {
        cyui::callout(cyui::Tone::warning, tr("The documents are too large for an exact comparison at this level: the "
                                              "differing region is shown as one block.").c_str());
    }
    const auto& a = analysis.document;
    const auto& b = comparison.document;
    std::vector<std::size_t> rows;
    for (std::size_t index = 0; index < diff_result.hunks.size(); ++index) {
        if (state.diff_unchanged || diff_result.hunks[index].kind != DiffKind::equal) {
            rows.push_back(index);
        }
    }
    state.set_marks(mix_key(mix_key(state.comparison_key(), 0xD0), static_cast<std::uint64_t>(state.diff_unit)),
                    [&](auto& left, auto& right) {
        for (const auto& hunk : diff_result.hunks) {
            if (hunk.kind == DiffKind::removed) {
                left.push_back({hunk.left, cyui::palette().error, tr("Only in document A")});
            } else if (hunk.kind == DiffKind::inserted) {
                right.push_back({hunk.right, cyui::palette().success, tr("Only in document B")});
            }
        }
    });
    if (rows.empty()) {
        cyui::callout(cyui::Tone::success, tr("The two texts are identical.").c_str());
        return;
    }
    const auto& p = cyui::palette();
    if (ImGui::BeginTable("##hunks", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH |
                                          ImGuiTableFlags_BordersInnerV,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn(tr("Line").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(56));
        ImGui::TableSetupColumn(tr("Change").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(92));
        ImGui::TableSetupColumn(tr("Document A").c_str(), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Document B").c_str(), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        while (clipper.Step()) {
            for (int line = clipper.DisplayStart; line < clipper.DisplayEnd; ++line) {
                const auto index = rows[static_cast<std::size_t>(line)];
                const auto& hunk = diff_result.hunks[index];
                const cyui::ScopedID id(static_cast<int>(index));
                if (selectable_row(std::to_string(line_of(a, hunk.left.begin)).c_str(),
                                   state.comparison_selected == static_cast<int>(index))) {
                    state.comparison_selected = static_cast<int>(index);
                    state.viewer.select(hunk.left);
                    state.viewer_right.select(hunk.right);
                    state.viewer_side = hunk.kind == DiffKind::inserted ? ViewerSide::right : ViewerSide::left;
                }
                ImGui::TableNextColumn();
                const char* kind = hunk.kind == DiffKind::equal ? "Unchanged" : hunk.kind == DiffKind::removed ? "Removed" : "Added";
                cyui::badge(tr(kind).c_str(), hunk.kind == DiffKind::equal ? cyui::Tone::neutral
                                             : hunk.kind == DiffKind::removed ? cyui::Tone::error : cyui::Tone::success);
                ImGui::TableNextColumn();
                if (hunk.left.end > hunk.left.begin) {
                    cyui::textColoured(hunk.kind == DiffKind::removed ? p.error : p.textDim, "%s", excerpt(a, hunk.left, 220).c_str());
                }
                ImGui::TableNextColumn();
                if (hunk.right.end > hunk.right.begin) {
                    cyui::textColoured(hunk.kind == DiffKind::inserted ? p.success : p.textDim, "%s", excerpt(b, hunk.right, 220).c_str());
                }
            }
        }
        ImGui::EndTable();
    }
}

void comparison_passages(State& state, const Comparison& comparison, const Analysis& analysis, const ComparisonResult& result) {
    const auto& a = analysis.document;
    const auto& b = comparison.document;
    const auto& passages = result.passages.passages;
    state.set_marks(mix_key(state.comparison_key(), 0xD1), [&](auto& left, auto& right) {
        for (const auto& passage : passages) {
            const auto note = std::to_string(passage.words) + " " + tr("words shared with the other document");
            left.push_back({passage.left, cyui::palette().warning, note});
            right.push_back({passage.right, cyui::palette().warning, note});
        }
    });
    if (result.passages.truncated) {
        cyui::callout(cyui::Tone::warning, tr("The search stopped at its comparison limit: some passages may be missing.").c_str());
    }
    if (passages.empty()) {
        cyui::emptyState(tr("No shared passage").c_str(),
                         (tr("No sequence of") + " " + std::to_string(result.min_words) + " " + tr("words or more appears in both documents.")).c_str());
        return;
    }
    if (ImGui::BeginTable("##passages", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, cyui::dp(44));
        ImGui::TableSetupColumn(tr("Words").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(60));
        ImGui::TableSetupColumn(tr("Line in A").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
        ImGui::TableSetupColumn(tr("Line in B").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
        ImGui::TableSetupColumn(tr("Passage").c_str(), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(passages.size()));
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& passage = passages[static_cast<std::size_t>(index)];
                const cyui::ScopedID id(index);
                if (selectable_row(std::to_string(index + 1).c_str(), state.comparison_selected == index)) {
                    state.comparison_selected = index;
                    state.viewer.select(passage.left);
                    state.viewer_right.select(passage.right);
                }
                ImGui::TableNextColumn();
                right_aligned(format_count(passage.words), cyui::palette().text);
                ImGui::TableNextColumn();
                right_aligned(std::to_string(analysis.position(passage.left.begin).first), cyui::palette().textDim);
                ImGui::TableNextColumn();
                right_aligned(std::to_string(line_of(b, passage.right.begin)), cyui::palette().textDim);
                ImGui::TableNextColumn();
                unformatted(excerpt(a, passage.left, 200));
            }
        }
        ImGui::EndTable();
    }
}

void comparison_keyness(State& state, const ComparisonResult& result) {
    state.set_marks(mix_key(state.comparison_key(), 0xD2), [](auto&, auto&) {});
    const auto& terms = result.key_terms;
    ImGui::PushTextWrapPos(0.0f);
    cyui::textDim("%s", tr("Words used significantly more in one document than in the other (log-likelihood G²). Above "
                           "3.84 the difference is significant at p < 0.05; above 10.83 at p < 0.001.").c_str());
    ImGui::PopTextWrapPos();
    if (terms.empty()) {
        cyui::emptyState(tr("No distinctive word").c_str(), tr("Both documents need words to compare.").c_str());
        return;
    }
    double largest = 0;
    for (const auto& term : terms) {
        largest = std::max(largest, std::abs(term.signed_g2));
    }
    const auto& p = cyui::palette();
    if (ImGui::BeginTable("##keyness", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn(tr("Term").c_str(), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn(tr("In A").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(60));
        ImGui::TableSetupColumn(tr("In B").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(60));
        ImGui::TableSetupColumn("G²", ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
        ImGui::TableSetupColumn(tr("Favours").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
        ImGui::TableSetupColumn("##bar", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(terms.size()));
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
                const auto& term = terms[static_cast<std::size_t>(index)];
                const bool favours_a = term.signed_g2 >= 0;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                unformatted(term.term);
                ImGui::TableNextColumn();
                right_aligned(format_count(term.target_count), p.text);
                ImGui::TableNextColumn();
                right_aligned(format_count(term.reference_count), p.text);
                ImGui::TableNextColumn();
                const auto magnitude = std::abs(term.signed_g2);
                right_aligned(number(magnitude, 1), magnitude >= 10.83 ? p.text : magnitude >= 3.84 ? p.textDim : p.textFaint);
                ImGui::TableNextColumn();
                cyui::badge(favours_a ? "A" : "B", favours_a ? cyui::Tone::accent : cyui::Tone::info);
                ImGui::TableNextColumn();
                inline_bar(static_cast<float>(largest > 0 ? magnitude / largest : 0), ImGui::GetContentRegionAvail().x,
                           favours_a ? p.accentDim : cyui::alpha(p.info, 0.7f));
            }
        }
        ImGui::EndTable();
    }
}

} // namespace

void draw_comparison(State& state, const Analysis& analysis) {
    page_header(tr("Comparison").c_str(),
                tr("Compare the document with a second one: their differences, the passages they share word for word, "
                   "their style distance and the words that set them apart.").c_str());
    const bool can_open = state.actions && state.actions->choose_document;
    if (ImGui::BeginTable("##documents", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextColumn();
        document_card("##doc_a", tr("Document A").c_str(), analysis.document, analysis.document.source().name);
        ImGui::TableNextColumn();
        if (state.comparison) {
            document_card("##doc_b", tr("Document B").c_str(), state.comparison->document, state.comparison_name);
        } else if (cyui::beginCard("##doc_b_empty", tr("Document B").c_str())) {
            cyui::textDim("%s", tr("Choose the document to compare with.").c_str());
            {
                const cyui::ScopedDisabled disabled(!can_open);
                if (cyui::iconTextButton(cyui::icon::folder, trLabel("Open document B…").c_str(), cyui::Variant::primary)) {
                    open_comparison_dialog(state);
                }
            }
            ImGui::SameLine();
            if (cyui::iconTextButton(cyui::icon::paste, trLabel("Paste as document B").c_str())) {
                paste_comparison(state);
            }
            cyui::endCard();
        } else {
            cyui::endCard();
        }
        ImGui::EndTable();
    }
    if (!state.comparison) {
        state.set_marks(mix_key(state.revision, 0xD9), [](auto&, auto&) {});
        return;
    }
    {
        const cyui::ScopedDisabled disabled(!can_open);
        if (cyui::ghostButton(trLabel("Replace document B…").c_str())) {
            open_comparison_dialog(state);
        }
    }
    flow(cyui::buttonWidth(trLabel("Paste as document B").c_str()));
    if (cyui::ghostButton(trLabel("Paste as document B").c_str())) {
        paste_comparison(state);
    }
    flow(cyui::buttonWidth(trLabel("Remove document B").c_str()));
    if (cyui::ghostButton(trLabel("Remove document B").c_str())) {
        state.comparison.reset();
        state.compared.reset();
        ++state.comparison_revision;
        state.viewer_side = ViewerSide::left;
        state.set_marks(mix_key(state.revision, 0xD9), [](auto&, auto&) {});
        return;
    }
    flow(ImGui::CalcTextSize((tr("Shared passages of") + tr("words or more")).c_str()).x + cyui::dp(130));
    cyui::textDim("%s", tr("Shared passages of").c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(cyui::dp(96));
    if (ImGui::InputInt("##min_words", &state.shared_min_words)) {
        state.shared_min_words = std::clamp(state.shared_min_words, 2, 500);
    }
    ImGui::SameLine();
    cyui::textDim("%s", tr("words or more").c_str());
    if (state.compared && state.compared->min_words != static_cast<std::size_t>(state.shared_min_words) &&
        !state.comparison_task.running()) {
        ImGui::SameLine();
        if (cyui::primaryButton(trLabel("Compare again").c_str())) {
            ++state.comparison_revision;
            start_comparison(state);
        }
    }

    if (analysis.document.source().sha256 == state.comparison->document.source().sha256) {
        cyui::callout(cyui::Tone::success, tr("The two documents are byte-for-byte identical: same SHA-256.").c_str());
    }
    if (state.comparison_task.running()) {
        cyui::space(6);
        cyui::spinner("##comparison_spinner");
        ImGui::SameLine();
        cyui::textDim("%s", tr("Comparing the documents…").c_str());
        return;
    }
    if (!state.comparison_error.empty()) {
        cyui::callout(cyui::Tone::error, state.comparison_error.c_str());
        return;
    }
    if (!state.compared) {
        start_comparison(state);
        return;
    }
    const auto& result = *state.compared;
    cyui::space(4);
    static constexpr const char* views[] = {"Summary", "Differences", "Shared passages", "Distinctive words"};
    if (cyui::segmented("##comparison_view", views, 4, &state.comparison_view)) {
        state.comparison_selected = -1;
        state.clear_selection();
    }
    cyui::space(4);
    switch (state.comparison_view) {
        case 0:
            state.set_marks(mix_key(state.comparison_key(), 0xD3), [&](auto& left, auto& right) {
                for (const auto& passage : result.passages.passages) {
                    left.push_back({passage.left, cyui::palette().warning, {}});
                    right.push_back({passage.right, cyui::palette().warning, {}});
                }
            });
            comparison_summary(state, result);
            break;
        case 1: comparison_differences(state, *state.comparison, analysis, result); break;
        case 2: comparison_passages(state, *state.comparison, analysis, result); break;
        default: comparison_keyness(state, result); break;
    }
}

} // namespace cytextlab::ui::detail
