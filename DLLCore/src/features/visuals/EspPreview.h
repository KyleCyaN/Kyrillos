#pragma once
#include "features/common/Bones.h"

struct ID3D11DeviceContext;

// ESP style preview (internal menu only): a floating ImGui window with a capsule
// mannequin posed by the local player's skeleton (or a built-in standing pose),
// rendered offscreen with D3D11, with the ESP overlay of the current style on top.
// Everything runs on the present thread; Shutdown may run elsewhere (locked).
namespace EspPreview
{
    // True while the window is open and was drawn within the last 500 ms.
    bool IsOpen();

    void SetOpen(bool open);

    void Toggle();

    // Present thread (ESP::Render): latest local skeleton in world space.
    void SubmitLocalSkeleton(const SkeletonSnapshot &skeleton);

    // Present thread: the game's immediate context (used for the offscreen render).
    void OnGraphics(ID3D11DeviceContext *context);

    // Inside the ImGui frame (UIMenu::Render, menu visible): draws the window when open.
    void Render();

    // Releases every D3D object (DLL unload).
    void Shutdown();
} // namespace EspPreview
