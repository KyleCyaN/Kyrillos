#include "BotLobby.h"
#include "memory.h"
#include "features.h"
#include "features/common/EntryPatch.h"
#include "../../utils/DllLogger.h"

static SRWLOCK g_Lock = SRWLOCK_INIT;
static FeaturePatch::Entry g_Entry;
static void *g_Shellcode = nullptr;

static bool InstallLocked()
{
    if (!g_Entry.captured)
    {
        static constexpr BYTE pattern[] = {
            0x45, 0x32, 0xFF, // xor r15b, r15b
            0x84, 0xC0, // test al, al
            0x74, 0x00, // jz short loc_7FF61065AC91
            0x48, 0x8D, 0x15, 0x00, 0x00, 0x00, 0x00, // lea rdx, aAutomatchNameQ; "&_automatch_name=quickplaynewplayer"
            0x48, 0x8D, 0x4D, 0x00, // lea rcx, [rbp+1E0h+var_168]
        };
        static constexpr char patternMask[] =
                "***" // xor r15b, r15b
                "**" // test al, al
                "*?" // jz short loc_7FF61065AC91
                "***????" // lea rdx, aAutomatchNameQ; "&_automatch_name=quickplaynewplayer"
                "***?"; // lea rcx, [rbp+1E0h+var_168]
        static_assert(sizeof(pattern) == sizeof(patternMask) - 1, "AOB/mask length mismatch");
        const uintptr_t address = Memory::FindUniquePattern(GAME_MODULE, pattern, patternMask);
        if (!address)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        if (!g_Entry.Capture(address, 5, pattern)) return false;
    }
    if (!g_Shellcode)
    {
        void *candidate = Memory::AllocateNear(g_Entry.address);
        if (!candidate) return false;
        // Same instructions as before; construct once before publication.
        BYTE code[12] = {0x45, 0x32, 0xFF, 0xB0, 0x05, 0x84, 0xC0, 0xE9};
        int32_t rel = 0;
        const uintptr_t stub = reinterpret_cast<uintptr_t>(candidate);
        if (stub > UINTPTR_MAX - sizeof(code) ||
            !FeaturePatch::Relative32(stub + 7, 5, g_Entry.address + 5, rel))
        {
            Memory::FreeNear(candidate);
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        memcpy(code + 8, &rel, 4);
        memcpy(candidate, code, sizeof(code));
        if (!FlushInstructionCache(GetCurrentProcess(), candidate, sizeof(code)))
        {
            const DWORD error = GetLastError();
            Memory::FreeNear(candidate);
            SetLastError(error);
            return false;
        }
        g_Shellcode = candidate;
    }
    BYTE jump[5] = {0xE9};
    int32_t rel = 0;
    if (!FeaturePatch::Relative32(g_Entry.address, 5, reinterpret_cast<uintptr_t>(g_Shellcode), rel))
    {
        SetLastError(ERROR_ARITHMETIC_OVERFLOW);
        return false;
    }
    memcpy(jump + 1, &rel, 4);
    return g_Entry.ApplyDetour(jump);
}

bool BotRoom::TryInstall()
{
    AcquireSRWLockExclusive(&g_Lock);
    const bool ok = InstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_Lock);
    if (!ok) DllLogger::Log("BOTROOM", "install incomplete; retry remains enabled");
    SetLastError(error);
    return ok;
}

bool BotRoom::TryUninstall()
{
    AcquireSRWLockExclusive(&g_Lock);
    const bool ok = g_Entry.Restore();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_Lock);
    if (!ok) DllLogger::Log("BOTROOM", "restore incomplete; entry ownership retained");
    SetLastError(error);
    return ok;
}

void BotRoom::Install()
{
    (void) TryInstall();
}

void BotRoom::Uninstall()
{
    (void) TryUninstall();
}
