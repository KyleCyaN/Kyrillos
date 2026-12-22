#include "InfiniteAmmo.h"
#include "features/common/EntryPatch.h"
#include "memory.h"
#include <Windows.h>
#include "../../utils/DllLogger.h"

#include "features.h"

namespace InfiniteAmmo
{
    // The launch dispatcher is also owned by SilentAimbot. Do not create another
    // MinHook entry there, even when that retained hook is currently disabled.
    // Each send wrapper already receives the shot's weapon identity:
    // ID42 argument 5 is [entry RSP+0x28]; ID43 argument 3 is R8D.
    // Weapon_FireShot supplies a negative packed handle or a nonnegative asset ID.
    // Read it per invocation rather than from a shared last-weapon global.

    struct ShotHook
    {
        uintptr_t func = 0; // 目标函数入口
        uintptr_t shellcode = 0; // shellcode（AllocateNear 分配，保证 E9 可达）
        BYTE origBytes[16] = {0}; // 原入口字节
        int coverLen = 5; // 覆盖长度（字节，须落在指令边界上）
        FeaturePatch::Entry entry;
        bool built = false;
    };

    // Telemetry only: classification uses each invocation's own argument.
    static volatile uint32_t g_shotWeaponHandle = 0;
    static ShotHook g_sendHooks[2];
    static SRWLOCK g_Lock = SRWLOCK_INIT;
    static constexpr uint32_t kRocketLauncherId = 448;
    static constexpr uint32_t kSecondExplosiveId = 927;

    // sub_140806BA0 入口（38 字节）：标准函数序言 + security cookie。disp 通配。
    static constexpr BYTE kShot42Pattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp-8+arg_8], rbx
        0x55, // push rbp
        0x56, // push rsi
        0x57, // push rdi
        0x41, 0x54, // push r12
        0x41, 0x55, // push r13
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x8D, 0x6C, 0x24, 0x00, // lea rbp, [rsp-0Fh]
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 100h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x45, 0x00, // mov [rbp+3Fh+var_40], rax
        0x4C, 0x89, 0x4D, 0x00, // mov [rbp+3Fh+var_80], r9
        0x49, 0x8B, 0xF8, // mov rdi, r8
    };
    static constexpr char kShot42Mask[] =
            "****?" // mov [rsp-8+arg_8], rbx
            "*" // push rbp
            "*" // push rsi
            "*" // push rdi
            "**" // push r12
            "**" // push r13
            "**" // push r14
            "**" // push r15
            "****?" // lea rbp, [rsp-0Fh]
            "***????" // sub rsp, 100h
            "***????" // mov rax, cs:__security_cookie
            "***" // xor rax, rsp
            "***?" // mov [rbp+3Fh+var_40], rax
            "***?" // mov [rbp+3Fh+var_80], r9
            "***"; // mov rdi, r8
    static_assert(sizeof(kShot42Pattern) == sizeof(kShot42Mask) - 1, "AOB/mask length mismatch");

    // sub_140807A60 入口（26 字节）。disp 通配。
    static constexpr BYTE kShot43Pattern[] = {
        0x40, 0x55, // push rbp
        0x56, // push rsi
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 68h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+88h+var_30], rax
    };
    static constexpr char kShot43Mask[] =
            "**" // push rbp
            "*" // push rsi
            "**" // push r14
            "**" // push r15
            "***?" // sub rsp, 68h
            "***????" // mov rax, cs:__security_cookie
            "***" // xor rax, rsp
            "****?"; // mov [rsp+88h+var_30], rax
    static_assert(sizeof(kShot43Pattern) == sizeof(kShot43Mask) - 1, "AOB/mask length mismatch");

    // 把 E9 jmp 写入目标函数入口（覆盖 coverLen 字节，跳转到 shellcode）。
    // FindUniquePattern accepts '?' bytes, whereas Entry::Capture(expected) is
    // deliberately exact. Compare only fixed signature bytes, then pass the actual
    // observed entry as the exact preimage. Do not compare wildcard zero fillers.
    static bool CaptureMatchedEntry(ShotHook &h, const BYTE *pattern,
                                    const char *mask)
    {
        BYTE observed[16] = {};
        SIZE_T got = 0;
        if (h.coverLen < 5 || static_cast<size_t>(h.coverLen) > sizeof(observed) ||
            strlen(mask) < static_cast<size_t>(h.coverLen))
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return false;
        }
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(h.func),
                               observed, h.coverLen, &got))
            return false;
        if (got != static_cast<SIZE_T>(h.coverLen))
        {
            SetLastError(ERROR_PARTIAL_COPY);
            return false;
        }
        for (int i = 0; i < h.coverLen; ++i)
        {
            if (mask[i] == '*' && observed[i] != pattern[i])
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
        }
        // Capture re-reads and compares the concrete bytes, retaining the race check.
        return h.entry.Capture(h.func, h.coverLen, observed);
    }

    static void LogInstallFailure(size_t index, const char *stage, DWORD error)
    {
        static const char *const names[] = {"send type 42", "send type 43"};
        DllLogger::Log("INFINITEAMMO", names[index]);
        DllLogger::Log("INFINITEAMMO", stage);
        DllLogger::LogAddr("INFINITEAMMO", "error=", error, "");
    }

    static bool PatchEntry(ShotHook &h)
    {
        BYTE patch[16] = {0xE9};
        int32_t rel = 0;
        if (!FeaturePatch::Relative32(h.func, 5, h.shellcode, rel))
        {
            SetLastError(ERROR_ARITHMETIC_OVERFLOW);
            return false;
        }
        memcpy(patch + 1, &rel, 4);
        for (int k = 5; k < h.coverLen; ++k) patch[k] = 0x90;
        return h.entry.ApplyDetour(patch);
    }

    // The send-hook stub preserves all input arguments and reads the weapon identity
    // before replaying the original entry. Packed handles are decoded only when
    // negative; nonnegative values are already native asset IDs.
    static bool BuildTypeReaderShellcode(ShotHook &h, size_t messageIndex)
    {
        auto *code = reinterpret_cast<BYTE *>(h.shellcode);
        size_t i = 0;

        if (messageIndex == 0)
        {
            // mov eax,[rsp+28h]: fifth argument at the unmodified ID42 entry stack.
            const BYTE load[] = {0x8B, 0x44, 0x24, 0x28};
            memcpy(code + i, load, sizeof(load));
            i += sizeof(load);
        } else
        {
            // mov eax,r8d: third argument at the ID43 entry.
            const BYTE load[] = {0x44, 0x89, 0xC0};
            memcpy(code + i, load, sizeof(load));
            i += sizeof(load);
        }
        // Publish raw identity only for debug display; never read it for routing.
        code[i++] = 0x49;
        code[i++] = 0xBB; // mov r11,imm64
        const uintptr_t diagnostic = reinterpret_cast<uintptr_t>(&g_shotWeaponHandle);
        memcpy(code + i, &diagnostic, sizeof(diagnostic));
        i += sizeof(diagnostic);
        code[i++] = 0x41;
        code[i++] = 0x89;
        code[i++] = 0x03; // mov [r11],eax
        code[i++] = 0x85;
        code[i++] = 0xC0; // test eax,eax
        code[i++] = 0x79;
        code[i++] = 0x08; // jns assetId (skip 3+5 bytes)
        code[i++] = 0xC1;
        code[i++] = 0xE8;
        code[i++] = 0x14; // shr eax,20
        code[i++] = 0x25; // and eax,0x7FF
        const uint32_t idMask = 0x7FF;
        memcpy(code + i, &idMask, sizeof(idMask));
        i += sizeof(idMask);

        code[i++] = 0x3D; // cmp eax, 448
        const uint32_t rocketId = kRocketLauncherId;
        memcpy(&code[i], &rocketId, 4);
        i += 4;

        code[i++] = 0x0F;
        code[i++] = 0x84; // je passthrough
        const size_t jeRocketPos = i;
        i += 4;

        code[i++] = 0x3D; // cmp eax, 927
        const uint32_t secondId = kSecondExplosiveId;
        memcpy(&code[i], &secondId, 4);
        i += 4;

        code[i++] = 0x0F;
        code[i++] = 0x84; // je passthrough
        const size_t jeSecondPos = i;
        i += 4;

        code[i++] = 0x31;
        code[i++] = 0xC0; // xor eax,eax
        code[i++] = 0xC3; // ordinary-shot suppression returns false deterministically

        const size_t passthroughPos = i;
        memcpy(&code[i], h.origBytes, static_cast<size_t>(h.coverLen));
        i += h.coverLen;
        code[i++] = 0xE9; // jmp 原函数+coverLen
        int32_t jmpRel = 0;
        if (!FeaturePatch::Relative32(reinterpret_cast<uintptr_t>(code + i), 4,
                                      h.func + h.coverLen, jmpRel))
            return false;
        memcpy(&code[i], &jmpRel, 4);
        i += 4;

        const int32_t jeRocketRel = static_cast<int32_t>(
            (reinterpret_cast<uintptr_t>(code) + passthroughPos) -
            (reinterpret_cast<uintptr_t>(code) + jeRocketPos + 4));
        memcpy(&code[jeRocketPos], &jeRocketRel, 4);

        const int32_t jeSecondRel = static_cast<int32_t>(
            (reinterpret_cast<uintptr_t>(code) + passthroughPos) -
            (reinterpret_cast<uintptr_t>(code) + jeSecondPos + 4));
        memcpy(&code[jeSecondPos], &jeSecondRel, 4);

        return true;
    }

    static bool InstallLocked()
    {
        ShotHook *hooks[] = {&g_sendHooks[0], &g_sendHooks[1]};
        const BYTE *patterns[] = {kShot42Pattern, kShot43Pattern};
        const char *masks[] = {kShot42Mask, kShot43Mask};
        bool complete = true;
        DWORD firstError = ERROR_SUCCESS;
        for (size_t n = 0; n < 2; ++n)
        {
            auto &h = *hooks[n];
            if (!h.entry.captured)
            {
                h.coverLen = 5;
                // An entry-capture/install failure must not trigger a full module rescan
                // for an address that was already resolved successfully.
                if (!h.func)
                    h.func = Memory::FindUniquePattern(GAME_MODULE, patterns[n], masks[n]);
                if (!h.func || !CaptureMatchedEntry(h, patterns[n], masks[n]))
                {
                    const DWORD error = h.func ? GetLastError() : ERROR_NOT_FOUND;
                    if (!firstError) firstError = error;
                    LogInstallFailure(n, h.func ? "entry capture failed" : "unique signature not found",
                                      error);
                    complete = false;
                    continue;
                }
                memcpy(h.origBytes, h.entry.original, h.coverLen);
            }
            if (!h.built)
            {
                if (!h.shellcode) h.shellcode = reinterpret_cast<uintptr_t>(Memory::AllocateNear(h.func));
                const bool built = h.shellcode && BuildTypeReaderShellcode(h, n);
                if (!built || !FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(h.shellcode), 128))
                {
                    const DWORD error = GetLastError() ? GetLastError() : ERROR_INVALID_DATA;
                    if (!firstError) firstError = error;
                    LogInstallFailure(n, "stub build/cache flush failed", error);
                    if (h.shellcode) Memory::FreeNear(reinterpret_cast<void *>(h.shellcode));
                    h.shellcode = 0;
                    complete = false;
                    continue;
                }
                h.built = true;
            }
            if (!PatchEntry(h))
            {
                const DWORD error = GetLastError();
                if (!firstError) firstError = error;
                LogInstallFailure(n, "entry detour installation failed", error);
                complete = false;
            }
        }
        if (!complete) SetLastError(firstError ? firstError : ERROR_GEN_FAILURE);
        else DllLogger::Log("INFINITEAMMO", "two send hooks ready; weapon identity comes from native arguments");
        return complete;
    }

    bool TryInstall()
    {
        AcquireSRWLockExclusive(&g_Lock);
        const bool ok = InstallLocked();
        const DWORD error = GetLastError();
        ReleaseSRWLockExclusive(&g_Lock);
        if (!ok) DllLogger::Log("INFINITEAMMO", "partial install; retry and restore responsibility retained");
        SetLastError(error);
        return ok;
    }

    bool TryUninstall()
    {
        AcquireSRWLockExclusive(&g_Lock);
        bool complete = true;
        DWORD firstError = ERROR_SUCCESS;
        ShotHook *hooks[] = {&g_sendHooks[0], &g_sendHooks[1]};
        for (auto *h: hooks)
        {
            if (!h->entry.Restore())
            {
                if (!firstError) firstError = GetLastError();
                complete = false;
            }
            // Keep any published stub: restoring an entry does not prove that a
            // native thread has left the old stub. Never rebuild it on re-enable.
        }
        if (complete) g_shotWeaponHandle = 0;
        ReleaseSRWLockExclusive(&g_Lock);
        if (!complete)
        {
            DllLogger::Log("INFINITEAMMO", "restore incomplete; cleanup must not report success");
            SetLastError(firstError ? firstError : ERROR_GEN_FAILURE);
        }
        return complete;
    }

    void Install()
    {
        (void) TryInstall();
    }

    void Uninstall()
    {
        (void) TryUninstall();
    }

    // ── 弹药回填（只回填储备，不动弹夹）─────────────────────────────────────
    // 每帧把主/副武器的「储备弹药」写为加密后的固定值，保证储备永不空（装填永远有
    // 弹药），但弹夹保持游戏正常的减少→装填→补充循环。
    //
    // 为什么只回填储备、不动弹夹：弹夹归零是正常装填的触发条件。若把弹夹也锁成固定
    // 值，武器永不换弹、射击频率异常，会被 host 的射速/装填节奏检测判定作弊断线
    // （实测回填弹夹后普通武器掉线）。火箭筒是「射一发装一发」，锁弹夹反而让它跳过
    // 装填动画、更容易连射超预算。
    //
    // 为什么爆炸武器也必须回填储备：本地弹药耗尽时会触发「弹药耗尽」事件（火箭筒走
    // sub_14060C250 事件 1994，手雷走 sub_140827F00→sub_1405F7210），联机下该事件
    // 同步给 host → host 判「弹药空了还在射」= 作弊断线。
    void Run()
    {
#ifndef NDEBUG
        static uint32_t s_lastHandle = 0xFFFFFFFFu;
        const uint32_t handle = g_shotWeaponHandle;
        if (handle != s_lastHandle)
        {
            s_lastHandle = handle;
            const uint32_t id = (handle & 0x80000000u)
                                    ? ((handle >> 20) & 0x7FFu)
                                    : handle;
            char dbg[96];
            wsprintfA(dbg, "[InfiniteAmmo] launchIdentity=0x%08X weaponId=%u", handle, id);
            DllLogger::Log("InfiniteAmmo", dbg);
        }
#endif

        // 只回填「储备」（total），不动「弹夹」（current）。弹夹保持游戏正常的
        // 减少→装填→补充循环：火箭筒是「射一发装一发」，锁弹夹反而会跳过装填动画、
        // 更容易连射超预算。储备回填值：火箭筒回填到正常上限 3，普通武器 999。
        // const uint32_t curId = (g_shotWeaponHandle >> 20) & 0x7FF;
        // const bool isRocket =
        // (curId == kRocketLauncherId || curId == kSecondExplosiveId);
        // constexpr uint32_t kRocketReserve = 3;  // 火箭筒储备回填值（总弹药约 3 发）
        constexpr uint32_t kAmmo = INT32_MAX;
        // const uint32_t reserveVal = isRocket ? kRocketReserve : kAmmo;

        const uintptr_t primaryTotal1 =
                Memory::ResolveAddress(PRIMARY_TOTAL_AMMO_1_EXPR);
        const uintptr_t primaryTotal2 =
                Memory::ResolveAddress(PRIMARY_TOTAL_AMMO_2_EXPR);
        const uintptr_t secondaryTotal1 =
                Memory::ResolveAddress(SECONDARY_TOTAL_AMMO_1_EXPR);
        const uintptr_t secondaryTotal2 =
                Memory::ResolveAddress(SECONDARY_TOTAL_AMMO_2_EXPR);
        const uintptr_t primaryCurrent1 =
                Memory::ResolveAddress(PRIMARY_CURRENT_AMMO_1_EXPR);
        const uintptr_t primaryCurrent2 =
                Memory::ResolveAddress(PRIMARY_CURRENT_AMMO_2_EXPR);
        const uintptr_t secondaryCurrent1 =
                Memory::ResolveAddress(SECONDARY_CURRENT_AMMO_1_EXPR);
        const uintptr_t secondaryCurrent2 =
                Memory::ResolveAddress(SECONDARY_CURRENT_AMMO_2_EXPR);

        if (primaryCurrent1 && primaryCurrent2 && primaryTotal1 && primaryTotal2)
        {
            if (!Memory::WriteInt(primaryCurrent1, CryptAmmo(kAmmo, SLOT1, ENC)))return;
            if (!Memory::WriteInt(primaryCurrent2, CryptAmmo(kAmmo, SLOT2, ENC)))return;
            if (!Memory::WriteInt(primaryTotal1, CryptAmmo(kAmmo, SLOT1, ENC)))return;
            if (!Memory::WriteInt(primaryTotal2, CryptAmmo(kAmmo, SLOT2, ENC)))return;
        }
        if (secondaryCurrent1 && secondaryCurrent2 && secondaryTotal1 && secondaryTotal2)
        {
            if (!Memory::WriteInt(secondaryCurrent1, CryptAmmo(kAmmo, SLOT1, ENC)))return;
            if (!Memory::WriteInt(secondaryCurrent2, CryptAmmo(kAmmo, SLOT2, ENC)))return;
            if (!Memory::WriteInt(secondaryTotal1, CryptAmmo(kAmmo, SLOT1, ENC)))return;
            if (!Memory::WriteInt(secondaryTotal2, CryptAmmo(kAmmo, SLOT2, ENC)))return;
        }
    }
} // namespace InfiniteAmmo
