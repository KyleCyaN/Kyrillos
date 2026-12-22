#pragma once

// =============================================================================
// DllLogReader.cpp — reads DLL log entries from shared memory and writes
// categorized .log files on the Injector side.
//
// Usage:
//   1. Call CreateLogMemory() before injection (creates the shared mapping)
//   2. After successful injection, call Start()
//   3. Before unload, call Stop()
//   4. On shutdown, call DestroyLogMemory()
// =============================================================================

namespace DllLogReader
{
    // Creates the "Local\\KyrillosLogMemory" mapping that the DLL will
    // open and write to. Must be called BEFORE injection.
    bool CreateLogMemory();

    // Closes the log shared memory mapping. Must be called AFTER Stop().
    void DestroyLogMemory();

    // Starts the background polling thread that reads log entries
    // and writes them to categorized .log files.
    bool Start();

    // Stops the polling thread and flushes remaining entries.
    void Stop();

    bool StopAndJoin();
} // namespace DllLogReader
