#pragma once
#include <Windows.h>
#include <stdint.h>
#include <string.h>
#include "RetainedDetour.h"

// Caller serializes install/restore. This owns entry bytes and finalization,
// not execution quiescence: restoring an entry does not free its old stub.
namespace FeaturePatch
{
    inline bool Relative32(uintptr_t from, size_t instructionBytes, uintptr_t to,
                           int32_t &result)
    {
        if (instructionBytes > UINTPTR_MAX - from)
            return false;
        const uintptr_t next = from + instructionBytes;
        if (to >= next)
        {
            const uintptr_t distance = to - next;
            if (distance > INT32_MAX) return false;
            result = static_cast<int32_t>(distance);
        } else
        {
            const uintptr_t distance = next - to;
            if (distance > static_cast<uintptr_t>(INT32_MAX) + 1) return false;
            result = distance == static_cast<uintptr_t>(INT32_MAX) + 1
                         ? INT32_MIN
                         : -static_cast<int32_t>(distance);
        }
        return true;
    }

    struct Entry
    {
        uintptr_t address = 0;
        SIZE_T length = 0;
        BYTE original[16]{};
        BYTE patch[16]{};

        struct Protection
        {
            uintptr_t address;
            SIZE_T length;
            DWORD original;
            bool pending;
        };

        Protection protections[2]{};
        size_t protectionCount = 0;
        bool captured = false;
        bool touched = false;
        bool installed = false;
        bool cachePending = false;
        RetainedDetour detour = {0};

        bool Read(BYTE *bytes) const
        {
            SIZE_T got = 0;
            const BOOL ok = ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(address),
                                              bytes, length, &got);
            if (!ok || got != length)
            {
                if (ok) SetLastError(ERROR_PARTIAL_COPY);
                return false;
            }
            return true;
        }

        bool Capture(uintptr_t entry, SIZE_T bytes, const BYTE *expected = nullptr)
        {
            if (captured)
            {
                if (entry == address && bytes == length) return true;
                SetLastError(ERROR_INVALID_PARAMETER);
                return false;
            }
            if (!entry || !bytes || bytes > sizeof(original) ||
                bytes > UINTPTR_MAX - entry)
            {
                SetLastError(ERROR_INVALID_PARAMETER);
                return false;
            }
            address = entry;
            length = bytes;
            protectionCount = 0;
            uintptr_t cursor = entry;
            SIZE_T remaining = bytes;
            while (remaining)
            {
                MEMORY_BASIC_INFORMATION mbi{};
                if (!VirtualQuery(reinterpret_cast<const void *>(cursor), &mbi, sizeof(mbi))) return false;
                const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
                if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
                    cursor < base || cursor - base >= mbi.RegionSize || protectionCount == 2)
                {
                    SetLastError(ERROR_INVALID_ADDRESS);
                    return false;
                }
                const SIZE_T available = mbi.RegionSize - (cursor - base);
                const SIZE_T span = remaining < available ? remaining : available;
                protections[protectionCount++] = {cursor, span, mbi.Protect, false};
                remaining -= span;
                cursor += span;
            }
            if (!Read(original)) return false;
            if (expected && memcmp(original, expected, length) != 0)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            captured = true;
            return true;
        }

        bool NeedsRestore() const
        {
            if (detour.restorePending || touched || cachePending) return true;
            for (size_t i = 0; i < protectionCount; ++i)
                if (protections[i].pending) return true;
            return false;
        }

        bool Write(const BYTE *bytes, bool enabling)
        {
            if (!captured)
            {
                SetLastError(ERROR_INVALID_STATE);
                return false;
            }
            DWORD error = ERROR_SUCCESS;
            bool writable = true;
            for (size_t i = 0; i < protectionCount; ++i)
            {
                auto &p = protections[i];
                DWORD previous = 0;
                if (!VirtualProtect(reinterpret_cast<void *>(p.address), p.length,
                                    PAGE_EXECUTE_READWRITE, &previous))
                {
                    error = GetLastError();
                    writable = false;
                    break;
                }
                // Keep the originally captured protection, including across a retry
                // after a previous restore failed and left this page writable.
                p.pending = true;
            }
            SIZE_T written = 0;
            if (writable)
            {
                const BOOL ok = WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(address),
                                                   bytes, length, &written);
                if (written)
                {
                    touched = true;
                    cachePending = true;
                }
                if (!ok || written != length)
                {
                    error = !ok ? GetLastError() : ERROR_PARTIAL_COPY;
                    if (!error) error = ERROR_WRITE_FAULT;
                }
            }
            for (size_t i = 0; i < protectionCount; ++i)
            {
                auto &p = protections[i];
                DWORD ignored = 0;
                if (p.pending)
                {
                    if (VirtualProtect(reinterpret_cast<void *>(p.address), p.length, p.original, &ignored))
                        p.pending = false;
                    else if (!error)
                    {
                        error = GetLastError();
                        if (!error) error = ERROR_GEN_FAILURE;
                    }
                }
            }
            if (cachePending)
            {
                if (FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<const void *>(address), length))
                    cachePending = false;
                else if (!error)
                {
                    error = GetLastError();
                    if (!error) error = ERROR_GEN_FAILURE;
                }
            }
            BYTE actual[16]{};
            if (!Read(actual))
            {
                if (!error)
                {
                    error = GetLastError();
                    if (!error) error = ERROR_READ_FAULT;
                }
            } else if (memcmp(actual, bytes, length) != 0 && !error) error = ERROR_WRITE_FAULT;
            if (error || !writable || written != length)
            {
                installed = false;
                SetLastError(error ? error : ERROR_GEN_FAILURE);
                return false;
            }
            installed = enabling;
            if (!enabling) touched = false;
            return true;
        }

        bool Apply(const BYTE *bytes)
        {
            if (!captured)
            {
                SetLastError(ERROR_INVALID_STATE);
                return false;
            }
            BYTE current[16]{};
            if (!Read(current)) return false;
            if (installed && memcmp(current, patch, length) == 0) return true;
            if (!NeedsRestore() && memcmp(current, original, length) != 0)
            {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
            memcpy(patch, bytes, length);
            return Write(patch, true);
        }

        bool ApplyDetour(const BYTE *bytes)
        {
            if (!captured || length < 5 || bytes[0] != 0xE9)
            {
                SetLastError(ERROR_INVALID_PARAMETER);
                return false;
            }
            int32_t relative = 0;
            memcpy(&relative, bytes + 1, sizeof(relative));
            const uintptr_t next = address + 5; // Capture proved the span does not overflow.
            uintptr_t target = next;
            if (relative >= 0)
            {
                if ((uintptr_t) relative > UINTPTR_MAX - next)
                {
                    SetLastError(ERROR_ARITHMETIC_OVERFLOW);
                    return false;
                }
                target += (uintptr_t) relative;
            } else
            {
                const uintptr_t distance = (uintptr_t) (-(int64_t) relative);
                if (distance > next)
                {
                    SetLastError(ERROR_ARITHMETIC_OVERFLOW);
                    return false;
                }
                target -= distance;
            }
            if (!detour.created)
            {
                BYTE current[16] = {0};
                if (!Read(current)) return false;
                if (memcmp(current, original, length))
                {
                    SetLastError(ERROR_INVALID_DATA);
                    return false;
                }
            }
            installed = RetainedDetourEnable(&detour, address, (void *) target, length) != FALSE;
            return installed;
        }

        bool Restore()
        {
            if (detour.created)
            {
                if (!RetainedDetourDisable(&detour)) return false;
                installed = false;
                return true;
            }
            if (!NeedsRestore()) return true;
            return Write(original, false);
        }
    };
} // namespace FeaturePatch
