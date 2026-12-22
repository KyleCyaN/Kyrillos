#pragma once
#include "features/common/Bones.h"
#include "EspStyle.h"

// Renderer-independent ESP geometry shared by the ImGui overlay (EspDraw), the in-scene
// renderer (EspScene) and the preview, so every render path looks identical.
namespace EspGeometry
{
    struct Rgba
    {
        float r, g, b, a;
    };

    // Box fitted to one skeleton and turned with the body. right/forward are unit
    // vectors in the world XY plane, up is world +Z. half = {right, forward, up} extents.
    struct OrientedBox
    {
        float center[3];
        float right[3];
        float forward[3];
        float half[3];
    };

    // Corner index bits: bit0 = +up, bit1 = +right, bit2 = +forward.
    // Edges 0..3 = top face, 4..7 = bottom face, 8..11 = verticals.
    extern const int kBoxEdges[12][2];

    // Which edges a style draws: faces 0 = all 12, 1 = bottom face only, 2 = top face only.
    void BoxEdgeRange(int faces, int &first, int &count);

    // padding/headroom are fractions of the body height (style boxPadding/boxHeadroom / 100).
    // false: no pelvis, too few joints or an implausible size.
    bool FitBox(const SkeletonSnapshot &skeleton, float padding, float headroom, OrientedBox &box);

    void BoxCorners(const OrientedBox &box, float (&corners)[8][3]);

    float Clamp01(float value);

    bool Finite(float value);

    Rgba FromInts(const int (&rgba)[4]); // 0..255 -> 0..1

    Rgba FromRgb(const int (&rgb)[3], float alpha); // 0..255 rgb, alpha 0..1

    Rgba Mix(const Rgba &a, const Rgba &b, float t);

    Rgba Scaled(const Rgba &c, float alpha); // alpha multiplied

    // Health colour from the style's three bar colours: low (0) -> mid (0.5) -> high (1).
    Rgba HealthColor(const EspStyleConfig::Settings &style, float health);

    // Global distance fade (1 when off or near, fadeMinAlpha% at fadeEnd).
    float DistanceAlpha(const EspStyleConfig::Settings &style, float distance);

    // 1 at fadeStart, 0 at fadeEnd (snapline fade; independent of the distanceFade switch).
    float DistanceRamp(const EspStyleConfig::Settings &style, float distance);

    // Skeleton opacity 0..1 (skeletonAlpha, faded skeletonFadeNear..skeletonFadeFar).
    float SkeletonAlpha(const EspStyleConfig::Settings &style, float distance);

    // Text size multiplier (textScaleByDistance), 1 when off.
    float TextScale(const EspStyleConfig::Settings &style, float distance);

    // Line width multiplier: dpi (system DPI scale when dpiScaling) x thicknessScale x
    // aim boost. pixelScale converts display pixels to target pixels (1 on the overlay).
    float LineScale(const EspStyleConfig::Settings &style, float dpi, float pixelScale, bool aimTarget);

    struct SkeletonMetrics
    {
        float bone; // bone line width
        float outline; // extra width of the black outline (0 when outlines are off)
        float joint; // joint radius
        float headThickness; // <= 0: automatic (min(bone, radius * 0.25))
        float headScale; // head circle radius multiplier
    };

    // headPelvisPx: on-screen head->pelvis length in target pixels, < 0 when unknown.
    SkeletonMetrics SkeletonSizes(const EspStyleConfig::Settings &style, float headPelvisPx, float lineScale);

    // ── Health bar ──
    // One rectangle in target pixels (y down). Corner colours: c[0] top-left, c[1] top-right,
    // c[2] bottom-right, c[3] bottom-left. rounding > 0 only for single-colour rects.
    struct BarRect
    {
        float x0, y0, x1, y1;
        Rgba c[4];
        float rounding;
    };

    constexpr unsigned kMaxBarRects = 48;

    // Bar track rectangle (without the 1 px border). vertical = left/right bars.
    struct BarLayout
    {
        float x0, y0, x1, y1;
        bool vertical;
    };

    // Places the bar beside the screen box (l, t, r, b). width = bar thickness in display
    // pixels (menu value, clamped 2..20); pixelScale as in LineScale.
    BarLayout PlaceHealthBar(const EspStyleConfig::Settings &style, float l, float t, float r, float b,
                             float width, float pixelScale);

    // Health/trail 0..1. team = colour for barColorMode 2. alpha multiplies every colour.
    // seconds drives the low-health pulse. Returns the rect count; draw in order.
    unsigned BuildHealthBar(const EspStyleConfig::Settings &style, const BarLayout &bar, float health,
                            float trail, const Rgba &team, float alpha, float seconds, float pixelScale,
                            BarRect (&out)[kMaxBarRects]);
    // Colours that predate EspStyle (menu: enemy/friend box, bone, joint), 0..255 RGB.
    struct LegacyColors
    {
        int enemyBox[3];
        int friendBox[3];
        int bone[3];
        int joint[3];
    };

    // Final element colours of one player (before distance/skeleton fades).
    struct PlayerColors
    {
        Rgba team; // enemy/friend box colour, alpha 1
        Rgba box; // team, or aimColor for the highlighted aim target; alpha = boxAlpha
        Rgba bone;
        Rgba joint;
        Rgba head;
    };

    PlayerColors ResolveColors(const EspStyleConfig::Settings &style, const LegacyColors &legacy, bool enemy,
                               bool aimTarget, float health);

    // masterAlpha x distance fade x fade (fade in/out, 0..1).
    float SubjectAlpha(const EspStyleConfig::Settings &style, float distance, float fade);
} // namespace EspGeometry
