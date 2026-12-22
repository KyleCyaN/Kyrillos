#pragma once
#include <Windows.h>

// Fixed-width, pointer-free configuration shared by the DLL and the Injector.
// No standard-library dependency. Every struct is made only of `int`, so a
// Slot can also be viewed as kSlotInts consecutive ints (config file format).
namespace ChamsConfig
{
    enum MaterialType : int
    {
        MaterialTextured = 0, // Native texture/lighting multiplied by the colour (visible passes only).
        MaterialFlat = 1, // Unlit solid colour.
        MaterialShaded = 2, // Facet-lit solid colour with rim light.
        MaterialMetallic = 3, // Specular highlight + fake environment reflection.
        MaterialGlow = 4, // Fresnel edge glow; additive when used as an overlay.
        MaterialAnimated = 5, // Shaded + animated scan band / pulse / electric flicker.
        MaterialTypeCount = 6
    };

    enum AnimationMode : int
    {
        AnimationScan = 0,
        AnimationPulse = 1,
        AnimationElectric = 2,
        AnimationModeCount = 3
    };

    enum SlotId : int
    {
        SlotEnemyVisible = 0,
        SlotEnemyOccluded = 1,
        SlotAllyVisible = 2,
        SlotAllyOccluded = 3,
        SlotLocalBody = 4, // Third-person proxy body (skinned meshes).
        SlotLocalArms = 5, // First-person arms (skinned meshes under the local actor).
        SlotLocalWeapon = 6, // First/third-person held weapon (rigid meshes).
        SlotRagdoll = 7,
        SlotDroppedWeapon = 8,
        SlotProjectile = 9,
        SlotBacktrack = 10,
        SlotOnShot = 11,
        SlotCount = 12
    };

    struct Material
    {
        int enabled;
        int type; // MaterialType
        int color[4]; // RGBA 0..255. Textured: A = tint strength. Others: A = opacity.
        int color2[4]; // Secondary RGB (A kept 255): rim, pearlescent edge, glow, reflection, animation band.
        int wireframe;
        int pearlescent; // 0..100
        int rimStrength; // 0..200 percent
        int rimPower; // 5..80 tenths (0.5..8.0)
        int metallic; // 0..100
        int gloss; // 1..100
        int animMode; // AnimationMode
        int animSpeed; // 10..400 percent
    };

    struct Slot
    {
        int enabled;
        int ignoreZ; // Also draw through walls. Ignored by the four Enemy/Ally slots.
        Material base;
        Material overlay;
    };

    constexpr int kSlotInts = 38; // sizeof(Slot) / sizeof(int)

    struct Settings
    {
        Slot slots[SlotCount];
        int doubleSided;
        int preserveOriginal;
        int colorMode; // 0=custom, 1=health, 2=rainbow; replaces base RGB of the four Enemy/Ally slots.
        int rainbowSpeed; // 10..400 percent; 100 = one revolution per 6 seconds.
        int pulse;
        int pulseSpeed; // 10..400 percent; 100 = one cycle per 2 seconds.
        int pulseMinimum; // 0..100 percent of configured alpha.
        int maxDistance; // 0=unlimited; otherwise world units 1..5000 (players only).
        int ragdollFadeMs; // 0..5000; 0 = no fade.
        int backtrackMs; // 50..1000; unused: the window is each player's network interpolation delay. Kept for ABI.
        int backtrackTrail; // 0 = one ghost at the oldest pose of the window, 1 = trail of ghosts.
        int backtrackStepMs; // 16..200
        int onShotMs; // 100..3000
        int ghostThickness; // 20..300 percent
        int reserved[2];
    };

    static_assert(sizeof(int) == 4 && sizeof(Material) == 72 && sizeof(Slot) == 152 &&
                  sizeof(Slot) == kSlotInts * sizeof(int) && sizeof(Settings) == 1888,
                  "Chams shared ABI changed");

    // Stable config-key stems, indexed by SlotId.
    inline const char *SlotKey(int slot)
    {
        static const char *const keys[SlotCount] = {
            "enemy_visible", "enemy_occluded", "ally_visible", "ally_occluded",
            "local_body", "local_arms", "local_weapon", "ragdoll",
            "dropped_weapon", "projectile", "backtrack", "onshot"
        };
        return slot >= 0 && slot < SlotCount ? keys[slot] : "";
    }

    constexpr int Clamp(int v, int lo, int hi)
    {
        return v < lo ? lo : (v > hi ? hi : v);
    }

    constexpr Material MakeMaterial(int enabled, int type, int r, int g, int b, int a,
                                    int r2, int g2, int b2)
    {
        Material m = {};
        m.enabled = enabled;
        m.type = type;
        m.color[0] = r;
        m.color[1] = g;
        m.color[2] = b;
        m.color[3] = a;
        m.color2[0] = r2;
        m.color2[1] = g2;
        m.color2[2] = b2;
        m.color2[3] = 255;
        m.wireframe = 0;
        m.pearlescent = 0;
        m.rimStrength = 80;
        m.rimPower = 30;
        m.metallic = 60;
        m.gloss = 40;
        m.animMode = AnimationScan;
        m.animSpeed = 100;
        return m;
    }

    constexpr Slot MakeSlot(int enabled, int ignoreZ, const Material &base, const Material &overlay)
    {
        Slot s = {};
        s.enabled = enabled;
        s.ignoreZ = ignoreZ;
        s.base = base;
        s.overlay = overlay;
        return s;
    }

    constexpr Settings Defaults()
    {
        Settings s = {};
        s.slots[SlotEnemyVisible] = MakeSlot(
            1, 0, MakeMaterial(1, MaterialTextured, 80, 235, 120, 255, 255, 255, 255),
            MakeMaterial(0, MaterialGlow, 255, 255, 255, 160, 120, 255, 160));
        s.slots[SlotEnemyOccluded] = MakeSlot(
            1, 0, MakeMaterial(1, MaterialShaded, 235, 65, 75, 200, 255, 200, 200),
            MakeMaterial(0, MaterialGlow, 255, 255, 255, 160, 255, 120, 120));
        s.slots[SlotAllyVisible] = MakeSlot(
            0, 0, MakeMaterial(1, MaterialTextured, 90, 175, 255, 255, 255, 255, 255),
            MakeMaterial(0, MaterialGlow, 255, 255, 255, 160, 120, 180, 255));
        s.slots[SlotAllyOccluded] = MakeSlot(
            0, 0, MakeMaterial(1, MaterialShaded, 210, 150, 255, 180, 230, 210, 255),
            MakeMaterial(0, MaterialGlow, 255, 255, 255, 160, 200, 160, 255));
        s.slots[SlotLocalBody] = MakeSlot(
            0, 0, MakeMaterial(1, MaterialShaded, 140, 200, 255, 120, 255, 255, 255),
            MakeMaterial(0, MaterialFlat, 255, 255, 255, 200, 255, 255, 255));
        s.slots[SlotLocalBody].overlay.wireframe = 1;
        s.slots[SlotLocalArms] = MakeSlot(
            0, 0, MakeMaterial(1, MaterialMetallic, 200, 210, 230, 255, 120, 180, 255),
            MakeMaterial(0, MaterialAnimated, 255, 255, 255, 255, 80, 200, 255));
        s.slots[SlotLocalWeapon] = MakeSlot(
            0, 0, MakeMaterial(1, MaterialMetallic, 230, 190, 90, 255, 255, 230, 150),
            MakeMaterial(0, MaterialAnimated, 255, 255, 255, 255, 255, 220, 120));
        s.slots[SlotRagdoll] = MakeSlot(
            0, 0, MakeMaterial(1, MaterialShaded, 170, 170, 170, 160, 255, 255, 255),
            MakeMaterial(0, MaterialGlow, 255, 255, 255, 160, 255, 255, 255));
        s.slots[SlotDroppedWeapon] = MakeSlot(
            0, 0, MakeMaterial(1, MaterialGlow, 255, 210, 60, 230, 255, 230, 120),
            MakeMaterial(0, MaterialFlat, 255, 255, 255, 200, 255, 255, 255));
        s.slots[SlotProjectile] = MakeSlot(
            0, 1, MakeMaterial(1, MaterialFlat, 255, 80, 40, 230, 255, 200, 80),
            MakeMaterial(0, MaterialGlow, 255, 255, 255, 200, 255, 160, 60));
        s.slots[SlotBacktrack] = MakeSlot(
            0, 1, MakeMaterial(1, MaterialShaded, 120, 170, 255, 110, 200, 220, 255),
            MakeMaterial(0, MaterialGlow, 255, 255, 255, 160, 200, 220, 255));
        s.slots[SlotOnShot] = MakeSlot(
            0, 1, MakeMaterial(1, MaterialFlat, 255, 40, 40, 150, 255, 140, 140),
            MakeMaterial(0, MaterialGlow, 255, 255, 255, 160, 255, 80, 80));
        s.doubleSided = 0;
        s.preserveOriginal = 0;
        s.colorMode = 0;
        s.rainbowSpeed = 100;
        s.pulse = 0;
        s.pulseSpeed = 100;
        s.pulseMinimum = 25;
        s.maxDistance = 0;
        s.ragdollFadeMs = 1500;
        s.backtrackMs = 200;
        s.backtrackTrail = 0;
        s.backtrackStepMs = 50;
        s.onShotMs = 1000;
        s.ghostThickness = 100;
        s.reserved[0] = 0;
        s.reserved[1] = 0;
        return s;
    }

    inline void NormalizeMaterial(Material &m)
    {
        m.enabled = m.enabled != 0;
        m.type = Clamp(m.type, 0, MaterialTypeCount - 1);
        for (unsigned i = 0; i < 4; ++i)
        {
            m.color[i] = Clamp(m.color[i], 0, 255);
            m.color2[i] = Clamp(m.color2[i], 0, 255);
        }
        m.wireframe = m.wireframe != 0;
        m.pearlescent = Clamp(m.pearlescent, 0, 100);
        m.rimStrength = Clamp(m.rimStrength, 0, 200);
        m.rimPower = Clamp(m.rimPower, 5, 80);
        m.metallic = Clamp(m.metallic, 0, 100);
        m.gloss = Clamp(m.gloss, 1, 100);
        m.animMode = Clamp(m.animMode, 0, AnimationModeCount - 1);
        m.animSpeed = Clamp(m.animSpeed, 10, 400);
    }

    inline Settings Normalize(Settings s)
    {
        for (unsigned i = 0; i < SlotCount; ++i)
        {
            Slot &slot = s.slots[i];
            slot.enabled = slot.enabled != 0;
            slot.ignoreZ = slot.ignoreZ != 0;
            NormalizeMaterial(slot.base);
            NormalizeMaterial(slot.overlay);
        }
        s.doubleSided = s.doubleSided != 0;
        s.preserveOriginal = s.preserveOriginal != 0;
        s.colorMode = Clamp(s.colorMode, 0, 2);
        s.rainbowSpeed = Clamp(s.rainbowSpeed, 10, 400);
        s.pulse = s.pulse != 0;
        s.pulseSpeed = Clamp(s.pulseSpeed, 10, 400);
        s.pulseMinimum = Clamp(s.pulseMinimum, 0, 100);
        s.maxDistance = Clamp(s.maxDistance, 0, 5000);
        s.ragdollFadeMs = Clamp(s.ragdollFadeMs, 0, 5000);
        s.backtrackMs = Clamp(s.backtrackMs, 50, 1000);
        s.backtrackTrail = s.backtrackTrail != 0;
        s.backtrackStepMs = Clamp(s.backtrackStepMs, 16, 200);
        s.onShotMs = Clamp(s.onShotMs, 100, 3000);
        s.ghostThickness = Clamp(s.ghostThickness, 20, 300);
        s.reserved[0] = 0;
        s.reserved[1] = 0;
        return s;
    }

    inline bool Equal(const Settings &a, const Settings &b)
    {
        const auto *x = reinterpret_cast<const BYTE *>(&a);
        const auto *y = reinterpret_cast<const BYTE *>(&b);
        for (SIZE_T i = 0; i < sizeof(a); ++i) if (x[i] != y[i]) return false;
        return true;
    }

    // Nonblocking paired-process seqlock. A contended UI retries next frame.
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
} // namespace ChamsConfig
