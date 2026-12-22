#pragma once

namespace UnlimitedArmor
{
    // Override-group mode: every class may browse all armor sets, pieces, camos,
    // and headgear. On load/serialize the main slot is kept class-legal (native
    // default on cross-class) while the cross-class id is carried in the override
    // appearance slot, so the server sees a legal main loadout and the cross-class
    // appearance is replicated via the override group. Preserves body-part slot
    // filtering, synthetic Custom Armor deduplication, and native default lookups.
    // Refresh the armor panel after toggling. Failure leaves the shared gate
    // disabled and attempts to restore all sites.
    bool TryInstall();

    // Restore native instructions/behavior; no armory data memory is modified.
    // Published stubs remain retained for threads that entered before disable.
    bool TryUninstall();

    void Install();

    void Uninstall();
} // namespace UnlimitedArmor
