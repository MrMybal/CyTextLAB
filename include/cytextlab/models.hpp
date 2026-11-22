#pragma once

#include "cytextlab/text.hpp"

#include <cstdint>
#include <functional>
#include <map>

namespace cytextlab {

[[nodiscard]] std::string sha256(std::string_view bytes);
[[nodiscard]] std::string sha256_file(const std::filesystem::path& path);

struct ModelArtifact {
    std::string filename;
    std::string url;
    std::string sha256;
    std::optional<std::uintmax_t> size;
};

struct ModelSpec {
    std::string id;
    std::string version;
    std::string license;
    std::vector<ModelArtifact> artifacts;
};

// Pinned MIT-licensed ALMAnaCH XLM-R checkpoint for French and English text.
[[nodiscard]] const ModelSpec& almanach_xlmr_model();

// Pinned Apache-2.0 DetectRL-X multilingual XLM-R checkpoint, including French.
[[nodiscard]] const ModelSpec& detectrl_x_model();

// A fetcher writes the artifact to destination and throws on failure.
using ArtifactFetcher = std::function<void(const ModelArtifact&, const std::filesystem::path& destination)>;

class ModelStore {
public:
    explicit ModelStore(std::filesystem::path root);
    [[nodiscard]] std::optional<std::filesystem::path> locate(const ModelSpec& model) const;
    [[nodiscard]] std::filesystem::path install(const ModelSpec& model, const ArtifactFetcher& fetch) const;

private:
    std::filesystem::path root_;
};

#ifdef CYTEXTLAB_WITH_CURL
struct HttpsOptions {
    std::filesystem::path ca_bundle;
};

void fetch_https(const ModelArtifact& artifact, const std::filesystem::path& destination);
[[nodiscard]] ArtifactFetcher make_https_fetcher(HttpsOptions options);
// Receives bytes transferred for one artifact. Return false to cancel its download.
using DownloadProgress = std::function<bool(std::uintmax_t)>;
[[nodiscard]] ArtifactFetcher make_https_fetcher(HttpsOptions options, DownloadProgress progress);
#endif

enum class AiSignal { detected, not_detected, indeterminate };

struct AiAssessment {
    AiSignal signal{AiSignal::indeterminate};
    std::optional<double> score;
    double threshold{};
    std::size_t evaluated_words{};
    std::string model_id;
    std::string model_version;
    std::string reason;
};

class AiDetector {
public:
    virtual ~AiDetector() = default;
    virtual AiAssessment assess(const Document& document) const = 0;
};

// Feature names and units are stable for the CYTEXTLAB_LINEAR_V1 model format.
[[nodiscard]] std::map<std::string, double> ai_features(const Document& document);

class LinearAiDetector final : public AiDetector {
public:
    explicit LinearAiDetector(const std::filesystem::path& model_file);
    [[nodiscard]] AiAssessment assess(const Document& document) const override;

private:
    std::string id_;
    std::string version_;
    std::string locale_;
    std::size_t min_words_{};
    double threshold_{};
    double bias_{};
    std::map<std::string, double> weights_;
};

} // namespace cytextlab
