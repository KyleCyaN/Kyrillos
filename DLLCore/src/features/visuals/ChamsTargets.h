#pragma once
#include <Windows.h>
#include "ChamsSettings.h"

// Chams object collection, scene-node identification and ghost history.
// Refresh runs on the feature thread; Identify/Copy/CopyGhosts are safe from render threads.
namespace ChamsTargets
{
    enum Kind : int
    {
        KindEnemy = 0,
        KindAlly = 1,
        KindLocalBody = 2, // Third-person proxy (ThirdPerson::AttachedProxyRoot).
        KindLocalView = 3, // Local actor root: first-person arms + weapon.
        KindRagdoll = 4,
        KindDroppedWeapon = 5,
        KindProjectile = 6,
        KindCount = 7
    };

    struct Target
    {
        UINT_PTR actor; // GameObject; 0 for the third-person proxy.
        UINT_PTR root; // Scene node at actor+0xB8 (or the proxy root).
        float distance2; // Squared distance to the local player; < 0 when unknown (objects).
        float health; // 0..1 (players), 1 otherwise.
        float fade; // 0..1 alpha factor (ragdoll fade), 1 otherwise.
        int kind; // Kind
    };

    constexpr unsigned kCapacity = 256;

    void Refresh(const ChamsConfig::Settings &settings);

    // Walks node and its parents (+0x118) up to 64 levels; nearest matching root wins.
    bool Identify(UINT_PTR node, Target &out);

    // Copies the current published list (empty when older than 300 ms).
    unsigned Copy(Target *out, unsigned capacity);

    // 1 = skinned mesh ('daes'), 0 = rigid mesh ('daem'/'daeM'), -1 = unknown.
    int MeshClass(UINT_PTR node);

    struct Segment
    {
        float a[3];
        float b[3];
    };

    struct Ghost
    {
        int slot; // ChamsConfig::SlotBacktrack or SlotOnShot
        float alpha; // 0..1 age factor
        float radius; // capsule radius in world units
        unsigned first; // first index into the segment array
        unsigned count; // number of segments
    };

    constexpr unsigned kMaxGhosts = 128, kMaxSegments = 4096;

    unsigned CopyGhosts(const ChamsConfig::Settings &settings, Ghost *ghosts, unsigned ghostCapacity,
                        Segment *segments, unsigned segmentCapacity, unsigned &segmentCount);

    bool PrepareShotHook();

    bool EnableShotHook();

    bool DisableShotHook();

    // Drops all state and heap scratch. Call only after every Chams hook is disabled.
    void Clear();

    struct Stats
    {
        LONG enemies, allies, locals, ragdolls, drops, projectiles;
        LONG histories, shotGhosts, shotCalls, remoteShots, shotHook;
        LONG netClock; // 1 while the game's network clock is readable
        LONG delayAvg, delayMax; // interpolation delay (ms) of the enemies sampled last
    };

    // shotCalls / remoteShots are reset by each read.
    void ReadStats(Stats &out);
} // namespace ChamsTargets
