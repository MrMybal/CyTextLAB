#include "cytextlab/cytextlab.hpp"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        using namespace cytextlab;
        if (argc < 3) {
            std::cerr << "Usage: cytextlab-almanach-eval CACHE MANIFEST [--model almanach|detectrl-x]"
                         " [--chunk-long] [--download [CA_BUNDLE]]\n";
            return 2;
        }
        bool download = false;
        auto long_text = XlmrLongText::abstain;
        std::filesystem::path ca_bundle;
        std::string_view model_name = "almanach";
        for (int arg = 3; arg < argc; ++arg) {
            const std::string_view option = argv[arg];
            if (option == "--model" && arg + 1 < argc) {
                model_name = argv[++arg];
            } else if (option == "--chunk-long") {
                long_text = XlmrLongText::chunk;
            } else if (option == "--download" && !download) {
                download = true;
                if (arg + 1 < argc && !std::string_view(argv[arg + 1]).starts_with("--")) {
                    ca_bundle = argv[++arg];
                }
            } else {
                throw std::invalid_argument("Unknown or incomplete option: " + std::string(option));
            }
        }
        if (model_name != "almanach" && model_name != "detectrl-x") {
            throw std::invalid_argument("Unknown model: " + std::string(model_name));
        }
        const bool use_detectrl_x = model_name == "detectrl-x";
        const auto manifest_path = std::filesystem::path(argv[2]);
        std::ifstream manifest(manifest_path, std::ios::binary);
        if (!manifest) {
            throw std::runtime_error("Could not open corpus manifest");
        }
        const ModelStore store(argv[1]);
        if (download) {
#ifdef CYTEXTLAB_WITH_CURL
            const auto fetch = make_https_fetcher({ca_bundle});
            (void)store.install(use_detectrl_x ? detectrl_x_model() : almanach_xlmr_model(), fetch);
#else
            throw std::runtime_error("--download requires CYTEXTLAB_WITH_CURL=ON");
#endif
        }
        const auto detector = use_detectrl_x ? make_detectrl_x_detector(store, 50, 0.5, long_text)
                                            : make_almanach_xlmr_detector(store, 50, 0.5, long_text);
        std::cout.imbue(std::locale::classic());
        std::cout << std::setprecision(17) << "file\texpected\tpredicted\tscore\twords\treason\n";
        std::size_t count{};
        for (std::string line; std::getline(manifest, line);) {
            if (line.ends_with('\r')) {
                line.pop_back();
            }
            auto tab = line.find('\t');
            if (tab == std::string::npos || tab + 1 == line.size()) {
                throw std::runtime_error("Expected label and filename in the corpus manifest");
            }
            const auto expected = line.substr(0, tab);
            const auto file = line.substr(tab + 1);
            if (expected != "human" && expected != "chatgpt") {
                throw std::runtime_error("Unknown corpus label");
            }
            const auto document = Document::from_file(manifest_path.parent_path() / file, {"fr"});
            const auto assessment = detector->assess(document);
            const char* predicted = "indeterminate";
            if (assessment.signal != AiSignal::indeterminate) {
                predicted = assessment.signal == AiSignal::detected ? "chatgpt" : "human";
            }
            std::cout << file << '\t' << expected << '\t' << predicted << '\t';
            if (assessment.score) {
                std::cout << *assessment.score;
            }
            std::cout << '\t' << assessment.evaluated_words << '\t' << assessment.reason << '\n';
            ++count;
        }
        if (!manifest.eof() || !count) {
            throw std::runtime_error("Corpus manifest is empty or could not be read");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
