#include "WhiteBoxAES.h"
#include "CheckedCrypto.h"
#include "Encrypto.h"
#include "Obfuscator.h"
#include <algorithm>

namespace Encrypto
{
    static const uint8_t S_BOX[256] = {
        0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b,
        0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0,
        0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26,
        0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
        0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2,
        0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0,
        0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed,
        0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
        0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f,
        0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5,
        0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec,
        0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
        0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14,
        0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c,
        0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d,
        0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
        0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f,
        0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e,
        0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11,
        0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
        0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f,
        0xb0, 0x54, 0xbb, 0x16
    };

    static constexpr uint32_t R_CON[10] = {
        0x01000000, 0x02000000, 0x04000000, 0x08000000, 0x10000000,
        0x20000000, 0x40000000, 0x80000000, 0x1B000000, 0x36000000
    };

    static constexpr uint8_t MC[4][4] = {
        {2, 3, 1, 1}, {1, 2, 3, 1}, {1, 1, 2, 3}, {3, 1, 1, 2}
    };

    static uint8_t gf_mul(uint8_t a, uint8_t b)
    {
        uint8_t r = 0;
        for (int i = 0; i < 8; ++i)
        {
            if (b & 1)
                r ^= a;
            const uint8_t hi = a & 0x80;
            a <<= 1;
            if (hi)
                a ^= 0x1B;
            b >>= 1;
        }
        return r;
    }

    static uint32_t SubWord(uint32_t w)
    {
        return (S_BOX[(w >> 24) & 0xFF] << 24) | (S_BOX[(w >> 16) & 0xFF] << 16) |
               (S_BOX[(w >> 8) & 0xFF] << 8) | (S_BOX[w & 0xFF]);
    }

    static void KeyExpansion256(const uint8_t key[32], uint8_t rk[15][16])
    {
        uint32_t w[60];
        for (int i = 0; i < 8; ++i)
            w[i] = (key[4 * i] << 24) | (key[4 * i + 1] << 16) | (key[4 * i + 2] << 8) |
                   key[4 * i + 3];
        for (int i = 8; i < 60; ++i)
        {
            uint32_t t = w[i - 1];
            if (i % 8 == 0)
                t = SubWord(_rotl(t, 8)) ^ R_CON[i / 8 - 1];
            else if (i % 8 == 4)
                t = SubWord(t);
            w[i] = w[i - 8] ^ t;
        }
        for (int r = 0; r < 15; ++r)
            for (int j = 0; j < 4; ++j)
            {
                uint32_t v = w[r * 4 + j];
                rk[r][j * 4 + 0] = (v >> 24) & 0xFF;
                rk[r][j * 4 + 1] = (v >> 16) & 0xFF;
                rk[r][j * 4 + 2] = (v >> 8) & 0xFF;
                rk[r][j * 4 + 3] = v & 0xFF;
            }
    }

    struct NibbleEnc
    {
        uint8_t enc[16];
        uint8_t dec[16];
    };

    static bool GenNibbleEnc(NibbleEnc &ne)
    {
        for (int i = 0; i < 16; ++i)
            ne.enc[i] = static_cast<uint8_t>(i);
        uint8_t rnd[16];
        if (!CheckedRandom(rnd, sizeof(rnd))) return false;
        for (int i = 15; i > 0; --i)
        {
            int j = rnd[i] % (i + 1);
            uint8_t t = ne.enc[i];
            ne.enc[i] = ne.enc[j];
            ne.enc[j] = t;
        }
        for (int i = 0; i < 16; ++i)
            ne.dec[ne.enc[i]] = static_cast<uint8_t>(i);
        return true;
    }

    struct ByteEnc
    {
        NibbleEnc hi, lo;
        uint8_t byteMask = 0;

        uint8_t encode(const uint8_t x) const
        {
            return (hi.enc[x >> 4] << 4) | lo.enc[x & 0xF];
        }

        uint8_t decode(const uint8_t y) const
        {
            return (hi.dec[y >> 4] << 4) | lo.dec[y & 0xF];
        }

        uint8_t decodeMasked(const uint8_t y) const
        {
            return decode(y) ^ byteMask;
        }

        void build256(uint8_t tbl[256]) const
        {
            for (int i = 0; i < 256; ++i)
                tbl[i] = encode(static_cast<uint8_t>(i) ^ byteMask);
        }

        void build256Inv(uint8_t tbl[256]) const
        {
            for (int i = 0; i < 256; ++i)
                tbl[i] = decode(static_cast<uint8_t>(i)) ^ byteMask;
        }
    };

    static void BuildNibXor(const NibbleEnc &decA, const NibbleEnc &decB,
                            const NibbleEnc &encRes, uint8_t tbl[256])
    {
        for (int a = 0; a < 16; ++a)
            for (int b = 0; b < 16; ++b)
                tbl[a * 16 + b] = encRes.enc[decA.dec[static_cast<uint8_t>(a)] ^
                                             decB.dec[static_cast<uint8_t>(b)]];
    }

    static constexpr size_t OFF_PADDING = 0;
    static constexpr size_t OFF_INPUT_ENC = OFF_PADDING + WhiteBoxAES::PADDING_SIZE;
    static constexpr size_t OFF_TY_R0_12 = OFF_INPUT_ENC + 16 * 256;
    static constexpr size_t OFF_TY_R13 =
            OFF_TY_R0_12 + WhiteBoxAES::NUM_MC_ROUNDS * 16 * 256 * 4;
    static constexpr size_t OFF_XOR = OFF_TY_R13 + 16 * 256;
    static constexpr size_t OFF_OUTPUT_DEC =
            OFF_XOR + WhiteBoxAES::NUM_MC_ROUNDS * 4 * 4 * 3 * 2 * 256;

    static const uint8_t *tyR0_12(const uint8_t *T, int r, int pos)
    {
        return T + OFF_TY_R0_12 + (static_cast<size_t>(r) * 16 + pos) * 256 * 4;
    }

    static const uint8_t *tyR13(const uint8_t *T, int pos)
    {
        return T + OFF_TY_R13 + static_cast<size_t>(pos) * 256;
    }

    static const uint8_t *xorTab(const uint8_t *T, int r, int col, int bp, int step,
                                 int nib)
    {
        size_t base =
                OFF_XOR + ((static_cast<size_t>(r) * 4 + col) * 4 + bp) * 3 * 2 * 256;
        return T + base + static_cast<size_t>(step) * 2 * 256 +
               static_cast<size_t>(nib) * 256;
    }

    bool WhiteBoxAES::GenerateTables(const uint8_t *masterKey,
                                     std::vector<uint8_t> &out)
    {
        if (!masterKey)
            return false;
        out.resize(TOTAL_TABLE_SIZE);
        uint8_t *T = out.data();

        uint8_t rk[15][16];
        SecretScope clearExpandedKey(rk, sizeof(rk));
        KeyExpansion256(masterKey, rk);

        // ── Input/Output masking ────────────────────────────────────
        // Mask at the plaintext boundary only (round-0 rk absorbs it).
        // Round-0:  rk[0] ^= maskIn so that T-box receives x^rk after
        //           the masked input encoding is decoded.
        // Output:   maskOut is XOR'd off inside WbEncrypt.
        uint8_t maskIn[16], maskOut[16];
        if (!CheckedRandom(maskIn, 16))
        {
            out.clear();
            return false;
        }
        if (!CheckedRandom(maskOut, 16))
        {
            out.clear();
            return false;
        }

        ByteEnc encIn[16];
        ByteEnc encRound[NUM_MC_ROUNDS][16]; // 15 allocated, 13 used
        ByteEnc encFinal[16];

        for (int i = 0; i < 16; ++i)
        {
            if (!GenNibbleEnc(encIn[i].hi))
            {
                out.clear();
                return false;
            }
            if (!GenNibbleEnc(encIn[i].lo))
            {
                out.clear();
                return false;
            }
            encIn[i].byteMask = maskIn[i];
            encIn[i].build256(T + OFF_INPUT_ENC + i * 256);
        }
        for (int r = 0; r < NUM_MC_ROUNDS; ++r)
            for (int i = 0; i < 16; ++i)
            {
                if (!GenNibbleEnc(encRound[r][i].hi))
                {
                    out.clear();
                    return false;
                }
                if (!GenNibbleEnc(encRound[r][i].lo))
                {
                    out.clear();
                    return false;
                }
            }
        for (int i = 0; i < 16; ++i)
        {
            if (!GenNibbleEnc(encFinal[i].hi))
            {
                out.clear();
                return false;
            }
            if (!GenNibbleEnc(encFinal[i].lo))
            {
                out.clear();
                return false;
            }
            encFinal[i].byteMask = maskOut[i];
            encFinal[i].build256Inv(T + OFF_OUTPUT_DEC + i * 256);
        }

        for (int r = 0; r < REAL_ROUNDS; ++r)
        {
            for (int col = 0; col < 4; ++col)
            {
                int outPos = col * 4 + 0;
                uint8_t *ty =
                        T + OFF_TY_R0_12 + (static_cast<size_t>(r) * 16 + outPos) * 256 * 4;

                for (int k = 0; k < 4; ++k)
                {
                    int srcCol = (col + k) % 4;
                    int srcPos = srcCol * 4 + k;

                    const ByteEnc &inEnc =
                            (r == 0) ? encIn[srcPos] : encRound[r - 1][srcPos];
                    const ByteEnc &outE0 = encRound[r][col * 4 + 0];
                    const ByteEnc &outE1 = encRound[r][col * 4 + 1];
                    const ByteEnc &outE2 = encRound[r][col * 4 + 2];
                    const ByteEnc &outE3 = encRound[r][col * 4 + 3];

                    const uint8_t rkByte = rk[r][srcPos];
                    const uint8_t mc0 = MC[0][k];
                    const uint8_t mc1 = MC[1][k];
                    const uint8_t mc2 = MC[2][k];
                    const uint8_t mc3 = MC[3][k];

                    uint8_t *subTy = ty + k * 256 * 4;
                    for (int xEnc = 0; xEnc < 256; ++xEnc)
                    {
                        const uint8_t x = inEnc.decodeMasked(static_cast<uint8_t>(xEnc));
                        const uint8_t sb = S_BOX[x ^ rkByte];
                        subTy[xEnc * 4 + 0] = outE0.encode(gf_mul(mc0, sb));
                        subTy[xEnc * 4 + 1] = outE1.encode(gf_mul(mc1, sb));
                        subTy[xEnc * 4 + 2] = outE2.encode(gf_mul(mc2, sb));
                        subTy[xEnc * 4 + 3] = outE3.encode(gf_mul(mc3, sb));
                    }
                }
            }
        }

        for (int outPos = 0; outPos < 16; ++outPos)
        {
            const int outCol = outPos / 4;
            const int outRow = outPos % 4;
            const int srcCol = (outCol + outRow) % 4;
            const int srcPos = srcCol * 4 + outRow;

            const ByteEnc &inEnc = encRound[12][srcPos];
            uint8_t *ty = T + OFF_TY_R13 + outPos * 256;
            const uint8_t k13 = rk[13][srcPos];
            const uint8_t k14 = rk[14][outPos];

            for (int xEnc = 0; xEnc < 256; ++xEnc)
            {
                uint8_t x = inEnc.decodeMasked(static_cast<uint8_t>(xEnc));
                uint8_t sb = S_BOX[x ^ k13];
                ty[xEnc] = encFinal[outPos].encode(sb ^ k14);
            }
        }

        for (int r = 0; r < REAL_ROUNDS; ++r)
        {
            for (int col = 0; col < 4; ++col)
            {
                for (int bp = 0; bp < 4; ++bp)
                {
                    const NibbleEnc &nhi = encRound[r][col * 4 + bp].hi;
                    const NibbleEnc &nlo = encRound[r][col * 4 + bp].lo;

                    for (int step = 0; step < 3; ++step)
                    {
                        uint8_t *xhi =
                                T + OFF_XOR +
                                ((static_cast<size_t>(r) * 4 + col) * 4 + bp) * 3 * 2 * 256 +
                                step * 2 * 256;
                        uint8_t *xlo = xhi + 256;
                        BuildNibXor(nhi, nhi, nhi, xhi);
                        BuildNibXor(nlo, nlo, nlo, xlo);
                    }
                }
            }
        }

        SecureZero(rk, sizeof(rk));

        uint8_t rndPad[32];
        if (!CheckedRandom(rndPad, 32))
        {
            out.clear();
            return false;
        }
        memcpy(T + OFF_PADDING, rndPad, 32);
        memcpy(T + OFF_PADDING + 32, maskOut, 16);
        SecureZero(rndPad, sizeof(rndPad));
        SecureZero(maskIn, sizeof(maskIn));
        SecureZero(maskOut, sizeof(maskOut));

        // ── Extra padding to bloat table size to ~1.2 MB ────────────
        // Makes the WhiteBox look larger, hiding true round count.
        {
            uint8_t *extra = T + TOTAL_TABLE_SIZE - EXTRA_PADDING;
            // Mix in pseudo-random data derived from the tables themselves
            for (size_t i = 0; i < EXTRA_PADDING; ++i)
                extra[i] = T[i % (TOTAL_TABLE_SIZE - EXTRA_PADDING)] ^
                           static_cast<uint8_t>(i * 0x9D);
        }

        return true;
    }

    void WhiteBoxAES::WbEncrypt(const uint8_t *T, const uint8_t in[16],
                                uint8_t out[16])
    {
        uint8_t s[16];
        OBF_BRANCH

        for (int i = 0; i < 16; ++i)
            s[i] = T[OFF_INPUT_ENC + i * 256 + in[i]];

        for (int r = 0; r < REAL_ROUNDS; ++r)
        {
            uint8_t n[16];
            // Randomized column execution order per round
            uint8_t colOrder[4] = {0, 1, 2, 3};
            uint8_t colSeed = s[0] ^ static_cast<uint8_t>(r);
            for (int i = 3; i > 0; --i)
            {
                colSeed = static_cast<uint8_t>(colSeed * 17 + 13);
                int j = colSeed % (i + 1);
                uint8_t t = colOrder[i];
                colOrder[i] = colOrder[j];
                colOrder[j] = t;
            }
            for (int ci = 0; ci < 4; ++ci)
            {
                const int col = colOrder[ci];
                uint8_t tb[4][4];
                for (int k = 0; k < 4; ++k)
                {
                    int srcCol = (col + k) % 4;
                    int srcPos = srcCol * 4 + k;
                    const uint8_t *ty = tyR0_12(T, r, col * 4 + 0);
                    const uint8_t *sub = ty + k * 256 * 4 + s[srcPos] * 4;
                    tb[k][0] = sub[0];
                    tb[k][1] = sub[1];
                    tb[k][2] = sub[2];
                    tb[k][3] = sub[3];
                }

                for (int bp = 0; bp < 4; ++bp)
                {
                    const uint8_t *xh = xorTab(T, r, col, bp, 0, 0);
                    const uint8_t *xl = xorTab(T, r, col, bp, 0, 1);
                    uint8_t v = (xh[(tb[0][bp] >> 4) * 16 + (tb[1][bp] >> 4)] << 4) |
                                xl[(tb[0][bp] & 0xF) * 16 + (tb[1][bp] & 0xF)];

                    xh = xorTab(T, r, col, bp, 1, 0);
                    xl = xorTab(T, r, col, bp, 1, 1);
                    v = (xh[(v >> 4) * 16 + (tb[2][bp] >> 4)] << 4) |
                        xl[(v & 0xF) * 16 + (tb[2][bp] & 0xF)];

                    xh = xorTab(T, r, col, bp, 2, 0);
                    xl = xorTab(T, r, col, bp, 2, 1);
                    v = (xh[(v >> 4) * 16 + (tb[3][bp] >> 4)] << 4) |
                        xl[(v & 0xF) * 16 + (tb[3][bp] & 0xF)];

                    n[col * 4 + bp] = v;
                }
            }
            memcpy(s, n, 16);
            OBF_BRANCH
        }

        // ── Final round + output (VM-randomized execution order) ──
        // The execution order is derived from s[0] to make it appear
        // data-dependent, defeating static trace analysis.
        {
            uint8_t order[16];
            for (int i = 0; i < 16; ++i)
                order[i] = static_cast<uint8_t>(i);
            // Fisher-Yates shuffle seeded by intermediate state
            uint8_t seed = s[0];
            for (int i = 15; i > 0; --i)
            {
                seed = static_cast<uint8_t>(seed * 17 + 13);
                int j = seed % (i + 1);
                uint8_t t = order[i];
                order[i] = order[j];
                order[j] = t;
            }

            uint8_t n[16];
            for (int idx = 0; idx < 16; ++idx)
            {
                const int outPos = order[idx];
                const int outCol = outPos / 4;
                const int outRow = outPos % 4;
                const int srcCol = (outCol + outRow) % 4;
                const int srcPos = srcCol * 4 + outRow;
                n[outPos] = tyR13(T, outPos)[s[srcPos]];
            }
            memcpy(s, n, 16);
        }

        OBF_BRANCH
        for (int i = 0; i < 16; ++i)
            out[i] =
                    T[OFF_OUTPUT_DEC + i * 256 + s[i]] ^ T[OFF_PADDING + 32 + i];
    }

    void WhiteBoxAES::GfMul(const uint8_t a[16], const uint8_t b[16],
                            uint8_t z[16])
    {
        uint8_t V[16], B[16];
        memcpy(V, a, 16);
        memcpy(B, b, 16);
        memset(z, 0, 16);

        for (int i = 0; i < 128; i++)
        {
            if (B[i / 8] & (1 << (7 - i % 8)))
            {
                for (int j = 0; j < 16; j++)
                    z[j] ^= V[j];
            }
            const uint8_t lsb = V[15] & 1;

            for (int j = 15; j > 0; j--)
                V[j] = (V[j] >> 1) | (V[j - 1] << 7);
            V[0] >>= 1;
            if (lsb)
                V[0] ^= 0xE1;
        }
    }

    void WhiteBoxAES::GHash(const uint8_t H[16], const uint8_t *A, size_t aLen,
                            const uint8_t *C, size_t cLen, uint8_t y[16])
    {
        memset(y, 0, 16);

        auto proc = [&](const uint8_t *data, size_t len)
        {
            for (size_t i = 0; i < len; i += 16)
            {
                const size_t n = (std::min)(len - i, static_cast<size_t>(16));
                for (size_t j = 0; j < n; ++j)
                    y[j] ^= data[i + j];
                GfMul(y, H, y);
            }
        };
        proc(A, aLen);
        proc(C, cLen);

        uint8_t lb[16] = {};
        const uint64_t aBits = aLen * 8;
        const uint64_t cBits = cLen * 8;
        for (int i = 0; i < 8; ++i)
        {
            lb[7 - i] = static_cast<uint8_t>(aBits >> (i * 8));
            lb[15 - i] = static_cast<uint8_t>(cBits >> (i * 8));
        }
        for (int j = 0; j < 16; ++j)
            y[j] ^= lb[j];
        GfMul(y, H, y);
    }

    bool WhiteBoxAES::GcmDecrypt(const uint8_t *T, const uint8_t *iv,
                                 const size_t ivSize, const uint8_t *cipher,
                                 const size_t cipherSize,
                                 std::vector<uint8_t> &outPlaintext,
                                 const uint8_t *aad, size_t aadSize)
    {
        outPlaintext.clear();
        if (!T || !iv || !cipher || (aadSize && !aad) || aadSize > UINT64_MAX / 8 ||
            cipherSize > ULONG_MAX || ivSize != 12 || cipherSize < 16)
        {
            return false;
        }

        const size_t ctLen = cipherSize - 16;
        const uint8_t *tag = cipher + ctLen;

        uint8_t H[16];
        {
            uint8_t z[16] = {};
            WbEncrypt(T, z, H);
        }

        outPlaintext.resize(ctLen);
        uint8_t ctr[16];
        memcpy(ctr, iv, 12);
        *reinterpret_cast<uint32_t *>(ctr + 12) = _byteswap_ulong(2);

        for (size_t i = 0; i < ctLen; i += 16)
        {
            uint8_t ks[16];
            WbEncrypt(T, ctr, ks);

            const auto pc = reinterpret_cast<uint32_t *>(ctr + 12);
            *pc = _byteswap_ulong(_byteswap_ulong(*pc) + 1);

            const size_t n = (std::min)(ctLen - i, static_cast<size_t>(16));
            for (size_t j = 0; j < n; ++j)
                outPlaintext[i + j] = cipher[i + j] ^ ks[j];
        }

        uint8_t gh[16];
        GHash(H, aad, aadSize, cipher, ctLen, gh);

        memcpy(ctr, iv, 12);
        *reinterpret_cast<uint32_t *>(ctr + 12) = _byteswap_ulong(1);
        uint8_t E0[16];
        WbEncrypt(T, ctr, E0);
        for (int j = 0; j < 16; ++j)
            gh[j] ^= E0[j];

        uint8_t diff = 0;
        for (int j = 0; j < 16; ++j)
            diff |= gh[j] ^ tag[j];
        if (diff)
        {
            SecureZero(outPlaintext.data(), outPlaintext.size());
            outPlaintext.clear();
            return false;
        }
        return true;
    }
} // namespace Encrypto
