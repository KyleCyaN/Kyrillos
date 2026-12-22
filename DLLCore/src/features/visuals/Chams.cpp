#include "Chams.h"
#include "features/common/WorldObjects.h"
#include "features/common/RetainedDetour.h"
#include "memory.h"
#include "features.h"
#include "utils/DllLogger.h"
#include "Wallhack.h"
#include "ChamsMaterial.h"
#include "ChamsTargets.h"
#include "ChamsGhost.h"
#include "SceneStage.h"
#include <d3d11_1.h>
#include <d3dcompiler.h>

namespace VisualHookSupport
{
    uintptr_t Entry(uintptr_t site);

    bool Prepare(void *&handle, uintptr_t entry, const BYTE *expected, SIZE_T span, void *callback);

    bool PrepareWide(void *&handle, uintptr_t entry, const BYTE *expected, SIZE_T span, void *callback);

    bool Enable(void *handle);

    bool Disable(void *handle);

    uintptr_t Native(void *handle);
}

bool Chams::isEnabled = false;

namespace
{
    constexpr unsigned kContexts = 16, kHooks = 18;

    using Target = ChamsTargets::Target;

    struct ModelScope
    {
        ChamsConfig::Settings options;
        Target target;
        int visibleSlot, occludedSlot; // -1 = no pass
        bool valid, busy, record; // record: remember this frame's scene target for ghosts
    };

    struct Pass
    {
        uintptr_t scene;
        ULONG generation;
        bool allowed;
    };

    struct GpuHook
    {
        uintptr_t entry;
        void *bridge;
        unsigned slot;
        uintptr_t native;
    };

    struct DepthPair
    {
        D3D11_DEPTH_STENCIL_DESC key;
        bool overlay;
        ID3D11DepthStencilState *visible, *occluded;
    };

    struct Raster
    {
        D3D11_RASTERIZER_DESC key;
        ID3D11RasterizerState *state;
    };

    struct LateMask
    {
        ID3D11PixelShader *capture, *composite[2];
        ID3D11VertexShader *vertex;
        ID3D11DepthStencilState *z[2], *noDepth;
        ID3D11DepthStencilState *zOverlay[2]; // Overlay capture: same test as z[], no depth write.
        ID3D11BlendState *overlayBlend[2]; // [0] alpha, [1] additive; RT1 (pose depth) write-masked off.
        ID3D11RasterizerState *raster;
        ID3DDeviceContextState *state;
        ID3D11Texture2D *mask[2], *depth, *world, *worldCopy;
        ID3D11RenderTargetView *rtv[2];
        ID3D11ShaderResourceView *srv[2], *worldView;
        ID3D11DepthStencilView *depthView, *depthSource;
        ID3D11RenderTargetView *target; // Colour target the mask belongs to (owned reference).
        D3D11_VIEWPORT viewport; // Viewport active when the first draw of the mask was captured.
        float epsilonAbs, epsilonRel; // Depth comparison tolerance for the world depth format.
        ULONGLONG retryAfter;
        bool reverse, multisampled, pending, depthReady;
    };

    struct Resources
    {
        ID3D11DeviceContext *context;
        ID3D11DeviceContext1 *context1; // Owned once; draw saves borrow it under g_gpuLock.
        UINT uavSlots;
        bool immediate;
        ID3D11PixelShader *shader; // SurfacePS: EvaluateMaterial (all non-textured materials).
        ID3D11PixelShader *material; // TexturedPS: multiply factor, used with `multiply`.
        ID3D11Buffer *color; // 80 bytes: ChamsMaterial::Constants (b13), or composite params (b12).
        ID3D11BlendState *blend; // alpha
        ID3D11BlendState *multiply; // dst = 2 * src * dst, RGB only.
        ID3D11BlendState *additive; // dst + src * a
        DepthPair depth[8];
        Raster raster[8];
        LateMask late;
        // Scene target of this frame's chams draws, for the ghost pass (owned references).
        ID3D11RenderTargetView *ghostTarget;
        ID3D11DepthStencilView *ghostDepth;
        D3D11_VIEWPORT ghostViewport;
        bool ghostReverse, ghostPending;
    };

    struct DrawArgs
    {
        unsigned kind, a, b, c, d;
        int base;
        ID3D11Buffer *indirect;
        uintptr_t native;
    };

    struct SavedState
    {
        ID3D11PixelShader *shader;
        ID3D11ClassInstance *classes[256];
        UINT classCount;
        ID3D11Buffer *color;
        ID3D11DeviceContext1 *context1;
        UINT firstConstant, numConstants;
        ID3D11DepthStencilState *depth;
        UINT stencilRef;
        ID3D11BlendState *blend;
        FLOAT blendFactor[4];
        UINT sampleMask;
        ID3D11RasterizerState *raster;
        ID3D11Predicate *predicate;
        BOOL predicateValue;
    };

    SRWLOCK g_lifecycle = SRWLOCK_INIT, g_optionsLock = SRWLOCK_INIT;
    SRWLOCK g_passLock = SRWLOCK_INIT, g_gpuLock = SRWLOCK_INIT;
    ChamsConfig::Settings g_options = ChamsConfig::Defaults();
    Pass g_passes[8] = {};
    GpuHook g_hooks[kHooks] = {};
    volatile LONG g_hookCount = 0, g_requested = 0, g_shutdown = 0;
    volatile LONG g_nativeFault = 0;
    Resources g_resources[kContexts] = {};
    ID3D11DeviceContext *g_hint = nullptr;
    void *g_mesh = nullptr, *g_cull = nullptr;
    DWORD g_tls = TLS_OUT_OF_INDEXES;
    bool g_queueLease = false;
    ULONG g_passGeneration = 0;
    ID3DBlob *g_bytecode = nullptr; // SurfacePS.
    ID3DBlob *g_materialCode = nullptr; // TexturedPS.
    bool g_bucketsReady = false;
    volatile LONG g_sceneComposited = 0;
    ID3DBlob *g_lateCode[4] = {}; // Immutable shader bytecode, compiled on enable only.
    volatile LONG g_meshCalls = 0, g_matches = 0, g_tinted = 0;
    void *g_sorted = nullptr; // Distance-sorted list drawer entry hook (far-distance fix).
    bool g_sortedReady = false, g_shotReady = false;
    volatile LONG g_sortedCalls = 0;
    volatile LONG g_kindMatches[ChamsTargets::KindCount] = {};
    LONG g_lastTargetCount = 0;
    ULONGLONG g_bandTick = 0;
    volatile LONG g_cullOverrides = 0, g_depthSnapshots = 0;
    volatile LONG g_lateCaptured = 0, g_lateComposited = 0, g_lateFailed = 0, g_lateError = 0, g_lateStage = 0;
    ULONGLONG g_logTick = 0;

    // Distance-band diagnostics (Debug log only). Bands in world units (~metres):
    // 0: < 30, 1: 30..80, 2: >= 80 or invalid.
    constexpr unsigned kBands = 3;

    enum BandStat : unsigned
    {
        StatIdentified,
        StatPassNone,
        StatPassDenied,
        StatDraws,
        StatRejectTarget,
        StatRejectTopology,
        StatRejectResources,
        StatRejectDepth,
        StatRejectRaster,
        StatTinted,
        StatMasked,
        StatMaskFailed,
        kBandStats
    };

    volatile LONG g_bandStats[kBands][kBandStats] = {};
    volatile LONG g_bandTargets[kBands] = {};
    bool g_legendLogged = false;

    unsigned DistanceBand(float distance2)
    {
        if (!(distance2 >= 0.0f)) return kBands - 1;
        if (distance2 < 30.0f * 30.0f) return 0;
        if (distance2 < 80.0f * 80.0f) return 1;
        return 2;
    }

    void CountBand(float distance2, BandStat stat)
    {
        InterlockedIncrement(&g_bandStats[DistanceBand(distance2)][stat]);
    }

    template<class T>
    void Release(T *&p)
    {
        if (p)
        {
            p->Release();
            p = nullptr;
        }
    }

    bool EqualBytes(const void *a, const void *b, SIZE_T n)
    {
        const auto *x = static_cast<const BYTE *>(a), *y = static_cast<const BYTE *>(b);
        for (SIZE_T i = 0; i < n; ++i) if (x[i] != y[i]) return false;
        return true;
    }

    // DllLogger::Log accepts tag/message only. Bounded decimal conversion,
    // including signed minimum values, without std or CRT formatting functions.
    void AppendLogValue(char *out, SIZE_T capacity, SIZE_T &used,
                        const char *label, LONGLONG value)
    {
        if (!out || !capacity || used >= capacity) return;
        for (SIZE_T i = 0; label[i] && used + 1 < capacity; ++i)
            out[used++] = label[i];
        const bool negative = value < 0;
        ULONGLONG magnitude = static_cast<ULONGLONG>(value);
        if (negative) magnitude = 0ull - magnitude;
        char digits[20];
        SIZE_T count = 0;
        do
        {
            digits[count++] = static_cast<char>('0' + magnitude % 10);
            magnitude /= 10;
        } while (magnitude);
        if (negative && used + 1 < capacity) out[used++] = '-';
        while (count && used + 1 < capacity) out[used++] = digits[--count];
        out[used] = '\0';
    }

    ChamsConfig::Settings Options()
    {
        AcquireSRWLockShared(&g_optionsLock);
        const auto s = g_options;
        ReleaseSRWLockShared(&g_optionsLock);
        return s;
    }

    // -1 = no live list scope for this scene, 0 = newest scope is not a colour list, 1 = allowed.
    int PassState(uintptr_t scene)
    {
        int state = -1;
        ULONG newest = 0;
        AcquireSRWLockShared(&g_passLock);
        for (const auto &p: g_passes)
            if (p.scene == scene &&
                (state < 0 || static_cast<LONG>(p.generation - newest) > 0))
            {
                newest = p.generation;
                state = p.allowed ? 1 : 0;
            }
        ReleaseSRWLockShared(&g_passLock);
        return state;
    }

    bool PassAllowed(uintptr_t scene)
    {
        return PassState(scene) == 1;
    }

    bool SlotActive(const ChamsConfig::Settings &s, int slot)
    {
        if (slot < 0 || slot >= ChamsConfig::SlotCount) return false;
        const auto &v = s.slots[slot];
        return v.enabled && (ChamsMaterial::Active(v.base) || ChamsMaterial::Active(v.overlay));
    }

    bool GhostsWanted(const ChamsConfig::Settings &s)
    {
        return SlotActive(s, ChamsConfig::SlotBacktrack) || SlotActive(s, ChamsConfig::SlotOnShot);
    }

    // Visible / occluded slot for one mesh of one target (-1 = none).
    void ResolveSlots(const ChamsConfig::Settings &s, const Target &t, uintptr_t node, int &visible, int &occluded)
    {
        visible = occluded = -1;
        int single = -1;
        switch (t.kind)
        {
            case ChamsTargets::KindEnemy:
                visible = ChamsConfig::SlotEnemyVisible;
                occluded = ChamsConfig::SlotEnemyOccluded;
                break;
            case ChamsTargets::KindAlly:
                visible = ChamsConfig::SlotAllyVisible;
                occluded = ChamsConfig::SlotAllyOccluded;
                break;
            case ChamsTargets::KindLocalBody:
                single = ChamsTargets::MeshClass(node) == 0 ? ChamsConfig::SlotLocalWeapon : ChamsConfig::SlotLocalBody;
                break;
            case ChamsTargets::KindLocalView:
                single = ChamsTargets::MeshClass(node) == 1 ? ChamsConfig::SlotLocalArms : ChamsConfig::SlotLocalWeapon;
                break;
            case ChamsTargets::KindRagdoll: single = ChamsConfig::SlotRagdoll;
                break;
            case ChamsTargets::KindDroppedWeapon: single = ChamsConfig::SlotDroppedWeapon;
                break;
            case ChamsTargets::KindProjectile: single = ChamsConfig::SlotProjectile;
                break;
            default: return;
        }
        if (single >= 0)
        {
            visible = single;
            occluded = s.slots[single].ignoreZ ? single : -1;
        }
        if (!SlotActive(s, visible)) visible = -1;
        if (!SlotActive(s, occluded)) occluded = -1;
        // maxDistance limits remote players only; objects report distance2 < 0.
        if (s.maxDistance && t.distance2 >= 0.0f && t.kind != ChamsTargets::KindLocalBody &&
            t.kind != ChamsTargets::KindLocalView)
        {
            const float limit = static_cast<float>(s.maxDistance);
            if (t.distance2 > limit * limit) visible = occluded = -1;
        }
    }

    // Native mode 2 performs frustum + occluder tests. The shared flag hooks
    // cannot help nodes with a NULL +168h metadata pointer: native code jumps
    // around the patched flag tests. Mode 3 preserves the native frustum tests
    // without occluders. Never skip/replay this call: it consumes nodeRef once.
    char __fastcall CullNode(uintptr_t scene, uintptr_t *nodeRef, const float *bounds, int mode)
    {
        const DWORD error = GetLastError();
        if (mode == 2 && InterlockedCompareExchange(&g_requested, 0, 0))
        {
            uintptr_t node = 0, owner = 0;
            Target target = {};
            if (Memory::SafeReadPtr(reinterpret_cast<uintptr_t>(nodeRef), node) && node &&
                Memory::SafeReadPtr(node + 0x148, owner) && owner == scene && ChamsTargets::Identify(node, target))
            {
                const auto options = Options();
                int visible = -1, occluded = -1;
                ResolveSlots(options, target, node, visible, occluded);
                if (occluded >= 0)
                {
                    mode = 3;
                    InterlockedIncrement(&g_cullOverrides);
                }
            }
        }
        SetLastError(error);
        using Fn = char(__fastcall *)(uintptr_t, uintptr_t *, const float *, int);
        return reinterpret_cast<Fn>(VisualHookSupport::Native(g_cull))(scene, nodeRef, bounds, mode);
    }

    // Unique mid-function signature; unwind metadata resolves the real entry.
    // Relocations, branch displacements and frame-local offsets are wildcarded.
    constexpr BYTE kCullPattern[] = {
        0x49, 0x8B, 0xF8, 0x4C, 0x8B, 0xF2, 0x48, 0x8B, 0xD9,
        0x48, 0x89, 0x55, 0x00, 0x80, 0x3D, 0, 0, 0, 0, 0,
        0x74, 0, 0x48, 0x8B, 0x12, 0xE9, 0, 0, 0, 0,
        0x41, 0x83, 0xF9, 0x07, 0x0F, 0x87, 0, 0, 0, 0, 0x49, 0x63, 0xC1
    };
    constexpr char kCullMask[] = "************?**????**?****????******????***";
    static_assert(sizeof(kCullPattern) == sizeof(kCullMask) - 1, "Cull AOB/mask mismatch");

    bool PrepareCull()
    {
        if (g_cull) return true;
        const uintptr_t site = Memory::FindUniquePattern(GAME_MODULE, kCullPattern, kCullMask);
        const uintptr_t entry = site ? VisualHookSupport::Entry(site) : 0;
        constexpr BYTE prologue[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x20};
        return site && entry && VisualHookSupport::Prepare(g_cull, entry, prologue,
                                                           sizeof(prologue), reinterpret_cast<void *>(CullNode));
    }


    // Supplement only hidden player subtrees AFTER the native main-view walk.
    // No zone/node visibility flags are written, and visible roots are never replayed.
    struct HiddenConsumer
    {
        const uintptr_t *vtable;
        uintptr_t scene;
    };

    struct HiddenFrame
    {
        uintptr_t node, next;
        bool entered, nested;
    };

    struct SubmitStamp
    {
        uintptr_t scene, camera;
        ULONG frame;
    };

    SRWLOCK g_submitLock = SRWLOCK_INIT;
    SubmitStamp g_submitStamps[8] = {};
    void *g_traverse = nullptr;
    uintptr_t g_spatialUpdate = 0, g_renderFrame = 0;
    DWORD g_submitTls = TLS_OUT_OF_INDEXES;
    volatile LONG g_hiddenRoots = 0, g_hiddenNodes = 0, g_hiddenCameraTests = 0;
    volatile LONG g_hiddenFault = 0;

    // Hidden-zone supplement: remote player models only (enemy / ally / ragdoll).
    bool HiddenEnabled(const Target &target, const ChamsConfig::Settings &options)
    {
        if (target.kind != ChamsTargets::KindEnemy && target.kind != ChamsTargets::KindAlly &&
            target.kind != ChamsTargets::KindRagdoll)
            return false;
        int visible = -1, occluded = -1;
        ResolveSlots(options, target, target.root, visible, occluded);
        return occluded >= 0;
    }

    // Match the engine's virtual-base reference counter. Never resurrect zero.
    bool RetainSceneNode(uintptr_t node, uintptr_t &base)
    {
        uintptr_t table = 0;
        uint32_t bits = 0;
        if (!node || !Memory::SafeReadPtr(node + 0x28, table) ||
            !Memory::SafeReadInt(table + 4, bits))
            return false;
        const int32_t offset = static_cast<int32_t>(bits);
        if (offset < -0x100000 || offset > 0x100000 ||
            (offset < 0 && node < static_cast<uintptr_t>(-offset)))
            return false;
        const uintptr_t adjusted = offset < 0
                                       ? node - static_cast<uintptr_t>(-offset)
                                       : node + static_cast<uintptr_t>(offset);
        auto *counter = reinterpret_cast<volatile LONG *>(adjusted + 0x30);
        LONG value = InterlockedCompareExchange(counter, 0, 0);
        while (value > 0 && value < 0x7FFFFFFF)
        {
            const LONG previous = InterlockedCompareExchange(counter, value + 1, value);
            if (previous == value)
            {
                base = adjusted;
                return true;
            }
            value = previous;
        }
        return false;
    }

    void ReleaseSceneNode(uintptr_t base)
    {
        if (!base || InterlockedExchangeAdd(reinterpret_cast<volatile LONG *>(base + 0x30), -1) != 1)
            return;
        const uintptr_t object = base + 0x28;
        const auto *table = *reinterpret_cast<const uintptr_t **>(object);
        reinterpret_cast<void(__fastcall *)(uintptr_t)>(table[1])(object);
        // Destruction can replace this interface's vtable. Native code reloads
        // it before the final deleting call; retaining the old table is unsafe.
        const auto *destroyed = *reinterpret_cast<const uintptr_t **>(object);
        reinterpret_cast<void(__fastcall *)(uintptr_t, unsigned)>(destroyed[0])(object, 1);
    }

    uintptr_t __fastcall HiddenConsumerDestroy(uintptr_t self, unsigned)
    {
        return self;
    }

    LONGLONG __fastcall SubmitHiddenNode(HiddenConsumer *consumer, uintptr_t node, uintptr_t selector)
    {
        const auto *table = *reinterpret_cast<const uintptr_t **>(node);
        float bounds[6] = {
            3.402823466e38f, 3.402823466e38f, 3.402823466e38f,
            -3.402823466e38f, -3.402823466e38f, -3.402823466e38f
        };
        using BoundsFn = void(__fastcall *)(uintptr_t, uintptr_t, float *);
        reinterpret_cast<BoundsFn>(table[0x78 / 8])(node, selector, bounds);
        using ModeFn = int(__fastcall *)(uintptr_t, uintptr_t);
        int mode = reinterpret_cast<ModeFn>(table[0x180 / 8])(node, selector);
        // Hidden zones have an EMPTY portal-frustum list. Mode 3 still rejects
        // every node there. Mode 7 uses the native camera AABB/plane tests instead.
        // Retain mode 6 (explicit exclusion) and all non-spatial mode semantics.
        if (mode == 1 || mode == 2 || mode == 3 || mode == 5)
        {
            mode = 7;
            InterlockedIncrement(&g_hiddenCameraTests);
        }
        uintptr_t referenceBase = 0;
        if (!RetainSceneNode(node, referenceBase)) return 0;
        uintptr_t reference[2] = {node, 0};
        reference[1] = reinterpret_cast<uintptr_t>(reference);
        // Ownership transfers to the native consuming cull call exactly once.
        using CullFn = char(__fastcall *)(uintptr_t, uintptr_t *, const float *, int);
        const char culled = reinterpret_cast<CullFn>(VisualHookSupport::Native(g_cull))(
            consumer->scene, reference, bounds, mode);
        if (culled) return 0;
        const uintptr_t renderable = *reinterpret_cast<const uintptr_t *>(node + 0x150);
        const auto *renderTable = *reinterpret_cast<const uintptr_t **>(renderable);
        using RegisterFn = LONGLONG(__fastcall *)(uintptr_t, uintptr_t);
        const LONGLONG result = reinterpret_cast<RegisterFn>(renderTable[3])(renderable, selector);
        InterlockedIncrement(&g_hiddenNodes);
        return result;
    }

    void SubmitHiddenTree(uintptr_t root, uintptr_t scene)
    {
        const uintptr_t consumerTable[] = {
            reinterpret_cast<uintptr_t>(HiddenConsumerDestroy),
            reinterpret_cast<uintptr_t>(SubmitHiddenNode)
        };
        HiddenConsumer consumer = {consumerTable, scene};
        HiddenFrame stack[64] = {};
        stack[0].node = root;
        unsigned depth = 1, visited = 0;
        auto *nesting = reinterpret_cast<LONG *>(scene + 0x854);
        const LONG originalNesting = *nesting;
        __try
        {
            while (depth && visited < 4096)
            {
                auto &frame = stack[depth - 1];
                if (!frame.entered)
                {
                    ++visited;
                    frame.entered = true;
                    const ULONG flags = *reinterpret_cast<const ULONG *>(frame.node + 0x160);
                    // Preserve the local visibility bit: inactive LODs, hidden
                    // equipment and disabled model variants must remain hidden.
                    if (!(flags & 8) ||
                        *reinterpret_cast<const uintptr_t *>(frame.node + 0x148) != scene)
                    {
                        --depth;
                        continue;
                    }
                    const uintptr_t metadata = *reinterpret_cast<const uintptr_t *>(frame.node + 0x168);
                    frame.nested = metadata && (*reinterpret_cast<const ULONG *>(metadata + 12) & 1);
                    if (frame.nested) ++*nesting;
                    const auto *table = *reinterpret_cast<const uintptr_t **>(frame.node);
                    using VisitFn = void(__fastcall *)(uintptr_t, HiddenConsumer *, uintptr_t, uintptr_t);
                    reinterpret_cast<VisitFn>(table[0xA0 / 8])(frame.node, &consumer, 0, scene);
                    frame.next = *reinterpret_cast<const uintptr_t *>(frame.node + 0x120);
                }
                if (frame.next == frame.node + 0x120)
                {
                    if (frame.nested) --*nesting;
                    --depth;
                    continue;
                }
                if (frame.next < 0x10 || depth == 64)
                {
                    InterlockedExchange(&g_hiddenFault, ERROR_INVALID_DATA);
                    break;
                }
                const uintptr_t child = frame.next - 0x10;
                frame.next = *reinterpret_cast<const uintptr_t *>(frame.next);
                if (*reinterpret_cast<const uintptr_t *>(child + 0x118) != frame.node)
                {
                    InterlockedExchange(&g_hiddenFault, ERROR_INVALID_DATA);
                    break;
                }
                stack[depth++] = {child, 0, false, false};
            }
            if (depth)
                InterlockedExchange(&g_hiddenFault, ERROR_INVALID_DATA);
        } __finally
        {
            *nesting = originalNesting;
        }
    }

    bool HasHiddenZoneParent(uintptr_t root, uintptr_t scene)
    {
        uintptr_t parent = 0, owner = 0, table = 0, typeFunction = 0;
        uint32_t flags = 0;
        if (!Memory::SafeReadPtr(root + 0x118, parent) || !parent ||
            !Memory::SafeReadPtr(parent + 0x148, owner) || owner != scene ||
            !Memory::SafeReadInt(parent + 0x160, flags) || (flags & 0x18) == 0x18 ||
            !Memory::SafeReadPtr(parent, table) ||
            !Memory::SafeReadPtr(table + 0x1A8, typeFunction) || !typeFunction)
            return false;
        using TypeFn = uint32_t(__fastcall *)(uintptr_t);
        // CZoneSceneNode::GetType, confirmed by native RTTI and virtual+0x1A8.
        return reinterpret_cast<TypeFn>(typeFunction)(parent) == 2037673317u;
    }

    void SupplementHiddenPlayers(uintptr_t scene, uintptr_t camera)
    {
        uint32_t frame = 0;
        if (!g_renderFrame || !Memory::SafeReadInt(g_renderFrame, frame)) return;
        bool duplicate = false;
        AcquireSRWLockExclusive(&g_submitLock);
        unsigned slot = frame % 8;
        for (unsigned i = 0; i < 8; ++i)
            if (g_submitStamps[i].scene == scene && g_submitStamps[i].camera == camera)
            {
                slot = i;
                duplicate = g_submitStamps[i].frame == frame;
                break;
            }
        if (!duplicate) g_submitStamps[slot] = {scene, camera, frame};
        ReleaseSRWLockExclusive(&g_submitLock);
        if (duplicate) return;

        Target targets[ChamsTargets::kCapacity] = {};
        const unsigned count = ChamsTargets::Copy(targets, ChamsTargets::kCapacity);
        const auto options = Options();
        for (unsigned i = 0; i < count; ++i)
        {
            const auto &target = targets[i];
            uintptr_t current = 0, owner = 0;
            uint32_t flags = 0;
            if (!HiddenEnabled(target, options) ||
                !Memory::SafeReadPtr(target.actor + 0xB8, current) || current != target.root ||
                !Memory::SafeReadPtr(current + 0x148, owner) || owner != scene ||
                !Memory::SafeReadInt(current + 0x160, flags) || (flags & 0x18) != 8 ||
                !HasHiddenZoneParent(current, scene))
                continue;
            uintptr_t referenceBase = 0;
            if (!RetainSceneNode(current, referenceBase)) continue;
            __try
            {
                uintptr_t checked = 0;
                if (!Memory::SafeReadPtr(target.actor + 0xB8, checked) || checked != current) __leave;
                // Native spatial/LOD refresh only: time=0 does not advance the
                // animation component timeline. Force traverses the hidden root.
                struct SpatialUpdate
                {
                    float time;
                    BYTE force;
                    BYTE padding[3];
                };
                const SpatialUpdate update = {0, 1, {0, 0, 0}};
                using UpdateFn = LONGLONG(__fastcall *)(const SpatialUpdate *, uintptr_t);
                reinterpret_cast<UpdateFn>(g_spatialUpdate)(&update, current);
                SubmitHiddenTree(current, scene);
                InterlockedIncrement(&g_hiddenRoots);
            } __finally
            {
                ReleaseSceneNode(referenceBase);
            }
            if (InterlockedCompareExchange(&g_hiddenFault, 0, 0)) break;
        }
    }

    LONGLONG __fastcall TraversePlayers(uintptr_t *first, uintptr_t view, uintptr_t selector)
    {
        const DWORD callerError = GetLastError();
        using Fn = LONGLONG(__fastcall *)(uintptr_t *, uintptr_t, uintptr_t);
        const auto native = reinterpret_cast<Fn>(VisualHookSupport::Native(g_traverse));
        if (!InterlockedCompareExchange(&g_requested, 0, 0) ||
            g_submitTls == TLS_OUT_OF_INDEXES || TlsGetValue(g_submitTls) ||
            InterlockedCompareExchange(&g_hiddenFault, 0, 0))
        {
            SetLastError(callerError);
            return native(first, view, selector);
        }
        if (!TlsSetValue(g_submitTls, reinterpret_cast<void *>(1)))
        {
            SetLastError(callerError);
            return native(first, view, selector);
        }
        LONGLONG result = 0;
        DWORD nativeError = callerError;
        __try
        {
            SetLastError(callerError);
            result = native(first, view, selector);
            nativeError = GetLastError();
            __try
            {
                uintptr_t link = 0, scene = 0, sceneRoot = 0, camera = 0, viewCamera = 0;
                if (!Memory::SafeReadPtr(reinterpret_cast<uintptr_t>(first), link) || link < 0x10 ||
                    !Memory::SafeReadPtr(link - 0x10 + 0x148, scene) || !scene ||
                    !Memory::SafeReadPtr(scene + 0x10, sceneRoot) || sceneRoot != link - 0x10 ||
                    !Memory::SafeReadPtr(scene + 0x228, camera) || !camera ||
                    !Memory::SafeReadPtr(view, viewCamera) || viewCamera != camera)
                    __leave;
                SupplementHiddenPlayers(scene, camera);
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                InterlockedExchange(&g_hiddenFault, static_cast<LONG>(GetExceptionCode()));
            }
        } __finally
        {
            const DWORD exitError = AbnormalTermination() ? GetLastError() : nativeError;
            TlsSetValue(g_submitTls, nullptr);
            SetLastError(exitError);
        }
        return result;
    }

    constexpr BYTE kTraversePattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, 0x48, 0x89, 0x6C, 0x24, 0x00, 0x48, 0x89,
        0x74, 0x24, 0x00, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57,
        0x48, 0x83, 0xEC, 0x00, 0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, 0x48,
        0x33, 0xC4, 0x48, 0x89, 0x44, 0x24, 0x00, 0x48, 0x8B, 0xEA, 0x48, 0x8B,
        0x19,
    };
    constexpr char kTraverseMask[] = "****?****?****?************?***????*******?******";
    static_assert(sizeof(kTraversePattern) == sizeof(kTraverseMask) - 1, "kTraverse AOB/mask mismatch");
    constexpr BYTE kSpatialPattern[] = {
        0x40, 0x55, 0x56, 0x48, 0x83, 0xEC, 0x00, 0x48, 0x8B, 0xF2, 0x48, 0x8B,
        0xE9, 0x48, 0x85, 0xD2, 0x75, 0x00, 0x33, 0xC0, 0x48, 0x83, 0xC4, 0x00,
        0x5E, 0x5D, 0xC3, 0x80, 0x79, 0x04, 0x00,
    };
    constexpr char kSpatialMask[] = "******?**********?*****?*******";
    static_assert(sizeof(kSpatialPattern) == sizeof(kSpatialMask) - 1, "kSpatial AOB/mask mismatch");
    constexpr BYTE kFramePattern[] = {
        0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, 0x41, 0x89, 0x45, 0x10, 0x74, 0x00,
        0x48, 0x8B, 0x87, 0x00, 0x00, 0x00, 0x00, 0x4C, 0x8D, 0x87, 0x00, 0x00,
        0x00, 0x00, 0x4D, 0x8B, 0x0E,
    };
    constexpr char kFrameMask[] = "**????*****?***????***????***";
    static_assert(sizeof(kFramePattern) == sizeof(kFrameMask) - 1, "kFrame AOB/mask mismatch");

    bool PrepareHiddenSubmission()
    {
        if (g_traverse) return true;
        const uintptr_t site = Memory::FindUniquePattern(GAME_MODULE, kTraversePattern, kTraverseMask);
        const uintptr_t spatial = Memory::FindUniquePattern(GAME_MODULE, kSpatialPattern, kSpatialMask);
        // This starts AFTER Wallhack's retained eight-byte flag hook.
        const uintptr_t frame = Memory::FindUniquePattern(GAME_MODULE, kFramePattern, kFrameMask);
        uint32_t displacement = 0;
        if (!site || VisualHookSupport::Entry(site) != site ||
            !spatial || VisualHookSupport::Entry(spatial) != spatial ||
            !frame || !Memory::SafeReadInt(frame + 2, displacement))
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        g_spatialUpdate = spatial;
        g_renderFrame = static_cast<uintptr_t>(static_cast<int64_t>(frame + 6) +
                                               static_cast<int32_t>(displacement));
        uint32_t value = 0;
        if (!Memory::SafeReadInt(g_renderFrame, value)) return false;
        constexpr BYTE prologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08};
        return VisualHookSupport::Prepare(g_traverse, site, prologue, sizeof(prologue),
                                          reinterpret_cast<void *>(TraversePlayers));
    }

    // Verified mesh/skin/LOD synchronous geometry boundary; worker tasks call the
    // same function, so each worker gets its own stack-owned TLS scope. Never
    // duplicate the native call (it manages references and cached draw objects).
    void __fastcall MeshDraw(uintptr_t node, uintptr_t driver, uintptr_t bufferRef)
    {
        const DWORD error = GetLastError();
        InterlockedIncrement(&g_meshCalls);
        ModelScope scope = {};
        scope.visibleSlot = scope.occludedSlot = -1;
        void *previous = TlsGetValue(g_tls);
        uintptr_t scene = 0;
        if (InterlockedCompareExchange(&g_requested, 0, 0) &&
            Memory::SafeReadPtr(node + 0x148, scene) && ChamsTargets::Identify(node, scope.target))
        {
            CountBand(scope.target.distance2, StatIdentified);
            const int pass = PassState(scene);
            if (pass < 0)
                CountBand(scope.target.distance2, StatPassNone);
            else if (pass == 0)
                CountBand(scope.target.distance2, StatPassDenied);
            else
            {
                scope.options = Options();
                ResolveSlots(scope.options, scope.target, node, scope.visibleSlot, scope.occludedSlot);
                scope.record = GhostsWanted(scope.options);
                scope.valid = scope.visibleSlot >= 0 || scope.occludedSlot >= 0 || scope.record;
                if (scope.valid && scope.target.kind >= 0 && scope.target.kind < ChamsTargets::KindCount)
                    InterlockedIncrement(&g_kindMatches[scope.target.kind]);
            }
        }
        if (scope.valid)
            InterlockedIncrement(&g_matches);
        const bool installed = TlsSetValue(g_tls, &scope) != FALSE;
        __try
        {
            SetLastError(error);
            using Fn = void(__fastcall *)(uintptr_t, uintptr_t, uintptr_t);
            reinterpret_cast<Fn>(VisualHookSupport::Native(g_mesh))(node, driver, bufferRef);
        } __finally
        {
            const DWORD nativeError = GetLastError();
            if (installed) TlsSetValue(g_tls, previous);
            SetLastError(nativeError);
        }
    }

    constexpr BYTE kMeshDrawPattern[] = {
        0x40, 0x53, // push rbx
        0x56, // push rsi
        0x57, // push rdi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, frame_size
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+saved_cookie], rax
        0x49, 0x8B, 0xF0, // mov rsi, r8
        0x4C, 0x8B, 0xD2, // mov r10, rdx
        0x44, 0x8B, 0x89, 0x8C, 0x01, 0x00, 0x00, // mov r9d, [rcx+18Ch]; verified mesh layout
        0x49, 0x8B, 0x10, // mov rdx, [r8]
        0x48, 0x85, 0xD2, // test rdx, rdx
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // je empty_buffer
    };
    constexpr char kMeshDrawMask[] = "**" // push rbx
            "*" // push rsi
            "*" // push rdi
            "***?" // sub rsp, frame_size
            "***????" // mov rax, security_cookie
            "***" // xor rax, rsp
            "****?" // mov [rsp+saved_cookie], rax
            "***" // mov rsi, r8
            "***" // mov r10, rdx
            "*******" // mov r9d, [rcx+18Ch]; distinguishes the +184h variant
            "***" // mov rdx, [r8]
            "***" // test rdx, rdx
            "**????"; // je empty_buffer
    static_assert(sizeof(kMeshDrawPattern) == sizeof(kMeshDrawMask) - 1, "AOB/mask mismatch");

    void NativeDraw(ID3D11DeviceContext *c, const DrawArgs &a)
    {
        // The detoured entry owns the original, not the context's current vtable.
        // D3D wrappers may forward to another implementation with a different vtable.
        if (!a.native)
        {
            const DWORD error = GetLastError();
            if (InterlockedCompareExchange(&g_nativeFault, 1, 0) == 0)
                DllLogger::Log("CHAMS", "Missing bound draw trampoline; native call suppressed");
            SetLastError(error);
            return;
        }
        if (a.kind == 12)
        {
            using Fn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT, INT);
            reinterpret_cast<Fn>(a.native)(c, a.a, a.b, a.base);
        } else if (a.kind == 20)
        {
            using Fn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT, UINT, INT, UINT);
            reinterpret_cast<Fn>(a.native)(c, a.a, a.b, a.c, a.base, a.d);
        } else if (a.kind == 39)
        {
            using Fn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11Buffer *, UINT);
            reinterpret_cast<Fn>(a.native)(c, a.indirect, a.a);
        }
    }

    Resources *FindResources(ID3D11DeviceContext *c)
    {
        for (auto &r: g_resources) if (r.context == c) return &r;
        return nullptr;
    }

    Resources *GetResources(ID3D11DeviceContext *c)
    {
        Resources *free = nullptr;
        for (auto &r: g_resources)
        {
            if (r.context == c) return &r;
            if (!r.context && !free) free = &r;
        }
        if (!free) return nullptr;
        ID3D11Device *d = nullptr;
        c->GetDevice(&d);
        if (!d) return nullptr;
        HRESULT hr = g_bytecode
                         ? d->CreatePixelShader(g_bytecode->GetBufferPointer(), g_bytecode->GetBufferSize(), nullptr,
                                                &free->shader)
                         : E_UNEXPECTED;
        D3D11_BUFFER_DESC cb = {};
        cb.ByteWidth = sizeof(ChamsMaterial::Constants);
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (SUCCEEDED(hr)) hr = d->CreateBuffer(&cb, nullptr, &free->color);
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
        if (SUCCEEDED(hr)) hr = d->CreateBlendState(&blend, &free->blend);
        if (SUCCEEDED(hr))
            hr = g_materialCode
                     ? d->CreatePixelShader(g_materialCode->GetBufferPointer(), g_materialCode->GetBufferSize(),
                                            nullptr, &free->material)
                     : E_UNEXPECTED;
        D3D11_BLEND_DESC multiply = {};
        auto &mt = multiply.RenderTarget[0];
        mt.BlendEnable = TRUE;
        mt.SrcBlend = D3D11_BLEND_DEST_COLOR;
        mt.DestBlend = D3D11_BLEND_SRC_COLOR;
        mt.BlendOp = D3D11_BLEND_OP_ADD;
        mt.SrcBlendAlpha = D3D11_BLEND_ZERO;
        mt.DestBlendAlpha = D3D11_BLEND_ONE;
        mt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        mt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN |
                                   D3D11_COLOR_WRITE_ENABLE_BLUE;
        if (SUCCEEDED(hr)) hr = d->CreateBlendState(&multiply, &free->multiply);
        D3D11_BLEND_DESC additive = {};
        auto &at = additive.RenderTarget[0];
        at.BlendEnable = TRUE;
        at.SrcBlend = D3D11_BLEND_SRC_ALPHA;
        at.DestBlend = D3D11_BLEND_ONE;
        at.BlendOp = D3D11_BLEND_OP_ADD;
        at.SrcBlendAlpha = D3D11_BLEND_ZERO;
        at.DestBlendAlpha = D3D11_BLEND_ONE;
        at.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        at.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (SUCCEEDED(hr)) hr = d->CreateBlendState(&additive, &free->additive);
        if (SUCCEEDED(hr))
        {
            const HRESULT query = c->QueryInterface(__uuidof(ID3D11DeviceContext1),
                                                    reinterpret_cast<void **>(&free->context1));
            // Interface support is immutable. Cache E_NOINTERFACE, but retry a
            // transient initialization failure instead of caching it forever.
            if (FAILED(query) && query != E_NOINTERFACE) hr = query;
        }
        if (SUCCEEDED(hr))
        {
            free->uavSlots = d->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1
                                 ? D3D11_1_UAV_SLOT_COUNT
                                 : D3D11_PS_CS_UAV_REGISTER_COUNT;
            free->immediate = c->GetType() == D3D11_DEVICE_CONTEXT_IMMEDIATE;
        }
        Release(d);
        if (FAILED(hr))
        {
            Release(free->context1);
            Release(free->shader);
            Release(free->material);
            Release(free->color);
            Release(free->blend);
            Release(free->multiply);
            Release(free->additive);
            return nullptr;
        }
        free->context = c;
        c->AddRef();
        return free;
    }

    bool DepthStates(Resources &r, const D3D11_DEPTH_STENCIL_DESC &key, bool overlay,
                     ID3D11DepthStencilState *&visible, ID3D11DepthStencilState *&occluded)
    {
        DepthPair *free = nullptr;
        for (auto &p: r.depth)
        {
            if (p.visible && p.overlay == overlay && EqualBytes(&p.key, &key, sizeof(key)))
            {
                visible = p.visible;
                occluded = p.occluded;
                return true;
            }
            if (!p.visible && !free) free = &p;
        }
        if (!free) return false;
        D3D11_DEPTH_STENCIL_DESC v = key, h = key;
        // Strict inverse partitions normal and reversed-Z without coloring visible pixels twice.
        const bool reverse = key.DepthFunc == D3D11_COMPARISON_GREATER || key.DepthFunc ==
                             D3D11_COMPARISON_GREATER_EQUAL;
        if (!reverse && key.DepthFunc != D3D11_COMPARISON_LESS && key.DepthFunc != D3D11_COMPARISON_LESS_EQUAL)
            return
                    false;
        v.DepthFunc = reverse ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_LESS_EQUAL;
        h.DepthFunc = reverse ? D3D11_COMPARISON_LESS : D3D11_COMPARISON_GREATER;
        h.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        h.StencilWriteMask = 0;
        h.StencilEnable = FALSE;
        h.FrontFace.StencilFailOp = h.FrontFace.StencilDepthFailOp = h.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
        h.BackFace.StencilFailOp = h.BackFace.StencilDepthFailOp = h.BackFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
        if (overlay)
        {
            v.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
            v.StencilWriteMask = 0;
        }
        ID3D11Device *d = nullptr;
        r.context->GetDevice(&d);
        HRESULT hr = d->CreateDepthStencilState(&v, &free->visible);
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&h, &free->occluded);
        Release(d);
        if (FAILED(hr))
        {
            Release(free->visible);
            Release(free->occluded);
            return false;
        }
        free->key = key;
        free->overlay = overlay;
        visible = free->visible;
        occluded = free->occluded;
        return true;
    }

    ID3D11RasterizerState *RasterState(Resources &r, const D3D11_RASTERIZER_DESC &key)
    {
        Raster *free = nullptr;
        for (auto &p: r.raster)
        {
            if (p.state && EqualBytes(&p.key, &key, sizeof(key))) return p.state;
            if (!p.state && !free) free = &p;
        }
        if (!free) return nullptr;
        ID3D11Device *d = nullptr;
        r.context->GetDevice(&d);
        const HRESULT hr = d->CreateRasterizerState(&key, &free->state);
        Release(d);
        if (FAILED(hr)) return nullptr;
        free->key = key;
        return free->state;
    }

    void Save(Resources &r, SavedState &s)
    {
        auto *c = r.context;
        s.context1 = r.context1; // Borrowed: r outlives Save/Restore under g_gpuLock.
        s.classCount = 256;
        c->PSGetShader(&s.shader, s.classes, &s.classCount);
        if (s.context1)
            s.context1->PSGetConstantBuffers1(13, 1, &s.color, &s.firstConstant, &s.numConstants);
        else c->PSGetConstantBuffers(13, 1, &s.color);
        c->OMGetDepthStencilState(&s.depth, &s.stencilRef);
        c->OMGetBlendState(&s.blend, s.blendFactor, &s.sampleMask);
        c->RSGetState(&s.raster);
        c->GetPredication(&s.predicate, &s.predicateValue);
    }

    void Restore(ID3D11DeviceContext *c, SavedState &s)
    {
        c->PSSetShader(s.shader, s.classes, s.classCount);
        if (s.context1) s.context1->PSSetConstantBuffers1(13, 1, &s.color, &s.firstConstant, &s.numConstants);
        else c->PSSetConstantBuffers(13, 1, &s.color);
        c->OMSetDepthStencilState(s.depth, s.stencilRef);
        c->OMSetBlendState(s.blend, s.blendFactor, s.sampleMask);
        c->RSSetState(s.raster);
        c->SetPredication(s.predicate, s.predicateValue);
        Release(s.shader);
        Release(s.color);
        Release(s.depth);
        Release(s.blend);
        Release(s.raster);
        Release(s.predicate);
        for (UINT i = 0; i < s.classCount; ++i) Release(s.classes[i]);
    }

    bool WriteConstants(Resources &r, const ChamsMaterial::Constants &constants)
    {
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (FAILED(r.context->Map(r.color, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        const auto *src = reinterpret_cast<const BYTE *>(&constants);
        auto *dst = static_cast<BYTE *>(mapped.pData);
        for (SIZE_T i = 0; i < sizeof(constants); ++i) dst[i] = src[i];
        r.context->Unmap(r.color, 0);
        return true;
    }

    const ChamsConfig::Material &LayerOf(const ModelScope &scope, int slot, bool overlay)
    {
        const auto &s = scope.options.slots[slot];
        return overlay ? s.overlay : s.base;
    }

    // Material constants for one layer: colour mode (enemy/ally base only), pulse, ragdoll fade.
    void PackLayer(const ModelScope &scope, int slot, bool overlay, bool occluded, const float (&view)[3],
                   ChamsMaterial::Constants &out)
    {
        const auto &s = scope.options;
        const ULONGLONG tick = GetTickCount64();
        ChamsMaterial::Dynamic dynamic = {};
        dynamic.overrideRgb = false;
        dynamic.alphaScale = scope.target.fade;
        dynamic.timeSeconds = ChamsMaterial::Seconds(tick);
        const bool team = slot <= ChamsConfig::SlotAllyOccluded;
        if (team && !overlay && s.colorMode == 1)
        {
            dynamic.overrideRgb = true;
            dynamic.rgb[0] = 1.0f - scope.target.health;
            dynamic.rgb[1] = scope.target.health;
            dynamic.rgb[2] = 0.0f;
        } else if (team && !overlay && s.colorMode == 2)
        {
            dynamic.overrideRgb = true;
            ChamsMaterial::Rainbow(tick, s.rainbowSpeed, dynamic.rgb);
        }
        if (s.pulse) dynamic.alphaScale *= ChamsMaterial::Pulse(tick, s.pulseSpeed, s.pulseMinimum);
        ChamsMaterial::Pack(LayerOf(scope, slot, overlay), dynamic, occluded, view, out);
    }

    // One native-geometry redraw of one material layer.
    bool DrawLayer(Resources &r, const ModelScope &scope, int slot, bool overlay, bool occluded,
                   ID3D11DepthStencilState *depth, UINT stencilRef, UINT sampleMask, const float (&view)[3],
                   ID3D11RasterizerState *solid, ID3D11RasterizerState *wire, const DrawArgs &a)
    {
        const auto &m = LayerOf(scope, slot, overlay);
        if (!ChamsMaterial::Active(m)) return false;
        const auto blend = ChamsMaterial::BlendFor(m, occluded, overlay);
        ID3D11PixelShader *shader = blend == ChamsMaterial::BlendMultiply ? r.material : r.shader;
        ID3D11BlendState *state = blend == ChamsMaterial::BlendMultiply
                                      ? r.multiply
                                      : (blend == ChamsMaterial::BlendAdditive ? r.additive : r.blend);
        ID3D11RasterizerState *raster = m.wireframe ? wire : solid;
        if (!shader || !state || !raster || !depth) return false;
        ChamsMaterial::Constants constants = {};
        PackLayer(scope, slot, overlay, occluded, view, constants);
        if (!WriteConstants(r, constants)) return false;
        r.context->OMSetBlendState(state, nullptr, sampleMask);
        r.context->RSSetState(raster);
        r.context->PSSetShader(shader, nullptr, 0);
        r.context->PSSetConstantBuffers(13, 1, &r.color);
        r.context->OMSetDepthStencilState(depth, stencilRef);
        NativeDraw(r.context, a);
        InterlockedIncrement(&g_tinted);
        return true;
    }

    void FreeLateFrame(LateMask &m)
    {
        for (unsigned i = 0; i < 2; ++i)
        {
            Release(m.rtv[i]);
            Release(m.srv[i]);
            Release(m.mask[i]);
        }
        Release(m.target);
        Release(m.depthSource);
        Release(m.depthView);
        Release(m.depth);
        Release(m.worldView);
        Release(m.worldCopy);
        Release(m.world);
        m.pending = false;
        m.depthReady = false;
    }

    void FreeLate(LateMask &m)
    {
        FreeLateFrame(m);
        Release(m.capture);
        Release(m.vertex);
        for (unsigned i = 0; i < 2; ++i)
        {
            Release(m.composite[i]);
            Release(m.z[i]);
        }
        for (unsigned i = 0; i < 2; ++i)
        {
            Release(m.zOverlay[i]);
            Release(m.overlayBlend[i]);
        }
        Release(m.noDepth);
        Release(m.raster);
        Release(m.state);
        m = {};
    }

    bool CompileLateShaders()
    {
        if (g_lateCode[0] && g_lateCode[1] && g_lateCode[2] && g_lateCode[3]) return true;
        static constexpr char code[] =
                CHAMS_MATERIAL_HLSL
                "cbuffer Composite:register(b12){float reverseZ;float usePixel;float epsAbs;float epsRel;};"
                "Texture2D<float4> maskColor:register(t0);Texture2D<float> poseDepth:register(t1);"
                "\n#if WORLD_MS\nTexture2DMS<float> worldDepth:register(t2);\n"
                "#else\nTexture2D<float> worldDepth:register(t2);\n#endif\n"
                "struct V{float4 p:SV_Position;float2 uv:TEXCOORD0;};"
                "V VS(uint id:SV_VertexID){V o;o.uv=float2((id<<1)&2,id&2);"
                "o.p=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);return o;}"
                "struct M{float4 color:SV_Target0;float depth:SV_Target1;};"
                "M CapturePS(float4 p:SV_Position){M o;o.color=EvaluateMaterial(p);o.depth=p.z;return o;}"
                "float4 CompositePS(V i):SV_Target0{uint w,h;maskColor.GetDimensions(w,h);int2 p;"
                "if(usePixel>0.5){p=int2(i.p.xy);if(p.x>=(int)w||p.y>=(int)h)discard;}"
                "else p=min(int2(i.uv*float2(w,h)),int2(w-1,h-1));"
                "float4 c=maskColor.Load(int3(p,0));if(c.a<=0)discard;"
                "float z=poseDepth.Load(int3(p,0));float scene;"
                "\n#if WORLD_MS\nuint dw,dh,n;worldDepth.GetDimensions(dw,dh,n);"
                "scene=worldDepth.Load(p,0);for(uint s=1;s<n;++s){float v=worldDepth.Load(p,s);"
                "scene=reverseZ>0.5?max(scene,v):min(scene,v);}"
                "\n#else\nscene=worldDepth.Load(int3(p,0));\n#endif\n"
                "float eps=epsAbs+abs(scene)*epsRel;"
                "if(reverseZ>0.5?z>=scene-eps:z<=scene+eps)discard;return c;}";
        const char *entries[] = {"CapturePS", "VS", "CompositePS", "CompositePS"};
        // Unsized Texture2DMS and dynamic sample indices require SM 4.1.
        // Compiling this variant as ps_4_0 fails even on a non-MSAA frame.
        const char *profiles[] = {"ps_4_0", "vs_4_0", "ps_4_0", "ps_4_1"};
        for (unsigned i = 0; i < 4; ++i)
        {
            const D3D_SHADER_MACRO macros[] = {{"WORLD_MS", i == 3 ? "1" : "0"}, {nullptr, nullptr}};
            ID3DBlob *errors = nullptr;
            InterlockedExchange(&g_lateStage, 100 + static_cast<LONG>(i));
            const HRESULT hr = D3DCompile(code, sizeof(code) - 1, "ChamsLate", macros, nullptr,
                                          entries[i], profiles[i], D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &g_lateCode[i],
                                          &errors);
            if (FAILED(hr))
            {
                InterlockedExchange(&g_lateError, hr);
                if (errors && errors->GetBufferPointer())
                    DllLogger::Log("CHAMS:SHADER", static_cast<const char *>(errors->GetBufferPointer()));
                Release(errors);
                for (auto &blob: g_lateCode) Release(blob);
                char message[96] = {};
                SIZE_T used = 0;
                AppendLogValue(message, sizeof(message), used, "shader_stage=", 100 + i);
                AppendLogValue(message, sizeof(message), used, " error=", hr);
                DllLogger::Log("CHAMS:LATE", message);
                SetLastError(static_cast<DWORD>(hr));
                return false;
            }
            Release(errors);
        }
        InterlockedExchange(&g_lateError, 0);
        InterlockedExchange(&g_lateStage, 0);
        return true;
    }

    bool LateProgram(ID3D11Device *d, LateMask &m)
    {
        if (m.state) return true;
        for (auto *blob: g_lateCode) if (!blob) return false;
        // No D3DCompile on the draw path. Only device objects are created here.
        InterlockedExchange(&g_lateStage, 200);
        HRESULT hr = d->CreatePixelShader(g_lateCode[0]->GetBufferPointer(), g_lateCode[0]->GetBufferSize(), nullptr,
                                          &m.capture);
        if (SUCCEEDED(hr))
        {
            InterlockedExchange(&g_lateStage, 201);
            hr = d->CreateVertexShader(g_lateCode[1]->GetBufferPointer(), g_lateCode[1]->GetBufferSize(), nullptr,
                                       &m.vertex);
        }
        for (unsigned i = 0; i < 2 && SUCCEEDED(hr); ++i)
        {
            InterlockedExchange(&g_lateStage, 202 + static_cast<LONG>(i));
            hr = d->CreatePixelShader(g_lateCode[i + 2]->GetBufferPointer(), g_lateCode[i + 2]->GetBufferSize(),
                                      nullptr, &m.composite[i]);
        }
        D3D11_DEPTH_STENCIL_DESC z = {};
        z.DepthEnable = TRUE;
        z.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        for (unsigned i = 0; i < 2 && SUCCEEDED(hr); ++i)
        {
            z.DepthFunc = i ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_LESS_EQUAL;
            hr = d->CreateDepthStencilState(&z, &m.z[i]);
        }
        z.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        for (unsigned i = 0; i < 2 && SUCCEEDED(hr); ++i)
        {
            z.DepthFunc = i ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_LESS_EQUAL;
            hr = d->CreateDepthStencilState(&z, &m.zOverlay[i]);
        }
        D3D11_BLEND_DESC overlay = {};
        overlay.IndependentBlendEnable = TRUE;
        for (unsigned i = 0; i < 2 && SUCCEEDED(hr); ++i)
        {
            auto &rt = overlay.RenderTarget[0];
            rt.BlendEnable = TRUE;
            rt.SrcBlend = D3D11_BLEND_SRC_ALPHA;
            rt.DestBlend = i ? D3D11_BLEND_ONE : D3D11_BLEND_INV_SRC_ALPHA;
            rt.BlendOp = D3D11_BLEND_OP_ADD;
            rt.SrcBlendAlpha = D3D11_BLEND_ONE;
            rt.DestBlendAlpha = i ? D3D11_BLEND_ONE : D3D11_BLEND_INV_SRC_ALPHA;
            rt.BlendOpAlpha = i ? D3D11_BLEND_OP_MAX : D3D11_BLEND_OP_ADD;
            rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
            overlay.RenderTarget[1].BlendEnable = FALSE;
            overlay.RenderTarget[1].RenderTargetWriteMask = 0;
            hr = d->CreateBlendState(&overlay, &m.overlayBlend[i]);
        }
        z.DepthEnable = FALSE;
        z.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilState(&z, &m.noDepth);
        D3D11_RASTERIZER_DESC raster = {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        if (SUCCEEDED(hr)) hr = d->CreateRasterizerState(&raster, &m.raster);
        ID3D11Device1 *d1 = nullptr;
        if (SUCCEEDED(hr)) hr = d->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void **>(&d1));
        const D3D_FEATURE_LEVEL level = d->GetFeatureLevel();
        const UINT flags = (d->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
                               ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
                               : 0;
        if (SUCCEEDED(hr))
            hr = d1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION,
                                              __uuidof(ID3D11Device), nullptr, &m.state);
        Release(d1);
        if (FAILED(hr))
        {
            InterlockedExchange(&g_lateError, hr);
            FreeLate(m);
            SetLastError(static_cast<DWORD>(hr));
            return false;
        }
        InterlockedExchange(&g_lateStage, 0);
        InterlockedExchange(&g_lateError, 0);
        return true;
    }

    void RememberDepthSource(LateMask &m, ID3D11DepthStencilView *view)
    {
        if (m.depthSource == view) return;
        view->AddRef();
        Release(m.depthSource);
        m.depthSource = view;
    }

    bool LateFrame(Resources &r, ID3D11DepthStencilView *view, bool reverse)
    {
        auto &m = r.late;
        if (!r.immediate) return false;
        // A retained DSV is immutable and keeps its resource alive. Most draws
        // reuse this view, so no GetResource/QueryInterface/timer call is needed.
        if (m.depthSource == view && m.world && m.reverse == reverse) return true;
        if (GetTickCount64() < m.retryAfter) return false;
        ID3D11Resource *resource = nullptr;
        view->GetResource(&resource);
        if (!resource) return false;
        ID3D11Texture2D *world = nullptr;
        const HRESULT query = resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&world));
        Release(resource);
        if (FAILED(query)) return false;
        if (m.world == world && m.reverse == reverse)
        {
            RememberDepthSource(m, view);
            Release(world);
            return true;
        }
        // Never combine different views/depth buffers within one frame.
        if (m.pending)
        {
            Release(world);
            return false;
        }
        FreeLateFrame(m);
        D3D11_TEXTURE2D_DESC desc = {};
        world->GetDesc(&desc);
        D3D11_DEPTH_STENCIL_VIEW_DESC vd = {};
        view->GetDesc(&vd);
        if (desc.ArraySize != 1 || desc.MipLevels != 1 ||
            (vd.ViewDimension != D3D11_DSV_DIMENSION_TEXTURE2D && vd.ViewDimension !=
             D3D11_DSV_DIMENSION_TEXTURE2DMS))
        {
            Release(world);
            return false;
        }
        DXGI_FORMAT typeless = DXGI_FORMAT_UNKNOWN, readable = DXGI_FORMAT_UNKNOWN;
        float epsilonAbs = 0.0f, epsilonRel = 0.0f;
        switch (desc.Format)
        {
            case DXGI_FORMAT_R24G8_TYPELESS:
            case DXGI_FORMAT_D24_UNORM_S8_UINT:
                typeless = DXGI_FORMAT_R24G8_TYPELESS;
                readable = DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
                epsilonAbs = 2.0f / 16777215.0f;
                break;
            case DXGI_FORMAT_R32_TYPELESS:
            case DXGI_FORMAT_D32_FLOAT:
                typeless = DXGI_FORMAT_R32_TYPELESS;
                readable = DXGI_FORMAT_R32_FLOAT;
                epsilonRel = 4.8e-7f;
                break;
            case DXGI_FORMAT_R16_TYPELESS:
            case DXGI_FORMAT_D16_UNORM:
                typeless = DXGI_FORMAT_R16_TYPELESS;
                readable = DXGI_FORMAT_R16_UNORM;
                epsilonAbs = 2.0f / 65535.0f;
                break;
            case DXGI_FORMAT_R32G8X24_TYPELESS:
            case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
                typeless = DXGI_FORMAT_R32G8X24_TYPELESS;
                readable = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
                epsilonRel = 4.8e-7f;
                break;
            default: Release(world);
                return false;
        }
        ID3D11Device *d = nullptr;
        r.context->GetDevice(&d);
        if (!LateProgram(d, m))
        {
            // Preserve the real shader/device HRESULT; never overwrite it with E_FAIL.
            Release(d);
            Release(world);
            m.retryAfter = GetTickCount64() + 5000;
            return false;
        }
        HRESULT hr = S_OK;
        D3D11_TEXTURE2D_DESC copy = desc;
        copy.Format = typeless;
        copy.Usage = D3D11_USAGE_DEFAULT;
        copy.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        copy.CPUAccessFlags = copy.MiscFlags = 0;
        if (SUCCEEDED(hr)) hr = d->CreateTexture2D(&copy, nullptr, &m.worldCopy);
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = readable;
        sv.ViewDimension = desc.SampleDesc.Count > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D;
        if (desc.SampleDesc.Count == 1) sv.Texture2D.MipLevels = 1;
        if (SUCCEEDED(hr)) hr = d->CreateShaderResourceView(m.worldCopy, &sv, &m.worldView);
        D3D11_TEXTURE2D_DESC mask = {};
        mask.Width = desc.Width;
        mask.Height = desc.Height;
        mask.MipLevels = mask.ArraySize = 1;
        mask.SampleDesc.Count = 1;
        mask.Usage = D3D11_USAGE_DEFAULT;
        mask.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        for (unsigned i = 0; i < 2 && SUCCEEDED(hr); ++i)
        {
            mask.Format = i ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
            hr = d->CreateTexture2D(&mask, nullptr, &m.mask[i]);
            if (SUCCEEDED(hr)) hr = d->CreateRenderTargetView(m.mask[i], nullptr, &m.rtv[i]);
            if (SUCCEEDED(hr)) hr = d->CreateShaderResourceView(m.mask[i], nullptr, &m.srv[i]);
        }
        mask.Format = DXGI_FORMAT_D32_FLOAT;
        mask.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(hr)) hr = d->CreateTexture2D(&mask, nullptr, &m.depth);
        if (SUCCEEDED(hr)) hr = d->CreateDepthStencilView(m.depth, nullptr, &m.depthView);
        Release(d);
        if (FAILED(hr))
        {
            InterlockedExchange(&g_lateError, hr);
            Release(world);
            FreeLateFrame(m);
            m.retryAfter = GetTickCount64() + 5000;
            return false;
        }
        m.world = world;
        RememberDepthSource(m, view);
        m.retryAfter = 0;
        m.multisampled = desc.SampleDesc.Count > 1;
        m.reverse = reverse;
        m.epsilonAbs = epsilonAbs;
        m.epsilonRel = epsilonRel;
        return true;
    }

    // Occluded layers of one slot into the private mask. The first active layer
    // overwrites colour + pose depth; a second layer blends into colour only.
    bool CaptureLate(Resources &r, const ModelScope &scope, int slot, bool reverse,
                     ID3D11RenderTargetView *target, ID3D11DepthStencilView *depth,
                     const float (&view)[3], ID3D11RasterizerState *solid, ID3D11RasterizerState *wire,
                     const DrawArgs &a)
    {
        if (!LateFrame(r, depth, reverse))
        {
            InterlockedIncrement(&g_lateFailed);
            return false;
        }
        auto &m = r.late;
        // One mask belongs to one colour target; another target in the same frame draws inline instead.
        if (m.pending && m.target != target)
        {
            InterlockedIncrement(&g_lateFailed);
            return false;
        }
        if (!m.pending)
        {
            if (m.target != target)
            {
                target->AddRef();
                Release(m.target);
                m.target = target;
            }
            UINT viewports = 1;
            D3D11_VIEWPORT viewport = {};
            r.context->RSGetViewports(&viewports, &viewport);
            m.viewport = viewports ? viewport : D3D11_VIEWPORT{0, 0, 0, 0, 0, 1};
            m.depthReady = false;
            constexpr FLOAT clear[4] = {};
            r.context->ClearRenderTargetView(m.rtv[0], clear);
            r.context->ClearRenderTargetView(m.rtv[1], clear);
            r.context->ClearDepthStencilView(m.depthView, D3D11_CLEAR_DEPTH, reverse ? 0.0f : 1.0f, 0);
        }
        bool drew = false;
        __try
        {
            r.context->OMSetRenderTargets(2, m.rtv, m.depthView);
            r.context->PSSetShader(m.capture, nullptr, 0);
            r.context->PSSetConstantBuffers(13, 1, &r.color);
            for (unsigned layer = 0; layer < 2; ++layer)
            {
                const bool overlay = layer == 1;
                const auto &material = LayerOf(scope, slot, overlay);
                if (!ChamsMaterial::Active(material)) continue;
                ChamsMaterial::Constants constants = {};
                PackLayer(scope, slot, overlay, true, view, constants);
                if (!WriteConstants(r, constants)) continue;
                if (!drew)
                {
                    // Colour + geometric depth must be overwritten, never alpha-blended.
                    r.context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
                    r.context->OMSetDepthStencilState(m.z[reverse ? 1 : 0], 0);
                } else
                {
                    const bool additive = ChamsMaterial::BlendFor(material, true, true) == ChamsMaterial::BlendAdditive;
                    r.context->OMSetBlendState(m.overlayBlend[additive ? 1 : 0], nullptr, 0xFFFFFFFF);
                    r.context->OMSetDepthStencilState(m.zOverlay[reverse ? 1 : 0], 0);
                }
                r.context->RSSetState(material.wireframe ? wire : solid);
                NativeDraw(r.context, a);
                drew = true;
            }
            if (drew)
            {
                m.pending = true;
                InterlockedIncrement(&g_lateCaptured);
            }
        } __finally
        {
            r.context->OMSetRenderTargets(1, &target, depth);
        }
        return drew;
    }

    // Preserve world depth before a later viewmodel/postprocess pass clears it.
    // This callback never suppresses the engine's native clear.
    void SnapshotBeforeClear(ID3D11DeviceContext *context, ID3D11DepthStencilView *view, UINT flags)
    {
        if (!view || !(flags & D3D11_CLEAR_DEPTH) ||
            !InterlockedCompareExchange(&g_requested, 0, 0))
            return;
        const auto *scope = g_tls == TLS_OUT_OF_INDEXES ? nullptr : static_cast<const ModelScope *>(TlsGetValue(g_tls));
        // CaptureLate clears its PRIVATE depth while already holding g_gpuLock.
        if (scope && scope->busy) return;
        ID3D11Resource *resource = nullptr;
        ID3D11Texture2D *texture = nullptr;
        AcquireSRWLockExclusive(&g_gpuLock);
        __try
        {
            bool needed = false;
            for (auto &r: g_resources)
            {
                auto &m = r.late;
                if (r.context != context || !m.pending || m.depthReady) continue;
                needed = true;
                if (m.depthSource != view) continue;
                context->CopyResource(m.worldCopy, m.world);
                m.depthReady = true;
                InterlockedIncrement(&g_depthSnapshots);
                __leave;
            }
            // Most clears occur before a mask exists. Avoid COM queries there;
            // a different DSV of the same texture still takes the fallback below.
            if (!needed) __leave;
            view->GetResource(&resource);
            if (!resource || FAILED(resource->QueryInterface(__uuidof(ID3D11Texture2D),
                    reinterpret_cast<void **>(&texture))))
                __leave;
            for (auto &r: g_resources)
            {
                auto &m = r.late;
                if (r.context != context || !m.pending || m.depthReady || m.world != texture) continue;
                context->CopyResource(m.worldCopy, m.world);
                m.depthReady = true;
                InterlockedIncrement(&g_depthSnapshots);
            }
        } __finally
        {
            Release(texture);
            Release(resource);
            ReleaseSRWLockExclusive(&g_gpuLock);
        }
    }

    // viewport != nullptr: scene-time composite into the mask's own target, mask addressed by pixel.
    // viewport == nullptr: Present-time fallback over the whole target, mask addressed by UV.
    void CompositeLate(Resources &r, ID3D11RenderTargetView *target, const D3D11_VIEWPORT *viewport)
    {
        auto &m = r.late;
        if (!m.pending) return;
        m.pending = false; // Consume exactly once, including all failure paths.
        ID3D11DeviceContext1 *c1 = r.context1; // Borrowed while g_gpuLock is held.
        if (!c1 || !target)
        {
            InterlockedIncrement(&g_lateFailed);
            return;
        }
        D3D11_VIEWPORT vp = {};
        if (viewport) vp = *viewport;
        else
        {
            ID3D11Resource *resource = nullptr;
            ID3D11Texture2D *back = nullptr;
            target->GetResource(&resource);
            const HRESULT hr = resource
                                   ? resource->QueryInterface(__uuidof(ID3D11Texture2D),
                                                              reinterpret_cast<void **>(&back))
                                   : E_POINTER;
            Release(resource);
            if (FAILED(hr))
            {
                InterlockedIncrement(&g_lateFailed);
                return;
            }
            D3D11_TEXTURE2D_DESC desc = {};
            back->GetDesc(&desc);
            Release(back);
            vp = {0, 0, static_cast<FLOAT>(desc.Width), static_cast<FLOAT>(desc.Height), 0, 1};
        }
        ID3DDeviceContextState *previous = nullptr;
        __try
        {
            c1->SwapDeviceContextState(m.state, &previous);
            r.context->ClearState();
            // A pre-clear snapshot wins over the current buffer. If this frame never cleared
            // the world depth, copy it now.
            if (!m.depthReady) r.context->CopyResource(m.worldCopy, m.world);
            D3D11_MAPPED_SUBRESOURCE mapped = {};
            if (FAILED(r.context->Map(r.color, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                InterlockedIncrement(&g_lateFailed);
                __leave;
            }
            float *values = static_cast<float *>(mapped.pData);
            values[0] = m.reverse ? 1.0f : 0.0f;
            values[1] = viewport ? 1.0f : 0.0f;
            values[2] = m.epsilonAbs;
            values[3] = m.epsilonRel;
            for (unsigned i = 4; i < 20; ++i) values[i] = 0;
            r.context->Unmap(r.color, 0);
            r.context->RSSetViewports(1, &vp);
            r.context->RSSetState(m.raster);
            r.context->OMSetRenderTargets(1, &target, nullptr);
            r.context->OMSetBlendState(r.blend, nullptr, 0xFFFFFFFF);
            r.context->OMSetDepthStencilState(m.noDepth, 0);
            r.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            r.context->VSSetShader(m.vertex, nullptr, 0);
            r.context->PSSetShader(m.composite[m.multisampled ? 1 : 0], nullptr, 0);
            ID3D11ShaderResourceView *views[] = {m.srv[0], m.srv[1], m.worldView};
            r.context->PSSetShaderResources(0, 3, views);
            r.context->PSSetConstantBuffers(12, 1, &r.color);
            r.context->Draw(3, 0);
            InterlockedIncrement(&g_lateComposited);
        } __finally
        {
            r.context->ClearState(); // Drop RTV/SRV references before restoring the game.
            if (previous) c1->SwapDeviceContextState(previous, nullptr);
            Release(previous);
        }
    }

    // Scene colour/depth target of this frame's chams draws; ghosts render into it later.
    void RecordGhostTarget(Resources &r, ID3D11RenderTargetView *target, ID3D11DepthStencilView *depth,
                           const D3D11_VIEWPORT &viewport, bool reverse)
    {
        if (r.ghostTarget != target)
        {
            target->AddRef();
            Release(r.ghostTarget);
            r.ghostTarget = target;
        }
        if (r.ghostDepth != depth)
        {
            if (depth) depth->AddRef();
            Release(r.ghostDepth);
            r.ghostDepth = depth;
        }
        r.ghostViewport = viewport;
        r.ghostReverse = reverse;
        r.ghostPending = true;
    }

    void Draw(ID3D11DeviceContext *c, const DrawArgs &a)
    {
        const DWORD error = GetLastError();
        auto *scope = g_tls == TLS_OUT_OF_INDEXES ? nullptr : static_cast<ModelScope *>(TlsGetValue(g_tls));
        if (!scope || !scope->valid || scope->busy || !InterlockedCompareExchange(&g_requested, 0, 0))
        {
            SetLastError(error);
            NativeDraw(c, a);
            return;
        }
        scope->busy = true;
        AcquireSRWLockExclusive(&g_gpuLock);
        SavedState state = {};
        bool saved = false;
        ID3D11RenderTargetView *colorTarget = nullptr;
        ID3D11DepthStencilView *worldDepth = nullptr;
        __try
        {
            CountBand(scope->target.distance2, StatDraws);
            // No shadow/depth-only, MRT/G-buffer, UAV or non-triangle modification.
            ID3D11RenderTargetView *rt[8] = {};
            ID3D11DepthStencilView *ds = nullptr;
            c->OMGetRenderTargets(8, rt, &ds);
            bool colorPass = rt[0] && ds;
            ID3D11UnorderedAccessView *uav[D3D11_1_UAV_SLOT_COUNT] = {};
            Resources *r = FindResources(c);
            UINT slots = r ? r->uavSlots : D3D11_PS_CS_UAV_REGISTER_COUNT;
            if (!r)
            {
                ID3D11Device *viewDevice = nullptr;
                c->GetDevice(&viewDevice);
                if (viewDevice)
                    slots = viewDevice->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1
                                ? D3D11_1_UAV_SLOT_COUNT
                                : D3D11_PS_CS_UAV_REGISTER_COUNT;
                else colorPass = false;
                Release(viewDevice);
            }
            c->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, slots, uav);
            for (auto &v: uav)
            {
                if (v) colorPass = false;
                Release(v);
            }
            for (unsigned i = 1; i < 8; ++i) if (rt[i]) colorPass = false;
            colorTarget = rt[0];
            rt[0] = nullptr;
            worldDepth = ds;
            ds = nullptr;
            for (auto &v: rt) Release(v);
            D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
            c->IAGetPrimitiveTopology(&topology);
            if (!colorPass || (topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST && topology !=
                               D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP))
            {
                CountBand(scope->target.distance2, colorPass ? StatRejectTopology : StatRejectTarget);
                SetLastError(error);
                NativeDraw(c, a);
                __leave;
            }
            if (!r) r = GetResources(c);
            if (!r)
            {
                CountBand(scope->target.distance2, StatRejectResources);
                SetLastError(error);
                NativeDraw(c, a);
                __leave;
            }
            Save(*r, state);
            saved = true;
            D3D11_DEPTH_STENCIL_DESC depth = {};
            if (state.depth) state.depth->GetDesc(&depth);
            else
            {
                depth.DepthEnable = TRUE;
                depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
                depth.DepthFunc = D3D11_COMPARISON_LESS;
                depth.StencilReadMask = depth.StencilWriteMask = 255;
                depth.FrontFace = {
                    D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_STENCIL_OP_KEEP, D3D11_COMPARISON_ALWAYS
                };
                depth.BackFace = depth.FrontFace;
            }
            const auto &s = scope->options;
            const bool reverse = depth.DepthFunc == D3D11_COMPARISON_GREATER ||
                                 depth.DepthFunc == D3D11_COMPARISON_GREATER_EQUAL;
            D3D11_VIEWPORT viewport = {};
            UINT viewports = 1;
            c->RSGetViewports(&viewports, &viewport);
            const bool haveViewport = viewports && viewport.Width > 0 && viewport.Height > 0;
            if (scope->record && r->immediate && haveViewport)
                RecordGhostTarget(*r, colorTarget, worldDepth, viewport, reverse);
            const int visibleId = scope->visibleSlot, occludedId = scope->occludedSlot;
            if (visibleId < 0 && occludedId < 0)
            {
                SetLastError(error);
                NativeDraw(c, a);
                __leave;
            }
            const ChamsConfig::Slot *visibleSlot = visibleId >= 0 ? &s.slots[visibleId] : nullptr;
            const bool baseActive = visibleSlot && ChamsMaterial::Active(visibleSlot->base);
            const bool overlayActive = visibleSlot && ChamsMaterial::Active(visibleSlot->overlay);
            const bool textured = baseActive &&
                                  ChamsMaterial::BlendFor(visibleSlot->base, false, false) == ChamsMaterial::BlendMultiply;
            // Textured multiplies the native surface; other bases replace it unless preserveOriginal.
            const bool original = !baseActive || textured || s.preserveOriginal;
            ID3D11DepthStencilState *visible = nullptr, *hidden = nullptr, *overlayDepth = nullptr, *unused = nullptr;
            if (!state.shader || !depth.DepthEnable || !DepthStates(*r, depth, original, visible, hidden) ||
                !DepthStates(*r, depth, true, overlayDepth, unused))
            {
                CountBand(scope->target.distance2, StatRejectDepth);
                SetLastError(error);
                NativeDraw(c, a);
                __leave;
            }
            D3D11_RASTERIZER_DESC raster = {};
            if (state.raster) state.raster->GetDesc(&raster);
            else
            {
                raster.FillMode = D3D11_FILL_SOLID;
                raster.CullMode = D3D11_CULL_BACK;
                raster.DepthClipEnable = TRUE;
            }
            if (s.doubleSided) raster.CullMode = D3D11_CULL_NONE;
            raster.FillMode = D3D11_FILL_SOLID;
            ID3D11RasterizerState *solid = RasterState(*r, raster);
            raster.FillMode = D3D11_FILL_WIREFRAME;
            ID3D11RasterizerState *wire = RasterState(*r, raster);
            if (!solid || !wire)
            {
                CountBand(scope->target.distance2, StatRejectRaster);
                SetLastError(error);
                NativeDraw(c, a);
                __leave;
            }
            if (original)
            {
                SetLastError(error);
                NativeDraw(c, a);
            }
            float view[3] = {0, 0, 1};
            if (haveViewport)
            {
                view[0] = viewport.TopLeftX + viewport.Width * 0.5f;
                view[1] = viewport.TopLeftY + viewport.Height * 0.5f;
                view[2] = viewport.Height * 0.866f;
            }
            if (occludedId >= 0)
            {
                c->SetPredication(nullptr, FALSE);
                if (CaptureLate(*r, *scope, occludedId, reverse, colorTarget, worldDepth, view, solid, wire, a))
                    CountBand(scope->target.distance2, StatMasked);
                else
                {
                    CountBand(scope->target.distance2, StatMaskFailed);
                    // Inline fallback: strict-inverse test against the live depth buffer.
                    DrawLayer(*r, *scope, occludedId, false, true, hidden, state.stencilRef, state.sampleMask,
                              view, solid, wire, a);
                    DrawLayer(*r, *scope, occludedId, true, true, hidden, state.stencilRef, state.sampleMask,
                              view, solid, wire, a);
                }
                c->SetPredication(state.predicate, state.predicateValue);
            }
            if (visibleId >= 0)
            {
                bool drew = false;
                if (baseActive)
                {
                    drew = DrawLayer(*r, *scope, visibleId, false, false, visible, state.stencilRef,
                                     state.sampleMask, view, solid, wire, a);
                    if (drew) CountBand(scope->target.distance2, StatTinted);
                    else if (!original)
                    {
                        // The native surface was skipped and the replacement failed: draw native instead.
                        Restore(c, state);
                        saved = false;
                        SetLastError(error);
                        NativeDraw(c, a);
                        __leave;
                    }
                }
                if (overlayActive &&
                    DrawLayer(*r, *scope, visibleId, true, false, overlayDepth, state.stencilRef,
                              state.sampleMask, view, solid, wire, a) && !drew)
                    CountBand(scope->target.distance2, StatTinted);
            }
        } __finally
        {
            const DWORD nativeError = GetLastError();
            if (saved) Restore(c, state);
            Release(colorTarget);
            Release(worldDepth);
            ReleaseSRWLockExclusive(&g_gpuLock);
            scope->busy = false;
            SetLastError(nativeError);
        }
    }

    // Each retained entry gets a distinct callback specialization. The binding is
    // immutable after publication and survives disable/re-enable and context forwarding.
    template<unsigned Route>
    void STDMETHODCALLTYPE DrawIndexed(ID3D11DeviceContext *c, UINT count, UINT start, INT base)
    {
        DrawArgs a = {};
        a.native = g_hooks[Route].native;
        a.kind = 12;
        a.a = count;
        a.b = start;
        a.base = base;
        Draw(c, a);
    }

    template<unsigned Route>
    void STDMETHODCALLTYPE DrawInstanced(ID3D11DeviceContext *c, UINT count, UINT instances, UINT start, INT base,
                                         UINT first)
    {
        DrawArgs a = {};
        a.native = g_hooks[Route].native;
        a.kind = 20;
        a.a = count;
        a.b = instances;
        a.c = start;
        a.base = base;
        a.d = first;
        Draw(c, a);
    }

    template<unsigned Route>
    void STDMETHODCALLTYPE DrawIndirect(ID3D11DeviceContext *c, ID3D11Buffer *buffer, UINT offset)
    {
        DrawArgs a = {};
        a.native = g_hooks[Route].native;
        a.kind = 39;
        a.indirect = buffer;
        a.a = offset;
        Draw(c, a);
    }

    template<unsigned Route>
    void STDMETHODCALLTYPE ClearDepth(ID3D11DeviceContext *c, ID3D11DepthStencilView *view,
                                      UINT flags, FLOAT depth, UINT8 stencil)
    {
        const DWORD error = GetLastError();
        __try
        {
            SnapshotBeforeClear(c, view, flags);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            // Diagnostics must not suppress the engine's native clear.
            InterlockedIncrement(&g_lateFailed);
        }
        SetLastError(error);
        // The wide retained bridge preserves XMM3 (depth) and copies stack arg5
        // (stencil). Bind the native entry by route, never by mutable vtable.
        using Fn = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, ID3D11DepthStencilView *, UINT, FLOAT, UINT8);
        reinterpret_cast<Fn>(g_hooks[Route].native)(c, view, flags, depth, stencil);
    }

    template<unsigned Route>
    void *DrawCallback(unsigned slot)
    {
        static_assert(Route < kHooks, "Draw route out of range");
        if (slot == 12) return reinterpret_cast<void *>(DrawIndexed<Route>);
        if (slot == 20) return reinterpret_cast<void *>(DrawInstanced<Route>);
        if (slot == 39) return reinterpret_cast<void *>(DrawIndirect<Route>);
        if (slot == 53) return reinterpret_cast<void *>(ClearDepth<Route>);
        return nullptr;
    }

    void *DrawCallback(unsigned route, unsigned slot)
    {
        static_assert(kHooks == 18, "Update the retained draw callback routes");
        switch (route)
        {
            case 0: return DrawCallback<0>(slot);
            case 1: return DrawCallback<1>(slot);
            case 2: return DrawCallback<2>(slot);
            case 3: return DrawCallback<3>(slot);
            case 4: return DrawCallback<4>(slot);
            case 5: return DrawCallback<5>(slot);
            case 6: return DrawCallback<6>(slot);
            case 7: return DrawCallback<7>(slot);
            case 8: return DrawCallback<8>(slot);
            case 9: return DrawCallback<9>(slot);
            case 10: return DrawCallback<10>(slot);
            case 11: return DrawCallback<11>(slot);
            case 12: return DrawCallback<12>(slot);
            case 13: return DrawCallback<13>(slot);
            case 14: return DrawCallback<14>(slot);
            case 15: return DrawCallback<15>(slot);
            case 16: return DrawCallback<16>(slot);
            case 17: return DrawCallback<17>(slot);
            default: return nullptr;
        }
    }

    // Shared by Chams::BeginList and the sorted-list hook. allowed=true marks a colour pass.
    void BeginPass(uintptr_t scene, bool allowed, Chams::ListScope &scope)
    {
        scope = {-1, 0};
        AcquireSRWLockExclusive(&g_passLock);
        for (LONG i = 0; i < 8; ++i)
            if (!g_passes[i].scene)
            {
                auto &p = g_passes[i];
                p.generation = ++g_passGeneration;
                p.scene = scene;
                p.allowed = allowed;
                scope = {i, p.generation};
                break;
            }
        ReleaseSRWLockExclusive(&g_passLock);
    }

    // IDA sub_7FF6100EBFE0(scene, driver, list, consume): the distance-sorted list drawer used only by
    // NovaSceneManager_RenderGeometryBuckets (+1096 at stage 0x8; +928/+952 and a temporary list at
    // stage 0x200). Every caller is a main colour pass, but none goes through DrawMaterialList, so
    // models here (typically far-away players) had no pass scope and were never tinted.
    LONGLONG __fastcall SortedList(uintptr_t scene, uintptr_t driver, uintptr_t list, uintptr_t consume)
    {
        using Fn = LONGLONG(__fastcall *)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
        const auto native = reinterpret_cast<Fn>(VisualHookSupport::Native(g_sorted));
        if (!InterlockedCompareExchange(&g_requested, 0, 0)) return native(scene, driver, list, consume);
        const DWORD error = GetLastError();
        InterlockedIncrement(&g_sortedCalls);
        Chams::ListScope scope = {-1, 0};
        BeginPass(scene, true, scope);
        LONGLONG result = 0;
        __try
        {
            SetLastError(error);
            result = native(scene, driver, list, consume);
        } __finally
        {
            const DWORD nativeError = GetLastError();
            Chams::EndList(scope);
            SetLastError(nativeError);
        }
        return result;
    }

    // IDA sub_7FF6100EBFE0 entry, 42 bytes, unique in .text.
    constexpr BYTE kSortedPattern[] = {
        0x4C, 0x8B, 0xDC, 0x57, 0x48, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00, 0x49, 0x89, 0x5B,
        0xF0, 0x48, 0xB8, 0x67, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x49, 0x89, 0x6B,
        0xE8, 0x48, 0x8B, 0xD9, 0xC7, 0x81, 0x5C, 0x02, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00
    };
    constexpr char kSortedMask[] = "******************************************";
    static_assert(sizeof(kSortedPattern) == sizeof(kSortedMask) - 1, "Sorted AOB/mask mismatch");

    bool PrepareSorted()
    {
        if (g_sorted) return true;
        const uintptr_t site = Memory::FindUniquePattern(GAME_MODULE, kSortedPattern, kSortedMask);
        if (!site || VisualHookSupport::Entry(site) != site)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        constexpr BYTE prologue[] = {0x4C, 0x8B, 0xDC, 0x57, 0x48, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00};
        return VisualHookSupport::Prepare(g_sorted, site, prologue, sizeof(prologue),
                                          reinterpret_cast<void *>(SortedList));
    }

    void CompositePendingScene()
    {
        AcquireSRWLockExclusive(&g_gpuLock);
        __try
        {
            for (auto &r: g_resources)
            {
                auto &m = r.late;
                if (!r.context || !r.immediate || !m.pending || !m.target ||
                    !(m.viewport.Width > 0) || !(m.viewport.Height > 0))
                    continue;
                CompositeLate(r, m.target, &m.viewport);
                InterlockedIncrement(&g_sceneComposited);
            }
        } __finally
        {
            ReleaseSRWLockExclusive(&g_gpuLock);
        }
    }

    void RenderPendingGhosts()
    {
        const auto options = Options();
        const bool wanted = GhostsWanted(options);
        AcquireSRWLockExclusive(&g_gpuLock);
        __try
        {
            for (auto &r: g_resources)
            {
                if (!r.context || !r.immediate || !r.ghostPending || !r.ghostTarget) continue;
                r.ghostPending = false;
                if (wanted)
                    ChamsGhost::Render(r.context, r.context1, r.ghostTarget, r.ghostDepth, r.ghostViewport,
                                       r.ghostReverse, options);
            }
        } __finally
        {
            ReleaseSRWLockExclusive(&g_gpuLock);
        }
    }

    bool PrepareContext(ID3D11DeviceContext *c)
    {
        constexpr unsigned slots[] = {12, 20, 39, 53};
        for (unsigned n = 0; n < 4; ++n)
        {
            const auto entry = reinterpret_cast<uintptr_t>((*reinterpret_cast<void ***>(c))[slots[n]]);
            LONG i = 0, count = InterlockedCompareExchange(&g_hookCount, 0, 0);
            for (; i < count; ++i) if (g_hooks[i].entry == entry) break;
            if (i < count)
            {
                if (g_hooks[i].slot != slots[n]) return false;
                continue;
            }
            if (count >= static_cast<LONG>(kHooks))
            {
                SetLastError(ERROR_TOO_MANY_CMDS);
                return false;
            }
            BYTE bytes[32] = {};
            if (!DetourRead(entry, bytes, sizeof(bytes))) return false;
            SIZE_T span = 0;
            while (span < 5)
            {
                hde64s ins = {};
                hde64_disasm(bytes + span, &ins);
                if (!ins.len || (ins.flags & F_ERROR)) return false;
                span += ins.len;
            }
            if (span > 16) return false;
            auto &hook = g_hooks[count];
            void *callback = DrawCallback(static_cast<unsigned>(count), slots[n]);
            if (!callback)
            {
                SetLastError(ERROR_INVALID_PARAMETER);
                return false;
            }
            if (!VisualHookSupport::PrepareWide(hook.bridge, entry, bytes, span, callback)) return false;
            const uintptr_t native = VisualHookSupport::Native(hook.bridge);
            if (!native)
            {
                SetLastError(ERROR_INVALID_ADDRESS);
                return false;
            }
            // Publish only complete bindings; retained slots are never recycled.
            hook.native = native;
            hook.entry = entry;
            hook.slot = slots[n];
            InterlockedExchange(&g_hookCount, count + 1);
        }
        return true;
    }

    bool CompileShader()
    {
        if (g_bytecode && g_materialCode) return true;
        static constexpr char shader[] = CHAMS_SURFACE_HLSL;
        const char *entries[] = {"SurfacePS", "TexturedPS"};
        ID3DBlob **outputs[] = {&g_bytecode, &g_materialCode};
        for (unsigned i = 0; i < 2; ++i)
        {
            if (*outputs[i]) continue;
            ID3DBlob *errors = nullptr;
            const HRESULT hr = D3DCompile(shader, sizeof(shader) - 1, "ChamsSurface", nullptr, nullptr,
                                          entries[i], "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, outputs[i],
                                          &errors);
            if (FAILED(hr) || !*outputs[i])
            {
                if (errors && errors->GetBufferPointer())
                    DllLogger::Log("CHAMS:SHADER", static_cast<const char *>(errors->GetBufferPointer()));
                Release(errors);
                Release(g_bytecode);
                Release(g_materialCode);
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            Release(errors);
        }
        return true;
    }

    bool PrepareGraphics()
    {
        if (!g_hint)
        {
            SetLastError(ERROR_NOT_READY);
            return false;
        }
        if (!CompileShader() || !CompileLateShaders() || !PrepareContext(g_hint)) return false;
        // Optional: without ghost bytecode only backtrack / on-shot ghosts are unavailable.
        if (!ChamsGhost::Compile()) DllLogger::Log("CHAMS:GHOST", "ghost shaders unavailable");
        ID3D11Device *device = nullptr;
        ID3D11DeviceContext *deferred = nullptr;
        g_hint->GetDevice(&device);
        const HRESULT hr = device->CreateDeferredContext(0, &deferred);
        Release(device);
        // Some devices do not expose deferred contexts; their immediate route remains valid.
        const bool ok = FAILED(hr) || (deferred && PrepareContext(deferred));
        Release(deferred);
        return ok;
    }

    bool DisableHooks()
    {
        // Drain the supplemental collector before any route it can call.
        bool ok = VisualHookSupport::Disable(g_traverse);
        if (!ChamsTargets::DisableShotHook()) ok = false;
        if (!VisualHookSupport::Disable(g_sorted)) ok = false;
        if (SceneStage::Release(SceneStage::ClientChams)) g_bucketsReady = false;
        else ok = false;
        if (!VisualHookSupport::Disable(g_mesh)) ok = false;
        if (!VisualHookSupport::Disable(g_cull)) ok = false;
        for (LONG i = 0; i < InterlockedCompareExchange(&g_hookCount, 0, 0); ++i)
            if (!VisualHookSupport::Disable(g_hooks[i].bridge)) ok = false;
        return ok;
    }

    void FreeResources()
    {
        AcquireSRWLockExclusive(&g_gpuLock);
        for (auto &r: g_resources)
        {
            FreeLate(r.late);
            for (auto &p: r.depth)
            {
                Release(p.visible);
                Release(p.occluded);
            }
            for (auto &p: r.raster) Release(p.state);
            Release(r.shader);
            Release(r.material);
            Release(r.color);
            Release(r.blend);
            Release(r.multiply);
            Release(r.additive);
            Release(r.ghostTarget);
            Release(r.ghostDepth);
            Release(r.context1);
            Release(r.context);
            r = {};
        }
        Release(g_bytecode);
        Release(g_materialCode);
        for (auto &blob: g_lateCode) Release(blob);
        ChamsGhost::Free();
        ReleaseSRWLockExclusive(&g_gpuLock);
    }
} // namespace

void Chams::SetOptions(const ChamsConfig::Settings &settings)
{
    AcquireSRWLockExclusive(&g_optionsLock);
    g_options = ChamsConfig::Normalize(settings);
    ReleaseSRWLockExclusive(&g_optionsLock);
}

void Chams::OnSceneStage(UINT_PTR scene)
{
    (void) scene;
    if (!InterlockedCompareExchange(&g_requested, 0, 0)) return;
    const DWORD error = GetLastError();
    __try
    {
        CompositePendingScene();
        RenderPendingGhosts();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        InterlockedIncrement(&g_lateFailed);
    }
    SetLastError(error);
}

void Chams::OnGraphics(ID3D11DeviceContext *context)
{
    if (!context || InterlockedCompareExchange(&g_shutdown, 0, 0)) return;
    AcquireSRWLockExclusive(&g_lifecycle);
    if (!InterlockedCompareExchange(&g_shutdown, 0, 0) && g_hint != context)
    {
        context->AddRef();
        Release(g_hint);
        g_hint = context;
        if (InterlockedCompareExchange(&g_requested, 0, 0) && PrepareGraphics())
            for (LONG i = 0; i < InterlockedCompareExchange(&g_hookCount, 0, 0); ++i)
                VisualHookSupport::Enable(
                    g_hooks[i].bridge);
    }
    ReleaseSRWLockExclusive(&g_lifecycle);
}

void Chams::Composite(ID3D11DeviceContext *context, ID3D11RenderTargetView *target)
{
    if (!context || !target || !InterlockedCompareExchange(&g_requested, 0, 0)) return;
    const DWORD error = GetLastError();
    AcquireSRWLockExclusive(&g_gpuLock);
    __try
    {
        for (auto &r: g_resources) if (r.context == context) CompositeLate(r, target, nullptr);
    } __finally
    {
        ReleaseSRWLockExclusive(&g_gpuLock);
        SetLastError(error);
    }
}

void Chams::Tick()
{
    if (!InterlockedCompareExchange(&g_requested, 0, 0)) return;
    AcquireSRWLockExclusive(&g_lifecycle);
    __try
    {
        const ULONGLONG now = GetTickCount64();
        if (now - g_logTick >= 5000)
        {
            char message[128] = {};
            SIZE_T used = 0;
            AppendLogValue(message, sizeof(message), used, "mesh=", InterlockedExchange(&g_meshCalls, 0));
            AppendLogValue(message, sizeof(message), used, " matched=", InterlockedExchange(&g_matches, 0));
            AppendLogValue(message, sizeof(message), used, " tint_passes=", InterlockedExchange(&g_tinted, 0));
            AppendLogValue(message, sizeof(message), used, " targets=", g_lastTargetCount);
            AppendLogValue(message, sizeof(message), used, " cull_fix=", InterlockedExchange(&g_cullOverrides, 0));
            DllLogger::Log("CHAMS", message);
            // The shared logger stores a bounded message; keep diagnostics separate.
            used = 0;
            message[0] = '\0';
            AppendLogValue(message, sizeof(message), used, "stage=", InterlockedCompareExchange(&g_lateStage, 0, 0));
            AppendLogValue(message, sizeof(message), used, " error=", InterlockedCompareExchange(&g_lateError, 0, 0));
            AppendLogValue(message, sizeof(message), used, " mask=", InterlockedExchange(&g_lateCaptured, 0));
            AppendLogValue(message, sizeof(message), used, " composite=", InterlockedExchange(&g_lateComposited, 0));
            AppendLogValue(message, sizeof(message), used, " failed=", InterlockedExchange(&g_lateFailed, 0));
            AppendLogValue(message, sizeof(message), used, " depth_snap=", InterlockedExchange(&g_depthSnapshots, 0));
            AppendLogValue(message, sizeof(message), used, " scene=", InterlockedExchange(&g_sceneComposited, 0));
            DllLogger::Log("CHAMS:LATE", message);
            used = 0;
            message[0] = '\0';
            AppendLogValue(message, sizeof(message), used, "roots=", InterlockedExchange(&g_hiddenRoots, 0));
            AppendLogValue(message, sizeof(message), used, " registrations=", InterlockedExchange(&g_hiddenNodes, 0));
            AppendLogValue(message, sizeof(message), used, " camera_tests=",
                           InterlockedExchange(&g_hiddenCameraTests, 0));
            AppendLogValue(message, sizeof(message), used, " fault=", InterlockedCompareExchange(&g_hiddenFault, 0, 0));
            DllLogger::Log("CHAMS:QUEUE", message);
            ChamsTargets::Stats ts = {};
            ChamsTargets::ReadStats(ts);
            used = 0;
            message[0] = '\0';
            AppendLogValue(message, sizeof(message), used, "en=", ts.enemies);
            AppendLogValue(message, sizeof(message), used, " al=", ts.allies);
            AppendLogValue(message, sizeof(message), used, " lo=", ts.locals);
            AppendLogValue(message, sizeof(message), used, " rd=", ts.ragdolls);
            AppendLogValue(message, sizeof(message), used, " dw=", ts.drops);
            AppendLogValue(message, sizeof(message), used, " pj=", ts.projectiles);
            AppendLogValue(message, sizeof(message), used, " sorted_hook=", g_sortedReady ? 1 : 0);
            AppendLogValue(message, sizeof(message), used, " sorted=", InterlockedExchange(&g_sortedCalls, 0));
            DllLogger::Log("CHAMS:TARGETS", message);
            used = 0;
            message[0] = '\0';
            static const char *const kKindLabels[ChamsTargets::KindCount] = {
                "e=", " a=", " lb=", " lv=", " rd=", " dw=", " pj="
            };
            for (unsigned k = 0; k < ChamsTargets::KindCount; ++k)
                AppendLogValue(message, sizeof(message), used, kKindLabels[k], InterlockedExchange(&g_kindMatches[k], 0));
            DllLogger::Log("CHAMS:KINDS", message);
            ChamsGhost::Stats gs = {};
            ChamsGhost::ReadStats(gs);
            used = 0;
            message[0] = '\0';
            AppendLogValue(message, sizeof(message), used, "hist=", ts.histories);
            AppendLogValue(message, sizeof(message), used, " shotg=", ts.shotGhosts);
            AppendLogValue(message, sizeof(message), used, " shots=", ts.shotCalls);
            AppendLogValue(message, sizeof(message), used, " remote=", ts.remoteShots);
            AppendLogValue(message, sizeof(message), used, " hook=", ts.shotHook);
            AppendLogValue(message, sizeof(message), used, " frames=", gs.frames);
            AppendLogValue(message, sizeof(message), used, " ghosts=", gs.ghosts);
            AppendLogValue(message, sizeof(message), used, " inst=", gs.instances);
            AppendLogValue(message, sizeof(message), used, " fail=", gs.failures);
            DllLogger::Log("CHAMS:GHOST", message);
            WorldObjects::Stats ws = {};
            WorldObjects::ReadStats(ws);
            used = 0;
            message[0] = '\0';
            AppendLogValue(message, sizeof(message), used, "pools=", ws.pools);
            AppendLogValue(message, sizeof(message), used, " pickup_pools=", ws.pickupPools);
            AppendLogValue(message, sizeof(message), used, " pending=", ws.pendingPools);
            AppendLogValue(message, sizeof(message), used, " pickups=", ws.pickups);
            AppendLogValue(message, sizeof(message), used, " rejected=", ws.rejected);
            DllLogger::Log("CHAMS:WORLD", message);
            used = 0;
            message[0] = '\0';
            AppendLogValue(message, sizeof(message), used, "clock=", ts.netClock);
            AppendLogValue(message, sizeof(message), used, " delay_avg=", ts.delayAvg);
            AppendLogValue(message, sizeof(message), used, " delay_max=", ts.delayMax);
            DllLogger::Log("CHAMS:NET", message);
            if (!g_legendLogged)
            {
                DllLogger::Log("CHAMS:LEGEND", "tg=targets id=identified pn=no_pass pd=pass_denied dr=draws");
                DllLogger::Log("CHAMS:LEGEND",
                               "rt=rej_target rp=rej_topo rr=rej_res rd=rej_depth rs=rej_raster ti=tint mk=mask mf=mask_fail");
                g_legendLogged = true;
            }
            static const char *const kBandTags[kBands][2] = {
                {"CHAMS:NEAR:A", "CHAMS:NEAR:B"},
                {"CHAMS:MID:A", "CHAMS:MID:B"},
                {"CHAMS:FAR:A", "CHAMS:FAR:B"}
            };
            for (unsigned b = 0; b < kBands; ++b)
            {
                volatile LONG *stats = g_bandStats[b];
                used = 0;
                message[0] = '\0';
                AppendLogValue(message, sizeof(message), used, "tg=", InterlockedCompareExchange(&g_bandTargets[b], 0, 0));
                AppendLogValue(message, sizeof(message), used, " id=", InterlockedExchange(&stats[StatIdentified], 0));
                AppendLogValue(message, sizeof(message), used, " pn=", InterlockedExchange(&stats[StatPassNone], 0));
                AppendLogValue(message, sizeof(message), used, " pd=", InterlockedExchange(&stats[StatPassDenied], 0));
                AppendLogValue(message, sizeof(message), used, " dr=", InterlockedExchange(&stats[StatDraws], 0));
                DllLogger::Log(kBandTags[b][0], message);
                used = 0;
                message[0] = '\0';
                AppendLogValue(message, sizeof(message), used, "rt=", InterlockedExchange(&stats[StatRejectTarget], 0));
                AppendLogValue(message, sizeof(message), used, " rp=", InterlockedExchange(&stats[StatRejectTopology], 0));
                AppendLogValue(message, sizeof(message), used, " rr=", InterlockedExchange(&stats[StatRejectResources], 0));
                AppendLogValue(message, sizeof(message), used, " rd=", InterlockedExchange(&stats[StatRejectDepth], 0));
                AppendLogValue(message, sizeof(message), used, " rs=", InterlockedExchange(&stats[StatRejectRaster], 0));
                AppendLogValue(message, sizeof(message), used, " ti=", InterlockedExchange(&stats[StatTinted], 0));
                AppendLogValue(message, sizeof(message), used, " mk=", InterlockedExchange(&stats[StatMasked], 0));
                AppendLogValue(message, sizeof(message), used, " mf=", InterlockedExchange(&stats[StatMaskFailed], 0));
                DllLogger::Log(kBandTags[b][1], message);
            }
            g_logTick = now;
        }
        ChamsTargets::Refresh(Options());
        if (now - g_bandTick < 100) __leave;
        g_bandTick = now;
        Target current[ChamsTargets::kCapacity] = {};
        const unsigned count = ChamsTargets::Copy(current, ChamsTargets::kCapacity);
        g_lastTargetCount = static_cast<LONG>(count);
        LONG bands[kBands] = {};
        for (unsigned i = 0; i < count; ++i)
            if (current[i].kind == ChamsTargets::KindEnemy || current[i].kind == ChamsTargets::KindAlly)
                ++bands[DistanceBand(current[i].distance2)];
        for (unsigned b = 0; b < kBands; ++b) InterlockedExchange(&g_bandTargets[b], bands[b]);
    } __finally
    {
        ReleaseSRWLockExclusive(&g_lifecycle);
    }
}

void Chams::BeginList(UINT_PTR scene, UINT_PTR list, ListScope &scope)
{
    scope = {-1, 0};
    if (!InterlockedCompareExchange(&g_requested, 0, 0)) return;
    uintptr_t extra = 0;
    if (!Memory::SafeReadPtr(scene + 0x388, extra)) return;
    // Separate outline/mask buckets are not the main color target. No replays or
    // overrides there; ordinary material lists carry the live world depth buffer.
    const bool allowed = list == scene + 312 || list == scene + 1072 ||
                         list == scene + 1144 || (extra && list == extra);
    BeginPass(scene, allowed, scope);
}

void Chams::EndList(const ListScope &scope)
{
    if (scope.slot < 0 || scope.slot >= 8) return;
    AcquireSRWLockExclusive(&g_passLock);
    auto &p = g_passes[scope.slot];
    if (p.generation == scope.generation)
    {
        p.scene = 0;
        p.allowed = false;
    }
    ReleaseSRWLockExclusive(&g_passLock);
}

bool Chams::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    if (InterlockedCompareExchange(&g_shutdown, 0, 0))
    {
        ReleaseSRWLockExclusive(&g_lifecycle);
        SetLastError(ERROR_SHUTDOWN_IN_PROGRESS);
        return false;
    }
    bool ok = true;
    if (g_tls == TLS_OUT_OF_INDEXES)
    {
        g_tls = TlsAlloc();
        ok = g_tls != TLS_OUT_OF_INDEXES;
    }
    if (ok && g_submitTls == TLS_OUT_OF_INDEXES)
    {
        g_submitTls = TlsAlloc();
        ok = g_submitTls != TLS_OUT_OF_INDEXES;
    }
    if (ok && !g_mesh)
    {
        const uintptr_t site = Memory::FindUniquePattern(GAME_MODULE, kMeshDrawPattern, kMeshDrawMask);
        const uintptr_t entry = VisualHookSupport::Entry(site);
        constexpr BYTE prologue[] = {0x40, 0x53, 0x56, 0x57, 0x48, 0x83, 0xEC, 0x60};
        ok = site && entry == site && VisualHookSupport::Prepare(g_mesh, entry, prologue, sizeof(prologue),
                                                                 reinterpret_cast<void *>(MeshDraw));
    }
    if (ok) ok = PrepareCull() && PrepareHiddenSubmission() && PrepareGraphics();
    if (ok)
    {
        g_sortedReady = PrepareSorted();
        g_shotReady = ChamsTargets::PrepareShotHook();
        SetLastError(ERROR_SUCCESS);
    }
    if (ok)
    {
        ok = Wallhack::AcquireModelQueue();
        g_queueLease = ok;
    }
    for (LONG i = 0; ok && i < InterlockedCompareExchange(&g_hookCount, 0, 0); ++i)
        ok = VisualHookSupport::Enable(g_hooks[i].bridge);
    if (ok) ok = VisualHookSupport::Enable(g_mesh);
    if (ok) ok = VisualHookSupport::Enable(g_cull);
    if (ok)
    {
        InterlockedExchange(&g_hiddenFault, 0);
        ok = VisualHookSupport::Enable(g_traverse);
    }
    // Optional: a missing or failed scene hook leaves the Present-time composite as the only path.
    if (ok)
    {
        g_bucketsReady = SceneStage::Acquire(SceneStage::ClientChams);
        SetLastError(ERROR_SUCCESS);
    }
    if (ok && g_sortedReady && !VisualHookSupport::Enable(g_sorted))
    {
        g_sortedReady = false;
        SetLastError(ERROR_SUCCESS);
    }
    if (ok && g_shotReady && !ChamsTargets::EnableShotHook())
    {
        g_shotReady = false;
        SetLastError(ERROR_SUCCESS);
    }
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    InterlockedExchange(&g_requested, ok ? 1 : 0);
    if (!ok)
    {
        DisableHooks();
        if (g_queueLease && Wallhack::ReleaseModelQueue()) g_queueLease = false;
    }
    isEnabled = ok;
    char message[96] = {};
    SIZE_T used = 0;
    AppendLogValue(message, sizeof(message), used, "install=", ok ? 1 : 0);
    AppendLogValue(message, sizeof(message), used, " error=", error);
    AppendLogValue(message, sizeof(message), used, " gpu_routes=", InterlockedCompareExchange(&g_hookCount, 0, 0));
    AppendLogValue(message, sizeof(message), used, " scene_hook=", g_bucketsReady ? 1 : 0);
    AppendLogValue(message, sizeof(message), used, " sorted_hook=", g_sortedReady ? 1 : 0);
    AppendLogValue(message, sizeof(message), used, " shot_hook=", g_shotReady ? 1 : 0);
    DllLogger::Log("CHAMS", message);
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool Chams::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    InterlockedExchange(&g_requested, 0);
    bool ok = DisableHooks();
    if (g_queueLease)
    {
        if (Wallhack::ReleaseModelQueue()) g_queueLease = false;
        else ok = false;
    }
    if (ok)
    {
        FreeResources();
        Release(g_hint);
        // Retain the TLS index: delayed, gate-disabled engine entry stubs cannot
        // reference the DLL, and later re-enables never observe a recycled slot.
        AcquireSRWLockExclusive(&g_submitLock);
        for (auto &stamp: g_submitStamps) stamp = {};
        ReleaseSRWLockExclusive(&g_submitLock);
        ChamsTargets::Clear();
        for (auto &k: g_kindMatches) InterlockedExchange(&k, 0);
        g_lastTargetCount = 0;
    }
    isEnabled = false;
    ReleaseSRWLockExclusive(&g_lifecycle);
    return ok;
}

bool Chams::TryShutdown()
{
    InterlockedExchange(&g_shutdown, 1); // No late Present may retain a new context.
    if (!TryUninstall()) return false;
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = true;
    if (g_tls != TLS_OUT_OF_INDEXES)
    {
        if (TlsFree(g_tls)) g_tls = TLS_OUT_OF_INDEXES;
        else ok = false;
    }
    if (g_submitTls != TLS_OUT_OF_INDEXES)
    {
        if (TlsFree(g_submitTls)) g_submitTls = TLS_OUT_OF_INDEXES;
        else ok = false;
    }
    ReleaseSRWLockExclusive(&g_lifecycle);
    return ok;
}

void Chams::Install()
{
    TryInstall();
}

void Chams::Uninstall()
{
    TryUninstall();
}
