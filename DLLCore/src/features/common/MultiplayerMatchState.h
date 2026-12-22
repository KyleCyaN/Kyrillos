#pragma once
#include <stddef.h>
#include <stdint.h>

// Read-only mirror of the IDA-confirmed match/state-stack layout. No native
// game calls, allocations, cached actors, or mutable function-local statics.
namespace MultiplayerMatchState
{
    inline bool SameBytes(const void *a, const void *b, size_t count)
    {
        const auto *x = static_cast<const unsigned char *>(a);
        const auto *y = static_cast<const unsigned char *>(b);
        for (size_t i = 0; i < count; ++i) if (x[i] != y[i]) return false;
        return true;
    }

    struct Snapshot
    {
        uintptr_t manager = 0;
        uintptr_t session = 0;
        uintptr_t game = 0;
        uint32_t phase = 0;
        bool modeKnown = false;
        bool multiplayer = false;
        bool active = false;
    };

    template<class Reader>
    bool ReadBytes(Reader &read, uintptr_t base, uintptr_t offset,
                   void *out, size_t size)
    {
        constexpr uintptr_t maximum = 0x7FFFFFFFFFFFULL;
        return base >= 0x10000 && base < maximum && offset <= maximum - base &&
               size <= maximum - (base + offset) &&
               read(base + offset, out, size);
    }

    template<class Reader, class T>
    bool ReadField(Reader &read, uintptr_t base, uintptr_t offset, T &out)
    {
        return ReadBytes(read, base, offset, &out, sizeof(out));
    }

    template<class Reader>
    bool ReadTerminal(Reader &read, uintptr_t manager, bool &ended)
    {
        uint32_t mode = 0, substate = 0;
        ended = true; // A failed/unknown read never becomes permission to act.
        if (!ReadField(read, manager, 0x1870, mode)) return false;
        if (mode == 10)
        {
            // Multiplayer_IsRoundOrMatchEnded, RVA0x812370, mode10 branch.
            uintptr_t progress = 0, begin = 0, end = 0;
            int32_t count = 0;
            if (!ReadField(read, manager, 0xB250, progress) ||
                !ReadField(read, progress, 0xBC, count))
                return false;
            if (count <= 0)
            {
                ended = false;
                return true;
            }
            if (!ReadField(read, progress, 0xC0, begin) ||
                !ReadField(read, progress, 0xC8, end) || end < begin)
                return false;
            ended = static_cast<uintptr_t>(count) >= end - begin;
            return true;
        }
        if (!ReadField(read, manager, 0x19A0, substate)) return false;
        if (substate == 1)
        {
            ended = false;
            return true;
        }
        uint8_t terminal = 0;
        if (!ReadField(read, manager, 0x199C, terminal)) return false;
        ended = terminal != 0;
        return true;
    }

    template<class Reader>
    Snapshot Capture(Reader &read, uintptr_t managerSlot, uintptr_t gameSlot)
    {
        Snapshot result;
        uint8_t multiplayer = 0;
        if (!ReadField(read, managerSlot, 0, result.manager) ||
            !ReadField(read, result.manager, 0xBC, multiplayer) || multiplayer > 1)
            return result;
        result.modeKnown = true;
        result.multiplayer = multiplayer == 1;
        if (!result.multiplayer) return result; // Campaign ESP keeps its own path.
        if (!ReadField(read, result.manager, 0x1E08, result.phase) || result.phase != 3)
            return result; // Reset, waiting, countdown, results and handoff all block.
        bool terminal = true;
        if (!ReadField(read, result.manager, 0x10, result.session) || !result.session ||
            !ReadTerminal(read, result.manager, terminal) || terminal ||
            !ReadField(read, gameSlot, 0, result.game))
            return result;

        // gxGameState stack: game+0x388, slots+0x60, last occupied index+0x168.
        // The bounded slot array ends immediately before that index field.
        constexpr uintptr_t stackOffset = 0x388;
        constexpr uintptr_t slotsOffset = stackOffset + 0x60;
        constexpr uintptr_t indexOffset = stackOffset + 0x168;
        constexpr int capacity = (0x168 - 0x60) / sizeof(uintptr_t);
        int32_t last = -1;
        uintptr_t states[capacity] = {}, statesAfter[capacity] = {};
        if (!ReadField(read, result.game, indexOffset, last) ||
            last < 0 || last >= capacity)
            return result;
        const size_t bytes = static_cast<size_t>(last + 1) * sizeof(uintptr_t);
        if (!ReadBytes(read, result.game, slotsOffset, states, bytes)) return result;
        bool ingame = false;
        for (int i = 0; i <= last; ++i)
        {
            uintptr_t table = 0, predicate = 0;
            uint8_t code[7] = {};
            if (!ReadField(read, states[i], 0, table) ||
                !ReadField(read, table, 8, predicate) ||
                !ReadBytes(read, predicate, 0, code, sizeof(code)))
                return result;
            // Verified bytes, not calls through foreign vtables on the render thread:
            // cmp edx,imm8; setz al; ret. GS_InGame uses2, GS_EndMultiplayer uses13.
            if (code[0] == 0x83 && code[1] == 0xFA && code[3] == 0x0F &&
                code[4] == 0x94 && code[5] == 0xC0 && code[6] == 0xC3)
            {
                if (code[2] == 13) return result;
                if (code[2] == 2) ingame = true;
            }
        }
        if (!ingame) return result;

        // Discard mixed snapshots during disconnect, stack push/pop or phase change.
        uintptr_t managerAfter = 0, sessionAfter = 0, gameAfter = 0;
        uint8_t modeAfter = 0;
        uint32_t phaseAfter = 0;
        int32_t lastAfter = -1;
        bool terminalAfter = true;
        if (!ReadField(read, managerSlot, 0, managerAfter) || managerAfter != result.manager ||
            !ReadField(read, gameSlot, 0, gameAfter) || gameAfter != result.game ||
            !ReadField(read, result.manager, 0xBC, modeAfter) || modeAfter != 1 ||
            !ReadField(read, result.manager, 0x10, sessionAfter) || sessionAfter != result.session ||
            !ReadField(read, result.manager, 0x1E08, phaseAfter) || phaseAfter != 3 ||
            !ReadTerminal(read, result.manager, terminalAfter) || terminalAfter ||
            !ReadField(read, result.game, indexOffset, lastAfter) || lastAfter != last ||
            !ReadBytes(read, result.game, slotsOffset, statesAfter, bytes) ||
            !SameBytes(states, statesAfter, bytes) ||
            !ReadField(read, managerSlot, 0, managerAfter) || managerAfter != result.manager ||
            !ReadField(read, gameSlot, 0, gameAfter) || gameAfter != result.game ||
            !ReadField(read, result.manager, 0x1E08, phaseAfter) || phaseAfter != 3)
            return result;
        result.active = true;
        return result;
    }
} // namespace MultiplayerMatchState
