#include "FastRespawn.h"
#include "memory.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

bool FastRespawn::isEnabled = false;

static uintptr_t g_moduleBase = 0;
static uintptr_t g_hookAddr = 0;
static bool g_installed = false;

void FastRespawn::Install()
{
    if (g_installed)
        return;

    g_moduleBase = Memory::GetModuleBase(GAME_MODULE);
    if (!g_moduleBase)
    {
        return;
    }

    static constexpr BYTE pattern[] = {
        0x03, 0xD0, // add edx, eax
        0x66, 0x0F, 0x6E, 0xC2, // movd xmm0, edx
        0xF3, 0x0F, 0xE6, 0xC0, // cvtdq2pd xmm0, xmm0
        0xF2, 0x0F, 0x11, 0x85, 0x00, 0x00, 0x00, 0x00, // movsd [rbp+17C0h+var_1330], xmm0
        0x48, 0x8D, 0x15, 0x00, 0x00, 0x00, 0x00, // lea rdx, aRespawntime; "respawnTime"
        0x48, 0x8D, 0x8D, 0x00, 0x00, 0x00, 0x00, // lea rcx, [rbp+17C0h+var_F20]
        0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF60FFDF190
        0x90, // nop
        0x48, 0x8D, 0x8D, 0x00, 0x00, 0x00, 0x00, // lea rcx, [rbp+17C0h+var_F20]
    };

    static constexpr char mask[] =
            "**" // add edx, eax
            "****" // movd xmm0, edx
            "****" // cvtdq2pd xmm0, xmm0
            "****????" // movsd [rbp+17C0h+var_1330], xmm0
            "***????" // lea rdx, aRespawntime; "respawnTime"
            "***????" // lea rcx, [rbp+17C0h+var_F20]
            "*????" // call sub_7FF60FFDF190
            "*" // nop
            "***????"; // lea rcx, [rbp+17C0h+var_F20]
    static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");

    g_hookAddr = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
    if (!g_hookAddr)
        return;

    if (const auto *addr = reinterpret_cast<uint8_t *>(g_hookAddr);
        addr[0] != 0x03 || addr[1] != 0xD0)
    {
        return;
    }

    DWORD oldProt;
    VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), 2,
                   PAGE_EXECUTE_READWRITE, &oldProt);
    constexpr BYTE patch[2] = {0x31, 0xD2}; // xor edx, edx
    memcpy(reinterpret_cast<LPVOID>(g_hookAddr), patch, 2);
    VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), 2, oldProt, &oldProt);

    isEnabled = true;
    g_installed = true;
}

void FastRespawn::Uninstall()
{
    if (!g_installed)
        return;
    if (!g_hookAddr)
        return;

    DWORD oldProt;
    VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), 2,
                   PAGE_EXECUTE_READWRITE, &oldProt);
    constexpr BYTE orig[2] = {0x03, 0xD0}; // add edx, eax
    memcpy(reinterpret_cast<LPVOID>(g_hookAddr), orig, 2);
    VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), 2, oldProt, &oldProt);

    isEnabled = false;
    g_installed = false;
}
