#include "cytextlab/ui.hpp"

#include "cytextlab/corpus.hpp"
#include "cytextlab/report.hpp"

#include <cyui/Core.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <future>
#include <stdexcept>
#include <utility>

namespace cytextlab::ui {
namespace {

using cyui::tr;
using cyui::trLabel;

int resize_editor(ImGuiInputTextCallbackData* data) {
    auto& text = *static_cast<std::string*>(data->UserData);
    text.resize(static_cast<std::size_t>(data->BufTextLen));
    data->Buf = text.data();
    return 0;
}

void unformatted(std::string_view text) {
    if (!text.empty()) {
        ImGui::TextUnformatted(text.data(), text.data() + text.size());
    }
}

struct Analysis {
    explicit Analysis(Document input)
        : document(std::move(input)), stats(statistics(document)), words(frequencies(document, {1, 100, {}, false})),
          findings(inspect_unicode(document)) {}

    Document document;
    TextStatistics stats;
    std::vector<Frequency> words;
    std::vector<UnicodeFinding> findings;
};

void overview(const Analysis& analysis) {
    const auto& stats = analysis.stats;
    if (ImGui::BeginTable("summary", 3, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        for (const auto& [label, count] : std::array{
                 std::pair{"Words", stats.words}, std::pair{"Sentences", stats.sentences},
                 std::pair{"Paragraphs", stats.paragraphs}}) {
            ImGui::TableNextColumn();
            cyui::textDim("%s", tr(label).c_str());
            cyui::heading(std::to_string(count).c_str(), 1);
        }
        ImGui::EndTable();
    }
    cyui::divider();
    if (cyui::beginProperties("overview")) {
        cyui::property(tr("Unique words").c_str());
        ImGui::Text("%zu", stats.unique_words);
        cyui::property(tr("Mean sentence length").c_str());
        ImGui::Text("%.2f", stats.sentence_lengths.mean);
        cyui::property(tr("Unicode findings").c_str());
        ImGui::Text("%zu", analysis.findings.size());
        cyui::property("SHA-256");
        const auto& digest = analysis.document.source().sha256;
        cyui::textMono("%.16s…", digest.c_str());
        cyui::tooltip(digest.c_str());
        cyui::endProperties();
    }
}

void frequencies_view(const Analysis& analysis) {
    if (analysis.words.empty()) {
        cyui::textDim("%s", tr("No words in the source.").c_str());
        return;
    }
    if (ImGui::BeginTable("frequencies", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn(tr("Term").c_str());
        ImGui::TableSetupColumn(tr("Count").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(76));
        ImGui::TableSetupColumn(tr("Per thousand").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(108));
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        for (const auto& row : analysis.words) {
            ImGui::TableNextColumn();
            unformatted(row.term);
            ImGui::TableNextColumn();
            ImGui::Text("%zu", row.count);
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", row.per_thousand);
        }
        ImGui::EndTable();
    }
}

void structure_view(const Analysis& analysis) {
    static constexpr std::array kinds{"Paragraph", "Heading", "List item", "Quotation", "Code"};
    if (ImGui::BeginTable("structure", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn(tr("Block").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(110));
        ImGui::TableSetupColumn(tr("UTF-8 byte range").c_str());
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(analysis.document.blocks().size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& block = analysis.document.blocks()[static_cast<std::size_t>(i)];
                ImGui::TableNextColumn();
                unformatted(tr(kinds.at(static_cast<std::size_t>(block.kind))));
                ImGui::TableNextColumn();
                ImGui::Text("%zu–%zu", block.span.begin, block.span.end);
            }
        }
        ImGui::EndTable();
    }
}

void unicode_view(const Analysis& analysis) {
    static constexpr std::array kinds{"Control", "Bidirectional control", "Invisible", "Unusual space", "Mixed scripts", "Confusable"};
    if (analysis.findings.empty()) {
        cyui::textDim("%s", tr("No Unicode findings.").c_str());
        return;
    }
    if (ImGui::BeginTable("unicode", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn(tr("Finding").c_str());
        ImGui::TableSetupColumn(tr("Code point").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(95));
        ImGui::TableSetupColumn(tr("Byte offset").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(95));
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(analysis.findings.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& finding = analysis.findings[static_cast<std::size_t>(i)];
                ImGui::TableNextColumn();
                unformatted(tr(kinds.at(static_cast<std::size_t>(finding.kind))));
                ImGui::TableNextColumn();
                ImGui::Text("U+%04X", static_cast<unsigned>(finding.code_point));
                ImGui::TableNextColumn();
                ImGui::Text("%zu", finding.span.begin);
            }
        }
        ImGui::EndTable();
    }
}

} // namespace

struct Workspace::Impl {
    explicit Impl(const ToolRegistry& registry) : registry(registry) {}

    void clear_analysis() {
        analysis.reset();
        result.clear();
        tool_error.clear();
        ++revision;
    }

    void update_tools() {
        if (!job.valid() || job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        try {
            auto output = job.get();
            if (job_revision == revision) {
                result = std::move(output);
            }
        } catch (const std::exception& error) {
            if (job_revision == revision) {
                tool_error = error.what();
            }
        }
    }

    void draw_tools(const std::shared_ptr<const Analysis>& snapshot) {
        const auto tools = registry.tools();
        if (tools.empty()) {
            cyui::emptyState(tr("No tools loaded").c_str(), tr("Load analysis plugins in the host application.").c_str());
            return;
        }
        auto selected = std::ranges::find(tools, selected_tool, &ToolInfo::id);
        if (selected == tools.end()) {
            selected = tools.begin();
            selected_tool = selected->id;
        }
        {
            const cyui::ScopedDisabled disabled(job.valid());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##tool", selected->name.c_str())) {
                for (const auto& item : tools) {
                    const cyui::ScopedID id(item.id.c_str());
                    if (ImGui::Selectable(item.name.c_str(), item.id == selected_tool)) {
                        selected_tool = item.id;
                        result.clear();
                        tool_error.clear();
                    }
                }
                ImGui::EndCombo();
            }
        }
        selected = std::ranges::find(tools, selected_tool, &ToolInfo::id);
        cyui::textDim("%s", selected->description.c_str());
        if (job.valid()) {
            cyui::progressBar(-1, {}, tr("Running tool…").c_str());
        } else if (cyui::button(trLabel("Run tool").c_str())) {
            result.clear();
            tool_error.clear();
            job_revision = revision;
            job = std::async(std::launch::async, [this, snapshot, tool = selected_tool] {
                return registry.run(tool, snapshot->document);
            });
        }
        if (!tool_error.empty()) {
            cyui::callout(cyui::Tone::error, tool_error.c_str());
        }
        if (!result.empty()) {
            if (cyui::ghostButton(trLabel("Copy result").c_str())) {
                ImGui::SetClipboardText(result.c_str());
            }
            ImGui::PushTextWrapPos(0);
            unformatted(result);
            ImGui::PopTextWrapPos();
        }
    }

    const ToolRegistry& registry;
    std::string text;
    DocumentOptions options;
    std::string source_name;
    std::string error;
    std::shared_ptr<const Analysis> analysis;
    std::string selected_tool;
    std::string result;
    std::string tool_error;
    std::size_t revision{};
    std::size_t job_revision{};
    std::future<std::string> job;
};

void register_translations() {
    cyui::registerTranslations("fr", {
        {"Open file", "Ouvrir un fichier"}, {"Analyze", "Analyser"}, {"Save JSON report", "Enregistrer le rapport JSON"},
        {"Report saved", "Rapport enregistré"}, {"Source text", "Texte source"}, {"Paste or open a text file.", "Collez du texte ou ouvrez un fichier."},
        {"Edited text", "Texte modifié"}, {"Analysis", "Analyse"}, {"Analyze a text", "Analyser un texte"},
        {"Run the analysis to see statistics, words and structure.", "Lancez l’analyse pour consulter les statistiques, les mots et la structure."},
        {"Overview", "Synthèse"}, {"Words", "Mots"}, {"Sentences", "Phrases"}, {"Paragraphs", "Paragraphes"},
        {"Unique words", "Mots distincts"}, {"Mean sentence length", "Longueur moyenne des phrases"},
        {"Unicode findings", "Observations Unicode"}, {"Frequencies", "Fréquences"}, {"Term", "Terme"}, {"Count", "Occurrences"},
        {"Per thousand", "Pour mille"}, {"No words in the source.", "Aucun mot dans le texte source."},
        {"Structure", "Structure"}, {"Block", "Bloc"}, {"UTF-8 byte range", "Intervalle d’octets UTF-8"},
        {"Paragraph", "Paragraphe"}, {"Heading", "Titre"}, {"List item", "Élément de liste"}, {"Quotation", "Citation"},
        {"No Unicode findings.", "Aucune observation Unicode."}, {"Finding", "Observation"},
        {"Code point", "Point de code"}, {"Byte offset", "Position en octets"}, {"Control", "Caractère de contrôle"},
        {"Bidirectional control", "Contrôle bidirectionnel"}, {"Invisible", "Invisible"}, {"Unusual space", "Espace inhabituel"},
        {"Mixed scripts", "Écritures mélangées"}, {"Confusable", "Caractère similaire"}, {"Tools", "Outils"},
        {"No tools loaded", "Aucun outil chargé"}, {"Load analysis plugins in the host application.", "Chargez des plugins dans l’application hôte."},
        {"Run tool", "Exécuter l’outil"}, {"Running tool…", "Analyse en cours…"}, {"Copy result", "Copier le résultat"},
    });
}

Workspace::Workspace(const ToolRegistry& tools) : impl_(std::make_unique<Impl>(tools)) {}
Workspace::~Workspace() = default;

void Workspace::set_text(std::string text, DocumentOptions options) {
    impl_->clear_analysis();
    impl_->text = std::move(text);
    impl_->options = std::move(options);
    impl_->source_name.clear();
    impl_->error.clear();
}

void Workspace::open_document(const std::filesystem::path& path, DocumentOptions options) {
    auto loaded = std::make_shared<Analysis>(Document::from_file(path, options));
    std::string text(loaded->document.text());
    std::string name = loaded->document.source().name;
    set_text(std::move(text), std::move(options));
    impl_->source_name = std::move(name);
    impl_->analysis = std::move(loaded);
}

void Workspace::analyze() {
    if (!impl_->analysis) {
        impl_->analysis = std::make_shared<Analysis>(Document::from_text(impl_->text, impl_->options));
    }
    impl_->error.clear();
}

const Document* Workspace::analyzed_document() const noexcept {
    return impl_->analysis ? &impl_->analysis->document : nullptr;
}

std::string Workspace::report() const {
    if (!impl_->analysis) {
        throw std::logic_error("Analyze the source text before exporting");
    }
    return report_json(impl_->analysis->document);
}

void Workspace::draw(const WorkspaceActions& actions) {
    auto& state = *impl_;
    const cyui::ScopedID instance(this);
    state.update_tools();
    try {
        if (actions.choose_document) {
            if (cyui::iconButton(cyui::icon::folder, tr("Open file").c_str())) {
                if (const auto path = actions.choose_document()) {
                    DocumentOptions options = state.options;
                    options.format = path->extension() == ".md" || path->extension() == ".markdown" ?
                        TextFormat::markdown : TextFormat::plain;
                    open_document(*path, std::move(options));
                }
            }
            ImGui::SameLine();
        }
        {
            const cyui::ScopedDisabled disabled(state.text.empty());
            if (cyui::primaryButton(trLabel("Analyze").c_str())) {
                analyze();
            }
        }
        if (actions.save_report) {
            ImGui::SameLine();
            const cyui::ScopedDisabled disabled(!state.analysis);
            if (cyui::iconButton(cyui::icon::save, tr("Save JSON report").c_str()) && actions.save_report(report())) {
                cyui::notify(tr("Report saved").c_str(), cyui::Tone::success);
            }
        }
    } catch (const std::exception& error) {
        state.error = error.what();
    }
    if (!state.error.empty()) {
        cyui::callout(cyui::Tone::error, state.error.c_str());
    }
    cyui::divider();

    if (ImGui::BeginTable("panes", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                         ImVec2(0, ImGui::GetContentRegionAvail().y))) {
        ImGui::TableSetupColumn("source", ImGuiTableColumnFlags_WidthStretch, 1.06f);
        ImGui::TableSetupColumn("analysis", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableNextColumn();
        cyui::sectionTitle(tr("Source text").c_str());
        const auto source_caption = state.source_name.empty() ?
            tr(state.text.empty() ? "Paste or open a text file." : "Edited text") : state.source_name;
        cyui::textDim("%s", source_caption.c_str());
        const float remaining = ImGui::GetContentRegionAvail().y;
        if (ImGui::InputTextMultiline("##source", state.text.data(), state.text.capacity() + 1,
                ImVec2(-FLT_MIN, std::max(cyui::dp(100), remaining - cyui::dp(8))),
                ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AllowTabInput, resize_editor, &state.text)) {
            state.clear_analysis();
            state.source_name.clear();
            state.error.clear();
        }

        ImGui::TableNextColumn();
        if (ImGui::BeginChild("results")) {
            cyui::sectionTitle(tr("Analysis").c_str());
            if (const auto analysis = state.analysis) {
                if (ImGui::BeginTabBar("analysis_tabs")) {
                    if (ImGui::BeginTabItem(trLabel("Overview").c_str())) {
                        overview(*analysis);
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem(trLabel("Frequencies").c_str())) {
                        frequencies_view(*analysis);
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem(trLabel("Structure").c_str())) {
                        structure_view(*analysis);
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem(trLabel("Unicode").c_str())) {
                        unicode_view(*analysis);
                        ImGui::EndTabItem();
                    }
                    if (ImGui::BeginTabItem(trLabel("Tools").c_str())) {
                        state.draw_tools(analysis);
                        ImGui::EndTabItem();
                    }
                    ImGui::EndTabBar();
                }
            } else {
                cyui::emptyState(tr("Analyze a text").c_str(),
                                 tr("Run the analysis to see statistics, words and structure.").c_str(), cyui::icon::document);
            }
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
}

} // namespace cytextlab::ui
