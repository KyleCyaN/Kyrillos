#include "Players.h"

#include "Bones.h"
#include "features.h"
#include "memory.h"
#include "../../utils/utils.h"
#include "../../utils/DllLogger.h"
#include <math.h>
#include <stddef.h>

namespace
{
    static constexpr uintptr_t kPlayerMinAddress = 0x10000;
    static constexpr uintptr_t kPlayerMaxAddress = 0x7FFFFFFFFFFFULL;
    static constexpr uintptr_t kCampaignTreeLimit = 0x1000;
    static constexpr int kCampaignTreeDepth = 0x40;
    static_assert(sizeof(uintptr_t) == 8, "Campaign NPC layout requires x64");

    static bool PlayerAddress(uintptr_t address)
    {
        return address >= kPlayerMinAddress && address < kPlayerMaxAddress;
    }

    static bool PlayerRead(uintptr_t base, uintptr_t offset, void *out, size_t size)
    {
        if (!out || !size || !PlayerAddress(base) ||
            offset > kPlayerMaxAddress - base)
            return false;
        const uintptr_t address = base + offset;
        return size <= kPlayerMaxAddress - address &&
               Memory::ReadMemoryBlock(address, out, size) == size;
    }

    template<typename T>
    static bool PlayerReadField(uintptr_t base, uintptr_t offset, T &out)
    {
        return PlayerRead(base, offset, &out, sizeof(out));
    }

    static bool ReadPlayerWorldPosition(uintptr_t actor, float *position)
    {
        uintptr_t physicsGate = 0x00, body = 0x00;
        uint8_t physicsByte = 0x00;
        if (!PlayerReadField(actor, 0x370, physicsGate) ||
            !PlayerReadField(actor, 0x178, physicsByte))
            return false;
        if (!physicsGate && !physicsByte)
        {
            if (!PlayerRead(actor, 0x58, position, sizeof(float) * 3))
                return false;
        } else
        {
            uint32_t flags = 0x00;
            if (!PlayerReadField(actor, 0xB8, body) ||
                !PlayerReadField(body, 0x160, flags))
                return false;
            if ((flags & 0x800U) != 0x00)
            {
                // The native AABB getter mutates dirty bounds. Never invoke it from
                // the overlay thread, and never treat its sentinel/stale bounds as XYZ.
                float bounds[6];
                if ((flags & 0x400U) != 0x00 ||
                    !PlayerRead(body, 0x100, bounds, sizeof(bounds)))
                    return false;
                for (int axis = 0x00; axis < 3; ++axis)
                {
                    if (!isfinite(bounds[axis]) || !isfinite(bounds[axis + 3]) ||
                        bounds[axis] > bounds[axis + 3])
                        return false;
                    position[axis] = bounds[axis] * 0.5f + bounds[axis + 3] * 0.5f;
                }
            } else
            {
                uintptr_t table = 0x00, getter = 0x00;
                BYTE code[5];
                static const BYTE inlineTransform[] = {0x48, 0x8D, 0x41, 0x58, 0xC3};
                if (!PlayerReadField(body, 0x00, table) ||
                    !PlayerReadField(table, 0x88, getter) ||
                    !PlayerRead(getter, 0x00, code, sizeof(code)) ||
                    memcmp(code, inlineTransform, sizeof(code)) != 0x00 ||
                    !PlayerRead(body, 0x88, position, sizeof(float) * 3))
                    return false;
            }
            uint32_t flagsAfter = 0x00;
            uintptr_t bodyAfter = 0x00;
            if (!PlayerReadField(body, 0x160, flagsAfter) ||
                flagsAfter != flags || !PlayerReadField(actor, 0xB8, bodyAfter) ||
                bodyAfter != body)
                return false;
        }
        uintptr_t gateAfter = 0x00;
        uint8_t byteAfter = 0x00;
        if (!PlayerReadField(actor, 0x370, gateAfter) ||
            !PlayerReadField(actor, 0x178, byteAfter) ||
            gateAfter != physicsGate || byteAfter != physicsByte)
            return false;
        return isfinite(position[0]) && isfinite(position[1]) &&
               isfinite(position[2]) && fabsf(position[0]) < 50000.0f &&
               fabsf(position[1]) < 50000.0f && fabsf(position[2]) < 50000.0f;
    }

    static bool ReadPlayerMode(bool &campaign)
    {
        uintptr_t manager = 0x00;
        uint8_t multiplayer = 0x00;
        // Existing GAME_SESSION AOB resolves global manager RVA1CFBC48.
        // IDA and campaign CE capture: byte+BC is the multiplayer flag, NOT +1870.
        if (!Memory::SafeReadPtr(Memory::ResolveAddress(GAME_SESSION), manager) ||
            !PlayerReadField(manager, 0xBC, multiplayer) || multiplayer > 1)
            return false;
        campaign = multiplayer == 0x00;
        return true;
    }


    // Native ordinary-player ID domain is 0..0x46 (RVA0x800730).
    // The indexed vector is NOT the selected zone's generic-actor vector.
    static constexpr int kMultiplayerPlayerLimit = 0x47;
    static constexpr int kMultiplayerRosterCount = 128;
    static constexpr size_t kMultiplayerRosterStride = 0x28;

    struct MultiplayerArraySnapshot
    {
        uintptr_t slot = 0x00;
        uintptr_t manager = 0x00;
        uintptr_t begin = 0x00;
        uintptr_t end = 0x00;
        uintptr_t session = 0;
        uint32_t mode = 0, phase = 0;
        int count = 0x00;
        uintptr_t actors[kMultiplayerPlayerLimit] = {};
    };

    struct PlayerIdentityBlock
    {
        int32_t playerId;
        uint32_t entityId;
        uint32_t reserved;
        uint32_t team;
    };

    struct PlayerLifeFlags
    {
        uint8_t active, deleted;
    };

    static_assert(sizeof(PlayerIdentityBlock) == 0x10, "actor identity layout");
    static_assert(sizeof(PlayerLifeFlags) == 2, "actor life flags layout");

    // Cache the trivially copied scalar/string prefix, NOT the large bones/debug tail.
    // Caller-owned buffers stay independent: ESP's HP decode cannot change aim HP.
    struct PlayerCoreCacheEntry
    {
        uint64_t epoch;
        uintptr_t manager, begin, end, actor, session;
        uint32_t mode, phase;
        unsigned metadata;
        unsigned char prefix[offsetof(PlayerInfo, bones)];
        char displayName[64];
        int playerIndex;
    };

    static_assert(sizeof(PlayerCoreCacheEntry) < 1024, "lightweight player cache");
    static SRWLOCK s_PlayerBatchLock = SRWLOCK_INIT;
    static DWORD s_PlayerBatchOwner = 0;
    static uint64_t s_PlayerBatchEpoch = 0;
    static bool s_PlayerBatchActive = false;
    static PlayerCoreCacheEntry s_PlayerCoreCache[kMultiplayerPlayerLimit] = {};

    static void InvalidatePlayerBatch()
    {
        AcquireSRWLockExclusive(&s_PlayerBatchLock);
        if (s_PlayerBatchActive && s_PlayerBatchOwner == GetCurrentThreadId())
            for (int i = 0; i < kMultiplayerPlayerLimit; ++i)
                s_PlayerCoreCache[i].epoch = 0;
        ReleaseSRWLockExclusive(&s_PlayerBatchLock);
    }

    static bool RestorePlayerCore(const MultiplayerArraySnapshot &snapshot,
                                  int id, PlayerInfo &out, unsigned &metadata)
    {
        bool found = false;
        AcquireSRWLockExclusive(&s_PlayerBatchLock);
        const PlayerCoreCacheEntry &entry = s_PlayerCoreCache[id];
        if (s_PlayerBatchActive && s_PlayerBatchOwner == GetCurrentThreadId() &&
            entry.epoch == s_PlayerBatchEpoch && entry.manager == snapshot.manager &&
            entry.begin == snapshot.begin && entry.end == snapshot.end &&
            entry.actor == snapshot.actors[id] && entry.session == snapshot.session &&
            entry.mode == snapshot.mode && entry.phase == snapshot.phase)
        {
            memcpy(&out, entry.prefix, sizeof(entry.prefix));
            memcpy(out.displayName, entry.displayName, sizeof(out.displayName));
            out.playerIndex = entry.playerIndex;
            out.boneCount = 0;
            metadata = entry.metadata;
            found = true;
        }
        ReleaseSRWLockExclusive(&s_PlayerBatchLock);
        return found;
    }

    static void StorePlayerCore(const MultiplayerArraySnapshot &snapshot,
                                int id, const PlayerInfo &player, unsigned metadata)
    {
        // Locks protect local copies only. No game reads/calls while holding the lock.
        AcquireSRWLockExclusive(&s_PlayerBatchLock);
        if (s_PlayerBatchActive && s_PlayerBatchOwner == GetCurrentThreadId())
        {
            PlayerCoreCacheEntry &entry = s_PlayerCoreCache[id];
            entry.epoch = 0;
            entry.manager = snapshot.manager;
            entry.begin = snapshot.begin;
            entry.end = snapshot.end;
            entry.actor = snapshot.actors[id];
            entry.session = snapshot.session;
            entry.mode = snapshot.mode;
            entry.phase = snapshot.phase;
            entry.metadata = metadata;
            memcpy(entry.prefix, &player, sizeof(entry.prefix));
            memcpy(entry.displayName, player.displayName, sizeof(entry.displayName));
            entry.playerIndex = player.playerIndex;
            entry.epoch = s_PlayerBatchEpoch;
        }
        ReleaseSRWLockExclusive(&s_PlayerBatchLock);
    }

    static void ClearMultiplayerCache()
    {
        g_allPlayerActiveCount = 0x00;
        memset(g_allPlayerActiveAddrs, 0, sizeof(g_allPlayerActiveAddrs));
        memset(g_allPlayerActiveTeams, 0, sizeof(g_allPlayerActiveTeams));
    }

    static void ClearPlayerIdentity(PlayerInfo &out)
    {
        out.nativeHostileOverride = false;
        out.playerId = -1;
        out.entityId = 0x00;
        out.actualHP = 0.0f;
        out.deploymentState = 0x00;
        out.connectionKnown = false;
        out.connected = false;
        out.nicknameKnown = false;
        out.nickname[0] = '\0';
        out.dogTagKnown = false;
        out.dogTagTruncated = false;
        out.dogTag[0] = '\0';
    }

    static bool ReadMultiplayerArray(MultiplayerArraySnapshot &out)
    {
        if (!GAME_SESSION[0])
            return false;
        out.slot = Memory::ResolveAddress(GAME_SESSION);
        uint8_t multiplayer = 0;
        uintptr_t bounds[2];
        if (!Memory::SafeReadPtr(out.slot, out.manager) ||
            !PlayerReadField(out.manager, 0xBC, multiplayer) || multiplayer != 1 ||
            !PlayerRead(out.manager, 0x1F18, bounds, sizeof(bounds)) ||
            !PlayerReadField(out.manager, 0x10, out.session) ||
            !PlayerReadField(out.manager, 0x1870, out.mode) ||
            !PlayerReadField(out.manager, 0x1E08, out.phase))
            return false;
        out.begin = bounds[0];
        out.end = bounds[1];
        if (!PlayerAddress(out.begin) || !PlayerAddress(out.end) ||
            out.end < out.begin || (out.end - out.begin) % sizeof(uintptr_t))
            return false;
        const uintptr_t vectorCount = (out.end - out.begin) / sizeof(uintptr_t);
        out.count = vectorCount < kMultiplayerPlayerLimit ? static_cast<int>(vectorCount) : kMultiplayerPlayerLimit;
        return out.count == 0 || PlayerRead(out.begin, 0, out.actors,
                                            sizeof(uintptr_t) * out.count);
    }

    static bool MultiplayerArrayUnchanged(const MultiplayerArraySnapshot &snapshot)
    {
        uintptr_t manager = 0, bounds[2], actors[kMultiplayerPlayerLimit], session = 0;
        uint32_t mode = 0, phase = 0;
        uint8_t multiplayer = 0;
        return Memory::SafeReadPtr(snapshot.slot, manager) && manager == snapshot.manager &&
               PlayerReadField(manager, 0xBC, multiplayer) && multiplayer == 1 &&
               PlayerRead(manager, 0x1F18, bounds, sizeof(bounds)) &&
               bounds[0] == snapshot.begin && bounds[1] == snapshot.end &&
               PlayerReadField(manager, 0x10, session) && session == snapshot.session &&
               PlayerReadField(manager, 0x1870, mode) && mode == snapshot.mode &&
               PlayerReadField(manager, 0x1E08, phase) && phase == snapshot.phase &&
               (snapshot.count == 0 ||
                (PlayerRead(bounds[0], 0, actors, sizeof(uintptr_t) * snapshot.count) &&
                 memcmp(actors, snapshot.actors, sizeof(uintptr_t) * snapshot.count) == 0));
    }

    struct MultiplayerRosterSnapshot
    {
        bool known = false;
        uint8_t records[kMultiplayerRosterCount][kMultiplayerRosterStride];
        int slotsByPlayerId[kMultiplayerPlayerLimit];
    };

    static void BuildMultiplayerRoster(uintptr_t manager,
                                       MultiplayerRosterSnapshot &out)
    {
        for (int id = 0x00; id < kMultiplayerPlayerLimit; ++id)
            out.slotsByPlayerId[id] = -1;
        out.known = PlayerRead(manager, 0x1C8, out.records, sizeof(out.records));
        if (!out.known)
            return;
        for (int slot = 0x00; slot < kMultiplayerRosterCount; ++slot)
        {
            const uint8_t *record = out.records[slot];
            int16_t id = -1;
            memcpy(&id, record + 0x18, sizeof(id));
            if (record[0x01] != 1 || id < 0x00 || id >= kMultiplayerPlayerLimit)
                continue;
            // Roster slot is NOT playerId. Ambiguous duplicate IDs are unavailable.
            int &mapped = out.slotsByPlayerId[id];
            mapped = mapped == -1 ? slot : -2;
        }
    }

    static bool MultiplayerRosterEntryUnchanged(uintptr_t manager,
                                                const MultiplayerRosterSnapshot &roster, int playerId)
    {
        if (!roster.known)
            return true;
        const int slot = roster.slotsByPlayerId[playerId];
        if (slot < 0x00)
            return true;
        uint8_t current[kMultiplayerRosterStride];
        const uint8_t *original = roster.records[slot];
        return PlayerRead(manager, 0x1C8 + slot * kMultiplayerRosterStride,
                          current, sizeof(current)) &&
               current[0x01] == original[0x01] &&
               memcmp(current + 0x02, original + 0x02, 22) == 0x00 &&
               memcmp(current + 0x18, original + 0x18, sizeof(int16_t)) == 0x00;
    }

    static void ReadMultiplayerNickname(const MultiplayerRosterSnapshot &roster,
                                        int playerId, PlayerInfo &out)
    {
        if (!roster.known)
            return;
        const int slot = roster.slotsByPlayerId[playerId];
        if (slot == -2)
            return;
        out.connectionKnown = true;
        out.connected = slot >= 0x00;
        if (!out.connected)
            return;
        const uint8_t *name = roster.records[slot] + 0x02;
        size_t length = 0x00;
        // 22 bytes before the int16 playerId, not a char* and not unbounded strlen.
        while (length < 22 && name[length])
            ++length;
        memcpy(out.nickname, name, length);
        out.nickname[length] = '\0';
        out.nicknameKnown = true;
    }

    static void ReadMultiplayerDogTag(uintptr_t actor, PlayerInfo &out)
    {
        uint8_t header[32], after[32];
        uintptr_t pointer = 0x00;
        uint64_t length = 0x00, capacity = 0x00;
        if (!PlayerRead(actor, 0x760, header, sizeof(header)))
            return;
        memcpy(&pointer, header, sizeof(pointer));
        memcpy(&length, header + 0x10, sizeof(length));
        memcpy(&capacity, header + 0x18, sizeof(capacity));
        if (capacity < 15 || length > capacity || (capacity < 16 && length >= 16))
            return;
        const size_t count = length < sizeof(out.dogTag) ? static_cast<size_t>(length) : sizeof(out.dogTag) - 1;
        char raw[sizeof(out.dogTag)] = {};
        if (count)
        {
            if (capacity < 16)
                memcpy(raw, header, count);
            else if (!PlayerRead(pointer, 0x00, raw, count))
                return;
        }
        if (!PlayerRead(actor, 0x760, after, sizeof(after)) ||
            memcmp(header, after, sizeof(header)) != 0x00)
            return;
        // Match native UI dogTag (RVA0xD51CD0): advance each byte twice on a copy.
        // Never modify the game's string; an empty known string remains empty.
        for (size_t i = 0x00; i < count; ++i)
        {
            uint8_t value = static_cast<uint8_t>(raw[i]);
            for (int step = 0x00; step < 2; ++step)
                value = value == 'z' ? 'a' : value == 'Z' ? 'A' : value == '9' ? '0' : static_cast<uint8_t>(value + 1);
            out.dogTag[i] = static_cast<char>(value);
        }
        out.dogTag[count] = '\0';
        out.dogTagKnown = true;
        out.dogTagTruncated = length > count;
    }

    static bool MultiplayerPlayerUnchanged(const PlayerInfo &player)
    {
        const uintptr_t actor = player.addr_playerCompPtr;
        PlayerIdentityBlock identity;
        PlayerLifeFlags flags;
        uintptr_t health = 0;
        return PlayerRead(actor, 0x94, &identity, sizeof(identity)) &&
               identity.playerId == player.playerId && identity.entityId == player.entityId &&
               identity.team == player.Team &&
               PlayerReadField(actor, 0x1A8, health) && health == player.addr_tempPtr1 &&
               PlayerRead(actor, 0x278, &flags, sizeof(flags)) &&
               flags.active == 1 && flags.deleted == 0;
    }

    static bool ReadMultiplayerPlayer(uintptr_t actor, int playerId, PlayerInfo &out)
    {
        out.isValid = false;
        ClearPlayerIdentity(out);
        PlayerIdentityBlock identity;
        PlayerLifeFlags flags;
        uintptr_t health = 0;
        uint32_t deployment = 0;
        float storedHP = 0.0f, position[3];
        if (!PlayerRead(actor, 0x94, &identity, sizeof(identity)) ||
            identity.playerId != playerId ||
            !PlayerRead(actor, 0x278, &flags, sizeof(flags)) ||
            flags.active != 1 || flags.deleted ||
            !PlayerReadField(actor, 0x738, deployment) ||
            !PlayerReadField(actor, 0x1A8, health) ||
            !PlayerReadField(health, 0x28, storedHP) || !isfinite(storedHP) ||
            !ReadPlayerWorldPosition(actor, position))
            return false;
        out.playerId = playerId;
        out.entityId = identity.entityId;
        out.actualHP = storedHP - 34.0f;
        out.deploymentState = deployment;
        out.X = position[0];
        out.Y = position[1];
        out.Z = position[2];
        out.HP = storedHP; // Encoded collection contract is unchanged.
        out.Team = identity.team;
        out.distance = 0.0f;
        out.addr_playerCompPtr = actor;
        out.addr_tempPtr1 = health;
        out.addr_HP = health + 0x28;
        out.addr_PosX = out.addr_PosY = out.addr_PosZ = 0;
        out.playerIndex = playerId;
        out.hasHeadBone = false;
        out.headX = out.headY = out.headZ = 0.0f;
        out.boneCount = 0;
        out.isValid = true;
        // Verification occurs after bone/metadata capture and again before publication.
        return true;
    }

    static bool ReadCampaignTeam(uintptr_t actor, uint32_t &team)
    {
        uintptr_t overrideComponent = 0x00;
        // Current campaign actors have no +B0 team override. Unknown overrides
        // are skipped; do not invoke an unverified virtual getter on a render thread.
        if (!PlayerReadField(actor, 0xB0, overrideComponent) || overrideComponent ||
            !PlayerReadField(actor, 0xA0, team))
            return false;
        team &= 0x7FFFFFFFU;
        return team != 0x00 && team != 64U && team != 128U;
    }

    static bool ReadCampaignNPC(uintptr_t actor, PlayerInfo &out, int index,
                                float *healthScales)
    {
        uint8_t active = 0x00, deleted = 0x00;
        uintptr_t health = 0x00, component = 0x00, owner = 0x00;
        uintptr_t table = 0x00, getter = 0x00;
        uint32_t id = 0x00, team = 0x00;
        float storedHP = 0.0f, nominalHP = 0.0f, position[3];
        BYTE code[6];
        static const BYTE actorType[] = {0xB8, 0xAE, 0xE1, 0x45, 0x2A, 0xC3};
        if (!PlayerReadField(actor, 0x278, active) || active != 1 ||
            !PlayerReadField(actor, 0x279, deleted) || deleted ||
            !PlayerReadField(actor, 0x98, id) ||
            !PlayerReadField(actor, 0x1D8, component) ||
            !PlayerReadField(component, 0x08, owner) || owner != actor ||
            !PlayerReadField(component, 0x00, table) ||
            !PlayerReadField(table, 0x50, getter) ||
            !PlayerRead(getter, 0x00, code, sizeof(code)) ||
            memcmp(code, actorType, sizeof(code)) != 0x00 ||
            !PlayerReadField(actor, 0x1A8, health) ||
            !PlayerReadField(health, 0x28, storedHP) ||
            !isfinite(storedHP) || storedHP <= 34.0f ||
            !ReadCampaignTeam(actor, team) || !ReadPlayerWorldPosition(actor, position))
            return false;
        const float actualHP = storedHP - 34.0f;
        // Health init RVA0x5878B0 stores configured/scaled health at +2C.
        // +30 is a historical high-water value and is not the nominal health scale.
        if (!PlayerReadField(health, 0x2C, nominalHP) ||
            !isfinite(nominalHP) || nominalHP <= 0.0f)
            nominalHP = actualHP;
        if (healthScales)
            healthScales[index] = fmaxf(actualHP, nominalHP);

        uintptr_t componentAfter = 0x00, healthAfter = 0x00;
        uint32_t idAfter = 0x00;
        if (!PlayerReadField(actor, 0x98, idAfter) || idAfter != id ||
            !PlayerReadField(actor, 0x1D8, componentAfter) || componentAfter != component ||
            !PlayerReadField(actor, 0x1A8, healthAfter) || healthAfter != health ||
            !PlayerReadField(actor, 0x278, active) || active != 1 ||
            !PlayerReadField(actor, 0x279, deleted) || deleted)
            return false;
        ClearPlayerIdentity(out);
        out.entityId = id;
        out.actualHP = actualHP;
        out.X = position[0];
        out.Y = position[1];
        out.Z = position[2];
        out.HP = storedHP; // Public collection contract: raw HP; ESP alone decodes for display.
        out.Team = team;
        out.distance = 0.0f;
        out.isValid = true;
        out.addr_playerCompPtr = actor;
        out.addr_tempPtr1 = health;
        out.addr_PosX = 0x00;
        out.addr_PosY = 0x00;
        out.addr_PosZ = 0x00;
        out.addr_HP = health + 0x28;
        out.hasHeadBone = false;
        out.headX = out.headY = out.headZ = 0.0f;
        out.boneCount = 0x00;
        out.playerIndex = index;
        sprintf_s(out.displayName, sizeof(out.displayName), "NPC #%u", id);
        return true;
    }

    static void CollectCampaignTargetBones(PlayerInfo &player)
    {
        const int capacity = static_cast<int>(sizeof(player.bones) / sizeof(player.bones[0]));
        player.boneCount = CollectPlayerBones(player.addr_playerCompPtr, player.bones,
                                              capacity);
        for (int i = 0x00; i < player.boneCount; ++i)
            if (strcmp(player.bones[i].boneName, "Bip01_Head") == 0x00)
                return;
        // Some campaign models have a real animation head but no head hit-center
        // slot. Reuse that real joint; never turn the root marker into an aim bone.
        SkeletonSnapshot skeleton;
        if (player.boneCount >= capacity ||
            !CollectPlayerSkeleton(player.addr_playerCompPtr, &skeleton) ||
            !IsSkeletonJointValid(skeleton, SKEL_HEAD) ||
            strcmp(skeleton.names[SKEL_HEAD], "Bip01_Head") != 0x00)
            return;
        const SkeletonJoint &head = skeleton.hasHeadHitCenter ? skeleton.headHitCenter : skeleton.joints[SKEL_HEAD];
        if (!isfinite(head.x) || !isfinite(head.y) || !isfinite(head.z) ||
            fabsf(head.x) >= 50000.0f || fabsf(head.y) >= 50000.0f ||
            fabsf(head.z) >= 50000.0f)
            return;
        BoneInfo &bone = player.bones[player.boneCount++];
        bone.x = head.x;
        bone.y = head.y;
        bone.z = head.z;
        bone.curX = head.x;
        bone.curY = head.y;
        bone.curZ = head.z;
        bone.nodeAddress = 0x00;
        bone.collisionObject = 0x00;
        bone.pointerChainCount = 0x00;
        bone.pointerChainStr[0] = '\0';
        bone.ownerPlayerAddr = player.addr_playerCompPtr;
        bone.boneId = BONE_HEAD;
        strcpy_s(bone.boneName, sizeof(bone.boneName), "Bip01_Head");
        bone.isOnScreen = WorldToScreen(bone.x, bone.y, bone.z,
                                        bone.screenX, bone.screenY);
    }

    // Multiplayer zombies (ZombieArena/ZombieObjective). IDA RVA0x816EA0 spawns each
    // zombie from the Level actor pool, writes network id +94 in [2974, 3683] and
    // inserts it into the manager's std::map<actor*, actor*> at +B108 {head, size}
    // (node 0x30: left +0, parent +8, right +10, isNil +19, key +20, value +28).
    // Multiplayer_ResolvePlayerActor (RVA0x800730) resolves the same id range there.
    static constexpr uintptr_t kZombieTreeOffset = 0xB108;
    static constexpr int32_t kZombieIdFirst = 2974;
    static constexpr int32_t kZombieIdLast = 3683;
    static constexpr uintptr_t kZombieTreeLimit = 0x400;

    struct ZombieWalkStats
    {
        uintptr_t treeSize = 0x00;
        int accepted = 0x00;
        int rejected = 0x00;
        bool torn = false;
    };

    static bool ReadMultiplayerZombie(uintptr_t actor, int index, unsigned needs,
                                      PlayerInfo &out, float &healthScale)
    {
        out.isValid = false;
        PlayerIdentityBlock identity;
        PlayerLifeFlags flags;
        uintptr_t health = 0x00;
        float storedHP = 0.0f, nominalHP = 0.0f, position[3];
        if (!PlayerRead(actor, 0x94, &identity, sizeof(identity)) ||
            identity.playerId < kZombieIdFirst || identity.playerId > kZombieIdLast ||
            !PlayerRead(actor, 0x278, &flags, sizeof(flags)) ||
            flags.active != 1 || flags.deleted ||
            !PlayerReadField(actor, 0x1A8, health) ||
            !PlayerReadField(health, 0x28, storedHP) || !isfinite(storedHP) ||
            storedHP <= 34.0f || !ReadPlayerWorldPosition(actor, position))
            return false;
        const float actualHP = storedHP - 34.0f;
        if (!PlayerReadField(health, 0x2C, nominalHP) ||
            !isfinite(nominalHP) || nominalHP <= 0.0f)
            nominalHP = actualHP;
        ClearPlayerIdentity(out);
        // Zombies are hostile whatever their +A0 team value is.
        out.nativeHostileOverride = true;
        out.playerId = identity.playerId;
        out.entityId = identity.entityId;
        out.actualHP = actualHP;
        out.X = position[0];
        out.Y = position[1];
        out.Z = position[2];
        out.HP = storedHP; // Encoded collection contract, same as players.
        // Raw +A0 like ordinary players: ESP's identity recheck compares it unmasked.
        out.Team = identity.team;
        out.distance = 0.0f;
        out.addr_playerCompPtr = actor;
        out.addr_tempPtr1 = health;
        out.addr_HP = health + 0x28;
        out.addr_PosX = out.addr_PosY = out.addr_PosZ = 0x00;
        out.playerIndex = index;
        out.hasHeadBone = false;
        out.headX = out.headY = out.headZ = 0.0f;
        out.boneCount = 0x00;
        sprintf_s(out.displayName, sizeof(out.displayName), "Zombie #%d", identity.playerId);
        if (needs & PlayerNeedBones)
            CollectCampaignTargetBones(out);
        PlayerIdentityBlock identityAfter;
        PlayerLifeFlags flagsAfter;
        uintptr_t healthAfter = 0x00;
        if (!PlayerRead(actor, 0x94, &identityAfter, sizeof(identityAfter)) ||
            memcmp(&identityAfter, &identity, sizeof(identity)) != 0x00 ||
            !PlayerRead(actor, 0x278, &flagsAfter, sizeof(flagsAfter)) ||
            flagsAfter.active != 1 || flagsAfter.deleted ||
            !PlayerReadField(actor, 0x1A8, healthAfter) || healthAfter != health)
            return false;
        healthScale = fmaxf(actualHP, nominalHP);
        out.isValid = true;
        return true;
    }

    // Appends live zombies after out[0..count). A torn/changed tree drops every
    // appended entry and returns the original count. No pointers kept across frames.
    static int AppendMultiplayerZombies(uintptr_t manager, PlayerInfo *out, int count,
                                        int capacity, uintptr_t localActor,
                                        float *healthScales, unsigned needs,
                                        ZombieWalkStats &stats)
    {
        stats = {};
        const int originalCount = count;
        const auto discard = [&]()
        {
            for (int i = originalCount; i < count; ++i)
                out[i].isValid = false;
            stats.accepted = 0x00;
            stats.torn = true;
            return originalCount;
        };
        uintptr_t head = 0x00, size = 0x00, root = 0x00;
        uint8_t nil = 0x00;
        if (!PlayerReadField(manager, kZombieTreeOffset, head) || !PlayerAddress(head) ||
            !PlayerReadField(manager, kZombieTreeOffset + 0x08, size) ||
            size > kZombieTreeLimit || !PlayerReadField(head, 0x08, root) ||
            !PlayerReadField(head, 0x19, nil) || nil != 1)
            return discard();
        stats.treeSize = size;
        if (size == 0x00)
            return originalCount;

        uintptr_t stack[kCampaignTreeDepth], node = root, previousKey = 0x00;
        uintptr_t walked = 0x00;
        int depth = 0x00;
        while (node != head || depth != 0x00)
        {
            while (node != head)
            {
                if (depth >= kCampaignTreeDepth ||
                    !PlayerReadField(node, 0x19, nil) || nil != 0x00)
                    return discard();
                stack[depth++] = node;
                if (!PlayerReadField(node, 0x00, node))
                    return discard();
            }
            node = stack[--depth];
            uintptr_t key = 0x00, actor = 0x00;
            if (++walked > size || !PlayerReadField(node, 0x20, key) ||
                !PlayerReadField(node, 0x28, actor) || key != actor ||
                !PlayerAddress(actor) || key <= previousKey)
                return discard();
            previousKey = key;
            if (actor != localActor && count < capacity)
            {
                float scale = 0.0f;
                if (ReadMultiplayerZombie(actor, count, needs, out[count], scale))
                {
                    if (healthScales)
                        healthScales[count] = scale;
                    ++count;
                    ++stats.accepted;
                } else
                    ++stats.rejected;
            }
            if (!PlayerReadField(node, 0x10, node))
                return discard();
        }

        uintptr_t headAfter = 0x00, sizeAfter = 0x00, rootAfter = 0x00;
        if (walked != size ||
            !PlayerReadField(manager, kZombieTreeOffset, headAfter) || headAfter != head ||
            !PlayerReadField(manager, kZombieTreeOffset + 0x08, sizeAfter) || sizeAfter != size ||
            !PlayerReadField(head, 0x08, rootAfter) || rootAfter != root)
            return discard();
        return count;
    }

    static volatile LONG64 s_zombieLogTick = 0;

    // ZOMBIE diagnostics every 5 s while a zombie tree is non-empty or unreadable.
    static void LogZombieWalk(const ZombieWalkStats &stats, int players)
    {
        if (!stats.treeSize && !stats.torn)
            return;
        const LONG64 now = static_cast<LONG64>(GetTickCount64());
        const LONG64 last = InterlockedCompareExchange64(&s_zombieLogTick, 0, 0);
        if (now - last < 5000 ||
            InterlockedCompareExchange64(&s_zombieLogTick, now, last) != last)
            return;
        char line[128];
        sprintf_s(line, sizeof(line), "tree=%llu accepted=%d rejected=%d torn=%d players=%d",
                  static_cast<unsigned long long>(stats.treeSize), stats.accepted,
                  stats.rejected, stats.torn ? 1 : 0, players);
        DllLogger::Log("PLAYERS:ZOMBIE", line);
    }

    static int GetCampaignPlayers(PlayerInfo *out, int capacity,
                                  PlayerQueryContext &context, float *healthScales)
    {
        if (!out || capacity <= 0x00 || capacity > 128 ||
            g_CampaignBaseOffset == 0x00 || !CAMPAIGN_BASE[0])
            return 0x00;
        const uintptr_t worldSlot = Memory::ResolveAddress(LOCAL_PLAYER_BASE);
        const uintptr_t controllerSlot = Memory::ResolveAddress(CAMPAIGN_BASE);
        uintptr_t world = 0x00, weaponManager = 0x00, localActor = 0x00;
        uintptr_t controller = 0x00, head = 0x00, root = 0x00, size = 0x00;
        uint32_t team = 0x00;
        float origin[3];
        if (!Memory::SafeReadPtr(worldSlot, world) ||
            !PlayerReadField(world, 0x308, weaponManager) ||
            !PlayerReadField(weaponManager, 0x90, localActor) ||
            !ReadCampaignTeam(localActor, team) ||
            !ReadPlayerWorldPosition(localActor, origin) ||
            !Memory::SafeReadPtr(controllerSlot, controller) ||
            !PlayerReadField(controller, 0x08, head) || !PlayerAddress(head) ||
            !PlayerReadField(controller, 0x10, size) || size > kCampaignTreeLimit ||
            !PlayerReadField(head, 0x08, root))
            return 0x00;
        uint8_t nil = 0x00;
        if (!PlayerReadField(head, 0x19, nil) || nil != 1)
            return 0x00;

        uintptr_t stack[kCampaignTreeDepth], node = root, previousKey = 0x00;
        uintptr_t walked = 0x00;
        int depth = 0x00, count = 0x00;
        while (node != head || depth != 0x00)
        {
            while (node != head)
            {
                if (depth >= kCampaignTreeDepth ||
                    !PlayerReadField(node, 0x19, nil) || nil != 0x00)
                    return 0x00;
                stack[depth++] = node;
                if (!PlayerReadField(node, 0x00, node))
                    return 0x00;
            }
            node = stack[--depth];
            uintptr_t key = 0x00, actor = 0x00;
            if (++walked > size || !PlayerReadField(node, 0x20, key) ||
                !PlayerReadField(node, 0x28, actor) || key != actor ||
                !PlayerAddress(actor) || key <= previousKey)
                return 0x00;
            previousKey = key;
            if (actor != localActor && count < capacity &&
                ReadCampaignNPC(actor, out[count], count, healthScales))
                ++count;
            if (!PlayerReadField(node, 0x10, node))
                return 0x00;
        }

        uintptr_t controllerAfter = 0x00, headAfter = 0x00, sizeAfter = 0x00;
        uintptr_t rootAfter = 0x00, worldAfter = 0x00, localAfter = 0x00;
        uintptr_t weaponsAfter = 0x00;
        bool stillCampaign = false;
        // No retained node paths/heap pointers across frames. Discard a torn tree.
        if (walked != size || !ReadPlayerMode(stillCampaign) || !stillCampaign ||
            !Memory::SafeReadPtr(controllerSlot, controllerAfter) ||
            controllerAfter != controller ||
            !PlayerReadField(controller, 0x08, headAfter) || headAfter != head ||
            !PlayerReadField(controller, 0x10, sizeAfter) || sizeAfter != size ||
            !PlayerReadField(head, 0x08, rootAfter) || rootAfter != root ||
            !Memory::SafeReadPtr(worldSlot, worldAfter) || worldAfter != world ||
            !PlayerReadField(world, 0x308, weaponsAfter) || weaponsAfter != weaponManager ||
            !PlayerReadField(weaponsAfter, 0x90, localAfter) || localAfter != localActor)
            return 0x00;
        context.campaign = true;
        context.localActor = localActor;
        context.localTeam = team;
        memcpy(context.localPosition, origin, sizeof(origin));
        for (int i = 0x00; i < count; ++i)
            CollectCampaignTargetBones(out[i]);
        // Pose collection can span a transition too. Recheck the tree and owner.
        if (!ReadPlayerMode(stillCampaign) || !stillCampaign ||
            !Memory::SafeReadPtr(controllerSlot, controllerAfter) ||
            controllerAfter != controller ||
            !PlayerReadField(controller, 0x08, headAfter) || headAfter != head ||
            !PlayerReadField(controller, 0x10, sizeAfter) || sizeAfter != size ||
            !PlayerReadField(head, 0x08, rootAfter) || rootAfter != root ||
            !Memory::SafeReadPtr(worldSlot, worldAfter) || worldAfter != world ||
            !PlayerReadField(world, 0x308, weaponsAfter) || weaponsAfter != weaponManager ||
            !PlayerReadField(weaponsAfter, 0x90, localAfter) || localAfter != localActor)
            return 0x00;
        return count;
    }

    // Read-only counterpart of the native target-kind/+50/+54 exception. Do not
    // invoke host virtual functions from Present. IDA MpPlayer::virtual18 is
    // `mov al,1; ret`; accept only verified constant-true getter implementations.
    static bool ReadSilentNativeOverride(uintptr_t actor)
    {
        uint8_t flags[8] = {};
        uint32_t mode = 0;
        uintptr_t table = 0, getter = 0;
        BYTE code[6] = {};
        if (!PlayerRead(actor, 0x50, flags, sizeof(flags))) return false;
        memcpy(&mode, flags + 4, sizeof(mode));
        if (!flags[0] || mode != 1 ||
            !PlayerReadField(actor, 0, table) ||
            !PlayerReadField(table, 0x18, getter) ||
            !PlayerRead(getter, 0, code, sizeof(code)))
            return false;
        static constexpr BYTE returnTrue8[] = {0xB0, 0x01, 0xC3};
        static constexpr BYTE returnTrue32[] = {0xB8, 0x01, 0, 0, 0, 0xC3};
        return memcmp(code, returnTrue8, sizeof(returnTrue8)) == 0 ||
               memcmp(code, returnTrue32, sizeof(returnTrue32)) == 0;
    }

    static bool ReadSilentSpecialPlayer(uintptr_t actor, PlayerInfo &out, int index)
    {
        out.isValid = false;
        PlayerLifeFlags flags{};
        uintptr_t health = 0, teamOverride = 0;
        uint32_t id = 0, team = 0;
        float hp = 0, position[3]{};
        if (!ReadSilentNativeOverride(actor) ||
            !PlayerRead(actor, 0x278, &flags, sizeof(flags)) ||
            flags.active != 1 || flags.deleted ||
            !PlayerReadField(actor, 0x98, id) ||
            !PlayerReadField(actor, 0xB0, teamOverride) || teamOverride ||
            !PlayerReadField(actor, 0xA0, team) ||
            !PlayerReadField(actor, 0x1A8, health) ||
            !PlayerReadField(health, 0x28, hp) || !isfinite(hp) || hp <= 34.0f ||
            !ReadPlayerWorldPosition(actor, position))
            return false;
        // No +1D8 AI-component requirement and no 0..70 network-ID restriction:
        // the captured Mr. Peachy is an MpPlayer with no AI component at +1D8.
        ClearPlayerIdentity(out);
        out.entityId = id;
        out.HP = hp;
        out.actualHP = hp - 34.0f;
        out.Team = team & 0x7FFFFFFFU;
        out.nativeHostileOverride = true;
        out.X = position[0];
        out.Y = position[1];
        out.Z = position[2];
        out.addr_playerCompPtr = actor;
        out.addr_tempPtr1 = health;
        out.addr_HP = health + 0x28;
        out.addr_PosX = out.addr_PosY = out.addr_PosZ = 0;
        out.distance = 0;
        out.playerIndex = index;
        out.hasHeadBone = false;
        out.headX = out.headY = out.headZ = 0;
        out.boneCount = 0;
        sprintf_s(out.displayName, sizeof(out.displayName), "Native target #%u", id);
        CollectCampaignTargetBones(out); // Real pose/hit bones only, no fabricated aim point.
        uintptr_t healthAfter = 0;
        uint32_t idAfter = 0, teamAfter = 0;
        PlayerLifeFlags after{};
        if (!ReadSilentNativeOverride(actor) ||
            !PlayerRead(actor, 0x278, &after, sizeof(after)) ||
            after.active != 1 || after.deleted ||
            !PlayerReadField(actor, 0x98, idAfter) || idAfter != id ||
            !PlayerReadField(actor, 0xA0, teamAfter) || teamAfter != team ||
            !PlayerReadField(actor, 0x1A8, healthAfter) || healthAfter != health)
            return false;
        out.isValid = true;
        return true;
    }

    static bool ReadSilentLocalContext(PlayerQueryContext &c, uintptr_t &world,
                                       uintptr_t &weapons)
    {
        uintptr_t teamOverride = 0;
        if (!ReadPlayerMode(c.campaign) ||
            !Memory::SafeReadPtr(Memory::ResolveAddress(LOCAL_PLAYER_BASE), world) ||
            !PlayerReadField(world, 0x308, weapons) ||
            !PlayerReadField(weapons, 0x90, c.localActor) || !c.localActor ||
            !PlayerReadField(c.localActor, 0xB0, teamOverride) || teamOverride ||
            !PlayerReadField(c.localActor, 0xA0, c.localTeam) ||
            !ReadPlayerWorldPosition(c.localActor, c.localPosition))
            return false;
        c.localTeam &= 0x7FFFFFFFU;
        return true;
    }

    static int AppendSilentSpecialPlayers(PlayerInfo *out, int count, int capacity,
                                          const PlayerQueryContext &context)
    {
        const int originalCount = count;
        bool originalFlags[128]{};
        for (int i = 0; i < count; ++i) originalFlags[i] = out[i].nativeHostileOverride;
        const auto discard = [&]()
        {
            for (int i = 0; i < originalCount; ++i) out[i].nativeHostileOverride = originalFlags[i];
            for (int i = originalCount; i < count; ++i) out[i].isValid = false;
            return originalCount;
        };
        uintptr_t manager = 0, zonesBegin = 0, zonesEnd = 0;
        const uintptr_t slot = Memory::ResolveAddress(MULTI_PLAYER_BASE);
        // IDA ZoneManager+30/+38 contains all loaded zones. Native activation and
        // removal consume each zone's ACTIVE actor vector +278/+280, not +338.
        if (!Memory::SafeReadPtr(slot, manager) ||
            !PlayerReadField(manager, 0x30, zonesBegin) ||
            !PlayerReadField(manager, 0x38, zonesEnd) || zonesEnd < zonesBegin ||
            (zonesEnd - zonesBegin) % sizeof(uintptr_t) ||
            (zonesEnd - zonesBegin) / sizeof(uintptr_t) > 128)
            return originalCount;
        const size_t zoneCount = (zonesEnd - zonesBegin) / sizeof(uintptr_t);
        uintptr_t zones[128]{}, actors[4096]{};
        if (zoneCount && !PlayerRead(zonesBegin, 0, zones, zoneCount * sizeof(uintptr_t))) return originalCount;
        size_t visited = 0;
        for (size_t zi = 0; zi < zoneCount; ++zi)
        {
            uintptr_t begin = 0, end = 0;
            if (!PlayerReadField(zones[zi], 0x278, begin) ||
                !PlayerReadField(zones[zi], 0x280, end) || end < begin ||
                (end - begin) % sizeof(uintptr_t) ||
                (end - begin) / sizeof(uintptr_t) > 4096)
                return discard();
            const size_t n = (end - begin) / sizeof(uintptr_t);
            if (visited + n > 8192) return discard();
            visited += n;
            if (n && !PlayerRead(begin, 0, actors, n * sizeof(uintptr_t))) return discard();
            for (size_t ai = 0; ai < n; ++ai)
            {
                const uintptr_t actor = actors[ai];
                if (actor == context.localActor || !ReadSilentNativeOverride(actor)) continue;
                int existing = -1;
                for (int i = 0; i < count; ++i)
                    if (out[i].addr_playerCompPtr == actor)
                    {
                        existing = i;
                        break;
                    }
                if (existing >= 0) out[existing].nativeHostileOverride = true;
                else if (count < capacity && ReadSilentSpecialPlayer(actor, out[count], count)) ++count;
                uintptr_t slotAfter = 0;
                if (!PlayerReadField(begin, ai * sizeof(uintptr_t), slotAfter) || slotAfter != actor)
                    return discard();
            }
            uintptr_t beginAfter = 0, endAfter = 0;
            if (!PlayerReadField(zones[zi], 0x278, beginAfter) || beginAfter != begin ||
                !PlayerReadField(zones[zi], 0x280, endAfter) || endAfter != end)
                return discard();
        }
        uintptr_t managerAfter = 0, beginAfter = 0, endAfter = 0, zonesAfter[128]{};
        if (!Memory::SafeReadPtr(slot, managerAfter) || managerAfter != manager ||
            !PlayerReadField(manager, 0x30, beginAfter) || beginAfter != zonesBegin ||
            !PlayerReadField(manager, 0x38, endAfter) || endAfter != zonesEnd ||
            (zoneCount && (!PlayerRead(zonesBegin, 0, zonesAfter, zoneCount * sizeof(uintptr_t)) ||
                           memcmp(zones, zonesAfter, zoneCount * sizeof(uintptr_t)) != 0)))
            return discard();
        return count;
    }
} // namespace


uint64_t BeginPlayerReadBatch()
{
    const DWORD thread = GetCurrentThreadId();
    uint64_t result = 0;
    AcquireSRWLockExclusive(&s_PlayerBatchLock);
    if (!s_PlayerBatchActive || s_PlayerBatchOwner == thread)
    {
        // A new driver always advances the epoch, even after skipped SEH unwinding.
        if (++s_PlayerBatchEpoch == 0)
        {
            for (int i = 0; i < kMultiplayerPlayerLimit; ++i)
                s_PlayerCoreCache[i].epoch = 0;
            s_PlayerBatchEpoch = 1;
        }
        s_PlayerBatchActive = true;
        s_PlayerBatchOwner = thread;
        result = s_PlayerBatchEpoch;
    }
    ReleaseSRWLockExclusive(&s_PlayerBatchLock);
    return result;
}

void EndPlayerReadBatch(uint64_t batch)
{
    AcquireSRWLockExclusive(&s_PlayerBatchLock);
    if (batch && s_PlayerBatchActive && s_PlayerBatchOwner == GetCurrentThreadId() &&
        s_PlayerBatchEpoch == batch)
    {
        s_PlayerBatchActive = false;
        s_PlayerBatchOwner = 0;
    }
    ReleaseSRWLockExclusive(&s_PlayerBatchLock);
}

int GetPlayers(PlayerInfo *out, const int maxCount, unsigned needs)
{
    ClearMultiplayerCache();
    if (!out || maxCount <= 0x00 || maxCount > 128)
        return 0x00;
    MultiplayerArraySnapshot snapshot;
    if (!ReadMultiplayerArray(snapshot))
    {
        InvalidatePlayerBatch();
        return 0x00;
    }
    needs &= PlayerNeedAll;
    MultiplayerRosterSnapshot roster;
    bool rosterAttempted = false;
    int count = 0x00;
    for (int playerId = 0x00; playerId < snapshot.count && count < maxCount;
         ++playerId)
    {
        const uintptr_t actor = snapshot.actors[playerId];
        if (!PlayerAddress(actor))
            continue;
        PlayerInfo &player = out[count];
        unsigned metadata = 0;
        bool reused = RestorePlayerCore(snapshot, playerId, player, metadata);
        if (reused && !MultiplayerPlayerUnchanged(player))
        {
            InvalidatePlayerBatch();
            reused = false;
            metadata = 0;
        }
        if (!reused && !ReadMultiplayerPlayer(actor, playerId, player))
            continue;
        if (needs & PlayerNeedNickname)
        {
            if (!rosterAttempted)
            {
                BuildMultiplayerRoster(snapshot.manager, roster);
                rosterAttempted = true;
            }
            player.connectionKnown = player.connected = player.nicknameKnown = false;
            player.nickname[0] = '\0';
            ReadMultiplayerNickname(roster, playerId, player);
            metadata |= PlayerNeedNickname;
        }
        if ((needs & PlayerNeedDogTag) && !(metadata & PlayerNeedDogTag))
        {
            ReadMultiplayerDogTag(actor, player);
            metadata |= PlayerNeedDogTag;
        }
        if (player.nicknameKnown && player.nickname[0])
            strcpy_s(player.displayName, sizeof(player.displayName), player.nickname);
        else
            sprintf_s(player.displayName, sizeof(player.displayName), "Player #%d", playerId);
        if (needs & PlayerNeedBones)
            player.boneCount = CollectPlayerBones(actor, player.bones,
                                                  static_cast<int>(sizeof(player.bones) / sizeof(player.bones[0])));
        if (!MultiplayerPlayerUnchanged(player))
        {
            player.isValid = false;
            InvalidatePlayerBatch();
            continue;
        }
        StorePlayerCore(snapshot, playerId, player, metadata);
        ++count;
    }
    bool unchanged = MultiplayerArrayUnchanged(snapshot);
    for (int i = 0x00; i < count && unchanged; ++i)
        unchanged = MultiplayerPlayerUnchanged(out[i]) &&
                    (!(needs & PlayerNeedNickname) ||
                     MultiplayerRosterEntryUnchanged(snapshot.manager, roster, out[i].playerId));
    // Reject a vector/identity transition, including one during bone collection.
    if (!unchanged || !MultiplayerArrayUnchanged(snapshot))
    {
        InvalidatePlayerBatch();
        for (int i = 0x00; i < count; ++i)
            out[i].isValid = false;
        return 0x00;
    }
    // Publish only after revalidation; count must never exceed the legacy buffer.
    const int cacheCapacity = static_cast<int>(
        sizeof(g_allPlayerActiveAddrs) / sizeof(g_allPlayerActiveAddrs[0]));
    const int cached = count < cacheCapacity ? count : cacheCapacity;
    for (int i = 0x00; i < cached; ++i)
    {
        g_allPlayerActiveAddrs[i] = out[i].addr_playerCompPtr;
        g_allPlayerActiveTeams[i] = out[i].Team;
    }
    g_allPlayerActiveCount = cached;
    return count;
}

bool IsFeaturePlayerAlive(const PlayerInfo &player)
{
    if (!player.isValid || !isfinite(player.HP) || player.HP <= 34.0f)
        return false;
    PlayerLifeFlags flags;
    uintptr_t health = 0;
    float storedHP = 0.0f;
    return PlayerRead(player.addr_playerCompPtr, 0x278, &flags, sizeof(flags)) &&
           flags.active == 1 && flags.deleted == 0 &&
           PlayerReadField(player.addr_playerCompPtr, 0x1A8, health) &&
           PlayerReadField(health, 0x28, storedHP) &&
           isfinite(storedHP) && storedHP > 34.0f;
}

int GetFeaturePlayers(PlayerInfo *out, int maxCount, PlayerQueryContext &context,
                      float *healthScales, unsigned needs)
{
    context = {};
    ClearMultiplayerCache();
    if (!out || maxCount <= 0x00 || maxCount > 128)
        return 0x00;
    PlayerQueryContext pending = {};
    if (!ReadPlayerMode(pending.campaign))
        return 0x00;
    int count = 0x00;
    if (pending.campaign)
    {
        // Do not publish NPCs into the legacy 32-entry multiplayer address cache.
        count = GetCampaignPlayers(out, maxCount, pending, healthScales);
    } else
    {
        MultiplayerArraySnapshot snapshot;
        int32_t localId = -1, actorId = -1;
        if (!ReadMultiplayerArray(snapshot) ||
            !PlayerReadField(snapshot.manager, 0x15C8, localId) ||
            localId < 0x00 || localId >= snapshot.count)
            return 0x00;
        pending.localActor = snapshot.actors[localId];
        if (!PlayerReadField(pending.localActor, 0x94, actorId) || actorId != localId ||
            !PlayerReadField(pending.localActor, 0xA0, pending.localTeam) ||
            !ReadPlayerWorldPosition(pending.localActor, pending.localPosition))
            return 0x00;
        count = GetPlayers(out, maxCount, needs);
        int32_t localIdAfter = -1, actorIdAfter = -1;
        if (!MultiplayerArrayUnchanged(snapshot) ||
            !PlayerReadField(snapshot.manager, 0x15C8, localIdAfter) ||
            localIdAfter != localId ||
            !PlayerReadField(pending.localActor, 0x94, actorIdAfter) ||
            actorIdAfter != localId)
        {
            ClearMultiplayerCache();
            InvalidatePlayerBatch();
            for (int i = 0x00; i < count; ++i)
                out[i].isValid = false;
            return 0x00;
        }
        if (healthScales)
            for (int i = 0x00; i < count; ++i)
                healthScales[i] = 100.0f;
        // Zombies are appended after the players and never enter the legacy
        // g_allPlayerActive* cache (GetPlayers published that already).
        const int players = count;
        ZombieWalkStats zombies;
        count = AppendMultiplayerZombies(snapshot.manager, out, count, maxCount,
                                         pending.localActor, healthScales, needs, zombies);
        LogZombieWalk(zombies, players);
        if (count > players && !MultiplayerArrayUnchanged(snapshot))
        {
            ClearMultiplayerCache();
            InvalidatePlayerBatch();
            for (int i = 0x00; i < count; ++i)
                out[i].isValid = false;
            return 0x00;
        }
    }
    if (count <= 0x00)
        return 0x00;
    context = pending;
    return count;
}

int GetSilentTargetPlayers(PlayerInfo *out, int maxCount, PlayerQueryContext &context,
                           unsigned needs)
{
    if (!out || maxCount <= 0 || maxCount > 128)
    {
        context = {};
        return 0;
    }
    int count = GetFeaturePlayers(out, maxCount, context, nullptr, needs);
    PlayerQueryContext before{};
    uintptr_t world = 0, weapons = 0;
    if (!ReadSilentLocalContext(before, world, weapons)) return count;
    if (count && (context.localActor != before.localActor || context.campaign != before.campaign))
    {
        context = {};
        return 0;
    }
    // An empty campaign AI tree is NOT an empty scene: Mr. Peachy has no +1D8 AI component.
    count = AppendSilentSpecialPlayers(out, count, maxCount, before);
    PlayerQueryContext after{};
    uintptr_t worldAfter = 0, weaponsAfter = 0;
    if (!ReadSilentLocalContext(after, worldAfter, weaponsAfter) ||
        worldAfter != world || weaponsAfter != weapons ||
        after.localActor != before.localActor || after.localTeam != before.localTeam ||
        after.campaign != before.campaign)
    {
        for (int i = 0; i < count; ++i) out[i].isValid = false;
        context = {};
        return 0;
    }
    context = after;
    return count;
}

bool ReadGameObjectPosition(uintptr_t object, float *position)
{
    return position && ReadPlayerWorldPosition(object, position);
}
