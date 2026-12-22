#include "ChamsGhost.h"
#include "ChamsMaterial.h"
#include "ChamsTargets.h"
#include "memory.h"
#include "features.h"
#include "utils/DllLogger.h"
#include <d3dcompiler.h>
#include <math.h>
#include <string.h>

namespace
{
    constexpr unsigned kAround = 12, kCapRings = 4, kRings = 2 * (kCapRings + 1);
    constexpr unsigned kVertices = kRings * kAround, kIndices = (kRings - 1) * kAround * 6;
    constexpr unsigned kInstances = 4096;

    struct Instance
    {
        float a[3];
        float radius;
        float b[3];
        float alpha;
    };

    static_assert(sizeof(Instance) == 32, "Ghost instance layout changed");

    struct Frame
    {
        float viewProj[16];
        float params[4];
    };

    static_assert(sizeof(Frame) == 80, "Ghost frame layout changed");

    template<class T>
    void Release(T *&p)
    {
        if (p)
        {
            p->Release();
            p = nullptr;
        }
    }

    ID3DBlob *g_vsCode = nullptr, *g_psCode = nullptr;
    ID3D11Device *g_device = nullptr;
    ID3D11VertexShader *g_vs = nullptr;
    ID3D11PixelShader *g_ps = nullptr;
    ID3D11InputLayout *g_layout = nullptr;
    ID3D11Buffer *g_vertices = nullptr, *g_indices = nullptr, *g_instances = nullptr;
    ID3D11Buffer *g_frame = nullptr, *g_material = nullptr;
    ID3D11BlendState *g_alpha = nullptr, *g_additive = nullptr;
    ID3D11DepthStencilState *g_noDepth = nullptr, *g_test[2] = {};
    ID3D11RasterizerState *g_solid = nullptr, *g_wire = nullptr;
    ID3DDeviceContextState *g_state = nullptr;
    ChamsTargets::Ghost g_ghosts[ChamsTargets::kMaxGhosts] = {};
    ChamsTargets::Segment g_segments[ChamsTargets::kMaxSegments] = {};
    Instance g_upload[kInstances] = {};
    volatile LONG g_frames = 0, g_ghostCount = 0, g_instanceCount = 0, g_failures = 0;

    // local.xyz = unit offset in the segment frame (z along A->B), local.w = 0 at A, 1 at B.
    constexpr char kVertexSource[] =
            "cbuffer GhostFrame:register(b12){row_major float4x4 viewProj;float4 frameParams;};"
            "struct VIn{float4 local:POSITION;float3 a:TEXCOORD0;float radius:TEXCOORD1;float3 b:TEXCOORD2;float alpha:TEXCOORD3;};"
            "struct VOut{float4 p:SV_Position;float alpha:TEXCOORD0;};"
            "VOut GhostVS(VIn i){float3 axis=i.b-i.a;float len=length(axis);"
            "float3 w=len>1e-5?axis/len:float3(0.0,0.0,1.0);"
            "float3 h=abs(w.z)<0.95?float3(0.0,0.0,1.0):float3(1.0,0.0,0.0);"
            "float3 u=normalize(cross(h,w));float3 v=cross(w,u);"
            "float3 pos=i.a+axis*i.local.w+i.radius*(i.local.x*u+i.local.y*v+i.local.z*w);"
            "VOut o;o.p=mul(float4(pos,1.0),viewProj);o.alpha=i.alpha;return o;}";

    constexpr char kPixelSource[] =
            CHAMS_MATERIAL_HLSL
            "float4 GhostPS(float4 p:SV_Position,float alpha:TEXCOORD0):SV_Target0"
            "{float4 c=EvaluateMaterial(p);c.a*=saturate(alpha);return c;}";

    void FreeDevice()
    {
        Release(g_state);
        Release(g_wire);
        Release(g_solid);
        Release(g_test[1]);
        Release(g_test[0]);
        Release(g_noDepth);
        Release(g_additive);
        Release(g_alpha);
        Release(g_material);
        Release(g_frame);
        Release(g_instances);
        Release(g_indices);
        Release(g_vertices);
        Release(g_layout);
        Release(g_ps);
        Release(g_vs);
        Release(g_device);
    }

    bool CreateDevice(ID3D11Device *d)
    {
        if (!g_vsCode || !g_psCode) return false;
        HRESULT hr = d->CreateVertexShader(g_vsCode->GetBufferPointer(), g_vsCode->GetBufferSize(), nullptr, &g_vs);
        if (SUCCEEDED(hr))
            hr = d->CreatePixelShader(g_psCode->GetBufferPointer(), g_psCode->GetBufferSize(), nullptr, &g_ps);
        const D3D11_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 1, 12, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 3, DXGI_FORMAT_R32_FLOAT, 1, 28, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        };
        if (SUCCEEDED(hr))
            hr = d->CreateInputLayout(layout, 5, g_vsCode->GetBufferPointer(), g_vsCode->GetBufferSize(), &g_layout);

        float vertices[kVertices][4] = {};
        unsigned n = 0;
        for (unsigned ring = 0; ring < kRings; ++ring)
        {
            const bool top = ring > kCapRings;
            const unsigned k = top ? ring - (kCapRings + 1) : ring;
            const float latitude = top
                                       ? 1.5707963f * static_cast<float>(k) / kCapRings
                                       : -1.5707963f + 1.5707963f * static_cast<float>(k) / kCapRings;
            const float cl = cosf(latitude), sl = sinf(latitude);
            for (unsigned j = 0; j < kAround; ++j)
            {
                const float angle = 6.2831853f * static_cast<float>(j) / kAround;
                vertices[n][0] = cl * cosf(angle);
                vertices[n][1] = cl * sinf(angle);
                vertices[n][2] = sl;
                vertices[n][3] = top ? 1.0f : 0.0f;
                ++n;
            }
        }
        unsigned short indices[kIndices] = {};
        n = 0;
        for (unsigned ring = 0; ring + 1 < kRings; ++ring)
            for (unsigned j = 0; j < kAround; ++j)
            {
                const unsigned short a = static_cast<unsigned short>(ring * kAround + j);
                const unsigned short b = static_cast<unsigned short>(ring * kAround + (j + 1) % kAround);
                const unsigned short c = static_cast<unsigned short>(a + kAround);
                const unsigned short e = static_cast<unsigned short>(b + kAround);
                indices[n++] = a;
                indices[n++] = c;
                indices[n++] = b;
                indices[n++] = b;
                indices[n++] = c;
                indices[n++] = e;
            }
        D3D11_BUFFER_DESC desc = {};
        D3D11_SUBRESOURCE_DATA init = {};
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.ByteWidth = sizeof(vertices);
        init.pSysMem = vertices;
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, &init, &g_vertices);
        desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
        desc.ByteWidth = sizeof(indices);
        init.pSysMem = indices;
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, &init, &g_indices);
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.ByteWidth = sizeof(Instance) * kInstances;
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, nullptr, &g_instances);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.ByteWidth = sizeof(Frame);
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, nullptr, &g_frame);
        desc.ByteWidth = sizeof(ChamsMaterial::Constants);
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, nullptr, &g_material);

        D3D11_BLEND_DESC blend = {};
        auto &rt = blend.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
        rt.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (SUCCEEDED(hr)) hr = d->CreateBlendState(&blend, &g_alpha);
        rt.DestBlend = D3D11_BLEND_ONE;
        rt.SrcBlendAlpha = D3D11_BLEND_ZERO;
        rt.DestBlendAlpha = D3D11_BLEND_ONE;
        if (SUCCEEDED(hr)) hr = d->CreateBlendState(&blend, &g_additive);

        D3D11_DEPTH_STENCIL_DESC z = {};
        z.DepthEnable = FALSE;
        z.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        z.DepthFunc = D3D11_COMPARISON_ALWAYS;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_noDepth);
        z.DepthEnable = TRUE;
        z.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_test[0]);
        z.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_test[1]);

        D3D11_RASTERIZER_DESC raster = {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = FALSE;
        if (SUCCEEDED(hr)) hr = d->CreateRasterizerState(&raster, &g_solid);
        raster.FillMode = D3D11_FILL_WIREFRAME;
        if (SUCCEEDED(hr)) hr = d->CreateRasterizerState(&raster, &g_wire);

        ID3D11Device1 *d1 = nullptr;
        if (SUCCEEDED(hr)) hr = d->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void **>(&d1));
        const D3D_FEATURE_LEVEL level = d->GetFeatureLevel();
        const UINT flags = (d->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                               ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
                               : 0;
        if (SUCCEEDED(hr))
            hr = d1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device),
                                              nullptr, &g_state);
        Release(d1);
        if (FAILED(hr))
        {
            FreeDevice();
            return false;
        }
        d->AddRef();
        g_device = d;
        return true;
    }

    bool ReadViewProjection(float (&m)[16])
    {
        const uintptr_t address = Memory::ResolveAddress(VIEW_MATRIX_EXPR);
        return address && Memory::ReadMemoryBlock(address, m, sizeof(m)) == sizeof(m);
    }

    bool Upload(ID3D11DeviceContext *c, ID3D11Buffer *buffer, const void *data, SIZE_T bytes)
    {
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(c->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        memcpy(mapped.pData, data, bytes);
        c->Unmap(buffer, 0);
        return true;
    }

    // Draws every ghost of one slot (base then overlay). Pipeline is already bound.
    bool DrawSlot(ID3D11DeviceContext *c, const ChamsConfig::Settings &s, int slotId, unsigned ghostCount,
                  ID3D11RenderTargetView *target, ID3D11DepthStencilView *depth, bool reverseZ,
                  const float (&view)[3], float seconds)
    {
        const ChamsConfig::Slot &slot = s.slots[slotId];
        if (!slot.enabled) return true;
        unsigned n = 0;
        for (unsigned g = 0; g < ghostCount && n < kInstances; ++g)
        {
            const auto &ghost = g_ghosts[g];
            if (ghost.slot != slotId) continue;
            for (unsigned i = 0; i < ghost.count && n < kInstances; ++i)
            {
                const auto &segment = g_segments[ghost.first + i];
                Instance &instance = g_upload[n++];
                for (unsigned k = 0; k < 3; ++k)
                {
                    instance.a[k] = segment.a[k];
                    instance.b[k] = segment.b[k];
                }
                instance.radius = ghost.radius;
                instance.alpha = ghost.alpha;
            }
        }
        if (!n) return true;
        if (!Upload(c, g_instances, g_upload, sizeof(Instance) * n)) return false;
        InterlockedExchangeAdd(&g_instanceCount, static_cast<LONG>(n));
        const bool depthTest = !slot.ignoreZ && depth;
        c->OMSetRenderTargets(1, &target, depthTest ? depth : nullptr);
        c->OMSetDepthStencilState(depthTest ? g_test[reverseZ ? 1 : 0] : g_noDepth, 0);
        const ChamsConfig::Material *layers[2] = {&slot.base, &slot.overlay};
        for (unsigned l = 0; l < 2; ++l)
        {
            const ChamsConfig::Material &m = *layers[l];
            if (!ChamsMaterial::Active(m)) continue;
            ChamsMaterial::Dynamic dynamic = {};
            dynamic.overrideRgb = false;
            dynamic.alphaScale = 1.0f;
            dynamic.timeSeconds = seconds;
            ChamsMaterial::Constants constants = {};
            ChamsMaterial::Pack(m, dynamic, true, view, constants);
            if (!Upload(c, g_material, &constants, sizeof(constants))) return false;
            const bool additive = ChamsMaterial::BlendFor(m, true, l == 1) == ChamsMaterial::BlendAdditive;
            c->OMSetBlendState(additive ? g_additive : g_alpha, nullptr, 0xFFFFFFFF);
            c->RSSetState(m.wireframe ? g_wire : g_solid);
            c->DrawIndexedInstanced(kIndices, n, 0, 0, 0);
        }
        return true;
    }
} // namespace

bool ChamsGhost::Compile()
{
    if (g_vsCode && g_psCode) return true;
    const char *sources[2] = {kVertexSource, kPixelSource};
    const SIZE_T sizes[2] = {sizeof(kVertexSource) - 1, sizeof(kPixelSource) - 1};
    const char *entries[2] = {"GhostVS", "GhostPS"};
    const char *profiles[2] = {"vs_4_0", "ps_4_0"};
    ID3DBlob **outputs[2] = {&g_vsCode, &g_psCode};
    for (unsigned i = 0; i < 2; ++i)
    {
        if (*outputs[i]) continue;
        ID3DBlob *errors = nullptr;
        const HRESULT hr = D3DCompile(sources[i], sizes[i], "ChamsGhost", nullptr, nullptr, entries[i],
                                      profiles[i], D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, outputs[i], &errors);
        if (FAILED(hr) || !*outputs[i])
        {
            if (errors && errors->GetBufferPointer())
                DllLogger::Log("CHAMS:GHOST", static_cast<const char *>(errors->GetBufferPointer()));
            Release(errors);
            Release(g_vsCode);
            Release(g_psCode);
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        Release(errors);
    }
    return true;
}

bool ChamsGhost::Render(ID3D11DeviceContext *context, ID3D11DeviceContext1 *context1,
                        ID3D11RenderTargetView *target, ID3D11DepthStencilView *depth,
                        const D3D11_VIEWPORT &viewport, bool reverseZ, const ChamsConfig::Settings &settings)
{
    if (!context || !context1 || !target || !(viewport.Width > 0) || !(viewport.Height > 0)) return false;
    unsigned segmentCount = 0;
    const unsigned ghostCount = ChamsTargets::CopyGhosts(settings, g_ghosts, ChamsTargets::kMaxGhosts,
                                                         g_segments, ChamsTargets::kMaxSegments, segmentCount);
    if (!ghostCount) return true;
    Frame frame = {};
    if (!ReadViewProjection(frame.viewProj))
    {
        InterlockedIncrement(&g_failures);
        return false;
    }
    frame.params[0] = reverseZ ? 1.0f : 0.0f;
    ID3D11Device *device = nullptr;
    context->GetDevice(&device);
    if (!device)
    {
        InterlockedIncrement(&g_failures);
        return false;
    }
    if (g_device != device) FreeDevice();
    const bool ready = g_device || CreateDevice(device);
    device->Release();
    if (!ready)
    {
        InterlockedIncrement(&g_failures);
        return false;
    }
    const float view[3] = {
        viewport.TopLeftX + viewport.Width * 0.5f, viewport.TopLeftY + viewport.Height * 0.5f,
        viewport.Height * 0.866f
    };
    const float seconds = ChamsMaterial::Seconds(GetTickCount64());
    bool ok = true;
    ID3DDeviceContextState *previous = nullptr;
    __try
    {
        context1->SwapDeviceContextState(g_state, &previous);
        context->ClearState();
        if (!Upload(context, g_frame, &frame, sizeof(frame)))
        {
            ok = false;
            __leave;
        }
        const UINT strides[2] = {sizeof(float) * 4, sizeof(Instance)};
        const UINT offsets[2] = {0, 0};
        ID3D11Buffer *buffers[2] = {g_vertices, g_instances};
        context->IASetInputLayout(g_layout);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
        context->IASetIndexBuffer(g_indices, DXGI_FORMAT_R16_UINT, 0);
        context->VSSetShader(g_vs, nullptr, 0);
        context->VSSetConstantBuffers(12, 1, &g_frame);
        context->PSSetShader(g_ps, nullptr, 0);
        context->PSSetConstantBuffers(13, 1, &g_material);
        context->RSSetViewports(1, &viewport);
        if (!DrawSlot(context, settings, ChamsConfig::SlotBacktrack, ghostCount, target, depth, reverseZ, view,
                      seconds) ||
            !DrawSlot(context, settings, ChamsConfig::SlotOnShot, ghostCount, target, depth, reverseZ, view,
                      seconds))
            ok = false;
    } __finally
    {
        context->ClearState(); // Drop our RTV/DSV/buffer bindings before restoring the game state.
        if (previous) context1->SwapDeviceContextState(previous, nullptr);
        Release(previous);
    }
    InterlockedIncrement(&g_frames);
    InterlockedExchangeAdd(&g_ghostCount, static_cast<LONG>(ghostCount));
    if (!ok) InterlockedIncrement(&g_failures);
    return ok;
}

void ChamsGhost::Free()
{
    FreeDevice();
    Release(g_vsCode);
    Release(g_psCode);
}

void ChamsGhost::ReadStats(Stats &out)
{
    out.frames = InterlockedExchange(&g_frames, 0);
    out.ghosts = InterlockedExchange(&g_ghostCount, 0);
    out.instances = InterlockedExchange(&g_instanceCount, 0);
    out.failures = InterlockedExchange(&g_failures, 0);
}
