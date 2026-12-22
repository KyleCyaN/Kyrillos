#pragma once
#include <cstdint>
#include <vector>

namespace Encrypto
{
    class AES256GCM
    {
    public:
        static std::vector<uint8_t> GenerateKey();

        static std::vector<uint8_t> GenerateIV();

        static bool Encrypt(const uint8_t *key, size_t keySize, const uint8_t *iv,
                            size_t ivSize, const uint8_t *plain, size_t plainSize,
                            std::vector<uint8_t> &outCiphertext,
                            const uint8_t *aad = nullptr, size_t aadSize = 0);

        static bool Decrypt(const uint8_t *key, size_t keySize, const uint8_t *iv,
                            size_t ivSize, const uint8_t *cipher, size_t cipherSize,
                            std::vector<uint8_t> &outPlaintext,
                            const uint8_t *aad = nullptr, size_t aadSize = 0);

    private:
        AES256GCM() = delete;
    };
} // namespace Encrypto
