#include "tools.hpp"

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

const ModelSpec& detector_spec(const json& parameters) {
    const auto& name = parameters.at("name").get_ref<const std::string&>();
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
            auto files = json::array();
            for (const auto& artifact : spec->artifacts) {
                std::error_code error;
                const auto path = root / artifact.filename;
                if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error))) {
                    break;
                }
                const auto size = std::filesystem::file_size(path, error);
                if (error || (artifact.size && size != *artifact.size)) {
                    break;
                }
                files.push_back({{"path", artifact.filename}, {"size", size}, {"sha256", artifact.sha256},
                                 {"required", true}});
            }
            if (files.size() == spec->artifacts.size()) {
                const auto& url = spec->artifacts.front().url;
                const auto host_end = url.find('/', url.find("://") + 3) + 1;
                const auto repository = url.substr(host_end, url.find("/resolve/") - host_end);
                models.push_back({{"root", utf8_path(root)},
                                  {"package", {{"identity", {{"name", spec->id}, {"repository", repository},
                                                             {"revision", spec->version}}},
                                               {"provenance", {{"source", "Hugging Face"}, {"url", url},
                                                               {"application", "CyTextLab"}}},
                                               {"classification", {{"format", "safetensors"}, {"modality", "text"},
                                                                   {"architecture", "XLM-RoBERTa"}}},
                                               {"entry", spec->artifacts.front().filename}, {"files", std::move(files)}}}});
            }
        }
#endif
        return models;
    }

    json model_installation(const json& parameters) const {
#if defined(CYTEXTLAB_WITH_XLMR) && defined(CYTEXTLAB_WITH_CURL)
        const auto& spec = detector_spec(parameters);
        const auto installed = ModelStore(model_cache).locate(spec);
        auto artifacts = json::array();
        for (const auto& artifact : spec.artifacts) {
            artifacts.push_back({{"filename", artifact.filename}, {"url", artifact.url}, {"sha256", artifact.sha256},
                                 {"size", artifact.size.value()}});
        }
        if (!installed && std::filesystem::exists(std::filesystem::symlink_status(model_cache / spec.id / spec.version))) {
            throw std::runtime_error("The model directory already exists with invalid or incomplete files");
        }
        return {{"installed", installed ? json(utf8_path(*installed)) : json(nullptr)},
                {"revision", spec.version}, {"artifacts", std::move(artifacts)}};
#else
        (void)parameters;
        throw std::runtime_error("Model installation requires a build with XLM-R and HTTPS enabled");
#endif
    }

    json install_model(const json& parameters) const {
        const auto& spec = detector_spec(parameters);
        return utf8_path(ModelStore(model_cache).install(spec, [&](const ModelArtifact& artifact, const auto& target) {
            const auto& filename = parameters.at("artifacts").at(artifact.filename).get_ref<const std::string&>();
            const auto source = std::filesystem::path(std::u8string(filename.begin(), filename.end()));
            std::filesystem::copy_file(source, target);
        }));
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
        if (operation == "model_installation") {
            return model_installation(parameters);
        }
        if (operation == "install_model") {
            return install_model(parameters);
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
    } catch (const std::exception& error) {
        return error_response("AnalysisFailed", error.what());
    } catch (...) {
        return error_response("AnalysisFailed", "Unknown native analysis failure");
    }
}

extern "C" __declspec(dllexport) void cytextlab_free(char* result) noexcept {
    delete[] result;
}

extern "C" __declspec(dllexport) void cytextlab_close(void* handle) noexcept {
    delete static_cast<Engine*>(handle);
}
