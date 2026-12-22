#pragma once
#include "Encrypto.h"
#include <cstring>

namespace Encrypto::PackageFormat
{
    // Admission limits for untrusted package metadata. No allocation precedes them.
    inline constexpr size_t MaxFiles = 4096;
    inline constexpr size_t MaxFileBytes = 256ull * 1024 * 1024;
    inline constexpr size_t MaxTotalBytes = 1024ull * 1024 * 1024;

    class Cursor
    {
        const uint8_t *data_;
        size_t size_;
        size_t offset_ = 0;

    public:
        Cursor(const uint8_t *p, size_t n) : data_(p), size_(n)
        {
        }

        bool take(size_t n, const uint8_t *&p) noexcept
        {
            if (offset_ > size_ || n > size_ - offset_) return false;
            p = data_ + offset_;
            offset_ += n;
            return true;
        }

        template<class T>
        bool read(T &out) noexcept
        {
            const uint8_t *p;
            if (!take(sizeof(T), p)) return false;
            memcpy(&out, p, sizeof(T));
            return true;
        }

        size_t remaining() const noexcept
        {
            return size_ - offset_;
        }
    };

    inline std::vector<uint8_t> EntryAad(const PackedFileEntry &e,
                                         uint32_t count, uint32_t ordinal)
    {
        std::vector<uint8_t> a;
        auto u = [&](uint64_t v, unsigned n)
        {
            for (unsigned i = 0; i < n; ++i) a.push_back(uint8_t(v >> (i * 8)));
        };
        // Domain separator and exact serialized interpretation, excluding the tag.
        u(PACKAGE_MAGIC, 4);
        u(2, 4);
        u(count, 4);
        u(ordinal, 4);
        u(e.fileName.size(), 2);
        a.insert(a.end(), e.fileName.begin(), e.fileName.end());
        u(e.originalSize, 8);
        u(e.encryptedSize, 8);
        u(e.peHdrSize, 4);
        a.insert(a.end(), e.peXorKey, e.peXorKey + PE_XOR_ENC_SIZE);
        a.insert(a.end(), e.iv, e.iv + AES_IV_SIZE);
        return a;
    }
} // namespace Encrypto::PackageFormat
