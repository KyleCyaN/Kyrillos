#include "Wallhack.h"
#include "Chams.h"
#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"
#include <stdint.h>
#include <string.h>

namespace VisualHookSupport
{
    uintptr_t Entry(uintptr_t site);

    bool Prepare(void *&handle, uintptr_t entry, const BYTE *expected, SIZE_T span, void *callback);

    bool Enable(void *handle);

    bool Disable(void *handle);

    uintptr_t Native(void *handle);
} // namespace VisualHookSupport

bool Wallhack::isEnabled = false;

namespace
{
    using DrawFn = int64_t(__fastcall *)(uintptr_t, int, uintptr_t, unsigned char);
    using SetVectorFn = unsigned char(__fastcall *)(uintptr_t, uint16_t, uint32_t, const float *);
    constexpr SIZE_T kMaxColors = 512;

    struct SavedColor
    {
        uintptr_t material;
        uintptr_t field;
        uint16_t parameter;
        float original[4];
    };

    struct ColorScope
    {
        SIZE_T count;
        SavedColor saved[kMaxColors];
        float tint[4];
    };

    SRWLOCK g_lifecycle = SRWLOCK_INIT;
    void *g_draw = nullptr;
    SetVectorFn g_setVector = nullptr;
    volatile LONG g_wallColor = 0, g_faulted = 0;
    volatile LONG g_color = 255; // Packed RGB, red by default.
    bool g_colorPrepared = false;
    bool g_modelQueue = false, g_wallOwned = false;

    struct FlagHook
    {
        RetainedDetour detour;
        uintptr_t site;
        BYTE *code;
        SIZE_T span;
    };

    FlagHook g_flags[4] = {};
    volatile LONG *g_gate = nullptr; // Inside a retained code page, never DLL .data.

    bool EqualText(const char *a, const char *b)
    {
        if (!a || !b)
            return false;
        for (SIZE_T i = 0; i < 64; ++i)
        {
            if (a[i] != b[i])
                return false;
            if (!a[i])
                return true;
        }
        return false;
    }

    void TintMaterial(uintptr_t material, ColorScope &scope)
    {
        if (!material || scope.count == kMaxColors)
            return;
        const uintptr_t definition = *reinterpret_cast<const uintptr_t *>(material + 8);
        if (!definition)
            return;
        const SIZE_T count = *reinterpret_cast<const uint16_t *>(definition + 0x1A);
        const uintptr_t parameters = *reinterpret_cast<const uintptr_t *>(definition + 0x40);
        if (!parameters || count > 4096)
            return;
        for (SIZE_T i = 0; i < count && scope.count < kMaxColors; ++i)
        {
            const uintptr_t parameter = parameters + i * 24;
            const uintptr_t name = *reinterpret_cast<const uintptr_t *>(parameter);
            if (!name || !EqualText(reinterpret_cast<const char *>(name + 24), "OutlineColor") ||
                *reinterpret_cast<const BYTE *>(parameter + 17) != 11 ||
                !*reinterpret_cast<const uint16_t *>(parameter + 20))
                continue;
            bool duplicate = false;
            for (SIZE_T j = 0; j < scope.count; ++j)
                if (scope.saved[j].material == material && scope.saved[j].parameter == i)
                    duplicate = true;
            if (duplicate)
                continue;
            const SIZE_T offset = *reinterpret_cast<const SIZE_T *>(parameter + 8);
            if (offset > 0x100000 || material > UINTPTR_MAX - offset - 0x68)
                continue;
            SavedColor &saved = scope.saved[scope.count++];
            saved.material = material;
            saved.parameter = static_cast<uint16_t>(i);
            saved.field = material + offset + 0x58;
            memcpy(saved.original, reinterpret_cast<const void *>(saved.field), sizeof(saved.original));
            g_setVector(material, saved.parameter, 0, scope.tint);
        }
    }

    void TintNode(uintptr_t node, ColorScope &scope)
    {
        using TypeFn = uint32_t(__fastcall *)(uintptr_t);
        using CountFn = int(__fastcall *)(uintptr_t);
        using MaterialFn = uintptr_t(__fastcall *)(uintptr_t, uint32_t);
        const auto *vtable = *reinterpret_cast<const uintptr_t **>(node);
        const uint32_t type = reinterpret_cast<TypeFn>(vtable[424 / 8])(node);
        if (type != 1835360612 && type != 1936023908 && type != 1298489700)
            return;
        const int count = reinterpret_cast<CountFn>(vtable[320 / 8])(node);
        if (count < 0 || count > 1024)
            return;
        for (int i = 0; i < count && scope.count < kMaxColors; ++i)
            TintMaterial(reinterpret_cast<MaterialFn>(vtable[312 / 8])(node, i), scope);
    }

    void TintTree(uintptr_t root, ColorScope &scope)
    {
        if (!root)
            return;
        TintNode(root, scope);
        uintptr_t node = root, end = root + 0x120;
        uintptr_t link = *reinterpret_cast<const uintptr_t *>(end);
        SIZE_T visited = 0;
        while (scope.count < kMaxColors && visited++ < 4096)
        {
            if (link != end)
            {
                if (link < 0x10)
                    return;
                node = link - 0x10;
                TintNode(node, scope);
                end = node + 0x120;
                link = *reinterpret_cast<const uintptr_t *>(end);
            } else
            {
                if (node == root)
                    return;
                link = *reinterpret_cast<const uintptr_t *>(node + 0x10);
                node = *reinterpret_cast<const uintptr_t *>(node + 0x118);
                if (!node)
                    return;
                end = node + 0x120;
            }
        }
    }

    int64_t __fastcall Draw(uintptr_t world, int mode, uintptr_t list, unsigned char consume)
    {
        const DWORD callerError = GetLastError();
        ColorScope scope = {};
        Chams::ListScope modelScope = {-1, 0};
        Chams::BeginList(world, list, modelScope);
        int64_t result = 0;
        __try
        {
            __try
            {
                if (InterlockedCompareExchange(&g_wallColor, 0, 0) && world && list &&
                    list == *reinterpret_cast<const uintptr_t *>(world + 0x388) + 48)
                {
                    const uint32_t packed = static_cast<uint32_t>(InterlockedCompareExchange(&g_color, 0, 0));
                    scope.tint[0] = (packed & 255) / 255.0f;
                    scope.tint[1] = ((packed >> 8) & 255) / 255.0f;
                    scope.tint[2] = ((packed >> 16) & 255) / 255.0f;
                    scope.tint[3] = 1.0f;
                    const auto *bounds = reinterpret_cast<const uintptr_t *>(list);
                    const uintptr_t begin = bounds[0], end = bounds[1];
                    if (end >= begin && (end - begin) % 32 == 0 && (end - begin) / 32 <= 4096)
                        for (uintptr_t entry = begin; entry != end && scope.count < kMaxColors; entry += 32)
                            TintTree(*reinterpret_cast<const uintptr_t *>(entry), scope);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                SetLastError(ERROR_INVALID_DATA);
            }
            SetLastError(callerError);
            result =
                    reinterpret_cast<DrawFn>(VisualHookSupport::Native(g_draw))(world, mode, list, consume);
        } __finally
        {
            const DWORD nativeError = GetLastError();
            Chams::EndList(modelScope);
            while (scope.count)
            {
                const SavedColor &saved = scope.saved[--scope.count];
                __try
                {
                    // Native parameter changes during drawing take precedence over our tint.
                    if (!memcmp(reinterpret_cast<const void *>(saved.field), scope.tint, sizeof(scope.tint)) &&
                        !g_setVector(saved.material, saved.parameter, 0, saved.original))
                        InterlockedExchange(&g_faulted, 1);
                } __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    InterlockedExchange(&g_faulted, 1);
                }
            }
            SetLastError(nativeError);
        }
        return result;
    }

    static constexpr BYTE kWall0Pattern[] = {
        0xF7, 0x40, 0x0C, 0x00, 0x02, 0x00, 0x00, // test dword ptr [rax+0Ch], 200h
        0x74, 0x00, // je native_culling
        0x4D, 0x85, 0xDB, // test r11, r11
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // je native_release
        0x49, 0x8B, 0x43, 0x28, // mov rax, [r11+28h]
        0x48, 0x63, 0x78, 0x04, // movsxd rdi, dword ptr [rax+4]
        0x49, 0x03, 0xFB, // add rdi, r11
        0xE9, 0x00, 0x00, 0x00, 0x00, // jmp native_release
        0x48, 0x81, 0xE9, 0x00, 0x00, 0x00, 0x00, // sub rcx, bounds_stride
    };
    static constexpr char kWall0Mask[] = "*******" // test dword ptr [rax+0Ch], 200h
            "*?" // je native_culling
            "***" // test r11, r11
            "**????" // je native_release
            "****" // mov rax, [r11+28h]
            "****" // movsxd rdi, dword ptr [rax+4]
            "***" // add rdi, r11
            "*????" // jmp native_release
            "***????"; // sub rcx, bounds_stride
    static_assert(sizeof(kWall0Pattern) == sizeof(kWall0Mask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kWall1Pattern[] = {
        0xF7, 0x40, 0x0C, 0x00, 0x02, 0x00, 0x00, // test dword ptr [rax+0Ch], 200h
        0x74, 0x00, // je native_culling
        0x4D, 0x85, 0xDB, // test r11, r11
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // je native_release
        0x49, 0x8B, 0x43, 0x28, // mov rax, [r11+28h]
        0x48, 0x63, 0x78, 0x04, // movsxd rdi, dword ptr [rax+4]
        0x49, 0x03, 0xFB, // add rdi, r11
        0xE9, 0x00, 0x00, 0x00, 0x00, // jmp native_release
        0x8B, 0x1D, 0x00, 0x00, 0x00, 0x00, // mov ebx, occluder_count
    };
    static constexpr char kWall1Mask[] = "*******" // test dword ptr [rax+0Ch], 200h
            "*?" // je native_culling
            "***" // test r11, r11
            "**????" // je native_release
            "****" // mov rax, [r11+28h]
            "****" // movsxd rdi, dword ptr [rax+4]
            "***" // add rdi, r11
            "*????" // jmp native_release
            "**????"; // mov ebx, occluder_count
    static_assert(sizeof(kWall1Pattern) == sizeof(kWall1Mask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kWall2Pattern[] = {
        0x41, 0xF7, 0x45, 0x0C, 0x00, 0x02, 0x00, 0x00, // test dword ptr [r13+0Ch], 200h
        0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov eax, frame_counter
        0x41, 0x89, 0x45, 0x10, // mov [r13+10h], eax
        0x74, 0x00, // je ordinary_queue
        0x48, 0x8B, 0x87, 0x00, 0x00, 0x00, 0x00, // mov rax, [rdi+queues]
    };
    static constexpr char kWall2Mask[] = "********" // test dword ptr [r13+0Ch], 200h
            "**????" // mov eax, frame_counter
            "****" // mov [r13+10h], eax
            "*?" // je ordinary_queue
            "***????"; // mov rax, [rdi+queues]
    static_assert(sizeof(kWall2Pattern) == sizeof(kWall2Mask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kWall3Pattern[] = {
        0x41, 0xF7, 0x45, 0x0C, 0x00, 0x02, 0x00, 0x00, // test dword ptr [r13+0Ch], 200h
        0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov eax, frame_counter
        0x41, 0x89, 0x45, 0x10, // mov [r13+10h], eax
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // je ordinary_queue
        0x49, 0x8B, 0x1E, // mov rbx, [r14]
    };
    static constexpr char kWall3Mask[] = "********" // test dword ptr [r13+0Ch], 200h
            "**????" // mov eax, frame_counter
            "****" // mov [r13+10h], eax
            "**????" // je ordinary_queue
            "***"; // mov rbx, [r14]
    static_assert(sizeof(kWall3Pattern) == sizeof(kWall3Mask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kDrawPattern[] = {
        0x48, 0x8B, 0xC4, // mov rax, rsp
        0x57, // push rdi
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, frame_size
        0x48, 0x89, 0x58, 0x00, // mov [rax+saved_rbx], rbx
        0x0F, 0x57, 0xC0, // xorps xmm0, xmm0
        0x48, 0x89, 0x68, 0x00, // mov [rax+saved_rbp], rbp
        0x49, 0x8B, 0xF8, // mov rdi, r8
        0x89, 0x91, 0x00, 0x00, 0x00, 0x00, // mov [rcx+draw_mode], edx
    };
    static constexpr char kDrawMask[] = "***" // mov rax, rsp
            "*" // push rdi
            "***????" // sub rsp, frame_size
            "***?" // mov [rax+saved_rbx], rbx
            "***" // xorps xmm0, xmm0
            "***?" // mov [rax+saved_rbp], rbp
            "***" // mov rdi, r8
            "**????"; // mov [rcx+draw_mode], edx
    static_assert(sizeof(kDrawPattern) == sizeof(kDrawMask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kSetVectorPattern[] = {
        0x40, 0x57, // push rdi
        0x48, 0x83, 0xEC, 0x20, // sub rsp, 20h
        0x4C, 0x8B, 0x51, 0x08, // mov r10, [rcx+8]
        0x49, 0x8B, 0xF9, // mov rdi, r9
        0x66, 0x41, 0x3B, 0x52, 0x1A, // cmp dx, [r10+1Ah]
        0x73, 0x00, // jae invalid_parameter
        0x0F, 0xB7, 0xC2, // movzx eax, dx
        0x48, 0x8D, 0x14, 0x40, // lea rdx, [rax+rax*2]
        0x49, 0x8B, 0x42, 0x40, // mov rax, [r10+40h]
        0x4C, 0x8D, 0x14, 0xD0, // lea r10, [rax+rdx*8]
        0x4D, 0x85, 0xD2, // test r10, r10
        0x74, 0x00, // je invalid_parameter
        0x41, 0x80, 0x7A, 0x11, 0x0B, // cmp byte ptr [r10+11h], 0Bh
    };
    static constexpr char kSetVectorMask[] = "**" // push rdi
            "****" // sub rsp, 20h
            "****" // mov r10, [rcx+8]
            "***" // mov rdi, r9
            "*****" // cmp dx, [r10+1Ah]
            "*?" // jae invalid_parameter
            "***" // movzx eax, dx
            "****" // lea rdx, [rax+rax*2]
            "****" // mov rax, [r10+40h]
            "****" // lea r10, [rax+rdx*8]
            "***" // test r10, r10
            "*?" // je invalid_parameter
            "*****"; // cmp byte ptr [r10+11h], 0Bh
    static_assert(sizeof(kSetVectorPattern) == sizeof(kSetVectorMask) - 1, "AOB/mask length mismatch");

    bool PrepareColor()
    {
        if (g_colorPrepared)
            return true;
        const uintptr_t drawSite = Memory::FindUniquePattern(GAME_MODULE, kDrawPattern, kDrawMask);
        const uintptr_t setterSite =
                Memory::FindUniquePattern(GAME_MODULE, kSetVectorPattern, kSetVectorMask);
        const uintptr_t entry = VisualHookSupport::Entry(drawSite);
        const uintptr_t setter = VisualHookSupport::Entry(setterSite);
        if (!entry || !setter)
            return false;
        g_setVector = reinterpret_cast<SetVectorFn>(setter);
        static constexpr BYTE expected[] = {0x48, 0x8B, 0xC4, 0x57, 0x48, 0x81, 0xEC, 0x80, 0, 0, 0};
        g_colorPrepared = VisualHookSupport::Prepare(g_draw, entry, expected, sizeof(expected),
                                                     reinterpret_cast<void *>(&Draw));
        return g_colorPrepared;
    }

    bool PrepareFlags()
    {
        const BYTE *patterns[] = {kWall0Pattern, kWall1Pattern, kWall2Pattern, kWall3Pattern};
        const char *masks[] = {kWall0Mask, kWall1Mask, kWall2Mask, kWall3Mask};
        for (SIZE_T i = 0; i < 4; ++i)
        {
            FlagHook &hook = g_flags[i];
            if (!hook.site)
            {
                hook.site = Memory::FindUniquePattern(GAME_MODULE, patterns[i], masks[i]);
                if (!hook.site)
                {
                    SetLastError(ERROR_NOT_FOUND);
                    return false;
                }
                hook.span = i < 2 ? 7 : 8;
            }
        }
        static constexpr BYTE raxCode[] = {
            0x50, // push rax
            0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov rax, retained_gate
            0x83, 0x38, 0x00, // cmp dword ptr [rax], 0
            0x58, // pop rax
            0x0F, 0x84, 0x1B, 0x00, 0x00, 0x00, // je original_test
            0x83, 0x78, 0x0C, 0x00, // cmp dword ptr [rax+0Ch], 0
            0x0F, 0x85, 0x11, 0x00, 0x00, 0x00, // jne original_test
            0x50, // push rax
            0xB8, 0x00, 0x02, 0x00, 0x00, // mov eax, 200h
            0xA9, 0x00, 0x02, 0x00, 0x00, // test eax, 200h; effective flags without an object write
            0x58, // pop rax
            0xE9, 0x07, 0x00, 0x00, 0x00, // jmp native_continuation
            0xF7, 0x40, 0x0C, 0x00, 0x02, 0x00, 0x00, // test original field, 200h
            0xE9, 0x00, 0x00, 0x00, 0x00, // jmp native_continuation
        };
        static constexpr BYTE r13Code[] = {
            0x50, // push rax
            0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov rax, retained_gate
            0x83, 0x38, 0x00, // cmp dword ptr [rax], 0
            0x58, // pop rax
            0x0F, 0x84, 0x1C, 0x00, 0x00, 0x00, // je original_test
            0x41, 0x83, 0x7D, 0x0C, 0x00, // cmp dword ptr [r13+0Ch], 0
            0x0F, 0x85, 0x11, 0x00, 0x00, 0x00, // jne original_test
            0x50, // push rax
            0xB8, 0x00, 0x02, 0x00, 0x00, // mov eax, 200h
            0xA9, 0x00, 0x02, 0x00, 0x00, // test eax, 200h; effective flags without an object write
            0x58, // pop rax
            0xE9, 0x08, 0x00, 0x00, 0x00, // jmp native_continuation
            0x41, 0xF7, 0x45, 0x0C, 0x00, 0x02, 0x00, 0x00, // test original field, 200h
            0xE9, 0x00, 0x00, 0x00, 0x00, // jmp native_continuation
        };
        static_assert(sizeof(raxCode) < 0x800 && sizeof(r13Code) < 0x800, "Flag stub/context overlap");
        for (SIZE_T i = 0; i < 4; ++i)
        {
            FlagHook &hook = g_flags[i];
            if (hook.code)
                continue;
            BYTE original[8] = {};
            const BYTE *expected = i < 2 ? kWall0Pattern : kWall2Pattern;
            if (!DetourRead(hook.site, original, hook.span) || memcmp(original, expected, hook.span))
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            BYTE *page = static_cast<BYTE *>(Memory::AllocateNear(hook.site));
            if (!page)
                return false;
            const BYTE *code = i < 2 ? raxCode : r13Code;
            const SIZE_T length = i < 2 ? sizeof(raxCode) : sizeof(r13Code);
            const SIZE_T relativeOffset = i < 2 ? 56 : 58;
            int32_t relative = 0;
            if (!Memory::TryRel32(reinterpret_cast<uintptr_t>(page) + length, hook.site + hook.span,
                                  relative))
            {
                Memory::FreeNear(page);
                SetLastError(ERROR_ARITHMETIC_OVERFLOW);
                return false;
            }
            memcpy(page, code, length);
            if (!g_gate)
            {
                g_gate = reinterpret_cast<volatile LONG *>(page + 0x800);
                *g_gate = 0;
            }
            const uintptr_t gate = reinterpret_cast<uintptr_t>(g_gate);
            memcpy(page + 3, &gate, sizeof(gate));
            memcpy(page + relativeOffset, &relative, sizeof(relative));
            hook.code = page; // No DLL callback or mutable executable rebuild.
        }
        return true;
    }
} // namespace

namespace
{
    bool EnableRoutes(bool outline)
    {
        if (!PrepareFlags() || !PrepareColor() || !VisualHookSupport::Enable(g_draw)) return false;
        const SIZE_T count = outline ? 4 : 2;
        for (SIZE_T i = 0; i < count; ++i)
            if (!RetainedDetourEnable(&g_flags[i].detour, g_flags[i].site, g_flags[i].code, g_flags[i].span)) return
                    false;
        InterlockedExchange(g_gate, 1);
        return true;
    }

    bool RestoreRoutes()
    {
        bool ok = true;
        const bool needed = g_wallOwned || g_modelQueue;
        if (g_gate)
            InterlockedExchange(g_gate, needed ? 1 : 0);
        // Chams leases only occlusion collection (0,1); it NEVER forces the
        // outline-queue flags (2,3), nor changes Wallhack's color/toggle.
        for (SIZE_T i = needed ? (g_wallOwned ? 4 : 2) : 0; i < 4; ++i)
            if (!RetainedDetourDisable(&g_flags[i].detour)) ok = false;
        if (!needed && !VisualHookSupport::Disable(g_draw)) ok = false;
        return ok;
    }
}

bool Wallhack::AcquireModelQueue()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    const bool ok = EnableRoutes(g_wallOwned);
    const DWORD error = GetLastError();
    if (ok) g_modelQueue = true;
    else RestoreRoutes();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool Wallhack::ReleaseModelQueue()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    g_modelQueue = false;
    const bool ok = RestoreRoutes();
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool Wallhack::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    const bool ok = EnableRoutes(true);
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    g_wallOwned = ok;
    InterlockedExchange(&g_wallColor, ok ? 1 : 0);
    if (!ok) RestoreRoutes();
    isEnabled = ok;
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool Wallhack::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    g_wallOwned = false;
    InterlockedExchange(&g_wallColor, 0);
    bool ok = RestoreRoutes();
    DWORD error = GetLastError();
    if (InterlockedCompareExchange(&g_faulted, 0, 0))
    {
        ok = false;
        error = ERROR_INVALID_DATA;
    }
    isEnabled = false;
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(ok ? ERROR_SUCCESS : error);
    return ok;
}

void Wallhack::SetColor(const int rgb[3])
{
    uint32_t packed = 0;
    for (unsigned i = 0; i < 3; ++i)
    {
        const int value = rgb[i] < 0 ? 0 : (rgb[i] > 255 ? 255 : rgb[i]);
        packed |= static_cast<uint32_t>(value) << (8 * i);
    }
    InterlockedExchange(&g_color, static_cast<LONG>(packed));
}

void Wallhack::Install()
{
    TryInstall();
}

void Wallhack::Uninstall()
{
    TryUninstall();
}
