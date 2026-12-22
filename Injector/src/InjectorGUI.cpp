#include "../../Shared/RuntimeLogging.h"

#include "InjectorGUI.h"
#include "AntiDebugger.h"
#include "Bootstrap.h"
#include "CheckedCrypto.h"
#include "MenuConfig.h"
#include "core/Inject.h"
#include "shared.h"
#include <string>
#include <windows.h>
#include <windowsx.h>

#include "languages/language.h"
#include "utils/DllLogReader.h"

static std::wstring LocToWide(const char *key)
{
    const char *str = LOC(key);
    const int len = MultiByteToWideChar(CP_UTF8, 0, str, -1, nullptr, 0);
    std::wstring result(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str, -1, &result[0], len);
    result.resize(len - 1);
    return result;
}

static constexpr int WINDOW_WIDTH = 420;
static constexpr int WINDOW_HEIGHT = 228;
static constexpr int TITLE_BAR_HEIGHT = 40;
static constexpr int TITLE_BTN_WIDTH = 30;
static constexpr int TITLE_BTN_HEIGHT = 25;
static constexpr int BTN_WIDTH = 180;
static constexpr int BTN_HEIGHT = 40;
static constexpr int BTN_RADIUS = 6;
static constexpr int CORNER_RADIUS = 10;
static constexpr int TIMER_ID = 1;
static constexpr int TIMER_INTERVAL_MS = 2000;

static constexpr COLORREF BG_COLOR = RGB(41, 47, 68); // #292f44
static constexpr COLORREF TITLE_BG = RGB(28, 33, 50); // slightly darker
static constexpr COLORREF TEXT_COLOR = RGB(224, 224, 224); // #E0E0E0
static constexpr COLORREF TITLE_TEXT_COLOR = RGB(255, 255, 255); // white
static constexpr COLORREF STATUS_GREEN = RGB(0, 200, 0);
static constexpr COLORREF STATUS_RED = RGB(255, 80, 80);
static constexpr COLORREF BTN_BG = RGB(31, 31, 31); // #1f1f1f
static constexpr COLORREF BTN_TEXT = RGB(0, 255, 204); // #00FFCC
static constexpr COLORREF BTN_BORDER = RGB(0, 255, 204); // #00FFCC
static constexpr COLORREF BTN_HOVER_BG = RGB(0, 255, 204); // #00FFCC
static constexpr COLORREF BTN_HOVER_TEXT = RGB(0, 0, 0); // black
static constexpr COLORREF BTN_DIS_TEXT = RGB(85, 85, 85); // #555
static constexpr COLORREF BTN_DIS_BORDER = RGB(85, 85, 85); // #555
static constexpr COLORREF TITLE_BTN_COLOR = RGB(200, 200, 200);
static constexpr COLORREF TITLE_BTN_HOVER = RGB(255, 80, 80); // red for close
static constexpr COLORREF TITLE_BTN_HOVER_M = RGB(100, 100, 120);

static InjectorGUI *g_pGUI = nullptr;

InjectorGUI::InjectorGUI(HINSTANCE hInstance) : m_hInstance(hInstance)
{
    g_pGUI = this;

    Language::Instance().Load(Language::DetectSystemLanguage());

    m_targetProcessName = "WindowsEntryPoint.Windows_W10.exe";
    m_dllName = "Kyrillos.dll";

    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (wchar_t *lastSlash = wcsrchr(exePath, L'\\'))
        *lastSlash = L'\0';
    char exeDirA[MAX_PATH];
    WideCharToMultiByte(CP_UTF8, 0, exePath, -1, exeDirA, MAX_PATH, nullptr,
                        nullptr);
    m_dllPath = std::string(exeDirA) + "\\" + m_dllName;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon =
            LoadIconW(hInstance, MAKEINTRESOURCEW(1)); // IDI_ICON1 from icon.rc
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = CreateSolidBrush(BG_COLOR);
    wc.lpszClassName = L"KyrillosInjectorWnd";
    RegisterClassExW(&wc);

    int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    int screenHeight = GetSystemMetrics(SM_CYSCREEN);
    int x = (screenWidth - WINDOW_WIDTH) / 2;
    int y = (screenHeight - WINDOW_HEIGHT) / 2;

    m_hWnd = CreateWindowExW(WS_EX_APPWINDOW, L"KyrillosInjectorWnd", L"Kyrillos",
                             WS_POPUP | WS_VISIBLE | WS_SYSMENU | WS_MINIMIZEBOX,
                             x, y, WINDOW_WIDTH, WINDOW_HEIGHT, nullptr, nullptr,
                             hInstance, nullptr);

    m_hFontTitle =
            CreateFontW(24, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH, L"Microsoft YaHei");
    m_hFontStatus =
            CreateFontW(20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH, L"Microsoft YaHei");
    m_hFontButton =
            CreateFontW(20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH, L"Microsoft YaHei");
    m_hFontPID =
            CreateFontW(20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                        DEFAULT_PITCH, L"Microsoft YaHei");

    // Set rounded window corners
    m_hRgn = CreateRoundRectRgn(0, 0, WINDOW_WIDTH, WINDOW_HEIGHT, CORNER_RADIUS,
                                CORNER_RADIUS);
    if (m_hRgn)
    {
        if (SetWindowRgn(m_hWnd, m_hRgn,TRUE)) m_hRgn = nullptr;
        else
        {
            DeleteObject(m_hRgn);
            m_hRgn = nullptr;
        }
    }

    // Start process check timer
    m_timerId = SetTimer(m_hWnd, TIMER_ID, TIMER_INTERVAL_MS, nullptr);

    // Initial check
    OnCheckProcess();
}

InjectorGUI::~InjectorGUI()
{
    if (m_timerId)
        KillTimer(m_hWnd, m_timerId);
    if (m_hFontTitle)
        DeleteObject(m_hFontTitle);
    if (m_hFontStatus)
        DeleteObject(m_hFontStatus);
    if (m_hFontButton)
        DeleteObject(m_hFontButton);
    if (m_hFontPID)
        DeleteObject(m_hFontPID);
    if (m_hBackBuffer)
        DeleteObject(m_hBackBuffer);
    if (m_hRgn)
        DeleteObject(m_hRgn);
    g_pGUI = nullptr;
}

int InjectorGUI::Run()
{
    if (!m_hWnd)
        return 1;

    ShowWindow(m_hWnd, SW_SHOW);
    UpdateWindow(m_hWnd);

    MSG msg;
    DWORD lastCheck = GetTickCount();
    bool quitPending = false;
    int quitCode = 0;
    while (true)
    {
        // ── Realtime debugger detection ──
        if (const DWORD now = GetTickCount(); now - lastCheck >= 1000)
        {
            lastCheck = now;
            const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
            Encrypto::AntiDebugger::LogObservation("injector periodic", observed);
            if (!Encrypto::AntiDebugger::AllowsOwnOperation(observed))TerminateProcess(GetCurrentProcess(), 1);
            // Explicit policy: kernel-debug environment is not process attachment.
            if (Encrypto::AntiDebugger::CheckKernelDebugger())
                KYRILLOS_DEBUG_OUTPUT("[AntiDebugger] kernel debug environment only\n");
        }

        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                quitPending = true;
                quitCode = static_cast<int>(msg.wParam);
                break;
            }

            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (quitPending)
        {
            if (DllLogReader::StopAndJoin())
                return quitCode;
            // Retain exit intent across WM_QUIT consumption; retry the owned join.
        }
        // 50 ms sleep to avoid busy-waiting
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);

        // ── Configuration bridge ──
        // Input and hotkey capture belong to the DLL's NativeMenuInput; the
        // injector only moves the feature state between config.ini and shared memory.
        if (m_injected)
        {
            if (MenuSharedState *p = Inject::GetMenuSharedState())
            {
                // Restore the saved state once per injection.
                if (!m_configApplied)
                {
                    m_configApplied = true;
                    MenuConfig::ApplyFromDisk();
                    m_lastDllDirtySeq = static_cast<LONG>(p->dllDirtySeq);
                }

                // Save when the DLL's menu bumped dllDirtySeq after a change.
                const LONG seq = static_cast<LONG>(p->dllDirtySeq);
                if (seq != m_lastDllDirtySeq)
                {
                    m_lastDllDirtySeq = seq;
                    MenuConfig::PersistToDisk();
                }
            }
        } else
        {
            m_configApplied = false;
        }
    }
}

LRESULT CALLBACK InjectorGUI::WndProc(HWND hWnd, UINT msg, WPARAM wParam,
                                      LPARAM lParam)
{
    if (g_pGUI && g_pGUI->m_hWnd == hWnd)
        return g_pGUI->HandleMessage(msg, wParam, lParam);

    if (msg == WM_CREATE)
    {
        const auto *cs = reinterpret_cast<CREATESTRUCT *>(lParam);
        if (auto *gui = static_cast<InjectorGUI *>(cs->lpCreateParams))
        {
            gui->m_hWnd = hWnd;
            return gui->HandleMessage(msg, wParam, lParam);
        }
    }

    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

LRESULT InjectorGUI::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_CREATE:
            break;

        case WM_CLOSE:
        {
            if (m_injected)
            {
                const int answer = MessageBoxW(m_hWnd, LocToWide("injector.close.confirm").c_str(),
                                               LocToWide("injector.notice").c_str(),MB_YESNO | MB_ICONQUESTION);
                if (answer != IDYES)return 0;
            }
            if (m_injected && !Inject::unload())
            {
                ShowError(LocToWide("injector.error").c_str(), LocToWide("injector.close.unload_failed").c_str());
                return 0;
            }
            if (!DllLogReader::StopAndJoin())return 0;
            m_injected = false;
            DestroyWindow(m_hWnd);
            return 0;
        }

        case WM_DESTROY:
            if (m_timerId)
            {
                KillTimer(m_hWnd, m_timerId);
                m_timerId = 0;
            }
            PostQuitMessage(0);
            break;

        case WM_TIMER:
            if (wParam == TIMER_ID)
                OnCheckProcess();
            break;

        case WM_PAINT:
            OnPaint();
            break;

        case WM_SIZE:
        {
            const int w = LOWORD(lParam);
            const int h = HIWORD(lParam);

            if (m_hRgn)
                DeleteObject(m_hRgn);
            m_hRgn = CreateRoundRectRgn(0, 0, w, h, CORNER_RADIUS, CORNER_RADIUS);
            if (m_hRgn)
            {
                if (SetWindowRgn(m_hWnd, m_hRgn,TRUE)) m_hRgn = nullptr;
                else
                {
                    DeleteObject(m_hRgn);
                    m_hRgn = nullptr;
                }
            }
            if (m_hBackBuffer)
            {
                DeleteObject(m_hBackBuffer);
                m_hBackBuffer = nullptr;
            }
            m_bufferWidth = w;
            m_bufferHeight = h;

            InvalidateRect(m_hWnd, nullptr, FALSE);
            break;
        }

        case WM_LBUTTONDOWN:
        {
            int x = GET_X_LPARAM(lParam);
            int y = GET_Y_LPARAM(lParam);

            if (IsPointInRect(x, y, m_rcClose))
            {
                SendMessageW(m_hWnd,WM_CLOSE, 0, 0);
                return 0;
            }
            if (IsPointInRect(x, y, m_rcMinimize))
            {
                ShowWindow(m_hWnd, SW_MINIMIZE);
                return 0;
            }

            if (IsPointInRect(x, y, m_rcInject) && !m_injected && m_processFound)
            {
                OnInjectClicked();
                return 0;
            }
            if (IsPointInRect(x, y, m_rcUnload) && m_injected)
            {
                OnUnloadClicked();
                return 0;
            }

            if (y < TITLE_BAR_HEIGHT)
            {
                m_dragging = true;
                m_dragStart = {x, y};
                SetCapture(m_hWnd);
            }
            break;
        }

        case WM_LBUTTONUP:
            if (m_dragging)
            {
                m_dragging = false;
                ReleaseCapture();
            }
            break;

        case WM_MOUSEMOVE:
        {
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);

            if (m_dragging)
            {
                POINT pt = {x, y};
                ClientToScreen(m_hWnd, &pt);
                SetWindowPos(m_hWnd, nullptr, pt.x - m_dragStart.x, pt.y - m_dragStart.y,
                             0, 0, SWP_NOSIZE | SWP_NOZORDER);
                return 0;
            }

            const bool oldClose = m_bCloseHovered;
            const bool oldMin = m_bMinHovered;
            const bool oldInject = m_bInjectHovered;
            const bool oldUnload = m_bUnloadHovered;

            m_bCloseHovered = IsPointInRect(x, y, m_rcClose);
            m_bMinHovered = IsPointInRect(x, y, m_rcMinimize);
            m_bInjectHovered = IsPointInRect(x, y, m_rcInject);
            m_bUnloadHovered = IsPointInRect(x, y, m_rcUnload);

            if (oldClose != m_bCloseHovered || oldMin != m_bMinHovered ||
                oldInject != m_bInjectHovered || oldUnload != m_bUnloadHovered)
            {
                InvalidateRect(m_hWnd, &m_rcClose, FALSE);
                InvalidateRect(m_hWnd, &m_rcMinimize, FALSE);
                InvalidateRect(m_hWnd, &m_rcInject, FALSE);
                InvalidateRect(m_hWnd, &m_rcUnload, FALSE);
            }
            break;
        }

        case WM_ERASEBKGND:
            return 1;

        default:
            return DefWindowProcW(m_hWnd, msg, wParam, lParam);
    }
    return 0;
}

bool InjectorGUI::IsPointInRect(int x, int y, const RECT &rc)
{
    return x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom;
}

void InjectorGUI::ShowError(const wchar_t *title, const wchar_t *text) const
{
    MessageBoxW(m_hWnd, text, title, MB_OK | MB_ICONERROR);
}

void InjectorGUI::ShowInfo(const wchar_t *title, const wchar_t *text) const
{
    MessageBoxW(m_hWnd, text, title, MB_OK | MB_ICONINFORMATION);
}

void InjectorGUI::OnCheckProcess()
{
    const DWORD currentPid = Inject::GetProcId(m_targetProcessName.c_str());

    if (const bool exists = (currentPid != 0); !exists)
    {
        if (m_processFound)
        {
            // Process disappeared -> reset the injected flag.
            m_injected = false;
            if (!DllLogReader::StopAndJoin())
            {
                // Keep this transition pending so the next timer retries the join.
                InvalidateRect(m_hWnd, nullptr, FALSE);
                return;
            }
        }
        m_processFound = false;
        m_targetProcessId = 0;
    } else
    {
        m_targetProcessId = currentPid;
        m_processFound = true;
        // NOTE: Do NOT call CreateToolhelp32Snapshot(TH32CS_SNAPMODULE)
        // on a UWP process during its startup phase.  The snapshot triggers
        // the Windows Shim Engine (apphelp.dll), which then starts analyzing
        // the process's modules -- corrupting internal UWP runtime state
        // (MoBEX crash -> 0xc0000005).  Manual-mapped DLLs do not appear
        // in the module list anyway, so this check was useless.
        // The m_injected flag is tracked internally by OnInjectClicked /
        // OnUnloadClicked.
    }

    InvalidateRect(m_hWnd, nullptr, FALSE);
}

void InjectorGUI::OnInjectClicked()
{
    const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
    Encrypto::AntiDebugger::LogObservation("GUI injection admission", observed);
    if (!Encrypto::AntiDebugger::AllowsOwnOperation(observed))
    {
        TerminateProcess(GetCurrentProcess(), 1);
        return;
    }
    const DWORD pid = Inject::GetProcId(m_targetProcessName.c_str());
    if (pid == 0)
    {
        ShowError(LocToWide("injector.error").c_str(),
                  LocToWide("injector.error.process_not_found").c_str());
        return;
    }

    // NOTE: Do NOT use CreateToolhelp32Snapshot(TH32CS_SNAPMODULE) here to test
    // whether the DLL is already loaded.  On UWP games the snapshot triggers the
    // Windows Shim Engine (apphelp.dll) to analyze the target's modules, which
    // corrupts internal UWP runtime state and crashes the game with 0xc0000005
    // on the FIRST injection.  Besides, manual-mapped DLLs never appear in the
    // module list, so the check was useless anyway.  Use the internally-tracked
    // m_injected flag instead.
    if (m_injected)
    {
        ShowInfo(LocToWide("injector.notice").c_str(),
                 LocToWide("injector.notice.already_injected").c_str());
        return;
    }

    // --- Retrieve embedded DLL ---
    auto embedded = Encrypto::Bootstrap::GetEmbeddedDll("Kyrillos.dll");
    Encrypto::SecretVectorScope clearEmbedded(embedded);
    HANDLE moduleHandle = nullptr;

    if (embedded.empty())
    {
#ifndef NDEBUG
        KYRILLOS_DEBUG_OUTPUT("[Kyrillos] embedded Kyrillos.dll is EMPTY -- falling "
            "back to disk load\n");
#endif
        // Fallback: load from disk
        if (Inject::inject(pid, m_dllPath, moduleHandle))
        {
            m_injected = true;
            InvalidateRect(m_hWnd, nullptr, FALSE);
        } else
        {
            /* error handling */
        }
        return;
    }

#ifndef NDEBUG
    char dbgBuf[512];
    sprintf_s(dbgBuf,
              "[Kyrillos] embedded Kyrillos.dll: %zu bytes  [0]=%02X [1]=%02X\n",
              embedded.size(), embedded[0], embedded[1]);
    KYRILLOS_DEBUG_OUTPUT(dbgBuf);
#endif

    const bool injected = Inject::inject(pid, embedded, moduleHandle);
    // Mapping has consumed the bytes; UI setup does not need them.
    Encrypto::SecureZero(embedded.data(), embedded.size());
    embedded.clear();
    if (injected)
    {
        m_injected = true;
        InvalidateRect(m_hWnd, nullptr, FALSE);
    } else
    {
        m_injected = false;
        const DWORD lastError = GetLastError();
        std::wstring detail = LocToWide("injector.error.unknown");
        switch (lastError)
        {
            case 5:
                detail = LocToWide("injector.error.access_denied");
                break;
            case 6:
                detail = LocToWide("injector.error.invalid_handle");
                break;
            case 299:
                detail = LocToWide("injector.error.partial_copy");
                break;
            default:
                break;
        }
        wchar_t buf[512];
        const std::wstring fmt = LocToWide("injector.error.inject_failed");
        swprintf_s(buf, fmt.c_str(), detail.c_str(), lastError);
        ShowError(LocToWide("injector.error").c_str(), buf);
    }

}

void InjectorGUI::OnUnloadClicked()
{
    if (const DWORD pid = Inject::GetProcId(m_targetProcessName.c_str());
        pid == 0)
    {
        m_injected = false;
        InvalidateRect(m_hWnd, nullptr, FALSE);
        if (!DllLogReader::StopAndJoin())
        {
            ShowError(LocToWide("injector.failed").c_str(), LocToWide("injector.error.unload_failed").c_str());
            return;
        }
        ShowInfo(LocToWide("injector.notice").c_str(),
                 LocToWide("injector.notice.process_killed").c_str());
        return;
    }

    if (Inject::unload())
    {
        m_injected = false;
        InvalidateRect(m_hWnd, nullptr, FALSE);
        ShowInfo(LocToWide("injector.success").c_str(),
                 LocToWide("injector.success.unloaded").c_str());
    } else
    {
        ShowError(LocToWide("injector.failed").c_str(),
                  LocToWide("injector.error.unload_failed").c_str());
    }
}

void InjectorGUI::EnsureBackBuffer()
{
    RECT rc;
    GetClientRect(m_hWnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
        return;

    if (m_hBackBuffer && m_bufferWidth == w && m_bufferHeight == h)
        return;

    if (m_hBackBuffer)
        DeleteObject(m_hBackBuffer);

    const HDC hdc = GetDC(m_hWnd);
    m_hBackBuffer = CreateCompatibleBitmap(hdc, w, h);
    m_bufferWidth = w;
    m_bufferHeight = h;
    ReleaseDC(m_hWnd, hdc);
}

void InjectorGUI::OnPaint()
{
    PAINTSTRUCT ps;
    const HDC hdcReal = BeginPaint(m_hWnd, &ps);

    EnsureBackBuffer();
    if (!m_hBackBuffer)
    {
        EndPaint(m_hWnd, &ps);
        return;
    }

    const HDC hdcMem = CreateCompatibleDC(hdcReal);
    const auto oldBmp = static_cast<HBITMAP>(SelectObject(hdcMem, m_hBackBuffer));

    RECT rcClient;
    GetClientRect(m_hWnd, &rcClient);
    const HBRUSH hBg = CreateSolidBrush(BG_COLOR);
    FillRect(hdcMem, &rcClient, hBg);
    DeleteObject(hBg);

    DrawTitleBar(hdcMem);

    DrawContent(hdcMem);

    BitBlt(hdcReal, 0, 0, m_bufferWidth, m_bufferHeight, hdcMem, 0, 0, SRCCOPY);

    SelectObject(hdcMem, oldBmp);
    DeleteDC(hdcMem);
    EndPaint(m_hWnd, &ps);
}

void InjectorGUI::DrawTitleBar(HDC hdc)
{
    const RECT rcTitle = {0, 0, m_bufferWidth, TITLE_BAR_HEIGHT};

    const HBRUSH hTitleBg = CreateSolidBrush(TITLE_BG);
    FillRect(hdc, &rcTitle, hTitleBg);
    DeleteObject(hTitleBg);

    const auto oldFont = static_cast<HFONT>(SelectObject(hdc, m_hFontTitle));
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, TITLE_TEXT_COLOR);

    RECT rcText = {12, 0, 200, TITLE_BAR_HEIGHT};
    DrawTextW(hdc, LocToWide("injector.title").c_str(), -1, &rcText,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    const int btnRight = m_bufferWidth - 10;
    constexpr int btnTop = (TITLE_BAR_HEIGHT - TITLE_BTN_HEIGHT) / 2;

    m_rcClose = {
        btnRight - TITLE_BTN_WIDTH, btnTop, btnRight,
        btnTop + TITLE_BTN_HEIGHT
    };
    m_rcMinimize = {
        m_rcClose.left - TITLE_BTN_WIDTH - 4, btnTop,
        m_rcClose.left - 4, btnTop + TITLE_BTN_HEIGHT
    };

    {
        const COLORREF bgCol = m_bCloseHovered ? TITLE_BTN_HOVER : TITLE_BG;
        const HBRUSH hBr = CreateSolidBrush(bgCol);
        const HPEN hPen = CreatePen(PS_SOLID, 0, bgCol);
        const auto oldBr = static_cast<HBRUSH>(SelectObject(hdc, hBr));
        const auto oldPen = static_cast<HPEN>(SelectObject(hdc, hPen));
        Rectangle(hdc, m_rcClose.left, m_rcClose.top, m_rcClose.right,
                  m_rcClose.bottom);
        SelectObject(hdc, oldPen);
        SelectObject(hdc, oldBr);
        DeleteObject(hPen);
        DeleteObject(hBr);

        SetTextColor(hdc, m_bCloseHovered ? RGB(255, 255, 255) : TITLE_BTN_COLOR);
        SelectObject(hdc, m_hFontTitle);
        RECT rcX = m_rcClose;
        rcX.top += 2;
        DrawTextW(hdc, L"\u2715", -1, &rcX, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    {
        const COLORREF bgCol = m_bMinHovered ? TITLE_BTN_HOVER_M : TITLE_BG;
        const HBRUSH hBr = CreateSolidBrush(bgCol);
        const HPEN hPen = CreatePen(PS_SOLID, 0, bgCol);
        const HBRUSH oldBr = static_cast<HBRUSH>(SelectObject(hdc, hBr));
        const auto oldPen = static_cast<HPEN>(SelectObject(hdc, hPen));
        Rectangle(hdc, m_rcMinimize.left, m_rcMinimize.top, m_rcMinimize.right,
                  m_rcMinimize.bottom);
        SelectObject(hdc, oldPen);
        SelectObject(hdc, oldBr);
        DeleteObject(hPen);
        DeleteObject(hBr);

        SetTextColor(hdc, m_bMinHovered ? RGB(255, 255, 255) : TITLE_BTN_COLOR);
        SelectObject(hdc, m_hFontTitle);
        RECT rcM = m_rcMinimize;
        rcM.top -= 4;
        DrawTextW(hdc, L"\u2500", -1, &rcM, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

    SelectObject(hdc, oldFont);

    const HPEN hSep = CreatePen(PS_SOLID, 1, RGB(60, 65, 85));
    const auto oldSep = static_cast<HPEN>(SelectObject(hdc, hSep));
    MoveToEx(hdc, 0, TITLE_BAR_HEIGHT - 1, nullptr);
    LineTo(hdc, m_bufferWidth, TITLE_BAR_HEIGHT - 1);
    SelectObject(hdc, oldSep);
    DeleteObject(hSep);
}

void InjectorGUI::DrawContent(HDC hdc)
{
    SetBkMode(hdc, TRANSPARENT);

    // ── 布局：内容区从标题栏下方到窗口底部，元素垂直均匀分布 ──
    // 可用高度 = 窗口高 - 标题栏 - 上下留白；元素按「状态 / PID / 按钮」
    // 顺序排布，各自垂直居中、均匀分布。
    const int contentTop = TITLE_BAR_HEIGHT + 12;
    const int contentBottom = m_bufferHeight - 12;
    const int availH = contentBottom - contentTop;

    // 元素高度与间距（按钮固定高，其余文本行固定高）。
    const int textLineH = 28;
    const int btnH = BTN_HEIGHT;

    // 行数：状态 + PID + 按钮，固定 3 行（已无复选框）。
    const int rows = 3;
    // 文本行数（状态 / PID）。
    const int textRows = 2;
    const int totalContentH = textRows * textLineH + btnH;
    // 用「行距均分」：把剩余空间均分到 (rows+1) 个间隙里。
    const int gap = (availH - totalContentH) / (rows + 1);
    if (gap < 0)
        return; // 空间不足（极小窗口），跳过绘制

    int y = contentTop + gap;

    // ── 1. 状态文本 ──
    {
        SelectObject(hdc, m_hFontStatus);
        std::wstring statusText;
        COLORREF statusColor;
        if (!m_processFound)
        {
            statusText = LocToWide("injector.status.not_found");
            statusColor = STATUS_RED;
        } else if (m_injected)
        {
            statusText = LocToWide("injector.status.injected");
            statusColor = STATUS_GREEN;
        } else
        {
            statusText = LocToWide("injector.status.found");
            statusColor = STATUS_GREEN;
        }
        SetTextColor(hdc, statusColor);
        RECT rcStatus = {20, y, m_bufferWidth - 20, y + textLineH};
        DrawTextW(hdc, statusText.c_str(), -1, &rcStatus,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        y += textLineH + gap;
    }

    // ── 2. PID 文本 ──
    {
        SelectObject(hdc, m_hFontPID);
        SetTextColor(hdc, TEXT_COLOR);
        wchar_t pidBuf[64];
        if (m_processFound && m_targetProcessId > 0)
        {
            const std::wstring pidFmt = LocToWide("injector.pid");
            swprintf_s(pidBuf, pidFmt.c_str(), m_targetProcessId);
        } else
        {
            const std::wstring pidNotFound = LocToWide("injector.pid.not_found");
            wcscpy_s(pidBuf, pidNotFound.c_str());
        }
        RECT rcPID = {20, y, m_bufferWidth - 20, y + textLineH};
        DrawTextW(hdc, pidBuf, -1, &rcPID, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        y += textLineH + gap;
    }

    // ── 4. 按钮（水平居中）──
    {
        constexpr int totalBtnW = BTN_WIDTH * 2 + 15; // two buttons + gap
        const int btnLeft = (m_bufferWidth - totalBtnW) / 2;
        m_rcInject = {btnLeft, y, btnLeft + BTN_WIDTH, y + btnH};
        m_rcUnload = {
            btnLeft + BTN_WIDTH + 15, y, btnLeft + BTN_WIDTH * 2 + 15,
            y + btnH
        };

        const bool injectEnabled = m_processFound && !m_injected;
        const bool unloadEnabled = m_injected;

        const std::wstring injectText = m_injected
                                            ? LocToWide("injector.btn.injected")
                                            : LocToWide("injector.btn.inject");
        const std::wstring unloadText = LocToWide("injector.btn.unload");

        DrawRoundedButton(hdc, m_rcInject, injectText.c_str(), injectEnabled,
                          m_bInjectHovered);
        DrawRoundedButton(hdc, m_rcUnload, unloadText.c_str(), unloadEnabled,
                          m_bUnloadHovered);
    }
}

void InjectorGUI::DrawRoundedButton(const HDC hdc, const RECT &rc,
                                    const wchar_t *text, const bool enabled,
                                    const bool hovered) const
{
    COLORREF bg, borderCol, textCol;

    if (!enabled)
    {
        bg = BTN_BG;
        borderCol = BTN_DIS_BORDER;
        textCol = BTN_DIS_TEXT;
    } else if (hovered)
    {
        bg = BTN_HOVER_BG;
        borderCol = BTN_HOVER_BG;
        textCol = BTN_HOVER_TEXT;
    } else
    {
        bg = BTN_BG;
        borderCol = BTN_BORDER;
        textCol = BTN_TEXT;
    }

    const HBRUSH hBr = CreateSolidBrush(bg);
    const HPEN hPen = CreatePen(PS_SOLID, 1, borderCol);
    const auto oldBr = static_cast<HBRUSH>(SelectObject(hdc, hBr));
    const auto oldPen = static_cast<HPEN>(SelectObject(hdc, hPen));

    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, BTN_RADIUS, BTN_RADIUS);

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBr);
    DeleteObject(hPen);
    DeleteObject(hBr);

    const auto oldFont = static_cast<HFONT>(SelectObject(hdc, m_hFontButton));
    SetTextColor(hdc, textCol);
    SetBkMode(hdc, TRANSPARENT);

    RECT rcText = rc;
    rcText.top += 1;
    DrawTextW(hdc, text, -1, &rcText, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, oldFont);
}
