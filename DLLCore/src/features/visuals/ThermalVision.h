#pragma once

namespace ThermalVision
{
    extern bool isEnabled;

    bool TryInstall();

    bool TryUninstall();

    void Install();

    void Uninstall();
} // namespace ThermalVision
