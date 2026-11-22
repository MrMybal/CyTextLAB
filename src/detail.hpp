#pragma once

#include "cytextlab/text.hpp"

namespace cytextlab::detail {

std::string normalize(std::string_view value, bool case_sensitive = false);
std::string read_file(const std::filesystem::path& path);
bool accepts_locale(std::string model_locale, std::string document_locale);
double sigmoid(double logit);

} // namespace cytextlab::detail
