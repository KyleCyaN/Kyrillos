#pragma once
#include <stddef.h>
#include <stdint.h>

namespace Encrypto::PEUtils
{
    uint32_t ObfuscatePEHeader(uint8_t *peData, size_t peSize, uint8_t *outKey);

    bool DeobfuscatePEHeader(uint8_t *peData, size_t peSize, const uint8_t *xorKey,
                             uint32_t hdrSize);

    struct EraseResult
    {
        bool present = false;
        bool erased = false;
        bool protectionRestored = true;
        uint32_t error = 0;
    };

    struct PeScrambleResult
    {
        bool validated = false;
        uint32_t error = 0;
        EraseResult headers, exports, relocations;
    };

    // Internal loaded-image operation; mappedSize is the caller's owned extent.
    // Only the header and declared export/relocation directory spans are affected.
    PeScrambleResult ScrambleOwnPEHeader(uint8_t *moduleBase, size_t mappedSize);
} // namespace Encrypto::PEUtils
