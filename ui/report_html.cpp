#include "internal.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace cytextlab::ui::detail {
namespace {

std::string escape(std::string_view text) {
    std::string result;
    result.reserve(text.size() + 16);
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

std::string t(const char* text) { return escape(tr(text)); }

std::string decimal(double value, int digits) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.*f", digits, value);
    std::string result = text;
    if (cyui::locale() == "fr") {
        std::ranges::replace(result, '.', ',');
    }
    return result;
}

void row(std::ostringstream& out, const std::string& label, const std::string& value) {
    out << "<tr><th>" << label << "</th><td>" << value << "</td></tr>\n";
}

constexpr const char* style = R"(
body{font:11pt/1.45 "Segoe UI",Arial,sans-serif;color:#1d1f23;max-width:960px;margin:32px auto;padding:0 24px}
h1{font-size:20pt;margin:0 0 4px}h2{font-size:14pt;border-bottom:2px solid #d0d4da;padding-bottom:4px;margin-top:28px}
h3{font-size:11.5pt;margin:18px 0 6px}.meta{color:#5c636e}.mono{font-family:Consolas,"JetBrains Mono",monospace;word-break:break-all}
table{border-collapse:collapse;width:100%;margin:6px 0 12px}th,td{border:1px solid #d9dde3;padding:4px 7px;text-align:left;vertical-align:top}
th{background:#f2f4f7;font-weight:600}table.props th{width:30%}.badge{display:inline-block;padding:0 7px;border-radius:9px;font-size:9pt;font-weight:600}
.warn{background:#fff1d6;color:#7a4b00}.bad{background:#ffe0e0;color:#8a1010}.ok{background:#dff5e3;color:#145c25}.info{background:#e0ecff;color:#123f80}
.note{border-left:4px solid #7a8aa0;background:#f6f7f9;padding:8px 12px;margin:10px 0}.small{font-size:9pt;color:#5c636e}
mark{background:#ffe08a;padding:0 1px}.figure{margin:12px 0;break-inside:avoid}.figure svg{max-width:100%;height:auto}@media print{body{margin:0;max-width:none}h2{break-after:avoid}tr{break-inside:avoid}}
)";

std::string context(const Analysis& analysis, Span span) {
    const auto text = analysis.document.text();
    auto start = span.begin > 40 ? span.begin - 40 : 0;
    while (start < span.begin && (static_cast<unsigned char>(text[start]) & 0xc0) == 0x80) {
        ++start;
    }
    auto end = std::min(text.size(), span.end + 40);
    while (end > span.end && end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) {
        --end;
    }
    return escape(excerpt(text.substr(start, span.begin - start), 80)) + "<mark>" +
           escape(excerpt(text.substr(span.begin, span.end - span.begin), 80)) + "</mark>" +
           escape(excerpt(text.substr(span.end, end - span.end), 80));
}

std::string position(const Analysis& analysis, std::size_t offset) {
    const auto [line, column] = analysis.position(offset);
    return std::to_string(line) + ":" + std::to_string(column);
}

} // namespace

std::string html_report(const State& state) {
    std::ostringstream out;
    const auto& analysis = *state.analysis;
    const auto& document = analysis.document;
    const auto& source = document.source();
    const auto& file = state.case_file;
    const auto title = !file.title.empty() ? file.title : source.name.empty() ? tr("Pasted text") : source.name;
    out << "<!doctype html>\n<html lang=\"" << (cyui::locale() == "fr" ? "fr" : "en") << "\"><head><meta charset=\"utf-8\">"
        << "<title>" << escape(title) << " — CyTextLab</title><style>" << style << "</style></head><body>\n";
    out << "<header><h1>" << t("Text examination report") << "</h1><div class=\"meta\">" << escape(title) << "<br>"
        << t("Generated on") << ' ' << escape(now_text()) << " · CyTextLab · Unicode " << escape(unicode_version());
    if (!file.examiner.empty()) {
        out << " · " << t("Examiner") << ": " << escape(file.examiner);
    }
    if (!file.reference.empty()) {
        out << " · " << t("Reference") << ": " << escape(file.reference);
    }
    out << "</div></header>\n";

    // Document.
    out << "<h2>" << t("Examined document") << "</h2><table class=\"props\">\n";
    row(out, t("Name"), escape(source.name.empty() ? tr("Pasted text") : source.name));
    row(out, "SHA-256", "<span class=\"mono\">" + escape(source.sha256) + "</span>");
    row(out, t("Size"), escape(format_count(document.original_bytes().size()) + " " + tr("bytes")));
    row(out, t("Encoding"), escape(source.encoding));
    row(out, t("Extractor"), escape(source.extractor + " " + source.extractor_version));
    row(out, t("Language"), escape(document.options().locale));
    for (const auto& entry : source.metadata) {
        row(out, escape(metadata_label(entry.key)), escape(entry.value));
    }
    out << "</table>\n";
    for (const auto& warning : source.warnings) {
        out << "<div class=\"note\">" << escape(warning) << "</div>\n";
    }

    // Statistics.
    const auto& stats = analysis.stats;
    out << "<h2>" << t("Summary") << "</h2><table class=\"props\">\n";
    row(out, t("Words"), format_count(stats.words));
    row(out, t("Distinct words"), format_count(stats.unique_words));
    row(out, t("Sentences"), format_count(stats.sentences));
    row(out, t("Paragraphs"), format_count(stats.paragraphs));
    row(out, t("Characters"), format_count(stats.graphemes));
    row(out, t("Mean sentence length"), decimal(stats.sentence_lengths.mean, 1) + " " + t("words"));
    row(out, t("Type-token ratio"), decimal(stats.type_token_ratio, 3));
    if (stats.mattr) {
        row(out, t("MATTR (50 words)"), decimal(*stats.mattr, 3));
    }
    out << "</table>\n";

    // Statistics and figures.
    {
        const auto figures = document_statistics(document);
        std::optional<DocumentStatistics> other;
        if (state.comparison) {
            other = document_statistics(state.comparison->document);
        }
        const auto* b = other ? &*other : nullptr;
        out << "<h2>" << t("Statistics") << "</h2><table><tr><th></th><th>n</th><th>" << t("Mean") << "</th><th>" << t("SD")
            << "</th><th>" << t("Minimum") << "</th><th>Q1</th><th>" << t("Median") << "</th><th>Q3</th><th>" << t("Maximum")
            << "</th><th>" << t("Skewness") << "</th></tr>\n";
        const auto summary_row = [&](const std::string& label, const Summary& summary) {
            out << "<tr><td>" << escape(label) << "</td><td>" << format_count(summary.n) << "</td><td>" << decimal(summary.mean, 2) << "</td><td>"
                << decimal(summary.sd, 2) << "</td><td>" << decimal(summary.minimum, 0) << "</td><td>" << decimal(summary.q1, 1)
                << "</td><td>" << decimal(summary.median, 1) << "</td><td>" << decimal(summary.q3, 1) << "</td><td>"
                << decimal(summary.maximum, 0) << "</td><td>" << decimal(summary.skewness, 2) << "</td></tr>\n";
        };
        summary_row(tr("Word length (characters)"), figures.words);
        summary_row(tr("Sentence length (words)"), figures.sentences);
        if (b) {
            summary_row(tr("Word length (characters)") + " (B)", b->words);
            summary_row(tr("Sentence length (words)") + " (B)", b->sentences);
        }
        out << "</table>\n<div class=\"figure\">" << svg_chart(distribution_figure(figures, false, b, false)) << "</div>\n"
            << "<div class=\"figure\">" << svg_chart(distribution_figure(figures, true, b, false)) << "</div>\n"
            << "<div class=\"figure\">" << svg_chart(zipf_figure(figures, b)) << "</div>\n"
            << "<div class=\"figure\">" << svg_chart(heaps_figure(figures, b)) << "</div>\n";
    }

    // Findings.
    out << "<h2>" << t("Findings") << "</h2>\n";
    out << "<h3>" << t("Hidden and suspicious characters") << " (" << analysis.findings.size() << ")</h3>\n";
    if (analysis.findings.empty()) {
        out << "<p><span class=\"badge ok\">" << t("None") << "</span></p>\n";
    } else {
        out << "<table><tr><th>" << t("Position") << "</th><th>" << t("Type") << "</th><th>" << t("Code point")
            << "</th><th>" << t("Character name") << "</th><th>" << t("Context") << "</th></tr>\n";
        std::size_t shown = 0;
        for (const auto& finding : analysis.findings) {
            if (++shown > 300) {
                out << "<tr><td colspan=\"5\" class=\"small\">" << t("Further findings are listed in the JSON report.") << "</td></tr>";
                break;
            }
            out << "<tr><td>" << position(analysis, finding.span.begin) << "</td><td>" << t(finding_name(finding.kind))
                << "</td><td class=\"mono\">" << escape(finding_subject(document, finding)) << "</td><td>"
                << escape(finding_detail(document, finding)) << "</td><td>" << context(analysis, finding.span) << "</td></tr>\n";
        }
        out << "</table>\n";
    }
    out << "<h3>" << t("Hidden messages") << " (" << analysis.payloads.size() << ")</h3>\n";
    if (analysis.payloads.empty()) {
        out << "<p><span class=\"badge ok\">" << t("None") << "</span></p>\n";
    }
    for (const auto& payload : analysis.payloads) {
        out << "<div class=\"note\"><span class=\"badge bad\">" << position(analysis, payload.span.begin) << "</span> "
            << escape(payload.encoding) << " · " << payload.carriers << ' ' << t("invisible characters")
            << "<div class=\"mono\">" << escape(payload.decoded) << "</div></div>\n";
    }
    out << "<h3>" << t("Encoding") << "</h3>\n";
    if (analysis.anomalies.empty()) {
        out << "<p><span class=\"badge ok\">" << t("No encoding anomaly: one encoding, one kind of line ending, no lost bytes.") << "</span></p>\n";
    } else {
        out << "<table><tr><th>" << t("Anomaly") << "</th><th>" << t("Detail") << "</th><th>" << t("First position") << "</th></tr>\n";
        for (const auto& anomaly : analysis.anomalies) {
            out << "<tr><td>" << t(anomaly_name(anomaly.kind)) << "</td><td>" << escape(anomaly.detail) << "</td><td>"
                << (anomaly.spans.empty() ? std::string("—") : position(analysis, anomaly.spans.front().begin)) << "</td></tr>\n";
        }
        out << "</table>\n";
    }
    out << "<h3>" << t("Typography") << "</h3><table><tr><th>" << t("Convention") << "</th><th>" << t("Variants") << "</th></tr>\n";
    for (const auto& group : analysis.typography) {
        out << "<tr><td>" << t(group.label.c_str()) << (group.mixed ? " <span class=\"badge warn\">" + t("Mixed") + "</span>" : "")
            << "</td><td>";
        for (const auto& variant : group.variants) {
            out << t(variant.label.c_str()) << " (<span class=\"mono\">" << escape(variant.sample) << "</span>) : "
                << variant.spans.size() << "<br>";
        }
        out << "</td></tr>\n";
    }
    out << "</table>\n";
    if (!analysis.encoded.empty()) {
        out << "<h3>" << t("Encoded data") << " (" << analysis.encoded.size() << ")</h3><table><tr><th>" << t("Position")
            << "</th><th>" << t("Encoding") << "</th><th>" << t("Decoded") << "</th></tr>\n";
        for (const auto& block : analysis.encoded) {
            out << "<tr><td>" << position(analysis, block.span.begin) << "</td><td>" << escape(block.encoding)
                << "</td><td class=\"mono\">" << escape(excerpt(block.decoded, 600)) << "</td></tr>\n";
        }
        out << "</table>\n";
    }

    // Stylometry.
    if (state.style && !state.style->changes.empty()) {
        auto changes = state.style->changes;
        std::ranges::sort(changes, [](const StyleChange& a, const StyleChange& b) { return a.distance > b.distance; });
        changes.resize(std::min<std::size_t>(changes.size(), 8));
        out << "<h2>" << t("Stylometry") << "</h2><p class=\"small\">" << t("Window") << ' ' << state.style->window << ' '
            << t("words") << ", " << t("Step") << ' ' << state.style->step << "</p><table><tr><th>" << t("Line") << "</th><th>"
            << t("Distance") << "</th><th>" << t("Text after the shift") << "</th></tr>\n";
        for (const auto& change : changes) {
            out << "<tr><td>" << position(analysis, change.after.begin) << "</td><td>" << decimal(change.distance, 3)
                << "</td><td>" << escape(excerpt(document, change.after, 200)) << "</td></tr>\n";
        }
        out << "</table>\n";
    }

    // Comparison.
    if (state.comparison && state.compared) {
        const auto& result = *state.compared;
        const auto& other = state.comparison->document;
        out << "<h2>" << t("Comparison") << "</h2><table class=\"props\">\n";
        row(out, t("Document B"), escape(state.comparison_name.empty() ? tr("Pasted text") : state.comparison_name) +
                                      "<br><span class=\"mono small\">SHA-256 " + escape(other.source().sha256) + "</span>");
        row(out, t("Style distance"), result.style_distance ? decimal(*result.style_distance, 3) : "—");
        row(out, t("Shared vocabulary"), decimal(result.vocabulary_overlap * 100.0, 1) + " %");
        row(out, t("Shared passages"), std::to_string(result.passages.passages.size()) + " (" + t("of") + ' ' +
                                           std::to_string(result.min_words) + "+ " + t("words") + ")");
        row(out, t("Document A in shared passages"), decimal(result.coverage_left * 100.0, 1) + " %");
        row(out, t("Document B in shared passages"), decimal(result.coverage_right * 100.0, 1) + " %");
        row(out, t("Changed lines"), "−" + std::to_string(result.removed_lines) + " / +" + std::to_string(result.inserted_lines));
        out << "</table>\n";
        if (!result.passages.passages.empty()) {
            out << "<h3>" << t("Shared passages") << "</h3><table><tr><th>" << t("Words") << "</th><th>" << t("Line in A")
                << "</th><th>" << t("Passage") << "</th></tr>\n";
            std::size_t shown = 0;
            for (const auto& passage : result.passages.passages) {
                if (++shown > 25) {
                    break;
                }
                out << "<tr><td>" << passage.words << "</td><td>" << position(analysis, passage.left.begin) << "</td><td>"
                    << escape(excerpt(document, passage.left, 300)) << "</td></tr>\n";
            }
            out << "</table>\n";
        }
    }

    // Attribution.
    if (state.attribution && !state.attribution->ranking.empty()) {
        const auto& result = *state.attribution;
        out << "<h2>" << t("Author attribution") << "</h2><p class=\"small\">Burrows's Delta, " << result.features.size() << ' '
            << t("most frequent words") << ".</p><table><tr><th>#</th><th>" << t("Candidate author") << "</th><th>Delta</th><th>"
            << t("Cosine distance") << "</th><th>" << t("Words") << "</th></tr>\n";
        for (std::size_t index = 0; index < result.ranking.size(); ++index) {
            const auto& score = result.ranking[index];
            out << "<tr><td>" << index + 1 << "</td><td>" << escape(score.label) << "</td><td>"
                << (score.delta ? decimal(*score.delta, 3) : "—") << "</td><td>"
                << (score.cosine_distance ? decimal(*score.cosine_distance, 3) : "—") << "</td><td>" << score.words << "</td></tr>\n";
        }
        out << "</table>\n";
        for (const auto& warning : result.warnings) {
            out << "<div class=\"note\">" << t(warning.c_str()) << "</div>\n";
        }
    }

    // Tools.
    std::ostringstream tools;
    for (const auto& info : state.registry.tools()) {
        const auto* run = state.find_run(info.id);
        if (!run || run->revision != state.revision || !run->output || !run->parsed.is_object()) {
            continue;
        }
        tools << "<h3>" << escape(info.name) << "</h3><table class=\"props\">\n";
        const auto& values = run->parsed.contains("ai") && run->parsed["ai"].is_object() ? run->parsed["ai"] : run->parsed;
        for (const auto& [key, value] : values.items()) {
            if (!value.is_structured()) {
                row(tools, escape(key), escape(value.is_string() ? value.get<std::string>() : value.dump()));
            }
        }
        tools << "</table>\n";
    }
    if (!tools.str().empty()) {
        out << "<h2>" << t("Tools and detectors") << "</h2>\n" << tools.str()
            << "<p class=\"small\">" << t("A detector score is a statistical indication, never proof of authorship. Short, translated, edited or very formal texts often mislead detectors.") << "</p>\n";
    }

    // Case file.
    if (!file.documents.empty() || !file.annotations.empty() || !file.notes.empty()) {
        out << "<h2>" << t("Case file") << "</h2>\n";
        if (!file.notes.empty()) {
            out << "<div class=\"note\">" << escape(file.notes) << "</div>\n";
        }
        if (!file.documents.empty()) {
            out << "<table><tr><th>" << t("Document") << "</th><th>" << t("Role") << "</th><th>" << t("Author")
                << "</th><th>SHA-256</th><th>" << t("Integrity") << "</th></tr>\n";
            for (const auto& entry : file.documents) {
                const auto integrity = entry.status.empty() && entry.document ? "<span class=\"badge ok\">" + t("Verified") + "</span>"
                    : entry.status == "changed" ? "<span class=\"badge bad\">" + t("Modified") + "</span>"
                    : "<span class=\"badge bad\">" + escape(entry.status) + "</span>";
                out << "<tr><td>" << escape(entry.name) << "</td><td>" << t(role_name(entry.role)) << "</td><td>"
                    << escape(entry.author) << "</td><td class=\"mono small\">" << escape(entry.sha256) << "</td><td>"
                    << integrity << "</td></tr>\n";
            }
            out << "</table>\n";
        }
        if (!file.annotations.empty()) {
            out << "<h3>" << t("Annotations") << "</h3><table><tr><th>" << t("Verdict") << "</th><th>" << t("Document")
                << "</th><th>" << t("Excerpt") << "</th><th>" << t("Note") << "</th></tr>\n";
            for (const auto& note : file.annotations) {
                const auto css = note.verdict == 1 ? "warn" : note.verdict == 2 ? "ok" : "info";
                out << "<tr><td><span class=\"badge " << css << "\">" << t(verdict_name(note.verdict)) << "</span><br>"
                    << "<span class=\"small\">" << escape(note.created) << "</span></td><td>" << escape(note.document)
                    << "</td><td>" << escape(note.excerpt) << "</td><td>" << escape(note.note) << "</td></tr>\n";
            }
            out << "</table>\n";
        }
    }

    out << "<h2>" << t("Method and limits") << "</h2><p class=\"small\">"
        << t("Positions are line:column in the extracted text. Fingerprints are SHA-256 of the original file bytes. "
             "Statistical measures (style distance, attribution, detectors) are indications to weigh with other "
             "evidence, not proof. The JSON report contains every value with UTF-8 byte offsets.")
        << "</p>\n</body></html>\n";
    return out.str();
}

} // namespace cytextlab::ui::detail
