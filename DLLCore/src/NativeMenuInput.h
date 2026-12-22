#pragma once

struct ImGuiIO;
struct ImGuiInputTextCallbackData;

// CoreWindow events -> bounded queue -> Present thread. No OS key/cursor polling.
namespace NativeMenuInput
{
    bool Initialize(); // Arms fuzzy-AOB UI bootstrap; registration runs on native UI thread.
    bool Ready();

    bool GameFocused(); // Native event-owned focus snapshot, callable from game callbacks.
    void ObserveGameInsert(bool down); // Existing game binding edge; sole Insert toggle source.
    void Drain(ImGuiIO &io, bool &menuVisible);

    // ImGui UTF-8 editor <-> CoreText UTF-16 store. COM stays on the CoreWindow UI thread.
    int TextInputCallback(ImGuiInputTextCallbackData *data);
    void SetTextInputActive(bool active, float left = 0, float top = 0, float right = 1, float bottom = 1);
    bool TextInputComposing();
    void ClearTextInput();

    // Render-thread only: preserve a clickable Cancel button while binding Left Mouse.
    enum class CaptureBinding : unsigned { Respawn, IndicatorEdit, Aim, FlyUp, FlyDown, Count };

    void SetCaptureCancelRegion(CaptureBinding binding, float left, float top, float right, float bottom);

    // Called from existing native input callbacks; no new hook or input polling.
    void ServiceShutdownOnUiThread();

    bool TryShutdown(); // UI-thread unsubscribe + async/delegate lifetime drain.
}
