#include "UnlockItems.h"
#include "UnlockItemsStub.h"
#include "UnlockItemsEquip.h"
#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"


namespace
{
    using namespace UnlockItems::Detail;
    constexpr uintptr_t InventoryOffset = 0x508;
    constexpr DWORD RefreshMs = 500;
    constexpr unsigned MaxSnapshots = 64;

    struct Hook
    {
        RetainedDetour detour{};
        uintptr_t site = 0;
        BYTE *code = nullptr;
        Cell *cell = nullptr;
    };

    SRWLOCK g_lock = SRWLOCK_INIT;
    Hook g_hooks[2];
    uintptr_t g_profileSlot = 0, g_catalogSlot = 0, g_armorySlot = 0;
    Snapshot *g_current = nullptr;
    UnlockItems::Diagnostics g_diagnostics{};
    DWORD g_lastAttempt = 0;
    bool g_attempted = false;
    unsigned g_snapshots = 0;

    struct Guard
    {
        Guard()
        {
            AcquireSRWLockExclusive(&g_lock);
        }

        ~Guard()
        {
            ReleaseSRWLockExclusive(&g_lock);
        }

        Guard(const Guard &) = delete;

        Guard &operator=(const Guard &) = delete;
    };

    static constexpr BYTE kQuantityPattern[] = {
        0x40, 0x53, // push    rbx
        0x48, 0x83, 0xEC, 0x30, // sub     rsp, 30h
        0x48, 0x8B, 0x05, 0, 0, 0, 0, // mov     rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor     rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x20, // mov     [rsp+38h+var_18], rax
        0x8B, 0x05, 0, 0, 0, 0, // mov     eax, cs:dword_7FF611C53078
        0x48, 0x8B, 0xD9, // mov     rbx, rcx
        0x0F, 0xAF, 0xD0, // imul    edx, eax
        0xE8, 0, 0, 0, 0, // call    sub_7FF61011E4F0
        0x85, 0xC0, // test    eax, eax
        0x78, 0, // js      short loc_7FF61011E81B
        0x48, 0x63, 0xD0, // movsxd  rdx, eax
        0x48, 0x8B, 0x83, 0xA8, 0x01, 0x00, 0x00, // mov     rax, [rbx+1A8h]
        0x48, 0x8B, 0x0C, 0xD0, // mov     rcx, [rax+rdx*8]
        0x8B, 0x15, 0, 0, 0, 0, // mov     edx, cs:dword_7FF611C53064
        0x8B, 0x41, 0x08, // mov     eax, [rcx+8]
        0x0F, 0xAF, 0xD0, // imul    edx, eax
        0x48, 0x8B, 0x41, 0x10, // mov     rax, [rcx+10h]
        0x8B, 0x08, // mov     ecx, [rax]
        0x8B, 0x05, 0, 0, 0, 0, // mov     eax, cs:dword_7FF611C5308C
        0x0F, 0xAF, 0xC1, // imul    eax, ecx
        0x3B, 0xD0, // cmp     edx, eax
        0x74, 0, // jz      short loc_7FF61011E806
        0x85, 0xD2, // test    edx, edx
        0x78, 0, // js      short loc_7FF61011E804
        0x85, 0xC0, // test    eax, eax
        0x78, 0, // js      short loc_7FF61011E806
        0x3B, 0xD0, // cmp     edx, eax
        0x0F, 0x4C, 0xC2, // cmovl   eax, edx
        0x8B, 0xD0, // mov     edx, eax
        0x8B, 0xC2, // mov     eax, edx
    };
    static constexpr char kQuantityMask[] =
            "**" // push    rbx
            "****" // sub     rsp, 30h
            "***????" // mov     rax, cs:__security_cookie
            "***" // xor     rax, rsp
            "*****" // mov     [rsp+38h+var_18], rax
            "**????" // mov     eax, cs:dword_7FF611C53078
            "***" // mov     rbx, rcx
            "***" // imul    edx, eax
            "*????" // call    sub_7FF61011E4F0
            "**" // test    eax, eax
            "*?" // js      short loc_7FF61011E81B
            "***" // movsxd  rdx, eax
            "*******" // mov     rax, [rbx+1A8h]
            "****" // mov     rcx, [rax+rdx*8]
            "**????" // mov     edx, cs:dword_7FF611C53064
            "***" // mov     eax, [rcx+8]
            "***" // imul    edx, eax
            "****" // mov     rax, [rcx+10h]
            "**" // mov     ecx, [rax]
            "**????" // mov     eax, cs:dword_7FF611C5308C
            "***" // imul    eax, ecx
            "**" // cmp     edx, eax
            "*?" // jz      short loc_7FF61011E806
            "**" // test    edx, edx
            "*?" // js      short loc_7FF61011E804
            "**" // test    eax, eax
            "*?" // js      short loc_7FF61011E806
            "**" // cmp     edx, eax
            "***" // cmovl   eax, edx
            "**" // mov     edx, eax
            "**"; // mov     eax, edx
    static_assert(sizeof(kQuantityPattern) == sizeof(kQuantityMask) - 1, "AOB/mask length mismatch");

    // IDA 0x7ff61073d618; unique in the analyzed .text.
    static constexpr BYTE kProfilePattern[] = {
        0x48, 0x8B, 0x3D, 0, 0, 0, 0, // mov     rdi, cs:qword_7FF611C47D68
        0xBA, 0xC0, 0xD7, 0x04, 0xAE, // mov     edx, 0AE04D7C0h
        0x48, 0x8D, 0x8F, 0x08, 0x05, 0x00, 0x00, // lea     rcx, [rdi+508h]
        0xE8, 0, 0, 0, 0, // call    sub_7FF61011E7A0
        0x44, 0x8D, 0x04, 0x03, // lea     r8d, [rbx+rax]
        0x41, 0xB1, 0x01, // mov     r9b, 1
        0xBA, 0xC0, 0xD7, 0x04, 0xAE, // mov     edx, 0AE04D7C0h
        0x48, 0x8D, 0x8F, 0x08, 0x05, 0x00, 0x00, // lea     rcx, [rdi+508h]
        0xE8, 0, 0, 0, 0, // call    sub_7FF61011E610
        0x41, 0xB0, 0x01, // mov     r8b, 1
    };
    static constexpr char kProfileMask[] =
            "***????" // mov     rdi, cs:qword_7FF611C47D68
            "*****" // mov     edx, 0AE04D7C0h
            "*******" // lea     rcx, [rdi+508h]
            "*????" // call    sub_7FF61011E7A0
            "****" // lea     r8d, [rbx+rax]
            "***" // mov     r9b, 1
            "*****" // mov     edx, 0AE04D7C0h
            "*******" // lea     rcx, [rdi+508h]
            "*????" // call    sub_7FF61011E610
            "***"; // mov     r8b, 1
    static_assert(sizeof(kProfilePattern) == sizeof(kProfileMask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kOwnedPattern[] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x30, 0x48, 0x8B, 0x05, 0, 0, 0, 0, 0x48, 0x33, 0xC4, 0x48, 0x89, 0x44, 0x24, 0,
        0x8B, 0x05, 0, 0, 0, 0, 0x48, 0x8B, 0xD9, 0x0F, 0xAF, 0xD0, 0xE8, 0, 0, 0, 0, 0x85, 0xC0, 0x78, 0, 0x48, 0x63,
        0xD0, 0x48, 0x8B, 0x83, 0, 0, 0, 0, 0x48, 0x8B, 0x0C, 0xD0, 0x8B, 0x15, 0, 0, 0, 0, 0x8B, 0x41, 0, 0x0F, 0xAF,
        0xD0, 0x48, 0x8B, 0x41, 0, 0x8B, 0x08, 0x8B, 0x05, 0, 0, 0, 0, 0x0F, 0xAF, 0xC1, 0x3B, 0xD0, 0x74, 0, 0x85,
        0xD2, 0x78, 0, 0x85, 0xC0, 0x78, 0, 0x3B, 0xD0, 0x0F, 0x4C, 0xC2, 0x8B, 0xD0, 0x85, 0xD2
    };
    static constexpr char kOwnedMask[] =
            "*********????*******?**????*******????***?******????******????**?******?****????******?***?***?*********";
    static constexpr BYTE kCatalogPattern[] = {
        0x48, 0x8B, 0x05, 0, 0, 0, 0, 0x4C, 0x8B, 0x80, 0xB0, 0x01, 0x00, 0x00, 0x85, 0xD2
    };
    static constexpr char kCatalogMask[] = "***????*********";
    static constexpr BYTE kArmoryPattern[] = {
        0x48, 0x8B, 0x05, 0, 0, 0, 0, 0x48, 0x8B, 0xD9, 0x48, 0x63, 0xFA, 0x48, 0xC1, 0xE7, 0x07
    };
    static constexpr char kArmoryMask[] = "***????**********";

    template<class T>
    bool Read(uintptr_t base, uintptr_t offset, T &out)
    {
        if (!base || offset > UINTPTR_MAX - base || sizeof(T) > UINTPTR_MAX - (base + offset))
        {
            SetLastError(ERROR_INVALID_ADDRESS);
            return false;
        }
        return DetourRead(base + offset, &out, sizeof(out)) != FALSE;
    }

    bool ResolveSlot(uintptr_t &slot, const BYTE *pattern, const char *mask)
    {
        if (slot) return true;
        const auto site = Memory::FindUniquePattern(GAME_MODULE, pattern, mask);
        int32_t relative = 0;
        if (!site || !Read(site, 3, relative))
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        const auto next = site + 7;
        if (relative < 0 && static_cast<uint64_t>(-static_cast<int64_t>(relative)) > next) return false;
        if (relative > 0 && static_cast<uintptr_t>(relative) > UINTPTR_MAX - next) return false;
        slot = next + static_cast<intptr_t>(relative);
        return true;
    }

    bool Resolve()
    {
        if (!g_hooks[0].site) g_hooks[0].site = Memory::FindUniquePattern(GAME_MODULE, kQuantityPattern, kQuantityMask);
        if (!g_hooks[1].site) g_hooks[1].site = Memory::FindUniquePattern(GAME_MODULE, kOwnedPattern, kOwnedMask);
        if (!g_hooks[0].site || !g_hooks[1].site ||
            !ResolveSlot(g_profileSlot, kProfilePattern, kProfileMask) ||
            !ResolveSlot(g_catalogSlot, kCatalogPattern, kCatalogMask) ||
            !ResolveSlot(g_armorySlot, kArmoryPattern, kArmoryMask))
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        return true;
    }

    struct EquipHook
    {
        RetainedDetour detour{};
        uintptr_t site = 0;
        BYTE *code = nullptr;
        GateCell *cell = nullptr;
        size_t span = 5;
    };

    EquipHook g_equipHooks[9];
    uintptr_t g_managerSlot = 0, g_enablePrototypeSlot = 0;
    constexpr const char *EquipSignatures[] = {
        "48 63 81 ? ? ? ? 4C 6B C8 36",
        "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC 20 48 63 F2",
        "48 89 5C 24 ? 55 56 57 41 54 41 55 41 56 41 57 48 8D 6C 24 ? 48 81 EC 60 01 00 00 48 8B 05 ? ? ? ? 48 33 C4 48 89 45 ? 41 8B F1",
        "48 89 54 24 ? 48 89 4C 24 ? 57 41 55",
        "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 83 EC 20 48 8B F9 33 DB 48 8B 0D ? ? ? ? 41 8B F1 49 8B E8",
        "4C 8B C2 48 8D 41 ? 4C 2B C1 4C 8B C9 41 BA 02 00 00 00",
        "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC 20 48 C7 C3 FF FF FF FF",
        "48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 54 41 56 41 57 48 83 EC 60 48 8B 05 ? ? ? ? 48 33 C4 48 89 44 24 ? 45 8B F9",
        "48 89 5C 24 ? 57 48 83 EC 50 48 8B 05 ? ? ? ? 48 33 C4 48 89 44 24 ? 48 8B DA 48 8B F9 0F 57 C0 0F 11 44 24 ? 0F 11 44 24 ? 48 89 4C 24 ? 48 89 54 24 ? C6 44 24 ? ? 8B 42 ? 89 44 24 ? 48 8B 01 FF 50 ? 44 8B C0 B2 20"
    };

    uintptr_t FindEquipSite(const char *text)
    {
        BYTE bytes[160]{};
        char mask[161]{};
        unsigned n = 0;
        auto digit = [](char c) -> int
        {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        };
        while (*text)
        {
            if (*text == ' ')
            {
                ++text;
                continue;
            }
            if (n == 160) return 0;
            if (*text == '?')
            {
                ++text;
                mask[n++] = '?';
            } else
            {
                const int hi = digit(*text++), lo = digit(*text++);
                if (hi < 0 || lo < 0) return 0;
                bytes[n] = static_cast<BYTE>((hi << 4) | lo);
                mask[n++] = '*';
            }
        }
        return n ? Memory::FindUniquePattern(GAME_MODULE, bytes, mask) : 0;
    }

    bool ResolveEquip()
    {
        static constexpr BYTE pattern[] = {
            0x4C, 0x8B, 0x15, 0, 0, 0, 0, 0x49, 0x8D, 0x8A, 0, 0, 0, 0, 0x0F, 0xBF, 0x01, 0x41, 0x3B, 0xC1, 0x74, 0,
            0x48, 0xFF, 0xC2
        };
        if (!ResolveSlot(g_managerSlot, pattern, "***????***????*******?***")) return false;
        static constexpr BYTE enablePattern[] = {
            0x48, 0x8B, 0x0D, 0, 0, 0, 0, 0x48, 0x85, 0xC9, 0x75, 0, 0x8B, 0xFB, 0x48, 0x89, 0x5D
        };
        if (!ResolveSlot(g_enablePrototypeSlot, enablePattern, "***????****?*****")) return false;
        for (unsigned i = 0; i < 9; ++i)
        {
            if (!g_equipHooks[i].site) g_equipHooks[i].site = FindEquipSite(EquipSignatures[i]);
            if (!g_equipHooks[i].site)
            {
                SetLastError(ERROR_NOT_FOUND);
                return false;
            }
        }
        {
            const EquipGuard guard;
            g_equipPointers = {g_profileSlot, g_armorySlot, g_managerSlot, g_catalogSlot, g_enablePrototypeSlot};
        }
        return true;
    }

    bool PrepareEquip(unsigned i)
    {
        auto &hook = g_equipHooks[i];
        if (hook.code) return true;
        static constexpr BYTE expected[9][7] = {
            {0x48, 0x63, 0x81, 0x80, 0, 0, 0}, {0x48, 0x89, 0x5C, 0x24, 0x08},
            {0x48, 0x89, 0x5C, 0x24, 0x18}, {0x48, 0x89, 0x54, 0x24, 0x10}, {0x48, 0x89, 0x5C, 0x24, 0x08},
            {0x4C, 0x8B, 0xC2, 0x48, 0x8D, 0x41, 0x18}, {0x48, 0x89, 0x5C, 0x24, 0x08},
            {0x48, 0x89, 0x5C, 0x24, 0x18}, {0x48, 0x89, 0x5C, 0x24, 0x18}
        };
        using Callback = void (__fastcall *)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
        const Callback callbacks[] = {
            EquipCaptureAppearance, EquipCapturePaint, EquipBeforeEnable, EquipBeforeReceive, EquipBeforeSend,
            EquipBeforeCopy, EquipCaptureKillsign, EquipObserveSerializer, EquipObserveObjectSerializer
        };
        hook.span = i == 0 || i == 5 ? 7 : 5;
        BYTE original[7]{};
        if (!DetourRead(hook.site, original, hook.span) || !EqualBytes(original, expected[i], hook.span))
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        auto *block = static_cast<BYTE *>(VirtualAlloc(nullptr, 2 * Page, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!block) return false;
        auto *cell = reinterpret_cast<GateCell *>(block + Page);
        cell->callback = reinterpret_cast<void *>(callbacks[i]);
        cell->traceContext = &g_equipTrace;
        DWORD old = 0;
        if (!BuildGate(block, cell, original, hook.span, hook.site + hook.span) ||
            !VirtualProtect(block, Page, PAGE_EXECUTE_READ, &old))
        {
            const auto error = GetLastError();
            VirtualFree(block, 0, MEM_RELEASE);
            SetLastError(error);
            return false;
        }
        hook.code = block;
        hook.cell = cell;
        g_equipCells[i] = cell;
        return true;
    }

    bool Append(Snapshot &result, uint32_t id)
    {
        if (!id) return true;
        if (result.count == MaxItems)
        {
            SetLastError(ERROR_BUFFER_OVERFLOW);
            return false;
        }
        result.ids[result.count++] = id;
        return true;
    }

    bool BuildSnapshot(Snapshot &result, uint32_t &killsigns, uint32_t &masks, uint32_t &camos)
    {
        uintptr_t profile = 0, catalog = 0, armory = 0;
        if (!Read(g_profileSlot, 0, profile) || !Read(g_catalogSlot, 0, catalog) ||
            !Read(g_armorySlot, 0, armory) || !profile || !catalog || !armory ||
            InventoryOffset > UINTPTR_MAX - profile)
        {
            SetLastError(ERROR_NOT_READY);
            return false;
        }
        result.inventory = profile + InventoryOffset;
        // Native inventory vector. Empty is allowed; inverted/misaligned bounds are not.
        uintptr_t inventory[3]{};
        if (!Read(result.inventory, 0x1A8, inventory) ||
            inventory[0] > inventory[1] || inventory[1] > inventory[2] ||
            (inventory[1] - inventory[0]) % sizeof(void *) ||
            (inventory[2] - inventory[0]) % sizeof(void *) ||
            inventory[2] - inventory[0] > 0x800000 ||
            (!inventory[0] && inventory[2]))
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        // E-catalog: Killsign row=96, ID at +32; headgear row=152, ID at +0.
        uint32_t count = 0;
        uintptr_t rows = 0;
        uintptr_t headgear[3]{};
        if (!Read(catalog, 424, count) || !Read(catalog, 432, rows) ||
            !Read(armory, 592, headgear) || !count || count > MaxItems ||
            headgear[0] > headgear[1] || headgear[1] > headgear[2] ||
            (headgear[1] - headgear[0]) % 152 || (headgear[2] - headgear[0]) % 152 ||
            !headgear[0] || headgear[2] - headgear[0] > MaxItems * 152 ||
            !rows || static_cast<uintptr_t>(count) * 96 > UINTPTR_MAX - rows)
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        killsigns = count;
        masks = static_cast<uint32_t>((headgear[1] - headgear[0]) / 152);
        if (!masks || static_cast<size_t>(killsigns) + masks + 3 > MaxItems)
        {
            SetLastError(ERROR_BUFFER_OVERFLOW);
            return false;
        }
        static constexpr uint32_t invictus[] = {645322909u, 3154206220u, 462904386u};
        for (const uint32_t id: invictus)
            if (!Append(result, id)) return false;
        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t id = 0;
            if (!Read(rows, static_cast<uintptr_t>(i) * 96 + 32, id) || !Append(result, id)) return false;
        }
        for (uint32_t i = 0; i < masks; ++i)
        {
            uint32_t id = 0;
            if (!Read(headgear[0], static_cast<uintptr_t>(i) * 152, id) || !Append(result, id)) return false;
        }
        // Camo IDs live in the native paint/charm catalog (+640), not the
        // weapon-attachment names (+408). CAMO43 uses its own inventory hash.
        camos = 0;
        // Detect reload/account switches before publishing borrowed catalog data.
        uintptr_t checkProfile = 0, checkCatalog = 0, checkArmory = 0, checkRows = 0;
        uint32_t checkCount = 0;
        uintptr_t checkHeadgear[3]{};
        if (!Read(g_profileSlot, 0, checkProfile) || !Read(g_catalogSlot, 0, checkCatalog) ||
            !Read(g_armorySlot, 0, checkArmory) || profile != checkProfile || catalog != checkCatalog ||
            armory != checkArmory || !Read(catalog, 424, checkCount) || checkCount != count ||
            !Read(catalog, 432, checkRows) || checkRows != rows ||
            !Read(armory, 592, checkHeadgear) || !EqualBytes(checkHeadgear, headgear, sizeof(headgear)))
        {
            SetLastError(ERROR_RETRY);
            return false;
        }
        // In-place heapsort: no STL, heap allocation, comparator ABI or recursion.
        auto sift = [&](uint32_t root, uint32_t end)
        {
            while (root < end / 2)
            {
                uint32_t child = root * 2 + 1;
                if (child + 1 < end && result.ids[child] < result.ids[child + 1]) ++child;
                if (result.ids[root] >= result.ids[child]) break;
                const auto value = result.ids[root];
                result.ids[root] = result.ids[child];
                result.ids[child] = value;
                root = child;
            }
        };
        for (uint32_t i = result.count / 2; i > 0; --i) sift(i - 1, result.count);
        for (uint32_t end = result.count; end > 1; --end)
        {
            const auto value = result.ids[0];
            result.ids[0] = result.ids[end - 1];
            result.ids[end - 1] = value;
            sift(0, end - 1);
        }
        uint32_t uniqueCount = 0;
        for (uint32_t i = 0; i < result.count; ++i)
            if (!uniqueCount || result.ids[i] != result.ids[uniqueCount - 1]) result.ids[uniqueCount++] = result.ids[i];
        result.count = uniqueCount;
        return true;
    }

    bool PublishSnapshot(const Snapshot &value)
    {
        if (g_current && g_current->inventory == value.inventory && g_current->count == value.count &&
            EqualBytes(g_current->ids, value.ids, value.count * sizeof(value.ids[0])))
            return true;
        if (g_snapshots == MaxSnapshots)
        {
            SetLastError(ERROR_TOO_MANY_NAMES);
            return false;
        }
        auto *snapshot = static_cast<Snapshot *>(VirtualAlloc(nullptr, sizeof(Snapshot),
                                                              MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!snapshot) return false;
        CopyBytes(snapshot, &value, sizeof(value));
        DWORD old = 0;
        if (!VirtualProtect(snapshot, sizeof(value), PAGE_READONLY, &old))
        {
            const auto error = GetLastError();
            VirtualFree(snapshot, 0, MEM_RELEASE);
            SetLastError(error);
            return false;
        }
        // Retention is deliberate: a thread already inside a stub may still hold this page.
        g_current = snapshot;
        ++g_snapshots;
        return true;
    }

    bool PrepareHook(Hook &hook, bool booleanResult)
    {
        if (hook.code) return true;
        BYTE original[6]{};
        if (!DetourRead(hook.site, original, sizeof(original))) return false;
        // Both verified entries: push rbx (2), sub rsp,30h (4). No RIP operands.
        static constexpr BYTE entry[] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x30};
        if (!EqualBytes(original, entry, sizeof(entry)))
        {
            SetLastError(ERROR_INVALID_DATA);
            return false;
        }
        auto *block = static_cast<BYTE *>(VirtualAlloc(nullptr, 2 * Page,
                                                       MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        if (!block) return false;
        auto *cell = reinterpret_cast<Cell *>(block + Page);
        DWORD old = 0;
        if (!BuildStub(block, cell, original, sizeof(original), hook.site + sizeof(original), booleanResult) ||
            !VirtualProtect(block, Page, PAGE_EXECUTE_READ, &old))
        {
            const auto error = GetLastError();
            VirtualFree(block, 0, MEM_RELEASE);
            SetLastError(error);
            return false;
        }
        hook.code = block;
        hook.cell = cell;
        return true;
    }

    bool Disable()
    {
        for (auto &hook: g_equipHooks) if (hook.cell)
            InterlockedExchange(&hook.cell->enabled, 0);
        for (auto &hook: g_hooks) if (hook.cell)
            InterlockedExchange(&hook.cell->enabled, 0);
        bool ok = true;
        DWORD error = ERROR_SUCCESS;
        for (auto &hook: g_hooks) if (!RetainedDetourDisable(&hook.detour))
        {
            ok = false;
            error = GetLastError();
        }
        for (auto &hook: g_equipHooks) if (!RetainedDetourDisable(&hook.detour))
        {
            ok = false;
            error = GetLastError();
        }
        const auto start = GetTickCount();
        for (;;)
        {
            bool busy = false;
            for (auto &hook: g_equipHooks) if (hook.cell && InterlockedCompareExchange(&hook.cell->active, 0, 0))
                busy = true;
            if (!busy) break;
            if (GetTickCount() - start >= 2000)
            {
                ok = false;
                error = ERROR_BUSY;
                break;
            }
            Sleep(1);
        }
        if (ok)
        {
            const EquipGuard guard;
            ClearEquipChoices();
        }
        if (!ok) SetLastError(error);
        return ok;
    }

    void Fail(UnlockItems::State state, DWORD error)
    {
        const bool restored = Disable();
        g_diagnostics.state = restored ? state : UnlockItems::State::RestorePending;
        g_diagnostics.error = error;
        g_diagnostics.items = g_diagnostics.killsigns = g_diagnostics.masks = g_diagnostics.weaponCamos = 0;
    }
}

void UnlockItems::Update(bool enabled)
{
    const Guard guard;
    if (!enabled)
    {
        if (g_diagnostics.state != State::Off)
        {
            const bool restored = Disable();
            g_diagnostics.state = restored ? State::Off : State::RestorePending;
            g_diagnostics.error = restored ? ERROR_SUCCESS : GetLastError();
            g_diagnostics.items = g_diagnostics.killsigns = g_diagnostics.masks = g_diagnostics.weaponCamos = 0;
        }
        g_attempted = false;
        return;
    }
    const DWORD now = GetTickCount();
    if (g_attempted && now - g_lastAttempt < RefreshMs) return;
    g_attempted = true;
    g_lastAttempt = now;
    if (!Resolve() || !ResolveEquip())
    {
        Fail(State::SignatureMissing, GetLastError());
        return;
    }
    Snapshot next{};
    uint32_t killsigns = 0, masks = 0, camos = 0;
    if (!BuildSnapshot(next, killsigns, masks, camos) || !PublishSnapshot(next))
    {
        Fail(State::CatalogUnavailable, GetLastError());
        return;
    }
    for (unsigned i = 0; i < 2; ++i)
    {
        auto &hook = g_hooks[i];
        if (!PrepareHook(hook, i == 1) ||
            !RetainedDetourEnable(&hook.detour, hook.site, hook.code, 6))
        {
            Fail(State::HookError, GetLastError());
            return;
        }
        // Enabled remains zero until every trampoline and snapshot is published.
        hook.cell->trampoline = hook.detour.trampoline;
        InterlockedExchangePointer(reinterpret_cast<PVOID volatile *>(&hook.cell->snapshot), g_current);
    }
    for (unsigned i = 0; i < 9; ++i)
    {
        auto &hook = g_equipHooks[i];
        if (!PrepareEquip(i) || !RetainedDetourEnable(&hook.detour, hook.site, hook.code, hook.span))
        {
            Fail(State::HookError, GetLastError());
            return;
        }
    }
    for (auto &hook: g_equipHooks)
        InterlockedExchange(&hook.cell->enabled, 1);
    for (auto &hook: g_hooks)
        InterlockedExchange(&hook.cell->enabled, 1);
    g_diagnostics.state = State::ReadyLocal;
    g_diagnostics.error = ERROR_SUCCESS;
    g_diagnostics.items = next.count;
    g_diagnostics.killsigns = killsigns;
    g_diagnostics.masks = masks;
    g_diagnostics.weaponCamos = camos;
}

bool UnlockItems::TryUninstall()
{
    const Guard guard;
    const bool restored = Disable();
    g_diagnostics.state = restored ? State::Off : State::RestorePending;
    g_diagnostics.error = restored ? ERROR_SUCCESS : GetLastError();
    g_diagnostics.items = g_diagnostics.killsigns = g_diagnostics.masks = g_diagnostics.weaponCamos = 0;
    g_attempted = false;
    SetLastError(g_diagnostics.error);
    return restored;
}

UnlockItems::Diagnostics UnlockItems::GetDiagnostics()
{
    const Guard guard;
    auto result = g_diagnostics;
    for (unsigned i = 0; i < 2; ++i)
    {
        if (!g_hooks[i].cell) continue;
        result.queries[i] = static_cast<uint32_t>(InterlockedCompareExchange(&g_hooks[i].cell->queries, 0, 0));
        result.overrides[i] = static_cast<uint32_t>(InterlockedCompareExchange(&g_hooks[i].cell->overrides, 0, 0));
    }
    for (unsigned i = 0; i < 9; ++i)
    {
        if (!g_equipHooks[i].cell) continue;
        result.equipCalls[i] = static_cast<uint32_t>(InterlockedCompareExchange(&g_equipHooks[i].cell->calls, 0, 0));
        result.equipChanges[i] = static_cast<uint32_t>(
            InterlockedCompareExchange(&g_equipHooks[i].cell->changed, 0, 0));
    }
    {
        const EquipGuard traceGuard;
        result.traceCount = g_equipTrace.count;
        const auto available = result.traceCount < TraceCapacity ? result.traceCount : TraceCapacity;
        for (uint32_t i = 0; i < available; ++i)
        {
            const auto &record = g_equipTrace.records[(result.traceCount - 1 - i) % TraceCapacity];
            if (!result.lastSerializer.event && (record.stage == 2 || record.stage == 3))
                result.lastSerializer = record;
            if (!result.lastReceived32.event && record.stage == 4) result.lastReceived32 = record;
        }
    }
    return result;
}
