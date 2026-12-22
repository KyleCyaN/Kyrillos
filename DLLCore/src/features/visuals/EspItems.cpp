#include "EspItems.h"
#include "features/common/WorldObjects.h"
#include <Windows.h>
#include <math.h>

namespace
{
    constexpr unsigned kMaxPickups = 256, kMaxGrenades = 32, kMaxTracks = EspScene::kMaxPaths;
    constexpr unsigned kTrackPoints = EspScene::kMaxPathPoints - 1; // + the live position
    constexpr ULONGLONG kCollectMs = 100, kStillMs = 8000;
    constexpr float kStepMeters = 0.15f, kJumpMeters = 30.0f;

    struct Pickup
    {
        uintptr_t object;
        float position[3];
        char name[64];
    };

    struct Track
    {
        uintptr_t object; // 0 = free slot
        bool live; // grenade still in flight / on the ground
        bool still; // ended because it lay still for kStillMs (object may still be active)
        float points[kTrackPoints][3];
        unsigned count;
        float current[3]; // latest position (live only)
        ULONGLONG moved; // last time the grenade moved kStepMeters
        ULONGLONG ended; // time the grenade disappeared
    };

    Pickup g_pickups[kMaxPickups] = {};
    unsigned g_pickupCount = 0;
    WorldObjects::Object g_found[kMaxPickups] = {};
    uintptr_t g_grenades[kMaxGrenades] = {};
    unsigned g_grenadeCount = 0;
    Track g_tracks[kMaxTracks] = {};
    ULONGLONG g_collectTick = 0;

    float Distance(const float (&a)[3], const float (&b)[3])
    {
        const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
        return sqrtf(dx * dx + dy * dy + dz * dz);
    }

    void Copy(float (&to)[3], const float (&from)[3])
    {
        to[0] = from[0];
        to[1] = from[1];
        to[2] = from[2];
    }

    void Append(Track &t, const float (&p)[3])
    {
        if (t.count >= kTrackPoints)
        {
            // Full: keep every other point (the first and the newest survive).
            unsigned kept = 0;
            for (unsigned i = 0; i < t.count; i += 2) Copy(t.points[kept++], t.points[i]);
            t.count = kept;
        }
        Copy(t.points[t.count++], p);
    }

    void End(Track &t, ULONGLONG now)
    {
        t.live = false;
        t.ended = now;
    }

    void Start(uintptr_t object, const float (&p)[3], ULONGLONG now)
    {
        Track *slot = nullptr;
        for (auto &t: g_tracks)
            if (!t.object)
            {
                slot = &t;
                break;
            }
        if (!slot)
        {
            // All slots busy: reuse the track that ended first (live tracks are never evicted).
            for (auto &t: g_tracks)
                if (!t.live && (!slot || t.ended < slot->ended)) slot = &t;
        }
        if (!slot) return;
        *slot = {};
        slot->object = object;
        slot->live = true;
        slot->moved = now;
        Copy(slot->current, p);
        Append(*slot, p);
    }

    Track *LiveTrack(uintptr_t object)
    {
        for (auto &t: g_tracks)
            if (t.object == object && t.live) return &t;
        return nullptr;
    }

    void Collect(const EspStyleConfig::Settings &s, const float (&local)[3])
    {
        g_pickupCount = 0;
        if (s.showWeaponLabels)
        {
            const unsigned n = WorldObjects::Collect(WorldObjects::WantPickups, g_found, kMaxPickups);
            const float limit = static_cast<float>(s.weaponLabelMaxDistance);
            for (unsigned i = 0; i < n && g_pickupCount < kMaxPickups; ++i)
            {
                Pickup &p = g_pickups[g_pickupCount];
                if (!WorldObjects::ReadPosition(g_found[i].object, p.position)) continue;
                if (limit > 0.0f && Distance(p.position, local) > limit) continue;
                p.object = g_found[i].object;
                if (!WorldObjects::WeaponName(g_found[i].weaponId, p.name, sizeof(p.name))) p.name[0] = 0;
                ++g_pickupCount;
            }
        }
        g_grenadeCount = 0;
        if (s.showGrenadeArcs)
        {
            const unsigned n = WorldObjects::Collect(WorldObjects::WantGrenades, g_found, kMaxGrenades);
            for (unsigned i = 0; i < n; ++i) g_grenades[g_grenadeCount++] = g_found[i].object;
        }
    }

    // Per frame: follow the live grenades, end the ones that are gone, start new ones.
    void UpdateTracks(ULONGLONG now)
    {
        for (auto &t: g_tracks)
        {
            if (!t.object || !t.live) continue;
            bool listed = false;
            for (unsigned i = 0; i < g_grenadeCount && !listed; ++i) listed = g_grenades[i] == t.object;
            float p[3] = {};
            if (!listed || !WorldObjects::IsActive(t.object) || !WorldObjects::ReadPosition(t.object, p))
            {
                End(t, now);
                continue;
            }
            const float step = Distance(p, t.points[t.count - 1]);
            if (step > kJumpMeters)
            {
                // Pooled actor reused for a new grenade: close this path, start another.
                End(t, now);
                Start(t.object, p, now);
                continue;
            }
            Copy(t.current, p);
            if (step >= kStepMeters)
            {
                Append(t, p);
                t.moved = now;
            } else if (now - t.moved > kStillMs)
            {
                End(t, now); // lying still for long: treat as finished
                t.still = true;
            }
        }
        for (unsigned i = 0; i < g_grenadeCount; ++i)
        {
            const uintptr_t object = g_grenades[i];
            if (LiveTrack(object)) continue;
            // A track of this object that just ended (or ended lying still) is not restarted.
            bool recent = false;
            for (const auto &t: g_tracks)
                recent = recent || (t.object == object && !t.live && (t.still || now - t.ended < 500));
            float p[3] = {};
            if (recent || !WorldObjects::IsActive(object) || !WorldObjects::ReadPosition(object, p)) continue;
            Start(object, p, now);
        }
    }

    bool ToScreen(const EspDraw::Canvas &c, const float (&p)[3], float &sx, float &sy)
    {
        const float *m = c.matrix;
        const float w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15];
        if (!(w >= 0.05f)) return false;
        const float cx = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12];
        const float cy = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13];
        sx = c.x + c.w * 0.5f * (1.0f + cx / w);
        sy = c.y + c.h * 0.5f * (1.0f - cy / w);
        return isfinite(sx) && isfinite(sy) && fabsf(sx) < 1.0e5f && fabsf(sy) < 1.0e5f;
    }

    ImU32 Color(const float (&c)[4])
    {
        const auto channel = [](float v) -> int
        {
            if (!(v > 0.0f)) return 0;
            if (v >= 1.0f) return 255;
            return static_cast<int>(v * 255.0f + 0.5f);
        };
        return IM_COL32(channel(c[0]), channel(c[1]), channel(c[2]), channel(c[3]));
    }

    // Overlay fallback for one path (scene renderer not running).
    void DrawOverlayPath(const EspDraw::Canvas &c, const EspScene::Path &p, float dpi)
    {
        const ImU32 color = Color(p.color);
        const float thickness = p.thickness > 0.5f ? p.thickness : 0.5f;
        float px = 0.0f, py = 0.0f;
        bool previous = false;
        for (unsigned i = 0; i < p.count; ++i)
        {
            float x = 0.0f, y = 0.0f;
            const bool ok = ToScreen(c, p.points[i], x, y);
            if (ok && previous) c.list->AddLine(ImVec2(px, py), ImVec2(x, y), color, thickness);
            previous = ok;
            px = x;
            py = y;
        }
        if (p.marker && previous)
            c.list->AddCircle(ImVec2(px, py), 3.0f * dpi + thickness * 1.5f, color, 20, thickness);
    }
} // namespace

unsigned EspItems::Update(const EspDraw::Canvas &canvas, const EspStyleConfig::Settings &style,
                          const float (&local)[3], bool sceneHealthy, EspScene::Path *paths, unsigned capacity)
{
    const ULONGLONG now = GetTickCount64();
    if (!style.showWeaponLabels && !style.showGrenadeArcs)
    {
        Reset();
        return 0;
    }
    if (!g_collectTick || now - g_collectTick >= kCollectMs)
    {
        g_collectTick = now;
        Collect(style, local);
    }
    const float master = style.masterAlpha / 100.0f;
    const float dpi = style.dpiScaling && canvas.dpi > 0.0f ? canvas.dpi : 1.0f;

    if (style.showWeaponLabels)
    {
        const float limit = static_cast<float>(style.weaponLabelMaxDistance);
        for (unsigned i = 0; i < g_pickupCount; ++i)
        {
            const Pickup &p = g_pickups[i];
            const float distance = Distance(p.position, local);
            if (limit > 0.0f && distance > limit) continue;
            EspDraw::DrawItemLabel(canvas, style, p.position, p.name, distance);
        }
    } else
    {
        g_pickupCount = 0;
    }

    unsigned count = 0;
    if (!style.showGrenadeArcs)
    {
        for (auto &t: g_tracks) t = {};
        return 0;
    }
    UpdateTracks(now);
    const ULONGLONG linger = static_cast<ULONGLONG>(style.grenadeArcLinger) * 100ULL;
    const float base[4] = {
        style.grenadeArcColor[0] / 255.0f, style.grenadeArcColor[1] / 255.0f, style.grenadeArcColor[2] / 255.0f,
        style.grenadeArcColor[3] / 255.0f * master
    };
    for (auto &t: g_tracks)
    {
        if (!t.object) continue;
        float fade = 1.0f;
        if (!t.live)
        {
            const ULONGLONG age = now - t.ended;
            if (age >= linger)
            {
                t = {};
                continue;
            }
            if (style.grenadeArcFade) fade = 1.0f - static_cast<float>(age) / static_cast<float>(linger);
        }
        if (!paths || count >= capacity) continue;
        EspScene::Path &out = paths[count];
        out.count = 0;
        for (unsigned i = 0; i < t.count; ++i) Copy(out.points[out.count++], t.points[i]);
        if (t.live && Distance(t.current, t.points[t.count - 1]) > 0.01f) Copy(out.points[out.count++], t.current);
        out.color[0] = base[0];
        out.color[1] = base[1];
        out.color[2] = base[2];
        out.color[3] = base[3] * fade;
        out.thickness = style.grenadeArcThickness / 10.0f * dpi;
        out.marker = t.live && style.grenadeMarker != 0;
        if (out.count < 2 && !out.marker) continue;
        if (!sceneHealthy) DrawOverlayPath(canvas, out, dpi);
        ++count;
    }
    return count;
}

void EspItems::Reset()
{
    g_pickupCount = 0;
    g_grenadeCount = 0;
    g_collectTick = 0;
    for (auto &t: g_tracks) t = {};
}
