#include "internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cstdio>

namespace cytextlab::ui::detail {

const char* anomaly_name(AnomalyKind kind) {
    switch (kind) {
        case AnomalyKind::byte_order_mark: return "Byte order mark";
        case AnomalyKind::mixed_line_endings: return "Mixed line endings";
        case AnomalyKind::replacement_character: return "Replacement characters";
        case AnomalyKind::mojibake: return "Mojibake";
        case AnomalyKind::null_character: return "Null characters";
        case AnomalyKind::mixed_normalization: return "Mixed accent encodings";
        case AnomalyKind::legacy_encoding: return "Legacy encoding";
    }
    return "";
}

namespace {

const char* scheme_name(PayloadScheme scheme) {
    switch (scheme) {
        case PayloadScheme::unicode_tags: return "Unicode tag characters (ASCII smuggling)";
        case PayloadScheme::zero_width_binary: return "Zero-width characters used as bits";
        case PayloadScheme::variation_selectors: return "Variation selectors carrying bytes";
        case PayloadScheme::whitespace_binary: return "Trailing spaces and tabs used as bits";
    }
    return "";
}

const char* scheme_help(PayloadScheme scheme) {
    switch (scheme) {
        case PayloadScheme::unicode_tags:
            return "Invisible tag characters mirror ASCII letters. They are used to hide instructions from human "
                   "readers while AI models still read them (prompt injection), or to watermark a text.";
        case PayloadScheme::zero_width_binary:
            return "Two invisible characters stand for 0 and 1. Read eight at a time, they spell a hidden message or "
                   "an identifier that fingerprints this copy of the text.";
        case PayloadScheme::variation_selectors:
            return "Variation selectors normally choose a glyph style. Here each one carries a byte, which can hide "
                   "a message behind a single visible character such as an emoji.";
        case PayloadScheme::whitespace_binary:
            return "Spaces and tabs at the ends of lines stand for bits, as in the SNOW steganography tool.";
    }
    return "";
}

const char* anomaly_help(AnomalyKind kind) {
    switch (kind) {
        case AnomalyKind::byte_order_mark:
            return "A byte order mark shows which program saved the file. Inside the text, it reveals pasted fragments.";
        case AnomalyKind::mixed_line_endings:
            return "Windows (CRLF) and Unix (LF) line endings together suggest parts written or edited on different systems.";
        case AnomalyKind::replacement_character:
            return "U+FFFD replaces bytes that a program could not decode: some content was lost in a conversion.";
        case AnomalyKind::mojibake:
            return "Text such as « Ã© » for « é » was saved in UTF-8 and read as Windows-1252: the passage went through "
                   "a faulty conversion, often a copy from another source.";
        case AnomalyKind::null_character:
            return "Null characters come from binary data or truncated conversions.";
        case AnomalyKind::mixed_normalization:
            return "The same accented letter is stored both as one character and as a letter plus an accent. The "
                   "passages come from different programs or systems.";
        case AnomalyKind::legacy_encoding:
            return "The file is not UTF-8. It was read as Windows-1252, the usual encoding of older Windows programs.";
    }
    return "";
}

void payloads_tab(State& state, const Analysis& analysis) {
    const auto& payloads = analysis.payloads;
    const auto& p = cyui::palette();
    state.set_marks(mix_key(state.revision, 0xA1), [&](auto& marks, auto&) {
        for (const auto& payload : payloads) {
            marks.push_back({payload.span, p.error, tr(scheme_name(payload.scheme))});
        }
    });
    if (payloads.empty()) {
        cyui::callout(cyui::Tone::success, tr("No hidden message was decoded from invisible characters.").c_str());
        ImGui::PushTextWrapPos(0.0f);
        cyui::textFaint("%s", tr("CyTextLab looks for tag characters, zero-width bit patterns, variation selectors and "
                                 "trailing whitespace codes.").c_str());
        ImGui::PopTextWrapPos();
        return;
    }
    cyui::callout(cyui::Tone::error, tr("The text carries data hidden in invisible characters.").c_str());
    for (std::size_t index = 0; index < payloads.size(); ++index) {
        const auto& payload = payloads[index];
        const cyui::ScopedID id(static_cast<int>(index));
        if (cyui::beginCard("##payload", nullptr, 0.0f, cyui::Tone::error)) {
            cyui::heading(tr(scheme_name(payload.scheme)).c_str(), 3);
            const auto [line, column] = analysis.position(payload.span.begin);
            cyui::textDim("%s %zu  ·  %s %s  ·  %s", tr("Line").c_str(), line, format_count(payload.carriers).c_str(),
                          tr("invisible characters").c_str(), payload.encoding.c_str());
            ImGui::PushTextWrapPos(0.0f);
            cyui::textFaint("%s", tr(scheme_help(payload.scheme)).c_str());
            cyui::space(4);
            cyui::textDim("%s", tr(payload.printable ? "Decoded message" : "Decoded bytes (hexadecimal)").c_str());
            {
                const cyui::ScopedColor colour(ImGuiCol_Text, p.text);
                cyui::textMono("%s", payload.decoded.c_str());
            }
            ImGui::PopTextWrapPos();
            if (cyui::ghostButton(trLabel("Copy the message").c_str())) {
                ImGui::SetClipboardText(payload.decoded.c_str());
                cyui::notify(tr("Copied to the clipboard").c_str(), cyui::Tone::success);
            }
            ImGui::SameLine();
            if (cyui::ghostButton(trLabel("Show the carriers").c_str())) {
                state.select(payload.span);
            }
            ImGui::SameLine();
            if (cyui::ghostButton(trLabel("Annotate…").c_str())) {
                begin_annotation(state, payload.span, "Hidden messages");
            }
        }
        cyui::endCard();
        cyui::space(4);
    }
}

void anomalies_tab(State& state, const Analysis& analysis) {
    const auto& anomalies = analysis.anomalies;
    state.set_marks(mix_key(state.revision, 0xA2), [&](auto& marks, auto&) {
        for (const auto& anomaly : anomalies) {
            for (const auto span : anomaly.spans) {
                marks.push_back({span, cyui::palette().warning, tr(anomaly_name(anomaly.kind))});
            }
        }
    });
    const auto& source = analysis.document.source();
    if (cyui::beginProperties("##encoding_props", 170.0f)) {
        cyui::property(tr("Encoding").c_str());
        unformatted(source.encoding);
        cyui::property(tr("Extractor").c_str());
        unformatted(source.extractor + " " + source.extractor_version);
        cyui::endProperties();
    }
    if (anomalies.empty()) {
        cyui::callout(cyui::Tone::success, tr("No encoding anomaly: one encoding, one kind of line ending, no lost bytes.").c_str());
        return;
    }
    for (std::size_t index = 0; index < anomalies.size(); ++index) {
        const auto& anomaly = anomalies[index];
        const cyui::ScopedID id(static_cast<int>(index));
        if (cyui::beginCard("##anomaly", nullptr, 0.0f, cyui::Tone::warning)) {
            cyui::heading(tr(anomaly_name(anomaly.kind)).c_str(), 3);
            if (!anomaly.spans.empty()) {
                ImGui::SameLine();
                cyui::badge(format_count(anomaly.spans.size()).c_str(), cyui::Tone::warning);
            }
            ImGui::PushTextWrapPos(0.0f);
            if (!anomaly.detail.empty()) {
                cyui::textDim("%s", anomaly.detail.c_str());
            }
            cyui::textFaint("%s", tr(anomaly_help(anomaly.kind)).c_str());
            ImGui::PopTextWrapPos();
            if (!anomaly.spans.empty()) {
                if (cyui::ghostButton(trLabel("Show the first occurrence").c_str())) {
                    state.select(anomaly.spans.front());
                }
                ImGui::SameLine();
                if (cyui::ghostButton(trLabel("Annotate…").c_str())) {
                    begin_annotation(state, anomaly.spans.front(), "Encoding");
                }
            }
        }
        cyui::endCard();
        cyui::space(4);
    }
}

void typography_tab(State& state, const Analysis& analysis) {
    const auto& groups = analysis.typography;
    const auto key = mix_key(mix_key(state.revision, 0xA3), static_cast<std::uint64_t>(state.typography_group * 64 + state.typography_variant + 4096));
    state.set_marks(key, [&](auto& marks, auto&) {
        for (std::size_t group = 0; group < groups.size(); ++group) {
            if (state.typography_group >= 0 && static_cast<int>(group) != state.typography_group) {
                continue;
            }
            if (state.typography_group < 0 && !groups[group].mixed) {
                continue;
            }
            const auto& variants = groups[group].variants;
            for (std::size_t variant = 0; variant < variants.size(); ++variant) {
                if (state.typography_variant >= 0 && static_cast<int>(variant) != state.typography_variant) {
                    continue;
                }
                for (const auto span : variants[variant].spans) {
                    marks.push_back({span, cyui::categorical(static_cast<int>(variant)), tr(variants[variant].label.c_str())});
                }
            }
        }
    });
    ImGui::PushTextWrapPos(0.0f);
    cyui::textDim("%s", tr("Writers keep their typographic habits. When one text mixes several conventions, its "
                           "passages may come from different sources, authors or programs. Select a variant to see "
                           "where it is used.").c_str());
    ImGui::PopTextWrapPos();
    if (groups.empty()) {
        cyui::emptyState(tr("Nothing to compare").c_str(), tr("The text uses none of the measured conventions.").c_str());
        return;
    }
    const auto mixed = std::ranges::count_if(groups, &TypographyGroup::mixed);
    if (mixed) {
        cyui::callout(cyui::Tone::warning, (format_count(static_cast<std::size_t>(mixed)) + " " +
                                            tr("typographic conventions are mixed in this text.")).c_str());
    } else {
        cyui::callout(cyui::Tone::success, tr("Each convention is used consistently.").c_str());
    }
    for (std::size_t group = 0; group < groups.size(); ++group) {
        const auto& entry = groups[group];
        const cyui::ScopedID id(static_cast<int>(group));
        if (cyui::beginCard("##typography", nullptr, 0.0f, entry.mixed ? cyui::Tone::warning : cyui::Tone::neutral)) {
            cyui::heading(tr(entry.label.c_str()).c_str(), 3);
            ImGui::SameLine();
            cyui::badge(tr(entry.mixed ? "Mixed" : "Consistent").c_str(), entry.mixed ? cyui::Tone::warning : cyui::Tone::success);
            std::size_t total{};
            for (const auto& variant : entry.variants) {
                total += variant.spans.size();
            }
            if (ImGui::BeginTable("##variants", 4, ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("sample", ImGuiTableColumnFlags_WidthFixed, cyui::dp(60));
                ImGui::TableSetupColumn("count", ImGuiTableColumnFlags_WidthFixed, cyui::dp(60));
                ImGui::TableSetupColumn("bar", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                for (std::size_t variant = 0; variant < entry.variants.size(); ++variant) {
                    const auto& item = entry.variants[variant];
                    const cyui::ScopedID variant_id(static_cast<int>(variant));
                    const bool selected = state.typography_group == static_cast<int>(group) &&
                                          state.typography_variant == static_cast<int>(variant);
                    if (selectable_row(tr(item.label.c_str()).c_str(), selected)) {
                        if (selected) {
                            state.typography_group = -1;
                            state.typography_variant = -1;
                        } else {
                            state.typography_group = static_cast<int>(group);
                            state.typography_variant = static_cast<int>(variant);
                            if (!item.spans.empty()) {
                                state.select(item.spans.front());
                            }
                        }
                    }
                    ImGui::TableNextColumn();
                    cyui::textMono("%s", excerpt(item.sample, 16).c_str());
                    ImGui::TableNextColumn();
                    unformatted(format_count(item.spans.size()));
                    ImGui::TableNextColumn();
                    inline_bar(total ? static_cast<float>(item.spans.size()) / static_cast<float>(total) : 0.0f,
                               ImGui::GetContentRegionAvail().x, cyui::categorical(static_cast<int>(variant)));
                }
                ImGui::EndTable();
            }
        }
        cyui::endCard();
        cyui::space(4);
    }
}

void encoded_tab(State& state, const Analysis& analysis) {
    const auto& blocks = analysis.encoded;
    state.set_marks(mix_key(state.revision, 0xA4), [&](auto& marks, auto&) {
        for (const auto& block : blocks) {
            marks.push_back({block.span, cyui::palette().info, block.encoding});
        }
    });
    ImGui::PushTextWrapPos(0.0f);
    cyui::textDim("%s", tr("Base64, hexadecimal, percent-encoded, binary and decimal runs that decode to readable data. "
                           "They can hide a message, a link or a file inside an ordinary text.").c_str());
    ImGui::PopTextWrapPos();
    if (blocks.empty()) {
        cyui::callout(cyui::Tone::success, tr("No encoded data found.").c_str());
        return;
    }
    if (ImGui::BeginTable("##encoded", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH,
                          ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn(tr("Line").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(56));
        ImGui::TableSetupColumn(tr("Encoding").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(90));
        ImGui::TableSetupColumn(tr("Encoded").c_str(), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn(tr("Decoded").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (std::size_t index = 0; index < blocks.size(); ++index) {
            const auto& block = blocks[index];
            const cyui::ScopedID id(static_cast<int>(index));
            const auto line = std::to_string(analysis.position(block.span.begin).first);
            if (selectable_row(line.c_str(), state.hidden_selected == static_cast<int>(index))) {
                state.hidden_selected = static_cast<int>(index);
                state.select(block.span);
            }
            if (ImGui::BeginPopupContextItem("##encoded_menu")) {
                if (ImGui::MenuItem(trLabel("Copy the decoded text").c_str())) {
                    ImGui::SetClipboardText(block.decoded.c_str());
                }
                if (ImGui::MenuItem(trLabel("Annotate…").c_str())) {
                    begin_annotation(state, block.span, "Encoded data");
                }
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            cyui::badge(block.encoding.c_str(), cyui::Tone::info);
            ImGui::TableNextColumn();
            cyui::textFaint("%s", excerpt(analysis.document, block.span, 60).c_str());
            ImGui::TableNextColumn();
            ImGui::PushTextWrapPos(0.0f);
            cyui::textMono("%s", excerpt(block.decoded, 400).c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndTable();
    }
}

} // namespace

void draw_hidden(State& state, const Analysis& analysis) {
    const auto label = [](const char* name, std::size_t count) {
        return tr(name) + (count ? "  " + format_count(count) : std::string{});
    };
    std::size_t mixed{};
    for (const auto& group : analysis.typography) {
        mixed += group.mixed ? 1 : 0;
    }
    std::array<std::string, 5> labels{label("Characters", analysis.findings.size()), label("Hidden messages", analysis.payloads.size()),
                                      label("Encoding", analysis.anomalies.size()), label("Typography", mixed),
                                      label("Encoded data", analysis.encoded.size())};
    if (state.hidden_view == 0) {
        draw_unicode(state, analysis);
        return;
    }
    page_header(tr("Hidden characters").c_str(),
                tr("What the eye does not see: invisible characters, hidden messages, conversion traces, mixed "
                   "typographic habits and encoded data.").c_str());
    std::array<const char*, 5> pointers{};
    for (std::size_t index = 0; index < labels.size(); ++index) {
        pointers[index] = labels[index].c_str();
    }
    if (cyui::segmented("##hidden_view", pointers.data(), 5, &state.hidden_view)) {
        state.hidden_selected = -1;
        state.clear_selection();
    }
    cyui::space(4);
    switch (state.hidden_view) {
        case 1: payloads_tab(state, analysis); break;
        case 2: anomalies_tab(state, analysis); break;
        case 3: typography_tab(state, analysis); break;
        default: encoded_tab(state, analysis); break;
    }
}

// The tab bar of the hidden characters page, drawn by the characters view under its header.
void hidden_tabs(State& state, const Analysis& analysis) {
    std::size_t mixed{};
    for (const auto& group : analysis.typography) {
        mixed += group.mixed ? 1 : 0;
    }
    const auto label = [](const char* name, std::size_t count) {
        return tr(name) + (count ? "  " + format_count(count) : std::string{});
    };
    std::array<std::string, 5> labels{label("Characters", analysis.findings.size()), label("Hidden messages", analysis.payloads.size()),
                                      label("Encoding", analysis.anomalies.size()), label("Typography", mixed),
                                      label("Encoded data", analysis.encoded.size())};
    std::array<const char*, 5> pointers{};
    for (std::size_t index = 0; index < labels.size(); ++index) {
        pointers[index] = labels[index].c_str();
    }
    if (cyui::segmented("##hidden_view", pointers.data(), 5, &state.hidden_view)) {
        state.hidden_selected = -1;
        state.clear_selection();
    }
    cyui::space(4);
}

} // namespace cytextlab::ui::detail
