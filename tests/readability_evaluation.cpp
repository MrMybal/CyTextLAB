#include "cytextlab/cytextlab.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv) {
    try {
        using namespace cytextlab;
        if (argc != 3 && argc != 4) {
            std::cerr << "Usage: cytextlab-readability-eval PLUGIN_DIR PAIRS_TSV [TOOL_ID]\n";
            return 2;
        }

        ToolRegistry registry;
        for (const auto& plugin : registry.load_plugins(argv[1])) {
            if (plugin.status == PluginLoadStatus::failed) {
                std::cerr << plugin.path << ' ' << plugin.error << '\n';
            }
        }
        const auto tools = registry.tools();
        const std::string_view tool_id = argc == 4 ? argv[3] : "readability.fr";
        const auto tool = std::ranges::find(tools, tool_id, &ToolInfo::id);
        if (tool == tools.end()) {
            throw std::runtime_error("Could not load " + std::string(tool_id));
        }
        std::cerr << tool->plugin_id << ' ' << tool->plugin_version << ", ICU Unicode " << unicode_version() << '\n';

        const std::filesystem::path manifest_path(argv[2]);
        std::ifstream manifest(manifest_path);
        std::string line;
        if (!std::getline(manifest, line) || line != "pair_id\toriginal\tsimplified") {
            throw std::runtime_error("Expected a TSV manifest with pair_id, original and simplified columns");
        }
        const auto score = [&](std::string_view file) {
            const auto doc = Document::from_file(manifest_path.parent_path() / std::filesystem::u8path(file), {"fr"});
            return registry.run(tool->id, doc);
        };

        std::cout << "pair_id\toriginal_json\tsimplified_json\n";
        std::size_t count = 0;
        while (std::getline(manifest, line)) {
            const auto first = line.find('\t');
            const auto second = first == std::string::npos ? first : line.find('\t', first + 1);
            if (first == 0 || second == std::string::npos || second == first + 1 || second + 1 == line.size() ||
                line.find('\t', second + 1) != std::string::npos) {
                throw std::runtime_error("Invalid pair at manifest row " + std::to_string(count + 2));
            }
            const std::string_view row(line);
            const auto original = score(row.substr(first + 1, second - first - 1));
            const auto simplified = score(row.substr(second + 1));
            std::cout << row.substr(0, first) << '\t' << original << '\t' << simplified << '\n';
            ++count;
        }
        if (!manifest.eof() || !std::cout || !count) {
            throw std::runtime_error("Failed to complete the corpus evaluation");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
