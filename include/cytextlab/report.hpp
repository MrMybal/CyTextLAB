#pragma once

#include "cytextlab/corpus.hpp"
#include "cytextlab/models.hpp"

namespace cytextlab {

struct ReportOptions {
    FrequencyOptions frequency{1, 50, {}, false};
    std::size_t mattr_window{50};
    bool include_text{};
    bool include_unicode_findings{true};
};

[[nodiscard]] std::string report_json(const Document& document, const ReportOptions& options = {},
                                       const AiAssessment* assessment = nullptr);
[[nodiscard]] std::string frequencies_csv(std::span<const Frequency> frequencies);

} // namespace cytextlab
