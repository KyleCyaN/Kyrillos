#pragma once

namespace TeamSwitch
{
    // Manual red/blue toggle; unaffected by the automatic setting.
    // Native ApplyPlayerTeamChange handles local state and host broadcast.
    // Clients additionally queue the existing reliable ChangeTeam(type84) message.
    void Trigger();

    // Default OFF. In an active team match, request the explicitly leading team
    // when behind AND (last10 seconds OR within10% of the effective score cap,
    // rounded up to at least1 point). The two conditions are independent.
    // Keep correcting after score-lead changes or team resets; no per-match limit.
    // Manual clicks still execute, with a short grace before automatic correction.
    // Round-only countdowns do not trigger; verified round-mode score caps may.
    // Ties, invalid snapshots and terminal states do nothing.
    extern bool autoEnabled;

    void PollAutomatic();
} // namespace TeamSwitch
