#include "features/common/RetainedDetour.h"
#include "RespawnFade.h"
#include "../../../../Shared/ConfigValidation.h"
#include "Respawn.h"
#include "memory.h"
#include "menu.h"
#include "shared.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

namespace Respawn
{
    int g_RespawnIntervalMs = 3000;
    bool isTriggerRespawnByTimer = false;
    bool isTriggerRespawnByHealthThreshold = false;
    bool isTriggerRespawnByKey = true;
    float healthThreshold = 134.0f;

    static volatile LONG s_Running = 0;
    static volatile LONG s_StopFlag = 0;
    static HANDLE s_Thread = nullptr;
    static SRWLOCK s_ConfigLock = SRWLOCK_INIT;

    struct WorkerConfig
    {
        bool timer, health, key;
        int interval;
    };

    static WorkerConfig s_Config{};

    static void PublishConfig()
    {
        AcquireSRWLockExclusive(&s_ConfigLock);
        s_Config = {
            isTriggerRespawnByTimer, isTriggerRespawnByHealthThreshold, isTriggerRespawnByKey,
            ConfigValidation::RespawnInterval(g_RespawnIntervalMs)
        };
        ReleaseSRWLockExclusive(&s_ConfigLock);
    }

    static WorkerConfig ReadConfig()
    {
        AcquireSRWLockShared(&s_ConfigLock);
        const auto c = s_Config;
        ReleaseSRWLockShared(&s_ConfigLock);
        return c;
    }

    static uintptr_t s_PatchAddr = 0;
    static uintptr_t s_JgTarget = 0;
    static volatile LONG s_Armed = 0;
    static volatile LONG s_HealthTrigger = 0;
    static volatile LONG s_HealthArmed = 1;

    static LPVOID s_Trampoline = nullptr;
    static bool s_Installed = false;
    static bool s_PatchPublished = false;
    static RetainedDetour s_Detour = {0};
    static SRWLOCK s_LifecycleLock = SRWLOCK_INIT;

    // original code jle ...  (0F 8E rel32, 6 Bytes)
    static constexpr BYTE kPattern[] = {
        0x0F, 0x8E, 0x00, 0x00, 0x00, 0x00, // jle loc_7FF610748177
        0xE8, 0x00, 0x00, 0x00, 0x00, // call Clock_GetElapsedMillisecondsQPC
        0x2B, 0x87, 0x00, 0x00, 0x00, 0x00, // sub eax, [rdi+0AF50h]
        0x48, 0x8B, 0x8F, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rdi+0B230h]
        0x69, 0x91, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // imul edx, [rcx+80h], 3E8h
        0x3B, 0xC2, // cmp eax, edx
    };
    static constexpr char kMask[] =
            "**????" // jle loc_7FF610748177
            "*????" // call Clock_GetElapsedMillisecondsQPC
            "**????" // sub eax, [rdi+0AF50h]
            "***????" // mov rcx, [rdi+0B230h]
            "**????????" // imul edx, [rcx+80h], 3E8h
            "**"; // cmp eax, edx
    static_assert(sizeof(kPattern) == sizeof(kMask) - 1, "AOB/mask length mismatch");

    static bool ResolveAddress()
    {
        if (s_PatchAddr)
            return true;
        if (const uintptr_t m = Memory::FindUniquePattern(GAME_MODULE, kPattern, kMask))
        {
            s_PatchAddr = m;
            const int32_t rel =
                    *reinterpret_cast<const int32_t *>(m + 2);
            s_JgTarget = m + 6 + static_cast<int64_t>(rel);
        }
        return s_PatchAddr != 0;
    }

    static size_t BuildTrampoline(BYTE *c, uintptr_t patchAddr, uintptr_t jgTarget,
                                  uintptr_t pArmed)
    {
        size_t i = 0;

        // pushfq
        c[i++] = 0x9C;

        // mov r10, imm64
        c[i++] = 0x49;
        c[i++] = 0xBA;
        memcpy(&c[i], &pArmed, 8);
        i += 8;

        // cmp dword [r10], 0
        c[i++] = 0x41;
        c[i++] = 0x83;
        c[i++] = 0x3A;
        c[i++] = 0x00;

        // je .not_armed
        c[i++] = 0x74;
        size_t jeOffset = i;
        i += 1;

        c[i++] = 0x9D;

        // mov dword [r10], 0 (same width as the publishing InterlockedExchange)
        c[i++] = 0x41;
        c[i++] = 0xC7;
        c[i++] = 0x02;
        const uint32_t cleared = 0;
        memcpy(c + i, &cleared, sizeof(cleared));
        i += sizeof(cleared);

        // jg jgTarget
        c[i++] = 0x0F;
        c[i++] = 0x8F;
        int32_t relJgArmed = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(c + i) + 4, jgTarget, relJgArmed))return 0;
        memcpy(&c[i], &relJgArmed, 4);
        i += 4;

        // jmp patchAddr+6
        c[i++] = 0xE9;
        int32_t relFall2 = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(c + i) + 4, patchAddr + 6, relFall2))return 0;
        memcpy(&c[i], &relFall2, 4);
        i += 4;

        size_t notArmed = i;
        c[jeOffset] = static_cast<BYTE>(notArmed - (jeOffset + 1));

        // popfq
        c[i++] = 0x9D;

        // jle jgTarget
        c[i++] = 0x0F;
        c[i++] = 0x8E;
        int32_t relJg = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(c + i) + 4, jgTarget, relJg))return 0;
        memcpy(&c[i], &relJg, 4);
        i += 4;

        // jmp patchAddr+6  original fall-through
        c[i++] = 0xE9;
        int32_t relFall = 0;
        if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(c + i) + 4, patchAddr + 6, relFall))return 0;
        memcpy(&c[i], &relFall, 4);
        i += 4;

        return i;
    }

    static bool WriteJump(uintptr_t from, LPVOID to, size_t total)
    {
        const BOOL ok = RetainedDetourEnable(&s_Detour, from, to, total);
        // A failed post-write finalization still leaves entry restoration responsibility.
        s_PatchPublished = s_Detour.restorePending != FALSE;
        return ok != FALSE;
    }

    static void TriggerRespawn()
    {
        if (!ResolveAddress())
            return;
        // Ticket precedes the arm consumed later on the native game thread.
        // Only actual native fade-out enqueue can activate visual suppression.
        RespawnFade::Arm(RespawnFade::RespawnClient);
        InterlockedExchange(&s_Armed, 1);
        InterlockedExchange(&s_HealthArmed, 0);
    }

    void Run()
    {
        PublishConfig();
        if (!InterlockedCompareExchange(&s_Running, 0, 0))
            return;
        MultiplayerMatch::Prime();
        if (!isTriggerRespawnByHealthThreshold)
            return;

        float health = 0.0f;
        const uintptr_t healthAddr = Memory::ResolveAddress(HEALTH_EXPR);
        if (!healthAddr)
            return;
        if (!Memory::SafeReadFloat(healthAddr, health))
            return;

        if (health > healthThreshold)
        {
            InterlockedExchange(&s_HealthArmed, 1);
            return;
        }

        if (health > 0.0f && health <= healthThreshold && InterlockedCompareExchange(&s_HealthArmed, 0, 0))
        {
            InterlockedExchange(&s_HealthTrigger, 1);
            InterlockedExchange(&s_HealthArmed, 0);
        }
    }

    static DWORD WINAPI RespawnThreadProc(LPVOID)
    {
        DWORD lastTimerTick = GetTickCount();
        static LONG lastKeySeq = 0;

        while (!InterlockedCompareExchange(&s_StopFlag, 0, 0))
        {
            const auto config = ReadConfig();
            Sleep(50);

            if (!ResolveAddress())
                continue;

            bool shouldTrigger = false;
            DWORD now = GetTickCount();

            if (config.timer)
            {
                if (now - lastTimerTick >= static_cast<DWORD>(config.interval))
                {
                    shouldTrigger = true;
                    lastTimerTick = now;
                }
            }
            if (config.health)
            {
                if (InterlockedExchange(&s_HealthTrigger, 0))
                {
                    shouldTrigger = true;
                }
            }
            if (config.key)
            {
                if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
                {
                    const LONG seq = static_cast<LONG>(ms->respawnKeySeq);
                    if (seq != lastKeySeq)
                    {
                        lastKeySeq = seq;
                        shouldTrigger = true;
                    }
                }
            }

            if (shouldTrigger)
            {
                TriggerRespawn();
            }
        }
        return 0;
    }

    static void UninstallLocked();

    static void InstallLocked()
    {
        if (s_Thread || s_PatchPublished)return;
        PublishConfig();
        if (InterlockedExchange(&s_Running, 1))
            return;
        if (!ResolveAddress())
        {
            InterlockedExchange(&s_Running, 0);
            return;
        }

        if (!s_Trampoline)
            s_Trampoline = Memory::AllocateNear(s_PatchAddr);
        if (!s_Trampoline)
        {
            InterlockedExchange(&s_Running, 0);
            return;
        }

        if (!s_Detour.created)
        {
            auto *c = static_cast<BYTE *>(s_Trampoline);
            const size_t sz = BuildTrampoline(c, s_PatchAddr, s_JgTarget,
                                              reinterpret_cast<uintptr_t>(&s_Armed));
            if (!sz || !FlushInstructionCache(GetCurrentProcess(), c, sz))
            {
                InterlockedExchange(&s_Running, 0);
                return;
            }
        }

        InterlockedExchange(&s_Armed, 0);
        if (!RespawnFade::Acquire(RespawnFade::RespawnClient) ||
            !WriteJump(s_PatchAddr, s_Trampoline, 6))
        {
            const DWORD error = GetLastError();
            UninstallLocked();
            SetLastError(error);
            return;
        }
        s_Installed = true;

        InterlockedExchange(&s_StopFlag, 0);
        InterlockedExchange(&s_HealthTrigger, 0);
        InterlockedExchange(&s_HealthArmed, 1);
        s_Thread = CreateThread(nullptr, 0, RespawnThreadProc, nullptr, 0, nullptr);
        if (!s_Thread)
        {
            const DWORD error = GetLastError();
            UninstallLocked();
            SetLastError(error);
        }
    }

    bool StopAndJoin()
    {
        InterlockedExchange(&s_Running, 0);
        InterlockedExchange(&s_StopFlag, 1);
        if (s_Thread)
        {
            const DWORD wait = WaitForSingleObject(s_Thread, 3000);
            if (wait != WAIT_OBJECT_0)
            {
                const DWORD error = wait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
                SetLastError(error);
                return false;
            }
            CloseHandle(s_Thread);
            s_Thread = nullptr;
        }

        InterlockedExchange(&s_Armed, 0);
        RespawnFade::Cancel(RespawnFade::RespawnClient);
        return true;
    }

    static void UninstallLocked()
    {
        if (!StopAndJoin()) return;
        if (!RetainedDetourDisable(&s_Detour)) return;
        s_Installed = false;
        s_PatchPublished = false;
        if (!RespawnFade::Release(RespawnFade::RespawnClient)) return;
        // Published stub and backend trampoline remain retained.
    }

    void Uninstall()
    {
        AcquireSRWLockExclusive(&s_LifecycleLock);
        UninstallLocked();
        const DWORD error = GetLastError();
        ReleaseSRWLockExclusive(&s_LifecycleLock);
        SetLastError(error);
    }

    void Install()
    {
        AcquireSRWLockExclusive(&s_LifecycleLock);
        InstallLocked();
        const DWORD error = GetLastError();
        ReleaseSRWLockExclusive(&s_LifecycleLock);
        SetLastError(error);
    }

    bool IsRunning()
    {
        return InterlockedCompareExchange(&s_Running, 0, 0) != 0;
    }
}
