#pragma once
#include "features/common/RetainedDetour.h"
#include "features/common/MultiplayerMatch.h"
#include <intrin.h>

// One process-wide visual gate shared by Revive and Respawn. Native command
// insertion, Update/timing and actor application ALWAYS execute unchanged.
namespace RespawnFade
{
    enum Client : unsigned { ReviveClient = 1, RespawnClient = 2 };

    struct Command
    {
        float seconds;
        int hold;
        uint32_t color;
        int operation;
    };

    static_assert(sizeof(Command) == 16, "native fade command ABI");

    struct Ticket
    {
        uintptr_t manager, session;
        ULONGLONG serial, at;
    };

    struct Sequence
    {
        uintptr_t effect, manager, session;
        unsigned clients;
        ULONGLONG serial[2], deadline;
        bool tail;
    };

    inline SRWLOCK lifecycleLock = SRWLOCK_INIT, stateLock = SRWLOCK_INIT;
    inline RetainedDetour renderDetour = {}, insertDetour = {};
    inline volatile LONG callbacks = 0;
    inline unsigned clients = 0;
    inline Ticket tickets[2] = {};
    inline Sequence sequence = {};
    inline ULONGLONG nextSerial = 0;
    inline uintptr_t renderAddress = 0, insertAddress = 0, effectSlot = 0;
    inline uintptr_t outReturn = 0, inReturn = 0;
    using RenderFn = __int64 (__fastcall *)(uintptr_t);
    using InsertFn = uintptr_t (__fastcall *)(uintptr_t, uintptr_t, const Command *);

    template<class T>
    inline bool Read(uintptr_t base, uintptr_t offset, T &value)
    {
        return base >= 0x10000 && base < 0x7FFFFFFFFFFFULL &&
               offset < 0x7FFFFFFFFFFFULL - base &&
               sizeof(T) <= 0x7FFFFFFFFFFFULL - base - offset &&
               Memory::ReadMemoryBlock(base + offset, &value, sizeof(T)) == sizeof(T);
    }

    inline uintptr_t FadeObject()
    {
        uintptr_t effects = 0, entries = 0, fade = 0;
        if (!Read(effectSlot, 0, effects) || !Read(effects, 0x28, entries) ||
            !Read(entries, 8, fade))
            return 0;
        return fade;
    }

    inline unsigned Index(Client client)
    {
        return client == ReviveClient ? 0 : 1;
    }

    inline bool TicketLive(const Ticket &ticket, ULONGLONG now)
    {
        return ticket.serial && now >= ticket.at && now - ticket.at <= 5000;
    }

    inline bool SameContext(const MultiplayerMatchState::Snapshot &match,
                            uintptr_t manager, uintptr_t session)
    {
        return match.active && match.manager == manager && match.session == session;
    }

    inline unsigned DurationMs(float seconds)
    {
        uint32_t bits = 0;
        CopyMemory(&bits, &seconds, sizeof(bits));
        if ((bits & 0x7F800000u) == 0x7F800000u) return 0;
        if (seconds <= 0.0f) return 1; // Native Update clamps to 0.001 seconds.
        if (seconds >= 25.0f) return 25000;
        return static_cast<unsigned>(seconds * 1000.0f) + 1;
    }

    inline ULONGLONG Arm(Client client)
    {
        const auto match = MultiplayerMatch::Capture();
        if (!match.active) return 0;
        AcquireSRWLockExclusive(&stateLock);
        ULONGLONG serial = 0;
        if (clients & client)
        {
            serial = ++nextSerial;
            if (!serial) serial = ++nextSerial;
            tickets[Index(client)] = {match.manager, match.session, serial, GetTickCount64()};
        }
        ReleaseSRWLockExclusive(&stateLock);
        return serial;
    }

    // token=0 cancels every outstanding request/sequence for this client only.
    inline void Cancel(Client client, ULONGLONG token = 0)
    {
        AcquireSRWLockExclusive(&stateLock);
        const unsigned i = Index(client);
        if (!token || tickets[i].serial == token) tickets[i] = {};
        if (!token || sequence.serial[i] == token)
        {
            sequence.clients &= ~static_cast<unsigned>(client);
            sequence.serial[i] = 0;
            if (!sequence.clients) sequence = {};
        }
        ReleaseSRWLockExclusive(&stateLock);
    }

    inline void ObserveCommand(uintptr_t effect, uintptr_t caller, const Command &cmd)
    {
        const auto match = MultiplayerMatch::Capture();
        const ULONGLONG now = GetTickCount64();
        const unsigned duration = DurationMs(cmd.seconds);
        AcquireSRWLockExclusive(&stateLock);
        if (caller == outReturn && cmd.operation == 1 && cmd.hold == 1 &&
            cmd.color == 0xFF000000u && duration)
        {
            sequence = {};
            for (unsigned i = 0; i < 2; ++i)
            {
                const unsigned bit = 1u << i;
                const Ticket ticket = tickets[i];
                if ((clients & bit) && TicketLive(ticket, now) &&
                    SameContext(match, ticket.manager, ticket.session))
                {
                    sequence.clients |= bit;
                    sequence.serial[i] = ticket.serial;
                    tickets[i] = {};
                }
            }
            if (sequence.clients)
            {
                sequence.effect = effect;
                sequence.manager = match.manager;
                sequence.session = match.session;
                // Independent of the movement hold/stamp. Keep covering the fade-in tail.
                sequence.deadline = now + 5000 + (duration < 12500 ? duration * 2 : 25000);
            }
        } else if (caller == inReturn && cmd.operation == 2 && cmd.hold == 0 &&
                   cmd.color == 0 && duration && sequence.effect == effect &&
                   now <= sequence.deadline &&
                   SameContext(match, sequence.manager, sequence.session))
        {
            sequence.tail = true;
            sequence.deadline = now + duration + 2000;
        } else
        {
            // Any menu/script/unknown command on THIS fade object ends our scope.
            // Generic list insertions on other objects never reach this function.
            sequence = {};
        }
        ReleaseSRWLockExclusive(&stateLock);
    }

    inline bool SkipRender(uintptr_t effect)
    {
        const auto match = MultiplayerMatch::Capture();
        const ULONGLONG now = GetTickCount64();
        AcquireSRWLockExclusive(&stateLock);
        bool skip = false;
        if (sequence.effect == effect && (sequence.clients & clients))
        {
            uintptr_t node = 0, count = 0, pending = 0;
            BYTE active = 0;
            int hold = 0;
            uint32_t color = 0;
            float elapsed = 0, duration = 0;
            if (now > sequence.deadline ||
                !SameContext(match, sequence.manager, sequence.session) ||
                !Read(effect, 8, active) || !active ||
                !Read(effect, 0x20, count) || !count ||
                !Read(effect, 0x30, pending) || !Read(effect, 0x38, node) ||
                !Read(node, 0x14, hold) || !Read(node, 0x18, color) ||
                !Read(node, 0x10, duration) || !Read(effect, 0x40, elapsed))
            {
                sequence = {};
            } else if (!pending)
            {
                const bool black = color == 0xFF000000u && hold == 1;
                const bool transparent = sequence.tail && color == 0 && hold == 0;
                skip = black || transparent;
                if (!skip || (transparent && elapsed >= duration)) sequence = {};
            }
        }
        ReleaseSRWLockExclusive(&stateLock);
        return skip;
    }

    inline __int64 __fastcall RenderHook(uintptr_t effect)
    {
        const DWORD entryError = GetLastError();
        InterlockedIncrement(&callbacks);
        __try
        {
            const bool skip = SkipRender(effect);
            SetLastError(entryError);
            if (skip) return 0;
            return reinterpret_cast<RenderFn>(renderDetour.trampoline)(effect);
        } __finally
        {
            InterlockedDecrement(&callbacks);
        }
    }

    inline uintptr_t __fastcall InsertHook(uintptr_t list, uintptr_t before,
                                           const Command *command)
    {
        const uintptr_t caller = reinterpret_cast<uintptr_t>(_ReturnAddress());
        const DWORD entryError = GetLastError();
        InterlockedIncrement(&callbacks);
        __try
        {
            const uintptr_t effect = FadeObject();
            Command copy = {};
            const bool observed = effect && list == effect + 0x28 &&
                                  Read(reinterpret_cast<uintptr_t>(command), 0, copy);
            // Call the native allocator/list insertion exactly once, unmodified.
            SetLastError(entryError);
            const uintptr_t result = reinterpret_cast<InsertFn>(insertDetour.trampoline)(
                list, before, command);
            const DWORD nativeError = GetLastError();
            if (result && observed) ObserveCommand(effect, caller, copy);
            SetLastError(nativeError);
            return result;
        } __finally
        {
            InterlockedDecrement(&callbacks);
        }
    }

    // Render: verified unique fuzzy match at RVA 0x220910. Hook span: one complete 5-byte MOV.
    inline constexpr BYTE kRenderPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_0], rbx
        0x48, 0x89, 0x6C, 0x24, 0x00, // mov [rsp+arg_8], rbp
        0x48, 0x89, 0x74, 0x24, 0x00, // mov [rsp+arg_10], rsi
        0x57, // push rdi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 60h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+68h+var_10], rax
        0x80, 0x79, 0x00, 0x00, // cmp byte ptr [rcx+8], 0
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF6101709F8
    };
    inline constexpr char kRenderMask[] =
            "****?" // mov [rsp+arg_0], rbx
            "****?" // mov [rsp+arg_8], rbp
            "****?" // mov [rsp+arg_10], rsi
            "*" // push rdi
            "***?" // sub rsp, 60h
            "***????" // mov rax, cs:__security_cookie
            "***" // xor rax, rsp
            "****?" // mov [rsp+68h+var_10], rax
            "**??" // cmp byte ptr [rcx+8], 0
            "**????"; // jz loc_7FF6101709F8
    static_assert(sizeof(kRenderPattern) == sizeof(kRenderMask) - 1, "AOB/mask length mismatch");

    // Insert: verified unique fuzzy match at RVA 0x27ce20. Hook span: one complete 5-byte MOV.
    inline constexpr BYTE kInsertPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_10], rbx
        0x48, 0x89, 0x74, 0x24, 0x00, // mov [rsp+arg_18], rsi
        0x57, // push rdi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 30h
        0x49, 0x8B, 0xF0, // mov rsi, r8
        0x48, 0x8B, 0xFA, // mov rdi, rdx
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov rax, 7FFFFFFFFFFFFFFh
        0x48, 0x39, 0x41, 0x00, // cmp [rcx+8], rax
        0x75, 0x00, // jnz short loc_7FF6101CCE56
        0x48, 0x8D, 0x0D, 0x00, 0x00, 0x00, 0x00, // lea rcx, aListTooLong
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp_?_Xlength_error@std@@YAXPEBD@Z
        0xCC, // int 3 // padding
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+38h+var_18], rbx
        0x48, 0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+38h+var_10], 0
        0xB9, 0x00, 0x00, 0x00, 0x00, // mov ecx, 20h
        0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF60FFA0FC0
        0x0F, 0x10, 0x06, // movups xmm0, xmmword ptr [rsi]
        0x0F, 0x11, 0x40, 0x00, // movups xmmword ptr [rax+10h], xmm0
        0x48, 0xFF, 0x43, 0x00, // inc qword ptr [rbx+8]
        0x48, 0x8B, 0x4F, 0x00, // mov rcx, [rdi+8]
        0x48, 0x89, 0x38, // mov [rax], rdi
    };
    inline constexpr char kInsertMask[] =
            "****?" // mov [rsp+arg_10], rbx
            "****?" // mov [rsp+arg_18], rsi
            "*" // push rdi
            "***?" // sub rsp, 30h
            "***" // mov rsi, r8
            "***" // mov rdi, rdx
            "***" // mov rbx, rcx
            "**????????" // mov rax, 7FFFFFFFFFFFFFFh
            "***?" // cmp [rcx+8], rax
            "*?" // jnz short loc_7FF6101CCE56
            "***????" // lea rcx, aListTooLong
            "**????" // call cs:__imp_?_Xlength_error@std@@YAXPEBD@Z
            "*" // int 3 // padding
            "****?" // mov [rsp+38h+var_18], rbx
            "****?????" // mov [rsp+38h+var_10], 0
            "*????" // mov ecx, 20h
            "*????" // call sub_7FF60FFA0FC0
            "***" // movups xmm0, xmmword ptr [rsi]
            "***?" // movups xmmword ptr [rax+10h], xmm0
            "***?" // inc qword ptr [rbx+8]
            "***?" // mov rcx, [rdi+8]
            "***"; // mov [rax], rdi
    static_assert(sizeof(kInsertPattern) == sizeof(kInsertMask) - 1, "AOB/mask length mismatch");

    // FadeOut: verified unique fuzzy match at RVA 0x416a9e. Call at +52; return at +57; remaining instructions disambiguate the site.
    inline constexpr BYTE kFadeOutPattern[] = {
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:qword_7FF611C47E78
        0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+48h+var_20], 1
        0xF3, 0x0F, 0x59, 0x05, 0x00, 0x00, 0x00, 0x00, // mulss xmm0, cs:dword_7FF6118D2D00
        0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+48h+var_18], 1
        0x48, 0x8B, 0x48, 0x00, // mov rcx, [rax+28h]
        0xF3, 0x0F, 0x11, 0x44, 0x24, 0x00, // movss [rsp+48h+var_24], xmm0
        0x48, 0x8B, 0x49, 0x00, // mov rcx, [rcx+8]
        0x48, 0x83, 0xC1, 0x00, // add rcx, 28h
        0x48, 0x8B, 0x11, // mov rdx, [rcx]
        0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF6101CCE20
        0x48, 0x8B, 0x5C, 0x24, 0x00, // mov rbx, [rsp+48h+arg_8]
        0x48, 0x8B, 0x74, 0x24, 0x00, // mov rsi, [rsp+48h+arg_10]
        0x48, 0x83, 0xC4, 0x00, // add rsp, 40h
        0x5F, // pop rdi
        0xC3, // retn
        0x4D, 0x85, 0xD2, // test r10, r10
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz loc_7FF610366A29
        0xE9, 0x00, 0x00, 0x00, 0x00, // jmp loc_7FF610366A20
    };
    inline constexpr char kFadeOutMask[] =
            "***????" // mov rax, cs:qword_7FF611C47E78
            "***?????" // mov [rsp+48h+var_20], 1
            "****????" // mulss xmm0, cs:dword_7FF6118D2D00
            "***?????" // mov [rsp+48h+var_18], 1
            "***?" // mov rcx, [rax+28h]
            "*****?" // movss [rsp+48h+var_24], xmm0
            "***?" // mov rcx, [rcx+8]
            "***?" // add rcx, 28h
            "***" // mov rdx, [rcx]
            "*????" // call sub_7FF6101CCE20
            "****?" // mov rbx, [rsp+48h+arg_8]
            "****?" // mov rsi, [rsp+48h+arg_10]
            "***?" // add rsp, 40h
            "*" // pop rdi
            "*" // retn
            "***" // test r10, r10
            "**????" // jnz loc_7FF610366A29
            "*????"; // jmp loc_7FF610366A20
    static_assert(sizeof(kFadeOutPattern) == sizeof(kFadeOutMask) - 1, "AOB/mask length mismatch");

    // FadeIn: verified unique fuzzy match at RVA 0x416bc1.
    inline constexpr BYTE kFadeInPattern[] = {
        0x66, 0x0F, 0x6E, 0x80, 0x00, 0x00, 0x00, 0x00, // movd xmm0, dword ptr [rax+128h]
        0x48, 0x8B, 0x42, 0x00, // mov rax, [rdx+28h]
        0x0F, 0x5B, 0xC0, // cvtdq2ps xmm0, xmm0
        0x48, 0x8B, 0x48, 0x00, // mov rcx, [rax+8]
        0x48, 0x83, 0xC1, 0x00, // add rcx, 28h
        0xF3, 0x0F, 0x59, 0x05, 0x00, 0x00, 0x00, 0x00, // mulss xmm0, cs:dword_7FF6118D2D00
        0x48, 0x8B, 0x11, // mov rdx, [rcx]
        0xF3, 0x0F, 0x11, 0x44, 0x24, 0x00, // movss [rsp+48h+var_20], xmm0
        0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF6101CCE20
    };
    inline constexpr char kFadeInMask[] =
            "****????" // movd xmm0, dword ptr [rax+128h]
            "***?" // mov rax, [rdx+28h]
            "***" // cvtdq2ps xmm0, xmm0
            "***?" // mov rcx, [rax+8]
            "***?" // add rcx, 28h
            "****????" // mulss xmm0, cs:dword_7FF6118D2D00
            "***" // mov rdx, [rcx]
            "*****?" // movss [rsp+48h+var_20], xmm0
            "*????"; // call sub_7FF6101CCE20
    static_assert(sizeof(kFadeInPattern) == sizeof(kFadeInMask) - 1, "AOB/mask length mismatch");

    inline uintptr_t Relative(uintptr_t instruction, unsigned displacement, unsigned size)
    {
        int32_t relative = 0;
        if (!Read(instruction, displacement, relative)) return 0;
        return static_cast<uintptr_t>(static_cast<int64_t>(instruction + size) + relative);
    }

    inline bool Resolve()
    {
        if (renderAddress && insertAddress && effectSlot && outReturn && inReturn) return true;
        const uintptr_t render = Memory::FindUniquePattern(GAME_MODULE, kRenderPattern, kRenderMask);
        const uintptr_t insert = Memory::FindUniquePattern(GAME_MODULE, kInsertPattern, kInsertMask);
        const uintptr_t out = Memory::FindUniquePattern(GAME_MODULE, kFadeOutPattern, kFadeOutMask);
        const uintptr_t in = Memory::FindUniquePattern(GAME_MODULE, kFadeInPattern, kFadeInMask);
        if (!render || !insert || !out || !in ||
            Relative(out + 52, 1, 5) != insert || Relative(in + 40, 1, 5) != insert)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        const uintptr_t slot = Relative(out, 3, 7);
        if (!slot)
        {
            SetLastError(ERROR_INVALID_ADDRESS);
            return false;
        }
        renderAddress = render;
        insertAddress = insert;
        effectSlot = slot;
        outReturn = out + 57;
        inReturn = in + 45;
        return true;
    }

    inline bool DisableEntries()
    {
        const bool a = RetainedDetourDisable(&insertDetour) != FALSE;
        const DWORD errorA = GetLastError();
        const bool b = RetainedDetourDisable(&renderDetour) != FALSE;
        const DWORD errorB = GetLastError();
        if (!a || !b)
        {
            SetLastError(!a ? errorA : errorB);
            return false;
        }
        const ULONGLONG started = GetTickCount64();
        while (InterlockedCompareExchange(&callbacks, 0, 0))
        {
            if (GetTickCount64() - started >= 3000)
            {
                SetLastError(ERROR_TIMEOUT);
                return false;
            }
            Sleep(1);
        }
        return true;
    }

    inline bool Acquire(Client client)
    {
        AcquireSRWLockExclusive(&lifecycleLock);
        AcquireSRWLockShared(&stateLock);
        const bool already = clients != 0;
        ReleaseSRWLockShared(&stateLock);
        bool ok = already;
        if (!ok)
        {
            ok = Resolve() &&
                 RetainedDetourEnable(&renderDetour, renderAddress,
                                      reinterpret_cast<void *>(&RenderHook), 5) &&
                 RetainedDetourEnable(&insertDetour, insertAddress,
                                      reinterpret_cast<void *>(&InsertHook), 5);
            if (!ok)
            {
                const DWORD error = GetLastError();
                DisableEntries();
                SetLastError(error);
            }
        }
        if (ok)
        {
            AcquireSRWLockExclusive(&stateLock);
            clients |= client;
            ReleaseSRWLockExclusive(&stateLock);
        }
        const DWORD error = GetLastError();
        ReleaseSRWLockExclusive(&lifecycleLock);
        SetLastError(error);
        return ok;
    }

    inline bool Release(Client client)
    {
        AcquireSRWLockExclusive(&lifecycleLock);
        Cancel(client);
        AcquireSRWLockExclusive(&stateLock);
        clients &= ~static_cast<unsigned>(client);
        const bool last = clients == 0;
        ReleaseSRWLockExclusive(&stateLock);
        const bool ok = !last || DisableEntries();
        const DWORD error = GetLastError();
        ReleaseSRWLockExclusive(&lifecycleLock);
        SetLastError(error);
        return ok;
    }
} // namespace RespawnFade
