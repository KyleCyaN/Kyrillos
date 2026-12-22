#pragma once

// Persists the menu state that the DLL exchanges through MenuSharedState in
// <exe dir>/config.ini. Used by the injector's main loop only (single thread).
namespace MenuConfig
{
    // config.ini -> shared memory; bumps dirtySeq so the DLL applies it.
    void ApplyFromDisk();

    // shared memory -> config.ini, after the DLL bumped dllDirtySeq.
    void PersistToDisk();
} // namespace MenuConfig
