#include "features/common/RetainedDetour.h"
static RetainedDetour g_Detour = {0};
static SRWLOCK g_DetourLifecycleLock = SRWLOCK_INIT;
#include "../../../../Shared/ConfigValidation.h"
#include "RapidFire.h"
#include "memory.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

static uintptr_t g_ModuleBase = 0;
static bool g_Installed = false;
static uintptr_t g_HookAddr = 0;
static LPVOID g_Shellcode = nullptr;

static void InstallLocked()
{
    if (g_Detour.created)
    {
        g_Installed = RetainedDetourEnable(&g_Detour, g_HookAddr, g_Shellcode, 7) != FALSE;
        return; // Published executable bytes are never rebuilt.
    }
    if (g_Installed)
        return;

    g_ModuleBase = Memory::GetModuleBase(GAME_MODULE);
    if (!g_ModuleBase)
        return;

    static constexpr BYTE pattern[] = {
        0x45, 0x32, 0xF6, // xor r14b, r14b
        0x4C, 0x63, 0x7A, 0x00, // movsxd r15, dword ptr [rdx+8]
        0x4D, 0x8B, 0xE0, // mov r12, r8
    };
    static constexpr char mask[] =
            "***" // xor r14b, r14b
            "***?" // movsxd r15, dword ptr [rdx+8]
            "***"; // mov r12, r8
    static_assert(sizeof(pattern) == sizeof(mask) - 1, "AOB/mask length mismatch");
    const uintptr_t rapidFire = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
    if (!rapidFire)
        return;
    g_HookAddr = rapidFire + 3; // Full preceding instruction; hook address is unchanged.

    if (!g_Shellcode)
    {
        g_Shellcode = Memory::AllocateNear(g_HookAddr);
        if (!g_Shellcode)
        {
            return;
        }
    }

    auto code = static_cast<BYTE *>(g_Shellcode);
    size_t i = 0;

    // push rbx
    code[i++] = 0x53;

    // mov rbx, [rip + dispatch]
    code[i++] = 0x48;
    code[i++] = 0x8B;
    code[i++] = 0x1D;
    const uintptr_t targetAddr = Memory::ResolveAddress(LOCAL_PLAYER_BASE);
    int32_t dispatch = 0;
    if (!targetAddr || !Memory::TryRel32(reinterpret_cast<uintptr_t>(code + i) + 4, targetAddr, dispatch)) return;
    memcpy(&code[i], &dispatch, 4);
    i += 4;

    for (DWORD chain[] = {0x308, 0x90, 0x160, 0x38, 0x4E0, 0x8};
         DWORD off: chain)
    {
        code[i++] = 0x48;
        code[i++] = 0x8B;
        code[i++] = 0x9B;
        memcpy(&code[i], &off, 4);
        i += 4;
    }

    // add rbx, 40
    code[i++] = 0x48;
    code[i++] = 0x83;
    code[i++] = 0xC3;
    code[i++] = 0x40;

    // cmp rbx, rdx
    code[i++] = 0x48;
    code[i++] = 0x39;
    code[i++] = 0xD3;

    // pop rbx
    code[i++] = 0x5B;

    // jne to original
    const size_t jnePos = i;
    code[i++] = 0x0F;
    code[i++] = 0x85;
    const size_t jneOffsetPos = i;
    i += 4;

    // cmp byte ptr [rdx+8], 0B
    code[i++] = 0x80;
    code[i++] = 0x7A;
    code[i++] = 0x08;
    code[i++] = 0x0B;
    // je modify
    const size_t je1Pos = i;
    code[i++] = 0x0F;
    code[i++] = 0x84;
    const size_t je1OffsetPos = i;
    i += 4;

    // cmp byte ptr [rdx+8], 10
    code[i++] = 0x80;
    code[i++] = 0x7A;
    code[i++] = 0x08;
    code[i++] = 0x10;
    // je modify
    const size_t je2Pos = i;
    code[i++] = 0x0F;
    code[i++] = 0x84;
    const size_t je2OffsetPos = i;
    i += 4;

    // jmp original
    const size_t jmpPos = i;
    code[i++] = 0xE9;
    const size_t jmpOffsetPos = i;
    i += 4;

    // modify:
    const size_t modifyPos = i;
    code[i++] = 0xC6;
    code[i++] = 0x42;
    code[i++] = 0x08;
    code[i++] = 0x03;
    // jmp original
    code[i++] = 0xE9;
    const size_t jmp2OffsetPos = i;
    i += 4;

    const size_t originalPos = i;
    // movsxd r15, [rdx+8]
    code[i++] = 0x4C;
    code[i++] = 0x63;
    code[i++] = 0x7A;
    code[i++] = 0x08;
    // mov r12, r8
    code[i++] = 0x4D;
    code[i++] = 0x8B;
    code[i++] = 0xE0;

    // jmp [rip+0] + ret addr
    code[i++] = 0xFF;
    code[i++] = 0x25;
    constexpr DWORD zero = 0;
    memcpy(&code[i], &zero, 4);
    i += 4;
    const uintptr_t retAddr = g_HookAddr + 7;
    memcpy(&code[i], &retAddr, 8);
    i += 8;

    *reinterpret_cast<int32_t *>(code + jneOffsetPos) =
            static_cast<int32_t>(originalPos - (jnePos + 6));
    *reinterpret_cast<int32_t *>(code + je1OffsetPos) =
            static_cast<int32_t>(modifyPos - (je1Pos + 6));
    *reinterpret_cast<int32_t *>(code + je2OffsetPos) =
            static_cast<int32_t>(modifyPos - (je2Pos + 6));
    *reinterpret_cast<int32_t *>(code + jmpOffsetPos) =
            static_cast<int32_t>(originalPos - (jmpPos + 5));
    *reinterpret_cast<int32_t *>(code + jmp2OffsetPos) =
            static_cast<int32_t>(originalPos - (modifyPos + 9));

    g_Installed = RetainedDetourEnable(&g_Detour, g_HookAddr, g_Shellcode, 7) != FALSE;
}

static void UninstallLocked()
{
    if (!RetainedDetourDisable(&g_Detour)) return;
    g_Installed = false;
    // Stub and MinHook trampoline remain retained after entry restoration.
}

// ============================================================================
// CustomFireRate（自定义射速，线程版）
//
// 对应 CE 脚本逻辑：
//   AOB 扫 GetCLevel，CLevel = GetCLevel + 7 + (DWORD)[GetCLevel+3]；
//   动画状态指针链：CLevel → +0x700 → +0x0 → +0x4C0 → +0x8 → +0x48；
//   独立线程轮询：状态 == 5 / 11 / 16（射击中）时重置为 3，并 Sleep 自定义
//   间隔（delayRapidFire，默认 300ms）；否则 Sleep(50)。异常走 SEH 兜底。
// ============================================================================
namespace CustomFireRate
{
    volatile LONG g_fireDelayMs = 240; // 射击间隔（毫秒），菜单可调

    // GetCLevel：48 8b 0d ? ? ? ? 48 85 c9 0f 84 ? ? ? ? e8 ? ? ? ? 84 c0 0f 84 ? ? ? ? 80 bb
    static constexpr BYTE kGetCLevelPattern[] = {
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:qword_7FF611C4A6B8
        0x48, 0x85, 0xC9, // test rcx, rcx
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF6107CE660
        0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF60FFDF950
        0x84, 0xC0, // test al, al
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF6107CE660
        0x80, 0xBB, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp byte ptr [rbx+0C9h], 0
    };
    static constexpr char kGetCLevelMask[] =
            "***????" // mov rcx, cs:qword_7FF611C4A6B8
            "***" // test rcx, rcx
            "**????" // jz loc_7FF6107CE660
            "*????" // call sub_7FF60FFDF950
            "**" // test al, al
            "**????" // jz loc_7FF6107CE660
            "**?????"; // cmp byte ptr [rbx+0C9h], 0
    static_assert(sizeof(kGetCLevelPattern) == sizeof(kGetCLevelMask) - 1, "AOB/mask length mismatch");

    static uintptr_t g_CLevel = 0;
    static HANDLE g_thread = nullptr;
    static volatile LONG g_running = 0;

    // 解析 CLevel 绝对地址（仅首次成功，之后复用）。
    static uintptr_t ResolveCLevel()
    {
        if (g_CLevel)
            return g_CLevel;
        const uintptr_t getCLevel =
                Memory::FindUniquePattern(GAME_MODULE, kGetCLevelPattern, kGetCLevelMask);
        if (!getCLevel)
            return 0;
        const int32_t disp = *reinterpret_cast<const int32_t *>(getCLevel + 3);
        g_CLevel = getCLevel + 7 + disp;
        return g_CLevel;
    }

    static DWORD WINAPI FireRateThread(LPVOID)
    {
        while (InterlockedCompareExchange(&g_running, 0, 0))
        {
            uintptr_t rsi = 0;
            // 用 ReadProcessMemory 安全读指针链（非法地址返回 false，不会触发 AV）。
            // mov rsi, [CLevel]；再走 +0x700 → +0x0 → +0x4C0 → +0x8，最后 +0x48。
            if (!Memory::SafeReadPtr(g_CLevel, rsi))
            {
                Sleep(300);
                continue;
            }
            if (!Memory::SafeReadPtr(rsi + 0x700, rsi))
            {
                Sleep(300);
                continue;
            }
            if (!Memory::SafeReadPtr(rsi + 0x0, rsi))
            {
                Sleep(300);
                continue;
            }
            if (!Memory::SafeReadPtr(rsi + 0x4C0, rsi))
            {
                Sleep(300);
                continue;
            }
            if (!Memory::SafeReadPtr(rsi + 0x8, rsi))
            {
                Sleep(300);
                continue;
            }
            rsi += 0x48;
            uint8_t state = 0;
            if (!Memory::SafeReadByte(rsi, state))
            {
                Sleep(300);
                continue;
            }
            if (state == 5 || state == 11 || state == 16)
            {
                if (!Memory::WriteByte(rsi, 3))continue; // Do not publish an applied update on failure.
                Sleep(ConfigValidation::FireDelay(InterlockedCompareExchange(&g_fireDelayMs, 0, 0)));
            } else
            {
                Sleep(50);
            }
        }
        return 0;
    }

    void Install()
    {
        if (g_running || g_thread)
            return;
        if (!ResolveCLevel())
            return;
        InterlockedExchange(&g_running, 1);
        g_thread = CreateThread(nullptr, 0, FireRateThread, nullptr, 0, nullptr);
        if (!g_thread)
            InterlockedExchange(&g_running, 0);
    }

    bool StopAndJoin()
    {
        if (!g_running && !g_thread)
            return true;
        InterlockedExchange(&g_running, 0);
        if (g_thread)
        {
            const DWORD wait = WaitForSingleObject(g_thread, 2000);
            if (wait != WAIT_OBJECT_0)
            {
                const DWORD error = wait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
                SetLastError(error);
                return false;
            }
            CloseHandle(g_thread);
            g_thread = nullptr;
        }
        return true;
    }

    void Uninstall()
    {
        (void) StopAndJoin();
    }
} // namespace CustomFireRate

void RapidFire::Install()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    InstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}

void RapidFire::Uninstall()
{
    AcquireSRWLockExclusive(&g_DetourLifecycleLock);
    UninstallLocked();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_DetourLifecycleLock);
    SetLastError(error);
}
