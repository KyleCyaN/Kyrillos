#pragma once
#include <stdint.h>
#include "EspStyle.h"

struct ID3D11DeviceContext;

// In-game ESP: draws boxes, 3D boxes, skeletons, health bars and grenade paths inside the game's own
// scene pass (after the transparent stage of NovaSceneManager_RenderGeometryBuckets,
// before post-processing and HUD) with that pass's camera, depth-tested against the
// world. Parts behind walls follow the EspStyle "In-Game Rendering" settings.
namespace EspScene
{
    enum Flags : unsigned
    {
        FlagBox = 1u << 0, // 2D box from the projected fitted box
        FlagCorner = 1u << 1, // corner style (2D and 3D)
        FlagBox3D = 1u << 2, // oriented 3D box instead of the 2D box
        FlagSkeleton = 1u << 3, // bone lines
        FlagHealth = 1u << 4, // health bar
        FlagJoints = 1u << 5, // joint dots
        FlagHead = 1u << 6, // head circle
        FlagAim = 1u << 7, // current aimbot target (thicker lines when aimHighlight)
    };

    struct Target
    {
        uintptr_t actor;
        float boxColor[4]; // RGBA 0..1, visible parts
        float boneColor[4];
        float jointColor[4];
        float headColor[4];
        float teamColor[4]; // health bar colour for barColorMode 2
        float health; // 0..1
        float trail; // 0..1, >= health (recent damage)
        float distance; // metres, skeleton fade
        float alpha; // 0..1: master opacity x distance fade x fade in/out
        unsigned flags;
    };

    struct Style
    {
        EspStyleConfig::Settings settings;
        float healthBarWidth; // display pixels
        float cornerRatio; // 0.05..0.5 of an edge
        float dpiScale;
        float displayHeight; // ImGui display height; scene pixels are scaled by rtHeight / displayHeight
    };

    constexpr unsigned kMaxTargets = 64;
    constexpr unsigned kMaxPaths = 16, kMaxPathPoints = 128;

    // World-space polyline (grenade trajectory), depth-tested like the targets.
    struct Path
    {
        float points[kMaxPathPoints][3];
        unsigned count;
        float color[4]; // RGBA 0..1, fade already applied
        float thickness; // display pixels
        bool marker; // ring at the last point (current grenade position)
    };

    // Present thread: targets and paths for the next scene passes of `scene` (the local
    // camera's scene).
    void Publish(uintptr_t scene, const Target *targets, unsigned count, const Path *paths, unsigned pathCount,
                 const Style &style);

    // Screen bounds of one target from the latest scene pass, normalised to the render
    // target (0..1, y down). Valid for 150 ms.
    struct Anchor
    {
        float left, top, right, bottom;
    };

    bool FindAnchor(uintptr_t actor, Anchor &out);

    // True while scene passes are being drawn (one within the last 250 ms).
    bool Healthy();

    // Present thread: the game's immediate context (same one the scene pass uses).
    void OnGraphics(ID3D11DeviceContext *context);

    // SceneStage callback (render thread) after the transparent stage of `scene`.
    void OnSceneStage(uintptr_t scene);

    bool TryInstall();

    bool TryUninstall();

    bool TryShutdown();

    void Tick(); // ESP:SCENE diagnostics every 5 s
} // namespace EspScene
