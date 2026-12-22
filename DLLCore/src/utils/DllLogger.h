#pragma once
#include <stdint.h>

// =============================================================================
// DllLogger — CRT-free log channel for manual-mapped DLL.
//
// Each DllLog() call writes to BOTH:
//   1. OutputDebugStringA  (existing behavior, preserved)
//   2. SharedLogData ring buffer via "Local\\KyrillosLogMemory"  (new)
//
// If the shared-memory mapping is not open, only OutputDebugStringA is used
// (graceful degradation).
// =============================================================================

namespace DllLogger
{
    void Install();

    void Uninstall();

    bool IsOpen();

    // Crash logging — ALWAYS compiled (even in Release) so crash-reports.log still
    // gets entries in production builds.  Writes to the shared ring buffer only;
    // DebugView output stays Debug-only.
    void LogCrash(const char *tag, const char *message);

    void LogCrashAddr(const char *tag, const char *prefix, uint64_t addr,
                      const char *suffix);

    // Normal logging — compiled out in Release builds (NDEBUG): both the
    // shared-memory log file AND OutputDebugStringA are disabled, so DebugView
    // cannot capture anything either.  Only Debug builds emit normal logs.
#ifndef NDEBUG
    void Log(const char *tag, const char *message);

    void LogAddr(const char *tag, const char *prefix, uint64_t addr,
                 const char *suffix);
#else
    inline void Log(const char *, const char *)
    {
    }
    inline void LogAddr(const char *, const char *, uint64_t, const char *)
    {
    }
#endif
} // namespace DllLogger
