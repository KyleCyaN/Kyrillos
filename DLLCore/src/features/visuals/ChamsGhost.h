#pragma once
#include <Windows.h>
#include <d3d11_1.h>
#include "ChamsSettings.h"

// Backtrack / on-shot ghosts: instanced capsule mannequins built from skeleton
// joint->parent segments, shaded with the Chams material library.
namespace ChamsGhost
{
    // Compiles shader bytecode once (enable time only, never on the draw path).
    bool Compile();

    // Draws all ghosts for this frame into `target`. The caller holds the Chams GPU
    // lock and passes the immediate context. Full pipeline state is preserved with
    // SwapDeviceContextState. depth may be null (then every ghost ignores depth).
    // Returns false on failure; true when nothing needed drawing.
    bool Render(ID3D11DeviceContext *context, ID3D11DeviceContext1 *context1,
                ID3D11RenderTargetView *target, ID3D11DepthStencilView *depth,
                const D3D11_VIEWPORT &viewport, bool reverseZ, const ChamsConfig::Settings &settings);

    // Releases device objects and bytecode. Caller holds the Chams GPU lock.
    void Free();

    struct Stats
    {
        LONG frames, ghosts, instances, failures;
    };

    // Counters since the previous read (reset by the read).
    void ReadStats(Stats &out);
} // namespace ChamsGhost
