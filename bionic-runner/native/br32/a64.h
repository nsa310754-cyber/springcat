/*
 * br32: AArch64 (64bit の ARM) の命令を作る小さな部品。
 * 名前の w は 32bit、x は 64bit のレジスタ。
 */
#ifndef BR32_A64_H
#define BR32_A64_H

#include "arm32.h"

#define RZR 31

/* 足し算・引き算 (シフト付きのレジスタ)。sh: 0=LSL 1=LSR 2=ASR */
static inline u32 a_addsub_r(int sub, int setf, int sf, int rd, int rn, int rm, int sh, int amt) {
    return (u32) sf << 31 | (u32) sub << 30 | (u32) setf << 29 | 0x0B000000u | (u32) sh << 22 | (u32) rm << 16 | (u32) amt << 10 | (u32) rn << 5 | (u32) rd;
}
/* 足し算・引き算 (即値 12bit、lsl12 なら 12bit ずらす)。rn・rd の 31 は sp なので使わない */
static inline u32 a_addsub_i(int sub, int setf, int sf, int rd, int rn, u32 imm12, int lsl12) {
    return (u32) sf << 31 | (u32) sub << 30 | (u32) setf << 29 | 0x11000000u | (u32) lsl12 << 22 | (imm12 & 0xfff) << 10 | (u32) rn << 5 | (u32) rd;
}
/* 足し算 (広げるレジスタ)。opt: 0=uxtb 1=uxth 2=uxtw 4=sxtb 5=sxth */
static inline u32 a_add_ext(int sub, int setf, int sf, int rd, int rn, int rm, int opt, int amt) {
    return (u32) sf << 31 | (u32) sub << 30 | (u32) setf << 29 | 0x0B200000u | (u32) rm << 16 | (u32) opt << 13 | (u32) amt << 10 | (u32) rn << 5 | (u32) rd;
}
/* 論理 (シフト付き)。opc: 0=and 1=orr 2=eor 3=ands、n=1 で not (bic・orn・eon・bics)。sh: 3=ROR も可 */
static inline u32 a_logic_r(int opc, int n, int sf, int rd, int rn, int rm, int sh, int amt) {
    return (u32) sf << 31 | (u32) opc << 29 | 0x0A000000u | (u32) sh << 22 | (u32) n << 21 | (u32) rm << 16 | (u32) amt << 10 | (u32) rn << 5 | (u32) rd;
}
/* 繰り上がり付き: sub=0 で adc、1 で sbc */
static inline u32 a_adc(int sub, int setf, int sf, int rd, int rn, int rm) {
    return (u32) sf << 31 | (u32) sub << 30 | (u32) setf << 29 | 0x1A000000u | (u32) rm << 16 | (u32) rn << 5 | (u32) rd;
}
/* movz・movk・movn (hw は 16bit 単位の位置) */
static inline u32 a_movz(int sf, int rd, u32 imm16, int hw) { return (u32) sf << 31 | 0x52800000u | (u32) hw << 21 | (imm16 & 0xffff) << 5 | (u32) rd; }
static inline u32 a_movk(int sf, int rd, u32 imm16, int hw) { return (u32) sf << 31 | 0x72800000u | (u32) hw << 21 | (imm16 & 0xffff) << 5 | (u32) rd; }
static inline u32 a_movn(int sf, int rd, u32 imm16, int hw) { return (u32) sf << 31 | 0x12800000u | (u32) hw << 21 | (imm16 & 0xffff) << 5 | (u32) rd; }
/* シフト (レジスタで量)。op: 0=lsl 1=lsr 2=asr 3=ror */
static inline u32 a_shiftv(int op, int sf, int rd, int rn, int rm) {
    return (u32) sf << 31 | 0x1AC02000u | (u32) op << 10 | (u32) rm << 16 | (u32) rn << 5 | (u32) rd;
}
/* ビットの取り出し: opc 0=sbfm 1=bfm 2=ubfm */
static inline u32 a_bfm(int opc, int sf, int rd, int rn, int immr, int imms) {
    return (u32) sf << 31 | (u32) opc << 29 | 0x13000000u | (u32) sf << 22 | (u32) immr << 16 | (u32) imms << 10 | (u32) rn << 5 | (u32) rd;
}
static inline u32 a_lsl_i(int sf, int rd, int rn, int s) { int bits = sf ? 64 : 32; return a_bfm(2, sf, rd, rn, (bits - s) % bits, bits - 1 - s); }
static inline u32 a_lsr_i(int sf, int rd, int rn, int s) { return a_bfm(2, sf, rd, rn, s, sf ? 63 : 31); }
static inline u32 a_asr_i(int sf, int rd, int rn, int s) { return a_bfm(0, sf, rd, rn, s, sf ? 63 : 31); }
static inline u32 a_ubfx(int rd, int rn, int lsb, int w) { return a_bfm(2, 0, rd, rn, lsb, lsb + w - 1); }
static inline u32 a_sbfx(int rd, int rn, int lsb, int w) { return a_bfm(0, 0, rd, rn, lsb, lsb + w - 1); }
static inline u32 a_bfi(int sf, int rd, int rn, int lsb, int w) { int bits = sf ? 64 : 32; return a_bfm(1, sf, rd, rn, (bits - lsb) % bits, w - 1); }
static inline u32 a_bfxil(int sf, int rd, int rn, int lsb, int w) { return a_bfm(1, sf, rd, rn, lsb, lsb + w - 1); }
static inline u32 a_extr(int sf, int rd, int rn, int rm, int lsb) {
    return (u32) sf << 31 | 0x13800000u | (u32) sf << 22 | (u32) rm << 16 | (u32) lsb << 10 | (u32) rn << 5 | (u32) rd;
}
/* rd = ra + rn*rm (sub なら ra − rn*rm) */
static inline u32 a_madd(int sub, int sf, int rd, int rn, int rm, int ra) {
    return (u32) sf << 31 | 0x1B000000u | (u32) rm << 16 | (u32) sub << 15 | (u32) ra << 10 | (u32) rn << 5 | (u32) rd;
}
/* xd = xa + wn*wm (符号付き・符号なし) */
static inline u32 a_maddl(int uns, int rd, int rn, int rm, int ra) {
    return (uns ? 0x9BA00000u : 0x9B200000u) | (u32) rm << 16 | (u32) ra << 10 | (u32) rn << 5 | (u32) rd;
}
static inline u32 a_div(int sgn, int rd, int rn, int rm) { return (sgn ? 0x1AC00C00u : 0x1AC00800u) | (u32) rm << 16 | (u32) rn << 5 | (u32) rd; }
/* 1 つのレジスタ: op 0=rbit 1=rev16 2=rev 4=clz (32bit) */
static inline u32 a_dp1(int op, int rd, int rn) { return 0x5AC00000u | (u32) op << 10 | (u32) rn << 5 | (u32) rd; }
static inline u32 a_csel(int sf, int rd, int rn, int rm, int cond, int inc) {
    return (u32) sf << 31 | 0x1A800000u | (u32) rm << 16 | (u32) cond << 12 | (u32) inc << 10 | (u32) rn << 5 | (u32) rd;
}
/* 論理 (即値、ビットの並びの形) */
static inline u32 a_logic_i(int opc, int sf, int rd, int rn, int nbit, int immr, int imms) {
    return (u32) sf << 31 | (u32) opc << 29 | 0x12000000u | (u32) nbit << 22 | (u32) immr << 16 | (u32) imms << 10 | (u32) rn << 5 | (u32) rd;
}

/* 読み書き (符号なしの即値。imm はバイトで、大きさの倍数)。kind は下の LS_ */
enum { LS_STRB, LS_LDRB, LS_LDRSB, LS_STRH, LS_LDRH, LS_LDRSH, LS_STRW, LS_LDRW, LS_STRX, LS_LDRX,
       LS_STRS, LS_LDRS, LS_STRD, LS_LDRD, LS_STRQ, LS_LDRQ };
static inline u32 ls_base(int kind, int *scale) {
    switch (kind) {
        case LS_STRB: *scale = 0; return 0x39000000u;
        case LS_LDRB: *scale = 0; return 0x39400000u;
        case LS_LDRSB: *scale = 0; return 0x39C00000u;
        case LS_STRH: *scale = 1; return 0x79000000u;
        case LS_LDRH: *scale = 1; return 0x79400000u;
        case LS_LDRSH: *scale = 1; return 0x79C00000u;
        case LS_STRW: *scale = 2; return 0xB9000000u;
        case LS_LDRW: *scale = 2; return 0xB9400000u;
        case LS_STRX: *scale = 3; return 0xF9000000u;
        case LS_LDRX: *scale = 3; return 0xF9400000u;
        case LS_STRS: *scale = 2; return 0xBD000000u;
        case LS_LDRS: *scale = 2; return 0xBD400000u;
        case LS_STRD: *scale = 3; return 0xFD000000u;
        case LS_STRQ: *scale = 4; return 0x3D800000u;
        case LS_LDRQ: *scale = 4; return 0x3DC00000u;
        default: *scale = 3; return 0xFD400000u;
    }
}
/* 即値が使えるか */
static inline int ls_imm_ok(int kind, s32 imm) {
    int sc;
    ls_base(kind, &sc);
    return imm >= 0 && (imm & ((1 << sc) - 1)) == 0 && (imm >> sc) < 4096;
}
static inline u32 a_ls_i(int kind, int rt, int rn, u32 imm) {
    int sc;
    u32 b = ls_base(kind, &sc);
    return b | (imm >> sc) << 10 | (u32) rn << 5 | (u32) rt;
}
/* ずらさない即値 (−256〜255) */
static inline u32 a_ls_u(int kind, int rt, int rn, s32 imm) {
    int sc;
    u32 b = ls_base(kind, &sc) & ~0x01000000u; /* 符号なしの印を外す */
    return b | ((u32) imm & 0x1ff) << 12 | (u32) rn << 5 | (u32) rt;
}
/* 2 つずつ (32bit: sf=0、64bit: sf=1)。imm はバイト */
static inline u32 a_ldp(int load, int sf, int rt, int rt2, int rn, s32 imm) {
    u32 b = sf ? 0xA9000000u : 0x29000000u;
    int sc = sf ? 3 : 2;
    return b | (u32) load << 22 | ((u32) (imm >> sc) & 0x7f) << 15 | (u32) rt2 << 10 | (u32) rn << 5 | (u32) rt;
}
/* 排他の読み書き: size 0=b 1=h 2=w 3=x */
static inline u32 a_ldxr(int size, int rt, int rn) { return (u32) size << 30 | 0x085F7C00u | (u32) rn << 5 | (u32) rt; }
static inline u32 a_stxr(int size, int rs, int rt, int rn) { return (u32) size << 30 | 0x08007C00u | (u32) rs << 16 | (u32) rn << 5 | (u32) rt; }
static inline u32 a_ldxp_w(int rt, int rt2, int rn) { return 0x887F0000u | (u32) rt2 << 10 | (u32) rn << 5 | (u32) rt; }
static inline u32 a_stxp_w(int rs, int rt, int rt2, int rn) { return 0x88200000u | (u32) rs << 16 | (u32) rt2 << 10 | (u32) rn << 5 | (u32) rt; }
#define A_CLREX 0xD5033F5Fu
#define A_DMB_ISH 0xD5033BBFu
#define A_NOP 0xD503201Fu
static inline u32 a_b(s32 off) { return 0x14000000u | ((u32) (off >> 2) & 0x3ffffff); }
static inline u32 a_bl(s32 off) { return 0x94000000u | ((u32) (off >> 2) & 0x3ffffff); }
static inline u32 a_bcond(int cond, s32 off) { return 0x54000000u | ((u32) (off >> 2) & 0x7ffff) << 5 | (u32) cond; }
static inline u32 a_cbz(int nz, int sf, int rt, s32 off) { return (u32) sf << 31 | 0x34000000u | (u32) nz << 24 | ((u32) (off >> 2) & 0x7ffff) << 5 | (u32) rt; }
static inline u32 a_br(int rn) { return 0xD61F0000u | (u32) rn << 5; }
static inline u32 a_blr(int rn) { return 0xD63F0000u | (u32) rn << 5; }
static inline u32 a_mrs_nzcv(int rt) { return 0xD53B4200u | (u32) rt; }
static inline u32 a_msr_nzcv(int rt) { return 0xD51B4200u | (u32) rt; }

/* 浮動小数点 (dbl なら倍精度) */
static inline u32 a_fp2(int op, int dbl, int rd, int rn, int rm) { /* op: 0=fmul 1=fdiv 2=fadd 3=fsub 8=fnmul */
    return 0x1E200800u | (u32) dbl << 22 | (u32) rm << 16 | (u32) op << 12 | (u32) rn << 5 | (u32) rd;
}
static inline u32 a_fp1(int op, int dbl, int rd, int rn) { /* op: 0=fmov 1=fabs 2=fneg 3=fsqrt */
    return 0x1E204000u | (u32) dbl << 22 | (u32) op << 15 | (u32) rn << 5 | (u32) rd;
}
/* fmadd 系: o1,o0: 00 = ra+rn*rm、01 = ra−rn*rm、10 = −ra−rn*rm、11 = −ra+rn*rm */
static inline u32 a_fma(int o1, int o0, int dbl, int rd, int rn, int rm, int ra) {
    return 0x1F000000u | (u32) dbl << 22 | (u32) o1 << 21 | (u32) rm << 16 | (u32) o0 << 15 | (u32) ra << 10 | (u32) rn << 5 | (u32) rd;
}
static inline u32 a_fcmp(int dbl, int rn, int rm, int zero, int e) {
    return 0x1E202000u | (u32) dbl << 22 | (u32) rm << 16 | (u32) rn << 5 | (u32) (zero ? 8 : 0) | (u32) (e ? 16 : 0);
}
static inline u32 a_fcvt_sd(int to_dbl, int rd, int rn) { return to_dbl ? 0x1E22C000u | (u32) rn << 5 | (u32) rd : 0x1E624000u | (u32) rn << 5 | (u32) rd; }
/* 整数 (w) → 浮動小数点 */
static inline u32 a_scvtf(int uns, int dbl, int rd, int rn) { return 0x1E220000u | (u32) dbl << 22 | (u32) uns << 16 | (u32) rn << 5 | (u32) rd; }
/* 浮動小数点 → 整数 (w)、0 の方へ丸める */
static inline u32 a_fcvtz(int uns, int dbl, int rd, int rn) { return 0x1E380000u | (u32) dbl << 22 | (u32) uns << 16 | (u32) rn << 5 | (u32) rd; }

#endif
