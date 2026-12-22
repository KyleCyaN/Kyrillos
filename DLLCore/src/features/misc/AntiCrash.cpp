#include "AntiCrash.h"

#include <Windows.h>

#include "../../utils/DllLogger.h"
#include "features/common/EntryPatch.h"
#include "features.h"
#include "memory.h"

namespace
{
    // ============================================================================
    // 1. 爆炸物 / 投射物同步 case 防护
    // ============================================================================
    // case 0x2A / 0x2B：跳过分配、构造与分发，直接转到 switch 出口。
    // 40 字节入口结构：mov ecx / alloc / setup / dispatch / jmp exit。
    // 出口由末尾 jmp rel32 动态计算；不依赖容易重复的 epilogue 特征。

    static constexpr int kMaxCases = 2;
    static SRWLOCK g_LifecycleLock = SRWLOCK_INIT;

    struct LifecycleLock
    {
        LifecycleLock()
        {
            AcquireSRWLockExclusive(&g_LifecycleLock);
        }

        ~LifecycleLock()
        {
            ReleaseSRWLockExclusive(&g_LifecycleLock);
        }
    };

    // AOB 中的通配占位值不是原始指令；先按 mask 比对，再捕获实际字节。
    // Capture 的二次读取仍会检查并发改写，不把 0x00 通配占位当成精确预像。
    static bool CaptureMatchedEntry(FeaturePatch::Entry &entry, uintptr_t address,
                                    SIZE_T patchLength, const BYTE *pattern,
                                    const char *mask)
    {
        BYTE observed[16] = {};
        if (!pattern || !mask || !patchLength || patchLength > sizeof(observed) ||
            strlen(mask) < patchLength)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return false;
        }
        if (!DetourRead(address, observed, patchLength))
            return false;
        for (SIZE_T i = 0; i < patchLength; ++i)
        {
            if ((mask[i] != '*' && mask[i] != '?') ||
                (mask[i] == '*' && observed[i] != pattern[i]))
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
        }
        return entry.Capture(address, patchLength, observed);
    }

    static FeaturePatch::Entry g_CaseEntries[kMaxCases];
    static FeaturePatch::Entry g_NullEntry, g_OverheatEntry;
    static constexpr int kPatternLen = 40;
    // hook 实际覆盖的字节数：JMP(5) + NOP(5)，即 case 入口的 `mov ecx` + `call`
    // 前段。
    static constexpr int kPatchLen = 10;
    // 每个 case 末尾 `jmp rel32` 的 rel32 字段相对 case 入口的偏移。
    // case 入口结构 (mov ecx,case_id 起)：
    //   mov ecx,XX(5) / call(5) / mov rbx,rax(3) / mov rdx,r14(3) /
    //   mov rcx,rax(3) / call(5) / mov rdx,rbx(3) / mov rcx,rsi(3) /
    //   call(5) / jmp rel32(5)
    // 其中 jmp 在 +35，rel32 在 +36。
    static constexpr int kJumpRel32Offset = 36;

    // case 入口扩展特征：从 `mov ecx,case_id` 一直覆盖到末尾的 `jmp rel32`，
    // 用完整 40 字节唯一匹配，case_id 精确、所有 rel32 通配。
// clang-format off
static constexpr BYTE kPatterns[kMaxCases][kPatternLen] = {
  {
    0xB9, 0x2A, 0x00, 0x00, 0x00, // mov ecx, 2Ah ; '*'; jumptable 00007FF61073CE6A case 42
    0xE8, 0x00, 0x00, 0x00, 0x00, // call NetMessages_GetAndResetPrototype
    0x48, 0x8B, 0xD8, // mov rbx, rax
    0x49, 0x8B, 0xD6, // mov rdx, r14
    0x48, 0x8B, 0xC8, // mov rcx, rax
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF61019A700
    0x48, 0x8B, 0xD3, // mov rdx, rbx
    0x48, 0x8B, 0xCE, // mov rcx, rsi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call Multiplayer_HandleLaunchBullet
    0xE9, 0x00, 0x00, 0x00, 0x00, // jmp loc_7FF610742386
  },
  {
    0xB9, 0x2B, 0x00, 0x00, 0x00, // mov ecx, 2Bh ; '+'; jumptable 00007FF61073CE6A case 43
    0xE8, 0x00, 0x00, 0x00, 0x00, // call NetMessages_GetAndResetPrototype
    0x48, 0x8B, 0xD8, // mov rbx, rax
    0x49, 0x8B, 0xD6, // mov rdx, r14
    0x48, 0x8B, 0xC8, // mov rcx, rax
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF61019AD30
    0x48, 0x8B, 0xD3, // mov rdx, rbx
    0x48, 0x8B, 0xCE, // mov rcx, rsi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call Multiplayer_HandleLaunchBulletOptimized
    0xE9, 0x00, 0x00, 0x00, 0x00, // jmp loc_7FF610742386
  }
};
    // clang-format on
    static constexpr char kMask[] =
            "*****" // mov ecx, 2Ah ; '*'; jumptable 00007FF61073CE6A case 42
            "*????" // call NetMessages_GetAndResetPrototype
            "***" // mov rbx, rax
            "***" // mov rdx, r14
            "***" // mov rcx, rax
            "*????" // call sub_7FF61019A700
            "***" // mov rdx, rbx
            "***" // mov rcx, rsi
            "*????" // call Multiplayer_HandleLaunchBullet
            "*????"; // jmp loc_7FF610742386
    static_assert(sizeof(kPatterns[0]) == sizeof(kMask) - 1,
                  "AOB/mask length mismatch");
    static_assert(sizeof(kPatterns[1]) == sizeof(kMask) - 1,
                  "AOB/mask length mismatch");

    // 仅表示主 case 分组的安装状态；独立守卫各自维护状态。
    static bool g_Installed = false;
    static int g_NumHooked = 0;
    static LPVOID g_Shellcode = nullptr;

    // ============================================================================
    // 2. NULL+0x270 被调函数守卫
    // ============================================================================
    // 当前崩溃点：sub_1402DBF20+0x1D（RVA 0x2DBF3D）。
    // owner 或 component 为空时，只跳过虚调用，继续原生引用释放（RVA 0x2DBF4E）。
    // 不直接 RET，不跳过栈恢复与安全 cookie 检查；所有调用者共用此守卫。

    static constexpr int kNullGuardPatternLen = 33;
    // 覆盖一条完整的 MOV RCX,[RCX+270h]。
    static constexpr SIZE_T kNullGuardPatchLen = 7;
    static constexpr SIZE_T kNullGuardCleanupOffset = 17;
    static constexpr SIZE_T kNullGuardStubLen = 32;
// clang-format off
static constexpr BYTE kNullGuardPattern[kNullGuardPatternLen] = {
    0x48, 0x8B, 0x89, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rcx+270h]
    0x48, 0x8B, 0x01, // mov rax, [rcx]
    0xFF, 0x90, 0x00, 0x00, 0x00, 0x00, // call qword ptr [rax+0C8h]
    0x90, // nop
    0x48, 0x8B, 0x13, // mov rdx, [rbx]
    0x48, 0x85, 0xD2, // test rdx, rdx
    0x74, 0x00, // jz short loc_7FF61022BF8B
    0x48, 0x8B, 0x42, 0x00, // mov rax, [rdx+28h]
    0x48, 0x63, 0x58, 0x00, // movsxd rbx, dword ptr [rax+4]
};
    // clang-format on
    static constexpr char kNullGuardMask[] =
            "***????" // mov rcx, [rcx+270h]
            "***" // mov rax, [rcx]
            "**????" // call qword ptr [rax+0C8h]
            "*" // nop
            "***" // mov rdx, [rbx]
            "***" // test rdx, rdx
            "*?" // jz short loc_7FF61022BF8B
            "***?" // mov rax, [rdx+28h]
            "***?"; // movsxd rbx, dword ptr [rax+4]
    static_assert(sizeof(kNullGuardPattern) == sizeof(kNullGuardMask) - 1,
                  "AOB/mask length mismatch");

    static bool g_NullGuardInstalled = false;
    static LPVOID g_NullGuardShellcode = nullptr;

    static bool BuildNullGuardStub(BYTE *code, uintptr_t stub, uintptr_t hook)
    {
        if (!code || stub > UINTPTR_MAX - kNullGuardStubLen ||
            hook > UINTPTR_MAX - kNullGuardCleanupOffset)
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
  // clang-format off
  const BYTE bytes[kNullGuardStubLen] = {
      0x9C,                                                     // pushfq: preserve flags across both guards
      0x48, 0x85, 0xC9,                                         // test rcx, rcx (owner)
      0x74, 0x12,                                               // jz +18 -> null path at +24
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,                 // replay original 7-byte MOV
      0x48, 0x85, 0xC9,                                         // test rcx, rcx (component)
      0x74, 0x06,                                               // jz +6 -> null path at +24
      0x9D,                                                     // popfq
      0xE9, 0x00, 0x00, 0x00, 0x00,                             // +19: jmp hook+7 (native virtual call)
      0x31, 0xC0,                                               // +24: xor eax, eax (defined no-callback result)
      0x9D,                                                     // popfq
      0xE9, 0x00, 0x00, 0x00, 0x00,                             // +27: jmp hook+17 (native reference release)
  };
        // clang-format on
        int32_t back = 0, cleanup = 0;
        if (!FeaturePatch::Relative32(stub + 19, 5, hook + kNullGuardPatchLen,
                                      back) ||
            !FeaturePatch::Relative32(stub + 27, 5, hook + kNullGuardCleanupOffset,
                                      cleanup))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        memcpy(code, bytes, sizeof(bytes));
        memcpy(code + 6, g_NullEntry.original, kNullGuardPatchLen);
        memcpy(code + 20, &back, sizeof(back));
        memcpy(code + 28, &cleanup, sizeof(cleanup));
        return true;
    }

    static void InstallNullGuard()
    {
        if (g_NullGuardInstalled)
            return;
        if (!g_NullEntry.captured)
        {
            if (!Memory::GetModuleBase(GAME_MODULE))
                return;
            const uintptr_t hook = Memory::FindUniquePattern(
                GAME_MODULE, kNullGuardPattern, kNullGuardMask);
            if (!hook || !CaptureMatchedEntry(g_NullEntry, hook, kNullGuardPatchLen,
                                              kNullGuardPattern, kNullGuardMask))
                return;
        }
        if (!g_NullGuardShellcode)
        {
            void *const allocation = Memory::AllocateNear(g_NullEntry.address);
            if (!allocation)
                return;
            BYTE code[kNullGuardStubLen] = {};
            bool ready = BuildNullGuardStub(
                code, reinterpret_cast<uintptr_t>(allocation), g_NullEntry.address);
            if (ready)
            {
                memcpy(allocation, code, sizeof(code));
                ready = FlushInstructionCache(GetCurrentProcess(), allocation,
                                              sizeof(code)) != FALSE;
            }
            if (ready)
            {
                DWORD oldProtection = 0;
                ready = VirtualProtect(allocation, 0x1000, PAGE_EXECUTE_READ,
                                       &oldProtection) != FALSE;
            }
            if (!ready)
            {
                const DWORD error = GetLastError();
                // 尚未发布：通过预留区感知接口释放。
                Memory::FreeNear(allocation);
                SetLastError(error);
                return;
            }
            // 构建、缓存刷新及 RX 保护就绪后发布；此后保持只读并保留。
            g_NullGuardShellcode = allocation;
        }
        BYTE jump[5] = {0xE9};
        int32_t relative = 0;
        if (!FeaturePatch::Relative32(
            g_NullEntry.address, 5,
            reinterpret_cast<uintptr_t>(g_NullGuardShellcode), relative))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return;
        }
        memcpy(jump + 1, &relative, sizeof(relative));
        if (FlushInstructionCache(GetCurrentProcess(), g_NullGuardShellcode,
                                  kNullGuardStubLen))
            g_NullGuardInstalled = g_NullEntry.ApplyDetour(jump);
        if (g_NullGuardInstalled)
            DllLogger::LogAddr("ANTICRASH", "null270 callee guard installed at ",
                               g_NullEntry.address,
                               "; native reference cleanup preserved");
    }

    static bool UninstallNullGuard()
    {
        if (!g_NullEntry.Restore())
            return false;
        g_NullGuardInstalled = false;
        return true; // Published code stays retained, including callbacks in flight.
    }

    // ============================================================================
    // 3. 武器过热特效资源守卫
    // ============================================================================
    // 当前崩溃点：CWeaponOverheat::Update 内的 mov rax,[rcx]（RVA 0x2046AB）。
    // 资源对象为空时，直接转到原生循环下一槽位（RVA 0x20470E）。
    // 提前检查空对象，保留有效对象的原始处理路径。

    static constexpr int kOverheatGuardPatternLen = 0x35;
    // hook 点 = AOB 起点（mov rcx,[rsp+disp8]），覆盖到 jz loc_14020470E 为止。
    // 所有 disp8/disp32/imm32/rel8 均用 ? 通配，0x00 占位。
// clang-format off
static constexpr BYTE kOverheatGuardPattern[kOverheatGuardPatternLen] = {
    0x48, 0x8B, 0x4C, 0x24, 0x00, // mov rcx, [rsp+130h+var_B8]
    0x48, 0x8B, 0x01, // mov rax, [rcx]
    0x49, 0x8B, 0x14, 0x16, // mov rdx, [r14+rdx]
    0x48, 0x81, 0xC2, 0x00, 0x00, 0x00, 0x00, // add rdx, 0B8h
    0xFF, 0x90, 0x00, 0x00, 0x00, 0x00, // call qword ptr [rax+0C8h]
    0x48, 0x8B, 0x07, // mov rax, [rdi]
    0x49, 0x8B, 0x0C, 0x06, // mov rcx, [r14+rax]
    0x48, 0x8B, 0x43, 0x00, // mov rax, [rbx+8]
    0x48, 0x89, 0x81, 0x00, 0x00, 0x00, 0x00, // mov [rcx+370h], rax
    0x48, 0x8B, 0x44, 0x24, 0x00, // mov rax, [rsp+130h+var_B8]
    0x48, 0x85, 0xC0, // test rax, rax
    0x74, 0x00, // jz short loc_7FF61015470E
};
    // clang-format on
    static constexpr char kOverheatGuardMask[] =
            "****?" // mov rcx, [rsp+130h+var_B8]
            "***" // mov rax, [rcx]
            "****" // mov rdx, [r14+rdx]
            "***????" // add rdx, 0B8h
            "**????" // call qword ptr [rax+0C8h]
            "***" // mov rax, [rdi]
            "****" // mov rcx, [r14+rax]
            "***?" // mov rax, [rbx+8]
            "***????" // mov [rcx+370h], rax
            "****?" // mov rax, [rsp+130h+var_B8]
            "***" // test rax, rax
            "*?"; // jz short loc_7FF61015470E
    static_assert(sizeof(kOverheatGuardPattern) == sizeof(kOverheatGuardMask) - 1,
                  "AOB/mask length mismatch");

    static bool g_OverheatGuardInstalled = false;
    static uintptr_t g_OverheatGuardHookAddr = 0;
    static uintptr_t g_OverheatGuardContinueAddr = 0; // loc_14020470E (循环继续)
    static BYTE g_OverheatGuardOrigBytes[5] = {}; // mov rcx,[rsp+disp8] 原始 5 字节
    static LPVOID g_OverheatGuardShellcode = nullptr;

    static void InstallOverheatGuard()
    {
        if (g_OverheatGuardInstalled)
            return;
        if (g_OverheatEntry.captured && g_OverheatGuardShellcode)
        {
            BYTE jump[5] = {0xE9};
            int32_t rel = 0;
            if (FeaturePatch::Relative32(
                g_OverheatEntry.address, 5,
                reinterpret_cast<uintptr_t>(g_OverheatGuardShellcode), rel))
            {
                memcpy(jump + 1, &rel, 4);
                if (FlushInstructionCache(GetCurrentProcess(), g_OverheatGuardShellcode,
                                          64))
                    g_OverheatGuardInstalled = g_OverheatEntry.ApplyDetour(jump);
            }
            return; // Never rewrite a previously published stub on a retry.
        }

        if (!Memory::GetModuleBase(GAME_MODULE))
            return;

        const uintptr_t hookAddr = Memory::FindUniquePattern(
            GAME_MODULE, kOverheatGuardPattern, kOverheatGuardMask);
        if (!hookAddr)
            return;

        // 循环继续目标 loc_14020470E = pattern 末尾 jz 的目标。
        // jz 位于 pattern 起点 + (len-2)，其 rel8 在 + (len-1)。
        constexpr int kJzOffset = kOverheatGuardPatternLen - 2;
        const int8_t rel8 =
                *reinterpret_cast<const int8_t *>(hookAddr + kJzOffset + 1);
        const uintptr_t continueAddr = hookAddr + kJzOffset + 2 + rel8;

        g_OverheatGuardShellcode = Memory::AllocateNear(hookAddr);
        if (!g_OverheatGuardShellcode)
            return;

        // 读取 hook 点原始 5 字节（mov rcx,[rsp+disp8]），供 shellcode 动态重放，
        // 避免硬编码 disp8。
        memcpy(g_OverheatGuardOrigBytes, reinterpret_cast<LPVOID>(hookAddr), 5);

        // Shellcode：
        //   <mov rcx,[rsp+disp8]>    ; 5 字节，从 hook 点动态拷贝
        //   test rcx, rcx            ; 48 85 C9
        //   jz  skip                 ; 74 05
        //   jmp back                 ; E9 rel32 -> hook+5 (mov rax,[rcx])
        // skip:
        //   jmp continue             ; E9 rel32 -> loc_14020470E
        auto code = static_cast<BYTE *>(g_OverheatGuardShellcode);
        size_t i = 0;

        memcpy(&code[i], g_OverheatGuardOrigBytes, 5);
        i += 5;

        // test rcx, rcx
        code[i++] = 0x48;
        code[i++] = 0x85;
        code[i++] = 0xC9;

        // jz skip (+5)
        code[i++] = 0x74;
        code[i++] = 0x05;

        // jmp back -> hook + 5
        code[i++] = 0xE9;
        const uintptr_t backAddr = hookAddr + 5;
        const auto backRel = static_cast<int32_t>(
            backAddr - (reinterpret_cast<uintptr_t>(code) + i + 4));
        memcpy(&code[i], &backRel, 4);
        i += 4;

        // skip: jmp continue -> loc_14020470E
        code[i++] = 0xE9;
        const auto contRel = static_cast<int32_t>(
            continueAddr - (reinterpret_cast<uintptr_t>(code) + i + 4));
        memcpy(&code[i], &contRel, 4);
        i += 4;

        BYTE jump[5] = {0xE9};
        int32_t rel = 0;
        if (FeaturePatch::Relative32(
            hookAddr, 5, reinterpret_cast<uintptr_t>(g_OverheatGuardShellcode),
            rel))
        {
            memcpy(jump + 1, &rel, 4);
            if (g_OverheatEntry.Capture(hookAddr, 5) &&
                FlushInstructionCache(GetCurrentProcess(), g_OverheatGuardShellcode,
                                      64))
            {
                g_OverheatGuardHookAddr = hookAddr;
                g_OverheatGuardContinueAddr = continueAddr;
                g_OverheatGuardInstalled = g_OverheatEntry.ApplyDetour(jump);
            }
        }
    }

    static bool UninstallOverheatGuard()
    {
        if (!g_OverheatEntry.Restore())
            return false;
        g_OverheatGuardInstalled = false;
        return true;
    }

    // ============================================================================
    // 4. 原生对象解析器的低地址 this 守卫
    // ============================================================================
    // crash-reports.log：mov rax,[rcx+10h]，RCX=798h，实际读取地址为 7A8h。
    // 在函数序言之前拦截低64KiB的无效对象，返回原生已支持的空对象结果。
    // 有效对象不调用辅助函数，重放原始首条指令后继续原生序言；不吞掉其他异常。

    static constexpr uint32_t kMinimumObjectAddress = 0x10000;
    static constexpr SIZE_T kLowAddressGuardPatchLen = 5;
    static constexpr SIZE_T kLowAddressGuardStubLen = 50;

    // 保存寄存器的栈位移、栈帧大小及分支位移通配；字段+10h/+8保持精确。
// clang-format off
static constexpr BYTE kLowAddressGuardPattern[] = {
    0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_0], rbx
    0x48, 0x89, 0x6C, 0x24, 0x00, // mov [rsp+arg_8], rbp
    0x48, 0x89, 0x74, 0x24, 0x00, // mov [rsp+arg_10], rsi
    0x57,                         // push rdi
    0x48, 0x83, 0xEC, 0x00,       // sub rsp, frame_size
    0x48, 0x8B, 0x41, 0x10,       // mov rax, [rcx+10h] (fault)
    0x33, 0xF6,                   // xor esi, esi
    0x48, 0x8B, 0xD9,             // mov rbx, rcx
    0x48, 0x8B, 0xF8,             // mov rdi, rax
    0xBD, 0xFF, 0xFF, 0x00, 0x00, // mov ebp, 0FFFFh
    0x48, 0x85, 0xC0,             // test rax, rax
    0x74, 0x00,                   // jz native_empty
    0x48, 0x8B, 0x49, 0x08,       // mov rcx, [rcx+8]
    0x48, 0x85, 0xC9,             // test rcx, rcx
    0x74, 0x00,                   // jz native_empty
    0x40, 0x38, 0x71, 0x02,       // cmp [rcx+2], sil
    0x74, 0x00,                   // jz native_release
};
    // clang-format on
    static constexpr char kLowAddressGuardMask[] = "****?" // mov [rsp+arg_0], rbx
            "****?" // mov [rsp+arg_8], rbp
            "****?" // mov [rsp+arg_10], rsi
            "*" // push rdi
            "***?" // sub rsp, frame_size
            "****" // mov rax, [rcx+10h]
            "**" // xor esi, esi
            "***" // mov rbx, rcx
            "***" // mov rdi, rax
            "*****" // mov ebp, 0FFFFh
            "***" // test rax, rax
            "*?" // jz native_empty
            "****" // mov rcx, [rcx+8]
            "***" // test rcx, rcx
            "*?" // jz native_empty
            "****" // cmp [rcx+2], sil
            "*?"; // jz native_release
    static_assert(sizeof(kLowAddressGuardPattern) ==
                  sizeof(kLowAddressGuardMask) - 1,
                  "low-address guard AOB/mask length mismatch");

    static FeaturePatch::Entry g_LowAddressEntry;
    static bool g_LowAddressGuardInstalled = false;
    static LPVOID g_LowAddressGuardShellcode = nullptr;
    static volatile LONG g_LowAddressGuardReported = 0;

    static void __fastcall ReportLowAddressObject(uintptr_t object,
                                                  uintptr_t caller)
    {
        const DWORD incomingError = GetLastError();
        if (InterlockedCompareExchange(&g_LowAddressGuardReported, 1, 0) == 0)
        {
            // 只在首次命中时记录 this 和原生调用者；正常解析路径没有日志开销。
            DllLogger::LogAddr("ANTICRASH", "low-address object blocked: this=", object,
                               "; native resolver returns null");
            DllLogger::LogAddr("ANTICRASH", "low-address resolver caller=", caller, "");
        }
        SetLastError(incomingError);
    }

    static bool BuildLowAddressGuardStub(BYTE *code, uintptr_t stub,
                                         uintptr_t hook)
    {
        if (!code || !g_LowAddressEntry.captured ||
            g_LowAddressEntry.length != kLowAddressGuardPatchLen ||
            stub > UINTPTR_MAX - kLowAddressGuardStubLen ||
            hook > UINTPTR_MAX - kLowAddressGuardPatchLen)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return false;
        }

  // clang-format off
  const BYTE bytes[kLowAddressGuardStubLen] = {
      0x9C,                                           // +0: pushfq
      0x48, 0x81, 0xF9, 0x00, 0x00, 0x00, 0x00,       // +1: cmp rcx,minimum
      0x72, 0x0B,                                     // +8: jb invalid (+21)
      0x9D,                                           // +10: popfq
      0x00, 0x00, 0x00, 0x00, 0x00,                   // +11: replay native MOV
      0xE9, 0x00, 0x00, 0x00, 0x00,                   // +16: jmp hook+5
      0x48, 0x8B, 0x54, 0x24, 0x08,                   // +21: mov rdx,[rsp+8] (caller)
      0x48, 0x83, 0xEC, 0x20,                         // +26: callback shadow space
      0x48, 0xB8, 0x00, 0x00, 0x00, 0x00,             // +30: mov rax,callback
      0x00, 0x00, 0x00, 0x00,
      0xFF, 0xD0,                                     // +40: call rax
      0x48, 0x83, 0xC4, 0x20,                         // +42: restore shadow space
      0x31, 0xC0,                                     // +46: xor eax,eax (empty object)
      0x9D,                                           // +48: popfq
      0xC3,                                           // +49: ret before native prologue
  };
        // clang-format on
        int32_t back = 0;
        if (!FeaturePatch::Relative32(stub + 16, 5, hook + kLowAddressGuardPatchLen,
                                      back))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }

        // 入口RSP为8(mod16)，pushfq后为0(mod16)。异常输入分支再预留32字节
        // shadow space，调用C++诊断函数时仍保持16字节对齐，且不改非易失寄存器。
        const uintptr_t callback =
                reinterpret_cast<uintptr_t>(&ReportLowAddressObject);
        memcpy(code, bytes, sizeof(bytes));
        memcpy(code + 4, &kMinimumObjectAddress, sizeof(kMinimumObjectAddress));
        memcpy(code + 11, g_LowAddressEntry.original, kLowAddressGuardPatchLen);
        memcpy(code + 17, &back, sizeof(back));
        memcpy(code + 32, &callback, sizeof(callback));
        return true;
    }

    static void InstallLowAddressGuard()
    {
        if (g_LowAddressGuardInstalled)
            return;
        if (!g_LowAddressEntry.captured)
        {
            if (!Memory::GetModuleBase(GAME_MODULE))
                return;
            const uintptr_t hook = Memory::FindUniquePattern(
                GAME_MODULE, kLowAddressGuardPattern, kLowAddressGuardMask);
            if (!hook ||
                !CaptureMatchedEntry(g_LowAddressEntry, hook, kLowAddressGuardPatchLen,
                                     kLowAddressGuardPattern, kLowAddressGuardMask))
                return;
        }

        if (!g_LowAddressGuardShellcode)
        {
            void *const allocation = Memory::AllocateNear(g_LowAddressEntry.address);
            if (!allocation)
                return;
            BYTE code[kLowAddressGuardStubLen] = {};
            bool ready =
                    BuildLowAddressGuardStub(code, reinterpret_cast<uintptr_t>(allocation),
                                             g_LowAddressEntry.address);
            DWORD previousProtection = 0;
            if (ready)
                ready = VirtualProtect(allocation, 0x1000, PAGE_READWRITE,
                                       &previousProtection) != FALSE;
            if (ready)
            {
                memcpy(allocation, code, sizeof(code));
                ready = VirtualProtect(allocation, 0x1000, PAGE_EXECUTE_READ,
                                       &previousProtection) != FALSE;
            }
            if (ready)
                ready = FlushInstructionCache(GetCurrentProcess(), allocation,
                                              sizeof(code)) != FALSE;
            if (!ready)
            {
                const DWORD error = GetLastError();
                Memory::FreeNear(allocation);
                SetLastError(error);
                return;
            }
            // 完整构建、RX保护和缓存刷新后才发布；禁用后继续保留在途代码。
            g_LowAddressGuardShellcode = allocation;
        }

        BYTE jump[kLowAddressGuardPatchLen] = {0xE9};
        int32_t relative = 0;
        if (!FeaturePatch::Relative32(
            g_LowAddressEntry.address, 5,
            reinterpret_cast<uintptr_t>(g_LowAddressGuardShellcode), relative))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return;
        }
        memcpy(jump + 1, &relative, sizeof(relative));
        if (FlushInstructionCache(GetCurrentProcess(), g_LowAddressGuardShellcode,
                                  kLowAddressGuardStubLen))
            g_LowAddressGuardInstalled = g_LowAddressEntry.ApplyDetour(jump);
        if (g_LowAddressGuardInstalled)
            DllLogger::LogAddr("ANTICRASH", "low-address resolver guard installed at ",
                               g_LowAddressEntry.address, "; native null-result path");
    }

    static bool UninstallLowAddressGuard()
    {
        if (!g_LowAddressEntry.Restore())
            return false;
        g_LowAddressGuardInstalled = false;
        return true;
    }
    // The 2026-10-24 logs contain two independent teardown faults. These guards
    // validate native call structure, not arbitrary access violations or lifetime.
    // Valid objects always execute the original code and its reference cleanup.
    static FeaturePatch::Entry g_MetadataReleaseEntry, g_HudRewardEntry;
    static void *g_MetadataReleaseStub = nullptr, *g_HudRewardStub = nullptr;
    static bool g_MetadataReleaseInstalled = false, g_HudRewardInstalled = false;

    // The OS may still dispatch an admitted exception after entry restoration.
    // Both the leaf handler and its counter therefore live until process exit;
    // neither contains a callback or data pointer into this DLL.
    static PVOID g_MetadataReadHandler = nullptr;
    static volatile LONG64 *g_MetadataReadRecoveries = nullptr;
    static LONG64 g_MetadataReadsReported = 0;

    static void ReportMetadataReadRecoveries()
    {
        if (!g_MetadataReadRecoveries) return;
        const LONG64 count = InterlockedCompareExchange64(g_MetadataReadRecoveries, 0, 0);
        if (count != g_MetadataReadsReported)
        {
            g_MetadataReadsReported = count;
            DllLogger::LogAddr("ANTICRASH", "unreadable metadata recoveries=",
                               static_cast<uintptr_t>(count), "; exact stub read only");
        }
    }

    // Windows x64 VEH ABI. This leaf accepts ONLY a continuable read AV at
    // stub+12 (mov rax,[rcx]), with ExceptionAddress == RIP and a fault byte
    // inside that exact eight-byte read. No stack/register repair is needed:
    // the fault precedes the stub's PUSH and the native Release call.
    // Resumption is site+19, never a whole-destructor RET. Native Release
    // faults, writes, executes, other sites and noncontinuable records pass on.
    // This contains the observed stale receiver; it does not establish liveness.
    static bool BuildMetadataReadHandler(BYTE *code, uintptr_t stub, uintptr_t cleanup)
    {
        static_assert(FIELD_OFFSET(EXCEPTION_POINTERS, ContextRecord) == 8 &&
                      FIELD_OFFSET(EXCEPTION_RECORD, ExceptionAddress) == 0x10 &&
                      FIELD_OFFSET(EXCEPTION_RECORD, NumberParameters) == 0x18 &&
                      FIELD_OFFSET(EXCEPTION_RECORD, ExceptionInformation) == 0x20 &&
                      FIELD_OFFSET(CONTEXT, Rcx) == 0x80 &&
                      FIELD_OFFSET(CONTEXT, Rip) == 0xF8, "Windows x64 VEH layout");
        if (!g_MetadataReadRecoveries)
            g_MetadataReadRecoveries = static_cast<volatile LONG64 *>(
                HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(LONG64)));
        if (!g_MetadataReadRecoveries) return false;
        const BYTE handler[] = {
            0x48, 0x8B, 0x11, 0x4C, 0x8B, 0x41, 0x08, 0x81,
            0x3A, 0x05, 0x00, 0x00, 0xC0, 0x75, 0x59, 0x83,
            0x7A, 0x04, 0x00, 0x75, 0x53, 0x83, 0x7A, 0x18,
            0x02, 0x72, 0x4D, 0x48, 0x83, 0x7A, 0x20, 0x00,
            0x75, 0x46, 0x49, 0x8B, 0x80, 0xF8, 0x00, 0x00,
            0x00, 0x48, 0x3B, 0x05, 0x40, 0x00, 0x00, 0x00,
            0x75, 0x36, 0x48, 0x39, 0x42, 0x10, 0x75, 0x30,
            0x48, 0x8B, 0x42, 0x28, 0x49, 0x2B, 0x80, 0x80,
            0x00, 0x00, 0x00, 0x48, 0x83, 0xF8, 0x07, 0x77,
            0x1F, 0x48, 0x8B, 0x05, 0x30, 0x00, 0x00, 0x00,
            0xF0, 0x48, 0xFF, 0x00, 0x48, 0x8B, 0x05, 0x1D,
            0x00, 0x00, 0x00, 0x49, 0x89, 0x80, 0xF8, 0x00,
            0x00, 0x00, 0xB8, 0xFF, 0xFF, 0xFF, 0xFF, 0xC3,
            0x31, 0xC0, 0xC3, 0x90, 0x90, 0x90, 0x90, 0x90,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
        };
        static_assert(sizeof(handler) == 136, "Metadata read handler layout");
        constexpr SIZE_T offset = 128;
        memcpy(code + offset, handler, sizeof(handler));
        const uintptr_t fault = stub + 12;
        const uintptr_t counter = reinterpret_cast<uintptr_t>(g_MetadataReadRecoveries);
        memcpy(code + offset + 112, &fault, sizeof(fault));
        memcpy(code + offset + 120, &cleanup, sizeof(cleanup));
        memcpy(code + offset + 128, &counter, sizeof(counter));
        return true;
    }

    // SceneNode::~SceneNode: node+168h is refcounted IUserData. TGameData's
    // virtual+10h only decrements its counter at +14h. Both zero and the observed
    // FFFFFFFF000000FF table are invalid. Keep all later node,
    // child, animator and render-interface destruction on the native path.
    static constexpr BYTE kMetadataReleasePattern[] = {
        0x48, 0x8B, 0x8F, 0x68, 0x01, 0x00, 0x00,
        0x48, 0x85, 0xC9, 0x74, 0x07, 0x48, 0x8B, 0x01,
        0xFF, 0x50, 0x10, 0x90,
        0x48, 0x8B, 0x9F, 0x58, 0x01, 0x00, 0x00,
        0x48, 0x85, 0xDB, 0x74, 0x1E,
        0xF0, 0x0F, 0xC1, 0x6B, 0x08
    };
    static constexpr char kMetadataReleaseMask[] =
        "*******" "***" "**" "***" "***" "*" "*******" "***" "**" "*****";
    static_assert(sizeof(kMetadataReleasePattern) == sizeof(kMetadataReleaseMask) - 1,
                  "Metadata release AOB/mask mismatch");

    // Hud::ShowSpecialRewardMessage, verified from the sole native wrapper and
    // the showSpecialRewardMessage string. HUD destruction clears the global.
    // Reject NULL before constructing arguments or evaluating this+798h; the
    // existing generic resolver guard is too late to protect this+1A4h.
    static constexpr BYTE kHudRewardPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x20, 0x55, 0x56, 0x57,
        0x48, 0x81, 0xEC, 0xD0, 0x00, 0x00, 0x00,
        0x48, 0x8B, 0x05, 0, 0, 0, 0,
        0x48, 0x33, 0xC4,
        0x48, 0x89, 0x84, 0x24, 0xC0, 0x00, 0x00, 0x00,
        0x49, 0x8B, 0xF8, 0x8B, 0xDA, 0x48, 0x8B, 0xF1
    };
    static constexpr char kHudRewardMask[] =
        "********" "*******" "***????" "***" "********" "********";
    static_assert(sizeof(kHudRewardPattern) == sizeof(kHudRewardMask) - 1,
                  "HUD reward AOB/mask mismatch");


    struct TeardownImageRanges
    {
        uintptr_t dataBegin{}, dataLastTable{}, codeBegin{}, codeEnd{};
    };

    static bool ReadTeardownImageRanges(TeardownImageRanges &out)
    {
        const uintptr_t base = Memory::GetModuleBase(GAME_MODULE);
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS64 nt{};
        if (!base || !DetourRead(base, &dos, sizeof(dos)) ||
            dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
            static_cast<uint32_t>(dos.e_lfanew) > 0x100000u ||
            static_cast<uintptr_t>(dos.e_lfanew) > UINTPTR_MAX - base ||
            !DetourRead(base + dos.e_lfanew, &nt, sizeof(nt)) ||
            nt.Signature != IMAGE_NT_SIGNATURE ||
            nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            nt.FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64) ||
            !nt.FileHeader.NumberOfSections || nt.FileHeader.NumberOfSections > 96 ||
            nt.OptionalHeader.SizeOfImage > UINTPTR_MAX - base)
        {
            SetLastError(ERROR_BAD_EXE_FORMAT);
            return false;
        }
        const SIZE_T imageSize = nt.OptionalHeader.SizeOfImage;
        const SIZE_T sectionOffset = static_cast<SIZE_T>(dos.e_lfanew) +
            FIELD_OFFSET(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
        const SIZE_T sectionBytes = nt.FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER);
        if (sectionOffset > imageSize || sectionBytes > imageSize - sectionOffset)
        {
            SetLastError(ERROR_BAD_EXE_FORMAT);
            return false;
        }
        IMAGE_SECTION_HEADER sections[96]{};
        if (!DetourRead(base + sectionOffset, sections, sectionBytes)) return false;
        uintptr_t dataBegin = UINTPTR_MAX, dataEnd = 0;
        bool haveText = false, haveRdata = false, haveData = false;
        for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i)
        {
            const auto &section = sections[i];
            const SIZE_T size = section.Misc.VirtualSize;
            const SIZE_T rva = section.VirtualAddress;
            if (!size || rva > imageSize || size > imageSize - rva) continue;
            const bool text = !memcmp(section.Name, ".text", 5) && !section.Name[5];
            const bool rdata = !memcmp(section.Name, ".rdata", 6) && !section.Name[6];
            const bool data = !memcmp(section.Name, ".data", 5) && !section.Name[5];
            if (text && (section.Characteristics & IMAGE_SCN_MEM_EXECUTE))
            {
                out.codeBegin = base + rva;
                out.codeEnd = out.codeBegin + size;
                haveText = true;
            }
            else if ((rdata || data) && (section.Characteristics & IMAGE_SCN_MEM_READ) &&
                     !(section.Characteristics & IMAGE_SCN_MEM_EXECUTE))
            {
                const uintptr_t begin = base + rva, end = begin + size;
                if (begin < dataBegin) dataBegin = begin;
                if (end > dataEnd) dataEnd = end;
                haveRdata = haveRdata || rdata;
                haveData = haveData || data;
            }
        }
        // This sample keeps the three verified TGameData family vtables in
        // writable .data, not .rdata. Do not mistake read-only protection for
        // object lifetime, and do not reject those legitimate native tables.
        if (!haveText || !haveRdata || !haveData || dataEnd <= dataBegin ||
            dataEnd - dataBegin < 3 * sizeof(uintptr_t))
        {
            SetLastError(ERROR_BAD_EXE_FORMAT);
            return false;
        }
        out.dataBegin = dataBegin;
        out.dataLastTable = dataEnd - 3 * sizeof(uintptr_t);
        return true;
    }

    static void InstallTeardownGuard(FeaturePatch::Entry &entry, void *&published,
                                     bool &installed, const BYTE *pattern,
                                     const char *mask, SIZE_T span, bool metadata)
    {
        if (installed) return;
        if (!entry.captured)
        {
            const uintptr_t site = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
            if (!site || !CaptureMatchedEntry(entry, site, span, pattern, mask)) return;
        }
        if (!published)
        {
            void *const allocation = Memory::AllocateNear(entry.address);
            if (!allocation) return;
            BYTE code[264] = {};
            SIZE_T size = 0;
            bool ready = true;
            if (metadata)
            {
                TeardownImageRanges ranges{};
                const uintptr_t stub = reinterpret_cast<uintptr_t>(allocation);
                // Replay the native release here rather than validating one
                // value and then reloading an unchecked mutable table slot.
                // RDX is preserved; RAX is the ABI-volatile native call scratch.
                // No C++/DLL callback remains in this retained executable page.
                const BYTE bytes[] = {
                    0x48, 0x8B, 0x8F, 0x68, 0x01, 0x00, 0x00, // +0: receiver = [rdi+168h]
                    0x48, 0x85, 0xC9, 0x74, 0x38,             // +7: NULL -> cleanup (+68)
                    0x48, 0x8B, 0x01,                         // +12: RAX = observed vtable
                    0x48, 0x3B, 0x05, 0x3A, 0, 0, 0,         // +15: cmp RAX,[+80] data begin
                    0x72, 0x2C,                               // +22: below -> cleanup
                    0x48, 0x3B, 0x05, 0x39, 0, 0, 0,         // +24: cmp RAX,[+88] last full table
                    0x77, 0x23,                               // +31: above -> cleanup
                    0x52, 0x48, 0x8B, 0x50, 0x10,             // +33: save RDX; snapshot Release slot
                    0x48, 0x3B, 0x15, 0x33, 0, 0, 0,         // +38: cmp RDX,[+96] code begin
                    0x72, 0x14,                               // +45: below -> pop/cleanup (+67)
                    0x48, 0x3B, 0x15, 0x32, 0, 0, 0,         // +47: cmp RDX,[+104] code end
                    0x73, 0x0B,                               // +54: at/above -> pop/cleanup
                    0x48, 0x8B, 0xC2, 0x5A, 0xFF, 0xD0,       // +56: snapshot -> RAX; restore RDX; call RAX
                    0xE9, 0, 0, 0, 0,                         // +62: jmp site+19 (native cleanup)
                    0x5A,                                     // +67: invalid slot: restore RDX
                    0xE9, 0, 0, 0, 0,                         // +68: jmp site+19
                    0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90,
                    0, 0, 0, 0, 0, 0, 0, 0,                  // +80: native data begin
                    0, 0, 0, 0, 0, 0, 0, 0,                  // +88: last complete 3-entry table
                    0, 0, 0, 0, 0, 0, 0, 0,                  // +96: native code begin
                    0, 0, 0, 0, 0, 0, 0, 0                   // +104: native code end (exclusive)
                };
                static_assert(sizeof(bytes) == 112, "Metadata release guard layout");
                size = sizeof(bytes);
                memcpy(code, bytes, size);
                int32_t native = 0, cleanup = 0;
                ready = ReadTeardownImageRanges(ranges) &&
                        FeaturePatch::Relative32(stub + 62, 5, entry.address + 19, native) &&
                        FeaturePatch::Relative32(stub + 68, 5, entry.address + 19, cleanup);
                memcpy(code + 63, &native, sizeof(native));
                memcpy(code + 69, &cleanup, sizeof(cleanup));
                memcpy(code + 80, &ranges.dataBegin, sizeof(ranges.dataBegin));
                memcpy(code + 88, &ranges.dataLastTable, sizeof(ranges.dataLastTable));
                memcpy(code + 96, &ranges.codeBegin, sizeof(ranges.codeBegin));
                memcpy(code + 104, &ranges.codeEnd, sizeof(ranges.codeEnd));
                if (ready)
                    ready = BuildMetadataReadHandler(code, stub, entry.address + 19);
                size = sizeof(code); // release stub + padding + retained leaf VEH
            }
            else
            {
                // NULL returns before the original prologue. A valid HUD replays
                // the complete five-byte MOV and enters native code at +5. EDX
                // (amount), R8 (reward string), RSP and nonvolatile registers stay intact.
                const BYTE bytes[] = {
                    0x48, 0x85, 0xC9,             // +0: test rcx,rcx
                    0x74, 0x0A,                   // +3: jz empty (+15)
                    0x48, 0x89, 0x5C, 0x24, 0x20, // +5: native saved RBX
                    0xE9, 0, 0, 0, 0,             // +10: jmp site+5
                    0x31, 0xC0, 0xC3              // +15: xor eax,eax; ret
                };
                size = sizeof(bytes);
                memcpy(code, bytes, size);
                int32_t native = 0;
                ready = FeaturePatch::Relative32(reinterpret_cast<uintptr_t>(allocation) + 10,
                                                 5, entry.address + 5, native);
                memcpy(code + 11, &native, sizeof(native));
            }
            DWORD protection = 0;
            if (ready)
            {
                memcpy(allocation, code, size);
                ready = VirtualProtect(allocation, 0x1000, PAGE_EXECUTE_READ, &protection) &&
                        FlushInstructionCache(GetCurrentProcess(), allocation, size);
            }
            if (!ready)
            {
                const DWORD error = GetLastError();
                Memory::FreeNear(allocation); // Not yet published to any thread.
                SetLastError(error ? error : ERROR_ARITHMETIC_OVERFLOW);
                return;
            }
            published = allocation; // Immutable and retained, even after restoration.
        }
        if (metadata && !g_MetadataReadHandler)
        {
            // Register only after RX protection/cache publication, but before
            // any thread can enter the detour. Registration failure leaves the
            // original game entry untouched; the retained page is retryable.
            g_MetadataReadHandler = AddVectoredExceptionHandler(
                1, reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(
                    static_cast<BYTE *>(published) + 128));
            if (!g_MetadataReadHandler) return;
        }
        BYTE jump[5] = {0xE9};
        int32_t relative = 0;
        if (!FeaturePatch::Relative32(entry.address, 5, reinterpret_cast<uintptr_t>(published), relative))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return;
        }
        memcpy(jump + 1, &relative, sizeof(relative));
        installed = entry.ApplyDetour(jump);
        if (installed)
            DllLogger::LogAddr("ANTICRASH", metadata ? "image-bounded metadata guard with exact-read VEH at " : "null HUD reward guard at ",
                               entry.address, "; valid native path preserved");
    }

    static void InstallTeardownGuards()
    {
        ReportMetadataReadRecoveries();
        InstallTeardownGuard(g_MetadataReleaseEntry, g_MetadataReleaseStub,
                             g_MetadataReleaseInstalled, kMetadataReleasePattern,
                             kMetadataReleaseMask, 7, true);
        InstallTeardownGuard(g_HudRewardEntry, g_HudRewardStub, g_HudRewardInstalled,
                             kHudRewardPattern, kHudRewardMask, 5, false);
    }
} // namespace

// ============================================================================
// 5. 安装与卸载
// ============================================================================

void AntiCrash::Install()
{
    LifecycleLock lock;
    // These guards must run before any main-case success/failure early return.
    // In particular, missing case0x2A/0x2B must not disable NULL+0x270 defense.
    InstallNullGuard();
    InstallOverheatGuard();
    InstallLowAddressGuard();
    InstallTeardownGuards();
    if (g_Installed)
        return;

    if (const auto moduleBase = Memory::GetModuleBase(GAME_MODULE); !moduleBase)
        return;

    // 动态定位 case 入口，并从其末尾 `jmp rel32` 算出 switch 出口地址，
    // 避免用独立的 epilogue AOB（编译器生成的 epilogue 在多个函数间重复，
    // 无法唯一匹配）。
    uintptr_t firstAddr = 0;
    for (int i = 0; i < kMaxCases; ++i)
    {
        firstAddr = Memory::FindUniquePattern(GAME_MODULE, kPatterns[i], kMask);
        if (firstAddr)
            break;
    }
    if (!firstAddr)
        return;

    // 读取 case 末尾 `jmp` 的 rel32，计算 switch 出口：
    //   target = (jmp 指令地址 + 5) + rel32 = (firstAddr + 35) + 5 + rel32
    const auto jumpRel32 =
            *reinterpret_cast<const int32_t *>(firstAddr + kJumpRel32Offset);
    const uintptr_t targetAddr = firstAddr + kJumpRel32Offset + 4 + jumpRel32;

    // 第一次 hook 时分配 shellcode（所有 case 共享）
    if (!g_Shellcode)
    {
        g_Shellcode = Memory::AllocateNear(firstAddr);
        if (!g_Shellcode)
            return;

        // Shellcode: jmp [rip+0] → targetAddr
        const auto code = static_cast<BYTE *>(g_Shellcode);
        size_t off = 0;
        code[off++] = 0xFF; // jmp [rip+0]
        code[off++] = 0x25;
        constexpr DWORD zero = 0;
        memcpy(&code[off], &zero, 4);
        off += 4;
        memcpy(&code[off], &targetAddr, 8);
        off += 8;
    }

    if (!FlushInstructionCache(GetCurrentProcess(), g_Shellcode, 64))
        return;
    g_NumHooked = 0;

    for (int i = 0; i < kMaxCases; ++i)
    {
        auto &entry = g_CaseEntries[i];
        const uintptr_t addr =
                entry.captured
                    ? entry.address
                    : Memory::FindUniquePattern(GAME_MODULE, kPatterns[i], kMask);
        if (!addr || !entry.Capture(addr, kPatchLen))
            continue;
        BYTE patch[kPatchLen] = {0xE9};
        int32_t rel = 0;
        if (!FeaturePatch::Relative32(
            addr, 5, reinterpret_cast<uintptr_t>(g_Shellcode), rel))
            continue;
        memcpy(patch + 1, &rel, 4);
        memset(patch + 5, 0x90, kPatchLen - 5);
        if (entry.ApplyDetour(patch))
            ++g_NumHooked;
    }

    // Partial case installation remains retryable; child guards are independent.
    g_Installed = g_NumHooked == kMaxCases;
}

bool AntiCrash::TryUninstall()
{
    LifecycleLock lock;
    ReportMetadataReadRecoveries();
    bool complete = true;
    DWORD firstError = ERROR_SUCCESS;
    if (g_MetadataReleaseEntry.Restore()) g_MetadataReleaseInstalled = false;
    else
    {
        complete = false;
        firstError = GetLastError();
    }
    if (g_HudRewardEntry.Restore()) g_HudRewardInstalled = false;
    else
    {
        complete = false;
        if (!firstError) firstError = GetLastError();
    }
    // Child guards have their own publication state; they do not depend on
    // g_Installed, which is only set after the main case scan reaches its end.
    if (!UninstallNullGuard())
    {
        complete = false;
        if (!firstError) firstError = GetLastError();
    }
    if (!UninstallOverheatGuard())
    {
        complete = false;
        if (!firstError)
            firstError = GetLastError();
    }
    if (!UninstallLowAddressGuard())
    {
        complete = false;
        if (!firstError)
            firstError = GetLastError();
    }
    for (auto &entry: g_CaseEntries)
    {
        if (!entry.Restore())
        {
            complete = false;
            if (!firstError)
                firstError = GetLastError();
        }
    }
    if (complete)
    {
        g_NumHooked = 0;
        g_Installed = false;
    } else
        SetLastError(firstError ? firstError : ERROR_GEN_FAILURE);
    // Published stubs stay retained; entry restoration is not a quiescence test.
    return complete;
}

void AntiCrash::Uninstall()
{
    (void) TryUninstall();
}
