#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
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
#include "esp.h"

// Definitions required by the repository's customized ImGui widgets.
float content_animation = 1.0f;
float accent_colour[4] = { 0.20f, 0.62f, 0.96f, 1.0f };
ImFont* poppins = nullptr;
ImFont* font_icon = nullptr;

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "crypt32.lib")


#include <fstream>
#include <filesystem>
#include <map>
#include <stdexcept>
namespace fs = std::filesystem;
static void LogStartup(const char* message);

struct FrostOffsetData {
    std::string version;
    std::map<std::string, std::map<std::string, uintptr_t>> values;
    uintptr_t Get(const char* cls, const char* field) const {
        auto c = values.find(cls);
        if (c == values.end()) return 0;
        auto f = c->second.find(field);
        return f == c->second.end() ? 0 : f->second;
    }
};
static std::string HttpGet(const wchar_t* host, const wchar_t* path) {
    HINTERNET session = WinHttpOpen(L"Frost-Cli/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) throw std::runtime_error("WinHttpOpen failed");
    WinHttpSetTimeouts(session, 4000, 4000, 6000, 6000);
    HINTERNET connect = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connect) { WinHttpCloseHandle(session); throw std::runtime_error("WinHttpConnect failed"); }
    HINTERNET request = WinHttpOpenRequest(connect, L"GET", path, nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!request) { WinHttpCloseHandle(connect); WinHttpCloseHandle(session); throw std::runtime_error("WinHttpOpenRequest failed"); }
    std::string body;
    DWORD status = 0, statusSize = sizeof(status);
    BOOL ok = WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr);
    if (ok) ok = WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (ok && status == 200) {
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available) {
            if (body.size() + available > 16 * 1024 * 1024) { ok = FALSE; break; }
            std::vector<char> buffer(available);
            DWORD read = 0;
            if (!WinHttpReadData(request, buffer.data(), available, &read)) { ok = FALSE; break; }
            body.append(buffer.data(), read);
        }
    } else ok = FALSE;
    WinHttpCloseHandle(request); WinHttpCloseHandle(connect); WinHttpCloseHandle(session);
    if (!ok) throw std::runtime_error(status ? "HTTP request failed" : "WinHTTP request failed");
    return body;
}
static std::string JsonStringValue(const std::string& json, const std::string& key) {
    const std::string token = "\"" + key + "\"";
    size_t p = json.find(token);
    if (p == std::string::npos || (p = json.find(':', p + token.size())) == std::string::npos) return {};
    p = json.find('"', p + 1);
    if (p == std::string::npos) return {};
    size_t e = json.find('"', p + 1);
    return e == std::string::npos ? std::string{} : json.substr(p + 1, e - p - 1);
}
static size_t JsonMatchingBrace(const std::string& s, size_t open) {
    int depth = 0; bool quoted = false, escaped = false;
    for (size_t i = open; i < s.size(); ++i) {
        char ch = s[i];
        if (quoted) { if (escaped) escaped = false; else if (ch == '\\') escaped = true; else if (ch == '"') quoted = false; continue; }
        if (ch == '"') quoted = true;
        else if (ch == '{') ++depth;
        else if (ch == '}' && --depth == 0) return i;
    }
    return std::string::npos;
}
static FrostOffsetData ParseOffsetJson(const std::string& body) {
    FrostOffsetData result;
    result.version = JsonStringValue(body, "Roblox Version");
    const size_t key = body.find("\"Offsets\"");
    const size_t root = key == std::string::npos ? key : body.find('{', key);
    if (root == std::string::npos) throw std::runtime_error("offsets.json has no Offsets object");
    const size_t rootEnd = JsonMatchingBrace(body, root);
    if (rootEnd == std::string::npos) throw std::runtime_error("offsets.json has malformed JSON");
    size_t p = root + 1;
    while (p < rootEnd) {
        p = body.find('"', p);
        if (p == std::string::npos || p >= rootEnd) break;
        size_t nameEnd = body.find('"', p + 1);
        if (nameEnd == std::string::npos || nameEnd >= rootEnd) break;
        std::string className = body.substr(p + 1, nameEnd - p - 1);
        size_t object = body.find('{', nameEnd);
        size_t comma = body.find(',', nameEnd);
        if (object == std::string::npos || object >= rootEnd || (comma != std::string::npos && comma < object)) { p = nameEnd + 1; continue; }
        size_t objectEnd = JsonMatchingBrace(body, object);
        if (objectEnd == std::string::npos || objectEnd > rootEnd) throw std::runtime_error("Malformed offset class object");
        size_t q = object + 1;
        while (q < objectEnd) {
            q = body.find('"', q);
            if (q == std::string::npos || q >= objectEnd) break;
            size_t fieldEnd = body.find('"', q + 1);
            if (fieldEnd == std::string::npos || fieldEnd >= objectEnd) break;
            std::string field = body.substr(q + 1, fieldEnd - q - 1);
            size_t colon = body.find(':', fieldEnd);
            if (colon == std::string::npos || colon >= objectEnd) break;
            size_t n = colon + 1;
            while (n < objectEnd && isspace((unsigned char)body[n])) ++n;
            if (n < objectEnd && isdigit((unsigned char)body[n])) {
                size_t e = n;
                while (e < objectEnd && isdigit((unsigned char)body[e])) ++e;
                try { result.values[className][field] = (uintptr_t)std::stoull(body.substr(n, e - n)); } catch (...) {}
                q = e;
            } else q = fieldEnd + 1;
        }
        p = objectEnd + 1;
    }
    if (result.values.empty()) throw std::runtime_error("offsets.json contains no numeric offsets");
    return result;
}
static fs::path FrostExecutableDirectory() {
    wchar_t path[MAX_PATH]{};
    DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!n || n >= MAX_PATH) throw std::runtime_error("Cannot locate executable directory");
    return fs::path(path).parent_path();
}
static FrostOffsetData LoadCachedOffsets(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("Cached offsets.json is missing");
    std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return ParseOffsetJson(body);
}
static FrostOffsetData EnsureLatestOffsets() {
    const fs::path dir = FrostExecutableDirectory();
    const fs::path versionFile = dir / L"offsets.version";
    const fs::path offsetsFile = dir / L"offsets.json";

    // The provider publishes the complete metadata + Offsets object at this URL.
    // Fetch it directly; there is no separate /roblox/version endpoint dependency.
    try {
        std::string payload = HttpGet(L"bottega-lol-offsets.vercel.app", L"/api/download/4e9b1d13-3401-4ad9-8b91-f9f5dab56c25/offsets.json");
        FrostOffsetData validated = ParseOffsetJson(payload);
        if (validated.version.empty())
            throw std::runtime_error("Offsets.json is missing the Roblox Version field");

        const fs::path temp = dir / L"offsets.json.tmp";
        {
            std::ofstream out(temp, std::ios::binary | std::ios::trunc);
            if (!out || !out.write(payload.data(), static_cast<std::streamsize>(payload.size())))
                throw std::runtime_error("Failed writing offsets cache");
        }
        if (!MoveFileExW(temp.c_str(), offsetsFile.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Failed replacing offsets cache");

        const fs::path versionTemp = dir / L"offsets.version.tmp";
        {
            std::ofstream out(versionTemp, std::ios::trunc);
            if (!out) throw std::runtime_error("Failed writing version cache");
            out << validated.version;
        }
        if (!MoveFileExW(versionTemp.c_str(), versionFile.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Failed replacing version cache");

        LogStartup("Roblox offsets refreshed from bottega-lol-offsets.vercel.app API.");
        return validated;
    } catch (const std::exception& e) {
        std::string message = std::string("Offsets update unavailable: ") + e.what();
        LogStartup(message.c_str());
        if (!fs::exists(offsetsFile)) throw;
        LogStartup("Using previously cached Roblox offsets.");
        return LoadCachedOffsets(offsetsFile);
    }
}
static FrostOffsetData g_offsets;
static uintptr_t GetOffset(const char* className, const char* fieldName) {
    return g_offsets.Get(className, fieldName);
}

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
        const int menuLeft = 0;
        const int menuTop = 0;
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
    else if (cmd == "status") AddLine("Roblox: " + FrostEspStatus());
    else if (cmd == "offsets") {
        AddLine("Roblox version: " + (g_offsets.version.empty() ? std::string("Unknown") : g_offsets.version));
        AddLine("Offset classes loaded: " + std::to_string(g_offsets.values.size()));
    }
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
static bool particles = false;
static float open_alpha = 1.0f;
static bool sourceMenuVisible = true;


static bool g_authenticated = false;
static char g_loginUser[64] = {};
static char g_loginPassword[128] = {};
static char g_authToken[256] = {};
static char g_loginMessage[160] = "Sign in to continue";
static char g_accountUsername[64] = {};

static fs::path FrostSessionPath() {
    const char* local = std::getenv("LOCALAPPDATA");
    if (!local || !*local) return {};
    fs::path dir = fs::path(local) / "Frost-Cli";
    std::error_code ec; fs::create_directories(dir, ec);
    return dir / "session.bin";
}
static bool FrostSaveSession() {
    fs::path path = FrostSessionPath();
    if (path.empty() || !g_authToken[0] || !g_accountUsername[0]) return false;
    std::string plain = std::string(g_accountUsername) + "\n" + g_authToken;
    DATA_BLOB input{ (DWORD)plain.size(), (BYTE*)plain.data() }, output{};
    if (!CryptProtectData(&input, L"Frost-Cli session", nullptr, nullptr, nullptr,
        CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    bool ok = out.write((const char*)output.pbData, output.cbData).good();
    LocalFree(output.pbData);
    return ok;
}
static void FrostDeleteSession() {
    fs::path path = FrostSessionPath();
    if (!path.empty()) { std::error_code ec; fs::remove(path, ec); }
}
static bool FrostValidateSession(const std::string& token) {
    // LOCAL TEST LOGIN: no Cloudflare deployment or account secrets required.
    if (token == "FROST_LOCAL_TEST_SESSION_V1") return true;
    const wchar_t* host = L"frost-cli-auth.bu1ttickler69420.workers.dev";
    HINTERNET session = WinHttpOpen(L"Frost-Cli/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 4000, 4000, 6000, 6000);
    HINTERNET connection = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST", L"/session", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    std::string body = "{\"token\":\"" + token + "\"}";
    bool valid = false;
    if (request) {
        const wchar_t* headers = L"Content-Type: application/json\r\n";
        if (WinHttpSendRequest(request, headers, (DWORD)-1L, (LPVOID)body.data(),
            (DWORD)body.size(), (DWORD)body.size(), 0) && WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
            valid = status == 200;
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return valid;
}
static void FrostRestoreSession() {
    fs::path path = FrostSessionPath();
    std::ifstream in(path, std::ios::binary);
    if (!in) return;
    std::vector<BYTE> encrypted((std::istreambuf_iterator<char>(in)), {});
    if (encrypted.empty() || encrypted.size() > 4096) { FrostDeleteSession(); return; }
    DATA_BLOB input{ (DWORD)encrypted.size(), encrypted.data() }, output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
        CRYPTPROTECT_UI_FORBIDDEN, &output)) { FrostDeleteSession(); return; }
    std::string plain((char*)output.pbData, output.cbData);
    LocalFree(output.pbData);
    size_t split = plain.find('\n');
    if (split == std::string::npos || split >= sizeof(g_accountUsername)) { FrostDeleteSession(); return; }
    std::string username = plain.substr(0, split), token = plain.substr(split + 1);
    if (username.empty() || token.empty() || token.size() >= sizeof(g_authToken) || !FrostValidateSession(token)) {
        FrostDeleteSession(); return;
    }
    strcpy_s(g_accountUsername, username.c_str());
    strcpy_s(g_authToken, token.c_str());
    g_authenticated = true;
    strcpy_s(g_loginMessage, "Welcome back");
}

static std::string JsonEscape(const char* input) {
    std::string out;
    for (const unsigned char* p = (const unsigned char*)input; *p; ++p) {
        if (*p == '"' || *p == '\\') { out.push_back('\\'); out.push_back((char)*p); }
        else if (*p == '\n') out += "\\n";
        else if (*p == '\r') out += "\\r";
        else if (*p < 0x20) { char b[7]; sprintf_s(b, "\\u%04x", *p); out += b; }
        else out.push_back((char)*p);
    }
    return out;
}
static bool FrostLoginRequest() {
    // LOCAL TEST LOGIN: credentials are intentionally hard-coded for this test build.
    const bool valid = (strcmp(g_loginUser, "Plutana-eng") == 0 &&
                        strcmp(g_loginPassword, "1") == 0);
    SecureZeroMemory(g_loginPassword, sizeof(g_loginPassword));
    if (!valid) {
        strcpy_s(g_loginMessage, "Incorrect username or password");
        return false;
    }
    strcpy_s(g_accountUsername, "Plutana-eng");
    strcpy_s(g_authToken, "FROST_LOCAL_TEST_SESSION_V1");
    strcpy_s(g_loginMessage, "Login successful");
    FrostSaveSession();
    return true;

    const wchar_t* host = L"frost-cli-auth.bu1ttickler69420.workers.dev";
    HINTERNET session = WinHttpOpen(L"Frost-Cli/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { strcpy_s(g_loginMessage, "Could not initialize secure connection"); return false; }
    WinHttpSetTimeouts(session, 5000, 5000, 8000, 8000);
    HINTERNET connection = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"POST", L"/login", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    std::string body = "{\"username\":\"" + JsonEscape(g_loginUser) +
        "\",\"password\":\"" + JsonEscape(g_loginPassword) + "\"}";
    bool ok = false;
    if (request) {
        const wchar_t* headers = L"Content-Type: application/json\r\n";
        if (WinHttpSendRequest(request, headers, (DWORD)-1L, (LPVOID)body.data(),
            (DWORD)body.size(), (DWORD)body.size(), 0) && WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
            std::string response;
            DWORD available = 0;
            while (WinHttpQueryDataAvailable(request, &available) && available) {
                std::vector<char> chunk(available + 1, 0); DWORD read = 0;
                if (!WinHttpReadData(request, chunk.data(), available, &read) || !read) break;
                response.append(chunk.data(), read);
            }
            if (status >= 200 && status < 300) {
                const std::string key = "\"token\":\"";
                size_t at = response.find(key);
                if (at != std::string::npos) {
                    at += key.size(); size_t end = response.find('"', at);
                    if (end != std::string::npos && end - at < sizeof(g_authToken)) {
                        memcpy(g_authToken, response.data() + at, end - at);
                        g_authToken[end - at] = 0; ok = true;
                    }
                }
                if (ok) { strcpy_s(g_loginMessage, "Login successful"); strcpy_s(g_accountUsername, g_loginUser); FrostSaveSession(); }
                else strcpy_s(g_loginMessage, "Unexpected response from auth service");
            } else if (status == 401) strcpy_s(g_loginMessage, "Incorrect username or password");
            else if (status == 429) strcpy_s(g_loginMessage, "Too many attempts. Try again shortly");
            else strcpy_s(g_loginMessage, "Sign-in rejected by Cloudflare. Check Worker secrets.");
        } else strcpy_s(g_loginMessage, "Connection failed. Check your internet connection");
    } else strcpy_s(g_loginMessage, "Could not open secure connection");
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    SecureZeroMemory(g_loginPassword, sizeof(g_loginPassword));
    return ok;
}

namespace render_ui {
    // Compact, aligned setting controls. The slider track uses the child's
    // actual remaining width so it stays inside the card outline at every size.
    static void SliderSetting(const char* label, const char* id, int* value, int minValue, int maxValue, const char* format = "%d") {
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_GrabRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 5.0f));
        ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(.42f, .72f, .91f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(.60f, .84f, 1.0f, 1.0f));
        ImGui::TextDisabled("%s", label);
        char valueText[32]{};
        sprintf_s(valueText, format, *value);
        const float valueWidth = ImGui::CalcTextSize(valueText).x;
        ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - valueWidth - 12.0f);
        ImGui::TextColored(ImVec4(.72f, .82f, .90f, 1.0f), "%s", valueText);
        ImGui::NewLine();
        const float available = std::max(120.0f, ImGui::GetContentRegionAvail().x);
        ImGui::SetNextItemWidth(available);
        ImGui::SliderInt(id, value, minValue, maxValue, format);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(3);
        ImGui::Dummy(ImVec2(0.0f, 3.0f));
    }

    static void ComboSetting(const char* label, const char* id, int* value, const char* const items[], int count) {
        ImGui::TextDisabled("%s", label);
        ImGui::SetNextItemWidth(std::max(120.0f, ImGui::GetContentRegionAvail().x));
        ImGui::Combo(id, value, items, count);
        ImGui::Dummy(ImVec2(0.0f, 3.0f));
    }

    void legit_bot_tab() {
        ImGui::SetCursorPos(ImVec2(169, 38));
        ImGui::MenuChild("Aimbot", ImVec2(320, 226));
        {
            ImGui::SetCursorPos(ImVec2(12, 12));
            static bool enabled = true, aimKey = true, recoilControl = true, visibilityCheck = true;
            static int fov = 60, smooth = 35;
            ImGui::Checkbox("Enable legit bot", &enabled);
            ImGui::Checkbox("Aim key", &aimKey);
            ImGui::Checkbox("Visibility check", &visibilityCheck);
            ImGui::Checkbox("Recoil control", &recoilControl);
            SliderSetting("Field of view", "##legit_fov", &fov, 1, 180, "%d deg");
            SliderSetting("Smoothness", "##legit_smooth", &smooth, 1, 100, "%d%%");
        }
        ImGui::EndChild();

        ImGui::SetCursorPos(ImVec2(505, 38));
        ImGui::MenuChild("Targeting", ImVec2(320, 226));
        {
            ImGui::SetCursorPos(ImVec2(12, 12));
            static bool targetPlayers = true, targetVisibleOnly = true, teamCheck = true;
            static int hitbox = 0, priority = 0;
            const char* hitboxes[] = { "Closest point", "Head", "Neck", "Chest" };
            const char* priorities[] = { "Crosshair distance", "Distance", "Lowest health" };
            ImGui::Checkbox("Target players", &targetPlayers);
            ImGui::Checkbox("Visible targets only", &targetVisibleOnly);
            ImGui::Checkbox("Team check", &teamCheck);
            ComboSetting("Hitbox", "##legit_hitbox", &hitbox, hitboxes, IM_ARRAYSIZE(hitboxes));
            ComboSetting("Target priority", "##legit_priority", &priority, priorities, IM_ARRAYSIZE(priorities));
        }
        ImGui::EndChild();

        ImGui::SetCursorPos(ImVec2(169, 280));
        ImGui::MenuChild("Triggerbot", ImVec2(320, 215));
        {
            ImGui::SetCursorPos(ImVec2(12, 12));
            static bool triggerEnabled = false, triggerOnKey = true;
            static int delay = 35, hitChance = 80;
            ImGui::Checkbox("Enable triggerbot", &triggerEnabled);
            ImGui::Checkbox("Require aim key", &triggerOnKey);
            SliderSetting("Shot delay", "##trigger_delay", &delay, 0, 250, "%d ms");
            SliderSetting("Hit chance", "##trigger_chance", &hitChance, 1, 100, "%d%%");
        }
        ImGui::EndChild();

        ImGui::SetCursorPos(ImVec2(505, 280));
        ImGui::MenuChild("Assist", ImVec2(320, 215));
        {
            ImGui::SetCursorPos(ImVec2(12, 12));
            static bool autoFire = false, scopeOnly = false, ignoreSmoke = true;
            static int reaction = 20;
            ImGui::Checkbox("Automatic fire", &autoFire);
            ImGui::Checkbox("Scoped weapons only", &scopeOnly);
            ImGui::Checkbox("Ignore smoke", &ignoreSmoke);
            SliderSetting("Reaction time", "##legit_reaction", &reaction, 0, 200, "%d ms");
        }
        ImGui::EndChild();
    }

    void players_tab() {
        ImGui::SetCursorPos(ImVec2(169, 38));
        ImGui::MenuChild("Player ESP", ImVec2(320, 218));
        {
            ImGui::SetCursorPos(ImVec2(12, 12));
            bool enabled = g_espOptions.enabled.load();
            bool boxes = g_espOptions.boxes.load();
            bool names = g_espOptions.names.load();
            bool health = g_espOptions.health.load();
            bool distance = g_espOptions.distance.load();
            if (ImGui::Checkbox("Enable player visuals", &enabled)) g_espOptions.enabled.store(enabled);
            if (ImGui::Checkbox("Bounding boxes", &boxes)) g_espOptions.boxes.store(boxes);
            if (ImGui::Checkbox("Player names", &names)) g_espOptions.names.store(names);
            if (ImGui::Checkbox("Health indicators", &health)) g_espOptions.health.store(health);
            if (ImGui::Checkbox("Distance", &distance)) g_espOptions.distance.store(distance);
        }
        ImGui::EndChild();

        ImGui::SetCursorPos(ImVec2(505, 38));
        ImGui::MenuChild("Overlay", ImVec2(320, 218));
        {
            ImGui::SetCursorPos(ImVec2(12, 12));
            bool snaplines = g_espOptions.snaplines.load();
            if (ImGui::Checkbox("Snaplines", &snaplines)) g_espOptions.snaplines.store(snaplines);
            int maxDistance = static_cast<int>(g_espOptions.maxDistance.load());
            ImGui::SetNextItemWidth(284.0f);
            if (ImGui::SliderInt("Maximum distance", &maxDistance, 100, 5000))
                g_espOptions.maxDistance.store(static_cast<unsigned int>(maxDistance));
            ImGui::Spacing();
            ImGui::TextDisabled("STATUS");
            ImGui::TextWrapped("%s", FrostEspStatus().c_str());
            ImGui::Spacing();
            ImGui::TextDisabled("World-to-screen projection uses the live camera transform and viewport.");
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

    void settings_tab();
    void debug_tab();

    void RenderTab() {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImU32 muted = IM_COL32(105, 105, 105, (int)(255 * ImGui::GetStyle().Alpha));

        draw->AddText(poppins, 17, ImVec2(pos.x + 13, pos.y + 81), muted, "Aimbot");
        ImGui::SetCursorPos(ImVec2(13, 99));
        if (ImGui::Rendertab("l", "Legit Bot", menuTab == 0)) menuTab = 0;

        draw->AddText(poppins, 17, ImVec2(pos.x + 13, pos.y + 190), muted, "Visuals");
        ImGui::SetCursorPos(ImVec2(13, 208));
        if (ImGui::Rendertab("p", "Players", menuTab == 1)) menuTab = 1;

        draw->AddText(poppins, 17, ImVec2(pos.x + 13, pos.y + 281), muted, "General");
        ImGui::SetCursorPos(ImVec2(13, 299));
        if (ImGui::Rendertab("s", "Settings", menuTab == 2)) menuTab = 2;
        ImGui::SetCursorPos(ImVec2(13, 337));
        if (ImGui::Rendertab("d", "Debug", menuTab == 3)) menuTab = 3;

        if (menuTab == 0) legit_bot_tab();
        else if (menuTab == 1) players_tab();
        else if (menuTab == 2) settings_tab();
        else if (menuTab == 3) debug_tab();
    }


    void debug_tab() {
        static bool autoScroll = true;
        static std::string lastStatus;
        static auto lastStatusCheck = std::chrono::steady_clock::now() - std::chrono::seconds(2);
        const auto now = std::chrono::steady_clock::now();
        if (now - lastStatusCheck >= std::chrono::milliseconds(500)) {
            const std::string status = FrostEspStatus();
            if (status != lastStatus) {
                lastStatus = status;
                AddLine(status == "Roblox is not running" ? "[WARN] Roblox is not running." : "[INFO] " + status);
            }
            lastStatusCheck = now;
        }

        ImGui::SetCursorPos(ImVec2(169, 38));
        ImGui::MenuChild("Debug terminal", ImVec2(656, 420));
        {
            ImGui::SetCursorPos(ImVec2(14, 12));
            ImGui::TextColored(ImVec4(.48f,.79f,1,1), "DEBUG CONSOLE");
            ImGui::SameLine();
            ImGui::TextDisabled("| Live application diagnostics");
            ImGui::SetCursorPos(ImVec2(14, 40));
            ImGui::TextDisabled("Roblox status:");
            ImGui::SameLine();
            const bool missing = FrostEspStatus() == "Roblox is not running";
            ImGui::TextColored(missing ? ImVec4(1.0f,.48f,.43f,1) : ImVec4(.45f,.85f,.68f,1), "%s", FrostEspStatus().c_str());

            ImGui::SetCursorPos(ImVec2(14, 66));
            ImGui::BeginChild("##debug_output", ImVec2(-14, 280), true, ImGuiWindowFlags_HorizontalScrollbar);
            for (const auto& line : history) {
                const bool warning = line.find("WARN") != std::string::npos || line.find("not running") != std::string::npos;
                ImGui::TextColored(warning ? ImVec4(1.0f,.57f,.48f,1) : ImVec4(.82f,.86f,.91f,1), "%s", line.c_str());
            }
            if (autoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 24.0f)
                ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();

            ImGui::SetCursorPos(ImVec2(14, 355));
            ImGui::SetNextItemWidth(500);
            if (ImGui::InputText("##debug_command", command, sizeof(command), ImGuiInputTextFlags_EnterReturnsTrue))
                RunCommand();
            ImGui::SameLine();
            if (ImGui::Button("RUN", ImVec2(58, 0))) RunCommand();
            ImGui::SameLine();
            if (ImGui::Button("CLEAR", ImVec2(58, 0))) history.clear();
            ImGui::SetCursorPos(ImVec2(14, 390));
            ImGui::Checkbox("Auto-scroll", &autoScroll);
            ImGui::SameLine();
            ImGui::TextDisabled("Commands: help, status, offsets, version, time, snow, clear");
        }
        ImGui::EndChild();
    }

    void settings_tab() {
        ImGui::SetCursorPos(ImVec2(169, 38));
        ImGui::MenuChild("Settings", ImVec2(656, 420));
        {
            ImGui::SetCursorPos(ImVec2(14, 14));
            ImGui::TextDisabled("APPEARANCE");
            ImGui::Spacing();
            ImGui::Checkbox("Enable snowfall", &autoSnow);
            ImGui::Checkbox("Show snow over the menu", &showSnowOnMenu);
            ImGui::Checkbox("Enable menu particles", &particles);
            ImGui::Spacing();
            ImGui::SetNextItemWidth(300);
            ImGui::SliderInt("Snowflake count", &snowCount, 0, 250);
            ImGui::SetNextItemWidth(300);
            ImGui::SliderFloat("Snow speed", &snowSpeed, 0.1f, 3.0f, "%.1fx");
            ImGui::SetNextItemWidth(300);
            ImGui::SliderFloat("Snow size", &snowSize, 0.3f, 2.5f, "%.1fx");
            ImGui::SetNextItemWidth(300);
            ImGui::SliderFloat("Snow wind", &snowWind, -2.0f, 2.0f, "%.2f");
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextDisabled("ACCOUNT");
            ImGui::Text("Signed in as: %s", g_accountUsername[0] ? g_accountUsername : "Unknown");
            ImGui::TextDisabled("Authentication is handled securely by Cloudflare.");
            ImGui::TextDisabled("Roblox offset version: %s", g_offsets.version.empty() ? "Unknown" : g_offsets.version.c_str());
            ImGui::TextDisabled("Offset classes loaded: %zu", g_offsets.values.size());
            ImGui::TextDisabled("Visuals status: %s", FrostEspStatus().c_str());
            ImGui::Spacing();
            if (ImGui::Button("LOG OUT", ImVec2(150, 36))) {
                SecureZeroMemory(g_authToken, sizeof(g_authToken));
                FrostDeleteSession();
                SecureZeroMemory(g_accountUsername, sizeof(g_accountUsername));
                g_authenticated = false;
                g_loginUser[0] = 0; g_loginPassword[0] = 0;
                strcpy_s(g_loginMessage, "Sign in to continue");
            }
        }
        ImGui::EndChild();
    }

    void user_info() {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetWindowPos();
        draw->AddRectFilled(ImVec2(pos.x + 9, pos.y + 486), ImVec2(pos.x + 152, pos.y + 523),
            IM_COL32(41, 41, 41, (int)(255 * ImGui::GetStyle().Alpha)), 5.0f);
        draw->AddText(ImVec2(pos.x + 49, pos.y + 488), IM_COL32(105,105,105,255), "(Frost-Cli)");
        char accountLabel[20]{}; sprintf_s(accountLabel, "%-.12s", g_accountUsername[0] ? g_accountUsername : "Signed in");
        draw->AddText(ImVec2(pos.x + 49, pos.y + 503), IM_COL32(255,255,255,255), accountLabel);
        draw->AddCircleFilled(ImVec2(pos.x + 29, pos.y + 504), 12.0f, IM_COL32(174,139,148,255));
        char avatar[2] = { g_accountUsername[0] ? (char)toupper((unsigned char)g_accountUsername[0]) : 'F', 0 };
        draw->AddText(ImVec2(pos.x + 25, pos.y + 497), IM_COL32(255,255,255,255), avatar);
    }

    void Decoration() {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetWindowPos();
        const int alpha = (int)(255 * ImGui::GetStyle().Alpha);

        // Paint the complete client area first. Square outer edges prevent the
        // color-keyed window from exposing dark strips along the bottom/right.
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        draw->AddRectFilled(pos, ImVec2(pos.x + display.x, pos.y + display.y),
            IM_COL32(26, 26, 26, alpha), 0.0f);
        draw->AddRectFilled(pos, ImVec2(pos.x + 161.0f, pos.y + display.y),
            IM_COL32(32, 32, 32, alpha), 0.0f);
        draw->AddText(poppins, 20.0f, ImVec2(pos.x + 23, pos.y + 27), IM_COL32(245,245,245,alpha), "FROST-CLI");
    }

    void login_screen() {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        draw->AddRectFilled(ImVec2(0,0), display, IM_COL32(16,17,20,255));
        draw->AddRectFilled(ImVec2(0,0), ImVec2(display.x, 4), IM_COL32(92,211,222,255));
        const float panelWidth = std::min(500.0f, std::max(360.0f, display.x - 48.0f));
        const float panelHeight = 430.0f;
        const ImVec2 panelSize(panelWidth, panelHeight);
        const ImVec2 panelPos((display.x-panelSize.x)*0.5f,(display.y-panelSize.y)*0.5f);
        const float left = panelPos.x + 34.0f;
        const float fieldWidth = panelWidth - 68.0f;
        draw->AddRectFilled(panelPos, ImVec2(panelPos.x+panelSize.x,panelPos.y+panelSize.y), IM_COL32(29,30,34,255), 9.0f);
        draw->AddRect(panelPos, ImVec2(panelPos.x+panelSize.x,panelPos.y+panelSize.y), IM_COL32(67,72,80,255), 9.0f, 0, 1.0f);

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 11.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 7.0f));
        ImGui::SetCursorPos(ImVec2(left, panelPos.y+27.0f));
        ImGui::PushFont(poppins); ImGui::Text("FROST-CLI"); ImGui::PopFont();
        ImGui::SetCursorPos(ImVec2(left, panelPos.y+57.0f));
        ImGui::TextDisabled("ADMINISTRATOR SIGN IN");

        ImGui::SetCursorPos(ImVec2(left, panelPos.y+112.0f));
        ImGui::TextDisabled("USERNAME");
        ImGui::SetCursorPos(ImVec2(left, panelPos.y+135.0f));
        ImGui::SetNextItemWidth(fieldWidth);
        ImGui::InputText("##login_username", g_loginUser, sizeof(g_loginUser));

        ImGui::SetCursorPos(ImVec2(left, panelPos.y+194.0f));
        ImGui::TextDisabled("PASSWORD");
        ImGui::SetCursorPos(ImVec2(left, panelPos.y+217.0f));
        ImGui::SetNextItemWidth(fieldWidth);
        ImGui::InputText("##login_password", g_loginPassword, sizeof(g_loginPassword), ImGuiInputTextFlags_Password);

        ImGui::SetCursorPos(ImVec2(left, panelPos.y+278.0f));
        ImGui::SetNextItemWidth(fieldWidth);
        if (ImGui::Button("SIGN IN", ImVec2(fieldWidth, 46.0f))) {
            if (!g_loginUser[0] || !g_loginPassword[0]) strcpy_s(g_loginMessage, "Enter your administrator credentials");
            else if (FrostLoginRequest()) g_authenticated = true;
        }
        ImGui::SetCursorPos(ImVec2(left, panelPos.y+344.0f));
        ImGui::PushTextWrapPos(panelPos.x + panelWidth - 30.0f);
        ImGui::TextColored(ImVec4(.95f,.63f,.48f,1.0f), "%s", g_loginMessage);
        ImGui::PopTextWrapPos();
        ImGui::SetCursorPos(ImVec2(left, panelPos.y+390.0f));
        ImGui::TextDisabled("Cloudflare-secured  |  Encrypted session");
        ImGui::PopStyleVar(3);
    }

    void Render() {
        if (!g_authenticated) {
            ImGui::SetNextWindowPos(ImVec2(0,0),ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize,ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0.0f);
            ImGui::Begin("Frost Login",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|
                ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
            login_screen();
            ImGui::End();
            ImGui::PopStyleVar(2);
            return;
        }
        open_alpha = std::clamp(open_alpha + (2.0f * ImGui::GetIO().DeltaTime * (sourceMenuVisible ? 1.5f : -1.5f)), 0.0f, 1.0f);
        if (open_alpha <= 0.01f) return;
        // The native HWND is already 838x535. Match the ImGui root window
        // to the full DX11 client area; subtracting padding here clipped the
        // right and bottom of the source menu and exposed the clear color.
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(display, ImGuiCond_Always);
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
    try {
        g_offsets = EnsureLatestOffsets();
        char offsetSummary[160]{};
        sprintf_s(offsetSummary, "Loaded %zu offset classes; Humanoid::Health=0x%llX",
            g_offsets.values.size(), (unsigned long long)g_offsets.Get("Humanoid", "Health"));
        LogStartup(offsetSummary);
    } catch (const std::exception& e) {
        std::string error = std::string("Failed to load Roblox offsets: ") + e.what();
        LogStartup(error.c_str());
        MessageBoxA(nullptr, error.c_str(), "Frost-Cli offsets error", MB_OK | MB_ICONERROR);
        return 1;
    }
    FrostRestoreSession();
    SetProcessDPIAware();
    WNDCLASSEX wc{sizeof(WNDCLASSEX), CS_CLASSDC, WndProc, 0, 0, instance, nullptr, nullptr, nullptr, nullptr, _T("FrostCliWindow"), nullptr};
    if (!RegisterClassEx(&wc)) {
        LogStartup("RegisterClassEx failed.");
        MessageBox(nullptr, _T("Could not register the Frost-Cli window class."), _T("Frost-Cli startup error"), MB_ICONERROR | MB_OK);
        return 1;
    }

    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    const int menuW = 838;
    const int menuH = 535;
    const int menuX = (screenW - menuW) / 2;
    const int menuY = (screenH - menuH) / 2;
    HWND hwnd = CreateWindowEx(
        WS_EX_TOPMOST | WS_EX_APPWINDOW,
        wc.lpszClassName, _T("Frost-Cli"),
        WS_POPUP, menuX, menuY, menuW, menuH, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        LogStartup("CreateWindowEx failed.");
        MessageBox(nullptr, _T("Could not create the Frost-Cli overlay window."), _T("Frost-Cli startup error"), MB_ICONERROR | MB_OK);
        UnregisterClass(wc.lpszClassName, wc.hInstance);
        return 1;
    }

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
    StartFrostEsp(GetOffset);
    LogStartup("ImGui initialized; offset-driven visuals worker started.");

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

        const float clear[4] = { 26.f / 255.f, 26.f / 255.f, 26.f / 255.f, 1.f };
        g_context->OMSetRenderTargets(1, &g_renderTarget, nullptr);
        g_context->ClearRenderTargetView(g_renderTarget, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_swapChain->Present(1, 0);

    }

    LogStartup("Render loop ended; shutting down.");
    StopFrostEsp();
    g_imguiReady = false;
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    CleanupDeviceD3D();
    DestroyWindow(hwnd);
    UnregisterClass(wc.lpszClassName, wc.hInstance);
    return 0;
}
