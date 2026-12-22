#pragma once

namespace BotRoom
{
    bool TryInstall(); // Internal confirmed result; desired UI state is separate.
    bool TryUninstall(); // Failed restoration retains ownership for retry.
    void Install();

    void Uninstall();
} // namespace BotRoom
