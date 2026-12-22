#include "features.h"
#include "features/common/GlobalChat.h"
#include "features/misc/CorePropertiesModifier.h"
#include "MenuInputGate.h"
#include "memory.h"
#include "utils/DllLogger.h"

#include "features/rage/Accuracy.h"
#include "features/legit/Aimbot.h"
#include "features/misc/AntiCrash.h"
#include "features/misc/AntiFreeze.h"
#include "features/misc/Assassination.h"
#include "features/legit/AutoTrigger.h"
#include "features/misc/BattlePass.h"
#include "features/common/Bones.h"
#include "features/misc/BotLobby.h"
#include "features/rage/Crash.h"
#include "features/rage/DoubleTap.h"
#include "features/visuals/ESP.h"
#include "features/misc/FastMovement.h"
#include "features/misc/FastRespawn.h"
#include "features/rage/Ghost.h"
#include "features/rage/InfiniteAmmo.h"
#include "features/misc/Respawn.h"
#include "features/misc/Revive.h"
#include "features/misc/UnlockCoreSlot.h"
#include "features/misc/UnlimitedArmor.h"

namespace FastMovement
{
    // Internal result-aware controller; the public void wrappers remain unchanged.
    void UpdateRequestedState(bool requested, float configured);
}

#include "features/misc/FlyHack.h"
#include "features/misc/NoClip.h"
#include "features/rage/Spinbot.h"
#include "features/misc/TeamSwitch.h"
#include "features/misc/UnderMap.h"
#include "features/rage/NoPump.h"
#include "features/rage/InstantReload.h"
#include "features/common/ObstacleDetection.h"
#include "features/common/Players.h"
#include "features/visuals/Radar.h"
#include "features/rage/RapidFire.h"
#include "features/rage/Recoilless.h"
#include "features/rage/SilentAimbot.h"
#include "features/rage/ChangeBullet.h"
#include "features/misc/EndEvents.h"
#include "features/misc/UnlockItems.h"
#include "features/misc/ZombieEvent.h"
#include "features/misc/SpeedHack.h"
#include "features/rage/TeleportToHead.h"
#include "features/visuals/ThermalVision.h"
#include "features/visuals/ThirdPerson.h"
#include "features/misc/VIP.h"
#include "features/visuals/Wallhack.h"
#include "features/visuals/Chams.h"
#include "features/visuals/EspPreview.h"
#include "features/visuals/EspScene.h"
#include "menu.h"

// =============================================================================
// Runtime-resolved base offsets — set by InitFeatureOffsets()
// =============================================================================
uintptr_t g_MouseEventOffset = 0;
uintptr_t g_KeyInsertOffset = 0;
uintptr_t g_KeySpaceOffset = 0;
uintptr_t g_LocalPlayerBaseOffset = 0;
uintptr_t g_CampaignBaseOffset = 0x00;
uintptr_t g_SpectatorBaseOffset = 0;
uintptr_t g_MoverBaseOffset = 0;
uintptr_t g_MultiPlayerBaseOffset = 0;
uintptr_t g_CoreBaseOffset = 0;
uintptr_t g_BulletTraceManagerOffset = 0;
uintptr_t g_GameObjOffset = 0;
uintptr_t g_GameSessionOffset = 0;

// =============================================================================
// Expression string buffers — one global char[] per expression so their
// addresses are compile-time constants (required by memory.cpp's constexpr
// InitAddressCache).  Populated by InitFeatureOffsets().
// =============================================================================

// 6 base-address expression buffers
char g_MouseEventExpr[128] = {};
char g_KeyInsertExpr[128] = {};
char g_KeySpaceExpr[128] = {};
char g_LocalPlayerBaseExpr[128] = {};
char g_CampaignBaseExpr[128] = {};
char g_SpectatorBaseExpr[128] = {};
char g_MoverBaseExpr[128] = {};
char g_MultiPlayerBaseExpr[128] = {};
char g_CoreBaseExpr[128] = {};
char g_BulletTraceManagerExpr[128] = {};
char g_GameObjExpr[128] = {};
char g_GameSessionExpr[128] = {};

// Composite expression buffers
char g_HealthExpr[256] = {};
char g_MouseLeftButtonStatusExpr[256] = {};
char g_MouseRightButtonStatusExpr[256] = {};
char g_PrimaryCurrentAmmo1Expr[256] = {};
char g_PrimaryCurrentAmmo2Expr[256] = {};
char g_PrimaryTotalAmmo1Expr[256] = {};
char g_PrimaryTotalAmmo2Expr[256] = {};
char g_SecondaryCurrentAmmo1Expr[256] = {};
char g_SecondaryCurrentAmmo2Expr[256] = {};
char g_SecondaryTotalAmmo1Expr[256] = {};
char g_SecondaryTotalAmmo2Expr[256] = {};
char g_FlashBang1Expr[256] = {};
char g_FlashBang2Expr[256] = {};
char g_ConcussionGrenade1Expr[256] = {};
char g_ConcussionGrenade2Expr[256] = {};
char g_ImpactGrenade1Expr[256] = {};
char g_ImpactGrenade2Expr[256] = {};
char g_StickyMine1Expr[256] = {};
char g_StickyMine2Expr[256] = {};
char g_CoreHighPowerExpr[256] = {};
char g_CoreHairTriggerExpr[256] = {};
char g_CoreApExpr[256] = {};
char g_CoreScorcherDamageExpr[256] = {};
char g_CoreScorcherKeepTimeExpr[256] = {};
char g_CoreSixthSenseRangeExpr[256] = {};
char g_CoreSeerKeepTimeExpr[256] = {};
char g_CoreSeerColdTimeExpr[256] = {};
char g_EnemyListExpr[256] = {};
char g_ViewMatrixExpr[256] = {};
char g_LocalPlayerPositionExpr[256] = {};
char g_FpsYawExpr[256] = {};
char g_FpsPitchExpr[256] = {};
char g_TeamFriendExpr[256] = {};
char g_CrosshairStateExpr[256] = {};
char g_FireStateExpr[256] = {};
char g_FOVExpr[256] = {};

// Helper: extract RIP-relative target address and return its offset from module
// base.
static uintptr_t ExtractRipRelativeOffset(const uintptr_t matchAddr,
                                          const int instrLen,
                                          const int dispatchOffset)
{
    const int32_t dispatch =
            *reinterpret_cast<const int32_t *>(matchAddr + dispatchOffset);
    const uintptr_t targetAddr =
            matchAddr + static_cast<uintptr_t>(instrLen) +
            static_cast<uintptr_t>(static_cast<int64_t>(dispatch));
    const uintptr_t moduleBase = Memory::GetModuleBase(GAME_MODULE);
    return targetAddr - moduleBase;
}

// FindPattern + ExtractRipRelativeOffset combined
static void ResolveRipOffset(uintptr_t &outOffset, const BYTE *pattern,
                             const char *mask, const int instrLen,
                             const int dispatchOffset)
{
    if (const uintptr_t addr = Memory::FindPattern(
        GAME_MODULE, pattern, mask))
        outOffset = ExtractRipRelativeOffset(addr, instrLen, dispatchOffset);
}

// Manual hex conversion — avoids printf format-specifier warnings
static void HexToStr(char *dst, uintptr_t value)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    char tmp[17]; // max 16 nibbles for 64-bit + null
    int pos = 0;
    do
    {
        tmp[pos++] = kHex[value & 0xF];
        value >>= 4;
    } while (value != 0);
    // tmp is reversed — write back in correct order
    while (pos > 0)
        *dst++ = tmp[--pos];
    *dst = '\0';
}

// Concatenate base + chain into buf without printf
static void BuildExpr(char *buf, const size_t bufSize, const char *base,
                      const char *chain)
{
    const size_t bLen = strlen(base);
    const size_t cLen = strlen(chain);
    const size_t total = (bLen + cLen < bufSize) ? (bLen + cLen) : (bufSize - 1);
    memcpy(buf, base, bLen);
    memcpy(buf + bLen, chain, total - bLen);
    buf[total] = '\0';
}

// Build "ModuleName+OFFSET" into buf without printf
static void BuildBaseExpr(char *buf, size_t bufSize, const char *module,
                          const uintptr_t offset)
{
    const size_t mLen = strlen(module);
    const size_t copyLen =
            (mLen + 1 < bufSize) ? mLen : (bufSize > 0 ? bufSize - 1 : 0);
    memcpy(buf, module, copyLen);
    buf += copyLen;
    bufSize = (copyLen < bufSize) ? (bufSize - copyLen) : 0;
    if (bufSize > 1)
    {
        *buf++ = '+';
        bufSize--;
    }
    HexToStr(buf, offset);
}

void InitFeatureOffsets()
{
    ResolveRipOffset(g_MouseEventOffset, GAME_MOUSE_EVENT_PATTERN,
                     GAME_MOUSE_EVENT_MASK, 7, 3);
    ResolveRipOffset(g_KeyInsertOffset, KEY_INSERT_PATTERN, KEY_INSERT_MASK, 7,
                     2);
    ResolveRipOffset(g_KeySpaceOffset, KEY_SPACE_PATTERN, KEY_SPACE_MASK, 7, 2);
    ResolveRipOffset(g_LocalPlayerBaseOffset, LOCAL_PLAYER_BASE_PATTERN,
                     LOCAL_PLAYER_BASE_MASK, 7, 3);
    // Clear the new campaign expression on a failed/repeated initialization;
    // never let an unresolved scan produce GAME_MODULE+0 as a usable root.
    g_CampaignBaseOffset = 0x00;
    g_CampaignBaseExpr[0] = '\0';
    ResolveRipOffset(g_CampaignBaseOffset, CAMPAIGN_BASE_PATTERN,
                     CAMPAIGN_BASE_MASK, 7, 3);
    ResolveRipOffset(g_SpectatorBaseOffset, SPECTATOR_BASE_PATTERN,
                     SPECTATOR_BASE_MASK, 7, 3);
    ResolveRipOffset(g_MoverBaseOffset, MOVER_BASE_PATTERN, MOVER_BASE_MASK, 7,
                     3);
    ResolveRipOffset(g_MultiPlayerBaseOffset, MULTI_PLAYER_BASE_PATTERN,
                     MULTI_PLAYER_BASE_MASK, 7, 3);
    ResolveRipOffset(g_CoreBaseOffset, CORE_BASE_PATTERN, CORE_BASE_MASK, 7, 3);
    ResolveRipOffset(g_BulletTraceManagerOffset, BULLET_TRACE_MANAGER_PATTERN,
                     BULLET_TRACE_MANAGER_MASK, 7, 3);
    ResolveRipOffset(g_GameObjOffset, GAME_OBJ_PATTERN, GAME_OBJ_MASK, 7, 3);
    ResolveRipOffset(g_GameSessionOffset, GAME_SESSION_PATTERN, GAME_SESSION_MASK,
                     7, 3);

    BuildBaseExpr(g_MouseEventExpr, sizeof(g_MouseEventExpr), GAME_MODULE,
                  g_MouseEventOffset);
    BuildBaseExpr(g_KeyInsertExpr, sizeof(g_KeyInsertExpr), GAME_MODULE,
                  g_KeyInsertOffset);
    BuildBaseExpr(g_KeySpaceExpr, sizeof(g_KeySpaceExpr), GAME_MODULE,
                  g_KeySpaceOffset);
    BuildBaseExpr(g_LocalPlayerBaseExpr, sizeof(g_LocalPlayerBaseExpr),
                  GAME_MODULE, g_LocalPlayerBaseOffset);
    if (g_CampaignBaseOffset != 0x00)
        BuildBaseExpr(g_CampaignBaseExpr, sizeof(g_CampaignBaseExpr),
                      GAME_MODULE, g_CampaignBaseOffset);
    BuildBaseExpr(g_SpectatorBaseExpr, sizeof(g_SpectatorBaseExpr),
                  GAME_MODULE, g_SpectatorBaseOffset);
    BuildBaseExpr(g_MoverBaseExpr, sizeof(g_MoverBaseExpr), GAME_MODULE,
                  g_MoverBaseOffset);
    BuildBaseExpr(g_MultiPlayerBaseExpr, sizeof(g_MultiPlayerBaseExpr),
                  GAME_MODULE, g_MultiPlayerBaseOffset);
    BuildBaseExpr(g_CoreBaseExpr, sizeof(g_CoreBaseExpr), GAME_MODULE,
                  g_CoreBaseOffset);
    BuildBaseExpr(g_BulletTraceManagerExpr, sizeof(g_BulletTraceManagerExpr),
                  GAME_MODULE, g_BulletTraceManagerOffset);
    BuildBaseExpr(g_GameObjExpr, sizeof(g_GameObjExpr), GAME_MODULE,
                  g_GameObjOffset);
    BuildBaseExpr(g_GameSessionExpr, sizeof(g_GameSessionExpr), GAME_MODULE,
                  g_GameSessionOffset);

    BuildExpr(g_HealthExpr, sizeof(g_HealthExpr), g_LocalPlayerBaseExpr,
              "->0x308->0x90->0x1A8->0x28");
    BuildExpr(g_MouseLeftButtonStatusExpr, sizeof(g_MouseLeftButtonStatusExpr),
              g_MouseEventExpr, "->0x268");
    BuildExpr(g_MouseRightButtonStatusExpr, sizeof(g_MouseRightButtonStatusExpr),
              g_MouseEventExpr, "->0x278");
    BuildExpr(g_PrimaryCurrentAmmo1Expr, sizeof(g_PrimaryCurrentAmmo1Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x140->0x8->0x70->0x0");
    BuildExpr(g_PrimaryCurrentAmmo2Expr, sizeof(g_PrimaryCurrentAmmo2Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x140->0x8->0x68");
    BuildExpr(g_PrimaryTotalAmmo1Expr, sizeof(g_PrimaryTotalAmmo1Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x140->0x8->0x80->0x0");
    BuildExpr(g_PrimaryTotalAmmo2Expr, sizeof(g_PrimaryTotalAmmo2Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x140->0x8->0x78");
    BuildExpr(g_SecondaryCurrentAmmo1Expr, sizeof(g_SecondaryCurrentAmmo1Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x140->0x28->0x70->0x0");
    BuildExpr(g_SecondaryCurrentAmmo2Expr, sizeof(g_SecondaryCurrentAmmo2Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x140->0x28->0x68");
    BuildExpr(g_SecondaryTotalAmmo1Expr, sizeof(g_SecondaryTotalAmmo1Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x140->0x28->0x80->0x0");
    BuildExpr(g_SecondaryTotalAmmo2Expr, sizeof(g_SecondaryTotalAmmo2Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x140->0x28->0x78");
    BuildExpr(g_FlashBang1Expr, sizeof(g_FlashBang1Expr), g_LocalPlayerBaseExpr,
              "->0x308->0x1B8->0x300->0x140");
    BuildExpr(g_FlashBang2Expr, sizeof(g_FlashBang2Expr), g_LocalPlayerBaseExpr,
              "->0x308->0x1B8->0xE0");
    BuildExpr(g_ConcussionGrenade1Expr, sizeof(g_ConcussionGrenade1Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x1B8->0x40->0x0");
    BuildExpr(g_ConcussionGrenade2Expr, sizeof(g_ConcussionGrenade2Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x1B8->0x38");
    BuildExpr(g_ImpactGrenade1Expr, sizeof(g_ImpactGrenade1Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x1B8->0x50->0x68");
    BuildExpr(g_ImpactGrenade2Expr, sizeof(g_ImpactGrenade2Expr),
              g_LocalPlayerBaseExpr, "->0x308->0x1B8->0x118");
    BuildExpr(g_StickyMine1Expr, sizeof(g_StickyMine1Expr), g_LocalPlayerBaseExpr,
              "->0x308->0x1B8->0x158->0x0");
    BuildExpr(g_StickyMine2Expr, sizeof(g_StickyMine2Expr), g_LocalPlayerBaseExpr,
              "->0x308->0x1B8->0x150");
    BuildExpr(g_CoreHighPowerExpr, sizeof(g_CoreHighPowerExpr), g_CoreBaseExpr,
              "->0x380->0xF30");
    BuildExpr(g_CoreHairTriggerExpr, sizeof(g_CoreHairTriggerExpr),
              g_CoreBaseExpr, "->0x380->0xEB8");
    BuildExpr(g_CoreApExpr, sizeof(g_CoreApExpr), g_CoreBaseExpr,
              "->0x380->0xE40");
    BuildExpr(g_CoreScorcherDamageExpr, sizeof(g_CoreScorcherDamageExpr),
              g_CoreBaseExpr, "->0x380->0x750");
    BuildExpr(g_CoreScorcherKeepTimeExpr, sizeof(g_CoreScorcherKeepTimeExpr),
              g_CoreBaseExpr, "->0x380->0x754");
    BuildExpr(g_CoreSixthSenseRangeExpr, sizeof(g_CoreSixthSenseRangeExpr),
              g_CoreBaseExpr, "->0x380->0x2E8");
    BuildExpr(g_CoreSeerKeepTimeExpr, sizeof(g_CoreSeerKeepTimeExpr),
              g_CoreBaseExpr, "->0x380->0x558");
    BuildExpr(g_CoreSeerColdTimeExpr, sizeof(g_CoreSeerColdTimeExpr),
              g_CoreBaseExpr, "->0x380->0x55C");
    BuildExpr(g_EnemyListExpr, sizeof(g_EnemyListExpr), g_MultiPlayerBaseExpr,
              "->0x60->0x338");
    BuildExpr(g_ViewMatrixExpr, sizeof(g_ViewMatrixExpr), g_LocalPlayerBaseExpr,
              "->0x308->0x90->0xB8->0x118->0x190->0x144");
    BuildExpr(g_LocalPlayerPositionExpr, sizeof(g_LocalPlayerPositionExpr),
              g_LocalPlayerBaseExpr, "->0x308->0x90->0x160->0x48->0x8->0x58");
    BuildExpr(g_FpsYawExpr, sizeof(g_FpsYawExpr), g_LocalPlayerBaseExpr,
              "->0x308->0x90->0x6C");
    BuildExpr(g_FpsPitchExpr, sizeof(g_FpsPitchExpr), g_LocalPlayerBaseExpr,
              "->0x308->0x90->0x160->0x38->0x630");
    BuildExpr(g_TeamFriendExpr, sizeof(g_TeamFriendExpr), g_LocalPlayerBaseExpr,
              "->0x308->0x90->0xA0");
    BuildExpr(g_CrosshairStateExpr, sizeof(g_CrosshairStateExpr), g_GameObjExpr,
              "->0x6FC");
    BuildExpr(g_FireStateExpr, sizeof(g_FireStateExpr), g_GameObjExpr,
              "->0x2F0->0x27A");
    BuildExpr(g_FOVExpr, sizeof(g_FOVExpr), g_LocalPlayerBaseExpr,
              "->0x308->0x90->0xB8->0x118->0x190->0x98");
}

// 文件级 static（非 magic static），避免 manual-map 注入下多线程 TLS guard 未初始化崩溃
static PlayerInfo g_players[128];

constexpr uint64_t MOD = 0x100000000ULL;

constexpr uint64_t mod_inv_const(uint64_t a)
{
    uint64_t t = 0, new_t = 1;
    uint64_t r = MOD, new_r = a;
    while (new_r != 0)
    {
        const uint64_t q = r / new_r;
        uint64_t tmp = new_t;
        new_t = t - q * new_t;
        t = tmp;
        tmp = new_r;
        new_r = r - q * new_r;
        r = tmp;
    }
    return (t >= MOD) ? t + MOD : t;
}

constexpr uint64_t MASK1 = 55055517ULL;
constexpr uint64_t MASK2 = 909146845ULL;

constexpr uint64_t INV1 = mod_inv_const(MASK1);
constexpr uint64_t INV2 = mod_inv_const(MASK2);

uint32_t CryptAmmo(uint32_t v, AmmoSlot slot, AmmoOp op)
{
    constexpr uint64_t TABLE[2][2] = {
        {MASK1, INV1}, // SLOT1: ENC, DEC
        {MASK2, INV2} // SLOT2: ENC, DEC
    };

    const uint64_t mul = TABLE[slot][op];
    return static_cast<uint32_t>((static_cast<uint64_t>(v) * mul) &
                                 0xFFFFFFFFULL);
}

bool isInfiniteHealth = false;
bool isInfiniteAmmo = false;
bool isChangeBullet = false;
bool isRapidFire = false;
bool isCustomFireRate = false;
bool isAimbot = true;
bool isSilentAimbot = true;
bool isAutoTrigger = false;
bool isDoubleTap = false;
bool isUnlockCoreSlot = false;
bool isUnlimitedArmor = false;
bool isESP = true;
bool isBotRoom = false;
bool isGhost = false;
bool isTeleportToHead = false;
bool isShowEnemy = true;
bool isShowFriend = true;
bool isShowArrow = true;
bool isShowDistance = true;
bool isShowPlayerNickname = false;
bool isShowPlayerDogTag = false;
bool isShowPlayerPosition = false;
bool isShowPlayerHealth = true;
bool isArrowOnFriend = false;
bool isDirectionIndicator = true;
bool isCornerBox = true;
bool isBox3D = false;
bool isBattlePass = false;
bool isEndEvents = false;
bool isUnlockItems = false;
bool isVIP = false;
bool isAssassination = false;
bool isRadar = true;
bool isAccuracy = true;
bool isFastMovement = false;
bool isRecoilless = true;
bool isFastRespawn = true;
bool isRespawn = true;
bool isRevive = false;
int crashMode = 0; // 0=Off, 1=GlobalCrash, 2=GlobalDisconnect
bool isAntiCrash = true;
bool isAntiFreeze = true;
bool isSpeedHack = false;
float speedHackMultiplier = 1.0f;
bool isThermalVision = false;
bool isThirdPerson = false;
bool isWallhack = false;
bool isChams = false;
bool isFlyHack = false;
bool isNoClip = false;
bool isUnderMap = false;
bool isNoPump = false;
bool isInstantReload = false;
bool isSpinbot = false;

// Global player cache — updated by GetPlayers() each frame
uintptr_t g_allPlayerActiveAddrs[32] = {};
uint32_t g_allPlayerActiveTeams[32] = {};
int g_allPlayerActiveCount = 0;

template<auto On, auto Off>
void Toggle(bool &cur, bool &last)
{
    if (cur != last)
    {
        last = cur;
        cur ? On() : Off();
    }
}

template<auto On, auto Off>
void ToggleChecked(bool requested)
{
    static bool settled = false, applied = false, attempted = false, lastRequest = false;
    static ULONGLONG lastAttempt = 0;
    if (settled && requested == applied) return;
    const ULONGLONG now = GetTickCount64();
    if (attempted && requested == lastRequest && now - lastAttempt < 1000) return;
    attempted = true;
    lastRequest = requested;
    lastAttempt = now;
    settled = requested ? On() : Off();
    if (settled) applied = requested;
    // Failure never changes the UI's desired value or consumes its transition.
}

#define FEATURE(name)                                                          \
  static bool _##name{};                                                       \
  Toggle<name::Install, name::Uninstall>(is##name, _##name)

namespace Features
{
    void FeaturesByMemory()
    {
        GlobalChat::Tick();
        SkeletonReadBatchScope skeletonBatch;
        PlayerReadBatchScope playerBatch;
        // Automatic tracking resumes after a manual switch's short grace.
        TeamSwitch::PollAutomatic();

        Aimbot::isEnabled = isAimbot;
        SilentAimbot::isEnabled = isSilentAimbot;
        TeleportToHead::isEnabled = isTeleportToHead;
        Ghost::isEnabled = isGhost;

        if (isAimbot && !MenuInputGate::IsBlocking())
        {
            Aimbot::Run();
            Aimbot::DrawAimLine();
        } else
            Aimbot::UninstallPitchHook();

        // Automatic features do not consume menu mouse/keyboard input.
        if (isSilentAimbot)
        {
            SilentAimbot::Run();
            SilentAimbot::RenderCrosshair();
            SilentAimbot::DrawAimLine();
        }

        // Native target classification drives AutoTrigger on the game thread.
        // This path only publishes desired state/heartbeat; no target-based hook churn.
        AutoTrigger::Run();
        DoubleTap::Run();

        // The ESP preview window also needs the local skeleton that ESP::Render captures.
        if (isESP || EspPreview::IsOpen())
            ESP::Render();

        if (isInfiniteAmmo)
            InfiniteAmmo::Run();

        if (isInfiniteHealth)
        {
            if (const uintptr_t addr = Memory::ResolveAddress(HEALTH_EXPR))
            {
                Memory::WriteFloat(addr, static_cast<float>(INT32_MAX));
            }
        }

        // Respawn 的血量阈值重生由 Run() 每帧轮询健康值并置触发标志，
        // RespawnThreadProc 线程消费该标志触发复活。此处按其它 feature 的惯例
        // 显式挂载 Run()（否则 Run 从不执行，血量触发永不生效）。
        if (isRespawn)
            Respawn::Run();

        // Publish controls and consume UI commands; the update hook sends on the game thread.
        Revive::Run();

        SpeedHack::SetConfig(isSpeedHack, speedHackMultiplier);

        // FlyHack（飞天）：改碰撞体尺寸字段（+0xD0/+0xE0）+ 按空格/Ctrl 升降。
        if (isFlyHack)
            FlyHack::Run();

        // NoClip（无碰撞/穿墙）：每帧校验 hit-fraction 判断处的 patch 是否被还原
        // （防热更新/代码重载），若被还原则重新写入。
        if (isNoClip)
            NoClip::Run();

        // UnderMap（钻地）：改视角高度常量（+0x8C/+0x90）+ 按 Ctrl 切换地底/正常。
        if (isUnderMap)
            UnderMap::Run();

        // NoPump（无需拉栓）：后台线程扫描堆内存清 "_Pump" 动画名，跳过拉栓。
        if (isNoPump)
            NoPump::Run();

        // InstantReload（秒换弹 + 无拉栓）：hook 写动画速度处，换弹/拉栓动画瞬间播完。
        if (isInstantReload)
            InstantReload::Run();
    }

    void FeaturesByAssembly()
    {
        SkeletonReadBatchScope skeletonBatch;
        PlayerReadBatchScope playerBatch;
        ToggleChecked<InfiniteAmmo::TryInstall, InfiniteAmmo::TryUninstall>(isInfiniteAmmo);
        ToggleChecked<ChangeBullet::TryInstall, ChangeBullet::TryUninstall>(isChangeBullet);

        if (isTeleportToHead && Ghost::isEnabled)
        {
            int count = GetPlayers(g_players, 128);
            TeleportToHead::Run(g_players, count);
        }

        FEATURE(SilentAimbot);
        // 无间隔射击（RapidFire）与自定义射速（CustomFireRate）互斥：自定义射速优先。
        // 若两者同时勾选，禁用无间隔射击的内联 hook——否则 hook 会抢先每帧把动画状态
        // 重置为 3（无间隔），覆盖掉自定义射速线程的射击间隔，导致 delay 不生效。
        static bool _RapidFire = false;
        bool rapidFireOn = isRapidFire && !isCustomFireRate;
        Toggle<RapidFire::Install, RapidFire::Uninstall>(rapidFireOn, _RapidFire);
        static bool _CustomFireRate = false;
        bool customFireRateOn = isRapidFire && isCustomFireRate;
        Toggle<CustomFireRate::Install, CustomFireRate::Uninstall>(customFireRateOn,
                                                                   _CustomFireRate);
        ToggleChecked<AutoTrigger::TryInstall, AutoTrigger::TryUninstall>(isAutoTrigger);
        ToggleChecked<DoubleTap::TryInstall, DoubleTap::TryUninstall>(isDoubleTap);
        ToggleChecked<BotRoom::TryInstall, BotRoom::TryUninstall>(isBotRoom);
        ToggleChecked<UnlockCoreSlot::TryInstall, UnlockCoreSlot::TryUninstall>(isUnlockCoreSlot);
        ToggleChecked<UnlimitedArmor::TryInstall, UnlimitedArmor::TryUninstall>(isUnlimitedArmor);
        FEATURE(Ghost);
        ToggleChecked<BattlePass::TryInstall, BattlePass::TryUninstall>(isBattlePass);
        ToggleChecked<EndEvents::TryInstall, EndEvents::TryUninstall>(isEndEvents);
        UnlockItems::Update(isUnlockItems);
        ZombieEvent::Update(ZombieEvent::allWeaponsEnabled);
        CorePropertiesModifier::Update();
        FEATURE(VIP);
        FEATURE(Assassination);
        FEATURE(Radar);
        FEATURE(Accuracy);
        // Desired UI state is separate from the last confirmed applied state.
        // FastMovement consumes the transaction result and retries failures internally.
        FastMovement::UpdateRequestedState(isFastMovement, FastMovement::speed);
        ToggleChecked<Recoilless::TryInstall, Recoilless::TryUninstall>(isRecoilless);
        FEATURE(FastRespawn);
        FEATURE(Respawn);
        ToggleChecked<Revive::TryInstall, Revive::TryUninstall>(isRevive);
        FEATURE(AntiFreeze);
        FEATURE(AntiCrash);
        ToggleChecked<ThermalVision::TryInstall, ThermalVision::TryUninstall>(isThermalVision);
        ToggleChecked<ThirdPerson::TryInstall, ThirdPerson::TryUninstall>(isThirdPerson);
        Chams::SetOptions(g_ChamsSettings);
        ToggleChecked<Chams::TryInstall, Chams::TryUninstall>(isChams);
        Chams::Tick();
        ToggleChecked<EspScene::TryInstall, EspScene::TryUninstall>(isESP && (g_EspRenderMode == 1 || g_EspStyle.showGrenadeArcs != 0));
        EspScene::Tick();
        Wallhack::SetColor(g_WallhackColor);
        ToggleChecked<Wallhack::TryInstall, Wallhack::TryUninstall>(isWallhack);
        FEATURE(FlyHack);
        FEATURE(NoClip);
        FEATURE(UnderMap);
        FEATURE(NoPump);
        FEATURE(InstantReload);
        Spinbot::SetEnabled(isSpinbot && !MenuInputGate::IsBlocking());
        {
            static int lastCrashMode = 0;
            if (crashMode != lastCrashMode)
            {
                lastCrashMode = crashMode;
                if (crashMode == 0)
                {
                    Crash::SetMode(Crash::Mode::Off);
                    Crash::Uninstall();
                } else
                {
                    Crash::SetMode(static_cast<Crash::Mode>(crashMode));
                    Crash::Install();
                }
            }
        }
    }

    // Preserve the existing exception boundary, but apply it per feature and
    // propagate failure. One failure must not skip every remaining restoration.
    static bool ShutdownVoid(void (*stop)(), const char *name)
    {
        __try
        {
            stop();
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            DllLogger::Log("FEATURE:STOP", name);
            SetLastError(ERROR_UNHANDLED_EXCEPTION);
            return false;
        }
    }

    static bool ShutdownChecked(bool (*stop)(), const char *name)
    {
        __try
        {
            if (stop()) return true;
            DllLogger::Log("FEATURE:STOP", name);
            return false;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            DllLogger::Log("FEATURE:STOP", name);
            SetLastError(ERROR_UNHANDLED_EXCEPTION);
            return false;
        }
    }

    bool TryFeaturesShutdown()
    {
        bool complete = true;
        if (!ShutdownChecked(GlobalChat::TryShutdown, "GlobalChat")) complete = false;
        if (!ShutdownChecked(ChangeBullet::TryUninstall, "ChangeBullet")) complete = false;
        if (!ShutdownChecked(InfiniteAmmo::TryUninstall, "InfiniteAmmo")) complete = false;
        if (!ShutdownVoid(SilentAimbot::Uninstall, "SilentAimbot")) complete = false;
        if (!ShutdownVoid(Ghost::Uninstall, "Ghost")) complete = false;
        if (!ShutdownChecked(AutoTrigger::TryUninstall, "AutoTrigger")) complete = false;
        if (!ShutdownChecked(DoubleTap::TryUninstall, "DoubleTap")) complete = false;
        if (!ShutdownVoid(Crash::Uninstall, "Crash")) complete = false;
        if (!ShutdownChecked(AntiCrash::TryUninstall, "AntiCrash")) complete = false;
        if (!ShutdownVoid(AntiFreeze::Uninstall, "AntiFreeze")) complete = false;
        if (!ShutdownVoid(SpeedHack::Uninstall, "SpeedHack")) complete = false;
        if (!ShutdownChecked(Chams::TryShutdown, "Chams")) complete = false;
        if (!ShutdownChecked(EspScene::TryShutdown, "EspScene")) complete = false;
        if (!ShutdownVoid(EspPreview::Shutdown, "EspPreview")) complete = false;
        if (!ShutdownChecked(ThirdPerson::TryUninstall, "ThirdPerson")) complete = false;
        if (!ShutdownChecked(ThermalVision::TryUninstall, "ThermalVision")) complete = false;
        if (!ShutdownChecked(Wallhack::TryUninstall, "Wallhack")) complete = false;
        if (!ShutdownVoid(FlyHack::Uninstall, "FlyHack")) complete = false;
        if (!ShutdownVoid(NoClip::Uninstall, "NoClip")) complete = false;
        if (!ShutdownVoid(UnderMap::Uninstall, "UnderMap")) complete = false;
        if (!ShutdownVoid(NoPump::Uninstall, "NoPump")) complete = false;
        if (!ShutdownVoid(InstantReload::Uninstall, "InstantReload")) complete = false;
        if (!ShutdownChecked(UnlockCoreSlot::TryUninstall, "UnlockCoreSlot")) complete = false;
        if (!ShutdownChecked(UnlimitedArmor::TryUninstall, "UnlimitedArmor")) complete = false;
        if (!ShutdownChecked(BotRoom::TryUninstall, "BotRoom")) complete = false;
        if (!ShutdownChecked(BattlePass::TryUninstall, "BattlePass")) complete = false;
        if (!ShutdownChecked(EndEvents::TryUninstall, "EndEvents")) complete = false;
        if (!ShutdownChecked(UnlockItems::TryUninstall, "UnlockItems")) complete = false;
        if (!ShutdownChecked(ZombieEvent::TryUninstall, "ZombieEvent")) complete = false;
        if (!ShutdownChecked(CorePropertiesModifier::TryShutdown, "CorePropertiesModifier")) complete = false;
        if (!ShutdownVoid(VIP::Uninstall, "VIP")) complete = false;
        if (!ShutdownVoid(Assassination::Uninstall, "Assassination")) complete = false;
        if (!ShutdownVoid(Radar::Uninstall, "Radar")) complete = false;
        if (!ShutdownVoid(Accuracy::Uninstall, "Accuracy")) complete = false;
        if (!ShutdownVoid(FastMovement::Uninstall, "FastMovement")) complete = false;
        if (!ShutdownChecked(Recoilless::TryUninstall, "Recoilless")) complete = false;
        if (!ShutdownVoid(FastRespawn::Uninstall, "FastRespawn")) complete = false;
        if (!ShutdownVoid(RapidFire::Uninstall, "RapidFire")) complete = false;
        if (!ShutdownVoid(CustomFireRate::Uninstall, "CustomFireRate")) complete = false;
        if (!ShutdownVoid(Spinbot::Uninstall, "Spinbot")) complete = false;
        if (!ShutdownVoid(TeleportToHead::Uninstall, "TeleportToHead")) complete = false;
        if (!ShutdownVoid(Respawn::Uninstall, "Respawn")) complete = false;
        if (!ShutdownChecked(Revive::TryUninstall, "Revive")) complete = false;
        if (!ShutdownVoid(ObstacleDetection::Uninstall, "ObstacleDetection")) complete = false;
        if (!ShutdownVoid(Aimbot::UninstallPitchHook, "Aimbot")) complete = false;
        if (!complete) SetLastError(ERROR_CAN_NOT_COMPLETE);
        return complete;
    }

    void FeaturesShutdown()
    {
        (void) TryFeaturesShutdown();
    }
} // namespace Features
