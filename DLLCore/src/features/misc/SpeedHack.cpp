#include "../../RetainedNativeDetour.h"
#include "../../../../Shared/ConfigValidation.h"
#include "SpeedHack.h"
#include <Windows.h>
#include <stdint.h>

bool SpeedHack::isEnabled = false;
float SpeedHack::speedMultiplier = 1.0f;

static bool g_installed = false;
static uintptr_t g_originalQPC = 0;
static LPVOID g_trampoline = nullptr;

typedef BOOL (WINAPI *QPC_t)(LARGE_INTEGER *);

static SRWLOCK g_cs = SRWLOCK_INIT;
static volatile LONG64 g_Config = 0;

void SpeedHack::SetConfig(bool enabled, float multiplier)
{
    multiplier = ConfigValidation::QpcMultiplier(multiplier);
    uint32_t bits = 0;
    memcpy(&bits, &multiplier, sizeof(bits));
    InterlockedExchange64(&g_Config, static_cast<LONG64>((uint64_t(bits) << 32) | (enabled ? 1u : 0u)));
}

// Base + Offset state — rebase on multiplier change so time never goes
// backwards.
static LONGLONG g_baseReal = 0;
static LONGLONG g_baseVirtual = 0;
static float g_activeMultiplier = 1.0f;

static BOOL WINAPI HookedQPC(LARGE_INTEGER *lpPerformanceCount)
{
    if (const BOOL result = static_cast<QPC_t>(g_trampoline)(lpPerformanceCount);
        !result || !lpPerformanceCount)
        return result;

    const auto config = static_cast<uint64_t>(InterlockedCompareExchange64(&g_Config, 0, 0));
    const bool enabled = (config & 1) != 0;
    const uint32_t bits = uint32_t(config >> 32);
    float multi = 1.f;
    memcpy(&multi, &bits, sizeof(multi));
    multi = ConfigValidation::QpcMultiplier(multi);
    const LONGLONG realNow = lpPerformanceCount->QuadPart;

    AcquireSRWLockExclusive(&g_cs);

    if (!enabled || multi == 1.0f)
    {
        if (g_baseReal != 0)
        {
            g_baseVirtual += static_cast<LONGLONG>(
                static_cast<double>(realNow - g_baseReal) * g_activeMultiplier);
            g_baseReal = realNow;
            g_activeMultiplier = 1.0f;
            lpPerformanceCount->QuadPart = g_baseVirtual;
        }
        ReleaseSRWLockExclusive(&g_cs);
        return TRUE;
    }

    if (g_baseReal == 0 || g_activeMultiplier != multi)
    {
        if (g_baseReal != 0)
        {
            g_baseVirtual += static_cast<LONGLONG>(
                static_cast<double>(realNow - g_baseReal) * g_activeMultiplier);
        } else
        {
            g_baseVirtual = realNow;
        }
        g_baseReal = realNow;
        g_activeMultiplier = multi;
    }

    lpPerformanceCount->QuadPart =
            g_baseVirtual +
            static_cast<LONGLONG>(static_cast<double>(realNow - g_baseReal) * multi);

    ReleaseSRWLockExclusive(&g_cs);

    return TRUE;
}

void SpeedHack::Install()
{
    if (g_installed)return;
    HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (!kernel)return;
    auto target = reinterpret_cast<void *>(GetProcAddress(kernel, "QueryPerformanceCounter"));
    if (!target)return;
    g_originalQPC = reinterpret_cast<uintptr_t>(target);
    if (!RetainedNativeDetour::Attach(target, reinterpret_cast<void *>(HookedQPC), &g_trampoline))return;
    g_installed = true;
}

void SpeedHack::Uninstall()
{
    if (!g_installed)return;
    if (!RetainedNativeDetour::Disable(reinterpret_cast<void *>(g_originalQPC)))return;
    g_installed = false;
    // SRW state and the trampoline remain valid for a prefetched/in-flight call.
}
