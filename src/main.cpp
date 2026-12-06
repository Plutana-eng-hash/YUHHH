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
static void DrawUI() {
    // Port of the original menu in Ch1nChun/ImGuiMenu-s, 8/menu phobia.
    // Preserve its 838x535 proportions, sidebar, panel coordinates and rose accent.
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float scale = std::min(1.0f, std::min((display.x - 24.0f) / 838.0f, (display.y - 24.0f) / 535.0f));
    const float w = 838.0f * scale, h = 535.0f * scale;
    const ImVec2 origin((display.x-w)*.5f, (display.y-h)*.5f);
    ImGui::SetNextWindowPos(origin, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w,h), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0,0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0,0,0,0));
    ImGui::Begin("##phobia_menu", nullptr, ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetWindowPos();
    draw->AddRectFilled(p, ImVec2(p.x+w,p.y+h), IM_COL32(26,26,26,255), 0.0f);
    draw->AddRectFilled(p, ImVec2(p.x+161*scale,p.y+h), IM_COL32(32,32,32,255), 0.0f);
    draw->AddRect(p, ImVec2(p.x+w,p.y+h), IM_COL32(50,50,50,255), 0.0f);
    draw->AddLine(ImVec2(p.x+161*scale,p.y+1),ImVec2(p.x+161*scale,p.y+h-1),IM_COL32(50,50,50,255),1.0f);
    auto S=[&](float v){return v*scale;};
    draw->AddText(ImVec2(p.x+S(24),p.y+S(26)),IM_COL32(110,110,110,255),"FROST");
    draw->AddText(ImVec2(p.x+S(24),p.y+S(49)),IM_COL32(174,139,148,255),"CLI");
    const char* groups[]={"Aimbot","Visuals","Miscellaneous"};
    const float groupY[]={81,210,348};
    for(int i=0;i<3;i++) draw->AddText(ImVec2(p.x+S(13),p.y+S(groupY[i])),IM_COL32(105,105,105,255),groups[i]);
    const float tabY[]={99,136,174,228,266,304,369,407,445};
    for(int i=0;i<9;i++){
        ImVec2 a(p.x+S(9),p.y+S(tabY[i]-2)), b(p.x+S(152),p.y+S(tabY[i]+29));
        if(menuTab==i) {
            draw->AddRectFilled(a,b,IM_COL32(41,41,41,255),0);
            draw->AddRectFilled(ImVec2(a.x,a.y+S(5)),ImVec2(a.x+S(2),b.y-S(5)),IM_COL32(174,139,148,255),2);
        }
        ImGui::SetCursorScreenPos(a);
        ImGui::InvisibleButton(menuTabs[i],ImVec2(S(143),S(31)));
        if(ImGui::IsItemClicked()) menuTab=i;
        draw->AddText(ImVec2(a.x+S(14),a.y+S(8)), menuTab==i?IM_COL32(255,255,255,255):IM_COL32(115,115,115,255), menuTabs[i]);
    }
    draw->AddRectFilled(ImVec2(p.x+S(9),p.y+S(486)),ImVec2(p.x+S(152),p.y+S(523)),IM_COL32(41,41,41,255),5);
    draw->AddRect(ImVec2(p.x+S(9),p.y+S(486)),ImVec2(p.x+S(152),p.y+S(523)),IM_COL32(50,50,50,255),0);
    draw->AddText(ImVec2(p.x+S(20),p.y+S(498)),IM_COL32(174,139,148,255),"F");
    draw->AddText(ImVec2(p.x+S(49),p.y+S(490)),IM_COL32(255,255,255,255),"Frost-Cli");
    draw->AddText(ImVec2(p.x+S(49),p.y+S(505)),IM_COL32(130,130,130,255),"Windows x64");
    ImGui::SetCursorPos(ImVec2(S(169),S(38)));
    // Content layout follows the source menu's exact panel positions and dimensions.
    auto panel = [&](const char* name, ImVec2 pos, ImVec2 size, auto fn) {
        ImGui::SetCursorPos(pos);
        ImGui::BeginChild(name, ImVec2(S(size.x),S(size.y)), false, ImGuiWindowFlags_NoScrollbar);
        ImDrawList* d=ImGui::GetWindowDrawList(); ImVec2 q=ImGui::GetWindowPos();
        d->AddRectFilled(q,ImVec2(q.x+S(size.x),q.y+S(size.y)),IM_COL32(32,32,32,255),0);
        d->AddRect(q,ImVec2(q.x+S(size.x),q.y+S(size.y)),IM_COL32(50,50,50,255),0);
        ImGui::SetCursorPos(ImVec2(S(10),S(8))); ImGui::TextColored(ImVec4(.42f,.42f,.42f,1),"%s",name);
        ImGui::SetCursorPos(ImVec2(S(10),S(29))); ImGui::PushItemWidth(-S(18)); fn(); ImGui::PopItemWidth();
        ImGui::EndChild();
    };
    const char* types[]={"Types","Auto Snipers","Select"};
    if(menuTab==0) {
        panel("Override config",ImVec2(S(169),S(38)),ImVec2(320,57),[&](){ImGui::Combo("##override",&menuCombo,types,3);});
        panel("General",ImVec2(S(169),S(134)),ImVec2(320,240),[&](){
            ImGui::Checkbox("Enable Particles",&menuChecks[0]); ImGui::SliderInt("Fov",&menuFov,0,100,"%d%%");
            ImGui::Checkbox("Autofire",&menuChecks[7]); ImGui::Checkbox("Autowall",&menuChecks[1]);
            ImGui::Checkbox("Silent aim",&menuChecks[2]); ImGui::Checkbox("Quick peek",&menuChecks[3]);
        });
        panel("Exploits",ImVec2(S(169),S(413)),ImVec2(320,107),[&](){
            ImGui::Checkbox("Lag Peek",&menuChecks[4]); ImGui::Checkbox("Hide Shots",&menuChecks[5]); ImGui::Checkbox("Double Tab",&menuChecks[6]);
        });
        panel("Accuracy",ImVec2(S(505),S(38)),ImVec2(320,286),[&](){
            ImGui::Checkbox("Automatic stop",&menuChecks[8]); ImGui::Combo("Combo",&menuCombo,types,3);
            ImGui::Checkbox("Hitchance",&menuChecks[9]); ImGui::SliderInt("Hitchance value",&menuHit,0,100,"%d%%");
            ImGui::SliderInt("Damage value",&menuDamage,0,100,"%d%%"); ImGui::SliderInt("Damage override value",&menuOverride,0,100,"%d%%");
        });
        panel("Misc",ImVec2(S(505),S(363)),ImVec2(320,157),[&](){
            ImGui::Checkbox("Prefer a pont",&menuChecks[11]); ImGui::Checkbox("Prefer body aim",&menuChecks[12]); ImGui::Checkbox("ignore limbs when moving",&menuChecks[13]);
        });
    } else if(menuTab==6) {
        panel("General",ImVec2(S(169),S(38)),ImVec2(320,240),[&](){
            ImGui::TextDisabled("Interface"); ImGui::Checkbox("Show snowfall",&showSnowOnMenu);
            ImGui::Checkbox("Enable snowfall",&autoSnow);
            ImGui::Checkbox("Start menu visible",&menuChecks[14]);
            ImGui::Separator(); ImGui::TextDisabled("Snow appearance");
            ImGui::SliderInt("Particle count",&snowCount,0,300);
            ImGui::SliderFloat("Fall speed",&snowSpeed,.1f,3.0f,"%.2fx");
            ImGui::SliderFloat("Flake size",&snowSize,.3f,2.5f,"%.2fx");
            ImGui::SliderFloat("Wind drift",&snowWind,-2.0f,2.0f,"%.2f");
        });
        panel("About",ImVec2(S(505),S(38)),ImVec2(320,240),[&](){
            ImGui::Text("Frost-Cli"); ImGui::TextDisabled("Windows x64");
            ImGui::Separator(); ImGui::TextWrapped("A compact desktop command workspace with an animated snowfall background.");
            if(ImGui::Button("Reset snow settings")){snowCount=105;snowSpeed=1;snowSize=1;snowWind=.35f;autoSnow=true;showSnowOnMenu=true;}
        });
    } else {
        panel(menuTabs[menuTab],ImVec2(S(169),S(38)),ImVec2(320,240),[&](){
            ImGui::TextDisabled("Options");
            if(menuTab==1) {
                ImGui::Checkbox("Enable advanced profile",&menuChecks[1]);
                ImGui::Checkbox("Use alternate profile",&menuChecks[2]);
                ImGui::SliderInt("Profile strength",&menuFov,0,100,"%d%%");
            } else if(menuTab==2) {
                ImGui::Checkbox("Show player labels",&menuChecks[3]);
                ImGui::Checkbox("Highlight teammates",&menuChecks[4]);
                ImGui::Checkbox("Show distance",&menuChecks[5]);
            } else if(menuTab==3) {
                ImGui::Checkbox("World indicators",&menuChecks[6]);
                ImGui::Checkbox("Show item markers",&menuChecks[7]);
                ImGui::Checkbox("Show objective markers",&menuChecks[8]);
            } else if(menuTab==4) {
                ImGui::Checkbox("Enable visual effects",&menuChecks[9]);
                ImGui::Checkbox("Reduced motion",&menuChecks[10]);
                ImGui::SliderFloat("Effect intensity",&snowSize,.3f,2.5f,"%.2fx");
            } else if(menuTab==5) {
                ImGui::Checkbox("Compact layout",&menuChecks[11]);
                ImGui::Checkbox("Show status bar",&menuChecks[12]);
                ImGui::Checkbox("Keep on top",&menuChecks[13]);
            } else if(menuTab==7) {
                ImGui::TextWrapped("Inventory panel"); ImGui::TextDisabled("No items loaded.");
                ImGui::Button("Refresh");
            } else if(menuTab==8) {
                ImGui::TextWrapped("Configuration profiles");
                ImGui::Button("Load default"); ImGui::SameLine(); ImGui::Button("Save current");
            }
        });
        panel("Details",ImVec2(S(505),S(38)),ImVec2(320,240),[&](){
            ImGui::TextDisabled("Frost-Cli");
            ImGui::Separator();
            ImGui::TextWrapped("These controls update the local interface preview only.");
        });
    }
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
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
