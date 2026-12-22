#include "AutoTrigger.h"
#include "../../MenuInputGate.h"
#include "../../NativeMenuInput.h"
#include "features/common/MultiplayerMatch.h"
#include "AutoTriggerCadence.h"
#include "features/rage/NoPump.h"
#include "features/rage/SilentAimbot.h"
#include "features/common/RetainedDetour.h"
#include "../../features.h"
#include "../../memory.h"
#include "../../utils/DllLogger.h"
#include "../../menu.h"
#include "../../../../Shared/SharedInput.h"
#include <Windows.h>
#include <stdint.h>

bool AutoTrigger::isEnabled = false;
volatile LONG AutoTrigger::g_mode = AutoTriggerConfig::WeaponCadence;
volatile LONG AutoTrigger::g_intervalMs = 300;

namespace
{
    // Current IDA build: classifier RVA 0x7BAA90, HUD setter RVA 0x600F10.
    // Resolve code by verified signatures, never patch the old fire-input byte.
    static constexpr BYTE kUpdatePattern[] = {
        0x40, 0x53, // push rbx
        0x55, // push rbp
        0x57, // push rdi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 40h
        0x48, 0x8B, 0x3D, 0x00, 0x00, 0x00, 0x00, // mov rdi, cs:qword_7FF611C4A938
    };
    static constexpr char kUpdateMask[] =
            "**" // push rbx
            "*" // push rbp
            "*" // push rdi
            "***?" // sub rsp, 40h
            "***????"; // mov rdi, cs:qword_7FF611C4A938
    static_assert(sizeof(kUpdatePattern) == sizeof(kUpdateMask) - 1, "AOB/mask length mismatch");
    static constexpr BYTE kHudPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp-8+arg_10], rbx
        0x55, // push rbp
        0x56, // push rsi
        0x57, // push rdi
        0x48, 0x8D, 0x6C, 0x24, 0x00, // lea rbp, [rsp-47h]
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 90h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x45, 0x00, // mov [rbp+57h+var_20], rax
        0x48, 0x8B, 0xF1, // mov rsi, rcx
        0x8B, 0x81, 0x00, 0x00, 0x00, 0x00, // mov eax, [rcx+6FCh]
    };
    static constexpr char kHudMask[] =
            "****?" // mov [rsp-8+arg_10], rbx
            "*" // push rbp
            "*" // push rsi
            "*" // push rdi
            "****?" // lea rbp, [rsp-47h]
            "***????" // sub rsp, 90h
            "***????" // mov rax, cs:__security_cookie
            "***" // xor rax, rsp
            "***?" // mov [rbp+57h+var_20], rax
            "***" // mov rsi, rcx
            "**????"; // mov eax, [rcx+6FCh]
    static_assert(sizeof(kHudPattern) == sizeof(kHudMask) - 1, "AOB/mask length mismatch");
    static constexpr BYTE kStartPattern[] = {
        0x40, 0x53, // push rbx
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 50h
        0x44, 0x8B, 0x81, 0x00, 0x00, 0x00, 0x00, // mov r8d, [rcx+10Ch]
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0x45, 0x85, 0xC0, // test r8d, r8d
    };
    static constexpr char kStartMask[] =
            "**" // push rbx
            "***?" // sub rsp, 50h
            "***????" // mov r8d, [rcx+10Ch]
            "***" // mov rbx, rcx
            "***"; // test r8d, r8d
    static_assert(sizeof(kStartPattern) == sizeof(kStartMask) - 1, "AOB/mask length mismatch");
    static constexpr BYTE kStopPattern[] = {
        0x40, 0x53, // push rbx
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 40h
        0x80, 0xB9, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp byte ptr [rcx+514h], 0
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0x75, 0x00, // jnz short loc_7FF61016407E
        0x48, 0x8B, 0x89, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rcx+5D8h]
    };
    static constexpr char kStopMask[] =
            "**" // push rbx
            "***?" // sub rsp, 40h
            "**?????" // cmp byte ptr [rcx+514h], 0
            "***" // mov rbx, rcx
            "*?" // jnz short loc_7FF61016407E
            "***????"; // mov rcx, [rcx+5D8h]
    static_assert(sizeof(kStopPattern) == sizeof(kStopMask) - 1, "AOB/mask length mismatch");
    static constexpr BYTE kWeaponPattern[] = {
        0x48, 0x8B, 0x81, 0x00, 0x00, 0x00, 0x00, // mov rax, [rcx+0E8h]
        0x4C, 0x8B, 0xC1, // mov r8, rcx
        0x48, 0x85, 0xC0, // test rax, rax
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz locret_7FF61070D31A
        0x4C, 0x8B, 0x89, 0x00, 0x00, 0x00, 0x00, // mov r9, [rcx+140h]
    };
    static constexpr char kWeaponMask[] =
            "***????" // mov rax, [rcx+0E8h]
            "***" // mov r8, rcx
            "***" // test rax, rax
            "**????" // jnz locret_7FF61070D31A
            "***????"; // mov r9, [rcx+140h]
    static_assert(sizeof(kWeaponPattern) == sizeof(kWeaponMask) - 1, "AOB/mask length mismatch");
    // Weapon_GetEffectiveRange (RVA0x211E00); same range cap as the native ray.
    static constexpr BYTE kRangePattern[] = {
        0x40, 0x53, // push rbx
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 20h
        0x80, 0xB9, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp byte ptr [rcx+6FCh], 0
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0x74, 0x00, // jz short loc_7FF610161E20
        0xF3, 0x0F, 0x10, 0x81, 0x00, 0x00, 0x00, 0x00, // movss xmm0, dword ptr [rcx+700h]
        0x48, 0x83, 0xC4, 0x00, // add rsp, 20h
    };
    static constexpr char kRangeMask[] =
            "**" // push rbx
            "***?" // sub rsp, 20h
            "**?????" // cmp byte ptr [rcx+6FCh], 0
            "***" // mov rbx, rcx
            "*?" // jz short loc_7FF610161E20
            "****????" // movss xmm0, dword ptr [rcx+700h]
            "***?"; // add rsp, 20h
    static_assert(sizeof(kRangePattern) == sizeof(kRangeMask) - 1, "AOB/mask length mismatch");
    static_assert(sizeof(kUpdatePattern) == sizeof(kUpdateMask) - 1, "update AOB");
    static_assert(sizeof(kHudPattern) == sizeof(kHudMask) - 1, "HUD AOB");
    static_assert(sizeof(kStartPattern) == sizeof(kStartMask) - 1, "start AOB");
    static_assert(sizeof(kStopPattern) == sizeof(kStopMask) - 1, "stop AOB");
    static_assert(sizeof(kWeaponPattern) == sizeof(kWeaponMask) - 1, "weapon AOB");
    static_assert(sizeof(kRangePattern) == sizeof(kRangeMask) - 1, "range AOB");
    static_assert(sizeof(void *) == 8, "AutoTrigger requires the verified x64 ABI");

    // Weapon_GetEffectiveFirePlaybackRate, IDA RVA 0x217530. Low XMM0 is
    // copied verbatim by native RequestStartFiring into weapon+0x158.
    static constexpr BYTE kCadenceRatePattern[] = {
        0x48, 0x8B, 0xC4, // mov rax, rsp
        0x53, // push rbx
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 70h
        0x0F, 0x29, 0x70, 0x00, // movaps xmmword ptr [rax-18h], xmm6
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0x0F, 0x29, 0x78, 0x00, // movaps xmmword ptr [rax-28h], xmm7
        0x48, 0x89, 0x68, 0x00, // mov [rax+10h], rbp
        0x33, 0xED, // xor ebp, ebp
        0x48, 0x89, 0x70, 0x00, // mov [rax+18h], rsi
        0x48, 0x89, 0x78, 0x00, // mov [rax+20h], rdi
        0x44, 0x0F, 0x29, 0x40, 0x00, // movaps xmmword ptr [rax-38h], xmm8
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:manager
        0x40, 0x38, 0xA8, 0x00, 0x00, 0x00, 0x00, // cmp [rax+0BCh], bpl
        0x74, 0x00, // jz short loc_7FF61016757B
        0x48, 0x8B, 0xB9, 0x00, 0x00, 0x00, 0x00, // mov rdi, [rcx+648h]
        0x48, 0x85, 0xFF, // test rdi, rdi
        0x74, 0x00, // jz short loc_7FF61016757B
        0x83, 0xBF, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp dword ptr [rdi+94h], 46h ; 'F'
    };
    static constexpr char kCadenceRateMask[] =
            "***" // mov rax, rsp
            "*" // push rbx
            "***?" // sub rsp, 70h
            "***?" // movaps xmmword ptr [rax-18h], xmm6
            "***" // mov rbx, rcx
            "***?" // movaps xmmword ptr [rax-28h], xmm7
            "***?" // mov [rax+10h], rbp
            "**" // xor ebp, ebp
            "***?" // mov [rax+18h], rsi
            "***?" // mov [rax+20h], rdi
            "****?" // movaps xmmword ptr [rax-38h], xmm8
            "***????" // mov rax, cs:manager
            "***????" // cmp [rax+0BCh], bpl
            "*?" // jz short loc_7FF61016757B
            "***????" // mov rdi, [rcx+648h]
            "***" // test rdi, rdi
            "*?" // jz short loc_7FF61016757B
            "**?????"; // cmp dword ptr [rdi+94h], 46h ; 'F'
    static_assert(sizeof(kCadenceRatePattern) == sizeof(kCadenceRateMask) - 1, "AOB/mask length mismatch");
    static_assert(sizeof(kCadenceRatePattern) + 0x01 == sizeof(kCadenceRateMask), "cadence AOB");
    using CadenceRateFn = float(__fastcall *)(uintptr_t);
    using UpdateFn = void(__fastcall *)(uintptr_t);
    using HudFn = void(__fastcall *)(uintptr_t, int);
    using WeaponFn = uintptr_t(__fastcall *)(uintptr_t);
    using FiringFn = void(__fastcall *)(uintptr_t);
    using TeamFn = unsigned int(__fastcall *)(uintptr_t);
    using TargetKindFn = unsigned char(__fastcall *)(uintptr_t);
    using RangeFn = float(__fastcall *)(uintptr_t);

    static RetainedDetour s_UpdateDetour = {};
    static RetainedDetour s_HudDetour = {};
    static SRWLOCK s_LifecycleLock = SRWLOCK_INIT;
    static SRWLOCK s_ProcessLock = SRWLOCK_INIT;
    static uintptr_t s_UpdateAddress = 0, s_HudAddress = 0, s_HudSlot = 0;
    static uintptr_t s_StartAddress = 0, s_StopAddress = 0, s_WeaponAddress = 0;
    static uintptr_t s_RangeAddress = 0;
    static uintptr_t s_CadenceRateAddress = 0x00;
    static ULONGLONG s_LastResolve = 0;
    static volatile LONG s_Enabled = 0, s_Active = 0, s_Requested = 0;
    static volatile LONG s_SilentRequested = 0;
    static volatile LONG s_Settings = static_cast<LONG>(AutoTriggerConfig::Pack(0, 300));
    static PVOID volatile s_InputWeapon = nullptr; // Dedicated native-input source, not a Start request.
    static int s_GameMode = AutoTriggerConfig::WeaponCadence; // serialized game callback only
    static ULONGLONG s_LastIndependentRequest = 0;
    static uintptr_t s_IndependentWeapon = 0, s_IndependentOwner = 0, s_IndependentManager = 0;
    static uint32_t s_IndependentSerial = 0;
    static volatile LONG s_CaptureThread = 0, s_CapturedState = -1;
    static volatile LONG s_ProcessThread = 0, s_Snapshot = 0;
    static volatile LONG64 s_LastSample = 0;
    static PVOID volatile s_OwnedWeapon = nullptr;
    // Only the serialized game callback owns the following context.
    static uintptr_t s_OwnedManager = 0, s_OwnedActor = 0;

    enum SnapshotBits { HasTarget = 1, HasEnemy = 2 };

    struct FrameContext
    {
        uintptr_t manager, owner, weapon, target;
        bool ownerAlive;
    };

    struct WeaponPhase
    {
        int current, pending, start, loop, alternate, idle, emptyIdle, ending;
    };

    // Game callback only. Ownership may clear; the last activity deadline must not.
    static uintptr_t s_CadenceWeapon = 0x00, s_CadenceOwner = 0x00, s_CadenceManager = 0x00;
    static uint32_t s_ObservedSerial = 0x00;
    static ULONGLONG s_LastActivity = 0x00, s_RequestAt = 0x00;
    static ULONGLONG s_LastStopAttempt = 0x00;
    static ULONGLONG s_IdleSince = 0x00, s_LastIdleSample = 0x00;
    static DWORD s_LastInterval = 0x00;
    static uint32_t s_IdleSamples = 0x00;
    static bool s_RequestLatched = false, s_CycleObserved = false, s_BlockUntilRelease = false;
    static constexpr ULONGLONG kRequestAckTimeoutMs = 2500;
    static constexpr ULONGLONG kStopRetryMs = 100;

    static void ResetIdle()
    {
        s_IdleSince = s_LastIdleSample = 0x00;
        s_IdleSamples = 0x00;
    }

    static LONG AtomicRead(volatile LONG &value)
    {
        return InterlockedCompareExchange(&value, 0, 0);
    }

    static uintptr_t OwnedWeapon()
    {
        return reinterpret_cast<uintptr_t>(
            InterlockedCompareExchangePointer(&s_OwnedWeapon, nullptr, nullptr));
    }

    static void ClearOwned()
    {
        s_OwnedManager = s_OwnedActor = 0;
        InterlockedExchangePointer(&s_OwnedWeapon, nullptr);
        s_RequestLatched = s_CycleObserved = false;
        s_RequestAt = 0x00;
        ResetIdle();
    }

    static void ClearSnapshot()
    {
        InterlockedExchange(&s_Snapshot, 0);
        InterlockedExchange64(&s_LastSample, 0);
    }

    static bool IsExecutable(uintptr_t address)
    {
        MEMORY_BASIC_INFORMATION mbi = {};
        return address &&
               VirtualQuery(reinterpret_cast<const void *>(address), &mbi, sizeof(mbi)) &&
               mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
               (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                               PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
    }

    static bool ResolveAddresses()
    {
        if (s_UpdateAddress && s_HudAddress && s_HudSlot &&
            s_StartAddress && s_StopAddress && s_WeaponAddress && s_RangeAddress && s_CadenceRateAddress)
            return true;
        const ULONGLONG now = GetTickCount64();
        if (s_LastResolve && now - s_LastResolve < 5000)
        {
            SetLastError(ERROR_RETRY);
            return false;
        }
        s_LastResolve = now;
        if (!s_UpdateAddress)
            s_UpdateAddress = Memory::FindUniquePattern(GAME_MODULE, kUpdatePattern, kUpdateMask);
        if (!s_HudAddress)
            s_HudAddress = Memory::FindUniquePattern(GAME_MODULE, kHudPattern, kHudMask);
        if (!s_StartAddress)
            s_StartAddress = Memory::FindUniquePattern(GAME_MODULE, kStartPattern, kStartMask);
        if (!s_StopAddress)
            s_StopAddress = Memory::FindUniquePattern(GAME_MODULE, kStopPattern, kStopMask);
        if (!s_WeaponAddress)
            s_WeaponAddress = Memory::FindUniquePattern(GAME_MODULE, kWeaponPattern, kWeaponMask);
        if (!s_RangeAddress)
            s_RangeAddress = Memory::FindUniquePattern(GAME_MODULE, kRangePattern, kRangeMask);
        if (!s_CadenceRateAddress)
            s_CadenceRateAddress = Memory::FindUniquePattern(GAME_MODULE, kCadenceRatePattern, kCadenceRateMask);
        // Classifier+8: mov rdi,[rip+disp32], length7; resolves current HUD global.
        int32_t displacement = 0;
        if (s_UpdateAddress && !s_HudSlot &&
            Memory::ReadMemoryBlock(s_UpdateAddress + 11, &displacement, 4) == 4)
            s_HudSlot = s_UpdateAddress + 15 + static_cast<int64_t>(displacement);
        if (!s_UpdateAddress || !s_HudAddress || !s_HudSlot ||
            !IsExecutable(s_StartAddress) || !IsExecutable(s_StopAddress) ||
            !IsExecutable(s_WeaponAddress) || !IsExecutable(s_RangeAddress) ||
            !IsExecutable(s_CadenceRateAddress))
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        return true;
    }

    static bool IsLocalManager(uintptr_t manager, uintptr_t &owner)
    {
        owner = 0;
        // Reuse the project's resolved local actor chain; never accept another
        // player's weapon manager merely because it also updates a HUD.
        const uintptr_t yaw = Memory::ResolveAddress(FPS_YAW_EXPR);
        return yaw >= 0x6C &&
               Memory::SafeReadPtr(manager + 0x90, owner) && owner &&
               owner == yaw - 0x6C;
    }

    static bool IsAlive(uintptr_t actor)
    {
        uintptr_t health = 0;
        float stored = 0.0f;
        uint32_t bits = 0;
        if (!Memory::SafeReadPtr(actor + 0x1A8, health) || !health ||
            !Memory::SafeReadFloat(health + 0x28, stored))
            return false;
        CopyMemory(&bits, &stored, sizeof(bits));
        return (bits & 0x7F800000u) != 0x7F800000u && stored > 34.0f;
    }

    static bool ReadEffectiveTeam(uintptr_t actor, uint32_t &team)
    {
        uintptr_t component = 0, table = 0, getter = 0;
        if (!Memory::SafeReadPtr(actor + 0xB0, component)) return false;
        if (!component)
        {
            if (!Memory::SafeReadInt(actor + 0xA0, team)) return false;
            team &= 0x7FFFFFFFu;
            return true;
        }
        if (!Memory::SafeReadPtr(component, table) || !table ||
            !Memory::SafeReadPtr(table + 0xB0, getter) || !IsExecutable(getter))
            return false;
        __try
        {
            team = reinterpret_cast<TeamFn>(getter)(component);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    static bool ReadFrame(uintptr_t manager, FrameContext &c)
    {
        c = {};
        c.manager = manager;
        if (!IsLocalManager(manager, c.owner)) return false;
        __try
        {
            c.weapon = reinterpret_cast<WeaponFn>(s_WeaponAddress)(manager);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        uintptr_t weaponOwner = 0, weaponManager = 0;
        if (!c.weapon ||
            !Memory::SafeReadPtr(c.weapon + 0x648, weaponOwner) ||
            !Memory::SafeReadPtr(c.weapon + 0x650, weaponManager) ||
            weaponOwner != c.owner || weaponManager != manager)
            return false;
        c.ownerAlive = IsAlive(c.owner);
        // A target read failure is target loss, not loss of the valid local weapon.
        // Keep that weapon available for a game-thread Stop of our own request.
        if (!Memory::SafeReadPtr(manager + 0x8, c.target)) c.target = 0;
        return true;
    }

    static bool IsOrdinaryWeapon(uintptr_t weapon)
    {
        uint8_t lock1 = 0, lock2 = 0;
        uint32_t type = 0;
        return Memory::SafeReadByte(weapon + 0x20, lock1) &&
               Memory::SafeReadByte(weapon + 0x21, lock2) &&
               Memory::SafeReadInt(weapon + 0x67C, type) &&
               !lock1 && !lock2 && type != 20;
    }

    static bool ReadPhase(uintptr_t weapon, WeaponPhase &phase)
    {
        // This runs on the owning game thread. One guarded snapshot avoids ten
        // ReadProcessMemory system calls per classification callback.
        __try
        {
            const uintptr_t animation = *reinterpret_cast<const uintptr_t *>(weapon + 0x28);
            if (!animation) return false;
            const uintptr_t state = *reinterpret_cast<const uintptr_t *>(animation + 0x148);
            if (!state) return false;
            phase.current = *reinterpret_cast<const int *>(state);
            phase.pending = *reinterpret_cast<const int *>(weapon + 0x150);
            phase.start = *reinterpret_cast<const int *>(weapon + 0x10C);
            phase.loop = *reinterpret_cast<const int *>(weapon + 0x110);
            phase.alternate = *reinterpret_cast<const int *>(weapon + 0x118);
            phase.idle = *reinterpret_cast<const int *>(weapon + 0x104);
            phase.emptyIdle = *reinterpret_cast<const int *>(weapon + 0x108);
            phase.ending = *reinterpret_cast<const int *>(weapon + 0x114);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    static bool IsFiringState(int state, const WeaponPhase &phase)
    {
        return state >= 0 &&
               (state == phase.start || state == phase.loop || state == phase.alternate);
    }

    static bool RequestFiring(uintptr_t address, uintptr_t weapon)
    {
        __try
        {
            reinterpret_cast<FiringFn>(address)(weapon);
            return true; // Native request submitted, not proof of a projectile.
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastError(ERROR_INVALID_ADDRESS);
            return false;
        }
    }

    static bool ReadManualFireHeld(bool &held)
    {
        if (MenuInputGate::IsBlocking() ||
            (NativeMenuInput::Ready() && !NativeMenuInput::GameFocused()))
        {
            held = false;
            return true;
        }
        SharedInput::LeftButtonSnapshot input = {};
        const bool fresh = SharedInput::ReadLeftButton(UIMenu::GetMenuSharedState(), input);
        held = fresh && input.down;
        return fresh;
    }

    static bool IsEnemyTeam(uint32_t ownerTeam, uint32_t targetTeam)
    {
        // Native fallback (WeaponManager_UpdateAmmoHudAndTargetState): zero is not
        // independently rejected. Special target override is evaluated BEFORE this.
        return targetTeam != 64 && targetTeam != 128 && targetTeam != ownerTeam;
    }

    static bool HasNativeTargetOverride(unsigned char targetKind, uint8_t flag,
                                        uint32_t mode)
    {
        return targetKind != 0 && flag != 0 && mode == 1;
    }

    static bool ReadNativeHostility(uintptr_t owner, uintptr_t target)
    {
        if (!owner || !target || owner == target) return false;
        uintptr_t table = 0, getter = 0;
        unsigned char targetKind = 0;
        if (!Memory::SafeReadPtr(target, table) || !table ||
            !Memory::SafeReadPtr(table + 0x18, getter) || !IsExecutable(getter))
            return false;
        __try
        {
            targetKind = reinterpret_cast<TargetKindFn>(getter)(target);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        if (targetKind)
        {
            uint8_t flag = 0;
            uint32_t mode = 0;
            if (!Memory::SafeReadByte(target + 0x50, flag) ||
                !Memory::SafeReadInt(target + 0x54, mode))
                return false;
            // Verified native exception, not a blanket team64/team128 allowance.
            // Mr. Peachy: team64, MpPlayer vfunc+18 returns1, +50=1, +54=1.
            if (HasNativeTargetOverride(targetKind, flag, mode)) return true;
        }
        uint32_t ownerTeam = 0, targetTeam = 0;
        return ReadEffectiveTeam(owner, ownerTeam) &&
               ReadEffectiveTeam(target, targetTeam) && IsEnemyTeam(ownerTeam, targetTeam);
    }

    static bool ShouldRequestFire(bool enabled, bool requested,
                                  bool enemy, int state, bool silentEnemy)
    {
        return enabled && requested &&
               ((enemy && state == 1) || silentEnemy);
    }

    static bool IsFiniteFloat(float value)
    {
        uint32_t bits = 0;
        CopyMemory(&bits, &value, sizeof(bits));
        return (bits & 0x7F800000u) != 0x7F800000u;
    }

    static bool ReadSilentEnemy(const FrameContext &c)
    {
        SilentAimbot::AutoFireTarget target = {};
        uint8_t active = 0;
        if (!AtomicRead(s_SilentRequested) ||
            !SilentAimbot::GetAutoFireTarget(target) ||
            target.owner != c.owner || target.actor == c.owner ||
            !Memory::SafeReadByte(target.actor + 0x278, active) || !active ||
            !IsAlive(target.actor) ||
            !ReadNativeHostility(c.owner, target.actor))
            return false;
        float origin[3] = {}, range = 0.0f;
        const uintptr_t position = Memory::ResolveAddress(LOCAL_PLAYER_POSITION_EXPR);
        if (!position ||
            !Memory::SafeReadFloat(position, origin[0]) ||
            !Memory::SafeReadFloat(position + 4, origin[1]) ||
            !Memory::SafeReadFloat(position + 8, origin[2]))
            return false;
        origin[2] += 1.6f; // Match SilentAimbot's LOS-selection origin.
        __try
        {
            range = reinterpret_cast<RangeFn>(s_RangeAddress)(c.weapon);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        if (!IsFiniteFloat(range) || range <= 0.0f) return false;
        if (range > 500.0f) range = 500.0f;
        float distanceSquared = 0.0f;
        for (unsigned int i = 0; i < 3; ++i)
        {
            if (!IsFiniteFloat(origin[i]) || !IsFiniteFloat(target.position[i]))
                return false;
            const float delta = target.position[i] - origin[i];
            distanceSquared += delta * delta;
        }
        return IsFiniteFloat(distanceSquared) && distanceSquared <= range * range;
    }

    static bool ObserveSerial(const FrameContext &c, ULONGLONG now)
    {
        uint32_t serial = 0x00;
        if (!Memory::SafeReadInt(c.weapon + 0x390, serial)) return false;
        if (s_CadenceWeapon != c.weapon || s_CadenceOwner != c.owner ||
            s_CadenceManager != c.manager)
        {
            s_CadenceWeapon = c.weapon;
            s_CadenceOwner = c.owner;
            s_CadenceManager = c.manager;
            s_ObservedSerial = serial;
            s_LastActivity = now; // Unknown prior activity is not permission to fire immediately.
            ResetIdle();
        } else if (serial != s_ObservedSerial)
        {
            // Includes manual/DoubleTap/native shots. Never write the native serial.
            s_ObservedSerial = serial;
            s_LastActivity = now;
            if (s_RequestLatched) s_CycleObserved = true;
            ResetIdle();
        }
        return true;
    }

    static bool StableIdle(ULONGLONG now)
    {
        if (!s_IdleSince) s_IdleSince = now;
        if (now != s_LastIdleSample)
        {
            s_LastIdleSample = now;
            if (s_IdleSamples < 0x02) ++s_IdleSamples;
        }
        return s_IdleSamples >= 0x02 && now >= s_IdleSince;
    }

    static bool ReadInterval(const FrameContext &c, DWORD &interval)
    {
        float rate = 0.0f;
        __try
        {
            rate = reinterpret_cast<CadenceRateFn>(s_CadenceRateAddress)(c.weapon);
        } __except (
            EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        // Run() is the atomic installed-state query; NoPump::isEnabled is not maintained.
        const bool noPump = NoPump::Run();
        if (!AutoTriggerCadence::ReadInterval(c.weapon, rate, noPump, interval)) return false;
        return NoPump::Run() == noPump; // Retry next callback if the menu toggled mid-read.
    }

    static void StopOwned(uintptr_t weapon, ULONGLONG now)
    {
        if (s_LastStopAttempt && (now < s_LastStopAttempt ||
                                  now - s_LastStopAttempt < kStopRetryMs))
            return;
        s_LastStopAttempt = now; // Reserve even if native Stop faults partway through.
        if (RequestFiring(s_StopAddress, weapon)) ClearOwned();
    }

    static void ProcessFrame(uintptr_t manager, int state)
    {
        FrameContext c = {};
        if (!ReadFrame(manager, c))
        {
            MenuInputGate::SetAutoFireHeld(false);
            InterlockedExchangePointer(&s_InputWeapon, nullptr);
            ClearSnapshot();
            // No call through an old weapon after local actor/weapon context loss.
            if (s_OwnedManager == manager) ClearOwned();
            ResetIdle();
            return;
        }
        if (OwnedWeapon() &&
            (OwnedWeapon() != c.weapon || s_OwnedManager != manager ||
             s_OwnedActor != c.owner))
            ClearOwned();

        const bool matchActive = MultiplayerMatch::AllowsCampaignOrActiveMatch();
        if (!matchActive) ClearSnapshot();
        uint8_t targetActive = 0;
        const bool targetValid = matchActive && c.ownerAlive && c.target && c.target != c.owner &&
                                 Memory::SafeReadByte(c.target + 0x278, targetActive) && targetActive &&
                                 IsAlive(c.target);
        // A lock weapon's state1 refers to its own lock target, not necessarily
        // manager+8. Do not reuse that state as a normal raycast enemy predicate.
        const bool ordinary = IsOrdinaryWeapon(c.weapon);
        // The state captured inside this exact native callback already includes
        // the target-kind/+50/+54 exception BEFORE normal effective-team filtering.
        // Rechecking only team here incorrectly vetoes Mr. Peachy (native state1,
        // effective team64). Never accept friendly state3 or special lock-weapon 1.
        const bool enemy = targetValid && ordinary && (state == 1 || state == 2);
        const bool fresh = state >= 0 && state <= 3;
        const bool enabled = AtomicRead(s_Enabled) != 0;
        InterlockedExchange(&s_Snapshot, enabled && fresh && matchActive
                                             ? ((targetValid ? HasTarget : 0) | (enemy ? HasEnemy : 0))
                                             : 0);
        InterlockedExchange64(&s_LastSample, static_cast<LONG64>(GetTickCount64()));

        // Run publishes settings/explicit enable changes, not a foreground lease.
        // This fresh native callback owns target/lifecycle validation even when
        // Present is throttled while the window is in the background.
        // Silent selection is a separate trigger source; it does not change the
        // real crosshair snapshot or require that snapshot to report state1.
        const bool silentEnemy = matchActive && c.ownerAlive && ordinary && ReadSilentEnemy(c);
        bool manualHeld = false;
        // Stale transport is not a veto on this independent automatic source.
        // A fresh physical hold still wins; menu capture reports physical=false.
        (void) ReadManualFireHeld(manualHeld);
        const bool wantsFire = matchActive &&
                               ShouldRequestFire(enabled, AtomicRead(s_Requested) != 0,
                                                 enemy, state, silentEnemy);
        const ULONGLONG now = GetTickCount64();
        const unsigned settings = static_cast<unsigned>(AtomicRead(s_Settings));
        const int mode = AutoTriggerConfig::ModeOf(settings);
        const bool serialValid = mode != AutoTriggerConfig::WeaponCadence || ObserveSerial(c, now);
        if (mode != AutoTriggerConfig::NativeInput || !wantsFire)
        {
            MenuInputGate::SetAutoFireHeld(false);
            InterlockedExchangePointer(&s_InputWeapon, nullptr);
        }
        // NativeInput is a separate held-button source. It must not inherit the
        // weapon animation/pending/interval guards of the direct-Start modes.
        // Drain an old direct-Start owner below before publishing the new source.
        if (mode == AutoTriggerConfig::NativeInput && !OwnedWeapon())
        {
            s_GameMode = mode;
            s_BlockUntilRelease = false;
            InterlockedExchangePointer(&s_InputWeapon,
                                       wantsFire && !manualHeld ? reinterpret_cast<void *>(c.weapon) : nullptr);
            MenuInputGate::SetAutoFireHeld(wantsFire, manualHeld);
            ResetIdle();
            return;
        }
        if (manualHeld)
        {
            MenuInputGate::SetAutoFireHeld(false, true);
            InterlockedExchangePointer(&s_InputWeapon, nullptr);
            // Real input owns firing. Keep observed activity/deadline across handoff.
            ClearOwned();
            return;
        }
        WeaponPhase phase = {};
        if (!ReadPhase(c.weapon, phase))
        {
            ResetIdle();
            return; // Preserve ownership for a later game-thread cleanup.
        }
        const bool firing = IsFiringState(phase.current, phase) || IsFiringState(phase.pending, phase);
        const bool readyState = (phase.idle >= 0 && phase.current == phase.idle) ||
                                (mode != AutoTriggerConfig::WeaponCadence &&
                                 phase.emptyIdle >= 0 && phase.current == phase.emptyIdle);
        const bool idle = readyState && phase.pending < 0;
        if (mode != s_GameMode)
        {
            MenuInputGate::SetAutoFireHeld(false);
            InterlockedExchangePointer(&s_InputWeapon, nullptr);
            if (OwnedWeapon())
            {
                if (phase.pending >= 0 && !IsFiringState(phase.pending, phase)) ClearOwned();
                else StopOwned(c.weapon, now);
                if (OwnedWeapon()) return;
            }
            // Do not arm another strategy before the pump acknowledges mouse-up.
            if (MenuInputGate::AutoFirePending()) return;
            s_GameMode = mode;
            s_LastIndependentRequest = now;
            s_BlockUntilRelease = false;
            ResetIdle();
            return;
        }
        if (s_RequestLatched && firing) s_CycleObserved = true;
        if (!idle) ResetIdle();
        if (!wantsFire || (mode == AutoTriggerConfig::WeaponCadence && !serialValid) ||
            (s_BlockUntilRelease && OwnedWeapon()))
        {
            ResetIdle();
            if (!wantsFire) s_BlockUntilRelease = false;
            if (OwnedWeapon())
            {
                if (phase.pending >= 0x00 && !IsFiringState(phase.pending, phase))
                    ClearOwned(); // Do not overwrite reload/unequip with Stop.
                else if (!firing && !s_RequestLatched)
                    ClearOwned();
                else StopOwned(c.weapon, now);
            }
            return;
        }
        if (mode == AutoTriggerConfig::IndependentInterval)
        {
            // EmptyIdle is a valid re-arm state. Never overwrite a pending
            // transition, especially reload/unequip or an unconsumed Start.
            const bool ending = phase.ending >= 0 && phase.current == phase.ending;
            if (s_BlockUntilRelease || phase.start < 0 || phase.pending >= 0 ||
                !(idle || firing || ending))
                return;
            uint32_t serial = 0;
            {
                const DWORD interval = AutoTriggerConfig::IntervalOf(settings);
                if (s_IndependentWeapon != c.weapon || s_IndependentOwner != c.owner ||
                    s_IndependentManager != manager)
                {
                    s_IndependentWeapon = c.weapon;
                    s_IndependentOwner = c.owner;
                    s_IndependentManager = manager;
                    s_LastIndependentRequest = 0;
                }
                if (!AutoTriggerConfig::Due(now, s_LastIndependentRequest, interval)) return;
                if (!Memory::SafeReadInt(c.weapon + 0x390, serial)) return;
                // Do not restart a consumed Start animation before its shot:
                // zero delay is one opportunity per callback, not a busy loop.
                if (OwnedWeapon() && s_RequestLatched && firing &&
                    serial == s_IndependentSerial)
                    return;
                s_LastInterval = interval;
            }
            if (!MultiplayerMatch::AllowsCampaignOrActiveMatch()) return;
            // Reserve ownership before the native call, including partial faults.
            s_LastIndependentRequest = s_LastActivity = s_RequestAt = now;
            s_IndependentSerial = serial;
            s_RequestLatched = true;
            s_CycleObserved = false;
            s_LastStopAttempt = 0;
            s_OwnedManager = manager;
            s_OwnedActor = c.owner;
            InterlockedExchangePointer(&s_OwnedWeapon, reinterpret_cast<void *>(c.weapon));
            if (!RequestFiring(s_StartAddress, c.weapon)) s_BlockUntilRelease = true;
            return;
        }
        bool cycleComplete = false;
        if (OwnedWeapon())
        {
            // A short idle observation is not permission to replay a submitted Start.
            if (!s_CycleObserved)
            {
                if (now >= s_RequestAt && now - s_RequestAt >= kRequestAckTimeoutMs)
                {
                    s_BlockUntilRelease = true;
                    StopOwned(c.weapon, now);
                }
                return;
            }
            if (firing) return; // Native held/automatic fire keeps its own cadence.
            if (!idle)
            {
                ClearOwned();
                return;
            }
            if (!StableIdle(now)) return;
            ClearOwned();
            cycleComplete = true;
        }
        // Once a cycle was acknowledged and completed, the native RPM deadline is
        // the re-arm guard. Avoid an extra full callback/15ms after every cycle.
        if (s_BlockUntilRelease || !idle || phase.start < 0x00 ||
            (!cycleComplete && !StableIdle(now)))
            return;
        // Avoid decoding metadata on every high-FPS callback during an existing wait.
        if (s_LastActivity && (now < s_LastActivity || now - s_LastActivity < s_LastInterval)) return;
        DWORD interval = 0x00;
        if (!ReadInterval(c, interval)) return; // Unknown cadence does not become zero delay.
        const DWORD required = interval > s_LastInterval ? interval : s_LastInterval;
        if (s_LastActivity && (now < s_LastActivity || now - s_LastActivity < required)) return;
        // Recheck campaign/multiplayer permission after target and cadence reads.
        if (!MultiplayerMatch::AllowsCampaignOrActiveMatch())
        {
            ClearSnapshot();
            ResetIdle();
            return;
        }
        // Reserve before the native call; faults/reentrancy cannot manufacture retries.
        s_LastActivity = s_RequestAt = now;
        s_LastInterval = interval;
        s_RequestLatched = true;
        s_CycleObserved = false;
        s_LastStopAttempt = 0x00;
        ResetIdle();
        s_OwnedManager = manager;
        s_OwnedActor = c.owner;
        InterlockedExchangePointer(&s_OwnedWeapon, reinterpret_cast<void *>(c.weapon));
        if (!RequestFiring(s_StartAddress, c.weapon)) s_BlockUntilRelease = true;
    }

    static void __fastcall HudHook(uintptr_t hud, int state)
    {
        InterlockedIncrement(&s_Active);
        __try
        {
            uintptr_t currentHud = 0;
            if (static_cast<DWORD>(AtomicRead(s_CaptureThread)) == GetCurrentThreadId() &&
                Memory::SafeReadPtr(s_HudSlot, currentHud) && hud == currentHud)
                InterlockedExchange(&s_CapturedState, state);
            reinterpret_cast<HudFn>(s_HudDetour.trampoline)(hud, state);
        } __finally
        {
            InterlockedDecrement(&s_Active);
        }
    }

    static void __fastcall UpdateHook(uintptr_t manager)
    {
        InterlockedIncrement(&s_Active);
        const bool locked = TryAcquireSRWLockExclusive(&s_ProcessLock) != FALSE;
        __try
        {
            if (!locked)
            {
                reinterpret_cast<UpdateFn>(s_UpdateDetour.trampoline)(manager);
                return;
            }
            InterlockedExchange(&s_ProcessThread, static_cast<LONG>(GetCurrentThreadId()));
            uintptr_t owner = 0;
            const bool local = IsLocalManager(manager, owner);
            InterlockedExchange(&s_CapturedState, -1);
            if (local)
                InterlockedExchange(&s_CaptureThread, static_cast<LONG>(GetCurrentThreadId()));
            reinterpret_cast<UpdateFn>(s_UpdateDetour.trampoline)(manager);
            InterlockedExchange(&s_CaptureThread, 0);
            if (local)
                ProcessFrame(manager, static_cast<int>(AtomicRead(s_CapturedState)));
            else if (s_OwnedManager == manager)
            {
                ClearSnapshot();
                ClearOwned();
            }
        } __finally
        {
            if (locked)
            {
                InterlockedExchange(&s_CaptureThread, 0);
                InterlockedExchange(&s_ProcessThread, 0);
                ReleaseSRWLockExclusive(&s_ProcessLock);
            }
            InterlockedDecrement(&s_Active);
        }
    }

    static bool WaitForIdle()
    {
        const ULONGLONG started = GetTickCount64();
        while (AtomicRead(s_Active))
        {
            if (static_cast<DWORD>(AtomicRead(s_ProcessThread)) == GetCurrentThreadId())
            {
                SetLastError(ERROR_BUSY);
                return false;
            }
            if (GetTickCount64() - started >= 3000)
            {
                SetLastError(ERROR_TIMEOUT);
                return false;
            }
            Sleep(1);
        }
        return true;
    }

    static bool DisableLocked()
    {
        MenuInputGate::SetAutoFireHeld(false);
        InterlockedExchangePointer(&s_InputWeapon, nullptr);
        InterlockedExchange(&s_Enabled, 0);
        InterlockedExchange(&s_Requested, 0);
        InterlockedExchange(&s_SilentRequested, 0);
        ClearSnapshot();
        // Drain callbacks that may have sampled Enabled before it was cleared.
        // Only then inspect ownership: otherwise a late Start could escape cleanup.
        if (!WaitForIdle()) return false;
        // Do not call Stop from the render thread. Leave both hooks installed until
        // the next game callback releases the feature-owned firing request.
        if (OwnedWeapon() || MenuInputGate::AutoFirePending())
        {
            SetLastError(ERROR_BUSY);
            return false;
        }
        const bool updateOff = RetainedDetourDisable(&s_UpdateDetour) != FALSE;
        const DWORD updateError = GetLastError();
        const bool hudOff = RetainedDetourDisable(&s_HudDetour) != FALSE;
        const DWORD hudError = GetLastError();
        if (!updateOff || !hudOff)
        {
            SetLastError(!updateOff ? updateError : hudError);
            return false;
        }
        return WaitForIdle();
    }

    static LONG FreshSnapshot()
    {
        if (!AtomicRead(s_Enabled) || !MultiplayerMatch::AllowsCampaignOrActiveMatch()) return 0;
        const ULONGLONG sampled = static_cast<ULONGLONG>(
            InterlockedCompareExchange64(&s_LastSample, 0, 0));
        if (!sampled || GetTickCount64() - sampled > 250) return 0;
        return AtomicRead(s_Snapshot);
    }
} // namespace

void AutoTrigger::Run()
{
    // Menu capture blocks manual input, not target-driven automatic firing.
    InterlockedExchange(&s_Settings, static_cast<LONG>(AutoTriggerConfig::Pack(
                            AtomicRead(g_mode), AtomicRead(g_intervalMs))));
    const bool matchActive = MultiplayerMatch::AllowsCampaignOrActiveMatch(true);
    InterlockedExchange(&s_Requested, isAutoTrigger && matchActive ? 1 : 0);
    InterlockedExchange(&s_SilentRequested, isSilentAimbot && matchActive ? 1 : 0);
    if (!matchActive) ClearSnapshot();
}

bool AutoTrigger::TryInstall()
{
    AcquireSRWLockExclusive(&s_LifecycleLock);
    bool ok = AtomicRead(s_Enabled) != 0;
    if (!ok && ResolveAddresses())
    {
        // HUD entry starts with one complete5-byte MOV; update starts with
        // PUSH(2)+PUSH(1)+PUSH(1)+SUB(4). RetainedDetour verifies/relocates both.
        ok = RetainedDetourEnable(&s_HudDetour, s_HudAddress,
                                  reinterpret_cast<void *>(&HudHook), 5) &&
             RetainedDetourEnable(&s_UpdateDetour, s_UpdateAddress,
                                  reinterpret_cast<void *>(&UpdateHook), 8);
        if (ok)
        {
            ClearSnapshot();
            InterlockedExchange(&s_Requested, 1);
            InterlockedExchange(&s_Enabled, 1);
            isEnabled = true;
            DllLogger::Log("AUTOTRIGGER", "native target-state hooks enabled");
        } else
        {
            const DWORD error = GetLastError();
            DisableLocked();
            SetLastError(error);
        }
    }
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&s_LifecycleLock);
    SetLastError(error);
    return ok;
}

bool AutoTrigger::TryUninstall()
{
    AcquireSRWLockExclusive(&s_LifecycleLock);
    isEnabled = false;
    const bool ok = DisableLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&s_LifecycleLock);
    SetLastError(error);
    return ok;
}

void AutoTrigger::Install()
{
    (void) TryInstall();
}

void AutoTrigger::Uninstall()
{
    (void) TryUninstall();
}

bool AutoTrigger::IsCrosshairOnTarget()
{
    return (FreshSnapshot() & HasTarget) != 0;
}

bool AutoTrigger::IsCrosshairOnEnemy()
{
    return (FreshSnapshot() & HasEnemy) != 0;
}

bool AutoTrigger::OwnsFiring(uintptr_t weapon)
{
    return weapon && AtomicRead(s_Enabled) && AtomicRead(s_Requested) &&
           MultiplayerMatch::AllowsCampaignOrActiveMatch() &&
           (OwnedWeapon() == weapon ||
            (MenuInputGate::AutoFireHeld() && reinterpret_cast<uintptr_t>(
                 InterlockedCompareExchangePointer(&s_InputWeapon, nullptr, nullptr)) == weapon));
}
