#pragma once

#include "cytextlab/text.hpp"

#include <memory>

namespace cytextlab {

// Built-in extractors. Each fills ExtractedText::utf8 with the readable text (paragraphs separated by a blank
// line), ::locations with locators such as "page 3", "paragraph 12" or "part 1.2", ::metadata with the
// properties of the file and ::warnings with what could not be read. They throw std::invalid_argument for a
// file that is not of their format, or that is damaged beyond reading.

// HTML and XHTML: visible text only, entities decoded, <title> and <meta> as metadata.
[[nodiscard]] std::unique_ptr<TextExtractor> make_html_extractor();
// Office Open XML word processing (.docx): body, tables, footnotes; core and app properties as metadata;
// tracked insertions and deletions reported as warnings.
[[nodiscard]] std::unique_ptr<TextExtractor> make_docx_extractor();
// OpenDocument text (.odt): body text and meta.xml properties.
[[nodiscard]] std::unique_ptr<TextExtractor> make_odt_extractor();
// PDF: text of each page from its content streams (Flate, ToUnicode, standard encodings) and the Info
// dictionary. Pages without text (scans) and encrypted files are reported as warnings.
[[nodiscard]] std::unique_ptr<TextExtractor> make_pdf_extractor();
// RFC 5322 e-mail (.eml): headers as metadata, text/plain parts (or text/html without one), quoted-printable
// and base64 transfer encodings, declared charsets; attachments listed as warnings.
[[nodiscard]] std::unique_ptr<TextExtractor> make_email_extractor();

// The extractor for a file from its extension and first bytes, or nullptr for plain text and Markdown.
[[nodiscard]] std::unique_ptr<TextExtractor> extractor_for(const std::filesystem::path& path, std::string_view head);

// Opens any supported file. Plain text and Markdown use Document::from_file; other formats use their
// extractor and are analyzed as plain text.
[[nodiscard]] Document open_document(const std::filesystem::path& path, DocumentOptions options = {});

// Lower-case extensions with the dot, for file dialogs: ".txt", ".md", ".pdf"...
[[nodiscard]] const std::vector<std::string>& supported_extensions();

} // namespace cytextlab
