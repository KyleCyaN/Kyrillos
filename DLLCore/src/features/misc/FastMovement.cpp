#include "../../../../include/minhook/include/MinHook.h"
#include "FastMovement.h"
#include "features.h"
#include "memory.h"
#include "utils/DllLogger.h"
#include <Windows.h>
#include <float.h>
#include <math.h>
#include <psapi.h>
#include <stdint.h>
#include <string.h>

bool FastMovement::isEnabled = false;
float FastMovement::speed = 6.0f;

namespace
{
    constexpr BYTE kOriginal[8] = {0xF3, 0x0F, 0x11, 0x87, 0x9C, 0x07, 0x00, 0x00};
    constexpr BYTE kMovePattern[] = {
        0xF3, 0x0F, 0x11, 0x87, 0x00, 0x00, 0x00, 0x00, // movss dword ptr [rdi+79Ch], xmm0
        0xF3, 0x0F, 0x59, 0xF0, // mulss xmm6, xmm0
    };
    constexpr char kMoveMask[] =
            "****????" // movss dword ptr [rdi+79Ch], xmm0
            "****"; // mulss xmm6, xmm0
    static_assert(sizeof(kMovePattern) == sizeof(kMoveMask) - 1, "AOB/mask length mismatch");
    constexpr SIZE_T kStubSize = 27;
    constexpr SIZE_T kStubCapacity = 0x1000; // Memory::AllocateNear's code page.
    static_assert(sizeof(float) == sizeof(LONG) && sizeof(uintptr_t) == 8);

    // Win32/x64 single-word publication, not the representation of a C++ atomic object.
    // The writer uses InterlockedExchange; the generated consumer performs one
    // naturally aligned 32-bit MOVSS memory load. This word publishes no other data.
    alignas(4) volatile LONG g_publishedSpeedBits = 0x40C00000; // 6.0f
    SRWLOCK g_lock = SRWLOCK_INIT;
    uintptr_t g_moduleBase = 0;
    uintptr_t g_hookAddr = 0;
    BYTE *g_shellcode = nullptr;
    bool g_stubReady = false;
    bool g_hookCreated = false;
    void *g_trampoline = nullptr;
    bool g_lastConfirmedEnabled = false;
    bool g_settled = true;
    bool g_attempted = false;
    bool g_lastRequested = false;
    ULONGLONG g_lastAttempt = 0;


    bool CheckedAdd(uintptr_t base, SIZE_T size, uintptr_t &out)
    {
        if (size > UINTPTR_MAX - base)
            return false;
        out = base + size;
        return true;
    }

    bool ReadExact(uintptr_t address, void *out, SIZE_T size)
    {
        SIZE_T read = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(address),
                               out, size, &read) || read != size)
        {
            if (!GetLastError()) SetLastError(ERROR_PARTIAL_COPY);
            return false;
        }
        return true;
    }

    bool Fail(DWORD error, const char *stage)
    {
        DllLogger::Log("MOVESPEED", stage);
        DllLogger::LogAddr("MOVESPEED", "error=", error, "");
        SetLastError(error);
        return false;
    }

    bool PrepareStub()
    {
        const uintptr_t module = Memory::GetModuleBase(GAME_MODULE);
        if (!module) return Fail(ERROR_MOD_NOT_FOUND, "module unavailable");
        if (g_moduleBase && module != g_moduleBase)
            return Fail(ERROR_INVALID_ADDRESS, "module changed; retained stub not reused");

        if (!g_hookAddr)
        {
            const uintptr_t target = Memory::FindUniquePattern(GAME_MODULE, kMovePattern, kMoveMask);
            MODULEINFO info{};
            if (!target || !GetModuleInformation(GetCurrentProcess(),
                                                 reinterpret_cast<HMODULE>(module), &info, sizeof(info)))
                return Fail(ERROR_INVALID_ADDRESS, "exact instruction not found");
            if (target < module || target - module > info.SizeOfImage ||
                sizeof(kOriginal) > info.SizeOfImage - (target - module))
                return Fail(ERROR_INVALID_ADDRESS, "instruction outside image");
            BYTE original[sizeof(kOriginal)]{};
            if (!ReadExact(target, original, sizeof(original))) return false;
            if (memcmp(original, kOriginal, sizeof(original)))
                return Fail(ERROR_INVALID_DATA, "instruction changed before installation");
            g_moduleBase = module;
            g_hookAddr = target;
        }

        uintptr_t next = 0, returnAddress = 0;
        if (!CheckedAdd(g_hookAddr, 5, next) ||
            !CheckedAdd(g_hookAddr, sizeof(kOriginal), returnAddress))
            return Fail(ERROR_ARITHMETIC_OVERFLOW, "entry address overflow");
        if (!g_shellcode)
        {
            g_shellcode = static_cast<BYTE *>(Memory::AllocateNear(g_hookAddr));
            if (!g_shellcode) return Fail(ERROR_NOT_ENOUGH_MEMORY, "near allocation failed");
        }
        uintptr_t stubEnd = 0;
        int32_t outbound = 0, inbound = 0;
        const uintptr_t stub = reinterpret_cast<uintptr_t>(g_shellcode);
        if (!CheckedAdd(stub, kStubSize, stubEnd))
            return Fail(ERROR_ARITHMETIC_OVERFLOW, "stub address overflow");
        if (!Memory::TryRel32(next, stub, outbound) ||
            !Memory::TryRel32(stubEnd, returnAddress, inbound))
            return Fail(ERROR_INVALID_ADDRESS, "outbound or return jump exceeds rel32");
        if (g_stubReady) return true; // Never rewrite a previously published stub.

        // Single generation: replace the native result with the configured speed.
        BYTE code[kStubSize] = {0x48, 0xB8}; // mov rax, publication word
        const uintptr_t published = reinterpret_cast<uintptr_t>(&g_publishedSpeedBits);
        memcpy(code + 2, &published, sizeof(published));
        const BYTE operation[] = {0xF3, 0x0F, 0x10, 0x00}; // movss xmm0, [rax]
        memcpy(code + 10, operation, sizeof(operation));
        memcpy(code + 14, kOriginal, sizeof(kOriginal));
        code[22] = 0xE9;
        memcpy(code + 23, &inbound, sizeof(inbound));
        static_assert(sizeof(code) <= kStubCapacity);
        Memory::WriteResult detail{};
        if (!Memory::WriteBytes(stub, code, sizeof(code), &detail)) return false;
        BYTE verified[kStubSize]{};
        if (!ReadExact(stub, verified, sizeof(verified))) return false;
        if (memcmp(verified, code, sizeof(code)))
            return Fail(ERROR_WRITE_FAULT, "stub verification failed");
        DWORD oldProt = 0;
        if (!VirtualProtect(g_shellcode, kStubCapacity, PAGE_EXECUTE_READ, &oldProt))
            return Fail(GetLastError(), "stub protection failed; not published");
        if (!FlushInstructionCache(GetCurrentProcess(), g_shellcode, sizeof(code)))
            return Fail(GetLastError(), "stub cache flush failed; not published");
        g_stubReady = true;
        return true;
    }

    bool VerifyEntry(bool enabled)
    {
        BYTE bytes[sizeof(kOriginal)]{};
        if (!ReadExact(g_hookAddr, bytes, sizeof(bytes))) return false;
        if (!enabled)
            return !memcmp(bytes, kOriginal, sizeof(bytes)) ||
                   Fail(ERROR_WRITE_FAULT, "entry restoration not verified");
        // Retained MinHook patches five bytes, leaves the remaining original bytes
        // intact, and uses a nearby relay. Its decoder covers the whole instruction.
        if (bytes[0] != 0xE9 || memcmp(bytes + 5, kOriginal + 5, 3))
            return Fail(ERROR_WRITE_FAULT, "entry patch not verified");
        int32_t displacement = 0;
        memcpy(&displacement, bytes + 1, sizeof(displacement));
        uintptr_t next = 0, relay = 0;
        if (!CheckedAdd(g_hookAddr, 5, next))
            return Fail(ERROR_ARITHMETIC_OVERFLOW, "relay address overflow");
        if (displacement >= 0)
        {
            if (!CheckedAdd(next, static_cast<SIZE_T>(displacement), relay))
                return Fail(ERROR_ARITHMETIC_OVERFLOW, "relay address overflow");
        } else
        {
            const uintptr_t distance = static_cast<uintptr_t>(-int64_t(displacement));
            if (distance > next) return Fail(ERROR_ARITHMETIC_OVERFLOW, "relay underflow");
            relay = next - distance;
        }
        BYTE relayBytes[14]{};
        if (!ReadExact(relay, relayBytes, sizeof(relayBytes))) return false;
        constexpr BYTE jump[] = {0xFF, 0x25, 0, 0, 0, 0};
        uintptr_t destination = 0;
        memcpy(&destination, relayBytes + 6, sizeof(destination));
        return (!memcmp(relayBytes, jump, sizeof(jump)) &&
                destination == reinterpret_cast<uintptr_t>(g_shellcode)) ||
               Fail(ERROR_WRITE_FAULT, "relay destination not verified");
    }

    bool ApplyState(bool enabled)
    {
        if (enabled)
        {
            if (!PrepareStub()) return false;
            if (!g_hookCreated)
            {
                const MH_STATUS initialized = MH_Initialize();
                if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED)
                    return Fail(ERROR_INVALID_FUNCTION, "detour initialization failed");
                const MH_STATUS created = MH_CreateHook(reinterpret_cast<void *>(g_hookAddr),
                                                        g_shellcode, &g_trampoline);
                if (created != MH_OK)
                {
                    DllLogger::Log("MOVESPEED", MH_StatusToString(created));
                    return Fail(ERROR_INVALID_FUNCTION, "detour creation failed");
                }
                g_hookCreated = true;
            }
            // MinHook's x64 slot is 64 bytes, containing the retained trampoline/relay.
            // Flush it before publication, including on a retry after a failed flush.
            uintptr_t slotEnd = 0;
            if (!CheckedAdd(reinterpret_cast<uintptr_t>(g_trampoline), 64, slotEnd))
                return Fail(ERROR_ARITHMETIC_OVERFLOW, "backend slot overflow");
            if (!FlushInstructionCache(GetCurrentProcess(), g_trampoline, 64))
                return Fail(GetLastError(), "backend cache flush failed; not enabled");
        } else if (!g_hookCreated)
        {
            return true;
        }
        // Existing backend coordinates enumerated threads, retains failed resumes
        // and retries protection/cache finalization after a committed patch.
        const MH_STATUS status = enabled
                                     ? MH_EnableHook(reinterpret_cast<void *>(g_hookAddr))
                                     : MH_DisableHook(reinterpret_cast<void *>(g_hookAddr));
        if (status != MH_OK && status != (enabled ? MH_ERROR_ENABLED : MH_ERROR_DISABLED))
        {
            DllLogger::Log("MOVESPEED", MH_StatusToString(status));
            return Fail(
                status == MH_ERROR_MEMORY_PROTECT
                    ? ERROR_ACCESS_DENIED
                    : status == MH_ERROR_THREAD_COORDINATION
                          ? ERROR_RETRY
                          : status == MH_ERROR_PATCH_FINALIZATION
                                ? ERROR_WRITE_FAULT
                                : ERROR_INVALID_FUNCTION, "transaction incomplete; ownership retained");
        }
        return VerifyEntry(enabled);
    }

    void UpdateLocked(bool requested, float configured)
    {
        if (requested)
        {
            if (!(configured > 0.0f && configured <= FLT_MAX))
            {
                // Keep the UI value and last valid publication; never publish NaN/Inf.
                if (!g_attempted || GetTickCount64() - g_lastAttempt >= 1000)
                {
                    g_attempted = true;
                    g_lastAttempt = GetTickCount64();
                    Fail(ERROR_INVALID_PARAMETER, "invalid configured speed; not published");
                }
                return;
            }
            LONG bits = 0;
            memcpy(&bits, &configured, sizeof(bits));
            InterlockedExchange(&g_publishedSpeedBits, bits);
        }
        if (g_settled && requested == g_lastConfirmedEnabled) return;
        const ULONGLONG now = GetTickCount64();
        if (g_attempted && requested == g_lastRequested && now - g_lastAttempt < 1000)
            return;
        g_attempted = true;
        g_lastRequested = requested;
        g_lastAttempt = now;
        const bool completed = ApplyState(requested);
        g_settled = completed;
        if (completed)
        {
            // Only a fully finalized and read-back-verified transaction updates the
            // applied state. Failed operations remain retryable; desired UI is intact.
            g_lastConfirmedEnabled = requested;
            FastMovement::isEnabled = requested;
            DllLogger::Log("MOVESPEED",
                           requested
                               ? "enabled; native speed replaced"
                               : "disabled; stub and backend trampoline retained");
        }
        // No FreeNear, RemoveHook or Uninitialize: entry restoration is not evidence
        // that an in-flight consumer has left the stub/relay/trampoline or DLL data.
    }
} // namespace

namespace FastMovement
{
    // Internal caller interface kept out of the existing public header/ABI.
    void UpdateRequestedState(bool requested, float configured)
    {
        AcquireSRWLockExclusive(&g_lock);
        UpdateLocked(requested, configured);
        const DWORD error = GetLastError();
        ReleaseSRWLockExclusive(&g_lock);
        SetLastError(error);
    }

    void Install()
    {
        UpdateRequestedState(true, speed);
    }

    void Uninstall()
    {
        UpdateRequestedState(false, 0.0f);
    }
} // namespace FastMovement
