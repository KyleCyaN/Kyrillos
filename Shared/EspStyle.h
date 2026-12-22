#pragma once
#include <Windows.h>
#include <stddef.h>

// ESP appearance settings shared by the DLL (both render modes and the preview) and the
// Injector (config.ini). Fixed-width and pointer-free: every field is an
// `int` (colours are RGBA int[4], 0..255), so Settings can be viewed as kInts consecutive
// ints (config file format: one comma-separated "esp_style" key). Append-only: new fields
// go at the end of Settings so older config lines still load as a prefix.
// Generated from one table; the menu UI is driven by kControls.
namespace EspStyleConfig
{
    enum Category : int
    {
        CatGlobal = 0, // Global
        CatElements = 1, // Elements
        CatBox = 2, // Box
        CatSkeleton = 3, // Skeleton
        CatBar = 4, // Health Bar
        CatText = 5, // Text
        CatSnapline = 6, // Snapline
        CatArrow = 7, // Head Arrow
        CatDirection = 8, // Direction Indicator
        CatScene = 9, // In-Game Rendering
        CatHighlight = 10, // Target Markers
        CatItems = 11, // Items
        CategoryCount
    };

    enum Kind : int
    {
        KindCheck = 0, // 0/1
        KindSlider = 1, // minimum..maximum; shown as value / scale
        KindChoice = 2, // 0..optionCount-1
        KindColor = 3, // int[4] RGBA, 0..255
    };

    struct Settings
    {
        // ── Global ──
        int masterAlpha; // Master Opacity (%); 0..100
        int thicknessScale; // Global Thickness Scale (%); 25..400
        int dpiScaling; // Follow System DPI Scaling; 0..1
        int maxDistance; // Max Draw Distance (m, 0 = unlimited); 0..5000
        int distanceFade; // Fade Out by Distance; 0..1
        int fadeStart; // Fade Start Distance (m); 0..5000
        int fadeEnd; // Fade End Distance (m); 0..5000
        int fadeMinAlpha; // Fade Minimum Opacity (%); 0..100
        int showSelf; // Unused (the local player is never drawn); no control, always 0
        int smoothing; // Position Smoothing (%); 0..90
        int fadeInOut; // Fade In / Out; 0..1
        int fadeMs; // Fade Duration (ms); 50..2000
        // ── Elements ──
        int showBox; // Show Box; 0..1
        int showSkeleton; // Show Skeleton; 0..1
        int showJoints; // Show Joints; 0..1
        int showHeadCircle; // Show Head Circle; 0..1
        int showHealthBar; // Show Health Bar; 0..1
        int showHealthText; // Show Health Number; 0..1
        int outline; // Black Outline; 0..1
        // ── Box ──
        int boxThickness; // 2D Box Thickness (px); 5..100 (x0.1)
        int box3dThickness; // 3D Box Thickness (px); 5..100 (x0.1)
        int outlineThickness; // Outline Width (px); 0..100 (x0.1)
        int outlineAlpha; // Outline Opacity; 0..255
        int boxAlpha; // Box Opacity; 0..255
        int boxFill; // Fill Box; 0..1
        int fillColor[4]; // Fill Color
        int fillGradient; // Gradient Fill; 0..1
        int fillColor2[4]; // Fill Bottom Color
        int boxRounding; // 2D Box Rounding (px); 0..20
        int boxPadding; // Box Padding (%); 0..40
        int boxHeadroom; // Box Headroom (%); 0..40
        int box3dFaces; // 3D Box Faces; 0..2
        // ── Skeleton ──
        int boneThickness; // Bone Thickness (px, 0 = auto); 0..100 (x0.1)
        int jointSize; // Joint Radius (px, 0 = auto); 0..100 (x0.1)
        int headThickness; // Head Circle Thickness (px, 0 = auto); 0..100 (x0.1)
        int headScale; // Head Circle Size (%); 25..300
        int boneOutline; // Bone Outline Width (px); 0..60 (x0.1)
        int skeletonAlpha; // Skeleton Opacity; 0..255
        int skeletonFade; // Fade Skeleton by Distance; 0..1
        int skeletonFadeNear; // Skeleton Fade Start (m); 0..5000
        int skeletonFadeFar; // Skeleton Fade End (m); 0..5000
        int skeletonFadeMin; // Skeleton Minimum Opacity; 0..255
        int skeletonColorMode; // Skeleton Color Mode; 0..1
        int teamSkeletonColors; // Separate Ally Colors; 0..1
        int allyBoneColor[4]; // Ally Bone Color
        int allyJointColor[4]; // Ally Joint Color
        int jointShape; // Joint Shape; 0..1
        int headColorOverride; // Custom Head Color; 0..1
        int headColor[4]; // Head Color
        int headFilled; // Filled Head; 0..1
        // ── Health Bar ──
        int barPosition; // Bar Position; 0..3
        int barGap; // Gap to Box (px); 0..200 (x0.1)
        int barLength; // Bar Length (%); 20..100
        int barColorMode; // Bar Color Mode; 0..2
        int barHighColor[4]; // Full Health Color
        int barMidColor[4]; // Half Health Color
        int barLowColor[4]; // Low Health Color
        int barSolidColor[4]; // Single Color
        int barFillStyle; // Fill Style; 0..2
        int barBackground[4]; // Background Color
        int barBorder[4]; // Border Color
        int barRounding; // Border Rounding (px); 0..10
        int barSegments; // Segments (0 = continuous); 0..20
        int barTicks; // 25% Ticks; 0..1
        int barTrail; // Damage Trail; 0..1
        int barTrailColor[4]; // Trail Color
        int barTrailHoldMs; // Trail Hold (ms); 0..2000
        int barTrailSpeed; // Trail Drain Speed (%/s); 10..500
        int barPulse; // Low Health Pulse; 0..1
        int barPulseThreshold; // Pulse Threshold (%); 0..100
        int barPulseSpeed; // Pulse Speed (Hz); 1..100 (x0.1)
        int barHideFull; // Hide at Full Health; 0..1
        // ── Text ──
        int hpTextColorMode; // Health Number Color; 0..1
        int hpTextColor[4]; // Health Number Custom Color
        int hpFormat; // Health Number Format; 0..2
        int hpTextPosition; // Health Number Position; 0..2
        int textEffect; // Text Effect; 0..2
        int textBackground; // Text Background; 0..1
        int textBackgroundColor[4]; // Background Color
        int infoColorMode; // Info Text Color; 0..1
        int infoColor[4]; // Info Text Color (Enemy)
        int teamInfoColors; // Separate Ally Text Color; 0..1
        int allyInfoColor[4]; // Info Text Color (Ally)
        int infoTextSize; // Info Text Size (0 = same as health); 0..60
        int infoPosition; // Info Text Position; 0..2
        int distancePosition; // Distance Text Position; 0..1
        int distanceDecimals; // Distance Decimals; 0..2
        int distanceUnit; // Show Unit (m); 0..1
        int textScaleByDistance; // Scale Text by Distance; 0..1
        int textScaleNear; // Scale Near Distance (m); 0..5000
        int textScaleFar; // Scale Far Distance (m); 0..5000
        int textScaleMax; // Near Text Size (%); 100..200
        int textScaleMin; // Far Text Size (%); 30..100
        // ── Snapline ──
        int snapColorMode; // Snapline Color; 0..1
        int snapColor[4]; // Snapline Custom Color
        int snapFromCenter; // Start at Screen Center (Crosshair); 0..1
        int snapEnd; // Snapline End Point; 0..4
        int snapDash; // Dash Length (px); 10..500 (x0.1)
        int snapGap; // Dash Gap (px); 10..500 (x0.1)
        int snapSpeed; // Animation Speed (px/s); 0..500
        int snapOutline; // Snapline Outline; 0..1
        int snapFade; // Fade Snapline by Distance; 0..1
        // ── Head Arrow ──
        int allyArrowColor[4]; // Ally Arrow Color
        int arrowGap; // Gap to Box (px); 0..300 (x0.1)
        int arrowShape; // Arrow Shape; 0..2
        int arrowOutline; // Arrow Outline; 0..1
        int arrowBob; // Bobbing Animation; 0..1
        // ── Direction Indicator ──
        int dirColor[4]; // Enemy Indicator Color
        int dirGlow; // Glow; 0..1
        int dirGlowLayers; // Glow Layers; 1..10
        int dirGlowStrength; // Glow Strength (%); 0..200
        int dirPulse; // Pulse; 0..1
        int dirPulseMin; // Slowest Pulse (Hz, far); 1..200 (x0.1)
        int dirPulseMax; // Fastest Pulse (Hz, near); 1..200 (x0.1)
        int dirMargin; // Margin from Screen Edge (px); 0..2000 (x0.1)
        int dirLayout; // Layout; 0..1
        int dirRingRadius; // Ring Radius (px); 30..1000
        int dirShowDistance; // Show Distance; 0..1
        int dirMaxCount; // Max Count (0 = unlimited); 0..32
        int dirAllies; // Show Allies; 0..1
        int dirAllyColor[4]; // Ally Indicator Color
        // ── In-Game Rendering ──
        int occludedMode; // Behind Walls; 0..2
        int occludedBrightness; // Behind-Wall Brightness (%); 0..100
        int occludedAlpha; // Behind-Wall Opacity (%); 0..100
        int occludedColors; // Separate Behind-Wall Colors; 0..1
        int boxHiddenColor[4]; // Behind-Wall Box Color
        int skeletonHiddenColor[4]; // Behind-Wall Skeleton Color
        int wallBox; // Box Through Walls; 0..1
        int wallSkeleton; // Skeleton Through Walls; 0..1
        int wallHealth; // Health Bar Through Walls; 0..1
        // ── Target Markers ──
        int aimHighlight; // Highlight Aimbot Target; 0..1
        int aimColor[4]; // Aimbot Target Color
        int aimThickness; // Aimbot Target Thickness (%); 100..400
        int markerRadius; // Campaign Marker Radius (px); 10..200 (x0.1)
        int markerColorMode; // Campaign Marker Color Mode; 0..1
        int markerColor[4]; // Campaign Marker Color
        int markerFilled; // Filled Campaign Marker; 0..1
        // ── Items ──
        int showWeaponLabels; // Show Dropped Weapon Labels; 0..1
        int weaponLabelName; // Show Weapon Name; 0..1
        int weaponLabelDistance; // Show Weapon Distance; 0..1
        int weaponLabelMarker; // Show Weapon Position Marker; 0..1
        int weaponLabelMaxDistance; // Weapon Label Max Distance (m, 0 = unlimited); 0..1000
        int weaponLabelSize; // Weapon Label Text Size (px); 60..300 (x0.1)
        int weaponLabelColor[4]; // Weapon Label Color
        int showGrenadeArcs; // Show Grenade Trajectories (In-Game); 0..1
        int grenadeArcColor[4]; // Grenade Trajectory Color
        int grenadeArcThickness; // Grenade Trajectory Thickness (px); 5..100 (x0.1)
        int grenadeArcLinger; // Keep After Explosion (s); 0..100 (x0.1)
        int grenadeArcFade; // Fade Out While Kept; 0..1
        int grenadeMarker; // Mark Current Grenade Position; 0..1
    };

    constexpr int kInts = static_cast<int>(sizeof(Settings) / sizeof(int));
    static_assert(sizeof(int) == 4 && sizeof(Settings) % sizeof(int) == 0, "EspStyle must be ints only");

#define ESP_STYLE_INDEX(field) static_cast<int>(offsetof(::EspStyleConfig::Settings, field) / sizeof(int))

    inline Settings Defaults()
    {
        Settings s = {};
        s.masterAlpha = 100;
        s.thicknessScale = 100;
        s.dpiScaling = 1;
        s.maxDistance = 0;
        s.distanceFade = 0;
        s.fadeStart = 150;
        s.fadeEnd = 400;
        s.fadeMinAlpha = 25;
        s.showSelf = 0;
        s.smoothing = 0;
        s.fadeInOut = 0;
        s.fadeMs = 250;
        s.showBox = 1;
        s.showSkeleton = 1;
        s.showJoints = 1;
        s.showHeadCircle = 1;
        s.showHealthBar = 1;
        s.showHealthText = 1;
        s.outline = 1;
        s.boxThickness = 20;
        s.box3dThickness = 15;
        s.outlineThickness = 20;
        s.outlineAlpha = 170;
        s.boxAlpha = 255;
        s.boxFill = 0;
        s.fillColor[0] = 0;
        s.fillColor[1] = 0;
        s.fillColor[2] = 0;
        s.fillColor[3] = 60;
        s.fillGradient = 0;
        s.fillColor2[0] = 0;
        s.fillColor2[1] = 0;
        s.fillColor2[2] = 0;
        s.fillColor2[3] = 140;
        s.boxRounding = 0;
        s.boxPadding = 8;
        s.boxHeadroom = 10;
        s.box3dFaces = 0;
        s.boneThickness = 0;
        s.jointSize = 0;
        s.headThickness = 0;
        s.headScale = 100;
        s.boneOutline = 10;
        s.skeletonAlpha = 210;
        s.skeletonFade = 1;
        s.skeletonFadeNear = 20;
        s.skeletonFadeFar = 50;
        s.skeletonFadeMin = 100;
        s.skeletonColorMode = 0;
        s.teamSkeletonColors = 0;
        s.allyBoneColor[0] = 0;
        s.allyBoneColor[1] = 200;
        s.allyBoneColor[2] = 255;
        s.allyBoneColor[3] = 255;
        s.allyJointColor[0] = 255;
        s.allyJointColor[1] = 255;
        s.allyJointColor[2] = 255;
        s.allyJointColor[3] = 255;
        s.jointShape = 0;
        s.headColorOverride = 0;
        s.headColor[0] = 255;
        s.headColor[1] = 255;
        s.headColor[2] = 255;
        s.headColor[3] = 255;
        s.headFilled = 0;
        s.barPosition = 0;
        s.barGap = 40;
        s.barLength = 100;
        s.barColorMode = 0;
        s.barHighColor[0] = 82;
        s.barHighColor[1] = 230;
        s.barHighColor[2] = 117;
        s.barHighColor[3] = 255;
        s.barMidColor[0] = 255;
        s.barMidColor[1] = 194;
        s.barMidColor[2] = 56;
        s.barMidColor[3] = 255;
        s.barLowColor[0] = 242;
        s.barLowColor[1] = 61;
        s.barLowColor[2] = 61;
        s.barLowColor[3] = 255;
        s.barSolidColor[0] = 82;
        s.barSolidColor[1] = 230;
        s.barSolidColor[2] = 117;
        s.barSolidColor[3] = 255;
        s.barFillStyle = 0;
        s.barBackground[0] = 20;
        s.barBackground[1] = 20;
        s.barBackground[2] = 24;
        s.barBackground[3] = 200;
        s.barBorder[0] = 0;
        s.barBorder[1] = 0;
        s.barBorder[2] = 0;
        s.barBorder[3] = 217;
        s.barRounding = 0;
        s.barSegments = 0;
        s.barTicks = 1;
        s.barTrail = 1;
        s.barTrailColor[0] = 255;
        s.barTrailColor[1] = 240;
        s.barTrailColor[2] = 220;
        s.barTrailColor[3] = 160;
        s.barTrailHoldMs = 250;
        s.barTrailSpeed = 90;
        s.barPulse = 1;
        s.barPulseThreshold = 25;
        s.barPulseSpeed = 20;
        s.barHideFull = 0;
        s.hpTextColorMode = 0;
        s.hpTextColor[0] = 255;
        s.hpTextColor[1] = 255;
        s.hpTextColor[2] = 255;
        s.hpTextColor[3] = 255;
        s.hpFormat = 0;
        s.hpTextPosition = 0;
        s.textEffect = 1;
        s.textBackground = 0;
        s.textBackgroundColor[0] = 0;
        s.textBackgroundColor[1] = 0;
        s.textBackgroundColor[2] = 0;
        s.textBackgroundColor[3] = 140;
        s.infoColorMode = 0;
        s.infoColor[0] = 255;
        s.infoColor[1] = 255;
        s.infoColor[2] = 255;
        s.infoColor[3] = 255;
        s.teamInfoColors = 0;
        s.allyInfoColor[0] = 160;
        s.allyInfoColor[1] = 255;
        s.allyInfoColor[2] = 160;
        s.allyInfoColor[3] = 255;
        s.infoTextSize = 0;
        s.infoPosition = 0;
        s.distancePosition = 0;
        s.distanceDecimals = 1;
        s.distanceUnit = 1;
        s.textScaleByDistance = 0;
        s.textScaleNear = 10;
        s.textScaleFar = 100;
        s.textScaleMax = 120;
        s.textScaleMin = 60;
        s.snapColorMode = 0;
        s.snapColor[0] = 255;
        s.snapColor[1] = 255;
        s.snapColor[2] = 255;
        s.snapColor[3] = 255;
        s.snapFromCenter = 0;
        s.snapEnd = 0;
        s.snapDash = 80;
        s.snapGap = 60;
        s.snapSpeed = 28;
        s.snapOutline = 0;
        s.snapFade = 0;
        s.allyArrowColor[0] = 0;
        s.allyArrowColor[1] = 255;
        s.allyArrowColor[2] = 0;
        s.allyArrowColor[3] = 255;
        s.arrowGap = 40;
        s.arrowShape = 0;
        s.arrowOutline = 0;
        s.arrowBob = 0;
        s.dirColor[0] = 255;
        s.dirColor[1] = 40;
        s.dirColor[2] = 20;
        s.dirColor[3] = 255;
        s.dirGlow = 1;
        s.dirGlowLayers = 6;
        s.dirGlowStrength = 100;
        s.dirPulse = 1;
        s.dirPulseMin = 15;
        s.dirPulseMax = 80;
        s.dirMargin = 80;
        s.dirLayout = 0;
        s.dirRingRadius = 200;
        s.dirShowDistance = 0;
        s.dirMaxCount = 0;
        s.dirAllies = 0;
        s.dirAllyColor[0] = 0;
        s.dirAllyColor[1] = 200;
        s.dirAllyColor[2] = 255;
        s.dirAllyColor[3] = 255;
        s.occludedMode = 0;
        s.occludedBrightness = 80;
        s.occludedAlpha = 45;
        s.occludedColors = 0;
        s.boxHiddenColor[0] = 255;
        s.boxHiddenColor[1] = 170;
        s.boxHiddenColor[2] = 0;
        s.boxHiddenColor[3] = 255;
        s.skeletonHiddenColor[0] = 255;
        s.skeletonHiddenColor[1] = 170;
        s.skeletonHiddenColor[2] = 0;
        s.skeletonHiddenColor[3] = 255;
        s.wallBox = 1;
        s.wallSkeleton = 1;
        s.wallHealth = 1;
        s.aimHighlight = 0;
        s.aimColor[0] = 255;
        s.aimColor[1] = 0;
        s.aimColor[2] = 255;
        s.aimColor[3] = 255;
        s.aimThickness = 150;
        s.markerRadius = 40;
        s.markerColorMode = 0;
        s.markerColor[0] = 255;
        s.markerColor[1] = 255;
        s.markerColor[2] = 0;
        s.markerColor[3] = 255;
        s.markerFilled = 0;
        s.showWeaponLabels = 1;
        s.weaponLabelName = 1;
        s.weaponLabelDistance = 1;
        s.weaponLabelMarker = 1;
        s.weaponLabelMaxDistance = 100;
        s.weaponLabelSize = 130;
        s.weaponLabelColor[0] = 255;
        s.weaponLabelColor[1] = 214;
        s.weaponLabelColor[2] = 102;
        s.weaponLabelColor[3] = 255;
        s.showGrenadeArcs = 1;
        s.grenadeArcColor[0] = 255;
        s.grenadeArcColor[1] = 96;
        s.grenadeArcColor[2] = 64;
        s.grenadeArcColor[3] = 230;
        s.grenadeArcThickness = 25;
        s.grenadeArcLinger = 30;
        s.grenadeArcFade = 1;
        s.grenadeMarker = 1;
        return s;
    }

    inline constexpr const char *kOptions_box3dFaces[] = {"esp.style.opt.faces_all", "esp.style.opt.faces_bottom", "esp.style.opt.faces_top"};
    inline constexpr const char *kOptions_skeletonColorMode[] = {"esp.style.opt.color_custom", "esp.style.opt.color_health"};
    inline constexpr const char *kOptions_jointShape[] = {"esp.style.opt.shape_circle", "esp.style.opt.shape_square"};
    inline constexpr const char *kOptions_barPosition[] = {"esp.style.opt.pos_left", "esp.style.opt.pos_right", "esp.style.opt.pos_top", "esp.style.opt.pos_bottom"};
    inline constexpr const char *kOptions_barColorMode[] = {"esp.style.opt.bar_gradient", "esp.style.opt.bar_solid", "esp.style.opt.bar_team"};
    inline constexpr const char *kOptions_barFillStyle[] = {"esp.style.opt.fill_shaded", "esp.style.opt.fill_flat", "esp.style.opt.fill_horizontal"};
    inline constexpr const char *kOptions_hpTextColorMode[] = {"esp.style.opt.color_health", "esp.style.opt.color_custom"};
    inline constexpr const char *kOptions_hpFormat[] = {"esp.style.opt.hp_value", "esp.style.opt.hp_percent", "esp.style.opt.hp_value_max"};
    inline constexpr const char *kOptions_hpTextPosition[] = {"esp.style.opt.hp_follow", "esp.style.opt.hp_top", "esp.style.opt.hp_inside"};
    inline constexpr const char *kOptions_textEffect[] = {"esp.style.opt.effect_none", "esp.style.opt.effect_shadow", "esp.style.opt.effect_outline"};
    inline constexpr const char *kOptions_infoColorMode[] = {"esp.style.opt.color_box", "esp.style.opt.color_custom"};
    inline constexpr const char *kOptions_infoPosition[] = {"esp.style.opt.pos_left", "esp.style.opt.pos_top", "esp.style.opt.pos_right"};
    inline constexpr const char *kOptions_distancePosition[] = {"esp.style.opt.pos_below", "esp.style.opt.pos_above"};
    inline constexpr const char *kOptions_snapColorMode[] = {"esp.style.opt.color_box", "esp.style.opt.color_custom"};
    inline constexpr const char *kOptions_snapEnd[] = {"esp.style.opt.end_auto", "esp.style.opt.end_top", "esp.style.opt.end_bottom", "esp.style.opt.end_center", "esp.style.opt.end_head"};
    inline constexpr const char *kOptions_arrowShape[] = {"esp.style.opt.shape_swallow", "esp.style.opt.shape_triangle", "esp.style.opt.shape_chevron"};
    inline constexpr const char *kOptions_dirLayout[] = {"esp.style.opt.layout_edge", "esp.style.opt.layout_ring"};
    inline constexpr const char *kOptions_occludedMode[] = {"esp.style.opt.occ_dim", "esp.style.opt.occ_hide", "esp.style.opt.occ_normal"};
    inline constexpr const char *kOptions_markerColorMode[] = {"esp.style.opt.color_team", "esp.style.opt.color_custom"};

    inline constexpr const char *kCategoryKeys[CategoryCount] = {
        "esp.style.cat.global",
        "esp.style.cat.elements",
        "esp.style.cat.box",
        "esp.style.cat.skeleton",
        "esp.style.cat.bar",
        "esp.style.cat.text",
        "esp.style.cat.snapline",
        "esp.style.cat.arrow",
        "esp.style.cat.direction",
        "esp.style.cat.scene",
        "esp.style.cat.highlight",
        "esp.style.cat.items",
    };

    struct Control
    {
        int category; // Category
        int kind; // Kind
        const char *label; // language key
        int index; // first int of the field inside Settings
        int minimum, maximum; // stored value range (colours: 0..255 per channel)
        int scale; // display = stored / scale (1 or 10)
        const char *const *options; // KindChoice only: language keys
        int optionCount;
    };

    inline constexpr Control kControls[] = {
        {CatGlobal, KindSlider, "esp.style.masterAlpha", ESP_STYLE_INDEX(masterAlpha), 0, 100, 1, nullptr, 0},
        {CatGlobal, KindSlider, "esp.style.thicknessScale", ESP_STYLE_INDEX(thicknessScale), 25, 400, 1, nullptr, 0},
        {CatGlobal, KindCheck, "esp.style.dpiScaling", ESP_STYLE_INDEX(dpiScaling), 0, 1, 1, nullptr, 0},
        {CatGlobal, KindSlider, "esp.style.maxDistance", ESP_STYLE_INDEX(maxDistance), 0, 5000, 1, nullptr, 0},
        {CatGlobal, KindCheck, "esp.style.distanceFade", ESP_STYLE_INDEX(distanceFade), 0, 1, 1, nullptr, 0},
        {CatGlobal, KindSlider, "esp.style.fadeStart", ESP_STYLE_INDEX(fadeStart), 0, 5000, 1, nullptr, 0},
        {CatGlobal, KindSlider, "esp.style.fadeEnd", ESP_STYLE_INDEX(fadeEnd), 0, 5000, 1, nullptr, 0},
        {CatGlobal, KindSlider, "esp.style.fadeMinAlpha", ESP_STYLE_INDEX(fadeMinAlpha), 0, 100, 1, nullptr, 0},
        {CatGlobal, KindSlider, "esp.style.smoothing", ESP_STYLE_INDEX(smoothing), 0, 90, 1, nullptr, 0},
        {CatGlobal, KindCheck, "esp.style.fadeInOut", ESP_STYLE_INDEX(fadeInOut), 0, 1, 1, nullptr, 0},
        {CatGlobal, KindSlider, "esp.style.fadeMs", ESP_STYLE_INDEX(fadeMs), 50, 2000, 1, nullptr, 0},
        {CatElements, KindCheck, "esp.style.showBox", ESP_STYLE_INDEX(showBox), 0, 1, 1, nullptr, 0},
        {CatElements, KindCheck, "esp.style.showSkeleton", ESP_STYLE_INDEX(showSkeleton), 0, 1, 1, nullptr, 0},
        {CatElements, KindCheck, "esp.style.showJoints", ESP_STYLE_INDEX(showJoints), 0, 1, 1, nullptr, 0},
        {CatElements, KindCheck, "esp.style.showHeadCircle", ESP_STYLE_INDEX(showHeadCircle), 0, 1, 1, nullptr, 0},
        {CatElements, KindCheck, "esp.style.showHealthBar", ESP_STYLE_INDEX(showHealthBar), 0, 1, 1, nullptr, 0},
        {CatElements, KindCheck, "esp.style.showHealthText", ESP_STYLE_INDEX(showHealthText), 0, 1, 1, nullptr, 0},
        {CatElements, KindCheck, "esp.style.outline", ESP_STYLE_INDEX(outline), 0, 1, 1, nullptr, 0},
        {CatBox, KindSlider, "esp.style.boxThickness", ESP_STYLE_INDEX(boxThickness), 5, 100, 10, nullptr, 0},
        {CatBox, KindSlider, "esp.style.box3dThickness", ESP_STYLE_INDEX(box3dThickness), 5, 100, 10, nullptr, 0},
        {CatBox, KindSlider, "esp.style.outlineThickness", ESP_STYLE_INDEX(outlineThickness), 0, 100, 10, nullptr, 0},
        {CatBox, KindSlider, "esp.style.outlineAlpha", ESP_STYLE_INDEX(outlineAlpha), 0, 255, 1, nullptr, 0},
        {CatBox, KindSlider, "esp.style.boxAlpha", ESP_STYLE_INDEX(boxAlpha), 0, 255, 1, nullptr, 0},
        {CatBox, KindCheck, "esp.style.boxFill", ESP_STYLE_INDEX(boxFill), 0, 1, 1, nullptr, 0},
        {CatBox, KindColor, "esp.style.fillColor", ESP_STYLE_INDEX(fillColor), 0, 255, 1, nullptr, 0},
        {CatBox, KindCheck, "esp.style.fillGradient", ESP_STYLE_INDEX(fillGradient), 0, 1, 1, nullptr, 0},
        {CatBox, KindColor, "esp.style.fillColor2", ESP_STYLE_INDEX(fillColor2), 0, 255, 1, nullptr, 0},
        {CatBox, KindSlider, "esp.style.boxRounding", ESP_STYLE_INDEX(boxRounding), 0, 20, 1, nullptr, 0},
        {CatBox, KindSlider, "esp.style.boxPadding", ESP_STYLE_INDEX(boxPadding), 0, 40, 1, nullptr, 0},
        {CatBox, KindSlider, "esp.style.boxHeadroom", ESP_STYLE_INDEX(boxHeadroom), 0, 40, 1, nullptr, 0},
        {CatBox, KindChoice, "esp.style.box3dFaces", ESP_STYLE_INDEX(box3dFaces), 0, 2, 1, kOptions_box3dFaces, 3},
        {CatSkeleton, KindSlider, "esp.style.boneThickness", ESP_STYLE_INDEX(boneThickness), 0, 100, 10, nullptr, 0},
        {CatSkeleton, KindSlider, "esp.style.jointSize", ESP_STYLE_INDEX(jointSize), 0, 100, 10, nullptr, 0},
        {CatSkeleton, KindSlider, "esp.style.headThickness", ESP_STYLE_INDEX(headThickness), 0, 100, 10, nullptr, 0},
        {CatSkeleton, KindSlider, "esp.style.headScale", ESP_STYLE_INDEX(headScale), 25, 300, 1, nullptr, 0},
        {CatSkeleton, KindSlider, "esp.style.boneOutline", ESP_STYLE_INDEX(boneOutline), 0, 60, 10, nullptr, 0},
        {CatSkeleton, KindSlider, "esp.style.skeletonAlpha", ESP_STYLE_INDEX(skeletonAlpha), 0, 255, 1, nullptr, 0},
        {CatSkeleton, KindCheck, "esp.style.skeletonFade", ESP_STYLE_INDEX(skeletonFade), 0, 1, 1, nullptr, 0},
        {CatSkeleton, KindSlider, "esp.style.skeletonFadeNear", ESP_STYLE_INDEX(skeletonFadeNear), 0, 5000, 1, nullptr, 0},
        {CatSkeleton, KindSlider, "esp.style.skeletonFadeFar", ESP_STYLE_INDEX(skeletonFadeFar), 0, 5000, 1, nullptr, 0},
        {CatSkeleton, KindSlider, "esp.style.skeletonFadeMin", ESP_STYLE_INDEX(skeletonFadeMin), 0, 255, 1, nullptr, 0},
        {CatSkeleton, KindChoice, "esp.style.skeletonColorMode", ESP_STYLE_INDEX(skeletonColorMode), 0, 1, 1, kOptions_skeletonColorMode, 2},
        {CatSkeleton, KindCheck, "esp.style.teamSkeletonColors", ESP_STYLE_INDEX(teamSkeletonColors), 0, 1, 1, nullptr, 0},
        {CatSkeleton, KindColor, "esp.style.allyBoneColor", ESP_STYLE_INDEX(allyBoneColor), 0, 255, 1, nullptr, 0},
        {CatSkeleton, KindColor, "esp.style.allyJointColor", ESP_STYLE_INDEX(allyJointColor), 0, 255, 1, nullptr, 0},
        {CatSkeleton, KindChoice, "esp.style.jointShape", ESP_STYLE_INDEX(jointShape), 0, 1, 1, kOptions_jointShape, 2},
        {CatSkeleton, KindCheck, "esp.style.headColorOverride", ESP_STYLE_INDEX(headColorOverride), 0, 1, 1, nullptr, 0},
        {CatSkeleton, KindColor, "esp.style.headColor", ESP_STYLE_INDEX(headColor), 0, 255, 1, nullptr, 0},
        {CatSkeleton, KindCheck, "esp.style.headFilled", ESP_STYLE_INDEX(headFilled), 0, 1, 1, nullptr, 0},
        {CatBar, KindChoice, "esp.style.barPosition", ESP_STYLE_INDEX(barPosition), 0, 3, 1, kOptions_barPosition, 4},
        {CatBar, KindSlider, "esp.style.barGap", ESP_STYLE_INDEX(barGap), 0, 200, 10, nullptr, 0},
        {CatBar, KindSlider, "esp.style.barLength", ESP_STYLE_INDEX(barLength), 20, 100, 1, nullptr, 0},
        {CatBar, KindChoice, "esp.style.barColorMode", ESP_STYLE_INDEX(barColorMode), 0, 2, 1, kOptions_barColorMode, 3},
        {CatBar, KindColor, "esp.style.barHighColor", ESP_STYLE_INDEX(barHighColor), 0, 255, 1, nullptr, 0},
        {CatBar, KindColor, "esp.style.barMidColor", ESP_STYLE_INDEX(barMidColor), 0, 255, 1, nullptr, 0},
        {CatBar, KindColor, "esp.style.barLowColor", ESP_STYLE_INDEX(barLowColor), 0, 255, 1, nullptr, 0},
        {CatBar, KindColor, "esp.style.barSolidColor", ESP_STYLE_INDEX(barSolidColor), 0, 255, 1, nullptr, 0},
        {CatBar, KindChoice, "esp.style.barFillStyle", ESP_STYLE_INDEX(barFillStyle), 0, 2, 1, kOptions_barFillStyle, 3},
        {CatBar, KindColor, "esp.style.barBackground", ESP_STYLE_INDEX(barBackground), 0, 255, 1, nullptr, 0},
        {CatBar, KindColor, "esp.style.barBorder", ESP_STYLE_INDEX(barBorder), 0, 255, 1, nullptr, 0},
        {CatBar, KindSlider, "esp.style.barRounding", ESP_STYLE_INDEX(barRounding), 0, 10, 1, nullptr, 0},
        {CatBar, KindSlider, "esp.style.barSegments", ESP_STYLE_INDEX(barSegments), 0, 20, 1, nullptr, 0},
        {CatBar, KindCheck, "esp.style.barTicks", ESP_STYLE_INDEX(barTicks), 0, 1, 1, nullptr, 0},
        {CatBar, KindCheck, "esp.style.barTrail", ESP_STYLE_INDEX(barTrail), 0, 1, 1, nullptr, 0},
        {CatBar, KindColor, "esp.style.barTrailColor", ESP_STYLE_INDEX(barTrailColor), 0, 255, 1, nullptr, 0},
        {CatBar, KindSlider, "esp.style.barTrailHoldMs", ESP_STYLE_INDEX(barTrailHoldMs), 0, 2000, 1, nullptr, 0},
        {CatBar, KindSlider, "esp.style.barTrailSpeed", ESP_STYLE_INDEX(barTrailSpeed), 10, 500, 1, nullptr, 0},
        {CatBar, KindCheck, "esp.style.barPulse", ESP_STYLE_INDEX(barPulse), 0, 1, 1, nullptr, 0},
        {CatBar, KindSlider, "esp.style.barPulseThreshold", ESP_STYLE_INDEX(barPulseThreshold), 0, 100, 1, nullptr, 0},
        {CatBar, KindSlider, "esp.style.barPulseSpeed", ESP_STYLE_INDEX(barPulseSpeed), 1, 100, 10, nullptr, 0},
        {CatBar, KindCheck, "esp.style.barHideFull", ESP_STYLE_INDEX(barHideFull), 0, 1, 1, nullptr, 0},
        {CatText, KindChoice, "esp.style.hpTextColorMode", ESP_STYLE_INDEX(hpTextColorMode), 0, 1, 1, kOptions_hpTextColorMode, 2},
        {CatText, KindColor, "esp.style.hpTextColor", ESP_STYLE_INDEX(hpTextColor), 0, 255, 1, nullptr, 0},
        {CatText, KindChoice, "esp.style.hpFormat", ESP_STYLE_INDEX(hpFormat), 0, 2, 1, kOptions_hpFormat, 3},
        {CatText, KindChoice, "esp.style.hpTextPosition", ESP_STYLE_INDEX(hpTextPosition), 0, 2, 1, kOptions_hpTextPosition, 3},
        {CatText, KindChoice, "esp.style.textEffect", ESP_STYLE_INDEX(textEffect), 0, 2, 1, kOptions_textEffect, 3},
        {CatText, KindCheck, "esp.style.textBackground", ESP_STYLE_INDEX(textBackground), 0, 1, 1, nullptr, 0},
        {CatText, KindColor, "esp.style.textBackgroundColor", ESP_STYLE_INDEX(textBackgroundColor), 0, 255, 1, nullptr, 0},
        {CatText, KindChoice, "esp.style.infoColorMode", ESP_STYLE_INDEX(infoColorMode), 0, 1, 1, kOptions_infoColorMode, 2},
        {CatText, KindColor, "esp.style.infoColor", ESP_STYLE_INDEX(infoColor), 0, 255, 1, nullptr, 0},
        {CatText, KindCheck, "esp.style.teamInfoColors", ESP_STYLE_INDEX(teamInfoColors), 0, 1, 1, nullptr, 0},
        {CatText, KindColor, "esp.style.allyInfoColor", ESP_STYLE_INDEX(allyInfoColor), 0, 255, 1, nullptr, 0},
        {CatText, KindSlider, "esp.style.infoTextSize", ESP_STYLE_INDEX(infoTextSize), 0, 60, 1, nullptr, 0},
        {CatText, KindChoice, "esp.style.infoPosition", ESP_STYLE_INDEX(infoPosition), 0, 2, 1, kOptions_infoPosition, 3},
        {CatText, KindChoice, "esp.style.distancePosition", ESP_STYLE_INDEX(distancePosition), 0, 1, 1, kOptions_distancePosition, 2},
        {CatText, KindSlider, "esp.style.distanceDecimals", ESP_STYLE_INDEX(distanceDecimals), 0, 2, 1, nullptr, 0},
        {CatText, KindCheck, "esp.style.distanceUnit", ESP_STYLE_INDEX(distanceUnit), 0, 1, 1, nullptr, 0},
        {CatText, KindCheck, "esp.style.textScaleByDistance", ESP_STYLE_INDEX(textScaleByDistance), 0, 1, 1, nullptr, 0},
        {CatText, KindSlider, "esp.style.textScaleNear", ESP_STYLE_INDEX(textScaleNear), 0, 5000, 1, nullptr, 0},
        {CatText, KindSlider, "esp.style.textScaleFar", ESP_STYLE_INDEX(textScaleFar), 0, 5000, 1, nullptr, 0},
        {CatText, KindSlider, "esp.style.textScaleMax", ESP_STYLE_INDEX(textScaleMax), 100, 200, 1, nullptr, 0},
        {CatText, KindSlider, "esp.style.textScaleMin", ESP_STYLE_INDEX(textScaleMin), 30, 100, 1, nullptr, 0},
        {CatSnapline, KindChoice, "esp.style.snapColorMode", ESP_STYLE_INDEX(snapColorMode), 0, 1, 1, kOptions_snapColorMode, 2},
        {CatSnapline, KindColor, "esp.style.snapColor", ESP_STYLE_INDEX(snapColor), 0, 255, 1, nullptr, 0},
        {CatSnapline, KindCheck, "esp.style.snapFromCenter", ESP_STYLE_INDEX(snapFromCenter), 0, 1, 1, nullptr, 0},
        {CatSnapline, KindChoice, "esp.style.snapEnd", ESP_STYLE_INDEX(snapEnd), 0, 4, 1, kOptions_snapEnd, 5},
        {CatSnapline, KindSlider, "esp.style.snapDash", ESP_STYLE_INDEX(snapDash), 10, 500, 10, nullptr, 0},
        {CatSnapline, KindSlider, "esp.style.snapGap", ESP_STYLE_INDEX(snapGap), 10, 500, 10, nullptr, 0},
        {CatSnapline, KindSlider, "esp.style.snapSpeed", ESP_STYLE_INDEX(snapSpeed), 0, 500, 1, nullptr, 0},
        {CatSnapline, KindCheck, "esp.style.snapOutline", ESP_STYLE_INDEX(snapOutline), 0, 1, 1, nullptr, 0},
        {CatSnapline, KindCheck, "esp.style.snapFade", ESP_STYLE_INDEX(snapFade), 0, 1, 1, nullptr, 0},
        {CatArrow, KindColor, "esp.style.allyArrowColor", ESP_STYLE_INDEX(allyArrowColor), 0, 255, 1, nullptr, 0},
        {CatArrow, KindSlider, "esp.style.arrowGap", ESP_STYLE_INDEX(arrowGap), 0, 300, 10, nullptr, 0},
        {CatArrow, KindChoice, "esp.style.arrowShape", ESP_STYLE_INDEX(arrowShape), 0, 2, 1, kOptions_arrowShape, 3},
        {CatArrow, KindCheck, "esp.style.arrowOutline", ESP_STYLE_INDEX(arrowOutline), 0, 1, 1, nullptr, 0},
        {CatArrow, KindCheck, "esp.style.arrowBob", ESP_STYLE_INDEX(arrowBob), 0, 1, 1, nullptr, 0},
        {CatDirection, KindColor, "esp.style.dirColor", ESP_STYLE_INDEX(dirColor), 0, 255, 1, nullptr, 0},
        {CatDirection, KindCheck, "esp.style.dirGlow", ESP_STYLE_INDEX(dirGlow), 0, 1, 1, nullptr, 0},
        {CatDirection, KindSlider, "esp.style.dirGlowLayers", ESP_STYLE_INDEX(dirGlowLayers), 1, 10, 1, nullptr, 0},
        {CatDirection, KindSlider, "esp.style.dirGlowStrength", ESP_STYLE_INDEX(dirGlowStrength), 0, 200, 1, nullptr, 0},
        {CatDirection, KindCheck, "esp.style.dirPulse", ESP_STYLE_INDEX(dirPulse), 0, 1, 1, nullptr, 0},
        {CatDirection, KindSlider, "esp.style.dirPulseMin", ESP_STYLE_INDEX(dirPulseMin), 1, 200, 10, nullptr, 0},
        {CatDirection, KindSlider, "esp.style.dirPulseMax", ESP_STYLE_INDEX(dirPulseMax), 1, 200, 10, nullptr, 0},
        {CatDirection, KindSlider, "esp.style.dirMargin", ESP_STYLE_INDEX(dirMargin), 0, 2000, 10, nullptr, 0},
        {CatDirection, KindChoice, "esp.style.dirLayout", ESP_STYLE_INDEX(dirLayout), 0, 1, 1, kOptions_dirLayout, 2},
        {CatDirection, KindSlider, "esp.style.dirRingRadius", ESP_STYLE_INDEX(dirRingRadius), 30, 1000, 1, nullptr, 0},
        {CatDirection, KindCheck, "esp.style.dirShowDistance", ESP_STYLE_INDEX(dirShowDistance), 0, 1, 1, nullptr, 0},
        {CatDirection, KindSlider, "esp.style.dirMaxCount", ESP_STYLE_INDEX(dirMaxCount), 0, 32, 1, nullptr, 0},
        {CatDirection, KindCheck, "esp.style.dirAllies", ESP_STYLE_INDEX(dirAllies), 0, 1, 1, nullptr, 0},
        {CatDirection, KindColor, "esp.style.dirAllyColor", ESP_STYLE_INDEX(dirAllyColor), 0, 255, 1, nullptr, 0},
        {CatScene, KindChoice, "esp.style.occludedMode", ESP_STYLE_INDEX(occludedMode), 0, 2, 1, kOptions_occludedMode, 3},
        {CatScene, KindSlider, "esp.style.occludedBrightness", ESP_STYLE_INDEX(occludedBrightness), 0, 100, 1, nullptr, 0},
        {CatScene, KindSlider, "esp.style.occludedAlpha", ESP_STYLE_INDEX(occludedAlpha), 0, 100, 1, nullptr, 0},
        {CatScene, KindCheck, "esp.style.occludedColors", ESP_STYLE_INDEX(occludedColors), 0, 1, 1, nullptr, 0},
        {CatScene, KindColor, "esp.style.boxHiddenColor", ESP_STYLE_INDEX(boxHiddenColor), 0, 255, 1, nullptr, 0},
        {CatScene, KindColor, "esp.style.skeletonHiddenColor", ESP_STYLE_INDEX(skeletonHiddenColor), 0, 255, 1, nullptr, 0},
        {CatScene, KindCheck, "esp.style.wallBox", ESP_STYLE_INDEX(wallBox), 0, 1, 1, nullptr, 0},
        {CatScene, KindCheck, "esp.style.wallSkeleton", ESP_STYLE_INDEX(wallSkeleton), 0, 1, 1, nullptr, 0},
        {CatScene, KindCheck, "esp.style.wallHealth", ESP_STYLE_INDEX(wallHealth), 0, 1, 1, nullptr, 0},
        {CatHighlight, KindCheck, "esp.style.aimHighlight", ESP_STYLE_INDEX(aimHighlight), 0, 1, 1, nullptr, 0},
        {CatHighlight, KindColor, "esp.style.aimColor", ESP_STYLE_INDEX(aimColor), 0, 255, 1, nullptr, 0},
        {CatHighlight, KindSlider, "esp.style.aimThickness", ESP_STYLE_INDEX(aimThickness), 100, 400, 1, nullptr, 0},
        {CatHighlight, KindSlider, "esp.style.markerRadius", ESP_STYLE_INDEX(markerRadius), 10, 200, 10, nullptr, 0},
        {CatHighlight, KindChoice, "esp.style.markerColorMode", ESP_STYLE_INDEX(markerColorMode), 0, 1, 1, kOptions_markerColorMode, 2},
        {CatHighlight, KindColor, "esp.style.markerColor", ESP_STYLE_INDEX(markerColor), 0, 255, 1, nullptr, 0},
        {CatHighlight, KindCheck, "esp.style.markerFilled", ESP_STYLE_INDEX(markerFilled), 0, 1, 1, nullptr, 0},
        {CatItems, KindCheck, "esp.style.showWeaponLabels", ESP_STYLE_INDEX(showWeaponLabels), 0, 1, 1, nullptr, 0},
        {CatItems, KindCheck, "esp.style.weaponLabelName", ESP_STYLE_INDEX(weaponLabelName), 0, 1, 1, nullptr, 0},
        {CatItems, KindCheck, "esp.style.weaponLabelDistance", ESP_STYLE_INDEX(weaponLabelDistance), 0, 1, 1, nullptr, 0},
        {CatItems, KindCheck, "esp.style.weaponLabelMarker", ESP_STYLE_INDEX(weaponLabelMarker), 0, 1, 1, nullptr, 0},
        {CatItems, KindSlider, "esp.style.weaponLabelMaxDistance", ESP_STYLE_INDEX(weaponLabelMaxDistance), 0, 1000, 1, nullptr, 0},
        {CatItems, KindSlider, "esp.style.weaponLabelSize", ESP_STYLE_INDEX(weaponLabelSize), 60, 300, 10, nullptr, 0},
        {CatItems, KindColor, "esp.style.weaponLabelColor", ESP_STYLE_INDEX(weaponLabelColor), 0, 255, 1, nullptr, 0},
        {CatItems, KindCheck, "esp.style.showGrenadeArcs", ESP_STYLE_INDEX(showGrenadeArcs), 0, 1, 1, nullptr, 0},
        {CatItems, KindColor, "esp.style.grenadeArcColor", ESP_STYLE_INDEX(grenadeArcColor), 0, 255, 1, nullptr, 0},
        {CatItems, KindSlider, "esp.style.grenadeArcThickness", ESP_STYLE_INDEX(grenadeArcThickness), 5, 100, 10, nullptr, 0},
        {CatItems, KindSlider, "esp.style.grenadeArcLinger", ESP_STYLE_INDEX(grenadeArcLinger), 0, 100, 10, nullptr, 0},
        {CatItems, KindCheck, "esp.style.grenadeArcFade", ESP_STYLE_INDEX(grenadeArcFade), 0, 1, 1, nullptr, 0},
        {CatItems, KindCheck, "esp.style.grenadeMarker", ESP_STYLE_INDEX(grenadeMarker), 0, 1, 1, nullptr, 0},
    };
    inline constexpr int kControlCount = static_cast<int>(sizeof(kControls) / sizeof(kControls[0]));

    inline int *Field(Settings &s, int index) { return reinterpret_cast<int *>(&s) + index; }
    inline const int *Field(const Settings &s, int index) { return reinterpret_cast<const int *>(&s) + index; }

    constexpr int Clamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

    // Every field except the reserved ones has exactly one control, so clamping by control
    // covers the struct; reserved fields are forced to 0.
    inline Settings Normalize(Settings s)
    {
        s.showSelf = 0;
        for (const Control &c: kControls)
        {
            int *v = Field(s, c.index);
            if (c.kind == KindColor)
                for (int i = 0; i < 4; ++i) v[i] = Clamp(v[i], 0, 255);
            else
                *v = Clamp(*v, c.minimum, c.maximum);
        }
        return s;
    }

    inline bool Equal(const Settings &a, const Settings &b)
    {
        const auto *x = reinterpret_cast<const BYTE *>(&a);
        const auto *y = reinterpret_cast<const BYTE *>(&b);
        for (SIZE_T i = 0; i < sizeof(a); ++i) if (x[i] != y[i]) return false;
        return true;
    }

    // Nonblocking paired-process seqlock (same protocol as ChamsConfig). A contended UI retries next frame.
    inline bool Read(volatile LONG &seq, const volatile Settings &source, Settings &out)
    {
        const LONG before = InterlockedCompareExchange(&seq, 0, 0);
        if (before & 1) return false;
        auto *dst = reinterpret_cast<BYTE *>(&out);
        const auto *src = reinterpret_cast<const volatile BYTE *>(&source);
        for (SIZE_T i = 0; i < sizeof(out); ++i) dst[i] = src[i];
        MemoryBarrier();
        if (InterlockedCompareExchange(&seq, 0, 0) != before) return false;
        out = Normalize(out);
        return true;
    }

    inline bool Write(volatile LONG &seq, volatile Settings &dest, const Settings &input)
    {
        const LONG before = InterlockedCompareExchange(&seq, 0, 0);
        if ((before & 1) || InterlockedCompareExchange(&seq, before | 1, before) != before) return false;
        const Settings s = Normalize(input);
        auto *dst = reinterpret_cast<volatile BYTE *>(&dest);
        const auto *src = reinterpret_cast<const BYTE *>(&s);
        for (SIZE_T i = 0; i < sizeof(s); ++i) dst[i] = src[i];
        MemoryBarrier();
        InterlockedExchange(&seq, static_cast<LONG>(static_cast<ULONG>(before) + 2u));
        return true;
    }
} // namespace EspStyleConfig
