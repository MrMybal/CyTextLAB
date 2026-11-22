#include "xlmr_graph.hpp"

#include <bit>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace cytextlab::detail {
namespace {

// ONNX protobuf wire types needed to describe this specific graph. Tensor bytes stay in SafeTensors.
struct Proto {
    std::string bytes;

    void varint(std::uint64_t value) {
        while (value >= 128) {
            bytes.push_back(static_cast<char>((value & 127) | 128));
            value >>= 7;
        }
        bytes.push_back(static_cast<char>(value));
    }

    void integer(unsigned field, std::uint64_t value) {
        varint(field << 3);
        varint(value);
    }

    void string(unsigned field, std::string_view value) {
        varint((field << 3) | 2);
        varint(value.size());
        bytes.append(value);
    }

    void message(unsigned field, const Proto& value) { string(field, value.bytes); }

    void real(unsigned field, float value) {
        varint((field << 3) | 5);
        auto bits = std::bit_cast<std::uint32_t>(value);
        for (int shift = 0; shift < 32; shift += 8) {
            bytes.push_back(static_cast<char>((bits >> shift) & 255));
        }
    }
};

using Shape = std::vector<std::uint64_t>;
constexpr std::uint64_t fp32 = 1, int64 = 7;
constexpr std::uint64_t hidden = 768, heads = 12, head_size = 64, intermediate = 3072;

Proto attribute(std::string_view name, std::initializer_list<std::uint64_t> values) {
    Proto attr;
    attr.string(1, name);
    for (auto value : values) {
        attr.integer(8, value);
    }
    attr.integer(20, 7); // INTS
    return attr;
}

Proto epsilon() {
    Proto attr;
    attr.string(1, "epsilon");
    attr.real(2, 1e-5F);
    attr.integer(20, 1); // FLOAT
    return attr;
}

Proto tensor(std::string_view name, std::uint64_t type, const Shape& shape) {
    Proto result;
    for (auto dimension : shape) {
        result.integer(1, dimension);
    }
    result.integer(2, type);
    result.string(8, name);
    return result;
}

void metadata(Proto& tensor, std::string_view key, std::string_view value) {
    Proto entry;
    entry.string(1, key);
    entry.string(2, value);
    tensor.message(13, entry);
}

Proto value_info(std::string_view name, std::uint64_t type, unsigned second_dimension) {
    Proto batch, second, shape, tensor_type, type_proto, value;
    batch.integer(1, 1);
    if (second_dimension) {
        second.integer(1, second_dimension);
    } else {
        second.string(2, "tokens");
    }
    shape.message(1, batch);
    shape.message(1, second);
    tensor_type.integer(1, type);
    tensor_type.message(2, shape);
    type_proto.message(1, tensor_type);
    value.string(1, name);
    value.message(2, type_proto);
    return value;
}

struct Graph {
    Proto proto;
    std::map<std::string, Shape> weights;
    std::size_t next_node{};

    std::string node(std::string_view op, std::initializer_list<std::string_view> inputs,
                     std::initializer_list<Proto> attributes = {}, std::string output = {}) {
        if (output.empty()) {
            output = "v" + std::to_string(next_node++);
        }
        Proto node;
        for (auto input : inputs) {
            node.string(1, input);
        }
        node.string(2, output);
        node.string(4, op);
        for (const auto& attr : attributes) {
            node.message(5, attr);
        }
        proto.message(1, node);
        return output;
    }

    void integers(std::string_view name, std::initializer_list<std::uint64_t> values) {
        const auto shape = values.size() == 1 ? Shape{} : Shape{values.size()};
        auto initial = tensor(name, int64, shape);
        for (auto value : values) {
            initial.integer(7, value);
        }
        proto.message(5, initial);
    }

    std::string weight(std::string name, Shape shape) {
        weights.emplace(name, std::move(shape));
        return name;
    }

    std::string linear(const std::string& input, const std::string& name, std::uint64_t in, std::uint64_t out) {
        const auto w = weight(name + ".weight", {out, in});
        const auto bias = weight(name + ".bias", {out});
        const auto matrix = node("Transpose", {w}, {attribute("perm", {1, 0})});
        return node("Add", {node("MatMul", {input, matrix}), bias});
    }

    std::string layer_norm(const std::string& input, const std::string& name) {
        return node("LayerNormalization",
                    {input, weight(name + ".weight", {hidden}), weight(name + ".bias", {hidden})}, {epsilon()});
    }

    void external_weights(const ModelArtifact& artifact, std::uint64_t offset) {
        // Both pinned checkpoints store their FP32 parameters in lexical order.
        for (const auto& [name, shape] : weights) {
            const auto length = std::accumulate(shape.begin(), shape.end(), std::uint64_t{4},
                                                std::multiplies<>{});
            auto initial = tensor(name, fp32, shape);
            metadata(initial, "location", artifact.filename);
            metadata(initial, "offset", std::to_string(offset));
            metadata(initial, "length", std::to_string(length));
            initial.integer(14, 1); // EXTERNAL
            proto.message(5, initial);
            offset += length;
        }
        if (offset != artifact.size || weights.size() != 201) {
            throw std::logic_error("XLM-R graph and checkpoint layout do not agree");
        }
    }
};

} // namespace

std::string xlmr_graph(const ModelArtifact& weights, std::uint64_t weight_offset) {
    Graph graph;
    graph.proto.string(2, "xlm-roberta-sequence-classification");
    graph.proto.message(11, value_info("input_ids", int64, 0));
    graph.proto.message(12, value_info("logits", fp32, 2));
    graph.integers("zero", {0});
    graph.integers("one", {1});
    graph.integers("position_start", {2});
    graph.integers("head_shape", {0, 0, heads, head_size});
    graph.integers("hidden_shape", {0, 0, hidden});
    auto scale = tensor("attention_scale", fp32, {});
    scale.real(4, 0.125F);
    graph.proto.message(5, scale);

    const auto sequence = graph.node("Gather", {graph.node("Shape", {"input_ids"}), "one"});
    const auto positions = graph.node("Range", {"position_start", graph.node("Add", {sequence, "position_start"}), "one"});
    const std::string emb = "roberta.embeddings.";
    const auto embeddings = graph.node("Gather", {graph.weight(emb + "word_embeddings.weight", {250002, hidden}), "input_ids"});
    const auto position_emb = graph.node("Gather", {graph.weight(emb + "position_embeddings.weight", {514, hidden}), positions});
    const auto type_emb = graph.node("Gather", {graph.weight(emb + "token_type_embeddings.weight", {1, hidden}), "zero"});
    auto state = graph.layer_norm(graph.node("Add", {graph.node("Add", {embeddings, type_emb}), position_emb}), emb + "LayerNorm");
    const auto head_permutation = attribute("perm", {0, 2, 1, 3});
    const auto key_permutation = attribute("perm", {0, 2, 3, 1});

    for (unsigned layer = 0; layer < 12; ++layer) {
        const auto p = "roberta.encoder.layer." + std::to_string(layer) + '.';
        const auto attention_projection = [&](std::string_view name, const Proto& permutation) {
            const auto projection = graph.linear(state, p + "attention.self." + std::string(name), hidden, hidden);
            return graph.node("Transpose", {graph.node("Reshape", {projection, "head_shape"})}, {permutation});
        };
        const auto query = graph.node("Mul", {attention_projection("query", head_permutation), "attention_scale"});
        const auto key = attention_projection("key", key_permutation);
        const auto value = attention_projection("value", head_permutation);
        const auto att = graph.node("Softmax", {graph.node("MatMul", {query, key})});
        const auto context = graph.node("Transpose", {graph.node("MatMul", {att, value})}, {head_permutation});
        const auto merged = graph.node("Reshape", {context, "hidden_shape"});
        const auto attention_out = graph.linear(merged, p + "attention.output.dense", hidden, hidden);
        state = graph.layer_norm(graph.node("Add", {state, attention_out}), p + "attention.output.LayerNorm");
        const auto expanded = graph.linear(state, p + "intermediate.dense", hidden, intermediate);
        const auto output = graph.linear(graph.node("Gelu", {expanded}), p + "output.dense", intermediate, hidden);
        state = graph.layer_norm(graph.node("Add", {state, output}), p + "output.LayerNorm");
    }

    Proto sequence_axis;
    sequence_axis.string(1, "axis");
    sequence_axis.integer(3, 1);
    sequence_axis.integer(20, 2); // INT
    const auto first = graph.node("Gather", {state, "zero"}, {sequence_axis});
    const auto dense = graph.linear(first, "classifier.dense", hidden, hidden);
    const auto logits = graph.linear(graph.node("Tanh", {dense}), "classifier.out_proj", hidden, 2);
    graph.node("Identity", {logits}, {}, "logits");
    graph.external_weights(weights, weight_offset);

    Proto model, opset;
    model.integer(1, 9); // ONNX IR version
    model.string(2, "CyTextLab");
    opset.integer(2, 20);
    model.message(8, opset);
    model.message(7, graph.proto);
    return std::move(model.bytes);
}

} // namespace cytextlab::detail
