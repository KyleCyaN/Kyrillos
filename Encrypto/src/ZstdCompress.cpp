#include "ZstdCompress.h"
#include <zstd.h>

namespace Encrypto
{
    bool ZstdCompress::Compress(const uint8_t *src, size_t srcSize,
                                std::vector<uint8_t> &dst, int level)
    {
        size_t bound = ZSTD_compressBound(srcSize);
        dst.resize(bound);

        size_t actual = ZSTD_compress(dst.data(), dst.size(), src, srcSize, level);
        if (ZSTD_isError(actual))
            return false;

        dst.resize(actual);
        return true;
    }

    bool ZstdCompress::Decompress(const uint8_t *src, size_t srcSize,
                                  size_t originalSize, std::vector<uint8_t> &dst)
    {
        dst.resize(originalSize);

        size_t actual = ZSTD_decompress(dst.data(), dst.size(), src, srcSize);
        if (ZSTD_isError(actual))
            return false;

        dst.resize(actual);
        return true;
    }
} // namespace Encrypto
