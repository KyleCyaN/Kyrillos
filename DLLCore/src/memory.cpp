#include "memory.h"
#include <psapi.h>
#include <stdlib.h>
#include <errno.h>
#include <windows.h>

#include "ManualMapAllocator.h"
#include "features.h"
#include "utils/DllLogger.h"

#pragma comment(lib, "psapi.lib")

namespace Memory
{
    static bool IsValidAddr(const uintptr_t address)
    {
        return address >= 0x10000 && address < 0x7FFFFFFFFFFF;
    }

    template<typename T>
    static bool ReadProcessMemoryValue(uintptr_t address, T &value)
    {
        if (!IsValidAddr(address))
            return false;
        SIZE_T bytesRead = 0;
        return ReadProcessMemory(GetCurrentProcess(),
                                 reinterpret_cast<LPCVOID>(address), &value,
                                 sizeof(T), &bytesRead) &&
               (bytesRead == sizeof(T));
    }

    bool WriteBytes(uintptr_t address, const void *data, SIZE_T size, WriteResult *detail)
    {
        WriteResult r{};
        struct ProtectionSpan
        {
            void *address;
            SIZE_T size;
            DWORD old;
        };
        ProtectionSpan spans[16]{};
        size_t count = 0, protectedCount = 0;
        SIZE_T covered = 0;
        if (!IsValidAddr(address) || !data || !size || size > UINTPTR_MAX - address)
            r.writeError = ERROR_INVALID_ADDRESS;
        while (!r.writeError && covered < size)
        {
            if (count == 16)
            {
                r.writeError = ERROR_INSUFFICIENT_BUFFER;
                break;
            }
            const uintptr_t cursor = address + covered;
            MEMORY_BASIC_INFORMATION mbi{};
            if (VirtualQuery(reinterpret_cast<void *>(cursor), &mbi, sizeof(mbi)) != sizeof(mbi))
            {
                r.writeError = GetLastError();
                if (!r.writeError)r.writeError = ERROR_INVALID_ADDRESS;
                break;
            }
            const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            if (mbi.State != MEM_COMMIT || cursor < base || cursor - base >= mbi.RegionSize)
            {
                r.writeError = ERROR_INVALID_ADDRESS;
                break;
            }
            const SIZE_T available = mbi.RegionSize - (cursor - base);
            const SIZE_T part = size - covered < available ? size - covered : available;
            spans[count++] = {reinterpret_cast<void *>(cursor), part, 0};
            covered += part;
        }
        if (!r.writeError)
        {
            for (; protectedCount < count; ++protectedCount)
            {
                auto &span = spans[protectedCount];
                if (!VirtualProtect(span.address, span.size, PAGE_EXECUTE_READWRITE, &span.old))
                {
                    r.writeError = GetLastError();
                    if (!r.writeError)r.writeError = ERROR_ACCESS_DENIED;
                    break;
                }
            }
            if (!r.writeError)
            {
                const BOOL wrote = WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(address), data,
                                                      size, &r.bytes);
                r.phase = r.bytes == size
                              ? WritePhase::Written
                              : r.bytes
                                    ? WritePhase::Partial
                                    : WritePhase::NotWritten;
                r.writeError = wrote && r.bytes == size ? ERROR_SUCCESS : wrote ? ERROR_PARTIAL_COPY : GetLastError();
                if (!wrote && !r.writeError)r.writeError = ERROR_WRITE_FAULT;
            }
        }
        while (protectedCount)
        {
            auto &span = spans[--protectedCount];
            DWORD ignored = 0;
            if (!VirtualProtect(span.address, span.size, span.old, &ignored))
            {
                const DWORD error = GetLastError();
                if (!r.protectionError)r.protectionError = error ? error : ERROR_ACCESS_DENIED;
            }
        }
        // Each region restores its own protection; a spanning write must not copy
        // the first page's protection over another region.
        if (r.bytes && !FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(address), size))
        {
            r.cacheError = GetLastError();
            if (!r.cacheError)r.cacheError = ERROR_INVALID_FUNCTION;
        }
        if (detail)*detail = r;
        if (!r.succeeded())
        {
            const DWORD error = r.writeError ? r.writeError : r.protectionError ? r.protectionError : r.cacheError;
            static volatile LONG lastLog = 0;
            const LONG now = static_cast<LONG>(GetTickCount());
            const LONG previous = InterlockedCompareExchange(&lastLog, 0, 0);
            if (static_cast<DWORD>(now) - static_cast<DWORD>(previous) >= 1000 && InterlockedCompareExchange(
                    &lastLog, now, previous) == previous)
            {
                DllLogger::LogAddr("MEM:WRITE", "write failed at=", address, "");
                DllLogger::LogAddr("MEM:WRITE", "bytes applied=", r.bytes, "");
                DllLogger::LogAddr("MEM:WRITE", "write error=", r.writeError, "");
                DllLogger::LogAddr("MEM:WRITE", "protection restore error=", r.protectionError, "");
                DllLogger::LogAddr("MEM:WRITE", "cache error=", r.cacheError, "");
            }
            SetLastError(error);
            return false;
        }
        return true;
    }

    template<class T>
    static bool WriteValue(uintptr_t address, T value)
    {
        return WriteBytes(address, &value, sizeof(value));
    }

    bool WriteByte(uintptr_t a, uint8_t v)
    {
        return WriteValue(a, v);
    }

    bool WriteShort(uintptr_t a, uint16_t v)
    {
        return WriteValue(a, v);
    }

    bool WriteInt(uintptr_t a, uint32_t v)
    {
        return WriteValue(a, v);
    }

    bool WriteLong(uintptr_t a, uint64_t v)
    {
        return WriteValue(a, v);
    }

    bool WriteFloat(uintptr_t a, float v)
    {
        return WriteValue(a, v);
    }

    bool WriteDouble(uintptr_t a, double v)
    {
        return WriteValue(a, v);
    }

    static bool AddAddress(uintptr_t a, uintptr_t b, uintptr_t &out)
    {
        if (b > UINTPTR_MAX - a) return false;
        out = a + b;
        return true;
    }

    static bool ParseOffset(const char *s, uintptr_t &out)
    {
        if (!s || !*s || *s == '-') return false;
        errno = 0;
        char *end = nullptr;
        const auto n = strtoull(s, &end, 16);
        while (end && (*end == ' ' || *end == '\t')) ++end;
        if (errno == ERANGE || end == s || !end || *end || n > UINTPTR_MAX) return false;
        out = static_cast<uintptr_t>(n);
        return true;
    }

    bool SafeReadPtr(const uintptr_t address, uintptr_t &out)
    {
        return ReadProcessMemoryValue(address, out);
    }

    bool SafeReadByte(const uintptr_t address, uint8_t &out)
    {
        return ReadProcessMemoryValue(address, out);
    }

    bool SafeReadInt(const uintptr_t address, uint32_t &out)
    {
        return ReadProcessMemoryValue(address, out);
    }

    bool SafeReadFloat(const uintptr_t address, float &out)
    {
        return ReadProcessMemoryValue(address, out);
    }

    bool SafeReadString(const uintptr_t address, char *buf, const size_t size)
    {
        if (!IsValidAddr(address) || !buf || size == 0)
            return false;
        SIZE_T bytesRead = 0;
        return ReadProcessMemory(GetCurrentProcess(),
                                 reinterpret_cast<LPCVOID>(address), buf, size - 1,
                                 &bytesRead);
    }

    SIZE_T ReadMemoryBlock(const uintptr_t address, void *buffer,
                           const SIZE_T size)
    {
        if (!IsValidAddr(address) || !buffer || size == 0)
            return 0;
        SIZE_T bytesRead = 0;
        ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address),
                          buffer, size, &bytesRead);
        return bytesRead;
    }

    uintptr_t GetModuleBase(const char *moduleName)
    {
        HMODULE hMod = GetModuleHandleA(moduleName);
        return reinterpret_cast<uintptr_t>(hMod);
    }

    uintptr_t ResolveAddress(const char *expr)
    {
        if (!expr)
            return 0;

        // input too long for internal buffer
        if (strlen(expr) >= 256)
            return 0;

        const char *plusPos = strchr(expr, '+');
        if (!plusPos)
        {
            uintptr_t value = 0;
            return ParseOffset(expr, value) ? value : 0;
        }

        // Extract module name
        const size_t moduleLen = static_cast<size_t>(plusPos - expr);
        char module[256]{};
        memcpy(module, expr, moduleLen);
        const uintptr_t base = GetModuleBase(module);
        if (base == 0)
            return 0;

        char buf[256];
        strncpy_s(buf, sizeof(buf), plusPos + 1, _TRUNCATE);
        char *arrow;
        while ((arrow = strstr(buf, "->")) != nullptr)
        {
            arrow[0] = '+';
            arrow[1] = '+';
        }

        uintptr_t offsets[32];
        int offsetCount = 0;
        char *context = nullptr;
        char *token = strtok_s(buf, "+", &context);
        while (token && offsetCount < 32)
        {
            while (*token == ' ' || *token == '\t')
                token++;
            char *endPtr = token + strlen(token);
            while (endPtr > token && (*(endPtr - 1) == ' ' || *(endPtr - 1) == '\t'))
            {
                endPtr--;
                *(endPtr) = '\0';
            }
            if (*token)
            {
                if (!ParseOffset(token, offsets[offsetCount])) return 0;
                ++offsetCount;
            }
            token = strtok_s(nullptr, "+", &context);
        }

        if (token) return 0;
        if (offsetCount == 0)
            return base;

        uintptr_t addr = 0;
        if (!AddAddress(base, offsets[0], addr)) return 0;
        for (int i = 1; i < offsetCount; ++i)
        {
            if (addr == 0)
                break;
            uintptr_t next = 0;
            if (!SafeReadPtr(addr, next))
                return 0;
            addr = next;
            if (addr == 0)
                break;
            if (!AddAddress(addr, offsets[i], addr)) return 0;
        }
        return addr;
    }

    uintptr_t ResolvePointerChain(const uintptr_t base, const uintptr_t *offsets,
                                  const int offsetCount)
    {
        if (offsetCount < 0 || (offsetCount && !offsets)) return 0;
        if (offsetCount == 0)
            return base;
        uintptr_t addr = 0;
        if (!AddAddress(base, offsets[0], addr)) return 0;
        for (int i = 1; i < offsetCount; ++i)
        {
            if (addr == 0)
                return 0;
            uintptr_t tmp = 0;
            if (!SafeReadPtr(addr, tmp))
                return 0;
            addr = tmp;
            if (addr == 0)
                return 0;
            if (!AddAddress(addr, offsets[i], addr)) return 0;
        }
        return addr;
    }

    static uintptr_t FindPatternImpl(const char *module, const BYTE *pattern,
                                     const char *mask, bool requireUnique)
    {
        HMODULE hMod = GetModuleHandleA(module);
        if (!hMod)
            return 0;
        MODULEINFO modInfo;
        if (!GetModuleInformation(GetCurrentProcess(), hMod, &modInfo,
                                  sizeof(modInfo)))
            return 0;
        const auto start = reinterpret_cast<uintptr_t>(hMod);
        const uintptr_t end = start + modInfo.SizeOfImage;
        const size_t patLen = strlen(mask);
        if (patLen == 0 || patLen > modInfo.SizeOfImage)
            return 0;

        // Scan page-by-page using ReadProcessMemory to safely skip
        // guard pages / non-readable regions without triggering AV.
        constexpr SIZE_T kPageSize = 0x1000;
        const auto pageBuf = static_cast<BYTE *>(
            ManualMapAllocator::Instance().allocate(kPageSize + patLen - 1));

        if (!pageBuf) return 0;
        uintptr_t uniqueMatch = 0;
        for (uintptr_t page = start; page < end; page += kPageSize)
        {
            if (page > end - patLen)
                break;

            SIZE_T toRead = kPageSize + patLen - 1;
            if (page + toRead > end)
                toRead = end - page;

            SIZE_T bytesRead = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(page),
                                   pageBuf, toRead, &bytesRead) ||
                bytesRead < patLen)
            {
                continue;
            }

            const SIZE_T scanEnd = bytesRead - patLen;
            uintptr_t foundAddr = 0;
            for (SIZE_T i = 0; i <= scanEnd; i++)
            {
                bool found = true;
                for (size_t j = 0; j < patLen; j++)
                {
                    if (mask[j] == '*' && pageBuf[i + j] != pattern[j])
                    {
                        found = false;
                        break;
                    }
                }
                if (found)
                {
                    const uintptr_t candidate = page + i;
                    if (!requireUnique)
                    {
                        foundAddr = candidate;
                        break;
                    }
                    if (uniqueMatch && uniqueMatch != candidate)
                    {
                        ManualMapAllocator::Instance().deallocate(pageBuf);
                        return 0; // Ambiguous signature: never silently patch the first hit.
                    }
                    uniqueMatch = candidate;
                }
            }
            if (foundAddr)
            {
                ManualMapAllocator::Instance().deallocate(pageBuf);
                return foundAddr;
            }
        }
        ManualMapAllocator::Instance().deallocate(pageBuf);
        return uniqueMatch;
    }

    uintptr_t FindPattern(const char *module, const BYTE *pattern, const char *mask)
    {
        return FindPatternImpl(module, pattern, mask, false);
    }

    uintptr_t FindUniquePattern(const char *module, const BYTE *pattern, const char *mask)
    {
        return FindPatternImpl(module, pattern, mask, true);
    }

    // --- VEH for guard pages ---
    // When a guard page in our reserved region is touched, the OS raises
    // EXCEPTION_GUARD_PAGE and removes the guard.  If the game's own handler
    // sees this it may crash or corrupt state.  Our VEH runs first, silently
    // downgrades the page to plain RW, and lets execution continue.
    // The guard still serves its one-shot alarm purpose without side effects.

    struct GuardRegion
    {
        void *base;
        size_t size;
        GuardRegion *next;
    };

    static void *volatile s_GuardPublication = nullptr;
    static SRWLOCK s_GuardWriter = SRWLOCK_INIT;
    static volatile LONG s_GuardReaders = 0;

    struct RetiredGuardList
    {
        GuardRegion *head;
        RetiredGuardList *next;
    };

    static RetiredGuardList *s_RetiredGuards = nullptr;

    static void DeleteGuardMetadata(GuardRegion *head)
    {
        while (head)
        {
            auto *next = head->next;
            HeapFree(GetProcessHeap(), 0, head);
            head = next;
        }
    }

    static void CollectGuardMetadata()
    {
        if (InterlockedCompareExchange(&s_GuardReaders, 0, 0) != 0)return;
        while (s_RetiredGuards)
        {
            auto *p = s_RetiredGuards;
            s_RetiredGuards = p->next;
            DeleteGuardMetadata(p->head);
            HeapFree(GetProcessHeap(), 0, p);
        }
    }

    static GuardRegion *LoadGuardList()
    {
        return static_cast<GuardRegion *>(InterlockedCompareExchangePointer(&s_GuardPublication, nullptr, nullptr));
    }

    static PVOID s_VehHandle = nullptr;

    static LONG CALLBACK GuardVehHandler(PEXCEPTION_POINTERS ep)
    {
        if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_GUARD_PAGE)
            return EXCEPTION_CONTINUE_SEARCH;

        InterlockedIncrement(&s_GuardReaders);
        __try
        {
            const auto addr =
                    reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);

            // Linear scan -- typically <10 entries
            for (GuardRegion *r = LoadGuardList(); r; r = r->next)
            {
                const auto base = reinterpret_cast<uintptr_t>(r->base);
                if (addr >= base && addr - base < r->size)
                {
                    // Downgrade to plain RW so the retry succeeds
                    DWORD old = 0;
                    if (!VirtualProtect(reinterpret_cast<void *>(base), r->size, PAGE_READWRITE, &old))
                        return
                                EXCEPTION_CONTINUE_SEARCH;
                    return EXCEPTION_CONTINUE_EXECUTION;
                }
            }
            return EXCEPTION_CONTINUE_SEARCH;
        } __finally
        {
            InterlockedDecrement(&s_GuardReaders);
        }
    }

    static void RegisterGuardRegion(void *base, size_t size)
    {
        AcquireSRWLockExclusive(&s_GuardWriter);
        for (auto *r = LoadGuardList(); r; r = r->next)
            if (r->base == base && r->size == size)
            {
                ReleaseSRWLockExclusive(&s_GuardWriter);
                return;
            }
        if (!s_VehHandle)s_VehHandle = AddVectoredExceptionHandler(1, GuardVehHandler);
        CollectGuardMetadata();
        auto *r = static_cast<GuardRegion *>(HeapAlloc(GetProcessHeap(), 0, sizeof(GuardRegion)));
        if (r)
        {
            *r = {base, size, LoadGuardList()};
            InterlockedExchangePointer(&s_GuardPublication, r);
        }
        ReleaseSRWLockExclusive(&s_GuardWriter);
    }

    void CleanupAllocations()
    {
        AcquireSRWLockExclusive(&s_GuardWriter);
        if (s_VehHandle)
        {
            if (!RemoveVectoredExceptionHandler(s_VehHandle))
            {
                ReleaseSRWLockExclusive(&s_GuardWriter);
                return;
            }
            s_VehHandle = nullptr;
        }
        auto *retired = static_cast<RetiredGuardList *>(HeapAlloc(GetProcessHeap(), 0, sizeof(RetiredGuardList)));
        if (retired)
        {
            *retired = {LoadGuardList(), s_RetiredGuards};
            s_RetiredGuards = retired;
            InterlockedExchangePointer(&s_GuardPublication, nullptr);
            CollectGuardMetadata();
        }
        // This releases only heap metadata after all its readers; backing regions stay retained.
        ReleaseSRWLockExclusive(&s_GuardWriter);
    }

    static bool UnregisterGuardRegion(const void *base)
    {
        AcquireSRWLockExclusive(&s_GuardWriter);
        auto *retired = static_cast<RetiredGuardList *>(HeapAlloc(GetProcessHeap(), 0, sizeof(RetiredGuardList)));
        if (!retired)
        {
            ReleaseSRWLockExclusive(&s_GuardWriter);
            return false;
        }
        GuardRegion *head = nullptr;
        for (auto *r = LoadGuardList(); r; r = r->next)
        {
            if (r->base == base)continue;
            auto *copy = static_cast<GuardRegion *>(HeapAlloc(GetProcessHeap(), 0, sizeof(GuardRegion)));
            if (!copy)
            {
                while (head)
                {
                    auto *next = head->next;
                    HeapFree(GetProcessHeap(), 0, head);
                    head = next;
                }
                HeapFree(GetProcessHeap(), 0, retired);
                ReleaseSRWLockExclusive(&s_GuardWriter);
                return false;
            }
            *copy = {r->base, r->size, head};
            head = copy;
        }
        *retired = {LoadGuardList(), s_RetiredGuards};
        s_RetiredGuards = retired;
        InterlockedExchangePointer(&s_GuardPublication, head);
        CollectGuardMetadata();

        ReleaseSRWLockExclusive(&s_GuardWriter);
        return true;
    }

    void *AllocateNear(const uintptr_t target)
    {
        SYSTEM_INFO si{};
        GetSystemInfo(&si);
        const uintptr_t granularity = si.dwAllocationGranularity;
        const uintptr_t maximum = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
        constexpr uintptr_t reserveBytes = 0x3000;
        if (!target || target > maximum || maximum - target < 5 ||
            si.dwPageSize != 0x1000 || !granularity || (granularity & (granularity - 1)))
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return nullptr;
        }
        const uintptr_t center = target & ~(granularity - 1);
        DWORD lastError = ERROR_NOT_ENOUGH_MEMORY;

        const uint64_t radius = static_cast<uint64_t>(INT32_MAX) + granularity;
        for (uint64_t distance = 0; distance <= radius; distance += granularity)
        {
            for (unsigned direction = 0; direction < (distance ? 2u : 1u); ++direction)
            {
                uintptr_t candidate = 0;
                if (!direction)
                {
                    if (distance > maximum - center) continue;
                    candidate = center + static_cast<uintptr_t>(distance);
                } else
                {
                    if (distance > center) continue;
                    candidate = center - static_cast<uintptr_t>(distance);
                }
                if (candidate < reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress) ||
                    candidate > maximum || reserveBytes > maximum - candidate)
                    continue;
                const uintptr_t executable = candidate + 0x1000;
                const uintptr_t next = target + 5;
                if (executable >= next
                        ? executable - next > INT32_MAX
                        : next - executable > static_cast<uintptr_t>(INT32_MAX) + 1)
                    continue;
                MEMORY_BASIC_INFORMATION mbi{};
                if (VirtualQuery(reinterpret_cast<void *>(candidate), &mbi, sizeof(mbi)) != sizeof(mbi)) continue;
                const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
                if (mbi.State != MEM_FREE || candidate < base || candidate - base > mbi.RegionSize ||
                    reserveBytes > mbi.RegionSize - (candidate - base))
                    continue;
                void *reserved = VirtualAlloc(reinterpret_cast<void *>(candidate), reserveBytes,
                                              MEM_RESERVE, PAGE_NOACCESS);
                if (!reserved)
                {
                    lastError = GetLastError();
                    continue;
                }
                // A release must use the returned reservation base. Alignment ensures
                // the executable page and both guard pages belong to this reservation.
                if (reserved != reinterpret_cast<void *>(candidate))
                {
                    VirtualFree(reserved, 0, MEM_RELEASE);
                    lastError = ERROR_INVALID_ADDRESS;
                    continue;
                }
                void *g1 = VirtualAlloc(reserved, 0x1000, MEM_COMMIT, PAGE_GUARD | PAGE_READWRITE);
                void *exec = VirtualAlloc(reinterpret_cast<void *>(executable), 0x1000,
                                          MEM_COMMIT, PAGE_EXECUTE_READWRITE);
                void *g2 = VirtualAlloc(reinterpret_cast<void *>(candidate + 0x2000), 0x1000,
                                        MEM_COMMIT, PAGE_GUARD | PAGE_READWRITE);
                if (!g1 || !exec || !g2)
                {
                    lastError = GetLastError();
                    VirtualFree(reserved, 0, MEM_RELEASE);
                    continue;
                }
                RegisterGuardRegion(reserved, reserveBytes);
                return exec;
            }
        }
        SetLastError(lastError);
        return nullptr;
    }

    void FreeNear(void *shellcode)
    {
        if (!shellcode) return;
        const uintptr_t executable = reinterpret_cast<uintptr_t>(shellcode);
        MEMORY_BASIC_INFORMATION mbi{};
        if (executable < 0x1000 ||
            VirtualQuery(shellcode, &mbi, sizeof(mbi)) != sizeof(mbi) ||
            mbi.Type != MEM_PRIVATE || !mbi.AllocationBase ||
            reinterpret_cast<uintptr_t>(mbi.AllocationBase) != executable - 0x1000)
        {
            SetLastError(ERROR_INVALID_ADDRESS);
            return;
        }
        // Only callers that own an unpublished/no-longer-used region may release it.
        // Entry restoration by itself does not provide that execution guarantee.
        void *const reservation = mbi.AllocationBase;
        if (!UnregisterGuardRegion(reservation))
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return;
        }
        if (!VirtualFree(reservation, 0, MEM_RELEASE))
        {
            const DWORD error = GetLastError();
            RegisterGuardRegion(reservation, 0x3000);
            SetLastError(error);
        }
    }

    struct AddressCacheEntry
    {
        const char *expression;
        uintptr_t resolved;
    };

    static AddressCacheEntry *s_CacheEntries = nullptr;
    static int s_CacheTotal = 0;
    static int s_CacheCursor = 0;
    static int s_CacheResolved = 0;

    void InitAddressCache()
    {
        static constexpr AddressCacheEntry kEntries[] = {
            {MOUSE_RIGHT_BUTTON_STATUS_EXPR, 0},
            {HEALTH_EXPR, 0},
            {LOCAL_PLAYER_POSITION_EXPR, 0},
            {VIEW_MATRIX_EXPR, 0},
            {FPS_YAW_EXPR, 0},
            {FPS_PITCH_EXPR, 0},
            {TEAM_FRIEND_EXPR, 0},
            {ENEMY_LIST_EXPR, 0},
            {PRIMARY_CURRENT_AMMO_1_EXPR, 0},
            {PRIMARY_CURRENT_AMMO_2_EXPR, 0},
            {PRIMARY_TOTAL_AMMO_1_EXPR, 0},
            {PRIMARY_TOTAL_AMMO_2_EXPR, 0},
            {SECONDARY_CURRENT_AMMO_1_EXPR, 0},
            {SECONDARY_CURRENT_AMMO_2_EXPR, 0},
            {SECONDARY_TOTAL_AMMO_1_EXPR, 0},
            {SECONDARY_TOTAL_AMMO_2_EXPR, 0},
            {KEY_INSERT, 0},
            {KEY_SPACE, 0},
            {FLASH_BANG_1_EXPR, 0},
            {FLASH_BANG_2_EXPR, 0},
        };

        constexpr int n = sizeof(kEntries) / sizeof(kEntries[0]);
        s_CacheEntries = static_cast<AddressCacheEntry *>(
            ManualMapAllocator::Instance().allocateZeroed(n *
                                                          sizeof(AddressCacheEntry)));
        if (!s_CacheEntries)
            return;
        memcpy(s_CacheEntries, kEntries, n * sizeof(AddressCacheEntry));
        s_CacheTotal = n;
        s_CacheCursor = 0;
        s_CacheResolved = 0;
    }

    bool ResolveNextBatch(const int batchSize)
    {
        if (!s_CacheEntries || s_CacheTotal == 0)
            return false;
        if (s_CacheCursor >= s_CacheTotal)
            return false;
        int left = batchSize;
        while (left > 0 && s_CacheCursor < s_CacheTotal)
        {
            AddressCacheEntry &e = s_CacheEntries[s_CacheCursor];
            const uintptr_t addr = ResolveAddress(e.expression);
            e.resolved = addr;
            if (addr != 0)
                s_CacheResolved++;
            s_CacheCursor++;
            left--;
        }
        return s_CacheCursor < s_CacheTotal;
    }

    float GetResolveProgress()
    {
        if (s_CacheTotal == 0)
            return 1.0f;
        return static_cast<float>(s_CacheCursor) / static_cast<float>(s_CacheTotal);
    }

    int GetAddressCacheTotal()
    {
        return s_CacheTotal;
    }
} // namespace Memory
