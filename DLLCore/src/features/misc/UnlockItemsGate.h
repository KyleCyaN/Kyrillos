#pragma once
#include "UnlockItemsStub.h"

namespace UnlockItems::Detail
{
    struct GateCell
    {
        volatile LONG enabled, active, calls, changed;
        void *callback;
        void *traceContext; // Read-only probe discovery; never referenced on disabled path.
    };

    static_assert(offsetof(GateCell, callback) == 16);
    static_assert(offsetof(GateCell, traceContext) == 24);
    // The retained entry increments active BEFORE checking enabled. Shutdown first
    // closes every gate and restores entries, then waits for all callbacks to leave.
    // No DLL address is used on the disabled path or after the last decrement.
    inline bool BuildGate(BYTE *code, GateCell *cell, const BYTE *original,
                          size_t span, uintptr_t continuation)
    {
        if (!code || !cell || !original || span < 5 || span > 16) return false;
        size_t used = 0;
        bool ok = true;
        auto bytes = [&]<typename... T>(T... data)
        {
            const BYTE values[] = {static_cast<BYTE>(data)...};
            if (used + sizeof...(T) > Page)
            {
                ok = false;
                return;
            }
            for (const auto b: values) code[used++] = b;
        };
        auto u32 = [&](uint32_t x)
        {
            if (used + 4 > Page)
            {
                ok = false;
                return;
            }
            CopyBytes(code + used, &x, 4);
            used += 4;
        };
        auto rip = [&](const void *p, size_t extra = 0)
        {
            const auto d = reinterpret_cast<intptr_t>(p) - reinterpret_cast<intptr_t>(code + used + 4 + extra);
            if (d < INT32_MIN || d > INT32_MAX) ok = false;
            u32(static_cast<uint32_t>(d));
        };
        bytes(0xF0, 0xFF, 0x05);
        rip(const_cast<LONG *>(&cell->active));
        bytes(0x83, 0x3D);
        rip(const_cast<LONG *>(&cell->enabled), 1);
        bytes(0);
        bytes(0x0F, 0x84);
        const auto skip = used;
        u32(0);
        bytes(0xF0, 0xFF, 0x05);
        rip(const_cast<LONG *>(&cell->calls));
        bytes(0x48, 0x81, 0xEC);
        u32(0xC8);
        bytes(0x48, 0x89, 0x4C, 0x24, 0x28, 0x48, 0x89, 0x54, 0x24, 0x30);
        bytes(0x4C, 0x89, 0x44, 0x24, 0x38, 0x4C, 0x89, 0x4C, 0x24, 0x40);
        bytes(0x48, 0x89, 0x44, 0x24, 0x48, 0x4C, 0x89, 0x54, 0x24, 0x50, 0x4C, 0x89, 0x5C, 0x24, 0x58);
        for (unsigned i = 0; i < 6; ++i)
        {
            bytes(0xF3, 0x0F, 0x7F, 0x84 | (i << 3), 0x24);
            u32(0x60 + 16 * i);
        }
        bytes(0x48, 0x8D, 0x84, 0x24);
        u32(0xC8);
        bytes(0x48, 0x89, 0x44, 0x24, 0x20);
        bytes(0xFF, 0x15);
        rip(&cell->callback);
        for (unsigned i = 0; i < 6; ++i)
        {
            bytes(0xF3, 0x0F, 0x6F, 0x84 | (i << 3), 0x24);
            u32(0x60 + 16 * i);
        }
        bytes(0x48, 0x8B, 0x4C, 0x24, 0x28, 0x48, 0x8B, 0x54, 0x24, 0x30);
        bytes(0x4C, 0x8B, 0x44, 0x24, 0x38, 0x4C, 0x8B, 0x4C, 0x24, 0x40);
        bytes(0x48, 0x8B, 0x44, 0x24, 0x48, 0x4C, 0x8B, 0x54, 0x24, 0x50, 0x4C, 0x8B, 0x5C, 0x24, 0x58);
        bytes(0x48, 0x81, 0xC4);
        u32(0xC8);
        const auto release = used;
        bytes(0xF0, 0xFF, 0x0D);
        rip(const_cast<LONG *>(&cell->active));
        if (used + span + 14 > Page) return false;
        CopyBytes(code + used, original, span);
        used += span;
        bytes(0xFF, 0x25, 0, 0, 0, 0);
        CopyBytes(code + used, &continuation, 8);
        used += 8;
        const auto displacement = static_cast<int32_t>(release - (skip + 4));
        CopyBytes(code + skip, &displacement, 4);
        return ok;
    }
}
