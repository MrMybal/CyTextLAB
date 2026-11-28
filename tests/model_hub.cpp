#include "../app/model_hub.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>

namespace {

using namespace cytextlab;
using namespace cytextlab::app;
using namespace cymodelhub;
namespace fs = std::filesystem;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void write(const fs::path& path, const std::string& data) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    stream.close();
    require(static_cast<bool>(stream), "Could not write a test fixture");
}

struct Sandbox {
    fs::path root = fs::temp_directory_path() / ("cytextlab-modelhub-" + Client::new_idempotency_key());

    Sandbox() { require(fs::create_directory(root), "Could not create a fresh test profile"); }

    ~Sandbox() {
        try {
            Options options;
            options.data_directory = root / "catalogue";
            options.start_service = false;
            Client hub(options);
            if (hub.available()) {
                hub.invoke("hub_shutdown");
            }
        } catch (...) {
        }
        std::error_code error;
        fs::remove_all(root, error);
    }
};

} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 3, "Pass the CyModelHub service executable and local fixture URL");
        const Sandbox sandbox;
        for (const auto* name : {L"HOME", L"USERPROFILE", L"LOCALAPPDATA", L"HF_HUB_CACHE", L"OLLAMA_MODELS"}) {
            require(_wputenv_s(name, (sandbox.root / name).c_str()) == 0, "Could not isolate the test service profile");
        }
        require(_wputenv_s(L"HF_TOKEN", L"") == 0, "Could not clear the test service provider token");
        Options options;
        options.service_executable = fs::absolute(argv[1]);
        options.data_directory = sandbox.root / "catalogue";
        Client hub(options);
        hub.connect();
        require(!hub.endpoint().empty(), "Expected a connection to the isolated service");

        // A small well-formed SafeTensors container, with no production weights.
        const std::string header = R"({"fixture":{"dtype":"F32","shape":[1],"data_offsets":[0,4]}})";
        std::string weights(8, '\0');
        weights[0] = static_cast<char>(header.size());
        weights += header;
        weights.append(4, '\0');
        const std::string tokenizer = "test tokenizer";
        const std::string revision(40, 'a');
        const std::string source = "https://huggingface.co/example-org/example-detector/resolve/" + revision + '/';
        const ModelSpec spec{"example-detector", revision, "MIT",
                             {{"model.safetensors", source + "model.safetensors", sha256(weights), weights.size()},
                              {"tokenizer.model", source + "tokenizer.model", sha256(tokenizer), tokenizer.size()}}};
        require(find_detector_model(hub, spec, {}).status == Availability::absent, "Expected an absent detector");
        require(find_detector_model(hub, almanach_xlmr_model(), {}).status == Availability::absent,
                "A different detector must be absent");

        const auto shared = sandbox.root / "shared-model";
        require(fs::create_directory(shared), "Could not create shared model directory");
        write(shared / "model.safetensors", weights);
        write(shared / "tokenizer.model", tokenizer);
        const auto package = model_package(spec);
        const auto recorded = hub.wait(hub.register_model(shared, package, true), std::chrono::seconds(20));
        require(recorded.state == "ready", "CyModelHub did not verify the model fixture");

        Query query;
        query.format = "safetensors";
        query.type = "model";
        query.modality = "text";
        const auto models = hub.list(query);
        require(models.size() == 1 && models.front().id == recorded.id, "Expected the shared model in the catalogue");
        const auto location = find_detector_model(hub, spec, {});
        require(location.status == Availability::ready && location.shared, "Expected a verified shared detector");
        require(fs::equivalent(location.entry, shared / "model.safetensors"), "The detector must use the shared path");
        require(install_detector_model(hub, spec, {}).entry == location.entry, "An installed model must be reused");

        auto downloading = spec;
        downloading.id = "downloaded-detector";
        const std::string mirror_source = "https://huggingface.co/example-org/downloaded-detector/resolve/" + revision + '/';
        for (auto& artifact : downloading.artifacts) {
            artifact.url = mirror_source + artifact.filename;
        }
        InstallRequest mirrored;
        mirrored.package = model_package(downloading);
        mirrored.base_url = argv[2];
        const auto first = hub.install(mirrored);
        require(find_detector_model(hub, downloading, {}).status == Availability::installing,
                "The detector must see an existing installation");
        bool joined = false;
        try {
            (void)install_detector_model(hub, downloading, {}, [&](const auto& job) {
                joined = joined || job.value("id", "") == first.job;
                return false;
            });
            throw std::runtime_error("Expected the second caller to pause");
        } catch (const Error& error) {
            require(error.code == "Paused" && joined, "The second caller must join and leave the first job");
        }
        const auto downloaded = hub.wait(first, std::chrono::seconds(20));
        const auto reused = install_detector_model(hub, downloading, {});
        require(reused.shared && fs::equivalent(reused.entry.parent_path(), downloaded.path),
                "Pausing the second caller must leave the first installation intact");

        auto incompatible = spec;
        incompatible.artifacts[1].sha256 = std::string(64, '1');
        require(find_detector_model(hub, incompatible, {}).status == Availability::invalid,
                "Incompatible file hashes must prevent use");

        Options offline;
        offline.data_directory = sandbox.root / "absent-service";
        offline.start_service = false;
        Client unavailable(offline);
        try {
            (void)find_detector_model(unavailable, spec, {});
            throw std::runtime_error("Expected ServiceUnavailable");
        } catch (const Error& error) {
            require(error.code == "ServiceUnavailable" && std::string_view(error.what()).find(model_hub_setup_url) !=
                    std::string_view::npos, "Service failure must include the official setup");
        }
        const auto local = sandbox.root / "local-cache";
        const auto directory = ModelStore(local).install(spec, [&](const auto& artifact, const auto& target) {
            fs::copy_file(shared / artifact.filename, target);
        });
        const auto fallback = find_detector_model(unavailable, spec, local);
        require(fallback.status == Availability::ready && !fallback.shared && fallback.hub_unavailable &&
                fs::equivalent(fallback.entry.parent_path(), directory), "Expected verified local fallback");
        require(sha256_file(location.entry) == sha256(weights), "Shared weights changed during resolution");
        std::cout << "Connected, listed, resolved, joined, paused, and verified unavailable service and local fallback.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
