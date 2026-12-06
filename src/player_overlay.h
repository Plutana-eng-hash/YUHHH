#pragma once
#include <windows.h>
#include <cstdint>
#include <functional>
#include <string>

namespace frost::players {
struct Options {
    bool enabled = true;
    bool boxes = true;
    bool names = true;
    bool health = true;
    bool distance = false;
    bool snaplines = false;
    bool colorful = false;
    int maxDistance = 1500;
    int refreshRate = 16;
};

void Initialize(std::function<uintptr_t(const char*, const char*)> resolver);
void Configure(const Options& options);
void Update();
void Shutdown();
std::string Status();
}
