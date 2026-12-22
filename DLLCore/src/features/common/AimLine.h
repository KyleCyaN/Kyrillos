#pragma once
#include "imgui.h"
#include <math.h>

// 追踪线样式枚举（与 g_AimLineStyle 对应）。
enum AimLineStyle : int
{
    AimLineSolid = 0, // 实线
    AimLineDashed, // 虚线
    AimLineAnimated, // 动画虚线（蚂蚁线）
    AimLineRope, // 索命绳（扭动发光光带 + 目标端呼吸光点）
    AimLineLightning, // 闪电（抖动主枝 + 侧枝）
    AimLineEnergy, // 能量流（光点脉冲沿线段流向目标）
    AimLineStyleCount,
};

// 追踪线样式语言 key（供菜单下拉框使用）。
inline extern const char *AIM_LINE_STYLE_KEYS[] = {
    "battle.traceline.style.solid",
    "battle.traceline.style.dashed",
    "battle.traceline.style.animated",
    "battle.traceline.style.rope",
    "battle.traceline.style.lightning",
    "battle.traceline.style.energy",
};

inline extern constexpr int AIM_LINE_STYLE_COUNT =
        (int) (sizeof(AIM_LINE_STYLE_KEYS) / sizeof(AIM_LINE_STYLE_KEYS[0]));

// ─────────────────────────────────────────────────────────────────────────────
// 自瞄 / 静默自瞄「准星 → 目标受击部位」追踪线的通用绘制函数。
//
// 样式（style）：
//   0 = 实线
//   1 = 虚线（固定段长交替实段/空隙）
//   2 = 动画虚线（蚂蚁线，实段随时间沿线段流动）
//   3 = 索命绳（扭动发光光带 + 目标端呼吸光点，营造「索命」感）
//   4 = 闪电（抖动主枝 + 侧枝，带闪烁）
//   5 = 能量流（一串光点从准星脉冲流向目标）
//
// 颜色来自调用方传入的 ImU32（AABBGGRR 布局），特效样式只做亮度/透明度
// 变化、不改色相，因此仍完全遵循用户在菜单里配置的颜色（想「红色索命绳」
// 把颜色调成红色即可）。
//
// 本文件为 header-only，仅依赖 imgui.h，供 Aimbot.cpp / SilentAimbot.cpp
// 复用，避免两份重复的绘制代码。颜色、线宽、样式等配置由调用方从全局
// 配置变量（定义于 menu.cpp，声明于 menu.h）读取后传入。
// ─────────────────────────────────────────────────────────────────────────────
inline void DrawAimLineHelper(ImDrawList *dl, const ImVec2 &from,
                              const ImVec2 &to, ImU32 color, float width,
                              int style)
{
    if (style <= 0)
    {
        dl->AddLine(from, to, color, width);
        return;
    }

    const float dx = to.x - from.x;
    const float dy = to.y - from.y;
    const float len = sqrtf(dx * dx + dy * dy);
    if (len <= 1e-3f)
        return;

    const float ux = dx / len;
    const float uy = dy / len;

    // ── 虚线类（1 实虚线 / 2 动画蚂蚁线） ──
    if (style == AimLineDashed || style == AimLineAnimated)
    {
        const float dash = 8.0f; // 实段长
        const float gap = 6.0f; // 空隙长
        const float period = dash + gap; // 一个完整周期

        // 动画虚线：起始相位随时间推进，让实段沿线段方向流动（蚂蚁线）。
        float offset = 0.0f;
        if (style == AimLineAnimated)
            offset = fmodf(ImGui::GetTime() * 28.0f, period);

        float t = -offset;
        while (t < len)
        {
            float t0 = t;
            float t1 = t + dash;
            if (t0 < 0.0f)
                t0 = 0.0f;
            if (t1 > len)
                t1 = len;
            if (t1 > t0)
            {
                dl->AddLine(ImVec2(from.x + ux * t0, from.y + uy * t0),
                            ImVec2(from.x + ux * t1, from.y + uy * t1), color, width);
            }
            t += period;
        }
        return;
    }

    // ── 特效类（3 索命绳 / 4 闪电 / 5 能量流） ──
    const float kPi = 3.14159265358979323846f;
    const float time = ImGui::GetTime();
    // IM_COL32 生成的是 AABBGGRR 布局：R 在最低字节，G 次之，B 再次，A 最高。
    const int cr = (color >> 0) & 0xFF;
    const int cg = (color >> 8) & 0xFF;
    const int cb = (color >> 16) & 0xFF;
    // 垂直于线段方向的单位向量（用于摆动 / 抖动偏移）。
    const float perpX = -uy;
    const float perpY = ux;

    // ── 索命绳：一条扭动的发光绳带，从准星伸向目标，两端收紧、中段摆动 ──
    if (style == AimLineRope)
    {
        const float amp = width * 2.5f + 3.0f; // 摆动幅度
        const int segments = 48;

        // 第一遍：外层光晕（宽、低透明度）。
        ImVec2 prev = from;
        for (int i = 1; i <= segments; i++)
        {
            const float t = static_cast<float>(i) / segments;
            const float dist = t * len;
            const float taper = sinf(t * kPi); // 两端衰减到 0，中段最大
            const float phase = dist * 0.09f + time * 5.0f;
            const float off = sinf(phase) * amp * taper;
            const ImVec2 p(from.x + ux * dist + perpX * off,
                           from.y + uy * dist + perpY * off);
            dl->AddLine(prev, p, IM_COL32(cr, cg, cb, 50), width * 3.0f);
            prev = p;
        }
        // 第二遍：主光带（亮、正常宽度），覆盖在光晕之上。
        prev = from;
        for (int i = 1; i <= segments; i++)
        {
            const float t = static_cast<float>(i) / segments;
            const float dist = t * len;
            const float taper = sinf(t * kPi);
            const float phase = dist * 0.09f + time * 5.0f;
            const float off = sinf(phase) * amp * taper;
            const ImVec2 p(from.x + ux * dist + perpX * off,
                           from.y + uy * dist + perpY * off);
            dl->AddLine(prev, p, IM_COL32(cr, cg, cb, 235), width);
            prev = p;
        }
        // 目标端「呼吸」光点：像锁在目标身上的能量结。
        const float pulse = 0.5f + 0.5f * sinf(time * 6.0f);
        dl->AddCircleFilled(to, width * 2.0f + pulse * width * 2.0f,
                            IM_COL32(cr, cg, cb, 200));
        dl->AddCircleFilled(to, width * 4.0f + pulse * width * 3.0f,
                            IM_COL32(cr, cg, cb, 50));
        return;
    }

    // ── 闪电：抖动主枝 + 若干侧枝，带闪烁 ──
    if (style == AimLineLightning)
    {
        const int segments = 14;
        const float jitter = width * 3.0f + 5.0f;
        ImVec2 pts[16];
        pts[0] = from;
        for (int i = 1; i < segments; i++)
        {
            const float t = static_cast<float>(i) / segments;
            // 确定性高频抖动（避免真随机每帧大跳变）。
            const float n = sinf(t * 37.0f + time * 13.0f) +
                            0.5f * sinf(t * 71.0f - time * 23.0f);
            pts[i] = ImVec2(from.x + ux * t * len + perpX * n * jitter,
                            from.y + uy * t * len + perpY * n * jitter);
        }
        pts[segments] = to;
        // 主枝：光晕 + 亮线。
        dl->AddPolyline(pts, segments + 1, IM_COL32(cr, cg, cb, 60), 0,
                        width * 3.0f);
        dl->AddPolyline(pts, segments + 1, IM_COL32(cr, cg, cb, 255), 0, width);
        // 侧枝：从主枝中后段分叉出去的短闪电。
        for (int b = 0; b < 4; b++)
        {
            const float tb = 0.3f + 0.5f * static_cast<float>(b) / 4.0f;
            const float nb = sinf(tb * 37.0f + time * 13.0f) +
                             0.5f * sinf(tb * 71.0f - time * 23.0f);
            const ImVec2 bp(from.x + ux * tb * len + perpX * nb * jitter,
                            from.y + uy * tb * len + perpY * nb * jitter);
            const float dir = (b % 2 == 0) ? 1.0f : -1.0f;
            const float blen = len * (0.10f + 0.06f * sinf(tb * 23.0f));
            const ImVec2 bend(bp.x + perpX * dir * blen + ux * blen * 0.3f,
                              bp.y + perpY * dir * blen + uy * blen * 0.3f);
            dl->AddLine(bp, bend, IM_COL32(cr, cg, cb, 180), width * 0.8f);
        }
        dl->AddCircleFilled(to, width * 3.0f, IM_COL32(cr, cg, cb, 220));
        return;
    }

    // ── 能量流：一串光点从准星脉冲流向目标（循环），底衬一根细线 ──
    if (style == AimLineEnergy)
    {
        dl->AddLine(from, to, IM_COL32(cr, cg, cb, 70), width * 0.6f);
        const int dots = 5;
        const float period = 0.9f;
        for (int k = 0; k < dots; k++)
        {
            const float ph = fmodf(time / period + static_cast<float>(k) / dots, 1.0f);
            const ImVec2 p(from.x + ux * ph * len, from.y + uy * ph * len);
            const float glow = sinf(ph * kPi); // 0 → 1 → 0
            const float r = width * (1.2f + glow * 2.0f);
            const int alpha = static_cast<int>(50 + glow * 200);
            dl->AddCircleFilled(p, r, IM_COL32(cr, cg, cb, alpha));
            dl->AddCircleFilled(p, r * 1.8f, IM_COL32(cr, cg, cb, alpha / 3));
        }
        return;
    }
}
