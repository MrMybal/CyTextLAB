#include "cytextlab/cytextlab.hpp"

#include <charconv>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

double number_field(std::string_view json, std::string_view field) {
    const auto key = '"' + std::string(field) + "\":";
    const auto offset = json.find(key);
    require(offset != std::string_view::npos, "Missing numeric field in " + std::string(json));
    const auto* end = json.data() + json.size();
    double value{};
    const auto parsed = std::from_chars(json.data() + offset + key.size(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr != end && (*parsed.ptr == ',' || *parsed.ptr == '}'),
            "Invalid numeric field in " + std::string(json));
    return value;
}

struct TextPair {
    std::string_view topic;
    std::string_view simple;
    std::string_view complex;
};

constexpr TextPair pairs[] = {
    {"cat", "Le chat dort sur le lit. Il se lève quand il a faim. Il va vers son bol.",
     "Lorsque la sensation de faim interrompt son sommeil, le chat quitte progressivement le lieu où il "
     "s’était installé afin de rejoindre son espace d’alimentation, dont la proximité lui permet d’obtenir "
     "rapidement sa nourriture."},
    {"municipal application", "Pour demander une carte, remplis le formulaire. Ajoute une photo. Donne le tout à la mairie.",
     "La délivrance d’une nouvelle carte est subordonnée à la transmission, auprès de l’administration "
     "municipale, d’un formulaire dûment renseigné et accompagné d’une photographie conforme aux exigences "
     "réglementaires."},
    {"document archive", "Garde le texte de départ. Fais une copie pour y travailler. Note ce que tu as changé.",
     "Afin de garantir la traçabilité des interventions, il convient de préserver le document initial dans son "
     "intégralité, de procéder aux modifications sur une copie distincte et de consigner systématiquement "
     "les opérations effectuées."},
};

} // namespace

int main() {
    try {
        using namespace cytextlab;
        ToolRegistry registry;
        const auto modules = registry.load_plugins(std::filesystem::current_path());
        const auto tools = registry.tools();
        require(modules.size() >= 1 && tools.size() >= 1, "Readability DLL did not load");
        const auto analyze = [&](std::string_view text, std::string locale = "fr", std::string_view tool = "readability.fr") {
            return registry.run(tool, Document::from_text(std::string(text), {std::move(locale)}));
        };
        constexpr std::string_view conquet_tool = "readability.fr.gunning_conquet";
        constexpr std::string_view lix_tool = "readability.fr.lix";

        const auto known = analyze("Un chat. Deux chiens.");
        require(number_field(known, "words") == 4 && number_field(known, "sentences") == 2 &&
                number_field(known, "estimated_syllables") == 4, "Incorrect counts for the monosyllabic reference");
        require(std::abs(number_field(known, "score") - 131.37) < 1e-6, "Incorrect Kandel–Moles score");
        const auto conquet_known = analyze("Un animal. Une révolution.", "fr", conquet_tool);
        require(number_field(conquet_known, "words") == 4 && number_field(conquet_known, "sentences") == 2 &&
                number_field(conquet_known, "words_over_three_syllables") == 1 &&
                number_field(conquet_known, "percent_words_over_three_syllables") == 25,
                "Only words above three syllables count towards Gunning–Conquet");
        require(std::abs(number_field(conquet_known, "score") - 10.8) < 1e-6, "Incorrect Gunning–Conquet score");
        const auto lix_known = analyze("D’école. Étoilée !", "fr-CA", lix_tool);
        require(number_field(lix_known, "words") == 2 && number_field(lix_known, "sentences") == 2 &&
                number_field(lix_known, "words_over_six_letters") == 1 &&
                number_field(lix_known, "percent_words_over_six_letters") == 50 && number_field(lix_known, "score") == 51,
                "LIX must count letters rather than bytes or punctuation");
        require(lix_known == analyze("D'e\u0301cole. E\u0301toile\u0301e !", "fr_CA", lix_tool),
                "LIX must count decomposed accent variants identically");
        const auto accents = analyze("Qu’il fasse beau. Il aime Noël.", "fr-CA");
        require(number_field(accents, "estimated_syllables") == 7, "Incorrect elision or diaeresis handling");
        require(accents == analyze("Qu'il fasse beau. Il aime Noe\u0308l.", "fr_CA"), "Unicode variants differ");
        for (const auto text : {"", "\n !? ", "2024. 123 !"}) {
            const auto unreadable = analyze(text);
            require(unreadable.find("\"reason\":\"no_words\"") != std::string::npos &&
                    unreadable.find("\"score\":null") != std::string::npos, "Empty inputs must have no score");
        }
        require(analyze("It is raining.", "en-US").find("\"reason\":\"unsupported_locale\"") != std::string::npos,
                "Readability should reject non-French locales");
        require(analyze("2024. !", "fr-CA", conquet_tool).find("\"score\":null,\"reason\":\"no_words\"") != std::string::npos &&
                analyze("It is raining.", "en-US", conquet_tool).find("\"reason\":\"unsupported_locale\"") != std::string::npos,
                "Gunning–Conquet should abstain for numeric input and unsupported locales");
        require(analyze("2024. !", "fr-CA", lix_tool).find("\"score\":null,\"reason\":\"no_words\"") != std::string::npos &&
                analyze("It is raining.", "en-US", lix_tool).find("\"reason\":\"unsupported_locale\"") != std::string::npos,
                "LIX should abstain for numeric input and unsupported locales");

        for (const auto& pair : pairs) {
            const auto simple = analyze(pair.simple);
            const auto complex = analyze(pair.complex);
            require(number_field(simple, "score") > number_field(complex, "score"),
                    "The simple text must score higher for " + std::string(pair.topic));
            const auto simple_conquet = analyze(pair.simple, "fr", conquet_tool);
            const auto complex_conquet = analyze(pair.complex, "fr", conquet_tool);
            require(number_field(simple_conquet, "score") < number_field(complex_conquet, "score"),
                    "The simple text must score lower on Gunning–Conquet for " + std::string(pair.topic));
            const auto simple_lix = analyze(pair.simple, "fr", lix_tool);
            const auto complex_lix = analyze(pair.complex, "fr", lix_tool);
            require(number_field(simple_lix, "score") < number_field(complex_lix, "score"),
                    "The simple text must score lower on LIX for " + std::string(pair.topic));
            std::cout << pair.topic << " simple " << simple << '\n' << pair.topic << " complex " << complex << '\n';
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
