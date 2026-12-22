#include "ESP.h"
#include "ThirdPerson.h"
#include "EspDraw.h"
#include "EspGeometry.h"
#include "EspItems.h"
#include "EspPreview.h"
#include "EspScene.h"
#include "features/common/MultiplayerMatch.h"
#include "features/legit/Aimbot.h"
#include "features/rage/SilentAimbot.h"
#include <stdio.h>
#include <windows.h>

#include "../../utils/utils.h"
#include "../../utils/DllLogger.h"
#include "features/common/Players.h"
#include "features/common/Bones.h"
#include "features.h"
#include "imgui.h"
#include "memory.h"
#include "menu.h"
#include <math.h>

float LocalPlayerPosition[3];

// An ESP invocation carries one projection by value. Do not overwrite the
// shared ViewMatrix used by gameplay/other feature threads.
static bool ESPFinite(float value)
{
    return value <= 3.402823466e38f && value >= -3.402823466e38f;
}

static bool ReadESPProjection(uintptr_t actor, float *out)
{
    uintptr_t components = 0, player = 0, owner = 0, controller = 0;
    uintptr_t camera = 0, bound = 0, scene = 0, active = 0;
    if (!actor || !Memory::SafeReadPtr(actor + 0x160, components) || !components ||
        !Memory::SafeReadPtr(components + 0x38, player) || !player ||
        !Memory::SafeReadPtr(player + 8, owner) || owner != actor ||
        !Memory::SafeReadPtr(player + 0x190, controller) || !controller ||
        !Memory::SafeReadPtr(controller + 0x20, camera) || !camera ||
        !Memory::SafeReadPtr(player + 0x4D8, bound) || bound != camera ||
        !Memory::SafeReadPtr(camera + 0x148, scene) || !scene ||
        !Memory::SafeReadPtr(scene + 0x228, active) || active != camera)
        return false;
    // Read the bound camera, not SceneRoot's mutable last-pass frustum pointer.
    float verify[16];
    if (Memory::ReadMemoryBlock(camera + 0x304, out, sizeof(verify)) != sizeof(verify) ||
        Memory::ReadMemoryBlock(camera + 0x304, verify, sizeof(verify)) != sizeof(verify))
        return false;
    for (unsigned i = 0; i < 16; ++i)
        if (!ESPFinite(out[i]) || out[i] != verify[i]) return false;
    uintptr_t current = 0;
    return Memory::SafeReadPtr(controller + 0x20, current) && current == camera &&
           Memory::SafeReadPtr(scene + 0x228, current) && current == camera;
}

// Scene of the local camera (same chain as ReadESPProjection), for in-game rendering.
static uintptr_t ReadESPScene(uintptr_t actor)
{
    uintptr_t components = 0, player = 0, owner = 0, controller = 0, camera = 0, scene = 0;
    if (!actor || !Memory::SafeReadPtr(actor + 0x160, components) || !components ||
        !Memory::SafeReadPtr(components + 0x38, player) || !player ||
        !Memory::SafeReadPtr(player + 8, owner) || owner != actor ||
        !Memory::SafeReadPtr(player + 0x190, controller) || !controller ||
        !Memory::SafeReadPtr(controller + 0x20, camera) || !camera ||
        !Memory::SafeReadPtr(camera + 0x148, scene))
        return 0;
    return scene;
}

// 文件级 static（非 magic static），避免 manual-map 注入下多线程 TLS guard 未初始化崩溃
static PlayerInfo g_players[128];
static float g_campaignHealthScale[128];
static EspScene::Target g_sceneTargets[EspScene::kMaxTargets];
static EspScene::Path g_scenePaths[EspScene::kMaxPaths];
static EspDraw::DirectionTarget g_directionTargets[128];

// Damage trail per actor: holds the previous health barTrailHoldMs after a hit, then
// drains at barTrailSpeed %/s down to the current health.
struct ESPHealthTrail
{
    uintptr_t actor;
    float health, trail;
    ULONGLONG holdUntil, lastTick;
};

static ESPHealthTrail g_healthTrails[128];

static float UpdateHealthTrail(const EspStyleConfig::Settings &style, uintptr_t actor, float health, ULONGLONG now)
{
    ESPHealthTrail *slot = nullptr, *oldest = &g_healthTrails[0];
    for (auto &entry: g_healthTrails)
    {
        if (entry.actor == actor)
        {
            slot = &entry;
            break;
        }
        if (entry.lastTick < oldest->lastTick) oldest = &entry;
    }
    if (!slot)
    {
        slot = oldest;
        *slot = {actor, health, health, 0, now};
    }
    const float dt = now > slot->lastTick ? static_cast<float>(now - slot->lastTick) / 1000.0f : 0.0f;
    if (dt > 1.0f) slot->trail = health; // Not seen for a while: no stale trail.
    if (health < slot->health - 0.001f) slot->holdUntil = now + static_cast<ULONGLONG>(style.barTrailHoldMs);
    if (health >= slot->trail) slot->trail = health;
    else if (now >= slot->holdUntil)
    {
        slot->trail -= style.barTrailSpeed / 100.0f * dt;
        if (slot->trail < health) slot->trail = health;
    }
    slot->health = health;
    slot->lastTick = now;
    return slot->trail;
}

// Per-actor overlay state: smoothed screen box, fade in, and a last-frame snapshot that
// keeps fading out after the actor disappears (overlay drawing only).
struct ESPVisual
{
    uintptr_t actor;
    ULONGLONG firstSeen, lastSeen;
    bool seenThisFrame;
    bool hasBox;
    float box[4];
    bool hasSnapshot;
    EspDraw::Subject subject;
    bool hasSkeleton, hasHead;
    SkeletonSnapshot skeleton;
    SkeletonJoint head;
    char rows[3][160];
    char label[64];
};

static ESPVisual g_visuals[EspScene::kMaxTargets];

static ESPVisual *FindVisual(uintptr_t actor, ULONGLONG now)
{
    ESPVisual *empty = nullptr, *oldest = &g_visuals[0];
    for (auto &v: g_visuals)
    {
        if (v.actor == actor) return &v;
        if (!v.actor && !empty) empty = &v;
        if (v.lastSeen < oldest->lastSeen) oldest = &v;
    }
    ESPVisual *slot = empty ? empty : oldest;
    slot->actor = actor;
    slot->firstSeen = now;
    slot->lastSeen = now;
    slot->seenThisFrame = false;
    slot->hasBox = false;
    slot->hasSnapshot = false;
    return slot;
}

// Fade-in factor and bookkeeping for an actor drawn this frame.
static float TouchVisual(ESPVisual &v, const EspStyleConfig::Settings &style, ULONGLONG now)
{
    // A gap longer than the fade restarts the fade-in.
    if (now - v.lastSeen > static_cast<ULONGLONG>(style.fadeMs) + 100ULL)
    {
        v.firstSeen = now;
        v.hasBox = false;
    }
    v.lastSeen = now;
    v.seenThisFrame = true;
    if (!style.fadeInOut) return 1.0f;
    return EspGeometry::Clamp01(static_cast<float>(now - v.firstSeen) / static_cast<float>(style.fadeMs));
}

// Exponential smoothing of the screen box (smoothing % per 60 Hz frame).
static void SmoothBox(ESPVisual &v, const EspStyleConfig::Settings &style, float (&box)[4], float dt)
{
    if (style.smoothing <= 0 || !v.hasBox || !(dt > 0.0f) || dt > 0.25f)
    {
        for (int i = 0; i < 4; ++i) v.box[i] = box[i];
        v.hasBox = true;
        return;
    }
    const float keep = powf(style.smoothing / 100.0f, dt * 60.0f);
    for (int i = 0; i < 4; ++i)
    {
        v.box[i] = v.box[i] * keep + box[i] * (1.0f - keep);
        box[i] = v.box[i];
    }
}

static void StoreSnapshot(ESPVisual &v, const EspDraw::Subject &subject)
{
    v.subject = subject;
    v.hasSkeleton = subject.skeleton != nullptr;
    if (v.hasSkeleton) v.skeleton = *subject.skeleton;
    v.hasHead = subject.head != nullptr;
    if (v.hasHead) v.head = *subject.head;
    for (int i = 0; i < subject.rowCount && i < 3; ++i)
        strcpy_s(v.rows[i], sizeof(v.rows[i]), subject.rows[i] ? subject.rows[i] : "");
    strcpy_s(v.label, sizeof(v.label), subject.label ? subject.label : "");
    v.hasSnapshot = true;
}

// Re-points the stored subject at the entry's own copies.
static EspDraw::Subject SnapshotSubject(ESPVisual &v)
{
    EspDraw::Subject s = v.subject;
    s.skeleton = v.hasSkeleton ? &v.skeleton : nullptr;
    s.head = v.hasHead ? &v.head : nullptr;
    for (int i = 0; i < s.rowCount && i < 3; ++i) s.rows[i] = v.rows[i];
    s.label = v.label;
    return s;
}

static bool ESPActorIdentityUnchanged(const PlayerInfo &player)
{
    const uintptr_t actor = player.addr_playerCompPtr;
    if (actor < 0x10000 || actor > 0x7FFFFFFFFFFFULL - 0x27A)
        return false;
    // Pose capture is now deferred until after display filtering. Revalidate
    // the same ID/entity/team/component/life fields immediately before drawing.
    uint32_t identity[4];
    uintptr_t health = 0;
    uint8_t flags[2];
    return Memory::ReadMemoryBlock(actor + 0x94, identity, sizeof(identity)) == sizeof(identity) &&
           static_cast<int32_t>(identity[0]) == player.playerId &&
           identity[1] == player.entityId && identity[3] == player.Team &&
           Memory::ReadMemoryBlock(actor + 0x1A8, &health, sizeof(health)) == sizeof(health) &&
           health == player.addr_tempPtr1 &&
           Memory::ReadMemoryBlock(actor + 0x278, flags, sizeof(flags)) == sizeof(flags) &&
           flags[0] == 1 && flags[1] == 0;
}

static bool SelectESPHead(const PlayerInfo &player, bool campaign,
                          const SkeletonSnapshot &snapshot, SkeletonJoint &head)
{
    if (campaign)
    {
        // Preserve the existing campaign animation-head fallback exactly.
        for (int i = 0; i < player.boneCount; ++i)
            if (strcmp(player.bones[i].boneName, "Bip01_Head") == 0)
            {
                head = {player.bones[i].x, player.bones[i].y, player.bones[i].z};
                return true;
            }
        return false;
    }
    // Same head eligibility/coordinates as CollectPlayerBones -> GetPlayerHeadBone.
    // An animation pivot is never substituted for a missing multiplayer hit center.
    if (!IsSkeletonJointValid(snapshot, SKEL_HEAD) ||
        strcmp(snapshot.names[SKEL_HEAD], "Bip01_Head") != 0 ||
        !snapshot.hasHeadHitCenter)
        return false;
    head = snapshot.headHitCenter;
    return isfinite(head.x) && isfinite(head.y) && isfinite(head.z) &&
           fabsf(head.x) <= 50000.0f && fabsf(head.y) <= 50000.0f &&
           fabsf(head.z) <= 50000.0f;
}

// Actor the aim features are currently on (0 = none).
static uintptr_t CurrentAimTarget()
{
    if (isAimbot && Aimbot::g_hasTarget)
    {
        const uintptr_t actor = Aimbot::LockedActor();
        if (actor) return actor;
    }
    if (isSilentAimbot)
    {
        SilentAimbot::AutoFireTarget target = {};
        if (SilentAimbot::GetAutoFireTarget(target)) return target.actor;
    }
    return 0;
}

#ifndef NDEBUG
struct ESPProfileTotals
{
    ULONGLONG lastReport;
    unsigned frames;
    double totalMs, gatherMs, maximumMs;
    uint64_t fast, os, queries, full, indexed, failures, hits;
};

static ESPProfileTotals g_ESPProfile = {};

class ESPProfileScope
{
    LARGE_INTEGER frequency = {}, start = {}, gather = {};
    SkeletonReadMetrics before = {};
    bool valid = false, gathered = false;
    int players = 0;

public:
    ESPProfileScope()
    {
        valid = QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0 &&
                QueryPerformanceCounter(&start);
        if (valid)
            GetSkeletonReadMetrics(before);
    }

    void GatherComplete(int count)
    {
        players = count;
        gathered = valid && QueryPerformanceCounter(&gather);
    }

    ~ESPProfileScope()
    {
        LARGE_INTEGER end = {};
        if (!valid || !QueryPerformanceCounter(&end))
            return;
        SkeletonReadMetrics after = {};
        GetSkeletonReadMetrics(after);
        const double scale = 1000.0 / static_cast<double>(frequency.QuadPart);
        const double elapsed = (end.QuadPart - start.QuadPart) * scale;
        const double gatherTime = gathered ? (gather.QuadPart - start.QuadPart) * scale : elapsed;
        auto &p = g_ESPProfile;
        ++p.frames;
        p.totalMs += elapsed;
        p.gatherMs += gatherTime;
        if (elapsed > p.maximumMs) p.maximumMs = elapsed;
        p.fast += after.fastCopies - before.fastCopies;
        p.os += after.osReads - before.osReads;
        p.queries += after.virtualQueries - before.virtualQueries;
        p.full += after.fullCaptures - before.fullCaptures;
        p.indexed += after.indexedCaptures - before.indexedCaptures;
        p.failures += after.captureFailures - before.captureFailures;
        p.hits += after.batchHits - before.batchHits;
        const ULONGLONG now = GetTickCount64();
        if (!p.lastReport) p.lastReport = now;
        if (now - p.lastReport < 5000) return;
        char line[160];
        sprintf_s(line, sizeof(line), "avg %.2fms max %.2fms gather %.2fms players %d",
                  p.totalMs / p.frames, p.maximumMs, p.gatherMs / p.frames, players);
        DllLogger::Log("ESP/PERF", line);
        sprintf_s(line, sizeof(line), "fast/f %llu rpm/f %llu vq/f %llu",
                  static_cast<unsigned long long>(p.fast / p.frames),
                  static_cast<unsigned long long>(p.os / p.frames),
                  static_cast<unsigned long long>(p.queries / p.frames));
        DllLogger::Log("ESP/SKEL", line);
        sprintf_s(line, sizeof(line), "full %llu indexed %llu hits %llu failures %llu",
                  static_cast<unsigned long long>(p.full),
                  static_cast<unsigned long long>(p.indexed),
                  static_cast<unsigned long long>(p.hits),
                  static_cast<unsigned long long>(p.failures));
        DllLogger::Log("ESP/SKEL", line);
        p = {};
        p.lastReport = now;
    }
};
#endif

static void ToFloat4(const EspGeometry::Rgba &c, float (&out)[4])
{
    out[0] = c.r;
    out[1] = c.g;
    out[2] = c.b;
    out[3] = c.a;
}

void ESP::Render()
{
    const bool previewOpen = EspPreview::IsOpen();
    if (!isESP && !previewOpen)
    {
        EspItems::Reset();
        return;
    }
    const auto match = MultiplayerMatch::Capture(true);
    if (!match.modeKnown || (match.multiplayer && !match.active))
    {
        EspItems::Reset();
        return;
    }

#ifndef NDEBUG
    ESPProfileScope profile;
#endif
    PlayerQueryContext context = {};
    // ESP draws the complete snapshot directly; aim/trigger consumers keep their
    // own PlayerNeedBones request and their original target ordering.
    const unsigned needs =
            (isShowPlayerNickname ? PlayerNeedNickname : 0u) |
            (isShowPlayerDogTag ? PlayerNeedDogTag : 0u);
    const int playerCount = GetFeaturePlayers(g_players, 128, context,
                                              g_campaignHealthScale, needs);
#ifndef NDEBUG
    profile.GatherComplete(playerCount);
#endif
    const bool campaign = context.campaign;
    float renderMatrix[16] = {};
    SkeletonSnapshot localVisual = {};
    const ThirdPerson::VisualSkeletonStatus localVisualStatus =
            ThirdPerson::CopyVisualSkeleton(context.localActor, &localVisual, renderMatrix);
    const bool tpActive = localVisualStatus != ThirdPerson::VisualSkeletonStatus::Inactive;
    const bool tpReady = localVisualStatus == ThirdPerson::VisualSkeletonStatus::Ready;
    // The ESP preview window poses its mannequin with the local player's skeleton.
    if (previewOpen && context.localActor)
    {
        if (tpReady)
            EspPreview::SubmitLocalSkeleton(localVisual);
        else
        {
            SkeletonSnapshot local;
            if (CollectPlayerSkeleton(context.localActor, &local))
                EspPreview::SubmitLocalSkeleton(local);
        }
    }
    if (!isESP)
    {
        EspItems::Reset();
        return;
    }
    // A TP scene restores the native FP view before Present. Use its captured
    // projection for this entire ESP invocation (bones, boxes and indicators).
    // No fresh TP pass means no overlay on a potentially different camera view.
    if (tpActive && !tpReady) return;
    if (!tpActive && !ReadESPProjection(context.localActor, renderMatrix)) return;
    // Collection can cross a load/results transition. Validate again before
    // submitting any multiplayer draw commands; campaign ESP is independent.
    if ((campaign && match.multiplayer) ||
        (!campaign && (!match.active || !MultiplayerMatch::IsActive())))
        return;
    const int localTeam = static_cast<int>(context.localTeam);
    memcpy(LocalPlayerPosition, context.localPosition, sizeof(LocalPlayerPosition));

    const EspStyleConfig::Settings &style = g_EspStyle;
    const EspDraw::Options options = EspDraw::FromMenu();
    const ImGuiIO &io = ImGui::GetIO();
    const ULONGLONG now = GetTickCount64();
    static ULONGLONG s_lastFrame = 0;
    const float dt = s_lastFrame && now > s_lastFrame ? static_cast<float>(now - s_lastFrame) / 1000.0f : 0.0f;
    s_lastFrame = now;
    const EspDraw::Canvas canvas = {
        ImGui::GetBackgroundDrawList(), 0.0f, 0.0f, io.DisplaySize.x, io.DisplaySize.y, renderMatrix,
        EspDraw::DpiScale(), static_cast<float>(now % 1000000ULL) / 1000.0f
    };
    for (auto &v: g_visuals) v.seenThisFrame = false;

    // Both collectors supply stored health. Decode only this private ESP
    // buffer once per capture; GetPlayers()/aim feature HP semantics stay raw.
    for (int i = 0x00; i < playerCount; ++i)
        g_players[i].HP -= 34.0f;

    // In-game mode: EspScene draws boxes/skeletons/health bars inside the game's scene
    // pass; here we publish its targets and add text/markers at its anchors. Targets
    // without an anchor (or a stalled scene renderer) fall back to the overlay path.
    // Grenade paths are always drawn in the scene (both render modes) when enabled.
    const bool sceneMode = g_EspRenderMode == 1;
    const bool sceneHealthy = sceneMode && EspScene::Healthy();
    const uintptr_t sceneRoot = sceneMode || style.showGrenadeArcs ? ReadESPScene(context.localActor) : 0;
    // Render-path diagnostics (ESP:MODE): players drawn by the scene pass vs the overlay fallback.
    static LONG s_sceneDrawn = 0, s_overlayDrawn = 0;
    static ULONGLONG s_modeTick = 0;
    {
        const ULONGLONG modeNow = GetTickCount64();
        if (modeNow - s_modeTick >= 5000)
        {
            char modeLine[128];
            sprintf_s(modeLine, sizeof(modeLine), "mode=%d healthy=%d root=%d scene_drawn=%ld overlay=%ld",
                      g_EspRenderMode, sceneHealthy ? 1 : 0, sceneRoot ? 1 : 0, s_sceneDrawn, s_overlayDrawn);
            DllLogger::Log("ESP:MODE", modeLine);
            s_sceneDrawn = 0;
            s_overlayDrawn = 0;
            s_modeTick = modeNow;
        }
    }
    const uintptr_t aimActor = CurrentAimTarget();
    unsigned sceneCount = 0;
    int directionCount = 0;
    for (int i = 0; i < playerCount && playerCount > 0; i++)
    {
        PlayerInfo &player = g_players[i];
        if (!player.isValid)
            continue;
        if (!isfinite(player.HP) || player.HP <= 0.0f)
            continue;
        // The local player is never drawn (first or third person).
        if (player.addr_playerCompPtr == context.localActor)
            continue;

        const bool enemy = player.Team != static_cast<uint32_t>(localTeam) || player.nativeHostileOverride;
        if (enemy && !isShowEnemy)
            continue;
        if (!enemy && !isShowFriend)
            continue;

        player.distance = CalculateDistance(
            LocalPlayerPosition[0], LocalPlayerPosition[1], LocalPlayerPosition[2],
            player.X, player.Y, player.Z);
        // Direction indicator candidates use the same filters (on-screen test below).
        EspDraw::DirectionTarget *direction = nullptr;
        if (directionCount < 128)
        {
            direction = &g_directionTargets[directionCount++];
            direction->position[0] = player.X;
            direction->position[1] = player.Y;
            direction->position[2] = player.Z;
            direction->distance = player.distance;
            direction->enemy = enemy;
            float sx = 0.0f, sy = 0.0f;
            const float w = renderMatrix[3] * player.X + renderMatrix[7] * player.Y + renderMatrix[11] * player.Z +
                            renderMatrix[15];
            direction->onScreen = false;
            if (ESPFinite(w) && w >= 0.01f)
            {
                sx = io.DisplaySize.x * 0.5f * (1.0f + (renderMatrix[0] * player.X + renderMatrix[4] * player.Y +
                                                         renderMatrix[8] * player.Z + renderMatrix[12]) / w);
                sy = io.DisplaySize.y * 0.5f * (1.0f - (renderMatrix[1] * player.X + renderMatrix[5] * player.Y +
                                                         renderMatrix[9] * player.Z + renderMatrix[13]) / w);
                direction->onScreen = ESPFinite(sx) && ESPFinite(sy);
            }
        }
        if (style.maxDistance > 0 && player.distance > static_cast<float>(style.maxDistance))
            continue;

        const float healthScale = campaign ? g_campaignHealthScale[i] : 100.0f;
        const float hpMax = (isfinite(healthScale) && healthScale > 0.0f) ? healthScale : 100.0f;
        const float hpRaw = player.HP / hpMax;
        const float hpRatio = (hpRaw < 0.0f) ? 0.0f : (hpRaw > 1.0f) ? 1.0f : hpRaw;
        const float trail = UpdateHealthTrail(style, player.addr_playerCompPtr, hpRatio, now);
        const bool aimTarget = aimActor && player.addr_playerCompPtr == aimActor;

        ESPVisual &visual = *FindVisual(player.addr_playerCompPtr, now);
        const float fadeIn = TouchVisual(visual, style, now);

        // Identity rows: coordinates, nickname, dog tag (real collected metadata only).
        char coordinates[96];
        EspDraw::Subject subject = {};
        if (isShowPlayerPosition)
        {
            sprintf_s(coordinates, sizeof(coordinates), "XYZ %.1f  %.1f  %.1f", player.X, player.Y, player.Z);
            subject.rows[subject.rowCount++] = coordinates;
        }
        if (isShowPlayerNickname && player.nicknameKnown && player.nickname[0])
            subject.rows[subject.rowCount++] = player.nickname;
        if (isShowPlayerDogTag && player.dogTagKnown && player.dogTag[0])
            subject.rows[subject.rowCount++] = player.dogTag;
        subject.feet[0] = player.X;
        subject.feet[1] = player.Y;
        subject.feet[2] = player.Z;
        subject.hp = player.HP;
        subject.hpMax = hpMax;
        subject.health = hpRatio;
        subject.trail = trail;
        subject.distance = player.distance;
        subject.enemy = enemy;
        subject.aimTarget = aimTarget;
        subject.label = player.displayName;
        subject.fade = fadeIn;

        if (sceneMode && sceneRoot)
        {
            if (!campaign && !ESPActorIdentityUnchanged(player))
            {
                player.isValid = false;
                continue;
            }
            if (sceneCount < EspScene::kMaxTargets)
            {
                const EspGeometry::PlayerColors colors =
                        EspGeometry::ResolveColors(style, options.colors, enemy, aimTarget, hpRatio);
                EspScene::Target &t = g_sceneTargets[sceneCount++];
                t.actor = player.addr_playerCompPtr;
                ToFloat4(colors.box, t.boxColor);
                ToFloat4(colors.bone, t.boneColor);
                ToFloat4(colors.joint, t.jointColor);
                ToFloat4(colors.head, t.headColor);
                ToFloat4(colors.team, t.teamColor);
                t.health = hpRatio;
                t.trail = trail;
                t.distance = player.distance;
                t.alpha = EspGeometry::SubjectAlpha(style, player.distance, fadeIn);
                t.flags = (options.box3D ? EspScene::FlagBox3D : EspScene::FlagBox) |
                          (options.cornerBox ? EspScene::FlagCorner : 0u) |
                          (aimTarget ? EspScene::FlagAim : 0u);
                if (!style.showBox) t.flags &= ~(EspScene::FlagBox | EspScene::FlagBox3D);
                if (style.showSkeleton) t.flags |= EspScene::FlagSkeleton;
                if (style.showJoints) t.flags |= EspScene::FlagJoints;
                if (style.showHeadCircle) t.flags |= EspScene::FlagHead;
                if (options.showHealth && style.showHealthBar) t.flags |= EspScene::FlagHealth;
            }
            EspScene::Anchor anchor = {};
            if (sceneHealthy && EspScene::FindAnchor(player.addr_playerCompPtr, anchor))
            {
                float box[4] = {
                    anchor.left * io.DisplaySize.x, anchor.top * io.DisplaySize.y,
                    anchor.right * io.DisplaySize.x, anchor.bottom * io.DisplaySize.y
                };
                SmoothBox(visual, style, box, dt);
                subject.hasBounds = true;
                for (int k = 0; k < 4; ++k) subject.bounds[k] = box[k];
                subject.sceneDrawn = true;
                ++s_sceneDrawn;
                EspDraw::DrawPlayer(canvas, style, options, subject);
                visual.hasSnapshot = false; // scene-drawn players do not fade out on the overlay
                continue;
            }
        }
        if (sceneMode) ++s_overlayDrawn;

        // Dead/hidden-team entries are filtered before any ESP pose request.
        // Do not cull offscreen actors here: their snaplines/arrows may be visible.
        SkeletonSnapshot skeleton; // Collector clears output on every call.
        SkeletonJoint head = {};
        bool hasHead = false;
        const bool captured = CollectPlayerSkeleton(player.addr_playerCompPtr, &skeleton);
        if (!campaign && !ESPActorIdentityUnchanged(player))
        {
            player.isValid = false;
            continue;
        }
        if (captured)
        {
            hasHead = SelectESPHead(player, campaign, skeleton, head);
        } else if (campaign)
        {
            player.boneCount = 0x00;
        }
        subject.skeleton = captured ? &skeleton : nullptr;
        subject.head = hasHead ? &head : nullptr;
        if (!hasHead && !captured)
        {
            // Non-humanoid/missing skeleton: campaign marks the verified root only.
            if (!campaign) continue;
            subject.marker = true;
        } else
        {
            float box[4] = {};
            if (EspDraw::ComputeBounds(canvas, style, options, subject, box))
            {
                SmoothBox(visual, style, box, dt);
                subject.hasBounds = true;
                for (int k = 0; k < 4; ++k) subject.bounds[k] = box[k];
            }
        }
        EspDraw::DrawPlayer(canvas, style, options, subject);
        if (style.fadeInOut) StoreSnapshot(visual, subject);
    }

    // Fade-out: actors that vanished this frame keep their last snapshot for fadeMs.
    for (auto &v: g_visuals)
    {
        if (!v.actor || v.seenThisFrame) continue;
        const ULONGLONG gone = now - v.lastSeen;
        if (!style.fadeInOut || !v.hasSnapshot || gone >= static_cast<ULONGLONG>(style.fadeMs))
        {
            if (gone > 2000ULL) v.actor = 0;
            continue;
        }
        EspDraw::Subject subject = SnapshotSubject(v);
        subject.fade *= 1.0f - static_cast<float>(gone) / static_cast<float>(style.fadeMs);
        EspDraw::DrawPlayer(canvas, style, options, subject);
    }

    // Dropped weapon labels and grenade paths (overlay fallback while the scene is not drawing).
    const unsigned pathCount = EspItems::Update(canvas, style, LocalPlayerPosition,
                                                sceneRoot && EspScene::Healthy(), g_scenePaths, EspScene::kMaxPaths);

    if (sceneMode || sceneRoot)
    {
        EspScene::Style sceneStyle = {};
        sceneStyle.settings = style;
        sceneStyle.healthBarWidth = options.barWidth;
        sceneStyle.cornerRatio = options.cornerRatio;
        sceneStyle.dpiScale = canvas.dpi;
        sceneStyle.displayHeight = io.DisplaySize.y;
        EspScene::Publish(sceneRoot, g_sceneTargets, sceneCount, g_scenePaths, pathCount, sceneStyle);
    }

    // 敌人方向指示器（屏幕边缘燕尾箭头，按距离排序、可限制数量）
    EspDraw::DrawDirections(canvas, style, options, LocalPlayerPosition, g_directionTargets, directionCount);
}
