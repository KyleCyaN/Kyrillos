#include "../../Shared/RuntimeLogging.h"
#include "AntiDebugger.h"
#include <stddef.h>
#include <stdint.h>
#include <intrin.h>
#include <windows.h>
#include <winternl.h>

#include "EncStr.h"

namespace Encrypto::AntiDebugger
{
    typedef NTSTATUS (NTAPI *pNtQueryInformationProcess_t)(HANDLE, DWORD, PVOID,
                                                           ULONG, PULONG);

    typedef NTSTATUS (NTAPI *pNtSetInformationThread_t)(HANDLE, DWORD, PVOID, ULONG);

    typedef NTSTATUS (NTAPI *pNtClose_t)(HANDLE);

#ifndef ProcessDebugPort
#define ProcessDebugPort 7
#endif
#ifndef ProcessDebugFlags
#define ProcessDebugFlags 31
#endif
#ifndef ThreadHideFromDebugger
#define ThreadHideFromDebugger 0x11
#endif

    bool CheckDebuggerPresent()
    {
        return IsDebuggerPresent() != FALSE;
    }

    static Observation RemoteObservation()
    {
        BOOL present = FALSE;
        if (!CheckRemoteDebuggerPresent(GetCurrentProcess(), &present))
            return {
                DetectionState::Unavailable, GetLastError()
            };
        return {present ? DetectionState::Detected : DetectionState::NotDetected, 0};
    }

    static Observation QueryObservation(DWORD info)
    {
        auto query = reinterpret_cast<pNtQueryInformationProcess_t>(GetProcAddress(
            GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
        if (!query)return {DetectionState::Unavailable,ERROR_PROC_NOT_FOUND};
        ULONG_PTR value = 0;
        const ULONG bytes = info == ProcessDebugFlags ? sizeof(DWORD) : sizeof(ULONG_PTR);
        const NTSTATUS status = query(GetCurrentProcess(), info, &value, bytes, nullptr);
        if (status < 0)return {DetectionState::Unavailable, static_cast<DWORD>(status)};
        return {
            (info == ProcessDebugFlags ? value == 0 : value != 0)
                ? DetectionState::Detected
                : DetectionState::NotDetected,
            0
        };
    }

    Observation ObserveAttachedDebugger()
    {
        if (IsDebuggerPresent() || CheckPebBeingDebugged())return {DetectionState::Detected, 0};
        Observation result{DetectionState::NotDetected, 0};
        const Observation observations[] = {
            RemoteObservation(), QueryObservation(ProcessDebugPort), QueryObservation(ProcessDebugFlags)
        };
        for (const auto &o: observations)
        {
            if (o.state == DetectionState::Detected)return o;
            if (o.state == DetectionState::Unavailable)result = o;
        }
        if (result.state == DetectionState::Unavailable)
            KYRILLOS_DEBUG_OUTPUT("[AntiDebugger] attachment observation unavailable; not a detection\n");
        return result;
    }

    void LogObservation(const char *operation, Observation o)
    {
        if (o.state == DetectionState::NotDetected)return;
        char buffer[192];
        size_t n = 0;
        const char *prefix = "[AntiDebugger] ";
        while (*prefix && n < 120)buffer[n++] = *prefix++;
        if (operation)while (*operation && n < 120)buffer[n++] = *operation++;
        const char *state = o.state == DetectionState::Detected
                                ? ": attachment detected; operation denied, error="
                                : ": unavailable; not a detection, error=";
        while (*state && n < 176)buffer[n++] = *state++;
        char digits[11];
        unsigned count = 0;
        unsigned long error = o.error;
        do
        {
            digits[count++] = char('0' + error % 10);
            error /= 10;
        } while (error);
        while (count && n < 190)buffer[n++] = digits[--count];
        buffer[n++] = '\n';
        buffer[n] = 0;
        KYRILLOS_DEBUG_OUTPUT(buffer);
    }

    bool CheckRemoteDebugger()
    {
        const auto o = RemoteObservation();
        return o.state == DetectionState::Detected;
    }

    bool CheckDebugPort()
    {
        const auto o = QueryObservation(ProcessDebugPort);
        return o.state == DetectionState::Detected;
    }

    bool CheckDebugFlags()
    {
        const auto o = QueryObservation(ProcessDebugFlags);
        return o.state == DetectionState::Detected;
    }

    bool CheckHardwareBreakpoints()
    {
        // GetThreadContext on the current running thread does not yield a valid
        // debug-register observation. Unknown host threads are never suspended here.
        SetLastError(ERROR_NOT_SUPPORTED);
        KYRILLOS_DEBUG_OUTPUT("[AntiDebugger] hardware-register observation unavailable\n");
        return false;
    }

    bool CheckInt3Scan()
    {
        const HMODULE hMod = GetModuleHandleW(nullptr);
        if (!hMod)
        {
            return false;
        }

        const auto pDos = reinterpret_cast<PIMAGE_DOS_HEADER>(hMod);
        if (pDos->e_magic != IMAGE_DOS_SIGNATURE)
        {
            return false;
        }

        auto pNt = reinterpret_cast<PIMAGE_NT_HEADERS>(
            reinterpret_cast<BYTE *>(hMod) + pDos->e_lfanew);
        if (pNt->Signature != IMAGE_NT_SIGNATURE)
        {
            return false;
        }

        const WORD nSections = pNt->FileHeader.NumberOfSections;
        auto pSec = IMAGE_FIRST_SECTION(pNt);
        const BYTE *textStart = nullptr;
        SIZE_T textSize = 0;

        for (WORD i = 0; i < nSections; ++i, ++pSec)
        {
            if (memcmp(pSec->Name, ".text", 5) == 0)
            {
                textStart = reinterpret_cast<BYTE *>(hMod) + pSec->VirtualAddress;
                textSize = pSec->Misc.VirtualSize;
                break;
            }
        }
        if (!textStart || textSize == 0)
        {
            return false;
        }

        int consecutiveCC = 0;
        for (SIZE_T i = 0; i < textSize; ++i)
        {
            if (textStart[i] == 0xCC)
            {
                consecutiveCC++;
                if (consecutiveCC >= 4)
                {
                    return true;
                }
            } else
            {
                consecutiveCC = 0;
            }
        }
        return false;
    }

    bool CheckPebNtGlobalFlag()
    {
#if defined(_M_X64) || defined(__amd64__)

        const auto pPebBase = reinterpret_cast<unsigned char *>(__readgsqword(0x60));
        constexpr ptrdiff_t kOffset = 0xBC;
#else

        const auto pPebBase = reinterpret_cast<unsigned char *>(__readfsdword(0x30));
        constexpr ptrdiff_t kOffset = 0x68;
#endif
        if (!pPebBase)
            return false;

        constexpr ULONG kDebugFlags = 0x70;
        const ULONG ntGlobalFlag =
                *reinterpret_cast<const ULONG *>(pPebBase + kOffset);
        const bool result = (ntGlobalFlag & kDebugFlags) == kDebugFlags;
        return result;
    }

    bool CheckPebBeingDebugged()
    {
#if defined(_M_X64) || defined(__amd64__)
        const auto pPeb = reinterpret_cast<PPEB>(__readgsqword(0x60));
#else
        PPEB pPeb = reinterpret_cast<PPEB>(__readfsdword(0x30));
#endif
        if (!pPeb)
        {
            return false;
        }
        const bool result = pPeb->BeingDebugged != 0;
        return result;
    }

    bool CheckTiming()
    {
        LARGE_INTEGER freq;
        if (!QueryPerformanceFrequency(&freq))
            return false;

        // Warm-up pass — must come first to absorb cold page faults
        volatile int warm = 0;
        for (int i = 0; i < 2000; ++i)
            warm += i;

        // Real measurement
        LARGE_INTEGER t1, t2;
        QueryPerformanceCounter(&t1);

        volatile int x = 0;
        for (int i = 0; i < 5000; ++i)
            x += i;

        QueryPerformanceCounter(&t2);

        const LONGLONG delta = t2.QuadPart - t1.QuadPart;
        const LONGLONG microsec = (delta * 1000000) / freq.QuadPart;

        // Only flag extreme outliers (software breakpoints/VirtualBox).
        // 50 000 µs (50 ms) is far above any realistic cold-cache jitter
        // but well below what a step-through debugger induces.
        return microsec > 50000;
    }

    void HideThreadFromDebugger()
    {
        auto pNtSTI = reinterpret_cast<pNtSetInformationThread_t>(GetProcAddress(
            GetModuleHandleW(L"ntdll.dll"), EncStr("NtSetInformationThread")));
        if (pNtSTI)
        {
            pNtSTI(GetCurrentThread(), ThreadHideFromDebugger, nullptr, 0);
        }
    }

    // ── CheckHypervisor ────────────────────────────────────────────
    // CPUID leaf 0x40000000 — returns hypervisor vendor string if a
    // hypervisor is present.  Returns true (debugger-like env) if
    // detected and the leaf is non-zero.
    bool CheckHypervisor()
    {
        int cpuInfo[4] = {};
        __cpuid(cpuInfo, 0x40000000);
        // If any register is non-zero, a hypervisor is present
        return (cpuInfo[0] | cpuInfo[1] | cpuInfo[2] | cpuInfo[3]) != 0;
    }

    // Invalid-handle exceptions are not authoritative debugger attachment evidence.
    bool TrapCloseHandle()
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return false;
    }

    // HANDLE_FLAG_PROTECT_FROM_CLOSE is local close protection, not an external
    // access/duplication restriction. No owned real handle is supplied by this API.
    void ProtectHandle()
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        KYRILLOS_DEBUG_OUTPUT("[AntiDebugger] no owned handle supplied; no access restriction applied\n");
    }

    // KUSER_SHARED_DATA debug bits describe kernel environment, not attachment
    // to this process. The offset is Windows-build specific and is not enforcement.
    bool CheckKernelDebugger()
    {
        const auto flags = reinterpret_cast<const volatile uint8_t *>(0x7FFE02D4);
        return (*flags & 1) != 0;
    }

    // Historical API, intentionally unavailable in user mode. DR7 neither proves
    // VEH registration nor authorizes executing a privileged MOV DR instruction.
    bool CheckVEHDebugger()
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return false;
    }

    bool RunAll()
    {
        const auto observed = ObserveAttachedDebugger();
        // Heap diagnostics, kernel-debug environment, VM/VBS, tool names, padding
        // bytes and one timing sample are not process-attachment evidence.
        if (CheckPebNtGlobalFlag())
            KYRILLOS_DEBUG_OUTPUT("[AntiDebugger] heap diagnostics present (environment only)\n");
        LogObservation("legacy admission", observed);
        if (!AllowsOwnOperation(observed))
        {
            SetLastError(ERROR_ACCESS_DENIED);
            return false;
        }
        return true;
    }
} // namespace Encrypto::AntiDebugger
