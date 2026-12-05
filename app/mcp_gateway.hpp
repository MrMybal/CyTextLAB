#pragma once

#include <cymcp/resources.hpp>

namespace cytextlab {
class ToolRegistry;

namespace app {

struct McpGateway {
    std::shared_ptr<const cymcp::Registry> tools;
    std::shared_ptr<cymcp::ResourceRegistry> resources;
};

inline constexpr char agent_guide_uri[] = "cytextlab://documentation/ai";

McpGateway make_mcp_gateway(std::shared_ptr<const ToolRegistry> tools,
                            cymcp::Policy operation_policy, cymcp::Policy resource_policy,
                            cymcp::ToolGatewayOptions options = {}, bool code_mode = false);

} // namespace app
}
