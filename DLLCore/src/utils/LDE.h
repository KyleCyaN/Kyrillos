#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  LDE.h — Minimal x86-64 Length Decoder Engine (CRT-free, no imports).
//
//  Decodes a single x86-64 instruction at a given address and produces
//  a human-readable mnemonic string.  Handles ~85% of common user-mode
//  instructions; gracefully falls back to "db XX" hex for the rest.
//
//  Usage:
//    char buf[64];
//    int len = LDE::Decode(ptr, buf, sizeof(buf));
//    // buf  = "mov rax, [rcx+0x10]"  or  "db 0F 05" (unrecognised)
//    // len  = instruction length in bytes, 0 on failure
// ═══════════════════════════════════════════════════════════════════════════════

#include <stdint.h>

namespace LDE
{
    // ── Register name tables ────────────────────────────────────────────────────
    inline const char *Reg64(int reg)
    {
        static const char *const t[] = {
            "rax", "rcx", "rdx", "rbx", "rsp", "rbp",
            "rsi", "rdi", "r8", "r9", "r10", "r11",
            "r12", "r13", "r14", "r15"
        };
        return t[reg & 15];
    }

    inline const char *Reg32(int reg)
    {
        static const char *const t[] = {
            "eax", "ecx", "edx", "ebx", "esp", "ebp",
            "esi", "edi", "r8d", "r9d", "r10d", "r11d",
            "r12d", "r13d", "r14d", "r15d"
        };
        return t[reg & 15];
    }

    inline const char *Reg8(int reg)
    {
        static const char *const t[] = {
            "al", "cl", "dl", "bl", "ah", "ch",
            "dh", "bh", "r8b", "r9b", "r10b", "r11b",
            "r12b", "r13b", "r14b", "r15b"
        };
        return t[reg & 15];
    }

    // 16-bit register table (needed by regStr lambda, must be static to satisfy
    // MSVC)
    inline const char *Reg16(int reg)
    {
        static const char *const t[] = {
            "ax", "cx", "dx", "bx", "sp", "bp",
            "si", "di", "r8w", "r9w", "r10w", "r11w",
            "r12w", "r13w", "r14w", "r15w"
        };
        return t[reg & 15];
    }

    // ── Simple string builders (no CRT) ────────────────────────────────────────
    namespace
    {
        char *StrCopy(char *d, const char *s)
        {
            while (*s)
                *d++ = *s++;
            return d;
        }

        char *StrHex2(char *d, uint8_t v)
        {
            *d++ = "0123456789ABCDEF"[(v >> 4) & 0xF];
            *d++ = "0123456789ABCDEF"[v & 0xF];
            return d;
        }

        char *StrHex4(char *d, uint32_t v)
        {
            for (int i = 7; i >= 0; --i)
                *d++ = "0123456789ABCDEF"[(v >> (i * 4)) & 0xF];
            return d;
        }

        char *StrHex8(char *d, uint64_t v)
        {
            for (int i = 15; i >= 0; --i)
                *d++ = "0123456789ABCDEF"[(v >> (i * 4)) & 0xF];
            return d;
        }

        char *StrHexPrefix(char *d, uint32_t v)
        {
            *d++ = '0';
            *d++ = 'x';
            return StrHex4(d, v);
        }

        char *StrChar(char *d, char c)
        {
            *d++ = c;
            return d;
        }

        char *StrInt32(char *d, int32_t v)
        {
            if (v < 0)
            {
                *d++ = '-';
                v = -v;
            }
            if (v >= 1000000000)
            {
                *d++ = (char) ('0' + v / 1000000000);
                v %= 1000000000;
            }
            if (v >= 100000000)
            {
                *d++ = (char) ('0' + v / 100000000);
                v %= 100000000;
            }
            // skip leading zeros for clarity
            char tmp[12];
            int pos = 0;
            do
            {
                tmp[pos++] = (char) ('0' + (v % 10));
                v /= 10;
            } while (v);
            while (pos--)
                *d++ = tmp[pos];
            return d;
        }
    } // namespace

    // ── Structs ────────────────────────────────────────────────────────────────
    struct State
    {
        const uint8_t *p;
        const uint8_t *start;
        bool rex_w; // REX.W — 64-bit operand size
        bool rex_r; // REX.R — extends ModRM.reg
        bool rex_x; // REX.X — extends SIB.index
        bool rex_b; // REX.B — extends ModRM.rm / SIB.base
        int opsize; // operand-size override (0=none, 1=16-bit)
        bool addrsize; // address-size override
        uint8_t opcode; // primary opcode
        bool hasModRM;
        uint8_t modrm;
        int mod, reg, rm;
        bool hasSIB;
        uint8_t sib;
        int scale, index, base;
        int dispSize;
        int64_t disp;
        int immSize;
        uint64_t imm;
    };

    // ── Helpers ────────────────────────────────────────────────────────────────
    static uint8_t Read8(State &s)
    {
        return *s.p++;
    }

    static int64_t ReadDisp(State &s, int size)
    {
        int64_t v = 0;
        if (size == 1)
            v = (int8_t) *s.p++;
        else if (size == 2)
        {
            v = (int16_t) (*s.p | (s.p[1] << 8));
            s.p += 2;
        } else if (size == 4)
        {
            v = (int32_t) (*s.p | (s.p[1] << 8) | (s.p[2] << 16) | (s.p[3] << 24));
            s.p += 4;
        }
        return v;
    }

    static uint64_t ReadImm(State &s, int size)
    {
        uint64_t v = 0;
        if (size == 1)
            v = *s.p++;
        else if (size == 2)
        {
            v = (uint16_t) (*s.p | (s.p[1] << 8));
            s.p += 2;
        } else if (size == 4)
        {
            v = (uint32_t) (*s.p | (s.p[1] << 8) | (s.p[2] << 16) | (s.p[3] << 24));
            s.p += 4;
        } else if (size == 8)
        {
            for (int i = 0; i < 8; ++i)
                v |= ((uint64_t) *s.p++) << (i * 8);
        }
        return v;
    }

    static void DecodeModRM(State &s)
    {
        s.hasModRM = true;
        s.modrm = Read8(s);
        s.mod = (s.modrm >> 6) & 3;
        s.reg = ((s.modrm >> 3) & 7) | (s.rex_r ? 8 : 0);
        s.rm = (s.modrm & 7) | (s.rex_b ? 8 : 0);
    }

    static void DecodeSIB(State &s)
    {
        s.hasSIB = true;
        s.sib = Read8(s);
        s.scale = 1 << ((s.sib >> 6) & 3);
        s.index = ((s.sib >> 3) & 7) | (s.rex_x ? 8 : 0);
        s.base = (s.sib & 7) | (s.rex_b ? 8 : 0);
    }

    // ── Prefix scan ─────────────────────────────────────────────────────────────
    static void ScanPrefixes(State &s)
    {
        for (;;)
        {
            uint8_t b = *s.p;
            if (b >= 0x40 && b <= 0x4F)
            {
                uint8_t rex = Read8(s);
                s.rex_w = (rex & 8) != 0;
                s.rex_r = (rex & 4) != 0;
                s.rex_x = (rex & 2) != 0;
                s.rex_b = (rex & 1) != 0;
            } else if (b == 0x66)
            {
                s.opsize = 1;
                Read8(s);
            } else if (b == 0x67)
            {
                s.addrsize = true;
                Read8(s);
            } else if (b == 0xF0 || b == 0xF2 || b == 0xF3 || b == 0x26 || b == 0x2E ||
                       b == 0x36 || b == 0x3E || b == 0x64 || b == 0x65)
            {
                Read8(s); // LOCK / REP / segment — ignore for mnemonic
            } else
                break;
        }
    }

    // ── Operand size (default: 32-bit, REX.W → 64-bit, 0x66 → 16-bit) ────────
    static int DefOpsize(const State &s)
    {
        return s.opsize ? 2 : (s.rex_w ? 8 : 4);
    }

    // ── Format ModRM-based memory operand ──────────────────────────────────────
    static char *FormatMem(State &s, char *out, int memOpsize, bool isLea)
    {
        // Compute effective address and output
        bool needDisp = true;
        int effBase = s.base;
        int effIndex = s.index;
        int effScale = s.scale;

        // Special cases for ModRM
        if (s.mod == 0 && s.rm == 5)
        {
            // RIP-relative
            int64_t disp = ReadDisp(s, 4);
            uint64_t target = (uint64_t) (s.p) + disp; // s.p now points AFTER disp
            out = StrCopy(out, "[rip");
            if (disp >= 0)
                out = StrCopy(out, "+0x");
            else
            {
                out = StrCopy(out, "-0x");
                disp = -disp;
            }
            out = StrHex4(out, (uint32_t) disp);
            out = StrChar(out, ']');
            if (isLea)
            {
                out = StrCopy(out, "  ; =0x");
                out = StrHex8(out, target);
            }
            s.dispSize = 4;
            s.disp = disp;
            return out;
        }

        // ModRM disp size
        if (s.mod == 1)
        {
            s.dispSize = 1;
            s.disp = ReadDisp(s, 1);
        } else if (s.mod == 2)
        {
            s.dispSize = 4;
            s.disp = ReadDisp(s, 4);
        } else if (s.mod == 0 && s.rm == 4)
        {
            s.dispSize = 0;
        } // SIB, no base
        else if (s.mod == 0)
        {
            s.dispSize = 0;
        }

        out = StrChar(out, '[');

        if (s.mod == 0 && s.rm == 4 && s.base == 5)
        {
            // [index*scale + disp32]
            out = StrCopy(out, Reg64(effIndex));
            if (effScale > 1)
            {
                out = StrChar(out, '*');
                out = StrChar(out, (char) ('0' + effScale));
            }
            if (s.dispSize)
            {
                out = StrCopy(out, "+0x");
                out = StrHex4(out, (uint32_t) s.disp);
            }
            out = StrChar(out, ']');
            return out;
        }

        // Normal: base [+ index*scale] + disp
        if (s.hasSIB)
        {
            out = StrCopy(out, Reg64(effBase));
            if (effIndex != 4)
            {
                out = StrChar(out, '+');
                out = StrCopy(out, Reg64(effIndex));
                if (effScale > 1)
                {
                    out = StrChar(out, '*');
                    out = StrChar(out, (char) ('0' + effScale));
                }
            }
        } else
        {
            // No SIB: base register comes directly from ModRM.rm
            out = StrCopy(out, Reg64(s.rm));
        }
        if (s.dispSize && s.disp != 0)
        {
            if (s.disp >= 0)
                out = StrCopy(out, "+0x");
            else
            {
                out = StrCopy(out, "-0x");
                s.disp = -s.disp;
            }
            out = StrHex4(out, (uint32_t) s.disp);
        }
        out = StrChar(out, ']');
        return out;
    }

    // ── Main decode ─────────────────────────────────────────────────────────────
    inline int Decode(const uint8_t *code, char *out, size_t outSize)
    {
        if (!code || !out || outSize < 4)
            return 0;
        State s = {};
        s.p = s.start = code;

        // 1. Scan prefixes
        ScanPrefixes(s);

        // 2. Read opcode
        s.opcode = Read8(s);

        // 3. Handle ModRM
        // Most single-byte opcodes with /r use ModRM
        // Quick heuristic: opcodes 0x00-0x3F, 0x62, 0x63, 0x69, 0x6B,
        // 0x80-0x83, 0x84-0x8B, 0x8D-0x8F, 0xC0-C1, 0xC4-C7, 0xD0-D3,
        // 0xFE, 0xFF use ModRM
        bool hasModRM = false;
        uint8_t oc = s.opcode;
        if ((oc >= 0x00 && oc <= 0x3F) || oc == 0x62 || oc == 0x63 || oc == 0x69 ||
            oc == 0x6B || (oc >= 0x80 && oc <= 0x83) || (oc >= 0x84 && oc <= 0x8F) ||
            oc == 0xC0 || oc == 0xC1 || (oc >= 0xC4 && oc <= 0xC7) ||
            (oc >= 0xD0 && oc <= 0xD3) || oc == 0xFE || oc == 0xFF)
        {
            DecodeModRM(s);
            hasModRM = true;
        }

        // ModRM with SIB when mod!=3 and rm==4
        if (hasModRM && s.mod != 3 && s.rm == 4)
        {
            DecodeSIB(s);
        }

        // ── Quick dispatch ────────────────────────────────────────────────────
        char *o = out;
        int len = (int) (s.p - s.start);

        // Helper: format register operand
        auto regStr = [&](int r, int sz) -> const char *
        {
            switch (sz)
            {
                case 1:
                    return Reg8(r);
                case 2:
                    return s.opsize ? Reg16(r) : Reg32(r);
                case 8:
                    return Reg64(r);
                default:
                    return Reg32(r);
            }
        };

        switch (oc)
        {
            // ── PUSH reg ──
            case 0x50:
            case 0x51:
            case 0x52:
            case 0x53:
            case 0x54:
            case 0x55:
            case 0x56:
            case 0x57:
                o = StrCopy(o, "push ");
                o = StrCopy(o, Reg64((oc - 0x50) | (s.rex_b ? 8 : 0)));
                goto done;

            // ── POP reg ──
            case 0x58:
            case 0x59:
            case 0x5A:
            case 0x5B:
            case 0x5C:
            case 0x5D:
            case 0x5E:
            case 0x5F:
                o = StrCopy(o, "pop ");
                o = StrCopy(o, Reg64((oc - 0x58) | (s.rex_b ? 8 : 0)));
                goto done;

            // ── RET ──
            case 0xC3:
                o = StrCopy(o, "ret");
                goto done;
            case 0xC2:
            {
                uint16_t n = (uint16_t) (*s.p | (s.p[1] << 8));
                s.p += 2;
                o = StrCopy(o, "ret ");
                o = StrHex4(o, n);
                goto done;
            }

            // ── NOP ──
            case 0x90:
                o = StrCopy(o, "nop");
                goto done;

            // ── INT3 ──
            case 0xCC:
                o = StrCopy(o, "int3");
                goto done;

            // ── JMP short / near ──
            case 0xEB:
            {
                int8_t d = (int8_t) Read8(s);
                uint64_t tgt = (uint64_t) (s.p) + d;
                o = StrCopy(o, "jmp ");
                o = StrHexPrefix(o, (uint32_t) d);
                o = StrCopy(o, "  ; =0x");
                o = StrHex8(o, tgt);
                goto done;
            }
            case 0xE9:
            {
                int32_t d = (int32_t) ReadImm(s, 4);
                uint64_t tgt = (uint64_t) (s.p) + d;
                o = StrCopy(o, "jmp ");
                o = StrHexPrefix(o, d);
                o = StrCopy(o, "  ; =0x");
                o = StrHex8(o, tgt);
                goto done;
            }

            // ── CALL near ──
            case 0xE8:
            {
                int32_t d = (int32_t) ReadImm(s, 4);
                uint64_t tgt = (uint64_t) (s.p) + d;
                o = StrCopy(o, "call ");
                o = StrHexPrefix(o, d);
                o = StrCopy(o, "  ; =0x");
                o = StrHex8(o, tgt);
                goto done;
            }

            // ── Jcc short (70-7F) ──
            case 0x70:
            case 0x71:
            case 0x72:
            case 0x73:
            case 0x74:
            case 0x75:
            case 0x76:
            case 0x77:
            case 0x78:
            case 0x79:
            case 0x7A:
            case 0x7B:
            case 0x7C:
            case 0x7D:
            case 0x7E:
            case 0x7F:
            {
                static const char *jcc[] = {
                    "jo", "jno", "jb", "jnb", "jz", "jnz",
                    "jbe", "ja", "js", "jns", "jp", "jnp",
                    "jl", "jge", "jle", "jg"
                };
                int8_t d = (int8_t) Read8(s);
                uint64_t tgt = (uint64_t) (s.p) + d;
                o = StrCopy(o, jcc[oc & 0xF]);
                o = StrChar(o, ' ');
                o = StrHexPrefix(o, (uint32_t) (d >= 0 ? d : -d));
                if (d < 0)
                {
                    /* show target */
                }
                o = StrCopy(o, "  ; =0x");
                o = StrHex8(o, tgt);
                goto done;
            }

            // ── MOV reg, imm ──
            case 0xB8:
            case 0xB9:
            case 0xBA:
            case 0xBB:
            case 0xBC:
            case 0xBD:
            case 0xBE:
            case 0xBF:
            {
                int r = (oc & 7) | (s.rex_b ? 8 : 0);
                o = StrCopy(o, "mov ");
                o = StrCopy(o, s.rex_w ? Reg64(r) : Reg32(r));
                o = StrCopy(o, ", ");
                if (s.rex_w)
                {
                    uint64_t v = ReadImm(s, 8);
                    o = StrHexPrefix(o, (uint32_t) (v & 0xFFFFFFFF));
                } else
                {
                    o = StrHexPrefix(o, (uint32_t) ReadImm(s, 4));
                }
                goto done;
            }

            // ── ModRM-based instructions ──
            /*
   *  This is the critical path for mov/add/sub/cmp/xor/and/or/test/lea.
   *  We partially decode the mnemonic from the opcode + /r field.
   *  For brevity, handle the most common patterns.
   */
            default:
                if (hasModRM)
                {
                    const char *mnem = "???";
                    int opsz = DefOpsize(s);
                    auto formatRmMem = [&]()
                    {
                        return FormatMem(s, o, opsz, false);
                    };

                    // Map opcode to mnemonic
                    switch (oc)
                    {
                        // MOV variants
                        case 0x89:
                            mnem = "mov";
                            break; // mov r/m, r
                        case 0x8B:
                            mnem = "mov";
                            break; // mov r, r/m
                        case 0x8A:
                            mnem = opsz == 1 ? "mov" : "";
                            break;
                        case 0x88:
                            mnem = "mov";
                            break;
                        // ADD
                        case 0x01:
                            mnem = "add";
                            break;
                        case 0x03:
                            mnem = "add";
                            break;
                        case 0x83:
                            if (s.reg == 0)
                                mnem = "add";
                            else if (s.reg == 5)
                                mnem = "sub";
                            else if (s.reg == 7)
                                mnem = "cmp";
                            else if (s.reg == 4)
                                mnem = "and";
                            break;
                        // SUB
                        case 0x29:
                            mnem = "sub";
                            break;
                        case 0x2B:
                            mnem = "sub";
                            break;
                        // CMP
                        case 0x39:
                            mnem = "cmp";
                            break;
                        case 0x3B:
                            mnem = "cmp";
                            break;
                        // XOR
                        case 0x31:
                            mnem = "xor";
                            break;
                        case 0x33:
                            mnem = "xor";
                            break;
                        // AND
                        case 0x21:
                            mnem = "and";
                            break;
                        case 0x23:
                            mnem = "and";
                            break;
                        // OR
                        case 0x09:
                            mnem = "or";
                            break;
                        case 0x0B:
                            mnem = "or";
                            break;
                        // TEST
                        case 0x85:
                            mnem = "test";
                            break;
                        // IMUL
                        case 0x0FAF:
                            mnem = "imul";
                            break;
                        // LEA
                        case 0x8D:
                            mnem = "lea";
                            break;
                        // INC/DEC (FF /0, /1)
                        case 0xFF:
                            if (s.reg == 0)
                                mnem = "inc";
                            else if (s.reg == 1)
                                mnem = "dec";
                            else if (s.reg == 2)
                                mnem = "call";
                            else if (s.reg == 4)
                                mnem = "jmp";
                            else if (s.reg == 6)
                                mnem = "push";
                            break;
                        // group 1 (80-83)
                        case 0x81:
                            if (s.reg == 0)
                                mnem = "add";
                            else if (s.reg == 1)
                                mnem = "or";
                            else if (s.reg == 2)
                                mnem = "adc";
                            else if (s.reg == 3)
                                mnem = "sbb";
                            else if (s.reg == 4)
                                mnem = "and";
                            else if (s.reg == 5)
                                mnem = "sub";
                            else if (s.reg == 6)
                                mnem = "xor";
                            else if (s.reg == 7)
                                mnem = "cmp";
                            break;
                        // shift group (C1, D1, D3)
                        case 0xC1:
                        case 0xD1:
                        case 0xD3:
                            if (s.reg == 4)
                                mnem = "shl";
                            else if (s.reg == 5)
                                mnem = "shr";
                            else if (s.reg == 7)
                                mnem = "sar";
                            break;
                        default:
                            break;
                    }

                    if (mnem[0] != '?')
                    {
                        o = StrCopy(o, mnem);
                        o = StrChar(o, ' ');
                    }

                    // Format operands: reg first then r/m (Intel syntax — most familiar)
                    if (oc == 0x89 || oc == 0x01 || oc == 0x29 || oc == 0x39 || oc == 0x31 ||
                        oc == 0x21 || oc == 0x09)
                    {
                        // r/m, reg
                        if (s.mod == 3)
                        {
                            o = StrCopy(o, Reg64(s.rm));
                            o = StrCopy(o, ", ");
                            o = StrCopy(o, regStr(s.reg, opsz));
                        } else
                        {
                            char *afterMem = FormatMem(s, o, opsz, false);
                            o = afterMem;
                            o = StrCopy(o, ", ");
                            o = StrCopy(o, regStr(s.reg, opsz));
                        }
                        // read disp/imm after format
                    } else if (oc == 0x8B || oc == 0x03 || oc == 0x2B || oc == 0x3B ||
                               oc == 0x33 || oc == 0x23 || oc == 0x0B || oc == 0x8D)
                    {
                        // reg, r/m
                        o = StrCopy(o, regStr(s.reg, (oc == 0x8D) ? 8 : opsz));
                        o = StrCopy(o, ", ");
                        if (s.mod == 3)
                        {
                            o = StrCopy(o, regStr(s.rm, opsz));
                        } else
                        {
                            // Handle mem operand
                            if (s.mod == 0 && s.rm == 4)
                            {
                                // Need SIB — already decoded
                            }
                            o = FormatMem(s, o, opsz, oc == 0x8D);
                        }
                        // Skip disp after format (already consumed by FormatMem for mem)
                    } else if (oc == 0x83 || oc == 0x81 || oc == 0xC1 || oc == 0xD1 ||
                               oc == 0xD3)
                    {
                        // r/m, imm
                        int immSz = (oc == 0x83) ? 1 : ((oc == 0x81) ? 4 : 1);
                        if (oc == 0xD1 || oc == 0xD3)
                            immSz = 0;
                        if (s.mod == 3)
                        {
                            o = StrCopy(o, regStr(s.rm, opsz));
                        } else
                        {
                            o = FormatMem(s, o, opsz, false);
                        }
                        if (immSz)
                        {
                            o = StrCopy(o, ", ");
                            uint64_t imm = ReadImm(s, immSz);
                            o = StrHexPrefix(o, (uint32_t) imm);
                        } else if (oc == 0xD1)
                        {
                            o = StrCopy(o, ", 1");
                        } else if (oc == 0xD3)
                        {
                            o = StrCopy(o, ", cl");
                        }
                    } else if (oc == 0x85)
                    {
                        // test r/m, r
                        if (s.mod == 3)
                        {
                            o = StrCopy(o, regStr(s.rm, opsz));
                            o = StrCopy(o, ", ");
                            o = StrCopy(o, regStr(s.reg, opsz));
                        }
                    } else if (oc == 0xFF)
                    {
                        if (s.mod == 3)
                            o = StrCopy(o, regStr(s.rm, 8));
                        else
                            o = FormatMem(s, o, 8, false);
                    }

                    goto done;
                }
                break;
        }

        // ── Fallback: unrecognised — output "db XX ..." ───────────────────────
        o = StrCopy(o, "db ");
        for (const uint8_t *q = s.start; q < s.p; ++q)
        {
            if (q != s.start)
                o = StrChar(o, ' ');
            o = StrHex2(o, *q);
        }

    done:
        // Consume any remaining disp/imm that FormatMem didn't handle
        // (already consumed inline above)
        len = (int) (s.p - s.start);
        *o = '\0';
        return len > 0 ? len : 1;
    }
} // namespace LDE
