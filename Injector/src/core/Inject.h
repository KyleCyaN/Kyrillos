#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

struct MenuSharedState;

class Inject
{
public:
    static DWORD GetProcId(const char *procName);

    static bool inject(DWORD processId, const std::string &dllPath,
                       HANDLE &hModule);

    static bool inject(DWORD processId, const std::vector<uint8_t> &dllBytes,
                       HANDLE &hModule);

    ~Inject();

    static bool unload();

    static bool isProcessRunning(const char *procName);

    // Mapped view of the menu shared state (Injector side, FILE_MAP_ALL_ACCESS).
    // Valid only after CreateMenuMemory() succeeded; nullptr otherwise.
    static MenuSharedState *GetMenuSharedState();

    static bool m_isInjected;
    static HANDLE m_hInjectedModule;

private:
    static std::wstring getFullDllPath(const std::string &dllPath);

    static HANDLE OpenProcessWithNtApi(DWORD processId);

    static bool injectInternal(DWORD pid, const std::vector<uint8_t> &dllBytes,
                               HANDLE &hModule);

    static HANDLE CreateMenuMemory();

    static void DestroyMenuMemory();

    static HANDLE m_hSharedMemory;
    static HANDLE m_hMenuMemory;
    static MenuSharedState *m_pMenuShared;
};
