#include "../../../../Shared/ConfigValidation.h"
#include "InstantReload.h"
#include "memory.h"
#include <Windows.h>
#include "../../utils/DllLogger.h"

#include "features.h"

bool InstantReload::isEnabled = false;
int InstantReload::g_reloadSpeedIndex = 4; // 默认 20.0x

// ── 秒换弹（每帧写 + f4 阈值方案）──────────────────────────────────────
//
// 换弹动画的播放速度字段 = 动画对象 records rec[0]/rec[00] 的 +0x10（float）。
// 该字段有多个写入源（sub_140207740 里 0x207BAC / 0x207E01 两处都写
// [武器组件+0x158]，另有别处写 1.0），hook 任何一个都会被后续写入覆盖，
// 因此采用「每帧写」。每帧写能覆盖所有写入源，等价于 CE 验证有效的「持续写 100」。
//
// 换弹与拉栓在动画对象里的 f4（起始帧）不同（CE 实测）：
//   拉栓（上膛）：f4=333（短，开火后自动）
//   换弹（装弹匣+收尾）：f4=333→1000（主体）→3167/3168（收尾，换弹独有）
// 换弹的「收尾段」（f4 较大）是拉栓没有的，用它做阈值即可「只加速换弹、
// 不碰拉栓」，避免把拉栓也加速成连射（会被服务器踢）。
//
// 门控（实测 f4 值：射击 200 / 换弹 1433·2000 / 武器空闲 33·67 / 角色空闲 4100）：
//   - 武器动画对象：f4 > 1000（换弹）→ 加速；射击 200 / 空闲 33·67 / 拉栓不加速。
//   - 角色动画对象：1000 < f4 < 3500（换弹）→ 加速；
//     排除射击 200（否则射速异常被服务器判定断线）、空闲 4100（否则破坏状态机）。
//
// 解析链（本地玩家武器）：
//   武器组件(ammo holder) = [[[LOCAL_PLAYER_BASE]+0x308]+0x140]+0x8
//   武器实体              = [武器组件+0x8]
//   武器动画对象          = [武器实体+0x180]
//   records               = [武器动画对象+0x38]
//
// 解析链（本地玩家角色）：
//   player   = [LOCAL_PLAYER_BASE + 0x300]（观战则走 bc48 路径）
//   角色动画对象 = player 组件表里 c28∈[20,200) 的那个（实测 c28=25）
//   records  = [角色动画对象+0x38]
//
//   f4  = [records+4]（起始帧）；speed = [records+0x10]（播放速度）

static constexpr float kNormalSpeed = 1.0f; // 正常倍率

// 武器动画对象：f4 > 1000 = 换弹。射击 200 / 空闲 33·67 / 拉栓（<1000）不加速。
static constexpr float kWeaponReloadMinF4 = 1000.0f;
// 角色动画对象：实测 f4 = 射击 200、换弹 1433（手枪）/ 2000（LUX AETERNA）、
// 空闲 4100、手雷投掷 1168/1300、榴弹发射 1634（0x44CC2000）。下限取 1000 覆盖
// 多种换弹且排除射击 200；上限 3500 排除空闲 4100。
// 手雷投掷（f4≈1168/1300，区间 [1000,1400)）单独限速 x50——投掷动画加速过猛会
// 导致投掷物生成时序错乱、手雷扔不出去。加速射击→射速异常→服务器 cadence 检测
// 判定断线；加速空闲→破坏动画状态机→换弹失效。
// 注意：榴弹发射（f4=1634）与换弹（1433/2000）帧值交错，暂随换弹走完整倍率。
static constexpr float kCharReloadMinF4 = 1000.0f;
static constexpr float kCharReloadMaxF4 = 3500.0f;
static constexpr float kThrowF4Max = 1400.0f; // 手雷投掷区间上限（1168/1300 < 1400，< 换弹 1433）
static constexpr float kThrowMaxSpeed = 50.0f; // 手雷投掷加速上限（用户实测 x50 安全）
static constexpr float kGrenadeMaxSpeed = 200.0f; // 榴弹发射加速上限（用户实测 x200 安全）

// 解析「本地玩家武器动画对象」的 records 数组地址。失败返回 0（安全跳过）。
static uintptr_t ResolveWeaponAnimRecords()
{
    uintptr_t lb = 0, playerEntity = 0, weaponComp = 0, weaponMgr = 0;
    uintptr_t currentWeapon = 0, wEntity = 0, animObj = 0, records = 0;

    const uintptr_t lpBase = Memory::ResolveAddress(LOCAL_PLAYER_BASE);
    const uintptr_t moduleBase = Memory::GetModuleBase(GAME_MODULE);

    if (lpBase && Memory::SafeReadPtr(lpBase, lb) && lb && moduleBase)
    {
        using GetLocalPlayerFn = uintptr_t(__fastcall *)(uintptr_t);
        playerEntity =
                reinterpret_cast<GetLocalPlayerFn>(moduleBase + 0x2A51C0)(lb);
        if (playerEntity)
        {
            using GetComponentFn = uintptr_t(__fastcall *)(uintptr_t, int32_t);
            weaponComp = reinterpret_cast<GetComponentFn>(moduleBase + 0x0DC6E0)(
                playerEntity, 0x1CA2201D);
            if (weaponComp && Memory::SafeReadPtr(weaponComp + 0x188, weaponMgr) &&
                weaponMgr)
            {
                // 当前武器 = sub_1407BD260(武器管理器)：优先返回 [0xE8]，为空时遍历
                // 槽位（[+0x174+i] 标志 → [+0x140] 列表）。直接读 [+0xE8] 在副武器/
                // 切枪后可能为空，必须调函数走完整逻辑。
                using GetCurrentWeaponFn = uintptr_t(__fastcall *)(uintptr_t);
                currentWeapon = reinterpret_cast<GetCurrentWeaponFn>(
                    moduleBase + 0x7BD260)(weaponMgr);
                if (currentWeapon &&
                    Memory::SafeReadPtr(currentWeapon + 0x8, wEntity) && wEntity &&
                    Memory::SafeReadPtr(wEntity + 0x180, animObj) && animObj &&
                    Memory::SafeReadPtr(animObj + 0x38, records) && records)
                    return records;
            }
        }
    }

#ifndef NDEBUG
    // 调试：输出各环地址，定位断在哪一步。
    static uintptr_t s_lastSig = 0;
    const uintptr_t sig = lb ^ (playerEntity * 33) ^ (weaponComp * 131) ^
                          (weaponMgr * 7) ^ (currentWeapon * 257);
    if (sig != s_lastSig)
    {
        s_lastSig = sig;
        char dbg[320];
        wsprintfA(dbg,
                  "[InstantReload] wdbg lb=%p player=%p wcomp=%p wmgr=%p cw=%p "
                  "wEnt=%p anim=%p rec=%p\n",
                  (void *) lb, (void *) playerEntity, (void *) weaponComp,
                  (void *) weaponMgr, (void *) currentWeapon, (void *) wEntity,
                  (void *) animObj, (void *) records);
        DllLogger::Log("InstantReload", dbg);
    }
#endif
    return 0;
}

// 解析「本地玩家角色动画对象」的 records 数组地址。失败返回 0（安全跳过）。
//
// 换弹动画分两段（两者都要加速才能「瞬间换弹 + 无收尾」）：
//   1) 武器动画对象：装弹匣收尾（f4=3167）
//   2) 角色动画对象 rec[0]：举枪收尾身体动作（f4=3168）
//
// 解析链：
//   player   = [LOCAL_PLAYER_BASE + 0x300]；若为 0（观战）则走观战路径：
//              bc48=[SPECTATOR_BASE]、idx=[bc48+0x15C8]、arr=[bc48+0x1F18]、
//              player=[arr + 8*idx]
//   组件表    = [player+0x160]..[player+0x168]
//   角色动画对象 = 遍历组件找 c28∈[20,200) 的那个（实测 c28=25）
//   records   = [角色动画对象+0x38]
static uintptr_t ResolveCharacterAnimRecords()
{
    uintptr_t lb = 0, player = 0;
    // LOCAL_PLAYER_BASE 通过 AOB 匹配 + RIP 相对偏移解析，不写死 0x1CFA6B8。
    const uintptr_t lpBase = Memory::ResolveAddress(LOCAL_PLAYER_BASE);
    if (!lpBase || !Memory::SafeReadPtr(lpBase, lb) || !lb)
        return 0;

    // player 实体：优先 [lb+0x300]；观战时该字段为空，改走观战路径。
    // SPECTATOR_BASE 通过 AOB 匹配 + RIP 相对偏移解析，不写死 0x1CFBC48。
    if (!Memory::SafeReadPtr(lb + 0x300, player) || !player)
    {
        uintptr_t bc48 = 0;
        const uintptr_t spectatorBase = Memory::ResolveAddress(SPECTATOR_BASE);
        if (!spectatorBase || !Memory::SafeReadPtr(spectatorBase, bc48) || !bc48)
            return 0;
        uint32_t idx = 0;
        if (!Memory::SafeReadInt(bc48 + 0x15C8, idx) || (int32_t) idx < 0)
            return 0;
        uintptr_t arr = 0, arrEnd = 0;
        if (!Memory::SafeReadPtr(bc48 + 0x1F18, arr) || !arr)
            return 0;
        if (!Memory::SafeReadPtr(bc48 + 0x1F20, arrEnd) || !arrEnd)
            return 0;
        if ((int64_t) idx >= (int64_t) ((arrEnd - arr) >> 3))
            return 0;
        if (!Memory::SafeReadPtr(arr + 8ull * idx, player) || !player)
            return 0;
    }

    // 遍历组件表，找 c28∈[20,200) 的角色动画对象。
    uintptr_t ls = 0, le = 0;
    if (!Memory::SafeReadPtr(player + 0x160, ls) || !ls)
        return 0;
    if (!Memory::SafeReadPtr(player + 0x168, le) || !le || le <= ls)
        return 0;
    const uintptr_t count = (le - ls) / 8;
    if (count > 64)
        return 0;
    for (uintptr_t i = 0; i < count; ++i)
    {
        uintptr_t comp = 0;
        if (!Memory::SafeReadPtr(ls + 8 * i, comp) || !comp)
            continue;
        uint32_t c28 = 0;
        if (!Memory::SafeReadInt(comp + 0x28, c28))
            continue;
        if (c28 >= 20 && c28 < 200)
        {
            uintptr_t records = 0;
            if (Memory::SafeReadPtr(comp + 0x38, records) && records)
                return records;
        }
    }
    return 0;
}

void InstantReload::Install()
{
    isEnabled = true;
}

void InstantReload::Uninstall()
{
    isEnabled = false;
    // 无条件还原两个动画对象速度到 1.0，避免关闭后残留 100x。
    if (const uintptr_t records = ResolveWeaponAnimRecords())
        Memory::WriteFloat(records + 0x10, kNormalSpeed);
    if (const uintptr_t records = ResolveCharacterAnimRecords())
        Memory::WriteFloat(records + 0x10, kNormalSpeed);
}

bool InstantReload::Run()
{
    if (!isEnabled)
        return false;

    const uintptr_t weaponRecords = ResolveWeaponAnimRecords();
    const uintptr_t charRecords = ResolveCharacterAnimRecords();
    if (!weaponRecords && !charRecords)
        return false;

    // 读两个动画对象的 f4，用于判断「榴弹发射」（武器/角色动画帧值同步，如 1634）。
    float weaponF4 = 0.0f, charF4 = 0.0f;
    const bool haveWeaponF4 =
            weaponRecords && Memory::SafeReadFloat(weaponRecords + 4, weaponF4);
    const bool haveCharF4 =
            charRecords && Memory::SafeReadFloat(charRecords + 4, charF4);
    // 榴弹发射：weaponF4 与 charF4 同步（差 < 1）；换弹时两段动画错开、不同步。
    const bool synchronized = haveWeaponF4 && haveCharF4 &&
                              (weaponF4 - charF4 > -1.0f &&
                               weaponF4 - charF4 < 1.0f);

    // 武器动画对象：f4 > 1000（换弹收尾 3167 / 榴弹发射 1634）才加速；其余交给游戏。
    if (weaponRecords && haveWeaponF4)
    {
#ifndef NDEBUG
        union
        {
            float f;
            unsigned int u;
        } fb;
        fb.f = weaponF4;
        static unsigned int s_lastWeaponF4 = 0xFFFFFFFFu;
        if (fb.u != s_lastWeaponF4)
        {
            s_lastWeaponF4 = fb.u;
            char dbg[128];
            wsprintfA(dbg, "[InstantReload] weaponRec=%p weaponF4=0x%08X\n",
                      (void *) weaponRecords, fb.u);
            DllLogger::Log("InstantReload", dbg);
        }
#endif
        if (weaponF4 > kWeaponReloadMinF4)
        {
            float speed = kReloadSpeedPresets[ConfigValidation::ReloadIndex(g_reloadSpeedIndex)];
            if (synchronized && speed > kGrenadeMaxSpeed)
                speed = kGrenadeMaxSpeed; // 榴弹发射限速 x200
            if (!Memory::WriteFloat(weaponRecords + 0x10, speed))return false;
        }
    }

    // 角色动画对象：换弹/投掷物（射击 200、空闲 4100 不写）。
    if (charRecords && haveCharF4)
    {
#ifndef NDEBUG
        union
        {
            float f;
            unsigned int u;
        } fb;
        fb.f = charF4;
        static unsigned int s_lastCharF4 = 0xFFFFFFFFu;
        if (fb.u != s_lastCharF4)
        {
            s_lastCharF4 = fb.u;
            char dbg[128];
            wsprintfA(dbg, "[InstantReload] charRec=%p charF4=0x%08X\n",
                      (void *) charRecords, fb.u);
            DllLogger::Log("InstantReload", dbg);
        }
#endif
        if (charF4 > kCharReloadMinF4 && charF4 < kCharReloadMaxF4)
        {
            float speed = kReloadSpeedPresets[ConfigValidation::ReloadIndex(g_reloadSpeedIndex)];
            if (charF4 < kThrowF4Max)
            {
                // 手雷投掷限速 x50。
                if (speed > kThrowMaxSpeed)
                    speed = kThrowMaxSpeed;
            } else if (synchronized)
            {
                // 榴弹发射限速 x200。
                if (speed > kGrenadeMaxSpeed)
                    speed = kGrenadeMaxSpeed;
            }
            // 否则换弹：完整倍率。
            if (!Memory::WriteFloat(charRecords + 0x10, speed))return false;
        }
    }

    return true;
}
