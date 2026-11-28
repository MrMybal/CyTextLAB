#include "tools.hpp"
#include "model_hub.hpp"

#include "cytextlab/cytextlab.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {

using namespace cytextlab;
using nlohmann::json;

std::string utf8_path(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

const ModelSpec& detector_spec(std::string_view name) {
    if (name == "almanach") {
        return almanach_xlmr_model();
    }
    if (name == "detectrl-x") {
        return detectrl_x_model();
    }
    throw std::invalid_argument("Choose almanach or detectrl-x");
}

Document read_text(const json& parameters, const char* field) {
    const auto& text = parameters.at(field).get_ref<const std::string&>();
    if (text.empty() || text.size() > 200'000) {
        throw std::invalid_argument("Text must contain 1 to 200000 UTF-8 bytes");
    }
    const auto format = parameters.value("format", std::string("plain")) == "markdown"
        ? TextFormat::markdown : TextFormat::plain;
    return Document::from_text(text, {parameters.value("locale", std::string("fr")), format});
}

json compare(const json& parameters) {
    const auto left = read_text(parameters, "left");
    const auto right = read_text(parameters, "right");
    const auto distance = style_distance(style_profile(left), style_profile(right));
    const auto shared = shared_passages(left, right);
    auto passages = json::array();
    const auto shown = std::min<std::size_t>(shared.passages.size(), 200);
    for (std::size_t index = 0; index < shown; ++index) {
        const auto& passage = shared.passages[index];
        passages.push_back({{"left", {passage.left.begin, passage.left.end}},
                            {"right", {passage.right.begin, passage.right.end}},
                            {"words", passage.words}});
    }
    return {{"style_distance", distance ? json(*distance) : json(nullptr)}, {"offset_unit", "utf8_bytes"},
            {"shared_passages", std::move(passages)}, {"truncated", shared.truncated || shown < shared.passages.size()}};
}

// Engine output is parsed separately so that a malformed result is not reported as a bad request.
json parse_output(const std::string& text) {
    try {
        return json::parse(text);
    } catch (const json::exception& error) {
        throw std::runtime_error(std::string("The analysis produced invalid JSON: ") + error.what());
    }
}

struct Engine {
    std::filesystem::path model_cache;
    ToolRegistry tools;

    Engine(const wchar_t* cache, const wchar_t* plugins)
        : model_cache(cache ? std::filesystem::absolute(cache) : app::default_model_cache()) {
        const auto folder = plugins ? std::filesystem::path(plugins) : app::executable_directory() / "plugins";
        for (const auto& result : app::register_tools(tools, folder, model_cache)) {
            if (result.status == PluginLoadStatus::failed) {
                std::cerr << result.path << ' ' << result.error << '\n';
            }
        }
    }

    json local_models() const {
        auto models = json::array();
#ifdef CYTEXTLAB_WITH_XLMR
        for (const auto* spec : {&almanach_xlmr_model(), &detectrl_x_model()}) {
            const auto root = model_cache / spec->id / spec->version;
            const auto complete = std::ranges::all_of(spec->artifacts, [&](const ModelArtifact& artifact) {
                std::error_code error;
                const auto path = root / artifact.filename;
                if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error))) {
                    return false;
                }
                const auto size = std::filesystem::file_size(path, error);
                return !error && (!artifact.size || size == *artifact.size);
            });
            if (complete) {
                models.push_back({{"root", utf8_path(root)}, {"package", app::model_package(*spec).to_json()}});
            }
        }
#endif
        return models;
    }

    json install_model(std::string_view name, const app::HubProgress& progress) const {
#ifdef CYTEXTLAB_WITH_XLMR
        cymodelhub::Client hub;
        const auto model = app::install_detector_model(hub, detector_spec(name), model_cache, progress);
        return utf8_path(model.entry.parent_path());
#else
        (void)name;
        (void)progress;
        throw std::runtime_error("Model installation requires a build with XLM-R enabled");
#endif
    }

    json invoke(std::string_view operation, const json& parameters) const {
        if (operation == "cytextlab_analyze") {
            return parse_output(report_json(read_text(parameters, "text")));
        }
        if (operation == "cytextlab_compare") {
            return compare(parameters);
        }
        if (operation == "cytextlab_list_tools") {
            auto catalogue = json::array();
            for (const auto& tool : tools.tools()) {
                catalogue.push_back({{"id", tool.id}, {"name", tool.name}, {"description", tool.description},
                                     {"plugin_id", tool.plugin_id}, {"plugin_version", tool.plugin_version}});
            }
            return {{"tools", std::move(catalogue)}};
        }
        if (operation == "cytextlab_run_tool") {
            const auto& id = parameters.at("tool").get_ref<const std::string&>();
            const auto catalogue = tools.tools();
            if (std::ranges::none_of(catalogue, [&](const ToolInfo& tool) { return tool.id == id; })) {
                throw std::invalid_argument("Unknown CyTextLab tool: " + id);
            }
            const auto options = parameters.value("options", json::object()).dump();
            return {{"tool", id}, {"result", parse_output(tools.run(id, read_text(parameters, "text"), options))}};
        }
        if (operation == "local_models") {
            return local_models();
        }
        throw std::invalid_argument("Unknown CyTextLab operation");
    }
};

char* response(const json& value) {
    const auto bytes = value.dump(-1, ' ', false, json::error_handler_t::replace);
    auto result = std::make_unique<char[]>(bytes.size() + 1);
    std::memcpy(result.get(), bytes.c_str(), bytes.size() + 1);
    return result.release();
}

char* error_response(const char* code, const char* message) noexcept {
    try {
        return response({{"error", {{"code", code}, {"message", message}}}});
    } catch (...) {
        return nullptr;
    }
}

} // namespace

extern "C" __declspec(dllexport) void* cytextlab_open(const wchar_t* cache, const wchar_t* plugins) noexcept {
    try {
        return new Engine(cache, plugins);
    } catch (...) {
        return nullptr;
    }
}

extern "C" __declspec(dllexport) char* cytextlab_invoke(const void* handle, const char* operation,
                                                      const char* parameters) noexcept {
    try {
        if (!handle || !operation || !parameters) {
            return error_response("InvalidParameters", "Missing engine handle, operation or parameters");
        }
        return response({{"result", static_cast<const Engine*>(handle)->invoke(operation, json::parse(parameters))}});
    } catch (const json::exception& error) {
        return error_response("InvalidParameters", error.what());
    } catch (const std::invalid_argument& error) {
        return error_response("InvalidParameters", error.what());
    } catch (const cymodelhub::Error& error) {
        return error_response(error.code.c_str(), error.what());
    } catch (const std::exception& error) {
        return error_response("AnalysisFailed", error.what());
    } catch (...) {
        return error_response("AnalysisFailed", "Unknown native analysis failure");
    }
}

extern "C" __declspec(dllexport) char* cytextlab_install_detector(const void* handle, const char* name,
                                                                int (*progress)(const char*)) noexcept {
    try {
        if (!handle || !name) {
            return error_response("InvalidParameters", "Missing engine handle or detector name");
        }
        return response({{"result", static_cast<const Engine*>(handle)->install_model(name, [progress](const json& job) {
            return !progress || progress(job.dump().c_str()) != 0;
        })}});
    } catch (const cymodelhub::Error& error) {
        return error_response(error.code.c_str(), error.what());
    } catch (const std::exception& error) {
        return error_response("InstallationError", error.what());
    } catch (...) {
        return error_response("InstallationError", "Unknown CyModelHub failure");
    }
}

extern "C" __declspec(dllexport) void cytextlab_free(char* result) noexcept {
    delete[] result;
}

extern "C" __declspec(dllexport) void cytextlab_close(void* handle) noexcept {
    delete static_cast<Engine*>(handle);
}
