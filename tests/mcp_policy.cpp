#include "mcp_gateway.hpp"
#include "cytextlab/tools.hpp"

#include <iostream>

namespace {

bool rejects(const std::function<void()>& call) {
    try {
        call();
    } catch (const cymcp::Error&) {
        return true;
    }
    return false;
}

void verify(bool code_mode) {
    using cymcp::Json;
    const cymcp::Policy operations([](const cymcp::CallContext& context, const std::string& name, const Json&) {
        return context.principal == "alice" && name == "text.analyze"
            ? cymcp::Decision::allow : cymcp::Decision::deny;
    });
    const auto gateway = cytextlab::app::make_mcp_gateway(std::make_shared<cytextlab::ToolRegistry>(),
        operations, cymcp::Policy::allow_all(), {}, code_mode);
    cymcp::CallContext alice;
    alice.principal = "alice";
    cymcp::CallContext bob;
    bob.principal = "bob";
    const Json args = {{"name", "text.analyze"}, {"arguments", {{"text", "One cat. Two cats."}}},
                       {"grep", {{"text", "count"}, {"limit", 1}}}};
    const auto result = gateway.tools->invoke("cy_tools_call", args, alice);
    const Json read = {{"uri", result.at("resource").at("uri")}};
    gateway.tools->invoke("cy_resources_read", read, alice);
    if (!rejects([&] { gateway.tools->invoke("cy_tools_call", args, bob); }) ||
        !rejects([&] { gateway.tools->invoke("cy_resources_read", read, bob); })) {
        throw std::runtime_error("MCP access or result ownership policy was bypassed");
    }
    if (code_mode && !rejects([&] {
            gateway.tools->invoke("cy_tools_execute",
                {{"code", "return await tools.call('text.analyze', {text: 'One cat.'});"}}, bob);
        })) {
        throw std::runtime_error("Code Mode bypassed the operation policy");
    }
    alice.cancellation.cancel();
    if (!rejects([&] { gateway.tools->invoke("cy_tools_call", args, alice); })) {
        throw std::runtime_error("The gateway accepted a cancelled invocation");
    }
}

} // namespace

int main() {
    try {
        verify(false);
#ifdef CYTEXTLAB_MCP_CODE_MODE
        verify(true);
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
