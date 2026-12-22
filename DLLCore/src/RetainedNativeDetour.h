#pragma once
#include <windows.h>
#include "../../include/minhook/include/MinHook.h"

namespace RetainedNativeDetour
{
    struct Entry
    {
        void *target;
        void *detour;
        void *original;
    };

    inline SRWLOCK lock = SRWLOCK_INIT;
    inline Entry entries[16]{};

    inline bool Attach(void *target, void *detour, void **original)
    {
        if (!target || !detour || !original)return false;
        AcquireSRWLockExclusive(&lock);
        struct Unlock
        {
            ~Unlock()
            {
                ReleaseSRWLockExclusive(&lock);
            }
        } unlock;
        const auto init = MH_Initialize();
        if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED)return false;
        Entry *slot = nullptr;
        for (auto &e: entries)
            if (e.target == target)
            {
                slot = &e;
                break;
            }
        if (slot && slot->detour != detour)return false;
        if (!slot)
        {
            for (auto &e: entries)
                if (!e.target)
                {
                    slot = &e;
                    break;
                }
            if (!slot)return false;
            void *tramp = nullptr;
            if (MH_CreateHook(target, detour, &tramp) != MH_OK)return false;
            *slot = {target, detour, tramp};
        }
        // Publish the original before making a callback reachable.
        InterlockedExchangePointer(reinterpret_cast<void *volatile *>(original), slot->original);
        const auto enabled = MH_EnableHook(target);
        return enabled == MH_OK || enabled == MH_ERROR_ENABLED;
    }

    inline bool Disable(void *target)
    {
        AcquireSRWLockExclusive(&lock);
        const auto s = MH_DisableHook(target);
        ReleaseSRWLockExclusive(&lock);
        // No RemoveHook/Uninitialize: disabled trampoline remains allocated.
        return s == MH_OK || s == MH_ERROR_DISABLED;
    }
}
