#pragma once
#include "../../../../Shared/ReviveConditions.h"

namespace Revive
{
    extern bool repeat;
    extern int intervalMs;
    extern ReviveConditions::Config conditions;

    // Menu/render thread publishes commands; only the game update hook sends them.
    void Run();

    void Trigger();

    bool TryInstall();

    bool TryUninstall();

    void Install();

    void Uninstall();

    bool IsRunning();

    int GetStatus();
} // namespace Revive
