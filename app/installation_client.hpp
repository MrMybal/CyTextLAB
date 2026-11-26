#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace cytextlab::app {

int run_captured_command(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
                         const std::function<void(std::string_view)>& on_line,
                         std::stop_token stop = {}, const std::atomic<bool>* close_input = nullptr);

// Runs the installed CyToolsCore host and delivers one line at a time to its caller.
int run_installation_command(const std::vector<std::wstring>& arguments,
                             const std::function<void(std::string_view)>& on_line,
                             const std::atomic<bool>* pause = nullptr);

} // namespace cytextlab::app
