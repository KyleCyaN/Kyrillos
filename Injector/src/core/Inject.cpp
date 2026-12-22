#include "Inject.h"
#include "../../../Shared/ExclusiveMapping.h"
#include "../../../DLLCore/src/features/common/GlobalChat.h"
#include "../../Encrypto/src/EncStr.h"
#include "AntiDebugger.h"
#include "CheckedCrypto.h"
#include "ManualMap.h"
#include "languages/language.h"
#include "shared.h"
#include <cstdarg>
#include <sddl.h>
#include <string>
#include <tlhelp32.h>
#include <vector>
#include <windows.h>

#include "../utils/DllLogReader.h"

bool Inject::m_isInjected = false;
HANDLE Inject::m_hInjectedModule = nullptr;
HANDLE Inject::m_hSharedMemory = nullptr;
HANDLE Inject::m_hMenuMemory = nullptr;
MenuSharedState *Inject::m_pMenuShared = nullptr;

static uintptr_t g_ManualMapBase = 0;
static SIZE_T g_ManualMapSize = 0;
static DWORD g_TargetPid = 0;
static HANDLE g_hTargetProcess = nullptr;

// The normal desktop process creates this channel BEFORE mapping the DLL.
// Match the established menu mapping's AppContainer-compatible descriptor.
static GlobalChat::Client g_chatMemory{};
static bool CreateChatMemory(SECURITY_ATTRIBUTES *security)
{
    g_chatMemory.mapping = SharedMapping::CreateExclusive(
        security, sizeof(GlobalChat::Bridge), GlobalChat::MemoryName);
    if (!g_chatMemory.mapping) return false;
    g_chatMemory.bridge = static_cast<GlobalChat::Bridge *>(MapViewOfFile(
        g_chatMemory.mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(GlobalChat::Bridge)));
    if (!g_chatMemory.bridge)
    {
        const DWORD error = GetLastError();
        GlobalChat::Disconnect(g_chatMemory);
        SetLastError(error);
        return false;
    }
    ZeroMemory(g_chatMemory.bridge, sizeof(*g_chatMemory.bridge));
    InterlockedExchange(&g_chatMemory.bridge->version, GlobalChat::ProtocolVersion);
    return true;
}

#ifdef NDEBUG
#define INJ_LOG(...) ((void)0)
#else
static FILE *g_InjectLogFile = nullptr;
static int g_InjectLogSerial = 0;

static void INJ_LOG(const char *fmt, ...)
{
    ++g_InjectLogSerial;
    if (!g_InjectLogFile)
    {
        CreateDirectoryA("logs", nullptr);
        g_InjectLogFile = _fsopen("logs\\inject-reports.log", "w", _SH_DENYNO);
        if (g_InjectLogFile)
        {
            SYSTEMTIME st;
            GetLocalTime(&st);
            fprintf(g_InjectLogFile,
                    "====== Kyrillos Inject Log  %04d-%02d-%02d %02d:%02d:%02d.%03d "
                    "======\n\n",
                    st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                    st.wMilliseconds);
            fflush(g_InjectLogFile);
        }
    }
    if (g_InjectLogFile)
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(g_InjectLogFile, "[%02d:%02d:%02d.%03d] #%-4d ", st.wHour,
                st.wMinute, st.wSecond, st.wMilliseconds, g_InjectLogSerial);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(g_InjectLogFile, fmt, ap);
        va_end(ap);
        fprintf(g_InjectLogFile, "\n");
        fflush(g_InjectLogFile);
    }

    char buf[1024];
    va_list ap2;
    va_start(ap2, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap2);
    va_end(ap2);
    if (n > 0 && n < static_cast<int>(sizeof(buf)) - 2)
    {
        buf[n] = '\n';
        buf[n + 1] = '\0';
    }
    OutputDebugStringA(buf);
}

#endif // NDEBUG

static void SpinWaitMs(DWORD ms) noexcept
{
    if (ms == 0)
        return;
    LARGE_INTEGER freq, start, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    const LONGLONG target = start.QuadPart + (freq.QuadPart * ms) / 1000;
    do
    {
        QueryPerformanceCounter(&now);
        _mm_pause();
    } while (now.QuadPart < target);
}

// Fresh per-session nonce for the shared-memory authentication token.  Not
// cryptographic — it only has to be unguessable without first reading the
// mapping, so a splitmix64 over process/time/thread entropy is sufficient.
static uint64_t GenerateSessionToken()
{
    LARGE_INTEGER pc{};
    QueryPerformanceCounter(&pc);
    uint64_t seed = static_cast<uint64_t>(pc.QuadPart) ^
                    (static_cast<uint64_t>(GetTickCount64()) << 32) ^
                    (static_cast<uint64_t>(GetCurrentProcessId()) << 16) ^
                    static_cast<uint64_t>(GetCurrentThreadId());
    seed += 0x9E3779B97F4A7C15ull;
    seed = (seed ^ (seed >> 30)) * 0xBF58476D1CE4E5B9ull;
    seed = (seed ^ (seed >> 27)) * 0x94D049BB133111EBull;
    seed ^= seed >> 31;
    return seed ? seed : 1;
}

// The token this process generated for the current mapping; zero until a
// mapping is created, so stale sessions can be distinguished.
static volatile uint64_t g_SessionToken = 0;

DWORD Inject::GetProcId(const char *procName)
{
    static std::string s_lastName;
    static DWORD s_lastPid = 0xFFFFFFFF;
    static bool s_firstCall = true;

    DWORD id = 0;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (h != INVALID_HANDLE_VALUE)
    {
        PROCESSENTRY32 pe = {sizeof(pe)};
        if (Process32First(h, &pe))
        {
            int enumerated = 0;
            do
            {
                ++enumerated;
                if (!_stricmp(pe.szExeFile, procName))
                {
                    id = pe.th32ProcessID;
                    break;
                }
            } while (Process32Next(h, &pe));

            if (s_firstCall || s_lastName != procName || s_lastPid != id)
            {
                s_firstCall = false;
                s_lastName = procName;
                s_lastPid = id;
                if (id != 0)
                    INJ_LOG("GetProcId: FOUND  \"%s\"  ->  PID = %lu  (enumerated %d "
                            "processes)",
                            procName, id, enumerated);
                else
                    INJ_LOG("GetProcId: NOT FOUND  \"%s\"  (enumerated %d processes)",
                            procName, enumerated);
            }
        }
    }
    CloseHandle(h);
    return id;
}

std::wstring Inject::getFullDllPath(const std::string &p)
{
    std::wstring wPath(p.begin(), p.end());
    INJ_LOG("getFullDllPath: input = \"%s\"", p.c_str());

    if (wPath.length() >= 2 && wPath[1] == L':')
    {
        INJ_LOG("getFullDllPath: already absolute -> \"%ls\"", wPath.c_str());
        return wPath;
    }
    if (wPath.length() >= 2 && wPath[0] == L'\\' && wPath[1] == L'\\')
    {
        INJ_LOG("getFullDllPath: UNC path -> \"%ls\"", wPath.c_str());
        return wPath;
    }

    wchar_t curDir[MAX_PATH];
    GetCurrentDirectoryW(MAX_PATH, curDir);
    std::wstring result = curDir;
    if (result.back() != L'\\')
        result += L'\\';
    result += wPath;
    INJ_LOG("getFullDllPath: resolved -> \"%ls\"", result.c_str());
    return result;
}

static HANDLE OpenTargetProcess(DWORD pid)
{
    INJ_LOG("OpenTargetProcess: pid=%lu  >>> first attempt (limited rights)",
            pid);

    HANDLE hProc = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
        PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_DUP_HANDLE | SYNCHRONIZE,
        FALSE, pid);

    if (hProc && hProc != INVALID_HANDLE_VALUE)
    {
        INJ_LOG("OpenTargetProcess: SUCCESS  handle=0x%p  (limited rights)", hProc);
        return hProc;
    }

    INJ_LOG("OpenTargetProcess: limited OpenProcess FAILED  (err=%lu) -> trying "
            "SeDebugPrivilege",
            GetLastError());

    HANDLE hTok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(),
                         TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hTok))
    {
        TOKEN_PRIVILEGES tkp;
        LookupPrivilegeValue(nullptr, SE_DEBUG_NAME, &tkp.Privileges[0].Luid);
        tkp.PrivilegeCount = 1;
        tkp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(hTok, FALSE, &tkp, sizeof(tkp), nullptr, nullptr);
        INJ_LOG("OpenTargetProcess: SeDebugPrivilege %s  (err=%lu)",
                (GetLastError() == ERROR_SUCCESS) ? "GRANTED" : "FAILED",
                GetLastError());
        CloseHandle(hTok);

        hProc = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
        if (hProc && hProc != INVALID_HANDLE_VALUE)
        {
            INJ_LOG("OpenTargetProcess: SUCCESS  handle=0x%p  (PROCESS_ALL_ACCESS)",
                    hProc);
        } else
        {
            INJ_LOG("OpenTargetProcess: STILL FAILED  (err=%lu)", GetLastError());
        }
    } else
    {
        INJ_LOG("OpenTargetProcess: OpenProcessToken FAILED  (err=%lu)",
                GetLastError());
    }

    return hProc;
}

static std::vector<uint8_t> ReadDllFile(const std::wstring &path)
{
    std::vector<uint8_t> data;

    HANDLE hFile =
            CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE)
    {
        INJ_LOG("ReadDllFile: CreateFileW FAILED  (err=%lu)  path=\"%ls\"",
                GetLastError(), path.c_str());
        return data;
    }

    DWORD size = GetFileSize(hFile, nullptr);
    if (size == INVALID_FILE_SIZE || size == 0)
    {
        INJ_LOG("ReadDllFile: GetFileSize invalid  size=%lu  (err=%lu)", size,
                GetLastError());
        CloseHandle(hFile);
        return data;
    }

    INJ_LOG("ReadDllFile: file size = %lu bytes", size);

    data.resize(size);
    DWORD read = 0;
    BOOL ok = ReadFile(hFile, data.data(), size, &read, nullptr);
    CloseHandle(hFile);

    if (!ok || read != size)
    {
        INJ_LOG("ReadDllFile: ReadFile FAILED  expected=%lu  actual=%lu  (err=%lu)",
                size, read, GetLastError());
        if (!data.empty())
            Encrypto::SecureZero(data.data(), data.size());
        data.clear();
    } else
    {
        INJ_LOG("ReadDllFile: SUCCESS  %lu bytes read", read);
    }

    return data;
}

static bool IsProcessAlive(DWORD pid)
{
    if (pid == 0)
    {
        INJ_LOG("IsProcessAlive: pid=0  ->  false");
        return false;
    }
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h)
    {
        INJ_LOG("IsProcessAlive: OpenProcess FAILED  pid=%lu  (err=%lu)  ->  false",
                pid, GetLastError());
        return false;
    }
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    bool alive = (code == STILL_ACTIVE);
    INJ_LOG("IsProcessAlive: pid=%lu  exitCode=0x%lx  ->  %s", pid, code,
            alive ? "ALIVE" : "DEAD");
    return alive;
}

// ── Menu shared memory (Injector <-> DLL feature state) ──
// Always created (Windows 10 and 11): it carries the menu feature state, the
// key-triggered respawn events, and the config persistence channel.  Reuses
// the same SDDL/DACL pattern as the main KyrillosMemory mapping.  Creates a
// zero-initialized MenuSharedState block.
HANDLE Inject::CreateMenuMemory()
{
    if (Inject::m_hMenuMemory)
    {
        INJ_LOG("[menu] menu memory already exists  handle=0x%p",
                Inject::m_hMenuMemory);
        return Inject::m_hMenuMemory;
    }

    const WCHAR *sddl = L"D:(A;OICI;GA;;;WD)(A;OICI;GA;;;AC)";
    PSECURITY_DESCRIPTOR psd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        sddl, SDDL_REVISION_1, &psd, nullptr))
    {
        const DWORD descriptorError = GetLastError();
        INJ_LOG("[menu] SDDL conversion FAILED (err=%lu)", descriptorError);
        SetLastError(descriptorError);
        return nullptr;
    }

    SECURITY_ATTRIBUTES sa = {sizeof(sa), psd, FALSE};

    Inject::m_hMenuMemory = SharedMapping::CreateExclusive(
        &sa, sizeof(MenuSharedState), kMenuMemoryName);
    const DWORD mappingError = GetLastError();
    const bool chatReady = Inject::m_hMenuMemory && CreateChatMemory(&sa);
    const DWORD chatError = GetLastError();

    if (psd)
        LocalFree(psd);

    if (!Inject::m_hMenuMemory)
    {
        INJ_LOG("[menu] exclusive mapping creation FAILED (err=%lu)", mappingError);
        SetLastError(mappingError);
        return nullptr;
    }

    if (!chatReady)
    {
        CloseHandle(Inject::m_hMenuMemory);
        Inject::m_hMenuMemory = nullptr;
        INJ_LOG("[chat] channel creation FAILED (err=%lu)", chatError);
        SetLastError(chatError);
        return nullptr;
    }

    // Zero-initialize the block and keep a persistent mapped view for the
    // config bridge.
    m_pMenuShared = static_cast<MenuSharedState *>(
        MapViewOfFile(Inject::m_hMenuMemory, FILE_MAP_ALL_ACCESS, 0, 0,
                      sizeof(MenuSharedState)));
    if (!m_pMenuShared)
    {
        const DWORD viewError = GetLastError();
        GlobalChat::Disconnect(g_chatMemory);
        CloseHandle(Inject::m_hMenuMemory);
        Inject::m_hMenuMemory = nullptr;
        INJ_LOG("[menu] MapViewOfFile FAILED (err=%lu)", viewError);
        SetLastError(viewError);
        return nullptr;
    }
    if (m_pMenuShared)
    {
        ZeroMemory(m_pMenuShared, sizeof(MenuSharedState));
        m_pMenuShared->version = kMenuProtocolVersion;
        // Defaults mirror the DLL's internal menu initial state (menu.cpp globals).
        // The feature bitmap must match features.cpp's default-enabled flags so the
        // menu shows the right state on first use.
        m_pMenuShared->featureFlags =
                static_cast<uint64_t>(FeatureFlag::Aimbot) |
                static_cast<uint64_t>(FeatureFlag::SilentAimbot) |
                static_cast<uint64_t>(FeatureFlag::ESP) |
                static_cast<uint64_t>(FeatureFlag::ShowEnemy) |
                static_cast<uint64_t>(FeatureFlag::ShowFriend) |
                static_cast<uint64_t>(FeatureFlag::Radar) |
                static_cast<uint64_t>(FeatureFlag::Accuracy) |
                static_cast<uint64_t>(FeatureFlag::Recoilless) |
                static_cast<uint64_t>(FeatureFlag::FastRespawn) |
                static_cast<uint64_t>(FeatureFlag::Respawn) |
                static_cast<uint64_t>(FeatureFlag::AntiCrash) |
                static_cast<uint64_t>(FeatureFlag::AntiFreeze) |
                static_cast<uint64_t>(FeatureFlag::ShowArrow) |
                static_cast<uint64_t>(FeatureFlag::ShowDistance) |
                static_cast<uint64_t>(FeatureFlag::CornerBox);
        m_pMenuShared->subFlags =
                static_cast<uint16_t>(SubFlag::SilentAimbotAutoSelectBone) |
                static_cast<uint16_t>(SubFlag::RespawnByKey) |
                static_cast<uint16_t>(SubFlag::DirectionIndicator);
        m_pMenuShared->speedHackMultiplier = 1.0f;
        m_pMenuShared->crashMode = 0;
        m_pMenuShared->boxColor[0] = 0;
        m_pMenuShared->boxColor[1] = 255;
        m_pMenuShared->boxColor[2] = 0;
        m_pMenuShared->boneColor[0] = 255;
        m_pMenuShared->boneColor[1] = 255;
        m_pMenuShared->boneColor[2] = 255;
        m_pMenuShared->jointColor[0] = 0;
        m_pMenuShared->jointColor[1] = 200;
        m_pMenuShared->jointColor[2] = 200;
        m_pMenuShared->enemyBoxColor[0] = 255;
        m_pMenuShared->enemyBoxColor[1] = 0;
        m_pMenuShared->enemyBoxColor[2] = 0;
        m_pMenuShared->friendBoxColor[0] = 0;
        m_pMenuShared->friendBoxColor[1] = 255;
        m_pMenuShared->friendBoxColor[2] = 0;
        m_pMenuShared->fovCircleColor[0] = 255;
        m_pMenuShared->fovCircleColor[1] = 255;
        m_pMenuShared->fovCircleColor[2] = 255;
        m_pMenuShared->arrowColor[0] = 255;
        m_pMenuShared->arrowColor[1] = 0;
        m_pMenuShared->arrowColor[2] = 0;
        m_pMenuShared->distanceColor[0] = 255;
        m_pMenuShared->distanceColor[1] = 255;
        m_pMenuShared->distanceColor[2] = 255;
        m_pMenuShared->wallhackColor[0] = 255;
        m_pMenuShared->wallhackColor[1] = 0;
        m_pMenuShared->wallhackColor[2] = 0;
        ChamsConfig::Write(m_pMenuShared->chamsWriteSeq, m_pMenuShared->chams, ChamsConfig::Defaults());
        m_pMenuShared->healthBarWidth = 4.0f;
        m_pMenuShared->hpTextSize = 14.0f;
        m_pMenuShared->snaplineWidth = 1.2f;
        m_pMenuShared->snaplineMode = 0;
        m_pMenuShared->snaplineDashed = 0;
        m_pMenuShared->arrowSize = 12.0f;
        m_pMenuShared->distanceTextSize = 14.0f;
        m_pMenuShared->cornerLength = 14.0f;
        m_pMenuShared->directionArrowSize = 26.0f;
        m_pMenuShared->directionDistance = 30.0f;
        m_pMenuShared->aimSmooth = 0.0f;
        m_pMenuShared->aimFov = 20.0f;
        m_pMenuShared->aimBoneIndex = 0;
        m_pMenuShared->silentFov = 360.0f;
        m_pMenuShared->silentBoneIndex = 0;
        m_pMenuShared->silentCrosshairStyle = 0;
        m_pMenuShared->aimLineColor[0] = 0;
        m_pMenuShared->aimLineColor[1] = 210;
        m_pMenuShared->aimLineColor[2] = 235;
        m_pMenuShared->aimLineStyle = 0;
        m_pMenuShared->aimLineWidth = 1.5f;
        m_pMenuShared->respawnIntervalMs = 3000;
        m_pMenuShared->healthThreshold = 134.0f;
        m_pMenuShared->fastMovement = 6.0f;
        m_pMenuShared->flyStep = 1.0f;
        m_pMenuShared->selectedEnemyIndex = -1;
        m_pMenuShared->spinYawStep = 90.0f;
        m_pMenuShared->spinIntervalMs = 100;
        m_pMenuShared->reviveRepeat = 1;
        m_pMenuShared->reviveIntervalMs = 1000;
        m_pMenuShared->reviveConditionFlags = 0;
        m_pMenuShared->reviveConditionWeapons = 3;
        m_pMenuShared->reviveConditionHealth = 30.0f;
        m_pMenuShared->reviveConditionDistance = 3.0f;
        m_pMenuShared->reviveStatus = static_cast<LONG>(ReviveStatus::Off);
        // Key-triggered respawn channel: zero event counter, default hotkey SPACE.
        m_pMenuShared->respawnKeySeq = 0;
        m_pMenuShared->respawnKeyVk = VK_SPACE;
        // Aim-key state channel: default aim key is right mouse button, hold mode.
        m_pMenuShared->aimKeyDown = 0;
        m_pMenuShared->aimKeyActive = 0;
        m_pMenuShared->aimKeyMode = 0; // 0 = hold
        m_pMenuShared->aimKeyVk = VK_RBUTTON;
        m_pMenuShared->flyUpKeyDown = 0; // Space (fly up)
        m_pMenuShared->flyDownKeyDown = 0; // Ctrl (fly down)
        m_pMenuShared->flyUpKeyVk = VK_SPACE;
        m_pMenuShared->flyDownKeyVk = VK_CONTROL;
        m_pMenuShared->flyUpCaptureReq = 0;
        m_pMenuShared->flyDownCaptureReq = 0;
        strncpy_s(m_pMenuShared->flyUpKeyName, sizeof(m_pMenuShared->flyUpKeyName),
                  "Space", _TRUNCATE);
        strncpy_s(m_pMenuShared->flyDownKeyName,
                  sizeof(m_pMenuShared->flyDownKeyName), "Ctrl", _TRUNCATE);
        m_pMenuShared->underMapToggleKeySeq =
                0; // Ctrl toggle event counter (UnderMap)
        m_pMenuShared->aimCaptureReq = 0;
        strncpy_s(m_pMenuShared->aimKeyName, sizeof(m_pMenuShared->aimKeyName),
                  "Right Mouse", _TRUNCATE);
        // Hotkey-capture handshake: idle (no capture requested), name "Space".
        m_pMenuShared->respawnCaptureReq = 0;
        strncpy_s(m_pMenuShared->respawnKeyName,
                  sizeof(m_pMenuShared->respawnKeyName), "Space", _TRUNCATE);
        // Indicators (HUD chips): top-left anchor, visible, auto-flow columns.
        m_pMenuShared->indicatorX = 0.01f;
        m_pMenuShared->indicatorY = 0.01f;
        m_pMenuShared->indicatorVisible = 1;
        m_pMenuShared->indicatorColumns = 0; // 0 = auto flow
        m_pMenuShared->indicatorEditKeySeq = 0;
        m_pMenuShared->indicatorEditKeyVk = VK_F9;
        m_pMenuShared->indicatorEditCaptureReq = 0;
        strncpy_s(m_pMenuShared->indicatorEditKeyName,
                  sizeof(m_pMenuShared->indicatorEditKeyName), "F9", _TRUNCATE);
        // Default: all feature chips shown; FPS chip shown.
        m_pMenuShared->indicatorShowBits = -1LL & ~(1LL << 39); // retired slot stays clear
        m_pMenuShared->indicatorShowFps = 1;
        m_pMenuShared->focusedAlpha = 1.0f;
        m_pMenuShared->unfocusedAlpha = 0.5f;
        m_pMenuShared->menuTheme = 0;
        m_pMenuShared->alphaTransitionSpeed = 5.0f;
        // Internal-menu window geometry: 0 = unset (use built-in default).
        m_pMenuShared->menuSizeX = 0.0f;
        m_pMenuShared->menuSizeY = 0.0f;
        m_pMenuShared->menuPosX = 0.0f;
        m_pMenuShared->menuPosY = 0.0f;
        // Initial language: the DLL loads its own language via
        // DetectSystemLanguage() on init, which should match.
        strncpy_s(m_pMenuShared->language, sizeof(m_pMenuShared->language),
                  Language::DetectSystemLanguage(), _TRUNCATE);
    }

    INJ_LOG("[menu] menu memory created  handle=0x%p  size=%u",
            Inject::m_hMenuMemory,
            static_cast<unsigned>(sizeof(MenuSharedState)));
    return Inject::m_hMenuMemory;
}

void Inject::DestroyMenuMemory()
{
    GlobalChat::Disconnect(g_chatMemory);
    if (m_pMenuShared)
    {
        UnmapViewOfFile(m_pMenuShared);
        m_pMenuShared = nullptr;
    }
    if (Inject::m_hMenuMemory)
    {
        INJ_LOG("[menu] closing menu memory  handle=0x%p", Inject::m_hMenuMemory);
        CloseHandle(Inject::m_hMenuMemory);
        Inject::m_hMenuMemory = nullptr;
    }
}

MenuSharedState *Inject::GetMenuSharedState()
{
    return m_pMenuShared;
}

bool Inject::inject(DWORD pid, const std::string &dllPath, HANDLE &hModule)
{
    INJ_LOG("inject(file)  pid=%lu  path=\"%s\"", pid, dllPath.c_str());

    std::wstring fp = getFullDllPath(dllPath);
    std::vector<uint8_t> dllBytes = ReadDllFile(fp);
    Encrypto::SecretVectorScope clearDllBytes(dllBytes);
    if (dllBytes.empty())
    {
        INJ_LOG("inject(file)  FAILED -- could not read DLL file");
        return false;
    }
    return injectInternal(pid, dllBytes, hModule);
}

bool Inject::inject(DWORD pid, const std::vector<uint8_t> &dllBytes,
                    HANDLE &hModule)
{
    INJ_LOG("inject(bytes)  pid=%lu  size=%zu bytes", pid, dllBytes.size());

    if (dllBytes.empty())
    {
        INJ_LOG("inject(bytes)  FAILED -- empty DLL buffer");
        return false;
    }
    return injectInternal(pid, dllBytes, hModule);
}

bool Inject::injectInternal(DWORD pid, const std::vector<uint8_t> &dllBytes,
                            HANDLE &hModule)
{
    const auto observed = Encrypto::AntiDebugger::ObserveAttachedDebugger();
    Encrypto::AntiDebugger::LogObservation("injectInternal admission", observed);
    if (!Encrypto::AntiDebugger::AllowsOwnOperation(observed))
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return false;
    }
    INJ_LOG("injectInternal  BEGIN  pid=%lu  dllSize=%zu --", pid,
            dllBytes.size());

    if (m_isInjected)
    {
        INJ_LOG("[sanity] m_isInjected=true  g_TargetPid=%lu  incoming pid=%lu",
                g_TargetPid, pid);

        if (g_TargetPid != pid || !IsProcessAlive(g_TargetPid))
        {
            if (!DllLogReader::StopAndJoin())
            {
                INJ_LOG("[sanity] previous log reader not joined; session retained "
                        "(err=%lu)",
                        GetLastError());
                return false;
            }
            INJ_LOG("[sanity] RESET -- prev target dead or PID changed");
            if (m_hSharedMemory)
            {
                INJ_LOG("[sanity] closing old shared memory  handle=0x%p",
                        m_hSharedMemory);
                CloseHandle(m_hSharedMemory);
                m_hSharedMemory = nullptr;
            }
            if (g_hTargetProcess)
            {
                INJ_LOG("[sanity] closing old target process  handle=0x%p",
                        g_hTargetProcess);
                CloseHandle(g_hTargetProcess);
                g_hTargetProcess = nullptr;
            }
            // The menu mapping is tied to the previous injection session; drop it so
            // the next CreateMenuMemory() rebuilds a fresh block with default state
            // (otherwise a stale dirtySeq / feature bitmap would leak across cycles).
            DestroyMenuMemory();
            g_ManualMapBase = 0;
            g_ManualMapSize = 0;
            g_TargetPid = 0;
            m_isInjected = false;
            m_hInjectedModule = nullptr;
        }
    }

    if (m_isInjected)
    {
        INJ_LOG("[fastpath] m_isInjected=true  checking shared memory state...");

        HANDLE hTry = OpenFileMappingA(FILE_MAP_READ | FILE_MAP_WRITE, FALSE,
                                       EncStr("Local\\KyrillosMemory"));
        if (hTry)
        {
            auto *pShared = static_cast<SharedData *>(MapViewOfFile(
                hTry, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(SharedData)));
            if (pShared)
            {
                INJ_LOG("[fastpath] shared memory mapped  unloadRequested=%d",
                        static_cast<int>(pShared->unloadRequested));

                if (pShared->unloadRequested >= 3)
                {
                    INJ_LOG("[fastpath] DLL cleaned up (state≥3) -> reset & re-inject");
                    pShared->unloadRequested = 0;
                    UnmapViewOfFile(pShared);
                    CloseHandle(hTry);

                    if (g_hTargetProcess)
                    {
                        CloseHandle(g_hTargetProcess);
                        g_hTargetProcess = nullptr;
                    }
                    g_ManualMapBase = 0;
                    g_ManualMapSize = 0;
                    m_isInjected = false;
                } else if (pShared->unloadRequested == 0)
                {
                    INJ_LOG(
                        "[fastpath] DLL healthy (state=0) -> returning existing module");
                    UnmapViewOfFile(pShared);
                    CloseHandle(hTry);
                    hModule = m_hInjectedModule;
                    INJ_LOG("injectInternal  END  (already injected) --");
                    return true;
                } else
                {
                    INJ_LOG("[fastpath] unload in progress (state=%d) -- falling through",
                            static_cast<int>(pShared->unloadRequested));
                }
                UnmapViewOfFile(pShared);
            }
            CloseHandle(hTry);
        } else
        {
            INJ_LOG("[fastpath] OpenFileMappingW FAILED  (err=%lu)", GetLastError());
        }
    }

    if (!m_isInjected && g_ManualMapBase)
    {
        // ── Stuck-session recovery (F09) ──
        // A previous ManualMapDll timed out (execution state unknown) and left a
        // retained image base while the process may still be alive.  If the target
        // has since exited, the retained state is unreachable and can be cleared so
        // a later injection is not permanently blocked.  A still-alive target keeps
        // the session retained (the DLL may yet complete).
        if (!IsProcessAlive(g_TargetPid))
        {
            INJ_LOG("[recovery] prior timed-out target %lu exited; clearing retained "
                    "manual-map session", g_TargetPid);
            g_ManualMapBase = 0;
            g_ManualMapSize = 0;
            g_TargetPid = 0;
            if (g_hTargetProcess)
            {
                CloseHandle(g_hTargetProcess);
                g_hTargetProcess = nullptr;
            }
        } else
        {
            SetLastError(ERROR_IO_INCOMPLETE);
            return false;
        }
    }
    const HANDLE hProc = OpenTargetProcess(pid);
    if (!hProc || hProc == INVALID_HANDLE_VALUE)
    {
        INJ_LOG("[FATAL] Cannot open target process  pid=%lu  (err=%lu)", pid,
                GetLastError());
        INJ_LOG("injectInternal  END  (cannot open process) --");
        return false;
    }

    if (m_hSharedMemory)
    {
        INJ_LOG("[shm] closing stale shared memory  handle=0x%p", m_hSharedMemory);
        CloseHandle(m_hSharedMemory);
        m_hSharedMemory = nullptr;
    }
    const WCHAR *sddl = L"D:(A;OICI;GA;;;WD)(A;OICI;GA;;;AC)";
    PSECURITY_DESCRIPTOR psd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        sddl, SDDL_REVISION_1, &psd, nullptr))
    {
        const DWORD descriptorError = GetLastError();
        INJ_LOG("[shm] ConvertStringSecurityDescriptorToSecurityDescriptorW FAILED "
                " (err=%lu)",
                descriptorError);
        CloseHandle(hProc);
        SetLastError(descriptorError);
        return false;
    } else
    {
        INJ_LOG("[shm] SDDL converted OK  psd=0x%p", psd);
    }

    SECURITY_ATTRIBUTES sa = {sizeof(sa), psd, FALSE};

    m_hSharedMemory = SharedMapping::CreateExclusive(
        &sa, sizeof(SharedData), L"Local\\KyrillosMemory");
    const DWORD mappingError = GetLastError();

    if (psd)
        LocalFree(psd);

    if (!m_hSharedMemory)
    {
        INJ_LOG("[shm] exclusive mapping creation FAILED  (err=%lu)", mappingError);
        CloseHandle(hProc);
        INJ_LOG("injectInternal  END  (shared memory failed) --");
        SetLastError(mappingError);
        return false;
    }
    INJ_LOG("[shm] CreateFileMappingW OK  handle=0x%p  size=%u", m_hSharedMemory,
            static_cast<unsigned>(sizeof(SharedData)));

    auto *pShared = static_cast<SharedData *>(MapViewOfFile(
        m_hSharedMemory, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedData)));
    if (!pShared)
    {
        const DWORD viewError = GetLastError();
        INJ_LOG("[shm] MapViewOfFile FAILED  (err=%lu)", viewError);
        CloseHandle(m_hSharedMemory);
        m_hSharedMemory = nullptr;
        CloseHandle(hProc);
        INJ_LOG("injectInternal  END  (MapViewOfFile failed) --");
        SetLastError(viewError);
        return false;
    }
    ZeroMemory(pShared, sizeof(*pShared));
    g_SessionToken = GenerateSessionToken();
    pShared->sessionToken = g_SessionToken;
    INJ_LOG("[shm] mapped at 0x%p  unloadRequested reset to 0  sessionToken=0x%llx",
            pShared, static_cast<unsigned long long>(g_SessionToken));

    UnmapViewOfFile(pShared);

    // ── Create log shared memory BEFORE injection ──
    INJ_LOG("[log] creating DLL log shared memory...");
    if (!DllLogReader::CreateLogMemory())
    {
        const DWORD channelError = GetLastError();
        INJ_LOG("[log] CreateLogMemory FAILED; stopping before remote execution");
        CloseHandle(m_hSharedMemory);
        m_hSharedMemory = nullptr;
        CloseHandle(hProc);
        SetLastError(channelError);
        return false;
    } else
    {
        INJ_LOG("[log] DLL log shared memory created");
    }

    // ── Create menu shared memory BEFORE ManualMapDll ──
    // The DLL's InitThread opens kMenuMemoryName as soon as DllMain runs (i.e.
    // during ManualMapDll), so the mapping MUST already exist before the DLL is
    // mapped — otherwise the OpenFileMappingW races the injector's creation and
    // the DLL menu runs without config persistence on re-inject.
    // It also carries the key-triggered respawn events (respawnKeySeq).
    if (!CreateMenuMemory())
    {
        const DWORD channelError = GetLastError();
        INJ_LOG("[menu] CreateMenuMemory FAILED -- menu/key/config channel "
            "unavailable; stopping before remote execution");
        CloseHandle(m_hSharedMemory);
        m_hSharedMemory = nullptr;
        DestroyMenuMemory();
        DllLogReader::DestroyLogMemory();
        CloseHandle(hProc);
        SetLastError(channelError);
        return false;
    } else
    {
        INJ_LOG("[menu] menu shared memory ready");
    }

    INJ_LOG("[mm] calling ManualMapDll  size=%zu", dllBytes.size());

    auto [imageBase, entryPoint, imageSize, success] =
            ManualMapDll(hProc, dllBytes, nullptr);

    if (!success)
    {
        const DWORD mapError = GetLastError();
        INJ_LOG("[mm] ManualMapDll FAILED (err=%lu)", mapError);
        if (imageBase)
        {
            g_ManualMapBase = imageBase;
            g_ManualMapSize = imageSize;
            g_TargetPid = pid;
            g_hTargetProcess = hProc;
            INJ_LOG("[mm] execution may be pending; retaining session and shared "
                "mappings");
            SetLastError(mapError);
            return false;
        }
        CloseHandle(m_hSharedMemory);
        m_hSharedMemory = nullptr;
        DestroyMenuMemory();
        CloseHandle(hProc);
        INJ_LOG("injectInternal  END  (ManualMapDll failed) --");
        return false;
    }

    INJ_LOG("[mm] SUCCESS");

    {
        INJ_LOG("[wait] 500 ms for DllMain...");
        // Fixed delay only — no timer object that can fail to signal and turn an
        // INFINITE wait into a hang (F12).  Sleep is inherently bounded.
        Sleep(500);
        INJ_LOG("[wait] done");
    }

    // Signal the DLL that section protection is complete
    {
        auto *pSh = static_cast<SharedData *>(MapViewOfFile(
            m_hSharedMemory, FILE_MAP_WRITE, 0, 0, sizeof(SharedData)));
        if (pSh)
        {
            InterlockedExchange(&pSh->sectionProtectionDone, 1);
            UnmapViewOfFile(pSh);
            INJ_LOG("[sync] sectionProtectionDone -> 1  (InitThread can proceed)");
        }
    }

    g_ManualMapBase = imageBase;
    g_ManualMapSize = imageSize;
    g_TargetPid = pid;
    g_hTargetProcess = hProc;
    m_isInjected = true;
    m_hInjectedModule = nullptr;

    hModule = reinterpret_cast<HANDLE>(imageBase);

    // ── Start DLL log reader polling thread ──
    INJ_LOG("[log] starting DLL log reader...");
    if (!DllLogReader::Start())
    {
        INJ_LOG("[log] DllLogReader.cpp::Start FAILED");
    } else
    {
        INJ_LOG("[log] DLL log reader started (polling at 10 Hz)");
    }

    INJ_LOG("[state] updated  m_isInjected=true");

    INJ_LOG("injectInternal  END  (SUCCESS) --");
    return true;
}

bool Inject::unload()
{
    INJ_LOG("unload()  m_isInjected=%s  g_TargetPid=%lu",
            m_isInjected ? "true" : "false", g_TargetPid);

    if (!m_isInjected)
    {
        if (g_ManualMapBase)
        {
            SetLastError(ERROR_IO_INCOMPLETE);
            return false;
        }
        INJ_LOG("unload: not injected -> nothing to do");
        return true;
    }

    if (!m_hSharedMemory)
    {
        INJ_LOG("m_hSharedMemory is NULL -> trying OpenFileMappingW...");
        m_hSharedMemory = OpenFileMappingA(FILE_MAP_READ | FILE_MAP_WRITE, FALSE,
                                           EncStr("Local\\KyrillosMemory"));
        if (!m_hSharedMemory)
        {
            INJ_LOG("OpenFileMappingW FAILED (err=%lu) -> retaining session",
                    GetLastError());
            return false;
        }
        INJ_LOG("OpenFileMappingW OK  handle=0x%p", m_hSharedMemory);
    } else
    {
        INJ_LOG("using existing shared memory  handle=0x%p", m_hSharedMemory);
    }

    {
        auto *pShared = static_cast<SharedData *>(
            MapViewOfFile(m_hSharedMemory, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0,
                          sizeof(SharedData)));
        if (!pShared)
        {
            INJ_LOG("[FATAL] MapViewOfFile FAILED  (err=%lu)", GetLastError());
            return false;
        }
        INJ_LOG("shared memory mapped  current unloadRequested=%d",
                static_cast<int>(pShared->unloadRequested));

        // ── Session authentication (F03) ──
        // Refuse to drive the unload state machine on a mapping we did not create.
        // A forged/foreign mapping can carry a spurious unloadRequested>=3 that
        // would otherwise make us free a still-live DLL (or block unload forever).
        if (g_SessionToken && pShared->sessionToken != g_SessionToken)
        {
            INJ_LOG("[FATAL] session token mismatch (expected=0x%llx got=0x%llx); "
                    "refusing unload on foreign mapping",
                    static_cast<unsigned long long>(g_SessionToken),
                    static_cast<unsigned long long>(pShared->sessionToken));
            UnmapViewOfFile(pShared);
            SetLastError(ERROR_ACCESS_DENIED);
            return false;
        }

        if (pShared->unloadRequested >= 3)
        {
            INJ_LOG("DLL already cleaned up (state=%d) -> skip to free_memory",
                    static_cast<int>(pShared->unloadRequested));
            UnmapViewOfFile(pShared);
            goto free_memory;
        }

        // A retry must not overwrite an in-progress DLL acknowledgement (state 2).
        const LONG previous = InterlockedCompareExchange(&pShared->unloadRequested, 1, 0);
        if (previous < 0 || previous > 2)
        {
            UnmapViewOfFile(pShared);
            if (previous >= 3) goto free_memory;
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        if (previous == 2) INJ_LOG("unload cleanup already acknowledged; continuing to wait (state=2)");
        else INJ_LOG("unload request pending  (state=%ld -> 1)", previous);

        {
            bool ready = false;

            for (int i = 0; i < 150 && !ready; ++i)
            {
                if (pShared->unloadRequested >= 3)
                {
                    ready = true;
                    INJ_LOG("[poll #%d] DLL responded (state=%d)", i,
                            static_cast<int>(pShared->unloadRequested));
                    break;
                }
                if (i > 0 && (i % 30 == 0))
                {
                    INJ_LOG("[poll #%d] still waiting...  state=%d", i,
                            static_cast<int>(pShared->unloadRequested));
                }
                // Bounded per-iteration sleep instead of a waitable timer whose
                // SetWaitableTimer failure would make WaitForSingleObject(INFINITE)
                // block forever (F12).  Loop count caps total wait at ~15 s.
                Sleep(100);
            }

            // Observe completion once more after the final sleep at the deadline.
            if (!ready && pShared->unloadRequested >= 3)
            {
                ready = true;
                INJ_LOG("DLL cleanup completed at wait deadline");
            }
            if (!ready)
            {
                const LONG state = pShared->unloadRequested;
                if (state == 2)
                    INJ_LOG(
                        "[FATAL] TIMEOUT after 150 cycles -- DLL acknowledged, cleanup still pending (state=2)");
                else INJ_LOG("[FATAL] TIMEOUT after 150 cycles -- no cleanup acknowledgement (state=%ld)", state);
                UnmapViewOfFile(pShared);
                SetLastError(ERROR_TIMEOUT);
                return false;
            }
        }

        INJ_LOG("DLL cleanup confirmed (state=%d)",
                static_cast<int>(pShared->unloadRequested));
        UnmapViewOfFile(pShared);
    }

    SpinWaitMs(500);

    // ── Stop DLL log reader ──
    INJ_LOG("[log] stopping DLL log reader...");

free_memory:
    if (!DllLogReader::StopAndJoin())
    {
        INJ_LOG("unload: log reader join failed; dependencies retained (err=%lu)",
                GetLastError());
        return false;
    }
    INJ_LOG("[log] DLL log reader stopped");
    if (g_hTargetProcess && g_ManualMapBase && g_ManualMapSize)
    {
        INJ_LOG("freeing manual mapped memory");

        if (ManualUnmapDll(g_hTargetProcess, g_ManualMapBase, g_ManualMapSize))
        {
            INJ_LOG("VirtualFreeEx SUCCESS -- zero residual");
        } else
        {
            const DWORD error = GetLastError();
            INJ_LOG("[ERROR] VirtualFreeEx FAILED (err=%lu); retaining session",
                    error);
            SetLastError(error);
            return false;
        }
    } else
    {
        INJ_LOG("[skip] no memory to free");
    }

    if (m_hSharedMemory)
    {
        INJ_LOG("closing shared memory  handle=0x%p", m_hSharedMemory);
        CloseHandle(m_hSharedMemory);
        m_hSharedMemory = nullptr;
    }
    if (g_hTargetProcess)
    {
        INJ_LOG("closing target process  handle=0x%p", g_hTargetProcess);
        CloseHandle(g_hTargetProcess);
        g_hTargetProcess = nullptr;
    }

finish:
    g_ManualMapBase = 0;
    g_ManualMapSize = 0;
    g_TargetPid = 0;
    m_isInjected = false;
    m_hInjectedModule = nullptr;

    // ── Destroy log shared memory ──
    DllLogReader::DestroyLogMemory();

    // ── Destroy menu shared memory ──
    DestroyMenuMemory();

    INJ_LOG("unload: COMPLETE  (state reset)");
    return true;
}

Inject::~Inject()
{
    INJ_LOG("~Inject: destructor called");
    if (m_hSharedMemory)
    {
        INJ_LOG("~Inject: closing shared memory  handle=0x%p", m_hSharedMemory);
        CloseHandle(m_hSharedMemory);
        m_hSharedMemory = nullptr;
    }
    DestroyMenuMemory();
    if (g_hTargetProcess)
    {
        INJ_LOG("~Inject: closing target process  handle=0x%p", g_hTargetProcess);
        CloseHandle(g_hTargetProcess);
        g_hTargetProcess = nullptr;
    }
}

bool Inject::isProcessRunning(const char *n)
{
    return GetProcId(n) != 0;
}

HANDLE Inject::OpenProcessWithNtApi(DWORD)
{
    return nullptr;
}
