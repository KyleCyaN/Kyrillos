#pragma once
#include "UnlockItemsGate.h"
#include "UnlockItemsTrace.h"

namespace UnlockItems::Detail
{
    inline constexpr uint32_t InvictusBody = 645322909u;
    inline constexpr uint32_t InvictusCamo = 3154206220u;
    inline constexpr uint32_t InvictusTrinket = 462904386u;

    struct EquipPointers
    {
        uintptr_t profileSlot, armorySlot, managerSlot, catalogSlot, enablePrototypeSlot;
    };

    struct PaintChoice
    {
        uint32_t index, id;
        bool active;
    };

    struct EquipChoice
    {
        uint32_t body, mask;
        PaintChoice paint[2];
        bool seeded;
    };

    struct EquipContext
    {
        uintptr_t profile, inventory, armory, row;
        uint32_t classIndex;
    };

    inline EquipPointers g_equipPointers{};
    inline EquipChoice g_equipChoices[64]{};
    inline uintptr_t g_equipProfile = 0;
    inline SRWLOCK g_equipLock = SRWLOCK_INIT;
    inline GateCell *g_equipCells[9]{};
    inline uint32_t g_selectedKillsign = 0;
    inline TraceBuffer g_equipTrace{};

    template<class T>
    inline bool EquipRead(uintptr_t address, T &value)
    {
        SIZE_T n = 0;
        return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(address),
                                            &value, sizeof(value), &n) && n == sizeof(value);
    }

    inline bool EquipPut(uintptr_t address, uint32_t value)
    {
        uint32_t before = 0;
        if (!EquipRead(address, before) || before == value) return false;
        SIZE_T n = 0;
        return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(address),
                                  &value, sizeof(value), &n) && n == sizeof(value);
    }

    struct EquipGuard
    {
        EquipGuard()
        {
            AcquireSRWLockExclusive(&g_equipLock);
        }

        ~EquipGuard()
        {
            ReleaseSRWLockExclusive(&g_equipLock);
        }

        EquipGuard(const EquipGuard &) = delete;

        EquipGuard &operator=(const EquipGuard &) = delete;
    };

    inline void ClearEquipChoices()
    {
        const EquipChoice empty{};
        for (auto &choice: g_equipChoices) choice = empty;
        g_equipProfile = 0;
        g_selectedKillsign = 0;
    }

    inline bool EquipReadContext(EquipContext &c, int wanted = -1)
    {
        uintptr_t bounds[3]{};
        if (!EquipRead(g_equipPointers.profileSlot, c.profile) || !c.profile ||
            c.profile > UINTPTR_MAX - 0x1000 ||
            !EquipRead(g_equipPointers.armorySlot, c.armory) || !c.armory)
            return false;
        c.inventory = c.profile + 0x508;
        if (wanted < 0)
        {
            if (!EquipRead(c.inventory + 128, c.classIndex)) return false;
        } else c.classIndex = static_cast<uint32_t>(wanted);
        if (c.classIndex >= 64 || !EquipRead(c.inventory + 96, bounds) ||
            !bounds[0] || bounds[0] > bounds[1] || bounds[1] > bounds[2] ||
            (bounds[1] - bounds[0]) % 216 || bounds[2] - bounds[0] > 64 * 216 ||
            c.classIndex >= (bounds[1] - bounds[0]) / 216)
            return false;
        c.row = bounds[0] + 216 * c.classIndex;
        return true;
    }

    inline bool EquipGetContext(EquipContext &c, int wanted = -1)
    {
        if (!EquipReadContext(c, wanted)) return false;
        if (g_equipProfile != c.profile)
        {
            ClearEquipChoices();
            g_equipProfile = c.profile;
        }
        return true;
    }

    inline bool EquipMaskExists(const EquipContext &c, uint32_t id)
    {
        uintptr_t bounds[3]{};
        if (!id || !EquipRead(c.armory + 592, bounds) || !bounds[0] ||
            bounds[0] > bounds[1] || bounds[1] > bounds[2] ||
            (bounds[1] - bounds[0]) % 152 || bounds[2] - bounds[0] > MaxItems * 152)
            return false;
        for (uintptr_t row = bounds[0]; row < bounds[1]; row += 152)
        {
            uint32_t candidate = 0;
            if (!EquipRead(row, candidate)) return false;
            if (candidate == id) return true;
        }
        return false;
    }

    inline bool EquipPaintId(const EquipContext &c, uint32_t index, uint32_t &id)
    {
        uintptr_t bounds[3]{};
        return EquipRead(c.armory + 640, bounds) && bounds[0] && bounds[0] <= bounds[1] &&
               bounds[1] <= bounds[2] && (bounds[1] - bounds[0]) % 128 == 0 &&
               bounds[2] - bounds[0] <= MaxItems * 128 && index < (bounds[1] - bounds[0]) / 128 &&
               EquipRead(bounds[0] + 128 * index, id);
    }

    inline void EquipSeed(const EquipContext &c, EquipChoice &choice)
    {
        if (choice.seeded) return;
        uint32_t body = 0, overrideBody = 0, mask = 0, overrideMask = 0;
        if (!EquipRead(c.row + 156, body) || !EquipRead(c.row + 176, overrideBody) ||
            !EquipRead(c.row + 160, mask) || !EquipRead(c.row + 180, overrideMask))
            return;
        if ((overrideBody ? overrideBody : body) == InvictusBody) choice.body = InvictusBody;
        const auto effectiveMask = overrideMask ? overrideMask : mask;
        if (EquipMaskExists(c, effectiveMask)) choice.mask = effectiveMask;
        for (unsigned slot = 0; slot < 2; ++slot)
        {
            uint32_t index = 0, id = 0;
            if (EquipRead(c.row + 28 + 40 * slot, index) && EquipPaintId(c, index, id) &&
                (id == InvictusCamo || id == InvictusTrinket))
                choice.paint[slot] = {index, id, true};
        }
        choice.seeded = true;
    }

    inline bool EquipOwnManager(uintptr_t manager, int id)
    {
        uintptr_t current = 0;
        int own = -1;
        return id >= 0 && EquipRead(g_equipPointers.managerSlot, current) && current == manager &&
               EquipRead(manager + 5576, own) && own == id;
    }

    inline bool EquipHashText(uintptr_t text, uint32_t &hash)
    {
        if (!text || text > UINTPTR_MAX - 128) return false;
        hash = 2166136261u;
        for (unsigned i = 0; i < 128; ++i)
        {
            char ch = 0;
            if (!EquipRead(text + i, ch)) return false;
            if (!ch) return i != 0;
            hash = (hash ^ static_cast<uint32_t>(static_cast<int32_t>(ch))) * 16777619u;
        }
        return false;
    }

    inline bool EquipKillsignExists(uint32_t id)
    {
        uintptr_t catalog = 0, rows = 0;
        uint32_t count = 0;
        if (!id || !EquipRead(g_equipPointers.catalogSlot, catalog) || !catalog ||
            !EquipRead(catalog + 424, count) || !count || count > MaxItems ||
            !EquipRead(catalog + 432, rows) || !rows || rows > UINTPTR_MAX - 96 * MaxItems)
            return false;
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t candidate = 0;
            if (!EquipRead(rows + 96 * i + 32, candidate)) return false;
            if (candidate == id) return true;
        }
        return false;
    }

    inline uint32_t EquipSelectedKillsign(const EquipContext &c)
    {
        if (g_equipProfile == c.profile && g_selectedKillsign && EquipKillsignExists(g_selectedKillsign)) return
                g_selectedKillsign;
        struct NativeName
        {
            BYTE data[16];
            uint64_t size, capacity;
        } name{};
        const auto address = c.profile + 2048;
        if (!EquipRead(address, name) || !name.size || name.size >= 128 || name.capacity < name.size ||
            (name.capacity < 16 && name.size >= 16))
            return 0;
        uintptr_t text = address;
        if (name.capacity >= 16) CopyBytes(&text, name.data, sizeof(text));
        uint32_t hash = 0;
        if (!EquipHashText(text, hash) || !EquipKillsignExists(hash)) return 0;
        return hash;
    }

    inline uintptr_t EquipOwnProfile(uintptr_t manager)
    {
        int own = -1;
        if (!EquipRead(manager + 5576, own) || !EquipOwnManager(manager, own)) return 0;
        for (unsigned i = 0; i < 128; ++i)
        {
            int16_t id = -1;
            if (!EquipRead(manager + 480 + 40 * i, id)) return 0;
            if (id == own)
            {
                uintptr_t profile = 0;
                return EquipRead(manager + 488 + 40 * i, profile) ? profile : 0;
            }
        }
        return 0;
    }

    // All callers hold EquipGuard. Probes take a stable external snapshot using
    // sequence; no callback performs I/O or changes native state for tracing.
    inline TraceFields EquipTraceFields(uintptr_t equipment, uintptr_t killsign = 0)
    {
        TraceFields f{};
        if (equipment && equipment <= UINTPTR_MAX - 192)
        {
            if (EquipRead(equipment + 28, f.paint0) && EquipRead(equipment + 76, f.paint1)) f.present |= 1;
            if (EquipRead(equipment + 108, f.bodyBase) && EquipRead(equipment + 128, f.bodyOverride)) f.present |= 2;
            if (EquipRead(equipment + 112, f.maskBase) && EquipRead(equipment + 132, f.maskOverride)) f.present |= 4;
        }
        if (killsign && EquipRead(killsign, f.killsign)) f.present |= 8;
        return f;
    }

    inline TraceFields EquipTraceWanted(const EquipContext &c)
    {
        TraceFields f{};
        if (EquipRead(c.row + 28, f.paint0) && EquipRead(c.row + 68, f.paint1)) f.present |= 1;
        if (EquipRead(c.row + 156, f.bodyBase) && EquipRead(c.row + 176, f.bodyOverride)) f.present |= 2;
        if (EquipRead(c.row + 160, f.maskBase) && EquipRead(c.row + 180, f.maskOverride)) f.present |= 4;
        if (g_equipProfile == c.profile)
        {
            const auto &choice = g_equipChoices[c.classIndex];
            if (choice.body)
            {
                f.bodyBase = choice.body;
                f.bodyOverride = 0;
                f.present |= 2;
            }
            if (choice.mask)
            {
                f.maskBase = choice.mask;
                f.maskOverride = 0;
                f.present |= 4;
            }
            if (choice.paint[0].active) f.paint0 = choice.paint[0].index;
            if (choice.paint[1].active) f.paint1 = choice.paint[1].index;
        }
        f.killsign = EquipSelectedKillsign(c);
        if (f.killsign) f.present |= 8;
        return f;
    }

    inline void EquipTrace(TraceStage stage, uintptr_t manager, int id, const EquipContext &c,
                           uintptr_t equipment, uintptr_t killsign = 0)
    {
        TraceRecord record{};
        record.tick = GetTickCount();
        record.stage = static_cast<uint32_t>(stage);
        record.networkId = static_cast<uint32_t>(id);
        record.classIndex = c.classIndex;
        record.authority = UINT32_MAX;
        uintptr_t session = 0;
        BYTE flag = 0;
        if (EquipRead(manager + 16, session) && session && EquipRead(session + 516, flag))
            record.authority = flag;
        record.wanted = EquipTraceWanted(c);
        record.native = EquipTraceFields(equipment, killsign);
        InterlockedIncrement(&g_equipTrace.sequence);
        const auto count = g_equipTrace.count;
        record.event = count + 1;
        g_equipTrace.records[count % TraceCapacity] = record;
        g_equipTrace.count = count + 1;
        InterlockedIncrement(&g_equipTrace.sequence);
    }

    // Passive input observers. Serializer input != successful transport send
    // and != authority acceptance. Exact Win64 entry stack, not callback RSP.
    inline void __fastcall EquipObserveSerializer(uintptr_t, uintptr_t, uintptr_t id,
                                                  uintptr_t, uintptr_t entryStack)
    {
        const EquipGuard guard;
        uintptr_t manager = 0, equipment = 0;
        BYTE cls = 255;
        EquipContext c{};
        const auto networkId = static_cast<int16_t>(id);
        if (!EquipRead(g_equipPointers.managerSlot, manager) || !manager ||
            !EquipOwnManager(manager, networkId) ||
            !EquipRead(entryStack + 0x58, equipment) || // native arg11
            !EquipRead(entryStack + 0x70, cls) || // native arg14
            !EquipReadContext(c, cls))
            return;
        EquipTrace(TraceStage::Serializer32Input, manager, networkId, c, equipment, entryStack + 0x78);
    }

    inline void __fastcall EquipObserveObjectSerializer(uintptr_t message, uintptr_t,
                                                        uintptr_t, uintptr_t, uintptr_t)
    {
        const EquipGuard guard;
        uintptr_t manager = 0;
        int16_t id = -1;
        BYTE cls = 255;
        EquipContext c{};
        if (!message || message > UINTPTR_MAX - 400 ||
            !EquipRead(g_equipPointers.managerSlot, manager) || !manager ||
            !EquipRead(message + 16, id) || !EquipOwnManager(manager, id) ||
            !EquipRead(message + 45, cls) || !EquipReadContext(c, cls))
            return;
        EquipTrace(TraceStage::ObjectSerializer32Input, manager, id, c, message + 48, message + 272);
    }

    // TMp equipment: two 48-byte slots; appearance base starts +104, overrides +124.
    // +96 is GRENADE, not weapon camo. Paint/camo uses slot +28;
    // a separate charm definition occupies +32 (Armory+752, not the paint catalog).
    inline bool EquipApply(const EquipContext &c, EquipChoice &choice, uintptr_t equipment)
    {
        if (!equipment || equipment > UINTPTR_MAX - 192) return false;
        bool changed = false;
        if (choice.body)
        {
            changed |= EquipPut(equipment + 108, choice.body);
            changed |= EquipPut(equipment + 128, 0);
        }
        if (choice.mask && EquipMaskExists(c, choice.mask))
        {
            changed |= EquipPut(equipment + 112, choice.mask);
            changed |= EquipPut(equipment + 132, 0);
        }
        for (unsigned slot = 0; slot < 2; ++slot)
        {
            const auto &paint = choice.paint[slot];
            uint32_t id = 0, sourceWeapon = 0, destinationWeapon = 0;
            if (!paint.active || !EquipPaintId(c, paint.index, id) || id != paint.id ||
                !EquipRead(c.row + 24 + 40 * slot, sourceWeapon) ||
                !EquipRead(equipment + 24 + 48 * slot, destinationWeapon) ||
                ((sourceWeapon ^ destinationWeapon) & 0xFFF00000u))
                continue;
            changed |= EquipPut(equipment + 28 + 48 * slot, paint.index);
        }
        return changed;
    }

    inline void EquipChanged(unsigned hook, bool changed)
    {
        if (changed && g_equipCells[hook])
            InterlockedIncrement(&g_equipCells[hook]->changed);
    }

    // Called before native functions, on the same game thread; no polling writes.
    inline void __fastcall EquipCaptureAppearance(uintptr_t inventory, uintptr_t category,
                                                  uintptr_t id, uintptr_t, uintptr_t)
    {
        const EquipGuard guard;
        EquipContext c{};
        if (!EquipGetContext(c) || inventory != c.inventory) return;
        auto &choice = g_equipChoices[c.classIndex];
        EquipSeed(c, choice);
        if (category == 1) choice.body = static_cast<uint32_t>(id) == InvictusBody ? InvictusBody : 0;
        else if (category == 2 && EquipMaskExists(c, static_cast<uint32_t>(id)))
            choice.mask = static_cast<uint32_t>(id);
        else return;
        EquipChanged(0, true);
    }

    inline void __fastcall EquipCapturePaint(uintptr_t inventory, uintptr_t slot,
                                             uintptr_t, uintptr_t, uintptr_t)
    {
        const EquipGuard guard;
        EquipContext c{};
        uint32_t index = 0, id = 0;
        if (slot >= 2 || !EquipGetContext(c) || inventory != c.inventory ||
            !EquipRead(c.inventory + 324, index) || !EquipPaintId(c, index, id))
            return;
        auto &choice = g_equipChoices[c.classIndex];
        EquipSeed(c, choice);
        choice.paint[slot] = {index, id, id == InvictusCamo || id == InvictusTrinket};
        EquipChanged(1, true);
    }

    inline void __fastcall EquipBeforeEnable(uintptr_t manager, uintptr_t id,
                                             uintptr_t, uintptr_t, uintptr_t entryStack)
    {
        const EquipGuard guard;
        EquipContext c{};
        uintptr_t equipment = 0;
        if (!EquipOwnManager(manager, static_cast<int>(id)) || !EquipGetContext(c) ||
            !EquipRead(entryStack + 0x50, equipment))
            return; // tenth Win64 argument
        auto &choice = g_equipChoices[c.classIndex];
        EquipSeed(c, choice);
        bool changed = EquipApply(c, choice, equipment);
        const auto killsign = EquipSelectedKillsign(c);
        if (killsign)
        {
            changed |= EquipPut(entryStack + 0x70, killsign); // fourteenth Win64 argument
            const auto profile = EquipOwnProfile(manager);
            if (profile) changed |= EquipPut(profile + 352, killsign);
        }
        EquipTrace(TraceStage::Build32AfterLocalPatch, manager, static_cast<int>(id), c, equipment, entryStack + 0x70);
        EquipChanged(2, changed);
    }

    inline void __fastcall EquipBeforeReceive(uintptr_t manager, uintptr_t message,
                                              uintptr_t, uintptr_t, uintptr_t)
    {
        const EquipGuard guard;
        int16_t id = -1;
        BYTE cls = 255;
        EquipContext c{};
        if (!EquipRead(message + 16, id) || !EquipOwnManager(manager, id) ||
            !EquipRead(message + 216, cls) || !EquipGetContext(c, cls))
            return;
        EquipTrace(TraceStage::Received64BeforeLocalPatch, manager, id, c, message + 24);
        auto &choice = g_equipChoices[c.classIndex];
        EquipSeed(c, choice);
        EquipChanged(3, EquipApply(c, choice, message + 24));
    }

    inline void __fastcall EquipBeforeSend(uintptr_t manager, uintptr_t id,
                                           uintptr_t equipment, uintptr_t cls, uintptr_t)
    {
        const EquipGuard guard;
        EquipContext c{};
        if (!EquipOwnManager(manager, static_cast<int16_t>(id)) ||
            !EquipGetContext(c, static_cast<BYTE>(cls)))
            return;
        auto &choice = g_equipChoices[c.classIndex];
        EquipSeed(c, choice);
        EquipChanged(4, EquipApply(c, choice, equipment));
    }

    inline void __fastcall EquipBeforeCopy(uintptr_t destination, uintptr_t source,
                                           uintptr_t, uintptr_t, uintptr_t)
    {
        const EquipGuard guard;
        EquipContext c{};
        uintptr_t manager = 0;
        if (!EquipRead(g_equipPointers.managerSlot, manager) || !manager) return;
        const auto profile = EquipOwnProfile(manager);
        if (!profile || destination != profile + 8 || !EquipGetContext(c)) return;
        uintptr_t prototype = 0;
        int16_t id = -1;
        bool native32 = false;
        if (EquipRead(g_equipPointers.enablePrototypeSlot, prototype) && prototype &&
            source == prototype + 48 && EquipRead(prototype + 16, id) && EquipOwnManager(manager, id))
        {
            native32 = true;
            // Preserve original deserialized values BEFORE EquipApply or killsign replacement.
            BYTE receivedClass = 255;
            EquipContext received{};
            if (EquipRead(prototype + 45, receivedClass) && EquipReadContext(received, receivedClass))
                EquipTrace(TraceStage::Received32BeforeLocalPatch, manager, id, received, source, prototype + 272);
        }
        auto &choice = g_equipChoices[c.classIndex];
        EquipSeed(c, choice);
        bool changed = EquipApply(c, choice, source);
        if (native32)
        {
            const auto killsign = EquipSelectedKillsign(c);
            if (killsign) changed |= EquipPut(prototype + 272, killsign);
        }
        EquipChanged(5, changed);
    }

    inline void __fastcall EquipCaptureKillsign(uintptr_t profile, uintptr_t name,
                                                uintptr_t, uintptr_t, uintptr_t)
    {
        const EquipGuard guard;
        EquipContext c{};
        uint32_t id = 0;
        if (!EquipGetContext(c) || c.profile != profile || !EquipHashText(name, id) || !EquipKillsignExists(id)) return;
        g_selectedKillsign = id;
        EquipChanged(6, true);
    }
}
