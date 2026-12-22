#pragma once
#include "../../memory.h"
#include <Windows.h>
#include <stdint.h>

// Native RPM formula: Weapon_ComputeNominalRateOfFireRPM (IDA RVA 0x1CD540).
// Read-only first-person Shoot/Pump/Reload resource data and current effective
// playback rate. No hardcoded weapon RPM, animation/rate/ammo writes or packets.
namespace AutoTriggerCadence
{
    static bool Add(uintptr_t base, SIZE_T offset, uintptr_t &out)
    {
        if (!base || offset > UINTPTR_MAX - base) return false;
        out = base + offset;
        return true;
    }

    template<typename T>
    static bool Field(uintptr_t base, SIZE_T offset, T &out)
    {
        uintptr_t address = 0x00;
        return Add(base, offset, address) &&
               Memory::ReadMemoryBlock(address, &out, sizeof(out)) == sizeof(out);
    }

    static bool FinitePositive(float value)
    {
        uint32_t bits = 0x00;
        CopyMemory(&bits, &value, sizeof(bits));
        return (bits & 0x7F800000u) != 0x7F800000u && value > 0.0f;
    }

    static bool ReadString(uintptr_t string, char (&name)[128])
    {
        uintptr_t data = 0x00;
        uint64_t length = 0x00, capacity = 0x00;
        if (!Field(string, 0x10, length) || !Field(string, 0x18, capacity) ||
            length >= sizeof(name) || capacity < length)
            return false;
        data = string;
        if (capacity >= 0x10 && !Field(string, 0x00, data)) return false;
        if (length && Memory::ReadMemoryBlock(data, name, static_cast<SIZE_T>(length)) != length)
            return false;
        for (SIZE_T i = 0x00; i < length; ++i) if (!name[i]) return false;
        name[length] = '\0';
        return true;
    }

    static bool ReadName(uintptr_t animation, char (&name)[128])
    {
        uintptr_t string = 0x00;
        return Add(animation, 0x08, string) && ReadString(string, name) && name[0x00];
    }

    static bool CompareName(uintptr_t stored, const char (&name)[128], int &order)
    {
        for (SIZE_T i = 0x00; i < sizeof(name); ++i)
        {
            unsigned char byte = 0x00;
            if (!Field(stored, i, byte)) return false;
            const unsigned char wanted = static_cast<unsigned char>(name[i]);
            if (byte != wanted || !wanted)
            {
                order = byte < wanted ? -1 : byte > wanted ? 1 : 0x00;
                return true;
            }
        }
        return false;
    }

    static bool ClipSpanAt(uintptr_t entry, double &span)
    {
        int32_t begin = 0x00, end = 0x00;
        if (!Field(entry, 0x08, begin) || !Field(entry, 0x0C, end) ||
            begin < 0x00 || end < begin || static_cast<int64_t>(end) - begin > 60000)
            return false;
        span = static_cast<double>(end) - begin;
        return true; // Native resources may contain a valid zero-duration clip.
    }

    static bool ClipSpan(uintptr_t table, uint32_t count, const char (&name)[128],
                         bool namesMayBeUnsorted, double &span)
    {
        if (!count || count > 0x10000) return false;
        if (namesMayBeUnsorted)
        {
            // NoPump clears four bytes in place. Lexicographic table order is no longer
            // reliable, even when the requested Shoot/Reload name itself is unchanged.
            for (uint32_t i = 0x00; i < count; ++i)
            {
                uintptr_t entry = 0x00, stored = 0x00;
                int order = 0x00;
                if (!Add(table, static_cast<SIZE_T>(i) * 0x18, entry) ||
                    !Field(entry, 0x00, stored) || !CompareName(stored, name, order))
                    return false;
                if (!order) return ClipSpanAt(entry, span);
            }
            return false;
        }
        uint32_t low = 0x00, high = count;
        while (low < high)
        {
            const uint32_t middle = low + (high - low) / 0x02;
            uintptr_t entry = 0x00, stored = 0x00;
            int order = 0x00;
            if (!Add(table, static_cast<SIZE_T>(middle) * 0x18, entry) ||
                !Field(entry, 0x00, stored) || !CompareName(stored, name, order))
                return false;
            if (order < 0x00) low = middle + 0x01;
            else high = middle;
        }
        if (low >= count) return false;
        uintptr_t entry = 0x00, stored = 0x00;
        int order = 0x00;
        return Add(table, static_cast<SIZE_T>(low) * 0x18, entry) &&
               Field(entry, 0x00, stored) && CompareName(stored, name, order) && !order &&
               ClipSpanAt(entry, span);
    }

    struct AnimationLayout
    {
        uintptr_t states, clips;
        SIZE_T stateCount;
        uint32_t clipCount;
    };

    struct FireRate
    {
        double rpm, intervalMs;
        DWORD minimumMs;
    };

    static bool FinitePositiveDouble(double value)
    {
        uint64_t bits = 0x00;
        CopyMemory(&bits, &value, sizeof(bits));
        return (bits & 0x7FF0000000000000ull) != 0x7FF0000000000000ull && value > 0.0;
    }

    static bool RpmToMilliseconds(double rpm, DWORD &milliseconds)
    {
        milliseconds = 0x00;
        if (!FinitePositiveDouble(rpm)) return false;
        const double period = 60000.0 / rpm;
        if (!(period >= 1.0 && period <= 120000.0)) return false;
        DWORD rounded = static_cast<DWORD>(period);
        if (static_cast<double>(rounded) < period) ++rounded;
        milliseconds = rounded; // Ceil only: no fixed +1ms or 15ms firing penalty.
        return true;
    }

    static bool ComputeFireRate(double shoot, double pump, int burstCount,
                                double reload, float playback, FireRate &rate,
                                DWORD minimumMs = 0x00)
    {
        rate = {};
        if (!(shoot >= 0.0 && shoot <= 60000.0) || !FinitePositive(playback) ||
            minimumMs > 120000 ||
            !(pump >= 0.0 && pump <= 60000.0) ||
            !(reload >= 0.0 && reload <= 60000.0))
            return false;
        if (burstCount < 0x01) burstCount = 0x01; // Same clamp as native RPM helper.
        const double cycle = shoot / static_cast<double>(playback);
        rate.intervalMs = cycle + pump / static_cast<double>(burstCount) + reload;
        if (rate.intervalMs < static_cast<double>(minimumMs)) rate.intervalMs = minimumMs;
        if (!(rate.intervalMs >= 1.0 && rate.intervalMs <= 120000.0)) return false;
        rate.rpm = 60000.0 / rate.intervalMs;
        if (!RpmToMilliseconds(rate.rpm, rate.minimumMs)) return false;
        // Reciprocal floating-point rounding must not shorten the original cycle.
        if (static_cast<double>(rate.minimumMs) < rate.intervalMs) ++rate.minimumMs;
        return true;
    }

    static bool ReadLayout(uintptr_t controller, AnimationLayout &layout)
    {
        layout = {};
        uintptr_t definition = 0x00, statesEnd = 0x00;
        uintptr_t component = 0x00, binding = 0x00, resource = 0x00;
        uintptr_t root = 0x00, data = 0x00, blob = 0x00, header = 0x00;
        uint32_t layers = 0x00;
        int32_t relative = 0x00;
        if (!Field(controller, 0x190, definition) ||
            !Field(definition, 0x40, layout.states) || !Field(definition, 0x48, statesEnd) ||
            statesEnd <= layout.states || (statesEnd - layout.states) % 0x88 != 0x00 ||
            (statesEnd - layout.states) / 0x88 > 0x1000 ||
            !Field(controller, 0x198, component) || !Field(component, 0x28, layers) ||
            !layers || layers > 0x40 || !Field(component, 0x30, binding) ||
            !Field(binding, 0x88, resource) || !Field(resource, 0x00, root) ||
            !Field(root, 0x58, data) || !Field(data, 0x28, blob) || !Add(blob, 0x54, header) ||
            !Field(header, 0x00, layout.clipCount) || !layout.clipCount || layout.clipCount > 0x10000 ||
            !Field(header, 0x04, relative))
            return false;
        const int64_t displacement = static_cast<int64_t>(relative) + 0x04;
        if (displacement < 0x00)
        {
            const uint64_t distance = static_cast<uint64_t>(-displacement);
            if (distance >= header) return false;
            layout.clips = header - distance;
        } else if (!Add(header, static_cast<SIZE_T>(displacement), layout.clips)) return false;
        layout.stateCount = (statesEnd - layout.states) / 0x88;
        return true;
    }

    static unsigned char FoldAscii(unsigned char value)
    {
        return value >= 'A' && value <= 'Z' ? static_cast<unsigned char>(value + ('a' - 'A')) : value;
    }

    static bool EqualStateName(const char (&stored)[128], const char *wanted)
    {
        for (SIZE_T i = 0x00; i < sizeof(stored); ++i)
        {
            if (FoldAscii(static_cast<unsigned char>(stored[i])) !=
                FoldAscii(static_cast<unsigned char>(wanted[i])))
                return false;
            if (!stored[i]) return true;
        }
        return false;
    }

    static bool FindState(const AnimationLayout &layout, const char *name, int &state)
    {
        state = -0x01;
        for (SIZE_T i = 0x00; i < layout.stateCount; ++i)
        {
            uintptr_t entry = 0x00, string = 0x00;
            char stored[128] = {};
            if (!Add(layout.states, i * 0x88, entry) || !Add(entry, 0x30, string) ||
                !ReadString(string, stored))
                return false;
            if (EqualStateName(stored, name))
            {
                state = static_cast<int>(i);
                return true;
            }
        }
        return true; // A missing optional state is different from an unreadable graph.
    }

    static bool FirstVariant(const AnimationLayout &layout, int state, uintptr_t &variant)
    {
        variant = 0x00;
        if (state < 0x00) return true;
        if (static_cast<SIZE_T>(state) >= layout.stateCount) return false;
        uintptr_t entry = 0x00, begin = 0x00, end = 0x00;
        if (!Add(layout.states, static_cast<SIZE_T>(state) * 0x88, entry) ||
            !Field(entry, 0x08, begin) || !Field(entry, 0x10, end) || end < begin ||
            (end - begin) % 0xB0 != 0x00 || (end - begin) / 0xB0 > 0x40)
            return false;
        if (end != begin)
        {
            if (!begin) return false;
            variant = begin;
        }
        return true;
    }

    static bool StateSpan(const AnimationLayout &layout, int state, bool namesMayBeUnsorted,
                          bool required, double &span)
    {
        span = 0.0;
        uintptr_t variant = 0x00;
        if (!FirstVariant(layout, state, variant)) return false;
        if (!variant) return !required;
        // Native displayed RPM explicitly selects variant 0, not the longest clip
        // across unrelated Shoot/ShootLoop/ShootEnd/alternate state variants.
        char name[128] = {};
        return ReadName(variant, name) &&
               ClipSpan(layout.clips, layout.clipCount, name, namesMayBeUnsorted, span);
    }

    static bool ReadInterval(uintptr_t weapon, float playback, bool noPump, DWORD &milliseconds)
    {
        milliseconds = 0x00;
        uintptr_t object = 0x00, controller = 0x00, config = 0x00;
        int32_t burstCount = 0x00;
        uint8_t reloadEachCycle = 0x00;
        AnimationLayout layout = {};
        if (!Field(weapon, 0x08, object) || !Field(object, 0x1E0, controller) ||
            !Field(weapon, 0x30, config) || !Field(config, 0x2B8, burstCount) ||
            !Field(config, 0x306, reloadEachCycle) || !ReadLayout(controller, layout))
            return false;
        int shootState = -0x01, pumpState = -0x01, reloadState = -0x01;
        if (!FindState(layout, "Shoot", shootState) || shootState < 0x00 ||
            !FindState(layout, "Pump", pumpState) ||
            (reloadEachCycle && !FindState(layout, "Reload", reloadState)))
            return false;
        uintptr_t pumpVariant = 0x00;
        if (!FirstVariant(layout, pumpState, pumpVariant)) return false;
        const bool skipPump = noPump && pumpVariant;
        // User-measured no-pump limit (250ms), not a universal native weapon stat.
        // Scope this floor to populated Pump states with NoPump installed. Ordinary
        // weapons without Pump variants keep their own calculated firing interval.
        const DWORD minimumMs = skipPump ? 250 : 0x00;
        double shoot = 0.0, pump = 0.0, reload = 0.0;
        if (!StateSpan(layout, shootState, noPump, true, shoot) ||
            (!skipPump && !StateSpan(layout, pumpState, noPump, false, pump)) ||
            (reloadEachCycle && !StateSpan(layout, reloadState, noPump, false, reload)))
            return false;
        FireRate rate = {};
        if (!ComputeFireRate(shoot, pump, burstCount, reload, playback, rate, minimumMs)) return false;
        milliseconds = rate.minimumMs;
        return true;
    }
} // namespace AutoTriggerCadence
