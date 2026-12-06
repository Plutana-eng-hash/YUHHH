# Frost-Cli ❄

Frost-Cli is a Windows desktop command workspace with a midnight-blue interface, subtle animated snowfall, and a small built-in command terminal.

## Features

- Frost-blue / midnight-navy visual theme
- Full-screen, borderless transparent overlay window
- Always-on-top menu; press **Insert** to hide or show it
- Animated snowfall with adjustable density
- Live Roblox offset loading with version checks and disk caching
- Read-only player visuals overlay with boxes, names, health, distance, and snaplines
- Player visuals use current offset data for instance traversal, camera data, and world-to-screen projection
- Visual overlay follows the Roblox client window and can be enabled from the Players tab
- Overview dashboard and quick-start shortcuts
- Built-in terminal commands: `help`, `clear`, `version`, `about`, `snow`, and `time`
- Safe command handling: entered text is interpreted only by Frost-Cli's built-in command set; it is not passed to the system shell

## Build

Requirements: Windows 10/11, Visual Studio 2022 C++ workload, and CMake 3.20+.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
.\build\Release\Frost-Cli.exe
```

## GitHub Actions

Every push and pull request targeting `main` builds the Windows x64 executable and uploads `Frost-Cli-windows-x64.zip` as a workflow artifact. You can also start a build from the Actions tab using **Run workflow**.
