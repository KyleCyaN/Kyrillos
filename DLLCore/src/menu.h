#pragma once
extern bool menuVisible;

struct MenuSharedState;
struct ImGuiContext;

namespace UIMenu
{
    void Render();

    void Initialize();

    void Shutdown();

    // Called only after destroying this owned context/atlas.
    void ReleaseFontRanges(ImGuiContext *destroyedContext);

    // ── Menu shared memory (config persistence and key events) ──

    // Opens the kMenuMemoryName mapping. Returns true on success; false if the
    // mapping is absent (shared-memory channel unavailable).
    bool InitMenuSharedMemory();

    // Applies the shared-memory MenuSharedState to the global feature variables.
    // Called each hook frame.
    void SyncFromSharedMenu();

    // Writes the global feature variables back to shared memory and bumps
    // dllDirtySeq so the injector persists them to config.ini.
    // The DLL's ImGui overlay edits state directly.
    void PushGlobalToShared();

    // Returns the mapped MenuSharedState view, or nullptr if unavailable. Used by
    // feature code to read high-frequency fields (respawnKeySeq / respawnKeyVk).
    MenuSharedState *GetMenuSharedState();

    // Releases the shared-memory view (called on shutdown).
    void ShutdownMenuSharedMemory();
} // namespace UIMenu

inline bool g_IsChinese = false;
inline float g_WindowAlpha = 1.0f;
inline float g_TargetAlpha = 1.0f;
inline float g_AlphaTransitionSpeed = 5.0f;
inline bool g_ImGuiHasFocus = false;
inline float g_FocusedAlpha = 1.0f;
inline float g_UnfocusedAlpha = 0.5f;

extern bool g_LoadingComplete;
extern float g_LoadingProgress; // 0.0f ~ 1.0f, driven by real work

extern int g_BoxColor[3];
#include "ChamsSettings.h"
extern ChamsConfig::Settings g_ChamsSettings;
#include "EspStyle.h"
extern EspStyleConfig::Settings g_EspStyle; // ESP appearance (both render modes + preview)
extern int g_WallhackColor[3];
extern int g_BoneColor[3];
extern int g_JointColor[3];
extern int g_EnemyBoxColor[3];
extern int g_FriendBoxColor[3];
extern int g_FovCircleColor[3];
extern int g_ArrowColor[3];
extern int g_DistanceColor[3];
extern int g_AimLineColor[3]; // 自瞄/静默自瞄追踪线颜色
extern int g_AimLineStyle; // 追踪线样式：0=实线, 1=虚线, 2=动画虚线
extern float g_AimLineWidth; // 追踪线宽度（px）

// ESP element sizes (px) — everything except the box / skeleton / joints.
extern float g_HealthBarWidth;
extern float g_HpTextSize;
extern float g_SnaplineWidth;
extern int g_SnaplineMode; // 0=top, 1=bottom, 2=off
extern int g_SnaplineDashed; // 0=solid, 1=dashed, 2=animated-dashed
extern int g_EspRenderMode; // 0 = ImGui overlay (top layer), 1 = in-game scene rendering
extern float g_ArrowSize;
extern float g_DistanceTextSize;
extern float g_CornerLength;
extern float g_DirectionArrowSize;
extern float g_DirectionDistance;
