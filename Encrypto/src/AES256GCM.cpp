#include "AES256GCM.h"
#include "CheckedCrypto.h"
#include <limits>
#pragma comment(lib, "bcrypt.lib")
namespace Encrypto
{
    std::vector<uint8_t> AES256GCM::GenerateKey()
    {
        std::vector<uint8_t> b(AES_KEY_SIZE);
        if (!CheckedRandom(b.data(), b.size())) b.clear();
        return b;
    }

    std::vector<uint8_t> AES256GCM::GenerateIV()
    {
        std::vector<uint8_t> b(AES_IV_SIZE);
        if (!CheckedRandom(b.data(), b.size())) b.clear();
        return b;
    }

    static bool Crypt(bool encrypt, const uint8_t *key, size_t keySize,
                      const uint8_t *iv, size_t ivSize, const uint8_t *input, size_t inputSize,
                      std::vector<uint8_t> &output, const uint8_t *aad, size_t aadSize)
    {
        output.clear();
        const size_t max = (std::numeric_limits<ULONG>::max)();
        if (!key || !iv || (!input && inputSize) || (!aad && aadSize) ||
            keySize != AES_KEY_SIZE || ivSize != AES_IV_SIZE ||
            inputSize > max || aadSize > max || (!encrypt && inputSize < AES_TAG_SIZE))
            return false;
        const size_t n = encrypt ? inputSize : inputSize - AES_TAG_SIZE;
        if (encrypt && AES_TAG_SIZE > SIZE_MAX - n) return false;
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_KEY_HANDLE k = nullptr;
        struct Owner
        {
            BCRYPT_ALG_HANDLE &a;
            BCRYPT_KEY_HANDLE &k;

            ~Owner()
            {
                if (k) BCryptDestroyKey(k);
                if (a) BCryptCloseAlgorithmProvider(a, 0);
            }
        } owner{alg, k};
        if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_AES_ALGORITHM, nullptr, 0) < 0 ||
            BCryptSetProperty(alg,BCRYPT_CHAINING_MODE, PUCHAR(BCRYPT_CHAIN_MODE_GCM),
                              sizeof(BCRYPT_CHAIN_MODE_GCM), 0) < 0 ||
            BCryptGenerateSymmetricKey(alg, &k, nullptr, 0, const_cast<PUCHAR>(key), ULONG(keySize), 0) < 0)
            return false;
        std::vector<uint8_t> temp(n + (encrypt ? AES_TAG_SIZE : 0));
        // CNG needs a real output buffer even for an authenticated empty message.
        uint8_t empty = 0;
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth;
        BCRYPT_INIT_AUTH_MODE_INFO(auth);
        auth.pbNonce = const_cast<PUCHAR>(iv);
        auth.cbNonce = ULONG(ivSize);
        auth.pbAuthData = const_cast<PUCHAR>(aad);
        auth.cbAuthData = ULONG(aadSize);
        auth.pbTag = encrypt ? temp.data() + n : const_cast<PUCHAR>(input + n);
        auth.cbTag = AES_TAG_SIZE;
        ULONG written = 0;
        PUCHAR dest = n ? temp.data() : &empty;
        const NTSTATUS st = encrypt
                                ? BCryptEncrypt(k, const_cast<PUCHAR>(input), ULONG(n), &auth, nullptr, 0, dest,
                                                ULONG(n), &written, 0)
                                : BCryptDecrypt(k, const_cast<PUCHAR>(input), ULONG(n), &auth, nullptr, 0, dest,
                                                ULONG(n), &written, 0);
        if (st < 0 || written != n)
        {
            SecureZero(temp.data(), temp.size());
            return false;
        }
        output = std::move(temp);
        return true;
    }

    bool AES256GCM::Encrypt(const uint8_t *k, size_t ks, const uint8_t *iv, size_t is,
                            const uint8_t *p, size_t ps, std::vector<uint8_t> &o, const uint8_t *a, size_t as)
    {
        return Crypt(true, k, ks, iv, is, p, ps, o, a, as);
    }

    bool AES256GCM::Decrypt(const uint8_t *k, size_t ks, const uint8_t *iv, size_t is,
                            const uint8_t *p, size_t ps, std::vector<uint8_t> &o, const uint8_t *a, size_t as)
    {
        return Crypt(false, k, ks, iv, is, p, ps, o, a, as);
    }
} // namespace Encrypto
