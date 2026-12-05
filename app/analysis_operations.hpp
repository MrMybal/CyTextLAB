#pragma once

#include <nlohmann/json.hpp>
#include <string_view>

namespace cytextlab {
class ToolRegistry;

namespace app {
nlohmann::json invoke_analysis(const ToolRegistry& tools, std::string_view operation,
                               const nlohmann::json& parameters);
}
}
