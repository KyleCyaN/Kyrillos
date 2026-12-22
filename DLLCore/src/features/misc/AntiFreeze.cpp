#include "features/common/RetainedDetour.h"
static RetainedDetour g_Detour = {0};
static SRWLOCK g_DetourLifecycleLock = SRWLOCK_INIT;
#include "AntiFreeze.h"
#include "memory.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

static bool g_Installed = false;
static uintptr_t g_HookAddr = 0;
static LPVOID g_Shellcode = nullptr;

//      cmp byte ptr [rax+78], 00
//      je  +0x1A
static constexpr BYTE pattern[] = {
    0x80, 0x78, 0x00, 0x00, // cmp byte ptr [rax+78h], 0
    0x74, 0x00, // jz short loc_7FF6102DF2EA
    0x0F, 0x57, 0xC0, // xorps xmm0, xmm0
    0x48, 0x8B, 0x9C, 0x24, 0x00, 0x00, 0x00, 0x00, // mov rbx, [rsp+0F8h+arg_18]
    0x48, 0x81, 0xC4, 0x00, 0x00, 0x00, 0x00, // add rsp, 0F0h
    0x5F, // pop rdi
    0xC3, // retn
};
static constexpr char mask[] =
        "**??" // cmp byte ptr [rax+78h], 0
        "*?" // jz short loc_7FF6102DF2EA
        "***" // xorps xmm0, xmm0
        "****????" // mov rbx, [rsp+0F8h+arg_18]
        "***????" // add rsp, 0F0h
        "*" // pop rdi
        "*"; // retn
static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");

static void InstallLocked()
{
    if (g_Detour.created)
    {
        g_Installed = RetainedDetourEnable(&g_Detour, g_HookAddr, g_Shellcode, 6) != FALSE;
        return; // Published executable bytes are never rebuilt.
    }
    if (g_Installed)
    {
        return;
    }

    g_HookAddr = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
    if (!g_HookAddr)
    {
        return;
    }

    if (!g_Shellcode)
    {
        g_Shellcode = Memory::AllocateNear(g_HookAddr);
        if (!g_Shellcode)
        {
            g_HookAddr = 0;
            return;
        }
    }

    // shellcode:
    // newmem:
    //     mov byte ptr [rax+78], 00   ; C6 40 78 00
    //     cmp byte ptr [rax+78], 00   ; 80 78 78 00
    //     je  ANTI_FREEZE+0x1A        ; 0F 84 rel32
    //     jmp ANTI_FREEZE+6           ; E9 rel32
    //
    // offsets:
    //   00: C6 40 78 00          mov byte ptr [rax+0x78], 0
    //   04: 80 78 78 00          cmp byte ptr [rax+0x78], 0
    //   08: 0F 84 ?? ?? ?? ??    je  rel32 → g_HookAddr + 0x1A
    //   0E: E9 ?? ?? ?? ??       jmp rel32 → g_HookAddr + 6
    // length: 0x13 (19 bytes)

    auto code = static_cast<BYTE *>(g_Shellcode);

    // mov byte ptr [rax+0x78], 0
    code[0x00] = 0xC6;
    code[0x01] = 0x40;
    code[0x02] = 0x78;
    code[0x03] = 0x00;

    // cmp byte ptr [rax+0x78], 0
    code[0x04] = 0x80;
    code[0x05] = 0x78;
    code[0x06] = 0x78;
    code[0x07] = 0x00;

    // je rel32 → g_HookAddr + 0x1A
    // next code -> shellcode_base + 0x0E
    const uintptr_t jeNext = reinterpret_cast<uintptr_t>(code) + 0x0E;
    const uintptr_t jeTarget = g_HookAddr + 0x1A;
    const auto jeRel = static_cast<int32_t>(jeTarget - jeNext);
    code[0x08] = 0x0F;
    code[0x09] = 0x84;
    memcpy(&code[0x0A], &jeRel, 4);

    // jmp rel32 → g_HookAddr + 6
    // next code -> shellcode_base + 0x13
    const uintptr_t jmpNext = reinterpret_cast<uintptr_t>(code) + 0x13;
    const uintptr_t jmpTarget = g_HookAddr + 6;
    const auto jmpRel = static_cast<int32_t>(jmpTarget - jmpNext);
    code[0x0E] = 0xE9;
    memcpy(&code[0x0F], &jmpRel, 4);

    g_Installed = RetainedDetourEnable(&g_Detour, g_HookAddr, g_Shellcode, 6) != FALSE;
}

static void UninstallLocked()
{
    if (!RetainedDetourDisable(&g_Detour)) return;
    g_Installed = false;
    // Stub and MinHook trampoline remain retained after entry restoration.
}

void AntiFreeze::Install()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    InstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}

void AntiFreeze::Uninstall()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    UninstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}
