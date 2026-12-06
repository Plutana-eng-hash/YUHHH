#pragma once
#include <cstdint>
#include <string>
#include <atomic>

struct FrostEspOptions {
    std::atomic_bool enabled{ false };
    std::atomic_bool boxes{ true };
    std::atomic_bool names{ true };
    std::atomic_bool health{ true };
    std::atomic_bool distance{ true };
    std::atomic_bool snaplines{ false };
    std::atomic_uint maxDistance{ 1500 };
};

using FrostOffsetLookup = uintptr_t(*)(const char*, const char*);

extern FrostEspOptions g_espOptions;
bool StartFrostEsp(FrostOffsetLookup lookup);
void StopFrostEsp();
std::string FrostEspStatus();
