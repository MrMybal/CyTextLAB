#pragma once

#include "cytextlab/text.hpp"

#ifdef CYTEXTLAB_WITH_UDPIPE

#include <memory>

namespace cytextlab {

class UdpipeAnalyzer final : public LinguisticAnalyzer {
public:
    UdpipeAnalyzer(const std::filesystem::path& file, std::string model_id, std::string model_version);
    ~UdpipeAnalyzer() override;

    [[nodiscard]] std::string id() const override;
    [[nodiscard]] std::string version() const override;
    [[nodiscard]] LinguisticAnalysis analyze(const Document& document) const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cytextlab

#endif
