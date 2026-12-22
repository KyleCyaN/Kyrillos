#pragma once
#include <stdint.h>
#include <Windows.h>
#include "../../../../Shared/AutoTriggerMode.h"

namespace AutoTrigger
{
    bool TryInstall(); // Enable the retained native classification/HUD hooks.
    bool TryUninstall(); // Retry until game-thread stop and hook restoration finish.
    void Install();

    void Uninstall();

    void Run(); // Publish desired settings; native calls stay on the game callback.
    // Mode 0: native Shoot/Pump/conditional Reload formula -> effective RPM -> ceil(ms).
    // Armory-derived effective playback rate is applied once, not multiplied twice.
    // One outstanding Start, serial/cycle acknowledgement, no catch-up bursts.
    bool IsCrosshairOnTarget();

    // Fresh native raycast target + ordinary weapon state + effective-team check.
    // State2 is an enemy beyond range; automatic firing accepts only state1.
    bool IsCrosshairOnEnemy();

    bool OwnsFiring(uintptr_t weapon); // Atomic ownership query; does not start firing.
    // Mode 1: native mouse down -> sustained held source -> mouse up; no Start/interval loop.
    // Mode 2: independent 0..1000ms deadline; 0 adds no wait, no catch-up bursts.
    extern volatile LONG g_mode;
    extern volatile LONG g_intervalMs;
    extern bool isEnabled;
} // namespace AutoTrigger
