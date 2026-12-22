#pragma once

// Internal-menu chrome: flat dark surfaces, a left page rail and one accent
// colour chosen from a small palette set.  Deliberately does not replace ImGui
// internals, touch the renderer, or own fonts.
#include "imgui.h"
#include "../../../languages/language.h"
#include <stdio.h>
#include <float.h>
#include <math.h>

namespace Theme
{
    inline ImU32 Color(int r, int g, int b, float alpha = 1.0f)
    {
        return ImGui::GetColorU32(ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, alpha));
    }

    // ── Palettes ──────────────────────────────────────────────────────────
    // Every palette shares the same neutral dark surfaces and only sets the
    // accent.  THEME_COUNT must equal kMenuThemeCount (Shared/shared.h).
    struct Palette
    {
        const char *nameKey;
        int r, g, b;
    };

    constexpr int THEME_COUNT = 6;
    constexpr Palette PALETTES[THEME_COUNT] = {
        {"settings.theme.violet", 124, 108, 240},
        {"settings.theme.ocean", 59, 158, 255},
        {"settings.theme.emerald", 47, 191, 143},
        {"settings.theme.sunset", 240, 138, 60},
        {"settings.theme.rose", 232, 85, 122},
        {"settings.theme.graphite", 200, 204, 212},
    };

    // Selected palette index; synced with MenuSharedState::menuTheme.
    inline int g_menuTheme = 0;

    inline const Palette &Active()
    {
        const int index = (g_menuTheme >= 0 && g_menuTheme < THEME_COUNT) ? g_menuTheme : 0;
        return PALETTES[index];
    }

    inline ImVec4 AccentVec(float alpha = 1.0f)
    {
        const Palette &p = Active();
        return ImVec4(p.r / 255.0f, p.g / 255.0f, p.b / 255.0f, alpha);
    }

    inline ImU32 Accent(float alpha = 1.0f)
    {
        return ImGui::GetColorU32(AccentVec(alpha));
    }

    // Accent blended toward white by t (0..1).
    inline ImVec4 AccentLightVec(float t)
    {
        const ImVec4 a = AccentVec(1.0f);
        return ImVec4(a.x + (1.0f - a.x) * t, a.y + (1.0f - a.y) * t,
                      a.z + (1.0f - a.z) * t, 1.0f);
    }

    // Foreground drawn on a solid accent fill: dark on light accents.
    inline ImU32 OnAccent()
    {
        const Palette &p = Active();
        return (p.r * 299 + p.g * 587 + p.b * 114) / 1000 > 170
                   ? Color(20, 21, 24)
                   : Color(255, 255, 255);
    }

    // Shared neutral tones.
    inline ImU32 RailBg() { return Color(12, 13, 16); }
    inline ImU32 CardBg() { return Color(23, 24, 28); }
    inline ImU32 LineColor() { return Color(36, 38, 44); }
    inline ImU32 Track() { return Color(42, 44, 51); }
    inline ImU32 TextPrimary() { return Color(230, 232, 238); }
    inline ImU32 TextSecondary() { return Color(139, 144, 155); }
    inline ImU32 TextMuted() { return Color(92, 97, 107); }

    class ScopedTheme
    {
        int colors_ = 0;
        int vars_ = 0;

        void ColorValue(ImGuiCol slot, int r, int g, int b, float a = 1.0f)
        {
            ImGui::PushStyleColor(slot, ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a));
            ++colors_;
        }

        void ColorVec(ImGuiCol slot, const ImVec4 &value)
        {
            ImGui::PushStyleColor(slot, value);
            ++colors_;
        }

        void Var(ImGuiStyleVar slot, float value)
        {
            ImGui::PushStyleVar(slot, value);
            ++vars_;
        }

        void Var(ImGuiStyleVar slot, ImVec2 value)
        {
            ImGui::PushStyleVar(slot, value);
            ++vars_;
        }

    public:
        ScopedTheme()
        {
            ColorValue(ImGuiCol_Text, 230, 232, 238);
            ColorValue(ImGuiCol_TextDisabled, 92, 97, 107);
            ColorValue(ImGuiCol_WindowBg, 17, 18, 21);
            ColorValue(ImGuiCol_ChildBg, 23, 24, 28);
            ColorValue(ImGuiCol_PopupBg, 26, 27, 32);
            ColorValue(ImGuiCol_Border, 36, 38, 44);
            ColorValue(ImGuiCol_BorderShadow, 0, 0, 0, 0);
            ColorValue(ImGuiCol_FrameBg, 30, 32, 37);
            ColorValue(ImGuiCol_FrameBgHovered, 38, 40, 47);
            ColorValue(ImGuiCol_FrameBgActive, 44, 46, 54);
            ColorVec(ImGuiCol_CheckMark, AccentVec());
            ColorVec(ImGuiCol_SliderGrab, AccentVec());
            ColorVec(ImGuiCol_SliderGrabActive, AccentLightVec(0.25f));
            ColorValue(ImGuiCol_Button, 30, 32, 37);
            ColorVec(ImGuiCol_ButtonHovered, AccentVec(0.22f));
            ColorVec(ImGuiCol_ButtonActive, AccentVec(0.35f));
            ColorValue(ImGuiCol_Header, 30, 32, 37);
            ColorVec(ImGuiCol_HeaderHovered, AccentVec(0.18f));
            ColorVec(ImGuiCol_HeaderActive, AccentVec(0.28f));
            ColorValue(ImGuiCol_Separator, 36, 38, 44);
            ColorVec(ImGuiCol_SeparatorHovered, AccentVec());
            ColorVec(ImGuiCol_SeparatorActive, AccentVec());
            ColorValue(ImGuiCol_ScrollbarBg, 0, 0, 0, 0);
            ColorValue(ImGuiCol_ScrollbarGrab, 42, 44, 51);
            ColorValue(ImGuiCol_ScrollbarGrabHovered, 58, 61, 70);
            ColorVec(ImGuiCol_ScrollbarGrabActive, AccentVec());
            ColorValue(ImGuiCol_ResizeGrip, 42, 44, 51, 0.5f);
            ColorVec(ImGuiCol_ResizeGripHovered, AccentVec(0.6f));
            ColorVec(ImGuiCol_ResizeGripActive, AccentVec());
            ColorVec(ImGuiCol_NavCursor, AccentVec());
            ColorVec(ImGuiCol_TextSelectedBg, AccentVec(0.3f));
            ColorValue(ImGuiCol_TableBorderLight, 36, 38, 44);
            Var(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
            Var(ImGuiStyleVar_WindowRounding, 10.0f);
            Var(ImGuiStyleVar_WindowBorderSize, 1.0f);
            Var(ImGuiStyleVar_ChildRounding, 10.0f);
            Var(ImGuiStyleVar_ChildBorderSize, 1.0f);
            Var(ImGuiStyleVar_FrameRounding, 6.0f);
            Var(ImGuiStyleVar_FrameBorderSize, 1.0f);
            Var(ImGuiStyleVar_FramePadding, ImVec2(10, 6));
            Var(ImGuiStyleVar_ItemSpacing, ImVec2(10, 8));
            Var(ImGuiStyleVar_ItemInnerSpacing, ImVec2(8, 6));
            Var(ImGuiStyleVar_IndentSpacing, 14.0f);
            Var(ImGuiStyleVar_ScrollbarSize, 8.0f);
            Var(ImGuiStyleVar_ScrollbarRounding, 8.0f);
            Var(ImGuiStyleVar_GrabMinSize, 12.0f);
            Var(ImGuiStyleVar_GrabRounding, 6.0f);
            Var(ImGuiStyleVar_PopupRounding, 8.0f);
            ImGui::PushFont(nullptr, 17.0f);
        }

        ~ScopedTheme()
        {
            ImGui::PopFont();
            ImGui::PopStyleVar(vars_);
            ImGui::PopStyleColor(colors_);
        }

        ScopedTheme(const ScopedTheme &) = delete;

        ScopedTheme &operator=(const ScopedTheme &) = delete;
    };

    // ── Icons ─────────────────────────────────────────────────────────────
    // Vector icons drawn in a box of half-size r around c.  No icon font, image
    // handles or device assets.
    enum class IconKind { Flame, Crosshair, Eye, Cube, Sliders, Chat, Close };

    inline void Icon(ImDrawList *d, ImVec2 c, IconKind kind, ImU32 col,
                     float r = 7.0f)
    {
        const float t = 1.5f;
        auto P = [&](float x, float y) { return ImVec2(c.x + x * r, c.y + y * r); };
        switch (kind)
        {
            case IconKind::Flame:
                d->PathLineTo(P(0.0f, 1.0f));
                d->PathBezierCubicCurveTo(P(-0.75f, 1.0f), P(-0.95f, 0.45f), P(-0.6f, -0.05f));
                d->PathBezierCubicCurveTo(P(-0.4f, -0.35f), P(-0.15f, -0.55f), P(0.0f, -1.0f));
                d->PathBezierCubicCurveTo(P(0.3f, -0.6f), P(0.9f, -0.2f), P(0.75f, 0.35f));
                d->PathBezierCubicCurveTo(P(0.65f, 0.8f), P(0.35f, 1.0f), P(0.0f, 1.0f));
                d->PathStroke(col, ImDrawFlags_Closed, t);
                break;
            case IconKind::Crosshair:
                d->AddCircle(c, 0.7f * r, col, 24, t);
                d->AddLine(P(-1.15f, 0.0f), P(-0.35f, 0.0f), col, t);
                d->AddLine(P(0.35f, 0.0f), P(1.15f, 0.0f), col, t);
                d->AddLine(P(0.0f, -1.15f), P(0.0f, -0.35f), col, t);
                d->AddLine(P(0.0f, 0.35f), P(0.0f, 1.15f), col, t);
                d->AddCircleFilled(c, 1.5f, col);
                break;
            case IconKind::Eye:
                d->PathLineTo(P(-1.0f, 0.0f));
                d->PathBezierQuadraticCurveTo(P(0.0f, -1.1f), P(1.0f, 0.0f));
                d->PathBezierQuadraticCurveTo(P(0.0f, 1.1f), P(-1.0f, 0.0f));
                d->PathStroke(col, ImDrawFlags_Closed, t);
                d->AddCircle(c, 0.38f * r, col, 16, t);
                d->AddCircleFilled(c, 1.3f, col);
                break;
            case IconKind::Cube:
            {
                const ImVec2 hex[] = {
                    P(0.0f, -1.0f), P(0.87f, -0.5f), P(0.87f, 0.5f),
                    P(0.0f, 1.0f), P(-0.87f, 0.5f), P(-0.87f, -0.5f)
                };
                d->AddPolyline(hex, 6, col, ImDrawFlags_Closed, t);
                d->AddLine(c, P(-0.87f, -0.5f), col, t);
                d->AddLine(c, P(0.87f, -0.5f), col, t);
                d->AddLine(c, P(0.0f, 1.0f), col, t);
                break;
            }
            case IconKind::Sliders:
            {
                const float ys[3] = {-0.6f, 0.0f, 0.6f};
                const float xs[3] = {-0.4f, 0.45f, -0.1f};
                for (int i = 0; i < 3; ++i)
                {
                    d->AddLine(P(-1.0f, ys[i]), P(1.0f, ys[i]), col, t);
                    d->AddCircleFilled(P(xs[i], ys[i]), 0.26f * r, col);
                }
                break;
            }
            case IconKind::Chat:
                d->AddRect(P(-1.0f, -0.8f), P(1.0f, 0.5f), col, 0.35f * r, 0, t);
                d->AddLine(P(-0.5f, 0.5f), P(-0.65f, 0.95f), col, t);
                d->AddLine(P(-0.65f, 0.95f), P(0.05f, 0.5f), col, t);
                break;
            case IconKind::Close:
                d->AddLine(P(-0.6f, -0.6f), P(0.6f, 0.6f), col, t);
                d->AddLine(P(0.6f, -0.6f), P(-0.6f, 0.6f), col, t);
                break;
        }
    }

    // ── Brand mark ────────────────────────────────────────────────────────
    // Vector redraw of icon.svg (crossed swords behind a shield) in its
    // 400x400 design space, scaled to `size` pixels with its top-left at
    // `origin`.  Gradients are flattened to their mid tones; hairline details
    // that vanish at menu size are omitted.  Filled polygons are wound
    // clockwise (screen space) so ImGui's anti-aliasing fringe faces outward.
    inline void BrandLogo(ImDrawList *d, ImVec2 origin, float size)
    {
        const float s = size / 400.0f;
        auto S = [&](float x, float y) { return ImVec2(origin.x + x * s, origin.y + y * s); };
        // Shield group: translate(200,245) scale(0.76) translate(-200,-239).
        auto T = [&](float x, float y)
        {
            return S(200.0f + (x - 200.0f) * 0.76f, 245.0f + (y - 239.0f) * 0.76f);
        };
        // Emblem inside the shield: translate(200,262) scale(0.42) translate(-200,-239).
        auto E = [&](float x, float y)
        {
            return T(200.0f + (x - 200.0f) * 0.42f, 262.0f + (y - 239.0f) * 0.42f);
        };

        // Background tile with a soft dark-red centre.
        d->AddRectFilled(S(0.0f, 0.0f), S(400.0f, 400.0f), Color(10, 10, 12), 36.0f * s);
        d->AddCircleFilled(S(200.0f, 180.0f), 150.0f * s, Color(42, 12, 15, 0.55f), 32);
        d->AddCircleFilled(S(200.0f, 180.0f), 95.0f * s, Color(42, 12, 15, 0.45f), 32);
        // Rings.
        d->AddCircle(S(200.0f, 205.0f), 168.0f * s, Color(179, 18, 31, 0.6f), 48,
                     fmaxf(1.0f, 3.0f * s));
        d->AddCircle(S(200.0f, 205.0f), 176.0f * s, Color(185, 192, 200, 0.35f), 48,
                     fmaxf(1.0f, 1.5f * s));

        // Crossed swords: translate(200,205) rotate(+/-38deg) scale(1,-1) translate(0,35).
        // The mirror flips winding, so local point lists below are reversed.
        const float sinA = 0.6156615f, cosA = 0.7880108f;
        for (int side = 0; side < 2; ++side)
        {
            const float sn = side == 0 ? -sinA : sinA;
            auto W = [&](float x, float y)
            {
                const float ly = -(y + 35.0f);
                return S(200.0f + x * cosA - ly * sn, 205.0f + x * sn + ly * cosA);
            };
            const ImVec2 bladeLight[] = {
                W(-11.0f, -175.0f), W(-11.0f, 62.0f), W(0.0f, 62.0f), W(0.0f, -205.0f)
            };
            const ImVec2 bladeDark[] = {
                W(0.0f, 62.0f), W(11.0f, 62.0f), W(11.0f, -175.0f), W(0.0f, -205.0f)
            };
            d->AddConvexPolyFilled(bladeLight, 4, Color(208, 214, 220));
            d->AddConvexPolyFilled(bladeDark, 4, Color(99, 108, 118));
            // Guard, grip, pommel.
            d->AddQuadFilled(W(-44.0f, 71.0f), W(44.0f, 71.0f), W(44.0f, 61.0f),
                             W(-44.0f, 61.0f), Color(100, 105, 111));
            d->AddQuadFilled(W(-5.5f, 112.0f), W(5.5f, 112.0f), W(5.5f, 70.0f),
                             W(-5.5f, 70.0f), Color(58, 13, 18));
            d->AddCircleFilled(W(0.0f, 121.0f), 10.0f * s, Color(100, 105, 111), 16);
            d->AddCircleFilled(W(0.0f, 121.0f), 3.5f * s, Color(179, 18, 31), 12);
        }

        // Shield body and rim (the same outline path is built twice because
        // PathFillConcave clears the path).
        auto ShieldPath = [&]()
        {
            d->PathLineTo(T(104.0f, 128.0f));
            d->PathBezierQuadraticCurveTo(T(152.0f, 142.0f), T(200.0f, 122.0f));
            d->PathBezierQuadraticCurveTo(T(248.0f, 142.0f), T(296.0f, 128.0f));
            d->PathLineTo(T(296.0f, 214.0f));
            d->PathBezierCubicCurveTo(T(296.0f, 288.0f), T(252.0f, 328.0f), T(200.0f, 356.0f));
            d->PathBezierCubicCurveTo(T(148.0f, 328.0f), T(104.0f, 288.0f), T(104.0f, 214.0f));
        };
        ShieldPath();
        d->PathFillConcave(Color(28, 31, 36));
        ShieldPath();
        d->PathStroke(Color(143, 151, 159), ImDrawFlags_Closed, fmaxf(1.0f, 8.0f * 0.76f * s));

        // Inner red outline.
        d->PathLineTo(T(118.0f, 142.0f));
        d->PathBezierQuadraticCurveTo(T(158.0f, 152.0f), T(200.0f, 136.0f));
        d->PathBezierQuadraticCurveTo(T(242.0f, 152.0f), T(282.0f, 142.0f));
        d->PathLineTo(T(282.0f, 212.0f));
        d->PathBezierCubicCurveTo(T(282.0f, 276.0f), T(246.0f, 312.0f), T(200.0f, 336.0f));
        d->PathBezierCubicCurveTo(T(154.0f, 312.0f), T(118.0f, 276.0f), T(118.0f, 212.0f));
        d->PathStroke(Color(179, 18, 31), ImDrawFlags_Closed, fmaxf(1.0f, 3.0f * 0.76f * s));

        // Red right half.
        d->PathLineTo(T(200.0f, 138.0f));
        d->PathBezierQuadraticCurveTo(T(242.0f, 152.0f), T(282.0f, 144.0f));
        d->PathLineTo(T(282.0f, 212.0f));
        d->PathBezierCubicCurveTo(T(282.0f, 276.0f), T(246.0f, 312.0f), T(200.0f, 336.0f));
        d->PathFillConcave(Color(122, 13, 22, 0.9f));

        // Central arrowhead (two triangles) and side claws.
        const ImU32 silver = Color(201, 208, 215, 0.85f);
        d->AddTriangleFilled(E(200.0f, 201.0f), E(256.0f, 277.0f), E(200.0f, 252.0f), silver);
        d->AddTriangleFilled(E(200.0f, 201.0f), E(200.0f, 252.0f), E(144.0f, 277.0f), silver);
        d->AddTriangleFilled(T(132.0f, 170.0f), T(170.0f, 214.0f), T(136.0f, 206.0f), silver);
        d->AddTriangleFilled(T(268.0f, 170.0f), T(264.0f, 206.0f), T(230.0f, 214.0f), silver);
    }

    // ── Window chrome ─────────────────────────────────────────────────────
    // Left rail background, divider and the brand block (logo + name).
    inline void Frame(float rail, const char *brand, const char *subtitle)
    {
        const ImVec2 p = ImGui::GetWindowPos(), s = ImGui::GetWindowSize();
        ImDrawList *d = ImGui::GetWindowDrawList();
        const float rounding = ImGui::GetStyle().WindowRounding;
        d->AddRectFilled(p, ImVec2(p.x + rail, p.y + s.y), RailBg(), rounding,
                         ImDrawFlags_RoundCornersLeft);
        d->AddLine(ImVec2(p.x + rail, p.y), ImVec2(p.x + rail, p.y + s.y), LineColor());
        BrandLogo(d, ImVec2(p.x + 16.0f, p.y + 16.0f), 34.0f);
        const ImVec4 clip(p.x + 58.0f, p.y, p.x + rail - 8.0f, p.y + 60.0f);
        d->AddText(nullptr, 0.0f, ImVec2(p.x + 58.0f, p.y + 15.0f), TextPrimary(), brand,
                   nullptr, 0.0f, &clip);
        ImGui::PushFont(nullptr, 13.0f);
        d->AddText(nullptr, 0.0f, ImVec2(p.x + 58.0f, p.y + 35.0f), TextMuted(), subtitle,
                   nullptr, 0.0f, &clip);
        ImGui::PopFont();
    }

    // Invisible drag handle that moves the current window, clamped to the
    // viewport work area.  localPos is relative to the window.
    inline void DragZone(const char *id, ImVec2 localPos, ImVec2 size)
    {
        if (size.x < 1.0f || size.y < 1.0f)
            return;
        ImGui::SetCursorPos(localPos);
        ImGui::InvisibleButton(id, size);
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
        {
            const ImVec2 p = ImGui::GetWindowPos(), s = ImGui::GetWindowSize();
            const ImVec2 delta = ImGui::GetIO().MouseDelta;
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            ImGui::SetWindowPos(ImVec2(
                fmaxf(vp->WorkPos.x,
                      fminf(p.x + delta.x, vp->WorkPos.x + vp->WorkSize.x - s.x)),
                fmaxf(vp->WorkPos.y,
                      fminf(p.y + delta.y, vp->WorkPos.y + vp->WorkSize.y - s.y))));
        }
    }

    // Page entry in the left rail (icon + label).  Returns true when clicked.
    inline bool RailItem(const char *id, const char *label, IconKind icon,
                         bool selected, float width)
    {
        const float height = 40.0f;
        ImGui::PushID(id);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton("##rail", ImVec2(width, height));
        const bool hovered = ImGui::IsItemHovered();
        ImGuiStorage *storage = ImGui::GetStateStorage();
        const ImGuiID anim = ImGui::GetID("fade");
        float f = storage->GetFloat(anim, selected ? 1.0f : 0.0f);
        f += ((selected ? 1.0f : 0.0f) - f) * fminf(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
        storage->SetFloat(anim, f);
        ImDrawList *d = ImGui::GetWindowDrawList();
        if (f > 0.01f)
            d->AddRectFilled(p, ImVec2(p.x + width, p.y + height), Accent(0.14f * f), 8.0f);
        else if (hovered)
            d->AddRectFilled(p, ImVec2(p.x + width, p.y + height), Color(255, 255, 255, 0.04f),
                             8.0f);
        const ImU32 iconCol = selected ? Accent() : (hovered ? TextPrimary() : TextSecondary());
        const ImU32 textCol = (selected || hovered) ? TextPrimary() : TextSecondary();
        Icon(d, ImVec2(p.x + 20.0f, p.y + height * 0.5f), icon, iconCol, 7.0f);
        const ImVec4 clip(p.x + 38.0f, p.y, p.x + width - 8.0f, p.y + height);
        d->AddText(nullptr, 0.0f,
                   ImVec2(p.x + 38.0f, p.y + (height - ImGui::GetFontSize()) * 0.5f), textCol,
                   label, nullptr, 0.0f, &clip);
        ImGui::PopID();
        return clicked;
    }

    // Horizontal segmented tab strip at the cursor.  Returns the clicked index,
    // or -1 when nothing was clicked this frame.
    inline int SegmentedTabs(const char *id, const char *const *labels, int count,
                             int selected)
    {
        ImGui::PushID(id);
        const float padX = 14.0f, height = 30.0f, inset = 3.0f;
        float total = inset * 2.0f;
        for (int i = 0; i < count; ++i)
            total += ImGui::CalcTextSize(labels[i]).x + padX * 2.0f;
        const ImVec2 start = ImGui::GetCursorPos();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList *d = ImGui::GetWindowDrawList();
        d->AddRectFilled(p, ImVec2(p.x + total, p.y + height), CardBg(), 8.0f);
        d->AddRect(p, ImVec2(p.x + total, p.y + height), LineColor(), 8.0f);
        int clicked = -1;
        float x = p.x + inset;
        for (int i = 0; i < count; ++i)
        {
            const float w = ImGui::CalcTextSize(labels[i]).x + padX * 2.0f;
            ImGui::SetCursorScreenPos(ImVec2(x, p.y + inset));
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("##seg", ImVec2(w, height - inset * 2.0f)))
                clicked = i;
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            if (i == selected)
                d->AddRectFilled(ImVec2(x, p.y + inset), ImVec2(x + w, p.y + height - inset),
                                 Color(35, 37, 44), 6.0f);
            const ImU32 col = (i == selected || hovered) ? TextPrimary() : TextSecondary();
            d->AddText(ImVec2(x + padX, p.y + (height - ImGui::GetFontSize()) * 0.5f), col,
                       labels[i]);
            x += w;
        }
        ImGui::SetCursorPos(start);
        ImGui::Dummy(ImVec2(total, height));
        ImGui::PopID();
        return clicked;
    }

    // Square icon-only button (used for close).  Returns true when clicked.
    inline bool IconButton(const char *id, IconKind icon, ImVec2 size)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool clicked = ImGui::InvisibleButton(id, size);
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList *d = ImGui::GetWindowDrawList();
        if (hovered)
            d->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), Color(38, 40, 47), 6.0f);
        Icon(d, ImVec2(p.x + size.x * 0.5f, p.y + size.y * 0.5f), icon,
             hovered ? TextPrimary() : TextSecondary(), 6.0f);
        return clicked;
    }

    // Palette list for the Configs page.  Returns true when the selection
    // changed.
    inline bool ThemePicker()
    {
        bool changed = false;
        const float width = fmaxf(1.0f, ImGui::GetContentRegionAvail().x);
        const float rowH = 32.0f;
        for (int i = 0; i < THEME_COUNT; ++i)
        {
            ImGui::PushID(i);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##theme", ImVec2(width, rowH),
                                       ImGuiButtonFlags_EnableNav) &&
                g_menuTheme != i)
            {
                g_menuTheme = i;
                changed = true;
            }
            const bool hovered = ImGui::IsItemHovered();
            const bool selected = g_menuTheme == i;
            ImDrawList *d = ImGui::GetWindowDrawList();
            if (selected)
                d->AddRectFilled(p, ImVec2(p.x + width, p.y + rowH), Accent(0.14f), 6.0f);
            else if (hovered)
                d->AddRectFilled(p, ImVec2(p.x + width, p.y + rowH),
                                 Color(255, 255, 255, 0.04f), 6.0f);
            const Palette &pal = PALETTES[i];
            const ImVec2 dot(p.x + 18.0f, p.y + rowH * 0.5f);
            d->AddCircleFilled(dot, 8.0f, Color(pal.r, pal.g, pal.b));
            if (selected)
                d->AddCircle(dot, 11.0f, TextPrimary(), 24, 1.5f);
            d->AddText(ImVec2(p.x + 38.0f, p.y + (rowH - ImGui::GetFontSize()) * 0.5f),
                       (selected || hovered) ? TextPrimary() : TextSecondary(),
                       LOC(pal.nameKey));
            ImGui::PopID();
        }
        return changed;
    }

    // Cards are measured once by ImGui; the next card uses the shorter column.
    // A single card spans the region, and narrow windows use a single scroll
    // column.
    class CardFlow
    {
        ImVec2 origin_;
        float width_;
        float bottom_[2];
        int columns_;

    public:
        explicit CardFlow(int count)
            : origin_(ImGui::GetCursorPos()),
              width_(fmaxf(1.0f, ImGui::GetContentRegionAvail().x)),
              bottom_{origin_.y, origin_.y},
              columns_(count > 1 && width_ >= 650.0f ? 2 : 1)
        {
        }

        template<class Body>
        void Add(const char *id, const char *heading, const char *caption,
                 Body body)
        {
            const int column = columns_ == 2 && bottom_[1] < bottom_[0] ? 1 : 0;
            const float width = (width_ - (columns_ - 1) * 10.0f) / columns_;
            ImGui::SetCursorPos(
                ImVec2(origin_.x + column * (width + 10.0f), bottom_[column]));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 14));
            ImGui::PushStyleColor(ImGuiCol_ChildBg,
                                  ImVec4(23 / 255.0f, 24 / 255.0f, 28 / 255.0f, 1));
            const bool visible = ImGui::BeginChild(
                id, ImVec2(width, 0),
                ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                ImGuiChildFlags_AlwaysAutoResize |
                ImGuiChildFlags_AlwaysUseWindowPadding,
                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                ImGuiWindowFlags_NoScrollWithMouse);
            if (visible)
            {
                ImDrawList *d = ImGui::GetWindowDrawList();
                const ImVec2 start = ImGui::GetCursorScreenPos();
                const float inner = fmaxf(1.0f, ImGui::GetContentRegionAvail().x);
                // Group name: small muted tag at the top-right (omitted when empty).
                const bool hasTag = heading && heading[0];
                float tagW = 0.0f, tagH = 0.0f;
                if (hasTag)
                {
                    ImGui::PushFont(nullptr, 13.0f);
                    const ImVec2 tagText = ImGui::CalcTextSize(heading);
                    tagW = tagText.x + 14.0f;
                    tagH = tagText.y + 4.0f;
                    const ImVec2 tagMin(start.x + inner - tagW, start.y + 1.0f);
                    d->AddRect(tagMin, ImVec2(tagMin.x + tagW, tagMin.y + tagH), LineColor(), 5.0f);
                    d->AddText(ImVec2(tagMin.x + 7.0f, tagMin.y + 2.0f), TextMuted(), heading);
                    ImGui::PopFont();
                }
                // Feature name: title with an accent dot, wrapping before the tag.
                const float wrap = fmaxf(1.0f, inner - (hasTag ? tagW + 24.0f : 12.0f));
                const ImVec2 titleSize = ImGui::CalcTextSize(caption, nullptr, false, wrap);
                const float lineH = ImGui::GetFontSize();
                d->AddCircleFilled(ImVec2(start.x + 3.0f, start.y + lineH * 0.5f + 1.0f), 3.0f,
                                   Accent());
                d->AddText(nullptr, 0.0f, ImVec2(start.x + 12.0f, start.y), TextPrimary(),
                           caption, nullptr, wrap);
                ImGui::Dummy(ImVec2(inner, fmaxf(titleSize.y, tagH) + 6.0f));
                ImGui::PushItemWidth(-FLT_MIN);
                body();
                ImGui::PopItemWidth();
                ImGui::Dummy(ImVec2(0, 2));
            }
            ImGui::EndChild();
            bottom_[column] = ImGui::GetItemRectMax().y - ImGui::GetWindowPos().y +
                              ImGui::GetScrollY() + 10.0f;
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }

        void Finish()
        {
            const float bottom = fmaxf(bottom_[0], bottom_[1]);
            ImGui::SetCursorPos(origin_);
            ImGui::Dummy(ImVec2(width_, fmaxf(1.0f, bottom - origin_.y - 10.0f)));
        }
    };

    inline void Hint(const char *text)
    {
        ImGui::PushStyleColor(ImGuiCol_Text,
                              ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
    }

    // Tint the filled part of the slider that was just submitted.
    inline void DrawSliderFill(float fraction)
    {
        if (!(fraction > 0.0f))
            return;
        const float f = fraction > 1.0f ? 1.0f : fraction;
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddRectFilled(
            a, ImVec2(a.x + (b.x - a.x) * f, b.y), Accent(0.18f),
            ImGui::GetStyle().FrameRounding,
            f >= 1.0f ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersLeft);
    }

    // Label above a full-width slider: no trailing labels falling outside cards.
    inline void SliderLabel(const char *label)
    {
        if (label[0] == '#')
            return;
        ImGui::PushStyleColor(ImGuiCol_Text,
                              ImVec4(139 / 255.0f, 144 / 255.0f, 155 / 255.0f, 1.0f));
        ImGui::TextWrapped("%s", label);
        ImGui::PopStyleColor();
    }

    inline bool SliderFloat(const char *label, float *value, float min, float max,
                            const char *format = "%.3f",
                            ImGuiSliderFlags flags = 0)
    {
        ImGui::PushID(label);
        SliderLabel(label);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool changed =
                ImGui::SliderFloat("##value", value, min, max, format, flags);
        DrawSliderFill(max > min ? (*value - min) / (max - min) : 0.0f);
        ImGui::PopID();
        return changed;
    }

    inline bool SliderInt(const char *label, int *value, int min, int max,
                          const char *format = "%d", ImGuiSliderFlags flags = 0)
    {
        ImGui::PushID(label);
        SliderLabel(label);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool changed =
                ImGui::SliderInt("##value", value, min, max, format, flags);
        DrawSliderFill(max > min
                           ? static_cast<float>(*value - min) / static_cast<float>(max - min)
                           : 0.0f);
        ImGui::PopID();
        return changed;
    }

    // Integer tick space makes mouse and keyboard input discrete, not merely
    // rounded after drawing a continuous millisecond slider.
    inline bool SliderIntSteps(const char *label, int *value, int maximum,
                               int step, const char *format = "%d")
    {
        if (!value || step <= 0 || maximum < step) return false;
        const int before = *value;
        const int count = maximum / step;
        int index = before <= 0 ? 0 : (before >= maximum ? count : (before + step / 2) / step);
        ImGui::PushID(label);
        if (label[0] != '#') ImGui::TextWrapped("%s", label);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool dragged = ImGui::SliderInt("##value", &index, 0, count, "",
                                             ImGuiSliderFlags_NoInput);
        *value = index * step;
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImDrawList *draw = ImGui::GetWindowDrawList();
        char text[64] = {};
        snprintf(text, sizeof(text), format, *value);
        const ImVec2 size = ImGui::CalcTextSize(text);
        draw->AddText(ImVec2((a.x + b.x - size.x) * 0.5f,
                            (a.y + b.y - size.y) * 0.5f),
                      ImGui::GetColorU32(ImGuiCol_Text), text);
        float grab = (b.x - a.x - 4.0f) / (count + 1);
        if (grab < ImGui::GetStyle().GrabMinSize) grab = ImGui::GetStyle().GrabMinSize;
        if (grab > b.x - a.x - 4.0f) grab = b.x - a.x - 4.0f;
        const float left = a.x + 2.0f + grab * 0.5f;
        const float width = b.x - a.x - 4.0f - grab;
        const ImU32 color = ImGui::GetColorU32(ImGuiCol_TextDisabled);
        for (int i = 0; i <= count; ++i)
        {
            const float x = left + width * i / count;
            const bool major = i % 5 == 0 || i == count;
            draw->AddLine(ImVec2(x, b.y + 1), ImVec2(x, b.y + (major ? 7.0f : 4.0f)), color);
            // Endpoints always fit. Intermediate labels adapt to narrow layouts.
            if (i == 0 || i == count || (major && width / count >= 9.0f))
            {
                snprintf(text, sizeof(text), "%d", i * step);
                const float textWidth = ImGui::CalcTextSize(text).x;
                float tx = x - textWidth * 0.5f;
                if (tx < a.x) tx = a.x;
                if (tx + textWidth > b.x) tx = b.x - textWidth;
                draw->AddText(ImVec2(tx, b.y + 8), color, text);
            }
        }
        ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeight() + 9));
        ImGui::PopID();
        return dragged || before != *value;
    }

    namespace ColorControls
    {
        inline float Unit(float value)
        {
            return !(value >= 0) ? 0 : (value > 1 ? 1 : value);
        }

        inline int Byte(float value)
        {
            return static_cast<int>(Unit(value) * 255.0f + 0.5f);
        }

        inline int Packed(const int *rgb)
        {
            int value = 0;
            for (int i = 0; i < 3; ++i)
                value |= (rgb[i] < 0 ? 0 : (rgb[i] > 255 ? 255 : rgb[i])) << (8 * i);
            return value;
        }

        inline bool ParseHex(const char *text, float out[3])
        {
            if (!text)
                return false;
            if (*text == '#')
                ++text;
            unsigned value = 0;
            for (int i = 0; i < 6; ++i)
            {
                const char c = text[i];
                const int digit = c >= '0' && c <= '9'
                                      ? c - '0'
                                      : c >= 'a' && c <= 'f'
                                            ? c - 'a' + 10
                                            : c >= 'A' && c <= 'F'
                                                  ? c - 'A' + 10
                                                  : -1;
                if (digit < 0)
                    return false;
                value = (value << 4) | static_cast<unsigned>(digit);
            }
            if (text[6])
                return false;
            out[0] = ((value >> 16) & 255) / 255.0f;
            out[1] = ((value >> 8) & 255) / 255.0f;
            out[2] = (value & 255) / 255.0f;
            return true;
        }

        struct PickerState
        {
            float rgb[3] = {}, original[3] = {};
            float hue = 0, saturation = 0;
            int published = 0, selected = 0;
            char hex[8] = {};
            bool invalid = false;
        };

        inline void FormatHex(PickerState &state)
        {
            snprintf(state.hex, sizeof(state.hex), "#%02X%02X%02X", Byte(state.rgb[0]), Byte(state.rgb[1]),
                     Byte(state.rgb[2]));
            state.invalid = false;
        }

        inline void Set(PickerState &state, const float *rgb)
        {
            for (int i = 0; i < 3; ++i)
                state.rgb[i] = Unit(rgb[i]);
            FormatHex(state);
        }

        inline void Publish(PickerState &state, int *rgb)
        {
            for (int i = 0; i < 3; ++i)
                rgb[i] = Byte(state.rgb[i]);
            state.published = Packed(rgb);
        }

        inline bool Swatch(const char *id, const float *rgb, ImVec2 size)
        {
            if (size.x <= 0)
                size.x = fmaxf(1, ImGui::GetContentRegionAvail().x);
            const bool pressed = ImGui::ColorButton(
                id, ImVec4(rgb[0], rgb[1], rgb[2], 1),
                ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                size);
            // The stock drag preview has a hard-coded English caption. Supply a
            // caption-free source, and keep all visible hints in the language package.
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
            {
                ImGui::SetDragDropPayload(IMGUI_PAYLOAD_TYPE_COLOR_3F, rgb, sizeof(float) * 3);
                ImGui::EndDragDropSource();
            }
            return pressed;
        }

        inline bool Drop(float *rgb)
        {
            bool changed = false;
            if (ImGui::BeginDragDropTarget())
            {
                const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(IMGUI_PAYLOAD_TYPE_COLOR_3F);
                if (!payload)
                    payload = ImGui::AcceptDragDropPayload(IMGUI_PAYLOAD_TYPE_COLOR_4F);
                if (payload && payload->DataSize >= static_cast<int>(sizeof(float) * 3))
                {
                    const auto *data = static_cast<const float *>(payload->Data);
                    for (int i = 0; i < 3; ++i)
                        rgb[i] = Unit(data[i]);
                    changed = true;
                }
                ImGui::EndDragDropTarget();
            }
            return changed;
        }
    } // namespace ColorControls

    // Square colour swatch at the cursor; a click opens the palette popup.
    // `alpha` (nullable) adds an opacity slider inside the popup. The caller
    // owns the ID scope (one PushID per swatch).
    inline void ColorSwatchPopup(const char *label, int *rgb, int *alpha, float size)
    {
        using namespace ColorControls;
        const char *channelLabels[3] = {LOC("ui.color.red"), LOC("ui.color.green"), LOC("ui.color.blue")};
        static PickerState state;
        static float custom[8][3] = {
            {1, 0, 0}, {1, .5f, 0}, {1, 1, 0}, {0, 1, 0},
            {0, 1, 1}, {0, .4f, 1}, {.7f, 0, 1}, {1, 1, 1}
        };
        static constexpr float presets[16][3] = {
            {0, 0, 0}, {1, 1, 1}, {.5f, .5f, .5f}, {.25f, .25f, .25f}, {1, 0, 0}, {1, .5f, 0},
            {1, 1, 0}, {.5f, 1, 0}, {0, 1, 0}, {0, 1, .5f}, {0, 1, 1}, {0, .5f, 1},
            {0, 0, 1}, {.5f, 0, 1}, {1, 0, 1}, {1, 0, .5f}
        };
        float preview[3] = {};
        for (int i = 0; i < 3; ++i)
            preview[i] = (rgb[i] < 0 ? 0 : (rgb[i] > 255 ? 255 : rgb[i])) / 255.0f;
        if (Swatch("##preview", preview, ImVec2(size, size)))
        {
            Set(state, preview);
            for (int i = 0; i < 3; ++i)
                state.original[i] = preview[i];
            float value = 0;
            ImGui::ColorConvertRGBtoHSV(preview[0], preview[1], preview[2], state.hue, state.saturation,
                                        value);
            state.published = Packed(rgb);
            ImGui::OpenPopup("##palette");
        }
        if (Drop(preview))
            for (int i = 0; i < 3; ++i)
                rgb[i] = Byte(preview[i]);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", LOC("ui.color.picker_hint"));
        if (ImGui::IsPopupOpen("##palette"))
        {
            const ImVec2 work = ImGui::GetMainViewport()->WorkSize;
            const float width = fmaxf(120.0f, fminf(350.0f, work.x - 24));
            ImGui::SetNextWindowSizeConstraints(ImVec2(width, 80), ImVec2(width, fmaxf(80, work.y - 24)));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 12));
            if (ImGui::BeginPopup("##palette", ImGuiWindowFlags_AlwaysAutoResize))
            {
                if (Packed(rgb) != state.published)
                {
                    float updated[3];
                    for (int i = 0; i < 3; ++i)
                        updated[i] = rgb[i] / 255.0f;
                    Set(state, updated);
                    state.published = Packed(rgb);
                }
                ImGui::TextWrapped("%s", label);
                float spectrumHue, spectrumSaturation, spectrumValue;
                ImGui::ColorConvertRGBtoHSV(state.rgb[0], state.rgb[1], state.rgb[2],
                                            spectrumHue, spectrumSaturation, spectrumValue);
                if (spectrumSaturation > 0 && !(spectrumHue == 0 && state.hue == 1))
                    state.hue = spectrumHue;
                if (spectrumValue > 0) state.saturation = spectrumSaturation;
                float spectrum[3] = {state.hue, state.saturation, spectrumValue};
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::ColorPicker3(
                    "##spectrum", spectrum,
                    ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoInputs |
                    ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_NoSidePreview |
                    ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_NoOptions |
                    ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop |
                    ImGuiColorEditFlags_PickerHueBar | ImGuiColorEditFlags_InputHSV))
                {
                    state.hue = Unit(spectrum[0]);
                    state.saturation = Unit(spectrum[1]);
                    ImGui::ColorConvertHSVtoRGB(state.hue, state.saturation, Unit(spectrum[2]),
                                                state.rgb[0], state.rgb[1], state.rgb[2]);
                    FormatHex(state);
                    Publish(state, rgb);
                }
                ImGui::TextUnformatted(LOC("ui.color.current"));
                Swatch("##current", state.rgb, ImVec2(-1, 22));
                ImGui::TextUnformatted(LOC("ui.color.original"));
                if (Swatch("##original", state.original, ImVec2(-1, 22)))
                {
                    Set(state, state.original);
                    Publish(state, rgb);
                }
                for (int i = 0; i < 3; ++i)
                {
                    int channel = Byte(state.rgb[i]);
                    ImGui::PushID(i);
                    if (SliderInt(channelLabels[i], &channel, 0, 255, "%d", ImGuiSliderFlags_AlwaysClamp))
                    {
                        state.rgb[i] = channel / 255.0f;
                        FormatHex(state);
                        Publish(state, rgb);
                    }
                    ImGui::PopID();
                }
                float h, s, v;
                ImGui::ColorConvertRGBtoHSV(state.rgb[0], state.rgb[1], state.rgb[2], h, s, v);
                if (s == 0)
                    h = state.hue;
                if (v == 0)
                    s = state.saturation;
                if (h == 0 && state.hue == 1)
                    h = 1;
                float hue = h * 360, saturation = s * 100, value = v * 100;
                bool hsvChanged = SliderFloat(LOC("ui.color.hue"), &hue, 0, 360, "%.1f", ImGuiSliderFlags_AlwaysClamp);
                hsvChanged |= SliderFloat(LOC("ui.color.saturation"), &saturation, 0, 100, "%.1f",
                                          ImGuiSliderFlags_AlwaysClamp);
                hsvChanged |= SliderFloat(LOC("ui.color.value"), &value, 0, 100, "%.1f", ImGuiSliderFlags_AlwaysClamp);
                state.hue = hsvChanged ? Unit(hue / 360) : h;
                state.saturation = hsvChanged ? Unit(saturation / 100) : s;
                if (hsvChanged)
                {
                    ImGui::ColorConvertHSVtoRGB(state.hue, state.saturation, Unit(value / 100), state.rgb[0],
                                                state.rgb[1], state.rgb[2]);
                    FormatHex(state);
                    Publish(state, rgb);
                }
                if (alpha)
                    SliderInt(LOC("ui.color.alpha"), alpha, 0, 255, "%d", ImGuiSliderFlags_AlwaysClamp);
                ImGui::TextUnformatted(LOC("ui.color.hex"));
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputText("##hex", state.hex, sizeof(state.hex),
                                     ImGuiInputTextFlags_CharsUppercase |
                                     ImGuiInputTextFlags_AutoSelectAll))
                {
                    float parsed[3];
                    state.invalid = !ParseHex(state.hex, parsed);
                    if (!state.invalid)
                    {
                        for (int i = 0; i < 3; ++i)
                            state.rgb[i] = parsed[i];
                        Publish(state, rgb);
                    }
                }
                if (ImGui::Button(LOC("ui.color.copy")))
                {
                    char text[8];
                    snprintf(text, sizeof(text), "#%02X%02X%02X", Byte(state.rgb[0]), Byte(state.rgb[1]),
                             Byte(state.rgb[2]));
                    ImGui::SetClipboardText(text);
                }
                if (ImGui::Button(LOC("ui.color.paste")))
                {
                    float parsed[3];
                    state.invalid = !ParseHex(ImGui::GetClipboardText(), parsed);
                    if (!state.invalid)
                    {
                        Set(state, parsed);
                        Publish(state, rgb);
                    }
                }
                if (state.invalid)
                    Hint(LOC("ui.color.invalid"));
                ImGui::TextUnformatted(LOC("ui.color.presets"));
                const float gap = ImGui::GetStyle().ItemSpacing.x;
                const float cell = fmaxf(8, (ImGui::GetContentRegionAvail().x - gap * 7) / 8);
                for (int i = 0; i < 16; ++i)
                {
                    ImGui::PushID(i + 100);
                    if (i % 8)
                        ImGui::SameLine();
                    if (Swatch("##preset", presets[i], ImVec2(cell, 22)))
                    {
                        Set(state, presets[i]);
                        Publish(state, rgb);
                    }
                    ImGui::PopID();
                }
                ImGui::TextUnformatted(LOC("ui.color.custom"));
                for (int i = 0; i < 8; ++i)
                {
                    ImGui::PushID(i + 200);
                    if (i)
                        ImGui::SameLine();
                    if (Swatch("##custom", custom[i], ImVec2(cell, 22)))
                    {
                        state.selected = i;
                        Set(state, custom[i]);
                        Publish(state, rgb);
                    }
                    if (Drop(custom[i]))
                        state.selected = i;
                    if (i == state.selected)
                        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                            ImGui::GetColorU32(ImGuiCol_CheckMark), 2.0f, 2.0f,
                                                            ImDrawFlags_None);
                    ImGui::PopID();
                }
                if (ImGui::Button(LOC("ui.color.save"), ImVec2(-1, 0)))
                    for (int i = 0; i < 3; ++i)
                        custom[state.selected][i] = state.rgb[i];
                Hint(LOC("ui.color.custom_hint"));
                if (ImGui::Button(LOC("ui.color.restore"), ImVec2(-1, 0)))
                {
                    Set(state, state.original);
                    Publish(state, rgb);
                }
                if (ImGui::Button(LOC("ui.color.close"), ImVec2(-1, 0)))
                    ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            ImGui::PopStyleVar();
        }
    }

    // Compact colour row: label on the left, square swatch at the right edge.
    inline void ColorRow(const char *id, const char *label, int *rgb, int *alpha = nullptr)
    {
        ImGui::PushID(id);
        const float size = 18.0f;
        const float width = fmaxf(1.0f, ImGui::GetContentRegionAvail().x);
        const float textW = fmaxf(1.0f, width - size - 10.0f);
        const ImVec2 textSize = ImGui::CalcTextSize(label, nullptr, false, textW);
        const float rowH = fmaxf(26.0f, textSize.y + 6.0f);
        const ImVec2 start = ImGui::GetCursorPos();
        const ImVec2 screen = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(width, rowH));
        const ImVec2 after = ImGui::GetCursorPos();
        ImGui::GetWindowDrawList()->AddText(nullptr, 0.0f,
                                            ImVec2(screen.x, screen.y + (rowH - textSize.y) * 0.5f),
                                            TextPrimary(), label, nullptr, textW);
        ImGui::SetCursorPos(ImVec2(start.x + width - size, start.y + (rowH - size) * 0.5f));
        ColorSwatchPopup(label, rgb, alpha, size);
        ImGui::SetCursorPos(after);
        ImGui::PopID();
    }

    // A full-row, keyboard-navigable switch with wrapping multilingual captions:
    // label on the left, pill switch on the right.  InvisibleButton supplies the
    // native disabled, focus and input semantics.
    // `trailing` reserves space at the right end of the row (CheckboxColor's swatch).
    inline bool Checkbox(const char *label, bool *value, float trailing = 0.0f)
    {
        ImGui::PushID(label);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float trackW = 32.0f, trackH = 18.0f;
        const float width = fmaxf(1, ImGui::GetContentRegionAvail().x - trailing);
        const float available = fmaxf(1, width - trackW - 12.0f);
        const char *end = label;
        while (*end && !(end[0] == '#' && end[1] == '#'))
            ++end;
        const ImVec2 textSize = ImGui::CalcTextSize(label, end, false, available);
        const float rowHeight = fmaxf(28.0f, textSize.y + 8.0f);
        const bool pressed = ImGui::InvisibleButton(
            "##toggle", ImVec2(width, rowHeight), ImGuiButtonFlags_EnableNav);
        if (pressed)
            *value = !*value;
        const bool hovered = ImGui::IsItemHovered();
        ImGuiStorage *storage = ImGui::GetStateStorage();
        const ImGuiID anim = ImGui::GetID("knob");
        float k = storage->GetFloat(anim, *value ? 1.0f : 0.0f);
        k += ((*value ? 1.0f : 0.0f) - k) * fminf(1.0f, ImGui::GetIO().DeltaTime * 16.0f);
        storage->SetFloat(anim, k);
        ImDrawList *d = ImGui::GetWindowDrawList();
        const ImVec2 track(p.x + width - trackW, p.y + (rowHeight - trackH) * 0.5f);
        d->AddRectFilled(track, ImVec2(track.x + trackW, track.y + trackH),
                         hovered ? Color(52, 55, 63) : Track(), trackH * 0.5f);
        if (k > 0.01f)
            d->AddRectFilled(track, ImVec2(track.x + trackW, track.y + trackH), Accent(k),
                             trackH * 0.5f);
        const float knobX = track.x + 9.0f + (trackW - 18.0f) * k;
        d->AddCircleFilled(ImVec2(knobX, track.y + trackH * 0.5f), 6.0f,
                           *value ? OnAccent() : Color(107, 112, 122));
        d->AddText(nullptr, 0, ImVec2(p.x, p.y + (rowHeight - textSize.y) * .5f),
                   *value ? TextPrimary() : TextSecondary(), label, end, available);
        ImGui::PopID();
        return pressed;
    }

    // Switch row with a colour swatch after the switch: "label ... [switch] [swatch]".
    inline bool CheckboxColor(const char *label, bool *value, const char *id, int *rgb, int *alpha = nullptr)
    {
        const float size = 18.0f;
        ImGui::PushID(id);
        const float width = fmaxf(1.0f, ImGui::GetContentRegionAvail().x);
        const ImVec2 start = ImGui::GetCursorPos();
        const bool pressed = Checkbox(label, value, size + 10.0f);
        const float rowH = ImGui::GetItemRectSize().y;
        const ImVec2 after = ImGui::GetCursorPos();
        ImGui::SetCursorPos(ImVec2(start.x + width - size, start.y + (rowH - size) * 0.5f));
        ColorSwatchPopup(label, rgb, alpha, size);
        ImGui::SetCursorPos(after);
        ImGui::PopID();
        return pressed;
    }
} // namespace Kyrillos
