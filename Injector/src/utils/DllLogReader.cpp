#include "../../../Shared/RuntimeLogging.h"
#include "../../../Shared/BoundedText.h"
#include "../../../Shared/ExclusiveMapping.h"
#include "DllLogReader.h"
#include <cstdio>
#include <cstring>
#include <sddl.h>

#ifndef _SH_DENYNO
#define _SH_DENYNO 0x40
#endif
#include "../../../Shared/shared.h"

// =============================================================================
// DllLogReader.cpp implementation — Injector-side log consumer.
//
// Reads "Local\\KyrillosLogMemory", parses entries by tag prefix,
// writes them to categorized .log files.
// =============================================================================

namespace
{
    HANDLE g_hLogMap = nullptr;
    SharedLogData *g_pLogData = nullptr;

    // ── Polling thread state ────────────────────────────────────────────
    HANDLE g_hPollThread = nullptr;
    volatile LONG g_bStop = 0;

    // ── Open file handles ──────────────────────────────────────────────
#ifndef NDEBUG
    FILE *g_fRuntime = nullptr; // Debug diagnostics only.
    uint32_t g_lastOverflow = 0;
#endif
    FILE *g_fCrash = nullptr; // Crash reports in both build modes.

    // ── File helpers (CRT available on Injector side) ───────────────────

    FILE *OpenLogFile(const char *name)
    {
        FILE *f = _fsopen(name, "a", _SH_DENYNO);
        if (f)
        {
            SYSTEMTIME st;
            GetLocalTime(&st);
            fprintf(f, "\n=== Session %04d-%02d-%02d %02d:%02d:%02d ===\n", st.wYear,
                    st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
            fflush(f);
        }
        return f;
    }

    void CloseLogFile(FILE *&f)
    {
        if (f)
        {
            fclose(f);
            f = nullptr;
        }
    }

    void WriteFormattedEntry(FILE *f, const LogEntry &entry)
    {
        if (!f)
            return;

        static DWORD s_sessionStart = 0;
        if (s_sessionStart == 0)
            s_sessionStart = entry.tickCount;
        const DWORD elapsed = entry.tickCount - s_sessionStart; // ms

        const unsigned sec = (elapsed / 1000) % 60;
        const unsigned min = (elapsed / 60000) % 60;
        const unsigned hour = (elapsed / 3600000);
        const unsigned ms = elapsed % 1000;

        const auto tag = SharedText::View(entry.tag);
        const auto message = SharedText::View(entry.message);
        fprintf(f, "[%02u:%02u:%02u.%03u] [TID=%5lu] [%.*s] %.*s\n", hour, min, sec, ms,
                entry.threadId, static_cast<int>(tag.size()), tag.data(),
                static_cast<int>(message.size()), message.data());
        fflush(f);
    }

    // Exact crash tags include register context; never route PW:SCAN to crash.
    bool IsCrashTag(std::string_view tag)
    {
        static const char *const tags[] = {
            "PW:AV", "PW:RECOVER", "PW:PASS", "PW:FAIL", "PW:CRASH", "PW:DUMP", "PW:CTX",
            "PW:STACK", "PW:BYTES", "PW:PAGE"
        };
        for (const char *crashTag: tags)
            if (tag == crashTag)
                return true;
        return false;
    }

    void WriteEntryToFile(const LogEntry &entry)
    {
        const auto tag = SharedText::View(entry.tag);
        if (IsCrashTag(tag))
        {
            // Crash events → ONLY crash-reports.log
            WriteFormattedEntry(g_fCrash, entry);
        }
#ifndef NDEBUG
        else
        {
            WriteFormattedEntry(g_fRuntime, entry);
        }
#endif
    }

    // Consume all pending entries from the ring buffer.
    void DrainRingBuffer()
    {
        if (!g_pLogData)
            return;

        if (g_pLogData->version != 2)return;
        auto tail = static_cast<uint32_t>(InterlockedCompareExchange(&g_pLogData->readTail, 0, 0));
        const auto head = static_cast<uint32_t>(InterlockedCompareExchange(&g_pLogData->writeHead, 0, 0));
        const uint32_t available = head - tail;
        if (available > kLogEntryCount)return; // incompatible/corrupt counter, no guessed slots
        for (uint32_t i = 0; i < available; ++i)
        {
            const LogEntry entry = g_pLogData->entries[tail % kLogEntryCount];
            WriteEntryToFile(entry);
            ++tail;
            InterlockedExchange(&g_pLogData->readTail, static_cast<LONG>(tail));
        }
#ifndef NDEBUG
        const auto dropped = static_cast<uint32_t>(InterlockedCompareExchange(&g_pLogData->overflowCount, 0, 0));
        if (dropped != g_lastOverflow)
        {
            LogEntry loss{};
            loss.threadId = GetCurrentThreadId();
            loss.tickCount = GetTickCount();
            strcpy_s(loss.tag, "DLL:LOG");
            sprintf_s(loss.message, "Shared log entries dropped: +%u (total=%u); buffer full or producer contention",
                      dropped - g_lastOverflow, dropped);
            WriteFormattedEntry(g_fRuntime, loss);
            KYRILLOS_DEBUG_OUTPUT(loss.message);
            g_lastOverflow = dropped;
        }
#endif
    }

    // Polling thread entry point
    DWORD WINAPI PollThreadProc(LPVOID)
    {
        while (InterlockedCompareExchange(&g_bStop, 0, 0) == 0)
        {
            DrainRingBuffer();
            Sleep(100); // 10 Hz polling
        }

        // Final drain on exit
        DrainRingBuffer();
        return 0;
    }
} // anonymous namespace

// =============================================================================
//  Public API
// =============================================================================

bool DllLogReader::CreateLogMemory()
{
    if (g_hLogMap)
        return true; // already created

    // Use the same permissive SDDL as KyrillosMemory so the DLL
    // (running in the UWP process under a different token) can open it.
    const auto permission = L"D:(A;OICI;GA;;;WD)(A;OICI;GA;;;AC)";
    PSECURITY_DESCRIPTOR psd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        permission, SDDL_REVISION_1, &psd, nullptr))
        return false;
    SECURITY_ATTRIBUTES sa = {sizeof(sa), psd, FALSE};

    const HANDLE hMap = SharedMapping::CreateExclusive(
        &sa, sizeof(SharedLogData), L"Local\\KyrillosLogMemory");
    const DWORD mappingError = GetLastError();

    if (psd)
        LocalFree(psd);
    if (!hMap)
    {
        SetLastError(mappingError);
        return false;
    }

    g_hLogMap = hMap;

    g_pLogData = static_cast<SharedLogData *>(
        MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedLogData)));
    if (!g_pLogData)
    {
        const DWORD viewError = GetLastError();
        CloseHandle(hMap);
        g_hLogMap = nullptr;
        SetLastError(viewError);
        return false;
    }

    // Initialize the ring buffer
    memset(g_pLogData, 0, sizeof(SharedLogData));
    g_pLogData->version = 2;
#ifndef NDEBUG
    g_lastOverflow = 0;
#endif

    return true;
}

void DllLogReader::DestroyLogMemory()
{
    if (!StopAndJoin())return;
    if (g_hPollThread)return; // retain mapping/files while a reader still owns them
    if (g_pLogData)
    {
        UnmapViewOfFile(g_pLogData);
        g_pLogData = nullptr;
    }
    if (g_hLogMap)
    {
        CloseHandle(g_hLogMap);
        g_hLogMap = nullptr;
    }
}

bool DllLogReader::Start()
{
    if (g_hPollThread)
    {
        if (InterlockedCompareExchange(&g_bStop, 0, 0))
        {
            SetLastError(ERROR_IO_INCOMPLETE);
            return false;
        }
        return true; // running; a pending stop is not a new successful start
    }

    // Ensure logs/ directory exists
    CreateDirectoryA("logs", nullptr);

    // Open log files under logs/
#ifndef NDEBUG
    g_fRuntime = OpenLogFile("logs\\runtime-reports.log");
#endif
    g_fCrash = OpenLogFile("logs\\crash-reports.log");

    InterlockedExchange(&g_bStop, 0);

    g_hPollThread = CreateThread(nullptr, 0, PollThreadProc, nullptr, 0, nullptr);
    if (!g_hPollThread)
    {
        const DWORD error = GetLastError();
#ifndef NDEBUG
        CloseLogFile(g_fRuntime);
#endif
        CloseLogFile(g_fCrash);
        SetLastError(error);
        return false;
    }
    return true;
}

void DllLogReader::Stop()
{
    (void) StopAndJoin();
}

bool DllLogReader::StopAndJoin()
{
    if (!g_hPollThread)
        return true;

    InterlockedExchange(&g_bStop, 1);

    const DWORD wait = WaitForSingleObject(g_hPollThread, 5000);
    if (wait != WAIT_OBJECT_0)
    {
        const DWORD error = wait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
        SetLastError(error);
        return false;
    }
    CloseHandle(g_hPollThread);
    g_hPollThread = nullptr;

    // Close log files
#ifndef NDEBUG
    CloseLogFile(g_fRuntime);
#endif
    CloseLogFile(g_fCrash);
    return true;
}
