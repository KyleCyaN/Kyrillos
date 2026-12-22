#pragma once
#include "shared.h"

// Producer: DLL NativeMenuInput. Consumers: DLL feature code.
namespace SharedInput
{
    struct LeftButtonSnapshot
    {
        bool down;
        uint32_t pressSeq;
        DWORD pressTick;
        DWORD sampleTick;
    };

    inline void PublishLeftButton(MenuSharedState *p, bool down, bool pressed,
                                  DWORD now)
    {
        if (!p || p->version < 5) return;
        InterlockedIncrement(&p->leftButtonWriteSeq); // odd: update in progress
        InterlockedExchange(&p->leftButtonDown, down ? 1 : 0);
        if (pressed)
        {
            InterlockedIncrement(&p->leftButtonPressSeq);
            InterlockedExchange(&p->leftButtonPressTick, static_cast<LONG>(now));
        }
        InterlockedExchange(&p->leftButtonSampleTick, static_cast<LONG>(now));
        InterlockedIncrement(&p->leftButtonWriteSeq); // even: publish
    }

    inline bool ReadLeftButton(MenuSharedState *p, LeftButtonSnapshot &out)
    {
        out = {};
        if (!p || InterlockedCompareExchange(&p->version, 0, 0) < 5) return false;
        for (unsigned int attempt = 0; attempt < 3; ++attempt)
        {
            const uint32_t before = static_cast<uint32_t>(
                InterlockedCompareExchange(&p->leftButtonWriteSeq, 0, 0));
            if (!before || (before & 1u)) continue;
            LeftButtonSnapshot value = {};
            value.down = InterlockedCompareExchange(&p->leftButtonDown, 0, 0) != 0;
            value.pressSeq = static_cast<uint32_t>(
                InterlockedCompareExchange(&p->leftButtonPressSeq, 0, 0));
            value.pressTick = static_cast<DWORD>(
                InterlockedCompareExchange(&p->leftButtonPressTick, 0, 0));
            value.sampleTick = static_cast<DWORD>(
                InterlockedCompareExchange(&p->leftButtonSampleTick, 0, 0));
            const uint32_t after = static_cast<uint32_t>(
                InterlockedCompareExchange(&p->leftButtonWriteSeq, 0, 0));
            if (before == after && !(after & 1u))
            {
                if (static_cast<DWORD>(GetTickCount() - value.sampleTick) > 250) return false;
                out = value;
                return true;
            }
        }
        return false;
    }
} // namespace SharedInput
