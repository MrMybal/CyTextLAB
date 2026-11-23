#include "models_panel.hpp"

#include "installation_client.hpp"
#include "cytextlab/models.hpp"

#include <cyui/Core.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace cytextlab::app {
namespace {

struct ModelEntry {
    const char* name;
    const wchar_t* argument;
    const ModelSpec& (*spec)();
};

constexpr std::array entries{
    ModelEntry{"ALMAnaCH", L"almanach", almanach_xlmr_model},
    ModelEntry{"DetectRL-X", L"detectrl-x", detectrl_x_model},
};

std::uintmax_t transfer_size(const ModelSpec& spec) {
    std::uintmax_t bytes{};
    for (const auto& artifact : spec.artifacts) {
        bytes += artifact.size.value_or(0);
    }
    return bytes;
}

template<class T>
bool ready(const std::future<T>& future) {
    return future.valid() && future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

std::string display_path(const std::filesystem::path& path) {
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}

std::filesystem::path json_path(const nlohmann::json& value) {
    const auto& utf8 = value.get_ref<const std::string&>();
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

} // namespace

ModelsPanel::ModelsPanel(std::filesystem::path cache, std::filesystem::path ca_bundle, ChooseFolder choose_folder)
    : cache_(std::move(cache)), ca_bundle_(std::move(ca_bundle)), choose_folder_(std::move(choose_folder)) {}

ModelsPanel::~ModelsPanel() {
    if (transfer_) {
        transfer_->pause = true;
    }
}

void ModelsPanel::register_translations() {
    cyui::registerTranslations("fr", {
        {"Models", "Modèles"},
        {"Download or resume", "Télécharger ou reprendre"},
        {"Pause download", "Mettre en pause"},
        {"Close", "Fermer"},
        {"Check cache", "Vérifier le cache"},
        {"Installed models folder", "Dossier des modèles installés"},
        {"Download size", "Taille du téléchargement"},
        {"GB", "Go"},
        {"License", "Licence"},
        {"Source on Hugging Face", "Source sur Hugging Face"},
        {"Checking cached files…", "Vérification des fichiers en cache…"},
        {"Downloading…", "Téléchargement…"},
        {"Pausing…", "Mise en pause…"},
        {"Installing and verifying files…", "Installation et vérification des fichiers…"},
        {"Installed and verified", "Installé et vérifié"},
        {"Not installed", "À installer"},
        {"Detection models", "Modèles de détection"},
        {"Model installed and verified", "Modèle installé et vérifié"},
        {"The AI signal detectors need these models. Files are downloaded once, checked against their SHA-256 fingerprint, then used offline.",
         "Les détecteurs de signaux IA ont besoin de ces modèles. Les fichiers sont téléchargés une seule fois, vérifiés par leur empreinte SHA-256, puis utilisés hors ligne."},
        {"Downloading", "Téléchargement"},
        {"Checking", "Vérification"},
        {"Installed", "Installé"},
        {"Incomplete", "Incomplet"},
        {"Error", "Erreur"},
        {"Paused", "En pause"},
        {"Unknown", "Inconnu"},
        {"Cache files are incomplete or invalid.", "Les fichiers en cache sont incomplets ou invalides."},
        {"Could not check the cache.", "Impossible de vérifier le cache."},
        {"Download paused. The next attempt resumes from the download cache.",
         "Téléchargement en pause. Le prochain essai reprendra depuis le cache."},
        {"Model installation failed.", "L’installation du modèle a échoué."},
        {"This build does not include HTTPS downloads.", "Cette version ne permet pas les téléchargements HTTPS."},
        {"Options", "Options"},
        {"Installation storage", "Stockage de l’installation"},
        {"Download cache", "Cache de téléchargement"},
        {"Local to CyTextLab", "Local à CyTextLab"},
        {"Shared folder", "Dossier partagé"},
        {"Choose shared folder…", "Choisir le dossier partagé…"},
        {"Save storage settings", "Enregistrer les réglages de stockage"},
        {"Reload storage settings", "Recharger les réglages de stockage"},
        {"Current download cache", "Cache de téléchargement actuel"},
        {"Loading storage settings…", "Chargement des réglages de stockage…"},
        {"Saving storage settings…", "Enregistrement des réglages de stockage…"},
        {"Storage settings saved. Restart CyTextLab to apply them.",
         "Réglages enregistrés. Redémarrez CyTextLab pour les appliquer."},
        {"A shared cache can reuse downloaded files across tools. Installed models stay in the CyTextLab folder.",
         "Un cache partagé permet de réutiliser les téléchargements entre outils. Les modèles installés restent dans le dossier CyTextLab."},
    });
}

void ModelsPanel::open(bool storage_options) {
    show_storage_ = storage_options;
    open_popup_ = true;
    if (show_storage_ && !storage_ && !storage_request_.valid()) {
        request_storage(false);
    } else if (!show_storage_ && models_.front().status == Status::unchecked && !check_.valid()) {
        check_cache();
    }
}

void ModelsPanel::check_cache() {
    check_ = std::async(std::launch::async, [cache = cache_] {
        std::array<ModelState, entries.size()> results;
        for (std::size_t index = 0; index < entries.size(); ++index) {
            try {
                const auto& spec = entries[index].spec();
                if (ModelStore(cache).locate(spec)) {
                    results[index].status = Status::installed;
                } else {
                    const auto version = cache / spec.id / spec.version;
                    results[index].status = std::filesystem::exists(std::filesystem::symlink_status(version))
                        ? Status::invalid : Status::missing;
                }
            } catch (const std::exception& error) {
                results[index] = {Status::error, error.what()};
            }
        }
        return results;
    });
}

void ModelsPanel::download(std::size_t index) {
#ifdef CYTEXTLAB_WITH_CURL
    auto transfer = std::make_shared<Transfer>();
    installation_ = std::async(std::launch::async, [cache = cache_, ca_bundle = ca_bundle_, index, transfer] {
        try {
            std::vector<std::wstring> arguments{L"--install-model", entries[index].argument, L"--install-progress",
                                               L"--model-cache", cache.wstring()};
            if (!ca_bundle.empty()) {
                arguments.insert(arguments.end(), {L"--ca-bundle", ca_bundle.wstring()});
            }
            ModelState result{Status::missing, {}};
            const auto exit = run_installation_command(arguments, [&](std::string_view line) {
                const auto reply = nlohmann::json::parse(line, nullptr, false);
                if (!reply.is_object()) {
                    return;
                }
                if (reply.contains("bytes")) {
                    transfer->bytes = reply.at("bytes").get<std::uintmax_t>();
                    transfer->publishing = reply.at("phase") == "installing";
                } else if (reply.contains("installed")) {
                    result = {Status::installed, {}};
                } else if (reply.contains("error")) {
                    const auto& error = reply.at("error");
                    result = error.at("code") == "Paused" ? ModelState{Status::paused, {}}
                        : ModelState{Status::missing, error.at("message").get<std::string>()};
                }
            }, &transfer->pause);
            if (exit != 0 && result.status == Status::installed) {
                return ModelState{Status::missing, {}};
            }
            return result;
        } catch (const std::exception& error) {
            return ModelState{Status::missing, error.what()};
        }
    });
    transfer_ = std::move(transfer);
    installing_ = index;
#else
    (void)index;
#endif
}

void ModelsPanel::request_storage(bool save) {
    saving_storage_ = save;
    auto arguments = std::vector<std::wstring>{L"--storage-status"};
    if (save) {
        arguments = {L"--storage-mode", storage_->shared ? L"shared" : L"local"};
        if (storage_->shared && !storage_->shared_root.empty()) {
            arguments.insert(arguments.end(), {L"--shared-root", storage_->shared_root.wstring()});
        }
    }
    storage_request_ = std::async(std::launch::async, [arguments = std::move(arguments)] {
        StorageState result;
        try {
            const auto exit = run_installation_command(arguments, [&](std::string_view line) {
                const auto reply = nlohmann::json::parse(line, nullptr, false);
                if (!reply.is_object()) {
                    return;
                }
                if (reply.contains("error")) {
                    result.error = reply.at("error").at("message").get<std::string>();
                } else if (reply.contains("cacheRoot")) {
                    result.shared = reply.at("downloadMode") == "shared";
                    result.cache_root = json_path(reply.at("cacheRoot"));
                    result.shared_root = json_path(reply.at("sharedRoot"));
                }
            });
            if (result.error.empty() && (exit != 0 || result.cache_root.empty())) {
                result.error = "CyToolsCore did not return installation storage settings.";
            }
        } catch (const std::exception& error) {
            result.error = error.what();
        }
        return result;
    });
}

void ModelsPanel::draw_storage() {
    ImGui::PushTextWrapPos(0.0f);
    cyui::textDim("%s", cyui::tr("A shared cache can reuse downloaded files across tools. Installed models stay in the CyTextLab folder.").c_str());
    ImGui::PopTextWrapPos();
    cyui::space(6);
    if (storage_) {
        const cyui::ScopedDisabled disabled(storage_request_.valid() || installation_.valid());
        auto& preferences = *storage_;
        if (cyui::beginProperties("##storage", 170.0f)) {
            cyui::property(cyui::tr("Download cache").c_str());
            static constexpr const char* modes[] = {"Local to CyTextLab", "Shared folder"};
            int mode = preferences.shared ? 1 : 0;
            if (cyui::segmented("##mode", modes, 2, &mode)) {
                preferences.shared = mode == 1;
            }
            if (preferences.shared) {
                cyui::property(cyui::tr("Shared folder").c_str());
                ImGui::PushTextWrapPos(0.0f);
                cyui::textMono("%s", preferences.shared_root.empty() ? "—" : display_path(preferences.shared_root).c_str());
                ImGui::PopTextWrapPos();
                if (cyui::iconTextButton(cyui::icon::folder, cyui::trLabel("Choose shared folder…").c_str())) {
                    try {
                        if (auto selected = choose_folder_()) {
                            preferences.shared_root = std::move(*selected);
                        }
                    } catch (const std::exception& error) {
                        storage_error_ = error.what();
                    }
                }
            }
            cyui::property(cyui::tr("Current download cache").c_str());
            ImGui::PushTextWrapPos(0.0f);
            cyui::textMono("%s", display_path(preferences.cache_root).c_str());
            ImGui::PopTextWrapPos();
            cyui::endProperties();
        }
        cyui::space(4);
        if (cyui::primaryButton(cyui::trLabel("Save storage settings").c_str())) {
            request_storage(true);
        }
    } else if (!storage_request_.valid() && cyui::button(cyui::trLabel("Reload storage settings").c_str())) {
        request_storage(false);
    }
    if (storage_request_.valid()) {
        cyui::spinner("##storage_spinner");
        ImGui::SameLine();
        cyui::textDim("%s", cyui::tr(saving_storage_ ? "Saving storage settings…" : "Loading storage settings…").c_str());
    }
    if (!storage_error_.empty()) {
        cyui::callout(cyui::Tone::error, storage_error_.c_str());
    }
}

bool ModelsPanel::draw() {
    if (ready(check_)) {
        models_ = check_.get();
    }
    if (ready(installation_)) {
        models_[installing_] = installation_.get();
        if (models_[installing_].status == Status::missing && models_[installing_].detail.empty()) {
            models_[installing_].detail = cyui::tr("Model installation failed.");
        }
        if (models_[installing_].status == Status::installed) {
            cyui::notify(cyui::tr("Model installed and verified").c_str(), cyui::Tone::success);
        }
        transfer_.reset();
    }
    if (ready(storage_request_)) {
        auto state = storage_request_.get();
        storage_error_ = state.error;
        if (state.error.empty()) {
            if (saving_storage_ && storage_) {
                state.cache_root = storage_->cache_root;
                restart_required_ = true;
            }
            storage_ = std::move(state);
        }
    }
    if (open_popup_) {
        visible_ = true;
        open_popup_ = false;
    }
    const auto title = cyui::tr(show_storage_ ? "Installation storage" : "Detection models") + "###CyTextLabModels";
    if (!cyui::beginModal(title.c_str(), &visible_, 600.0f)) {
        return false;
    }
    if (restart_required_) {
        cyui::callout(cyui::Tone::warning, cyui::tr("Storage settings saved. Restart CyTextLab to apply them.").c_str());
    }
    if (show_storage_) {
        draw_storage();
        cyui::modalButtons("Close", nullptr);
        cyui::endModal();
        return true;
    }
    ImGui::PushTextWrapPos(0.0f);
    cyui::textDim("%s", cyui::tr("The AI signal detectors need these models. Files are downloaded once, checked against "
                                 "their SHA-256 fingerprint, then used offline.").c_str());
    ImGui::PopTextWrapPos();
#ifndef CYTEXTLAB_WITH_CURL
    cyui::callout(cyui::Tone::warning, cyui::tr("This build does not include HTTPS downloads.").c_str());
#endif
    cyui::space(4);
    for (std::size_t index = 0; index < entries.size(); ++index) {
        const cyui::ScopedID id(static_cast<int>(index));
        const auto& entry = entries[index];
        const auto& spec = entry.spec();
        const auto bytes = transfer_size(spec);
        const auto& url = spec.artifacts.front().url;
        const auto repository = url.substr(0, url.find("/resolve/"));
        const auto& model = models_[index];
        const bool downloading = transfer_ && index == installing_;
        const auto tone = model.status == Status::installed ? cyui::Tone::success
                        : model.status == Status::invalid || model.status == Status::error ? cyui::Tone::warning
                        : cyui::Tone::neutral;
        if (cyui::beginCard("##model", nullptr, 0.0f, downloading ? cyui::Tone::accent : tone)) {
            cyui::heading(entry.name, 3);
            ImGui::SameLine();
            const char* status = downloading ? "Downloading"
                               : check_.valid() ? "Checking"
                               : model.status == Status::installed ? "Installed"
                               : model.status == Status::invalid ? "Incomplete"
                               : model.status == Status::error ? "Error"
                               : model.status == Status::paused ? "Paused"
                               : model.status == Status::unchecked ? "Unknown" : "Not installed";
            cyui::badge(cyui::tr(status).c_str(), downloading ? cyui::Tone::accent : tone);
            char size[64];
            std::snprintf(size, sizeof(size), "%.2f %s", static_cast<double>(bytes) / 1e9, cyui::tr("GB").c_str());
            cyui::textDim("%s %s  ·  %s %s", cyui::tr("License").c_str(), spec.license.c_str(),
                          cyui::tr("Download size").c_str(), size);
            ImGui::SameLine();
            ImGui::TextLinkOpenURL(cyui::tr("Source on Hugging Face").c_str(), repository.c_str());
            if (downloading) {
                const auto received = std::min(bytes, transfer_->bytes.load());
                const auto label = transfer_->publishing ? "Installing and verifying files…"
                                 : transfer_->pause ? "Pausing…" : "Downloading…";
                char overlay[96];
                std::snprintf(overlay, sizeof(overlay), "%s  %.0f %%", cyui::tr(label).c_str(),
                              bytes ? 100.0 * static_cast<double>(received) / static_cast<double>(bytes) : 0.0);
                cyui::progressBar(transfer_->publishing ? -1.0f
                                  : static_cast<float>(bytes ? static_cast<double>(received) / static_cast<double>(bytes) : 0.0),
                                  ImVec2(-1.0f, 0.0f), overlay);
                const cyui::ScopedDisabled disabled(transfer_->pause || transfer_->publishing);
                if (cyui::iconTextButton(cyui::icon::pause, cyui::trLabel("Pause download").c_str(), cyui::Variant::ghost)) {
                    transfer_->pause = true;
                }
            } else if (!check_.valid()) {
                if (model.status == Status::invalid) {
                    cyui::callout(cyui::Tone::warning, cyui::tr("Cache files are incomplete or invalid.").c_str());
                } else if (model.status == Status::error) {
                    cyui::callout(cyui::Tone::warning, cyui::tr("Could not check the cache.").c_str());
                }
                if (!model.detail.empty()) {
                    cyui::callout(cyui::Tone::error, model.detail.c_str());
                } else if (model.status == Status::paused) {
                    cyui::callout(cyui::Tone::info, cyui::tr("Download paused. The next attempt resumes from the download cache.").c_str());
                }
#ifdef CYTEXTLAB_WITH_CURL
                if (model.status != Status::installed && model.status != Status::unchecked) {
                    const cyui::ScopedDisabled disabled(installation_.valid() || restart_required_ || storage_request_.valid());
                    if (cyui::iconTextButton(cyui::icon::download, cyui::trLabel("Download or resume").c_str(),
                                             cyui::Variant::primary)) {
                        download(index);
                    }
                }
#endif
            }
        }
        cyui::endCard();
        cyui::space(4);
    }
    {
        const cyui::ScopedFont font(nullptr, 0.88f);
        cyui::textFaint("%s", cyui::tr("Installed models folder").c_str());
        ImGui::PushTextWrapPos(0.0f);
        cyui::textMono("%s", display_path(cache_).c_str());
        ImGui::PopTextWrapPos();
    }
    cyui::space(4);
    {
        const cyui::ScopedDisabled disabled(check_.valid() || installation_.valid());
        if (cyui::iconTextButton(cyui::icon::refresh, cyui::trLabel("Check cache").c_str(), cyui::Variant::ghost)) {
            check_cache();
        }
    }
    cyui::modalButtons("Close", nullptr);
    cyui::endModal();
    return true;
}

} // namespace cytextlab::app
