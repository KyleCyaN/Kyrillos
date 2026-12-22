#include "features/common/RetainedDetour.h"
static RetainedDetour g_Detour = {0};
static SRWLOCK g_DetourLifecycleLock = SRWLOCK_INIT;
#include "Assassination.h"
#include "memory.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

bool Assassination::isEnabled = false;

static uintptr_t g_moduleBase = 0;
static uintptr_t g_hookAddr = 0;
static LPVOID g_shellcode = nullptr;
static bool g_installed = false;

static void InstallLocked()
{
    if (g_Detour.created)
    {
        g_installed = RetainedDetourEnable(&g_Detour, g_hookAddr, g_shellcode, 5) != FALSE;
        return; // Published executable bytes are never rebuilt.
    }
    if (g_installed)
        return;

    g_moduleBase = Memory::GetModuleBase(GAME_MODULE);
    if (!g_moduleBase)
    {
        return;
    }

    static constexpr BYTE pattern[] = {
        0x0F, 0x57, 0xFF, // xorps xmm7, xmm7
        0x48, 0x8B, 0x81, 0x00, 0x00, 0x00, 0x00, // mov rax, [rcx+1A8h]
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // jz short loc_7FF6102035CC
        0xF3, 0x0F, 0x10, 0x40, 0x00, // movss xmm0, dword ptr [rax+28h]
        0xF3, 0x0F, 0x5C, 0x05, 0x00, 0x00, 0x00, 0x00, // subss xmm0, cs:dword_7FF6118D360C
    };
    static constexpr char mask[] =
            "***" // xorps xmm7, xmm7
            "***????" // mov rax, [rcx+1A8h]
            "***" // test rax, rax
            "*?" // jz short loc_7FF6102035CC
            "****?" // movss xmm0, dword ptr [rax+28h]
            "****????"; // subss xmm0, cs:dword_7FF6118D360C
    static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");

    const uintptr_t em = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
    if (!em)
    {
        return;
    }

    g_hookAddr = em + 0x0F; // AOB now starts two bytes earlier, at the full instruction.

    if (!g_shellcode)
    {
        g_shellcode = Memory::AllocateNear(g_hookAddr);
        if (!g_shellcode)
        {
            return;
        }
    }

    auto code = static_cast<BYTE *>(g_shellcode);
    size_t i = 0;

    code[i++] = 0x81;
    code[i++] = 0xB8;

    *reinterpret_cast<uint32_t *>(&code[i]) = 0x00000434;
    i += 4;
    *reinterpret_cast<uint32_t *>(&code[i]) = 0x00000000;
    i += 4;

    code[i++] = 0x75;
    size_t jneOffsetPos = i++;

    code[i++] = 0xC7;
    code[i++] = 0x40;
    code[i++] = 0x28;
    constexpr float f184 = 184.0f;

    memcpy(&code[i], &f184, 4);
    i += 4;

    code[i++] = 0xEB;
    size_t jmpContinuePos = i++;

    size_t label_zero = i;

    code[i++] = 0xC7;
    code[i++] = 0x40;
    code[i++] = 0x28;
    *reinterpret_cast<uint32_t *>(&code[i]) = 0x00000000;
    i += 4;

    size_t label_continue = i;

    code[i++] = 0xF3;
    code[i++] = 0x0F;
    code[i++] = 0x10;
    code[i++] = 0x40;
    code[i++] = 0x28;

    code[i++] = 0xE9;

    const uintptr_t retAddr = g_hookAddr + 5;
    const int32_t relBack = static_cast<int32_t>(
        retAddr - (reinterpret_cast<uintptr_t>(code + i) + 4));
    memcpy(&code[i], &relBack, 4);
    i += 4;

    code[jneOffsetPos] = static_cast<BYTE>(label_zero - (jneOffsetPos + 1));
    code[jmpContinuePos] =
            static_cast<BYTE>(label_continue - (jmpContinuePos + 1));

    g_installed = RetainedDetourEnable(&g_Detour, g_hookAddr, g_shellcode, 5) != FALSE;
}

static void UninstallLocked()
{
    if (!RetainedDetourDisable(&g_Detour)) return;
    g_installed = false;
    // Stub and MinHook trampoline remain retained after entry restoration.
}

void Assassination::Install()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    InstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}

void Assassination::Uninstall()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    UninstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}
