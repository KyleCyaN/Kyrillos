#include "InjectorGUI.h"
#include <windows.h>

#include "../../languages/language.h"
#include "Bootstrap.h"
#include "AntiDebugger.h"

// ── TLS callback — lightweight, no imports beyond kernel32 ────────────
static void NTAPI TlsCallback(PVOID, DWORD reason, PVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
        Encrypto::AntiDebugger::LogObservation("injector startup", observed);
        if (!Encrypto::AntiDebugger::AllowsOwnOperation(observed))TerminateProcess(GetCurrentProcess(), 1);
    }
}

#ifdef _M_AMD64
#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:_tls_callback")
#pragma const_seg(".CRT$XLB")
extern "C" const PIMAGE_TLS_CALLBACK _tls_callback = TlsCallback;
#pragma const_seg()
#else
#pragma comment(linker, "/INCLUDE:__tls_used")
#pragma comment(linker, "/INCLUDE:__tls_callback")
#pragma const_seg(".CRT$XLB")
extern "C" const PIMAGE_TLS_CALLBACK _tls_callback = TlsCallback;
#pragma const_seg()
#endif

int WINAPI WinMain(_In_ const HINSTANCE hInstance, _In_opt_ HINSTANCE,
                   _In_ LPSTR, _In_ int)
{
    const HANDLE hMutex = CreateMutexW(
        nullptr, FALSE, L"Global\\{7F3A1B2C-8D4E-4F90-A1B2-C3D4E5F67890}");
    if (GetLastError() == ERROR_ALREADY_EXISTS || !hMutex)
    {
        Language::Instance().Load(Language::DetectSystemLanguage());
        MessageBoxA(nullptr, LOC("injector.already_running"), "Kyrillos",
                    MB_OK | MB_ICONINFORMATION);
        if (hMutex)
            CloseHandle(hMutex);
        return 0;
    }

    if (!Encrypto::Bootstrap::Init())
    {
        return 1;
    }

    InjectorGUI window(hInstance);
    return window.Run();
}
