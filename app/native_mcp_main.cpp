#include "mcp_gateway.hpp"
#include "cytextlab/tools.hpp"

#include <cymcp/insight.hpp>
#include <cymcp/mcp.hpp>
#if CYMCP_INSIGHT_ENABLED
#include <CyInsightLib/CyInsight.hpp>
#endif
#ifdef CYTEXTLAB_MCP_APP_TOOLS
#include "tools.hpp"
#endif
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include <cstdlib>
#include <fstream>
#include <iostream>

namespace {

using cymcp::Json;

cymcp::ToolGatewayOptions load_options(const std::filesystem::path& path,
                                      const std::filesystem::path& executable, bool documentation_enabled) {
    cymcp::ToolGatewayOptions options;
    if (!documentation_enabled) {
        return options;
    }
    if (path.empty()) {
        const auto manual = executable.parent_path().parent_path() / "Documentation" / "Documentation.html";
        const auto name = manual.generic_u8string();
        std::string uri = name.starts_with('/') ? "file://" : "file:///";
        for (const unsigned char c : name) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '/' || c == ':' || c == '.' || c == '-' || c == '_' || c == '~') {
                uri += static_cast<char>(c);
            } else {
                constexpr char hex[] = "0123456789ABCDEF";
                uri += '%';
                uri += hex[c >> 4];
                uri += hex[c & 15];
            }
        }
        options.documentation = {
            {"ai-guide", "CyTextLab AI guide", cytextlab::app::agent_guide_uri, "ai", "markdown",
             "text/markdown", "Tool discovery, result filtering and Code Mode", "en", {}},
            {"manual", "CyTextLab manual", uri + "#/en/overview", "app", "cydoc",
             "text/html", "Offline desktop application documentation", "en", {}}};
        return options;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("Cannot open the MCP documentation index");
    }
    std::string bytes(1024 * 1024 + 1, '\0');
    file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(file.gcount()));
    if (file.bad()) {
        throw std::runtime_error("Cannot read the MCP documentation index");
    }
    const auto entries = cymcp::parse_json(bytes);
    if (!entries.is_array()) {
        throw std::invalid_argument("The MCP documentation index must be an array");
    }
    for (const auto& entry : entries) {
        options.documentation.push_back({
            entry.at("id"), entry.at("title"), entry.at("uri"), entry.value("kind", "app"),
            entry.value("format", "link"), entry.value("mimeType", ""),
            entry.value("description", ""), entry.value("language", ""), entry.value("version", "")});
    }
    return options;
}

int run(const std::vector<std::string>& arguments, const std::filesystem::path& invoked_executable) {
    std::filesystem::path documentation, plugins, model_cache;
#ifdef CYTEXTLAB_MCP_CODE_MODE
    bool code_mode = true;
#else
    bool code_mode = false;
#endif
    bool documentation_enabled = true;
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const std::string_view arg(arguments[i]);
        if (arg == "--stdio") {
            continue;
        }
        if (arg == "--code-mode" || arg == "--no-code-mode") {
            code_mode = arg == "--code-mode";
            continue;
        }
        if (arg == "--no-documentation") {
            documentation_enabled = false;
            continue;
        }
        if ((arg == "--documentation-index" || arg == "--plugins" || arg == "--model-cache") &&
            i + 1 < arguments.size()) {
            auto path = std::filesystem::u8path(arguments[++i]);
            if (arg == "--documentation-index") {
                documentation = std::move(path);
            } else if (arg == "--plugins") {
                plugins = std::move(path);
            } else {
                model_cache = std::move(path);
            }
            continue;
        }
        std::cerr << "Usage: CyTextLabNativeMCP --stdio [--code-mode|--no-code-mode]"
                     " [--documentation-index FILE|--no-documentation]"
                     " [--plugins DIR] [--model-cache DIR]\n";
        return 2;
    }
#ifndef CYTEXTLAB_MCP_CODE_MODE
    if (code_mode) {
        std::cerr << "CyTextLab was built without Code Mode\n";
        return 2;
    }
#endif
#ifndef CYTEXTLAB_MCP_APP_TOOLS
    if (!model_cache.empty()) {
        std::cerr << "--model-cache requires the Windows desktop analysis tools\n";
        return 2;
    }
#endif

#if CYMCP_INSIGHT_ENABLED
    cyi::Session session;
#ifdef _WIN32
    if (const wchar_t* path = _wgetenv(L"CYMCP_TRACE_FILE"); path && *path) {
#else
    if (const char* path = std::getenv("CYMCP_TRACE_FILE"); path && *path) {
#endif
        cyi::Config config;
        config.file = cymcp::path_utf8(path);
        std::string error;
        if (!session.Start(config, error)) {
            std::cerr << "Could not start CyInsight capture\n";
        }
    }
#endif
    CYMCP_INSIGHT_THREAD_NAME("CyTextLab MCP");
    CYMCP_INSIGHT_SCOPE("CyTextLab/Serve");
    auto executable = invoked_executable;
#ifdef CYTEXTLAB_MCP_APP_TOOLS
    executable = cytextlab::app::executable_directory() / invoked_executable.filename();
#elif defined(__linux__)
    std::error_code executable_error;
    const auto resolved = std::filesystem::read_symlink("/proc/self/exe", executable_error);
    if (!executable_error) {
        executable = resolved;
    }
#endif
    if (!documentation_enabled && !documentation.empty()) {
        throw std::invalid_argument("Choose a documentation index or disable documentation");
    }
    auto options = load_options(documentation, std::filesystem::absolute(executable), documentation_enabled);
    auto tools = std::make_shared<cytextlab::ToolRegistry>();
#ifdef CYTEXTLAB_MCP_APP_TOOLS
    if (plugins.empty()) {
        plugins = cytextlab::app::executable_directory() / "plugins";
    }
    const auto loaded = cytextlab::app::register_tools(*tools, plugins,
        model_cache.empty() ? cytextlab::app::default_model_cache() : model_cache);
#else
    if (plugins.empty()) {
        const auto adjacent = executable.parent_path() / "plugins";
        const auto installed = executable.parent_path().parent_path() / CYTEXTLAB_MCP_PLUGINS_DIR;
        if (std::filesystem::is_directory(adjacent)) {
            plugins = adjacent;
        } else if (std::filesystem::is_directory(installed)) {
            plugins = installed;
        }
    }
    const auto loaded = plugins.empty() ? std::vector<cytextlab::PluginLoadResult>{} : tools->load_plugins(plugins);
#endif
    for (const auto& plugin : loaded) {
        if (plugin.status == cytextlab::PluginLoadStatus::failed) {
            std::cerr << "A CyTextLab plugin could not be loaded\n";
        }
    }
    const cymcp::Policy local([](const cymcp::CallContext& context, const std::string&, const Json&) {
        return context.principal == "local" ? cymcp::Decision::allow : cymcp::Decision::deny;
    });
    auto gateway = cytextlab::app::make_mcp_gateway(tools, local, local, std::move(options), code_mode);
    cymcp::McpServerOptions server_options;
    server_options.resources = gateway.resources;
    cymcp::McpServer server(*gateway.tools, "CyTextLab", std::move(server_options));
    server.serve_stdio(std::cin, std::cout);
    return 0;
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#else
int main(int argc, char** argv) {
#endif
    try {
        std::vector<std::string> arguments;
        for (int i = 1; i < argc; ++i) {
#ifdef _WIN32
            arguments.push_back(cymcp::path_utf8(argv[i]));
#else
            arguments.emplace_back(argv[i]);
#endif
        }
        return run(arguments, argv[0]);
    } catch (const std::exception&) {
        std::cerr << "Could not initialize CyTextLab MCP. Check SDK, plugins and documentation configuration.\n";
        return 1;
    }
}
