#include "analysis_operations.hpp"
#include "cytextlab/cytextlab.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <stdexcept>

namespace cytextlab::app {
namespace {
using nlohmann::json;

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
} // namespace

json invoke_analysis(const ToolRegistry& tools, std::string_view operation, const json& parameters) {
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
    throw std::invalid_argument("Unknown CyTextLab operation");
}

} // namespace cytextlab::app
