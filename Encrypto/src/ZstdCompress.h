#pragma once
#include <cstdint>
#include <vector>

namespace Encrypto
{
    class ZstdCompress
    {
    public:
        static bool Compress(const uint8_t *src, size_t srcSize,
                             std::vector<uint8_t> &dst, int level = 19);

        static bool Decompress(const uint8_t *src, size_t srcSize,
                               size_t originalSize, std::vector<uint8_t> &dst);

    private:
        ZstdCompress() = delete;
    };
} // namespace Encrypto
