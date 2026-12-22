#pragma once

// Internal overlay only. Raw sampling/Insert stay live; gameplay consumption is gated.
namespace MenuInputGate
{
    bool Initialize(); // Init thread, before publishing Present.
    bool Ready();

    // AutoTrigger is a separate synthetic source; never publish it as physical input.
    void SetAutoFireHeld(bool held, bool physicalHeld = false); // Atomic request + 250ms lease, no native call.
    bool AutoFireHeld(); // Pump-acknowledged synthetic ownership.
    bool AutoFirePending(); // Requested or owned; unload waits for release.
    bool IsBlocking(); // Thread-safe; no ImGui/shared-memory access.
    void SetMenuVisible(bool visible); // Render thread; also publishes hotkey gate.
    bool TryShutdown(); // Restore cursor on game thread, disable, drain.
}
