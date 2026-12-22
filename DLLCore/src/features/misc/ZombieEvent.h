#pragma once
#include <stdint.h>

// Zombie event (single-player TLE) helpers.
namespace ZombieEvent
{
    // Desired state of "all weapons selectable in the zombie event armory".
    // Written by the in-game menu and by the shared-memory feature bitmap.
    extern bool allWeaponsEnabled;

    enum class State : int
    {
        Off = 0,
        WaitingForData = 1,
        Active = 2,
        SignatureMissing = 3,
        WriteFailed = 4,
    };

    struct Status
    {
        State state;
        uint32_t patchedWeapons; // class masks currently patched by us
        int zombieClassBit; // -1 until the zombie class was found
    };

    // Called every frame from Features::FeaturesByAssembly.
    void Update(bool enabled);

    // Restores every patched class mask. Returns true when nothing is left patched.
    bool TryUninstall();

    Status GetStatus();
} // namespace ZombieEvent
