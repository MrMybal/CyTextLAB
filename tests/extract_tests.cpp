#include "cytextlab/cytextlab.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Fixtures are built in memory. The two DEFLATE payloads (a DOCX part and a PDF content stream) were produced
// with Python's zlib from the plain texts next to them, so that real Huffman-coded data is exercised.

namespace {

using namespace cytextlab;
namespace fs = std::filesystem;

void require(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

template<class Exception, class Function>
void require_throws(Function action, std::string_view message) {
    try {
        action();
    } catch (const Exception&) {
        return;
    }
    require(false, message);
}

void write(const fs::path& path, std::string_view content) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    stream.close();
    require(static_cast<bool>(stream), "could not write test fixture");
}

struct TestDirectory {
    fs::path path = fs::current_path() /
        ("cytextlab-extract-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TestDirectory() { require(fs::create_directory(path), "could not create test directory"); }
    ~TestDirectory() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

std::string unhex(std::string_view hex) {
    std::string result;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        result += static_cast<char>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16));
    }
    return result;
}

std::string metadata(const ExtractedText& text, std::string_view key) {
    for (const auto& entry : text.metadata) {
        if (entry.key == key) {
            return entry.value;
        }
    }
    return {};
}

std::size_t metadata_count(const ExtractedText& text, std::string_view key) {
    std::size_t count = 0;
    for (const auto& entry : text.metadata) {
        count += entry.key == key;
    }
    return count;
}

bool has_warning(const ExtractedText& text, std::string_view fragment) {
    for (const auto& warning : text.warnings) {
        if (warning.find(fragment) != std::string::npos) {
            return true;
        }
    }
    return false;
}

std::string located(const ExtractedText& text, std::string_view locator) {
    for (const auto& location : text.locations) {
        if (location.locator == locator) {
            return text.utf8.substr(location.span.begin, location.span.end - location.span.begin);
        }
    }
    return "<missing " + std::string(locator) + ">";
}

// Every result must be acceptable to Document: valid UTF-8 and locations on character boundaries.
void require_consistent(const ExtractedText& text, std::string_view what) {
    for (const auto& location : text.locations) {
        require(location.span.begin <= location.span.end && location.span.end <= text.utf8.size(),
                std::string(what) + ": location outside the text");
    }
    try {
        (void)Document::from_text(text.utf8);
    } catch (const std::invalid_argument&) {
        throw std::runtime_error(std::string(what) + ": the extracted text is not valid UTF-8");
    }
}

// ---------------------------------------------------------------------------------------------------------------
// ZIP and zlib writers

std::uint32_t crc32(std::string_view data) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const auto byte : data) {
        crc ^= static_cast<unsigned char>(byte);
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1) ? 0xEDB88320U ^ (crc >> 1) : crc >> 1;
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

void put16(std::string& out, std::uint32_t value) {
    out += static_cast<char>(value & 0xFF);
    out += static_cast<char>((value >> 8) & 0xFF);
}

void put32(std::string& out, std::uint32_t value) {
    put16(out, value & 0xFFFF);
    put16(out, value >> 16);
}

struct ZipEntry {
    std::string name;
    std::string plain;
    std::string deflated; // empty: stored
    std::uint32_t declared_size = 0xFFFFFFFF; // override for bomb tests
};

std::string zip(const std::vector<ZipEntry>& entries) {
    std::string out;
    std::string directory;
    for (const auto& entry : entries) {
        const bool stored = entry.deflated.empty();
        const auto& data = stored ? entry.plain : entry.deflated;
        const auto size = entry.declared_size != 0xFFFFFFFF ? entry.declared_size : static_cast<std::uint32_t>(entry.plain.size());
        const auto offset = static_cast<std::uint32_t>(out.size());
        const auto crc = crc32(entry.plain);
        out += "PK\x03\x04";
        put16(out, 20);
        put16(out, 0);
        put16(out, stored ? 0 : 8);
        put32(out, 0);
        put32(out, crc);
        put32(out, static_cast<std::uint32_t>(data.size()));
        put32(out, size);
        put16(out, static_cast<std::uint32_t>(entry.name.size()));
        put16(out, 0);
        out += entry.name;
        out += data;
        directory += "PK\x01\x02";
        put16(directory, 20);
        put16(directory, 20);
        put16(directory, 0);
        put16(directory, stored ? 0 : 8);
        put32(directory, 0);
        put32(directory, crc);
        put32(directory, static_cast<std::uint32_t>(data.size()));
        put32(directory, size);
        put16(directory, static_cast<std::uint32_t>(entry.name.size()));
        put16(directory, 0);
        put16(directory, 0);
        put16(directory, 0);
        put16(directory, 0);
        put32(directory, 0);
        put32(directory, offset);
        directory += entry.name;
    }
    const auto directory_offset = static_cast<std::uint32_t>(out.size());
    out += directory;
    out += "PK\x05\x06";
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put16(out, static_cast<std::uint32_t>(entries.size()));
    put32(out, static_cast<std::uint32_t>(directory.size()));
    put32(out, directory_offset);
    put16(out, 0);
    return out;
}

// A zlib stream made of stored DEFLATE blocks.
std::string zlib_stored(std::string_view data) {
    std::string out("\x78\x01", 2);
    std::size_t pos = 0;
    do {
        const auto length = std::min<std::size_t>(65535, data.size() - pos);
        out += static_cast<char>(pos + length == data.size() ? 1 : 0);
        put16(out, static_cast<std::uint32_t>(length));
        put16(out, static_cast<std::uint32_t>(~length & 0xFFFF));
        out += data.substr(pos, length);
        pos += length;
    } while (pos < data.size());
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (const auto c : data) {
        a = (a + static_cast<unsigned char>(c)) % 65521;
        b = (b + a) % 65521;
    }
    const auto adler = (b << 16) | a;
    for (int shift = 24; shift >= 0; shift -= 8) {
        out += static_cast<char>((adler >> shift) & 0xFF);
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// Fixtures

const std::string docx_document_xml = R"xml(<?xml version="1.0" encoding="UTF-8" standalone="yes"?><w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" xmlns:mc="http://schemas.openxmlformats.org/markup-compatibility/2006"><w:body><w:p><w:pPr><w:pStyle w:val="Title"/><w:rPr><w:ins w:id="9" w:author="X"/></w:rPr></w:pPr><w:r><w:t>Rapport d’enquête</w:t></w:r></w:p><w:p><w:r><w:t xml:space="preserve">Le suspect </w:t></w:r><w:ins w:id="1" w:author="Alice"><w:r><w:t>a menti</w:t></w:r></w:ins><w:del w:id="2" w:author="Bob"><w:r><w:delText>avoue</w:delText></w:r></w:del><w:r><w:t>.</w:t></w:r><w:r><w:tab/><w:t>Fin</w:t><w:br/><w:t>ligne &amp; suite</w:t></w:r><w:r><w:rPr><w:vanish/></w:rPr><w:t>CACHÉ</w:t></w:r></w:p><w:tbl><w:tblPr/><w:tr><w:tc><w:tcPr/><w:p><w:r><w:t>A1</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>B1</w:t></w:r></w:p></w:tc></w:tr></w:tbl><w:p><w:r><w:fldChar w:fldCharType="begin"/></w:r><w:r><w:instrText>PAGE</w:instrText></w:r><w:r><w:t>Dernier</w:t></w:r></w:p><mc:AlternateContent><mc:Choice Requires="wps"><w:p><w:r><w:t>Choix</w:t></w:r></w:p></mc:Choice><mc:Fallback><w:p><w:r><w:t>Doublon</w:t></w:r></w:p></mc:Fallback></mc:AlternateContent><w:sectPr/></w:body></w:document>)xml";
const std::string docx_document_deflate = unhex("8d544b92d33010bd8a4a0b761325b3a0c08c3d95c91058b0480da18aad2cf7c4aad16f24394e766c390257e01a73134e42fb93d8b802c546b2bb5f3fbdee27fbe6f6a015d9830fd29a942e66734ac0085b48b34be997edfaea0d2521725370650da4f40881de663775525851693091208109499dd2324697301644099a8799756030f768bde6115ffd8ed5d617ce5b012120bf56ec7a3e7fcd349786f6345afc0f8fe6fea97257c26ac7a3cca592f1d872d146596e8b63b3bb76d9f876fb1c8f0a489decb94ae9564605943509dfe5a5099894454adf527ce0552cad4fe9d706c47a143bb3b54bcc1eb873d64752fcfaf603cc73f5f23342838a5d4d577156d215357d26c17181b3741e02f83dd0ec139050050722923f08c6c21663614b2505d091164e1a33e4f4782c6fcd02d5b35c8f59ee6c3e7020660b0764dadbaa6de31418d830323a723691da8579cebaf45a9a1e8096f83ea8e4ce0079c5b57b871dcbc9bc4e4b37e53d37329423031ae46ab9faf8f2fde29463aefa6dd31fd7d5886eed83232fb2e5e202111b4aa6f8bb7fe059771e3beb180a1f55b12ab927e7a7edd1a1fd39ecf0e2b349f3e858f4eddc37cb0fef7b0ffbc864d4d93d7823c15f10a545b25411d33cc2ca9a8877a30dae4a8b17873cc07325f1f6a5b476814edb6c40874b9d9e095aae35572ae7e2695a7e6fab1c7f167f2118aad845917512f03368cd62a76f990dbf9bec37");

std::string docx_fixture() {
    const std::string w = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"";
    return zip({
        {"[Content_Types].xml",
         R"(<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"/>)", {}},
        {"_rels/.rels",
         R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)"
         R"(<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/>)"
         R"(<Relationship Id="rId2" Type="http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties" Target="docProps/core.xml"/>)"
         R"(<Relationship Id="rId3" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/extended-properties" Target="docProps/app.xml"/>)"
         R"(</Relationships>)", {}},
        {"word/_rels/document.xml.rels",
         R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)"
         R"(<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/footnotes" Target="footnotes.xml"/>)"
         R"(<Relationship Id="rId2" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/comments" Target="comments.xml"/>)"
         R"(</Relationships>)", {}},
        {"word/document.xml", docx_document_xml, docx_document_deflate},
        {"word/footnotes.xml",
         "<w:footnotes " + w + "><w:footnote w:type=\"separator\" w:id=\"-1\"><w:p><w:r><w:separator/></w:r></w:p></w:footnote>"
         "<w:footnote w:id=\"1\"><w:p><w:r><w:t>Note de bas de page.</w:t></w:r></w:p></w:footnote></w:footnotes>", {}},
        {"word/comments.xml",
         "<w:comments " + w + "><w:comment w:id=\"0\" w:author=\"Relecteur\"><w:p><w:r><w:t>remarque</w:t></w:r></w:p></w:comment></w:comments>", {}},
        {"word/settings.xml",
         "<w:settings " + w + "><w:rsids><w:rsidRoot w:val=\"00A1\"/><w:rsid w:val=\"00A1\"/><w:rsid w:val=\"00B2\"/></w:rsids></w:settings>", {}},
        {"docProps/core.xml",
         R"(<?xml version="1.0" encoding="UTF-8"?><cp:coreProperties xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" )"
         R"(xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:dcterms="http://purl.org/dc/terms/" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">)"
         R"(<dc:title>Rapport</dc:title><dc:creator>Jean Dupont</dc:creator><cp:lastModifiedBy>Marie</cp:lastModifiedBy>)"
         R"(<cp:revision>7</cp:revision><dcterms:created xsi:type="dcterms:W3CDTF">2024-01-02T03:04:05Z</dcterms:created>)"
         R"(<dcterms:modified xsi:type="dcterms:W3CDTF">2024-02-03T04:05:06Z</dcterms:modified></cp:coreProperties>)", {}},
        {"docProps/app.xml",
         R"(<?xml version="1.0"?><Properties xmlns="http://schemas.openxmlformats.org/officeDocument/2006/extended-properties" )"
         R"(xmlns:vt="http://schemas.openxmlformats.org/officeDocument/2006/docPropsVTypes"><Template>Normal.dotm</Template>)"
         R"(<TotalTime>42</TotalTime><Application>Microsoft Office Word</Application><Company>ACME &amp; Cie</Company>)"
         R"(<HeadingPairs><vt:vector size="1" baseType="variant"><vt:variant><vt:lpstr>Titre</vt:lpstr></vt:variant></vt:vector></HeadingPairs>)"
         R"(</Properties>)", {}},
    });
}

std::string odt_fixture() {
    const std::string ns = "xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
                           "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" "
                           "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
                           "xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\" "
                           "xmlns:dc=\"http://purl.org/dc/elements/1.1/\"";
    return zip({
        {"mimetype", "application/vnd.oasis.opendocument.text", {}},
        {"META-INF/manifest.xml", "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\"/>", {}},
        {"content.xml",
         "<office:document-content " + ns + "><office:body><office:text>"
         "<text:tracked-changes><text:changed-region text:id=\"c1\"><text:deletion><office:change-info><dc:creator>Bob</dc:creator>"
         "</office:change-info><text:p>supprimé</text:p></text:deletion></text:changed-region></text:tracked-changes>"
         "<text:h text:outline-level=\"1\">Titre</text:h>"
         "<text:p>Un<text:s text:c=\"3\"/>espace<text:tab/>tab<text:line-break/>ligne<text:note text:note-class=\"footnote\">"
         "<text:note-citation>1</text:note-citation><text:note-body><text:p>La note.</text:p></text:note-body></text:note> fin."
         "<office:annotation><dc:creator>Relectrice</dc:creator><text:p>commentaire</text:p></office:annotation></text:p>"
         "<table:table><table:table-row><table:table-cell><text:p>C1</text:p></table:table-cell>"
         "<table:table-cell><text:p>C2</text:p></table:table-cell></table:table-row></table:table>"
         "<text:p><text:hidden-text text:string-value=\"x\">caché</text:hidden-text>Visible &amp; lisible</text:p>"
         "</office:text></office:body></office:document-content>", {}},
        {"meta.xml",
         "<office:document-meta " + ns + "><office:meta><meta:initial-creator>Jean</meta:initial-creator>"
         "<dc:creator>Marie</dc:creator><meta:creation-date>2024-01-01T10:00:00</meta:creation-date>"
         "<dc:date>2024-01-02T11:00:00</dc:date><meta:editing-cycles>3</meta:editing-cycles>"
         "<meta:editing-duration>PT1H2M30S</meta:editing-duration><meta:generator>LibreOffice/7.6</meta:generator>"
         "<meta:document-statistic meta:page-count=\"1\" meta:word-count=\"12\"/>"
         "<meta:user-defined meta:name=\"Dossier\">X-42</meta:user-defined></office:meta></office:document-meta>", {}},
    });
}

// Builds a PDF with a classic cross-reference table from numbered object bodies (index 0 is object 1).
std::string pdf_with_table(const std::vector<std::string>& objects, std::string_view trailer_extra) {
    std::string out = "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n";
    std::vector<std::size_t> offsets;
    for (std::size_t i = 0; i < objects.size(); ++i) {
        offsets.push_back(out.size());
        out += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
    }
    const auto xref = out.size();
    out += "xref\n0 " + std::to_string(objects.size() + 1) + "\n0000000000 65535 f \n";
    for (const auto offset : offsets) {
        auto number = std::to_string(offset);
        out += std::string(10 - number.size(), '0') + number + " 00000 n \n";
    }
    out += "trailer\n<< /Size " + std::to_string(objects.size() + 1) + " /Root 1 0 R " + std::string(trailer_extra) +
           " >>\nstartxref\n" + std::to_string(xref) + "\n%%EOF\n";
    return out;
}

std::string stream(std::string_view dictionary, std::string_view data) {
    return "<< " + std::string(dictionary) + " /Length " + std::to_string(data.size()) + " >>\nstream\n" +
           std::string(data) + "\nendstream";
}

const std::string page2_content = "BT /F2 10 Tf 1 0 0 1 100 700 Tm [<0001000200030004000200050006> -400 <0010>] TJ /F1 12 Tf 0 -20 Td (Second) Tj ET\n";
const std::string page2_flate = unhex("78da2d8c3b0a80400c057b4ff14a2d16b3f1d7c8168216b6a6132b570b41bd7fe75b903090816406433929bcc04e7808c7d3041db11b6b2f2274515291fadf1bd206383afa741236d8cc18df35c5044e9988c897637f9f58c02e8c967d30d4184f");

std::string pdf_fixture(std::string_view trailer_extra = "/Info 14 0 R") {
    std::string widths;
    for (int code = 32; code <= 126; ++code) {
        widths += code == 32 ? "278 " : "500 ";
    }
    // Line 1 is short (kept as a line), lines 2-3 are one wrapped paragraph with a hyphen at the wrap, then two
    // short sentences, then a paragraph after a large vertical gap.
    const std::string page1 = "BT\n/F1 12 Tf\n72 720 Td\n(Hello) Tj\n40 0 Td\n(world) Tj\n-40 -14 Td\n"
                              "[(Bonne) -600 (journ) -20 (\\002e, une ligne longue de test pour la marge co-)] TJ\n"
                              "0 -14 Td\n(int\\351ress\\351s et \\001nal \\223cit\\351\\224.) Tj\n"
                              "0 -14 Td\n(Courte.) Tj\n0 -14 Td\n(Suite) Tj\n"
                              "0 -60 Td\n(Nouveau paragraphe) Tj\nET\n";
    const std::string cmap =
        "/CIDInit /ProcSet findresource begin\n12 dict begin\nbegincmap\n1 begincodespacerange\n<0000> <FFFF>\n"
        "endcodespacerange\n6 beginbfchar\n<0001> <0042>\n<0002> <006F>\n<0003> <006E>\n<0004> <006A>\n"
        "<0005> <0075>\n<0006> <0072>\nendbfchar\n1 beginbfrange\n<0010> <0012> <00E0>\nendbfrange\nendcmap\nend\nend\n";
    const std::string xmp = "<?xpacket begin=\"\"?><x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF><rdf:Description "
                            "xmp:CreatorTool=\"Writer &amp; Co\" xmpMM:DocumentID=\"uuid:1234\"/></rdf:RDF></x:xmpmeta>";
    return pdf_with_table(
        {
            "<< /Type /Catalog /Pages 2 0 R /Metadata 12 0 R >>",
            "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 /Resources << /Font << /F1 6 0 R /F2 7 0 R >> >> >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 8 0 R >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents [9 0 R] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 10 0 R >>",
            "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /FirstChar 32 /LastChar 126 /Widths [" + widths +
                "] /Encoding << /Type /Encoding /BaseEncoding /WinAnsiEncoding /Differences [1 /fi /eacute] >> >>",
            "<< /Type /Font /Subtype /Type0 /BaseFont /ABCDEF+Custom /Encoding /Identity-H /DescendantFonts [11 0 R] /ToUnicode 13 0 R >>",
            stream("", page1),
            stream("/Filter /FlateDecode", page2_flate),
            stream("", "q 100 0 0 100 0 0 cm Q\n"),
            "<< /Type /Font /Subtype /CIDFontType2 /BaseFont /ABCDEF+Custom /DW 600 >>",
            stream("/Type /Metadata /Subtype /XML", xmp),
            stream("", cmap),
            "<< /Title <FEFF00C9007400E9> /Author (Jean \\(J.\\) Dupont) /Producer (CyTest) "
            "/CreationDate (D:20240131143000+01'00') /ModDate (D:20240201) >>",
        },
        trailer_extra);
}

// A PDF 1.5 file: objects in an object stream, a cross-reference stream with a PNG "Up" predictor.
std::string pdf_object_stream_fixture() {
    const std::vector<std::string> members{
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> /Contents 5 0 R >>",
        "<< /Type /Font /Subtype /TrueType /BaseFont /Arial /Encoding /WinAnsiEncoding >>",
    };
    std::string header;
    std::string body;
    for (std::size_t i = 0; i < members.size(); ++i) {
        header += std::to_string(i + 1) + " " + std::to_string(body.size()) + " ";
        body += members[i] + "\n";
    }
    const auto objstm = header + body;
    const std::string content = "BT /F1 11 Tf 50 750 Td (Flux d\\222objets) Tj ET";
    std::string out = "%PDF-1.5\n";
    const auto offset5 = out.size();
    out += "5 0 obj\n" + stream("/Filter /FlateDecode", zlib_stored(content)) + "\nendobj\n";
    const auto offset6 = out.size();
    out += "6 0 obj\n" + stream("/Type /ObjStm /N 4 /First " + std::to_string(header.size()) + " /Filter /FlateDecode",
                                zlib_stored(objstm)) + "\nendobj\n";
    const auto offset7 = out.size();
    // Rows: type (1 byte), field 2 (4 bytes), field 3 (2 bytes).
    std::vector<std::array<std::uint32_t, 3>> rows{{0, 0, 0xFFFF}, {2, 6, 0}, {2, 6, 1}, {2, 6, 2}, {2, 6, 3},
                                                   {1, static_cast<std::uint32_t>(offset5), 0},
                                                   {1, static_cast<std::uint32_t>(offset6), 0},
                                                   {1, static_cast<std::uint32_t>(offset7), 0}};
    std::string raw;
    for (const auto& row : rows) {
        raw += static_cast<char>(row[0]);
        for (int shift = 24; shift >= 0; shift -= 8) {
            raw += static_cast<char>((row[1] >> shift) & 0xFF);
        }
        raw += static_cast<char>((row[2] >> 8) & 0xFF);
        raw += static_cast<char>(row[2] & 0xFF);
    }
    std::string predicted;
    std::string previous(7, '\0');
    for (std::size_t r = 0; r < rows.size(); ++r) {
        predicted += '\x02';
        for (std::size_t i = 0; i < 7; ++i) {
            predicted += static_cast<char>(raw[r * 7 + i] - previous[i]);
        }
        previous = raw.substr(r * 7, 7);
    }
    out += "7 0 obj\n" + stream("/Type /XRef /Size 8 /W [1 4 2] /Root 1 0 R /Filter /FlateDecode "
                                "/DecodeParms << /Predictor 12 /Columns 7 >>",
                                zlib_stored(predicted)) + "\nendobj\n";
    out += "startxref\n" + std::to_string(offset7) + "\n%%EOF\n";
    return out;
}

const std::string eml_fixture =
    "Received: from mx.example.org by mail.example.com; Mon, 1 Jan 2024 10:00:02 +0100\r\n"
    "Received: from [192.0.2.1]\r\n\tby mx.example.org; Mon, 1 Jan 2024 10:00:01 +0100\r\n"
    "From: =?UTF-8?B?w4lsb2RpZQ==?= <elodie@example.org>\r\n"
    "To: bob@example.com\r\n"
    "Subject: =?ISO-8859-1?Q?R=E9union?=\r\n =?UTF-8?Q?_d=E2=80=99=C3=A9quipe?=\r\n"
    "Date: Mon, 1 Jan 2024 10:00:00 +0100\r\n"
    "Message-ID: <abc@example.org>\r\n"
    "X-Mailer: TestMailer 1.0\r\n"
    "MIME-Version: 1.0\r\n"
    "Content-Type: multipart/mixed; boundary=\"outer\"\r\n"
    "\r\n"
    "preamble\r\n"
    "--outer\r\n"
    "Content-Type: multipart/alternative; boundary=inner\r\n"
    "\r\n"
    "--inner\r\n"
    "Content-Type: text/plain; charset=utf-8\r\n"
    "Content-Transfer-Encoding: quoted-printable\r\n"
    "\r\n"
    "Bonjour =C3=A9quipe,\r\n"
    "la r=C3=A9union est d=\r\n"
    "=C3=A9plac=C3=A9e.\r\n"
    "--inner\r\n"
    "Content-Type: text/html; charset=utf-8\r\n"
    "Content-Transfer-Encoding: base64\r\n"
    "\r\n"
    "PGI+SFRNTDwvYj4=\r\n"
    "--inner--\r\n"
    "--outer\r\n"
    "Content-Type: application/pdf; name=\"rapport.pdf\"\r\n"
    "Content-Disposition: attachment; filename*=UTF-8''rapport%20%C3%A9t%C3%A9.pdf\r\n"
    "Content-Transfer-Encoding: base64\r\n"
    "\r\n"
    "JVBERi0xLjQK\r\n"
    "--outer\r\n"
    "Content-Type: text/plain; charset=iso-8859-1\r\n"
    "Content-Transfer-Encoding: 8bit\r\n"
    "\r\n"
    "Sign\xe9 : \xc9lodie\r\n"
    "--outer--\r\n";

const std::string html_fixture =
    "<!DOCTYPE html><html lang=\"fr\"><head><meta charset=\"utf-8\"><title>Titre &amp; test</title>"
    "<meta name=\"author\" content=\"Jean\"><meta name=\"generator\" content=\"Hugo\">"
    "<style>p { color: red }</style><script>var x = \"<p>script</p>\";</script></head><body>"
    "<h1>Caf&eacute; &lt;noir&gt;</h1><p>Un   texte\n<b>gras</b>&#x2019;s &#8212; fin.</p>"
    "<div hidden>secret</div><p style=\"display: none\">invisible</p><!-- commentaire -->"
    "<p>Ligne<br>deux</p><table><tr><td>A</td><td>B</td></tr><tr><td>C</td><td>D</td></tr></table>"
    "<ul><li>un<li>deux</ul><pre>  code\n  bloc</pre></body></html>";

// ---------------------------------------------------------------------------------------------------------------
// Tests

void html_tests() {
    const auto text = make_html_extractor()->extract(html_fixture);
    require_consistent(text, "html");
    require(text.utf8 == "Café <noir>\n\nUn texte gras’s — fin.\n\nLigne\ndeux\n\nA\tB\n\nC\tD\n\nun\n\ndeux\n\ncode\n  bloc",
            "HTML visible text: " + text.utf8);
    require(text.utf8.find("color") == std::string::npos && text.utf8.find("script") == std::string::npos &&
                text.utf8.find("secret") == std::string::npos && text.utf8.find("invisible") == std::string::npos &&
                text.utf8.find("commentaire") == std::string::npos && text.utf8.find("Titre") == std::string::npos,
            "HTML skips head, scripts, styles, comments and hidden elements");
    require(metadata(text, "title") == "Titre & test" && metadata(text, "author") == "Jean" &&
                metadata(text, "generator") == "Hugo" && metadata(text, "language") == "fr",
            "HTML metadata");
    require(text.encoding == "UTF-8" && has_warning(text, "2 hidden HTML elements"), "HTML hidden warning");
    require(located(text, "paragraph 1") == "Café <noir>", "HTML paragraph locations");

    const auto legacy = make_html_extractor()->extract("<html><head><meta http-equiv=\"Content-Type\" "
                                                       "content=\"text/html; charset=windows-1252\"></head><body>"
                                                       "<p>\x93" "Caf\xe9\x94</p></body></html>");
    require(legacy.utf8 == "“Café”" && legacy.encoding == "Windows-1252", "HTML declared charset: " + legacy.utf8);
    const auto undeclared = make_html_extractor()->extract("<p>Caf\xe9</p>");
    require(undeclared.utf8 == "Café" && undeclared.encoding == "Windows-1252" &&
                has_warning(undeclared, "not valid UTF-8"),
            "HTML without charset falls back to Windows-1252");
}

void plain_text_tests(const fs::path& scratch) {
    write(scratch / "legacy.txt", "Caf\xe9 \x93" "cit\xe9\x94 \x80 100\n");
    const auto legacy = Document::from_file(scratch / "legacy.txt");
    require(legacy.text() == "Café “cité” € 100\n", "Windows-1252 decoding: " + std::string(legacy.text()));
    require(legacy.source().encoding == "Windows-1252", "Windows-1252 encoding label");
    require(legacy.source().warnings.size() == 1 &&
                legacy.source().warnings[0] == "The file is not valid UTF-8 and was decoded as Windows-1252.",
            "Windows-1252 warning");
    write(scratch / "utf8.txt", "Café\n");
    const auto utf8 = Document::from_file(scratch / "utf8.txt");
    require(utf8.source().encoding == "UTF-8" && utf8.source().warnings.empty(), "valid UTF-8 has no warning");
    write(scratch / "bom.txt", "\xEF\xBB\xBF" "Caf\xe9");
    const auto bom = Document::from_file(scratch / "bom.txt");
    require(bom.text() == "Café" && bom.source().encoding == "Windows-1252", "invalid UTF-8 after a BOM");
}

void docx_tests() {
    const auto bytes = docx_fixture();
    const auto text = make_docx_extractor()->extract(bytes);
    require_consistent(text, "docx");
    require(text.utf8 == "Rapport d’enquête\n\nLe suspect a menti.\tFin\nligne & suite\n\nA1\tB1\n\nDernier\n\nChoix\n\n"
                         "Note de bas de page.",
            "DOCX text: " + text.utf8);
    require(located(text, "paragraph 2") == "Le suspect a menti.\tFin\nligne & suite" &&
                located(text, "table 1, row 1") == "A1\tB1" && located(text, "footnote 1") == "Note de bas de page.",
            "DOCX locations");
    require(metadata(text, "title") == "Rapport" && metadata(text, "author") == "Jean Dupont" &&
                metadata(text, "last_modified_by") == "Marie" && metadata(text, "revision") == "7" &&
                metadata(text, "created") == "2024-01-02T03:04:05Z" && metadata(text, "modified") == "2024-02-03T04:05:06Z",
            "DOCX core properties");
    require(metadata(text, "application") == "Microsoft Office Word" && metadata(text, "company") == "ACME & Cie" &&
                metadata(text, "template") == "Normal.dotm" && metadata(text, "total_editing_time") == "42 minutes" &&
                metadata(text, "editing_sessions") == "2",
            "DOCX app properties");
    require(metadata_count(text, "change_author") == 2 && metadata(text, "comment_author") == "Relecteur",
            "DOCX revision and comment authors");
    require(has_warning(text, "1 tracked insertion is included") && has_warning(text, "1 tracked deletion is not included") &&
                has_warning(text, "1 comment is not included") && has_warning(text, "1 run of hidden text is not included"),
            "DOCX revision warnings");
    require(text.utf8.find("avoue") == std::string::npos && text.utf8.find("CACH") == std::string::npos &&
                text.utf8.find("PAGE") == std::string::npos && text.utf8.find("Doublon") == std::string::npos &&
                text.utf8.find("remarque") == std::string::npos,
            "DOCX excludes deletions, hidden runs, field codes, fallbacks and comments");

    require_throws<std::invalid_argument>([] { (void)make_docx_extractor()->extract("not a zip archive at all"); },
                                          "DOCX rejects non-ZIP input");
    require_throws<std::invalid_argument>([] { (void)make_docx_extractor()->extract(odt_fixture()); },
                                          "DOCX rejects an archive without word/document.xml");
    require_throws<std::invalid_argument>([] {
        (void)make_docx_extractor()->extract(std::string("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8) + std::string(600, '\0'));
    }, "DOCX rejects OLE (encrypted) files");
    // ZIP bombs: an impossible ratio and a size over the expansion limit.
    require_throws<std::invalid_argument>([] {
        (void)make_docx_extractor()->extract(zip({{"word/document.xml", "x", unhex("abacbe0200"), 100000000}}));
    }, "DOCX rejects an impossible compression ratio");
    require_throws<std::invalid_argument>([] {
        (void)make_docx_extractor()->extract(zip({{"word/document.xml", std::string(10, 'x'), {}, 0x7FFFFFFF}}));
    }, "DOCX rejects entries over the expansion limit");
    // Damaged CRC: still read, with a warning.
    auto damaged = docx_fixture();
    const auto at = damaged.find("Note de bas");
    damaged[at] = 'M';
    const auto crc = make_docx_extractor()->extract(damaged);
    require(has_warning(crc, "fails its CRC check") && crc.utf8.find("Mote de bas") != std::string::npos, "DOCX CRC warning");
}

void odt_tests() {
    const auto text = make_odt_extractor()->extract(odt_fixture());
    require_consistent(text, "odt");
    require(text.utf8 == "Titre\n\nUn   espace\ttab\nligne fin.\n\nC1\tC2\n\nVisible & lisible\n\nLa note.",
            "ODT text: " + text.utf8);
    require(located(text, "paragraph 1") == "Titre" && located(text, "table 1, row 1") == "C1\tC2" &&
                located(text, "footnote 1") == "La note.",
            "ODT locations");
    require(metadata(text, "author") == "Jean" && metadata(text, "last_modified_by") == "Marie" &&
                metadata(text, "created") == "2024-01-01T10:00:00" && metadata(text, "modified") == "2024-01-02T11:00:00" &&
                metadata(text, "revision") == "3" && metadata(text, "total_editing_time") == "62 minutes" &&
                metadata(text, "application") == "LibreOffice/7.6" && metadata(text, "pages") == "1" &&
                metadata(text, "words") == "12" && metadata(text, "custom") == "Dossier: X-42" &&
                metadata(text, "comment_author") == "Relectrice",
            "ODT metadata");
    require(has_warning(text, "1 tracked deletion is not included") && has_warning(text, "1 comment is not included") &&
                has_warning(text, "1 hidden paragraph or section is not included"),
            "ODT warnings");
    require_throws<std::invalid_argument>([] {
        (void)make_odt_extractor()->extract(zip({{"mimetype", "application/vnd.oasis.opendocument.spreadsheet", {}},
                                                  {"content.xml", "<x/>", {}}}));
    }, "ODT rejects other OpenDocument types");
    require_throws<std::invalid_argument>([] {
        (void)make_odt_extractor()->extract(zip({{"mimetype", "application/vnd.oasis.opendocument.text", {}},
                                                  {"META-INF/manifest.xml", "<manifest:encryption-data/>", {}},
                                                  {"content.xml", "garbage", {}}}));
    }, "ODT rejects encrypted files");
}

void pdf_tests() {
    const auto bytes = pdf_fixture();
    const auto text = make_pdf_extractor()->extract(bytes);
    require_consistent(text, "pdf");
    require(located(text, "page 1") == "Hello world\nBonne journée, une ligne longue de test pour la marge co-intéressés et "
                                       "final “cité”.\n\nCourte.\n\nSuite\n\nNouveau paragraphe",
            "PDF page 1 (positions, TJ gaps, line joining, Differences, WinAnsi): " + text.utf8);
    require(located(text, "page 2") == "Bonjour à Second", "PDF page 2 (Flate, ToUnicode, Type0): " + text.utf8);
    require(Document::from_text(text.utf8).sentences().size() == 6, "PDF wrapped lines do not split sentences");
    require(text.locations.size() == 2 && has_warning(text, "Page 3 has no text layer (scanned image?)"),
            "PDF empty page warning");
    require(metadata(text, "title") == "Été" && metadata(text, "author") == "Jean (J.) Dupont" &&
                metadata(text, "producer") == "CyTest" && metadata(text, "created") == "2024-01-31T14:30:00+01:00" &&
                metadata(text, "modified") == "2024-02-01T00:00:00" && metadata(text, "pages") == "3" &&
                metadata(text, "pdf_version") == "1.4",
            "PDF Info dictionary");
    require(metadata(text, "xmp_creator_tool") == "Writer & Co" && metadata(text, "document_id") == "uuid:1234",
            "PDF XMP metadata");

    const auto modern = make_pdf_extractor()->extract(pdf_object_stream_fixture());
    require_consistent(modern, "pdf 1.5");
    require(modern.utf8 == "Flux d’objets" && modern.warnings.empty(), "PDF object and xref streams: " + modern.utf8);

    // A wrong startxref: the objects are found by scanning.
    auto broken = bytes;
    const auto startxref = broken.rfind("startxref\n");
    broken.replace(startxref + 10, broken.find('\n', startxref + 10) - startxref - 10, "999999");
    const auto repaired = make_pdf_extractor()->extract(broken);
    require(located(repaired, "page 2") == "Bonjour à Second" && has_warning(repaired, "cross-reference table is damaged"),
            "PDF reconstruction of a damaged xref");

    require_throws<std::invalid_argument>([] {
        (void)make_pdf_extractor()->extract(pdf_fixture("/Encrypt << /Filter /Standard /V 1 /R 2 >>"));
    }, "encrypted PDF");
    require_throws<std::invalid_argument>([] { (void)make_pdf_extractor()->extract("hello"); }, "not a PDF");
    require_throws<std::invalid_argument>([] { (void)make_pdf_extractor()->extract("%PDF-1.4\n1 0 obj\n<<>>\nendobj\n"); },
                                          "PDF without a catalog");
    // Self-referencing pages tree and form XObject must terminate.
    const auto cyclic = make_pdf_extractor()->extract(pdf_with_table(
        {"<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [2 0 R 3 0 R] /Count 1 >>",
         "<< /Type /Page /Parent 2 0 R /Resources << /XObject << /X 4 0 R >> >> /Contents 5 0 R >>",
         stream("/Type /XObject /Subtype /Form /Resources << /XObject << /X 4 0 R >> >>", "/X Do BT (Forme) Tj ET"),
         stream("", "/X Do")},
        ""));
    require(cyclic.utf8 == "Forme", "PDF cycles terminate: " + cyclic.utf8);
}

void email_tests() {
    const auto text = make_email_extractor()->extract(eml_fixture);
    require_consistent(text, "eml");
    require(text.utf8 == "Bonjour équipe,\nla réunion est déplacée.\n\nSigné : Élodie", "e-mail body: " + text.utf8);
    require(located(text, "part 1.1").starts_with("Bonjour") && located(text, "part 3") == "Signé : Élodie",
            "e-mail part locations");
    require(metadata(text, "subject") == "Réunion d’équipe" && metadata(text, "from") == "Élodie <elodie@example.org>" &&
                metadata(text, "to") == "bob@example.com" && metadata(text, "message_id") == "<abc@example.org>" &&
                metadata(text, "date") == "Mon, 1 Jan 2024 10:00:00 +0100" && metadata(text, "x_mailer") == "TestMailer 1.0",
            "e-mail headers");
    std::vector<std::string> received;
    for (const auto& entry : text.metadata) {
        if (entry.key == "received") {
            received.push_back(entry.value);
        }
    }
    require(received.size() == 2 && received[0].starts_with("from mx.example.org") &&
                received[1] == "from [192.0.2.1] by mx.example.org; Mon, 1 Jan 2024 10:00:01 +0100",
            "e-mail Received headers in order");
    require(has_warning(text, "Attachment not analyzed: rapport été.pdf (application/pdf, 9 bytes)"),
            "e-mail attachment warning");
    require(text.encoding == "UTF-8", "e-mail encoding");

    const auto html_only = make_email_extractor()->extract(
        "From: a@example.org\nSubject: test\nContent-Type: text/html; charset=\"windows-1252\"\n\n<p>Caf\xe9 <b>cr\xe8me</b></p><p>Fin</p>\n");
    require(html_only.utf8 == "Café crème\n\nFin" && html_only.encoding == "Windows-1252", "e-mail HTML body: " + html_only.utf8);
    const auto flowed = make_email_extractor()->extract(
        "From: a@example.org\nContent-Type: text/plain; format=flowed\n\nUne ligne \ncoupee.\n-- \nSig\n");
    require(flowed.utf8 == "Une ligne coupee.\n-- \nSig", "format=flowed: " + flowed.utf8);
    const auto legacy = make_email_extractor()->extract("From: a@example.org\nSubject: x\n\nCaf\xe9\n");
    require(legacy.utf8 == "Café" && legacy.encoding == "Windows-1252" && has_warning(legacy, "not valid UTF-8"),
            "e-mail without charset");
    require_throws<std::invalid_argument>([] { (void)make_email_extractor()->extract("Just some text.\nNo headers."); },
                                          "not an e-mail");
}

void dispatch_tests(const fs::path& scratch) {
    require(extractor_for("a.PDF", "")->id() == "pdf" && extractor_for("a.docx", "")->id() == "docx" &&
                extractor_for("a.odt", "")->id() == "odt" && extractor_for("a.eml", "")->id() == "email" &&
                extractor_for("a.htm", "")->id() == "html" && !extractor_for("a.txt", "plain") &&
                !extractor_for("a.md", "# Titre"),
            "extractor_for by extension");
    require(extractor_for("a.txt", "%PDF-1.7\n")->id() == "pdf" && extractor_for("a.bin", "<!DOCTYPE html><p>")->id() == "html" &&
                extractor_for("a.zip", "PK\x03\x04....mimetypeapplication/vnd.oasis.opendocument.text")->id() == "odt",
            "extractor_for sniffs content");
    const auto& extensions = supported_extensions();
    for (const auto* extension : {".txt", ".md", ".pdf", ".docx", ".odt", ".eml", ".html"}) {
        require(std::find(extensions.begin(), extensions.end(), extension) != extensions.end(), "supported extension");
    }

    write(scratch / "rapport.docx", docx_fixture());
    const auto docx = open_document(scratch / "rapport.docx");
    require(docx.source().extractor == "docx" && docx.source().name == "rapport.docx" && !docx.source().locations.empty() &&
                !docx.source().metadata.empty() && !docx.source().warnings.empty() && !docx.tokens().empty(),
            "open_document DOCX");
    write(scratch / "misnamed.txt", pdf_fixture());
    const auto pdf = open_document(scratch / "misnamed.txt");
    require(pdf.source().extractor == "pdf" && pdf.text().starts_with("Hello world"), "open_document sniffs a PDF");
    write(scratch / "notes.md", "# Titre\n\nTexte.");
    const auto markdown = open_document(scratch / "notes.md");
    require(markdown.options().format == TextFormat::markdown && markdown.blocks().front().kind == BlockKind::heading,
            "open_document Markdown");
    write(scratch / "message.eml", eml_fixture);
    require(open_document(scratch / "message.eml").source().extractor == "email", "open_document e-mail");
}

// Truncated and mutated inputs: the extractors throw or return consistent results, and never hang or crash.
void robustness_tests() {
    struct Case {
        std::string name;
        std::unique_ptr<TextExtractor> extractor;
        std::string bytes;
    };
    std::vector<Case> cases;
    cases.push_back({"pdf", make_pdf_extractor(), pdf_fixture()});
    cases.push_back({"pdf 1.5", make_pdf_extractor(), pdf_object_stream_fixture()});
    cases.push_back({"docx", make_docx_extractor(), docx_fixture()});
    cases.push_back({"odt", make_odt_extractor(), odt_fixture()});
    cases.push_back({"eml", make_email_extractor(), eml_fixture});
    cases.push_back({"html", make_html_extractor(), html_fixture});
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;
    const auto random = [&] {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    std::size_t runs = 0;
    for (auto& item : cases) {
        const auto attempt = [&](const std::string& bytes) {
            ++runs;
            try {
                require_consistent(item.extractor->extract(bytes), item.name);
            } catch (const std::invalid_argument&) {
            } catch (const std::length_error&) {
            }
        };
        for (std::size_t length = 0; length < item.bytes.size(); length += std::max<std::size_t>(1, item.bytes.size() / 97)) {
            attempt(item.bytes.substr(0, length));
        }
        for (int round = 0; round < 300; ++round) {
            auto bytes = item.bytes;
            const auto changes = 1 + random() % 8;
            for (std::uint64_t k = 0; k < changes; ++k) {
                const auto at = static_cast<std::size_t>(random() % bytes.size());
                switch (random() % 3) {
                case 0: bytes[at] = static_cast<char>(random() & 0xFF); break;
                case 1: bytes.erase(at, 1 + random() % 16); break;
                default: bytes.insert(at, bytes.substr(static_cast<std::size_t>(random() % bytes.size()), 1 + random() % 32)); break;
                }
                if (bytes.empty()) {
                    bytes = "x";
                }
            }
            attempt(bytes);
        }
    }
    require(runs > 1500, "robustness runs");
}

} // namespace

// With file arguments, prints what open_document reads from each file instead of running the tests.
int dump(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const auto document = open_document(fs::u8path(argv[i]));
        const auto& source = document.source();
        std::cout << "== " << source.name << " (" << source.extractor << ", " << source.encoding << "): "
                  << document.tokens().size() << " words, " << document.sentences().size() << " sentences, "
                  << document.blocks().size() << " blocks\n";
        for (const auto& entry : source.metadata) {
            std::cout << "  " << entry.key << " = " << entry.value << '\n';
        }
        for (const auto& warning : source.warnings) {
            std::cout << "  warning: " << warning << '\n';
        }
        for (const auto& location : source.locations) {
            std::cout << "  " << location.locator << ": " << location.span.begin << "-" << location.span.end << '\n';
        }
        std::cout << document.text() << "\n";
    }
    return 0;
}

int main(int argc, char** argv) {
    try {
        if (argc > 1) {
            return dump(argc, argv);
        }
        TestDirectory scratch;
        html_tests();
        plain_text_tests(scratch.path);
        docx_tests();
        odt_tests();
        pdf_tests();
        email_tests();
        dispatch_tests(scratch.path);
        robustness_tests();
        std::cout << "cytextlab extract tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << '\n';
        return 1;
    }
}
