#pragma once
#include "EspStyle.h"

// Presentation-only: where each EspStyleConfig control is drawn on the
// Visuals page. The DLL's ImGui menu reads this table.
// No settings, feature bits or shared-memory ABI are changed.
namespace VisualsLayout
{
    // One block per card area. Inline rows are drawn in the card body;
    // the other rows are drawn inside the card's collapsible "advanced" fold.
    enum Block : int
    {
        BlockMasterGlobal = 0,
        BlockMasterScene,
        BlockBox,
        BlockSkeleton,
        BlockHealth,
        BlockText,
        BlockSnapline,
        BlockArrow,
        BlockDirection,
        BlockAimMarkers,
        BlockItems,
        BlockCount
    };

    // Language key of each block's fold header.
    inline constexpr const char *kBlockKeys[BlockCount] = {
        "esp.style.cat.global",
        "esp.style.cat.scene",
        "visuals.advanced",
        "visuals.advanced",
        "visuals.advanced",
        "visuals.advanced",
        "visuals.advanced",
        "visuals.advanced",
        "visuals.advanced",
        "esp.style.cat.highlight",
        "visuals.advanced",
    };

    struct Placement
    {
        int index; // EspStyleConfig::Control::index (ESP_STYLE_INDEX(field))
        int block; // Block
        int inlineRow; // 1 = card body, 0 = advanced fold
        int pair; // 1 = KindColor drawn as a swatch on the previous KindCheck row
    };

    // Order of this table is the drawing order inside each block.
    inline constexpr Placement kPlacements[] = {
        {ESP_STYLE_INDEX(masterAlpha), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(thicknessScale), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(dpiScaling), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(maxDistance), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(distanceFade), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(fadeStart), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(fadeEnd), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(fadeMinAlpha), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(smoothing), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(fadeInOut), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(fadeMs), BlockMasterGlobal, 0, 0},
        {ESP_STYLE_INDEX(occludedMode), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(occludedBrightness), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(occludedAlpha), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(occludedColors), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(boxHiddenColor), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(skeletonHiddenColor), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(wallBox), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(wallSkeleton), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(wallHealth), BlockMasterScene, 0, 0},
        {ESP_STYLE_INDEX(showBox), BlockBox, 1, 0},
        {ESP_STYLE_INDEX(outline), BlockBox, 1, 0},
        {ESP_STYLE_INDEX(boxThickness), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(box3dThickness), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(outlineThickness), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(outlineAlpha), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(boxAlpha), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(boxFill), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(fillColor), BlockBox, 0, 1},
        {ESP_STYLE_INDEX(fillGradient), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(fillColor2), BlockBox, 0, 1},
        {ESP_STYLE_INDEX(boxRounding), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(boxPadding), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(boxHeadroom), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(box3dFaces), BlockBox, 0, 0},
        {ESP_STYLE_INDEX(showSkeleton), BlockSkeleton, 1, 0},
        {ESP_STYLE_INDEX(showJoints), BlockSkeleton, 1, 0},
        {ESP_STYLE_INDEX(showHeadCircle), BlockSkeleton, 1, 0},
        {ESP_STYLE_INDEX(boneThickness), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(jointSize), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(headThickness), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(headScale), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(boneOutline), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(skeletonAlpha), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(skeletonFade), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(skeletonFadeNear), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(skeletonFadeFar), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(skeletonFadeMin), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(skeletonColorMode), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(teamSkeletonColors), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(allyBoneColor), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(allyJointColor), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(jointShape), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(headColorOverride), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(headColor), BlockSkeleton, 0, 1},
        {ESP_STYLE_INDEX(headFilled), BlockSkeleton, 0, 0},
        {ESP_STYLE_INDEX(showHealthBar), BlockHealth, 1, 0},
        {ESP_STYLE_INDEX(showHealthText), BlockHealth, 1, 0},
        {ESP_STYLE_INDEX(barPosition), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barGap), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barLength), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barColorMode), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barHighColor), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barMidColor), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barLowColor), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barSolidColor), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barFillStyle), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barBackground), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barBorder), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barRounding), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barSegments), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barTicks), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barTrail), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barTrailColor), BlockHealth, 0, 1},
        {ESP_STYLE_INDEX(barTrailHoldMs), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barTrailSpeed), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barPulse), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barPulseThreshold), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barPulseSpeed), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(barHideFull), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(hpTextColorMode), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(hpTextColor), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(hpFormat), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(hpTextPosition), BlockHealth, 0, 0},
        {ESP_STYLE_INDEX(textEffect), BlockText, 0, 0},
        {ESP_STYLE_INDEX(textBackground), BlockText, 0, 0},
        {ESP_STYLE_INDEX(textBackgroundColor), BlockText, 0, 1},
        {ESP_STYLE_INDEX(infoColorMode), BlockText, 0, 0},
        {ESP_STYLE_INDEX(infoColor), BlockText, 0, 0},
        {ESP_STYLE_INDEX(teamInfoColors), BlockText, 0, 0},
        {ESP_STYLE_INDEX(allyInfoColor), BlockText, 0, 1},
        {ESP_STYLE_INDEX(infoTextSize), BlockText, 0, 0},
        {ESP_STYLE_INDEX(infoPosition), BlockText, 0, 0},
        {ESP_STYLE_INDEX(distancePosition), BlockText, 0, 0},
        {ESP_STYLE_INDEX(distanceDecimals), BlockText, 0, 0},
        {ESP_STYLE_INDEX(distanceUnit), BlockText, 0, 0},
        {ESP_STYLE_INDEX(textScaleByDistance), BlockText, 0, 0},
        {ESP_STYLE_INDEX(textScaleNear), BlockText, 0, 0},
        {ESP_STYLE_INDEX(textScaleFar), BlockText, 0, 0},
        {ESP_STYLE_INDEX(textScaleMax), BlockText, 0, 0},
        {ESP_STYLE_INDEX(textScaleMin), BlockText, 0, 0},
        {ESP_STYLE_INDEX(snapColorMode), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(snapColor), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(snapFromCenter), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(snapEnd), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(snapDash), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(snapGap), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(snapSpeed), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(snapOutline), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(snapFade), BlockSnapline, 0, 0},
        {ESP_STYLE_INDEX(allyArrowColor), BlockArrow, 0, 0},
        {ESP_STYLE_INDEX(arrowGap), BlockArrow, 0, 0},
        {ESP_STYLE_INDEX(arrowShape), BlockArrow, 0, 0},
        {ESP_STYLE_INDEX(arrowOutline), BlockArrow, 0, 0},
        {ESP_STYLE_INDEX(arrowBob), BlockArrow, 0, 0},
        {ESP_STYLE_INDEX(dirColor), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirGlow), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirGlowLayers), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirGlowStrength), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirPulse), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirPulseMin), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirPulseMax), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirMargin), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirLayout), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirRingRadius), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirShowDistance), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirMaxCount), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirAllies), BlockDirection, 0, 0},
        {ESP_STYLE_INDEX(dirAllyColor), BlockDirection, 0, 1},
        {ESP_STYLE_INDEX(aimHighlight), BlockAimMarkers, 0, 0},
        {ESP_STYLE_INDEX(aimColor), BlockAimMarkers, 0, 1},
        {ESP_STYLE_INDEX(aimThickness), BlockAimMarkers, 0, 0},
        {ESP_STYLE_INDEX(markerRadius), BlockAimMarkers, 0, 0},
        {ESP_STYLE_INDEX(markerColorMode), BlockAimMarkers, 0, 0},
        {ESP_STYLE_INDEX(markerColor), BlockAimMarkers, 0, 0},
        {ESP_STYLE_INDEX(markerFilled), BlockAimMarkers, 0, 0},
        {ESP_STYLE_INDEX(showWeaponLabels), BlockItems, 1, 0},
        {ESP_STYLE_INDEX(weaponLabelColor), BlockItems, 1, 1},
        {ESP_STYLE_INDEX(showGrenadeArcs), BlockItems, 1, 0},
        {ESP_STYLE_INDEX(grenadeArcColor), BlockItems, 1, 1},
        {ESP_STYLE_INDEX(weaponLabelName), BlockItems, 0, 0},
        {ESP_STYLE_INDEX(weaponLabelDistance), BlockItems, 0, 0},
        {ESP_STYLE_INDEX(weaponLabelMarker), BlockItems, 0, 0},
        {ESP_STYLE_INDEX(weaponLabelMaxDistance), BlockItems, 0, 0},
        {ESP_STYLE_INDEX(weaponLabelSize), BlockItems, 0, 0},
        {ESP_STYLE_INDEX(grenadeArcThickness), BlockItems, 0, 0},
        {ESP_STYLE_INDEX(grenadeArcLinger), BlockItems, 0, 0},
        {ESP_STYLE_INDEX(grenadeArcFade), BlockItems, 0, 0},
        {ESP_STYLE_INDEX(grenadeMarker), BlockItems, 0, 0},
    };
    inline constexpr int kPlacementCount = static_cast<int>(sizeof(kPlacements) / sizeof(kPlacements[0]));

    // The control whose Settings index is `index`, or nullptr.
    constexpr const EspStyleConfig::Control *FindControl(int index)
    {
        for (const EspStyleConfig::Control &c: EspStyleConfig::kControls)
            if (c.index == index) return &c;
        return nullptr;
    }

    constexpr bool EveryControlPlacedOnce()
    {
        for (const EspStyleConfig::Control &c: EspStyleConfig::kControls)
        {
            int count = 0;
            for (const Placement &p: kPlacements)
                if (p.index == c.index) ++count;
            if (count != 1) return false;
        }
        return true;
    }

    constexpr bool PairsValid()
    {
        for (int i = 0; i < kPlacementCount; ++i)
        {
            const Placement &p = kPlacements[i];
            if (p.block < 0 || p.block >= BlockCount) return false;
            if (!p.pair) continue;
            if (i == 0) return false;
            const Placement &prev = kPlacements[i - 1];
            const EspStyleConfig::Control *color = FindControl(p.index);
            const EspStyleConfig::Control *check = FindControl(prev.index);
            if (!color || !check || prev.pair || prev.block != p.block || prev.inlineRow != p.inlineRow ||
                check->kind != EspStyleConfig::KindCheck || color->kind != EspStyleConfig::KindColor)
                return false;
        }
        return true;
    }

    static_assert(kPlacementCount == EspStyleConfig::kControlCount, "VisualsLayout: placement count must match kControls");
    static_assert(EveryControlPlacedOnce(), "VisualsLayout: every ESP style control must be placed exactly once");
    static_assert(PairsValid(), "VisualsLayout: a pair entry must be a colour directly after a check in the same block");
} // namespace VisualsLayout
