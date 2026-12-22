#include "GlobalChat.h"
#include "../../features.h"
#include "../../memory.h"
#include "../../RetainedNativeDetour.h"
#include "imgui.h"
#include "language.h"
#include <stddef.h>
#include <float.h>
#include <math.h>
#include "../../utils/DllLogger.h"
#include "../../NativeMenuInput.h"
#include "../../ui/Theme.h"

#include "Language.h"

namespace
{
    // IDA: sha256 edd31292b0a6631c011342d653b0100d36efa793d83922ccc2d72e3316e6b015.
    // Native Update(this, float dt): RCX=this, XMM1=dt. Send(this, channel, text, metadataKind)
    // uses RCX, DL, R8, R9D. The borrowed string is copied synchronously by ChatLib.
    struct NativeString { char storage[16]; SIZE_T length, capacity; };
    struct NativeMessage { NativeString strings[7]; int fields[4]; };
    static_assert(sizeof(NativeString) == 32 && sizeof(NativeMessage) == 240, "IDA native layout");
    struct Gate
    {
        volatile LONG enabled;
        volatile LONG active;
        void (*callback)(uintptr_t);
        void *original;
    };
    static_assert(offsetof(Gate, callback) == 8 && offsetof(Gate, original) == 16, "retained stub ABI");
    using SendFn = void (__fastcall *)(uintptr_t, unsigned char, const NativeString *, int);
    const BYTE updatePattern[] = {
        0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x56,0x57,0x41,0x56,
        0x48,0x83,0xec,0x70,0x0f,0x29,0x74,0x24,0x60,0x48,0x8b,0x05,0,0,0,0,
        0x48,0x33,0xc4,0x48,0x89,0x44,0x24,0x58,0x0f,0x28,0xf1,0x4c,0x8b,0xf1,
        0xc7,0x44,0x24,0x20,0,0,0,0,0xe8,0,0,0,0
    };
    const char updateMask[] = "**************************????***********************????";
    const BYTE sendPattern[] = {
        0x48,0x89,0x5c,0x24,0x10,0x55,0x56,0x57,0x48,0x83,0xec,0x40,0x48,0x8b,0x05,0,0,0,0,
        0x48,0x33,0xc4,0x48,0x89,0x44,0x24,0x30,0x41,0x8b,0xd9,0x49,0x8b,0xe8,0x0f,0xb6,0xfa,
        0x48,0x8b,0xf1,0x0f,0x57,0xc9,0xf3,0x0f,0x7f,0x4c,0x24,0x20
    };
    const char sendMask[] = "***************????*****************************";
    static_assert(sizeof(updatePattern) + 1 == sizeof(updateMask), "Update signature");
    static_assert(sizeof(sendPattern) + 1 == sizeof(sendMask), "Send signature");

    // IDA 0x7ff61058deef: cmp qword ptr [rax+10h],80h; ja discard.
    // The 4-byte immediate straddles a DWORD boundary. Change its containing,
    // naturally aligned QWORD with CAS; never issue a torn multi-write patch.
    const BYTE receivePattern[] = {
        0x49,0x8b,0xcd,0xe8,0,0,0,0,0x48,0x81,0x78,0x10,0x80,0,0,0,
        0x0f,0x87,0x59,0x14,0,0,0xc7,0x85,0xf8,0x01,0,0,0x0d,0x34,0xa9,0x8b
    };
    const char receiveMask[] = "****????************************";
    static_assert(sizeof(receivePattern) + 1 == sizeof(receiveMask), "Receive signature");

    struct ReceiveLimitPatch
    {
        uintptr_t address = 0;
        LONG64 original = 0, modified = 0;
        DWORD protection = 0;
        bool touched = false, protectionPending = false, cachePending = false;

        bool Exchange(bool enable)
        {
            if (!address) return !enable;
            DWORD ignored = 0;
            if (!VirtualProtect(reinterpret_cast<void *>(address), 8, PAGE_EXECUTE_READWRITE, &ignored))
                return false;
            protectionPending = true;
            const LONG64 expected = enable ? original : modified;
            const LONG64 desired = enable ? modified : original;
            const LONG64 previous = InterlockedCompareExchange64(
                reinterpret_cast<volatile LONG64 *>(address), desired, expected);
            const bool matched = previous == expected || previous == desired;
            if (matched)
            {
                touched = enable;
                cachePending = true;
            }
            DWORD error = matched ? ERROR_SUCCESS : ERROR_INVALID_DATA;
            if (VirtualProtect(reinterpret_cast<void *>(address), 8, protection, &ignored))
                protectionPending = false;
            else if (!error) error = GetLastError();
            if (cachePending)
            {
                if (FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void *>(address), 8))
                    cachePending = false;
                else if (!error) error = GetLastError();
            }
            if (error) SetLastError(error);
            return !error;
        }

        bool Install(uintptr_t anchor)
        {
            if (!address)
            {
                const uintptr_t aligned = anchor + 9;
                if (!anchor || aligned < anchor || (aligned & 7))
                {
                    SetLastError(ERROR_INVALID_ADDRESS);
                    return false;
                }
                BYTE bytes[sizeof(receivePattern)]{};
                SIZE_T read = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(anchor),
                                       bytes, sizeof(bytes), &read) || read != sizeof(bytes))
                    return false;
                for (SIZE_T i = 0; i < sizeof(bytes); ++i)
                    if (receiveMask[i] != '?' && bytes[i] != receivePattern[i])
                    {
                        SetLastError(ERROR_INVALID_DATA);
                        return false;
                    }
                MEMORY_BASIC_INFORMATION mbi{};
                if (!VirtualQuery(reinterpret_cast<void *>(aligned), &mbi, sizeof(mbi)) ||
                    mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
                    mbi.RegionSize < 8 || aligned - reinterpret_cast<uintptr_t>(mbi.BaseAddress) > mbi.RegionSize - 8)
                {
                    SetLastError(ERROR_INVALID_ADDRESS);
                    return false;
                }
                memcpy(&original, bytes + 9, 8);
                const unsigned limit = GlobalChat::MaxTextBytes;
                memcpy(bytes + 12, &limit, sizeof(limit));
                memcpy(&modified, bytes + 9, 8);
                address = aligned;
                protection = mbi.Protect;
            }
            return Exchange(true);
        }

        bool Restore()
        {
            return (!touched && !protectionPending && !cachePending) || Exchange(false);
        }
    };
    ReceiveLimitPatch receiveLimit;

    SRWLOCK lifecycle = SRWLOCK_INIT;
    GlobalChat::Client owner{}, internal{};
    GlobalChat::Snapshot history{}, internalView{};
    Gate *gate = nullptr; // process-heap, retained after disabling the entry
    BYTE *stub = nullptr; // independent allocation, never in Memory::CleanupAllocations
    uintptr_t target = 0, previousManager = 0;
    SendFn sendNative = nullptr;
    BYTE originalEntry[5]{};
    bool attached = false, stopping = false, windowOpen = false, focusChat = false;
    // Native ConsumeChatEvent rejects the same nickname within <=6 timestamp seconds,
    // even for different text. Drain the bounded FIFO no faster than that window.
    constexpr ULONGLONG MinSendIntervalMs = 7000;
    ULONGLONG lastAttempt = 0, lastSend = 0, lastCapture = 0;
    volatile LONG servicing = 0;
    volatile LONG diagnosticStatus = static_cast<LONG>(GlobalChat::Status::Waiting);
    volatile LONG diagnosticError = 0;
    volatile LONG64 lastCallback = 0, callbackCount = 0;

    void PublishStatus(GlobalChat::Status status, DWORD error)
    {
        const LONG previous = InterlockedExchange(&diagnosticStatus, static_cast<LONG>(status));
        const LONG previousError = InterlockedExchange(&diagnosticError, static_cast<LONG>(error));
        if (previous != static_cast<LONG>(status) || previousError != static_cast<LONG>(error))
        {
            char line[160]{};
            sprintf_s(line, "status=%ld error=%lu attached=%u callbacks=%llu",
                static_cast<LONG>(status), error, attached ? 1u : 0u,
                static_cast<unsigned long long>(InterlockedCompareExchange64(&callbackCount, 0, 0)));
            DllLogger::Log("CHAT:STATE", line);
        }
        if (!owner.bridge || InterlockedCompareExchange(&owner.bridge->lock, 1, 0)) return;
        owner.bridge->view.status = status;
        owner.bridge->view.backendError = error;
        owner.bridge->view.nativeCallbacks = static_cast<uint64_t>(
            InterlockedCompareExchange64(&callbackCount, 0, 0));
        InterlockedExchange(&owner.bridge->lock, 0);
    }

    bool ReadBytes(uintptr_t address, void *out, SIZE_T bytes)
    {
        return address && Memory::ReadMemoryBlock(address, out, bytes) == bytes;
    }
    bool CopyString(const NativeString &s, char *out, SIZE_T capacity)
    {
        if (!capacity || s.length >= capacity || s.length > s.capacity) return false;
        const char *source = s.storage;
        if (s.capacity >= 16) memcpy(&source, s.storage, sizeof(source));
        if (s.length && !ReadBytes(reinterpret_cast<uintptr_t>(source), out, s.length)) return false;
        out[s.length] = 0;
        return !memchr(out, 0, s.length);
    }
    uint64_t HashBytes(uint64_t hash, const void *bytes, SIZE_T size)
    {
        const BYTE *p = static_cast<const BYTE *>(bytes);
        for (SIZE_T i = 0; i < size; ++i) hash = (hash ^ p[i]) * 1099511628211ull;
        return hash;
    }
    void Capture(uintptr_t manager)
    {
        if (previousManager != manager)
        {
            previousManager = manager;
            history.count = 0;
            ++history.session;
            ++history.revision;
        }
        uintptr_t bounds[2]{};
        // +0 is the transient inbox, emptied by ChatManager_FlushChannelInbox.
        // +24/+32 is the persistent chronological history consumed by the UI.
        if (!ReadBytes(manager + 24, bounds, sizeof(bounds)) || bounds[1] < bounds[0] ||
            (bounds[1] - bounds[0]) % sizeof(NativeMessage) ||
            (bounds[1] - bounds[0]) / sizeof(NativeMessage) > 512) return;
        for (uintptr_t at = bounds[0]; at < bounds[1]; at += sizeof(NativeMessage))
        {
            NativeMessage record{};
            GlobalChat::Message message{};
            char sender[128]{};
            if (!ReadBytes(at, &record, sizeof(record)) ||
                // Native +64 is federation ID; +96 is the UTF-8 display nickname.
                !CopyString(record.strings[3], message.author, sizeof(message.author)) ||
                !CopyString(record.strings[2], sender, sizeof(sender)) ||
                !CopyString(record.strings[4], message.text, sizeof(message.text)) || !message.text[0])
                continue;
            uint64_t hash = HashBytes(14695981039346656037ull, sender, strlen(sender));
            hash = HashBytes(hash, record.fields, 3 * sizeof(record.fields[0])); // exclude tail padding
            hash = HashBytes(hash, message.author, strlen(message.author));
            message.identity = HashBytes(hash, message.text, strlen(message.text));
            bool exists = false;
            for (LONG i = 0; i < history.count; ++i)
                if (history.messages[i].identity == message.identity) { exists = true; break; }
            if (exists) continue;
            if (history.count == GlobalChat::HistoryCapacity)
            {
                memmove(history.messages, history.messages + 1,
                        (GlobalChat::HistoryCapacity - 1) * sizeof(message));
                --history.count;
            }
            history.messages[history.count++] = message;
            ++history.revision;
        }
    }
    // Runs before the game's own chat update, on that update's owning thread.
    // Neither the render thread nor the external process calls game code.
    void Service(uintptr_t manager)
    {
        if (InterlockedCompareExchange(&servicing, 1, 0)) return;
        const LONG64 callbacks = InterlockedIncrement64(&callbackCount);
        InterlockedExchange64(&lastCallback, static_cast<LONG64>(GetTickCount64()));
        __try
        {
            GlobalChat::Bridge *bridge = owner.bridge;
            if (bridge)
            {
                history.nativeCallbacks = static_cast<uint64_t>(callbacks);
                history.callbackThreadId = GetCurrentThreadId();
                history.backendError = 0;
                InterlockedExchange64(&bridge->heartbeat, static_cast<LONG64>(GetTickCount64()));
                BYTE state = 0, initialized = 0;
                const bool online = ReadBytes(manager + 89, &state, 1) &&
                                    ReadBytes(manager + 480, &initialized, 1) &&
                                    state == 2 && initialized == 1;
                const ULONGLONG now = GetTickCount64();
                if (manager != previousManager || now - lastCapture >= 200)
                {
                    Capture(manager);
                    lastCapture = now;
                }
                char outgoing[GlobalChat::MaxTextBytes + 1]{};
                bool requested = false;
                if (!InterlockedCompareExchange(&bridge->lock, 1, 0))
                {
                    const LONG count = bridge->pending;
                    if (count < 0 || count > static_cast<LONG>(GlobalChat::SendQueueCapacity))
                    {
                        history.status = GlobalChat::Status::NativeError;
                        history.backendError = ERROR_INVALID_DATA;
                    }
                    else if (count && online && (!lastSend || now - lastSend >= MinSendIntervalMs))
                    {
                        memcpy(outgoing, bridge->outgoing, sizeof(outgoing));
                        outgoing[GlobalChat::MaxTextBytes] = 0;
                        if (count > 1)
                        {
                            memcpy(bridge->outgoing, bridge->queued[0], sizeof(bridge->outgoing));
                            if (count > 2)
                                memmove(bridge->queued, bridge->queued + 1,
                                    static_cast<SIZE_T>(count - 2) * sizeof(bridge->queued[0]));
                        }
                        --bridge->pending;
                        requested = true;
                    }
                    if (!online) history.status = GlobalChat::Status::Offline;
                    else if (history.status == GlobalChat::Status::Waiting ||
                             history.status == GlobalChat::Status::Offline)
                        history.status = GlobalChat::Status::Ready;
                    bridge->view = history;
                    if (bridge->pending > 0 && bridge->pending <= static_cast<LONG>(GlobalChat::SendQueueCapacity) && online)
                        bridge->view.status = GlobalChat::Status::Queued;
                    InterlockedExchange(&diagnosticStatus, static_cast<LONG>(bridge->view.status));
                    InterlockedExchange(&diagnosticError, static_cast<LONG>(bridge->view.backendError));
                    InterlockedExchange(&bridge->lock, 0);
                }
                if (requested && online)
                {
                    SIZE_T length = 0;
                    if (!GlobalChat::ValidText(outgoing, length)) history.status = GlobalChat::Status::InvalidText;
                    else
                    {
                        NativeString borrowed{};
                        borrowed.length = length;
                        if (length < sizeof(borrowed.storage))
                        {
                            memcpy(borrowed.storage, outgoing, length + 1);
                            borrowed.capacity = 15;
                        }
                        else
                        {
                            const char *p = outgoing;
                            memcpy(borrowed.storage, &p, sizeof(p));
                            borrowed.capacity = GlobalChat::MaxTextBytes;
                        }
                        // Channel 0 is global. Reuse native metadata/credentials/rate checks.
                        lastSend = GetTickCount64();
                        sendNative(manager, 0, &borrowed, 0);
                        history.status = GlobalChat::Status::Submitted;
                    }
                }
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            history.status = GlobalChat::Status::NativeError;
            PublishStatus(GlobalChat::Status::NativeError, GetExceptionCode());
        }
        InterlockedExchange(&servicing, 0);
    }
    bool BuildStub()
    {
        if (stub) return true;
        gate = static_cast<Gate *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Gate)));
        if (!gate) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return false; }
        stub = static_cast<BYTE *>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!stub)
        {
            const DWORD error = GetLastError();
            HeapFree(GetProcessHeap(), 0, gate); gate = nullptr;
            SetLastError(error);
            return false;
        }
        gate->callback = Service;
        SIZE_T n = 0;
        auto emit = [&](const BYTE *p, SIZE_T size) { memcpy(stub + n, p, size); n += size; };
        auto context = [&]()
        {
            const BYTE op[] = {0x49,0xba}; emit(op, sizeof(op));
            const uintptr_t value = reinterpret_cast<uintptr_t>(gate);
            memcpy(stub + n, &value, 8); n += 8;
        };
        const BYTE prologue[] = {0x48,0x81,0xec,0x88,0,0,0,
            0x48,0x89,0x4c,0x24,0x20,0x48,0x89,0x54,0x24,0x28,
            0x4c,0x89,0x44,0x24,0x30,0x4c,0x89,0x4c,0x24,0x38};
        emit(prologue, sizeof(prologue));
        for (BYTE reg = 0; reg < 4; ++reg)
        {
            const BYTE op[] = {0xf3,0x0f,0x7f,static_cast<BYTE>(0x44 + reg * 8),0x24,
                              static_cast<BYTE>(0x40 + reg * 16)};
            emit(op, sizeof(op));
        }
        context();
        const BYTE enter[] = {0xf0,0x41,0xff,0x42,0x04,0x41,0x83,0x3a,0,0x0f,0x84,0,0,0,0};
        emit(enter, sizeof(enter));
        const SIZE_T jump = n - 4;
        const BYTE call[] = {0x41,0xff,0x52,0x08}; emit(call, sizeof(call));
        const int32_t skip = static_cast<int32_t>(n - jump - 4);
        memcpy(stub + jump, &skip, 4);
        context();
        const BYTE leave[] = {0xf0,0x41,0xff,0x4a,0x04}; emit(leave, sizeof(leave));
        for (BYTE reg = 0; reg < 4; ++reg)
        {
            const BYTE op[] = {0xf3,0x0f,0x6f,static_cast<BYTE>(0x44 + reg * 8),0x24,
                              static_cast<BYTE>(0x40 + reg * 16)};
            emit(op, sizeof(op));
        }
        const BYTE epilogue[] = {
            0x48,0x8b,0x4c,0x24,0x20,0x48,0x8b,0x54,0x24,0x28,
            0x4c,0x8b,0x44,0x24,0x30,0x4c,0x8b,0x4c,0x24,0x38,
            0x48,0x81,0xc4,0x88,0,0,0};
        emit(epilogue, sizeof(epilogue)); context();
        const BYTE tail[] = {0x41,0xff,0x62,0x10}; emit(tail, sizeof(tail));
        DWORD old = 0;
        if (VirtualProtect(stub, 4096, PAGE_EXECUTE_READ, &old) &&
            FlushInstructionCache(GetCurrentProcess(), stub, n)) return true;
        const DWORD error = GetLastError();
        VirtualFree(stub, 0, MEM_RELEASE); stub = nullptr;
        HeapFree(GetProcessHeap(), 0, gate); gate = nullptr;
        SetLastError(error);
        return false;
    }
    bool OpenBridge()
    {
        if (owner.bridge) return true;
        // The Injector owns creation/DACL/lifetime in BOTH menu modes.
        // The UWP DLL only opens the pre-created desktop namespace channel.
        if (!GlobalChat::Connect(owner)) return false;
        if (owner.bridge->version != GlobalChat::ProtocolVersion)
        {
            GlobalChat::Disconnect(owner);
            SetLastError(ERROR_REVISION_MISMATCH);
            return false;
        }
        if (owner.bridge->ownerPid && owner.bridge->ownerPid != GetCurrentProcessId())
        {
            GlobalChat::Disconnect(owner);
            SetLastError(ERROR_ALREADY_EXISTS);
            return false;
        }
        owner.bridge->ownerPid = GetCurrentProcessId();
        history = {};
        history.session = GetTickCount64();
        owner.bridge->view = history;
        InterlockedExchange64(&owner.bridge->heartbeat, static_cast<LONG64>(GetTickCount64()));
        return true;
    }

    void TickLocked()
    {
        const ULONGLONG now = GetTickCount64();
        if (!OpenBridge())
        {
            PublishStatus(GlobalChat::Status::BridgeMissing, GetLastError());
            return;
        }
        // Transport health is independent of whether this particular game
        // update callback is currently running (pause/menu transitions).
        InterlockedExchange64(&owner.bridge->heartbeat, static_cast<LONG64>(now));
        if (attached)
        {
            const ULONGLONG last = static_cast<ULONGLONG>(
                InterlockedCompareExchange64(&lastCallback, 0, 0));
            if (!last || now - last > 3000)
                PublishStatus(GlobalChat::Status::WaitingForCallback, ERROR_SUCCESS);
            return;
        }
        if (lastAttempt && now - lastAttempt < 5000) return;
        lastAttempt = now;
        const uintptr_t update = target ? target :
            Memory::FindUniquePattern(GAME_MODULE, updatePattern, updateMask);
        const uintptr_t send = sendNative ? reinterpret_cast<uintptr_t>(sendNative) :
            Memory::FindUniquePattern(GAME_MODULE, sendPattern, sendMask);
        if (!update || !send)
        {
            PublishStatus(GlobalChat::Status::SignatureMissing, ERROR_NOT_FOUND);
            return;
        }
        const uintptr_t receive = receiveLimit.address ? receiveLimit.address - 9 :
            Memory::FindUniquePattern(GAME_MODULE, receivePattern, receiveMask);
        if (!receive || !receiveLimit.Install(receive))
        {
            PublishStatus(GlobalChat::Status::HookError, receive ? GetLastError() : ERROR_NOT_FOUND);
            return;
        }
        if (!BuildStub())
        {
            PublishStatus(GlobalChat::Status::HookError, GetLastError());
            return;
        }
        if (!target && !ReadBytes(update, originalEntry, sizeof(originalEntry)))
        {
            PublishStatus(GlobalChat::Status::HookError, ERROR_PARTIAL_COPY);
            return;
        }
        target = update;
        sendNative = reinterpret_cast<SendFn>(send);
        SetLastError(ERROR_SUCCESS);
        attached = RetainedNativeDetour::Attach(reinterpret_cast<void *>(update), stub, &gate->original);
        if (!attached)
        {
            const DWORD error = GetLastError();
            PublishStatus(GlobalChat::Status::HookError, error ? error : ERROR_GEN_FAILURE);
            return;
        }
        PublishStatus(GlobalChat::Status::WaitingForCallback, ERROR_SUCCESS);
        InterlockedExchange(&gate->enabled, 1);
    }
}

void GlobalChat::Tick()
{
    if (stopping || !TryAcquireSRWLockExclusive(&lifecycle)) return;
    // A failed scan must not leak the lifecycle lock and permanently suppress retries.
    __try
    {
        TickLocked();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        PublishStatus(Status::NativeError, GetExceptionCode());
    }
    ReleaseSRWLockExclusive(&lifecycle);
}

bool GlobalChat::TryShutdown()
{
    AcquireSRWLockExclusive(&lifecycle);
    stopping = true;
    if (gate) InterlockedExchange(&gate->enabled, 0);
    bool ok = true;
    if (target)
    {
        // Even an incomplete hook enable may require entry restoration.
        const MH_STATUS status = MH_DisableHook(reinterpret_cast<void *>(target));
        ok = status == MH_OK || status == MH_ERROR_DISABLED || status == MH_ERROR_NOT_CREATED;
        BYTE restored[5]{};
        ok = ok && ReadBytes(target, restored, sizeof(restored)) &&
             memcmp(restored, originalEntry, sizeof(restored)) == 0;
    }
    if (gate && InterlockedCompareExchange(&gate->active, 0, 0)) ok = false;
    ok = receiveLimit.Restore() && ok;
    if (ok)
    {
        if (owner.bridge) InterlockedExchange64(&owner.bridge->heartbeat, 0);
        Disconnect(internal);
        Disconnect(owner);
        attached = false;
    }
    // Retain gate, stub and MinHook relay/trampoline. Late native entrants see
    // enabled=0 and tail-jump to original without touching this DLL.
    ReleaseSRWLockExclusive(&lifecycle);
    return ok;
}

void GlobalChat::ToggleWindow()
{
    windowOpen = !windowOpen;
    focusChat = windowOpen;
}

namespace
{
    // First UTF-8 character of `name` for the chat avatar; ASCII a-z is upper-cased.
    void AvatarInitial(const char *name, char (&out)[8])
    {
        const unsigned char c = static_cast<unsigned char>(name[0]);
        const int n = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        int i = 0;
        for (; i < n && name[i]; ++i)
            out[i] = name[i];
        out[i] = 0;
        if (n == 1 && out[0] >= 'a' && out[0] <= 'z')
            out[0] = static_cast<char>(out[0] - 'a' + 'A');
    }

    // Stable palette slot per author (FNV-1a) so an author keeps the same avatar colour.
    int AvatarSlot(const char *name)
    {
        unsigned int h = 2166136261u;
        for (const unsigned char *s = reinterpret_cast<const unsigned char *>(name); *s; ++s)
            h = (h ^ *s) * 16777619u;
        return static_cast<int>(h % static_cast<unsigned int>(Theme::THEME_COUNT));
    }
}

void GlobalChat::RenderWindow()
{
    if (!windowOpen) { NativeMenuInput::SetTextInputActive(false); return; }
    static char input[MaxTextBytes + 1]{};
    static uint64_t seenRevision = 0, seenSession = 0;
    static bool validView = false, sendError = false, focusInput = false, inputWasActive = false;
    const bool fresh = Read(internal, internalView);
    if (fresh) validView = true;
    if (!internal.bridge) validView = false;

    // Same colours, rounding and 17px font as the menu; the accent follows the
    // menu colour theme (Theme::g_menuTheme).
    Theme::ScopedTheme theme;
    ImGui::SetNextWindowSize(ImVec2(700, 530), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(460, 340), ImVec2(FLT_MAX, FLT_MAX));
    if (focusChat)
    {
        ImGui::SetNextWindowFocus();
        focusInput = true;
        focusChat = false;
    }
    char title[256]{};
    sprintf_s(title, "%s###KyrillosGlobalChat", LOC("chat.title"));
    if (ImGui::Begin(title, &windowOpen, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
    {
        const Status status = validView ? internalView.status : static_cast<Status>(
            InterlockedCompareExchange(&diagnosticStatus, 0, 0));
        const bool online = validView && (status == Status::Ready || status == Status::Queued ||
            status == Status::Submitted || status == Status::InvalidText);
        const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
        ImDrawList *d = ImGui::GetWindowDrawList();
        const float pad = 16.0f, headerH = 60.0f;

        // Header: accent chat badge, title, connection status, close button.
        d->AddRectFilled(ImVec2(wp.x + pad, wp.y + 15.0f), ImVec2(wp.x + pad + 30.0f, wp.y + 45.0f),
            Theme::Accent(0.16f), 8.0f);
        Theme::Icon(d, ImVec2(wp.x + pad + 15.0f, wp.y + 30.0f), Theme::IconKind::Chat, Theme::Accent(), 7.0f);
        const ImVec4 headClip(wp.x + 58.0f, wp.y, wp.x + ws.x - 56.0f, wp.y + headerH);
        d->AddText(nullptr, 0.0f, ImVec2(wp.x + 58.0f, wp.y + 12.0f), Theme::TextPrimary(),
            LOC("chat.title"), nullptr, 0.0f, &headClip);
        d->AddCircleFilled(ImVec2(wp.x + 62.0f, wp.y + 41.0f), 3.5f,
            online ? Theme::Color(67, 211, 166) : Theme::Color(239, 180, 85), 12);
        ImGui::PushFont(nullptr, 13.0f);
        d->AddText(nullptr, 0.0f, ImVec2(wp.x + 71.0f, wp.y + 34.0f), Theme::TextSecondary(),
            LOC(StatusKey(status)), nullptr, 0.0f, &headClip);
        ImGui::PopFont();
        d->AddLine(ImVec2(wp.x, wp.y + headerH), ImVec2(wp.x + ws.x, wp.y + headerH), Theme::LineColor());
        Theme::DragZone("##chatDrag", ImVec2(0.0f, 0.0f), ImVec2(ws.x - 56.0f, headerH));
        ImGui::SetCursorPos(ImVec2(ws.x - 46.0f, 16.0f));
        if (Theme::IconButton("##chatClose", Theme::IconKind::Close, ImVec2(28.0f, 28.0f)))
            windowOpen = false;

        // Vertical layout (window-local y): list, composer, footer hint line.
        const float composerH = ImGui::GetFontSize() + 26.0f;
        const float footerTop = ws.y - 12.0f - 18.0f;
        const float composerTop = footerTop - 8.0f - composerH;
        const float listTop = headerH + 12.0f;
        const float listH = fmaxf(60.0f, composerTop - 10.0f - listTop);
        const float boxX = pad, boxW = ws.x - pad * 2.0f;

        // Message list.
        ImGui::SetCursorPos(ImVec2(boxX, listTop));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, Theme::RailBg());
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
        const bool listOpen = ImGui::BeginChild("##messages", ImVec2(boxW, listH),
            ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        if (listOpen)
        {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 0.0f));
            const bool bottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4;
            ImDrawList *ld = ImGui::GetWindowDrawList();
            ImFont *font = ImGui::GetFont();
            const float bodySize = 16.0f, nameSize = 14.0f, avatar = 30.0f, textX = 42.0f;
            if (validView && internalView.count)
            {
                const char *previous = nullptr;
                for (LONG i = 0; i < internalView.count; ++i)
                {
                    const Message &message = internalView.messages[i];
                    const char *author = message.author[0] ? message.author : LOC("chat.player");
                    const bool grouped = previous && strcmp(previous, author) == 0;
                    previous = author;
                    const float gap = i == 0 ? 0.0f : (grouped ? 4.0f : 14.0f);
                    if (gap > 0.0f)
                        ImGui::Dummy(ImVec2(1.0f, gap));
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    const float width = ImGui::GetContentRegionAvail().x;
                    const float textWidth = fmaxf(1.0f, width - textX);
                    const float nameH = grouped ? 0.0f : font->CalcTextSizeA(nameSize, FLT_MAX, textWidth, author).y;
                    const float bodyH = font->CalcTextSizeA(bodySize, FLT_MAX, textWidth, message.text).y;
                    const float bodyY = grouped ? 0.0f : nameH + 3.0f;
                    const float rowH = grouped ? bodyH : fmaxf(avatar, bodyY + bodyH);
                    const ImVec2 hoverMin(p.x - 6.0f, p.y - 2.0f), hoverMax(p.x + width + 6.0f, p.y + rowH + 2.0f);
                    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(hoverMin, hoverMax))
                        ld->AddRectFilled(hoverMin, hoverMax, Theme::Color(255, 255, 255, 0.03f), 6.0f);
                    if (!grouped)
                    {
                        const Theme::Palette &tone = Theme::PALETTES[AvatarSlot(author)];
                        const ImVec2 c(p.x + avatar * 0.5f, p.y + avatar * 0.5f);
                        ld->AddCircleFilled(c, avatar * 0.5f, Theme::Color(tone.r, tone.g, tone.b, 0.22f), 24);
                        char initial[8];
                        AvatarInitial(author, initial);
                        const ImVec2 is = font->CalcTextSizeA(14.0f, FLT_MAX, 0.0f, initial);
                        ld->AddText(font, 14.0f, ImVec2(c.x - is.x * 0.5f, c.y - is.y * 0.5f),
                            Theme::Color(tone.r, tone.g, tone.b), initial);
                        ld->AddText(font, nameSize, ImVec2(p.x + textX, p.y),
                            ImGui::GetColorU32(Theme::AccentLightVec(0.35f)), author, nullptr, textWidth);
                    }
                    ld->AddText(font, bodySize, ImVec2(p.x + textX, p.y + bodyY), Theme::TextPrimary(),
                        message.text, nullptr, textWidth);
                    ImGui::Dummy(ImVec2(width, rowH));
                }
                if (internalView.session != seenSession || (internalView.revision != seenRevision && bottom))
                    ImGui::SetScrollHereY(1.0f);
                seenRevision = internalView.revision;
                seenSession = internalView.session;
            }
            else
            {
                const ImVec2 cp = ImGui::GetWindowPos(), cs = ImGui::GetWindowSize();
                const ImVec2 mid(cp.x + cs.x * 0.5f, cp.y + cs.y * 0.5f);
                Theme::Icon(ld, ImVec2(mid.x, mid.y - 18.0f), Theme::IconKind::Chat, Theme::TextMuted(), 14.0f);
                const char *empty = LOC("chat.empty");
                const ImVec2 es = ImGui::CalcTextSize(empty);
                ld->AddText(ImVec2(mid.x - es.x * 0.5f, mid.y + 6.0f), Theme::TextSecondary(), empty);
            }
            ImGui::PopStyleVar();
        }
        ImGui::EndChild();

        // Composer: one rounded box holding a frameless input and an accent send button.
        const ImVec2 boxMin(wp.x + boxX, wp.y + composerTop), boxMax(wp.x + boxX + boxW, wp.y + composerTop + composerH);
        d->AddRectFilled(boxMin, boxMax, Theme::CardBg(), 10.0f);
        d->AddRect(boxMin, boxMax, inputWasActive ? Theme::Accent(0.75f) : Theme::LineColor(), 10.0f, 0, 1.0f);
        const float sendW = fmaxf(76.0f, ImGui::CalcTextSize(LOC("chat.send")).x + 28.0f);
        const float sendH = composerH - 10.0f;
        ImGui::SetCursorPos(ImVec2(boxX + 2.0f, composerTop));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 13.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0, 0, 0, 0));
        ImGui::SetNextItemWidth(fmaxf(40.0f, boxW - sendW - 14.0f));
        if (focusInput) { ImGui::SetKeyboardFocusHere(); focusInput = false; }
        // CoreText owns composition; this callback synchronizes UTF-16 edits with ImGui's UTF-8 store.
        const bool enter = ImGui::InputTextWithHint("##chatInput", LOC("chat.input_hint"), input,
            sizeof(input), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways,
            NativeMenuInput::TextInputCallback);
        const ImVec2 inputMin = ImGui::GetItemRectMin(), inputMax = ImGui::GetItemRectMax();
        inputWasActive = ImGui::IsItemActive();
        NativeMenuInput::SetTextInputActive(inputWasActive, inputMin.x, inputMin.y, inputMax.x, inputMax.y);
        ImGui::PopStyleColor(3);
        ImGui::PopStyleVar(2);

        ImGui::SetCursorPos(ImVec2(boxX + boxW - sendW - 5.0f, composerTop + 5.0f));
        const bool click = ImGui::InvisibleButton("##chatSend", ImVec2(sendW, sendH));
        {
            const ImVec2 bMin = ImGui::GetItemRectMin(), bMax = ImGui::GetItemRectMax();
            const bool hasText = input[0] != 0;
            ImU32 fill = Theme::Accent(hasText ? 1.0f : 0.45f);
            if (hasText && ImGui::IsItemActive())
                fill = Theme::Accent(0.8f);
            else if (hasText && ImGui::IsItemHovered())
                fill = ImGui::GetColorU32(Theme::AccentLightVec(0.12f));
            d->AddRectFilled(bMin, bMax, fill, 7.0f);
            const char *label = LOC("chat.send");
            const ImVec2 ts = ImGui::CalcTextSize(label);
            d->AddText(ImVec2(bMin.x + (sendW - ts.x) * 0.5f, bMin.y + (sendH - ts.y) * 0.5f),
                Theme::OnAccent(), label);
        }
        if (enter || click)
        {
            if (!NativeMenuInput::TextInputComposing())
            {
                if (Send(internal, input))
                {
                    input[0] = 0; sendError = false;
                    NativeMenuInput::ClearTextInput();
                }
                else sendError = true;
            }
            focusInput = true; // Keep consecutive Enter submissions in the input, not on the button.
        }

        // Footer: byte count or send error (left), Enter hint (right).
        ImGui::PushFont(nullptr, 13.0f);
        const ImVec4 footClip(wp.x + pad, wp.y + footerTop, wp.x + ws.x - pad, wp.y + ws.y);
        const ImVec2 footPos(wp.x + pad + 2.0f, wp.y + footerTop + 2.0f);
        if (sendError)
            d->AddText(nullptr, 0.0f, footPos, Theme::Color(240, 110, 110), LOC("chat.error.send"),
                nullptr, 0.0f, &footClip);
        else
        {
            char count[64]{};
            sprintf_s(count, LOC("chat.byte_count"), static_cast<unsigned>(strlen(input)),
                static_cast<unsigned>(MaxTextBytes));
            d->AddText(nullptr, 0.0f, footPos, Theme::TextMuted(), count, nullptr, 0.0f, &footClip);
            const char *hint = LOC("chat.send_hint");
            const float hintW = ImGui::CalcTextSize(hint).x;
            if (boxW - ImGui::CalcTextSize(count).x > hintW + 24.0f)
                d->AddText(nullptr, 0.0f, ImVec2(wp.x + ws.x - pad - 2.0f - hintW, footPos.y),
                    Theme::TextMuted(), hint, nullptr, 0.0f, &footClip);
        }
        ImGui::PopFont();
    }
    else NativeMenuInput::SetTextInputActive(false);
    ImGui::End();
}
