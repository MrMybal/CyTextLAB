#pragma once

#include "cytextlab/models.hpp"

#ifdef CYTEXTLAB_WITH_ONNX

#include <memory>

namespace cytextlab {

struct OnnxTokens {
    std::vector<std::int64_t> ids;
    std::vector<std::int64_t> attention_mask;
    std::vector<std::int64_t> type_ids;
};

// Provide the tokenizer matching the model vocabulary, including special tokens and any padding.
using OnnxTokenizer = std::function<OnnxTokens(std::string_view utf8)>;

struct OnnxDetectorOptions {
    std::string id;
    std::string version;
    std::string locale{"fr"};
    std::size_t min_words{50};
    std::size_t max_model_tokens{512};
    double threshold{0.5};
    std::string input_ids{"input_ids"};
    std::string attention_mask{"attention_mask"};
    std::string token_type_ids;
    std::string logits{"logits"};
    std::size_t positive_class{1};
};

#ifdef CYTEXTLAB_WITH_XLMR
enum class XlmrLongText { abstain, chunk };

// The model must already be installed in the store. This call performs no downloads.
[[nodiscard]] std::unique_ptr<AiDetector> make_almanach_xlmr_detector(const ModelStore& store,
                                                                    std::size_t min_words = 50,
                                                                    double threshold = 0.5);
[[nodiscard]] std::unique_ptr<AiDetector> make_detectrl_x_detector(const ModelStore& store,
                                                                 std::size_t min_words = 50,
                                                                 double threshold = 0.5);

// Chunk mode averages the scores of contiguous sequences, weighted by their payload token counts.
[[nodiscard]] std::unique_ptr<AiDetector> make_almanach_xlmr_detector(const ModelStore& store,
                                                                    std::size_t min_words, double threshold,
                                                                    XlmrLongText long_text);
[[nodiscard]] std::unique_ptr<AiDetector> make_detectrl_x_detector(const ModelStore& store,
                                                                 std::size_t min_words, double threshold,
                                                                 XlmrLongText long_text);

// Open the exact pinned weights and matching tokenizer from an already verified directory.
[[nodiscard]] std::unique_ptr<AiDetector> make_almanach_xlmr_detector(const std::filesystem::path& directory,
                                                                    std::size_t min_words, double threshold,
                                                                    XlmrLongText long_text);
[[nodiscard]] std::unique_ptr<AiDetector> make_detectrl_x_detector(const std::filesystem::path& directory,
                                                                 std::size_t min_words, double threshold,
                                                                 XlmrLongText long_text);
#endif

// Accepts CPU ONNX classifiers with int64 [1, n] inputs and one or two float logits.
class OnnxAiDetector final : public AiDetector {
public:
    OnnxAiDetector(const std::filesystem::path& file, OnnxTokenizer tokenizer, OnnxDetectorOptions options);
    ~OnnxAiDetector() override;

    [[nodiscard]] AiAssessment assess(const Document& document) const override;

private:
#ifdef CYTEXTLAB_WITH_XLMR
    OnnxAiDetector(std::string_view graph, const std::filesystem::path& data_directory, OnnxTokenizer tokenizer,
                   OnnxDetectorOptions options, XlmrLongText long_text);
    static std::unique_ptr<AiDetector> load_xlmr(const std::filesystem::path&, const ModelSpec&, std::uint64_t weight_offset,
                                                std::size_t min_words, double threshold, XlmrLongText long_text);
    friend std::unique_ptr<AiDetector> make_almanach_xlmr_detector(const std::filesystem::path&, std::size_t, double, XlmrLongText);
    friend std::unique_ptr<AiDetector> make_detectrl_x_detector(const std::filesystem::path&, std::size_t, double, XlmrLongText);
#endif
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cytextlab

#endif
