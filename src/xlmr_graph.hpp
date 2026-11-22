#pragma once

#include "cytextlab/models.hpp"

namespace cytextlab::detail {

// Builds only the XLM-R graph. Its trainable tensors refer to the downloaded SafeTensors file.
std::string xlmr_graph(const ModelArtifact& weights, std::uint64_t weight_offset);

} // namespace cytextlab::detail
