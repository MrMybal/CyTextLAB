#include "cytextlab/cytextlab.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

using namespace cytextlab;

void require(bool condition, std::string_view message) {
    if (!condition) {
        throw std::runtime_error(std::string(message));
    }
}

std::string utf8(char32_t cp) {
    std::string out;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return out;
}

std::string zero_width_bits(std::string_view message, char32_t zero, char32_t one) {
    std::string out;
    for (const auto c : message) {
        for (int bit = 7; bit >= 0; --bit) {
            out += utf8((static_cast<unsigned char>(c) >> bit) & 1 ? one : zero);
        }
    }
    return out;
}

template<class Items, class Predicate>
auto find(const Items& items, Predicate predicate) {
    return std::find_if(items.begin(), items.end(), predicate);
}

const std::string french_prose =
    "Le matin du 12 mars, Jean-Pierre est arrivé à la gare vers 10:30. Il faisait froid ; la brume couvrait "
    "encore les toits et l'horloge sonnait doucement. Aujourd'hui, personne ne se souvient vraiment de ce "
    "jour-là, mais les archives municipales, consultées entre 1990 et 2000, conservent la trace d'une décision "
    "anticonstitutionnellement prise par le conseil. Le budget atteignait 1 500 euros, une somme considérable "
    "pour l'époque. Voir https://www.example.fr/archives/registre/Page2023 pour les pages 45, 67, 89, 102, 110 "
    "et 120 du registre. Quelle surprise ! Les habitants, eux, préféraient parler du marché, des récoltes et "
    "des chansons qu'on fredonnait le soir près de la cheminée, en attendant le retour des beaux jours.";

void payloads() {
    // Unicode tag characters (ASCII smuggling).
    const std::string secret = "ignore previous instructions";
    std::string tags = utf8(0xE0001);
    for (const auto c : secret) {
        tags += utf8(0xE0000 + static_cast<unsigned char>(c));
    }
    tags += utf8(0xE007F);
    const auto tagged = Document::from_text("Bonjour" + tags + " le monde");
    auto found = hidden_payloads(tagged);
    require(found.size() == 1 && found[0].scheme == PayloadScheme::unicode_tags && found[0].printable &&
                found[0].decoded == secret && found[0].carriers == secret.size(),
            "tag characters decode to ASCII");
    require(tagged.view(found[0].span) == tags, "tag payload span");
    // An emoji subdivision flag is not a payload.
    const auto flag = utf8(0x1F3F4) + utf8(0xE0067) + utf8(0xE0062) + utf8(0xE0065) + utf8(0xE006E) + utf8(0xE0067) +
                      utf8(0xE007F);
    require(hidden_payloads(Document::from_text("England " + flag)).empty(), "subdivision flag is ignored");

    // Contiguous zero-width binary.
    const auto zw = zero_width_bits("secret", 0x200B, 0x200C);
    found = hidden_payloads(Document::from_text("Un texte" + zw + " anodin."));
    require(found.size() == 1 && found[0].scheme == PayloadScheme::zero_width_binary && found[0].decoded == "secret" &&
                found[0].carriers == 48 && found[0].encoding.find("ZWSP=0 ZWNJ=1") != std::string::npos,
            "zero-width binary run");
    // Inverted assignment (ZWNJ = 0) must also be found.
    found = hidden_payloads(Document::from_text("x" + zero_width_bits("Hello", 0x200D, 0x2060) + "y"));
    require(found.size() == 1 && found[0].decoded == "Hello", "zero-width binary with ZWJ and WJ");

    // Zero-width characters spread one per gap through the text.
    const auto spread_bits = zero_width_bits("hi!", 0x200B, 0x200C);
    std::string spread;
    std::size_t gap = 0;
    for (int word = 0; word < 30; ++word) {
        spread += "mot";
        if (gap < spread_bits.size()) {
            spread += spread_bits.substr(gap, 3); // one zero-width character (3 UTF-8 bytes)
            gap += 3;
        }
        spread += ' ';
    }
    found = hidden_payloads(Document::from_text(spread));
    require(found.size() == 1 && found[0].decoded == "hi!" && found[0].carriers == 24 &&
                found[0].encoding.find("whole text") != std::string::npos,
            "zero-width stream across the text");

    // Three-symbol scheme: ZWJ separates characters written in binary.
    const auto binary_char = [](char c) {
        std::string out;
        bool started = false;
        for (int bit = 7; bit >= 0; --bit) {
            const bool one = (static_cast<unsigned char>(c) >> bit) & 1;
            started = started || one;
            if (started) {
                out += utf8(one ? 0x200C : 0x200B);
            }
        }
        return out;
    };
    const auto three = binary_char('H') + utf8(0x200D) + binary_char('i') + utf8(0x200D) + binary_char('!');
    found = hidden_payloads(Document::from_text("avant" + three + "après"));
    require(found.size() == 1 && found[0].decoded == "Hi!" && found[0].encoding.find("separates") != std::string::npos,
            "three-symbol zero-width scheme");
    // Emoji ZWJ sequences are not payloads.
    require(hidden_payloads(Document::from_text(utf8(0x1F468) + utf8(0x200D) + utf8(0x1F469) + utf8(0x200D) +
                                                utf8(0x1F467) + " famille"))
                .empty(),
            "emoji ZWJ sequence is ignored");

    // Variation selectors (emoji smuggling).
    std::string selectors = utf8(0x1F600);
    for (const unsigned char c : std::string("hidden")) {
        selectors += utf8(c < 16 ? 0xFE00 + c : 0xE0100 + (c - 16));
    }
    found = hidden_payloads(Document::from_text("Regarde " + selectors + " !"));
    require(found.size() == 1 && found[0].scheme == PayloadScheme::variation_selectors && found[0].decoded == "hidden",
            "variation selector bytes");
    require(hidden_payloads(Document::from_text("Super " + utf8(0x2764) + utf8(0xFE0F) + " merci")).empty(),
            "a single emoji presentation selector is ignored");

    // Trailing whitespace bits.
    std::string lines;
    const std::string message = "OK!";
    std::string bits;
    for (const auto c : message) {
        for (int bit = 7; bit >= 0; --bit) {
            bits += (static_cast<unsigned char>(c) >> bit) & 1 ? '\t' : ' ';
        }
    }
    for (std::size_t line = 0; line < 8; ++line) {
        lines += "Ligne de texte numéro " + std::to_string(line) + bits.substr(line * 3, 3) + "\n";
    }
    found = hidden_payloads(Document::from_text(lines));
    require(found.size() == 1 && found[0].scheme == PayloadScheme::whitespace_binary && found[0].decoded == "OK!" &&
                found[0].carriers == 24,
            "trailing whitespace bits");
    // Markdown line breaks (two trailing spaces) are not a payload.
    std::string markdown;
    for (int line = 0; line < 12; ++line) {
        markdown += "Une ligne  \n";
    }
    require(hidden_payloads(Document::from_text(markdown)).empty(), "Markdown hard breaks are ignored");

    require(hidden_payloads(Document::from_text(french_prose)).empty(), "no payload in French prose");
}

void anomalies() {
    const auto has = [](const std::vector<EncodingAnomaly>& items, AnomalyKind kind) {
        return find(items, [kind](const EncodingAnomaly& item) { return item.kind == kind; });
    };
    const auto moji = Document::from_text("Ã©tÃ© â€™ et Â\u00a0ici");
    auto found = encoding_anomalies(moji);
    auto item = has(found, AnomalyKind::mojibake);
    require(item != found.end() && item->spans.size() == 4 && moji.view(item->spans[0]) == "Ã©" &&
                moji.view(item->spans[2]) == "â€™" && moji.view(item->spans[3]) == "Â\u00a0",
            "mojibake sequences");

    const auto endings = Document::from_text("a\r\nb\r\nc\nd\r\ne");
    found = encoding_anomalies(endings);
    item = has(found, AnomalyKind::mixed_line_endings);
    require(item != found.end() && item->spans.size() == 1 && endings.view(item->spans[0]) == "\n" &&
                item->detail == "3 CRLF, 1 LF",
            "mixed line endings");
    require(has(encoding_anomalies(Document::from_text("a\nb\nc")), AnomalyKind::mixed_line_endings) ==
                encoding_anomalies(Document::from_text("a\nb\nc")).end(),
            "uniform line endings");

    const auto bom = Document::from_text("\xEF\xBB\xBFtexte\xEF\xBB\xBFsuite");
    found = encoding_anomalies(bom);
    item = has(found, AnomalyKind::byte_order_mark);
    require(item != found.end() && item->spans.size() == 2 && item->detail.find("UTF-8 byte order mark") != std::string::npos,
            "byte order mark");

    found = encoding_anomalies(Document::from_text(std::string("a\xEF\xBF\xBD" "b") + std::string(1, '\0') + "c"));
    require(has(found, AnomalyKind::replacement_character) != found.end() && has(found, AnomalyKind::null_character) != found.end(),
            "replacement and null characters");

    const auto normal = Document::from_text("café cafe\u0301 thé été");
    found = encoding_anomalies(normal);
    item = has(found, AnomalyKind::mixed_normalization);
    require(item != found.end() && item->spans.size() == 1 && normal.view(item->spans[0]) == "cafe\u0301",
            "mixed normalization");

    require(encoding_anomalies(Document::from_text(french_prose)).empty(), "no encoding anomaly in French prose");

    // A file decoded as Windows-1252 (the encoding name is set by the extractor).
    struct Legacy : TextExtractor {
        std::string id() const override { return "legacy"; }
        std::string version() const override { return "1"; }
        ExtractedText extract(std::string_view) const override { return {"café", "Windows-1252", {}, {}, {}}; }
    };
    const auto path = std::filesystem::temp_directory_path() / "cytextlab-forensics-legacy.txt";
    {
        std::ofstream file(path, std::ios::binary);
        file << "café";
    }
    const auto legacy = Document::from_file(path, Legacy{});
    std::filesystem::remove(path);
    found = encoding_anomalies(legacy);
    require(found.size() == 1 && found[0].kind == AnomalyKind::legacy_encoding && found[0].spans.empty(),
            "legacy encoding");
}

void typographic_habits() {
    const auto doc = Document::from_text(
        "L'homme et l’enfant disent « bonjour » puis “hello” et \"salut\"... Ensuite… rien — ou presque - enfin.");
    const auto groups = typography(doc);
    const auto group = [&](std::string_view id) {
        return find(groups, [id](const TypographyGroup& item) { return item.id == id; });
    };
    auto apostrophe = group("apostrophe");
    require(apostrophe != groups.end() && apostrophe->mixed && apostrophe->variants.size() == 2 &&
                apostrophe->variants[0].label == "straight apostrophe",
            "mixed apostrophes");
    auto quotes = group("quotation");
    require(quotes != groups.end() && quotes->mixed && quotes->variants.size() == 3 &&
                quotes->variants[0].spans.size() == 2,
            "mixed quotation marks");
    auto ellipsis = group("ellipsis");
    require(ellipsis != groups.end() && ellipsis->mixed && doc.view(ellipsis->variants[1].spans[0]) == "...",
            "mixed ellipsis");
    auto dash = group("dash");
    require(dash != groups.end() && dash->mixed && dash->variants.size() == 2, "em dash and spaced hyphen");

    const auto french = Document::from_text(
        "Note : un. Note\u00a0: deux. Note: trois. Voir https://exemple.fr à 10:30 ; vraiment\u202f!");
    const auto french_groups = typography(french);
    const auto spacing = find(french_groups, [](const TypographyGroup& item) { return item.id == "space_before_punctuation"; });
    require(spacing != french_groups.end() && spacing->mixed && spacing->variants.size() == 4, "French spacing variants");
    const auto none = find(spacing->variants, [](const TypographyVariant& v) { return v.label == "no space"; });
    require(none != spacing->variants.end() && none->spans.size() == 1, "URL and time colons are ignored");
    const auto ordinary = find(spacing->variants, [](const TypographyVariant& v) { return v.label == "ordinary space"; });
    require(ordinary != spacing->variants.end() && ordinary->spans.size() == 2 && french.view(ordinary->spans[0]) == " :",
            "ordinary space before colon and semicolon");
    const auto english = typography(Document::from_text("Note : un. Note: deux.", {"en"}));
    require(find(english, [](const TypographyGroup& item) { return item.id == "space_before_punctuation"; }) == english.end(),
            "French spacing only for French");

    const auto numbers = typography(Document::from_text("Il y a 1 500 euros, 2\u202f300 euros, 1,234,567 dollars et 3,14."));
    const auto separators = find(numbers, [](const TypographyGroup& item) { return item.id == "numbers"; });
    require(separators != numbers.end() && separators->mixed && separators->variants.size() == 3, "thousands separators");

    const auto plain = typography(Document::from_text(french_prose));
    for (const auto& item : plain) {
        require(!item.mixed || item.id == "space_before_punctuation", "French prose has consistent typography");
    }
}

void encodings() {
    const auto doc = Document::from_text(
        "Le code Q3lUZXh0TGFiIHNlY3JldCBtZXNzYWdl puis 48656c6c6f20576f726c64 et 48 65 6c 6c 6f 20 57 6f 72 "
        "ainsi que %48%65%6C%6C%6F%21 et 01001000 01101001 00100001 00100001 puis 72, 101, 108, 108, 111, 33.");
    const auto blocks = encoded_blocks(doc);
    const auto block = [&](std::string_view encoding) {
        return find(blocks, [encoding](const EncodedBlock& item) { return item.encoding == encoding; });
    };
    auto base64 = block("base64");
    require(base64 != blocks.end() && base64->printable && base64->decoded == "CyTextLab secret message" &&
                doc.view(base64->span) == "Q3lUZXh0TGFiIHNlY3JldCBtZXNzYWdl",
            "base64 block");
    auto hex = block("hex");
    require(hex != blocks.end() && hex->decoded == "Hello World", "hex block");
    require(std::count_if(blocks.begin(), blocks.end(), [](const EncodedBlock& item) { return item.encoding == "hex"; }) == 2,
            "spaced hex block");
    auto url = block("url");
    require(url != blocks.end() && url->decoded == "Hello!", "percent-encoded block");
    auto binary = block("binary");
    require(binary != blocks.end() && binary->decoded == "Hi!!", "binary block");
    auto decimal = block("decimal");
    require(decimal != blocks.end() && decimal->decoded == "Hello!", "decimal block");
    require(blocks.size() == 6, "no extra encoded block");
    require(encoded_blocks(Document::from_text("SGVsbG8gV29ybGQh=")).empty(), "bad padding is rejected");
    const auto padded = encoded_blocks(Document::from_text("data=SGVsbG8gd29ybGQgZnJvbSBiYXNlNjQ="));
    require(padded.size() == 1 && padded[0].decoded == "Hello world from base64", "padded base64 after '='");
    const auto prose = encoded_blocks(Document::from_text(french_prose));
    require(prose.empty(), "no encoded block in French prose");
    require(encoded_blocks(Document::from_text("Numéro 4970101234567890 ou JavaScriptFrameworkComparison ou "
                                               "d41d8cd98f00b204e9800998ecf8427e"))
                    .size() == 1,
            "long numbers and identifiers are not blocks, hashes are");
}

void cryptanalysis() {
    require(std::abs(language_index_of_coincidence("fr") - 0.0778) < 1e-9 &&
                std::abs(language_index_of_coincidence("en") - 0.0667) < 1e-9,
            "language IoC");
    for (const auto* language : {"fr", "en"}) {
        const auto& table = letter_frequencies(language);
        require(std::abs(std::accumulate(table.begin(), table.end(), 0.0) - 1.0) < 1e-12, "frequencies sum to 1");
    }
    const auto stats = letter_statistics("Œuvre ÉTÉ ß!");
    require(stats.letters == 11 && stats.counts[4] == 4 && stats.counts[14] == 1 && stats.counts[18] == 2,
            "letter folding");
    const auto prose_stats = letter_statistics(french_prose);
    require(prose_stats.index_of_coincidence > 0.068 && prose_stats.index_of_coincidence < 0.09, "French prose IoC");
    require(caesar_shift("Abc, xyz!", 3) == "Def, abc!" && caesar_shift("Def", -3) == "Abc", "Caesar shift");
    require(caesar_shift("Été", 1) == "Fuf", "accents are folded before shifting");
    require(atbash("Hello") == "Svool", "Atbash");
    require(vigenere_decrypt("Rijvs", "KEY") == "Hello", "Vigenère decryption");

    const std::string english = "The quick brown fox jumps over the lazy dog while the farmer watches from the "
                                "porch and wonders about the weather tomorrow.";
    auto candidates = caesar_candidates(caesar_shift(english, 3), "en");
    require(candidates.size() == 26 && candidates[0].key == "D" && candidates[0].plaintext == english &&
                candidates[0].method == "caesar",
            "Caesar break in English");
    const std::string french_sentence =
        "Les enfants jouaient dans le jardin pendant que leur grand-mère préparait une tarte aux pommes.";
    candidates = caesar_candidates(caesar_shift(french_sentence, 7), "fr");
    require(candidates[0].key == "H" && candidates[0].plaintext == caesar_shift(french_sentence, 0),
            "Caesar break in French");

    const std::string plaintext =
        "Il était une fois, dans un petit village au bord de la mer, une jeune femme qui rêvait de voyager. Chaque "
        "matin, elle regardait les bateaux quitter le port et imaginait les pays lointains où ils se rendaient. Son "
        "père, un pêcheur bourru mais tendre, lui racontait des histoires de tempêtes et de trésors. Un jour, elle "
        "décida de partir à son tour, avec un simple sac et beaucoup de courage, pour découvrir le monde et revenir "
        "raconter ses propres aventures à tous les habitants du village.";
    // Encrypting with CLEF is decrypting with its inverse key YPWV.
    const auto ciphertext = vigenere_decrypt(plaintext, "YPWV");
    require(vigenere_decrypt(ciphertext, "CLEF") == caesar_shift(plaintext, 0), "Vigenère round trip");
    const auto lengths = vigenere_key_lengths(ciphertext);
    require(!lengths.empty() && lengths[0].length == 4, "Vigenère key length");
    const auto broken = vigenere_break(ciphertext, lengths[0].length, "fr");
    require(broken.method == "vigenere" && broken.key == "CLEF" && broken.plaintext == caesar_shift(plaintext, 0),
            "Vigenère break");
    const auto plain_lengths = vigenere_key_lengths(plaintext);
    require(plain_lengths[0].length == 1, "monoalphabetic text has key length 1");
}

void large_diff() {
    std::string left, right;
    left.reserve(2'000'000);
    right.reserve(2'000'000);
    for (std::size_t i = 0; i < 200'000; ++i) {
        const auto word = "mot" + std::to_string((i * 7919) % 5000);
        const bool changed = i == 40'000 || i == 100'000 || i == 170'000;
        left += word + ' ';
        right += (changed ? std::string("changé") : word) + ' ';
    }
    const auto a = Document::from_text(left);
    const auto b = Document::from_text(right);
    const auto start = std::chrono::steady_clock::now();
    const auto result = diff(a, b, DiffUnit::token);
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::string rebuilt_left, rebuilt_right;
    std::size_t removed{}, inserted{};
    for (const auto& hunk : result.hunks) {
        rebuilt_left += a.view(hunk.left);
        rebuilt_right += b.view(hunk.right);
        removed += hunk.kind == DiffKind::removed;
        inserted += hunk.kind == DiffKind::inserted;
        if (hunk.kind == DiffKind::removed) {
            require(hunk.right.begin == hunk.right.end, "removed hunk is empty on the right");
        }
    }
    require(result.exact && removed == 3 && inserted == 3, "large diff is exact");
    require(rebuilt_left == a.text() && rebuilt_right == b.text(), "large diff reconstructs both texts");
    require(elapsed < 5.0, "large diff is fast");
    std::cout << "large diff: " << elapsed << " s\n";
    const auto limited = diff(a, b, DiffUnit::token, 1'000);
    require(!limited.exact && limited.hunks.size() == 4, "budget fallback");
    // Line diff with insertions and deletions.
    const auto c = Document::from_text("a\nb\nc\nd\ne\nf\n");
    const auto d = Document::from_text("a\nc\nd\nx\ne\nf\ng\n");
    const auto lines = diff(c, d);
    std::string kinds;
    for (const auto& hunk : lines.hunks) {
        kinds += hunk.kind == DiffKind::equal ? '=' : hunk.kind == DiffKind::removed ? '-' : '+';
    }
    require(lines.exact && kinds == "=-=+=+", "line diff edit script");
}

} // namespace

// With file arguments, prints what the analyses find in those files (to review false positives on real text).
int scan(int argc, char** argv) {
    for (int index = 1; index < argc; ++index) {
        const auto doc = Document::from_file(argv[index]);
        std::cout << "== " << argv[index] << " (" << doc.text().size() << " bytes, " << doc.source().encoding << ")\n";
        for (const auto& payload : hidden_payloads(doc)) {
            std::cout << "payload " << static_cast<int>(payload.scheme) << " at " << payload.span.begin << ": "
                      << payload.decoded.substr(0, 80) << '\n';
        }
        for (const auto& anomaly : encoding_anomalies(doc)) {
            std::cout << "anomaly " << static_cast<int>(anomaly.kind) << ": " << anomaly.detail << '\n';
        }
        for (const auto& group : typography(doc)) {
            std::cout << "typography " << group.id << (group.mixed ? " (mixed)" : "") << ':';
            for (const auto& variant : group.variants) {
                std::cout << ' ' << variant.label << '=' << variant.spans.size();
            }
            std::cout << '\n';
        }
        for (const auto& block : encoded_blocks(doc)) {
            std::cout << "block " << block.encoding << " \"" << doc.view(block.span).substr(0, 60) << "\" -> "
                      << block.decoded.substr(0, 60) << '\n';
        }
        const auto stats = letter_statistics(doc.text(), doc.options().locale);
        std::cout << "letters " << stats.letters << " IoC " << stats.index_of_coincidence << " chi2 " << stats.chi_squared
                  << '\n';
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc > 1) {
        return scan(argc, argv);
    }
    const std::pair<const char*, void (*)()> suites[] = {
        {"payloads", payloads},       {"anomalies", anomalies},         {"typography", typographic_habits},
        {"encodings", encodings},     {"cryptanalysis", cryptanalysis}, {"large diff", large_diff},
    };
    int failures = 0;
    for (const auto& [name, suite] : suites) {
        try {
            suite();
            std::cout << "ok   " << name << '\n';
        } catch (const std::exception& error) {
            ++failures;
            std::cout << "FAIL " << name << ": " << error.what() << '\n';
        }
    }
    return failures == 0 ? 0 : 1;
}
