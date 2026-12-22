#pragma once
namespace ConfigValidation
{
    inline float Opacity(float v, float fallback) noexcept
    {
        return v >= .1f && v <= 1.f ? v : fallback;
    }

    inline float AlphaTransition(float v) noexcept
    {
        return v >= 1.f && v <= 20.f ? v : 5.f;
    }

    inline float MoveStep(float v) noexcept
    {
        return v > 0.f && v <= 100.f ? v : 1.f;
    }

    inline int ReloadIndex(int v) noexcept
    {
        return v >= 0 && v < 13 ? v : 4;
    }

    inline int FireDelay(int v) noexcept
    {
        return v >= 1 && v <= 1000 ? v : 300;
    }

    inline float QpcMultiplier(float v) noexcept
    {
        return v >= .5f && v <= 32.f ? v : 1.f;
    }

    inline int RespawnInterval(int v) noexcept
    {
        return v >= 100 && v <= 10000 ? v : 3000;
    }

    inline int ReviveInterval(int v) noexcept
    {
        return v >= 0 && v <= 3000 ? v : 1000;
    }
}
