#include "EspPreview.h"
#include "EspDraw.h"
#include "EspGeometry.h"
#include "features.h"
#include "menu.h"
#include "imgui.h"
#include "../../ui/Theme.h"
#include "../../../../languages/language.h"
#include "utils/DllLogger.h"
#include <Windows.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace
{
    struct MeshVertex
    {
        float p[3];
        float n[3];
    };

    static_assert(sizeof(MeshVertex) == 24, "EspPreview vertex layout changed");

    struct Constants
    {
        float vp[16];
        float color[4];
        float light[4]; // xyz = direction to the light, w = rim strength
        float eye[4];
    };

    static_assert(sizeof(Constants) == 112, "EspPreview constant layout changed");

    constexpr unsigned kMaxVertices = 98304;
    constexpr float kPi = 3.14159265f;
    constexpr ULONGLONG kOpenGraceMs = 500, kLiveLifetimeMs = 1000;

    template<class T>
    void Release(T *&p)
    {
        if (p)
        {
            p->Release();
            p = nullptr;
        }
    }

    SRWLOCK g_lock = SRWLOCK_INIT;
    bool g_open = false;
    ULONGLONG g_lastDrawn = 0;

    SkeletonSnapshot g_live = {};
    bool g_hasLive = false;
    ULONGLONG g_liveTick = 0;
    SkeletonSnapshot g_pose = {};

    // Preview options (session only, not persisted).
    int g_health = 72;
    float g_distance = 25.0f;
    bool g_enemy = true, g_aimTarget = false, g_occluded = false, g_livePose = true, g_autoRotate = false;
    float g_yaw = 0.55f, g_pitch = 0.12f, g_zoom = 3.4f;
    float g_trail = 0.72f, g_lastHealth = 0.72f;
    ULONGLONG g_trailHold = 0, g_lastFrame = 0;

    ID3D11DeviceContext *g_context = nullptr;
    ID3D11Device *g_device = nullptr;
    ID3DBlob *g_vsCode = nullptr, *g_psCode = nullptr;
    ID3D11VertexShader *g_vs = nullptr;
    ID3D11PixelShader *g_ps = nullptr;
    ID3D11InputLayout *g_layout = nullptr;
    ID3D11Buffer *g_vertices = nullptr, *g_constants = nullptr;
    ID3D11RasterizerState *g_raster = nullptr;
    ID3D11DepthStencilState *g_depthState = nullptr;
    ID3DDeviceContextState *g_state = nullptr;
    ID3D11Texture2D *g_colorTexture = nullptr, *g_depthTexture = nullptr;
    ID3D11RenderTargetView *g_rtv = nullptr;
    ID3D11ShaderResourceView *g_srv = nullptr;
    ID3D11DepthStencilView *g_dsv = nullptr;
    UINT g_width = 0, g_height = 0;
    bool g_compileFailed = false;

    MeshVertex g_mesh[kMaxVertices] = {};
    unsigned g_meshCount = 0;

    constexpr char kSource[] =
            "cbuffer Preview:register(b0){row_major float4x4 vp;float4 color;float4 light;float4 eye;};"
            "struct VIn{float3 p:POSITION;float3 n:NORMAL;};"
            "struct VOut{float4 p:SV_Position;float3 n:NORMAL;float3 w:TEXCOORD0;};"
            "VOut PreviewVS(VIn i){VOut o;o.p=mul(float4(i.p,1),vp);o.n=i.n;o.w=i.p;return o;}"
            "float4 PreviewPS(VOut i):SV_Target0{float3 n=normalize(i.n);float3 v=normalize(eye.xyz-i.w);"
            "if(dot(n,v)<0)n=-n;float d=saturate(dot(n,normalize(light.xyz)))*0.7+0.3;"
            "float r=pow(1-saturate(dot(n,v)),3)*light.w;return float4(color.rgb*d+r,1);}";

    // ── Device objects ─────────────────────────────────────────────────────

    void FreeTargets()
    {
        Release(g_dsv);
        Release(g_depthTexture);
        Release(g_srv);
        Release(g_rtv);
        Release(g_colorTexture);
        g_width = g_height = 0;
    }

    void FreeDevice()
    {
        FreeTargets();
        Release(g_state);
        Release(g_depthState);
        Release(g_raster);
        Release(g_constants);
        Release(g_vertices);
        Release(g_layout);
        Release(g_ps);
        Release(g_vs);
        Release(g_device);
    }

    bool Compile()
    {
        if (g_vsCode && g_psCode) return true;
        if (g_compileFailed) return false;
        const char *entries[2] = {"PreviewVS", "PreviewPS"};
        const char *profiles[2] = {"vs_4_0", "ps_4_0"};
        ID3DBlob **outputs[2] = {&g_vsCode, &g_psCode};
        for (unsigned i = 0; i < 2; ++i)
        {
            if (*outputs[i]) continue;
            ID3DBlob *errors = nullptr;
            const HRESULT hr = D3DCompile(kSource, sizeof(kSource) - 1, "EspPreview", nullptr, nullptr, entries[i],
                                          profiles[i], D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, outputs[i], &errors);
            if (FAILED(hr) || !*outputs[i])
            {
                if (errors && errors->GetBufferPointer())
                    DllLogger::Log("ESP:PREVIEW", static_cast<const char *>(errors->GetBufferPointer()));
                Release(errors);
                Release(g_vsCode);
                Release(g_psCode);
                g_compileFailed = true;
                return false;
            }
            Release(errors);
        }
        return true;
    }

    bool CreateDevice(ID3D11Device *d)
    {
        if (!Compile()) return false;
        HRESULT hr = d->CreateVertexShader(g_vsCode->GetBufferPointer(), g_vsCode->GetBufferSize(), nullptr, &g_vs);
        if (SUCCEEDED(hr))
            hr = d->CreatePixelShader(g_psCode->GetBufferPointer(), g_psCode->GetBufferSize(), nullptr, &g_ps);
        const D3D11_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (SUCCEEDED(hr))
            hr = d->CreateInputLayout(layout, 2, g_vsCode->GetBufferPointer(), g_vsCode->GetBufferSize(), &g_layout);
        D3D11_BUFFER_DESC desc = {};
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.ByteWidth = sizeof(MeshVertex) * kMaxVertices;
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, nullptr, &g_vertices);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.ByteWidth = sizeof(Constants);
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, nullptr, &g_constants);
        D3D11_RASTERIZER_DESC raster = {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        if (SUCCEEDED(hr)) hr = d->CreateRasterizerState(&raster, &g_raster);
        D3D11_DEPTH_STENCIL_DESC z = {};
        z.DepthEnable = TRUE;
        z.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        z.DepthFunc = D3D11_COMPARISON_LESS;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_depthState);
        ID3D11Device1 *d1 = nullptr;
        if (SUCCEEDED(hr)) hr = d->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void **>(&d1));
        const D3D_FEATURE_LEVEL level = d->GetFeatureLevel();
        const UINT flags = (d->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                               ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
                               : 0;
        if (SUCCEEDED(hr))
            hr = d1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr,
                                              &g_state);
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

    bool EnsureDevice()
    {
        if (!g_context) return false;
        ID3D11Device *device = nullptr;
        g_context->GetDevice(&device);
        if (!device) return false;
        if (g_device != device) FreeDevice();
        const bool ready = g_device || CreateDevice(device);
        device->Release();
        return ready;
    }

    bool EnsureTargets(UINT width, UINT height)
    {
        if (g_rtv && g_srv && g_dsv && g_width == width && g_height == height) return true;
        FreeTargets();
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        HRESULT hr = g_device->CreateTexture2D(&desc, nullptr, &g_colorTexture);
        if (SUCCEEDED(hr)) hr = g_device->CreateRenderTargetView(g_colorTexture, nullptr, &g_rtv);
        if (SUCCEEDED(hr)) hr = g_device->CreateShaderResourceView(g_colorTexture, nullptr, &g_srv);
        desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(hr)) hr = g_device->CreateTexture2D(&desc, nullptr, &g_depthTexture);
        if (SUCCEEDED(hr)) hr = g_device->CreateDepthStencilView(g_depthTexture, nullptr, &g_dsv);
        if (FAILED(hr))
        {
            FreeTargets();
            return false;
        }
        g_width = width;
        g_height = height;
        return true;
    }

    bool Upload(ID3D11Buffer *buffer, const void *data, SIZE_T bytes)
    {
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(g_context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        memcpy(mapped.pData, data, bytes);
        g_context->Unmap(buffer, 0);
        return true;
    }

    // ── Vector helpers ─────────────────────────────────────────────────────

    struct V3
    {
        float x, y, z;
    };

    V3 Sub(const V3 &a, const V3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    V3 Add(const V3 &a, const V3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    V3 Mul(const V3 &a, float k) { return {a.x * k, a.y * k, a.z * k}; }
    float Dot(const V3 &a, const V3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    V3 Cross(const V3 &a, const V3 &b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

    V3 Normalize(const V3 &a)
    {
        const float length = sqrtf(Dot(a, a));
        return length > 1e-6f ? Mul(a, 1.0f / length) : V3{0.0f, 0.0f, 1.0f};
    }

    V3 FromJoint(const SkeletonJoint &j) { return {j.x, j.y, j.z}; }

    // ── Mesh ───────────────────────────────────────────────────────────────

    void Emit(const V3 &p, const V3 &n)
    {
        if (g_meshCount >= kMaxVertices) return;
        MeshVertex &v = g_mesh[g_meshCount++];
        v.p[0] = p.x;
        v.p[1] = p.y;
        v.p[2] = p.z;
        v.n[0] = n.x;
        v.n[1] = n.y;
        v.n[2] = n.z;
    }

    void Cylinder(const V3 &a, const V3 &b, float radius)
    {
        constexpr int kSides = 12;
        if (g_meshCount + kSides * 6 > kMaxVertices) return;
        const V3 axis = Sub(b, a);
        const float length = sqrtf(Dot(axis, axis));
        if (!(length > 0.005f)) return;
        const V3 d = Mul(axis, 1.0f / length);
        const V3 helper = fabsf(d.z) < 0.9f ? V3{0.0f, 0.0f, 1.0f} : V3{1.0f, 0.0f, 0.0f};
        const V3 u = Normalize(Cross(d, helper));
        const V3 v = Cross(d, u);
        for (int i = 0; i < kSides; ++i)
        {
            const float a0 = 2.0f * kPi * static_cast<float>(i) / kSides;
            const float a1 = 2.0f * kPi * static_cast<float>(i + 1) / kSides;
            const V3 n0 = Add(Mul(u, cosf(a0)), Mul(v, sinf(a0)));
            const V3 n1 = Add(Mul(u, cosf(a1)), Mul(v, sinf(a1)));
            const V3 p0 = Add(a, Mul(n0, radius)), p1 = Add(a, Mul(n1, radius));
            const V3 q0 = Add(b, Mul(n0, radius)), q1 = Add(b, Mul(n1, radius));
            Emit(p0, n0);
            Emit(q0, n0);
            Emit(q1, n1);
            Emit(p0, n0);
            Emit(q1, n1);
            Emit(p1, n1);
        }
    }

    void Sphere(const V3 &c, float radius)
    {
        constexpr int kStacks = 8, kSlices = 12;
        if (g_meshCount + kStacks * kSlices * 6 > kMaxVertices) return;
        for (int i = 0; i < kStacks; ++i)
        {
            const float t0 = kPi * static_cast<float>(i) / kStacks - kPi * 0.5f;
            const float t1 = kPi * static_cast<float>(i + 1) / kStacks - kPi * 0.5f;
            for (int j = 0; j < kSlices; ++j)
            {
                const float p0 = 2.0f * kPi * static_cast<float>(j) / kSlices;
                const float p1 = 2.0f * kPi * static_cast<float>(j + 1) / kSlices;
                const V3 n00 = {cosf(t0) * cosf(p0), cosf(t0) * sinf(p0), sinf(t0)};
                const V3 n01 = {cosf(t0) * cosf(p1), cosf(t0) * sinf(p1), sinf(t0)};
                const V3 n10 = {cosf(t1) * cosf(p0), cosf(t1) * sinf(p0), sinf(t1)};
                const V3 n11 = {cosf(t1) * cosf(p1), cosf(t1) * sinf(p1), sinf(t1)};
                Emit(Add(c, Mul(n00, radius)), n00);
                Emit(Add(c, Mul(n10, radius)), n10);
                Emit(Add(c, Mul(n11, radius)), n11);
                Emit(Add(c, Mul(n00, radius)), n00);
                Emit(Add(c, Mul(n11, radius)), n11);
                Emit(Add(c, Mul(n01, radius)), n01);
            }
        }
    }

    void Ground(float radius)
    {
        constexpr int kSegments = 48;
        const V3 up = {0.0f, 0.0f, 1.0f};
        for (int i = 0; i < kSegments; ++i)
        {
            const float a0 = 2.0f * kPi * static_cast<float>(i) / kSegments;
            const float a1 = 2.0f * kPi * static_cast<float>(i + 1) / kSegments;
            Emit({0.0f, 0.0f, 0.0f}, up);
            Emit({cosf(a0) * radius, sinf(a0) * radius, 0.0f}, up);
            Emit({cosf(a1) * radius, sinf(a1) * radius, 0.0f}, up);
        }
    }

    // Limb radius of the bone that ends at `child` (metres).
    float BoneRadius(int child)
    {
        switch (child)
        {
            case SKEL_HEAD: return 0.05f;
            case SKEL_NECK: return 0.08f;
            case SKEL_SPINE1: return 0.12f;
            case SKEL_SPINE: return 0.11f;
            case SKEL_PELVIS: return 0.10f;
            case SKEL_L_CLAVICLE:
            case SKEL_R_CLAVICLE: return 0.05f;
            case SKEL_L_UPPERARM:
            case SKEL_R_UPPERARM: return 0.055f;
            case SKEL_L_FOREARM:
            case SKEL_R_FOREARM: return 0.05f;
            case SKEL_L_HAND:
            case SKEL_R_HAND: return 0.042f;
            case SKEL_L_THIGH:
            case SKEL_R_THIGH: return 0.085f;
            case SKEL_L_CALF:
            case SKEL_R_CALF: return 0.075f;
            case SKEL_L_FOOT:
            case SKEL_R_FOOT: return 0.06f;
            case SKEL_L_TOE:
            case SKEL_R_TOE: return 0.045f;
            default: return 0.022f;
        }
    }

    // Ground disc first (returns its vertex count), then one capsule per bone and the head.
    unsigned BuildMesh(const SkeletonSnapshot &s)
    {
        g_meshCount = 0;
        Ground(0.85f);
        const unsigned ground = g_meshCount;
        for (int i = 0; i < s.jointCount && i < SKELETON_JOINT_CAPACITY; ++i)
        {
            if (!IsSkeletonJointValid(s, i)) continue;
            const int parent = s.parents[i];
            const float radius = BoneRadius(i);
            if (parent < 0 || parent == i || !IsSkeletonJointValid(s, parent))
            {
                Sphere(FromJoint(s.joints[i]), radius);
                continue;
            }
            const V3 a = FromJoint(s.joints[parent]), b = FromJoint(s.joints[i]);
            const V3 d = Sub(b, a);
            if (Dot(d, d) > 1.0f) continue; // implausible bone
            Cylinder(a, b, radius);
            Sphere(b, radius);
        }
        if (s.hasHeadHitCenter) Sphere(FromJoint(s.headHitCenter), 0.115f);
        else if (IsSkeletonJointValid(s, SKEL_HEAD)) Sphere(Add(FromJoint(s.joints[SKEL_HEAD]), {0.0f, 0.0f, 0.06f}), 0.115f);
        return ground;
    }

    // ── Poses ──────────────────────────────────────────────────────────────

    void SetJoint(SkeletonSnapshot &s, int index, float x, float y, float z, int parent, const char *name)
    {
        s.joints[index] = {x, y, z};
        s.parents[index] = parent;
        strcpy_s(s.names[index], SKELETON_NAME_BYTES, name);
        s.validMask[index / 32] |= 1u << (index % 32);
    }

    // Standing pose: feet on z = 0, facing +Y, the character's left side at -X.
    void DefaultPose(SkeletonSnapshot &s)
    {
        memset(&s, 0, sizeof(s));
        s.jointCount = SKEL_JOINT_COUNT;
        SetJoint(s, SKEL_PELVIS, 0.0f, 0.0f, 0.95f, -1, "Bip01_Pelvis");
        SetJoint(s, SKEL_SPINE, 0.0f, 0.0f, 1.10f, SKEL_PELVIS, "Bip01_Spine");
        SetJoint(s, SKEL_SPINE1, 0.0f, 0.0f, 1.30f, SKEL_SPINE, "Bip01_Spine1");
        SetJoint(s, SKEL_NECK, 0.0f, 0.0f, 1.48f, SKEL_SPINE1, "Bip01_Neck");
        SetJoint(s, SKEL_HEAD, 0.0f, 0.02f, 1.58f, SKEL_NECK, "Bip01_Head");
        SetJoint(s, SKEL_L_CLAVICLE, -0.06f, 0.0f, 1.44f, SKEL_NECK, "Bip01_L_Clavicle");
        SetJoint(s, SKEL_L_UPPERARM, -0.19f, 0.0f, 1.42f, SKEL_L_CLAVICLE, "Bip01_L_UpperArm");
        SetJoint(s, SKEL_L_FOREARM, -0.24f, 0.02f, 1.15f, SKEL_L_UPPERARM, "Bip01_L_Forearm");
        SetJoint(s, SKEL_L_HAND, -0.26f, 0.06f, 0.90f, SKEL_L_FOREARM, "Bip01_L_Hand");
        SetJoint(s, SKEL_R_CLAVICLE, 0.06f, 0.0f, 1.44f, SKEL_NECK, "Bip01_R_Clavicle");
        SetJoint(s, SKEL_R_UPPERARM, 0.19f, 0.0f, 1.42f, SKEL_R_CLAVICLE, "Bip01_R_UpperArm");
        SetJoint(s, SKEL_R_FOREARM, 0.24f, 0.02f, 1.15f, SKEL_R_UPPERARM, "Bip01_R_Forearm");
        SetJoint(s, SKEL_R_HAND, 0.26f, 0.06f, 0.90f, SKEL_R_FOREARM, "Bip01_R_Hand");
        SetJoint(s, SKEL_L_THIGH, -0.10f, 0.0f, 0.92f, SKEL_PELVIS, "Bip01_L_Thigh");
        SetJoint(s, SKEL_L_CALF, -0.11f, 0.02f, 0.50f, SKEL_L_THIGH, "Bip01_L_Calf");
        SetJoint(s, SKEL_L_FOOT, -0.12f, 0.0f, 0.08f, SKEL_L_CALF, "Bip01_L_Foot");
        SetJoint(s, SKEL_L_TOE, -0.12f, 0.13f, 0.02f, SKEL_L_FOOT, "Bip01_L_Toe0");
        SetJoint(s, SKEL_R_THIGH, 0.10f, 0.0f, 0.92f, SKEL_PELVIS, "Bip01_R_Thigh");
        SetJoint(s, SKEL_R_CALF, 0.11f, 0.02f, 0.50f, SKEL_R_THIGH, "Bip01_R_Calf");
        SetJoint(s, SKEL_R_FOOT, 0.12f, 0.0f, 0.08f, SKEL_R_CALF, "Bip01_R_Foot");
        SetJoint(s, SKEL_R_TOE, 0.12f, 0.13f, 0.02f, SKEL_R_FOOT, "Bip01_R_Toe0");
        s.headHitCenter = {0.0f, 0.03f, 1.62f};
        s.hasHeadHitCenter = true;
    }

    // Live skeleton moved into preview space: pelvis above the origin, lowest joint on
    // z = 0, body right along +X and facing +Y.
    bool PoseLive(const SkeletonSnapshot &source, SkeletonSnapshot &out)
    {
        EspGeometry::OrientedBox box = {};
        if (!EspGeometry::FitBox(source, 0.0f, 0.0f, box)) return false;
        const float ox = source.joints[SKEL_PELVIS].x, oy = source.joints[SKEL_PELVIS].y;
        float zMin = 1e30f;
        for (int i = 0; i < source.jointCount; ++i)
            if (IsSkeletonJointValid(source, i)) zMin = fminf(zMin, source.joints[i].z);
        if (!EspGeometry::Finite(zMin)) return false;
        const auto move = [&](const SkeletonJoint &j) -> SkeletonJoint
        {
            const float dx = j.x - ox, dy = j.y - oy;
            return {dx * box.right[0] + dy * box.right[1], dx * box.forward[0] + dy * box.forward[1], j.z - zMin};
        };
        out = source;
        for (int i = 0; i < source.jointCount; ++i)
            if (IsSkeletonJointValid(source, i)) out.joints[i] = move(source.joints[i]);
        if (source.hasHeadHitCenter) out.headHitCenter = move(source.headHitCenter);
        return true;
    }

    // ── Camera ─────────────────────────────────────────────────────────────

    void Multiply(const float (&a)[16], const float (&b)[16], float (&out)[16])
    {
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
            {
                float sum = 0.0f;
                for (int k = 0; k < 4; ++k) sum += a[r * 4 + k] * b[k * 4 + c];
                out[r * 4 + c] = sum;
            }
    }

    // Row-vector view-projection (clip = [x y z 1] * M), depth 0 (near) .. 1 (far).
    void ViewProjection(const V3 &eye, const V3 &target, float aspect, float (&m)[16])
    {
        const V3 z = Normalize(Sub(target, eye));
        const V3 x = Normalize(Cross(z, {0.0f, 0.0f, 1.0f}));
        const V3 y = Cross(x, z);
        const float view[16] = {
            x.x, y.x, z.x, 0.0f,
            x.y, y.y, z.y, 0.0f,
            x.z, y.z, z.z, 0.0f,
            -Dot(x, eye), -Dot(y, eye), -Dot(z, eye), 1.0f
        };
        const float zn = 0.05f, zf = 50.0f, q = zf / (zf - zn);
        const float ys = 1.0f / tanf(40.0f * kPi / 360.0f), xs = ys / aspect;
        const float projection[16] = {
            xs, 0.0f, 0.0f, 0.0f,
            0.0f, ys, 0.0f, 0.0f,
            0.0f, 0.0f, q, 1.0f,
            0.0f, 0.0f, -zn * q, 0.0f
        };
        Multiply(view, projection, m);
    }

    // ── Offscreen render ──────────────────────────────────────────────────

    bool RenderMannequin(const SkeletonSnapshot &pose, const float (&vp)[16], const V3 &eye, UINT width, UINT height)
    {
        if (!EnsureDevice() || !EnsureTargets(width, height)) return false;
        const unsigned ground = BuildMesh(pose);
        const unsigned body = g_meshCount - ground;
        ID3D11DeviceContext1 *c1 = nullptr;
        if (FAILED(g_context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void **>(&c1))) || !c1)
            return false;
        ID3D11DeviceContext *c = g_context;
        ID3DDeviceContextState *previous = nullptr;
        bool ok = true;
        __try
        {
            c1->SwapDeviceContextState(g_state, &previous);
            c->ClearState();
            if (!Upload(g_vertices, g_mesh, sizeof(MeshVertex) * g_meshCount))
            {
                ok = false;
                __leave;
            }
            const UINT stride = sizeof(MeshVertex), offset = 0;
            c->IASetInputLayout(g_layout);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->IASetVertexBuffers(0, 1, &g_vertices, &stride, &offset);
            c->VSSetShader(g_vs, nullptr, 0);
            c->PSSetShader(g_ps, nullptr, 0);
            c->VSSetConstantBuffers(0, 1, &g_constants);
            c->PSSetConstantBuffers(0, 1, &g_constants);
            c->RSSetState(g_raster);
            D3D11_VIEWPORT viewport = {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
            c->RSSetViewports(1, &viewport);
            c->OMSetRenderTargets(1, &g_rtv, g_dsv);
            c->OMSetDepthStencilState(g_depthState, 0);
            const float clear[4] = {0.075f, 0.078f, 0.09f, 1.0f};
            c->ClearRenderTargetView(g_rtv, clear);
            c->ClearDepthStencilView(g_dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
            Constants k = {};
            memcpy(k.vp, vp, sizeof(k.vp));
            k.eye[0] = eye.x;
            k.eye[1] = eye.y;
            k.eye[2] = eye.z;
            k.light[0] = 0.35f;
            k.light[1] = 0.55f;
            k.light[2] = 0.75f;
            k.color[0] = 0.15f;
            k.color[1] = 0.16f;
            k.color[2] = 0.19f;
            k.color[3] = 1.0f;
            if (!Upload(g_constants, &k, sizeof(k)))
            {
                ok = false;
                __leave;
            }
            c->Draw(ground, 0);
            k.color[0] = 0.56f;
            k.color[1] = 0.59f;
            k.color[2] = 0.65f;
            k.light[3] = 0.45f;
            if (!Upload(g_constants, &k, sizeof(k)))
            {
                ok = false;
                __leave;
            }
            if (body) c->Draw(body, ground);
        } __finally
        {
            c->ClearState();
            if (previous) c1->SwapDeviceContextState(previous, nullptr);
            Release(previous);
            Release(c1);
        }
        return ok;
    }

    // SEH guard kept in its own frame (no C++ objects to unwind here).
    bool SafeRenderMannequin(const SkeletonSnapshot &pose, const float (&vp)[16], const V3 &eye, UINT width,
                             UINT height)
    {
        __try
        {
            return RenderMannequin(pose, vp, eye, width, height);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // Preview damage trail (same rules as the live ESP).
    float UpdateTrail(float health, ULONGLONG now)
    {
        const EspStyleConfig::Settings &s = g_EspStyle;
        const float dt = g_lastFrame && now > g_lastFrame ? static_cast<float>(now - g_lastFrame) / 1000.0f : 0.0f;
        if (health < g_lastHealth - 0.001f) g_trailHold = now + static_cast<ULONGLONG>(s.barTrailHoldMs);
        if (health >= g_trail) g_trail = health;
        else if (now >= g_trailHold)
        {
            g_trail -= s.barTrailSpeed / 100.0f * dt;
            if (g_trail < health) g_trail = health;
        }
        g_lastHealth = health;
        return g_trail;
    }

    void DrawControls()
    {
        Theme::SliderInt(LOC("esp.preview.health"), &g_health, 1, 100);
        Theme::SliderFloat(LOC("esp.preview.distance"), &g_distance, 1.0f, 500.0f, "%.0f");
        Theme::Checkbox(LOC("esp.preview.enemy"), &g_enemy);
        Theme::Checkbox(LOC("esp.preview.aim_target"), &g_aimTarget);
        Theme::Checkbox(LOC("esp.preview.occluded"), &g_occluded);
        Theme::Checkbox(LOC("esp.preview.live_pose"), &g_livePose);
        Theme::Checkbox(LOC("esp.preview.auto_rotate"), &g_autoRotate);
        if (ImGui::Button(LOC("esp.preview.reset_view")))
        {
            g_yaw = 0.55f;
            g_pitch = 0.12f;
            g_zoom = 3.4f;
        }
    }
} // namespace

bool EspPreview::IsOpen()
{
    return g_open && g_lastDrawn && GetTickCount64() - g_lastDrawn <= kOpenGraceMs;
}

void EspPreview::SetOpen(bool open)
{
    g_open = open;
    if (open) g_lastDrawn = GetTickCount64();
}

void EspPreview::Toggle()
{
    SetOpen(!g_open);
}

void EspPreview::SubmitLocalSkeleton(const SkeletonSnapshot &skeleton)
{
    AcquireSRWLockExclusive(&g_lock);
    g_live = skeleton;
    g_hasLive = true;
    g_liveTick = GetTickCount64();
    ReleaseSRWLockExclusive(&g_lock);
}

void EspPreview::OnGraphics(ID3D11DeviceContext *context)
{
    if (!context) return;
    AcquireSRWLockExclusive(&g_lock);
    if (g_context != context)
    {
        context->AddRef();
        FreeDevice();
        Release(g_context);
        g_context = context;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void EspPreview::Render()
{
    if (!g_open) return;
    const ULONGLONG now = GetTickCount64();
    const float dt = g_lastFrame && now > g_lastFrame ? fminf(static_cast<float>(now - g_lastFrame) / 1000.0f, 0.1f)
                                                       : 0.0f;
    ImGui::SetNextWindowSize(ImVec2(520.0f, 760.0f), ImGuiCond_FirstUseEver);
    char title[160];
    sprintf_s(title, sizeof(title), "%s###EspPreview", LOC("esp.preview.title"));
    bool open = true;
    if (ImGui::Begin(title, &open, ImGuiWindowFlags_NoCollapse))
    {
        g_lastDrawn = now;
        DrawControls();
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float w = floorf(avail.x), h = floorf(avail.y);
        if (w >= 64.0f && h >= 64.0f)
        {
            ImGui::InvisibleButton("##EspPreviewView", ImVec2(w, h));
            const ImGuiIO &io = ImGui::GetIO();
            if (ImGui::IsItemActive())
            {
                g_yaw -= io.MouseDelta.x * 0.01f;
                g_pitch += io.MouseDelta.y * 0.01f;
            } else if (g_autoRotate)
            {
                g_yaw += dt * 0.6f;
            }
            if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) g_zoom *= powf(0.88f, io.MouseWheel);
            g_pitch = fminf(fmaxf(g_pitch, -1.2f), 1.2f);
            g_zoom = fminf(fmaxf(g_zoom, 1.2f), 9.0f);
            if (g_yaw > 2.0f * kPi) g_yaw -= 2.0f * kPi;
            if (g_yaw < 0.0f) g_yaw += 2.0f * kPi;
            const ImVec2 p0 = ImGui::GetItemRectMin();

            AcquireSRWLockShared(&g_lock);
            bool live = false;
            if (g_livePose && g_hasLive && now - g_liveTick <= kLiveLifetimeMs) live = PoseLive(g_live, g_pose);
            ReleaseSRWLockShared(&g_lock);
            if (!live) DefaultPose(g_pose);

            float top = 1.7f;
            for (int i = 0; i < g_pose.jointCount; ++i)
                if (IsSkeletonJointValid(g_pose, i)) top = fmaxf(top, g_pose.joints[i].z);
            const V3 target = {0.0f, 0.0f, top * 0.5f};
            const V3 eye = {
                target.x + g_zoom * cosf(g_pitch) * sinf(g_yaw), target.y + g_zoom * cosf(g_pitch) * cosf(g_yaw),
                target.z + g_zoom * sinf(g_pitch)
            };
            float vp[16];
            ViewProjection(eye, target, w / h, vp);
            ImDrawList *dl = ImGui::GetWindowDrawList();
            bool drawn = false;
            AcquireSRWLockExclusive(&g_lock);
            drawn = SafeRenderMannequin(g_pose, vp, eye, static_cast<UINT>(w), static_cast<UINT>(h));
            if (drawn && g_srv)
                dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(g_srv))), p0,
                             ImVec2(p0.x + w, p0.y + h));
            ReleaseSRWLockExclusive(&g_lock);
            if (!drawn) dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(19, 20, 23, 255));

            // ESP overlay of the current style on the mannequin.
            const float health = static_cast<float>(g_health) / 100.0f;
            EspDraw::Subject subject = {};
            subject.skeleton = &g_pose;
            subject.head = g_pose.hasHeadHitCenter ? &g_pose.headHitCenter : &g_pose.joints[SKEL_HEAD];
            subject.hp = static_cast<float>(g_health);
            subject.hpMax = 100.0f;
            subject.health = health;
            subject.trail = UpdateTrail(health, now);
            subject.distance = g_distance;
            subject.enemy = g_enemy;
            subject.aimTarget = g_aimTarget;
            subject.fade = 1.0f;
            subject.occluded = g_occluded;
            if (isShowPlayerPosition) subject.rows[subject.rowCount++] = "XYZ 12.3  45.6  7.8";
            if (isShowPlayerNickname) subject.rows[subject.rowCount++] = "Player";
            if (isShowPlayerDogTag) subject.rows[subject.rowCount++] = "[TAG]";
            const EspDraw::Canvas canvas = {
                dl, p0.x, p0.y, w, h, vp, EspDraw::DpiScale(), static_cast<float>(now % 1000000ULL) / 1000.0f
            };
            EspDraw::DrawPlayer(canvas, g_EspStyle, EspDraw::FromMenu(), subject);

            const char *hint = (g_livePose && !live) ? LOC("esp.preview.no_pose") : LOC("esp.preview.hint");
            dl->AddText(ImVec2(p0.x + 8.0f, p0.y + h - ImGui::GetFontSize() - 6.0f), IM_COL32(150, 155, 165, 220),
                        hint);
        }
    }
    ImGui::End();
    g_lastFrame = now;
    if (!open) g_open = false;
}

void EspPreview::Shutdown()
{
    AcquireSRWLockExclusive(&g_lock);
    g_open = false;
    FreeDevice();
    Release(g_context);
    Release(g_vsCode);
    Release(g_psCode);
    ReleaseSRWLockExclusive(&g_lock);
}
