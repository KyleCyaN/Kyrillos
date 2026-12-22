#include "ChamsMaterial.h"

namespace
{
    float Clamp01(float v)
    {
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }
}

bool ChamsMaterial::Active(const ChamsConfig::Material &material)
{
    return material.enabled != 0 && material.color[3] > 0;
}

int ChamsMaterial::EffectiveType(const ChamsConfig::Material &material, bool occluded)
{
    int type = material.type;
    if (type < 0 || type >= ChamsConfig::MaterialTypeCount) type = ChamsConfig::MaterialShaded;
    if (occluded && type == ChamsConfig::MaterialTextured) type = ChamsConfig::MaterialShaded;
    return type;
}

ChamsMaterial::Blend ChamsMaterial::BlendFor(const ChamsConfig::Material &material, bool occluded, bool overlay)
{
    const int type = EffectiveType(material, occluded);
    if (type == ChamsConfig::MaterialTextured) return BlendMultiply;
    if (type == ChamsConfig::MaterialGlow && overlay) return BlendAdditive;
    return BlendAlpha;
}

void ChamsMaterial::Pack(const ChamsConfig::Material &material, const Dynamic &dynamic, bool occluded,
                         const float (&view)[3], Constants &out)
{
    const int type = EffectiveType(material, occluded);
    for (unsigned i = 0; i < 3; ++i)
    {
        out.tint[i] = dynamic.overrideRgb ? Clamp01(dynamic.rgb[i]) : material.color[i] / 255.0f;
        out.tint2[i] = material.color2[i] / 255.0f;
        out.view[i] = view[i];
    }
    out.tint[3] = Clamp01(material.color[3] / 255.0f * dynamic.alphaScale);
    out.tint2[3] = 1.0f;
    out.view[3] = dynamic.timeSeconds;
    out.params0[0] = static_cast<float>(type);
    out.params0[1] = material.pearlescent / 100.0f;
    out.params0[2] = material.rimStrength / 100.0f;
    out.params0[3] = material.rimPower / 10.0f;
    out.params1[0] = material.metallic / 100.0f;
    out.params1[1] = 1.0f + material.gloss * 1.27f;
    out.params1[2] = static_cast<float>(material.animMode);
    out.params1[3] = material.animSpeed / 100.0f;
}

void ChamsMaterial::Rainbow(ULONGLONG tick, int speedPercent, float (&rgb)[3])
{
    if (speedPercent < 1) speedPercent = 1;
    const ULONGLONG period = 600000u / static_cast<unsigned>(speedPercent);
    const float hue = static_cast<float>(tick % period) * 6.0f / static_cast<float>(period);
    const unsigned segment = static_cast<unsigned>(hue);
    const float f = hue - static_cast<float>(segment);
    rgb[0] = segment == 0 || segment == 5 ? 1.0f : (segment == 1 ? 1.0f - f : (segment == 4 ? f : 0.0f));
    rgb[1] = segment == 1 || segment == 2 ? 1.0f : (segment == 0 ? f : (segment == 3 ? 1.0f - f : 0.0f));
    rgb[2] = segment == 3 || segment == 4 ? 1.0f : (segment == 2 ? f : (segment == 5 ? 1.0f - f : 0.0f));
}

float ChamsMaterial::Pulse(ULONGLONG tick, int speedPercent, int minimumPercent)
{
    if (speedPercent < 1) speedPercent = 1;
    const ULONGLONG period = 200000u / static_cast<unsigned>(speedPercent);
    float phase = static_cast<float>(tick % period) * 2.0f / static_cast<float>(period) - 1.0f;
    if (phase < 0.0f) phase = -phase;
    const float minimum = Clamp01(minimumPercent / 100.0f);
    return minimum + (1.0f - minimum) * (1.0f - phase);
}

float ChamsMaterial::Seconds(ULONGLONG tick)
{
    return static_cast<float>(tick % 3600000ull) / 1000.0f;
}
