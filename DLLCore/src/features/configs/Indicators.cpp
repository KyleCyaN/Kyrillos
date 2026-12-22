#include "Indicators.h"
#include "features/visuals/Chams.h"
#include "../../../../Shared/KeyNames.h"
#include "../../ui/IndicatorFonts.h"
#include "features/misc/TeamSwitch.h"
#include <cmath>
#include <float.h>

#include "../../../../languages/language.h"
#include "../../menu.h"
#include "../../utils/utils.h"
#include "features.h"
#include "imgui.h"
#include "shared.h"

#include "features/legit/Aimbot.h"
#include "features/misc/EndEvents.h"
#include "features/misc/FastMovement.h"
#include "features/rage/Ghost.h"
#include "features/misc/Respawn.h"
#include "features/misc/Revive.h"
#include "features/rage/SilentAimbot.h"
#include "features/rage/TeleportToHead.h"

// ev0m's floating Keybindings list chrome, on the current public ImGui API.
// Feature state production, visibility bits, hotkeys and V11 storage stay
// intact. No per-feature pill backgrounds or status dots; normal mode remains
// NoInputs.

namespace Indicators
{
    bool g_visible = true;
    bool g_editMode = false;
    float g_posX = 0.01f; // fraction of viewport width
    float g_posY = 0.01f; // fraction of viewport height
    int g_columns = 0; // 0 = auto-fit list columns; 1..8 = requested list columns
    uint64_t g_showBits = kDefaultShowBits;
    bool g_showFps = true;

    namespace
    {
        constexpr ImU32 kOnColor = IM_COL32(80, 220, 120, 255);
        constexpr ImU32 kOffColor = IM_COL32(150, 150, 150, 255);
        constexpr ImU32 kIdleColor = IM_COL32(220, 180, 60, 255); // armed, not active
        constexpr ImU32 kDataColor = IM_COL32(120, 200, 255, 255); // live numeric data

        constexpr float kHeaderHeight = 28.0f;
        constexpr float kAccentHeight = 2.0f;
        constexpr float kListTop = 35.0f;
        constexpr float kRowHeight = 20.0f;
        constexpr float kMinPanelWidth = 160.0f;
        constexpr float kPanelGap = 8.0f;
        constexpr float kBodySize = 14.0f;
        constexpr float kTitleSize = 16.0f;

        struct FontState
        {
            ImGuiContext *context = nullptr;
            ImFont *body = nullptr, *title = nullptr, *icon = nullptr;
        };

        static FontState s_Fonts;
        static bool s_Dragging = false;
        static ImVec2 s_DragMouse, s_DragAnchor;
        static ImGuiContext *s_HeightContext = nullptr;
        static float s_Heights[8]{};

        // Preserve the reference typefaces where they cover the text. Use the existing
        // multilingual menu font for CJK/Arabic/etc., rather than rendering missing
        // boxes.
        static ImFont *FontFor(const char *text, ImFont *reference)
        {
            ImFont *fallback = ImGui::GetFont();
            if (s_Fonts.context != ImGui::GetCurrentContext() || !reference)
                return fallback;
            for (const auto *p = reinterpret_cast<const unsigned char *>(text); *p;)
            {
                unsigned code = *p++, tail = 0;
                if (code >= 0xF0)
                {
                    code &= 7;
                    tail = 3;
                } else if (code >= 0xE0)
                {
                    code &= 15;
                    tail = 2;
                } else if (code >= 0xC0)
                {
                    code &= 31;
                    tail = 1;
                }
                for (unsigned i = 0; i < tail; ++i)
                {
                    if ((*p & 0xC0) != 0x80)
                        return fallback;
                    code = (code << 6) | (*p++ & 63);
                }
                if (code > IM_UNICODE_CODEPOINT_MAX ||
                    !reference->IsGlyphInFont(static_cast<ImWchar>(code)))
                    return fallback;
            }
            return reference;
        }

        static ImVec2 Measure(const char *text, bool title = false)
        {
            const float size = title ? kTitleSize : kBodySize;
            return FontFor(text, title ? s_Fonts.title : s_Fonts.body)
                    ->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
        }

        static void Text(ImDrawList *dl, ImVec2 pos, ImU32 color, const char *text,
                         bool title = false, const ImVec4 *clip = nullptr)
        {
            dl->AddText(FontFor(text, title ? s_Fonts.title : s_Fonts.body),
                        title ? kTitleSize : kBodySize, pos, color, text, nullptr, 0.0f,
                        clip);
        }

        static float Clamp(float value, float upper)
        {
            if (!std::isfinite(value) || value < 0.0f)
                return 0.0f;
            return value > upper ? upper : value;
        }

        static ImU32 Color(int r, int g, int b, int alpha)
        {
            return IM_COL32(r, g, b, static_cast<int>(ImGui::GetStyle().Alpha * alpha));
        }

        // One chip: label + state text + color.
        struct Chip
        {
            const char *label;
            char state[128]; // Full readable mouse/key aliases and localized prompts.
            ImU32 color;
            bool isData; // true = state is live data (rendered as part of label)
        };

        // Max chips (see Render()'s static array) — bump if feature count grows.
        constexpr int kMaxChips = 48;
    } // namespace

    void InitializeFonts()
    {
        s_Fonts = FontState{};
        s_Fonts.context = ImGui::GetCurrentContext();
        s_HeightContext = nullptr;
        s_Dragging = false;
        ImFontAtlas *atlas = ImGui::GetIO().Fonts;
        ImFontConfig config;
        config.FontDataOwnedByAtlas = false;
        using namespace IndicatorAssets;
        s_Fonts.body =
                atlas->AddFontFromMemoryTTF(const_cast<unsigned char *>(kBodyFont),
                                            sizeof(kBodyFont), kBodySize, &config);
        s_Fonts.title =
                atlas->AddFontFromMemoryTTF(const_cast<unsigned char *>(kTitleFont),
                                            sizeof(kTitleFont), kTitleSize, &config);
        config.OversampleH = 1;
        config.OversampleV = 1;
        config.PixelSnapH = true;
        s_Fonts.icon =
                atlas->AddFontFromMemoryTTF(const_cast<unsigned char *>(kIconFont),
                                            sizeof(kIconFont), 18.0f, &config);
    }

    void ReleaseFonts(ImGuiContext *context)
    {
        if (s_Fonts.context == context)
        {
            s_Fonts = FontState{};
            s_HeightContext = nullptr;
            s_Dragging = false;
        }
    }

    void ToggleEditMode()
    {
        SetEditMode(!g_editMode);
    }

    void SetEditMode(bool on)
    {
        g_editMode = on;
        s_Dragging = false;
    }

    void Render()
    {
        if (!g_visible)
        {
            s_Dragging = false;
            return;
        }

        ImGuiIO &io = ImGui::GetIO();
        if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f)
            return;

        // ── Build chips ──────────────────────────────────────────────────────────
        Chip chips[kMaxChips];
        int n = 0;

        // add() appends a chip only if its per-feature show bit is set in
        // g_showBits.  showBit == 0 means "always show" (unused for feature chips,
        // kept for the FPS chip path which is gated separately).
        auto add = [&](const char *label, const char *state, ImU32 color,
                       uint64_t showBit, bool isData = false)
        {
            if (showBit != 0 && (g_showBits & showBit) == 0)
                return; // chip hidden by the user → skip
            if (n >= kMaxChips)
                return;
            chips[n].label = label;
            snprintf(chips[n].state, sizeof(chips[n].state), "%s", state);
            chips[n].color = color;
            chips[n].isData = isData;
            n++;
        };

        // A toggle chip is shown whenever the user wants it visible (its show bit),
        // even when the feature is OFF — in that case it renders grey "off".  When on
        // but not yet active (e.g. aimbot waiting for a target) it shows "idle" in
        // yellow; when actually active, "on" in green.
        auto addToggle = [&](const char *key, bool on, bool active,
                             uint64_t showBit)
        {
            if (active)
                add(LOC(key), LOC("indicator.on"), kOnColor, showBit);
            else if (on)
                add(LOC(key), LOC("indicator.idle"), kIdleColor, showBit);
            else
                add(LOC(key), LOC("indicator.off"), kOffColor, showBit);
        };

        // ── Combat (Battle tab) ──
        // Aimbot chip is special and has four visual states:
        //   - locked:    green "on" (addToggle path, g_hasTarget true)
        //   - aiming:    cyan live "aiming · key · mode" (key held/toggled, no
        //   target)
        //   - idle:      yellow hint "Hold [key]" / "Press [key]" so the player knows
        //                how to activate the aimbot when it's on but not engaged
        //   - off:       grey "off"
        {
            const bool aiming = IsAimingDownSight();
            MenuSharedState *ms = UIMenu::GetMenuSharedState();
            const char *keyName =
                    KeyNames::Name(ms ? static_cast<int>(ms->aimKeyVk) : VK_RBUTTON);
            const bool toggle = ms ? (ms->aimKeyMode != 0) : false;

            if (isAimbot && aiming && !Aimbot::g_hasTarget
            )
            {
                const char *modeKey = toggle
                                          ? "battle.aimbot.key.mode.toggle"
                                          : "battle.aimbot.key.mode.hold";
                char buf[40];
                snprintf(buf, sizeof(buf), "%s · %s", keyName, LOC(modeKey));
                add(LOC("indicator.aiming"), buf, kDataColor, Show_Aimbot, true);
            } else if (isAimbot && !Aimbot::g_hasTarget)
            {
                // On but not engaged: hint the activation key + mode.
                const char *promptKey = toggle
                                            ? "indicator.aimbot.prompt.toggle"
                                            : "indicator.aimbot.prompt.hold";
                char buf[40];
                snprintf(buf, sizeof(buf), LOC(promptKey), keyName);
                add(LOC("battle.aimbot"), buf, kIdleColor, Show_Aimbot, true);
            } else
            {
                addToggle("battle.aimbot", isAimbot, Aimbot::g_hasTarget, Show_Aimbot);
            }
        }
        addToggle("battle.aimbot.silent", isSilentAimbot, SilentAimbot::g_hasTarget,
                  Show_SilentAimbot);
        addToggle("battle.auto_trigger", isAutoTrigger, isAutoTrigger,
                  Show_AutoTrigger);
        addToggle("battle.double_tap", isDoubleTap, isDoubleTap, Show_DoubleTap);
        addToggle("battle.infinite_ammo", isInfiniteAmmo, isInfiniteAmmo,
                  Show_InfiniteAmmo);
        addToggle("battle.rapid_fire", isRapidFire, isRapidFire, Show_RapidFire);
        addToggle("battle.custom_fire_rate", isCustomFireRate, isCustomFireRate,
                  Show_CustomFireRate);
        addToggle("battle.accuracy", isAccuracy, isAccuracy, Show_Accuracy);
        addToggle("battle.recoilless", isRecoilless, isRecoilless, Show_Recoilless);

        // Move speed (live data when on; grey "off" when disabled).
        {
            if (isFastMovement)
            {
                char buf[24];
                snprintf(buf, sizeof(buf), "%.1fx", FastMovement::speed);
                add(LOC("battle.fast_movement"), buf, kDataColor, Show_FastMovement, true);
            } else
            {
                add(LOC("battle.fast_movement"), LOC("indicator.off"), kOffColor,
                    Show_FastMovement);
            }
        }

        addToggle("battle.fast_respawn", isFastRespawn, isFastRespawn,
                  Show_FastRespawn);
        addToggle("battle.thermal_vision", isThermalVision, isThermalVision,
                  Show_ThermalVision);
        addToggle("battle.wallhack", isWallhack, isWallhack, Show_Wallhack);
        addToggle("battle.chams", isChams, Chams::isEnabled, Show_Chams);
        addToggle("battle.ghost", isGhost, Ghost::isEnabled, Show_Ghost);
        addToggle("battle.teleport_to_enemies_head", isTeleportToHead,
                  TeleportToHead::g_teleportToHeadActive, Show_TeleportToHead);
        addToggle("battle.radar", isRadar, isRadar, Show_Radar);

        // FlyHack（飞天）：开启时显示上升/下降键提示。
        {
            if (isFlyHack)
            {
                MenuSharedState *ms = UIMenu::GetMenuSharedState();
                const char *upKey =
                        KeyNames::Name(ms ? static_cast<int>(ms->flyUpKeyVk) : VK_SPACE);
                const char *dnKey =
                        KeyNames::Name(ms ? static_cast<int>(ms->flyDownKeyVk) : VK_CONTROL);
                char buf[48];
                snprintf(buf, sizeof(buf), LOC("indicator.fly_hack.prompt"), upKey,
                         dnKey);
                add(LOC("battle.fly_hack"), buf, kDataColor, Show_FlyHack, true);
            } else
            {
                add(LOC("battle.fly_hack"), LOC("indicator.off"), kOffColor,
                    Show_FlyHack);
            }
        }
        addToggle("battle.no_clip", isNoClip, isNoClip, Show_NoClip);
        // UnderMap（钻地）：Ctrl 切换，开启时显示按键提示。
        {
            if (isUnderMap)
            {
                char buf[40];
                snprintf(buf, sizeof(buf), LOC("indicator.respawn.prompt"), "Ctrl");
                add(LOC("battle.under_map"), buf, kIdleColor, Show_UnderMap, true);
            } else
            {
                add(LOC("battle.under_map"), LOC("indicator.off"), kOffColor,
                    Show_UnderMap);
            }
        }
        addToggle("battle.no_pump", isNoPump, isNoPump, Show_NoPump);
        addToggle("battle.instant_reload", isInstantReload, isInstantReload,
                  Show_InstantReload);

        // Global crash tri-state (Battle tab).
        if (crashMode == 1)
            add(LOC("battle.crash"), LOC("battle.crash.global"), kOnColor, Show_Crash);
        else if (crashMode == 2)
            add(LOC("battle.crash"), LOC("battle.crash.disconnect"), kOnColor,
                Show_Crash);
        else
            add(LOC("battle.crash"), LOC("indicator.off"), kOffColor, Show_Crash);

        // ── ESP tab ──
        addToggle("esp.enable", isESP, isESP, Show_ESP);
        addToggle("esp.enemy", isShowEnemy, isShowEnemy, Show_Enemy);
        addToggle("esp.friend", isShowFriend, isShowFriend, Show_Friend);
        addToggle("esp.show_arrow", isShowArrow, isShowArrow, Show_ShowArrow);
        addToggle("esp.show_distance", isShowDistance, isShowDistance,
                  Show_ShowDistance);
        addToggle("esp.arrow_on_friend", isArrowOnFriend, isArrowOnFriend,
                  Show_ArrowOnFriend);
        addToggle("esp.direction_indicator", isDirectionIndicator,
                  isDirectionIndicator, Show_DirectionIndicator);
        addToggle("esp.corner_box", isCornerBox, isCornerBox, Show_CornerBox);
        addToggle("esp.box_3d", isBox3D, isBox3D, Show_Box3D);

        // ── Protection tab ──
        addToggle("protection.auto_team_switch", TeamSwitch::autoEnabled,
                  TeamSwitch::autoEnabled, Show_AutoTeamSwitch);
        addToggle("protection.revive", isRevive, Revive::IsRunning(), Show_Revive);
        // Respawn chip has three states:
        //   - off:   grey, feature disabled
        //   - key:   yellow hint "Press [key]" (key-triggered mode)
        //   - auto:  green "on" (timer / health-threshold auto-trigger mode)
        {
            if (isRespawn)
            {
                if (Respawn::isTriggerRespawnByKey)
                {
                    MenuSharedState *ms = UIMenu::GetMenuSharedState();
                    const char *keyName =
                            KeyNames::Name(ms ? static_cast<int>(ms->respawnKeyVk) : VK_SPACE);
                    char buf[40];
                    snprintf(buf, sizeof(buf), LOC("indicator.respawn.prompt"), keyName);
                    add(LOC("protection.respawn"), buf, kIdleColor, Show_Respawn, true);
                } else
                {
                    add(LOC("protection.respawn"), LOC("indicator.on"), kOnColor,
                        Show_Respawn);
                }
            } else
            {
                add(LOC("protection.respawn"), LOC("indicator.off"), kOffColor,
                    Show_Respawn);
            }
        }
        addToggle("protection.anti_freeze", isAntiFreeze, isAntiFreeze,
                  Show_AntiFreeze);
        addToggle("protection.anti_crash", isAntiCrash, isAntiCrash, Show_AntiCrash);

        // ── General tab ──
        // Speed hack (multiplier as live data when on; grey "off" when disabled).
        {
            if (isSpeedHack)
            {
                char buf[24];
                snprintf(buf, sizeof(buf), "%.1fx", speedHackMultiplier);
                add(LOC("general.speed_hack"), buf, kDataColor, Show_SpeedHack, true);
            } else
            {
                add(LOC("general.speed_hack"), LOC("indicator.off"), kOffColor,
                    Show_SpeedHack);
            }
        }
        addToggle("general.bot_lobby", isBotRoom, isBotRoom, Show_BotLobby);

        // ── Misc tab ──
        addToggle("misc.unlock_core_slot", isUnlockCoreSlot, isUnlockCoreSlot, Show_UnlockCoreSlot);
        addToggle("misc.battle_pass", isBattlePass, isBattlePass, Show_BattlePass);
        addToggle("misc.end_events", isEndEvents, EndEvents::IsApplied(), Show_EndEvents);
        addToggle("misc.assassination_mission", isAssassination, isAssassination,
                  Show_Assassination);
        addToggle("misc.vip", isVIP, isVIP, Show_VIP);

        // ── FPS live data chip (gated by g_showFps) ──
        if (g_showFps)
        {
            char buf[24];
            snprintf(buf, sizeof(buf), "%.0f", io.Framerate);
            add(LOC("indicator.fps"), buf, kDataColor, 0, true);
        }

        // Same reference geometry: 160px minimum width; 28px title; 2px blue
        // gradient; body starts at y=35 and window height is 30 + 20 * row count.
        // Only width/column count adapt to Kyrillos's localized feature/status data.
        const float availableHeight = fmaxf(0.0f, io.DisplaySize.y - 38.0f);
        const int capacity = static_cast<int>(availableHeight / kRowHeight) > 0
                                 ? static_cast<int>(availableHeight / kRowHeight)
                                 : 1;
        int columns = g_columns > 0 ? g_columns : (n + capacity - 1) / capacity;
        if (columns < 1)
            columns = 1;
        if (columns > 8)
            columns = 8;
        if (n > 0 && columns > n)
            columns = n;
        if (n == 0)
            columns = 1;
        const int fitColumns = static_cast<int>((io.DisplaySize.x + kPanelGap) /
                                                (kMinPanelWidth + kPanelGap));
        if (fitColumns > 0 && columns > fitColumns)
            columns = fitColumns;
        const char *title = LOC("settings.indicators");
        float widths[8]{}, targets[8]{};
        const float widthLimit =
                fmaxf(1.0f, (io.DisplaySize.x - kPanelGap * (columns - 1)) / columns);
        float groupWidth = 0.0f, groupHeight = 30.0f;
        const bool firstFrame = s_HeightContext != ImGui::GetCurrentContext();
        s_HeightContext = ImGui::GetCurrentContext();
        for (int c = 0; c < columns; ++c)
        {
            const int start = n * c / columns, end = n * (c + 1) / columns;
            float width = fmaxf(kMinPanelWidth, 40.0f + Measure(title, true).x + 8.0f);
            for (int i = start; i < end; ++i)
                width = fmaxf(width, 8.0f + Measure(chips[i].label).x + 12.0f +
                                     Measure(chips[i].state).x + 8.0f);
            widths[c] = fminf(width, widthLimit);
            targets[c] = fminf(io.DisplaySize.y, 30.0f + kRowHeight * (end - start));
            // Reference changes current_size by one pixel per frame. Initialize to the
            // full list once, avoiding a long empty startup animation with 40+
            // features.
            if (firstFrame || s_Heights[c] <= 0.0f)
                s_Heights[c] = targets[c];
            else if (s_Heights[c] < targets[c])
                s_Heights[c] = fminf(targets[c], s_Heights[c] + 1.0f);
            else if (s_Heights[c] > targets[c])
                s_Heights[c] = fmaxf(targets[c], s_Heights[c] - 1.0f);
            groupWidth += widths[c] + (c > 0 ? kPanelGap : 0.0f);
            groupHeight = fmaxf(groupHeight, s_Heights[c]);
        }
        const float maxX = fmaxf(0.0f, io.DisplaySize.x - groupWidth);
        const float maxY = fmaxf(0.0f, io.DisplaySize.y - groupHeight);
        float anchorX = Clamp(g_posX * io.DisplaySize.x, maxX);
        float anchorY = Clamp(g_posY * io.DisplaySize.y, maxY);
        if (!g_editMode || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
            s_Dragging = false;
        const ImVec2 mouse = ImGui::GetMousePos();
        const bool over = mouse.x >= anchorX && mouse.x < anchorX + groupWidth &&
                          mouse.y >= anchorY && mouse.y < anchorY + groupHeight;
        if (g_editMode && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && over &&
            !ImGui::IsAnyItemActive())
        {
            s_Dragging = true;
            s_DragMouse = mouse;
            s_DragAnchor = ImVec2(anchorX, anchorY);
        }
        if (s_Dragging)
        {
            anchorX = Clamp(s_DragAnchor.x + mouse.x - s_DragMouse.x, maxX);
            anchorY = Clamp(s_DragAnchor.y + mouse.y - s_DragMouse.y, maxY);
        }

        const ImGuiWindowFlags flags =
                ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                ImGuiWindowFlags_NoSavedSettings |
                ImGuiWindowFlags_NoBringToFrontOnFocus |
                ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoInputs |
                ImGuiWindowFlags_NoMove;
        ImGui::SetNextWindowPos(ImVec2(anchorX, anchorY), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(groupWidth, groupHeight), ImGuiCond_Always);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(0, 0));
        if (ImGui::Begin("##Indicators", nullptr, flags))
        {
            ImDrawList *dl = ImGui::GetWindowDrawList();
            const ImVec2 wp = ImGui::GetWindowPos();
            float x = wp.x;
            for (int c = 0; c < columns; ++c)
            {
                const float w = widths[c], h = s_Heights[c], y = wp.y;
                dl->PushClipRect(ImVec2(x, y), ImVec2(x + w, y + h), true);
                // ev0m/imgui.cpp:5603-5610, copied colors, opacity, radii and gradient.
                if (h > 30.0f)
                    dl->AddRectFilled(ImVec2(x, y + 30), ImVec2(x + w, y + h),
                                      Color(16, 16, 16, 155), 6.0f,
                                      ImDrawFlags_RoundCornersBottom);
                dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + kHeaderHeight),
                                  Color(26, 26, 27, 255), 6.0f,
                                  ImDrawFlags_RoundCornersTop);
                dl->AddRectFilledMultiColor(
                    ImVec2(x, y + kHeaderHeight),
                    ImVec2(x + w, y + kHeaderHeight + kAccentHeight),
                    Color(3, 169, 249, 255), Color(43, 116, 255, 255),
                    Color(43, 116, 255, 255), Color(3, 169, 249, 255));
                if (s_Fonts.context == ImGui::GetCurrentContext() && s_Fonts.icon)
                    dl->AddText(s_Fonts.icon, 18.0f, ImVec2(x + 10, y + 5),
                                Color(19, 148, 250, 255), "4");
                const ImVec4 titleClip(x + 40, y, x + w - 8, y + 28);
                Text(dl, ImVec2(x + 40, y + (28.0f - Measure(title, true).y) * 0.5f),
                     Color(250, 250, 250, 255), title, true, &titleClip);
                dl->PushClipRect(ImVec2(x, y + 30), ImVec2(x + w, y + h), true);
                const int start = n * c / columns, end = n * (c + 1) / columns;
                for (int i = start; i < end; ++i)
                {
                    const float rowY = y + kListTop + (i - start) * kRowHeight;
                    const float stateX = x + w - 8.0f - Measure(chips[i].state).x;
                    const ImVec4 labelClip(x + 8, rowY, fmaxf(x + 8, stateX - 12.0f),
                                           y + h);
                    const ImVec4 stateClip(x + 8, rowY, x + w - 8, y + h);
                    const ImU32 color = chips[i].color == kOffColor
                                            ? Color(150, 150, 150, 255)
                                            : Color(250, 250, 250, 255);
                    Text(dl, ImVec2(x + 8, rowY), color, chips[i].label, false, &labelClip);
                    Text(dl, ImVec2(fmaxf(x + 8, stateX), rowY), color, chips[i].state,
                         false, &stateClip);
                }
                dl->PopClipRect();
                dl->PopClipRect();
                x += w + kPanelGap;
            }
            if (g_editMode)
            {
                ImDrawList *fg = ImGui::GetForegroundDrawList();
                fg->AddRect(wp, ImVec2(wp.x + groupWidth, wp.y + groupHeight),
                            IM_COL32(19, 148, 250, 200), 6.0f);
                const char *hint = LOC("indicator.drag_hint");
                const float hintY =
                        wp.y > 24.0f ? wp.y - 20.0f : wp.y + groupHeight + 4.0f;
                const ImVec2 size = Measure(hint);
                fg->AddRectFilled(ImVec2(wp.x, hintY - 2),
                                  ImVec2(wp.x + size.x + 10, hintY + size.y + 2),
                                  IM_COL32(26, 26, 27, 235), 3.0f);
                Text(fg, ImVec2(wp.x + 5, hintY), IM_COL32(250, 250, 250, 255), hint);
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        g_posX = anchorX / io.DisplaySize.x;
        g_posY = anchorY / io.DisplaySize.y;
    }
} // namespace Indicators
