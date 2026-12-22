#include "Recoilless.h"
#include "features/common/RetainedDetour.h"
#include "memory.h"
#include "features.h"
#include "../../utils/DllLogger.h"
#include <Windows.h>
#include <stdint.h>
#include <string.h>

bool Recoilless::isEnabled = false;

namespace
{
    static_assert(sizeof(void *) == 8, "Recoilless requires Windows x64");

    // IDA input SHA-256:
    // edd31292b0a6631c011342d653b0100d36efa793d83922ccc2d72e3316e6b015
    // Block the recoil-only producer AND consumer before either touches state.
    // Weapon random camera rotation is a separate path (including roll). Its native
    // state still advances; only its contribution to the output quaternion is discarded.
    // Reaction rotation, timed positional/angular shake and additive view overlays
    // are suppressed under the same switch; base look/following/FOV stay native.
    // Do not block the shared yaw/pitch setters: normal look input uses them too.
    // No per-frame writes to player+0x584/+0x588/+0x58C are performed here.
    static constexpr BYTE kQueuePattern[] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x48, 0x8B, 0xD9, 0x48, 0x8B, 0x89,
        0x88, 0x01, 0x00, 0x00, 0xE8, 0, 0, 0, 0, 0x48, 0x85, 0xC0, 0x74, 0x73,
        0x44, 0x0F, 0xB6, 0x8B, 0x52, 0x05, 0x00, 0x00, 0x48, 0x8D, 0x54, 0x24,
        0x30, 0x44, 0x0F, 0xB6, 0x83, 0x53, 0x05, 0x00, 0x00
    };
    static constexpr char kQueueMask[] =
            "*****************????**************************";
    static constexpr BYTE kQueueEntry[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20};

    static constexpr BYTE kApplyPattern[] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x0F, 0x29, 0x74, 0x24, 0x40, 0x48,
        0x8D, 0x54, 0x24, 0x20, 0x0F, 0x28, 0xD1, 0x0F, 0x29, 0x7C, 0x24, 0x30,
        0x48, 0x8B, 0xD9, 0xE8, 0, 0, 0, 0, 0x0F, 0x57, 0xFF, 0xF3, 0x0F, 0x10,
        0x00, 0xF3, 0x0F, 0x58, 0x83, 0x84, 0x05, 0x00, 0x00
    };
    static constexpr char kApplyMask[] =
            "****************************????***************";
    static constexpr BYTE kApplyEntry[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x50};
    static_assert(sizeof(kQueuePattern) == sizeof(kQueueMask) - 1, "Queue AOB/mask mismatch");
    static_assert(sizeof(kApplyPattern) == sizeof(kApplyMask) - 1, "Apply AOB/mask mismatch");

    // IDA RVA 0x4A1A10; unique entry signature from the same input above.
    static constexpr BYTE kShakePattern[] = {
        0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x68, 0x10,
        0x48, 0x89, 0x70, 0x18, 0x57, 0x48, 0x81, 0xEC, 0xA0, 0, 0, 0, 0x33, 0xED
    };
    static constexpr char kShakeMask[] = "******?***?***?**********";
    static constexpr BYTE kShakeEntry[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08};
    static_assert(sizeof(kShakePattern) == sizeof(kShakeMask) - 1, "Shake AOB/mask mismatch");

    // Additional verified camera effect consumers. No shared yaw/pitch setter is patched.
    static constexpr BYTE kReactionPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0, 0x57, 0x48, 0x81, 0xEC, 0xA0, 0x00, 0x00, 0x00, 0x48, 0x8B, 0xD9
    };
    static constexpr char kReactionMask[] = "****?***********";
    static constexpr BYTE kReactionEntry[] = {0x48, 0x89, 0x5C, 0x24, 0x10};
    static_assert(sizeof(kReactionPattern) == sizeof(kReactionMask) - 1, "Reaction AOB/mask mismatch");
    static constexpr BYTE kTimedPattern[] = {
        0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0, 0x48, 0x89, 0x70, 0, 0x55, 0x57, 0x41, 0x54, 0x41, 0x56, 0x41, 0x57,
        0x48, 0x8D, 0x68, 0, 0x48, 0x81, 0xEC, 0x10, 0x01, 0x00, 0x00, 0x0F, 0x29, 0x70, 0, 0x0F, 0x29, 0x78, 0, 0x44,
        0x0F, 0x29, 0x40, 0, 0x44, 0x0F, 0x29, 0x48, 0, 0x44, 0x0F, 0x29, 0x50
    };
    static constexpr char kTimedMask[] = "******?***?***********?**********?***?****?****?****";
    static constexpr BYTE kTimedEntry[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10};
    static_assert(sizeof(kTimedPattern) == sizeof(kTimedMask) - 1, "Timed AOB/mask mismatch");
    static constexpr BYTE kViewPattern[] = {
        0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0, 0x48, 0x89, 0x70, 0, 0x55, 0x57, 0x41, 0x56, 0x48, 0x8D, 0xA8, 0, 0, 0,
        0, 0x48, 0x81, 0xEC, 0xA0, 0x02, 0x00, 0x00
    };
    static constexpr char kViewMask[] = "******?***?*******????*******";
    static constexpr BYTE kViewEntry[] = {0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x18};
    static_assert(sizeof(kViewPattern) == sizeof(kViewMask) - 1, "View AOB/mask mismatch");

    enum class Callback { Recoil, RandomRotation, ReactionRotation, TimedShake, ViewOverlays };

    struct Block
    {
        const char *name;
        const BYTE *pattern;
        const char *mask;
        const BYTE *entry;
        SIZE_T span;
        Callback callback;
        uintptr_t address;
        RetainedDetour detour;
    };

    // Recoil spans: PUSH RBX (2) + SUB RSP,imm8 (4).
    // Shake span: MOV RAX,RSP (3) + MOV [RAX+8],RBX (4); no split instructions.
    static Block s_Blocks[] = {
        {
            "PlayerComponent_QueueWeaponRecoilOnShot", kQueuePattern, kQueueMask, kQueueEntry, sizeof(kQueueEntry),
            Callback::Recoil, 0, {}
        },
        {
            "PlayerComponent_ApplyWeaponRecoilAndRecovery", kApplyPattern, kApplyMask, kApplyEntry, sizeof(kApplyEntry),
            Callback::Recoil, 0, {}
        },
        {
            "GameCamera_UpdateRandomShakeRotation", kShakePattern, kShakeMask, kShakeEntry, sizeof(kShakeEntry),
            Callback::RandomRotation, 0, {}
        },
        {
            "GameCamera_UpdateReactionRotation", kReactionPattern, kReactionMask, kReactionEntry,
            sizeof(kReactionEntry), Callback::ReactionRotation, 0, {}
        },
        {
            "GameCamera_UpdateTimedShakeTransform", kTimedPattern, kTimedMask, kTimedEntry, sizeof(kTimedEntry),
            Callback::TimedShake, 0, {}
        },
        {
            "GameCamera_UpdateViewTransform", kViewPattern, kViewMask, kViewEntry, sizeof(kViewEntry),
            Callback::ViewOverlays, 0, {}
        }
    };
    static constexpr size_t kShakeBlock = 2;

    // Windows x64 ABI: RCX=camera, EDX=deltaMs, R8=in/out quaternion (16 bytes).
    // RetainedDetour creates and publishes the trampoline before enabling the entry;
    // it is never removed or rewritten after publication, even on partial failure.
    static uintptr_t __fastcall SuppressWeaponCameraRotation(void *camera, int deltaMs,
                                                             float *orientation)
    {
        using UpdateShake = uintptr_t (__fastcall *)(void *, int, float *);
        const auto original = reinterpret_cast<UpdateShake>(s_Blocks[kShakeBlock].detour.trampoline);
        float scratch[4];
        memcpy(scratch, orientation, sizeof(scratch));
        // Run native timers, decay, oscillator integration and PRNG exactly once.
        // Never copy scratch back: the caller retains its normal look quaternion.
        (void) original(camera, deltaMs, scratch);
        // The only code caller (GameCamera_UpdateViewTransform) ignores RAX.
        // Do not return the native helper's possible pointer into stack scratch.
        return 0;
    }

    static constexpr size_t kReactionBlock = 3;
    static constexpr size_t kTimedBlock = 4;
    static constexpr size_t kViewBlock = 5;

    static uintptr_t __fastcall SuppressReactionCameraRotation(void *camera, int deltaMs,
                                                               float *orientation)
    {
        using Update = uintptr_t (__fastcall *)(void *, int, float *);
        const auto original = reinterpret_cast<Update>(s_Blocks[kReactionBlock].detour.trampoline);
        float scratch[4];
        memcpy(scratch, orientation, sizeof(scratch));
        (void) original(camera, deltaMs, scratch);
        return 0;
    }

    static uintptr_t __fastcall SuppressTimedCameraShake(void *camera, int deltaMs)
    {
        using Update = uintptr_t (__fastcall *)(void *, int);
        const auto original = reinterpret_cast<Update>(s_Blocks[kTimedBlock].detour.trampoline);
        auto *bytes = static_cast<BYTE *>(camera);
        float amplitude;
        memcpy(&amplitude, bytes + 0xB0, sizeof(amplitude));
        const float zero = 0.0f;
        memcpy(bytes + 0xB0, &zero, sizeof(zero));
        // Native code removes its previous transform, advances the timer and PRNG,
        // then produces zero new positional/angular displacement at amplitude zero.
        const uintptr_t result = original(camera, deltaMs);
        int remaining;
        memcpy(&remaining, bytes + 0xA8, sizeof(remaining));
        // Keep a still-live request available when the user disables Recoilless.
        // Do not resurrect an amplitude that native expiry/target reset cleared.
        if (remaining > 0) memcpy(bytes + 0xB0, &amplitude, sizeof(amplitude));
        return result;
    }

    struct NeutralViewOverlays
    {
        BYTE *camera;
        BYTE rotations[32];
        BYTE animation;
        uintptr_t node;
        int phase;

        explicit NeutralViewOverlays(void *p) : camera(static_cast<BYTE *>(p))
        {
            memcpy(rotations, camera + 0x118, sizeof(rotations));
            animation = camera[0x289];
            memcpy(&node, camera + 0x20, sizeof(node));
            memcpy(&phase, camera + 0x150, sizeof(phase));
            // Both are ADDITIVE quaternions. (0,0,0,1), never all-zero, is neutral.
            static constexpr float identity[8] = {0, 0, 0, 1, 0, 0, 0, 1};
            memcpy(camera + 0x118, identity, sizeof(identity));
            camera[0x289] = 0; // skip additional animated camera rotation
        }

        ~NeutralViewOverlays()
        {
            uintptr_t currentNode;
            int currentPhase;
            memcpy(&currentNode, camera + 0x20, sizeof(currentNode));
            memcpy(&currentPhase, camera + 0x150, sizeof(currentPhase));
            // A native camera transition/reset owns its new state. Do not put stale
            // overlays back onto a replacement camera or overwrite its reset values.
            if (currentNode == node && currentPhase == phase)
            {
                memcpy(camera + 0x118, rotations, sizeof(rotations));
                camera[0x289] = animation;
            }
        }

        NeutralViewOverlays(const NeutralViewOverlays &) = delete;

        NeutralViewOverlays &operator=(const NeutralViewOverlays &) = delete;
    };

    static uintptr_t __fastcall SuppressViewOverlays(void *camera, int deltaMs)
    {
        using Update = uintptr_t (__fastcall *)(void *, int);
        const auto original = reinterpret_cast<Update>(s_Blocks[kViewBlock].detour.trampoline);
        NeutralViewOverlays neutral(camera);
        // Base look quaternion +0x58, base position +0x4C, normal following, FOV,
        // camera transitions and audio-listener updates continue through native code.
        return original(camera, deltaMs);
    }

    static void *DestinationFor(Callback callback);

    static SRWLOCK s_Lifecycle = SRWLOCK_INIT;
    static void *s_ReturnZero = nullptr;
    static bool s_Installed = false;

    static void *DestinationFor(Callback callback)
    {
        switch (callback)
        {
            case Callback::RandomRotation: return reinterpret_cast<void *>(&SuppressWeaponCameraRotation);
            case Callback::ReactionRotation: return reinterpret_cast<void *>(&SuppressReactionCameraRotation);
            case Callback::TimedShake: return reinterpret_cast<void *>(&SuppressTimedCameraShake);
            case Callback::ViewOverlays: return reinterpret_cast<void *>(&SuppressViewOverlays);
            default: return s_ReturnZero;
        }
    }

    static bool s_ResolveAttempted = false;
    static ULONGLONG s_LastResolve = 0;
    static DWORD s_LastReportedError = ERROR_SUCCESS;
    static const char *s_LastReportedStage = nullptr;

    static void ReportFailure(const char *stage, DWORD error)
    {
        if (s_LastReportedStage != stage || s_LastReportedError != error)
        {
            DllLogger::Log("RECOILLESS", stage);
            DllLogger::LogAddr("RECOILLESS", "error=", error, "");
            s_LastReportedStage = stage;
            s_LastReportedError = error;
        }
    }

    static bool ResolveLocked()
    {
        bool complete = true;
        for (const auto &block: s_Blocks)
            if (!block.address) complete = false;
        if (complete) return true;
        if (!Memory::GetModuleBase(GAME_MODULE))
        {
            SetLastError(ERROR_MOD_NOT_FOUND);
            return false;
        }
        const ULONGLONG now = GetTickCount64();
        if (s_ResolveAttempted && now - s_LastResolve < 5000)
        {
            SetLastError(ERROR_RETRY);
            return false;
        }
        s_ResolveAttempted = true;
        s_LastResolve = now;
        complete = true;
        for (auto &block: s_Blocks)
        {
            if (!block.address)
                block.address = Memory::FindUniquePattern(GAME_MODULE, block.pattern, block.mask);
            if (!block.address) complete = false;
        }
        if (!complete) SetLastError(ERROR_NOT_FOUND);
        return complete;
    }

    static bool CreateReturnStubLocked()
    {
        if (s_ReturnZero) return true;
        void *page = VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!page) return false;
        // The verified callers ignore RAX. No float/struct result is consumed.
        // Returning before the original prologue preserves RSP and all arguments.
        static constexpr BYTE code[] = {0x31, 0xC0, 0xC3}; // xor eax,eax; ret
        memcpy(page, code, sizeof(code));
        DWORD oldProtect = 0;
        if (!VirtualProtect(page, 0x1000, PAGE_EXECUTE_READ, &oldProtect) ||
            !FlushInstructionCache(GetCurrentProcess(), page, 0x1000))
        {
            const DWORD error = GetLastError();
            VirtualFree(page, 0, MEM_RELEASE);
            SetLastError(error);
            return false;
        }
        // Keep this RX page across disable/re-enable, like the retained trampolines.
        // A thread already redirected to it must never enter freed storage.
        s_ReturnZero = page;
        return true;
    }

    static bool DisableLocked()
    {
        // A partial disable is no longer a fully armed installation. A later enable
        // must re-arm all entries rather than trusting the previous complete state.
        s_Installed = false;
        Recoilless::isEnabled = false;
        bool complete = true;
        DWORD firstError = ERROR_SUCCESS;
        for (auto &block: s_Blocks)
        {
            if (!RetainedDetourDisable(&block.detour))
            {
                if (!firstError) firstError = GetLastError();
                complete = false;
            }
        }
        if (!complete) SetLastError(firstError ? firstError : ERROR_GEN_FAILURE);
        return complete;
    }

    static bool InstallLocked()
    {
        if (s_Installed) return true;
        if (!ResolveLocked() || !CreateReturnStubLocked()) return false;
        // Resolve and verify ALL targets before changing any entry.
        for (const auto &block: s_Blocks)
        {
            if (!block.detour.created)
            {
                BYTE observed[16] = {};
                if (!DetourRead(block.address, observed, block.span)) return false;
                if (memcmp(observed, block.entry, block.span) != 0)
                {
                    SetLastError(ERROR_INVALID_DATA);
                    return false;
                }
            }
        }
        for (auto &block: s_Blocks)
        {
            if (!RetainedDetourEnable(&block.detour, block.address,
                                      DestinationFor(block.callback),
                                      block.span))
            {
                const DWORD installError = GetLastError();
                // Retain every detour and restoration obligation even on partial failure.
                if (!DisableLocked()) ReportFailure("partial install; restore pending", GetLastError());
                SetLastError(installError);
                return false;
            }
        }
        s_Installed = true;
        Recoilless::isEnabled = true;
        s_LastReportedStage = nullptr;
        s_LastReportedError = ERROR_SUCCESS;
        DllLogger::Log("RECOILLESS",
                       "recoil producer/consumer blocked; random/reaction/timed camera shake and additive view overlays suppressed");
        return true;
    }
} // namespace

bool Recoilless::TryInstall()
{
    AcquireSRWLockExclusive(&s_Lifecycle);
    const bool ok = InstallLocked();
    const DWORD error = GetLastError();
    if (!ok) ReportFailure("entry block install pending", error);
    ReleaseSRWLockExclusive(&s_Lifecycle);
    SetLastError(error);
    return ok;
}

bool Recoilless::TryUninstall()
{
    AcquireSRWLockExclusive(&s_Lifecycle);
    const bool ok = DisableLocked();
    const DWORD error = GetLastError();
    if (!ok) ReportFailure("entry restore pending", error);
    ReleaseSRWLockExclusive(&s_Lifecycle);
    SetLastError(error);
    return ok;
}

void Recoilless::Install()
{
    (void) TryInstall();
}

void Recoilless::Uninstall()
{
    (void) TryUninstall();
}
