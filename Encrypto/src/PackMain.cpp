#include "CheckedCrypto.h"
#include "Packer.h"
#include <string>
#include <vector>
#include <windows.h>
#include <bcrypt.h>
#include "AES256GCM.h"
#include "WhiteBoxAES.h"

static std::vector<uint8_t> ReadFile(const std::string &path)
{
    std::vector<uint8_t> data;
    HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return data;
    DWORD size = GetFileSize(h, nullptr);
    if (size == INVALID_FILE_SIZE || size == 0)
    {
        CloseHandle(h);
        return data;
    }
    data.resize(size);
    DWORD read = 0;
    ReadFile(h, data.data(), size, &read, nullptr);
    CloseHandle(h);
    if (read != size)
        data.clear();
    return data;
}

static bool FileExists(const std::string &path)
{
    DWORD attr = GetFileAttributesA(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static bool VerifyWhiteBoxAndGCM()
{
    uint8_t testKey[32];
    Encrypto::SecretScope clearTestKey(testKey, sizeof(testKey));
    NTSTATUS genSt =
            BCryptGenRandom(nullptr, testKey, 32, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    if (genSt < 0)
    {
        return false;
    }

    std::vector<uint8_t> wbTables;
    if (!Encrypto::WhiteBoxAES::GenerateTables(testKey, wbTables))
    {
        Encrypto::SecureZero(testKey, sizeof(testKey));
        return false;
    }

    {
        uint8_t pt[16];
        if (!Encrypto::CheckedRandom(pt, 16))return false;

        uint8_t bcryptOut[16];
        {
            BCRYPT_ALG_HANDLE hAlg = nullptr;
            BCRYPT_KEY_HANDLE hKey = nullptr;
            NTSTATUS st =
                    BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0);
            if (st < 0)
            {
                Encrypto::SecureZero(testKey, sizeof(testKey));
                return false;
            }
            st = BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE,
                                   PUCHAR(BCRYPT_CHAIN_MODE_ECB),
                                   sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
            if (st < 0)
            {
                BCryptCloseAlgorithmProvider(hAlg, 0);
                Encrypto::SecureZero(testKey, sizeof(testKey));
                return false;
            }
            st = BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0, testKey, 32, 0);
            if (st < 0)
            {
                BCryptCloseAlgorithmProvider(hAlg, 0);
                Encrypto::SecureZero(testKey, sizeof(testKey));
                return false;
            }
            ULONG cbOut = 0;
            st = BCryptEncrypt(hKey, pt, 16, nullptr, nullptr, 0, bcryptOut, 16,
                               &cbOut, 0);
            if (st < 0)
            {
                BCryptDestroyKey(hKey);
                BCryptCloseAlgorithmProvider(hAlg, 0);
                Encrypto::SecureZero(testKey, sizeof(testKey));
                return false;
            }
            BCryptDestroyKey(hKey);
            BCryptCloseAlgorithmProvider(hAlg, 0);
        }

        uint8_t wbOut[16];
        Encrypto::WhiteBoxAES::WbEncrypt(wbTables.data(), pt, wbOut);

        if (memcmp(bcryptOut, wbOut, 16) != 0)
        {
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }
    }

    {
        const char *testPlaintext =
                "This is a GCM round-trip test payload. 12345678";
        size_t ptLen = strlen(testPlaintext);

        uint8_t iv[12];
        if (!Encrypto::CheckedRandom(iv, 12))return false;

        std::vector<uint8_t> ciphertext;
        if (!Encrypto::AES256GCM::Encrypt(
            testKey, 32, iv, 12,
            reinterpret_cast<const uint8_t *>(testPlaintext), ptLen,
            ciphertext))
        {
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }

        std::vector<uint8_t> decrypted;
        if (!Encrypto::AES256GCM::Decrypt(testKey, 32, iv, 12, ciphertext.data(),
                                          ciphertext.size(), decrypted))
        {
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }

        if (decrypted.size() != ptLen ||
            memcmp(decrypted.data(), testPlaintext, ptLen) != 0)
        {
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }
    }

    {
        const uint8_t iv[12] = {};
        constexpr uint8_t pt[32] = {};

        std::vector<uint8_t> ct;
        if (!Encrypto::AES256GCM::Encrypt(testKey, 32, iv, 12, pt, 32, ct))
        {
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }

        std::vector<uint8_t> tampered = ct;
        tampered[5] ^= 0x42;

        std::vector<uint8_t> result;
        if (Encrypto::AES256GCM::Decrypt(testKey, 32, iv, 12, tampered.data(),
                                         tampered.size(), result))
        {
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }
    }

    {
        const uint8_t pt[64] = {
            0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a,
            0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15,
            0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20,
            0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b,
            0x2c, 0x2d, 0x2e, 0x2f, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36,
            0x37, 0x38, 0x39, 0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f,
        };
        uint8_t ivWb[12] = {};
        if (!Encrypto::CheckedRandom(ivWb, 12))return false;

        std::vector<uint8_t> ctBcrypt;
        if (!Encrypto::AES256GCM::Encrypt(testKey, 32, ivWb, 12, pt, 64,
                                          ctBcrypt))
        {
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }

        std::vector<uint8_t> wbDecrypted;
        if (!Encrypto::WhiteBoxAES::GcmDecrypt(wbTables.data(), ivWb, 12,
                                               ctBcrypt.data(), ctBcrypt.size(),
                                               wbDecrypted))
        {
            printf("[SelfTest] FAIL: WhiteBox GcmDecrypt\n");
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }

        if (wbDecrypted.size() != 64 || memcmp(wbDecrypted.data(), pt, 64) != 0)
        {
            Encrypto::SecureZero(testKey, sizeof(testKey));
            return false;
        }
    }
    Encrypto::SecureZero(testKey, sizeof(testKey));
    return true;
}

int main(int argc, char *argv[])
{
    if (argc < 2)return 1;
    std::string binDir = argv[1];
    if (!binDir.empty() && binDir.back() != '\\' && binDir.back() != '/')binDir += '\\';
    if (!VerifyWhiteBoxAndGCM())return 1;

    std::string stubPath = binDir + "Kyrillos.exe";
    std::string dllPath = binDir + "Kyrillos.dll";

    if (!FileExists(stubPath))
    {
        return 1;
    }
    if (!FileExists(dllPath))
    {
        return 1;
    }

    struct ExtraDll
    {
        std::string path;
        std::string name;
    };
    std::vector<ExtraDll> extraDlls;

    {
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA((binDir + "*.dll").c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                std::string fname = fd.cFileName;

                if (_stricmp(fname.c_str(), "Kyrillos.dll") == 0)
                    continue;
                extraDlls.push_back({binDir + fname, fname});
            } while (FindNextFileA(hFind, &fd));
            FindClose(hFind);
        }

        std::string qwPath = binDir + "platforms\\qwindows.dll";
        if (FileExists(qwPath))
        {
            extraDlls.push_back({qwPath, "platforms/qwindows.dll"});
        }
    }

    Encrypto::Packer::Config cfg;
    cfg.stubPath = stubPath;
    cfg.outputPath = stubPath;

    {
        auto data = ReadFile(dllPath);
        if (data.empty())
        {
            printf("[Packer] ERROR: Kyrillos.dll not found or empty at %s\n",
                   dllPath.c_str());
            return 1;
        }
        cfg.files.push_back({"Kyrillos.dll", std::move(data)});
    }

    for (auto &extra: extraDlls)
    {
        if (!FileExists(extra.path))
        {
            continue;
        }
        auto data = ReadFile(extra.path);
        if (data.empty())
        {
            continue;
        }
        cfg.files.push_back({extra.name, std::move(data)});
    }

    if (!Encrypto::Packer::Pack(cfg))
    {
        return 1;
    }

    return 0;
}
