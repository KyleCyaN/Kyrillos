#pragma once
#include <dxgi.h>
#include <stdint.h>
#include <windows.h>

// =============================================================================
// ProcessWatcher — Vectored Exception Handler based global crash protection,
//                 periodic integrity scanning, and anti-debug enforcement.
//
// Layers:
//   1. VEH catches every Access Violation (0xC0000005) process-wide.
//   2. Known-pattern table: for known crash sites, apply precise fixes
//      (skip instructions, repair registers, jump to safe points).
//   3. Fallback: for unknown crashes, log full context via OutputDebugString
//      and let the game's own SEH / WER handle it.
//   4. Integrity Scan background thread:
//      - VTable hook health check & auto-repair
//      - .text section CRC32 tamper detection (with pre-computed baseline)
//      - ManualMap memory page protection audit & repair
//      - Anti-debugger detection (5-layer, immediate process termination)
//      - Statistics snapshot
//
// Unlike AntiCrash (which hooks code paths before they crash), ProcessWatcher
// catches crashes *after* they happen and tries to recover.
// =============================================================================

namespace ProcessWatcher
{
    // -------------------------------------------------------------------------
    // HookContext — passed by dllmain.cpp so the scan thread can inspect
    // and repair vtable hooks.
    // -------------------------------------------------------------------------
    struct HookContext
    {
        IDXGISwapChain *hookedSwapChain; // active hook target (null if none)
        void **originalVTable; // saved original vtable
        void **newVTable; // our replacement vtable (owned by caller)
        // cached function pointers for comparison
        void *expectedPresent;
        void *expectedResizeBuffers;
    };

    // -------------------------------------------------------------------------
    // Known crash pattern — one entry per known crash site.
    //
    // Supports three match modes (checked in order):
    //   1. crashRip != 0           → exact absolute RIP match
    //   2. useRVA && crashRVA != 0 → RIP == crashModuleBase + crashRVA
    //   3. crashModuleBase+Size    → wildcard range match
    // -------------------------------------------------------------------------
    struct CrashPattern
    {
        uintptr_t crashRip; // RIP at crash (0 = use RVA or range match)
        uintptr_t crashModuleBase; // base of the module that contains crashRip
        uintptr_t crashModuleSize; // size of that module (for range check)
        bool useRVA; // true → match via crashRVA (DLL-base-relative)
        uint32_t crashRVA; // RIP as RVA relative to g_DllBase
        int skipBytes; // bytes to skip past the faulting instruction
        bool hasRegisterFix; // if true, apply registerFixes below
        struct
        {
            int regIndex; // CONTEXT register index offset
            uint64_t value; // value to set
        } registerFixes[4];

        int registerFixCount;
        // ── One-shot memory patch (applied after successful recovery) ──
        // If patchAddr != 0, writes patchValue to *patchAddr (with VP RWX).
        uintptr_t patchAddr;
        uintptr_t patchValue;
        // ── Recover limit — auto-disable after N recoveries ──
        // 0 = unlimited.  Useful for crash loops that can't be permanently fixed.
        volatile uint32_t recoverLimit;
        volatile uint32_t recoverCount;
    };

    // -------------------------------------------------------------------------
    // Statistics
    // -------------------------------------------------------------------------
    struct Stats
    {
        volatile LONG totalCaught; // total exceptions caught
        volatile LONG accessViolations; // AVs specifically
        volatile LONG knownRecovered; // recovered via known-pattern table
        volatile LONG unknownPassed; // unknown crashes passed through
        volatile LONG recoveryFailures; // recovery was attempted but failed
    };

    // -------------------------------------------------------------------------
    // Install / Uninstall
    // -------------------------------------------------------------------------
    void Install();

    void Uninstall();

    bool IsInstalled();

    // -------------------------------------------------------------------------
    // Crash pattern management (call after Install or between runs)
    // -------------------------------------------------------------------------
    void AddKnownPattern(const CrashPattern &pattern);

    void ClearPatterns();

    int GetPatternCount();

    // -------------------------------------------------------------------------
    // Game crash-pattern registration — locates the game's own crash sites via
    // AOB pattern matching (no hardcoded RVAs) and registers recovery patterns.
    // gameModuleName = module name for FindPattern (e.g. GAME_MODULE).
    // gameModuleBase = runtime base of that module (for crashRVA matching).
    // Call once after the game module is loaded.
    // -------------------------------------------------------------------------
    void RegisterGameCrashPatterns(const char *gameModuleName,
                                   uintptr_t gameModuleBase);

    // -------------------------------------------------------------------------
    // Statistics access
    // -------------------------------------------------------------------------
    void GetStats(Stats &out);

    void ResetStats();

    // -------------------------------------------------------------------------
    // Log a crash context to OutputDebugString (externally callable)
    // -------------------------------------------------------------------------
    void LogExceptionContext(const EXCEPTION_RECORD *excRec, const CONTEXT *ctx,
                             const char *tag);

    // -------------------------------------------------------------------------
    // Hook context (for integrity scanner)
    // -------------------------------------------------------------------------
    void SetHookContext(const HookContext &ctx);

    void SetPeCache(uintptr_t dllBase, SIZE_T imageSize, uintptr_t textVA,
                    SIZE_T textSize);

    // -------------------------------------------------------------------------
    // Legacy raw-file CRC is diagnostic only. SetPeCache publishes the loaded
    // .text VirtualSize baseline after initialization, with synchronized readiness.
    // -------------------------------------------------------------------------
    void SetTextBaseline(uint32_t crc);

    // -------------------------------------------------------------------------
    // Anti-debug check — mirrors Encrypto::AntiDebugger::RunAll
    // Returns true if a debugger is detected.  Safe to call from Present hook.
    // -------------------------------------------------------------------------
    bool CheckAntiDebug();

    // -------------------------------------------------------------------------
    // Integrity Scan (background thread)
    // -------------------------------------------------------------------------
    void StartIntegrityScan(uintptr_t dllBase, uintptr_t dllSize);

    bool StopIntegrityScan();
} // namespace ProcessWatcher
