#include "internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <limits>
#include <sstream>
#include <tuple>

namespace cytextlab::ui::detail {
namespace {

constexpr double nan = std::numeric_limits<double>::quiet_NaN();

bool comma() { return cyui::locale() == "fr"; }

// Axis labels with three significant digits, grouped thousands and no exponent below a billion.
std::string axis_number(double value) {
    if (!std::isfinite(value)) {
        return {};
    }
    const auto magnitude = std::abs(value);
    if (magnitude >= 1000 && magnitude < 1e9) {
        const auto scale = std::pow(10.0, std::floor(std::log10(magnitude)) - 2);
        const auto rounded = std::round(magnitude / scale) * scale;
        return (value < 0 ? "-" : "") + format_count(static_cast<std::size_t>(rounded));
    }
    char text[32];
    std::snprintf(text, sizeof(text), magnitude >= 1e9 || (magnitude > 0 && magnitude < 0.001) ? "%.2e" : "%.3g", value);
    std::string result = text;
    if (comma()) {
        std::ranges::replace(result, '.', ',');
    }
    return result;
}

std::string axis_integer(double value) {
    return std::isfinite(value) ? axis_number(std::round(value)) : std::string{};
}

// Bins for whole-number data: [low, high] values per bin, shares in %.
struct Histogram {
    std::vector<cyui::Point> bars;   // x = bin centre, y = share in %
    std::vector<cyui::Range> bands;  // bin edges
    std::vector<std::size_t> counts;
    std::vector<cyui::Point> cumulative; // ECDF in %
    double width{1};
};

Histogram histogram_of(const std::vector<double>& values, double width, double last) {
    Histogram result;
    result.width = width;
    if (values.empty()) {
        return result;
    }
    const auto bins = static_cast<std::size_t>(std::max(1.0, std::ceil(last / width)));
    result.counts.assign(bins, 0);
    for (const auto value : values) {
        const auto bin = static_cast<std::size_t>(std::clamp(std::ceil(value / width) - 1.0, 0.0, static_cast<double>(bins - 1)));
        ++result.counts[bin];
    }
    const auto total = static_cast<double>(values.size());
    double running = 0;
    for (std::size_t bin = 0; bin < bins; ++bin) {
        const auto low = static_cast<double>(bin) * width + 0.5;
        const auto high = static_cast<double>(bin + 1) * width + 0.5;
        const auto share = 100.0 * static_cast<double>(result.counts[bin]) / total;
        result.bars.push_back({(low + high) / 2.0, share});
        result.bands.push_back({low, high});
        running += share;
        result.cumulative.push_back({high, running});
    }
    return result;
}

double bin_width(const DocumentStatistics& stats, bool sentences) {
    if (!sentences) {
        return 1.0;
    }
    return std::max(1.0, std::ceil(std::min(stats.sentences.maximum, 400.0) / 40.0));
}

double histogram_end(const DocumentStatistics& stats, const DocumentStatistics* other, bool sentences) {
    const auto& own = sentences ? stats.sentences : stats.words;
    double end = std::min(own.maximum, sentences ? 400.0 : 30.0);
    if (other) {
        const auto& theirs = sentences ? other->sentences : other->words;
        end = std::max(end, std::min(theirs.maximum, sentences ? 400.0 : 30.0));
    }
    return std::max(end, 1.0);
}

std::string csv_points(const char* x_name, const std::vector<std::pair<std::string, const std::vector<cyui::Point>*>>& columns) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << x_name;
    for (const auto& [name, points] : columns) {
        out << ',' << name;
    }
    out << "\r\n";
    std::size_t rows = 0;
    for (const auto& column : columns) {
        rows = std::max(rows, column.second->size());
    }
    for (std::size_t row = 0; row < rows; ++row) {
        const auto& first = *columns.front().second;
        out << (row < first.size() ? first[row].x : nan);
        for (const auto& [name, points] : columns) {
            out << ',';
            if (row < points->size() && std::isfinite((*points)[row].y)) {
                out << (*points)[row].y;
            }
        }
        out << "\r\n";
    }
    return out.str();
}

// Draws a chart with axis titles. A double click restores the fitted view.
cyui::PlotResult draw_chart(const char* id, Chart& chart, std::uint64_t key, cyui::Axis x, cyui::Axis y,
                            const std::vector<cyui::PlotSeries>& series, float height, const char* x_title,
                            const char* y_title, cyui::PlotOptions options = {}) {
    if (chart.key != key) {
        chart.x = x;
        chart.y = y;
        chart.state.x = x;
        chart.state.y = y;
        chart.key = key;
    }
    {
        const cyui::ScopedFont font(nullptr, 0.85f);
        cyui::textFaint("%s", tr(y_title).c_str());
    }
    if (!options.formatX) {
        options.formatX = axis_number;
    }
    if (!options.formatY) {
        options.formatY = axis_number;
    }
    options.crosshair = false;
    const auto result = cyui::plot(id, chart.state, cyui::ArrayView<cyui::PlotSeries>(series), ImVec2(-1, cyui::dp(height)), options);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        chart.state.x = chart.x;
        chart.state.y = chart.y;
    }
    {
        const cyui::ScopedFont font(nullptr, 0.85f);
        const auto title = tr(x_title);
        cyui::alignRight(ImGui::CalcTextSize(title.c_str()).x);
        cyui::textFaint("%s", title.c_str());
    }
    return result;
}

// Vertical markers (mean, median) and a shaded interquartile band, drawn under the series.
std::function<void(const cyui::Rect&, const cyui::PlotState&)> summary_markers(const Summary& summary) {
    return [summary](const cyui::Rect& rect, const cyui::PlotState& view) {
        auto* list = ImGui::GetWindowDrawList();
        const auto x_of = [&](double value) {
            return rect.min.x + static_cast<float>(view.x.fraction(value)) * (rect.max.x - rect.min.x);
        };
        const auto& p = cyui::palette();
        list->AddRectFilled(ImVec2(x_of(summary.q1), rect.min.y), ImVec2(x_of(summary.q3), rect.max.y), cyui::alpha(p.info, 0.10f));
        const auto median = x_of(summary.median);
        list->AddLine(ImVec2(median, rect.min.y), ImVec2(median, rect.max.y), cyui::alpha(p.info, 0.9f), cyui::dp(1.5f));
        const auto mean = x_of(summary.mean);
        for (float y = rect.min.y; y < rect.max.y; y += cyui::dp(8)) {
            list->AddLine(ImVec2(mean, y), ImVec2(mean, std::min(rect.max.y, y + cyui::dp(4))), p.text, cyui::dp(1.5f));
        }
    };
}

void summary_table(const char* id, const DocumentStatistics& a, const DocumentStatistics* b, bool sentences, const char* unit) {
    const auto& left = sentences ? a.sentences : a.words;
    const Summary* right = b ? &(sentences ? b->sentences : b->words) : nullptr;
    if (!ImGui::BeginTable(id, 10, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
        return;
    }
    ImGui::TableSetupColumn("##doc", ImGuiTableColumnFlags_WidthFixed, cyui::dp(right ? 18.0f : 2.0f));
    for (const char* name : {"n", "Mean", "SD", "Minimum", "Q1", "Median", "Q3", "Maximum", "Skewness"}) {
        ImGui::TableSetupColumn(tr(name).c_str());
    }
    ImGui::TableHeadersRow();
    const auto row = [&](const char* label, const Summary& summary) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        cyui::textDim("%s", tr(label).c_str());
        const double values[]{static_cast<double>(summary.n), summary.mean, summary.sd, summary.minimum, summary.q1,
                              summary.median, summary.q3, summary.maximum, summary.skewness};
        for (std::size_t index = 0; index < std::size(values); ++index) {
            ImGui::TableNextColumn();
            unformatted(index == 0 ? format_count(summary.n) : decimal_text(values[index], index == 8 ? 2 : 1));
        }
    };
    row(right ? "A" : "", left);
    if (right) {
        row("B", *right);
    }
    ImGui::EndTable();
    const cyui::ScopedFont font(nullptr, 0.85f);
    cyui::textFaint("%s %s. %s", tr("Values in").c_str(), tr(unit).c_str(),
                    tr("Dashed line: mean. Solid line: median. Shaded band: from Q1 to Q3.").c_str());
}

void export_buttons(State& state, const char* id, const std::string& csv, const SvgChart& figure, const char* name) {
    const cyui::ScopedID scope(id);
    const auto csv_label = trLabel("Data (CSV)");
    const auto svg_label = trLabel("Figure (SVG)");
    ImGui::SameLine();
    cyui::alignRight(cyui::buttonWidth(csv_label.c_str()) + cyui::buttonWidth(svg_label.c_str()) + ImGui::GetStyle().ItemSpacing.x);
    const cyui::ScopedDisabled disabled(!state.actions || !state.actions->save_text);
    if (cyui::ghostButton(csv_label.c_str())) {
        save_text(state, csv, std::string("CyTextLab-") + name + ".csv");
    }
    ImGui::SameLine();
    if (cyui::ghostButton(svg_label.c_str())) {
        save_text(state, svg_chart(figure), std::string("CyTextLab-") + name + ".svg");
    }
}

std::shared_ptr<const DocumentStatistics> comparison_statistics(State& state) {
    if (!state.comparison || !state.stats_compare) {
        return nullptr;
    }
    if (state.comparison_stats_revision != state.comparison_revision || !state.comparison_stats) {
        state.comparison_stats = std::make_shared<const DocumentStatistics>(document_statistics(state.comparison->document));
        state.comparison_stats_revision = state.comparison_revision;
    }
    return state.comparison_stats;
}

void distributions_tab(State& state, const DocumentStatistics& stats, const DocumentStatistics* other) {
    cyui::toggleSwitch(trLabel("Cumulative").c_str(), &state.stats_cumulative);
    cyui::tooltip(tr("Show the share of values up to each length (empirical distribution function).").c_str());
    for (const bool sentences : {false, true}) {
        const cyui::ScopedID id(sentences ? 1 : 0);
        cyui::space(6);
        cyui::sectionTitle(tr(sentences ? "Sentence length distribution" : "Word length distribution").c_str());
        const auto figure = distribution_figure(stats, sentences, other, state.stats_cumulative);
        const auto width = bin_width(stats, sentences);
        const auto end = histogram_end(stats, other, sentences);
        const auto a = histogram_of(sentences ? stats.sentence_lengths : stats.word_lengths, width, end);
        const auto b = other ? histogram_of(sentences ? other->sentence_lengths : other->word_lengths, width, end) : Histogram{};
        export_buttons(state, sentences ? "sentence" : "word",
                       csv_points(sentences ? "words_per_sentence" : "characters_per_word",
                                  other ? std::vector<std::pair<std::string, const std::vector<cyui::Point>*>>{
                                              {"share_a_percent", &a.bars}, {"share_b_percent", &b.bars}}
                                        : std::vector<std::pair<std::string, const std::vector<cyui::Point>*>>{
                                              {"share_percent", &a.bars}}),
                       figure, sentences ? "sentence-lengths" : "word-lengths");
        summary_table("##summary", stats, other, sentences, sentences ? "words" : "characters");

        std::vector<cyui::PlotSeries> series;
        const auto label_a = tr("Document A");
        const auto label_b = tr("Document B");
        if (state.stats_cumulative) {
            series.push_back({1, other ? label_a.c_str() : "", cyui::ArrayView<cyui::Point>(a.cumulative), cyui::PlotStyle::step, 0});
            if (other) {
                series.push_back({2, label_b.c_str(), cyui::ArrayView<cyui::Point>(b.cumulative), cyui::PlotStyle::step, 1});
            }
        } else {
            cyui::PlotSeries bars{1, other ? label_a.c_str() : "", cyui::ArrayView<cyui::Point>(a.bars), cyui::PlotStyle::bars, 0};
            bars.bands = cyui::ArrayView<cyui::Range>(a.bands);
            bars.fillAlpha = other ? 0.6f : 0.85f;
            series.push_back(bars);
            if (other) {
                series.push_back({2, label_b.c_str(), cyui::ArrayView<cyui::Point>(b.bars), cyui::PlotStyle::step, 1});
            }
        }
        double top = 1;
        for (const auto& point : state.stats_cumulative ? a.cumulative : a.bars) {
            top = std::max(top, point.y);
        }
        for (const auto& point : state.stats_cumulative ? b.cumulative : b.bars) {
            top = std::max(top, point.y);
        }
        cyui::PlotOptions options;
        options.formatX = axis_integer;
        options.drawBackground = summary_markers(sentences ? stats.sentences : stats.words);
        const auto key = mix_key(mix_key(state.revision, sentences ? 11 : 12), (state.stats_cumulative ? 2 : 1) + (other ? 4 : 0));
        auto& chart = state.charts[sentences ? chart_sentence_lengths : chart_word_lengths];
        const auto result = draw_chart("##distribution", chart, key, {{0.5, end + 0.5}, false},
                                       {{0, state.stats_cumulative ? 100.0 : top * 1.1}, false}, series, 210,
                                       sentences ? "Words per sentence" : "Characters per word",
                                       state.stats_cumulative ? "Cumulative share (%)" : "Share (%)", options);
        if (result.hovered && result.series) {
            const auto& source = result.series == 1 ? a : b;
            if (result.index < source.counts.size()) {
                const auto low = static_cast<int>(source.bands[result.index].min + 0.5);
                const auto high = static_cast<int>(source.bands[result.index].max - 0.5);
                ImGui::SetTooltip("%s  %d%s%d\n%s %s  (%s %%)", result.series == 1 ? label_a.c_str() : label_b.c_str(), low,
                                  low == high ? "" : "–", high, format_count(source.counts[result.index]).c_str(),
                                  tr(sentences ? "sentences" : "words").c_str(),
                                  decimal_text(state.stats_cumulative ? source.cumulative[result.index].y : source.bars[result.index].y, 1).c_str());
            }
        }
    }
}

void laws_tab(State& state, const DocumentStatistics& stats, const DocumentStatistics* other) {
    const auto label_a = tr("Document A");
    const auto label_b = tr("Document B");
    {
        cyui::sectionTitle(tr("Zipf's law: frequency by rank").c_str());
        const auto figure = zipf_figure(stats, other);
        export_buttons(state, "zipf", csv_points("rank", {{"occurrences", &stats.zipf}}), figure, "zipf");
        const auto& fit = stats.zipf_fit;
        std::vector<cyui::Point> line;
        if (fit.points >= 2) {
            line = {{1, fit.at(1)}, {static_cast<double>(stats.zipf.size()), fit.at(static_cast<double>(stats.zipf.size()))}};
        }
        const auto reduced = cyui::reducePlot(cyui::ArrayView<cyui::Point>(stats.zipf), 4000);
        std::vector<cyui::Point> other_points;
        if (other) {
            other_points = cyui::reducePlot(cyui::ArrayView<cyui::Point>(other->zipf), 4000);
        }
        const auto fit_label = tr("Fitted law");
        std::vector<cyui::PlotSeries> series{{1, other ? label_a.c_str() : "", cyui::ArrayView<cyui::Point>(reduced), cyui::PlotStyle::points, 0}};
        if (other) {
            series.push_back({2, label_b.c_str(), cyui::ArrayView<cyui::Point>(other_points), cyui::PlotStyle::points, 1});
        }
        series.push_back({3, fit_label.c_str(), cyui::ArrayView<cyui::Point>(line), cyui::PlotStyle::line, 3});
        auto all = stats.zipf;
        if (other) {
            all.insert(all.end(), other->zipf.begin(), other->zipf.end());
        }
        const auto result = draw_chart("##zipf", state.charts[chart_zipf], mix_key(state.revision, other ? 22 : 21),
                                       {data_range(all, true, true), true}, {data_range(all, false, true), true}, series, 260,
                                       "Rank (logarithmic)", "Occurrences (logarithmic)");
        if (result.hovered && (result.series == 1 || result.series == 2)) {
            const auto& points = result.series == 1 ? reduced : other_points;
            if (result.index < points.size()) {
                const auto rank = static_cast<std::size_t>(points[result.index].x);
                const auto& words = state.analysis->words;
                const auto word = result.series == 1 && rank >= 1 && rank <= words.size() ? words[rank - 1].term : std::string{};
                ImGui::SetTooltip("%s %s  ·  %s %s\n%s", tr("Rank").c_str(), format_count(rank).c_str(),
                                  format_count(static_cast<std::size_t>(points[result.index].y)).c_str(), tr("occurrences").c_str(),
                                  word.c_str());
            }
        }
        ImGui::PushTextWrapPos(0.0f);
        cyui::textDim("%s α = %s  (R² = %s, %s %s).  %s", tr("Zipf exponent").c_str(), decimal_text(-fit.slope, 2).c_str(),
                      decimal_text(fit.r2, 3).c_str(), format_count(fit.points).c_str(), tr("ranks").c_str(),
                      tr("Natural texts are usually close to 1. A very different value, or a broken curve, can point to "
                         "generated, repetitive or assembled text.").c_str());
        ImGui::PopTextWrapPos();
    }
    cyui::space(8);
    {
        cyui::sectionTitle(tr("Heaps' law: vocabulary growth").c_str());
        const auto figure = heaps_figure(stats, other);
        export_buttons(state, "heaps", csv_points("words_read", {{"distinct_words", &stats.heaps}}), figure, "heaps");
        const auto& fit = stats.heaps_fit;
        std::vector<cyui::Point> line;
        if (fit.points >= 2 && !stats.heaps.empty()) {
            for (int step = 0; step <= 60; ++step) {
                const auto x = 10.0 + (stats.heaps.back().x - 10.0) * step / 60.0;
                line.push_back({x, fit.at(x)});
            }
        }
        const auto fit_label = tr("Fitted law");
        std::vector<cyui::PlotSeries> series{{1, other ? label_a.c_str() : "", cyui::ArrayView<cyui::Point>(stats.heaps), cyui::PlotStyle::line, 0}};
        if (other) {
            series.push_back({2, label_b.c_str(), cyui::ArrayView<cyui::Point>(other->heaps), cyui::PlotStyle::line, 1});
        }
        series.push_back({3, fit_label.c_str(), cyui::ArrayView<cyui::Point>(line), cyui::PlotStyle::line, 3});
        auto all = stats.heaps;
        if (other) {
            all.insert(all.end(), other->heaps.begin(), other->heaps.end());
        }
        const auto result = draw_chart("##heaps", state.charts[chart_heaps], mix_key(state.revision, other ? 32 : 31),
                                       {data_range(all, true, false, true), false}, {data_range(all, false, false, true), false},
                                       series, 240, "Words read", "Distinct words");
        if (result.hovered && (result.series == 1 || result.series == 2)) {
            const auto& points = result.series == 1 ? stats.heaps : other->heaps;
            if (result.index < points.size()) {
                ImGui::SetTooltip("%s %s  ·  %s %s", format_count(static_cast<std::size_t>(points[result.index].x)).c_str(),
                                  tr("words read").c_str(), format_count(static_cast<std::size_t>(points[result.index].y)).c_str(),
                                  tr("distinct words").c_str());
            }
        }
        ImGui::PushTextWrapPos(0.0f);
        cyui::textDim("%s β = %s  (R² = %s).  %s", tr("Heaps exponent").c_str(), decimal_text(fit.slope, 2).c_str(),
                      decimal_text(fit.r2, 3).c_str(),
                      tr("Usual values lie between 0.4 and 0.8. A bend in the curve marks a change of vocabulary, as "
                         "when another source takes over.").c_str());
        ImGui::PopTextWrapPos();
    }
}

void along_tab(State& state, const Analysis& analysis) {
    cyui::textDim("%s", tr("Window").c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(cyui::dp(220));
    const auto format = "%d " + tr("words");
    ImGui::SliderInt("##window", &state.window_words, 50, 2000, format.c_str(), ImGuiSliderFlags_Logarithmic);
    const auto key = mix_key(state.revision, static_cast<std::uint64_t>(state.window_words));
    if (key != state.windows_key) {
        state.windows = window_series(analysis.document, static_cast<std::size_t>(state.window_words),
                                      function_words(analysis.document.options().locale));
        state.windows_key = key;
    }
    const auto& windows = *state.windows;
    if (windows.spans.empty()) {
        cyui::callout(cyui::Tone::info, tr("The text is shorter than the window. Reduce the window.").c_str());
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    cyui::textFaint("%s", tr("Each point measures the window of words around it; windows overlap by three quarters. "
                             "Click a chart to show that window in the viewer.").c_str());
    ImGui::PopTextWrapPos();
    struct Metric {
        ChartId chart;
        const char* title;
        const char* unit;
        const std::vector<cyui::Point>* points;
    };
    const Metric metrics[]{
        {chart_diversity, "Lexical diversity", "Distinct words / words", &windows.diversity},
        {chart_word_length, "Mean word length", "Characters", &windows.word_length},
        {chart_sentence_length, "Mean sentence length", "Words", &windows.sentence_length},
        {chart_punctuation, "Punctuation", "Marks per 100 words", &windows.punctuation},
        {chart_function_words, "Function words", "% of words", &windows.function_words},
    };
    const cyui::Range x_range{0, windows.diversity.back().x + static_cast<double>(windows.window) / 2.0};
    std::string csv;
    {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "word_index,byte_begin,byte_end,diversity,mean_word_length,mean_sentence_length,punctuation_per_100,function_words_percent\r\n";
        for (std::size_t index = 0; index < windows.spans.size(); ++index) {
            out << windows.diversity[index].x << ',' << windows.spans[index].begin << ',' << windows.spans[index].end << ','
                << windows.diversity[index].y << ',' << windows.word_length[index].y << ',';
            if (std::isfinite(windows.sentence_length[index].y)) {
                out << windows.sentence_length[index].y;
            }
            out << ',' << windows.punctuation[index].y << ',' << windows.function_words[index].y << "\r\n";
        }
        csv = out.str();
    }
    for (const auto& metric : metrics) {
        const cyui::ScopedID id(static_cast<int>(metric.chart));
        cyui::space(4);
        cyui::sectionTitle(tr(metric.title).c_str());
        SvgChart figure;
        figure.title = tr(metric.title);
        figure.x_title = tr("Position in the text (words)");
        figure.y_title = tr(metric.unit);
        figure.x = {x_range, false};
        figure.y = {data_range(*metric.points, false, false), false};
        figure.series.push_back({tr("Document A"), *metric.points, cyui::PlotStyle::line, {}, 0});
        figure.decimal_comma = comma();
        export_buttons(state, metric.title, csv, figure, "along-the-text");
        const auto summary = [&] {
            std::vector<double> values;
            for (const auto& point : *metric.points) {
                values.push_back(point.y);
            }
            return summarize(values);
        }();
        cyui::PlotOptions options;
        options.legend = false;
        options.drawBackground = [summary](const cyui::Rect& rect, const cyui::PlotState& view) {
            auto* list = ImGui::GetWindowDrawList();
            const auto y_of = [&](double value) {
                return rect.max.y - static_cast<float>(view.y.fraction(value)) * (rect.max.y - rect.min.y);
            };
            const auto& p = cyui::palette();
            list->AddRectFilled(ImVec2(rect.min.x, y_of(summary.mean + 2 * summary.sd)),
                                ImVec2(rect.max.x, y_of(summary.mean - 2 * summary.sd)), cyui::alpha(p.info, 0.08f));
            list->AddLine(ImVec2(rect.min.x, y_of(summary.mean)), ImVec2(rect.max.x, y_of(summary.mean)),
                          cyui::alpha(p.text, 0.5f), cyui::dp(1));
        };
        const std::vector<cyui::PlotSeries> series{{1, "", cyui::ArrayView<cyui::Point>(*metric.points), cyui::PlotStyle::line, 0}};
        const auto result = draw_chart("##metric", state.charts[metric.chart], key, {x_range, false},
                                       {data_range(*metric.points, false, false), false}, series, 120,
                                       "Position in the text (words)", metric.unit, options);
        std::size_t nearest = 0;
        double best = DBL_MAX;
        for (std::size_t index = 0; index < metric.points->size(); ++index) {
            const auto distance = std::abs((*metric.points)[index].x - result.mouse.x);
            if (distance < best) {
                best = distance;
                nearest = index;
            }
        }
        if (result.hovered && nearest < metric.points->size()) {
            const auto [line, column] = analysis.position(windows.spans[nearest].begin);
            ImGui::SetTooltip("%s %zu  ·  %s\n%s", tr("Line").c_str(), line,
                              decimal_text((*metric.points)[nearest].y, 2).c_str(), tr("Click to show this window").c_str());
            (void)column;
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                state.select(windows.spans[nearest]);
            }
        }
    }
    const cyui::ScopedFont font(nullptr, 0.85f);
    cyui::textFaint("%s", tr("Line: mean. Band: mean ± 2 standard deviations. Points outside the band stand out from the rest of the text.").c_str());
}

void dispersion_tab(State& state, const Analysis& analysis) {
    if (state.dispersion_words[0] == '\0') {
        // Start with the most frequent content words.
        const auto& stop = function_words(analysis.document.options().locale);
        std::string list;
        int taken = 0;
        for (const auto& row : analysis.words) {
            if (taken == 5) {
                break;
            }
            if (std::ranges::find(stop, row.term) != stop.end() || row.term.size() < 3) {
                continue;
            }
            list += (list.empty() ? "" : ", ") + row.term;
            ++taken;
        }
        std::snprintf(state.dispersion_words.data(), state.dispersion_words.size(), "%s", list.c_str());
    }
    cyui::textField("##dispersion_words", state.dispersion_words.data(), static_cast<int>(state.dispersion_words.size()),
                    tr("Words separated by commas").c_str(), cyui::dp(420));
    ImGui::PushTextWrapPos(0.0f);
    cyui::textFaint("%s", tr("Each mark is one occurrence, from the start to the end of the text. Words that appear only "
                             "in one part reveal a change of subject, of author or of source. Click a mark to show it.").c_str());
    ImGui::PopTextWrapPos();
    const std::string text = state.dispersion_words.data();
    const auto key = mix_key(state.revision, std::hash<std::string>{}(text));
    if (key != state.dispersion_key) {
        std::vector<std::string> words;
        std::string current;
        for (const char c : text + ",") {
            if (c == ',' || c == ';') {
                while (!current.empty() && current.back() == ' ') {
                    current.pop_back();
                }
                if (!current.empty()) {
                    words.push_back(current);
                }
                current.clear();
            } else if (!(c == ' ' && current.empty())) {
                current += c;
            }
        }
        if (words.size() > 12) {
            words.resize(12);
        }
        state.dispersion_data = dispersion(analysis.document, words);
        state.dispersion_key = key;
    }
    const auto& data = *state.dispersion_data;
    if (data.words.empty()) {
        cyui::emptyState(tr("No word to place").c_str(), tr("Type one or more words.").c_str());
        return;
    }
    std::vector<cyui::PlotSeries> series;
    for (std::size_t row = 0; row < data.rows.size(); ++row) {
        series.push_back({row + 1, "", cyui::ArrayView<cyui::Point>(data.rows[row]), cyui::PlotStyle::points, static_cast<int>(row)});
    }
    cyui::PlotOptions options;
    options.legend = false;
    options.formatY = [](double) { return std::string{}; };
    options.drawBackground = [words = data.words](const cyui::Rect& rect, const cyui::PlotState& view) {
        auto* list = ImGui::GetWindowDrawList();
        const auto& p = cyui::palette();
        for (std::size_t row = 0; row < words.size(); ++row) {
            const auto y = rect.max.y - static_cast<float>(view.y.fraction(static_cast<double>(row))) * (rect.max.y - rect.min.y);
            list->AddLine(ImVec2(rect.min.x, y), ImVec2(rect.max.x, y), cyui::alpha(p.grid, 0.8f), cyui::dp(1));
            const auto label_y = y - ImGui::GetFontSize() - cyui::dp(3);
            const auto size = ImGui::CalcTextSize(words[row].c_str());
            list->AddRectFilled(ImVec2(rect.min.x + cyui::dp(3), label_y), ImVec2(rect.min.x + cyui::dp(7) + size.x, label_y + size.y),
                                cyui::alpha(p.bg0, 0.85f));
            list->AddText(ImVec2(rect.min.x + cyui::dp(5), label_y), cyui::categorical(static_cast<int>(row)), words[row].c_str());
        }
    };
    options.grid = false;
    const auto total = static_cast<double>(std::max<std::size_t>(1, analysis.stats.words));
    const auto height = 60.0f + 42.0f * static_cast<float>(data.rows.size());
    const auto result = draw_chart("##dispersion", state.charts[chart_dispersion], key, {{0, total}, false},
                                   {{-0.6, static_cast<double>(data.rows.size()) - 0.4}, false}, series, height,
                                   "Position in the text (words)", "Occurrences", options);
    // Word labels on the left of each row.
    if (result.hovered && result.series) {
        const auto row = static_cast<std::size_t>(result.series - 1);
        if (row < data.rows.size() && result.index < data.rows[row].size()) {
            const auto token_index = static_cast<std::size_t>(data.rows[row][result.index].x);
            std::size_t seen = 0;
            for (const auto& token : analysis.document.tokens()) {
                if (token.kind != TokenKind::word) {
                    continue;
                }
                if (seen++ == token_index) {
                    const auto [line, column] = analysis.position(token.span.begin);
                    ImGui::SetTooltip("%s  ·  %s %zu", data.words[row].c_str(), tr("Line").c_str(), line);
                    (void)column;
                    if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                        state.select(token.span);
                    }
                    break;
                }
            }
        }
    }
    if (ImGui::BeginTable("##dispersion_counts", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn(tr("Word").c_str());
        ImGui::TableSetupColumn(tr("Occurrences").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(100));
        ImGui::TableSetupColumn(tr("Spread").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(120));
        ImGui::TableHeadersRow();
        for (std::size_t row = 0; row < data.rows.size(); ++row) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            cyui::textColoured(cyui::categorical(static_cast<int>(row)), "%s", data.words[row].c_str());
            ImGui::TableNextColumn();
            unformatted(format_count(data.rows[row].size()));
            ImGui::TableNextColumn();
            // Share of the text between the first and last occurrence.
            const auto spread = data.rows[row].size() > 1
                ? (data.rows[row].back().x - data.rows[row].front().x) / total : 0.0;
            unformatted(decimal_text(spread * 100.0, 0) + " %");
        }
        ImGui::EndTable();
    }
}

void corpus_tab(State& state, const Analysis& analysis) {
    ImGui::PushTextWrapPos(0.0f);
    cyui::textDim("%s", tr("Style distance between every pair of documents of the case file and the analyzed text. "
                           "Dark cells are similar styles, bright cells different ones.").c_str());
    ImGui::PopTextWrapPos();
    std::vector<std::pair<std::string, const Document*>> documents{{tr("Analyzed text"), &analysis.document}};
    for (const auto& entry : state.case_file.documents) {
        if (entry.document && entry.sha256 != analysis.document.source().sha256) {
            documents.emplace_back(entry.author.empty() ? entry.name : entry.name + " (" + entry.author + ")", entry.document.get());
        }
    }
    if (documents.size() < 2) {
        cyui::callout(cyui::Tone::info, tr("Add documents to the case file to compare them here.").c_str());
        if (cyui::ghostButton(trLabel("Open the case file").c_str())) {
            state.go(Page::case_file);
        }
        return;
    }
    std::uint64_t key = mix_key(state.revision, documents.size());
    for (const auto& [name, document] : documents) {
        key = mix_key(key, std::hash<std::string>{}(document->source().sha256));
    }
    const auto count = static_cast<int>(documents.size());
    if (key != state.corpus_key) {
        const StyleOptions options{function_words(analysis.document.options().locale), 3};
        std::vector<StyleProfile> profiles;
        for (const auto& [name, document] : documents) {
            profiles.push_back(style_profile(*document, options));
        }
        state.corpus_matrix.assign(static_cast<std::size_t>(count * count), 0.0f);
        state.corpus_names.clear();
        for (int row = 0; row < count; ++row) {
            state.corpus_names.push_back(documents[static_cast<std::size_t>(row)].first);
            for (int column = 0; column < count; ++column) {
                const auto distance = row == column ? 0.0 : style_distance(profiles[static_cast<std::size_t>(row)],
                                                                          profiles[static_cast<std::size_t>(column)]).value_or(nan);
                state.corpus_matrix[static_cast<std::size_t>(row * count + column)] = static_cast<float>(distance);
            }
        }
        state.corpus_key = key;
    }
    float largest = 0.0f;
    for (const auto value : state.corpus_matrix) {
        if (std::isfinite(value)) {
            largest = std::max(largest, value);
        }
    }
    if (ImGui::BeginTable("##corpus_layout", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("map", ImGuiTableColumnFlags_WidthFixed, cyui::dp(320));
        ImGui::TableSetupColumn("names", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextColumn();
        const auto result = cyui::heatmap("##corpus", cyui::ArrayView<float>(state.corpus_matrix), count, count,
                                          {0.0, std::max(1e-6, static_cast<double>(largest))}, ImVec2(cyui::dp(300), cyui::dp(300)));
        if (result.row >= 0 && result.column >= 0) {
            const auto value = state.corpus_matrix[static_cast<std::size_t>(result.row * count + result.column)];
            ImGui::SetTooltip("%d. %s\n%d. %s\n%s %s", result.row + 1, state.corpus_names[static_cast<std::size_t>(result.row)].c_str(),
                              result.column + 1, state.corpus_names[static_cast<std::size_t>(result.column)].c_str(),
                              tr("Style distance").c_str(), decimal_text(value, 3).c_str());
        }
        ImGui::TableNextColumn();
        for (int index = 0; index < count; ++index) {
            cyui::textDim("%d.", index + 1);
            ImGui::SameLine();
            unformatted(state.corpus_names[static_cast<std::size_t>(index)]);
        }
        cyui::space(6);
        // The closest pairs.
        std::vector<std::tuple<float, int, int>> pairs;
        for (int row = 0; row < count; ++row) {
            for (int column = row + 1; column < count; ++column) {
                const auto value = state.corpus_matrix[static_cast<std::size_t>(row * count + column)];
                if (std::isfinite(value)) {
                    pairs.emplace_back(value, row, column);
                }
            }
        }
        std::ranges::sort(pairs);
        cyui::sectionTitle(tr("Closest pairs").c_str());
        for (std::size_t index = 0; index < std::min<std::size_t>(pairs.size(), 5); ++index) {
            const auto [value, row, column] = pairs[index];
            cyui::textDim("%d – %d", row + 1, column + 1);
            ImGui::SameLine();
            unformatted(decimal_text(value, 3));
        }
        ImGui::EndTable();
    }
    if (state.actions && state.actions->save_text) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "\"\"";
        for (const auto& name : state.corpus_names) {
            out << ",\"" << name << '"';
        }
        out << "\r\n";
        for (int row = 0; row < count; ++row) {
            out << '"' << state.corpus_names[static_cast<std::size_t>(row)] << '"';
            for (int column = 0; column < count; ++column) {
                out << ',' << state.corpus_matrix[static_cast<std::size_t>(row * count + column)];
            }
            out << "\r\n";
        }
        if (cyui::ghostButton(trLabel("Data (CSV)").c_str())) {
            save_text(state, out.str(), "CyTextLab-style-distances.csv");
        }
    }
}

} // namespace

std::string decimal_text(double value, int digits) {
    if (!std::isfinite(value)) {
        return "—";
    }
    char text[48];
    std::snprintf(text, sizeof(text), "%.*f", digits, value);
    std::string result = text;
    if (comma()) {
        std::ranges::replace(result, '.', ',');
    }
    return result;
}

SvgChart distribution_figure(const DocumentStatistics& stats, bool sentences, const DocumentStatistics* other, bool cumulative) {
    const auto width = bin_width(stats, sentences);
    const auto end = histogram_end(stats, other, sentences);
    const auto a = histogram_of(sentences ? stats.sentence_lengths : stats.word_lengths, width, end);
    SvgChart figure;
    figure.title = tr(sentences ? "Sentence length distribution" : "Word length distribution");
    figure.x_title = tr(sentences ? "Words per sentence" : "Characters per word");
    figure.y_title = tr(cumulative ? "Cumulative share (%)" : "Share (%)");
    figure.x = {{0.5, end + 0.5}, false};
    figure.decimal_comma = comma();
    double top = 1;
    if (cumulative) {
        figure.series.push_back({other ? tr("Document A") : std::string{}, a.cumulative, cyui::PlotStyle::step, {}, 0});
    } else {
        figure.series.push_back({other ? tr("Document A") : std::string{}, a.bars, cyui::PlotStyle::bars, a.bands, 0});
    }
    for (const auto& point : cumulative ? a.cumulative : a.bars) {
        top = std::max(top, point.y);
    }
    if (other) {
        const auto b = histogram_of(sentences ? other->sentence_lengths : other->word_lengths, width, end);
        figure.series.push_back({tr("Document B"), cumulative ? b.cumulative : b.bars, cyui::PlotStyle::step, {}, 1});
        for (const auto& point : cumulative ? b.cumulative : b.bars) {
            top = std::max(top, point.y);
        }
    }
    figure.y = {{0, cumulative ? 100.0 : top * 1.1}, false};
    const auto& summary = sentences ? stats.sentences : stats.words;
    figure.markers = {{summary.mean, tr("Mean") + " " + decimal_text(summary.mean, 1)},
                      {summary.median, tr("Median") + " " + decimal_text(summary.median, 1)}};
    figure.note = "n = " + format_count(summary.n) + "  ·  " + tr("SD") + " " + decimal_text(summary.sd, 2) + "  ·  Q1 " +
                  decimal_text(summary.q1, 1) + "  ·  Q3 " + decimal_text(summary.q3, 1) + "  ·  " + tr("Skewness") + " " +
                  decimal_text(summary.skewness, 2);
    return figure;
}

SvgChart zipf_figure(const DocumentStatistics& stats, const DocumentStatistics* other) {
    SvgChart figure;
    figure.title = tr("Zipf's law: frequency by rank");
    figure.x_title = tr("Rank (logarithmic)");
    figure.y_title = tr("Occurrences (logarithmic)");
    figure.decimal_comma = comma();
    auto all = stats.zipf;
    figure.series.push_back({other ? tr("Document A") : std::string{}, cyui::reducePlot(cyui::ArrayView<cyui::Point>(stats.zipf), 3000),
                             cyui::PlotStyle::points, {}, 0});
    if (other) {
        figure.series.push_back({tr("Document B"), cyui::reducePlot(cyui::ArrayView<cyui::Point>(other->zipf), 3000),
                                 cyui::PlotStyle::points, {}, 1});
        all.insert(all.end(), other->zipf.begin(), other->zipf.end());
    }
    const auto& fit = stats.zipf_fit;
    if (fit.points >= 2) {
        figure.series.push_back({tr("Fitted law"),
                                 {{1, fit.at(1)}, {static_cast<double>(stats.zipf.size()), fit.at(static_cast<double>(stats.zipf.size()))}},
                                 cyui::PlotStyle::line, {}, 3});
    }
    figure.x = {data_range(all, true, true), true};
    figure.y = {data_range(all, false, true), true};
    figure.note = tr("Zipf exponent") + " α = " + decimal_text(-fit.slope, 2) + "  ·  R² = " + decimal_text(fit.r2, 3) + "  ·  " +
                  format_count(fit.points) + " " + tr("ranks");
    return figure;
}

SvgChart heaps_figure(const DocumentStatistics& stats, const DocumentStatistics* other) {
    SvgChart figure;
    figure.title = tr("Heaps' law: vocabulary growth");
    figure.x_title = tr("Words read");
    figure.y_title = tr("Distinct words");
    figure.decimal_comma = comma();
    auto all = stats.heaps;
    figure.series.push_back({other ? tr("Document A") : std::string{}, stats.heaps, cyui::PlotStyle::line, {}, 0});
    if (other) {
        figure.series.push_back({tr("Document B"), other->heaps, cyui::PlotStyle::line, {}, 1});
        all.insert(all.end(), other->heaps.begin(), other->heaps.end());
    }
    const auto& fit = stats.heaps_fit;
    if (fit.points >= 2 && !stats.heaps.empty()) {
        std::vector<cyui::Point> line;
        for (int step = 0; step <= 60; ++step) {
            const auto x = 10.0 + (stats.heaps.back().x - 10.0) * step / 60.0;
            line.push_back({x, fit.at(x)});
        }
        figure.series.push_back({tr("Fitted law"), line, cyui::PlotStyle::line, {}, 3});
    }
    figure.x = {data_range(all, true, false, true), false};
    figure.y = {data_range(all, false, false, true), false};
    figure.note = tr("Heaps exponent") + " β = " + decimal_text(fit.slope, 2) + "  ·  R² = " + decimal_text(fit.r2, 3);
    return figure;
}

std::shared_ptr<const DocumentStatistics> statistics_of(State& state, const Analysis& analysis) {
    if (!state.document_stats || state.document_stats_revision != state.revision) {
        state.document_stats = std::make_shared<const DocumentStatistics>(document_statistics(analysis.document));
        state.document_stats_revision = state.revision;
    }
    return state.document_stats;
}

void draw_statistics(State& state, const Analysis& analysis) {
    page_header(tr("Statistics").c_str(),
                tr("Distributions, statistical laws and measures along the text, with figures ready for a report. "
                   "Wheel: zoom (Ctrl for the vertical axis) · middle button: pan · double-click: reset.").c_str());
    const auto stats = statistics_of(state, analysis);
    static constexpr const char* views[] = {"Distributions", "Zipf and Heaps", "Along the text", "Dispersion", "Corpus"};
    if (cyui::segmented("##stats_view", views, 5, &state.stats_view)) {
        state.clear_selection();
    }
    if (state.comparison && state.stats_view < 2) {
        ImGui::SameLine();
        cyui::toggleSwitch(trLabel("Compare with document B").c_str(), &state.stats_compare);
    }
    state.set_marks(mix_key(state.revision, 0x5A70), [](auto&, auto&) {});
    cyui::space(4);
    const auto other = state.stats_view < 2 ? comparison_statistics(state) : nullptr;
    switch (state.stats_view) {
        case 0: distributions_tab(state, *stats, other.get()); break;
        case 1: laws_tab(state, *stats, other.get()); break;
        case 2: along_tab(state, analysis); break;
        case 3: dispersion_tab(state, analysis); break;
        default: corpus_tab(state, analysis); break;
    }
}

} // namespace cytextlab::ui::detail
