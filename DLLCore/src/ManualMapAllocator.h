#pragma once
#include <Windows.h>

// =============================================================================
//  ManualMapAllocator — 完全绕过 CRT 堆管理器的轻量级内存池
//
//  线程安全: CRITICAL_SECTION (kernel32, 零 CRT 依赖)
//  日志系统: MMA_LOG 宏 (NDEBUG 控制, Debug 写 Kyrillos_MemPool.log)
// =============================================================================

class ManualMapAllocator
{
public:
    static ManualMapAllocator &Instance();

    void *allocate(size_t size);

    void *allocateZeroed(size_t size);

    void deallocate(void *ptr) noexcept;

    // Closes allocation admission; reclamation waits for operations and owners.
    void shutdown() noexcept;

    // ── slab 池 ──
    static constexpr size_t kNumPools = 9;
    static constexpr size_t kSlabSizes[] = {
        16, 32, 64, 128, 256,
        512, 1024, 2048, 4096
    };
    static constexpr size_t kLargeThreshold = 4096;

    struct SlabPool
    {
        CRITICAL_SECTION cs;
        size_t slabSize;
        void *freeList;
        size_t freeListLen; // 实时追踪 freeList 深度
        void **pageList;
        size_t pageCount;
        size_t pageCapacity;
        // ── 锁竞争统计 ──
        size_t lockAcquireCount;
        size_t lockContentionCount; // 等待超过 100us 的次数
        size_t lockWaitUs; // 累计等待微秒数
        size_t allocCount;
        size_t freeCount;
        size_t slabHits; // freeList 命中次数
        size_t pageNewCount; // 新页分配次数
    };

    SlabPool m_pools[kNumPools];

    // ── 全局统计 ──
    struct Stats
    {
        size_t allocCount;
        size_t freeCount;
        size_t totalAllocBytes;
        size_t totalFreeBytes;
        size_t peakBytes;
        size_t bigAllocCount;
        size_t bigFreeCount;
    } m_stats;

    // Direct m_stats access requires quiescence; use this for concurrent readers.
    Stats statsSnapshot() const noexcept;

    bool isShutdownComplete() const noexcept;

private:
    ManualMapAllocator() = default;

    bool m_initialized;
    LARGE_INTEGER m_perfFreq; // QueryPerformanceFrequency 缓存

    bool initOnce();

    static BOOL CALLBACK initializeAllocator(PINIT_ONCE, PVOID, PVOID *);

    bool beginOperation(bool allocation) noexcept;

    void endOperation() noexcept;

    void recordAllocation(size_t size, bool big) noexcept;

    void recordDeallocation(size_t size, bool big) noexcept;

    void finishShutdown() noexcept;

    static int poolIndexForSize(size_t size) noexcept;

    ManualMapAllocator(const ManualMapAllocator &) = delete;

    ManualMapAllocator &operator=(const ManualMapAllocator &) = delete;
};

// ── 全局操作符重载 ──
void *operator new(size_t size);

void *operator new[](size_t size);

void operator delete(void *ptr) noexcept;

void operator delete[](void *ptr) noexcept;

void operator delete(void *ptr, size_t) noexcept;

void operator delete[](void *ptr, size_t) noexcept;
