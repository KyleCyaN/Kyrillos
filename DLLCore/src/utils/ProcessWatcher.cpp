#include "../../../Encrypto/src/AntiDebugger.h"
#include "ProcessWatcher.h"
#include "../memory.h" // FindPattern for AOB-based crash-site location
#include "DllLogger.h"
#include "LDE.h"
#include <Windows.h>

// =============================================================================
// ProcessWatcher implementation — VEH-based crash catcher.
//
// DEPENDENCIES: ManualMapAllocator (no CRT), kernel32 only
// LOGGING:      delegated to DllLogger (OutputDebugStringA + shared memory)
// =============================================================================

// Bring ProcessWatcher types into scope for file-level static variables
using ProcessWatcher::CrashPattern;
using ProcessWatcher::Stats;

// ── Non-CRT integer-to-hex helper (only used by LogExceptionContext) ─────────
// 16-digit fixed-width address formatter.
// Output: "0x00007FF8A0012340" — copy-paste ready for IDA/Disasm jump.
static char *u64ToAddrHex(char *dst, uint64_t v)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    *dst++ = '0';
    *dst++ = 'x';
    for (int i = 15; i >= 0; --i)
        *dst++ = kHex[(v >> (i * 4)) & 0xF];
    *dst = '\0';
    return dst;
}

// Variable-width hex (no leading zeros) — kept for non-address values.
static char *u64ToHex(char *dst, uint64_t v)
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

// ── Global state ─────────────────────────────────────────────────────────────
static PVOID g_VEHHandle = nullptr;
static bool g_Installed = false;
static LONG g_InsideVEH = 0; // re-entrancy guard

// ── Immutable crash-pattern publications (process-heap metadata) ─────────────────
struct PatternSnapshot
{
    int count;
    CrashPattern *entries;
    PatternSnapshot *retiredNext;
};

static PatternSnapshot *g_RetiredPatterns = nullptr;
static volatile LONG g_PatternReaders = 0;
static void *volatile g_PatternPublication = nullptr;
static SRWLOCK g_PatternWriter = SRWLOCK_INIT;

static const PatternSnapshot *LoadPatterns()
{
    return static_cast<const PatternSnapshot *>(InterlockedCompareExchangePointer(
        &g_PatternPublication, nullptr, nullptr));
}

// Reader admission precedes the atomic pointer load and ends after recovery.
// Writer-only metadata cleanup never frees code or an image.
static void RetirePatterns(PatternSnapshot *old)
{
    if (old)
    {
        old->retiredNext = g_RetiredPatterns;
        g_RetiredPatterns = old;
    }
    if (InterlockedCompareExchange(&g_PatternReaders, 0, 0) != 0)return;
    while (g_RetiredPatterns)
    {
        auto *p = g_RetiredPatterns;
        g_RetiredPatterns = p->retiredNext;
        HeapFree(GetProcessHeap(), 0, p->entries);
        HeapFree(GetProcessHeap(), 0, p);
    }
}

// ── Statistics ──────────────────────────────────────────────────────────────
static Stats g_Stats = {};

// ── Loaded .text diagnostic baseline, after relocation/import/init ──
struct PeSnapshot
{
    uintptr_t base, text;
    SIZE_T imageSize, textSize;
    uint32_t crc;
    bool crcReady;
};

static void *volatile g_PePublication = nullptr;
static SRWLOCK g_PeAccess = SRWLOCK_INIT;

static PeSnapshot ReadPe()
{
    AcquireSRWLockShared(&g_PeAccess);
    const auto *p = static_cast<const PeSnapshot *>(InterlockedCompareExchangePointer(
        &g_PePublication, nullptr, nullptr));
    const PeSnapshot copy = p ? *p : PeSnapshot{};
    ReleaseSRWLockShared(&g_PeAccess);
    return copy;
}

// =============================================================================
//  LOGGING: dump exception context to OutputDebugStringA
// =============================================================================
void ProcessWatcher::LogExceptionContext(const EXCEPTION_RECORD *excRec,
                                         const CONTEXT *ctx, const char *tag)
{
#ifndef NDEBUG
    if (!excRec || !ctx)
        return;

    char buf[64];

    DllLogger::Log(tag, "=== EXCEPTION CONTEXT ===");

    u64ToHex(buf, excRec->ExceptionCode);
    DllLogger::Log(tag, "ExceptionCode: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, excRec->ExceptionAddress
                      ? reinterpret_cast<uintptr_t>(excRec->ExceptionAddress)
                      : 0);
    DllLogger::Log(tag, "ExceptionAddress: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, excRec->ExceptionInformation[0]);
    DllLogger::Log(tag, "ExceptionInfo[0]: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, excRec->ExceptionInformation[1]);
    DllLogger::Log(tag, "ExceptionInfo[1]: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rip);
    DllLogger::Log(tag, "RIP: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rax);
    DllLogger::Log(tag, "RAX: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rcx);
    DllLogger::Log(tag, "RCX: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rdx);
    DllLogger::Log(tag, "RDX: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rbx);
    DllLogger::Log(tag, "RBX: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rsp);
    DllLogger::Log(tag, "RSP: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rbp);
    DllLogger::Log(tag, "RBP: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rsi);
    DllLogger::Log(tag, "RSI: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->Rdi);
    DllLogger::Log(tag, "RDI: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->R8);
    DllLogger::Log(tag, "R8:  ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->R9);
    DllLogger::Log(tag, "R9:  ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->R10);
    DllLogger::Log(tag, "R10: ");
    DllLogger::Log(tag, buf);

    u64ToHex(buf, ctx->R11);
    DllLogger::Log(tag, "R11: ");
    DllLogger::Log(tag, buf);

    DllLogger::Log(tag, "=== END EXCEPTION CONTEXT ===");
#endif
}

// =============================================================================
//  PATTERN MATCHING
// =============================================================================

// Return true if 'addr' falls within [base, base+size).
static bool InModuleRange(uintptr_t addr, uintptr_t base, uintptr_t size)
{
    return addr >= base && addr - base < size;
}

// Try to match crashRip against the known-pattern table.
// Returns pointer to matching pattern, or nullptr.
static const CrashPattern *FindMatchingPattern(uintptr_t crashRip)
{
    const auto *snapshot = LoadPatterns();
    for (int i = 0; snapshot && i < snapshot->count; ++i)
    {
        const CrashPattern &p = snapshot->entries[i];
        // ── Mode 1: exact absolute RIP ──
        if (p.crashRip != 0)
        {
            if (p.crashRip == crashRip)
                return &p;
        }
        // ── Mode 2: RVA-relative (stable across ASLR/ManualMap relocations) ──
        else if (p.useRVA && p.crashRVA != 0 && p.crashModuleBase != 0)
        {
            if (crashRip == p.crashModuleBase + p.crashRVA)
                return &p;
        }
        // ── Mode 3: module-range wildcard ──
        else if (p.crashModuleBase != 0 && p.crashModuleSize != 0)
        {
            if (InModuleRange(crashRip, p.crashModuleBase, p.crashModuleSize))
                return &p;
        }
    }
    return nullptr;
}

// =============================================================================
//  RECOVERY LOGIC
// =============================================================================

static bool TryRecoverWithPattern(PEXCEPTION_POINTERS ExceptionInfo,
                                  const CrashPattern *pattern)
{
    CONTEXT *ctx = ExceptionInfo->ContextRecord;

    // ── Step 1: skip past the faulting instruction ──
    // Upper bound 32 covers a short "null-check + virtual call" sequence
    // (e.g. mov rax,[rcx]; mov rdx,[rdx]; add rdx,imm; call [rax+imm])
    // that must be skipped wholesale when the receiver is NULL.
    if (pattern->skipBytes > 0 && pattern->skipBytes <= 32)
    {
        ctx->Rip += pattern->skipBytes;
    } else if (pattern->skipBytes == 0)
    {
        // No skip — try to NOP out the faulting instruction in-place.
        // This is dangerous but sometimes needed for instructions we can't skip.
        // For now, just don't skip and hope register fix saves it.
    }

    // ── Step 2: apply register fixes ──
    if (pattern->hasRegisterFix)
    {
        for (int i = 0; i < pattern->registerFixCount && i < 4; ++i)
        {
            const auto &fix = pattern->registerFixes[i];
            if (fix.regIndex == 0)
                continue; // 0 = no fix

            // The regIndex is the byte offset of the register within CONTEXT:
            // Rax=0x78, Rcx=0x80, Rdx=0x88, Rbx=0x90, Rsp=0x98, Rbp=0xA0,
            // Rsi=0xA8, Rdi=0xB0, R8=0xB8, R9=0xC0, R10=0xC8, R11=0xD0,
            // R12=0xD8, R13=0xE0, R14=0xE8, R15=0xF0, Rip=0xF8
            auto *ctxBytes = reinterpret_cast<uint8_t *>(ctx);
            if (fix.regIndex >= 0x78 && fix.regIndex <= 0xF8)
            {
                *reinterpret_cast<uint64_t *>(ctxBytes + fix.regIndex) = fix.value;
            }
        }
    }

    // ── Step 3: one-shot memory patch (fix root cause) ──
    if (pattern->patchAddr != 0 && pattern->patchValue != 0)
    {
        __try
        {
            DWORD oldProt;
            if (VirtualProtect(reinterpret_cast<LPVOID>(pattern->patchAddr), 8,
                               PAGE_READWRITE, &oldProt))
            {
                *reinterpret_cast<uint64_t *>(pattern->patchAddr) = pattern->patchValue;
                VirtualProtect(reinterpret_cast<LPVOID>(pattern->patchAddr), 8, oldProt,
                               &oldProt);
                FlushInstructionCache(GetCurrentProcess(),
                                      reinterpret_cast<LPCVOID>(pattern->patchAddr), 8);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    // ── Step 4: check / enforce recovery limit ──
    // RecoverLimit == 0 → unlimited.
    // RecoverLimit > 0  → auto-disable pattern after N recoveries (break loops).
    if (pattern->recoverLimit > 0)
    {
        const uint32_t n = InterlockedIncrement(
            const_cast<volatile uint32_t *>(&pattern->recoverCount));
        if (n > pattern->recoverLimit)
        {
            return false; // exceeded — let it pass through
        }
    }

    InterlockedIncrement(&g_Stats.knownRecovered);
    return true;
}

// ── Minimal string copy (no CRT) ──────────────────────────────────────────
static char *StrCopyManual(char *d, const char *s)
{
    while (*s)
        *d++ = *s++;
    return d;
}

// ── Crash-site dump: absolute RIP + module+offset + disassembly context ─────
// Called for EVERY access violation before pattern matching, so we always
// have a complete crash record regardless of recovery outcome.
static void DumpCrashSite(uintptr_t crashRip)
{
    char buf[160];
    char *p;

    // ── 1. Absolute RIP (16-digit, copy-paste for IDA Jump) ──────────────
    p = buf;
    p = u64ToAddrHex(p, crashRip);
    *p = '\0';
    DllLogger::LogCrash("PW:CRASH", buf);

    // ── 2. Module + offset (e.g. "Game.exe+0x7F2536") ────────────────────
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(reinterpret_cast<LPCVOID>(crashRip), &mbi, sizeof(mbi)))
    {
        uintptr_t modBase = reinterpret_cast<uintptr_t>(mbi.AllocationBase);
        DWORD rva = static_cast<DWORD>(crashRip - modBase);

        char modName[128];
        modName[0] = '\0';

        // Try GetModuleFileNameA for normally-loaded modules
        DWORD nameLen =
                GetModuleFileNameA(reinterpret_cast<HMODULE>(modBase), modName,
                                   static_cast<DWORD>(sizeof(modName)));

        if (nameLen > 0 && nameLen < sizeof(modName))
        {
            // Extract filename from full path
            const char *fname = modName;
            for (DWORD i = nameLen; i > 0; --i)
            {
                if (modName[i - 1] == '\\' || modName[i - 1] == '/')
                {
                    fname = &modName[i];
                    break;
                }
            }
            // Build "module.exe+0xHEX"
            p = buf;
            while (*fname)
                *p++ = *fname++;
            *p++ = '+';
            *p++ = '0';
            *p++ = 'x';
            for (int i = 7; i >= 0; --i)
                *p++ = "0123456789ABCDEF"[(rva >> (i * 4)) & 0xF];
            *p = '\0';
            DllLogger::LogCrash("PW:CRASH", buf);
        } else
        {
            // Module name not available — probe for PE signature at base
            auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(modBase);
            bool isPE = false;
            __try
            {
                isPE = (dos->e_magic == IMAGE_DOS_SIGNATURE);
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            p = buf;
            if (isPE)
            {
                p = StrCopyManual(p, "[Kyrillos]+0x");
            } else
            {
                p = StrCopyManual(p, "[UNKNOWN]+0x");
            }
            for (int i = 7; i >= 0; --i)
                *p++ = "0123456789ABCDEF"[(rva >> (i * 4)) & 0xF];
            *p = '\0';
            DllLogger::LogCrash("PW:CRASH", buf);
        }
    }

    // An arbitrary RIP-16 is not an x64 instruction boundary. Keep preceding
    // bytes as raw evidence, then decode forward FROM the real exception RIP.
    __try
    {
        constexpr int kCtxBefore = 16;
        constexpr int kCtxAfter = 32;
        const uint8_t *base = reinterpret_cast<const uint8_t *>(crashRip);
        const uint8_t *start = base - kCtxBefore;
        const uint8_t *end = base + kCtxAfter;

        static constexpr char hex[] = "0123456789ABCDEF";
        p = StrCopyManual(buf, "raw[-16..-1]=");
        for (const uint8_t *raw = start; raw < base; ++raw)
        {
            *p++ = hex[*raw >> 4];
            *p++ = hex[*raw & 15];
        }
        *p = '\0';
        DllLogger::LogCrash("PW:BYTES", buf);
        p = StrCopyManual(buf, "raw[RIP..+14]=");
        for (int i = 0; i < 15; ++i)
        {
            *p++ = hex[base[i] >> 4];
            *p++ = hex[base[i] & 15];
        }
        *p = '\0';
        DllLogger::LogCrash("PW:BYTES", buf);
        const uint8_t *cur = base;
        while (cur < end)
        {
            char insn[128];
            int ilen = LDE::Decode(cur, insn, sizeof(insn));
            if (ilen <= 0 || ilen > 15 || !insn[0])
            {
                // The local formatter is deliberately small. An undecoded
                // opcode is raw evidence, not a guessed one-byte instruction.
                p = StrCopyManual(buf, cur == base ? ">>> undecoded at " : "undecoded at ");
                p = u64ToAddrHex(p, reinterpret_cast<uintptr_t>(cur));
                p = StrCopyManual(p, " raw=");
                for (int i = 0; i < 15 && cur + i < end; ++i)
                {
                    *p++ = hex[cur[i] >> 4];
                    *p++ = hex[cur[i] & 15];
                }
                *p = '\0';
                DllLogger::LogCrash("PW:DUMP", buf);
                break;
            }

            // Format: [hex_addr] >>> insn   (mark crash point with >>>)
            p = buf;
            if (cur == base)
            {
                *p++ = '>';
                *p++ = '>';
                *p++ = '>';
                *p++ = ' ';
            } else
            {
                *p++ = ' ';
                *p++ = ' ';
                *p++ = ' ';
                *p++ = ' ';
            }
            p = u64ToAddrHex(p, reinterpret_cast<uintptr_t>(cur));
            p = StrCopyManual(p, " ");
            p = StrCopyManual(p, insn);
            *p = '\0';
            DllLogger::LogCrash("PW:DUMP", buf);

            cur += ilen;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        DllLogger::LogCrash("PW:DUMP", "(cannot read crash site memory)");
    }
}

// =============================================================================
//  VEH HANDLER (called first, before any SEH)
// =============================================================================

// Walk a copy of the actual exception context, not this VEH's own call stack.
// Stop at missing unwind data instead of guessing that stack data is a return PC.
static void DumpCrashStack(const CONTEXT *source)
{
    CONTEXT frame = *source;
    __try
    {
        for (unsigned i = 0; i < 24 && frame.Rip; ++i)
        {
            char line[96];
            char *p = StrCopyManual(line, "RIP=");
            p = u64ToAddrHex(p, frame.Rip);
            p = StrCopyManual(p, " RSP=");
            p = u64ToAddrHex(p, frame.Rsp);
            DllLogger::LogCrash("PW:STACK", line);
            DWORD64 image = 0, establisher = 0;
            const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(frame.Rip, &image, nullptr);
            if (!function)
            {
                DllLogger::LogCrash("PW:STACK", "no unwind metadata; trace stopped");
                break;
            }
            const DWORD64 oldRip = frame.Rip, oldRsp = frame.Rsp;
            PVOID handlerData = nullptr;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, frame.Rip, function, &frame,
                             &handlerData, &establisher, nullptr);
            if (frame.Rsp <= oldRsp || frame.Rip == oldRip)
            {
                DllLogger::LogCrash("PW:STACK", "non-progressing unwind; trace stopped");
                break;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        DllLogger::LogCrash("PW:STACK", "unreadable unwind frame; trace stopped");
    }
}

static LONG CALLBACK VEH_Handler(PEXCEPTION_POINTERS ExceptionInfo)
{
    // Re-entrancy guard: if we crash inside our handler, bail immediately
    if (InterlockedIncrement(&g_InsideVEH) != 1)
    {
        InterlockedDecrement(&g_InsideVEH);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    InterlockedIncrement(&g_PatternReaders);
    __try
    {
        InterlockedIncrement(&g_Stats.totalCaught);

        const DWORD code = ExceptionInfo->ExceptionRecord->ExceptionCode;
        const uintptr_t crashRip = ExceptionInfo->ContextRecord->Rip;
        const uintptr_t crashAddr =
                ExceptionInfo->ExceptionRecord->ExceptionAddress
                    ? reinterpret_cast<uintptr_t>(
                        ExceptionInfo->ExceptionRecord->ExceptionAddress)
                    : 0;

        // ── Fast path: only handle Access Violations ──
        if (code != EXCEPTION_ACCESS_VIOLATION)
        {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        InterlockedIncrement(&g_Stats.accessViolations);

        // ── Dump full crash context (RIP + module+offset + disassembly) ──
        DumpCrashSite(crashRip);

        // ── Dump registers for RIP=0 triage ────────────────────────────────
        // When RIP==0 the CPU jumped to a NULL/garbage target.  The stack pointer
        // and the return address it points to tell us exactly which `call`/`ret`
        // produced the bad target — dump RSP, the value at [RSP] (caller return
        // addr) and the volatile registers so the offending vtable/function-pointer
        // slot can be identified in the disassembly.
        {
            const auto *ctx = ExceptionInfo->ContextRecord;
            char rbuf[160];
            char *rp = rbuf;
            rp = StrCopyManual(rp, "RSP=");
            rp = u64ToAddrHex(rp, ctx->Rsp);
            rp = StrCopyManual(rp, " [RSP]=");
            uintptr_t retAddr = 0;
            __try
            {
                retAddr = *reinterpret_cast<const uintptr_t *>(ctx->Rsp);
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            rp = u64ToAddrHex(rp, retAddr);
            DllLogger::LogCrash("PW:CTX", rbuf);

            rp = rbuf;
            rp = StrCopyManual(rp, "RAX=");
            rp = u64ToAddrHex(rp, ctx->Rax);
            rp = StrCopyManual(rp, " RCX=");
            rp = u64ToAddrHex(rp, ctx->Rcx);
            rp = StrCopyManual(rp, " RDX=");
            rp = u64ToAddrHex(rp, ctx->Rdx);
            DllLogger::LogCrash("PW:CTX", rbuf);

            rp = rbuf;
            rp = StrCopyManual(rp, "R8=");
            rp = u64ToAddrHex(rp, ctx->R8);
            rp = StrCopyManual(rp, " R9=");
            rp = u64ToAddrHex(rp, ctx->R9);
            rp = StrCopyManual(rp, " RBX=");
            rp = u64ToAddrHex(rp, ctx->Rbx);
            rp = StrCopyManual(rp, " RBP=");
            rp = u64ToAddrHex(rp, ctx->Rbp);
            DllLogger::LogCrash("PW:CTX", rbuf);
            rp = StrCopyManual(rbuf, "RSI=");
            rp = u64ToAddrHex(rp, ctx->Rsi);
            rp = StrCopyManual(rp, " RDI=");
            rp = u64ToAddrHex(rp, ctx->Rdi);
            DllLogger::LogCrash("PW:CTX", rbuf);
            rp = StrCopyManual(rbuf, "R12=");
            rp = u64ToAddrHex(rp, ctx->R12);
            rp = StrCopyManual(rp, " R13=");
            rp = u64ToAddrHex(rp, ctx->R13);
            rp = StrCopyManual(rp, " R14=");
            rp = u64ToAddrHex(rp, ctx->R14);
            rp = StrCopyManual(rp, " R15=");
            rp = u64ToAddrHex(rp, ctx->R15);
            DllLogger::LogCrash("PW:CTX", rbuf);
            const auto *record = ExceptionInfo->ExceptionRecord;
            if (record->NumberParameters >= 2)
            {
                rp = StrCopyManual(rbuf, "operation=");
                rp = StrCopyManual(rp, record->ExceptionInformation[0] == 0 ? "read" :
                                       record->ExceptionInformation[0] == 1 ? "write" :
                                       record->ExceptionInformation[0] == 8 ? "execute" : "unknown");
                rp = StrCopyManual(rp, " address=");
                rp = u64ToAddrHex(rp, record->ExceptionInformation[1]);
                DllLogger::LogCrash("PW:AV", rbuf);
                MEMORY_BASIC_INFORMATION page = {};
                if (VirtualQuery(reinterpret_cast<const void *>(record->ExceptionInformation[1]),
                                 &page, sizeof(page)) == sizeof(page))
                {
                    rp = StrCopyManual(rbuf, "allocation=");
                    rp = u64ToAddrHex(rp, reinterpret_cast<uintptr_t>(page.AllocationBase));
                    rp = StrCopyManual(rp, " state=");
                    rp = u64ToHex(rp, page.State);
                    rp = StrCopyManual(rp, " protect=");
                    rp = u64ToHex(rp, page.Protect);
                    DllLogger::LogCrash("PW:PAGE", rbuf);
                }
            }
        }

        DumpCrashStack(ExceptionInfo->ContextRecord);

        // Log the crash for diagnostics
        DllLogger::LogCrashAddr("PW:AV", "Access Violation at RIP=0x", crashRip, "");
        if (crashAddr != crashRip)
        {
            DllLogger::LogCrashAddr("PW:AV", "   ExceptionAddress=0x", crashAddr, "");
        }

        // ── Look up known pattern ──
        if (const CrashPattern *pattern = FindMatchingPattern(crashRip))
        {
            DllLogger::LogCrashAddr("PW:RECOVER", "Known pattern matched, recovering RIP=0x",
                                    crashRip, "");
            if (TryRecoverWithPattern(ExceptionInfo, pattern))
            {
                return EXCEPTION_CONTINUE_EXECUTION;
            }
            InterlockedIncrement(&g_Stats.recoveryFailures);
            DllLogger::LogCrash("PW:FAIL", "Recovery failed, passing to next handler");
        } else
        {
            InterlockedIncrement(&g_Stats.unknownPassed);
            DllLogger::LogCrashAddr("PW:PASS", "Unknown Access Violation, passing through RIP=0x",
                                    crashRip, "");
        }

        return EXCEPTION_CONTINUE_SEARCH;
    } __finally
    {
        InterlockedDecrement(&g_PatternReaders);
        InterlockedDecrement(&g_InsideVEH);
    }
}

// =============================================================================
//  INSTALL / UNINSTALL
// =============================================================================

void ProcessWatcher::Install()
{
    if (g_Installed)
        return;

    const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
    if (!Encrypto::AntiDebugger::AllowsOwnOperation(observed))
    {
        DllLogger::Log("PW:ADMISSION", "confirmed attachment; new owned registration denied");
        return;
    }
    Encrypto::AntiDebugger::LogObservation("DLL registration", observed);
    // Register VEH — call=1 means first in chain (highest priority)
    g_VEHHandle = AddVectoredExceptionHandler(1, VEH_Handler);
    if (!g_VEHHandle)
    {
        DllLogger::Log("PW:INSTALL", "AddVectoredExceptionHandler FAILED");
        return;
    }

    g_Installed = true;
    DllLogger::Log("PW:INSTALL", "ProcessWatcher installed (VEH active)");
}

void ProcessWatcher::Uninstall()
{
    if (!g_Installed)
        return;

    if (!StopIntegrityScan())return;
    if (g_VEHHandle)
    {
        if (!RemoveVectoredExceptionHandler(g_VEHHandle))return;
        g_VEHHandle = nullptr;
    }

    // Free pattern table
    ClearPatterns();

    g_Installed = false;
    DllLogger::Log("PW:UNINSTALL", "ProcessWatcher uninstalled");
}

bool ProcessWatcher::IsInstalled()
{
    return g_Installed;
}

// =============================================================================
//  PATTERN TABLE MANAGEMENT
// =============================================================================

void ProcessWatcher::AddKnownPattern(const CrashPattern &pattern)
{
    AcquireSRWLockExclusive(&g_PatternWriter);
    const auto *old = LoadPatterns();
    const size_t count = old ? size_t(old->count) : 0;
    for (size_t i = 0; i < count; ++i)
    {
        const auto &p = old->entries[i];
        bool same = p.crashRip == pattern.crashRip && p.crashModuleBase == pattern.crashModuleBase &&
                    p.crashModuleSize == pattern.crashModuleSize && p.useRVA == pattern.useRVA && p.crashRVA == pattern.
                    crashRVA &&
                    p.skipBytes == pattern.skipBytes && p.hasRegisterFix == pattern.hasRegisterFix && p.registerFixCount
                    == pattern.registerFixCount &&
                    p.patchAddr == pattern.patchAddr && p.patchValue == pattern.patchValue && p.recoverLimit == pattern.
                    recoverLimit;
        for (int j = 0; same && j < 4; ++j)
            same = p.registerFixes[j].regIndex == pattern.registerFixes[j].regIndex && p.registerFixes[j].value ==
                   pattern.registerFixes[j].value;
        if (same)
        {
            ReleaseSRWLockExclusive(&g_PatternWriter);
            return;
        } // Keep the existing recovery count.
    }
    if (count >= INT_MAX || count + 1 > SIZE_MAX / sizeof(CrashPattern))
    {
        ReleaseSRWLockExclusive(&g_PatternWriter);
        return;
    }
    auto *next = static_cast<PatternSnapshot *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(PatternSnapshot)));
    auto *items = static_cast<CrashPattern *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                        (count + 1) * sizeof(CrashPattern)));
    if (next && items)
    {
        next->count = int(count + 1);
        next->entries = items;
        for (size_t i = 0; i < count; ++i)
        {
            memcpy(&items[i], &old->entries[i], offsetof(CrashPattern, recoverCount));
            items[i].recoverCount = InterlockedCompareExchange(
                const_cast<volatile LONG *>(reinterpret_cast<const volatile LONG *>(&old->entries[i].recoverCount)), 0,
                0);
        }
        items[count] = pattern;
        RetirePatterns(static_cast<PatternSnapshot *>(InterlockedExchangePointer(&g_PatternPublication, next)));
        DllLogger::LogAddr("PW:METADATA", "pattern entries=", count + 1, "");
        DllLogger::LogAddr("PW:METADATA", "snapshot bytes=",
                           sizeof(PatternSnapshot) + (count + 1) * sizeof(CrashPattern),
                           "; active readers retain former snapshots");
    } else
    {
        if (next)HeapFree(GetProcessHeap(), 0, next);
        if (items)HeapFree(GetProcessHeap(), 0, items);
    }
    ReleaseSRWLockExclusive(&g_PatternWriter);
}

void ProcessWatcher::ClearPatterns()
{
    AcquireSRWLockExclusive(&g_PatternWriter);
    RetirePatterns(static_cast<PatternSnapshot *>(InterlockedExchangePointer(&g_PatternPublication, nullptr)));
    ReleaseSRWLockExclusive(&g_PatternWriter);
    // Metadata drainage says nothing about DLL code/OS dispatch drainage.
}

int ProcessWatcher::GetPatternCount()
{
    InterlockedIncrement(&g_PatternReaders);
    const auto *p = LoadPatterns();
    const int count = p ? p->count : 0;
    InterlockedDecrement(&g_PatternReaders);
    return count;
}

// =============================================================================
//  GAME CRASH-PATTERN REGISTRATION
//
//  Locates the game's own crash sites via AOB (no hardcoded RVAs) and
//  registers the corresponding recovery patterns.  This keeps game-specific
//  knowledge inside ProcessWatcher instead of scattering it through dllmain.
// =============================================================================

// ── Weapon-overheat null-dereference (sub_140203FE0) ───────────────────────
//
// The overheat effect initializer loads a resource through a find-or-create
// factory that returns the object via an out-pointer (v68), then immediately
// dereferences it WITHOUT a null check:
//
//   <crash>    mov rax,[rcx]     ; rcx == v68 == NULL (NULL vtable load)
//   <crash+0E> call [rax+0C8]    ; v68->method() — deref NULL
//   <crash+2E> jz  <loopTail>    ; if(!v68) skip release (has null-check)
//   <loopTail> inc esi           ; v35++
//   <loopTail+6> jmp <loopHead>  ; loop continues → re-crash every iteration
//   <loopTail+0B> mov edx,[rbx+4A0] ; <== LOOP EXIT (break target)
//
// The fault site sits INSIDE a for-loop.  A plain `skipBytes` (skip past
// `call [rax+0xC8]`) only skips ONE iteration; the loop re-runs and re-crashes
// on the same address because find-or-create keeps returning NULL, producing
// an infinite Access Violation→RECOVER loop.
//
// Fix: jump RIP straight to the loop exit (equivalent to the missing
// "if (!v68) break;").  Both the crash site and the loop exit are computed
// dynamically from the matched instruction stream:
//   - crash site = FindPattern result (AOB, disp/imm/rel all wildcarded)
//   - loop tail  = crash + 0x2E + 2 + rel8   (read the jz displacement)
//   - loop exit  = loop tail + 0x0B           (inc esi=2 + add r14,8=4 + jmp=5)
// Only the instruction-structure offsets (0x2E / 0x0B) are literal; they are
// fixed by the compiler and do not drift across game updates.
static void RegisterOverheatNullDeref(const char *gameModuleName,
                                      uintptr_t gameModuleBase)
{
    // AOB: crash site .. jz (rel8 wildcarded).  Only opcode/ModRM bytes are
    // exact; every disp/imm/rel byte is a 0x00 placeholder controlled by mask.
    static const BYTE kPattern[] = {
        0x48, 0x8B, 0x01, 0x49, 0x8B, 0x14, 0x16, 0x48, // mov rax,[rcx]; mov rdx,[r14+rdx]
        0x81, 0xC2, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x90, // add rdx,imm32; call [rax+disp32]
        0x00, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x07, 0x49, // (call disp done); mov rax,[rdi]
        0x8B, 0x0C, 0x06, 0x48, 0x8B, 0x43, 0x08, 0x48, // mov rcx,[r14+rax]; mov rax,[rbx+8]
        0x89, 0x81, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8B, // mov [rcx+disp32],rax
        0x44, 0x24, 0x00, 0x48, 0x85, 0xC0, 0x74, 0x00, // mov rax,[rsp+disp8]; test rax,rax; jz rel8
    };
    static constexpr char kMask[] =
            "**********????**????**************????****?****?";

    const uintptr_t crash = Memory::FindPattern(gameModuleName, kPattern, kMask);
    if (!crash)
    {
        DllLogger::Log("PW:NULLCHK", "overheat null-deref AOB not found");
        return;
    }

    // Loop tail (inc esi) = jz target.  jz sits at crash+0x2E; its rel8 is the
    // byte at crash+0x2F.  tail = (crash+0x2E) + 2 + rel8.
    constexpr uintptr_t kJzOffset = 0x2E; // jz opcode offset from crash site
    const int8_t rel8 = *reinterpret_cast<const int8_t *>(crash + kJzOffset + 1);
    const uintptr_t loopTail = crash + kJzOffset + 2 + rel8;

    // Loop exit = loopTail + (inc esi [2] + add r14,8 [4] + jmp rel32 [5]).
    constexpr uintptr_t kLoopExitOffset = 0x0B;
    const uintptr_t loopExit = loopTail + kLoopExitOffset;

    CrashPattern np = {};
    np.useRVA = true;
    np.crashModuleBase = gameModuleBase;
    np.crashRVA = static_cast<uint32_t>(crash - gameModuleBase);
    np.skipBytes = 0; // unused — we jump to the loop exit instead
    np.hasRegisterFix = true;
    np.registerFixes[0].regIndex = static_cast<int>(
        reinterpret_cast<size_t>(&static_cast<CONTEXT *>(nullptr)->Rip));
    np.registerFixes[0].value = loopExit;
    np.registerFixCount = 1;
    np.recoverLimit = 0; // safe: jumping out of the loop cannot re-loop
    AddKnownPattern(np);

    DllLogger::LogAddr("PW:NULLCHK", "overheat null-deref: crash=0x", crash, "");
    DllLogger::LogAddr("PW:NULLCHK", "  loop exit=0x", loopExit, "");
}

void ProcessWatcher::RegisterGameCrashPatterns(const char *gameModuleName,
                                               uintptr_t gameModuleBase)
{
    RegisterOverheatNullDeref(gameModuleName, gameModuleBase);
}

// =============================================================================
//  STATISTICS
// =============================================================================

void ProcessWatcher::GetStats(Stats &out)
{
    out.totalCaught = InterlockedCompareExchange(&g_Stats.totalCaught, 0, 0);
    out.accessViolations =
            InterlockedCompareExchange(&g_Stats.accessViolations, 0, 0);
    out.knownRecovered =
            InterlockedCompareExchange(&g_Stats.knownRecovered, 0, 0);
    out.unknownPassed = InterlockedCompareExchange(&g_Stats.unknownPassed, 0, 0);
    out.recoveryFailures =
            InterlockedCompareExchange(&g_Stats.recoveryFailures, 0, 0);
}

void ProcessWatcher::ResetStats()
{
    InterlockedExchange(&g_Stats.totalCaught, 0);
    InterlockedExchange(&g_Stats.accessViolations, 0);
    InterlockedExchange(&g_Stats.knownRecovered, 0);
    InterlockedExchange(&g_Stats.unknownPassed, 0);
    InterlockedExchange(&g_Stats.recoveryFailures, 0);
}

// =============================================================================
//  INTEGRITY SCAN — periodic background thread
// =============================================================================

#include <TlHelp32.h>

typedef LONG NTSTATUS;
#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

using ProcessWatcher::HookContext;

namespace
{
    // ── Scan state ───────────────────────────────────────────────────────
    static HANDLE g_hScanThread = nullptr;
    static volatile LONG g_bStopScan = 0;
    static void *volatile g_HookPublication = nullptr;
    static SRWLOCK g_HookAccess = SRWLOCK_INIT;
    static uintptr_t g_DllBase = 0;
    static SIZE_T g_DllSize = 0;

    // ── CRC32 table (IEEE 802.3 polynomial) ─────────────────────────────
    static uint32_t s_crcTable[256];
    static bool s_crcInit = false;
    static SRWLOCK s_crcLock = SRWLOCK_INIT;

    void InitCrcTable()
    {
        AcquireSRWLockExclusive(&s_crcLock);
        if (s_crcInit)
        {
            ReleaseSRWLockExclusive(&s_crcLock);
            return;
        }
        for (int i = 0; i < 256; ++i)
        {
            uint32_t crc = static_cast<uint32_t>(i);
            for (int j = 0; j < 8; ++j)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0u);
            s_crcTable[i] = crc;
        }
        s_crcInit = true;
        ReleaseSRWLockExclusive(&s_crcLock);
    }

    uint32_t Crc32(const void *data, size_t len)
    {
        InitCrcTable();
        uint32_t crc = 0xFFFFFFFFu;
        auto *p = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < len; ++i)
            crc = (crc >> 8) ^ s_crcTable[(crc ^ p[i]) & 0xFF];
        return crc ^ 0xFFFFFFFFu;
    }

    // ── Helpers ──────────────────────────────────────────────────────────

    // Write tag + prefix + hex value to ring buffer (so it appears in log files)
    void LogVal(const char *tag, const char *prefix, uint64_t val,
                const char *suffix)
    {
        char buf[80];
        char *p = buf;
        for (const char *s = prefix; *s; ++s)
            *p++ = *s;
        p = u64ToHex(p, val);
        for (const char *s = suffix; *s; ++s)
            *p++ = *s;
        *p = '\0';
        DllLogger::Log(tag, buf);
    }

    // ── 1. Hook health check ─────────────────────────────────────────────

    bool ScanHookHealth(int scanNum)
    {
        AcquireSRWLockShared(&g_HookAccess);
        __try
        {
            DllLogger::Log("PW:SCAN", "--- Hook Health ---");
            const auto *published = static_cast<const HookContext *>(InterlockedCompareExchangePointer(
                &g_HookPublication, nullptr, nullptr));
            const HookContext g_HookCtx = published ? *published : HookContext{};
            if (!published || !g_HookCtx.hookedSwapChain ||
                !g_HookCtx.originalVTable || !g_HookCtx.newVTable)
            {
                DllLogger::Log(
                    "PW:SCAN",
                    "SKIP: hook context not yet set (hooks may not be installed)");
                return true;
            }

            bool repaired = false;

            __try
            {
                void ***pVT = reinterpret_cast<void ***>(g_HookCtx.hookedSwapChain);
                void **vt = *pVT;

                DllLogger::LogAddr("PW:SCAN", "SwapChain=",
                                   reinterpret_cast<uintptr_t>(g_HookCtx.hookedSwapChain),
                                   "");
                DllLogger::LogAddr("PW:SCAN", "OrigVTable=",
                                   reinterpret_cast<uintptr_t>(g_HookCtx.originalVTable),
                                   "");
                DllLogger::LogAddr("PW:SCAN", "NewVTable=",
                                   reinterpret_cast<uintptr_t>(g_HookCtx.newVTable), "");

                // Check Present (index 8)
                LogVal("PW:SCAN", "Present: expected=0x",
                       reinterpret_cast<uintptr_t>(g_HookCtx.expectedPresent), "");
                LogVal("PW:SCAN", "Present: current=0x", reinterpret_cast<uintptr_t>(vt[8]),
                       "");
                if (vt[8] != g_HookCtx.expectedPresent)
                {
                    DllLogger::Log("PW:SCAN", "Present MISMATCH — re-installing");
                    g_HookCtx.newVTable[8] = g_HookCtx.expectedPresent;
                    vt[8] = g_HookCtx.expectedPresent;
                    repaired = true;
                } else
                {
                    DllLogger::Log("PW:SCAN", "Present: OK");
                }

                // Check ResizeBuffers (index 13)
                LogVal("PW:SCAN", "ResizeBuffers: expected=0x",
                       reinterpret_cast<uintptr_t>(g_HookCtx.expectedResizeBuffers), "");
                LogVal("PW:SCAN", "ResizeBuffers: current=0x",
                       reinterpret_cast<uintptr_t>(vt[13]), "");
                if (vt[13] != g_HookCtx.expectedResizeBuffers)
                {
                    DllLogger::Log("PW:SCAN", "ResizeBuffers MISMATCH — re-installing");
                    g_HookCtx.newVTable[13] = g_HookCtx.expectedResizeBuffers;
                    vt[13] = g_HookCtx.expectedResizeBuffers;
                    repaired = true;
                } else
                {
                    DllLogger::Log("PW:SCAN", "ResizeBuffers: OK");
                }
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                DllLogger::Log("PW:SCAN", "Hook check faulted (swapchain may be dead)");
            }

            if (!repaired)
                DllLogger::Log("PW:SCAN", "Hooks: OK");
            else
                DllLogger::Log("PW:SCAN", "Hooks: REPAIRED");

            return true;
        } __finally
        {
            ReleaseSRWLockShared(&g_HookAccess);
        }
    }

    // ── 2. .text CRC32 check ─────────────────────────────────────────────

    bool ScanTextCRC(int)
    {
        const PeSnapshot cache = ReadPe();
        const auto *pe = &cache;
        if (!pe->crcReady)return true;
        const uint32_t crc = Crc32(reinterpret_cast<const void *>(pe->text), pe->textSize);
        if (crc != pe->crc)
        {
            DllLogger::LogAddr("PW:ALERT", "loaded .text observation changed; baseline=", pe->crc, "");
            // This is a post-initialization memory baseline, not file authentication.
            // Self-modifying transformations have not been independently classified.
            // An observation alone does not authorize terminating the host.
        }
        return true;
    }

    // ── 3. Memory page protection audit ──────────────────────────────────

    bool ScanPageProtections(int scanNum)
    {
        DllLogger::Log("PW:SCAN", "--- Page Protections ---");
        const PeSnapshot cache = ReadPe();
        const auto *pe = &cache;
        if (!pe || !pe->base)
        {
            DllLogger::Log("PW:SCAN", "Page prot scan: cache not available, skipped");
            return true;
        }

        int repaired = 0;
        uintptr_t addr = pe->base;
        const uintptr_t end = pe->base + pe->imageSize;

        while (addr < end)
        {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)))
                break;

            if (mbi.State == MEM_COMMIT && mbi.Protect == PAGE_EXECUTE_READWRITE)
            {
                DWORD old;
                if (VirtualProtect(mbi.BaseAddress, mbi.RegionSize, PAGE_EXECUTE_READ,
                                   &old))
                {
                    ++repaired;
                    DllLogger::LogAddr("PW:SCAN", "Repaired RWX page at 0x",
                                       reinterpret_cast<uintptr_t>(mbi.BaseAddress), "");
                }
            }
            addr = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        }

        if (repaired > 0)
            DllLogger::Log("PW:SCAN", "Page prot: repaired RWX pages");
        else
            DllLogger::Log("PW:SCAN", "Page prot: all clean");
        return true;
    }

    // ── 4. Anti-debug detection ──────────────────────────────────────────

    typedef NTSTATUS (NTAPI *NtQueryInformationProcess_t)(HANDLE, DWORD, PVOID,
                                                          ULONG, PULONG);

    bool ScanAntiDebug()
    {
        const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
        bool detected = observed.state == Encrypto::AntiDebugger::DetectionState::Detected;
        const char *reason = detected ? "process attachment observed" : "";
        if (observed.state == Encrypto::AntiDebugger::DetectionState::Unavailable)
            DllLogger::LogAddr("PW:SCAN", "attachment observation unavailable; error=", observed.error, "");
        // ⑤ Known debugger process names
        static ULONGLONG lastEnvironment = 0;
        const ULONGLONG now = GetTickCount64();
        if (!detected && (!lastEnvironment || now - lastEnvironment >= 30000))
        {
            lastEnvironment = now;
            const char *knownDebuggers[] = {
                "cheatengine-x86_64.exe",
                "cheatengine-i386.exe",
                "x64dbg.exe",
                "x32dbg.exe",
                "ollydbg.exe",
                "ida.exe",
                "ida64.exe",
                "windbg.exe",
                "devenv.exe",
            };
            constexpr int kDbgCount =
                    sizeof(knownDebuggers) / sizeof(knownDebuggers[0]);

            HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
            if (hSnap != INVALID_HANDLE_VALUE)
            {
                PROCESSENTRY32 pe = {sizeof(pe)};
                if (Process32First(hSnap, &pe))
                {
                    do
                    {
                        for (int i = 0; i < kDbgCount; ++i)
                        {
                            // Convert wide process name to narrow for comparison
                            char narrowName[260] = {};
                            WideCharToMultiByte(CP_ACP, 0, pe.szExeFile, -1, narrowName,
                                                sizeof(narrowName), nullptr, nullptr);
                            if (_stricmp(narrowName, knownDebuggers[i]) == 0)
                            {
                                DllLogger::Log("PW:ENV", knownDebuggers[i]);
                                // Tool presence is an environment clue, not target attachment.
                                break;
                            }
                        }
                    } while (!detected && Process32Next(hSnap, &pe));
                }
                CloseHandle(hSnap);
            }
        }

        if (!detected)
        {
            DllLogger::Log("PW:SCAN", observed.state == Encrypto::AntiDebugger::DetectionState::Unavailable
                                          ? "Attachment: unavailable"
                                          : "Attachment: not detected");
        } else
        {
            DllLogger::Log("PW:ANTIDBG", "Debugger detected —");
#ifndef NDEBUG
            DllLogger::Log("PW:ANTIDBG", reason);
#endif
            DllLogger::Log("PW:ANTIDBG", "Terminating process NOW");
            TerminateProcess(GetCurrentProcess(), 0xDEAD);
        }

        return !detected;
    }

    // ── 5. Statistics snapshot ───────────────────────────────────────────

    void ScanStats(int scanNum)
    {
        Stats s;
        ProcessWatcher::GetStats(s);
        DllLogger::Log("PW:SCAN", "--- Statistics ---");
        DllLogger::LogAddr(
            "PW:SCAN", "totalCaught=",
            static_cast<uint64_t>(InterlockedCompareExchange(&s.totalCaught, 0, 0)),
            "");
        DllLogger::LogAddr("PW:SCAN", "accessViolations=",
                           static_cast<uint64_t>(
                               InterlockedCompareExchange(&s.accessViolations, 0, 0)),
                           "");
        DllLogger::LogAddr("PW:SCAN", "knownRecovered=",
                           static_cast<uint64_t>(
                               InterlockedCompareExchange(&s.knownRecovered, 0, 0)),
                           "");
        DllLogger::LogAddr(
            "PW:SCAN", "unknownPassed=",
            static_cast<uint64_t>(InterlockedCompareExchange(&s.unknownPassed, 0, 0)),
            "");
        DllLogger::LogAddr("PW:SCAN", "recoveryFailures=",
                           static_cast<uint64_t>(
                               InterlockedCompareExchange(&s.recoveryFailures, 0, 0)),
                           "");
    }

    // ── Scan thread entry point ──────────────────────────────────────────

    DWORD WINAPI ScanThreadProc(LPVOID)
    {
        // initial delay to let hooks settle
        Sleep(5000);

        for (int scanNum = 1; InterlockedCompareExchange(&g_bStopScan, 0, 0) == 0;
             ++scanNum)
        {
            // ── Quick scan every 5s: hook health + anti-debug + stats ──
            DllLogger::Log("PW:SCAN", "=== Quick Scan ===");

            ScanHookHealth(scanNum);
            ScanAntiDebug();
            ScanStats(scanNum);

            // ── Deep scan every 6th cycle (30s): CRC + page protections ──
            if (scanNum % 6 == 0)
            {
                LogVal("PW:SCAN", "=== Deep Scan #", static_cast<uint64_t>(scanNum / 6),
                       " ===");
                ScanTextCRC(scanNum);
                ScanPageProtections(scanNum);
                DllLogger::Log("PW:SCAN", "=== Deep Scan complete ===");
            }

            // sleep 5s with cancellation check + fast anti-debug every 1s
            for (DWORD waited = 0;
                 waited < 5000 && InterlockedCompareExchange(&g_bStopScan, 0, 0) == 0;
                 waited += 1000)
            {
                Sleep(1000);
                if (InterlockedCompareExchange(&g_bStopScan, 0, 0) != 0)
                    break;
                if (ProcessWatcher::CheckAntiDebug())
                {
                    DllLogger::Log("PW:ANTIDBG", "Debugger detected (1s check)");
                    TerminateProcess(GetCurrentProcess(), 0xDEAD);
                }
            }
        }

        return 0;
    }
} // anonymous namespace

// ── CheckAntiDebug — mirrors AntiDebugger::RunAll ───────────────────────

bool ProcessWatcher::CheckAntiDebug()
{
    const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
    if (observed.state == Encrypto::AntiDebugger::DetectionState::Unavailable)
        DllLogger::LogAddr("PW:SCAN", "attachment unavailable, error=", observed.error, "");
    return observed.state == Encrypto::AntiDebugger::DetectionState::Detected;
}

void ProcessWatcher::SetHookContext(const HookContext &ctx)
{
    // Non-null contexts originate from a live Present call; acquire ownership
    // before publication, not by probing an old cached address in the scanner.
    HookContext *copy = nullptr;
    if (ctx.hookedSwapChain || ctx.originalVTable || ctx.newVTable)
    {
        copy = static_cast<HookContext *>(HeapAlloc(GetProcessHeap(), 0, sizeof(HookContext)));
        if (!copy)return;
        *copy = ctx;
        if (copy->hookedSwapChain)copy->hookedSwapChain->AddRef();
    } // Empty publication must not depend on another successful allocation.
    AcquireSRWLockExclusive(&g_HookAccess);
    auto *old = static_cast<HookContext *>(InterlockedExchangePointer(&g_HookPublication, copy));
    ReleaseSRWLockExclusive(&g_HookAccess);
    if (old)
    {
        if (old->hookedSwapChain)old->hookedSwapChain->Release();
        HeapFree(GetProcessHeap(), 0, old);
    }
}

void ProcessWatcher::SetPeCache(uintptr_t dllBase, SIZE_T imageSize,
                                uintptr_t textVA, SIZE_T textSize)
{
    if (!dllBase || imageSize > UINTPTR_MAX - dllBase || textVA < dllBase ||
        textVA - dllBase > imageSize || textSize > imageSize - (textVA - dllBase))
        return;
    auto *copy = static_cast<PeSnapshot *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(PeSnapshot)));
    if (!copy)return;
    *copy = {dllBase, textVA, imageSize, textSize, 0, false};
    // Canonical object: loaded .text VirtualSize, after relocations/imports/init.
    // Packer raw-file CRC is a different object and is not used as this baseline.
    if (textSize)
    {
        copy->crc = Crc32(reinterpret_cast<const void *>(textVA), textSize);
        copy->crcReady = true;
    }
    AcquireSRWLockExclusive(&g_PeAccess);
    auto *old = InterlockedExchangePointer(&g_PePublication, copy);
    ReleaseSRWLockExclusive(&g_PeAccess);
    if (old)HeapFree(GetProcessHeap(), 0, old);
}

void ProcessWatcher::StartIntegrityScan(uintptr_t dllBase, uintptr_t dllSize)
{
    if (g_hScanThread)
        return;
    const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
    Encrypto::AntiDebugger::LogObservation("DLL scanner admission", observed);
    if (!Encrypto::AntiDebugger::AllowsOwnOperation(observed))
    {
        DllLogger::Log("PW:ADMISSION", "confirmed attachment; new owned scanner denied");
        return;
    }
    g_DllBase = dllBase;
    g_DllSize = dllSize;
    InterlockedExchange(&g_bStopScan, 0);
    g_hScanThread = CreateThread(nullptr, 0, ScanThreadProc, nullptr, 0, nullptr);
    if (g_hScanThread)
    {
        DllLogger::Log("PW:SCAN",
                       "Integrity scan thread started (5s quick / 30s deep)");
    } else
    {
        DllLogger::Log("PW:SCAN", "Failed to create scan thread");
    }
}

void ProcessWatcher::SetTextBaseline(uint32_t crc)
{
    DllLogger::LogAddr("PW:BASELINE", "file CRC diagnostic only, not loaded-image baseline=", crc, "");
}

bool ProcessWatcher::StopIntegrityScan()
{
    if (!g_hScanThread)
        return true;
    InterlockedExchange(&g_bStopScan, 1);
    const DWORD wait = WaitForSingleObject(g_hScanThread, 10000);
    if (wait != WAIT_OBJECT_0)
    {
        const DWORD error = wait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
        DllLogger::LogAddr("PW:SCAN", "scanner not joined; wait error=", error, "");
        SetLastError(error);
        return false;
    }
    CloseHandle(g_hScanThread);
    g_hScanThread = nullptr;
    DllLogger::Log("PW:SCAN", "Integrity scan thread joined");
    return true;
}

#ifdef _MSC_VER
extern "C" int __cdecl _stricmp(const char *, const char *);
#endif
