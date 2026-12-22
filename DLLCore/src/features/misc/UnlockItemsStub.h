#pragma once
#include <Windows.h>
#include <stddef.h>
#include <stdint.h>

namespace UnlockItems::Detail
{
    inline constexpr size_t MaxItems = 4096;
    inline constexpr size_t Page = 0x1000;

    constexpr uint32_t HashName(const char *text, uint32_t value = 2166136261u)
    {
        for (; *text; ++text) value = (value ^ static_cast<uint32_t>(static_cast<int32_t>(*text))) * 16777619u;
        return value;
    }

    static_assert(HashName("CAMO43") == 3154206220u &&
                  HashName("bodycamo_tournament") == 645322909u &&
                  HashName("trinket_tournament") == 462904386u);

    struct Snapshot
    {
        uintptr_t inventory;
        uint32_t count, reserved;
        uint32_t ids[MaxItems];
    };

    struct Cell
    {
        volatile LONG enabled, queries, overrides;
        LONG reserved;
        Snapshot *volatile snapshot;
        void *trampoline;
    };

    static_assert(offsetof(Snapshot, ids) == 16 && offsetof(Cell, snapshot) == 16 &&
                  offsetof(Cell, trampoline) == 24 && sizeof(void *) == 8);

    inline void CopyBytes(void *destination, const void *source, size_t count)
    {
        auto *out = static_cast<BYTE *>(destination);
        const auto *in = static_cast<const BYTE *>(source);
        for (size_t i = 0; i < count; ++i) out[i] = in[i];
    }

    inline bool EqualBytes(const void *lhs, const void *rhs, size_t count)
    {
        const auto *a = static_cast<const BYTE *>(lhs), *b = static_cast<const BYTE *>(rhs);
        for (size_t i = 0; i < count; ++i) if (a[i] != b[i]) return false;
        return true;
    }

    // Retained native code calls only the original game trampoline. No call or
    // data reference points into the unloadable DLL. Published snapshots are immutable.
    inline bool BuildStub(BYTE *code, Cell *cell, const BYTE *original,
                          size_t span, uintptr_t continuation, bool booleanResult)
    {
        if (!code || !cell || !original || span < 5 || span > 16) return false;
        size_t used = 0;
        bool ok = true;
        auto bytes = [&]<typename... Values>(Values... data)
        {
            const BYTE values[] = {static_cast<BYTE>(data)...};
            if (used + sizeof...(Values) > Page)
            {
                ok = false;
                return;
            }
            for (const auto b: values) code[used++] = b;
        };
        auto u32 = [&](uint32_t value)
        {
            if (used + sizeof(value) > Page)
            {
                ok = false;
                return;
            }
            CopyBytes(code + used, &value, sizeof(value));
            used += sizeof(value);
        };
        auto rip = [&](const void *p, size_t trailing = 0)
        {
            const auto distance = reinterpret_cast<intptr_t>(p) -
                                  reinterpret_cast<intptr_t>(code + used + 4 + trailing);
            if (distance < INT32_MIN || distance > INT32_MAX) ok = false;
            u32(static_cast<uint32_t>(distance));
        };
        auto branch = [&](BYTE condition)
        {
            bytes(0x0F, condition);
            const auto slot = used;
            u32(0);
            return slot;
        };
        auto fix = [&](size_t slot, size_t destination)
        {
            const auto value = static_cast<int32_t>(destination) - static_cast<int32_t>(slot + 4);
            CopyBytes(code + slot, &value, sizeof(value));
        };
        bytes(0xF0, 0xFF, 0x05);
        rip(const_cast<LONG *>(&cell->queries));
        bytes(0x83, 0x3D);
        rip(const_cast<LONG *>(&cell->enabled), 1);
        bytes(0);
        const auto off = branch(0x84);
        // Windows x64: entry RSP % 16 == 8; reserve 32-byte shadow + saved args.
        bytes(0x48, 0x83, 0xEC, 0x38, 0x48, 0x89, 0x4C, 0x24, 0x20, 0x89, 0x54, 0x24, 0x28);
        bytes(0xFF, 0x15);
        rip(&cell->trampoline);
        bytes(0x48, 0x8B, 0x4C, 0x24, 0x20, 0x8B, 0x54, 0x24, 0x28, 0x48, 0x83, 0xC4, 0x38);
        if (booleanResult) bytes(0x84, 0xC0);
        else bytes(0x85, 0xC0);
        const auto owned = branch(0x85); // Preserve every original nonzero result, including errors.
        bytes(0x4C, 0x8B, 0x15);
        rip(const_cast<Snapshot **>(&cell->snapshot));
        bytes(0x4D, 0x85, 0xD2);
        const auto empty = branch(0x84);
        bytes(0x49, 0x3B, 0x0A);
        const auto otherProfile = branch(0x85);
        bytes(0x45, 0x33, 0xC0, 0x45, 0x8B, 0x4A, 0x08); // low=0, high=count
        const auto loop = used;
        bytes(0x45, 0x3B, 0xC1);
        const auto absent = branch(0x83);
        bytes(0x45, 0x8B, 0xD9, 0x45, 0x2B, 0xD8, 0x41, 0xD1, 0xEB, 0x45, 0x03, 0xD8);
        bytes(0x43, 0x3B, 0x54, 0x9A, 0x10); // cmp edx,[r10+r11*4+16]
        const auto match = branch(0x84), lower = branch(0x82);
        bytes(0x45, 0x8D, 0x43, 0x01, 0xE9);
        const auto againHigh = used;
        u32(0);
        fix(againHigh, loop);
        const auto lowerLabel = used;
        bytes(0x45, 0x8B, 0xCB, 0xE9);
        const auto againLow = used;
        u32(0);
        fix(againLow, loop);
        const auto found = used;
        bytes(0xB8, 1, 0, 0, 0);
        bytes(0xF0, 0xFF, 0x05);
        rip(const_cast<LONG *>(&cell->overrides));
        const auto done = used;
        bytes(0xC3);
        const auto fallback = used;
        if (used + span + 14 > Page) return false;
        CopyBytes(code + used, original, span);
        used += span;
        bytes(0xFF, 0x25, 0, 0, 0, 0);
        CopyBytes(code + used, &continuation, sizeof(continuation));
        used += sizeof(continuation);
        fix(off, fallback);
        fix(owned, done);
        fix(empty, done);
        fix(otherProfile, done);
        fix(absent, done);
        fix(match, found);
        fix(lower, lowerLabel);
        return ok;
    }
}
