#include "EspGeometry.h"
#include <math.h>

using EspStyleConfig::Settings;

namespace
{
    float Ramp(float value, float start, float end)
    {
        if (!(end > start)) return value >= end ? 1.0f : 0.0f;
        return EspGeometry::Clamp01((value - start) / (end - start));
    }

    EspGeometry::Rgba Lighten(const EspGeometry::Rgba &c, float amount)
    {
        return {c.r + (1.0f - c.r) * amount, c.g + (1.0f - c.g) * amount, c.b + (1.0f - c.b) * amount, c.a};
    }

    EspGeometry::Rgba Darken(const EspGeometry::Rgba &c, float factor)
    {
        return {c.r * factor, c.g * factor, c.b * factor, c.a};
    }
} // namespace

const int EspGeometry::kBoxEdges[12][2] = {
    {1, 3}, {3, 7}, {7, 5}, {5, 1}, // top (+up)
    {0, 2}, {2, 6}, {6, 4}, {4, 0}, // bottom
    {0, 1}, {2, 3}, {4, 5}, {6, 7}, // verticals
};

void EspGeometry::BoxEdgeRange(int faces, int &first, int &count)
{
    if (faces == 1)
    {
        first = 4;
        count = 4;
    } else if (faces == 2)
    {
        first = 0;
        count = 4;
    } else
    {
        first = 0;
        count = 12;
    }
}

bool EspGeometry::Finite(float value)
{
    return value <= 3.402823466e38f && value >= -3.402823466e38f;
}

float EspGeometry::Clamp01(float value)
{
    if (!(value > 0.0f)) return 0.0f;
    return value > 1.0f ? 1.0f : value;
}

EspGeometry::Rgba EspGeometry::FromInts(const int (&c)[4])
{
    return {c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, c[3] / 255.0f};
}

EspGeometry::Rgba EspGeometry::FromRgb(const int (&c)[3], float alpha)
{
    return {c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, alpha};
}

EspGeometry::Rgba EspGeometry::Mix(const Rgba &a, const Rgba &b, float t)
{
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}

EspGeometry::Rgba EspGeometry::Scaled(const Rgba &c, float alpha)
{
    return {c.r, c.g, c.b, c.a * alpha};
}

bool EspGeometry::FitBox(const SkeletonSnapshot &s, float padding, float headroom, OrientedBox &box)
{
    if (s.jointCount <= 0 || s.jointCount > SKELETON_JOINT_CAPACITY || !IsSkeletonJointValid(s, SKEL_PELVIS))
        return false;
    // Body "right" axis from the hips, else the shoulders; projected onto the ground plane.
    static const int pairs[3][2] = {
        {SKEL_L_THIGH, SKEL_R_THIGH}, {SKEL_L_UPPERARM, SKEL_R_UPPERARM}, {SKEL_L_CLAVICLE, SKEL_R_CLAVICLE}
    };
    float rx = 1.0f, ry = 0.0f;
    for (const auto &pair: pairs)
    {
        if (!IsSkeletonJointValid(s, pair[0]) || !IsSkeletonJointValid(s, pair[1])) continue;
        const float dx = s.joints[pair[1]].x - s.joints[pair[0]].x;
        const float dy = s.joints[pair[1]].y - s.joints[pair[0]].y;
        const float length = sqrtf(dx * dx + dy * dy);
        if (!Finite(length) || !(length > 1e-3f)) continue;
        rx = dx / length;
        ry = dy / length;
        break;
    }
    const float fx = -ry, fy = rx;
    const float ox = s.joints[SKEL_PELVIS].x, oy = s.joints[SKEL_PELVIS].y;
    float uMin = 1e30f, uMax = -1e30f, vMin = 1e30f, vMax = -1e30f, zMin = 1e30f, zMax = -1e30f;
    int count = 0;
    const auto add = [&](const SkeletonJoint &j)
    {
        if (!Finite(j.x) || !Finite(j.y) || !Finite(j.z)) return;
        const float dx = j.x - ox, dy = j.y - oy;
        const float u = dx * rx + dy * ry, v = dx * fx + dy * fy;
        uMin = fminf(uMin, u);
        uMax = fmaxf(uMax, u);
        vMin = fminf(vMin, v);
        vMax = fmaxf(vMax, v);
        zMin = fminf(zMin, j.z);
        zMax = fmaxf(zMax, j.z);
        ++count;
    };
    for (int i = 0; i < s.jointCount; ++i)
        if (IsSkeletonJointValid(s, i)) add(s.joints[i]);
    if (s.hasHeadHitCenter) add(s.headHitCenter);
    if (count < 4) return false;
    const float height = zMax - zMin;
    if (!Finite(height) || height < 0.2f || height > 5.0f) return false;
    if (!(uMax - uMin <= 5.0f) || !(vMax - vMin <= 5.0f)) return false;
    if (!Finite(padding) || padding < 0.0f) padding = 0.0f;
    if (!Finite(headroom) || headroom < 0.0f) headroom = 0.0f;
    const float pad = height * padding;
    float halfU = (uMax - uMin) * 0.5f + pad, halfV = (vMax - vMin) * 0.5f + pad;
    if (halfU < height * 0.14f) halfU = height * 0.14f;
    if (halfV < height * 0.10f) halfV = height * 0.10f;
    const float bottom = zMin - height * 0.03f, top = zMax + height * headroom;
    const float uc = (uMin + uMax) * 0.5f, vc = (vMin + vMax) * 0.5f;
    box.center[0] = ox + rx * uc + fx * vc;
    box.center[1] = oy + ry * uc + fy * vc;
    box.center[2] = (bottom + top) * 0.5f;
    box.right[0] = rx;
    box.right[1] = ry;
    box.right[2] = 0.0f;
    box.forward[0] = fx;
    box.forward[1] = fy;
    box.forward[2] = 0.0f;
    box.half[0] = halfU;
    box.half[1] = halfV;
    box.half[2] = (top - bottom) * 0.5f;
    return true;
}

void EspGeometry::BoxCorners(const OrientedBox &box, float (&corners)[8][3])
{
    for (int i = 0; i < 8; ++i)
    {
        const float su = (i & 2) ? box.half[0] : -box.half[0];
        const float sv = (i & 4) ? box.half[1] : -box.half[1];
        const float sz = (i & 1) ? box.half[2] : -box.half[2];
        for (int k = 0; k < 3; ++k)
            corners[i][k] = box.center[k] + box.right[k] * su + box.forward[k] * sv;
        corners[i][2] += sz;
    }
}

EspGeometry::Rgba EspGeometry::HealthColor(const Settings &s, float health)
{
    const float h = Clamp01(health);
    const Rgba low = FromInts(s.barLowColor), mid = FromInts(s.barMidColor), high = FromInts(s.barHighColor);
    return h >= 0.5f ? Mix(mid, high, (h - 0.5f) * 2.0f) : Mix(low, mid, h * 2.0f);
}

float EspGeometry::DistanceAlpha(const Settings &s, float distance)
{
    if (!s.distanceFade || !Finite(distance)) return 1.0f;
    const float minimum = s.fadeMinAlpha / 100.0f;
    const float t = Ramp(distance, static_cast<float>(s.fadeStart), static_cast<float>(s.fadeEnd));
    return 1.0f + (minimum - 1.0f) * t;
}

float EspGeometry::DistanceRamp(const Settings &s, float distance)
{
    if (!Finite(distance)) return 1.0f;
    return 1.0f - Ramp(distance, static_cast<float>(s.fadeStart), static_cast<float>(s.fadeEnd));
}

float EspGeometry::SkeletonAlpha(const Settings &s, float distance)
{
    const float nearAlpha = s.skeletonAlpha / 255.0f;
    if (!s.skeletonFade) return nearAlpha;
    const float farAlpha = s.skeletonFadeMin / 255.0f;
    const float d = Finite(distance) ? distance : static_cast<float>(s.skeletonFadeNear);
    const float t = Ramp(d, static_cast<float>(s.skeletonFadeNear), static_cast<float>(s.skeletonFadeFar));
    return nearAlpha + (farAlpha - nearAlpha) * t;
}

float EspGeometry::TextScale(const Settings &s, float distance)
{
    if (!s.textScaleByDistance || !Finite(distance)) return 1.0f;
    const float t = Ramp(distance, static_cast<float>(s.textScaleNear), static_cast<float>(s.textScaleFar));
    const float nearScale = s.textScaleMax / 100.0f, farScale = s.textScaleMin / 100.0f;
    return nearScale + (farScale - nearScale) * t;
}

float EspGeometry::LineScale(const Settings &s, float dpi, float pixelScale, bool aimTarget)
{
    float scale = (s.dpiScaling && Finite(dpi) && dpi > 0.0f) ? dpi : 1.0f;
    scale *= s.thicknessScale / 100.0f;
    if (aimTarget && s.aimHighlight) scale *= s.aimThickness / 100.0f;
    if (Finite(pixelScale) && pixelScale > 0.0f) scale *= pixelScale;
    return scale;
}

EspGeometry::SkeletonMetrics EspGeometry::SkeletonSizes(const Settings &s, float headPelvisPx, float lineScale)
{
    float sizeFactor = 0.5f;
    if (Finite(headPelvisPx) && headPelvisPx >= 0.0f && lineScale > 0.0f)
        sizeFactor = fminf(1.0f, headPelvisPx / (120.0f * lineScale));
    SkeletonMetrics m = {};
    m.bone = s.boneThickness > 0 ? s.boneThickness / 10.0f * lineScale : (1.0f + 0.5f * sizeFactor) * lineScale;
    m.joint = s.jointSize > 0 ? s.jointSize / 10.0f * lineScale : (1.0f + sizeFactor) * lineScale;
    m.outline = s.outline ? s.boneOutline / 10.0f * lineScale : 0.0f;
    m.headThickness = s.headThickness > 0 ? s.headThickness / 10.0f * lineScale : 0.0f;
    m.headScale = s.headScale / 100.0f;
    return m;
}

EspGeometry::BarLayout EspGeometry::PlaceHealthBar(const Settings &s, float l, float t, float r, float b,
                                                   float width, float pixelScale)
{
    if (!Finite(width) || width < 2.0f) width = 2.0f;
    if (width > 20.0f) width = 20.0f;
    if (!Finite(pixelScale) || !(pixelScale > 0.0f)) pixelScale = 1.0f;
    const float w = width * pixelScale;
    const float gap = s.barGap / 10.0f * pixelScale;
    const float ratio = s.barLength / 100.0f;
    BarLayout bar = {};
    bar.vertical = s.barPosition == 0 || s.barPosition == 1;
    if (bar.vertical)
    {
        const float span = (b - t) * ratio, start = t + ((b - t) - span) * 0.5f;
        bar.y0 = start;
        bar.y1 = start + span;
        if (s.barPosition == 0)
        {
            bar.x1 = l - gap;
            bar.x0 = bar.x1 - w;
        } else
        {
            bar.x0 = r + gap;
            bar.x1 = bar.x0 + w;
        }
    } else
    {
        const float span = (r - l) * ratio, start = l + ((r - l) - span) * 0.5f;
        bar.x0 = start;
        bar.x1 = start + span;
        if (s.barPosition == 2)
        {
            bar.y1 = t - gap;
            bar.y0 = bar.y1 - w;
        } else
        {
            bar.y0 = b + gap;
            bar.y1 = bar.y0 + w;
        }
    }
    return bar;
}

unsigned EspGeometry::BuildHealthBar(const Settings &s, const BarLayout &bar, float health, float trail,
                                     const Rgba &team, float alpha, float seconds, float pixelScale,
                                     BarRect (&out)[kMaxBarRects])
{
    if (!Finite(pixelScale) || !(pixelScale > 0.0f)) pixelScale = 1.0f;
    const float x0 = bar.x0, y0 = bar.y0, x1 = bar.x1, y1 = bar.y1;
    const float length = bar.vertical ? y1 - y0 : x1 - x0;
    const float thickness = bar.vertical ? x1 - x0 : y1 - y0;
    if (!Finite(x0) || !Finite(y0) || !Finite(x1) || !Finite(y1) || !(length >= 6.0f) || !(thickness > 0.0f))
        return 0;
    health = Clamp01(health);
    trail = Clamp01(trail);
    if (trail < health) trail = health;
    if (s.barHideFull && health >= 0.999f) return 0;
    alpha = Clamp01(alpha);
    unsigned n = 0;
    const auto rect = [&](float ax, float ay, float bx, float by, const Rgba &c00, const Rgba &c10,
                          const Rgba &c11, const Rgba &c01, float rounding)
    {
        if (n >= kMaxBarRects || !(bx > ax) || !(by > ay)) return;
        BarRect &r = out[n++];
        r.x0 = ax;
        r.y0 = ay;
        r.x1 = bx;
        r.y1 = by;
        r.c[0] = Scaled(c00, alpha);
        r.c[1] = Scaled(c10, alpha);
        r.c[2] = Scaled(c11, alpha);
        r.c[3] = Scaled(c01, alpha);
        r.rounding = rounding;
    };
    const auto flat = [&](float ax, float ay, float bx, float by, const Rgba &c, float rounding)
    {
        rect(ax, ay, bx, by, c, c, c, c, rounding);
    };
    const float px = pixelScale;
    const float round = static_cast<float>(s.barRounding) * px;
    // Border, then track.
    const Rgba border = FromInts(s.barBorder);
    if (border.a > 0.0f)
        flat(x0 - px, y0 - px, x1 + px, y1 + px, border, round > 0.0f ? round + px : 0.0f);
    flat(x0, y0, x1, y1, FromInts(s.barBackground), round);
    // Fill and trail extents along the bar (vertical: grows upward; horizontal: grows right).
    float fx0 = x0, fy0 = y0, fx1 = x1, fy1 = y1, tx0 = x0, ty0 = y0, tx1 = x1, ty1 = y1;
    if (bar.vertical)
    {
        fy0 = y1 - length * health;
        ty0 = y1 - length * trail;
        ty1 = fy0;
    } else
    {
        fx1 = x0 + length * health;
        tx0 = fx1;
        tx1 = x0 + length * trail;
    }
    if (s.barTrail && (bar.vertical ? ty1 - ty0 : tx1 - tx0) >= 0.5f)
        flat(tx0, ty0, tx1, ty1, FromInts(s.barTrailColor), 0.0f);
    float pulse = 1.0f;
    if (s.barPulse && health * 100.0f < static_cast<float>(s.barPulseThreshold))
    {
        const float hz = s.barPulseSpeed / 10.0f;
        pulse = 0.70f + 0.30f * (0.5f + 0.5f * sinf(seconds * 6.2831853f * hz));
    }
    const float fillLength = bar.vertical ? fy1 - fy0 : fx1 - fx0;
    if (fillLength >= 0.5f)
    {
        Rgba c = s.barColorMode == 1 ? FromInts(s.barSolidColor) : s.barColorMode == 2 ? team : HealthColor(s, health);
        c.a *= pulse;
        const Rgba light = Lighten(c, 0.30f), dark = Darken(c, 0.68f);
        if (s.barFillStyle == 1)
            flat(fx0, fy0, fx1, fy1, c, 0.0f);
        else if (s.barFillStyle == 2)
            rect(fx0, fy0, fx1, fy1, light, dark, dark, light, 0.0f);
        else
            rect(fx0, fy0, fx1, fy1, light, light, dark, dark, 0.0f);
        const Rgba white = {1.0f, 1.0f, 1.0f, 1.0f};
        if (s.barFillStyle == 0 && thickness >= 4.0f * px)
        {
            const float gloss = fmaxf(px, thickness * 0.35f);
            const Rgba g0 = {1.0f, 1.0f, 1.0f, 0.20f * pulse}, g1 = {1.0f, 1.0f, 1.0f, 0.05f * pulse};
            if (bar.vertical) rect(fx0, fy0, fx0 + gloss, fy1, g0, g0, g1, g1, 0.0f);
            else rect(fx0, fy0, fx1, fy0 + gloss, g0, g1, g1, g0, 0.0f);
        }
        if (fillLength >= 2.0f * px)
        {
            const Rgba cap = Scaled(white, 0.80f * pulse);
            if (bar.vertical) flat(fx0, fy0, fx1, fy0 + px, cap, 0.0f);
            else flat(fx1 - px, fy0, fx1, fy1, cap, 0.0f);
        }
    }
    // Segment separators, or quarter ticks on long continuous bars.
    if (s.barSegments >= 2)
    {
        const Rgba gap = border.a > 0.0f ? border : Rgba{0.0f, 0.0f, 0.0f, 0.85f};
        for (int k = 1; k < s.barSegments; ++k)
        {
            const float at = length * static_cast<float>(k) / static_cast<float>(s.barSegments);
            if (bar.vertical)
            {
                const float y = floorf(y1 - at);
                flat(x0, y, x1, y + px, gap, 0.0f);
            } else
            {
                const float x = floorf(x0 + at);
                flat(x, y0, x + px, y1, gap, 0.0f);
            }
        }
    } else if (s.barTicks && length >= 36.0f * px)
    {
        const Rgba tick = {0.0f, 0.0f, 0.0f, 0.55f};
        for (int k = 1; k <= 3; ++k)
        {
            const float at = length * 0.25f * static_cast<float>(k);
            if (bar.vertical)
            {
                const float y = floorf(y1 - at);
                flat(x0, y, x1, y + px, tick, 0.0f);
            } else
            {
                const float x = floorf(x0 + at);
                flat(x, y0, x + px, y1, tick, 0.0f);
            }
        }
    }
    return n;
}

EspGeometry::PlayerColors EspGeometry::ResolveColors(const Settings &s, const LegacyColors &legacy, bool enemy,
                                                     bool aimTarget, float health)
{
    PlayerColors p = {};
    p.team = FromRgb(enemy ? legacy.enemyBox : legacy.friendBox, 1.0f);
    const bool aim = aimTarget && s.aimHighlight;
    const Rgba aimColor = FromInts(s.aimColor);
    p.box = aim ? aimColor : p.team;
    p.box.a *= s.boxAlpha / 255.0f;
    const bool ally = !enemy && s.teamSkeletonColors;
    if (s.skeletonColorMode == 1)
    {
        p.bone = HealthColor(s, health);
        p.joint = p.bone;
    } else
    {
        p.bone = ally ? FromInts(s.allyBoneColor) : FromRgb(legacy.bone, 1.0f);
        p.joint = ally ? FromInts(s.allyJointColor) : FromRgb(legacy.joint, 1.0f);
    }
    if (aim) p.bone = aimColor;
    p.head = s.headColorOverride ? FromInts(s.headColor) : p.joint;
    return p;
}

float EspGeometry::SubjectAlpha(const Settings &s, float distance, float fade)
{
    return Clamp01(s.masterAlpha / 100.0f * DistanceAlpha(s, distance) * Clamp01(fade));
}
