#include "MenuConfig.h"
#include "../../Shared/ConfigValidation.h"
#include "../../Shared/AutoTriggerMode.h"
#include "../../Shared/KeyNames.h"
#include "core/Inject.h"
#include "languages/language.h"
#include "shared.h"

#include <windows.h>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>

namespace
{
    // Default-enabled feature bitmap + sub-flags.  These MUST match the defaults
    // that the DLL's shared memory is created with (Inject::CreateMenuMemory) so
    // that the local mirror, the on-disk config fallback and the DLL all agree on
    // the "on" state.  If they drift, loading config (or a fresh Reset) will
    // silently flip features off.
    constexpr uint64_t kDefaultFeatureFlags =
            static_cast<uint64_t>(FeatureFlag::Aimbot) |
            static_cast<uint64_t>(FeatureFlag::SilentAimbot) |
            static_cast<uint64_t>(FeatureFlag::ESP) |
            static_cast<uint64_t>(FeatureFlag::ShowEnemy) |
            static_cast<uint64_t>(FeatureFlag::ShowFriend) |
            static_cast<uint64_t>(FeatureFlag::Radar) |
            static_cast<uint64_t>(FeatureFlag::Accuracy) |
            static_cast<uint64_t>(FeatureFlag::Recoilless) |
            static_cast<uint64_t>(FeatureFlag::FastRespawn) |
            static_cast<uint64_t>(FeatureFlag::Respawn) |
            static_cast<uint64_t>(FeatureFlag::AntiCrash) |
            static_cast<uint64_t>(FeatureFlag::AntiFreeze) |
            static_cast<uint64_t>(FeatureFlag::ShowArrow) |
            static_cast<uint64_t>(FeatureFlag::ShowDistance) |
            static_cast<uint64_t>(FeatureFlag::CornerBox);
    constexpr uint16_t kDefaultSubFlags =
            static_cast<uint16_t>(SubFlag::SilentAimbotAutoSelectBone) |
            static_cast<uint16_t>(SubFlag::RespawnByKey) |
            static_cast<uint16_t>(SubFlag::DirectionIndicator);

    struct LocalMenuState
    {
        uint64_t featureFlags = kDefaultFeatureFlags;
        uint16_t subFlags = kDefaultSubFlags;

        float speedHackMultiplier = 1.0f;
        int crashMode = 0;
        int boxColor[3] = {0, 255, 0};
        int boneColor[3] = {255, 255, 255};
        int jointColor[3] = {0, 200, 200};
        int enemyBoxColor[3] = {255, 0, 0};
        int friendBoxColor[3] = {0, 255, 0};
        int fovCircleColor[3] = {255, 255, 255};
        int arrowColor[3] = {255, 0, 0};
        int distanceColor[3] = {255, 255, 255};
        int wallhackColor[3] = {255, 0, 0};
        ChamsConfig::Settings chams = ChamsConfig::Defaults();
        EspStyleConfig::Settings espStyle = EspStyleConfig::Defaults();
        float healthBarWidth = 4.0f;
        float hpTextSize = 14.0f;
        float snaplineWidth = 1.2f;
        int snaplineMode = 0; // 0=top, 1=bottom, 2=off
        int snaplineDashed = 0; // 0=solid, 1=dashed
        int espRenderMode = 0; // 0=ImGui overlay, 1=in-game scene
        float arrowSize = 12.0f;
        float distanceTextSize = 14.0f;
        float cornerLength = 14.0f;
        float directionArrowSize = 26.0f;
        float directionDistance = 30.0f;
        float aimSmooth = 0.0f;
        float aimFov = 20.0f;
        int aimBoneIndex = 0;
        float silentFov = 360.0f;
        int silentBoneIndex = 0;
        int silentCrosshairStyle = 0;
        int aimLineColor[3] = {0, 210, 235};
        int aimLineStyle = 0; // 0=solid, 1=dashed, 2=animated-dashed
        float aimLineWidth = 1.5f;
        int respawnIntervalMs = 3000;
        bool reviveRepeat = true;
        int reviveIntervalMs = 1000;
        ReviveConditions::Config reviveConditions = {};
        float healthThreshold = 134.0f;
        int respawnKeyVk = VK_SPACE;
        int aimKeyVk = VK_RBUTTON;
        int aimKeyMode = 0; // 0 = hold, 1 = toggle
        int flyUpKeyVk = VK_SPACE; // FlyHack ascend key
        int flyDownKeyVk = VK_CONTROL; // FlyHack descend key
        float fastMovement = 6.0f;
        float flyStep = 1.0f;
        int reloadSpeedIndex = 4; // InstantReload 加速倍率档位索引（默认 20.0x）
        int fireRateDelayMs = 300; // CustomFireRate 射击间隔（毫秒）
        int autoTriggerMode = AutoTriggerConfig::WeaponCadence;
        int autoTriggerIntervalMs = 300;
        int selectedEnemyIndex = -1;
        float spinYawStep = 90.0f; // Spinbot 旋转步长（度/步）
        int spinIntervalMs = 100; // Spinbot 步进时间间隔（毫秒）

        // Indicators (HUD chips).  Position is a 0..1 viewport ratio.
        float indicatorX = 0.01f;
        float indicatorY = 0.01f;
        int indicatorVisible = 1;
        int indicatorColumns = 0; // 0 = auto flow
        int indicatorEditKeyVk = VK_F9;
        long long indicatorShowBits = -1LL & ~(1LL << 39); // all supported feature chips shown
        int indicatorShowFps = 1; // FPS chip shown

        // Internal-menu (DLL overlay) window geometry, persisted for the DLL.
        float menuSizeX = 0.0f;
        float menuSizeY = 0.0f;
        float menuPosX = 0.0f;
        float menuPosY = 0.0f;

        char language[12] = {0};
    };

    LocalMenuState g_local;
    float g_AlphaTransitionSpeed = 5.0f;
    float g_FocusedAlpha = 1.0f;
    float g_UnfocusedAlpha = 0.5f;
    int g_menuTheme = 0; // internal-menu colour theme index (config.ini menu_theme)

    const char *const kLanguageCodes[] = {
        "zh_CN_SP", "zh_CN_HT", "en_US", "ru_RU", "ja_JP",
        "fr_FR", "es_ES", "pt_BR", "ko_KR", "ar_SA"
    };

    // ── write-back ──
    void PushLocalToShared(MenuSharedState *p)
    {
        if (!p)
            return;
        p->featureFlags = g_local.featureFlags & ~(1ull << 3);
        p->subFlags = g_local.subFlags & static_cast<uint16_t>(~(1u << 5));
        if (p->version >= 6)
        {
            p->focusedAlpha = g_FocusedAlpha;
            p->unfocusedAlpha = g_UnfocusedAlpha;
            p->alphaTransitionSpeed = g_AlphaTransitionSpeed;
        }
        p->menuTheme = ClampMenuTheme(g_menuTheme);
        p->speedHackMultiplier = g_local.speedHackMultiplier;
        p->crashMode = g_local.crashMode;
        p->boxColor[0] = g_local.boxColor[0];
        p->boxColor[1] = g_local.boxColor[1];
        p->boxColor[2] = g_local.boxColor[2];
        p->boneColor[0] = g_local.boneColor[0];
        p->boneColor[1] = g_local.boneColor[1];
        p->boneColor[2] = g_local.boneColor[2];
        p->jointColor[0] = g_local.jointColor[0];
        p->jointColor[1] = g_local.jointColor[1];
        p->jointColor[2] = g_local.jointColor[2];
        p->enemyBoxColor[0] = g_local.enemyBoxColor[0];
        p->enemyBoxColor[1] = g_local.enemyBoxColor[1];
        p->enemyBoxColor[2] = g_local.enemyBoxColor[2];
        p->friendBoxColor[0] = g_local.friendBoxColor[0];
        p->friendBoxColor[1] = g_local.friendBoxColor[1];
        p->friendBoxColor[2] = g_local.friendBoxColor[2];
        p->fovCircleColor[0] = g_local.fovCircleColor[0];
        p->fovCircleColor[1] = g_local.fovCircleColor[1];
        p->fovCircleColor[2] = g_local.fovCircleColor[2];
        p->arrowColor[0] = g_local.arrowColor[0];
        p->arrowColor[1] = g_local.arrowColor[1];
        p->arrowColor[2] = g_local.arrowColor[2];
        p->distanceColor[0] = g_local.distanceColor[0];
        p->distanceColor[1] = g_local.distanceColor[1];
        p->distanceColor[2] = g_local.distanceColor[2];
        for (int i = 0; i < 3; ++i) p->wallhackColor[i] = g_local.wallhackColor[i];
        (void) ChamsConfig::Write(p->chamsWriteSeq, p->chams, g_local.chams);
        (void) EspStyleConfig::Write(p->espStyleWriteSeq, p->espStyle, g_local.espStyle);
        p->healthBarWidth = g_local.healthBarWidth;
        p->hpTextSize = g_local.hpTextSize;
        p->snaplineWidth = g_local.snaplineWidth;
        p->snaplineMode = g_local.snaplineMode;
        p->snaplineDashed = g_local.snaplineDashed;
        p->espRenderMode = g_local.espRenderMode;
        p->arrowSize = g_local.arrowSize;
        p->distanceTextSize = g_local.distanceTextSize;
        p->cornerLength = g_local.cornerLength;
        p->directionArrowSize = g_local.directionArrowSize;
        p->directionDistance = g_local.directionDistance;
        p->aimSmooth = g_local.aimSmooth;
        p->aimFov = g_local.aimFov;
        p->aimBoneIndex = g_local.aimBoneIndex;
        p->silentFov = g_local.silentFov;
        p->silentBoneIndex = g_local.silentBoneIndex;
        p->silentCrosshairStyle = g_local.silentCrosshairStyle;
        p->aimLineColor[0] = g_local.aimLineColor[0];
        p->aimLineColor[1] = g_local.aimLineColor[1];
        p->aimLineColor[2] = g_local.aimLineColor[2];
        p->aimLineStyle = g_local.aimLineStyle;
        p->aimLineWidth = g_local.aimLineWidth;
        p->respawnIntervalMs = g_local.respawnIntervalMs;
        if (p->version >= 4)
        {
            p->reviveRepeat = g_local.reviveRepeat ? 1 : 0;
            p->reviveIntervalMs = ConfigValidation::ReviveInterval(g_local.reviveIntervalMs);
        }
        if (p->version >= 7)
        {
            const auto c = ReviveConditions::Normalize(g_local.reviveConditions);
            p->reviveConditionFlags = static_cast<LONG>(c.flags);
            p->reviveConditionWeapons = static_cast<LONG>(c.weapons);
            p->reviveConditionHealth = c.healthThreshold;
            p->reviveConditionDistance = c.nearbyMeters;
        }
        p->healthThreshold = g_local.healthThreshold;
        p->respawnKeyVk = g_local.respawnKeyVk;
        strncpy_s(p->respawnKeyName, sizeof(p->respawnKeyName),
                  KeyNames::Name(g_local.respawnKeyVk), _TRUNCATE);
        p->aimKeyVk = g_local.aimKeyVk;
        p->aimKeyMode = g_local.aimKeyMode;
        strncpy_s(p->aimKeyName, sizeof(p->aimKeyName),
                  KeyNames::Name(g_local.aimKeyVk), _TRUNCATE);
        p->flyUpKeyVk = g_local.flyUpKeyVk;
        p->flyDownKeyVk = g_local.flyDownKeyVk;
        strncpy_s(p->flyUpKeyName, sizeof(p->flyUpKeyName),
                  KeyNames::Name(g_local.flyUpKeyVk), _TRUNCATE);
        strncpy_s(p->flyDownKeyName, sizeof(p->flyDownKeyName),
                  KeyNames::Name(g_local.flyDownKeyVk), _TRUNCATE);
        p->fastMovement = g_local.fastMovement;
        p->flyStep = ConfigValidation::MoveStep(g_local.flyStep);
        p->reloadSpeedIndex = g_local.reloadSpeedIndex;
        p->fireRateDelayMs = g_local.fireRateDelayMs;
        p->autoTriggerMode = AutoTriggerConfig::NormalizeMode(g_local.autoTriggerMode);
        p->autoTriggerIntervalMs = AutoTriggerConfig::NormalizeInterval(g_local.autoTriggerIntervalMs);
        p->selectedEnemyIndex = g_local.selectedEnemyIndex;
        p->spinYawStep = g_local.spinYawStep;
        p->spinIntervalMs = g_local.spinIntervalMs;
        p->indicatorX = g_local.indicatorX;
        p->indicatorY = g_local.indicatorY;
        p->indicatorVisible = g_local.indicatorVisible;
        p->indicatorColumns = g_local.indicatorColumns;
        p->indicatorEditKeyVk = g_local.indicatorEditKeyVk;
        strncpy_s(p->indicatorEditKeyName, sizeof(p->indicatorEditKeyName),
                  KeyNames::Name(g_local.indicatorEditKeyVk), _TRUNCATE);
        p->indicatorShowBits = g_local.indicatorShowBits & ~(1LL << 39);
        p->indicatorShowFps = g_local.indicatorShowFps;
        p->menuSizeX = g_local.menuSizeX;
        p->menuSizeY = g_local.menuSizeY;
        p->menuPosX = g_local.menuPosX;
        p->menuPosY = g_local.menuPosY;
        strncpy_s(p->language, sizeof(p->language), g_local.language, _TRUNCATE);
        InterlockedIncrement(&p->dirtySeq);
    }

    void PullSharedToLocal(MenuSharedState *p)
    {
        if (!p)
            return;
        g_local.featureFlags = static_cast<uint64_t>(p->featureFlags) & ~(1ull << 3);
        g_local.subFlags = static_cast<uint16_t>(p->subFlags) & static_cast<uint16_t>(~(1u << 5));
        if (p->version >= 6)
        {
            g_FocusedAlpha = ConfigValidation::Opacity(p->focusedAlpha, 1.0f);
            g_UnfocusedAlpha = ConfigValidation::Opacity(p->unfocusedAlpha, 0.5f);
            g_AlphaTransitionSpeed = ConfigValidation::AlphaTransition(p->alphaTransitionSpeed);
        }
        g_menuTheme = static_cast<int>(ClampMenuTheme(p->menuTheme));
        g_local.speedHackMultiplier = ConfigValidation::QpcMultiplier(p->speedHackMultiplier);
        g_local.crashMode = p->crashMode;
        g_local.boxColor[0] = p->boxColor[0];
        g_local.boxColor[1] = p->boxColor[1];
        g_local.boxColor[2] = p->boxColor[2];
        g_local.boneColor[0] = p->boneColor[0];
        g_local.boneColor[1] = p->boneColor[1];
        g_local.boneColor[2] = p->boneColor[2];
        g_local.jointColor[0] = p->jointColor[0];
        g_local.jointColor[1] = p->jointColor[1];
        g_local.jointColor[2] = p->jointColor[2];
        g_local.enemyBoxColor[0] = p->enemyBoxColor[0];
        g_local.enemyBoxColor[1] = p->enemyBoxColor[1];
        g_local.enemyBoxColor[2] = p->enemyBoxColor[2];
        g_local.friendBoxColor[0] = p->friendBoxColor[0];
        g_local.friendBoxColor[1] = p->friendBoxColor[1];
        g_local.friendBoxColor[2] = p->friendBoxColor[2];
        g_local.fovCircleColor[0] = p->fovCircleColor[0];
        g_local.fovCircleColor[1] = p->fovCircleColor[1];
        g_local.fovCircleColor[2] = p->fovCircleColor[2];
        g_local.arrowColor[0] = p->arrowColor[0];
        g_local.arrowColor[1] = p->arrowColor[1];
        g_local.arrowColor[2] = p->arrowColor[2];
        g_local.distanceColor[0] = p->distanceColor[0];
        g_local.distanceColor[1] = p->distanceColor[1];
        g_local.distanceColor[2] = p->distanceColor[2];
        for (int i = 0; i < 3; ++i) g_local.wallhackColor[i] = p->wallhackColor[i];
        ChamsConfig::Settings chams = {};
        if (ChamsConfig::Read(p->chamsWriteSeq, p->chams, chams)) g_local.chams = chams;
        EspStyleConfig::Settings espStyle = {};
        if (EspStyleConfig::Read(p->espStyleWriteSeq, p->espStyle, espStyle)) g_local.espStyle = espStyle;
        g_local.healthBarWidth = p->healthBarWidth;
        g_local.hpTextSize = p->hpTextSize;
        g_local.snaplineWidth = p->snaplineWidth;
        g_local.snaplineMode = p->snaplineMode;
        g_local.snaplineDashed = p->snaplineDashed;
        g_local.espRenderMode = p->espRenderMode == 1 ? 1 : 0;
        g_local.arrowSize = p->arrowSize;
        g_local.distanceTextSize = p->distanceTextSize;
        g_local.cornerLength = p->cornerLength;
        g_local.directionArrowSize = p->directionArrowSize;
        g_local.directionDistance = p->directionDistance;
        g_local.aimSmooth = p->aimSmooth;
        g_local.aimFov = p->aimFov;
        g_local.aimBoneIndex = p->aimBoneIndex;
        g_local.silentFov = p->silentFov;
        g_local.silentBoneIndex = p->silentBoneIndex;
        g_local.silentCrosshairStyle = p->silentCrosshairStyle;
        g_local.aimLineColor[0] = p->aimLineColor[0];
        g_local.aimLineColor[1] = p->aimLineColor[1];
        g_local.aimLineColor[2] = p->aimLineColor[2];
        g_local.aimLineStyle = p->aimLineStyle;
        g_local.aimLineWidth = p->aimLineWidth;
        g_local.respawnIntervalMs = p->respawnIntervalMs;
        if (p->version >= 4)
        {
            g_local.reviveRepeat = p->reviveRepeat != 0;
            g_local.reviveIntervalMs = ConfigValidation::ReviveInterval(p->reviveIntervalMs);
        }
        if (p->version >= 7)
        {
            g_local.reviveConditions = ReviveConditions::Normalize({
                static_cast<unsigned>(p->reviveConditionFlags),
                static_cast<unsigned>(p->reviveConditionWeapons),
                p->reviveConditionHealth, p->reviveConditionDistance
            });
        }
        g_local.healthThreshold = p->healthThreshold;
        g_local.respawnKeyVk = static_cast<int>(p->respawnKeyVk);
        g_local.aimKeyVk = static_cast<int>(p->aimKeyVk);
        g_local.aimKeyMode = static_cast<int>(p->aimKeyMode);
        g_local.flyUpKeyVk = static_cast<int>(p->flyUpKeyVk);
        g_local.flyDownKeyVk = static_cast<int>(p->flyDownKeyVk);
        g_local.fastMovement = p->fastMovement;
        g_local.flyStep = ConfigValidation::MoveStep(p->flyStep);
        g_local.reloadSpeedIndex = ConfigValidation::ReloadIndex(p->reloadSpeedIndex);
        g_local.fireRateDelayMs = ConfigValidation::FireDelay(p->fireRateDelayMs);
        g_local.autoTriggerMode = AutoTriggerConfig::NormalizeMode(p->autoTriggerMode);
        g_local.autoTriggerIntervalMs = AutoTriggerConfig::NormalizeInterval(p->autoTriggerIntervalMs);
        g_local.selectedEnemyIndex = p->selectedEnemyIndex;
        g_local.spinYawStep = p->spinYawStep;
        g_local.spinIntervalMs = p->spinIntervalMs;
        g_local.indicatorX = p->indicatorX;
        g_local.indicatorY = p->indicatorY;
        g_local.indicatorVisible = static_cast<int>(p->indicatorVisible);
        g_local.indicatorColumns = static_cast<int>(p->indicatorColumns);
        g_local.indicatorEditKeyVk = static_cast<int>(p->indicatorEditKeyVk);
        g_local.indicatorShowBits = static_cast<long long>(p->indicatorShowBits) & ~(1LL << 39);
        g_local.indicatorShowFps = static_cast<int>(p->indicatorShowFps);
        g_local.menuSizeX = p->menuSizeX;
        g_local.menuSizeY = p->menuSizeY;
        g_local.menuPosX = p->menuPosX;
        g_local.menuPosY = p->menuPosY;
        strncpy_s(g_local.language, sizeof(g_local.language), p->language, _TRUNCATE);
    }

    // ── UTF-8 -> UTF-16 helper ──
    std::wstring U8ToW(const char *u8)
    {
        if (!u8)
            return L"";
        const int n = MultiByteToWideChar(CP_UTF8, 0, u8, -1, nullptr, 0);
        if (n <= 0)
            return L"";
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, u8, -1, &w[0], n);
        w.resize(n - 1); // drop the NUL terminator
        return w;
    }

    // ── Full menu config (persisted to <exe dir>/config.ini) ─────────────
    // Every control setting is auto-saved on change: feature toggles, sliders,
    // colors, opacity, language and window geometry.
    std::wstring ConfigPath()
    {
        wchar_t path[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring p(path);
        const size_t slash = p.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
            p.resize(slash + 1);
        p += L"config.ini";
        return p;
    }

    // Helpers to read/write values in the ini under a fixed section name.
    const wchar_t *kSec = L"menu";

    int GetInt(const wchar_t *key, int def, const wchar_t *path)
    {
        return static_cast<int>(GetPrivateProfileIntW(kSec, key, def, path));
    }

    float GetFloat(const wchar_t *key, float def, const wchar_t *path)
    {
        wchar_t buf[64];
        const DWORD n = GetPrivateProfileStringW(kSec, key, L"", buf, 64, path);
        if (n == 0)
            return def;
        return static_cast<float>(_wtof(buf));
    }

    void SetInt(const wchar_t *key, int v, const wchar_t *path)
    {
        wchar_t buf[32];
        swprintf_s(buf, 32, L"%d", v);
        WritePrivateProfileStringW(kSec, key, buf, path);
    }

    // One ini key per Chams slot: "chams_slot_<name>" = 38 comma-separated ints
    // (enabled, ignoreZ, base material 18 ints, overlay material 18 ints).
    // A missing or malformed value keeps the slot's defaults.
    void ChamsSlotKey(int slot, wchar_t (&key)[64])
    {
        const char *stem = ChamsConfig::SlotKey(slot);
        const wchar_t prefix[] = L"chams_slot_";
        size_t n = 0;
        for (; prefix[n]; ++n) key[n] = prefix[n];
        for (size_t i = 0; stem[i] && n + 1 < 64; ++i) key[n++] = static_cast<wchar_t>(stem[i]);
        key[n] = L'\0';
    }

    void LoadChamsSlot(int slot, ChamsConfig::Slot &out, const wchar_t *path)
    {
        wchar_t key[64] = {};
        ChamsSlotKey(slot, key);
        wchar_t text[512] = {};
        if (!GetPrivateProfileStringW(kSec, key, L"", text, 512, path)) return;
        int values[ChamsConfig::kSlotInts] = {};
        int count = 0;
        const wchar_t *cursor = text;
        while (count < ChamsConfig::kSlotInts)
        {
            wchar_t *end = nullptr;
            const long value = wcstol(cursor, &end, 10);
            if (end == cursor) break;
            values[count++] = static_cast<int>(value);
            cursor = end;
            while (*cursor == L' ') ++cursor;
            if (*cursor != L',') break;
            ++cursor;
        }
        if (count != ChamsConfig::kSlotInts) return;
        auto *dst = reinterpret_cast<int *>(&out);
        for (int i = 0; i < ChamsConfig::kSlotInts; ++i) dst[i] = values[i];
    }

    // ESP style: one ini key "esp_style" = EspStyleConfig::kInts comma-separated ints in
    // Settings order. Missing key -> defaults; a shorter (older) list loads as a prefix
    // over the defaults; parsing stops at the first malformed value.
    void LoadEspStyle(EspStyleConfig::Settings &out, const wchar_t *path)
    {
        out = EspStyleConfig::Defaults();
        static wchar_t text[8192];
        text[0] = L'\0';
        if (!GetPrivateProfileStringW(kSec, L"esp_style", L"", text, 8192, path)) return;
        auto *dst = reinterpret_cast<int *>(&out);
        int count = 0;
        const wchar_t *cursor = text;
        while (count < EspStyleConfig::kInts)
        {
            wchar_t *end = nullptr;
            const long value = wcstol(cursor, &end, 10);
            if (end == cursor) break;
            dst[count++] = static_cast<int>(value);
            cursor = end;
            while (*cursor == L' ') ++cursor;
            if (*cursor != L',') break;
            ++cursor;
        }
        out = EspStyleConfig::Normalize(out);
    }

    void SaveEspStyle(const EspStyleConfig::Settings &in, const wchar_t *path)
    {
        static wchar_t text[8192];
        size_t used = 0;
        text[0] = L'\0';
        const auto *src = reinterpret_cast<const int *>(&in);
        for (int i = 0; i < EspStyleConfig::kInts; ++i)
        {
            const int written = swprintf_s(text + used, 8192 - used, i ? L",%d" : L"%d", src[i]);
            if (written < 0) return;
            used += static_cast<size_t>(written);
        }
        WritePrivateProfileStringW(kSec, L"esp_style", text, path);
    }

    void SaveChamsSlot(int slot, const ChamsConfig::Slot &in, const wchar_t *path)
    {
        wchar_t key[64] = {};
        ChamsSlotKey(slot, key);
        wchar_t text[512] = {};
        size_t used = 0;
        const auto *src = reinterpret_cast<const int *>(&in);
        for (int i = 0; i < ChamsConfig::kSlotInts; ++i)
        {
            const int written = swprintf_s(text + used, 512 - used, i ? L",%d" : L"%d", src[i]);
            if (written < 0) return;
            used += static_cast<size_t>(written);
        }
        WritePrivateProfileStringW(kSec, key, text, path);
    }

    // 64-bit integer helpers — feature_flags now spans 64 bits, so the legacy
    // GetPrivateProfileIntW (32-bit) would truncate bit 32+.
    long long GetInt64(const wchar_t *key, long long def, const wchar_t *path)
    {
        wchar_t buf[64];
        const DWORD n = GetPrivateProfileStringW(kSec, key, L"", buf, 64, path);
        if (n == 0)
            return def;
        const long long v = _wtoi64(buf);
        // Legacy config.ini values were written as signed 32-bit (via
        // GetPrivateProfileIntW) and stored negative when bit 31 (Box3D) was set —
        // e.g. "feature_flags=-101306184".  Widening that to uint64 sign-extends and
        // sets bits 32..63, spuriously enabling Wallhack (bit 32) and any future
        // features.  A negative value is always a legacy 32-bit bitmap, so keep only
        // its low 32 bits; non-negative values are the new 64-bit form and pass
        // through unchanged.
        if (v < 0)
            return v & 0xFFFFFFFFLL;
        return v;
    }

    void SetInt64(const wchar_t *key, long long v, const wchar_t *path)
    {
        wchar_t buf[64];
        swprintf_s(buf, 64, L"%lld", v);
        WritePrivateProfileStringW(kSec, key, buf, path);
    }

    void SetFloat(const wchar_t *key, float v, const wchar_t *path)
    {
        wchar_t buf[48];
        swprintf_s(buf, 48, L"%.4f", v);
        WritePrivateProfileStringW(kSec, key, buf, path);
    }

    void LoadConfig()
    {
        const std::wstring path = ConfigPath();
        const wchar_t *p = path.c_str();

        // Opacity.
        g_FocusedAlpha = ConfigValidation::Opacity(GetFloat(L"focused_alpha", 1.0f, p), 1.0f);
        g_UnfocusedAlpha = ConfigValidation::Opacity(GetFloat(L"unfocused_alpha", 0.5f, p), 0.5f);
        g_AlphaTransitionSpeed = ConfigValidation::AlphaTransition(GetFloat(L"transition_speed", 5.0f, p));
        g_menuTheme = static_cast<int>(ClampMenuTheme(GetInt(L"menu_theme", 0, p)));

        // Feature / sub flags.  Fall back to the same defaults the DLL's shared
        // memory is created with (not 0) so a missing/legacy ini never flips the
        // default-enabled features off when the loaded state is pushed to the DLL.
        g_local.featureFlags = static_cast<uint64_t>(
            GetInt64(L"feature_flags", static_cast<long long>(kDefaultFeatureFlags), p));
        // Retired configuration slots stay reserved; preserve all other bit numbers.
        g_local.featureFlags &= ~((1ull << 3) | (1ull << 40) | (1ull << 43) | (1ull << 44));
        g_local.subFlags = static_cast<uint16_t>(
            GetInt(L"sub_flags", static_cast<int>(kDefaultSubFlags), p));
        g_local.subFlags &= static_cast<uint16_t>(~(1u << 5)); // Reserved slot.
        // Legacy sub_flags had no direction-indicator bit; keep its previous default on.
        const auto directionBit = static_cast<uint16_t>(SubFlag::DirectionIndicator);
        if (GetInt(L"esp_direction_indicator", 1, p)) g_local.subFlags |= directionBit;
        else g_local.subFlags &= static_cast<uint16_t>(~directionBit);

        // Numeric state.
        g_local.speedHackMultiplier = ConfigValidation::QpcMultiplier(GetFloat(L"speed_hack_mult", 1.0f, p));
        g_local.crashMode = GetInt(L"crash_mode", 0, p);
        g_local.aimSmooth = GetFloat(L"aim_smooth", 0.0f, p);
        g_local.aimFov = GetFloat(L"aim_fov", 20.0f, p);
        g_local.aimBoneIndex = GetInt(L"aim_bone", 0, p);
        g_local.silentFov = GetFloat(L"silent_fov", 360.0f, p);
        g_local.silentBoneIndex = GetInt(L"silent_bone", 0, p);
        g_local.silentCrosshairStyle = GetInt(L"silent_crosshair", 0, p);
        g_local.respawnIntervalMs = GetInt(L"respawn_interval", 3000, p);
        g_local.reviveRepeat = GetInt(L"revive_repeat", 1, p) != 0;
        g_local.reviveIntervalMs = ConfigValidation::ReviveInterval(
            GetInt(L"revive_interval_ms", 1000, p));
        g_local.reviveConditions = ReviveConditions::Normalize({
            static_cast<unsigned>(GetInt(L"revive_condition_flags", 0, p)),
            static_cast<unsigned>(GetInt(L"revive_condition_weapons", 3, p)),
            GetFloat(L"revive_condition_health", 30.0f, p),
            GetFloat(L"revive_condition_distance", 3.0f, p)
        });
        g_local.healthThreshold = GetFloat(L"health_threshold", 134.0f, p);
        g_local.fastMovement = GetFloat(L"move_speed", 6.0f, p);
        g_local.flyStep = ConfigValidation::MoveStep(GetFloat(L"fly_step", 1.0f, p));
        g_local.reloadSpeedIndex = ConfigValidation::ReloadIndex(GetInt(L"reload_speed_index", 4, p));
        g_local.fireRateDelayMs = ConfigValidation::FireDelay(GetInt(L"fire_rate_delay", 300, p));
        g_local.autoTriggerMode = AutoTriggerConfig::NormalizeMode(GetInt(L"auto_trigger_mode", 0, p));
        g_local.autoTriggerIntervalMs = AutoTriggerConfig::NormalizeInterval(
            GetInt(L"auto_trigger_interval_ms", 300, p));
        g_local.selectedEnemyIndex = GetInt(L"selected_enemy", -1, p);
        g_local.spinYawStep = GetFloat(L"spin_yaw_step", 90.0f, p);
        g_local.spinIntervalMs = GetInt(L"spin_interval_ms", 100, p);
        g_local.respawnKeyVk = GetInt(L"respawn_key", VK_SPACE, p);
        g_local.aimKeyVk = GetInt(L"aim_key", VK_RBUTTON, p);
        g_local.aimKeyMode = GetInt(L"aim_key_mode", 0, p);
        g_local.flyUpKeyVk = GetInt(L"fly_up_key", VK_SPACE, p);
        g_local.flyDownKeyVk = GetInt(L"fly_down_key", VK_CONTROL, p);

        // Indicators (HUD chips).  Position stored as 0..1 viewport ratio.
        g_local.indicatorX = GetFloat(L"indicator_x", 0.01f, p);
        g_local.indicatorY = GetFloat(L"indicator_y", 0.01f, p);
        // Migrate legacy pixel-valued positions (old config stored raw pixels, which
        // are typically > 1.0) back to a sane default ratio so the HUD doesn't fly
        // off-screen after this change.
        if (g_local.indicatorX < 0.0f || g_local.indicatorX > 1.0f)
            g_local.indicatorX = 0.01f;
        if (g_local.indicatorY < 0.0f || g_local.indicatorY > 1.0f)
            g_local.indicatorY = 0.01f;
        g_local.indicatorVisible = GetInt(L"indicator_visible", 1, p);
        g_local.indicatorColumns = GetInt(L"indicator_columns", 0, p);
        g_local.indicatorEditKeyVk = GetInt(L"indicator_edit_key", VK_F9, p);
        g_local.indicatorShowBits = GetInt64(L"indicator_show", -1, p);
        g_local.indicatorShowBits &= ~((1LL << 39) | (1LL << 43)); // Retired HUD slot stays reserved.
        g_local.indicatorShowFps = GetInt(L"indicator_show_fps", 1, p);
        g_local.menuSizeX = GetFloat(L"menu_size_x", 0.0f, p);
        g_local.menuSizeY = GetFloat(L"menu_size_y", 0.0f, p);
        g_local.menuPosX = GetFloat(L"menu_pos_x", 0.0f, p);
        g_local.menuPosY = GetFloat(L"menu_pos_y", 0.0f, p);

        // Colors (int[3] RGB).
        const wchar_t *ck[9] = {
            L"box", L"bone", L"joint", L"enemy_box",
            L"friend_box", L"fov_circle", L"arrow", L"distance",
            L"aim_line"
        };
        int *cc[9] = {
            g_local.boxColor, g_local.boneColor, g_local.jointColor,
            g_local.enemyBoxColor, g_local.friendBoxColor,
            g_local.fovCircleColor, g_local.arrowColor,
            g_local.distanceColor, g_local.aimLineColor
        };
        for (int i = 0; i < 9; i++)
        {
            wchar_t key[32];
            for (int ch = 0; ch < 3; ch++)
            {
                swprintf_s(key, 32, L"%s_c%d", ck[i], ch);
                cc[i][ch] = GetInt(key, 0, p);
            }
        }

        for (int ch = 0; ch < 3; ++ch)
        {
            wchar_t key[32];
            swprintf_s(key, 32, L"wallhack_c%d", ch);
            int value = GetInt(key, ch == 0 ? 255 : 0, p);
            g_local.wallhackColor[ch] = (value < 0) ? 0 : (value > 255 ? 255 : value);
        }

        g_local.chams = ChamsConfig::Defaults();
        for (int slot = 0; slot < ChamsConfig::SlotCount; ++slot)
            LoadChamsSlot(slot, g_local.chams.slots[slot], p);
        const auto chamsDefaults = ChamsConfig::Defaults();
        g_local.chams.doubleSided = GetInt(L"chams_double_sided", chamsDefaults.doubleSided, p);
        g_local.chams.preserveOriginal = GetInt(L"chams_preserve_original", chamsDefaults.preserveOriginal, p);
        g_local.chams.colorMode = GetInt(L"chams_color_mode", chamsDefaults.colorMode, p);
        g_local.chams.rainbowSpeed = GetInt(L"chams_rainbow_speed", chamsDefaults.rainbowSpeed, p);
        g_local.chams.pulse = GetInt(L"chams_pulse", chamsDefaults.pulse, p);
        g_local.chams.pulseSpeed = GetInt(L"chams_pulse_speed", chamsDefaults.pulseSpeed, p);
        g_local.chams.pulseMinimum = GetInt(L"chams_pulse_minimum", chamsDefaults.pulseMinimum, p);
        g_local.chams.maxDistance = GetInt(L"chams_max_distance", chamsDefaults.maxDistance, p);
        g_local.chams.ragdollFadeMs = GetInt(L"chams_ragdoll_fade_ms", chamsDefaults.ragdollFadeMs, p);
        g_local.chams.backtrackMs = GetInt(L"chams_backtrack_ms", chamsDefaults.backtrackMs, p);
        g_local.chams.backtrackTrail = GetInt(L"chams_backtrack_trail", chamsDefaults.backtrackTrail, p);
        g_local.chams.backtrackStepMs = GetInt(L"chams_backtrack_step_ms", chamsDefaults.backtrackStepMs, p);
        g_local.chams.onShotMs = GetInt(L"chams_onshot_ms", chamsDefaults.onShotMs, p);
        g_local.chams.ghostThickness = GetInt(L"chams_ghost_thickness", chamsDefaults.ghostThickness, p);
        g_local.chams = ChamsConfig::Normalize(g_local.chams);
        LoadEspStyle(g_local.espStyle, p);

        // Aim line (自瞄/静默自瞄追踪线) 样式与线宽。
        g_local.aimLineStyle = GetInt(L"aim_line_style", 0, p);
        g_local.aimLineWidth = GetFloat(L"aim_line_width", 1.5f, p);

        // ESP element sizes (px).
        g_local.healthBarWidth = GetFloat(L"esp_healthbar_w", 4.0f, p);
        g_local.hpTextSize = GetFloat(L"esp_hp_text", 14.0f, p);
        g_local.snaplineWidth = GetFloat(L"esp_snapline_w", 1.2f, p);
        g_local.snaplineMode = GetInt(L"esp_snapline_mode", 0, p);
        g_local.snaplineDashed = GetInt(L"esp_snapline_dashed", 0, p);
        g_local.espRenderMode = GetInt(L"esp_render_mode", 0, p) == 1 ? 1 : 0;
        g_local.arrowSize = GetFloat(L"esp_arrow_size", 12.0f, p);
        g_local.distanceTextSize = GetFloat(L"esp_distance_text", 14.0f, p);
        g_local.cornerLength = GetFloat(L"esp_corner_len", 14.0f, p);
        g_local.directionArrowSize = GetFloat(L"esp_direction_arrow_size", 26.0f, p);
        g_local.directionDistance = GetFloat(L"esp_direction_distance", 30.0f, p);

        // Language: mirror the saved code and reload the injector's own UI text.
        wchar_t langBuf[16];
        if (GetPrivateProfileStringW(kSec, L"language", L"", langBuf, 16, p) > 0)
        {
            WideCharToMultiByte(CP_UTF8, 0, langBuf, -1, g_local.language,
                                sizeof(g_local.language), nullptr, nullptr);
            for (const char *code: kLanguageCodes)
            {
                if (wcscmp(langBuf, U8ToW(code).c_str()) == 0)
                {
                    Language::Instance().Load(code);
                    break;
                }
            }
        }
    }

    void SaveConfig()
    {
        const std::wstring path = ConfigPath();
        const wchar_t *p = path.c_str();

        // ── 全局：功能开关 / 子开关 ──
        SetInt64(L"feature_flags", static_cast<long long>(g_local.featureFlags), p);
        SetInt(L"sub_flags", static_cast<int>(g_local.subFlags), p);
        SetInt(L"esp_direction_indicator", (g_local.subFlags & static_cast<uint16_t>(SubFlag::DirectionIndicator)) ? 1 : 0, p);

        // ── Tab: General（通用）──
        SetFloat(L"speed_hack_mult", g_local.speedHackMultiplier, p);

        // ── Tab: Battle（战斗）──
        // Aimbot（自瞄）。
        SetFloat(L"aim_smooth", g_local.aimSmooth, p);
        SetFloat(L"aim_fov", g_local.aimFov, p);
        SetInt(L"aim_bone", g_local.aimBoneIndex, p);
        SetInt(L"aim_key_mode", g_local.aimKeyMode, p);
        SetInt(L"aim_key", g_local.aimKeyVk, p);
        // Silent Aimbot（静默自瞄）。
        SetFloat(L"silent_fov", g_local.silentFov, p);
        SetInt(L"silent_bone", g_local.silentBoneIndex, p);
        SetInt(L"silent_crosshair", g_local.silentCrosshairStyle, p);
        // Traceline（追踪线）。
        for (int ch = 0; ch < 3; ch++)
        {
            wchar_t key[32];
            swprintf_s(key, 32, L"aim_line_c%d", ch);
            SetInt(key, g_local.aimLineColor[ch], p);
        }
        SetInt(L"aim_line_style", g_local.aimLineStyle, p);
        SetFloat(L"aim_line_width", g_local.aimLineWidth, p);
        // Fly Hack（飞天）。
        SetInt(L"fly_up_key", g_local.flyUpKeyVk, p);
        SetInt(L"fly_down_key", g_local.flyDownKeyVk, p);
        SetFloat(L"fly_step", ConfigValidation::MoveStep(g_local.flyStep), p);
        // Move Speed（移动速度）。
        SetFloat(L"move_speed", g_local.fastMovement, p);
        SetInt(L"reload_speed_index", g_local.reloadSpeedIndex, p);
        // CustomFireRate（自定义射速间隔）。
        SetInt(L"fire_rate_delay", g_local.fireRateDelayMs, p);
        SetInt(L"auto_trigger_mode", AutoTriggerConfig::NormalizeMode(g_local.autoTriggerMode), p);
        SetInt(L"auto_trigger_interval_ms", AutoTriggerConfig::NormalizeInterval(g_local.autoTriggerIntervalMs), p);
        // Teleport（传送到敌人头部）。
        SetInt(L"selected_enemy", g_local.selectedEnemyIndex, p);
        SetFloat(L"spin_yaw_step", g_local.spinYawStep, p);
        SetInt(L"spin_interval_ms", g_local.spinIntervalMs, p);
        // Crash（崩溃）。
        SetInt(L"crash_mode", g_local.crashMode, p);

        // ── Tab: ESP（透视）──
        // 颜色。
        const wchar_t *espCk[8] = {
            L"box", L"enemy_box", L"friend_box", L"fov_circle",
            L"bone", L"joint", L"arrow", L"distance"
        };
        const int *espCc[8] = {
            g_local.boxColor, g_local.enemyBoxColor,
            g_local.friendBoxColor, g_local.fovCircleColor,
            g_local.boneColor, g_local.jointColor,
            g_local.arrowColor, g_local.distanceColor
        };
        for (int i = 0; i < 8; i++)
        {
            wchar_t key[32];
            for (int ch = 0; ch < 3; ch++)
            {
                swprintf_s(key, 32, L"%s_c%d", espCk[i], ch);
                SetInt(key, espCc[i][ch], p);
            }
        }
        for (int ch = 0; ch < 3; ++ch)
        {
            wchar_t key[32];
            swprintf_s(key, 32, L"wallhack_c%d", ch);
            SetInt(key, g_local.wallhackColor[ch], p);
        }
        g_local.chams = ChamsConfig::Normalize(g_local.chams);
        for (int slot = 0; slot < ChamsConfig::SlotCount; ++slot)
            SaveChamsSlot(slot, g_local.chams.slots[slot], p);
        SetInt(L"chams_double_sided", g_local.chams.doubleSided, p);
        SetInt(L"chams_preserve_original", g_local.chams.preserveOriginal, p);
        SetInt(L"chams_color_mode", g_local.chams.colorMode, p);
        SetInt(L"chams_rainbow_speed", g_local.chams.rainbowSpeed, p);
        SetInt(L"chams_pulse", g_local.chams.pulse, p);
        SetInt(L"chams_pulse_speed", g_local.chams.pulseSpeed, p);
        SetInt(L"chams_pulse_minimum", g_local.chams.pulseMinimum, p);
        SetInt(L"chams_max_distance", g_local.chams.maxDistance, p);
        SetInt(L"chams_ragdoll_fade_ms", g_local.chams.ragdollFadeMs, p);
        SetInt(L"chams_backtrack_ms", g_local.chams.backtrackMs, p);
        SetInt(L"chams_backtrack_trail", g_local.chams.backtrackTrail, p);
        SetInt(L"chams_backtrack_step_ms", g_local.chams.backtrackStepMs, p);
        SetInt(L"chams_onshot_ms", g_local.chams.onShotMs, p);
        SetInt(L"chams_ghost_thickness", g_local.chams.ghostThickness, p);
        g_local.espStyle = EspStyleConfig::Normalize(g_local.espStyle);
        SaveEspStyle(g_local.espStyle, p);
        // 尺寸 / 样式。
        SetFloat(L"esp_healthbar_w", g_local.healthBarWidth, p);
        SetFloat(L"esp_hp_text", g_local.hpTextSize, p);
        SetFloat(L"esp_snapline_w", g_local.snaplineWidth, p);
        SetInt(L"esp_snapline_mode", g_local.snaplineMode, p);
        SetInt(L"esp_snapline_dashed", g_local.snaplineDashed, p);
        SetInt(L"esp_render_mode", g_local.espRenderMode, p);
        SetFloat(L"esp_arrow_size", g_local.arrowSize, p);
        SetFloat(L"esp_direction_arrow_size", g_local.directionArrowSize, p);
        SetFloat(L"esp_direction_distance", g_local.directionDistance, p);
        SetFloat(L"esp_distance_text", g_local.distanceTextSize, p);
        SetFloat(L"esp_corner_len", g_local.cornerLength, p);

        // ── Tab: Protection（保护）──
        SetInt(L"respawn_key", g_local.respawnKeyVk, p);
        SetInt(L"respawn_interval", g_local.respawnIntervalMs, p);
        SetInt(L"revive_repeat", g_local.reviveRepeat ? 1 : 0, p);
        SetInt(L"revive_interval_ms", ConfigValidation::ReviveInterval(g_local.reviveIntervalMs), p);
        const auto reviveConditions = ReviveConditions::Normalize(g_local.reviveConditions);
        SetInt(L"revive_condition_flags", static_cast<int>(reviveConditions.flags), p);
        SetInt(L"revive_condition_weapons", static_cast<int>(reviveConditions.weapons), p);
        SetFloat(L"revive_condition_health", reviveConditions.healthThreshold, p);
        SetFloat(L"revive_condition_distance", reviveConditions.nearbyMeters, p);
        SetFloat(L"health_threshold", g_local.healthThreshold, p);

        // ── Tab: Settings（设置）──
        // 透明度 / 主题。
        SetFloat(L"focused_alpha", g_FocusedAlpha, p);
        SetFloat(L"unfocused_alpha", g_UnfocusedAlpha, p);
        SetFloat(L"transition_speed", g_AlphaTransitionSpeed, p);
        SetInt(L"menu_theme", g_menuTheme, p);
        // 语言 / 内部菜单窗口。
        WritePrivateProfileStringW(kSec, L"language", U8ToW(g_local.language).c_str(),
                                   p);
        SetFloat(L"menu_size_x", g_local.menuSizeX, p);
        SetFloat(L"menu_size_y", g_local.menuSizeY, p);
        SetFloat(L"menu_pos_x", g_local.menuPosX, p);
        SetFloat(L"menu_pos_y", g_local.menuPosY, p);
        // Indicators（HUD 状态芯片）。
        SetFloat(L"indicator_x", g_local.indicatorX, p);
        SetFloat(L"indicator_y", g_local.indicatorY, p);
        SetInt(L"indicator_visible", g_local.indicatorVisible, p);
        SetInt(L"indicator_columns", g_local.indicatorColumns, p);
        SetInt(L"indicator_edit_key", g_local.indicatorEditKeyVk, p);
        SetInt64(L"indicator_show", g_local.indicatorShowBits, p);
        SetInt(L"indicator_show_fps", g_local.indicatorShowFps, p);
    }
} // namespace

namespace MenuConfig
{
    void ApplyFromDisk()
    {
        MenuSharedState *p = Inject::GetMenuSharedState();
        if (!p)
            return;
        g_local = LocalMenuState{}; // nothing carries over from an earlier injection
        PullSharedToLocal(p); // seed with the mapping's defaults
        LoadConfig(); // overlay the saved config.ini values
        PushLocalToShared(p); // write back + bump dirtySeq
    }

    void PersistToDisk()
    {
        MenuSharedState *p = Inject::GetMenuSharedState();
        if (!p)
            return;
        PullSharedToLocal(p);
        SaveConfig();
    }
} // namespace MenuConfig
