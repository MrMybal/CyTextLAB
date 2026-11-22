#include "cytextlab/onnx.hpp"

#include "detail.hpp"

#include <onnxruntime_cxx_api.h>
#ifdef CYTEXTLAB_WITH_XLMR
#include <onnxruntime_session_options_config_keys.h>
#if ORT_API_VERSION < 22
#error "CYTEXTLAB_WITH_XLMR requires ONNX Runtime 1.22 or newer"
#endif
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>

namespace cytextlab {
namespace {

const Ort::Env& runtime() {
    static const Ort::Env environment(ORT_LOGGING_LEVEL_WARNING, "CyTextLab");
    return environment;
}

void validate(const OnnxTokenizer& tokenizer, const OnnxDetectorOptions& options) {
    if (!tokenizer || options.id.empty() || options.version.empty() || options.locale.empty() ||
        options.input_ids.empty() || options.logits.empty() || !options.min_words || !options.max_model_tokens ||
        options.max_model_tokens > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()) ||
        !std::isfinite(options.threshold) || options.threshold <= 0 || options.threshold >= 1 ||
        options.positive_class > 1) {
        throw std::invalid_argument("Invalid ONNX classifier configuration");
    }
}

Ort::SessionOptions session_options() {
    Ort::SessionOptions options;
    options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_EXTENDED);
    return options;
}

} // namespace

struct OnnxAiDetector::Impl {
    OnnxDetectorOptions options;
    OnnxTokenizer tokenize;
    Ort::Session session;
#ifdef CYTEXTLAB_WITH_XLMR
    XlmrLongText long_text{XlmrLongText::abstain};
    [[nodiscard]] std::optional<double> score_xlmr_chunks(std::span<const std::int64_t> ids);
#endif
    [[nodiscard]] std::optional<double> score(OnnxTokens& tokens);
};

OnnxAiDetector::OnnxAiDetector(const std::filesystem::path& file, OnnxTokenizer tokenizer,
                               OnnxDetectorOptions options) {
    validate(tokenizer, options);
    impl_ = std::make_unique<Impl>(Impl{std::move(options), std::move(tokenizer),
        Ort::Session(runtime(), file.c_str(), session_options())});
}

#ifdef CYTEXTLAB_WITH_XLMR
OnnxAiDetector::OnnxAiDetector(std::string_view graph, const std::filesystem::path& data_directory,
                               OnnxTokenizer tokenizer, OnnxDetectorOptions options, XlmrLongText long_text) {
    validate(tokenizer, options);
    auto settings = session_options();
    const auto utf8 = data_directory.u8string();
    settings.AddConfigEntry(kOrtSessionOptionsModelExternalInitializersFileFolderPath,
                            reinterpret_cast<const char*>(utf8.c_str()));
    impl_ = std::make_unique<Impl>(Impl{std::move(options), std::move(tokenizer),
        Ort::Session(runtime(), graph.data(), graph.size(), settings), long_text});
}
#endif

OnnxAiDetector::~OnnxAiDetector() = default;

std::optional<double> OnnxAiDetector::Impl::score(OnnxTokens& tokens) {
    const auto count = tokens.ids.size();
    const std::array<std::int64_t, 2> shape{1, static_cast<std::int64_t>(count)};
    const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    std::vector<const char*> names;
    std::vector<Ort::Value> inputs;
    const auto add_input = [&](const std::string& name, std::vector<std::int64_t>& values, std::int64_t default_value) {
        if (name.empty()) {
            return;
        }
        if (values.empty()) {
            values.resize(count, default_value);
        }
        if (values.size() != count) {
            throw std::invalid_argument("ONNX tokenizer returned input tensors of different lengths");
        }
        names.push_back(name.c_str());
        inputs.push_back(Ort::Value::CreateTensor(memory, values.data(), count, shape.data(), shape.size()));
    };
    add_input(options.input_ids, tokens.ids, 0);
    add_input(options.attention_mask, tokens.attention_mask, 1);
    add_input(options.token_type_ids, tokens.type_ids, 0);
    const char* output_name = options.logits.c_str();
    auto output = session.Run(Ort::RunOptions{nullptr}, names.data(), inputs.data(), inputs.size(), &output_name, 1);
    if (!output.front().IsTensor()) {
        throw std::runtime_error("ONNX classifier output is not a tensor");
    }
    const auto info = output.front().GetTensorTypeAndShapeInfo();
    const auto elements = info.GetElementCount();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || (elements != 1 && elements != 2)) {
        throw std::runtime_error("ONNX classifier must return one or two float logits");
    }
    const auto* data = output.front().GetTensorData<float>();
    const auto logit = elements == 1 ? static_cast<double>(data[0]) :
                       static_cast<double>(data[options.positive_class]) - data[1 - options.positive_class];
    if (!std::isfinite(logit)) {
        return std::nullopt;
    }
    return detail::sigmoid(logit);
}

#ifdef CYTEXTLAB_WITH_XLMR
std::optional<double> OnnxAiDetector::Impl::score_xlmr_chunks(std::span<const std::int64_t> ids) {
    // XLM-R always wraps a single unpadded payload with its start and end tokens.
    const auto payload = ids.subspan(1, ids.size() - 2);
    const auto max_payload = options.max_model_tokens - 2;
    OnnxTokens chunk;
    chunk.ids.reserve(options.max_model_tokens);
    double weighted_sum = 0;
    for (std::size_t offset = 0; offset < payload.size();) {
        const auto length = std::min(max_payload, payload.size() - offset);
        const auto pieces = payload.subspan(offset, length);
        chunk.ids.clear();
        chunk.ids.push_back(ids.front());
        chunk.ids.insert(chunk.ids.end(), pieces.begin(), pieces.end());
        chunk.ids.push_back(ids.back());
        const auto chunk_score = score(chunk);
        if (!chunk_score) {
            return std::nullopt;
        }
        weighted_sum += *chunk_score * static_cast<double>(length);
        offset += length;
    }
    return weighted_sum / static_cast<double>(payload.size());
}
#endif

AiAssessment OnnxAiDetector::assess(const Document& document) const {
    const auto& options = impl_->options;
    AiAssessment result{AiSignal::indeterminate, {}, options.threshold, document.tokens().size(), options.id,
                        options.version, {}};
    if (!detail::accepts_locale(options.locale, document.options().locale)) {
        result.reason = "unsupported_locale";
        return result;
    }
    if (result.evaluated_words < options.min_words) {
        result.reason = "insufficient_words";
        return result;
    }
    auto tokens = impl_->tokenize(document.text());
    if (tokens.ids.empty()) {
        result.reason = "empty_tokenization";
        return result;
    }
    if (tokens.ids.size() <= options.max_model_tokens) {
        result.score = impl_->score(tokens);
#ifdef CYTEXTLAB_WITH_XLMR
    } else if (impl_->long_text == XlmrLongText::chunk) {
        result.score = impl_->score_xlmr_chunks(tokens.ids);
#endif
    } else {
        result.reason = "model_token_limit";
        return result;
    }
    if (!result.score) {
        result.reason = "non_finite_score";
        return result;
    }
    result.signal = *result.score >= options.threshold ? AiSignal::detected : AiSignal::not_detected;
    return result;
}

} // namespace cytextlab
