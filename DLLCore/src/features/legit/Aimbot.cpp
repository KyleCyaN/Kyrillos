#include "Aimbot.h"
#include "features/common/MultiplayerMatch.h"
#include "../../utils/utils.h"
#include "features/common/AimLine.h"
#include "features/common/Bones.h"
#include "ManualMapAllocator.h"
#include "features/common/ObstacleDetection.h"
#include "features/common/Players.h"
#include "features.h"
#include "imgui.h"
#include "memory.h"
#include "menu.h"
#include <math.h>

bool Aimbot::isEnabled = false;
float Aimbot::smooth = 0.0f;
float Aimbot::g_targetPitchDelta = 0.0f;
bool Aimbot::g_hasTarget = false;
float Aimbot::g_debugTargetPos[3] = {0, 0, 0};
bool Aimbot::g_debugHasTarget = false;
float Aimbot::g_debugTargetScreenPos[2] = {0, 0};
float Aimbot::g_aimFov = 40.0f;
int Aimbot::g_aimBoneIndex = 0;
bool Aimbot::g_aimAutoSelectBone = false;
bool Aimbot::g_aimDynamicSmooth = false;
bool Aimbot::g_aimUseObstacleCheck = true;

#define OFFSET_CONTROLLER_YAW 0x6C
#define OFFSET_CONTROLLER_PITCH 0x64

static uintptr_t g_gameBase = 0;

static PlayerInfo g_players[128];

// ── 目标粘性（sticky lock）状态 ────────────────────────────────────────
// 锁定目标后保持，除非它死亡/出 FOV/被遮挡超过 kStickyMaxObstructedFrames。
// 用 addr_playerCompPtr（跨帧稳定的玩家组件指针）识别"同一个玩家"。
static uintptr_t s_lockPlayer = 0; // 当前锁定的玩家组件指针
static int s_lockObstructed = 0; // 连续被遮挡的帧数
constexpr int kStickyMaxObstructedFrames = 20;
// 屏幕距离² 防抖阈值：旧目标离准星的距离比「最近目标」大超过此值才切换。
// 值越小越「粘」（越不容易切换）；此处约对应 NDC 距离 0.1（≈几度）。
constexpr float kStickyDist2Epsilon = 0.01f;

// 按骨骼名查找骨骼（智能选骨骼用）。
static const BoneInfo *FindBoneByName(const PlayerInfo &p, const char *name)
{
    for (int bj = 0; bj < p.boneCount; bj++)
    {
        if (strcmp(p.bones[bj].boneName, name) == 0)
            return &p.bones[bj];
    }
    return nullptr;
}

// 视线判定：掩体检测开关关闭时「无论是否被墙挡住都视为可见」，开启时才做
// 射线遮挡检测（被挡则不可见）。
static bool CanSeeTarget(const float *localPos, const float *bonePos)
{
    if (!Aimbot::g_aimUseObstacleCheck)
        return true;
    return ObstacleDetection::HasLineOfSight(localPos, bonePos);
}

// 计算骨骼投影到屏幕后离准星（屏幕中心）的距离²（NDC 距离²）。
// 用绝对世界坐标 × 完整 view-projection（等价 WorldToScreen），正确反映
// 「屏幕 2D 距离」，包括宽高比（水平/垂直 FOV 不同）的影响。越小越靠近准星。
static float ScreenDist2(const BoneInfo &b)
{
    const float cx = ViewMatrix[0] * b.x + ViewMatrix[4] * b.y +
                     ViewMatrix[8] * b.z + ViewMatrix[12];
    const float cy = ViewMatrix[1] * b.x + ViewMatrix[5] * b.y +
                     ViewMatrix[9] * b.z + ViewMatrix[13];
    const float w = ViewMatrix[3] * b.x + ViewMatrix[7] * b.y +
                    ViewMatrix[11] * b.z + ViewMatrix[15];
    // 背后目标（w<=0）屏幕投影无意义：正背后 cx≈0、cy≈0 会导致 cx/w≈0，被误判
    // 成「离准星最近」。返回极大值，让它排在候选最后，只锁视线前方的敌人。
    if (w < 0.01f)
        return 1e30f;
    const float ndcX = cx / w;
    const float ndcY = cy / w;
    return ndcX * ndcX + ndcY * ndcY;
}

// 自动选择目标的骨骼优先级：头 → 躯干 → 骨盆（头被遮挡时降级）。
static const char *const kSmartBonePriority[] = {
    "Bip01_Head", "Bip01_Spine", "Bip01_Pelvis",
};
constexpr int kSmartBonePriorityCount = 3;

bool Aimbot::InitGameFunctions()
{
    g_gameBase = Memory::GetModuleBase(GAME_MODULE);
    if (!g_gameBase)
        return false;
    ObstacleDetection::Install();
    return true;
}

static uintptr_t GetYawObject()
{
    const uintptr_t addr = Memory::ResolveAddress(FPS_YAW_EXPR);
    const uintptr_t yawObj = addr ? (addr - OFFSET_CONTROLLER_YAW) : 0;
    return yawObj;
}

static void ResetPitchOffset(uintptr_t yawObj)
{
    if (yawObj)
    {
        Memory::WriteFloat(yawObj + OFFSET_CONTROLLER_PITCH, 0.0f);
    }
}

bool Aimbot::InstallPitchHook()
{
    return true;
}

void Aimbot::UninstallPitchHook()
{
}

void Aimbot::Run()
{
    g_debugHasTarget = false;
    g_hasTarget = false;
    g_targetPitchDelta = 0.0f;

    if (!isEnabled)
        return;

    if (!GetViewMatrix())
        return;

    static bool initialized = false;
    if (!initialized)
    {
        if (!InitGameFunctions())
            return;
        initialized = true;
    }

    PlayerQueryContext context = {};
    const int playerCount = GetFeaturePlayers(g_players, 128, context, nullptr, PlayerNeedBones);
    if (playerCount <= 0x00)
    {
        s_lockPlayer = 0x00;
        s_lockObstructed = 0x00;
        return;
    }
    static uintptr_t previousOwner = 0x00;
    static bool previousCampaign = false;
    if (previousOwner != context.localActor ||
        previousCampaign != context.campaign)
    {
        s_lockPlayer = 0x00;
        s_lockObstructed = 0x00;
    }
    previousOwner = context.localActor;
    previousCampaign = context.campaign;
    const int localTeam = static_cast<int>(context.localTeam);
    float localPos[3];
    memcpy(localPos, context.localPosition, sizeof(localPos));
    localPos[2] += 1.6f; // Preserve the existing eye-height LOS/FOV origin.

    if (g_aimUseObstacleCheck)
        ObstacleDetection::Install();
    DrawFovCircle();

    uintptr_t yawObj = GetYawObject();
    if (!yawObj || yawObj != context.localActor)
        return;

    // 投影参数（用于转向角的 clip 坐标计算）。
    ImGuiIO &io = ImGui::GetIO();
    const float fovY = GetRealFOV();
    const float aspectRatio = io.DisplaySize.x / io.DisplaySize.y;
    const float fovX = 2.0f *
                       atanf(tanf(fovY * 0.5f * PI / 180.0f) * aspectRatio) *
                       (180.0f / PI);
    const float tanHalfFovX = tanf(fovX * 0.5f * PI / 180.0f);
    const float tanHalfFovY = tanf(fovY * 0.5f * PI / 180.0f);

    const PlayerInfo *best = nullptr;
    BoneInfo bestBone;
    // ── FOV 判定：3D 点积 + cos ──
    // forward 用 view-projection 的 w 行 [VM3,VM7,VM11]（= 纯前向量/深度方向）。
    // 不能用 clip.z 行 [VM2,VM6,VM10]——它混入了投影的深度映射平移项，会把
    // 相机位置掺进 dot，导致排序偏向「距离近」而非「离准星近」。
    const float forward[3] = {ViewMatrix[3], ViewMatrix[7], ViewMatrix[11]};
    const float cosHalfFov = cosf(g_aimFov * 0.5f * PI / 180.0f);
    // 放宽 1e-4 避免 FOV=360 时 cos(180°)=-1 的浮点边界把正背后(dot≈-1)排除。
    float bestDot = cosHalfFov - 1e-4f;

    if (bool aiming = IsAimingDownSight(); !aiming)
    {
        if (!(isTeleportToHead && !isSilentAimbot))
            ResetPitchOffset(yawObj);
        return;
    }

    if (!g_aimAutoSelectBone)
    {
        if (g_aimBoneIndex < 0 || g_aimBoneIndex >= KNOWN_BONE_COUNT)
            return;
    }

    struct AimCandidate
    {
        const PlayerInfo *p;
        BoneInfo bone;
        float screenDist2; // 屏幕距离²（NDC），越小越靠近准星
        float playerScreenDist2; // 玩家代表屏幕距离²（智能选=三骨骼最小；否则=该骨骼）
        int priority; // 骨骼优先级（智能选骨骼：0头 1躯干 2骨盆；否则 0）
    };
    int maxBones = 0;
    for (int pi = 0; pi < playerCount; pi++)
        if (g_players[pi].boneCount > maxBones)
            maxBones = g_players[pi].boneCount;
    if (maxBones == 0)
        maxBones = 1;
    const int maxCandidates = playerCount * (g_aimAutoSelectBone ? maxBones : 1);
    auto candidates =
            static_cast<AimCandidate *>(ManualMapAllocator::Instance().allocate(
                maxCandidates * sizeof(AimCandidate)));
    if (!candidates)
        return;
    int candidateCount = 0;

    for (int pi = 0; pi < playerCount; pi++)
    {
        const PlayerInfo &p = g_players[pi];
        if (!p.isValid)
            continue;
        if (!IsFeaturePlayerAlive(p))
            continue;
        if (p.Team == localTeam && !p.nativeHostileOverride)
            continue;

        if (g_aimAutoSelectBone)
        {
            // 自动选择目标 = 智能选骨骼：头/躯干/骨盆各生成一个候选。玩家排序用
            // 「最佳骨骼的屏幕距离²」作代表；同玩家内按骨骼优先级（头>躯干>骨盆），
            // 能锁头就锁头，头被遮挡自动降级躯干/骨盆。
            const BoneInfo *bones[kSmartBonePriorityCount];
            float dots[kSmartBonePriorityCount]; // FOV 判定用（3D 夹角）
            float sd2[kSmartBonePriorityCount]; // 排序用（屏幕距离²）
            float playerSd2 = 1e30f;
            for (int k = 0; k < kSmartBonePriorityCount; k++)
            {
                bones[k] = FindBoneByName(p, kSmartBonePriority[k]);
                if (!bones[k])
                    continue;

                const float dx3 = bones[k]->x - localPos[0];
                const float dy3 = bones[k]->y - localPos[1];
                const float dz3 = bones[k]->z - localPos[2];
                const float dist3 = sqrtf(dx3 * dx3 + dy3 * dy3 + dz3 * dz3);
                if (dist3 <= 0.0001f)
                {
                    bones[k] = nullptr;
                    continue;
                }
                dots[k] = (dx3 / dist3) * forward[0] +
                          (dy3 / dist3) * forward[1] +
                          (dz3 / dist3) * forward[2];
                sd2[k] = ScreenDist2(*bones[k]);
                if (sd2[k] < playerSd2)
                    playerSd2 = sd2[k];
            }
            for (int k = 0; k < kSmartBonePriorityCount; k++)
            {
                if (!bones[k])
                    continue;
                if (dots[k] > bestDot)
                {
                    candidates[candidateCount++] = {&p, *bones[k], sd2[k], playerSd2, k};
                }
            }
        } else
        {
            const char *targetBoneName = KNOWN_BONE_NAMES[g_aimBoneIndex];
            const BoneInfo *targetBone = nullptr;
            for (int bj = 0; bj < p.boneCount; bj++)
            {
                if (strcmp(p.bones[bj].boneName, targetBoneName) == 0)
                {
                    targetBone = &p.bones[bj];
                    break;
                }
            }
            if (!targetBone)
                continue;

            const float dx3 = targetBone->x - localPos[0];
            const float dy3 = targetBone->y - localPos[1];
            const float dz3 = targetBone->z - localPos[2];
            const float dist3 = sqrtf(dx3 * dx3 + dy3 * dy3 + dz3 * dz3);
            if (dist3 <= 0.0001f)
                continue;
            const float dot = (dx3 / dist3) * forward[0] +
                              (dy3 / dist3) * forward[1] +
                              (dz3 / dist3) * forward[2];

            if (dot > bestDot)
            {
                const float sd2 = ScreenDist2(*targetBone);
                candidates[candidateCount++] = {&p, *targetBone, sd2, sd2, 0};
            }
        }
    }

    // 排序：先按玩家代表「屏幕距离²」升序（离准星最近的玩家在前），同玩家内按
    // 骨骼优先级升序（头>躯干>骨盆），保证「能锁头就锁头」，头被遮挡才降级。
    for (int i = 1; i < candidateCount; i++)
    {
        const AimCandidate key = candidates[i];
        int j = i - 1;
        while (j >= 0 &&
               (candidates[j].playerScreenDist2 > key.playerScreenDist2 ||
                (candidates[j].playerScreenDist2 == key.playerScreenDist2 &&
                 candidates[j].priority > key.priority)))
        {
            candidates[j + 1] = candidates[j];
            j--;
        }
        candidates[j + 1] = key;
    }

    // ── 目标粘性（sticky lock）：仅当上一帧目标仍「离准星足够近」时保持 ──
    // 与当前最近目标（candidates[0]，已按屏幕距离升序排好）的差距在防抖阈值内才
    // 保持，避免两个目标角度接近时来回跳；视角转到别人（差距超阈值）则立即切换。
    // 对保持的玩家，遍历其候选骨骼，找第一个可见的（智能选骨骼下头优先）。
    bool foundLocked = false;
    bool keepLocked = false;
    if (s_lockPlayer && candidateCount > 0)
    {
        const float nearestSd2 = candidates[0].playerScreenDist2;
        for (int i = 0; i < candidateCount; i++)
        {
            if (candidates[i].p->addr_playerCompPtr != s_lockPlayer)
                continue;
            foundLocked = true;
            if (candidates[i].playerScreenDist2 <=
                nearestSd2 + kStickyDist2Epsilon)
            {
                keepLocked = true;
                const float bp[3] = {
                    candidates[i].bone.x, candidates[i].bone.y,
                    candidates[i].bone.z
                };
                if (CanSeeTarget(localPos, bp))
                {
                    best = candidates[i].p;
                    bestBone = candidates[i].bone;
                    s_lockObstructed = 0;
                }
            }
            break;
        }
    }

    if (best)
    {
        // 锁定玩家可见（头/躯干/骨盆任一）→ 已锁定，继续。
    } else if (keepLocked && s_lockObstructed < kStickyMaxObstructedFrames)
    {
        // 锁定玩家还在防抖范围内，但所有候选骨骼都被遮挡，且未超时 → 保持。
        s_lockObstructed++;
        ManualMapAllocator::Instance().deallocate(candidates);
        return;
    } else
    {
        // 锁定玩家死亡/出 FOV/离准星变远（视角转走），或遮挡超时 → 切到最近目标。
        s_lockPlayer = 0;
        s_lockObstructed = 0;
        for (int i = 0; i < candidateCount; i++)
        {
            const AimCandidate &c = candidates[i];
            float bonePos3[3] = {c.bone.x, c.bone.y, c.bone.z};
            if (CanSeeTarget(localPos, bonePos3))
            {
                best = c.p;
                bestBone = c.bone;
                break;
            }
        }
    }

    if (!best || !IsFeaturePlayerAlive(*best))
    {
        if (!(isTeleportToHead && !isSilentAimbot))
            ResetPitchOffset(yawObj);
        ManualMapAllocator::Instance().deallocate(candidates);
        return;
    }

    // 记录本次锁定的玩家，供下一帧粘性识别。
    s_lockPlayer = best->addr_playerCompPtr;

    g_debugTargetPos[0] = bestBone.x;
    g_debugTargetPos[1] = bestBone.y;
    g_debugTargetPos[2] = bestBone.z;
    WorldToScreen(bestBone.x, bestBone.y, bestBone.z, g_debugTargetScreenPos[0],
                  g_debugTargetScreenPos[1]);
    g_debugHasTarget = true;
    // 标记已锁定目标，供 AutoTrigger 读取（候选生成已过滤 HP<=34 和队友，
    // 故此处目标必存活）。
    g_hasTarget = true;

    // ── 平滑度：固定 或 动态（按距离） ──
    // 动态时近目标快速锁定、远目标更平滑（打远距离移动靶更稳）。
    float aimFactor;
    if (g_aimDynamicSmooth)
    {
        const float dx3 = bestBone.x - localPos[0];
        const float dy3 = bestBone.y - localPos[1];
        const float dz3 = bestBone.z - localPos[2];
        const float dist3 = sqrtf(dx3 * dx3 + dy3 * dy3 + dz3 * dz3);
        // 10m~50m 线性增强平滑：远处 smooth 最多增强一半。
        const float t = fminf(fmaxf((dist3 - 10.0f) / 40.0f, 0.0f), 1.0f);
        const float dynSmooth = smooth + (1.0f - smooth) * 0.5f * t;
        aimFactor = 1.0f - dynSmooth * 0.95f;
    } else
    {
        aimFactor = 1.0f - smooth * 0.95f;
    }

    // ── 转向角：bestBone 绝对世界坐标 × 完整 view-projection（含平移列）──
    // 用绝对坐标 + 完整矩阵（等价 WorldToScreen），使摄像机位置（含 UnderMap
    // 下沉）被正确考虑。不能用「bestBone-localPos 相对方向 × 旋转部分」——那只
    // 在摄像机=localPos 时等价，UnderMap 下沉摄像机后会锁错高度。atan2f 用 w
    // 符号区分前/后，覆盖 ±180°。
    const float cx = ViewMatrix[0] * bestBone.x + ViewMatrix[4] * bestBone.y +
                     ViewMatrix[8] * bestBone.z + ViewMatrix[12];
    const float cy = ViewMatrix[1] * bestBone.x + ViewMatrix[5] * bestBone.y +
                     ViewMatrix[9] * bestBone.z + ViewMatrix[13];
    const float w = ViewMatrix[3] * bestBone.x + ViewMatrix[7] * bestBone.y +
                    ViewMatrix[11] * bestBone.z + ViewMatrix[15];

    const float neededDeltaYaw = -atan2f(cx * tanHalfFovX, w) * (180.0f / PI);
    // 俯仰角 = 目标方向相对「水平面」的角，水平距离 = sqrt(右² + 前²)。
    // 不能用 w 当分母：背后 w<0 会得到 ±180°，再被 clamp 到 ±90 导致 pitch 抽搐。
    const float horizontalDist =
            sqrtf((cx * tanHalfFovX) * (cx * tanHalfFovX) + w * w);
    const float neededDeltaPitch =
            atan2f(cy * tanHalfFovY, horizontalDist) * (180.0f / PI);

    float currentYaw = 0.0f;
    Memory::SafeReadFloat(yawObj + OFFSET_CONTROLLER_YAW, currentYaw);

    // 目标绝对 yaw，连续追踪以消除目标在正背后时 atan2f 的 ±180° 跳变（否则
    // neededDeltaYaw 在 ±179 间来回跳，视角闪）。
    float targetYaw = currentYaw + neededDeltaYaw;
    while (targetYaw > 360.0f)
        targetYaw -= 360.0f;
    while (targetYaw < 0.0f)
        targetYaw += 360.0f;
    static float s_targetYaw = 0.0f;
    static bool s_targetYawValid = false;
    if (s_targetYawValid)
    {
        float d = targetYaw - s_targetYaw;
        while (d > 180.0f)
            d -= 360.0f;
        while (d < -180.0f)
            d += 360.0f;
        s_targetYaw += d;
    } else
    {
        s_targetYaw = targetYaw;
        s_targetYawValid = true;
    }
    float deltaYaw = s_targetYaw - currentYaw;
    while (deltaYaw > 180.0f)
        deltaYaw -= 360.0f;
    while (deltaYaw < -180.0f)
        deltaYaw += 360.0f;
    float newYaw = currentYaw + deltaYaw * aimFactor;
    while (newYaw > 360.0f)
        newYaw -= 360.0f;
    while (newYaw < 0.0f)
        newYaw += 360.0f;

    float currentPitch = 0.0f;
    Memory::SafeReadFloat(yawObj + OFFSET_CONTROLLER_PITCH, currentPitch);
    float newPitch = currentPitch + neededDeltaPitch * aimFactor;
    if (newPitch > 90.0f)
        newPitch = 90.0f;
    if (newPitch < -90.0f)
        newPitch = -90.0f;

    if (!(isTeleportToHead && !isSilentAimbot))
    {
        if (!Memory::WriteFloat(yawObj + OFFSET_CONTROLLER_YAW, newYaw))
        {
            ManualMapAllocator::Instance().deallocate(candidates);
            return;
        }
        if (!Memory::WriteFloat(yawObj + OFFSET_CONTROLLER_PITCH, newPitch))
        {
            ManualMapAllocator::Instance().deallocate(candidates);
            return;
        }
    }
    ManualMapAllocator::Instance().deallocate(candidates);
}

void Aimbot::DrawFovCircle()
{
    if (!isAimbot || !MultiplayerMatch::Capture(true).active)
        return;
    ImDrawList *dl = ImGui::GetBackgroundDrawList();
    const ImGuiIO &io = ImGui::GetIO();
    const float fovY = GetRealFOV();
    const float halfFovYRad = fovY * 0.5f * PI / 180.0f;
    const float tanHalfFovY = tanf(halfFovYRad);
    const float screenCenterY = io.DisplaySize.y * 0.5f;
    // g_aimFov 是全角，半径用半角正切 tan(g_aimFov/2)。tan 在 90° 处发散
    //（180° 全角 = 前方半球已盖满全屏），超过 180° 后 tan 周期归零/变负，故把
    // 半角 clamp 到 89.9°，让圈在 FOV>=180° 时保持「全屏」而不再缩小/消失。
    const float halfFovDeg = fminf(g_aimFov * 0.5f, 89.9f);
    const float radius =
            screenCenterY * tanf(halfFovDeg * PI / 180.0f) / tanHalfFovY;

    if (!MultiplayerMatch::IsActive())
        return;
    dl->AddCircle(ImVec2(io.DisplaySize.x * 0.5f, screenCenterY), radius,
                  IM_COL32(g_FovCircleColor[0], g_FovCircleColor[1],
                           g_FovCircleColor[2], 100),
                  64, 2.0f);
}

void Aimbot::DrawAimLine()
{
    if (!isEnabled || !MultiplayerMatch::Capture(true).active)
        return;

    if (!GetViewMatrix())
        return;

    PlayerQueryContext context = {};
    const int playerCount = GetFeaturePlayers(g_players, 128, context, nullptr, PlayerNeedBones);
    if (playerCount <= 0x00 || context.campaign)
        return;
    const int localTeam = static_cast<int>(context.localTeam);
    float localPos[3];
    memcpy(localPos, context.localPosition, sizeof(localPos));
    localPos[2] += 1.6f;

    if (!g_aimAutoSelectBone)
    {
        if (g_aimBoneIndex < 0 || g_aimBoneIndex >= KNOWN_BONE_COUNT)
            return;
    }

    ImGuiIO &io = ImGui::GetIO();
    const float screenCenterX = io.DisplaySize.x * 0.5f;
    const float screenCenterY = io.DisplaySize.y * 0.5f;

    // FOV 判定用 3D 点积 + cos（与 Run / SilentAimbot 一致）。
    const float forward[3] = {ViewMatrix[3], ViewMatrix[7], ViewMatrix[11]};
    const float cosHalfFov = cosf(g_aimFov * 0.5f * PI / 180.0f);

    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 from(screenCenterX, screenCenterY);
    const ImU32 color =
            IM_COL32(g_AimLineColor[0], g_AimLineColor[1], g_AimLineColor[2], 220);

    // 关闭掩体检测时，只画「准星正对」的那一个敌人（屏幕距离²最小）。
    float bestBoneSd2 = 1e30f;
    float bestBoneSx = 0.0f, bestBoneSy = 0.0f;
    bool haveBestBone = false;

    for (int pi = 0; pi < playerCount; pi++)
    {
        const PlayerInfo &p = g_players[pi];
        if (!p.isValid)
            continue;
        if (!IsFeaturePlayerAlive(p))
            continue;
        if (p.Team == localTeam && !p.nativeHostileOverride)
            continue;

        const BoneInfo *targetBone = nullptr;
        float bestDot = cosHalfFov - 1e-4f; // 同 Run：放宽 FOV=360 正背后的浮点边界

        if (g_aimAutoSelectBone)
        {
            // 自动选择目标 = 智能选骨骼：头 → 躯干 → 骨盆，选第一个 FOV 内且可见的
            //（与 Run 锁敌一致：能锁头就锁头，头被挡降级躯干/骨盆）。
            for (int k = 0; k < kSmartBonePriorityCount; k++)
            {
                const BoneInfo *b = FindBoneByName(p, kSmartBonePriority[k]);
                if (!b)
                    continue;
                const float dx3 = b->x - localPos[0];
                const float dy3 = b->y - localPos[1];
                const float dz3 = b->z - localPos[2];
                const float dist3 = sqrtf(dx3 * dx3 + dy3 * dy3 + dz3 * dz3);
                if (dist3 <= 0.0001f)
                    continue;
                const float dot = (dx3 / dist3) * forward[0] +
                                  (dy3 / dist3) * forward[1] +
                                  (dz3 / dist3) * forward[2];
                if (dot <= cosHalfFov) // FOV 外
                    continue;
                const float bp[3] = {b->x, b->y, b->z};
                if (!CanSeeTarget(localPos, bp)) // 被遮挡，降级下一个骨骼
                    continue;
                targetBone = b;
                bestDot = dot;
                break;
            }
        } else
        {
            const char *targetBoneName = KNOWN_BONE_NAMES[g_aimBoneIndex];
            for (int bj = 0; bj < p.boneCount; bj++)
            {
                if (strcmp(p.bones[bj].boneName, targetBoneName) == 0)
                {
                    targetBone = &p.bones[bj];
                    break;
                }
            }
            if (!targetBone)
                continue;

            const float dx3 = targetBone->x - localPos[0];
            const float dy3 = targetBone->y - localPos[1];
            const float dz3 = targetBone->z - localPos[2];
            const float dist3 = sqrtf(dx3 * dx3 + dy3 * dy3 + dz3 * dz3);
            if (dist3 <= 0.0001f)
                continue;
            bestDot = (dx3 / dist3) * forward[0] +
                      (dy3 / dist3) * forward[1] +
                      (dz3 / dist3) * forward[2];
        }

        if (!targetBone)
            continue;
        if (bestDot <= cosHalfFov)
            continue;

        // 选好骨骼后再投影到屏幕，取画线终点。
        float sx = 0.0f, sy = 0.0f;
        if (!WorldToScreen(targetBone->x, targetBone->y, targetBone->z, sx, sy))
            continue;

        const float bonePos3[3] = {targetBone->x, targetBone->y, targetBone->z};
        if (!CanSeeTarget(localPos, bonePos3))
            continue;

        if (g_aimUseObstacleCheck)
        {
            // 开启掩体检测：画所有可见的敌人（原逻辑）。
            if (!MultiplayerMatch::IsActive())
                return;
            DrawAimLineHelper(dl, from, ImVec2(sx, sy), color, g_AimLineWidth,
                              g_AimLineStyle);
        } else
        {
            // 关闭掩体检测：只画准星正对（屏幕距离²最小）的那一个。
            const float sd2 = ScreenDist2(*targetBone);
            if (sd2 < bestBoneSd2)
            {
                bestBoneSd2 = sd2;
                bestBoneSx = sx;
                bestBoneSy = sy;
                haveBestBone = true;
            }
        }
    }

    if (!g_aimUseObstacleCheck && haveBestBone)
    {
        if (!MultiplayerMatch::IsActive())
            return;
        DrawAimLineHelper(dl, from, ImVec2(bestBoneSx, bestBoneSy), color,
                          g_AimLineWidth, g_AimLineStyle);
    }
}

uintptr_t Aimbot::LockedActor()
{
    return s_lockPlayer;
}
