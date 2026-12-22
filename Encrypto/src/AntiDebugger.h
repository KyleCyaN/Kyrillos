#pragma once

namespace Encrypto
{
    namespace AntiDebugger
    {
        enum class DetectionState { Detected, NotDetected, Unavailable };

        struct Observation
        {
            DetectionState state;
            unsigned long error;
        };

        Observation ObserveAttachedDebugger();

        // Pure admission semantics. Unavailable stays an explicit observation, not a hit.
        inline bool AllowsOwnOperation(Observation o)
        {
            return o.state != DetectionState::Detected;
        }

        void LogObservation(const char *operation, Observation observed);

        bool RunAll();

        bool CheckDebuggerPresent();

        bool CheckRemoteDebugger();

        bool CheckDebugPort();

        bool CheckDebugFlags();

        bool CheckHardwareBreakpoints();

        bool CheckTiming();

        bool CheckInt3Scan();

        bool CheckPebNtGlobalFlag();

        bool CheckPebBeingDebugged();

        void HideThreadFromDebugger();

        bool CheckHypervisor();

        bool TrapCloseHandle();

        void ProtectHandle();

        bool CheckKernelDebugger();
    } // namespace AntiDebugger
} // namespace Encrypto
