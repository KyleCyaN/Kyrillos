#include "features/common/RetainedDetour.h"
static RetainedDetour g_Detours[3] = {0};
static SRWLOCK g_DetourLifecycleLock = SRWLOCK_INIT;
#include "Accuracy.h"
#include "memory.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

bool Accuracy::isEnabled = false;

static uintptr_t g_moduleBase = 0;
static uintptr_t g_hookAddr1 = 0;
static uintptr_t g_hookAddr2 = 0;
static uintptr_t g_hookAddr3 = 0;
static BYTE g_origBytes1[11] = {0};
static BYTE g_origBytes2[11] = {0};
static BYTE g_origBytes3[11] = {0};
static LPVOID g_shellcode1 = nullptr;
static LPVOID g_shellcode2 = nullptr;
static LPVOID g_shellcode3 = nullptr;
static bool g_installed = false;

static bool InstallSingleHook(RetainedDetour *owner, uintptr_t &hookAddr, LPVOID &shellcode,
                              BYTE *origBytes, const BYTE *pattern,
                              const char *mask, size_t patternOffset = 0)
{
    if (owner->created)
        return RetainedDetourEnable(owner, hookAddr, shellcode, 11) != FALSE;
    hookAddr = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
    if (hookAddr) hookAddr += patternOffset; // Context prefix is not part of the hook.
    if (hookAddr && ((owner != &g_Detours[0] && hookAddr == g_Detours[0].address) ||
                     (owner != &g_Detours[1] && hookAddr == g_Detours[1].address)))
    {
        SetLastError(ERROR_ALREADY_EXISTS);
        return false;
    }
    if (!hookAddr)
    {
        return false;
    }

    if (!shellcode)
    {
        shellcode = Memory::AllocateNear(hookAddr);
        if (!shellcode)
        {
            return false;
        }
    }

    auto code = static_cast<BYTE *>(shellcode);
    size_t i = 0;
    const uintptr_t retAddr = hookAddr + 11;

    // subss xmm0, xmm0
    code[i++] = 0xF3;
    code[i++] = 0x0F;
    code[i++] = 0x5C;
    code[i++] = 0xC0;
    // mov rcx, [rbx+0x3B0]
    code[i++] = 0x48;
    code[i++] = 0x8B;
    code[i++] = 0x8B;

    constexpr int32_t off3B0 = 0x3B0;
    memcpy(&code[i], &off3B0, 4);
    i += 4;
    // jmp rel32
    code[i++] = 0xE9;
    const int32_t jmpRel = static_cast<int32_t>(
        retAddr - (reinterpret_cast<uintptr_t>(code + i) + 4));
    memcpy(&code[i], &jmpRel, 4);
    i += 4;

    return RetainedDetourEnable(owner, hookAddr, shellcode, 11) != FALSE;
}

static void InstallLocked()
{
    if (g_installed)
        return;

    g_moduleBase = Memory::GetModuleBase(GAME_MODULE);
    if (!g_moduleBase)
    {
        return;
    }

    static constexpr BYTE pat1[] = {
        0xF3, 0x0F, 0x5C, 0xC2, // subss xmm0, xmm2
        0x48, 0x8B, 0x8B, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rbx+3B0h]
    };
    static constexpr char pat1Mask[] =
            "****" // subss xmm0, xmm2
            "***????"; // mov rcx, [rbx+3B0h]
    static_assert(sizeof(pat1) == sizeof(pat1Mask) - 1, "AOB/mask length mismatch");
    const bool ok1 = InstallSingleHook(&g_Detours[0], g_hookAddr1, g_shellcode1, g_origBytes1,
                                       pat1, pat1Mask);

    static constexpr BYTE pat2[] = {
        0x89, 0x4C, 0x24, 0x00, // mov [rsp+58h+var_20], ecx
        0x8B, 0x4C, 0x24, 0x00, // mov ecx, [rsp+58h+var_28]
        0xF3, 0x0F, 0x10, 0x44, 0x24, 0x00, // movss xmm0, [rsp+58h+var_20]
        0x0F, 0xAF, 0xC8, // imul ecx, eax
        0x89, 0x4C, 0x24, 0x00, // mov [rsp+58h+var_28], ecx
        0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x00, // movss xmm1, [rsp+58h+var_28]
        0x0F, 0x2E, 0xC1, // ucomiss xmm0, xmm1
        0x7A, 0x00, // jp short loc_7FF6101549CE
        0x74, 0x00, // jz short loc_7FF6101549D5
        0xF3, 0x0F, 0x5F, 0xC8, // maxss xmm1, xmm0
        0x0F, 0x28, 0xC1, // movaps xmm0, xmm1
        0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov eax, cs:dword_7FF611C53070
        0xF3, 0x0F, 0x58, 0xC2, // addss xmm0, xmm2
        0x48, 0x8B, 0x8B, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rbx+3B0h]
    };
    static constexpr char pat2Mask[] =
            "***?" // mov [rsp+58h+var_20], ecx
            "***?" // mov ecx, [rsp+58h+var_28]
            "*****?" // movss xmm0, [rsp+58h+var_20]
            "***" // imul ecx, eax
            "***?" // mov [rsp+58h+var_28], ecx
            "*****?" // movss xmm1, [rsp+58h+var_28]
            "***" // ucomiss xmm0, xmm1
            "*?" // jp short loc_7FF6101549CE
            "*?" // jz short loc_7FF6101549D5
            "****" // maxss xmm1, xmm0
            "***" // movaps xmm0, xmm1
            "**????" // mov eax, cs:dword_7FF611C53070
            "****" // addss xmm0, xmm2
            "***????"; // mov rcx, [rbx+3B0h]
    static_assert(sizeof(pat2) == sizeof(pat2Mask) - 1, "AOB/mask length mismatch");
    const bool ok2 = InstallSingleHook(&g_Detours[1], g_hookAddr2, g_shellcode2, g_origBytes2,
                                       pat2, pat2Mask, 47);

    // The legacy short AOB was scanned again AFTER hook 2 patched its first
    // match, so slot 3 selected the next addss site. Give it an independent
    // unique signature; reusing pat2 here loses slot 3 after hook 2 installs.
    static constexpr BYTE pat3[] = {
        0xF3, 0x0F, 0x59, 0xD6, // mulss xmm2, xmm6
        0x89, 0x4C, 0x24, 0x00, // mov [rsp+58h+var_28], ecx
        0xF3, 0x0F, 0x10, 0x4C, 0x24, 0x00, // movss xmm1, [rsp+58h+var_28]
        0x0F, 0x2E, 0xC1, // ucomiss xmm0, xmm1
        0x7A, 0x00, // jp short loc_7FF610154BE6
        0x74, 0x00, // jz short loc_7FF610154BED
        0xF3, 0x0F, 0x5F, 0xC8, // maxss xmm1, xmm0
        0x0F, 0x28, 0xC1, // movaps xmm0, xmm1
        0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov eax, cs:dword_7FF611C53070
        0xF3, 0x0F, 0x58, 0xC2, // addss xmm0, xmm2
        0x48, 0x8B, 0x8B, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rbx+3B0h]
    };
    static constexpr char pat3Mask[] =
            "****" // mulss xmm2, xmm6
            "***?" // mov [rsp+58h+var_28], ecx
            "*****?" // movss xmm1, [rsp+58h+var_28]
            "***" // ucomiss xmm0, xmm1
            "*?" // jp short loc_7FF610154BE6
            "*?" // jz short loc_7FF610154BED
            "****" // maxss xmm1, xmm0
            "***" // movaps xmm0, xmm1
            "**????" // mov eax, cs:dword_7FF611C53070
            "****" // addss xmm0, xmm2
            "***????"; // mov rcx, [rbx+3B0h]
    static_assert(sizeof(pat3) == sizeof(pat3Mask) - 1,
                  "AOB/mask length mismatch");
    static constexpr size_t kPat3HookOffset = 34;
    static_assert(sizeof(pat3) == kPat3HookOffset + 11,
                  "pat3 prefix must end with the original 11-byte hook span");

    if (const bool ok3 = InstallSingleHook(&g_Detours[2], g_hookAddr3, g_shellcode3,
                                           g_origBytes3, pat3, pat3Mask, kPat3HookOffset);
        !ok1 && !ok2 && !ok3)
    {
        return;
    }

    g_installed = true;
}

static void UninstallLocked()
{
    const BOOL first = RetainedDetourDisable(&g_Detours[0]);
    const DWORD error1 = first ? ERROR_SUCCESS : GetLastError();
    const BOOL second = RetainedDetourDisable(&g_Detours[1]);
    const DWORD error2 = second ? ERROR_SUCCESS : GetLastError();
    const BOOL third = RetainedDetourDisable(&g_Detours[2]);
    if (first && second && third) g_installed = false;
    else if (error1 || error2) SetLastError(error1 ? error1 : error2);
}

void Accuracy::Install()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    InstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}

void Accuracy::Uninstall()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    UninstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}
