#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>

namespace cytextlab::app {

struct ModelLocation;

class ModelsPanel {
public:
    using ChooseFolder = std::function<std::optional<std::filesystem::path>()>;
    ModelsPanel(std::filesystem::path cache, ChooseFolder choose_folder);
    ~ModelsPanel();

    static constexpr bool enabled =
#ifdef CYTEXTLAB_WITH_XLMR
        true;
#else
        false;
#endif

    static void register_translations();
    void open(bool storage_options = false);
    bool draw();

private:
    enum class Status { unchecked, installed, missing, installing, incomplete, unverified, invalid, unavailable, error, paused };
    struct ModelState {
        Status status{Status::unchecked};
        std::string detail;
        std::filesystem::path entry;
        bool shared{};
        bool hub_unavailable{};
    };
    struct Transfer {
        std::atomic<std::uintmax_t> bytes{};
        std::atomic<bool> pause{};
        std::atomic<bool> publishing{};
    };
    struct StorageState {
        std::filesystem::path shared_root;
        std::filesystem::path cache_root;
        bool shared{};
        std::string error;
    };

    static ModelState from_location(ModelLocation model);
    static ModelState from_error(const std::exception& error);
    void check_models();
    void download(std::size_t index);
    void request_storage(bool save);
    void draw_storage();

    std::filesystem::path cache_;
    ChooseFolder choose_folder_;
    std::array<ModelState, 2> models_;
    std::shared_ptr<Transfer> transfer_;
    std::future<decltype(models_)> check_;
    std::future<ModelState> installation_;
    std::future<StorageState> storage_request_;
    std::optional<StorageState> storage_;
    std::string storage_error_;
    std::size_t installing_{};
    bool saving_storage_{};
    bool restart_required_{};
    bool show_storage_{};
    bool open_popup_{};
    bool visible_{};
};

} // namespace cytextlab::app
