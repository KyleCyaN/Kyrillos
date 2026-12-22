#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Encrypto
{
    namespace Bootstrap
    {
        bool Init();

        std::vector<uint8_t> GetEmbeddedDll(const std::string &fileName);

        uint32_t GetTextCrcBaseline(); // pre-computed .text CRC32 from Packer
    } // namespace Bootstrap
} // namespace Encrypto
