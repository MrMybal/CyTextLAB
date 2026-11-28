#include "cytextlab/tools.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

#if defined(_WIN32) || defined(__linux__)
#include "cytextlab/plugin.h"

#include <bit>
#include <exception>
#endif
#ifdef _WIN32
#include <windows.h>
#include <system_error>
#elif defined(__linux__)
#include <dlfcn.h>
#endif

namespace cytextlab {
namespace {

struct Tool {
    ToolInfo info;
    ToolFunction run;
};

using Tools = std::map<std::string, std::shared_ptr<const Tool>, std::less<>>;

std::shared_ptr<const Tool> make_tool(ToolInfo info, ToolFunction run) {
    if (info.id.empty() || info.name.empty() || !run) {
        throw std::invalid_argument("A tool needs an ID, a name and a function");
    }
    return std::make_shared<Tool>(Tool{std::move(info), std::move(run)});
}

#ifdef _WIN32
class Module {
public:
    explicit Module(const std::filesystem::path& path) :
        handle_(LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        if (!handle_) {
            throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "LoadLibraryExW");
        }
    }

    ~Module() { FreeLibrary(handle_); }
    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;

    [[nodiscard]] const CyTextLabPluginV1* descriptor() const {
        auto entry = GetProcAddress(handle_, CYTEXTLAB_PLUGIN_ENTRY_V1);
#if defined(_M_IX86) || defined(__i386__)
        if (!entry) {
            entry = GetProcAddress(handle_, "_" CYTEXTLAB_PLUGIN_ENTRY_V1);
        }
#endif
        if (!entry) {
            throw std::runtime_error("Missing export " CYTEXTLAB_PLUGIN_ENTRY_V1);
        }
        return std::bit_cast<CyTextLabEntryV1>(entry)();
    }

private:
    HMODULE handle_;
};
#elif defined(__linux__)
class Module {
public:
    explicit Module(const std::filesystem::path& path) :
        handle_(dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL)) {
        if (!handle_) throw std::runtime_error(dlerror());
    }

    ~Module() { dlclose(handle_); }
    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;

    [[nodiscard]] const CyTextLabPluginV1* descriptor() const {
        dlerror();
        auto* entry = dlsym(handle_, CYTEXTLAB_PLUGIN_ENTRY_V1);
        if (const auto* error = dlerror()) throw std::runtime_error(error);
        if (!entry) throw std::runtime_error("Missing export " CYTEXTLAB_PLUGIN_ENTRY_V1);
        return std::bit_cast<CyTextLabEntryV1>(entry)();
    }

private:
    void* handle_;
};
#endif

#if defined(_WIN32) || defined(__linux__)

struct PluginOutput {
    std::string text;
    std::exception_ptr error;
};

int32_t CYTEXTLAB_PLUGIN_CALL write_output(void* context, const char* data, std::size_t size) noexcept {
    auto& output = *static_cast<PluginOutput*>(context);
    if (output.error) {
        return 1;
    }
    try {
        if (size != 0) {
            if (!data) {
                throw std::invalid_argument("Plugin passed a null output buffer");
            }
            output.text.append(data, size);
        }
        return 0;
    } catch (...) {
        output.error = std::current_exception();
        return 1;
    }
}

std::string run_plugin_tool(CyTextLabRunV1 run, const Document& document, std::string_view options) {
    const auto text = document.text();
    const auto& locale = document.options().locale;
    PluginOutput output;
    const auto status = run({text.data(), text.size()}, {locale.data(), locale.size()}, {options.data(), options.size()},
                            write_output, &output);
    if (output.error) {
        std::rethrow_exception(output.error);
    }
    if (status != 0) {
        throw std::runtime_error(output.text.empty() ? "Plugin tool returned error " + std::to_string(status)
                                                     : output.text);
    }
    return std::move(output.text);
}

bool is_plugin(const std::filesystem::directory_entry& entry) {
    const auto extension = entry.path().extension();
#ifdef _WIN32
    const bool matches = CompareStringOrdinal(extension.c_str(), -1, L".dll", -1, TRUE) == CSTR_EQUAL;
#else
    const bool matches = extension == ".so";
#endif
    return matches && std::filesystem::is_regular_file(entry.symlink_status());
}
#endif

} // namespace

struct ToolRegistry::Impl {
    std::mutex mutex;
    Tools tools;
#if defined(_WIN32) || defined(__linux__)
    std::map<std::string, std::filesystem::path, std::less<>> plugins;
#endif
};

ToolRegistry::ToolRegistry() : impl_(std::make_unique<Impl>()) {}
ToolRegistry::~ToolRegistry() = default;

void ToolRegistry::add(ToolInfo info, ToolFunction tool) {
    const auto entry = make_tool(std::move(info), std::move(tool));
    const std::lock_guard lock(impl_->mutex);
    if (!impl_->tools.try_emplace(entry->info.id, entry).second) {
        throw std::invalid_argument("Duplicate tool ID: " + entry->info.id);
    }
}

std::vector<ToolInfo> ToolRegistry::tools() const {
    const std::lock_guard lock(impl_->mutex);
    std::vector<ToolInfo> result;
    result.reserve(impl_->tools.size());
    for (const auto& [id, tool] : impl_->tools) {
        result.push_back(tool->info);
    }
    return result;
}

std::string ToolRegistry::run(std::string_view id, const Document& document, std::string_view options_json) const {
    std::shared_ptr<const Tool> tool;
    {
        const std::lock_guard lock(impl_->mutex);
        const auto found = impl_->tools.find(id);
        if (found == impl_->tools.end()) {
            throw std::out_of_range("Unknown tool ID: " + std::string(id));
        }
        tool = found->second;
    }
    return tool->run(document, options_json);
}

std::vector<PluginLoadResult> ToolRegistry::load_plugins(const std::filesystem::path& directory) {
#if defined(_WIN32) || defined(__linux__)
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (is_plugin(entry)) {
            paths.push_back(entry.path());
        }
    }
    std::sort(paths.begin(), paths.end());

    std::vector<PluginLoadResult> results;
    results.reserve(paths.size());
    for (const auto& path : paths) {
        PluginLoadResult result{path, PluginLoadStatus::failed, {}, 0, {}};
        try {
            const auto absolute = std::filesystem::canonical(path).make_preferred();
            const auto module = std::make_shared<Module>(absolute);
            const auto* plugin = module->descriptor();
            if (!plugin || plugin->abi_version != CYTEXTLAB_PLUGIN_ABI_V1) {
                throw std::runtime_error("Incompatible plugin ABI");
            }
            if (!plugin->id || !*plugin->id || !plugin->version || !*plugin->version ||
                !plugin->tools || !plugin->tool_count) {
                throw std::runtime_error("Invalid plugin descriptor");
            }
            result.plugin_id = plugin->id;
            Tools staged;
            for (std::size_t index = 0; index < plugin->tool_count; ++index) {
                const auto& tool = plugin->tools[index];
                if (!tool.id || !tool.name || !tool.description || !tool.run) {
                    throw std::runtime_error("Invalid tool descriptor");
                }
                const auto entry = make_tool({tool.id, tool.name, tool.description, plugin->id, plugin->version},
                    [module, run = tool.run](const Document& document, std::string_view options) {
                    return run_plugin_tool(run, document, options);
                });
                if (!staged.try_emplace(entry->info.id, entry).second) {
                    throw std::runtime_error("Duplicate tool ID in plugin: " + std::string(tool.id));
                }
            }

            const std::lock_guard lock(impl_->mutex);
            const auto loaded = impl_->plugins.find(result.plugin_id);
            if (loaded != impl_->plugins.end()) {
                if (loaded->second != absolute) {
                    throw std::runtime_error("Duplicate plugin ID: " + result.plugin_id);
                }
                result.status = PluginLoadStatus::already_loaded;
            } else {
                for (const auto& [id, tool] : staged) {
                    if (impl_->tools.contains(id)) {
                        throw std::runtime_error("Duplicate tool ID: " + id);
                    }
                }
                impl_->plugins.emplace(result.plugin_id, absolute);
                impl_->tools.merge(staged);
                result.status = PluginLoadStatus::loaded;
            }
            result.tool_count = plugin->tool_count;
        } catch (const std::exception& error) {
            result.error = error.what();
        }
        results.push_back(std::move(result));
    }
    return results;
#else
    (void)directory;
    throw std::runtime_error("Native plugins are supported on Windows and Linux");
#endif
}

} // namespace cytextlab
