#include "DllLogger.h"
#include "EncStr.h"
#include "shared.h"
#include <Windows.h>

// =============================================================================
// DllLogger implementation — CRT-free (no malloc, no printf, no fopen).
//
// DEPENDENCIES: kernel32 only (OutputDebugStringA, InterlockedIncrement, etc.)
//               + shared.h for SharedLogData / LogEntry
// =============================================================================

namespace
{
    // ── CRT-free string helpers ────────────────────────────────────────────
    char *u64ToHex(char *dst, uint64_t v)
    {
        static constexpr char kHex[] = "0123456789ABCDEF";
        char tmp[17];
        int pos = 0;
        do
        {
            tmp[pos++] = kHex[v & 0xF];
            v >>= 4;
        } while (v != 0);
        while (pos > 0)
            *dst++ = tmp[--pos];
        *dst = '\0';
        return dst;
    }

    size_t StrLen(const char *s)
    {
        size_t n = 0;
        while (s[n])
            ++n;
        return n;
    }

    void StrCpy(char *dst, size_t dstSize, const char *src)
    {
        size_t i = 0;
        while (i + 1 < dstSize && src[i])
        {
            dst[i] = src[i];
            ++i;
        }
        dst[i] = '\0';
    }

    // ── Current-time-in-milliseconds helper ────────────────────────────────
    DWORD TickCount()
    {
        // GetTickCount64 is Win8+; GetTickCount wraps every 49.7 days,
        // which is perfectly fine for log timestamps.
        return GetTickCount();
    }

    // ── Global state ───────────────────────────────────────────────────────
    HANDLE g_hLogMap = nullptr;
    SharedLogData *g_pLogData = nullptr;
    bool g_Installed = false;
    SRWLOCK g_LogOwnerLock = SRWLOCK_INIT;

    struct LogReadScope
    {
        bool held;

        LogReadScope() : held(TryAcquireSRWLockShared(&g_LogOwnerLock) != FALSE)
        {
        }

        ~LogReadScope()
        {
            if (held)ReleaseSRWLockShared(&g_LogOwnerLock);
        }
    };

    // ── Pre-install log buffer ──────────────────────────────────────────────
    // Entries logged before Install() are held here and replayed once the
    // shared ring buffer is open, so nothing is lost.
    static constexpr LONG kPreBufCount = 64;
    static char g_PreTags[kPreBufCount][kLogTagSize];
    static char g_PreMsgs[kPreBufCount][kLogMessageSize];
    static DWORD g_PreTids[kPreBufCount];
    static DWORD g_PreTicks[kPreBufCount];
    static volatile LONG g_PreCount = 0; // total attempted writes
    static volatile LONG g_PreLost = 0; // entries overflowed
} // anonymous namespace

// =============================================================================
//  Install / Uninstall
// =============================================================================

void DllLogger::Install()
{
    if (g_Installed)
        return;

    HANDLE hMap = nullptr;
    for (int i = 0; i < 600; ++i)
    {
        hMap = OpenFileMappingA(FILE_MAP_WRITE, FALSE,
                                EncStr("Local\\KyrillosLogMemory"));
        if (hMap)
            break;
        Sleep(50);
    }
    if (!hMap)
    {
#ifndef NDEBUG
        OutputDebugStringA("[DLL:LOG] Log shm not open (Injector not ready?)\n");
#endif
        return;
    }

    auto *pData = static_cast<SharedLogData *>(
        MapViewOfFile(hMap, FILE_MAP_WRITE, 0, 0, sizeof(SharedLogData)));
    if (!pData)
    {
#ifndef NDEBUG
        OutputDebugStringA("[DLL:LOG] MapViewOfFile failed\n");
#endif
        CloseHandle(hMap);
        return;
    }

    if (pData->version != 2)
    {
        UnmapViewOfFile(pData);
        CloseHandle(hMap);
        return;
    }
    AcquireSRWLockExclusive(&g_LogOwnerLock);
    g_hLogMap = hMap;
    g_pLogData = pData;
    g_Installed = true;

    // ── Replay buffered pre-install logs ──────────────────────────
    {
        const LONG n = InterlockedCompareExchange(&g_PreCount, 0, 0);
        LONG written = 0;
        for (LONG i = 0; i < n && i < kPreBufCount; ++i)
        {
            LogEntry entry{};
            entry.threadId = g_PreTids[i];
            entry.tickCount = g_PreTicks[i];
            StrCpy(entry.tag, kLogTagSize, g_PreTags[i]);
            StrCpy(entry.message, kLogMessageSize, g_PreMsgs[i]);
            CommitLogEntry(g_pLogData, entry);
            ++written;
        }
        const LONG lost = InterlockedCompareExchange(&g_PreLost, 0, 0);
        if (lost > 0)
        {
#ifndef NDEBUG
            OutputDebugStringA("[DLL:LOG] Pre-install buffer overflow!\n");
#endif
        }
        InterlockedExchange(&g_PreCount, 0);
        InterlockedExchange(&g_PreLost, 0);
    }

    ReleaseSRWLockExclusive(&g_LogOwnerLock);
    // Now that mapping is open, route status messages through Log()
    DllLogger::Log("DLL:LOG", "Shared log mapping opened");
}

void DllLogger::Uninstall()
{
    AcquireSRWLockExclusive(&g_LogOwnerLock);
    if (!g_Installed)
    {
        ReleaseSRWLockExclusive(&g_LogOwnerLock);
        return;
    }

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
    g_Installed = false;
    ReleaseSRWLockExclusive(&g_LogOwnerLock);
    // The view is gone. Status is emitted through the pre-install path.
    DllLogger::Log("DLL:LOG", "Shared log mapping closed");
}

bool DllLogger::IsOpen()
{
    LogReadScope scope;
    return scope.held && g_Installed && g_pLogData;
}

// =============================================================================
//  Internal helpers — shared by Log (debug-only) and LogCrash (always)
// =============================================================================

// Write tag+message to the shared ring buffer (or pre-install buffer).
// Always compiled: used by LogCrash even in Release builds.
static void RingWrite(const char *tag, const char *message)
{
    LogReadScope scope;
    if (!scope.held)return;
    if (!g_pLogData)
    {
        static volatile LONG preWriter = 0;
        if (InterlockedCompareExchange(&preWriter, 1, 0) != 0)
        {
            InterlockedIncrement(&g_PreLost);
            return;
        }
        // Buffer for replay once Install() opens the ring
        const LONG idx = InterlockedCompareExchange(&g_PreCount, 0, 0);
        if (idx < kPreBufCount)
        {
            StrCpy(g_PreTags[idx], kLogTagSize, tag);
            StrCpy(g_PreMsgs[idx], kLogMessageSize, message);
            g_PreTids[idx] = GetCurrentThreadId();
            g_PreTicks[idx] = TickCount();
            InterlockedExchange(&g_PreCount, idx + 1);
        } else
        {
            InterlockedIncrement(&g_PreLost);
        }
        InterlockedExchange(&preWriter, 0);
        return;
    }

    LogEntry entry{};
    entry.threadId = GetCurrentThreadId();
    entry.tickCount = TickCount();
    StrCpy(entry.tag, kLogTagSize, tag);
    StrCpy(entry.message, kLogMessageSize, message);
    CommitLogEntry(g_pLogData, entry);
}

// Build "[tag] message\n" and emit to OutputDebugStringA. Debug-only.
static void DebugWrite(const char *tag, const char *message)
{
#ifndef NDEBUG
    char debugBuf[256];
    char *p = debugBuf;
    *p++ = '[';
    {
        size_t n = StrLen(tag);
        for (size_t i = 0; i < n && static_cast<size_t>(p - debugBuf) < 200; ++i)
            *p++ = tag[i];
    }
    *p++ = ']';
    *p++ = ' ';
    {
        size_t n = StrLen(message);
        for (size_t i = 0; i < n && static_cast<size_t>(p - debugBuf) < 250; ++i)
            *p++ = message[i];
    }
    *p++ = '\n';
    *p = '\0';
    OutputDebugStringA(debugBuf);
#endif
}

// Build "prefix + hex(addr) + suffix" into buf (null-terminated).
static void BuildAddr(char *buf, size_t cap, const char *prefix, uint64_t addr,
                      const char *suffix)
{
    char *p = buf;
    {
        const size_t n = StrLen(prefix);
        for (size_t i = 0; i < n && static_cast<size_t>(p - buf) < cap - 20; ++i)
            *p++ = prefix[i];
    }
    p = u64ToHex(p, addr);
    {
        const size_t n = StrLen(suffix);
        for (size_t i = 0; i < n && static_cast<size_t>(p - buf) < cap - 5; ++i)
            *p++ = suffix[i];
    }
    *p = '\0';
}

// =============================================================================
//  Log / LogAddr — debug-only (compiled out in Release — see DllLogger.h)
// =============================================================================

#ifndef NDEBUG
void DllLogger::Log(const char *tag, const char *message)
{
    DebugWrite(tag, message);
    RingWrite(tag, message);
}

void DllLogger::LogAddr(const char *tag, const char *prefix, uint64_t addr,
                        const char *suffix)
{
    char buf[160];
    BuildAddr(buf, sizeof(buf), prefix, addr, suffix);
    Log(tag, buf);
}
#endif // NDEBUG

// =============================================================================
//  LogCrash / LogCrashAddr — ALWAYS compiled: crash-reports.log must get
//  entries even in Release builds.  DebugView output stays Debug-only.
// =============================================================================

void DllLogger::LogCrash(const char *tag, const char *message)
{
    DebugWrite(tag, message);
    RingWrite(tag, message);
}

void DllLogger::LogCrashAddr(const char *tag, const char *prefix, uint64_t addr,
                             const char *suffix)
{
    char buf[160];
    BuildAddr(buf, sizeof(buf), prefix, addr, suffix);
    LogCrash(tag, buf);
}
