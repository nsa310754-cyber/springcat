/*
 *  SPR64 code generator for TCC (Bionic Runner)
 *
 *  SPR64 は Bionic Runner 独自の CPU (命令セット)。命令の形は独自だが、呼び出し規約・データの形
 *  (型の大きさ・構造体の並び・va_list) は Android の arm64 (AAPCS64) とまったく同じにしてあり、
 *  SPR64 のプログラムは端末の bionic (libc) の関数をそのまま呼べる (sprvm がそのまま渡す)。
 *  命令の一覧は native/spr/SPR64.md。
 *
 *  この中の呼び出し規約の計算 (spr_pcs・spr_hfa) と、関数の入口・出口・可変長引数の組み立て方は、
 *  TCC の arm64-gen.c (Copyright (c) 2014-2015 Edmund Grimley Evans) を元にしている。
 *  元のファイルの条件: Copying and distribution of this file, with or without modification,
 *  are permitted in any medium without royalty provided the copyright notice and this notice are
 *  preserved.  This file is offered as-is, without any warranty.
 */

#ifdef TARGET_DEFS_ONLY

// 割り当てに使うレジスタ: r0-r17, r30, v0-v7  (r18 は命令の組み立て用に取っておく)
#define NB_REGS 27

#define TREG_R(x) (x) // x = 0..17
#define TREG_R30  18
#define TREG_F(x) (x + 19) // x = 0..7

#define RC_INT (1 << 0)
#define RC_FLOAT (1 << 1)
#define RC_R(x) (1 << (2 + (x))) // x = 0..17
#define RC_R30  (1 << 20)
#define RC_F(x) (1 << (21 + (x))) // x = 0..7

#define RC_IRET (RC_R(0))
#define RC_FRET (RC_F(0))

#define REG_IRET (TREG_R(0))
#define REG_FRET (TREG_F(0))

#define PTR_SIZE 8

#define LDOUBLE_SIZE 16
#define LDOUBLE_ALIGN 16

#define MAX_ALIGN 16

#define CHAR_IS_UNSIGNED

#define PROMOTE_RET
/******************************************************/
#else /* ! TARGET_DEFS_ONLY */
/******************************************************/
#define USING_GLOBALS
#include "tcc.h"
#include <assert.h>

/* bionic のヘッダは CPU ごとの部分を __aarch64__ で選ぶ。SPR64 は arm64 と同じデータの形なので、
   それをそのまま使う (インラインアセンブラは TCC の arm64 でも使えないので問題にならない) */
ST_DATA const char * const target_machine_defs =
    "__aarch64__\0"
    "__SPR64__\0"
    "__spr64__\0"
    ;

ST_DATA const int reg_classes[NB_REGS] = {
  RC_INT | RC_R(0),  RC_INT | RC_R(1),  RC_INT | RC_R(2),  RC_INT | RC_R(3),
  RC_INT | RC_R(4),  RC_INT | RC_R(5),  RC_INT | RC_R(6),  RC_INT | RC_R(7),
  RC_INT | RC_R(8),  RC_INT | RC_R(9),  RC_INT | RC_R(10), RC_INT | RC_R(11),
  RC_INT | RC_R(12), RC_INT | RC_R(13), RC_INT | RC_R(14), RC_INT | RC_R(15),
  RC_INT | RC_R(16), RC_INT | RC_R(17),
  RC_R30,
  RC_FLOAT | RC_F(0), RC_FLOAT | RC_F(1), RC_FLOAT | RC_F(2), RC_FLOAT | RC_F(3),
  RC_FLOAT | RC_F(4), RC_FLOAT | RC_F(5), RC_FLOAT | RC_F(6), RC_FLOAT | RC_F(7)
};

#define IS_FREG(x) ((x) >= TREG_F(0))

/* ---------------------------------------------------------------- 命令 */
enum {
    SPR_TRAP = 0x00, SPR_NOP = 0x01, SPR_B = 0x02, SPR_BL = 0x03, SPR_CB = 0x04,
    SPR_BR = 0x05, SPR_BLR = 0x06, SPR_RET = 0x07,
    SPR_ALU = 0x10, SPR_ADDI = 0x11, SPR_ADDIW = 0x12, SPR_SHI = 0x13, SPR_EXT = 0x14,
    SPR_LI = 0x15, SPR_LIW = 0x16, SPR_LIZ = 0x17, SPR_LI64 = 0x18,
    SPR_SETCC = 0x19, SPR_FSETCC = 0x1a,
    SPR_LDB = 0x20, SPR_LDBS = 0x21, SPR_LDH = 0x22, SPR_LDHS = 0x23,
    SPR_LDW = 0x24, SPR_LDWS = 0x25, SPR_LDD = 0x26,
    SPR_STB = 0x28, SPR_STH = 0x29, SPR_STW = 0x2a, SPR_STD = 0x2b,
    SPR_FLDS = 0x2c, SPR_FLDD = 0x2d, SPR_FLDQ = 0x2e,
    SPR_FSTS = 0x30, SPR_FSTD = 0x31, SPR_FSTQ = 0x32,
    SPR_FALU = 0x40, SPR_FMOV = 0x41, SPR_FCVT = 0x42, SPR_SCVTF = 0x43, SPR_FCVTZ = 0x44,
    SPR_VMOVX = 0x45,
    SPR_ADR = 0x50, SPR_LDPC = 0x51
};
enum { A_ADD, A_SUB, A_MUL, A_SDIV, A_UDIV, A_AND, A_OR, A_XOR, A_SHL, A_SHR, A_SAR, A_NEG, A_NOT };
enum { C_EQ = 0, C_NE = 1, C_HS = 2, C_LO = 3, C_HI = 8, C_LS = 9, C_GE = 10, C_LT = 11, C_GT = 12, C_LE = 13 };
enum { CB_Z64, CB_NZ64, CB_Z32, CB_NZ32, CB_LEZ32 };
enum { X_SXTB, X_SXTH, X_SXTW, X_UXTB, X_UXTH, X_UXTW, X_SXTB32, X_SXTH32 };

#define SP 31
#define AT 18   /* 命令の組み立て用 (割り当てない) */

static uint32_t intr(int r)
{
    assert(TREG_R(0) <= r && r <= TREG_R30);
    return r < TREG_R30 ? r : 30;
}

static uint32_t fltr(int r)
{
    assert(TREG_F(0) <= r && r <= TREG_F(7));
    return r - TREG_F(0);
}

ST_FUNC void o(unsigned int c)
{
    int ind1 = ind + 4;
    if (nocode_wanted)
        return;
    if (ind1 > cur_text_section->data_allocated)
        section_realloc(cur_text_section, ind1);
    write32le(cur_text_section->data + ind, c);
    ind = ind1;
}

static uint32_t enc_r(int op, int d, int n, int m, int f)
{
    return (uint32_t)op << 24 | (uint32_t)(d & 31) << 19 | (uint32_t)(n & 31) << 14 |
           (uint32_t)(m & 31) << 9 | (uint32_t)(f & 511);
}

static uint32_t enc_i(int op, int d, int n, int64_t imm)
{
    return (uint32_t)op << 24 | (uint32_t)(d & 31) << 19 | (uint32_t)(n & 31) << 14 |
           ((uint32_t)imm & 0x3fff);
}

static int fits14(int64_t v) { return v >= -8192 && v <= 8191; }

static void spr_r(int op, int d, int n, int m, int f) { o(enc_r(op, d, n, m, f)); }
static void spr_i(int op, int d, int n, int64_t imm) { o(enc_i(op, d, n, imm)); }
static void spr_alu(int fn, int l, int d, int n, int m) { spr_r(SPR_ALU, d, n, m, fn | (!l) << 5); }
static void spr_mov(int d, int n) { if (d != n) spr_i(SPR_ADDI, d, n, 0); }

static void spr_movimm(int r, uint64_t x)
{
    int64_t s = (int64_t)x;
    if (fits14(s))
        spr_i(SPR_LI, r, 0, s);
    else if (s == (int64_t)(int32_t)s) {
        spr_i(SPR_LIW, r, 0, 0);
        o((uint32_t)x);
    } else if (!(x >> 32)) {
        spr_i(SPR_LIZ, r, 0, 0);
        o((uint32_t)x);
    } else {
        spr_i(SPR_LI64, r, 0, 0);
        o((uint32_t)x);
        o((uint32_t)(x >> 32));
    }
}

/* d = n + imm (n が 31 なら sp)。大きいときは AT を使う */
static void spr_addi(int d, int n, int64_t imm)
{
    if (fits14(imm))
        spr_i(SPR_ADDI, d, n, imm);
    else {
        spr_movimm(AT, imm);
        spr_alu(A_ADD, 1, d, n, AT);
    }
}

/* [n + off] を読み書きする命令。オフセットが大きいときは AT に場所を作る */
static void spr_mem(int op, int d, int n, int64_t off)
{
    if (fits14(off))
        spr_i(op, d, n, off);
    else {
        spr_movimm(AT, off);
        spr_alu(A_ADD, 1, AT, n, AT);
        spr_i(op, d, AT, 0);
    }
}

static void spr_ldrx(int sg, int sz, int dst, int bas, int64_t off)
{
    static const int u[4] = {SPR_LDB, SPR_LDH, SPR_LDW, SPR_LDD};
    static const int s[4] = {SPR_LDBS, SPR_LDHS, SPR_LDW, SPR_LDD};
    if (sz >= 2)
        sg = 0;
    spr_mem(sg ? s[sz] : u[sz], dst, bas, off);
}

static void spr_strx(int sz, int dst, int bas, int64_t off)
{
    static const int st[4] = {SPR_STB, SPR_STH, SPR_STW, SPR_STD};
    spr_mem(st[sz], dst, bas, off);
}

/* sz: 2 = float, 3 = double, 4 = long double (16 バイト) */
static void spr_ldrv(int sz, int dst, int bas, int64_t off)
{
    spr_mem(sz == 2 ? SPR_FLDS : sz == 3 ? SPR_FLDD : SPR_FLDQ, dst, bas, off);
}

static void spr_strv(int sz, int dst, int bas, int64_t off)
{
    spr_mem(sz == 2 ? SPR_FSTS : sz == 3 ? SPR_FSTD : SPR_FSTQ, dst, bas, off);
}

/* 大きさ (バイト) から FLD/FST の sz */
static int vsz(int bytes) { return bytes == 4 ? 2 : bytes == 8 ? 3 : 4; }

// Patch all branches in list pointed to by t to branch to a:
ST_FUNC void gsym_addr(int t_, int a_)
{
    uint32_t t = t_;
    uint32_t a = a_;
    while (t) {
        unsigned char *ptr = cur_text_section->data + t;
        uint32_t next = read32le(ptr);
        int32_t diff = (int32_t)(a - t);
        if (diff < -(1 << 25) || diff >= (1 << 25))
            tcc_error("branch out of range");
        write32le(ptr, diff == 4 ? enc_r(SPR_NOP, 0, 0, 0, 0)
                                 : (uint32_t)SPR_B << 24 | ((uint32_t)(diff >> 2) & 0xffffff));
        t = next;
    }
}

static int spr_type_size(int t)
{
    switch (t & VT_BTYPE) {
    case VT_BYTE: return 0;
    case VT_SHORT: return 1;
    case VT_INT: return 2;
    case VT_LLONG: return 3;
    case VT_PTR: return 3;
    case VT_FUNC: return 3;
    case VT_STRUCT: return 3;
    case VT_FLOAT: return 2;
    case VT_DOUBLE: return 3;
    case VT_LDOUBLE: return 4;
    case VT_BOOL: return 0;
    }
    assert(0);
    return 0;
}

static void spr_spoff(int reg, int64_t off)
{
    spr_addi(reg, SP, off);
}

/* 構造体 (size バイト) を reg の指す場所から reg (と reg+1) に読む。r30 を途中で使う */
static void spr_ldrs(int reg, int size)
{
    switch (size) {
    default: assert(0); break;
    case 0: break;
    case 1: spr_ldrx(0, 0, reg, reg, 0); break;
    case 2: spr_ldrx(0, 1, reg, reg, 0); break;
    case 3:
        spr_ldrx(0, 1, 30, reg, 0);
        spr_ldrx(0, 0, reg, reg, 2);
        spr_r(SPR_SHI, reg, reg, 0, 16);
        spr_alu(A_OR, 1, reg, 30, reg);
        break;
    case 4: spr_ldrx(0, 2, reg, reg, 0); break;
    case 5:
        spr_ldrx(0, 2, 30, reg, 0);
        spr_ldrx(0, 0, reg, reg, 4);
        spr_r(SPR_SHI, reg, reg, 0, 32);
        spr_alu(A_OR, 1, reg, 30, reg);
        break;
    case 6:
        spr_ldrx(0, 2, 30, reg, 0);
        spr_ldrx(0, 1, reg, reg, 4);
        spr_r(SPR_SHI, reg, reg, 0, 32);
        spr_alu(A_OR, 1, reg, 30, reg);
        break;
    case 7:
        spr_ldrx(0, 2, 30, reg, 0);
        spr_ldrx(0, 2, reg, reg, 3);
        spr_r(SPR_SHI, reg, reg, 0, 8 | 1 << 6 | 1 << 8); // 32bit で右へ 8
        spr_r(SPR_SHI, reg, reg, 0, 32);
        spr_alu(A_OR, 1, reg, 30, reg);
        break;
    case 8: spr_ldrx(0, 3, reg, reg, 0); break;
    case 9:
        spr_ldrx(0, 0, reg + 1, reg, 8);
        spr_ldrx(0, 3, reg, reg, 0);
        break;
    case 10:
        spr_ldrx(0, 1, reg + 1, reg, 8);
        spr_ldrx(0, 3, reg, reg, 0);
        break;
    case 11:
        spr_ldrx(0, 2, reg + 1, reg, 7);
        spr_r(SPR_SHI, reg + 1, reg + 1, 0, 8 | 1 << 6 | 1 << 8);
        spr_ldrx(0, 3, reg, reg, 0);
        break;
    case 12:
        spr_ldrx(0, 2, reg + 1, reg, 8);
        spr_ldrx(0, 3, reg, reg, 0);
        break;
    case 13:
        spr_ldrx(0, 3, reg + 1, reg, 5);
        spr_r(SPR_SHI, reg + 1, reg + 1, 0, 24 | 1 << 6);
        spr_ldrx(0, 3, reg, reg, 0);
        break;
    case 14:
        spr_ldrx(0, 3, reg + 1, reg, 6);
        spr_r(SPR_SHI, reg + 1, reg + 1, 0, 16 | 1 << 6);
        spr_ldrx(0, 3, reg, reg, 0);
        break;
    case 15:
        spr_ldrx(0, 3, reg + 1, reg, 7);
        spr_r(SPR_SHI, reg + 1, reg + 1, 0, 8 | 1 << 6);
        spr_ldrx(0, 3, reg, reg, 0);
        break;
    case 16:
        spr_ldrx(0, 3, reg + 1, reg, 8);
        spr_ldrx(0, 3, reg, reg, 0);
        break;
    }
}

/* r = &sym + addend (GOT から読む) */
static void spr_sym(int r, Sym *sym, int64_t addend)
{
    spr_i(SPR_LDPC, r, 0, 0);
    greloca(cur_text_section, sym, ind, R_AARCH64_ADR_GOT_PAGE, 0);
    o(0);
    if (addend)
        spr_addi(r, r, addend);
}

static void spr_load_cmp(int r, SValue *sv);

ST_FUNC void load(int r, SValue *sv)
{
    int svtt = sv->type.t;
    int svr = sv->r & ~(VT_BOUNDED | VT_NONCONST);
    int svrv = svr & VT_VALMASK;
    uint64_t svcul = (uint32_t)sv->c.i;
    svcul = svcul >> 31 & 1 ? svcul - ((uint64_t)1 << 32) : svcul;

    if (svr == (VT_LOCAL | VT_LVAL)) {
        if (IS_FREG(r))
            spr_ldrv(spr_type_size(svtt), fltr(r), 29, svcul);
        else
            spr_ldrx(!(svtt & VT_UNSIGNED), spr_type_size(svtt), intr(r), 29, svcul);
        return;
    }

    if (svr == (VT_CONST | VT_LVAL)) {
        if (sv->sym)
            spr_sym(30, sv->sym, 0);
        else
            spr_movimm(30, 0);
        if (IS_FREG(r))
            spr_ldrv(spr_type_size(svtt), fltr(r), 30, sv->c.i);
        else
            spr_ldrx(!(svtt & VT_UNSIGNED), spr_type_size(svtt), intr(r), 30, sv->c.i);
        return;
    }

    if ((svr & ~VT_VALMASK) == VT_LVAL && svrv < VT_CONST) {
        if ((svtt & VT_BTYPE) != VT_VOID) {
            if (IS_FREG(r))
                spr_ldrv(spr_type_size(svtt), fltr(r), intr(svrv), 0);
            else
                spr_ldrx(!(svtt & VT_UNSIGNED), spr_type_size(svtt), intr(r), intr(svrv), 0);
        }
        return;
    }

    if (svr == (VT_CONST | VT_LVAL | VT_SYM)) {
        spr_sym(30, sv->sym, 0);
        if (IS_FREG(r))
            spr_ldrv(spr_type_size(svtt), fltr(r), 30, svcul);
        else
            spr_ldrx(!(svtt & VT_UNSIGNED), spr_type_size(svtt), intr(r), 30, svcul);
        return;
    }

    if (svr == (VT_CONST | VT_SYM)) {
        spr_sym(intr(r), sv->sym, svcul);
        return;
    }

    if (svr == VT_CONST) {
        if ((svtt & VT_BTYPE) != VT_VOID)
            spr_movimm(intr(r), spr_type_size(svtt) == 3 ? sv->c.i : (uint32_t)svcul);
        return;
    }

    if (svr < VT_CONST) {
        if (IS_FREG(r) && IS_FREG(svr))
            spr_r(SPR_FMOV, fltr(r), fltr(svr), 0, 0);
        else if (!IS_FREG(r) && !IS_FREG(svr))
            spr_mov(intr(r), intr(svr));
        else
            assert(0);
        return;
    }

    if (svr == VT_LOCAL) {
        spr_addi(intr(r), 29, (int64_t)svcul);
        return;
    }

    if (svr == VT_JMP || svr == VT_JMPI) {
        int t = (svr == VT_JMPI);
        spr_movimm(intr(r), t);
        o((uint32_t)SPR_B << 24 | 2); // 次の 1 つを飛ばす
        gsym(svcul);
        spr_movimm(intr(r), t ^ 1);
        return;
    }

    if (svr == (VT_LLOCAL | VT_LVAL)) {
        spr_ldrx(0, 3, 30, 29, svcul);
        if (IS_FREG(r))
            spr_ldrv(spr_type_size(svtt), fltr(r), 30, 0);
        else
            spr_ldrx(!(svtt & VT_UNSIGNED), spr_type_size(svtt), intr(r), 30, 0);
        return;
    }

    if (svr == VT_CMP) {
        spr_load_cmp(r, sv);
        return;
    }

    printf("load(%x, (%x, %x, %lx))\n", r, svtt, sv->r, (long)svcul);
    assert(0);
}

ST_FUNC void store(int r, SValue *sv)
{
    int svtt = sv->type.t;
    int svr = sv->r & ~VT_BOUNDED;
    int svrv = svr & VT_VALMASK;
    uint64_t svcul = (uint32_t)sv->c.i;
    svcul = svcul >> 31 & 1 ? svcul - ((uint64_t)1 << 32) : svcul;

    if (svr == (VT_LOCAL | VT_LVAL)) {
        if (IS_FREG(r))
            spr_strv(spr_type_size(svtt), fltr(r), 29, svcul);
        else
            spr_strx(spr_type_size(svtt), intr(r), 29, svcul);
        return;
    }

    if (svr == (VT_CONST | VT_LVAL)) {
        if (sv->sym)
            spr_sym(30, sv->sym, 0);
        else
            spr_movimm(30, 0);
        if (IS_FREG(r))
            spr_strv(spr_type_size(svtt), fltr(r), 30, sv->c.i);
        else
            spr_strx(spr_type_size(svtt), intr(r), 30, sv->c.i);
        return;
    }

    if ((svr & ~VT_VALMASK) == VT_LVAL && svrv < VT_CONST) {
        if (IS_FREG(r))
            spr_strv(spr_type_size(svtt), fltr(r), intr(svrv), 0);
        else
            spr_strx(spr_type_size(svtt), intr(r), intr(svrv), 0);
        return;
    }

    if (svr == (VT_CONST | VT_LVAL | VT_SYM)) {
        spr_sym(30, sv->sym, 0);
        if (IS_FREG(r))
            spr_strv(spr_type_size(svtt), fltr(r), 30, svcul);
        else
            spr_strx(spr_type_size(svtt), intr(r), 30, svcul);
        return;
    }

    printf("store(%x, (%x, %x, %lx))\n", r, svtt, sv->r, (long)svcul);
    assert(0);
}

static void spr_gen_bl_or_b(int b)
{
    if ((vtop->r & (VT_VALMASK | VT_LVAL)) == VT_CONST && (vtop->r & VT_SYM)) {
        greloca(cur_text_section, vtop->sym, ind,
                b ? R_AARCH64_JUMP26 : R_AARCH64_CALL26, 0);
        o((uint32_t)(b ? SPR_B : SPR_BL) << 24);
    }
    else
        spr_r(b ? SPR_BR : SPR_BLR, 0, intr(gv(RC_R30)), 0, 0);
}

/* ------------------------------------------- 呼び出し規約 (AAPCS64 と同じ) */
static int spr_hfa_aux(CType *type, int *fsize, int num)
{
    if (is_float(type->t)) {
        int a, n = type_size(type, &a);
        if (num >= 4 || (*fsize && *fsize != n))
            return -1;
        *fsize = n;
        return num + 1;
    }
    else if ((type->t & VT_BTYPE) == VT_STRUCT) {
        int is_struct = 0;
        Sym *field;
        for (field = type->ref->next; field; field = field->next)
            if (field->c) {
                is_struct = 1;
                break;
            }
        if (is_struct) {
            int num0 = num;
            for (field = type->ref->next; field; field = field->next) {
                if (field->c != (num - num0) * *fsize)
                    return -1;
                num = spr_hfa_aux(&field->type, fsize, num);
                if (num == -1)
                    return -1;
            }
            if (type->ref->c != (num - num0) * *fsize)
                return -1;
            return num;
        }
        else {
            int num0 = num;
            for (field = type->ref->next; field; field = field->next) {
                int num1 = spr_hfa_aux(&field->type, fsize, num0);
                if (num1 == -1)
                    return -1;
                num = num1 < num ? num : num1;
            }
            if (type->ref->c != (num - num0) * *fsize)
                return -1;
            return num;
        }
    }
    else if ((type->t & VT_ARRAY) && ((type->t & VT_BTYPE) != VT_PTR)) {
        int num1;
        if (!type->ref->c)
            return num;
        num1 = spr_hfa_aux(&type->ref->type, fsize, num);
        if (num1 == -1 || (num1 != num && type->ref->c > 4))
            return -1;
        num1 = num + type->ref->c * (num1 - num);
        if (num1 > 4)
            return -1;
        return num1;
    }
    return -1;
}

static int spr_hfa(CType *type, unsigned *fsize)
{
    if ((type->t & VT_BTYPE) == VT_STRUCT ||
        ((type->t & VT_ARRAY) && ((type->t & VT_BTYPE) != VT_PTR))) {
        int sz = 0;
        int n = spr_hfa_aux(type, &sz, 0);
        if (0 < n && n <= 4) {
            if (fsize)
                *fsize = sz;
            return n;
        }
    }
    return 0;
}

static unsigned long spr_pcs_aux(int variadic, int n, CType **type, unsigned long *a)
{
    int nx = 0;
    int nv = 0;
    unsigned long ns = 32;
    int i;

    for (i = 0; i < n; i++) {
        int hfa = spr_hfa(type[i], 0);
        int size, align;

        if ((type[i]->t & VT_ARRAY) ||
            (type[i]->t & VT_BTYPE) == VT_FUNC)
            size = align = 8;
        else
            size = type_size(type[i], &align);

        if (hfa)
            ;
        else if (size > 16) {
            if (nx < 8)
                a[i] = nx++ << 1 | 1;
            else {
                ns = (ns + 7) & ~7;
                a[i] = ns | 1;
                ns += 8;
            }
            continue;
        }
        else if ((type[i]->t & VT_BTYPE) == VT_STRUCT)
            size = (size + 7) & ~7;

        if (is_float(type[i]->t) && nv < 8) {
            a[i] = 16 + (nv++ << 1);
            continue;
        }

        if (hfa && nv + hfa <= 8) {
            a[i] = 16 + (nv << 1);
            nv += hfa;
            continue;
        }

        if (hfa) {
            nv = 8;
            size = (size + 7) & ~7;
        }

        if (hfa || (type[i]->t & VT_BTYPE) == VT_LDOUBLE) {
            ns = (ns + 7) & ~7;
            ns = (ns + align - 1) & -align;
        }

        if ((type[i]->t & VT_BTYPE) == VT_FLOAT)
            size = 8;

        if (hfa || is_float(type[i]->t)) {
            a[i] = ns;
            ns += size;
            continue;
        }

        if ((type[i]->t & VT_BTYPE) != VT_STRUCT && size <= 8 && nx < 8) {
            a[i] = nx++ << 1;
            continue;
        }

        if (align == 16)
            nx = (nx + 1) & ~1;

        if ((type[i]->t & VT_BTYPE) != VT_STRUCT && size == 16 && nx < 7) {
            a[i] = nx << 1;
            nx += 2;
            continue;
        }

        if ((type[i]->t & VT_BTYPE) == VT_STRUCT && size <= (8 - nx) * 8) {
            a[i] = nx << 1;
            nx += (size + 7) >> 3;
            continue;
        }

        nx = 8;

        ns = (ns + 7) & ~7;
        ns = (ns + align - 1) & -align;

        if ((type[i]->t & VT_BTYPE) == VT_STRUCT) {
            a[i] = ns;
            ns += size;
            continue;
        }

        if (size < 8)
            size = 8;

        a[i] = ns;
        ns += size;
    }

    return ns - 32;
}

static unsigned long spr_pcs(int variadic, int n, CType **type, unsigned long *a)
{
    unsigned long stack;

    if ((type[0]->t & VT_BTYPE) == VT_VOID)
        a[0] = -1;
    else {
        spr_pcs_aux(0, 1, type, a);
        assert(a[0] == 0 || a[0] == 1 || a[0] == 16);
    }

    stack = spr_pcs_aux(variadic, n, type + 1, a + 1);
    return stack;
}

static int n_func_args(CType *type)
{
    int n_args = 0;
    Sym *arg;

    for (arg = type->ref->next; arg; arg = arg->next)
        n_args++;
    return n_args;
}

ST_FUNC void gfunc_call(int nb_args)
{
    CType *return_type;
    CType **t;
    unsigned long *a, *a1;
    unsigned long stack;
    int i;
    int variadic = (vtop[-nb_args].type.ref->f.func_type == FUNC_ELLIPSIS);
    int var_nb_arg = n_func_args(&vtop[-nb_args].type);

    return_type = &vtop[-nb_args].type.ref->type;
    if ((return_type->t & VT_BTYPE) == VT_STRUCT)
        --nb_args;

    t = tcc_malloc((nb_args + 1) * sizeof(*t));
    a = tcc_malloc((nb_args + 1) * sizeof(*a));
    a1 = tcc_malloc((nb_args + 1) * sizeof(*a1));

    t[0] = return_type;
    for (i = 0; i < nb_args; i++)
        t[nb_args - i] = &vtop[-i].type;

    stack = spr_pcs(variadic ? var_nb_arg : 0, nb_args, t, a);

    for (i = nb_args; i; i--)
        if (a[i] & 1) {
            SValue *arg = &vtop[i - nb_args];
            int align, size = type_size(&arg->type, &align);
            assert((arg->type.t & VT_BTYPE) == VT_STRUCT);
            stack = (stack + align - 1) & -align;
            a1[i] = stack;
            stack += size;
        }

    stack = (stack + 15) >> 4 << 4;

    if ((vtop->r & VT_VALMASK) == VT_CMP)
      gv(RC_INT);

    if (stack >= 0x1000000)
        tcc_error("stack size too big %lu", stack);
    if (stack)
        spr_addi(SP, SP, -(int64_t)stack);

    // First pass: set all values on stack
    for (i = nb_args; i; i--) {
        vpushv(vtop - nb_args + i);

        if (a[i] & 1) {
            int r = get_reg(RC_INT);
            spr_spoff(intr(r), a1[i]);
            vset(&vtop->type, r | VT_LVAL, 0);
            vswap();
            vstore();
            if (a[i] >= 32) {
                r = get_reg(RC_INT);
                spr_spoff(intr(r), a1[i]);
                spr_strx(3, intr(r), SP, (a[i] - 32) >> 1 << 1);
            }
        }
        else if (a[i] >= 32) {
            if ((vtop->type.t & VT_BTYPE) == VT_STRUCT) {
                int r = get_reg(RC_INT);
                spr_spoff(intr(r), a[i] - 32);
                vset(&vtop->type, r | VT_LVAL, 0);
                vswap();
                vstore();
            }
            else if (is_float(vtop->type.t)) {
                gv(RC_FLOAT);
                spr_strv(spr_type_size(vtop[0].type.t), fltr(vtop[0].r), SP, a[i] - 32);
            }
            else {
                gv(RC_INT);
                spr_strx(3, intr(vtop[0].r), SP, a[i] - 32);
            }
        }

        --vtop;
    }

    // Second pass: assign values to registers
    for (i = nb_args; i; i--, vtop--) {
        if (a[i] < 16 && !(a[i] & 1)) {
            if ((vtop->type.t & VT_BTYPE) == VT_STRUCT) {
                int align, size = type_size(&vtop->type, &align);
                if (size) {
                    vtop->type.t = VT_PTR;
                    gaddrof();
                    gv(RC_R(a[i] / 2));
                    spr_ldrs(a[i] / 2, size);
                }
            }
            else
                gv(RC_R(a[i] / 2));
        }
        else if (a[i] < 16)
            spr_spoff(a[i] / 2, a1[i]);
        else if (a[i] < 32) {
            if ((vtop->type.t & VT_BTYPE) == VT_STRUCT) {
                uint32_t j, sz, n = spr_hfa(&vtop->type, &sz);
                vtop->type.t = VT_PTR;
                gaddrof();
                gv(RC_R30);
                for (j = 0; j < n; j++)
                    spr_ldrv(vsz(sz), a[i] / 2 - 8 + j, 30, j * sz);
            }
            else
                gv(RC_F(a[i] / 2 - 8));
        }
    }

    if ((return_type->t & VT_BTYPE) == VT_STRUCT) {
        if (a[0] == 1) {
            gv(RC_R(8));
            --vtop;
        }
        else
            vswap();
    }

    save_regs(0);
    spr_gen_bl_or_b(0);
    --vtop;
    if (stack)
        spr_addi(SP, SP, stack);

    {
        int rt = return_type->t;
        int bt = rt & VT_BTYPE;
        if (bt == VT_STRUCT && !(a[0] & 1)) {
            gv(RC_R(8));
            --vtop;
            if (a[0] == 0) {
                int align, size = type_size(return_type, &align);
                assert(size <= 16);
                if (size > 8) {
                    spr_strx(3, 0, 8, 0);
                    spr_strx(3, 1, 8, 8);
                }
                else if (size)
                    spr_strx(size > 4 ? 3 : size > 2 ? 2 : size > 1, 0, 8, 0);
            }
            else if (a[0] == 16) {
                uint32_t j, sz, n = spr_hfa(return_type, &sz);
                for (j = 0; j < n; j++)
                    spr_strv(vsz(sz), j, 8, j * sz);
            }
        }
    }

    tcc_free(a1);
    tcc_free(a);
    tcc_free(t);
}

static unsigned long spr_func_va_list_stack;
static int spr_func_va_list_gr_offs;
static int spr_func_va_list_vr_offs;
static int spr_func_sub_sp_offset;

ST_FUNC void gfunc_prolog(Sym *func_sym)
{
    CType *func_type = &func_sym->type;
    int n = 0;
    int i = 0;
    Sym *sym;
    CType **t;
    unsigned long *a;
    int use_x8 = 0;
    int last_int = 0;
    int last_float = 0;
    int variadic = func_sym->type.ref->f.func_type == FUNC_ELLIPSIS;
    int var_nb_arg = n_func_args(&func_sym->type);

    func_vc = 144; // offset of where x8 is stored

    for (sym = func_type->ref; sym; sym = sym->next)
        ++n;
    t = n ? tcc_malloc(n * sizeof(*t)) : NULL;
    a = n ? tcc_malloc(n * sizeof(*a)) : NULL;

    for (sym = func_type->ref; sym; sym = sym->next)
        t[i++] = &sym->type;

    spr_func_va_list_stack = spr_pcs(variadic ? var_nb_arg : 0, n - 1, t, a);

    if (variadic) {
        use_x8 = 1;
        last_int = 4;
        last_float = 4;
    }
    if (a && a[0] == 1)
        use_x8 = 1;
    for (i = 1, sym = func_type->ref->next; sym; i++, sym = sym->next) {
        if (a[i] < 16) {
            int last, align, size = type_size(&sym->type, &align);
            last = a[i] / 4 + 1 + (size - 1) / 8;
            last_int = last > last_int ? last : last_int;
        }
        else if (a[i] < 32) {
            int last, hfa = spr_hfa(&sym->type, 0);
            last = a[i] / 4 - 3 + (hfa ? hfa - 1 : 0);
            last_float = last > last_float ? last : last_float;
        }
    }

    last_int = last_int > 4 ? 4 : last_int;
    last_float = last_float > 4 ? 4 : last_float;

    // 224 バイトの枠: [0] r29 [8] r30 [16..144) v0-v7 [144] r8 [160..224) r0-r7
    spr_addi(SP, SP, -224);
    spr_strx(3, 29, SP, 0);
    spr_strx(3, 30, SP, 8);
    for (i = 0; i < last_float; i++) {
        spr_strv(4, 2 * i, SP, 16 + 32 * i);
        spr_strv(4, 2 * i + 1, SP, 32 + 32 * i);
    }
    if (use_x8) {
        spr_strx(3, 8, SP, 144);
        spr_strx(3, 8, SP, 152);
    }
    for (i = 0; i < last_int; i++) {
        spr_strx(3, 2 * i, SP, 160 + 16 * i);
        spr_strx(3, 2 * i + 1, SP, 168 + 16 * i);
    }

    spr_func_va_list_gr_offs = -64;
    spr_func_va_list_vr_offs = -128;

    for (i = 1, sym = func_type->ref->next; sym; i++, sym = sym->next) {
        int off = (a[i] < 16 ? 160 + a[i] / 2 * 8 :
                   a[i] < 32 ? 16 + (a[i] - 16) / 2 * 16 :
                   224 + ((a[i] - 32) >> 1 << 1));
        sym_push(sym->v & ~SYM_FIELD, &sym->type,
                 (a[i] & 1 ? VT_LLOCAL : VT_LOCAL) | VT_LVAL,
                 off);

        if (a[i] < 16) {
            int align, size = type_size(&sym->type, &align);
            spr_func_va_list_gr_offs = (a[i] / 2 - 7 +
                                        (!(a[i] & 1) && size > 8)) * 8;
        }
        else if (a[i] < 32) {
            uint32_t hfa = spr_hfa(&sym->type, 0);
            spr_func_va_list_vr_offs = (a[i] / 2 - 16 +
                                        (hfa ? hfa : 1)) * 16;
        }

        // HFAs of float and double need to be written differently:
        if (16 <= a[i] && a[i] < 32 && (sym->type.t & VT_BTYPE) == VT_STRUCT) {
            uint32_t j, sz, k = spr_hfa(&sym->type, &sz);
            if (sz < 16)
                for (j = 0; j < k; j++)
                    spr_strv(vsz(sz), (a[i] - 16) / 2 + j, SP, off + j * sz);
        }
    }

    tcc_free(a);
    tcc_free(t);

    spr_mov(29, SP);
    spr_func_sub_sp_offset = ind;
    // gfunc_epilog で、枠の大きさだけ sp を下げる命令に置き換える
    o(enc_r(SPR_NOP, 0, 0, 0, 0));
    o(enc_r(SPR_NOP, 0, 0, 0, 0));
    o(enc_r(SPR_NOP, 0, 0, 0, 0));
    loc = 0;
}

ST_FUNC void gen_va_start(void)
{
    int r;
    --vtop;
    gaddrof();
    r = intr(gv(RC_INT));

    spr_addi(30, 29, spr_func_va_list_stack + 224);
    spr_strx(3, 30, r, 0);               // __stack

    if (spr_func_va_list_gr_offs) {
        spr_addi(30, 29, 224);
        spr_strx(3, 30, r, 8);           // __gr_top
    }

    if (spr_func_va_list_vr_offs) {
        spr_addi(30, 29, 144);
        spr_strx(3, 30, r, 16);          // __vr_top
    }

    spr_movimm(30, spr_func_va_list_gr_offs);
    spr_strx(2, 30, r, 24);              // __gr_offs

    spr_movimm(30, spr_func_va_list_vr_offs);
    spr_strx(2, 30, r, 28);              // __vr_offs

    --vtop;
}

/* 位置 at の分岐 (B か CB) の飛び先を、今の位置にする */
static void spr_patch_here(int at)
{
    uint32_t w = read32le(cur_text_section->data + at);
    int32_t words = (ind - at) >> 2;
    if ((w >> 24) == SPR_B)
        w = (uint32_t)SPR_B << 24 | ((uint32_t)words & 0xffffff);
    else
        w = (w & ~(uint32_t)0x3fff) | ((uint32_t)words & 0x3fff);
    write32le(cur_text_section->data + at, w);
}

ST_FUNC void gen_va_arg(CType *t)
{
    int align, size = type_size(t, &align);
    unsigned fsize, hfa = spr_hfa(t, &fsize);
    uint32_t r0, r1;
    int b1, b2;

    if (is_float(t->t)) {
        hfa = 1;
        fsize = size;
    }

    gaddrof();
    r0 = intr(gv(RC_INT));
    r1 = get_reg(RC_INT);
    vtop[0].r = r1 | VT_LVAL;
    r1 = intr(r1);

    if (!hfa) {
        uint32_t n = size > 16 ? 8 : (size + 7) & -8;
        spr_ldrx(0, 2, 30, r0, 24);              // w30 = __gr_offs
        if (align == 16) {
            spr_i(SPR_ADDIW, 30, 30, 15);
            spr_movimm(AT, -16);
            spr_alu(A_AND, 0, 30, 30, AT);
        }
        spr_i(SPR_ADDIW, r1, 30, n);
        b1 = ind; spr_i(SPR_CB, r1, CB_LEZ32, 0);  // 0 以下ならレジスタの領域にある
        spr_ldrx(0, 3, r1, r0, 0);               // __stack
        spr_addi(30, r1, n);
        spr_strx(3, 30, r0, 0);
        b2 = ind; o((uint32_t)SPR_B << 24);
        spr_patch_here(b1);
        spr_strx(2, r1, r0, 24);                 // __gr_offs
        spr_ldrx(0, 3, r1, r0, 8);               // __gr_top
        spr_r(SPR_EXT, 30, 30, 0, X_SXTW);
        spr_alu(A_ADD, 1, r1, r1, 30);
        spr_patch_here(b2);
        if (size > 16)
            spr_ldrx(0, 3, r1, r1, 0);
    }
    else {
        uint32_t ssz = (size + 7) & -(uint32_t)8;
        uint32_t rsz = hfa << 4;
        spr_ldrx(0, 2, 30, r0, 28);              // w30 = __vr_offs
        spr_i(SPR_ADDIW, r1, 30, rsz);
        b1 = ind; spr_i(SPR_CB, r1, CB_LEZ32, 0);
        spr_ldrx(0, 3, r1, r0, 0);               // __stack
        if (fsize == 16) {
            spr_addi(r1, r1, 15);
            spr_movimm(AT, -16);
            spr_alu(A_AND, 1, r1, r1, AT);
        }
        spr_addi(30, r1, ssz);
        spr_strx(3, 30, r0, 0);
        b2 = ind; o((uint32_t)SPR_B << 24);
        spr_patch_here(b1);
        spr_strx(2, r1, r0, 28);                 // __vr_offs
        spr_ldrx(0, 3, r1, r0, 16);              // __vr_top
        spr_r(SPR_EXT, 30, 30, 0, X_SXTW);
        if (hfa == 1 || fsize == 16)
            spr_alu(A_ADD, 1, r1, r1, 30);
        else {
            // レジスタの領域では 1 つずつ 16 バイトおきなので、詰めた形に並べ直す
            uint32_t j;
            loc = (loc - size) & -(uint32_t)align;
            spr_alu(A_ADD, 1, 30, r1, 30);
            spr_addi(r1, 29, loc);
            for (j = 0; j < hfa; j++) {
                spr_ldrx(0, fsize == 8 ? 3 : 2, AT, 30, j * 16);
                spr_strx(fsize == 8 ? 3 : 2, AT, r1, j * fsize);
            }
        }
        spr_patch_here(b2);
    }
}

ST_FUNC int gfunc_sret(CType *vt, int variadic, CType *ret,
                       int *align, int *regsize)
{
    return 0;
}

ST_FUNC void gfunc_return(CType *func_type)
{
    CType *t = func_type;
    unsigned long a;

    spr_pcs(0, 0, &t, &a);
    switch (a) {
    case -1:
        break;
    case 0:
        if ((func_type->t & VT_BTYPE) == VT_STRUCT) {
            int align, size = type_size(func_type, &align);
            gaddrof();
            gv(RC_R(0));
            spr_ldrs(0, size);
        }
        else
            gv(RC_IRET);
        break;
    case 1: {
        CType type = *func_type;
        mk_pointer(&type);
        vset(&type, VT_LOCAL | VT_LVAL, func_vc);
        indir();
        vswap();
        vstore();
        break;
    }
    case 16:
        if ((func_type->t & VT_BTYPE) == VT_STRUCT) {
          uint32_t j, sz, n = spr_hfa(&vtop->type, &sz);
          gaddrof();
          gv(RC_R(0));
          for (j = 0; j < n; j++)
              spr_ldrv(vsz(sz), j, 0, j * sz);
        }
        else
            gv(RC_FRET);
        break;
    default:
      assert(0);
    }
    vtop--;
}

ST_FUNC void gfunc_epilog(void)
{
    if (loc) {
        unsigned char *ptr = cur_text_section->data + spr_func_sub_sp_offset;
        int64_t diff = (-loc + 15) & ~15;
        if (fits14(-diff))
            write32le(ptr, enc_i(SPR_ADDI, SP, SP, -diff));
        else {
            write32le(ptr, enc_i(SPR_LIW, AT, 0, 0));
            write32le(ptr + 4, (uint32_t)diff);
            write32le(ptr + 8, enc_r(SPR_ALU, SP, SP, AT, A_SUB));
        }
    }
    spr_mov(SP, 29);
    spr_ldrx(0, 3, 29, SP, 0);
    spr_ldrx(0, 3, 30, SP, 8);
    spr_addi(SP, SP, 224);
    spr_r(SPR_RET, 0, 30, 0, 0);
}

ST_FUNC void gen_fill_nops(int bytes)
{
    if ((bytes & 3))
      tcc_error("alignment of code section not multiple of 4");
    while (bytes > 0) {
        o(enc_r(SPR_NOP, 0, 0, 0, 0));
        bytes -= 4;
    }
}

ST_FUNC int gjmp(int t)
{
    int r = ind;
    if (nocode_wanted)
        return t;
    o(t);
    return r;
}

ST_FUNC void gjmp_addr(int a)
{
    int32_t diff = a - ind;
    assert(diff >= -(1 << 25) && diff < (1 << 25));
    o((uint32_t)SPR_B << 24 | ((uint32_t)(diff >> 2) & 0xffffff));
}

ST_FUNC int gjmp_append(int n, int t)
{
    void *p;
    if (n) {
        uint32_t n1 = n, n2;
        while ((n2 = read32le(p = cur_text_section->data + n1)))
            n1 = n2;
        write32le(p, t);
        t = n;
    }
    return t;
}

static void spr_vset_VT_CMP(int op)
{
    if (op >= TOK_ULT && op <= TOK_GT) {
        vtop->cmp_r = vtop->r;
        vset_VT_CMP(0x80);
    }
}

static void spr_gen_opil(int op, uint32_t l);

static void spr_load_cmp(int r, SValue *sv)
{
    sv->r = sv->cmp_r;
    if (sv->c.i & 1) {
        vpushi(1);
        spr_gen_opil('^', 0);
    }
    if (r != sv->r) {
        load(r, sv);
        sv->r = r;
    }
}

ST_FUNC int gjmp_cond(int op, int t)
{
    int bt = vtop->type.t & VT_BTYPE;

    int inv = op & 1;
    vtop->r = vtop->cmp_r;

    if (bt == VT_LDOUBLE) {
        uint32_t a, b, f = fltr(gv(RC_FLOAT));
        a = get_reg(RC_INT);
        vpushi(0);
        vtop[0].r = a;
        b = get_reg(RC_INT);
        a = intr(a);
        b = intr(b);
        spr_r(SPR_VMOVX, a, f, 0, 0);
        spr_r(SPR_VMOVX, b, f, 0, 1);
        spr_r(SPR_SHI, b, b, 0, 1);       // 符号の印 (一番上) を外す
        spr_alu(A_OR, 1, a, a, b);
        spr_i(SPR_CB, a, inv ? CB_NZ64 : CB_Z64, 2);
        --vtop;
    }
    else if (bt == VT_FLOAT || bt == VT_DOUBLE) {
        uint32_t a = fltr(gv(RC_FLOAT));
        spr_r(SPR_FSETCC, AT, a, 0, C_NE | (bt != VT_FLOAT) << 4 | 1 << 5);
        spr_i(SPR_CB, AT, inv ? CB_NZ64 : CB_Z64, 2);
    }
    else {
        uint32_t ll = (bt == VT_PTR || bt == VT_LLONG);
        uint32_t a = intr(gv(RC_INT));
        spr_i(SPR_CB, a, inv ? (ll ? CB_NZ64 : CB_NZ32) : (ll ? CB_Z64 : CB_Z32), 2);
    }
    return gjmp(t);
}

static int spr_iconst(uint64_t *val, SValue *sv)
{
    if ((sv->r & (VT_VALMASK | VT_LVAL | VT_SYM)) != VT_CONST)
        return 0;
    if (val) {
        int t = sv->type.t;
        int bt = t & VT_BTYPE;
        *val = ((bt == VT_LLONG || bt == VT_PTR) ? sv->c.i :
                (uint32_t)sv->c.i |
                (t & VT_UNSIGNED ? 0 : -(sv->c.i & 0x80000000)));
    }
    return 1;
}

static int spr_gen_opic(int op, uint32_t l, int rev, uint64_t val,
                        uint32_t x, uint32_t a)
{
    if (op == '-' && !rev) {
        val = -val;
        op = '+';
    }
    val = l ? val : (uint32_t)val;

    switch (op) {

    case '+': {
        int64_t s = l ? (int64_t)val : (int64_t)(int32_t)val;
        if (fits14(s))
            spr_i(l ? SPR_ADDI : SPR_ADDIW, x, a, s);
        else {
            spr_movimm(AT, val);
            spr_alu(A_ADD, l, x, a, AT);
        }
        return 1;
    }

    case '-':
        if (!val)
            spr_alu(A_NEG, l, x, a, 0);
        else if (val == (l ? (uint64_t)-1 : (uint32_t)-1))
            spr_alu(A_NOT, l, x, a, 0);
        else {
            spr_movimm(AT, val);
            spr_alu(A_SUB, l, x, AT, a);
        }
        return 1;

    case '^':
        if (val == (uint64_t)-1 || (val == 0xffffffff && !l)) {
            spr_alu(A_NOT, l, x, a, 0);
            return 1;
        }
        // fall through
    case '&':
    case '|':
        spr_movimm(AT, val);
        spr_alu(op == '&' ? A_AND : op == '|' ? A_OR : A_XOR, l, x, a, AT);
        return 1;

    case TOK_SAR:
    case TOK_SHL:
    case TOK_SHR: {
        uint32_t n = 32 << l;
        val = val & (n - 1);
        if (rev)
            return 0;
        if (!val) {
            if (l)
                spr_mov(x, a);
            else
                spr_r(SPR_EXT, x, a, 0, X_UXTW);
        }
        else
            spr_r(SPR_SHI, x, a, 0, (int)val |
                  (op == TOK_SHL ? 0 : op == TOK_SHR ? 1 : 2) << 6 | (!l) << 8);
        return 1;
    }

    }
    return 0;
}

static void spr_gen_opil(int op, uint32_t l)
{
    uint32_t x, a, b;
    int cond = -1;

    {
        uint64_t val;
        int rev = 1;

        if (spr_iconst(0, &vtop[0])) {
            vswap();
            rev = 0;
        }
        if (spr_iconst(&val, &vtop[-1])) {
            gv(RC_INT);
            a = intr(vtop[0].r);
            --vtop;
            x = get_reg(RC_INT);
            ++vtop;
            if (spr_gen_opic(op, l, rev, val, intr(x), a)) {
                vtop[0].r = x;
                vswap();
                --vtop;
                return;
            }
        }
        if (!rev)
            vswap();
    }

    gv2(RC_INT, RC_INT);
    assert(vtop[-1].r < VT_CONST && vtop[0].r < VT_CONST);
    a = intr(vtop[-1].r);
    b = intr(vtop[0].r);
    vtop -= 2;
    x = get_reg(RC_INT);
    ++vtop;
    vtop[0].r = x;
    x = intr(x);

    switch (op) {
    case '%':
        spr_alu(A_SDIV, l, 30, a, b);
        spr_alu(A_MUL, l, 30, 30, b);
        spr_alu(A_SUB, l, x, a, 30);
        break;
    case TOK_UMOD:
        spr_alu(A_UDIV, l, 30, a, b);
        spr_alu(A_MUL, l, 30, 30, b);
        spr_alu(A_SUB, l, x, a, 30);
        break;
    case '&': spr_alu(A_AND, l, x, a, b); break;
    case '*': spr_alu(A_MUL, l, x, a, b); break;
    case '+': spr_alu(A_ADD, l, x, a, b); break;
    case '-': spr_alu(A_SUB, l, x, a, b); break;
    case '/': spr_alu(A_SDIV, l, x, a, b); break;
    case '^': spr_alu(A_XOR, l, x, a, b); break;
    case '|': spr_alu(A_OR, l, x, a, b); break;
    case TOK_SAR: spr_alu(A_SAR, l, x, a, b); break;
    case TOK_SHL: spr_alu(A_SHL, l, x, a, b); break;
    case TOK_SHR: spr_alu(A_SHR, l, x, a, b); break;
    case TOK_UDIV:
    case TOK_PDIV: spr_alu(A_UDIV, l, x, a, b); break;
    case TOK_EQ: cond = C_EQ; break;
    case TOK_NE: cond = C_NE; break;
    case TOK_GE: cond = C_GE; break;
    case TOK_GT: cond = C_GT; break;
    case TOK_LE: cond = C_LE; break;
    case TOK_LT: cond = C_LT; break;
    case TOK_UGE: cond = C_HS; break;
    case TOK_UGT: cond = C_HI; break;
    case TOK_ULT: cond = C_LO; break;
    case TOK_ULE: cond = C_LS; break;
    default:
        assert(0);
    }
    if (cond >= 0)
        spr_r(SPR_SETCC, x, a, b, cond | (!l) << 4);
}

ST_FUNC void gen_opi(int op)
{
    spr_gen_opil(op, 0);
    spr_vset_VT_CMP(op);
}

ST_FUNC void gen_opl(int op)
{
    spr_gen_opil(op, 1);
    spr_vset_VT_CMP(op);
}

ST_FUNC void gen_opf(int op)
{
    uint32_t x, a, b, dbl;
    int cond = -1;

    if (vtop[0].type.t == VT_LDOUBLE) {
        CType type = vtop[0].type;
        int func = 0;
        switch (op) {
        case '*': func = TOK___multf3; break;
        case '+': func = TOK___addtf3; break;
        case '-': func = TOK___subtf3; break;
        case '/': func = TOK___divtf3; break;
        case TOK_EQ: func = TOK___eqtf2; cond = C_EQ; break;
        case TOK_NE: func = TOK___netf2; cond = C_NE; break;
        case TOK_LT: func = TOK___lttf2; cond = C_LT; break;
        case TOK_GE: func = TOK___getf2; cond = C_GE; break;
        case TOK_LE: func = TOK___letf2; cond = C_LE; break;
        case TOK_GT: func = TOK___gttf2; cond = C_GT; break;
        default: assert(0); break;
        }
        vpush_helper_func(func);
        vrott(3);
        gfunc_call(2);
        vpushi(0);
        vtop->r = cond < 0 ? REG_FRET : REG_IRET;
        if (cond < 0)
            vtop->type = type;
        else
            spr_r(SPR_SETCC, 0, 0, 0, cond | 1 << 4 | 1 << 5); // w0 と 0 を比べる
        return;
    }

    dbl = vtop[0].type.t != VT_FLOAT;
    gv2(RC_FLOAT, RC_FLOAT);
    assert(vtop[-1].r < VT_CONST && vtop[0].r < VT_CONST);
    a = fltr(vtop[-1].r);
    b = fltr(vtop[0].r);
    vtop -= 2;
    switch (op) {
    case TOK_EQ: case TOK_NE:
    case TOK_LT: case TOK_GE: case TOK_LE: case TOK_GT:
        x = get_reg(RC_INT);
        ++vtop;
        vtop[0].r = x;
        x = intr(x);
        break;
    default:
        x = get_reg(RC_FLOAT);
        ++vtop;
        vtop[0].r = x;
        x = fltr(x);
        break;
    }

    switch (op) {
    case '*': spr_r(SPR_FALU, x, a, b, 2 | dbl << 3); break;
    case '+': spr_r(SPR_FALU, x, a, b, 0 | dbl << 3); break;
    case '-': spr_r(SPR_FALU, x, a, b, 1 | dbl << 3); break;
    case '/': spr_r(SPR_FALU, x, a, b, 3 | dbl << 3); break;
    case TOK_EQ: cond = C_EQ; break;
    case TOK_NE: cond = C_NE; break;
    case TOK_GE: cond = C_GE; break;
    case TOK_GT: cond = C_GT; break;
    case TOK_LE: cond = C_LE; break;
    case TOK_LT: cond = C_LT; break;
    default:
        assert(0);
    }
    if (cond >= 0)
        spr_r(SPR_FSETCC, x, a, b, cond | dbl << 4);
    spr_vset_VT_CMP(op);
}

ST_FUNC void gen_cvt_sxtw(void)
{
    uint32_t r = intr(gv(RC_INT));
    spr_r(SPR_EXT, r, r, 0, X_SXTW);
}

ST_FUNC void gen_cvt_csti(int t)
{
    int r = intr(gv(RC_INT));
    int sh = (t & VT_BTYPE) == VT_SHORT;
    int u = !!(t & VT_UNSIGNED);
    spr_r(SPR_EXT, r, r, 0, u ? (sh ? X_UXTH : X_UXTB) : (sh ? X_SXTH32 : X_SXTB32));
}

ST_FUNC void gen_cvt_itof(int t)
{
    if (t == VT_LDOUBLE) {
        int f = vtop->type.t;
        int func = (f & VT_BTYPE) == VT_LLONG ?
          (f & VT_UNSIGNED ? TOK___floatunditf : TOK___floatditf) :
          (f & VT_UNSIGNED ? TOK___floatunsitf : TOK___floatsitf);
        vpush_helper_func(func);
        vrott(2);
        gfunc_call(1);
        vpushi(0);
        vtop->type.t = t;
        vtop->r = REG_FRET;
        return;
    }
    else {
        int d, n = intr(gv(RC_INT));
        int s = !(vtop->type.t & VT_UNSIGNED);
        uint32_t l = ((vtop->type.t & VT_BTYPE) == VT_LLONG);
        --vtop;
        d = get_reg(RC_FLOAT);
        ++vtop;
        vtop[0].r = d;
        spr_r(SPR_SCVTF, fltr(d), n, 0, !s | l << 1 | (t != VT_FLOAT) << 2);
    }
}

ST_FUNC void gen_cvt_ftoi(int t)
{
    if ((vtop->type.t & VT_BTYPE) == VT_LDOUBLE) {
        int func = (t & VT_BTYPE) == VT_LLONG ?
          (t & VT_UNSIGNED ? TOK___fixunstfdi : TOK___fixtfdi) :
          (t & VT_UNSIGNED ? TOK___fixunstfsi : TOK___fixtfsi);
        vpush_helper_func(func);
        vrott(2);
        gfunc_call(1);
        vpushi(0);
        vtop->type.t = t;
        vtop->r = REG_IRET;
        return;
    }
    else {
        int d, n = fltr(gv(RC_FLOAT));
        uint32_t l = ((vtop->type.t & VT_BTYPE) != VT_FLOAT);
        --vtop;
        d = get_reg(RC_INT);
        ++vtop;
        vtop[0].r = d;
        spr_r(SPR_FCVTZ, intr(d), n, 0, !!(t & VT_UNSIGNED) |
              ((t & VT_BTYPE) == VT_LLONG) << 1 | l << 2);
    }
}

ST_FUNC void gen_cvt_ftof(int t)
{
    int f = vtop[0].type.t & VT_BTYPE;
    assert(t == VT_FLOAT || t == VT_DOUBLE || t == VT_LDOUBLE);
    assert(f == VT_FLOAT || f == VT_DOUBLE || f == VT_LDOUBLE);
    if (t == f)
        return;

    if (t == VT_LDOUBLE || f == VT_LDOUBLE) {
        int func = (t == VT_LDOUBLE) ?
            (f == VT_FLOAT ? TOK___extendsftf2 : TOK___extenddftf2) :
            (t == VT_FLOAT ? TOK___trunctfsf2 : TOK___trunctfdf2);
        vpush_helper_func(func);
        vrott(2);
        gfunc_call(1);
        vpushi(0);
        vtop->type.t = t;
        vtop->r = REG_FRET;
    }
    else {
        int x, a;
        gv(RC_FLOAT);
        assert(vtop[0].r < VT_CONST);
        a = fltr(vtop[0].r);
        --vtop;
        x = get_reg(RC_FLOAT);
        ++vtop;
        vtop[0].r = x;
        x = fltr(x);
        spr_r(SPR_FCVT, x, a, 0, f == VT_FLOAT ? 0 : 1);
    }
}

ST_FUNC void gen_increment_tcov (SValue *sv)
{
    int r1, r2;

    vpushv(sv);
    vtop->r = r1 = get_reg(RC_INT);
    r2 = get_reg(RC_INT);
    spr_sym(intr(r1), sv->sym, 0);
    spr_ldrx(0, 3, intr(r2), intr(r1), 0);
    spr_addi(intr(r2), intr(r2), 1);
    spr_strx(3, intr(r2), intr(r1), 0);
    vpop();
}

ST_FUNC void ggoto(void)
{
    spr_gen_bl_or_b(1);
    --vtop;
}

ST_FUNC void gen_clear_cache(void)
{
    /* SPR64 のプログラムは sprvm が読んで動かすので、命令のキャッシュを消す必要は無い */
    gv2(RC_INT, RC_INT);
    vtop -= 2;
}

ST_FUNC void gen_vla_sp_save(int addr) {
    uint32_t r = intr(get_reg(RC_INT));
    spr_mov(r, SP);
    spr_strx(3, r, 29, addr);
}

ST_FUNC void gen_vla_sp_restore(int addr) {
    uint32_t r = 30;
    spr_ldrx(0, 3, r, 29, addr);
    spr_mov(SP, r);
}

ST_FUNC void gen_vla_alloc(CType *type, int align) {
    uint32_t r;
    r = intr(gv(RC_INT));
    spr_addi(r, r, 15);
    spr_movimm(AT, -16);
    spr_alu(A_AND, 1, r, r, AT);
    spr_alu(A_SUB, 1, SP, SP, r);
    vpop();
}

/* end of SPR64 code generator */
/*************************************************************/
#endif
/*************************************************************/
