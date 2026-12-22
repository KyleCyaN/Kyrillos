#include "ChangeBullet.h"
#include "../../../../Shared/shared.h"
#include "../../utils/DllLogger.h"
#include "features/common/MultiplayerMatch.h"
#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"

namespace
{
    // Verified against sample edd31292...e6b015. No launch-entry hook: SilentAimbot
    // owns that entry. Only this dispatcher's actor-acquisition call is replaced.
    // Canonical AOB form (same as SilentAimbot/WallThrough): BYTE pattern array +
    // mask string, '*' exact byte, '?' wildcard for a full displacement/rel32.
    static constexpr BYTE kSelectPattern[] = {
        0x48, 0x8B, 0x86, 0xA8, 0x01, 0x00, 0x00, 0x41, // mov rax,[rsi+1A8h]
        0x80, 0xBE, 0xC8, 0x03, 0x00, 0x00, 0x00, 0x74, // cmp byte [r14+3C8h],0
        0x00, 0x8B, 0x54, 0x01, 0x14, 0xEB, 0x00, 0x8B, // je; alternate/primary id
        0x54, 0x01, 0x10, 0x48, 0x8B, 0x0D, 0x00, 0x00, // mov rcx,[rip+level]
        0x00, 0x00, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x48, // call acquire
        0x8B, 0xF8, 0x48, 0x85, 0xC0, // mov rdi,rax; test rax,rax
    };
    static constexpr char kSelectMask[] = "****************?*****?*"
            "******????*????******";
    static constexpr BYTE kUpdatePattern[] = {
        0x4C, 0x8B, 0xDC, 0x55, 0x57, 0x41, 0x55, 0x49, 0x8D, 0xAB, 0xD8, 0xFE,
        0xFF, 0xFF, 0x48, 0x81, 0xEC, 0x10, 0x02, 0x00, 0x00, 0x48, 0x8B, 0x05,
        0x00, 0x00, 0x00, 0x00, 0x48, 0x33, 0xC4, 0x48, 0x89, 0x45, 0x40, 0x80,
        0xB9, 0x78, 0x02, 0x00, 0x00, 0x00, 0x44, 0x8B, 0xEA, 0x48, 0x8B, 0xF9,
    };
    static constexpr char kUpdateMask[] = "************************"
            "????********************";
    static constexpr BYTE kHealthPattern[] = {
        0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18, 0x55, 0x56, 0x57, 0x41, 0x54,
        0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0xA8, 0x78, 0xFE, 0xFF,
        0xFF, 0x48, 0x81, 0xEC, 0x50, 0x02, 0x00, 0x00, 0x0F, 0x29, 0x70, 0xB8,
        0x0F, 0x29, 0x78, 0xA8, 0x44, 0x0F, 0x29, 0x40, 0x98,
    };
    static constexpr char kHealthMask[] = "************************"
            "*********************";
    static constexpr BYTE kPlayerDamagePattern[] = {
        0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x18, 0x49, 0x89, 0x6B, 0x20,
        0x56, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC,
        0x30, 0x01, 0x00, 0x00, 0x41, 0x0F, 0x29, 0x7B, 0xC8, 0x48, 0x8B,
        0x05, 0x00, 0x00, 0x00, 0x00, 0x48, 0x33, 0xC4,
    };
    static constexpr char kPlayerDamageMask[] = "************************"
            "**********????***";
    static constexpr BYTE kRegistryPattern[] = {
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, 0xE8, 0x00, 0x00, 0x00, 0x00,
        0x48, 0x8B, 0xD8, 0x48, 0x8B, 0x44, 0x24, 0x50, 0x48, 0x85, 0xC0, 0x74,
        0x00, 0x48, 0x8B, 0x48, 0x28, 0x48, 0x63, 0x79, 0x04, 0x48, 0x03, 0xF8,
        0xB8, 0xFF, 0xFF, 0xFF, 0xFF, 0xF0, 0x0F, 0xC1, 0x47, 0x30,
    };
    static constexpr char kRegistryMask[] = "***????*????************"
            "?*********************";
    static constexpr BYTE kFreezePrototypePattern[] = {
        0x48, 0x8B, 0x15, 0x00, 0x00, 0x00, 0x00, 0x66, // mov
        // rdx,[rip+FreezeUpdateMsg]
        0x44, 0x89, 0x62, 0x10, 0x66, 0x44, 0x89, 0x7A, // target and attacker IDs
        0x12, 0x40, 0x88, 0x72, 0x14, 0x44, 0x88, 0x72, 0x15,
        0x48, 0x8B, 0xCB, 0xE8, 0x00, 0x00, 0x00, // apply and queue freeze
        0x00, 0x89, 0x74, 0x24, 0x50,
    };
    static constexpr char kFreezePrototypeMask[] = "***????*****************"
            "*****????****";
    static constexpr BYTE kFreezeMessagePattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x18, 0x55, 0x56, 0x57, 0x41, 0x56,
        0x41, 0x57, 0x48, 0x83, 0xEC, 0x50, 0x48, 0x8B, 0x05, 0x00,
        0x00, 0x00, 0x00, 0x48, 0x33, 0xC4, 0x48, 0x89, 0x44, 0x24,
        0x40, 0x4C, 0x8B, 0xFA, 0x48, 0x8B, 0xF9, 0x48, 0x0F, 0xBF,
        0x52, 0x10, 0x4C, 0x8B, 0x35, 0x00, 0x00, 0x00, // manager RIP reference at
        // +2Ah
        0x00, 0x33, 0xDB, 0x85, 0xD2,
    };
    static constexpr char kFreezeMessageMask[] = "*******************????*"
            "*********************???"
            "?****";
    static constexpr BYTE kFreezePattern[] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x83, 0x79, 0x7C, 0x01,
        0x48, 0x8B, 0xD9, 0x74, 0x00, 0xC7, 0x41, 0x7C, 0x01, 0x00,
        0x00, 0x00, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x43,
        0x08, 0x48, 0x83, 0xB8, 0x70, 0x03, 0x00, 0x00, 0x00,
    };
    static constexpr char kFreezeMask[] = "**************?********?"
            "???************";
    static constexpr BYTE kThawPattern[] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x83, 0x79, 0x7C, 0x03,
        0x48, 0x8B, 0xD9, 0x74, 0x00, 0xC7, 0x41, 0x7C, 0x03, 0x00,
        0x00, 0x00, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x43,
        0x08, 0x48, 0x83, 0xB8, 0x70, 0x03, 0x00, 0x00, 0x00,
    };
    static constexpr char kThawMask[] = "**************?********?"
            "???************";
    // Resolve the event-drain call from its caller, not a function-relative +0x627.
    static constexpr BYTE kEventsCallPattern[] = {
        0x41, 0x8B, 0xD5, // mov edx,r13d
        0x48, 0x8B, 0xCF, // mov rcx,rdi
        0xE8, 0x00, 0x00, 0x00, 0x00, // call pre-update
        0x48, 0x8B, 0xCF, // mov rcx,rdi
        0xE8, 0x00, 0x00, 0x00, 0x00, // call queued-event drain
        0x48, 0x8B, 0xCF, // mov rcx,rdi
        0xE8, 0x00, 0x00, 0x00, 0x00, // call post-event step
        0x48, 0x8B, 0x9F, 0x60, 0x01, 0x00, 0x00, // mov rbx,[rdi+160h]
    };
    static constexpr char kEventsCallMask[] = "***"
            "***"
            "*????"
            "***"
            "*????"
            "***"
            "*????"
            "*******";
    // Native StartFreeze obtains the physics body's current position at this call.
    static constexpr BYTE kReadPositionCallPattern[] = {
        0x48, 0x8B, 0x88, 0xB8, 0x00, 0x00, 0x00, // mov rcx,[rax+B8h]
        0x48, 0x8D, 0x54, 0x24, 0x00, // lea rdx,[rsp+output]
        0xE8, 0x00, 0x00, 0x00, 0x00, // call current-position reader
        0xEB, 0x00, // jmp join
        0x80, 0xB8, 0x78, 0x01, 0x00, 0x00, 0x00, // cmp byte [rax+178h],0
        0x75, 0x00, // jnz physics path
    };
    static constexpr char kReadPositionCallMask[] = "*******"
            "****?"
            "*????"
            "*?"
            "*******"
            "*?";
    static constexpr BYTE kPositionPattern[] = {
        0x4C, 0x8B, 0xDC, 0x56, 0x41, 0x56, 0x48, 0x81, 0xEC, 0xA8, 0x00, 0x00,
        0x00, 0x41, 0x0F, 0x29, 0x73, 0xD8, 0x41, 0x0F, 0x29, 0x7B, 0xC8, 0x45,
        0x0F, 0x29, 0x43, 0xB8, 0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, 0x48,
        0x33, 0xC4, 0x48, 0x89, 0x44, 0x24, 0x60, 0xF3, 0x0F, 0x10, 0x79, 0x58,
    };
    static constexpr char kPositionMask[] = "************************"
            "*******????*************";
    // Projectile_Fire entry. The 4th arg (R9) is the damage type written to the
    // projectile component at +104 and later surfaced as DamageContext+4. Native
    // type 29 (snowball) is what triggers freeze + score in MpPlayer_ApplyDamage.
    // The game derives type 29 from the WEAPON definition (920579), not the
    // projectile definition, so substituting the projectile alone never yields
    // type 29. We force it here when the launched projectile actor is a snowball
    // bullet (920582 FP / 920583 TP) that AcquireShot substituted.
    static constexpr BYTE kProjectileFirePattern[] = {
        0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58,
        0x20, 0x55, // mov rax,rsp; mov [rax+20h],rbx
        0x56, 0x57, 0x41, 0x54, 0x41, 0x55,
        0x41, 0x56, // push rsi/rdi/r12/r13/r14
        0x41, 0x57, 0x48, 0x8D, 0x6C, 0x24,
        0xB0, 0x48, // push r15; lea rbp,[rsp-50h]
        0x81, 0xEC, 0x50, 0x01, 0x00, 0x00, // sub rsp,150h
    };
    static constexpr char kProjectileFireMask[] = "******************************";
    static_assert(sizeof(kSelectPattern) == sizeof(kSelectMask) - 1,
                  "kSelect AOB/mask length mismatch");
    static_assert(sizeof(kUpdatePattern) == sizeof(kUpdateMask) - 1,
                  "kUpdate AOB/mask length mismatch");
    static_assert(sizeof(kHealthPattern) == sizeof(kHealthMask) - 1,
                  "kHealth AOB/mask length mismatch");
    static_assert(sizeof(kPlayerDamagePattern) == sizeof(kPlayerDamageMask) - 1,
                  "kPlayerDamage AOB/mask length mismatch");
    static_assert(sizeof(kRegistryPattern) == sizeof(kRegistryMask) - 1,
                  "kRegistry AOB/mask length mismatch");
    static_assert(sizeof(kFreezePrototypePattern) ==
                  sizeof(kFreezePrototypeMask) - 1,
                  "kFreezePrototype AOB/mask length mismatch");
    static_assert(sizeof(kFreezeMessagePattern) == sizeof(kFreezeMessageMask) - 1,
                  "kFreezeMessage AOB/mask length mismatch");
    static_assert(sizeof(kFreezePattern) == sizeof(kFreezeMask) - 1,
                  "kFreeze AOB/mask length mismatch");
    static_assert(sizeof(kThawPattern) == sizeof(kThawMask) - 1,
                  "kThaw AOB/mask length mismatch");
    static_assert(sizeof(kEventsCallPattern) == sizeof(kEventsCallMask) - 1,
                  "kEventsCall AOB/mask length mismatch");
    static_assert(sizeof(kReadPositionCallPattern) ==
                  sizeof(kReadPositionCallMask) - 1,
                  "kReadPositionCall AOB/mask length mismatch");
    static_assert(sizeof(kPositionPattern) == sizeof(kPositionMask) - 1,
                  "kPosition AOB/mask length mismatch");
    static_assert(sizeof(kProjectileFirePattern) == sizeof(kProjectileFireMask) - 1,
                  "kProjectileFire AOB/mask length mismatch");

    // The first signature spans the dispatcher's argument-to-local snapshot, not
    // its entry (owned by SilentAimbot). Hook only its seven-byte R12D load. The
    // second signature is the HOST's weapon-table check selecting damage type29.
    static constexpr BYTE kShotIdentityPattern[] = {
        0x48, 0x89, 0x45, 0x00, 0x44, 0x8B, 0xA5, 0x00, 0x00, 0x00,
        0x00, 0x44, 0x89, 0x65, 0x00, 0x48, 0x8B, 0x85, 0x00, 0x00,
        0x00, 0x00, 0x48, 0x89, 0x45, 0x00, 0x44, 0x8B, 0xAD, 0x00,
        0x00, 0x00, 0x00, 0x44, 0x89, 0x6D, 0x00,
    };
    static constexpr char kShotIdentityMask[] =
            "***?***????***?***????***?***????***?";
    static_assert(sizeof(kShotIdentityPattern) == sizeof(kShotIdentityMask) - 1,
                  "kShotIdentity AOB/mask length mismatch");

    static constexpr BYTE kArmoryIdentityPattern[] = {
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x55, 0x00,
        0xF3, 0x0F, 0x59, 0xD1, 0x48, 0x8B, 0x81, 0xD8, 0x00, 0x00, 0x00,
        0xF3, 0x0F, 0x59, 0x57, 0x30, 0x81, 0x7C, 0x10, 0x38, 0x03, 0x0C,
        0x0E, 0x00, 0x75, 0x00, 0x41, 0xBA, 0x1D, 0x00, 0x00, 0x00,
    };
    static constexpr char kArmoryIdentityMask[] =
            "***????***?*************************?******";
    static_assert(sizeof(kArmoryIdentityPattern) == sizeof(kArmoryIdentityMask) - 1,
                  "kArmoryIdentity AOB/mask length mismatch");

    constexpr uint32_t kSnowballWeaponDefinitionId = 920579;
    constexpr uint32_t kProjectileHash = 0x00ADA7CE;
    constexpr uint32_t kAnimationHash = 0x6E6D3554;
    constexpr SIZE_T kCapacity = 128;

    RetainedDetour g_hooks[6] = {};
    SRWLOCK g_lifecycle = SRWLOCK_INIT;
    SRWLOCK g_pendingLock = SRWLOCK_INIT;
    SRWLOCK g_identityLock = SRWLOCK_INIT;
    uintptr_t g_identityInstruction = 0, g_armoryGlobal = 0;
    void *g_identityBridge = nullptr;
    uintptr_t g_identityDatabase = 0, g_identityBegin = 0, g_identityEnd = 0;
    int32_t g_snowballWeaponIndex = -1;
    ULONGLONG g_identityRetry = 0;
    uintptr_t g_base = 0, g_call = 0;
    uintptr_t g_update = 0, g_health = 0, g_playerDamage = 0, g_projectileFire = 0;
    uintptr_t g_registryGlobal = 0, g_levelGlobal = 0;
    uintptr_t g_managerGlobal = 0, g_freezeMessageGlobal = 0;
    void *g_bridge = nullptr;
    volatile LONG g_enabled = 0, g_active = 0, g_gameThread = 0;
    ULONGLONG g_lastService = 0; // throttles Service() to once per ~16ms tick
    volatile LONG g_status = static_cast<LONG>(ChangeBulletStatus::Off);
    using AcquireFn = uintptr_t(__fastcall *)(uintptr_t, uint32_t);
    using UpdateFn = void(__fastcall *)(uintptr_t, int);
    using HealthFn = void(__fastcall *)(uintptr_t, const void *);
    using PlayerDamageFn = uintptr_t(__fastcall *)(uintptr_t, const void *);
    // Projectile_Fire(__int64 component, float* origin, float* dest, int type, ...)
    using ProjectileFireFn = uintptr_t(__fastcall *)(uintptr_t, float *, float *,
                                                     int, uintptr_t, int, float,
                                                     char, uintptr_t, int, char,
                                                     int, int, int, char, uintptr_t,
                                                     char, int, int);
    using AnimationFn = uintptr_t(__fastcall *)(uintptr_t, uintptr_t, uintptr_t);
    using EventsFn = void(__fastcall *)(uintptr_t);
    using FreezeMsgFn = uintptr_t(__fastcall *)(uintptr_t, uintptr_t);
    using PositionFn = unsigned char(__fastcall *)(uintptr_t, const float *);
    using ReadPositionFn = void(__fastcall *)(uintptr_t, float *);
    AcquireFn g_acquire = nullptr;
    AnimationFn g_freeze = nullptr, g_thaw = nullptr;
    EventsFn g_events = nullptr;
    FreezeMsgFn g_freezeMessage = nullptr;
    PositionFn g_position = nullptr;
    ReadPositionFn g_readPosition = nullptr;

    struct Target
    {
        uintptr_t actor, health, animation, world, attacker, vtable;
        uint32_t serial, definition;
        float position[3];
        bool networkOwned, ownsFreeze;
    };

    Target g_pending[kCapacity] = {}, g_targets[kCapacity] = {};
    SIZE_T g_pendingSize = 0;
    volatile LONG g_pendingReady = 0;

    bool Enabled()
    {
        return InterlockedCompareExchange(&g_enabled, 0, 0) != 0;
    }

    void Status(ChangeBulletStatus value)
    {
        const LONG old = InterlockedExchange(&g_status, static_cast<LONG>(value));
        if (old != static_cast<LONG>(value))
            DllLogger::Log("CHANGEBULLET",
                           ChangeBulletStatusKey(static_cast<LONG>(value)));
    }

    uintptr_t Ptr(uintptr_t address)
    {
        uintptr_t value = 0;
        Memory::SafeReadPtr(address, value);
        return value;
    }

    uint32_t Int(uintptr_t address)
    {
        uint32_t value = 0;
        Memory::SafeReadInt(address, value);
        return value;
    }

    bool IsFinite(float value)
    {
        uint32_t bits = 0;
        CopyMemory(&bits, &value, sizeof(bits));
        return (bits & 0x7F800000u) != 0x7F800000u;
    }

    SIZE_T StringLength(const char *value)
    {
        SIZE_T length = 0;
        while (value[length])
            ++length;
        return length;
    }

    bool EqualBytes(const void *left, const void *right, SIZE_T size)
    {
        const BYTE *a = static_cast<const BYTE *>(left),
                *b = static_cast<const BYTE *>(right);
        for (SIZE_T i = 0; i < size; ++i)
            if (a[i] != b[i])
                return false;
        return true;
    }

    uintptr_t LocalActor()
    {
        const uintptr_t yaw = Memory::ResolveAddress(FPS_YAW_EXPR);
        return yaw >= 0x6C ? yaw - 0x6C : 0;
    }

    bool Authority()
    {
        const uintptr_t manager = Ptr(g_managerGlobal);
        const uintptr_t session = manager ? Ptr(manager + 16) : 0;
        uint8_t authority = 0;
        return session && Memory::SafeReadByte(session + 516, authority) && authority;
    }

    bool Multiplayer()
    {
        const uintptr_t manager = Ptr(g_managerGlobal);
        uint8_t multiplayer = 0;
        return manager && Memory::SafeReadByte(manager + 188, multiplayer) &&
               multiplayer;
    }

    bool Valid(const Target &t)
    {
        return t.actor && t.world == Ptr(g_levelGlobal) && Ptr(t.actor) == t.vtable &&
               Int(t.actor + 152) == t.serial && Int(t.actor + 156) == t.definition &&
               Ptr(t.actor + 424) == t.health && Ptr(t.actor + 384) == t.animation &&
               Ptr(t.health + 8) == t.actor && Ptr(t.animation + 8) == t.actor;
    }

    uint32_t Team(uintptr_t actor)
    {
        const uintptr_t component = Ptr(actor + 176);
        if (!component)
            return Int(actor + 160) & 0x7FFFFFFF;
        using TeamFn = uint32_t(__fastcall *)(uintptr_t);
        return reinterpret_cast<TeamFn>(Ptr(Ptr(component) + 176))(component);
    }

    bool Enemy(uintptr_t owner, uintptr_t actor)
    {
        // Same native special-hostile exception used by AutoTrigger/SilentAimbot.
        // In particular, Mr. Peachy's team64 alone must not reject him.
        using KindFn = unsigned char(__fastcall *)(uintptr_t);
        const uintptr_t kind = Ptr(Ptr(actor) + 0x18);
        uint8_t special = 0;
        if (kind && reinterpret_cast<KindFn>(kind)(actor) &&
            Memory::SafeReadByte(actor + 0x50, special) && special &&
            Int(actor + 0x54) == 1)
            return true;
        const uint32_t team = Team(actor);
        return team != 64 && team != 128 && team != Team(owner);
    }

    bool AnimationType(uintptr_t animation)
    {
        using TypeFn = uint32_t(__fastcall *)(uintptr_t);
        const uintptr_t function = Ptr(Ptr(animation) + 80);
        return function &&
               reinterpret_cast<TypeFn>(function)(animation) == kAnimationHash;
    }

    bool IsSnowball(uintptr_t actor)
    {
        // Runtime-verified: projectile actor definition id lives at +156 (log shows
        // d156=920582 for a substituted snowball bullet, d152 is the serial). This
        // matches the weapon-definition check `*(weapon+156)==920579` in
        // Weapon_LaunchShotProjectiles.
        const uint32_t id = actor ? Int(actor + 156) : 0;
        return id == ChangeBullet::kSnowballDefinitionId ||
               id == ChangeBullet::kSnowballThirdPersonDefinitionId;
    }

    bool SsoEquals(uintptr_t s, const char *expected)
    {
        const SIZE_T length = StringLength(expected);
        if (Ptr(s + 16) != length)
            return false;
        const uintptr_t data = Ptr(s + 24) < 16 ? s : Ptr(s);
        char value[64] = {};
        return length < sizeof(value) &&
               Memory::ReadMemoryBlock(data, value, length) == length &&
               EqualBytes(value, expected, length);
    }

    bool SnowballLoaded()
    {
        const uintptr_t registry = Ptr(g_registryGlobal);
        const uintptr_t head = registry ? Ptr(registry + 8) : 0;
        uintptr_t node = head ? Ptr(head + 8) : 0;
        for (unsigned depth = 0; node && node != head && depth < 64; ++depth)
        {
            uint8_t sentinel = 1;
            if (!Memory::SafeReadByte(node + 25, sentinel) || sentinel)
                return false;
            const int32_t id = static_cast<int32_t>(Int(node + 32));
            if (id != static_cast<int32_t>(ChangeBullet::kSnowballDefinitionId))
            {
                node = Ptr(node +
                           (id > static_cast<int32_t>(ChangeBullet::kSnowballDefinitionId)
                                ? 0
                                : 16));
                continue;
            }
            const uintptr_t first = Ptr(node + 40), last = Ptr(node + 48);
            if (!first || last < first || last - first > 24 * 128 ||
                (last - first) % 24)
                return false;
            bool named = false, projectile = false;
            for (uintptr_t p = first; p < last; p += 24)
            {
                const auto hash = Int(p + 16);
                if (hash == 0x4C393768)
                    named = SsoEquals(Ptr(p + 8) + 16, "XMASS01_Bullet_FP");
                if (hash == kProjectileHash)
                    projectile = Ptr(p + 8) != 0;
            }
            return named && projectile;
        }
        return false;
    }

    bool SnowballWeaponIdentity(uint32_t &identity)
    {
        // Host HandleHitObject reads weapon entries at DB+216/+224, stride296,
        // definition at entry+56. Never use a session-dependent constant ammo index.
        const uintptr_t database = Ptr(g_armoryGlobal);
        const uintptr_t begin = database ? Ptr(database + 216) : 0;
        const uintptr_t end = database ? Ptr(database + 224) : 0;
        if (!begin || end <= begin || (end - begin) % 296 ||
            (end - begin) / 296 > 2048)
            return false;
        const SIZE_T count = (end - begin) / 296;
        AcquireSRWLockExclusive(&g_identityLock);
        const bool changed = database != g_identityDatabase ||
                             begin != g_identityBegin || end != g_identityEnd;
        uint32_t definition = 0;
        bool found =
                !changed && g_snowballWeaponIndex >= 0 &&
                static_cast<SIZE_T>(g_snowballWeaponIndex) < count &&
                Memory::SafeReadInt(
                    begin + 296 * static_cast<SIZE_T>(g_snowballWeaponIndex) + 56,
                    definition) &&
                definition == kSnowballWeaponDefinitionId;
        const ULONGLONG now = GetTickCount64();
        if (!found && (changed || now >= g_identityRetry))
        {
            g_identityDatabase = database;
            g_identityBegin = begin;
            g_identityEnd = end;
            g_snowballWeaponIndex = -1;
            g_identityRetry = now + 1000;
            // One bulk read on load/reload, not thousands of RPM calls on every shot.
            auto *rows =
                    static_cast<BYTE *>(HeapAlloc(GetProcessHeap(), 0, end - begin));
            if (rows)
            {
                if (Memory::ReadMemoryBlock(begin, rows, end - begin) == end - begin)
                {
                    int32_t match = -1;
                    bool ambiguous = false;
                    for (SIZE_T i = 0; i < count; ++i)
                    {
                        CopyMemory(&definition, rows + 296 * i + 56, sizeof(definition));
                        if (definition != kSnowballWeaponDefinitionId)
                            continue;
                        if (match >= 0)
                        {
                            ambiguous = true;
                            break;
                        }
                        match = static_cast<int32_t>(i);
                    }
                    if (!ambiguous)
                        g_snowballWeaponIndex = match;
                }
                HeapFree(GetProcessHeap(), 0, rows);
            }
            found = g_snowballWeaponIndex >= 0;
        }
        if (found)
        {
            // A negative native handle uses bits20..30 for the weapon-table index.
            // Use the base (unmodified) snowball weapon. In particular, do NOT carry
            // bits16..19 from another weapon: native replay interprets them as an
            // inventory-specific modifier selector and dereferences that loadout.
            identity =
                    0x80000000u | (static_cast<uint32_t>(g_snowballWeaponIndex) << 20);
        }
        ReleaseSRWLockExclusive(&g_identityLock);
        return found;
    }

    uint32_t __fastcall RewriteShotIdentity(uintptr_t weapon, uint32_t original)
    {
        const DWORD incomingError = GetLastError();
        uint32_t result = original;
        __try
        {
            const uintptr_t local = LocalActor();
            if (Enabled() && Multiplayer() &&
                MultiplayerMatch::AllowsCampaignOrActiveMatch() && local && weapon &&
                Ptr(weapon + 0x648) == local &&
                Ptr(Ptr(weapon + 0x650) + 0x90) == local && SnowballLoaded())
            {
                uint32_t snowball = 0;
                if (SnowballWeaponIdentity(snowball))
                {
                    // Leave a genuine snowball gun's native loadout handle untouched.
                    result = (original & 0xFFF00000u) == snowball ? original : snowball;
                } else
                    Status(ChangeBulletStatus::DefinitionMissing);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Status(ChangeBulletStatus::RuntimeError);
        }
        SetLastError(incomingError);
        return result;
    }

    bool Alive(const Target &t)
    {
        float hp = 0;
        uint8_t active = 0, deleted = 1;
        uint32_t state = 3;
        return Valid(t) && Memory::SafeReadByte(t.actor + 632, active) && active &&
               Memory::SafeReadByte(t.actor + 633, deleted) && !deleted &&
               Memory::SafeReadFloat(t.health + 40, hp) && IsFinite(hp) &&
               hp > 34.0f && Memory::SafeReadInt(t.health + 96, state) &&
               state != 2 && state != 3 &&
               state != 4; // dying/dead/replaced-life native states
    }

    bool ReadPosition(uintptr_t actor, float position[3])
    {
        uint8_t physicsPosition = 0;
        if (!Memory::SafeReadByte(actor + 376, physicsPosition))
            return false;
        if (Ptr(actor + 880) || physicsPosition)
        {
            const uintptr_t body = Ptr(actor + 184);
            if (!body)
                return false;
            g_readPosition(body, position);
        } else if (Memory::ReadMemoryBlock(actor + 88, position, 3 * sizeof(float)) !=
                   3 * sizeof(float))
        {
            return false;
        }
        return IsFinite(position[0]) && IsFinite(position[1]) &&
               IsFinite(position[2]);
    }

    bool CaptureSnowballHit(uintptr_t health, uintptr_t context, Target &t)
    {
        // Capture BEFORE native damage can zero type29 or recycle its projectile.
        // Native/network type29 itself is evidence: +B0 may legitimately be null.
        if (!Enabled() || !health || !context)
            return false;
        const uintptr_t actor = Ptr(health + 8), local = LocalActor();
        const uintptr_t namedTarget = Ptr(context + 80);
        uintptr_t attacker = Ptr(context + 56);
        const bool snow = Int(context + 4) == 29 || IsSnowball(Ptr(context + 176));
        if (!snow || !actor || !local || actor == local ||
            (namedTarget && namedTarget != actor))
            return false;
        if (!attacker && Multiplayer())
        {
            const uint32_t localId = Int(local + 148);
            if (localId <= 70 && Int(context + 48) == localId)
                attacker = local;
        }
        if (attacker != local || !Enemy(local, actor))
            return false;
        t = {};
        t.actor = actor;
        t.health = health;
        t.animation = Ptr(actor + 384);
        t.world = Ptr(g_levelGlobal);
        t.attacker = local;
        t.vtable = Ptr(actor);
        t.serial = Int(actor + 152);
        t.definition = Int(actor + 156);
        uint8_t frozen = 0;
        if (!t.animation || !Alive(t) || !AnimationType(t.animation) ||
            !Memory::SafeReadByte(t.animation + 120, frozen) ||
            !ReadPosition(actor, t.position))
            return false;
        t.ownsFreeze = frozen == 0;
        return true;
    }

    bool SendFreeze(const Target &t, bool frozen)
    {
        // FreezeUpdate is a HOST result/broadcast, NOT a client-to-host request.
        // Calling its handler on a client awards fake local points. Clients instead
        // use the original projectile collision -> HitObjectMsg(104) uplink; only
        // Host acceptance can produce the authoritative freeze/reward broadcast.
        // Player ID zero is valid. A return alone is not proof of target resolution.
        if (!Multiplayer() || !Authority())
            return false;
        const uintptr_t manager = Ptr(g_managerGlobal),
                message = Ptr(g_freezeMessageGlobal);
        const uint32_t targetId = Int(t.actor + 148),
                sourceId = Int(t.attacker + 148);
        const uintptr_t begin = manager ? Ptr(manager + 7960) : 0;
        const uintptr_t end = manager ? Ptr(manager + 7968) : 0;
        const uintptr_t rules = manager ? Ptr(manager + 45616) : 0;
        uint32_t freezeFlags = 0;
        if (frozen && (!rules || !Memory::SafeReadInt(rules + 936, freezeFlags)))
            return false;
        if (!manager || !message || !rules || !begin || end < begin ||
            targetId > 70 || sourceId > 70 || targetId >= (end - begin) / 8 ||
            sourceId >= (end - begin) / 8 || Ptr(begin + 8 * targetId) != t.actor ||
            Ptr(begin + 8 * sourceId) != t.attacker)
            return false;
        const uintptr_t reset = Ptr(Ptr(message) + 16);
        if (!reset)
            return false;
        using ResetFn = void(__fastcall *)(uintptr_t);
        reinterpret_cast<ResetFn>(reset)(message);
        *reinterpret_cast<int16_t *>(message + 16) = static_cast<int16_t>(targetId);
        *reinterpret_cast<int16_t *>(message + 18) = static_cast<int16_t>(sourceId);
        *reinterpret_cast<uint8_t *>(message + 20) = frozen ? 0 : 1;
        // Match MpPlayer_ApplyDamageAndFreeze: byte21 uses rules+936. The actual
        // freeze award is read by the native writer from rules+940, not hardcoded +1.
        *reinterpret_cast<uint8_t *>(message + 21) =
                frozen ? static_cast<uint8_t>(freezeFlags) : 0;
        g_freezeMessage(manager, message);
        uint8_t observed = 0;
        return Memory::SafeReadByte(t.animation + 120, observed) &&
               observed == (frozen ? 1 : 0);
    }

    bool StoreFrozen(uintptr_t animation, uint8_t value)
    {
        // Animation is a verified live heap component; this is not executable memory.
        __try
        {
            *reinterpret_cast<volatile uint8_t *>(animation + 120) = value;
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    void KeepFrozen(Target &t, bool first)
    {
        if (!Alive(t))
            return;
        uint8_t frozen = 0;
        if (!Memory::SafeReadByte(t.animation + 120, frozen))
            return;
        if (first && frozen != 1)
        {
            const bool nativeEventApplied = SendFreeze(t, true);
            t.networkOwned = nativeEventApplied; // SendFreeze itself is authority-only.
            // Client prediction affects animation only. Never synthesize points or a
            // second HitObjectMsg here: the native collision path already sent it.
            if (!nativeEventApplied)
                g_freeze(t.animation, 0, 0);
        }
        // Native thaw/AntiFreeze may clear the flag. Reassert only our tracked state;
        // never replay the expensive particle/sound start on every frame.
        if (frozen != 1)
        {
            t.ownsFreeze = true;
            if (!StoreFrozen(t.animation, 1))
                Status(ChangeBulletStatus::RuntimeError);
        }
    }

    void Release(Target &t)
    {
        if (t.ownsFreeze && Valid(t))
        {
            uint8_t frozen = 0;
            if (Memory::SafeReadByte(t.animation + 120, frozen) && frozen == 1)
            {
                // Do not send a revive/thaw message for a dead or recycled actor.
                if (!(t.networkOwned && !Enabled() && Alive(t) && SendFreeze(t, false)))
                {
                    g_thaw(t.animation, 0, 0);
                    StoreFrozen(t.animation, 0);
                }
            }
        }
        t = {};
    }

    void Enqueue(const Target &t)
    {
        if (!Enabled() || !Alive(t))
            return;
        AcquireSRWLockExclusive(&g_pendingLock);
        bool duplicate = false;
        for (SIZE_T i = 0; i < g_pendingSize; ++i)
            if (g_pending[i].actor == t.actor && g_pending[i].serial == t.serial &&
                g_pending[i].world == t.world)
            {
                duplicate = true;
                break;
            }
        if (!duplicate && g_pendingSize < kCapacity)
            g_pending[g_pendingSize++] = t;
        InterlockedExchange(&g_pendingReady, g_pendingSize ? 1 : 0);
        ReleaseSRWLockExclusive(&g_pendingLock);
    }

    void Service()
    {
        Target pending[kCapacity];
        AcquireSRWLockExclusive(&g_pendingLock);
        const SIZE_T count = g_pendingSize;
        CopyMemory(pending, g_pending, count * sizeof(Target));
        g_pendingSize = 0;
        InterlockedExchange(&g_pendingReady, 0);
        ReleaseSRWLockExclusive(&g_pendingLock);
        for (auto &t: g_targets)
        {
            if (!t.actor)
                continue;
            if (!Enabled() || !Alive(t))
                Release(t);
            else
                KeepFrozen(t, false);
        }
        if (Enabled())
            for (SIZE_T i = 0; i < count; ++i)
            {
                Target t = pending[i];
                if (!Alive(t))
                    continue;
                Target *slot = nullptr;
                for (auto &old: g_targets)
                    if (old.actor == t.actor && old.serial == t.serial &&
                        old.world == t.world)
                    {
                        slot = &old;
                        break;
                    }
                if (slot)
                    continue;
                // A native type29 hit may already have set +120; still TRACK that hit.
                for (auto &old: g_targets)
                    if (!old.actor)
                    {
                        slot = &old;
                        break;
                    }
                if (!slot)
                {
                    Status(ChangeBulletStatus::RuntimeError);
                    continue;
                }
                *slot = t;
                InterlockedIncrement(&g_active); // publish ownership before native calls
                KeepFrozen(*slot, true);
            }
        LONG countActive = 0;
        for (const auto &t: g_targets)
            if (t.actor)
                ++countActive;
        InterlockedExchange(&g_active, countActive);
    }

    uintptr_t __fastcall AcquireShot(uintptr_t level, uint32_t originalId,
                                     uintptr_t weapon, uintptr_t /*owner*/)
    {
        const DWORD error = GetLastError();
        uint32_t selected = originalId;
        __try
        {
            // The shooter is weapon+0x648 (verified: `cmp [r14+648h],
            // Level_GetLocalOrViewActor`), NOT a stack slot. weapon+0x650->+0x90
            // mirrors it. Only the local player's own projectile acquisition is
            // rewritten to the snowball definition.
            const uintptr_t shooter = Ptr(weapon + 0x648);
            const uintptr_t local = LocalActor();
            {
                static bool reportedOnce = false;
                if (!reportedOnce)
                {
                    reportedOnce = true;
                    DllLogger::LogAddr("CHANGEBULLET", "acquire: shooter=", shooter, "");
                    DllLogger::LogAddr("CHANGEBULLET", "acquire: local=", local, "");
                }
            }
            if (Enabled() && MultiplayerMatch::AllowsCampaignOrActiveMatch() &&
                shooter && shooter == local &&
                Ptr(Ptr(weapon + 0x650) + 0x90) == shooter)
            {
                uint32_t snowballIdentity = 0;
                if (SnowballLoaded() &&
                    (!Multiplayer() || SnowballWeaponIdentity(snowballIdentity)))
                {
                    selected = ChangeBullet::kSnowballDefinitionId;
                    Status(ChangeBulletStatus::Ready);
                } else
                    Status(ChangeBulletStatus::DefinitionMissing);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Status(ChangeBulletStatus::RuntimeError);
        }
        SetLastError(error);
        __try
        {
            return g_acquire(level, selected); // exactly one native acquisition
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Status(ChangeBulletStatus::RuntimeError);
            return 0; // contain native faults inside compiled code, not the bridge
        }
    }

    void __fastcall HealthHook(uintptr_t health, const void *context)
    {
        const DWORD incomingError = GetLastError();
        const auto native = reinterpret_cast<HealthFn>(g_hooks[2].trampoline);
        Target hit = {};
        bool captured = false, replace = false;
        alignas(16) BYTE copy[192] = {};
        __try
        {
            const uintptr_t c = reinterpret_cast<uintptr_t>(context);
            captured = CaptureSnowballHit(health, c, hit);
            if (captured && Int(c + 4) == 29 &&
                Memory::ReadMemoryBlock(c, copy, sizeof(copy)) == sizeof(copy))
            {
                // Keep the incoming damage scalar and native authority/replication bytes.
                // MP type29 otherwise unconditionally zeros damage before this routine.
                const uint32_t ordinaryBullet = 2;
                CopyMemory(copy + 4, &ordinaryBullet, sizeof(ordinaryBullet));
                replace = true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Status(ChangeBulletStatus::RuntimeError);
        }
        SetLastError(incomingError);
        native(health, replace ? copy : context);
        const DWORD resultError = GetLastError();
        __try
        {
            if (captured)
                Enqueue(hit); // HIT, not a health/shield/armor-delta condition
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Status(ChangeBulletStatus::RuntimeError);
        }
        SetLastError(resultError);
    }

    uintptr_t __fastcall PlayerDamageHook(uintptr_t actor, const void *context)
    {
        const DWORD incomingError = GetLastError();
        const auto native = reinterpret_cast<PlayerDamageFn>(g_hooks[3].trampoline);
        Target hit = {};
        bool captured = false, replace = false;
        alignas(16) BYTE copy[192] = {};
        __try
        {
            const uintptr_t c = reinterpret_cast<uintptr_t>(context);
            captured = CaptureSnowballHit(Ptr(actor + 424), c, hit);
            if (captured && hit.actor == actor && Int(c + 4) == 29 &&
                Memory::ReadMemoryBlock(c, copy, sizeof(copy)) == sizeof(copy))
            {
                // Split normal native damage from our persistent freeze. Do not invoke
                // the temporary/scoring-only type29 path and then wait for HP to fall.
                const uint32_t ordinaryBullet = 2;
                CopyMemory(copy + 4, &ordinaryBullet, sizeof(ordinaryBullet));
                replace = true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Status(ChangeBulletStatus::RuntimeError);
        }
        SetLastError(incomingError);
        const uintptr_t result = native(actor, replace ? copy : context);
        const DWORD resultError = GetLastError();
        __try
        {
            if (captured)
                Enqueue(hit);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Status(ChangeBulletStatus::RuntimeError);
        }
        SetLastError(resultError);
        return result;
    }

    uintptr_t __fastcall ProjectileFireHook(uintptr_t component, float *origin,
                                            float *dest, int type, uintptr_t a5,
                                            int a6, float a7, char a8, uintptr_t a9,
                                            int a10, char a11, int a12, int a13,
                                            int a14, char a15, uintptr_t a16,
                                            char a17, int a18, int a19)
    {
        const DWORD incomingError = GetLastError();
        const auto native = reinterpret_cast<ProjectileFireFn>(g_hooks[4].trampoline);
        int finalType = type;
        __try
        {
            if (Enabled() && type != 29 && a5 && a5 == LocalActor() &&
                IsSnowball(Ptr(component + 8)))
            {
                finalType =
                        29; // local hit marker; MP damage hook preserves the damage scalar
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            Status(ChangeBulletStatus::RuntimeError);
        }
        SetLastError(incomingError);
        return native(component, origin, dest, finalType, a5, a6, a7, a8, a9, a10,
                      a11, a12, a13, a14, a15, a16, a17, a18, a19);
    }

    void __fastcall UpdateHook(uintptr_t actor, int delta)
    {
        const auto native = reinterpret_cast<UpdateFn>(g_hooks[1].trampoline);
        const DWORD error = GetLastError();
        const LONG thread = static_cast<LONG>(GetCurrentThreadId());
        const LONG owner = InterlockedCompareExchange(&g_gameThread, thread, 0);
        if ((owner && owner != thread) ||
            (!InterlockedCompareExchange(&g_active, 0, 0) &&
             !InterlockedCompareExchange(&g_pendingReady, 0, 0)))
        {
            SetLastError(error);
            native(actor, delta);
            return;
        }
        Target *target = nullptr;
        __try
        {
            const ULONGLONG now = GetTickCount64();
            if (InterlockedCompareExchange(&g_pendingReady, 0, 0) ||
                now - g_lastService >= 16)
            {
                g_lastService = now;
                Service();
            }
            for (auto &t: g_targets)
                if (t.actor == actor)
                {
                    target = &t;
                    break;
                }
            if (target && !Alive(*target))
            {
                Release(*target);
                target = nullptr;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            target = nullptr;
            Status(ChangeBulletStatus::RuntimeError);
        }
        if (target)
        {
            // Keep damage/death events live even while AI, input-driven movement and
            // ordinary animation updates are suspended for this exact actor identity.
            SetLastError(error);
            g_events(actor);
            __try
            {
                if (Alive(*target))
                {
                    KeepFrozen(*target, false);
                    g_position(actor, target->position);
                    const uintptr_t body = Ptr(actor + 184);
                    const uintptr_t setter = body ? Ptr(Ptr(body) + 368) : 0;
                    if (setter)
                    {
                        using BodyPositionFn = void(__fastcall *)(uintptr_t, const float *);
                        reinterpret_cast<BodyPositionFn>(setter)(body, target->position);
                    }
                    SetLastError(error);
                    return;
                }
                Release(
                    *target); // lethal hit: let native death/corpse processing continue
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                Status(ChangeBulletStatus::RuntimeError);
            }
        }
        SetLastError(error);
        native(actor, delta);
    }

    uintptr_t Relative(uintptr_t instruction, SIZE_T displacementOffset,
                       SIZE_T size)
    {
        int32_t displacement = 0;
        if (!instruction ||
            !DetourRead(instruction + displacementOffset, &displacement, 4))
            return 0;
        const int64_t target =
                static_cast<int64_t>(instruction + size) + displacement;
        return target > 0 ? static_cast<uintptr_t>(target) : 0;
    }

    uintptr_t FindInCode(uintptr_t begin, SIZE_T size, const BYTE *pattern,
                         const char *mask, SIZE_T length)
    {
        BYTE bytes[128] = {};
        if (!begin || !length || size > sizeof(bytes) || length > size ||
            Memory::ReadMemoryBlock(begin, bytes, size) != size)
            return 0;
        uintptr_t match = 0;
        for (SIZE_T i = 0; i <= size - length; ++i)
        {
            bool same = true;
            for (SIZE_T j = 0; j < length; ++j)
                if (mask[j] == '*' && bytes[i + j] != pattern[j])
                {
                    same = false;
                    break;
                }
            if (same)
            {
                if (match)
                    return 0;
                match = begin + i;
            }
        }
        return match;
    }

    bool Resolve()
    {
        const uintptr_t base = Memory::GetModuleBase(GAME_MODULE);
        if (!base || (g_base && base != g_base))
            return false;
        if (g_call)
            return true; // retained detours validate their own entry bytes
        const uintptr_t select =
                Memory::FindUniquePattern(GAME_MODULE, kSelectPattern, kSelectMask);
        const uintptr_t update =
                Memory::FindUniquePattern(GAME_MODULE, kUpdatePattern, kUpdateMask);
        const uintptr_t health =
                Memory::FindUniquePattern(GAME_MODULE, kHealthPattern, kHealthMask);
        const uintptr_t player = Memory::FindUniquePattern(
            GAME_MODULE, kPlayerDamagePattern, kPlayerDamageMask);
        const uintptr_t registry =
                Memory::FindUniquePattern(GAME_MODULE, kRegistryPattern, kRegistryMask);
        const uintptr_t prototype = Memory::FindUniquePattern(
            GAME_MODULE, kFreezePrototypePattern, kFreezePrototypeMask);
        const uintptr_t message = Memory::FindUniquePattern(
            GAME_MODULE, kFreezeMessagePattern, kFreezeMessageMask);
        const uintptr_t freeze =
                Memory::FindUniquePattern(GAME_MODULE, kFreezePattern, kFreezeMask);
        const uintptr_t thaw =
                Memory::FindUniquePattern(GAME_MODULE, kThawPattern, kThawMask);
        const uintptr_t eventsCall = Memory::FindUniquePattern(
            GAME_MODULE, kEventsCallPattern, kEventsCallMask);
        const uintptr_t readPositionCall =
                FindInCode(freeze, 0x80, kReadPositionCallPattern, kReadPositionCallMask,
                           sizeof(kReadPositionCallPattern));
        const uintptr_t events = eventsCall ? Relative(eventsCall + 14, 1, 5) : 0;
        const uintptr_t readPosition =
                readPositionCall ? Relative(readPositionCall + 12, 1, 5) : 0;
        const uintptr_t position =
                Memory::FindUniquePattern(GAME_MODULE, kPositionPattern, kPositionMask);
        const uintptr_t projectileFire = Memory::FindUniquePattern(
            GAME_MODULE, kProjectileFirePattern, kProjectileFireMask);
        const uintptr_t identity = Memory::FindUniquePattern(
            GAME_MODULE, kShotIdentityPattern, kShotIdentityMask);
        const uintptr_t armory = Memory::FindUniquePattern(
            GAME_MODULE, kArmoryIdentityPattern, kArmoryIdentityMask);
        if (!select || !update || !health || !player || !registry || !prototype ||
            !message || !freeze || !thaw || !events || !position || !projectileFire ||
            !readPosition || !identity || !armory)
        {
            DllLogger::Log("CHANGEBULLET",
                           !select
                               ? "resolve: select missing"
                               : !update
                                     ? "resolve: update missing"
                                     : !health
                                           ? "resolve: health missing"
                                           : !player
                                                 ? "resolve: playerDamage missing"
                                                 : !registry
                                                       ? "resolve: registry missing"
                                                       : !prototype
                                                             ? "resolve: freezePrototype missing"
                                                             : !message
                                                                   ? "resolve: freezeMessage missing"
                                                                   : !freeze
                                                                         ? "resolve: freeze missing"
                                                                         : !thaw
                                                                               ? "resolve: thaw missing"
                                                                               : !events
                                                                                       ? "resolve: events missing"
                                                                                       : !position
                                                                                               ? "resolve: position missing"
                                                                                               : !projectileFire
                                                                                                       ? "resolve: projectileFire missing"
                                                                                                       : !identity
                                                                                                               ? "resolve: shot identity snapshot missing"
                                                                                                               : !armory
                                                                                                                       ? "resolve: Host weapon-table check missing"
                                                                                                                       : "resolve: physics position reader missing");
            if (!position)
            {
                const uintptr_t first =
                        Memory::FindPattern(GAME_MODULE, kPositionPattern, kPositionMask);
                DllLogger::LogAddr("CHANGEBULLET",
                                   "resolve: position first-match=", first, "");
            }
            return false;
        }
        // Offsets below identify instructions inside the matched AOB, never module
        // RVAs.
        const uintptr_t call = select + 0x22;
        const uintptr_t acquire = Relative(call, 1, 5);
        const uintptr_t levelGlobal = Relative(select + 0x1B, 3, 7);
        const uintptr_t registryGlobal = Relative(registry, 3, 7);
        const uintptr_t messageGlobal = Relative(prototype, 3, 7);
        const uintptr_t managerGlobal = Relative(message + 0x2A, 3, 7);
        const uintptr_t armoryGlobal = Relative(armory, 3, 7);
        const uintptr_t identityInstruction =
                identity + 4; // matched MOV R12D,[RBP+arg7]
        if (!armoryGlobal || !acquire || !levelGlobal || !registryGlobal ||
            !messageGlobal || !managerGlobal ||
            Relative(prototype + 0x1C, 1, 5) != message)
            return false;
        MEMORY_BASIC_INFORMATION region = {};
        const uintptr_t codeTargets[] = {
            acquire, update, health, player,
            freeze, thaw, events, message,
            position, projectileFire, readPosition, identityInstruction
        };
        for (uintptr_t p: codeTargets)
        {
            if (!VirtualQuery(reinterpret_cast<void *>(p), &region, sizeof(region)) ||
                region.State != MEM_COMMIT ||
                (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
                !(region.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                                    PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
                return false;
        }
        g_base = base;
        g_update = update;
        g_health = health;
        g_playerDamage = player;
        g_projectileFire = projectileFire;
        g_identityInstruction = identityInstruction;
        g_armoryGlobal = armoryGlobal;
        g_registryGlobal = registryGlobal;
        g_levelGlobal = levelGlobal;
        g_managerGlobal = managerGlobal;
        g_freezeMessageGlobal = messageGlobal;
        g_acquire = reinterpret_cast<AcquireFn>(acquire);
        g_freeze = reinterpret_cast<AnimationFn>(freeze);
        g_thaw = reinterpret_cast<AnimationFn>(thaw);
        g_events = reinterpret_cast<EventsFn>(events);
        g_freezeMessage = reinterpret_cast<FreezeMsgFn>(message);
        g_position = reinterpret_cast<PositionFn>(position);
        g_readPosition = reinterpret_cast<ReadPositionFn>(readPosition);
        g_call = call;
        return true;
    }

    bool Bridge()
    {
        if (g_bridge)
            return true;
        BYTE code[256] = {};
        SIZE_T used = 0;
        auto emit = [&](const BYTE *p, SIZE_T n)
        {
            CopyMemory(code + used, p, n);
            used += n;
        };
        static constexpr BYTE save[] = {
            0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41,
            0x51, 0x41, 0x52, 0x41, 0x53, 0x48, 0x81,
            0xEC, 0x80, 0, 0, 0
        };
        emit(save, sizeof(save));
        for (BYTE r = 0; r < 6; ++r)
        {
            const BYTE x[] = {
                0xF3, 0x0F,
                0x7F, static_cast<BYTE>(0x44 + 8 * r),
                0x24, static_cast<BYTE>(0x20 + 16 * r)
            };
            emit(x, sizeof(x));
        }
        // RCX=level/RDX=id remain live; R8=weapon R14. AcquireShot reads weapon+648.
        static constexpr BYTE args[] = {
            0x4D, 0x8B, 0xC6, 0x45,
            0x33, 0xC9, 0x48, 0xB8
        };
        emit(args, sizeof(args));
        const uintptr_t callback = reinterpret_cast<uintptr_t>(&AcquireShot);
        emit(reinterpret_cast<const BYTE *>(&callback), sizeof(callback));
        static constexpr BYTE call[] = {
            0xFF, 0xD0, 0x48, 0x89, 0x84,
            0x24, 0xB0, 0, 0, 0
        };
        emit(call, sizeof(call)); // publish returned Actor into saved RAX
        for (BYTE r = 0; r < 6; ++r)
        {
            const BYTE x[] = {
                0xF3, 0x0F,
                0x6F, static_cast<BYTE>(0x44 + 8 * r),
                0x24, static_cast<BYTE>(0x20 + 16 * r)
            };
            emit(x, sizeof(x));
        }
        static constexpr BYTE restore[] = {
            0x48, 0x81, 0xC4, 0x80, 0, 0, 0,
            0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41,
            0x58, 0x5A, 0x59, 0x58, 0x9D, 0xE9
        };
        emit(restore, sizeof(restore));
        void *allocation = Memory::AllocateNear(g_call);
        if (!allocation)
            return false;
        int32_t jump = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(allocation) + used + 4,
                              g_call + 5, jump))
        {
            Memory::FreeNear(allocation);
            return false;
        }
        emit(reinterpret_cast<const BYTE *>(&jump), sizeof(jump));
        DWORD old = 0;
        if (!VirtualProtect(allocation, 0x1000, PAGE_READWRITE, &old))
        {
            Memory::FreeNear(allocation);
            return false;
        }
        CopyMemory(allocation, code, used);
        DWORD ignored = 0;
        if (!VirtualProtect(allocation, 0x1000, PAGE_EXECUTE_READ, &ignored) ||
            !FlushInstructionCache(GetCurrentProcess(), allocation, used))
        {
            Memory::FreeNear(allocation);
            return false;
        }
        g_bridge = allocation; // retained and immutable after publication
        return true;
    }

    bool IdentityBridge()
    {
        if (g_identityBridge)
            return true;
        BYTE code[256] = {};
        SIZE_T used = 0;
        auto emit = [&](const BYTE *p, SIZE_T n)
        {
            CopyMemory(code + used, p, n);
            used += n;
        };
        // The overwritten instruction is MOV R12D,[RBP+arg7], verified by the AOB.
        // Replay its OBSERVED displacement, then replace only the resulting R12D.
        // The next native instruction snapshots R12D into its own stack local, so
        // Projectile_Fire(+76), both 42/43 launch forms and subsequent 104 reports
        // all inherit the same identity from this ONE dispatcher invocation.
        BYTE original[7] = {};
        if (!DetourRead(g_identityInstruction, original, sizeof(original)))
            return false;
        if (original[0] != 0x44 || original[1] != 0x8B || original[2] != 0xA5)
            return false;
        emit(original, sizeof(original));
        // Dispatcher RSP is 16-byte aligned here. Eight pushes (64 bytes) plus
        // 128 bytes retain alignment and supply callback shadow space + XMM0..5.
        static constexpr BYTE save[] = {
            0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41,
            0x51, 0x41, 0x52, 0x41, 0x53, 0x48, 0x81,
            0xEC, 0x80, 0, 0, 0
        };
        emit(save, sizeof(save));
        for (BYTE r = 0; r < 6; ++r)
        {
            const BYTE x[] = {
                0xF3, 0x0F,
                0x7F, static_cast<BYTE>(0x44 + 8 * r),
                0x24, static_cast<BYTE>(0x20 + 16 * r)
            };
            emit(x, sizeof(x));
        }
        // RCX=R14 weapon; EDX=R12D identity. No last-shot global or TLS aliasing.
        static constexpr BYTE args[] = {
            0x49, 0x8B, 0xCE, 0x41,
            0x8B, 0xD4, 0x48, 0xB8
        };
        emit(args, sizeof(args));
        const uintptr_t callback = reinterpret_cast<uintptr_t>(&RewriteShotIdentity);
        emit(reinterpret_cast<const BYTE *>(&callback), sizeof(callback));
        static constexpr BYTE call[] = {
            0xFF, 0xD0, 0x44, 0x8B,
            0xE0
        }; // call RAX; mov R12D,EAX
        emit(call, sizeof(call));
        for (BYTE r = 0; r < 6; ++r)
        {
            const BYTE x[] = {
                0xF3, 0x0F,
                0x6F, static_cast<BYTE>(0x44 + 8 * r),
                0x24, static_cast<BYTE>(0x20 + 16 * r)
            };
            emit(x, sizeof(x));
        }
        static constexpr BYTE restore[] = {
            0x48, 0x81, 0xC4, 0x80, 0, 0, 0,
            0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41,
            0x58, 0x5A, 0x59, 0x58, 0x9D, 0xE9
        };
        emit(restore, sizeof(restore));
        void *allocation = Memory::AllocateNear(g_identityInstruction);
        if (!allocation)
            return false;
        int32_t jump = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(allocation) + used + 4,
                              g_identityInstruction + 7, jump))
        {
            Memory::FreeNear(allocation);
            return false;
        }
        emit(reinterpret_cast<const BYTE *>(&jump), sizeof(jump));
        DWORD old = 0;
        if (!VirtualProtect(allocation, 0x1000, PAGE_READWRITE, &old))
        {
            Memory::FreeNear(allocation);
            return false;
        }
        CopyMemory(allocation, code, used);
        DWORD ignored = 0;
        if (!VirtualProtect(allocation, 0x1000, PAGE_EXECUTE_READ, &ignored) ||
            !FlushInstructionCache(GetCurrentProcess(), allocation, used))
        {
            Memory::FreeNear(allocation);
            return false;
        }
        g_identityBridge =
                allocation; // immutable and retained, like the other bridge
        return true;
    }

    bool Disable()
    {
        bool ok = true;
        for (auto &h: g_hooks)
            if (!RetainedDetourDisable(&h))
                ok = false;
        return ok;
    }
} // namespace

LONG ChangeBullet::GetStatus()
{
    return InterlockedCompareExchange(&g_status, 0, 0);
}

bool ChangeBullet::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = false;
    if (Enabled())
        ok = true;
    else if (InterlockedCompareExchange(&g_active, 0, 0))
    {
        Status(ChangeBulletStatus::Draining);
        SetLastError(ERROR_RETRY);
    } else if (!Resolve())
        Status(ChangeBulletStatus::SignatureMissing);
    else if (!SnowballLoaded())
        Status(ChangeBulletStatus::DefinitionMissing);
    else if (Multiplayer() && ![]()
    {
        uint32_t identity = 0;
        return SnowballWeaponIdentity(identity);
    }())
        Status(ChangeBulletStatus::DefinitionMissing);
    else if (Bridge() && IdentityBridge() &&
             RetainedDetourEnable(&g_hooks[1], g_update,
                                  reinterpret_cast<void *>(&UpdateHook), 7) &&
             RetainedDetourEnable(&g_hooks[2], g_health,
                                  reinterpret_cast<void *>(&HealthHook), 8) &&
             RetainedDetourEnable(&g_hooks[3], g_playerDamage,
                                  reinterpret_cast<void *>(&PlayerDamageHook),
                                  7) &&
             RetainedDetourEnable(&g_hooks[4], g_projectileFire,
                                  reinterpret_cast<void *>(&ProjectileFireHook),
                                  8) &&
             RetainedDetourEnable(&g_hooks[0], g_call, g_bridge, 5) &&
             RetainedDetourEnable(&g_hooks[5], g_identityInstruction,
                                  g_identityBridge, 7))
    {
        InterlockedExchange(&g_enabled, 1);
        ok = true;
        Status(ChangeBulletStatus::Ready);
    } else
    {
        Disable();
        Status(ChangeBulletStatus::RuntimeError);
    }
    ReleaseSRWLockExclusive(&g_lifecycle);
    return ok;
}

bool ChangeBullet::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    InterlockedExchange(&g_enabled, 0);
    AcquireSRWLockExclusive(&g_pendingLock);
    g_pendingSize = 0;
    InterlockedExchange(&g_pendingReady, 0);
    ReleaseSRWLockExclusive(&g_pendingLock);
    bool ok = false;
    if (InterlockedCompareExchange(&g_active, 0, 0))
    {
        Status(ChangeBulletStatus::Draining);
        SetLastError(ERROR_RETRY);
    } else
    {
        ok = Disable();
        if (ok)
        {
            InterlockedExchange(&g_gameThread, 0);
            g_lastService = 0;
            Status(ChangeBulletStatus::Off);
        }
    }
    ReleaseSRWLockExclusive(&g_lifecycle);
    return ok;
}
