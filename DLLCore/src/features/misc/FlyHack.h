#pragma once

namespace FlyHack
{
    extern bool isEnabled;
    extern float step; // Vertical coordinate units per update (minimum 100ms).
    void Install();

    void Uninstall();

    bool Run();
}
