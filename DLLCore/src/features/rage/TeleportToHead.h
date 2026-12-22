#pragma once
#include "features/visuals/ESP.h"

namespace TeleportToHead
{
    extern bool isEnabled;

    void Run(const PlayerInfo *players, int count);

    bool InitFunctions();

    void Install();

    void Uninstall();

    extern float g_teleportToHeadTargetPos[3];
    extern bool g_teleportToHeadActive;
    extern int g_teleportToHeadTargetIndex;

    // Dropdown selection state
    extern int g_selectedEnemyIndex; // -1 = auto (nearest), 0-N = specific player
    extern int g_enemyCount; // number of eligible enemies
    extern char g_enemyLabels[128][196]; // Same eligible order: nickname - dogTag
    extern uintptr_t
    g_selectedTargetAddr; // playerCompPtr of selected enemy, 0=none
    extern bool g_targetIsAlive; // true = current locked target is alive
} // namespace TeleportToHead
