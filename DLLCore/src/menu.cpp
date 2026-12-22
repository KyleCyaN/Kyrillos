#include "menu.h"
#include "features/common/GlobalChat.h"
#include "features/misc/CorePropertiesModifier.h"
#include "../../Shared/ConfigValidation.h"
#include "../../Shared/KeyNames.h"
#include "../../Shared/MenuLayout.h"
#include "../../Shared/VisualsLayout.h"
#include "../../languages/language.h"
#include "../fonts/noto_arabic_font.h"
#include "NativeMenuInput.h"
#include "features.h"
#include "features/common/AimLine.h"
#include "features/legit/Aimbot.h"
#include "features/legit/AutoTrigger.h"
#include "features/common/Bones.h"
#include "features/rage/ChangeBullet.h"
#include "features/misc/ChangeMatch.h"
#include "features/misc/UnlockItems.h"
#include "features/misc/FlyHack.h"
#include "features/configs/Indicators.h"
#include "features/rage/InstantReload.h"
#include "features/misc/FastMovement.h"
#include "features/rage/RapidFire.h"
#include "features/misc/Respawn.h"
#include "features/misc/Revive.h"
#include "features/rage/SilentAimbot.h"
#include "features/rage/Spinbot.h"
#include "features/misc/TeamSwitch.h"
#include "features/misc/ZombieEvent.h"
#include "features/rage/TeleportToHead.h"
#include "features/visuals/EspPreview.h"
#include "imgui.h"
#include "memory.h"
#include "shared.h"
#include "ui/Theme.h"
#include <math.h>
#include <stdio.h>

// Internal menu styling is scoped to Render(); the HUD stays
// independent.

bool menuVisible = true;
int g_BoxColor[3] = {0, 255, 0};
int g_WallhackColor[3] = {255, 0, 0};
ChamsConfig::Settings g_ChamsSettings = ChamsConfig::Defaults();
EspStyleConfig::Settings g_EspStyle = EspStyleConfig::Defaults();
int g_BoneColor[3] = {255, 255, 255};
int g_JointColor[3] = {0, 200, 200};
int g_EnemyBoxColor[3] = {255, 0, 0};
int g_FriendBoxColor[3] = {0, 255, 0};
int g_FovCircleColor[3] = {255, 255, 255};
int g_ArrowColor[3] = {255, 0, 0};
int g_DistanceColor[3] = {255, 255, 255};
int g_AimLineColor[3] = {0, 210, 235};
int g_AimLineStyle = 0;
float g_AimLineWidth = 1.5f;

float g_HealthBarWidth = 4.0f;
float g_HpTextSize = 14.0f;
float g_SnaplineWidth = 1.2f;
int g_SnaplineMode = 0; // 0=top, 1=bottom, 2=off (default top)
int g_SnaplineDashed = 0; // 0=solid, 1=dashed, 2=animated-dashed
int g_EspRenderMode = 0; // 0 = ImGui overlay (top layer), 1 = in-game scene rendering
float g_ArrowSize = 12.0f;
float g_DistanceTextSize = 14.0f;
float g_CornerLength = 14.0f;
float g_DirectionArrowSize = 26.0f;
float g_DirectionDistance = 30.0f;

bool g_LoadingComplete = false;
float g_LoadingProgress = 0.0f;
static double g_LoadingAnimTime = 0.0; // animation continuity timer

// ── Menu shared memory (config persistence and key events) ──
static_assert(Theme::THEME_COUNT == kMenuThemeCount,
              "Theme palette count must match the shared-memory theme range");

namespace UIMenu
{
    static HANDLE g_hMenuMap = nullptr;
    static MenuSharedState *g_pMenuShared = nullptr;
    static LONG g_lastMenuDirtySeq = -1;

    bool InitMenuSharedMemory()
    {
        // Open read+write — the DLL reads feature/key state and echoes back
        // loading/validity state.
        g_hMenuMap =
                OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, kMenuMemoryName);
        if (!g_hMenuMap)
        {
            // Mapping absent -> the menu works without persistence.
            return false;
        }

        g_pMenuShared = static_cast<MenuSharedState *>(
            MapViewOfFile(g_hMenuMap, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0,
                          sizeof(MenuSharedState)));
        if (!g_pMenuShared)
        {
            CloseHandle(g_hMenuMap);
            g_hMenuMap = nullptr;
            return false;
        }

        // This layout revision removes fields; never interpret another revision.
        if (g_pMenuShared->version != kMenuProtocolVersion)
        {
            UnmapViewOfFile(g_pMenuShared);
            g_pMenuShared = nullptr;
            CloseHandle(g_hMenuMap);
            g_hMenuMap = nullptr;
            return false;
        }

        // Keep g_lastMenuDirtySeq at its sentinel (-1) instead of snapping it to the
        // mapping's current dirtySeq.  If we snap it here, the very first
        // SyncFromSharedMenu() sees "no change" and skips applying the shared block —
        // which is exactly why the injector could push its loaded config (or the
        // default feature bitmap) and have the DLL never pick it up.  -1 guarantees
        // the first sync always applies the full current state.
        return true;
    }

    // Bitmap get/set helpers over featureFlags (volatile uint64_t).
    static inline bool GetFeature(MenuSharedState *p, FeatureFlag f)
    {
        return (static_cast<uint64_t>(p->featureFlags) & static_cast<uint64_t>(f)) !=
               0;
    }

    static inline bool GetSub(MenuSharedState *p, SubFlag f)
    {
        return (p->subFlags & static_cast<uint16_t>(f)) != 0;
    }

    static const char *ReviveStatusText(int value)
    {
        switch (static_cast<ReviveStatus>(value))
        {
            case ReviveStatus::Waiting:
                return LOC("protection.revive.status.waiting");
            case ReviveStatus::Ready:
                return LOC("protection.revive.status.ready");
            case ReviveStatus::Requested:
                return LOC("protection.revive.status.requested");
            case ReviveStatus::Error:
                return LOC("protection.revive.status.error");
            case ReviveStatus::NoCharacter:
                return LOC("protection.revive.status.no_character");
            case ReviveStatus::NotDead:
                return LOC("protection.revive.status.not_dead");
            case ReviveStatus::NoNetwork:
                return LOC("protection.revive.status.no_network");
            case ReviveStatus::NoProfile:
                return LOC("protection.revive.status.no_profile");
            case ReviveStatus::WriterBusy:
                return LOC("protection.revive.status.writer_busy");
            case ReviveStatus::SignatureMissing:
                return LOC("protection.revive.status.signature_missing");
            case ReviveStatus::NoPosition:
                return LOC("protection.revive.status.no_position");
            case ReviveStatus::ConditionsWaiting:
                return LOC("protection.revive.status.conditions_waiting");
            case ReviveStatus::RespawnPending:
                return LOC("protection.revive.status.respawn_pending");
            default:
                return LOC("protection.revive.status.off");
        }
    }

    void SyncFromSharedMenu()
    {
        // The injector restores config.ini state through this mapping.
        if (!g_pMenuShared)
            return;

        const LONG seq = static_cast<LONG>(g_pMenuShared->dirtySeq);
        if (seq == g_lastMenuDirtySeq)
            return; // no change since last frame

        // ── Consistent snapshot (F15) ──
        // The writer bumps dirtySeq after writing every field, but a plain volatile
        // read can still observe a torn multi-field state while the injector is
        // writing the NEXT config.  Copy the whole block into a local snapshot and
        // apply from that, re-reading the sequence with acquire semantics to detect
        // a concurrent write.  On a mid-copy bump we retry (bounded); if it never
        // stabilizes we skip this frame and try again next frame.
        MenuSharedState snap;
        LONG stableSeq = seq;
        for (int attempt = 0; attempt < 4; ++attempt)
        {
            const LONG before =
                    InterlockedCompareExchange(&g_pMenuShared->dirtySeq, 0, 0);
            memcpy(&snap, g_pMenuShared, sizeof(snap));
            const LONG after =
                    InterlockedCompareExchange(&g_pMenuShared->dirtySeq, 0, 0);
            if (after == before)
            {
                stableSeq = before;
                break;
            }
            if (attempt == 3)
                return; // still tearing; retry next frame (g_lastMenuDirtySeq unchanged)
        }
        g_lastMenuDirtySeq = stableSeq;

        MenuSharedState *p = &snap;

        // ── Feature bitmap -> global bools ──
        if (p->version >= 6)
        {
            g_FocusedAlpha = ConfigValidation::Opacity(p->focusedAlpha, 1.0f);
            g_UnfocusedAlpha = ConfigValidation::Opacity(p->unfocusedAlpha, 0.5f);
            g_AlphaTransitionSpeed =
                    ConfigValidation::AlphaTransition(p->alphaTransitionSpeed);
            g_TargetAlpha = g_ImGuiHasFocus ? g_FocusedAlpha : g_UnfocusedAlpha;
        }
        Theme::g_menuTheme = static_cast<int>(ClampMenuTheme(p->menuTheme));
        isDirectionIndicator = GetSub(p, SubFlag::DirectionIndicator);
        isInfiniteAmmo = GetFeature(p, FeatureFlag::InfiniteAmmo);
        isChangeBullet = GetFeature(p, FeatureFlag::ChangeBullet);
        isRapidFire = GetFeature(p, FeatureFlag::RapidFire);
        isCustomFireRate = GetFeature(p, FeatureFlag::CustomFireRate);
        isAimbot = GetFeature(p, FeatureFlag::Aimbot);
        isSilentAimbot = GetFeature(p, FeatureFlag::SilentAimbot);
        isAutoTrigger = GetFeature(p, FeatureFlag::AutoTrigger);
        isDoubleTap = GetFeature(p, FeatureFlag::DoubleTap);
        isESP = GetFeature(p, FeatureFlag::ESP);
        isBotRoom = GetFeature(p, FeatureFlag::BotRoom);
        isUnlockCoreSlot = GetFeature(p, FeatureFlag::UnlockCoreSlot);
        isUnlimitedArmor = GetFeature(p, FeatureFlag::UnlimitedArmor);
        isGhost = GetFeature(p, FeatureFlag::Ghost);
        isTeleportToHead = GetFeature(p, FeatureFlag::TeleportToHead);
        isShowEnemy = GetFeature(p, FeatureFlag::ShowEnemy);
        isShowFriend = GetFeature(p, FeatureFlag::ShowFriend);
        isShowArrow = GetFeature(p, FeatureFlag::ShowArrow);
        isShowDistance = GetFeature(p, FeatureFlag::ShowDistance);
        isShowPlayerNickname = GetSub(p, SubFlag::ShowPlayerNickname);
        isShowPlayerDogTag = GetSub(p, SubFlag::ShowPlayerDogTag);
        isShowPlayerPosition = GetSub(p, SubFlag::ShowPlayerPosition);
        isShowPlayerHealth = !GetSub(p, SubFlag::HidePlayerHealth);
        isArrowOnFriend = GetFeature(p, FeatureFlag::ArrowOnFriend);
        isCornerBox = GetFeature(p, FeatureFlag::CornerBox);
        isBox3D = GetFeature(p, FeatureFlag::Box3D);
        isBattlePass = GetFeature(p, FeatureFlag::BattlePass);
        isEndEvents = GetFeature(p, FeatureFlag::EndEvents);
        isUnlockItems = GetFeature(p, FeatureFlag::UnlockItems);
        isVIP = GetFeature(p, FeatureFlag::VIP);
        isAssassination = GetFeature(p, FeatureFlag::Assassination);
        isRadar = GetFeature(p, FeatureFlag::Radar);
        isAccuracy = GetFeature(p, FeatureFlag::Accuracy);
        isFastMovement = GetFeature(p, FeatureFlag::FastMovement);
        isRecoilless = GetFeature(p, FeatureFlag::Recoilless);
        isFastRespawn = GetFeature(p, FeatureFlag::FastRespawn);
        isRespawn = GetFeature(p, FeatureFlag::Respawn);
        isRevive = GetFeature(p, FeatureFlag::Revive);
        isAntiCrash = GetFeature(p, FeatureFlag::AntiCrash);
        TeamSwitch::autoEnabled = GetFeature(p, FeatureFlag::AutoTeamSwitch);
        ZombieEvent::allWeaponsEnabled = GetFeature(p, FeatureFlag::ZombieAllWeapons);
        isAntiFreeze = GetFeature(p, FeatureFlag::AntiFreeze);
        isSpeedHack = GetFeature(p, FeatureFlag::SpeedHack);
        isThermalVision = GetFeature(p, FeatureFlag::ThermalVision);
        isThirdPerson = GetFeature(p, FeatureFlag::ThirdPerson);
        isWallhack = GetFeature(p, FeatureFlag::Wallhack);
        isChams = GetFeature(p, FeatureFlag::Chams);
        isFlyHack = GetFeature(p, FeatureFlag::FlyHack);
        isNoClip = GetFeature(p, FeatureFlag::NoClip);
        isUnderMap = GetFeature(p, FeatureFlag::UnderMap);
        isNoPump = GetFeature(p, FeatureFlag::NoPump);
        isInstantReload = GetFeature(p, FeatureFlag::InstantReload);
        isSpinbot = GetFeature(p, FeatureFlag::Spinbot);

        // ── Numeric state ──
        speedHackMultiplier = ConfigValidation::QpcMultiplier(p->speedHackMultiplier);
        crashMode = p->crashMode;

        g_BoxColor[0] = p->boxColor[0];
        g_BoxColor[1] = p->boxColor[1];
        g_BoxColor[2] = p->boxColor[2];
        g_BoneColor[0] = p->boneColor[0];
        g_BoneColor[1] = p->boneColor[1];
        g_BoneColor[2] = p->boneColor[2];
        g_JointColor[0] = p->jointColor[0];
        g_JointColor[1] = p->jointColor[1];
        g_JointColor[2] = p->jointColor[2];
        g_EnemyBoxColor[0] = p->enemyBoxColor[0];
        g_EnemyBoxColor[1] = p->enemyBoxColor[1];
        g_EnemyBoxColor[2] = p->enemyBoxColor[2];
        g_FriendBoxColor[0] = p->friendBoxColor[0];
        g_FriendBoxColor[1] = p->friendBoxColor[1];
        g_FriendBoxColor[2] = p->friendBoxColor[2];
        g_FovCircleColor[0] = p->fovCircleColor[0];
        g_FovCircleColor[1] = p->fovCircleColor[1];
        g_FovCircleColor[2] = p->fovCircleColor[2];
        g_ArrowColor[0] = p->arrowColor[0];
        g_ArrowColor[1] = p->arrowColor[1];
        g_ArrowColor[2] = p->arrowColor[2];
        g_DistanceColor[0] = p->distanceColor[0];
        g_DistanceColor[1] = p->distanceColor[1];
        g_DistanceColor[2] = p->distanceColor[2];
        for (int i = 0; i < 3; ++i) g_WallhackColor[i] = p->wallhackColor[i];
        ChamsConfig::Settings chams = {};
        if (ChamsConfig::Read(p->chamsWriteSeq, p->chams, chams)) g_ChamsSettings = chams;
        EspStyleConfig::Settings espStyle = {};
        if (EspStyleConfig::Read(p->espStyleWriteSeq, p->espStyle, espStyle)) g_EspStyle = espStyle;
        g_AimLineColor[0] = p->aimLineColor[0];
        g_AimLineColor[1] = p->aimLineColor[1];
        g_AimLineColor[2] = p->aimLineColor[2];
        g_AimLineStyle = p->aimLineStyle;
        g_AimLineWidth = p->aimLineWidth;

        // ── ESP element sizes ──
        g_HealthBarWidth = p->healthBarWidth;
        g_HpTextSize = p->hpTextSize;
        g_SnaplineWidth = p->snaplineWidth;
        g_SnaplineMode = p->snaplineMode;
        g_SnaplineDashed = p->snaplineDashed;
        g_EspRenderMode = p->espRenderMode == 1 ? 1 : 0;
        g_ArrowSize = p->arrowSize;
        g_DistanceTextSize = p->distanceTextSize;
        g_CornerLength = p->cornerLength;
        g_DirectionArrowSize = p->directionArrowSize;
        g_DirectionDistance = p->directionDistance;

        // ── Namespace-level configuration ──
        Aimbot::smooth = p->aimSmooth;
        Aimbot::g_aimFov = p->aimFov;
        Aimbot::g_aimBoneIndex = p->aimBoneIndex;
        Aimbot::g_aimAutoSelectBone = GetSub(p, SubFlag::AimbotAutoSelectBone);
        Aimbot::g_aimDynamicSmooth = GetSub(p, SubFlag::AimbotDynamicSmooth);
        Aimbot::g_aimUseObstacleCheck = GetSub(p, SubFlag::AimbotUseObstacleCheck);

        SilentAimbot::g_silentFov = p->silentFov;
        SilentAimbot::g_silentBoneIndex = p->silentBoneIndex;
        SilentAimbot::g_silentCrosshairStyle = p->silentCrosshairStyle;
        SilentAimbot::g_silentAutoSelectBone =
                GetSub(p, SubFlag::SilentAimbotAutoSelectBone);

        FastMovement::speed = p->fastMovement;
        FlyHack::step =
                p->version >= 3 ? ConfigValidation::MoveStep(p->flyStep) : 1.0f;
        InstantReload::g_reloadSpeedIndex =
                ConfigValidation::ReloadIndex(p->reloadSpeedIndex);
        InterlockedExchange(&CustomFireRate::g_fireDelayMs,
                            ConfigValidation::FireDelay(p->fireRateDelayMs));
        InterlockedExchange(&AutoTrigger::g_mode,
                            AutoTriggerConfig::NormalizeMode(p->autoTriggerMode));
        InterlockedExchange(
            &AutoTrigger::g_intervalMs,
            AutoTriggerConfig::NormalizeInterval(p->autoTriggerIntervalMs));
        Spinbot::SetStep(p->spinYawStep);
        Spinbot::SetInterval(p->spinIntervalMs);

        Respawn::g_RespawnIntervalMs = p->respawnIntervalMs;
        Respawn::isTriggerRespawnByTimer = GetSub(p, SubFlag::RespawnByTimer);
        Respawn::isTriggerRespawnByHealthThreshold =
                GetSub(p, SubFlag::RespawnByHealthThreshold);
        Respawn::isTriggerRespawnByKey = GetSub(p, SubFlag::RespawnByKey);
        Respawn::healthThreshold = p->healthThreshold;
        if (p->version >= 4)
        {
            Revive::repeat = p->reviveRepeat != 0;
            Revive::intervalMs = ConfigValidation::ReviveInterval(p->reviveIntervalMs);
        }
        if (p->version >= 7)
        {
            Revive::conditions = ReviveConditions::Normalize(
                {
                    static_cast<unsigned>(p->reviveConditionFlags),
                    static_cast<unsigned>(p->reviveConditionWeapons),
                    p->reviveConditionHealth, p->reviveConditionDistance
                });
        }

        TeleportToHead::g_selectedEnemyIndex = p->selectedEnemyIndex;

        // ── Indicators (HUD chips) ──
        // Position is a 0..1 viewport ratio; clamp to keep the HUD on-screen even if
        // a stale/legacy pixel value slips through from shared memory.
        Indicators::g_posX = p->indicatorX;
        Indicators::g_posY = p->indicatorY;
        if (Indicators::g_posX < 0.0f || Indicators::g_posX > 1.0f)
            Indicators::g_posX = 0.01f;
        if (Indicators::g_posY < 0.0f || Indicators::g_posY > 1.0f)
            Indicators::g_posY = 0.01f;
        Indicators::g_visible = (p->indicatorVisible != 0);
        Indicators::g_columns = static_cast<int>(p->indicatorColumns);
        Indicators::g_showBits = static_cast<uint64_t>(p->indicatorShowBits) & ~(1ull << 39);
        Indicators::g_showFps = (p->indicatorShowFps != 0);

        // ── Language ──
        // The saved language arrives through `language` + dirtySeq so this (the DLL process)
        // reloads its own Language singleton and all LOC() text updates in-game.
        if (p->language[0] != '\0' &&
            strcmp(p->language, Language::Instance().GetCurrentLanguage()) != 0)
        {
            Language::Instance().Load(p->language);
        }
    }

    // Push the DLL's global feature state back into shared memory and bump
    // dllDirtySeq so the injector persists it to config.ini.  Used on the
    // internal-menu path, where the DLL's ImGui overlay edits the global variables
    // directly (no injector-side UI to author the changes).  This is the inverse of
    // SyncFromSharedMenu().
    //
    // The fields are written every call (idempotent), but dllDirtySeq is only
    // bumped when something actually changed, so the injector only rewrites
    // config.ini on a real edit rather than every frame.
    void PushGlobalToShared()
    {
        if (!g_pMenuShared)
            return;
        MenuSharedState *p = g_pMenuShared;

        // Feature bitmap.
        uint64_t flags = 0;
        if (isInfiniteAmmo)
            flags |= static_cast<uint64_t>(FeatureFlag::InfiniteAmmo);
        if (isChangeBullet)
            flags |= static_cast<uint64_t>(FeatureFlag::ChangeBullet);
        if (isRapidFire)
            flags |= static_cast<uint64_t>(FeatureFlag::RapidFire);
        if (isCustomFireRate)
            flags |= static_cast<uint64_t>(FeatureFlag::CustomFireRate);
        if (isAimbot)
            flags |= static_cast<uint64_t>(FeatureFlag::Aimbot);
        if (isSilentAimbot)
            flags |= static_cast<uint64_t>(FeatureFlag::SilentAimbot);
        if (isAutoTrigger)
            flags |= static_cast<uint64_t>(FeatureFlag::AutoTrigger);
        if (isDoubleTap)
            flags |= static_cast<uint64_t>(FeatureFlag::DoubleTap);
        if (isESP)
            flags |= static_cast<uint64_t>(FeatureFlag::ESP);
        if (isBotRoom)
            flags |= static_cast<uint64_t>(FeatureFlag::BotRoom);
        if (isUnlockCoreSlot)
            flags |= static_cast<uint64_t>(FeatureFlag::UnlockCoreSlot);
        if (isUnlimitedArmor)
            flags |= static_cast<uint64_t>(FeatureFlag::UnlimitedArmor);
        if (isGhost)
            flags |= static_cast<uint64_t>(FeatureFlag::Ghost);
        if (isTeleportToHead)
            flags |= static_cast<uint64_t>(FeatureFlag::TeleportToHead);
        if (isShowEnemy)
            flags |= static_cast<uint64_t>(FeatureFlag::ShowEnemy);
        if (isShowFriend)
            flags |= static_cast<uint64_t>(FeatureFlag::ShowFriend);
        if (isShowArrow)
            flags |= static_cast<uint64_t>(FeatureFlag::ShowArrow);
        if (isShowDistance)
            flags |= static_cast<uint64_t>(FeatureFlag::ShowDistance);
        if (isArrowOnFriend)
            flags |= static_cast<uint64_t>(FeatureFlag::ArrowOnFriend);
        if (isCornerBox)
            flags |= static_cast<uint64_t>(FeatureFlag::CornerBox);
        if (isBox3D)
            flags |= static_cast<uint64_t>(FeatureFlag::Box3D);
        if (isBattlePass)
            flags |= static_cast<uint64_t>(FeatureFlag::BattlePass);
        if (isEndEvents)
            flags |= static_cast<uint64_t>(FeatureFlag::EndEvents);
        if (isUnlockItems) flags |= static_cast<uint64_t>(FeatureFlag::UnlockItems);
        if (isVIP)
            flags |= static_cast<uint64_t>(FeatureFlag::VIP);
        if (isAssassination)
            flags |= static_cast<uint64_t>(FeatureFlag::Assassination);
        if (isRadar)
            flags |= static_cast<uint64_t>(FeatureFlag::Radar);
        if (isAccuracy)
            flags |= static_cast<uint64_t>(FeatureFlag::Accuracy);
        if (isFastMovement)
            flags |= static_cast<uint64_t>(FeatureFlag::FastMovement);
        if (isRecoilless)
            flags |= static_cast<uint64_t>(FeatureFlag::Recoilless);
        if (isFastRespawn)
            flags |= static_cast<uint64_t>(FeatureFlag::FastRespawn);
        if (isRespawn)
            flags |= static_cast<uint64_t>(FeatureFlag::Respawn);
        if (isRevive)
            flags |= static_cast<uint64_t>(FeatureFlag::Revive);
        if (isAntiCrash)
            flags |= static_cast<uint64_t>(FeatureFlag::AntiCrash);
        if (TeamSwitch::autoEnabled)
            flags |= static_cast<uint64_t>(FeatureFlag::AutoTeamSwitch);
        if (ZombieEvent::allWeaponsEnabled)
            flags |= static_cast<uint64_t>(FeatureFlag::ZombieAllWeapons);
        if (isAntiFreeze)
            flags |= static_cast<uint64_t>(FeatureFlag::AntiFreeze);
        if (isSpeedHack)
            flags |= static_cast<uint64_t>(FeatureFlag::SpeedHack);
        if (isThermalVision)
            flags |= static_cast<uint64_t>(FeatureFlag::ThermalVision);
        if (isThirdPerson)
            flags |= static_cast<uint64_t>(FeatureFlag::ThirdPerson);
        if (isWallhack)
            flags |= static_cast<uint64_t>(FeatureFlag::Wallhack);
        if (isChams) flags |= static_cast<uint64_t>(FeatureFlag::Chams);
        if (isFlyHack)
            flags |= static_cast<uint64_t>(FeatureFlag::FlyHack);
        if (isNoClip)
            flags |= static_cast<uint64_t>(FeatureFlag::NoClip);
        if (isUnderMap)
            flags |= static_cast<uint64_t>(FeatureFlag::UnderMap);
        if (isNoPump)
            flags |= static_cast<uint64_t>(FeatureFlag::NoPump);
        if (isInstantReload)
            flags |= static_cast<uint64_t>(FeatureFlag::InstantReload);
        if (isSpinbot)
            flags |= static_cast<uint64_t>(FeatureFlag::Spinbot);

        // Sub-flags.
        uint16_t sub = 0;
        if (isShowPlayerNickname)
            sub |= static_cast<uint16_t>(SubFlag::ShowPlayerNickname);
        if (isShowPlayerDogTag)
            sub |= static_cast<uint16_t>(SubFlag::ShowPlayerDogTag);
        if (isShowPlayerPosition)
            sub |= static_cast<uint16_t>(SubFlag::ShowPlayerPosition);
        if (!isShowPlayerHealth)
            sub |= static_cast<uint16_t>(SubFlag::HidePlayerHealth);
        if (isDirectionIndicator)
            sub |= static_cast<uint16_t>(SubFlag::DirectionIndicator);
        if (Aimbot::g_aimAutoSelectBone)
            sub |= static_cast<uint16_t>(SubFlag::AimbotAutoSelectBone);
        if (Aimbot::g_aimDynamicSmooth)
            sub |= static_cast<uint16_t>(SubFlag::AimbotDynamicSmooth);
        if (Aimbot::g_aimUseObstacleCheck)
            sub |= static_cast<uint16_t>(SubFlag::AimbotUseObstacleCheck);
        if (SilentAimbot::g_silentAutoSelectBone)
            sub |= static_cast<uint16_t>(SubFlag::SilentAimbotAutoSelectBone);
        if (Respawn::isTriggerRespawnByTimer)
            sub |= static_cast<uint16_t>(SubFlag::RespawnByTimer);
        if (Respawn::isTriggerRespawnByHealthThreshold)
            sub |= static_cast<uint16_t>(SubFlag::RespawnByHealthThreshold);
        if (Respawn::isTriggerRespawnByKey)
            sub |= static_cast<uint16_t>(SubFlag::RespawnByKey);

        // Detect a real change (feature bitmap + sub-flags + key numeric fields cover
        // every internal-menu control; colors are edited less frequently but are
        // included via the color arrays below).
        bool changed = false;
        for (int i = 0; i < 3; ++i)
            if (p->boxColor[i] != g_BoxColor[i])
                changed = true;
        for (int i = 0; i < 3; ++i)
            if (p->boneColor[i] != g_BoneColor[i])
                changed = true;
        for (int i = 0; i < 3; ++i)
            if (p->jointColor[i] != g_JointColor[i])
                changed = true;
        for (int i = 0; i < 3; ++i)
            if (p->enemyBoxColor[i] != g_EnemyBoxColor[i])
                changed = true;
        for (int i = 0; i < 3; ++i)
            if (p->friendBoxColor[i] != g_FriendBoxColor[i])
                changed = true;
        for (int i = 0; i < 3; ++i)
            if (p->fovCircleColor[i] != g_FovCircleColor[i])
                changed = true;
        for (int i = 0; i < 3; ++i)
            if (p->arrowColor[i] != g_ArrowColor[i])
                changed = true;
        for (int i = 0; i < 3; ++i)
            if (p->distanceColor[i] != g_DistanceColor[i])
                changed = true;
        for (int i = 0; i < 3; ++i)
            if (p->wallhackColor[i] != g_WallhackColor[i]) changed = true;
        ChamsConfig::Settings currentChams = {};
        if (!ChamsConfig::Read(p->chamsWriteSeq, p->chams, currentChams) ||
            !ChamsConfig::Equal(currentChams, g_ChamsSettings))
            changed = true;
        EspStyleConfig::Settings currentEspStyle = {};
        if (!EspStyleConfig::Read(p->espStyleWriteSeq, p->espStyle, currentEspStyle) ||
            !EspStyleConfig::Equal(currentEspStyle, g_EspStyle))
            changed = true;
        if (p->healthBarWidth != g_HealthBarWidth)
            changed = true;
        if (p->hpTextSize != g_HpTextSize)
            changed = true;
        if (p->snaplineWidth != g_SnaplineWidth)
            changed = true;
        if (p->arrowSize != g_ArrowSize)
            changed = true;
        if (p->distanceTextSize != g_DistanceTextSize)
            changed = true;
        if (p->version >= 6 && (p->focusedAlpha != g_FocusedAlpha ||
                                p->unfocusedAlpha != g_UnfocusedAlpha ||
                                p->alphaTransitionSpeed != g_AlphaTransitionSpeed))
            changed = true;
        if (static_cast<int>(p->menuTheme) != Theme::g_menuTheme)
            changed = true;

        if (static_cast<uint64_t>(p->featureFlags) != flags)
            changed = true;
        if (static_cast<uint16_t>(p->subFlags) != sub)
            changed = true;
        if (p->speedHackMultiplier != speedHackMultiplier)
            changed = true;
        if (p->crashMode != crashMode)
            changed = true;
        if (p->aimSmooth != Aimbot::smooth)
            changed = true;
        if (p->aimFov != Aimbot::g_aimFov)
            changed = true;
        if (p->aimBoneIndex != Aimbot::g_aimBoneIndex)
            changed = true;
        if (p->silentFov != SilentAimbot::g_silentFov)
            changed = true;
        if (p->silentBoneIndex != SilentAimbot::g_silentBoneIndex)
            changed = true;
        if (p->silentCrosshairStyle != SilentAimbot::g_silentCrosshairStyle)
            changed = true;
        if (p->aimLineColor[0] != g_AimLineColor[0])
            changed = true;
        if (p->aimLineColor[1] != g_AimLineColor[1])
            changed = true;
        if (p->aimLineColor[2] != g_AimLineColor[2])
            changed = true;
        if (p->aimLineStyle != g_AimLineStyle)
            changed = true;
        if (p->aimLineWidth != g_AimLineWidth)
            changed = true;
        if (p->respawnIntervalMs != Respawn::g_RespawnIntervalMs)
            changed = true;
        if (p->healthThreshold != Respawn::healthThreshold)
            changed = true;
        if (p->version >= 4 &&
            ((p->reviveRepeat != 0) != Revive::repeat ||
             p->reviveIntervalMs !=
             ConfigValidation::ReviveInterval(Revive::intervalMs)))
            changed = true;
        if (p->version >= 7)
        {
            const auto c = ReviveConditions::Normalize(Revive::conditions);
            if (static_cast<unsigned>(p->reviveConditionFlags) != c.flags ||
                static_cast<unsigned>(p->reviveConditionWeapons) != c.weapons ||
                p->reviveConditionHealth != c.healthThreshold ||
                p->reviveConditionDistance != c.nearbyMeters)
                changed = true;
        }
        if (p->fastMovement != FastMovement::speed)
            changed = true;
        if (p->version >= 3 && p->flyStep != FlyHack::step)
            changed = true;
        if (p->reloadSpeedIndex != InstantReload::g_reloadSpeedIndex)
            changed = true;
        if (p->fireRateDelayMs != CustomFireRate::g_fireDelayMs)
            changed = true;
        if (p->changeBulletStatus != ChangeBullet::GetStatus())
            changed = true;
        if (p->autoTriggerMode != AutoTrigger::g_mode ||
            p->autoTriggerIntervalMs != AutoTrigger::g_intervalMs)
            changed = true;
        if (p->spinYawStep != Spinbot::yawStep)
            changed = true;
        if (p->spinIntervalMs != Spinbot::intervalMs)
            changed = true;
        if (p->cornerLength != g_CornerLength)
            changed = true;
        if (p->snaplineMode != g_SnaplineMode)
            changed = true;
        if (p->snaplineDashed != g_SnaplineDashed)
            changed = true;
        if (p->espRenderMode != g_EspRenderMode)
            changed = true;
        if (p->directionArrowSize != g_DirectionArrowSize)
            changed = true;
        if (p->directionDistance != g_DirectionDistance)
            changed = true;
        if (p->selectedEnemyIndex != TeleportToHead::g_selectedEnemyIndex)
            changed = true;
        // Language: the internal menu's language radio buttons reload the Language
        // singleton in-place (via g_LanguageChangePending), so we mirror the current
        // language code back into shared memory.  This lets the injector persist the
        // selection to config.ini (otherwise the auto-save would write a stale/empty
        // language and the choice would be lost on restart).
        const char *curLang = Language::Instance().GetCurrentLanguage();
        if (curLang && curLang[0] != '\0' && strcmp(p->language, curLang) != 0)
            changed = true;
        if (p->indicatorX != Indicators::g_posX)
            changed = true;
        if (p->indicatorY != Indicators::g_posY)
            changed = true;
        if (static_cast<LONG>(p->indicatorVisible) != (Indicators::g_visible ? 1 : 0))
            changed = true;
        if (static_cast<LONG>(p->indicatorColumns) != Indicators::g_columns)
            changed = true;
        if (static_cast<LONGLONG>(p->indicatorShowBits) !=
            static_cast<LONGLONG>(Indicators::g_showBits))
            changed = true;
        if (static_cast<LONG>(p->indicatorShowFps) != (Indicators::g_showFps ? 1 : 0))
            changed = true;

        // Feature bitmap + sub-flags.
        p->featureFlags = flags;
        p->subFlags = sub;
        if (p->version >= 6)
        {
            p->focusedAlpha = g_FocusedAlpha;
            p->unfocusedAlpha = g_UnfocusedAlpha;
            p->alphaTransitionSpeed = g_AlphaTransitionSpeed;
        }
        p->menuTheme = static_cast<LONG>(Theme::g_menuTheme);

        // Numeric state.
        p->speedHackMultiplier = speedHackMultiplier;
        p->crashMode = crashMode;
        p->boxColor[0] = g_BoxColor[0];
        p->boxColor[1] = g_BoxColor[1];
        p->boxColor[2] = g_BoxColor[2];
        p->boneColor[0] = g_BoneColor[0];
        p->boneColor[1] = g_BoneColor[1];
        p->boneColor[2] = g_BoneColor[2];
        p->jointColor[0] = g_JointColor[0];
        p->jointColor[1] = g_JointColor[1];
        p->jointColor[2] = g_JointColor[2];
        p->enemyBoxColor[0] = g_EnemyBoxColor[0];
        p->enemyBoxColor[1] = g_EnemyBoxColor[1];
        p->enemyBoxColor[2] = g_EnemyBoxColor[2];
        p->friendBoxColor[0] = g_FriendBoxColor[0];
        p->friendBoxColor[1] = g_FriendBoxColor[1];
        p->friendBoxColor[2] = g_FriendBoxColor[2];
        p->fovCircleColor[0] = g_FovCircleColor[0];
        p->fovCircleColor[1] = g_FovCircleColor[1];
        p->fovCircleColor[2] = g_FovCircleColor[2];
        p->arrowColor[0] = g_ArrowColor[0];
        p->arrowColor[1] = g_ArrowColor[1];
        p->arrowColor[2] = g_ArrowColor[2];
        p->distanceColor[0] = g_DistanceColor[0];
        p->distanceColor[1] = g_DistanceColor[1];
        p->distanceColor[2] = g_DistanceColor[2];
        for (int i = 0; i < 3; ++i) p->wallhackColor[i] = g_WallhackColor[i];
        ChamsConfig::Write(p->chamsWriteSeq, p->chams, g_ChamsSettings);
        EspStyleConfig::Write(p->espStyleWriteSeq, p->espStyle, g_EspStyle);
        p->healthBarWidth = g_HealthBarWidth;
        p->hpTextSize = g_HpTextSize;
        p->snaplineWidth = g_SnaplineWidth;
        p->snaplineMode = g_SnaplineMode;
        p->snaplineDashed = g_SnaplineDashed;
        p->espRenderMode = g_EspRenderMode;
        p->arrowSize = g_ArrowSize;
        p->distanceTextSize = g_DistanceTextSize;
        p->cornerLength = g_CornerLength;
        p->directionArrowSize = g_DirectionArrowSize;
        p->directionDistance = g_DirectionDistance;
        p->aimSmooth = Aimbot::smooth;
        p->aimFov = Aimbot::g_aimFov;
        p->aimBoneIndex = Aimbot::g_aimBoneIndex;
        p->silentFov = SilentAimbot::g_silentFov;
        p->silentBoneIndex = SilentAimbot::g_silentBoneIndex;
        p->silentCrosshairStyle = SilentAimbot::g_silentCrosshairStyle;
        p->aimLineColor[0] = g_AimLineColor[0];
        p->aimLineColor[1] = g_AimLineColor[1];
        p->aimLineColor[2] = g_AimLineColor[2];
        p->aimLineStyle = g_AimLineStyle;
        p->aimLineWidth = g_AimLineWidth;
        p->respawnIntervalMs = Respawn::g_RespawnIntervalMs;
        p->healthThreshold = Respawn::healthThreshold;
        if (p->version >= 4)
        {
            p->reviveRepeat = Revive::repeat ? 1 : 0;
            p->reviveIntervalMs = ConfigValidation::ReviveInterval(Revive::intervalMs);
        }
        if (p->version >= 7)
        {
            const auto c = ReviveConditions::Normalize(Revive::conditions);
            p->reviveConditionFlags = static_cast<LONG>(c.flags);
            p->reviveConditionWeapons = static_cast<LONG>(c.weapons);
            p->reviveConditionHealth = c.healthThreshold;
            p->reviveConditionDistance = c.nearbyMeters;
        }
        p->fastMovement = FastMovement::speed;
        if (p->version >= 3)
            p->flyStep = ConfigValidation::MoveStep(FlyHack::step);
        p->reloadSpeedIndex = InstantReload::g_reloadSpeedIndex;
        p->fireRateDelayMs = CustomFireRate::g_fireDelayMs;
        p->changeBulletStatus = ChangeBullet::GetStatus();
        p->autoTriggerMode = AutoTriggerConfig::NormalizeMode(AutoTrigger::g_mode);
        p->autoTriggerIntervalMs =
                AutoTriggerConfig::NormalizeInterval(AutoTrigger::g_intervalMs);
        p->selectedEnemyIndex = TeleportToHead::g_selectedEnemyIndex;
        p->spinYawStep = Spinbot::yawStep;
        p->spinIntervalMs = Spinbot::intervalMs;

        // Language: write the current language code back into shared memory so the
        // injector can persist it (see the changed-detection block above).
        if (curLang && curLang[0] != '\0')
            strncpy_s(p->language, sizeof(p->language), curLang, _TRUNCATE);

        // Indicators (HUD chips).
        p->indicatorX = Indicators::g_posX;
        p->indicatorY = Indicators::g_posY;
        p->indicatorVisible = Indicators::g_visible ? 1 : 0;
        p->indicatorColumns = static_cast<LONG>(Indicators::g_columns);
        p->indicatorShowBits = static_cast<LONGLONG>(Indicators::g_showBits & ~(1ull << 39));
        p->indicatorShowFps = Indicators::g_showFps ? 1 : 0;

        if (changed)
            InterlockedIncrement(&p->dllDirtySeq);
    }

    void ShutdownMenuSharedMemory()
    {
        if (g_pMenuShared)
        {
            UnmapViewOfFile(g_pMenuShared);
            g_pMenuShared = nullptr;
        }
        if (g_hMenuMap)
        {
            CloseHandle(g_hMenuMap);
            g_hMenuMap = nullptr;
        }
    }

    // Returns the mapped MenuSharedState view, or nullptr if the mapping could not
    // be opened.  Used by feature code (e.g. Respawn) to read the high-frequency
    // key-event channel (respawnKeySeq) directly, regardless of which side renders
    // the menu UI.  The internal menu also uses it to display respawnKeyName and
    // request/cancel hotkey capture (respawnCaptureReq).
    MenuSharedState *GetMenuSharedState()
    {
        return g_pMenuShared;
    }
} // namespace UIMenu

const char *languages[] = {
    "zh_CN_SP", "ui.language.zh_CN_SP", "zh_CN_HT", "ui.language.zh_CN_HT",
    "en_US", "ui.language.en_US", "ru_RU", "ui.language.ru_RU",
    "ja_JP", "ui.language.ja_JP", "fr_FR", "ui.language.fr_FR",
    "es_ES", "ui.language.es_ES", "pt_BR", "ui.language.pt_BR",
    "ko_KR", "ui.language.ko_KR", "ar_SA", "ui.language.ar_SA"
};

static bool g_LanguageChangePending = false;

static char g_PendingLanguage[32];
extern bool g_ReadyForFeatures;

// ── Respawn hotkey (internal menu) ─────────────────────────────────────────
// The internal menu never scans keys.  It only:
//   1. displays the current hotkey name from the active input producer, and
//   2. requests a capture (respawnCaptureReq = 1) or cancel ( = 2) in shared
//      memory. NativeMenuInput consumes native key edges on the render
//      thread, writes respawnKeyVk + respawnKeyName, then clears the flag.
static void RequestRespawnKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->respawnCaptureReq, 1);
}

static void CancelRespawnKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->respawnCaptureReq, 2);
}

// True while the injector is still capturing (request flag not yet cleared).
static bool IsRespawnKeyCapturing()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return ms->respawnCaptureReq != 0;
    return false;
}

static void TrackCaptureCancel(NativeMenuInput::CaptureBinding binding)
{
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    NativeMenuInput::SetCaptureCancelRegion(binding, min.x, min.y, max.x, max.y);
}

// Resolve from the VK, including configs saved by older label implementations.
static const char *GetRespawnKeyName()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return KeyNames::Name(static_cast<int>(ms->respawnKeyVk));
    return "Space";
}

// ── Indicators edit-mode hotkey (internal menu) ────────────────────────────
// Same handshake as respawn: request capture / cancel / poll state / echo name.
static void RequestIndicatorEditKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->indicatorEditCaptureReq, 1);
}

static void CancelIndicatorEditKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->indicatorEditCaptureReq, 2);
}

static bool IsIndicatorEditKeyCapturing()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return ms->indicatorEditCaptureReq != 0;
    return false;
}

static const char *GetIndicatorEditKeyName()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return KeyNames::Name(static_cast<int>(ms->indicatorEditKeyVk));
    return "F9";
}

// ── Aim key (internal menu) ───────────────────────────────────────────────
// All binding slots accept keyboard keys and five mouse buttons. Internal-menu
// capture and held/toggle state are consumed by NativeMenuInput on Present;
// IsAimingDownSight() reads the resulting shared state.
static void RequestAimKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->aimCaptureReq, 1);
}

static void CancelAimKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->aimCaptureReq, 2);
}

static bool IsAimKeyCapturing()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return ms->aimCaptureReq != 0;
    return false;
}

static const char *GetAimKeyName()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return KeyNames::Name(static_cast<int>(ms->aimKeyVk));
    return "Right Mouse";
}

static int GetAimKeyMode()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return static_cast<int>(ms->aimKeyMode) != 0 ? 1 : 0;
    return 0;
}

static void SetAimKeyMode(int mode)
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
    {
        InterlockedExchange(&ms->aimKeyMode, mode);
        InterlockedIncrement(&ms->dllDirtySeq); // persist to config.ini
    }
}

// ── Fly-hack up/down keys (internal menu) ─────────────────────────────────
// Same native keyboard/mouse capture handshake as aim/respawn/indicator.
static void RequestFlyUpKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->flyUpCaptureReq, 1);
}

static void CancelFlyUpKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->flyUpCaptureReq, 2);
}

static bool IsFlyUpKeyCapturing()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return ms->flyUpCaptureReq != 0;
    return false;
}

static const char *GetFlyUpKeyName()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return KeyNames::Name(static_cast<int>(ms->flyUpKeyVk));
    return "Space";
}

static void RequestFlyDownKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->flyDownCaptureReq, 1);
}

static void CancelFlyDownKeyCapture()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        InterlockedExchange(&ms->flyDownCaptureReq, 2);
}

static bool IsFlyDownKeyCapturing()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return ms->flyDownCaptureReq != 0;
    return false;
}

static const char *GetFlyDownKeyName()
{
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        return KeyNames::Name(static_cast<int>(ms->flyDownKeyVk));
    return "Ctrl";
}

static ImVector<ImWchar> BuildArabicRanges()
{
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesChineseFull());
    builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesKorean());
    builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesCyrillic());
    builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesDefault());
    for (ImWchar c = 0x0600; c <= 0x06FF; c++)
        builder.AddChar(c);
    for (ImWchar c = 0x0750; c <= 0x077F; c++)
        builder.AddChar(c);
    ImVector<ImWchar> ranges;
    builder.BuildRanges(&ranges);
    return ranges;
}

struct FontRangeOwner
{
    ImGuiContext *context;
    FontRangeOwner *next;
    ImVector<ImWchar> arabic, final;
};

static FontRangeOwner *g_FontRanges = nullptr;

void UIMenu::Initialize()
{
    ImGuiContext *context = ImGui::GetCurrentContext();
    for (auto *p = g_FontRanges; p; p = p->next)
        if (p->context == context)
            return;
    g_FontRanges = new FontRangeOwner{context, g_FontRanges};
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImFontGlyphRangesBuilder builder;
    builder.AddRanges(io.Fonts->GetGlyphRangesChineseFull());
    builder.AddRanges(io.Fonts->GetGlyphRangesKorean());
    builder.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
    builder.AddRanges(io.Fonts->GetGlyphRangesDefault());
    auto &arabicRanges = g_FontRanges->arabic;
    arabicRanges = BuildArabicRanges();
    for (ImWchar c = 0x0600; c <= 0x06FF; c++)
        builder.AddChar(c);
    for (ImWchar c = 0x0750; c <= 0x077F; c++)
        builder.AddChar(c);
    auto &finalRanges = g_FontRanges->final;
    builder.BuildRanges(&finalRanges);
    ImFontConfig baseConfig;
    baseConfig.SizePixels = 20.0f;
    io.Fonts->AddFontFromFileTTF(R"(C:\Windows\Fonts\msyh.ttc)", 20.0f,
                                 &baseConfig, finalRanges.Data);
    ImFontConfig koreanConfig;
    koreanConfig.MergeMode = true;
    koreanConfig.SizePixels = 20.0f;
    io.Fonts->AddFontFromFileTTF(R"(C:\Windows\Fonts\malgun.ttf)", 20.0f,
                                 &koreanConfig, io.Fonts->GetGlyphRangesKorean());

    if (void *arabicCopy = ImGui::MemAlloc(NotoSansArabic_Regular_ttf_len))
    {
        memcpy(arabicCopy, NotoSansArabic_Regular_ttf,
               NotoSansArabic_Regular_ttf_len);
        ImFontConfig arabicConfig;
        arabicConfig.MergeMode = true;
        arabicConfig.SizePixels = 30.0f;
        arabicConfig.FontDataOwnedByAtlas = true;
        io.Fonts->AddFontFromMemoryTTF(arabicCopy, NotoSansArabic_Regular_ttf_len,
                                       30.0f, &arabicConfig, arabicRanges.Data);
    }

    Indicators::InitializeFonts();

    Language::Instance().Load(Language::DetectSystemLanguage());

    // Kick off address pre-resolution
    Memory::InitAddressCache();
}

void UIMenu::ReleaseFontRanges(ImGuiContext *destroyedContext)
{
    if (!destroyedContext)
        return;
    Indicators::ReleaseFonts(destroyedContext);
    FontRangeOwner **link = &g_FontRanges;
    while (*link)
    {
        auto *owner = *link;
        if (owner->context == destroyedContext)
        {
            *link = owner->next;
            delete owner;
            return;
        }
        link = &owner->next;
    }
}

void UIMenu::Shutdown()
{
    // Legacy signature cannot identify a destroyed atlas. The paired context
    // destruction sites use ReleaseFontRanges instead of releasing other owners.
}

// ── RenderLoadingScreen ──────────────────────────────────────────────
// Now driven by Memory::GetResolveProgress() instead of a cosmetic timer.
// Every frame we resolve a batch of addresses so the progress bar
// reflects actual memory scanning work.
//
// Visual design is fully preserved: glow panels, corner accents,
// gradient bar, scanning highlight, floating particles, etc.
// ──────────────────────────────────────────────────────────────────────

static void RenderLoadingScreen()
{
    const ImGuiIO &io = ImGui::GetIO();
    const ImVec2 display = io.DisplaySize;
    if (display.x <= 0.0f || display.y <= 0.0f)
        return;

    if (!io.Fonts || !io.Fonts->IsBuilt() || io.Fonts->Fonts.empty())
        return;

    // ── Drive real work ─────────────────────────────────────────
    // Resolve 2 addresses per frame — keeps the bar moving smoothly
    // while spreading the CPU cost across multiple frames.
    const bool hasMore = Memory::ResolveNextBatch(2);
    g_LoadingProgress = Memory::GetResolveProgress();

    if (!hasMore)
    {
        // All addresses resolved — loading complete
        g_LoadingComplete = true;
        return;
    }

    // ── Animation time (decoupled from real progress) ─────────────
    g_LoadingAnimTime += io.DeltaTime;

    float rawProgress = g_LoadingProgress;
    // Small ease-in at the start and clamp at the top
    if (rawProgress < 0.02f)
        rawProgress = 0.02f;
    float eased = rawProgress * (2.0f - rawProgress); // quadratic ease-out
    if (eased > 1.0f)
        eased = 1.0f;

    const float elapsed = static_cast<float>(g_LoadingAnimTime);

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.01f, 0.02f, 0.04f, 0.96f));

    ImGui::Begin("##LoadingOverlay", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                 ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoInputs);

    ImDrawList *dl = ImGui::GetWindowDrawList();

    const float cx = display.x * 0.5f;
    const float cy = display.y * 0.5f;
    constexpr float pw = 440.0f;
    constexpr float ph = 185.0f;
    const float px = cx - pw * 0.5f;
    const float py = cy - ph * 0.5f;

    constexpr ImU32 colCyan = IM_COL32(0, 200, 200, 255);
    constexpr ImU32 colLtBlue = IM_COL32(70, 210, 255, 255);
    constexpr ImU32 colBorder = IM_COL32(0, 160, 200, 200);
    constexpr ImU32 colPanelBg = IM_COL32(3, 8, 16, 245);

    // outer glow rings
    for (int i = 2; i >= 0; i--)
    {
        const float e = static_cast<float>(i + 1) * 4.0f;
        const int a = 25 - i * 6;
        dl->AddRect(ImVec2(px - e, py - e), ImVec2(px + pw + e, py + ph + e),
                    IM_COL32(0, 130, 180, a), 6.0f);
    }

    dl->AddRectFilled(ImVec2(px, py), ImVec2(px + pw, py + ph), colPanelBg, 6.0f);
    dl->AddRect(ImVec2(px, py), ImVec2(px + pw, py + ph), colBorder, 6.0f, 0,
                1.8f);

    // corner accents
    constexpr float bs = 18.0f, bg = 8.0f;
    auto Corner = [&](const float x, const float y, const float dx,
                      const float dy)
    {
        dl->AddLine(ImVec2(x + dx * bg, y + dy * bg),
                    ImVec2(x + dx * bg, y + dy * (bg + bs)), colCyan, 2.2f);
        dl->AddLine(ImVec2(x + dx * bg, y + dy * bg),
                    ImVec2(x + dx * (bg + bs), y + dy * bg), colCyan, 2.2f);
    };
    Corner(px, py, 1, 1);
    Corner(px + pw, py, -1, 1);
    Corner(px, py + ph, 1, -1);
    Corner(px + pw, py + ph, -1, -1);

    // pulsing corner dots
    const float dp = sinf(elapsed * 4.5f) * 0.5f + 0.5f;
    dl->AddCircleFilled(ImVec2(px + bg, py + bg), 3.5f + dp * 1.5f, colLtBlue);
    dl->AddCircleFilled(ImVec2(px + pw - bg, py + bg), 3.5f + dp * 1.5f, colCyan);
    dl->AddCircleFilled(ImVec2(px + bg, py + ph - bg), 3.5f + dp * 1.5f, colCyan);
    dl->AddCircleFilled(ImVec2(px + pw - bg, py + ph - bg), 3.5f + dp * 1.5f,
                        colLtBlue);

    // title
    const char *title = LOC("loading.title");
    const ImVec2 ts = ImGui::CalcTextSize(title);
    const float ta = sinf(elapsed * 3.2f) * 0.25f + 0.75f;
    dl->AddText(ImVec2(cx - ts.x * 0.5f + 1, py + 22 + 1),
                IM_COL32(0, 140, 200, static_cast<int>(70 * ta)), title);
    dl->AddText(ImVec2(cx - ts.x * 0.5f, py + 22),
                IM_COL32(50, 200, 255, static_cast<int>(255 * ta)), title);

    // decorative line below title
    const float dy = py + 22 + ts.y + 10;
    constexpr float dw = pw * 0.55f;
    const float dx = cx - dw * 0.5f;
    dl->AddLine(ImVec2(dx, dy), ImVec2(dx + dw, dy), IM_COL32(0, 110, 160, 130),
                1.0f);
    dl->AddCircleFilled(ImVec2(dx, dy), 2.5f, colCyan);
    dl->AddCircleFilled(ImVec2(dx + dw, dy), 2.5f, colCyan);
    dl->AddCircleFilled(ImVec2(cx, dy), 2.0f, colLtBlue);

    // progress bar background
    constexpr float bw = pw * 0.72f, bh = 24.0f;
    const float bx = cx - bw * 0.5f, by = dy + 22;

    dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh),
                      IM_COL32(6, 12, 22, 255), 3.0f);
    dl->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh),
                IM_COL32(0, 90, 140, 110), 3.0f, 0, 3.0f);

    // progress bar fill — driven by REAL progress
    const float fw = bw * eased;
    if (fw > 0.0f)
    {
        int seg = static_cast<int>(fw);
        if (seg < 1)
            seg = 1;
        if (seg > static_cast<int>(bw))
            seg = static_cast<int>(bw);
        for (int s = 0; s < seg; s++)
        {
            float t = static_cast<float>(s) / bw;
            int r = static_cast<int>(t * 30.0f);
            int g = static_cast<int>(140.0f + t * 60.0f);
            int b = static_cast<int>(180.0f + t * 70.0f);
            if (r > 255)
                r = 255;
            if (g > 255)
                g = 255;
            if (b > 255)
                b = 255;
            dl->AddLine(ImVec2(bx + static_cast<float>(s), by + 1),
                        ImVec2(bx + static_cast<float>(s), by + bh - 1),
                        IM_COL32(r, g, b, 255));
        }
    }

    // scanning highlight
    const float scan = bx + fmodf(elapsed * 350.0f, bw + 50.0f) - 25.0f;
    if (scan >= bx && scan <= bx + fw)
    {
        dl->AddLine(ImVec2(scan, by + 2), ImVec2(scan, by + bh - 2),
                    IM_COL32(180, 240, 255, 180), 2.5f);
        dl->AddLine(ImVec2(scan, by + 2), ImVec2(scan, by + bh - 2),
                    IM_COL32(100, 210, 255, 50), 6.0f);
    }

    // milestone dots (light up as progress passes them)
    constexpr int nd = 4;
    constexpr float ds = bw / static_cast<float>(nd + 1);
    for (int d = 1; d <= nd; d++)
    {
        const float dotX = bx + ds * static_cast<float>(d);
        const float bright =
                (eased * static_cast<float>(nd + 1)) >= static_cast<float>(d)
                    ? 1.0f
                    : 0.15f;
        dl->AddCircleFilled(ImVec2(dotX, by + bh * 0.5f), 2.2f,
                            IM_COL32(0, static_cast<int>(170 * bright),
                                     static_cast<int>(200 * bright),
                                     static_cast<int>(220 * bright)));
    }

    // percentage label
    char pct[16];
    sprintf_s(pct, "%d%%", static_cast<int>(eased * 100.0f));
    dl->AddText(ImVec2(bx + bw + 12, by - 1), colLtBlue, pct);

    // status text
    const char *st = LOC("loading.status");
    const ImVec2 ss = ImGui::CalcTextSize(st);
    const float sa = sinf(elapsed * 5.5f) * 0.3f + 0.7f;
    dl->AddText(ImVec2(cx - ss.x * 0.5f, by + bh + 14),
                IM_COL32(0, 150, 200, static_cast<int>(200 * sa)), st);

    // floating background particles
    for (int p = 0; p < 10; p++)
    {
        const float ppx =
                px + 12 +
                fmodf(static_cast<float>(p * 67 + static_cast<int>(elapsed * 110)) /
                      67.0f,
                      pw - 24);
        const float ppy =
                py + 12 +
                fmodf(static_cast<float>(p * 131 + static_cast<int>(elapsed * 75)) /
                      131.0f,
                      ph - 24);
        const float pa =
                sinf(elapsed * 3.8f + static_cast<float>(p) * 1.7f) * 0.4f + 0.5f;
        dl->AddCircleFilled(ImVec2(ppx, ppy), 1.0f + pa * 0.8f,
                            IM_COL32(0, 160, 200, static_cast<int>(80 * pa)));
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

// ── Visuals page helpers (layout from Shared/VisualsLayout.h) ──────────────

// Chams slots selectable in the menu (local body/arms/weapon are not listed).
static constexpr int kChamsVisibleSlots[] = {
    ChamsConfig::SlotEnemyVisible, ChamsConfig::SlotEnemyOccluded,
    ChamsConfig::SlotAllyVisible, ChamsConfig::SlotAllyOccluded,
    ChamsConfig::SlotRagdoll, ChamsConfig::SlotDroppedWeapon,
    ChamsConfig::SlotProjectile, ChamsConfig::SlotBacktrack, ChamsConfig::SlotOnShot
};
static constexpr int kChamsVisibleSlotCount =
        static_cast<int>(sizeof(kChamsVisibleSlots) / sizeof(kChamsVisibleSlots[0]));
static const char *const kChamsSlotKeys[kChamsVisibleSlotCount] = {
    "chams.slot.enemy_visible", "chams.slot.enemy_occluded",
    "chams.slot.ally_visible", "chams.slot.ally_occluded",
    "chams.slot.ragdoll", "chams.slot.dropped_weapon", "chams.slot.projectile",
    "chams.slot.backtrack", "chams.slot.onshot"
};
// Index into kChamsVisibleSlots; shared by the Object, Base and Overlay cards.
static int g_ChamsSlotIndex = 0;

static int ChamsSelectedSlotId()
{
    if (g_ChamsSlotIndex < 0 || g_ChamsSlotIndex >= kChamsVisibleSlotCount)
        g_ChamsSlotIndex = 0;
    return kChamsVisibleSlots[g_ChamsSlotIndex];
}

static void ChamsCheck(const char *key, int &field)
{
    bool value = field != 0;
    if (Theme::Checkbox(LOC(key), &value))
        field = value ? 1 : 0;
}

// One Chams material layer (base or overlay): common rows, then a fold.
static void DrawChamsMaterial(ChamsConfig::Material &m)
{
    static const char *const typeKeys[ChamsConfig::MaterialTypeCount] = {
        "chams.type.textured", "chams.type.flat", "chams.type.shaded",
        "chams.type.metallic", "chams.type.glow", "chams.type.animated"
    };
    static const char *const animKeys[ChamsConfig::AnimationModeCount] = {
        "chams.anim.scan", "chams.anim.pulse", "chams.anim.electric"
    };
    ChamsCheck("chams.layer_enabled", m.enabled);
    const char *typeLabels[ChamsConfig::MaterialTypeCount] = {};
    for (int i = 0; i < ChamsConfig::MaterialTypeCount; ++i)
        typeLabels[i] = LOC(typeKeys[i]);
    Theme::SliderLabel(LOC("chams.type"));
    ImGui::Combo("##chams_type", &m.type, typeLabels, ChamsConfig::MaterialTypeCount);
    Theme::ColorRow("color", LOC("chams.color"), m.color, &m.color[3]);
    Theme::ColorRow("color2", LOC("chams.color2"), m.color2);
    ChamsCheck("chams.wireframe", m.wireframe);
    if (ImGui::CollapsingHeader(LOC("visuals.advanced")))
    {
        Theme::SliderInt(LOC("chams.pearlescent"), &m.pearlescent, 0, 100);
        Theme::SliderInt(LOC("chams.rim"), &m.rimStrength, 0, 200);
        Theme::SliderInt(LOC("chams.rim_power"), &m.rimPower, 5, 80);
        Theme::SliderInt(LOC("chams.metallic"), &m.metallic, 0, 100);
        Theme::SliderInt(LOC("chams.gloss"), &m.gloss, 1, 100);
        const char *animLabels[ChamsConfig::AnimationModeCount] = {};
        for (int i = 0; i < ChamsConfig::AnimationModeCount; ++i)
            animLabels[i] = LOC(animKeys[i]);
        Theme::SliderLabel(LOC("chams.anim_mode"));
        ImGui::Combo("##chams_anim_mode", &m.animMode, animLabels, ChamsConfig::AnimationModeCount);
        Theme::SliderInt(LOC("chams.anim_speed"), &m.animSpeed, 10, 400);
    }
}

// ESP style controls placed in `block`: card-body rows (inlineRows = 1) or the
// rows of the block's advanced fold (inlineRows = 0). A pair entry (colour) is
// drawn as the swatch of the check row before it.
static void DrawEspStyleBlock(int block, int inlineRows)
{
    auto &s = g_EspStyle;
    for (int i = 0; i < VisualsLayout::kPlacementCount; ++i)
    {
        const VisualsLayout::Placement &p = VisualsLayout::kPlacements[i];
        if (p.block != block || p.inlineRow != inlineRows || p.pair)
            continue;
        const EspStyleConfig::Control *c = VisualsLayout::FindControl(p.index);
        if (!c)
            continue;
        int *v = EspStyleConfig::Field(s, c->index);
        const bool paired = i + 1 < VisualsLayout::kPlacementCount && VisualsLayout::kPlacements[i + 1].pair;
        ImGui::PushID(c->index);
        if (c->kind == EspStyleConfig::KindCheck)
        {
            bool value = *v != 0;
            bool pressed;
            if (paired)
            {
                int *color = EspStyleConfig::Field(s, VisualsLayout::kPlacements[i + 1].index);
                pressed = Theme::CheckboxColor(LOC(c->label), &value, "pair", color, &color[3]);
            } else
            {
                pressed = Theme::Checkbox(LOC(c->label), &value);
            }
            if (pressed)
                *v = value ? 1 : 0;
        } else if (c->kind == EspStyleConfig::KindSlider)
        {
            if (c->scale == 1)
                Theme::SliderInt(LOC(c->label), v, c->minimum, c->maximum);
            else
            {
                const float scale = static_cast<float>(c->scale);
                float value = static_cast<float>(*v) / scale;
                if (Theme::SliderFloat(LOC(c->label), &value, c->minimum / scale, c->maximum / scale, "%.1f"))
                    *v = static_cast<int>(lroundf(value * scale));
            }
        } else if (c->kind == EspStyleConfig::KindChoice)
        {
            const char *optionLabels[8] = {};
            const int count = c->optionCount < 8 ? c->optionCount : 8;
            for (int o = 0; o < count; ++o)
                optionLabels[o] = LOC(c->options[o]);
            Theme::SliderLabel(LOC(c->label));
            ImGui::Combo("##choice", v, optionLabels, count);
        } else
        {
            Theme::ColorRow("color", LOC(c->label), v, &v[3]);
        }
        ImGui::PopID();
    }
    s = EspStyleConfig::Normalize(s);
}

// Collapsible "advanced" fold of a card, closed by default.
static void DrawEspStyleFold(int block)
{
    if (ImGui::CollapsingHeader(LOC(VisualsLayout::kBlockKeys[block])))
        DrawEspStyleBlock(block, 0);
}

void UIMenu::Render()
{
    Features::FeaturesByMemory();
    Features::FeaturesByAssembly();
    if (!g_LoadingComplete)
    {
        RenderLoadingScreen();
        return;
    }
    if (!menuVisible)
        return;
    if (g_LanguageChangePending)
    {
        Language::Instance().Load(g_PendingLanguage);
        g_LanguageChangePending = false;
    }

    Theme::ScopedTheme theme;
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    const float maxWidth = fmaxf(1.0f, vp->WorkSize.x - 16.0f);
    const float maxHeight = fmaxf(1.0f, vp->WorkSize.y - 16.0f);
    const float minWidth = fminf(760.0f, maxWidth);
    const float minHeight = fminf(500.0f, maxHeight);
    ImGui::SetNextWindowSizeConstraints(ImVec2(minWidth, minHeight),
                                        ImVec2(maxWidth, maxHeight));
    ImGui::SetNextWindowSize(
        ImVec2(fminf(1080.0f, maxWidth), fminf(740.0f, maxHeight)),
        ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 8, vp->WorkPos.y + 8),
                            ImGuiCond_FirstUseEver);
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
    {
        if (ms->menuSizeX > 0.0f && ms->menuSizeY > 0.0f)
        {
            const ImVec2 size(fmaxf(minWidth, fminf(ms->menuSizeX, maxWidth)),
                              fmaxf(minHeight, fminf(ms->menuSizeY, maxHeight)));
            const ImVec2 pos(
                fmaxf(
                    vp->WorkPos.x + 8,
                    fminf(ms->menuPosX, vp->WorkPos.x + vp->WorkSize.x - size.x - 8)),
                fmaxf(vp->WorkPos.y + 8,
                      fminf(ms->menuPosY,
                            vp->WorkPos.y + vp->WorkSize.y - size.y - 8)));
            ImGui::SetNextWindowSize(size, ImGuiCond_Once);
            ImGui::SetNextWindowPos(pos, ImGuiCond_Once);
        }
    }
    char windowTitle[256];
    sprintf_s(windowTitle, "%s###KyrillosInternalMenu", LOC("menu.title"));
    const bool visible = ImGui::Begin(
        windowTitle, nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (visible)
    {
        ImGuiStorage *state = ImGui::GetStateStorage();
        const ImGuiID mainId = ImGui::GetID("ev0m_page");
        int pageIndex = state->GetInt(mainId, 0);
        if (pageIndex < 0 || pageIndex >= MenuLayout::PageCount)
            pageIndex = 0;
        const ImVec2 size = ImGui::GetWindowSize();
        constexpr float RAIL_WIDTH = 176.0f;
        constexpr Theme::IconKind PAGE_ICONS[MenuLayout::PageCount] = {
            Theme::IconKind::Flame, Theme::IconKind::Crosshair, Theme::IconKind::Eye,
            Theme::IconKind::Cube, Theme::IconKind::Sliders
        };
        Theme::Frame(RAIL_WIDTH, "Kyrillos", LOC("ui.chrome.internal"));
        Theme::DragZone("##drag_brand", ImVec2(0, 0), ImVec2(RAIL_WIDTH, 64));

        // ── Left rail: pages ──
        for (int i = 0; i < MenuLayout::PageCount; ++i)
        {
            ImGui::SetCursorPos(ImVec2(10, 76 + i * 42.0f));
            ImGui::PushID(i);
            if (Theme::RailItem("page", LOC(MenuLayout::PageKeys[i]), PAGE_ICONS[i],
                                pageIndex == i, RAIL_WIDTH - 20))
            {
                pageIndex = i;
                state->SetInt(mainId, pageIndex);
            }
            ImGui::PopID();
        }

        // ── Left rail footer: chat entry + credit ──
        {
            ImDrawList *d = ImGui::GetWindowDrawList();
            const ImVec2 wp = ImGui::GetWindowPos();
            d->AddLine(ImVec2(wp.x + 16, wp.y + size.y - 98),
                       ImVec2(wp.x + RAIL_WIDTH - 16, wp.y + size.y - 98), Theme::LineColor());
            ImGui::SetCursorPos(ImVec2(10, size.y - 90));
            if (Theme::RailItem("chat", LOC("chat.title"), Theme::IconKind::Chat, false,
                                RAIL_WIDTH - 20))
                GlobalChat::ToggleWindow();
            ImGui::PushFont(nullptr, 13.0f);
            const ImVec4 clip(wp.x + 18, wp.y + size.y - 44, wp.x + RAIL_WIDTH - 10,
                              wp.y + size.y);
            d->AddText(nullptr, 0.0f, ImVec2(wp.x + 18, wp.y + size.y - 38), Theme::TextMuted(),
                       LOC("menu.title"), nullptr, 0.0f, &clip);
            ImGui::PopFont();
        }

        const MenuLayout::Page page = static_cast<MenuLayout::Page>(pageIndex);
        ImGui::PushID(pageIndex);
        const ImGuiID sectionId = ImGui::GetID("ev0m_section");
        int sectionIndex = state->GetInt(sectionId, 0);
        if (sectionIndex < 0 || sectionIndex >= MenuLayout::SectionCount ||
            !MenuLayout::HasSection(page,
                                    static_cast<MenuLayout::Section>(sectionIndex)))
            sectionIndex = MenuLayout::FirstSection(page);

        // ── Header: page title, section tabs, close ──
        const float headerX = RAIL_WIDTH + 20.0f;
        const char *pageTitle = LOC(MenuLayout::PageKeys[pageIndex]);
        ImGui::PushFont(nullptr, 20.0f);
        const float titleWidth = ImGui::CalcTextSize(pageTitle).x;
        {
            const ImVec2 wp = ImGui::GetWindowPos();
            ImGui::GetWindowDrawList()->AddText(ImVec2(wp.x + headerX, wp.y + 18),
                                                Theme::TextPrimary(), pageTitle);
        }
        ImGui::PopFont();

        const char *sectionLabels[MenuLayout::SectionCount] = {};
        int sectionValues[MenuLayout::SectionCount] = {};
        int sectionCount = 0;
        int selectedTab = 0;
        for (int i = 0; i < MenuLayout::SectionCount; ++i)
        {
            if (!MenuLayout::HasSection(page, static_cast<MenuLayout::Section>(i)))
                continue;
            if (i == sectionIndex)
                selectedTab = sectionCount;
            sectionLabels[sectionCount] = LOC(MenuLayout::SectionKeys[i]);
            sectionValues[sectionCount] = i;
            ++sectionCount;
        }
        ImGui::SetCursorPos(ImVec2(headerX + titleWidth + 18.0f, 14));
        const int tabClicked =
                Theme::SegmentedTabs("##sections", sectionLabels, sectionCount, selectedTab);
        if (tabClicked >= 0)
        {
            sectionIndex = sectionValues[tabClicked];
            state->SetInt(sectionId, sectionIndex);
        }
        const float tabsEnd = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
        Theme::DragZone("##drag_header", ImVec2(tabsEnd + 8.0f, 0),
                        ImVec2(size.x - 52.0f - (tabsEnd + 8.0f), 56));

        ImGui::SetCursorPos(ImVec2(size.x - 46, 14));
        if (Theme::IconButton("##close", Theme::IconKind::Close, ImVec2(30, 30)))
            menuVisible = false;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", LOC("ui.action.close"));

        ImGui::SetCursorPos(ImVec2(headerX, 60));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::PushID(sectionIndex);
        if (ImGui::BeginChild(
            "##content",
            ImVec2(fmaxf(1, size.x - headerX - 16), fmaxf(1, size.y - 76)),
            ImGuiChildFlags_AlwaysUseWindowPadding))
        {
            const MenuLayout::Section section =
                    static_cast<MenuLayout::Section>(sectionIndex);
            Theme::CardFlow flow(MenuLayout::CardCount(page, section));
            for (const MenuLayout::Card &card: MenuLayout::Cards)
            {
                if (card.page != page || card.section != section)
                    continue;
                flow.Add(card.id, card.headingKey ? LOC(card.headingKey) : "", LOC(card.captionKey), [&]
                {
                    switch (card.group)
                    {
                        case MenuLayout::Group::Silent:
                        {
                            Theme::Checkbox(LOC("battle.aimbot.silent"), &isSilentAimbot);
                            {
                                char silentAutoBuf[256];
                                sprintf_s(silentAutoBuf, "%s##silent_auto",
                                          LOC("battle.aimbot.silent.auto_select_bone"));
                                Theme::Checkbox(silentAutoBuf,
                                                &SilentAimbot::g_silentAutoSelectBone);
                                if (SilentAimbot::g_silentAutoSelectBone)
                                    ImGui::BeginDisabled();
                                ImGui::TextWrapped("%s", LOC("battle.aimbot.silent.target"));
                                if (ImGui::BeginCombo(
                                    "##silent_target",
                                    LOC(BONE_KEY_NAMES[SilentAimbot::g_silentBoneIndex])))
                                {
                                    for (int i = 0; i < KNOWN_BONE_COUNT; i++)
                                    {
                                        const bool isSelected =
                                                (SilentAimbot::g_silentBoneIndex == i);
                                        if (ImGui::Selectable(LOC(BONE_KEY_NAMES[i]), isSelected))
                                            SilentAimbot::g_silentBoneIndex = i;
                                        if (isSelected)
                                            ImGui::SetItemDefaultFocus();
                                    }
                                    ImGui::EndCombo();
                                }
                                if (SilentAimbot::g_silentAutoSelectBone)
                                    ImGui::EndDisabled();
                                ImGui::TextWrapped("%s", LOC("battle.aimbot.silent.fov"));

                                Theme::SliderFloat("##silent_fov", &SilentAimbot::g_silentFov,
                                                   1.0f, 360.0f, LOC("ui.format.degree.float"),
                                                   ImGuiSliderFlags_None);

                                ImGui::TextDisabled("%s  /  %s", LOC("battle.aimbot.range.min"),
                                                    LOC("battle.aimbot.range.max"));
                                ImGui::TextWrapped("%s", LOC("battle.aimbot.silent.crosshair"));
                                if (ImGui::BeginCombo(
                                    "##silent_crosshair",
                                    LOC(SilentAimbot::CROSSHAIR_STYLE_KEYS
                                        [SilentAimbot::g_silentCrosshairStyle])))
                                {
                                    for (int i = 0; i < SilentAimbot::CROSSHAIR_STYLE_COUNT; i++)
                                    {
                                        const bool isSelected =
                                                (SilentAimbot::g_silentCrosshairStyle == i);
                                        if (ImGui::Selectable(
                                            LOC(SilentAimbot::CROSSHAIR_STYLE_KEYS[i]),
                                            isSelected))
                                            SilentAimbot::g_silentCrosshairStyle = i;
                                        if (isSelected)
                                            ImGui::SetItemDefaultFocus();
                                    }
                                    ImGui::EndCombo();
                                }
                            }
                            break;
                        }
                        case MenuLayout::Group::Accuracy:
                        {
                            Theme::Checkbox(LOC("battle.accuracy"), &isAccuracy);
                            Theme::Checkbox(LOC("battle.recoilless"), &isRecoilless);
                            break;
                        }
                        case MenuLayout::Group::Ammo:
                        {
                            Theme::Checkbox(LOC("battle.infinite_ammo"), &isInfiniteAmmo);
                            Theme::Checkbox(LOC("battle.change_bullet"), &isChangeBullet);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s", LOC("battle.change_bullet.tip"));
                            if (isChangeBullet)
                                ImGui::TextWrapped(
                                    "%s", LOC(ChangeBulletStatusKey(ChangeBullet::GetStatus())));
                            break;
                        }
                        case MenuLayout::Group::FireRate:
                        {
                            Theme::Checkbox(LOC("battle.rapid_fire"), &isRapidFire);
                            if (!isRapidFire)
                                isCustomFireRate = false;
                            ImGui::BeginDisabled(!isRapidFire);
                            Theme::Checkbox(LOC("battle.custom_fire_rate"),
                                            &isCustomFireRate);
                            {
                                int delay = CustomFireRate::g_fireDelayMs;
                                ImGui::TextWrapped("%s", LOC("battle.custom_fire_rate.delay"));

                                if (Theme::SliderInt("##custom_fire_rate_delay", &delay, 1,
                                                     1000, LOC("ui.format.ms.int")))
                                {
                                    InterlockedExchange(&CustomFireRate::g_fireDelayMs,
                                                        ConfigValidation::FireDelay(delay));
                                }
                            }
                            ImGui::EndDisabled();
                            Theme::Checkbox(LOC("battle.double_tap"), &isDoubleTap);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s", LOC("battle.double_tap.tips"));
                            break;
                        }
                        case MenuLayout::Group::Handling:
                        {
                            Theme::Checkbox(LOC("battle.no_pump"), &isNoPump);
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("battle.no_pump.tips"));
                            }
                            Theme::Checkbox(LOC("battle.instant_reload"), &isInstantReload);
                            {
                                // 加速倍率档位滑块（卡档位：拖动即吸附到最近预设档位，右侧标注倍率）。
                                ImGui::TextWrapped("%s", LOC("battle.instant_reload.speed"));

                                float cur = InstantReload::kReloadSpeedPresets
                                [ConfigValidation::ReloadIndex(
                                    InstantReload::g_reloadSpeedIndex)];
                                if (Theme::SliderFloat("##instant_reload_speed", &cur, 1.0f,
                                                       10000.0f,
                                                       LOC("ui.format.multiplier.integer"),
                                                       ImGuiSliderFlags_Logarithmic))
                                {
                                    int best = 0;
                                    float bd = 1e30f;
                                    for (int i = 0; i < InstantReload::kReloadSpeedPresetCount;
                                         i++)
                                    {
                                        const float d =
                                                fabsf(cur - InstantReload::kReloadSpeedPresets[i]);
                                        if (d < bd)
                                        {
                                            bd = d;
                                            best = i;
                                        }
                                    }
                                    InstantReload::g_reloadSpeedIndex = best;
                                }
                            }
                            break;
                        }
                        case MenuLayout::Group::Orientation:
                        {
                            Theme::Checkbox(LOC("battle.spinbot"), &isSpinbot);
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("battle.spinbot.tips"));
                            }
                            ImGui::TextWrapped("%s", LOC("battle.spinbot.yaw_step"));

                            if (Theme::SliderFloat("##spin_yaw_step", &Spinbot::yawStep,
                                                   1.0f, 360.0f, "%.0f deg",
                                                   ImGuiSliderFlags_None))
                            {
                                Spinbot::SetStep(Spinbot::yawStep);
                            }
                            ImGui::TextWrapped("%s", LOC("battle.spinbot.interval"));

                            if (Theme::SliderInt("##spin_interval", &Spinbot::intervalMs, 10,
                                                 1000, LOC("ui.format.ms.int"),
                                                 ImGuiSliderFlags_None))
                            {
                                Spinbot::SetInterval(Spinbot::intervalMs);
                            }
                            break;
                        }
                        case MenuLayout::Group::Position:
                        {
                            Theme::Checkbox(LOC("battle.ghost"), &isGhost);
                            Theme::Checkbox(LOC("battle.teleport_to_enemies_head"),
                                            &isTeleportToHead);

                            ImGui::TextDisabled("%s",
                                                LOC("battle.teleport_to_enemies_head.desc"));
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s",
                                                  LOC("battle.teleport_to_enemies_head.tips"));
                            }
                            if (isTeleportToHead && TeleportToHead::g_enemyCount > 0)
                            {
                                const int selectedIndex = TeleportToHead::g_selectedEnemyIndex;
                                const char *preview =
                                        selectedIndex >= 0 &&
                                        selectedIndex < TeleportToHead::g_enemyCount
                                            ? TeleportToHead::g_enemyLabels[selectedIndex]
                                            : LOC("battle.teleport_target.nearest");
                                if (ImGui::BeginCombo("##teleport_target", preview))
                                {
                                    if (ImGui::Selectable(LOC("battle.teleport_target.nearest"),
                                                          TeleportToHead::g_selectedEnemyIndex ==
                                                          -1))
                                        TeleportToHead::g_selectedEnemyIndex = -1;
                                    for (int i = 0; i < TeleportToHead::g_enemyCount && i < 128;
                                         i++)
                                    {
                                        const bool isSelected =
                                                (TeleportToHead::g_selectedEnemyIndex == i);
                                        ImGui::PushID(i);
                                        if (ImGui::Selectable(TeleportToHead::g_enemyLabels[i],
                                                              isSelected))
                                            TeleportToHead::g_selectedEnemyIndex = i;
                                        if (isSelected)
                                            ImGui::SetItemDefaultFocus();
                                        ImGui::PopID();
                                    }
                                    ImGui::EndCombo();
                                }
                            }
                            break;
                        }
                        case MenuLayout::Group::Advanced:
                        {
                            ImGui::TextWrapped("%s:", LOC("battle.crash"));
                            if (ImGui::RadioButton(LOC("battle.crash.global"),
                                                   crashMode == 1))
                            {
                                crashMode = (crashMode == 1) ? 0 : 1;
                            }
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("battle.crash.tips"));
                            }
                            if (ImGui::RadioButton(LOC("battle.crash.disconnect"),
                                                   crashMode == 2))
                            {
                                crashMode = (crashMode == 2) ? 0 : 2;
                            }
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("battle.crash.disconnect.tips"));
                            }
                            break;
                        }
                        case MenuLayout::Group::Aim:
                        {
                            Theme::Checkbox(LOC("battle.aimbot"), &isAimbot);
                            {
                                ImGui::TextWrapped("%s", LOC("battle.aimbot.range"));

                                Theme::SliderFloat("##aimbot_fov", &Aimbot::g_aimFov, 1.0f,
                                                   360.0f, LOC("ui.format.degree.float"),
                                                   ImGuiSliderFlags_None);

                                ImGui::TextDisabled("%s  /  %s", LOC("battle.aimbot.range.min"),
                                                    LOC("battle.aimbot.range.max"));
                                char aimAutoBuf[256];
                                sprintf_s(aimAutoBuf, "%s##aim_auto",
                                          LOC("battle.aimbot.auto_select_bone"));
                                Theme::Checkbox(aimAutoBuf, &Aimbot::g_aimAutoSelectBone);
                                char aimObstacleBuf[256];
                                sprintf_s(aimObstacleBuf, "%s##aim_obstacle",
                                          LOC("battle.aimbot.use_obstacle_check"));
                                Theme::Checkbox(aimObstacleBuf,
                                                &Aimbot::g_aimUseObstacleCheck);
                                if (Aimbot::g_aimAutoSelectBone)
                                    ImGui::BeginDisabled();
                                ImGui::TextWrapped("%s", LOC("battle.aimbot.target"));
                                if (ImGui::BeginCombo(
                                    "##aimbot_target",
                                    LOC(BONE_KEY_NAMES[Aimbot::g_aimBoneIndex])))
                                {
                                    for (int i = 0; i < KNOWN_BONE_COUNT; i++)
                                    {
                                        bool isSelected = (Aimbot::g_aimBoneIndex == i);
                                        if (ImGui::Selectable(LOC(BONE_KEY_NAMES[i]), isSelected))
                                            Aimbot::g_aimBoneIndex = i;
                                        if (isSelected)
                                            ImGui::SetItemDefaultFocus();
                                    }
                                    ImGui::EndCombo();
                                }
                                if (Aimbot::g_aimAutoSelectBone)
                                    ImGui::EndDisabled();
                                ImGui::TextWrapped("%s", LOC("battle.aimbot.smoothness"));

                                Theme::SliderFloat("##aimbot_smoothness", &Aimbot::smooth,
                                                   0.00f, 1.00f, "%.2f",
                                                   ImGuiSliderFlags_None);

                                ImGui::TextDisabled("%s  /  %s",
                                                    LOC("battle.aimbot.smoothness.hard"),
                                                    LOC("battle.aimbot.smoothness.smooth"));
                                char aimDynSmoothBuf[256];
                                sprintf_s(aimDynSmoothBuf, "%s##aim_dyn_smooth",
                                          LOC("battle.aimbot.dynamic_smooth"));
                                Theme::Checkbox(aimDynSmoothBuf, &Aimbot::g_aimDynamicSmooth);

                                // ── Aim key: activation mode + key binding ──
                                ImGui::TextWrapped("%s", LOC("battle.aimbot.key.mode"));
                                static const char *AIM_KEY_MODE_KEYS[] = {
                                    "battle.aimbot.key.mode.hold",
                                    "battle.aimbot.key.mode.toggle"
                                };
                                if (ImGui::BeginCombo("##aimbot_key_mode",
                                                      LOC(AIM_KEY_MODE_KEYS[GetAimKeyMode()])))
                                {
                                    for (int i = 0; i < 2; i++)
                                    {
                                        const bool isSelected = (GetAimKeyMode() == i);
                                        if (ImGui::Selectable(LOC(AIM_KEY_MODE_KEYS[i]), isSelected))
                                            SetAimKeyMode(i);
                                        if (isSelected)
                                            ImGui::SetItemDefaultFocus();
                                    }
                                    ImGui::EndCombo();
                                }
                                // Key binding (capture handshake; may be a mouse button).
                                if (IsAimKeyCapturing())
                                {
                                    ImGui::TextWrapped("%s", LOC("battle.aimbot.key.capturing"));
                                    if (ImGui::Button(LOC("battle.aimbot.key.cancel")))
                                        CancelAimKeyCapture();
                                    TrackCaptureCancel(NativeMenuInput::CaptureBinding::Aim);
                                } else
                                {
                                    char aimKeyBuf[64];
                                    sprintf_s(aimKeyBuf, "%s: %s", LOC("battle.aimbot.key"),
                                              GetAimKeyName());
                                    if (ImGui::Button(aimKeyBuf))
                                        RequestAimKeyCapture();
                                }
                            }
                            break;
                        }
                        case MenuLayout::Group::AutoTrigger:
                        {
                            Theme::Checkbox(LOC("battle.auto_trigger"), &isAutoTrigger);
                            {
                                static constexpr const char *keys[] = {
                                    "battle.auto_trigger.mode.weapon",
                                    "battle.auto_trigger.mode.input",
                                    "battle.auto_trigger.mode.interval"
                                };
                                int mode = AutoTriggerConfig::NormalizeMode(AutoTrigger::g_mode);
                                ImGui::Indent();
                                for (int i = 0; i < 3; ++i)
                                {
                                    if (ImGui::RadioButton(LOC(keys[i]), mode == i))
                                    {
                                        mode = i;
                                        InterlockedExchange(&AutoTrigger::g_mode, mode);
                                    }
                                }
                                if (mode == AutoTriggerConfig::IndependentInterval)
                                {
                                    int delay = AutoTriggerConfig::NormalizeInterval(
                                        AutoTrigger::g_intervalMs);
                                    ImGui::TextWrapped("%s", LOC("battle.auto_trigger.interval"));
                                    if (Theme::SliderIntSteps("##auto_trigger_interval", &delay,
                                                              1000, 50, LOC("ui.format.ms.int")))
                                        InterlockedExchange(&AutoTrigger::g_intervalMs, delay);
                                }
                                ImGui::Unindent();
                            }
                            break;
                        }
                        case MenuLayout::Group::EspMaster:
                        {
                            Theme::Checkbox(LOC("esp.enable"), &isESP);
                            Theme::Checkbox(LOC("esp.enemy"), &isShowEnemy);
                            Theme::Checkbox(LOC("esp.friend"), &isShowFriend);
                            // ESP 渲染方式：0=ImGui 顶层绘制，1=游戏内部绘制。
                            {
                                const char *renderLabel = (g_EspRenderMode == 1)
                                                              ? LOC("esp.render_mode.scene")
                                                              : LOC("esp.render_mode.overlay");
                                ImGui::TextWrapped("%s", LOC("esp.render_mode"));
                                if (ImGui::BeginCombo("##esp_render_mode", renderLabel))
                                {
                                    if (ImGui::Selectable(LOC("esp.render_mode.overlay"),
                                                          g_EspRenderMode == 0))
                                        g_EspRenderMode = 0;
                                    if (ImGui::Selectable(LOC("esp.render_mode.scene"),
                                                          g_EspRenderMode == 1))
                                        g_EspRenderMode = 1;
                                    ImGui::EndCombo();
                                }
                            }
                            if (ImGui::Button(LOC("esp.style.reset")))
                                g_EspStyle = EspStyleConfig::Defaults();
                            ImGui::SameLine();
                            if (ImGui::Button(LOC("esp.preview.open")))
                                EspPreview::Toggle();
                            DrawEspStyleFold(VisualsLayout::BlockMasterGlobal);
                            DrawEspStyleFold(VisualsLayout::BlockMasterScene);
                            break;
                        }
                        case MenuLayout::Group::EspBox:
                        {
                            DrawEspStyleBlock(VisualsLayout::BlockBox, 1);
                            Theme::Checkbox(LOC("esp.corner_box"), &isCornerBox);
                            Theme::Checkbox(LOC("esp.box_3d"), &isBox3D);
                            Theme::ColorRow("enemy_box", LOC("esp.box_color.enemy"), g_EnemyBoxColor);
                            Theme::ColorRow("friend_box", LOC("esp.box_color.friend"), g_FriendBoxColor);
                            Theme::SliderFloat(LOC("esp.corner_length"), &g_CornerLength,
                                               4.0f, 40.0f, "%.1f");
                            DrawEspStyleFold(VisualsLayout::BlockBox);
                            break;
                        }
                        case MenuLayout::Group::EspSkeleton:
                        {
                            DrawEspStyleBlock(VisualsLayout::BlockSkeleton, 1);
                            Theme::ColorRow("bone", LOC("esp.bone_color"), g_BoneColor);
                            Theme::ColorRow("joint", LOC("esp.joint_color"), g_JointColor);
                            DrawEspStyleFold(VisualsLayout::BlockSkeleton);
                            break;
                        }
                        case MenuLayout::Group::EspHealth:
                        {
                            Theme::Checkbox(LOC("esp.show_health"), &isShowPlayerHealth);
                            DrawEspStyleBlock(VisualsLayout::BlockHealth, 1);
                            Theme::SliderFloat(LOC("esp.healthbar_width"), &g_HealthBarWidth,
                                               1.0f, 20.0f, "%.1f");
                            Theme::SliderFloat(LOC("esp.hp_text_size"), &g_HpTextSize, 8.0f,
                                               30.0f, "%.1f");
                            DrawEspStyleFold(VisualsLayout::BlockHealth);
                            break;
                        }
                        case MenuLayout::Group::EspText:
                        {
                            Theme::Checkbox(LOC("esp.show_nickname"), &isShowPlayerNickname);
                            Theme::Checkbox(LOC("esp.show_dogtag"), &isShowPlayerDogTag);
                            Theme::Checkbox(LOC("esp.show_position"), &isShowPlayerPosition);
                            Theme::CheckboxColor(LOC("esp.show_distance"), &isShowDistance, "distance",
                                                 g_DistanceColor);
                            Theme::SliderFloat(LOC("esp.distance_text_size"),
                                               &g_DistanceTextSize, 8.0f, 30.0f, "%.1f");
                            DrawEspStyleFold(VisualsLayout::BlockText);
                            break;
                        }
                        case MenuLayout::Group::EspSnapline:
                        {
                            // Snapline 位置模式 + 线样式。
                            {
                                const char *modeLabel =
                                        (g_SnaplineMode == 0)
                                            ? LOC("esp.snapline_mode.top")
                                            : (g_SnaplineMode == 1)
                                                  ? LOC("esp.snapline_mode.bottom")
                                                  : LOC("esp.snapline_mode.off");
                                ImGui::TextWrapped("%s", LOC("esp.snapline_mode"));
                                if (ImGui::BeginCombo("##snapline_mode", modeLabel))
                                {
                                    if (ImGui::Selectable(LOC("esp.snapline_mode.top"),
                                                          g_SnaplineMode == 0))
                                        g_SnaplineMode = 0;
                                    if (ImGui::Selectable(LOC("esp.snapline_mode.bottom"),
                                                          g_SnaplineMode == 1))
                                        g_SnaplineMode = 1;
                                    if (ImGui::Selectable(LOC("esp.snapline_mode.off"),
                                                          g_SnaplineMode == 2))
                                        g_SnaplineMode = 2;
                                    ImGui::EndCombo();
                                }
                            }
                            {
                                const char *styleLabel = (g_SnaplineDashed == 0)
                                                             ? LOC("esp.snapline_style.solid")
                                                             : (g_SnaplineDashed == 1)
                                                                   ? LOC("esp.snapline_style.dashed")
                                                                   : LOC("esp.snapline_style.animated");
                                ImGui::TextWrapped("%s", LOC("esp.snapline_style"));
                                if (ImGui::BeginCombo("##snapline_style", styleLabel))
                                {
                                    if (ImGui::Selectable(LOC("esp.snapline_style.solid"),
                                                          g_SnaplineDashed == 0))
                                        g_SnaplineDashed = 0;
                                    if (ImGui::Selectable(LOC("esp.snapline_style.dashed"),
                                                          g_SnaplineDashed == 1))
                                        g_SnaplineDashed = 1;
                                    if (ImGui::Selectable(LOC("esp.snapline_style.animated"),
                                                          g_SnaplineDashed == 2))
                                        g_SnaplineDashed = 2;
                                    ImGui::EndCombo();
                                }
                            }
                            Theme::SliderFloat(LOC("esp.snapline_width"), &g_SnaplineWidth,
                                               0.5f, 6.0f, "%.1f");
                            DrawEspStyleFold(VisualsLayout::BlockSnapline);
                            break;
                        }
                        case MenuLayout::Group::EspArrow:
                        {
                            Theme::CheckboxColor(LOC("esp.show_arrow"), &isShowArrow, "arrow", g_ArrowColor);
                            Theme::Checkbox(LOC("esp.arrow_on_friend"), &isArrowOnFriend);
                            Theme::SliderFloat(LOC("esp.arrow_size"), &g_ArrowSize, 6.0f,
                                               40.0f, "%.1f");
                            DrawEspStyleFold(VisualsLayout::BlockArrow);
                            break;
                        }
                        case MenuLayout::Group::EspDirection:
                        {
                            Theme::Checkbox(LOC("esp.direction_indicator"), &isDirectionIndicator);
                            Theme::SliderFloat(LOC("esp.direction_arrow_size"),
                                               &g_DirectionArrowSize, 12.0f, 60.0f, "%.1f");
                            Theme::SliderFloat(LOC("esp.direction_distance"),
                                               &g_DirectionDistance, 1.0f, 200.0f, "%.1f");
                            DrawEspStyleFold(VisualsLayout::BlockDirection);
                            break;
                        }
                        case MenuLayout::Group::ChamsObject:
                        {
                            Theme::Checkbox(LOC("battle.chams"), &isChams);
                            const int slotId = ChamsSelectedSlotId();
                            const char *slotLabels[kChamsVisibleSlotCount] = {};
                            for (int i = 0; i < kChamsVisibleSlotCount; ++i)
                                slotLabels[i] = LOC(kChamsSlotKeys[i]);
                            Theme::SliderLabel(LOC("chams.slot"));
                            ImGui::Combo("##chams_slot", &g_ChamsSlotIndex, slotLabels, kChamsVisibleSlotCount);
                            auto &slot = g_ChamsSettings.slots[slotId];
                            ChamsCheck("chams.enabled", slot.enabled);
                            if (slotId >= ChamsConfig::SlotRagdoll)
                                ChamsCheck("chams.ignore_z", slot.ignoreZ);
                            g_ChamsSettings = ChamsConfig::Normalize(g_ChamsSettings);
                            break;
                        }
                        case MenuLayout::Group::ChamsBase:
                        {
                            DrawChamsMaterial(g_ChamsSettings.slots[ChamsSelectedSlotId()].base);
                            g_ChamsSettings = ChamsConfig::Normalize(g_ChamsSettings);
                            break;
                        }
                        case MenuLayout::Group::ChamsOverlay:
                        {
                            DrawChamsMaterial(g_ChamsSettings.slots[ChamsSelectedSlotId()].overlay);
                            g_ChamsSettings = ChamsConfig::Normalize(g_ChamsSettings);
                            break;
                        }
                        case MenuLayout::Group::ChamsGlobal:
                        {
                            auto &s = g_ChamsSettings;
                            ChamsCheck("chams.double_sided", s.doubleSided);
                            ChamsCheck("chams.preserve_original", s.preserveOriginal);
                            const char *modeLabels[3] = {
                                LOC("chams.custom"), LOC("chams.health"), LOC("chams.rainbow")
                            };
                            Theme::SliderLabel(LOC("chams.color_mode"));
                            ImGui::Combo("##chams_color_mode", &s.colorMode, modeLabels, 3);
                            Theme::SliderInt(LOC("chams.max_distance"), &s.maxDistance, 0, 5000);
                            if (ImGui::CollapsingHeader(LOC("visuals.advanced")))
                            {
                                ChamsCheck("chams.pulse", s.pulse);
                                Theme::SliderInt(LOC("chams.pulse_speed"), &s.pulseSpeed, 10, 400);
                                Theme::SliderInt(LOC("chams.pulse_minimum"), &s.pulseMinimum, 0, 100);
                                Theme::SliderInt(LOC("chams.rainbow_speed"), &s.rainbowSpeed, 10, 400);
                                Theme::SliderInt(LOC("chams.ragdoll_fade"), &s.ragdollFadeMs, 0, 5000);
                            }
                            if (ImGui::Button(LOC("chams.reset")))
                                s = ChamsConfig::Defaults();
                            s = ChamsConfig::Normalize(s);
                            break;
                        }
                        case MenuLayout::Group::ChamsGhost:
                        {
                            auto &s = g_ChamsSettings;
                            ChamsCheck("chams.backtrack_trail", s.backtrackTrail);
                            Theme::SliderInt(LOC("chams.backtrack_step"), &s.backtrackStepMs, 16, 200);
                            Theme::SliderInt(LOC("chams.onshot_ms"), &s.onShotMs, 100, 3000);
                            Theme::SliderInt(LOC("chams.ghost_thickness"), &s.ghostThickness, 20, 300);
                            s = ChamsConfig::Normalize(s);
                            break;
                        }
                        case MenuLayout::Group::WorldVision:
                        {
                            Theme::Checkbox(LOC("battle.radar"), &isRadar);
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOC("battle.radar.tips"));
                            Theme::CheckboxColor(LOC("battle.wallhack"), &isWallhack, "wallhack", g_WallhackColor);
                            Theme::Checkbox(LOC("battle.third_person"), &isThirdPerson);
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOC("battle.third_person.tips"));
                            Theme::Checkbox(LOC("battle.thermal_vision"), &isThermalVision);
                            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", LOC("battle.thermal_vision.tips"));
                            break;
                        }
                        case MenuLayout::Group::WorldAim:
                        {
                            Theme::ColorRow("fov", LOC("esp.fov_circle"), g_FovCircleColor);
                            Theme::ColorRow("aimLine", LOC("battle.traceline.color"), g_AimLineColor);
                            ImGui::TextWrapped("%s", LOC("battle.traceline.style"));
                            if (ImGui::BeginCombo("##aim_line_style",
                                                  LOC(AIM_LINE_STYLE_KEYS[g_AimLineStyle])))
                            {
                                for (int i = 0; i < AIM_LINE_STYLE_COUNT; i++)
                                {
                                    const bool isSelected = (g_AimLineStyle == i);
                                    if (ImGui::Selectable(LOC(AIM_LINE_STYLE_KEYS[i]),
                                                          isSelected))
                                        g_AimLineStyle = i;
                                    if (isSelected)
                                        ImGui::SetItemDefaultFocus();
                                }
                                ImGui::EndCombo();
                            }
                            Theme::SliderFloat(LOC("battle.traceline.width"),
                                               &g_AimLineWidth, 1.0f, 5.0f, "%.1f");
                            DrawEspStyleFold(VisualsLayout::BlockAimMarkers);
                            break;
                        }
                        case MenuLayout::Group::WorldItems:
                        {
                            DrawEspStyleBlock(VisualsLayout::BlockItems, 1);
                            DrawEspStyleFold(VisualsLayout::BlockItems);
                            break;
                        }
                        case MenuLayout::Group::Session:
                        {
                            Theme::Checkbox(LOC("general.bot_lobby"), &isBotRoom);
                            break;
                        }
                        case MenuLayout::Group::Speed:
                        {
                            Theme::Checkbox(LOC("general.speed_hack"), &isSpeedHack);
                            ImGui::TextWrapped("%s", LOC("general.speed_hack.multiplier"));
                            Theme::SliderFloat("##speed_hack", &speedHackMultiplier, 0.5f,
                                               32.0f, LOC("ui.format.multiplier.float"),
                                               ImGuiSliderFlags_None);
                            Theme::Checkbox(LOC("battle.fast_movement"), &isFastMovement);
                            ImGui::TextWrapped("%s", LOC("battle.fast_movement.desc"));

                            Theme::SliderFloat("##move_speed", &FastMovement::speed, 1.0f,
                                               20.0f, "%.1f", ImGuiSliderFlags_None);
                            break;
                        }
                        case MenuLayout::Group::Movement:
                        {
                            Theme::Checkbox(LOC("battle.fly_hack"), &isFlyHack);
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("battle.fly_hack.tips"));
                            }
                            // 上升键设置（capture handshake，注入器侧捕获后回写
                            // flyUpKeyName）。

                            ImGui::PushID("fly_up");
                            if (IsFlyUpKeyCapturing())
                            {
                                ImGui::TextWrapped("%s", LOC("battle.fly_hack.up.capturing"));
                                if (ImGui::Button(LOC("battle.aimbot.key.cancel")))
                                    CancelFlyUpKeyCapture();
                                TrackCaptureCancel(NativeMenuInput::CaptureBinding::FlyUp);
                            } else
                            {
                                char flyUpBuf[64];
                                sprintf_s(flyUpBuf, "%s: %s", LOC("battle.fly_hack.up"),
                                          GetFlyUpKeyName());
                                if (ImGui::Button(flyUpBuf))
                                    RequestFlyUpKeyCapture();
                            }
                            ImGui::PopID();
                            // 下降键设置。
                            ImGui::PushID("fly_down");

                            if (IsFlyDownKeyCapturing())
                            {
                                ImGui::TextWrapped("%s", LOC("battle.fly_hack.down.capturing"));
                                if (ImGui::Button(LOC("battle.aimbot.key.cancel")))
                                    CancelFlyDownKeyCapture();
                                TrackCaptureCancel(NativeMenuInput::CaptureBinding::FlyDown);
                            } else
                            {
                                char flyDownBuf[64];
                                sprintf_s(flyDownBuf, "%s: %s", LOC("battle.fly_hack.down"),
                                          GetFlyDownKeyName());
                                if (ImGui::Button(flyDownBuf))
                                    RequestFlyDownKeyCapture();
                            }
                            ImGui::PopID();
                            ImGui::TextWrapped("%s", LOC("battle.fly_hack.step"));

                            Theme::SliderFloat("##fly_step", &FlyHack::step, 0.1f, 10.0f,
                                               "%.2f", ImGuiSliderFlags_None);
                            Theme::Checkbox(LOC("battle.under_map"), &isUnderMap);
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("battle.under_map.tips"));
                            }
                            Theme::Checkbox(LOC("battle.no_clip"), &isNoClip);
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("battle.no_clip.tips"));
                            }
                            break;
                        }
                        case MenuLayout::Group::Account:
                        {
                            Theme::Checkbox(LOC("misc.unlock_core_slot"), &isUnlockCoreSlot);
                            Theme::Checkbox(LOC("misc.unlimited_armor"), &isUnlimitedArmor);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s", LOC("misc.unlimited_armor.tips"));
                            CorePropertiesModifier::RenderInternal();
                            Theme::Checkbox(LOC("misc.battle_pass"), &isBattlePass);
                            Theme::Checkbox(LOC("misc.unlock_items"), &isUnlockItems);
                            if (isUnlockItems)
                            {
                                ImGui::TextWrapped("%s", LOC("misc.unlock_items.desc"));
                                const auto diag = UnlockItems::GetDiagnostics();
                                ImGui::Text("UnlockItems v%lu state=%d error=%lu items=%lu killsigns=%lu masks=%lu",
                                            static_cast<unsigned long>(diag.version), static_cast<int>(diag.state),
                                            static_cast<unsigned long>(diag.error),
                                            static_cast<unsigned long>(diag.items),
                                            static_cast<unsigned long>(diag.killsigns),
                                            static_cast<unsigned long>(diag.masks));
                                ImGui::Text("Quantity %lu/%lu | Owned %lu/%lu | Remote: unverified",
                                            static_cast<unsigned long>(diag.overrides[0]),
                                            static_cast<unsigned long>(diag.queries[0]),
                                            static_cast<unsigned long>(diag.overrides[1]),
                                            static_cast<unsigned long>(diag.queries[1]));
                                ImGui::Text("Equip capture %lu/%lu | Enable %lu/%lu | Receive %lu/%lu | Send %lu/%lu",
                                            static_cast<unsigned long>(diag.equipCalls[0]),
                                            static_cast<unsigned long>(diag.equipCalls[1]),
                                            static_cast<unsigned long>(diag.equipChanges[2]),
                                            static_cast<unsigned long>(diag.equipCalls[2]),
                                            static_cast<unsigned long>(diag.equipChanges[3]),
                                            static_cast<unsigned long>(diag.equipCalls[3]),
                                            static_cast<unsigned long>(diag.equipChanges[4]),
                                            static_cast<unsigned long>(diag.equipCalls[4]));
                                ImGui::Text("Msg32 copy %lu/%lu | Killsign capture %lu/%lu",
                                            static_cast<unsigned long>(diag.equipChanges[5]),
                                            static_cast<unsigned long>(diag.equipCalls[5]),
                                            static_cast<unsigned long>(diag.equipChanges[6]),
                                            static_cast<unsigned long>(diag.equipCalls[6]));
                                ImGui::Text("Trace %lu | Serializer input %lu/%lu | RX32 event %lu",
                                            static_cast<unsigned long>(diag.traceCount),
                                            static_cast<unsigned long>(diag.equipCalls[7]),
                                            static_cast<unsigned long>(diag.equipCalls[8]),
                                            static_cast<unsigned long>(diag.lastReceived32.event));
                                const auto traceLine = [](const char *label, const UnlockItems::TraceRecord &r,
                                                          bool wanted)
                                {
                                    if (!r.event)
                                    {
                                        ImGui::Text("%s: not captured", label);
                                        return;
                                    }
                                    const auto &f = wanted ? r.wanted : r.native;
                                    ImGui::TextWrapped(
                                        "%s #%lu cls=%lu auth=%lu valid=%X paint=%lu/%lu body=%08X+%08X mask=%08X+%08X sign=%08X",
                                        label, static_cast<unsigned long>(r.event),
                                        static_cast<unsigned long>(r.classIndex),
                                        static_cast<unsigned long>(r.authority), f.present,
                                        static_cast<unsigned long>(f.paint0), static_cast<unsigned long>(f.paint1),
                                        f.bodyBase, f.bodyOverride, f.maskBase, f.maskOverride, f.killsign);
                                };
                                const auto &latest = diag.lastSerializer.event
                                                         ? diag.lastSerializer
                                                         : diag.lastReceived32;
                                traceLine("Wanted", latest, true);
                                traceLine("TX input (not delivery)", diag.lastSerializer, false);
                                traceLine("RX original (pre-local)", diag.lastReceived32, false);
                            }
                            Theme::Checkbox(LOC("misc.end_events"), &isEndEvents);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s", LOC("misc.end_events.desc"));
                            Theme::Checkbox(LOC("misc.assassination_mission"),
                                            &isAssassination);
                            break;
                        }
                        case MenuLayout::Group::Vip:
                        {
                            Theme::Checkbox(LOC("misc.vip"), &isVIP);

                            Theme::Hint(LOC("misc.vip.desc"));
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("misc.vip.tips"));
                            }
                            break;
                        }
                        case MenuLayout::Group::Revive:
                        {
                            Theme::Checkbox(LOC("protection.revive"), &isRevive);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s", LOC("protection.revive.tips"));
                            if (isRevive)
                            {
                                Theme::Checkbox(LOC("protection.revive.repeat"),
                                                &Revive::repeat);
                                Theme::SliderIntSteps(LOC("protection.revive.interval"),
                                                      &Revive::intervalMs, 3000, 100,
                                                      LOC("ui.format.ms.int"));
                                if (ImGui::CollapsingHeader(
                                    LOC("protection.revive.conditions")))
                                {
                                    auto &c = Revive::conditions;
                                    auto check = [](const char *key, unsigned bit, unsigned &mask)
                                    {
                                        bool enabled = (mask & bit) != 0;
                                        if (Theme::Checkbox(LOC(key), &enabled))
                                        {
                                            if (enabled)
                                                mask |= bit;
                                            else
                                                mask &= ~bit;
                                        }
                                    };
                                    ImGui::TextWrapped("%s",
                                                       LOC("protection.revive.conditions.tips"));
                                    check("protection.revive.conditions.health",
                                          ReviveConditions::Health, c.flags);
                                    if (c.flags & ReviveConditions::Health)
                                    {
                                        ImGui::Indent();
                                        Theme::SliderFloat(
                                            LOC("protection.revive.conditions.health_value"),
                                            &c.healthThreshold, 0.0f, 100.0f, "%.0f");
                                        ImGui::Unindent();
                                    }
                                    check("protection.revive.conditions.reserve",
                                          ReviveConditions::Reserve, c.flags);
                                    if (c.flags & ReviveConditions::Reserve)
                                    {
                                        ImGui::Indent();
                                        check("protection.revive.conditions.primary",
                                              ReviveConditions::Primary, c.weapons);
                                        check("protection.revive.conditions.secondary",
                                              ReviveConditions::Secondary, c.weapons);
                                        ImGui::TextWrapped(
                                            "%s", LOC("protection.revive.conditions.weapons_tip"));
                                        ImGui::Unindent();
                                    }
                                    check("protection.revive.conditions.grenades",
                                          ReviveConditions::Grenades, c.flags);
                                    check("protection.revive.conditions.nearby",
                                          ReviveConditions::Nearby, c.flags);
                                    if (c.flags & ReviveConditions::Nearby)
                                    {
                                        ImGui::Indent();
                                        Theme::SliderFloat(
                                            LOC("protection.revive.conditions.distance"),
                                            &c.nearbyMeters, 0.0f, 5.0f, "%.1f m");
                                        ImGui::Unindent();
                                    }
                                }
                                if (ImGui::Button(LOC("protection.revive.now")))
                                    Revive::Trigger();
                                ImGui::TextWrapped("%s", ReviveStatusText(Revive::GetStatus()));
                            }
                            break;
                        }
                        case MenuLayout::Group::Respawn:
                        {
                            Theme::Checkbox(LOC("battle.fast_respawn"), &isFastRespawn);
                            Theme::Checkbox(LOC("protection.respawn"), &isRespawn);
                            if (ImGui::IsItemHovered())
                            {
                                ImGui::SetTooltip("%s", LOC("protection.respawn.tips"));
                            }
                            if (ImGui::RadioButton(LOC("protection.respawn.method.keypress"),
                                                   Respawn::isTriggerRespawnByKey))
                            {
                                Respawn::isTriggerRespawnByTimer = false;
                                Respawn::isTriggerRespawnByHealthThreshold = false;
                                Respawn::isTriggerRespawnByKey = true;
                            }
                            // ── Respawn hotkey setting (only relevant for keypress mode) ──
                            if (Respawn::isTriggerRespawnByKey)
                            {
                                if (IsRespawnKeyCapturing())
                                {
                                    ImGui::TextWrapped("%s",
                                                       LOC("protection.respawn.hotkey.capturing"));
                                    if (ImGui::Button(LOC("protection.respawn.hotkey.cancel")))
                                        CancelRespawnKeyCapture();
                                    TrackCaptureCancel(NativeMenuInput::CaptureBinding::Respawn);
                                } else
                                {
                                    char hotkeyBuf[64];
                                    sprintf_s(hotkeyBuf, "%s: %s", LOC("protection.respawn.hotkey"),
                                              GetRespawnKeyName());
                                    if (ImGui::Button(hotkeyBuf))
                                        RequestRespawnKeyCapture();
                                }
                            }
                            if (ImGui::RadioButton(LOC("protection.respawn.method.interval"),
                                                   Respawn::isTriggerRespawnByTimer))
                            {
                                Respawn::isTriggerRespawnByTimer = true;
                                Respawn::isTriggerRespawnByHealthThreshold = false;
                                Respawn::isTriggerRespawnByKey = false;
                            }
                            if (Respawn::isTriggerRespawnByTimer)
                            {
                                Theme::SliderInt("##respawn_interval",
                                                 &Respawn::g_RespawnIntervalMs, 100, 10000,
                                                 LOC("ui.format.ms.int"));
                            }
                            if (ImGui::RadioButton(
                                LOC("protection.respawn.method.health"),
                                Respawn::isTriggerRespawnByHealthThreshold))
                            {
                                Respawn::isTriggerRespawnByTimer = false;
                                Respawn::isTriggerRespawnByHealthThreshold = true;
                                Respawn::isTriggerRespawnByKey = false;
                            }
                            if (Respawn::isTriggerRespawnByHealthThreshold)
                            {
                                Theme::SliderFloat("##respawn_hp", &Respawn::healthThreshold,
                                                   34.0f, 134.0f, "%.0f HP");
                            }
                            break;
                        }
                        case MenuLayout::Group::Match:
                        {
                            ImGui::TextWrapped("%s", LOC("protection.change_match.desc"));
                            if (ImGui::Button(LOC("protection.change_match")))
                                ChangeMatch::Trigger();
                            ImGui::TextWrapped("%s", LOC("protection.team_switch.desc"));
                            if (ImGui::Button(LOC("protection.team_switch")))
                                TeamSwitch::Trigger();
                            Theme::Checkbox(LOC("protection.auto_team_switch"),
                                            &TeamSwitch::autoEnabled);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s", LOC("protection.auto_team_switch.tips"));
                            break;
                        }
                        case MenuLayout::Group::Zombie:
                        {
                            Theme::Checkbox(LOC("misc.zombie.all_weapons"),
                                            &ZombieEvent::allWeaponsEnabled);
                            if (ImGui::IsItemHovered())
                                ImGui::SetTooltip("%s", LOC("misc.zombie.all_weapons.tips"));
                            if (ZombieEvent::allWeaponsEnabled)
                            {
                                const ZombieEvent::Status zombieStatus = ZombieEvent::GetStatus();
                                const char *zombieText = LOC("misc.zombie.status.waiting");
                                char zombieActive[512];
                                if (zombieStatus.state == ZombieEvent::State::Active)
                                {
                                    sprintf_s(zombieActive, LOC("misc.zombie.status.active"),
                                              static_cast<unsigned>(zombieStatus.patchedWeapons));
                                    zombieText = zombieActive;
                                } else if (zombieStatus.state == ZombieEvent::State::SignatureMissing)
                                {
                                    zombieText = LOC("misc.zombie.status.signature");
                                } else if (zombieStatus.state == ZombieEvent::State::WriteFailed)
                                {
                                    zombieText = LOC("misc.zombie.status.write_failed");
                                }
                                Theme::Hint(zombieText);
                            }
                            break;
                        }
                        case MenuLayout::Group::Stability:
                        {
                            Theme::Checkbox(LOC("protection.anti_freeze"), &isAntiFreeze);
                            Theme::Checkbox(LOC("protection.anti_crash"), &isAntiCrash);
                            break;
                        }
                        case MenuLayout::Group::Appearance:
                        {
                            Theme::ThemePicker();
                            break;
                        }
                        case MenuLayout::Group::Language:
                        {
                            {
                                static int currentLang = -1;
                                if (currentLang < 0)
                                {
                                    const char *cur = Language::Instance().GetCurrentLanguage();
                                    for (int i = 0; i < IM_ARRAYSIZE(languages); i += 2)
                                    {
                                        if (strcmp(languages[i], cur) == 0)
                                        {
                                            currentLang = i / 2;
                                            break;
                                        }
                                    }
                                    if (currentLang < 0)
                                        currentLang = 0;
                                }
                                for (int i = 0; i < IM_ARRAYSIZE(languages); i += 2)
                                {
                                    if (ImGui::RadioButton(LOC(languages[i + 1]),
                                                           currentLang == i / 2))
                                    {
                                        currentLang = i / 2;
                                        strncpy_s(g_PendingLanguage, sizeof(g_PendingLanguage),
                                                  languages[i], _TRUNCATE);
                                        g_LanguageChangePending = true;
                                    }
                                }
                            }
                            break;
                        }
                        case MenuLayout::Group::Opacity:
                        {
                            {
                                Theme::SliderFloat(LOC("settings.focused"), &g_FocusedAlpha,
                                                   0.1f, 1.0f, "%.2f");
                                Theme::SliderFloat(LOC("settings.unfocused"),
                                                   &g_UnfocusedAlpha, 0.1f, 1.0f, "%.2f");
                                Theme::SliderFloat(LOC("settings.transition"),
                                                   &g_AlphaTransitionSpeed, 1.0f, 20.0f,
                                                   "%.1f");

                                if (ImGui::Button(LOC("settings.apply")))
                                {
                                    g_TargetAlpha =
                                            g_ImGuiHasFocus ? g_FocusedAlpha : g_UnfocusedAlpha;
                                }

                                ImGui::TextWrapped("%s", g_ImGuiHasFocus
                                                             ? LOC("settings.current_status.1")
                                                             : LOC("settings.current_status.0"));
                                ImGui::TextWrapped(LOC("settings.current_opacity"),
                                                   g_WindowAlpha);
                            }
                            break;
                        }
                        case MenuLayout::Group::Hud:
                        {
                            Theme::Checkbox(LOC("settings.indicators.visible"),
                                            &Indicators::g_visible);
                            Theme::SliderInt(
                                LOC("settings.indicators.columns"), &Indicators::g_columns, 0,
                                8, Indicators::g_columns == 0 ? LOC("ui.value.auto") : "%d");
                            // Position is stored as a 0..1 ratio internally, but expose it in
                            // pixels (relative to the current viewport) so the slider behaves
                            // the way it always did.  We edit a pixel-valued temp, then write
                            // back the normalized ratio.
                            {
                                float px = Indicators::g_posX * ImGui::GetIO().DisplaySize.x;
                                float py = Indicators::g_posY * ImGui::GetIO().DisplaySize.y;
                                if (Theme::SliderFloat(LOC("settings.indicators.pos_x"), &px,
                                                       0.0f, ImGui::GetIO().DisplaySize.x,
                                                       "%.0f"))
                                    Indicators::g_posX = ImGui::GetIO().DisplaySize.x > 0.0f
                                                             ? px / ImGui::GetIO().DisplaySize.x
                                                             : 0.0f;
                                if (Theme::SliderFloat(LOC("settings.indicators.pos_y"), &py,
                                                       0.0f, ImGui::GetIO().DisplaySize.y,
                                                       "%.0f"))
                                    Indicators::g_posY = ImGui::GetIO().DisplaySize.y > 0.0f
                                                             ? py / ImGui::GetIO().DisplaySize.y
                                                             : 0.0f;
                            }
                            // Edit-mode hotkey (shared-memory capture handshake).
                            if (IsIndicatorEditKeyCapturing())
                            {
                                ImGui::TextWrapped("%s",
                                                   LOC("settings.indicators.hotkey.capturing"));
                                if (ImGui::Button(LOC("settings.indicators.hotkey.cancel")))
                                    CancelIndicatorEditKeyCapture();
                                TrackCaptureCancel(
                                    NativeMenuInput::CaptureBinding::IndicatorEdit);
                            } else
                            {
                                char hotkeyBuf[64];
                                sprintf_s(hotkeyBuf, "%s: %s", LOC("settings.indicators.hotkey"),
                                          GetIndicatorEditKeyName());
                                if (ImGui::Button(hotkeyBuf))
                                    RequestIndicatorEditKeyCapture();
                            }
                            break;
                        }
                        case MenuLayout::Group::HudFeatures:
                        {
                            ImGui::TextWrapped("%s", LOC("settings.indicators.tabs"));
                            for (int p = 0; p < MenuLayout::PageCount - 1; ++p)
                            {
                                ImGui::PushID(p);
                                if (ImGui::TreeNodeEx(LOC(MenuLayout::PageKeys[p]),
                                                      ImGuiTreeNodeFlags_DefaultOpen))
                                {
                                    for (const MenuLayout::Indicator &item:
                                         MenuLayout::Indicators)
                                    {
                                        if (static_cast<int>(item.page) != p)
                                            continue;
                                        const uint64_t mask = static_cast<uint64_t>(item.mask);
                                        bool show = (Indicators::g_showBits & mask) != 0;
                                        char label[512];
                                        sprintf_s(label, "%s: %s", LOC("ui.hud.visibility"),
                                                  LOC(item.key));
                                        if (Theme::Checkbox(label, &show))
                                            Indicators::g_showBits =
                                                    show
                                                        ? (Indicators::g_showBits | mask)
                                                        : (Indicators::g_showBits & ~mask);
                                    }
                                    ImGui::TreePop();
                                }
                                ImGui::PopID();
                            }
                            Theme::Checkbox(LOC("settings.indicators.show_fps"),
                                            &Indicators::g_showFps);
                            Theme::Hint(LOC("settings.indicators.hint"));
                            break;
                        }
                    }
                });
            }
            flow.Finish();
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::PopID();
    }
    // 写回窗口尺寸/位置，供注入器持久化到 config.ini（下次启动恢复）。
    {
        const ImVec2 sz = ImGui::GetWindowSize();
        const ImVec2 pos = ImGui::GetWindowPos();
        if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        {
            if (sz.x != ms->menuSizeX || sz.y != ms->menuSizeY ||
                pos.x != ms->menuPosX || pos.y != ms->menuPosY)
            {
                ms->menuSizeX = sz.x;
                ms->menuSizeY = sz.y;
                ms->menuPosX = pos.x;
                ms->menuPosY = pos.y;
                InterlockedIncrement(&ms->dllDirtySeq); // 触发注入器持久化
            }
        }
    }
    ImGui::End();
    EspPreview::Render();
    GlobalChat::RenderWindow();
}
