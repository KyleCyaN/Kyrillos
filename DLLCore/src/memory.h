#pragma once
#include <stdint.h>
#include <windows.h>

namespace Memory
{
    enum class WritePhase { NotWritten, Partial, Written };

    struct WriteResult
    {
        WritePhase phase = WritePhase::NotWritten;
        SIZE_T bytes = 0;
        DWORD writeError = 0, protectionError = 0, cacheError = 0;

        bool succeeded() const
        {
            return phase == WritePhase::Written && !writeError && !protectionError && !cacheError;
        }
    };

    bool WriteBytes(uintptr_t address, const void *data, SIZE_T size, WriteResult *detail = nullptr);

    bool WriteByte(uintptr_t address, uint8_t value);

    bool WriteShort(uintptr_t address, uint16_t value);

    bool WriteInt(uintptr_t address, uint32_t value);

    bool WriteLong(uintptr_t address, uint64_t value);

    bool WriteFloat(uintptr_t address, float value);

    bool WriteDouble(uintptr_t address, double value);

    bool SafeReadPtr(uintptr_t address, uintptr_t &out);

    bool SafeReadByte(uintptr_t address, uint8_t &out);

    bool SafeReadInt(uintptr_t address, uint32_t &out);

    bool SafeReadFloat(uintptr_t address, float &out);

    bool SafeReadString(uintptr_t address, char *buf, size_t size);

    SIZE_T ReadMemoryBlock(uintptr_t address, void *buffer, SIZE_T size);

    uintptr_t GetModuleBase(const char *moduleName);

    uintptr_t ResolveAddress(const char *expr);

    uintptr_t ResolvePointerChain(uintptr_t base, const uintptr_t *offsets,
                                  int offsetCount);

    uintptr_t FindPattern(const char *module, const BYTE *pattern,
                          const char *mask);

    // Returns zero on zero matches or more than one match.
    uintptr_t FindUniquePattern(const char *module, const BYTE *pattern,
                                const char *mask);

    void *AllocateNear(uintptr_t target);

    void FreeNear(void *shellcode);

    void CleanupAllocations();

    // Address pre-resolution cache — used by the loading screen
    // to show real progress instead of a cosmetic timer.
    void InitAddressCache();

    bool ResolveNextBatch(int batchSize); // returns false when all done
    float GetResolveProgress(); // 0.0f – 1.0f
    int GetAddressCacheTotal(); // total entries to resolve
} // namespace Memory
namespace Memory
{
    inline bool TryRel32(uintptr_t next, uintptr_t target, int32_t &out) noexcept
    {
        if (target >= next)
        {
            const auto d = target - next;
            if (d > INT32_MAX)return false;
            out = static_cast<int32_t>(d);
        } else
        {
            const auto d = next - target;
            if (d > uint64_t(INT32_MAX) + 1)return false;
            out = d == uint64_t(INT32_MAX) + 1 ? INT32_MIN : -static_cast<int32_t>(d);
        }
        return true;
    }
}
