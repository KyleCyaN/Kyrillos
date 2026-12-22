#include "TeamSwitch.h"
#include "TeamSwitchPolicy.h"
#include "features/common/MultiplayerMatch.h"
#include "utils/DllLogger.h"
#include "memory.h"
#include "features.h"

#include <Windows.h>
#include <stdint.h>

namespace TeamSwitch
{
    bool autoEnabled = false;

    // ============================================================================
    // 函数定位（AOB）
    // ============================================================================

    // Multiplayer_ApplyPlayerTeamChange 函数入口 AOB（RVA 0x83CB40）。
    // 40 53 55 56 57 41 54 41 56 41 57 48 83 ec 50 48 8b 05 ...
    static constexpr BYTE kApplyTeamPattern[] = {
        0x40, 0x53, // push rbx
        0x55, // push rbp
        0x56, // push rsi
        0x57, // push rdi
        0x41, 0x54, // push r12
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 50h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+88h+var_48], rax
        0x45, 0x8B, 0xE0, // mov r12d, r8d
    };
    static constexpr char kApplyTeamMask[] =
            "**" // push rbx
            "*" // push rbp
            "*" // push rsi
            "*" // push rdi
            "**" // push r12
            "**" // push r14
            "**" // push r15
            "***?" // sub rsp, 50h
            "***????" // mov rax, cs:__security_cookie
            "***" // xor rax, rsp
            "****?" // mov [rsp+88h+var_48], rax
            "***"; // mov r12d, r8d
    static_assert(sizeof(kApplyTeamPattern) == sizeof(kApplyTeamMask) - 1, "AOB/mask length mismatch");

    // MpManager_QueueOutboundPacket 函数入口 AOB（RVA 0x323C00）。
    // 48 83 ec 48 48 8b 49 10 c6 44 24 28 00 44 88 4c 24 20 45 33 c9
    // 签名：char __fastcall (manager, const void* buf, int len, unsigned char reliability)
    //   内部 = Comms_QueuePacketWithReliability(manager+16, buf, len, peer=0, reliability, 0)
    //   peer 0 即 host（房主），是客户端合法的出站发送路径。
    static constexpr BYTE kQueuePacketPattern[] = {
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 48h
        0x48, 0x8B, 0x49, 0x00, // mov rcx, [rcx+10h]
        0xC6, 0x44, 0x24, 0x00, 0x00, // mov [rsp+48h+var_20], 0
        0x44, 0x88, 0x4C, 0x24, 0x00, // mov [rsp+48h+var_28], r9b
        0x45, 0x33, 0xC9, // xor r9d, r9d
    };
    static constexpr char kQueuePacketMask[] =
            "***?" // sub rsp, 48h
            "***?" // mov rcx, [rcx+10h]
            "***??" // mov [rsp+48h+var_20], 0
            "****?" // mov [rsp+48h+var_28], r9b
            "***"; // xor r9d, r9d
    static_assert(sizeof(kQueuePacketPattern) == sizeof(kQueuePacketMask) - 1, "AOB/mask length mismatch");

    static uintptr_t g_applyTeamFn = 0;
    static uintptr_t g_queuePacketFn = 0;

    static uintptr_t ResolveApplyTeamFn()
    {
        if (g_applyTeamFn)
            return g_applyTeamFn;
        g_applyTeamFn =
                Memory::FindUniquePattern(GAME_MODULE, kApplyTeamPattern, kApplyTeamMask);
        return g_applyTeamFn;
    }

    static uintptr_t ResolveQueuePacketFn()
    {
        if (g_queuePacketFn)
            return g_queuePacketFn;
        g_queuePacketFn =
                Memory::FindUniquePattern(GAME_MODULE, kQueuePacketPattern, kQueuePacketMask);
        return g_queuePacketFn;
    }

    // ============================================================================
    // 偏移常量（相对 manager = [SPECTATOR_BASE]，即 +0x1CFBC48）
    // ============================================================================
    // manager+0x15C8  本地玩家 ID（数组索引）
    // manager+0x1F18  玩家对象数组起始
    // manager+0x1F20  玩家对象数组结束
    // playerObj+0xA0  队伍字段（需 & 0x7FFFFFFF）
    // playerObj+0xB0  队伍组件对象（宿主优先用其 vtable+176 getter 取队伍）
    // 队伍值：256 = 红队，512 = 蓝队。

    // 读当前队伍。与 Multiplayer_ApplyPlayerTeamChange 一致：
    // 优先 playerObj+0xB0 对象的 vtable+176 getter，否则读 playerObj+0xA0 & 0x7FFFFFFF。
    static bool ReadCurrentTeam(uintptr_t playerObj, int &currentTeam)
    {
        currentTeam = 0;

        uintptr_t teamObj = 0;
        if (Memory::SafeReadPtr(playerObj + 0xB0, teamObj) && teamObj)
        {
            uintptr_t vtable = 0;
            if (Memory::SafeReadPtr(teamObj, vtable) && vtable)
            {
                uintptr_t getter = 0;
                if (Memory::SafeReadPtr(vtable + 176, getter) && getter)
                {
                    using TeamGetter = unsigned int(__fastcall *)(uintptr_t);
                    __try
                    {
                        currentTeam = static_cast<int>(reinterpret_cast<TeamGetter>(getter)(teamObj));
                        return true;
                    } __except (EXCEPTION_EXECUTE_HANDLER)
                    {
                        return false;
                    }
                }
            }
        }

        uint32_t teamRaw = 0;
        if (!Memory::SafeReadInt(playerObj + 0xA0, teamRaw))
            return false;
        currentTeam = (int) (teamRaw & 0x7FFFFFFF);
        return true;
    }

    // 解析本地玩家对象与当前队伍。所有指针/索引访问均带边界检查。
    static bool ResolveLocalPlayer(uintptr_t manager, uintptr_t &playerObj, uint32_t &playerId,
                                   int &currentTeam)
    {
        playerObj = 0;
        playerId = 0;
        currentTeam = 0;

        if (!Memory::SafeReadInt(manager + 0x15C8, playerId) ||
            (int32_t) playerId < 0)
            return false;

        uintptr_t arr = 0, arrEnd = 0;
        if (!Memory::SafeReadPtr(manager + 0x1F18, arr) || !arr)
            return false;
        if (!Memory::SafeReadPtr(manager + 0x1F20, arrEnd))
            return false;
        if (arrEnd < arr || (arrEnd - arr) % sizeof(uintptr_t) != 0 ||
            (arrEnd - arr) / sizeof(uintptr_t) > 65536) // Reject mixed/corrupt bounds.
            return false;
        const uint64_t count = (arrEnd - arr) >> 3;
        if ((uint64_t) playerId >= count)
            return false;

        if (!Memory::SafeReadPtr(arr + 8ull * playerId, playerObj) || !playerObj)
            return false;

        return ReadCurrentTeam(playerObj, currentTeam);
    }

    // 手工构造并发送 ChangeTeamMsg(type 84) 给 host。
    //
    // 发送链路：MpManager_QueueOutboundPacket -> Comms_QueuePacketWithReliability
    //   -> Comms_WritePacketTransportHeader(0x1409ACEA0)。
    // Comms_WritePacketTransportHeader 会在 buf 开头写 13 字节传输头
    //   （长度 uint32 大端 + 可靠性 1 字节 + 发送序列号 uint16 + ack 序号 uint16
    //     + ack 位掩码 uint32 = 13 字节），因此负载必须放在 buf+13，
    //   且 len 必须为 13 + 负载长度（总数据报长度）。
    // type 84 负载 7 字节：[type=84][playerId:uint16 大端][team:uint32 大端]，
    // 格式来自 ChangeTeamMsg_Serialize（0x14025C190，msgId 常量 7 != 0xFFFFFF，
    // 故无长度前缀）。
    static bool SendChangeTeamPacket(uintptr_t manager, uint32_t playerId,
                                     int team)
    {
        const uintptr_t queueFn = ResolveQueuePacketFn();
        if (!queueFn)
            return false;

        BYTE buf[13 + 7] = {}; // 传输头 13 字节 + 负载 7 字节
        BYTE *p = buf + 13; // 负载从 buf+13 开始
        p[0] = 84; // 消息类型 84（ChangeTeam）
        p[1] = (BYTE) ((playerId >> 8) & 0xFF); // playerId 高字节
        p[2] = (BYTE) (playerId & 0xFF); // playerId 低字节
        p[3] = (BYTE) ((team >> 24) & 0xFF); // team 最高字节
        p[4] = (BYTE) ((team >> 16) & 0xFF);
        p[5] = (BYTE) ((team >> 8) & 0xFF);
        p[6] = (BYTE) (team & 0xFF); // team 最低字节

        // reliability = 1（可靠发送），len = 13 + 7 = 20。
        using QueueFn = char(__fastcall *)(uintptr_t, const void *, int,
                                           unsigned char);
        __try
        {
            return reinterpret_cast<QueueFn>(queueFn)(manager, buf, 13 + 7, 1) != 0;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // All changes made by either UI or automatic polling share this lock. No new
    // detours are installed; the original native team-change route is reused.
    static SRWLOCK s_SwitchLock = SRWLOCK_INIT;
    static TeamSwitchPolicy::State s_AutoState = {};
    static uintptr_t s_ClockFn = 0;
    static ULONGLONG s_LastClockResolve = 0;
    static bool s_ClockResolveAttempted = false;
    static ULONGLONG s_LastAutoPoll = 0;
    static bool s_AutoPolled = false;

    static constexpr BYTE kClockPattern[] = {
        0x48, 0x83, 0xEC, 0x48, 0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, 0x48,
        0x33, 0xC4, 0x48, 0x89, 0x44, 0x24, 0x00, 0x48, 0x8D, 0x4C, 0x24, 0x00,
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8D, 0x4C, 0x24, 0x00, 0xFF,
        0x15, 0x00, 0x00, 0x00, 0x00, 0x65, 0x48, 0x8B, 0x04, 0x25, 0x00, 0x00,
        0x00, 0x00, 0xBA, 0x10, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x08, 0x8B, 0x04,
        0x0A, 0x39, 0x05, 0x00, 0x00, 0x00, 0x00, 0x7E, 0x00, 0x48, 0x8D, 0x0D,
        0x00, 0x00, 0x00, 0x00, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x83, 0x3D, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x75, 0x00, 0x48, 0x8B, 0x44, 0x24, 0x00, 0x48,
        0x8D, 0x0D, 0x00, 0x00, 0x00, 0x00, 0x48, 0x89, 0x05, 0x00, 0x00, 0x00,
        0x00, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x48, 0x8B, 0x44, 0x24, 0x00, 0x48,
        0x2B, 0x05, 0x00, 0x00, 0x00, 0x00, 0x48, 0x69, 0xC0, 0xE8, 0x03, 0x00,
        0x00,
    };
    static constexpr char kClockMask[] =
            "*******????*******?****?**????****?**????*****????*************????*?***????*????**?????*?****?***????***????*????****?***????*******";
    static_assert(sizeof(kClockPattern) == sizeof(kClockMask) - 1, "Clock AOB length");

    static bool ReadNativeClock(uint32_t &now)
    {
        if (!s_ClockFn)
        {
            const ULONGLONG tick = GetTickCount64();
            if (s_ClockResolveAttempted && tick >= s_LastClockResolve &&
                tick - s_LastClockResolve < 3000)
                return false;
            s_ClockResolveAttempted = true;
            s_LastClockResolve = tick;
            s_ClockFn = Memory::FindUniquePattern(GAME_MODULE, kClockPattern, kClockMask);
        }
        if (!s_ClockFn) return false;
        using ClockFn = int64_t(__fastcall *)();
        __try
        {
            now = static_cast<uint32_t>(reinterpret_cast<ClockFn>(s_ClockFn)());
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    struct LocalContext
    {
        uintptr_t manager = 0;
        uintptr_t session = 0;
        uintptr_t player = 0;
        uint32_t playerId = 0;
        int team = 0;
    };

    static bool ReadLocalContext(LocalContext &out)
    {
        const uintptr_t slot = Memory::ResolveAddress(SPECTATOR_BASE);
        if (!slot || !Memory::SafeReadPtr(slot, out.manager) || !out.manager ||
            !Memory::SafeReadPtr(out.manager + 0x10, out.session) || !out.session ||
            !ResolveLocalPlayer(out.manager, out.player, out.playerId, out.team) ||
            out.playerId > 0xFFFFu)
            return false;
        uintptr_t managerAfter = 0, sessionAfter = 0;
        return Memory::SafeReadPtr(slot, managerAfter) && managerAfter == out.manager &&
               Memory::SafeReadPtr(out.manager + 0x10, sessionAfter) &&
               sessionAfter == out.session;
    }

    struct MatchFields
    {
        int32_t mode = 0, map = 0, budget = 0, start = 0;
        int32_t redScore = 0, blueScore = 0, scoreLimit = 0;
        uint32_t clockBase = 0, substate = 0;
        uint8_t forceTeams = 0, roundBased = 0, terminal = 0;
    };

    static bool ReadMatchFields(uintptr_t manager, MatchFields &out)
    {
        auto read = [](uintptr_t address, void *dest, size_t size)
        {
            return Memory::ReadMemoryBlock(address, dest, size) == size;
        };
        using MultiplayerMatchState::ReadField;
        if (!ReadField(read, manager, 0x1870, out.mode) ||
            !ReadField(read, manager, 0x1874, out.map) ||
            !ReadField(read, manager, 0x187C, out.budget) ||
            !ReadField(read, manager, 0x1880, out.scoreLimit) ||
            !ReadField(read, manager, 0x1E10, out.start) ||
            !ReadField(read, manager, 0xC0, out.clockBase) ||
            !ReadField(read, manager, 0x19E0, out.redScore) ||
            !ReadField(read, manager, 0x19E8, out.blueScore) ||
            !ReadField(read, manager, 0x1886, out.forceTeams) ||
            !ReadField(read, manager, 0x199C, out.terminal) ||
            !ReadField(read, manager, 0x19A0, out.substate) || out.forceTeams > 1 ||
            !TeamSwitchPolicy::IsTeamScoreMode(out.mode, out.forceTeams != 0))
            return false;
        // Native mode table: settings+0x110 -> rows of 56 bytes; row+0x24 selects
        // round-based progression. Its timer is NOT a final-match countdown.
        uintptr_t settings = 0, rows = 0, rowsEnd = 0;
        if (!ReadField(read, manager, 0xB230, settings) ||
            !ReadField(read, settings, 0x110, rows) ||
            !ReadField(read, settings, 0x118, rowsEnd) || !rows || rowsEnd < rows ||
            (rowsEnd - rows) % 56 != 0 || (rowsEnd - rows) / 56 > 256 ||
            static_cast<uintptr_t>(out.mode) >= (rowsEnd - rows) / 56 ||
            !ReadField(read, rows, 56ull * out.mode + 0x24, out.roundBased))
            return false;
        return out.roundBased <= 1 && out.terminal == 0 && out.substate == 0;
    }

    static bool SameFields(const MatchFields &a, const MatchFields &b)
    {
        return a.mode == b.mode && a.map == b.map && a.budget == b.budget &&
               a.start == b.start && a.clockBase == b.clockBase &&
               a.redScore == b.redScore && a.blueScore == b.blueScore &&
               a.scoreLimit == b.scoreLimit &&
               a.forceTeams == b.forceTeams && a.roundBased == b.roundBased &&
               a.terminal == b.terminal && a.substate == b.substate;
    }

    static bool CaptureAutomatic(LocalContext &context,
                                 TeamSwitchPolicy::Snapshot &out)
    {
        out = {};
        const auto match = MultiplayerMatch::Capture(true);
        if (!match.active || !ReadLocalContext(context) ||
            context.manager != match.manager || context.session != match.session)
            return false;
        MatchFields fields, after;
        uint32_t clockNow = 0;
        if (!ReadMatchFields(context.manager, fields)) return false;
        // Score pressure is independent of a finite timer and the clock signature.
        // Never treat a single round's countdown as whole-match time pressure.
        const bool haveClock = fields.roundBased == 0 && fields.budget > 0 &&
                               fields.start > 0 && ReadNativeClock(clockNow);
        if (!ReadMatchFields(context.manager, after) || !SameFields(fields, after))
            return false;
        const auto matchAfter = MultiplayerMatch::Capture();
        LocalContext localAfter;
        if (!matchAfter.active || matchAfter.manager != context.manager ||
            matchAfter.session != context.session || !ReadLocalContext(localAfter) ||
            localAfter.manager != context.manager || localAfter.session != context.session ||
            localAfter.player != context.player || localAfter.playerId != context.playerId ||
            localAfter.team != context.team)
            return false;
        out.key = {context.manager, context.session, fields.mode, fields.map, fields.start};
        out.localTeam = context.team;
        out.redScore = fields.redScore;
        out.blueScore = fields.blueScore;
        // Use manager+0x1880 (effective cap), not the mode table's default +0x2C:
        // native preparation/settings replication can override the per-mode default.
        out.scoreLimit = TeamSwitchPolicy::EffectiveTeamScoreLimit(
            fields.mode, fields.roundBased != 0, fields.scoreLimit);
        out.timeKnown = haveClock && fields.budget <= 86400000 &&
                        static_cast<uint32_t>(clockNow - fields.clockBase) <= 0x7FFFFFFFu;
        if (out.timeKnown)
            out.remainingMs = TeamSwitchPolicy::RemainingMs(
                fields.budget, fields.start, fields.clockBase, clockNow);
        out.valid = fields.redScore >= 0 && fields.blueScore >= 0 &&
                    (!out.timeKnown || out.remainingMs > 0) &&
                    (context.team == TeamSwitchPolicy::kRed ||
                     context.team == TeamSwitchPolicy::kBlue);
        return out.valid;
    }

    static bool ApplyNative(uintptr_t fn, const LocalContext &context, int team)
    {
        using ApplyTeamFn = char(__fastcall *)(uintptr_t, unsigned int, int);
        __try
        {
            reinterpret_cast<ApplyTeamFn>(fn)(context.manager, context.playerId, team);
            return true; // The original function's AL is not a reliable success flag.
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    static bool SwitchTo(const LocalContext &expected, int target, bool automatic)
    {
        if (target != TeamSwitchPolicy::kRed && target != TeamSwitchPolicy::kBlue)
            return false;
        // Never implement automatic switching as "toggle whatever team is current":
        // re-check the exact player/team before applying the explicit winning team.
        LocalContext current;
        if (!ReadLocalContext(current) || current.manager != expected.manager ||
            current.session != expected.session || current.player != expected.player ||
            current.playerId != expected.playerId || current.team != expected.team ||
            current.team == target)
            return false;
        uint8_t host = 0;
        if (!Memory::SafeReadByte(current.session + 0x204, host) || host > 1)
            return false;
        const uintptr_t apply = ResolveApplyTeamFn();
        // Automatic mode resolves BOTH dependencies before changing anything locally.
        // A missing clock/signature never disables the independent manual path.
        if (automatic && (!apply || (!host && !ResolveQueuePacketFn()))) return false;
        const bool applied = apply && ApplyNative(apply, current, target);
        if (host)
        {
            int observed = 0;
            return applied && ReadCurrentTeam(current.player, observed) && observed == target;
        }
        return SendChangeTeamPacket(current.manager, current.playerId, target);
    }

    static void ManualLocked()
    {
        TeamSwitchPolicy::Snapshot snapshot;
        LocalContext context;
        if (autoEnabled) (void) CaptureAutomatic(context, snapshot);
        s_AutoState.Manual(snapshot, GetTickCount64());
        if (!ReadLocalContext(context)) return;
        int target = 0;
        if (context.team == TeamSwitchPolicy::kRed) target = TeamSwitchPolicy::kBlue;
        else if (context.team == TeamSwitchPolicy::kBlue) target = TeamSwitchPolicy::kRed;
        if (target) (void) SwitchTo(context, target, false);
    }

    void Trigger()
    {
        AcquireSRWLockExclusive(&s_SwitchLock);
        __try
        {
            ManualLocked();
        } __finally
        {
            ReleaseSRWLockExclusive(&s_SwitchLock);
        }
    }

    static void AutomaticLocked()
    {
        const ULONGLONG now = GetTickCount64();
        if (s_AutoPolled && now >= s_LastAutoPoll && now - s_LastAutoPoll < 100) return;
        s_AutoPolled = true;
        s_LastAutoPoll = now;
        LocalContext context;
        TeamSwitchPolicy::Snapshot snapshot;
        if (!CaptureAutomatic(context, snapshot)) return;
        const int target = s_AutoState.Target(snapshot, autoEnabled, now);
        if (!target) return;
        // Re-read score/time immediately before the native call. Abandon a mixed
        // snapshot or a changed score lead instead of blindly toggling teams.
        LocalContext latest;
        TeamSwitchPolicy::Snapshot checked;
        if (!CaptureAutomatic(latest, checked) ||
            !TeamSwitchPolicy::SameMatch(snapshot.key, checked.key) ||
            s_AutoState.Target(checked, autoEnabled, now) != target)
            return;
        const bool accepted = SwitchTo(latest, target, true);
        s_AutoState.Attempt(now, target);
        if (accepted)
            DllLogger::Log("TEAM:AUTO", "winning-team request submitted; timer/score monitoring continues");
    }

    void PollAutomatic()
    {
        if (!autoEnabled || !TryAcquireSRWLockExclusive(&s_SwitchLock)) return;
        __try
        {
            AutomaticLocked();
        } __finally
        {
            ReleaseSRWLockExclusive(&s_SwitchLock);
        }
    }
} // namespace TeamSwitch
