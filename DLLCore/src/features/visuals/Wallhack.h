#pragma once

namespace Wallhack
{
    bool AcquireModelQueue();

    bool ReleaseModelQueue();

    bool TryInstall();

    bool TryUninstall();

    void Install();

    void Uninstall();

    void SetColor(const int rgb[3]);

    extern bool isEnabled;
} // namespace Wallhack
