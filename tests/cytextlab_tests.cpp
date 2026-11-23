#include "cytextlab/cytextlab.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>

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
        ("cytextlab-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TestDirectory() { require(fs::create_directory(path), "could not create test directory"); }
    ~TestDirectory() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

void text_and_unicode(const fs::path& scratch) {
    const auto doc = Document::from_text("## Enquête\r\n\r\nL’auteur lit le café.\r\n\r\n- Item\r\n```\r\n# code\r\n```\r\n> Citation",
                                         {"fr", TextFormat::markdown});
    require(doc.blocks().size() == 5, "Markdown block count");
    require(doc.blocks()[0].kind == BlockKind::heading && doc.blocks()[0].level == 2, "heading level");
    require(doc.blocks()[3].kind == BlockKind::code && doc.view(doc.blocks()[3].span).find("# code") != std::string_view::npos,
            "fenced code span");
    require(concordance(doc, "l'auteur").size() == 1, "apostrophe equivalence");
    require(doc.view(concordance(doc, "café").front().match) == "café", "UTF-8 byte position");
    auto original = std::string("\xff\xfe\x63\0\x61\0\x66\0\xe9\0", 10);
    write(scratch / "x.txt", original);
    auto file = Document::from_file(scratch / "x.txt");
    require(file.text() == "café" && file.original_bytes() == original && file.source().sha256 == sha256(original),
            "UTF-16 decoding and byte provenance");
    require(sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 vector");
    require(sha256_file(scratch / "x.txt") == file.source().sha256, "file SHA-256");
    require_throws<std::invalid_argument>([] { (void)Document::from_text("\xc0\x80"); }, "invalid UTF-8 must fail");
    auto anomalies = Document::from_text("café cafe\u0301 test t\u0435st \u00a0\u200b\u202e");
    const auto found = inspect_unicode(anomalies);
    const auto has = [&](FindingKind kind) {
        return std::any_of(found.begin(), found.end(), [kind](const auto& item) { return item.kind == kind; });
    };
    require(has(FindingKind::confusable) && has(FindingKind::mixed_scripts) && has(FindingKind::bidi_control) &&
            has(FindingKind::unusual_space) && has(FindingKind::invisible), "Unicode findings");
    require(frequencies(anomalies).front().count == 2, "NFC equivalents share frequency");
}

void quantitative() {
    const auto doc = Document::from_text("Chat chat chien. Chien chat.");
    const auto stats = statistics(doc, 2);
    require(stats.words == 5 && stats.unique_words == 2 && stats.sentences == 2 && stats.punctuation == 2,
            "lexical and sentence statistics");
    require(stats.sentence_lengths.median == 2.5 && stats.mattr == 0.75, "sentence median and MATTR");
    require(!statistics(Document::from_text("")).mattr, "short MATTR is missing");
    require(frequencies(doc).front().per_thousand == 600, "normalized word frequency");
    require(ngrams(doc, 2).size() == 4, "word bigrams");
    require(concordance(Document::from_text("a a a"), "a a").size() == 2, "overlapping concordance matches");
    require(collocates(doc, "chat", 1).front().count == 2, "collocation counts");
    auto other = Document::from_text("chat vert vert");
    auto terms = keyness(std::span(&doc, 1), std::span(&other, 1));
    const auto green = std::find_if(terms.begin(), terms.end(), [](const auto& item) { return item.term == "vert"; });
    require(green != terms.end() && green->signed_g2 < 0 && green->reference_count == 2, "signed G squared");
    const auto profile = style_profile(doc, {{"chat", "chien"}, 3});
    require(profile.features.at("word:chat") == 0.6 && *style_distance(profile, profile) < 1e-10, "style profile");
    auto style = Document::from_text("oui oui oui. Impossible ! Vraiment non.");
    require(style_changes(style, 3, 1).size() == 1, "style window boundary");
    const auto seg = Document::from_text("mer vague mer\n\nmer vague\n\nroute voiture voiture\n\nroute voiture");
    const auto regions = topic_segments(seg, 1);
    require(regions.size() == 2 && seg.view(regions[1]).starts_with("route"), "lexical topic segmentation");
}

void comparison() {
    const auto a = Document::from_text("intro\r\nbleu ciel calme\nfin\n");
    const auto b = Document::from_text("intro\r\nvert ciel calme\nfin\n");
    for (const auto unit : {DiffUnit::line, DiffUnit::token}) {
        for (const auto budget : {0U, 1'000U}) {
            auto result = diff(a, b, unit, budget);
            std::string left, right;
            for (const auto& hunk : result.hunks) {
                left += a.view(hunk.left);
                right += b.view(hunk.right);
                if (hunk.kind == DiffKind::equal) {
                    require(a.view(hunk.left) == b.view(hunk.right), "equal spans agree");
                }
            }
            require(left == a.text() && right == b.text() && result.exact == (budget != 0), "diff reconstructs originals");
        }
    }
    const auto shared = shared_passages(a, b, 3);
    require(!shared.truncated && shared.passages.size() == 1 && a.view(shared.passages[0].left) == "ciel calme\nfin",
            "maximal shared passage");
    require(shared_passages(a, b, 3, 0).truncated, "shared passage search budget");
}

void annotations_and_reports() {
    const auto doc = Document::from_text("Éva va au café.\n", {}, "test \"name\"");
    const auto conllu =
        "1\tÉva\tÉva\tPROPN\t_\t_\t2\tnsubj\t_\tTokenRange=0:3\n"
        "2\tva\taller\tVERB\t_\t_\t0\troot\t_\tTokenRange=4:6\n"
        "3-4\tau\t_\t_\t_\t_\t_\t_\t_\tTokenRange=7:9\n"
        "3\tà\tà\tADP\t_\t_\t5\tcase\t_\t_\n"
        "4\tle\tle\tDET\t_\t_\t5\tdet\t_\t_\n"
        "5\tcafé\tcafé\tNOUN\t_\t_\t2\tobl\t_\tTokenRange=10:14\n";
    const auto analysis = import_conllu(doc, conllu);
    require(analysis.tokens.size() == 5 && analysis.tokens[0].head == 1 && !analysis.tokens[1].head,
            "CoNLL-U head indexes");
    require(doc.view(analysis.tokens[4].span) == "café" && doc.view(analysis.tokens[2].span) == "au" &&
            analysis.tokens[2].span == analysis.tokens[3].span, "CoNLL-U Unicode offsets and compound token");
    require(lemma_frequencies(analysis).size() == 5, "lemma frequency integration");
    require_throws<std::invalid_argument>([&] {
        (void)import_conllu(doc, "1\tÉ\tÉ\tPROPN\t_\t_\t0\troot\t_\tTokenRange=1:2\n", ConlluOffsets::utf8_bytes);
    }, "CoNLL-U range must follow UTF-8 boundaries");
    auto report = report_json(doc);
    require(report.find(doc.source().sha256) != std::string::npos && report.find("\"text\":") == std::string::npos &&
            report.find("test \\\"name\\\"") != std::string::npos, "report provenance, escaping and default text visibility");
    ReportOptions options;
    options.include_text = true;
    require(report_json(doc, options).find("café.\\u000a") != std::string::npos, "report escaped text");
    const std::array rows{Frequency{"a,\"b", 2, 4}};
    require(frequencies_csv(rows) == "term,count,per_thousand\r\n\"a,\"\"b\",2,4\r\n", "CSV escaping");
}

void models(const fs::path& scratch) {
    const ModelStore cache(scratch / "cache");
    const std::string model = "CYTEXTLAB_LINEAR_V1\nid test\nversion 1\nlocale fr\nmin_words 3\nthreshold 0.5\n"
                              "bias -1\nweight repeated_bigram_fraction 10\n";
    const ModelSpec spec{"test", "1", "MIT", {{"linear.txt", {}, sha256(model), model.size()}}};
    require(!cache.locate(spec), "empty cache lookup");
    require_throws<std::runtime_error>([&] {
        (void)cache.install(spec, [&](const ModelArtifact&, const fs::path& path) { write(path, "bad"); });
    }, "incorrect download must fail the verification");
    require(fs::is_empty(scratch / "cache" / "test"), "failed download cleans stage");
    const auto install = [&] {
        return cache.install(spec, [&](const ModelArtifact&, const fs::path& path) { write(path, model); });
    };
    auto future = std::async(std::launch::async, install);
    const auto location = install();
    require(future.get() == location && cache.locate(spec) == location, "concurrent installs converge");
    require(cache.install(spec, {}) == location, "cache hit can be offline");
    const LinearAiDetector detector(location / "linear.txt");
    const auto repetitive = detector.assess(Document::from_text("oui oui oui oui"));
    require(repetitive.signal == AiSignal::detected && repetitive.score && repetitive.model_id == "test", "external model score");
    require(detector.assess(Document::from_text("oui non peut-être")).signal == AiSignal::not_detected, "different model score");
    require(detector.assess(Document::from_text("oui")).reason == "insufficient_words", "short assessment abstains");
    require(detector.assess(Document::from_text("this is a test", {"en"})).reason == "unsupported_locale", "locale abstention");
    auto bad_spec = spec;
    bad_spec.artifacts[0].filename = "../outside";
    require_throws<std::invalid_argument>([&] { (void)cache.locate(bad_spec); }, "invalid model path");
    write(location / "linear.txt", model + " ");
    require(!cache.locate(spec), "modified artifact is detected");
    require_throws<std::runtime_error>([&] { (void)install(); }, "invalid committed files are preserved");
#ifdef CYTEXTLAB_WITH_CURL
    require_throws<std::invalid_argument>([&] {
        fetch_https({"bad.txt", "http://example.invalid/", {}, {}}, scratch / "bad.txt");
    }, "insecure model URL must fail");
    auto cancelled_spec = spec;
    cancelled_spec.id = "cancelled";
    cancelled_spec.artifacts[0].url = "https://example.invalid/model";
    bool progress_called = false;
    const auto fetch = make_https_fetcher({}, [&](std::uintmax_t bytes) {
        progress_called = bytes == 0;
        return false;
    });
    require_throws<std::runtime_error>([&] { (void)cache.install(cancelled_spec, fetch); }, "cancelled model download fails");
    require(progress_called && !cache.locate(cancelled_spec) && fs::is_empty(scratch / "cache" / "cancelled"),
            "cancelled download calls progress and cleans stage");
#endif
}

void native_tools() {
    ToolRegistry registry;
    registry.add({"app.tokens", "Tokens", "Counts tokens", {}, {}},
                 [&registry](const Document& doc, std::string_view) {
                     require(registry.tools().size() == 1, "tool can query the registry while running");
                     return "{\"tokens\":" + std::to_string(doc.tokens().size()) + "}";
                 });
    const auto doc = Document::from_text("été chaud");
    require(registry.run("app.tokens", doc) == "{\"tokens\":2}", "native tool execution");
    require_throws<std::out_of_range>([&] { (void)registry.run("missing", doc); }, "unknown tool error");
    require_throws<std::invalid_argument>([&] {
        registry.add({"app.tokens", "Duplicate", {}, {}, {}},
                     [](const Document&, std::string_view) { return "{}"; });
    }, "duplicate tool error");
}

#ifdef _WIN32
void dll_tools(const fs::path& scratch, const fs::path& fixture) {
    const auto directory = scratch / fs::path(u8"extensions été");
    const auto valid = directory / fs::path(u8"01-échantillon.DLL");
    const auto broken = directory / "00-broken.dll";
    fs::create_directories(directory / "nested");
    fs::copy_file(fixture, valid);
    fs::copy_file(fixture, directory / "nested" / "nested.dll");
    write(directory / "notes.txt", "ignored");
    write(broken, "not a DLL");

    {
        ToolRegistry registry;
        const auto result = registry.load_plugins(directory);
        require(result.size() == 2, "only direct DLL files are considered");
        require(result[0].path == broken && result[0].status == PluginLoadStatus::failed && !result[0].error.empty(),
                "broken DLL has its own diagnostic");
        require(result[1].path == valid && result[1].status == PluginLoadStatus::loaded &&
                result[1].plugin_id == "sample" && result[1].tool_count == 2 && result[1].error.empty(),
                "independent DLL loaded from Unicode path");
        const auto tools = registry.tools();
        require(tools.size() == 2 && tools[1].id == "sample.utf8-bytes" && tools[1].plugin_id == "sample" &&
                tools[1].plugin_version == "1.0" && tools[1].name == "UTF-8 byte count", "plugin tool metadata");

        const auto doc = Document::from_text("été");
        require(registry.run("sample.utf8-bytes", doc) == "{\"utf8_bytes\":5}", "plugin called with original UTF-8 text");
        const std::string_view options = "{\"label\":\"été\"}";
        require(registry.run("sample.echo-options", doc, options) == options, "options and result preserve UTF-8");
        try {
            (void)registry.run("sample.utf8-bytes", doc, options);
            require(false, "plugin should reject options");
        } catch (const std::runtime_error& error) {
            require(std::string_view(error.what()) == "Byte count takes no options", "plugin error preserved");
        }

        const auto duplicate = directory / "02-copy.dll";
        fs::copy_file(fixture, duplicate);
        const auto again = registry.load_plugins(directory);
        require(again.size() == 3 && again[1].status == PluginLoadStatus::already_loaded &&
                again[2].status == PluginLoadStatus::failed && again[2].error.find("Duplicate plugin ID") != std::string::npos &&
                registry.tools().size() == 2, "rescan is idempotent and duplicate plugin IDs are rejected");
        require(fs::remove(duplicate), "rejected DLL released");
    }

    {
        ToolRegistry registry;
        registry.add({"sample.utf8-bytes", "Existing tool", {}, {}, {}},
                     [](const Document&, std::string_view) { return "{}"; });
        const auto result = registry.load_plugins(directory);
        require(result.size() == 2 && result[1].status == PluginLoadStatus::failed &&
                result[1].error.find("Duplicate tool ID") != std::string::npos, "collision with existing tool rejected");
        require(registry.tools().size() == 1, "failed plugin registration is atomic");
    }

    require(fs::remove(valid), "registry released the DLL");
}
#endif

void audit_regressions() {
    const auto japanese = Document::from_text("食べる");
    require(std::ranges::none_of(inspect_unicode(japanese), [](const UnicodeFinding& finding) {
        return finding.kind == FindingKind::mixed_scripts;
    }), "Han with kana is ordinary Japanese, not mixed scripts");
    const auto spoofed = Document::from_text("p\xd0\xb0ypal");
    require(std::ranges::any_of(inspect_unicode(spoofed), [](const UnicodeFinding& finding) {
        return finding.kind == FindingKind::mixed_scripts;
    }), "Latin with Cyrillic stays mixed scripts");

    const auto fenced = Document::from_text("  ```\n  x\n  ```", {"fr", TextFormat::markdown});
    require(!fenced.blocks().empty() && fenced.blocks().front().kind == BlockKind::code &&
            fenced.blocks().front().span.begin == 2, "fenced code starts at its fence, like other blocks");

    const auto report = report_json(Document::from_text("ok", {}, "bad\xff name"));
    require(report.find("\xff") == std::string::npos && report.find("\\ufffd") != std::string::npos,
            "reports replace invalid UTF-8 names");
    const auto escaped = report_json(Document::from_text("ok", {}, "é\x01" "b"));
    require(escaped.find("é\\u0001b") != std::string::npos, "reports keep UTF-8 and escape control characters");

    const auto pair = Document::from_text("a b");
    require_throws<std::invalid_argument>([&] {
        (void)import_conllu(pair, "1\ta\ta\tX\t_\t_\t2\tdep\t_\tTokenRange=0:1\n"
                                  "2\tb\tb\tX\t_\t_\t1\tdep\t_\tTokenRange=2:3\n\n");
    }, "cyclic dependency heads are rejected");
}

void attribution() {
    const auto repeat = [](std::string_view sentence, int times) {
        std::string text;
        for (int index = 0; index < times; ++index) {
            text += sentence;
            text += ' ';
        }
        return text;
    };
    // Author A favours "le", "et", "donc"; author B favours "la", "mais", "car"; C is in between.
    const auto a = Document::from_text(repeat("Le chat et le chien dorment donc le soir et le matin.", 40));
    const auto b = Document::from_text(repeat("La pluie tombe mais la nuit est douce car la lune brille.", 40));
    const auto c = Document::from_text(repeat("Le vent souffle mais la mer reste calme et belle.", 40));
    const auto questioned = Document::from_text(repeat("Le train part et le quai se vide donc le bruit cesse.", 10));
    const std::array candidates{AttributionCandidate{"A", {&a}}, AttributionCandidate{"B", {&b}},
                                AttributionCandidate{"C", {&c}}};
    const auto result = attribute_author(questioned, candidates, 50);
    require(result.ranking.size() == 3 && result.ranking.front().label == "A" && result.ranking.front().delta,
            "the closest candidate uses the same frequent words");
    require(!result.features.empty() && result.questioned_words > 0, "attribution reports its features");
    require(std::ranges::any_of(result.warnings, [](const std::string& warning) {
        return warning.find("fewer than 1,000") != std::string::npos;
    }), "short questioned texts are flagged");
    const std::array one{AttributionCandidate{"A", {&a}}};
    require(attribute_author(questioned, one).ranking.empty(), "one candidate is not enough");
}

} // namespace

int main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    try {
        const TestDirectory directory;
        text_and_unicode(directory.path);
        quantitative();
        comparison();
        annotations_and_reports();
        models(directory.path);
        native_tools();
        audit_regressions();
        attribution();
#ifdef _WIN32
        if (argc == 2) {
            dll_tools(directory.path, argv[1]);
        }
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
