#include "Spinbot.h"
#include "memory.h"
#include "features.h"
#include "utils/DllLogger.h"
#include "../../../../include/minhook/include/MinHook.h"
#include <Windows.h>
#include <psapi.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

bool Spinbot::isEnabled = false;
float Spinbot::yawStep = 90.0f;
int Spinbot::intervalMs = 100;

namespace
{
    static constexpr BYTE kPatchPattern[] = {
        0xF3, 0x0F, 0x11, 0x74, 0x24, 0x00, // movss [rsp+88h+var_50], xmm6
        0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x00, // movss [rsp+88h+var_58], xmm7
        0x66, 0x44, 0x89, 0x7C, 0x24, 0x00, // mov [rsp+88h+var_60], r15w
    };
    static constexpr char kPatchMask[] =
            "*****?" // movss [rsp+88h+var_50], xmm6
            "*****?" // movss [rsp+88h+var_58], xmm7
            "*****?"; // mov [rsp+88h+var_60], r15w
    static_assert(sizeof(kPatchPattern) == sizeof(kPatchMask) - 1, "AOB/mask length mismatch");
    const BYTE kOriginalInstr[] = {0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x30};
#define kAngleScale 65536
#define kFullTurn (360 * kAngleScale)
#define kStubCapacity 0x1000

    typedef struct __declspec(align(8)) WireState
    {
        volatile LONG phase;
        volatile LONG step;
        volatile LONG enabled;
        float scale;
        void *volatile actor;
    } WireState;

    WireState g_wire = {0, 90 * kAngleScale, 0, (float) kAngleScale, NULL};
    C_ASSERT(offsetof
        (WireState
            ,
            phase
        )
        ==
        0
        &&
        offsetof(WireState, step)
        ==
        4
        &&
        offsetof(WireState, enabled)
        ==
        8
        &&
        offsetof(WireState, scale)
        ==
        12
        &&
        offsetof(WireState, actor)
        ==
        16
        &&
        sizeof
        (uintptr_t)
        ==
        8
    );

    static const BYTE kStubTemplate[] = {
        0x49, 0xBA, 0, 0, 0, 0, 0, 0, 0, 0,
        0x41, 0x83, 0x7A, 0x08, 0x00,
        0x74, 0x1C,
        0x49, 0x3B, 0x5A, 0x10,
        0x75, 0x16,
        0x41, 0x8B, 0x02,
        0xF3, 0x0F, 0x2A, 0xF8,
        0xF3, 0x41, 0x0F, 0x5E, 0x7A, 0x0C,
        0xC7, 0x44, 0x24, 0x38, 0, 0, 0x70, 0xC2,
        0x90,
        0xF3, 0x0F, 0x11, 0x7C, 0x24, 0x30, // 45:
        0xE9, 0, 0, 0, 0
    }; // 5
#define kStubSize sizeof(kStubTemplate)
    C_ASSERT(kStubSize

        ==
        56
        &&
        kStubSize
        <=
        kStubCapacity
    );
    C_ASSERT(
        sizeof
        (kPatchPattern)
        ==
        sizeof
        (kPatchMask)
        -
        1
    );

    SRWLOCK g_lock = SRWLOCK_INIT;
    uintptr_t g_moduleBase = 0;
    uintptr_t g_patchAddr = 0;
    BYTE *g_shellcode = NULL;
    void *g_trampoline = NULL;
    bool g_stubReady = false;
    bool g_hookCreated = false;
    bool g_settled = true;
    bool g_attempted = false;
    bool g_lastRequested = false;
    ULONGLONG g_lastAttempt = 0;
    LONGLONG g_frequency = 0;
    LONGLONG g_lastCounter = 0;
    double g_phaseUnits = 0.0;
    bool g_clockRunning = false;
    bool g_clockFaultRecorded = false;

    bool PublishPhaseAt(LONGLONG counter)
    {
        if (!g_clockRunning || counter < 0 || g_frequency <= 0) return false;
        if (counter < g_lastCounter) return false; // do not invent elapsed time
        const ULONGLONG ticks = (ULONGLONG) counter - (ULONGLONG) g_lastCounter;
        // g_wire.step is Q16 degrees (yawStep × 65536).  Spin rate = yawStep degrees
        // per intervalMs milliseconds, so convert elapsed seconds into per-interval
        // steps via (1000 / intervalMs).  The default interval 100 ms reproduces the
        // former fixed ×10 factor.
        const int ms = Spinbot::intervalMs > 0 ? Spinbot::intervalMs : 100;
        const double delta = ((double) ticks / (double) g_frequency) *
                             (double) g_wire.step * (1000.0 / (double) ms);
        g_phaseUnits = fmod(g_phaseUnits + delta, (double) kFullTurn);
        g_lastCounter = counter;
        LONG phase = (LONG) (g_phaseUnits + 0.5);
        if (phase >= kFullTurn) phase = 0;
        InterlockedExchange(&g_wire.phase, phase);
        return true;
    }

    bool RefreshPhase()
    {
        LARGE_INTEGER now = {0};
        const bool ok = QueryPerformanceCounter(&now) != FALSE &&
                        PublishPhaseAt(now.QuadPart);
        if (!ok && !g_clockFaultRecorded)
            DllLogger::Log("SPINBOT", "clock unavailable; last angle retained");
        g_clockFaultRecorded = !ok;
        return ok;
    }

    bool StartClock()
    {
        LARGE_INTEGER frequency = {0}, now = {0};
        if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0 ||
            !QueryPerformanceCounter(&now) || now.QuadPart < 0)
            return false;
        g_frequency = frequency.QuadPart;
        g_lastCounter = now.QuadPart;
        g_phaseUnits = 0.0;
        g_clockRunning = true;
        g_clockFaultRecorded = false;
        InterlockedExchange(&g_wire.phase, 0);
        return true;
    }

    bool Fail(DWORD error, const char *stage)
    {
        DllLogger::Log("SPINBOT", stage);
        DllLogger::LogAddr("SPINBOT", "error=", error, "");
        SetLastError(error);
        return false;
    }

    bool CheckedAdd(uintptr_t base, SIZE_T size, uintptr_t *out)
    {
        if (size > UINTPTR_MAX - base) return false;
        *out = base + size;
        return true;
    }

    bool ReadExact(uintptr_t address, void *out, SIZE_T size)
    {
        SIZE_T bytes = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), (const void *) address,
                               out, size, &bytes))
            return false;
        if (bytes == size) return true;
        SetLastError(ERROR_PARTIAL_COPY);
        return false;
    }

    uintptr_t LocalActor()
    {
        // GAME_SESSION is the existing RIP-resolved MultiplayerManager pointer word.
        const uintptr_t slot = Memory::ResolveAddress(GAME_SESSION);
        uintptr_t manager = 0, first = 0, last = 0, actor = 0;
        uintptr_t indexField = 0, beginField = 0, endField = 0;
        uint32_t index = 0;
        if (!slot || !Memory::SafeReadPtr(slot, manager) || !manager ||
            !CheckedAdd(manager, 0x15C8, &indexField) ||
            !CheckedAdd(manager, 0x1F18, &beginField) ||
            !CheckedAdd(manager, 0x1F20, &endField) ||
            !Memory::SafeReadInt(indexField, index) ||
            !Memory::SafeReadPtr(beginField, first) ||
            !Memory::SafeReadPtr(endField, last) || !first || last < first ||
            (last - first) % sizeof(uintptr_t) ||
            index >= (last - first) / sizeof(uintptr_t) ||
            !Memory::SafeReadPtr(first + (uintptr_t) index * sizeof(uintptr_t), actor))
            return 0;
        return actor;
    }

    bool BuildStub(uintptr_t stub, BYTE *code)
    {
        uintptr_t end = 0, back = 0;
        int32_t displacement = 0;
        if (!CheckedAdd(stub, kStubSize, &end) ||
            !CheckedAdd(g_patchAddr, sizeof(kOriginalInstr), &back) ||
            !Memory::TryRel32(end, back, displacement))
            return Fail(ERROR_INVALID_ADDRESS, "return jump outside rel32");
        memcpy(code, kStubTemplate, kStubSize);
        const uintptr_t data = (uintptr_t) &g_wire;
        memcpy(code + 2, &data, sizeof(data));
        memcpy(code + 52, &displacement, sizeof(displacement));
        return true;
    }

    bool PrepareStub()
    {
        const uintptr_t module = Memory::GetModuleBase(GAME_MODULE);
        if (!module) return Fail(ERROR_MOD_NOT_FOUND, "module unavailable");
        if (g_moduleBase && module != g_moduleBase)
            return Fail(ERROR_INVALID_ADDRESS, "module changed; retained stub not reused");
        if (!g_patchAddr)
        {
            const uintptr_t match = Memory::FindUniquePattern(GAME_MODULE, kPatchPattern, kPatchMask);
            MODULEINFO info = {0};
            if (!match || !GetModuleInformation(GetCurrentProcess(),
                                                (HMODULE) module, &info, sizeof(info)) ||
                match < module || match - module > info.SizeOfImage ||
                sizeof(kPatchPattern) > info.SizeOfImage - (match - module))
                return Fail(ERROR_INVALID_ADDRESS, "patch pattern outside module");
            uintptr_t patch = 0;
            if (!CheckedAdd(match, 6, &patch))
                return Fail(ERROR_ARITHMETIC_OVERFLOW, "patch address overflow");
            BYTE original[sizeof(kOriginalInstr)] = {0};
            if (!ReadExact(patch, original, sizeof(original))) return false;
            if (memcmp(original, kOriginalInstr, sizeof(original)))
                return Fail(ERROR_INVALID_DATA, "patch bytes changed before install");
            g_moduleBase = module;
            g_patchAddr = patch;
        }
        if (g_stubReady) return true; // Never rewrite an already published stub.
        if (!g_shellcode)
        {
            g_shellcode = (BYTE *) Memory::AllocateNear(g_patchAddr);
            if (!g_shellcode) return Fail(ERROR_NOT_ENOUGH_MEMORY, "near allocation failed");
        }
        BYTE code[kStubSize] = {0};
        if (!BuildStub((uintptr_t) g_shellcode, code)) return false;
        if (!Memory::WriteBytes((uintptr_t) g_shellcode, code, sizeof(code))) return false;
        BYTE verified[kStubSize] = {0};
        if (!ReadExact((uintptr_t) g_shellcode, verified, sizeof(verified)) ||
            memcmp(verified, code, sizeof(code)) != 0)
            return Fail(ERROR_WRITE_FAULT, "stub verification failed");
        DWORD oldProt = 0;
        if (!VirtualProtect(g_shellcode, kStubCapacity, PAGE_EXECUTE_READ, &oldProt))
            return Fail(GetLastError(), "stub protection failed; not published");
        if (!FlushInstructionCache(GetCurrentProcess(), g_shellcode, sizeof(code)))
            return Fail(GetLastError(), "stub cache flush failed; not published");
        g_stubReady = true;
        return true;
    }

    bool VerifyEntry(bool enabled)
    {
        BYTE bytes[sizeof(kOriginalInstr)] = {0};
        if (!ReadExact(g_patchAddr, bytes, sizeof(bytes))) return false;
        if (!enabled)
            return !memcmp(bytes, kOriginalInstr, sizeof(bytes)) ||
                   Fail(ERROR_WRITE_FAULT, "restoration not verified");
        // Existing MinHook replaces five bytes through a nearby absolute relay.
        if (bytes[0] != 0xE9 || bytes[5] != kOriginalInstr[5])
            return Fail(ERROR_WRITE_FAULT, "entry patch not verified");
        int32_t displacement = 0;
        memcpy(&displacement, bytes + 1, sizeof(displacement));
        uintptr_t next = 0, relay = 0;
        if (!CheckedAdd(g_patchAddr, 5, &next)) return false;
        if (displacement >= 0)
        {
            if (!CheckedAdd(next, (SIZE_T) displacement, &relay)) return false;
        } else
        {
            const uintptr_t distance = (uintptr_t) (-(int64_t) displacement);
            if (distance > next) return false;
            relay = next - distance;
        }
        BYTE relayBytes[14] = {0};
        if (!ReadExact(relay, relayBytes, sizeof(relayBytes))) return false;
        static const BYTE jump[] = {0xFF, 0x25, 0, 0, 0, 0};
        uintptr_t destination = 0;
        memcpy(&destination, relayBytes + 6, sizeof(destination));
        return (!memcmp(relayBytes, jump, sizeof(jump)) &&
                destination == (uintptr_t) g_shellcode) ||
               Fail(ERROR_WRITE_FAULT, "relay destination not verified");
    }

    bool ApplyState(bool enabled)
    {
        if (enabled)
        {
            if (!PrepareStub()) return false;
            if (!g_hookCreated)
            {
                const MH_STATUS initialized = MH_Initialize();
                if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED)
                    return Fail(ERROR_INVALID_FUNCTION, "detour initialization failed");
                const MH_STATUS created = MH_CreateHook((void *) g_patchAddr,
                                                        g_shellcode, &g_trampoline);
                if (created != MH_OK) return Fail(ERROR_INVALID_FUNCTION, MH_StatusToString(created));
                g_hookCreated = true;
            }
            if (!FlushInstructionCache(GetCurrentProcess(), g_trampoline, 64))
                return Fail(GetLastError(), "backend cache flush failed");
        } else if (!g_hookCreated)
        {
            return true;
        }
        const MH_STATUS status = enabled
                                     ? MH_EnableHook((void *) g_patchAddr)
                                     : MH_DisableHook((void *) g_patchAddr);
        if (status != MH_OK && status != (enabled ? MH_ERROR_ENABLED : MH_ERROR_DISABLED))
            return Fail(ERROR_RETRY, MH_StatusToString(status));
        return VerifyEntry(enabled);
    }
} // namespace

void Spinbot::SetEnabled(bool enabled)
{
    AcquireSRWLockExclusive(&g_lock);
    do
    {
        // Actor identity is refreshed from the same manager chain used by the sender.
        // No host field is written; an unavailable identity leaves outgoing yaw native.
        InterlockedExchangePointer(&g_wire.actor,
                                   enabled ? (void *) LocalActor() : NULL);
        if (!enabled)
        {
            InterlockedExchange(&g_wire.enabled, 0);
            g_clockRunning = false;
        } else if (g_clockRunning)
        {
            RefreshPhase(); // runs even when the installed state is already settled
        }
        if (g_settled && enabled == Spinbot::isEnabled) break;
        const ULONGLONG now = GetTickCount64();
        if (g_attempted && enabled == g_lastRequested && now - g_lastAttempt < 1000) break;
        g_attempted = true;
        g_lastRequested = enabled;
        g_lastAttempt = now;
        if (enabled && !g_clockRunning && !StartClock())
        {
            g_settled = false;
            Fail(ERROR_NOT_SUPPORTED, "high-resolution clock unavailable; not enabled");
            break;
        }
        g_settled = ApplyState(enabled);
        if (!g_settled) break; // Applied state never advances on an incomplete patch.
        if (enabled)
        {
            if (!StartClock())
            {
                g_settled = false;
                Fail(ERROR_NOT_SUPPORTED, "clock unavailable after install; native arguments retained");
                break;
            }
            InterlockedExchange(&g_wire.enabled, 1);
        }
        Spinbot::isEnabled = enabled;
        DllLogger::Log("SPINBOT", enabled
                                      ? "enabled; elapsed-time yaw (degrees/100ms), outgoing pitch=90"
                                      : "disabled; stub/relay/trampoline retained");
        // No FreeNear/RemoveHook/Uninitialize: restoring the entry is not quiescence.
    } while (0);
    ReleaseSRWLockExclusive(&g_lock);
}

void Spinbot::Install()
{
    SetEnabled(true);
}

void Spinbot::Uninstall()
{
    SetEnabled(false);
}

void Spinbot::SetStep(float step)
{
    // Ordered comparisons reject NaN and both infinities without a math helper.
    if (!(step > 0.0f && step <= 360.0f)) return;
    // The accepted range is positive and bounded; ties round away from zero.
    const LONG units = (LONG) ((double) step * kAngleScale + 0.5);
    if (units <= 0 || units > kFullTurn) return;
    AcquireSRWLockExclusive(&g_lock);
    if (g_clockRunning) RefreshPhase(); // finish old-rate interval before editing
    yawStep = step;
    InterlockedExchange(&g_wire.step, units);
    ReleaseSRWLockExclusive(&g_lock);
}

void Spinbot::SetInterval(int ms)
{
    if (ms <= 0 || ms > 10000) return;
    AcquireSRWLockExclusive(&g_lock);
    if (g_clockRunning) RefreshPhase(); // finish old-rate interval before editing
    intervalMs = ms;
    ReleaseSRWLockExclusive(&g_lock);
}
