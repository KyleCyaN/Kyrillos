#include "NoClip.h"
#include "memory.h"
#include <Windows.h>

#include "features.h"

bool NoClip::isEnabled = false;

static const uint8_t kPatchBytes[6] = {0xE9, 0xB0, 0x01, 0x00, 0x00, 0x90};
static const uint8_t kOrigBytes[6] = {0x0F, 0x86, 0xAF, 0x01, 0x00, 0x00};

// AOB 定位 patch 点（不写死 RVA）：comiss xmm0,xmm7 ; jbe +disp ; movss xmm10,[rbp-70]
// patch 点（jbe 指令）在 AOB 匹配地址 +3（comiss 为 3 字节）。
static constexpr BYTE kPatchPattern[] = {
    0x0F, 0x2F, 0xC7, // comiss xmm0, xmm7
    0x0F, 0x86, 0x00, 0x00, 0x00, 0x00, // jbe loc_7FF610385768
    0xF3, 0x44, 0x0F, 0x10, 0x55, 0x00, // movss xmm10, [rbp+120h+var_190]
};
static constexpr char kPatchMask[] =
        "***" // comiss xmm0, xmm7
        "**????" // jbe loc_7FF610385768
        "*****?"; // movss xmm10, [rbp+120h+var_190]
static_assert(sizeof(kPatchPattern) == sizeof(kPatchMask) - 1, "AOB/mask length mismatch");
static constexpr uintptr_t kPatchDelta = 3; // jbe 相对 AOB 起始的偏移

static uintptr_t g_patchAddr = 0;
static bool g_installed = false;

static bool ResolvePatchAddr()
{
    if (g_patchAddr)
        return true;

    const uintptr_t match =
            Memory::FindUniquePattern(GAME_MODULE, kPatchPattern, kPatchMask);
    if (!match)
        return false;

    g_patchAddr = match + kPatchDelta;
    return true;
}

static bool g_patchAttempted = false;

static bool WritePatch(const uint8_t *bytes)
{
    Memory::WriteResult result{};
    const bool ok = Memory::WriteBytes(g_patchAddr, bytes, 6, &result);
    if (result.bytes)g_patchAttempted = true;
    return ok;
}

void NoClip::Install()
{
    if (g_installed)
        return;
    if (!ResolvePatchAddr())
        return;

    if (WritePatch(kPatchBytes))g_installed = true;
}

bool NoClip::Run()
{
    if (!g_installed)
    {
        Install(); // Run is reached only while the user still requests the feature.
        if (!g_installed)return false;
    }
    if (!g_patchAddr)
        return false;

    uint8_t cur = 0;
    if (!Memory::SafeReadByte(g_patchAddr, cur))
        return false;
    if (cur != kPatchBytes[0])
        return WritePatch(kPatchBytes);
    return true;
}

void NoClip::Uninstall()
{
    if (!g_installed && !g_patchAttempted)
        return;

    if (!g_patchAddr || !WritePatch(kOrigBytes))return;
    g_patchAttempted = false;
    g_installed = false;
}
