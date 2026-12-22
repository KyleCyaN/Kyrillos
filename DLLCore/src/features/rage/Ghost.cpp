#include "Ghost.h"
#include "memory.h"
#include <Windows.h>

#include "features.h"

bool Ghost::isEnabled = false;

static uintptr_t g_moduleBase = 0;
static uintptr_t g_hookAddr = 0;
static bool g_installed = false;

// 48 89 5C 24 ??   mov [rsp+?], rbx
// 89 54 24 ??      mov [rsp+?], edx
// 55               push rbp
// 48 8B EC         mov rbp, rsp
static constexpr BYTE g_pattern[] = {
    0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp-8+arg_10], rbx
    0x89, 0x54, 0x24, 0x00, // mov [rsp-8+arg_8], edx
    0x55, // push rbp
    0x48, 0x8B, 0xEC, // mov rbp, rsp
};

static constexpr char g_mask[] =
        "****?" // mov [rsp-8+arg_10], rbx
        "***?" // mov [rsp-8+arg_8], edx
        "*" // push rbp
        "***"; // mov rbp, rsp
static_assert(sizeof(g_pattern) == sizeof(g_mask) - 1, "AOB/mask length mismatch");
static constexpr size_t kPrologueSize = sizeof(g_pattern);
static constexpr BYTE g_patchByte = 0xC3;
static BYTE g_savedOriginalBytes[kPrologueSize] = {};

void Ghost::Install()
{
    if (g_installed)
        return;

    g_moduleBase = Memory::GetModuleBase(GAME_MODULE);
    if (!g_moduleBase)
        return;

    g_hookAddr = Memory::FindUniquePattern(GAME_MODULE, g_pattern, g_mask);

    if (!g_hookAddr)
        return;

    // Verify the matched bytes match the expected pattern (with wildcards)
    {
        const auto *actual = reinterpret_cast<const BYTE *>(g_hookAddr);
        for (size_t pi = 0; pi < sizeof(g_pattern); pi++)
        {
            if (g_mask[pi] == '*' && actual[pi] != g_pattern[pi])
                return; // false match, abort
        }
    }

    __try
    {
        memcpy(g_savedOriginalBytes, reinterpret_cast<LPVOID>(g_hookAddr),
               kPrologueSize);

        DWORD oldProt = 0;
        VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), 1,
                       PAGE_EXECUTE_READWRITE, &oldProt);

        memcpy(reinterpret_cast<LPVOID>(g_hookAddr), &g_patchByte, 1);

        VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), 1, oldProt, &oldProt);

        isEnabled = true;
        g_installed = true;
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        g_hookAddr = 0;
    }
}

void Ghost::Uninstall()
{
    if (!g_installed)
        return;
    if (!g_hookAddr)
        return;

    __try
    {
        DWORD oldProt = 0;
        VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), kPrologueSize,
                       PAGE_EXECUTE_READWRITE, &oldProt);

        memcpy(reinterpret_cast<LPVOID>(g_hookAddr), g_savedOriginalBytes,
               kPrologueSize);

        VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), kPrologueSize, oldProt,
                       &oldProt);
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }

    isEnabled = false;
    g_installed = false;
}
