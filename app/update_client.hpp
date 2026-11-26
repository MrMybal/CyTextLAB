#pragma once

#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace cytextlab::app {

enum class UpdateInstallation { portable, repair_needed, offline, online };
enum class UpdateCommand { startup, confirm, check };
enum class UpdateWindow { update, rollback };

struct UpdateResult {
    UpdateCommand command;
    int exit_code = -1;
    std::string error;
    std::string version;
    std::string message;
};

class UpdateClient {
public:
    explicit UpdateClient(const std::filesystem::path& installation_root);
    ~UpdateClient();

    UpdateInstallation installation() const noexcept { return installation_; }
    const std::filesystem::path& settings() const noexcept { return settings_; }
    const std::filesystem::path& models() const noexcept { return models_; }
    bool start(UpdateCommand command);
    std::optional<UpdateResult> poll();
    bool open_window(UpdateWindow window, std::wstring_view relaunch_arguments);
    bool busy() const noexcept;

private:
    std::filesystem::path engine_;
    std::filesystem::path settings_;
    std::filesystem::path models_;
    UpdateInstallation installation_ = UpdateInstallation::portable;
    void* window_process_ = nullptr;
    std::future<UpdateResult> result_;
    std::jthread worker_;
};

} // namespace cytextlab::app
