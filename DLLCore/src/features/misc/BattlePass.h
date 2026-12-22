#pragma once

#include <stdint.h>

namespace BattlePass
{
    extern bool isEnabled;

    bool TryInstall();

    // Returns ERROR_RETRY while the native update thread restores owned types.
    bool TryUninstall();

    void Install();

    void Uninstall();

    // Internal shared event-update service; never called from a menu/worker thread.
    bool OnNativeUpdate(uintptr_t list);
} // namespace BattlePass
