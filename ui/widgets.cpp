#include "internal.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>

namespace cytextlab::ui::detail {
namespace {

void layout(TextViewState& state, std::string_view text, ImFont* font, float size, float width) {
    state.rows.clear();
    state.data = text.data();
    state.size = text.size();
    state.width = width;
    state.font_size = size;
    const char* data = text.data();
    std::size_t line = 1;
    std::size_t position = 0;
    for (;;) {
        auto eol = text.find('\n', position);
        if (eol == std::string_view::npos) {
            eol = text.size();
        }
        auto content_end = eol;
        if (content_end > position && text[content_end - 1] == '\r') {
            --content_end;
        }
        const char* begin = data + position;
        const char* end = data + content_end;
        if (begin == end) {
            state.rows.push_back({position, position, line, true});
        }
        bool first = true;
        while (begin < end) {
            const char* wrap = font->CalcWordWrapPosition(size, begin, end, width);
            if (wrap <= begin) {
                unsigned int character{};
                wrap = begin + std::max(1, ImTextCharFromUtf8(&character, begin, end));
            }
            state.rows.push_back({static_cast<std::size_t>(begin - data), static_cast<std::size_t>(wrap - data), line, first});
            first = false;
            begin = wrap;
            while (begin < end && (*begin == ' ' || *begin == '\t')) {
                ++begin;
            }
        }
        if (eol >= text.size()) {
            break;
        }
        position = eol + 1;
        ++line;
    }
}

std::size_t hit_test(std::string_view text, const TextRow& row, ImFont* font, float size, float x) {
    const char* cursor = text.data() + row.begin;
    const char* end = text.data() + row.end;
    float advance = 0.0f;
    while (cursor < end) {
        unsigned int character{};
        const int length = std::max(1, ImTextCharFromUtf8(&character, cursor, end));
        const float width = font->CalcTextSizeA(size, FLT_MAX, 0.0f, cursor, cursor + length).x;
        if (advance + width * 0.5f > x) {
            break;
        }
        advance += width;
        cursor += length;
    }
    return static_cast<std::size_t>(cursor - text.data());
}

bool overlaps(Span span, const TextRow& row) {
    if (row.begin == row.end) {
        return span.begin <= row.begin && span.end > row.begin;
    }
    return span.begin < row.end && span.end > row.begin;
}

} // namespace

TextViewResult text_view(const char* id, TextViewState& state, std::string_view text, std::span<const TextMark> marks,
                         ImVec2 size) {
    const auto& p = cyui::palette();
    TextViewResult result;
    const cyui::ScopedColor ground(ImGuiCol_ChildBg, p.bg0);
    const cyui::ScopedVar padding(ImGuiStyleVar_WindowPadding, cyui::dp(8.0f, 6.0f));
    const bool shown = ImGui::BeginChild(id, size, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoNavInputs);
    if (!shown) {
        ImGui::EndChild();
        return result;
    }
    {
    const std::unique_ptr<cyui::ScopedFont> mono = state.mono ? std::make_unique<cyui::ScopedFont>(cyui::monoFont()) : nullptr;
    ImFont* font = ImGui::GetFont();
    const float font_size = ImGui::GetFontSize();
    const float row_height = ImGui::GetTextLineHeight() + cyui::dp(3.0f);

    std::size_t last_line = 1;
    if (!state.rows.empty()) {
        last_line = state.rows.back().line;
    }
    char digits[32];
    std::snprintf(digits, sizeof(digits), "%zu", std::max<std::size_t>(last_line, 100));
    const float gutter = ImGui::CalcTextSize(digits).x + cyui::dp(14.0f);
    const float width = std::max(cyui::dp(60.0f), ImGui::GetContentRegionAvail().x - gutter - cyui::dp(4.0f));
    if (state.data != text.data() || state.size != text.size() || state.font_size != font_size ||
        std::abs(state.width - width) > 0.5f) {
        layout(state, text, font, font_size, width);
    }
    const auto& rows = state.rows;

    if (state.reveal && state.selection && !rows.empty()) {
        const auto target = state.selection->begin;
        const auto found = std::upper_bound(rows.begin(), rows.end(), target,
                                            [](std::size_t value, const TextRow& row) { return value < row.begin; });
        const auto index = static_cast<float>(std::max<std::ptrdiff_t>(0, std::distance(rows.begin(), found) - 1));
        ImGui::SetScrollY(std::max(0.0f, index * row_height - ImGui::GetWindowHeight() * 0.33f));
        state.reveal = false;
    }

    std::size_t longest_mark{};
    for (const auto& mark : marks) {
        longest_mark = std::max(longest_mark, mark.span.end - mark.span.begin);
    }

    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetMousePos();
    const bool hovered_window = ImGui::IsWindowHovered();
    std::optional<std::size_t> hovered_offset;
    const cyui::ScopedVar spacing(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows.size()), row_height);
    while (clipper.Step()) {
        for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index) {
            const auto& row = rows[static_cast<std::size_t>(index)];
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const float text_x = origin.x + gutter;
            const char* row_begin = text.data() + row.begin;
            const auto x_at = [&](std::size_t offset) {
                return text_x + font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, row_begin, text.data() + offset).x;
            };
            const auto paint = [&](Span span, ImU32 fill, ImU32 edge, bool underline) {
                if (!overlaps(span, row)) {
                    return;
                }
                const auto begin = std::clamp(span.begin, row.begin, row.end);
                const auto end = std::clamp(span.end, row.begin, row.end);
                float x0 = x_at(begin);
                float x1 = x_at(end);
                if (x1 - x0 < cyui::dp(4.0f)) {
                    x0 -= cyui::dp(1.0f);
                    x1 = x0 + cyui::dp(4.0f);
                }
                const ImVec2 a(x0, origin.y);
                const ImVec2 b(x1, origin.y + row_height);
                list->AddRectFilled(a, b, fill, cyui::dp(2.0f));
                if (underline) {
                    list->AddLine(ImVec2(x0, b.y - cyui::dp(1.0f)), ImVec2(x1, b.y - cyui::dp(1.0f)), edge, cyui::dp(1.5f));
                } else if (edge) {
                    list->AddRect(a, b, edge, cyui::dp(2.0f), 0, cyui::dp(1.0f));
                }
            };

            if (state.secondary && (state.selection != state.secondary)) {
                paint(*state.secondary, cyui::alpha(p.info, 0.22f), cyui::alpha(p.info, 0.7f), false);
            }
            const auto upper = std::lower_bound(marks.begin(), marks.end(), row.end + (row.begin == row.end ? 1 : 0),
                                                [](const TextMark& mark, std::size_t value) { return mark.span.begin < value; });
            for (auto mark = upper; mark != marks.begin();) {
                --mark;
                if (mark->span.begin + longest_mark < row.begin) {
                    break;
                }
                paint(mark->span, cyui::alpha(mark->colour, 0.26f), mark->colour, true);
            }
            if (state.selection) {
                paint(*state.selection, cyui::alpha(p.accent, 0.22f), p.accent, false);
            }
            if (row.first) {
                char number[32];
                std::snprintf(number, sizeof(number), "%zu", row.line);
                const float number_width = ImGui::CalcTextSize(number).x;
                list->AddText(font, font_size, ImVec2(text_x - cyui::dp(10.0f) - number_width, origin.y + cyui::dp(1.5f)),
                              p.textFaint, number);
            }
            list->AddText(font, font_size, ImVec2(text_x, origin.y + cyui::dp(1.5f)), p.text, row_begin,
                          text.data() + row.end);
            if (state.caret && *state.caret >= row.begin && *state.caret <= row.end &&
                (*state.caret < row.end || row.begin == row.end ||
                 static_cast<std::size_t>(index) + 1 == rows.size() || rows[static_cast<std::size_t>(index) + 1].begin > row.end)) {
                const float x = x_at(*state.caret);
                list->AddLine(ImVec2(x, origin.y + cyui::dp(1.0f)), ImVec2(x, origin.y + row_height - cyui::dp(1.0f)),
                              p.accent, cyui::dp(1.5f));
            }
            if (hovered_window && mouse.y >= origin.y && mouse.y < origin.y + row_height && mouse.x >= text_x) {
                hovered_offset = hit_test(text, row, font, font_size, mouse.x - text_x);
            }
            ImGui::Dummy(ImVec2(gutter + width, row_height));
        }
    }
    clipper.End();

    if (hovered_offset) {
        const auto offset = *hovered_offset;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            result.clicked = offset;
            state.caret = offset;
        }
        std::string notes;
        for (const auto& mark : marks) {
            if (mark.span.begin > offset) {
                break;
            }
            if (!mark.note.empty() && (offset < mark.span.end || mark.span.begin == offset)) {
                if (!notes.empty()) {
                    notes += '\n';
                }
                notes += mark.note;
            }
        }
        if (!notes.empty() && ImGui::BeginTooltip()) {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
            unformatted(notes);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    if (ImGui::BeginPopupContextWindow("##text_menu")) {
        if (ImGui::MenuItem(trLabel("Annotate the selection…").c_str(), nullptr, false, state.selection.has_value())) {
            result.annotate = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem(trLabel("Copy selected excerpt").c_str(), nullptr, false, state.selection.has_value()) &&
            state.selection && state.selection->end <= text.size()) {
            const std::string copied(text.substr(state.selection->begin, state.selection->end - state.selection->begin));
            ImGui::SetClipboardText(copied.c_str());
        }
        if (ImGui::MenuItem(trLabel("Copy all text").c_str())) {
            const std::string copied(text);
            ImGui::SetClipboardText(copied.c_str());
        }
        ImGui::Separator();
        if (ImGui::MenuItem(trLabel("Monospace font").c_str(), nullptr, state.mono)) {
            state.mono = !state.mono;
            state.width = -1.0f;
        }
        if (ImGui::MenuItem(trLabel("Clear selection").c_str(), nullptr, false, state.selection.has_value())) {
            state.selection.reset();
            state.secondary.reset();
        }
        ImGui::EndPopup();
    }
    }
    ImGui::EndChild();
    return result;
}

// ---- Helpers -------------------------------------------------------------------------------------

void unformatted(std::string_view text) {
    if (!text.empty()) {
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
    } else {
        ImGui::TextUnformatted("");
    }
}

std::string excerpt(std::string_view text, std::size_t max_bytes) {
    std::string result;
    result.reserve(std::min(text.size(), max_bytes) + 8);
    bool clipped = false;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (result.size() >= max_bytes) {
            clipped = true;
            break;
        }
        const auto byte = static_cast<unsigned char>(text[index]);
        if (byte == '\n') {
            result += " \xe2\x86\xb5 ";
        } else if (byte == '\r') {
            continue;
        } else if (byte == '\t') {
            result += ' ';
        } else if (byte < 0x20 || byte == 0x7f) {
            result += "\xc2\xb7";
        } else {
            result += static_cast<char>(byte);
        }
    }
    if (clipped) {
        while (!result.empty() && (static_cast<unsigned char>(result.back()) & 0xc0) == 0x80) {
            result.pop_back();
        }
        if (!result.empty() && (static_cast<unsigned char>(result.back()) & 0x80)) {
            result.pop_back();
        }
        result += "\xe2\x80\xa6";
    }
    return result;
}

std::string excerpt(const Document& document, Span span, std::size_t max_bytes) {
    if (span.end > document.text().size() || span.begin > span.end) {
        return {};
    }
    return excerpt(document.view(span), max_bytes);
}

std::string format_count(std::size_t value) {
    auto digits = std::to_string(value);
    const std::string separator = cyui::locale() == "fr" ? "\xc2\xa0" : ",";
    for (auto index = static_cast<std::ptrdiff_t>(digits.size()) - 3; index > 0; index -= 3) {
        digits.insert(static_cast<std::size_t>(index), separator);
    }
    return digits;
}

std::string code_point_label(char32_t code_point) {
    char text[16];
    std::snprintf(text, sizeof(text), "U+%04X", static_cast<unsigned>(code_point));
    return text;
}

const char* finding_name(FindingKind kind) {
    static constexpr std::array names{"Control", "Bidirectional control", "Invisible", "Unusual space", "Mixed scripts",
                                      "Confusable"};
    return names.at(static_cast<std::size_t>(kind));
}

const char* finding_help(FindingKind kind) {
    switch (kind) {
        case FindingKind::control:
            return "A non-printing control character. It is rare in prose and can come from a binary copy, a corrupt "
                   "conversion or a deliberate marker.";
        case FindingKind::bidi_control:
            return "A bidirectional formatting character. It can reverse the displayed order of text, as in Trojan "
                   "Source attacks, so that what is read differs from what is stored.";
        case FindingKind::invisible:
            return "A zero-width or invisible character. It can split words to evade filters, carry a hidden "
                   "watermark or fingerprint a copy of the text.";
        case FindingKind::unusual_space:
            return "A space other than the ordinary one. It can come from a word processor or a web page, or mark "
                   "where the text was copied from.";
        case FindingKind::mixed_scripts:
            return "A word that mixes writing systems, such as Latin and Cyrillic. This is a classic way to imitate a "
                   "word while defeating searches.";
        case FindingKind::confusable:
            return "A character that looks like a common one from another script. It can imitate a name, an address "
                   "or a keyword.";
    }
    return "";
}

cyui::Tone finding_tone(FindingKind kind) {
    switch (kind) {
        case FindingKind::bidi_control:
        case FindingKind::mixed_scripts:
            return cyui::Tone::error;
        case FindingKind::invisible:
        case FindingKind::control:
        case FindingKind::confusable:
            return cyui::Tone::warning;
        case FindingKind::unusual_space:
            return cyui::Tone::info;
    }
    return cyui::Tone::neutral;
}

const std::vector<std::string>& function_words(std::string_view locale) {
    static const std::vector<std::string> french{
        "a", "à", "afin", "ai", "aie", "ainsi", "alors", "as", "au", "aucun", "aussi", "autre", "aux", "avait", "avant",
        "avec", "avoir", "c", "car", "ce", "ceci", "cela", "celle", "celles", "celui", "cependant", "ces", "cet",
        "cette", "ceux", "chaque", "chez", "comme", "comment", "d", "dans", "de", "des", "donc", "dont", "du", "elle",
        "elles", "en", "encore", "entre", "est", "et", "étaient", "était", "été", "être", "eu", "eux", "il", "ils",
        "j", "je", "jusqu", "l", "la", "là", "le", "les", "leur", "leurs", "lui", "m", "ma", "mais", "me", "même",
        "mes", "moi", "mon", "n", "ne", "ni", "nos", "notre", "nous", "on", "ont", "or", "ou", "où", "par", "parce",
        "pas", "pendant", "peu", "plus", "pour", "pourquoi", "puis", "qu", "quand", "que", "quel", "quelle", "qui",
        "s", "sa", "sans", "se", "selon", "ses", "si", "sien", "son", "sont", "sous", "sur", "t", "ta", "te", "tes",
        "toi", "ton", "tous", "tout", "toute", "toutes", "très", "tu", "un", "une", "vers", "vos", "votre", "vous", "y",
    };
    static const std::vector<std::string> english{
        "a", "about", "above", "after", "again", "against", "all", "am", "an", "and", "any", "are", "as", "at", "be",
        "because", "been", "before", "being", "below", "between", "both", "but", "by", "can", "could", "did", "do",
        "does", "doing", "down", "during", "each", "few", "for", "from", "further", "had", "has", "have", "having",
        "he", "her", "here", "hers", "herself", "him", "himself", "his", "how", "i", "if", "in", "into", "is", "it",
        "its", "itself", "just", "me", "more", "most", "my", "myself", "no", "nor", "not", "now", "of", "off", "on",
        "once", "only", "or", "other", "our", "ours", "ourselves", "out", "over", "own", "same", "she", "should", "so",
        "some", "such", "than", "that", "the", "their", "theirs", "them", "themselves", "then", "there", "these",
        "they", "this", "those", "through", "to", "too", "under", "until", "up", "very", "was", "we", "were", "what",
        "when", "where", "which", "while", "who", "whom", "why", "will", "with", "would", "you", "your", "yours",
        "yourself", "yourselves",
    };
    return locale.starts_with("en") ? english : french;
}

void metric(const char* id, const char* label, const std::string& value, const char* hint, cyui::Tone tone) {
    if (cyui::beginCard(id, nullptr, 0.0f, tone)) {
        {
            const cyui::ScopedFont font(nullptr, 0.88f);
            cyui::textDim("%s", label);
        }
        {
            const cyui::ScopedFont font(cyui::boldFont(), 1.45f);
            const auto colour = tone == cyui::Tone::neutral ? cyui::palette().text : cyui::toneColour(tone);
            const cyui::ScopedColor text(ImGuiCol_Text, colour);
            unformatted(value);
        }
        if (hint) {
            const cyui::ScopedFont font(nullptr, 0.88f);
            cyui::textFaint("%s", hint);
        }
    }
    cyui::endCard();
}

void inline_bar(float fraction, float width, ImU32 colour) {
    const auto origin = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetTextLineHeight();
    const float inset = height * 0.28f;
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 a(origin.x, origin.y + inset);
    const ImVec2 b(origin.x + width, origin.y + height - inset);
    list->AddRectFilled(a, b, cyui::alpha(cyui::palette().bg3, 0.8f), cyui::dp(2.0f));
    const float filled = width * std::clamp(fraction, 0.0f, 1.0f);
    if (filled > 0.5f) {
        list->AddRectFilled(a, ImVec2(a.x + std::max(filled, cyui::dp(2.0f)), b.y), colour, cyui::dp(2.0f));
    }
    ImGui::Dummy(ImVec2(width, height));
}

bool selectable_row(const char* id, bool selected) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    return ImGui::Selectable(id, selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
}

void flow(float width) {
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < width) {
        ImGui::NewLine();
    }
}

float switch_width(const char* label) {
    return ImGui::CalcTextSize(tr(label).c_str()).x + ImGui::GetFrameHeight() * 2.2f + ImGui::GetStyle().ItemInnerSpacing.x;
}

std::string finding_subject(const Document& document, const UnicodeFinding& finding) {
    if (finding.kind == FindingKind::mixed_scripts || finding.code_point == 0) {
        return excerpt(document, finding.span, 48);
    }
    return code_point_label(finding.code_point);
}

std::string finding_detail(const Document& document, const UnicodeFinding& finding) {
    if (finding.kind == FindingKind::mixed_scripts) {
        return tr("Word written with several scripts");
    }
    if (finding.kind == FindingKind::confusable && finding.related) {
        return tr("Looks like another word of the text:") + " " + excerpt(document, *finding.related, 48);
    }
    if (finding.code_point == 0) {
        return "—";
    }
    auto name = unicode_name(finding.code_point);
    return name.empty() ? std::string("—") : name;
}

std::string metadata_label(const std::string& key) {
    static const std::array<std::pair<const char*, const char*>, 24> labels{{
        {"title", "Title"}, {"author", "Author"}, {"created", "Created on"}, {"modified", "Modified on"},
        {"last_modified_by", "Last modified by"}, {"producer", "Producer"}, {"creator", "Creator application"},
        {"application", "Application"}, {"company", "Company"}, {"revision", "Revision"},
        {"total_editing_time", "Total editing time"}, {"template", "Template"}, {"from", "From"}, {"to", "To"},
        {"cc", "Cc"}, {"date", "Date"}, {"subject", "Subject"}, {"message_id", "Message ID"}, {"received", "Received"},
        {"x_mailer", "Mail program"}, {"reply_to", "Reply to"}, {"return_path", "Return path"},
        {"description", "Description"}, {"keywords", "Keywords"},
    }};
    for (const auto& [name, label] : labels) {
        if (key == name) {
            return tr(label);
        }
    }
    return key;
}

void page_header(const char* title, const char* subtitle) {
    cyui::heading(title, 2);
    if (subtitle && *subtitle) {
        ImGui::PushTextWrapPos(0.0f);
        cyui::textDim("%s", subtitle);
        ImGui::PopTextWrapPos();
    }
    cyui::space(6.0f);
}

std::uint64_t mix_key(std::uint64_t seed, std::uint64_t value) {
    return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2));
}

} // namespace cytextlab::ui::detail
