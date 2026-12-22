#include "EspDraw.h"
#include <Windows.h>
#include "features.h"
#include "menu.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

using EspGeometry::Rgba;
using EspStyleConfig::Settings;

namespace
{
    constexpr float kPi = 3.14159265f;

    bool Finite(float value)
    {
        return EspGeometry::Finite(value);
    }

    ImU32 ToU32(const Rgba &c)
    {
        const auto channel = [](float v) -> int
        {
            if (!(v > 0.0f)) return 0;
            if (v >= 1.0f) return 255;
            return static_cast<int>(v * 255.0f + 0.5f);
        };
        return IM_COL32(channel(c.r), channel(c.g), channel(c.b), channel(c.a));
    }

    bool ToScreen(const EspDraw::Canvas &c, float x, float y, float z, float &sx, float &sy)
    {
        const float *m = c.matrix;
        const float w = m[3] * x + m[7] * y + m[11] * z + m[15];
        if (!Finite(w) || w < 0.01f) return false;
        const float cx = m[0] * x + m[4] * y + m[8] * z + m[12];
        const float cy = m[1] * x + m[5] * y + m[9] * z + m[13];
        sx = c.x + c.w * 0.5f * (1.0f + cx / w);
        sy = c.y + c.h * 0.5f * (1.0f - cy / w);
        return Finite(sx) && Finite(sy);
    }

    // ── Look: which elements are drawn and in which colours ───────────────

    struct Look
    {
        Rgba box, bone, joint, head;
        bool drawBox, skeleton, joints, headCircle, bar;
        bool tinted;
        float tint[4]; // behind-wall tint (preview of the scene's hidden pass)
    };

    Rgba Tint(const Look &look, const Rgba &c)
    {
        if (!look.tinted) return c;
        return {c.r * look.tint[0], c.g * look.tint[1], c.b * look.tint[2], c.a * look.tint[3]};
    }

    Look MakeLook(const Settings &s, const EspDraw::Options &o, const EspDraw::Subject &p,
                  const EspGeometry::PlayerColors &colors)
    {
        Look look = {};
        look.box = colors.box;
        look.bone = colors.bone;
        look.joint = colors.joint;
        look.head = colors.head;
        look.drawBox = s.showBox != 0;
        look.skeleton = s.showSkeleton != 0;
        look.joints = s.showJoints != 0;
        look.headCircle = s.showHeadCircle != 0;
        look.bar = o.showHealth && s.showHealthBar;
        look.tint[0] = look.tint[1] = look.tint[2] = look.tint[3] = 1.0f;
        if (!p.occluded) return look;
        if (s.occludedMode == 1)
        {
            look.drawBox = look.skeleton = look.joints = look.headCircle = look.bar = false;
            return look;
        }
        if (!s.wallBox) look.drawBox = false;
        if (!s.wallSkeleton) look.skeleton = look.joints = look.headCircle = false;
        if (!s.wallHealth) look.bar = false;
        if (s.occludedColors)
        {
            const Rgba box = EspGeometry::FromInts(s.boxHiddenColor);
            const Rgba bones = EspGeometry::FromInts(s.skeletonHiddenColor);
            look.box = {box.r, box.g, box.b, box.a * look.box.a};
            look.bone = {bones.r, bones.g, bones.b, bones.a * look.bone.a};
            look.joint = {bones.r, bones.g, bones.b, bones.a * look.joint.a};
            look.head = {bones.r, bones.g, bones.b, bones.a * look.head.a};
        }
        if (s.occludedMode == 0)
        {
            look.tinted = true;
            look.tint[0] = look.tint[1] = look.tint[2] = s.occludedBrightness / 100.0f;
            look.tint[3] = s.occludedAlpha / 100.0f;
        }
        return look;
    }

    // ── Text ──────────────────────────────────────────────────────────────

    void Sanitize(const char *source, char (&text)[160])
    {
        size_t i = 0;
        for (; source && i + 1 < sizeof(text) && source[i]; ++i)
        {
            const unsigned char value = static_cast<unsigned char>(source[i]);
            text[i] = value < 0x20 || value == 0x7F ? ' ' : source[i];
        }
        text[i] = '\0';
    }

    ImVec2 TextSize(float size, const char *text)
    {
        // CalcTextSizeA's third argument is wrap width, NOT font size.
        return ImGui::GetFont()->CalcTextSizeA(size, 1.0e30f, 0.0f, text);
    }

    // Text with the style's effect (none / shadow / outline) and optional background.
    void Text(const EspDraw::Canvas &c, const Settings &s, float size, float x, float y, const Rgba &color,
              const char *text, float alpha)
    {
        ImFont *font = ImGui::GetFont();
        const Rgba body = EspGeometry::Scaled(color, alpha);
        if (!(body.a > 0.003f)) return;
        if (s.textBackground)
        {
            const ImVec2 sz = TextSize(size, text);
            const Rgba bg = EspGeometry::Scaled(EspGeometry::FromInts(s.textBackgroundColor), alpha);
            c.list->AddRectFilled(ImVec2(x - 2.0f, y - 1.0f), ImVec2(x + sz.x + 2.0f, y + sz.y + 1.0f), ToU32(bg), 2.0f);
        }
        const ImU32 shade = ToU32({0.0f, 0.0f, 0.0f, 0.78f * body.a});
        if (s.textEffect == 1)
            c.list->AddText(font, size, ImVec2(x + 1.0f, y + 1.0f), shade, text);
        else if (s.textEffect == 2)
        {
            static const float offsets[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}};
            for (const auto &d: offsets)
                c.list->AddText(font, size, ImVec2(x + d[0], y + d[1]), shade, text);
        }
        c.list->AddText(font, size, ImVec2(x, y), ToU32(body), text);
    }

    // ── Skeleton (clip-space clipped, same as the previous overlay) ───────

    struct ClipPoint
    {
        double x, y, w;
        bool valid;
    };

    constexpr double kNearW = static_cast<double>(0.01f);

    ClipPoint MakeClipPoint(const SkeletonJoint &bone, const float *m)
    {
        ClipPoint point = {};
        if (!Finite(bone.x) || !Finite(bone.y) || !Finite(bone.z)) return point;
        const double x = bone.x, y = bone.y, z = bone.z;
        point.x = m[0] * x + m[4] * y + m[8] * z + m[12];
        point.y = m[1] * x + m[5] * y + m[9] * z + m[13];
        point.w = m[3] * x + m[7] * y + m[11] * z + m[15];
        point.valid = isfinite(point.x) && isfinite(point.y) && isfinite(point.w);
        return point;
    }

    double ClipDistance(const ClipPoint &point, int plane)
    {
        switch (plane)
        {
            case 0: return point.w - kNearW;
            case 1: return point.x + point.w;
            case 2: return point.w - point.x;
            case 3: return point.y + point.w;
            default: return point.w - point.y;
        }
    }

    bool ClipLine(ClipPoint &a, ClipPoint &b)
    {
        if (!a.valid || !b.valid) return false;
        for (int plane = 0; plane < 5; ++plane)
        {
            const double da = ClipDistance(a, plane), db = ClipDistance(b, plane);
            if (da < 0.0 && db < 0.0) return false;
            if ((da < 0.0) != (db < 0.0))
            {
                const double t = da / (da - db);
                ClipPoint cut = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.w + (b.w - a.w) * t, true};
                if (plane == 0) cut.w = kNearW;
                else if (plane == 1) cut.x = -cut.w;
                else if (plane == 2) cut.x = cut.w;
                else if (plane == 3) cut.y = -cut.w;
                else cut.y = cut.w;
                if (!isfinite(cut.x) || !isfinite(cut.y) || !isfinite(cut.w)) return false;
                if (da < 0.0) a = cut;
                else b = cut;
            }
        }
        return a.w >= kNearW && b.w >= kNearW;
    }

    bool Inside(const ClipPoint &point)
    {
        if (!point.valid) return false;
        for (int plane = 0; plane < 5; ++plane)
            if (ClipDistance(point, plane) < 0.0) return false;
        return true;
    }

    ImVec2 ScreenPoint(const EspDraw::Canvas &c, const ClipPoint &point)
    {
        const double nx = fmax(-1.0, fmin(1.0, point.x / point.w));
        const double ny = fmax(-1.0, fmin(1.0, point.y / point.w));
        return ImVec2(c.x + static_cast<float>((0.5 + 0.5 * nx) * c.w), c.y + static_cast<float>((0.5 - 0.5 * ny) * c.h));
    }

    // Camera-facing marker of 0.14 world units around the head hit centre.
    float HeadRadius(const EspDraw::Canvas &c, const ClipPoint &head)
    {
        if (!head.valid || head.w < kNearW) return 0.0f;
        const float *m = c.matrix;
        double upX = m[1], upY = m[5], upZ = m[9];
        const double depthX = m[3], depthY = m[7], depthZ = m[11];
        const double depthLength2 = depthX * depthX + depthY * depthY + depthZ * depthZ;
        if (depthLength2 > 0.0)
        {
            const double parallel = (upX * depthX + upY * depthY + upZ * depthZ) / depthLength2;
            upX -= parallel * depthX;
            upY -= parallel * depthY;
            upZ -= parallel * depthZ;
        }
        const double radius = 0.14 * sqrt(upX * upX + upY * upY + upZ * upZ) * (0.5 * c.h) / head.w;
        const double diagonal = sqrt(static_cast<double>(c.w) * c.w + static_cast<double>(c.h) * c.h);
        if (!isfinite(radius) || radius <= 0.0 || radius > diagonal) return 0.0f;
        return static_cast<float>(radius);
    }

    void DrawSkeleton(const EspDraw::Canvas &c, const Settings &s, const Look &look, const SkeletonSnapshot &skeleton,
                      float distance, float alpha, float lineScale)
    {
        if (!look.skeleton && !look.joints && !look.headCircle) return;
        if (skeleton.jointCount <= 0 || skeleton.jointCount > SKELETON_JOINT_CAPACITY) return;
        for (int i = 0; i < 16; ++i)
            if (!Finite(c.matrix[i])) return;
        ClipPoint points[SKELETON_JOINT_CAPACITY] = {};
        for (int i = 0; i < skeleton.jointCount; ++i)
            if (IsSkeletonJointValid(skeleton, i)) points[i] = MakeClipPoint(skeleton.joints[i], c.matrix);
        float span = -1.0f;
        if (points[SKEL_HEAD].valid && points[SKEL_PELVIS].valid && points[SKEL_HEAD].w >= kNearW &&
            points[SKEL_PELVIS].w >= kNearW)
        {
            const double dx = (points[SKEL_HEAD].x / points[SKEL_HEAD].w - points[SKEL_PELVIS].x / points[SKEL_PELVIS].w) *
                              (0.5 * c.w);
            const double dy = (points[SKEL_HEAD].y / points[SKEL_HEAD].w - points[SKEL_PELVIS].y / points[SKEL_PELVIS].w) *
                              (0.5 * c.h);
            span = static_cast<float>(sqrt(dx * dx + dy * dy));
        }
        const EspGeometry::SkeletonMetrics size = EspGeometry::SkeletonSizes(s, span, lineScale);
        const float fade = EspGeometry::SkeletonAlpha(s, distance) * alpha;
        const ImU32 bone = ToU32(Tint(look, EspGeometry::Scaled(look.bone, fade)));
        const ImU32 joint = ToU32(Tint(look, EspGeometry::Scaled(look.joint, fade)));
        const ImU32 head = ToU32(Tint(look, EspGeometry::Scaled(look.head, fade)));
        const ImU32 outline = ToU32(Tint(look, {0.0f, 0.0f, 0.0f, fade}));
        ImVec2 ends[SKELETON_JOINT_CAPACITY][2];
        bool visible[SKELETON_JOINT_CAPACITY] = {}, used[SKELETON_JOINT_CAPACITY] = {};
        for (int i = 0; i < skeleton.jointCount; ++i)
        {
            const int parent = skeleton.parents[i];
            if (parent == i || !IsSkeletonJointValid(skeleton, i) || !IsSkeletonJointValid(skeleton, parent)) continue;
            ClipPoint a = points[parent], b = points[i];
            if (!ClipLine(a, b)) continue;
            ends[i][0] = ScreenPoint(c, a);
            ends[i][1] = ScreenPoint(c, b);
            visible[i] = true;
            used[parent] = used[i] = true;
        }
        ImDrawList *dl = c.list;
        if (look.skeleton)
        {
            if (size.outline > 0.0f)
                for (int i = 0; i < skeleton.jointCount; ++i)
                    if (visible[i]) dl->AddLine(ends[i][0], ends[i][1], outline, size.bone + size.outline);
            for (int i = 0; i < skeleton.jointCount; ++i)
                if (visible[i]) dl->AddLine(ends[i][0], ends[i][1], bone, size.bone);
        }
        if (look.joints)
            for (int i = 0; i < skeleton.jointCount; ++i)
            {
                if (!used[i] || !Inside(points[i])) continue;
                const ImVec2 p = ScreenPoint(c, points[i]);
                const float r = size.joint;
                if (s.jointShape == 1) dl->AddRectFilled(ImVec2(p.x - r, p.y - r), ImVec2(p.x + r, p.y + r), joint);
                else dl->AddCircleFilled(p, r, joint);
            }
        if (!look.headCircle || !skeleton.hasHeadHitCenter || !IsSkeletonJointValid(skeleton, SKEL_HEAD)) return;
        const ClipPoint hit = MakeClipPoint(skeleton.headHitCenter, c.matrix);
        if (!Inside(hit)) return;
        const float radius = HeadRadius(c, hit) * size.headScale;
        if (!(radius > 0.0f)) return;
        const ImVec2 center = ScreenPoint(c, hit);
        const float ring = size.headThickness > 0.0f ? size.headThickness : fminf(size.bone, radius * 0.25f);
        const float edge = size.outline > 0.0f ? fminf(size.outline, radius * 0.2f) : 0.0f;
        // Join the real head pivot to the head circle, ending at its circumference.
        if (look.skeleton)
        {
            ClipPoint a = points[SKEL_HEAD], b = hit;
            if (ClipLine(a, b))
            {
                const ImVec2 start = ScreenPoint(c, a);
                const double dx = static_cast<double>(start.x) - center.x, dy = static_cast<double>(start.y) - center.y;
                const double length = sqrt(dx * dx + dy * dy);
                if (isfinite(length) && length > radius)
                {
                    const double k = radius / length;
                    const ImVec2 end(static_cast<float>(center.x + dx * k), static_cast<float>(center.y + dy * k));
                    if (size.outline > 0.0f) dl->AddLine(start, end, outline, size.bone + size.outline);
                    dl->AddLine(start, end, bone, size.bone);
                }
            }
        }
        if (s.headFilled)
        {
            if (edge > 0.0f) dl->AddCircleFilled(center, radius + edge, outline);
            dl->AddCircleFilled(center, radius, head);
            return;
        }
        if (edge > 0.0f) dl->AddCircle(center, radius, outline, 0, ring + edge);
        dl->AddCircle(center, radius, head, 0, ring);
    }

    // ── Boxes ─────────────────────────────────────────────────────────────

    void DrawBox3D(const EspDraw::Canvas &c, const Settings &s, const EspGeometry::OrientedBox &box, const Rgba &color,
                   bool corner, float ratio, float lineScale)
    {
        float corners[8][3];
        EspGeometry::BoxCorners(box, corners);
        float sx[8], sy[8];
        bool ok[8];
        for (int i = 0; i < 8; ++i) ok[i] = ToScreen(c, corners[i][0], corners[i][1], corners[i][2], sx[i], sy[i]);
        const float th = s.box3dThickness / 10.0f * lineScale;
        const float extra = s.outline ? s.outlineThickness / 10.0f * lineScale : 0.0f;
        const ImU32 outline = ToU32({0.0f, 0.0f, 0.0f, s.outlineAlpha / 255.0f * color.a});
        const ImU32 body = ToU32(color);
        const float t0 = fminf(fmaxf(ratio, 0.05f), 0.5f);
        int first = 0, edges = 12;
        EspGeometry::BoxEdgeRange(s.box3dFaces, first, edges);
        for (int pass = 0; pass < 2; ++pass)
        {
            if (pass == 0 && !(extra > 0.0f)) continue;
            const ImU32 col = pass ? body : outline;
            const float width = pass ? th : th + extra;
            for (int e = first; e < first + edges; ++e)
            {
                const int a = EspGeometry::kBoxEdges[e][0], b = EspGeometry::kBoxEdges[e][1];
                if (!ok[a] || !ok[b]) continue;
                if (!corner)
                {
                    c.list->AddLine(ImVec2(sx[a], sy[a]), ImVec2(sx[b], sy[b]), col, width);
                    continue;
                }
                const float dx = sx[b] - sx[a], dy = sy[b] - sy[a];
                if (dx * dx + dy * dy < 1.0f) continue;
                const float t1 = 1.0f - t0;
                c.list->AddLine(ImVec2(sx[a], sy[a]), ImVec2(sx[a] + dx * t0, sy[a] + dy * t0), col, width);
                c.list->AddLine(ImVec2(sx[a] + dx * t1, sy[a] + dy * t1), ImVec2(sx[b], sy[b]), col, width);
            }
        }
    }

    void DrawBox2D(const EspDraw::Canvas &c, const Settings &s, const float (&b)[4], const Rgba &color, bool corner,
                   float ratio, float lineScale, float alpha, const Look &look)
    {
        const ImVec2 p0(b[0], b[1]), p1(b[2], b[3]);
        const float rounding = corner ? 0.0f : static_cast<float>(s.boxRounding);
        if (s.boxFill)
        {
            const ImU32 top = ToU32(Tint(look, EspGeometry::Scaled(EspGeometry::FromInts(s.fillColor), alpha)));
            if (s.fillGradient)
            {
                const ImU32 bottom = ToU32(Tint(look, EspGeometry::Scaled(EspGeometry::FromInts(s.fillColor2), alpha)));
                c.list->AddRectFilledMultiColor(p0, p1, top, top, bottom, bottom);
            } else
            {
                c.list->AddRectFilled(p0, p1, top, rounding);
            }
        }
        const float th = s.boxThickness / 10.0f * lineScale;
        const float extra = s.outline ? s.outlineThickness / 10.0f * lineScale : 0.0f;
        const ImU32 outline = ToU32({0.0f, 0.0f, 0.0f, s.outlineAlpha / 255.0f * color.a});
        const ImU32 body = ToU32(color);
        if (!corner)
        {
            if (extra > 0.0f) c.list->AddRect(p0, p1, outline, rounding, th + extra);
            c.list->AddRect(p0, p1, body, rounding, th);
            return;
        }
        const float k = fminf(fmaxf(ratio, 0.05f), 0.5f);
        const float x0 = b[0], y0 = b[1], x1 = b[2], y1 = b[3];
        const float cl = (x1 - x0) * k, ch = (y1 - y0) * k;
        for (int pass = 0; pass < 2; ++pass)
        {
            if (pass == 0 && !(extra > 0.0f)) continue;
            const ImU32 col = pass ? body : outline;
            const float w = pass ? th : th + extra;
            c.list->AddLine(ImVec2(x0, y0), ImVec2(x0 + cl, y0), col, w);
            c.list->AddLine(ImVec2(x0, y0), ImVec2(x0, y0 + ch), col, w);
            c.list->AddLine(ImVec2(x1, y0), ImVec2(x1 - cl, y0), col, w);
            c.list->AddLine(ImVec2(x1, y0), ImVec2(x1, y0 + ch), col, w);
            c.list->AddLine(ImVec2(x0, y1), ImVec2(x0 + cl, y1), col, w);
            c.list->AddLine(ImVec2(x0, y1), ImVec2(x0, y1 - ch), col, w);
            c.list->AddLine(ImVec2(x1, y1), ImVec2(x1 - cl, y1), col, w);
            c.list->AddLine(ImVec2(x1, y1), ImVec2(x1, y1 - ch), col, w);
        }
    }

    void DrawBar(const EspDraw::Canvas &c, const Settings &s, const EspGeometry::BarLayout &layout,
                 const EspDraw::Subject &p, const Rgba &team, float alpha, const Look &look)
    {
        EspGeometry::BarRect rects[EspGeometry::kMaxBarRects];
        const unsigned n = EspGeometry::BuildHealthBar(s, layout, p.health, p.trail, team, alpha, c.seconds, 1.0f, rects);
        for (unsigned i = 0; i < n; ++i)
        {
            const auto &r = rects[i];
            const ImVec2 a(r.x0, r.y0), b(r.x1, r.y1);
            if (r.rounding > 0.0f)
            {
                c.list->AddRectFilled(a, b, ToU32(Tint(look, r.c[0])), r.rounding);
                continue;
            }
            c.list->AddRectFilledMultiColor(a, b, ToU32(Tint(look, r.c[0])), ToU32(Tint(look, r.c[1])),
                                            ToU32(Tint(look, r.c[2])), ToU32(Tint(look, r.c[3])));
        }
    }

    // ── Snapline ──────────────────────────────────────────────────────────

    void DrawSnapline(const EspDraw::Canvas &c, const Settings &s, const EspDraw::Options &o, const EspDraw::Subject &p,
                      const float (&b)[4], const Rgba &boxColor, float alpha)
    {
        if (o.snaplineMode == 2) return;
        const float cx = c.x + c.w * 0.5f;
        const float ax = cx;
        const float ay = s.snapFromCenter ? c.y + c.h * 0.5f : (o.snaplineMode == 0 ? c.y : c.y + c.h);
        float bx = (b[0] + b[2]) * 0.5f;
        float by = o.snaplineMode == 0 ? b[1] : b[3];
        if (s.snapEnd == 1) by = b[1];
        else if (s.snapEnd == 2) by = b[3];
        else if (s.snapEnd == 3) by = (b[1] + b[3]) * 0.5f;
        else if (s.snapEnd == 4)
        {
            const SkeletonJoint *head = p.head;
            if (!head && p.skeleton && IsSkeletonJointValid(*p.skeleton, SKEL_HEAD)) head = &p.skeleton->joints[SKEL_HEAD];
            float hx = 0.0f, hy = 0.0f;
            if (head && ToScreen(c, head->x, head->y, head->z, hx, hy))
            {
                bx = hx;
                by = hy;
            } else
            {
                by = b[1];
            }
        }
        Rgba color = s.snapColorMode == 0 ? boxColor : EspGeometry::FromInts(s.snapColor);
        float a = alpha;
        if (s.snapFade) a *= EspGeometry::DistanceRamp(s, p.distance);
        color = EspGeometry::Scaled(color, a);
        if (!(color.a > 0.003f)) return;
        const float width = o.snaplineWidth * s.thicknessScale / 100.0f;
        const ImU32 body = ToU32(color);
        const ImU32 shade = ToU32({0.0f, 0.0f, 0.0f, 0.6f * color.a});
        const auto segment = [&](float x0, float y0, float x1, float y1)
        {
            if (s.snapOutline) c.list->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), shade, width + 2.0f);
            c.list->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), body, width);
        };
        if (o.snaplineDashed != 1 && o.snaplineDashed != 2)
        {
            segment(ax, ay, bx, by);
            return;
        }
        const float dx = bx - ax, dy = by - ay;
        const float len = sqrtf(dx * dx + dy * dy);
        if (!(len > 1e-3f)) return;
        const float ux = dx / len, uy = dy / len;
        const float dash = s.snapDash / 10.0f, gap = s.snapGap / 10.0f, period = dash + gap;
        float offset = 0.0f;
        if (o.snaplineDashed == 2) offset = fmodf(c.seconds * static_cast<float>(s.snapSpeed), period);
        for (float t = -offset; t < len; t += period)
        {
            const float t0 = t < 0.0f ? 0.0f : t;
            const float t1 = t + dash > len ? len : t + dash;
            if (t1 > t0) segment(ax + ux * t0, ay + uy * t0, ax + ux * t1, ay + uy * t1);
        }
    }

    // ── Head arrow ────────────────────────────────────────────────────────

    void DrawArrow(const EspDraw::Canvas &c, const Settings &s, float fx, float tipY, float size, const Rgba &color,
                   float lineScale)
    {
        const float aw = size, ah = size * 1.33f;
        if (s.arrowBob) tipY += sinf(c.seconds * 2.0f * kPi * 1.2f) * 2.0f * lineScale;
        const float baseY = tipY - ah;
        const ImU32 body = ToU32(color);
        const ImU32 shade = ToU32({0.0f, 0.0f, 0.0f, 0.85f * color.a});
        const float edge = 1.5f * lineScale;
        if (s.arrowShape == 2)
        {
            const ImVec2 pts[3] = {ImVec2(fx - aw, baseY), ImVec2(fx, tipY), ImVec2(fx + aw, baseY)};
            const float th = fmaxf(2.0f, aw * 0.35f);
            if (s.arrowOutline) c.list->AddPolyline(pts, 3, shade, th + 2.0f * edge);
            c.list->AddPolyline(pts, 3, body, th);
            return;
        }
        if (s.arrowShape == 1)
        {
            c.list->AddTriangleFilled(ImVec2(fx, tipY), ImVec2(fx - aw, baseY), ImVec2(fx + aw, baseY), body);
            if (s.arrowOutline)
                c.list->AddTriangle(ImVec2(fx, tipY), ImVec2(fx - aw, baseY), ImVec2(fx + aw, baseY), shade, edge);
            return;
        }
        const float notchY = baseY + ah * 0.35f;
        c.list->AddTriangleFilled(ImVec2(fx, tipY), ImVec2(fx - aw, baseY), ImVec2(fx, notchY), body);
        c.list->AddTriangleFilled(ImVec2(fx, tipY), ImVec2(fx, notchY), ImVec2(fx + aw, baseY), body);
        if (s.arrowOutline)
        {
            const ImVec2 pts[4] = {ImVec2(fx, tipY), ImVec2(fx - aw, baseY), ImVec2(fx, notchY), ImVec2(fx + aw, baseY)};
            c.list->AddPolyline(pts, 4, shade, edge, ImDrawFlags_Closed);
        }
    }

    void FormatDistance(const Settings &s, float distance, char (&text)[32])
    {
        const int decimals = s.distanceDecimals < 0 ? 0 : (s.distanceDecimals > 2 ? 2 : s.distanceDecimals);
        sprintf_s(text, sizeof(text), s.distanceUnit ? "%.*fm" : "%.*f", decimals, distance);
    }

    Rgba InfoColor(const Settings &s, const EspDraw::Subject &p, const EspGeometry::PlayerColors &colors)
    {
        if (s.infoColorMode == 0) return {colors.box.r, colors.box.g, colors.box.b, 1.0f};
        if (!p.enemy && s.teamInfoColors) return EspGeometry::FromInts(s.allyInfoColor);
        return EspGeometry::FromInts(s.infoColor);
    }

    // Campaign entity without a humanoid pose: a marker on the verified root.
    void DrawMarker(const EspDraw::Canvas &c, const Settings &s, const EspDraw::Options &o, const EspDraw::Subject &p,
                    const EspGeometry::PlayerColors &colors, float alpha, float lineScale, float textScale)
    {
        float x = 0.0f, y = 0.0f;
        if (!ToScreen(c, p.feet[0], p.feet[1], p.feet[2], x, y)) return;
        const Rgba info = InfoColor(s, p, colors);
        const float textSize = (s.infoTextSize > 0 ? static_cast<float>(s.infoTextSize) : o.hpTextSize) * textScale;
        float bottom = y;
        for (int row = p.rowCount - 1; row >= 0; --row)
        {
            char text[160];
            Sanitize(p.rows[row], text);
            const ImVec2 size = TextSize(textSize, text);
            bottom -= size.y + 2.0f;
            Text(c, s, textSize, x - 6.0f - size.x, bottom, info, text, alpha);
        }
        const Rgba color = EspGeometry::Scaled(s.markerColorMode == 0 ? colors.team : EspGeometry::FromInts(s.markerColor),
                                               alpha);
        const float radius = s.markerRadius / 10.0f * lineScale;
        if (s.markerFilled) c.list->AddCircleFilled(ImVec2(x, y), radius, ToU32(color));
        else c.list->AddCircle(ImVec2(x, y), radius, ToU32(color), 0, lineScale);
        char label[160];
        char name[160];
        Sanitize(p.label ? p.label : "", name);
        char distance[32];
        FormatDistance(s, p.distance, distance);
        if (o.showHealth && o.showDistance) sprintf_s(label, sizeof(label), "%s  HP %.0f  %s", name, p.hp, distance);
        else if (o.showHealth) sprintf_s(label, sizeof(label), "%s  HP %.0f", name, p.hp);
        else if (o.showDistance) sprintf_s(label, sizeof(label), "%s  %s", name, distance);
        else strcpy_s(label, sizeof(label), name);
        Text(c, s, o.hpTextSize * textScale, x + radius + 2.0f, y, color, label, 1.0f);
    }
} // namespace

EspDraw::Options EspDraw::FromMenu()
{
    Options o = {};
    o.box3D = isBox3D;
    o.cornerBox = isCornerBox;
    float ratio = g_CornerLength * 0.01f;
    if (!(ratio >= 0.05f)) ratio = 0.05f;
    if (ratio > 0.5f) ratio = 0.5f;
    o.cornerRatio = ratio;
    o.showHealth = isShowPlayerHealth;
    o.barWidth = g_HealthBarWidth;
    o.hpTextSize = g_HpTextSize;
    o.snaplineMode = g_SnaplineMode;
    o.snaplineDashed = g_SnaplineDashed;
    o.snaplineWidth = g_SnaplineWidth;
    o.showArrow = isShowArrow;
    o.arrowOnFriend = isArrowOnFriend;
    o.arrowSize = g_ArrowSize;
    o.showDistance = isShowDistance;
    o.distanceTextSize = g_DistanceTextSize;
    o.directionIndicator = isDirectionIndicator;
    o.directionArrowSize = g_DirectionArrowSize;
    o.directionDistance = g_DirectionDistance;
    for (int k = 0; k < 3; ++k)
    {
        o.arrowColor[k] = g_ArrowColor[k];
        o.distanceColor[k] = g_DistanceColor[k];
        o.colors.enemyBox[k] = g_EnemyBoxColor[k];
        o.colors.friendBox[k] = g_FriendBoxColor[k];
        o.colors.bone[k] = g_BoneColor[k];
        o.colors.joint[k] = g_JointColor[k];
    }
    return o;
}

float EspDraw::DpiScale()
{
    float scale = ImGui::GetStyle().FontScaleDpi;
    if (const HWND window = static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw))
    {
        const UINT dpi = GetDpiForWindow(window);
        if (dpi != 0) scale = static_cast<float>(dpi) / 96.0f;
    }
    return Finite(scale) && scale > 0.0f ? scale : 1.0f;
}

bool EspDraw::ComputeBounds(const Canvas &c, const Settings &s, const Options &o, const Subject &p, float (&out)[4])
{
    EspGeometry::OrientedBox box = {};
    if (p.skeleton && EspGeometry::FitBox(*p.skeleton, s.boxPadding / 100.0f, s.boxHeadroom / 100.0f, box))
    {
        float corners[8][3];
        EspGeometry::BoxCorners(box, corners);
        float l = 1e30f, t = 1e30f, r = -1e30f, b = -1e30f;
        int count = 0;
        for (int i = 0; i < 8; ++i)
        {
            float x = 0.0f, y = 0.0f;
            if (!ToScreen(c, corners[i][0], corners[i][1], corners[i][2], x, y)) continue;
            l = fminf(l, x);
            r = fmaxf(r, x);
            t = fminf(t, y);
            b = fmaxf(b, y);
            ++count;
        }
        // The 3D box draws every edge whose ends project; the 2D box needs all corners.
        if ((o.box3D ? count >= 2 : count == 8) && r > l && b > t)
        {
            out[0] = l;
            out[1] = t;
            out[2] = r;
            out[3] = b;
            return true;
        }
    }
    if (!p.head) return false;
    // No fitted box: legacy estimate from the feet and the verified head.
    float fx = 0.0f, fy = 0.0f, hx = 0.0f, hy = 0.0f;
    if (!ToScreen(c, p.feet[0], p.feet[1], p.feet[2], fx, fy) || !ToScreen(c, p.head->x, p.head->y, p.head->z, hx, hy))
        return false;
    const float height = fabsf(hy - fy) * 1.2f;
    if (!(height > 0.5f)) return false;
    const float width = height * 0.5f;
    out[0] = fx - width * 0.5f;
    out[1] = fy - height;
    out[2] = out[0] + width;
    out[3] = fy;
    return true;
}

void EspDraw::DrawPlayer(const Canvas &c, const Settings &s, const Options &o, const Subject &p)
{
    if (!c.list || !c.matrix || !(c.w > 0.0f) || !(c.h > 0.0f)) return;
    const float alpha = EspGeometry::SubjectAlpha(s, p.distance, p.fade);
    if (!(alpha > 0.003f)) return;
    const EspGeometry::PlayerColors colors = EspGeometry::ResolveColors(s, o.colors, p.enemy, p.aimTarget, p.health);
    const float lineScale = EspGeometry::LineScale(s, c.dpi, 1.0f, p.aimTarget);
    const float textScale = EspGeometry::TextScale(s, p.distance);
    c.list->PushClipRect(ImVec2(c.x, c.y), ImVec2(c.x + c.w, c.y + c.h), true);
    if (p.marker)
    {
        DrawMarker(c, s, o, p, colors, alpha, lineScale, textScale);
        c.list->PopClipRect();
        return;
    }
    const Look look = MakeLook(s, o, p, colors);
    if (!p.sceneDrawn && p.skeleton) DrawSkeleton(c, s, look, *p.skeleton, p.distance, alpha, lineScale);
    float b[4] = {};
    if (p.hasBounds)
    {
        for (int i = 0; i < 4; ++i) b[i] = p.bounds[i];
    } else if (!ComputeBounds(c, s, o, p, b))
    {
        c.list->PopClipRect();
        return;
    }
    const Rgba boxColor = Tint(look, EspGeometry::Scaled(look.box, alpha));
    if (!p.sceneDrawn && look.drawBox)
    {
        EspGeometry::OrientedBox box = {};
        if (o.box3D && p.skeleton && EspGeometry::FitBox(*p.skeleton, s.boxPadding / 100.0f, s.boxHeadroom / 100.0f, box))
            DrawBox3D(c, s, box, boxColor, o.cornerBox, o.cornerRatio, lineScale);
        else
            DrawBox2D(c, s, b, boxColor, o.cornerBox, o.cornerRatio, lineScale, alpha, look);
    }
    const EspGeometry::BarLayout layout = EspGeometry::PlaceHealthBar(s, b[0], b[1], b[2], b[3], o.barWidth, 1.0f);
    const bool barShown = look.bar && !(s.barHideFull && p.health >= 0.999f);
    if (!p.sceneDrawn && look.bar) DrawBar(c, s, layout, p, colors.team, alpha, look);
    DrawSnapline(c, s, o, p, b, EspGeometry::Scaled(colors.box, 1.0f), alpha);

    // Stacks above and below the box (bar at the top/bottom pushes them out).
    float topCursor = b[1], bottomCursor = b[3];
    if (barShown && s.barPosition == 2) topCursor = layout.y0 - 1.0f;
    if (barShown && s.barPosition == 3) bottomCursor = layout.y1 + 1.0f;

    // ── Health number ──
    float hpTextY = -1.0f;
    if (o.showHealth && s.showHealthText)
    {
        char txt[32];
        if (s.hpFormat == 1) sprintf_s(txt, sizeof(txt), "%.0f%%", p.health * 100.0f);
        else if (s.hpFormat == 2) sprintf_s(txt, sizeof(txt), "%.0f/%.0f", p.hp, p.hpMax);
        else sprintf_s(txt, sizeof(txt), "%.0f", p.hp);
        const float size = o.hpTextSize * textScale;
        const ImVec2 tsz = TextSize(size, txt);
        float x = 0.0f, y = 0.0f;
        if (layout.vertical)
        {
            if (s.hpTextPosition == 1)
            {
                x = (layout.x0 + layout.x1) * 0.5f - tsz.x * 0.5f;
                y = layout.y0 - tsz.y - 2.0f;
            } else if (s.hpTextPosition == 2)
            {
                x = (layout.x0 + layout.x1) * 0.5f - tsz.x * 0.5f;
                y = (layout.y0 + layout.y1) * 0.5f - tsz.y * 0.5f;
            } else
            {
                x = s.barPosition == 0 ? layout.x0 - tsz.x - 4.0f : layout.x1 + 4.0f;
                y = layout.y1 - (layout.y1 - layout.y0) * p.health - tsz.y * 0.5f;
            }
        } else
        {
            if (s.hpTextPosition == 1)
            {
                x = layout.x1 + 4.0f;
                y = (layout.y0 + layout.y1) * 0.5f - tsz.y * 0.5f;
            } else if (s.hpTextPosition == 2)
            {
                x = (layout.x0 + layout.x1) * 0.5f - tsz.x * 0.5f;
                y = (layout.y0 + layout.y1) * 0.5f - tsz.y * 0.5f;
            } else
            {
                x = layout.x0 + (layout.x1 - layout.x0) * p.health - tsz.x * 0.5f;
                y = s.barPosition == 2 ? layout.y0 - tsz.y - 2.0f : layout.y1 + 2.0f;
            }
        }
        const Rgba color = s.hpTextColorMode == 0 ? EspGeometry::HealthColor(s, p.health)
                                                  : EspGeometry::FromInts(s.hpTextColor);
        Text(c, s, size, x, y, color, txt, alpha);
        hpTextY = y;
    }

    // ── Identity rows (coordinates, nickname, dog tag) ──
    if (p.rowCount > 0)
    {
        const Rgba info = InfoColor(s, p, colors);
        const float size = (s.infoTextSize > 0 ? static_cast<float>(s.infoTextSize) : o.hpTextSize) * textScale;
        char text[3][160];
        ImVec2 sizes[3];
        float total = 0.0f;
        const int rows = p.rowCount > 3 ? 3 : p.rowCount;
        for (int i = 0; i < rows; ++i)
        {
            Sanitize(p.rows[i], text[i]);
            sizes[i] = TextSize(size, text[i]);
            total += sizes[i].y + 2.0f;
        }
        if (s.infoPosition == 1)
        {
            // Above the box, last row nearest to the box.
            for (int i = rows - 1; i >= 0; --i)
            {
                topCursor -= sizes[i].y + 2.0f;
                Text(c, s, size, (b[0] + b[2]) * 0.5f - sizes[i].x * 0.5f, topCursor, info, text[i], alpha);
            }
        } else if (s.infoPosition == 2)
        {
            const float left = (barShown && s.barPosition == 1 ? layout.x1 : b[2]) + 4.0f;
            float y = b[1];
            for (int i = 0; i < rows; ++i)
            {
                Text(c, s, size, left, y, info, text[i], alpha);
                y += sizes[i].y + 2.0f;
            }
        } else
        {
            const bool besideBar = (barShown || (o.showHealth && s.showHealthText)) && s.barPosition == 0;
            const float right = (besideBar ? layout.x0 : b[0]) - 4.0f;
            // Default layout: the rows sit right above the health number and follow it.
            float y = (besideBar && hpTextY >= 0.0f && s.hpTextPosition == 0) ? hpTextY - total : b[1];
            for (int i = 0; i < rows; ++i)
            {
                Text(c, s, size, right - sizes[i].x, y, info, text[i], alpha);
                y += sizes[i].y + 2.0f;
            }
        }
    }

    const float fx = (b[0] + b[2]) * 0.5f;
    const bool drawMarker = p.enemy || o.arrowOnFriend;
    // ── Distance (above: part of the top stack, under the arrow) ──
    char distance[32] = {};
    ImVec2 dsz = {};
    const float distanceSize = o.distanceTextSize * textScale;
    const bool drawDistance = drawMarker && o.showDistance && p.distance > 0.0f;
    if (drawDistance)
    {
        FormatDistance(s, p.distance, distance);
        dsz = TextSize(distanceSize, distance);
    }
    const Rgba distanceColor = EspGeometry::FromRgb(o.distanceColor, 1.0f);
    if (drawDistance && s.distancePosition == 1)
    {
        topCursor -= dsz.y + 2.0f;
        Text(c, s, distanceSize, fx - dsz.x * 0.5f, topCursor, distanceColor, distance, alpha);
    }
    // ── Head arrow ──
    if (drawMarker && o.showArrow)
    {
        const Rgba color = p.enemy ? EspGeometry::FromRgb(o.arrowColor, 1.0f) : EspGeometry::FromInts(s.allyArrowColor);
        DrawArrow(c, s, fx, topCursor - s.arrowGap / 10.0f, o.arrowSize, EspGeometry::Scaled(color, alpha), lineScale);
    }
    if (drawDistance && s.distancePosition == 0)
        Text(c, s, distanceSize, fx - dsz.x * 0.5f, bottomCursor + 4.0f, distanceColor, distance, alpha);
    c.list->PopClipRect();
}

void EspDraw::DrawDirections(const Canvas &c, const Settings &s, const Options &o, const float (&local)[3],
                             const DirectionTarget *targets, int count)
{
    if (!o.directionIndicator || !targets || count <= 0 || !c.list || !(o.directionDistance > 0.0f)) return;
    // Nearest first when the count is limited.
    int order[128];
    int n = 0;
    for (int i = 0; i < count && n < 128; ++i)
    {
        const DirectionTarget &t = targets[i];
        if (t.onScreen || !(t.distance > 0.0f) || t.distance > o.directionDistance) continue;
        if (!t.enemy && !s.dirAllies) continue;
        order[n++] = i;
    }
    for (int i = 1; i < n; ++i)
        for (int j = i; j > 0 && targets[order[j]].distance < targets[order[j - 1]].distance; --j)
        {
            const int k = order[j];
            order[j] = order[j - 1];
            order[j - 1] = k;
        }
    if (s.dirMaxCount > 0 && n > s.dirMaxCount) n = s.dirMaxCount;
    const float master = s.masterAlpha / 100.0f;
    const float cx = c.x + c.w * 0.5f, cy = c.y + c.h * 0.5f;
    const float *m = c.matrix;
    for (int i = 0; i < n; ++i)
    {
        const DirectionTarget &t = targets[order[i]];
        const float dx = t.position[0] - local[0], dy = t.position[1] - local[1], dz = t.position[2] - local[2];
        // Camera right/up components of the direction (row-vector matrix columns 0 and 1).
        const float dirX = m[0] * dx + m[4] * dy + m[8] * dz;
        const float dirY = -(m[1] * dx + m[5] * dy + m[9] * dz);
        const float len = sqrtf(dirX * dirX + dirY * dirY);
        if (!(len > 1e-6f)) continue;
        const float ndx = dirX / len, ndy = dirY / len;
        float t01 = 1.0f - t.distance / o.directionDistance;
        t01 = EspGeometry::Clamp01(t01);
        const float sizeScale = 1.0f + t01 * 0.5f;
        const float aw = o.directionArrowSize * sizeScale;
        const float ah = o.directionArrowSize * 1.33f * sizeScale;
        const float notch = ah * 0.4f;
        float px = 0.0f, py = 0.0f;
        if (s.dirLayout == 1)
        {
            px = cx + ndx * static_cast<float>(s.dirRingRadius);
            py = cy + ndy * static_cast<float>(s.dirRingRadius);
        } else
        {
            float edgeX, edgeY;
            if (fabsf(ndx) < 1e-6f)
            {
                edgeX = cx;
                edgeY = ndy > 0.0f ? c.y + c.h : c.y;
            } else if (fabsf(ndy) < 1e-6f)
            {
                edgeY = cy;
                edgeX = ndx > 0.0f ? c.x + c.w : c.x;
            } else
            {
                const float tx = ndx > 0.0f ? (c.x + c.w - cx) / ndx : (c.x - cx) / ndx;
                const float ty = ndy > 0.0f ? (c.y + c.h - cy) / ndy : (c.y - cy) / ndy;
                const float tt = tx < ty ? tx : ty;
                edgeX = cx + ndx * tt;
                edgeY = cy + ndy * tt;
            }
            const float margin = ah + s.dirMargin / 10.0f;
            px = fminf(fmaxf(edgeX, c.x + margin), c.x + c.w - margin);
            py = fminf(fmaxf(edgeY, c.y + margin), c.y + c.h - margin);
        }
        const float angle = atan2f(py - cy, px - cx);
        const float cosA = cosf(angle), sinA = sinf(angle);
        const float nx = -sinA, ny = cosA;
        const float tipX = px + cosA * ah, tipY = py + sinA * ah;
        const float lX = px + nx * aw, lY = py + ny * aw;
        const float rX = px - nx * aw, rY = py - ny * aw;
        const float nlX = lX - cosA * notch, nlY = lY - sinA * notch;
        const float nrX = rX - cosA * notch, nrY = rY - sinA * notch;
        float pulse = 1.0f;
        if (s.dirPulse)
        {
            const float freq = (s.dirPulseMin + (s.dirPulseMax - s.dirPulseMin) * t01) / 10.0f;
            pulse = 1.0f - (1.0f - t01) * 0.7f * (0.5f + 0.5f * sinf(c.seconds * freq * 2.0f * kPi));
        }
        const float bodyAlpha = (0.5f + 0.5f * pulse) * master;
        const Rgba base = t.enemy ? EspGeometry::FromInts(s.dirColor) : EspGeometry::FromInts(s.dirAllyColor);
        if (s.dirGlow)
        {
            const float strength = s.dirGlowStrength / 100.0f;
            int layers = static_cast<int>(s.dirGlowLayers * (0.5f + 0.5f * t01) + 0.5f);
            if (layers < 1) layers = 1;
            const float glowMax = (4.0f + t01 * 30.0f) * strength;
            const float midX = (tipX + px) * 0.5f, midY = (tipY + py) * 0.5f;
            for (int g = layers; g >= 1; --g)
            {
                const float k = static_cast<float>(g) / static_cast<float>(layers);
                const float scale = 1.0f + (glowMax / ah) * k;
                const float glowA = EspGeometry::Clamp01(bodyAlpha * (0.12f + 0.6f * t01) * k * strength) * base.a;
                if (glowA <= 0.01f) continue;
                const Rgba glow = {base.r + (1.0f - base.r) * 0.15f * t01, base.g + (1.0f - base.g) * 0.15f * t01,
                                   base.b + (1.0f - base.b) * 0.15f * t01, glowA};
                const ImU32 col = ToU32(glow);
                const auto sc = [&](float x, float y) { return ImVec2(midX + (x - midX) * scale, midY + (y - midY) * scale); };
                c.list->AddTriangleFilled(sc(tipX, tipY), sc(lX, lY), sc(nlX, nlY), col);
                c.list->AddTriangleFilled(sc(tipX, tipY), sc(nrX, nrY), sc(rX, rY), col);
            }
        }
        const ImU32 body = ToU32({base.r, base.g, base.b, base.a * bodyAlpha});
        c.list->AddTriangleFilled(ImVec2(tipX, tipY), ImVec2(lX, lY), ImVec2(nlX, nlY), body);
        c.list->AddTriangleFilled(ImVec2(tipX, tipY), ImVec2(nrX, nrY), ImVec2(rX, rY), body);
        if (s.dirShowDistance)
        {
            char text[32];
            FormatDistance(s, t.distance, text);
            const float size = o.distanceTextSize;
            const ImVec2 sz = TextSize(size, text);
            const float tx = px - cosA * (notch + sz.x * 0.5f + 6.0f) - sz.x * 0.5f;
            const float ty = py - sinA * (notch + sz.y * 0.5f + 6.0f) - sz.y * 0.5f;
            Text(c, s, size, tx, ty, {1.0f, 1.0f, 1.0f, 1.0f}, text, master);
        }
    }
}

void EspDraw::DrawItemLabel(const Canvas &c, const Settings &s, const float (&position)[3], const char *name,
                            float distance)
{
    float x = 0.0f, y = 0.0f;
    if (!c.list || !ToScreen(c, position[0], position[1], position[2], x, y)) return;
    if (x < c.x - 100.0f || x > c.x + c.w + 100.0f || y < c.y - 100.0f || y > c.y + c.h + 100.0f) return;
    const float master = s.masterAlpha / 100.0f;
    if (!(master > 0.003f)) return;
    const Rgba color = EspGeometry::FromInts(s.weaponLabelColor);
    const float dpi = s.dpiScaling && c.dpi > 0.0f ? c.dpi : 1.0f;
    float top = y;
    if (s.weaponLabelMarker)
    {
        const float r = 3.5f * dpi;
        const Rgba body = EspGeometry::Scaled(color, master);
        const ImU32 shade = ToU32({0.0f, 0.0f, 0.0f, 0.7f * body.a});
        c.list->AddQuadFilled(ImVec2(x, y - r - 1.0f), ImVec2(x + r + 1.0f, y), ImVec2(x, y + r + 1.0f),
                              ImVec2(x - r - 1.0f, y), shade);
        c.list->AddQuadFilled(ImVec2(x, y - r), ImVec2(x + r, y), ImVec2(x, y + r), ImVec2(x - r, y), ToU32(body));
        top = y - r - 2.0f * dpi;
    }
    char distanceText[32] = {};
    if (s.weaponLabelDistance) FormatDistance(s, distance, distanceText);
    const bool hasName = s.weaponLabelName && name && name[0];
    char joined[192] = {};
    if (hasName && distanceText[0]) sprintf_s(joined, sizeof(joined), "%s  %s", name, distanceText);
    else if (hasName) sprintf_s(joined, sizeof(joined), "%s", name);
    else if (distanceText[0]) sprintf_s(joined, sizeof(joined), "%s", distanceText);
    else return;
    char text[160];
    Sanitize(joined, text);
    const float size = s.weaponLabelSize / 10.0f * dpi;
    const ImVec2 sz = TextSize(size, text);
    Text(c, s, size, x - sz.x * 0.5f, top - sz.y, color, text, master);
}
