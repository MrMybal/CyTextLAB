#include "tools.hpp"
#include "analysis_operations.hpp"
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
        if (operation == "local_models") {
            return local_models();
        }
        return app::invoke_analysis(tools, operation, parameters);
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
