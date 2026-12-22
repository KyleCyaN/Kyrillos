#pragma once
#include "features/visuals/ESP.h"

using BoneId = int;

struct BoneConnection
{
    const char *from;
    const char *to;
};

#define BONE_NAME(id) KNOWN_BONE_NAMES[id]

int CollectPlayerBones(uintptr_t playerCompPtr, BoneInfo *outBones,
                       int maxBones);

inline extern const char *KNOWN_BONE_NAMES[] = {
    "Bip01_Head", "Bip01_Spine", "Bip01_Pelvis",
    "Bip01_L_UpperArm", "Bip01_R_UpperArm", "Bip01_L_Forearm",
    "Bip01_R_Forearm", "Bip01_L_Thigh", "Bip01_R_Thigh",
    "Bip01_L_Calf", "Bip01_R_Calf",
};

inline extern constexpr int KNOWN_BONE_COUNT =
        (int) (sizeof(KNOWN_BONE_NAMES) / sizeof(KNOWN_BONE_NAMES[0]));

inline extern const char *BONE_KEY_NAMES[] = {
    "bone.head", "bone.spine", "bone.pelvis",
    "bone.left_upper_arm", "bone.right_upper_arm", "bone.left_forearm",
    "bone.right_forearm", "bone.left_thigh", "bone.right_thigh",
    "bone.left_calf", "bone.right_calf",
};

inline extern constexpr BoneId BONE_HEAD = 0;
inline extern constexpr BoneId BONE_SPINE = 1;
inline extern constexpr BoneId BONE_PELVIS = 2;
inline extern constexpr BoneId BONE_L_UPPERARM = 3;
inline extern constexpr BoneId BONE_R_UPPERARM = 4;
inline extern constexpr BoneId BONE_L_FOREARM = 5;
inline extern constexpr BoneId BONE_R_FOREARM = 6;
inline extern constexpr BoneId BONE_L_THIGH = 7;
inline extern constexpr BoneId BONE_R_THIGH = 8;
inline extern constexpr BoneId BONE_L_CALF = 9;
inline extern constexpr BoneId BONE_R_CALF = 10;

inline extern constexpr BoneConnection boneConnections[] = {
    {"Bip01_Head", "Bip01_Spine"},
    {"Bip01_Spine", "Bip01_Pelvis"},
    {"Bip01_Spine", "Bip01_L_UpperArm"},
    {"Bip01_L_UpperArm", "Bip01_L_Forearm"},
    {"Bip01_Spine", "Bip01_R_UpperArm"},
    {"Bip01_R_UpperArm", "Bip01_R_Forearm"},
    {"Bip01_Pelvis", "Bip01_L_Thigh"},
    {"Bip01_L_Thigh", "Bip01_L_Calf"},
    {"Bip01_Pelvis", "Bip01_R_Thigh"},
    {"Bip01_R_Thigh", "Bip01_R_Calf"}
};
// Animation joints used by drawing and the legacy target-name adapter.
// The 11 public target IDs/configuration keys above retain their ordering.
// Additional joints are selected from actual scene-node names.
enum SkeletonJointIndex
{
    SKEL_HEAD, SKEL_NECK, SKEL_SPINE1, SKEL_SPINE, SKEL_PELVIS,
    SKEL_L_CLAVICLE, SKEL_L_UPPERARM, SKEL_L_FOREARM, SKEL_L_HAND,
    SKEL_R_CLAVICLE, SKEL_R_UPPERARM, SKEL_R_FOREARM, SKEL_R_HAND,
    SKEL_L_THIGH, SKEL_L_CALF, SKEL_L_FOOT, SKEL_L_TOE,
    SKEL_R_THIGH, SKEL_R_CALF, SKEL_R_FOOT, SKEL_R_TOE,
    SKEL_JOINT_COUNT
};

static constexpr int SKELETON_JOINT_CAPACITY = 128;
static constexpr int SKELETON_NAME_BYTES = 32;
static constexpr int SKELETON_MASK_WORDS = (SKELETON_JOINT_CAPACITY + 31) / 32;

struct SkeletonJoint
{
    float x, y, z;
};

struct SkeletonSnapshot
{
    SkeletonJoint joints[SKELETON_JOINT_CAPACITY];
    char names[SKELETON_JOINT_CAPACITY][SKELETON_NAME_BYTES];
    int parents[SKELETON_JOINT_CAPACITY]; // Direct selected parent, -1 otherwise.
    uint32_t validMask[SKELETON_MASK_WORDS];
    int jointCount;
    // Compatibility anchor, not an animation joint or a guessed head offset.
    // Bip01_Head's pivot is not proven to be the visible head center.
    SkeletonJoint headHitCenter;
    bool hasHeadHitCenter;
};

inline bool IsSkeletonJointValid(const SkeletonSnapshot &snapshot, int index)
{
    return index >= 0 && index < snapshot.jointCount &&
           index < SKELETON_JOINT_CAPACITY &&
           (snapshot.validMask[index / 32] & (uint32_t(1) << (index % 32))) != 0;
}

// false/empty on structural failure or model/position change during capture.
// Missing, duplicate or implausible joints are invalid. Topology is indexed;
// poses are reread for each batch and never reused across batches.
bool CollectPlayerSkeleton(uintptr_t actor, SkeletonSnapshot *outSnapshot);

// Render-only objects: same validated tree reader, fresh pose, no hit-body data.
// Caller must hold the native object's ownership lock during the entire capture.
bool CollectSceneObjectSkeleton(uintptr_t object, SkeletonSnapshot *outSnapshot);

struct SkeletonReadMetrics
{
    uint64_t readCalls, fastCopies, osReads, virtualQueries, readFailures;
    uint64_t fullCaptures, indexedCaptures, batchHits, captureFailures;
};

// Local counters only. No target reads, retained poses or per-read timers.
void GetSkeletonReadMetrics(SkeletonReadMetrics &out);

// One feature-driver invocation shares a capture among its consumers. Other
// threads/standalone callers do fresh captures; there is no cross-frame pose.
uint64_t BeginSkeletonReadBatch();

void EndSkeletonReadBatch(uint64_t batch);

class SkeletonReadBatchScope
{
    uint64_t batch;

public:
    SkeletonReadBatchScope() : batch(BeginSkeletonReadBatch())
    {
    }

    ~SkeletonReadBatchScope()
    {
        EndSkeletonReadBatch(batch);
    }

    SkeletonReadBatchScope(const SkeletonReadBatchScope &) = delete;

    SkeletonReadBatchScope &operator=(const SkeletonReadBatchScope &) = delete;
};
