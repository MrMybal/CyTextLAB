#include "update_client.hpp"

#include "installation_client.hpp"
#include "tools.hpp"

#include <nlohmann/json.hpp>
#include <windows.h>

#include <chrono>
#include <fstream>
#include <system_error>
#include <vector>

namespace cytextlab::app {
namespace {

using Json = nlohmann::json;
constexpr auto app_id = "mrmybal.cytextlab";

std::string field(const Json& object, const char* name) {
    if (const auto value = object.find(name); value != object.end() && value->is_string()) {
        return value->get<std::string>();
    }
    return {};
}

std::filesystem::path path_field(const Json& object, const char* name) {
    const auto path = field(object, name);
    return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

bool same_path(const std::filesystem::path& left, const std::filesystem::path& right) {
    return left.is_absolute() && _wcsicmp(left.lexically_normal().c_str(), right.lexically_normal().c_str()) == 0;
}

UpdateResult request(const std::filesystem::path& executable, UpdateCommand command, std::stop_token stop) {
    UpdateResult result{command, -1, {}, {}, {}};
    std::vector<std::wstring> arguments{L"--json"};
    switch (command) {
        case UpdateCommand::startup: arguments.push_back(L"startup"); break;
        case UpdateCommand::confirm: arguments.push_back(L"confirm"); break;
        case UpdateCommand::check: arguments.insert(arguments.end(), {L"check", L"--auto"}); break;
    }
    Json last;
    std::string error;
    try {
        result.exit_code = run_captured_command(executable, arguments, [&](std::string_view line) {
            const auto event = Json::parse(line, nullptr, false);
            if (field(event, "type") == "result") {
                last = event;
            } else if (field(event, "level") == "error") {
                error = field(event, "message");
            }
        }, stop);
        result.error = field(last, "error");
        result.version = field(last, "latest_version");
        result.message = field(last, "message");
        if (result.message.empty()) {
            result.message = std::move(error);
        }
        if (last.is_null() && result.exit_code == 0) {
            result.exit_code = -1;
            result.message = "CyInstaller returned no result.";
        }
    } catch (const std::exception& exception) {
        result.message = exception.what();
    }
    return result;
}

} // namespace

UpdateClient::UpdateClient(const std::filesystem::path& installation_root)
    : engine_(installation_root / "_cyinstall"),
      settings_(installation_root / "data" / "settings"),
      models_(installation_root / "data" / "models") {
    const auto marker = installation_root / "bin" / "cyinstaller-release.txt";
    if (!std::filesystem::exists(marker) && !std::filesystem::exists(engine_)) {
        return;
    }
    installation_ = UpdateInstallation::repair_needed;
    if (!std::filesystem::is_regular_file(engine_ / "cyinstall.exe") ||
        !std::filesystem::is_regular_file(engine_ / "cyinstall-ui.exe") ||
        !std::filesystem::is_regular_file(engine_ / "cyinstaller.json")) {
        return;
    }
    std::ifstream metadata(engine_ / "app-install.json", std::ios::binary);
    const auto receipt = Json::parse(metadata, nullptr, false);
    const auto paths = receipt.find("paths");
    if (receipt.is_object() && receipt.value("portable", false)) {
        std::ifstream metadata(engine_ / "portable.json", std::ios::binary);
        const auto portable = Json::parse(metadata, nullptr, false);
        if (portable.is_object() && portable.value("portable_format", 0) == 1 &&
            field(portable, "app_id") == app_id && field(receipt, "app_id") == app_id &&
            path_field(receipt, "install_dir") == "." && paths != receipt.end() &&
            path_field(*paths, "config") == "data/settings" && path_field(*paths, "data") == "data/models") {
            installation_ = UpdateInstallation::online;
        }
        return;
    }
    if (field(receipt, "app_id") != app_id ||
        !same_path(path_field(receipt, "install_dir"), installation_root) || paths == receipt.end() ||
        !same_path(path_field(*paths, "config"), settings_) || !same_path(path_field(*paths, "data"), models_)) {
        return;
    }
    settings_ = path_field(*paths, "config");
    models_ = path_field(*paths, "data");
    std::ifstream mode_file(marker);
    std::string mode;
    std::getline(mode_file, mode);
    if (mode == "offline") {
        installation_ = UpdateInstallation::offline;
    } else if (mode == "online") {
        installation_ = UpdateInstallation::online;
    }
}

UpdateClient::~UpdateClient() {
    if (window_process_) {
        CloseHandle(window_process_);
    }
}

bool UpdateClient::busy() const noexcept {
    return result_.valid() || (window_process_ && WaitForSingleObject(window_process_, 0) == WAIT_TIMEOUT);
}

bool UpdateClient::start(UpdateCommand command) {
    if (busy() || installation_ == UpdateInstallation::portable ||
        installation_ == UpdateInstallation::repair_needed ||
        (command == UpdateCommand::check && installation_ != UpdateInstallation::online)) {
        return false;
    }
    std::promise<UpdateResult> promise;
    auto result = promise.get_future();
    worker_ = std::jthread([cli = engine_ / "cyinstall.exe", command, promise = std::move(promise)]
                           (std::stop_token stop) mutable {
        promise.set_value(request(cli, command, stop));
    });
    result_ = std::move(result);
    return true;
}

std::optional<UpdateResult> UpdateClient::poll() {
    if (!result_.valid() || result_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return std::nullopt;
    }
    auto result = result_.get();
    if (result.error == "NOT_INSTALLED") {
        installation_ = UpdateInstallation::repair_needed;
    }
    return result;
}

bool UpdateClient::open_window(UpdateWindow window, std::wstring_view relaunch_arguments) {
    if (busy() || installation_ == UpdateInstallation::portable ||
        installation_ == UpdateInstallation::repair_needed ||
        (window == UpdateWindow::update && installation_ != UpdateInstallation::online)) {
        return false;
    }
    const auto gui = engine_ / "cyinstall-ui.exe";
    auto command = quote_argument(gui.wstring());
    command += window == UpdateWindow::rollback ? L" startup --wait-pid " : L" update ui --wait-pid ";
    command += std::to_wstring(GetCurrentProcessId()) + L" --relaunch";
    if (!relaunch_arguments.empty()) {
        command += L" --relaunch-args " + quote_argument(relaunch_arguments);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    constexpr DWORD flags = CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW;
    if (!CreateProcessW(gui.c_str(), command.data(), nullptr, nullptr, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB,
                        nullptr, engine_.c_str(), &startup, &child) &&
        !CreateProcessW(gui.c_str(), command.data(), nullptr, nullptr, FALSE, flags, nullptr, engine_.c_str(),
                        &startup, &child)) {
        return false;
    }
    CloseHandle(child.hThread);
    if (window_process_) {
        CloseHandle(window_process_);
    }
    window_process_ = child.hProcess;
    return true;
}

} // namespace cytextlab::app
