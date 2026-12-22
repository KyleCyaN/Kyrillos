#include "UnlimitedArmor.h"

#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"

#include <Windows.h>
#include <stdint.h>
#include <string.h>

namespace
{
    constexpr SIZE_T kHookCount = 6;
    constexpr SIZE_T kGateOffset = 0x800;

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

    // IDA evidence (WindowsEntryPoint.Windows_W10.exe,
    // SHA256 edd31292b0a6631c011342d653b0100d36efa793d83922ccc2d72e3316e6b015):
    // 0) sub_7FF6105F8620 (armor pieces list, Armory+0x18 stride 0xB0, +0x58 mask, +0x54 slot):
    //    detour at 0x7FF6105F877A (span 5: cmp r14d,edx; jnz +9). Accepts all pieces with
    //    classMask != 0 and jumps to +0x15 (0x7FF6105F878F) so body-part slot check still runs.
    //    When called from sub_7FF6105F9010 (default piece lookup, return address 0x7FF6105F912A
    //    at [rsp+0x68]), falls back to native path so each class keeps its true default piece.
    // 1) sub_7FF6105F8920 (armor sets list, Armory+0x30 stride 0xD0, +0x50 mask):
    //    detour at 0x7FF6105F8A7A (span 5: cmp r15d,edx; jnz +9). Accepts all sets with
    //    classMask != 0, skipping synthetic per-class Custom Armor entries (+0x50 == 0).
    // 2) sub_7FF6105F8B20 (armor camos/suits list, Armory+0x00 stride 0xB0, +0x70 class vec):
    //    detour at 0x7FF6105F8C43 (span 5: mov eax,[rbx]; cmp eax,r15d), after empty-vec check.
    // 3) sub_7FF6105F7AA0 (headgear/masks class check, Armory+0x250 stride 0x98, +0x38 hash):
    //    detour at 0x7FF6105F7B26 (span 5: mov eax,[rdi+38h]; cmp ebx,edx). Browse callers keep
    //    native accept; serializer callers (sub_7FF6101134F0 validator tail-call) replay native
    //    so cross-class headgear in the main slot is rejected while the override slot is preserved.
    // 4) sub_7FF6101134F0 loadout serializer, armor-piece normalize branch at 0x7FF610114ED7:
    //    detour (span 8: mov r8d,[r12+rbx-98h]). When the main slot is cross-class, copy the
    //    original item id (r14d) into the override slot ([rbx+14h]) before the native path swaps
    //    the main slot to the class default. Main stays legal, override carries the cross-class look.
    // 5) sub_7FF6101134F0 serializer, override zeroing at 0x7FF610114F24:
    //    detour (span 5: xor eax,eax; mov [rbx+14h],eax). Enabled skips the zeroing so the
    //    override slot keeps the cross-class id after native validation rejects it.

    // Exact local code windows without relocations; a changed build fails closed.
    static constexpr BYTE kPiecesPattern[] = {
        0x49, 0x8B, 0x7D, 0x18,                   // mov rdi, [r13+18h]
        0x44, 0x3B, 0xF2,                         // cmp r14d, edx          <-- site (+4)
        0x75, 0x09,                               // jnz short +9
        0x44, 0x3B, 0x7C, 0x3E, 0x58,             // cmp r15d, [rsi+rdi+58h]
        0x75, 0x43,                               // jnz short +43h
        0xEB, 0x07,                               // jmp short +7
        0x44, 0x85, 0x7C, 0x3E, 0x58,             // test [rsi+rdi+58h], r15d
        0x74, 0x3A,                               // jz short +3Ah
        0x44, 0x3B, 0x64, 0x3E, 0x54,             // cmp r12d, [rsi+rdi+54h]
        0x75, 0x33,                               // jnz short +33h
    };

    // sub_7FF6105F9010 call site to sub_7FF6105F8620 (unique at 0x7FF6105F910B).
    // Return address is anchor + 0x1F (0x7FF6105F912A).
    static constexpr BYTE kDefaultPieceCallerPattern[] = {
        0x45, 0x8B, 0xC8,                         // mov r9d, r8d
        0x0F, 0x57, 0xC0,                         // xorps xmm0, xmm0
        0x44, 0x8B, 0xC2,                         // mov r8d, edx
        0x33, 0xC0,                               // xor eax, eax
        0x48, 0x8D, 0x54, 0x24, 0x20,             // lea rdx, [rsp+20h]
        0x48, 0x89, 0x44, 0x24, 0x30,             // mov [rsp+30h], rax
        0x0F, 0x11, 0x44, 0x24, 0x20,             // movups [rsp+20h], xmm0
        0xE8, 0x00, 0x00, 0x00, 0x00,             // call sub_7FF6105F8620
        0x48, 0x8B, 0x54, 0x24, 0x28,             // mov rdx, [rsp+28h]
        0x4C, 0x8B, 0x44, 0x24, 0x20,             // mov r8, [rsp+20h]
        0x49, 0x2B, 0xD0,                         // sub rdx, r8
        0x48, 0xC1, 0xFA, 0x03,                   // sar rdx, 3
        0x83, 0xEA, 0x01,                         // sub edx, 1
        0x78, 0x15,                               // js short +15h
        0x48, 0x63, 0xCA,                         // movsxd rcx, edx
        0x49, 0x8B, 0x04, 0xC8,                   // mov rax, [r8+rcx*8]
        0x80, 0x78, 0x41, 0x00,                   // cmp byte ptr [rax+41h], 0
    };
    static constexpr char kDefaultPieceCallerMask[] =
            "***" "***" "***" "**"
            "*****" "*****" "*****"
            "*????"
            "*****" "*****" "***" "****"
            "***" "**" "***" "****" "****";
    static_assert(sizeof(kDefaultPieceCallerPattern) == sizeof(kDefaultPieceCallerMask) - 1,
                  "AOB/mask length mismatch");
    static_assert(sizeof(kDefaultPieceCallerPattern) == 0x40, "Default caller pattern size changed");

    static constexpr BYTE kSetsPattern[] = {
        0x49, 0x8B, 0x7D, 0x30,                   // mov rdi, [r13+30h]
        0x44, 0x3B, 0xFA,                         // cmp r15d, edx          <-- site (+4)
        0x75, 0x09,                               // jnz short +9
        0x44, 0x39, 0x74, 0x2F, 0x50,             // cmp [rdi+rbp+50h], r14d
        0x75, 0x3F,                               // jnz short +3Fh
        0xEB, 0x07,                               // jmp short +7
        0x44, 0x85, 0x74, 0x2F, 0x50,             // test [rdi+rbp+50h], r14d
        0x74, 0x36,                               // jz short +36h
        0x48, 0x69, 0xC6, 0xD0, 0x00, 0x00, 0x00, // imul rax, rsi, 0D0h
    };

    static constexpr BYTE kCamosPattern[] = {
        0x48, 0x8B, 0x59, 0x70,                   // mov rbx, [rcx+70h]
        0x48, 0x8B, 0x69, 0x78,                   // mov rbp, [rcx+78h]
        0x48, 0x2B, 0xEB,                         // sub rbp, rbx
        0x48, 0xC1, 0xFD, 0x02,                   // sar rbp, 2
        0x48, 0x85, 0xED,                         // test rbp, rbp
        0x0F, 0x84, 0xDA, 0x00, 0x00, 0x00,       // jz +0DAh
        0x8B, 0x03,                               // mov eax, [rbx]         <-- site (+0x18)
        0x41, 0x3B, 0xC7,                         // cmp eax, r15d
        0x0F, 0x84, 0x81, 0x00, 0x00, 0x00,       // jz +81h (accept)
        0x41, 0x3B, 0xC4,                         // cmp eax, r12d
        0x75, 0x68,                               // jnz short +68h
        0xC7, 0x44, 0x24, 0x40, 0xA9, 0x57, 0xAB, 0xBD, // mov dword ptr [rsp+40h], 0BDAB57A9h
    };

    static constexpr BYTE kHeadgearPattern[] = {
        0x8B, 0x47, 0x38,                         // mov eax, [rdi+38h]     <-- site (+0)
        0x3B, 0xDA,                               // cmp ebx, edx
        0x75, 0x10,                               // jnz short +10h
        0x3B, 0xC3,                               // cmp eax, ebx
        0x0F, 0x94, 0xC0,                         // setz al
        0x48, 0x8B, 0x5C, 0x24, 0x40,             // mov rbx, [rsp+40h]
        0x48, 0x83, 0xC4, 0x30,                   // add rsp, 30h
        0x5F,                                     // pop rdi
        0xC3,                                     // retn
        0x85, 0xC0,                               // test eax, eax
        0x74, 0x11,                               // jz short +11h
        0x3B, 0xC3,                               // cmp eax, ebx
        0x74, 0x0D,                               // jz short +0Dh
        0x32, 0xC0,                               // xor al, al
        0x48, 0x8B, 0x5C, 0x24, 0x40,             // mov rbx, [rsp+40h]
        0x48, 0x83, 0xC4, 0x30,                   // add rsp, 30h
        0x5F,                                     // pop rdi
        0xC3,                                     // retn
        0x48, 0x8B, 0x5C, 0x24, 0x40,             // mov rbx, [rsp+40h]     <-- accept (+0x2C)
        0xB0, 0x01,                               // mov al, 1
        0x48, 0x83, 0xC4, 0x30,                   // add rsp, 30h
        0x5F,                                     // pop rdi
        0xC3,                                     // retn
    };

    // sub_7FF6101134F0 normalize branch for a cross-class main slot.
    // mov r8d,[r12+rbx-98h] reads the class default; the following call resolves it.
    static constexpr BYTE kCopyPattern[] = {
        0x45, 0x8B, 0x84, 0x1C, 0x68, 0xFF, 0xFF, 0xFF, // mov r8d, [r12+rbx-98h]  <-- site (+0)
        0x41, 0x8B, 0xD5,                               // mov edx, r13d
        0x49, 0x8B, 0xCF,                               // mov rcx, r15
        0xE8, 0x00, 0x00, 0x00, 0x00,                   // call sub_7FF6105F9010
    };
    static constexpr char kCopyMask[] = "********" "***" "***" "*????";
    static_assert(sizeof(kCopyPattern) == sizeof(kCopyMask) - 1, "AOB/mask length mismatch");

    // sub_7FF6101134F0 override zeroing after native validation rejects a cross-class override.
    static constexpr BYTE kNoZeroPattern[] = {
        0x84, 0xC0,                         // test al, al
        0x75, 0x05,                         // jnz short +5
        0x33, 0xC0,                         // xor eax, eax            <-- site (+4)
        0x89, 0x43, 0x14,                   // mov [rbx+14h], eax
        0xFF, 0xC7,                         // inc edi
    };

    static_assert(sizeof(kPiecesPattern) == 0x20 && sizeof(kSetsPattern) == 0x20 &&
                  sizeof(kCamosPattern) == 0x30 && sizeof(kHeadgearPattern) == 0x39,
                  "Armor pattern sizes changed");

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

    bool EmitJccNear(BYTE *at, BYTE cc, uintptr_t target)
    {
        int32_t relative = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(at) + 6, target, relative))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        at[0] = 0x0F;
        at[1] = cc;
        memcpy(at + 2, &relative, sizeof(relative));
        return true;
    }

    bool EmitLeaRaxRip(BYTE *at, uintptr_t target)
    {
        int32_t relative = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(at) + 7, target, relative))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        at[0] = 0x48; // lea rax, [rip+disp32]
        at[1] = 0x8D;
        at[2] = 0x05;
        memcpy(at + 3, &relative, sizeof(relative));
        return true;
    }

    bool EmitGatePrefix(BYTE *page, uintptr_t gate, SIZE_T &cursor, SIZE_T &jePatchPos)
    {
        int32_t gateRelative = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(page) + 7, gate, gateRelative))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        static constexpr BYTE prefix[] = {0x83, 0x3D, 0, 0, 0, 0, 0, 0x74, 0};
        memcpy(page, prefix, sizeof(prefix)); // cmp dword ptr [rip+gate], 0; je short disabled
        memcpy(page + 2, &gateRelative, sizeof(gateRelative));
        jePatchPos = 8;
        cursor = sizeof(prefix);
        return true;
    }

    bool PatchShortJump(BYTE *page, SIZE_T dispPos, SIZE_T targetOffset)
    {
        if (targetOffset <= dispPos + 1 || targetOffset - (dispPos + 1) > 127)
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        page[dispPos] = static_cast<BYTE>(targetOffset - (dispPos + 1));
        return true;
    }

    // Hook 0: sub_7FF6105F8620 (armor pieces list).
    // Checks gate, skips bypass when called by sub_7FF6105F9010 (default lookup),
    // otherwise accepts every armor piece with classMask != 0 and enters native slot check.
    bool BuildPiecesStub(BYTE *page, uintptr_t gate, uintptr_t site, uintptr_t defaultReturnAddr)
    {
        SIZE_T cursor = 0;
        SIZE_T jeGatePos = 0;
        if (!EmitGatePrefix(page, gate, cursor, jeGatePos))
            return false;

        // lea rax, [rip + defaultReturnAddr]; rax is dead on all paths from site.
        if (!EmitLeaRaxRip(page + cursor, defaultReturnAddr))
            return false;
        cursor += 7;

        // cmp qword ptr [rsp+68h], rax; je short disabled
        static constexpr BYTE cmpRet[] = {0x48, 0x39, 0x44, 0x24, 0x68, 0x74, 0x00};
        memcpy(page + cursor, cmpRet, sizeof(cmpRet));
        const SIZE_T jeRetPos = cursor + 6;
        cursor += sizeof(cmpRet);

        // cmp dword ptr [rsi+rdi+58h], 0; jz near skipTarget; jmp acceptTarget
        static constexpr BYTE cmpMask[] = {0x83, 0x7C, 0x3E, 0x58, 0x00};
        memcpy(page + cursor, cmpMask, sizeof(cmpMask));
        cursor += sizeof(cmpMask);
        if (!EmitJccNear(page + cursor, 0x84, site + 0x4F))
            return false;
        cursor += 6;
        if (!EmitJump(page + cursor, site + 0x15))
            return false;
        cursor += 5;

        // Disabled / default-lookup path: replay cmp r14d, edx; jnz near +0x0E; jmp +5
        const SIZE_T disabledOff = cursor;
        if (!PatchShortJump(page, jeGatePos, disabledOff) || !PatchShortJump(page, jeRetPos, disabledOff))
            return false;
        static constexpr BYTE origCmp[] = {0x44, 0x3B, 0xF2};
        memcpy(page + cursor, origCmp, sizeof(origCmp));
        cursor += sizeof(origCmp);
        if (!EmitJccNear(page + cursor, 0x85, site + 0x0E))
            return false;
        cursor += 6;
        return EmitJump(page + cursor, site + 5);
    }

    // Hook 1: sub_7FF6105F8920 (armor sets list).
    // Accepts every real equipment set (classMask != 0), excluding synthetic Custom Armor (+0x50 == 0).
    bool BuildSetsStub(BYTE *page, uintptr_t gate, uintptr_t site)
    {
        SIZE_T cursor = 0;
        SIZE_T jeGatePos = 0;
        if (!EmitGatePrefix(page, gate, cursor, jeGatePos))
            return false;

        // cmp dword ptr [rdi+rbp+50h], 0; jz near skipTarget; jmp acceptTarget
        static constexpr BYTE cmpMask[] = {0x83, 0x7C, 0x2F, 0x50, 0x00};
        memcpy(page + cursor, cmpMask, sizeof(cmpMask));
        cursor += sizeof(cmpMask);
        if (!EmitJccNear(page + cursor, 0x84, site + 0x4B))
            return false;
        cursor += 6;
        if (!EmitJump(page + cursor, site + 0x15))
            return false;
        cursor += 5;

        // Disabled path: replay cmp r15d, edx; jnz near +0x0E; jmp +5
        const SIZE_T disabledOff = cursor;
        if (!PatchShortJump(page, jeGatePos, disabledOff))
            return false;
        static constexpr BYTE origCmp[] = {0x44, 0x3B, 0xFA};
        memcpy(page + cursor, origCmp, sizeof(origCmp));
        cursor += sizeof(origCmp);
        if (!EmitJccNear(page + cursor, 0x85, site + 0x0E))
            return false;
        cursor += 6;
        return EmitJump(page + cursor, site + 5);
    }

    // Hook 2 (camos): jump directly to native accept when enabled,
    // otherwise replay the 5 displaced non-PC-relative bytes and resume at site + 5.
    bool BuildDirectAcceptStub(BYTE *page, uintptr_t gate, uintptr_t site,
                               const BYTE *original, SIZE_T span, uintptr_t acceptTarget)
    {
        if (span > 8)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return false;
        }
        SIZE_T cursor = 0;
        SIZE_T jeGatePos = 0;
        if (!EmitGatePrefix(page, gate, cursor, jeGatePos))
            return false;
        if (!EmitJump(page + cursor, acceptTarget))
            return false;
        cursor += 5;
        if (!PatchShortJump(page, jeGatePos, cursor))
            return false;
        memcpy(page + cursor, original, span);
        cursor += span;
        return EmitJump(page + cursor, site + span);
    }

    // Hook 3: sub_7FF6105F7AA0 (headgear class check), return-address aware.
    // Browse callers (return address outside sub_7FF6101134F0) jump to native accept.
    // Serializer callers (the three sub_7FF6105F8F00 tail-call return sites) replay native,
    // so the main slot is rejected (defaulted) while the override slot survives via Hook 5.
    // Return address lives at [rsp+0x38]: prologue is `mov [rsp+8],rbx; push rdi; sub rsp,30h`.
    bool BuildHeadgearStub(BYTE *page, uintptr_t gate, uintptr_t site, const BYTE *original,
                           uintptr_t retA, uintptr_t retB, uintptr_t retC, uintptr_t acceptTarget)
    {
        SIZE_T cursor = 0;
        SIZE_T jeGatePos = 0;
        if (!EmitGatePrefix(page, gate, cursor, jeGatePos))
            return false;

        const uintptr_t rets[3] = {retA, retB, retC};
        SIZE_T jePos[3] = {};
        static constexpr BYTE cmpRsp[] = {0x48, 0x39, 0x44, 0x24, 0x38}; // cmp [rsp+38h], rax
        for (SIZE_T i = 0; i < 3; ++i)
        {
            if (!EmitLeaRaxRip(page + cursor, rets[i]))
                return false;
            cursor += 7;
            memcpy(page + cursor, cmpRsp, sizeof(cmpRsp));
            cursor += sizeof(cmpRsp);
            page[cursor] = 0x74; // je short replay
            jePos[i] = cursor + 1;
            cursor += 2;
        }

        // Browse -> native accept.
        if (!EmitJump(page + cursor, acceptTarget))
            return false;
        cursor += 5;

        // Replay label (gate-off and serializer paths share native replay).
        const SIZE_T replayOff = cursor;
        if (!PatchShortJump(page, jeGatePos, replayOff))
            return false;
        for (SIZE_T i = 0; i < 3; ++i)
            if (!PatchShortJump(page, jePos[i], replayOff))
                return false;
        memcpy(page + cursor, original, 5);
        cursor += 5;
        return EmitJump(page + cursor, site + 5);
    }

    // Hook 4: sub_7FF6101134F0 normalize branch. Copies the cross-class main id (r14d)
    // into the override slot ([rbx+14h]) before native default replacement; replays the 8-byte MOV.
    bool BuildCopyStub(BYTE *page, uintptr_t gate, uintptr_t site, const BYTE *original)
    {
        SIZE_T cursor = 0;
        SIZE_T jeGatePos = 0;
        if (!EmitGatePrefix(page, gate, cursor, jeGatePos))
            return false;

        // mov [rbx+14h], r14d  (cross-class main -> override)
        static constexpr BYTE copy[] = {0x44, 0x89, 0x73, 0x14};
        memcpy(page + cursor, copy, sizeof(copy));
        cursor += sizeof(copy);

        // replay displaced 8-byte MOV
        memcpy(page + cursor, original, 8);
        cursor += 8;
        if (!EmitJump(page + cursor, site + 8))
            return false;
        cursor += 5;

        const SIZE_T disabledOff = cursor;
        if (!PatchShortJump(page, jeGatePos, disabledOff))
            return false;
        memcpy(page + cursor, original, 8);
        cursor += 8;
        return EmitJump(page + cursor, site + 8);
    }

    // Hook 5: sub_7FF6101134F0 override zeroing. Enabled skips `xor eax,eax; mov [rbx+14h],eax`.
    bool BuildNoZeroStub(BYTE *page, uintptr_t gate, uintptr_t site, const BYTE *original)
    {
        SIZE_T cursor = 0;
        SIZE_T jeGatePos = 0;
        if (!EmitGatePrefix(page, gate, cursor, jeGatePos))
            return false;
        if (!EmitJump(page + cursor, site + 5))
            return false;
        cursor += 5;
        const SIZE_T disabledOff = cursor;
        if (!PatchShortJump(page, jeGatePos, disabledOff))
            return false;
        memcpy(page + cursor, original, 5);
        cursor += 5;
        return EmitJump(page + cursor, site + 5);
    }

    bool Prepare()
    {
        if (g_gate)
            return true;

        const uintptr_t piecesAnchor = FindExact(kPiecesPattern);
        const uintptr_t defaultCaller = Memory::FindUniquePattern(
                GAME_MODULE, kDefaultPieceCallerPattern, kDefaultPieceCallerMask);
        const uintptr_t setsAnchor = FindExact(kSetsPattern);
        const uintptr_t camosAnchor = FindExact(kCamosPattern);
        const uintptr_t headgearAnchor = FindExact(kHeadgearPattern);
        const uintptr_t copyAnchor = Memory::FindUniquePattern(GAME_MODULE, kCopyPattern, kCopyMask);
        const uintptr_t noZeroAnchor = FindExact(kNoZeroPattern);
        if (!piecesAnchor || !defaultCaller || !setsAnchor || !camosAnchor ||
            !headgearAnchor || !copyAnchor || !noZeroAnchor)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }

        // Verify sub_7FF6105F9010 actually calls the function containing piecesAnchor.
        BYTE callInsn[5] = {};
        if (!DetourRead(defaultCaller + 0x1A, callInsn, sizeof(callInsn)))
            return false;
        int32_t callRel = 0;
        memcpy(&callRel, callInsn + 1, sizeof(callRel));
        const uintptr_t defaultReturnAddr = defaultCaller + 0x1F;
        const uintptr_t callTarget = defaultReturnAddr + static_cast<intptr_t>(callRel);
        if (callInsn[0] != 0xE8 || callTarget >= piecesAnchor || piecesAnchor - callTarget > 0x300)
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }

        g_hooks[0].site = piecesAnchor + 4;
        g_hooks[0].span = 5;
        g_hooks[1].site = setsAnchor + 4;
        g_hooks[1].span = 5;
        g_hooks[2].site = camosAnchor + 0x18;
        g_hooks[2].span = 5;
        g_hooks[3].site = headgearAnchor;
        g_hooks[3].span = 5;
        g_hooks[4].site = copyAnchor;
        g_hooks[4].span = 8;
        g_hooks[5].site = noZeroAnchor + 4;
        g_hooks[5].span = 5;

        BYTE original[kHookCount][8] = {};
        for (SIZE_T i = 0; i < kHookCount; ++i)
        {
            if (!DetourRead(g_hooks[i].site, original[i], g_hooks[i].span))
                return false;
        }
        // Recheck the exact displaced bytes before publishing any code.
        if (memcmp(original[0], kPiecesPattern + 4, 5) != 0 ||
            memcmp(original[1], kSetsPattern + 4, 5) != 0 ||
            memcmp(original[2], kCamosPattern + 0x18, 5) != 0 ||
            memcmp(original[3], kHeadgearPattern, 5) != 0 ||
            memcmp(original[4], kCopyPattern, 8) != 0 ||
            memcmp(original[5], kNoZeroPattern + 4, 5) != 0)
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }

        BYTE *pages[kHookCount] = {};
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

            // Serializer return sites of the three sub_7FF6105F8F00 calls.
            // retA = 0x114ED3 (field A), retB = 0x114F08 (field B), retC = 0x114F20 (field C).
            const uintptr_t retA = copyAnchor - 4;        // field A call returns here
            const uintptr_t retB = noZeroAnchor - 0x18;   // field B call returns here
            const uintptr_t retC = noZeroAnchor;          // field C call returns here

            ok = BuildPiecesStub(pages[0], gateAddress, g_hooks[0].site, defaultReturnAddr) &&
                 BuildSetsStub(pages[1], gateAddress, g_hooks[1].site) &&
                 BuildDirectAcceptStub(pages[2], gateAddress, g_hooks[2].site, original[2], 5,
                                       g_hooks[2].site + 0x8C) &&
                 BuildHeadgearStub(pages[3], gateAddress, g_hooks[3].site, original[3],
                                   retA, retB, retC, g_hooks[3].site + 0x2C) &&
                 BuildCopyStub(pages[4], gateAddress, g_hooks[4].site, original[4]) &&
                 BuildNoZeroStub(pages[5], gateAddress, g_hooks[5].site, original[5]);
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
        {
            if (page)
                Memory::FreeNear(page); // Never published, so no late users exist.
        }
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

bool UnlimitedArmor::TryInstall()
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
        // One shared gate switches all six armor consumers atomically.
        InterlockedExchange(g_gate, 1);
    } else if (!DisableAll())
    {
        error = GetLastError(); // Surface a failed rollback; gate stays off.
    }
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool UnlimitedArmor::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    if (g_gate)
        InterlockedExchange(g_gate, 0); // Late entries now replay native paths.
    const bool ok = DisableAll();
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    // Published code/gate/trampolines stay retained for delayed entrants.
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

void UnlimitedArmor::Install()
{
    TryInstall();
}

void UnlimitedArmor::Uninstall()
{
    TryUninstall();
}
