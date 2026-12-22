#pragma once
// Lightweight primitives shared by native DLL and package tooling; no STL types.
#include <stddef.h>
#include <windows.h>
#include <bcrypt.h>
#include <limits.h>

namespace Encrypto
{
    constexpr size_t AES_KEY_SIZE = 32;
    constexpr size_t AES_IV_SIZE = 12;
    constexpr size_t AES_TAG_SIZE = 16;
    constexpr size_t PE_XOR_KEY_SIZE = 64; // raw peKey size
    constexpr size_t PE_XOR_ENC_SIZE =
            AES_IV_SIZE + PE_XOR_KEY_SIZE +
            AES_TAG_SIZE; // 92 = encrypted peKey (iv+cipher+tag)

    inline bool CheckedRandom(void *out, size_t size) noexcept
    {
        if ((!out && size) || size > ULONG_MAX) return false;
        if (BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(size),
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        {
            if (out && size)
                SecureZeroMemory(out, size);
            return false;
        }
        return true;
    }
} // namespace Encrypto
