#pragma once
#include <stdint.h>

// Shared by both menus and the game callback. Unknown config stays on mode 0.
namespace AutoTriggerConfig
{
    enum Mode : int { WeaponCadence = 0, NativeInput = 1, IndependentInterval = 2 };

    inline constexpr int NormalizeMode(int v) noexcept
    {
        return v >= WeaponCadence && v <= IndependentInterval ? v : WeaponCadence;
    }

    inline constexpr int NormalizeInterval(int v) noexcept
    {
        return v >= 0 && v <= 1000 ? v : 300;
    }

    inline constexpr unsigned Pack(int mode, int interval) noexcept
    {
        return static_cast<unsigned>(NormalizeMode(mode)) |
               (static_cast<unsigned>(NormalizeInterval(interval)) << 2);
    }

    inline constexpr int ModeOf(unsigned packed) noexcept
    {
        return NormalizeMode(packed & 3u);
    }

    inline constexpr unsigned IntervalOf(unsigned packed) noexcept
    {
        return NormalizeInterval(packed >> 2);
    }

    inline constexpr bool Due(uint64_t now, uint64_t last, unsigned interval) noexcept
    {
        return !last || (now >= last && now - last >= interval);
    }

    enum class ButtonAction { None, Down, Up };

    // Only the native pump owns this state. Physical and synthetic sources are ORed.
    struct ButtonState
    {
        bool owned = false;

        ButtonAction Update(bool requested, bool physical, bool blocked) noexcept
        {
            if (blocked) requested = physical = false;
            if (physical)
            {
                owned = false;
                return ButtonAction::None;
            }
            if (requested == owned) return ButtonAction::None;
            owned = requested;
            return requested ? ButtonAction::Down : ButtonAction::Up;
        }
    };
} // namespace AutoTriggerConfig
