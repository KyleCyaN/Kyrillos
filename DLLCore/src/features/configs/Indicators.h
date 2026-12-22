#pragma once

#include <stdint.h>

struct ImGuiContext;

// ev0m floating-list HUD: dark rounded body, blue gradient header divider,
// original keybind icon/fonts and plain feature/status rows. The HUD stays
// input-transparent; edit-mode native mouse edges drag its ratio-based anchor.
// Existing feature visibility bits, FPS flag and V11 configuration stay intact.

namespace Indicators
{
    // Per-feature "show this chip in the HUD" bits.  Bit-indexed into g_showBits
    // (a uint64_t), mirrored to shared memory + config.ini as `indicator_show`.
    // Every feature has its own bit so the user can show/hide each chip
    // independently, regardless of whether the feature itself is on or off.
    // (A hidden-feature chip simply isn't drawn; an OFF feature chip is drawn grey.)
    enum IndicatorShowBit : uint64_t
    {
        Show_Aimbot = 1ull << 0,
        Show_SilentAimbot = 1ull << 1,
        Show_AutoTrigger = 1ull << 2,
        Show_DoubleTap = 1ull << 42,
        Show_InfiniteAmmo = 1ull << 4,
        Show_RapidFire = 1ull << 5,
        Show_Accuracy = 1ull << 6,
        Show_Recoilless = 1ull << 7,
        Show_FastMovement = 1ull << 8,
        Show_FastRespawn = 1ull << 9,
        Show_ThermalVision = 1ull << 10,
        Show_Ghost = 1ull << 11,
        Show_TeleportToHead = 1ull << 12,
        Show_Radar = 1ull << 13,
        Show_Crash = 1ull << 14,
        Show_ESP = 1ull << 15,
        Show_Enemy = 1ull << 16,
        Show_Friend = 1ull << 17,
        Show_Respawn = 1ull << 18,
        Show_AntiFreeze = 1ull << 19,
        Show_AntiCrash = 1ull << 20,
        Show_SpeedHack = 1ull << 21,
        Show_BotLobby = 1ull << 22,
        Show_UnlockCoreSlot = 1ull << 23,
        Show_BattlePass = 1ull << 24,
        Show_EndEvents = 1ull << 45,
        Show_Assassination = 1ull << 25,
        Show_VIP = 1ull << 26,
        Show_Wallhack = 1ull << 27,
        Show_Chams = 1ull << 46,
        Show_FlyHack = 1ull << 28,
        Show_NoClip = 1ull << 29,
        Show_UnderMap = 1ull << 30,
        Show_NoPump = 1ull << 31,
        Show_InstantReload = 1ull << 32,
        Show_ShowArrow = 1ull << 33,
        Show_ShowDistance = 1ull << 34,
        Show_ArrowOnFriend = 1ull << 35,
        Show_DirectionIndicator = 1ull << 36,
        Show_CornerBox = 1ull << 37,
        Show_Box3D = 1ull << 38,
        Show_CustomFireRate = 1ull << 40,
        Show_Revive = 1ull << 41,
        Show_AutoTeamSwitch = 1ull << 44,
    };

    // Default: every feature chip is shown.  FPS has its own bool (g_showFps).
    constexpr uint64_t kDefaultShowBits = 0xFFFFFFFFFFFFFFFFull & ~(1ull << 39);

    // Grid anchor (top-left), expressed as a fraction of the current viewport:
    // g_posX ∈ [0,1] × DisplaySize.x, g_posY ∈ [0,1] × DisplaySize.y.  Storing the
    // position as a ratio (instead of raw pixels) keeps the HUD anchored correctly
    // when the window is resized or the resolution changes.
    extern float g_posX;
    extern float g_posY;

    // List panels across the viewport. 0 = auto-fit height; 1..8 = requested
    // columns, clamped to fit the display. Stored in the existing V11 field.
    extern int g_columns;

    // Per-feature "show chip" bitmap (see IndicatorShowBit).  A chip whose bit is
    // clear is hidden regardless of the feature's on/off state.
    extern uint64_t g_showBits;

    // Whether the FPS live-data chip is shown (independent of g_showBits).
    extern bool g_showFps;

    // Master visibility (toggled from the menu / shared memory).
    extern bool g_visible;

    // True while the user is in edit mode (dragging is enabled).
    extern bool g_editMode;

    // Called before the first frame; font bytes are embedded for UWP compatibility.
    void InitializeFonts();

    void ReleaseFonts(ImGuiContext *context);

    // Draws the floating feature/status lists for the current frame.
    void Render();

    // Enter/leave edit mode (called from the shared-memory hotkey edge).
    void ToggleEditMode();

    void SetEditMode(bool on);
} // namespace Indicators
