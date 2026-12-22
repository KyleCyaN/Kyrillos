#pragma once
#include <string>
#include <windows.h>

// ─────────────────────────────────────────────────────────────────────────────
//  Injector window (GDI).  The feature menu itself is drawn in-game by the DLL.
// ─────────────────────────────────────────────────────────────────────────────

class InjectorGUI
{
public:
    explicit InjectorGUI(HINSTANCE hInstance);

    ~InjectorGUI();

    int Run();

private:
    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam,
                                    LPARAM lParam);

    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    void OnCheckProcess();

    void OnInjectClicked();

    void OnUnloadClicked();

    void OnPaint();

    void EnsureBackBuffer();

    void DrawTitleBar(HDC hdc);

    void DrawContent(HDC hdc);

    void DrawRoundedButton(HDC hdc, const RECT &rc, const wchar_t *text,
                           bool enabled, bool hovered) const;

    static bool IsPointInRect(int x, int y, const RECT &rc);

    void ShowError(const wchar_t *title, const wchar_t *text) const;

    void ShowInfo(const wchar_t *title, const wchar_t *text) const;

    HWND m_hWnd = nullptr;
    HINSTANCE m_hInstance = nullptr;

    HFONT m_hFontTitle = nullptr;
    HFONT m_hFontStatus = nullptr;
    HFONT m_hFontButton = nullptr;
    HFONT m_hFontPID = nullptr;

    RECT m_rcClose = {0, 0, 0, 0};
    RECT m_rcMinimize = {0, 0, 0, 0};
    RECT m_rcInject = {0, 0, 0, 0};
    RECT m_rcUnload = {0, 0, 0, 0};

    bool m_bCloseHovered = false;
    bool m_bMinHovered = false;
    bool m_bInjectHovered = false;
    bool m_bUnloadHovered = false;

    DWORD m_targetProcessId = 0;
    bool m_processFound = false;
    bool m_injected = false;
    std::string m_targetProcessName;
    std::string m_dllName;
    std::string m_dllPath;

    // ── Internal-menu config persistence ──
    bool m_configApplied = false; // config -> shared memory done for this inject
    LONG m_lastDllDirtySeq = -1; // last dllDirtySeq seen (config save dedup)

    UINT_PTR m_timerId = 0;

    bool m_dragging = false;
    POINT m_dragStart = {0, 0};

    HBITMAP m_hBackBuffer = nullptr;
    int m_bufferWidth = 0;
    int m_bufferHeight = 0;

    HRGN m_hRgn = nullptr;
};
