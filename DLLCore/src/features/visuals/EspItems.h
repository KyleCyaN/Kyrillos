#pragma once
#include "EspDraw.h"
#include "EspScene.h"

// ESP for world items (present thread only):
//  - dropped weapon labels (name / distance / marker) on the overlay;
//  - grenade trajectories: the real flight path recorded from the grenade's position every
//    frame, kept for grenadeArcLinger after the grenade is gone (exploded), optionally fading.
//    The paths are drawn inside the game scene by EspScene; while the scene renderer is not
//    running they are drawn on the overlay instead.
namespace EspItems
{
    // Draws weapon labels (and fallback paths) on `canvas`; writes the grenade paths for the
    // scene into `paths` and returns how many. local = local player position.
    unsigned Update(const EspDraw::Canvas &canvas, const EspStyleConfig::Settings &style, const float (&local)[3],
                    bool sceneHealthy, EspScene::Path *paths, unsigned capacity);

    // Forgets every cached object and track (ESP disabled / level change).
    void Reset();
} // namespace EspItems
