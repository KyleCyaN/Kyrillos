#include "SceneStage.h"
#include "Chams.h"
#include "EspScene.h"
#include "memory.h"
#include "features.h"

namespace VisualHookSupport
{
    uintptr_t Entry(uintptr_t site);

    bool Prepare(void *&handle, uintptr_t entry, const BYTE *expected, SIZE_T span, void *callback);

    bool Enable(void *handle);

    bool Disable(void *handle);

    uintptr_t Native(void *handle);
}

namespace
{
    SRWLOCK g_lock = SRWLOCK_INIT;
    void *g_hook = nullptr; // NovaSceneManager_RenderGeometryBuckets entry hook.
    bool g_enabled = false;
    volatile LONG g_clients = 0;

    // NovaSceneManager_RenderGeometryBuckets(scene, driver, stageMask). The main view calls it with
    // 0x1FF (opaque), 0x1800 (extra lists) and 0x600 (sorted transparent + effects), in that order,
    // before post-processing and HUD. Clients run once the transparent stage is done.
    void __fastcall RenderBuckets(uintptr_t scene, uintptr_t driver, uintptr_t stages)
    {
        using Fn = void(__fastcall *)(uintptr_t, uintptr_t, uintptr_t);
        reinterpret_cast<Fn>(VisualHookSupport::Native(g_hook))(scene, driver, stages);
        if (!(stages & 0x200)) return;
        const LONG clients = InterlockedCompareExchange(&g_clients, 0, 0);
        if (!clients) return;
        const DWORD error = GetLastError();
        if (clients & SceneStage::ClientChams) Chams::OnSceneStage(scene);
        if (clients & SceneStage::ClientEsp) EspScene::OnSceneStage(scene);
        SetLastError(error);
    }

    constexpr BYTE kBucketsPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x18, // mov [rsp+18h], rbx
        0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, // push rbp..r15
        0xB8, 0x10, 0x81, 0x01, 0x00, // mov eax, 18110h
        0xE8, 0x00, 0x00, 0x00, 0x00, // call __alloca_probe
        0x48, 0x2B, 0xE0, // sub rsp, rax
        0x0F, 0x29, 0xB4, 0x24, 0x00, 0x00, 0x00, 0x00, // movaps [rsp+x], xmm6
        0x0F, 0x29, 0xBC, 0x24, 0x00, 0x00, 0x00, 0x00, // movaps [rsp+x], xmm7
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
    };
    constexpr char kBucketsMask[] = "*****" // mov [rsp+18h], rbx
            "***********" // push rbp..r15
            "*****" // mov eax, 18110h
            "*????" // call __alloca_probe
            "***" // sub rsp, rax
            "****????" // movaps xmm6
            "****????" // movaps xmm7
            "***????" // mov rax, security_cookie
            "***"; // xor rax, rsp
    static_assert(sizeof(kBucketsPattern) == sizeof(kBucketsMask) - 1, "Buckets AOB/mask mismatch");

    bool Prepare()
    {
        if (g_hook) return true;
        const uintptr_t site = Memory::FindUniquePattern(GAME_MODULE, kBucketsPattern, kBucketsMask);
        if (!site || VisualHookSupport::Entry(site) != site)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        constexpr BYTE prologue[] = {0x48, 0x89, 0x5C, 0x24, 0x18};
        return VisualHookSupport::Prepare(g_hook, site, prologue, sizeof(prologue),
                                          reinterpret_cast<void *>(RenderBuckets));
    }
} // namespace

bool SceneStage::Acquire(Client client)
{
    AcquireSRWLockExclusive(&g_lock);
    bool ok = Prepare();
    if (ok && !g_enabled)
    {
        ok = VisualHookSupport::Enable(g_hook);
        g_enabled = ok;
    }
    if (ok) InterlockedOr(&g_clients, static_cast<LONG>(client));
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

bool SceneStage::Release(Client client)
{
    AcquireSRWLockExclusive(&g_lock);
    const LONG mask = static_cast<LONG>(client);
    const LONG remaining = InterlockedAnd(&g_clients, ~mask) & ~mask;
    bool ok = true;
    if (!remaining && g_enabled)
    {
        ok = VisualHookSupport::Disable(g_hook);
        if (ok) g_enabled = false;
    }
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}
