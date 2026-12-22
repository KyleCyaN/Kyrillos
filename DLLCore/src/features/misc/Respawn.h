#pragma once

namespace Respawn
{
    extern int g_RespawnIntervalMs;
    extern bool isTriggerRespawnByTimer;
    extern bool isTriggerRespawnByHealthThreshold;
    extern bool isTriggerRespawnByKey;
    extern float healthThreshold;

    void Run();

    void Install();

    void Uninstall();

    bool StopAndJoin();

    bool IsRunning();
} // namespace Respawn
