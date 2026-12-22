#include "EspScene.h"
#include "EspGeometry.h"
#include "SceneStage.h"
#include "features/common/Bones.h"
#include "memory.h"
#include "utils/DllLogger.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace
{
    using EspGeometry::Rgba;

    struct Vertex
    {
        float pos[4]; // clip space
        float color[4];
    };

    static_assert(sizeof(Vertex) == 32, "EspScene vertex layout changed");

    struct Clip
    {
        float x, y, z, w;
    };

    struct Published
    {
        uintptr_t scene;
        EspScene::Target targets[EspScene::kMaxTargets];
        unsigned count;
        EspScene::Path paths[EspScene::kMaxPaths];
        unsigned pathCount;
        EspScene::Style style;
        ULONGLONG tick;
    };

    struct AnchorRecord
    {
        uintptr_t actor;
        EspScene::Anchor anchor;
    };

    // Pixel space of the scene viewport (origin top-left, y down).
    struct Canvas
    {
        float width, height;
        float scale; // scene pixels per display pixel
    };

    constexpr unsigned kMaxVertices = 196608; // behind-wall + visible streams
    constexpr float kNearW = 0.05f;
    constexpr ULONGLONG kPublishLifetimeMs = 150, kAnchorLifetimeMs = 150, kHealthyMs = 250;

    template<class T>
    void Release(T *&p)
    {
        if (p)
        {
            p->Release();
            p = nullptr;
        }
    }

    SRWLOCK g_lifecycle = SRWLOCK_INIT, g_dataLock = SRWLOCK_INIT, g_gpuLock = SRWLOCK_INIT;
    volatile LONG g_requested = 0, g_shutdown = 0;
    volatile LONG64 g_lastFrame = 0;
    Published g_published = {};
    Published g_work = {}; // render-thread copy, guarded by g_gpuLock
    AnchorRecord g_anchors[EspScene::kMaxTargets] = {};
    AnchorRecord g_pendingAnchors[EspScene::kMaxTargets] = {};
    unsigned g_anchorCount = 0;
    ULONGLONG g_anchorTick = 0;

    ID3D11DeviceContext *g_context = nullptr;
    ID3DBlob *g_vsCode = nullptr, *g_psCode = nullptr;
    ID3D11Device *g_device = nullptr;
    ID3D11VertexShader *g_vs = nullptr;
    ID3D11PixelShader *g_ps = nullptr;
    ID3D11InputLayout *g_layout = nullptr;
    ID3D11Buffer *g_vertices = nullptr, *g_pass = nullptr;
    ID3D11BlendState *g_blend = nullptr;
    ID3D11DepthStencilState *g_noDepth = nullptr, *g_visible[2] = {}, *g_hidden[2] = {};
    ID3D11RasterizerState *g_raster = nullptr;
    ID3DDeviceContextState *g_state = nullptr;
    Vertex g_upload[kMaxVertices] = {};
    unsigned g_vertexCount = 0;
    // One pose per target: captured once, built into the behind-wall and visible streams.
    SkeletonSnapshot g_skeletons[EspScene::kMaxTargets] = {};
    bool g_skeletonReady[EspScene::kMaxTargets] = {};
    // Per target and box edge: bit k set = edge piece k is not hidden by the target's own body.
    uint32_t g_boxMask[EspScene::kMaxTargets][12] = {};
    // Cost diagnostics (ESP:PERF): QueryPerformanceCounter ticks spent per 5 s window.
    volatile LONG64 g_sceneTicks = 0, g_maskTicks = 0;
    volatile LONG g_perfFrames = 0, g_masksRun = 0, g_masksSkipped = 0;
    volatile LONG g_frames = 0, g_captured = 0, g_vertexTotal = 0, g_failures = 0, g_sceneMiss = 0, g_targetMiss = 0;
    ULONGLONG g_logTick = 0;
    // Depth diagnostics (ESP:DEPTH): which depth buffer the scene pass found.
    volatile LONG g_dsvUsed = 0, g_dsvNone = 0, g_dsvMismatch = 0, g_hiddenVerts = 0;
    volatile LONG g_rtWidth = 0, g_rtHeight = 0, g_rtSamples = 0, g_dsWidth = 0, g_dsHeight = 0, g_dsSamples = 0;
    volatile LONG g_dsFormat = 0, g_dsFlags = 0, g_reverse = -1, g_occludedMode = -1;
    // Depth-direction inputs (ESP:DEPTHDIR): game's bound depth func, matrix guess, viewport range (x1000).
    volatile LONG g_gameFunc = -1, g_matrixReverse = -1, g_viewportFlip = -1, g_vpMin = 0, g_vpMax = 0;

    constexpr char kSource[] =
            "cbuffer EspPass:register(b0){float4 tint;};"
            "struct VIn{float4 p:POSITION;float4 c:COLOR;};"
            "struct VOut{float4 p:SV_Position;float4 c:COLOR;};"
            "VOut EspVS(VIn i){VOut o;o.p=i.p;o.c=i.c;return o;}"
            "float4 EspPS(VOut i):SV_Target0{return i.c*tint;}";

    bool Finite(float value)
    {
        return value <= 3.402823466e38f && value >= -3.402823466e38f;
    }

    // ── Device objects ─────────────────────────────────────────────────────

    void FreeDevice()
    {
        Release(g_state);
        Release(g_raster);
        Release(g_hidden[1]);
        Release(g_hidden[0]);
        Release(g_visible[1]);
        Release(g_visible[0]);
        Release(g_noDepth);
        Release(g_blend);
        Release(g_pass);
        Release(g_vertices);
        Release(g_layout);
        Release(g_ps);
        Release(g_vs);
        Release(g_device);
    }

    bool Compile()
    {
        if (g_vsCode && g_psCode) return true;
        const char *entries[2] = {"EspVS", "EspPS"};
        const char *profiles[2] = {"vs_4_0", "ps_4_0"};
        ID3DBlob **outputs[2] = {&g_vsCode, &g_psCode};
        for (unsigned i = 0; i < 2; ++i)
        {
            if (*outputs[i]) continue;
            ID3DBlob *errors = nullptr;
            const HRESULT hr = D3DCompile(kSource, sizeof(kSource) - 1, "EspScene", nullptr, nullptr, entries[i],
                                          profiles[i], D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, outputs[i], &errors);
            if (FAILED(hr) || !*outputs[i])
            {
                if (errors && errors->GetBufferPointer())
                    DllLogger::Log("ESP:SCENE", static_cast<const char *>(errors->GetBufferPointer()));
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

    bool CreateDevice(ID3D11Device *d)
    {
        if (!g_vsCode || !g_psCode) return false;
        HRESULT hr = d->CreateVertexShader(g_vsCode->GetBufferPointer(), g_vsCode->GetBufferSize(), nullptr, &g_vs);
        if (SUCCEEDED(hr))
            hr = d->CreatePixelShader(g_psCode->GetBufferPointer(), g_psCode->GetBufferSize(), nullptr, &g_ps);
        const D3D11_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (SUCCEEDED(hr))
            hr = d->CreateInputLayout(layout, 2, g_vsCode->GetBufferPointer(), g_vsCode->GetBufferSize(), &g_layout);
        D3D11_BUFFER_DESC desc = {};
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        desc.ByteWidth = sizeof(Vertex) * kMaxVertices;
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, nullptr, &g_vertices);
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        desc.ByteWidth = 16;
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&desc, nullptr, &g_pass);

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
        if (SUCCEEDED(hr)) hr = d->CreateBlendState(&blend, &g_blend);

        D3D11_DEPTH_STENCIL_DESC z = {};
        z.DepthEnable = FALSE;
        z.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        z.DepthFunc = D3D11_COMPARISON_ALWAYS;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_noDepth);
        z.DepthEnable = TRUE;
        z.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_visible[0]);
        z.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_visible[1]);
        z.DepthFunc = D3D11_COMPARISON_GREATER;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_hidden[0]);
        z.DepthFunc = D3D11_COMPARISON_LESS;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &g_hidden[1]);

        D3D11_RASTERIZER_DESC raster = {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        if (SUCCEEDED(hr)) hr = d->CreateRasterizerState(&raster, &g_raster);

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

    bool EnsureDevice(ID3D11DeviceContext *c)
    {
        ID3D11Device *device = nullptr;
        c->GetDevice(&device);
        if (!device) return false;
        if (g_device != device) FreeDevice();
        const bool ready = g_device || CreateDevice(device);
        device->Release();
        return ready;
    }

    bool Upload(ID3D11DeviceContext *c, ID3D11Buffer *buffer, const void *data, SIZE_T bytes)
    {
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(c->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        memcpy(mapped.pData, data, bytes);
        c->Unmap(buffer, 0);
        return true;
    }

    bool TextureSize(ID3D11View *view, UINT &width, UINT &height, UINT &samples)
    {
        ID3D11Resource *resource = nullptr;
        view->GetResource(&resource);
        if (!resource) return false;
        ID3D11Texture2D *texture = nullptr;
        const HRESULT hr = resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&texture));
        resource->Release();
        if (FAILED(hr) || !texture) return false;
        D3D11_TEXTURE2D_DESC desc = {};
        texture->GetDesc(&desc);
        texture->Release();
        width = desc.Width;
        height = desc.Height;
        samples = desc.SampleDesc.Count;
        return width && height;
    }

    // ── Camera of the pass ─────────────────────────────────────────────────

    // SceneRoot+0x228 = camera being rendered; camera+0x304 = row-vector view-projection
    // (clip = [x y z 1] * M), the same matrix the overlay ESP reads; camera+0x148 = owner scene.
    bool ReadSceneMatrix(uintptr_t scene, float (&m)[16])
    {
        uintptr_t camera = 0, owner = 0;
        if (!Memory::SafeReadPtr(scene + 0x228, camera) || !camera) return false;
        float verify[16];
        if (Memory::ReadMemoryBlock(camera + 0x304, m, sizeof(m)) != sizeof(m) ||
            Memory::ReadMemoryBlock(camera + 0x304, verify, sizeof(verify)) != sizeof(verify))
            return false;
        for (unsigned i = 0; i < 16; ++i)
            if (!Finite(m[i]) || m[i] != verify[i]) return false;
        return Memory::SafeReadPtr(camera + 0x148, owner) && owner == scene;
    }

    Clip Project(const float (&m)[16], const float (&p)[3])
    {
        return {
            p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12],
            p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13],
            p[0] * m[2] + p[1] * m[6] + p[2] * m[10] + m[14],
            p[0] * m[3] + p[1] * m[7] + p[2] * m[11] + m[15]
        };
    }

    // Perspective depth is clip.z = A * clip.w + B. B > 0 means near maps to 1 (reversed-Z).
    bool ReverseDepth(const float (&m)[16])
    {
        const float origin[3] = {0.0f, 0.0f, 0.0f};
        const float axes[3][3] = {{1000.0f, 0.0f, 0.0f}, {0.0f, 1000.0f, 0.0f}, {0.0f, 0.0f, 1000.0f}};
        const Clip o = Project(m, origin);
        Clip distant = o;
        float best = 0.0f;
        for (const auto &axis: axes)
        {
            const Clip p = Project(m, axis);
            const float d = fabsf(p.w - o.w);
            if (d > best)
            {
                best = d;
                distant = p;
            }
        }
        if (!(best > 1e-3f)) return false;
        const float a = (distant.z - o.z) / (distant.w - o.w);
        const float b = o.z - a * o.w;
        return b > 0.0f;
    }

    Clip Lerp(const Clip &a, const Clip &b, float t)
    {
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
    }

    // ── Geometry builder (clip-space triangles) ────────────────────────────

    bool ClipToPixel(const Canvas &c, const Clip &p, float &px, float &py)
    {
        if (!(p.w >= kNearW)) return false;
        px = (p.x / p.w * 0.5f + 0.5f) * c.width;
        py = (0.5f - p.y / p.w * 0.5f) * c.height;
        return Finite(px) && Finite(py);
    }

    // Pixel position placed at the depth of clip point `depth`.
    void AtDepth(const Canvas &c, float px, float py, const Clip &depth, float (&out)[4])
    {
        const float nx = px / c.width * 2.0f - 1.0f, ny = 1.0f - py / c.height * 2.0f;
        out[0] = nx * depth.w;
        out[1] = ny * depth.w;
        out[2] = depth.z;
        out[3] = depth.w;
    }

    void Emit(const float (&p)[4], const Rgba &color)
    {
        if (g_vertexCount >= kMaxVertices) return;
        Vertex &v = g_upload[g_vertexCount++];
        for (unsigned i = 0; i < 4; ++i) v.pos[i] = p[i];
        v.color[0] = color.r;
        v.color[1] = color.g;
        v.color[2] = color.b;
        v.color[3] = color.a;
    }

    // Four corners in perimeter order -> two triangles.
    void Quad(const float (&v)[4][4], const Rgba (&colors)[4])
    {
        if (g_vertexCount + 6 > kMaxVertices) return;
        static const int order[6] = {0, 1, 2, 0, 2, 3};
        for (const int i: order) Emit(v[i], colors[i]);
    }

    // Screen-space line `thickness` pixels wide between two clip points. Depth follows the
    // endpoints, or is `*flat` for the whole line when flat is given.
    void Line(const Canvas &c, Clip a, Clip b, float thickness, const Rgba &color, const Clip *flat = nullptr)
    {
        if (!(thickness > 0.0f) || !(color.a > 0.0f)) return;
        if (a.w < kNearW && b.w < kNearW) return;
        if (a.w < kNearW || b.w < kNearW)
        {
            const float t = (kNearW - a.w) / (b.w - a.w);
            Clip cut = Lerp(a, b, t);
            cut.w = kNearW;
            if (a.w < kNearW) a = cut;
            else b = cut;
        }
        float ax, ay, bx, by;
        if (!ClipToPixel(c, a, ax, ay) || !ClipToPixel(c, b, bx, by)) return;
        float dx = bx - ax, dy = by - ay;
        const float length = sqrtf(dx * dx + dy * dy);
        if (!Finite(length) || !(length > 0.25f)) return;
        dx /= length;
        dy /= length;
        const float h = thickness * 0.5f;
        float v[4][4];
        const Clip &da = flat ? *flat : a, &db = flat ? *flat : b;
        AtDepth(c, ax - dx * h - dy * h, ay - dy * h + dx * h, da, v[0]);
        AtDepth(c, ax - dx * h + dy * h, ay - dy * h - dx * h, da, v[1]);
        AtDepth(c, bx + dx * h + dy * h, by + dy * h - dx * h, db, v[2]);
        AtDepth(c, bx + dx * h - dy * h, by + dy * h + dx * h, db, v[3]);
        const Rgba colors[4] = {color, color, color, color};
        Quad(v, colors);
    }

    // Axis-aligned pixel rectangle at one depth. Corner colours: top-left, top-right,
    // bottom-right, bottom-left.
    void Rect4(const Canvas &c, float x0, float y0, float x1, float y1, const Clip &depth, const Rgba (&colors)[4])
    {
        if (!(x1 > x0) || !(y1 > y0)) return;
        float v[4][4];
        AtDepth(c, x0, y0, depth, v[0]);
        AtDepth(c, x1, y0, depth, v[1]);
        AtDepth(c, x1, y1, depth, v[2]);
        AtDepth(c, x0, y1, depth, v[3]);
        Quad(v, colors);
    }

    void Rect(const Canvas &c, float x0, float y0, float x1, float y1, const Clip &depth, const Rgba &top,
              const Rgba &bottom)
    {
        const Rgba colors[4] = {top, top, bottom, bottom};
        Rect4(c, x0, y0, x1, y1, depth, colors);
    }

    // Annulus (inner >= 0); inner == 0 gives a filled disc.
    void Ring(const Canvas &c, float cx, float cy, float inner, float outer, int segments, const Clip &depth,
              const Rgba &color)
    {
        if (!(outer > inner) || !(color.a > 0.0f)) return;
        if (inner < 0.0f) inner = 0.0f;
        const Rgba colors[4] = {color, color, color, color};
        for (int i = 0; i < segments; ++i)
        {
            const float a0 = 6.2831853f * static_cast<float>(i) / static_cast<float>(segments);
            const float a1 = 6.2831853f * static_cast<float>(i + 1) / static_cast<float>(segments);
            const float cos0 = cosf(a0), sin0 = sinf(a0), cos1 = cosf(a1), sin1 = sinf(a1);
            float v[4][4];
            AtDepth(c, cx + cos0 * outer, cy + sin0 * outer, depth, v[0]);
            AtDepth(c, cx + cos1 * outer, cy + sin1 * outer, depth, v[1]);
            AtDepth(c, cx + cos1 * inner, cy + sin1 * inner, depth, v[2]);
            AtDepth(c, cx + cos0 * inner, cy + sin0 * inner, depth, v[3]);
            Quad(v, colors);
        }
    }

    Rgba Color4(const float (&c)[4])
    {
        return {c[0], c[1], c[2], c[3]};
    }

    // Colours of one build: the visible pass uses the target's colours; the behind-wall
    // pass optionally replaces box and skeleton colours with the style's hidden colours.
    struct Paint
    {
        Rgba box, bone, joint, head;
        bool box2D, box3D, corner, skeleton, joints, headCircle, health;
    };

    Paint MakePaint(const EspScene::Target &t, const EspStyleConfig::Settings &s, bool hidden)
    {
        Paint p = {};
        p.box = Color4(t.boxColor);
        p.bone = Color4(t.boneColor);
        p.joint = Color4(t.jointColor);
        p.head = Color4(t.headColor);
        p.box3D = (t.flags & EspScene::FlagBox3D) != 0;
        p.box2D = (t.flags & EspScene::FlagBox) != 0 && !p.box3D;
        p.corner = (t.flags & EspScene::FlagCorner) != 0;
        p.skeleton = (t.flags & EspScene::FlagSkeleton) != 0;
        p.joints = (t.flags & EspScene::FlagJoints) != 0;
        p.headCircle = (t.flags & EspScene::FlagHead) != 0;
        p.health = (t.flags & EspScene::FlagHealth) != 0;
        if (!hidden) return p;
        if (!s.wallBox) p.box2D = p.box3D = false;
        if (!s.wallSkeleton) p.skeleton = p.joints = p.headCircle = false;
        if (!s.wallHealth) p.health = false;
        if (s.occludedColors)
        {
            const Rgba box = EspGeometry::FromInts(s.boxHiddenColor);
            const Rgba bones = EspGeometry::FromInts(s.skeletonHiddenColor);
            p.box = {box.r, box.g, box.b, box.a * p.box.a};
            p.bone = {bones.r, bones.g, bones.b, bones.a * p.bone.a};
            p.joint = {bones.r, bones.g, bones.b, bones.a * p.joint.a};
            p.head = {bones.r, bones.g, bones.b, bones.a * p.head.a};
        }
        return p;
    }

    float LineScaleOf(const Canvas &c, const EspScene::Target &t, const EspScene::Style &style)
    {
        return EspGeometry::LineScale(style.settings, style.dpiScale, c.scale, (t.flags & EspScene::FlagAim) != 0);
    }

    // Same look as the overlay skeleton: black outline, bone lines, joint dots, head circle.
    void BuildSkeleton(const Canvas &c, const EspScene::Target &t, const EspScene::Style &style, const Paint &paint,
                       const SkeletonSnapshot &s, const float (&m)[16])
    {
        if (!paint.skeleton && !paint.joints && !paint.headCircle) return;
        const EspStyleConfig::Settings &st = style.settings;
        Clip points[SKELETON_JOINT_CAPACITY] = {};
        bool valid[SKELETON_JOINT_CAPACITY] = {}, used[SKELETON_JOINT_CAPACITY] = {};
        const int count = s.jointCount;
        if (count <= 0 || count > SKELETON_JOINT_CAPACITY) return;
        for (int i = 0; i < count; ++i)
        {
            if (!IsSkeletonJointValid(s, i)) continue;
            const float p[3] = {s.joints[i].x, s.joints[i].y, s.joints[i].z};
            if (!Finite(p[0]) || !Finite(p[1]) || !Finite(p[2])) continue;
            points[i] = Project(m, p);
            valid[i] = true;
        }
        const float scale = LineScaleOf(c, t, style);
        float span = -1.0f;
        float hx, hy, px, py;
        if (SKEL_HEAD < count && SKEL_PELVIS < count && valid[SKEL_HEAD] && valid[SKEL_PELVIS] &&
            ClipToPixel(c, points[SKEL_HEAD], hx, hy) && ClipToPixel(c, points[SKEL_PELVIS], px, py))
            span = sqrtf((hx - px) * (hx - px) + (hy - py) * (hy - py));
        const EspGeometry::SkeletonMetrics size = EspGeometry::SkeletonSizes(st, span, scale);
        const float fade = EspGeometry::SkeletonAlpha(st, t.distance) * t.alpha;
        const Rgba bone = EspGeometry::Scaled(paint.bone, fade);
        const Rgba joint = EspGeometry::Scaled(paint.joint, fade);
        const Rgba head = EspGeometry::Scaled(paint.head, fade);
        const Rgba outline = {0.0f, 0.0f, 0.0f, fade};
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < count; ++i)
            {
                const int parent = s.parents[i];
                if (parent == i || parent < 0 || parent >= count || !valid[i] || !valid[parent]) continue;
                used[i] = used[parent] = true;
                if (!paint.skeleton) continue;
                if (pass == 0)
                {
                    if (size.outline > 0.0f) Line(c, points[parent], points[i], size.bone + size.outline, outline);
                } else
                {
                    Line(c, points[parent], points[i], size.bone, bone);
                }
            }
        if (paint.joints)
            for (int i = 0; i < count; ++i)
            {
                float x, y;
                if (!used[i] || !ClipToPixel(c, points[i], x, y)) continue;
                const float r = size.joint;
                if (st.jointShape == 1) Rect(c, x - r, y - r, x + r, y + r, points[i], joint, joint);
                else Ring(c, x, y, 0.0f, r, 10, points[i], joint);
            }
        if (!paint.headCircle || !s.hasHeadHitCenter || SKEL_HEAD >= count || !valid[SKEL_HEAD]) return;
        const float headPoint[3] = {s.headHitCenter.x, s.headHitCenter.y, s.headHitCenter.z};
        const Clip center = Project(m, headPoint);
        float x, y;
        if (!ClipToPixel(c, center, x, y)) return;
        // Same 0.14 world-unit billboard radius as the overlay head circle.
        double upX = m[1], upY = m[5], upZ = m[9];
        const double depthX = m[3], depthY = m[7], depthZ = m[11];
        const double depthLength2 = depthX * depthX + depthY * depthY + depthZ * depthZ;
        if (depthLength2 > 0.0)
        {
            const double parallel = (upX * depthX + upY * depthY + upZ * depthZ) / depthLength2;
            upX -= parallel * depthX;
            upY -= parallel * depthY;
            upZ -= parallel * depthZ;
        }
        const float radius = static_cast<float>(0.14 * sqrt(upX * upX + upY * upY + upZ * upZ) *
                                                (0.5 * c.height) / center.w) * size.headScale;
        if (!Finite(radius) || !(radius > 0.5f) || radius > c.width + c.height) return;
        const float ring = size.headThickness > 0.0f ? size.headThickness : fminf(size.bone, radius * 0.25f);
        const float edge = size.outline > 0.0f ? fminf(size.outline, radius * 0.2f) : 0.0f;
        if (st.headFilled)
        {
            if (edge > 0.0f) Ring(c, x, y, 0.0f, radius + edge, 24, center, outline);
            Ring(c, x, y, 0.0f, radius, 24, center, head);
            return;
        }
        if (edge > 0.0f) Ring(c, x, y, radius - (ring + edge) * 0.5f, radius + (ring + edge) * 0.5f, 24, center, outline);
        Ring(c, x, y, radius - ring * 0.5f, radius + ring * 0.5f, 24, center, head);
    }

    // ── Self-occlusion of the 3D box ───────────────────────────────────────
    // Each box edge is split into kEdgePieces pieces. A piece is dropped when the sight line from
    // the camera to its midpoint passes through the target's own body, approximated by capsules
    // around its skeleton bones. Walls are not involved (they keep the depth-buffer streams).
    constexpr int kEdgePieces = 24;
    constexpr uint32_t kAllPieces = (1u << kEdgePieces) - 1u;
    constexpr unsigned kMaxCapsules = 48;

    struct Capsule
    {
        float a[3];
        float b[3];
        float radius;
        float mid[3]; // (a + b) / 2
        float reach2; // (|b - a| / 2 + radius)^2: nothing of the capsule is farther than this from mid
    };

    float Dot3(const float *u, const float *v)
    {
        return u[0] * v[0] + u[1] * v[1] + u[2] * v[2];
    }

    float Clamp01(float x)
    {
        return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    }

    // Squared distance from point p to segment s0-s1.
    float PointSegmentDistance2(const float *p, const float *s0, const float *s1)
    {
        const float d[3] = {s1[0] - s0[0], s1[1] - s0[1], s1[2] - s0[2]};
        const float w[3] = {p[0] - s0[0], p[1] - s0[1], p[2] - s0[2]};
        const float dd = Dot3(d, d);
        const float t = dd > 1e-8f ? Clamp01(Dot3(w, d) / dd) : 0.0f;
        const float x = w[0] - d[0] * t, y = w[1] - d[1] * t, z = w[2] - d[2] * t;
        return x * x + y * y + z * z;
    }

    // Squared distance between segments p0-p1 and q0-q1 (Ericson, Real-Time Collision Detection 5.1.9).
    float SegmentDistance2(const float *p0, const float *p1, const float *q0, const float *q1)
    {
        const float d1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
        const float d2[3] = {q1[0] - q0[0], q1[1] - q0[1], q1[2] - q0[2]};
        const float r[3] = {p0[0] - q0[0], p0[1] - q0[1], p0[2] - q0[2]};
        const float a = Dot3(d1, d1), e = Dot3(d2, d2), f = Dot3(d2, r);
        constexpr float eps = 1e-8f;
        float s = 0.0f, t = 0.0f;
        if (a <= eps && e <= eps)
        {
            s = t = 0.0f;
        } else if (a <= eps)
        {
            s = 0.0f;
            t = Clamp01(f / e);
        } else
        {
            const float c = Dot3(d1, r);
            if (e <= eps)
            {
                t = 0.0f;
                s = Clamp01(-c / a);
            } else
            {
                const float b = Dot3(d1, d2);
                const float denom = a * e - b * b;
                s = denom > eps ? Clamp01((b * f - c * e) / denom) : 0.0f;
                t = (b * s + f) / e;
                if (t < 0.0f)
                {
                    t = 0.0f;
                    s = Clamp01(-c / a);
                } else if (t > 1.0f)
                {
                    t = 1.0f;
                    s = Clamp01((b - c) / a);
                }
            }
        }
        const float dx = (p0[0] + d1[0] * s) - (q0[0] + d2[0] * t);
        const float dy = (p0[1] + d1[1] * s) - (q0[1] + d2[1] * t);
        const float dz = (p0[2] + d1[2] * s) - (q0[2] + d2[2] * t);
        return dx * dx + dy * dy + dz * dz;
    }

    // Camera position: the world point that projects to clip x = y = w = 0 (row-vector matrix,
    // same layout as Project).
    bool CameraPosition(const float (&m)[16], float (&eye)[3])
    {
        const double a[3][3] = {
            {m[0], m[4], m[8]},
            {m[1], m[5], m[9]},
            {m[3], m[7], m[11]}
        };
        const double r[3] = {-static_cast<double>(m[12]), -static_cast<double>(m[13]), -static_cast<double>(m[15])};
        const auto det3 = [](const double (&q)[3][3])
        {
            return q[0][0] * (q[1][1] * q[2][2] - q[1][2] * q[2][1]) -
                   q[0][1] * (q[1][0] * q[2][2] - q[1][2] * q[2][0]) +
                   q[0][2] * (q[1][0] * q[2][1] - q[1][1] * q[2][0]);
        };
        const double d = det3(a);
        if (!(fabs(d) > 1e-12)) return false;
        for (int col = 0; col < 3; ++col)
        {
            double q[3][3];
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j) q[i][j] = j == col ? r[i] : a[i][j];
            eye[col] = static_cast<float>(det3(q) / d);
        }
        return Finite(eye[0]) && Finite(eye[1]) && Finite(eye[2]);
    }

    // Capsule radius of the bone that starts at joint `bone`, as a fraction of body height h.
    float BoneRadius(int bone, float h)
    {
        switch (bone)
        {
            case SKEL_HEAD: return 0.05f * h;
            case SKEL_NECK:
            case SKEL_SPINE1:
            case SKEL_SPINE:
            case SKEL_PELVIS: return 0.075f * h;
            case SKEL_L_CLAVICLE:
            case SKEL_R_CLAVICLE: return 0.045f * h;
            case SKEL_L_UPPERARM:
            case SKEL_R_UPPERARM: return 0.032f * h;
            case SKEL_L_FOREARM:
            case SKEL_R_FOREARM: return 0.026f * h;
            case SKEL_L_THIGH:
            case SKEL_R_THIGH: return 0.05f * h;
            case SKEL_L_CALF:
            case SKEL_R_CALF: return 0.038f * h;
            case SKEL_L_FOOT:
            case SKEL_R_FOOT:
            case SKEL_L_TOE:
            case SKEL_R_TOE: return 0.03f * h;
            default: return 0.02f * h; // hands and extra joints
        }
    }

    // Body capsules: one per valid joint -> parent link (radius by the parent joint), a torso
    // capsule pelvis -> neck (or spine1) and a head sphere. Returns the count.
    unsigned BuildBodyCapsules(const SkeletonSnapshot &s, Capsule (&out)[kMaxCapsules])
    {
        float zMin = 1e30f, zMax = -1e30f;
        int valid = 0;
        for (int i = 0; i < s.jointCount && i < SKELETON_JOINT_CAPACITY; ++i)
        {
            if (!IsSkeletonJointValid(s, i) || !Finite(s.joints[i].z)) continue;
            zMin = fminf(zMin, s.joints[i].z);
            zMax = fmaxf(zMax, s.joints[i].z);
            ++valid;
        }
        if (valid < 4) return 0;
        float h = zMax - zMin;
        if (!(h >= 0.5f)) h = 0.5f;
        if (h > 2.5f) h = 2.5f;
        unsigned n = 0;
        const auto add = [&](const SkeletonJoint &a, const SkeletonJoint &b, float radius)
        {
            if (n >= kMaxCapsules || !Finite(a.x) || !Finite(a.y) || !Finite(a.z) || !Finite(b.x) ||
                !Finite(b.y) || !Finite(b.z))
                return;
            Capsule &c = out[n++];
            c.a[0] = a.x;
            c.a[1] = a.y;
            c.a[2] = a.z;
            c.b[0] = b.x;
            c.b[1] = b.y;
            c.b[2] = b.z;
            c.radius = radius;
            c.mid[0] = (a.x + b.x) * 0.5f;
            c.mid[1] = (a.y + b.y) * 0.5f;
            c.mid[2] = (a.z + b.z) * 0.5f;
            const float hx = (b.x - a.x) * 0.5f, hy = (b.y - a.y) * 0.5f, hz = (b.z - a.z) * 0.5f;
            const float reach = sqrtf(hx * hx + hy * hy + hz * hz) + radius;
            c.reach2 = reach * reach;
        };
        for (int i = 0; i < s.jointCount && i < SKELETON_JOINT_CAPACITY; ++i)
        {
            const int p = s.parents[i];
            // Main animation joints only: extra joints (fingers, props) add cost, not coverage.
            if (i >= SKEL_JOINT_COUNT || p >= SKEL_JOINT_COUNT || !IsSkeletonJointValid(s, i) ||
                !IsSkeletonJointValid(s, p))
                continue;
            const SkeletonJoint &a = s.joints[p], &b = s.joints[i];
            const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
            const float length2 = dx * dx + dy * dy + dz * dz;
            if (!(length2 > 1e-6f && length2 < 9.0f)) continue;
            add(a, b, BoneRadius(p, h));
        }
        if (IsSkeletonJointValid(s, SKEL_PELVIS))
        {
            const int top = IsSkeletonJointValid(s, SKEL_NECK) ? SKEL_NECK
                            : IsSkeletonJointValid(s, SKEL_SPINE1) ? SKEL_SPINE1 : -1;
            if (top >= 0) add(s.joints[SKEL_PELVIS], s.joints[top], 0.085f * h);
        }
        if (s.hasHeadHitCenter) add(s.headHitCenter, s.headHitCenter, 0.065f * h);
        else if (IsSkeletonJointValid(s, SKEL_HEAD)) add(s.joints[SKEL_HEAD], s.joints[SKEL_HEAD], 0.065f * h);
        return n;
    }

    // True when the sight line from eye to point, stopped 3 cm short of the point, passes
    // through one of the capsules. center/bound2: a sphere around all capsules; sight lines that
    // miss it, or miss a capsule's own sphere, skip the exact test.
    bool HiddenByBody(const float (&eye)[3], const float (&point)[3], const Capsule *caps, unsigned n,
                      const float (&center)[3], float bound2)
    {
        const float d[3] = {point[0] - eye[0], point[1] - eye[1], point[2] - eye[2]};
        const float length = sqrtf(Dot3(d, d));
        if (!Finite(length) || !(length > 0.05f)) return false;
        const float k = (length - 0.03f) / length;
        const float end[3] = {eye[0] + d[0] * k, eye[1] + d[1] * k, eye[2] + d[2] * k};
        if (PointSegmentDistance2(center, eye, end) > bound2) return false;
        for (unsigned i = 0; i < n; ++i)
        {
            if (PointSegmentDistance2(caps[i].mid, eye, end) > caps[i].reach2) continue;
            if (SegmentDistance2(eye, end, caps[i].a, caps[i].b) < caps[i].radius * caps[i].radius) return true;
        }
        return false;
    }

    // Fills mask[e] for the 12 box edges (EspGeometry::kBoxEdges order). Everything stays
    // visible when the camera, the box or the capsules are unavailable, and for boxes that are
    // partly behind the camera, fully off screen or under 24 display pixels tall (the effect
    // would not be visible there). Returns true when the capsule test actually ran.
    bool ComputeBoxMask(const Canvas &c, const float (&m)[16], const SkeletonSnapshot &s,
                        const EspStyleConfig::Settings &st, bool haveEye, const float (&eye)[3],
                        uint32_t (&mask)[12])
    {
        for (auto &v: mask) v = kAllPieces;
        if (!haveEye) return false;
        EspGeometry::OrientedBox box = {};
        if (!EspGeometry::FitBox(s, st.boxPadding / 100.0f, st.boxHeadroom / 100.0f, box)) return false;
        float world[8][3];
        EspGeometry::BoxCorners(box, world);
        float left = 1e30f, top = 1e30f, right = -1e30f, bottom = -1e30f;
        for (int i = 0; i < 8; ++i)
        {
            float x, y;
            if (!ClipToPixel(c, Project(m, world[i]), x, y)) return false;
            left = fminf(left, x);
            right = fmaxf(right, x);
            top = fminf(top, y);
            bottom = fmaxf(bottom, y);
        }
        if (right < 0.0f || left > c.width || bottom < 0.0f || top > c.height) return false;
        if (bottom - top < 24.0f * c.scale) return false;
        static Capsule caps[kMaxCapsules]; // render thread only (called under g_gpuLock)
        const unsigned n = BuildBodyCapsules(s, caps);
        if (!n) return false;
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        for (unsigned i = 0; i < n; ++i)
            for (int j = 0; j < 3; ++j)
            {
                lo[j] = fminf(lo[j], fminf(caps[i].a[j], caps[i].b[j]) - caps[i].radius);
                hi[j] = fmaxf(hi[j], fmaxf(caps[i].a[j], caps[i].b[j]) + caps[i].radius);
            }
        const float center[3] = {(lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f};
        const float half[3] = {(hi[0] - lo[0]) * 0.5f, (hi[1] - lo[1]) * 0.5f, (hi[2] - lo[2]) * 0.5f};
        const float bound2 = Dot3(half, half); // sphere through the AABB corners contains every capsule
        for (int e = 0; e < 12; ++e)
        {
            const float *a = world[EspGeometry::kBoxEdges[e][0]];
            const float *b = world[EspGeometry::kBoxEdges[e][1]];
            uint32_t bits = 0;
            for (int k = 0; k < kEdgePieces; ++k)
            {
                const float t = (static_cast<float>(k) + 0.5f) / static_cast<float>(kEdgePieces);
                const float p[3] = {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t};
                if (!HiddenByBody(eye, p, caps, n, center, bound2)) bits |= 1u << k;
            }
            mask[e] = bits;
        }
        return true;
    }

    // flat: when given, every edge is drawn at that depth (behind-wall stream, see BuildTarget).
    // mask: per edge, the pieces not hidden by the target's own body (see ComputeBoxMask); only
    // runs of visible pieces are drawn.
    void BuildBox3D(const Canvas &c, const Clip (&corners)[8], const Rgba &color, bool corner, float ratio,
                    const EspStyleConfig::Settings &s, float scale, const Clip *flat, const uint32_t (&mask)[12])
    {
        const float th = s.box3dThickness / 10.0f * scale;
        const float extra = s.outline ? s.outlineThickness / 10.0f * scale : 0.0f;
        const Rgba outline = {0.0f, 0.0f, 0.0f, s.outlineAlpha / 255.0f * color.a};
        const float t0 = fminf(fmaxf(ratio, 0.05f), 0.5f);
        int first = 0, edges = 12;
        EspGeometry::BoxEdgeRange(s.box3dFaces, first, edges);
        const float pieces = static_cast<float>(kEdgePieces);
        for (int pass = 0; pass < 2; ++pass)
        {
            if (pass == 0 && !(extra > 0.0f)) continue;
            const Rgba &col = pass ? color : outline;
            const float width = pass ? th : th + extra;
            for (int e = first; e < first + edges; ++e)
            {
                const Clip &a = corners[EspGeometry::kBoxEdges[e][0]], &b = corners[EspGeometry::kBoxEdges[e][1]];
                const uint32_t bits = mask[e];
                // Corner style draws [0, t0] and [1 - t0, 1] of each edge; full style draws [0, 1].
                const float ranges[2][2] = {{0.0f, corner ? t0 : 1.0f}, {1.0f - t0, 1.0f}};
                const int rangeCount = corner ? 2 : 1;
                for (int r = 0; r < rangeCount; ++r)
                {
                    const float r0 = ranges[r][0], r1 = ranges[r][1];
                    int k = 0;
                    while (k < kEdgePieces)
                    {
                        const float k0 = static_cast<float>(k) / pieces, k1 = static_cast<float>(k + 1) / pieces;
                        if (k1 <= r0 || k0 >= r1 || !(bits & (1u << k)))
                        {
                            ++k;
                            continue;
                        }
                        int end = k;
                        while (end + 1 < kEdgePieces && (bits & (1u << (end + 1))) &&
                               static_cast<float>(end + 1) / pieces < r1)
                            ++end;
                        const float ts = fmaxf(r0, k0);
                        const float te = fminf(r1, static_cast<float>(end + 1) / pieces);
                        if (te > ts) Line(c, Lerp(a, b, ts), Lerp(a, b, te), width, col, flat);
                        k = end + 1;
                    }
                }
            }
        }
    }

    void BuildBox2D(const Canvas &c, float l, float t, float r, float b, const Clip &depth, const Rgba &color,
                    bool corner, float ratio, const EspStyleConfig::Settings &s, float scale, float alpha)
    {
        if (s.boxFill)
        {
            const Rgba top = EspGeometry::Scaled(EspGeometry::FromInts(s.fillColor), alpha);
            const Rgba bottom = s.fillGradient ? EspGeometry::Scaled(EspGeometry::FromInts(s.fillColor2), alpha) : top;
            Rect(c, l, t, r, b, depth, top, bottom);
        }
        const float th = s.boxThickness / 10.0f * scale;
        const float extra = s.outline ? s.outlineThickness / 10.0f * scale : 0.0f;
        const Rgba outline = {0.0f, 0.0f, 0.0f, s.outlineAlpha / 255.0f * color.a};
        const float k = fminf(fmaxf(ratio, 0.05f), 0.5f);
        const float cl = (r - l) * k, ch = (b - t) * k;
        for (int pass = 0; pass < 2; ++pass)
        {
            if (pass == 0 && !(extra > 0.0f)) continue;
            const Rgba &col = pass ? color : outline;
            const float h = (pass ? th : th + extra) * 0.5f;
            if (!corner)
            {
                Rect(c, l - h, t - h, r + h, t + h, depth, col, col); // top
                Rect(c, l - h, b - h, r + h, b + h, depth, col, col); // bottom
                Rect(c, l - h, t + h, l + h, b - h, depth, col, col); // left
                Rect(c, r - h, t + h, r + h, b - h, depth, col, col); // right
                continue;
            }
            Rect(c, l - h, t - h, l + cl + h, t + h, depth, col, col);
            Rect(c, l - h, t + h, l + h, t + ch + h, depth, col, col);
            Rect(c, r - cl - h, t - h, r + h, t + h, depth, col, col);
            Rect(c, r - h, t + h, r + h, t + ch + h, depth, col, col);
            Rect(c, l - h, b - h, l + cl + h, b + h, depth, col, col);
            Rect(c, l - h, b - ch - h, l + h, b - h, depth, col, col);
            Rect(c, r - cl - h, b - h, r + h, b + h, depth, col, col);
            Rect(c, r - h, b - ch - h, r + h, b - h, depth, col, col);
        }
    }

    // Builds one target into the current vertex stream. hidden = behind-wall stream.
    // Returns true and fills `anchor` (render-target normalised) when the whole box is in
    // front of the camera (visible stream only).
    bool BuildTarget(const Canvas &c, const EspScene::Target &t, const EspScene::Style &style, bool hidden,
                     const SkeletonSnapshot &s, const float (&m)[16], float seconds, float originX, float originY,
                     float targetWidth, float targetHeight, const uint32_t (&boxMask)[12],
                     EspScene::Anchor &anchor)
    {
        const EspStyleConfig::Settings &st = style.settings;
        EspGeometry::OrientedBox box = {};
        if (!EspGeometry::FitBox(s, st.boxPadding / 100.0f, st.boxHeadroom / 100.0f, box)) return false;
        float world[8][3];
        EspGeometry::BoxCorners(box, world);
        Clip corners[8];
        bool front = true;
        int nearest = 0;
        for (int i = 0; i < 8; ++i)
        {
            corners[i] = Project(m, world[i]);
            if (!(corners[i].w >= kNearW)) front = false;
            if (corners[i].w < corners[nearest].w) nearest = i;
        }
        const Paint paint = MakePaint(t, st, hidden);
        const float scale = LineScaleOf(c, t, style);
        const Rgba boxColor = EspGeometry::Scaled(paint.box, t.alpha);
        BuildSkeleton(c, t, style, paint, s, m);
        // Behind-wall stream: the whole 3D box sits at the depth of its nearest corner, so it only
        // shows where something is in front of the entire box (a wall) and never where the
        // target's own body, which is inside the box, covers a back edge.
        const Clip *flat = hidden && front ? &corners[nearest] : nullptr;
        if (paint.box3D) BuildBox3D(c, corners, boxColor, paint.corner, style.cornerRatio, st, scale, flat, boxMask);
        if (!front) return false;
        float l = 1e30f, top = 1e30f, r = -1e30f, b = -1e30f;
        for (int i = 0; i < 8; ++i)
        {
            float x, y;
            if (!ClipToPixel(c, corners[i], x, y)) return false;
            l = fminf(l, x);
            r = fmaxf(r, x);
            top = fminf(top, y);
            b = fmaxf(b, y);
        }
        if (!(r > l) || !(b > top)) return false;
        // 2D elements sit at the depth of the box corner nearest to the camera.
        const Clip &depth = corners[nearest];
        if (paint.box2D) BuildBox2D(c, l, top, r, b, depth, boxColor, paint.corner, style.cornerRatio, st, scale, t.alpha);
        if (paint.health)
        {
            const EspGeometry::BarLayout layout = EspGeometry::PlaceHealthBar(st, l, top, r, b, style.healthBarWidth,
                                                                              c.scale);
            EspGeometry::BarRect rects[EspGeometry::kMaxBarRects];
            const unsigned n = EspGeometry::BuildHealthBar(st, layout, t.health, t.trail, Color4(t.teamColor), t.alpha,
                                                           seconds, c.scale, rects);
            for (unsigned i = 0; i < n; ++i)
                Rect4(c, rects[i].x0, rects[i].y0, rects[i].x1, rects[i].y1, depth, rects[i].c);
        }
        anchor.left = (originX + l) / targetWidth;
        anchor.top = (originY + top) / targetHeight;
        anchor.right = (originX + r) / targetWidth;
        anchor.bottom = (originY + b) / targetHeight;
        return true;
    }

    // Grenade path: one line per segment (depth follows the points), optional ring at the
    // last point.
    void BuildPath(const Canvas &c, const EspScene::Path &p, const float (&m)[16])
    {
        const unsigned n = p.count < EspScene::kMaxPathPoints ? p.count : EspScene::kMaxPathPoints;
        const Rgba color = {p.color[0], p.color[1], p.color[2], p.color[3]};
        if (!n || !(color.a > 0.003f)) return;
        float thickness = p.thickness * c.scale;
        if (!(thickness >= 0.5f)) thickness = 0.5f;
        Clip last = Project(m, p.points[0]);
        for (unsigned i = 1; i < n; ++i)
        {
            const Clip next = Project(m, p.points[i]);
            Line(c, last, next, thickness, color);
            last = next;
        }
        float px, py;
        if (!p.marker || !ClipToPixel(c, last, px, py)) return;
        const float outer = 3.0f * c.scale + thickness * 1.5f;
        Ring(c, px, py, outer - thickness, outer, 20, last, color);
    }

    // ── Submission ────────────────────────────────────────────────────────

    // Vertices [0, hiddenCount) are the behind-wall stream, [hiddenCount, g_vertexCount) the
    // visible stream. Without a depth buffer only the visible stream is drawn.
    bool Draw(ID3D11DeviceContext *c, ID3D11RenderTargetView *rtv, ID3D11DepthStencilView *dsv,
              const D3D11_VIEWPORT &viewport, bool reverse, unsigned hiddenCount, const float (&hiddenTint)[4])
    {
        ID3D11DeviceContext1 *c1 = nullptr;
        if (FAILED(c->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void **>(&c1))) || !c1)
            return false;
        ID3DDeviceContextState *previous = nullptr;
        bool ok = true;
        const unsigned visibleCount = g_vertexCount - hiddenCount;
        __try
        {
            c1->SwapDeviceContextState(g_state, &previous);
            c->ClearState();
            if (!Upload(c, g_vertices, g_upload, sizeof(Vertex) * g_vertexCount))
            {
                ok = false;
                __leave;
            }
            const UINT stride = sizeof(Vertex), offset = 0;
            c->IASetInputLayout(g_layout);
            c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c->IASetVertexBuffers(0, 1, &g_vertices, &stride, &offset);
            c->VSSetShader(g_vs, nullptr, 0);
            c->PSSetShader(g_ps, nullptr, 0);
            c->PSSetConstantBuffers(0, 1, &g_pass);
            c->RSSetState(g_raster);
            c->RSSetViewports(1, &viewport);
            c->OMSetBlendState(g_blend, nullptr, 0xFFFFFFFF);
            c->OMSetRenderTargets(1, &rtv, dsv);
            const float visible[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            if (dsv && hiddenCount)
            {
                if (!Upload(c, g_pass, hiddenTint, sizeof(hiddenTint)))
                {
                    ok = false;
                    __leave;
                }
                c->OMSetDepthStencilState(g_hidden[reverse ? 1 : 0], 0);
                c->Draw(hiddenCount, 0);
            }
            if (visibleCount)
            {
                if (!Upload(c, g_pass, visible, sizeof(visible)))
                {
                    ok = false;
                    __leave;
                }
                c->OMSetDepthStencilState(dsv ? g_visible[reverse ? 1 : 0] : g_noDepth, 0);
                c->Draw(visibleCount, hiddenCount);
            }
        } __finally
        {
            c->ClearState(); // Drop our bindings before restoring the game's state.
            if (previous) c1->SwapDeviceContextState(previous, nullptr);
            Release(previous);
            Release(c1);
        }
        return ok;
    }

    void RenderScene(uintptr_t scene)
    {
        ID3D11DeviceContext *c = g_context;
        if (!c) return;
        const ULONGLONG now = GetTickCount64();
        AcquireSRWLockShared(&g_dataLock);
        const bool match = g_published.scene && g_published.scene == scene &&
                           now - g_published.tick <= kPublishLifetimeMs;
        if (match) g_work = g_published;
        ReleaseSRWLockShared(&g_dataLock);
        if (!match)
        {
            InterlockedIncrement(&g_sceneMiss);
            return;
        }
        float m[16];
        if (!ReadSceneMatrix(scene, m))
        {
            InterlockedIncrement(&g_failures);
            return;
        }
        ID3D11RenderTargetView *rtv = nullptr;
        ID3D11DepthStencilView *dsv = nullptr;
        c->OMGetRenderTargets(1, &rtv, &dsv);
        D3D11_VIEWPORT viewport = {};
        UINT viewports = 1;
        c->RSGetViewports(&viewports, &viewport);
        UINT rtWidth = 0, rtHeight = 0, rtSamples = 0, dsWidth = 0, dsHeight = 0, dsSamples = 0;
        const bool target = rtv && viewports && viewport.Width >= 1.0f && viewport.Height >= 1.0f &&
                            TextureSize(rtv, rtWidth, rtHeight, rtSamples);
        if (target)
        {
            InterlockedExchange(&g_rtWidth, static_cast<LONG>(rtWidth));
            InterlockedExchange(&g_rtHeight, static_cast<LONG>(rtHeight));
            InterlockedExchange(&g_rtSamples, static_cast<LONG>(rtSamples));
            if (!dsv) InterlockedIncrement(&g_dsvNone);
        }
        if (target && dsv)
        {
            D3D11_DEPTH_STENCIL_VIEW_DESC dsDesc = {};
            dsv->GetDesc(&dsDesc);
            InterlockedExchange(&g_dsFormat, static_cast<LONG>(dsDesc.Format));
            InterlockedExchange(&g_dsFlags, static_cast<LONG>(dsDesc.Flags));
            const bool sized = TextureSize(dsv, dsWidth, dsHeight, dsSamples);
            InterlockedExchange(&g_dsWidth, static_cast<LONG>(dsWidth));
            InterlockedExchange(&g_dsHeight, static_cast<LONG>(dsHeight));
            InterlockedExchange(&g_dsSamples, static_cast<LONG>(dsSamples));
            if (!sized || dsWidth != rtWidth || dsHeight != rtHeight || dsSamples != rtSamples)
            {
                InterlockedIncrement(&g_dsvMismatch);
                Release(dsv); // Mismatched depth: draw without depth test.
            } else InterlockedIncrement(&g_dsvUsed);
        }
        if (!target || !EnsureDevice(c))
        {
            InterlockedIncrement(target ? &g_failures : &g_targetMiss);
            Release(rtv);
            Release(dsv);
            return;
        }
        float scale = 1.0f;
        if (Finite(g_work.style.displayHeight) && g_work.style.displayHeight > 0.0f)
            scale = static_cast<float>(rtHeight) / g_work.style.displayHeight;
        if (!(scale >= 0.25f)) scale = 0.25f;
        if (scale > 4.0f) scale = 4.0f;
        const Canvas canvas = {viewport.Width, viewport.Height, scale};
        const float seconds = static_cast<float>(now % 1000000ULL) / 1000.0f;
        const EspStyleConfig::Settings &st = g_work.style.settings;
        // occludedMode: 0 = dim, 1 = hide (no behind-wall stream), 2 = draw normally.
        const bool buildHidden = dsv && st.occludedMode != 1;
        InterlockedExchange(&g_occludedMode, st.occludedMode);
        float hiddenTint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        if (st.occludedMode == 0)
        {
            const float brightness = st.occludedBrightness / 100.0f;
            hiddenTint[0] = hiddenTint[1] = hiddenTint[2] = brightness;
            hiddenTint[3] = st.occludedAlpha / 100.0f;
        }
        g_vertexCount = 0;
        unsigned anchors = 0, captured = 0, hiddenCount = 0;
        const unsigned pathCount = g_work.pathCount < EspScene::kMaxPaths ? g_work.pathCount : EspScene::kMaxPaths;
        for (unsigned i = 0; i < g_work.count && i < EspScene::kMaxTargets; ++i)
            g_skeletonReady[i] = g_work.targets[i].actor && CollectPlayerSkeleton(g_work.targets[i].actor, &g_skeletons[i]);
        // 3D box pieces hidden by each target's own body are left out of both streams.
        LARGE_INTEGER maskStart = {}, maskEnd = {};
        QueryPerformanceCounter(&maskStart);
        float eye[3] = {};
        const bool haveEye = CameraPosition(m, eye);
        LONG masksRun = 0, masksSkipped = 0;
        for (unsigned i = 0; i < g_work.count && i < EspScene::kMaxTargets; ++i)
        {
            if (g_skeletonReady[i] && (g_work.targets[i].flags & EspScene::FlagBox3D))
            {
                if (ComputeBoxMask(canvas, m, g_skeletons[i], st, haveEye, eye, g_boxMask[i])) ++masksRun;
                else ++masksSkipped;
            } else
                for (auto &v: g_boxMask[i]) v = kAllPieces;
        }
        QueryPerformanceCounter(&maskEnd);
        InterlockedExchangeAdd64(&g_maskTicks, maskEnd.QuadPart - maskStart.QuadPart);
        InterlockedExchangeAdd(&g_masksRun, masksRun);
        InterlockedExchangeAdd(&g_masksSkipped, masksSkipped);
        if (buildHidden)
        {
            for (unsigned i = 0; i < g_work.count && i < EspScene::kMaxTargets; ++i)
            {
                if (!g_skeletonReady[i]) continue;
                EspScene::Anchor unused = {};
                BuildTarget(canvas, g_work.targets[i], g_work.style, true, g_skeletons[i], m, seconds,
                            viewport.TopLeftX, viewport.TopLeftY, static_cast<float>(rtWidth),
                            static_cast<float>(rtHeight), g_boxMask[i], unused);
            }
            for (unsigned i = 0; i < pathCount; ++i) BuildPath(canvas, g_work.paths[i], m);
            hiddenCount = g_vertexCount;
        }
        for (unsigned i = 0; i < g_work.count && i < EspScene::kMaxTargets; ++i)
        {
            if (!g_skeletonReady[i]) continue;
            ++captured;
            const EspScene::Target &t = g_work.targets[i];
            EspScene::Anchor anchor = {};
            if (BuildTarget(canvas, t, g_work.style, false, g_skeletons[i], m, seconds, viewport.TopLeftX,
                            viewport.TopLeftY, static_cast<float>(rtWidth), static_cast<float>(rtHeight),
                            g_boxMask[i], anchor))
                g_pendingAnchors[anchors++] = {t.actor, anchor};
        }
        for (unsigned i = 0; i < pathCount; ++i) BuildPath(canvas, g_work.paths[i], m);
        AcquireSRWLockExclusive(&g_dataLock);
        for (unsigned i = 0; i < anchors; ++i) g_anchors[i] = g_pendingAnchors[i];
        g_anchorCount = anchors;
        g_anchorTick = now;
        ReleaseSRWLockExclusive(&g_dataLock);
        bool drew = true;
        // Depth direction. The game's own depth test bound right now is ground truth: this pass
        // shares its camera, viewport and depth buffer. The matrix guess (flipped by a reversed
        // viewport range) is only a fallback when the game has no depth test bound.
        int gameFunc = 0; // D3D11_COMPARISON_FUNC of the bound state; 0 = no state or depth off
        {
            ID3D11DepthStencilState *gameDepth = nullptr;
            UINT gameRef = 0;
            c->OMGetDepthStencilState(&gameDepth, &gameRef);
            if (gameDepth)
            {
                D3D11_DEPTH_STENCIL_DESC gameDesc = {};
                gameDepth->GetDesc(&gameDesc);
                if (gameDesc.DepthEnable) gameFunc = static_cast<int>(gameDesc.DepthFunc);
                Release(gameDepth);
            }
        }
        const bool matrixReverse = ReverseDepth(m);
        const bool viewportFlip = viewport.MinDepth > viewport.MaxDepth;
        bool reverse = matrixReverse != viewportFlip;
        if (gameFunc == D3D11_COMPARISON_GREATER || gameFunc == D3D11_COMPARISON_GREATER_EQUAL) reverse = true;
        else if (gameFunc == D3D11_COMPARISON_LESS || gameFunc == D3D11_COMPARISON_LESS_EQUAL) reverse = false;
        InterlockedExchange(&g_reverse, reverse ? 1 : 0);
        InterlockedExchange(&g_gameFunc, gameFunc);
        InterlockedExchange(&g_matrixReverse, matrixReverse ? 1 : 0);
        InterlockedExchange(&g_viewportFlip, viewportFlip ? 1 : 0);
        InterlockedExchange(&g_vpMin, static_cast<LONG>(viewport.MinDepth * 1000.0f));
        InterlockedExchange(&g_vpMax, static_cast<LONG>(viewport.MaxDepth * 1000.0f));
        InterlockedExchangeAdd(&g_hiddenVerts, static_cast<LONG>(hiddenCount));
        if (g_vertexCount) drew = Draw(c, rtv, dsv, viewport, reverse, hiddenCount, hiddenTint);
        Release(rtv);
        Release(dsv);
        if (drew) InterlockedExchange64(&g_lastFrame, static_cast<LONG64>(now));
        else InterlockedIncrement(&g_failures);
        InterlockedIncrement(&g_frames);
        InterlockedExchangeAdd(&g_captured, static_cast<LONG>(captured));
        InterlockedExchangeAdd(&g_vertexTotal, static_cast<LONG>(g_vertexCount));
    }
} // namespace

void EspScene::Publish(uintptr_t scene, const Target *targets, unsigned count, const Path *paths, unsigned pathCount,
                       const Style &style)
{
    if (!targets) count = 0;
    if (count > kMaxTargets) count = kMaxTargets;
    if (!paths) pathCount = 0;
    if (pathCount > kMaxPaths) pathCount = kMaxPaths;
    AcquireSRWLockExclusive(&g_dataLock);
    g_published.scene = scene;
    g_published.count = count;
    for (unsigned i = 0; i < count; ++i) g_published.targets[i] = targets[i];
    g_published.pathCount = pathCount;
    for (unsigned i = 0; i < pathCount; ++i) g_published.paths[i] = paths[i];
    g_published.style = style;
    g_published.tick = GetTickCount64();
    ReleaseSRWLockExclusive(&g_dataLock);
}

bool EspScene::FindAnchor(uintptr_t actor, Anchor &out)
{
    if (!actor) return false;
    bool found = false;
    AcquireSRWLockShared(&g_dataLock);
    if (GetTickCount64() - g_anchorTick <= kAnchorLifetimeMs)
        for (unsigned i = 0; i < g_anchorCount; ++i)
            if (g_anchors[i].actor == actor)
            {
                out = g_anchors[i].anchor;
                found = true;
                break;
            }
    ReleaseSRWLockShared(&g_dataLock);
    return found;
}

bool EspScene::Healthy()
{
    if (!InterlockedCompareExchange(&g_requested, 0, 0)) return false;
    const LONG64 last = InterlockedCompareExchange64(&g_lastFrame, 0, 0);
    return last && GetTickCount64() - static_cast<ULONGLONG>(last) <= kHealthyMs;
}

void EspScene::OnGraphics(ID3D11DeviceContext *context)
{
    if (!context || InterlockedCompareExchange(&g_shutdown, 0, 0) ||
        !InterlockedCompareExchange(&g_requested, 0, 0))
        return;
    AcquireSRWLockExclusive(&g_gpuLock);
    if (g_context != context)
    {
        context->AddRef();
        Release(g_context);
        g_context = context;
    }
    ReleaseSRWLockExclusive(&g_gpuLock);
}

void EspScene::OnSceneStage(uintptr_t scene)
{
    if (!InterlockedCompareExchange(&g_requested, 0, 0)) return;
    const DWORD error = GetLastError();
    AcquireSRWLockExclusive(&g_gpuLock);
    LARGE_INTEGER sceneStart = {}, sceneEnd = {};
    QueryPerformanceCounter(&sceneStart);
    __try
    {
        RenderScene(scene);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_failures);
    }
    QueryPerformanceCounter(&sceneEnd);
    InterlockedExchangeAdd64(&g_sceneTicks, sceneEnd.QuadPart - sceneStart.QuadPart);
    InterlockedIncrement(&g_perfFrames);
    ReleaseSRWLockExclusive(&g_gpuLock);
    SetLastError(error);
}

bool EspScene::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = !InterlockedCompareExchange(&g_shutdown, 0, 0);
    if (!ok) SetLastError(ERROR_SHUTDOWN_IN_PROGRESS);
    if (ok) ok = Compile();
    if (ok) ok = SceneStage::Acquire(SceneStage::ClientEsp);
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    InterlockedExchange(&g_requested, ok ? 1 : 0);
    char message[64];
    sprintf_s(message, sizeof(message), "install=%d error=%lu", ok ? 1 : 0, error);
    DllLogger::Log("ESP:SCENE", message);
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool EspScene::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    InterlockedExchange(&g_requested, 0);
    const bool ok = SceneStage::Release(SceneStage::ClientEsp);
    if (ok)
    {
        AcquireSRWLockExclusive(&g_gpuLock);
        FreeDevice();
        Release(g_context);
        ReleaseSRWLockExclusive(&g_gpuLock);
        AcquireSRWLockExclusive(&g_dataLock);
        g_published.scene = 0;
        g_published.count = 0;
        g_published.pathCount = 0;
        g_anchorCount = 0;
        g_anchorTick = 0;
        ReleaseSRWLockExclusive(&g_dataLock);
        InterlockedExchange64(&g_lastFrame, 0);
    }
    ReleaseSRWLockExclusive(&g_lifecycle);
    return ok;
}

bool EspScene::TryShutdown()
{
    InterlockedExchange(&g_shutdown, 1);
    if (!TryUninstall()) return false;
    AcquireSRWLockExclusive(&g_lifecycle);
    Release(g_vsCode);
    Release(g_psCode);
    ReleaseSRWLockExclusive(&g_lifecycle);
    return true;
}

void EspScene::Tick()
{
    if (!InterlockedCompareExchange(&g_requested, 0, 0)) return;
    const ULONGLONG now = GetTickCount64();
    if (now - g_logTick < 5000) return;
    g_logTick = now;
    char message[192];
    sprintf_s(message, sizeof(message),
              "frames=%ld captured=%ld verts=%ld fail=%ld scene_miss=%ld rt_miss=%ld healthy=%d",
              InterlockedExchange(&g_frames, 0), InterlockedExchange(&g_captured, 0),
              InterlockedExchange(&g_vertexTotal, 0), InterlockedExchange(&g_failures, 0),
              InterlockedExchange(&g_sceneMiss, 0), InterlockedExchange(&g_targetMiss, 0), Healthy() ? 1 : 0);
    DllLogger::Log("ESP:SCENE", message);
    sprintf_s(message, sizeof(message),
              "used=%ld none=%ld mismatch=%ld hidden_verts=%ld rt=%ldx%ld/%ld ds=%ldx%ld/%ld fmt=%ld flags=%ld "
              "reverse=%ld occ=%ld",
              InterlockedExchange(&g_dsvUsed, 0), InterlockedExchange(&g_dsvNone, 0),
              InterlockedExchange(&g_dsvMismatch, 0), InterlockedExchange(&g_hiddenVerts, 0),
              InterlockedCompareExchange(&g_rtWidth, 0, 0), InterlockedCompareExchange(&g_rtHeight, 0, 0),
              InterlockedCompareExchange(&g_rtSamples, 0, 0), InterlockedCompareExchange(&g_dsWidth, 0, 0),
              InterlockedCompareExchange(&g_dsHeight, 0, 0), InterlockedCompareExchange(&g_dsSamples, 0, 0),
              InterlockedCompareExchange(&g_dsFormat, 0, 0), InterlockedCompareExchange(&g_dsFlags, 0, 0),
              InterlockedCompareExchange(&g_reverse, 0, 0), InterlockedCompareExchange(&g_occludedMode, 0, 0));
    DllLogger::Log("ESP:DEPTH", message);
    sprintf_s(message, sizeof(message), "game_func=%ld matrix_rev=%ld vp_flip=%ld vp=%ld..%ld final_rev=%ld",
              InterlockedCompareExchange(&g_gameFunc, 0, 0), InterlockedCompareExchange(&g_matrixReverse, 0, 0),
              InterlockedCompareExchange(&g_viewportFlip, 0, 0), InterlockedCompareExchange(&g_vpMin, 0, 0),
              InterlockedCompareExchange(&g_vpMax, 0, 0), InterlockedCompareExchange(&g_reverse, 0, 0));
    DllLogger::Log("ESP:DEPTHDIR", message);
    LARGE_INTEGER frequency = {};
    QueryPerformanceFrequency(&frequency);
    const LONG perfFrames = InterlockedExchange(&g_perfFrames, 0);
    const double perFrameUs = frequency.QuadPart > 0 && perfFrames > 0
                                  ? 1e6 / static_cast<double>(frequency.QuadPart) / perfFrames
                                  : 0.0;
    sprintf_s(message, sizeof(message), "frames=%ld scene_us=%.1f mask_us=%.1f masks=%ld skipped=%ld", perfFrames,
              static_cast<double>(InterlockedExchange64(&g_sceneTicks, 0)) * perFrameUs,
              static_cast<double>(InterlockedExchange64(&g_maskTicks, 0)) * perFrameUs,
              InterlockedExchange(&g_masksRun, 0), InterlockedExchange(&g_masksSkipped, 0));
    DllLogger::Log("ESP:PERF", message);
}
