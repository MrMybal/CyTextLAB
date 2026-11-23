#include "cytextlab/report.hpp"

#include <unicode/utf8.h>
#include <unicode/uvernum.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstdint>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace cytextlab {
namespace {

void quoted(std::ostream& out, std::string_view text) {
    static constexpr std::string_view hex = "0123456789abcdef";
    out << '"';
    const auto* bytes = reinterpret_cast<const uint8_t*>(text.data());
    const auto length = static_cast<int32_t>(std::min<std::size_t>(text.size(), INT32_MAX));
    for (int32_t index = 0; index < length;) {
        const auto start = index;
        UChar32 point;
        U8_NEXT(bytes, index, length, point);
        if (point < 0) {
            // Names and locators come from callers and extractors: keep the JSON valid UTF-8.
            out << "\\ufffd";
            continue;
        }
        const auto ch = static_cast<unsigned char>(text[static_cast<std::size_t>(start)]);
        if (ch == '"' || ch == '\\') {
            out << '\\' << static_cast<char>(ch);
        } else if (point < 0x20) {
            out << "\\u00" << hex[ch >> 4] << hex[ch & 0x0f];
        } else {
            out.write(text.data() + start, index - start);
        }
    }
    out << '"';
}

void span(std::ostream& out, Span value) { out << '[' << value.begin << ',' << value.end << ']'; }

void distribution(std::ostream& out, const Distribution& value) {
    out << "{\"count\":" << value.count << ",\"minimum\":" << value.minimum << ",\"maximum\":" << value.maximum
        << ",\"mean\":" << value.mean << ",\"median\":" << value.median
        << ",\"standard_deviation\":" << value.standard_deviation << '}';
}

void number(std::ostream& out, std::optional<double> value) {
    if (value && std::isfinite(*value)) {
        out << *value;
    } else {
        out << "null";
    }
}

std::ostringstream stream() {
    std::ostringstream result;
    result.imbue(std::locale::classic());
    result << std::setprecision(std::numeric_limits<double>::max_digits10);
    return result;
}

} // namespace

std::string report_json(const Document& document, const ReportOptions& options, const AiAssessment* assessment) {
    auto out = stream();
    const auto& source = document.source();
    const auto stats = statistics(document, options.mattr_window);
    out << "{\"schema_version\":1,\"engine\":{\"cytextlab\":\"" CYTEXTLAB_VERSION
        "\",\"icu\":\"" U_ICU_VERSION "\",\"unicode\":";
    quoted(out, unicode_version());
    out << "},\"source\":{\"name\":";
    quoted(out, source.name);
    out << ",\"sha256\":";
    quoted(out, source.sha256);
    out << ",\"encoding\":";
    quoted(out, source.encoding);
    out << ",\"extractor\":";
    quoted(out, source.extractor);
    out << ",\"extractor_version\":";
    quoted(out, source.extractor_version);
    out << ",\"locations\":[";
    const char* separator = "";
    for (const auto& location : source.locations) {
        out << separator << "{\"span\":";
        span(out, location.span);
        out << ",\"locator\":";
        quoted(out, location.locator);
        out << '}';
        separator = ",";
    }
    out << "],\"metadata\":[";
    separator = "";
    for (const auto& entry : source.metadata) {
        out << separator << "{\"key\":";
        quoted(out, entry.key);
        out << ",\"value\":";
        quoted(out, entry.value);
        out << '}';
        separator = ",";
    }
    out << "],\"warnings\":[";
    separator = "";
    for (const auto& warning : source.warnings) {
        out << separator;
        quoted(out, warning);
        separator = ",";
    }
    out << "]},\"parameters\":{\"offset_unit\":\"utf8_bytes\",\"locale\":";
    quoted(out, document.options().locale);
    out << ",\"format\":\"" << (document.options().format == TextFormat::markdown ? "markdown" : "plain")
        << "\",\"mattr_window\":" << options.mattr_window << ",\"frequency_limit\":" << options.frequency.limit
        << ",\"min_count\":" << options.frequency.min_count << ",\"case_sensitive\":"
        << (options.frequency.case_sensitive ? "true" : "false") << ",\"exclude\":[";
    separator = "";
    for (const auto& entry : options.frequency.exclude) {
        out << separator;
        quoted(out, entry);
        separator = ",";
    }
    out << "]},\"statistics\":{\"bytes\":" << stats.bytes << ",\"code_points\":" << stats.code_points
        << ",\"graphemes\":" << stats.graphemes << ",\"words\":" << stats.words << ",\"unique_words\":"
        << stats.unique_words << ",\"sentences\":" << stats.sentences << ",\"paragraphs\":" << stats.paragraphs
        << ",\"punctuation\":" << stats.punctuation << ",\"type_token_ratio\":" << stats.type_token_ratio
        << ",\"mattr\":";
    number(out, stats.mattr);
    out << ",\"word_lengths\":";
    distribution(out, stats.word_lengths);
    out << ",\"sentence_lengths\":";
    distribution(out, stats.sentence_lengths);
    out << "},\"frequencies\":[";
    separator = "";
    for (const auto& row : frequencies(document, options.frequency)) {
        out << separator << "{\"term\":";
        quoted(out, row.term);
        out << ",\"count\":" << row.count << ",\"per_thousand\":" << row.per_thousand << '}';
        separator = ",";
    }
    out << "],\"blocks\":[";
    separator = "";
    static constexpr std::array block_names{"paragraph", "heading", "list_item", "quotation", "code"};
    for (const auto& block : document.blocks()) {
        out << separator << "{\"kind\":\"" << block_names.at(static_cast<std::size_t>(block.kind)) << "\",\"span\":";
        span(out, block.span);
        out << ",\"level\":" << block.level << '}';
        separator = ",";
    }
    out << ']';
    if (options.include_unicode_findings) {
        static constexpr std::array names{"control", "bidi_control", "invisible", "unusual_space", "mixed_scripts", "confusable"};
        out << ",\"unicode_findings\":[";
        separator = "";
        for (const auto& item : inspect_unicode(document)) {
            out << separator << "{\"kind\":\"" << names.at(static_cast<std::size_t>(item.kind)) << "\",\"span\":";
            span(out, item.span);
            out << ",\"code_point\":" << static_cast<std::uint32_t>(item.code_point);
            if (item.related) {
                out << ",\"related\":";
                span(out, *item.related);
            }
            out << '}';
            separator = ",";
        }
        out << ']';
    }
    if (assessment) {
        static constexpr std::array labels{"detected", "not_detected", "indeterminate"};
        out << ",\"ai\":{\"signal\":\"" << labels.at(static_cast<std::size_t>(assessment->signal)) << "\",\"score\":";
        number(out, assessment->score);
        out << ",\"threshold\":";
        number(out, assessment->threshold);
        out << ",\"evaluated_words\":" << assessment->evaluated_words << ",\"model_id\":";
        quoted(out, assessment->model_id);
        out << ",\"model_version\":";
        quoted(out, assessment->model_version);
        out << ",\"reason\":";
        quoted(out, assessment->reason);
        out << '}';
    }
    if (options.include_text) {
        out << ",\"text\":";
        quoted(out, document.text());
    }
    out << "}\n";
    return std::move(out).str();
}

std::string frequencies_csv(std::span<const Frequency> frequencies) {
    auto out = stream();
    out << "term,count,per_thousand\r\n";
    for (const auto& row : frequencies) {
        out << '"';
        for (const char c : row.term) {
            if (c == '"') {
                out << '"';
            }
            out << c;
        }
        out << "\"," << row.count << ',' << row.per_thousand << "\r\n";
    }
    return std::move(out).str();
}

} // namespace cytextlab
