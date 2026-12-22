#pragma once
#include "MultiplayerMatchState.h"
#include "../../features.h"
#include "../../memory.h"

namespace MultiplayerMatch
{
    // Inline process-wide storage: no per-TU split, no manual-map TLS guards.
    inline PVOID volatile gameSlot = nullptr;
    inline volatile LONG resolveBusy = 0;
    inline volatile LONG64 lastResolve = 0;

    inline uintptr_t CachedGameSlot()
    {
        return reinterpret_cast<uintptr_t>(
            InterlockedCompareExchangePointer(&gameSlot, nullptr, nullptr));
    }

    inline void Prime()
    {
        if (CachedGameSlot() || InterlockedCompareExchange(&resolveBusy, 1, 0)) return;
        const ULONGLONG now = GetTickCount64();
        const auto previous = static_cast<ULONGLONG>(InterlockedCompareExchange64(&lastResolve, 0, 0));
        if (!previous || now < previous || now - previous >= 5000)
        {
            InterlockedExchange64(&lastResolve, static_cast<LONG64>(now));
            // Unique IDA match at RVA0x923F0 (lazy game singleton getter).
            // Only resolve its RIP-relative pointer slot; never call the allocator/getter.
            static constexpr BYTE pattern[] = {
                0x40, 0x53, // push rbx
                0x48, 0x83, 0xEC, 0x00, // sub rsp, 20h
                0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:qword_7FF611C53040
                0x48, 0x85, 0xC0, // test rax, rax
                0x75, 0x00, // jnz short loc_7FF60FFE2452
                0xB9, 0x00, 0x00, 0x00, 0x00, // mov ecx, 0D90h; Size
                0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp_malloc
                0x48, 0x8B, 0xD8, // mov rbx, rax
                0x48, 0x85, 0xC0, // test rax, rax
                0x74, 0x00, // jz short loc_7FF60FFE2425
                0x33, 0xD2, // xor edx, edx; Val
                0x41, 0xB8, 0x00, 0x00, 0x00, 0x00, // mov r8d, 0D90h; Size
                0x48, 0x8B, 0xC8, // mov rcx, rax; void *
                0xE8, 0x00, 0x00, 0x00, 0x00, // call memset
                0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+28h+arg_0], rbx
                0x48, 0x85, 0xDB, // test rbx, rbx
                0x74, 0x00, // jz short loc_7FF60FFE2449
                0x33, 0xD2, // xor edx, edx; Val
                0x41, 0xB8, 0x00, 0x00, 0x00, 0x00, // mov r8d, 0D90h; Size
                0x48, 0x8B, 0xCB, // mov rcx, rbx; void *
                0xE8, 0x00, 0x00, 0x00, 0x00, // call memset
                0x48, 0x8B, 0xCB, // mov rcx, rbx
                0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF60FFE0CB0
                0xEB, 0x00, // jmp short loc_7FF60FFE244B
                0x33, 0xC0, // xor eax, eax
                0x48, 0x89, 0x05, 0x00, 0x00, 0x00, 0x00, // mov cs:qword_7FF611C53040, rax
                0x48, 0x83, 0xC4, 0x00, // add rsp, 20h
                0x5B, // pop rbx
                0xC3, // retn
                0xCC, // align 20h
                0xCC, // align 20h
                0xCC, // align 20h
                0xCC, // align 20h
                0xCC, // align 20h
                0xCC, // align 20h
                0xCC, // align 20h
                0xCC, // align 20h
                0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_0], rbx
                0x57, // push rdi
            };
            static constexpr char mask[] =
                    "**" // push rbx
                    "***?" // sub rsp, 20h
                    "***????" // mov rax, cs:qword_7FF611C53040
                    "***" // test rax, rax
                    "*?" // jnz short loc_7FF60FFE2452
                    "*????" // mov ecx, 0D90h; Size
                    "**????" // call cs:__imp_malloc
                    "***" // mov rbx, rax
                    "***" // test rax, rax
                    "*?" // jz short loc_7FF60FFE2425
                    "**" // xor edx, edx; Val
                    "**????" // mov r8d, 0D90h; Size
                    "***" // mov rcx, rax; void *
                    "*????" // call memset
                    "****?" // mov [rsp+28h+arg_0], rbx
                    "***" // test rbx, rbx
                    "*?" // jz short loc_7FF60FFE2449
                    "**" // xor edx, edx; Val
                    "**????" // mov r8d, 0D90h; Size
                    "***" // mov rcx, rbx; void *
                    "*????" // call memset
                    "***" // mov rcx, rbx
                    "*????" // call sub_7FF60FFE0CB0
                    "*?" // jmp short loc_7FF60FFE244B
                    "**" // xor eax, eax
                    "***????" // mov cs:qword_7FF611C53040, rax
                    "***?" // add rsp, 20h
                    "*" // pop rbx
                    "*" // retn
                    "*" // align 20h
                    "*" // align 20h
                    "*" // align 20h
                    "*" // align 20h
                    "*" // align 20h
                    "*" // align 20h
                    "*" // align 20h
                    "*" // align 20h
                    "****?" // mov [rsp+arg_0], rbx
                    "*"; // push rdi
            static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");
            static_assert(sizeof(pattern) == sizeof(mask) - 1, "game singleton AOB");
            const uintptr_t match = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
            int32_t displacement = 0;
            if (match && Memory::ReadMemoryBlock(match + 9, &displacement, 4) == 4)
            {
                const uintptr_t slot = static_cast<uintptr_t>(
                    static_cast<int64_t>(match + 13) + displacement);
                InterlockedExchangePointer(&gameSlot, reinterpret_cast<void *>(slot));
            }
        }
        InterlockedExchange(&resolveBusy, 0);
    }

    inline MultiplayerMatchState::Snapshot Capture(bool allowResolve = false)
    {
        auto reader = [](uintptr_t address, void *out, size_t size)
        {
            return Memory::ReadMemoryBlock(address, out, size) == size;
        };
        const uintptr_t managerSlot = Memory::ResolveAddress(GAME_SESSION);
        auto result = MultiplayerMatchState::Capture(reader, managerSlot, CachedGameSlot());
        // Scanning stays on the render/control path, never the AutoTrigger game hook.
        if (allowResolve && result.multiplayer && !CachedGameSlot())
        {
            Prime();
            result = MultiplayerMatchState::Capture(reader, managerSlot, CachedGameSlot());
        }
        return result;
    }

    inline bool IsActive()
    {
        return Capture().active;
    }

    // Campaign-capable features keep their own local actor/target checks.
    // Unknown mode blocks both paths; multiplayer still needs the full active gate.
    inline bool AllowsCampaignOrActiveMatch(bool allowResolve = false)
    {
        const auto match = Capture(allowResolve);
        return match.modeKnown && (!match.multiplayer || match.active);
    }
} // namespace MultiplayerMatch
