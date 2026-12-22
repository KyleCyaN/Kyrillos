#include "Bootstrap.h"
#include "AntiDebugger.h"
#include "Encrypto.h"
#include "Obfuscator.h"
#include "PEUtils.h"
#include "WhiteBoxAES.h"
#include "CheckedCrypto.h"
#include "PackageFormat.h"
#include "ZstdCompress.h"
#include <windows.h>
#include <bcrypt.h>
#include <mutex>
#include <unordered_map>

namespace Encrypto::Bootstrap
{
    static constexpr size_t SESSION_KEY_SIZE = 64;

    struct CacheEntry
    {
        std::vector<uint8_t> encrypted;
    };

    static std::unordered_map<std::string, CacheEntry> g_EmbeddedDlls;
    static std::mutex g_CacheMutex;
    static uint8_t g_SessionKey[SESSION_KEY_SIZE];
    static uint8_t g_SessionKeyMask; // runtime XOR obfuscation
    static uint32_t g_TextCrcBaseline = 0; // pre-computed by Packer
    struct ClearVectorOnExit
    {
        std::vector<uint8_t> &bytes;

        ~ClearVectorOnExit()
        {
            if (!bytes.empty())SecureZero(bytes.data(), bytes.size());
        }
    };

    struct ClearSessionOnFailure
    {
        uint8_t previous[SESSION_KEY_SIZE];
        uint8_t mask = g_SessionKeyMask;
        uint32_t crc = g_TextCrcBaseline;
        bool committed = false;

        ClearSessionOnFailure()
        {
            memcpy(previous, g_SessionKey, sizeof(previous));
        }

        ~ClearSessionOnFailure()
        {
            if (!committed)
            {
                memcpy(g_SessionKey, previous, sizeof(previous));
                g_SessionKeyMask = mask;
                g_TextCrcBaseline = crc;
            }
            SecureZero(previous, sizeof(previous));
        }
    };

    static void XorWithSessionKey(std::vector<uint8_t> &data)
    {
        for (size_t i = 0; i < data.size(); ++i)
            data[i] ^= (g_SessionKey[i % SESSION_KEY_SIZE] ^ g_SessionKeyMask);
    }

    std::vector<uint8_t> GetEmbeddedDll(const std::string &fileName)
    {
        const auto observed = AntiDebugger::ObserveAttachedDebugger();
        AntiDebugger::LogObservation("embedded plaintext access", observed);
        if (!AntiDebugger::AllowsOwnOperation(observed))
        {
            SetLastError(ERROR_ACCESS_DENIED);
            return {};
        }
        std::vector<uint8_t> result;
        {
            std::lock_guard<std::mutex> lock(g_CacheMutex);
            auto it = g_EmbeddedDlls.find(fileName);
            if (it != g_EmbeddedDlls.end())
            {
                result = it->second.encrypted;
                XorWithSessionKey(result);
            }
        }
        return result;
    }

    bool Init()
    {
        OBF_BRANCH
        if (!AntiDebugger::RunAll())
        {
            return false;
        }

        std::unique_lock<std::mutex> cacheLock(g_CacheMutex);
        ClearSessionOnFailure sessionGuard;
        NTSTATUS genStatus = BCryptGenRandom(nullptr, g_SessionKey, SESSION_KEY_SIZE,
                                             BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (genStatus < 0)
        {
            return false;
        }
        // Obfuscate session key in memory
        if (!CheckedRandom(&g_SessionKeyMask, 1))
        {
            SecureZero(g_SessionKey, sizeof(g_SessionKey));
            return false;
        }
        for (size_t i = 0; i < SESSION_KEY_SIZE; ++i)
            g_SessionKey[i] ^= g_SessionKeyMask;

        const HMODULE hMod = GetModuleHandleW(nullptr);
        const HRSRC hRes = FindResourceW(hMod, MAKEINTRESOURCEW(IDR_PACKAGE),
                                         reinterpret_cast<LPCWSTR>(RT_RCDATA));
        if (!hRes)
        {
            // The unpackaged Debug path updates no cache; keep any previous session
            // paired with its existing ciphertext rather than committing a new key.
            return true;
        }

        const HGLOBAL hGlobal = LoadResource(hMod, hRes);
        if (!hGlobal)
        {
            return false;
        }

        const uint8_t *pkgPtr = static_cast<const uint8_t *>(LockResource(hGlobal));
        const DWORD pkgSize = SizeofResource(hMod, hRes);
        if (!pkgPtr || pkgSize == 0)
            return false;

        static constexpr size_t FIXED_HDR_SIZE =
                4 + 4 + 4 + 4 + WhiteBoxAES::TOTAL_TABLE_SIZE;
        if (pkgSize < FIXED_HDR_SIZE)
            return false;

        PackageFormat::Cursor cursor(pkgPtr, pkgSize);
        uint32_t magic = 0, version = 0, numFiles = 0;
        if (!cursor.read(magic) || magic != PACKAGE_MAGIC || !cursor.read(version) ||
            (version != 1 && version != PACKAGE_VERSION) || !cursor.read(numFiles) ||
            numFiles > PackageFormat::MaxFiles || !cursor.read(g_TextCrcBaseline))
            return false;
        // v1 is explicitly legacy, unauthenticated metadata. Invalid old peKey
        // envelopes are never reinterpreted or repaired by the reader.
        const uint8_t *wbTables = nullptr;
        if (!cursor.take(WhiteBoxAES::TOTAL_TABLE_SIZE, wbTables)) return false;
        std::vector<PackedFileEntry> entries;
        entries.reserve(numFiles);
        size_t totalBytes = 0;
        for (uint32_t i = 0; i < numFiles; ++i)
        {
            PackedFileEntry e;
            uint16_t nameLen = 0;
            const uint8_t *p = nullptr;
            if (!cursor.read(nameLen) || !nameLen || !cursor.take(nameLen, p)) return false;
            e.fileName.assign(reinterpret_cast<const char *>(p), nameLen);
            if (e.fileName.find('\0') != std::string::npos || !cursor.read(e.originalSize) ||
                !cursor.read(e.encryptedSize) || !cursor.read(e.peHdrSize) ||
                e.originalSize > PackageFormat::MaxFileBytes ||
                e.originalSize > PackageFormat::MaxTotalBytes - totalBytes ||
                e.encryptedSize < AES_TAG_SIZE || e.encryptedSize > PackageFormat::MaxFileBytes + AES_TAG_SIZE ||
                e.peHdrSize > e.originalSize)
                return false;
            totalBytes += size_t(e.originalSize);
            if (!cursor.take(sizeof(e.peXorKey), p)) return false;
            memcpy(e.peXorKey, p, sizeof(e.peXorKey));
            if (!cursor.take(sizeof(e.iv), p)) return false;
            memcpy(e.iv, p, sizeof(e.iv));
            if (!cursor.take(sizeof(e.tag), p)) return false;
            memcpy(e.tag, p, sizeof(e.tag));
            entries.push_back(std::move(e));
        }
        std::unordered_map<std::string, CacheEntry> pending;
        for (uint32_t i = 0; i < numFiles; ++i)
        {
            const auto &e = entries[i];
            const uint8_t *encrypted = nullptr;
            if (!cursor.take(size_t(e.encryptedSize), encrypted) ||
                memcmp(e.tag, encrypted + size_t(e.encryptedSize) - AES_TAG_SIZE, AES_TAG_SIZE) != 0)
                return false;
            const auto aad = version >= 2 ? PackageFormat::EntryAad(e, numFiles, i) : std::vector<uint8_t>{};
            std::vector<uint8_t> decrypted, uncompressed;
            ClearVectorOnExit clearDecrypted{decrypted}, clearUncompressed{uncompressed};
            if (!WhiteBoxAES::GcmDecrypt(wbTables, e.iv, AES_IV_SIZE, encrypted, size_t(e.encryptedSize),
                                         decrypted, aad.data(), aad.size()) ||
                !ZstdCompress::Decompress(decrypted.data(), decrypted.size(), size_t(e.originalSize), uncompressed) ||
                uncompressed.size() != e.originalSize)
                return false;
            // The decrypted compressed payload is no longer needed after decompression.
            if (!decrypted.empty()) SecureZero(decrypted.data(), decrypted.size());
            decrypted.clear();
            if (e.peHdrSize)
            {
                std::vector<uint8_t> peKey;
                ClearVectorOnExit clearKey{peKey};
                if (!WhiteBoxAES::GcmDecrypt(wbTables, e.peXorKey, AES_IV_SIZE, e.peXorKey + AES_IV_SIZE,
                                             PE_XOR_KEY_SIZE + AES_TAG_SIZE, peKey) || peKey.size() != PE_XOR_KEY_SIZE)
                    return false;
                SecretScope secret(peKey.data(), peKey.size());
                if (!PEUtils::DeobfuscatePEHeader(uncompressed.data(), uncompressed.size(), peKey.data(), e.peHdrSize))
                    return false;
            }
            XorWithSessionKey(uncompressed);
            if (!pending.emplace(e.fileName, CacheEntry{std::move(uncompressed)}).second) return false;
        }
        if (cursor.remaining() != 0) return false;
        g_EmbeddedDlls.swap(pending);
        sessionGuard.committed = true;
        return true;
    }

    uint32_t GetTextCrcBaseline()
    {
        return g_TextCrcBaseline;
    }
} // namespace Encrypto::Bootstrap
