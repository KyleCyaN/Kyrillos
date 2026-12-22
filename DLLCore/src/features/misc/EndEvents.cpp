#include "EndEvents.h"
#include "BattlePass.h"

#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"
#include "../../utils/DllLogger.h"

#include <Windows.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace
{
    constexpr SIZE_T kEntrySize = 5;
    constexpr SIZE_T kEventStride = 0x910;
    constexpr SIZE_T kEventIdOffset = 0x158;
    constexpr SIZE_T kEventTypeOffset = 0x34;
    constexpr SIZE_T kEventStartOffset = 0x358;
    constexpr int64_t kExpiredTime = 1729981600;
    constexpr SIZE_T kBridgeSize = 73;
    constexpr SIZE_T kContextOffset = 0x100;
    constexpr SIZE_T kUnwindOffset = 0x180;
    constexpr SIZE_T kFunctionTableOffset = 0x190;

    using UpdateFn = uint64_t(__fastcall *)(uintptr_t, int64_t);
    using LookupFn = PRUNTIME_FUNCTION(NTAPI *)(DWORD64, PDWORD64, PVOID);
    using AddFunctionTableFn = BOOLEAN(NTAPI *)(PRUNTIME_FUNCTION, DWORD, DWORD64);

    struct BridgeContext
    {
        volatile LONG gate;
        volatile LONG active;
        uintptr_t native;
    };

    static_assert(offsetof(BridgeContext, active) == 4 &&
                  offsetof(BridgeContext, native) == 8,
                  "Bridge context must match emitted instructions");
    static_assert(kBridgeSize < kContextOffset &&
                  kContextOffset + sizeof(BridgeContext) <= kUnwindOffset,
                  "Retained code, context and unwind data must not overlap");

    struct EventKey
    {
        const char *text;
        SIZE_T length;
        int64_t start;
        uint32_t type;
        char small[16];
    };

    struct SavedEvent
    {
        char *id;
        SIZE_T length;
        int64_t start;
        uint32_t type;
        int64_t originalEnd;
        int64_t writtenEnd;
        bool owned;
        bool seen;
    };

    enum class State : LONG { Off, Armed, Applied, Restoring, Error };

    SRWLOCK g_lifecycle = SRWLOCK_INIT;
    SRWLOCK g_events = SRWLOCK_INIT;
    RetainedDetour g_detour = {};
    BYTE *g_bridge = nullptr;
    BridgeContext *g_context = nullptr;
    uintptr_t g_entry = 0;
    SIZE_T g_endOffset = 0;
    bool g_unwindRegistered = false;
    SavedEvent *g_saved = nullptr;
    SIZE_T g_count = 0, g_capacity = 0;
    volatile LONG g_requested = 0;
    bool g_battlePassUpdates = false; // Protected by g_lifecycle.
    volatile LONG g_state = static_cast<LONG>(State::Off);

    void Publish(State state, const char *message)
    {
        const DWORD error = GetLastError();
        if (InterlockedExchange(&g_state, static_cast<LONG>(state)) !=
            static_cast<LONG>(state))
            DllLogger::Log("ENDEVENTS", message);
        SetLastError(error);
    }

    // Called only while the native event updater owns a live vector. No game
    // object/string pointers are retained in the backup table.
    bool ReadKey(uintptr_t event, EventKey &key)
    {
        struct NativeString
        {
            char storage[16];
            SIZE_T length;
            SIZE_T capacity;
        } string = {};
        static_assert(sizeof(NativeString) == 32, "Verified x64 string layout");
        memcpy(&string, reinterpret_cast<const void *>(event + kEventIdOffset),
               sizeof(string));
        if (string.length > string.capacity || string.length > 0x10000)
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        key.length = string.length;
        key.start = *reinterpret_cast<const int64_t *>(event + kEventStartOffset);
        key.type = *reinterpret_cast<const uint32_t *>(event + kEventTypeOffset);
        if (string.capacity < sizeof(string.storage))
        {
            memcpy(key.small, string.storage, sizeof(key.small));
            key.text = key.small;
        } else
        {
            memcpy(&key.text, string.storage, sizeof(key.text));
            if (!key.text && key.length)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
        }
        return true;
    }

    SavedEvent *FindSaved(const EventKey &key)
    {
        for (SIZE_T i = 0; i < g_count; ++i)
        {
            SavedEvent &saved = g_saved[i];
            if (!saved.seen && saved.start == key.start &&
                saved.length == key.length &&
                (!key.length || memcmp(saved.id, key.text, key.length) == 0))
                return &saved;
        }
        return nullptr;
    }

    SavedEvent *AddSaved(const EventKey &key, int64_t original)
    {
        if (g_count == g_capacity)
        {
            const SIZE_T capacity = g_capacity ? g_capacity * 2 : 16;
            if (capacity <= g_capacity || capacity > SIZE_MAX / sizeof(SavedEvent))
            {
                SetLastError(ERROR_ARITHMETIC_OVERFLOW);
                return nullptr;
            }
            void *memory = g_saved
                               ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, g_saved,
                                             capacity * sizeof(SavedEvent))
                               : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                           capacity * sizeof(SavedEvent));
            if (!memory)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return nullptr;
            }
            g_saved = static_cast<SavedEvent *>(memory);
            g_capacity = capacity;
        }
        auto *id = static_cast<char *>(HeapAlloc(GetProcessHeap(), 0, key.length + 1));
        if (!id)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return nullptr;
        }
        // Copy before publishing the record, so a bad native string cannot leak it.
        __try
        {
            if (key.length)
                memcpy(id, key.text, key.length);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            HeapFree(GetProcessHeap(), 0, id);
            SetLastError(ERROR_INVALID_DATA);
            return nullptr;
        }
        id[key.length] = 0;
        SavedEvent &saved = g_saved[g_count++];
        saved = {};
        saved.id = id;
        saved.length = key.length;
        saved.start = key.start;
        saved.type = key.type;
        saved.originalEnd = original;
        return &saved;
    }

    void RemoveSaved(SIZE_T index)
    {
        HeapFree(GetProcessHeap(), 0, g_saved[index].id);
        --g_count;
        if (index != g_count)
            g_saved[index] = g_saved[g_count];
        g_saved[g_count] = {};
    }

    bool HasOwnedTimes()
    {
        for (SIZE_T i = 0; i < g_count; ++i)
            if (g_saved[i].owned)
                return true;
        return false;
    }

    // Must run under g_events on the game's update thread, never the menu thread.
    bool ProcessEvents(uintptr_t list, int64_t now, bool enabled, bool &changed)
    {
        uintptr_t bounds[2] = {};
        if (!list)
        {
            SetLastError(ERROR_INVALID_ADDRESS);
            return false;
        }
        memcpy(bounds, reinterpret_cast<const void *>(list), sizeof(bounds));
        if (bounds[1] < bounds[0] || (bounds[0] & 7) ||
            (bounds[1] - bounds[0]) % kEventStride != 0 ||
            (enabled && now == INT64_MIN))
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        for (SIZE_T i = 0; i < g_count; ++i)
            g_saved[i].seen = false;
        const int64_t expired = enabled ? (now > kExpiredTime ? kExpiredTime : now - 1) : 0;
        for (uintptr_t event = bounds[0]; event != bounds[1]; event += kEventStride)
        {
            EventKey key = {};
            if (!ReadKey(event, key))
                return false;
            auto *field = reinterpret_cast<volatile LONG64 *>(event + g_endOffset);
            const int64_t current = *field;
            SavedEvent *saved = FindSaved(key);
            if (enabled)
            {
                if (!saved && current > expired)
                    saved = AddSaved(key, current);
                if (!saved)
                {
                    if (current > expired)
                        return false;
                    continue; // Already ended earlier: never extend its deadline.
                }
                saved->seen = true;
                // A definition refresh supplied a new authoritative deadline. Adopt it
                // instead of later restoring our stale backup over the refreshed value.
                if (!saved->owned || current != saved->writtenEnd)
                {
                    saved->originalEnd = current;
                    saved->owned = false;
                }
                if (current > expired)
                {
                    if (InterlockedCompareExchange64(field, expired, current) != current)
                    {
                        SetLastError(ERROR_RETRY);
                        return false;
                    }
                    saved->writtenEnd = expired;
                    saved->owned = true;
                    changed = true;
                }
            } else if (saved)
            {
                saved->seen = true;
                if (saved->owned && current == saved->writtenEnd)
                {
                    // Only undo our own value. An intervening server refresh wins the CAS.
                    if (InterlockedCompareExchange64(field, saved->originalEnd, current) == current)
                        changed = true;
                }
                saved->owned = false;
            }
        }
        // Prune only after validating the complete current vector. Reallocation is
        // handled by logical identity; removed objects are never dereferenced later.
        for (SIZE_T i = 0; i < g_count;)
        {
            if (!g_saved[i].seen || !g_saved[i].owned)
                RemoveSaved(i);
            else
                ++i;
        }
        return true;
    }

    uint64_t __fastcall UpdateEvents(uintptr_t list, int64_t now)
    {
        const DWORD callerError = GetLastError();
        // BattlePass restores its own field on this same live-vector update thread.
        // Its temporary type must not become part of the deadline backup identity.
        const bool typeChanged = BattlePass::OnNativeUpdate(list);
        bool ok = false, changed = false, owned = false, requested = false;
        AcquireSRWLockExclusive(&g_events);
        requested = InterlockedCompareExchange(&g_requested, 0, 0) != 0;
        __try
        {
            ok = ProcessEvents(list, now, requested, changed);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_INVALID_DATA);
        }
        owned = HasOwnedTimes();
        ReleaseSRWLockExclusive(&g_events);
        if (!ok)
            Publish(State::Error, "event deadline pass failed; backups retained");
        else if (requested)
            Publish(owned ? State::Applied : State::Armed,
                    owned ? "event end times overridden" : "waiting for live events");
        else
            Publish(owned ? State::Restoring : State::Off,
                    owned ? "deadline restoration pending" : "original event times restored");

        SetLastError(callerError);
        const auto native = reinterpret_cast<UpdateFn>(g_context->native);
        const uint64_t result = native(list, now);
        // Deadline readers do not all use +0x20C. Invalidate consumers even if the
        // cached active byte was already false when the actual deadline changed.
        return result | ((changed || typeChanged) ? 1ull : 0ull);
    }

    bool PrepareLocked()
    {
        if (!g_entry)
        {
            static constexpr BYTE pattern[] = {
                0x48, 0x3B, 0xAB, 0x00, 0x00, 0x00, 0x00, // cmp rbp, [rbx+disp32]
                0x0F, 0x9E, 0xC0, // setle al
                0x38, 0x83, 0x00, 0x00, 0x00, 0x00, // cmp [rbx+disp32], al
                0x74, 0x1C, // je unchanged
                0x88, 0x83, 0x00, 0x00, 0x00, 0x00, // mov [rbx+disp32], al
                0x40, 0xB6, 0x01, // mov sil, 1
                0x48, 0x8B, 0x4F, 0x18, // mov rcx, [rdi+18h]
                0x48, 0x85, 0xC9, // test rcx, rcx
                0x74, 0x0A, // je no_listener
                0x4C, 0x8B, 0x01, // mov r8, [rcx]
                0x48, 0x8B, 0xD3, // mov rdx, rbx
                0x41, 0xFF, 0x50, 0x08, // call qword ptr [r8+8]
                0x48, 0x81, 0xC3, 0x10, 0x09, 0x00, 0x00, // add rbx, 910h
                0x48, 0x3B, 0x5F, 0x08, // cmp rbx, [rdi+8]
                0x75, 0x00, // jne next_event
            };
            static constexpr char mask[] =
                    "***????" // cmp rbp, [rbx+disp32]
                    "***" // setle al
                    "**????" // cmp [rbx+disp32], al
                    "**" // je unchanged
                    "**????" // mov [rbx+disp32], al
                    "***" // mov sil, 1
                    "****" // mov rcx, [rdi+18h]
                    "***" // test rcx, rcx
                    "**" // je no_listener
                    "***" // mov r8, [rcx]
                    "***" // mov rdx, rbx
                    "****" // call qword ptr [r8+8]
                    "*******" // add rbx, 910h
                    "****" // cmp rbx, [rdi+8]
                    "*?"; // jne next_event
            static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");
            const uintptr_t site = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
            const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
            const auto lookup = ntdll
                                    ? reinterpret_cast<LookupFn>(
                                        GetProcAddress(ntdll, "RtlLookupFunctionEntry"))
                                    : nullptr;
            DWORD64 imageBase = 0;
            const PRUNTIME_FUNCTION function = site && lookup ? lookup(site, &imageBase, nullptr) : nullptr;
            BYTE original[sizeof(pattern)] = {};
            if (!function || !imageBase || function->BeginAddress >= function->EndAddress ||
                imageBase > UINTPTR_MAX - function->EndAddress ||
                site < imageBase + function->BeginAddress ||
                site > imageBase + function->EndAddress - sizeof(pattern) ||
                !DetourRead(site, original, sizeof(original)))
            {
                SetLastError(ERROR_NOT_FOUND);
                return false;
            }
            int32_t offset = 0;
            memcpy(&offset, original + 3, sizeof(offset));
            if (offset < 0 || (offset & 7) ||
                static_cast<SIZE_T>(offset) > kEventStride - sizeof(int64_t) ||
                memcmp(original + 12, original + 20, sizeof(int32_t)) != 0)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            const uintptr_t entry = imageBase + function->BeginAddress;
            BYTE prologue[kEntrySize] = {};
            static constexpr BYTE expected[] = {0x48, 0x89, 0x5C, 0x24, 0x10};
            if (!DetourRead(entry, prologue, sizeof(prologue)) ||
                memcmp(prologue, expected, sizeof(expected)) != 0)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            g_endOffset = static_cast<SIZE_T>(offset);
            g_entry = entry; // Derived from the executable's unwind entry, not a fixed RVA.
        }

        if (!g_bridge)
        {
            g_bridge = static_cast<BYTE *>(Memory::AllocateNear(g_entry));
            if (!g_bridge)
                return false;
            g_context = reinterpret_cast<BridgeContext *>(g_bridge + kContextOffset);
            *g_context = {};
            // All entries are counted before consulting the retained gate. After gate=0
            // no new call can enter DLL code; the native fallback remains valid forever.
            static constexpr BYTE code[] = {
                0x48, 0x83, 0xEC, 0x28, // sub rsp, 28h
                0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, // mov rax, context
                0xF0, 0xFF, 0x40, 0x04, // lock inc [rax+4]
                0x83, 0x38, 0x00, // cmp dword ptr [rax], 0
                0x74, 0x0C, // je native_path (+35)
                0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, // mov rax, UpdateEvents
                0xEB, 0x07, // jmp call_target (+42)
                0x48, 0x8B, 0x05, 0, 0, 0, 0, // mov rax, [rip+native]
                0xFF, 0xD0, // call rax
                0x48, 0x89, 0x44, 0x24, 0x20, // mov [rsp+20h], rax
                0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, // mov rax, context
                0xF0, 0xFF, 0x48, 0x04, // lock dec [rax+4]
                0x48, 0x8B, 0x44, 0x24, 0x20, // mov rax, [rsp+20h]
                0x48, 0x83, 0xC4, 0x28, // add rsp, 28h
                0xC3, // ret
            };
            static_assert(sizeof(code) == kBridgeSize, "Bridge layout changed");
            memcpy(g_bridge, code, sizeof(code));
            const uintptr_t context = reinterpret_cast<uintptr_t>(g_context);
            const uintptr_t callback = reinterpret_cast<uintptr_t>(&UpdateEvents);
            memcpy(g_bridge + 6, &context, sizeof(context));
            memcpy(g_bridge + 25, &callback, sizeof(callback));
            memcpy(g_bridge + 51, &context, sizeof(context));
            const int32_t nativeRelative = static_cast<int32_t>(kContextOffset + 8 - 42);
            memcpy(g_bridge + 38, &nativeRelative, sizeof(nativeRelative));
            static constexpr BYTE unwind[] = {1, 4, 1, 0, 4, 0x42, 0, 0};
            memcpy(g_bridge + kUnwindOffset, unwind, sizeof(unwind));
            auto *table = reinterpret_cast<PRUNTIME_FUNCTION>(g_bridge + kFunctionTableOffset);
            table->BeginAddress = 0;
            table->EndAddress = static_cast<DWORD>(kBridgeSize);
            table->UnwindData = static_cast<DWORD>(kUnwindOffset);
        }

        if (!g_detour.created)
        {
            // Pre-create without enabling: publish the native trampoline to the bridge
            // before MinHook can redirect any game thread into it.
            BYTE original[kEntrySize] = {};
            if (!DetourRead(g_entry, original, sizeof(original)))
                return false;
            static constexpr BYTE expected[] = {0x48, 0x89, 0x5C, 0x24, 0x10};
            if (memcmp(original, expected, sizeof(expected)) != 0)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            MH_STATUS status = MH_Initialize();
            if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
                return DetourStatus(&g_detour, status) != FALSE;
            if (!DetourStatus(&g_detour,
                              MH_CreateHook(reinterpret_cast<void *>(g_entry), g_bridge,
                                            &g_detour.trampoline)))
                return false;
            g_detour.address = g_entry;
            g_detour.destination = g_bridge;
            g_detour.span = kEntrySize;
            memcpy(g_detour.original, original, sizeof(original));
            g_detour.created = TRUE;
            g_context->native = reinterpret_cast<uintptr_t>(g_detour.trampoline);
        }
        if (!g_unwindRegistered)
        {
            const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
            const auto add = ntdll
                                 ? reinterpret_cast<AddFunctionTableFn>(
                                     GetProcAddress(ntdll, "RtlAddFunctionTable"))
                                 : nullptr;
            auto *table = reinterpret_cast<PRUNTIME_FUNCTION>(g_bridge + kFunctionTableOffset);
            if (!add || !add(table, 1, reinterpret_cast<DWORD64>(g_bridge)))
            {
                SetLastError(ERROR_INVALID_FUNCTION);
                return false;
            }
            g_unwindRegistered = true; // Table/code/context share the retained allocation.
        }
        return true;
    }
} // namespace

bool EndEvents::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = PrepareLocked();
    if (ok)
    {
        InterlockedExchange(&g_requested, 1);
        ok = RetainedDetourEnable(&g_detour, g_entry, g_bridge, kEntrySize) != FALSE;
        if (ok)
        {
            InterlockedExchange(&g_context->gate, 1);
            if (!IsApplied())
                Publish(State::Armed, "hook armed; waiting for native event update");
        } else
        {
            InterlockedExchange(&g_requested, 0);
            // Keep dispatch alive for a later restore pass if previous writes exist.
            Publish(State::Error, "entry installation failed");
        }
    } else
    {
        Publish(State::Error, "signature, native entry or bridge setup failed");
    }
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool EndEvents::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    InterlockedExchange(&g_requested, 0);
    AcquireSRWLockExclusive(&g_events);
    const bool pending = HasOwnedTimes();
    if (!pending && !g_battlePassUpdates && g_context)
        InterlockedExchange(&g_context->gate, 0);
    ReleaseSRWLockExclusive(&g_events);

    bool ok = false;
    if (pending)
    {
        Publish(State::Restoring, "waiting for game-thread deadline restoration");
        SetLastError(ERROR_RETRY);
    } else if (g_battlePassUpdates)
    {
        // Do not tear down a native updater still needed by BattlePass restoration.
        Publish(State::Off, "disabled; native updater retained for BattlePass");
        ok = true;
    } else if (!RetainedDetourDisable(&g_detour))
    {
        Publish(State::Error, "entry restoration pending");
    } else if (g_context && InterlockedCompareExchange(&g_context->active, 0, 0))
    {
        SetLastError(ERROR_RETRY); // DLL callbacks must return before unload succeeds.
    } else
    {
        AcquireSRWLockExclusive(&g_events);
        while (g_count)
            RemoveSaved(g_count - 1);
        if (g_saved)
            HeapFree(GetProcessHeap(), 0, g_saved);
        g_saved = nullptr;
        g_capacity = 0;
        ReleaseSRWLockExclusive(&g_events);
        Publish(State::Off, "disabled; original deadlines and entry restored");
        ok = true;
    }
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool EndEvents::IsApplied()
{
    return InterlockedCompareExchange(&g_state, 0, 0) == static_cast<LONG>(State::Applied);
}

void EndEvents::Install()
{
    TryInstall();
}

void EndEvents::Uninstall()
{
    TryUninstall();
}

bool EndEvents::AcquireBattlePassUpdates()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = PrepareLocked();
    if (ok)
    {
        // This service never enables the EndEvents deadline override.
        g_battlePassUpdates = true;
        ok = RetainedDetourEnable(&g_detour, g_entry, g_bridge, kEntrySize) != FALSE;
        if (ok)
            InterlockedExchange(&g_context->gate, 1);
    }
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool EndEvents::ReleaseBattlePassUpdates()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    g_battlePassUpdates = false;
    AcquireSRWLockExclusive(&g_events);
    const bool keep = InterlockedCompareExchange(&g_requested, 0, 0) != 0 || HasOwnedTimes();
    if (!keep && g_context)
        InterlockedExchange(&g_context->gate, 0);
    ReleaseSRWLockExclusive(&g_events);
    bool ok = keep || RetainedDetourDisable(&g_detour) != FALSE;
    if (ok && !keep && g_context && InterlockedCompareExchange(&g_context->active, 0, 0))
    {
        SetLastError(ERROR_RETRY);
        ok = false;
    }
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}
