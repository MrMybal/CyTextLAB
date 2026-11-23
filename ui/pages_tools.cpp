#include "internal.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

namespace cytextlab::ui::detail {
namespace {

std::string number(double value, int decimals = 2) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.*f", decimals, value);
    std::string result = text;
    if (cyui::locale() == "fr") {
        std::ranges::replace(result, '.', ',');
    }
    return result;
}

std::string scalar(const nlohmann::json& value) {
    if (value.is_null()) {
        return "—";
    }
    if (value.is_boolean()) {
        return tr(value.get<bool>() ? "yes" : "no");
    }
    if (value.is_number_integer() || value.is_number_unsigned()) {
        return format_count(value.is_number_unsigned() ? value.get<std::size_t>()
                                                        : static_cast<std::size_t>(std::max<std::int64_t>(0, value.get<std::int64_t>())));
    }
    if (value.is_number_float()) {
        return number(value.get<double>(), 3);
    }
    if (value.is_string()) {
        return value.get<std::string>();
    }
    return value.dump();
}

// "words_per_sentence" -> "Words per sentence"
std::string humanize(const std::string& key) {
    std::string label = key;
    std::ranges::replace(label, '_', ' ');
    if (!label.empty() && label[0] >= 'a' && label[0] <= 'z') {
        label[0] = static_cast<char>(label[0] - 'a' + 'A');
    }
    return tr(label.c_str());
}

void json_view(const nlohmann::json& value, int depth = 0) {
    if (!value.is_object()) {
        if (value.is_array()) {
            cyui::textDim("%zu %s", value.size(), tr("items").c_str());
            std::size_t shown = 0;
            for (const auto& item : value) {
                if (++shown > 50) {
                    cyui::textFaint("…");
                    break;
                }
                const cyui::ScopedID id(static_cast<int>(shown));
                json_view(item, depth + 1);
            }
        } else {
            unformatted(scalar(value));
        }
        return;
    }
    if (cyui::beginProperties("##json", 0.0f)) {
        for (const auto& [key, item] : value.items()) {
            if (item.is_structured()) {
                continue;
            }
            cyui::property(humanize(key).c_str());
            unformatted(scalar(item));
        }
        cyui::endProperties();
    }
    for (const auto& [key, item] : value.items()) {
        if (!item.is_structured() || depth > 4) {
            continue;
        }
        const cyui::ScopedID id(key.c_str());
        if (cyui::beginSection(humanize(key).c_str(), depth == 0 && item.size() < 30)) {
            json_view(item, depth + 1);
            cyui::endSection();
        }
    }
}

std::string reason_text(const std::string& reason) {
    if (reason == "unsupported_locale") {
        return tr("The language of the text is not supported by this tool.");
    }
    if (reason == "insufficient_words") {
        return tr("The text is too short for this tool.");
    }
    if (reason == "no_words") {
        return tr("The text contains no words.");
    }
    if (reason == "non_finite_score") {
        return tr("The model returned an invalid score.");
    }
    if (reason == "empty_tokenization") {
        return tr("The model found no tokens in the text.");
    }
    if (reason == "model_token_limit") {
        return tr("The text exceeds the model's length limit.");
    }
    return reason;
}

const char* readability_band(const std::string& method, double score) {
    if (method == "kandel_moles") {
        return score >= 90 ? "Very easy" : score >= 80 ? "Easy" : score >= 70 ? "Fairly easy" : score >= 60 ? "Standard"
             : score >= 50 ? "Fairly difficult" : score >= 30 ? "Difficult" : "Very difficult";
    }
    if (method == "lix") {
        return score < 30 ? "Very easy" : score < 40 ? "Easy" : score < 50 ? "Standard" : score < 60 ? "Difficult" : "Very difficult";
    }
    return nullptr;
}

void score_gauge(double score, double threshold, cyui::Tone tone) {
    const auto& p = cyui::palette();
    const float width = std::min(ImGui::GetContentRegionAvail().x, cyui::dp(420));
    const float height = cyui::dp(12);
    const auto origin = ImGui::GetCursorScreenPos();
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), p.bg3, height * 0.5f);
    const float filled = width * static_cast<float>(std::clamp(score, 0.0, 1.0));
    if (filled > 1) {
        list->AddRectFilled(origin, ImVec2(origin.x + filled, origin.y + height), cyui::toneColour(tone), height * 0.5f);
    }
    const float mark = origin.x + width * static_cast<float>(std::clamp(threshold, 0.0, 1.0));
    list->AddLine(ImVec2(mark, origin.y - cyui::dp(3)), ImVec2(mark, origin.y + height + cyui::dp(3)), p.text, cyui::dp(2));
    ImGui::Dummy(ImVec2(width, height + cyui::dp(4)));
    const cyui::ScopedFont font(nullptr, 0.85f);
    cyui::textFaint("0      %s %s      1", tr("threshold").c_str(), number(threshold, 2).c_str());
}

void ai_result(const nlohmann::json& result) {
    if (!result.contains("ai") || !result["ai"].is_object()) {
        json_view(result);
        return;
    }
    const auto& ai = result["ai"];
    const auto signal = ai.value("signal", std::string{"indeterminate"});
    const bool detected = signal == "detected";
    const bool clear = signal == "not_detected";
    const auto tone = detected ? cyui::Tone::warning : clear ? cyui::Tone::success : cyui::Tone::neutral;
    const char* label = detected ? "AI-generation signal detected" : clear ? "No AI-generation signal" : "Indeterminate";
    {
        const cyui::ScopedFont font(cyui::boldFont(), 1.2f);
        cyui::textColoured(tone == cyui::Tone::neutral ? cyui::palette().textDim : cyui::toneColour(tone), "%s", tr(label).c_str());
    }
    const auto score = ai.contains("score") && ai["score"].is_number() ? std::optional(ai["score"].get<double>()) : std::nullopt;
    const auto threshold = ai.contains("threshold") && ai["threshold"].is_number() ? ai["threshold"].get<double>() : 0.5;
    if (score) {
        cyui::textDim("%s %s", tr("Score").c_str(), number(*score, 3).c_str());
        score_gauge(*score, threshold, tone);
    }
    if (cyui::beginProperties("##ai_props", 0.0f)) {
        cyui::property(tr("Evaluated words").c_str());
        unformatted(scalar(ai.value("evaluated_words", nlohmann::json())));
        cyui::property(tr("Model").c_str());
        unformatted(ai.value("model_id", std::string{}) + " " + ai.value("model_version", std::string{}));
        if (const auto reason = ai.value("reason", std::string{}); !reason.empty()) {
            cyui::property(tr("Reason").c_str());
            ImGui::PushTextWrapPos(0.0f);
            unformatted(reason_text(reason));
            ImGui::PopTextWrapPos();
        }
        cyui::endProperties();
    }
}

void readability_result(const nlohmann::json& result) {
    const auto method = result.value("method", std::string{});
    if (result.contains("score") && result["score"].is_number()) {
        const auto score = result["score"].get<double>();
        {
            const cyui::ScopedFont font(cyui::boldFont(), 1.45f);
            unformatted(number(score, 1));
        }
        if (const char* band = readability_band(method, score)) {
            ImGui::SameLine();
            cyui::badge(tr(band).c_str(), cyui::Tone::info);
        }
    } else if (const auto reason = result.value("reason", std::string{}); !reason.empty()) {
        cyui::callout(cyui::Tone::info, reason_text(reason).c_str());
    }
    nlohmann::json details = result;
    details.erase("score");
    details.erase("method");
    details.erase("reason");
    json_view(details);
}

bool is_ai_tool(const ToolInfo& tool) { return tool.id.starts_with("ai."); }

void start_tool(State& state, const std::shared_ptr<const Analysis>& analysis, const ToolInfo& tool) {
    auto& run = state.run(tool.id);
    if (run.task.running()) {
        return;
    }
    run.output.reset();
    run.error.clear();
    run.parsed = nullptr;
    run.revision = state.revision;
    const auto& registry = state.registry;
    run.task.start(state.revision, [&registry, analysis, id = tool.id] { return registry.run(id, analysis->document); });
}

} // namespace

void run_all_tools(State& state) {
    if (!state.analysis) {
        return;
    }
    for (const auto& tool : state.registry.tools()) {
        start_tool(state, state.analysis, tool);
    }
}

void update_tools(State& state) {
    for (auto& [id, run] : state.runs) {
        if (run->task.poll(state.revision, run->output, run->error) && run->output) {
            run->parsed = nlohmann::json::parse(*run->output, nullptr, false);
        }
    }
}

bool tools_running(const State& state) {
    return std::ranges::any_of(state.runs, [](const auto& entry) { return entry.second->task.running(); });
}

void draw_tool_page(State& state, const std::shared_ptr<const Analysis>& analysis, bool ai_page) {
    if (ai_page) {
        page_header(tr("AI signals").c_str(),
                    tr("Neural detectors estimate whether the text resembles machine-generated text. Run several and "
                       "compare them with the other evidence.").c_str());
        cyui::callout(cyui::Tone::info, tr("A detector score is a statistical indication, never proof of authorship. Short, "
                                           "translated, edited or very formal texts often mislead detectors.").c_str());
    } else {
        page_header(tr("Tools and plugins").c_str(),
                    tr("Extra analyses provided by plugins, such as French readability indices.").c_str());
    }
    std::vector<ToolInfo> tools;
    for (auto& tool : state.registry.tools()) {
        if (is_ai_tool(tool) == ai_page) {
            tools.push_back(std::move(tool));
        }
    }
    const bool can_manage = state.actions && state.actions->manage_models;
    if (tools.empty()) {
        if (ai_page) {
            cyui::emptyState(tr("No AI detector in this build").c_str(),
                             tr("Detectors need a CyTextLab build with the XLM-R backend.").c_str(), cyui::icon::lightbulb);
        } else {
            cyui::emptyState(tr("No tools loaded").c_str(),
                             tr("Put plugin DLLs in the plugins folder next to CyTextLab, then restart it.").c_str(),
                             cyui::icon::repair);
        }
        return;
    }
    const bool any_running = std::ranges::any_of(tools, [&](const ToolInfo& tool) {
        const auto* run = state.find_run(tool.id);
        return run && run->task.running();
    });
    {
        const cyui::ScopedDisabled disabled(any_running);
        if (cyui::iconTextButton(cyui::icon::play, trLabel(ai_page ? "Run every detector" : "Run every tool").c_str(),
                                 cyui::Variant::primary)) {
            for (const auto& tool : tools) {
                start_tool(state, analysis, tool);
            }
        }
    }
    if (ai_page && can_manage) {
        ImGui::SameLine();
        if (cyui::iconTextButton(cyui::icon::download, trLabel("Manage models…").c_str())) {
            state.actions->manage_models();
        }
    }
    cyui::space(6);

    for (const auto& tool : tools) {
        const cyui::ScopedID id(tool.id.c_str());
        const auto* run = state.find_run(tool.id);
        const bool current = run && run->revision == state.revision;
        const auto tone = run && current && !run->error.empty() ? cyui::Tone::error : cyui::Tone::neutral;
        if (cyui::beginCard("##tool", nullptr, 0.0f, tone)) {
            cyui::heading(tool.name.c_str(), 3);
            if (!tool.plugin_id.empty()) {
                ImGui::SameLine();
                cyui::badge((tool.plugin_id + " " + tool.plugin_version).c_str());
            }
            ImGui::SameLine();
            const bool running = run && run->task.running();
            const auto run_label = trLabel(run && run->output ? "Run again" : "Run");
            cyui::alignRight(cyui::buttonWidth(run_label.c_str()));
            if (running) {
                cyui::spinner("##running");
            } else if (cyui::button(run_label.c_str())) {
                start_tool(state, analysis, tool);
            }
            if (!tool.description.empty()) {
                cyui::textDim("%s", tool.description.c_str());
            }
            if (running) {
                cyui::progressBar(-1.0f, ImVec2(-1, cyui::dp(4)));
            }
            if (run && current && !run->error.empty()) {
                const bool missing_model = run->error.find("Install and verify") != std::string::npos;
                if (missing_model) {
                    cyui::callout(cyui::Tone::warning, tr("The model of this detector is not installed yet.").c_str());
                    const cyui::ScopedFont font(nullptr, 0.85f);
                    cyui::textFaint("%s", run->error.c_str());
                } else {
                    cyui::callout(cyui::Tone::error, run->error.c_str());
                }
                if (ai_page && can_manage && cyui::button(trLabel("Install the model…").c_str())) {
                    state.actions->manage_models();
                }
            }
            if (run && current && run->output) {
                cyui::divider(6);
                if (run->parsed.is_discarded() || !run->parsed.is_object()) {
                    ImGui::PushTextWrapPos(0.0f);
                    unformatted(*run->output);
                    ImGui::PopTextWrapPos();
                } else if (ai_page) {
                    ai_result(run->parsed);
                } else if (run->parsed.contains("method")) {
                    readability_result(run->parsed);
                } else {
                    json_view(run->parsed);
                }
                if (cyui::ghostButton(trLabel("Copy JSON").c_str())) {
                    ImGui::SetClipboardText(run->output->c_str());
                    cyui::notify(tr("Copied to the clipboard").c_str(), cyui::Tone::success);
                }
                if (state.actions && state.actions->save_text) {
                    ImGui::SameLine();
                    if (cyui::ghostButton(trLabel("Save JSON…").c_str())) {
                        save_text(state, *run->output, "CyTextLab-" + tool.id + ".json");
                    }
                }
            } else if (!running && (!run || !current)) {
                cyui::textFaint("%s", tr("Not run on this text yet.").c_str());
            }
        }
        cyui::endCard();
        cyui::space(6);
    }
}

} // namespace cytextlab::ui::detail
