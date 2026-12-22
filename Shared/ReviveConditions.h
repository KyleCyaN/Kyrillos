#pragma once

// Shared, allocation-free policy. No CRT/STL dependencies or game calls.
namespace ReviveConditions
{
    constexpr unsigned Health = 1u, Reserve = 2u, Grenades = 4u, Nearby = 8u;
    constexpr unsigned All = Health | Reserve | Grenades | Nearby;
    constexpr unsigned Primary = 1u, Secondary = 2u;

    struct Config
    {
        unsigned flags = 0;
        unsigned weapons = Primary | Secondary;
        float healthThreshold = 30.0f;
        float nearbyMeters = 3.0f;
    };

    inline Config Normalize(Config c) noexcept
    {
        c.flags &= All;
        c.weapons &= Primary | Secondary;
        if (!(c.healthThreshold >= 0.0f && c.healthThreshold <= 100.0f))
            c.healthThreshold = 30.0f;
        if (!(c.nearbyMeters >= 0.0f && c.nearbyMeters <= 5.0f))
            c.nearbyMeters = 3.0f;
        return c;
    }

    struct Sample
    {
        bool healthKnown = false, primaryKnown = false, secondaryKnown = false;
        bool grenadesKnown = false, nearbyKnown = false;
        float health = 0.0f, distanceSquared = -1.0f;
        unsigned primaryReserve = 0, secondaryReserve = 0, grenadeCount = 0;
    };

    inline unsigned EvaluateMask(const Config &c, const Sample &s) noexcept
    {
        const bool health = (c.flags & Health) && s.healthKnown &&
                            s.health >= 0.0f && s.health < c.healthThreshold;
        // Any selected weapon with known-empty total ammo matches (OR).
        // No selection never matches; unknown counters do not count as empty.
        const bool reserve = (c.flags & Reserve) &&
                             (((c.weapons & Primary) && s.primaryKnown && s.primaryReserve == 0) ||
                              ((c.weapons & Secondary) && s.secondaryKnown && s.secondaryReserve == 0));
        const bool grenades = (c.flags & Grenades) && s.grenadesKnown && s.grenadeCount == 0;
        const bool nearby = (c.flags & Nearby) && s.nearbyKnown &&
                            s.distanceSquared >= 0.0f && s.distanceSquared <= c.nearbyMeters * c.nearbyMeters;
        return (health ? Health : 0u) | (reserve ? Reserve : 0u) |
               (grenades ? Grenades : 0u) | (nearby ? Nearby : 0u);
    }

    inline bool Evaluate(const Config &c, const Sample &s) noexcept
    {
        return EvaluateMask(c, s) != 0;
    }

    // Unknown samples do not rearm a consumed condition. A valid false sample does.
    inline unsigned KnownMask(const Config &c, const Sample &s) noexcept
    {
        const bool health = s.healthKnown && s.health >= 0.0f;
        const bool reserve = !(c.weapons & (Primary | Secondary)) ||
                             ((!(c.weapons & Primary) || s.primaryKnown) &&
                              (!(c.weapons & Secondary) || s.secondaryKnown));
        return c.flags & ((health ? Health : 0u) | (reserve ? Reserve : 0u) |
                          (s.grenadesKnown ? Grenades : 0u) | (s.nearbyKnown ? Nearby : 0u));
    }

    struct EdgeState
    {
        unsigned consumed = 0;
    };

    inline unsigned PendingEdges(EdgeState &state, unsigned enabled,
                                 unsigned matched, unsigned known) noexcept
    {
        state.consumed &= enabled;
        state.consumed &= ~(known & ~matched);
        return enabled & matched & ~state.consumed;
    }

    inline void ConsumeEdges(EdgeState &state, unsigned matched) noexcept
    {
        state.consumed |= matched;
    }

    // Only the PERIODIC path uses this interval. A matching condition and a
    // manual request are independent sources, including before the timer expires.
    inline bool RepeatDue(bool enabled, unsigned long long now,
                          unsigned long long last, unsigned interval) noexcept
    {
        return enabled && (!last || now < last || now - last >= interval);
    }

    inline bool ShouldSubmit(bool manual, bool periodic, bool condition) noexcept
    {
        return manual || periodic || condition;
    }
} // namespace ReviveConditions
