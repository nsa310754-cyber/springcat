/*
 * br32: NEON (32bit の ARM の、まとめて計算する命令) を読み解いて動かす (仮想 CPU 用)。
 * w は ARM (A32) の形の 32bit (Thumb のものは dec.c で並べ替えてある)。
 */
/* 掛け算と足し算を 1 つ (fma) にまとめない (ARM の vmla は別々に丸める) */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#else
#pragma GCC optimize("fp-contract=off")
#endif
#include <math.h>
#include <string.h>
#include "cpu.h"

#define BIT(w, n) (((w) >> (n)) & 1u)
#define BITS(w, hi, lo) (((w) >> (lo)) & ((1u << ((hi) - (lo) + 1)) - 1u))

static u8 *RB(cpu_t *c, unsigned d) { return (u8 *) &c->d[d & 31]; }

/* 要素を読む・書く (レジスタ d から続けて) */
static u64 gel(cpu_t *c, unsigned d, unsigned i, unsigned esz) {
    u8 *p = RB(c, d) + i * esz;
    u64 v = 0;
    memcpy(&v, p, esz);
    return v;
}

static void sel_(cpu_t *c, unsigned d, unsigned i, unsigned esz, u64 v) {
    u8 *p = RB(c, d) + i * esz;
    memcpy(p, &v, esz);
}

static s64 sx(u64 v, unsigned esz) {
    unsigned b = esz * 8;
    if (b >= 64) return (s64) v;
    return (s64) (v << (64 - b)) >> (64 - b);
}

static u64 mask(unsigned esz) { return esz >= 8 ? ~0ull : (1ull << (esz * 8)) - 1; }

static u64 satq(cpu_t *c, s64 v, unsigned esz, int uns) {
    if (uns) {
        u64 mx = mask(esz);
        if (v < 0) { c->fpscr |= 1u << 27; return 0; }
        if ((u64) v > mx) { c->fpscr |= 1u << 27; return mx; }
        return (u64) v;
    }
    s64 mx = (s64) (mask(esz) >> 1), mn = -mx - 1;
    if (v > mx) { c->fpscr |= 1u << 27; return (u64) mx; }
    if (v < mn) { c->fpscr |= 1u << 27; return (u64) mn & mask(esz); }
    return (u64) v & mask(esz);
}

/* 64bit の飽和 (足し算・引き算) */
static u64 sat64_add(cpu_t *c, u64 a, u64 b, int uns, int sub) {
    if (uns) {
        if (sub) { if (b > a) { c->fpscr |= 1u << 27; return 0; } return a - b; }
        u64 r = a + b;
        if (r < a) { c->fpscr |= 1u << 27; return ~0ull; }
        return r;
    }
    s64 x = (s64) a, y = (s64) b, r;
    if (sub ? __builtin_sub_overflow(x, y, &r) : __builtin_add_overflow(x, y, &r)) {
        c->fpscr |= 1u << 27;
        return (sub ? (y < 0) : (y > 0)) ? (u64) INT64_MAX : (u64) INT64_MIN;
    }
    return (u64) r;
}

static float f32(u64 v) { float f; u32 x = (u32) v; memcpy(&f, &x, 4); return f; }
static u64 b32(float f) { u32 x; memcpy(&x, &f, 4); return x; }

static void store_tmp(cpu_t *c, unsigned d, const u8 *tmp, unsigned bytes) {
    memcpy(RB(c, d), tmp, bytes);
}

/* シフト (レジスタで量を指定。負なら右へ) */
static u64 shl_reg(cpu_t *c, u64 v, s64 sh, unsigned esz, int uns, int rnd, int sat) {
    unsigned b = esz * 8;
    s64 val = uns ? (s64) v : sx(v, esz);
    if (sh >= 0) {
        if (sat) {
            if (uns) {
                u64 uv = v;
                if (sh >= (s64) b) return uv ? (c->fpscr |= 1u << 27, mask(esz)) : 0;
                u64 r = (uv << sh) & mask(esz);
                if ((r >> sh) != uv) { c->fpscr |= 1u << 27; return mask(esz); }
                return r;
            }
            if (sh >= (s64) b) {
                if (val == 0) return 0;
                c->fpscr |= 1u << 27;
                return val < 0 ? (u64) (-(s64) (mask(esz) >> 1) - 1) & mask(esz) : mask(esz) >> 1;
            }
            s64 r = (s64) ((u64) val << sh);
            if (b < 64) r = sx((u64) r, esz);
            if ((r >> sh) != val) {
                c->fpscr |= 1u << 27;
                return val < 0 ? (u64) (-(s64) (mask(esz) >> 1) - 1) & mask(esz) : mask(esz) >> 1;
            }
            return (u64) r & mask(esz);
        }
        if (sh >= (s64) b) return 0;
        return (v << sh) & mask(esz);
    }
    s64 n = -sh;
    if (rnd && n > (s64) b) return 0; /* 丸めても 0 */
    if (n > (s64) b) n = b;
    if (rnd) {
        if (uns) {
            unsigned __int128 t = (unsigned __int128) v + ((unsigned __int128) 1 << (n - 1));
            return (u64) (t >> n) & mask(esz);
        }
        __int128 t = (__int128) val + ((__int128) 1 << (n - 1));
        return (u64) (t >> n) & mask(esz);
    }
    if (uns) return n >= 64 ? 0 : (v >> n);
    return (u64) (n >= 64 ? (val < 0 ? -1 : 0) : (val >> n)) & mask(esz);
}

static unsigned clz_n(u64 v, unsigned bits) {
    unsigned n = 0;
    for (int i = (int) bits - 1; i >= 0 && !((v >> i) & 1); i--) n++;
    return n;
}

static float recip_est(float x) { return 1.0f / x; }
static float rsqrt_est(float x) { return 1.0f / sqrtf(x); }

/* ------------------------------------------------------------------ 3 つのレジスタ (同じ長さ) */

static int three_same(cpu_t *c, u32 w) {
    unsigned U = BIT(w, 24), A = BITS(w, 11, 8), B = BIT(w, 4), C = BITS(w, 21, 20), Q = BIT(w, 6);
    unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12), n = BIT(w, 7) << 4 | BITS(w, 19, 16), m = BIT(w, 5) << 4 | BITS(w, 3, 0);
    unsigned bytes = Q ? 16 : 8, esz = 1u << C, cnt = bytes / esz;
    u8 tmp[16];
    if (Q && ((d | n | m) & 1)) return 0;
    if (A == 1 && B == 1) { /* 論理 */
        u64 r[2];
        for (unsigned i = 0; i < bytes / 8; i++) {
            u64 a = c->d[n + i], b = c->d[m + i], dd = c->d[d + i];
            if (!U) {
                switch (C) {
                    case 0: r[i] = a & b; break;
                    case 1: r[i] = a & ~b; break;
                    case 2: r[i] = a | b; break;
                    default: r[i] = a | ~b; break;
                }
            } else {
                switch (C) {
                    case 0: r[i] = a ^ b; break;
                    case 1: r[i] = (dd & a) | (~dd & b); break;  /* vbsl */
                    case 2: r[i] = (b & a) | (~b & dd); break;  /* vbit */
                    default: r[i] = (~b & a) | (b & dd); break; /* vbif */
                }
            }
        }
        memcpy(RB(c, d), r, bytes);
        return 1;
    }
    if (A >= 13 || (A == 12 && B == 1)) { /* 浮動小数点 */
        if (C & 1) return 0;
        unsigned hi = C >> 1;
        float r[4];
        unsigned k = bytes / 4;
        int pair = 0;
        for (unsigned i = 0; i < k; i++) {
            float a = f32(gel(c, n, i, 4)), b = f32(gel(c, m, i, 4)), acc = f32(gel(c, d, i, 4));
            float v;
            switch (A) {
                case 12: v = hi ? fmaf(-a, b, acc) : fmaf(a, b, acc); break;
                case 13:
                    if (!B) {
                        if (!U) v = hi ? a - b : a + b;
                        else if (!hi) { pair = 1; v = 0; }
                        else v = fabsf(a - b);
                    } else {
                        if (!U) v = hi ? acc - a * b : acc + a * b;
                        else if (!hi) v = a * b;
                        else return 0;
                    }
                    break;
                case 14: {
                    u32 t;
                    if (!B) {
                        if (!U && !hi) t = a == b;
                        else if (U && !hi) t = a >= b;
                        else if (U && hi) t = a > b;
                        else return 0;
                    } else {
                        if (!U) return 0;
                        t = hi ? fabsf(a) > fabsf(b) : fabsf(a) >= fabsf(b);
                    }
                    u64 bits = t ? 0xffffffffu : 0;
                    v = f32(bits);
                    break;
                }
                default: /* 15 */
                    if (!B) {
                        if (!U) v = hi ? (isnan(a) || isnan(b) ? NAN : fminf(a, b)) : (isnan(a) || isnan(b) ? NAN : fmaxf(a, b));
                        else { pair = 2 + hi; v = 0; }
                    } else {
                        if (U) return 0;
                        v = hi ? (3.0f - a * b) / 2.0f : 2.0f - a * b;
                    }
                    break;
            }
            r[i] = v;
        }
        if (pair) { /* vpadd・vpmax・vpmin (D だけ) */
            if (Q) return 0;
            float a0 = f32(gel(c, n, 0, 4)), a1 = f32(gel(c, n, 1, 4)), b0 = f32(gel(c, m, 0, 4)), b1 = f32(gel(c, m, 1, 4));
            if (pair == 1) { r[0] = a0 + a1; r[1] = b0 + b1; }
            else if (pair == 2) { r[0] = fmaxf(a0, a1); r[1] = fmaxf(b0, b1); }
            else { r[0] = fminf(a0, a1); r[1] = fminf(b0, b1); }
        }
        for (unsigned i = 0; i < k; i++) {
            u64 bv = b32(r[i]);
            memcpy(tmp + 4 * i, &bv, 4);
        }
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    /* 整数 */
    if (A == 10 || (A == 11 && B == 1)) { /* 隣どうし (pairwise): D だけ */
        if (Q) return 0;
        unsigned half = cnt / 2;
        for (unsigned i = 0; i < cnt; i++) {
            unsigned src = i < half ? n : m, j = (i % half) * 2;
            u64 x = gel(c, src, j, esz), y = gel(c, src, j + 1, esz), v;
            if (A == 11) v = x + y;
            else {
                int mn = B;
                if (U) v = mn ? (x < y ? x : y) : (x > y ? x : y);
                else v = mn ? (sx(x, esz) < sx(y, esz) ? x : y) : (sx(x, esz) > sx(y, esz) ? x : y);
            }
            sel_(c, 0, 0, 0, 0);
            memcpy(tmp + i * esz, &v, esz);
        }
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    for (unsigned i = 0; i < cnt; i++) {
        u64 a = gel(c, n, i, esz), b = gel(c, m, i, esz), dd = gel(c, d, i, esz), v = 0;
        s64 sa = sx(a, esz), sb = sx(b, esz);
        switch (A) {
            case 0:
                if (!B) v = (u64) (U ? (s64) ((a + b) >> 1) : ((sa + sb) >> 1)); /* vhadd */
                else if (esz == 8) v = sat64_add(c, a, b, U, 0);
                else v = satq(c, U ? (s64) (a + b) : sa + sb, esz, U);
                if (!B && U && esz == 8) v = (a >> 1) + (b >> 1) + (a & b & 1);
                break;
            case 1: /* vrhadd */
                if (esz == 8) return 0;
                v = (u64) (U ? (s64) ((a + b + 1) >> 1) : ((sa + sb + 1) >> 1));
                break;
            case 2:
                if (!B) v = (u64) (U ? ((s64) a - (s64) b) >> 1 : (sa - sb) >> 1);
                else if (esz == 8) v = sat64_add(c, a, b, U, 1);
                else v = satq(c, U ? (s64) a - (s64) b : sa - sb, esz, U);
                break;
            case 3: /* vcgt・vcge */
                if (U) v = B ? (a >= b) : (a > b);
                else v = B ? (sa >= sb) : (sa > sb);
                v = v ? mask(esz) : 0;
                break;
            case 4: case 5: { /* vshl・vqshl・vrshl・vqrshl (量は b の下の 8bit) */
                /* vshl Vd, Vm, Vn: 動かすのは Vm、量は Vn */
                s64 sh = (int8_t) (a & 0xff);
                v = shl_reg(c, b, sh, esz, U, A == 5, B);
                break;
            }
            case 6: /* vmax・vmin */
                if (U) v = B ? (a < b ? a : b) : (a > b ? a : b);
                else v = B ? (sa < sb ? a : b) : (sa > sb ? a : b);
                break;
            case 7: { /* vabd・vaba */
                u64 diff = U ? (a > b ? a - b : b - a) : (u64) (sa > sb ? sa - sb : sb - sa);
                v = B ? dd + diff : diff;
                break;
            }
            case 8:
                if (!B) v = U ? a - b : a + b;
                else v = U ? (a == b ? mask(esz) : 0) : ((a & b) ? mask(esz) : 0);
                break;
            case 9:
                if (!B) v = U ? dd - a * b : dd + a * b;
                else if (!U) v = a * b;
                else { /* vmul.p8 */
                    if (esz != 1) return 0;
                    u64 r = 0;
                    for (int k = 0; k < 8; k++) if ((b >> k) & 1) r ^= a << k;
                    v = r;
                }
                break;
            case 11: { /* vqdmulh・vqrdmulh */
                if (esz != 2 && esz != 4) return 0;
                __int128 p = (__int128) sa * sb * 2;
                if (U) p += (__int128) 1 << (esz * 8 - 1);
                v = satq(c, (s64) (p >> (esz * 8)), esz, 0);
                break;
            }
            default:
                return 0;
        }
        v &= mask(esz);
        memcpy(tmp + i * esz, &v, esz);
    }
    store_tmp(c, d, tmp, bytes);
    return 1;
}

/* ------------------------------------------------------------------ 1 つのレジスタと即値 */

static u64 adv_simd_imm(unsigned op, unsigned cmode, u32 imm8) {
    u64 i8 = imm8, r = 0;
    switch (cmode >> 1) {
        case 0: r = i8 | i8 << 32; break;
        case 1: r = (i8 << 8) | (i8 << 40); break;
        case 2: r = (i8 << 16) | (i8 << 48); break;
        case 3: r = (i8 << 24) | (i8 << 56); break;
        case 4: r = (i8 | i8 << 16) * 0x0000000100000001ull; break;
        case 5: r = ((i8 << 8) | (i8 << 24)) * 0x0000000100000001ull; break;
        case 6:
            if (!(cmode & 1)) r = ((i8 << 8) | 0xff) * 0x0000000100000001ull;
            else r = ((i8 << 16) | 0xffff) * 0x0000000100000001ull;
            break;
        default:
            if (!(cmode & 1) && !op) r = i8 * 0x0101010101010101ull;
            else if (!(cmode & 1) && op) {
                for (int k = 0; k < 8; k++) if ((imm8 >> k) & 1) r |= 0xffull << (8 * k);
            } else if ((cmode & 1) && !op) {
                u32 a = BIT(imm8, 7), b = BIT(imm8, 6), cd = imm8 & 0x3f;
                u32 f = a << 31 | (b ? 0x3e000000u : 0x40000000u) | cd << 19;
                r = (u64) f | (u64) f << 32;
            } else {
                r = 0;
            }
            break;
    }
    return r;
}

static int one_reg_imm(cpu_t *c, u32 w) {
    unsigned Q = BIT(w, 6), op = BIT(w, 5), cmode = BITS(w, 11, 8);
    unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12);
    u32 imm8 = BIT(w, 24) << 7 | BITS(w, 18, 16) << 4 | BITS(w, 3, 0);
    if (Q && (d & 1)) return 0;
    u64 v = adv_simd_imm(op, cmode, imm8);
    if (cmode == 15 && op) return 0;
    for (unsigned i = 0; i <= Q; i++) {
        u64 cur = c->d[d + i];
        int is_orr_bic = (cmode < 12 && (cmode & 1));
        if (is_orr_bic) c->d[d + i] = op ? cur & ~v : cur | v;
        else if (op && cmode != 14) c->d[d + i] = ~v;
        else c->d[d + i] = v;
    }
    return 1;
}

/* ------------------------------------------------------------------ 2 つのレジスタとシフト */

static int two_shift(cpu_t *c, u32 w) {
    unsigned U = BIT(w, 24), A = BITS(w, 11, 8), L = BIT(w, 7), Q = BIT(w, 6), B = BIT(w, 6);
    unsigned imm6 = BITS(w, 21, 16);
    unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12), m = BIT(w, 5) << 4 | BITS(w, 3, 0);
    unsigned esz, sh;
    u8 tmp[16];
    if (L) { esz = 8; sh = imm6; }
    else if (imm6 & 0x20) { esz = 4; sh = imm6 - 32; }
    else if (imm6 & 0x10) { esz = 2; sh = imm6 - 16; }
    else if (imm6 & 0x08) { esz = 1; sh = imm6 - 8; }
    else return 0;
    unsigned bits = esz * 8, rsh = bits - sh; /* 右シフトの量 */
    if (A <= 4) { /* vshr・vsra・vrshr・vrsra・vsri */
        if (Q && ((d | m) & 1)) return 0;
        unsigned bytes = Q ? 16 : 8, cnt = bytes / esz;
        for (unsigned i = 0; i < cnt; i++) {
            u64 a = gel(c, m, i, esz), dd = gel(c, d, i, esz), v;
            if (A == 4) { /* vsri */
                if (!U) return 0;
                u64 mk = rsh >= 64 ? 0 : (mask(esz) >> rsh);
                v = (dd & ~mk) | ((rsh >= 64 ? 0 : a >> rsh) & mk);
            } else {
                v = shl_reg(c, a, -(s64) rsh, esz, U, A >= 2, 0);
                if (A == 1 || A == 3) v = dd + v;
            }
            v &= mask(esz);
            memcpy(tmp + i * esz, &v, esz);
        }
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    if (A == 5 || A == 6 || A == 7) { /* vshl・vsli・vqshl(u) imm */
        if (Q && ((d | m) & 1)) return 0;
        unsigned bytes = Q ? 16 : 8, cnt = bytes / esz;
        for (unsigned i = 0; i < cnt; i++) {
            u64 a = gel(c, m, i, esz), dd = gel(c, d, i, esz), v;
            if (A == 5) {
                if (!U) v = (a << sh) & mask(esz);
                else { u64 mk = (mask(esz) << sh) & mask(esz); v = (dd & ~mk) | ((a << sh) & mk); }
            } else if (A == 7) {
                v = shl_reg(c, a, sh, esz, U, 0, 1);
            } else { /* vqshlu (signed → unsigned) */
                if (!U) return 0;
                s64 sa = sx(a, esz);
                if (sa < 0) { v = 0; c->fpscr |= 1u << 27; }
                else v = shl_reg(c, a, sh, esz, 1, 0, 1);
            }
            v &= mask(esz);
            memcpy(tmp + i * esz, &v, esz);
        }
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    if (A == 8 || A == 9) { /* 狭める右シフト: vshrn・vrshrn・vqshrn・vqrshrn・vqshrun */
        if (L || (m & 1)) return 0;
        unsigned nesz = esz; /* 結果の要素の大きさ */
        unsigned sesz = esz * 2; /* 元 */
        rsh = nesz * 16 - imm6; /* 元の大きさ×8 − imm6 */
        for (unsigned i = 0; i < 8 / nesz; i++) {
            u64 a = gel(c, m, i, sesz);
            int rnd = B;
            u64 v;
            if (A == 8 && !U) { /* vshrn・vrshrn */
                v = shl_reg(c, a, -(s64) rsh, sesz, 1, rnd, 0) & mask(nesz);
            } else if (A == 8 && U) { /* vqshrun・vqrshrun (signed → unsigned) */
                s64 sv = (s64) shl_reg(c, a, -(s64) rsh, sesz, 0, rnd, 0);
                sv = sx((u64) sv, sesz);
                v = satq(c, sv, nesz, 1);
            } else { /* vqshrn・vqrshrn */
                u64 r = shl_reg(c, a, -(s64) rsh, sesz, U, rnd, 0);
                s64 sv = U ? (s64) r : sx(r, sesz);
                v = satq(c, sv, nesz, U);
            }
            memcpy(tmp + i * nesz, &v, nesz);
        }
        store_tmp(c, d, tmp, 8);
        return 1;
    }
    if (A == 10 && !B) { /* vshll・vmovl */
        if (L || (d & 1)) return 0;
        for (unsigned i = 0; i < 8 / esz; i++) {
            u64 a = gel(c, m, i, esz);
            u64 v = U ? a : (u64) sx(a, esz);
            v = (v << sh) & mask(esz * 2);
            memcpy(tmp + i * esz * 2, &v, esz * 2);
        }
        store_tmp(c, d, tmp, 16);
        return 1;
    }
    if (A == 14 || A == 15) { /* vcvt 固定小数点 */
        if (Q && ((d | m) & 1)) return 0;
        unsigned frac = 64 - imm6;
        unsigned bytes = Q ? 16 : 8;
        int to_fixed = A == 15;
        for (unsigned i = 0; i < bytes / 4; i++) {
            u64 a = gel(c, m, i, 4), v;
            if (to_fixed) {
                double f = (double) f32(a) * ldexp(1.0, (int) frac);
                f = trunc(f);
                if (U) v = isnan(f) || f <= 0 ? 0 : f >= 4294967295.0 ? 0xffffffffu : (u64) f;
                else v = isnan(f) ? 0 : f >= 2147483647.0 ? 0x7fffffffu : f <= -2147483648.0 ? 0x80000000u : (u64) (u32) (s32) f;
            } else {
                double f = U ? (double) (u32) a : (double) (s32) a;
                v = b32((float) (f / ldexp(1.0, (int) frac)));
            }
            memcpy(tmp + 4 * i, &v, 4);
        }
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ 3 つのレジスタ (違う長さ) */

static int three_diff(cpu_t *c, u32 w) {
    unsigned U = BIT(w, 24), A = BITS(w, 11, 8), C = BITS(w, 21, 20);
    unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12), n = BIT(w, 7) << 4 | BITS(w, 19, 16), m = BIT(w, 5) << 4 | BITS(w, 3, 0);
    unsigned esz = 1u << C, wsz = esz * 2, cnt = 8 / esz;
    u8 tmp[16];
    if (A == 4 || A == 6) { /* vaddhn・vraddhn・vsubhn・vrsubhn: 結果は D */
        if ((n | m) & 1) return 0;
        for (unsigned i = 0; i < cnt; i++) {
            u64 a = gel(c, n, i, wsz), b = gel(c, m, i, wsz);
            u64 s = A == 4 ? a + b : a - b;
            if (U) s += 1ull << (esz * 8 - 1);
            u64 v = (s >> (esz * 8)) & mask(esz);
            memcpy(tmp + i * esz, &v, esz);
        }
        store_tmp(c, d, tmp, 8);
        return 1;
    }
    if (d & 1) return 0;
    for (unsigned i = 0; i < cnt; i++) {
        int wide_n = A == 1 || A == 3;
        u64 an = wide_n ? gel(c, n, i, wsz) : gel(c, n, i, esz);
        u64 bm = gel(c, m, i, esz);
        s64 a = wide_n ? (U ? (s64) an : sx(an, wsz)) : (U ? (s64) an : sx(an, esz));
        s64 b = U ? (s64) bm : sx(bm, esz);
        u64 dd = gel(c, d, i, wsz), v;
        switch (A) {
            case 0: case 1: v = (u64) (a + b); break;
            case 2: case 3: v = (u64) (a - b); break;
            case 5: v = dd + (u64) (a > b ? a - b : b - a); break;
            case 7: v = (u64) (a > b ? a - b : b - a); break;
            case 8: v = dd + (u64) (a * b); break;
            case 10: v = dd - (u64) (a * b); break;
            case 12: v = (u64) (a * b); break;
            case 9: case 11: case 13: { /* vqdmlal・vqdmlsl・vqdmull */
                if (U || esz == 1) return 0;
                u64 p = satq(c, a * b * 2, wsz, 0);
                if (A == 13) v = p;
                else if (A == 9) v = wsz == 8 ? sat64_add(c, dd, p, 0, 0) : satq(c, sx(dd, wsz) + sx(p, wsz), wsz, 0);
                else v = wsz == 8 ? sat64_add(c, dd, p, 0, 1) : satq(c, sx(dd, wsz) - sx(p, wsz), wsz, 0);
                break;
            }
            case 14: { /* vmull.p8 */
                if (esz != 1 || U) return 0;
                u64 r = 0;
                for (int k = 0; k < 8; k++) if ((bm >> k) & 1) r ^= an << k;
                v = r & 0xffff;
                break;
            }
            default: return 0;
        }
        v &= mask(wsz);
        memcpy(tmp + i * wsz, &v, wsz);
    }
    store_tmp(c, d, tmp, 16);
    return 1;
}

/* ------------------------------------------------------------------ 2 つのレジスタとスカラー */

static int two_scalar(cpu_t *c, u32 w) {
    unsigned Q = BIT(w, 24), A = BITS(w, 11, 8), C = BITS(w, 21, 20);
    unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12), n = BIT(w, 7) << 4 | BITS(w, 19, 16);
    unsigned esz = 1u << C, mreg, idx;
    u8 tmp[16];
    if (C == 1) { mreg = BITS(w, 2, 0); idx = BIT(w, 5) << 1 | BIT(w, 3); }
    else if (C == 2) { mreg = BITS(w, 3, 0); idx = BIT(w, 5); }
    else return 0;
    u64 sc = gel(c, mreg, idx, esz);
    int longop = A == 2 || A == 3 || A == 6 || A == 7 || A == 10 || A == 11;
    int flt = !longop && (A & 1) && A != 11 && A != 13 && A != 15 ? 1 : 0;
    if (A == 12 || A == 13) { /* vqdmulh・vqrdmulh (scalar) */
        unsigned bytes = Q ? 16 : 8;
        for (unsigned i = 0; i < bytes / esz; i++) {
            __int128 p = (__int128) sx(gel(c, n, i, esz), esz) * sx(sc, esz) * 2;
            if (A == 13) p += (__int128) 1 << (esz * 8 - 1);
            u64 v = satq(c, (s64) (p >> (esz * 8)), esz, 0);
            memcpy(tmp + i * esz, &v, esz);
        }
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    if (longop) {
        unsigned U = Q; /* この形では bit24 が U */
        unsigned wsz = esz * 2;
        if (d & 1) return 0;
        for (unsigned i = 0; i < 8 / esz; i++) {
            s64 a = U ? (s64) gel(c, n, i, esz) : sx(gel(c, n, i, esz), esz);
            s64 b = U ? (s64) sc : sx(sc, esz);
            u64 dd = gel(c, d, i, wsz), v;
            switch (A) {
                case 2: v = dd + (u64) (a * b); break;
                case 6: v = dd - (u64) (a * b); break;
                case 10: v = (u64) (a * b); break;
                case 3: case 7: case 11: {
                    if (U) return 0;
                    u64 p = satq(c, a * b * 2, wsz, 0);
                    if (A == 11) v = p;
                    else if (A == 3) v = wsz == 8 ? sat64_add(c, dd, p, 0, 0) : satq(c, sx(dd, wsz) + sx(p, wsz), wsz, 0);
                    else v = wsz == 8 ? sat64_add(c, dd, p, 0, 1) : satq(c, sx(dd, wsz) - sx(p, wsz), wsz, 0);
                    break;
                }
                default: return 0;
            }
            v &= mask(wsz);
            memcpy(tmp + i * wsz, &v, wsz);
        }
        store_tmp(c, d, tmp, 16);
        return 1;
    }
    /* vmla・vmls・vmul (scalar) */
    unsigned bytes = Q ? 16 : 8;
    flt = A & 1;
    if (Q && ((d | n) & 1)) return 0;
    for (unsigned i = 0; i < bytes / esz; i++) {
        u64 a = gel(c, n, i, esz), dd = gel(c, d, i, esz), v;
        if (flt) {
            if (esz != 4) return 0;
            float x = f32(a), y = f32(sc), acc = f32(dd), r;
            if (A == 1) r = acc + x * y;
            else if (A == 5) r = acc - x * y;
            else if (A == 9) r = x * y;
            else return 0;
            v = b32(r);
        } else {
            if (A == 0) v = dd + a * sc;
            else if (A == 4) v = dd - a * sc;
            else if (A == 8) v = a * sc;
            else return 0;
        }
        v &= mask(esz);
        memcpy(tmp + i * esz, &v, esz);
    }
    store_tmp(c, d, tmp, bytes);
    return 1;
}

/* ------------------------------------------------------------------ 2 つのレジスタ (いろいろ) */

static int two_misc(cpu_t *c, u32 w) {
    unsigned A = BITS(w, 17, 16), B = BITS(w, 10, 6), C = BITS(w, 19, 18), Q = BIT(w, 6);
    unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12), m = BIT(w, 5) << 4 | BITS(w, 3, 0);
    unsigned esz = 1u << C, bytes = Q ? 16 : 8, cnt = bytes / esz;
    u8 tmp[32];
    unsigned b4 = B >> 1; /* B の上 4bit */
    if (A == 0) {
        if (Q && ((d | m) & 1)) return 0;
        if (b4 <= 2) { /* vrev64・vrev32・vrev16 */
            unsigned grp = b4 == 0 ? 8 : b4 == 1 ? 4 : 2;
            if (esz >= grp) return 0;
            for (unsigned i = 0; i < cnt; i++) {
                unsigned per = grp / esz, g = i / per, k = i % per;
                u64 v = gel(c, m, g * per + (per - 1 - k), esz);
                memcpy(tmp + i * esz, &v, esz);
            }
            store_tmp(c, d, tmp, bytes);
            return 1;
        }
        if (b4 == 4 || b4 == 5 || b4 == 12 || b4 == 13) { /* vpaddl・vpadal */
            int U = b4 & 1, acc = b4 >= 12;
            if (esz == 8) return 0;
            for (unsigned i = 0; i < cnt / 2; i++) {
                u64 x = gel(c, m, 2 * i, esz), y = gel(c, m, 2 * i + 1, esz);
                s64 s = U ? (s64) (x + y) : sx(x, esz) + sx(y, esz);
                u64 v = (u64) s + (acc ? gel(c, d, i, esz * 2) : 0);
                v &= mask(esz * 2);
                memcpy(tmp + i * esz * 2, &v, esz * 2);
            }
            store_tmp(c, d, tmp, bytes);
            return 1;
        }
        if (b4 == 8 || b4 == 9 || b4 == 10 || b4 == 11 || b4 == 14 || b4 == 15) {
            for (unsigned i = 0; i < cnt; i++) {
                u64 a = gel(c, m, i, esz), v;
                switch (b4) {
                    case 8: { /* vcls */
                        s64 s = sx(a, esz);
                        u64 t = (u64) (s < 0 ? ~s : s) & mask(esz);
                        v = clz_n(t, esz * 8) - 1;
                        break;
                    }
                    case 9: v = clz_n(a, esz * 8); break;
                    case 10: if (esz != 1) return 0; v = (u64) __builtin_popcountll(a); break;
                    case 11: v = ~a; break;
                    case 14: v = satq(c, sx(a, esz) < 0 ? -sx(a, esz) : sx(a, esz), esz, 0); break; /* vqabs */
                    default: v = satq(c, -sx(a, esz), esz, 0); break; /* vqneg */
                }
                v &= mask(esz);
                memcpy(tmp + i * esz, &v, esz);
            }
            store_tmp(c, d, tmp, bytes);
            return 1;
        }
        return 0;
    }
    if (A == 1) { /* 0 との比べっこ・vabs・vneg */
        int F = BIT(w, 10);
        unsigned op = BITS(w, 9, 7);
        if (Q && ((d | m) & 1)) return 0;
        for (unsigned i = 0; i < cnt; i++) {
            u64 a = gel(c, m, i, esz), v;
            if (F) {
                if (esz != 4) return 0;
                float f = f32(a);
                switch (op) {
                    case 0: v = f > 0 ? 0xffffffffu : 0; break;
                    case 1: v = f >= 0 ? 0xffffffffu : 0; break;
                    case 2: v = f == 0 ? 0xffffffffu : 0; break;
                    case 3: v = f <= 0 ? 0xffffffffu : 0; break;
                    case 4: v = f < 0 ? 0xffffffffu : 0; break;
                    case 6: v = a & 0x7fffffffu; break;
                    case 7: v = a ^ 0x80000000u; break;
                    default: return 0;
                }
            } else {
                s64 s = sx(a, esz);
                switch (op) {
                    case 0: v = s > 0; break;
                    case 1: v = s >= 0; break;
                    case 2: v = s == 0; break;
                    case 3: v = s <= 0; break;
                    case 4: v = s < 0; break;
                    case 6: v = (u64) (s < 0 ? -s : s); goto nomask;
                    case 7: v = (u64) -s; goto nomask;
                    default: return 0;
                }
                v = v ? mask(esz) : 0;
            nomask:;
            }
            v &= mask(esz);
            memcpy(tmp + i * esz, &v, esz);
        }
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    if (A == 2) {
        if (b4 == 0) { /* vswp */
            if (Q && ((d | m) & 1)) return 0;
            u8 t2[16];
            memcpy(t2, RB(c, d), bytes);
            memcpy(RB(c, d), RB(c, m), bytes);
            memcpy(RB(c, m), t2, bytes);
            return 1;
        }
        if (b4 == 1 || b4 == 2 || b4 == 3) { /* vtrn・vuzp・vzip */
            if (Q && ((d | m) & 1)) return 0;
            u8 dv[16], mv[16], od[16], om[16];
            memcpy(dv, RB(c, d), bytes);
            memcpy(mv, RB(c, m), bytes);
            if (b4 == 1) {
                memcpy(od, dv, bytes);
                memcpy(om, mv, bytes);
                for (unsigned i = 0; i + 1 < cnt; i += 2) {
                    memcpy(od + (i + 1) * esz, mv + i * esz, esz);
                    memcpy(om + i * esz, dv + (i + 1) * esz, esz);
                }
            } else {
                u8 all[32];
                memcpy(all, dv, bytes);
                memcpy(all + bytes, mv, bytes);
                if (b4 == 2) { /* uzp: 偶数番目を d、奇数番目を m */
                    for (unsigned i = 0; i < cnt; i++) {
                        memcpy(od + i * esz, all + (2 * i) * esz, esz);
                        memcpy(om + i * esz, all + (2 * i + 1) * esz, esz);
                    }
                } else { /* zip */
                    u8 z[32];
                    for (unsigned i = 0; i < cnt; i++) {
                        memcpy(z + (2 * i) * esz, dv + i * esz, esz);
                        memcpy(z + (2 * i + 1) * esz, mv + i * esz, esz);
                    }
                    memcpy(od, z, bytes);
                    memcpy(om, z + bytes, bytes);
                }
            }
            memcpy(RB(c, d), od, bytes);
            memcpy(RB(c, m), om, bytes);
            return 1;
        }
        if (B == 8 || B == 9 || B == 10 || B == 11) { /* vmovn・vqmovun・vqmovn */
            if ((m & 1) || esz == 8) return 0;
            unsigned op = BITS(w, 7, 6);
            for (unsigned i = 0; i < 8 / esz; i++) {
                u64 a = gel(c, m, i, esz * 2), v;
                if (op == 0) v = a & mask(esz);
                else if (op == 1) v = satq(c, sx(a, esz * 2), esz, 1);
                else if (op == 2) v = satq(c, sx(a, esz * 2), esz, 0);
                else v = a > mask(esz) ? (c->fpscr |= 1u << 27, mask(esz)) : a;
                memcpy(tmp + i * esz, &v, esz);
            }
            store_tmp(c, d, tmp, 8);
            return 1;
        }
        if (B == 12) { /* vshll (最大) */
            if ((d & 1) || esz == 8) return 0;
            for (unsigned i = 0; i < 8 / esz; i++) {
                u64 v = (gel(c, m, i, esz) << (esz * 8)) & mask(esz * 2);
                memcpy(tmp + i * esz * 2, &v, esz * 2);
            }
            store_tmp(c, d, tmp, 16);
            return 1;
        }
        if (B == 24 || B == 28) { /* vcvt f16 ↔ f32 */
            return 0;
        }
        return 0;
    }
    if (A == 3) {
        if (Q && ((d | m) & 1)) return 0;
        if (esz != 4) return 0;
        for (unsigned i = 0; i < cnt; i++) {
            u64 a = gel(c, m, i, 4), v;
            float f = f32(a);
            if ((B & 0x1a) == 0x08) { /* vrecpe・vrsqrte (bit3: F) */
                int F = BIT(w, 8), rs = BIT(w, 7);
                if (F) v = b32(rs ? rsqrt_est(f) : recip_est(f));
                else {
                    if (rs) v = a < 0x40000000u ? 0xffffffffu : (u64) (u32) (4294967296.0 / sqrt((double) a * 4294967296.0) * 2147483648.0);
                    else v = a < 0x80000000u ? 0xffffffffu : (u64) (u32) (4294967296.0 * 2147483648.0 / (double) a / 2);
                }
            } else if ((B & 0x18) == 0x18) { /* vcvt */
                unsigned op = BITS(w, 8, 7);
                if (op == 0) v = b32((float) (s32) a);
                else if (op == 1) v = b32((float) (u32) a);
                else if (op == 2) v = isnan(f) ? 0 : f >= 2147483647.0f ? 0x7fffffffu : f <= -2147483648.0f ? 0x80000000u : (u64) (u32) (s32) f;
                else v = isnan(f) || f <= 0 ? 0 : f >= 4294967295.0f ? 0xffffffffu : (u64) (u32) f;
            } else {
                return 0;
            }
            memcpy(tmp + 4 * i, &v, 4);
        }
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ データ処理 */

static int dataproc(cpu_t *c, u32 w) {
    unsigned U = BIT(w, 24);
    if (!BIT(w, 23)) return three_same(c, w);
    if (BIT(w, 4)) {
        if (BITS(w, 21, 19) == 0 && !BIT(w, 7)) return one_reg_imm(c, w);
        return two_shift(c, w);
    }
    if (BITS(w, 21, 20) != 3) {
        if (!BIT(w, 6)) return three_diff(c, w);
        return two_scalar(c, w);
    }
    if (!U) { /* vext */
        unsigned Q = BIT(w, 6), imm4 = BITS(w, 11, 8);
        unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12), n = BIT(w, 7) << 4 | BITS(w, 19, 16), m = BIT(w, 5) << 4 | BITS(w, 3, 0);
        unsigned bytes = Q ? 16 : 8;
        u8 all[32], tmp[16];
        if (Q && ((d | n | m) & 1)) return 0;
        if (!Q && imm4 > 7) return 0;
        memcpy(all, RB(c, n), bytes);
        memcpy(all + bytes, RB(c, m), bytes);
        memcpy(tmp, all + imm4, bytes);
        store_tmp(c, d, tmp, bytes);
        return 1;
    }
    unsigned B = BITS(w, 11, 8);
    if ((B & 8) == 0) return two_misc(c, w);
    if ((B & 0xc) == 8) { /* vtbl・vtbx */
        unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12), n = BIT(w, 7) << 4 | BITS(w, 19, 16), m = BIT(w, 5) << 4 | BITS(w, 3, 0);
        unsigned len = BITS(w, 9, 8) + 1, x = BIT(w, 6);
        u8 tab[32], idx[8], res[8];
        for (unsigned i = 0; i < len; i++) memcpy(tab + 8 * i, RB(c, n + i), 8);
        memcpy(idx, RB(c, m), 8);
        memcpy(res, RB(c, d), 8);
        for (int i = 0; i < 8; i++) {
            if (idx[i] < len * 8) res[i] = tab[idx[i]];
            else if (!x) res[i] = 0;
        }
        memcpy(RB(c, d), res, 8);
        return 1;
    }
    if (B == 12 && !BIT(w, 4)) { /* vdup scalar */
        unsigned imm4 = BITS(w, 19, 16), Q = BIT(w, 6);
        unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12), m = BIT(w, 5) << 4 | BITS(w, 3, 0);
        unsigned esz, idx;
        if (imm4 & 1) { esz = 1; idx = imm4 >> 1; }
        else if (imm4 & 2) { esz = 2; idx = imm4 >> 2; }
        else if (imm4 & 4) { esz = 4; idx = imm4 >> 3; }
        else return 0;
        if (Q && (d & 1)) return 0;
        u64 v = gel(c, m, idx, esz);
        unsigned bytes = Q ? 16 : 8;
        for (unsigned i = 0; i < bytes / esz; i++) sel_(c, d, i, esz, v);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ 読み書き */

static int ldst(cpu_t *c, u32 w) {
    unsigned A = BIT(w, 23), L = BIT(w, 21), rn = BITS(w, 19, 16), rm = BITS(w, 3, 0);
    unsigned d = BIT(w, 22) << 4 | BITS(w, 15, 12);
    u32 addr = c->r[rn], total = 0;
    if (!A) {
        unsigned type = BITS(w, 11, 8), size = BITS(w, 7, 6), esz = 1u << size;
        unsigned regs, inc, nel; /* nel: 構造の要素の数 (1〜4) */
        switch (type) {
            case 7: regs = 1; inc = 1; nel = 1; break;
            case 10: regs = 2; inc = 1; nel = 1; break;
            case 6: regs = 3; inc = 1; nel = 1; break;
            case 2: regs = 4; inc = 1; nel = 1; break;
            case 8: regs = 2; inc = 1; nel = 2; break;
            case 9: regs = 2; inc = 2; nel = 2; break;
            case 3: regs = 4; inc = 2; nel = 2; break; /* vld2 4 つ: d, d+1, d+2, d+3 (2 組) */
            case 4: regs = 3; inc = 1; nel = 3; break;
            case 5: regs = 3; inc = 2; nel = 3; break;
            case 0: regs = 4; inc = 1; nel = 4; break;
            case 1: regs = 4; inc = 2; nel = 4; break;
            default: return 0;
        }
        if (nel == 1) {
            for (unsigned r = 0; r < regs; r++) {
                if (L) memcpy(RB(c, d + r), GMEM(addr + 8 * r), 8);
                else memcpy(GMEM(addr + 8 * r), RB(c, d + r), 8);
            }
            total = 8 * regs;
        } else if (type == 3) { /* vld2/vst2 で 4 つ: (d, d+2) と (d+1, d+3) の組 … 実際は d,d+1 が 1 つ目、d+2,d+3 が 2 つ目 */
            unsigned per = 8 / esz;
            u32 a = addr;
            for (unsigned blk = 0; blk < 2; blk++) {
                for (unsigned i = 0; i < per; i++) {
                    for (unsigned k = 0; k < 2; k++) {
                        unsigned reg = d + blk + k * 2;
                        if (L) { u64 v = 0; memcpy(&v, GMEM(a), esz); sel_(c, reg, i, esz, v); }
                        else { u64 v = gel(c, reg, i, esz); memcpy(GMEM(a), &v, esz); }
                        a += esz;
                    }
                }
            }
            total = 32;
        } else {
            unsigned per = 8 / esz;
            u32 a = addr;
            for (unsigned i = 0; i < per; i++) {
                for (unsigned k = 0; k < nel; k++) {
                    unsigned reg = d + k * inc;
                    if (L) { u64 v = 0; memcpy(&v, GMEM(a), esz); sel_(c, reg, i, esz, v); }
                    else { u64 v = gel(c, reg, i, esz); memcpy(GMEM(a), &v, esz); }
                    a += esz;
                }
            }
            total = 8 * nel;
        }
    } else {
        unsigned size = BITS(w, 11, 10), nel = BITS(w, 9, 8) + 1;
        if (size == 3) { /* 全部の要素へ (vld1・2・3・4 の dup) */
            if (!L) return 0;
            unsigned sz = BITS(w, 7, 6), esz = 1u << sz, T = BIT(w, 5), inc = 1;
            if (sz == 3) { if (nel != 4) return 0; esz = 4; }
            unsigned regs = nel;
            if (nel == 1) { regs = T ? 2 : 1; inc = 1; }
            else inc = T ? 2 : 1;
            u32 a = addr;
            for (unsigned k = 0; k < nel; k++) {
                u64 v = 0;
                memcpy(&v, GMEM(a), esz);
                a += esz;
                if (nel == 1) {
                    for (unsigned r = 0; r < regs; r++) for (unsigned i = 0; i < 8 / esz; i++) sel_(c, d + r, i, esz, v);
                } else {
                    for (unsigned i = 0; i < 8 / esz; i++) sel_(c, d + k * inc, i, esz, v);
                }
            }
            total = esz * nel;
        } else {
            unsigned esz = 1u << size, idx, inc = 1;
            unsigned ia = BITS(w, 7, 4);
            if (size == 0) idx = ia >> 1;
            else if (size == 1) { idx = ia >> 2; inc = (ia & 2) ? 2 : 1; }
            else { idx = ia >> 3; inc = (ia & 4) ? 2 : 1; }
            u32 a = addr;
            for (unsigned k = 0; k < nel; k++) {
                unsigned reg = d + k * inc;
                if (L) { u64 v = 0; memcpy(&v, GMEM(a), esz); sel_(c, reg, idx, esz, v); }
                else { u64 v = gel(c, reg, idx, esz); memcpy(GMEM(a), &v, esz); }
                a += esz;
            }
            total = esz * nel;
        }
    }
    if (rm == 15) return 1;
    if (rm == 13) c->r[rn] = addr + total;
    else c->r[rn] = addr + c->r[rm];
    return 1;
}

/* VFP の場所にある NEON 寄りの命令 (vmov scalar・vdup core) */
static int core_xfer(cpu_t *c, u32 w) {
    unsigned opc1 = BITS(w, 23, 21), L = BIT(w, 20), rt = BITS(w, 15, 12);
    unsigned dn = BIT(w, 7) << 4 | BITS(w, 19, 16), opc2 = BITS(w, 6, 5);
    if (BITS(w, 11, 8) != 11) return 0;
    if (!L && (opc1 & 4) && !BIT(w, 6)) { /* vdup core: B:E = bit22, bit5 */
        unsigned b = BIT(w, 22), e = BIT(w, 5), Q = BIT(w, 21);
        unsigned esz = b ? 1 : e ? 2 : 4;
        if (b && e) return 0;
        if (Q && (dn & 1)) return 0;
        u64 v = c->r[rt] & mask(esz);
        for (unsigned i = 0; i < (Q ? 16 : 8) / esz; i++) sel_(c, dn, i, esz, v);
        return 1;
    }
    unsigned u = BIT(w, 23), x = BIT(w, 22) << 4 | BIT(w, 21) << 3 | opc2 << 1; /* opc1(1:0):opc2 */
    unsigned code = (BITS(w, 22, 21) << 2) | opc2;
    unsigned esz, idx;
    if (code & 8) { esz = 1; idx = code & 7; }
    else if (code & 1) { esz = 2; idx = (code >> 1) & 3; }
    else if ((code & 3) == 0) { esz = 4; idx = (code >> 2) & 1; }
    else return 0;
    (void) x;
    if (L) {
        u64 v = gel(c, dn, idx, esz);
        c->r[rt] = (u32) (u ? v : (u64) sx(v, esz));
    } else {
        sel_(c, dn, idx, esz, c->r[rt]);
    }
    return 1;
}

int neon_exec(cpu_t *c, u32 w) {
    if ((w & 0xfe000000u) == 0xf2000000u) return dataproc(c, w);
    if ((w & 0xff100000u) == 0xf4000000u) return ldst(c, w);
    if ((w & 0x0f000010u) == 0x0e000010u) return core_xfer(c, w);
    return 0;
}
