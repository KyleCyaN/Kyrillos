#pragma once

namespace DoubleTap
{
    // Run publishes control only. Weapon_Update observes; FireShot pairs without recharge.
    void Run();

    bool TryInstall();

    bool TryUninstall();

    void Install();

    void Uninstall();

    bool IsRunning();
} // namespace DoubleTap
