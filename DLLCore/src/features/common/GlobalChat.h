#pragma once
#include <Windows.h>
#include <stdint.h>
#include <string.h>

// Channel between the DLL backend and its chat window. No game pointers
// cross this mapping. The backend relaxes the verified local receive gate to 1024 bytes.
namespace GlobalChat
{
    // Experimental local send ceiling: native ChatRequest allows up to 1024 bytes.
    // The matching local receive patch does not change server checks or remote clients.
    constexpr unsigned MaxTextBytes = 1024;
    constexpr unsigned HistoryCapacity = 128;
    constexpr unsigned SendQueueCapacity = 16;
    constexpr LONG ProtocolVersion = 4;
    constexpr wchar_t MemoryName[] = L"Local\\KyrillosGlobalChatV4";
    enum class Status : LONG
    {
        Waiting, Ready, Queued, Submitted, Offline, InvalidText, NativeError,
        SignatureMissing, BridgeMissing, HookError, WaitingForCallback
    };
    struct Message
    {
        uint64_t identity;
        char author[128];
        char text[MaxTextBytes + 1];
    };
    struct Snapshot
    {
        uint64_t revision;
        uint64_t session;
        uint64_t nativeCallbacks;
        LONG count;
        Status status;
        DWORD backendError;
        DWORD callbackThreadId;
        Message messages[HistoryCapacity]; // chronological, oldest first
    };
    struct Bridge
    {
        volatile LONG version;
        volatile LONG lock;
        DWORD ownerPid;
        DWORD reserved;
        volatile LONG64 heartbeat;
        Snapshot view;
        LONG pending; // number of FIFO entries; protected by lock
        char outgoing[MaxTextBytes + 1]; // oldest pending entry
        char queued[SendQueueCapacity - 1][MaxTextBytes + 1];
    };
    struct Client { HANDLE mapping; Bridge *bridge; };
    inline void Disconnect(Client &client)
    {
        if (client.bridge) UnmapViewOfFile(client.bridge);
        if (client.mapping) CloseHandle(client.mapping);
        client = {};
    }
    inline bool Connect(Client &client)
    {
        if (client.bridge) return true;
        client.mapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, MemoryName);
        if (!client.mapping) return false;
        client.bridge = static_cast<Bridge *>(MapViewOfFile(client.mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Bridge)));
        if (!client.bridge)
        {
            const DWORD error = GetLastError();
            Disconnect(client);
            SetLastError(error);
            return false;
        }
        return true;
    }
    inline bool Live(Bridge *bridge)
    {
        if (!bridge || bridge->version != ProtocolVersion) return false;
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG last = static_cast<ULONGLONG>(InterlockedCompareExchange64(&bridge->heartbeat, 0, 0));
        return last && now >= last && now - last < 3000;
    }
    inline bool Read(Client &client, Snapshot &out)
    {
        if (!Connect(client)) return false;
        Bridge *bridge = client.bridge;
        if (!Live(bridge)) { Disconnect(client); return false; }
        if (InterlockedCompareExchange(&bridge->lock, 1, 0)) return false;
        memcpy(&out, &bridge->view, sizeof(out));
        InterlockedExchange(&bridge->lock, 0);
        if (out.count < 0 || out.count > static_cast<LONG>(HistoryCapacity))
        { Disconnect(client); return false; }
        for (LONG i = 0; i < out.count; ++i)
        {
            out.messages[i].author[127] = 0;
            out.messages[i].text[MaxTextBytes] = 0;
        }
        return true;
    }
    inline bool ValidText(const char *text, SIZE_T &length)
    {
        length = 0;
        if (!text) return false;
        bool nonspace = false;
        while (length <= MaxTextBytes && text[length])
        {
            const unsigned char c = static_cast<unsigned char>(text[length]);
            if (c < 0x20 || c == 0x7f) return false;
            if (c != ' ') nonspace = true;
            ++length;
        }
        wchar_t check[MaxTextBytes + 1];
        return nonspace && length <= MaxTextBytes &&
               MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, static_cast<int>(length),
                                   check, MaxTextBytes + 1) > 0;
    }
    inline bool Send(Client &client, const char *text)
    {
        SIZE_T length = 0;
        if (!ValidText(text, length) || !Connect(client) || !Live(client.bridge)) return false;
        Bridge *bridge = client.bridge;
        if (InterlockedCompareExchange(&bridge->lock, 1, 0)) return false;
        const Status status = bridge->view.status;
        const bool ready = (status == Status::Ready || status == Status::Queued ||
                            status == Status::Submitted || status == Status::InvalidText) &&
                           bridge->pending >= 0 &&
                           bridge->pending < static_cast<LONG>(SendQueueCapacity);
        if (ready)
        {
            char *destination = bridge->pending ? bridge->queued[bridge->pending - 1] : bridge->outgoing;
            memcpy(destination, text, length + 1);
            ++bridge->pending;
            bridge->view.status = Status::Queued;
        }
        InterlockedExchange(&bridge->lock, 0);
        return ready;
    }
    inline const char *StatusKey(Status status)
    {
        switch (status)
        {
        case Status::Ready: return "chat.status.ready";
        case Status::Queued: return "chat.status.queued";
        case Status::Submitted: return "chat.status.submitted";
        case Status::Offline: return "chat.status.offline";
        case Status::InvalidText: return "chat.status.invalid";
        case Status::NativeError: return "chat.status.error";
        case Status::SignatureMissing: return "chat.status.signature";
        case Status::BridgeMissing: return "chat.status.bridge";
        case Status::HookError: return "chat.status.hook";
        case Status::WaitingForCallback: return "chat.status.callback";
        default: return "chat.status.waiting";
        }
    }
    void Tick();
    bool TryShutdown();
    void RenderWindow();
    void ToggleWindow();
}
