#pragma once

// Allocation-free policy only: no CRT/STL and no target-process operations.
namespace ReviveMovementHold
{
    constexpr unsigned TimeoutMs = 5000;

    enum class Release { Keep, Disabled, ContextLost, Applied, Timeout };

    inline bool IsOrdinaryOnFoot(unsigned state) noexcept
    {
        return state == 0 || state == 1 || state == 29;
    }

    inline Release Decide(bool enabled, bool sameContext, bool stampKnown,
                          bool stampChanged, bool pending,
                          unsigned long long now, unsigned long long started,
                          unsigned timeout) noexcept
    {
        if (!enabled) return Release::Disabled;
        if (!sameContext || !stampKnown) return Release::ContextLost;
        if (stampChanged && !pending) return Release::Applied;
        if (now < started || now - started >= timeout) return Release::Timeout;
        return Release::Keep;
    }
} // namespace ReviveMovementHold
