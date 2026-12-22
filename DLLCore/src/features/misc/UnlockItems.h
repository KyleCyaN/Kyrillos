#pragma once
#include <stdint.h>
#include "UnlockItemsTrace.h"

namespace UnlockItems
{
    enum class State { Off, ReadyLocal, SignatureMissing, CatalogUnavailable, HookError, RestorePending };

    struct Diagnostics
    {
        uint32_t version = 5;
        State state = State::Off;
        uint32_t error = 0;
        uint32_t items = 0, killsigns = 0, masks = 0, weaponCamos = 0;
        uint32_t queries[2] = {}, overrides[2] = {};
        uint32_t equipCalls[9] = {}, equipChanges[9] = {};
        uint32_t traceCount = 0;
        TraceRecord lastSerializer{}, lastReceived32{};
        bool remoteVisibilityVerified = false;
    };

    // Called from the existing render feature loop, not DllMain.
    // Ownership queries and game-thread cosmetic selection/replication bridge.
    // Selected Invictus cosmetics/masks only; no weapon/class/grenade replacement.
    void Update(bool enabled);

    bool TryUninstall();

    Diagnostics GetDiagnostics();
}
