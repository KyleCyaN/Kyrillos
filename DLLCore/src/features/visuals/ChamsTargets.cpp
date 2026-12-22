#include "ChamsTargets.h"
#include "features/common/Players.h"
#include "features/common/Bones.h"
#include "features/common/WorldObjects.h"
#include "memory.h"
#include "features.h"

namespace VisualHookSupport
{
    uintptr_t Entry(uintptr_t site);

    bool Prepare(void *&handle, uintptr_t entry, const BYTE *expected, SIZE_T span, void *callback);

    bool Enable(void *handle);

    bool Disable(void *handle);

    uintptr_t Native(void *handle);
}

namespace
{
    using ChamsTargets::Target;
    using ChamsTargets::Segment;
    using ChamsTargets::Ghost;

    constexpr unsigned kPlayers = 128, kDead = 128, kObjects = 128, kHistories = 32;
    constexpr unsigned kSamples = 64, kSampleSegments = 48, kShots = 16, kShotQueue = 32;
    constexpr uint32_t kTypeSkinned = 0x73656164u, kTypeMesh = 0x6D656164u, kTypeMeshLod = 0x4D656164u;

    struct Dead
    {
        UINT_PTR actor;
        ULONGLONG since;
        bool seen;
    };

    struct Sample
    {
        ULONGLONG tick;
        int stamp; // network time of the captured pose: clock - interpolation delay (ms)
        float scale;
        unsigned count;
        Segment segments[kSampleSegments];
    };

    struct History
    {
        UINT_PTR actor;
        ULONGLONG lastSeen;
        unsigned head, count;
        int delay; // actor+0x830 interpolation delay at the newest sample (ms)
        int oldest; // network time of the oldest snapshot still held in actor+0x460
        Sample samples[kSamples];
    };

    struct ShotGhost
    {
        UINT_PTR owner;
        ULONGLONG tick;
        float scale;
        unsigned count;
        Segment segments[kSampleSegments];
    };

    struct ShotRequest
    {
        UINT_PTR owner;
        ULONGLONG tick;
    };

    // Published list (render threads read under g_targetsLock).
    SRWLOCK g_targetsLock = SRWLOCK_INIT;
    Target g_targets[ChamsTargets::kCapacity] = {};
    unsigned g_count = 0;
    ULONGLONG g_tick = 0;

    // Feature-thread-only state.
    PlayerInfo *g_players = nullptr;
    SkeletonSnapshot *g_skeleton = nullptr;
    Dead g_dead[kDead] = {};
    Target g_objectCache[kObjects] = {};
    unsigned g_objectCount = 0;
    ULONGLONG g_objectTick = 0;
    int g_historyNet = 0; // network clock of the last history step
    bool g_haveNet = false;
    WorldObjects::Object g_worldObjects[kObjects] = {};

    // Ghost data (written by the feature thread, read by the render thread).
    SRWLOCK g_historyLock = SRWLOCK_INIT;
    History *g_histories = nullptr;
    ShotGhost g_shots[kShots] = {};
    unsigned g_shotHead = 0;

    // Shot requests (written by the game thread inside the hook).
    SRWLOCK g_shotLock = SRWLOCK_INIT;
    ShotRequest g_shotQueue[kShotQueue] = {};
    unsigned g_shotQueueCount = 0;
    void *g_shotHook = nullptr;
    volatile LONG64 g_localActor = 0;

    constexpr unsigned kStatCount = 14;
    volatile LONG g_stats[kStatCount] = {}; // Same order as ChamsTargets::Stats.
    enum StatIndex
    {
        StEnemies, StAllies, StLocals, StRagdolls, StDrops, StProjectiles,
        StHistories, StShotGhosts, StShotCalls, StRemoteShots, StShotHook,
        StNetClock, StDelayAvg, StDelayMax
    };

    bool MaterialWanted(const ChamsConfig::Material &m)
    {
        return m.enabled != 0 && m.color[3] > 0;
    }

    bool SlotWanted(const ChamsConfig::Settings &s, int slot)
    {
        const auto &v = s.slots[slot];
        return v.enabled != 0 && (MaterialWanted(v.base) || MaterialWanted(v.overlay));
    }

    Dead *FindDead(UINT_PTR actor, ULONGLONG now)
    {
        Dead *free = nullptr;
        for (auto &d: g_dead)
        {
            if (d.actor == actor)
            {
                d.seen = true;
                return &d;
            }
            if (!d.actor && !free) free = &d;
        }
        if (!free) return nullptr;
        free->actor = actor;
        free->since = now;
        free->seen = true;
        return free;
    }

    bool IsUnder(uintptr_t node, const uintptr_t *roots, unsigned rootCount)
    {
        for (unsigned depth = 0; node && depth < 32; ++depth)
        {
            for (unsigned i = 0; i < rootCount; ++i) if (roots[i] == node) return true;
            uintptr_t parent = 0;
            if (!Memory::SafeReadPtr(node + 0x118, parent) || parent == node) break;
            node = parent;
        }
        return false;
    }

    void RefreshObjects(const ChamsConfig::Settings &s)
    {
        const unsigned want =
                (SlotWanted(s, ChamsConfig::SlotDroppedWeapon) ? WorldObjects::WantPickups : 0u) |
                (SlotWanted(s, ChamsConfig::SlotProjectile)
                     ? (WorldObjects::WantGrenades | WorldObjects::WantProjectiles)
                     : 0u);
        if (!want)
        {
            g_objectCount = 0;
            InterlockedExchange(&g_stats[StDrops], 0);
            InterlockedExchange(&g_stats[StProjectiles], 0);
            return;
        }
        uintptr_t playerRoots[ChamsTargets::kCapacity] = {};
        unsigned playerRootCount = 0;
        AcquireSRWLockShared(&g_targetsLock);
        for (unsigned i = 0; i < g_count; ++i)
            if (g_targets[i].kind <= ChamsTargets::KindRagdoll && g_targets[i].kind != ChamsTargets::KindLocalBody)
                playerRoots[playerRootCount++] = g_targets[i].root;
        ReleaseSRWLockShared(&g_targetsLock);

        const unsigned n = WorldObjects::Collect(want, g_worldObjects, kObjects);
        unsigned used = 0;
        LONG dropCount = 0, projectileCount = 0;
        for (unsigned i = 0; i < n && used < kObjects; ++i)
        {
            const auto &o = g_worldObjects[i];
            const int kind = o.kind == WorldObjects::KindWeaponPickup
                                 ? ChamsTargets::KindDroppedWeapon
                                 : ChamsTargets::KindProjectile;
            // A held weapon hangs under its owner's model: not a drop.
            if (kind == ChamsTargets::KindDroppedWeapon && IsUnder(o.root, playerRoots, playerRootCount)) continue;
            g_objectCache[used++] = {o.object, o.root, -1.0f, 1.0f, 1.0f, kind};
            if (kind == ChamsTargets::KindDroppedWeapon) ++dropCount;
            else ++projectileCount;
        }
        g_objectCount = used;
        InterlockedExchange(&g_stats[StDrops], dropCount);
        InterlockedExchange(&g_stats[StProjectiles], projectileCount);
    }

    void RefreshPlayers(const ChamsConfig::Settings &s, ULONGLONG now)
    {
        if (!g_players)
            g_players = static_cast<PlayerInfo *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                            sizeof(PlayerInfo) * kPlayers));
        if (!g_players) return;
        float scales[kPlayers] = {};
        PlayerQueryContext context = {};
        const int count = GetFeaturePlayers(g_players, kPlayers, context, scales, 0);
        InterlockedExchange64(&g_localActor, static_cast<LONG64>(context.localActor));
        const bool wantRagdoll = SlotWanted(s, ChamsConfig::SlotRagdoll);
        Target pending[ChamsTargets::kCapacity] = {};
        unsigned used = 0;
        LONG enemies = 0, allies = 0, ragdolls = 0;
        for (auto &d: g_dead) d.seen = false;
        for (int i = 0; i < count && used < ChamsTargets::kCapacity; ++i)
        {
            const auto &p = g_players[i];
            uintptr_t root = 0;
            if (!p.isValid || !p.addr_playerCompPtr ||
                !Memory::SafeReadPtr(p.addr_playerCompPtr + 0xB8, root) || !root)
                continue;
            // The local player is never coloured by Chams.
            if (p.addr_playerCompPtr == context.localActor) continue;
            const float dx = p.X - context.localPosition[0], dy = p.Y - context.localPosition[1],
                        dz = p.Z - context.localPosition[2];
            const float distance2 = dx * dx + dy * dy + dz * dz;
            if (!IsFeaturePlayerAlive(p))
            {
                if (!wantRagdoll) continue;
                const Dead *d = FindDead(p.addr_playerCompPtr, now);
                if (!d) continue;
                float fade = 1.0f;
                if (s.ragdollFadeMs > 0)
                {
                    const ULONGLONG age = now - d->since;
                    fade = age >= static_cast<ULONGLONG>(s.ragdollFadeMs)
                               ? 0.0f
                               : 1.0f - static_cast<float>(age) / static_cast<float>(s.ragdollFadeMs);
                }
                if (fade <= 0.0f) continue;
                pending[used++] = {p.addr_playerCompPtr, root, distance2, 0.0f, fade, ChamsTargets::KindRagdoll};
                ++ragdolls;
                continue;
            }
            float health = scales[i] > 0 ? p.actualHP / scales[i] : 1.0f;
            if (!(health >= 0.0f && health <= 1.0f)) health = health < 0.0f ? 0.0f : 1.0f;
            const bool ally = p.Team == context.localTeam && !p.nativeHostileOverride;
            pending[used++] = {
                p.addr_playerCompPtr, root, distance2, health, 1.0f,
                ally ? ChamsTargets::KindAlly : ChamsTargets::KindEnemy
            };
            if (ally) ++allies;
            else ++enemies;
        }
        for (auto &d: g_dead) if (d.actor && !d.seen) d = {};
        for (unsigned i = 0; i < g_objectCount && used < ChamsTargets::kCapacity; ++i)
            pending[used++] = g_objectCache[i];
        AcquireSRWLockExclusive(&g_targetsLock);
        for (unsigned i = 0; i < used; ++i) g_targets[i] = pending[i];
        g_count = used;
        g_tick = now;
        ReleaseSRWLockExclusive(&g_targetsLock);
        InterlockedExchange(&g_stats[StEnemies], enemies);
        InterlockedExchange(&g_stats[StAllies], allies);
        InterlockedExchange(&g_stats[StLocals], 0);
        InterlockedExchange(&g_stats[StRagdolls], ragdolls);
    }

    unsigned CopyEnemyActors(UINT_PTR *out, unsigned capacity)
    {
        unsigned n = 0;
        AcquireSRWLockShared(&g_targetsLock);
        if (GetTickCount64() - g_tick <= 300)
            for (unsigned i = 0; i < g_count && n < capacity; ++i)
                if (g_targets[i].kind == ChamsTargets::KindEnemy) out[n++] = g_targets[i].actor;
        ReleaseSRWLockShared(&g_targetsLock);
        return n;
    }

    // IDA Multiplayer_ResolveInterpolatedMovementState: manager (GAME_SESSION) +0x1F34 is the
    // synchronised network clock in ms; a remote actor's model shows its movement history at
    // clock - actor+0x830. The game sets actor+0x830 = min(500, (ping + 50) / 2 + 130).
    constexpr uintptr_t kManagerNetClock = 0x1F34, kActorInterpDelay = 0x830;
    constexpr uintptr_t kActorSnapshotsBegin = 0x460, kActorSnapshotsEnd = 0x468;
    constexpr uintptr_t kSnapshotStride = 56, kSnapshotTime = 40;
    constexpr uintptr_t kMaxSnapshots = 1024;

    bool ReadNetClock(int &clock)
    {
        uintptr_t manager = 0;
        uint32_t value = 0;
        if (!Memory::SafeReadPtr(Memory::ResolveAddress(GAME_SESSION), manager) || !manager ||
            !Memory::SafeReadInt(manager + kManagerNetClock, value) || !value)
            return false;
        clock = static_cast<int>(value);
        return true;
    }

    // Interpolation delay (1..1000 ms) and oldest received snapshot time of one remote actor.
    bool ReadNetState(uintptr_t actor, int &delay, int &oldest)
    {
        uint32_t value = 0, time = 0;
        uintptr_t begin = 0, end = 0;
        if (!Memory::SafeReadInt(actor + kActorInterpDelay, value) || value < 1 || value > 1000 ||
            !Memory::SafeReadPtr(actor + kActorSnapshotsBegin, begin) ||
            !Memory::SafeReadPtr(actor + kActorSnapshotsEnd, end) || !begin || end <= begin ||
            (end - begin) % kSnapshotStride || (end - begin) / kSnapshotStride > kMaxSnapshots ||
            !Memory::SafeReadInt(begin + kSnapshotTime, time))
            return false;
        delay = static_cast<int>(value);
        oldest = static_cast<int>(time);
        return true;
    }

    // Capsule skeleton: one segment per valid joint -> valid parent link.
    bool Capture(uintptr_t actor, Segment *segments, unsigned &count, float &scale)
    {
        count = 0;
        scale = 0.8f;
        if (!g_skeleton)
            g_skeleton = static_cast<SkeletonSnapshot *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                                   sizeof(SkeletonSnapshot)));
        if (!g_skeleton || !CollectPlayerSkeleton(actor, g_skeleton)) return false;
        const SkeletonSnapshot &k = *g_skeleton;
        for (int i = 0; i < k.jointCount && i < SKELETON_JOINT_CAPACITY && count < kSampleSegments; ++i)
        {
            const int parent = k.parents[i];
            if (!IsSkeletonJointValid(k, i) || !IsSkeletonJointValid(k, parent)) continue;
            const SkeletonJoint &a = k.joints[parent], &b = k.joints[i];
            const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
            const float length2 = dx * dx + dy * dy + dz * dz;
            if (!(length2 > 1e-6f && length2 < 9.0f)) continue;
            segments[count++] = {{a.x, a.y, a.z}, {b.x, b.y, b.z}};
        }
        if (IsSkeletonJointValid(k, SKEL_HEAD) && IsSkeletonJointValid(k, SKEL_PELVIS))
        {
            const SkeletonJoint &h = k.joints[SKEL_HEAD], &p = k.joints[SKEL_PELVIS];
            const float dx = h.x - p.x, dy = h.y - p.y, dz = h.z - p.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > 0.04f && d2 < 9.0f)
            {
                // Newton square root; avoids CRT math in this translation unit.
                float r = d2 > 1.0f ? d2 : 1.0f;
                for (unsigned it = 0; it < 12; ++it) r = 0.5f * (r + d2 / r);
                scale = r;
            }
        }
        return count > 0;
    }

    void ClearHistories()
    {
        AcquireSRWLockExclusive(&g_historyLock);
        if (g_histories)
            for (unsigned i = 0; i < kHistories; ++i)
            {
                g_histories[i].actor = 0;
                g_histories[i].count = 0;
                g_histories[i].head = 0;
            }
        ReleaseSRWLockExclusive(&g_historyLock);
        InterlockedExchange(&g_stats[StHistories], 0);
    }

    void UpdateHistory(const ChamsConfig::Settings &s, ULONGLONG now)
    {
        if (!SlotWanted(s, ChamsConfig::SlotBacktrack))
        {
            if (InterlockedCompareExchange(&g_stats[StHistories], 0, 0)) ClearHistories();
            g_haveNet = false;
            return;
        }
        int clock = 0;
        if (!ReadNetClock(clock))
        {
            // No network clock (menu, offline, loading): no backtrack ghost at all.
            InterlockedExchange(&g_stats[StNetClock], 0);
            if (InterlockedCompareExchange(&g_stats[StHistories], 0, 0)) ClearHistories();
            g_haveNet = false;
            return;
        }
        InterlockedExchange(&g_stats[StNetClock], 1);
        if (g_haveNet)
        {
            const int elapsed = clock - g_historyNet;
            if (elapsed < 0 || elapsed > 5000)
                ClearHistories(); // clock restarted (new match / resync): old stamps are meaningless
            else if (elapsed < s.backtrackStepMs)
                return;
        }
        g_haveNet = true;
        g_historyNet = clock;
        if (!g_histories)
        {
            auto *block = static_cast<History *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                           sizeof(History) * kHistories));
            if (!block) return;
            AcquireSRWLockExclusive(&g_historyLock);
            g_histories = block;
            ReleaseSRWLockExclusive(&g_historyLock);
        }
        UINT_PTR actors[kHistories] = {};
        const unsigned actorCount = CopyEnemyActors(actors, kHistories);
        Sample sample = {};
        LONGLONG delaySum = 0;
        LONG delayCount = 0, delayMax = 0;
        for (unsigned a = 0; a < actorCount; ++a)
        {
            int delay = 0, snapshotOldest = 0;
            if (!ReadNetState(actors[a], delay, snapshotOldest)) continue;
            delaySum += delay;
            ++delayCount;
            if (delay > delayMax) delayMax = delay;
            if (!Capture(actors[a], sample.segments, sample.count, sample.scale)) continue;
            sample.tick = now;
            sample.stamp = clock - delay;
            AcquireSRWLockExclusive(&g_historyLock);
            History *slot = nullptr, *free = nullptr, *oldest = nullptr;
            for (unsigned i = 0; i < kHistories; ++i)
            {
                History &h = g_histories[i];
                if (h.actor == actors[a])
                {
                    slot = &h;
                    break;
                }
                if (!h.actor && !free) free = &h;
                if (h.actor && (!oldest || h.lastSeen < oldest->lastSeen)) oldest = &h;
            }
            if (!slot)
            {
                slot = free ? free : oldest;
                slot->actor = actors[a];
                slot->head = 0;
                slot->count = 0;
            }
            const unsigned last = (slot->head + kSamples - 1) % kSamples;
            if (!slot->count || slot->samples[last].stamp != sample.stamp)
            {
                slot->samples[slot->head] = sample;
                slot->head = (slot->head + 1) % kSamples;
                if (slot->count < kSamples) ++slot->count;
            }
            slot->delay = delay;
            slot->oldest = snapshotOldest;
            slot->lastSeen = now;
            ReleaseSRWLockExclusive(&g_historyLock);
        }
        InterlockedExchange(&g_stats[StDelayAvg], delayCount ? static_cast<LONG>(delaySum / delayCount) : 0);
        InterlockedExchange(&g_stats[StDelayMax], delayMax);
        LONG live = 0;
        AcquireSRWLockExclusive(&g_historyLock);
        for (unsigned i = 0; i < kHistories; ++i)
        {
            History &h = g_histories[i];
            if (h.actor && now - h.lastSeen > 1000)
            {
                h.actor = 0;
                h.count = 0;
                h.head = 0;
            }
            if (h.actor) ++live;
        }
        ReleaseSRWLockExclusive(&g_historyLock);
        InterlockedExchange(&g_stats[StHistories], live);
    }

    void ConsumeShots(const ChamsConfig::Settings &s, ULONGLONG now)
    {
        ShotRequest requests[kShotQueue] = {};
        unsigned requestCount = 0;
        AcquireSRWLockExclusive(&g_shotLock);
        for (unsigned i = 0; i < g_shotQueueCount; ++i) requests[i] = g_shotQueue[i];
        requestCount = g_shotQueueCount;
        g_shotQueueCount = 0;
        ReleaseSRWLockExclusive(&g_shotLock);
        if (!SlotWanted(s, ChamsConfig::SlotOnShot) || !requestCount) return;
        UINT_PTR enemies[ChamsTargets::kCapacity] = {};
        const unsigned enemyCount = CopyEnemyActors(enemies, ChamsTargets::kCapacity);
        Segment segments[kSampleSegments] = {};
        for (unsigned r = 0; r < requestCount; ++r)
        {
            bool enemy = false;
            for (unsigned i = 0; i < enemyCount; ++i) if (enemies[i] == requests[r].owner) enemy = true;
            if (!enemy) continue;
            bool recent = false;
            AcquireSRWLockShared(&g_historyLock);
            for (const auto &shot: g_shots)
                if (shot.count && shot.owner == requests[r].owner && now - shot.tick < 60) recent = true;
            ReleaseSRWLockShared(&g_historyLock);
            if (recent) continue;
            unsigned count = 0;
            float scale = 0.8f;
            if (!Capture(requests[r].owner, segments, count, scale)) continue;
            AcquireSRWLockExclusive(&g_historyLock);
            ShotGhost &shot = g_shots[g_shotHead];
            shot.owner = requests[r].owner;
            shot.tick = now;
            shot.scale = scale;
            shot.count = count;
            for (unsigned i = 0; i < count; ++i) shot.segments[i] = segments[i];
            g_shotHead = (g_shotHead + 1) % kShots;
            ReleaseSRWLockExclusive(&g_historyLock);
            InterlockedIncrement(&g_stats[StShotGhosts]);
        }
    }

    char __fastcall FireShot(void *weapon, unsigned char variant)
    {
        const DWORD error = GetLastError();
        InterlockedIncrement(&g_stats[StShotCalls]);
        uintptr_t owner = 0;
        // IDA Weapon_FireShot: weapon+0x648 is the firing actor.
        if (weapon && Memory::SafeReadPtr(reinterpret_cast<uintptr_t>(weapon) + 0x648, owner) && owner &&
            owner != static_cast<uintptr_t>(InterlockedCompareExchange64(&g_localActor, 0, 0)))
        {
            InterlockedIncrement(&g_stats[StRemoteShots]);
            AcquireSRWLockExclusive(&g_shotLock);
            if (g_shotQueueCount < kShotQueue) g_shotQueue[g_shotQueueCount++] = {owner, GetTickCount64()};
            ReleaseSRWLockExclusive(&g_shotLock);
        }
        SetLastError(error);
        using Fn = char(__fastcall *)(void *, unsigned char);
        return reinterpret_cast<Fn>(VisualHookSupport::Native(g_shotHook))(weapon, variant);
    }

    // IDA Weapon_FireShot @0x7ff6101600e0 entry (40 bytes, unique in .text).
    constexpr BYTE kFireShotPattern[] = {
        0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
        0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xA8, 0xD8, 0xFE, 0xFF, 0xFF, 0x48, 0x81, 0xEC,
        0x30, 0x02, 0x00, 0x00, 0x0F, 0x29, 0x70, 0xB8, 0x0F, 0x29, 0x78, 0xA8
    };
    constexpr char kFireShotMask[] = "****************************************";
    static_assert(sizeof(kFireShotPattern) == sizeof(kFireShotMask) - 1, "FireShot AOB/mask mismatch");
} // namespace

void ChamsTargets::Refresh(const ChamsConfig::Settings &settings)
{
    const ULONGLONG now = GetTickCount64();
    const bool wantObjects = SlotWanted(settings, ChamsConfig::SlotDroppedWeapon) ||
                             SlotWanted(settings, ChamsConfig::SlotProjectile);
    if (!wantObjects)
    {
        g_objectCount = 0;
        InterlockedExchange(&g_stats[StDrops], 0);
        InterlockedExchange(&g_stats[StProjectiles], 0);
    } else if (now - g_objectTick >= 100)
    {
        RefreshObjects(settings);
        g_objectTick = now;
    }
    if (now - g_tick >= 100) RefreshPlayers(settings, now);
    UpdateHistory(settings, now);
    ConsumeShots(settings, now);
}

bool ChamsTargets::Identify(UINT_PTR node, Target &out)
{
    bool found = false;
    AcquireSRWLockShared(&g_targetsLock);
    __try
    {
        const bool fresh = GetTickCount64() - g_tick <= 300;
        for (unsigned depth = 0; node && depth < 64; ++depth)
        {
            if (fresh)
                for (unsigned i = 0; i < g_count; ++i)
                {
                    if (g_targets[i].root != node) continue;
                    uintptr_t current = 0;
                    if (Memory::SafeReadPtr(g_targets[i].actor + 0xB8, current) && current == node)
                    {
                        out = g_targets[i];
                        found = true;
                        __leave;
                    }
                }
            uintptr_t parent = 0;
            if (!Memory::SafeReadPtr(node + 0x118, parent) || parent == node) break;
            node = parent;
        }
    } __finally
    {
        ReleaseSRWLockShared(&g_targetsLock);
    }
    return found;
}

unsigned ChamsTargets::Copy(Target *out, unsigned capacity)
{
    unsigned n = 0;
    AcquireSRWLockShared(&g_targetsLock);
    if (GetTickCount64() - g_tick <= 300)
        for (unsigned i = 0; i < g_count && n < capacity; ++i) out[n++] = g_targets[i];
    ReleaseSRWLockShared(&g_targetsLock);
    return n;
}

int ChamsTargets::MeshClass(UINT_PTR node)
{
    uintptr_t table = 0, function = 0;
    if (!node || !Memory::SafeReadPtr(node, table) || !Memory::SafeReadPtr(table + 0x1A8, function) || !function)
        return -1;
    uint32_t type = 0;
    __try
    {
        type = reinterpret_cast<uint32_t(__fastcall *)(uintptr_t)>(function)(node);
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1;
    }
    if (type == kTypeSkinned) return 1;
    if (type == kTypeMesh || type == kTypeMeshLod) return 0;
    return -1;
}

unsigned ChamsTargets::CopyGhosts(const ChamsConfig::Settings &settings, Ghost *ghosts, unsigned ghostCapacity,
                                  Segment *segments, unsigned segmentCapacity, unsigned &segmentCount)
{
    unsigned count = 0;
    segmentCount = 0;
    const ULONGLONG now = GetTickCount64();
    const float thickness = settings.ghostThickness / 100.0f * 0.12f;
    const auto emit = [&](int slot, float alpha, float scale, const Segment *source, unsigned n)
    {
        if (!n || count >= ghostCapacity || segmentCount + n > segmentCapacity) return;
        for (unsigned i = 0; i < n; ++i) segments[segmentCount + i] = source[i];
        ghosts[count++] = {slot, alpha, scale * thickness, segmentCount, n};
        segmentCount += n;
    };
    AcquireSRWLockShared(&g_historyLock);
    int clock = 0;
    if (g_histories && SlotWanted(settings, ChamsConfig::SlotBacktrack) && ReadNetClock(clock))
    {
        const int step = settings.backtrackStepMs;
        for (unsigned h = 0; h < kHistories; ++h)
        {
            const History &history = g_histories[h];
            if (!history.actor || !history.count || history.delay <= 0) continue;
            // The model on screen shows this player at clock - delay. The backtrack window is the
            // player's own interpolation delay before that, clipped to the snapshots the game holds.
            const int shown = clock - history.delay;
            int start = shown - history.delay;
            if (start < history.oldest) start = history.oldest;
            const int newest = shown - step / 2;
            if (newest <= start) continue;
            int best = -1, bestError = 0x7FFFFFFF;
            for (unsigned k = 0; k < history.count; ++k)
            {
                const unsigned index = (history.head + kSamples - 1 - k) % kSamples; // newest first
                const Sample &sample = history.samples[index];
                if (sample.stamp > newest || sample.stamp < start) continue;
                if (settings.backtrackTrail)
                {
                    float age = static_cast<float>(shown - sample.stamp) / static_cast<float>(history.delay);
                    if (age > 1.0f) age = 1.0f;
                    emit(ChamsConfig::SlotBacktrack, 1.0f - 0.75f * age, sample.scale, sample.segments,
                         sample.count);
                } else
                {
                    const int error = sample.stamp - start;
                    if (error < bestError)
                    {
                        bestError = error;
                        best = static_cast<int>(index);
                    }
                }
            }
            if (!settings.backtrackTrail && best >= 0)
            {
                const Sample &sample = history.samples[best];
                emit(ChamsConfig::SlotBacktrack, 1.0f, sample.scale, sample.segments, sample.count);
            }
        }
    }
    if (SlotWanted(settings, ChamsConfig::SlotOnShot))
        for (const auto &shot: g_shots)
        {
            if (!shot.count) continue;
            const ULONGLONG age = now - shot.tick;
            if (age >= static_cast<ULONGLONG>(settings.onShotMs)) continue;
            emit(ChamsConfig::SlotOnShot, 1.0f - static_cast<float>(age) / static_cast<float>(settings.onShotMs),
                 shot.scale, shot.segments, shot.count);
        }
    ReleaseSRWLockShared(&g_historyLock);
    return count;
}

bool ChamsTargets::PrepareShotHook()
{
    if (g_shotHook) return true;
    const uintptr_t site = Memory::FindUniquePattern(GAME_MODULE, kFireShotPattern, kFireShotMask);
    if (!site || VisualHookSupport::Entry(site) != site)
    {
        SetLastError(ERROR_NOT_FOUND);
        return false;
    }
    constexpr BYTE prologue[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18};
    return VisualHookSupport::Prepare(g_shotHook, site, prologue, sizeof(prologue),
                                      reinterpret_cast<void *>(FireShot));
}

bool ChamsTargets::EnableShotHook()
{
    if (!g_shotHook) return false;
    const bool ok = VisualHookSupport::Enable(g_shotHook);
    InterlockedExchange(&g_stats[StShotHook], ok ? 1 : 0);
    return ok;
}

bool ChamsTargets::DisableShotHook()
{
    if (!g_shotHook) return true;
    const bool ok = VisualHookSupport::Disable(g_shotHook);
    if (ok) InterlockedExchange(&g_stats[StShotHook], 0);
    return ok;
}

void ChamsTargets::Clear()
{
    AcquireSRWLockExclusive(&g_targetsLock);
    g_count = 0;
    g_tick = 0;
    ReleaseSRWLockExclusive(&g_targetsLock);
    AcquireSRWLockExclusive(&g_historyLock);
    if (g_histories)
    {
        HeapFree(GetProcessHeap(), 0, g_histories);
        g_histories = nullptr;
    }
    for (auto &shot: g_shots) shot.count = 0;
    g_shotHead = 0;
    ReleaseSRWLockExclusive(&g_historyLock);
    AcquireSRWLockExclusive(&g_shotLock);
    g_shotQueueCount = 0;
    ReleaseSRWLockExclusive(&g_shotLock);
    for (auto &d: g_dead) d = {};
    g_objectCount = 0;
    g_objectTick = 0;
    g_historyNet = 0;
    g_haveNet = false;
    if (g_players)
    {
        HeapFree(GetProcessHeap(), 0, g_players);
        g_players = nullptr;
    }
    if (g_skeleton)
    {
        HeapFree(GetProcessHeap(), 0, g_skeleton);
        g_skeleton = nullptr;
    }
    InterlockedExchange64(&g_localActor, 0);
    for (unsigned i = 0; i < kStatCount; ++i)
        if (i != StShotHook) InterlockedExchange(&g_stats[i], 0);
}

void ChamsTargets::ReadStats(Stats &out)
{
    out.enemies = InterlockedCompareExchange(&g_stats[StEnemies], 0, 0);
    out.allies = InterlockedCompareExchange(&g_stats[StAllies], 0, 0);
    out.locals = InterlockedCompareExchange(&g_stats[StLocals], 0, 0);
    out.ragdolls = InterlockedCompareExchange(&g_stats[StRagdolls], 0, 0);
    out.drops = InterlockedCompareExchange(&g_stats[StDrops], 0, 0);
    out.projectiles = InterlockedCompareExchange(&g_stats[StProjectiles], 0, 0);
    out.histories = InterlockedCompareExchange(&g_stats[StHistories], 0, 0);
    out.shotGhosts = InterlockedCompareExchange(&g_stats[StShotGhosts], 0, 0);
    out.shotCalls = InterlockedExchange(&g_stats[StShotCalls], 0);
    out.remoteShots = InterlockedExchange(&g_stats[StRemoteShots], 0);
    out.shotHook = InterlockedCompareExchange(&g_stats[StShotHook], 0, 0);
    out.netClock = InterlockedCompareExchange(&g_stats[StNetClock], 0, 0);
    out.delayAvg = InterlockedCompareExchange(&g_stats[StDelayAvg], 0, 0);
    out.delayMax = InterlockedCompareExchange(&g_stats[StDelayMax], 0, 0);
}
