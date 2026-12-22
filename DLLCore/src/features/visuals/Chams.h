#pragma once
#include <Windows.h>
#include "ChamsSettings.h"
struct ID3D11DeviceContext;
struct ID3D11RenderTargetView;

namespace Chams
{
    extern bool isEnabled;

    void SetOptions(const ChamsConfig::Settings &settings);

    void Tick();

    void OnGraphics(ID3D11DeviceContext *context);

    void Composite(ID3D11DeviceContext *context, ID3D11RenderTargetView *target);

    // SceneStage callback (render thread) after the main view's transparent stage.
    void OnSceneStage(UINT_PTR scene);

    bool TryInstall();

    bool TryUninstall();

    bool TryShutdown();

    void Install();

    void Uninstall();

    // Shared Wallhack queue owner establishes pass identity for worker threads.
    struct ListScope
    {
        LONG slot;
        ULONG generation;
    };

    void BeginList(UINT_PTR scene, UINT_PTR list, ListScope &scope);

    void EndList(const ListScope &scope);
} // namespace Chams
