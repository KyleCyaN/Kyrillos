#include "features/common/RetainedDetour.h"
static RetainedDetour g_Detour = {0};
static SRWLOCK g_DetourLifecycleLock = SRWLOCK_INIT;
#include "VIP.h"
#include "memory.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

bool VIP::isEnabled = false;

static uintptr_t g_moduleBase = 0;
static uintptr_t g_hookAddr = 0;
static LPVOID g_shellcode = nullptr;
static bool g_installed = false;

static void InstallLocked()
{
    if (g_Detour.created)
    {
        g_installed = RetainedDetourEnable(&g_Detour, g_hookAddr, g_shellcode, 11) != FALSE;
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
        0x44, 0x01, 0x37, // add [rdi], r14d
        0x0F, 0xB6, 0x84, 0x24, 0x00, 0x00, 0x00, 0x00, // movzx eax, [rsp+98h+arg_10]
    };
    static constexpr char mask[] =
            "***" // add [rdi], r14d
            "****????"; // movzx eax, [rsp+98h+arg_10]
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
    const uintptr_t retAddr = g_hookAddr + 11;

    // inc rdi
    code[i++] = 0x48;
    code[i++] = 0xFF;
    code[i++] = 0xC7;
    // mov [rdi], rdi
    code[i++] = 0x48;
    code[i++] = 0x89;
    code[i++] = 0x3F;
    // add [rdi], r14d
    code[i++] = 0x44;
    code[i++] = 0x01;
    code[i++] = 0x37;
    // movzx eax, byte ptr [rsp+000000B0]
    code[i++] = 0x0F;
    code[i++] = 0xB6;
    code[i++] = 0x84;
    code[i++] = 0x24;
    code[i++] = 0xB0;
    code[i++] = 0x00;
    code[i++] = 0x00;
    code[i++] = 0x00;
    // jmp rel32
    code[i++] = 0xE9;
    const int32_t jmpRel = static_cast<int32_t>(
        retAddr - (reinterpret_cast<uintptr_t>(code + i) + 4));
    memcpy(&code[i], &jmpRel, 4);
    i += 4;

    g_installed = RetainedDetourEnable(&g_Detour, g_hookAddr, g_shellcode, 11) != FALSE;
}

static void UninstallLocked()
{
    if (!RetainedDetourDisable(&g_Detour)) return;
    g_installed = false;
    // Stub and MinHook trampoline remain retained after entry restoration.
}

void VIP::Install()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    InstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}

void VIP::Uninstall()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    UninstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}
