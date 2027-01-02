/*
 * br32: 32bit の ARM の仮想 CPU (1 命令ずつ動かす)。前もって翻訳できなかったところ (NEON の一部・
 * 番地が分からなかった飛び先など) を動かす。翻訳したコードと結果が同じになるように作ってある。
 */
/* 掛け算と足し算を 1 つ (fma) にまとめない (ARM の vmla は別々に丸める) */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#else
#pragma GCC optimize("fp-contract=off")
#endif
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <fenv.h>
#include "cpu.h"

const hooks_t *g_hooks;

#define NF (1u << 31)
#define ZF (1u << 30)
#define CF (1u << 29)
#define VF (1u << 28)

static inline u32 ror32(u32 v, unsigned n) {
    n &= 31;
    return n ? (v >> n) | (v << (32 - n)) : v;
}

int cond_pass(u32 f, u32 cond) {
    int n = !!(f & NF), z = !!(f & ZF), cy = !!(f & CF), v = !!(f & VF), r;
    switch (cond >> 1) {
        case 0: r = z; break;
        case 1: r = cy; break;
        case 2: r = n; break;
        case 3: r = v; break;
        case 4: r = cy && !z; break;
        case 5: r = n == v; break;
        case 6: r = !z && n == v; break;
        default: return 1;
    }
    return (cond & 1) ? !r : r;
}

static inline u32 rd_reg(cpu_t *c, const insn_t *in, int r) {
    if (r == 15) return in->addr + (in->thumb ? 4 : 8);
    return c->r[r];
}

/* シフト。carry には今の C を入れておくと、出た C が入る */
static u32 shift_c(u32 v, int type, u32 amt, int *carry) {
    switch (type) {
        case SH_LSL:
            if (amt == 0) return v;
            if (amt < 32) { *carry = (v >> (32 - amt)) & 1; return v << amt; }
            *carry = amt == 32 ? (int) (v & 1) : 0;
            return 0;
        case SH_LSR:
            if (amt == 0) return v;
            if (amt < 32) { *carry = (v >> (amt - 1)) & 1; return v >> amt; }
            *carry = amt == 32 ? (int) (v >> 31) : 0;
            return 0;
        case SH_ASR:
            if (amt == 0) return v;
            if (amt < 32) { *carry = ((s32) v >> (amt - 1)) & 1; return (u32) ((s32) v >> amt); }
            *carry = (int) (v >> 31);
            return (u32) ((s32) v >> 31);
        case SH_ROR:
            if (amt == 0) return v;
            amt &= 31;
            if (amt == 0) { *carry = (int) (v >> 31); return v; }
            v = ror32(v, amt);
            *carry = (int) (v >> 31);
            return v;
        default: { /* RRX */
            int cin = *carry;
            *carry = (int) (v & 1);
            return (v >> 1) | ((u32) cin << 31);
        }
    }
}

static u32 operand2(cpu_t *c, const insn_t *in, int *carry) {
    const op2_t *o = &in->o;
    if (o->kind == O_IMM) {
        if (o->carry >= 0) *carry = o->carry;
        return o->imm;
    }
    u32 v = rd_reg(c, in, o->rm);
    if (o->kind == O_REG) return shift_c(v, o->shtype, o->shamt, carry);
    u32 amt = c->r[o->rs] & 0xff;
    return shift_c(v, o->shtype, amt, carry);
}

static void set_nz(cpu_t *c, u32 r) {
    c->nzcv = (c->nzcv & (CF | VF)) | (r & NF) | (r == 0 ? ZF : 0);
}

static void set_nzc(cpu_t *c, u32 r, int carry) {
    c->nzcv = (c->nzcv & VF) | (r & NF) | (r == 0 ? ZF : 0) | (carry ? CF : 0);
}

static u32 add_with_carry(cpu_t *c, u32 a, u32 b, int cin, int setf) {
    u64 us = (u64) a + b + (u32) cin;
    s64 ss = (s64) (s32) a + (s32) b + cin;
    u32 r = (u32) us;
    if (setf) {
        c->nzcv = (r & NF) | (r == 0 ? ZF : 0) | ((us >> 32) ? CF : 0) | ((s64) (s32) r != ss ? VF : 0);
    }
    return r;
}

/* pc を書く。interwork が真なら bit0 で Thumb と ARM を切り替える */
static void write_pc(cpu_t *c, u32 v, int interwork) {
    if (interwork) {
        if (v & 1) { c->thumb = 1; c->r[15] = v & ~1u; }
        else { c->thumb = 0; c->r[15] = v & ~3u; }
    } else {
        c->r[15] = c->thumb ? v & ~1u : v & ~3u;
    }
}

static u32 addr_of(cpu_t *c, const insn_t *in, u32 *wb) {
    const addr_t *a = &in->a;
    u32 base = a->rn == 15 ? ((in->addr + (in->thumb ? 4 : 8)) & ~3u) : c->r[a->rn];
    u32 off;
    if (a->reg) {
        int cy = !!(c->nzcv & CF);
        off = shift_c(c->r[a->rm], a->shtype, a->shamt, &cy);
    } else {
        off = a->imm;
    }
    u32 sum = a->up ? base + off : base - off;
    *wb = sum;
    return a->pre ? sum : base;
}

static u32 load(u32 addr, int size, int sign) {
    switch (size) {
        case 1: return sign ? (u32) (s32) *(int8_t *) GMEM(addr) : *(u8 *) GMEM(addr);
        case 2: {
            u16 v;
            memcpy(&v, GMEM(addr), 2);
            return sign ? (u32) (s32) (int16_t) v : v;
        }
        default: {
            u32 v;
            memcpy(&v, GMEM(addr), 4);
            return v;
        }
    }
}

static void store(u32 addr, int size, u32 v) {
    switch (size) {
        case 1: *(u8 *) GMEM(addr) = (u8) v; break;
        case 2: { u16 h = (u16) v; memcpy(GMEM(addr), &h, 2); break; }
        default: memcpy(GMEM(addr), &v, 4); break;
    }
}

/* ------------------------------------------------------------------ VFP */

static float sreg(cpu_t *c, int n) {
    float f;
    memcpy(&f, (u32 *) &c->d[n >> 1] + (n & 1), 4);
    return f;
}

static void set_sreg(cpu_t *c, int n, float f) {
    memcpy((u32 *) &c->d[n >> 1] + (n & 1), &f, 4);
}

static u32 sbits(cpu_t *c, int n) {
    return ((u32 *) &c->d[n >> 1])[n & 1];
}

static void set_sbits(cpu_t *c, int n, u32 v) {
    ((u32 *) &c->d[n >> 1])[n & 1] = v;
}

static double dreg(cpu_t *c, int n) {
    double d;
    memcpy(&d, &c->d[n], 8);
    return d;
}

static void set_dreg(cpu_t *c, int n, double d) {
    memcpy(&c->d[n], &d, 8);
}

static u32 fcmp_flags(double a, double b) {
    if (isnan(a) || isnan(b)) return CF | VF;
    if (a == b) return ZF | CF;
    if (a < b) return NF;
    return CF;
}

static int round_mode(cpu_t *c) {
    switch ((c->fpscr >> 22) & 3) {
        case 1: return FE_UPWARD;
        case 2: return FE_DOWNWARD;
        case 3: return FE_TOWARDZERO;
        default: return FE_TONEAREST;
    }
}

static s64 to_int(double v, int sign, int tz, cpu_t *c) {
    if (isnan(v)) return 0;
    if (!tz) {
        int old = fegetround();
        fesetround(round_mode(c));
        v = nearbyint(v);
        fesetround(old);
    } else {
        v = trunc(v);
    }
    if (sign) {
        if (v >= 2147483647.0) return 2147483647;
        if (v <= -2147483648.0) return -2147483647 - 1;
        return (s64) v;
    }
    if (v >= 4294967295.0) return 4294967295LL;
    if (v <= 0) return 0;
    return (s64) v;
}

/* 半精度 ↔ 単精度 */
static float half_to_float(u16 h) {
    u32 s = (u32) (h >> 15) << 31, e = (h >> 10) & 31, m = h & 0x3ff, r;
    if (e == 0) {
        if (m == 0) r = s;
        else {
            e = 127 - 15 + 1;
            while (!(m & 0x400)) { m <<= 1; e--; }
            m &= 0x3ff;
            r = s | e << 23 | m << 13;
        }
    } else if (e == 31) {
        r = s | 0x7f800000u | m << 13;
    } else {
        r = s | (e + 127 - 15) << 23 | m << 13;
    }
    float f;
    memcpy(&f, &r, 4);
    return f;
}

static u16 float_to_half(float f) {
    u32 x;
    memcpy(&x, &f, 4);
    u32 s = (x >> 16) & 0x8000, e = (x >> 23) & 0xff, m = x & 0x7fffff;
    if (e == 0xff) return (u16) (s | 0x7c00 | (m ? 0x200 : 0));
    int ne = (int) e - 127 + 15;
    if (ne >= 31) return (u16) (s | 0x7c00);
    if (ne <= 0) {
        if (ne < -10) return (u16) s;
        m |= 0x800000;
        u32 sh = (u32) (14 - ne);
        u32 hm = m >> sh;
        if ((m >> (sh - 1)) & 1) hm++;
        return (u16) (s | hm);
    }
    u32 hm = m >> 13;
    u32 r = s | (u32) ne << 10 | hm;
    if ((m & 0x1fff) > 0x1000 || ((m & 0x1fff) == 0x1000 && (hm & 1))) r++;
    return (u16) r;
}

static void vfp_exec(cpu_t *c, const insn_t *in) {
    int d = in->dbl;
#define RD(n) (d ? dreg(c, n) : (double) sreg(c, n))
#define WR(n, v) do { if (d) set_dreg(c, n, (v)); else set_sreg(c, n, (float) (v)); } while (0)
    switch (in->vop) {
        case V_MLA: case V_MLS: case V_NMLA: case V_NMLS: case V_MUL: case V_NMUL:
        case V_ADD: case V_SUB: case V_DIV: case V_FMA: case V_FMS: case V_FNMA: case V_FNMS: {
            if (d) {
                double a = dreg(c, in->vn), b = dreg(c, in->vm), acc = dreg(c, in->vd), r;
                switch (in->vop) {
                    case V_MLA: r = acc + a * b; break;
                    case V_MLS: r = acc - a * b; break;
                    case V_NMLA: r = -acc - a * b; break;
                    case V_NMLS: r = -acc + a * b; break;
                    case V_MUL: r = a * b; break;
                    case V_NMUL: r = -(a * b); break;
                    case V_ADD: r = a + b; break;
                    case V_SUB: r = a - b; break;
                    case V_DIV: r = a / b; break;
                    case V_FMA: r = fma(a, b, acc); break;
                    case V_FMS: r = fma(-a, b, acc); break;
                    case V_FNMA: r = fma(-a, b, -acc); break;
                    default: r = fma(a, b, -acc); break;
                }
                set_dreg(c, in->vd, r);
            } else {
                float a = sreg(c, in->vn), b = sreg(c, in->vm), acc = sreg(c, in->vd), r;
                switch (in->vop) {
                    case V_MLA: r = acc + a * b; break;
                    case V_MLS: r = acc - a * b; break;
                    case V_NMLA: r = -acc - a * b; break;
                    case V_NMLS: r = -acc + a * b; break;
                    case V_MUL: r = a * b; break;
                    case V_NMUL: r = -(a * b); break;
                    case V_ADD: r = a + b; break;
                    case V_SUB: r = a - b; break;
                    case V_DIV: r = a / b; break;
                    case V_FMA: r = fmaf(a, b, acc); break;
                    case V_FMS: r = fmaf(-a, b, acc); break;
                    case V_FNMA: r = fmaf(-a, b, -acc); break;
                    default: r = fmaf(a, b, -acc); break;
                }
                set_sreg(c, in->vd, r);
            }
            return;
        }
        case V_MOVI:
            if (d) c->d[in->vd] = (u64) in->imm << 32;
            else set_sbits(c, in->vd, in->imm);
            return;
        case V_MOV:
            if (d) c->d[in->vd] = c->d[in->vm];
            else set_sbits(c, in->vd, sbits(c, in->vm));
            return;
        case V_ABS:
            if (d) c->d[in->vd] = c->d[in->vm] & ~(1ull << 63);
            else set_sbits(c, in->vd, sbits(c, in->vm) & ~(1u << 31));
            return;
        case V_NEG:
            if (d) c->d[in->vd] = c->d[in->vm] ^ (1ull << 63);
            else set_sbits(c, in->vd, sbits(c, in->vm) ^ (1u << 31));
            return;
        case V_SQRT:
            if (d) set_dreg(c, in->vd, sqrt(dreg(c, in->vm)));
            else set_sreg(c, in->vd, sqrtf(sreg(c, in->vm)));
            return;
        case V_CMP: case V_CMPE:
            c->fpflags = fcmp_flags(RD(in->vd), RD(in->vm));
            return;
        case V_CMPZ: case V_CMPEZ:
            c->fpflags = fcmp_flags(RD(in->vd), 0.0);
            return;
        case V_CVT_DS:
            if (d) set_sreg(c, in->vd, (float) dreg(c, in->vm));
            else set_dreg(c, in->vd, (double) sreg(c, in->vm));
            return;
        case V_CVT_FI: {
            u32 v = sbits(c, in->vm);
            double r = in->imm ? (double) (s32) v : (double) v;
            WR(in->vd, r);
            return;
        }
        case V_CVT_IF: {
            double v = RD(in->vm);
            s64 r = to_int(v, in->imm & 1, (in->imm >> 1) & 1, c);
            set_sbits(c, in->vd, (u32) r);
            return;
        }
        case V_CVT_FX: {
            int to_fixed = in->imm2 & 1, sign = (in->imm2 >> 1) & 1, is32 = (in->imm2 >> 2) & 1;
            double scale = ldexp(1.0, (int) in->imm);
            if (to_fixed) {
                double v = RD(in->vd) * scale;
                s64 r;
                v = trunc(v);
                if (is32) {
                    if (sign) r = v >= 2147483647.0 ? 2147483647 : v <= -2147483648.0 ? INT32_MIN : (s64) v;
                    else r = v >= 4294967295.0 ? 4294967295LL : v <= 0 ? 0 : (s64) v;
                } else {
                    if (sign) r = v >= 32767 ? 32767 : v <= -32768 ? -32768 : (s64) v;
                    else r = v >= 65535 ? 65535 : v <= 0 ? 0 : (s64) v;
                    r &= 0xffff;
                    if (sign && (r & 0x8000)) r |= ~0xffffLL;
                }
                if (d) c->d[in->vd] = (u64) (u32) r;
                else set_sbits(c, in->vd, (u32) r);
            } else {
                u32 raw = d ? (u32) c->d[in->vd] : sbits(c, in->vd);
                double v;
                if (is32) v = sign ? (double) (s32) raw : (double) raw;
                else v = sign ? (double) (int16_t) raw : (double) (u16) raw;
                WR(in->vd, v / scale);
            }
            return;
        }
        case V_CVT_HS: {
            int to_half = in->imm & 1, top = (in->imm >> 1) & 1;
            if (to_half) {
                u16 h = float_to_half(sreg(c, in->vm));
                u32 cur = sbits(c, in->vd);
                cur = top ? (cur & 0xffff) | (u32) h << 16 : (cur & 0xffff0000u) | h;
                set_sbits(c, in->vd, cur);
            } else {
                u32 v = sbits(c, in->vm);
                set_sreg(c, in->vd, half_to_float((u16) (top ? v >> 16 : v)));
            }
            return;
        }
        default:
            break;
    }
#undef RD
#undef WR
}

/* ------------------------------------------------------------------ 飽和・並列 */

static s32 sat_s(s64 v, int bits, int *sat) {
    s64 mx = ((s64) 1 << (bits - 1)) - 1, mn = -((s64) 1 << (bits - 1));
    if (v > mx) { *sat = 1; return (s32) mx; }
    if (v < mn) { *sat = 1; return (s32) mn; }
    return (s32) v;
}

static u32 sat_u(s64 v, int bits, int *sat) {
    s64 mx = bits >= 32 ? 0xffffffffLL : ((s64) 1 << bits) - 1;
    if (v > mx) { *sat = 1; return (u32) mx; }
    if (v < 0) { *sat = 1; return 0; }
    return (u32) v;
}

static u32 parallel(cpu_t *c, u32 kind, u32 a, u32 b) {
    u32 pre = kind >> 3, op = kind & 7;
    int sign = pre <= 3, sat = pre == 2 || pre == 6, halve = pre == 3 || pre == 7, plain = pre == 1 || pre == 5;
    u32 r = 0, ge = 0;
    if (op == 4 || op == 7) { /* 8bit */
        for (int i = 0; i < 4; i++) {
            s32 x = sign ? (int8_t) (a >> (8 * i)) : (u8) (a >> (8 * i));
            s32 y = sign ? (int8_t) (b >> (8 * i)) : (u8) (b >> (8 * i));
            s32 v = op == 4 ? x + y : x - y;
            if (plain) {
                if (sign ? v >= 0 : (op == 4 ? v >= 0x100 : v >= 0)) ge |= 1u << i;
            }
            if (sat) { int s = 0; v = sign ? sat_s(v, 8, &s) : (s32) sat_u(v, 8, &s); }
            if (halve) v >>= 1;
            r |= ((u32) v & 0xff) << (8 * i);
        }
    } else { /* 16bit: add16=0 asx=1 sax=2 sub16=3 */
        s32 a0 = sign ? (int16_t) a : (u16) a, a1 = sign ? (int16_t) (a >> 16) : (u16) (a >> 16);
        s32 b0 = sign ? (int16_t) b : (u16) b, b1 = sign ? (int16_t) (b >> 16) : (u16) (b >> 16);
        s32 v0, v1;
        int ok0, ok1;
        switch (op) {
            case 0: v0 = a0 + b0; v1 = a1 + b1; ok0 = sign ? v0 >= 0 : v0 >= 0x10000; ok1 = sign ? v1 >= 0 : v1 >= 0x10000; break;
            case 1: v0 = a0 - b1; v1 = a1 + b0; ok0 = v0 >= 0; ok1 = sign ? v1 >= 0 : v1 >= 0x10000; break;
            case 2: v0 = a0 + b1; v1 = a1 - b0; ok0 = sign ? v0 >= 0 : v0 >= 0x10000; ok1 = v1 >= 0; break;
            default: v0 = a0 - b0; v1 = a1 - b1; ok0 = v0 >= 0; ok1 = v1 >= 0; break;
        }
        if (plain) ge = (ok0 ? 3u : 0) | (ok1 ? 12u : 0);
        if (sat) {
            int s = 0;
            v0 = sign ? sat_s(v0, 16, &s) : (s32) sat_u(v0, 16, &s);
            v1 = sign ? sat_s(v1, 16, &s) : (s32) sat_u(v1, 16, &s);
        }
        if (halve) { v0 >>= 1; v1 >>= 1; }
        r = ((u32) v0 & 0xffff) | ((u32) v1 << 16);
    }
    if (plain) c->ge = ge;
    return r;
}

/* ------------------------------------------------------------------ 1 命令 */

/* 戻り値: 1 なら pc を書いた (分岐した) */
static int exec(cpu_t *c, const insn_t *in, u32 word) {
    u32 *R = c->r;
    int carry = !!(c->nzcv & CF);
    switch (in->op) {
        case OP_AND: case OP_EOR: case OP_SUB: case OP_RSB: case OP_ADD: case OP_ADC: case OP_SBC: case OP_RSC:
        case OP_TST: case OP_TEQ: case OP_CMP: case OP_CMN: case OP_ORR: case OP_MOV: case OP_BIC: case OP_MVN:
        case OP_ORN: {
            u32 b = operand2(c, in, &carry);
            u32 a = 0, r = 0;
            int logical = 0, write = 1;
            if (in->op != OP_MOV && in->op != OP_MVN) {
                a = rd_reg(c, in, in->rn);
                if (in->rn == 15 && in->imm2) a &= ~3u; /* adr */
            }
            int cin = !!(c->nzcv & CF);
            switch (in->op) {
                case OP_AND: r = a & b; logical = 1; break;
                case OP_EOR: r = a ^ b; logical = 1; break;
                case OP_SUB: r = add_with_carry(c, a, ~b, 1, in->s); break;
                case OP_RSB: r = add_with_carry(c, b, ~a, 1, in->s); break;
                case OP_ADD: r = add_with_carry(c, a, b, 0, in->s); break;
                case OP_ADC: r = add_with_carry(c, a, b, cin, in->s); break;
                case OP_SBC: r = add_with_carry(c, a, ~b, cin, in->s); break;
                case OP_RSC: r = add_with_carry(c, b, ~a, cin, in->s); break;
                case OP_TST: r = a & b; logical = 1; write = 0; break;
                case OP_TEQ: r = a ^ b; logical = 1; write = 0; break;
                case OP_CMP: add_with_carry(c, a, ~b, 1, 1); write = 0; break;
                case OP_CMN: add_with_carry(c, a, b, 0, 1); write = 0; break;
                case OP_ORR: r = a | b; logical = 1; break;
                case OP_MOV: r = b; logical = 1; break;
                case OP_BIC: r = a & ~b; logical = 1; break;
                case OP_MVN: r = ~b; logical = 1; break;
                default: r = a | ~b; logical = 1; break;
            }
            if (logical && in->s) set_nzc(c, r, carry);
            if (write) {
                if (in->rd == 15) {
                    write_pc(c, r, !in->thumb);
                    return 1;
                }
                R[in->rd] = r;
            }
            return 0;
        }
        case OP_MUL: case OP_MLA: case OP_MLS: {
            u32 r = R[in->rn] * R[in->rm];
            if (in->op == OP_MLA) r += R[in->ra];
            if (in->op == OP_MLS) r = R[in->ra] - r;
            R[in->rd] = r;
            if (in->s) set_nz(c, r);
            return 0;
        }
        case OP_UMULL: case OP_UMLAL: case OP_SMULL: case OP_SMLAL: case OP_UMAAL: {
            u64 r;
            if (in->op == OP_SMULL || in->op == OP_SMLAL) r = (u64) ((s64) (s32) R[in->rn] * (s32) R[in->rm]);
            else r = (u64) R[in->rn] * R[in->rm];
            if (in->op == OP_UMLAL || in->op == OP_SMLAL) r += ((u64) R[in->rd2] << 32) | R[in->rd];
            if (in->op == OP_UMAAL) r += (u64) R[in->rd2] + R[in->rd];
            R[in->rd] = (u32) r;
            R[in->rd2] = (u32) (r >> 32);
            if (in->s) c->nzcv = (c->nzcv & (CF | VF)) | ((u32) (r >> 32) & NF) | (r == 0 ? ZF : 0);
            return 0;
        }
        case OP_SDIV: {
            s32 a = (s32) R[in->rn], b = (s32) R[in->rm];
            R[in->rd] = b == 0 ? 0 : (a == INT32_MIN && b == -1) ? (u32) INT32_MIN : (u32) (a / b);
            return 0;
        }
        case OP_UDIV:
            R[in->rd] = R[in->rm] == 0 ? 0 : R[in->rn] / R[in->rm];
            return 0;
        case OP_SMULXY: case OP_SMLAXY: {
            s32 a = (int16_t) ((in->imm & 1) ? R[in->rn] >> 16 : R[in->rn]);
            s32 b = (int16_t) ((in->imm & 2) ? R[in->rm] >> 16 : R[in->rm]);
            s64 r = (s64) a * b;
            if (in->op == OP_SMLAXY) {
                r += (s32) R[in->ra];
                if (r != (s32) r) c->q = 1;
            }
            R[in->rd] = (u32) r;
            return 0;
        }
        case OP_SMULWY: case OP_SMLAWY: {
            s32 b = (int16_t) ((in->imm & 1) ? R[in->rm] >> 16 : R[in->rm]);
            s64 r = ((s64) (s32) R[in->rn] * b) >> 16;
            if (in->op == OP_SMLAWY) {
                r += (s32) R[in->ra];
                if (r != (s32) r) c->q = 1;
            }
            R[in->rd] = (u32) r;
            return 0;
        }
        case OP_SMMUL: case OP_SMMLA: case OP_SMMLS: {
            s64 p = (s64) (s32) R[in->rn] * (s32) R[in->rm];
            s64 acc = in->op == OP_SMMUL ? 0 : (s64) ((u64) R[in->ra] << 32);
            s64 r = in->op == OP_SMMLS ? acc - p : acc + p;
            if (in->imm) r += 0x80000000LL;
            R[in->rd] = (u32) ((u64) r >> 32);
            return 0;
        }
        case OP_SMUAD: case OP_SMUSD: case OP_SMLAD: case OP_SMLSD:
        case OP_SMLALD: case OP_SMLSLD: {
            u32 m = R[in->rm];
            if (in->imm) m = ror32(m, 16);
            s64 p1 = (s64) (int16_t) R[in->rn] * (int16_t) m;
            s64 p2 = (s64) (int16_t) (R[in->rn] >> 16) * (int16_t) (m >> 16);
            int sub = in->op == OP_SMUSD || in->op == OP_SMLSD || in->op == OP_SMLSLD;
            s64 r = sub ? p1 - p2 : p1 + p2;
            if (in->op == OP_SMLALD || in->op == OP_SMLSLD) {
                r += (s64) (((u64) R[in->rd2] << 32) | R[in->rd]);
                R[in->rd] = (u32) r;
                R[in->rd2] = (u32) ((u64) r >> 32);
                return 0;
            }
            if (in->op == OP_SMLAD || in->op == OP_SMLSD) r += (s32) R[in->ra];
            if (r != (s32) r) c->q = 1;
            R[in->rd] = (u32) r;
            return 0;
        }
        case OP_SMLALXY: {
            s32 a = (int16_t) ((in->imm & 1) ? R[in->rn] >> 16 : R[in->rn]);
            s32 b = (int16_t) ((in->imm & 2) ? R[in->rm] >> 16 : R[in->rm]);
            s64 r = (s64) (((u64) R[in->rd2] << 32) | R[in->rd]) + (s64) a * b;
            R[in->rd] = (u32) r;
            R[in->rd2] = (u32) ((u64) r >> 32);
            return 0;
        }
        case OP_USAD8: case OP_USADA8: {
            u32 a = R[in->rn], b = R[in->rm], s = 0;
            for (int i = 0; i < 4; i++) {
                int x = (a >> (8 * i)) & 255, y = (b >> (8 * i)) & 255;
                s += (u32) (x > y ? x - y : y - x);
            }
            if (in->op == OP_USADA8) s += R[in->ra];
            R[in->rd] = s;
            return 0;
        }
        case OP_CLZ: {
            u32 v = R[in->rm];
            R[in->rd] = v ? (u32) __builtin_clz(v) : 32;
            return 0;
        }
        case OP_RBIT: {
            u32 v = R[in->rm], r = 0;
            for (int i = 0; i < 32; i++) r |= ((v >> i) & 1) << (31 - i);
            R[in->rd] = r;
            return 0;
        }
        case OP_REV: R[in->rd] = __builtin_bswap32(R[in->rm]); return 0;
        case OP_REV16: {
            u32 v = R[in->rm];
            R[in->rd] = ((v & 0x00ff00ffu) << 8) | ((v >> 8) & 0x00ff00ffu);
            return 0;
        }
        case OP_REVSH: {
            u32 v = R[in->rm];
            R[in->rd] = (u32) (s32) (int16_t) (((v & 0xff) << 8) | ((v >> 8) & 0xff));
            return 0;
        }
        case OP_SXTB: case OP_SXTH: case OP_UXTB: case OP_UXTH: case OP_SXTB16: case OP_UXTB16: {
            u32 v = ror32(R[in->rm], in->imm), r;
            switch (in->op) {
                case OP_SXTB: r = (u32) (s32) (int8_t) v; break;
                case OP_SXTH: r = (u32) (s32) (int16_t) v; break;
                case OP_UXTB: r = v & 0xff; break;
                case OP_UXTH: r = v & 0xffff; break;
                case OP_SXTB16: r = ((u32) (int16_t) (int8_t) v & 0xffff) | ((u32) (int16_t) (int8_t) (v >> 16) << 16); break;
                default: r = v & 0x00ff00ffu; break;
            }
            if (in->rn != 15) {
                u32 a = R[in->rn];
                if (in->op == OP_SXTB16 || in->op == OP_UXTB16) {
                    r = ((a + r) & 0xffff) | (((a >> 16) + (r >> 16)) << 16);
                } else {
                    r += a;
                }
            }
            R[in->rd] = r;
            return 0;
        }
        case OP_UBFX: {
            u32 v = R[in->rn] >> in->imm;
            R[in->rd] = in->imm2 >= 32 ? v : v & ((1u << in->imm2) - 1);
            return 0;
        }
        case OP_SBFX: {
            u32 v = R[in->rn] << (32 - in->imm - in->imm2);
            R[in->rd] = (u32) ((s32) v >> (32 - in->imm2));
            return 0;
        }
        case OP_BFI: case OP_BFC: {
            u32 mask = (in->imm2 >= 32 ? 0xffffffffu : ((1u << in->imm2) - 1)) << in->imm;
            u32 src = in->op == OP_BFC ? 0 : R[in->rn] << in->imm;
            R[in->rd] = (R[in->rd] & ~mask) | (src & mask);
            return 0;
        }
        case OP_MOVW: R[in->rd] = in->imm; return 0;
        case OP_MOVT: R[in->rd] = (R[in->rd] & 0xffff) | (in->imm << 16); return 0;
        case OP_SSAT: case OP_USAT: {
            int s = 0;
            u32 v = operand2(c, in, &carry);
            R[in->rd] = in->op == OP_SSAT ? (u32) sat_s((s32) v, in->imm2, &s) : sat_u((s32) v, in->imm2, &s);
            if (s) c->q = 1;
            return 0;
        }
        case OP_SSAT16: case OP_USAT16: {
            int s = 0;
            u32 v = R[in->rm];
            u32 lo, hi;
            if (in->op == OP_SSAT16) {
                lo = (u32) sat_s((int16_t) v, in->imm2, &s) & 0xffff;
                hi = (u32) sat_s((int16_t) (v >> 16), in->imm2, &s) & 0xffff;
            } else {
                lo = sat_u((int16_t) v, in->imm2, &s) & 0xffff;
                hi = sat_u((int16_t) (v >> 16), in->imm2, &s) & 0xffff;
            }
            R[in->rd] = lo | hi << 16;
            if (s) c->q = 1;
            return 0;
        }
        case OP_QADD: case OP_QSUB: case OP_QDADD: case OP_QDSUB: {
            int s = 0;
            s64 a = (s32) R[in->rm], b = (s32) R[in->rn];
            if (in->op == OP_QDADD || in->op == OP_QDSUB) b = sat_s(b * 2, 32, &s);
            s64 r = (in->op == OP_QADD || in->op == OP_QDADD) ? a + b : a - b;
            R[in->rd] = (u32) sat_s(r, 32, &s);
            if (s) c->q = 1;
            return 0;
        }
        case OP_PARALLEL:
            R[in->rd] = parallel(c, in->imm, R[in->rn], R[in->rm]);
            return 0;
        case OP_SEL: {
            u32 a = R[in->rn], b = R[in->rm], r = 0;
            for (int i = 0; i < 4; i++) r |= (((c->ge >> i) & 1) ? a : b) & (0xffu << (8 * i));
            R[in->rd] = r;
            return 0;
        }
        case OP_PKH: {
            u32 b = operand2(c, in, &carry), a = R[in->rn];
            R[in->rd] = in->imm2 ? (a & 0xffff0000u) | (b & 0xffff) : (a & 0xffff) | (b & 0xffff0000u);
            return 0;
        }
        case OP_LDR: case OP_STR: {
            u32 wb, ad = addr_of(c, in, &wb);
            if (in->op == OP_LDR) {
                u32 v = load(ad, in->size, in->sign);
                if (in->a.wback && in->a.rn != in->rd) R[in->a.rn] = wb;
                if (in->rd == 15) { write_pc(c, v, 1); return 1; }
                R[in->rd] = v;
            } else {
                u32 v = rd_reg(c, in, in->rd);
                store(ad, in->size, v);
                if (in->a.wback) R[in->a.rn] = wb;
            }
            return 0;
        }
        case OP_LDRD: case OP_STRD: {
            u32 wb, ad = addr_of(c, in, &wb);
            if (in->op == OP_LDRD) {
                u32 v1 = load(ad, 4, 0), v2 = load(ad + 4, 4, 0);
                R[in->rd] = v1;
                R[in->rd2] = v2;
            } else {
                store(ad, 4, R[in->rd]);
                store(ad + 4, 4, R[in->rd2]);
            }
            if (in->a.wback) R[in->a.rn] = wb;
            return 0;
        }
        case OP_LDM: case OP_STM: {
            int n = __builtin_popcount(in->list);
            u32 base = R[in->rn], start;
            switch (in->mode) {
                case 0: start = base; break;
                case 1: start = base + 4; break;
                case 2: start = base - 4 * (u32) n + 4; break;
                default: start = base - 4 * (u32) n; break;
            }
            u32 nb = (in->mode & 2) ? base - 4 * (u32) n : base + 4 * (u32) n;
            u32 ad = start, pcv = 0;
            int pc_loaded = 0;
            if (in->op == OP_LDM) {
                for (int i = 0; i < 16; i++) {
                    if (!((in->list >> i) & 1)) continue;
                    u32 v = load(ad, 4, 0);
                    ad += 4;
                    if (i == 15) { pcv = v; pc_loaded = 1; }
                    else R[i] = v;
                }
                if (in->wback && !((in->list >> in->rn) & 1)) R[in->rn] = nb;
                if (pc_loaded) { write_pc(c, pcv, 1); return 1; }
            } else {
                for (int i = 0; i < 16; i++) {
                    if (!((in->list >> i) & 1)) continue;
                    store(ad, 4, i == 15 ? in->addr + (in->thumb ? 4 : 8) : R[i]);
                    ad += 4;
                }
                if (in->wback) R[in->rn] = nb;
            }
            return 0;
        }
        case OP_LDREX: {
            u32 ad = R[in->rn] + in->imm;
            if (in->size == 8) {
                u64 v;
                memcpy(&v, GMEM(ad), 8);
                R[in->rd] = (u32) v;
                R[in->rd2] = (u32) (v >> 32);
                c->excl_val = v;
            } else {
                u32 v = load(ad, in->size, 0);
                R[in->rd] = v;
                c->excl_val = v;
            }
            c->excl_addr = (u64) ad + 1;
            return 0;
        }
        case OP_STREX: {
            u32 ad = R[in->rn] + in->imm;
            int ok = 0;
            if (c->excl_addr == (u64) ad + 1) {
                /* 前に読んだ値のままなら書く (ほかのスレッドが書いていれば失敗) */
                switch (in->size) {
                    case 1: { u8 e = (u8) c->excl_val; ok = __atomic_compare_exchange_n((u8 *) GMEM(ad), &e, (u8) R[in->rd], 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); break; }
                    case 2: { u16 e = (u16) c->excl_val; ok = __atomic_compare_exchange_n((u16 *) GMEM(ad), &e, (u16) R[in->rd], 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); break; }
                    case 4: { u32 e = (u32) c->excl_val; ok = __atomic_compare_exchange_n((u32 *) GMEM(ad), &e, R[in->rd], 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); break; }
                    default: {
                        u64 e = c->excl_val, v = ((u64) R[in->rd2] << 32) | R[in->rd];
                        ok = __atomic_compare_exchange_n((u64 *) GMEM(ad), &e, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
                        break;
                    }
                }
            }
            c->excl_addr = 0;
            R[in->rs] = ok ? 0 : 1;
            return 0;
        }
        case OP_CLREX: c->excl_addr = 0; return 0;
        case OP_BARRIER: __atomic_thread_fence(__ATOMIC_SEQ_CST); return 0;
        case OP_NOP: case OP_PLD: return 0;
        case OP_SWP: {
            u32 ad = R[in->rn];
            u32 v = in->size == 1 ? __atomic_exchange_n((u8 *) GMEM(ad), (u8) R[in->rm], __ATOMIC_SEQ_CST)
                                  : __atomic_exchange_n((u32 *) GMEM(ad), R[in->rm], __ATOMIC_SEQ_CST);
            R[in->rd] = v;
            return 0;
        }
        case OP_B:
            c->r[15] = in->target;
            return 1;
        case OP_BL:
            R[14] = (in->addr + in->len) | (in->thumb ? 1 : 0);
            c->thumb = in->tmode;
            c->r[15] = in->target;
            return 1;
        case OP_BX:
            write_pc(c, rd_reg(c, in, in->rm), 1);
            return 1;
        case OP_BLX_REG: {
            u32 t = R[in->rm];
            R[14] = (in->addr + in->len) | (in->thumb ? 1 : 0);
            write_pc(c, t, 1);
            return 1;
        }
        case OP_CBZ: case OP_CBNZ:
            if ((R[in->rn] == 0) == (in->op == OP_CBZ)) { c->r[15] = in->target; return 1; }
            return 0;
        case OP_TBB: case OP_TBH: {
            u32 base = rd_reg(c, in, in->rn), idx = R[in->rm];
            u32 off = in->op == OP_TBB ? load(base + idx, 1, 0) : load(base + idx * 2, 2, 0);
            c->r[15] = in->addr + 4 + off * 2;
            return 1;
        }
        case OP_IT:
            c->itstate = in->imm;
            return 0;
        case OP_MRS:
            R[in->rd] = (c->nzcv & 0xf0000000u) | (c->q ? 1u << 27 : 0) | (c->ge << 16) | 0x10;
            return 0;
        case OP_MSR: {
            u32 v = in->o.kind == O_IMM ? in->o.imm : R[in->o.rm];
            if (in->imm2 & 8) { c->nzcv = v & 0xf0000000u; c->q = (v >> 27) & 1; }
            if (in->imm2 & 4) c->ge = (v >> 16) & 15;
            return 0;
        }
        case OP_MRC:
            if (in->imm == 0x0d03) { /* p15, 0, c13, c0, 3: TPIDRURO */
                if (in->rd == 15) c->nzcv = c->tls & 0xf0000000u;
                else R[in->rd] = c->tls;
                return 0;
            }
            if (g_hooks && g_hooks->undef && g_hooks->undef(c, in, word)) return 0;
            R[in->rd] = 0;
            return 0;
        case OP_MCR:
            if (g_hooks && g_hooks->undef && g_hooks->undef(c, in, word)) return 0;
            return 0;
        case OP_SVC:
            if (g_hooks && g_hooks->svc) g_hooks->svc(c, in->imm);
            return 0;
        /* VFP */
        case OP_VLDR: case OP_VSTR: {
            u32 base = in->rn == 15 ? ((in->addr + (in->thumb ? 4 : 8)) & ~3u) : R[in->rn];
            u32 ad = base + in->imm;
            if (in->op == OP_VLDR) {
                if (in->dbl) memcpy(&c->d[in->vd], GMEM(ad), 8);
                else set_sbits(c, in->vd, load(ad, 4, 0));
            } else {
                if (in->dbl) memcpy(GMEM(ad), &c->d[in->vd], 8);
                else store(ad, 4, sbits(c, in->vd));
            }
            return 0;
        }
        case OP_VLDM: case OP_VSTM: {
            u32 n = in->imm, sz = in->dbl ? 8 : 4;
            u32 base = R[in->rn];
            u32 ad = in->mode == 3 ? base - n * sz : base;
            for (u32 i = 0; i < n; i++) {
                u32 reg = in->vd + i;
                if (in->op == OP_VLDM) {
                    if (in->dbl) { if (reg < 32) memcpy(&c->d[reg], GMEM(ad), 8); }
                    else if (reg < 32) set_sbits(c, (int) reg, load(ad, 4, 0));
                } else {
                    if (in->dbl) { if (reg < 32) memcpy(GMEM(ad), &c->d[reg], 8); }
                    else if (reg < 32) store(ad, 4, sbits(c, (int) reg));
                }
                ad += sz;
            }
            if (in->wback) R[in->rn] = in->mode == 3 ? base - n * sz : base + n * sz;
            return 0;
        }
        case OP_VMOV_RS: R[in->rd] = sbits(c, in->vn); return 0;
        case OP_VMOV_SR: set_sbits(c, in->vn, R[in->rd]); return 0;
        case OP_VMOV_RRD: R[in->rd] = (u32) c->d[in->vm]; R[in->rd2] = (u32) (c->d[in->vm] >> 32); return 0;
        case OP_VMOV_DRR: c->d[in->vm] = ((u64) R[in->rd2] << 32) | R[in->rd]; return 0;
        case OP_VMOV_RRSS: R[in->rd] = sbits(c, in->vm); R[in->rd2] = sbits(c, (in->vm + 1) & 31); return 0;
        case OP_VMOV_SSRR: set_sbits(c, in->vm, R[in->rd]); set_sbits(c, (in->vm + 1) & 31, R[in->rd2]); return 0;
        case OP_VMOV_SCALAR_TO_R: R[in->rd] = ((u32 *) &c->d[in->vn])[in->imm]; return 0;
        case OP_VMOV_R_TO_SCALAR: ((u32 *) &c->d[in->vn])[in->imm] = R[in->rd]; return 0;
        case OP_VMRS:
            if (in->imm == 1) { R[in->rd] = 0; return 0; }
            if (in->rd == 15) c->nzcv = c->fpflags;
            else R[in->rd] = c->fpflags | (c->fpscr & 0x0fffffffu);
            return 0;
        case OP_VMSR:
            c->fpflags = R[in->rd] & 0xf0000000u;
            c->fpscr = R[in->rd] & 0x0fffffffu;
            return 0;
        case OP_VFP:
            vfp_exec(c, in);
            return 0;
        case OP_NEON:
            if (neon_exec(c, in->imm)) return 0;
            break;
        default:
            break;
    }
    if (g_hooks && g_hooks->undef && g_hooks->undef(c, in, word)) return 0;
    return -1;
}

/* IT の状態を 1 つ進める */
static void it_advance(cpu_t *c) {
    u32 it = c->itstate;
    if ((it & 7) == 0) c->itstate = 0;
    else c->itstate = (it & 0xe0) | ((it << 1) & 0x1f);
}

int interp_step(cpu_t *c) {
    insn_t in;
    u32 pc = c->r[15], word;
    int in_it = c->thumb && (c->itstate & 0xf);
    if (c->thumb) {
        u16 h1, h2 = 0;
        memcpy(&h1, GMEM(pc), 2);
        if (thumb32(h1)) memcpy(&h2, GMEM(pc + 2), 2);
        word = (u32) h1 << 16 | h2;
        in.in_it = (u8) in_it;
        in.cond = (u8) (in_it ? (c->itstate >> 4) & 15 : 14);
        dec_thumb(h1, h2, pc, &in);
    } else {
        memcpy(&word, GMEM(pc), 4);
        dec_arm(word, pc, &in);
    }
    c->steps++;
    int run = in.cond >= 14 || cond_pass(c->nzcv, in.cond);
    if (in_it) it_advance(c);
    if (!run) {
        c->r[15] = pc + in.len;
        return 0;
    }
    int r = exec(c, &in, word);
    if (r < 0) {
        /* 動かせない命令: 実行の仕組みに知らせる (hooks の undef が 0 を返した) */
        c->exit_reason = 2;
        return 2;
    }
    if (r == 0) {
        c->r[15] = pc + in.len;
        return 0;
    }
    if (g_hooks && g_hooks->branch && g_hooks->branch(c, c->r[15] | c->thumb)) return 1;
    return 0;
}

int interp_exec_one(cpu_t *c, int in_it) {
    insn_t in;
    u32 pc = c->r[15], word;
    if (c->thumb) {
        u16 h1, h2 = 0;
        memcpy(&h1, GMEM(pc), 2);
        if (thumb32(h1)) memcpy(&h2, GMEM(pc + 2), 2);
        word = (u32) h1 << 16 | h2;
        in.in_it = (u8) in_it;
        in.cond = 14;
        dec_thumb(h1, h2, pc, &in);
    } else {
        memcpy(&word, GMEM(pc), 4);
        dec_arm(word, pc, &in);
    }
    c->steps++;
#ifdef BR32_PROFILE
    { extern u64 g_fb_ops[]; extern u32 g_fb_words[]; g_fb_ops[in.op]++; if (in.op == OP_NEON) { extern void br32_prof_w(u32); br32_prof_w(c->thumb ? 0xf2000000u | (((word >> 28) & 1) << 24) | (word & 0xffffff) : word); } }
#endif
    int r = exec(c, &in, word);
    if (r < 0) return 2;
    if (r == 0) c->r[15] = pc + in.len;
    return r;
}

void interp_run(cpu_t *c, u64 max) {
    for (u64 i = 0; max == 0 || i < max; i++) {
        if (interp_step(c)) return;
    }
}
