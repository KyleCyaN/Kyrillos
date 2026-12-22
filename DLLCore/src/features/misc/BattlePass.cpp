#include "BattlePass.h"

#include "EndEvents.h"
#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"

#include <Windows.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

bool BattlePass::isEnabled = false;

namespace
{
    constexpr SIZE_T kStride = 0x910;
    constexpr SIZE_T kIdOffset = 0x158;
    constexpr SIZE_T kStartOffset = 0x358;
    constexpr SIZE_T kTypeOffset = 0x34;
    constexpr SIZE_T kContextOffset = 0x800;
    constexpr SIZE_T kOverwriteSize = 9;

    // The retained stub only touches this context while holding busy. gate=0
    // prevents it from following slots after the DLL/backup table has gone away.
    struct Context
    {
        volatile LONG busy;
        volatile LONG gate;
        uintptr_t list;
        uintptr_t begin;
        uintptr_t end;
        void *slots;
        SIZE_T count;
    };

    struct NativeString
    {
        char storage[16];
        SIZE_T length;
        SIZE_T capacity;
    };

    struct Slot
    {
        uintptr_t event;
        LONG original;
        volatile LONG owned;
        int64_t start;
        NativeString id;
        SIZE_T savedIndex;
    };

    struct Saved
    {
        char *id;
        SIZE_T length;
        int64_t start;
        LONG original;
        bool owned;
        bool seen;
        uintptr_t live;
        NativeString header;
    };

    static_assert(sizeof(NativeString) == 32 && sizeof(Slot) == 64,
                  "Verified native string and emitted slot stride");
    static_assert(offsetof(Context, gate) == 4 && offsetof(Context, list) == 8 &&
                  offsetof(Context, begin) == 16 && offsetof(Context, end) == 24 &&
                  offsetof(Context, slots) == 32 && offsetof(Context, count) == 40 &&
                  offsetof(Slot, original) == 8 && offsetof(Slot, owned) == 12 &&
                  offsetof(Slot, start) == 16 && offsetof(Slot, id) == 24,
                  "Context/slot offsets must match the retained stub");

    SRWLOCK g_lifecycle = SRWLOCK_INIT;
    RetainedDetour g_detour = {};
    BYTE *g_code = nullptr;
    Context *g_context = nullptr;
    uintptr_t g_site = 0;
    Saved *g_saved = nullptr;
    SIZE_T g_count = 0, g_capacity = 0, g_slotCapacity = 0;
    volatile LONG g_requested = 0;

    bool LockContext()
    {
        if (!g_context || InterlockedCompareExchange(&g_context->busy, 1, 0) != 0)
        {
            SetLastError(ERROR_RETRY);
            return false;
        }
        return true;
    }

    void UnlockContext()
    {
        InterlockedExchange(&g_context->busy, 0);
    }

    // Owned flags are published by the assembly stub only after a successful CAS.
    void CollectWrites()
    {
        auto *slots = static_cast<Slot *>(g_context->slots);
        for (SIZE_T i = 0; i < g_context->count; ++i)
            if (slots[i].owned && slots[i].savedIndex < g_count)
                g_saved[slots[i].savedIndex].owned = true;
    }

    bool HasOwned()
    {
        for (SIZE_T i = 0; i < g_count; ++i)
            if (g_saved[i].owned)
                return true;
        return false;
    }

    void RemoveSaved(SIZE_T index)
    {
        HeapFree(GetProcessHeap(), 0, g_saved[index].id);
        --g_count;
        if (index != g_count)
            g_saved[index] = g_saved[g_count];
        g_saved[g_count] = {};
    }

    Saved *AddSaved(const char *id, SIZE_T length, int64_t start, LONG original)
    {
        if (g_count == g_capacity)
        {
            const SIZE_T capacity = g_capacity ? g_capacity * 2 : 16;
            if (capacity <= g_capacity || capacity > SIZE_MAX / sizeof(Saved))
            {
                SetLastError(ERROR_ARITHMETIC_OVERFLOW);
                return nullptr;
            }
            void *memory = g_saved
                               ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, g_saved, capacity * sizeof(Saved))
                               : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, capacity * sizeof(Saved));
            if (!memory)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return nullptr;
            }
            g_saved = static_cast<Saved *>(memory);
            g_capacity = capacity;
        }
        auto *copy = static_cast<char *>(HeapAlloc(GetProcessHeap(), 0, length + 1));
        if (!copy)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return nullptr;
        }
        __try
        {
            if (length)
                memcpy(copy, id, length);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            HeapFree(GetProcessHeap(), 0, copy);
            SetLastError(ERROR_INVALID_DATA);
            return nullptr;
        }
        copy[length] = 0;
        Saved &saved = g_saved[g_count++];
        saved = {};
        saved.id = copy;
        saved.length = length;
        saved.start = start;
        saved.original = original;
        return &saved;
    }

    // Called on the native event-update thread, with the retained context locked.
    // Match full logical IDs, not stale addresses or the temporarily overridden type.
    bool ProcessEvents(uintptr_t list, bool enabled, bool &changed)
    {
        uintptr_t bounds[2] = {};
        if (!list)
        {
            SetLastError(ERROR_INVALID_ADDRESS);
            return false;
        }
        memcpy(bounds, reinterpret_cast<const void *>(list), sizeof(bounds));
        if (bounds[1] < bounds[0] || (bounds[0] & 7) ||
            (bounds[1] - bounds[0]) % kStride != 0)
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        for (SIZE_T i = 0; i < g_count; ++i)
            g_saved[i].seen = false;
        for (uintptr_t event = bounds[0]; event != bounds[1]; event += kStride)
        {
            NativeString header = {};
            memcpy(&header, reinterpret_cast<const void *>(event + kIdOffset), sizeof(header));
            if (header.length > header.capacity || header.length > 0x10000)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            const char *id = header.storage;
            if (header.capacity >= sizeof(header.storage))
                memcpy(&id, header.storage, sizeof(id));
            if (!id && header.length)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            const int64_t start = *reinterpret_cast<const int64_t *>(event + kStartOffset);
            auto *field = reinterpret_cast<volatile LONG *>(event + kTypeOffset);
            const LONG current = *field;
            Saved *saved = nullptr;
            for (SIZE_T i = 0; i < g_count; ++i)
            {
                Saved &candidate = g_saved[i];
                if (!candidate.seen && candidate.start == start &&
                    candidate.length == header.length &&
                    (!header.length || memcmp(candidate.id, id, header.length) == 0))
                {
                    saved = &candidate;
                    break;
                }
            }
            if (!saved && enabled)
                saved = AddSaved(id, header.length, start, current);
            if (!saved)
            {
                if (enabled)
                    return false;
                continue;
            }
            saved->seen = true;
            saved->live = event;
            saved->header = header;
            if (saved->owned && current != 1)
            {
                // A refreshed authoritative type wins over our earlier backup.
                saved->original = current;
                saved->owned = false;
            } else if (!saved->owned)
            {
                saved->original = current;
            }
            if (!enabled && saved->owned)
            {
                if (InterlockedCompareExchange(field, saved->original, 1) == 1)
                    changed = true;
                saved->owned = false;
            }
        }
        // Stop exposing the previous mapping before compacting/reallocating backups.
        // CollectWrites has already transferred every completed assembly write.
        g_context->count = 0;
        for (SIZE_T i = 0; i < g_count;)
        {
            if (!g_saved[i].seen || (!enabled && !g_saved[i].owned))
                RemoveSaved(i);
            else
                ++i;
        }
        if (!enabled)
            return true;
        if (g_count > g_slotCapacity)
        {
            if (g_count > SIZE_MAX / sizeof(Slot))
            {
                SetLastError(ERROR_ARITHMETIC_OVERFLOW);
                return false;
            }
            void *memory = g_context->slots
                               ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, g_context->slots,
                                             g_count * sizeof(Slot))
                               : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, g_count * sizeof(Slot));
            if (!memory)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return false;
            }
            g_context->slots = memory;
            g_slotCapacity = g_count;
        }
        auto *slots = static_cast<Slot *>(g_context->slots);
        for (SIZE_T i = 0; i < g_count; ++i)
        {
            slots[i] = {};
            slots[i].event = g_saved[i].live;
            slots[i].original = g_saved[i].original;
            slots[i].start = g_saved[i].start;
            slots[i].id = g_saved[i].header;
            slots[i].savedIndex = i;
        }
        g_context->list = list;
        g_context->begin = bounds[0];
        g_context->end = bounds[1];
        g_context->count = g_count;
        return true;
    }

    bool PrepareLocked()
    {
        if (g_code)
            return true;
        static constexpr BYTE pattern[] = {
            0x41, 0x8B, 0x40, 0x34, // mov eax, [r8+34h]
            0x3D, 0x90, 0x01, 0x31, 0x21, // cmp eax, 21310190h
            0x0F, 0x84, 0, 0, 0, 0, // je excluded_type
            0x3D, 0x0D, 0x42, 0xDD, 0x03, // cmp eax, 03DD420Dh
            0x0F, 0x84, 0, 0, 0, 0, // je excluded_type
        };
        static constexpr char mask[] =
                "****" // mov eax, [r8+34h]
                "*****" // cmp eax, 21310190h
                "**????" // je excluded_type
                "*****" // cmp eax, 03DD420Dh
                "**????"; // je excluded_type
        static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");
        g_site = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
        if (!g_site)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        static constexpr BYTE code[] = {
            0x51, // push rcx
            0x52, // push rdx
            0x41, 0x51, // push r9
            0x41, 0x52, // push r10
            0x41, 0x53, // push r11
            0x49, 0xBB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov r11, retained_context
            0x31, 0xC0, // xor eax, eax
            0xB9, 0x01, 0x00, 0x00, 0x00, // mov ecx, 1
            0xF0, 0x41, 0x0F, 0xB1, 0x0B, // lock cmpxchg [r11], ecx; try context lock
            0x0F, 0x85, 0xDF, 0x00, 0x00, 0x00, // jne original_instructions
            0x41, 0x83, 0x7B, 0x04, 0x00, // cmp dword ptr [r11+4], 0; gate
            0x0F, 0x84, 0xCD, 0x00, 0x00, 0x00, // je unlock
            0x4D, 0x39, 0x63, 0x08, // cmp [r11+8], r12; current native list
            0x0F, 0x85, 0xC3, 0x00, 0x00, 0x00, // jne unlock
            0x49, 0x8B, 0x14, 0x24, // mov rdx, [r12]
            0x49, 0x39, 0x53, 0x10, // cmp [r11+10h], rdx; vector begin
            0x0F, 0x85, 0xB5, 0x00, 0x00, 0x00, // jne unlock
            0x49, 0x8B, 0x54, 0x24, 0x08, // mov rdx, [r12+8]
            0x49, 0x39, 0x53, 0x18, // cmp [r11+18h], rdx; vector end
            0x0F, 0x85, 0xA6, 0x00, 0x00, 0x00, // jne unlock
            0x49, 0x8B, 0x4B, 0x28, // mov rcx, [r11+28h]; slot count
            0x48, 0x85, 0xC9, // test rcx, rcx
            0x0F, 0x84, 0x99, 0x00, 0x00, 0x00, // je unlock
            0x49, 0x8B, 0x53, 0x20, // mov rdx, [r11+20h]; slots
            0x4C, 0x39, 0x02, // cmp [rdx], r8; only the actual selected event
            0x0F, 0x85, 0x7F, 0x00, 0x00, 0x00, // jne next_slot
            0x4D, 0x8B, 0x88, 0x58, 0x03, 0x00, 0x00, // mov r9, [r8+358h]; start-time identity
            0x4C, 0x39, 0x4A, 0x10, // cmp [rdx+10h], r9
            0x0F, 0x85, 0x7B, 0x00, 0x00, 0x00, // jne unlock
            0x4D, 0x8B, 0x88, 0x58, 0x01, 0x00, 0x00, // mov r9, [r8+158h]; ID header
            0x4C, 0x39, 0x4A, 0x18, // cmp [rdx+18h], r9
            0x0F, 0x85, 0x6A, 0x00, 0x00, 0x00, // jne unlock
            0x4D, 0x8B, 0x88, 0x60, 0x01, 0x00, 0x00, // mov r9, [r8+160h]; ID header
            0x4C, 0x39, 0x4A, 0x20, // cmp [rdx+20h], r9
            0x0F, 0x85, 0x59, 0x00, 0x00, 0x00, // jne unlock
            0x4D, 0x8B, 0x88, 0x68, 0x01, 0x00, 0x00, // mov r9, [r8+168h]; ID header
            0x4C, 0x39, 0x4A, 0x28, // cmp [rdx+28h], r9
            0x0F, 0x85, 0x48, 0x00, 0x00, 0x00, // jne unlock
            0x4D, 0x8B, 0x88, 0x70, 0x01, 0x00, 0x00, // mov r9, [r8+170h]; ID header
            0x4C, 0x39, 0x4A, 0x30, // cmp [rdx+30h], r9
            0x0F, 0x85, 0x37, 0x00, 0x00, 0x00, // jne unlock
            0x8B, 0x42, 0x08, // mov eax, [rdx+8]; backed-up original type
            0x83, 0xF8, 0x01, // cmp eax, 1; genuine type 1 is not our write
            0x0F, 0x84, 0x2B, 0x00, 0x00, 0x00, // je unlock
            0x41, 0xB9, 0x01, 0x00, 0x00, 0x00, // mov r9d, 1
            0xF0, 0x45, 0x0F, 0xB1, 0x48, 0x34, // lock cmpxchg [r8+34h], r9d; do not overwrite a refresh
            0x0F, 0x85, 0x19, 0x00, 0x00, 0x00, // jne unlock
            0xC7, 0x42, 0x0C, 0x01, 0x00, 0x00, 0x00, // mov dword ptr [rdx+0Ch], 1; publish ownership
            0xE9, 0x0D, 0x00, 0x00, 0x00, // jmp unlock
            0x48, 0x83, 0xC2, 0x40, // add rdx, 40h
            0x48, 0xFF, 0xC9, // dec rcx
            0x0F, 0x85, 0x6B, 0xFF, 0xFF, 0xFF, // jne next_slot
            0x41, 0xC7, 0x03, 0x00, 0x00, 0x00, 0x00, // mov dword ptr [r11], 0; release context lock
            0x41, 0x5B, // pop r11
            0x41, 0x5A, // pop r10
            0x41, 0x59, // pop r9
            0x5A, // pop rdx
            0x59, // pop rcx
            0x41, 0x8B, 0x40, 0x34, // mov eax, [r8+34h]; replay original load
            0x3D, 0x90, 0x01, 0x31, 0x21, // cmp eax, 21310190h; restore native branch flags
            0xE9, 0x00, 0x00, 0x00, 0x00, // jmp native continuation
        };
        static_assert(sizeof(code) < kContextOffset, "Retained stub/context overlap");
        auto *page = static_cast<BYTE *>(Memory::AllocateNear(g_site));
        if (!page)
            return false;
        const int64_t distance = static_cast<int64_t>(g_site + kOverwriteSize) -
                                 static_cast<int64_t>(reinterpret_cast<uintptr_t>(page) + sizeof(code));
        if (distance < INT32_MIN || distance > INT32_MAX)
        {
            Memory::FreeNear(page);
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        memcpy(page, code, sizeof(code));
        auto *context = reinterpret_cast<Context *>(page + kContextOffset);
        *context = {};
        const uintptr_t address = reinterpret_cast<uintptr_t>(context);
        const int32_t relative = static_cast<int32_t>(distance);
        memcpy(page + 10, &address, sizeof(address));
        memcpy(page + 277, &relative, sizeof(relative));
        g_context = context;
        g_code = page; // Never rebuild/free published executable code or context.
        return true;
    }
} // namespace

bool BattlePass::OnNativeUpdate(uintptr_t list)
{
    if (!g_context || !LockContext())
        return false;
    bool changed = false;
    const bool requested = InterlockedCompareExchange(&g_requested, 0, 0) != 0;
    CollectWrites();
    g_context->gate = 0;
    if (requested || g_count)
    {
        bool ok = false;
        __try
        {
            ok = ProcessEvents(list, requested, changed);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_INVALID_DATA);
        }
        if (ok && requested)
            g_context->gate = 1;
        // An incomplete pass retains backups, but does not permit further writes.
    }
    UnlockContext();
    return changed;
}

bool BattlePass::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = PrepareLocked();
    if (ok)
    {
        InterlockedExchange(&g_requested, 1);
        ok = EndEvents::AcquireBattlePassUpdates();
        if (ok)
            ok = RetainedDetourEnable(&g_detour, g_site, g_code, kOverwriteSize) != FALSE;
        if (!ok)
            InterlockedExchange(&g_requested, 0);
    }
    isEnabled = ok;
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool BattlePass::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    InterlockedExchange(&g_requested, 0);
    isEnabled = false;
    bool ok = true, pending = false;
    if (g_context)
    {
        ok = LockContext();
        if (ok)
        {
            g_context->gate = 0;
            CollectWrites();
            pending = HasOwned();
            UnlockContext();
        }
    }
    if (ok)
        ok = RetainedDetourDisable(&g_detour) != FALSE;
    if (ok && pending)
    {
        SetLastError(ERROR_RETRY);
        ok = false; // The native update pass restores live fields before unload.
    }
    if (ok)
        ok = EndEvents::ReleaseBattlePassUpdates();
    if (ok && g_context)
    {
        ok = LockContext();
        if (ok)
        {
            g_context->count = 0;
            while (g_count)
                RemoveSaved(g_count - 1);
            if (g_saved)
                HeapFree(GetProcessHeap(), 0, g_saved);
            if (g_context->slots)
                HeapFree(GetProcessHeap(), 0, g_context->slots);
            g_saved = nullptr;
            g_context->slots = nullptr;
            g_capacity = g_slotCapacity = 0;
            UnlockContext();
        }
    }
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

void BattlePass::Install()
{
    TryInstall();
}

void BattlePass::Uninstall()
{
    TryUninstall();
}
