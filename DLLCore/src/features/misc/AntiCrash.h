#pragma once

namespace AntiCrash
{
    void Install();

    bool TryUninstall(); // Includes independently installed child guards.
    void Uninstall();
} // namespace AntiCrash
