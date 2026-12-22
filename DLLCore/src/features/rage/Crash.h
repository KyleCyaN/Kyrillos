#pragma once

namespace Crash
{
    enum class Mode
    {
        Off = 0,
        GlobalCrash = 1, // mov [rcx+0x39C], 0xAF500000
        GlobalDisconnect = 2 // mov [rcx+0x39C], 0x8BAD0000
    };

    void Install();

    void Uninstall();

    void SetMode(Mode mode);

    Mode GetMode();
} // namespace Crash
