#pragma once
#include "ReviveConditions.h"
#include "ChamsSettings.h"
#include "EspStyle.h"
#include <Windows.h>
#include <stdint.h>
#include <stddef.h>

#pragma pack(push, 1)

struct SharedData
{
    volatile LONG unloadRequested;
    HANDLE xiphosSectionHandle;
    volatile LONG sectionProtectionDone; // Injector sets to 1 when DllMain has
    // returned; InitThread polls this.
    volatile LONG initComplete; // InitThread sets to 1 when finished.
    volatile LONG textCrcBaselineReady; // Injector sets after writing baseline
    uint32_t textCrcBaseline; // pre-computed .text CRC32 from Packer
    // Per-session authentication token.  The injector generates a fresh random
    // value when it creates the mapping; the DLL caches the value it first
    // observes and refuses to honor any unload/state transition from a mapping
    // whose token does not match.  This binds the state machine to a single
    // creator session instead of blindly trusting whoever can open the mapping
    // (F03).  Both sides rebuild together, so the layout is shared.
    volatile uint64_t sessionToken;
    uint8_t reserved[4064]; // padding, reserved for future use
};

#pragma pack(pop)

// =============================================================================
//  Shared log ring buffer — DLL writes, Injector reads & writes .log files.
//
//  Mapping name: "Local\\KyrillosLogMemory"
// =============================================================================

static constexpr unsigned kLogEntryCount = 4096;
static constexpr unsigned kLogTagSize = 16;
static constexpr unsigned kLogMessageSize = 104;

struct LogEntry
{
    DWORD threadId; // GetCurrentThreadId()
    DWORD tickCount; // GetTickCount()
    char tag[kLogTagSize]; // e.g. "PW:AV", "DLL:INIT"
    char message[kLogMessageSize]; // log content
};

static_assert(sizeof(LogEntry) <= 132, "LogEntry must be <= 132 bytes");

struct SharedLogData
{
    LONG version; // paired log protocol, version 2
    volatile LONG producerLock; // nonblocking producer admission
    volatile LONG reservedHead; // reserved, not yet readable
    volatile LONG writeHead; // release-published committed head
    volatile LONG readTail; // Injector updates
    volatile LONG overflowCount; // entries lost (ring full)
    LogEntry entries[kLogEntryCount]; // ring buffer (4096 × 128 = 512 KiB)
};

// =============================================================================
//  Menu shared state — Injector config.ini bridge <-> DLL feature state.
//
//  Direction & protocol:
//   - Injector restores config.ini into this block, then bumps `dirtySeq` via
//     InterlockedIncrement.
//   - DLL reads `dirtySeq` once per hook frame; if it changed since last read,
//     it reads individual fields and applies them to global state. This is not
//     a consistent whole-payload snapshot.
//   - The DLL's in-game menu writes edits back and bumps `dllDirtySeq`; the
//     Injector then saves them to config.ini.
//
//  Without the mapping the DLL menu still works, but without persistence.
// =============================================================================

static constexpr wchar_t kMenuMemoryName[] = L"Local\\KyrillosMenuMemoryV24";
static constexpr LONG kMenuProtocolVersion = 24; // Removed the external-menu fields; pair DLL/Injector versions.

// Internal-menu colour themes (DLLCore/src/ui/Theme.h PALETTES).  Index 0 is
// the default; anything out of range falls back to it.
static constexpr LONG kMenuThemeCount = 6;

inline LONG ClampMenuTheme(LONG value)
{
    return (value >= 0 && value < kMenuThemeCount) ? value : 0;
}

// Feature on/off flags packed into an 8-byte bitmap to keep the struct compact.
// Bit index -> global bool (defined in DLLCore/src/features.cpp).
enum class FeatureFlag : uint64_t
{
    InfiniteAmmo = 1ull << 0,
    RapidFire = 1ull << 2,
    // Feature bit 3 is retired; preserve all other bit assignments.
    Aimbot = 1ull << 4,
    SilentAimbot = 1ull << 5,
    AutoTrigger = 1ull << 6,
    DoubleTap = 1ull << 42,
    ESP = 1ull << 7,
    BotRoom = 1ull << 8,
    UnlockCoreSlot = 1ull << 9,
    Ghost = 1ull << 10,
    TeleportToHead = 1ull << 11,
    ShowEnemy = 1ull << 12,
    ShowFriend = 1ull << 13,
    BattlePass = 1ull << 14,
    VIP = 1ull << 15,
    Assassination = 1ull << 16,
    Radar = 1ull << 17,
    Accuracy = 1ull << 18,
    FastMovement = 1ull << 19,
    Recoilless = 1ull << 20,
    FastRespawn = 1ull << 21,
    Respawn = 1ull << 22,
    AntiCrash = 1ull << 23,
    AntiFreeze = 1ull << 24,
    SpeedHack = 1ull << 25,
    ThermalVision = 1ull << 26,
    Chams = 1ull << 49, // Independent model color/XQZ; default OFF.
    ThirdPerson = 1ull << 48, // Visual: local render camera behind the player; default OFF.
    ShowArrow = 1ull << 27, // ESP: enemy marker arrow above the box
    ShowDistance = 1ull << 28, // ESP: distance text below the box
    ArrowOnFriend = 1ull << 29, // ESP: also draw arrow/distance on teammates
    CornerBox = 1ull << 30, // ESP: draw only the four corners (not full rect)
    Box3D = 1ull << 31, // ESP: render the box as a 3D wireframe cube
    Wallhack = 1ull << 32, // Combat: force wallhack flag on flagged entities
    FlyHack = 1ull << 33, // Movement: freeze + control player Z (fly up/down)
    NoClip = 1ull << 34, // Physics: disable player capsule sweep collision
    UnderMap = 1ull << 35, // Movement: sink camera underground (Ctrl toggles)
    NoPump = 1ull << 36, // Combat: skip bolt/pump animation (no bolt-pull)
    InstantReload = 1ull << 37, // Combat: instant reload + instant bolt-pull (speed-hook)
    CustomFireRate = 1ull << 38, // Combat: thread-based custom fire-rate (delay-driven)
    Spinbot = 1ull << 39, // Visual: spin server-side yaw only (local view stays normal)
    Revive = 1ull << 41, // Self-respawn with saved position.
    ChangeBullet = 1ull << 46, // Snowball projectile; default OFF.
    EndEvents = 1ull << 47, // Reversible local event end-state; default OFF.
    UnlockItems = 1ull << 50, // Scoped local cosmetic ownership; default OFF.
    // Bits 51..57 are retired; no target selector or secondary unlock switch.
    AutoTeamSwitch = 1ull << 45, // Independent last10s losing-team switch; default OFF.
    ZombieAllWeapons = 1ull << 58, // Zombie TLE armory lists every weapon class; default OFF.
    UnlimitedArmor = 1ull << 59, // Remove class restrictions for all armor sets, pieces, camos, and headgear; default OFF.
    // Retired feature bits 40/43/44 stay reserved. EndEvents adds no V13 payload fields.
};

// Secondary flags (namespace-level toggles, packed into two bytes).
enum class SubFlag : uint16_t
{
    AimbotAutoSelectBone = 1u << 0,
    SilentAimbotAutoSelectBone = 1u << 1,
    RespawnByTimer = 1u << 2,
    RespawnByHealthThreshold = 1u << 3,
    RespawnByKey = 1u << 4,
    // Sub-flag bit 5 is retired and must not be reassigned.
    AimbotDynamicSmooth = 1u << 6,
    DirectionIndicator = 1u << 7,
    AimbotUseObstacleCheck = 1u << 8,
    ShowPlayerNickname = 1u << 9,
    ShowPlayerDogTag = 1u << 10,
    ShowPlayerPosition = 1u << 11,
    // Inverted flag keeps health visible for existing configs (new bits are zero).
    HidePlayerHealth = 1u << 12,
};

enum class ReviveStatus : LONG
{
    Off, Waiting, Ready, Requested, Error,
    NoCharacter, NotDead, NoNetwork, NoProfile, WriterBusy, SignatureMissing, NoPosition,
    RespawnPending, ConditionsWaiting
};

enum class ChangeBulletStatus : LONG
{
    Off, Ready, DefinitionMissing, SignatureMissing, AuthorityRequired,
    Draining, RuntimeError
};

inline const char *ChangeBulletStatusKey(LONG status)
{
    switch (static_cast<ChangeBulletStatus>(status))
    {
        case ChangeBulletStatus::Off: return "battle.change_bullet.status.off";
        case ChangeBulletStatus::Ready: return "battle.change_bullet.status.ready";
        case ChangeBulletStatus::DefinitionMissing: return "battle.change_bullet.status.definition";
        case ChangeBulletStatus::SignatureMissing: return "battle.change_bullet.status.signature";
        case ChangeBulletStatus::AuthorityRequired: return "battle.change_bullet.status.authority";
        case ChangeBulletStatus::Draining: return "battle.change_bullet.status.draining";
        default: return "battle.change_bullet.status.error";
    }
}

struct MenuSharedState
{
    // The mapping name and version must match exactly; version labels below note introductions.
    // ── protocol ──
    volatile LONG version; // protocol version (kMenuProtocolVersion)
    volatile LONG dirtySeq; // incremented by writer on any change

    // ── feature bitmap (32 bools packed into 64 bits) ──
    volatile uint64_t featureFlags;
    volatile uint16_t subFlags;

    // ── numeric state (Injector -> DLL) ──
    volatile float speedHackMultiplier;
    volatile int crashMode;
    volatile int boxColor[3];
    volatile int boneColor[3];
    volatile int jointColor[3];
    volatile int enemyBoxColor[3];
    volatile int friendBoxColor[3];
    volatile int fovCircleColor[3];
    volatile int arrowColor[3];
    volatile int distanceColor[3];
    // ESP element sizes (px) — everything except the box / skeleton lines / joints.
    volatile float healthBarWidth; // HP bar thickness
    volatile float hpTextSize; // "HP: xx" text size
    volatile float snaplineWidth; // local-player -> target line thickness
    volatile int snaplineMode; // 0=top, 1=bottom, 2=off (anchor edge)
    volatile int snaplineDashed; // 0=solid, 1=dashed, 2=animated-dashed
    volatile float arrowSize; // enemy marker arrow half-width
    volatile float distanceTextSize; // distance text size
    volatile float cornerLength; // corner-box L-segment length (px)
    volatile float directionArrowSize; // direction-indicator arrow half-width (px)
    volatile float directionDistance; // direction-indicator max distance (m)
    volatile float aimSmooth;
    volatile float aimFov;
    volatile int aimBoneIndex;
    volatile float silentFov;
    volatile int silentBoneIndex;
    volatile int silentCrosshairStyle; // SilentAimbot crosshair style (0..N-1)
    volatile int aimLineColor[3]; // aimbot/silent-aimbot trace-line color
    volatile int aimLineStyle; // 0=solid, 1=dashed, 2=animated-dashed
    volatile float aimLineWidth; // trace-line width (px)
    volatile int respawnIntervalMs;
    volatile float healthThreshold;
    volatile float fastMovement;
    volatile int reloadSpeedIndex; // InstantReload 加速倍率档位索引（0..N-1）
    volatile int fireRateDelayMs; // CustomFireRate 射击间隔（毫秒，默认 300）
    volatile int selectedEnemyIndex;
    volatile float spinYawStep; // Spinbot 旋转步长（度/步，默认 90）
    volatile int spinIntervalMs; // Spinbot 步进时间间隔（毫秒，默认 100）

    // ── language (Injector -> DLL) ──
    // Language is a per-process singleton, so the DLL has its own copy that must be
    // told to reload.  A non-empty code here means "reload the DLL's Language to this".
    char language[12]; // e.g. "zh_CN_SP", NUL-terminated

    // ── echo back (DLL -> Injector) ──
    volatile LONG loadingProgress; // 0..1000 (per-mille, avoid float atomics)
    volatile LONG loadingComplete; // 0/1
    volatile LONG stateValid; // 1 once DLL feature state is ready
    volatile LONG targetPid; // echoed target process PID

    // ── key-triggered respawn (Injector -> DLL) ──
    // DLL native event edges increment the counter. Respawn consumes changes.
    volatile LONG respawnKeySeq; // hotkey-press event counter
    volatile int respawnKeyVk; // custom hotkey virtual-key code (default VK_SPACE)

    // ── aim key state (Injector -> DLL) ──
    // DLL NativeMenuInput owns these outputs. Hold=0 publishes held state; toggle=1
    // flips the active latch on press. Menu/focus/release-quarantine gate the outputs.
    volatile LONG aimKeyDown; // hold mode: 1 while aim key is held, else 0
    volatile LONG aimKeyActive; // toggle mode: 1 = aim locked on, 0 = off
    volatile LONG aimKeyMode; // 0 = hold, 1 = toggle
    volatile LONG aimKeyVk; // aim key virtual-key code (default VK_RBUTTON)

    // ── fly-hack vertical keys (Injector -> DLL) ──
    // Held levels from the same mutually exclusive producer as aimKeyDown.
    volatile LONG flyUpKeyDown; // 1 while up key is held, else 0
    volatile LONG flyDownKeyDown; // 1 while down key is held, else 0
    volatile LONG flyUpKeyVk; // up key virtual-key (default VK_SPACE)
    volatile LONG flyDownKeyVk; // down key virtual-key (default VK_CONTROL)

    // ── fly-hack key capture handshake (internal menu) ──
    // Mirrors aimCaptureReq: the internal menu sets flyUpCaptureReq / flyDownCaptureReq
    // = 1 to request the current input producer to capture the next key-down,
    // writing flyUpKeyVk / flyDownKeyVk + name before clearing.
    //   0 = idle; 1 = capture requested; 2 = cancel requested.
    volatile LONG flyUpCaptureReq;
    volatile LONG flyDownCaptureReq;
    char flyUpKeyName[16]; // "Space"/"F1"/... echoed for the menu
    char flyDownKeyName[16]; // "Ctrl"/"F2"/... echoed for the menu

    // ── under-map toggle (Injector -> DLL) ──
    // Current input producer increments on Ctrl rising edges; UnderMap consumes
    // the sequence. Internal-menu input is focused, gated, and release-quarantined.
    volatile LONG underMapToggleKeySeq;

    // ── aim key capture handshake (internal menu) ──
    // Mirrors respawnCaptureReq: the internal menu sets aimCaptureReq = 1 to ask
    // the current input producer to capture the next key-down, which it
    // writes back into aimKeyVk + aimKeyName before clearing the flag.
    //   0 = idle;  1 = capture requested;  2 = cancel requested.
    volatile LONG aimCaptureReq;
    char aimKeyName[16]; // "Right Mouse"/"F1"/... echoed for the menu

    // ── hotkey capture handshake (internal menu) ──
    // UI sets respawnCaptureReq; the DLL captures from native events, debounces
    // release, records the key/name, and clears the request. Insert is reserved for the menu.
    //   0 = idle;  1 = capture requested;  2 = cancel requested.
    volatile LONG respawnCaptureReq;
    char respawnKeyName[16]; // "Space"/"F1"/... echoed for the menu to show

    // ── DLL -> Injector change notification (internal-menu path) ──
    // When the DLL's internal menu edits feature state, it writes the state back
    // to this struct and bumps dllDirtySeq.  The injector's main loop watches
    // this and persists the state to config.ini.  Separate from dirtySeq (which
    // is Injector -> DLL) so the two directions never form a feedback loop.
    volatile LONG dllDirtySeq; // bumped by DLL when it writes state back

    // ── Indicators (HUD status chips) ──
    // Position is stored as a 0..1 ratio of the viewport (not raw pixels), so the
    // HUD stays anchored when the window is resized / resolution changes.  columns
    // is how many chips per row (1 = single column, 2/3/... = N columns; 0 = auto).
    // The edit-mode hotkey lets the user drag the grid around in-game; the
    // current input producer bumps indicatorEditKeySeq on the
    // rising edge.  indicatorEditCaptureReq is the capture handshake (0 idle,
    // 1 capture, 2 cancel), mirroring respawnCaptureReq.
    volatile float indicatorX; // chip grid anchor X (0..1 viewport ratio)
    volatile float indicatorY; // chip grid anchor Y (0..1 viewport ratio)
    volatile LONG indicatorVisible; // 1 = show HUD, 0 = hide
    volatile LONG indicatorColumns; // chips per row (0 = auto flow)
    volatile LONG indicatorEditKeySeq; // edit-mode hotkey press counter
    volatile int indicatorEditKeyVk; // edit-mode hotkey virtual-key (default VK_F9)
    volatile LONG indicatorEditCaptureReq; // capture handshake (0/1/2)
    char indicatorEditKeyName[16]; // "F9"/... echoed for the menu to show

    // Per-feature "show chip" bitmap (see IndicatorShowBit in Indicators.h).
    // Each bit controls whether that feature's chip appears in the HUD,
    // independent of the feature's on/off state.  Default = all shown.
    volatile LONGLONG indicatorShowBits;
    // Whether the FPS live-data chip is shown (independent of indicatorShowBits).
    volatile LONG indicatorShowFps;

    // ── internal-menu window geometry (DLL -> Injector, persisted to config.ini) ──
    // The DLL's internal ImGui overlay window is resizable/movable; its size/pos
    // are written back here each frame so the injector can persist them and
    // restore them on the next injection.  0 = unset (use the built-in default).
    volatile float menuSizeX;
    volatile float menuSizeY;
    volatile float menuPosX;
    volatile float menuPosY;

    // Protocol 3: independent FlyHack displacement; existing offsets unchanged.
    volatile float flyStep; // Vertical coordinate units per update.

    // Protocol 4: independent self-revive configuration and command channel.
    volatile LONG reviveRepeat; // Repeat while the local actor can respawn.
    volatile int reviveIntervalMs; // Request pacing, 0..3000 ms; UI step 100 ms.
    volatile LONG reviveStatus; // DLL -> UI: ReviveStatus, not server success.
    // Protocol5 transport: mode-exclusive producer, independent of dirtySeq.
    volatile LONG leftButtonWriteSeq;
    volatile LONG leftButtonDown;
    volatile LONG leftButtonPressSeq;
    volatile LONG leftButtonPressTick;
    volatile LONG leftButtonSampleTick;

    // Protocol 6: configured opacity only; animated alpha/focus stay process-local.
    volatile float focusedAlpha;
    volatile float unfocusedAlpha;
    volatile float alphaTransitionSpeed;

    // Protocol 7: append-only automatic Revive OR conditions; old offsets unchanged.
    volatile LONG reviveConditionFlags;
    volatile LONG reviveConditionWeapons;
    volatile float reviveConditionHealth;
    volatile float reviveConditionDistance;

    // Protocol 12: independent AutoTrigger policy; append-only, old offsets unchanged.
    volatile LONG autoTriggerMode; // 0=weapon cadence, 1=native held input, 2=interval.
    volatile LONG autoTriggerIntervalMs; // Mode 2: 0..1000 ms, UI step 50; default 300.

    // Protocol 13: DLL -> Injector; switch travels in FeatureFlag::ChangeBullet.
    volatile LONG changeBulletStatus;

    // Protocol 14: independent Wallhack outline RGB, 0..255.
    volatile int wallhackColor[3];

    // Protocol 15: stable settings snapshot, independent of featureFlags.
    // Protocol 20: Settings replaced by 12 object slots x (base, overlay) materials (sizeof 1888).
    volatile LONG chamsWriteSeq;
    volatile ChamsConfig::Settings chams;

    // Protocol 18: internal-menu colour theme index (0..kMenuThemeCount-1),
    // persisted to config.ini as menu_theme.
    volatile LONG menuTheme;

    // Protocol 21: ESP render mode, 0 = ImGui overlay (top layer), 1 = in-game scene pass.
    volatile LONG espRenderMode;

    // Protocol 22: ESP appearance (EspStyleConfig), seqlock-published like chams.
    volatile LONG espStyleWriteSeq;
    volatile EspStyleConfig::Settings espStyle;
};

static_assert(offsetof(MenuSharedState, changeBulletStatus) % alignof(LONG) == 0,
              "ChangeBullet status must be naturally aligned");

static_assert(offsetof(MenuSharedState, leftButtonWriteSeq) % alignof(LONG) == 0,
              "shared input atomics must be naturally aligned");

static_assert(sizeof(MenuSharedState) <= 16384,
              "MenuSharedState must stay compact (<= 16 KiB)");

// Producer never waits in VEH or on reentry. A full/contended ring drops the
// incoming entry, leaving all unconsumed committed slots intact.
inline bool CommitLogEntry(SharedLogData *p, const LogEntry &entry) noexcept
{
    if (!p || p->version != 2)return false;
    if (InterlockedCompareExchange(&p->producerLock, 1, 0) != 0)
    {
        InterlockedIncrement(&p->overflowCount);
        return false;
    }
    const auto head = static_cast<uint32_t>(InterlockedCompareExchange(&p->writeHead, 0, 0));
    const auto tail = static_cast<uint32_t>(InterlockedCompareExchange(&p->readTail, 0, 0));
    if (head - tail >= kLogEntryCount)
    {
        InterlockedIncrement(&p->overflowCount);
        InterlockedExchange(&p->producerLock, 0);
        return false;
    }
    const auto next = head + 1u;
    InterlockedExchange(&p->reservedHead, static_cast<LONG>(next));
    p->entries[head % kLogEntryCount] = entry;
    MemoryBarrier();
    InterlockedExchange(&p->writeHead, static_cast<LONG>(next));
    InterlockedExchange(&p->producerLock, 0);
    return true;
}
