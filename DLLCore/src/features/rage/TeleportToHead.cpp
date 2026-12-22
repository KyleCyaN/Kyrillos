#include "TeleportToHead.h"
#include "../../utils/utils.h"
#include "Ghost.h"
#include "SilentAimbot.h"
#include "features.h"
#include "imgui.h"
#include "memory.h"
#include <float.h>
#include <math.h>

bool TeleportToHead::isEnabled = false;
float TeleportToHead::g_teleportToHeadTargetPos[3] = {0, 0, 0};
bool TeleportToHead::g_teleportToHeadActive = false;
int TeleportToHead::g_teleportToHeadTargetIndex = -1;
int TeleportToHead::g_selectedEnemyIndex = -1;
int TeleportToHead::g_enemyCount = 0;
char TeleportToHead::g_enemyLabels[128][196] = {};
static int s_enemyPlayerIds[128] = {};
uintptr_t TeleportToHead::g_selectedTargetAddr = 0;
bool TeleportToHead::g_targetIsAlive = false;

bool TeleportToHead::InitFunctions()
{
    return true;
}

static uintptr_t GetPointer3()
{
    uintptr_t addr = Memory::ResolveAddress(FPS_YAW_EXPR);
    return addr ? (addr - 0x6C) : 0;
}

static int GetLocalTeam()
{
    const uintptr_t addr = Memory::ResolveAddress(TEAM_FRIEND_EXPR);
    uint32_t team = 0;
    return addr && Memory::SafeReadInt(addr, team) ? static_cast<int>(team) : -1;
}

void TeleportToHead::Run(const PlayerInfo *players, int count)
{
    const int selectedPlayerId =
            g_selectedEnemyIndex >= 0 && g_selectedEnemyIndex < g_enemyCount
                ? s_enemyPlayerIds[g_selectedEnemyIndex]
                : -1;
    g_teleportToHeadActive = false;
    g_teleportToHeadTargetIndex = -1;
    g_enemyCount = 0;
    memset(g_enemyLabels, 0, sizeof(g_enemyLabels));
    g_selectedTargetAddr = 0;
    g_targetIsAlive = false;

    if (!isEnabled || !Ghost::isEnabled || !players || count < 0)
        return;

    static bool initialized = false;
    if (!initialized)
    {
        InitFunctions();
        initialized = true;
    }

    uintptr_t pointer3 = GetPointer3();
    if (!pointer3)
        return;
    int localTeam = GetLocalTeam();
    if (localTeam < 0)
        return;

    struct EnemyRef
    {
        const PlayerInfo *info;
        BoneInfo head;
        int globalIndex;
    };
    EnemyRef eligibleEnemies[128];
    int eligibleCount = 0;

    for (int i = 0; i < count && eligibleCount < 128; i++)
    {
        const PlayerInfo &p = players[i];
        if (!p.isValid)
            continue;
        if (p.Team == localTeam)
            continue;

        BoneInfo head;
        bool found = false;
        for (int j = 0; j < p.boneCount; j++)
        {
            if (strcmp(p.bones[j].boneName, "Bip01_Head") == 0)
            {
                head = p.bones[j];
                found = true;
                break;
            }
        }
        if (found)
            eligibleEnemies[eligibleCount].head = head;
        else
        {
            head.x = p.X;
            head.y = p.Y;
            head.z = p.Z;
            eligibleEnemies[eligibleCount].head = head;
        }

        s_enemyPlayerIds[eligibleCount] = p.playerId;
        const char *nickname = p.nicknameKnown && p.nickname[0] ? p.nickname : p.displayName;
        const char *dogTag = p.dogTagKnown && p.dogTag[0] ? p.dogTag : "?";
        sprintf_s(g_enemyLabels[eligibleCount], sizeof(g_enemyLabels[eligibleCount]),
                  "%s - %s", nickname, dogTag);
        eligibleEnemies[eligibleCount].info = &p;
        eligibleEnemies[eligibleCount].globalIndex = eligibleCount;
        eligibleCount++;
    }

    g_enemyCount = eligibleCount;

    if (eligibleCount == 0)
    {
        if (!Memory::WriteFloat(pointer3 + 0x64, 0.0f))return;
        return;
    }

    // Keep a manual choice tied to the native ID when earlier slots join/leave.
    if (selectedPlayerId >= 0)
    {
        g_selectedEnemyIndex = -1;
        for (int i = 0; i < eligibleCount; ++i)
            if (s_enemyPlayerIds[i] == selectedPlayerId)
            {
                g_selectedEnemyIndex = i;
                break;
            }
    } else if (g_selectedEnemyIndex >= eligibleCount)
    {
        g_selectedEnemyIndex = -1;
    }

    bool shouldTeleportToSky = false;

    if (g_selectedEnemyIndex >= 0 && g_selectedEnemyIndex < eligibleCount)
    {
        if (eligibleEnemies[g_selectedEnemyIndex].info->HP <= 34.0f)
            shouldTeleportToSky = true;
    } else
    {
        bool anyAlive = false;
        for (int i = 0; i < eligibleCount; i++)
        {
            if (eligibleEnemies[i].info->HP > 34.0f)
            {
                anyAlive = true;
                break;
            }
        }
        if (!anyAlive)
            shouldTeleportToSky = true;
    }

    if (shouldTeleportToSky)
    {
        if (!Memory::WriteFloat(pointer3 + 0x64, 0.0f))return;
        // AutoTrigger stops on native target loss; keep its observation hooks alive.
        SilentAimbot::ClearTarget();
        if (!Memory::WriteFloat(pointer3 + 0x58, 0.0f))return;
        if (!Memory::WriteFloat(pointer3 + 0x5C, 0.0f))return;
        if (!Memory::WriteFloat(pointer3 + 0x60, 50.0f))return;
        g_teleportToHeadActive = true;
        return;
    }

    // ── Target selection ─────────────────────────────────────────
    const EnemyRef *target = nullptr;

    if (g_selectedEnemyIndex >= 0 && g_selectedEnemyIndex < eligibleCount)
    {
        target = &eligibleEnemies[g_selectedEnemyIndex];
        g_selectedTargetAddr =
                eligibleEnemies[g_selectedEnemyIndex].info->addr_playerCompPtr;
    } else
    {
        float bestDistAlive = FLT_MAX, bestDistDead = FLT_MAX;
        int bestAlive = -1, bestDead = -1;
        float vx = 0, vy = 0, vz = 0;
        Memory::SafeReadFloat(pointer3 + 0x58, vx);
        Memory::SafeReadFloat(pointer3 + 0x5C, vy);
        Memory::SafeReadFloat(pointer3 + 0x60, vz);

        for (int i = 0; i < eligibleCount; i++)
        {
            float dx = eligibleEnemies[i].head.x - vx;
            float dy = eligibleEnemies[i].head.y - vy;
            float dz = eligibleEnemies[i].head.z - vz;
            float dist = dx * dx + dy * dy + dz * dz;

            bool alive = (eligibleEnemies[i].info->HP > 34.0f);
            if (alive && dist < bestDistAlive)
            {
                bestDistAlive = dist;
                bestAlive = i;
            }
            if (!alive && dist < bestDistDead)
            {
                bestDistDead = dist;
                bestDead = i;
            }
        }

        if (bestAlive >= 0)
            target = &eligibleEnemies[bestAlive];
        else if (bestDead >= 0)
            target = &eligibleEnemies[bestDead];
    }

    if (!target)
        return;

    const BoneInfo &bestHead = target->head;
    const bool targetAlive = (target->info->HP > 34.0f);

    g_targetIsAlive = targetAlive;

    if (!Memory::WriteFloat(pointer3 + 0x58, bestHead.x + 0.5f))return;
    if (!Memory::WriteFloat(pointer3 + 0x5C, bestHead.y + 0.5f))return;
    if (!Memory::WriteFloat(pointer3 + 0x60, bestHead.z - 1.5f))return;

    g_teleportToHeadTargetPos[0] = bestHead.x;
    g_teleportToHeadTargetPos[1] = bestHead.y - 0.3f;
    g_teleportToHeadTargetPos[2] = bestHead.z - 1.5f;
    g_teleportToHeadActive = true;
    g_teleportToHeadTargetIndex = target->globalIndex;

    static uintptr_t prevTargetAddr = 0;
    static bool skipLockThisFrame = false;
    bool targetSwitched = (g_selectedEnemyIndex == -1 &&
                           target->info->addr_playerCompPtr != prevTargetAddr);
    if (targetSwitched)
    {
        if (!Memory::WriteFloat(pointer3 + 0x64, 0.0f))return;
        skipLockThisFrame = true;
    }
    prevTargetAddr = target->info->addr_playerCompPtr;

    bool wasSkipping = skipLockThisFrame;
    skipLockThisFrame = false;

    if (!isSilentAimbot && targetAlive && GetViewMatrix() && !wasSkipping)
    {
        ImGuiIO &io = ImGui::GetIO();
        float screenCenterX = io.DisplaySize.x * 0.5f;
        float screenCenterY = io.DisplaySize.y * 0.5f;

        float fovY = GetRealFOV();
        float aspectRatio = io.DisplaySize.x / io.DisplaySize.y;
        float fovX = 2.0f * atanf(tanf(fovY * 0.5f * PI / 180.0f) * aspectRatio) *
                     (180.0f / PI);
        float tanHalfFovX = tanf(fovX * 0.5f * PI / 180.0f);
        float tanHalfFovY = tanf(fovY * 0.5f * PI / 180.0f);

        float sx, sy;
        if (WorldToScreen(bestHead.x, bestHead.y, bestHead.z, sx, sy))
        {
            float ndcX = (sx - screenCenterX) / screenCenterX;
            float ndcY = (sy - screenCenterY) / screenCenterY;

            float neededDeltaYaw = -atanf(ndcX * tanHalfFovX) * (180.0f / PI);
            float neededDeltaPitch = -atanf(ndcY * tanHalfFovY) * (180.0f / PI);

            float currentYaw = 0.0f, currentPitch = 0.0f;
            Memory::SafeReadFloat(pointer3 + 0x6C, currentYaw);
            Memory::SafeReadFloat(pointer3 + 0x64, currentPitch);

            float newYaw = currentYaw + neededDeltaYaw;
            while (newYaw > 360.0f)
                newYaw -= 360.0f;
            while (newYaw < 0.0f)
                newYaw += 360.0f;

            float newPitch = currentPitch + neededDeltaPitch;
            if (newPitch > 89.0f)
                newPitch = 89.0f;
            if (newPitch < -89.0f)
                newPitch = -89.0f;

            if (!Memory::WriteFloat(pointer3 + 0x6C, newYaw))return;
            if (!Memory::WriteFloat(pointer3 + 0x64, newPitch))return;
        } else
        {
            float currentYawBehind = 0.0f;
            Memory::SafeReadFloat(pointer3 + 0x6C, currentYawBehind);
            float flippedYaw = currentYawBehind + 180.0f;
            while (flippedYaw >= 360.0f)
                flippedYaw -= 360.0f;
            while (flippedYaw < 0.0f)
                flippedYaw += 360.0f;
            if (!Memory::WriteFloat(pointer3 + 0x6C, flippedYaw))return;
            if (!Memory::WriteFloat(pointer3 + 0x64, 0.0f))return;
        }
    } else
    {
        if (!Memory::WriteFloat(pointer3 + 0x64, 0.0f))return;
    }
}

void TeleportToHead::Install()
{
}

void TeleportToHead::Uninstall()
{
    g_teleportToHeadActive = false;
    g_selectedEnemyIndex = -1;
    g_selectedTargetAddr = 0;
    g_enemyCount = 0;
    memset(g_enemyLabels, 0, sizeof(g_enemyLabels));
}
