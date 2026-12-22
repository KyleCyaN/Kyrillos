#pragma once
#include <Windows.h>

// Shared owner of the NovaSceneManager_RenderGeometryBuckets entry hook. Chams and the
// in-game ESP each acquire it; the hook stays enabled while any client holds it, and each
// client's callback runs after the main view's transparent stage (stage bit 0x200).
namespace SceneStage
{
    enum Client : LONG
    {
        ClientChams = 1,
        ClientEsp = 2,
    };

    // Installs (first time) and enables the hook, then marks `client` as a holder.
    // false: pattern/prologue mismatch or enable failure (GetLastError set).
    bool Acquire(Client client);

    // Clears `client`. When no client remains, disables the hook (drains in-flight calls).
    // Releasing a client that does not hold the hook is a successful no-op.
    // false only when that disable failed; call again later.
    bool Release(Client client);
} // namespace SceneStage
