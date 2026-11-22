#pragma once

#include "cytextlab/tools.hpp"

namespace cytextlab::ui {

struct WorkspaceActions {
    std::function<std::optional<std::filesystem::path>()> choose_document;
    std::function<bool(std::string_view json)> save_report;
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
    void analyze();
    [[nodiscard]] const Document* analyzed_document() const noexcept;
    [[nodiscard]] std::string report() const;
    void draw(const WorkspaceActions& actions = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cytextlab::ui
