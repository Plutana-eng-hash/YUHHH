#include "esp.h"
#include <windows.h>
#include <tlhelp32.h>
#include <vector>
#include <string>
#include <thread>
#include <mutex>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdio>

FrostEspOptions g_espOptions;

namespace {
using u64 = std::uint64_t;
using u32 = std::uint32_t;
using f32 = float;

std::atomic_bool running{ false };
std::thread worker;
std::mutex statusMutex;
std::string statusText = "Waiting for Roblox";
FrostOffsetLookup offsetLookup = nullptr;
HANDLE processHandle = nullptr;
DWORD processId = 0;
u64 moduleBase = 0;
u64 dataModel = 0;
HWND gameWindow = nullptr;
HWND overlayWindow = nullptr;
int screenWidth = 1;
int screenHeight = 1;

void SetStatus(const std::string& value) {
    std::lock_guard<std::mutex> lock(statusMutex);
    statusText = value;
}

uintptr_t Off(const char* cls, const char* field) {
    return offsetLookup ? offsetLookup(cls, field) : 0;
}

template<class T>
bool Read(u64 address, T& value) {
    SIZE_T bytes = 0;
    return processHandle && address && ReadProcessMemory(processHandle, reinterpret_cast<LPCVOID>(address), &value, sizeof(T), &bytes) && bytes == sizeof(T);
}

u64 ReadPointer(u64 address) {
    u64 value = 0;
    Read(address, value);
    return value;
}

bool ValidAddress(u64 value) {
    return value > 0x10000 && value < 0x00007FFFFFFFFFFFULL;
}

DWORD FindRobloxProcess() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD found = 0;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") == 0) {
                found = entry.th32ProcessID;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

bool FindMainModule(DWORD pid, u64& base) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Module32FirstW(snapshot, &entry)) {
        base = reinterpret_cast<u64>(entry.modBaseAddr);
        found = base != 0;
    }
    CloseHandle(snapshot);
    return found;
}

std::string ReadRobloxString(u64 address) {
    if (!ValidAddress(address)) return {};
    struct StringLayout { u64 first; u64 second; u64 third; } value{};
    if (!Read(address, value)) return {};
    auto tryRead = [](u64 pointer, u64 length) -> std::string {
        if (!ValidAddress(pointer) || !length || length > 96) return {};
        char buffer[97]{};
        SIZE_T bytes = 0;
        if (!ReadProcessMemory(processHandle, reinterpret_cast<LPCVOID>(pointer), buffer, static_cast<SIZE_T>(length), &bytes) || bytes != length) return {};
        for (u64 i = 0; i < length; ++i) {
            unsigned char c = static_cast<unsigned char>(buffer[i]);
            if (c < 32 || c > 126) return {};
        }
        return std::string(buffer, static_cast<size_t>(length));
    };
    const u32 lowA = static_cast<u32>(value.first);
    const u32 highA = static_cast<u32>(value.first >> 32);
    const u32 lowB = static_cast<u32>(value.second);
    const u32 highB = static_cast<u32>(value.second >> 32);
    std::string result;
    if (!(result = tryRead(value.first, lowB)).empty()) return result;
    if (!(result = tryRead(value.first, highA ? highA : lowB)).empty()) return result;
    if (!(result = tryRead(value.first, lowA && lowA < 4096 ? lowA : highB)).empty()) return result;
    if (!(result = tryRead(value.second, lowA)).empty()) return result;
    if (!(result = tryRead(value.third, lowB)).empty()) return result;
    return {};
}

std::string InstanceName(u64 instance) {
    u64 containerOffset = Off("Instance", "NameContainer");
    u64 nameOffset = Off("Instance", "Name");
    if (containerOffset) {
        u64 container = ReadPointer(instance + containerOffset);
        if (container) {
            std::string value = ReadRobloxString(container + nameOffset);
            if (!value.empty()) return value;
        }
    }
    return ReadRobloxString(instance + nameOffset);
}

std::string InstanceClass(u64 instance) {
    u64 descriptor = ReadPointer(instance + Off("Instance", "ClassDescriptor"));
    if (!descriptor) return {};
    return ReadRobloxString(descriptor + Off("Instance", "ClassName"));
}

std::vector<u64> Children(u64 instance) {
    std::vector<u64> result;
    const u64 startOffset = Off("Instance", "ChildrenStart");
    const u64 endOffset = Off("Instance", "ChildrenEnd");
    // Current dumps store child entries as 16-byte records, not packed u64 pointers.
    const u64 stride = Off("Instance", "ChildrenStride");
    if (!instance || !startOffset || !endOffset || !stride || stride < sizeof(u64) || stride > 64) return result;

    const u64 container = ReadPointer(instance + startOffset);
    if (!ValidAddress(container)) return result;
    const u64 begin = ReadPointer(container);
    const u64 end = ReadPointer(container + endOffset);
    if (!ValidAddress(begin) || end <= begin || end - begin > 0x10000 || ((end - begin) % stride) != 0) return result;

    const size_t count = static_cast<size_t>((end - begin) / stride);
    if (count > 512) return result;
    result.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const u64 child = ReadPointer(begin + static_cast<u64>(i) * stride);
        if (ValidAddress(child)) result.push_back(child);
    }
    return result;
}

u64 FindChild(u64 parent, const std::string& name) {
    for (u64 child : Children(parent)) if (InstanceName(child) == name) return child;
    return 0;
}

u64 FindChildClass(u64 parent, const std::string& className) {
    for (u64 child : Children(parent)) if (InstanceClass(child) == className) return child;
    return 0;
}

bool Attach() {
    DWORD pid = FindRobloxProcess();
    if (!pid) {
        SetStatus("Roblox is not running");
        return false;
    }
    u64 base = 0;
    if (!FindMainModule(pid, base)) {
        SetStatus("Cannot locate Roblox module");
        return false;
    }
    HANDLE handle = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!handle) {
        SetStatus("Cannot read Roblox process");
        return false;
    }
    processId = pid;
    moduleBase = base;
    processHandle = handle;
    const char* required[][2] = {
        { "Instance", "ChildrenStart" }, { "Instance", "ChildrenEnd" },
        { "Instance", "ChildrenStride" },
        { "Instance", "ClassDescriptor" }, { "Instance", "ClassName" },
        { "Instance", "NameContainer" },
        // Instance::Name is zero in this dump and is a valid field offset, not a missing value.
        { "FakeDataModel", "Pointer" }, { "FakeDataModel", "RealDataModel" },
        { "Workspace", "CurrentCamera" }, { "Camera", "Position" },
        { "Camera", "Rotation" }, { "Camera", "FieldOfView" },
        { "Player", "LocalPlayer" }, { "Player", "ModelInstance" },
        { "BasePart", "Primitive" }, { "Primitive", "Position" },
        { "Humanoid", "Health" }, { "Humanoid", "MaxHealth" }
    };
    for (const auto& item : required) {
        if (!Off(item[0], item[1])) {
            SetStatus(std::string("Missing offset: ") + item[0] + "::" + item[1]);
            CloseHandle(processHandle);
            processHandle = nullptr;
            return false;
        }
    }
    u64 fakePointerOffset = Off("FakeDataModel", "Pointer");
    u64 realModelOffset = Off("FakeDataModel", "RealDataModel");
    if (!fakePointerOffset || !realModelOffset) {
        SetStatus("Required DataModel offsets are missing");
        CloseHandle(processHandle);
        processHandle = nullptr;
        return false;
    }
    u64 fakeModel = ReadPointer(moduleBase + fakePointerOffset);
    dataModel = fakeModel ? ReadPointer(fakeModel + realModelOffset) : 0;
    if (!ValidAddress(dataModel)) {
        SetStatus("Waiting for Roblox DataModel");
        CloseHandle(processHandle);
        processHandle = nullptr;
        return false;
    }
    SetStatus("Attached - offsets loaded");
    return true;
}

struct Vec3 { f32 x, y, z; };
struct CameraPose { Vec3 position{}; f32 rotation[9]{}; f32 fov = 70.0f; };

bool ReadCamera(u64 workspace, CameraPose& camera) {
    u64 cameraInstance = ReadPointer(workspace + Off("Workspace", "CurrentCamera"));
    if (!ValidAddress(cameraInstance)) cameraInstance = FindChild(workspace, "Camera");
    if (!ValidAddress(cameraInstance)) return false;
    if (!Read(cameraInstance + Off("Camera", "Position"), camera.position)) return false;
    if (!Read(cameraInstance + Off("Camera", "Rotation"), camera.rotation)) return false;
    f32 fov = 0;
    if (Read(cameraInstance + Off("Camera", "FieldOfView"), fov) && fov > 1.0f && fov < 179.0f) camera.fov = fov;
    return std::isfinite(camera.position.x) && std::isfinite(camera.position.y) && std::isfinite(camera.position.z);
}

bool ReadPartPosition(u64 part, Vec3& position) {
    u64 primitive = ReadPointer(part + Off("BasePart", "Primitive"));
    if (!ValidAddress(primitive)) return false;
    if (!Read(primitive + Off("Primitive", "Position"), position)) return false;
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
}

Vec3 Subtract(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
f32 Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
f32 Length(Vec3 a) { return std::sqrt(Dot(a, a)); }

bool WorldToScreen(Vec3 world, const CameraPose& camera, float& x, float& y) {
    Vec3 relative = Subtract(world, camera.position);
    f32 vx = Dot(relative, { camera.rotation[0], camera.rotation[1], camera.rotation[2] });
    f32 vy = Dot(relative, { camera.rotation[3], camera.rotation[4], camera.rotation[5] });
    f32 vz = Dot(relative, { camera.rotation[6], camera.rotation[7], camera.rotation[8] });
    f32 depth = -vz;
    if (!std::isfinite(depth) || depth < 0.05f) return false;
    f32 tanHalf = std::tan(camera.fov * 3.14159265358979323846f / 360.0f);
    f32 aspect = static_cast<f32>(screenWidth) / static_cast<f32>(std::max(1, screenHeight));
    f32 nx = (vx / depth) / (tanHalf * aspect);
    f32 ny = (vy / depth) / tanHalf;
    x = (nx + 1.0f) * 0.5f * static_cast<f32>(screenWidth);
    y = (1.0f - ny) * 0.5f * static_cast<f32>(screenHeight);
    return std::isfinite(x) && std::isfinite(y) && x > -120 && x < screenWidth + 120 && y > -120 && y < screenHeight + 120;
}

struct PlayerSnapshot {
    std::string name;
    Vec3 head{};
    Vec3 root{};
    f32 health = 100.0f;
    f32 maxHealth = 100.0f;
};

std::vector<PlayerSnapshot> SnapshotPlayers(u64& workspace, CameraPose& camera) {
    std::vector<PlayerSnapshot> players;
    workspace = 0;
    for (u64 child : Children(dataModel)) {
        std::string type = InstanceClass(child);
        if (type == "Workspace") workspace = child;
    }
    if (!workspace) return players;
    u64 playersService = FindChildClass(dataModel, "Players");
    if (!playersService) return players;
    u64 localPlayer = ReadPointer(playersService + Off("Player", "LocalPlayer"));
    if (!ReadCamera(workspace, camera)) return players;
    for (u64 player : Children(playersService)) {
        if (!ValidAddress(player) || player == localPlayer || InstanceClass(player) != "Player") continue;
        u64 character = ReadPointer(player + Off("Player", "ModelInstance"));
        if (!ValidAddress(character)) continue;
        u64 head = FindChild(character, "Head");
        u64 root = FindChild(character, "HumanoidRootPart");
        u64 humanoid = FindChildClass(character, "Humanoid");
        if (!head || !root) continue;
        PlayerSnapshot item{};
        item.name = InstanceName(player);
        if (item.name.empty() || !ReadPartPosition(head, item.head) || !ReadPartPosition(root, item.root)) continue;
        if (humanoid) {
            Read(humanoid + Off("Humanoid", "Health"), item.health);
            Read(humanoid + Off("Humanoid", "MaxHealth"), item.maxHealth);
        }
        if (!std::isfinite(item.health) || item.health < 0) item.health = 0;
        if (!std::isfinite(item.maxHealth) || item.maxHealth <= 0) item.maxHealth = 100;
        players.push_back(std::move(item));
    }
    return players;
}

struct WindowCandidate {
    DWORD pid;
    HWND handle;
    long long area;
};

BOOL CALLBACK FindGameWindowProc(HWND window, LPARAM parameter) {
    auto* result = reinterpret_cast<WindowCandidate*>(parameter);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != result->pid || !IsWindowVisible(window) || IsIconic(window) || GetWindow(window, GW_OWNER)) return TRUE;
    RECT client{};
    if (!GetClientRect(window, &client)) return TRUE;
    int width = client.right - client.left;
    int height = client.bottom - client.top;
    if (width < 400 || height < 250) return TRUE;
    long long area = static_cast<long long>(width) * height;
    if (area > result->area) {
        result->handle = window;
        result->area = area;
    }
    return TRUE;
}

void FitOverlay() {
    WindowCandidate target{ processId, nullptr, 0 };
    EnumWindows(FindGameWindowProc, reinterpret_cast<LPARAM>(&target));
    if (!target.handle) {
        ShowWindow(overlayWindow, SW_HIDE);
        return;
    }
    RECT client{};
    if (!GetClientRect(target.handle, &client)) return;
    POINT origin{ 0, 0 };
    ClientToScreen(target.handle, &origin);
    int width = client.right - client.left;
    int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;
    gameWindow = target.handle;
    screenWidth = width;
    screenHeight = height;
    SetWindowPos(overlayWindow, HWND_TOPMOST, origin.x, origin.y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

LRESULT CALLBACK OverlayProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_DESTROY) return 0;
    return DefWindowProcW(window, message, wParam, lParam);
}

void DrawOverlay(const std::vector<PlayerSnapshot>& players, const CameraPose& camera) {
    if (!overlayWindow) return;
    HDC dc = GetDC(overlayWindow);
    if (!dc) return;
    HDC memory = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, screenWidth, screenHeight);
    if (!memory || !bitmap) {
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        ReleaseDC(overlayWindow, dc);
        return;
    }
    HGDIOBJ previousBitmap = SelectObject(memory, bitmap);
    const COLORREF key = RGB(255, 0, 254);
    HBRUSH background = CreateSolidBrush(key);
    RECT bounds{ 0, 0, screenWidth, screenHeight };
    FillRect(memory, &bounds, background);
    DeleteObject(background);
    SetBkMode(memory, TRANSPARENT);
    HFONT font = CreateFontW(-14, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ previousFont = SelectObject(memory, font);
    HPEN linePen = CreatePen(PS_SOLID, 1, RGB(95, 190, 255));
    HGDIOBJ previousPen = SelectObject(memory, linePen);
    if (g_espOptions.enabled.load()) for (const auto& player : players) {
        float headX = 0, headY = 0, rootX = 0, rootY = 0;
        if (!WorldToScreen(player.head, camera, headX, headY) || !WorldToScreen(player.root, camera, rootX, rootY)) continue;
        float distance = Length(Subtract(player.root, camera.position));
        if (distance < 1.0f || distance > static_cast<float>(g_espOptions.maxDistance.load())) continue;
        float top = headY - std::max(4.0f, (rootY - headY) * 0.12f);
        float bottom = rootY + std::max(4.0f, (rootY - headY) * 0.08f);
        float height = bottom - top;
        if (height < 7.0f || height > screenHeight * 1.5f) continue;
        float width = std::max(12.0f, height * 0.48f);
        float left = rootX - width * 0.5f;
        float right = rootX + width * 0.5f;
        if (g_espOptions.snaplines.load()) {
            MoveToEx(memory, screenWidth / 2, screenHeight, nullptr);
            LineTo(memory, static_cast<int>(rootX), static_cast<int>(bottom));
        }
        if (g_espOptions.boxes.load()) {
            Rectangle(memory, static_cast<int>(left), static_cast<int>(top), static_cast<int>(right), static_cast<int>(bottom));
        }
        if (g_espOptions.names.load()) {
            SetTextColor(memory, RGB(245, 249, 255));
            SIZE textSize{};
            std::wstring label(player.name.begin(), player.name.end());
            GetTextExtentPoint32W(memory, label.c_str(), static_cast<int>(label.size()), &textSize);
            TextOutW(memory, static_cast<int>(rootX - textSize.cx * 0.5f), static_cast<int>(top - 19), label.c_str(), static_cast<int>(label.size()));
        }
        if (g_espOptions.distance.load()) {
            wchar_t label[40]{};
            swprintf_s(label, L"%.0f studs", distance);
            SetTextColor(memory, RGB(145, 205, 255));
            TextOutW(memory, static_cast<int>(left), static_cast<int>(bottom + 3), label, static_cast<int>(wcslen(label)));
        }
        if (g_espOptions.health.load()) {
            float ratio = std::clamp(player.health / player.maxHealth, 0.0f, 1.0f);
            RECT backgroundBar{ static_cast<int>(left - 7), static_cast<int>(top), static_cast<int>(left - 3), static_cast<int>(bottom) };
            HBRUSH barBackground = CreateSolidBrush(RGB(35, 39, 48));
            FillRect(memory, &backgroundBar, barBackground);
            DeleteObject(barBackground);
            RECT healthBar{ static_cast<int>(left - 7), static_cast<int>(bottom - height * ratio), static_cast<int>(left - 3), static_cast<int>(bottom) };
            HBRUSH barFill = CreateSolidBrush(RGB(static_cast<BYTE>(255 * (1.0f - ratio)), static_cast<BYTE>(210 * ratio), 90));
            FillRect(memory, &healthBar, barFill);
            DeleteObject(barFill);
        }
    }
    SelectObject(memory, previousPen);
    SelectObject(memory, previousFont);
    DeleteObject(linePen);
    DeleteObject(font);
    BitBlt(dc, 0, 0, screenWidth, screenHeight, memory, 0, 0, SRCCOPY);
    SelectObject(memory, previousBitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(overlayWindow, dc);
}

bool CreateOverlay(HINSTANCE instance) {
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = OverlayProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = L"FrostCliEspOverlay";
    RegisterClassW(&windowClass);
    overlayWindow = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        windowClass.lpszClassName, L"Frost-Cli Visuals", WS_POPUP, 0, 0, screenWidth, screenHeight, nullptr, nullptr, instance, nullptr);
    if (!overlayWindow) return false;
    SetLayeredWindowAttributes(overlayWindow, RGB(255, 0, 254), 0, LWA_COLORKEY);
    ShowWindow(overlayWindow, SW_SHOWNOACTIVATE);
    return true;
}

void Run() {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!CreateOverlay(instance)) {
        SetStatus("Could not create visuals overlay");
        running = false;
        return;
    }
    SetStatus("Waiting for Roblox");
    auto lastFit = std::chrono::steady_clock::now();
    auto lastSnapshot = std::chrono::steady_clock::now();
    std::vector<PlayerSnapshot> players;
    CameraPose camera{};
    u64 workspace = 0;
    bool attached = false;
    MSG message{};
    while (running.load()) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (!running.load()) break;
        auto now = std::chrono::steady_clock::now();
        // Detect Roblox closing while attached and release the stale handle so
        // the worker can report the exact state and automatically reconnect.
        if (attached && processHandle && WaitForSingleObject(processHandle, 0) == WAIT_OBJECT_0) {
            CloseHandle(processHandle);
            processHandle = nullptr;
            processId = 0;
            moduleBase = 0;
            dataModel = 0;
            attached = false;
            players.clear();
            SetStatus("Roblox is not running");
        }
        if (!attached) {
            if (Attach()) {
                attached = true;
                lastSnapshot = now - std::chrono::seconds(1);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(800));
                continue;
            }
        }
        if (now - lastFit >= std::chrono::milliseconds(500)) {
            FitOverlay();
            lastFit = now;
        }
        if (now - lastSnapshot >= std::chrono::milliseconds(100)) {
            players = SnapshotPlayers(workspace, camera);
            lastSnapshot = now;
            if (!workspace) SetStatus("Attached - waiting for Workspace");
            else SetStatus("Attached - live player data");
        }
        DrawOverlay(players, camera);
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    if (overlayWindow) {
        DestroyWindow(overlayWindow);
        overlayWindow = nullptr;
    }
    if (processHandle) {
        CloseHandle(processHandle);
        processHandle = nullptr;
    }
    processId = 0;
    moduleBase = 0;
    dataModel = 0;
}

}

bool StartFrostEsp(FrostOffsetLookup lookup) {
    if (running.exchange(true)) return true;
    offsetLookup = lookup;
    worker = std::thread(Run);
    return true;
}

void StopFrostEsp() {
    running = false;
    if (worker.joinable()) worker.join();
}

std::string FrostEspStatus() {
    std::lock_guard<std::mutex> lock(statusMutex);
    return statusText;
}
