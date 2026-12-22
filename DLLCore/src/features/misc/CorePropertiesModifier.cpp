#include "CorePropertiesModifier.h"
#include "../../../../languages/language.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <wchar.h>
#ifdef DLL_EXPORTS
#include "memory.h"
#include "features.h"
#include <d3d11.h>
#include "imgui.h"
#endif

namespace CorePropertiesModifier
{
    namespace
    {
        template<class T>
        T MinValue(T a, T b)
        {
            return a < b ? a : b;
        }

        template<class T>
        T MaxValue(T a, T b)
        {
            return a > b ? a : b;
        }

        template<class T>
        T ClampValue(T value, T low, T high)
        {
            return value < low ? low : (value > high ? high : value);
        }

        float AbsValue(float value)
        {
            return value < 0 ? -value : value;
        }

        bool FiniteValue(float value)
        {
            uint32_t bits{};
            memcpy(&bits, &value, sizeof(bits));
            return (bits & 0x7f800000u) != 0x7f800000u;
        }

        struct ByteBuffer
        {
            unsigned char *data{};
            size_t count{};

            ByteBuffer() = default;

            ByteBuffer(const ByteBuffer &) = delete;

            ByteBuffer &operator=(const ByteBuffer &) = delete;

            ~ByteBuffer()
            {
                if (data) HeapFree(GetProcessHeap(), 0, data);
            }

            bool SetSize(size_t size)
            {
                if (size > 16 * 1024 * 1024) return false;
                auto *next = size ? static_cast<unsigned char *>(HeapAlloc(GetProcessHeap(), 0, size)) : nullptr;
                if (size && !next) return false;
                if (data) HeapFree(GetProcessHeap(), 0, data);
                data = next;
                count = size;
                return true;
            }
        };

        const char *L(const char *key)
        {
            return LOC(key);
        }

#define CP(key) L("coreprops." key)

        struct Meta
        {
            uint32_t id;
            bool numeric;
            int atlas, x, y, w, h;
            Property props[Fields];
        };

        constexpr Meta metadata[] = {
            {
                0xccf83bf0u, true, 1, 1275, 1609, 115, 115,
                {
                    {"coreprops.property.duration", Kind::Seconds}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.damage_reduction", Kind::Percent}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // Regenerator
            {
                0xa13f0360u, false, 1, 823, 1491, 116, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // Ethereal
            {
                0x6dd84e12u, true, 1, 807, 1609, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.hp_bonus", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // Ambusher
            {
                0x210fcc39u, true, 1, 1392, 1609, 115, 115,
                {
                    {"coreprops.property.dust_multiplier", Kind::Scalar},
                    {"coreprops.property.dust_bonus", Kind::Percent}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // PIGGY BANK
            {
                0xd2a8bc23u, true, 1, 1743, 1609, 115, 115,
                {
                    {"coreprops.property.overheat_reduction", Kind::Percent},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // COOLER
            {
                0xe6bdb320u, false, 1, 469, 1491, 116, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // NECKGUARD
            {
                0x1b806ba3u, true, 1, 1158, 1609, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.movement_slow", Kind::Percent}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // TOXIC AREA
            {
                0x25cbaae6u, true, 1, 1283, 1491, 115, 115,
                {
                    {"coreprops.property.detection_radius_m", Kind::Scalar},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // SIXTH SENSE
            {
                0xf77e9904u, false, 1, 1, 1491, 115, 116,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // BERSERKER RAGE
            {
                0xf87e9a97u, true, 1, 1502, 1250, 116, 116,
                {
                    {"coreprops.property.respawn_reduction", Kind::Seconds},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // UNDYING
            {
                0x2aeb75dcu, true, 1, 118, 1491, 115, 116,
                {
                    {"coreprops.property.movement_bonus_per_kill", Kind::Percent},
                    {"coreprops.property.maximum_stacks", Kind::Count}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // MURDERBLITZ
            {
                0x2beb776fu, true, 1, 352, 1491, 115, 116,
                {
                    {"coreprops.property.invincibility_duration", Kind::Seconds},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // IMMORTAL
            {
                0xceab60cu, true, 1, 1738, 1250, 115, 116,
                {
                    {"coreprops.property.reveal_duration", Kind::Seconds}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // INFILTRATOR
            {
                0xdeab79fu, true, 1, 1620, 1250, 116, 116,
                {
                    {"coreprops.property.reveal_duration", Kind::Seconds},
                    {"coreprops.property.cooldown", Kind::Seconds}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // SEER
            {
                0x13410e60u, true, 1, 1855, 1250, 115, 116,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.incoming_damage_reduction", Kind::Percent},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // SPECTER
            {
                0x14410ff3u, true, 1, 235, 1491, 115, 116,
                {
                    {"coreprops.property.effect_duration", Kind::Seconds},
                    {"coreprops.property.cooldown", Kind::Seconds}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // EVIL EYE
            {
                0x9d0740cu, true, 1, 573, 1609, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.accuracy_bonus", Kind::Percent},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // RELOADER
            {
                0xad0759fu, false, 1, 1059, 1491, 116, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // INDOMITABLE
            {
                0xdb9de29u, true, 1, 1513, 1491, 115, 115,
                {
                    {"coreprops.property.burn_damage", Kind::Scalar},
                    {"coreprops.property.burn_duration", Kind::Seconds}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // SCORCHER
            {
                0xcb9dc96u, true, 1, 1845, 1491, 115, 115,
                {
                    {"coreprops.property.emp_duration", Kind::Seconds}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // DISRUPTOR
            {
                0x6f8c80b2u, true, 1, 1626, 1609, 115, 115,
                {
                    {"coreprops.property.range_bonus_m", Kind::Scalar}, {"coreprops.property.hp_bonus", Kind::Percent},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // Master-at-Arms
            {
                0x708c8245u, true, 1, 705, 1491, 116, 115,
                {
                    {"coreprops.property.range_bonus", Kind::Percent},
                    {"coreprops.property.cooldown_reduction", Kind::Seconds},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // CRYOGENITOR
            {
                0x1f5f8c4fu, true, 1, 690, 1609, 115, 115,
                {
                    {"coreprops.property.enhancement_multiplier", Kind::Scalar},
                    {"coreprops.property.enhancement_bonus", Kind::Percent},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // Enhancer
            {
                0x1e5f8abcu, true, 1, 222, 1609, 115, 115,
                {
                    {"coreprops.property.shield_hp_bonus", Kind::Scalar},
                    {"coreprops.property.damage_bonus", Kind::Percent}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // SHIELDMAIDEN
            {
                0xdea51c83u, false, 1, 1, 1609, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // COMBINED ARMS
            {
                0x5595a94fu, true, 1, 587, 1491, 116, 115,
                {
                    {"coreprops.property.bullet_damage_reduction", Kind::Percent},
                    {"coreprops.property.explosion_damage_reduction", Kind::Percent},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // Yokai
            {
                0x9db11f6fu, true, 1, 118, 1726, 115, 115,
                {
                    {"coreprops.property.hp_bonus", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // GLUTTON
            {
                0xf67cd206u, false, 1, 1, 1726, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // JOKER CORE
            {
                0xa12e490eu, true, 1, 339, 1609, 115, 115,
                {
                    {"coreprops.property.hp_activation_threshold", Kind::Scalar},
                    {"coreprops.property.explosion_damage_reduction", Kind::Percent},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // FORTIFICATION
            {
                0xa2f22ff3u, true, 1, 235, 1726, 115, 111,
                {
                    {"coreprops.property.activation_radius_m", Kind::Scalar},
                    {"coreprops.property.sprint_speed_bonus", Kind::Percent},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // IMPETUM
            {
                0x83956415u, true, 1, 456, 1609, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.movement_slow", Kind::Percent},
                    {"coreprops.property.effect_duration", Kind::Seconds},
                    {"coreprops.property.rate_of_fire_penalty", Kind::Percent},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // SNOWFLAKE
            {
                0xb69523a8u, true, 1, 1509, 1609, 115, 115,
                {
                    {"coreprops.property.berserk_damage_bonus", Kind::Percent},
                    {"coreprops.property.berserk_extra_duration", Kind::Seconds},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // IMPROVED BERSERKER
            {
                0xcb8b2e80u, true, 1, 1630, 1491, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar},
                    {"coreprops.property.ally_damage_reduction", Kind::Percent},
                    {"coreprops.property.self_damage_reduction", Kind::Percent},
                    {"coreprops.property.reload_multiplier", Kind::Scalar},
                    {"coreprops.property.reload_bonus", Kind::Percent}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // TEAM RELOADER
            {
                0xa6efd7e7u, false, 1, 941, 1491, 116, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // EMP IMMUNITY
            {
                0x1123e4feu, false, 1, 924, 1609, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // DOT IMMUNITY
            {
                0xbc77e6d5u, false, 1, 1041, 1609, 115, 115,
                {
                    {"coreprops.property.raw_v1", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // WEAPON JAMMER
            {
                0x7bb452cbu, true, 1, 1747, 1491, 96, 115,
                {
                    {"coreprops.property.armor_penetration", Kind::Scalar}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // ARMOR PIERCER
            {
                0xee305040u, true, 1, 1860, 1609, 112, 115,
                {
                    {"coreprops.property.rate_of_fire_bonus", Kind::Percent},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // HAIR TRIGGER
            {
                0x972d47c5u, true, 1, 1177, 1491, 104, 115,
                {
                    {"coreprops.property.weapon_damage_bonus", Kind::Percent},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // HIGH-POWERED
            {
                0xd60d373cu, true, 1, 1400, 1491, 111, 115,
                {
                    {"coreprops.property.cargo_damage_reduction", Kind::Percent},
                    {"coreprops.property.total_reduction_cap", Kind::Percent},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // CARGO SHIELD
            {
                0x93d2fdaeu, true, 1, 118, 1609, 102, 115,
                {
                    {"coreprops.property.shield_durability_bonus", Kind::Percent},
                    {"coreprops.property.shield_repair_bonus", Kind::Percent},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // SHIELD PATCHER
            {
                0x70bf030au, true, 0, 129, 1942, 116, 105,
                {
                    {"coreprops.property.armor_kit_hp_bonus", Kind::Percent},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // KEVLAR PLATES
            {
                0xba2e171fu, true, 1, 987, 1250, 129, 126,
                {
                    {"coreprops.property.hp_threshold", Kind::Percent},
                    {"coreprops.property.accuracy_bonus", Kind::Percent}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // UNDERDOG
            {
                0x67a1b714u, true, 1, 856, 1250, 129, 126,
                {
                    {"coreprops.property.grenade_damage_penalty", Kind::Percent},
                    {"coreprops.property.blast_radius_bonus", Kind::Percent},
                    {"coreprops.property.core_disable_duration", Kind::Seconds},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // CORE JAMMER
            {
                0xb605c912u, true, 1, 1246, 1250, 126, 126,
                {
                    {"coreprops.property.rapid_fire_accuracy_bonus", Kind::Percent},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // STEADY HAND
            {
                0xb505c77fu, true, 0, 1, 1942, 126, 101,
                {
                    {"coreprops.property.reload_duration", Kind::Seconds}, {"coreprops.property.raw_v2", Kind::Scalar},
                    {"coreprops.property.raw_v3", Kind::Scalar}, {"coreprops.property.raw_v4", Kind::Scalar},
                    {"coreprops.property.raw_v5", Kind::Scalar}, {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // FAST RELOAD
            {
                0x6e33208au, true, 1, 1118, 1250, 126, 126,
                {
                    {"coreprops.property.track_duration_parameter", Kind::Scalar},
                    {"coreprops.property.dog_hp_bonus", Kind::Percent}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // ULTIMATE HUNTER
            {
                0x6d331ef7u, true, 1, 1374, 1250, 126, 126,
                {
                    {"coreprops.property.scanning_interval_parameter", Kind::Scalar},
                    {"coreprops.property.raw_v2", Kind::Scalar}, {"coreprops.property.raw_v3", Kind::Scalar},
                    {"coreprops.property.raw_v4", Kind::Scalar}, {"coreprops.property.raw_v5", Kind::Scalar},
                    {"coreprops.property.raw_v6", Kind::Scalar}
                }
            }, // SPOTTER
        };

        const Meta *FindMeta(uint32_t id)
        {
            for (const auto &m: metadata) if (m.id == id) return &m;
            return nullptr;
        }

        constexpr uint32_t Magic = 0x43505232, Version = 2, QueueSize = 64;

        struct Channel
        {
            uint32_t magic, version, bytes, pid, read, write;
            Snapshot snapshot;
            Command commands[QueueSize];
            uint32_t icons[MaxCores][IconSize * IconSize];
        };

        SRWLOCK channelLock = SRWLOCK_INIT;
        HANDLE mapping{}, mutexHandle{};
        Channel *channel{};
        DWORD channelPid{};
        bool owner{};

        void CloseChannel()
        {
            if (channel) UnmapViewOfFile(channel);
            if (mapping) CloseHandle(mapping);
            if (mutexHandle) CloseHandle(mutexHandle);
            channel = nullptr;
            mapping = mutexHandle = nullptr;
            channelPid = 0;
            owner = false;
        }

        // AppContainer redirects Local\ objects into its private named-object directory.
        // An out-of-process reader must use that target directory, not its own Local\.
        bool ChannelPrefix(DWORD pid, bool create, wchar_t *prefix, size_t capacity)
        {
            if (wcscpy_s(prefix, capacity, L"Local\\")) return false;
            if (create || pid == GetCurrentProcessId()) return true;
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE, pid);
            if (!process) return false;
            HANDLE token{};
            bool ok = OpenProcessToken(process,TOKEN_QUERY, &token) != FALSE;
            DWORD error = ok ? ERROR_SUCCESS : GetLastError(), bytes{}, appContainer{};
            if (ok && !GetTokenInformation(token, TokenIsAppContainer, &appContainer, sizeof(appContainer), &bytes))
            {
                ok = false;
                error = GetLastError();
            }
            if (ok && appContainer)
            {
                wchar_t path[1024]{};
                ULONG length{};
                ok = GetAppContainerNamedObjectPath(token, nullptr,_countof(path), path, &length) != FALSE;
                if (ok)
                {
                    if (wcscat_s(prefix, capacity, path) || wcscat_s(prefix, capacity, L"\\"))
                    {
                        ok = false;
                        error = ERROR_INSUFFICIENT_BUFFER;
                    }
                } else error = GetLastError();
            }
            if (token) CloseHandle(token);
            CloseHandle(process);
            SetLastError(error);
            return ok;
        }

        bool OpenChannel(DWORD pid, bool create)
        {
            if (channel && channelPid == pid) return true;
            CloseChannel();
            if (!pid)
            {
                SetLastError(ERROR_INVALID_PARAMETER);
                return false;
            }
            wchar_t prefix[1100]{}, name[1200]{};
            if (!ChannelPrefix(pid, create, prefix,_countof(prefix))) return false;
            swprintf_s(name, L"%sKyrillosCorePropertiesV2_%lu_Mutex", prefix, pid);
            mutexHandle = create
                              ? CreateMutexW(nullptr,FALSE, name)
                              : OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE,FALSE, name);
            if (!mutexHandle)
            {
                const auto error = GetLastError();
                CloseChannel();
                SetLastError(error);
                return false;
            }
            swprintf_s(name, L"%sKyrillosCorePropertiesV2_%lu", prefix, pid);
            mapping = create
                          ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr,PAGE_READWRITE, 0, sizeof(Channel), name)
                          : OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE,FALSE, name);
            if (!mapping)
            {
                const auto error = GetLastError();
                CloseChannel();
                SetLastError(error);
                return false;
            }
            channel = static_cast<Channel *>(MapViewOfFile(mapping,FILE_MAP_READ | FILE_MAP_WRITE, 0, 0,
                                                           sizeof(Channel)));
            if (!channel)
            {
                const auto error = GetLastError();
                CloseChannel();
                SetLastError(error);
                return false;
            }
            channelPid = pid;
            owner = create;
            return true;
        }

        bool LockChannel()
        {
            if (!channel || !mutexHandle)
            {
                SetLastError(ERROR_INVALID_HANDLE);
                return false;
            }
            const DWORD r = WaitForSingleObject(mutexHandle, 0);
            if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) return true;
            if (r == WAIT_TIMEOUT) SetLastError(ERROR_BUSY);
            return false;
        }

        bool ValidChannel()
        {
            return channel && channel->magic == Magic && channel->version == Version &&
                   channel->bytes == sizeof(Channel) && channel->pid == channelPid &&
                   channel->read < QueueSize && channel->write < QueueSize &&
                   channel->snapshot.count <= MaxCores;
        }

        bool FreshChannel()
        {
            return ValidChannel() && channel->snapshot.status != Status::Stopped &&
                   GetTickCount64() - channel->snapshot.heartbeat < 3000;
        }

        template<class T>
        bool Read(uintptr_t a, T &v)
        {
            SIZE_T n{};
            return a && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(a), &v, sizeof(v), &n) && n ==
                   sizeof(v);
        }

        bool ReadBlock(uintptr_t a, void *v, size_t size)
        {
            SIZE_T n{};
            return a && size && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(a), v, size, &n) && n ==
                   size;
        }

        bool WriteFloat(uintptr_t a, float v)
        {
            SIZE_T n{};
            return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(a), &v, sizeof(v), &n) && n ==
                   sizeof(v);
        }

        bool Same(float a, float b)
        {
            return !memcmp(&a, &b, sizeof(float));
        }

        uint32_t Hash(const char *s)
        {
            uint32_t h = 2166136261u;
            for (; *s; ++s) h = (h ^ static_cast<unsigned char>(*s)) * 16777619u;
            return h;
        }

        // Only owned float cells may be restored. A third-party change is never overwritten.
        bool ApplyCell(uintptr_t address, float original, float desired, float &last,
                       bool requested, bool &owned, uint32_t &writes, uint32_t &conflicts)
        {
            float current{};
            if (!Read(address, current) || !FiniteValue(current))
            {
                ++conflicts;
                return false;
            }
            // Native reloads may restore the baseline; unrelated changes still conflict.
            if (owned && !Same(current, last) && !Same(current, original))
            {
                ++conflicts;
                return false;
            }
            if (!owned && requested && !Same(current, original))
            {
                ++conflicts;
                return false;
            }
            const float target = requested ? desired : original;
            if (!owned && !requested) return true;
            if (!Same(current, target))
            {
                if (!WriteFloat(address, target))
                {
                    ++conflicts;
                    return false;
                }
                ++writes;
            }
            last = target;
            owned = requested;
            return true;
        }

        // Original game packs: footer records >QIIIH. No filesystem writes or extracted assets.
        uint32_t BE32(const unsigned char *p)
        {
            return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
        }

        uint64_t BE64(const unsigned char *p)
        {
            return (uint64_t(BE32(p)) << 32) | BE32(p + 4);
        }

        uint32_t LE32(const unsigned char *p)
        {
            uint32_t v;
            memcpy(&v, p, 4);
            return v;
        }

        bool Lz4(const unsigned char *src, size_t sourceSize, ByteBuffer &out, size_t size)
        {
            if (!src || !size || !out.SetSize(size)) return false;
            size_t i = 0, written = 0;
            auto extend = [&](size_t &n)
            {
                unsigned x;
                do
                {
                    if (i >= sourceSize) return false;
                    x = src[i++];
                    n += x;
                    if (n > size) return false;
                } while (x == 255);
                return true;
            };
            while (i < sourceSize)
            {
                const unsigned token = src[i++];
                size_t n = token >> 4;
                if (n == 15 && !extend(n)) return false;
                if (n > sourceSize - i || n > size - written) return false;
                memcpy(out.data + written, src + i, n);
                written += n;
                i += n;
                if (i == sourceSize) break;
                if (sourceSize - i < 2) return false;
                const size_t distance = src[i] | (size_t(src[i + 1]) << 8);
                i += 2;
                n = (token & 15) + 4;
                if ((token & 15) == 15 && !extend(n)) return false;
                if (!distance || distance > written || n > size - written) return false;
                while (n--)
                {
                    out.data[written] = out.data[written - distance];
                    ++written;
                }
            }
            return written == size;
        }

        bool ReadAt(HANDLE file, uint64_t at, void *out, DWORD bytes)
        {
            LARGE_INTEGER pos{};
            pos.QuadPart = at;
            DWORD n{};
            return SetFilePointerEx(file, pos, nullptr,FILE_BEGIN) && ReadFile(file, out, bytes, &n, nullptr) && n ==
                   bytes;
        }

        bool ReadAtlas(const wchar_t *path, uint64_t key, ByteBuffer &out)
        {
            HANDLE f = CreateFileW(path,GENERIC_READ,FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f == INVALID_HANDLE_VALUE) return false;
            LARGE_INTEGER length{};
            unsigned char last[22]{};
            bool ok = GetFileSizeEx(f, &length) && length.QuadPart >= 38 && length.QuadPart < 0x40000000 &&
                      ReadAt(f, length.QuadPart - 22, last, 22);
            uint64_t start = ok ? uint64_t(BE32(last + 8)) + BE32(last + 16) : 0;
            ok = ok && start >= 16 && start < uint64_t(length.QuadPart) &&
                 (length.QuadPart - start) % 22 == 0 && (length.QuadPart - start) / 22 <= 4096;
            unsigned char found[22]{};
            unsigned count = 0;
            if (ok)
            {
                for (auto a = start; a < uint64_t(length.QuadPart); a += 22)
                {
                    unsigned char e[22];
                    if (!ReadAt(f, a, e, 22) || BE32(e + 8) < 16 || uint64_t(BE32(e + 8)) + BE32(e + 16) > start ||
                        BE32(e + 12) > 16 * 1024 * 1024)
                    {
                        ok = false;
                        break;
                    }
                    if (BE64(e) == key)
                    {
                        memcpy(found, e, 22);
                        ++count;
                    }
                }
            }
            ok = ok && count == 1;
            if (ok)
            {
                const auto compressed = BE32(found + 16), size = BE32(found + 12);
                ok = compressed && compressed <= 16 * 1024 * 1024;
                if (ok)
                {
                    ByteBuffer src;
                    if (!src.SetSize(compressed))
                    {
                        CloseHandle(f);
                        return false;
                    }
                    ok = ReadAt(f, BE32(found + 8), src.data, compressed);
                    const auto flags = (unsigned(found[20]) << 8) | found[21];
                    if (ok && flags == 8) ok = Lz4(src.data, src.count, out, size);
                    else if (ok && flags == 0 && compressed == size)
                    {
                        ok = out.SetSize(size);
                        if (ok) memcpy(out.data, src.data, size);
                    } else ok = false;
                }
            }
            CloseHandle(f);
            return ok;
        }

        uint32_t BC3Pixel(const unsigned char *b, unsigned pixel)
        {
            unsigned alpha[8] = {b[0], b[1]};
            if (alpha[0] > alpha[1])
                for (unsigned i = 1; i <= 6; ++i)
                    alpha[i + 1] = ((7 - i) * alpha[0] + i * alpha[1]) / 7;
            else
            {
                for (unsigned i = 1; i <= 4; ++i) alpha[i + 1] = ((5 - i) * alpha[0] + i * alpha[1]) / 5;
                alpha[6] = 0;
                alpha[7] = 255;
            }
            uint64_t abits = 0;
            for (unsigned i = 0; i < 6; ++i) abits |= uint64_t(b[2 + i]) << (8 * i);
            const unsigned a = alpha[(abits >> (3 * pixel)) & 7];
            unsigned c[4][3]{};
            for (unsigned i = 0; i < 2; ++i)
            {
                const unsigned v = b[8 + 2 * i] | (unsigned(b[9 + 2 * i]) << 8);
                c[i][0] = ((v >> 11) * 255 + 15) / 31;
                c[i][1] = (((v >> 5) & 63) * 255 + 31) / 63;
                c[i][2] = ((v & 31) * 255 + 15) / 31;
            }
            for (unsigned j = 0; j < 3; ++j)
            {
                c[2][j] = (2 * c[0][j] + c[1][j]) / 3;
                c[3][j] = (c[0][j] + 2 * c[1][j]) / 3;
            }
            const unsigned k = (LE32(b + 12) >> (2 * pixel)) & 3;
            return (a << 24) | (c[k][0] << 16) | (c[k][1] << 8) | c[k][2];
        }

        bool Crop(const ByteBuffer &pvr, const Meta &m, uint32_t *out)
        {
            if (pvr.count != 4194356 || LE32(pvr.data) != 52 || LE32(pvr.data + 4) != 2048 ||
                LE32(pvr.data + 8) != 2048 || (LE32(pvr.data + 16) & 255) != 36 ||
                LE32(pvr.data + 44) != 0x21525650 || m.x < 0 || m.y < 0 || m.w <= 0 || m.h <= 0 ||
                m.x + m.w > 2048 || m.y + m.h > 2048)
                return false;
            for (unsigned y = 0; y < IconSize; ++y)
                for (unsigned x = 0; x < IconSize; ++x)
                {
                    const unsigned sx = m.x + x * m.w / IconSize, sy = m.y + y * m.h / IconSize;
                    out[y * IconSize + x] = BC3Pixel(pvr.data + 52 + ((sy / 4) * 512 + sx / 4) * 16,
                                                     (sy % 4) * 4 + sx % 4);
                }
            return true;
        }
    } // namespace

    Property Describe(uint32_t id, uint32_t field)
    {
        const auto *m = FindMeta(id);
        return m && field < Fields
                   ? Property{L(m->props[field].label), m->props[field].kind}
                   : Property{CP("unknown"), Kind::Scalar};
    }

    void FormatDescription(const Row &row, uint32_t level, char *out, size_t size)
    {
        if (!out || !size) return;
        level = MinValue(level, MaxLevels - 1);
        size_t read = 0, written = 0;
        while (read < sizeof(row.description) && row.description[read] && written + 1 < size)
        {
            if (read + 3 < sizeof(row.description) && row.description[read] == '%' &&
                row.description[read + 1] == 'v' && row.description[read + 2] >= '1' &&
                row.description[read + 2] <= '6' && row.description[read + 3] == '%')
            {
                char number[64];
                sprintf_s(number, "%.4g", row.live[level][row.description[read + 2] - '1']);
                for (size_t i = 0; number[i] && written + 1 < size; ++i) out[written++] = number[i];
                read += 4;
            } else out[written++] = row.description[read++];
        }
        out[written] = 0;
    }

    bool IsRawProperty(uint32_t id, uint32_t field)
    {
        const auto *m = FindMeta(id);
        return !m || field >= Fields || strncmp(m->props[field].label, "coreprops.property.raw_", 23) == 0;
    }

    bool HasNumericProperties(uint32_t id)
    {
        const auto *m = FindMeta(id);
        return m && m->numeric;
    }

    void Disconnect()
    {
        AcquireSRWLockExclusive(&channelLock);
        CloseChannel();
        ReleaseSRWLockExclusive(&channelLock);
    }

    bool ReadSnapshot(Snapshot &out, uint32_t targetPid)
    {
        AcquireSRWLockExclusive(&channelLock);
        bool ok = OpenChannel(targetPid ? targetPid : GetCurrentProcessId(), false) && LockChannel();
        DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        if (ok)
        {
            if (!ValidChannel())
            {
                ok = false;
                error = ERROR_REVISION_MISMATCH;
            } else if (channel->snapshot.status == Status::Stopped)
            {
                ok = false;
                error = ERROR_OPERATION_ABORTED;
            } else if (GetTickCount64() - channel->snapshot.heartbeat >= 3000)
            {
                ok = false;
                error = ERROR_TIMEOUT;
            }
            if (ok)
            {
                out = channel->snapshot;
                for (unsigned i = 0; i < out.count; ++i)
                {
                    auto &r = out.rows[i];
                    if (!r.levels || r.levels > MaxLevels || r.enabled > 1)
                    {
                        ok = false;
                        error = ERROR_INVALID_DATA;
                        break;
                    }
                    r.key[sizeof(r.key) - 1] = r.name[sizeof(r.name) - 1] =
                                               r.description[sizeof(r.description) - 1] =
                                               r.upgrade[sizeof(r.upgrade) - 1] = 0;
                }
            }
            ReleaseMutex(mutexHandle);
        }
        ReleaseSRWLockExclusive(&channelLock);
        SetLastError(error);
        return ok;
    }

    bool Submit(const Command &c)
    {
        AcquireSRWLockExclusive(&channelLock);
        bool ok = LockChannel();
        if (ok)
        {
            const auto next = (channel->write + 1) % QueueSize;
            ok = FreshChannel() && next != channel->read && static_cast<unsigned>(c.action) <= static_cast<unsigned>(
                     Action::RestoreAll) &&
                 (c.action != Action::SetValue || (
                      c.field < Fields && c.level <= MaxLevels && FiniteValue(c.value) && AbsValue(c.value) <=
                      1000000));
            if (ok)
            {
                channel->commands[channel->write] = c;
                channel->write = next;
            }
            ReleaseMutex(mutexHandle);
        }
        ReleaseSRWLockExclusive(&channelLock);
        return ok;
    }

    bool CopyIcon(uint32_t id, uint32_t *bgra, size_t pixels)
    {
        if (!bgra || pixels < IconSize * IconSize) return false;
        AcquireSRWLockExclusive(&channelLock);
        bool ok = LockChannel(), found = false;
        if (ok)
        {
            if (FreshChannel() && channel->snapshot.imageRevision)
                for (unsigned i = 0; i < channel->snapshot.count; ++i)
                    if (channel->snapshot.rows[i].id == id)
                    {
                        memcpy(bgra, channel->icons[i], IconSize * IconSize * 4);
                        found = true;
                        break;
                    }
            ReleaseMutex(mutexHandle);
        }
        ReleaseSRWLockExclusive(&channelLock);
        return found;
    }

#ifdef DLL_EXPORTS
    namespace
    {
        SRWLOCK engineLock = SRWLOCK_INIT;
        Snapshot state{}, candidate{};

        // User choices outlive native vector allocations and temporary missing rows.
        struct SavedCoreSettings
        {
            uint32_t id{}, enabled{}, changed[MaxLevels]{};
            char key[80]{};
            float desired[MaxLevels][Fields]{};
        };

        SavedCoreSettings savedSettings[MaxCores]{};
        unsigned savedCount{};

        SavedCoreSettings *FindSettings(const Row &row, bool create)
        {
            for (unsigned i = 0; i < savedCount; ++i)
                if (savedSettings[i].id == row.id && !strcmp(savedSettings[i].key, row.key))
                    return &savedSettings[i];
            if (!create || savedCount >= MaxCores) return nullptr;
            auto &saved = savedSettings[savedCount++];
            saved = {};
            saved.id = row.id;
            strcpy_s(saved.key, row.key);
            return &saved;
        }

        void SaveSettings(const Row &row)
        {
            if (auto *saved = FindSettings(row, true))
            {
                saved->enabled = row.enabled;
                memcpy(saved->changed, row.changed, sizeof(saved->changed));
                memcpy(saved->desired, row.desired, sizeof(saved->desired));
            }
        }
        uintptr_t armoryGlobal{}, localeGlobal{}, boundArmory{}, boundCores{}, boundParams{};
        uintptr_t cells[MaxCores]{}, candidateCells[MaxCores]{};
        bool ownedCells[MaxCores][MaxLevels][Fields]{}, candidateOwnedCells[MaxCores][MaxLevels][Fields]{};
        float lastCells[MaxCores][MaxLevels][Fields]{}, candidateLastCells[MaxCores][MaxLevels][Fields]{};
        bool stopped{}, bindingsChanged{};
        unsigned boundLevelCount{};
        ULONGLONG lastUpdate{}, lastResolve{};
        uint32_t iconPixels[MaxCores][IconSize * IconSize]{};
        bool iconsLoaded{};
        ID3D11Device *graphics{};
        ID3D11ShaderResourceView *textures[MaxCores]{};
        unsigned textureRevision{};

        void ReleaseTextures()
        {
            for (auto &t: textures)
                if (t)
                {
                    t->Release();
                    t = nullptr;
                }
            textureRevision = 0;
        }

        bool String32(uintptr_t a, char *dest, size_t cap)
        {
            uint64_t len{}, capacity{};
            uintptr_t p{};
            if (!cap || !Read(a + 16, len) || !Read(a + 24, capacity) || len >= cap || len > 2048 || capacity < len)
                return false;
            if (capacity < 16) p = a;
            else if (!Read(a, p)) return false;
            if (len && !ReadBlock(p, dest, static_cast<size_t>(len))) return false;
            dest[len] = 0;
            return true;
        }

        bool Localized(uint32_t id, char *dest, size_t size)
        {
            uintptr_t obj{}, root{}, base{}, begin{}, end{};
            uint32_t offset{};
            if (!Read(localeGlobal, obj) || !Read(obj, root) || !Read(root, base) || !Read(root + 16, begin) ||
                !Read(root + 24, end) || end < begin || (end - begin) % 16 || id >= (end - begin) / 16 ||
                !Read(begin + 16ull * id, offset))
                return false;
            for (size_t i = 0; i + 1 < size; ++i)
            {
                if (!Read(base + offset + i, dest[i])) return false;
                if (!dest[i]) return true;
            }
            dest[size - 1] = 0;
            return true; // Bound UI descriptions even if a translation grows.
        }

        bool Resolve()
        {
            if (armoryGlobal && localeGlobal) return true;
            const BYTE a[] = {0x48, 0x8B, 0x05, 0, 0, 0, 0, 0x48, 0x8B, 0xD9, 0x48, 0x63, 0xFA, 0x48, 0xC1, 0xE7, 0x07};
            const BYTE l[] = {
                0x48, 0x63, 0xC2, 0x48, 0x8D, 0x14, 0x80, 0x48, 0xC1, 0xE2, 0x04,
                0x48, 0x03, 0x91, 0x68, 0x03, 0, 0, 0x48, 0x8B, 0x0D, 0, 0, 0, 0, 0x8B, 0x52, 0x20
            };
            const auto pa = Memory::FindUniquePattern(GAME_MODULE, a, "***????**********");
            const auto pl = Memory::FindUniquePattern(GAME_MODULE, l, "*********************????***");
            int32_t ra{}, rl{};
            if (!pa || !pl || !Read(pa + 3, ra) || !Read(pl + 21, rl)) return false;
            armoryGlobal = pa + 7 + ra;
            localeGlobal = pl + 25 + rl;
            return true;
        }

        bool Vectors(uintptr_t &arm, uintptr_t &cores, uintptr_t &params, unsigned &count, unsigned &levels)
        {
            uintptr_t ce{}, pe{}, cc{}, pc{};
            if (!Read(armoryGlobal, arm) || !Read(arm + 0x368, cores) || !Read(arm + 0x370, ce) ||
                !Read(arm + 0x378, cc) || !Read(arm + 0x380, params) || !Read(arm + 0x388, pe) || !Read(arm + 0x390, pc)
                ||
                !cores || !params || ce < cores || cc < ce || pe < params || pc < pe ||
                (ce - cores) % 80 || (pe - params) % 24 || (cc - cores) > 4096 * 80 ||
                (pc - params) > 4096 * 24)
                return false;
            count = static_cast<unsigned>((ce - cores) / 80);
            levels = static_cast<unsigned>((pe - params) / 24);
            return count && count <= MaxCores && levels && levels <= MaxCores * MaxLevels;
        }

        bool Capture(uintptr_t arm, uintptr_t cores, uintptr_t params, unsigned count, unsigned levelCount)
        {
            candidate = {};
            memset(candidateOwnedCells, 0, sizeof(candidateOwnedCells));
            memset(candidateLastCells, 0, sizeof(candidateLastCells));
            candidate.count = count;
            uintptr_t ids{}, idEnd{};
            if (!Read(arm + 0x350, ids) || !Read(arm + 0x358, idEnd) || idEnd < ids || (idEnd - ids) != 4ull * count)
                return false;
            for (unsigned i = 0; i < count; ++i)
            {
                auto &r = candidate.rows[i];
                const auto a = cores + 80ull * i;
                uint32_t ni{}, di{}, ui{};
                uint64_t first{};
                unsigned char single{};
                if (!String32(a, r.key, sizeof(r.key)) || !Read(ids + 4ull * i, r.id) || Hash(r.key) != r.id ||
                    !Read(a + 0x20, ni) || !Read(a + 0x24, di) || !Read(a + 0x28, ui) || !Read(a + 0x2c, r.type) ||
                    !Read(a + 0x38, single) || single > 1 || !Read(a + 0x40, first))
                    return false;
                r.levels = single ? 1 : 5;
                if (first > levelCount || r.levels > levelCount - first) return false;
                candidateCells[i] = params + first * 24;
                if (!Localized(ni, r.name, sizeof(r.name))) strcpy_s(r.name, r.key);
                Localized(di, r.description, sizeof(r.description));
                Localized(ui, r.upgrade, sizeof(r.upgrade));
                for (unsigned n = 0; n < r.levels; ++n)
                {
                    if (!ReadBlock(params + (first + n) * 24, r.original[n], 24)) return false;
                    for (float v: r.original[n]) if (!FiniteValue(v)) return false;
                    memcpy(r.desired[n], r.original[n], 24);
                    memcpy(r.live[n], r.original[n], 24);
                }
            }
            for (unsigned i = 0; i < candidate.count; ++i)
            {
                auto &row = candidate.rows[i];
                // A metadata-only rebuild can still reference cells we already own.
                // Do not mistake our own writes for the native restore baseline.
                for (unsigned old = 0; old < state.count; ++old)
                {
                    const auto &previous = state.rows[old];
                    if (previous.id != row.id || strcmp(previous.key, row.key) ||
                        candidateCells[i] != cells[old])
                        continue;
                    for (unsigned level = 0; level < MinValue(row.levels, previous.levels); ++level)
                        for (unsigned field = 0; field < Fields; ++field)
                            if (ownedCells[old][level][field] &&
                                Same(row.original[level][field], lastCells[old][level][field]))
                            {
                                row.original[level][field] = previous.original[level][field];
                                candidateOwnedCells[i][level][field] = true;
                                candidateLastCells[i][level][field] = lastCells[old][level][field];
                            }
                    break;
                }
                if (const auto *saved = FindSettings(row, false))
                {
                    row.enabled = saved->enabled;
                    for (unsigned level = 0; level < row.levels; ++level)
                    {
                        row.changed[level] = saved->changed[level] & ((1u << Fields) - 1);
                        for (unsigned field = 0; field < Fields; ++field)
                            row.desired[level][field] = (row.changed[level] & (1u << field))
                                ? saved->desired[level][field] : row.original[level][field];
                    }
                }
            }
            // Publish the complete new generation at once; never retain addresses into a discarded vector.
            const auto generation = state.generation + 1;
            const auto session = state.session;
            state = candidate;
            state.generation = generation;
            state.session = session;
            memcpy(ownedCells, candidateOwnedCells, sizeof(ownedCells));
            memcpy(lastCells, candidateLastCells, sizeof(lastCells));
            memcpy(cells, candidateCells, sizeof(cells));
            boundArmory = arm;
            boundCores = cores;
            boundParams = params;
            boundLevelCount = levelCount;
            bindingsChanged = false;
            iconsLoaded = false;
            ReleaseTextures();
            return true;
        }

        void LoadIcons()
        {
            wchar_t path[32768];
            const auto n = GetModuleFileNameW(GetModuleHandleA(GAME_MODULE), path, 32768);
            if (!n || n >= 32768)
            {
                state.error = GetLastError();
                return;
            }
            wchar_t *slash = wcsrchr(path, L'\\'), *forward = wcsrchr(path, L'/');
            if (forward && (!slash || forward > slash)) slash = forward;
            if (!slash) return;
            slash[1] = 0;
            if (wcscat_s(path,_countof(path), L"Application\\ui_HD_pvx.gla2")) return;
            constexpr uint64_t keys[] = {0xd3b0e6501818b2abull, 0x06504d9961dae912ull};
            memset(iconPixels, 0, sizeof(iconPixels));
            bool ok = true;
            for (unsigned a = 0; a < 2; ++a)
            {
                ByteBuffer atlas;
                if (!ReadAtlas(path, keys[a], atlas))
                {
                    ok = false;
                    continue;
                }
                for (unsigned i = 0; i < state.count; ++i)
                {
                    const auto *m = FindMeta(state.rows[i].id);
                    if (m && m->atlas == int(a) && !Crop(atlas, *m, iconPixels[i])) ok = false;
                }
            }
            iconsLoaded = true;
            state.imageRevision = ok ? state.generation : 0;
            if (!ok) state.error = ERROR_RESOURCE_DATA_NOT_FOUND;
        }

        void Consume(const Command &c)
        {
            if (c.action == Action::RestoreAll)
            {
                for (unsigned i = 0; i < state.count; ++i)
                {
                    state.rows[i].enabled = 0;
                    memset(state.rows[i].changed, 0, sizeof(state.rows[i].changed));
                }
                memset(savedSettings, 0, sizeof(savedSettings));
                savedCount = 0;
                return;
            }
            for (unsigned i = 0; i < state.count; ++i)
            {
                auto &r = state.rows[i];
                if (r.id != c.id) continue;
                if (c.action == Action::RestoreCore)
                {
                    r.enabled = 0;
                    memset(r.changed, 0, sizeof(r.changed));
                }
                else if (c.action == Action::SetEnabled) r.enabled = c.value != 0;
                else if (c.action == Action::SetValue && c.field < Fields && c.level <= MaxLevels &&
                         FiniteValue(c.value) && AbsValue(c.value) <= 1000000)
                {
                    if (c.level != MaxLevels && c.level >= r.levels) return;
                    for (unsigned n = 0; n < r.levels; ++n)
                        if (c.level == MaxLevels || c.level == n)
                        {
                            r.desired[n][c.field] = c.value;
                            r.changed[n] |= 1u << c.field;
                        }
                    r.enabled = 1;
                }
                else return;
                SaveSettings(r);
                return;
            }
        }

        bool Apply(bool restore)
        {
            bool ok = true;
            state.conflicts = 0;
            uintptr_t arm{}, cores{}, params{};
            unsigned count{}, levels{};
            if (!Vectors(arm, cores, params, count, levels)) return false;
            if (arm != boundArmory || cores != boundCores || params != boundParams ||
                count != state.count || levels != boundLevelCount)
            {
                // No writes through stale pointers. Next update rebuilds from the native generation.
                bindingsChanged = true;
                return false;
            }
            uintptr_t ids{}, idEnd{};
            if (!Read(arm + 0x350, ids) || !Read(arm + 0x358, idEnd) ||
                idEnd < ids || idEnd - ids != 4ull * count)
            {
                bindingsChanged = true;
                return false;
            }
            for (unsigned i = 0; i < state.count; ++i)
            {
                auto &r = state.rows[i];
                uint64_t first{};
                uint32_t id{}, type{};
                if (!Read(ids + 4ull * i, id) || id != r.id ||
                    !Read(cores + 80ull * i + 0x40, first) || !Read(cores + 80ull * i + 0x2c, type) ||
                    type != r.type || first > levels || r.levels > levels - first || params + first * 24 != cells[i])
                {
                    bindingsChanged = true;
                    ok = false;
                    continue;
                }
                for (unsigned n = 0; n < r.levels; ++n)
                    for (unsigned f = 0; f < Fields; ++f)
                    {
                        const auto a = cells[i] + 24 * n + 4 * f;
                        const bool requested = !restore && r.enabled && (r.changed[n] & (1u << f));
                        if (!ApplyCell(a, r.original[n][f], r.desired[n][f], lastCells[i][n][f], requested,
                                       ownedCells[i][n][f], state.writes, state.conflicts))
                            ok = false;
                        Read(a, r.live[n][f]);
                    }
            }
            return ok;
        }

        void Publish(bool create)
        {
            AcquireSRWLockExclusive(&channelLock);
            if (OpenChannel(GetCurrentProcessId(), create) && LockChannel())
            {
                if (create && (!ValidChannel() || channel->snapshot.session != state.session))
                {
                    memset(channel, 0, sizeof(Channel));
                    channel->magic = Magic;
                    channel->version = Version;
                    channel->bytes = sizeof(Channel);
                    channel->pid = GetCurrentProcessId();
                }
                if (ValidChannel())
                {
                    // The producer cannot supply native addresses or a baseline through this queue.
                    unsigned n = 0;
                    while (channel->read != channel->write && n++ < QueueSize)
                    {
                        Consume(channel->commands[channel->read]);
                        channel->read = (channel->read + 1) % QueueSize;
                    }
                    state.heartbeat = GetTickCount64();
                    channel->snapshot = state;
                    if (state.imageRevision) memcpy(channel->icons, iconPixels, sizeof(iconPixels));
                }
                ReleaseMutex(mutexHandle);
            }
            ReleaseSRWLockExclusive(&channelLock);
        }
    } // namespace

    void Update()
    {
        AcquireSRWLockExclusive(&engineLock);
        const auto now = GetTickCount64();
        if (!stopped && now - lastUpdate >= 100)
        {
            lastUpdate = now;
            if (!state.session)
            {
                FILETIME created{}, e{}, k{}, u{};
                GetProcessTimes(GetCurrentProcess(), &created, &e, &k, &u);
                state.session = (uint64_t(created.dwHighDateTime) << 32) | created.dwLowDateTime;
                state.session ^= now;
            }
            if (!armoryGlobal && now - lastResolve >= 5000)
            {
                lastResolve = now;
                if (!Resolve()) state.status = Status::SignatureMissing;
            }
            if (armoryGlobal)
            {
                uintptr_t arm{}, cores{}, params{};
                unsigned count{}, levels{};
                if (!Vectors(arm, cores, params, count, levels)) state.status = Status::Waiting;
                else
                {
                    const bool newGeneration = bindingsChanged || arm != boundArmory || cores != boundCores ||
                                               params != boundParams || count != state.count || levels != boundLevelCount;
                    if (newGeneration && !Capture(arm, cores, params, count, levels))
                        state.status = Status::InvalidData;
                    else
                    {
                        if (!iconsLoaded) LoadIcons();
                        state.status = Apply(false) ? Status::Ready : Status::Conflict;
                    }
                }
            }
            Publish(true);
        }
        ReleaseSRWLockExclusive(&engineLock);
    }

    bool TryShutdown()
    {
        AcquireSRWLockExclusive(&engineLock);
        bool hasOwned = false;
        for (auto &core: ownedCells) for (auto &level: core) for (bool b: level) hasOwned |= b;
        const bool ok = !hasOwned || Apply(true);
        if (ok)
        {
            stopped = true;
            state.status = Status::Stopped;
            state.heartbeat = GetTickCount64();
            ReleaseTextures();
            if (graphics)
            {
                graphics->Release();
                graphics = nullptr;
            }
            Publish(false);
            Disconnect();
        }
        ReleaseSRWLockExclusive(&engineLock);
        return ok;
    }

    void OnGraphics(ID3D11Device *device)
    {
        if (graphics == device) return;
        ReleaseTextures();
        if (graphics) graphics->Release();
        graphics = device;
        if (graphics) graphics->AddRef();
    }

    namespace
    {
        Snapshot uiState{};
        int page[3]{}, tier[MaxCores]{};
        bool allTiers[MaxCores]{}, advanced{};
        char search[128]{};

        void TextureUpdate()
        {
            if (!graphics || textureRevision == uiState.imageRevision) return;
            ReleaseTextures();
            if (!uiState.imageRevision) return;
            uint32_t pixels[IconSize * IconSize];
            for (unsigned i = 0; i < uiState.count; ++i)
                if (CopyIcon(uiState.rows[i].id, pixels, IconSize * IconSize))
                {
                    D3D11_TEXTURE2D_DESC d{};
                    d.Width = d.Height = IconSize;
                    d.MipLevels = d.ArraySize = 1;
                    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    d.SampleDesc.Count = 1;
                    d.Usage = D3D11_USAGE_IMMUTABLE;
                    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    D3D11_SUBRESOURCE_DATA data{pixels, IconSize * 4, 0};
                    ID3D11Texture2D *t{};
                    if (SUCCEEDED(graphics->CreateTexture2D(&d,&data,&t)))
                    {
                        graphics->CreateShaderResourceView(t, nullptr, &textures[i]);
                        t->Release();
                    }
                }
            textureRevision = uiState.imageRevision;
        }

        bool ContainsCoreText(const char *text, const char *needle)
        {
            const size_t length = strlen(needle);
            if (!length) return true;
            for (; *text; ++text) if (!_strnicmp(text, needle, length)) return true;
            return false;
        }

        bool Matches(const Row &r)
        {
            return ContainsCoreText(r.name, search) || ContainsCoreText(r.key, search);
        }

        void Card(unsigned i)
        {
            const auto &r = uiState.rows[i];
            ImGui::PushID(static_cast<int>(r.id));
            ImGui::TextWrapped("%s", r.name);
            if (textures[i]) ImGui::Image((ImTextureID) (intptr_t) textures[i], ImVec2(64, 64));
            else ImGui::TextDisabled(CP("icon_missing"));
            char description[1600];
            FormatDescription(r, ClampValue(tier[i], 0, int(r.levels) - 1), description, sizeof(description));
            ImGui::TextWrapped("%s", description);
            bool enabled = r.enabled != 0;
            if (ImGui::Checkbox(CP("enabled"), &enabled)) Submit({Action::SetEnabled, r.id, 0, 0, enabled ? 1.f : 0.f});
            ImGui::SameLine();
            if (ImGui::SmallButton(CP("restore"))) Submit({Action::RestoreCore, r.id});
            if (!HasNumericProperties(r.id)) ImGui::TextWrapped(CP("presence_only"));
            ImGui::Checkbox(CP("all_tiers"), &allTiers[i]);
            tier[i] = ClampValue(tier[i], 0, int(r.levels) - 1);
            if (r.levels > 1)
            {
                int displayed = tier[i] + 1;
                ImGui::SliderInt(CP("tier"), &displayed, 1, int(r.levels));
                tier[i] = displayed - 1;
            }
            const auto n = static_cast<unsigned>(tier[i]);
            for (unsigned f = 0; f < Fields; ++f)
            {
                const auto p = Describe(r.id, f);
                const bool raw = IsRawProperty(r.id, f);
                if (raw && !advanced) continue;
                ImGui::PushID(f);
                float value = (r.changed[n] & (1u << f)) ? r.desired[n][f] : r.live[n][f];
                bool changed = false;
                ImGui::TextUnformatted(p.label);
                if (raw) ImGui::TextDisabled(CP("raw_hint"));
                ImGui::SetNextItemWidth(-1);
                if (p.kind == Kind::Percent) changed = ImGui::SliderFloat("##slider", &value, 0, 100, "%.3f %%");
                else if (p.kind == Kind::Count)
                {
                    int integer = static_cast<int>(ClampValue(value, -1000000.f, 1000000.f));
                    changed = ImGui::InputInt("##count", &integer);
                    value = static_cast<float>(integer);
                } else
                    changed = ImGui::InputFloat("##value", &value, p.kind == Kind::Seconds ? .25f : 1.f, 10.f,
                                                "%.4f");
                if (p.kind == Kind::Percent) changed |= ImGui::InputFloat(CP("exact"), &value, .1f, 1.f, "%.4f");
                if (changed) Submit({Action::SetValue, r.id, f, allTiers[i] ? MaxLevels : n, value});
                ImGui::TextDisabled(CP("values"), r.original[n][f], r.live[n][f]);
                ImGui::PopID();
            }
            ImGui::PopID();
        }
    }

    void RenderInternal()
    {
        if (!ImGui::CollapsingHeader(CP("title"))) return;
        const bool fresh = ReadSnapshot(uiState);
        const DWORD readError = GetLastError();
        if (!fresh && !(readError == ERROR_BUSY && uiState.session && GetTickCount64() - uiState.heartbeat < 3000))
        {
            ImGui::TextWrapped(CP("connection"), GetCurrentProcessId(), readError);
            return;
        }
        if (!uiState.count)
        {
            ImGui::TextWrapped("%s",CP("waiting"));
            return;
        }
        TextureUpdate();
        ImGui::Text(CP("summary"), uiState.count, uiState.generation, uiState.writes, uiState.conflicts);
        ImGui::TextWrapped(CP("note"));
        ImGui::InputText(CP("search"), search, sizeof(search));
        ImGui::Checkbox(CP("advanced"), &advanced);
        if (ImGui::Button(CP("restore_all"))) Submit({Action::RestoreAll});
        constexpr uint32_t types[] = {0x0D558691u, 0x761A8C53u, 0xBFC6B95Fu};
        const char *names[] = {CP("type.offensive"),CP("type.defensive"),CP("type.utility")};
        constexpr int perPage = 6;
        for (unsigned g = 0; g < 3; ++g)
        {
            ImGui::PushID(g);
            if (ImGui::CollapsingHeader(names[g]))
            {
                unsigned indices[MaxCores], n = 0;
                for (unsigned i = 0; i < uiState.count; ++i)
                    if (
                        uiState.rows[i].type == types[g] && Matches(uiState.rows[i]))
                        indices[n++] = i;
                const int pages = MaxValue(1, (int(n) + perPage - 1) / perPage);
                page[g] = ClampValue(page[g], 0, pages - 1);
                if (ImGui::SmallButton(CP("previous")) && page[g] > 0) --page[g];
                ImGui::SameLine();
                ImGui::Text(CP("page"), page[g] + 1, pages, n);
                ImGui::SameLine();
                if (ImGui::SmallButton(CP("next")) && page[g] + 1 < pages) ++page[g];
                const int columns = ClampValue(int(ImGui::GetContentRegionAvail().x / 280.f), 1, 3);
                // Theme::CardFlow uses an AutoResizeY child. In that parent ImGui
                // defaults tables to SizingFixedFit: a fill-width child has no intrinsic
                // width, so both the column and CoreCard collapse to four pixels.
                // Resolve width from the parent first; never auto-fit these columns.
                const float tableWidth = MaxValue(1.f, ImGui::GetContentRegionAvail().x);
                if (ImGui::BeginTable("Cards", columns,
                                      ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoSavedSettings,
                                      ImVec2(tableWidth, 0)))
                {
                    for (unsigned k = page[g] * perPage; k < n && k < unsigned((page[g] + 1) * perPage); ++k)
                    {
                        ImGui::TableNextColumn();
                        ImGui::PushID(indices[k]);
                        ImGui::BeginChild("CoreCard", ImVec2(0, advanced ? 850.f : 650.f), true);
                        Card(indices[k]);
                        ImGui::EndChild();
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::PopID();
        }
        if (ImGui::CollapsingHeader(CP("joker")))
        {
            for (unsigned i = 0; i < uiState.count; ++i) if (uiState.rows[i].type == 0xC98C2DDCu) Card(i);
        }
    }
#endif // DLL_EXPORTS
} // namespace CorePropertiesModifier
