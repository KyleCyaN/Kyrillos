#include "DoubleTap.h"
#include "../../MenuInputGate.h"
#include "features/legit/AutoTrigger.h"
#include "features/common/RetainedDetour.h"
#include "../../features.h"
#include "../../memory.h"
#include "../../menu.h"
#include "../../utils/DllLogger.h"
#include "../../../../Shared/SharedInput.h"
#include <Windows.h>
#include <stdint.h>

namespace
{
    static constexpr BYTE kFirePattern[] = {
        0x48, 0x8B, 0xC4, // mov rax, rsp
        0x48, 0x89, 0x58, 0x00, // mov [rax+18h], rbx
        0x55, // push rbp
        0x56, // push rsi
        0x57, // push rdi
        0x41, 0x54, // push r12
        0x41, 0x55, // push r13
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x8D, 0xA8, 0x00, 0x00, 0x00, 0x00, // lea rbp, [rax-128h]
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 230h
        0x0F, 0x29, 0x70, 0x00, // movaps xmmword ptr [rax-48h], xmm6
        0x0F, 0x29, 0x78, 0x00, // movaps xmmword ptr [rax-58h], xmm7
        0x44, 0x0F, 0x29, 0x40, 0x00, // movaps xmmword ptr [rax-68h], xmm8
        0x44, 0x0F, 0x29, 0x48, 0x00, // movaps xmmword ptr [rax-78h], xmm9
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x85, 0x00, 0x00, 0x00, 0x00, // mov [rbp+120h+var_78], rax
        0x0F, 0xB6, 0xDA, // movzx ebx, dl
    };
    static constexpr char kFireMask[] =
            "***" // mov rax, rsp
            "***?" // mov [rax+18h], rbx
            "*" // push rbp
            "*" // push rsi
            "*" // push rdi
            "**" // push r12
            "**" // push r13
            "**" // push r14
            "**" // push r15
            "***????" // lea rbp, [rax-128h]
            "***????" // sub rsp, 230h
            "***?" // movaps xmmword ptr [rax-48h], xmm6
            "***?" // movaps xmmword ptr [rax-58h], xmm7
            "****?" // movaps xmmword ptr [rax-68h], xmm8
            "****?" // movaps xmmword ptr [rax-78h], xmm9
            "***????" // mov rax, cs:__security_cookie
            "***" // xor rax, rsp
            "***????" // mov [rbp+120h+var_78], rax
            "***"; // movzx ebx, dl
    static_assert(sizeof(kFirePattern) == sizeof(kFireMask) - 1, "AOB/mask length mismatch");
    static constexpr BYTE kUpdatePattern[] = {
        0x48, 0x8B, 0xC4, // mov rax, rsp
        0x48, 0x89, 0x58, 0x00, // mov [rax+18h], rbx
        0x55, // push rbp
        0x56, // push rsi
        0x57, // push rdi
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x8D, 0xA8, 0x00, 0x00, 0x00, 0x00, // lea rbp, [rax-2A8h]
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 380h
        0x0F, 0x29, 0x70, 0x00, // movaps xmmword ptr [rax-38h], xmm6
        0x0F, 0x29, 0x78, 0x00, // movaps xmmword ptr [rax-48h], xmm7
        0x44, 0x0F, 0x29, 0x40, 0x00, // movaps xmmword ptr [rax-58h], xmm8
        0x44, 0x0F, 0x29, 0x48, 0x00, // movaps xmmword ptr [rax-68h], xmm9
        0x44, 0x0F, 0x29, 0x50, 0x00, // movaps xmmword ptr [rax-78h], xmm10
        0x44, 0x0F, 0x29, 0x98, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-88h], xmm11
        0x44, 0x0F, 0x29, 0xA0, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-98h], xmm12
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
    };
    static constexpr char kUpdateMask[] =
            "***" // mov rax, rsp
            "***?" // mov [rax+18h], rbx
            "*" // push rbp
            "*" // push rsi
            "*" // push rdi
            "**" // push r14
            "**" // push r15
            "***????" // lea rbp, [rax-2A8h]
            "***????" // sub rsp, 380h
            "***?" // movaps xmmword ptr [rax-38h], xmm6
            "***?" // movaps xmmword ptr [rax-48h], xmm7
            "****?" // movaps xmmword ptr [rax-58h], xmm8
            "****?" // movaps xmmword ptr [rax-68h], xmm9
            "****?" // movaps xmmword ptr [rax-78h], xmm10
            "****????" // movaps xmmword ptr [rax-88h], xmm11
            "****????" // movaps xmmword ptr [rax-98h], xmm12
            "***????"; // mov rax, cs:__security_cookie
    static_assert(sizeof(kUpdatePattern) == sizeof(kUpdateMask) - 1, "AOB/mask length mismatch");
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
    static_assert(sizeof(void *) == 8, "DoubleTap requires the verified x64 ABI");

    // Native discharge RVA 0x2100E0, weapon update RVA 0x207740 in the
    // inspected WindowsEntryPoint build. This engine has no Source UserCmd/tickbase
    // interface here: use an immediate native pair, not an idle-time replay.
    using FireFn = char(__fastcall *)(uintptr_t, unsigned char);
    using UpdateFn = __int64(__fastcall *)(uintptr_t, uint32_t);
    using WeaponFn = uintptr_t(__fastcall *)(uintptr_t);

    struct LocalContext
    {
        uintptr_t owner;
        uintptr_t manager;
    };

    struct WeaponPhase
    {
        int32_t current, pending, start, loop, end, alternate, idle, emptyIdle;
    };

    struct BurstState
    {
        uintptr_t weapon, owner, manager;
        ULONGLONG lastUpdate;
    };

    static RetainedDetour s_FireDetour = {}, s_UpdateDetour = {};
    static SRWLOCK s_Lifecycle = SRWLOCK_INIT, s_Process = SRWLOCK_INIT;
    static uintptr_t s_FireAddress = 0, s_UpdateAddress = 0, s_WeaponAddress = 0;
    static ULONGLONG s_LastResolve = 0;
    static volatile LONG s_Enabled = 0, s_Requested = 0, s_Active = 0;
    static volatile LONG s_ProcessThread = 0, s_ConsumedPressSeq = 0;
    static volatile LONG s_GameThread = 0, s_Faulted = 0;
    static volatile LONG64 s_ControlTick = 0;
    static BurstState s_Burst = {};

    static LONG AtomicRead(volatile LONG &value)
    {
        return InterlockedCompareExchange(&value, 0, 0);
    }

    static bool Enabled()
    {
        const ULONGLONG tick = static_cast<ULONGLONG>(
            InterlockedCompareExchange64(&s_ControlTick, 0, 0));
        return !MenuInputGate::IsBlocking() && AtomicRead(s_Enabled) && AtomicRead(s_Requested) &&
               !AtomicRead(s_Faulted) && tick && GetTickCount64() - tick <= 500;
    }

    // s_Process serializes the local context. No native fire state is owned.
    static void ResetBurst()
    {
        s_Burst = {};
        InterlockedExchange(&s_GameThread, 0);
    }

    static bool ReadLocalWeapon(uintptr_t weapon, LocalContext &c)
    {
        const uintptr_t yaw = Memory::ResolveAddress(FPS_YAW_EXPR);
        uintptr_t health = 0, managerOwner = 0;
        uint8_t active = 0;
        uint32_t bits = 0;
        float hp = 0.0f;
        if (!weapon || yaw < 0x6C ||
            !Memory::SafeReadPtr(weapon + 0x648, c.owner) || c.owner != yaw - 0x6C ||
            !Memory::SafeReadPtr(weapon + 0x650, c.manager) || !c.manager ||
            !Memory::SafeReadPtr(c.manager + 0x90, managerOwner) || managerOwner != c.owner ||
            !Memory::SafeReadByte(c.owner + 0x278, active) || !active ||
            !Memory::SafeReadPtr(c.owner + 0x1A8, health) || !health ||
            !Memory::SafeReadFloat(health + 0x28, hp))
            return false;
        CopyMemory(&bits, &hp, sizeof(bits));
        if ((bits & 0x7F800000u) == 0x7F800000u || hp <= 34.0f) return false;
        __try
        {
            return reinterpret_cast<WeaponFn>(s_WeaponAddress)(c.manager) == weapon;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    static bool OrdinaryWeapon(uintptr_t weapon)
    {
        uint8_t continuous = 0, lock1 = 0, lock2 = 0;
        uint32_t type = 0;
        return Memory::SafeReadByte(weapon + 0x514, continuous) && !continuous &&
               Memory::SafeReadByte(weapon + 0x20, lock1) && !lock1 &&
               Memory::SafeReadByte(weapon + 0x21, lock2) && !lock2 &&
               Memory::SafeReadInt(weapon + 0x67C, type) && type != 20;
    }

    static bool ReadSigned(uintptr_t address, int32_t &out)
    {
        uint32_t bits = 0;
        if (!Memory::SafeReadInt(address, bits)) return false;
        out = static_cast<int32_t>(bits);
        return true;
    }

    static bool ReadPhase(uintptr_t weapon, WeaponPhase &p)
    {
        uintptr_t animation = 0, state = 0;
        return Memory::SafeReadPtr(weapon + 0x28, animation) && animation &&
               Memory::SafeReadPtr(animation + 0x148, state) && state &&
               ReadSigned(state, p.current) && ReadSigned(weapon + 0x150, p.pending) &&
               ReadSigned(weapon + 0x10C, p.start) && ReadSigned(weapon + 0x110, p.loop) &&
               ReadSigned(weapon + 0x114, p.end) && ReadSigned(weapon + 0x118, p.alternate) &&
               ReadSigned(weapon + 0x104, p.idle) && ReadSigned(weapon + 0x108, p.emptyIdle);
    }

    static bool FiringState(int32_t state, const WeaponPhase &p)
    {
        return state >= 0 && (state == p.start || state == p.loop || state == p.alternate);
    }

    static bool SameContext(uintptr_t weapon, const LocalContext &c)
    {
        return s_Burst.weapon == weapon && s_Burst.owner == c.owner &&
               s_Burst.manager == c.manager;
    }

    static bool IsIdleOrEnd(int32_t state, const WeaponPhase &p)
    {
        return state >= 0 && (state == p.idle || state == p.end);
    }

    static bool SupportedPhase(const WeaponPhase &p)
    {
        return (FiringState(p.current, p) || IsIdleOrEnd(p.current, p)) &&
               (p.pending < 0 || FiringState(p.pending, p) || IsIdleOrEnd(p.pending, p));
    }

    static bool DischargeSecond(uintptr_t weapon, unsigned char variant)
    {
        __try
        {
            // Call the retained original exactly once: bypass our own FireHook, retain
            // native ammo checks/debit, geometry, effects and projectile launch.
            (void) reinterpret_cast<FireFn>(s_FireDetour.trampoline)(weapon, variant);
            return true; // Call completed, not proof of a projectile or remote damage.
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InterlockedExchange(&s_Faulted, 1); // Latch until a disable/reinstall cycle.
            DllLogger::Log("DOUBLETAP", "second discharge fault; burst disabled");
            return false;
        }
    }

    static char __fastcall FireHook(uintptr_t weapon, unsigned char variant)
    {
        InterlockedIncrement(&s_Active);
        const bool locked = TryAcquireSRWLockExclusive(&s_Process) != FALSE;
        __try
        {
            if (!locked)
                return reinterpret_cast<FireFn>(s_FireDetour.trampoline)(weapon, variant);
            InterlockedExchange(&s_ProcessThread, static_cast<LONG>(GetCurrentThreadId()));
            LocalContext beforeContext = {};
            WeaponPhase beforePhase = {};
            uint32_t before = 0, after = 0;
            SharedInput::LeftButtonSnapshot input = {};
            const bool fresh = SharedInput::ReadLeftButton(UIMenu::GetMenuSharedState(), input);
            const bool manualTicket = fresh && input.pressSeq !=
                                      static_cast<uint32_t>(AtomicRead(s_ConsumedPressSeq)) &&
                                      static_cast<DWORD>(GetTickCount() - input.pressTick) <= 250;
            const bool manualSource = fresh && (input.down || manualTicket);
            const bool eligible = Enabled() && fresh && variant == 0 &&
                                  static_cast<DWORD>(AtomicRead(s_GameThread)) == GetCurrentThreadId() &&
                                  ReadLocalWeapon(weapon, beforeContext) && SameContext(weapon, beforeContext) &&
                                  OrdinaryWeapon(weapon) && ReadPhase(weapon, beforePhase) &&
                                  FiringState(beforePhase.current, beforePhase) &&
                                  (beforePhase.pending < 0 || FiringState(beforePhase.pending, beforePhase)) &&
                                  Memory::SafeReadInt(weapon + 0x390, before) &&
                                  GetTickCount64() - s_Burst.lastUpdate <= 500 &&
                                  (manualSource || AutoTrigger::OwnsFiring(weapon));

            // Always preserve the first native call and its return value. There is
            // never a second request queued for a later target, input release or idle.
            const char result = reinterpret_cast<FireFn>(s_FireDetour.trampoline)(weapon, variant);
            if (!Memory::SafeReadInt(weapon + 0x390, after)) return result;
            const bool oneShot = eligible && static_cast<uint32_t>(after - before) == 1u;
            if (fresh && manualTicket && oneShot)
                InterlockedExchange(&s_ConsumedPressSeq, static_cast<LONG>(input.pressSeq));
            if (!oneShot) return result;

            // No recharge gate: each eligible native first shot may receive one extra
            // discharge. Revalidate immediately; never queue or retry a failed attempt.
            LocalContext current = {};
            WeaponPhase phase = {};
            SharedInput::LeftButtonSnapshot latest = {};
            if (!Enabled() || !ReadLocalWeapon(weapon, current) ||
                current.owner != beforeContext.owner || current.manager != beforeContext.manager ||
                !OrdinaryWeapon(weapon) || !ReadPhase(weapon, phase) ||
                !FiringState(phase.current, phase) ||
                (phase.pending >= 0 && !FiringState(phase.pending, phase) &&
                 !(phase.end >= 0 && phase.pending == phase.end)) ||
                !SharedInput::ReadLeftButton(UIMenu::GetMenuSharedState(), latest) ||
                (!manualSource && !AutoTrigger::OwnsFiring(weapon)))
                return result;
            // A held-button source must still be held; a quick-click ticket refers to
            // this first shot, not to a new deferred burst after the click.
            if (manualSource && !latest.down &&
                (!manualTicket || latest.pressSeq != input.pressSeq))
                return result;

            if (!DischargeSecond(weapon, variant)) return result;
            uint32_t second = 0;
            if (Memory::SafeReadInt(weapon + 0x390, second) &&
                static_cast<uint32_t>(second - after) == 1u)
            {
                DllLogger::Log("DOUBLETAP", "immediate native pair; no recharge delay");
            } else
            {
                DllLogger::Log("DOUBLETAP", "second discharge not confirmed as one shot; no retry");
            }
            return result;
        } __finally
        {
            if (locked)
            {
                InterlockedExchange(&s_ProcessThread, 0);
                ReleaseSRWLockExclusive(&s_Process);
            }
            InterlockedDecrement(&s_Active);
        }
    }

    // Refresh the local weapon context on its native update thread. This observer
    // does not accumulate charge or impose a minimum interval between native pairs.
    static void ProcessUpdate(uintptr_t weapon)
    {
        if (!TryAcquireSRWLockExclusive(&s_Process)) return;
        __try
        {
            InterlockedExchange(&s_ProcessThread, static_cast<LONG>(GetCurrentThreadId()));
            LocalContext c = {};
            if (!ReadLocalWeapon(weapon, c))
            {
                // Other actors' updates must not erase the local weapon context.
                if (s_Burst.weapon == weapon) ResetBurst();
                return;
            }
            WeaponPhase phase = {};
            SharedInput::LeftButtonSnapshot input = {};
            if (!Enabled() || !OrdinaryWeapon(weapon) || !ReadPhase(weapon, phase) ||
                !SupportedPhase(phase) ||
                !SharedInput::ReadLeftButton(UIMenu::GetMenuSharedState(), input))
            {
                ResetBurst();
                return;
            }
            const ULONGLONG now = GetTickCount64();
            s_Burst = {weapon, c.owner, c.manager, now};
            InterlockedExchange(&s_GameThread, static_cast<LONG>(GetCurrentThreadId()));
        } __finally
        {
            InterlockedExchange(&s_ProcessThread, 0);
            ReleaseSRWLockExclusive(&s_Process);
        }
    }

    static __int64 __fastcall UpdateHook(uintptr_t weapon, uint32_t elapsed)
    {
        InterlockedIncrement(&s_Active);
        __try
        {
            ProcessUpdate(weapon);
            // Exactly one original update with unchanged elapsed: no time scaling,
            // repeated update, animation-rate write, packet injection or forced Stop.
            return reinterpret_cast<UpdateFn>(s_UpdateDetour.trampoline)(weapon, elapsed);
        } __finally
        {
            InterlockedDecrement(&s_Active);
        }
    }

    static bool ResolveAddresses()
    {
        if (s_FireAddress && s_UpdateAddress && s_WeaponAddress) return true;
        const ULONGLONG now = GetTickCount64();
        if (s_LastResolve && now - s_LastResolve < 5000)
        {
            SetLastError(ERROR_RETRY);
            return false;
        }
        s_LastResolve = now;
        if (!s_FireAddress) s_FireAddress = Memory::FindUniquePattern(GAME_MODULE, kFirePattern, kFireMask);
        if (!s_UpdateAddress) s_UpdateAddress = Memory::FindUniquePattern(GAME_MODULE, kUpdatePattern, kUpdateMask);
        if (!s_WeaponAddress) s_WeaponAddress = Memory::FindUniquePattern(GAME_MODULE, kWeaponPattern, kWeaponMask);
        if (!s_FireAddress || !s_UpdateAddress || !s_WeaponAddress)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        return true;
    }

    static bool WaitForIdle()
    {
        const ULONGLONG start = GetTickCount64();
        while (AtomicRead(s_Active))
        {
            if (static_cast<DWORD>(AtomicRead(s_ProcessThread)) == GetCurrentThreadId())
            {
                SetLastError(ERROR_BUSY);
                return false;
            }
            if (GetTickCount64() - start >= 3000)
            {
                SetLastError(ERROR_TIMEOUT);
                return false;
            }
            Sleep(1); // Lifecycle only, never delays the game update or a shot.
        }
        return true;
    }

    static bool DisableLocked()
    {
        InterlockedExchange(&s_Enabled, 0);
        InterlockedExchange(&s_Requested, 0);
        if (!WaitForIdle()) return false;
        const bool updateOff = RetainedDetourDisable(&s_UpdateDetour) != FALSE;
        const DWORD updateError = GetLastError();
        const bool fireOff = RetainedDetourDisable(&s_FireDetour) != FALSE;
        const DWORD fireError = GetLastError();
        if (!updateOff || !fireOff)
        {
            SetLastError(!updateOff ? updateError : fireError);
            return false;
        }
        if (!WaitForIdle()) return false;
        AcquireSRWLockExclusive(&s_Process);
        ResetBurst();
        ReleaseSRWLockExclusive(&s_Process);
        return true;
    }
} // namespace

void DoubleTap::Run()
{
    InterlockedExchange(&s_Requested, isDoubleTap ? 1 : 0);
    InterlockedExchange64(&s_ControlTick, static_cast<LONG64>(GetTickCount64()));
}

bool DoubleTap::TryInstall()
{
    AcquireSRWLockExclusive(&s_Lifecycle);
    bool ok = AtomicRead(s_Enabled) != 0;
    if (!ok && ResolveAddresses())
    {
        // Verified entries: MOV RAX,RSP(3)+MOV [RAX+18h],RBX(4).
        ok = RetainedDetourEnable(&s_FireDetour, s_FireAddress,
                                  reinterpret_cast<void *>(&FireHook), 7) &&
             RetainedDetourEnable(&s_UpdateDetour, s_UpdateAddress,
                                  reinterpret_cast<void *>(&UpdateHook), 7);
        if (ok)
        {
            AcquireSRWLockExclusive(&s_Process);
            ResetBurst();
            SharedInput::LeftButtonSnapshot input = {};
            SharedInput::ReadLeftButton(UIMenu::GetMenuSharedState(), input);
            InterlockedExchange(&s_ConsumedPressSeq, static_cast<LONG>(input.pressSeq));
            InterlockedExchange(&s_Faulted, 0);
            ReleaseSRWLockExclusive(&s_Process);
            InterlockedExchange64(&s_ControlTick, static_cast<LONG64>(GetTickCount64()));
            InterlockedExchange(&s_Requested, 1);
            InterlockedExchange(&s_Enabled, 1);
            DllLogger::Log("DOUBLETAP", "immediate two-shot burst enabled; no recharge delay");
        } else
        {
            const DWORD error = GetLastError();
            DisableLocked();
            SetLastError(error);
        }
    }
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&s_Lifecycle);
    SetLastError(error);
    return ok;
}

bool DoubleTap::TryUninstall()
{
    AcquireSRWLockExclusive(&s_Lifecycle);
    const bool ok = DisableLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&s_Lifecycle);
    SetLastError(error);
    return ok;
}

void DoubleTap::Install()
{
    (void) TryInstall();
}

void DoubleTap::Uninstall()
{
    (void) TryUninstall();
}

bool DoubleTap::IsRunning()
{
    return AtomicRead(s_Enabled) != 0;
}
