#include "cytextlab/ui.hpp"

#include <SDL3/SDL.h>
#include <cyui/Core.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
namespace ui = cytextlab::ui;
using ui::WorkspaceCommand;

volatile std::sig_atomic_t close_requested{};
void request_close(int) { close_requested = 1; }

struct Desktop {
    SDL_Window* window{};
    SDL_Renderer* renderer{};
    bool platform_ready{};
    bool renderer_ready{};

    ~Desktop() {
        if (renderer_ready) ImGui_ImplSDLRenderer3_Shutdown();
        if (platform_ready) ImGui_ImplSDL3_Shutdown();
        if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
        if (renderer) SDL_DestroyRenderer(renderer);
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
    }

    void start(bool smoke) {
        if (!SDL_Init(SDL_INIT_VIDEO) ||
            !SDL_CreateWindowAndRenderer("CyTextLab", 1280, 800,
                SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                (smoke ? SDL_WINDOW_HIDDEN : 0), &window, &renderer)) {
            throw std::runtime_error(SDL_GetError());
        }
        SDL_SetRenderVSync(renderer, 1);
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        platform_ready = ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
        renderer_ready = platform_ready && ImGui_ImplSDLRenderer3_Init(renderer);
        if (!renderer_ready) throw std::runtime_error("Cannot initialize the ImGui SDL backend");
    }
};

std::string shell_argument(std::string_view value) {
    std::string quoted = "'";
    for (const char c : value) {
        if (c == '\'') quoted += "'\\''";
        else quoted += c;
    }
    return quoted + "'";
}

std::vector<fs::path> choose_files(bool save = false, std::string_view suggested = {}, bool multiple = false) {
    std::string command = "zenity --file-selection";
    if (save) command += " --save --confirm-overwrite --filename=" + shell_argument(suggested);
    if (multiple) command += " --multiple --separator=" + shell_argument("\x1f");
    auto* process = popen(command.c_str(), "r");
    if (!process) throw std::runtime_error("Cannot start the file chooser");
    std::string output;
    char buffer[4096];
    while (const auto size = std::fread(buffer, 1, sizeof(buffer), process)) output.append(buffer, size);
    const int status = pclose(process);
    if (status == 256) return {};
    if (status != 0) throw std::runtime_error("The Zenity file chooser is unavailable");
    if (!output.empty() && output.back() == '\n') output.pop_back();
    std::vector<fs::path> files;
    std::size_t at = 0;
    while (at < output.size()) {
        const auto end = output.find('\x1f', at);
        files.emplace_back(output.substr(at, end == std::string::npos ? end : end - at));
        if (end == std::string::npos) break;
        at = end + 1;
    }
    return files;
}

std::optional<fs::path> choose_file(bool save = false, std::string_view suggested = {}) {
    auto paths = choose_files(save, suggested);
    if (paths.empty()) return std::nullopt;
    return paths.front();
}

bool save_file(std::string_view text, std::string_view name) {
    const auto path = choose_file(true, name);
    if (!path) return false;
    std::ofstream output(*path, std::ios::binary);
    output.exceptions(std::ios::failbit | std::ios::badbit);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    return true;
}

void open_manual(const fs::path& path) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string url = "file://";
    for (unsigned char c : path.native()) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            url += static_cast<char>(c);
        } else {
            url += '%';
            url += hex[c >> 4];
            url += hex[c & 15];
        }
    }
    url += cyui::locale() == "fr" ? "#/fr/overview" : "#/en/overview";
    if (!SDL_OpenURL(url.c_str())) cyui::notify(SDL_GetError(), cyui::Tone::error);
}

void open_path(ui::Workspace& workspace, const fs::path& path) {
    if (path.extension() == ".cytextcase") workspace.open_case(path);
    else workspace.open_document(path, {std::string(cyui::locale())});
}

pid_t launch_engine(const fs::path& path, std::vector<std::string> arguments) {
    std::string executable = path.string();
    std::vector<char*> argv{executable.data()};
    for (auto& argument : arguments) argv.push_back(argument.data());
    argv.push_back(nullptr);
    pid_t child{};
    return posix_spawn(&child, executable.c_str(), nullptr, nullptr, argv.data(), environ) == 0 ? child : -1;
}

int wait_for_engine(pid_t child) {
    if (child < 0) return -1;
    int status{};
    pid_t result;
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);
    return result == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

struct Updates {
    fs::path engine;
    pid_t window{-1};
    pid_t confirmation{-1};

    void open(bool rollback = false) {
        if (window > 0 && waitpid(window, nullptr, WNOHANG) == 0) return;
        std::vector<std::string> args = rollback
            ? std::vector<std::string>{"startup"} : std::vector<std::string>{"update", "ui"};
        args.insert(args.end(), {"--wait-pid", std::to_string(getpid()), "--relaunch"});
        window = launch_engine(engine / "cyinstall-ui", std::move(args));
        if (window < 0 && !rollback) cyui::notify(cyui::tr("Cannot open CyInstaller").c_str(), cyui::Tone::error);
    }

    bool available() const { return fs::is_regular_file(engine / "cyinstall-ui"); }
};

void menu(ui::Workspace& workspace, const fs::path& manual, Updates& updates, bool& quit) {
    using cyui::trLabel;
    if (!ImGui::BeginMenuBar()) return;
    const auto item = [&](const char* label, const char* key, WorkspaceCommand command) {
        if (ImGui::MenuItem(trLabel(label).c_str(), key)) workspace.command(command);
    };
    if (ImGui::BeginMenu(trLabel("File").c_str())) {
        item("Open a document�", "Ctrl+O", WorkspaceCommand::open_document);
        item("Paste text as a new document", "Ctrl+Shift+V", WorkspaceCommand::paste_text);
        ImGui::Separator();
        item("New case", nullptr, WorkspaceCommand::new_case);
        item("Open a case�", nullptr, WorkspaceCommand::open_case);
        item("Save the case", "Ctrl+Shift+S", WorkspaceCommand::save_case);
        item("Save the case as�", nullptr, WorkspaceCommand::save_case_as);
        item("Add documents to the case�", nullptr, WorkspaceCommand::add_to_case);
        ImGui::Separator();
        item("Open document B for comparison�", nullptr, WorkspaceCommand::open_comparison);
        item("Save the JSON report�", "Ctrl+S", WorkspaceCommand::save_report);
        item("Export the expert report (HTML)�", "Ctrl+P", WorkspaceCommand::export_report);
        if (ImGui::MenuItem(trLabel("Quit").c_str())) quit = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(trLabel("View").c_str())) {
        for (const auto* language : {"en", "fr"}) {
            if (ImGui::MenuItem(language[0] == 'f' ? "Fran�ais" : "English", nullptr,
                                cyui::locale() == language)) cyui::setLocale(language);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(trLabel("Help").c_str())) {
        if (ImGui::MenuItem(trLabel("Manual").c_str(), "F1", false, fs::is_regular_file(manual))) open_manual(manual);
        if (ImGui::MenuItem(trLabel("Check for updates�").c_str(), nullptr, false, updates.available())) updates.open();
        ImGui::EndMenu();
    }
    ImGui::EndMenuBar();
}

void frame_shortcuts(ui::Workspace& workspace, const fs::path& manual) {
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O)) workspace.command(WorkspaceCommand::open_document);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_V)) workspace.command(WorkspaceCommand::paste_text);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S)) workspace.command(WorkspaceCommand::save_report);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S)) workspace.command(WorkspaceCommand::save_case);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_P)) workspace.command(WorkspaceCommand::export_report);
    if (ImGui::Shortcut(ImGuiKey_F5)) workspace.command(WorkspaceCommand::analyze);
    if (ImGui::Shortcut(ImGuiKey_F1) && fs::is_regular_file(manual)) open_manual(manual);
}

int run(const fs::path& document, bool smoke, const std::string& updated_from) {
    const auto executable = fs::read_symlink("/proc/self/exe");
    const auto root = executable.parent_path().parent_path();
    Updates updates{root / "_cyinstall"};
    const bool managed = !smoke && updates.available();
    if (managed && wait_for_engine(launch_engine(updates.engine / "cyinstall", {"startup"})) == 103) {
        updates.open(true);
        return updates.window > 0 ? 0 : 1;
    }
    Desktop desktop;
    desktop.start(smoke);
    ui::register_translations();
    cyui::registerTranslations("fr", {
        {"Check for updates�", "Rechercher des mises � jour�"},
        {"Cannot open CyInstaller", "Impossible d�ouvrir CyInstaller"},
        {"CyTextLab was updated from", "CyTextLab a �t� mis � jour depuis la version"},
        {"File", "Fichier"}, {"View", "Affichage"}, {"Help", "Aide"}, {"Manual", "Manuel"}, {"Quit", "Quitter"},
        {"Open a document�", "Ouvrir un document�"},
        {"Paste text as a new document", "Coller le texte dans un nouveau document"},
        {"New case", "Nouveau dossier"}, {"Open a case�", "Ouvrir un dossier�"}, {"Save the case", "Enregistrer le dossier"},
        {"Save the case as�", "Enregistrer le dossier sous�"},
        {"Add documents to the case�", "Ajouter des documents au dossier�"},
        {"Open document B for comparison�", "Ouvrir le document B pour comparaison�"},
        {"Save the JSON report�", "Enregistrer le rapport JSON�"},
        {"Export the expert report (HTML)�", "Exporter le rapport d�expertise (HTML)�"},
        {"Quit CyTextLab?", "Quitter CyTextLab ?"}, {"Keep working", "Continuer"},
        {"Quit without saving", "Quitter sans enregistrer"},
    });
    cyui::Config theme;
    theme.themeKey = "mid-grey";
    theme.density = cyui::Density::comfortable;
    theme.dpiScale = SDL_GetWindowDisplayScale(desktop.window);
    cyui::apply(theme);
    cyui::loadFonts();

    const auto manual = root / "Documentation" / "Documentation.html";
    if (!updated_from.empty()) {
        cyui::notify((cyui::tr("CyTextLab was updated from") + " " + updated_from).c_str(), cyui::Tone::success);
    }
    cytextlab::ToolRegistry tools;
    const auto plugins = executable.parent_path() / "plugins";
    if (fs::is_directory(plugins)) {
        for (const auto& plugin : tools.load_plugins(plugins)) {
            if (plugin.status == cytextlab::PluginLoadStatus::failed) {
                throw std::runtime_error(plugin.path.string() + ": " + plugin.error);
            }
        }
    }
    ui::Workspace workspace(tools);
    if (!document.empty()) open_path(workspace, document);
    if (smoke) {
        workspace.set_text("The workshop is open. Bring a sample text.");
        workspace.analyze();
        if (!workspace.analyzed_document() || workspace.analyzed_document()->sentences().size() != 2 ||
            workspace.report().empty() || workspace.expert_report().empty()) {
            throw std::runtime_error("Workspace analysis failed");
        }
    }

    const ui::WorkspaceActions actions{
        [] { return choose_file(); },
        [](std::string_view json) { return save_file(json, "CyTextLab-report.json"); },
        save_file,
        {},
        [] { return choose_files(false, {}, true); },
        [](bool save, std::string_view name) { return choose_file(save, name); }
    };
    std::signal(SIGTERM, request_close);
    bool quit = false;
    bool confirm = managed;
    while (true) {
        if (updates.window > 0 && waitpid(updates.window, nullptr, WNOHANG) != 0) updates.window = -1;
        if (updates.confirmation > 0 && waitpid(updates.confirmation, nullptr, WNOHANG) != 0) updates.confirmation = -1;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) quit = true;
            if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) {
                try {
                    open_path(workspace, event.drop.data);
                } catch (const std::exception& error) {
                    cyui::notify(error.what(), cyui::Tone::error);
                }
            }
        }
        if (close_requested) {
            close_requested = 0;
            quit = true;
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::Begin("##CyTextLab", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_MenuBar);
        menu(workspace, manual, updates, quit);
        frame_shortcuts(workspace, manual);
        const auto [source, comparison] = workspace.unsaved_texts();
        bool close = quit && source.empty() && comparison.empty() && !workspace.case_modified();
        const auto quit_title = cyui::tr("Quit CyTextLab?") + "###quit";
        if (quit && !close) ImGui::OpenPopup(quit_title.c_str());
        quit = false;
        if (ImGui::BeginPopupModal(quit_title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (ImGui::Button(cyui::trLabel("Keep working").c_str())) ImGui::CloseCurrentPopup();
            ImGui::SameLine();
            if (ImGui::Button(cyui::trLabel("Quit without saving").c_str())) close = true;
            ImGui::EndPopup();
        }
        workspace.draw(actions);
        ImGui::End();
        cyui::renderNotifications();
        ImGui::Render();
        if (close) return 0;
        SDL_SetRenderDrawColor(desktop.renderer, 24, 24, 24, SDL_ALPHA_OPAQUE);
        SDL_RenderClear(desktop.renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), desktop.renderer);
        if (!SDL_RenderPresent(desktop.renderer)) throw std::runtime_error(SDL_GetError());
        if (confirm) {
            updates.confirmation = launch_engine(updates.engine / "cyinstall", {"confirm"});
            confirm = false;
        }
        if (smoke) return 0;
    }
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--version") {
            std::cout << "CyTextLab " CYTEXTLAB_DESKTOP_VERSION "\n";
            return 0;
        }
        bool smoke = false;
        fs::path document;
        std::string updated_from;
        for (int index = 1; index < argc; ++index) {
            const std::string_view arg = argv[index];
            if (arg == "--smoke") smoke = true;
            else if (arg == "--cy-updated-from" && index + 1 < argc) updated_from = argv[++index];
            else if (!arg.starts_with("--") && document.empty()) document = arg;
            else {
                std::cerr << "Usage: CyTextLab [document | --version | --smoke]\n";
                return 2;
            }
        }
        return run(document, smoke, updated_from);
    } catch (const std::exception& error) {
        std::cerr << "CyTextLab: " << error.what() << '\n';
        return 1;
    }
}
