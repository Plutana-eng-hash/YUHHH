#include <windows.h>
#include <cstdio>
#include <d3d11.h>
#include <tchar.h>
#include <chrono>
#include <string>
#include <vector>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <ctime>
#include "imgui.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

// Definitions required by the repository's customized ImGui widgets.
float content_animation = 1.0f;
float accent_colour[4] = { 0.20f, 0.62f, 0.96f, 1.0f };
ImFont* poppins = nullptr;
ImFont* font_icon = nullptr;

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static IDXGISwapChain* g_swapChain = nullptr;
static ID3D11RenderTargetView* g_renderTarget = nullptr;
static bool g_running = true;
static bool g_imguiReady = false;
static bool g_menuVisible = true;
static bool g_insertWasDown = false;
static char g_logPath[MAX_PATH]{};
static void LogStartup(const char* message) {
    if (!g_logPath[0]) {
        // Store the diagnostic log beside the executable so it is easy to find.
        DWORD n = GetModuleFileNameA(nullptr, g_logPath, MAX_PATH);
        if (!n || n >= MAX_PATH) { g_logPath[0] = '\0'; return; }
        char* slash = strrchr(g_logPath, '\\');
        char* forwardSlash = strrchr(g_logPath, '/');
        if (forwardSlash && (!slash || forwardSlash > slash)) slash = forwardSlash;
        if (!slash) { g_logPath[0] = '\0'; return; }
        slash[1] = '\0';
        if (strlen(g_logPath) + strlen("Frost-Cli-startup.log") >= MAX_PATH) {
            g_logPath[0] = '\0'; return;
        }
        strcat_s(g_logPath, "Frost-Cli-startup.log");
    }
    FILE* file = nullptr;
    if (fopen_s(&file, g_logPath, "ab") == 0 && file) {
        SYSTEMTIME st{}; GetLocalTime(&st);
        fprintf(file, "[%02u:%02u:%02u.%03u] %s\r\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, message);
        fclose(file);
    }
}
static LONG WINAPI FrostUnhandledException(EXCEPTION_POINTERS* info) {
    char line[256]{};
    sprintf_s(line, "FATAL exception 0x%08lX at address %p",
        info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionCode : 0,
        info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionAddress : nullptr);
    LogStartup(line);
    char message[512]{};
    sprintf_s(message, "Frost-Cli crashed.\\n\\n%s\\n\\nDiagnostic log: %s", line, g_logPath);
    MessageBoxA(nullptr, message, "Frost-Cli crash", MB_OK | MB_ICONERROR);
    return EXCEPTION_EXECUTE_HANDLER;
}

static void CreateRenderTarget() {
    ID3D11Texture2D* backBuffer = nullptr;
    if (SUCCEEDED(g_swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) {
        g_device->CreateRenderTargetView(backBuffer, nullptr, &g_renderTarget);
        backBuffer->Release();
    }
}
static void CleanupRenderTarget() {
    if (g_renderTarget) { g_renderTarget->Release(); g_renderTarget = nullptr; }
}
static void CleanupDeviceD3D();
static bool CreateDeviceD3D(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferDesc.RefreshRate.Numerator = 60;
    desc.BufferDesc.RefreshRate.Denominator = 1;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    UINT flags = 0;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    D3D_FEATURE_LEVEL level{};
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, 2, D3D11_SDK_VERSION, &desc, &g_swapChain, &g_device, &level, &g_context);
    // Software fallback keeps the app usable on machines where hardware D3D is unavailable.
    if (FAILED(hr)) {
        CleanupDeviceD3D();
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, 2, D3D11_SDK_VERSION, &desc, &g_swapChain, &g_device, &level, &g_context);
    }
    if (FAILED(hr)) return false;
    CreateRenderTarget();
    return g_renderTarget != nullptr;
}
static void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_swapChain) { g_swapChain->Release(); g_swapChain = nullptr; }
    if (g_context) { g_context->Release(); g_context = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
}
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
static LRESULT WINAPI WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_imguiReady && ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return 1;
    switch (msg) {
    case WM_HOTKEY:
        if (wParam == 1) {
            g_insertWasDown = true;
            g_menuVisible = !g_menuVisible;
            if (g_menuVisible) {
                ShowWindow(hwnd, SW_SHOW);
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, GetSystemMetrics(SM_CXSCREEN),
                    GetSystemMetrics(SM_CYSCREEN), SWP_SHOWWINDOW);
                SetForegroundWindow(hwnd);
            } else {
                ShowWindow(hwnd, SW_HIDE);
            }
        }
        return 0;
    case WM_SIZE:
        if (g_device && g_swapChain && wParam != SIZE_MINIMIZED) {
            CleanupRenderTarget();
            if (SUCCEEDED(g_swapChain->ResizeBuffers(0, (UINT)LOWORD(lParam),
                (UINT)HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0))) CreateRenderTarget();
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY: PostQuitMessage(0); g_running = false; return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

struct Snow { ImVec2 p; float speed; float radius; float drift; };
static std::vector<Snow> flakes;
static std::vector<std::string> history = {
    "Frost-Cli initialized.",
    "A quiet workspace for your commands.",
    "Type 'help' to see available commands."
};
static char command[256]{};
static bool autoSnow = true;
static int activePage = 0;
static int snowCount = 90;
static bool focusCommand = false;

static void Theme() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 16.0f;
    s.ChildRounding = 12.0f;
    s.FrameRounding = 8.0f;
    s.PopupRounding = 10.0f;
    s.ScrollbarRounding = 10.0f;
    s.GrabRounding = 8.0f;
    s.WindowPadding = ImVec2(18, 16);
    s.FramePadding = ImVec2(11, 8);
    s.ItemSpacing = ImVec2(9, 9);
    s.ItemInnerSpacing = ImVec2(7, 6);
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 0.0f;
    s.FrameBorderSize = 0.0f;
    s.PopupBorderSize = 0.0f;
    s.ScrollbarSize = 10.0f;
    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = ImVec4(.88f,.94f,1,1);
    c[ImGuiCol_TextDisabled] = ImVec4(.43f,.56f,.70f,1);
    c[ImGuiCol_WindowBg] = ImVec4(.025f,.055f,.105f,1);
    c[ImGuiCol_ChildBg] = ImVec4(.045f,.085f,.145f,1);
    c[ImGuiCol_PopupBg] = ImVec4(.035f,.075f,.13f,1);
    c[ImGuiCol_Border] = ImVec4(.10f,.25f,.39f,0);
    c[ImGuiCol_FrameBg] = ImVec4(.075f,.14f,.22f,1);
    c[ImGuiCol_FrameBgHovered] = ImVec4(.10f,.22f,.34f,1);
    c[ImGuiCol_FrameBgActive] = ImVec4(.12f,.29f,.45f,1);
    c[ImGuiCol_Button] = ImVec4(.09f,.27f,.44f,1);
    c[ImGuiCol_ButtonHovered] = ImVec4(.12f,.39f,.61f,1);
    c[ImGuiCol_ButtonActive] = ImVec4(.08f,.23f,.38f,1);
    c[ImGuiCol_Header] = ImVec4(.08f,.23f,.37f,1);
    c[ImGuiCol_HeaderHovered] = ImVec4(.11f,.33f,.51f,1);
    c[ImGuiCol_HeaderActive] = ImVec4(.10f,.29f,.46f,1);
    c[ImGuiCol_CheckMark] = ImVec4(.40f,.80f,1,1);
    c[ImGuiCol_SliderGrab] = ImVec4(.25f,.66f,.95f,1);
    c[ImGuiCol_SliderGrabActive] = ImVec4(.48f,.83f,1,1);
    c[ImGuiCol_Separator] = ImVec4(.13f,.27f,.41f,.8f);
}
static void AddLine(const std::string& s) { history.push_back(s); if (history.size() > 250) history.erase(history.begin()); }
static void RunCommand() {
    std::string raw(command); std::string cmd = raw;
    std::transform(cmd.begin(), cmd.end(), cmd.begin(), [](unsigned char c){ return (char)tolower(c); });
    if (cmd.empty()) return;
    AddLine("> " + raw);
    if (cmd == "help") {
        AddLine("Available: help, clear, version, about, snow, time");
        AddLine("Frost-Cli is a local visual command workspace.");
    } else if (cmd == "clear") history.clear();
    else if (cmd == "version") AddLine("Frost-Cli v1.0.0 | Windows x64");
    else if (cmd == "about") AddLine("Frost-Cli — crisp tools, calm interface, winter-blue visuals.");
    else if (cmd == "snow") { autoSnow = !autoSnow; AddLine(autoSnow ? "Snowfall enabled." : "Snowfall paused."); }
    else if (cmd == "time") {
        auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        char buf[64]{}; ctime_s(buf, sizeof(buf), &now); std::string t(buf); if (!t.empty() && t.back() == '\n') t.pop_back(); AddLine(t);
    } else AddLine("Unknown command. Type 'help' for the command list.");
    command[0] = 0;
}
static void Snowfall() {
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    ImVec2 size = ImGui::GetIO().DisplaySize;
    if (flakes.size() != (size_t)snowCount) {
        flakes.resize(snowCount);
        for (auto& f : flakes) { f.p = ImVec2((float)(rand()%((int)size.x+1)), (float)(rand()%((int)size.y+1))); f.speed = 18.f + (rand()%55); f.radius = 1.f + (rand()%20)/10.f; f.drift = -8.f + (rand()%16); }
    }
    float dt = std::min(ImGui::GetIO().DeltaTime, .05f);
    for (auto& f : flakes) {
        if (autoSnow) { f.p.y += f.speed * dt; f.p.x += (f.drift + sinf(f.p.y*.015f)*7.f) * dt; }
        if (f.p.y > size.y + 5) { f.p.y = -5; f.p.x = (float)(rand()%std::max(1,(int)size.x)); }
        if (f.p.x < 0) f.p.x = size.x; if (f.p.x > size.x) f.p.x = 0;
        draw->AddCircleFilled(f.p, f.radius, IM_COL32(190,225,255, autoSnow ? 115 : 45));
    }
}
static void Panel(const char* title, const char* subtitle) {
    ImGui::TextColored(ImVec4(.48f,.79f,1,1), "%s", title);
    ImGui::TextDisabled("%s", subtitle);
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
}
static void DrawUI() {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 display = io.DisplaySize;

    // Paint the actual rounded Frost surface inside the layered window. The
    // pure-black pixels outside this shape are color-keyed transparent.
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    bg->AddRectFilled(ImVec2(2,2), ImVec2(display.x-2,display.y-2),
        IM_COL32(7,18,34,255), 18.0f);
    bg->AddRect(ImVec2(2,2), ImVec2(display.x-2,display.y-2),
        IM_COL32(42,91,132,150), 18.0f, 0, 1.0f);

    ImGui::SetNextWindowPos(ImVec2(0,0));
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 18.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14,14));
    ImGui::Begin("Frost-Cli##root", nullptr,
        ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
        ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBackground|
        ImGuiWindowFlags_NoBringToFrontOnFocus);

    // Header
    ImGui::BeginChild("header", ImVec2(0,48), false,
        ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::TextColored(ImVec4(.48f,.82f,1,1), "FROST");
    ImGui::SameLine(70);
    ImGui::TextDisabled("COMMAND WORKSPACE");
    ImGui::SameLine(ImGui::GetWindowWidth()-88);
    ImGui::TextColored(ImVec4(.36f,.82f,1,1), "● ONLINE");
    ImGui::EndChild();
    ImGui::Spacing();

    // Navigation and page content
    ImGui::BeginChild("sidebar", ImVec2(164,0), true);
    ImGui::TextColored(ImVec4(.48f,.82f,1,1), "WORKSPACE");
    ImGui::Spacing();
    if (ImGui::Selectable("   Overview", activePage==0, 0, ImVec2(0,38))) activePage=0;
    if (ImGui::Selectable("   Terminal", activePage==1, 0, ImVec2(0,38))) activePage=1;
    if (ImGui::Selectable("   Settings", activePage==2, 0, ImVec2(0,38))) activePage=2;
    ImGui::SetCursorPosY(ImGui::GetWindowHeight()-76);
    ImGui::Separator();
    ImGui::TextColored(ImVec4(.38f,.78f,1,1), "●  READY");
    ImGui::TextDisabled("Frost-Cli 1.0.0");
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("page", ImVec2(0,0), false);
    if (activePage==0) {
        ImGui::TextDisabled("OVERVIEW  /  HOME");
        ImGui::Spacing();
        ImGui::Text("Welcome to Frost-Cli");
        ImGui::TextDisabled("A calm, compact command workspace.");
        ImGui::Spacing();
        ImGui::BeginChild("welcome-card", ImVec2(0,142), true);
        ImGui::TextColored(ImVec4(.50f,.83f,1,1), "FROST-CLI");
        ImGui::SetWindowFontScale(1.25f);
        ImGui::Text("A clearer way to work.");
        ImGui::SetWindowFontScale(1.0f);
        ImGui::TextDisabled("Quick access to your local tools and commands.");
        ImGui::Spacing();
        if (ImGui::Button("Open terminal", ImVec2(142,34))) activePage=1;
        ImGui::EndChild();
        ImGui::Spacing();
        ImGui::Columns(2, nullptr, false);
        ImGui::BeginChild("version-card", ImVec2(0,82), true);
        ImGui::TextDisabled("VERSION");
        ImGui::Text("1.0.0");
        ImGui::EndChild();
        ImGui::NextColumn();
        ImGui::BeginChild("snow-card", ImVec2(0,82), true);
        ImGui::TextDisabled("SNOWFALL");
        ImGui::TextColored(ImVec4(.48f,.82f,1,1), "%s", autoSnow ? "ACTIVE" : "PAUSED");
        ImGui::EndChild();
        ImGui::Columns(1);
        ImGui::Spacing();
        ImGui::Text("QUICK COMMANDS");
        if (ImGui::Button("help")) { activePage=1; strcpy_s(command,"help"); focusCommand=true; }
        ImGui::SameLine();
        if (ImGui::Button("about")) { activePage=1; strcpy_s(command,"about"); focusCommand=true; }
        ImGui::SameLine();
        if (ImGui::Button("time")) { activePage=1; strcpy_s(command,"time"); focusCommand=true; }
    } else if (activePage==1) {
        ImGui::TextDisabled("WORKSPACE  /  TERMINAL");
        ImGui::Spacing();
        ImGui::Text("Terminal");
        ImGui::TextDisabled("Built-in commands only. No arbitrary shell execution.");
        ImGui::Spacing();
        ImGui::BeginChild("output", ImVec2(0,-54), true);
        for (const auto& line : history) ImGui::TextWrapped("%s", line.c_str());
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()-8) ImGui::SetScrollHereY(1.f);
        ImGui::EndChild();
        ImGui::SetNextItemWidth(-88);
        if (focusCommand) { ImGui::SetKeyboardFocusHere(); focusCommand=false; }
        bool enter = ImGui::InputText("##command", command, sizeof(command), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (ImGui::Button("Run", ImVec2(78,0)) || enter) RunCommand();
    } else {
        ImGui::TextDisabled("PREFERENCES  /  SETTINGS");
        ImGui::Spacing();
        ImGui::Text("Settings");
        ImGui::TextDisabled("Personalize the look and feel of Frost-Cli.");
        ImGui::Spacing();
        ImGui::BeginChild("effects-card", ImVec2(0,174), true);
        ImGui::TextColored(ImVec4(.50f,.83f,1,1), "VISUAL EFFECTS");
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::Checkbox("Enable snowfall", &autoSnow);
        ImGui::Spacing();
        ImGui::Text("Snow density");
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderInt("##snow-density", &snowCount, 15, 220, "%d flakes");
        ImGui::TextDisabled("Controls how many snow particles appear in the background.");
        ImGui::EndChild();
        ImGui::Spacing();
        ImGui::BeginChild("appearance-card", ImVec2(0,104), true);
        ImGui::TextColored(ImVec4(.50f,.83f,1,1), "APPEARANCE");
        ImGui::Separator();
        ImGui::Text("Midnight navy");
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(.43f,.79f,1,1), "● Ice blue");
        ImGui::TextDisabled("Frost's blue theme is always enabled.");
        ImGui::EndChild();
        ImGui::Spacing();
        ImGui::BeginChild("about-card", ImVec2(0,78), true);
        ImGui::TextColored(ImVec4(.50f,.83f,1,1), "ABOUT");
        ImGui::TextDisabled("Frost-Cli 1.0.0  ·  Lightweight desktop command workspace");
        ImGui::EndChild();
    }
    ImGui::EndChild();
    ImGui::End();
    ImGui::PopStyleVar(2);
}
int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int) {
    SetUnhandledExceptionFilter(FrostUnhandledException);
    LogStartup("Process started.");
    SetProcessDPIAware();
    WNDCLASSEX wc{sizeof(WNDCLASSEX), CS_CLASSDC, WndProc, 0, 0, instance, nullptr, nullptr, nullptr, nullptr, _T("FrostCliWindow"), nullptr};
    if (!RegisterClassEx(&wc)) {
        LogStartup("RegisterClassEx failed.");
        MessageBox(nullptr, _T("Could not register the Frost-Cli window class."), _T("Frost-Cli startup error"), MB_ICONERROR | MB_OK);
        return 1;
    }

    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    const int menuW = 820;
    const int menuH = 560;
    const int menuX = (screenW - menuW) / 2;
    const int menuY = (screenH - menuH) / 2;
    HWND hwnd = CreateWindowEx(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        wc.lpszClassName, _T("Frost-Cli"),
        WS_POPUP, menuX, menuY, menuW, menuH, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        LogStartup("CreateWindowEx failed.");
        MessageBox(nullptr, _T("Could not create the Frost-Cli overlay window."), _T("Frost-Cli startup error"), MB_ICONERROR | MB_OK);
        UnregisterClass(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    // Color-key only the unused black pixels around the rounded menu surface.
    // This avoids the solid black rectangular backing and visible window edge.
    SetLayeredWindowAttributes(hwnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
    LogStartup("Window created; initializing Direct3D.");
    if (!CreateDeviceD3D(hwnd)) {
        LogStartup("Direct3D initialization failed.");
        CleanupDeviceD3D();
        MessageBox(hwnd, _T("Direct3D 11 initialization failed. Update your graphics driver and try again."),
            _T("Frost-Cli graphics error"), MB_ICONERROR | MB_OK);
        DestroyWindow(hwnd);
        UnregisterClass(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    LogStartup("Direct3D initialized; creating ImGui context.");
    LogStartup("Checking Dear ImGui version.");
    IMGUI_CHECKVERSION();
    LogStartup("Creating Dear ImGui context.");
    ImGui::CreateContext();
    if (!ImGui::GetCurrentContext()) {
        LogStartup("ImGui::CreateContext returned without a current context.");
        MessageBox(hwnd, _T("Dear ImGui failed to create its context."), _T("Frost-Cli startup error"), MB_ICONERROR | MB_OK);
        CleanupDeviceD3D();
        DestroyWindow(hwnd);
        UnregisterClass(wc.lpszClassName, wc.hInstance);
        return 1;
    }
    LogStartup("ImGui context created; reading font atlas.");
    ImGuiIO& startupIO = ImGui::GetIO();
    if (!startupIO.Fonts) {
        LogStartup("ImGui font atlas pointer is null.");
        ImGui::DestroyContext();
        CleanupDeviceD3D();
        DestroyWindow(hwnd);
        UnregisterClass(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    // A newly created ImGui context has an empty font atlas until a font is
    // explicitly added. Add the built-in default font before indexing Fonts[0].
    if (startupIO.Fonts->Fonts.empty()) {
        LogStartup("Font atlas is empty; adding Dear ImGui default font.");
        ImFont* defaultFont = startupIO.Fonts->AddFontDefault();
        if (!defaultFont || startupIO.Fonts->Fonts.empty()) {
            LogStartup("Failed to add Dear ImGui default font.");
            ImGui::DestroyContext();
            CleanupDeviceD3D();
            DestroyWindow(hwnd);
            UnregisterClass(wc.lpszClassName, wc.hInstance);
            return 1;
        }
    }
    poppins = startupIO.Fonts->Fonts[0];
    font_icon = poppins;
    LogStartup("Default font added and assigned.");
    LogStartup("Default font assigned; applying Frost theme.");
    Theme();
    LogStartup("Frost theme applied.");

    const bool win32BackendReady = ImGui_ImplWin32_Init(hwnd);
    const bool dx11BackendReady = win32BackendReady && ImGui_ImplDX11_Init(g_device, g_context);
    if (!win32BackendReady || !dx11BackendReady) {
        LogStartup("Dear ImGui backend initialization failed.");
        MessageBox(hwnd, _T("Dear ImGui could not initialize its Windows/DirectX backends."),
            _T("Frost-Cli startup error"), MB_ICONERROR | MB_OK);
        if (win32BackendReady) ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        CleanupDeviceD3D();
        DestroyWindow(hwnd);
        UnregisterClass(wc.lpszClassName, wc.hInstance);
        return 1;
    }
    g_imguiReady = true;
    LogStartup("ImGui initialized; showing window.");

    // Poll Insert once per message-loop iteration. Mixing RegisterHotKey with
    // GetAsyncKeyState caused two independent toggle paths and visible flash/reopen races.
    SetWindowPos(hwnd, HWND_TOPMOST, menuX, menuY, menuW, menuH, SWP_SHOWWINDOW);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    UpdateWindow(hwnd);

    LogStartup("Entering render loop.");
    while (g_running) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (!g_running) break;

        // One edge-triggered Insert handler for both visible and hidden states.
        // A held key can only toggle once; key-up rearms the next press.
        const bool insertDown = (GetAsyncKeyState(VK_INSERT) & 0x8000) != 0;
        if (insertDown && !g_insertWasDown) {
            g_menuVisible = !g_menuVisible;
            if (g_menuVisible) {
                ShowWindow(hwnd, SW_SHOW);
                SetWindowPos(hwnd, HWND_TOPMOST, menuX, menuY, menuW, menuH, SWP_SHOWWINDOW);
                SetForegroundWindow(hwnd);
            } else {
                ShowWindow(hwnd, SW_HIDE);
            }
        }
        g_insertWasDown = insertDown;
        if (!g_menuVisible) {
            Sleep(10);
            continue;
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        Snowfall();
        DrawUI();
        ImGui::Render();

        const float clear[4] = { 0.f, 0.f, 0.f, 1.f };
        g_context->OMSetRenderTargets(1, &g_renderTarget, nullptr);
        g_context->ClearRenderTargetView(g_renderTarget, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swapChain->Present(1, 0);

    }

    LogStartup("Render loop ended; shutting down.");
    g_imguiReady = false;
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClass(wc.lpszClassName, wc.hInstance);
    return 0;
}
