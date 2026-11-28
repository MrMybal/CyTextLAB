#include "cytextlab/onnx.hpp"

#include "detail.hpp"
#include "xlmr_graph.hpp"

#include <sentencepiece_processor.h>

#include <stdexcept>

namespace cytextlab {

namespace {

std::filesystem::path verified_directory(const ModelStore& store, const ModelSpec& spec) {
    const auto directory = store.locate(spec);
    if (!directory) {
        throw std::runtime_error("Install and verify the XLM-R model before loading: " + spec.id);
    }
    return *directory;
}

} // namespace

std::unique_ptr<AiDetector> OnnxAiDetector::load_xlmr(const std::filesystem::path& directory, const ModelSpec& spec,
                                                    std::uint64_t weight_offset, std::size_t min_words, double threshold,
                                                    XlmrLongText long_text) {
    auto sentencepiece = std::make_shared<sentencepiece::SentencePieceProcessor>();
    const auto loaded = sentencepiece->LoadFromSerializedProto(detail::read_file(directory / spec.artifacts[1].filename));
    if (!loaded.ok()) {
        throw std::runtime_error("Could not load the XLM-R tokenizer: " + loaded.ToString());
    }
    OnnxTokenizer tokenize = [sentencepiece = std::move(sentencepiece)](std::string_view text) {
        std::vector<int> pieces;
        const auto encoded = sentencepiece->Encode(std::string(text), &pieces);
        if (!encoded.ok()) {
            throw std::runtime_error("Could not tokenize XLM-R input: " + encoded.ToString());
        }
        OnnxTokens tokens;
        tokens.ids.reserve(pieces.size() + 2);
        // XLM-R uses fairseq IDs. SentencePiece's unknown token maps to fairseq 3.
        tokens.ids.push_back(0);
        for (auto piece : pieces) {
            tokens.ids.push_back(piece == sentencepiece->unk_id() ? 3 : piece + 1);
        }
        tokens.ids.push_back(2);
        return tokens;
    };
    OnnxDetectorOptions options;
    options.id = spec.id;
    options.version = spec.version;
    options.locale = "fr";
    options.min_words = min_words;
    options.threshold = threshold;
    options.attention_mask.clear(); // The graph processes one sequence without padding.
    return std::unique_ptr<AiDetector>(new OnnxAiDetector(detail::xlmr_graph(spec.artifacts.front(), weight_offset), directory,
                                                        std::move(tokenize), std::move(options), long_text));
}

std::unique_ptr<AiDetector> make_almanach_xlmr_detector(const ModelStore& store, std::size_t min_words, double threshold) {
    return make_almanach_xlmr_detector(store, min_words, threshold, XlmrLongText::abstain);
}

std::unique_ptr<AiDetector> make_detectrl_x_detector(const ModelStore& store, std::size_t min_words, double threshold) {
    return make_detectrl_x_detector(store, min_words, threshold, XlmrLongText::abstain);
}

std::unique_ptr<AiDetector> make_almanach_xlmr_detector(const ModelStore& store, std::size_t min_words, double threshold,
                                                       XlmrLongText long_text) {
    return make_almanach_xlmr_detector(verified_directory(store, almanach_xlmr_model()), min_words, threshold, long_text);
}

std::unique_ptr<AiDetector> make_detectrl_x_detector(const ModelStore& store, std::size_t min_words, double threshold,
                                                    XlmrLongText long_text) {
    return make_detectrl_x_detector(verified_directory(store, detectrl_x_model()), min_words, threshold, long_text);
}

std::unique_ptr<AiDetector> make_almanach_xlmr_detector(const std::filesystem::path& directory,
                                                       std::size_t min_words, double threshold, XlmrLongText long_text) {
    // This pinned header is followed by an unused buffer of 514 int64 position IDs.
    return OnnxAiDetector::load_xlmr(directory, almanach_xlmr_model(), 8 + 24352 + 514 * sizeof(std::int64_t),
                                   min_words, threshold, long_text);
}

std::unique_ptr<AiDetector> make_detectrl_x_detector(const std::filesystem::path& directory, std::size_t min_words,
                                                    double threshold, XlmrLongText long_text) {
    // The FP32 payload starts immediately after the pinned SafeTensors header.
    return OnnxAiDetector::load_xlmr(directory, detectrl_x_model(), 8 + 24256, min_words, threshold, long_text);
}

} // namespace cytextlab
