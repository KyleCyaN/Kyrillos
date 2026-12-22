#pragma once
#include <stdint.h>

// Pure decision state; no process-memory access or game calls.
namespace TeamSwitchPolicy
{
    constexpr int kRed = 256;
    constexpr int kBlue = 512;
    constexpr int64_t kWindowMs = 10000;
    constexpr int32_t kScoreMarginPercent = 10;
    constexpr uint64_t kRetryMs = 500;
    constexpr uint64_t kManualGraceMs = 250;

    struct MatchKey
    {
        uintptr_t manager = 0;
        uintptr_t session = 0;
        int32_t mode = 0;
        int32_t map = 0;
        int32_t start = 0;
    };

    inline bool SameMatch(const MatchKey &a, const MatchKey &b)
    {
        return a.manager == b.manager && a.session == b.session &&
               a.mode == b.mode && a.map == b.map && a.start == b.start;
    }

    struct Snapshot
    {
        MatchKey key;
        bool valid = false; // Active, nonterminal team match; stable reads.
        int localTeam = 0;
        int32_t redScore = 0;
        int32_t blueScore = 0;
        int32_t scoreLimit = 0; // Actual current-match cap; <=0 disables score pressure.
        bool timeKnown = false; // No match timer / missing clock does not block scores.
        int64_t remainingMs = 0;
    };

    inline bool IsTeamScoreMode(int32_t mode, bool forceTeams)
    {
        // Mirrors the native score-limit/tie predicates. BR remains non-team here.
        return mode >= 0 && mode <= 11 && mode != 8 &&
               (forceTeams || (mode != 0 && mode != 9 && mode != 10));
    }

    inline int64_t RemainingMs(int32_t budget, int32_t start,
                               uint32_t clockBase, uint32_t clockNow)
    {
        // Native units are milliseconds, not seconds. Preserve the native low-32
        // clock subtraction, but use a wider type for the deadline sum.
        const uint32_t elapsed = clockNow - clockBase;
        if (budget <= 0 || budget > 86400000 || start <= 0 || elapsed > 0x7FFFFFFFu)
            return -1;
        return static_cast<int64_t>(budget) + start - elapsed;
    }

    inline int32_t EffectiveTeamScoreLimit(int32_t mode, bool roundBased,
                                           int32_t configured)
    {
        // Native ordinary end conditions use +0x1880. Round-based modes5/7 call
        // the same score-limit predicate; mode6 instead has separate round rules.
        if (configured <= 0 || (roundBased && mode != 5 && mode != 7)) return 0;
        return configured;
    }

    inline int64_t ScoreMargin(int32_t limit)
    {
        if (limit <= 0) return 0;
        const int64_t percent = (static_cast<int64_t>(limit) * kScoreMarginPercent + 99) / 100;
        return percent < 1 ? 1 : percent;
    }

    inline bool NearScoreLimit(const Snapshot &s)
    {
        if (s.scoreLimit <= 0 || s.redScore < 0 || s.blueScore < 0) return false;
        const int32_t lead = s.redScore > s.blueScore ? s.redScore : s.blueScore;
        // Act BEFORE the cap. Reaching it is already a native terminal condition.
        return lead > 0 && lead < s.scoreLimit &&
               static_cast<int64_t>(s.scoreLimit) - lead <= ScoreMargin(s.scoreLimit);
    }

    struct State
    {
        MatchKey match;
        bool haveMatch = false;
        bool attempted = false;
        uint64_t lastAttempt = 0;
        int lastTarget = 0;
        bool sawManual = false;
        uint64_t lastManual = 0;

        void Observe(const Snapshot &s)
        {
            // Match identity scopes only request throttling, never a per-match limit.
            if (!s.valid) return;
            if (!haveMatch || !SameMatch(match, s.key))
            {
                match = s.key;
                haveMatch = true;
                attempted = false;
                lastAttempt = 0;
                lastTarget = 0;
            }
        }

        void Manual(const Snapshot &s, uint64_t now)
        {
            Observe(s);
            sawManual = true;
            lastManual = now;
            // Serialize the manual click, then briefly yield. Automatic mode resumes
            // monitoring instead of exempting the rest of this match.
        }

        int Target(const Snapshot &s, bool enabled, uint64_t now)
        {
            Observe(s);
            if (!enabled || !s.valid || s.redScore < 0 || s.blueScore < 0) return 0;
            if (s.timeKnown && s.remainingMs <= 0) return 0; // Known match timer expired.
            if (s.scoreLimit > 0 &&
                (s.redScore >= s.scoreLimit || s.blueScore >= s.scoreLimit))
                return 0;
            const bool timePressure = s.timeKnown && s.remainingMs <= kWindowMs;
            const bool scorePressure = NearScoreLimit(s);
            if (!timePressure && !scorePressure) return 0; // Independent OR conditions.
            if (sawManual && (now < lastManual || now - lastManual < kManualGraceMs))
                return 0;
            int target = 0;
            if (s.localTeam == kRed && s.redScore < s.blueScore) target = kBlue;
            else if (s.localTeam == kBlue && s.blueScore < s.redScore) target = kRed;
            if (!target) return 0; // Already leading, tied, spectator or unknown team.
            // Retry the same target at most twice per second, even after an accepted
            // enqueue. A new leader bypasses the previous target's cooldown.
            if (attempted && target == lastTarget &&
                (now < lastAttempt || now - lastAttempt < kRetryMs))
                return 0;
            return target;
        }

        void Attempt(uint64_t now, int target)
        {
            attempted = true;
            lastAttempt = now;
            lastTarget = target;
            // Queue acceptance is not permanent success. Re-observe actual team and
            // current scores on later polls; there is intentionally no success latch.
        }
    };
} // namespace TeamSwitchPolicy
