#pragma once

#include "cytextlab/tools.hpp"

#include <array>
#include <functional>
#include <optional>

namespace cytextlab::ui {

struct WorkspaceActions {
    // Returns a document chosen by the person, or nothing when cancelled.
    std::function<std::optional<std::filesystem::path>()> choose_document;
    // Saves the JSON report. Returns false when cancelled; throws when the file cannot be written.
    std::function<bool(std::string_view json)> save_report;
    // Saves a text export (CSV, TSV) under a suggested file name. Same contract as save_report.
    std::function<bool(std::string_view content, std::string_view suggested_name)> save_text;
    // Opens the host's model manager.
    std::function<void()> manage_models;
    // Returns documents chosen by the person (several at once), empty when cancelled.
    std::function<std::vector<std::filesystem::path>()> choose_documents;
    // Returns a case file to open (save = false) or to write (save = true), nothing when cancelled.
    std::function<std::optional<std::filesystem::path>(bool save, std::string_view suggested_name)> choose_case_file;
};

// The analysis views, in navigation order.
enum class WorkspacePage {
    case_file,
    source,
    overview,
    statistics,
    frequencies,
    concordance,
    structure,
    unicode,
    stylometry,
    attribution,
    comparison,
    cryptanalysis,
    ai_signals,
    tools,
};

// Host-triggered actions (menus, shortcuts handled by the host). Executed on the next draw.
enum class WorkspaceCommand {
    open_document,
    open_comparison,
    paste_text,
    paste_comparison,
    analyze,
    save_report,
    export_frequencies,
    run_tools,
    new_case,
    open_case,
    save_case,
    save_case_as,
    add_to_case,
    export_report,
    clear,
};

// Register application translations during UI setup, outside concurrent rendering.
void register_translations();

// Render inside the host's current ImGui window. The host owns the context and tool registry.
class Workspace {
public:
    explicit Workspace(const ToolRegistry& tools);
    ~Workspace();

    void set_text(std::string text, DocumentOptions options = {});
    void open_document(const std::filesystem::path& path, DocumentOptions options = {});
    // The second document of the comparison view.
    void set_comparison_text(std::string text, std::string name = {});
    void open_comparison(const std::filesystem::path& path);
    void analyze();
    void command(WorkspaceCommand command);
    void show_page(WorkspacePage page);
    // Opens a page on one of its tabs (statistics, hidden characters, structure, comparison), counted from 0.
    void show_page(WorkspacePage page, int tab);
    [[nodiscard]] const Document* analyzed_document() const noexcept;
    [[nodiscard]] std::string report() const;
    // The printable HTML expert report of the analyzed document.
    [[nodiscard]] std::string expert_report() const;
    // The open document's display name, empty for pasted text.
    [[nodiscard]] std::string document_name() const;
    // True while an analysis or a tool runs in the background.
    [[nodiscard]] bool busy() const;
    // The case file: its title (empty for an untitled case) and whether it has unsaved changes.
    [[nodiscard]] std::string case_title() const;
    [[nodiscard]] bool case_modified() const;
    // Source and comparison text entered in the workspace, if either has no saved copy.
    [[nodiscard]] std::array<std::string_view, 2> unsaved_texts() const noexcept;
    void open_case(const std::filesystem::path& path);
    // Adds files to the case file as documents to examine.
    void add_to_case(const std::vector<std::filesystem::path>& paths);
    void draw(const WorkspaceActions& actions = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cytextlab::ui
