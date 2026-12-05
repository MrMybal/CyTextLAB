#include "models_panel.hpp"
#include "tools.hpp"
#include "update_client.hpp"
#include "cytextlab/ui.hpp"

#include <cyui/Core.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <windows.h>
#include <commdlg.h>
#include <d3d11.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <fstream>
#include <stdexcept>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

using namespace cytextlab;
using Microsoft::WRL::ComPtr;

std::string utf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

std::wstring wide(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const auto size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(std::max(0, size)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
    return result;
}

std::vector<std::filesystem::path> dropped_files;
bool close_requested = false;

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui_ImplWin32_WndProcHandler(window, message, wparam, lparam)) {
        return 1;
    }
    switch (message) {
        case WM_DPICHANGED: {
            const auto& bounds = *reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(window, nullptr, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                         SWP_NOACTIVATE | SWP_NOZORDER);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto& info = *reinterpret_cast<MINMAXINFO*>(lparam);
            const float scale = ImGui_ImplWin32_GetDpiScaleForHwnd(window);
            info.ptMinTrackSize = {static_cast<LONG>(780 * scale), static_cast<LONG>(490 * scale)};
            return 0;
        }
        case WM_DROPFILES: {
            const auto drop = reinterpret_cast<HDROP>(wparam);
            const auto count = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
            for (UINT index = 0; index < count; ++index) {
                std::wstring name(DragQueryFileW(drop, index, nullptr, 0) + 1, L'\0');
                name.resize(DragQueryFileW(drop, index, name.data(), static_cast<UINT>(name.size())));
                dropped_files.emplace_back(name);
            }
            DragFinish(drop);
            return 0;
        }
        case WM_CLOSE:
            close_requested = true;
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(window, message, wparam, lparam);
    }
}

struct Window {
    static constexpr auto name = L"CyTextLabWorkspace";
    HINSTANCE instance;
    HWND handle{};

    explicit Window(HINSTANCE instance) : instance(instance) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = window_proc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = name;
        if (!RegisterClassExW(&wc)) {
            throw std::runtime_error("Could not register the workspace window");
        }
        const float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
        handle = CreateWindowExW(0, name, L"CyTextLab", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                 static_cast<int>(1200 * scale), static_cast<int>(780 * scale),
                                 nullptr, nullptr, instance, nullptr);
        if (!handle) {
            UnregisterClassW(name, instance);
            throw std::runtime_error("Could not create the workspace window");
        }
        DragAcceptFiles(handle, TRUE);
    }
    ~Window() {
        if (IsWindow(handle)) {
            DestroyWindow(handle);
        }
        UnregisterClassW(name, instance);
    }
};

struct Renderer {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swapchain;
    ComPtr<ID3D11RenderTargetView> target;
    UINT width{};
    UINT height{};

    explicit Renderer(HWND window) {
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.OutputWindow = window;
        desc.SampleDesc.Count = 1;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        const auto create = [&](D3D_DRIVER_TYPE driver) {
            return D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc,
                swapchain.ReleaseAndGetAddressOf(), device.ReleaseAndGetAddressOf(), nullptr, context.ReleaseAndGetAddressOf());
        };
        if (FAILED(create(D3D_DRIVER_TYPE_HARDWARE)) && FAILED(create(D3D_DRIVER_TYPE_WARP))) {
            throw std::runtime_error("Could not initialize Direct3D 11");
        }
    }

    void resize(UINT new_width, UINT new_height) {
        if (width == new_width && height == new_height && target) {
            return;
        }
        context->OMSetRenderTargets(0, nullptr, nullptr);
        target.Reset();
        ComPtr<ID3D11Texture2D> buffer;
        if (FAILED(swapchain->ResizeBuffers(0, new_width, new_height, DXGI_FORMAT_UNKNOWN, 0)) ||
            FAILED(swapchain->GetBuffer(0, IID_PPV_ARGS(buffer.GetAddressOf()))) ||
            FAILED(device->CreateRenderTargetView(buffer.Get(), nullptr, target.GetAddressOf()))) {
            throw std::runtime_error("Could not resize the Direct3D surface");
        }
        width = new_width;
        height = new_height;
    }

    void present(bool smoke) {
        const auto clear = cyui::vec(cyui::palette().bg0);
        const float color[]{clear.x, clear.y, clear.z, clear.w};
        context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        context->ClearRenderTargetView(target.Get(), color);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        const auto status = swapchain->Present(smoke ? 0 : 1, 0);
        if (FAILED(status)) {
            throw std::runtime_error("Could not present the CyTextLab workspace");
        }
        if (!smoke && status == DXGI_STATUS_OCCLUDED) {
            Sleep(16);
        }
    }
};

struct Gui {
    Gui(HWND window, const Renderer& renderer) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        if (!ImGui_ImplWin32_Init(window)) {
            ImGui::DestroyContext();
            throw std::runtime_error("Could not initialize the Win32 UI backend");
        }
        if (!ImGui_ImplDX11_Init(renderer.device.Get(), renderer.context.Get())) {
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            throw std::runtime_error("Could not initialize the Direct3D UI backend");
        }
    }
    ~Gui() {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
};

constexpr const wchar_t* document_filter =
    L"Documents (TXT, MD, PDF, DOCX, ODT, EML, HTML)\0*.txt;*.md;*.markdown;*.log;*.csv;*.pdf;*.docx;*.odt;*.eml;*.html;*.htm;*.xhtml\0"
    L"All files\0*.*\0\0";
constexpr const wchar_t* case_filter = L"CyTextLab case (*.cytextcase)\0*.cytextcase\0\0";

// Opens the Windows file dialog. Several files can be returned when multiple is set.
std::vector<std::filesystem::path> file_dialog(HWND owner, bool save, std::string_view suggested, const wchar_t* open_filter,
                                               bool multiple = false) {
    std::vector<wchar_t> buffer(65536, L'\0');
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
    if (save) {
        const auto name = wide(suggested);
        name.copy(buffer.data(), std::min(name.size(), buffer.size() - 1));
        const auto extension = std::filesystem::path(name).extension().wstring();
        if (extension == L".csv") {
            dialog.lpstrFilter = L"CSV (*.csv)\0*.csv\0\0";
            dialog.lpstrDefExt = L"csv";
        } else if (extension == L".tsv") {
            dialog.lpstrFilter = L"TSV (*.tsv)\0*.tsv\0\0";
            dialog.lpstrDefExt = L"tsv";
        } else if (extension == L".svg") {
            dialog.lpstrFilter = L"SVG (*.svg)\0*.svg\0\0";
            dialog.lpstrDefExt = L"svg";
        } else if (extension == L".html") {
            dialog.lpstrFilter = L"HTML (*.html)\0*.html\0\0";
            dialog.lpstrDefExt = L"html";
        } else if (extension == L".cytextcase") {
            dialog.lpstrFilter = case_filter;
            dialog.lpstrDefExt = L"cytextcase";
        } else {
            dialog.lpstrFilter = L"JSON (*.json)\0*.json\0\0";
            dialog.lpstrDefExt = L"json";
        }
        dialog.Flags |= OFN_OVERWRITEPROMPT;
    } else {
        dialog.lpstrFilter = open_filter;
        dialog.Flags |= OFN_FILEMUSTEXIST | (multiple ? OFN_ALLOWMULTISELECT : 0);
    }
    if (!(save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog))) {
        if (CommDlgExtendedError()) {
            throw std::runtime_error("The Windows file dialog failed");
        }
        return {};
    }
    // Multiple selection: the folder, then each file name, separated by NULs.
    std::vector<std::filesystem::path> paths;
    const std::wstring first(buffer.data());
    const auto* cursor = buffer.data() + first.size() + 1;
    if (!multiple || *cursor == L'\0') {
        paths.emplace_back(first);
        return paths;
    }
    while (*cursor != L'\0') {
        const std::wstring name(cursor);
        paths.push_back(std::filesystem::path(first) / name);
        cursor += name.size() + 1;
    }
    return paths;
}

std::optional<std::filesystem::path> choose_file(HWND owner, bool save, std::string_view suggested = "CyTextLab-report.json") {
    auto paths = file_dialog(owner, save, suggested, document_filter);
    return paths.empty() ? std::nullopt : std::optional(paths.front());
}

bool is_case_file(const std::filesystem::path& path) {
    const auto extension = path.extension().wstring();
    return CompareStringOrdinal(extension.c_str(), -1, L".cytextcase", -1, TRUE) == CSTR_EQUAL;
}

bool write_file(const std::filesystem::path& path, std::string_view content) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    stream.close();
    if (!stream) {
        throw std::runtime_error("Could not write " + utf8(path.filename()));
    }
    return true;
}

// Writes the current back buffer as a 32-bit BMP (screenshots for documentation and checks).
void capture(const Renderer& renderer, const std::filesystem::path& path) {
    ComPtr<ID3D11Texture2D> buffer;
    if (FAILED(renderer.swapchain->GetBuffer(0, IID_PPV_ARGS(buffer.GetAddressOf())))) {
        throw std::runtime_error("Could not read the back buffer");
    }
    D3D11_TEXTURE2D_DESC desc{};
    buffer->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(renderer.device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) {
        throw std::runtime_error("Could not create the capture texture");
    }
    renderer.context->CopyResource(staging.Get(), buffer.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(renderer.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        throw std::runtime_error("Could not map the capture texture");
    }
    const auto width = desc.Width;
    const auto height = desc.Height;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4);
    for (UINT y = 0; y < height; ++y) {
        const auto* row = static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch;
        auto* out = pixels.data() + static_cast<std::size_t>(height - 1 - y) * width * 4;
        for (UINT x = 0; x < width; ++x) {
            out[x * 4 + 0] = row[x * 4 + 2];
            out[x * 4 + 1] = row[x * 4 + 1];
            out[x * 4 + 2] = row[x * 4 + 0];
            out[x * 4 + 3] = 255;
        }
    }
    renderer.context->Unmap(staging.Get(), 0);
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(width);
    info.biHeight = static_cast<LONG>(height);
    info.biPlanes = 1;
    info.biBitCount = 32;
    info.biCompression = BI_RGB;
    file.bfType = 0x4d42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = static_cast<DWORD>(file.bfOffBits + pixels.size());
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(&file), sizeof(file));
    stream.write(reinterpret_cast<const char*>(&info), sizeof(info));
    stream.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()));
    if (!stream) {
        throw std::runtime_error("Could not write the capture");
    }
}

std::optional<std::filesystem::path> choose_folder(HWND owner) {
    struct Apartment {
        HRESULT initialized{CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)};
        ~Apartment() {
            if (SUCCEEDED(initialized)) {
                CoUninitialize();
            }
        }
    } apartment;
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(apartment.initialized) ||
        FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.GetAddressOf()))) ||
        FAILED(dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR))) {
        throw std::runtime_error("Could not open the Windows folder picker");
    }
    const auto result = dialog->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return std::nullopt;
    }
    ComPtr<IShellItem> item;
    PWSTR path{};
    if (FAILED(result) || FAILED(dialog->GetResult(item.GetAddressOf())) ||
        FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        throw std::runtime_error("Could not read the selected Windows folder");
    }
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> storage(path, CoTaskMemFree);
    return std::filesystem::path(storage.get());
}

void save_setting(const std::filesystem::path& file, std::string_view value) {
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::ofstream stream(file);
    stream << value << '\n';
}

std::string read_setting(const std::filesystem::path& file) {
    std::ifstream stream(file);
    std::string value;
    std::getline(stream, value);
    return value;
}

void open_manual(const std::filesystem::path& manual) {
    std::array<wchar_t, 32768> url{};
    auto length = static_cast<DWORD>(url.size());
    if (SUCCEEDED(UrlCreateFromPathW(manual.c_str(), url.data(), &length, 0))) {
        auto page = std::wstring(url.data());
        page += cyui::locale() == "fr" ? L"#/fr/overview" : L"#/en/overview";
        const auto opened = ShellExecuteW(nullptr, L"open", page.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(opened) > 32) {
            return;
        }
    }
    cyui::notify(cyui::tr("Could not open the manual.").c_str(), cyui::Tone::error);
}

struct MenuContext {
    std::filesystem::path settings;
    std::filesystem::path mcp_path;
    std::filesystem::path manual;
    bool has_manual{};
    app::ModelsPanel& models;
    ui::Workspace& workspace;
    app::UpdateClient& updates;
    std::wstring_view relaunch_arguments;
    bool quit{};
    bool about{};
    bool confirm_quit{};
    bool quit_after_save{};
};

void open_update_window(MenuContext& context) {
    const char* message = "Could not open CyInstaller.";
    switch (context.updates.installation()) {
        case app::UpdateInstallation::portable:
            message = "Install CyTextLab with its setup to enable managed updates.";
            break;
        case app::UpdateInstallation::repair_needed:
            message = "Repair CyTextLab with its CyInstaller setup.";
            break;
        case app::UpdateInstallation::offline:
            message = "Install a newer version using its offline setup.";
            break;
        case app::UpdateInstallation::online:
            if (context.updates.open_window(app::UpdateWindow::update, context.relaunch_arguments)) {
                return;
            }
            break;
    }
    cyui::notify(cyui::tr(message).c_str(), cyui::Tone::warning, 8.0f);
}

void menu(MenuContext& context) {
    using cyui::trLabel;
    auto& workspace = context.workspace;
    if (!ImGui::BeginMenuBar()) {
        return;
    }
    const bool analyzed = workspace.analyzed_document() != nullptr;
    if (ImGui::BeginMenu(trLabel("File").c_str())) {
        if (ImGui::MenuItem(trLabel("Open a document…").c_str(), "Ctrl+O")) {
            workspace.command(ui::WorkspaceCommand::open_document);
        }
        if (ImGui::MenuItem(trLabel("Paste text as a new document").c_str(), "Ctrl+Shift+V")) {
            workspace.command(ui::WorkspaceCommand::paste_text);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(trLabel("New case").c_str())) {
            workspace.command(ui::WorkspaceCommand::new_case);
        }
        if (ImGui::MenuItem(trLabel("Open a case…").c_str())) {
            workspace.command(ui::WorkspaceCommand::open_case);
        }
        if (ImGui::MenuItem(trLabel("Save the case").c_str(), "Ctrl+Shift+S")) {
            workspace.command(ui::WorkspaceCommand::save_case);
        }
        if (ImGui::MenuItem(trLabel("Save the case as…").c_str())) {
            workspace.command(ui::WorkspaceCommand::save_case_as);
        }
        if (ImGui::MenuItem(trLabel("Add documents to the case…").c_str())) {
            workspace.command(ui::WorkspaceCommand::add_to_case);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(trLabel("Open document B for comparison…").c_str(), nullptr, false, analyzed)) {
            workspace.command(ui::WorkspaceCommand::open_comparison);
        }
        if (ImGui::MenuItem(trLabel("Paste document B for comparison").c_str(), nullptr, false, analyzed)) {
            workspace.command(ui::WorkspaceCommand::paste_comparison);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(trLabel("Save the JSON report…").c_str(), "Ctrl+S", false, analyzed)) {
            workspace.command(ui::WorkspaceCommand::save_report);
        }
        if (ImGui::MenuItem(trLabel("Export word frequencies (CSV)…").c_str(), nullptr, false, analyzed)) {
            workspace.command(ui::WorkspaceCommand::export_frequencies);
        }
        if (ImGui::MenuItem(trLabel("Export the expert report (HTML)…").c_str(), "Ctrl+P", false, analyzed)) {
            workspace.command(ui::WorkspaceCommand::export_report);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(trLabel("Close the document").c_str())) {
            workspace.command(ui::WorkspaceCommand::clear);
        }
        if (ImGui::MenuItem(trLabel("Quit").c_str(), "Alt+F4")) {
            context.quit = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(trLabel("Analysis").c_str())) {
        if (ImGui::MenuItem(trLabel("Analyze the source text").c_str(), "F5")) {
            workspace.command(ui::WorkspaceCommand::analyze);
        }
        if (ImGui::MenuItem(trLabel("Run every tool and detector").c_str(), nullptr, false, analyzed)) {
            workspace.command(ui::WorkspaceCommand::run_tools);
        }
        ImGui::Separator();
        static constexpr std::array pages{
            std::pair{ui::WorkspacePage::case_file, "Case file"}, std::pair{ui::WorkspacePage::source, "Source text"},
            std::pair{ui::WorkspacePage::overview, "Overview"}, std::pair{ui::WorkspacePage::statistics, "Statistics"},
            std::pair{ui::WorkspacePage::frequencies, "Frequencies"},
            std::pair{ui::WorkspacePage::concordance, "Concordance"}, std::pair{ui::WorkspacePage::structure, "Structure"},
            std::pair{ui::WorkspacePage::unicode, "Hidden characters"}, std::pair{ui::WorkspacePage::stylometry, "Stylometry"},
            std::pair{ui::WorkspacePage::attribution, "Author attribution"},
            std::pair{ui::WorkspacePage::comparison, "Comparison"}, std::pair{ui::WorkspacePage::cryptanalysis, "Cryptanalysis"},
            std::pair{ui::WorkspacePage::ai_signals, "AI signals"}, std::pair{ui::WorkspacePage::tools, "Tools and plugins"},
        };
        int shortcut = 1;
        for (const auto& [page, label] : pages) {
            const auto keys = shortcut <= 9 ? "Ctrl+" + std::to_string(shortcut) : std::string{};
            ++shortcut;
            if (ImGui::MenuItem(trLabel(label).c_str(), keys.empty() ? nullptr : keys.c_str(), false,
                                analyzed || page == ui::WorkspacePage::source || page == ui::WorkspacePage::case_file)) {
                workspace.show_page(page);
            }
        }
        ImGui::EndMenu();
    }
    if (app::ModelsPanel::enabled && ImGui::BeginMenu(trLabel("Models").c_str())) {
        if (ImGui::MenuItem(trLabel("Manage detection models…").c_str())) {
            context.models.open();
        }
        if (ImGui::MenuItem(trLabel("Installation storage").c_str())) {
            context.models.open(true);
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(trLabel("View").c_str())) {
        if (ImGui::BeginMenu(trLabel("Theme").c_str())) {
            for (const auto& theme : cyui::builtInThemes()) {
                if (ImGui::MenuItem(theme.name.c_str(), nullptr, cyui::currentThemeKey() == theme.key)) {
                    cyui::setTheme(theme.key.c_str());
                    save_setting(context.settings / "theme.txt", theme.key);
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(trLabel("Language").c_str())) {
            for (const auto& [code, name] : {std::pair{"en", "English"}, std::pair{"fr", "Français"}}) {
                if (ImGui::MenuItem(name, nullptr, cyui::locale() == code)) {
                    cyui::setLocale(code);
                    save_setting(context.settings / "language.txt", code);
                }
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(trLabel("Help").c_str())) {
        if (ImGui::MenuItem(trLabel("Manual").c_str(), "F1", false, context.has_manual)) {
            open_manual(context.manual);
        }
        if (ImGui::MenuItem(trLabel("Check for updates…").c_str(), nullptr, false, !context.updates.busy())) {
            open_update_window(context);
        }
        if (ImGui::MenuItem(trLabel("Copy MCP executable path").c_str())) {
            ImGui::SetClipboardText(utf8(context.mcp_path).c_str());
            cyui::notify(cyui::tr("Copied to the clipboard").c_str(), cyui::Tone::success);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(trLabel("About CyTextLab").c_str())) {
            context.about = true;
        }
        ImGui::EndMenu();
    }
    ImGui::EndMenuBar();
}

void about_dialog(bool& open) {
    if (cyui::beginModal((cyui::tr("About CyTextLab") + "###about").c_str(), &open, 440.0f)) {
        cyui::textDim("%s", cyui::tr("Text forensics and analysis workbench").c_str());
        cyui::space(6);
        if (cyui::beginProperties("##about", 140.0f)) {
            cyui::property(cyui::tr("Desktop tool").c_str());
            ImGui::TextUnformatted(CYTEXTLAB_DESKTOP_VERSION);
            cyui::property("Unicode");
            ImGui::TextUnformatted(unicode_version().c_str());
            cyui::property(cyui::tr("License").c_str());
            ImGui::TextUnformatted("MIT");
            cyui::endProperties();
        }
        cyui::modalButtons("Close", nullptr);
        cyui::endModal();
    }
}

struct Options {
    bool smoke{};
    std::filesystem::path document;
    std::filesystem::path comparison;
    std::filesystem::path model_cache;
    std::filesystem::path capture;
    std::string page;
    std::string theme;
    std::string language;
    bool run_tools{};
    std::filesystem::path export_html;
    std::string updated_from;
    std::wstring relaunch_arguments;
};

std::optional<ui::WorkspacePage> page_named(std::string_view name) {
    static constexpr std::array names{"case", "source", "overview", "statistics", "frequencies", "concordance", "structure", "unicode",
                                      "stylometry", "attribution", "comparison", "crypto", "ai", "tools"};
    for (std::size_t index = 0; index < names.size(); ++index) {
        if (name == names[index]) {
            return static_cast<ui::WorkspacePage>(index);
        }
    }
    return std::nullopt;
}

TextFormat format_of(const std::filesystem::path& path) {
    const auto suffix = path.extension().wstring();
    const auto markdown = CompareStringOrdinal(suffix.c_str(), -1, L".md", -1, TRUE) == CSTR_EQUAL ||
                          CompareStringOrdinal(suffix.c_str(), -1, L".markdown", -1, TRUE) == CSTR_EQUAL;
    return markdown ? TextFormat::markdown : TextFormat::plain;
}

int run(HINSTANCE instance, int show, const Options& options) {
    const bool smoke = options.smoke;
    const bool capturing = !options.capture.empty();
    const bool interactive = !smoke && !capturing && options.export_html.empty();
    const auto directory = app::executable_directory();
    app::UpdateClient updates(directory.parent_path());
    const bool check_startup = interactive && updates.start(app::UpdateCommand::startup);
    ImGui_ImplWin32_EnableDpiAwareness();
    const Window window(instance);
    Renderer renderer(window.handle);
    Gui gui(window.handle, renderer);
    ui::register_translations();
    app::ModelsPanel::register_translations();
    cyui::registerTranslations("fr", {
        {"Language", "Langue"}, {"Copy MCP executable path", "Copier le chemin du serveur MCP"}, {"Help", "Aide"},
        {"Manual", "Manuel"}, {"Could not open the manual.", "Impossible d’ouvrir le manuel."},
        {"Some analysis plugins could not load.", "Certains plugins d’analyse n’ont pas pu être chargés."},
        {"File", "Fichier"}, {"Paste text as a new document", "Coller un texte comme nouveau document"},
        {"Open document B for comparison…", "Ouvrir le document B à comparer…"},
        {"Paste document B for comparison", "Coller le document B à comparer"},
        {"Save the JSON report…", "Enregistrer le rapport JSON…"},
        {"Export word frequencies (CSV)…", "Exporter les fréquences des mots (CSV)…"},
        {"Close the document", "Fermer le document"}, {"Quit", "Quitter"}, {"Analysis", "Analyse"},
        {"Analyze the source text", "Analyser le texte source"},
        {"Run every tool and detector", "Lancer tous les outils et détecteurs"},
        {"Manage detection models…", "Gérer les modèles de détection…"}, {"View", "Affichage"}, {"Theme", "Thème"},
        {"About CyTextLab", "À propos de CyTextLab"},
        {"Check for updates…", "Rechercher des mises à jour…"},
        {"Could not open CyInstaller.", "Impossible d’ouvrir CyInstaller."},
        {"Install CyTextLab with its setup to enable managed updates.",
         "Installez CyTextLab avec son programme d’installation pour activer les mises à jour gérées."},
        {"Repair CyTextLab with its CyInstaller setup.", "Réparez CyTextLab avec son programme d’installation CyInstaller."},
        {"Install a newer version using its offline setup.", "Installez une version plus récente avec son installateur hors ligne."},
        {"CyInstaller could not complete the request.", "CyInstaller n’a pas pu terminer la demande."},
        {"An update is available.", "Une mise à jour est disponible."},
        {"An update is ready to install.", "Une mise à jour est prête à être installée."},
        {"CyTextLab was updated from", "CyTextLab a été mis à jour depuis la version"},
        {"Text forensics and analysis workbench", "Atelier d’analyse et d’expertise de textes"},
        {"Desktop tool", "Application"}, {"License", "Licence"}, {"Close", "Fermer"},
        {"New case", "Nouveau dossier"}, {"Open a case…", "Ouvrir un dossier…"}, {"Save the case", "Enregistrer le dossier"},
        {"Save the case as…", "Enregistrer le dossier sous…"},
        {"Add documents to the case…", "Ajouter des documents au dossier…"},
        {"Export the expert report (HTML)…", "Exporter le rapport d’expertise (HTML)…"},
        {"Quit CyTextLab?", "Quitter CyTextLab ?"},
        {"Save your work before closing CyTextLab.", "Enregistrez votre travail avant de fermer CyTextLab."},
        {"Save and quit", "Enregistrer et quitter"},
        {"CyTextLab is still open because the case was not saved.",
         "CyTextLab reste ouvert car le dossier n’a pas été enregistré."},
        {"Quit without saving", "Quitter sans enregistrer"}, {"Cancel", "Annuler"},
    });
    cyui::Config theme;
    theme.themeKey = "mid-grey";
    theme.density = cyui::Density::comfortable;
    theme.dpiScale = ImGui_ImplWin32_GetDpiScaleForHwnd(window.handle);
    cyui::apply(theme);
    cyui::loadFonts();
    const auto& settings = updates.settings();
    if (!smoke) {
        if (const auto language = read_setting(settings / "language.txt"); !language.empty()) {
            cyui::setLocale(language.c_str());
        }
        if (const auto key = read_setting(settings / "theme.txt"); !key.empty()) {
            cyui::setTheme(key.c_str());
        }
    }
    if (!options.language.empty()) {
        cyui::setLocale(options.language.c_str());
    }
    if (!options.theme.empty()) {
        cyui::setTheme(options.theme.c_str());
    }

    const auto& model_cache = options.model_cache.empty() ? updates.models() : options.model_cache;
    const auto manual = directory.parent_path() / "Documentation" / "Documentation.html";
    const auto has_manual = std::filesystem::is_regular_file(manual);
    ToolRegistry tools;
    const auto plugins = app::register_tools(tools, directory / "plugins", model_cache);
    const bool plugin_failure = std::ranges::any_of(plugins, [](const PluginLoadResult& result) {
        return result.status == PluginLoadStatus::failed;
    });
    ui::Workspace workspace(tools);
    app::ModelsPanel models(std::filesystem::absolute(model_cache), [&] { return choose_folder(window.handle); });
    const auto native_mcp = directory / "CyTextLabNativeMCP.exe";
    const auto mcp = std::filesystem::is_regular_file(native_mcp) ? native_mcp : directory / "CyTextLabMCP.exe";
    MenuContext context{settings, mcp, manual, has_manual, models, workspace,
                        updates, options.relaunch_arguments};
    if (smoke) {
        workspace.set_text("Le texte contient deux phrases. CyTextLab analyse la structure et les fréquences.");
        workspace.analyze();
        if (!workspace.analyzed_document() || workspace.analyzed_document()->sentences().size() != 2 ||
            workspace.report().empty()) {
            throw std::runtime_error("The workspace smoke test failed");
        }
        if (app::ModelsPanel::enabled) {
            models.open();
        }
    } else if (!options.document.empty() && is_case_file(options.document)) {
        workspace.open_case(options.document);
    } else if (!options.document.empty()) {
        workspace.open_document(options.document, {"fr", format_of(options.document)});
    }
    if (!options.comparison.empty()) {
        workspace.open_comparison(options.comparison);
    }
    const auto colon = options.page.find(':');
    if (const auto page = page_named(options.page.substr(0, colon))) {
        workspace.show_page(*page, colon == std::string::npos ? 0 : std::atoi(options.page.c_str() + colon + 1));
    }
    if (!options.export_html.empty()) {
        write_file(options.export_html, workspace.expert_report());
        return 0;
    }
    if (options.run_tools) {
        workspace.command(ui::WorkspaceCommand::run_tools);
    }
    if (options.page == "models" && app::ModelsPanel::enabled) {
        models.open();
    }
    const ui::WorkspaceActions actions{
        [&] { return choose_file(window.handle, false); },
        [&](std::string_view report) {
            const auto path = choose_file(window.handle, true);
            return path && write_file(*path, report);
        },
        [&](std::string_view content, std::string_view suggested) {
            const auto path = choose_file(window.handle, true, suggested);
            return path && write_file(*path, content);
        },
        [&] { models.open(); },
        [&] { return file_dialog(window.handle, false, {}, document_filter, true); },
        [&](bool save, std::string_view suggested) -> std::optional<std::filesystem::path> {
            auto paths = file_dialog(window.handle, save, suggested, case_filter);
            return paths.empty() ? std::nullopt : std::optional(paths.front());
        },
    };
    const auto show_workspace = [&] {
        ShowWindow(window.handle, show);
        UpdateWindow(window.handle);
        if (!options.updated_from.empty()) {
            cyui::notify((cyui::tr("CyTextLab was updated from") + " " + options.updated_from + ".").c_str(),
                         cyui::Tone::success, 8.0f);
        }
    };
    if (interactive && !check_startup) {
        show_workspace();
    }

    bool confirm_after_frame = false;
    std::string shown_title;
    int settled = 0;
    for (int frames = 0;; ++frames) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                return 0;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (const auto result = updates.poll()) {
            using app::UpdateCommand;
            if (result->command == UpdateCommand::startup) {
                if (result->exit_code == 103 &&
                    updates.open_window(app::UpdateWindow::rollback, options.relaunch_arguments)) {
                    return 0;
                }
                confirm_after_frame = result->exit_code == 0;
                show_workspace();
            } else if (result->command == UpdateCommand::confirm && result->exit_code == 0) {
                updates.start(UpdateCommand::check);
            }
            if (result->command == UpdateCommand::check &&
                (result->exit_code == 100 || result->exit_code == 102)) {
                const auto label = result->exit_code == 102 ? "An update is ready to install." : "An update is available.";
                const auto message = result->version.empty() ? cyui::tr(label) : cyui::tr(label) + " " + result->version;
                cyui::notify(message.c_str(), cyui::Tone::info, 8.0f);
            } else if (result->exit_code != 0) {
                auto message = context.updates.installation() == app::UpdateInstallation::repair_needed
                    ? cyui::tr("Repair CyTextLab with its CyInstaller setup.")
                    : cyui::tr("CyInstaller could not complete the request.");
                if (!result->message.empty()) {
                    message += " " + result->message;
                }
                cyui::notify(message.c_str(), cyui::Tone::warning, 8.0f);
            }
        }
        if (close_requested) {
            close_requested = false;
            context.quit = true;
        }
        if (context.quit) {
            context.quit = false;
            const auto [source, comparison] = workspace.unsaved_texts();
            if (interactive && (workspace.case_modified() || !source.empty() || !comparison.empty())) {
                if (IsIconic(window.handle)) {
                    ShowWindow(window.handle, SW_RESTORE);
                }
                context.confirm_quit = true;
            } else {
                DestroyWindow(window.handle);
                continue;
            }
        }
        RECT bounds{};
        GetClientRect(window.handle, &bounds);
        if (IsIconic(window.handle) || bounds.right <= 0 || bounds.bottom <= 0) {
            WaitMessage();
            continue;
        }
        renderer.resize(static_cast<UINT>(bounds.right), static_cast<UINT>(bounds.bottom));
        cyui::applyDpi(ImGui_ImplWin32_GetDpiScaleForHwnd(window.handle));
        if (smoke && frames == 1) {
            cyui::setLocale("fr");
            if (app::ModelsPanel::enabled) {
                models.open(true);
            }
        }
        if (!dropped_files.empty()) {
            const auto files = std::move(dropped_files);
            dropped_files.clear();
            try {
                if (is_case_file(files.front())) {
                    workspace.open_case(files.front());
                } else if (files.size() > 2) {
                    workspace.add_to_case(files);
                    workspace.show_page(ui::WorkspacePage::case_file);
                } else {
                    workspace.open_document(files.front(), {"fr", format_of(files.front())});
                    if (files.size() > 1) {
                        workspace.open_comparison(files[1]);
                        workspace.show_page(ui::WorkspacePage::comparison);
                    }
                }
            } catch (const std::exception& error) {
                cyui::notify(error.what(), cyui::Tone::error, 6.0f);
            }
        }
        const auto name = workspace.document_name();
        const auto title = name.empty() ? std::string("CyTextLab") : name + " — CyTextLab";
        if (title != shown_title) {
            SetWindowTextW(window.handle, wide(title).c_str());
            shown_title = title;
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        const bool open = ImGui::Begin("##CyTextLab", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                                       ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoBringToFrontOnFocus);
        ImGui::PopStyleVar();
        if (open) {
            menu(context);
            if (has_manual && ImGui::IsKeyPressed(ImGuiKey_F1, false)) {
                open_manual(manual);
            }
            if (app::ModelsPanel::enabled) {
                const bool models_visible = models.draw();
                if (smoke && frames == 1 && !models_visible) {
                    throw std::runtime_error("The model manager did not render");
                }
            }
            about_dialog(context.about);
            if (cyui::beginModal((cyui::tr("Quit CyTextLab?") + "###quit").c_str(), &context.confirm_quit, 440.0f)) {
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(cyui::tr("Save your work before closing CyTextLab.").c_str());
                ImGui::PopTextWrapPos();
                if (cyui::primaryButton(cyui::trLabel("Save and quit").c_str())) {
                    const auto [source, comparison] = workspace.unsaved_texts();
                    try {
                        if ((source.empty() || actions.save_text(source, "CyTextLab-source.txt")) &&
                            (comparison.empty() || actions.save_text(comparison, "CyTextLab-comparison.txt"))) {
                            if (workspace.case_modified()) {
                                workspace.command(ui::WorkspaceCommand::save_case);
                            }
                            context.quit_after_save = true;
                            context.confirm_quit = false;
                            ImGui::CloseCurrentPopup();
                        }
                    } catch (const std::exception& error) {
                        cyui::notify(error.what(), cyui::Tone::error, 6.0f);
                    }
                }
                ImGui::SameLine();
                if (cyui::button(cyui::trLabel("Quit without saving").c_str())) {
                    DestroyWindow(window.handle);
                }
                ImGui::SameLine();
                if (cyui::button(cyui::trLabel("Cancel").c_str())) {
                    context.confirm_quit = false;
                    ImGui::CloseCurrentPopup();
                }
                cyui::endModal();
            }
            if (plugin_failure) {
                cyui::callout(cyui::Tone::warning, cyui::tr("Some analysis plugins could not load.").c_str());
            }
            workspace.draw(actions);
        }
        ImGui::End();
        cyui::renderNotifications();
        ImGui::Render();
        if (capturing) {
            const auto clear = cyui::vec(cyui::palette().bg0);
            const float colour[]{clear.x, clear.y, clear.z, clear.w};
            renderer.context->OMSetRenderTargets(1, renderer.target.GetAddressOf(), nullptr);
            renderer.context->ClearRenderTargetView(renderer.target.Get(), colour);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            settled = workspace.busy() ? 0 : settled + 1;
            if (settled > 8 || frames > 3000) {
                capture(renderer, options.capture);
                return 0;
            }
            Sleep(5);
            continue;
        }
        renderer.present(smoke);
        if (context.quit_after_save) {
            context.quit_after_save = false;
            if (!workspace.case_modified()) {
                DestroyWindow(window.handle);
                return 0;
            }
            cyui::notify(cyui::tr("CyTextLab is still open because the case was not saved.").c_str(), cyui::Tone::warning);
        }
        if (confirm_after_frame) {
            confirm_after_frame = false;
            updates.start(app::UpdateCommand::confirm);
        }
        if (smoke && frames >= 1) {
            if (ImGui::GetDrawData()->TotalVtxCount <= 0) {
                throw std::runtime_error("The workspace produced no UI geometry");
            }
            return 0;
        }
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    bool smoke = false;
    try {
        int argc = 0;
        const std::unique_ptr<wchar_t*, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &argc), LocalFree);
        if (!args) {
            throw std::runtime_error("Could not parse command-line arguments");
        }
        Options options;
        const auto narrow = [](std::wstring_view value) {
            std::string result;
            for (const auto c : value) {
                result += static_cast<char>(c < 128 ? c : '?');
            }
            return result;
        };
        for (int index = 1; index < argc; ++index) {
            const int first = index;
            const std::wstring_view option = args.get()[index];
            const bool has_value = index + 1 < argc;
            std::optional<std::filesystem::path> relaunch_path;
            const auto absolute_path = [&](const wchar_t* value) {
                relaunch_path = *value ? std::filesystem::absolute(value) : std::filesystem::path{};
                return *relaunch_path;
            };
            if (option == L"--cy-updated-from" && has_value) {
                options.updated_from = narrow(args.get()[++index]);
                continue;
            } else if (option == L"--smoke-test") {
                options.smoke = true;
                smoke = true;
            } else if (option == L"--model-cache" && has_value) {
                options.model_cache = absolute_path(args.get()[++index]);
            } else if (option == L"--ca-bundle" && has_value) {
                throw std::invalid_argument("CyModelHub manages TLS certificates for detector downloads.");
            } else if (option == L"--export-html" && has_value) {
                options.export_html = args.get()[++index];
            } else if (option == L"--run-tools") {
                options.run_tools = true;
            } else if (option == L"--compare" && has_value) {
                options.comparison = absolute_path(args.get()[++index]);
            } else if (option == L"--capture" && has_value) {
                options.capture = args.get()[++index];
            } else if (option == L"--page" && has_value) {
                options.page = narrow(args.get()[++index]);
            } else if (option == L"--theme" && has_value) {
                options.theme = narrow(args.get()[++index]);
            } else if (option == L"--language" && has_value) {
                options.language = narrow(args.get()[++index]);
            } else if (!option.starts_with(L"--") && options.document.empty()) {
                options.document = absolute_path(args.get()[index]);
            } else {
                throw std::invalid_argument("Usage: CyTextLab [--model-cache DIR] [--compare FILE] [FILE]");
            }
            for (int argument = first; argument <= index; ++argument) {
                if (!options.relaunch_arguments.empty()) {
                    options.relaunch_arguments += L' ';
                }
                const std::wstring_view value = relaunch_path && argument == index
                    ? std::wstring_view(relaunch_path->native()) : std::wstring_view(args.get()[argument]);
                options.relaunch_arguments += app::quote_argument(value);
            }
        }
        return run(instance, show, options);
    } catch (const std::exception& error) {
        OutputDebugStringA(error.what());
        if (!smoke) {
            MessageBoxA(nullptr, error.what(), "CyTextLab", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}
