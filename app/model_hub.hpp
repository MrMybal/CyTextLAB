#pragma once

#include "cytextlab/models.hpp"

#include <cymodelhub/client.hpp>

namespace cytextlab::app {

inline constexpr auto model_hub_setup_url = "https://github.com/MrMybal/CyModelHub/releases/latest";

struct ModelLocation {
    cymodelhub::Availability status;
    std::filesystem::path entry;
    std::string detail;
    bool shared = false;
    bool hub_unavailable = false;
};

cymodelhub::Package model_package(const ModelSpec& spec);
ModelLocation find_detector_model(cymodelhub::Client& hub, const ModelSpec& spec,
                                  const std::filesystem::path& local_cache, bool verify = false);

// Progress returns false when this caller wants to leave the installation.
using HubProgress = std::function<bool(const cymodelhub::Json&)>;
ModelLocation install_detector_model(cymodelhub::Client& hub, const ModelSpec& spec,
                                     const std::filesystem::path& local_cache, const HubProgress& progress = {});

} // namespace cytextlab::app
