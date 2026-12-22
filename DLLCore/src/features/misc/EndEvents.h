#pragma once

namespace EndEvents
{
    // Temporarily expires the live event definitions, retaining their real times.
    bool TryInstall();

    // Restore on the native update thread before removing the hook. Returns false
    // with ERROR_RETRY while restoration or callback rundown is still pending.
    bool TryUninstall();

    bool IsApplied();

    void Install();

    void Uninstall();

    // Internal native updater subscription; independent of the EndEvents toggle.
    bool AcquireBattlePassUpdates();

    bool ReleaseBattlePassUpdates();
} // namespace EndEvents
