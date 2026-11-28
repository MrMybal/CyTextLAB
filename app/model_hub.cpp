#include "model_hub.hpp"

namespace cytextlab::app {
namespace {

using cymodelhub::Availability;
using cymodelhub::Error;

cymodelhub::Requirement requirement(const cymodelhub::Package& package) {
    cymodelhub::Requirement result;
    result.repository = package.repository;
    result.revision = package.revision;
    result.format = package.format;
    result.files = package.files;
    result.integrity = "hashes";
    return result;
}

std::filesystem::path shared_entry(const cymodelhub::Resolution& resolution, const cymodelhub::Package& package) {
    auto entry = resolution.entry.empty() ? resolution.path : resolution.entry;
    if (std::filesystem::is_directory(entry)) {
        entry /= package.entry;
    }
    if (!entry.is_absolute() || entry.filename() != package.entry || !std::filesystem::is_regular_file(entry)) {
        throw Error("InvalidModelPath", "CyModelHub returned an invalid path for the detector weights");
    }
    return entry;
}

} // namespace

cymodelhub::Package model_package(const ModelSpec& spec) {
    const auto& weights = spec.artifacts.at(0);
    constexpr std::string_view host = "https://huggingface.co/";
    const auto end = weights.url.find("/resolve/", host.size());
    if (!weights.url.starts_with(host) || end == std::string::npos) {
        throw std::invalid_argument("The detector needs a pinned Hugging Face model repository");
    }
    cymodelhub::Package package;
    package.name = spec.id;
    package.repository = weights.url.substr(host.size(), end - host.size());
    package.revision = spec.version;
    package.source = "Hugging Face";
    package.url = weights.url.substr(0, end);
    package.application = "CyTextLab";
    package.format = "safetensors";
    package.architecture = "XLM-RoBERTa";
    package.type = "model";
    package.modality = "text";
    package.entry = weights.filename;
    for (const auto& artifact : spec.artifacts) {
        package.files.push_back({artifact.filename, artifact.size, artifact.sha256,
                                 artifact.filename == package.entry ? "weights" : "tokenizer"});
    }
    return package;
}

ModelLocation find_detector_model(cymodelhub::Client& hub, const ModelSpec& spec,
                                  const std::filesystem::path& local_cache, bool verify) {
    const auto package = model_package(spec);
    const auto need = requirement(package);
    cymodelhub::Resolution resolution;
    std::string unavailable;
    try {
        resolution = hub.check(need);
        if (verify && resolution.status == Availability::unverified && resolution.model) {
            hub.wait(hub.verify(resolution.model->id));
            resolution = hub.check(need);
        }
        if (resolution.ready()) {
            return {Availability::ready, shared_entry(resolution, package), {}, true};
        }
    } catch (const Error& error) {
        if (error.code != "ServiceUnavailable") {
            throw;
        }
        unavailable = error.what();
    }
    if (!local_cache.empty()) {
        if (const auto directory = ModelStore(local_cache).locate(spec)) {
            return {Availability::ready, *directory / package.entry, {}, false, !unavailable.empty()};
        }
    }
    if (!unavailable.empty()) {
        throw Error("ServiceUnavailable", unavailable + ". " + model_hub_setup_url);
    }
    std::string detail = resolution.status_name;
    for (const auto& reason : resolution.reasons) {
        detail += "\n" + reason;
    }
    return {resolution.status, {}, std::move(detail), true};
}

ModelLocation install_detector_model(cymodelhub::Client& hub, const ModelSpec& spec,
                                     const std::filesystem::path& local_cache, const HubProgress& progress) {
    auto current = find_detector_model(hub, spec, local_cache, true);
    if (current.status == Availability::ready) {
        return current;
    }
    if (current.status != Availability::absent && current.status != Availability::installing &&
        current.status != Availability::incomplete) {
        throw Error("ModelUnavailable", current.detail);
    }
    cymodelhub::InstallRequest request;
    request.package = model_package(spec);
    const auto installation = hub.install(std::move(request));
    hub.wait(installation, std::chrono::hours(24), [&](const cymodelhub::Json& job) {
        if (progress && !progress(job) && job.value("state", "") == "running") {
            hub.leave(installation);
            throw Error("Paused", "CyTextLab stopped waiting for the CyModelHub installation");
        }
    });
    current = find_detector_model(hub, spec, {}, false);
    if (current.status != Availability::ready) {
        throw Error("ModelUnavailable", current.detail);
    }
    return current;
}

} // namespace cytextlab::app
