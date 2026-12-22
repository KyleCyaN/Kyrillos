#include "SilentAimbot.h"
#include "features/common/MultiplayerMatch.h"
#include "features/common/RetainedDetour.h"

#include "features/common/AimLine.h"
#include "features/common/Bones.h"
#include "features/common/ObstacleDetection.h"
#include "features/common/Players.h"
#include "TeleportToHead.h"
#include "features.h"
#include "imgui.h"
#include "memory.h"
#include "menu.h"

#include <Windows.h>
#include <math.h>
#include <stdint.h>

#include "utils/utils.h"

// Scope entry + two post-spread call sites in Weapon_LaunchShotProjectiles.
// No detours are installed in the shared local/remote Projectile_Fire entries.
static RetainedDetour g_Detours[3] = {};
static SRWLOCK g_DetourLifecycleLock = SRWLOCK_INIT;
static PlayerInfo g_players[128];

static constexpr SIZE_T kScopeSpan = 0x07;
static constexpr SIZE_T kEndpointSpan = 0x07;
static constexpr SIZE_T kBridgeCapacity = 0x1000;
static constexpr BYTE kScopePattern[] = {
    0x48, 0x8B, 0xC4, // mov rax, rsp
    0x48, 0x89, 0x58, 0x00, // mov [rax+20h], rbx
    0x55, // push rbp
    0x56, // push rsi
    0x57, // push rdi
    0x41, 0x54, // push r12
    0x41, 0x55, // push r13
    0x41, 0x56, // push r14
    0x41, 0x57, // push r15
    0x48, 0x8D, 0xA8, 0x00, 0x00, 0x00, 0x00, // lea rbp, [rax-1A8h]
    0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 290h
    0x0F, 0x29, 0x70, 0x00, // movaps xmmword ptr [rax-48h], xmm6
    0x0F, 0x29, 0x78, 0x00, // movaps xmmword ptr [rax-58h], xmm7
    0x44, 0x0F, 0x29, 0x40, 0x00, // movaps xmmword ptr [rax-68h], xmm8
    0x44, 0x0F, 0x29, 0x48, 0x00, // movaps xmmword ptr [rax-78h], xmm9
    0x44, 0x0F, 0x29, 0x90, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-88h], xmm10
    0x44, 0x0F, 0x29, 0x98, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-98h], xmm11
    0x44, 0x0F, 0x29, 0xA0, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-0A8h], xmm12
    0x44, 0x0F, 0x29, 0xA8, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-0B8h], xmm13
    0x44, 0x0F, 0x29, 0xB0, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-0C8h], xmm14
    0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
    0x48, 0x33, 0xC4, // xor rax, rsp
    0x48, 0x89, 0x85, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1A0h+var_C8], rax
    0x49, 0x8B, 0xD9, // mov rbx, r9
};
static constexpr char kScopeMask[] =
        "***" // mov rax, rsp
        "***?" // mov [rax+20h], rbx
        "*" // push rbp
        "*" // push rsi
        "*" // push rdi
        "**" // push r12
        "**" // push r13
        "**" // push r14
        "**" // push r15
        "***????" // lea rbp, [rax-1A8h]
        "***????" // sub rsp, 290h
        "***?" // movaps xmmword ptr [rax-48h], xmm6
        "***?" // movaps xmmword ptr [rax-58h], xmm7
        "****?" // movaps xmmword ptr [rax-68h], xmm8
        "****?" // movaps xmmword ptr [rax-78h], xmm9
        "****????" // movaps xmmword ptr [rax-88h], xmm10
        "****????" // movaps xmmword ptr [rax-98h], xmm11
        "****????" // movaps xmmword ptr [rax-0A8h], xmm12
        "****????" // movaps xmmword ptr [rax-0B8h], xmm13
        "****????" // movaps xmmword ptr [rax-0C8h], xmm14
        "***????" // mov rax, cs:__security_cookie
        "***" // xor rax, rsp
        "***????" // mov [rbp+1A0h+var_C8], rax
        "***"; // mov rbx, r9
static_assert(sizeof(kScopePattern) == sizeof(kScopeMask) - 1, "AOB/mask length mismatch");

// mov r9d,ebx; lea r8,[rbp+98h]; mov rdx,r15; mov rcx,component; call Fire.
// Only the call displacement is variable. Hook the complete 7-byte LEA.
static constexpr BYTE kEndpoint1Pattern[] = {
    0x44, 0x8B, 0xCB, // mov r9d, ebx
    0x4C, 0x8D, 0x85, 0x00, 0x00, 0x00, 0x00, // lea r8, [rbp+1A0h+var_108]
    0x49, 0x8B, 0xD7, // mov rdx, r15
    0x49, 0x8B, 0xCD, // mov rcx, r13
    0xE8, 0x00, 0x00, 0x00, 0x00,
    // call Projectile_Fire; [Projectile/IMP-S static analysis 2026-10-14] CProjectileComponent (RTTI vftable 0x141C3CE18; type hash 0x00ADA7CE). RDX=origin float[3], R8=destination float[3]. Existing SilentAimbot Hook1 AOB matches 0x1402B9FF4, not its stale fallback/comment RVA. Caller-local destination and network launch payload are separate from this callee's R8 register.
};
static constexpr BYTE kEndpoint2Pattern[] = {
    0x44, 0x8B, 0xCB, // mov r9d, ebx
    0x4C, 0x8D, 0x85, 0x00, 0x00, 0x00, 0x00, // lea r8, [rbp+1A0h+var_108]
    0x49, 0x8B, 0xD7, // mov rdx, r15
    0x48, 0x8B, 0xCE, // mov rcx, rsi
    0xE8, 0x00, 0x00, 0x00, 0x00,
    // call SniperProjectile_Fire; [Projectile/IMP-S static analysis 2026-10-14] CORRECTION: This is CSniperProjectileComponent, not CBulletGeneratorComponent. RTTI vftable 0x141C38D88, type getter 0x1401DE0F0 returns 0x97BC5FCF. Launch dispatcher resolves that hash before calling here. RDX=origin, R8=destination float[3]. Hook2 AOB matches 0x1401E07FE. Emits EvBulletFire and initializes sniper projectile simulation; caller network direction is computed separately.
};
static constexpr char kEndpointMask[] =
        "***" // mov r9d, ebx
        "***????" // lea r8, [rbp+1A0h+var_108]
        "***" // mov rdx, r15
        "***" // mov rcx, r13
        "*????";
// call Projectile_Fire; [Projectile/IMP-S static analysis 2026-10-14] CProjectileComponent (RTTI vftable 0x141C3CE18; type hash 0x00ADA7CE). RDX=origin float[3], R8=destination float[3]. Existing SilentAimbot Hook1 AOB matches 0x1402B9FF4, not its stale fallback/comment RVA. Caller-local destination and network launch payload are separate from this callee's R8 register.
static_assert(sizeof(kEndpoint1Pattern) == sizeof(kEndpointMask) - 1, "AOB/mask length mismatch");
static_assert(sizeof(kEndpoint2Pattern) == sizeof(kEndpointMask) - 1, "AOB/mask length mismatch");
static_assert(sizeof(kScopeMask) == sizeof(kScopePattern) + 0x01,
              "Scope signature length");
static_assert(sizeof(kEndpointMask) == sizeof(kEndpoint1Pattern) + 0x01 &&
              sizeof(kEndpoint1Pattern) == sizeof(kEndpoint2Pattern),
              "Endpoint signature length");

static uintptr_t g_ModuleBase = 0x00;
static uintptr_t g_ScopeAddress = 0x00;
static uintptr_t g_EndpointAddress[2] = {};
static LPVOID g_EndpointBridge[2] = {};
static bool g_Installed = false;
// Retained across disable/re-enable, like the detour code/trampolines.
// Never free TLS while a native launch may still have a scope on its stack.
static DWORD g_LaunchTls = TLS_OUT_OF_INDEXES;

float SilentAimbot::g_silentFov = 360.0f;
int SilentAimbot::g_silentBoneIndex = 0x00;
bool SilentAimbot::g_silentAutoSelectBone = true;
int SilentAimbot::g_silentCrosshairStyle = SilentAimbot::CrosshairModern;
bool SilentAimbot::isEnabled = false;
float SilentAimbot::g_targetHeadPos[3] = {};
float SilentAimbot::g_localPos[3] = {};
bool SilentAimbot::g_hasTarget = false;
float SilentAimbot::g_bestHeadScreen[2] = {};
bool SilentAimbot::g_hasBestForRender = false;
bool SilentAimbot::g_targetIsAlive = false;
volatile int64_t SilentAimbot::g_frameTick = 0x00;
volatile int64_t SilentAimbot::g_targetSetTick = 0x00;

static SRWLOCK g_AutoFireLock = SRWLOCK_INIT;
static SilentAimbot::AutoFireTarget g_AutoFireTarget = {};
static volatile LONG g_AutoFireHooksReady = 0x00;
static volatile LONG g_LaunchGeneration = 0x00;

struct ShotSelection
{
    uintptr_t owner;
    float position[3];
    ULONGLONG sampledAtMs;
};

static ShotSelection g_ShotSelection = {};

struct ShotSnapshot
{
    LONG generation;
    uintptr_t owner;
    uintptr_t weapon;
    const float *originAddress;
    float origin[3];
    float endpoint[3];
};

struct LaunchScope
{
    ShotSnapshot shot;
    bool valid;
};

static bool HooksReady()
{
    return InterlockedCompareExchange(&g_AutoFireHooksReady, 0x00, 0x00) != 0x00;
}

static LONG LaunchGeneration()
{
    return InterlockedCompareExchange(&g_LaunchGeneration, 0x00, 0x00);
}

static bool FinitePosition(const float position[3])
{
    return position && isfinite(position[0x00]) && isfinite(position[1]) &&
           isfinite(position[2]);
}

static uintptr_t ReadLocalActor()
{
    const uintptr_t yaw = Memory::ResolveAddress(FPS_YAW_EXPR);
    return yaw >= 0x6C ? yaw - 0x6C : 0x00;
}

static bool IsLocalLaunch(uintptr_t weapon, uintptr_t owner)
{
    uintptr_t weaponOwner = 0x00, weaponManager = 0x00, managerOwner = 0x00;
    return owner && weapon && weapon <= UINTPTR_MAX - 0x650 &&
           ReadLocalActor() == owner &&
           Memory::SafeReadPtr(weapon + 0x648, weaponOwner) && weaponOwner == owner &&
           Memory::SafeReadPtr(weapon + 0x650, weaponManager) && weaponManager &&
           weaponManager <= UINTPTR_MAX - 0x90 &&
           Memory::SafeReadPtr(weaponManager + 0x90, managerOwner) &&
           managerOwner == owner;
}

static void StoreTargetPos(const float pos[3])
{
    CopyMemory(SilentAimbot::g_targetHeadPos, pos,
               sizeof(SilentAimbot::g_targetHeadPos));
    SilentAimbot::g_targetSetTick = SilentAimbot::g_frameTick;
    SilentAimbot::g_hasTarget = true;
}

// Call only with g_AutoFireLock held exclusively.
static void StoreShotSelection(uintptr_t owner, const float pos[3],
                               ULONGLONG sampledAtMs)
{
    g_ShotSelection = {};
    if (owner && FinitePosition(pos))
    {
        g_ShotSelection.owner = owner;
        CopyMemory(g_ShotSelection.position, pos, sizeof(g_ShotSelection.position));
        g_ShotSelection.sampledAtMs = sampledAtMs;
    }
}

static void SetSelectedTarget(uintptr_t actor, uintptr_t owner,
                              const float pos[3], bool alive)
{
    if (!FinitePosition(pos))
    {
        SilentAimbot::ClearTarget();
        return;
    }
    const ULONGLONG now = GetTickCount64();
    SilentAimbot::AutoFireTarget target = {};
    if (alive && actor && owner)
    {
        target.actor = actor;
        target.owner = owner;
        CopyMemory(target.position, pos, sizeof(target.position));
        target.sampledAtMs = now;
    }
    AcquireSRWLockExclusive(&g_AutoFireLock);
    StoreTargetPos(pos);
    StoreShotSelection(actor ? owner : 0x00, pos, now);
    SilentAimbot::g_targetIsAlive = alive;
    g_AutoFireTarget = target;
    ReleaseSRWLockExclusive(&g_AutoFireLock);
}

void SilentAimbot::SetTargetPos(const float pos[3])
{
    if (!FinitePosition(pos))
    {
        ClearTarget();
        return;
    }
    const uintptr_t owner = ReadLocalActor();
    const ULONGLONG now = GetTickCount64();
    AcquireSRWLockExclusive(&g_AutoFireLock);
    // Position-only callers still do not acquire AutoTrigger's actor/LOS contract.
    g_AutoFireTarget = {};
    g_targetIsAlive = false;
    StoreTargetPos(pos);
    StoreShotSelection(owner, pos, now);
    ReleaseSRWLockExclusive(&g_AutoFireLock);
}

void SilentAimbot::ClearTarget()
{
    AcquireSRWLockExclusive(&g_AutoFireLock);
    g_hasTarget = false;
    g_targetIsAlive = false;
    g_AutoFireTarget = {};
    g_ShotSelection = {};
    ReleaseSRWLockExclusive(&g_AutoFireLock);
}

bool SilentAimbot::GetAutoFireTarget(AutoFireTarget &target)
{
    target = {};
    if (!HooksReady() || !TryAcquireSRWLockShared(&g_AutoFireLock))
        return false;
    target = g_AutoFireTarget;
    ReleaseSRWLockShared(&g_AutoFireLock);
    const ULONGLONG now = GetTickCount64();
    return HooksReady() && target.actor && target.owner && target.sampledAtMs &&
           now >= target.sampledAtMs && now - target.sampledAtMs <= 250;
}

void SilentAimbot::SetLocalPos(const float pos[3])
{
    CopyMemory(g_localPos, pos, sizeof(g_localPos));
}

static bool CaptureShot(uintptr_t owner, uintptr_t weapon,
                        const float *origin, ShotSnapshot &shot)
{
    shot = {};
    if (!HooksReady() || !IsLocalLaunch(weapon, owner))
        return false;
    const LONG generation = LaunchGeneration();
    ShotSelection selection = {};
    if (!TryAcquireSRWLockShared(&g_AutoFireLock))
        return false;
    selection = g_ShotSelection;
    ReleaseSRWLockShared(&g_AutoFireLock);
    const ULONGLONG now = GetTickCount64();
    if (!HooksReady() || generation != LaunchGeneration() ||
        selection.owner != owner || !selection.sampledAtMs ||
        now < selection.sampledAtMs || now - selection.sampledAtMs > 250 ||
        !FinitePosition(selection.position) ||
        Memory::ReadMemoryBlock(reinterpret_cast<uintptr_t>(origin), shot.origin,
                                sizeof(shot.origin)) != sizeof(shot.origin) ||
        !FinitePosition(shot.origin))
        return false;
    const float dx = selection.position[0x00] - shot.origin[0x00];
    const float dy = selection.position[1] - shot.origin[1];
    const float dz = selection.position[2] - shot.origin[2];
    const float distanceSquared = dx * dx + dy * dy + dz * dz;
    if (!isfinite(distanceSquared) || distanceSquared <= 0.00000001f)
        return false;
    shot.generation = generation;
    shot.owner = owner;
    shot.weapon = weapon;
    shot.originAddress = origin;
    CopyMemory(shot.endpoint, selection.position, sizeof(shot.endpoint));
    return true;
}

// Win64 contract verified in the launch caller/body: first four pointer-sized
// arguments use RCX/RDX/R8/R9; arguments 9/10/11/20/21 are stack floats.
// Each remaining argument retains its original stack slot and required width.
// The original return contract uses AL; no success interpretation is added.
using LaunchFn = unsigned char (__fastcall *)(
    uintptr_t, uintptr_t, const float *, const float *, uintptr_t, int, int,
    uintptr_t, float, float, float, uintptr_t, uintptr_t, int, uintptr_t,
    uintptr_t, unsigned char, uintptr_t, unsigned char, float, float, uintptr_t,
    uintptr_t *, uintptr_t *);

static unsigned char __fastcall LaunchHook(
    uintptr_t owner, uintptr_t weapon, const float *origin,
    const float *endpoint, uintptr_t p5, int p6, int p7, uintptr_t p8,
    float p9, float p10, float p11, uintptr_t p12, uintptr_t p13, int p14,
    uintptr_t p15, uintptr_t p16, unsigned char p17, uintptr_t p18,
    unsigned char p19, float p20, float p21, uintptr_t p22,
    uintptr_t *p23, uintptr_t *p24)
{
    const DWORD incomingError = GetLastError();
    const LaunchFn original = reinterpret_cast<LaunchFn>(g_Detours[0x00].trampoline);
    LaunchScope scope = {};
    // Snapshot exactly once for this dispatcher invocation, before its pellet loop.
    scope.valid = CaptureShot(owner, weapon, origin, scope.shot);
    LPVOID previous = TlsGetValue(g_LaunchTls);
    // Publish even an invalid scope: nested foreign launches must mask their parent.
    const BOOL published = TlsSetValue(g_LaunchTls, &scope);
    if (!published)
        InterlockedExchange(&g_AutoFireHooksReady, 0x00);
    unsigned char result = 0x00;
    SetLastError(incomingError);
    __try
    {
        result = original(owner, weapon, origin, endpoint, p5, p6, p7, p8, p9,
                          p10, p11, p12, p13, p14, p15, p16, p17, p18, p19,
                          p20, p21, p22, p23, p24);
    } __finally
    {
        const DWORD nativeError = GetLastError();
        // Also runs if the original unwinds through SEH; no stack scope may escape.
        if (published && !TlsSetValue(g_LaunchTls, previous))
            InterlockedExchange(&g_AutoFireHooksReady, 0x00);
        SetLastError(nativeError);
    }
    return result;
}

static void ApplyShotEndpointGuarded(uintptr_t weapon, const float *origin,
                                     float *endpoint, uintptr_t owner)
{
    if (!HooksReady())
        return;
    const LaunchScope *scope =
            static_cast<const LaunchScope *>(TlsGetValue(g_LaunchTls));
    if (!scope || !scope->valid || scope->shot.generation != LaunchGeneration() ||
        scope->shot.owner != owner ||
        scope->shot.weapon != weapon || scope->shot.originAddress != origin ||
        !IsLocalLaunch(weapon, owner))
        return;
    float currentOrigin[3] = {};
    if (Memory::ReadMemoryBlock(reinterpret_cast<uintptr_t>(origin), currentOrigin,
                                sizeof(currentOrigin)) != sizeof(currentOrigin) ||
        memcmp(currentOrigin, scope->shot.origin, sizeof(currentOrigin)) != 0x00)
        return;
    // Endpoint is the verified caller's own rbp+0x98 stack float[3], not a
    // callee-only replacement pointer. Fire and the later full packet read it.
    // The scope snapshot never points at the mutable render target array.
    CopyMemory(endpoint, scope->shot.endpoint, sizeof(scope->shot.endpoint));
}

static void __fastcall ApplyShotEndpoint(uintptr_t weapon, const float *origin,
                                         float *endpoint, uintptr_t owner)
{
    const DWORD error = GetLastError();
    // Contain faults inside the compiled callback, not across generated code
    // (which deliberately has no exception-unwind table).
    __try
    {
        ApplyShotEndpointGuarded(weapon, origin, endpoint, owner);
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        // A mismatched/stale native context is left to its original game path.
    }
    SetLastError(error);
}

struct BridgeWriter
{
    BYTE *code;
    SIZE_T used;
    bool ok;

    void Bytes(const BYTE *data, SIZE_T size)
    {
        if (!ok || used > kBridgeCapacity || size > kBridgeCapacity - used)
        {
            ok = false;
            return;
        }
        CopyMemory(code + used, data, size);
        used += size;
    }
};

static SIZE_T BuildEndpointBridge(BYTE *code, uintptr_t returnAddress)
{
    BridgeWriter writer = {code, 0x00, true};
    // Native dispatcher RSP is 16-byte aligned at each verified call site.
    // RFLAGS + seven volatile GPRs = 0x40; local frame = 0x80:
    // shadow space [0x00,0x20), XMM0..5 [0x20,0x80).
    static const BYTE save[] = {
        0x9C, 0x50, 0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53,
        0x48, 0x81, 0xEC, 0x80, 0x00, 0x00, 0x00
    };
    writer.Bytes(save, sizeof(save));
    for (BYTE reg = 0x00; reg < 0x06; ++reg)
    {
        const BYTE saveXmm[] = {
            0xF3, 0x0F, 0x7F, static_cast<BYTE>(0x44 + reg * 0x08),
            0x24, static_cast<BYTE>(0x20 + reg * 0x10)
        };
        writer.Bytes(saveXmm, sizeof(saveXmm));
    }
    // RCX=weapon (R14), RDX=origin (R15), R8=caller final endpoint.
    // R9=owner stored at native RSP+0x20, now bridge RSP+0xE0.
    static const BYTE arguments[] = {
        0x49, 0x8B, 0xCE, 0x49, 0x8B, 0xD7,
        0x4C, 0x8D, 0x85, 0x98, 0x00, 0x00, 0x00,
        0x4C, 0x8B, 0x8C, 0x24, 0xE0, 0x00, 0x00, 0x00,
        0x48, 0xB8
    };
    writer.Bytes(arguments, sizeof(arguments));
    const uintptr_t callback = reinterpret_cast<uintptr_t>(&ApplyShotEndpoint);
    writer.Bytes(reinterpret_cast<const BYTE *>(&callback), sizeof(callback));
    static const BYTE call[] = {0xFF, 0xD0};
    writer.Bytes(call, sizeof(call));
    for (BYTE reg = 0x00; reg < 0x06; ++reg)
    {
        const BYTE loadXmm[] = {
            0xF3, 0x0F, 0x6F, static_cast<BYTE>(0x44 + reg * 0x08),
            0x24, static_cast<BYTE>(0x20 + reg * 0x10)
        };
        writer.Bytes(loadXmm, sizeof(loadXmm));
    }
    static const BYTE restore[] = {
        0x48, 0x81, 0xC4, 0x80, 0x00, 0x00, 0x00,
        0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0x58, 0x9D,
        // Replay exactly the stolen LEA. Do not replace R8 with global storage.
        0x4C, 0x8D, 0x85, 0x98, 0x00, 0x00, 0x00, 0xE9
    };
    writer.Bytes(restore, sizeof(restore));
    if (!writer.ok)
        return 0x00;
    const int64_t relative = static_cast<int64_t>(returnAddress) -
                             static_cast<int64_t>(reinterpret_cast<uintptr_t>(code) + writer.used + 0x04);
    if (relative < INT32_MIN || relative > INT32_MAX)
        return 0x00;
    const int32_t jump = static_cast<int32_t>(relative);
    writer.Bytes(reinterpret_cast<const BYTE *>(&jump), sizeof(jump));
    return writer.ok ? writer.used : 0x00;
}

static bool ResolveLaunchSites()
{
    const uintptr_t base = Memory::GetModuleBase(GAME_MODULE);
    if (!base || (g_ModuleBase && g_ModuleBase != base))
        return false;
    if (g_ScopeAddress && g_EndpointAddress[0x00] && g_EndpointAddress[1])
        return true;
    const uintptr_t scope =
            Memory::FindUniquePattern(GAME_MODULE, kScopePattern, kScopeMask);
    const uintptr_t first =
            Memory::FindUniquePattern(GAME_MODULE, kEndpoint1Pattern, kEndpointMask);
    const uintptr_t second =
            Memory::FindUniquePattern(GAME_MODULE, kEndpoint2Pattern, kEndpointMask);
    // This signature contract includes the exact frame layout. No stale RVA
    // fallback and no hook in a different function with a coincidental LEA.
    if (!scope || !first || !second || first <= scope || second <= first ||
        first - scope >= 0x1500 || second - scope >= 0x1500)
    {
        SetLastError(ERROR_NOT_FOUND);
        return false;
    }
    g_ModuleBase = base;
    g_ScopeAddress = scope;
    g_EndpointAddress[0x00] = first + 0x03;
    g_EndpointAddress[1] = second + 0x03;
    return true;
}

static bool PrepareEndpointBridge(SIZE_T index)
{
    if (g_Detours[index + 0x01].created)
        return true; // Published bridges remain immutable and retained.
    if (!g_EndpointBridge[index])
        g_EndpointBridge[index] = Memory::AllocateNear(g_EndpointAddress[index]);
    if (!g_EndpointBridge[index])
        return false;
    DWORD old = 0x00;
    if (!VirtualProtect(g_EndpointBridge[index], kBridgeCapacity,
                        PAGE_READWRITE, &old))
        return false;
    const SIZE_T size = BuildEndpointBridge(
        static_cast<BYTE *>(g_EndpointBridge[index]),
        g_EndpointAddress[index] + kEndpointSpan);
    DWORD ignored = 0x00;
    const BOOL protectedCode = VirtualProtect(
        g_EndpointBridge[index], kBridgeCapacity, PAGE_EXECUTE_READ, &ignored);
    if (!size || !protectedCode)
    {
        if (!size) SetLastError(ERROR_INVALID_DATA);
        return false;
    }
    return FlushInstructionCache(GetCurrentProcess(), g_EndpointBridge[index],
                                 size) != FALSE;
}

static BOOL DisableLaunchDetours()
{
    BOOL ok = TRUE;
    DWORD firstError = ERROR_SUCCESS;
    // Close entry first. Existing scopes/stubs retain all their storage.
    for (SIZE_T i = 0x00; i < 0x03; ++i)
    {
        if (!RetainedDetourDisable(&g_Detours[i]))
        {
            if (ok) firstError = GetLastError();
            ok = FALSE;
        }
    }
    if (!ok) SetLastError(firstError);
    return ok;
}

static void InstallLocked()
{
    if (g_Installed && HooksReady())
        return;
    InterlockedExchange(&g_AutoFireHooksReady, 0x00);
    InterlockedIncrement(&g_LaunchGeneration);
    SilentAimbot::ClearTarget();
    if (!ResolveLaunchSites())
        return;
    if (g_LaunchTls == TLS_OUT_OF_INDEXES)
    {
        g_LaunchTls = TlsAlloc();
        if (g_LaunchTls == TLS_OUT_OF_INDEXES)
            return;
    }
    if (!PrepareEndpointBridge(0x00) || !PrepareEndpointBridge(0x01))
        return;
    // Scope is enabled last, after both post-spread endpoints are ready.
    if (!RetainedDetourEnable(&g_Detours[1], g_EndpointAddress[0x00],
                              g_EndpointBridge[0x00], kEndpointSpan) ||
        !RetainedDetourEnable(&g_Detours[2], g_EndpointAddress[1],
                              g_EndpointBridge[1], kEndpointSpan) ||
        !RetainedDetourEnable(&g_Detours[0x00], g_ScopeAddress,
                              reinterpret_cast<void *>(&LaunchHook), kScopeSpan))
    {
        const DWORD error = GetLastError();
        DisableLaunchDetours();
        SetLastError(error);
        return;
    }
    g_Installed = true;
    SilentAimbot::isEnabled = true;
    InterlockedExchange(&g_AutoFireHooksReady, 0x01);
}

static void UninstallLocked()
{
    InterlockedExchange(&g_AutoFireHooksReady, 0x00);
    SilentAimbot::isEnabled = false;
    InterlockedIncrement(&g_LaunchGeneration);
    SilentAimbot::ClearTarget();
    if (!DisableLaunchDetours())
        return;
    g_Installed = false;
}

void SilentAimbot::Run()
{
    InterlockedIncrement64(&g_frameTick);
    g_targetIsAlive = false;

    if (!isEnabled || !GetViewMatrix())
    {
        g_hasBestForRender = false;
        ClearTarget();
        return;
    }

    PlayerQueryContext context = {};
    const int playerCount = GetSilentTargetPlayers(g_players, 128, context, PlayerNeedBones);
    if (playerCount <= 0x00)
    {
        ClearTarget();
        g_hasBestForRender = false;
        return;
    }
    const int localTeam = static_cast<int>(context.localTeam);
    float localPos[3];
    memcpy(localPos, context.localPosition, sizeof(localPos));
    localPos[2] += 1.6f;
    SetLocalPos(localPos);
    // Silent-only usage must initialize LOS even when normal Aimbot is disabled.
    ObstacleDetection::Install();

    // forward 用 w 行 [VM3,VM7,VM11]（纯前向量），不能用 clip.z 行 [VM2,VM6,VM10]
    //（混入投影平移，会把相机位置掺进 dot、导致选「距离近」而非「离准星近」）。
    float forward[3] = {ViewMatrix[3], ViewMatrix[7], ViewMatrix[11]};

    float halfFovRad = (g_silentFov * 0.5f) * (PI / 180.0f);
    float cosHalfFov = cosf(halfFovRad);

    if (!g_silentAutoSelectBone)
    {
        if (g_silentBoneIndex < 0 || g_silentBoneIndex >= KNOWN_BONE_COUNT)
        {
            ClearTarget();
            g_hasBestForRender = false;
            return;
        }
    }

    if (g_silentAutoSelectBone)
    {
        const PlayerInfo *bestPlayer = nullptr;
        const BoneInfo *bestBone = nullptr;
        float bestDot = cosHalfFov;

        // If TeleportToHead has a specific enemy selected, ONLY target that one
        const bool teleportSingleTarget =
                !context.campaign && TeleportToHead::g_selectedEnemyIndex >= 0 &&
                TeleportToHead::g_selectedTargetAddr != 0x00;

        for (int pi = 0; pi < playerCount; pi++)
        {
            const PlayerInfo &p = g_players[pi];
            if (!p.isValid || !isfinite(p.HP))
                continue;
            if (!teleportSingleTarget && !IsFeaturePlayerAlive(p))
                continue;
            if (p.Team == localTeam && !p.nativeHostileOverride)
                continue;

            // In single-target mode, only process the selected enemy
            if (teleportSingleTarget &&
                p.addr_playerCompPtr != TeleportToHead::g_selectedTargetAddr)
                continue;

            for (int bj = 0; bj < p.boneCount; bj++)
            {
                const BoneInfo &b = p.bones[bj];
                float dx = b.x - localPos[0];
                float dy = b.y - localPos[1];
                float dz = b.z - localPos[2];
                float dist = sqrtf(dx * dx + dy * dy + dz * dz);

                if (!isfinite(dist) || dist <= 0.0001f)
                    continue;
                float invDist = 1.0f / dist;
                float dot = (dx * invDist) * forward[0] + (dy * invDist) * forward[1] +
                            (dz * invDist) * forward[2];
                // In single-target mode, skip FOV check (always lock the target)
                if (!teleportSingleTarget && dot < bestDot)
                    continue;

                const float bonePos3[3] = {b.x, b.y, b.z};
                if (!ObstacleDetection::HasLineOfSight(localPos, bonePos3))
                    continue;

                bestDot = dot;
                bestPlayer = &p;
                bestBone = &b;
            }
        }

        if (bestBone)
        {
            const bool alive = IsFeaturePlayerAlive(*bestPlayer);
            if (!teleportSingleTarget && !alive)
            {
                ClearTarget();
                g_hasBestForRender = false;
                return;
            }
            float tgt[3] = {bestBone->x, bestBone->y, bestBone->z};
            SetSelectedTarget(bestPlayer->addr_playerCompPtr, context.localActor,
                              tgt, alive);
            float sx, sy;
            if (WorldToScreen(bestBone->x, bestBone->y, bestBone->z, sx, sy))
            {
                g_bestHeadScreen[0] = sx;
                g_bestHeadScreen[1] = sy;
                g_hasBestForRender = true;
            } else
            {
                g_hasBestForRender = false;
            }
            return;
        }
    } else
    {
        const char *targetBoneName = KNOWN_BONE_NAMES[g_silentBoneIndex];

        const bool teleportSingleTarget =
                !context.campaign && TeleportToHead::g_selectedEnemyIndex >= 0 &&
                TeleportToHead::g_selectedTargetAddr != 0x00;

        for (int pi = 0; pi < playerCount; pi++)
        {
            const PlayerInfo &p = g_players[pi];
            if (!p.isValid || !isfinite(p.HP))
                continue;
            if (!teleportSingleTarget && !IsFeaturePlayerAlive(p))
                continue;
            if (p.Team == localTeam && !p.nativeHostileOverride)
                continue;

            if (teleportSingleTarget &&
                p.addr_playerCompPtr != TeleportToHead::g_selectedTargetAddr)
                continue;

            const BoneInfo *targetBone = nullptr;
            for (int bj = 0; bj < p.boneCount; bj++)
            {
                if (strcmp(p.bones[bj].boneName, targetBoneName) == 0)
                {
                    targetBone = &p.bones[bj];
                    break;
                }
            }
            if (!targetBone)
                continue;

            float dx = targetBone->x - localPos[0];
            float dy = targetBone->y - localPos[1];
            float dz = targetBone->z - localPos[2];
            float dist = sqrtf(dx * dx + dy * dy + dz * dz);

            if (!isfinite(dist) || dist <= 0.0001f)
                continue;
            float invDist = 1.0f / dist;
            float dot = (dx * invDist) * forward[0] + (dy * invDist) * forward[1] +
                        (dz * invDist) * forward[2];
            if (!teleportSingleTarget && dot < cosHalfFov)
                continue;

            const float bonePos3[3] = {targetBone->x, targetBone->y, targetBone->z};

            if (!ObstacleDetection::HasLineOfSight(localPos, bonePos3))
                continue;

            const bool alive = IsFeaturePlayerAlive(p);
            if (!teleportSingleTarget && !alive)
                continue;
            float tgt[3] = {targetBone->x, targetBone->y, targetBone->z};
            SetSelectedTarget(p.addr_playerCompPtr, context.localActor, tgt,
                              alive);

            float sx, sy;
            if (WorldToScreen(targetBone->x, targetBone->y, targetBone->z, sx, sy))
            {
                g_bestHeadScreen[0] = sx;
                g_bestHeadScreen[1] = sy;
                g_hasBestForRender = true;
            } else
            {
                g_hasBestForRender = false;
            }

            return;
        }
    }

    ClearTarget();
    g_hasBestForRender = false;
}

void SilentAimbot::RenderCrosshair()
{
    if (!isEnabled || !g_hasBestForRender ||
        !MultiplayerMatch::AllowsCampaignOrActiveMatch(true))
        return;

    const float sx = g_bestHeadScreen[0];
    const float sy = g_bestHeadScreen[1];

    ImGuiIO &io = ImGui::GetIO();
    if (sx < -50.0f || sx > io.DisplaySize.x + 50.0f || sy < -50.0f ||
        sy > io.DisplaySize.y + 50.0f)
        return;

    const float time = ImGui::GetTime();
    const float pulse = (sinf(time * 3.5f) + 1.0f) * 0.5f;
    const float rot = time * 2.0f;

    if (!MultiplayerMatch::AllowsCampaignOrActiveMatch())
        return;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 center(sx, sy);

    auto cyan = [](float a) -> ImU32
    {
        return IM_COL32(0, 210, 235, static_cast<int>(a * 255));
    };
    auto white = [](float a) -> ImU32
    {
        return IM_COL32(255, 255, 255, static_cast<int>(a * 255));
    };

    int style = g_silentCrosshairStyle;
    if (style < 0 || style >= CrosshairStyleCount)
        style = CrosshairModern;

    switch (style)
    {
        case CrosshairModern:
        {
            constexpr float R = 16.0f;
            {
                const float glow = 0.28f + 0.22f * pulse;
                dl->AddCircle(center, R * 1.45f, cyan(glow * 0.35f), 0, 3.0f);
                dl->AddCircle(center, R * 1.20f, cyan(glow * 0.55f), 0, 2.0f);
            }
            {
                const float ringAlpha = 0.55f + 0.35f * pulse;
                dl->AddCircle(center, R, cyan(ringAlpha), 64, 1.5f);
            }
            {
                constexpr float arcR = R * 0.72f;
                constexpr int segs = 48;
                constexpr int gap = 4;
                for (int k = 0; k < 4; ++k)
                {
                    const float base = rot * 0.6f + k * (2.0f * PI / 4);
                    for (int i = 0; i < gap; ++i)
                    {
                        const float a1 = base + i * (2.0f * PI / segs);
                        const float a2 = base + (i + 1) * (2.0f * PI / segs);
                        ImVec2 p1(center.x + arcR * cosf(a1), center.y + arcR * sinf(a1));
                        ImVec2 p2(center.x + arcR * cosf(a2), center.y + arcR * sinf(a2));
                        dl->AddLine(p1, p2, white(0.85f), 1.6f);
                    }
                }
            }
            {
                constexpr float inner = R * 0.38f;
                constexpr float outer = R * 0.60f;
                const ImU32 tickCol = white(0.95f);
                dl->AddLine(ImVec2(center.x, center.y - outer),
                            ImVec2(center.x, center.y - inner), tickCol, 1.8f);
                dl->AddLine(ImVec2(center.x, center.y + inner),
                            ImVec2(center.x, center.y + outer), tickCol, 1.8f);
                dl->AddLine(ImVec2(center.x - outer, center.y),
                            ImVec2(center.x - inner, center.y), tickCol, 1.8f);
                dl->AddLine(ImVec2(center.x + inner, center.y),
                            ImVec2(center.x + outer, center.y), tickCol, 1.8f);
            }
            {
                dl->AddCircleFilled(center, 2.6f, cyan(0.95f));
                dl->AddCircleFilled(center, 1.1f, white(1.0f));
            }
            break;
        }

        case CrosshairHolo:
        {
            constexpr float R = 18.0f;
            dl->AddCircle(center, R * 1.6f, cyan(0.15f + 0.15f * pulse), 0, 4.0f);
            dl->AddCircle(center, R * 1.35f, cyan(0.25f + 0.15f * pulse), 0, 2.5f);
            dl->AddCircle(center, R, cyan(0.8f), 96, 1.4f);
            constexpr float arcR = R * 0.86f;
            constexpr int segs = 64;
            constexpr int gap = 10;
            for (int k = 0; k < 3; ++k)
            {
                const float base = rot * 1.1f + k * (2.0f * PI / 3);
                for (int i = 0; i < gap; ++i)
                {
                    const float a1 = base + i * (2.0f * PI / segs);
                    const float a2 = base + (i + 1) * (2.0f * PI / segs);
                    dl->AddLine(ImVec2(center.x + arcR * cosf(a1), center.y + arcR * sinf(a1)),
                                ImVec2(center.x + arcR * cosf(a2), center.y + arcR * sinf(a2)),
                                white(0.7f), 2.2f);
                }
            }
            constexpr float arcR2 = R * 0.60f;
            for (int k = 0; k < 3; ++k)
            {
                const float base = -rot * 0.9f + k * (2.0f * PI / 3);
                for (int i = 0; i < 5; ++i)
                {
                    const float a1 = base + i * (2.0f * PI / segs);
                    const float a2 = base + (i + 1) * (2.0f * PI / segs);
                    dl->AddLine(ImVec2(center.x + arcR2 * cosf(a1), center.y + arcR2 * sinf(a1)),
                                ImVec2(center.x + arcR2 * cosf(a2), center.y + arcR2 * sinf(a2)),
                                cyan(0.6f), 1.6f);
                }
            }
            for (int k = 0; k < 12; ++k)
            {
                const float a = k * (2.0f * PI / 12);
                const float r1 = R * 1.10f;
                const float r2 = R * 1.18f;
                dl->AddLine(ImVec2(center.x + r1 * cosf(a), center.y + r1 * sinf(a)),
                            ImVec2(center.x + r2 * cosf(a), center.y + r2 * sinf(a)),
                            white(0.4f), 1.2f);
            }
            dl->AddCircleFilled(center, 3.2f, cyan(0.9f));
            dl->AddCircleFilled(center, 1.4f, white(1.0f));
            break;
        }

        case CrosshairHex:
        {
            constexpr float R = 17.0f;
            auto hexPt = [&](float r, float a0, int i) -> ImVec2
            {
                const float a = a0 + i * (2.0f * PI / 6);
                return ImVec2(center.x + r * cosf(a), center.y + r * sinf(a));
            };
            for (int i = 0; i < 6; ++i)
            {
                dl->AddLine(hexPt(R, 0.0f, i), hexPt(R, 0.0f, i + 1), cyan(0.85f), 1.8f);
            }
            const float innerR = R * 0.62f;
            const float a0 = rot * 0.5f;
            for (int i = 0; i < 6; ++i)
            {
                dl->AddLine(hexPt(innerR, a0, i), hexPt(innerR, a0, i + 1), white(0.65f), 1.4f);
            }
            for (int i = 0; i < 6; ++i)
            {
                const ImVec2 p = hexPt(R, 0.0f, i);
                dl->AddCircleFilled(p, 2.0f + 0.8f * pulse, cyan(0.95f));
            }
            dl->AddCircleFilled(center, 2.6f, cyan(0.9f));
            dl->AddCircleFilled(center, 1.1f, white(1.0f));
            break;
        }

        case CrosshairPulse:
        {
            constexpr float R = 16.0f;
            {
                const float wave = R * (0.6f + 0.5f * pulse);
                dl->AddCircle(center, wave, cyan(0.5f * (1.0f - pulse)), 64, 2.0f);
                dl->AddCircle(center, wave * 0.8f, cyan(0.3f * (1.0f - pulse)), 64, 3.0f);
            }
            {
                const float len = R * (1.0f + 0.2f * pulse);
                const ImU32 col = white(0.95f);
                const ImU32 tip = cyan(0.95f);
                dl->AddLine(ImVec2(center.x, center.y - len), ImVec2(center.x, center.y - 4.0f), col, 2.0f);
                dl->AddLine(ImVec2(center.x, center.y + 4.0f), ImVec2(center.x, center.y + len), col, 2.0f);
                dl->AddLine(ImVec2(center.x - len, center.y), ImVec2(center.x - 4.0f, center.y), col, 2.0f);
                dl->AddLine(ImVec2(center.x + 4.0f, center.y), ImVec2(center.x + len, center.y), col, 2.0f);
                dl->AddCircleFilled(ImVec2(center.x, center.y - len), 2.2f, tip);
                dl->AddCircleFilled(ImVec2(center.x, center.y + len), 2.2f, tip);
                dl->AddCircleFilled(ImVec2(center.x - len, center.y), 2.2f, tip);
                dl->AddCircleFilled(ImVec2(center.x + len, center.y), 2.2f, tip);
            }
            dl->AddCircleFilled(center, 3.0f + 1.5f * pulse, cyan(0.9f));
            dl->AddCircleFilled(center, 1.5f, white(1.0f));
            break;
        }

        case CrosshairScope:
        {
            constexpr float R = 20.0f;
            dl->AddCircle(center, R, cyan(0.85f), 96, 1.6f);
            dl->AddCircle(center, R * 1.08f, white(0.4f), 96, 1.0f);
            for (int k = 0; k < 8; ++k)
            {
                const float a = k * (2.0f * PI / 8);
                const bool major = (k % 2 == 0);
                const float r1 = major ? R * 0.72f : R * 0.82f;
                const float r2 = R;
                dl->AddLine(ImVec2(center.x + r1 * cosf(a), center.y + r1 * sinf(a)),
                            ImVec2(center.x + r2 * cosf(a), center.y + r2 * sinf(a)),
                            white(major ? 0.8f : 0.5f), major ? 1.8f : 1.2f);
            }
            const float d = 6.0f;
            const float a0 = rot * 0.8f;
            for (int i = 0; i < 4; ++i)
            {
                const float a = a0 + i * (2.0f * PI / 4);
                const ImVec2 p1(center.x + d * cosf(a), center.y + d * sinf(a));
                const float a2 = a0 + (i + 1) * (2.0f * PI / 4);
                const ImVec2 p2(center.x + d * cosf(a2), center.y + d * sinf(a2));
                dl->AddLine(p1, p2, cyan(0.9f), 1.8f);
            }
            dl->AddCircleFilled(center, 1.6f, white(1.0f));
            break;
        }

        case CrosshairLaserTri:
        {
            constexpr float R = 16.0f;
            const float a0 = rot * 0.4f;
            for (int i = 0; i < 3; ++i)
            {
                const float a1 = a0 + i * (2.0f * PI / 3);
                const float a2 = a0 + (i + 1) * (2.0f * PI / 3);
                dl->AddLine(ImVec2(center.x + R * cosf(a1), center.y + R * sinf(a1)),
                            ImVec2(center.x + R * cosf(a2), center.y + R * sinf(a2)),
                            cyan(0.7f), 1.6f);
            }
            const float gap = 5.0f;
            for (int i = 0; i < 3; ++i)
            {
                const float a = a0 + i * (2.0f * PI / 3);
                const ImVec2 outer(center.x + (R + 6.0f) * cosf(a), center.y + (R + 6.0f) * sinf(a));
                const ImVec2 inner(center.x + gap * cosf(a), center.y + gap * sinf(a));
                dl->AddLine(outer, inner, white(0.9f), 2.0f);
            }
            dl->AddCircleFilled(center, 2.4f + 0.5f * pulse, cyan(1.0f));
            dl->AddCircleFilled(center, 1.0f, white(1.0f));
            break;
        }

        case CrosshairBoxTrack:
        {
            const float half = 14.0f + 2.0f * pulse;
            const ImU32 box = cyan(0.85f);
            const ImU32 node = white(0.95f);
            dl->AddLine(ImVec2(center.x - half, center.y - half), ImVec2(center.x + half, center.y - half), box, 1.6f);
            dl->AddLine(ImVec2(center.x + half, center.y - half), ImVec2(center.x + half, center.y + half), box, 1.6f);
            dl->AddLine(ImVec2(center.x + half, center.y + half), ImVec2(center.x - half, center.y + half), box, 1.6f);
            dl->AddLine(ImVec2(center.x - half, center.y + half), ImVec2(center.x - half, center.y - half), box, 1.6f);
            const float nodeR = 3.0f;
            dl->AddCircleFilled(ImVec2(center.x - half, center.y - half), nodeR, node);
            dl->AddCircleFilled(ImVec2(center.x + half, center.y - half), nodeR, node);
            dl->AddCircleFilled(ImVec2(center.x + half, center.y + half), nodeR, node);
            dl->AddCircleFilled(ImVec2(center.x - half, center.y + half), nodeR, node);
            const ImU32 link = white(0.35f);
            dl->AddLine(ImVec2(center.x - half, center.y - half), center, link, 1.2f);
            dl->AddLine(ImVec2(center.x + half, center.y - half), center, link, 1.2f);
            dl->AddLine(ImVec2(center.x + half, center.y + half), center, link, 1.2f);
            dl->AddLine(ImVec2(center.x - half, center.y + half), center, link, 1.2f);
            dl->AddLine(ImVec2(center.x, center.y - 6.0f), ImVec2(center.x, center.y + 6.0f), white(0.9f), 1.8f);
            dl->AddLine(ImVec2(center.x - 6.0f, center.y), ImVec2(center.x + 6.0f, center.y), white(0.9f), 1.8f);
            dl->AddCircleFilled(center, 1.8f, cyan(1.0f));
            break;
        }

        default:
            break;
    }
}

void SilentAimbot::DrawAimLine()
{
    if (!isEnabled || !g_hasBestForRender ||
        !MultiplayerMatch::AllowsCampaignOrActiveMatch(true))
        return;

    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImGuiIO &io = ImGui::GetIO();
    const ImVec2 from(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
    const ImVec2 to(g_bestHeadScreen[0], g_bestHeadScreen[1]);

    const ImU32 color =
            IM_COL32(g_AimLineColor[0], g_AimLineColor[1], g_AimLineColor[2], 220);
    if (!MultiplayerMatch::AllowsCampaignOrActiveMatch())
        return;
    DrawAimLineHelper(dl, from, to, color, g_AimLineWidth, g_AimLineStyle);
}

void SilentAimbot::Install()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    InstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}

void SilentAimbot::Uninstall()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    UninstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}
