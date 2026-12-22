#pragma once
#include <Windows.h>

struct SkeletonSnapshot;

namespace ThirdPerson
{
    extern bool isEnabled;

    enum class VisualSkeletonStatus { Inactive, Pending, Ready };

    // Copies the last completed pass. ADS/native-FP passes return Inactive so ESP
    // uses the native projection. Pending forbids stale TP/FP fallback during a switch.
    // No raw proxy pointers escape; headHitCenter remains gameplay-only.
    VisualSkeletonStatus CopyVisualSkeleton(UINT_PTR actor,
                                            SkeletonSnapshot *outSkeleton,
                                            float *outMatrix);

    // Root scene node of the third-person proxy while it is attached to the scene
    // for the current main-view pass (between BeginRepresentation and
    // EndRepresentation); 0 otherwise. Display-only identity, never dereferenced here.
    UINT_PTR AttachedProxyRoot();

    bool TryInstall();

    bool TryUninstall();

    void Install();

    void Uninstall();
} // namespace ThirdPerson
