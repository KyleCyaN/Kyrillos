#include "ManualMapAllocator.h"
#include <stdint.h>
#include <string.h>
#include <stdarg.h>

static ManualMapAllocator *g_Instance = nullptr;

namespace
{
    INIT_ONCE g_InitOnce = INIT_ONCE_STATIC_INIT;
    SRWLOCK g_LifecycleLock = SRWLOCK_INIT;

    enum class AllocatorState { Uninitialized, Live, Closing, Reclaiming, Stopped };

    AllocatorState g_State = AllocatorState::Uninitialized;
    size_t g_ActiveOperations = 0;
    size_t g_LiveAllocations = 0;

    struct InitializationContext
    {
        ManualMapAllocator *allocator;
        bool initialized;
    };
} // namespace

ManualMapAllocator &ManualMapAllocator::Instance()
{
    if (auto *instance = static_cast<ManualMapAllocator *>(
        InterlockedCompareExchangePointer(
            reinterpret_cast<void *volatile *>(&g_Instance), nullptr,
            nullptr)))
        return *instance;

    void *mem = VirtualAlloc(nullptr, sizeof(ManualMapAllocator),
                             MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mem)
    {
        __debugbreak();
        TerminateProcess(GetCurrentProcess(), 1);
    }

    ZeroMemory(mem, sizeof(ManualMapAllocator));

    ManualMapAllocator initial = {};
    memcpy(mem, &initial, sizeof(initial));
    auto *inst = (ManualMapAllocator *) mem;
    if (auto *existing = static_cast<ManualMapAllocator *>(
        InterlockedCompareExchangePointer(
            reinterpret_cast<void *volatile *>(&g_Instance), inst, nullptr)))
    {
        VirtualFree(mem, 0, MEM_RELEASE);
        return *existing;
    }
    return *inst;
}

#ifdef NDEBUG
#define MMA_LOG(...) ((void)0)
#else
static LONG g_MMALogSerial = 0;

static int MMA_FormatV(char *dst, int cap, const char *fmt, va_list &ap)
{
    const char *start = dst;
    const char *end = dst + cap - 2;

    auto put = [&](const char c)
    {
        if (dst < end)
            *dst++ = c;
    };

    auto putHex64 = [&](uint64_t v)
    {
        static constexpr char kH[] = "0123456789ABCDEF";
        char t[20];
        int i = 19;
        t[19] = 0;
        if (!v)
            t[--i] = '0';
        else
            for (; v; v >>= 4)
                t[--i] = kH[v & 0xF];
        while (t[i])
            put(t[i++]);
    };

    auto putDec64 = [&](int64_t v)
    {
        if (v == 0)
        {
            put('0');
            return;
        }
        if (v < 0)
        {
            put('-');
            v = -v;
        }
        char t[24];
        int i = 23;
        t[23] = 0;
        while (v > 0 && i > 0)
        {
            t[--i] = static_cast<char>((v % 10) + '0');
            v /= 10;
        }
        while (t[i])
            put(t[i++]);
    };

    while (*fmt && dst < end)
    {
        if (*fmt != '%')
        {
            put(*fmt++);
            continue;
        }
        ++fmt;
        if (*fmt == '%')
        {
            put('%');
            ++fmt;
            continue;
        }
        if (*fmt == 's')
        {
            ++fmt;
            const char *s = va_arg(ap, const char *);
            if (!s)
                s = "(null)";
            while (*s)
                put(*s++);
            continue;
        }
        if (*fmt == 'p')
        {
            ++fmt;
            void *p = va_arg(ap, void *);
            if (!p)
            {
                put('0');
                continue;
            }
            putHex64(reinterpret_cast<uint64_t>(p));
            continue;
        }

        bool is64 = false;
        if (*fmt == 'l')
        {
            ++fmt;
            if (*fmt == 'l')
            {
                ++fmt;
                is64 = true;
            }
        } else if (*fmt == 'z')
        {
            ++fmt;
            is64 = true;
        }

        if (*fmt == 'd')
        {
            ++fmt;
            const int64_t v = is64
                                  ? (int64_t) va_arg(ap, int64_t)
                                  : static_cast<int64_t>(va_arg(ap, int32_t));
            putDec64(v);
            continue;
        }

        if (*fmt == 'u')
        {
            ++fmt;
            const uint64_t v = is64
                                   ? va_arg(ap, uint64_t)
                                   : static_cast<uint64_t>(va_arg(ap, uint32_t));
            putDec64(static_cast<int64_t>(v));
            continue;
        }

        if (*fmt == 'X')
        {
            ++fmt;
            const uint64_t v = is64
                                   ? va_arg(ap, uint64_t)
                                   : static_cast<uint64_t>(va_arg(ap, uint32_t));
            putHex64(v);
            continue;
        }

        if (is64)
            va_arg(ap, uint64_t);
        else
            va_arg(ap, uint32_t);
        put('?');
        ++fmt;
    }

    return static_cast<int>(dst - start);
}

static void MMA_LOG_FUNC(const char *fmt, ...)
{
    const LONG serial = InterlockedIncrement(&g_MMALogSerial);

    char buf[1024];
    SYSTEMTIME st;
    GetLocalTime(&st);

    int n = ::wsprintfA(buf, "[%02d:%02d:%02d.%03d] #%-4d ", st.wHour, st.wMinute,
                        st.wSecond, st.wMilliseconds, serial);

    va_list ap;
    va_start(ap, fmt);
    n += MMA_FormatV(buf + n, 1024 - n - 4, fmt, ap);
    va_end(ap);

    buf[n++] = '\n';
    buf[n] = '\0';

    OutputDebugStringA(buf);
}

#define MMA_LOG(fmt, ...) MMA_LOG_FUNC(fmt, __VA_ARGS__)
#endif

static constexpr uint64_t kBigSentinel = UINT64_MAX;
static constexpr size_t kPageSize = 0x10000;
static constexpr size_t kLockThresholdUs = 100;

namespace
{
    // The header size must preserve the alignment promised by ordinary new.
    struct alignas(__STDCPP_DEFAULT_NEW_ALIGNMENT__) AllocationHeader
    {
        uint64_t tag;
        size_t requestedSize;
    };

    using FreeListLink = void *;

    static_assert(sizeof(AllocationHeader) % alignof(AllocationHeader) == 0);
    static_assert(kPageSize % alignof(AllocationHeader) == 0);
    static_assert([]
    {
        for (const size_t slabSize: ManualMapAllocator::kSlabSizes)
            if (slabSize % alignof(AllocationHeader) != 0)
                return false;
        return true;
    }());
} // namespace

BOOL CALLBACK ManualMapAllocator::initializeAllocator(PINIT_ONCE,
                                                      PVOID parameter,
                                                      PVOID *)
{
    auto &context = *static_cast<InitializationContext *>(parameter);
    auto &allocator = *context.allocator;
    AcquireSRWLockExclusive(&g_LifecycleLock);
    if (g_State == AllocatorState::Stopped)
    {
        ReleaseSRWLockExclusive(&g_LifecycleLock);
        return TRUE;
    }

    QueryPerformanceFrequency(&allocator.m_perfFreq);
    ZeroMemory(allocator.m_pools, sizeof(allocator.m_pools));
    ZeroMemory(&allocator.m_stats, sizeof(allocator.m_stats));

    for (size_t i = 0; i < kNumPools; ++i)
    {
        InitializeCriticalSection(&allocator.m_pools[i].cs);
        allocator.m_pools[i].slabSize = kSlabSizes[i];
    }

    allocator.m_initialized = true;
    g_State = AllocatorState::Live;
    context.initialized = true;
    ReleaseSRWLockExclusive(&g_LifecycleLock);
    return TRUE;
}

bool ManualMapAllocator::initOnce()
{
    InitializationContext context{this, false};
    if (!InitOnceExecuteOnce(&g_InitOnce, initializeAllocator, &context, nullptr))
        return false;
    // Logging after the once callback prevents recursive allocation deadlock.
    if (context.initialized)
    {
        MMA_LOG("MMA Init: ENTER");
        MMA_LOG("MMA Init: OK - %zu pools (16B..4096B)", kNumPools);
    }
    return true;
}

bool ManualMapAllocator::beginOperation(const bool allocation) noexcept
{
    AcquireSRWLockExclusive(&g_LifecycleLock);
    const bool admitted =
            (g_State == AllocatorState::Live ||
             (!allocation && g_State == AllocatorState::Closing)) &&
            g_ActiveOperations != SIZE_MAX &&
            (!allocation || g_ActiveOperations < SIZE_MAX - g_LiveAllocations);
    if (admitted)
        ++g_ActiveOperations;
    ReleaseSRWLockExclusive(&g_LifecycleLock);
    return admitted;
}

void ManualMapAllocator::endOperation() noexcept
{
    AcquireSRWLockExclusive(&g_LifecycleLock);
    --g_ActiveOperations;
    const bool reclaim = g_State == AllocatorState::Closing &&
                         g_ActiveOperations == 0 && g_LiveAllocations == 0;
    if (reclaim)
        g_State = AllocatorState::Reclaiming;
    ReleaseSRWLockExclusive(&g_LifecycleLock);
    if (reclaim)
        finishShutdown();
}

void ManualMapAllocator::recordAllocation(const size_t size,
                                          const bool big) noexcept
{
    AcquireSRWLockExclusive(&g_LifecycleLock);
    ++g_LiveAllocations;
    ++m_stats.allocCount;
    if (big)
        ++m_stats.bigAllocCount;
    m_stats.totalAllocBytes += size;
    const size_t currentUsed = m_stats.totalAllocBytes - m_stats.totalFreeBytes;
    if (currentUsed > m_stats.peakBytes)
        m_stats.peakBytes = currentUsed;
    ReleaseSRWLockExclusive(&g_LifecycleLock);
}

void ManualMapAllocator::recordDeallocation(const size_t size,
                                            const bool big) noexcept
{
    AcquireSRWLockExclusive(&g_LifecycleLock);
    --g_LiveAllocations;
    ++m_stats.freeCount;
    if (big)
        ++m_stats.bigFreeCount;
    m_stats.totalFreeBytes += size;
    ReleaseSRWLockExclusive(&g_LifecycleLock);
}

ManualMapAllocator::Stats ManualMapAllocator::statsSnapshot() const noexcept
{
    AcquireSRWLockShared(&g_LifecycleLock);
    const Stats snapshot = m_stats;
    ReleaseSRWLockShared(&g_LifecycleLock);
    return snapshot;
}

bool ManualMapAllocator::isShutdownComplete() const noexcept
{
    AcquireSRWLockShared(&g_LifecycleLock);
    const bool stopped = g_State == AllocatorState::Stopped;
    ReleaseSRWLockShared(&g_LifecycleLock);
    return stopped;
}

int ManualMapAllocator::poolIndexForSize(const size_t size) noexcept
{
    if (size > kSlabSizes[kNumPools - 1])
        return -1;
    int lo = 0, hi = static_cast<int>(kNumPools) - 1;
    while (lo < hi)
    {
        if (const int mid = (lo + hi) / 2; kSlabSizes[mid] < size)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static void LockWithTiming(CRITICAL_SECTION &cs,
                           ManualMapAllocator::SlabPool &pool,
                           const LARGE_INTEGER &freq)
{
    if (TryEnterCriticalSection(&cs))
    {
        pool.lockAcquireCount++;
        return;
    }

    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    EnterCriticalSection(&cs);
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);

    const LONGLONG elapsed = t1.QuadPart - t0.QuadPart;
    const LONGLONG waitUs = (elapsed * 1000000LL) / freq.QuadPart;

    pool.lockAcquireCount++;
    pool.lockWaitUs += static_cast<size_t>(waitUs);

    if (waitUs > static_cast<LONGLONG>(kLockThresholdUs))
    {
        pool.lockContentionCount++;
        // Lock contention log kept (rare, diagnostic)
        MMA_LOG(
            "MMA Lock: CONTENTION pool[%d]=%zuB wait=%llu us  totalContentions=%zu",
            static_cast<int>(&pool - &ManualMapAllocator::Instance().m_pools[0]),
            pool.slabSize, static_cast<unsigned long long>(waitUs),
            pool.lockContentionCount);
    }
}

static void *slabRawAlloc(ManualMapAllocator::SlabPool &pool, int poolIdx,
                          ManualMapAllocator &alloc)
{
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);

    LockWithTiming(pool.cs, pool, freq);
    pool.allocCount++;

    if (pool.freeList)
    {
        void *ptr = pool.freeList;
        pool.freeList = *static_cast<void **>(ptr);
        pool.freeListLen--;
        pool.slabHits++;
        LeaveCriticalSection(&pool.cs);
        return ptr;
    }

    pool.pageNewCount++;
    void *page = VirtualAlloc(nullptr, kPageSize, MEM_COMMIT | MEM_RESERVE,
                              PAGE_READWRITE);
    if (!page)
    {
        LeaveCriticalSection(&pool.cs);
        return nullptr;
    }

    const size_t slabSize = pool.slabSize;
    const size_t slabsPer = kPageSize / slabSize;
    auto *base = static_cast<uint8_t *>(page);

    for (size_t i = 1; i < slabsPer; ++i)
    {
        void *slab = base + i * slabSize;
        memcpy(slab, &pool.freeList, sizeof(pool.freeList));
        pool.freeList = slab;
    }
    pool.freeListLen += slabsPer - 1;

    if (pool.pageCount >= pool.pageCapacity)
    {
        const size_t newCap = pool.pageCapacity == 0 ? 4 : pool.pageCapacity * 2;
        const auto newList = static_cast<void **>(
            VirtualAlloc(nullptr, newCap * sizeof(void *), MEM_COMMIT | MEM_RESERVE,
                         PAGE_READWRITE));
        if (!newList)
        {
            pool.pageCapacity = 0;
            pool.pageCount = 0;
            LeaveCriticalSection(&pool.cs);
            return page;
        }
        if (pool.pageList)
        {
            for (size_t i = 0; i < pool.pageCount; ++i)
                newList[i] = pool.pageList[i];
            VirtualFree(pool.pageList, 0, MEM_RELEASE);
        }
        pool.pageList = newList;
        pool.pageCapacity = newCap;
    }

    pool.pageList[pool.pageCount++] = page;
    LeaveCriticalSection(&pool.cs);
    return page;
}

static void slabRawFree(ManualMapAllocator::SlabPool &pool, void *ptr,
                        int poolIdx, ManualMapAllocator &alloc)
{
    if (!ptr)
        return;

    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);

    LockWithTiming(pool.cs, pool, freq);
    pool.freeCount++;

    memcpy(ptr, &pool.freeList, sizeof(pool.freeList));
    pool.freeList = ptr;
    pool.freeListLen++;

    LeaveCriticalSection(&pool.cs);
}

void *ManualMapAllocator::allocate(size_t size)
{
    if (size == 0)
        size = 1;
    if (!initOnce() || !beginOperation(true))
        return nullptr;

    if (size > SIZE_MAX - sizeof(AllocationHeader))
    {
        endOperation();
        return nullptr;
    }
    const size_t total = sizeof(AllocationHeader) + size;
    const int idx = poolIndexForSize(total);

    if (idx >= 0)
    {
        void *raw = slabRawAlloc(m_pools[idx], idx, *this);
        if (!raw)
        {
            endOperation();
            return nullptr;
        }
        const AllocationHeader header = {(uint64_t) idx, size};
        memcpy(raw, &header, sizeof(header));

        recordAllocation(size, false);

        endOperation();
        return static_cast<uint8_t *>(raw) + sizeof(AllocationHeader);
    }

    void *raw =
            VirtualAlloc(nullptr, total, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!raw)
    {
        endOperation();
        return nullptr;
    }
    const AllocationHeader header = {kBigSentinel, size};
    memcpy(raw, &header, sizeof(header));

    recordAllocation(size, true);

    endOperation();
    return static_cast<uint8_t *>(raw) + sizeof(AllocationHeader);
}

void *ManualMapAllocator::allocateZeroed(size_t size)
{
    void *ptr = allocate(size);
    if (ptr)
    {
        __try
        {
            volatile const auto p = static_cast<volatile char *>(ptr);
            for (size_t i = 0; i < size; ++i)
                p[i] = 0;
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            MMA_LOG("MMA Zeroed: SEH exception zeroing 0x%p", ptr);
        }
    }
    return ptr;
}

void ManualMapAllocator::deallocate(void *ptr) noexcept
{
    if (!ptr || !beginOperation(false))
        return;

    size_t requestedSize = 0;
    bool slab = false;
    __try
    {
        uint8_t *raw = static_cast<uint8_t *>(ptr) - sizeof(AllocationHeader);
        auto *header = reinterpret_cast<AllocationHeader *>(raw);
        const uint64_t tag = header->tag;
        requestedSize = header->requestedSize;
        header->~AllocationHeader();

        if (tag < kNumPools)
        {
            const int idx = static_cast<int>(tag);

            recordDeallocation(requestedSize, false);
            slabRawFree(m_pools[idx], raw, idx, *this);
            slab = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        MMA_LOG("MMA Free: WARNING SEH - allocation header unreadable ptr=0x%p", ptr);
        endOperation();
        return;
    }

    if (!slab)
    {
        recordDeallocation(requestedSize, true);
        __try
        {
            void *base = static_cast<uint8_t *>(ptr) - sizeof(AllocationHeader);
            VirtualFree(base, 0, MEM_RELEASE);
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            MMA_LOG("MMA Free: big SEH exception ptr=0x%p", ptr);
        }
    }
    endOperation();
}

void ManualMapAllocator::shutdown() noexcept
{
    AcquireSRWLockExclusive(&g_LifecycleLock);
    if (g_State == AllocatorState::Uninitialized)
    {
        g_State = AllocatorState::Stopped;
        ReleaseSRWLockExclusive(&g_LifecycleLock);
        return;
    }
    if (g_State == AllocatorState::Live)
        g_State = AllocatorState::Closing;
    const bool reclaim = g_State == AllocatorState::Closing &&
                         g_ActiveOperations == 0 && g_LiveAllocations == 0;
    if (reclaim)
        g_State = AllocatorState::Reclaiming;
    const bool deferred = g_State == AllocatorState::Closing;
    const size_t active = g_ActiveOperations;
    const size_t live = g_LiveAllocations;
    ReleaseSRWLockExclusive(&g_LifecycleLock);
    if (reclaim)
        finishShutdown();
    else if (deferred)
        MMA_LOG("MMA Shutdown: DEFERRED operations=%zu allocations=%zu", active, live);
}

void ManualMapAllocator::finishShutdown() noexcept
{
    MMA_LOG("==== MMA Shutdown: allocs=%zu frees=%zu peak=%zuKB big=%zu/%zu ====",
            m_stats.allocCount, m_stats.freeCount, m_stats.peakBytes / 1024,
            m_stats.bigAllocCount, m_stats.bigFreeCount);

    size_t totalPages = 0;
    size_t totalContent = 0;
    size_t totalWaitUs = 0;

    for (size_t i = 0; i < kNumPools; ++i)
    {
        SlabPool &pool = m_pools[i];
        const size_t waste = pool.freeListLen * pool.slabSize;

        MMA_LOG("MMA Shutdown: pool[%d]=%zuB pages=%zu free=%zu waste=%zuKB "
                "hits=%zu acq=%zu cont=%zu wait=%llu us",
                static_cast<int>(i), pool.slabSize, pool.pageCount,
                pool.freeListLen, waste / 1024, pool.slabHits,
                pool.lockAcquireCount, pool.lockContentionCount,
                static_cast<unsigned long long>(pool.lockWaitUs));

        EnterCriticalSection(&pool.cs);
        for (size_t j = 0; j < pool.pageCount; ++j)
            VirtualFree(pool.pageList[j], 0, MEM_RELEASE);
        if (pool.pageList)
            VirtualFree(pool.pageList, 0, MEM_RELEASE);

        totalPages += pool.pageCount;
        totalContent += pool.lockContentionCount;
        totalWaitUs += pool.lockWaitUs;

        LeaveCriticalSection(&pool.cs);
        DeleteCriticalSection(&pool.cs);
    }

    const size_t leak = (m_stats.totalAllocBytes > m_stats.totalFreeBytes)
                            ? (m_stats.totalAllocBytes - m_stats.totalFreeBytes)
                            : 0;
    MMA_LOG("MMA Shutdown: SUMMARY pages=%zu contentions=%zu lockWait=%llu us "
            "leak=%zuKB",
            totalPages, totalContent,
            static_cast<unsigned long long>(totalWaitUs), leak / 1024);

    AcquireSRWLockExclusive(&g_LifecycleLock);
    m_initialized = false;
    g_State = AllocatorState::Stopped;
    ReleaseSRWLockExclusive(&g_LifecycleLock);
}

// Required-allocation bridge: ordinary callers never receive an invalid object.
// Raw allocate()/allocateZeroed() continue to return NULL on failure.
// No C++ exception library is used. This is a noncontinuable Win32 OOM exception.
static __declspec(noreturn) void MmaAllocationFailure(void)
{
    RaiseException(0xC0000017UL /* STATUS_NO_MEMORY */, EXCEPTION_NONCONTINUABLE, 0, NULL);
    RaiseFailFastException(NULL, NULL, 0);
    __assume(0);
}

void *operator new(size_t size)
{
    void *ptr = ManualMapAllocator::Instance().allocate(size);
    if (!ptr)
        MmaAllocationFailure();
    return ptr;
}

void *operator new[](size_t size)
{
    void *ptr = ManualMapAllocator::Instance().allocate(size);
    if (!ptr)
        MmaAllocationFailure();
    return ptr;
}

void operator delete(void *ptr) noexcept
{
    ManualMapAllocator::Instance().deallocate(ptr);
}

void operator delete[](void *ptr) noexcept
{
    ManualMapAllocator::Instance().deallocate(ptr);
}

void operator delete(void *ptr, size_t) noexcept
{
    ManualMapAllocator::Instance().deallocate(ptr);
}

void operator delete[](void *ptr, size_t) noexcept
{
    ManualMapAllocator::Instance().deallocate(ptr);
}
