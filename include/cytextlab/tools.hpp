#pragma once

#include "cytextlab/text.hpp"

#include <functional>
#include <memory>

namespace cytextlab {

struct ToolInfo {
    std::string id;
    std::string name;
    std::string description;
    std::string plugin_id;
    std::string plugin_version;
};

using ToolFunction = std::function<std::string(const Document&, std::string_view options_json)>;

enum class PluginLoadStatus { loaded, already_loaded, failed };

struct PluginLoadResult {
    std::filesystem::path path;
    PluginLoadStatus status{PluginLoadStatus::failed};
    std::string plugin_id;
    std::size_t tool_count{};
    std::string error;
};

class ToolRegistry {
public:
    ToolRegistry();
    ~ToolRegistry();
    ToolRegistry(const ToolRegistry&) = delete;
    ToolRegistry& operator=(const ToolRegistry&) = delete;

    // Tool IDs are unique and case-sensitive. Native tool callbacks may be invoked concurrently.
    void add(ToolInfo info, ToolFunction tool);
    [[nodiscard]] std::vector<ToolInfo> tools() const;

    // Input and result JSON belong to the tool's own schema. Throws for an unknown tool ID.
    [[nodiscard]] std::string run(std::string_view id, const Document& document,
                                  std::string_view options_json = "{}") const;

    // Windows only. Scans direct .dll files and reports results per file. Loads native code into the host.
    // Throws if the directory cannot be enumerated. Successful modules stay loaded for the registry's lifetime.
    [[nodiscard]] std::vector<PluginLoadResult> load_plugins(const std::filesystem::path& directory);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cytextlab
