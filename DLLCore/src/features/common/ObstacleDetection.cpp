#include "ObstacleDetection.h"
#include "features.h"
#include "memory.h"
#include <Windows.h>
#include <math.h>
#include <stdint.h>

typedef bool (*BulletRayTestFunc)(void *traceManager, const float *startPos,
                                  const float *endPos, float *hitPosOut,
                                  float *normalOut, void *hitEntityOut,
                                  int filterGroup, int filterMask);

static constexpr BYTE RAY_TEST_PATTERN[] = {
    0x48, 0x8B, 0xC4, // mov rax, rsp
    0x48, 0x89, 0x58, 0x00, // mov [rax+10h], rbx
    0x55, // push rbp
    0x56, // push rsi
    0x57, // push rdi
    0x41, 0x54, // push r12
    0x41, 0x55, // push r13
    0x41, 0x56, // push r14
    0x41, 0x57, // push r15
    0x48, 0x8D, 0x68, 0x00, // lea rbp, [rax-78h]
    0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 140h
    0x0F, 0x29, 0x70, 0x00, // movaps xmmword ptr [rax-48h], xmm6
    0x0F, 0x29, 0x78, 0x00, // movaps xmmword ptr [rax-58h], xmm7
    0x44, 0x0F, 0x29, 0x40, 0x00, // movaps xmmword ptr [rax-68h], xmm8
    0x44, 0x0F, 0x29, 0x48, 0x00, // movaps xmmword ptr [rax-78h], xmm9
    0x44, 0x0F, 0x29, 0x90, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-88h], xmm10
    0x44, 0x0F, 0x29, 0x98, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-98h], xmm11
    0x44, 0x0F, 0x29, 0xA0, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-0A8h], xmm12
    0x44, 0x0F, 0x29, 0xA8, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-0B8h], xmm13
    0x44, 0x0F, 0x29, 0xB0, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [rax-0C8h], xmm14
    0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
};
static constexpr char RAY_TEST_MASK[] =
        "***" // mov rax, rsp
        "***?" // mov [rax+10h], rbx
        "*" // push rbp
        "*" // push rsi
        "*" // push rdi
        "**" // push r12
        "**" // push r13
        "**" // push r14
        "**" // push r15
        "***?" // lea rbp, [rax-78h]
        "***????" // sub rsp, 140h
        "***?" // movaps xmmword ptr [rax-48h], xmm6
        "***?" // movaps xmmword ptr [rax-58h], xmm7
        "****?" // movaps xmmword ptr [rax-68h], xmm8
        "****?" // movaps xmmword ptr [rax-78h], xmm9
        "****????" // movaps xmmword ptr [rax-88h], xmm10
        "****????" // movaps xmmword ptr [rax-98h], xmm11
        "****????" // movaps xmmword ptr [rax-0A8h], xmm12
        "****????" // movaps xmmword ptr [rax-0B8h], xmm13
        "****????" // movaps xmmword ptr [rax-0C8h], xmm14
        "***????"; // mov rax, cs:__security_cookie
static_assert(sizeof(RAY_TEST_PATTERN) == sizeof(RAY_TEST_MASK) - 1, "AOB/mask length mismatch");

constexpr int kFilterGroup_Default = 1;
constexpr int kFilterMask_Default = 2;
constexpr float kSelfAvoidanceOffset = 0.5f;
constexpr float kHitEpsilon = 0.15f;

static uintptr_t g_ModuleBase = 0;
static BulletRayTestFunc g_RayTest = nullptr;
static bool g_Installed = false;
static void *g_TraceMgr = nullptr;

namespace
{
    inline void vec3_sub(const float a[3], const float b[3], float out[3])
    {
        out[0] = a[0] - b[0];
        out[1] = a[1] - b[1];
        out[2] = a[2] - b[2];
    }

    inline float vec3_len(const float v[3])
    {
        return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    }
} // namespace

void ObstacleDetection::Install()
{
    if (g_Installed)
        return;

    g_ModuleBase = Memory::GetModuleBase(GAME_MODULE);

    if (!g_ModuleBase)
        return;

    const uintptr_t addr =
            Memory::FindUniquePattern(GAME_MODULE, RAY_TEST_PATTERN, RAY_TEST_MASK);
    if (!addr)
        return;

    g_RayTest = reinterpret_cast<BulletRayTestFunc>(addr);

    const uintptr_t mgrPtr = Memory::ResolveAddress(BULLET_TRACE_MANAGER);
    if (!mgrPtr)
    {
        g_RayTest = nullptr;
        return;
    }

    if (!Memory::SafeReadPtr(mgrPtr, reinterpret_cast<uintptr_t &>(g_TraceMgr)))
    {
        g_RayTest = nullptr;
        return;
    }

    if (!g_TraceMgr)
    {
        g_RayTest = nullptr;
        return;
    }

    g_Installed = true;
}

void ObstacleDetection::Uninstall()
{
    g_RayTest = nullptr;
    g_TraceMgr = nullptr;
    g_Installed = false;
}

static bool RayTest(const float from[3], const float to[3],
                    float hitPosOut[3] = nullptr)
{
    if (!g_Installed || !g_RayTest || !g_TraceMgr)
        return false;

    float localHitPos[3] = {0, 0, 0};
    float localHitNormal[3] = {0, 0, 0};

    const bool hit =
            g_RayTest(g_TraceMgr, from, to, localHitPos, localHitNormal, nullptr,
                      kFilterGroup_Default, kFilterMask_Default);

    if (hitPosOut && hit)
    {
        hitPosOut[0] = localHitPos[0];
        hitPosOut[1] = localHitPos[1];
        hitPosOut[2] = localHitPos[2];
    }

    return hit;
}

bool ObstacleDetection::HasLineOfSight(const float from[3], const float to[3])
{
    // Refresh trace manager every frame — it may change after map transitions.
    if (g_ModuleBase || (g_ModuleBase = Memory::GetModuleBase(GAME_MODULE)))
    {
        const uintptr_t mgrPtr = Memory::ResolveAddress(BULLET_TRACE_MANAGER);
        if (mgrPtr)
            Memory::SafeReadPtr(mgrPtr, reinterpret_cast<uintptr_t &>(g_TraceMgr));
    }

    if (!g_TraceMgr || !g_RayTest)
        return false;

    float dir[3];
    vec3_sub(to, from, dir);
    float dist = vec3_len(dir);

    if (dist < 0.01f)
        return true;

    float offset = kSelfAvoidanceOffset;
    if (offset > dist * 0.4f)
        offset = dist * 0.3f;

    const float safeFrom[3] = {
        from[0] + (dir[0] / dist) * offset,
        from[1] + (dir[1] / dist) * offset,
        from[2] + (dir[2] / dist) * offset
    };

    float hitPos[3];

    if (const bool hit = RayTest(safeFrom, to, hitPos); !hit)
        return true;

    const float hdx = hitPos[0] - safeFrom[0];
    const float hdy = hitPos[1] - safeFrom[1];
    const float hdz = hitPos[2] - safeFrom[2];
    const float hitDist = sqrtf(hdx * hdx + hdy * hdy + hdz * hdz);

    const float distAfterOffset = dist - offset;
    return (hitDist >= distAfterOffset - kHitEpsilon);
}
