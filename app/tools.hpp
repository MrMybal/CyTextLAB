#pragma once

#include "cytextlab/tools.hpp"

namespace cytextlab::app {

std::filesystem::path executable_directory();
std::filesystem::path application_data_directory();
std::filesystem::path default_model_cache();
std::wstring quote_argument(std::wstring_view value);
std::vector<PluginLoadResult> register_tools(ToolRegistry& registry, const std::filesystem::path& plugins,
                                             const std::filesystem::path& model_cache);

} // namespace cytextlab::app
