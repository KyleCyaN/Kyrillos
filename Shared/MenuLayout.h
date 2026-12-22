#pragma once

// Presentation-only ownership. No feature bits or shared-memory ABI are
// changed.
namespace MenuLayout
{
    enum class Page { Rage, Legit, Visuals, Misc, Configs, Count };

    enum class Section { Main, Weapons, AntiAim, Misc, Esp, Chams, World, Count };

    enum class Group
    {
        Silent,
        Accuracy,
        Ammo,
        FireRate,
        Handling,
        Orientation,
        Position,
        Advanced,
        Aim,
        AutoTrigger,
        EspMaster,
        EspBox,
        EspSkeleton,
        EspHealth,
        EspText,
        EspSnapline,
        EspArrow,
        EspDirection,
        ChamsObject,
        ChamsBase,
        ChamsOverlay,
        ChamsGlobal,
        ChamsGhost,
        WorldVision,
        WorldAim,
        WorldItems,
        Session,
        Speed,
        Movement,
        Account,
        Vip,
        Revive,
        Respawn,
        Match,
        Zombie,
        Stability,
        Language,
        Opacity,
        Hud,
        HudFeatures,
        Appearance,
    };

    constexpr int PageCount = static_cast<int>(Page::Count);
    constexpr int SectionCount = static_cast<int>(Section::Count);
    constexpr const char *PageKeys[] = {
        "ui.tab.rage", "ui.tab.legit",
        "ui.tab.visuals", "ui.tab.misc",
        "ui.tab.configs"
    };
    constexpr const char *SectionKeys[] = {
        "ui.section.main", "ui.section.weapons",
        "ui.section.anti_aim",
        "ui.section.misc",
        "ui.section.esp", "ui.section.chams",
        "ui.section.world"
    };

    struct Card
    {
        Group group;
        Page page;
        Section section;
        const char *id;
        const char *headingKey; // nullptr = no group tag (title only)
        const char *captionKey;
    };

    constexpr Card Cards[] = {
        {
            Group::Silent, Page::Rage, Section::Main, "Silent", "ui.group.general",
            "battle.aimbot.silent"
        },
        {
            Group::Accuracy, Page::Rage, Section::Main, "Accuracy",
            "ui.group.accuracy", "battle.accuracy"
        },
        {
            Group::Ammo, Page::Rage, Section::Weapons, "Ammo", "ui.group.general",
            "ui.weapon"
        },
        {
            Group::FireRate, Page::Rage, Section::Weapons, "FireRate",
            "ui.group.exploits", "battle.rapid_fire"
        },
        {
            Group::Handling, Page::Rage, Section::Weapons, "Handling",
            "ui.group.other", "ui.handling"
        },
        {
            Group::Orientation, Page::Rage, Section::AntiAim, "Orientation",
            "ui.group.general", "battle.spinbot"
        },
        {
            Group::Position, Page::Rage, Section::Misc, "Position",
            "ui.group.exploits", "ui.position"
        },
        {
            Group::Advanced, Page::Rage, Section::Misc, "Advanced", "ui.group.other",
            "ui.advanced"
        },
        {
            Group::Aim, Page::Legit, Section::Main, "Aim", "ui.group.general",
            "battle.aimbot"
        },
        {
            Group::AutoTrigger, Page::Legit, Section::Main, "AutoTrigger",
            "ui.group.other", "battle.auto_trigger"
        },
        {Group::EspMaster, Page::Visuals, Section::Esp, "EspMaster", nullptr, "visuals.card.master"},
        {Group::EspBox, Page::Visuals, Section::Esp, "EspBox", nullptr, "esp.style.cat.box"},
        {Group::EspSkeleton, Page::Visuals, Section::Esp, "EspSkeleton", nullptr, "esp.style.cat.skeleton"},
        {Group::EspHealth, Page::Visuals, Section::Esp, "EspHealth", nullptr, "visuals.card.health"},
        {Group::EspText, Page::Visuals, Section::Esp, "EspText", nullptr, "visuals.card.text"},
        {Group::EspSnapline, Page::Visuals, Section::Esp, "EspSnapline", nullptr, "esp.style.cat.snapline"},
        {Group::EspArrow, Page::Visuals, Section::Esp, "EspArrow", nullptr, "esp.style.cat.arrow"},
        {Group::EspDirection, Page::Visuals, Section::Esp, "EspDirection", nullptr, "esp.style.cat.direction"},
        {Group::ChamsObject, Page::Visuals, Section::Chams, "ChamsObject", nullptr, "chams.slot"},
        {Group::ChamsBase, Page::Visuals, Section::Chams, "ChamsBase", nullptr, "chams.material.base"},
        {Group::ChamsOverlay, Page::Visuals, Section::Chams, "ChamsOverlay", nullptr, "chams.material.overlay"},
        {Group::ChamsGlobal, Page::Visuals, Section::Chams, "ChamsGlobal", nullptr, "chams.global"},
        {Group::ChamsGhost, Page::Visuals, Section::Chams, "ChamsGhost", nullptr, "visuals.card.ghost"},
        {Group::WorldVision, Page::Visuals, Section::World, "WorldVision", nullptr, "ui.vision"},
        {Group::WorldAim, Page::Visuals, Section::World, "WorldAim", nullptr, "visuals.card.aim"},
        {Group::WorldItems, Page::Visuals, Section::World, "WorldItems", nullptr, "esp.style.cat.items"},
        {
            Group::Session, Page::Misc, Section::Main, "Session", "ui.group.general",
            "ui.session"
        },
        {
            Group::Speed, Page::Misc, Section::Main, "Speed", "ui.group.exploits",
            "general.speed_hack"
        },
        {
            Group::Movement, Page::Misc, Section::Main, "Movement",
            "ui.group.exploits", "ui.movement"
        },
        {
            Group::Account, Page::Misc, Section::Main, "Account", "ui.group.other",
            "ui.account"
        },
        {
            Group::Vip, Page::Misc, Section::Main, "Vip", "ui.group.other",
            "misc.vip"
        },
        {
            Group::Revive, Page::Misc, Section::Misc, "Revive", "ui.group.general",
            "protection.revive"
        },
        {
            Group::Respawn, Page::Misc, Section::Misc, "Respawn", "ui.group.general",
            "protection.respawn"
        },
        {
            Group::Match, Page::Misc, Section::Misc, "Match", "ui.group.other",
            "ui.match"
        },
        {
            Group::Zombie, Page::Misc, Section::Misc, "Zombie", "ui.group.other",
            "misc.zombie"
        },
        {
            Group::Stability, Page::Misc, Section::Misc, "Stability", "ui.group.other",
            "ui.stability"
        },
        {
            Group::Appearance, Page::Configs, Section::Main, "Appearance",
            "ui.group.general", "settings.theme"
        },
        {
            Group::Language, Page::Configs, Section::Main, "Language",
            "ui.group.general", "settings.language"
        },
        {
            Group::Opacity, Page::Configs, Section::Main, "Opacity", "ui.group.other",
            "settings.opacity"
        },
        {
            Group::Hud, Page::Configs, Section::Misc, "Hud", "ui.group.general",
            "settings.indicators"
        },
        {
            Group::HudFeatures, Page::Configs, Section::Misc, "HudFeatures",
            "ui.group.other", "ui.hud_features"
        },
    };

    inline bool HasSection(Page page, Section section)
    {
        for (const Card &card: Cards)
            if (card.page == page && card.section == section)
                return true;
        return false;
    }

    // First section of `page` that has cards (used when a remembered section
    // index no longer exists on that page).
    inline int FirstSection(Page page)
    {
        for (int i = 0; i < SectionCount; ++i)
            if (HasSection(page, static_cast<Section>(i)))
                return i;
        return 0;
    }

    inline int CardCount(Page page, Section section)
    {
        int count = 0;
        for (const Card &card: Cards)
            if (card.page == page && card.section == section)
                ++count;
        return count;
    }

    // HUD visibility is not a second feature switch. Keep these existing bit values
    // separate from feature controls, but organize their labels with the same
    // pages.
    struct Indicator
    {
        unsigned long long mask;
        Page page;
        const char *key;
    };

    constexpr Indicator Indicators[] = {
        {1ULL << 0, Page::Legit, "battle.aimbot"},
        {1ULL << 1, Page::Rage, "battle.aimbot.silent"},
        {1ULL << 2, Page::Legit, "battle.auto_trigger"},
        {1ULL << 42, Page::Rage, "battle.double_tap"},
        {1ULL << 4, Page::Rage, "battle.infinite_ammo"},
        {1ULL << 5, Page::Rage, "battle.rapid_fire"},
        {1ULL << 40, Page::Rage, "battle.custom_fire_rate"},
        {1ULL << 6, Page::Rage, "battle.accuracy"},
        {1ULL << 7, Page::Rage, "battle.recoilless"},
        {1ULL << 8, Page::Misc, "battle.fast_movement"},
        {1ULL << 9, Page::Misc, "battle.fast_respawn"},
        {1ULL << 10, Page::Visuals, "battle.thermal_vision"},
        {1ULL << 11, Page::Rage, "battle.ghost"},
        {1ULL << 12, Page::Rage, "battle.teleport_to_enemies_head"},
        {1ULL << 13, Page::Visuals, "battle.radar"},
        {1ULL << 14, Page::Rage, "battle.crash"},
        {1ULL << 27, Page::Visuals, "battle.wallhack"},
        {1ULL << 46, Page::Visuals, "battle.chams"},
        {1ULL << 28, Page::Misc, "battle.fly_hack"},
        {1ULL << 29, Page::Misc, "battle.no_clip"},
        {1ULL << 30, Page::Misc, "battle.under_map"},
        {1ULL << 31, Page::Rage, "battle.no_pump"},
        {1ULL << 32, Page::Rage, "battle.instant_reload"},
        {1ULL << 15, Page::Visuals, "esp.enable"},
        {1ULL << 16, Page::Visuals, "esp.enemy"},
        {1ULL << 17, Page::Visuals, "esp.friend"},
        {1ULL << 33, Page::Visuals, "esp.show_arrow"},
        {1ULL << 34, Page::Visuals, "esp.show_distance"},
        {1ULL << 35, Page::Visuals, "esp.arrow_on_friend"},
        {1ULL << 36, Page::Visuals, "esp.direction_indicator"},
        {1ULL << 37, Page::Visuals, "esp.corner_box"},
        {1ULL << 38, Page::Visuals, "esp.box_3d"},
        {1ULL << 18, Page::Misc, "protection.respawn"},
        {1ULL << 41, Page::Misc, "protection.revive"},
        {1ULL << 19, Page::Misc, "protection.anti_freeze"},
        {1ULL << 20, Page::Misc, "protection.anti_crash"},
        {1ULL << 44, Page::Misc, "protection.auto_team_switch"},
        {1ULL << 21, Page::Misc, "general.speed_hack"},
        {1ULL << 22, Page::Misc, "general.bot_lobby"},
        {1ULL << 23, Page::Misc, "misc.unlock_core_slot"},
        {1ULL << 24, Page::Misc, "misc.battle_pass"},
        {1ULL << 45, Page::Misc, "misc.end_events"},
        {1ULL << 25, Page::Misc, "misc.assassination_mission"},
        {1ULL << 26, Page::Misc, "misc.vip"},
    };
} // namespace MenuLayout
