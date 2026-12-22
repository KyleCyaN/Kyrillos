#pragma once
#include <Windows.h>
#include <stdint.h>
#include <stddef.h>

namespace UnlockItems
{
    enum class TraceStage : uint32_t
    {
        None, Build32AfterLocalPatch, Serializer32Input, ObjectSerializer32Input,
        Received32BeforeLocalPatch, Received64BeforeLocalPatch
    };

    // present: bit0 paints, bit1 body, bit2 mask, bit3 killsign.
    // Paints are native catalog INDICES, appearance/killsign values are IDs.
    struct TraceFields
    {
        uint32_t present, paint0, paint1, bodyBase, bodyOverride, maskBase, maskOverride, killsign;
    };

    struct TraceRecord
    {
        uint32_t event, tick, stage, networkId, classIndex, authority;
        TraceFields wanted, native;
    };

    inline constexpr uint32_t TraceMagic = 0x35544C55u, TraceCapacity = 32;

    struct TraceBuffer
    {
        uint32_t magic = TraceMagic, version = 5;
        volatile LONG sequence = 0;
        uint32_t count = 0;
        TraceRecord records[TraceCapacity]{};
    };

    static_assert(sizeof(TraceFields) == 32 && sizeof(TraceRecord) == 88);
    static_assert(offsetof(TraceBuffer, records) == 16);
}
