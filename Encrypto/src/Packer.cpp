#include "Packer.h"
#include "AES256GCM.h"
#include "PEUtils.h"
#include "WhiteBoxAES.h"
#include "CheckedCrypto.h"
#include "PackageFormat.h"
#include "ZstdCompress.h"
#include <algorithm>
#include <windows.h>
#include <bcrypt.h>
#include <cstdio>

#pragma comment(lib, "bcrypt.lib")

namespace Encrypto
{
    // ---- Package binary layout (embedded as RCDATA resource IDR_PACKAGE)
    // ----------
    //
    // [Header]
    //   magic:          uint32_t (SYNP)
    //   version:        uint32_t
    //   numFiles:       uint32_t
    //   wbTables:       uint8_t[WhiteBoxAES::TOTAL_TABLE_SIZE] (size defined by WhiteBoxAES.h)
    //                     Chow white-box AES-256 table network (T-boxes + XOR
    //                     tables)
    //   For each file:
    //     nameLen:      uint16_t
    //     name:         char[nameLen]
    //     originalSize: uint64_t
    //     encryptedSize:uint64_t
    //     peHdrSize:    uint32_t
    //     peXorKey[92]: uint8_t  (AES-GCM encrypted: iv(12)+cipher(64)+tag(16))
    //     iv[12]:       uint8_t
    //     tag[16]:      uint8_t
    // [Encrypted data blocks in file order]
    //
    // At runtime, Bootstrap::Init() retrieves this via FindResourceW/LockResource.

    // ── CRC32 (IEEE 802.3) — used to pre-compute .text baseline at pack-time ──
    static uint32_t s_packCrcTable[256];
    static bool s_packCrcInit = false;

    static void PackInitCrcTable()
    {
        if (s_packCrcInit)
            return;
        for (int i = 0; i < 256; ++i)
        {
            uint32_t crc = static_cast<uint32_t>(i);
            for (int j = 0; j < 8; ++j)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0u);
            s_packCrcTable[i] = crc;
        }
        s_packCrcInit = true;
    }

    static uint32_t PackCrc32(const void *data, size_t len)
    {
        PackInitCrcTable();
        uint32_t crc = 0xFFFFFFFFu;
        auto *p = static_cast<const uint8_t *>(data);
        for (size_t i = 0; i < len; ++i)
            crc = (crc >> 8) ^ s_packCrcTable[(crc ^ p[i]) & 0xFF];
        return crc ^ 0xFFFFFFFFu;
    }

    // ── Extract .text section CRC from a raw PE image ─────────────────────────
    static uint32_t ComputeTextCrc(const uint8_t *peData, size_t peSize)
    {
        auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(peData);
        if (peSize < sizeof(IMAGE_DOS_HEADER) || dos->e_magic != IMAGE_DOS_SIGNATURE)
            return 0;
        if (dos->e_lfanew < 0 || size_t(dos->e_lfanew) > peSize || sizeof(IMAGE_NT_HEADERS) > peSize -
            size_t(dos->e_lfanew))
            return 0;
        auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(peData + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return 0;
        const size_t optional = size_t(dos->e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER);
        if (nt->FileHeader.SizeOfOptionalHeader > peSize - optional)return 0;
        const size_t sections = optional + nt->FileHeader.SizeOfOptionalHeader;
        if (nt->FileHeader.NumberOfSections > (peSize - sections) / sizeof(IMAGE_SECTION_HEADER))return 0;
        const auto *sec = reinterpret_cast<const IMAGE_SECTION_HEADER *>(peData + sections);
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            if (memcmp(sec[i].Name, ".text", 5) == 0 && sec[i].SizeOfRawData > 0)
            {
                if (sec[i].PointerToRawData > peSize || sec[i].SizeOfRawData > peSize - sec[i].PointerToRawData)
                    return
                            0;
                return PackCrc32(peData + sec[i].PointerToRawData, sec[i].SizeOfRawData);
            }
        }
        return 0;
    }

    static void WriteToVec(std::vector<uint8_t> &buf, const void *data,
                           size_t size)
    {
        const auto *p = static_cast<const uint8_t *>(data);
        buf.insert(buf.end(), p, p + size);
    }

    static void WriteU16(std::vector<uint8_t> &buf, uint16_t val)
    {
        WriteToVec(buf, &val, sizeof(val));
    }

    static void WriteU32(std::vector<uint8_t> &buf, uint32_t val)
    {
        WriteToVec(buf, &val, sizeof(val));
    }

    static void WriteU64(std::vector<uint8_t> &buf, uint64_t val)
    {
        WriteToVec(buf, &val, sizeof(val));
    }

    // ---- Generate key material -------------------------------------------------
    static bool GenerateKey(uint8_t *outKey)
    {
        // Generate random AES-256 key
        return CheckedRandom(outKey, AES_KEY_SIZE);
    }

    // ---- Pack ------------------------------------------------------------------
    bool Packer::Pack(const Config &cfg)
    {
        if (cfg.files.empty() || cfg.stubPath.empty() || cfg.outputPath.empty())
            return false;

        // ---- 1. Verify stub exists ---------------------------------------------
        if (GetFileAttributesA(cfg.stubPath.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            printf("[Packer] ERROR: Stub not found: %s\n", cfg.stubPath.c_str());
            return false;
        }
        printf("[Packer] Stub: %s\n", cfg.stubPath.c_str());

        // ---- 2. Generate master key --------------------------------------------
        uint8_t masterKey[AES_KEY_SIZE];
        SecretScope masterScope(masterKey, sizeof(masterKey));
        if (!GenerateKey(masterKey)) return false;

        printf("[Packer] Generated AES-256 master key\n");

        // ---- 3. Process each file ----------------------------------------------
        // Process order:
        //   a) Obfuscate PE header
        //   b) Zstd compress
        //   c) AES-256-GCM encrypt with per-file IV

        std::vector<std::vector<uint8_t> > encryptedBlocks;
        std::vector<PackedFileEntry> entries;
        uint32_t dllTextCrc = 0;
        entries.reserve(cfg.files.size());

        size_t totalBytes = 0;
        if (cfg.files.size() > PackageFormat::MaxFiles) return false;
        for (auto &inputFile: cfg.files)
        {
            if (inputFile.name.empty() || inputFile.name.size() > UINT16_MAX ||
                inputFile.data.size() > PackageFormat::MaxFileBytes ||
                inputFile.data.size() > PackageFormat::MaxTotalBytes - totalBytes)
                return false;
            totalBytes += inputFile.data.size();
            PackedFileEntry entry;
            entry.fileName = inputFile.name;
            entry.originalSize = inputFile.data.size();

            printf("[Packer] Processing: %s (%zu bytes)\n", inputFile.name.c_str(),
                   inputFile.data.size());

            // ── Pre-compute .text CRC from the ORIGINAL (un-obfuscated) DLL ──
            // This is a raw-file diagnostic, not the relocated loaded-image baseline.
            if (dllTextCrc == 0 && (inputFile.name.find(".dll") != std::string::npos ||
                                    inputFile.name.find(".DLL") != std::string::npos))
            {
                dllTextCrc = ComputeTextCrc(inputFile.data.data(), inputFile.data.size());
                printf("[Packer]   .text CRC32 baseline = 0x%08X\n", dllTextCrc);
            }

            // Make a mutable copy for PE header obfuscation
            std::vector<uint8_t> workData = inputFile.data;

            // ---- 3a. PE header obfuscation -------------------------------------
            entry.peHdrSize = PEUtils::ObfuscatePEHeader(
                workData.data(), workData.size(), entry.peXorKey);
            if (!entry.peHdrSize && GetLastError() != ERROR_SUCCESS)return false;
            if (entry.peHdrSize > 0)
            {
                printf("[Packer]   PE header obfuscated (%u bytes)\n", entry.peHdrSize);
            }

            // ---- 3b. Encrypt peKey with masterKey (AES-256-GCM) ----------------
            // peXorKey is no longer stored in plaintext.  It is encrypted with
            // the master key and decrypted at runtime via WhiteBox AES-GCM.
            {
                uint8_t peKeyPlain[PE_XOR_KEY_SIZE];
                SecretScope peScope(peKeyPlain, sizeof(peKeyPlain));
                memcpy(peKeyPlain, entry.peXorKey, PE_XOR_KEY_SIZE);

                uint8_t peKeyIv[AES_IV_SIZE];
                if (!CheckedRandom(peKeyIv, AES_IV_SIZE)) return false;
                std::vector<uint8_t> peKeyEnc;
                if (!AES256GCM::Encrypt(masterKey, AES_KEY_SIZE, peKeyIv, AES_IV_SIZE,
                                        peKeyPlain, PE_XOR_KEY_SIZE, peKeyEnc))
                {
                    printf("[Packer]   ERROR: peKey GCM encryption failed\n");
                    SecureZero(masterKey, sizeof(masterKey));
                    return false;
                }
                // Stored envelope is IV(12) followed by cipher(64)+tag(16).
                if (peKeyEnc.size() != PE_XOR_KEY_SIZE + AES_TAG_SIZE) return false;
                memcpy(entry.peXorKey, peKeyIv, AES_IV_SIZE);
                memcpy(entry.peXorKey + AES_IV_SIZE, peKeyEnc.data(), peKeyEnc.size());
                SecureZero(peKeyPlain, sizeof(peKeyPlain));
                printf("[Packer]   peKey encrypted with masterKey (%zu bytes)\n",
                       peKeyEnc.size());
            }

            // ---- 3c. Zstd compress ---------------------------------------------
            std::vector<uint8_t> compressed;
            if (!ZstdCompress::Compress(workData.data(), workData.size(), compressed,
                                        19))
            {
                printf("[Packer]   ERROR: Zstd compression failed\n");
                return false;
            }
            printf("[Packer]   Compressed: %zu → %zu bytes (%.1f%%)\n", workData.size(),
                   compressed.size(), 100.0 * compressed.size() / workData.size());

            // ---- 3c. AES-256-GCM encrypt ---------------------------------------
            // Generate per-file IV
            std::vector<uint8_t> fileIv = AES256GCM::GenerateIV();
            if (fileIv.size() != AES_IV_SIZE) return false;
            memcpy(entry.iv, fileIv.data(), AES_IV_SIZE);
            if (compressed.size() > SIZE_MAX - AES_TAG_SIZE) return false;
            entry.encryptedSize = compressed.size() + AES_TAG_SIZE;
            const auto aad = PackageFormat::EntryAad(entry, uint32_t(cfg.files.size()), uint32_t(entries.size()));

            std::vector<uint8_t> encrypted;
            if (!AES256GCM::Encrypt(masterKey, AES_KEY_SIZE, entry.iv, AES_IV_SIZE,
                                    compressed.data(), compressed.size(), encrypted,
                                    aad.data(), aad.size()))
            {
                printf("[Packer]   ERROR: AES encryption failed\n");
                return false;
            }
            entry.encryptedSize = encrypted.size();

            // Extract the GCM auth tag (last 16 bytes) from the ciphertext
            if (encrypted.size() >= AES_TAG_SIZE)
            {
                memcpy(entry.tag, encrypted.data() + encrypted.size() - AES_TAG_SIZE,
                       AES_TAG_SIZE);
            }

            printf("[Packer]   Encrypted: %zu bytes (+%zu tag)\n",
                   encrypted.size() - AES_TAG_SIZE, AES_TAG_SIZE);

            encryptedBlocks.push_back(std::move(encrypted));
            entries.push_back(std::move(entry));
        }

        // ---- 4. Build package blob in memory -----------------------------------
        std::vector<uint8_t> package;

        WriteU32(package, PACKAGE_MAGIC);
        WriteU32(package, PACKAGE_VERSION);
        WriteU32(package, static_cast<uint32_t>(entries.size()));
        // ── Pre-computed .text CRC32 baseline for ProcessWatcher ──
        WriteU32(package, dllTextCrc);
        printf("[Packer] Package header: textCrcBaseline=0x%08X\n", dllTextCrc);

        // White-box table network (Chow T-boxes + XOR tables)
        {
            std::vector<uint8_t> wbTables;
            if (!WhiteBoxAES::GenerateTables(masterKey, wbTables))
            {
                printf("[Packer] ERROR: WhiteBoxAES::GenerateTables failed\n");
                SecureZero(masterKey, sizeof(masterKey));
                return false;
            }
            printf("[Packer] White-box table network: %zu bytes\n", wbTables.size());

            // ---- GCM round-trip test: BCrypt encrypt → BCrypt decrypt ---------------
            {
                uint8_t testPt[64];
                if (!CheckedRandom(testPt, sizeof(testPt))) return false;
                uint8_t testIv[AES_IV_SIZE];
                if (!CheckedRandom(testIv, AES_IV_SIZE)) return false;

                std::vector<uint8_t> testCt;
                if (!AES256GCM::Encrypt(masterKey, AES_KEY_SIZE, testIv, AES_IV_SIZE,
                                        testPt, sizeof(testPt), testCt))
                {
                    printf("[Packer] GCM round-trip: BCrypt encrypt failed\n");
                    SecureZero(masterKey, sizeof(masterKey));
                    SecureZero(wbTables.data(), wbTables.size());
                    return false;
                }

                std::vector<uint8_t> decPt;
                if (!AES256GCM::Decrypt(masterKey, AES_KEY_SIZE, testIv, AES_IV_SIZE,
                                        testCt.data(), testCt.size(), decPt))
                {
                    printf("[Packer] *** GCM ROUND-TRIP FAILED! BCrypt decrypt returned "
                        "false ***\n");
                    printf("[Packer]   ctSize=%zu  expectedPtSize=%zu\n", testCt.size(),
                           sizeof(testPt));
                    SecureZero(masterKey, sizeof(masterKey));
                    SecureZero(wbTables.data(), wbTables.size());
                    return false;
                }

                if (decPt.size() != sizeof(testPt) ||
                    memcmp(decPt.data(), testPt, sizeof(testPt)) != 0)
                {
                    printf("[Packer] *** GCM ROUND-TRIP MISMATCH! ***\n");
                    printf("[Packer]   ptSize=%zu  decSize=%zu\n", sizeof(testPt),
                           decPt.size());
                    for (size_t i = 0; i < (std::min)(sizeof(testPt), decPt.size()); ++i)
                    {
                        if (testPt[i] != decPt[i])
                        {
                            printf(
                                "[Packer]   First diff at byte %zu: expected %02X got %02X\n",
                                i, testPt[i], decPt[i]);
                            break;
                        }
                    }
                    SecureZero(masterKey, sizeof(masterKey));
                    SecureZero(wbTables.data(), wbTables.size());
                    return false;
                }
                printf("[Packer] GCM round-trip (BCrypt→BCrypt): PASS (%zu bytes)\n",
                       sizeof(testPt));
            }

            // ---- GCM verification: BCrypt encrypt → White-box GcmDecrypt ----------
            {
                uint8_t testPt[64];
                if (!CheckedRandom(testPt, sizeof(testPt))) return false;
                uint8_t testIv[AES_IV_SIZE];
                if (!CheckedRandom(testIv, AES_IV_SIZE)) return false;

                std::vector<uint8_t> testCt;
                if (!AES256GCM::Encrypt(masterKey, AES_KEY_SIZE, testIv, AES_IV_SIZE,
                                        testPt, sizeof(testPt), testCt))
                {
                    printf("[Packer] *** WB-GCM test: BCrypt encrypt failed ***\n");
                    SecureZero(masterKey, sizeof(masterKey));
                    SecureZero(wbTables.data(), wbTables.size());
                    return false;
                }

                std::vector<uint8_t> wbDec;
                if (!WhiteBoxAES::GcmDecrypt(wbTables.data(), testIv, AES_IV_SIZE,
                                             testCt.data(), testCt.size(), wbDec))
                {
                    printf("[Packer] *** WB-GCM test: WbGcmDecrypt returned FALSE! ***\n");
                    printf("[Packer]   ptSize=%zu  ctSize=%zu\n", sizeof(testPt),
                           testCt.size());

                    // Diagnostic: dump intermediate values
                    // H = AES_K(0)
                    uint8_t zero[16] = {};
                    uint8_t H_bc[16], H_wb[16];
                    {
                        BCRYPT_ALG_HANDLE hA = nullptr;
                        BCRYPT_KEY_HANDLE hK = nullptr;
                        BCryptOpenAlgorithmProvider(&hA, BCRYPT_AES_ALGORITHM, nullptr, 0);
                        BCryptSetProperty(hA, BCRYPT_CHAINING_MODE,
                                          PUCHAR(BCRYPT_CHAIN_MODE_ECB),
                                          sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
                        BCryptGenerateSymmetricKey(hA, &hK, nullptr, 0, masterKey, 32, 0);
                        ULONG cb = 0;
                        BCryptEncrypt(hK, zero, 16, nullptr, nullptr, 0, H_bc, 16, &cb, 0);
                        BCryptDestroyKey(hK);
                        BCryptCloseAlgorithmProvider(hA, 0);
                    }
                    WhiteBoxAES::WbEncrypt(wbTables.data(), zero, H_wb);

                    printf("[Packer]   H (BCrypt): ");
                    printf("[redacted]");
                    printf("\n[Packer]   H (WB)    : ");
                    printf("[redacted]");
                    printf("\n[Packer]   H match: %s\n",
                           memcmp(H_bc, H_wb, 16) == 0 ? "YES" : "NO");

                    // E_K(J0)
                    uint8_t j0[16];
                    memcpy(j0, testIv, 12);
                    *reinterpret_cast<uint32_t *>(j0 + 12) = _byteswap_ulong(1);
                    uint8_t E0_bc[16], E0_wb[16];
                    {
                        BCRYPT_ALG_HANDLE hA = nullptr;
                        BCRYPT_KEY_HANDLE hK = nullptr;
                        BCryptOpenAlgorithmProvider(&hA, BCRYPT_AES_ALGORITHM, nullptr, 0);
                        BCryptSetProperty(hA, BCRYPT_CHAINING_MODE,
                                          PUCHAR(BCRYPT_CHAIN_MODE_ECB),
                                          sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
                        BCryptGenerateSymmetricKey(hA, &hK, nullptr, 0, masterKey, 32, 0);
                        ULONG cb = 0;
                        BCryptEncrypt(hK, j0, 16, nullptr, nullptr, 0, E0_bc, 16, &cb, 0);
                        BCryptDestroyKey(hK);
                        BCryptCloseAlgorithmProvider(hA, 0);
                    }
                    WhiteBoxAES::WbEncrypt(wbTables.data(), j0, E0_wb);
                    printf("[Packer]   E_K(J0) (BCrypt): ");
                    printf("[redacted]");
                    printf("\n[Packer]   E_K(J0) (WB)    : ");
                    printf("[redacted]");
                    printf("\n[Packer]   E_K(J0) match: %s\n",
                           memcmp(E0_bc, E0_wb, 16) == 0 ? "YES" : "NO");

                    // GHASH of ciphertext
                    size_t ctOnlyLen = testCt.size() - 16;
                    uint8_t gh_wb[16];
                    WhiteBoxAES::GHash(H_bc, nullptr, 0, testCt.data(), ctOnlyLen, gh_wb);
                    // expected tag = GHASH XOR E_K(J0)
                    uint8_t expectedTag[16], actualTag[16];
                    for (int i = 0; i < 16; ++i)
                        expectedTag[i] = gh_wb[i] ^ E0_bc[i];
                    memcpy(actualTag, testCt.data() + ctOnlyLen, 16);
                    printf("[Packer]   Expected tag (GHASH^E0): ");
                    printf("[redacted]");
                    printf("\n[Packer]   Actual tag (BCrypt)    : ");
                    printf("[redacted]");
                    printf("\n");

                    SecureZero(masterKey, sizeof(masterKey));
                    SecureZero(wbTables.data(), wbTables.size());
                    return false;
                }

                if (wbDec.size() != sizeof(testPt) ||
                    memcmp(wbDec.data(), testPt, sizeof(testPt)) != 0)
                {
                    printf("[Packer] *** WB-GCM test: plaintext mismatch! ***\n");
                    printf("[Packer]   ptSize=%zu  wbDecSize=%zu\n", sizeof(testPt),
                           wbDec.size());
                    SecureZero(masterKey, sizeof(masterKey));
                    SecureZero(wbTables.data(), wbTables.size());
                    return false;
                }
                printf("[Packer] White-box GCM decrypt (BCrypt encrypt -> WB decrypt): "
                       "PASS (%zu bytes)\n",
                       sizeof(testPt));
            }

            // ---- White-box AES-ECB verification: WbEncrypt vs BCrypt AES-ECB
            // ----------
            {
                uint8_t wbPt[16];
                if (!CheckedRandom(wbPt, 16)) return false;

                // BCrypt ECB encrypt
                uint8_t expected[16];
                {
                    BCRYPT_ALG_HANDLE hAlg = nullptr;
                    BCRYPT_KEY_HANDLE hKey = nullptr;
                    BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0);
                    BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE,
                                      PUCHAR(BCRYPT_CHAIN_MODE_ECB),
                                      sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
                    BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0, masterKey, 32, 0);
                    ULONG cbOut = 0;
                    BCryptEncrypt(hKey, wbPt, 16, nullptr, nullptr, 0, expected, 16, &cbOut,
                                  0);
                    BCryptDestroyKey(hKey);
                    BCryptCloseAlgorithmProvider(hAlg, 0);
                }

                // White-box encrypt
                uint8_t wbOut[16];
                WhiteBoxAES::WbEncrypt(wbTables.data(), wbPt, wbOut);

                if (memcmp(expected, wbOut, 16) != 0)
                {
                    printf("[Packer] *** WHITE-BOX AES MISMATCH! ***\n");
                    printf("[Packer]   WB : ");
                    printf("[redacted]");
                    printf("\n[Packer]   BC : ");
                    printf("[redacted]");
                    printf("\n[Packer]   XOR: ");
                    printf("[redacted]");
                    printf("\n");
                    SecureZero(masterKey, sizeof(masterKey));
                    SecureZero(wbTables.data(), wbTables.size());
                    return false;
                }
                printf("[Packer] White-box AES-ECB vs BCrypt: MATCH\n");
            }

            WriteToVec(package, wbTables.data(), wbTables.size());
            SecureZero(wbTables.data(), wbTables.size());
        }

        for (const auto &e: entries)
        {
            uint16_t nameLen = static_cast<uint16_t>(e.fileName.size());
            WriteU16(package, nameLen);
            WriteToVec(package, e.fileName.data(), nameLen);
            WriteU64(package, e.originalSize);
            WriteU64(package, e.encryptedSize);
            WriteU32(package, e.peHdrSize);
            WriteToVec(package, e.peXorKey, PE_XOR_ENC_SIZE);
            WriteToVec(package, e.iv, AES_IV_SIZE);
            WriteToVec(package, e.tag, AES_TAG_SIZE);
        }

        for (const auto &block: encryptedBlocks)
        {
            WriteToVec(package, block.data(), block.size());
        }

        // ---- 5. Inject package as RCDATA resource into output PE -----------------
        // If stub != output, copy stub first; otherwise modify in-place.
        if (cfg.stubPath != cfg.outputPath)
        {
            if (!CopyFileA(cfg.stubPath.c_str(), cfg.outputPath.c_str(), FALSE))
            {
                printf("[Packer] ERROR: Cannot copy stub to %s (err=%lu)\n",
                       cfg.outputPath.c_str(), GetLastError());
                return false;
            }
        }

        // Step 5b: Open output for resource update
        HANDLE hUpdate = BeginUpdateResourceA(cfg.outputPath.c_str(), FALSE);
        if (!hUpdate)
        {
            printf("[Packer] ERROR: BeginUpdateResource failed (err=%lu)\n",
                   GetLastError());
            return false;
        }

        // Step 5c: Add package as RCDATA resource
        if (package.size() > MAXDWORD)
        {
            EndUpdateResourceW(hUpdate,TRUE);
            return false;
        }
        if (!UpdateResourceA(hUpdate, RT_RCDATA, MAKEINTRESOURCEA(IDR_PACKAGE),
                             MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                             package.data(), static_cast<DWORD>(package.size())))
        {
            printf("[Packer] ERROR: UpdateResource failed (err=%lu)\n", GetLastError());
            EndUpdateResourceA(hUpdate, TRUE); // discard
            return false;
        }

        // Step 5d: Commit
        if (!EndUpdateResourceA(hUpdate, FALSE))
        {
            printf("[Packer] ERROR: EndUpdateResource failed (err=%lu)\n",
                   GetLastError());
            return false;
        }

        printf("[Packer] SUCCESS: Package (%zu bytes) embedded as RCDATA resource "
               "#%u → %s\n",
               package.size(), IDR_PACKAGE, cfg.outputPath.c_str());

        // ---- 6. Securely wipe master key from stack ----------------------------
        SecureZero(masterKey, sizeof(masterKey));

        return true;
    }
} // namespace Encrypto
