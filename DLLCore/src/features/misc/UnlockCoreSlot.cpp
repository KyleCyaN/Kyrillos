#include "UnlockCoreSlot.h"

#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"

#include <Windows.h>
#include <stdint.h>
#include <string.h>

namespace
{
    constexpr SIZE_T kHookCount = 4;
    constexpr SIZE_T kGateOffset = 0x800;
    constexpr uint32_t kAnyType = 0xD535926A; // Native wildcard, NOT Joker (0xC98C2DDC).
    struct Hook
    {
        RetainedDetour detour;
        uintptr_t site;
        SIZE_T span;
        BYTE *code;
    };

    Hook g_hooks[kHookCount] = {};
    SRWLOCK g_lifecycle = SRWLOCK_INIT;
    volatile LONG *g_gate = nullptr;

    // IDA evidence (sample SHA256 edd31292b0a6631c011342d653b0100d36efa793d83922ccc2d72e3316e6b015):
    // BuildEquipmentData: AOB 0x7FF6108A552E, count clamp 0x7FF6108A5546,
    //   slot type 0x7FF6108A558B -> native Any branch 0x7FF6108A588B.
    // BuildCoreSlotCandidates: 0x7FF6108A64C2 -> classified type at +0x41.
    // ValidateCoreForSlot: 0x7FF610118EC4 -> classified type at +0x47.
    // Equipment-set +C0/+C4/+C8 are cumulative category counts; +CC is
    // wildcard count. Loadout +C0..+D0 instead holds FIVE equipped item IDs.
    // Never write either object: gate all three type consumers consistently.
    // The validator also runs when equipment changes restore cached cores.

    // Relocations and layout displacements are wildcarded. Validate the native
    // MOV / three ADDs / upper-bound sequence again before publishing any code.
    static constexpr BYTE pattern[] = {
        0x8B, 0x93, 0x00, 0x00, 0x00, 0x00, // mov edx, [rbx+0CCh]
        0x03, 0x93, 0x00, 0x00, 0x00, 0x00, // add edx, [rbx+0C8h]
        0x03, 0x93, 0x00, 0x00, 0x00, 0x00, // add edx, [rbx+0C4h]
        0x03, 0x93, 0x00, 0x00, 0x00, 0x00, // add edx, [rbx+0C0h]
        0xB8, 0x00, 0x00, 0x00, 0x00, // mov eax, 5
        0x3B, 0xD0, // cmp edx, eax
        0x0F, 0x4F, 0xD0, // cmovg edx, eax
        0x45, 0x33, 0xF6, // xor r14d, r14d
        0x48, 0x63, 0xC2, // movsxd rax, edx
        0x48, 0x89, 0x45, 0x00, // mov [rbp+3F0h+var_450], rax
        0x85, 0xD2, // test edx, edx
        0x0F, 0x8E, 0x00, 0x00, 0x00, 0x00, // jle native_done
        0x45, 0x33, 0xFF, // xor r15d, r15d
        0x33, 0xD2, // xor edx, edx
        0x8D, 0x4A, 0x00, // lea ecx, [rdx+50h]
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_allocate
        0x48, 0x89, 0x45, 0x00, // mov [rbp+3F0h+var_418], rax
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // jz short allocation_failed
        0x48, 0x8B, 0x57, 0x00, // mov rdx, [rdi+58h]
        0x48, 0x8B, 0xC8, // mov rcx, rax
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_construct_slot
        0x48, 0x8B, 0xF8, // mov rdi, rax
    };
    static constexpr char mask[] =
            "**????" // mov edx, [rbx+0CCh]
            "**????" // add edx, [rbx+0C8h]
            "**????" // add edx, [rbx+0C4h]
            "**????" // add edx, [rbx+0C0h]
            "*????" // mov eax, 5
            "**" // cmp edx, eax
            "***" // cmovg edx, eax
            "***" // xor r14d, r14d
            "***" // movsxd rax, edx
            "***?" // mov [rbp+3F0h+var_450], rax
            "**" // test edx, edx
            "**????" // jle native_done
            "***" // xor r15d, r15d
            "**" // xor edx, edx
            "**?" // lea ecx, [rdx+50h]
            "*????" // call native_allocate
            "***?" // mov [rbp+3F0h+var_418], rax
            "***" // test rax, rax
            "*?" // jz short allocation_failed
            "***?" // mov rdx, [rdi+58h]
            "***" // mov rcx, rax
            "*????" // call native_construct_slot
            "***"; // mov rdi, rax
    static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");


    // Entire local classification ladders contain no relocations. Match them
    // exactly: a changed build must fail closed, not jump by an unverified RVA.
    static constexpr BYTE filterPattern[] = {
        0x8B, 0x8B, 0xC0, 0, 0, 0, 0x44, 0x3B, 0xE1, 0x7D, 0x07,
        0xBB, 0x91, 0x86, 0x55, 0x0D, 0xEB, 0x2F,
        0x8B, 0x93, 0xC4, 0, 0, 0, 0x8D, 0x04, 0x0A,
        0x44, 0x3B, 0xE0, 0x7D, 0x07, 0xBB, 0x53, 0x8C, 0x1A, 0x76,
        0xEB, 0x1A, 0x8B, 0x83, 0xC8, 0, 0, 0, 0x03, 0xC2, 0x03, 0xC1,
        0xBB, 0x6A, 0x92, 0x35, 0xD5, 0xB9, 0x5F, 0xB9, 0xC6, 0xBF,
        0x44, 0x3B, 0xE0, 0x0F, 0x4C, 0xD9, 0x0F, 0x57, 0xC9,
    };
    static constexpr BYTE validatorPattern[] = {
        0x41, 0x8B, 0x89, 0xC0, 0, 0, 0, 0x8B, 0xDA, 0x3B, 0xF1,
        0x7D, 0x08, 0x41, 0xBB, 0x91, 0x86, 0x55, 0x0D, 0xEB, 0x32,
        0x41, 0x8B, 0x91, 0xC4, 0, 0, 0, 0x8D, 0x04, 0x0A, 0x3B, 0xF0,
        0x7D, 0x08, 0x41, 0xBB, 0x53, 0x8C, 0x1A, 0x76, 0xEB, 0x1C,
        0x41, 0x8B, 0x81, 0xC8, 0, 0, 0, 0x41, 0xBB, 0x6A, 0x92, 0x35, 0xD5,
        0x03, 0xC2, 0x03, 0xC1, 0xB9, 0x5F, 0xB9, 0xC6, 0xBF,
        0x3B, 0xF0, 0x44, 0x0F, 0x4C, 0xD9,
    };
    static_assert(sizeof(filterPattern) == 0x44 && sizeof(validatorPattern) == 0x47,
                  "Native classification signatures changed");

    template<SIZE_T N>
    uintptr_t FindExact(const BYTE (&bytes)[N])
    {
        char exactMask[N + 1] = {};
        memset(exactMask, '*', N);
        return Memory::FindUniquePattern(GAME_MODULE, bytes, exactMask);
    }

    bool EmitJump(BYTE *at, uintptr_t target)
    {
        int32_t relative = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(at) + 5, target, relative))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        at[0] = 0xE9;
        memcpy(at + 1, &relative, sizeof(relative));
        return true;
    }

    // No callback into the DLL, stack changes or relocated PC-relative operands.
    // Disabled entries replay the exact displaced MOV. The following native CMP
    // overwrites flags. Enabled paths reach native code that overwrites flags
    // before consuming them; no original flags are live across these four sites.
    bool BuildStub(BYTE *page, uintptr_t gate, const Hook &hook, const BYTE *original,
                   const BYTE *enabled, SIZE_T enabledSize, uintptr_t enabledTarget)
    {
        if (enabledSize > 32 || hook.span > 7)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return false;
        }
        const uintptr_t address = reinterpret_cast<uintptr_t>(page);
        int32_t gateRelative = 0;
        if (!Memory::TryRel32(address + 7, gate, gateRelative))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        static constexpr BYTE prefix[] = {0x83, 0x3D, 0, 0, 0, 0, 0, 0x74, 0};
        memcpy(page, prefix, sizeof(prefix)); // cmp [rip+gate],0; je disabled
        memcpy(page + 2, &gateRelative, sizeof(gateRelative));
        page[8] = static_cast<BYTE>(enabledSize + 5);
        SIZE_T cursor = sizeof(prefix);
        memcpy(page + cursor, enabled, enabledSize);
        cursor += enabledSize;
        if (!EmitJump(page + cursor, enabledTarget))
            return false;
        cursor += 5;
        memcpy(page + cursor, original, hook.span);
        cursor += hook.span;
        return EmitJump(page + cursor, hook.site + hook.span);
    }

    bool Prepare()
    {
        if (g_gate)
            return true;
        const uintptr_t anchor = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
        const uintptr_t filter = FindExact(filterPattern);
        const uintptr_t validator = FindExact(validatorPattern);
        if (!anchor || !filter || !validator)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }

        BYTE count[34] = {};
        if (!DetourRead(anchor, count, sizeof(count)))
            return false;
        // This version's three type consumers must use the same +C0/+C4/+C8
        // layout. Do not accept a layout merely because its fields are adjacent.
        int32_t firstOffset = 0;
        memcpy(&firstOffset, count + 2, sizeof(firstOffset));
        bool valid = count[0] == 0x8B && count[1] == 0x93 && firstOffset == 0xCC;
        for (SIZE_T i = 0; i < 3; ++i)
        {
            int32_t offset = 0;
            memcpy(&offset, count + 8 + i * 6, sizeof(offset));
            valid = valid && count[6 + i * 6] == 0x03 && count[7 + i * 6] == 0x93 &&
                    offset == firstOffset - static_cast<int32_t>((i + 1) * 4);
        }
        static constexpr BYTE limit[] = {
            0xB8, 0x05, 0, 0, 0, 0x3B, 0xD0, 0x0F, 0x4F, 0xD0,
        };
        static constexpr BYTE panelEntry[] = {
            0x8B, 0x8B, 0xC0, 0, 0, 0, 0x44, 0x3B, 0xF1,
            0x0F, 0x8D, 0xDA, 0, 0, 0,
        };
        static constexpr BYTE panelAny[] = {0xC7, 0x45, 0x08, 0x6A, 0x92, 0x35, 0xD5};
        BYTE panel[sizeof(panelEntry)] = {};
        BYTE any[sizeof(panelAny)] = {};
        const uintptr_t panelSite = anchor + 0x5D;
        const uintptr_t panelTarget = panelSite + 0x300;
        if (!DetourRead(panelSite, panel, sizeof(panel)) ||
            !DetourRead(panelTarget, any, sizeof(any)))
            return false;
        if (!valid || memcmp(count + 24, limit, sizeof(limit)) ||
            memcmp(panel, panelEntry, sizeof(panel)) || memcmp(any, panelAny, sizeof(any)))
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }

        // Count is substituted AFTER all three ADDs, immediately before the native
        // clamp: exactly five even if the source counts are negative or overflow.
        g_hooks[0].site = anchor + 24;
        g_hooks[0].span = 5; // mov eax,5
        g_hooks[1].site = panelSite;
        g_hooks[1].span = 6; // mov ecx,[rbx+C0]
        g_hooks[2].site = filter;
        g_hooks[2].span = 6; // mov ecx,[rbx+C0]
        g_hooks[3].site = validator;
        g_hooks[3].span = 7; // mov ecx,[r9+C0]

        BYTE original[kHookCount][7] = {};
        BYTE *pages[kHookCount] = {};
        for (SIZE_T i = 0; i < kHookCount; ++i)
            if (!DetourRead(g_hooks[i].site, original[i], g_hooks[i].span))
                return false;
        // Recheck the bytes we will actually replay, not only their earlier AOB.
        if (memcmp(original[0], limit, 5) || memcmp(original[1], panelEntry, 6) ||
            memcmp(original[2], filterPattern, 6) || memcmp(original[3], validatorPattern, 7))
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }

        bool ok = true;
        for (SIZE_T i = 0; i < kHookCount && ok; ++i)
        {
            pages[i] = static_cast<BYTE *>(Memory::AllocateNear(g_hooks[i].site));
            ok = pages[i] != nullptr;
        }
        if (ok)
        {
            auto *gate = reinterpret_cast<volatile LONG *>(pages[0] + kGateOffset);
            *gate = 0;
            const uintptr_t gateAddress = reinterpret_cast<uintptr_t>(pages[0] + kGateOffset);
            const BYTE countEnabled[] = {0xBA, 0x05, 0, 0, 0, 0xB8, 0x05, 0, 0, 0};
            BYTE filterEnabled[] = {0xBB, 0, 0, 0, 0}; // mov ebx,Any
            BYTE validatorEnabled[] = {0x8B, 0xDA, 0x41, 0xBB, 0, 0, 0, 0};
            // The validator bypass must preserve the displaced classification
            // region's mov ebx,edx (core item ID) before setting R11D=Any.
            memcpy(filterEnabled + 1, &kAnyType, sizeof(kAnyType));
            memcpy(validatorEnabled + 4, &kAnyType, sizeof(kAnyType));
            ok = BuildStub(pages[0], gateAddress, g_hooks[0], original[0],
                           countEnabled, sizeof(countEnabled), g_hooks[0].site + 5) &&
                 BuildStub(pages[1], gateAddress, g_hooks[1], original[1],
                           original[1], 6, panelTarget) &&
                 BuildStub(pages[2], gateAddress, g_hooks[2], original[2],
                           filterEnabled, sizeof(filterEnabled), filter + 0x41) &&
                 BuildStub(pages[3], gateAddress, g_hooks[3], original[3],
                           validatorEnabled, sizeof(validatorEnabled), validator + 0x47);
            if (ok)
            {
                for (SIZE_T i = 0; i < kHookCount; ++i)
                    g_hooks[i].code = pages[i];
                g_gate = gate; // Publish only after every stub is complete.
                return true;
            }
        }
        const DWORD error = GetLastError();
        for (BYTE *page: pages)
            if (page)
                Memory::FreeNear(page); // Never published, so no late users exist.
        SetLastError(error);
        return false;
    }

    bool DisableAll()
    {
        DWORD firstError = ERROR_SUCCESS;
        for (SIZE_T i = kHookCount; i > 0; --i)
        {
            if (!RetainedDetourDisable(&g_hooks[i - 1].detour) && firstError == ERROR_SUCCESS)
                firstError = GetLastError();
        }
        SetLastError(firstError);
        return firstError == ERROR_SUCCESS;
    }
} // namespace

bool UnlockCoreSlot::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = Prepare();
    if (g_gate)
        InterlockedExchange(g_gate, 0);
    for (SIZE_T i = 0; i < kHookCount && ok; ++i)
    {
        Hook &hook = g_hooks[i];
        ok = RetainedDetourEnable(&hook.detour, hook.site, hook.code, hook.span) != FALSE;
    }
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    if (ok)
    {
        // One shared gate prevents a half-enabled count/display/filter/validator.
        InterlockedExchange(g_gate, 1);
    } else if (!DisableAll())
    {
        error = GetLastError(); // Surface a failed rollback; all gates remain off.
    }
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool UnlockCoreSlot::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    if (g_gate)
        InterlockedExchange(g_gate, 0); // Late entries now replay native MOVs.
    const bool ok = DisableAll();
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    // Published code/gate/trampolines stay retained, including delayed entrants.
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

void UnlockCoreSlot::Install()
{
    TryInstall();
}

void UnlockCoreSlot::Uninstall()
{
    TryUninstall();
}
