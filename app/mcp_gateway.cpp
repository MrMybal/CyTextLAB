#include "mcp_gateway.hpp"
#include "analysis_operations.hpp"
#include "mcp_content.hpp"

#include <cymcp/insight.hpp>
#ifdef CYTEXTLAB_MCP_CODE_MODE
#include <cymcp/code_mode.hpp>
#endif

#include "cytextlab/tools.hpp"

#include <algorithm>

namespace cytextlab::app {
namespace {

using cymcp::Json;
static_assert(std::string_view(cymcp::version) == "0.8.0", "CyTextLab requires CyMCPSDK 0.8.0");

std::shared_ptr<const cymcp::SchemaValidation> analysis_schema_validation(const Json& input,
                                                                          const Json& output) {
    // Keep the CyTools schemas on the wire. Adapt the two existing keywords outside
    // the SDK schema profile, and enforce the digest pattern after structural validation.
    auto portable_input = input;
    for (auto& property : portable_input.at("properties")) {
        property.erase("x-cy-kind");
    }
    auto portable_output = output;
    const bool has_digest = output.at("properties").contains("source");
    if (has_digest) {
        portable_output["properties"]["source"]["properties"]["sha256"].erase("pattern");
    }
    return std::make_shared<cymcp::SchemaValidation>(cymcp::SchemaValidation{
        [=](const Json& schema) {
            cymcp::check_schema(schema == input ? portable_input : portable_output);
        },
        [=](const Json& value, const Json& schema) {
            if (schema == input) {
                cymcp::validate(value, portable_input);
                return;
            }
            cymcp::validate(value, portable_output);
            if (has_digest) {
                const auto& digest = value.at("source").at("sha256").get_ref<const std::string&>();
                if (digest.size() != 64 || !std::ranges::all_of(digest, [](char c) {
                        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                    })) {
                    throw cymcp::Error("InvalidResult", "Invalid SHA-256 digest");
                }
            }
        }});
}

} // namespace

McpGateway make_mcp_gateway(std::shared_ptr<const ToolRegistry> tools,
                            cymcp::Policy operation_policy, cymcp::Policy resource_policy,
                            cymcp::ToolGatewayOptions options, bool code_mode) {
    if (!tools) {
        throw std::invalid_argument("A CyTextLab tool registry is required");
    }
    auto registry = std::make_shared<cymcp::Registry>(std::move(operation_policy));
    auto operation_lock = std::make_shared<std::mutex>();
    const auto manifest = Json::parse(operation_manifest);
    const auto installed = tools->tools();
    for (const auto& entry : manifest.at("operations")) {
        const auto id = entry.at("id").get<std::string>();
        auto name = id.substr(std::string_view("cytextlab_").size());
        name.insert(0, id == "cytextlab_analyze" || id == "cytextlab_compare" ? "text." : "native.");
        const auto& input = entry.at("inputSchema");
        const auto& output = entry.at("outputSchema");
        auto description = entry.at("description").get<std::string>();
        if (id == "cytextlab_run_tool") {
            for (const auto& tool : installed) {
                description += "\n" + tool.id + " — " + tool.name + ": " + tool.description;
            }
        }
        registry->add({name, std::move(description), input, output, true,
            [tools, operation_lock, id](const Json& args, const cymcp::CallContext& context) {
                CYMCP_INSIGHT_SCOPE("CyTextLab/Analysis");
                context.cancellation.check();
                std::lock_guard lock(*operation_lock);
                context.cancellation.check();
                Json result;
                try {
                    result = invoke_analysis(*tools, id, args);
                } catch (const std::invalid_argument& error) {
                    throw cymcp::Error("InvalidParameters", error.what());
                }
                context.cancellation.check();
                return result;
            }, analysis_schema_validation(input, output)});
    }

    auto resources = std::make_shared<cymcp::ResourceRegistry>(std::move(resource_policy), options.resources);
    if (std::ranges::any_of(options.documentation, [](const auto& link) { return link.uri == agent_guide_uri; })) {
        const std::string_view guide(agent_guide, sizeof(agent_guide) - 1);
        resources->add({agent_guide_uri, "CyTextLab AI guide", "CyTextLab MCP workflow",
            "text/markdown", guide.size(), false, {},
            [guide](std::size_t offset, std::size_t length, const cymcp::CallContext& context) {
                context.cancellation.check();
                return std::string(guide.substr(offset, length));
            }});
    }
    if (code_mode) {
#ifdef CYTEXTLAB_MCP_CODE_MODE
        cymcp::CodeModeOptions code_options;
        code_options.gateway = std::move(options);
        cymcp::CodeModeGateway gateway(registry, std::move(code_options), resources);
        return {gateway.tools(), gateway.resources()};
#else
        throw std::invalid_argument("CyTextLab was built without Code Mode");
#endif
    }
    cymcp::ToolGateway gateway(registry, std::move(options), resources);
    return {gateway.tools(), gateway.resources()};
}

} // namespace cytextlab::app
