#pragma once
#include "EspGeometry.h"
#include "imgui.h"

// ImGui overlay drawing of one ESP player, parameterised by a canvas so the live ESP
// (background draw list, whole display) and the ESP preview window (window draw list,
// preview image rect) draw exactly the same thing.
namespace EspDraw
{
    // Menu values that predate EspStyle (still owned by the existing menu globals).
    struct Options
    {
        bool box3D, cornerBox;
        float cornerRatio; // 0.05..0.5
        bool showHealth; // master health switch (bar + number)
        float barWidth, hpTextSize;
        int snaplineMode; // 0 = from top, 1 = from bottom, 2 = off
        int snaplineDashed; // 0 = solid, 1 = dashed, 2 = animated dashes
        float snaplineWidth;
        bool showArrow, arrowOnFriend;
        float arrowSize;
        int arrowColor[3];
        bool showDistance;
        float distanceTextSize;
        int distanceColor[3];
        bool directionIndicator;
        float directionArrowSize, directionDistance;
        EspGeometry::LegacyColors colors;
    };

    // Reads the menu globals (menu.h / features.h).
    Options FromMenu();

    struct Canvas
    {
        ImDrawList *list;
        float x, y, w, h; // target rect in ImGui coordinates
        const float *matrix; // row-vector view-projection (clip = [x y z 1] * M)
        float dpi; // system DPI scale (1 = 96 dpi)
        float seconds; // animation clock
    };

    struct Subject
    {
        const SkeletonSnapshot *skeleton; // nullptr: no pose this frame
        const SkeletonJoint *head; // verified head (fallback box, snapline "head" end), may be null
        float feet[3]; // root position
        float hp, hpMax; // displayed numbers
        float health, trail; // 0..1
        float distance; // metres
        bool enemy, aimTarget;
        bool marker; // campaign root marker only (no humanoid pose)
        const char *label; // marker label (display name), may be null
        const char *rows[3]; // info rows, top to bottom
        int rowCount;
        float fade; // fade in/out 0..1 (masterAlpha and distance fade are applied inside)
        bool hasBounds; // bounds overrides the computed screen box
        float bounds[4]; // l, t, r, b in canvas (ImGui) coordinates
        bool sceneDrawn; // box, skeleton and health bar were drawn inside the game scene
        bool occluded; // preview only: draw box/skeleton/bar with the behind-wall look
    };

    // Screen box of a subject (3D-box bounds when box3D, else the projected fitted box,
    // else the legacy head/feet estimate). false when nothing projects.
    bool ComputeBounds(const Canvas &c, const EspStyleConfig::Settings &s, const Options &o, const Subject &p,
                       float (&out)[4]);

    void DrawPlayer(const Canvas &c, const EspStyleConfig::Settings &s, const Options &o, const Subject &p);

    struct DirectionTarget
    {
        float position[3];
        float distance;
        bool enemy;
        bool onScreen; // the root projects inside the canvas
    };

    // Off-screen direction arrows (overlay only). local = local player position.
    void DrawDirections(const Canvas &c, const EspStyleConfig::Settings &s, const Options &o, const float (&local)[3],
                        const DirectionTarget *targets, int count);

    // Dropped weapon label (overlay): optional diamond marker at `position` with
    // "name  distance" centred above it (weaponLabel* style fields, style text effect).
    void DrawItemLabel(const Canvas &c, const EspStyleConfig::Settings &s, const float (&position)[3],
                       const char *name, float distance);

    // Window DPI scale of the ImGui main viewport (1 = 96 dpi).
    float DpiScale();
} // namespace EspDraw
