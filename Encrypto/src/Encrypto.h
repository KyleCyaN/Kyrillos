#pragma once

#include "CryptoPrimitives.h"
#include <string>
#include <vector>

namespace Encrypto
{
    constexpr uint32_t IDR_PACKAGE = 100;

    // ── Obfuscated constants (not constexpr to avoid immediate literals) ──
    namespace detail
    {
        inline constexpr uint32_t OBF_PACKAGE_MAGIC()
        {
            return 0x504E5953 ^ 0x9E3C7A1D;
        }

        inline constexpr uint32_t OBF_PACKAGE_VERSION()
        {
            return 2 ^ 0x5A;
        }
    } // namespace detail
#define PACKAGE_MAGIC (detail::OBF_PACKAGE_MAGIC() ^ 0x9E3C7A1D)
#define PACKAGE_VERSION (detail::OBF_PACKAGE_VERSION() ^ 0x5A)

    struct PackedFileEntry
    {
        std::string fileName;
        uint64_t originalSize = 0;
        uint64_t encryptedSize = 0;
        uint32_t peHdrSize = 0;
        uint8_t iv[AES_IV_SIZE]{};
        uint8_t tag[AES_TAG_SIZE]{};
        uint8_t
        peXorKey[PE_XOR_ENC_SIZE]{}; // encrypted peKey (AES-GCM: iv+cipher+tag)
    };

    struct PackageHeader
    {
        uint32_t magic = PACKAGE_MAGIC;
        uint32_t version = PACKAGE_VERSION;
        uint32_t numFiles = 0;
        uint8_t keyCheck[AES_KEY_SIZE]{};
        std::vector<PackedFileEntry> entries;
    };

    void SecureZero(void *buf, size_t len);
} // namespace Encrypto
