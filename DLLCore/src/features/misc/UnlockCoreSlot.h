#pragma once

namespace UnlockCoreSlot
{
    // Enable exactly five effective Any-type slots across display, candidate
    // filtering and equipment-change validation. Refresh the equipment panel
    // after toggling; already-built UI data is not rewritten in place.
    // Native Joker, faction, inventory and duplicate-core checks are preserved.
    // Failure leaves the shared gate disabled and attempts to restore all sites.
    bool TryInstall();

    // Restore native instructions/behavior; no equipment-set fields were changed.
    // Published stubs remain retained for threads that entered before disable.
    bool TryUninstall();

    void Install();

    void Uninstall();
} // namespace UnlockCoreSlot
