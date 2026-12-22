#include "ZombieEvent.h"
#include "features/common/RetainedDetour.h"
#include "features.h"
#include "memory.h"
#include "utils/DllLogger.h"
#include <Windows.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>

bool ZombieEvent::allWeaponsEnabled = false;

namespace
{
    using ZombieEvent::State;

    // IDA (WindowsEntryPoint.Windows_W10.exe): weapon list sub_7FF61084EAE0 and loadout
    // validator sub_7FF610117F40 accept a weapon only when armory property 0x7A8A2B33
    // (class mask) has bit (1 << loadout[class].+0x7C). The zombie TLE switches the
    // current class to the class named by string hash 0x9FCA3253 (sub_7FF6105F7730).
    // Values decode as float bits = stored * dword_7FF611C5306C and encode as
    // stored = bits * dword_7FF611C53070 (ArmoryDatabase_ParseArmoryBin ORs 0x800 the same way).
    constexpr uint32_t kClassMaskKey = 0x7A8A2B33u;
    constexpr uint32_t kZombieClassNameHash = 0x9FCA3253u;

    // Armory database layout.
    constexpr uintptr_t kWeaponsBegin = 0xD8, kWeaponsEnd = 0xE0, kWeaponStride = 0x128;
    constexpr uintptr_t kWeaponKeysBegin = 0x00, kWeaponKeysEnd = 0x08, kWeaponValuesBegin = 0x18;
    constexpr uintptr_t kClassesBegin = 0x1C8, kClassesEnd = 0x1D0, kClassStride = 0x58;
    constexpr uintptr_t kStringSize = 0x10, kStringCapacity = 0x18; // MSVC std::string
    // Profile (qword_7FF611C47D68): inventory +0x508, per-class loadouts at inventory +0x60.
    constexpr uintptr_t kLoadoutsBegin = 0x568, kLoadoutsEnd = 0x570, kLoadoutStride = 0xD8;
    constexpr uintptr_t kLoadoutClassType = 0x7C;
    // Sorted string table used by sub_7FF6107B2020: {uint32 hash; pad; const char *text}.
    constexpr uintptr_t kStringEntryStride = 0x10, kStringEntryText = 0x08;

    constexpr size_t kMaxWeapons = 4096, kMaxKeys = 4096, kMaxClasses = 256;
    constexpr size_t kMaxStrings = 1u << 20;
    constexpr size_t kMaxNameLength = 63;
    constexpr ULONGLONG kRefreshMs = 2000, kResolveRetryMs = 10000;

    // Armory database global; same signature as UnlockItems/CorePropertiesModifier.
    constexpr BYTE kArmoryPattern[] = {
        0x48, 0x8B, 0x05, 0, 0, 0, 0, // mov     rax, cs:g_ArmoryDatabase
        0x48, 0x8B, 0xD9, // mov     rbx, rcx
        0x48, 0x63, 0xFA, // movsxd  rdi, edx
        0x48, 0xC1, 0xE7, 0x07, // shl     rdi, 7
    };
    constexpr char kArmoryMask[] = "***????**********";
    static_assert(sizeof(kArmoryPattern) == sizeof(kArmoryMask) - 1, "AOB/mask length mismatch");

    // IDA 0x7ff61073d618; same signature as UnlockItems kProfilePattern.
    constexpr BYTE kProfilePattern[] = {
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
    constexpr char kProfileMask[] =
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

    // IDA 0x7ff6107b2034 (sub_7FF6107B2020, string table lookup); unique.
    constexpr BYTE kStringPattern[] = {
        0x4C, 0x8B, 0x0D, 0, 0, 0, 0, // mov     r9, cs:qword_7FF611C4E3D0
        0x48, 0x8B, 0xDA, // mov     rbx, rdx
        0x4C, 0x8B, 0x15, 0, 0, 0, 0, // mov     r10, qword ptr cs:xmmword_7FF611C4E3D8
        0x4D, 0x3B, 0xCA, // cmp     r9, r10
        0x74, 0, // jz      short loc_7FF6107B20BA
        0x49, 0x8B, 0xC2, // mov     rax, r10
        0x49, 0x8B, 0xD1, // mov     rdx, r9
        0x49, 0x2B, 0xC1, // sub     rax, r9
        0x48, 0xC1, 0xF8, 0x04, // sar     rax, 4
    };
    constexpr char kStringMask[] =
            "***????" // mov     r9, cs:qword_7FF611C4E3D0
            "***" // mov     rbx, rdx
            "***????" // mov     r10, qword ptr cs:xmmword_7FF611C4E3D8
            "***" // cmp     r9, r10
            "*?" // jz      short loc_7FF6107B20BA
            "***" // mov     rax, r10
            "***" // mov     rdx, r9
            "***" // sub     rax, r9
            "****"; // sar     rax, 4
    static_assert(sizeof(kStringPattern) == sizeof(kStringMask) - 1, "AOB/mask length mismatch");

    // IDA 0x7ff6105ec68a (ArmoryDatabase_ParseArmoryBin, class-mask fixup); unique.
    // Encode key at +2 (next +6), decode key at +63 (next +67).
    constexpr BYTE kKeyPattern[] = {
        0x8B, 0x05, 0, 0, 0, 0, // mov     eax, cs:dword_7FF611C53070
        0x0F, 0xAF, 0x44, 0x24, 0, // imul    eax, [rsp+var]
        0x89, 0x85, 0, 0, 0, 0, // mov     [rbp+var], eax
        0xF3, 0x0F, 0x10, 0x85, 0, 0, 0, 0, // movss   xmm0, [rbp+var]
        0xF3, 0x0F, 0x11, 0x04, 0x99, // movss   dword ptr [rcx+rbx*4], xmm0
        0x48, 0x8B, 0x06, // mov     rax, [rsi]
        0x81, 0x3C, 0x98, 0x33, 0x2B, 0x8A, 0x7A, // cmp     dword ptr [rax+rbx*4], 7A8A2B33h
        0x0F, 0x85, 0, 0, 0, 0, // jnz     loc_7FF6105EC742
        0x48, 0x8B, 0x46, 0x18, // mov     rax, [rsi+18h]
        0xF3, 0x0F, 0x10, 0x04, 0x98, // movss   xmm0, dword ptr [rax+rbx*4]
        0xF3, 0x0F, 0x11, 0x44, 0x24, 0, // movss   dword ptr [rsp+var], xmm0
        0x8B, 0x05, 0, 0, 0, 0, // mov     eax, cs:dword_7FF611C5306C
    };
    constexpr char kKeyMask[] =
            "**????" // mov     eax, cs:dword_7FF611C53070
            "****?" // imul    eax, [rsp+var]
            "**????" // mov     [rbp+var], eax
            "****????" // movss   xmm0, [rbp+var]
            "*****" // movss   dword ptr [rcx+rbx*4], xmm0
            "***" // mov     rax, [rsi]
            "*******" // cmp     dword ptr [rax+rbx*4], 7A8A2B33h
            "**????" // jnz     loc_7FF6105EC742
            "****" // mov     rax, [rsi+18h]
            "*****" // movss   xmm0, dword ptr [rax+rbx*4]
            "*****?" // movss   dword ptr [rsp+var], xmm0
            "**????"; // mov     eax, cs:dword_7FF611C5306C
    static_assert(sizeof(kKeyPattern) == sizeof(kKeyMask) - 1, "AOB/mask length mismatch");
    static_assert(sizeof(kKeyPattern) == 67, "decode key displacement is at +63");

    struct Record
    {
        uintptr_t address; // class-mask value slot inside the armory database
        uint32_t original; // stored (encoded) value before our write
        uint32_t written; // stored (encoded) value we wrote
    };

    SRWLOCK g_lock = SRWLOCK_INIT;
    uintptr_t g_armorySlot = 0, g_profileSlot = 0, g_stringSlot = 0, g_decodeSlot = 0, g_encodeSlot = 0;
    bool g_resolveAttempted = false;
    ULONGLONG g_lastResolve = 0, g_lastRefresh = 0;
    uintptr_t g_boundArmory = 0, g_boundWeapons = 0;
    int g_boundBit = -1;
    std::vector<Record> g_records;
    ZombieEvent::Status g_status{State::Off, 0, -1};
    State g_loggedState = State::Off;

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

    template<class T>
    bool Read(uintptr_t address, T &out)
    {
        if (address < 0x10000)
        {
            SetLastError(ERROR_INVALID_ADDRESS);
            return false;
        }
        return DetourRead(address, &out, sizeof(out)) != FALSE;
    }

    bool Write32(uintptr_t address, uint32_t value)
    {
        SIZE_T written = 0;
        return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(address), &value, sizeof(value),
                                  &written) && written == sizeof(value);
    }

    bool ResolveRip(uintptr_t &slot, uintptr_t site, uintptr_t displacementOffset, uintptr_t nextOffset)
    {
        int32_t relative = 0;
        if (!Read(site + displacementOffset, relative)) return false;
        slot = site + nextOffset + static_cast<intptr_t>(relative);
        return true;
    }

    bool Resolve(ULONGLONG now)
    {
        if (g_armorySlot && g_profileSlot && g_stringSlot && g_decodeSlot && g_encodeSlot) return true;
        if (g_resolveAttempted && now - g_lastResolve < kResolveRetryMs) return false;
        g_resolveAttempted = true;
        g_lastResolve = now;
        const uintptr_t armorySite = Memory::FindUniquePattern(GAME_MODULE, kArmoryPattern, kArmoryMask);
        const uintptr_t profileSite = Memory::FindUniquePattern(GAME_MODULE, kProfilePattern, kProfileMask);
        const uintptr_t stringSite = Memory::FindUniquePattern(GAME_MODULE, kStringPattern, kStringMask);
        const uintptr_t keySite = Memory::FindUniquePattern(GAME_MODULE, kKeyPattern, kKeyMask);
        if (!armorySite || !profileSite || !stringSite || !keySite) return false;
        uintptr_t armory = 0, profile = 0, strings = 0, encode = 0, decode = 0;
        if (!ResolveRip(armory, armorySite, 3, 7) || !ResolveRip(profile, profileSite, 3, 7) ||
            !ResolveRip(strings, stringSite, 3, 7) || !ResolveRip(encode, keySite, 2, 6) ||
            !ResolveRip(decode, keySite, 63, 67))
            return false;
        g_armorySlot = armory;
        g_profileSlot = profile;
        g_stringSlot = strings;
        g_encodeSlot = encode;
        g_decodeSlot = decode;
        return true;
    }

    void SetStatus(State state)
    {
        g_status.state = state;
        g_status.patchedWeapons = static_cast<uint32_t>(g_records.size());
        g_status.zombieClassBit = g_boundBit;
        if (state == g_loggedState) return;
        g_loggedState = state;
        char line[96];
        sprintf_s(line, "state=%d patched=%u bit=%d", static_cast<int>(state),
                  static_cast<unsigned>(g_records.size()), g_boundBit);
        DllLogger::Log("ZOMBIE:WEAPONS", line);
    }

    // Reads a NUL-terminated string of 1..63 characters.
    bool ReadName(uintptr_t address, char (&out)[kMaxNameLength + 1], size_t &length)
    {
        length = 0;
        while (length < kMaxNameLength)
        {
            char c = 0;
            if (!Read(address + length, c)) return false;
            if (!c) break;
            out[length++] = c;
        }
        out[length] = 0;
        return length > 0 && length < kMaxNameLength;
    }

    // Class-type bit of the zombie class (loadout[zombieClass].+0x7C), or -1.
    int FindZombieClassBit(uintptr_t armory)
    {
        uintptr_t table = 0, tableEnd = 0;
        if (!Read(g_stringSlot, table) || !Read(g_stringSlot + 8, tableEnd) || !table || tableEnd <= table ||
            (tableEnd - table) % kStringEntryStride)
            return -1;
        const size_t count = (tableEnd - table) / kStringEntryStride;
        if (count > kMaxStrings) return -1;
        size_t lo = 0, hi = count;
        while (lo < hi)
        {
            const size_t mid = lo + (hi - lo) / 2;
            uint32_t hash = 0;
            if (!Read(table + mid * kStringEntryStride, hash)) return -1;
            if (hash < kZombieClassNameHash) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= count) return -1;
        uint32_t found = 0;
        uintptr_t text = 0;
        if (!Read(table + lo * kStringEntryStride, found) || found != kZombieClassNameHash ||
            !Read(table + lo * kStringEntryStride + kStringEntryText, text))
            return -1;
        char name[kMaxNameLength + 1]{};
        size_t nameLength = 0;
        if (!ReadName(text, name, nameLength)) return -1;

        uintptr_t classes = 0, classesEnd = 0;
        if (!Read(armory + kClassesBegin, classes) || !Read(armory + kClassesEnd, classesEnd) || !classes ||
            classesEnd <= classes || (classesEnd - classes) % kClassStride)
            return -1;
        const size_t classCount = (classesEnd - classes) / kClassStride;
        if (classCount > kMaxClasses) return -1;
        size_t classIndex = classCount;
        for (size_t i = 0; i < classCount; ++i)
        {
            const uintptr_t entry = classes + i * kClassStride;
            uint64_t size = 0, capacity = 0;
            if (!Read(entry + kStringSize, size) || !Read(entry + kStringCapacity, capacity)) return -1;
            if (size != nameLength) continue;
            uintptr_t data = entry;
            if (capacity >= 16 && !Read(entry, data)) return -1;
            char candidate[kMaxNameLength + 1]{};
            if (data < 0x10000 || !DetourRead(data, candidate, nameLength)) return -1;
            if (memcmp(candidate, name, nameLength) == 0)
            {
                classIndex = i;
                break;
            }
        }
        if (classIndex == classCount) return -1;

        uintptr_t profile = 0, loadouts = 0, loadoutsEnd = 0;
        if (!Read(g_profileSlot, profile) || !Read(profile + kLoadoutsBegin, loadouts) ||
            !Read(profile + kLoadoutsEnd, loadoutsEnd) || !loadouts || loadoutsEnd <= loadouts ||
            (loadoutsEnd - loadouts) % kLoadoutStride)
            return -1;
        if (classIndex >= (loadoutsEnd - loadouts) / kLoadoutStride) return -1;
        int32_t classType = -1;
        if (!Read(loadouts + classIndex * kLoadoutStride + kLoadoutClassType, classType)) return -1;
        return classType >= 0 && classType <= 30 ? classType : -1;
    }

    bool DecodeMask(uint32_t stored, uint32_t decode, int32_t &mask)
    {
        const uint32_t bits = stored * decode;
        float value = 0.0f;
        memcpy(&value, &bits, sizeof(value));
        if (!isfinite(value) || value < 0.0f || value > 1073741824.0f) return false;
        mask = static_cast<int32_t>(value); // cvttss2si, same as the game
        return true;
    }

    uint32_t EncodeMask(int32_t mask, uint32_t encode)
    {
        const float value = static_cast<float>(mask);
        uint32_t bits = 0;
        memcpy(&bits, &value, sizeof(bits));
        return bits * encode;
    }

    // Writes every record back to its original value while the same database is live.
    // A record whose slot no longer holds our value belongs to the game again and is dropped.
    bool RestoreLocked()
    {
        if (g_records.empty())
        {
            g_boundBit = -1;
            return true;
        }
        uintptr_t armory = 0, weapons = 0;
        const bool sameDatabase = g_armorySlot && Read(g_armorySlot, armory) && armory == g_boundArmory &&
                                  Read(armory + kWeaponsBegin, weapons) && weapons == g_boundWeapons;
        if (!sameDatabase)
        {
            // The patched database was replaced; never write into its old memory.
            g_records.clear();
            g_boundBit = -1;
            return true;
        }
        std::vector<Record> kept;
        for (const Record &record: g_records)
        {
            uint32_t current = 0;
            if (!Read(record.address, current))
            {
                kept.push_back(record);
                continue;
            }
            if (current != record.written) continue;
            if (!Write32(record.address, record.original)) kept.push_back(record);
        }
        g_records.swap(kept);
        if (g_records.empty()) g_boundBit = -1;
        return g_records.empty();
    }

    // Adds the zombie class bit to every weapon class mask that lacks it.
    bool ApplyLocked(uintptr_t weapons, size_t weaponCount, int bit, uint32_t decode, uint32_t encode)
    {
        bool ok = true;
        std::vector<uint32_t> keys;
        for (size_t i = 0; i < weaponCount; ++i)
        {
            const uintptr_t weapon = weapons + i * kWeaponStride;
            uintptr_t keysBegin = 0, keysEnd = 0, values = 0;
            if (!Read(weapon + kWeaponKeysBegin, keysBegin) || !Read(weapon + kWeaponKeysEnd, keysEnd) ||
                !Read(weapon + kWeaponValuesBegin, values))
            {
                ok = false;
                continue;
            }
            if (!keysBegin || !values || keysEnd <= keysBegin || (keysEnd - keysBegin) % sizeof(uint32_t)) continue;
            const size_t keyCount = (keysEnd - keysBegin) / sizeof(uint32_t);
            if (keyCount > kMaxKeys) continue;
            keys.resize(keyCount);
            if (!DetourRead(keysBegin, keys.data(), keyCount * sizeof(uint32_t)))
            {
                ok = false;
                continue;
            }
            size_t slot = keyCount;
            for (size_t k = 0; k < keyCount; ++k)
            {
                if (keys[k] == kClassMaskKey)
                {
                    slot = k;
                    break;
                }
            }
            if (slot == keyCount) continue;
            const uintptr_t address = values + slot * sizeof(uint32_t);
            uint32_t stored = 0;
            if (!Read(address, stored))
            {
                ok = false;
                continue;
            }
            size_t existing = g_records.size();
            for (size_t r = 0; r < g_records.size(); ++r)
            {
                if (g_records[r].address == address)
                {
                    existing = r;
                    break;
                }
            }
            if (existing < g_records.size())
            {
                if (stored == g_records[existing].written) continue; // still ours
                g_records.erase(g_records.begin() + static_cast<ptrdiff_t>(existing)); // game rewrote it
            }
            int32_t mask = 0;
            if (!DecodeMask(stored, decode, mask)) continue;
            const int32_t wanted = mask | (1 << bit);
            if (wanted == mask) continue;
            if (static_cast<int32_t>(static_cast<float>(wanted)) != wanted) continue; // not exact as float
            const uint32_t written = EncodeMask(wanted, encode);
            if (!Write32(address, written))
            {
                ok = false;
                continue;
            }
            g_records.push_back({address, stored, written});
        }
        return ok;
    }
} // namespace

void ZombieEvent::Update(bool enabled)
{
    Guard guard;
    if (!enabled)
    {
        if (g_records.empty() && g_status.state == State::Off) return;
        const bool restored = RestoreLocked();
        SetStatus(restored ? State::Off : State::WriteFailed);
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (g_status.state != State::Off && now - g_lastRefresh < kRefreshMs) return;
    g_lastRefresh = now;
    if (!Resolve(now))
    {
        SetStatus(State::SignatureMissing);
        return;
    }
    uint32_t decode = 0, encode = 0;
    uintptr_t armory = 0, weapons = 0, weaponsEnd = 0;
    if (!Read(g_decodeSlot, decode) || !Read(g_encodeSlot, encode) || (decode & 1u) == 0 ||
        decode * encode != 1u || !Read(g_armorySlot, armory) || !Read(armory + kWeaponsBegin, weapons) ||
        !Read(armory + kWeaponsEnd, weaponsEnd) || !weapons || weaponsEnd <= weapons ||
        (weaponsEnd - weapons) % kWeaponStride || (weaponsEnd - weapons) / kWeaponStride > kMaxWeapons)
    {
        SetStatus(State::WaitingForData);
        return;
    }
    if (armory != g_boundArmory || weapons != g_boundWeapons)
    {
        // A new database generation: the old records point into freed memory.
        g_records.clear();
        g_boundArmory = armory;
        g_boundWeapons = weapons;
        g_boundBit = -1;
    }
    const int bit = FindZombieClassBit(armory);
    if (bit < 0)
    {
        SetStatus(State::WaitingForData);
        return;
    }
    if (g_boundBit >= 0 && bit != g_boundBit && !RestoreLocked())
    {
        SetStatus(State::WriteFailed);
        return;
    }
    g_boundBit = bit;
    const bool ok = ApplyLocked(weapons, (weaponsEnd - weapons) / kWeaponStride, bit, decode, encode);
    SetStatus(ok ? State::Active : State::WriteFailed);
}

bool ZombieEvent::TryUninstall()
{
    Guard guard;
    const bool restored = RestoreLocked();
    SetStatus(restored ? State::Off : State::WriteFailed);
    if (!restored) SetLastError(ERROR_RETRY);
    return restored;
}

ZombieEvent::Status ZombieEvent::GetStatus()
{
    Guard guard;
    return g_status;
}
