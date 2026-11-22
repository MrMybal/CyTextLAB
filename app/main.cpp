#include "models_panel.hpp"
#include "tools.hpp"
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
#include <fstream>
#include <stdexcept>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

using namespace cytextlab;
using Microsoft::WRL::ComPtr;

std::string utf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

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

std::optional<std::filesystem::path> choose_file(HWND owner, bool save) {
    std::array<wchar_t, 32768> buffer{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
    if (save) {
        constexpr auto name = std::wstring_view(L"CyTextLab-report.json");
        name.copy(buffer.data(), name.size());
        dialog.lpstrFilter = L"JSON (*.json)\0*.json\0\0";
        dialog.lpstrDefExt = L"json";
        dialog.Flags |= OFN_OVERWRITEPROMPT;
    } else {
        dialog.lpstrFilter = L"Text / Markdown\0*.txt;*.md;*.markdown\0All files\0*.*\0\0";
        dialog.Flags |= OFN_FILEMUSTEXIST;
    }
    if (save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog)) {
        return std::filesystem::path(buffer.data());
    }
    if (CommDlgExtendedError()) {
        throw std::runtime_error("The Windows file dialog failed");
    }
    return std::nullopt;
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

void set_language(const char* language, const std::filesystem::path& settings) {
    cyui::setLocale(language);
    std::error_code error;
    std::filesystem::create_directories(settings.parent_path(), error);
    std::ofstream stream(settings);
    stream << language << '\n';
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

void menu(const std::filesystem::path& settings, const std::filesystem::path& mcp_path,
          const std::filesystem::path& manual, bool has_manual, app::ModelsPanel& models) {
    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu(cyui::trLabel("Language").c_str())) {
            if (ImGui::MenuItem("English", nullptr, cyui::locale() == "en")) {
                set_language("en", settings);
            }
            if (ImGui::MenuItem("Français", nullptr, cyui::locale() == "fr")) {
                set_language("fr", settings);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("MCP")) {
            if (ImGui::MenuItem(cyui::trLabel("Copy MCP executable path").c_str())) {
                ImGui::SetClipboardText(utf8(mcp_path).c_str());
            }
            ImGui::EndMenu();
        }
        if (app::ModelsPanel::enabled && ImGui::MenuItem(cyui::trLabel("Models").c_str())) {
            models.open();
        }
        if (app::ModelsPanel::enabled && ImGui::BeginMenu(cyui::trLabel("Options").c_str())) {
            if (ImGui::MenuItem(cyui::trLabel("Installation storage").c_str())) {
                models.open(true);
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(cyui::trLabel("Help").c_str())) {
            if (ImGui::MenuItem(cyui::trLabel("Manual").c_str(), "F1", false, has_manual)) {
                open_manual(manual);
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }
}

int run(HINSTANCE instance, int show, bool smoke, const std::filesystem::path& document,
        const std::filesystem::path& model_cache, const std::filesystem::path& ca_bundle) {
    ImGui_ImplWin32_EnableDpiAwareness();
    const Window window(instance);
    Renderer renderer(window.handle);
    Gui gui(window.handle, renderer);
    ui::register_translations();
    app::ModelsPanel::register_translations();
    cyui::registerTranslations("fr", {{"Language", "Langue"}, {"Copy MCP executable path", "Copier le chemin du serveur MCP"},
                                       {"Help", "Aide"}, {"Manual", "Manuel"},
                                       {"Could not open the manual.", "Impossible d’ouvrir le manuel."},
                                       {"Some analysis plugins could not load.", "Certains plugins d’analyse n’ont pas pu être chargés."}});
    cyui::Config theme;
    theme.themeKey = "mid-grey";
    theme.density = cyui::Density::comfortable;
    theme.dpiScale = ImGui_ImplWin32_GetDpiScaleForHwnd(window.handle);
    cyui::apply(theme);
    cyui::loadFonts();
    const auto settings = app::application_data_directory() / "settings" / "language.txt";
    if (!smoke) {
        std::ifstream config(settings);
        std::string language;
        if (std::getline(config, language)) {
            cyui::setLocale(language.c_str());
        }
    }

    const auto directory = app::executable_directory();
    const auto mcp_path = directory / "CyTextLabMCP.exe";
    const auto manual = directory.parent_path() / "Documentation" / "Documentation.html";
    const auto has_manual = std::filesystem::is_regular_file(manual);
    ToolRegistry tools;
    const auto plugins = app::register_tools(tools, directory / "plugins", model_cache);
    const bool plugin_failure = std::ranges::any_of(plugins, [](const PluginLoadResult& result) {
        return result.status == PluginLoadStatus::failed;
    });
    ui::Workspace workspace(tools);
    app::ModelsPanel models(std::filesystem::absolute(model_cache), ca_bundle, [&] { return choose_folder(window.handle); });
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
    } else if (!document.empty()) {
        const auto suffix = document.extension().wstring();
        const auto markdown = CompareStringOrdinal(suffix.c_str(), -1, L".md", -1, TRUE) == CSTR_EQUAL ||
                              CompareStringOrdinal(suffix.c_str(), -1, L".markdown", -1, TRUE) == CSTR_EQUAL;
        const auto format = markdown ? TextFormat::markdown : TextFormat::plain;
        workspace.open_document(document, {"fr", format});
    }
    const ui::WorkspaceActions actions{
        [&] { return choose_file(window.handle, false); },
        [&](std::string_view report) {
            const auto path = choose_file(window.handle, true);
            if (!path) {
                return false;
            }
            std::ofstream stream(*path, std::ios::binary);
            stream.write(report.data(), static_cast<std::streamsize>(report.size()));
            stream.close();
            if (!stream) {
                throw std::runtime_error("Could not save the JSON report");
            }
            return true;
        },
    };
    if (!smoke) {
        ShowWindow(window.handle, show);
        UpdateWindow(window.handle);
    }

    for (int frames = 0;; ++frames) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                return 0;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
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
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        if (ImGui::Begin("##CyTextLab", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_MenuBar)) {
            menu(settings, mcp_path, manual, has_manual, models);
            if (has_manual && ImGui::IsKeyPressed(ImGuiKey_F1, false)) {
                open_manual(manual);
            }
            if (app::ModelsPanel::enabled) {
                const bool models_visible = models.draw();
                if (smoke && frames == 1 && !models_visible) {
                    throw std::runtime_error("The model manager did not render");
                }
            }
            if (plugin_failure) {
                cyui::callout(cyui::Tone::warning, cyui::tr("Some analysis plugins could not load.").c_str());
            }
            workspace.draw(actions);
        }
        ImGui::End();
        cyui::renderNotifications();
        ImGui::Render();
        renderer.present(smoke);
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
        auto cache = app::default_model_cache();
        std::filesystem::path ca_bundle;
        std::filesystem::path document;
        for (int index = 1; index < argc; ++index) {
            const std::wstring_view option = args.get()[index];
            if (option == L"--smoke-test") {
                smoke = true;
            } else if (option == L"--model-cache" && index + 1 < argc) {
                cache = args.get()[++index];
            } else if (option == L"--ca-bundle" && index + 1 < argc) {
                ca_bundle = args.get()[++index];
            } else if (!option.starts_with(L"--") && document.empty()) {
                document = args.get()[index];
            } else {
                throw std::invalid_argument("Usage: CyTextLab [--model-cache DIR] [--ca-bundle FILE] [FILE]");
            }
        }
        return run(instance, show, smoke, document, cache, ca_bundle);
    } catch (const std::exception& error) {
        OutputDebugStringA(error.what());
        if (!smoke) {
            MessageBoxA(nullptr, error.what(), "CyTextLab", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}
