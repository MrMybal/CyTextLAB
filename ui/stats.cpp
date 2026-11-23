#include "stats.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <limits>
#include <functional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace cytextlab::ui::detail {
namespace {

double quantile(const std::vector<double>& sorted, double p) {
    if (sorted.empty()) {
        return 0.0;
    }
    const double position = p * static_cast<double>(sorted.size() - 1);
    const auto below = static_cast<std::size_t>(std::floor(position));
    const auto above = std::min(below + 1, sorted.size() - 1);
    return sorted[below] + (sorted[above] - sorted[below]) * (position - static_cast<double>(below));
}

std::size_t code_points(std::string_view text) {
    return static_cast<std::size_t>(
        std::ranges::count_if(text, [](char byte) { return (static_cast<unsigned char>(byte) & 0xc0) != 0x80; }));
}

// Common punctuation, without ICU: ASCII marks and typographic quotes, dashes and ellipses.
bool punctuation(char32_t point) {
    if (point < 0x80) {
        return point == '!' || point == '"' || point == '\'' || point == '(' || point == ')' || point == ',' ||
               point == '-' || point == '.' || point == ':' || point == ';' || point == '?' || point == '[' ||
               point == ']' || point == '/' || point == '*' || point == '&' || point == '%' || point == '#' ||
               point == '@' || point == '_' || point == '{' || point == '}';
    }
    switch (point) {
        case 0x00ab: case 0x00bb: case 0x00a1: case 0x00bf: case 0x00b7: case 0x2010: case 0x2011: case 0x2012:
        case 0x2013: case 0x2014: case 0x2015: case 0x2018: case 0x2019: case 0x201a: case 0x201c: case 0x201d:
        case 0x201e: case 0x2026: case 0x2039: case 0x203a:
            return true;
        default:
            return false;
    }
}

std::size_t punctuation_marks(std::string_view text) {
    std::size_t count{};
    for (std::size_t index = 0; index < text.size();) {
        const auto lead = static_cast<unsigned char>(text[index]);
        char32_t point = lead;
        std::size_t length = 1;
        if (lead >= 0xf0) {
            length = 4;
            point = lead & 0x07;
        } else if (lead >= 0xe0) {
            length = 3;
            point = lead & 0x0f;
        } else if (lead >= 0xc0) {
            length = 2;
            point = lead & 0x1f;
        }
        for (std::size_t next = 1; next < length && index + next < text.size(); ++next) {
            point = (point << 6) | (static_cast<unsigned char>(text[index + next]) & 0x3f);
        }
        count += punctuation(point) ? 1 : 0;
        index += length;
    }
    return count;
}

// "Nice" linear ticks covering the range: steps of 1, 2 or 5 times a power of ten.
std::vector<double> linear_ticks(cyui::Range range, int wanted) {
    std::vector<double> ticks;
    if (!range.valid()) {
        return ticks;
    }
    const double rough = range.span() / std::max(1, wanted);
    const double magnitude = std::pow(10.0, std::floor(std::log10(rough)));
    const double residual = rough / magnitude;
    const double step = (residual >= 5 ? 10 : residual >= 2 ? 5 : residual >= 1 ? 2 : 1) * magnitude;
    for (double value = std::ceil(range.min / step) * step; value <= range.max + step * 1e-9; value += step) {
        ticks.push_back(std::abs(value) < step * 1e-9 ? 0.0 : value);
    }
    return ticks;
}

std::vector<double> log_ticks(cyui::Range range) {
    std::vector<double> ticks;
    if (!range.valid() || range.min <= 0) {
        return ticks;
    }
    for (double decade = std::pow(10.0, std::floor(std::log10(range.min))); decade <= range.max * 1.0001; decade *= 10) {
        if (decade >= range.min * 0.9999) {
            ticks.push_back(decade);
        }
    }
    return ticks;
}

std::string format_value(double value, bool decimal_comma) {
    char text[32];
    const auto magnitude = std::abs(value);
    if (magnitude >= 1000 && magnitude < 1e9 && std::abs(value - std::round(value)) < 1e-9) {
        // Whole numbers keep every digit, grouped by thousands as the locale writes them.
        auto digits = std::to_string(static_cast<long long>(std::llround(magnitude)));
        const std::string separator = decimal_comma ? "\xc2\xa0" : ",";
        for (auto index = static_cast<std::ptrdiff_t>(digits.size()) - 3; index > 0; index -= 3) {
            digits.insert(static_cast<std::size_t>(index), separator);
        }
        return (value < 0 ? "-" : "") + digits;
    }
    if (magnitude >= 1e9 || (magnitude > 0 && magnitude < 0.001)) {
        std::snprintf(text, sizeof(text), "%.3g", value);
    } else {
        std::snprintf(text, sizeof(text), "%.4g", value);
    }
    std::string result = text;
    if (decimal_comma) {
        std::ranges::replace(result, '.', ',');
    }
    return result;
}

std::string escape(std::string_view text) {
    std::string result;
    for (const char c : text) {
        switch (c) {
            case '&': result += "&amp;"; break;
            case '<': result += "&lt;"; break;
            case '>': result += "&gt;"; break;
            case '"': result += "&quot;"; break;
            default: result += c; break;
        }
    }
    return result;
}

// A print-friendly categorical palette (colour-blind safe, Okabe–Ito).
constexpr const char* print_colours[] = {"#0072B2", "#E69F00", "#009E73", "#D55E00", "#CC79A7", "#56B4E9", "#000000"};

} // namespace

Summary summarize(std::vector<double> values) {
    Summary summary;
    std::erase_if(values, [](double value) { return !std::isfinite(value); });
    summary.n = values.size();
    if (values.empty()) {
        return summary;
    }
    std::ranges::sort(values);
    double sum = 0.0;
    for (const auto value : values) {
        sum += value;
    }
    summary.mean = sum / static_cast<double>(values.size());
    double m2 = 0.0;
    double m3 = 0.0;
    for (const auto value : values) {
        const auto d = value - summary.mean;
        m2 += d * d;
        m3 += d * d * d;
    }
    const auto n = static_cast<double>(values.size());
    summary.sd = values.size() > 1 ? std::sqrt(m2 / (n - 1.0)) : 0.0;
    const auto population = m2 / n;
    summary.skewness = population > 0 ? (m3 / n) / std::pow(population, 1.5) : 0.0;
    summary.minimum = values.front();
    summary.maximum = values.back();
    summary.q1 = quantile(values, 0.25);
    summary.median = quantile(values, 0.5);
    summary.q3 = quantile(values, 0.75);
    return summary;
}

double PowerFit::at(double x) const { return std::pow(10.0, intercept + slope * std::log10(x)); }

PowerFit fit_power(const std::vector<cyui::Point>& points) {
    PowerFit fit;
    double sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0;
    std::size_t n = 0;
    for (const auto& point : points) {
        if (!(point.x > 0) || !(point.y > 0)) {
            continue;
        }
        const auto x = std::log10(point.x);
        const auto y = std::log10(point.y);
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
        syy += y * y;
        ++n;
    }
    fit.points = n;
    if (n < 2) {
        return fit;
    }
    const auto count = static_cast<double>(n);
    const auto denominator = count * sxx - sx * sx;
    if (std::abs(denominator) < 1e-12) {
        return fit;
    }
    fit.slope = (count * sxy - sx * sy) / denominator;
    fit.intercept = (sy - fit.slope * sx) / count;
    const auto total = syy - sy * sy / count;
    double residual = 0.0;
    for (const auto& point : points) {
        if (point.x > 0 && point.y > 0) {
            const auto error = std::log10(point.y) - (fit.intercept + fit.slope * std::log10(point.x));
            residual += error * error;
        }
    }
    fit.r2 = total > 0 ? 1.0 - residual / total : 1.0;
    return fit;
}

DocumentStatistics document_statistics(const Document& document) {
    DocumentStatistics result;
    const auto& tokens = document.tokens();
    std::unordered_map<std::string_view, std::size_t> counts;
    std::unordered_set<std::string_view> seen;
    std::size_t words = 0;
    for (const auto& token : tokens) {
        if (token.kind != TokenKind::word) {
            continue;
        }
        ++words;
        result.word_lengths.push_back(static_cast<double>(code_points(document.view(token.span))));
        ++counts[token.normalized];
    }
    result.tokens = words;
    // Sentence lengths in words, as in the overview.
    std::size_t token = 0;
    for (const auto& sentence : document.sentences()) {
        while (token < tokens.size() && tokens[token].span.begin < sentence.begin) {
            ++token;
        }
        std::size_t count = 0;
        while (token < tokens.size() && tokens[token].span.end <= sentence.end) {
            ++count;
            ++token;
        }
        if (count) {
            result.sentence_lengths.push_back(static_cast<double>(count));
        }
    }
    result.words = summarize(result.word_lengths);
    result.sentences = summarize(result.sentence_lengths);

    std::vector<std::size_t> frequency;
    frequency.reserve(counts.size());
    for (const auto& [word, count] : counts) {
        frequency.push_back(count);
    }
    std::ranges::sort(frequency, std::greater<>());
    std::vector<cyui::Point> fitted;
    for (std::size_t rank = 0; rank < frequency.size(); ++rank) {
        const cyui::Point point{static_cast<double>(rank + 1), static_cast<double>(frequency[rank])};
        result.zipf.push_back(point);
        if (frequency[rank] >= 2 && rank < 1000) {
            fitted.push_back(point);
        }
    }
    result.zipf_fit = fit_power(fitted);

    seen.clear();
    const auto step = std::max<std::size_t>(1, words / 2000);
    std::size_t read = 0;
    for (const auto& item : tokens) {
        if (item.kind != TokenKind::word) {
            continue;
        }
        ++read;
        seen.insert(item.normalized);
        if (read % step == 0 || read == words) {
            result.heaps.push_back({static_cast<double>(read), static_cast<double>(seen.size())});
        }
    }
    std::vector<cyui::Point> heaps_fit;
    for (const auto& point : result.heaps) {
        if (point.x >= 10) {
            heaps_fit.push_back(point);
        }
    }
    result.heaps_fit = fit_power(heaps_fit);
    return result;
}

WindowSeries window_series(const Document& document, std::size_t window, const std::vector<std::string>& function_words) {
    WindowSeries result;
    result.window = window;
    std::vector<const Token*> words;
    for (const auto& token : document.tokens()) {
        if (token.kind == TokenKind::word) {
            words.push_back(&token);
        }
    }
    if (window < 10 || words.size() < window) {
        return result;
    }
    const std::unordered_set<std::string> function(function_words.begin(), function_words.end());
    const auto& sentences = document.sentences();
    const auto step = std::max<std::size_t>(1, window / 4);
    for (std::size_t first = 0; first + window <= words.size(); first += step) {
        std::unordered_set<std::string_view> distinct;
        double letters = 0;
        std::size_t grammatical = 0;
        for (std::size_t index = first; index < first + window; ++index) {
            const auto* token = words[index];
            distinct.insert(token->normalized);
            letters += static_cast<double>(code_points(document.view(token->span)));
            grammatical += function.contains(token->normalized) ? 1 : 0;
        }
        const Span span{words[first]->span.begin, words[first + window - 1]->span.end};
        const auto centre = static_cast<double>(first) + static_cast<double>(window) / 2.0;
        const auto count = static_cast<double>(window);
        result.diversity.push_back({centre, static_cast<double>(distinct.size()) / count});
        result.word_length.push_back({centre, letters / count});
        result.punctuation.push_back({centre, 100.0 * static_cast<double>(punctuation_marks(document.view(span))) / count});
        result.function_words.push_back({centre, 100.0 * static_cast<double>(grammatical) / count});
        // Mean length of the sentences that start in the window.
        double sentence_words = 0;
        std::size_t sentence_count = 0;
        const auto first_sentence = std::lower_bound(sentences.begin(), sentences.end(), span.begin,
                                                     [](const Span& sentence, std::size_t value) { return sentence.begin < value; });
        for (auto sentence = first_sentence; sentence != sentences.end() && sentence->begin < span.end; ++sentence) {
            const auto by_begin = [](const Token* token, std::size_t value) { return token->span.begin < value; };
            const auto a = std::lower_bound(words.begin(), words.end(), sentence->begin, by_begin);
            const auto b = std::lower_bound(a, words.end(), sentence->end, by_begin);
            if (b > a) {
                sentence_words += static_cast<double>(b - a);
                ++sentence_count;
            }
        }
        result.sentence_length.push_back(
            {centre, sentence_count ? sentence_words / static_cast<double>(sentence_count) : std::numeric_limits<double>::quiet_NaN()});
        result.spans.push_back(span);
    }
    return result;
}

Dispersion dispersion(const Document& document, const std::vector<std::string>& words) {
    Dispersion result;
    std::vector<std::string> keys;
    for (const auto& word : words) {
        const auto probe = Document::from_text(word, document.options());
        if (probe.tokens().empty()) {
            continue;
        }
        keys.push_back(probe.tokens().front().normalized);
        result.words.push_back(std::string(probe.view(probe.tokens().front().span)));
    }
    result.rows.resize(keys.size());
    std::size_t index = 0;
    for (const auto& token : document.tokens()) {
        if (token.kind != TokenKind::word) {
            continue;
        }
        for (std::size_t row = 0; row < keys.size(); ++row) {
            if (token.normalized == keys[row]) {
                result.rows[row].push_back({static_cast<double>(index), static_cast<double>(row)});
            }
        }
        ++index;
    }
    return result;
}

cyui::Range data_range(const std::vector<cyui::Point>& points, bool along_x, bool logarithmic, bool from_zero) {
    double low = std::numeric_limits<double>::infinity();
    double high = -std::numeric_limits<double>::infinity();
    for (const auto& point : points) {
        const auto value = along_x ? point.x : point.y;
        if (!std::isfinite(value) || (logarithmic && value <= 0)) {
            continue;
        }
        low = std::min(low, value);
        high = std::max(high, value);
    }
    if (!std::isfinite(low)) {
        return logarithmic ? cyui::Range{1, 10} : cyui::Range{0, 1};
    }
    if (logarithmic) {
        return {std::pow(10.0, std::floor(std::log10(low))), std::pow(10.0, std::ceil(std::log10(high * 1.0001)))};
    }
    if (from_zero) {
        low = std::min(low, 0.0);
    }
    if (high <= low) {
        high = low + 1;
    }
    const auto margin = (high - low) * 0.05;
    return {from_zero && low == 0.0 ? 0.0 : low - margin, high + margin};
}

std::string svg_chart(const SvgChart& chart, int width, int height) {
    const double left = 64, right = 16, top = chart.title.empty() ? 16 : 40, bottom = chart.note.empty() ? 48 : 66;
    const double plot_width = width - left - right;
    const double plot_height = height - top - bottom;
    const auto sx = [&](double x) { return left + chart.x.fraction(x) * plot_width; };
    const auto sy = [&](double y) { return top + (1.0 - chart.y.fraction(y)) * plot_height; };
    static std::atomic<unsigned> figures{};
    const auto clip = "cytextlab-plot-" + std::to_string(++figures);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " << width << ' ' << height << "\" width=\"" << width
        << "\" height=\"" << height << "\" font-family=\"Segoe UI, Arial, sans-serif\" font-size=\"11\">\n";
    out << "<rect width=\"100%\" height=\"100%\" fill=\"#ffffff\"/>\n";
    if (!chart.title.empty()) {
        out << "<text x=\"" << left << "\" y=\"22\" font-size=\"13\" font-weight=\"600\" fill=\"#1d1f23\">"
            << escape(chart.title) << "</text>\n";
    }
    out << "<defs><clipPath id=\"" << clip << "\"><rect x=\"" << left << "\" y=\"" << top << "\" width=\"" << plot_width
        << "\" height=\"" << plot_height << "\"/></clipPath></defs>\n";
    const auto x_ticks = chart.x.logarithmic ? log_ticks(chart.x.range) : linear_ticks(chart.x.range, 6);
    const auto y_ticks = chart.y.logarithmic ? log_ticks(chart.y.range) : linear_ticks(chart.y.range, 5);
    for (const auto tick : x_ticks) {
        const auto x = sx(tick);
        out << "<line x1=\"" << x << "\" y1=\"" << top << "\" x2=\"" << x << "\" y2=\"" << top + plot_height
            << "\" stroke=\"#e3e6ea\"/>\n<text x=\"" << x << "\" y=\"" << top + plot_height + 15
            << "\" text-anchor=\"middle\" fill=\"#4a5058\">" << escape(format_value(tick, chart.decimal_comma)) << "</text>\n";
    }
    for (const auto tick : y_ticks) {
        const auto y = sy(tick);
        out << "<line x1=\"" << left << "\" y1=\"" << y << "\" x2=\"" << left + plot_width << "\" y2=\"" << y
            << "\" stroke=\"#e3e6ea\"/>\n<text x=\"" << left - 6 << "\" y=\"" << y + 4
            << "\" text-anchor=\"end\" fill=\"#4a5058\">" << escape(format_value(tick, chart.decimal_comma)) << "</text>\n";
    }
    out << "<g clip-path=\"url(#" << clip << ")\">\n";
    for (const auto& series : chart.series) {
        const auto* colour = print_colours[static_cast<std::size_t>(std::max(0, series.colour)) % std::size(print_colours)];
        if (series.style == cyui::PlotStyle::bars) {
            const auto base = sy(chart.y.logarithmic ? chart.y.range.min : std::max(0.0, chart.y.range.min));
            for (std::size_t index = 0; index < series.points.size(); ++index) {
                const auto& point = series.points[index];
                double a = sx(point.x - 0.4);
                double b = sx(point.x + 0.4);
                if (index < series.bands.size()) {
                    a = sx(series.bands[index].min);
                    b = sx(series.bands[index].max);
                }
                const auto y = sy(point.y);
                out << "<rect x=\"" << std::min(a, b) + 0.5 << "\" y=\"" << std::min(y, base) << "\" width=\""
                    << std::max(0.5, std::abs(b - a) - 1) << "\" height=\"" << std::abs(base - y) << "\" fill=\"" << colour
                    << "\" fill-opacity=\"0.75\"/>\n";
            }
            continue;
        }
        if (series.style == cyui::PlotStyle::points) {
            for (const auto& point : series.points) {
                if (std::isfinite(point.x) && std::isfinite(point.y) && (!chart.x.logarithmic || point.x > 0) &&
                    (!chart.y.logarithmic || point.y > 0)) {
                    out << "<circle cx=\"" << sx(point.x) << "\" cy=\"" << sy(point.y) << "\" r=\"2\" fill=\"" << colour << "\"/>\n";
                }
            }
            continue;
        }
        out << "<polyline fill=\"none\" stroke=\"" << colour << "\" stroke-width=\"1.6\" points=\"";
        bool first = true;
        double previous_y = 0;
        for (const auto& point : series.points) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || (chart.x.logarithmic && point.x <= 0) ||
                (chart.y.logarithmic && point.y <= 0)) {
                continue;
            }
            if (series.style == cyui::PlotStyle::step && !first) {
                out << sx(point.x) << ',' << previous_y << ' ';
            }
            out << sx(point.x) << ',' << sy(point.y) << ' ';
            previous_y = sy(point.y);
            first = false;
        }
        out << "\"/>\n";
    }
    for (std::size_t index = 0; index < chart.markers.size(); ++index) {
        const auto& marker = chart.markers[index];
        const auto x = sx(marker.x);
        out << "<line x1=\"" << x << "\" y1=\"" << top << "\" x2=\"" << x << "\" y2=\"" << top + plot_height
            << "\" stroke=\"#1d1f23\" stroke-dasharray=\"4 3\"/>\n<text x=\"" << x + 3 << "\" y=\"" << top + 14 + 13.0 * static_cast<double>(index)
            << "\" fill=\"#1d1f23\">" << escape(marker.label) << "</text>\n";
    }
    out << "</g>\n<rect x=\"" << left << "\" y=\"" << top << "\" width=\"" << plot_width << "\" height=\"" << plot_height
        << "\" fill=\"none\" stroke=\"#9aa1ab\"/>\n";
    out << "<text x=\"" << left + plot_width / 2 << "\" y=\"" << top + plot_height + 32
        << "\" text-anchor=\"middle\" fill=\"#1d1f23\">" << escape(chart.x_title) << "</text>\n";
    out << "<text transform=\"translate(14 " << top + plot_height / 2 << ") rotate(-90)\" text-anchor=\"middle\" fill=\"#1d1f23\">"
        << escape(chart.y_title) << "</text>\n";
    // The legend sits on the title row, right-aligned, clear of the plot and its markers.
    double legend_width = 0;
    for (const auto& series : chart.series) {
        if (!series.label.empty()) {
            legend_width += 24 + 6.2 * static_cast<double>(series.label.size());
        }
    }
    double legend_x = left + plot_width - legend_width;
    const double legend_y = top - 22;
    for (const auto& series : chart.series) {
        if (series.label.empty()) {
            continue;
        }
        const auto* colour = print_colours[static_cast<std::size_t>(std::max(0, series.colour)) % std::size(print_colours)];
        out << "<rect x=\"" << legend_x << "\" y=\"" << legend_y + 6 << "\" width=\"10\" height=\"10\" fill=\"" << colour
            << "\"/>\n<text x=\"" << legend_x + 14 << "\" y=\"" << legend_y + 15 << "\" fill=\"#1d1f23\">" << escape(series.label)
            << "</text>\n";
        legend_x += 24 + 6.2 * static_cast<double>(series.label.size());
    }
    if (!chart.note.empty()) {
        out << "<text x=\"" << left << "\" y=\"" << height - 10 << "\" fill=\"#4a5058\">" << escape(chart.note) << "</text>\n";
    }
    out << "</svg>\n";
    return out.str();
}

} // namespace cytextlab::ui::detail
