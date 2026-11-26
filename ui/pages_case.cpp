#include "internal.hpp"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>

namespace cytextlab::ui::detail {
namespace {

int resize_string(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto& text = *static_cast<std::string*>(data->UserData);
        text.resize(static_cast<std::size_t>(data->BufTextLen));
        data->Buf = text.data();
    }
    return 0;
}

bool input_string(const char* id, std::string& value, float width, const char* hint = nullptr) {
    ImGui::SetNextItemWidth(width);
    if (hint) {
        return ImGui::InputTextWithHint(id, hint, value.data(), value.capacity() + 1, ImGuiInputTextFlags_CallbackResize,
                                        resize_string, &value);
    }
    return ImGui::InputText(id, value.data(), value.capacity() + 1, ImGuiInputTextFlags_CallbackResize, resize_string, &value);
}

bool input_multiline(const char* id, std::string& value, ImVec2 size) {
    return ImGui::InputTextMultiline(id, value.data(), value.capacity() + 1, size, ImGuiInputTextFlags_CallbackResize,
                                     resize_string, &value);
}

std::filesystem::path path_from_utf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

CaseDocument load_document(CaseDocument entry) {
    try {
        if (!entry.inline_text.empty() || entry.path.empty()) {
            entry.document = std::make_shared<const Document>(Document::from_text(entry.inline_text, {}, entry.name));
        } else if (!std::filesystem::exists(entry.path)) {
            entry.status = "missing";
            return entry;
        } else {
            entry.document = std::make_shared<const Document>(cytextlab::open_document(entry.path));
        }
        const auto& digest = entry.document->source().sha256;
        if (!entry.sha256.empty() && digest != entry.sha256) {
            entry.status = "changed";
        } else {
            entry.status.clear();
        }
        if (entry.sha256.empty()) {
            entry.sha256 = digest;
        }
        if (entry.name.empty()) {
            entry.name = entry.document->source().name;
        }
    } catch (const std::exception& error) {
        entry.status = error.what();
    }
    return entry;
}

void mark_dirty(State& state) { state.case_file.dirty = true; }

nlohmann::json to_json(const CaseFile& file) {
    const auto base = file.path.empty() ? std::filesystem::path{} : file.path.parent_path();
    auto documents = nlohmann::json::array();
    for (const auto& document : file.documents) {
        nlohmann::json entry{{"name", document.name}, {"sha256", document.sha256}, {"role", role_name(document.role)},
                             {"author", document.author}, {"note", document.note}, {"added", document.added}};
        if (!document.path.empty()) {
            std::error_code error;
            auto relative = base.empty() ? std::filesystem::path{} : std::filesystem::relative(document.path, base, error);
            entry["path"] = utf8_path(!error && !relative.empty() ? relative : document.path);
            entry["absolute_path"] = utf8_path(std::filesystem::absolute(document.path, error));
        } else {
            entry["text"] = document.inline_text;
        }
        documents.push_back(std::move(entry));
    }
    auto annotations = nlohmann::json::array();
    for (const auto& note : file.annotations) {
        annotations.push_back({{"id", note.id}, {"sha256", note.sha256}, {"document", note.document},
                               {"span", {note.span.begin, note.span.end}}, {"excerpt", note.excerpt},
                               {"verdict", verdict_name(note.verdict)}, {"note", note.note},
                               {"context", note.context}, {"created", note.created}});
    }
    return {{"format", "cytextlab-case"}, {"version", 1}, {"title", file.title}, {"reference", file.reference},
            {"examiner", file.examiner}, {"notes", file.notes}, {"created", file.created},
            {"offset_unit", "utf8_bytes"}, {"documents", std::move(documents)}, {"annotations", std::move(annotations)}};
}

int role_from(const std::string& name) {
    for (int role = 0; role < 4; ++role) {
        if (name == role_name(role)) {
            return role;
        }
    }
    return static_cast<int>(DocumentRole::other);
}

int verdict_from(const std::string& name) {
    for (int verdict = 0; verdict < 3; ++verdict) {
        if (name == verdict_name(verdict)) {
            return verdict;
        }
    }
    return 0;
}

void start_loading(State& state) {
    std::vector<CaseDocument> pending = state.case_file.documents;
    state.case_task_revision = ++state.case_file.revision;
    state.case_task.start(state.case_task_revision, [pending = std::move(pending)]() mutable {
        for (auto& entry : pending) {
            entry = load_document(std::move(entry));
        }
        return pending;
    });
}

// Opens a case document as the analyzed text and selects a span once it is analyzed.
void open_case_document(State& state, const CaseDocument& entry, std::optional<Span> reveal) {
    if (reveal) {
        state.pending_reveal = std::pair{entry.sha256, *reveal};
    }
    if (state.analysis && state.analysis->document.source().sha256 == entry.sha256) {
        if (reveal && reveal->end <= state.analysis->document.text().size()) {
            state.select(*reveal);
        }
        state.pending_reveal.reset();
        return;
    }
    if (!entry.path.empty()) {
        start_open(state, entry.path);
    } else {
        state.text = entry.inline_text;
        state.source_unsaved = false;
        state.source_name = entry.name;
        start_text_analysis(state);
    }
}

} // namespace

std::string now_text() {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
    return text;
}

std::string utf8_path(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

const char* role_name(int role) {
    static constexpr std::array names{"Questioned", "Candidate author", "Reference", "Other"};
    return names.at(static_cast<std::size_t>(std::clamp(role, 0, 3)));
}

const char* verdict_name(int verdict) {
    static constexpr std::array names{"To check", "Relevant", "False positive"};
    return names.at(static_cast<std::size_t>(std::clamp(verdict, 0, 2)));
}

cyui::Tone verdict_tone(int verdict) {
    return verdict == 1 ? cyui::Tone::warning : verdict == 2 ? cyui::Tone::neutral : cyui::Tone::info;
}

void new_case(State& state) {
    state.case_file = {};
    state.case_file.created = now_text();
    state.case_error.clear();
    state.case_selected = -1;
}

void load_case(State& state, const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("Could not read the case file");
    }
    const auto json = nlohmann::json::parse(stream);
    if (json.value("format", std::string{}) != "cytextlab-case") {
        throw std::invalid_argument("This is not a CyTextLab case file");
    }
    CaseFile file;
    file.path = path;
    file.title = json.value("title", std::string{});
    file.reference = json.value("reference", std::string{});
    file.examiner = json.value("examiner", std::string{});
    file.notes = json.value("notes", std::string{});
    file.created = json.value("created", std::string{});
    for (const auto& entry : json.value("documents", nlohmann::json::array())) {
        CaseDocument document;
        document.name = entry.value("name", std::string{});
        document.sha256 = entry.value("sha256", std::string{});
        document.role = role_from(entry.value("role", std::string{}));
        document.author = entry.value("author", std::string{});
        document.note = entry.value("note", std::string{});
        document.added = entry.value("added", std::string{});
        document.inline_text = entry.value("text", std::string{});
        if (entry.contains("path")) {
            auto candidate = path_from_utf8(entry.at("path").get<std::string>());
            if (candidate.is_relative()) {
                candidate = path.parent_path() / candidate;
            }
            std::error_code error;
            if (!std::filesystem::exists(candidate, error) && entry.contains("absolute_path")) {
                candidate = path_from_utf8(entry.at("absolute_path").get<std::string>());
            }
            document.path = candidate.lexically_normal();
        }
        file.documents.push_back(std::move(document));
    }
    for (const auto& entry : json.value("annotations", nlohmann::json::array())) {
        Annotation note;
        note.id = entry.value("id", std::uint64_t{});
        note.sha256 = entry.value("sha256", std::string{});
        note.document = entry.value("document", std::string{});
        if (entry.contains("span") && entry["span"].is_array() && entry["span"].size() == 2) {
            note.span = {entry["span"][0].get<std::size_t>(), entry["span"][1].get<std::size_t>()};
        }
        note.excerpt = entry.value("excerpt", std::string{});
        note.verdict = verdict_from(entry.value("verdict", std::string{}));
        note.note = entry.value("note", std::string{});
        note.context = entry.value("context", std::string{});
        note.created = entry.value("created", std::string{});
        file.next_id = std::max(file.next_id, note.id + 1);
        file.annotations.push_back(std::move(note));
    }
    state.case_file = std::move(file);
    state.case_error.clear();
    state.case_selected = -1;
    start_loading(state);
}

void open_case_dialog(State& state) {
    if (!state.actions || !state.actions->choose_case_file) {
        return;
    }
    if (const auto path = state.actions->choose_case_file(false, {})) {
        try {
            load_case(state, *path);
            state.go(Page::case_file);
        } catch (const std::exception& error) {
            state.case_error = error.what();
            state.go(Page::case_file);
        }
    }
}

bool save_case(State& state, bool save_as) {
    auto& file = state.case_file;
    if ((save_as || file.path.empty())) {
        if (!state.actions || !state.actions->choose_case_file) {
            return false;
        }
        const auto suggested = (file.title.empty() ? std::string("case") : file.title) + ".cytextcase";
        const auto path = state.actions->choose_case_file(true, suggested);
        if (!path) {
            return false;
        }
        file.path = *path;
    }
    if (file.created.empty()) {
        file.created = now_text();
    }
    try {
        const auto text = to_json(file).dump(2);
        std::ofstream stream(file.path, std::ios::binary);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        stream.close();
        if (!stream) {
            throw std::runtime_error("Could not write the case file");
        }
        file.dirty = false;
        cyui::notify(tr("Case file saved").c_str(), cyui::Tone::success);
        return true;
    } catch (const std::exception& error) {
        state.case_error = error.what();
        return false;
    }
}

void add_case_documents(State& state, const std::vector<std::filesystem::path>& paths, DocumentRole role) {
    std::string failures;
    for (const auto& path : paths) {
        CaseDocument entry;
        entry.path = path;
        entry.name = path.filename().string();
        entry.role = static_cast<int>(role);
        entry.added = now_text();
        if (role == DocumentRole::candidate) {
            entry.author = path.stem().string();
        }
        entry = load_document(std::move(entry));
        if (!entry.document) {
            failures += entry.name + ": " + entry.status + "\n";
            continue;
        }
        const bool duplicate = std::ranges::any_of(state.case_file.documents, [&](const CaseDocument& existing) {
            return existing.sha256 == entry.sha256 && existing.role == entry.role;
        });
        if (!duplicate) {
            state.case_file.documents.push_back(std::move(entry));
            mark_dirty(state);
        }
    }
    if (state.case_file.created.empty()) {
        state.case_file.created = now_text();
    }
    state.case_error = failures;
}

void add_current_to_case(State& state, DocumentRole role) {
    if (!state.analysis) {
        return;
    }
    const auto& document = state.analysis->document;
    const auto& digest = document.source().sha256;
    if (std::ranges::any_of(state.case_file.documents, [&](const CaseDocument& entry) { return entry.sha256 == digest; })) {
        return;
    }
    CaseDocument entry;
    entry.name = document.source().name.empty() ? tr("Pasted text") : document.source().name;
    entry.sha256 = digest;
    entry.role = static_cast<int>(role);
    entry.added = now_text();
    entry.document = std::shared_ptr<const Document>(state.analysis, &state.analysis->document);
    if (document.source().name.empty()) {
        entry.inline_text = std::string(document.text());
    } else if (!state.source_path.empty()) {
        entry.path = state.source_path;
    } else {
        entry.inline_text = std::string(document.text());
    }
    if (state.case_file.created.empty()) {
        state.case_file.created = now_text();
    }
    state.case_file.documents.push_back(std::move(entry));
    mark_dirty(state);
}

void update_case(State& state) {
    std::optional<std::vector<CaseDocument>> loaded;
    std::string failure;
    if (state.case_task.poll(state.case_file.revision, loaded, failure)) {
        if (loaded) {
            state.case_file.documents = std::move(*loaded);
        } else {
            state.case_error = failure;
        }
    }
}

void begin_annotation(State& state, Span span, std::string context) {
    if (!state.analysis) {
        return;
    }
    state.annotate_span = span;
    state.annotate_context = std::move(context);
    state.annotate_verdict = 0;
    state.annotate_note.fill('\0');
    state.annotate_open = true;
}

void annotation_dialog(State& state) {
    if (!state.annotate_open) {
        return;
    }
    if (!state.analysis || !state.annotate_span) {
        state.annotate_open = false;
        return;
    }
    const auto title = tr("Annotate the selection") + "###annotation";
    if (cyui::beginModal(title.c_str(), &state.annotate_open, 520.0f)) {
        const auto& document = state.analysis->document;
        const auto span = *state.annotate_span;
        const auto [line, column] = state.analysis->position(span.begin);
        cyui::textDim("%s  ·  %s %zu, %s %zu", document.source().name.empty() ? tr("Pasted text").c_str()
                                                                              : document.source().name.c_str(),
                      tr("Line").c_str(), line, tr("column").c_str(), column);
        ImGui::PushTextWrapPos(0.0f);
        cyui::textMono("%s", excerpt(document, span, 400).c_str());
        ImGui::PopTextWrapPos();
        cyui::space(6);
        static constexpr const char* verdicts[] = {"To check", "Relevant", "False positive"};
        cyui::segmented("##verdict", verdicts, 3, &state.annotate_verdict);
        cyui::space(4);
        ImGui::InputTextMultiline("##note", state.annotate_note.data(), state.annotate_note.size(),
                                  ImVec2(-FLT_MIN, cyui::dp(90)));
        cyui::textFaint("%s", tr("Your observation, written for the report.").c_str());
        if (cyui::modalButtons("Add annotation", "Cancel") == 1) {
            Annotation note;
            note.id = state.case_file.next_id++;
            note.sha256 = document.source().sha256;
            note.document = document.source().name.empty() ? tr("Pasted text") : document.source().name;
            note.span = span;
            note.excerpt = excerpt(document, span, 300);
            note.verdict = state.annotate_verdict;
            note.note = state.annotate_note.data();
            note.context = state.annotate_context;
            note.created = now_text();
            add_current_to_case(state, state.case_file.documents.empty() ? DocumentRole::questioned : DocumentRole::other);
            state.case_file.annotations.push_back(std::move(note));
            mark_dirty(state);
            state.combined_key = ~0ull;
            cyui::notify(tr("Annotation added to the case file").c_str(), cyui::Tone::success);
        }
        cyui::endModal();
    }
}

// ---- Case page -----------------------------------------------------------------------------------------

void draw_case(State& state) {
    auto& file = state.case_file;
    page_header(tr("Case file").c_str(),
                tr("Gather the documents of an investigation, record your observations and keep the fingerprint of "
                   "every file. The case file stores paths and SHA-256, never copies of the files.").c_str());
    const bool can_files = state.actions && state.actions->choose_case_file;
    if (cyui::iconTextButton(cyui::icon::add, trLabel("New case").c_str(), cyui::Variant::ghost)) {
        new_case(state);
    }
    ImGui::SameLine();
    {
        const cyui::ScopedDisabled disabled(!can_files);
        if (cyui::iconTextButton(cyui::icon::openFile, trLabel("Open a case…").c_str(), cyui::Variant::ghost)) {
            open_case_dialog(state);
        }
        flow(cyui::buttonWidth(trLabel("Save").c_str()) + ImGui::GetFrameHeight());
        if (cyui::iconTextButton(cyui::icon::save, trLabel("Save").c_str(), file.dirty ? cyui::Variant::primary : cyui::Variant::ghost)) {
            save_case(state, false);
        }
        flow(cyui::buttonWidth(trLabel("Save as…").c_str()));
        if (cyui::ghostButton(trLabel("Save as…").c_str())) {
            save_case(state, true);
        }
    }
    ImGui::SameLine();
    const auto where = file.path.empty() ? tr("Not saved yet") : utf8_path(file.path.filename());
    cyui::textFaint("%s", where.c_str());
    if (!file.path.empty()) {
        cyui::tooltip(utf8_path(file.path).c_str());
    }
    if (file.dirty) {
        ImGui::SameLine();
        cyui::badge(tr("Unsaved changes").c_str(), cyui::Tone::warning);
    }
    if (!state.case_error.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        cyui::callout(cyui::Tone::error, state.case_error.c_str());
        ImGui::PopTextWrapPos();
    }
    if (state.case_task.running()) {
        cyui::spinner("##case_loading");
        ImGui::SameLine();
        cyui::textDim("%s", tr("Loading and verifying the documents…").c_str());
    }
    cyui::space(4);

    if (cyui::beginCard("##case_identity", tr("Investigation").c_str())) {
        if (cyui::beginProperties("##case_props", 140.0f)) {
            cyui::property(tr("Title").c_str());
            if (input_string("##title", file.title, -FLT_MIN, tr("Name of the investigation").c_str())) {
                mark_dirty(state);
            }
            cyui::property(tr("Reference").c_str());
            if (input_string("##reference", file.reference, -FLT_MIN, tr("Case or request number").c_str())) {
                mark_dirty(state);
            }
            cyui::property(tr("Examiner").c_str());
            if (input_string("##examiner", file.examiner, -FLT_MIN)) {
                mark_dirty(state);
            }
            cyui::property(tr("Opened").c_str());
            unformatted(file.created.empty() ? "—" : file.created);
            cyui::endProperties();
        }
        cyui::textDim("%s", tr("Notes").c_str());
        if (input_multiline("##notes", file.notes, ImVec2(-FLT_MIN, cyui::dp(80)))) {
            mark_dirty(state);
        }
    }
    cyui::endCard();
    cyui::space(6);

    const auto documents_title = tr("Documents") + " (" + std::to_string(file.documents.size()) + ")";
    if (cyui::beginCard("##case_documents", documents_title.c_str())) {
        {
            const cyui::ScopedDisabled disabled(!state.actions || !state.actions->choose_documents);
            if (cyui::iconTextButton(cyui::icon::add, trLabel("Add documents…").c_str(), cyui::Variant::primary)) {
                add_case_documents(state, state.actions->choose_documents(), DocumentRole::other);
            }
        }
        ImGui::SameLine();
        {
            const cyui::ScopedDisabled disabled(!state.analysis);
            if (cyui::button(trLabel("Add the current document").c_str())) {
                add_current_to_case(state, file.documents.empty() ? DocumentRole::questioned : DocumentRole::other);
            }
        }
        if (file.documents.empty()) {
            cyui::textFaint("%s", tr("No document yet. Mark the questioned text, candidate authors' samples and "
                                     "reference texts with their role.").c_str());
        } else if (ImGui::BeginTable("##case_docs", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                                           ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn(tr("Document").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.4f);
            ImGui::TableSetupColumn(tr("Role").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(150));
            ImGui::TableSetupColumn(tr("Author").c_str(), ImGuiTableColumnFlags_WidthStretch, 0.9f);
            ImGui::TableSetupColumn(tr("Words").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(64));
            ImGui::TableSetupColumn("SHA-256", ImGuiTableColumnFlags_WidthFixed, cyui::dp(110));
            ImGui::TableSetupColumn(tr("Integrity").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(110));
            ImGui::TableSetupColumn("##actions", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight() * 3.6f);
            ImGui::TableHeadersRow();
            std::optional<std::size_t> remove;
            std::vector<std::string> roles;
            std::vector<const char*> role_labels;
            for (int role = 0; role < 4; ++role) {
                roles.push_back(tr(role_name(role)));
            }
            for (const auto& role : roles) {
                role_labels.push_back(role.c_str());
            }
            for (std::size_t index = 0; index < file.documents.size(); ++index) {
                auto& entry = file.documents[index];
                const cyui::ScopedID id(static_cast<int>(index));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool current = state.analysis && state.analysis->document.source().sha256 == entry.sha256;
                if (current) {
                    cyui::statusDot(cyui::palette().accent, tr("Document being analyzed").c_str());
                    ImGui::SameLine();
                }
                unformatted(entry.name);
                if (!entry.path.empty()) {
                    cyui::tooltip(utf8_path(entry.path).c_str());
                }
                ImGui::TableNextColumn();
                if (cyui::combo("##role", &entry.role, role_labels.data(), 4, -FLT_MIN)) {
                    mark_dirty(state);
                }
                ImGui::TableNextColumn();
                if (input_string("##author", entry.author, -FLT_MIN, tr("Author or source").c_str())) {
                    mark_dirty(state);
                }
                ImGui::TableNextColumn();
                unformatted(entry.document ? format_count(entry.document->tokens().size()) : std::string("—"));
                ImGui::TableNextColumn();
                cyui::textMono("%s…", entry.sha256.substr(0, 10).c_str());
                cyui::tooltip(entry.sha256.c_str());
                ImGui::TableNextColumn();
                if (entry.status.empty() && entry.document) {
                    cyui::badge(tr("Verified").c_str(), cyui::Tone::success);
                    cyui::tooltip(tr("The file still has the SHA-256 recorded in the case.").c_str());
                } else if (entry.status == "changed") {
                    cyui::badge(tr("Modified").c_str(), cyui::Tone::error);
                    cyui::tooltip(tr("The file changed since it was added: its SHA-256 differs.").c_str());
                } else if (entry.status == "missing") {
                    cyui::badge(tr("Missing").c_str(), cyui::Tone::error);
                } else if (!entry.status.empty()) {
                    cyui::badge(tr("Unreadable").c_str(), cyui::Tone::error);
                    cyui::tooltip(entry.status.c_str());
                } else {
                    cyui::badge(tr("Pending").c_str());
                }
                ImGui::TableNextColumn();
                {
                    const cyui::ScopedDisabled disabled(!entry.document);
                    if (cyui::iconButton(cyui::icon::view, tr("Analyze this document").c_str())) {
                        open_case_document(state, entry, std::nullopt);
                        state.go(Page::overview);
                    }
                    ImGui::SameLine(0, cyui::dp(2));
                    if (cyui::iconButton(cyui::icon::copy, tr("Compare with the analyzed document (document B)").c_str()) &&
                        entry.document) {
                        state.comparison = std::make_shared<const Comparison>(Comparison{*entry.document});
                        state.comparison_name = entry.name;
                        ++state.comparison_revision;
                        state.viewer_right = {};
                        start_comparison(state);
                        state.go(Page::comparison);
                    }
                }
                ImGui::SameLine(0, cyui::dp(2));
                if (cyui::iconButton(cyui::icon::trash, tr("Remove from the case (the file is kept)").c_str())) {
                    remove = index;
                }
            }
            ImGui::EndTable();
            if (remove) {
                file.documents.erase(file.documents.begin() + static_cast<std::ptrdiff_t>(*remove));
                mark_dirty(state);
            }
        }
    }
    cyui::endCard();
    cyui::space(6);

    const auto annotations_title = tr("Annotations") + " (" + std::to_string(file.annotations.size()) + ")";
    if (cyui::beginCard("##case_annotations", annotations_title.c_str())) {
        if (file.annotations.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            cyui::textFaint("%s", tr("Select a passage in the document viewer, then right-click it and choose Annotate "
                                     "the selection. Annotations go into the expert report.").c_str());
            ImGui::PopTextWrapPos();
        } else if (ImGui::BeginTable("##notes_table", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn(tr("Verdict").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(150));
            ImGui::TableSetupColumn(tr("Document").c_str(), ImGuiTableColumnFlags_WidthStretch, 0.7f);
            ImGui::TableSetupColumn(tr("Excerpt").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.2f);
            ImGui::TableSetupColumn(tr("Note").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.2f);
            ImGui::TableSetupColumn("##delete", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight() * 2.3f);
            ImGui::TableHeadersRow();
            std::optional<std::size_t> remove;
            std::vector<std::string> verdicts;
            std::vector<const char*> verdict_labels;
            for (int verdict = 0; verdict < 3; ++verdict) {
                verdicts.push_back(tr(verdict_name(verdict)));
            }
            for (const auto& verdict : verdicts) {
                verdict_labels.push_back(verdict.c_str());
            }
            for (std::size_t index = 0; index < file.annotations.size(); ++index) {
                auto& note = file.annotations[index];
                const cyui::ScopedID id(static_cast<int>(note.id));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (cyui::combo("##verdict", &note.verdict, verdict_labels.data(), 3, -FLT_MIN)) {
                    mark_dirty(state);
                }
                ImGui::TableNextColumn();
                unformatted(note.document);
                if (!note.context.empty()) {
                    cyui::textFaint("%s", tr(note.context.c_str()).c_str());
                }
                ImGui::TableNextColumn();
                ImGui::PushTextWrapPos(0.0f);
                cyui::textDim("%s", note.excerpt.c_str());
                ImGui::PopTextWrapPos();
                ImGui::TableNextColumn();
                if (input_string("##note", note.note, -FLT_MIN, tr("Observation").c_str())) {
                    mark_dirty(state);
                }
                ImGui::TableNextColumn();
                if (cyui::iconButton(cyui::icon::search, tr("Show in the document").c_str())) {
                    const auto found = std::ranges::find(file.documents, note.sha256, &CaseDocument::sha256);
                    if (state.analysis && state.analysis->document.source().sha256 == note.sha256) {
                        state.editing = false;
                        state.go(Page::source);
                        state.select(note.span);
                    } else if (found != file.documents.end()) {
                        open_case_document(state, *found, note.span);
                        state.editing = false;
                        state.go(Page::source);
                    } else {
                        state.case_error = tr("The annotated document is not in the case file any more.");
                    }
                }
                ImGui::SameLine(0, cyui::dp(2));
                if (cyui::iconButton(cyui::icon::trash, tr("Delete the annotation").c_str())) {
                    remove = index;
                }
            }
            ImGui::EndTable();
            if (remove) {
                file.annotations.erase(file.annotations.begin() + static_cast<std::ptrdiff_t>(*remove));
                mark_dirty(state);
                state.combined_key = ~0ull;
            }
        }
    }
    cyui::endCard();
}

// ---- Author attribution ------------------------------------------------------------------------------

void draw_attribution(State& state, const Analysis& analysis) {
    page_header(tr("Author attribution").c_str(),
                tr("Compare the analyzed text with writing samples of candidate authors. Burrows's Delta measures how "
                   "differently each candidate uses the most frequent words: the lower, the closer.").c_str());
    std::map<std::string, std::vector<const CaseDocument*>> authors;
    for (const auto& entry : state.case_file.documents) {
        if (entry.role == static_cast<int>(DocumentRole::candidate) && entry.document &&
            entry.sha256 != analysis.document.source().sha256) {
            authors[entry.author.empty() ? entry.name : entry.author].push_back(&entry);
        }
    }
    {
        const cyui::ScopedDisabled disabled(!state.actions || !state.actions->choose_documents);
        if (cyui::iconTextButton(cyui::icon::add, trLabel("Add samples of a candidate author…").c_str())) {
            add_case_documents(state, state.actions->choose_documents(), DocumentRole::candidate);
            state.attribution.reset();
        }
    }
    cyui::tooltip(tr("Each file is added to the case file as a candidate sample, with its file name as author. Rename "
                     "the author in the case file to group several samples.").c_str());
    ImGui::SameLine();
    if (cyui::ghostButton(trLabel("Open the case file").c_str())) {
        state.go(Page::case_file);
    }

    if (ImGui::BeginTable("##authors", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn(tr("Candidate author").c_str(), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("Samples").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(80));
        ImGui::TableSetupColumn(tr("Words").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(90));
        ImGui::TableHeadersRow();
        for (const auto& [author, samples] : authors) {
            std::size_t words{};
            for (const auto* sample : samples) {
                words += sample->document->tokens().size();
            }
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            unformatted(author);
            ImGui::TableNextColumn();
            unformatted(std::to_string(samples.size()));
            ImGui::TableNextColumn();
            unformatted(format_count(words));
        }
        ImGui::EndTable();
    }
    if (authors.size() < 2) {
        cyui::callout(cyui::Tone::info, tr("Add samples of at least two candidate authors (role \"Candidate author\" in "
                                           "the case file). Several thousand words per author give steadier results.").c_str());
        return;
    }
    cyui::textDim("%s", tr("Most frequent words used").c_str());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(cyui::dp(160));
    ImGui::SliderInt("##mfw", &state.attribution_words, 30, 500);
    ImGui::SameLine();
    const bool running = state.attribution_task.running();
    if (running) {
        cyui::spinner("##attribution_spinner");
    } else if (cyui::primaryButton(trLabel(state.attribution ? "Compare again" : "Compare the authors").c_str())) {
        std::vector<std::shared_ptr<const Document>> keep;
        std::vector<AttributionCandidate> candidates;
        for (const auto& [author, samples] : authors) {
            AttributionCandidate candidate{author, {}};
            for (const auto* sample : samples) {
                keep.push_back(sample->document);
                candidate.samples.push_back(sample->document.get());
            }
            candidates.push_back(std::move(candidate));
        }
        state.attribution_revision = state.revision * 7919u + state.case_file.documents.size();
        state.attribution_task.start(state.attribution_revision,
            [questioned = state.analysis, keep = std::move(keep), candidates = std::move(candidates),
             words = static_cast<std::size_t>(state.attribution_words)] {
                return attribute_author(questioned->document, candidates, words);
            });
    }
    if (!state.attribution_error.empty()) {
        cyui::callout(cyui::Tone::error, state.attribution_error.c_str());
    }
    if (!state.attribution) {
        return;
    }
    const auto& result = *state.attribution;
    cyui::space(4);
    for (const auto& warning : result.warnings) {
        cyui::callout(cyui::Tone::warning, tr(warning.c_str()).c_str());
    }
    double largest = 0;
    for (const auto& score : result.ranking) {
        largest = std::max(largest, score.delta.value_or(0.0));
    }
    const auto& p = cyui::palette();
    if (ImGui::BeginTable("##ranking", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
        ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, cyui::dp(36));
        ImGui::TableSetupColumn(tr("Candidate author").c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn("Delta", ImGuiTableColumnFlags_WidthFixed, cyui::dp(70));
        ImGui::TableSetupColumn("##bar", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("Cosine distance").c_str(), ImGuiTableColumnFlags_WidthFixed, cyui::dp(120));
        ImGui::TableHeadersRow();
        for (std::size_t index = 0; index < result.ranking.size(); ++index) {
            const auto& score = result.ranking[index];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            unformatted(std::to_string(index + 1));
            ImGui::TableNextColumn();
            unformatted(score.label);
            if (index == 0 && score.delta) {
                ImGui::SameLine();
                cyui::badge(tr("Closest").c_str(), cyui::Tone::accent);
            }
            ImGui::TableNextColumn();
            char value[32];
            std::snprintf(value, sizeof(value), "%.3f", score.delta.value_or(0.0));
            unformatted(score.delta ? value : "—");
            ImGui::TableNextColumn();
            inline_bar(largest > 0 ? static_cast<float>(score.delta.value_or(0.0) / largest) : 0.0f,
                       ImGui::GetContentRegionAvail().x, index == 0 ? p.accent : p.accentDim);
            ImGui::TableNextColumn();
            std::snprintf(value, sizeof(value), "%.3f", score.cosine_distance.value_or(0.0));
            unformatted(score.cosine_distance ? value : "—");
        }
        ImGui::EndTable();
    }
    ImGui::PushTextWrapPos(0.0f);
    cyui::textFaint("%s", tr("The ranking is relative: the true author may be absent from the candidates. Compare "
                             "texts of the same genre and period, and treat the result as one indication among others.").c_str());
    ImGui::PopTextWrapPos();
    if (cyui::beginSection((tr("Words used for the comparison") + " (" + std::to_string(result.features.size()) + ")").c_str(), false)) {
        std::string list;
        for (const auto& word : result.features) {
            if (!list.empty()) {
                list += ", ";
            }
            list += word;
        }
        ImGui::PushTextWrapPos(0.0f);
        cyui::textDim("%s", list.c_str());
        ImGui::PopTextWrapPos();
        cyui::endSection();
    }
}

} // namespace cytextlab::ui::detail
