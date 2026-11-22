#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace cytextlab::app {

// Runs the installed CyToolsCore host and delivers one line at a time to its caller.
int run_installation_command(const std::vector<std::wstring>& arguments,
                             const std::function<void(std::string_view)>& on_line,
                             const std::atomic<bool>* pause = nullptr);

} // namespace cytextlab::app
