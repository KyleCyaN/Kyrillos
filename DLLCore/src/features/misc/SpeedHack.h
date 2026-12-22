#pragma once

namespace SpeedHack
{
    extern bool isEnabled;
    extern float speedMultiplier;

    void SetConfig(bool enabled, float multiplier);

    void Install();

    void Uninstall();
} // namespace SpeedHack
