#pragma once

#include "cytextlab/ui.hpp"

#include "cytextlab/attribution.hpp"
#include "cytextlab/corpus.hpp"
#include "cytextlab/extract.hpp"
#include "cytextlab/forensics.hpp"
#include "cytextlab/report.hpp"
#include "stats.hpp"

#include <cyui/Core.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace cytextlab::ui::detail {

using cyui::tr;
using cyui::trLabel;

// ---- Background work ---------------------------------------------------------------------------

// One background computation. A result whose revision no longer matches is dropped.
template <class T>
class Task {
public:
    template <class Work>
    void start(std::size_t revision, Work&& work) {
        revision_ = revision;
        future_ = std::async(std::launch::async, std::forward<Work>(work));
    }
    [[nodiscard]] bool running() const noexcept { return future_.valid(); }
    [[nodiscard]] std::size_t revision() const noexcept { return revision_; }

    // True when a current result or error was collected this frame.
    bool poll(std::size_t current, std::optional<T>& value, std::string& error) {
        if (!future_.valid() || future_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return false;
        }
        try {
            auto result = future_.get();
            if (revision_ == current) {
                value = std::move(result);
                error.clear();
                return true;
            }
        } catch (const std::exception& failure) {
            if (revision_ == current) {
                value.reset();
                error = failure.what();
                return true;
            }
        }
        return false;
    }

private:
    std::future<T> future_;
    std::size_t revision_{};
};

// ---- Analysis ----------------------------------------------------------------------------------

inline constexpr std::size_t finding_kinds = 6;

struct Analysis {
    explicit Analysis(Document input);

    Document document;
    TextStatistics stats;
    std::vector<Frequency> words; // every word, most frequent first
    std::vector<UnicodeFinding> findings;
    std::array<std::size_t, finding_kinds> finding_counts{};
    std::vector<std::size_t> sentence_words; // tokens per sentence
    std::vector<std::size_t> line_starts;    // byte offset of each line
    std::size_t hapax{};
    std::vector<HiddenPayload> payloads;
    std::vector<EncodingAnomaly> anomalies;
    std::vector<TypographyGroup> typography;
    std::vector<EncodedBlock> encoded;
    double milliseconds{};

    // One-based line and column (in code points) of a byte offset.
    [[nodiscard]] std::pair<std::size_t, std::size_t> position(std::size_t offset) const;
};

struct Comparison {
    Document document;
};

struct ComparisonResult {
    DiffResult lines;
    DiffResult words;
    SharedPassages passages;
    std::optional<double> style_distance;
    std::vector<KeyTerm> key_terms;
    std::size_t removed_lines{};
    std::size_t inserted_lines{};
    std::size_t removed_words{};
    std::size_t inserted_words{};
    double vocabulary_overlap{};
    double coverage_left{};
    double coverage_right{};
    std::size_t min_words{};
};

struct StyleResult {
    StyleProfile profile;
    std::vector<StyleChange> changes;
    std::size_t window{};
    std::size_t step{};
};

struct ToolRun {
    Task<std::string> task;
    std::optional<std::string> output;
    std::string error;
    nlohmann::json parsed;
    std::size_t revision{};
};

// ---- Text viewer -------------------------------------------------------------------------------

struct TextMark {
    Span span;
    ImU32 colour{};
    std::string note; // hover text, may be empty
};

struct TextRow {
    std::size_t begin{};
    std::size_t end{};
    std::size_t line{};
    bool first{};
};

struct TextViewState {
    const char* data{};
    std::size_t size{};
    float width{-1.0f};
    float font_size{};
    bool mono{};
    std::vector<TextRow> rows;
    std::optional<Span> selection;
    std::optional<Span> secondary;
    std::optional<std::size_t> caret;
    bool reveal{};

    void select(Span span, std::optional<Span> related = std::nullopt) {
        selection = span;
        secondary = related;
        caret = span.begin;
        reveal = true;
    }
};

struct TextViewResult {
    std::optional<std::size_t> clicked;
    bool annotate{}; // the person chose to annotate the selection
};

// Draws read-only wrapped text with line numbers, marks (sorted by begin) and the selection.
TextViewResult text_view(const char* id, TextViewState& state, std::string_view text, std::span<const TextMark> marks,
                         ImVec2 size);

// ---- Workspace state ----------------------------------------------------------------------------

enum class Page : int {
    case_file, source, overview, statistics, frequencies, concordance, structure, unicode, stylometry, attribution,
    comparison, crypto, ai, tools, count
};

// ---- Case file ---------------------------------------------------------------------------------------

enum class DocumentRole : int { questioned, candidate, reference, other };
enum class Verdict : int { to_check, relevant, false_positive };

struct CaseDocument {
    std::filesystem::path path; // empty for pasted text kept in the case file
    std::string name;
    std::string sha256;
    int role{static_cast<int>(DocumentRole::other)};
    std::string author;
    std::string note;
    std::string inline_text;
    std::shared_ptr<const Document> document;
    std::string status; // empty when verified, else "changed", "missing" or an error
    std::string added;
};

struct Annotation {
    std::uint64_t id{};
    std::string sha256;
    std::string document;
    Span span;
    std::string excerpt;
    int verdict{};
    std::string note;
    std::string context; // where it was made: "Hidden characters", "Concordance"...
    std::string created;
};

struct CaseFile {
    std::string title;
    std::string reference;
    std::string examiner;
    std::string notes;
    std::string created;
    std::vector<CaseDocument> documents;
    std::vector<Annotation> annotations;
    std::filesystem::path path;
    bool dirty{};
    std::uint64_t next_id{1};
    std::size_t revision{};
};

// A zoomable chart and the view it returns to on a double click.
struct Chart {
    cyui::PlotState state;
    cyui::Axis x;
    cyui::Axis y;
    std::uint64_t key{~0ull};
};

enum ChartId : std::size_t {
    chart_word_lengths, chart_sentence_lengths, chart_zipf, chart_heaps, chart_diversity, chart_word_length,
    chart_sentence_length, chart_punctuation, chart_function_words, chart_dispersion, chart_style, chart_count
};

struct CryptoCache {
    std::uint64_t key{~0ull};
    LetterStatistics letters;
    std::vector<Decryption> caesar;
    std::vector<KeyLength> lengths;
};

enum class ViewerSide { left, right };

struct State {
    explicit State(const ToolRegistry& registry) : registry(registry) {}

    const ToolRegistry& registry;
    const WorkspaceActions* actions{};

    // Source text and its analysis.
    std::string text;
    bool source_unsaved{};
    DocumentOptions options;
    std::string source_name;
    std::string error;
    std::shared_ptr<const Analysis> analysis;
    bool stale{}; // the text changed after the analysis
    std::size_t revision{};
    Task<std::shared_ptr<const Analysis>> analysis_task;
    std::string pending_name;
    std::filesystem::path source_path;  // the analyzed file, empty for pasted text
    std::filesystem::path pending_path;
    bool comparison_unsaved{};

    // Navigation.
    Page page{Page::source};
    bool show_viewer{true};
    bool editing{true};

    // Evidence viewer.
    TextViewState viewer;
    TextViewState viewer_right;
    ViewerSide viewer_side{ViewerSide::left};
    std::vector<TextMark> marks;
    std::vector<TextMark> marks_right;
    std::uint64_t marks_key{~0ull};
    int mark_cursor{-1};

    // Frequencies.
    int frequency_mode{};
    bool frequency_case{};
    bool frequency_hide_function{};
    int frequency_min{1};
    std::array<char, 128> frequency_filter{};
    std::vector<Frequency> frequency_rows;
    std::uint64_t frequency_key{~0ull};
    std::string frequency_selected;

    // Concordance.
    std::array<char, 256> query{};
    int context_words{6};
    bool query_case{};
    std::vector<Concordance> concordance_rows;
    std::vector<Frequency> collocate_rows;
    std::uint64_t concordance_key{~0ull};
    int concordance_selected{-1};

    // Structure.
    int structure_mode{};
    int structure_selected{-1};
    std::vector<Span> topics;
    std::size_t topics_revision{~std::size_t{}};
    std::vector<std::size_t> sentence_order;
    bool sentences_by_length{};

    // Unicode.
    std::array<bool, finding_kinds> finding_filter{true, true, true, true, true, true};
    int finding_selected{-1};

    // Stylometry.
    int style_window{};
    int style_step{};
    Task<StyleResult> style_task;
    std::optional<StyleResult> style;
    std::string style_error;
    int style_selected{-1};
    int style_feature_group{};

    // Comparison.
    std::shared_ptr<const Comparison> comparison;
    std::string comparison_name;
    std::size_t comparison_revision{};
    Task<ComparisonResult> comparison_task;
    std::optional<ComparisonResult> compared;
    std::string comparison_error;
    int comparison_view{};
    int diff_unit{};
    bool diff_unchanged{};
    int shared_min_words{8};
    int comparison_selected{-1};

    // Tools.
    std::vector<std::pair<std::string, std::unique_ptr<ToolRun>>> runs;

    // Case file and annotations.
    CaseFile case_file;
    Task<std::vector<CaseDocument>> case_task;
    std::size_t case_task_revision{};
    std::string case_error;
    bool annotate_open{};
    int annotate_verdict{};
    std::array<char, 1024> annotate_note{};
    std::optional<Span> annotate_span;
    std::string annotate_context;
    std::optional<std::pair<std::string, Span>> pending_reveal;
    int case_selected{-1};
    std::array<char, 128> case_title{};
    std::array<char, 128> case_reference{};
    std::array<char, 128> case_examiner{};
    std::string case_notes;

    // Attribution.
    Task<AttributionResult> attribution_task;
    std::optional<AttributionResult> attribution;
    std::string attribution_error;
    int attribution_words{150};
    std::size_t attribution_revision{~std::size_t{}};

    // Hidden characters page.
    int hidden_view{};
    int hidden_selected{-1};
    int typography_variant{-1};
    int typography_group{-1};

    // Cryptanalysis.
    int crypto_source{};
    std::string crypto_text;
    int crypto_language{};
    int crypto_selected{-1};
    int vigenere_length{};
    std::array<char, 64> vigenere_key{};
    std::string crypto_output;
    std::string crypto_output_label;
    CryptoCache crypto;

    // Statistics.
    std::shared_ptr<const DocumentStatistics> document_stats;
    std::size_t document_stats_revision{~std::size_t{}};
    std::shared_ptr<const DocumentStatistics> comparison_stats;
    std::size_t comparison_stats_revision{~std::size_t{}};
    int stats_view{};
    bool stats_cumulative{};
    bool stats_compare{true};
    int window_words{200};
    std::optional<WindowSeries> windows;
    std::uint64_t windows_key{~0ull};
    std::array<char, 256> dispersion_words{};
    std::optional<Dispersion> dispersion_data;
    std::uint64_t dispersion_key{~0ull};
    std::vector<float> corpus_matrix;
    std::vector<std::string> corpus_names;
    std::uint64_t corpus_key{~0ull};
    std::array<Chart, chart_count> charts;

    // Viewer search.
    std::array<char, 128> search{};
    std::vector<Span> search_hits;
    std::uint64_t search_key{~0ull};
    int search_cursor{-1};
    bool focus_search{};
    std::vector<TextMark> combined_marks;
    std::uint64_t combined_key{~0ull};

    [[nodiscard]] ToolRun& run(const std::string& id);
    [[nodiscard]] const ToolRun* find_run(const std::string& id) const;
    [[nodiscard]] std::size_t comparison_key() const noexcept { return revision * 1000003u + comparison_revision; }

    void go(Page target) { page = target; }
    // Replaces the viewer marks when key changes. Marks are sorted by position.
    template <class Build>
    void set_marks(std::uint64_t key, Build&& build) {
        if (key == marks_key) {
            return;
        }
        marks.clear();
        marks_right.clear();
        build(marks, marks_right);
        const auto by_begin = [](const TextMark& left, const TextMark& right) { return left.span.begin < right.span.begin; };
        std::stable_sort(marks.begin(), marks.end(), by_begin);
        std::stable_sort(marks_right.begin(), marks_right.end(), by_begin);
        marks_key = key;
        mark_cursor = -1;
    }
    void select(Span span, std::optional<Span> related = std::nullopt) {
        viewer_side = ViewerSide::left;
        viewer.select(span, related);
    }
    void clear_selection() {
        viewer.selection.reset();
        viewer.secondary.reset();
        viewer_right.selection.reset();
        viewer_right.secondary.reset();
    }
};

// ---- Pages ---------------------------------------------------------------------------------------

void draw_overview(State& state, const Analysis& analysis);
void draw_frequencies(State& state, const Analysis& analysis);
void draw_concordance(State& state, const Analysis& analysis);
void draw_structure(State& state, const Analysis& analysis);
void draw_unicode(State& state, const Analysis& analysis);
void draw_hidden(State& state, const Analysis& analysis);
void hidden_tabs(State& state, const Analysis& analysis);
[[nodiscard]] const char* anomaly_name(AnomalyKind kind);
void draw_case(State& state);
void draw_attribution(State& state, const Analysis& analysis);
void draw_crypto(State& state, const Analysis& analysis);
void draw_statistics(State& state, const Analysis& analysis);
// Report figures, shared by the statistics view's SVG export and the HTML report.
[[nodiscard]] SvgChart distribution_figure(const DocumentStatistics& stats, bool sentences, const DocumentStatistics* other,
                                           bool cumulative);
[[nodiscard]] SvgChart zipf_figure(const DocumentStatistics& stats, const DocumentStatistics* other);
[[nodiscard]] SvgChart heaps_figure(const DocumentStatistics& stats, const DocumentStatistics* other);
[[nodiscard]] std::shared_ptr<const DocumentStatistics> statistics_of(State& state, const Analysis& analysis);
[[nodiscard]] std::string decimal_text(double value, int digits);
void annotation_dialog(State& state);
void begin_annotation(State& state, Span span, std::string context);
void new_case(State& state);
void load_case(State& state, const std::filesystem::path& path);
void open_case_dialog(State& state);
bool save_case(State& state, bool save_as);
void add_case_documents(State& state, const std::vector<std::filesystem::path>& paths, DocumentRole role);
void add_current_to_case(State& state, DocumentRole role);
void update_case(State& state);
[[nodiscard]] std::string html_report(const State& state);
// Opens a file in the background as the analyzed document.
void start_open(State& state, const std::filesystem::path& path);
void start_text_analysis(State& state);
[[nodiscard]] std::string now_text();
[[nodiscard]] std::string utf8_path(const std::filesystem::path& path);
[[nodiscard]] const char* role_name(int role);
[[nodiscard]] const char* verdict_name(int verdict);
[[nodiscard]] cyui::Tone verdict_tone(int verdict);
void draw_stylometry(State& state, const Analysis& analysis);
void draw_comparison(State& state, const Analysis& analysis);
void draw_tool_page(State& state, const std::shared_ptr<const Analysis>& analysis, bool ai_page);
void update_tools(State& state);
void run_all_tools(State& state);
bool tools_running(const State& state);

// Asks the host to save text and reports the outcome.
void save_text(State& state, std::string_view content, std::string_view suggested_name);
void start_comparison(State& state);
void open_comparison_dialog(State& state);
void paste_comparison(State& state);

// ---- Helpers -------------------------------------------------------------------------------------

void unformatted(std::string_view text);
// A single-line excerpt: line breaks and tabs shown as symbols, clipped to max_bytes on a UTF-8 boundary.
[[nodiscard]] std::string excerpt(std::string_view text, std::size_t max_bytes = 160);
[[nodiscard]] std::string excerpt(const Document& document, Span span, std::size_t max_bytes = 160);
[[nodiscard]] std::string format_count(std::size_t value);
[[nodiscard]] std::string code_point_label(char32_t code_point);
[[nodiscard]] const char* finding_name(FindingKind kind);
[[nodiscard]] const char* finding_help(FindingKind kind);
[[nodiscard]] cyui::Tone finding_tone(FindingKind kind);
[[nodiscard]] const std::vector<std::string>& function_words(std::string_view locale);
// A metric tile: small label, large value, optional hint.
void metric(const char* id, const char* label, const std::string& value, const char* hint = nullptr,
            cyui::Tone tone = cyui::Tone::neutral);
// A horizontal bar (0..1) drawn on the current line, height of a text line.
void inline_bar(float fraction, float width, ImU32 colour);
// Starts a table row that selects on click. Returns true when clicked.
bool selectable_row(const char* id, bool selected);
// Continues the row when an item of this width fits, else starts a new row.
void flow(float width);
[[nodiscard]] float switch_width(const char* label);
// The code point, or the word itself for findings that concern a whole word.
[[nodiscard]] std::string finding_subject(const Document& document, const UnicodeFinding& finding);
[[nodiscard]] std::string finding_detail(const Document& document, const UnicodeFinding& finding);
// A heading and a dimmed explanation at the top of a page.
void page_header(const char* title, const char* subtitle);
// A readable, translated label for a metadata key such as "last_modified_by".
[[nodiscard]] std::string metadata_label(const std::string& key);
[[nodiscard]] std::uint64_t mix_key(std::uint64_t seed, std::uint64_t value);

} // namespace cytextlab::ui::detail
