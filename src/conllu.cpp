#include "cytextlab/text.hpp"

#include <array>
#include <charconv>
#include <limits>
#include <stdexcept>

namespace cytextlab {
namespace {

std::size_t number(std::string_view value) {
    if (value.empty()) {
        throw std::invalid_argument("Missing CoNLL-U number");
    }
    std::size_t result;
    const auto end = value.data() + value.size();
    const auto conversion = std::from_chars(value.data(), end, result);
    if (conversion.ptr != end || conversion.ec != std::errc{}) {
        throw std::invalid_argument("Invalid CoNLL-U number");
    }
    return result;
}

std::string_view take(std::string_view& input, char delimiter) {
    const auto end = input.find(delimiter);
    const auto part = input.substr(0, end);
    input.remove_prefix(end == std::string_view::npos ? input.size() : end + 1);
    return part;
}

bool continuation(char value) { return (static_cast<unsigned char>(value) & 0xc0U) == 0x80U; }

std::optional<Span> token_range(std::string_view misc) {
    while (!misc.empty()) {
        auto field = take(misc, '|');
        if (field.starts_with("TokenRange=")) {
            field.remove_prefix(11);
            const auto begin = number(take(field, ':'));
            return Span{begin, number(field)};
        }
    }
    return std::nullopt;
}

std::string optional_field(std::string_view value) {
    return value == "_" ? std::string{} : std::string(value);
}

} // namespace

LinguisticAnalysis import_conllu(const Document& document, std::string_view annotations, ConlluOffsets offsets) {
    LinguisticAnalysis result;
    const auto text = document.text();
    std::vector<std::size_t> positions;
    if (offsets == ConlluOffsets::code_points) {
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (!continuation(text[i])) {
                positions.push_back(i);
            }
        }
        positions.push_back(text.size());
    }
    const auto bytes = [&](Span span) -> Span {
        const auto size = positions.empty() ? text.size() : positions.size() - 1;
        if (span.begin >= span.end || span.end > size) {
            throw std::invalid_argument("CoNLL-U token range is outside the source text");
        }
        if (!positions.empty()) {
            return {positions[span.begin], positions[span.end]};
        }
        if (continuation(text[span.begin]) || (span.end < text.size() && continuation(text[span.end]))) {
            throw std::invalid_argument("CoNLL-U token range splits a UTF-8 character");
        }
        return span;
    };

    struct Compound {
        std::size_t last;
        Span span;
    };
    std::optional<Compound> compound;
    std::size_t sentence_start{};
    const auto finish_sentence = [&] {
        if (compound) {
            throw std::invalid_argument("CoNLL-U multiword token has missing rows");
        }
        for (auto index = sentence_start; index < result.tokens.size(); ++index) {
            const auto head = result.tokens[index].head;
            if (head && (*head >= result.tokens.size() || *head == index)) {
                throw std::invalid_argument("Invalid CoNLL-U dependency head");
            }
        }
        // Every head chain must reach the root: a cycle never does within the sentence length.
        const auto count = result.tokens.size() - sentence_start;
        for (auto index = sentence_start; index < result.tokens.size(); ++index) {
            auto current = result.tokens[index].head;
            std::size_t steps = 0;
            while (current) {
                if (++steps > count) {
                    throw std::invalid_argument("CoNLL-U dependency heads form a cycle");
                }
                current = result.tokens[*current].head;
            }
        }
        sentence_start = result.tokens.size();
    };
    while (!annotations.empty()) {
        auto line = take(annotations, '\n');
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            finish_sentence();
            continue;
        }
        if (line.starts_with('#')) {
            continue;
        }
        std::array<std::string_view, 10> fields;
        for (auto& field : fields) {
            field = take(line, '\t');
            if (field.empty()) {
                throw std::invalid_argument("CoNLL-U rows require 10 populated fields");
            }
        }
        if (!line.empty()) {
            throw std::invalid_argument("CoNLL-U rows require exactly 10 fields");
        }
        if (fields[0].find('.') != std::string_view::npos) {
            continue;
        }
        const auto expected_id = result.tokens.size() - sentence_start + 1;
        const auto range = token_range(fields[9]);
        auto id_field = fields[0];
        if (id_field.find('-') != std::string_view::npos) {
            const auto first = number(take(id_field, '-'));
            const auto last = number(id_field);
            if (compound || first != expected_id || last <= first || !range) {
                throw std::invalid_argument("Invalid CoNLL-U multiword token range");
            }
            compound = Compound{last, bytes(*range)};
            continue;
        }
        if (number(id_field) != expected_id || (!range && !compound)) {
            throw std::invalid_argument("Unexpected CoNLL-U word ID or missing TokenRange");
        }
        const auto span = range ? bytes(*range) : compound->span;
        std::optional<std::size_t> head;
        if (fields[6] != "_") {
            if (const auto id = number(fields[6]); id) {
                if (id - 1 > std::numeric_limits<std::size_t>::max() - sentence_start) {
                    throw std::invalid_argument("CoNLL-U dependency head is out of range");
                }
                head = sentence_start + id - 1;
            }
        }
        result.tokens.push_back({span, optional_field(fields[2]), optional_field(fields[3]), optional_field(fields[7]), head});
        if (compound && expected_id == compound->last) {
            compound.reset();
        }
    }
    finish_sentence();
    return result;
}

} // namespace cytextlab
