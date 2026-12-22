#include "features/common/RetainedDetour.h"
static RetainedDetour g_Detour = {0};
static SRWLOCK g_DetourLifecycleLock = SRWLOCK_INIT;
#include "Radar.h"
#include "memory.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

bool Radar::isEnabled = false;

static uintptr_t g_moduleBase = 0;
static uintptr_t g_hookAddr = 0;
static LPVOID g_shellcode = nullptr;
static bool g_installed = false;

static void InstallLocked()
{
    if (g_Detour.created)
    {
        g_installed = RetainedDetourEnable(&g_Detour, g_hookAddr, g_shellcode, 6) != FALSE;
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
        0x8B, 0x83, 0x00, 0x00, 0x00, 0x00, // mov eax, [rbx+510h]
        0x85, 0xC0, // test eax, eax
        0x7E, 0x00, // jle short loc_7FF6104FCA3C
        0x2B, 0xC6, // sub eax, esi
        0x0F, 0x48, 0xC5, // cmovs eax, ebp
        0x89, 0x83, 0x00, 0x00, 0x00, 0x00, // mov [rbx+510h], eax
        0x48, 0x8B, 0x5C, 0x24, 0x00, // mov rbx, [rsp+28h+arg_8]
    };
    static constexpr char mask[] =
            "**????" // mov eax, [rbx+510h]
            "**" // test eax, eax
            "*?" // jle short loc_7FF6104FCA3C
            "**" // sub eax, esi
            "***" // cmovs eax, ebp
            "**????" // mov [rbx+510h], eax
            "****?"; // mov rbx, [rsp+28h+arg_8]
    static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");
    g_hookAddr = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
    if (!g_hookAddr)
    {
        return;
    }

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
    const uintptr_t retAddr = g_hookAddr + 6;

    // mov [rbx+0x510], 1000
    code[i++] = 0xC7;
    code[i++] = 0x83;
    constexpr int32_t off510 = 0x510;
    memcpy(&code[i], &off510, 4);
    i += 4;
    constexpr int32_t val1000 = 1000;
    memcpy(&code[i], &val1000, 4);
    i += 4;

    // mov eax, [rbx+0x510]
    code[i++] = 0x8B;
    code[i++] = 0x83;
    memcpy(&code[i], &off510, 4);
    i += 4;

    // jmp rel32
    code[i++] = 0xE9;
    const int32_t jmpRel = static_cast<int32_t>(
        retAddr - (reinterpret_cast<uintptr_t>(code + i) + 4));
    memcpy(&code[i], &jmpRel, 4);
    i += 4;

    g_installed = RetainedDetourEnable(&g_Detour, g_hookAddr, g_shellcode, 6) != FALSE;
}

static void UninstallLocked()
{
    if (!RetainedDetourDisable(&g_Detour)) return;
    g_installed = false;
    // Stub and MinHook trampoline remain retained after entry restoration.
}

void Radar::Install()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    InstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}

void Radar::Uninstall()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    UninstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}
