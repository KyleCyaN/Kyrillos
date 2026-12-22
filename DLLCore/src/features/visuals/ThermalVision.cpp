#include "ThermalVision.h"
#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace ThirdPerson
{
    uintptr_t RenderScenePass(uintptr_t scene, uintptr_t rootReference, unsigned char mode, uintptr_t native);
}

namespace VisualHookSupport
{
    namespace
    {
        // Function-entry adapter for up to four integer/pointer arguments and an
        // integer return value. Published code/context/trampoline remain retained.
        // This is not a mid-function callback adapter or an FP/stack-argument adapter.
        struct RetainedEntryCall
        {
            struct Context
            {
                volatile LONG gate;
                volatile LONG active;
                uintptr_t native;
            };

            RetainedDetour detour;
            BYTE *page;
            Context *context;
            uintptr_t entry;
            SIZE_T span;
            bool registered;
            bool wide;
        };

        static_assert(offsetof(RetainedEntryCall::Context, active) == 4 &&
                      offsetof(RetainedEntryCall::Context, native) == 8,
                      "Entry bridge context layout changed");

        uintptr_t NativeEntryForSite(uintptr_t site)
        {
            using LookupFn = PRUNTIME_FUNCTION(NTAPI *)(DWORD64, PDWORD64, PVOID);
            const HMODULE module = GetModuleHandleW(L"ntdll.dll");
            const auto lookup =
                    module
                        ? reinterpret_cast<LookupFn>(GetProcAddress(module, "RtlLookupFunctionEntry"))
                        : nullptr;
            DWORD64 base = 0;
            const auto function = site && lookup ? lookup(site, &base, nullptr) : nullptr;
            if (!function || !base || function->BeginAddress >= function->EndAddress ||
                base > UINTPTR_MAX - function->EndAddress || site < base + function->BeginAddress ||
                site >= base + function->EndAddress)
            {
                SetLastError(ERROR_NOT_FOUND);
                return 0;
            }
            return base + function->BeginAddress;
        }

        bool PrepareEntryCall(RetainedEntryCall &call, uintptr_t entry, const BYTE *expected, SIZE_T span,
                              void *callback, bool wide = false)
        {
            if (call.detour.created)
                return call.entry == entry && call.span == span && call.wide == wide;
            BYTE original[16] = {};
            if (!entry || !callback || span < 5 || span > sizeof(original) ||
                !DetourRead(entry, original, span) || memcmp(original, expected, span) != 0)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            call.entry = entry;
            call.span = span;
            call.wide = wide;
            if (!call.page)
            {
                call.page = static_cast<BYTE *>(Memory::AllocateNear(entry));
                if (!call.page)
                    return false;
                call.context = reinterpret_cast<RetainedEntryCall::Context *>(call.page + 0x100);
                *call.context = {};
                static constexpr BYTE code[] = {
                    0x48, 0x83, 0xEC, 0x28, // sub rsp, 28h
                    0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov rax, context
                    0xF0, 0xFF, 0x40, 0x04, // lock inc [rax+4]
                    0x83, 0x38, 0x00, // cmp dword ptr [rax], 0
                    0x74, 0x0C, // je native_path
                    0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov rax, callback
                    0xEB, 0x07, // jmp call_target
                    0x48, 0x8B, 0x05, 0xDE, 0x00, 0x00, 0x00, // mov rax, [rip+context.native]
                    0xFF, 0xD0, // call rax
                    0x48, 0x89, 0x44, 0x24, 0x20, // mov [rsp+20h], rax
                    0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov rax, context
                    0xF0, 0xFF, 0x48, 0x04, // lock dec [rax+4]
                    0x48, 0x8B, 0x44, 0x24, 0x20, // mov rax, [rsp+20h]
                    0x48, 0x83, 0xC4, 0x28, // add rsp, 28h
                    0xC3, // ret
                };
                static_assert(sizeof(code) == 73, "Entry bridge offsets changed");
                // Six integer arguments for D3D11 DrawIndexedInstanced. Copy
                // stack arguments BEFORE dispatch; keep a distinct return slot.
                static constexpr BYTE wideCode[] = {
                    0x48, 0x83, 0xEC, 0x38, // sub rsp,38h (aligned + 32-byte shadow)
                    0x48, 0x8B, 0x44, 0x24, 0x60, // mov rax,[rsp+60h] (arg5)
                    0x48, 0x89, 0x44, 0x24, 0x20, // mov [rsp+20h],rax
                    0x48, 0x8B, 0x44, 0x24, 0x68, // mov rax,[rsp+68h] (arg6)
                    0x48, 0x89, 0x44, 0x24, 0x28, // mov [rsp+28h],rax
                    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, // mov rax,context
                    0xF0, 0xFF, 0x40, 0x04, // lock inc [rax+4]
                    0x83, 0x38, 0x00, // cmp [rax],0
                    0x74, 0x0C, // je native
                    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, // mov rax,callback
                    0xEB, 0x07, // jmp dispatch
                    0x48, 0x8B, 0x05, 0xCA, 0, 0, 0, // mov rax,[context.native]
                    0xFF, 0xD0, // call rax
                    0x48, 0x89, 0x44, 0x24, 0x30, // preserve return
                    0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, // mov rax,context
                    0xF0, 0xFF, 0x48, 0x04, // lock dec [rax+4]
                    0x48, 0x8B, 0x44, 0x24, 0x30,
                    0x48, 0x83, 0xC4, 0x38,
                    0xC3,
                };
                static_assert(sizeof(wideCode) == 93, "Six-argument adapter changed");
                const uintptr_t context = reinterpret_cast<uintptr_t>(call.context);
                const uintptr_t target = reinterpret_cast<uintptr_t>(callback);
                if (wide)
                {
                    for (SIZE_T i = 0; i < sizeof(wideCode); ++i) call.page[i] = wideCode[i];
                    for (SIZE_T i = 0; i < 8; ++i)
                    {
                        call.page[26 + i] = reinterpret_cast<const BYTE *>(&context)[i];
                        call.page[45 + i] = reinterpret_cast<const BYTE *>(&target)[i];
                        call.page[71 + i] = reinterpret_cast<const BYTE *>(&context)[i];
                    }
                } else
                {
                    for (SIZE_T i = 0; i < sizeof(code); ++i) call.page[i] = code[i];
                    for (SIZE_T i = 0; i < 8; ++i)
                    {
                        call.page[6 + i] = reinterpret_cast<const BYTE *>(&context)[i];
                        call.page[25 + i] = reinterpret_cast<const BYTE *>(&target)[i];
                        call.page[51 + i] = reinterpret_cast<const BYTE *>(&context)[i];
                    }
                }
                const BYTE unwind[] = {1, 4, 1, 0, 4, static_cast<BYTE>(wide ? 0x62 : 0x42), 0, 0};
                for (SIZE_T i = 0; i < sizeof(unwind); ++i) call.page[0x180 + i] = unwind[i];
                auto *table = reinterpret_cast<PRUNTIME_FUNCTION>(call.page + 0x190);
                table->BeginAddress = 0;
                table->EndAddress = wide ? sizeof(wideCode) : sizeof(code);
                table->UnwindData = 0x180;
            }
            if (!call.registered)
            {
                using AddFn = BOOLEAN(NTAPI *)(PRUNTIME_FUNCTION, DWORD, DWORD64);
                const HMODULE module = GetModuleHandleW(L"ntdll.dll");
                const auto add =
                        module ? reinterpret_cast<AddFn>(GetProcAddress(module, "RtlAddFunctionTable")) : nullptr;
                if (!add || !add(reinterpret_cast<PRUNTIME_FUNCTION>(call.page + 0x190), 1,
                                 reinterpret_cast<DWORD64>(call.page)))
                {
                    SetLastError(ERROR_INVALID_FUNCTION);
                    return false;
                }
                call.registered = true;
            }
            MH_STATUS status = MH_Initialize();
            if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
                return DetourStatus(&call.detour, status) != FALSE;
            if (!DetourStatus(&call.detour, MH_CreateHook(reinterpret_cast<void *>(entry), call.page,
                                                          &call.detour.trampoline)))
                return false;
            call.detour.address = entry;
            call.detour.destination = call.page;
            call.detour.span = span;
            memcpy(call.detour.original, original, span);
            call.detour.created = TRUE;
            call.context->native = reinterpret_cast<uintptr_t>(call.detour.trampoline);
            return true;
        }

        bool EnableEntryCall(RetainedEntryCall &call)
        {
            if (!call.context)
            {
                SetLastError(ERROR_INVALID_ADDRESS);
                return false;
            }
            InterlockedExchange(&call.context->gate, 1);
            if (RetainedDetourEnable(&call.detour, call.entry, call.page, call.span))
                return true;
            InterlockedExchange(&call.context->gate, 0);
            return false;
        }

        bool DisableEntryCall(RetainedEntryCall &call)
        {
            if (call.context)
                InterlockedExchange(&call.context->gate, 0);
            if (!RetainedDetourDisable(&call.detour))
                return false;
            if (call.context && InterlockedCompareExchange(&call.context->active, 0, 0))
            {
                SetLastError(ERROR_RETRY);
                return false;
            }
            return true;
        }
    } // namespace
    uintptr_t Entry(uintptr_t site)
    {
        return NativeEntryForSite(site);
    }

    bool Prepare(void *&handle, uintptr_t entry, const BYTE *expected, SIZE_T span, void *callback)
    {
        if (!handle)
        {
            handle = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(RetainedEntryCall));
            if (!handle)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return false;
            }
        }
        return PrepareEntryCall(*static_cast<RetainedEntryCall *>(handle), entry, expected, span,
                                callback);
    }

    bool PrepareWide(void *&handle, uintptr_t entry, const BYTE *expected, SIZE_T span, void *callback)
    {
        if (!handle) handle = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(RetainedEntryCall));
        if (!handle)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return false;
        }
        return PrepareEntryCall(*static_cast<RetainedEntryCall *>(handle), entry, expected, span, callback, true);
    }

    bool Enable(void *handle)
    {
        if (!handle)
        {
            SetLastError(ERROR_INVALID_ADDRESS);
            return false;
        }
        return EnableEntryCall(*static_cast<RetainedEntryCall *>(handle));
    }

    bool Disable(void *handle)
    {
        return !handle || DisableEntryCall(*static_cast<RetainedEntryCall *>(handle));
    }

    uintptr_t Native(void *handle)
    {
        return static_cast<RetainedEntryCall *>(handle)->context->native;
    }

    bool Drained(void *handle)
    {
        return !handle || !static_cast<RetainedEntryCall *>(handle)->context ||
               InterlockedCompareExchange(&static_cast<RetainedEntryCall *>(handle)->context->active, 0, 0) == 0;
    }

    uintptr_t EntryAddress(void *handle)
    {
        return handle ? static_cast<RetainedEntryCall *>(handle)->entry : 0;
    }
} // namespace VisualHookSupport

bool ThermalVision::isEnabled = false;

namespace
{
    using RenderFn = int64_t(__fastcall *)(uintptr_t, uintptr_t, unsigned char);
    using PushFn = unsigned char(__fastcall *)(uintptr_t, uint32_t);
    using PopFn = uintptr_t(__fastcall *)(uintptr_t);
    constexpr SIZE_T kMaxStack = 64;

    struct EffectStack
    {
        SIZE_T count;
        uint32_t ids[kMaxStack];
    };

    SRWLOCK g_lifecycle = SRWLOCK_INIT;
    void *g_render = nullptr;
    PushFn g_push = nullptr;
    PopFn g_pop = nullptr;
    uintptr_t g_rendererGlobal = 0;
    volatile LONG g_scenePassLease = 0;
    volatile LONG g_thermal = 0, g_faulted = 0, g_cachedThermal = -1;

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

    bool ReadStack(uintptr_t world, EffectStack &stack)
    {
        const SIZE_T count = *reinterpret_cast<const SIZE_T *>(world + 0x358);
        const SIZE_T capacity = *reinterpret_cast<const SIZE_T *>(world + 0x348);
        const SIZE_T offset = *reinterpret_cast<const SIZE_T *>(world + 0x350);
        const uintptr_t map = *reinterpret_cast<const uintptr_t *>(world + 0x340);
        if (count > kMaxStack ||
            (count && (!map || !capacity || (capacity & (capacity - 1)) || capacity > SIZE_MAX / 4 ||
                       count > capacity * 4 || offset > SIZE_MAX - count)))
            return false;
        stack.count = count;
        for (SIZE_T i = 0; i < count; ++i)
        {
            const SIZE_T position = offset + i;
            const uintptr_t block =
                    reinterpret_cast<const uintptr_t *>(map)[(position >> 2) & (capacity - 1)];
            if (!block)
                return false;
            stack.ids[i] = reinterpret_cast<const uint32_t *>(block)[position & 3];
        }
        return true;
    }

    bool FindThermal(uint32_t &id)
    {
        const uintptr_t renderer = *reinterpret_cast<const uintptr_t *>(g_rendererGlobal);
        if (!renderer)
            return false;
        const uintptr_t definition = *reinterpret_cast<const uintptr_t *>(renderer + 0x370);
        if (!definition)
            return false;
        const uintptr_t names = *reinterpret_cast<const uintptr_t *>(definition + 0x58);
        const SIZE_T count = *reinterpret_cast<const SIZE_T *>(definition + 0x60);
        if (!names || !count || count > 0x10000)
            return false;
        const auto *items = reinterpret_cast<const uintptr_t *>(names);
        const uint32_t cached = static_cast<uint32_t>(InterlockedCompareExchange(&g_cachedThermal, 0, 0));
        if (cached < count && items[cached] &&
            EqualText(reinterpret_cast<const char *>(items[cached] + 24), "Thermal"))
        {
            id = cached;
            return true;
        }
        for (SIZE_T i = 0; i < count; ++i)
        {
            if (items[i] && EqualText(reinterpret_cast<const char *>(items[i] + 24), "Thermal"))
            {
                id = static_cast<uint32_t>(i);
                InterlockedExchange(&g_cachedThermal, static_cast<LONG>(id));
                return true;
            }
        }
        return false;
    }

    // Undo only the entry above the exact captured prefix. Native layers pushed
    // above it are replayed in order; native removal/replacement of our prefix wins.
    bool RestoreOverlay(uintptr_t world, const EffectStack &before, uint32_t id)
    {
        EffectStack after = {};
        if (!ReadStack(world, after))
            return false;
        if (after.count <= before.count)
            return true;
        for (SIZE_T i = 0; i < before.count; ++i)
            if (after.ids[i] != before.ids[i])
                return true;
        if (after.ids[before.count] != id)
            return true;
        for (SIZE_T i = after.count; i > before.count; --i)
            g_pop(world);
        for (SIZE_T i = before.count + 1; i < after.count; ++i)
            if (!g_push(world, after.ids[i]))
                return false;
        return true;
    }

    int64_t __fastcall Render(uintptr_t world, uintptr_t argument, unsigned char mode)
    {
        const DWORD callerError = GetLastError();
        EffectStack before = {};
        uint32_t thermal = 0;
        bool attempted = false;
        int64_t result = 0;
        __try
        {
            __try
            {
                if (InterlockedCompareExchange(&g_thermal, 0, 0) && world && FindThermal(thermal) &&
                    ReadStack(world, before) && before.count < kMaxStack)
                {
                    attempted = true; // Also clean up if the native push faults after insertion.
                    g_push(world, thermal);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                SetLastError(ERROR_INVALID_DATA);
            }
            SetLastError(callerError);
            result = static_cast<int64_t>(ThirdPerson::RenderScenePass(
                world, argument, mode, VisualHookSupport::Native(g_render)));
        } __finally
        {
            const DWORD nativeError = GetLastError();
            if (attempted)
            {
                __try
                {
                    if (!RestoreOverlay(world, before, thermal))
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

    static constexpr BYTE kRenderPattern[] = {
        0x49, 0x8B, 0xCF, // mov rcx, r15
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_top_effect
        0x8B, 0xF8, // mov edi, eax
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, renderer
        0xC7, 0x81, 0x98, 0x03, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, // mov dword ptr [rcx+398h], -1
        0x4D, 0x8B, 0x07, // mov r8, [r15]
    };
    static constexpr char kRenderMask[] = "***" // mov rcx, r15
            "*????" // call native_top_effect
            "**" // mov edi, eax
            "***????" // mov rcx, renderer
            "**********" // mov dword ptr [rcx+398h], -1
            "***"; // mov r8, [r15]
    static_assert(sizeof(kRenderPattern) == sizeof(kRenderMask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kPushPattern[] = {
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, renderer
        0x33, 0xC9, // xor ecx, ecx
        0x89, 0x98, 0x98, 0x03, 0x00, 0x00, // mov [rax+398h], ebx
        0x48, 0x8B, 0x80, 0x70, 0x03, 0x00, 0x00, // mov rax, [rax+370h]
        0x3B, 0x58, 0x60, // cmp ebx, [rax+60h]
        0x77, 0x00, // ja no_name
        0x48, 0x8B, 0x40, 0x58, // mov rax, [rax+58h]
    };
    static constexpr char kPushMask[] = "***????" // mov rax, renderer
            "**" // xor ecx, ecx
            "******" // mov [rax+398h], ebx
            "*******" // mov rax, [rax+370h]
            "***" // cmp ebx, [rax+60h]
            "*?" // ja no_name
            "****"; // mov rax, [rax+58h]
    static_assert(sizeof(kPushPattern) == sizeof(kPushMask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kPopPattern[] = {
        0x48, 0x83, 0xEC, 0x18, // sub rsp, 18h
        0x48, 0x8B, 0x81, 0x58, 0x03, 0x00, 0x00, // mov rax, [rcx+358h]
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // je empty_stack
        0x48, 0x83, 0xE8, 0x01, // sub rax, 1
        0x48, 0x89, 0x81, 0x58, 0x03, 0x00, 0x00, // mov [rcx+358h], rax
        0x75, 0x00, // jne nonempty_stack
    };
    static constexpr char kPopMask[] = "****" // sub rsp, 18h
            "*******" // mov rax, [rcx+358h]
            "***" // test rax, rax
            "*?" // je empty_stack
            "****" // sub rax, 1
            "*******" // mov [rcx+358h], rax
            "*?"; // jne nonempty_stack
    static_assert(sizeof(kPopPattern) == sizeof(kPopMask) - 1, "AOB/mask length mismatch");

    bool g_prepared = false;

    bool PrepareThermal()
    {
        if (g_prepared)
            return true;
        const uintptr_t renderSite = Memory::FindUniquePattern(GAME_MODULE, kRenderPattern, kRenderMask);
        const uintptr_t pushSite = Memory::FindUniquePattern(GAME_MODULE, kPushPattern, kPushMask);
        const uintptr_t popSite = Memory::FindUniquePattern(GAME_MODULE, kPopPattern, kPopMask);
        const uintptr_t entry = VisualHookSupport::Entry(renderSite);
        const uintptr_t push = VisualHookSupport::Entry(pushSite);
        const uintptr_t pop = VisualHookSupport::Entry(popSite);
        if (!entry || !push || !pop)
            return false;
        int32_t relative = 0;
        if (!DetourRead(pushSite + 3, &relative, sizeof(relative)))
            return false;
        g_rendererGlobal = pushSite + 7 + static_cast<intptr_t>(relative);
        g_push = reinterpret_cast<PushFn>(push);
        g_pop = reinterpret_cast<PopFn>(pop);
        static constexpr BYTE expected[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18};
        g_prepared = VisualHookSupport::Prepare(g_render, entry, expected, sizeof(expected),
                                                reinterpret_cast<void *>(&Render));
        return g_prepared;
    }
} // namespace

// Shared frame ownership: TP leases this existing bridge even when thermal is off.
// A thermal toggle must not remove the frame callback while TP still needs it.
namespace VisualHookSupport
{
    bool AcquireScenePass(uintptr_t expectedEntry)
    {
        AcquireSRWLockExclusive(&g_lifecycle);
        bool ok = PrepareThermal();
        if (ok && EntryAddress(g_render) != expectedEntry)
        {
            SetLastError(ERROR_REVISION_MISMATCH);
            ok = false;
        }
        if (ok) ok = Enable(g_render);
        if (ok)
            InterlockedExchange(&g_scenePassLease, 1);
        const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
        ReleaseSRWLockExclusive(&g_lifecycle);
        SetLastError(error);
        return ok;
    }

    bool ReleaseScenePass()
    {
        AcquireSRWLockExclusive(&g_lifecycle);
        InterlockedExchange(&g_scenePassLease, 0);
        bool ok = InterlockedCompareExchange(&g_thermal, 0, 0) ? Drained(g_render) : Disable(g_render);
        const DWORD error = ok ? ERROR_SUCCESS : ERROR_RETRY;
        ReleaseSRWLockExclusive(&g_lifecycle);
        SetLastError(error);
        return ok;
    }
}

bool ThermalVision::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = PrepareThermal();
    if (ok)
    {
        InterlockedExchange(&g_thermal, 1);
        ok = VisualHookSupport::Enable(g_render);
        if (!ok)
            InterlockedExchange(&g_thermal, 0);
    }
    isEnabled = ok;
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool ThermalVision::TryUninstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    InterlockedExchange(&g_thermal, 0);
    bool ok = InterlockedCompareExchange(&g_scenePassLease, 0, 0) ? true : VisualHookSupport::Disable(g_render);
    if (InterlockedCompareExchange(&g_faulted, 0, 0))
    {
        SetLastError(ERROR_INVALID_DATA);
        ok = false;
    }
    isEnabled = false;
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

void ThermalVision::Install()
{
    TryInstall();
}

void ThermalVision::Uninstall()
{
    TryUninstall();
}
