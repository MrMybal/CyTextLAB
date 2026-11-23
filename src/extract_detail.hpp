#pragma once

#include "cytextlab/extract.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Helpers shared by the extractors, defined in extract.cpp.
namespace cytextlab::extraction {

// Text blocks with their locator, joined by a blank line.
using Blocks = std::vector<std::pair<std::string, std::string>>;

std::string lower_ascii(std::string_view text);
std::string_view trim_ascii(std::string_view text);
void append_utf8(std::string& out, char32_t point);
bool valid_utf8(std::string_view text);
std::string sanitize_utf8(std::string_view text);
std::string charset_label(std::string_view charset);
std::string windows_1252(std::string_view bytes);
std::optional<std::string> convert_charset(std::string_view bytes, std::string_view charset);
// Raw DEFLATE (zlib = false) or zlib streams, stopping at limit bytes; complete is false when cut short.
std::string inflate(std::string_view input, bool zlib, std::size_t limit, bool& complete);
std::string decode_entities(std::string_view text, bool html);
void assemble(ExtractedText& result, const Blocks& blocks);
void add_metadata(ExtractedText& result, std::string key, std::string_view value);
void add_warning(ExtractedText& result, std::string warning);
std::string html_to_text(std::string_view utf8, std::size_t& hidden_elements);

} // namespace cytextlab::extraction
