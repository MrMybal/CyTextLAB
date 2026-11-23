#include "internal.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace cytextlab::ui {
namespace detail {

Analysis::Analysis(Document input) : document(std::move(input)) {
    const auto start = std::chrono::steady_clock::now();
    stats = statistics(document);
    words = frequencies(document, {1, 0, {}, false});
    findings = inspect_unicode(document);
    for (const auto& finding : findings) {
        ++finding_counts.at(static_cast<std::size_t>(finding.kind));
    }
    const auto& tokens = document.tokens();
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
        sentence_words.push_back(count);
    }
    const auto text = document.text();
    line_starts.push_back(0);
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '\n') {
            line_starts.push_back(index + 1);
        }
    }
    hapax = static_cast<std::size_t>(std::ranges::count_if(words, [](const Frequency& row) { return row.count == 1; }));
    milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

std::pair<std::size_t, std::size_t> Analysis::position(std::size_t offset) const {
    const auto text = document.text();
    offset = std::min(offset, text.size());
    const auto found = std::upper_bound(line_starts.begin(), line_starts.end(), offset);
    const auto line = static_cast<std::size_t>(std::distance(line_starts.begin(), found));
    std::size_t column = 1;
    for (auto index = line_starts[line - 1]; index < offset; ++index) {
        if ((static_cast<unsigned char>(text[index]) & 0xc0) != 0x80) {
            ++column;
        }
    }
    return {line, column};
}

ToolRun& State::run(const std::string& id) {
    for (auto& [key, value] : runs) {
        if (key == id) {
            return *value;
        }
    }
    runs.emplace_back(id, std::make_unique<ToolRun>());
    return *runs.back().second;
}

const ToolRun* State::find_run(const std::string& id) const {
    for (const auto& [key, value] : runs) {
        if (key == id) {
            return value.get();
        }
    }
    return nullptr;
}

void save_text(State& state, std::string_view content, std::string_view suggested_name) {
    if (!state.actions || !state.actions->save_text) {
        return;
    }
    try {
        if (state.actions->save_text(content, suggested_name)) {
            cyui::notify(tr("Export saved").c_str(), cyui::Tone::success);
        }
    } catch (const std::exception& error) {
        state.error = error.what();
    }
}

namespace {

constexpr auto analysis_pages = std::array{
    Page::overview, Page::frequencies, Page::concordance, Page::structure, Page::unicode, Page::stylometry,
    Page::comparison, Page::ai, Page::tools,
};

bool has_viewer(Page page) {
    return page != Page::source && page != Page::overview && page != Page::ai && page != Page::tools;
}

TextFormat format_for(const std::filesystem::path& path) {
    auto extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".md" || extension == ".markdown" ? TextFormat::markdown : TextFormat::plain;
}

int resize_editor(ImGuiInputTextCallbackData* data) {
    auto& text = *static_cast<std::string*>(data->UserData);
    text.resize(static_cast<std::size_t>(data->BufTextLen));
    data->Buf = text.data();
    return 0;
}

std::size_t code_points(std::string_view text) {
    return static_cast<std::size_t>(
        std::ranges::count_if(text, [](char byte) { return (static_cast<unsigned char>(byte) & 0xc0) != 0x80; }));
}

} // namespace

} // namespace detail

using namespace detail;

struct Workspace::Impl : State {
    explicit Impl(const ToolRegistry& registry) : State(registry) {}
    std::vector<WorkspaceCommand> commands;

    void reset_results() {
        frequency_key = ~0ull;
        concordance_key = ~0ull;
        concordance_rows.clear();
        collocate_rows.clear();
        concordance_selected = -1;
        frequency_selected.clear();
        topics.clear();
        topics_revision = ~std::size_t{};
        sentence_order.clear();
        structure_selected = -1;
        finding_selected = -1;
        style.reset();
        style_error.clear();
        style_selected = -1;
        style_window = 0;
        style_step = 0;
        compared.reset();
        comparison_error.clear();
        comparison_selected = -1;
        marks_key = ~0ull;
        marks.clear();
        marks_right.clear();
        clear_selection();
        viewer.caret.reset();
    }

    void apply(std::shared_ptr<const Analysis> result) {
        const bool from_file = !pending_name.empty() || text.empty();
        analysis = std::move(result);
        stale = false;
        error.clear();
        if (from_file) {
            text = std::string(analysis->document.text());
        }
        source_name = analysis->document.source().name;
        options = analysis->document.options();
        pending_name.clear();
        reset_results();
        editing = false;
        if (page == Page::source) {
            page = Page::overview;
        }
        if (comparison) {
            start_comparison(*this);
        }
    }

    void start_analysis() {
        if (text.empty()) {
            return;
        }
        pending_name.clear();
        analysis_task.start(++revision, [text = text, options = options] {
            return std::shared_ptr<const Analysis>(std::make_shared<Analysis>(Document::from_text(text, options)));
        });
    }

    void start_open(const std::filesystem::path& path) {
        auto document_options = options;
        document_options.format = format_for(path);
        pending_name = path.filename().string();
        analysis_task.start(++revision, [path, document_options] {
            return std::shared_ptr<const Analysis>(std::make_shared<Analysis>(Document::from_file(path, document_options)));
        });
    }

    void clear() {
        ++revision;
        text.clear();
        source_name.clear();
        pending_name.clear();
        analysis.reset();
        stale = false;
        error.clear();
        runs.clear();
        comparison.reset();
        comparison_name.clear();
        ++comparison_revision;
        reset_results();
        editing = true;
        page = Page::source;
    }

    void execute(WorkspaceCommand command) {
        switch (command) {
            case WorkspaceCommand::open_document:
                if (actions && actions->choose_document) {
                    if (const auto path = actions->choose_document()) {
                        start_open(*path);
                    }
                }
                break;
            case WorkspaceCommand::open_comparison:
                open_comparison_dialog(*this);
                break;
            case WorkspaceCommand::paste_text:
                if (const char* clipboard = ImGui::GetClipboardText(); clipboard && *clipboard) {
                    ++revision;
                    text = clipboard;
                    source_name.clear();
                    stale = analysis != nullptr;
                    start_analysis();
                } else {
                    cyui::notify(tr("The clipboard holds no text.").c_str(), cyui::Tone::warning);
                }
                break;
            case WorkspaceCommand::paste_comparison:
                paste_comparison(*this);
                break;
            case WorkspaceCommand::analyze:
                start_analysis();
                break;
            case WorkspaceCommand::save_report:
                if (analysis && actions && actions->save_report) {
                    if (actions->save_report(report_json(analysis->document))) {
                        cyui::notify(tr("Report saved").c_str(), cyui::Tone::success);
                    }
                }
                break;
            case WorkspaceCommand::export_frequencies:
                if (analysis) {
                    save_text(*this, frequencies_csv(analysis->words), "CyTextLab-frequencies.csv");
                }
                break;
            case WorkspaceCommand::run_tools:
                run_all_tools(*this);
                break;
            case WorkspaceCommand::clear:
                clear();
                break;
        }
    }

    void poll() {
        std::optional<std::shared_ptr<const Analysis>> result;
        std::string failure;
        if (analysis_task.poll(revision, result, failure)) {
            if (result && *result) {
                apply(std::move(*result));
            } else {
                error = failure;
                pending_name.clear();
            }
        }
        if (style_task.poll(revision, style, style_error)) {
            style_selected = -1;
            marks_key = ~0ull;
        }
        if (comparison_task.poll(comparison_key(), compared, comparison_error)) {
            comparison_selected = -1;
            marks_key = ~0ull;
        }
        update_tools(*this);
    }

    void shortcuts() {
        constexpr auto global = ImGuiInputFlags_RouteGlobal;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, global) && actions && actions->choose_document) {
            commands.push_back(WorkspaceCommand::open_document);
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_V, global)) {
            commands.push_back(WorkspaceCommand::paste_text);
        }
        if (ImGui::Shortcut(ImGuiKey_F5, global) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Enter, global)) {
            commands.push_back(WorkspaceCommand::analyze);
        }
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, global) && analysis) {
            commands.push_back(WorkspaceCommand::save_report);
        }
        if (analysis && !ImGui::GetIO().WantTextInput) {
            for (int index = 0; index < static_cast<int>(Page::count) && index < 9; ++index) {
                if (ImGui::Shortcut(ImGuiMod_Ctrl | static_cast<ImGuiKey>(ImGuiKey_1 + index), global)) {
                    page = static_cast<Page>(index);
                }
            }
        }
    }

    void toolbar() {
        if (cyui::beginToolbar("##toolbar")) {
            const bool working = analysis_task.running();
            {
                const cyui::ScopedDisabled disabled(!actions || !actions->choose_document);
                if (cyui::iconButton(cyui::icon::folder, tr("Open a document (Ctrl+O)").c_str())) {
                    commands.push_back(WorkspaceCommand::open_document);
                }
            }
            ImGui::SameLine(0, cyui::dp(2));
            if (cyui::iconButton(cyui::icon::paste, tr("Paste text from the clipboard as a new document (Ctrl+Shift+V)").c_str())) {
                commands.push_back(WorkspaceCommand::paste_text);
            }
            ImGui::SameLine(0, cyui::dp(2));
            {
                const cyui::ScopedDisabled disabled(text.empty() && !analysis);
                if (cyui::iconButton(cyui::icon::trash, tr("Close the document and clear the workspace").c_str())) {
                    commands.push_back(WorkspaceCommand::clear);
                }
            }
            cyui::toolbarSeparator();
            if (working) {
                cyui::spinner("##analysis_spinner");
                ImGui::SameLine();
                cyui::textDim("%s", tr("Analyzing…").c_str());
            } else {
                const bool current = analysis && !stale;
                const cyui::ScopedDisabled disabled(text.empty());
                const auto label = tr(current ? "Analyze again" : "Analyze") + "###analyze";
                if (cyui::iconTextButton(cyui::icon::play, label.c_str(), current ? cyui::Variant::secondary : cyui::Variant::primary)) {
                    commands.push_back(WorkspaceCommand::analyze);
                }
                cyui::tooltip(tr("Analyze the source text (F5 or Ctrl+Enter)").c_str());
            }
            cyui::toolbarSeparator();
            {
                const cyui::ScopedDisabled disabled(!analysis || !actions || !actions->save_report);
                if (cyui::iconButton(cyui::icon::save, tr("Save the JSON report (Ctrl+S)").c_str())) {
                    commands.push_back(WorkspaceCommand::save_report);
                }
            }
            ImGui::SameLine(0, cyui::dp(2));
            {
                const cyui::ScopedDisabled disabled(!analysis || !actions || !actions->save_text);
                if (cyui::iconButton(cyui::icon::exportFile, tr("Export word frequencies as CSV").c_str())) {
                    commands.push_back(WorkspaceCommand::export_frequencies);
                }
            }
            cyui::toolbarSeparator();
            {
                const cyui::ScopedDisabled disabled(!has_viewer(page));
                if (cyui::iconButton(cyui::icon::dockRight, tr("Show or hide the document viewer").c_str(),
                                     show_viewer && has_viewer(page))) {
                    show_viewer = !show_viewer;
                }
            }

            std::string name = !pending_name.empty() ? pending_name
                : !source_name.empty() ? source_name
                : text.empty() ? std::string{} : tr("Pasted text");
            if (!name.empty()) {
                const char* state_label = working ? "Analyzing" : stale ? "Edited" : analysis ? "Analyzed" : "Not analyzed";
                const auto badge = tr(state_label);
                const auto tone = working ? cyui::Tone::info : stale ? cyui::Tone::warning
                                : analysis ? cyui::Tone::success : cyui::Tone::neutral;
                const auto& frame = ImGui::GetStyle();
                const float badge_width = ImGui::CalcTextSize(badge.c_str()).x + frame.FramePadding.x * 2.0f + cyui::dp(4);
                const float name_width = std::min(ImGui::CalcTextSize(name.c_str()).x, cyui::dp(360));
                ImGui::SameLine();
                cyui::alignRight(name_width + badge_width + frame.ItemSpacing.x * 2.0f + cyui::dp(18));
                if (cyui::iconsAvailable()) {
                    cyui::textFaint("%s", cyui::icon::document);
                    ImGui::SameLine();
                }
                const auto origin = ImGui::GetCursorScreenPos();
                cyui::clippedText(ImGui::GetWindowDrawList(), ImVec2(origin.x, origin.y + frame.FramePadding.y), name_width,
                                  cyui::palette().text, name.c_str());
                ImGui::Dummy(ImVec2(name_width, ImGui::GetFrameHeight()));
                cyui::tooltip(name.c_str());
                ImGui::SameLine();
                cyui::badge(badge.c_str(), tone);
            }
        }
        cyui::endToolbar();
    }

    void navigation() {
        const auto& p = cyui::palette();
        const cyui::ScopedColor ground(ImGuiCol_ChildBg, p.bg0);
        const cyui::ScopedVar padding(ImGuiStyleVar_WindowPadding, cyui::dp(8.0f, 10.0f));
        if (ImGui::BeginChild("##navigation", ImVec2(cyui::dp(212), 0), ImGuiChildFlags_AlwaysUseWindowPadding,
                              ImGuiWindowFlags_NoScrollbar)) {
            const auto item = [&](Page target, const char* icon, const char* label, const char* badge = nullptr) {
                const bool needs_analysis = target != Page::source;
                const cyui::ScopedDisabled disabled(needs_analysis && !analysis);
                const cyui::ScopedID id(static_cast<int>(target));
                if (cyui::sidebarItem(icon, tr(label).c_str(), page == target, badge)) {
                    page = target;
                }
            };
            const auto count_badge = [](std::size_t value) { return value ? format_count(value) : std::string{}; };
            const auto findings = analysis ? analysis->findings.size() : 0;
            const auto findings_badge = count_badge(findings);
            const auto all_tools = registry.tools();
            const auto detector_count = static_cast<std::size_t>(
                std::ranges::count_if(all_tools, [](const ToolInfo& tool) { return tool.id.starts_with("ai."); }));
            const auto tool_count = all_tools.size() - detector_count;
            const auto tools_badge = count_badge(tool_count);
            const auto detectors_badge = count_badge(detector_count);

            cyui::sidebarGroup(tr("DOCUMENT").c_str());
            item(Page::source, cyui::icon::edit, "Source text");
            item(Page::overview, cyui::icon::view, "Overview");
            cyui::sidebarGroup(tr("EXPLORE").c_str());
            item(Page::frequencies, cyui::icon::list, "Frequencies");
            item(Page::concordance, cyui::icon::search, "Concordance");
            item(Page::structure, cyui::icon::tiles, "Structure");
            cyui::sidebarGroup(tr("FORENSICS").c_str());
            item(Page::unicode, cyui::icon::warning, "Hidden characters", findings ? findings_badge.c_str() : nullptr);
            item(Page::stylometry, cyui::icon::people, "Stylometry");
            item(Page::comparison, cyui::icon::copy, "Comparison", comparison ? "B" : nullptr);
            item(Page::ai, cyui::icon::lightbulb, "AI signals", detector_count ? detectors_badge.c_str() : nullptr);
            cyui::sidebarGroup(tr("EXTENSIONS").c_str());
            item(Page::tools, cyui::icon::repair, "Tools and plugins", tool_count ? tools_badge.c_str() : nullptr);

            if (!analysis) {
                cyui::space(12.0f);
                ImGui::PushTextWrapPos(0.0f);
                const cyui::ScopedFont font(nullptr, 0.88f);
                cyui::textFaint("%s", tr("Open or paste a text, then analyze it to unlock the other views.").c_str());
                ImGui::PopTextWrapPos();
            }
        }
        ImGui::EndChild();
    }

    void welcome() {
        if (cyui::beginCard("##welcome", nullptr, 0.0f, cyui::Tone::accent)) {
            cyui::heading(tr("Start an investigation").c_str(), 1);
            ImGui::PushTextWrapPos(0.0f);
            cyui::textDim("%s", tr("CyTextLab examines a text for hidden characters, look-alike letters, style shifts, "
                                   "shared passages with another document and AI-generation signals. Every finding "
                                   "points to its exact position in the source.").c_str());
            ImGui::PopTextWrapPos();
            cyui::space(8.0f);
            {
                const cyui::ScopedDisabled disabled(!actions || !actions->choose_document);
                if (cyui::iconTextButton(cyui::icon::folder, trLabel("Open a document…").c_str(), cyui::Variant::primary)) {
                    commands.push_back(WorkspaceCommand::open_document);
                }
            }
            ImGui::SameLine();
            if (cyui::iconTextButton(cyui::icon::paste, trLabel("Paste from the clipboard").c_str())) {
                commands.push_back(WorkspaceCommand::paste_text);
            }
            cyui::space(4.0f);
            const cyui::ScopedFont font(nullptr, 0.88f);
            cyui::textFaint("%s", tr("You can also drop a TXT or Markdown file on the window, or type below.").c_str());
        }
        cyui::endCard();
        cyui::space(8.0f);
    }

    void source_page() {
        const auto caption = !source_name.empty() ? source_name
            : text.empty() ? tr("Paste or type a text, or open a TXT or Markdown file.") : tr("Pasted or typed text");
        page_header(tr("Source text").c_str(), caption.c_str());
        if (text.empty() && !analysis && !analysis_task.running()) {
            welcome();
        }

        static constexpr const char* formats[] = {"Plain text", "Markdown"};
        int format = options.format == TextFormat::markdown ? 1 : 0;
        if (cyui::segmented("##format", formats, 2, &format)) {
            options.format = format == 1 ? TextFormat::markdown : TextFormat::plain;
            stale = analysis != nullptr;
        }
        cyui::tooltip(tr("Markdown recognizes headings, lists, quotations and code blocks.").c_str());
        flow(cyui::dp(140));
        static constexpr std::array locales{"fr", "en", "de", "es", "it", "pt", "nl"};
        static constexpr std::array locale_names{"French", "English", "German", "Spanish", "Italian", "Portuguese", "Dutch"};
        int locale = 0;
        for (std::size_t index = 0; index < locales.size(); ++index) {
            if (options.locale == locales[index]) {
                locale = static_cast<int>(index);
            }
        }
        std::vector<std::string> names;
        std::vector<const char*> pointers;
        for (const auto* name : locale_names) {
            names.push_back(tr(name));
        }
        for (const auto& name : names) {
            pointers.push_back(name.c_str());
        }
        if (cyui::combo("##locale", &locale, pointers.data(), static_cast<int>(pointers.size()), cyui::dp(130))) {
            options.locale = locales[static_cast<std::size_t>(locale)];
            stale = analysis != nullptr;
        }
        cyui::tooltip(tr("Language of the text: it drives word and sentence boundaries and the function words.").c_str());
        if (analysis && !stale) {
            ImGui::SameLine();
            static constexpr const char* modes[] = {"Read", "Edit"};
            int mode = editing ? 1 : 0;
            if (cyui::segmented("##mode", modes, 2, &mode)) {
                editing = mode == 1;
            }
        }
        ImGui::SameLine();
        const auto counts = format_count(code_points(text)) + " " + tr("characters");
        cyui::alignRight(ImGui::CalcTextSize(counts.c_str()).x);
        cyui::textFaint("%s", counts.c_str());

        if (stale) {
            cyui::callout(cyui::Tone::warning, tr("The text or its settings changed after the analysis. Press Analyze "
                                                  "to update every view.").c_str());
        }
        cyui::space(4.0f);
        const float height = std::max(cyui::dp(120), ImGui::GetContentRegionAvail().y);
        if (analysis && !stale && !editing) {
            if (marks_key != mix_key(revision, 0x51)) {
                marks.clear();
                for (const auto& finding : analysis->findings) {
                    marks.push_back({finding.span, cyui::toneColour(finding_tone(finding.kind)),
                                     tr(finding_name(finding.kind)) + " · " + finding_subject(analysis->document, finding)});
                }
                std::ranges::sort(marks, {}, [](const TextMark& mark) { return mark.span.begin; });
                marks_key = mix_key(revision, 0x51);
            }
            text_view("##source_view", viewer, analysis->document.text(), marks, ImVec2(-FLT_MIN, height));
            return;
        }
        const cyui::ScopedColor ground(ImGuiCol_FrameBg, cyui::palette().bg0);
        if (ImGui::InputTextMultiline("##source", text.data(), text.capacity() + 1, ImVec2(-FLT_MIN, height),
                                      ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AllowTabInput,
                                      resize_editor, &text)) {
            stale = analysis != nullptr;
            if (!analysis) {
                source_name.clear();
            }
        }
    }

    void viewer_panel() {
        const bool right = page == Page::comparison && comparison && viewer_side == ViewerSide::right;
        cyui::sectionTitle(tr("Document viewer").c_str());
        if (page == Page::comparison && comparison) {
            ImGui::SameLine();
            static constexpr const char* sides[] = {"Document A", "Document B"};
            int side = right ? 1 : 0;
            if (cyui::segmented("##side", sides, 2, &side)) {
                viewer_side = side == 1 ? ViewerSide::right : ViewerSide::left;
            }
        }
        ImGui::SameLine();
        cyui::alignRight(ImGui::GetFrameHeight());
        if (cyui::iconButton(cyui::icon::close, tr("Hide the document viewer").c_str())) {
            show_viewer = false;
        }
        const auto footer = ImGui::GetTextLineHeightWithSpacing() * 2.0f + cyui::dp(6);
        auto& view = right ? viewer_right : viewer;
        const auto document_text = right ? comparison->document.text() : analysis->document.text();
        const auto& view_marks = right ? marks_right : marks;
        text_view(right ? "##viewer_b" : "##viewer_a", view, document_text, view_marks,
                  ImVec2(-FLT_MIN, std::max(cyui::dp(80), ImGui::GetContentRegionAvail().y - footer)));
        inspector(right ? comparison->document : analysis->document, view);
    }

    void inspector(const Document& document, const TextViewState& view) {
        const cyui::ScopedFont font(nullptr, 0.9f);
        if (!view.caret || *view.caret >= document.text().size()) {
            cyui::textFaint("%s", tr("Click a character to inspect it. Right-click for copy options.").c_str());
            return;
        }
        const auto bytes_of = document.text();
        const auto offset = *view.caret;
        auto begin = offset;
        while (begin > 0 && (static_cast<unsigned char>(bytes_of[begin]) & 0xc0) == 0x80) {
            --begin;
        }
        unsigned int character{};
        const int length = std::max(1, ImTextCharFromUtf8(&character, bytes_of.data() + begin, bytes_of.data() + bytes_of.size()));
        std::string bytes;
        for (int index = 0; index < length && begin + static_cast<std::size_t>(index) < bytes_of.size(); ++index) {
            char hex[4];
            std::snprintf(hex, sizeof(hex), "%02X", static_cast<unsigned char>(bytes_of[begin + static_cast<std::size_t>(index)]));
            if (!bytes.empty()) {
                bytes += ' ';
            }
            bytes += hex;
        }
        std::size_t line = 1;
        std::size_t column = 1;
        if (&document == &analysis->document) {
            std::tie(line, column) = analysis->position(begin);
        } else {
            for (std::size_t index = 0; index < begin; ++index) {
                if (bytes_of[index] == '\n') {
                    ++line;
                    column = 1;
                } else if ((static_cast<unsigned char>(bytes_of[index]) & 0xc0) != 0x80) {
                    ++column;
                }
            }
        }
        const auto name = unicode_name(static_cast<char32_t>(character));
        cyui::textMono("%s", code_point_label(static_cast<char32_t>(character)).c_str());
        ImGui::SameLine();
        unformatted(name.empty() ? tr("Unnamed character") : name);
        cyui::textFaint("%s %zu, %s %zu  ·  %s %zu  ·  UTF-8 %s", tr("Line").c_str(), line, tr("column").c_str(), column,
                        tr("byte").c_str(), begin, bytes.c_str());
    }

    void status_bar() {
        const auto& p = cyui::palette();
        const auto height = ImGui::GetFontSize() * 0.86f + cyui::dp(10.0f);
        const cyui::ScopedColor ground(ImGuiCol_ChildBg, p.bg0);
        const cyui::ScopedVar padding(ImGuiStyleVar_WindowPadding, cyui::dp(10.0f, 4.0f));
        if (ImGui::BeginChild("##status", ImVec2(0, height), ImGuiChildFlags_AlwaysUseWindowPadding,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
            const bool working = analysis_task.running() || style_task.running() || comparison_task.running() || tools_running(*this);
            const auto dot = working ? p.info : stale ? p.warning : analysis ? p.success : p.textFaint;
            cyui::statusDot(dot);
            ImGui::SameLine();
            const char* label = analysis_task.running() ? "Analyzing…" : working ? "Working in the background…"
                              : stale ? "Analysis out of date" : analysis ? "Ready" : "No analysis";
            cyui::statusText(cyui::Tone::neutral, "%s", tr(label).c_str());
            if (analysis) {
                const auto& stats = analysis->stats;
                const auto separator = [] {
                    ImGui::SameLine();
                    cyui::statusText(cyui::Tone::neutral, "·");
                    ImGui::SameLine();
                };
                separator();
                cyui::statusText(cyui::Tone::neutral, "%s %s", format_count(stats.words).c_str(), tr("words").c_str());
                separator();
                cyui::statusText(cyui::Tone::neutral, "%s %s", format_count(stats.sentences).c_str(), tr("sentences").c_str());
                separator();
                cyui::statusText(cyui::Tone::neutral, "%s %s", format_count(stats.bytes).c_str(), tr("bytes").c_str());
                separator();
                cyui::statusText(cyui::Tone::neutral, "%s", analysis->document.source().encoding.c_str());
                separator();
                const auto findings = analysis->findings.size();
                cyui::statusText(findings ? cyui::Tone::warning : cyui::Tone::neutral, "%s %s", format_count(findings).c_str(),
                                 tr(findings == 1 ? "hidden or suspicious character" : "hidden or suspicious characters").c_str());
                const auto& digest = analysis->document.source().sha256;
                const auto sha = "SHA-256 " + digest.substr(0, 16) + "…";
                ImGui::SameLine();
                cyui::alignRight(ImGui::CalcTextSize(sha.c_str()).x * 0.86f + cyui::dp(4));
                cyui::statusText(cyui::Tone::neutral, "%s", sha.c_str());
                cyui::tooltip((digest + "\n" + tr("Click to copy")).c_str());
                if (ImGui::IsItemClicked()) {
                    ImGui::SetClipboardText(digest.c_str());
                    cyui::notify(tr("SHA-256 copied").c_str(), cyui::Tone::success);
                }
            }
        }
        ImGui::EndChild();
    }

    void page_body() {
        if (page == Page::source) {
            source_page();
            return;
        }
        if (!analysis) {
            cyui::emptyState(tr("No analysis yet").c_str(),
                             tr("Open or paste a text, then press Analyze.").c_str(), cyui::icon::document);
            return;
        }
        const auto snapshot = analysis;
        switch (page) {
            case Page::overview: draw_overview(*this, *snapshot); break;
            case Page::frequencies: draw_frequencies(*this, *snapshot); break;
            case Page::concordance: draw_concordance(*this, *snapshot); break;
            case Page::structure: draw_structure(*this, *snapshot); break;
            case Page::unicode: draw_unicode(*this, *snapshot); break;
            case Page::stylometry: draw_stylometry(*this, *snapshot); break;
            case Page::comparison: draw_comparison(*this, *snapshot); break;
            case Page::ai: draw_tool_page(*this, snapshot, true); break;
            case Page::tools: draw_tool_page(*this, snapshot, false); break;
            default: break;
        }
    }

    void content() {
        const bool split = show_viewer && analysis && has_viewer(page);
        const auto padded = [&](const char* id) {
            const cyui::ScopedVar padding(ImGuiStyleVar_WindowPadding, cyui::dp(16.0f, 12.0f));
            return ImGui::BeginChild(id, ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
        };
        if (!split) {
            if (padded("##page")) {
                page_body();
            }
            ImGui::EndChild();
            return;
        }
        const cyui::ScopedVar cell(ImGuiStyleVar_CellPadding, ImVec2(0, 0));
        if (ImGui::BeginTable("##split", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                              ImGui::GetContentRegionAvail())) {
            ImGui::TableSetupColumn("page", ImGuiTableColumnFlags_WidthStretch, 1.35f);
            ImGui::TableSetupColumn("viewer", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableNextColumn();
            if (padded("##page")) {
                const cyui::ScopedVar inner(ImGuiStyleVar_CellPadding, cyui::dp(6.0f, 3.0f));
                page_body();
            }
            ImGui::EndChild();
            ImGui::TableNextColumn();
            if (padded("##viewer")) {
                const cyui::ScopedVar inner(ImGuiStyleVar_CellPadding, cyui::dp(6.0f, 3.0f));
                viewer_panel();
            }
            ImGui::EndChild();
            ImGui::EndTable();
        }
    }
};

Workspace::Workspace(const ToolRegistry& tools) : impl_(std::make_unique<Impl>(tools)) {}
Workspace::~Workspace() = default;

void Workspace::set_text(std::string text, DocumentOptions options) {
    auto& state = *impl_;
    ++state.revision;
    state.text = std::move(text);
    state.options = std::move(options);
    state.source_name.clear();
    state.pending_name.clear();
    state.analysis.reset();
    state.stale = false;
    state.error.clear();
    state.editing = true;
    state.reset_results();
}

void Workspace::open_document(const std::filesystem::path& path, DocumentOptions options) {
    auto loaded = std::make_shared<const Analysis>(Document::from_file(path, options));
    auto& state = *impl_;
    ++state.revision;
    state.text.clear();
    state.options = std::move(options);
    state.pending_name = loaded->document.source().name;
    state.apply(std::move(loaded));
}

void Workspace::set_comparison_text(std::string text, std::string name) {
    auto& state = *impl_;
    state.comparison = std::make_shared<const Comparison>(Comparison{Document::from_text(std::move(text), state.options, name)});
    state.comparison_name = name;
    ++state.comparison_revision;
    if (state.analysis) {
        start_comparison(state);
    }
}

void Workspace::open_comparison(const std::filesystem::path& path) {
    auto& state = *impl_;
    auto options = state.options;
    options.format = format_for(path);
    state.comparison = std::make_shared<const Comparison>(Comparison{Document::from_file(path, options)});
    state.comparison_name = state.comparison->document.source().name;
    ++state.comparison_revision;
    if (state.analysis) {
        start_comparison(state);
    }
}

void Workspace::analyze() {
    auto& state = *impl_;
    if (state.text.empty()) {
        return;
    }
    if (!state.analysis || state.stale) {
        ++state.revision;
        state.apply(std::make_shared<const Analysis>(Document::from_text(state.text, state.options)));
    }
}

void Workspace::command(WorkspaceCommand command) { impl_->commands.push_back(command); }

void Workspace::show_page(WorkspacePage page) {
    impl_->page = static_cast<Page>(static_cast<int>(page));
}

const Document* Workspace::analyzed_document() const noexcept {
    return impl_->analysis ? &impl_->analysis->document : nullptr;
}

std::string Workspace::report() const {
    if (!impl_->analysis) {
        throw std::logic_error("Analyze the source text before exporting");
    }
    return report_json(impl_->analysis->document);
}

std::string Workspace::document_name() const {
    return impl_->pending_name.empty() ? impl_->source_name : impl_->pending_name;
}

bool Workspace::busy() const {
    const auto& state = *impl_;
    return state.analysis_task.running() || state.style_task.running() || state.comparison_task.running() ||
           tools_running(state);
}

void Workspace::draw(const WorkspaceActions& actions) {
    auto& state = *impl_;
    const cyui::ScopedID instance(this);
    state.actions = &actions;
    try {
        state.poll();
        state.shortcuts();
        auto commands = std::move(state.commands);
        state.commands.clear();
        for (const auto command : commands) {
            state.execute(command);
        }
    } catch (const std::exception& error) {
        state.error = error.what();
    }

    state.toolbar();
    if (!state.error.empty()) {
        cyui::callout(cyui::Tone::error, state.error.c_str());
        if (ImGui::IsItemClicked()) {
            state.error.clear();
        }
    }
    const auto status_height = ImGui::GetFontSize() * 0.86f + cyui::dp(10.0f);
    const ImVec2 item_spacing = ImGui::GetStyle().ItemSpacing;
    const cyui::ScopedVar spacing(ImGuiStyleVar_ItemSpacing, ImVec2(item_spacing.x, 0.0f));
    if (ImGui::BeginChild("##body", ImVec2(0, std::max(cyui::dp(100), ImGui::GetContentRegionAvail().y - status_height)))) {
        const cyui::ScopedVar inner(ImGuiStyleVar_ItemSpacing, item_spacing);
        state.navigation();
        ImGui::SameLine(0, 0);
        try {
            state.content();
        } catch (const std::exception& error) {
            state.error = error.what();
        }
    }
    ImGui::EndChild();
    state.status_bar();
    state.actions = nullptr;
}

} // namespace cytextlab::ui
