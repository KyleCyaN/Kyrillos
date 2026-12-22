#pragma once
#include <Windows.h>
#include "ChamsSettings.h"

// HLSL material library, as one string literal so it can be concatenated with
// other literals at compile time. It declares:
//   cbuffer ChamsMaterial : register(b13) { tint, view, tint2, params0, params1 }
//   float4 EvaluateMaterial(float4 svPosition)  - lit/flat/metallic/glow/animated colour + alpha
//   float4 TexturedMaterial()                   - multiply-blend factor for native textured surfaces
// view = (viewport centre x, centre y, focal length px, time seconds); SV_Position.w = view depth.
// params0 = (type, pearlescent 0..1, rim strength 0..2, rim power)
// params1 = (metallic 0..1, gloss exponent, animation mode, animation speed factor)
#define CHAMS_MATERIAL_HLSL \
    "cbuffer ChamsMaterial:register(b13){float4 tint;float4 view;float4 tint2;float4 params0;float4 params1;};" \
    "float ChamsHash(float2 v){return frac(sin(dot(v,float2(12.9898,78.233)))*43758.5453);}" \
    "float4 EvaluateMaterial(float4 p){" \
    "float3 P=float3((p.x-view.x)*p.w,(p.y-view.y)*p.w,view.z*p.w);" \
    "float3 V=normalize(P);" \
    "float3 N=cross(ddx(P),ddy(P));float l=length(N);" \
    "N=l>1e-20?N/l:-V;" \
    "float ndv=saturate(abs(dot(N,V)));" \
    "float fres=max(1.0-ndv,1e-4);" \
    "if(dot(N,V)>0.0)N=-N;" \
    "int type=(int)(params0.x+0.5);" \
    "float3 base=tint.rgb;float a=tint.a;" \
    "float rim=pow(fres,params0.w)*params0.z;" \
    "float3 c;" \
    "if(type==1){c=base;}" \
    "else if(type==3){float3 R=reflect(V,N);float env=saturate(0.5-0.5*R.y);" \
    "float3 envc=lerp(base*0.2,tint2.rgb,env);float spec=pow(ndv,params1.y);" \
    "c=lerp(base*(0.3+0.7*ndv),envc,params1.x)+spec*lerp(float3(1.0,1.0,1.0),base,0.5*params1.x)+tint2.rgb*rim;}" \
    "else if(type==4){float g=saturate(pow(fres,params0.w)*max(params0.z,0.25));" \
    "c=lerp(base,tint2.rgb,g)*(0.25+1.25*g);a*=saturate(0.15+g);}" \
    "else{c=base*(0.35+0.65*ndv)+tint2.rgb*rim;}" \
    "if(type==5){float t=view.w*params1.w;int mode=(int)(params1.z+0.5);float s;float boost=1.0;" \
    "if(mode==0){float b=frac(p.y*0.02-t*0.6);s=smoothstep(0.0,0.12,b)*(1.0-smoothstep(0.12,0.3,b));}" \
    "else if(mode==1){s=0.5+0.5*sin(t*3.14159);a*=0.35+0.65*s;s*=0.6;boost=0.0;}" \
    "else{float n=ChamsHash(floor(p.xy*0.125)+floor(t*12.0));s=step(0.82,n)*(0.6+0.4*fres);}" \
    "c=lerp(c,tint2.rgb,s);a=saturate(a+s*0.5*boost);}" \
    "float3 iri=0.5+0.5*cos(6.28318*(fres*1.5+float3(0.0,0.33,0.67)));" \
    "c=lerp(c,lerp(tint2.rgb,iri,0.5),saturate(params0.y*pow(fres,1.2)));" \
    "return float4(c,saturate(a));}" \
    "float4 TexturedMaterial(){float lum=max(dot(tint.rgb,float3(0.299,0.587,0.114)),0.05);" \
    "float3 t=min(tint.rgb*(0.5/lum),1.0);return float4(lerp(float3(0.5,0.5,0.5),t,tint.a),1.0);}"

// Pixel shaders for native-geometry chams draws (compile each entry as ps_4_0).
#define CHAMS_SURFACE_HLSL CHAMS_MATERIAL_HLSL \
    "float4 SurfacePS(float4 p:SV_Position):SV_Target0{return EvaluateMaterial(p);}" \
    "float4 TexturedPS(float4 p:SV_Position):SV_Target0{return TexturedMaterial();}"

namespace ChamsMaterial
{
    // CPU mirror of cbuffer ChamsMaterial (b13).
    struct Constants
    {
        float tint[4];
        float view[4];
        float tint2[4];
        float params0[4];
        float params1[4];
    };

    static_assert(sizeof(Constants) == 80, "ChamsMaterial constant buffer layout changed");

    enum Blend : int
    {
        BlendAlpha = 0, // src*a + dst*(1-a)
        BlendAdditive = 1, // dst + src*a
        BlendMultiply = 2 // dst*2*src (TexturedPS only)
    };

    // Per-draw values computed by the caller.
    struct Dynamic
    {
        bool overrideRgb; // true: use rgb[] instead of material.color (health / rainbow colour mode)
        float rgb[3]; // 0..1
        float alphaScale; // multiplies material alpha (pulse, ragdoll fade, ghost age); clamped to 0..1 after multiply
        float timeSeconds; // animation clock
    };

    // enabled and alpha > 0.
    bool Active(const ChamsConfig::Material &material);

    // Textured has no native surface in occluded/mask/ghost passes: it becomes Shaded there.
    int EffectiveType(const ChamsConfig::Material &material, bool occluded);

    Blend BlendFor(const ChamsConfig::Material &material, bool occluded, bool overlay);

    // view = (viewport centre x, centre y, focal length in pixels).
    void Pack(const ChamsConfig::Material &material, const Dynamic &dynamic, bool occluded,
              const float (&view)[3], Constants &out);

    // Hue cycle; 100% = one revolution per 6 seconds.
    void Rainbow(ULONGLONG tick, int speedPercent, float (&rgb)[3]);

    // Triangle-wave alpha factor in [minimumPercent/100, 1]; 100% = one cycle per 2 seconds.
    float Pulse(ULONGLONG tick, int speedPercent, int minimumPercent);

    // Animation clock in seconds, wrapped every hour to keep float precision.
    float Seconds(ULONGLONG tick);
} // namespace ChamsMaterial
