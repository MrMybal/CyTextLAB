#pragma once

#include "cytextlab/text.hpp"

#include <cyui/modules/Plots.h>

#include <optional>
#include <string>
#include <vector>

namespace cytextlab::ui::detail {

// Descriptive statistics of a sample (quartiles by linear interpolation, sample standard deviation).
struct Summary {
    std::size_t n{};
    double mean{};
    double sd{};
    double minimum{};
    double q1{};
    double median{};
    double q3{};
    double maximum{};
    double skewness{};
};
[[nodiscard]] Summary summarize(std::vector<double> values);

// log10(y) = intercept + slope * log10(x), by least squares.
struct PowerFit {
    double slope{};
    double intercept{};
    double r2{};
    std::size_t points{};
    [[nodiscard]] double at(double x) const;
};
[[nodiscard]] PowerFit fit_power(const std::vector<cyui::Point>& points);

struct DocumentStatistics {
    std::vector<double> word_lengths;      // code points per word
    std::vector<double> sentence_lengths;  // words per sentence
    Summary words;
    Summary sentences;
    std::vector<cyui::Point> zipf;         // rank, occurrences
    PowerFit zipf_fit;                     // over ranks with at least two occurrences, up to 1,000
    std::vector<cyui::Point> heaps;        // words read, distinct words (sampled)
    PowerFit heaps_fit;
    std::size_t tokens{};
};
[[nodiscard]] DocumentStatistics document_statistics(const Document& document);

// Measures over sliding windows of words, for the "along the text" charts.
struct WindowSeries {
    std::vector<cyui::Point> diversity;     // distinct / words in the window
    std::vector<cyui::Point> word_length;   // mean code points per word
    std::vector<cyui::Point> sentence_length;
    std::vector<cyui::Point> punctuation;   // marks per 100 words
    std::vector<cyui::Point> function_words; // share of function words, in %
    std::vector<Span> spans;                // byte span of each window, same order
    std::size_t window{};
};
[[nodiscard]] WindowSeries window_series(const Document& document, std::size_t window,
                                         const std::vector<std::string>& function_words);

// Token indices of each word (normalized like the document's tokens).
struct Dispersion {
    std::vector<std::string> words;
    std::vector<std::vector<cyui::Point>> rows; // x = token index, y = row
};
[[nodiscard]] Dispersion dispersion(const Document& document, const std::vector<std::string>& words);

// A static chart for reports, as standalone SVG.
struct SvgSeries {
    std::string label;
    std::vector<cyui::Point> points;
    cyui::PlotStyle style{cyui::PlotStyle::line};
    std::vector<cyui::Range> bands; // bars: left/right edges
    int colour{};
};
struct SvgMarker {
    double x{};
    std::string label;
};
struct SvgChart {
    std::string title;
    std::string x_title;
    std::string y_title;
    cyui::Axis x;
    cyui::Axis y;
    std::vector<SvgSeries> series;
    std::vector<SvgMarker> markers;
    std::string note; // a line under the chart, e.g. a fitted law
    bool decimal_comma{};
};
[[nodiscard]] std::string svg_chart(const SvgChart& chart, int width = 720, int height = 360);

// Axis ranges that frame the data, with a margin; logarithmic axes keep positive bounds.
[[nodiscard]] cyui::Range data_range(const std::vector<cyui::Point>& points, bool along_x, bool logarithmic,
                                     bool from_zero = false);

} // namespace cytextlab::ui::detail
