#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace Encrypto
{
    class WhiteBoxAES
    {
    public:
        static constexpr size_t BLOCK_SIZE = 16;
        static constexpr size_t REAL_ROUNDS =
                13; // actual AES-256 rounds with MixColumns
        static constexpr size_t DUMMY_ROUNDS = 2; // reserved for dummy tables (TODO)
        static constexpr size_t NUM_MC_ROUNDS = REAL_ROUNDS + DUMMY_ROUNDS; // 15
        static constexpr size_t TBOX_IN = 256;
        static constexpr size_t PADDING_SIZE = 48; // 32 random + 16 maskOut
        static constexpr size_t EXTRA_PADDING = 600000; // bloat to ~1.2MB
        static constexpr size_t TOTAL_TABLE_SIZE =
                PADDING_SIZE + 16 * TBOX_IN + NUM_MC_ROUNDS * 16 * TBOX_IN * 4 +
                16 * TBOX_IN + NUM_MC_ROUNDS * 4 * 4 * 3 * 2 * TBOX_IN + 16 * TBOX_IN +
                EXTRA_PADDING;

        static bool GenerateTables(const uint8_t *masterKey,
                                   std::vector<uint8_t> &outTables);

        static bool GcmDecrypt(const uint8_t *tables, const uint8_t *iv,
                               size_t ivSize, const uint8_t *cipher,
                               size_t cipherSize, std::vector<uint8_t> &outPlaintext,
                               const uint8_t *aad = nullptr, size_t aadSize = 0);

        static void WbEncrypt(const uint8_t *tables, const uint8_t in[16],
                              uint8_t out[16]);

        static void GfMul(const uint8_t a[16], const uint8_t b[16], uint8_t z[16]);

        static void GHash(const uint8_t H[16], const uint8_t *A, size_t aLen,
                          const uint8_t *C, size_t cLen, uint8_t y[16]);

    private:
        WhiteBoxAES() = delete;
    };
} // namespace Encrypto
