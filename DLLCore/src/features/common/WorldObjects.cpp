#include "WorldObjects.h"
#include "Players.h"
#include "features.h"
#include "memory.h"

namespace
{
    constexpr uint32_t kHashPowerUp = 0xBA1A0DE1u; // CPowerUpComponent
    constexpr uint32_t kHashGrenade = 0x50871627u; // CGrenadeComponent
    constexpr uint32_t kHashProjectile = 0x00ADA7CEu; // CProjectileComponent

    constexpr uintptr_t kLevelPoolsBegin = 0x08, kLevelPoolsEnd = 0x10;
    constexpr uintptr_t kPoolDefinition = 0x04, kPoolActiveHead = 0x10, kPoolActiveSize = 0x18;
    constexpr uintptr_t kPoolFreeHead = 0x20, kPoolFreeSize = 0x28;
    constexpr uintptr_t kObjectRoot = 0xB8, kObjectComponentsBegin = 0x160, kObjectComponentsEnd = 0x168;
    constexpr uintptr_t kObjectActive = 0x278;
    constexpr uintptr_t kPowerUpWeaponId = 0x60;
    constexpr uintptr_t kArmoryWeaponsBegin = 0xD8, kArmoryWeaponsEnd = 0xE0;
    constexpr uintptr_t kWeaponStride = 296, kWeaponNameId = 48;
    // IDA: MultiplayerManager (GAME_SESSION) +0xB210 = std::map<int, PickupEntry *> of network weapon
    // drops (inserted by sub_7FF610750C60, erased by sub_7FF610750D20). Tree node: left +0x00,
    // parent +0x08, right +0x10, isnil byte +0x19, key +0x20, value +0x28 (PickupEntry *, whose
    // +0x00 is the GameObject). Drops are malloc'ed GameObjects (sub_7FF6104F45E0), not pooled
    // actors, so the pool walk never sees them.
    constexpr uintptr_t kManagerPickupMap = 0xB210;
    constexpr uintptr_t kNodeLeft = 0x00, kNodeParent = 0x08, kNodeRight = 0x10, kNodeIsNil = 0x19, kNodeValue = 0x28;
    constexpr unsigned kMaxMapNodes = 512;

    constexpr unsigned kMaxPools = 512, kMaxComponents = 64, kMaxActivePerPool = 256, kMaxWeapons = 2048;
    constexpr ULONGLONG kNameLifetimeMs = 10000;
    constexpr ULONGLONG kRecheckMs = 5000;

    struct PoolInfo
    {
        uintptr_t pool;
        int definition;
        int kind; // Kind, 0 = none of ours, -1 = not classified yet (no actor to look at)
        unsigned componentIndex; // KindWeaponPickup: index of CPowerUpComponent in the component vector
        uintptr_t componentTable; // KindWeaponPickup: its vtable
    };

    struct NameEntry
    {
        ULONGLONG tick;
        bool valid;
        char text[64];
    };

    SRWLOCK g_lock = SRWLOCK_INIT; // guards everything below
    PoolInfo g_pools[kMaxPools] = {};
    unsigned g_poolCount = 0;
    uintptr_t g_poolVector[kMaxPools] = {}; // last pool vector read from the Level
    unsigned g_poolVectorCount = 0;
    uintptr_t g_level = 0; // Level the pool vector was read from
    NameEntry g_names[kMaxWeapons] = {};
    uintptr_t g_armoryGlobal = 0, g_localeGlobal = 0;
    ULONGLONG g_globalsTick = 0;
    ULONGLONG g_recheckTick = 0; // last re-classification of pools that matched none of our kinds
    volatile LONG g_statPools = 0, g_statPickupPools = 0, g_statPendingPools = 0;
    volatile LONG g_statPickups = 0, g_statRejected = 0;

    template<class T>
    bool Read(uintptr_t address, T &out)
    {
        return address && Memory::ReadMemoryBlock(address, &out, sizeof(T)) == sizeof(T);
    }

    bool ActiveFlag(uintptr_t object)
    {
        uint8_t active = 0;
        return Read(object + kObjectActive, active) && active == 1;
    }

    // Type hash of a component: its vtable+0x50 function must be "mov eax, imm32; ret".
    bool ComponentHash(uintptr_t component, uintptr_t &table, uint32_t &hash)
    {
        uintptr_t function = 0;
        BYTE code[6] = {};
        if (!Read(component, table) || !table || !Read(table + 0x50, function) || !function ||
            Memory::ReadMemoryBlock(function, code, sizeof(code)) != sizeof(code) || code[0] != 0xB8 || code[5] != 0xC3)
            return false;
        hash = static_cast<uint32_t>(code[1]) | (static_cast<uint32_t>(code[2]) << 8) |
               (static_cast<uint32_t>(code[3]) << 16) | (static_cast<uint32_t>(code[4]) << 24);
        return true;
    }

    // Component vector of an object (at most kMaxComponents entries).
    unsigned Components(uintptr_t object, uintptr_t (&out)[kMaxComponents])
    {
        uintptr_t begin = 0, end = 0;
        if (!Read(object + kObjectComponentsBegin, begin) || !Read(object + kObjectComponentsEnd, end) || end < begin ||
            (end - begin) % sizeof(uintptr_t) || (end - begin) / sizeof(uintptr_t) > kMaxComponents)
            return 0;
        const SIZE_T n = (end - begin) / sizeof(uintptr_t);
        if (!n || Memory::ReadMemoryBlock(begin, out, n * sizeof(uintptr_t)) != n * sizeof(uintptr_t)) return 0;
        return static_cast<unsigned>(n);
    }

    // First actor of a pool (in use first, else idle), 0 when the pool is empty.
    uintptr_t SampleActor(uintptr_t pool)
    {
        const uintptr_t heads[2] = {kPoolActiveHead, kPoolFreeHead};
        const uintptr_t sizes[2] = {kPoolActiveSize, kPoolFreeSize};
        for (unsigned i = 0; i < 2; ++i)
        {
            uintptr_t head = 0, node = 0, actor = 0;
            uint64_t size = 0;
            if (!Read(pool + heads[i], head) || !head || !Read(pool + sizes[i], size) || !size ||
                !Read(head, node) || !node || node == head || !Read(node + 0x10, actor) || !actor)
                continue;
            return actor;
        }
        return 0;
    }

    void Classify(PoolInfo &p)
    {
        p.kind = -1;
        p.componentIndex = 0;
        p.componentTable = 0;
        const uintptr_t actor = SampleActor(p.pool);
        if (!actor) return;
        uintptr_t components[kMaxComponents] = {};
        const unsigned n = Components(actor, components);
        // An idle pooled actor may not carry its components yet: stay unclassified and retry on
        // a later refresh instead of writing the pool off for the whole match.
        if (!n) return;
        bool readable = false;
        for (unsigned i = 0; i < n; ++i)
        {
            uintptr_t table = 0;
            uint32_t hash = 0;
            if (!components[i] || !ComponentHash(components[i], table, hash)) continue;
            readable = true;
            if (hash == kHashPowerUp)
            {
                p.kind = WorldObjects::KindWeaponPickup;
                p.componentIndex = i;
                p.componentTable = table;
                return;
            }
            if (hash == kHashGrenade)
            {
                p.kind = WorldObjects::KindGrenade;
                return;
            }
            if (hash == kHashProjectile)
            {
                p.kind = WorldObjects::KindProjectile;
                return;
            }
        }
        // Decided only when at least one component type could be read.
        if (readable) p.kind = 0;
    }

    // Re-reads the Level's pool vector. An unchanged vector keeps every classification and
    // only retries pools that were empty when last looked at.
    void RefreshPools()
    {
        static uintptr_t vector[kMaxPools];
        static PoolInfo next[kMaxPools];
        uintptr_t level = 0, begin = 0, end = 0;
        if (!Memory::SafeReadPtr(Memory::ResolveAddress(LOCAL_PLAYER_BASE), level) || !level ||
            !Read(level + kLevelPoolsBegin, begin) || !Read(level + kLevelPoolsEnd, end) || end < begin ||
            (end - begin) % sizeof(uintptr_t) || (end - begin) / sizeof(uintptr_t) > kMaxPools)
        {
            g_poolVectorCount = 0;
            g_poolCount = 0;
            return;
        }
        const unsigned n = static_cast<unsigned>((end - begin) / sizeof(uintptr_t));
        if (n && Memory::ReadMemoryBlock(begin, vector, n * sizeof(uintptr_t)) != n * sizeof(uintptr_t))
        {
            g_poolVectorCount = 0;
            g_poolCount = 0;
            return;
        }
        bool same = level == g_level && n == g_poolVectorCount;
        for (unsigned i = 0; same && i < n; ++i) same = vector[i] == g_poolVector[i];
        if (same)
        {
            const ULONGLONG now = GetTickCount64();
            const bool recheck = now - g_recheckTick >= kRecheckMs;
            if (recheck) g_recheckTick = now;
            // kind 0 is re-checked every kRecheckMs: it may have been decided from an idle actor.
            for (unsigned i = 0; i < g_poolCount; ++i)
                if (g_pools[i].kind < 0 || (recheck && g_pools[i].kind == 0)) Classify(g_pools[i]);
            return;
        }
        unsigned used = 0;
        for (unsigned i = 0; i < n; ++i)
        {
            const uintptr_t pool = vector[i];
            int definition = 0;
            if (!pool || !Read(pool + kPoolDefinition, definition)) continue;
            PoolInfo info = {pool, definition, -1, 0, 0};
            for (unsigned k = 0; level == g_level && k < g_poolCount; ++k)
                if (g_pools[k].pool == pool && g_pools[k].definition == definition)
                {
                    info = g_pools[k];
                    break;
                }
            if (info.kind < 0) Classify(info);
            next[used++] = info;
        }
        for (unsigned i = 0; i < used; ++i) g_pools[i] = next[i];
        g_poolCount = used;
        for (unsigned i = 0; i < n; ++i) g_poolVector[i] = vector[i];
        g_poolVectorCount = n;
        g_level = level;
    }

    bool WeaponIdValid(int weaponId)
    {
        return weaponId < 0 && weaponId != -1 && ((static_cast<uint32_t>(weaponId) >> 20) & 0x7FF) != 0x7FF;
    }

    // Weapon pickup's weapon id, read through the pool's cached component slot.
    bool PickupWeapon(const PoolInfo &p, uintptr_t actor, int &weaponId)
    {
        uintptr_t begin = 0, end = 0, component = 0, table = 0;
        if (!Read(actor + kObjectComponentsBegin, begin) || !Read(actor + kObjectComponentsEnd, end) || end < begin ||
            (end - begin) / sizeof(uintptr_t) <= p.componentIndex ||
            !Read(begin + p.componentIndex * sizeof(uintptr_t), component) || !component || !Read(component, table) ||
            table != p.componentTable || !Read(component + kPowerUpWeaponId, weaponId))
            return false;
        return WeaponIdValid(weaponId);
    }

    // Weapon id of an object's CPowerUpComponent, found by scanning its component vector.
    bool PowerUpWeapon(uintptr_t object, int &weaponId)
    {
        uintptr_t components[kMaxComponents] = {};
        const unsigned n = Components(object, components);
        for (unsigned i = 0; i < n; ++i)
        {
            uintptr_t table = 0;
            uint32_t hash = 0;
            if (!components[i] || !ComponentHash(components[i], table, hash) || hash != kHashPowerUp) continue;
            return Read(components[i] + kPowerUpWeaponId, weaponId) && WeaponIdValid(weaponId);
        }
        return false;
    }

    // Network weapon drops from the manager's pickup map, appended to out[count, capacity).
    // Objects already in out[0, count) (pooled pickups) are skipped. Returns the new count.
    unsigned CollectNetworkDrops(WorldObjects::Object *out, unsigned count, unsigned capacity, LONG &pickups,
                                 LONG &rejected)
    {
        uintptr_t manager = 0, head = 0, root = 0;
        if (!Memory::SafeReadPtr(Memory::ResolveAddress(GAME_SESSION), manager) || !manager ||
            !Read(manager + kManagerPickupMap, head) || !head || !Read(head + kNodeParent, root) || !root ||
            root == head)
            return count;
        static uintptr_t stack[kMaxMapNodes];
        unsigned top = 0, visited = 0;
        stack[top++] = root;
        while (top && visited < kMaxMapNodes && count < capacity)
        {
            const uintptr_t node = stack[--top];
            uint8_t nil = 1;
            if (!node || node == head || !Read(node + kNodeIsNil, nil) || nil) continue;
            ++visited;
            uintptr_t left = 0, right = 0;
            if (Read(node + kNodeRight, right) && right && right != head && top < kMaxMapNodes) stack[top++] = right;
            if (Read(node + kNodeLeft, left) && left && left != head && top < kMaxMapNodes) stack[top++] = left;
            uintptr_t entry = 0, object = 0, objectRoot = 0;
            if (!Read(node + kNodeValue, entry) || !entry || !Read(entry, object) || !object) continue;
            bool seen = false;
            for (unsigned k = 0; k < count && !seen; ++k) seen = out[k].object == object;
            if (seen) continue;
            int weaponId = 0;
            if (!Read(object + kObjectRoot, objectRoot) || !objectRoot || !PowerUpWeapon(object, weaponId))
            {
                ++rejected;
                continue;
            }
            out[count++] = {object, objectRoot, WorldObjects::KindWeaponPickup, weaponId};
            ++pickups;
        }
        return count;
    }

    bool ResolveGlobals()
    {
        if (g_armoryGlobal && g_localeGlobal) return true;
        const ULONGLONG now = GetTickCount64();
        if (g_globalsTick && now - g_globalsTick < 5000) return false;
        g_globalsTick = now;
        // Same AOBs as CorePropertiesModifier: armory database and localization table globals.
        static const BYTE armory[] = {0x48, 0x8B, 0x05, 0, 0, 0, 0, 0x48, 0x8B, 0xD9, 0x48, 0x63, 0xFA, 0x48, 0xC1, 0xE7, 0x07};
        static const BYTE locale[] = {
            0x48, 0x63, 0xC2, 0x48, 0x8D, 0x14, 0x80, 0x48, 0xC1, 0xE2, 0x04,
            0x48, 0x03, 0x91, 0x68, 0x03, 0, 0, 0x48, 0x8B, 0x0D, 0, 0, 0, 0, 0x8B, 0x52, 0x20
        };
        const uintptr_t pa = Memory::FindUniquePattern(GAME_MODULE, armory, "***????**********");
        const uintptr_t pl = Memory::FindUniquePattern(GAME_MODULE, locale, "*********************????***");
        int32_t ra = 0, rl = 0;
        if (!pa || !pl || !Read(pa + 3, ra) || !Read(pl + 21, rl)) return false;
        g_armoryGlobal = pa + 7 + ra;
        g_localeGlobal = pl + 25 + rl;
        return true;
    }

    // Localization string by id (same table walk as the game's lookup).
    bool Localized(uint32_t id, char *out, size_t size)
    {
        uintptr_t object = 0, root = 0, base = 0, begin = 0, end = 0;
        uint32_t offset = 0;
        if (!Read(g_localeGlobal, object) || !Read(object, root) || !Read(root, base) || !Read(root + 16, begin) ||
            !Read(root + 24, end) || end < begin || (end - begin) % 16 || id >= (end - begin) / 16 ||
            !Read(begin + 16ull * id, offset))
            return false;
        for (size_t i = 0; i + 1 < size; ++i)
        {
            if (!Read(base + offset + i, out[i])) return false;
            if (!out[i]) return i > 0;
        }
        out[size - 1] = 0;
        return true;
    }
} // namespace

unsigned WorldObjects::Collect(unsigned want, Object *out, unsigned capacity)
{
    if (!out || !capacity || !want) return 0;
    unsigned count = 0;
    LONG pickups = 0, rejected = 0;
    AcquireSRWLockExclusive(&g_lock);
    RefreshPools();
    for (unsigned pi = 0; pi < g_poolCount && count < capacity; ++pi)
    {
        const PoolInfo &p = g_pools[pi];
        const bool wanted = (p.kind == KindWeaponPickup && (want & WantPickups)) ||
                            (p.kind == KindGrenade && (want & WantGrenades)) ||
                            (p.kind == KindProjectile && (want & WantProjectiles));
        if (!wanted) continue;
        uintptr_t head = 0, node = 0;
        uint64_t size = 0;
        if (!Read(p.pool + kPoolActiveHead, head) || !head || !Read(p.pool + kPoolActiveSize, size) || !size ||
            !Read(head, node))
            continue;
        for (unsigned i = 0; node && node != head && i < kMaxActivePerPool && i < size && count < capacity; ++i)
        {
            uintptr_t link[3] = {}; // next, prev, actor
            if (Memory::ReadMemoryBlock(node, link, sizeof(link)) != sizeof(link)) break;
            node = link[0];
            const uintptr_t actor = link[2];
            uintptr_t root = 0;
            if (!actor || !ActiveFlag(actor) || !Read(actor + kObjectRoot, root) || !root) continue;
            int weaponId = 0;
            if (p.kind == KindWeaponPickup && !PickupWeapon(p, actor, weaponId))
            {
                ++rejected;
                continue;
            }
            out[count++] = {actor, root, p.kind, weaponId};
            if (p.kind == KindWeaponPickup) ++pickups;
        }
    }
    // Player death drops are not pooled: read them from the manager's pickup map.
    if (want & WantPickups) count = CollectNetworkDrops(out, count, capacity, pickups, rejected);
    LONG pickupPools = 0, pendingPools = 0;
    for (unsigned pi = 0; pi < g_poolCount; ++pi)
    {
        if (g_pools[pi].kind == KindWeaponPickup) ++pickupPools;
        else if (g_pools[pi].kind < 0) ++pendingPools;
    }
    InterlockedExchange(&g_statPools, static_cast<LONG>(g_poolCount));
    InterlockedExchange(&g_statPickupPools, pickupPools);
    InterlockedExchange(&g_statPendingPools, pendingPools);
    if (want & WantPickups)
    {
        InterlockedExchange(&g_statPickups, pickups);
        InterlockedExchange(&g_statRejected, rejected);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return count;
}

bool WorldObjects::ReadPosition(uintptr_t object, float (&position)[3])
{
    return object && ReadGameObjectPosition(object, position);
}

bool WorldObjects::IsActive(uintptr_t object)
{
    return object && ActiveFlag(object);
}

bool WorldObjects::WeaponName(int weaponId, char *out, size_t size)
{
    if (!out || !size) return false;
    out[0] = 0;
    if (!WeaponIdValid(weaponId)) return false;
    const unsigned index = (static_cast<uint32_t>(weaponId) >> 20) & 0x7FF;
    const ULONGLONG now = GetTickCount64();
    bool ok = false;
    AcquireSRWLockExclusive(&g_lock);
    NameEntry &e = g_names[index];
    if (!e.tick || now - e.tick >= kNameLifetimeMs)
    {
        e.tick = now;
        e.valid = false;
        e.text[0] = 0;
        uintptr_t armory = 0, begin = 0, end = 0;
        int nameId = -1;
        if (ResolveGlobals() && Read(g_armoryGlobal, armory) && armory &&
            Read(armory + kArmoryWeaponsBegin, begin) && Read(armory + kArmoryWeaponsEnd, end) && end > begin &&
            (end - begin) % kWeaponStride == 0 && index < (end - begin) / kWeaponStride &&
            Read(begin + kWeaponStride * index + kWeaponNameId, nameId) && nameId >= 0)
            e.valid = Localized(static_cast<uint32_t>(nameId), e.text, sizeof(e.text));
        if (!e.valid) e.text[0] = 0;
    }
    if (e.valid)
    {
        size_t i = 0;
        for (; i + 1 < size && e.text[i]; ++i) out[i] = e.text[i];
        out[i] = 0;
        ok = i > 0;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

void WorldObjects::ReadStats(Stats &out)
{
    out.pools = InterlockedCompareExchange(&g_statPools, 0, 0);
    out.pickupPools = InterlockedCompareExchange(&g_statPickupPools, 0, 0);
    out.pendingPools = InterlockedCompareExchange(&g_statPendingPools, 0, 0);
    out.pickups = InterlockedCompareExchange(&g_statPickups, 0, 0);
    out.rejected = InterlockedCompareExchange(&g_statRejected, 0, 0);
}
