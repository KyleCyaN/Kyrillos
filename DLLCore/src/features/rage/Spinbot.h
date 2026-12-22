#pragma once

namespace Spinbot
{
    extern bool isEnabled; // Last confirmed installed/restored state.
    extern float yawStep; // Degrees per step (default 90).
    extern int intervalMs; // Step interval in milliseconds (default 100).
    void Install();

    void Uninstall();

    void SetEnabled(bool enabled); // Per-frame desired state, elapsed-time angle and local Actor refresh.
    void SetStep(float step); // Publish a finite step in (0,360], Q16 precision.
    void SetInterval(int ms); // Publish a finite step interval in milliseconds.
} // namespace Spinbot
