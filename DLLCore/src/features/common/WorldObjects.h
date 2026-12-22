#pragma once
#include <Windows.h>
#include <stdint.h>

// Non-player world objects drawn by Chams and ESP: weapon pickups (guns lying on the
// ground: death drops and battle-royale loot), thrown grenades and other projectiles.
//
// Pooled actors: Level (*LOCAL_PLAYER_BASE) +0x08/+0x10 is a vector of actor pools; a pool
// keeps its definition id at +0x04 and its in-use actors in a std::list (head +0x10, size
// +0x18; node = {next, prev, actor}). Every actor of a pool shares one definition, so a pool
// is classified once from one of its actors by component type hash (component vtable+0x50 =
// "mov eax, imm32; ret"):
//   CPowerUpComponent 0xBA1A0DE1 -> weapon pickup (weapon id at component +0x60)
//   CGrenadeComponent 0x50871627 -> grenade
//   CProjectileComponent 0x00ADA7CE -> projectile
// Network weapon drops (a player's gun after death) are malloc'ed GameObjects, not pooled:
// they are read from the MultiplayerManager's pickup map (GAME_SESSION +0xB210).
// Plain memory reads only (no game calls): safe from any thread.
namespace WorldObjects
{
    enum Kind : int
    {
        KindWeaponPickup = 1,
        KindGrenade = 2,
        KindProjectile = 3,
    };

    enum Want : unsigned
    {
        WantPickups = 1u << 0,
        WantGrenades = 1u << 1,
        WantProjectiles = 1u << 2,
    };

    struct Object
    {
        uintptr_t object; // GameObject
        uintptr_t root; // scene root node (object + 0xB8)
        int kind; // Kind
        int weaponId; // KindWeaponPickup: armory weapon id (bits 20..30 = weapon index); else 0
    };

    // Active objects (object + 0x278 == 1) of the wanted kinds; returns the count written.
    unsigned Collect(unsigned want, Object *out, unsigned capacity);

    // World position (physics body / AABB centre when physics driven, else object + 0x58).
    bool ReadPosition(uintptr_t object, float (&position)[3]);

    // True while the object is still active (object + 0x278 == 1).
    bool IsActive(uintptr_t object);

    // Localized display name (UTF-8) of an armory weapon id; false when unknown.
    bool WeaponName(int weaponId, char *out, size_t size);

    struct Stats
    {
        LONG pools; // pools in the Level's pool vector
        LONG pickupPools; // pools classified as weapon pickups
        LONG pendingPools; // pools not classified yet (no actor with components seen)
        LONG pickups; // weapon pickups returned by the last Collect that wanted them
        LONG rejected; // active pickup actors that Collect skipped (unreadable / invalid weapon id)
    };

    // Diagnostics of the most recent Collect.
    void ReadStats(Stats &out);
} // namespace WorldObjects
