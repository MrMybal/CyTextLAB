#include "tools.hpp"

#include "model_hub.hpp"
#include "cytextlab/onnx.hpp"
#include "cytextlab/report.hpp"

#include <windows.h>
#include <mutex>
#include <stdexcept>

namespace cytextlab::app {

std::filesystem::path executable_directory() {
    // The module containing this code: CyTextLab.exe, CyTextLabMCP.exe or CyTextLabEngine.dll loaded by Python.
    HMODULE module{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&executable_directory), &module)) {
        module = nullptr;
    }
    std::wstring buffer(32768, L'\0');
    const auto len = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (!len || len >= buffer.size()) {
        throw std::runtime_error("Could not locate the CyTextLab executable");
    }
    buffer.resize(len);
    return std::filesystem::path(buffer).parent_path();
}

std::filesystem::path application_data_directory() {
    return executable_directory().parent_path() / "data";
}

std::filesystem::path default_model_cache() {
    return application_data_directory() / "models";
}

std::wstring quote_argument(std::wstring_view value) {
    std::wstring escaped = L"\"";
    std::size_t backslashes{};
    for (const auto character : value) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        escaped.append(backslashes * (character == L'"' ? 2 : 1), L'\\');
        if (character == L'"') {
            escaped += L'\\';
        }
        escaped += character;
        backslashes = 0;
    }
    escaped.append(backslashes * 2, L'\\');
    return escaped + L'"';
}

std::vector<PluginLoadResult> register_tools(ToolRegistry& registry, const std::filesystem::path& plugins,
                                             const std::filesystem::path& model_cache) {
#ifdef CYTEXTLAB_WITH_XLMR
    struct DetectorState {
        std::once_flag initialized;
        std::unique_ptr<AiDetector> detector;
    };
    const auto add_detector = [&](ToolInfo info, bool detectrl_x) {
        registry.add(std::move(info), [model_cache, detectrl_x, state = std::make_shared<DetectorState>()]
                (const Document& document, std::string_view) {
            std::call_once(state->initialized, [&] {
                cymodelhub::Client hub;
                const auto& spec = detectrl_x ? detectrl_x_model() : almanach_xlmr_model();
                const auto model = find_detector_model(hub, spec, model_cache, true);
                if (model.status != cymodelhub::Availability::ready) {
                    throw cymodelhub::Error("ModelUnavailable", spec.id + ": " + model.detail);
                }
                const auto directory = model.entry.parent_path();
                state->detector = detectrl_x ? make_detectrl_x_detector(directory, 50, 0.5, XlmrLongText::chunk)
                                             : make_almanach_xlmr_detector(directory, 50, 0.5, XlmrLongText::chunk);
            });
            const auto assessment = state->detector->assess(document);
            return report_json(document, {}, &assessment);
        });
    };
    add_detector({"ai.almanach", "ALMAnaCH", "Signal IA en français · modèle externe requis", {}, {}}, false);
    add_detector({"ai.detectrl_x", "DetectRL-X", "Signal IA en français · modèle externe requis", {}, {}}, true);
#else
    (void)model_cache;
#endif
    if (!std::filesystem::exists(plugins)) {
        return {};
    }
    return registry.load_plugins(plugins);
}

} // namespace cytextlab::app
