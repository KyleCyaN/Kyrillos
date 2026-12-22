#include "Bones.h"
#include "memory.h"
#include "utils/utils.h"
#include <features/visuals/ESP.h>
#include <math.h>
#include <windows.h>

namespace
{
    // Layout bound to host SHA-256
    // EDD31292B0A6631C011342D653B0100D36EFA793D83922CCC2D72E3316E6B015.
    // IDA: 0x140FDBAC0 builds the local transform; 0x140FDB6A0 lazily
    // composes the world transform. Reading +0x58 alone can retain old positions.
    // Reconstruct only local copies; never call the host or modify dirty flags.
    static constexpr int kSkeletonNodeLimit = 384;
    static constexpr int kSkeletonDepthLimit = 32;
    static constexpr size_t kSkeletonNodeBytes = 0x164; // Includes flags at +0x160.
    static constexpr uintptr_t kSkeletonMinAddress = 0x10000;
    static constexpr uintptr_t kSkeletonMaxAddress = 0x7FFFFFFFFFFFULL;
    // Visual rejection limits in this version's humanoid world units, not
    // lifetime guarantees. Reject suspect data instead of stretching/clamping it.
    static constexpr double kSkeletonActorRadius = 4.0;
    static constexpr double kSkeletonBodySegment = 1.5;
    static constexpr double kSkeletonFingerSegment = 0.35;
    static constexpr double kSkeletonToeSegment = 0.6;
    static constexpr double kSkeletonCaptureMovement = 0.5;
    static_assert(sizeof(uintptr_t) == 8, "Skeleton node layout requires x64");
    static_assert(SKEL_JOINT_COUNT == 21 &&
                  SKELETON_MASK_WORDS * 32 >= SKELETON_JOINT_CAPACITY,
                  "Skeleton mask must cover fixed storage");

    static const char *const kSkeletonJointNames[SKEL_JOINT_COUNT] = {
        "Bip01_Head", "Bip01_Neck", "Bip01_Spine1", "Bip01_Spine",
        "Bip01_Pelvis", "Bip01_L_Clavicle", "Bip01_L_UpperArm",
        "Bip01_L_Forearm", "Bip01_L_Hand", "Bip01_R_Clavicle",
        "Bip01_R_UpperArm", "Bip01_R_Forearm", "Bip01_R_Hand",
        "Bip01_L_Thigh", "Bip01_L_Calf", "Bip01_L_Foot", "Bip01_L_Toe0",
        "Bip01_R_Thigh", "Bip01_R_Calf", "Bip01_R_Foot", "Bip01_R_Toe0"
    };

    // Persistent cache indexes topology. Pose reuse is limited to the current
    // explicit read batch; the next batch rereads joints/ancestors and their links.
    // Host identity/lifetime is not guaranteed
    // by readable pages: any mismatch discards this frame and the cached topology.
    static constexpr int kSkeletonCacheSlots = 128;
    static constexpr int kSkeletonCachedNodeLimit =
            SKELETON_JOINT_CAPACITY + kSkeletonDepthLimit;
    static constexpr ULONGLONG kSkeletonAuditIntervalMs = 2000;
    static constexpr ULONGLONG kSkeletonAuditSpacingMs = 50;

    struct SkeletonCachedNode
    {
        uintptr_t address, vtable, parentAddress;
        uintptr_t next, previous, firstChild, lastChild;
        int parentIndex, jointIndex;
        char name[SKELETON_NAME_BYTES];
    };

    struct SkeletonTopologyCache
    {
        uintptr_t actor, root;
        ULONGLONG lastUsed, lastAudit;
        int count;
        SkeletonCachedNode nodes[kSkeletonCachedNodeLimit];
        uint64_t sampleBatch;
        bool sampleSucceeded;
        SkeletonSnapshot sample;
    };

    static SkeletonTopologyCache g_SkeletonTopology[kSkeletonCacheSlots] = {};
    static SRWLOCK g_SkeletonTopologyLock = SRWLOCK_INIT;
    static ULONGLONG g_SkeletonLastAudit = 0;
    static DWORD g_SkeletonBatchThread = 0;
    static uint32_t g_SkeletonBatchDepth = 0;
    static uint64_t g_SkeletonBatch = 0; // Local freshness token, not host identity.
    static SkeletonReadMetrics g_SkeletonReadMetrics = {};
    // Readability is cached only inside the owning explicit batch. This does not
    // establish object lifetime: the original topology/pose/owner rechecks remain.
    struct SkeletonReadableRegion
    {
        uintptr_t begin, end;
    };

    static constexpr int kSkeletonReadableRegionLimit = 256;
    static SkeletonReadableRegion g_SkeletonReadableRegions[kSkeletonReadableRegionLimit];
    static int g_SkeletonReadableCount = 0, g_SkeletonReadableNext = 0;
    static int g_SkeletonReadableLast = -1;
    static bool g_SkeletonLocalCopyReady = false;

    struct SkeletonTraversalFrame
    {
        uintptr_t node, sentinel, nextChild, previousChild, lastChild;
        float world[16];
        int jointIndex, cacheIndex;
        bool worldIdentity;
    };

    static bool SkeletonAddress(uintptr_t address)
    {
        return address >= kSkeletonMinAddress && address < kSkeletonMaxAddress;
    }

    static bool SkeletonAdd(uintptr_t address, uintptr_t offset, uintptr_t *out)
    {
        if (!out || !SkeletonAddress(address) || offset > UINTPTR_MAX - address)
            return false;
        *out = address + offset;
        return SkeletonAddress(*out);
    }

#if defined(_MSC_VER) && defined(_WIN64)
    // Own-process data only. No game getter/allocator or unguarded dereference.
    // Keep this function separate so its registered unwind entry can be verified.
    __declspec(noinline) static bool SkeletonCopyLocal(uintptr_t address, void *out,
                                                       size_t length)
    {
        __try
        {
            memcpy(out, reinterpret_cast<const void *>(address), length);
            return true;
        } __except ((GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ||
                     GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ||
                     GetExceptionCode() == 0x80000001UL)
                        ? EXCEPTION_EXECUTE_HANDLER
                        : EXCEPTION_CONTINUE_SEARCH)
        {
            return false;
        }
    }

    using SkeletonLookupFn = PRUNTIME_FUNCTION (NTAPI *)(DWORD64, PDWORD64, PVOID);
    static SkeletonLookupFn g_SkeletonLookup = nullptr;

    static bool SkeletonLocalUnwindReady()
    {
        if (!g_SkeletonLookup)
        {
            const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
            if (ntdll)
                g_SkeletonLookup = reinterpret_cast<SkeletonLookupFn>(
                    GetProcAddress(ntdll, "RtlLookupFunctionEntry"));
        }
        DWORD64 imageBase = 0;
        return g_SkeletonLookup && g_SkeletonLookup(
                   reinterpret_cast<DWORD64>(&SkeletonCopyLocal), &imageBase, nullptr) &&
               imageBase != 0;
    }

    static bool SkeletonPrivateRegion(uintptr_t address, uintptr_t &end)
    {
        if (g_SkeletonReadableLast >= 0)
        {
            const auto &entry = g_SkeletonReadableRegions[g_SkeletonReadableLast];
            if (address >= entry.begin && address < entry.end)
            {
                end = entry.end;
                return true;
            }
        }
        for (int i = 0; i < g_SkeletonReadableCount; ++i)
        {
            const auto &entry = g_SkeletonReadableRegions[i];
            if (address >= entry.begin && address < entry.end)
            {
                g_SkeletonReadableLast = i;
                end = entry.end;
                return true;
            }
        }
        MEMORY_BASIC_INFORMATION info = {};
        ++g_SkeletonReadMetrics.virtualQueries;
        if (VirtualQuery(reinterpret_cast<const void *>(address), &info,
                         sizeof(info)) != sizeof(info) ||
            info.State != MEM_COMMIT || info.Type != MEM_PRIVATE ||
            (info.Protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_NOCACHE |
                             PAGE_WRITECOMBINE)) != 0)
            return false;
        const DWORD access = info.Protect & 0xFFU;
        if (access != PAGE_READONLY && access != PAGE_READWRITE &&
            access != PAGE_WRITECOPY && access != PAGE_EXECUTE_READ &&
            access != PAGE_EXECUTE_READWRITE && access != PAGE_EXECUTE_WRITECOPY)
            return false;
        const uintptr_t begin = reinterpret_cast<uintptr_t>(info.BaseAddress);
        if (!SkeletonAddress(begin) || info.RegionSize == 0 ||
            info.RegionSize > kSkeletonMaxAddress - begin)
            return false;
        end = begin + info.RegionSize;
        if (address < begin || address >= end)
            return false;
        int slot = g_SkeletonReadableCount;
        if (slot < kSkeletonReadableRegionLimit)
            ++g_SkeletonReadableCount;
        else
        {
            slot = g_SkeletonReadableNext;
            g_SkeletonReadableNext = (slot + 1) % kSkeletonReadableRegionLimit;
        }
        g_SkeletonReadableRegions[slot] = {begin, end};
        g_SkeletonReadableLast = slot;
        return true;
    }

    static bool SkeletonLocalRange(uintptr_t address, size_t length)
    {
        const uintptr_t limit = address + length; // Caller already checked overflow.
        uintptr_t cursor = address;
        while (cursor < limit)
        {
            uintptr_t regionEnd = 0;
            if (!SkeletonPrivateRegion(cursor, regionEnd) || regionEnd <= cursor)
                return false;
            cursor = regionEnd < limit ? regionEnd : limit;
        }
        return true;
    }
#endif

    static bool SkeletonRead(uintptr_t address, void *out, size_t length)
    {
        ++g_SkeletonReadMetrics.readCalls;
        if (!out || !length || !SkeletonAddress(address) ||
            length > kSkeletonMaxAddress - address)
        {
            ++g_SkeletonReadMetrics.readFailures;
            return false;
        }
#if defined(_MSC_VER) && defined(_WIN64)
        if (g_SkeletonLocalCopyReady && g_SkeletonBatchDepth != 0 &&
            g_SkeletonBatchThread == GetCurrentThreadId() &&
            SkeletonLocalRange(address, length))
        {
            if (SkeletonCopyLocal(address, out, length))
            {
                ++g_SkeletonReadMetrics.fastCopies;
                return true;
            }
            // Never retry a torn/faulting copy into a successful sample. A protection
            // race drops the sample and disables the local fast path for this batch.
            g_SkeletonLocalCopyReady = false;
            g_SkeletonReadableCount = 0;
            g_SkeletonReadableLast = -1;
            ++g_SkeletonReadMetrics.readFailures;
            return false;
        }
#endif
        // Image/mapped/guarded/unknown ranges and unsupported/standalone paths keep
        // the existing OS reader; no page protections or host data are modified.
        ++g_SkeletonReadMetrics.osReads;
        const bool ok = Memory::ReadMemoryBlock(address, out, length) == length;
        if (!ok)
            ++g_SkeletonReadMetrics.readFailures;
        return ok;
    }

    static constexpr int kSkeletonVisitedSlots = 1024;
    static_assert((kSkeletonVisitedSlots & (kSkeletonVisitedSlots - 1)) == 0 &&
                  kSkeletonVisitedSlots > kSkeletonNodeLimit,
                  "Visited table must have spare power-of-two capacity");

    static bool SkeletonVisit(uintptr_t node, uintptr_t *visited)
    {
        const uintptr_t hash = (node >> 4) ^ (node >> 14) ^ (node >> 32);
        size_t slot = (size_t) (hash & (kSkeletonVisitedSlots - 1));
        for (int probe = 0; probe < kSkeletonVisitedSlots; ++probe)
        {
            if (visited[slot] == node)
                return false;
            if (visited[slot] == 0)
            {
                visited[slot] = node;
                return true;
            }
            slot = (slot + 1) & (kSkeletonVisitedSlots - 1);
        }
        return false;
    }

    static uintptr_t SkeletonPointer(const unsigned char *data, size_t offset)
    {
        uintptr_t value = 0;
        memcpy(&value, data + offset, sizeof(value));
        return value;
    }

    static uint32_t SkeletonFlags(const unsigned char *data)
    {
        uint32_t value = 0;
        memcpy(&value, data + 0x160, sizeof(value));
        return value;
    }

    static float SkeletonFloat(const unsigned char *data, size_t offset)
    {
        float value = 0.0f;
        memcpy(&value, data + offset, sizeof(value));
        return value;
    }

    static void SkeletonIdentity(float *matrix)
    {
        memset(matrix, 0, sizeof(float) * 16);
        matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1.0f;
    }

    static bool SkeletonAffine(const float *matrix)
    {
        for (int i = 0; i < 16; ++i)
            if (!isfinite(matrix[i]))
                return false;
        return fabsf(matrix[3]) <= 0.001f && fabsf(matrix[7]) <= 0.001f &&
               fabsf(matrix[11]) <= 0.001f && fabsf(matrix[15] - 1.0f) <= 0.001f;
    }

    static bool SkeletonLocalTransform(const unsigned char *data, float *local,
                                       bool *identity)
    {
        const uint32_t flags = SkeletonFlags(data);
        *identity = (flags & 0x10000U) != 0;
        memcpy(local, data + 0x98, sizeof(float) * 16);
        if ((flags & 0xE0U) != 0)
        {
            if ((flags & 0xE0000U) == 0xE0000U)
            {
                *identity = true;
            } else
            {
                *identity = false;
                if ((flags & 0x60U) != 0)
                {
                    const float x = SkeletonFloat(data, 0xE4);
                    const float y = SkeletonFloat(data, 0xE8);
                    const float z = SkeletonFloat(data, 0xEC);
                    const float w = SkeletonFloat(data, 0xF0);
                    const float xx = (x + x) * x, yy = (y + y) * y;
                    const float zz = (z + z) * z, xy = (x + x) * y;
                    const float xz = (x + x) * z, yz = (y + y) * z;
                    const float xw = (x + x) * w, yw = (y + y) * w;
                    const float zw = (z + z) * w;
                    SkeletonIdentity(local);
                    local[0] = 1.0f - yy - zz;
                    local[1] = xy + zw;
                    local[2] = xz - yw;
                    local[4] = xy - zw;
                    local[5] = 1.0f - xx - zz;
                    local[6] = yz + xw;
                    local[8] = xz + yw;
                    local[9] = yz - xw;
                    local[10] = 1.0f - yy - xx;
                    if ((flags & 0x80000U) == 0)
                    {
                        for (int column = 0; column < 3; ++column)
                        {
                            const float scale = SkeletonFloat(data, 0xF4 + column * 4);
                            for (int row = 0; row < 3; ++row)
                                local[column * 4 + row] *= scale;
                        }
                    }
                }
                local[12] = SkeletonFloat(data, 0xD8);
                local[13] = SkeletonFloat(data, 0xDC);
                local[14] = SkeletonFloat(data, 0xE0);
            }
        }
        if (*identity)
            SkeletonIdentity(local);
        return SkeletonAffine(local);
    }

    static bool SkeletonWorldTransform(const unsigned char *data,
                                       const float *parent, bool parentIdentity,
                                       float *world, bool *worldIdentity)
    {
        float local[16];
        bool localIdentity = false;
        if (!SkeletonLocalTransform(data, local, &localIdentity))
            return false;
        *worldIdentity = localIdentity && parentIdentity;
        if (parentIdentity)
        {
            memcpy(world, local, sizeof(local));
        } else if (localIdentity)
        {
            memcpy(world, parent, sizeof(local));
        } else
        {
            // Same affine column convention as the host; translation is [12..14].
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 3; ++row)
                    world[column * 4 + row] =
                            (parent[row] * local[column * 4] +
                             parent[4 + row] * local[column * 4 + 1]) +
                            parent[8 + row] * local[column * 4 + 2] +
                            (column == 3 ? parent[12 + row] : 0.0f);
            world[3] = world[7] = world[11] = 0.0f;
            world[15] = 1.0f;
        }
        return SkeletonAffine(world);
    }

    static bool SkeletonReadJointName(const unsigned char *data, char *name,
                                      size_t nameBytes)
    {
        const uintptr_t length = SkeletonPointer(data, 0x48);
        const uintptr_t capacity = SkeletonPointer(data, 0x50);
        if (length > capacity || (capacity < 16 && length >= 16))
            return false;
        name[0] = '\0';
        if (length >= nameBytes)
            return true; // Long asset names cannot match; do not truncate.
        if (capacity < 16)
        {
            memcpy(name, data + 0x38, (size_t) length + 1);
        } else if (!SkeletonRead(SkeletonPointer(data, 0x38), name,
                                 (size_t) length + 1))
        {
            return false;
        }
        if (name[length] != '\0')
            return false;
        for (uintptr_t i = 0; i < length; ++i)
            if (name[i] == '\0')
                return false;
        return true;
    }

    // Keep only the original head hit-center path until the anatomical center
    // is verified. Never redirect all targets to this chain or fabricate an offset.
    static bool SkeletonReadPointerAt(uintptr_t base, uintptr_t offset,
                                      uintptr_t *value)
    {
        uintptr_t address = 0;
        return SkeletonAdd(base, offset, &address) &&
               SkeletonRead(address, value, sizeof(*value)) && SkeletonAddress(*value);
    }

    static bool SkeletonReadHeadHitCenter(uintptr_t actor,
                                          const SkeletonSnapshot &snapshot,
                                          SkeletonJoint *center)
    {
        if (!IsSkeletonJointValid(snapshot, SKEL_HEAD))
            return false;
        uintptr_t first = 0, second = 0, third = 0, slots = 0, slot = 0;
        uintptr_t nameNode = 0, coordinates = 0, address = 0;
        if (!SkeletonReadPointerAt(actor, 0x198, &first) ||
            !SkeletonReadPointerAt(first, 0x78, &second) ||
            !SkeletonReadPointerAt(second, 0, &third) ||
            !SkeletonReadPointerAt(third, 0x10, &slots) ||
            !SkeletonReadPointerAt(slots, 0x90, &slot) ||
            !SkeletonReadPointerAt(slot, 0x18, &nameNode) ||
            !SkeletonReadPointerAt(slot, 0x38, &coordinates))
            return false;
        unsigned char nameData[0x58];
        char name[SKELETON_NAME_BYTES];
        if (!SkeletonRead(nameNode, nameData, sizeof(nameData)) ||
            !SkeletonReadJointName(nameData, name, sizeof(name)) ||
            strcmp(name, KNOWN_BONE_NAMES[BONE_HEAD]) != 0 ||
            !SkeletonAdd(coordinates, 0x40, &address) ||
            !SkeletonRead(address, center, sizeof(*center)) ||
            !isfinite(center->x) || !isfinite(center->y) || !isfinite(center->z) ||
            fabsf(center->x) > 50000.0f || fabsf(center->y) > 50000.0f ||
            fabsf(center->z) > 50000.0f)
            return false;
        const SkeletonJoint &pivot = snapshot.joints[SKEL_HEAD];
        const double dx = (double) center->x - pivot.x;
        const double dy = (double) center->y - pivot.y;
        const double dz = (double) center->z - pivot.z;
        if (dx * dx + dy * dy + dz * dz > kSkeletonBodySegment * kSkeletonBodySegment)
            return false;
        // Recheck the complete pointer chain before publishing; this is a best-effort
        // consistency check, not a closed-source host lifetime guarantee.
        uintptr_t current = 0;
        return SkeletonReadPointerAt(actor, 0x198, &current) && current == first &&
               SkeletonReadPointerAt(first, 0x78, &current) && current == second &&
               SkeletonReadPointerAt(second, 0, &current) && current == third &&
               SkeletonReadPointerAt(third, 0x10, &current) && current == slots &&
               SkeletonReadPointerAt(slots, 0x90, &current) && current == slot &&
               SkeletonReadPointerAt(slot, 0x18, &current) && current == nameNode &&
               SkeletonReadPointerAt(slot, 0x38, &current) && current == coordinates;
    }

    static bool SkeletonNumberedName(const char *name, const char *prefix)
    {
        const size_t prefixLength = strlen(prefix);
        if (strncmp(name, prefix, prefixLength) != 0)
            return false;
        const char *suffix = name + prefixLength;
        if (*suffix == '\0')
            return false;
        for (; *suffix; ++suffix)
            if (*suffix < '0' || *suffix > '9')
                return false;
        return true;
    }

    static bool SkeletonExtraJoint(const char *name)
    {
        // Select only actual body-chain nodes, not Footsteps, weapon "-node"
        // attachments, face/IK/nub/helpers. No assumed finger/toe count or offsets.
        return SkeletonNumberedName(name, "Bip01_L_Finger") ||
               SkeletonNumberedName(name, "Bip01_R_Finger") ||
               SkeletonNumberedName(name, "Bip01_L_Toe") ||
               SkeletonNumberedName(name, "Bip01_R_Toe") ||
               SkeletonNumberedName(name, "Bip01_Spine") ||
               SkeletonNumberedName(name, "Bip01_Neck");
    }

    static void SkeletonSetValid(SkeletonSnapshot *snapshot, int index, bool valid)
    {
        const uint32_t bit = uint32_t(1) << (index % 32);
        if (valid)
            snapshot->validMask[index / 32] |= bit;
        else
            snapshot->validMask[index / 32] &= ~bit;
    }

    static bool SkeletonSelectJoint(const char *name, const float *world,
                                    int parentIndex, uint32_t *matched,
                                    SkeletonSnapshot *snapshot, int *selected)
    {
        *selected = -1;
        // Asset/attachment names cannot match any selected joint.
        if (strncmp(name, "Bip01_", 6) != 0)
            return true;
        int index = -1;
        for (int i = 0; i < SKEL_JOINT_COUNT; ++i)
            if (strcmp(name, kSkeletonJointNames[i]) == 0)
            {
                index = i;
                break;
            }
        if (index < 0)
        {
            if (!SkeletonExtraJoint(name))
                return true;
            for (int i = SKEL_JOINT_COUNT; i < snapshot->jointCount; ++i)
                if (strcmp(name, snapshot->names[i]) == 0)
                {
                    index = i;
                    break;
                }
            if (index < 0)
            {
                if (snapshot->jointCount == SKELETON_JOINT_CAPACITY)
                    return false; // Do not publish a truncated skeleton.
                index = snapshot->jointCount++;
                memcpy(snapshot->names[index], name, strlen(name) + 1);
            }
        }
        *selected = index;
        const uint32_t bit = uint32_t(1) << (index % 32);
        if ((matched[index / 32] & bit) != 0)
        {
            SkeletonSetValid(snapshot, index, false);
            snapshot->joints[index] = {};
            snapshot->parents[index] = -1;
            return true;
        }
        matched[index / 32] |= bit;
        snapshot->joints[index] = {world[12], world[13], world[14]};
        snapshot->parents[index] = parentIndex;
        SkeletonSetValid(snapshot, index, true);
        return true;
    }

    static double SkeletonDistanceSquared(const SkeletonJoint &a,
                                          const SkeletonJoint &b)
    {
        const double x = double(a.x) - b.x, y = double(a.y) - b.y;
        const double z = double(a.z) - b.z;
        return x * x + y * y + z * z;
    }

    static bool SkeletonReadActorPosition(uintptr_t actor, SkeletonJoint *position)
    {
        uintptr_t address = 0;
        if (!SkeletonAdd(actor, 0x58, &address) ||
            !SkeletonRead(address, position, sizeof(*position)))
            return false;
        return isfinite(position->x) && isfinite(position->y) &&
               isfinite(position->z) && fabsf(position->x) <= 50000.0f &&
               fabsf(position->y) <= 50000.0f && fabsf(position->z) <= 50000.0f;
    }

    static void SkeletonRejectStretchedJoints(SkeletonSnapshot *snapshot,
                                              const SkeletonJoint &actorPosition)
    {
        for (int i = 0; i < snapshot->jointCount; ++i)
        {
            if (!IsSkeletonJointValid(*snapshot, i))
                continue;
            if (SkeletonDistanceSquared(snapshot->joints[i], actorPosition) >
                kSkeletonActorRadius * kSkeletonActorRadius)
            {
                SkeletonSetValid(snapshot, i, false);
                continue;
            }
            const int parent = snapshot->parents[i];
            if (parent < 0)
                continue;
            if (parent >= snapshot->jointCount || parent == i)
            {
                SkeletonSetValid(snapshot, i, false);
                continue;
            }
            const char *name = snapshot->names[i];
            const bool finger = SkeletonNumberedName(name, "Bip01_L_Finger") ||
                                SkeletonNumberedName(name, "Bip01_R_Finger");
            const bool toe = SkeletonNumberedName(name, "Bip01_L_Toe") ||
                             SkeletonNumberedName(name, "Bip01_R_Toe");
            const double limit = finger ? kSkeletonFingerSegment : toe ? kSkeletonToeSegment : kSkeletonBodySegment;
            if (SkeletonDistanceSquared(snapshot->joints[i], snapshot->joints[parent]) >
                limit * limit)
                SkeletonSetValid(snapshot, i, false);
        }
        // Core indices are semantic, not traversal order. Propagate invalid parents
        // without reconnecting across them, including duplicate-name subtrees.
        for (int pass = 0; pass < snapshot->jointCount; ++pass)
        {
            bool changed = false;
            for (int i = 0; i < snapshot->jointCount; ++i)
            {
                const int parent = snapshot->parents[i];
                if (IsSkeletonJointValid(*snapshot, i) && parent >= 0 &&
                    !IsSkeletonJointValid(*snapshot, parent))
                {
                    SkeletonSetValid(snapshot, i, false);
                    changed = true;
                }
            }
            if (!changed)
                break;
        }
    }

    static void SkeletonCommitTopology(SkeletonTopologyCache *cache,
                                       uintptr_t root,
                                       const SkeletonCachedNode *discovery,
                                       int count)
    {
        cache->count = 0;
        cache->root = root; // Validated full-capture root, even if the index is too large.
        if (count <= 0 || count > kSkeletonNodeLimit)
            return;
        bool needed[kSkeletonNodeLimit] = {};
        int remap[kSkeletonNodeLimit];
        needed[0] = true;
        for (int i = 0; i < count; ++i)
        {
            if (discovery[i].jointIndex < 0)
                continue;
            int current = i;
            while (current >= 0 && !needed[current])
            {
                needed[current] = true;
                const int parent = discovery[current].parentIndex;
                if (parent >= current || parent < -1)
                    return;
                current = parent;
            }
        }
        int retained = 0;
        for (int i = 0; i < count; ++i)
            if (needed[i])
                ++retained;
        // Unusual deep/large skeletons keep using the full collector, untruncated.
        if (retained > kSkeletonCachedNodeLimit)
            return;
        int output = 0;
        for (int i = 0; i < count; ++i)
        {
            if (!needed[i])
                continue;
            remap[i] = output;
            SkeletonCachedNode &node = cache->nodes[output++];
            node = discovery[i];
            if (node.parentIndex >= 0)
            {
                if (node.parentIndex >= i || !needed[node.parentIndex])
                    return;
                node.parentIndex = remap[node.parentIndex];
            }
        }
        cache->root = root;
        cache->count = output; // Publish only after all parent remaps are complete.
        cache->lastAudit = GetTickCount64();
    }
} // namespace

static bool CollectPlayerSkeletonFull(uintptr_t actor,
                                      SkeletonSnapshot *outSnapshot,
                                      SkeletonTopologyCache *cache)
{
    if (!outSnapshot)
        return false;
    *outSnapshot = {};
    uintptr_t rootField = 0, root = 0;
    SkeletonJoint positionBefore = {};
    if (!SkeletonAdd(actor, 0xB8, &rootField) ||
        !SkeletonRead(rootField, &root, sizeof(root)) || !SkeletonAddress(root) ||
        !SkeletonReadActorPosition(actor, &positionBefore))
        return false;

    SkeletonSnapshot pending = {};
    pending.jointCount = SKEL_JOINT_COUNT;
    for (int i = 0; i < SKELETON_JOINT_CAPACITY; ++i)
        pending.parents[i] = -1;
    for (int i = 0; i < SKEL_JOINT_COUNT; ++i)
        memcpy(pending.names[i], kSkeletonJointNames[i],
               strlen(kSkeletonJointNames[i]) + 1);
    SkeletonTraversalFrame frames[kSkeletonDepthLimit + 1] = {};
    SkeletonCachedNode discovery[kSkeletonNodeLimit];
    uintptr_t visited[kSkeletonVisitedSlots] = {};
    uint32_t matched[SKELETON_MASK_WORDS] = {};
    int visitedCount = 0, depth = 0;
    uintptr_t node = root, externalParent = 0;
    float externalWorld[16];
    SkeletonIdentity(externalWorld);
    bool externalIdentity = true;
    uint32_t externalFlags = 0;
    unsigned char rootInputs[kSkeletonNodeBytes] = {};

    for (;;)
    {
        if (visitedCount == kSkeletonNodeLimit || !SkeletonAddress(node))
            return false;
        if (!SkeletonVisit(node, visited))
            return false;
        ++visitedCount;
        unsigned char data[kSkeletonNodeBytes];
        if (!SkeletonRead(node, data, sizeof(data)))
            return false;

        if (depth == 0)
        {
            memcpy(rootInputs, data, sizeof(data));
            externalParent = SkeletonPointer(data, 0x118);
            if (externalParent != 0)
            {
                if (externalParent == root)
                    return false;
                unsigned char parentData[kSkeletonNodeBytes];
                if (!SkeletonRead(externalParent, parentData, sizeof(parentData)))
                    return false;
                externalFlags = SkeletonFlags(parentData);
                // Cannot reconstruct an untraversed ancestor with pending updates.
                if ((externalFlags & 0x1E0U) != 0)
                    return false;
                externalIdentity = (externalFlags & 0x100000U) != 0;
                if (!externalIdentity)
                {
                    memcpy(externalWorld, parentData + 0x58, sizeof(externalWorld));
                    if (!SkeletonAffine(externalWorld))
                        return false;
                }
            }
        } else
        {
            SkeletonTraversalFrame &parent = frames[depth - 1];
            uintptr_t link = 0;
            if (!SkeletonAdd(node, 0x10, &link) ||
                SkeletonPointer(data, 0x118) != parent.node ||
                SkeletonPointer(data, 0x18) != parent.previousChild)
                return false;
            parent.previousChild = link;
            parent.nextChild = SkeletonPointer(data, 0x10);
            if (!SkeletonAddress(parent.nextChild))
                return false;
        }

        SkeletonTraversalFrame &frame = frames[depth];
        frame.node = node;
        frame.cacheIndex = visitedCount - 1;
        const float *parentWorld = depth ? frames[depth - 1].world : externalWorld;
        const bool parentIdentity = depth ? frames[depth - 1].worldIdentity : externalIdentity;
        if (!SkeletonWorldTransform(data, parentWorld, parentIdentity,
                                    frame.world, &frame.worldIdentity))
            return false;
        char name[SKELETON_NAME_BYTES];
        if (!SkeletonReadJointName(data, name, sizeof(name)) ||
            !SkeletonSelectJoint(name, frame.world,
                                 depth ? frames[depth - 1].jointIndex : -1,
                                 matched, &pending, &frame.jointIndex))
            return false;

        SkeletonCachedNode &record = discovery[frame.cacheIndex];
        record.address = node;
        record.vtable = SkeletonPointer(data, 0);
        record.parentAddress = SkeletonPointer(data, 0x118);
        record.next = SkeletonPointer(data, 0x10);
        record.previous = SkeletonPointer(data, 0x18);
        record.firstChild = SkeletonPointer(data, 0x120);
        record.lastChild = SkeletonPointer(data, 0x128);
        record.parentIndex = depth ? frames[depth - 1].cacheIndex : -1;
        record.jointIndex = frame.jointIndex;
        memset(record.name, 0, sizeof(record.name));
        memcpy(record.name, name, strlen(name) + 1);

        if (!SkeletonAdd(node, 0x120, &frame.sentinel))
            return false;
        frame.nextChild = SkeletonPointer(data, 0x120);
        frame.previousChild = frame.sentinel;
        frame.lastChild = SkeletonPointer(data, 0x128);
        if (!SkeletonAddress(frame.nextChild) || !SkeletonAddress(frame.lastChild) ||
            ((frame.nextChild == frame.sentinel) !=
             (frame.lastChild == frame.sentinel)))
            return false;
        bool complete = false;
        while (frames[depth].nextChild == frames[depth].sentinel)
        {
            if (frames[depth].previousChild != frames[depth].lastChild)
                return false;
            if (depth == 0)
            {
                complete = true;
                break;
            }
            --depth;
        }
        if (complete)
            break;
        if (depth == kSkeletonDepthLimit ||
            frames[depth].nextChild < kSkeletonMinAddress + 0x10)
            return false;
        node = frames[depth].nextChild - 0x10;
        ++depth;
    }

    uintptr_t currentRoot = 0;
    SkeletonJoint positionAfter = {};
    unsigned char rootAfter[kSkeletonNodeBytes];
    if (!SkeletonRead(rootField, &currentRoot, sizeof(currentRoot)) ||
        currentRoot != root || !SkeletonRead(root, rootAfter, sizeof(rootAfter)) ||
        SkeletonPointer(rootAfter, 0x118) != externalParent ||
        memcmp(rootInputs + 0x98, rootAfter + 0x98, 0x68) != 0 ||
        ((SkeletonFlags(rootAfter) ^ SkeletonFlags(rootInputs)) & 0xF00E0U) != 0 ||
        !SkeletonReadActorPosition(actor, &positionAfter) ||
        SkeletonDistanceSquared(positionBefore, positionAfter) >
        kSkeletonCaptureMovement * kSkeletonCaptureMovement)
        return false;
    if (externalParent != 0)
    {
        uintptr_t address = 0;
        uint32_t flagsAfter = 0;
        float worldAfter[16];
        if (!SkeletonAdd(externalParent, 0x160, &address) ||
            !SkeletonRead(address, &flagsAfter, sizeof(flagsAfter)) ||
            ((flagsAfter ^ externalFlags) & 0x1001E0U) != 0)
            return false;
        if (!externalIdentity &&
            (!SkeletonAdd(externalParent, 0x58, &address) ||
             !SkeletonRead(address, worldAfter, sizeof(worldAfter)) ||
             memcmp(externalWorld, worldAfter, sizeof(worldAfter)) != 0))
            return false;
    }
    SkeletonRejectStretchedJoints(&pending, positionAfter);
    SkeletonCommitTopology(cache, root, discovery, visitedCount);
    *outSnapshot = pending;
    return true;
}

// Per-frame path: selected joints plus their real ancestors, not attachments.
static bool CollectPlayerSkeletonIndexed(uintptr_t actor,
                                         SkeletonSnapshot *outSnapshot,
                                         const SkeletonTopologyCache *cache)
{
    if (cache->actor != actor || cache->count <= 0 ||
        cache->count > kSkeletonCachedNodeLimit)
        return false;
    uintptr_t rootField = 0, root = 0;
    SkeletonJoint positionBefore = {};
    if (!SkeletonAdd(actor, 0xB8, &rootField) ||
        !SkeletonRead(rootField, &root, sizeof(root)) || root != cache->root ||
        cache->nodes[0].address != root ||
        !SkeletonReadActorPosition(actor, &positionBefore))
        return false;

    SkeletonSnapshot pending = {};
    pending.jointCount = SKEL_JOINT_COUNT;
    for (int i = 0; i < SKELETON_JOINT_CAPACITY; ++i)
        pending.parents[i] = -1;
    for (int i = 0; i < SKEL_JOINT_COUNT; ++i)
        memcpy(pending.names[i], kSkeletonJointNames[i],
               strlen(kSkeletonJointNames[i]) + 1);
    uint32_t matched[SKELETON_MASK_WORDS] = {};
    float worlds[kSkeletonCachedNodeLimit][16];
    bool identities[kSkeletonCachedNodeLimit];
    int selected[kSkeletonCachedNodeLimit];
    unsigned char rootInputs[kSkeletonNodeBytes];
    uintptr_t externalParent = 0;
    uint32_t externalFlags = 0;
    bool externalIdentity = true;
    float externalWorld[16];
    SkeletonIdentity(externalWorld);

    for (int i = 0; i < cache->count; ++i)
    {
        const SkeletonCachedNode &entry = cache->nodes[i];
        const int parent = entry.parentIndex;
        if ((i == 0 && parent != -1) ||
            (i != 0 && (parent < 0 || parent >= i)))
            return false;
        unsigned char data[kSkeletonNodeBytes];
        if (!SkeletonRead(entry.address, data, sizeof(data)) ||
            SkeletonPointer(data, 0) != entry.vtable ||
            SkeletonPointer(data, 0x118) != entry.parentAddress ||
            SkeletonPointer(data, 0x10) != entry.next ||
            SkeletonPointer(data, 0x18) != entry.previous ||
            SkeletonPointer(data, 0x120) != entry.firstChild ||
            SkeletonPointer(data, 0x128) != entry.lastChild ||
            (parent >= 0 && entry.parentAddress != cache->nodes[parent].address))
            return false;
        // Re-read heap names as well: pointer equality alone is not identity.
        char name[SKELETON_NAME_BYTES];
        if (!SkeletonReadJointName(data, name, sizeof(name)) ||
            strcmp(name, entry.name) != 0)
            return false;

        if (i == 0)
        {
            memcpy(rootInputs, data, sizeof(data));
            externalParent = SkeletonPointer(data, 0x118);
            if (externalParent != 0)
            {
                if (externalParent == root)
                    return false;
                unsigned char parentData[kSkeletonNodeBytes];
                if (!SkeletonRead(externalParent, parentData, sizeof(parentData)))
                    return false;
                externalFlags = SkeletonFlags(parentData);
                if ((externalFlags & 0x1E0U) != 0)
                    return false;
                externalIdentity = (externalFlags & 0x100000U) != 0;
                if (!externalIdentity)
                {
                    memcpy(externalWorld, parentData + 0x58, sizeof(externalWorld));
                    if (!SkeletonAffine(externalWorld))
                        return false;
                }
            }
        }
        const float *parentWorld = parent >= 0 ? worlds[parent] : externalWorld;
        const bool parentIdentity = parent >= 0 ? identities[parent] : externalIdentity;
        if (!SkeletonWorldTransform(data, parentWorld, parentIdentity,
                                    worlds[i], &identities[i]) ||
            !SkeletonSelectJoint(name, worlds[i],
                                 parent >= 0 ? selected[parent] : -1,
                                 matched, &pending, &selected[i]) ||
            selected[i] != entry.jointIndex)
            return false;
    }

    uintptr_t currentRoot = 0;
    SkeletonJoint positionAfter = {};
    unsigned char rootAfter[kSkeletonNodeBytes];
    if (!SkeletonRead(rootField, &currentRoot, sizeof(currentRoot)) ||
        currentRoot != root || !SkeletonRead(root, rootAfter, sizeof(rootAfter)) ||
        SkeletonPointer(rootAfter, 0x118) != externalParent ||
        memcmp(rootInputs + 0x98, rootAfter + 0x98, 0x68) != 0 ||
        ((SkeletonFlags(rootAfter) ^ SkeletonFlags(rootInputs)) & 0xF00E0U) != 0 ||
        !SkeletonReadActorPosition(actor, &positionAfter) ||
        SkeletonDistanceSquared(positionBefore, positionAfter) >
        kSkeletonCaptureMovement * kSkeletonCaptureMovement)
        return false;
    if (externalParent != 0)
    {
        uintptr_t address = 0;
        uint32_t flagsAfter = 0;
        float worldAfter[16];
        if (!SkeletonAdd(externalParent, 0x160, &address) ||
            !SkeletonRead(address, &flagsAfter, sizeof(flagsAfter)) ||
            ((flagsAfter ^ externalFlags) & 0x1001E0U) != 0)
            return false;
        if (!externalIdentity &&
            (!SkeletonAdd(externalParent, 0x58, &address) ||
             !SkeletonRead(address, worldAfter, sizeof(worldAfter)) ||
             memcmp(externalWorld, worldAfter, sizeof(worldAfter)) != 0))
            return false;
    }
    SkeletonRejectStretchedJoints(&pending, positionAfter);
    *outSnapshot = pending;
    return true;
}

uint64_t BeginSkeletonReadBatch()
{
    const DWORD thread = GetCurrentThreadId();
    AcquireSRWLockExclusive(&g_SkeletonTopologyLock);
    uint64_t batch = 0;
    // Every driver entry creates a new batch, including after an existing SEH
    // boundary skipped C++ unwinding. An abandoned scope never reuses old poses.
    if (g_SkeletonBatchDepth == 0 || g_SkeletonBatchThread == thread)
    {
        if (++g_SkeletonBatch == 0)
        {
            // Avoid token reuse on wrap without touching topology or host resources.
            for (int i = 0; i < kSkeletonCacheSlots; ++i)
                g_SkeletonTopology[i].sampleBatch = 0;
            g_SkeletonBatch = 1;
        }
        g_SkeletonReadableCount = 0;
        g_SkeletonReadableNext = 0;
        g_SkeletonReadableLast = -1;
        g_SkeletonLocalCopyReady = false;
#if defined(_MSC_VER) && defined(_WIN64)
        // A manual-mapped image must have its real SEH table registered first.
        // Missing unwind support keeps the original OS reader, not a risky memcpy.
        g_SkeletonLocalCopyReady = SkeletonLocalUnwindReady();
#endif
        g_SkeletonBatchThread = thread;
        g_SkeletonBatchDepth = 1;
        batch = g_SkeletonBatch;
    }
    ReleaseSRWLockExclusive(&g_SkeletonTopologyLock);
    return batch;
}

void EndSkeletonReadBatch(uint64_t batch)
{
    if (!batch)
        return;
    const DWORD thread = GetCurrentThreadId();
    AcquireSRWLockExclusive(&g_SkeletonTopologyLock);
    if (g_SkeletonBatchThread == thread && g_SkeletonBatch == batch &&
        g_SkeletonBatchDepth != 0 && --g_SkeletonBatchDepth == 0)
        g_SkeletonBatchThread = 0;
    ReleaseSRWLockExclusive(&g_SkeletonTopologyLock);
}

void GetSkeletonReadMetrics(SkeletonReadMetrics &out)
{
    AcquireSRWLockExclusive(&g_SkeletonTopologyLock);
    out = g_SkeletonReadMetrics;
    ReleaseSRWLockExclusive(&g_SkeletonTopologyLock);
}

static bool CollectSkeletonObject(uintptr_t actor, SkeletonSnapshot *outSnapshot,
                                  bool gameplay)
{
    if (!outSnapshot)
        return false;
    *outSnapshot = {};
    if (!SkeletonAddress(actor))
        return false;

    // Fixed storage and an explicit lock: no STL, allocations or TLS guards.
    AcquireSRWLockExclusive(&g_SkeletonTopologyLock);
    const ULONGLONG now = GetTickCount64();
    SkeletonTopologyCache *cache = nullptr;
    SkeletonTopologyCache *replacement = &g_SkeletonTopology[0];
    for (int i = 0; i < kSkeletonCacheSlots; ++i)
    {
        SkeletonTopologyCache &candidate = g_SkeletonTopology[i];
        if (candidate.actor == actor)
        {
            cache = &candidate;
            break;
        }
        if (candidate.actor == 0 ||
            (replacement->actor != 0 && candidate.lastUsed < replacement->lastUsed))
            replacement = &candidate;
    }
    if (!cache)
    {
        cache = replacement;
        cache->actor = actor;
        cache->count = 0;
        cache->root = 0;
        cache->sampleBatch = 0;
    }
    cache->lastUsed = now;
    const uint64_t batch = gameplay && g_SkeletonBatchDepth != 0 &&
                           g_SkeletonBatchThread == GetCurrentThreadId()
                               ? g_SkeletonBatch
                               : 0;
    if (batch != 0 && cache->sampleBatch == batch)
    {
        ++g_SkeletonReadMetrics.batchHits;
        bool usable = cache->sampleSucceeded;
        if (usable)
        {
            uintptr_t rootField = 0, currentRoot = 0;
            if (!SkeletonAdd(actor, 0xB8, &rootField) ||
                !SkeletonRead(rootField, &currentRoot, sizeof(currentRoot)) ||
                currentRoot != cache->root)
            {
                cache->count = 0;
                cache->sampleSucceeded = false;
                usable = false; // Never reuse a pose after a failed/model-change read.
            }
        }
        if (usable)
            *outSnapshot = cache->sample;
        ReleaseSRWLockExclusive(&g_SkeletonTopologyLock);
        return usable;
    }

    // Periodic full audits catch additions below unretained attachment branches.
    // Space them across characters instead of rescanning every character/frame.
    const bool audit = cache->count > 0 &&
                       now - cache->lastAudit >= kSkeletonAuditIntervalMs &&
                       now - g_SkeletonLastAudit >= kSkeletonAuditSpacingMs;
    bool result = false;
    if (cache->count == 0 || audit)
    {
        cache->count = 0;
        g_SkeletonLastAudit = now;
        ++g_SkeletonReadMetrics.fullCaptures;
        result = CollectPlayerSkeletonFull(actor, outSnapshot, cache);
    } else
    {
        ++g_SkeletonReadMetrics.indexedCaptures;
        result = CollectPlayerSkeletonIndexed(actor, outSnapshot, cache);
        if (!result)
            cache->count = 0; // Drop this frame; rebuild on the next capture.
    }
    if (result && gameplay)
    {
        outSnapshot->hasHeadHitCenter =
                SkeletonReadHeadHitCenter(actor, *outSnapshot, &outSnapshot->headHitCenter);
    }
    if (!result)
        ++g_SkeletonReadMetrics.captureFailures;
    cache->sampleBatch = batch;
    cache->sampleSucceeded = result;
    if (batch != 0 && result)
        cache->sample = *outSnapshot;
    ReleaseSRWLockExclusive(&g_SkeletonTopologyLock);
    return result;
}

bool CollectPlayerSkeleton(uintptr_t actor, SkeletonSnapshot *outSnapshot)
{
    return CollectSkeletonObject(actor, outSnapshot, true);
}

bool CollectSceneObjectSkeleton(uintptr_t object, SkeletonSnapshot *outSnapshot)
{
    // The caller owns/locks this scene object. Always reread the animated pose;
    // do not reuse a gameplay batch or inspect a hit-body component on a proxy.
    return CollectSkeletonObject(object, outSnapshot, false);
}

int CollectPlayerBones(uintptr_t actor, BoneInfo *outBones, int maxBones)
{
    if (!outBones || maxBones <= 0)
        return 0;
    SkeletonSnapshot snapshot;
    if (!CollectPlayerSkeleton(actor, &snapshot))
        return 0;
    // Keep the old hit-slot enumeration order (including automatic-selection
    // tie ordering), while names/IDs/configuration retain their original values.
    static constexpr int order[KNOWN_BONE_COUNT] = {
        BONE_PELVIS, BONE_SPINE, BONE_HEAD, BONE_L_THIGH, BONE_L_CALF,
        BONE_R_THIGH, BONE_R_CALF, BONE_L_UPPERARM, BONE_L_FOREARM,
        BONE_R_UPPERARM, BONE_R_FOREARM
    };
    // Legacy "Spine" is the chest selection; the animation Spine pivot
    // lies at the waist, so keep the public name/ID but use the next joint up.
    static constexpr int joints[KNOWN_BONE_COUNT] = {
        SKEL_HEAD, SKEL_SPINE1, SKEL_PELVIS, SKEL_L_UPPERARM, SKEL_R_UPPERARM,
        SKEL_L_FOREARM, SKEL_R_FOREARM, SKEL_L_THIGH, SKEL_R_THIGH,
        SKEL_L_CALF, SKEL_R_CALF
    };
    int count = 0;
    for (int i = 0; i < KNOWN_BONE_COUNT && count < maxBones; ++i)
    {
        const int id = order[i], joint = joints[id];
        if (!IsSkeletonJointValid(snapshot, joint) ||
            strcmp(snapshot.names[joint], kSkeletonJointNames[joint]) != 0 ||
            (id == BONE_HEAD && !snapshot.hasHeadHitCenter))
            continue;
        const SkeletonJoint &position = id == BONE_HEAD ? snapshot.headHitCenter : snapshot.joints[joint];
        if (!isfinite(position.x) || !isfinite(position.y) || !isfinite(position.z) ||
            fabsf(position.x) > 50000.0f || fabsf(position.y) > 50000.0f ||
            fabsf(position.z) > 50000.0f)
            continue;
        BoneInfo bone = {};
        bone.x = position.x;
        bone.y = position.y;
        bone.z = position.z;
        memcpy(bone.boneName, KNOWN_BONE_NAMES[id], strlen(KNOWN_BONE_NAMES[id]) + 1);
        bone.boneId = id;
        bone.ownerPlayerAddr = actor;
        // nodeAddress/collisionObject stay zero: an animation node is not a
        // hit-body slot and must not be exposed as a dereferenceable legacy slot.
        bone.isOnScreen = WorldToScreen(bone.x, bone.y, bone.z,
                                        bone.screenX, bone.screenY);
        outBones[count++] = bone;
    }
    return count;
}
