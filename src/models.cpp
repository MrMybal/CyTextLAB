#include "cytextlab/models.hpp"

#include "cytextlab/corpus.hpp"
#include "detail.hpp"
#include "picosha2.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <locale>
#include <random>
#include <stdexcept>
#include <unordered_set>

namespace cytextlab {

const ModelSpec& almanach_xlmr_model() {
    static const std::string revision = "e7bc8107ddd1486b43cc9fe76ca647e70fb365f0";
    static const std::string source = "https://huggingface.co/almanach/xlmr-chatgptdetect-noisy/resolve/" + revision + '/';
    static const ModelSpec model{
        "almanach-xlmr-chatgptdetect-noisy", revision, "MIT",
        {{"model.safetensors", source + "model.safetensors?download=true",
          "d0f329251b2cb3cb55ec59642cd969283947d63c16011f312e1601c2bb9cfbcc", 1112209216},
         {"sentencepiece.bpe.model", source + "sentencepiece.bpe.model",
          "cfc8146abe2a0488e9e2a0c56de7952f7c11ab059eca145a0a727afce0db2865", 5069051}}};
    return model;
}

const ModelSpec& detectrl_x_model() {
    static const std::string revision = "76649a0257a812a81cf36b5de9cc5f2430aeaa7f";
    static const std::string source =
        "https://huggingface.co/WUJUNCHAO/DetectRL-X-XLM-RoBERTa-Detector-All/resolve/" + revision + '/';
    static const ModelSpec model{
        "detectrl-x-xlmr-detector-all", revision, "Apache-2.0",
        {{"model.safetensors", source + "model.safetensors?download=true",
          "c43079dafc0d33f815b6a1ba594a94cb67c58aa470061e322c00c4038e14fb88", 1112205008},
         {"sentencepiece.bpe.model", source + "sentencepiece.bpe.model",
          "cfc8146abe2a0488e9e2a0c56de7952f7c11ab059eca145a0a727afce0db2865", 5069051}}};
    return model;
}

namespace {

char ascii_lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), ascii_lower);
    return text;
}

bool valid_component(std::string_view name) {
    if (name.empty() || name.size() > 120 || name.front() == '.' || name.back() == '.') {
        return false;
    }
    if (!std::all_of(name.begin(), name.end(), [](char c) {
        c = ascii_lower(c);
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    })) {
        return false;
    }
    const auto base = lower(std::string(name.substr(0, name.find('.'))));
    return base != "con" && base != "prn" && base != "aux" && base != "nul" &&
        !(base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt")) &&
          base.back() >= '0' && base.back() <= '9');
}

void validate(const ModelSpec& model) {
    if (!valid_component(model.id) || !valid_component(model.version) || model.license.empty() ||
        model.artifacts.empty()) {
        throw std::invalid_argument("Invalid model ID, version, license or artifact list");
    }
    std::unordered_set<std::string> names;
    for (const auto& artifact : model.artifacts) {
        if (!valid_component(artifact.filename) || !names.insert(lower(artifact.filename)).second ||
            artifact.sha256.size() != 64 || !std::all_of(artifact.sha256.begin(), artifact.sha256.end(), [](char c) {
                c = ascii_lower(c);
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            })) {
            throw std::invalid_argument("Invalid model artifact filename or SHA-256");
        }
    }
}

bool verified(const std::filesystem::path& directory, const ModelArtifact& artifact) {
    const auto file = directory / artifact.filename;
    return std::filesystem::is_regular_file(std::filesystem::symlink_status(file)) &&
        (!artifact.size || std::filesystem::file_size(file) == *artifact.size) &&
        sha256_file(file) == lower(artifact.sha256);
}

std::optional<std::filesystem::path> installed(const std::filesystem::path& root, const ModelSpec& model) {
    const auto parent = root / model.id;
    const auto destination = parent / model.version;
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(parent)) ||
        !std::filesystem::is_directory(std::filesystem::symlink_status(destination))) {
        return std::nullopt;
    }
    if (std::all_of(model.artifacts.begin(), model.artifacts.end(), [&](const ModelArtifact& artifact) {
        return verified(destination, artifact);
    })) {
        return destination;
    }
    return std::nullopt;
}

std::filesystem::path create_stage(const std::filesystem::path& directory) {
    static std::atomic<std::uint64_t> sequence{};
    const auto time = std::chrono::steady_clock::now().time_since_epoch().count();
    std::random_device random;
    for (int attempt = 0; attempt < 16; ++attempt) {
        auto path = directory / (".cytextlab-" + std::to_string(time) + "-" +
            std::to_string(random()) + "-" + std::to_string(sequence.fetch_add(1, std::memory_order_relaxed)));
        if (std::filesystem::create_directory(path)) {
            return path;
        }
    }
    throw std::runtime_error("Could not create a model staging directory");
}

// A stage left by a crash or a killed download can hold a partial file of several gigabytes.
// Stages untouched for a day are no longer in use by another installation.
void remove_stale_stages(const std::filesystem::path& directory) {
    std::error_code error;
    const auto now = std::filesystem::file_time_type::clock::now();
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        const auto name = entry.path().filename().string();
        std::error_code status_error;
        if (!name.starts_with(".cytextlab-") || !entry.is_directory(status_error) || entry.is_symlink(status_error)) {
            continue;
        }
        // A download in progress keeps writing its file: use the newest time in the stage.
        auto modified = std::filesystem::last_write_time(entry.path(), status_error);
        for (const auto& file : std::filesystem::directory_iterator(entry.path(), status_error)) {
            std::error_code file_error;
            const auto time = file.last_write_time(file_error);
            if (!file_error && time > modified) {
                modified = time;
            }
        }
        if (!status_error && now - modified > std::chrono::hours(24)) {
            std::filesystem::remove_all(entry.path(), status_error);
        }
    }
}

struct Staging {
    std::filesystem::path path;
    const std::vector<ModelArtifact>& artifacts;

    ~Staging() {
        if (path.empty()) {
            return;
        }
        std::error_code error;
        for (const auto& artifact : artifacts) {
            std::filesystem::remove(path / artifact.filename, error);
        }
        std::filesystem::remove(path, error);
    }
};

std::string locale_key(std::string locale) {
    std::replace(locale.begin(), locale.end(), '_', '-');
    return lower(std::move(locale));
}

template<class Value>
void read_property(std::istream& input, std::string_view expected, Value& value) {
    std::string key;
    if (!(input >> key >> value) || key != expected) {
        throw std::invalid_argument("Missing or invalid model property: " + std::string(expected));
    }
}

} // namespace

namespace detail {

bool accepts_locale(std::string model_locale, std::string document_locale) {
    model_locale = locale_key(std::move(model_locale));
    document_locale = locale_key(std::move(document_locale));
    return model_locale == "*" || document_locale == model_locale || document_locale.starts_with(model_locale + '-');
}

double sigmoid(double logit) {
    const auto exponent = std::exp(-std::abs(logit));
    return (logit >= 0 ? 1.0 : exponent) / (1.0 + exponent);
}

} // namespace detail

std::string sha256(std::string_view bytes) {
    picosha2::hash256_one_by_one hash;
    while (!bytes.empty()) {
        const auto chunk = bytes.substr(0, 64 * 1024);
        hash.process(chunk.begin(), chunk.end());
        bytes.remove_prefix(chunk.size());
    }
    hash.finish();
    return picosha2::get_hash_hex_string(hash);
}

std::string sha256_file(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("Could not open file for SHA-256");
    }
    std::array<char, 64 * 1024> buffer;
    picosha2::hash256_one_by_one hash;
    while (file.read(buffer.data(), buffer.size()) || file.gcount() > 0) {
        hash.process(buffer.begin(), buffer.begin() + file.gcount());
    }
    if (file.bad() || !file.eof()) {
        throw std::runtime_error("Could not read file for SHA-256");
    }
    hash.finish();
    return picosha2::get_hash_hex_string(hash);
}

ModelStore::ModelStore(std::filesystem::path root) {
    if (root.empty()) {
        throw std::invalid_argument("Model store root cannot be empty");
    }
    root_ = std::filesystem::weakly_canonical(std::filesystem::absolute(root));
}

std::optional<std::filesystem::path> ModelStore::locate(const ModelSpec& model) const {
    validate(model);
    return installed(root_, model);
}

std::filesystem::path ModelStore::install(const ModelSpec& model, const ArtifactFetcher& fetch) const {
    validate(model);
    if (auto existing = installed(root_, model)) {
        return *existing;
    }
    if (!fetch) {
        throw std::invalid_argument("Model installation requires an artifact fetcher");
    }
    std::filesystem::create_directories(root_);
    const auto parent = root_ / model.id;
    std::filesystem::create_directory(parent);
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(parent))) {
        throw std::runtime_error("Model cache must be a local directory");
    }
    const auto destination = parent / model.version;
    if (std::filesystem::symlink_status(destination).type() != std::filesystem::file_type::not_found) {
        if (auto existing = installed(root_, model)) {
            return *existing;
        }
        throw std::runtime_error("Model version directory already exists with different or invalid contents");
    }

    remove_stale_stages(parent);
    Staging staging{create_stage(parent), model.artifacts};
    for (const auto& artifact : model.artifacts) {
        fetch(artifact, staging.path / artifact.filename);
    }
    for (const auto& artifact : model.artifacts) {
        if (!verified(staging.path, artifact)) {
            throw std::runtime_error("Model size or SHA-256 does not match: " + artifact.filename);
        }
    }
    if (auto existing = installed(root_, model)) {
        return *existing;
    }
    if (std::filesystem::symlink_status(destination).type() != std::filesystem::file_type::not_found) {
        throw std::runtime_error("Model version directory already exists with different or invalid contents");
    }
    // The stage is beside its destination, so a complete model appears in one rename.
    // Another installer can win the race. Its directory contains at least one artifact.
    std::error_code error;
    std::filesystem::rename(staging.path, destination, error);
    if (error) {
        if (auto existing = installed(root_, model)) {
            return *existing;
        }
        throw std::filesystem::filesystem_error("Could not install the model", staging.path, destination, error);
    }
    staging.path.clear();
    return destination;
}

std::map<std::string, double> ai_features(const Document& document) {
    const auto metrics = statistics(document);
    const auto bigrams = ngrams(document, 2);
    const auto distinct = static_cast<double>(bigrams.size());
    const auto windows = metrics.words > 1 ? static_cast<double>(metrics.words - 1) : 0.0;
    return {{"mean_sentence_words", metrics.sentence_lengths.mean},
            {"sentence_word_stddev", metrics.sentence_lengths.standard_deviation},
            {"mean_word_graphemes", metrics.word_lengths.mean},
            {"type_token_ratio", metrics.type_token_ratio},
            {"punctuation_per_word", metrics.words ? static_cast<double>(metrics.punctuation) / metrics.words : 0.0},
            {"repeated_bigram_fraction", windows ? (windows - distinct) / windows : 0.0}};
}

LinearAiDetector::LinearAiDetector(const std::filesystem::path& model_file) {
    std::ifstream input(model_file, std::ios::binary);
    input.imbue(std::locale::classic());
    std::string magic;
    if (!(input >> magic) || magic != "CYTEXTLAB_LINEAR_V1") {
        throw std::invalid_argument("Invalid CyTextLab linear model format");
    }
    read_property(input, "id", id_);
    read_property(input, "version", version_);
    read_property(input, "locale", locale_);
    read_property(input, "min_words", min_words_);
    read_property(input, "threshold", threshold_);
    read_property(input, "bias", bias_);
    if (!valid_component(id_) || !valid_component(version_) || !min_words_ || min_words_ > 1'000'000'000 ||
        !std::isfinite(threshold_) || threshold_ <= 0 || threshold_ >= 1 || !std::isfinite(bias_)) {
        throw std::invalid_argument("Invalid CyTextLab linear model metadata");
    }
    const static auto supported = ai_features(Document::from_text(""));
    std::string key;
    while (input >> key) {
        std::string name;
        double weight{};
        if (key != "weight" || !(input >> name >> weight) || !supported.contains(name) || !std::isfinite(weight) ||
            !weights_.emplace(name, weight).second) {
            throw std::invalid_argument("Invalid or duplicate CyTextLab linear model weight");
        }
    }
    if (!input.eof() || weights_.empty()) {
        throw std::invalid_argument("Invalid CyTextLab linear model weights");
    }
}

AiAssessment LinearAiDetector::assess(const Document& document) const {
    AiAssessment result{AiSignal::indeterminate, {}, threshold_, document.tokens().size(), id_, version_, {}};
    if (!detail::accepts_locale(locale_, document.options().locale)) {
        result.reason = "unsupported_locale";
        return result;
    }
    if (result.evaluated_words < min_words_) {
        result.reason = "insufficient_words";
        return result;
    }
    const auto features = ai_features(document);
    auto logit = bias_;
    for (const auto& [name, weight] : weights_) {
        logit += weight * features.at(name);
    }
    if (!std::isfinite(logit)) {
        result.reason = "non_finite_score";
        return result;
    }
    result.score = detail::sigmoid(logit);
    result.signal = *result.score >= threshold_ ? AiSignal::detected : AiSignal::not_detected;
    return result;
}

} // namespace cytextlab
