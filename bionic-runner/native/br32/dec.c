/*
 * br32: 32bit の ARM の命令 (A32・Thumb-2・VFP) を読み解く。
 * 参考にしたのは ARMv7-A の命令の形 (エンコーディング) の決まり。
 */
#include <string.h>
#include "arm32.h"

#define BIT(w, n) (((w) >> (n)) & 1u)
#define BITS(w, hi, lo) (((w) >> (lo)) & ((1u << ((hi) - (lo) + 1)) - 1u))

static u32 ror32(u32 v, unsigned n) {
    n &= 31;
    return n ? (v >> n) | (v << (32 - n)) : v;
}

static s32 sext(u32 v, int bits) {
    return (s32) (v << (32 - bits)) >> (32 - bits);
}

static void undef(insn_t *in) {
    in->op = OP_UNDEF;
}

/* 共通: データ処理の番号 (A32 の opcode) → OP_ */
static const u16 DP_OPS[16] = {OP_AND, OP_EOR, OP_SUB, OP_RSB, OP_ADD, OP_ADC, OP_SBC, OP_RSC,
                               OP_TST, OP_TEQ, OP_CMP, OP_CMN, OP_ORR, OP_MOV, OP_BIC, OP_MVN};

/* シフトの即値を正しい形に (LSR/ASR #0 は #32、ROR #0 は RRX) */
static void norm_shift(op2_t *o, u32 type, u32 amt) {
    o->shtype = (u8) type;
    o->shamt = (u8) amt;
    if (type == SH_LSR || type == SH_ASR) {
        if (amt == 0) o->shamt = 32;
    } else if (type == SH_ROR && amt == 0) {
        o->shtype = SH_RRX;
        o->shamt = 1;
    }
}

/* ------------------------------------------------------------------ VFP (A32 の形の 32bit で) */

static u8 vreg(u32 w, int hi, int lo, int bitx, int dbl) {
    u32 v = BITS(w, hi, lo), x = BIT(w, bitx);
    return (u8) (dbl ? (x << 4 | v) : (v << 1 | x));
}

void dec_vfp(u32 w, insn_t *in) {
    u32 cp = BITS(w, 11, 8);
    int dbl = cp == 11;
    in->dbl = (u8) dbl;
    u32 top = BITS(w, 27, 24);
    if ((cp & 0xe) != 0xa) { undef(in); return; }
    if (BITS(w, 27, 25) == 6) {
        /* 読み書き・64bit の受け渡し */
        u32 p = BIT(w, 24), u = BIT(w, 23), wb = BIT(w, 21), l = BIT(w, 20);
        if (BITS(w, 24, 21) == 2) { /* 1100 010x: 2 つの汎用レジスタ */
            in->rd = (u8) BITS(w, 15, 12);
            in->rd2 = (u8) BITS(w, 19, 16);
            if (dbl) {
                in->vm = (u8) (BIT(w, 5) << 4 | BITS(w, 3, 0));
                in->op = l ? OP_VMOV_RRD : OP_VMOV_DRR;
            } else {
                in->vm = (u8) (BITS(w, 3, 0) << 1 | BIT(w, 5));
                in->op = l ? OP_VMOV_RRSS : OP_VMOV_SSRR;
            }
            return;
        }
        in->rn = (u8) BITS(w, 19, 16);
        u32 imm8 = BITS(w, 7, 0);
        in->vd = vreg(w, 15, 12, 22, dbl);
        if (p == 1 && wb == 0) { /* vldr/vstr */
            in->op = l ? OP_VLDR : OP_VSTR;
            in->imm = (u32) (u ? (s32) (imm8 * 4) : -(s32) (imm8 * 4));
            return;
        }
        if (p == u) { undef(in); return; }
        in->op = l ? OP_VLDM : OP_VSTM;
        in->mode = p ? 3 : 0; /* DB か IA */
        in->wback = (u8) wb;
        in->imm = dbl ? imm8 / 2 : imm8;
        if (in->imm == 0) undef(in);
        return;
    }
    if (top != 0xe) { undef(in); return; }
    if (BIT(w, 4)) {
        /* レジスタの受け渡し */
        u32 opc1 = BITS(w, 23, 21), l = BIT(w, 20);
        in->rd = (u8) BITS(w, 15, 12);
        if (!dbl && opc1 == 0) {
            in->vn = (u8) (BITS(w, 19, 16) << 1 | BIT(w, 7));
            in->op = l ? OP_VMOV_RS : OP_VMOV_SR;
            return;
        }
        if (!dbl && opc1 == 7) {
            if (BITS(w, 19, 16) != 1) { /* FPSCR 以外 (FPEXC など) は読めば 0 */
                in->op = l ? OP_VMRS : OP_NOP;
                in->imm = 1;
                return;
            }
            in->op = l ? OP_VMRS : OP_VMSR;
            return;
        }
        if (dbl && (opc1 & 6) == 0 && BITS(w, 6, 5) == 0) { /* bit23 が 1 なら vdup */
            /* vmov.32 Dd[x], Rt / vmov.32 Rt, Dn[x] */
            in->vn = (u8) (BIT(w, 7) << 4 | BITS(w, 19, 16));
            in->imm = BIT(w, 21);
            in->op = l ? OP_VMOV_SCALAR_TO_R : OP_VMOV_R_TO_SCALAR;
            return;
        }
        /* それ以外の大きさの vmov (scalar) と vdup は NEON として扱う */
        in->op = OP_NEON;
        dec_neon(w, in);
        return;
    }
    /* 計算 */
    u32 opc1 = BITS(w, 23, 20) & 0xb, opc2 = BITS(w, 19, 16), opc3 = BITS(w, 7, 6);
    in->op = OP_VFP;
    in->vd = vreg(w, 15, 12, 22, dbl);
    in->vn = vreg(w, 19, 16, 7, dbl);
    in->vm = vreg(w, 3, 0, 5, dbl);
    int b6 = BIT(w, 6);
    switch (opc1) {
        case 0: in->vop = b6 ? V_MLS : V_MLA; return;
        case 1: in->vop = b6 ? V_NMLA : V_NMLS; return;
        case 2: in->vop = b6 ? V_NMUL : V_MUL; return;
        case 3: in->vop = b6 ? V_SUB : V_ADD; return;
        case 8: if (b6) break; in->vop = V_DIV; return;
        case 9: in->vop = b6 ? V_FNMA : V_FNMS; return;
        case 10: in->vop = b6 ? V_FMS : V_FMA; return;
        case 11: break;
        default: undef(in); return;
    }
    if (opc1 != 11) { undef(in); return; }
    if ((opc3 & 1) == 0) { /* vmov 即値 */
        u32 imm8 = BITS(w, 19, 16) << 4 | BITS(w, 3, 0);
        in->vop = V_MOVI;
        u32 a = BIT(imm8, 7), b = BIT(imm8, 6), cd = imm8 & 0x3f;
        if (dbl) { /* 上の 32bit だけ (下は 0) */
            in->imm = a << 31 | (b ? 0x3fc00000u : 0x40000000u) | cd << 16;
        } else {
            in->imm = a << 31 | (b ? 0x3e000000u : 0x40000000u) | cd << 19;
        }
        return;
    }
    switch (opc2) {
        case 0: in->vop = opc3 == 1 ? V_MOV : V_ABS; return;
        case 1: in->vop = opc3 == 1 ? V_NEG : V_SQRT; return;
        case 2: case 3: /* 半精度 */
            in->vop = V_CVT_HS;
            in->imm = (opc2 & 1) | (BIT(w, 7) << 1);
            in->vd = vreg(w, 15, 12, 22, 0);
            in->vm = vreg(w, 3, 0, 5, 0);
            return;
        case 4: in->vop = BIT(w, 7) ? V_CMPE : V_CMP; return;
        case 5: in->vop = BIT(w, 7) ? V_CMPEZ : V_CMPZ; return;
        case 7:
            if (opc3 != 3) break;
            in->vop = V_CVT_DS; /* dbl = 元が倍精度 */
            in->vd = vreg(w, 15, 12, 22, !dbl);
            return;
        case 8:
            in->vop = V_CVT_FI;
            in->imm = BIT(w, 7);
            in->vm = vreg(w, 3, 0, 5, 0); /* 元は S */
            return;
        case 12: case 13:
            in->vop = V_CVT_IF;
            in->imm = (opc2 & 1) | (BIT(w, 7) << 1);
            in->vd = vreg(w, 15, 12, 22, 0); /* 先は S */
            return;
        case 10: case 11: case 14: case 15: {
            /* 固定小数点 */
            in->vop = V_CVT_FX;
            u32 sx = BIT(w, 7), imm4 = BITS(w, 3, 0), i = BIT(w, 5);
            u32 size = sx ? 32 : 16, frac = size - (imm4 << 1 | i);
            in->imm = frac;
            in->imm2 = (u8) ((opc2 & 4 ? 1 : 0) | (BIT(opc2, 0) ? 0 : 2) | (sx ? 4 : 0)); /* bit0: to fixed, bit1: signed, bit2: 32bit */
            in->imm2 ^= 2; /* U=bit16 が 1 なら符号なし */
            in->vm = in->vd;
            return;
        }
        default: break;
    }
    undef(in);
}

/* ------------------------------------------------------------------ A32 */

static void arm_dp(u32 w, insn_t *in) {
    u32 opc = BITS(w, 24, 21);
    in->op = DP_OPS[opc];
    in->s = (u8) BIT(w, 20);
    in->rn = (u8) BITS(w, 19, 16);
    in->rd = (u8) BITS(w, 15, 12);
    if (BIT(w, 25)) {
        u32 rot = BITS(w, 11, 8) * 2, v = ror32(BITS(w, 7, 0), rot);
        in->o.kind = O_IMM;
        in->o.imm = v;
        in->o.carry = (s8) (rot ? (s8) (v >> 31) : -1);
    } else if (BIT(w, 4) == 0) {
        in->o.kind = O_REG;
        in->o.rm = (u8) BITS(w, 3, 0);
        norm_shift(&in->o, BITS(w, 6, 5), BITS(w, 11, 7));
    } else {
        in->o.kind = O_REGREG;
        in->o.rm = (u8) BITS(w, 3, 0);
        in->o.rs = (u8) BITS(w, 11, 8);
        in->o.shtype = (u8) BITS(w, 6, 5);
    }
    if (in->op >= OP_TST && in->op <= OP_CMN && !in->s) undef(in);
}

static void arm_media(u32 w, insn_t *in) {
    u32 op1 = BITS(w, 24, 20), op2 = BITS(w, 7, 5);
    u32 rd = BITS(w, 15, 12), rn = BITS(w, 19, 16), rm = BITS(w, 3, 0), ra = BITS(w, 15, 12);
    in->rm = (u8) rm;
    if ((op1 & 0x1c) == 0x00) { /* 並列の足し算・引き算 */
        u32 pre = BITS(w, 22, 20), op = BITS(w, 7, 5);
        if (pre == 0 || pre == 4) { undef(in); return; }
        in->op = OP_PARALLEL;
        in->imm = pre << 3 | op;
        in->rd = (u8) rd;
        in->rn = (u8) rn;
        return;
    }
    if ((op1 & 0x18) == 0x08) {
        u32 a = op1 & 7;
        in->rd = (u8) rd;
        if (a == 0 && (op2 & 1) == 0) { /* pkh */
            in->op = OP_PKH;
            in->rn = (u8) rn;
            in->imm2 = (u8) BIT(w, 6);
            in->o.kind = O_REG;
            in->o.rm = (u8) rm;
            norm_shift(&in->o, in->imm2 ? SH_ASR : SH_LSL, BITS(w, 11, 7));
            return;
        }
        if (op2 == 3) { /* 拡張 (xtb など) */
            static const u16 X[8] = {OP_SXTB16, 0, OP_SXTB, OP_SXTH, OP_UXTB16, 0, OP_UXTB, OP_UXTH};
            if (!X[a]) { undef(in); return; }
            in->op = X[a];
            in->rn = (u8) rn;
            in->imm = BITS(w, 11, 10) * 8;
            return;
        }
        if (a == 0 && op2 == 5) { in->op = OP_SEL; in->rn = (u8) rn; return; }
        if ((a & 2) && (op2 & 1) == 0) { /* ssat/usat */
            in->op = (a & 4) ? OP_USAT : OP_SSAT;
            in->imm2 = (u8) (BITS(w, 20, 16) + ((a & 4) ? 0 : 1));
            in->o.kind = O_REG;
            in->o.rm = (u8) rm;
            norm_shift(&in->o, BIT(w, 6) ? SH_ASR : SH_LSL, BITS(w, 11, 7));
            return;
        }
        if (a == 2 && op2 == 1) { in->op = OP_SSAT16; in->imm2 = (u8) (BITS(w, 19, 16) + 1); return; }
        if (a == 6 && op2 == 1) { in->op = OP_USAT16; in->imm2 = (u8) BITS(w, 19, 16); return; }
        if (a == 3 && op2 == 1) { in->op = OP_REV; return; }
        if (a == 3 && op2 == 5) { in->op = OP_REV16; return; }
        if (a == 7 && op2 == 1) { in->op = OP_RBIT; return; }
        if (a == 7 && op2 == 5) { in->op = OP_REVSH; return; }
        undef(in);
        return;
    }
    if ((op1 & 0x18) == 0x10) { /* 符号付きの掛け算 */
        u32 a = op1 & 7;
        in->rd = (u8) rn; /* この形は rd が 19:16 */
        in->rn = (u8) rm;
        in->rm = (u8) BITS(w, 11, 8);
        in->ra = (u8) ra;
        in->imm = BIT(w, 5);
        if (a == 0) {
            u32 o = BITS(w, 7, 6);
            if (o == 0) in->op = ra == 15 ? OP_SMUAD : OP_SMLAD;
            else if (o == 1) in->op = ra == 15 ? OP_SMUSD : OP_SMLSD;
            else undef(in);
            return;
        }
        if (a == 1 && op2 == 0) { in->op = OP_SDIV; in->rd = (u8) rn; return; }
        if (a == 3 && op2 == 0) { in->op = OP_UDIV; in->rd = (u8) rn; return; }
        if (a == 4) {
            in->rd = (u8) ra; /* RdLo */
            in->rd2 = (u8) rn; /* RdHi */
            u32 o = BITS(w, 7, 6);
            in->op = o == 0 ? OP_SMLALD : o == 1 ? OP_SMLSLD : OP_UNDEF;
            return;
        }
        if (a == 5) {
            u32 o = BITS(w, 7, 6);
            if (o == 0) in->op = ra == 15 ? OP_SMMUL : OP_SMMLA;
            else if (o == 3) in->op = OP_SMMLS;
            else undef(in);
            return;
        }
        undef(in);
        return;
    }
    if (op1 == 0x18 && op2 == 0) {
        in->rd = (u8) rn;
        in->rn = (u8) rm;
        in->rm = (u8) BITS(w, 11, 8);
        in->ra = (u8) ra;
        in->op = ra == 15 ? OP_USAD8 : OP_USADA8;
        return;
    }
    if ((op1 & 0x1e) == 0x1a && (op2 & 3) == 2) { /* sbfx */
        in->op = OP_SBFX;
        in->rd = (u8) rd;
        in->rn = (u8) rm;
        in->imm = BITS(w, 11, 7);
        in->imm2 = (u8) (BITS(w, 20, 16) + 1);
        return;
    }
    if ((op1 & 0x1e) == 0x1c && (op2 & 3) == 0) { /* bfi/bfc */
        u32 lsb = BITS(w, 11, 7), msb = BITS(w, 20, 16);
        in->rd = (u8) rd;
        in->rn = (u8) rm;
        in->op = rm == 15 ? OP_BFC : OP_BFI;
        in->imm = lsb;
        if (msb < lsb) { undef(in); return; }
        in->imm2 = (u8) (msb - lsb + 1);
        return;
    }
    if ((op1 & 0x1e) == 0x1e && (op2 & 3) == 2) { /* ubfx */
        in->op = OP_UBFX;
        in->rd = (u8) rd;
        in->rn = (u8) rm;
        in->imm = BITS(w, 11, 7);
        in->imm2 = (u8) (BITS(w, 20, 16) + 1);
        return;
    }
    if (op1 == 0x1f && op2 == 7) { in->op = OP_UDF; return; }
    undef(in);
}

static void arm_ldst(u32 w, insn_t *in) {
    u32 l = BIT(w, 20), b = BIT(w, 22);
    in->op = l ? OP_LDR : OP_STR;
    in->size = b ? 1 : 4;
    in->rd = (u8) BITS(w, 15, 12);
    addr_t *a = &in->a;
    a->rn = (u8) BITS(w, 19, 16);
    a->pre = (u8) BIT(w, 24);
    a->up = (u8) BIT(w, 23);
    a->wback = (u8) (!a->pre || BIT(w, 21));
    if (!a->pre && BIT(w, 21)) { undef(in); return; } /* ldrt など */
    if (BIT(w, 25)) {
        a->reg = 1;
        a->rm = (u8) BITS(w, 3, 0);
        op2_t o;
        norm_shift(&o, BITS(w, 6, 5), BITS(w, 11, 7));
        a->shtype = o.shtype;
        a->shamt = o.shamt;
    } else {
        a->imm = BITS(w, 11, 0);
    }
}

static void arm_extra_ldst(u32 w, insn_t *in) {
    u32 op2 = BITS(w, 6, 5), l = BIT(w, 20);
    addr_t *a = &in->a;
    in->rd = (u8) BITS(w, 15, 12);
    a->rn = (u8) BITS(w, 19, 16);
    a->pre = (u8) BIT(w, 24);
    a->up = (u8) BIT(w, 23);
    a->wback = (u8) (!a->pre || BIT(w, 21));
    if (!a->pre && BIT(w, 21)) { undef(in); return; }
    if (BIT(w, 22)) {
        a->imm = BITS(w, 11, 8) << 4 | BITS(w, 3, 0);
    } else {
        a->reg = 1;
        a->rm = (u8) BITS(w, 3, 0);
        a->shtype = SH_LSL;
    }
    if (op2 == 1) { in->op = l ? OP_LDR : OP_STR; in->size = 2; }
    else if (op2 == 2 && !l) { in->op = OP_LDRD; in->rd2 = (u8) (in->rd + 1); }
    else if (op2 == 2) { in->op = OP_LDR; in->size = 1; in->sign = 1; }
    else if (op2 == 3 && !l) { in->op = OP_STRD; in->rd2 = (u8) (in->rd + 1); }
    else { in->op = OP_LDR; in->size = 2; in->sign = 1; }
}

static void arm_misc(u32 w, insn_t *in) {
    u32 op = BITS(w, 22, 21), op2 = BITS(w, 6, 4);
    in->rd = (u8) BITS(w, 15, 12);
    in->rm = (u8) BITS(w, 3, 0);
    if (BIT(w, 7)) op2 = 8; /* 半分の掛け算 (下で) */
    if (op2 == 0) {
        if (op == 0 || op == 2) { in->op = BIT(w, 22) ? OP_UNDEF : OP_MRS; return; }
        /* msr reg */
        if (BIT(w, 22)) { undef(in); return; }
        in->op = OP_MSR;
        in->imm2 = (u8) BITS(w, 19, 18) << 2;
        in->o.kind = O_REG;
        in->o.rm = (u8) BITS(w, 3, 0);
        in->o.shtype = SH_LSL;
        return;
    }
    if (op2 == 1 && op == 1) { in->op = OP_BX; return; }
    if (op2 == 1 && op == 3) { in->op = OP_CLZ; return; }
    if (op2 == 3 && op == 1) { in->op = OP_BLX_REG; return; }
    if (op2 == 5) {
        static const u16 Q[4] = {OP_QADD, OP_QSUB, OP_QDADD, OP_QDSUB};
        in->op = Q[op];
        in->rn = (u8) BITS(w, 19, 16);
        return;
    }
    if (op2 == 7 && op == 1) { in->op = OP_BKPT; in->imm = BITS(w, 19, 8) << 4 | BITS(w, 3, 0); return; }
    if (BIT(w, 7) && !BIT(w, 4)) { /* 符号付きの半分の掛け算 */
        in->rd = (u8) BITS(w, 19, 16);
        in->rn = (u8) BITS(w, 3, 0);
        in->rm = (u8) BITS(w, 11, 8);
        in->ra = (u8) BITS(w, 15, 12);
        u32 x = BIT(w, 5), y = BIT(w, 6);
        in->imm = x | y << 1;
        switch (op) {
            case 0: in->op = OP_SMLAXY; return;
            case 1: in->op = x ? OP_SMULWY : OP_SMLAWY; in->imm = y; return;
            case 2: in->op = OP_SMLALXY; in->rd = (u8) BITS(w, 15, 12); in->rd2 = (u8) BITS(w, 19, 16); return;
            case 3: in->op = OP_SMULXY; return;
            default: break;
        }
    }
    undef(in);
}

static void arm_mul(u32 w, insn_t *in) {
    u32 op = BITS(w, 23, 21);
    in->s = (u8) BIT(w, 20);
    in->rd = (u8) BITS(w, 19, 16);
    in->ra = (u8) BITS(w, 15, 12);
    in->rm = (u8) BITS(w, 11, 8);
    in->rn = (u8) BITS(w, 3, 0);
    static const u16 M[8] = {OP_MUL, OP_MLA, OP_UMAAL, OP_MLS, OP_UMULL, OP_UMLAL, OP_SMULL, OP_SMLAL};
    in->op = M[op];
    if (op >= 4 || op == 2) { /* 長い掛け算: RdHi = 19:16, RdLo = 15:12 */
        in->rd2 = in->rd;
        in->rd = in->ra;
    }
    if ((op == 2 || op == 3) && in->s) undef(in);
}

static void arm_sync(u32 w, insn_t *in) {
    u32 op = BITS(w, 23, 20);
    in->rn = (u8) BITS(w, 19, 16);
    in->rd = (u8) BITS(w, 15, 12);
    in->rm = (u8) BITS(w, 3, 0);
    if ((op & 8) == 0) {
        if ((op & 0xb) == 0) { in->op = OP_SWP; in->size = (op & 4) ? 1 : 4; return; }
        undef(in);
        return;
    }
    static const u8 SZ[4] = {4, 8, 1, 2};
    in->size = SZ[(op >> 1) & 3];
    if (op & 1) {
        in->op = OP_LDREX;
        in->rd2 = (u8) (in->rd + 1);
    } else {
        in->op = OP_STREX;
        in->rs = in->rd;     /* 結果 */
        in->rd = in->rm;     /* 書く値 */
        in->rd2 = (u8) (in->rm + 1);
    }
}

static void arm_uncond(u32 w, insn_t *in) {
    u32 op1 = BITS(w, 27, 20);
    if (BITS(w, 27, 25) == 5) { /* blx imm */
        in->op = OP_BL;
        in->tmode = 1;
        in->target = in->addr + 8 + (u32) (sext(BITS(w, 23, 0), 24) << 2) + (BIT(w, 24) << 1);
        return;
    }
    if ((op1 & 0xe0) == 0x20 || (op1 & 0xf1) == 0x40) { /* NEON */
        in->op = OP_NEON;
        dec_neon(w, in);
        return;
    }
    if ((op1 & 0x77) == 0x55 || (op1 & 0x77) == 0x51 || (op1 & 0x77) == 0x65 || (op1 & 0x77) == 0x61 || (op1 & 0x77) == 0x45 ||
        (((op1 & 0x77) == 0x75 || (op1 & 0x77) == 0x71) && !BIT(w, 4))) { /* pld・pldw・pli (番地はレジスタでも) */
        in->op = OP_PLD;
        return;
    }
    if (op1 == 0x57) {
        u32 o = BITS(w, 7, 4);
        if (o == 1) { in->op = OP_CLREX; return; }
        if (o == 4 || o == 5 || o == 6) { in->op = OP_BARRIER; return; }
    }
    if ((w & 0xfff10020) == 0xf1000000) { in->op = OP_NOP; return; } /* cps / setend */
    undef(in);
}

static void arm_coproc(u32 w, insn_t *in) {
    u32 cp = BITS(w, 11, 8);
    if ((cp & 0xe) == 0xa) { dec_vfp(w, in); return; }
    if (cp == 15 && BITS(w, 27, 24) == 0xe && BIT(w, 4)) {
        in->op = BIT(w, 20) ? OP_MRC : OP_MCR;
        in->rd = (u8) BITS(w, 15, 12);
        in->imm = BITS(w, 23, 21) << 12 | BITS(w, 19, 16) << 8 | BITS(w, 3, 0) << 4 | BITS(w, 7, 5);
        return;
    }
    undef(in);
}

void dec_arm(u32 w, u32 addr, insn_t *in) {
    memset(in, 0, sizeof *in);
    in->addr = addr;
    in->len = 4;
    in->cond = (u8) (w >> 28);
    in->o.carry = -1;
    if (in->cond == 15) {
        in->cond = 14;
        arm_uncond(w, in);
        return;
    }
    switch (BITS(w, 27, 25)) {
        case 0:
            if (BIT(w, 4) && BIT(w, 7)) {
                if (BITS(w, 6, 5) == 0) {
                    if (BIT(w, 24)) arm_sync(w, in);
                    else arm_mul(w, in);
                } else {
                    arm_extra_ldst(w, in);
                }
                return;
            }
            if (BITS(w, 24, 23) == 2 && !BIT(w, 20)) { arm_misc(w, in); return; }
            arm_dp(w, in);
            return;
        case 1:
            if (BITS(w, 24, 23) == 2 && !BIT(w, 20)) {
                if (BIT(w, 21)) { /* msr imm・ヒント */
                    if (BITS(w, 19, 16) == 0 && !BIT(w, 22)) { in->op = OP_NOP; return; }
                    if (BIT(w, 22)) { undef(in); return; }
                    in->op = OP_MSR;
                    in->imm2 = (u8) BITS(w, 19, 18) << 2;
                    in->o.kind = O_IMM;
                    in->o.imm = ror32(BITS(w, 7, 0), BITS(w, 11, 8) * 2);
                    return;
                }
                in->op = BIT(w, 22) ? OP_MOVT : OP_MOVW;
                in->rd = (u8) BITS(w, 15, 12);
                in->imm = BITS(w, 19, 16) << 12 | BITS(w, 11, 0);
                return;
            }
            arm_dp(w, in);
            return;
        case 2:
            arm_ldst(w, in);
            return;
        case 3:
            if (BIT(w, 4)) arm_media(w, in);
            else arm_ldst(w, in);
            return;
        case 4:
            in->op = BIT(w, 20) ? OP_LDM : OP_STM;
            in->rn = (u8) BITS(w, 19, 16);
            in->list = (u16) BITS(w, 15, 0);
            in->wback = (u8) BIT(w, 21);
            in->mode = (u8) ((BIT(w, 24) ? 1 : 0) | (BIT(w, 23) ? 0 : 2)); /* IA=0 IB=1 DA=2 DB=3 */
            if (BIT(w, 22) || in->list == 0) undef(in); /* ユーザーモードのレジスタ */
            return;
        case 5:
            in->op = BIT(w, 24) ? OP_BL : OP_B;
            in->target = addr + 8 + (u32) (sext(BITS(w, 23, 0), 24) << 2);
            in->tmode = 0;
            return;
        case 6:
            arm_coproc(w, in);
            return;
        case 7:
            if (BIT(w, 24)) { in->op = OP_SVC; in->imm = BITS(w, 23, 0); return; }
            arm_coproc(w, in);
            return;
        default:
            break;
    }
    undef(in);
}

/* ------------------------------------------------------------------ Thumb */

static u32 thumb_expand(u32 imm12, s8 *carry) {
    if ((imm12 >> 10) == 0) {
        u32 v = imm12 & 0xff;
        *carry = -1;
        switch ((imm12 >> 8) & 3) {
            case 0: return v;
            case 1: return v << 16 | v;
            case 2: return v << 24 | v << 8;
            default: return v << 24 | v << 16 | v << 8 | v;
        }
    }
    u32 v = ror32(0x80 | (imm12 & 0x7f), imm12 >> 7);
    *carry = (s8) (v >> 31);
    return v;
}

static void t16(u16 h, insn_t *in) {
    u32 op = h >> 10;
    u32 rd = h & 7, rn = (h >> 3) & 7, rm = (h >> 6) & 7;
    in->s = (u8) !in->in_it;
    if ((h >> 13) == 0) {
        u32 o = (h >> 11) & 3, imm5 = (h >> 6) & 31;
        if (o < 3) {
            in->op = OP_MOV;
            in->rd = (u8) rd;
            in->o.kind = O_REG;
            in->o.rm = (u8) rn;
            norm_shift(&in->o, o, imm5);
            return;
        }
        in->op = BIT(h, 9) ? OP_SUB : OP_ADD;
        in->rd = (u8) rd;
        in->rn = (u8) rn;
        if (BIT(h, 10)) { in->o.kind = O_IMM; in->o.imm = rm; }
        else { in->o.kind = O_REG; in->o.rm = (u8) rm; }
        return;
    }
    if ((h >> 13) == 1) {
        static const u16 O[4] = {OP_MOV, OP_CMP, OP_ADD, OP_SUB};
        in->op = O[(h >> 11) & 3];
        in->rd = in->rn = (u8) ((h >> 8) & 7);
        in->o.kind = O_IMM;
        in->o.imm = h & 0xff;
        if (in->op == OP_CMP) in->s = 1;
        return;
    }
    if (op == 0x10) { /* 010000: データ処理 */
        u32 o = (h >> 6) & 15;
        in->rd = in->rn = (u8) rd;
        in->o.kind = O_REG;
        in->o.rm = (u8) rn;
        switch (o) {
            case 0: in->op = OP_AND; return;
            case 1: in->op = OP_EOR; return;
            case 2: case 3: case 4: case 7:
                in->op = OP_MOV;
                in->o.kind = O_REGREG;
                in->o.rm = (u8) rd;
                in->o.rs = (u8) rn;
                in->o.shtype = (u8) (o == 2 ? SH_LSL : o == 3 ? SH_LSR : o == 4 ? SH_ASR : SH_ROR);
                return;
            case 5: in->op = OP_ADC; return;
            case 6: in->op = OP_SBC; return;
            case 8: in->op = OP_TST; in->s = 1; return;
            case 9: in->op = OP_RSB; in->rn = (u8) rn; in->o.kind = O_IMM; in->o.imm = 0; return;
            case 10: in->op = OP_CMP; in->s = 1; return;
            case 11: in->op = OP_CMN; in->s = 1; return;
            case 12: in->op = OP_ORR; return;
            case 13: in->op = OP_MUL; in->rn = (u8) rn; in->rm = (u8) rd; return;
            case 14: in->op = OP_BIC; return;
            default: in->op = OP_MVN; return;
        }
    }
    if (op == 0x11) { /* 010001: 上のレジスタ・bx */
        u32 o = (h >> 8) & 3;
        u32 d = (h & 7) | (BIT(h, 7) << 3), m = (h >> 3) & 15;
        in->s = 0;
        if (o == 3) {
            in->op = BIT(h, 7) ? OP_BLX_REG : OP_BX;
            in->rm = (u8) m;
            return;
        }
        in->rd = in->rn = (u8) d;
        in->o.kind = O_REG;
        in->o.rm = (u8) m;
        in->op = o == 0 ? OP_ADD : o == 1 ? OP_CMP : OP_MOV;
        if (o == 1) in->s = 1;
        return;
    }
    if ((h >> 11) == 9) { /* ldr literal */
        in->op = OP_LDR;
        in->size = 4;
        in->rd = (u8) ((h >> 8) & 7);
        in->a.rn = 15;
        in->a.pre = 1;
        in->a.up = 1;
        in->a.imm = (h & 0xff) * 4;
        return;
    }
    if ((h >> 12) == 5) { /* 0101: レジスタの番地 */
        static const u8 SZ[8] = {4, 2, 1, 1, 4, 2, 1, 2};
        static const u8 LD[8] = {0, 0, 0, 1, 1, 1, 1, 1};
        static const u8 SG[8] = {0, 0, 0, 1, 0, 0, 0, 1};
        u32 o = (h >> 9) & 7;
        in->op = LD[o] ? OP_LDR : OP_STR;
        in->size = SZ[o];
        in->sign = SG[o];
        in->rd = (u8) rd;
        in->a.rn = (u8) rn;
        in->a.reg = 1;
        in->a.rm = (u8) rm;
        in->a.pre = 1;
        in->a.up = 1;
        in->s = 0;
        return;
    }
    if ((h >> 13) == 3 || (h >> 12) == 8) { /* imm5 の番地 */
        int byte = (h >> 13) == 3 && BIT(h, 12), half = (h >> 12) == 8;
        in->op = BIT(h, 11) ? OP_LDR : OP_STR;
        in->size = (u8) (half ? 2 : byte ? 1 : 4);
        in->rd = (u8) rd;
        in->a.rn = (u8) rn;
        in->a.pre = 1;
        in->a.up = 1;
        in->a.imm = ((h >> 6) & 31) * in->size;
        in->s = 0;
        return;
    }
    if ((h >> 12) == 9) { /* sp 相対 */
        in->op = BIT(h, 11) ? OP_LDR : OP_STR;
        in->size = 4;
        in->rd = (u8) ((h >> 8) & 7);
        in->a.rn = 13;
        in->a.pre = 1;
        in->a.up = 1;
        in->a.imm = (h & 0xff) * 4;
        in->s = 0;
        return;
    }
    if ((h >> 12) == 10) { /* adr・add sp */
        in->op = OP_ADD;
        in->s = 0;
        in->rd = (u8) ((h >> 8) & 7);
        in->rn = BIT(h, 11) ? 13 : 15;
        in->o.kind = O_IMM;
        in->o.imm = (h & 0xff) * 4;
        if (in->rn == 15) in->imm2 = 1; /* adr: pc を 4 の倍数に */
        return;
    }
    if ((h >> 12) == 11) { /* いろいろ */
        in->s = 0;
        u32 o = (h >> 5) & 0x7f;
        if ((o & 0x78) == 0) {
            in->op = BIT(h, 7) ? OP_SUB : OP_ADD;
            in->rd = in->rn = 13;
            in->o.kind = O_IMM;
            in->o.imm = (h & 0x7f) * 4;
            return;
        }
        if ((h & 0x0500) == 0x0100) { /* cbz/cbnz */
            in->op = BIT(h, 11) ? OP_CBNZ : OP_CBZ;
            in->rn = (u8) (h & 7);
            in->target = in->addr + 4 + ((BIT(h, 9) << 6) | (((h >> 3) & 31) << 1));
            in->tmode = 1;
            return;
        }
        if ((h & 0x0f00) == 0x0200) {
            static const u16 X[4] = {OP_SXTH, OP_SXTB, OP_UXTH, OP_UXTB};
            in->op = X[(h >> 6) & 3];
            in->rd = (u8) rd;
            in->rm = (u8) rn;
            in->rn = 15;
            return;
        }
        if ((h & 0x0e00) == 0x0400) { /* push */
            in->op = OP_STM;
            in->rn = 13;
            in->mode = 3;
            in->wback = 1;
            in->list = (u16) ((h & 0xff) | (BIT(h, 8) << 14));
            if (!in->list) undef(in);
            return;
        }
        if ((h & 0x0fe0) == 0x0660) { in->op = OP_NOP; return; } /* cps */
        if ((h & 0x0f00) == 0x0a00) {
            u32 o2 = (h >> 6) & 3;
            in->rd = (u8) rd;
            in->rm = (u8) rn;
            if (o2 == 0) in->op = OP_REV;
            else if (o2 == 1) in->op = OP_REV16;
            else if (o2 == 3) in->op = OP_REVSH;
            else undef(in);
            return;
        }
        if ((h & 0x0e00) == 0x0c00) { /* pop */
            in->op = OP_LDM;
            in->rn = 13;
            in->mode = 0;
            in->wback = 1;
            in->list = (u16) ((h & 0xff) | (BIT(h, 8) << 15));
            if (!in->list) undef(in);
            return;
        }
        if ((h & 0x0f00) == 0x0e00) { in->op = OP_BKPT; in->imm = h & 0xff; return; }
        if ((h & 0x0f00) == 0x0f00) {
            if (h & 0xf) { in->op = OP_IT; in->imm = h & 0xff; }
            else in->op = OP_NOP;
            return;
        }
        undef(in);
        return;
    }
    if ((h >> 12) == 12) { /* ldm/stm */
        in->s = 0;
        in->op = BIT(h, 11) ? OP_LDM : OP_STM;
        in->rn = (u8) ((h >> 8) & 7);
        in->list = h & 0xff;
        in->mode = 0;
        in->wback = in->op == OP_STM ? 1 : !((in->list >> in->rn) & 1);
        if (!in->list) undef(in);
        return;
    }
    if ((h >> 12) == 13) {
        u32 c = (h >> 8) & 15;
        in->s = 0;
        if (c == 15) { in->op = OP_SVC; in->imm = h & 0xff; return; }
        if (c == 14) { in->op = OP_UDF; return; }
        in->op = OP_B;
        in->cond = (u8) c;
        in->tmode = 1;
        in->target = in->addr + 4 + (u32) (sext(h & 0xff, 8) << 1);
        return;
    }
    if ((h >> 11) == 0x1c) {
        in->s = 0;
        in->op = OP_B;
        in->tmode = 1;
        in->target = in->addr + 4 + (u32) (sext(h & 0x7ff, 11) << 1);
        return;
    }
    undef(in);
}

/* Thumb-2 のデータ処理 (修正即値・シフト付きレジスタ) の共通 */
static void t32_dp(u32 opc, u32 s, u32 rn, u32 rd, insn_t *in) {
    in->s = (u8) s;
    in->rn = (u8) rn;
    in->rd = (u8) rd;
    switch (opc) {
        case 0: in->op = (rd == 15 && s) ? OP_TST : OP_AND; break;
        case 1: in->op = OP_BIC; break;
        case 2: in->op = rn == 15 ? OP_MOV : OP_ORR; break;
        case 3: in->op = rn == 15 ? OP_MVN : OP_ORN; break;
        case 4: in->op = (rd == 15 && s) ? OP_TEQ : OP_EOR; break;
        case 6: in->op = OP_PKH; break;
        case 8: in->op = (rd == 15 && s) ? OP_CMN : OP_ADD; break;
        case 10: in->op = OP_ADC; break;
        case 11: in->op = OP_SBC; break;
        case 13: in->op = (rd == 15 && s) ? OP_CMP : OP_SUB; break;
        case 14: in->op = OP_RSB; break;
        default: undef(in); break;
    }
}

static void t32_ldst_single(u32 h1, u32 h2, insn_t *in) {
    u32 size = (h1 >> 5) & 3, sign = BIT(h1, 8), l = BIT(h1, 4), rn = h1 & 15, rt = h2 >> 12;
    if (size == 3) { undef(in); return; }
    in->size = (u8) (1u << size);
    in->sign = (u8) sign;
    in->op = l ? OP_LDR : OP_STR;
    in->rd = (u8) rt;
    addr_t *a = &in->a;
    a->rn = (u8) rn;
    if (sign && !l) { undef(in); return; }
    if (l && rt == 15 && size < 2) { in->op = OP_PLD; return; } /* pld・pli */
    if (rn == 15) { /* literal */
        a->pre = 1;
        a->up = (u8) BIT(h1, 7);
        a->imm = h2 & 0xfff;
        return;
    }
    if (BIT(h1, 7)) { /* imm12 */
        a->pre = 1;
        a->up = 1;
        a->imm = h2 & 0xfff;
        return;
    }
    if ((h2 & 0x0fc0) == 0) { /* レジスタ */
        a->pre = 1;
        a->up = 1;
        a->reg = 1;
        a->rm = (u8) (h2 & 15);
        a->shtype = SH_LSL;
        a->shamt = (u8) ((h2 >> 4) & 3);
        return;
    }
    if ((h2 & 0x0800) == 0) { undef(in); return; }
    u32 p = BIT(h2, 10), u = BIT(h2, 9), w = BIT(h2, 8);
    if (p && u && !w) { undef(in); return; } /* ldrt など */
    a->pre = (u8) p;
    a->up = (u8) u;
    a->wback = (u8) w;
    a->imm = h2 & 0xff;
    if (!p && !w) undef(in);
}

static void t32_dp_reg(u32 h1, u32 h2, insn_t *in) {
    u32 op1 = (h1 >> 4) & 15, op2 = (h2 >> 4) & 15, rn = h1 & 15, rd = (h2 >> 8) & 15, rm = h2 & 15;
    in->rd = (u8) rd;
    in->rm = (u8) rm;
    if ((op1 & 8) == 0 && op2 == 0) { /* シフト (レジスタ) */
        in->op = OP_MOV;
        in->s = (u8) BIT(h1, 4);
        in->o.kind = O_REGREG;
        in->o.rm = (u8) rn;
        in->o.rs = (u8) rm;
        in->o.shtype = (u8) ((op1 >> 1) & 3);
        return;
    }
    if ((op1 & 8) == 0 && (op2 & 8)) { /* 拡張 */
        static const u16 X[8] = {OP_SXTH, OP_UXTH, OP_SXTB16, OP_UXTB16, OP_SXTB, OP_UXTB, 0, 0};
        if (!X[op1 & 7]) { undef(in); return; }
        in->op = X[op1 & 7];
        in->rn = (u8) rn;
        in->imm = ((h2 >> 4) & 3) * 8;
        return;
    }
    if ((op1 & 8) && (op2 & 8) == 0) { /* 並列の足し算・引き算 */
        u32 pre = op2 & 7, a32pre, a32op;
        static const u8 PRE[8] = {1, 2, 3, 0, 5, 6, 7, 0}; /* thumb の op2 → A32 の prefix */
        static const u8 OPS[8] = {4, 0, 1, 0, 7, 3, 2, 0}; /* thumb の op1 → A32 の op */
        a32pre = PRE[pre];
        a32op = OPS[op1 & 7];
        if (!a32pre || (op1 & 7) == 3 || (op1 & 7) == 7) { undef(in); return; }
        in->op = OP_PARALLEL;
        in->imm = a32pre << 3 | a32op;
        in->rn = (u8) rn;
        return;
    }
    if ((op1 & 0xc) == 8 && (op2 & 0xc) == 8) { /* いろいろ */
        u32 o1 = op1 & 3, o2 = op2 & 3;
        in->rm = (u8) rm;
        in->rn = (u8) rn;
        if (o1 == 0) { static const u16 Q[4] = {OP_QADD, OP_QDADD, OP_QSUB, OP_QDSUB}; in->op = Q[o2]; return; }
        if (o1 == 1) { static const u16 R[4] = {OP_REV, OP_REV16, OP_RBIT, OP_REVSH}; in->op = R[o2]; return; }
        if (o1 == 2 && o2 == 0) { in->op = OP_SEL; return; }
        if (o1 == 3 && o2 == 0) { in->op = OP_CLZ; return; }
    }
    undef(in);
}

static void t32_mul(u32 h1, u32 h2, insn_t *in) {
    u32 op1 = (h1 >> 4) & 7, op2 = (h2 >> 4) & 3, rn = h1 & 15, ra = h2 >> 12, rd = (h2 >> 8) & 15, rm = h2 & 15;
    in->rd = (u8) rd;
    in->rn = (u8) rn;
    in->rm = (u8) rm;
    in->ra = (u8) ra;
    switch (op1) {
        case 0:
            if (op2 == 0) in->op = ra == 15 ? OP_MUL : OP_MLA;
            else if (op2 == 1) in->op = OP_MLS;
            else undef(in);
            return;
        case 1:
            in->op = ra == 15 ? OP_SMULXY : OP_SMLAXY;
            in->imm = op2; /* bit0 = N (rn の上), bit1 = M */
            return;
        case 2:
            if (op2 > 1) break;
            in->op = ra == 15 ? OP_SMUAD : OP_SMLAD;
            in->imm = op2;
            return;
        case 3:
            if (op2 > 1) break;
            in->op = ra == 15 ? OP_SMULWY : OP_SMLAWY;
            in->imm = op2;
            return;
        case 4:
            if (op2 > 1) break;
            in->op = ra == 15 ? OP_SMUSD : OP_SMLSD;
            in->imm = op2;
            return;
        case 5:
            if (op2 > 1) break;
            in->op = ra == 15 ? OP_SMMUL : OP_SMMLA;
            in->imm = op2;
            return;
        case 6:
            if (op2 > 1) break;
            in->op = OP_SMMLS;
            in->imm = op2;
            return;
        case 7:
            if (op2 != 0) break;
            in->op = ra == 15 ? OP_USAD8 : OP_USADA8;
            return;
        default: break;
    }
    undef(in);
}

static void t32_lmul(u32 h1, u32 h2, insn_t *in) {
    u32 op1 = (h1 >> 4) & 7, op2 = (h2 >> 4) & 15, rn = h1 & 15, lo = h2 >> 12, hi = (h2 >> 8) & 15, rm = h2 & 15;
    in->rn = (u8) rn;
    in->rm = (u8) rm;
    in->rd = (u8) lo;
    in->rd2 = (u8) hi;
    switch (op1) {
        case 0: if (op2 == 0) { in->op = OP_SMULL; return; } break;
        case 1: if (op2 == 15) { in->op = OP_SDIV; in->rd = (u8) hi; return; } break;
        case 2: if (op2 == 0) { in->op = OP_UMULL; return; } break;
        case 3: if (op2 == 15) { in->op = OP_UDIV; in->rd = (u8) hi; return; } break;
        case 4:
            if (op2 == 0) { in->op = OP_SMLAL; return; }
            if ((op2 & 0xc) == 8) { in->op = OP_SMLALXY; in->imm = op2 & 3; return; }
            if ((op2 & 0xe) == 0xc) { in->op = OP_SMLALD; in->imm = op2 & 1; return; }
            break;
        case 5: if ((op2 & 0xe) == 0xc) { in->op = OP_SMLSLD; in->imm = op2 & 1; return; } break;
        case 6:
            if (op2 == 0) { in->op = OP_UMLAL; return; }
            if (op2 == 6) { in->op = OP_UMAAL; return; }
            break;
        default: break;
    }
    undef(in);
}

static void t32(u16 hw1, u16 hw2, insn_t *in) {
    u32 h1 = hw1, h2 = hw2;
    u32 op1 = (h1 >> 11) & 3, op2 = (h1 >> 4) & 0x7f;
    if (op1 == 1) {
        if ((op2 & 0x64) == 0) { /* ldm/stm */
            u32 o = (h1 >> 7) & 3, l = BIT(h1, 4), w = BIT(h1, 5);
            if (o != 1 && o != 2) { undef(in); return; }
            in->op = l ? OP_LDM : OP_STM;
            in->rn = (u8) (h1 & 15);
            in->list = (u16) h2;
            in->wback = (u8) w;
            in->mode = o == 1 ? 0 : 3;
            if (!in->list) undef(in);
            return;
        }
        if ((op2 & 0x64) == 4) { /* 2 個の読み書き・exclusive・tbb */
            u32 o1 = (h1 >> 7) & 3, o2 = (h1 >> 4) & 3, o3 = (h2 >> 4) & 15;
            u32 rn = h1 & 15, rt = h2 >> 12, rt2 = (h2 >> 8) & 15;
            if (o1 == 0 && o2 == 0) { /* strex */
                in->op = OP_STREX;
                in->size = 4;
                in->rn = (u8) rn;
                in->rd = (u8) rt;
                in->rs = (u8) rt2;
                in->imm = (h2 & 0xff) * 4;
                return;
            }
            if (o1 == 0 && o2 == 1) {
                in->op = OP_LDREX;
                in->size = 4;
                in->rn = (u8) rn;
                in->rd = (u8) rt;
                in->imm = (h2 & 0xff) * 4;
                return;
            }
            if (o1 == 1 && o2 == 0) { /* strexb/h/d */
                in->op = OP_STREX;
                in->rn = (u8) rn;
                in->rd = (u8) rt;
                if (o3 == 4) { in->size = 1; in->rs = (u8) (h2 & 15); return; }
                if (o3 == 5) { in->size = 2; in->rs = (u8) (h2 & 15); return; }
                if (o3 == 7) { in->size = 8; in->rd2 = (u8) rt2; in->rs = (u8) (h2 & 15); return; }
                undef(in);
                return;
            }
            if (o1 == 1 && o2 == 1) {
                in->rn = (u8) rn;
                if (o3 == 0 || o3 == 1) { in->op = o3 ? OP_TBH : OP_TBB; in->rm = (u8) (h2 & 15); return; }
                in->op = OP_LDREX;
                in->rd = (u8) rt;
                if (o3 == 4) { in->size = 1; return; }
                if (o3 == 5) { in->size = 2; return; }
                if (o3 == 7) { in->size = 8; in->rd2 = (u8) rt2; return; }
                undef(in);
                return;
            }
            /* ldrd/strd */
            in->op = BIT(h1, 4) ? OP_LDRD : OP_STRD;
            in->rd = (u8) rt;
            in->rd2 = (u8) rt2;
            addr_t *a = &in->a;
            a->rn = (u8) rn;
            a->pre = (u8) BIT(h1, 8);
            a->up = (u8) BIT(h1, 7);
            a->wback = (u8) BIT(h1, 5);
            a->imm = (h2 & 0xff) * 4;
            if (!a->pre && !a->wback) undef(in);
            return;
        }
        if ((op2 & 0x60) == 0x20) { /* データ処理 (シフト付きレジスタ) */
            u32 opc = (h1 >> 5) & 15, s = BIT(h1, 4), rn = h1 & 15, rd = (h2 >> 8) & 15;
            t32_dp(opc, s, rn, rd, in);
            in->o.kind = O_REG;
            in->o.rm = (u8) (h2 & 15);
            norm_shift(&in->o, (h2 >> 4) & 3, ((h2 >> 12) & 7) << 2 | ((h2 >> 6) & 3));
            if (in->op == OP_PKH) {
                in->imm2 = (u8) BIT(h2, 5);
                in->s = 0;
            }
            return;
        }
        /* コプロセッサ (VFP・NEON) */
        u32 w = h1 << 16 | h2;
        if ((h1 & 0xef00) == 0xef00) { /* NEON のデータ処理: 111U 1111 → 1111 001U */
            u32 aw = 0xf2000000u | (BIT(h1, 12) << 24) | (w & 0x00ffffffu);
            in->op = OP_NEON;
            dec_neon(aw, in);
            return;
        }
        if ((h1 & 0xff10) == 0xf900) { /* NEON の読み書き: 1111 1001 → 1111 0100 */
            u32 aw = 0xf4000000u | (w & 0x00ffffffu);
            in->op = OP_NEON;
            dec_neon(aw, in);
            return;
        }
        if ((h1 & 0xe000) == 0xe000) {
            u32 aw = (w & 0x0fffffffu) | 0xe0000000u;
            if (BIT(h1, 12)) { undef(in); return; } /* 1111 は NEON 以外は無し */
            u32 cp = (h2 >> 8) & 15;
            if (cp == 15 && (h1 & 0xff00) == 0xee00 && BIT(h2, 4)) {
                in->op = BIT(h1, 4) ? OP_MRC : OP_MCR;
                in->rd = (u8) (h2 >> 12);
                in->imm = ((h1 >> 5) & 7) << 12 | (h1 & 15) << 8 | (h2 & 15) << 4 | ((h2 >> 5) & 7);
                return;
            }
            u8 cond = in->cond;
            dec_vfp(aw, in);
            in->cond = cond;
            return;
        }
        undef(in);
        return;
    }
    if (op1 == 2) {
        if (BIT(h2, 15) == 0) {
            u32 rn = h1 & 15, rd = (h2 >> 8) & 15;
            u32 imm12 = BIT(h1, 10) << 11 | ((h2 >> 12) & 7) << 8 | (h2 & 0xff);
            if (BIT(h1, 9) == 0) { /* 修正即値 */
                u32 opc = (h1 >> 5) & 15, s = BIT(h1, 4);
                t32_dp(opc, s, rn, rd, in);
                if (in->op == OP_PKH) { undef(in); return; }
                in->o.kind = O_IMM;
                in->o.imm = thumb_expand(imm12, &in->o.carry);
                return;
            }
            /* 普通の即値 */
            u32 o = (h1 >> 4) & 31;
            in->rd = (u8) rd;
            in->rn = (u8) rn;
            switch (o) {
                case 0: case 10: /* addw・subw (rn=15 なら adr) */
                    in->op = o == 0 ? OP_ADD : OP_SUB;
                    in->o.kind = O_IMM;
                    in->o.imm = imm12;
                    if (rn == 15) in->imm2 = 1;
                    return;
                case 4: case 12:
                    in->op = o == 4 ? OP_MOVW : OP_MOVT;
                    in->imm = (h1 & 15) << 12 | imm12;
                    return;
                case 16: case 18: case 24: case 26: { /* ssat・usat */
                    u32 sh = BIT(h1, 5);
                    u32 amt = ((h2 >> 12) & 7) << 2 | ((h2 >> 6) & 3);
                    int u = o >= 24;
                    if (sh && amt == 0) {
                        in->op = u ? OP_USAT16 : OP_SSAT16;
                        in->imm2 = (u8) ((h2 & 31) + (u ? 0 : 1));
                        in->rm = (u8) rn;
                        return;
                    }
                    in->op = u ? OP_USAT : OP_SSAT;
                    in->imm2 = (u8) ((h2 & 31) + (u ? 0 : 1));
                    in->o.kind = O_REG;
                    in->o.rm = (u8) rn;
                    norm_shift(&in->o, sh ? SH_ASR : SH_LSL, amt);
                    return;
                }
                case 20: case 28:
                    in->op = o == 20 ? OP_SBFX : OP_UBFX;
                    in->imm = ((h2 >> 12) & 7) << 2 | ((h2 >> 6) & 3);
                    in->imm2 = (u8) ((h2 & 31) + 1);
                    return;
                case 22: {
                    u32 lsb = ((h2 >> 12) & 7) << 2 | ((h2 >> 6) & 3), msb = h2 & 31;
                    in->op = rn == 15 ? OP_BFC : OP_BFI;
                    in->imm = lsb;
                    if (msb < lsb) { undef(in); return; }
                    in->imm2 = (u8) (msb - lsb + 1);
                    return;
                }
                default: break;
            }
            undef(in);
            return;
        }
        /* 分岐・いろいろ */
        u32 o1 = (h2 >> 12) & 7;
        u32 s = BIT(h1, 10), j1 = BIT(h2, 13), j2 = BIT(h2, 11);
        if ((o1 & 5) == 0) {
            u32 cond = (h1 >> 6) & 15;
            if ((cond & 0xe) != 0xe) {
                u32 off = s << 20 | j2 << 19 | j1 << 18 | (h1 & 63) << 12 | (h2 & 0x7ff) << 1;
                in->op = OP_B;
                in->cond = (u8) cond;
                in->tmode = 1;
                in->target = in->addr + 4 + (u32) sext(off, 21);
                return;
            }
            /* いろいろ */
            u32 o = (h1 >> 4) & 0x7f;
            if (o == 0x3a) { in->op = OP_NOP; return; } /* ヒント */
            if (o == 0x3b) {
                u32 x = (h2 >> 4) & 15;
                if (x == 2) { in->op = OP_CLREX; return; }
                if (x >= 4 && x <= 6) { in->op = OP_BARRIER; return; }
            }
            if (o == 0x38 || o == 0x39) {
                in->op = OP_MSR;
                in->imm2 = (u8) ((h2 >> 10) & 3) << 2;
                in->o.kind = O_REG;
                in->o.rm = (u8) (h1 & 15);
                in->o.shtype = SH_LSL;
                if (BIT(h1, 4)) undef(in);
                return;
            }
            if (o == 0x3e || o == 0x3f) {
                in->op = OP_MRS;
                in->rd = (u8) ((h2 >> 8) & 15);
                if (BIT(h1, 4)) undef(in);
                return;
            }
            if (o == 0x7f && (h2 & 0x2000) == 0x2000) { in->op = OP_UDF; return; }
            undef(in);
            return;
        }
        u32 i1 = !(j1 ^ s), i2 = !(j2 ^ s);
        u32 off = s << 24 | i1 << 23 | i2 << 22 | (h1 & 0x3ff) << 12 | (h2 & 0x7ff) << 1;
        s32 so = sext(off, 25);
        if ((o1 & 5) == 1) {
            in->op = OP_B;
            in->tmode = 1;
            in->target = in->addr + 4 + (u32) so;
            return;
        }
        if ((o1 & 5) == 4) { /* blx imm (ARM へ) */
            in->op = OP_BL;
            in->tmode = 0;
            in->target = ((in->addr + 4) & ~3u) + (u32) (so & ~3);
            return;
        }
        in->op = OP_BL;
        in->tmode = 1;
        in->target = in->addr + 4 + (u32) so;
        return;
    }
    /* op1 == 3 */
    if ((op2 & 0x71) == 0x00 || (op2 & 0x67) == 0x01 || (op2 & 0x67) == 0x03 || (op2 & 0x67) == 0x05) {
        t32_ldst_single(h1, h2, in);
        return;
    }
    if ((op2 & 0x71) == 0x10) { /* NEON の要素の読み書き */
        u32 w = h1 << 16 | h2;
        u32 aw = 0xf4000000u | (w & 0x00ffffffu);
        in->op = OP_NEON;
        dec_neon(aw, in);
        return;
    }
    if ((op2 & 0x70) == 0x20) { t32_dp_reg(h1, h2, in); return; }
    if ((op2 & 0x78) == 0x30) { t32_mul(h1, h2, in); return; }
    if ((op2 & 0x78) == 0x38) { t32_lmul(h1, h2, in); return; }
    if (op2 & 0x40) { /* コプロセッサ */
        u32 w = h1 << 16 | h2;
        if ((h1 & 0xef00) == 0xef00) {
            u32 aw = 0xf2000000u | (BIT(h1, 12) << 24) | (w & 0x00ffffffu);
            in->op = OP_NEON;
            dec_neon(aw, in);
            return;
        }
        if (!BIT(h1, 12)) {
            u8 cond = in->cond;
            u32 aw = (w & 0x0fffffffu) | 0xe0000000u;
            u32 cp = (h2 >> 8) & 15;
            if (cp == 15 && (h1 & 0xff00) == 0xee00 && BIT(h2, 4)) {
                in->op = BIT(h1, 4) ? OP_MRC : OP_MCR;
                in->rd = (u8) (h2 >> 12);
                in->imm = ((h1 >> 5) & 7) << 12 | (h1 & 15) << 8 | (h2 & 15) << 4 | ((h2 >> 5) & 7);
                return;
            }
            dec_vfp(aw, in);
            in->cond = cond;
            return;
        }
    }
    undef(in);
}

void dec_thumb(u16 h1, u16 h2, u32 addr, insn_t *in) {
    u8 cond = in->cond, it = in->in_it;
    memset(in, 0, sizeof *in);
    in->addr = addr;
    in->thumb = 1;
    in->cond = it ? cond : 14;
    in->in_it = it;
    in->o.carry = -1;
    if (thumb32(h1)) {
        in->len = 4;
        t32(h1, h2, in);
    } else {
        in->len = 2;
        t16(h1, in);
    }
}

const char *op_name(int op) {
    static const char *N[OP_COUNT] = {
        "undef", "and", "eor", "sub", "rsb", "add", "adc", "sbc", "rsc", "tst", "teq", "cmp", "cmn", "orr", "mov", "bic",
        "mvn", "orn", "mul", "mla", "mls", "umull", "umlal", "smull", "smlal", "umaal", "sdiv", "udiv", "smulxy",
        "smlaxy", "smulwy", "smlawy", "smmul", "smmla", "smmls", "smuad", "smusd", "smlad", "smlsd", "smlalxy",
        "smlald", "smlsld", "usad8", "usada8", "clz", "rbit", "rev", "rev16", "revsh", "sxtb", "sxth", "uxtb", "uxth",
        "sxtb16", "uxtb16", "ubfx", "sbfx", "bfi", "bfc", "movw", "movt", "ssat", "usat", "ssat16", "usat16", "qadd",
        "qsub", "qdadd", "qdsub", "parallel", "sel", "pkh", "ldr", "str", "ldrd", "strd", "ldm", "stm", "ldrex",
        "strex", "clrex", "barrier", "nop", "pld", "swp", "b", "bl", "bx", "blx", "cbz", "cbnz", "tbb", "tbh", "it",
        "mrs", "msr", "mrc", "mcr", "svc", "bkpt", "udf", "vldr", "vstr", "vldm", "vstm", "vmov_rs", "vmov_sr",
        "vmov_rrd", "vmov_drr", "vmov_rrss", "vmov_ssrr", "vmov_scalar_to_r", "vmov_r_to_scalar", "vmrs", "vmsr",
        "vfp", "neon"};
    return op >= 0 && op < OP_COUNT && N[op] ? N[op] : "?";
}

/* NEON は、動かすとき (neon.c) に読み解く。ここでは元の形を残すだけ */
void dec_neon(u32 w, insn_t *in) {
    in->op = OP_NEON;
    in->imm = w;
}
