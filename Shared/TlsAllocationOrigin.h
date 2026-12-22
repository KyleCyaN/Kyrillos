#pragma once
#include <stdint.h>

namespace TlsAllocationOrigin
{
    inline constexpr uint32_t Magic = 0x314F4C54; // TLO1, mapper entry's private reserved argument
    struct Record
    {
        uint32_t magic = Magic, version = 1;
        uint64_t heap = 0, buffer = 0, bytes = 0;
    };

    static_assert(sizeof(Record) == 32);
}
