#include "NoPump.h"
#include "memory.h"
#include <Windows.h>
#include <string.h>

#include "features.h"

bool NoPump::isEnabled = false;

static constexpr BYTE kCrashPattern[] = {
    0x48, 0x8B, 0x89, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rcx+270h]
    0x48, 0x8B, 0x01, // mov rax, [rcx]
    0xFF, 0x90, 0x00, 0x00, 0x00, 0x00, // call qword ptr [rax+0C8h]
    0x90, // nop
    0x48, 0x8B, 0x13, // mov rdx, [rbx]
    0x48, 0x85, 0xD2, // test rdx, rdx
};
static constexpr char kCrashMask[] =
        "***????" // mov rcx, [rcx+270h]
        "***" // mov rax, [rcx]
        "**????" // call qword ptr [rax+0C8h]
        "*" // nop
        "***" // mov rdx, [rbx]
        "***"; // test rdx, rdx
static_assert(sizeof(kCrashPattern) == sizeof(kCrashMask) - 1, "AOB/mask length mismatch");
static constexpr uintptr_t kSkipDelta = 17;

static uintptr_t g_crashAddr = 0;
static uintptr_t g_skipAddr = 0;

static PVOID g_veh = nullptr;

static LONG CALLBACK CrashGuard(PEXCEPTION_POINTERS ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
    {
        if (g_crashAddr && ep->ContextRecord->Rip == g_crashAddr)
        {
            ep->ContextRecord->Rip = g_skipAddr;
            return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static const BYTE kPattern[] = {0x5F, 0x50, 0x75, 0x6D, 0x70};
static constexpr size_t kPatternLen = 5;

static constexpr size_t kMaxTracked = 4096;

struct TrackedString
{
    uintptr_t addr;
    BYTE orig[4];
};

static TrackedString g_tracked[kMaxTracked];
static size_t g_trackedCount = 0;

static HANDLE g_thread = nullptr;
static volatile LONG g_running = 0;
static volatile bool g_stop = false;

static bool IsPrintable(uint8_t c)
{
    return c >= 32 && c < 127;
}

static uintptr_t FindStringStart(uintptr_t matchAddr)
{
    for (int i = 1; i <= 48; ++i)
    {
        uint8_t c = 0;
        if (!Memory::SafeReadByte(matchAddr - i, c))
            return matchAddr - static_cast<uintptr_t>(i - 1);
        if (c == 0 || !IsPrintable(c))
            return matchAddr - static_cast<uintptr_t>(i - 1);
    }
    return matchAddr - 48;
}

static bool IsTracked(uintptr_t addr)
{
    for (size_t i = 0; i < g_trackedCount; ++i)
        if (g_tracked[i].addr == addr)
            return true;
    return false;
}

static bool IsAnimNameStart(uintptr_t start)
{
    uint8_t p[2] = {0, 0};
    if (Memory::ReadMemoryBlock(start, p, 2) < 2)
        return false;
    if (p[0] == 'F' && p[1] == 'P')
        return true;
    if (p[0] == 'R' && p[1] == '_')
        return true;
    if (p[0] == 'T' && p[1] == 'P')
        return true;
    if (p[0] == 'G' && p[1] == '_')
        return true;
    if (p[0] == '_' && p[1] == 'P')
        return true;
    return false;
}

static void ScanRegion(uintptr_t base, size_t size)
{
    if (size < kPatternLen || g_trackedCount >= kMaxTracked)
        return;

    static uint8_t buf[0x40000 + kPatternLen];
    size_t offset = 0;
    while (offset < size && g_trackedCount < kMaxTracked)
    {
        size_t want = (size - offset < 0x40000) ? (size - offset) : 0x40000;
        const SIZE_T got = Memory::ReadMemoryBlock(base + offset, buf, want);
        if (got < kPatternLen)
            break;

        for (size_t i = 0; i + kPatternLen <= got; ++i)
        {
            if (memcmp(buf + i, kPattern, kPatternLen) == 0)
            {
                const uintptr_t start = FindStringStart(base + offset + i);
                if (start >= 0x10000 && !IsTracked(start) && IsAnimNameStart(start))
                {
                    g_tracked[g_trackedCount].addr = start;
                    Memory::ReadMemoryBlock(start, g_tracked[g_trackedCount].orig, 4);
                    ++g_trackedCount;
                    if (g_trackedCount >= kMaxTracked)
                        break;
                }
            }
        }

        if (got <= kPatternLen - 1)
            break;
        offset += got - (kPatternLen - 1);
    }
}

static void ScanAll()
{
    g_trackedCount = 0;

    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t cursor = 0;
    while (VirtualQuery(reinterpret_cast<LPCVOID>(cursor), &mbi, sizeof(mbi)) ==
           sizeof(mbi))
    {
        const bool writable =
        (mbi.Protect & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE |
                        PAGE_EXECUTE_WRITECOPY)) != 0;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && writable &&
            mbi.RegionSize >= 0x1000)
        {
            ScanRegion(reinterpret_cast<uintptr_t>(mbi.BaseAddress), mbi.RegionSize);
        }

        const uintptr_t next =
                reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= cursor)
            break;
        cursor = next;
    }
}

static void ClearOnce()
{
    for (size_t i = 0; i < g_trackedCount; ++i)
        Memory::WriteInt(g_tracked[i].addr, 0);
}

static void RestoreAll()
{
    for (size_t i = 0; i < g_trackedCount; ++i)
    {
        uint32_t v = 0;
        memcpy(&v, g_tracked[i].orig, 4);
        Memory::WriteInt(g_tracked[i].addr, v);
    }
}

static DWORD WINAPI ThreadProc(LPVOID)
{
    while (!g_stop)
    {
        ScanAll();
        if (g_trackedCount > 0)
        {
            ClearOnce();
            break;
        }
        Sleep(500);
    }
    return 0;
}

void NoPump::Install()
{
    if (InterlockedExchange(&g_running, 1))
        return;

    g_stop = false;
    g_trackedCount = 0;

    if (!g_crashAddr)
    {
        g_crashAddr = Memory::FindUniquePattern(GAME_MODULE, kCrashPattern, kCrashMask);
        if (g_crashAddr)
            g_skipAddr = g_crashAddr + kSkipDelta;
    }

    if (!g_veh)
        g_veh = AddVectoredExceptionHandler(1, CrashGuard);

    g_thread = CreateThread(nullptr, 0, ThreadProc, nullptr, 0, nullptr);
    if (!g_thread)
    {
        InterlockedExchange(&g_running, 0);
        return;
    }
}

void NoPump::Uninstall()
{
    if (!InterlockedExchange(&g_running, 0))
        return;

    g_stop = true;
    if (g_thread)
    {
        WaitForSingleObject(g_thread, 5000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }

    RestoreAll();
    g_trackedCount = 0;

    if (g_veh)
    {
        RemoveVectoredExceptionHandler(g_veh);
        g_veh = nullptr;
    }
}

bool NoPump::Run()
{
    return InterlockedCompareExchange(&g_running, 0, 0) != 0;
}
