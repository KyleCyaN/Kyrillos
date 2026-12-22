#pragma once
#include <Windows.h>
#include <cstdint>
#include <vector>

struct ManualMapResult
{
    uintptr_t imageBase = 0;
    uintptr_t entryPoint = 0;
    SIZE_T imageSize = 0;
    bool success = false;
};

struct ManualMapContext
{
    uint8_t *imageBase;
    SIZE_T imageSize;
};

ManualMapResult ManualMapDll(HANDLE hProcess,
                             const std::vector<uint8_t> &dllBytes,
                             void *preferredBase = nullptr);

bool ManualUnmapDll(HANDLE hProcess, uintptr_t dllBase, SIZE_T dllSize);
