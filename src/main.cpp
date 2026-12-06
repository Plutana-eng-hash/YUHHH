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
#include <functional>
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
    case WM_NCHITTEST: {
        // Drag the custom, borderless menu by its top header strip.
        POINT pt{ (LONG)(short)LOWORD(lParam), (LONG)(short)HIWORD(lParam) };
        ScreenToClient(hwnd, &pt);
        const int clientW = 900;
        const int menuLeft = (clientW - 838) / 2;
        const int menuTop = (650 - 535) / 2;
        if (pt.x >= menuLeft && pt.x <= menuLeft + 838 &&
            pt.y >= menuTop && pt.y <= menuTop + 34)
            return HTCAPTION;
        return HTCLIENT;
    }
    case WM_HOTKEY:
        if (wParam == 1) {
            g_insertWasDown = true;
            g_menuVisible = !g_menuVisible;
            if (g_menuVisible) {
                ShowWindow(hwnd, SW_SHOW);
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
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

struct Snow { ImVec2 p; float speed; float radius; float drift; float phase; float alpha; };
static std::vector<Snow> flakes;
static std::vector<std::string> history = {
    "Frost-Cli initialized.",
    "A quiet workspace for your commands.",
    "Type 'help' to see available commands."
};
static char command[256]{};
static bool autoSnow = true;
static int activePage = 0;
static int snowCount = 105;
static float snowSpeed = 1.0f;
static float snowSize = 1.0f;
static float snowWind = 0.35f;
static bool showSnowOnMenu = true;
static bool focusCommand = false;

static void Theme() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 0.0f;
    s.ChildRounding = 0.0f;
    s.FrameRounding = 0.0f;
    s.PopupRounding = 0.0f;
    s.ScrollbarRounding = 0.0f;
    s.GrabRounding = 0.0f;
    s.WindowPadding = ImVec2(16, 15);
    s.FramePadding = ImVec2(10, 8);
    s.ItemSpacing = ImVec2(9, 9);
    s.ItemInnerSpacing = ImVec2(7, 6);
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 0.0f;
    s.FrameBorderSize = 0.0f;
    s.PopupBorderSize = 0.0f;
    s.ScrollbarSize = 9.0f;
    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = ImVec4(.94f,.94f,.95f,1);
    c[ImGuiCol_TextDisabled] = ImVec4(.48f,.49f,.52f,1);
    c[ImGuiCol_WindowBg] = ImVec4(.025f,.026f,.03f,1);
    c[ImGuiCol_ChildBg] = ImVec4(.055f,.057f,.063f,1);
    c[ImGuiCol_PopupBg] = ImVec4(.07f,.072f,.08f,1);
    c[ImGuiCol_Border] = ImVec4(.18f,.19f,.21f,0);
    c[ImGuiCol_FrameBg] = ImVec4(.105f,.108f,.115f,1);
    c[ImGuiCol_FrameBgHovered] = ImVec4(.17f,.175f,.185f,1);
    c[ImGuiCol_FrameBgActive] = ImVec4(.22f,.225f,.235f,1);
    c[ImGuiCol_Button] = ImVec4(.15f,.155f,.165f,1);
    c[ImGuiCol_ButtonHovered] = ImVec4(.25f,.26f,.275f,1);
    c[ImGuiCol_ButtonActive] = ImVec4(.32f,.33f,.35f,1);
    c[ImGuiCol_Header] = ImVec4(.15f,.155f,.17f,1);
    c[ImGuiCol_HeaderHovered] = ImVec4(.22f,.23f,.245f,1);
    c[ImGuiCol_HeaderActive] = ImVec4(.28f,.29f,.31f,1);
    c[ImGuiCol_CheckMark] = ImVec4(.96f,.96f,.98f,1);
    c[ImGuiCol_SliderGrab] = ImVec4(.72f,.73f,.76f,1);
    c[ImGuiCol_SliderGrabActive] = ImVec4(.96f,.96f,.98f,1);
    c[ImGuiCol_Separator] = ImVec4(.22f,.23f,.25f,.9f);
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
static float Random01() { return (float)(rand() % 10000) / 9999.0f; }
static void ResetSnowflake(Snow& f, float width, float height, bool randomY) {
    f.p = ImVec2(Random01() * std::max(1.0f, width), randomY ? Random01() * std::max(1.0f, height) : -8.0f);
    f.speed = 22.0f + Random01() * 58.0f;
    f.radius = 0.65f + Random01() * 1.8f;
    f.drift = -12.0f + Random01() * 24.0f;
    f.phase = Random01() * 6.28318f;
    f.alpha = 75.0f + Random01() * 145.0f;
}
static void Snowfall() {
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (flakes.size() != (size_t)snowCount) {
        flakes.resize((size_t)snowCount);
        for (auto& f : flakes) ResetSnowflake(f, size.x, size.y, true);
    }
    const float dt = std::min(ImGui::GetIO().DeltaTime, .04f);
    for (auto& f : flakes) {
        f.phase += dt * (0.7f + f.speed * .012f);
        if (autoSnow) {
            f.p.y += f.speed * snowSpeed * dt;
            f.p.x += (f.drift * snowWind + sinf(f.phase) * 5.0f) * dt;
        }
        if (f.p.y > size.y + 12.0f || f.p.x < -12.0f || f.p.x > size.x + 12.0f)
            ResetSnowflake(f, size.x, size.y, false);
        if (showSnowOnMenu || f.p.x < 190.0f || f.p.x > size.x - 190.0f) {
            const float r = f.radius * snowSize;
            const ImU32 glow = IM_COL32(235,235,240,(int)(f.alpha * .15f));
            const ImU32 core = IM_COL32(248,248,252,(int)f.alpha);
            draw->AddCircleFilled(f.p, r * 2.4f, glow, 10);
            draw->AddCircleFilled(f.p, r, core, 8);
            if (r > 1.25f)
                draw->AddLine(ImVec2(f.p.x-r*2.4f,f.p.y),ImVec2(f.p.x+r*2.4f,f.p.y),IM_COL32(255,255,255,(int)(f.alpha*.45f)),.55f);
        }
    }
}
static void Panel(const char* title, const char* subtitle) {
    ImGui::TextColored(ImVec4(.48f,.79f,1,1), "%s", title);
    ImGui::TextDisabled("%s", subtitle);
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
}
static bool menuChecks[16] = { true, true, true, true, true, true, true, false, true, true, true, false, true, true, false, true };
static int menuCombo = 0;
static int menuFov = 100, menuHit = 0, menuDamage = 20, menuOverride = 56;
static int menuTab = 0;
static const char* menuTabs[] = { "Legit Bot", "Rage Bot", "Anti-Aims", "Players", "World", "View", "Main", "Inventory", "Configs" };
static void MenuPanel(const char* title, ImVec2 pos, ImVec2 size, const std::function<void()>& body) {
    ImGui::SetCursorPos(pos);
    ImGui::BeginChild(title, size, false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetWindowPos();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), IM_COL32(32,32,32,255), 5.0f);
    dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), IM_COL32(50,50,50,255), 5.0f);
    ImGui::SetCursorPos(ImVec2(10, 8));
    ImGui::TextColored(ImVec4(.42f,.42f,.42f,1), "%s", title);
    ImGui::SetCursorPos(ImVec2(10, 30));
    ImGui::PushItemWidth(-12);
    body();
    ImGui::PopItemWidth();
    ImGui::EndChild();
}
static bool particles = true;
static float dpi_scale = 1.0f;
static int m_tabs = 0;
static bool sourceMenuVisible = true;
static float open_alpha = 1.0f;

namespace render_ui {
    void rage_tab() {
        ImGui::SetCursorPos(ImVec2(169, 38));
        ImGui::MenuChild("Override config", ImVec2(320, 57));
        {
            const char* type[] = { "Auto Snipers (G3SG1, SCAR-20, SC...)", "Types", "Select" };
            static int combo = 0;
            ImGui::Combo(" ", &combo, type, IM_ARRAYSIZE(type));
        }
        ImGui::EndChild();

        ImGui::SetCursorPos(ImVec2(169, 134));
        ImGui::MenuChild("General", ImVec2(320, 240));
        {
            static bool active = true;
            static bool inactive = false;
            ImGui::Spacing();
            ImGui::Checkbox("Enable Particles", &particles);
            static int procent = 60;
            ImGui::SliderInt("Fov", &procent, 0, 100, "%d%%");
            ImGui::Checkbox("Autofire", &inactive);
            ImGui::Checkbox("Autowall", &active);
            ImGui::Checkbox("Silent aim", &active);
            ImGui::Checkbox("Quick peek", &active);
        }
        ImGui::EndChild();

        ImGui::SetCursorPos(ImVec2(169, 413));
        ImGui::MenuChild("Exploits", ImVec2(320, 107));
        {
            static bool active = true;
            ImGui::Spacing();
            ImGui::Checkbox("Lag Peek", &active);
            ImGui::Checkbox("Hide Shots", &active);
            ImGui::Checkbox("Double Tab", &active);
        }
        ImGui::EndChild();

        ImGui::SetCursorPos(ImVec2(505, 38));
        ImGui::MenuChild("Accuracy", ImVec2(320, 286));
        {
            static bool active = true;
            const char* type[] = { "Type", "Types", "Select" };
            static int combo = 0;
            ImGui::Spacing();
            ImGui::Checkbox("Automatic stop", &active);
            ImGui::Combo("Combo", &combo, type, IM_ARRAYSIZE(type));
            ImGui::Checkbox("Hitchance", &active);
            static int procentw = 60;
            ImGui::SliderInt("Hitchance value", &procentw, 0, 100, "%d%%");
            static int procente = 20;
            ImGui::SliderInt("Damage value", &procente, 0, 100, "%d%%");
            static int procent = 56;
            ImGui::SliderInt("Damage override value", &procent, 0, 100, "%d%%");
        }
        ImGui::EndChild();

        ImGui::SetCursorPos(ImVec2(505, 363));
        ImGui::MenuChild("Misc", ImVec2(320, 157));
        {
            static bool inactive = false;
            static bool active = true;
            ImGui::Spacing();
            ImGui::Checkbox("Prefer a pont", &inactive);
            ImGui::Checkbox("Prefer body aim", &active);
            ImGui::Checkbox("ignore limbs when moving", &active);
        }
        ImGui::EndChild();
    }

    void Particles() {
        if (!particles) return;
        const ImVec2 screen_size = ImGui::GetIO().DisplaySize;
        static ImVec2 particle_pos[100]{};
        static ImVec2 particle_target_pos[100]{};
        static float particle_speed[100]{};
        static float particle_radius[100]{};
        for (int i = 1; i < 50; ++i) {
            if (particle_pos[i].x == 0 || particle_pos[i].y == 0) {
                particle_pos[i].x = (float)(rand() % (int)std::max(1.0f, screen_size.x) + 1);
                particle_pos[i].y = 15.0f;
                particle_speed[i] = (float)(1 + rand() % 25);
                particle_radius[i] = (float)(rand() % 4);
                particle_target_pos[i].x = (float)(rand() % (int)std::max(1.0f, screen_size.x));
                particle_target_pos[i].y = screen_size.y * 2.0f;
            }
            const float particle_lerp = std::clamp(ImGui::GetIO().DeltaTime * (particle_speed[i] / 60.0f), 0.0f, 1.0f);
            particle_pos[i] = ImVec2(
                particle_pos[i].x + (particle_target_pos[i].x - particle_pos[i].x) * particle_lerp,
                particle_pos[i].y + (particle_target_pos[i].y - particle_pos[i].y) * particle_lerp);
            if (particle_pos[i].y > screen_size.y) particle_pos[i] = ImVec2(0, 0);
            ImGui::GetWindowDrawList()->AddCircleFilled(particle_pos[i], particle_radius[i],
                IM_COL32(174, 139, 148, 128));
        }
    }

    void RenderTab() {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImU32 muted = IM_COL32(105, 105, 105, (int)(255 * ImGui::GetStyle().Alpha));
        draw->AddText(poppins, 17, ImVec2(pos.x + 13, pos.y + 81), muted, "Aimbot");
        draw->AddText(poppins, 17, ImVec2(pos.x + 13, pos.y + 210), muted, "Visuals");
        draw->AddText(poppins, 17, ImVec2(pos.x + 13, pos.y + 348), muted, "Miscellaneous");

        ImGui::SetCursorPos(ImVec2(13, 99));
        if (ImGui::Rendertab("r", "Legit Bot", !m_tabs)) m_tabs = 0;
        ImGui::SetCursorPos(ImVec2(13, 136));
        if (ImGui::Rendertab("e", "Rage Bot", m_tabs == 1)) m_tabs = 1;
        ImGui::SetCursorPos(ImVec2(13, 174));
        if (ImGui::Rendertab("a", "Anti-Aims", m_tabs == 2)) m_tabs = 2;
        ImGui::SetCursorPos(ImVec2(13, 228));
        if (ImGui::Rendertab("x", "Players", m_tabs == 3)) m_tabs = 3;
        ImGui::SetCursorPos(ImVec2(13, 266));
        if (ImGui::Rendertab("w", "World", m_tabs == 4)) m_tabs = 4;
        ImGui::SetCursorPos(ImVec2(13, 304));
        if (ImGui::Rendertab("v", "View", m_tabs == 5)) m_tabs = 5;
        ImGui::SetCursorPos(ImVec2(13, 369));
        if (ImGui::Rendertab("z", "Main", m_tabs == 6)) m_tabs = 6;
        ImGui::SetCursorPos(ImVec2(13, 407));
        if (ImGui::Rendertab("s", "Inventory", m_tabs == 7)) m_tabs = 7;
        ImGui::SetCursorPos(ImVec2(13, 445));
        if (ImGui::Rendertab("c", "Configs", m_tabs == 8)) m_tabs = 8;
        switch (m_tabs) {
        case 0: rage_tab(); break;
        case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 8: break;
        }
    }

    void user_info() {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetWindowPos();
        draw->AddRectFilled(ImVec2(pos.x + 9, pos.y + 486), ImVec2(pos.x + 152, pos.y + 523),
            IM_COL32(41, 41, 41, (int)(255 * ImGui::GetStyle().Alpha)), 5.0f);
        draw->AddRect(ImVec2(pos.x + 9, pos.y + 486), ImVec2(pos.x + 152, pos.y + 523),
            IM_COL32(50, 50, 50, (int)(255 * ImGui::GetStyle().Alpha)), 5.0f);
        draw->AddText(ImVec2(pos.x + 49, pos.y + 488), IM_COL32(105,105,105,255), "(Frost-Cli)");
        draw->AddText(ImVec2(pos.x + 49, pos.y + 503), IM_COL32(255,255,255,255), "Windows x64");
        draw->AddCircleFilled(ImVec2(pos.x + 29, pos.y + 504), 12.0f, IM_COL32(174,139,148,255));
        draw->AddText(ImVec2(pos.x + 25, pos.y + 497), IM_COL32(255,255,255,255), "F");
    }

    void Decoration() {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetWindowPos();
        const int alpha = (int)(255 * ImGui::GetStyle().Alpha);
        draw->AddRectFilled(ImVec2(pos.x, pos.y), ImVec2(pos.x + 161, pos.y + 535),
            IM_COL32(32,32,32,alpha), 10.0f, ImDrawFlags_RoundCornersLeft);
        draw->AddRect(ImVec2(pos.x, pos.y), ImVec2(pos.x + 161, pos.y + 535),
            IM_COL32(50,50,50,alpha), 10.0f, ImDrawFlags_RoundCornersLeft);
        draw->AddRectFilled(ImVec2(pos.x + 160, pos.y), ImVec2(pos.x + 838, pos.y + 535),
            IM_COL32(26,26,26,alpha), 10.0f, ImDrawFlags_RoundCornersRight);
        draw->AddRect(ImVec2(pos.x + 160, pos.y), ImVec2(pos.x + 838, pos.y + 535),
            IM_COL32(50,50,50,alpha), 10.0f, ImDrawFlags_RoundCornersRight);
        draw->AddText(poppins, 20.0f, ImVec2(pos.x + 23, pos.y + 27), IM_COL32(245,245,245,alpha), "FROST-CLI");
    }

    void Render() {
        open_alpha = std::clamp(open_alpha + (2.0f * ImGui::GetIO().DeltaTime * (sourceMenuVisible ? 1.5f : -1.5f)), 0.0f, 1.0f);
        if (open_alpha <= 0.01f) return;
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        const float scale = std::min(1.0f, std::min((display.x - 24.0f) / 838.0f, (display.y - 24.0f) / 535.0f));
        const ImVec2 size(838.0f * scale, 535.0f * scale);
        ImGui::SetNextWindowPos(ImVec2((display.x-size.x)*0.5f, (display.y-size.y)*0.5f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(size, ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, open_alpha);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0,0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0,0,0,0));
        ImGui::Begin("Dear ImGui", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        Decoration();
        RenderTab();
        user_info();
        Particles();
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(4);
    }
}

static void DrawUI() {
    render_ui::Render();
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
    const int menuW = 900;
    const int menuH = 650;
    const int menuX = (screenW - menuW) / 2;
    const int menuY = (screenH - menuH) / 2;
    HWND hwnd = CreateWindowEx(
        WS_EX_TOPMOST | WS_EX_APPWINDOW | WS_EX_LAYERED,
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
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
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
