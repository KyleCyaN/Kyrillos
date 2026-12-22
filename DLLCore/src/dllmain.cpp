#include "features/misc/Respawn.h"
#include "features/misc/CorePropertiesModifier.h"
#include "features/rage/RapidFire.h"
#include "../../Shared/TlsAllocationOrigin.h"
#include "NativeMenuInput.h"
#include "RetainedNativeDetour.h"
#include "MenuInputGate.h"
#include <windows.h>
#include "EncStr.h"
#include "ManualMapAllocator.h"
#include "backends/imgui_impl_dx11.h"
#include "features.h"
#include "features/configs/Indicators.h"
#include "features/misc/SpeedHack.h"
#include "imgui.h"
#include "memory.h"
#include "menu.h"
#include "shared.h"
#include "utils/DllLogger.h"
#include "utils/ProcessWatcher.h"

#include <string.h>
#include <d3d11.h>
#include "features/visuals/Chams.h"
#include "features/visuals/EspPreview.h"
#include "features/visuals/EspScene.h"
#include <dxgi.h>
#include <dxgi1_2.h>
#include <math.h>

#include "../../Encrypto/src/AntiDebugger.h"
#include "../../languages/language.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "user32.lib")

// ── .pdata / SEH unwind-table registration ──────────────────────────────
// Manual-mapped DLLs are NOT loaded by the OS loader, so the exception
// dispatcher never learns about our .pdata RUNTIME_FUNCTION table.  Every
// __try/__except in this DLL therefore has a dangling unwind entry: the first
// time a guard fires (which is exactly what happens on FIRST injection, when
// the game's early objects / apphelp shim / WARP device still null-deref), the
// unwind walks a bogus RUNTIME_FUNCTION and jumps to RIP=0 -> crash.
// Registering the table with RtlAddFunctionTable (as LoadLibrary would) makes
// all existing __try/__except unwind correctly.  The .pdata RVAs are already
// image-relative (that is the native format), so no relocation is needed.
//
// Registration identity is retained so the table can be reliably revoked with
// RtlDeleteFunctionTable before the manual-mapped image is released.  Leaving
// a dangling dynamic table would let the exception dispatcher walk freed
// RUNTIME_FUNCTION entries after unload (F06).
static PRUNTIME_FUNCTION g_pRegisteredFuncs = nullptr; // non-null == registered
static void RegisterExceptionTable(HMODULE hMod)
{
    using RtlAddFunctionTable_t = BOOLEAN(NTAPI *)(PRUNTIME_FUNCTION, DWORD,
                                                   DWORD64);
    auto *hNtdll = GetModuleHandleW(L"ntdll.dll");
    if (!hNtdll)
        return;
    auto *pAdd = reinterpret_cast<RtlAddFunctionTable_t>(
        GetProcAddress(hNtdll, "RtlAddFunctionTable"));
    if (!pAdd)
        return;

    const auto *base = reinterpret_cast<const uint8_t *>(hMod);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return;
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base +
                                                                dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
        return;

    const auto &dir =
            nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (dir.Size == 0 || dir.VirtualAddress == 0)
        return;

    const DWORD count = dir.Size / sizeof(RUNTIME_FUNCTION);
    auto *funcs = PRUNTIME_FUNCTION(base + dir.VirtualAddress);
    if (pAdd(funcs, count, reinterpret_cast<DWORD64>(hMod)))
        g_pRegisteredFuncs = funcs;
}

// Revoke the dynamic unwind table registered by RegisterExceptionTable.  Must
// run before the image is released; safe to call more than once.  Uses
// RtlDeleteFunctionTable (the exact inverse of RtlAddFunctionTable) so the
// dispatcher drops the table instead of later unwinding freed memory.
static void UnregisterExceptionTable()
{
    if (!g_pRegisteredFuncs)
        return;
    using RtlDeleteFunctionTable_t = VOID(NTAPI *)(PRUNTIME_FUNCTION);
    auto *hNtdll = GetModuleHandleW(L"ntdll.dll");
    if (hNtdll)
    {
        auto *pDelete = reinterpret_cast<RtlDeleteFunctionTable_t>(
            GetProcAddress(hNtdll, "RtlDeleteFunctionTable"));
        if (pDelete)
            pDelete(g_pRegisteredFuncs);
    }
    g_pRegisteredFuncs = nullptr;
}

static DWORD g_dwTlsIndex = TLS_OUT_OF_INDEXES;
static SIZE_T g_cbTlsTotal = 0;
static PVOID g_pTlsTemplate = nullptr; // TLS 数据模板（StartAddressOfRawData）
static SIZE_T g_cbTlsTemplate = 0; // 模板原始数据长度（End - Start，不含 ZeroFill）
static PIMAGE_TLS_CALLBACK *g_pTlsCallbacks = nullptr; // TLS 回调数组
static HMODULE g_hModule = nullptr;

static bool ParseOwnTlsDirectory(HMODULE hMod)
{
    __try
    {
        auto *base = reinterpret_cast<const uint8_t *>(hMod);
        auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return false;
        auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return false;

        const auto &[VirtualAddress, Size] =
                nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
        if (Size == 0 || VirtualAddress == 0)
            return false;

        auto *tls =
                reinterpret_cast<const IMAGE_TLS_DIRECTORY64 *>(base + VirtualAddress);

        g_dwTlsIndex = *reinterpret_cast<const DWORD *>(tls->AddressOfIndex);
        if (g_dwTlsIndex == TLS_OUT_OF_INDEXES)
            return false;

        if (tls->EndAddressOfRawData < tls->StartAddressOfRawData ||
            tls->SizeOfZeroFill > SIZE_MAX - (tls->EndAddressOfRawData - tls->StartAddressOfRawData))
            return false;
        g_cbTlsTemplate = static_cast<SIZE_T>(tls->EndAddressOfRawData) -
                          static_cast<SIZE_T>(tls->StartAddressOfRawData);
        g_cbTlsTotal = g_cbTlsTemplate + static_cast<SIZE_T>(tls->SizeOfZeroFill);

        // 模板与回调地址均为重定位后的绝对地址（.reloc 已覆盖 TLS 目录字段）
        g_pTlsTemplate = reinterpret_cast<PVOID>(tls->StartAddressOfRawData);
        g_pTlsCallbacks = reinterpret_cast<PIMAGE_TLS_CALLBACK *>(
            tls->AddressOfCallBacks);

        return g_cbTlsTotal > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static DWORD g_flsIndex = FLS_OUT_OF_INDEXES;

enum class TlsSource { ProcessHeap, Allocator, Foreign };

struct TlsAllocationRecord
{
    TlsSource source;
    HANDLE heap;
    void *data;
    SIZE_T bytes;
    DWORD threadId;
};

static volatile LONG g_TlsRecords = 0;

static TlsAllocationRecord *MakeTlsRecord(TlsSource source, HANDLE heap, void *data, SIZE_T bytes)
{
    auto *r = static_cast<TlsAllocationRecord *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                           sizeof(TlsAllocationRecord)));
    if (r)*r = {source, heap, data, bytes, GetCurrentThreadId()};
    return r;
}

static bool ReleaseOwnedRecord(TlsAllocationRecord *r)
{
    if (!r || r->source == TlsSource::Foreign)return false;
    if (r->source == TlsSource::ProcessHeap)
    {
        if (!HeapFree(r->heap, 0, r->data))return false;
    } else
        ManualMapAllocator::Instance().deallocate(r->data);
    return HeapFree(GetProcessHeap(), 0, r) != FALSE;
}

static void ReleaseUnpublished(TlsAllocationRecord *r)
{
    ReleaseOwnedRecord(r);
}

static void NTAPI FlsCallback(PVOID value)
{
    auto *r = static_cast<TlsAllocationRecord *>(value);
    if (!r)return;
    // This private index is never bulk-freed. Normal non-fiber thread-exit
    // callbacks may release that thread's owned buffer with its recorded source.
    // Fiber deletion or a foreign-thread callback is not a TLS lifetime boundary.
    if (r->threadId != GetCurrentThreadId() || IsThreadAFiber() || r->source == TlsSource::Foreign)
    {
        DllLogger::Log("DLL:TLS", "FLS callback retained: foreign owner or fiber lifetime");
        return;
    }
    void *slot = TlsGetValue(g_dwTlsIndex);
    if (slot && slot != r->data)
    {
        DllLogger::Log("DLL:TLS", "FLS callback retained: TLS slot identity changed");
        return;
    }
    if (slot && !TlsSetValue(g_dwTlsIndex, nullptr))
    {
        DllLogger::Log("DLL:TLS", "FLS callback retained: TLS clear failed");
        return;
    }
    if (ReleaseOwnedRecord(r))
        InterlockedDecrement(&g_TlsRecords);
}

static bool PublishTlsRecord(TlsAllocationRecord *r, bool setTls)
{
    if (!r)return false;
    if (setTls && !TlsSetValue(g_dwTlsIndex, r->data))
    {
        ReleaseUnpublished(r);
        return false;
    }
    if (g_flsIndex == FLS_OUT_OF_INDEXES || !FlsSetValue(g_flsIndex, r))
    {
        const DWORD error = GetLastError();
        if (setTls && TlsSetValue(g_dwTlsIndex, nullptr))ReleaseUnpublished(r);
        else
            InterlockedIncrement(&g_TlsRecords); // partial publication: retain
        SetLastError(error);
        return false;
    }
    InterlockedIncrement(&g_TlsRecords);
    return true;
}

static void EnsureTlsForCurrentThread()
{
    if (g_dwTlsIndex == TLS_OUT_OF_INDEXES)
        return;
    if (TlsGetValue(g_dwTlsIndex) != nullptr)
        return;
    if (g_cbTlsTotal == 0)
        return;

    PVOID pData = ManualMapAllocator::Instance().allocateZeroed(g_cbTlsTotal);
    if (!pData)
        return;

    // 拷贝 TLS 数据模板（含 magic static 的初始化 guard 等初始数据），
    // 并清零 SizeOfZeroFill 部分（allocateZeroed 已保证）。
    if (g_pTlsTemplate && g_cbTlsTemplate > 0)
        memcpy(pData, g_pTlsTemplate, g_cbTlsTemplate);

    // 先设置槽，再调用 TLS 回调，使 __dyn_tls_init 能基于模板完成
    // thread_local 变量的动态初始化（把哨兵值 0x8000000000000000 替换为真值）。
    auto *record = MakeTlsRecord(TlsSource::Allocator, nullptr, pData, g_cbTlsTotal);
    if (!record)
    {
        ManualMapAllocator::Instance().deallocate(pData);
        return;
    }
    if (!PublishTlsRecord(record, true))return;

    // 调用 TLS 回调（DLL_THREAD_ATTACH），完成当前线程的 thread_local 动态初始化
    if (g_pTlsCallbacks)
    {
        __try
        {
            for (PIMAGE_TLS_CALLBACK *cb = g_pTlsCallbacks; cb && *cb; ++cb)
            {
                (*cb)(g_hModule, DLL_THREAD_ATTACH, nullptr);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }
}

static uintptr_t g_ModuleBase = 0;
static uintptr_t g_DllBase = 0;

// ── Session authentication token (F03) ──
// Cached from the shared mapping on first open.  The injector writes a fresh
// random token at creation; the DLL only honors unload/state transitions from
// a mapping carrying this exact token, so a forged/foreign mapping cannot
// trigger a spurious unload or keep cleanup pinned.
static volatile uint64_t g_SessionToken = 0;
static volatile LONG g_HasSessionToken = 0;

bool g_ReadyForFeatures = false;

static void *ImGui_Alloc(size_t sz, void *)
{
    return ManualMapAllocator::Instance().allocate(sz);
}

static void ImGui_Free(void *ptr, void *)
{
    if (ptr)
        ManualMapAllocator::Instance().deallocate(ptr);
}

// Init and unload views are owned by their respective thread locals.
static volatile LONG g_IsUnloading = 0;

static BOOL IsUnloading()
{
    return InterlockedCompareExchange(&g_IsUnloading, 0, 0) != 0;
}

using Present_t = HRESULT(WINAPI *)(IDXGISwapChain *, UINT, UINT);
using ResizeBuffers_t = HRESULT(WINAPI *)(IDXGISwapChain *, UINT, UINT, UINT,
                                          DXGI_FORMAT, UINT);

static Present_t g_OriginalPresent = nullptr;
static ResizeBuffers_t g_OriginalResizeBuffers = nullptr;
static void *g_pPresentTarget = nullptr;
static void *g_pPresentTrampoline = nullptr;
static bool g_VTableHooked = false;
static void **g_pOriginalVTable = nullptr;
static void **g_pNewVTable = nullptr;
static IDXGISwapChain *g_pHookedSwapChain = nullptr;
// Serializes only our graphics state; no lock is held while forwarding host calls.
static SRWLOCK g_GraphicsAccess = SRWLOCK_INIT;
static volatile LONG g_InPresent = 0;

struct RetainedVTable
{
    RetainedVTable *next;
    IDXGISwapChain *object;
    ResizeBuffers_t resize;
    // Must cover the full DXGI swap-chain interface, not just the 20 methods of
    // IDXGISwapChain. IDXGISwapChain1 adds GetHwnd(20)/Present1(22)/… and
    // IDXGISwapChain2/3/4 add SetMaximumFrameLatency(28), ResizeBuffers1(36),
    // SetHDRMetaData(37), … . With only 20 slots, a call past index 19 (e.g.
    // GetHwnd on focus loss) read past the heap block and jumped into arbitrary
    // code — the focus in/out crash at [Kyrillos]+0xB7F54.
    void *slots[64];
};

static RetainedVTable *g_RetainedVTables = nullptr; // Published tables/pins retained; not cleanup authority.
static void *g_pPresentAddrCache = nullptr;

static bool g_ImGuiInit = false;
static ID3D11Device *g_pd3dDevice = nullptr;
static ID3D11DeviceContext *g_pd3dDeviceContext = nullptr;

static HWND g_hFrameWnd = nullptr;
static HWND g_hCoreContentWnd = nullptr;
static HWND g_hSwapchainWnd = nullptr;
static ImVec2 g_BackBufferSize = ImVec2(0.0f, 0.0f);

static HANDLE g_hInitThread = nullptr;

static LONG RectArea(const RECT &r) noexcept
{
    return (r.right - r.left) * (r.bottom - r.top);
}

static BOOL CALLBACK FindFrameWindowProc(HWND hWnd, LPARAM lp)
{
    WCHAR cls[128];
    if (!GetClassNameW(hWnd, cls, 128))
        return TRUE;
    if (wcscmp(cls, L"ApplicationFrameWindow") != 0)
        return TRUE;

    RECT r;
    if (!GetWindowRect(hWnd, &r))
        return TRUE;
    LONG area = RectArea(r);
    if (area < 10000)
        return TRUE;

    WCHAR title[256];
    GetWindowTextW(hWnd, title, 255);
    if (wcsstr(title, L"Modern Combat 5") == nullptr &&
        wcsstr(title, L"Modern Combat") == nullptr)
        return TRUE;

    auto *result = reinterpret_cast<HWND *>(lp);
    if (*result == nullptr)
    {
        *result = hWnd;
        return TRUE;
    }

    RECT existing;
    if (GetWindowRect(*result, &existing))
    {
        if (area > RectArea(existing))
            *result = hWnd;
    }
    return TRUE;
}

// ── Safe EnumWindows ───────────────────────────────────────────────────
// EnumWindows is a USER32 import.  Manual-mapped DLLs do NOT trigger the
// UWP game process to load user32.dll, so the static IAT slot for it can be
// NULL (call 0 -> RIP=0).  Resolve the function dynamically at call time,
// loading user32.dll into the game process on first use, and degrade safely
// if it is unavailable instead of dereferencing a zero IAT slot.
static BOOL SafeEnumWindows(WNDENUMPROC proc, LPARAM lp)
{
    using EnumWindows_t = BOOL(WINAPI *)(WNDENUMPROC, LPARAM);
    static EnumWindows_t pFn = nullptr;
    static bool tried = false;
    if (!tried)
    {
        tried = true;
        HMODULE h = GetModuleHandleA("user32.dll");
        if (!h)
            h = LoadLibraryA("user32.dll");
        if (h)
            pFn = reinterpret_cast<EnumWindows_t>(GetProcAddress(h, "EnumWindows"));
    }
    if (!pFn)
        return FALSE;
    return pFn(proc, lp);
}

static HWND FindGameFrameWindow()
{
    HWND result = nullptr;
    SafeEnumWindows(FindFrameWindowProc, reinterpret_cast<LPARAM>(&result));
    if (result)
        return result;

    struct
    {
        HWND best = nullptr;
        LONG bestArea = 0;
    } ctx;

    SafeEnumWindows(
        [](HWND hWnd, LPARAM lp) -> BOOL
        {
            auto *c = reinterpret_cast<decltype(ctx) *>(lp);
            WCHAR cls[128];
            if (!GetClassNameW(hWnd, cls, 128) ||
                wcscmp(cls, L"ApplicationFrameWindow") != 0)
                return TRUE;
            RECT r;
            if (GetWindowRect(hWnd, &r))
            {
                LONG area = RectArea(r);
                if (area > c->bestArea)
                {
                    c->best = hWnd;
                    c->bestArea = area;
                }
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));

    return ctx.best;
}

static HWND FindBestMatchWindow(HWND hRoot, float bbW, float bbH)
{
    HWND best = nullptr;
    float bestDiff = 1e18f;

    HWND queue[512];
    int head = 0, tail = 0;
    queue[tail++] = hRoot;

    while (head < tail && tail < 512)
    {
        HWND hParent = queue[head++];
        HWND hChild = FindWindowExW(hParent, nullptr, nullptr, nullptr);
        while (hChild)
        {
            RECT cr;
            if (GetClientRect(hChild, &cr))
            {
                float cw = static_cast<float>(cr.right - cr.left);
                float ch = static_cast<float>(cr.bottom - cr.top);
                if (const UINT dpi = GetDpiForWindow(hChild); dpi > 0)
                {
                    const float scale = dpi / 96.0f;
                    cw *= scale;
                    ch *= scale;
                }

                if (cw > 100.0f && ch > 100.0f)
                {
                    float diff = fabsf(cw - bbW) + fabsf(ch - bbH);
                    if (diff < bestDiff)
                    {
                        best = hChild;
                        bestDiff = diff;
                    }
                }
            }
            if (tail < 512)
                queue[tail++] = hChild;
            hChild = FindWindowExW(hParent, hChild, nullptr, nullptr);
        }
    }
    return best;
}

static void UpdateInput()
{
    ImGuiIO &io = ImGui::GetIO();

    NativeMenuInput::Drain(io, menuVisible);

    MenuInputGate::SetMenuVisible(menuVisible);

    // ── Indicators edit-mode hotkey (shared memory, like Respawn) ────────
    // NativeMenuInput publishes the edges. Consume their shared sequence:
    // any change since the last read toggles edit mode (drag the chip grid).
    __try
    {
        if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        {
            static LONG lastIndEditSeq = 0;
            const LONG seq = static_cast<LONG>(ms->indicatorEditKeySeq);
            if (seq != lastIndEditSeq)
            {
                lastIndEditSeq = seq;
                Indicators::ToggleEditMode();
                char dbg[64];
                wsprintfA(dbg, "seq=%d vk=%d", (int) seq,
                          (int) ms->indicatorEditKeyVk);
                DllLogger::Log("IndEdit", dbg);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }

    if (menuVisible)
    {
        if (ImGui::IsMouseDragging(0))
        {
            io.WantCaptureMouse = true;
            g_ImGuiHasFocus = true;
            g_TargetAlpha = g_FocusedAlpha;
        } else
        {
            const bool wasFocused = g_ImGuiHasFocus;
            g_ImGuiHasFocus = io.WantCaptureMouse &&
                              (ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) ||
                               ImGui::IsAnyItemActive());
            if (g_ImGuiHasFocus != wasFocused)
                g_TargetAlpha = g_ImGuiHasFocus ? g_FocusedAlpha : g_UnfocusedAlpha;
        }
    } else
    {
        g_ImGuiHasFocus = false;
        g_TargetAlpha = g_UnfocusedAlpha;
    }

    static LARGE_INTEGER s_freq = {0};
    static LARGE_INTEGER s_last = {0};
    if (s_freq.QuadPart == 0)
    {
        QueryPerformanceFrequency(&s_freq);
        QueryPerformanceCounter(&s_last);
    }
    LARGE_INTEGER s_now;
    QueryPerformanceCounter(&s_now);
    io.DeltaTime = static_cast<float>(s_now.QuadPart - s_last.QuadPart) /
                   static_cast<float>(s_freq.QuadPart);
    s_last = s_now;
}

static void UpdateWindowTransparency()
{
    if (fabs(g_WindowAlpha - g_TargetAlpha) > 0.001f)
    {
        g_WindowAlpha += (g_TargetAlpha - g_WindowAlpha) * g_AlphaTransitionSpeed *
                ImGui::GetIO().DeltaTime;
        g_WindowAlpha = fmaxf(0.0f, fminf(1.0f, g_WindowAlpha));
        ImGui::GetStyle().Alpha = g_WindowAlpha;
    }
}

static void *SafeReadPresentFromVTable(IDXGISwapChain *pSC)
{
    __try
    {
        void **vt = *reinterpret_cast<void ***>(pSC);
        return vt[8];
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}

static void *GetPresentAddrFromDxgiModule()
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"TempD3D11_V8";
    RegisterClassExW(&wc);
    const HWND hWnd = CreateWindowExW(
        0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
        CW_USEDEFAULT, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hWnd)
    {
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return nullptr;
    }
    ID3D11Device *pD = nullptr;
    ID3D11DeviceContext *pC = nullptr;
    D3D_FEATURE_LEVEL fl;
    // Use WARP exclusively to avoid GPU kernel driver races with
    // the game's D3D11 device during UWP startup.  WARP is a pure
    // software rasterizer — no GPU contention.  Present's vtable
    // layout is identical across driver types.
    // Retry up to 10 times with increasing delays (WARP load is lazy
    // and may need a few tries on first access).
    HRESULT hr = E_FAIL;
    for (int attempt = 0; attempt < 10; ++attempt)
    {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr,
                               0, D3D11_SDK_VERSION, &pD, &fl, &pC);
        if (SUCCEEDED(hr))
            break;
        Sleep(static_cast<DWORD>(300 + attempt * 200));
    }
    if (FAILED(hr))
    {
        DestroyWindow(hWnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return nullptr;
    }
    IDXGIDevice *pDX = nullptr;
    pD->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&pDX));
    IDXGIAdapter *pA = nullptr;
    pDX->GetAdapter(&pA);
    pDX->Release();
    IDXGIFactory2 *pF = nullptr;
    pA->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(&pF));
    pA->Release();
    if (!pF)
    {
        pC->Release();
        pD->Release();
        DestroyWindow(hWnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return nullptr;
    }
    DXGI_SWAP_CHAIN_DESC1 d = {};
    d.Width = 1;
    d.Height = 1;
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.Scaling = DXGI_SCALING_NONE;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1 *pS1 = nullptr;
    pF->CreateSwapChainForHwnd(pD, hWnd, &d, nullptr, nullptr, &pS1);
    pF->Release();
    void *result = nullptr;
    if (pS1)
    {
        IDXGISwapChain *pSC = nullptr;
        pS1->QueryInterface(__uuidof(IDXGISwapChain),
                            reinterpret_cast<void **>(&pSC));
        if (pSC)
        {
            result = SafeReadPresentFromVTable(pSC);
            pSC->Release();
        }
        pS1->Release();
    }
    pC->Release();
    pD->Release();
    DestroyWindow(hWnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return result;
}

static bool DetourAttach(void *target, void *detour, void **original)
{
    return RetainedNativeDetour::Attach(target, detour, original);
}

static bool DetourDetach(void *target, void *trampoline)
{
    if (!target || !trampoline)return false;
    return RetainedNativeDetour::Disable(target);
}

struct D3D11State
{
    UINT numVPs;
    D3D11_VIEWPORT vps[16];
    ID3D11RenderTargetView *rtvs[8];
    ID3D11DepthStencilView *dsv;
    UINT numRTVs;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11BlendState *bs;
    FLOAT bf[4];
    UINT sm;
    ID3D11DepthStencilState *dss;
    UINT sr;
    ID3D11RasterizerState *rs;
    ID3D11SamplerState *psSamp;
    ID3D11ShaderResourceView *psSRV;
    ID3D11InputLayout *il;
    ID3D11Buffer *vb;
    UINT vbStride;
    UINT vbOffset;
    ID3D11Buffer *ib;
    DXGI_FORMAT ibFmt;
    UINT ibOffset;
    D3D11_PRIMITIVE_TOPOLOGY topo;
};

static bool SaveFullState(ID3D11DeviceContext *ctx, D3D11State &s)
{
    __try
    {
        s.numVPs = 16;
        ctx->RSGetViewports(&s.numVPs, s.vps);
        s.numRTVs = 8;
        ctx->OMGetRenderTargets(8, s.rtvs, &s.dsv);
        ctx->VSGetShader(&s.vs, nullptr, nullptr);
        ctx->PSGetShader(&s.ps, nullptr, nullptr);
        ctx->OMGetBlendState(&s.bs, s.bf, &s.sm);
        ctx->OMGetDepthStencilState(&s.dss, &s.sr);
        ctx->RSGetState(&s.rs);
        ctx->PSGetSamplers(0, 1, &s.psSamp);
        ctx->PSGetShaderResources(0, 1, &s.psSRV);
        ctx->IAGetInputLayout(&s.il);
        ctx->IAGetVertexBuffers(0, 1, &s.vb, &s.vbStride, &s.vbOffset);
        ctx->IAGetIndexBuffer(&s.ib, &s.ibFmt, &s.ibOffset);
        ctx->IAGetPrimitiveTopology(&s.topo);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static bool RestoreFullState(ID3D11DeviceContext *ctx, const D3D11State &s)
{
    __try
    {
        ctx->RSSetViewports(s.numVPs, s.vps);
        ctx->OMSetRenderTargets(s.numRTVs, s.rtvs, s.dsv);
        ctx->VSSetShader(s.vs, nullptr, 0);
        ctx->PSSetShader(s.ps, nullptr, 0);
        ctx->OMSetBlendState(s.bs, s.bf, s.sm);
        ctx->OMSetDepthStencilState(s.dss, s.sr);
        ctx->RSSetState(s.rs);
        ctx->PSSetSamplers(0, 1, &s.psSamp);
        ctx->PSSetShaderResources(0, 1, &s.psSRV);
        ctx->IASetInputLayout(s.il);
        ctx->IASetVertexBuffers(0, 1, &s.vb, &s.vbStride, &s.vbOffset);
        ctx->IASetIndexBuffer(s.ib, s.ibFmt, s.ibOffset);
        ctx->IASetPrimitiveTopology(s.topo);
        for (UINT i = 0; i < s.numRTVs; i++)
        {
            if (s.rtvs[i])
                s.rtvs[i]->Release();
        }
        if (s.dsv)
            s.dsv->Release();
        if (s.vs)
            s.vs->Release();
        if (s.ps)
            s.ps->Release();
        if (s.bs)
            s.bs->Release();
        if (s.dss)
            s.dss->Release();
        if (s.rs)
            s.rs->Release();
        if (s.psSamp)
            s.psSamp->Release();
        if (s.psSRV)
            s.psSRV->Release();
        if (s.il)
            s.il->Release();
        if (s.vb)
            s.vb->Release();
        if (s.ib)
            s.ib->Release();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static bool DoLoadLanguage()
{
    __try
    {
        const char *detected = Language::DetectSystemLanguage();
        return Language::Instance().Load(detected);
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static bool SafeLoadLanguage()
{
    __try
    {
        return DoLoadLanguage();
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static bool SafeInitMenu()
{
    __try
    {
        UIMenu::Initialize();
        SafeLoadLanguage();
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        __try
        {
            ImGui::GetIO().Fonts->AddFontDefault();
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        return false;
    }
    return true;
}

static HRESULT WINAPI HookedResizeBuffers(IDXGISwapChain *pSC, UINT bc, UINT w,
                                          UINT h, DXGI_FORMAT fmt, UINT fl)
{
    EnsureTlsForCurrentThread();
    InterlockedIncrement(&g_InPresent);
    __try
    {
        ResizeBuffers_t original = nullptr;
        AcquireSRWLockExclusive(&g_GraphicsAccess);
        __try
        {
            original = g_OriginalResizeBuffers;
            for (auto *r = g_RetainedVTables; r; r = r->next)
                if (r->object == pSC)
                {
                    original = r->resize;
                    break;
                }
            if (!IsUnloading() && g_ImGuiInit && pSC == g_pHookedSwapChain)
            {
                __try
                {
                    ImGui_ImplDX11_InvalidateDeviceObjects();
                } __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    g_ImGuiInit = false;
                }
            }
        } __finally
        {
            ReleaseSRWLockExclusive(&g_GraphicsAccess);
        }
        const HRESULT hr = original(pSC, bc, w, h, fmt, fl);
        AcquireSRWLockExclusive(&g_GraphicsAccess);
        __try
        {
            if (FAILED(hr) && !IsUnloading())g_ImGuiInit = false;
        } __finally
        {
            ReleaseSRWLockExclusive(&g_GraphicsAccess);
        }
        return hr;
    } __finally
    {
        InterlockedDecrement(&g_InPresent);
    }
}

static void SafeRenderMenu()
{
    __try
    {
        Chams::OnGraphics(g_pd3dDeviceContext);
        EspScene::OnGraphics(g_pd3dDeviceContext);
        EspPreview::OnGraphics(g_pd3dDeviceContext);
        CorePropertiesModifier::OnGraphics(g_pd3dDevice);
        // The DLL renders its own ImGui overlay.  Still sync
        // the shared-memory state in (so the injector's config.ini restore applies),
        // render the overlay (user edits global variables), then push the state back
        // out (so the injector persists edits to config.ini).
        UIMenu::SyncFromSharedMenu();
        UIMenu::Render();
        Indicators::Render();
        UIMenu::PushGlobalToShared();
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

static bool SafeGetBackBufferSize(IDXGISwapChain *pSC, UINT &outWidth,
                                  UINT &outHeight)
{
    __try
    {
        ID3D11Texture2D *pBB = nullptr;
        HRESULT hr = pSC->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                    reinterpret_cast<void **>(&pBB));
        if (SUCCEEDED(hr) && pBB)
        {
            D3D11_TEXTURE2D_DESC desc;
            pBB->GetDesc(&desc);
            outWidth = desc.Width;
            outHeight = desc.Height;
            pBB->Release();
            return (outWidth > 0 && outHeight > 0);
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static ImGuiContext *g_pOwnedImGuiContext = nullptr;

static bool SafeTryInitImGui(IDXGISwapChain *pSC, UINT width, UINT height)
{
    // Once per initialization attempt; no enumeration or heavy scan in Present.
    const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
    if (!Encrypto::AntiDebugger::AllowsOwnOperation(observed))
    {
        DllLogger::Log("DLL:ADMISSION", "confirmed attachment; new graphics initialization denied");
        return false;
    }
    Encrypto::AntiDebugger::LogObservation("DLL graphics initialization", observed);
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    ImGuiContext *candidate = nullptr, *previous = ImGui::GetCurrentContext();
    bool backend = false, committed = false;
    __try
    {
        __try
        {
            ImGui::SetAllocatorFunctions(ImGui_Alloc, ImGui_Free, nullptr);
            if (FAILED(pSC->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void **>(&device))) || !device)
                return
                        false;
            device->GetImmediateContext(&context);
            if (!context)return false;
            if (g_pOwnedImGuiContext && g_pd3dDevice && g_pd3dDevice != device)
            {
                ImGuiContext *old = g_pOwnedImGuiContext;
                ImGui::SetCurrentContext(old);
                if (ImGui::GetIO().BackendRendererUserData)ImGui_ImplDX11_Shutdown();
                ImGui::DestroyContext(old);
                UIMenu::ReleaseFontRanges(old);
                g_pOwnedImGuiContext = nullptr;
                g_ImGuiInit = false;
                if (previous == old)previous = nullptr;
                if (g_pd3dDeviceContext)
                {
                    g_pd3dDeviceContext->Release();
                    g_pd3dDeviceContext = nullptr;
                }
                g_pd3dDevice->Release();
                g_pd3dDevice = nullptr;
                ImGui::SetCurrentContext(previous);
            }
            if (g_pOwnedImGuiContext && g_pd3dDevice && g_pd3dDeviceContext)
            {
                ImGui::SetCurrentContext(g_pOwnedImGuiContext);
                if (!ImGui_ImplDX11_CreateDeviceObjects())return false;
                g_ImGuiInit = true;
                return true;
            }
            candidate = ImGui::CreateContext();
            if (!candidate)return false;
            ImGuiIO &io = ImGui::GetIO();
            io.IniFilename = nullptr;
#ifdef NDEBUG
            io.LogFilename = nullptr;
#endif
            io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
            ImGui::StyleColorsDark();
            if (!ImGui_ImplDX11_Init(device, context))return false;
            backend = true;
            if (!SafeInitMenu())return false;
            g_pd3dDevice = device;
            g_pd3dDeviceContext = context;
            g_pOwnedImGuiContext = candidate;
            g_ImGuiInit = true;
            committed = true;
            SpeedHack::Install();
            Chams::OnGraphics(g_pd3dDeviceContext);
            EspScene::OnGraphics(g_pd3dDeviceContext);
            EspPreview::OnGraphics(g_pd3dDeviceContext);
            g_ReadyForFeatures = true;
            return true;
        } __finally
        {
            if (!committed)
            {
                if (candidate)
                {
                    ImGui::SetCurrentContext(candidate);
                    if (backend || ImGui::GetIO().BackendRendererUserData)ImGui_ImplDX11_Shutdown();
                    ImGui::DestroyContext(candidate);
                    UIMenu::ReleaseFontRanges(candidate);
                    ImGui::SetCurrentContext(previous);
                }
                if (context)context->Release();
                if (device)device->Release();
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// ImGui normally submits the viewport foreground list after every window.
// Put feature/HUD overlays before the internal UI instead, keeping the UI's
// root/child/popup/tooltip order intact. Reordering calls alone cannot do this.
static void KeepInternalMenuOnTop(ImDrawData *data)
{
    if (!data || !data->Valid ||
        data->CmdListsCount < 2)
        return;
    bool hasMenu = false;
    for (int i = 0; i < data->CmdListsCount; ++i)
    {
        const ImDrawList *list = data->CmdLists[i];
        const char *owner = list ? list->_OwnerName : nullptr;
        if (owner && (strstr(owner, "###KyrillosInternalMenu") ||
                      strcmp(owner, "##LoadingOverlay") == 0))
        {
            hasMenu = true;
            break;
        }
    }
    if (!hasMenu)
        return;

    // These owners are the background/foreground lists and the noninteractive
    // HUD window used by this renderer. Keep their original relative order.
    int overlayEnd = 0;
    for (int i = 0; i < data->CmdListsCount; ++i)
    {
        ImDrawList *list = data->CmdLists[i];
        const char *owner = list ? list->_OwnerName : nullptr;
        if (!owner || (strcmp(owner, "##Background") != 0 &&
                       strcmp(owner, "##Foreground") != 0 &&
                       strcmp(owner, "##Indicators") != 0))
            continue;
        for (int j = i; j > overlayEnd; --j)
            data->CmdLists[j] = data->CmdLists[j - 1];
        data->CmdLists[overlayEnd++] = list;
    }
}

static bool SafeRenderImGuiFrame(IDXGISwapChain *pSC)
{
    __try
    {
        ID3D11Texture2D *pBB = nullptr;
        ID3D11RenderTargetView *rtv = nullptr;
        if (SUCCEEDED(pSC->GetBuffer(0, __uuidof(ID3D11Texture2D),
            reinterpret_cast<void **>(&pBB))) &&
            pBB)
        {
            g_pd3dDevice->CreateRenderTargetView(pBB, nullptr, &rtv);
            pBB->Release();
        }

        if (rtv)
        {
            D3D11State saved = {};
            if (SaveFullState(g_pd3dDeviceContext, saved))
            {
                // Composite captured Chams after world rendering, before ImGui.
                Chams::Composite(g_pd3dDeviceContext, rtv);
                ImGui::GetIO().DisplaySize = g_BackBufferSize;
                UpdateInput();
                UpdateWindowTransparency();
                ImGui_ImplDX11_NewFrame();
                ImGui::NewFrame();
                SafeRenderMenu();
                // Includes the title-bar close button in this same frame.
                MenuInputGate::SetMenuVisible(menuVisible);
                ImGui::Render();
                KeepInternalMenuOnTop(ImGui::GetDrawData());

                g_pd3dDeviceContext->OMSetRenderTargets(1, &rtv, nullptr);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

                RestoreFullState(g_pd3dDeviceContext, saved);
            }
            rtv->Release();
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

static HRESULT ForwardOriginalPresent(IDXGISwapChain *pSC, UINT si, UINT fl)
{
    void *retained = InterlockedCompareExchangePointer(&g_pPresentTrampoline, nullptr, nullptr);
    const auto original = retained ? reinterpret_cast<Present_t>(retained) : g_OriginalPresent;
    return original(pSC, si, fl);
}

static HRESULT WINAPI HookedPresentBody(IDXGISwapChain *pSC, const UINT si,
                                        const UINT fl)
{
    EnsureTlsForCurrentThread();

    if (IsUnloading() || (g_pHookedSwapChain && pSC != g_pHookedSwapChain))
    {
        return S_OK;
    }

    UINT bbWidth = 0, bbHeight = 0;
    if (!SafeGetBackBufferSize(pSC, bbWidth, bbHeight))
    {
        return S_OK;
    }

    g_BackBufferSize =
            ImVec2(static_cast<float>(bbWidth), static_cast<float>(bbHeight));

    if (!g_ImGuiInit)
    {
        SafeTryInitImGui(pSC, bbWidth, bbHeight);
    }

    if (!g_hFrameWnd)
        g_hFrameWnd = FindGameFrameWindow();
    if (!g_hSwapchainWnd)
    {
        DXGI_SWAP_CHAIN_DESC sd;
        if (SUCCEEDED(pSC->GetDesc(&sd)))
            g_hSwapchainWnd = sd.OutputWindow;
    }
    if (g_hFrameWnd && g_BackBufferSize.x > 0.0f)
    {
        static ImVec2 lastBB{};
        if (fabsf(g_BackBufferSize.x - lastBB.x) > 1.0f ||
            fabsf(g_BackBufferSize.y - lastBB.y) > 1.0f)
        {
            lastBB = g_BackBufferSize;
            const HWND best = FindBestMatchWindow(g_hFrameWnd, g_BackBufferSize.x,
                                                  g_BackBufferSize.y);
            if (best && IsWindow(best))
                g_hCoreContentWnd = best;
        }
    }

    if (g_ImGuiInit)
    {
        SafeRenderImGuiFrame(pSC);
    }

    return S_OK;
}

static HRESULT WINAPI HookedPresent_Final(IDXGISwapChain *pSC, UINT si, UINT fl)
{
    InterlockedIncrement(&g_InPresent);
    __try
    {
        AcquireSRWLockExclusive(&g_GraphicsAccess);
        __try
        {
            HookedPresentBody(pSC, si, fl);
        } __finally
        {
            ReleaseSRWLockExclusive(&g_GraphicsAccess);
        }
        return ForwardOriginalPresent(pSC, si, fl);
    } __finally
    {
        InterlockedDecrement(&g_InPresent);
    }
}

static HRESULT WINAPI HookedPresent_Init(IDXGISwapChain *pSC, UINT si, UINT fl)
{
    EnsureTlsForCurrentThread();
    InterlockedIncrement(&g_InPresent);
    __try
    {
        AcquireSRWLockExclusive(&g_GraphicsAccess);
        __try
        {
            __try
            {
                if (!IsUnloading() && (!g_VTableHooked || g_pHookedSwapChain != pSC))
                {
                    if (g_VTableHooked && g_pHookedSwapChain && g_pOriginalVTable)
                    {
                        // Stop old scanner readers/repair before restoring the object's entry.
                        // The retained COM pin covers the saved object throughout this sequence.
                        ProcessWatcher::SetHookContext(ProcessWatcher::HookContext{});
                        InterlockedExchangePointer(reinterpret_cast<void *volatile *>(g_pHookedSwapChain),
                                                   g_pOriginalVTable);
                        g_VTableHooked = false;
                        g_pHookedSwapChain = nullptr;
                        g_pOriginalVTable = nullptr;
                        g_pNewVTable = nullptr;
                    }
                    auto *candidate = static_cast<RetainedVTable *>(HeapAlloc(
                        GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(RetainedVTable)));
                    if (candidate)
                    {
                        bool referenced = false, published = false;
                        __try
                        {
                            void **origVT = *reinterpret_cast<void ***>(pSC);
                            memcpy(candidate->slots, origVT, sizeof(candidate->slots));
                            pSC->AddRef();
                            referenced = true;
                            candidate->object = pSC;
                            candidate->resize = reinterpret_cast<ResizeBuffers_t>(origVT[13]);
                            g_OriginalPresent = reinterpret_cast<Present_t>(origVT[8]);
                            g_OriginalResizeBuffers = candidate->resize;
                            candidate->slots[8] = reinterpret_cast<void *>(HookedPresent_Final);
                            candidate->slots[13] = reinterpret_cast<void *>(HookedResizeBuffers);
                            candidate->next = g_RetainedVTables;
                            g_RetainedVTables = candidate;
                            InterlockedExchangePointer(reinterpret_cast<void *volatile *>(pSC), candidate->slots);
                            published = true;
                            g_pOriginalVTable = origVT;
                            g_pNewVTable = candidate->slots;
                            g_pHookedSwapChain = pSC;
                            g_VTableHooked = true;
                            ProcessWatcher::HookContext hc{};
                            hc.hookedSwapChain = pSC;
                            hc.originalVTable = origVT;
                            hc.newVTable = candidate->slots;
                            hc.expectedPresent = reinterpret_cast<void *>(HookedPresent_Final);
                            hc.expectedResizeBuffers = reinterpret_cast<void *>(HookedResizeBuffers);
                            ProcessWatcher::SetHookContext(hc);
                        } __finally
                        {
                            if (!published)
                            {
                                if (g_RetainedVTables == candidate)g_RetainedVTables = candidate->next;
                                if (referenced)pSC->Release();
                                HeapFree(GetProcessHeap(), 0, candidate);
                            }
                        }
                    }
                }
                if (g_VTableHooked)
                {
                    void *target = InterlockedCompareExchangePointer(&g_pPresentTarget, nullptr, nullptr);
                    void *tramp = InterlockedCompareExchangePointer(&g_pPresentTrampoline, nullptr, nullptr);
                    if (target && tramp && DetourDetach(target, tramp))
                        InterlockedCompareExchangePointer(&g_pPresentTarget, nullptr, target);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                DllLogger::Log("DLL:GRAPHICS", "vtable installation failed; retained publication not reclaimed");
            }
        } __finally
        {
            ReleaseSRWLockExclusive(&g_GraphicsAccess);
        }
        return ForwardOriginalPresent(pSC, si, fl);
    } __finally
    {
        InterlockedDecrement(&g_InPresent);
    }
}

static bool CancelInitThread()
{
    InterlockedExchange(&g_IsUnloading, 1);
    if (g_hInitThread)
    {
        const DWORD wait = WaitForSingleObject(g_hInitThread, 3000);
        if (wait != WAIT_OBJECT_0)
        {
            const DWORD error = wait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT;
            SetLastError(error);
            return false;
        }
        CloseHandle(g_hInitThread);
        g_hInitThread = nullptr;
    }
    return true;
}

static bool InstallHooks()
{
    __try
    {
        if (IsUnloading())
            return false;
        void *addr = g_pPresentAddrCache;
        if (!addr)
            return false;
        InterlockedExchangePointer(&g_pPresentTarget, addr);
        if (!DetourAttach(addr, HookedPresent_Init, &g_pPresentTrampoline))
            return false;

        if (IsUnloading())
        {
            void *target = InterlockedCompareExchangePointer(&g_pPresentTarget, nullptr, nullptr);
            void *tramp = InterlockedCompareExchangePointer(&g_pPresentTrampoline, nullptr, nullptr);
            if (target && tramp && DetourDetach(target, tramp))
                InterlockedCompareExchangePointer(&g_pPresentTarget, nullptr, target);
            return false;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// opt #2 — exponential backoff replaces Sleep(3000)
static DWORD WINAPI InitThread(LPVOID)
{
    DllLogger::Log("DLL:INIT", "InitThread ENTER");

    // ── Immediate anti-debug / TLS setup ─────────────────────────────
    EnsureTlsForCurrentThread();

    // ── Wait for section protection to finish before touching code ─
    // ManualMapDll runs VirtualProtectEx on all our sections AFTER
    // DllMain returns.  Accessing those pages during the protection
    // switch → 0xc0000005.  The Injector signals completion via
    // SharedData::sectionProtectionDone.
    {
        HANDLE hMap = nullptr;
        for (int i = 0; i < 600 && !IsUnloading(); ++i)
        {
            hMap = OpenFileMappingA(FILE_MAP_READ, FALSE,
                                    EncStr("Local\\KyrillosMemory"));
            if (hMap)
                break;
            Sleep(50);
        }
        DllLogger::Log("DLL:INIT", "InitThread got shm handle");
        if (hMap)
        {
            auto *pSh = static_cast<SharedData *>(
                MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(SharedData)));
            if (!pSh)
            {
                DllLogger::Log("DLL:INIT", "MapViewOfFile FAILED");
                DllLogger::LogAddr("DLL:INIT", "  GetLastError=", GetLastError(), "");
            } else
            {
                DllLogger::Log("DLL:INIT", "InitThread mapped shm");
                // ── Cache the session token on first open (F03) ──
                // The injector generates this token at mapping creation; we trust only
                // state transitions from a mapping carrying this exact value.
                g_SessionToken = static_cast<uint64_t>(pSh->sessionToken);
                InterlockedExchange(&g_HasSessionToken, 1);
                DllLogger::Log("DLL:INIT", "session token cached");
                DllLogger::Log("DLL:INIT", "waiting for section protection signal...");
                for (int i = 0; i < 300 && !IsUnloading(); ++i)
                {
                    if (pSh->sectionProtectionDone)
                        break;
                    // NOTE: volatile read only — InterlockedCompareExchange
                    // performs a write cycle even when Compare==Exchange,
                    // which faults on FILE_MAP_READ views.
                    Sleep(100);
                }
                DllLogger::Log("DLL:INIT", "section protection signal received");
                UnmapViewOfFile(pSh); // Init no longer consumes this view
                pSh = nullptr;

                // ── Open menu shared memory ──
                if (UIMenu::InitMenuSharedMemory())
                {
                    DllLogger::Log("DLL:INIT", "menu shared memory opened");
                } else
                {
                    DllLogger::Log("DLL:INIT",
                                   "menu shared memory absent -> no persistence");
                }

                // ── Install logging channel BEFORE ProcessWatcher ──
                DllLogger::Install();

                // ── Install ProcessWatcher as early as possible ──
                // VEH covers all threads, including the render thread.
                // Placed after section protection is done so our code
                // pages are fully executable.
                ProcessWatcher::Install();

                // System compatibility modules own their private dispatch tables.
                // Do not force-load apphelp or rewrite its internal state.

                // ── Set up hook context for integrity scanner ──
                {
                    ProcessWatcher::HookContext hc = {};
                    // These are filled later by HookedPresent_Init, so
                    // we set expected function pointers now.  The swapchain
                    // and vtable pointers will be set after vtable hooking.
                    hc.expectedPresent = reinterpret_cast<void *>(HookedPresent_Final);
                    hc.expectedResizeBuffers =
                            reinterpret_cast<void *>(HookedResizeBuffers);
                    ProcessWatcher::SetHookContext(hc);
                }

                // ── Start integrity scanner (5s interval) ──
                ProcessWatcher::StartIntegrityScan(
                    g_DllBase, 0); // size=0 means use PE SizeOfImage
            }
            CloseHandle(hMap);
        }
    }

    DllLogger::Log("DLL:INIT", "InitThread entering __try");

    __try
    {
        DllLogger::Log("DLL:INIT", "InitThread in __try");
        if (HMODULE hGame = GetModuleHandleA(GAME_MODULE))
        {
            g_ModuleBase = reinterpret_cast<uintptr_t>(hGame);
        } else
        {
            g_ModuleBase = reinterpret_cast<uintptr_t>(GetModuleHandle(nullptr));
        }
        DllLogger::Log("DLL:INIT", "InitThread got module base");

        // Initialize all AOB-based feature offsets before any address resolution
        InitFeatureOffsets();
        if (!MenuInputGate::Initialize())
            menuVisible = false; // Do not expose a click-through menu after signature failure.
        if (!NativeMenuInput::Initialize())
            menuVisible = false;
        DllLogger::Log("DLL:INIT", "features initialized");
        DllLogger::LogAddr("DLL:INIT", "ModuleBase=0x", g_ModuleBase, "");

        // ── Register game-internal crash recovery patterns ─────────────────
        // AOB-based crash-site location + recovery lives in ProcessWatcher now
        // (no hardcoded RVAs scattered here).  Covers the weapon-overheat
        // null-dereference (sub_140203FE0) and any future game crash sites.
        ProcessWatcher::RegisterGameCrashPatterns(GAME_MODULE, g_ModuleBase);

        // Phase 1 — exponential backoff (instant first try, then increasing waits)
        {
            // On first injection / first boot, the Windows Shim Engine
            // (apphelp.dll) needs time to analyze our manual-mapped pages
            // and all their IAT targets.  Probing too soon causes the shim
            // to touch unmapped pages (EnumWindows → callback → 0xc0000005).
            // Subsequent injections succeed because the per-boot shim cache
            // survives across process instances.
            static const DWORD kBackoffMs[] = {500, 500, 800, 1000, 1200, 2000, 3000};
            static constexpr int kBackoffSteps =
                    sizeof(kBackoffMs) / sizeof(kBackoffMs[0]);
            bool found = false;

            for (int pass = 0; pass < kBackoffSteps && !IsUnloading() && !found;
                 ++pass)
            {
                if (kBackoffMs[pass] > 0)
                    Sleep(kBackoffMs[pass]);
                g_pPresentAddrCache = GetPresentAddrFromDxgiModule();
                if (g_pPresentAddrCache)
                    found = true;
            }

            // Phase 2 — legacy fallback: steady 100 ms polling
            for (int retry = kBackoffSteps; retry < 300 && !IsUnloading() && !found;
                 ++retry)
            {
                DllLogger::Log("DLL:INIT", "probing Present address...");
                g_pPresentAddrCache = GetPresentAddrFromDxgiModule();
                if (g_pPresentAddrCache)
                {
                    found = true;
                    DllLogger::LogAddr("DLL:INIT", "Present=0x",
                                       reinterpret_cast<uintptr_t>(g_pPresentAddrCache),
                                       "");
                }
                if (!found)
                    Sleep(100);
            }
        }

        if (!g_pPresentAddrCache)
        {
            DllLogger::Log("DLL:INIT", "no Present address after all retries");
        }

        // Install callbacks after address discovery.
        DllLogger::Log("DLL:INIT", "installing hooks");

        for (int i = 0; i < 300 && !IsUnloading(); ++i)
        {
            if (InstallHooks())
            {
                DllLogger::Log("DLL:INIT", "hooks installed");
                break;
            }
            Sleep(100);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        DllLogger::Log("DLL:INIT", "EXCEPTION in InitThread!");
    }

    // ═══════════════════════════════════════════════════════════════════
    //  PE 元数据缓存；保留映像元数据供诊断及生命周期检查使用
    // ═══════════════════════════════════════════════════════════════════
    {
        const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(g_DllBase);
        const auto *nt =
                reinterpret_cast<const IMAGE_NT_HEADERS *>(g_DllBase + dos->e_lfanew);
        const SIZE_T imageSize = nt->OptionalHeader.SizeOfImage;

        uintptr_t textVA = 0;
        SIZE_T textSize = 0;
        const auto *sec = IMAGE_FIRST_SECTION(nt);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            if (memcmp(sec[i].Name, ".text", 5) == 0)
            {
                textVA = g_DllBase + sec[i].VirtualAddress;
                textSize = sec[i].Misc.VirtualSize;
                break;
            }
        }

        ProcessWatcher::SetPeCache(g_DllBase, imageSize, textVA, textSize);
        DllLogger::Log("DLL:METADATA", "PE cache saved; image metadata retained");
    }

    DllLogger::Log("DLL:INIT", "InitThread exiting");
    return 0;
}

static void DisposeAndNotify()
{
    static LONG cleanupOnce = 0;
    if (InterlockedCompareExchange(&cleanupOnce, 1, 0) != 0)
        return;

    // Coordinator uses Win32/CRT-owned state, not this image's TLS template.
    // Do not manufacture a record that can only disappear after our return.
    if (!CancelInitThread())
    {
        InterlockedExchange(&cleanupOnce, 0);
        return;
    }

    // ── Stop the integrity scanner BEFORE touching the vtable ──
    // ScanHookHealth reads/writes g_HookCtx.newVTable and the swapchain vtable
    // every 5s; if it runs while we restore+free the vtable below, it hits a
    // use-after-free (mov [rdi+0x40],rcx with rdi already freed -> game crash,
    // and the injector then hangs waiting for our unload signal).
    if (!ProcessWatcher::StopIntegrityScan())
    {
        InterlockedExchange(&cleanupOnce, 0);
        return;
    }

    if (!Respawn::StopAndJoin() || !CustomFireRate::StopAndJoin())
    {
        InterlockedExchange(&cleanupOnce, 0);
        return;
    }

    // FlsFree can invoke callbacks on live fibers and permit index reuse.
    // No bulk slot/index reclamation is authorized by this cleanup path.
    if (InterlockedCompareExchange(&g_TlsRecords, 0, 0) != 0)
    {
        DllLogger::Log("DLL:TLS", "cleanup pending; published TLS records retained");
        SetLastError(ERROR_IO_INCOMPLETE);
        InterlockedExchange(&cleanupOnce, 0);
        return;
    }

    g_ReadyForFeatures = false;

    AcquireSRWLockExclusive(&g_GraphicsAccess);
    __try
    {
        if (g_VTableHooked && g_pHookedSwapChain && g_pOriginalVTable)
            InterlockedExchangePointer(reinterpret_cast<void *volatile *>(g_pHookedSwapChain), g_pOriginalVTable);
    } __finally
    {
        ReleaseSRWLockExclusive(&g_GraphicsAccess);
    }

    void *target = InterlockedCompareExchangePointer(&g_pPresentTarget, nullptr, nullptr);
    void *tramp = InterlockedCompareExchangePointer(&g_pPresentTrampoline, nullptr, nullptr);
    if (target && tramp && !DetourDetach(target, tramp))
    {
        InterlockedExchangePointer(&g_pPresentTarget, target);
        InterlockedExchangePointer(&g_pPresentTrampoline, tramp);
        DllLogger::Log("DLL:UNLOAD", "Present detach failed; cleanup retained for retry");
        InterlockedExchange(&cleanupOnce, 0);
        return;
    }

    const ULONGLONG callbackDeadline = GetTickCount64() + 3000;
    while (InterlockedCompareExchange(&g_InPresent, 0, 0) > 0)
    {
        if (GetTickCount64() >= callbackDeadline)
        {
            SetLastError(ERROR_TIMEOUT);
            DllLogger::Log("DLL:UNLOAD", "graphics callbacks pending; owners retained for retry");
            InterlockedExchange(&cleanupOnce, 0);
            return;
        }
        Sleep(1);
    }

    if (!Features::TryFeaturesShutdown())
    {
        DllLogger::Log("DLL:UNLOAD", "feature restore failed; no cleanup-complete notification");
        InterlockedExchange(&cleanupOnce, 0);
        return;
    }

    MenuInputGate::SetMenuVisible(false);
    if (!NativeMenuInput::TryShutdown())
    {
        DllLogger::Log("DLL:UNLOAD", "native input unsubscribe/delegate drain pending; image retained");
        InterlockedExchange(&cleanupOnce, 0);
        return;
    }
    if (!MenuInputGate::TryShutdown())
    {
        DllLogger::Log("DLL:UNLOAD", "input gate restore/drain pending; image retained");
        InterlockedExchange(&cleanupOnce, 0);
        return;
    }

    Memory::CleanupAllocations();

    AcquireSRWLockExclusive(&g_GraphicsAccess);
    __try
    {
        if (g_pOwnedImGuiContext)
        {
            __try
            {
                ImGui_ImplDX11_Shutdown();
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }

            __try
            {
                ImGui::GetIO().Fonts->Clear();
                ImGuiContext *destroyed = ImGui::GetCurrentContext();
                ImGui::DestroyContext(destroyed);
                UIMenu::ReleaseFontRanges(destroyed);
                g_pOwnedImGuiContext = nullptr;
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }

            g_ImGuiInit = false;
        }

        if (g_pd3dDeviceContext)
        {
            __try
            {
                g_pd3dDeviceContext->Release();
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            g_pd3dDeviceContext = nullptr;
        }
        if (g_pd3dDevice)
        {
            __try
            {
                g_pd3dDevice->Release();
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            g_pd3dDevice = nullptr;
        }

        // A cached published table may still be read after entry restoration.
        // Its process-heap record and owning COM pin remain retained.
        g_pNewVTable = nullptr;
        g_pOriginalVTable = nullptr;
        g_pHookedSwapChain = nullptr;
        g_VTableHooked = false;
        ProcessWatcher::SetHookContext(ProcessWatcher::HookContext{}); // Scanner joined; saved object use ended.
    } __finally
    {
        ReleaseSRWLockExclusive(&g_GraphicsAccess);
    }

    // ── Uninstall ProcessWatcher before freeing memory pool ──
    // (ProcessWatcher's pattern table uses ManualMapAllocator).  The integrity
    // scanner was already stopped at the top, before the vtable was restored.
    ProcessWatcher::Uninstall();

    // ── Revoke the dynamic unwind table before the image is released ──
    // Feature shutdown above may still unwind, but no DLL code runs past this
    // point; revoke now so the injector's subsequent VirtualFreeEx cannot leave a
    // dangling RUNTIME_FUNCTION table behind (F06).
    UnregisterExceptionTable();

    // ── Uninstall DllLogger (shared log mapping) ──
    DllLogger::Uninstall();

    // Free memory pool and dump stats (must be last — after all deallocs)
    ManualMapAllocator::Instance().shutdown();

    // Signal Injector that cleanup is complete (state≥3).
    // g_pShared is FILE_MAP_READ — we open a separate FILE_MAP_WRITE
    // view just for the notification write, then close it.
    {
        if (const HANDLE hSig = OpenFileMappingA(FILE_MAP_WRITE, FALSE,
                                                 EncStr("Local\\KyrillosMemory")))
        {
            auto *pSig = static_cast<SharedData *>(
                MapViewOfFile(hSig, FILE_MAP_WRITE, 0, 0, sizeof(SharedData)));
            if (pSig)
            {
                pSig->unloadRequested = 3;
                UnmapViewOfFile(pSig);
            }
            CloseHandle(hSig);
        }
    }
    // Release menu shared memory view.
    UIMenu::ShutdownMenuSharedMemory();
}

static DWORD WINAPI UnloadThread(LPVOID)
{
    HANDLE hUnloadMap = nullptr;
    SharedData *unloadView = nullptr;
    // Keep the coordinator outside the DLL TLS publication/exit pair.

    __try
    {
        for (;;)
        {
            hUnloadMap = OpenFileMappingA(FILE_MAP_READ, FALSE,
                                          EncStr("Local\\KyrillosMemory"));
            if (hUnloadMap)
                break;
            Sleep(100);
        }
        unloadView = static_cast<SharedData *>(
            MapViewOfFile(hUnloadMap, FILE_MAP_READ, 0, 0, sizeof(SharedData)));
        if (!unloadView)
        {
            CloseHandle(hUnloadMap);
            hUnloadMap = nullptr;
            return 0;
        }
        ULONGLONG nextProgressLog = 0;
        for (;;)
        {
            LONG req = 0;
            __try
            {
                req = unloadView->unloadRequested;
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                break;
            }
            // State 2 is an acknowledged, unfinished cleanup request. Continue it
            // without requiring another click or changing the state back to 1.
            if (req == 1 || req == 2)
            {
                // ── Session authentication (F03) ──
                // Only honor an unload request from the mapping we cached the token
                // from.  A forged/foreign mapping with a mismatched token must not be
                // able to trigger DisposeAndNotify() (which tears down hooks/features).
                if (InterlockedCompareExchange(&g_HasSessionToken, 0, 0) &&
                    static_cast<uint64_t>(unloadView->sessionToken) != g_SessionToken)
                {
                    DllLogger::Log("DLL:UNLOAD",
                                   "unload request rejected: session token mismatch");
                    // Treat as a spurious request; do not ack, do not dispose.  Keep
                    // listening so the real creator can still drive unload later.
                } else
                {
                    bool acknowledged = req == 2;
                    if (!acknowledged)
                    {
                        if (const HANDLE hAck =
                                OpenFileMappingA(FILE_MAP_WRITE, FALSE, EncStr("Local\\KyrillosMemory")))
                        {
                            auto *ack = static_cast<SharedData *>(MapViewOfFile(
                                hAck, FILE_MAP_WRITE, 0, 0, sizeof(SharedData)));
                            if (ack)
                            {
                                const LONG prior = InterlockedCompareExchange(&ack->unloadRequested, 2, 1);
                                acknowledged = prior == 1 || prior == 2;
                                UnmapViewOfFile(ack);
                            }
                            CloseHandle(hAck);
                        }
                    }
                    if (acknowledged) DisposeAndNotify();
                }
                if (unloadView->unloadRequested >= 3) break;
                const ULONGLONG now = GetTickCount64();
                if (now >= nextProgressLog)
                {
                    DllLogger::Log("DLL:UNLOAD", "cleanup incomplete; state 2 retry remains active");
                    nextProgressLog = now + 1000;
                }
            }
            Sleep(100);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }

    if (unloadView)UnmapViewOfFile(unloadView);
    if (hUnloadMap)CloseHandle(hUnloadMap);
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hMod, const DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DllLogger::Log("DLL:MAIN", "DLL_PROCESS_ATTACH");

        // Register our .pdata unwind table BEFORE any __try/__except runs, so the
        // very first access violation (which fires on first injection) unwinds to
        // our handler instead of jumping to RIP=0.
        RegisterExceptionTable(hMod);

        __try
        {
            g_DllBase = reinterpret_cast<uintptr_t>(hMod);
            g_hModule = hMod;

            ParseOwnTlsDirectory(hMod);

            // No per-thread image buffer means no FLS owner/callback is needed.
            g_flsIndex = g_dwTlsIndex != TLS_OUT_OF_INDEXES && g_cbTlsTotal != 0
                             ? FlsAlloc(FlsCallback)
                             : FLS_OUT_OF_INDEXES;

            if (g_flsIndex != FLS_OUT_OF_INDEXES &&
                g_dwTlsIndex != TLS_OUT_OF_INDEXES)
            {
                if (const LPVOID existing = TlsGetValue(g_dwTlsIndex))
                {
                    TlsAllocationOrigin::Record origin{};
                    SIZE_T got = 0;
                    const bool known = reserved && ReadProcessMemory(GetCurrentProcess(), reserved, &origin,
                                                                     sizeof(origin), &got) &&
                                       got == sizeof(origin) && origin.magic == TlsAllocationOrigin::Magic && origin.
                                       version == 1 &&
                                       origin.buffer == reinterpret_cast<uintptr_t>(existing) && origin.heap ==
                                       reinterpret_cast<uintptr_t>(GetProcessHeap()) && origin.bytes == g_cbTlsTotal;
                    auto *record = MakeTlsRecord(known ? TlsSource::ProcessHeap : TlsSource::Foreign,
                                                 known ? reinterpret_cast<HANDLE>(origin.heap) : nullptr, existing,
                                                 g_cbTlsTotal);
                    if (!record || !PublishTlsRecord(record, false))return FALSE;
                }
            }

            g_hInitThread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
            CloseHandle(CreateThread(nullptr, 0, UnloadThread, nullptr, 0, nullptr));
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return FALSE;
        }
    }

    if (reason == DLL_PROCESS_DETACH)
    {
        __try
        {
            DisposeAndNotify();
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    return TRUE;
}
