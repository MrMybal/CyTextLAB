#pragma once

#include "cytextlab/tools.hpp"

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
};

// The analysis views, in navigation order.
enum class WorkspacePage {
    source,
    overview,
    frequencies,
    concordance,
    structure,
    unicode,
    stylometry,
    comparison,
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
    [[nodiscard]] const Document* analyzed_document() const noexcept;
    [[nodiscard]] std::string report() const;
    // The open document's display name, empty for pasted text.
    [[nodiscard]] std::string document_name() const;
    // True while an analysis or a tool runs in the background.
    [[nodiscard]] bool busy() const;
    void draw(const WorkspaceActions& actions = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cytextlab::ui
