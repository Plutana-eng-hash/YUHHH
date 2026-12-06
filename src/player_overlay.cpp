#include "player_overlay.h"
#include <tlhelp32.h>
#include <vector>
#include <map>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <cstdio>

namespace frost::players {
namespace {
using u8 = std::uint8_t;
using u64 = std::uint64_t;
using u32 = std::uint32_t;
using i32 = std::int32_t;
using f32 = float;

struct Vec3 { f32 x, y, z; };
struct Pose { Vec3 position; f32 rotation[9]; };
struct Player { std::string name; u64 root = 0; u64 head = 0; u64 humanoid = 0; f32 health = 100; f32 maxHealth = 100; };

constexpr COLORREF KeyColor = RGB(255, 0, 254);
HANDLE processHandle = nullptr;
DWORD processId = 0;
u64 moduleBase = 0;
u64 moduleSize = 0;
u64 dataModel = 0;
u64 workspace = 0;
u64 playersService = 0;
HWND overlayWindow = nullptr;
HWND gameWindow = nullptr;
Options settings;
std::function<uintptr_t(const char*, const char*)> offsetResolver;
std::vector<Player> playerSnapshot;
std::map<u64, std::pair<std::string, int>> nameCache;
std::map<u64, std::pair<std::string, int>> classCache;
int snapshotTick = 0;
DWORD lastAttach = 0;
DWORD lastSnapshot = 0;
DWORD lastFit = 0;
DWORD lastDraw = 0;
int screenWidth = 800;
int screenHeight = 600;
Pose cameraPose{};
f32 cameraFov = 70.0f;
std::string statusText = "Waiting for Roblox";

template<typename T>
T Read(u64 address) {
    T value{};
    SIZE_T bytes = 0;
    if (processHandle && address && ReadProcessMemory(processHandle, reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(address)), &value, sizeof(T), &bytes) && bytes == sizeof(T))
        return value;
    return T{};
}

bool ReadBytes(u64 address, void* output, size_t size) {
    SIZE_T bytes = 0;
    return processHandle && address && output && ReadProcessMemory(processHandle, reinterpret_cast<LPCVOID>(static_cast<uintptr_t>(address)), output, size, &bytes) && bytes == size;
}

u64 Offset(const char* cls, const char* field, u64 fallback) {
    if (offsetResolver) {
        uintptr_t value = offsetResolver(cls, field);
        if (value) return static_cast<u64>(value);
    }
    return fallback;
}

u64 ChildrenOffset() { return Offset("Instance", "Children", 0x60); }
u64 NameOffset() { return Offset("Instance", "Name", 0x18); }
u64 ClassOffset() { return Offset("Instance", "ClassDescriptor", 0x28); }
u64 PrimitiveOffset() { return Offset("BasePart", "Primitive", 0xD8); }
u64 RotationOffset() { return Offset("Primitive", "Rotation", 0x120); }
u64 PositionOffset() { return Offset("Primitive", "Position", 0x150); }
u64 LocalPlayerOffset() { return Offset("Players", "LocalPlayer", 0x130); }
u64 HealthOffset() { return Offset("Humanoid", "Health", 0x18C); }
u64 MaxHealthOffset() { return Offset("Humanoid", "MaxHealth", 0x190); }

DWORD FindGameProcess() {
    const wchar_t* names[] = { L"RobloxPlayerBeta.exe", L"Windows10Universal.exe" };
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD found = 0;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            for (const wchar_t* name : names) {
                if (_wcsicmp(entry.szExeFile, name) == 0) {
                    found = entry.th32ProcessID;
                    break;
                }
            }
            if (found) break;
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

bool FindMainModule(DWORD pid) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Module32FirstW(snapshot, &entry)) {
        moduleBase = reinterpret_cast<u64>(entry.modBaseAddr);
        moduleSize = entry.modBaseSize;
        found = moduleBase != 0 && moduleSize != 0;
    }
    CloseHandle(snapshot);
    return found;
}

bool ParsePattern(const char* text, std::vector<u8>& bytes, std::vector<bool>& mask) {
    bytes.clear();
    mask.clear();
    const char* p = text;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        if (*p == '?') {
            bytes.push_back(0);
            mask.push_back(false);
            ++p;
            if (*p == '?') ++p;
            continue;
        }
        char token[3]{};
        token[0] = *p++;
        if (!*p) return false;
        token[1] = *p++;
        char* end = nullptr;
        unsigned long value = strtoul(token, &end, 16);
        if (!end || *end) return false;
        bytes.push_back(static_cast<u8>(value));
        mask.push_back(true);
    }
    return !bytes.empty();
}

u64 ScanPattern(const std::vector<u8>& pattern, const std::vector<bool>& mask) {
    if (!moduleBase || !moduleSize || pattern.empty() || pattern.size() != mask.size()) return 0;
    constexpr u64 chunkSize = 0x100000;
    const u64 overlap = static_cast<u64>(pattern.size());
    std::vector<u8> buffer(static_cast<size_t>(chunkSize + overlap));
    for (u64 offset = 0; offset < moduleSize; offset += chunkSize) {
        const u64 amount = std::min<u64>(chunkSize + overlap, moduleSize - offset);
        if (amount < pattern.size() || !ReadBytes(moduleBase + offset, buffer.data(), static_cast<size_t>(amount))) continue;
        for (u64 index = 0; index + pattern.size() <= amount; ++index) {
            bool match = true;
            for (size_t j = 0; j < pattern.size(); ++j) {
                if (mask[j] && buffer[static_cast<size_t>(index + j)] != pattern[j]) {
                    match = false;
                    break;
                }
            }
            if (match) return moduleBase + offset + index;
        }
    }
    return 0;
}

std::string ReadString(u64 address) {
    struct StringData { u64 a, b, c; } data{};
    if (!ReadBytes(address, &data, sizeof(data))) return {};
    auto decode = [](u64 pointer, u64 length) -> std::string {
        if (!pointer || !length || length > 128) return {};
        std::vector<char> buffer(static_cast<size_t>(length) + 1, 0);
        if (!ReadBytes(pointer, buffer.data(), static_cast<size_t>(length))) return {};
        size_t printable = 0;
        for (u64 i = 0; i < length; ++i) {
            const unsigned char ch = static_cast<unsigned char>(buffer[static_cast<size_t>(i)]);
            if (ch >= 32 && ch < 127) ++printable;
        }
        if (static_cast<double>(printable) / static_cast<double>(length) < 0.9) return {};
        return std::string(buffer.data(), static_cast<size_t>(length));
    };
    const u32 lowA = static_cast<u32>(data.a);
    const u32 highA = static_cast<u32>(data.a >> 32);
    const u32 lowB = static_cast<u32>(data.b);
    const u32 highB = static_cast<u32>(data.b >> 32);
    std::string value;
    if (!(value = decode(data.a, lowB)).empty()) return value;
    if (!(value = decode(data.a, highA ? highA : lowB)).empty()) return value;
    if (!(value = decode(data.a, lowA && lowA < 4096 ? lowA : highB)).empty()) return value;
    if (!(value = decode(data.b, lowA)).empty()) return value;
    return decode(data.c, lowB);
}

std::string InstanceName(u64 instance) {
    if (!instance) return {};
    auto& cached = nameCache[instance];
    if (cached.second != snapshotTick) {
        cached = { ReadString(instance + NameOffset()), snapshotTick };
    }
    return cached.first;
}

std::string InstanceClass(u64 instance) {
    if (!instance) return {};
    auto& cached = classCache[instance];
    if (cached.second != snapshotTick) {
        cached = { ReadString(instance + ClassOffset()), snapshotTick };
    }
    return cached.first;
}

std::vector<u64> Children(u64 instance) {
    std::vector<u64> result;
    if (!instance) return result;
    const u64 begin = Read<u64>(instance + ChildrenOffset());
    const u64 end = Read<u64>(instance + ChildrenOffset() + sizeof(u64));
    if (!begin || end <= begin || end - begin > 0x8000) return result;
    const size_t count = static_cast<size_t>((end - begin) / sizeof(u64));
    if (!count || count > 512) return result;
    result.resize(count);
    if (!ReadBytes(begin, result.data(), count * sizeof(u64))) result.clear();
    return result;
}

u64 FindChild(u64 parent, const char* name) {
    for (u64 child : Children(parent)) {
        if (InstanceName(child) == name) return child;
    }
    return 0;
}

u64 FindChildClass(u64 parent, const char* className) {
    for (u64 child : Children(parent)) {
        if (InstanceClass(child) == className) return child;
    }
    return 0;
}

bool FindDataModel() {
    std::vector<u8> pattern;
    std::vector<bool> mask;
    if (!ParsePattern("48 8B 05 ? ? ? ?", pattern, mask)) return false;
    const u64 hit = ScanPattern(pattern, mask);
    if (!hit) return false;
    i32 displacement = 0;
    if (!ReadBytes(hit + 3, &displacement, sizeof(displacement))) return false;
    const u64 target = hit + 7 + static_cast<i64>(displacement);
    u64 candidate = Read<u64>(target);
    if (candidate && InstanceName(candidate) == "Roblox") {
        dataModel = candidate;
        return true;
    }
    candidate = Read<u64>(candidate);
    if (candidate && InstanceName(candidate) == "Roblox") {
        dataModel = candidate;
        return true;
    }
    return false;
}

bool ReadPose(u64 instance, Pose& pose) {
    const u64 primitive = Read<u64>(instance + PrimitiveOffset());
    if (!primitive) return false;
    f32 rotation[9]{};
    f32 position[3]{};
    if (!ReadBytes(primitive + RotationOffset(), rotation, sizeof(rotation))) return false;
    if (!ReadBytes(primitive + PositionOffset(), position, sizeof(position))) return false;
    std::memcpy(pose.rotation, rotation, sizeof(rotation));
    pose.position = { position[0], position[1], position[2] };
    return std::isfinite(position[0]) && std::isfinite(position[1]) && std::isfinite(position[2]) &&
        std::fabs(position[0]) < 1000000.0f && std::fabs(position[1]) < 1000000.0f && std::fabs(position[2]) < 1000000.0f;
}

Vec3 Subtract(Vec3 a, Vec3 b) {
    return { a.x - b.x, a.y - b.y, a.z - b.z };
}

f32 Dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

f32 Length(Vec3 value) {
    return std::sqrt(Dot(value, value));
}

bool WorldToScreen(Vec3 world, f32& x, f32& y) {
    if (screenWidth <= 0 || screenHeight <= 0) return false;
    const Vec3 relative = Subtract(world, cameraPose.position);
    const f32 cameraX = Dot(relative, { cameraPose.rotation[0], cameraPose.rotation[1], cameraPose.rotation[2] });
    const f32 cameraY = Dot(relative, { cameraPose.rotation[3], cameraPose.rotation[4], cameraPose.rotation[5] });
    const f32 cameraZ = Dot(relative, { cameraPose.rotation[6], cameraPose.rotation[7], cameraPose.rotation[8] });
    const f32 depth = -cameraZ;
    if (depth < 0.05f) return false;
    const f32 tangentY = std::tan(cameraFov * (3.14159265358979f / 360.0f));
    if (tangentY <= 0.001f) return false;
    const f32 tangentX = tangentY * (static_cast<f32>(screenWidth) / static_cast<f32>(screenHeight));
    const f32 nx = (cameraX / depth) / tangentX;
    const f32 ny = (cameraY / depth) / tangentY;
    x = ((nx + 1.0f) * 0.5f) * static_cast<f32>(screenWidth);
    y = ((1.0f - ny) * 0.5f) * static_cast<f32>(screenHeight);
    return std::isfinite(x) && std::isfinite(y) && x > -100.0f && x < screenWidth + 100.0f && y > -100.0f && y < screenHeight + 100.0f;
}

void CloseTarget() {
    if (processHandle) {
        CloseHandle(processHandle);
        processHandle = nullptr;
    }
    processId = 0;
    moduleBase = 0;
    moduleSize = 0;
    dataModel = 0;
    workspace = 0;
    playersService = 0;
    playerSnapshot.clear();
    nameCache.clear();
    classCache.clear();
    gameWindow = nullptr;
}

bool Attach() {
    CloseTarget();
    processId = FindGameProcess();
    if (!processId) {
        statusText = "Waiting for Roblox";
        return false;
    }
    processHandle = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    if (!processHandle) {
        statusText = "Roblox found - memory access unavailable";
        CloseTarget();
        return false;
    }
    if (!FindMainModule(processId)) {
        statusText = "Could not inspect Roblox module";
        CloseTarget();
        return false;
    }
    statusText = "Scanning Roblox data model";
    return true;
}

void SnapshotPlayers() {
    ++snapshotTick;
    if (!dataModel) return;
    workspace = 0;
    playersService = 0;
    for (u64 child : Children(dataModel)) {
        const std::string className = InstanceClass(child);
        if (className == "Workspace") workspace = child;
        else if (className == "Players") playersService = child;
    }
    playerSnapshot.clear();
    if (!workspace || !playersService) return;
    const u64 localPlayer = Read<u64>(playersService + LocalPlayerOffset());
    for (u64 playerInstance : Children(playersService)) {
        if (!playerInstance || playerInstance == localPlayer || InstanceClass(playerInstance) != "Player") continue;
        const std::string name = InstanceName(playerInstance);
        if (name.empty()) continue;
        u64 character = FindChild(playerInstance, "Character");
        if (!character) {
            for (u64 model : Children(workspace)) {
                if (InstanceClass(model) == "Model" && InstanceName(model) == name) {
                    character = model;
                    break;
                }
            }
        }
        if (!character) continue;
        const u64 head = FindChild(character, "Head");
        const u64 root = FindChild(character, "HumanoidRootPart");
        const u64 humanoid = FindChildClass(character, "Humanoid");
        if (!head || !root) continue;
        Player player;
        player.name = name;
        player.root = root;
        player.head = head;
        player.humanoid = humanoid;
        if (humanoid) {
            player.health = Read<f32>(humanoid + HealthOffset());
            player.maxHealth = Read<f32>(humanoid + MaxHealthOffset());
            if (!std::isfinite(player.health)) player.health = 0.0f;
            if (!std::isfinite(player.maxHealth) || player.maxHealth <= 0.0f) player.maxHealth = 100.0f;
        }
        playerSnapshot.push_back(std::move(player));
    }
}

BOOL CALLBACK FindGameWindowCallback(HWND window, LPARAM parameter) {
    auto* best = reinterpret_cast<std::pair<DWORD, HWND>*>(parameter);
    DWORD owner = 0;
    GetWindowThreadProcessId(window, &owner);
    if (owner != best->first || !IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
    RECT rect{};
    if (!GetClientRect(window, &rect)) return TRUE;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width >= 400 && height >= 250) {
        RECT current{};
        int currentArea = 0;
        if (best->second && GetClientRect(best->second, &current))
            currentArea = (current.right - current.left) * (current.bottom - current.top);
        if (width * height > currentArea) best->second = window;
    }
    return TRUE;
}

void FitOverlay() {
    if (!processId || !overlayWindow) return;
    std::pair<DWORD, HWND> candidate{ processId, nullptr };
    EnumWindows(FindGameWindowCallback, reinterpret_cast<LPARAM>(&candidate));
    if (!candidate.second) {
        gameWindow = nullptr;
        ShowWindow(overlayWindow, SW_HIDE);
        return;
    }
    gameWindow = candidate.second;
    RECT client{};
    POINT origin{ 0, 0 };
    if (!GetClientRect(gameWindow, &client) || !ClientToScreen(gameWindow, &origin)) return;
    screenWidth = std::max(1, client.right - client.left);
    screenHeight = std::max(1, client.bottom - client.top);
    SetWindowPos(overlayWindow, HWND_TOPMOST, origin.x, origin.y, screenWidth, screenHeight,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

int ClampColor(int value) {
    return std::clamp(value, 0, 255);
}

void DrawTextShadow(HDC dc, const std::wstring& value, int x, int y, COLORREF color) {
    SetTextColor(dc, RGB(0, 0, 0));
    TextOutW(dc, x + 1, y + 1, value.c_str(), static_cast<int>(value.size()));
    SetTextColor(dc, color);
    TextOutW(dc, x, y, value.c_str(), static_cast<int>(value.size()));
}

void DrawOverlay() {
    if (!overlayWindow || !gameWindow || !settings.enabled || !processHandle) return;
    HDC windowDc = GetDC(overlayWindow);
    if (!windowDc) return;
    HDC memoryDc = CreateCompatibleDC(windowDc);
    HBITMAP bitmap = CreateCompatibleBitmap(windowDc, screenWidth, screenHeight);
    if (!memoryDc || !bitmap) {
        if (bitmap) DeleteObject(bitmap);
        if (memoryDc) DeleteDC(memoryDc);
        ReleaseDC(overlayWindow, windowDc);
        return;
    }
    HGDIOBJ oldBitmap = SelectObject(memoryDc, bitmap);
    HBRUSH background = CreateSolidBrush(KeyColor);
    RECT full{ 0, 0, screenWidth, screenHeight };
    FillRect(memoryDc, &full, background);
    DeleteObject(background);
    SetBkMode(memoryDc, TRANSPARENT);
    SetTextAlign(memoryDc, TA_LEFT | TA_TOP);
    HFONT font = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(memoryDc, font);
    const u64 camera = FindChild(workspace, "Camera");
    Pose currentCamera{};
    bool cameraReady = camera && ReadPose(camera, currentCamera);
    if (cameraReady) {
        cameraPose = currentCamera;
        const f32 determinant =
            currentCamera.rotation[0] * (currentCamera.rotation[4] * currentCamera.rotation[8] - currentCamera.rotation[5] * currentCamera.rotation[7]) -
            currentCamera.rotation[1] * (currentCamera.rotation[3] * currentCamera.rotation[8] - currentCamera.rotation[5] * currentCamera.rotation[6]) +
            currentCamera.rotation[2] * (currentCamera.rotation[3] * currentCamera.rotation[7] - currentCamera.rotation[4] * currentCamera.rotation[6]);
        if (determinant < 0.0f) {
            for (int i = 0; i < 3; ++i) cameraPose.rotation[i] = -cameraPose.rotation[i];
        }
        const u64 fovOffset = Offset("Camera", "FieldOfView", 0x140);
        const f32 liveFov = Read<f32>(camera + fovOffset);
        cameraFov = std::isfinite(liveFov) && liveFov > 10.0f && liveFov < 150.0f ? liveFov : 70.0f;
    }
    if (cameraReady) {
        for (const Player& player : playerSnapshot) {
            Pose headPose{}, rootPose{};
            if (!ReadPose(player.root, rootPose) || !ReadPose(player.head, headPose)) continue;
            const f32 distance = Length(Subtract(headPose.position, cameraPose.position));
            if (!std::isfinite(distance) || distance < 2.0f || distance > static_cast<f32>(settings.maxDistance)) continue;
            const Vec3 top{ headPose.position.x, headPose.position.y + 1.4f, headPose.position.z };
            const Vec3 bottom{ rootPose.position.x, rootPose.position.y - 3.2f, rootPose.position.z };
            f32 xTop = 0, yTop = 0, xBottom = 0, yBottom = 0, centerX = 0, centerY = 0;
            if (!WorldToScreen(top, xTop, yTop) || !WorldToScreen(bottom, xBottom, yBottom) ||
                !WorldToScreen(rootPose.position, centerX, centerY)) continue;
            const f32 boxHeight = yBottom - yTop;
            if (boxHeight < 8.0f || boxHeight > static_cast<f32>(screenHeight) * 1.5f) continue;
            const f32 boxWidth = std::max(16.0f, boxHeight * 0.55f);
            const int left = static_cast<int>(centerX - boxWidth * 0.5f);
            const int right = static_cast<int>(centerX + boxWidth * 0.5f);
            const int topY = static_cast<int>(yTop);
            const int bottomY = static_cast<int>(yBottom);
            u32 hash = 2166136261u;
            for (unsigned char ch : player.name) hash = (hash ^ ch) * 16777619u;
            const COLORREF color = settings.colorful
                ? RGB(ClampColor(75 + static_cast<int>(hash & 0xB0)), ClampColor(100 + static_cast<int>((hash >> 8) & 0x8F)), ClampColor(130 + static_cast<int>((hash >> 16) & 0x7F)))
                : RGB(235, 238, 242);
            if (settings.boxes) {
                HPEN pen = CreatePen(PS_SOLID, 2, color);
                HGDIOBJ oldPen = SelectObject(memoryDc, pen);
                HGDIOBJ oldBrush = SelectObject(memoryDc, GetStockObject(HOLLOW_BRUSH));
                Rectangle(memoryDc, left, topY, right, bottomY);
                SelectObject(memoryDc, oldBrush);
                SelectObject(memoryDc, oldPen);
                DeleteObject(pen);
            }
            if (settings.names) {
                const std::wstring label(player.name.begin(), player.name.end());
                SIZE size{};
                GetTextExtentPoint32W(memoryDc, label.c_str(), static_cast<int>(label.size()), &size);
                DrawTextShadow(memoryDc, label, static_cast<int>(centerX - size.cx * 0.5f), topY - 19, RGB(245, 247, 250));
            }
            if (settings.distance) {
                wchar_t label[32]{};
                swprintf_s(label, L"%.0f studs", distance);
                const std::wstring value(label);
                SIZE size{};
                GetTextExtentPoint32W(memoryDc, value.c_str(), static_cast<int>(value.size()), &size);
                DrawTextShadow(memoryDc, value, static_cast<int>(centerX - size.cx * 0.5f), bottomY + 3, RGB(174, 210, 245));
            }
            if (settings.health && player.humanoid) {
                const f32 ratio = std::clamp(player.health / player.maxHealth, 0.0f, 1.0f);
                const int barX = left - 7;
                RECT border{ barX, topY, barX + 5, bottomY };
                HBRUSH dark = CreateSolidBrush(RGB(20, 22, 26));
                FillRect(memoryDc, &border, dark);
                DeleteObject(dark);
                RECT fill{ barX + 1, bottomY - static_cast<int>((bottomY - topY - 2) * ratio), barX + 4, bottomY - 1 };
                HBRUSH healthBrush = CreateSolidBrush(RGB(ClampColor(static_cast<int>(255 * (1.0f - ratio))), ClampColor(static_cast<int>(220 * ratio)), 70));
                FillRect(memoryDc, &fill, healthBrush);
                DeleteObject(healthBrush);
            }
            if (settings.snaplines) {
                HPEN pen = CreatePen(PS_SOLID, 1, RGB(170, 190, 215));
                HGDIOBJ oldPen = SelectObject(memoryDc, pen);
                MoveToEx(memoryDc, screenWidth / 2, screenHeight - 1, nullptr);
                LineTo(memoryDc, static_cast<int>(centerX), bottomY);
                SelectObject(memoryDc, oldPen);
                DeleteObject(pen);
            }
        }
    }
    SelectObject(memoryDc, oldFont);
    DeleteObject(font);
    BitBlt(windowDc, 0, 0, screenWidth, screenHeight, memoryDc, 0, 0, SRCCOPY);
    SelectObject(memoryDc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(memoryDc);
    ReleaseDC(overlayWindow, windowDc);
}

LRESULT CALLBACK OverlayWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        return 0;
    }
    if (message == WM_DESTROY) return 0;
    return DefWindowProcW(window, message, wParam, lParam);
}

bool CreateOverlayWindow() {
    if (overlayWindow) return true;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = OverlayWindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = L"FrostPlayerVisualOverlay";
    RegisterClassW(&windowClass);
    overlayWindow = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        windowClass.lpszClassName, L"Frost Player Visuals", WS_POPUP, 0, 0, screenWidth, screenHeight,
        nullptr, nullptr, instance, nullptr);
    if (!overlayWindow) return false;
    SetLayeredWindowAttributes(overlayWindow, KeyColor, 0, LWA_COLORKEY);
    return true;
}
}

void Initialize(std::function<uintptr_t(const char*, const char*)> resolver) {
    offsetResolver = std::move(resolver);
    CreateOverlayWindow();
}

void Configure(const Options& options) {
    settings = options;
    settings.maxDistance = std::clamp(settings.maxDistance, 50, 10000);
    settings.refreshRate = std::clamp(settings.refreshRate, 8, 100);
}

void Update() {
    if (!settings.enabled) {
        if (overlayWindow) ShowWindow(overlayWindow, SW_HIDE);
        return;
    }
    if (!overlayWindow && !CreateOverlayWindow()) {
        statusText = "Could not create player overlay";
        return;
    }
    const DWORD now = GetTickCount();
    if (!processHandle && now - lastAttach >= 1500) {
        lastAttach = now;
        Attach();
    }
    if (!processHandle) return;
    if (!dataModel && now - lastSnapshot >= 3000) {
        lastSnapshot = now;
        if (FindDataModel()) statusText = "Connected - reading player data";
        else statusText = "Roblox found - waiting for data model";
    }
    if (!dataModel) return;
    if (now - lastSnapshot >= 150) {
        lastSnapshot = now;
        SnapshotPlayers();
    }
    if (now - lastFit >= 500) {
        lastFit = now;
        FitOverlay();
    }
    if (now - lastDraw >= static_cast<DWORD>(settings.refreshRate)) {
        lastDraw = now;
        DrawOverlay();
    }
}

void Shutdown() {
    if (overlayWindow) {
        DestroyWindow(overlayWindow);
        overlayWindow = nullptr;
    }
    CloseTarget();
    offsetResolver = {};
}

std::string Status() {
    return statusText;
}
}
