#pragma once
#include <Windows.h>
#include <stdint.h>
#include <string.h>
#include "../../../../include/minhook/include/MinHook.h"
#include "../../../../include/minhook/src/hde/hde64.h"

// Entry management only. Disabled stubs, relays and trampolines stay retained.
// Callers keep their existing instruction semantics and continuation address.
typedef struct RetainedDetour
{
    SRWLOCK lock;
    uintptr_t address;
    void *destination;
    void *trampoline;
    SIZE_T span;
    BYTE original[16];
    BOOL created;
    BOOL restorePending;
    MH_STATUS lastStatus;
} RetainedDetour;

static inline BOOL DetourRead(uintptr_t address, void *out, SIZE_T bytes)
{
    SIZE_T read = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (const void *) address, out, bytes, &read))
        return FALSE;
    if (read == bytes) return TRUE;
    SetLastError(ERROR_PARTIAL_COPY);
    return FALSE;
}

static inline BOOL DetourStatus(RetainedDetour *r, MH_STATUS status)
{
    r->lastStatus = status;
    if (status == MH_OK) return TRUE;
    DWORD error = ERROR_INVALID_FUNCTION;
    if (status == MH_ERROR_MEMORY_ALLOC) error = ERROR_NOT_ENOUGH_MEMORY;
    else if (status == MH_ERROR_ALREADY_CREATED) error = ERROR_ALREADY_EXISTS;
    else if (status == MH_ERROR_MEMORY_PROTECT) error = ERROR_ACCESS_DENIED;
    else if (status == MH_ERROR_THREAD_COORDINATION || status == MH_ERROR_PATCH_FINALIZATION)
        error = ERROR_RETRY;
    else if (status == MH_ERROR_UNSUPPORTED_FUNCTION) error = ERROR_NOT_SUPPORTED;
    SetLastError(error);
    return FALSE;
}

static inline BOOL DetourVerify(RetainedDetour *r, BOOL enabled)
{
    BYTE current[16] = {0};
    if (!DetourRead(r->address, current, r->span)) return FALSE;
    if (!enabled)
    {
        if (memcmp(current, r->original, r->span) == 0) return TRUE;
    } else if (current[0] == 0xE9 &&
               memcmp(current + 5, r->original + 5, r->span - 5) == 0)
    {
        int32_t relative = 0;
        uintptr_t relay = r->address + 5;
        memcpy(&relative, current + 1, sizeof(relative));
        if (relative >= 0)
        {
            if ((uintptr_t) relative > UINTPTR_MAX - relay)
            {
                SetLastError(ERROR_ARITHMETIC_OVERFLOW);
                return FALSE;
            }
            relay += (uintptr_t) relative;
        } else
        {
            const uintptr_t distance = (uintptr_t) (-(int64_t) relative);
            if (distance > relay)
            {
                SetLastError(ERROR_ARITHMETIC_OVERFLOW);
                return FALSE;
            }
            relay -= distance;
        }
        BYTE bytes[14] = {0};
        uintptr_t destination = 0;
        static const BYTE jump[6] = {0xFF, 0x25, 0, 0, 0, 0};
        if (!DetourRead(relay, bytes, sizeof(bytes))) return FALSE;
        memcpy(&destination, bytes + 6, sizeof(destination));
        if (memcmp(bytes, jump, sizeof(jump)) == 0 && destination == (uintptr_t) r->destination)
            return TRUE;
    }
    SetLastError(ERROR_WRITE_FAULT);
    return FALSE;
}

static inline BOOL DetourEnableLocked(RetainedDetour *r, uintptr_t address,
                                      void *destination, SIZE_T span)
{
    if (!address || !destination || span < 5 || span > sizeof(r->original) ||
        span > UINTPTR_MAX - address)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (r->created && (r->address != address || r->destination != destination || r->span != span))
    {
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }
    if (r->created)
    {
        BYTE current[16] = {0};
        if (!DetourRead(address, current, span)) return FALSE;
        if (memcmp(current, r->original, span) != 0 && !DetourVerify(r, TRUE))
            return FALSE; // Do not overwrite a foreign patch on a later enable.
    }
    if (!r->created)
    {
        BYTE source[32] = {0};
        if (!DetourRead(address, source, span)) return FALSE;
        SIZE_T used = 0;
        while (used < span)
        {
            hde64s instruction = {0};
            hde64_disasm(source + used, &instruction);
            if (!instruction.len || (instruction.flags & F_ERROR) || instruction.len > span - used ||
                (used < 5 && (instruction.opcode == 0xC2 || instruction.opcode == 0xC3 ||
                              instruction.opcode == 0xE9 || instruction.opcode == 0xEB)))
            {
                SetLastError(ERROR_NOT_SUPPORTED);
                return FALSE;
            }
            used += instruction.len;
        }
        MH_STATUS status = MH_Initialize();
        if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
            return DetourStatus(r, status);
        if (!DetourStatus(r, MH_CreateHook((void *) address, destination, &r->trampoline)))
            return FALSE;
        r->address = address;
        r->destination = destination;
        r->span = span;
        memcpy(r->original, source, span);
        r->created = TRUE;
    }
    // Allocation helpers supply one code page; no executable bytes are rebuilt here.
    if (!FlushInstructionCache(GetCurrentProcess(), destination, 0x1000) ||
        !FlushInstructionCache(GetCurrentProcess(), r->trampoline, 64))
        return FALSE;
    r->restorePending = TRUE;
    MH_STATUS status = MH_EnableHook((void *) address);
    if (status != MH_OK && status != MH_ERROR_ENABLED) return DetourStatus(r, status);
    r->lastStatus = status;
    return DetourVerify(r, TRUE);
}

static inline BOOL RetainedDetourEnable(RetainedDetour *r, uintptr_t address,
                                        void *destination, SIZE_T span)
{
    AcquireSRWLockExclusive(&r->lock);
    const BOOL ok = DetourEnableLocked(r, address, destination, span);
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&r->lock);
    SetLastError(error);
    return ok;
}

static inline BOOL RetainedDetourDisable(RetainedDetour *r)
{
    AcquireSRWLockExclusive(&r->lock);
    BOOL ok = TRUE;
    if (r->created)
    {
        const MH_STATUS status = MH_DisableHook((void *) r->address);
        if (status != MH_OK && status != MH_ERROR_DISABLED) ok = DetourStatus(r, status);
        else
        {
            r->lastStatus = status;
            ok = DetourVerify(r, FALSE);
            if (ok) r->restorePending = FALSE;
        }
    }
    const DWORD error = GetLastError();
    ReleaseSRWLockExclusive(&r->lock);
    SetLastError(error);
    return ok;
}
