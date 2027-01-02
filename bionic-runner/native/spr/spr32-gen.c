/*
 *  SPR32 code generator for TCC (Bionic Runner)
 *
 *  SPR32 は Bionic Runner 独自の CPU「SPR64」の 32bit 版。命令の形は SPR64 と同じ系統 (独自) で、
 *  レジスタとポインタが 32bit、加えて比較の結果を入れる「フラグ」(N Z C V) を持つ。
 *  呼び出し規約・データの形は Android の 32bit の ARM (armeabi-v7a、AAPCS の softfp) と同じにしてあり、
 *  SPR32 のプログラムは端末の 32bit の bionic の関数をそのまま呼べる (sprvm32 がそのまま渡す)。
 *  命令の一覧は native/spr/SPR32.md。
 *
 *  引数の割り当て (assign_regs・copy_params) と関数の入口・出口の形は、TCC の arm-gen.c
 *  (Copyright (c) 2003 Daniel Glöckner, Copyright (c) 2012 Thomas Preud'homme) を元にしている。
 *  元のファイルと同じく GNU Lesser General Public License 2 以降で配布する:
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 */

#ifdef TARGET_DEFS_ONLY

/* 割り当てに使うレジスタ: r0-r3, r12, v0-v7 (ARM の TCC と同じ並び) */
#define NB_REGS            13

#define RC_INT     0x0001
#define RC_FLOAT   0x0002
#define RC_R0      0x0004
#define RC_R1      0x0008
#define RC_R2      0x0010
#define RC_R3      0x0020
#define RC_R12     0x0040
#define RC_F0      0x0080
#define RC_F1      0x0100
#define RC_F2      0x0200
#define RC_F3      0x0400
#define RC_F4      0x0800
#define RC_F5      0x1000
#define RC_F6      0x2000
#define RC_F7      0x4000
#define RC_IRET    RC_R0
#define RC_IRE2    RC_R1
#define RC_FRET    RC_F0

enum {
    TREG_R0 = 0,
    TREG_R1,
    TREG_R2,
    TREG_R3,
    TREG_R12,
    TREG_F0,
    TREG_F1,
    TREG_F2,
    TREG_F3,
    TREG_F4,
    TREG_F5,
    TREG_F6,
    TREG_F7,
    TREG_SP = 13,
    TREG_LR,
};

#define REG_IRET TREG_R0
#define REG_IRE2 TREG_R1
#define REG_FRET TREG_F0

#define INVERT_FUNC_PARAMS

#define PTR_SIZE 4
#define LDOUBLE_SIZE  8
#define LDOUBLE_ALIGN 8
#define MAX_ALIGN     8

#define CHAR_IS_UNSIGNED

/* 浮動小数点の引数・戻り値は整数のレジスタで渡す (Android の armeabi-v7a と同じ softfp) */
#define ARM_FLOAT_ABI ARM_SOFTFP_FLOAT

/******************************************************/
#else /* ! TARGET_DEFS_ONLY */
/******************************************************/
#define USING_GLOBALS
#include "tcc.h"

/* bionic のヘッダは CPU ごとの部分を __arm__ で選ぶ。SPR32 は 32bit の ARM と同じデータの形 */
ST_DATA const char * const target_machine_defs =
    "__arm__\0"
    "__arm\0"
    "__ARMEL__\0"
    "__APCS_32__\0"
    "__ARM_EABI__\0"
    "__SPR32__\0"
    "__spr32__\0"
    ;

enum float_abi float_abi;

ST_DATA const int reg_classes[NB_REGS] = {
    /* r0 */ RC_INT | RC_R0,
    /* r1 */ RC_INT | RC_R1,
    /* r2 */ RC_INT | RC_R2,
    /* r3 */ RC_INT | RC_R3,
    /* r12 */ RC_INT | RC_R12,
    /* v0 */ RC_FLOAT | RC_F0,
    /* v1 */ RC_FLOAT | RC_F1,
    /* v2 */ RC_FLOAT | RC_F2,
    /* v3 */ RC_FLOAT | RC_F3,
    /* v4 */ RC_FLOAT | RC_F4,
    /* v5 */ RC_FLOAT | RC_F5,
    /* v6 */ RC_FLOAT | RC_F6,
    /* v7 */ RC_FLOAT | RC_F7,
};

static int func_sub_sp_offset;
static int leaffunc;

static CType float_type, double_type, func_float_type, func_double_type;
ST_FUNC void arm_init(struct TCCState *s)
{
    float_type.t = VT_FLOAT;
    double_type.t = VT_DOUBLE;
    func_float_type.t = VT_FUNC;
    func_float_type.ref = sym_push(SYM_FIELD, &float_type, FUNC_CDECL, FUNC_OLD);
    func_double_type.t = VT_FUNC;
    func_double_type.ref = sym_push(SYM_FIELD, &double_type, FUNC_CDECL, FUNC_OLD);
    if (s->float_abi == ARM_HARD_FLOAT)
        tcc_warning("SPR32 は -mfloat-abi=softfp だけです (hard は使えません)");
    s->float_abi = ARM_SOFTFP_FLOAT;
    float_abi = ARM_SOFTFP_FLOAT;
}

#define CHECK_R(r) ((r) >= TREG_R0 && (r) <= TREG_LR)

static int two2mask(int a,int b) {
  if (!CHECK_R(a) || !CHECK_R(b))
    tcc_error("compiler error! registers %i,%i is not valid",a,b);
  return (reg_classes[a]|reg_classes[b])&~(RC_INT|RC_FLOAT);
}

static int regmask(int r) {
  if (!CHECK_R(r))
    tcc_error("compiler error! register %i is not valid",r);
  return reg_classes[r]&~(RC_INT|RC_FLOAT);
}

/* ---------------------------------------------------------------- 命令 */
enum {
    SPR_TRAP = 0x00, SPR_NOP = 0x01, SPR_B = 0x02, SPR_BL = 0x03, SPR_CB = 0x04,
    SPR_BR = 0x05, SPR_BLR = 0x06, SPR_RET = 0x07, SPR_BCC = 0x08,
    SPR_ALU = 0x10, SPR_ADDI = 0x11, SPR_SHI = 0x13, SPR_EXT = 0x14,
    SPR_LI = 0x15, SPR_LIW = 0x16,
    SPR_CSET = 0x1b, SPR_FCMP = 0x1c,
    SPR_LDB = 0x20, SPR_LDBS = 0x21, SPR_LDH = 0x22, SPR_LDHS = 0x23, SPR_LDW = 0x24,
    SPR_STB = 0x28, SPR_STH = 0x29, SPR_STW = 0x2a,
    SPR_FLDS = 0x2c, SPR_FLDD = 0x2d,
    SPR_FSTS = 0x30, SPR_FSTD = 0x31,
    SPR_FALU = 0x40, SPR_FMOV = 0x41, SPR_FCVT = 0x42, SPR_SCVTF = 0x43, SPR_FCVTZ = 0x44,
    SPR_VMOVW = 0x46, SPR_VINSW = 0x47,
    SPR_LDPC = 0x51
};
enum { A_ADD, A_SUB, A_MUL, A_SDIV, A_UDIV, A_AND, A_OR, A_XOR, A_SHL, A_SHR, A_SAR, A_NEG, A_NOT,
       A_MULHU, A_ADDS, A_ADC, A_SUBS, A_SBC };
enum { X_UXTB = 3, X_UXTH = 4, X_SXTB32 = 6, X_SXTH32 = 7 };

#define SP 31
#define FP 11
#define IP 12
#define LR 14
#define AT 18   /* 命令の組み立て用 (割り当てない) */

ST_FUNC void o(unsigned int c)
{
    int ind1 = ind + 4;
    if (nocode_wanted)
        return;
    if (!cur_text_section)
        tcc_error("compiler error! This happens f.ex. if the compiler\n"
                  "can't evaluate constant expressions outside of a function.");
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

static uint32_t enc_i(int op, int d, int n, int imm)
{
    return (uint32_t)op << 24 | (uint32_t)(d & 31) << 19 | (uint32_t)(n & 31) << 14 |
           ((uint32_t)imm & 0x3fff);
}

static int fits14(int v) { return v >= -8192 && v <= 8191; }

static void spr_r(int op, int d, int n, int m, int f) { o(enc_r(op, d, n, m, f)); }
static void spr_i(int op, int d, int n, int imm) { o(enc_i(op, d, n, imm)); }
static void spr_alu(int fn, int d, int n, int m) { spr_r(SPR_ALU, d, n, m, fn); }
static void spr_mov(int d, int n) { if (d != n) spr_i(SPR_ADDI, d, n, 0); }

static void spr_movimm(int r, uint32_t x)
{
    if (fits14((int32_t)x))
        spr_i(SPR_LI, r, 0, (int32_t)x);
    else {
        spr_i(SPR_LIW, r, 0, 0);
        o(x);
    }
}

static void spr_addi(int d, int n, int imm)
{
    if (fits14(imm))
        spr_i(SPR_ADDI, d, n, imm);
    else {
        spr_movimm(AT, imm);
        spr_alu(A_ADD, d, n, AT);
    }
}

/* [n + off] を読み書きする命令。オフセットが大きいときは AT に場所を作る */
static void spr_mem(int op, int d, int n, int off)
{
    if (fits14(off))
        spr_i(op, d, n, off);
    else {
        spr_movimm(AT, off);
        spr_alu(A_ADD, AT, n, AT);
        spr_i(op, d, AT, 0);
    }
}

/* sp を下げて r を積む / sp の位置から読んで戻す */
static void spr_push(int r) { spr_addi(SP, SP, -4); spr_i(SPR_STW, r, SP, 0); }
static void gadd_sp(int val) { if (val) spr_addi(SP, SP, val); }

/* r = &sym + addend (GOT から読む) */
static void spr_sym(int r, Sym *sym, int addend)
{
    spr_i(SPR_LDPC, r, 0, 0);
    greloc(cur_text_section, sym, ind, R_ARM_GOT_PREL);
    o(0);
    if (addend)
        spr_addi(r, r, addend);
}

static uint32_t vfpr(int r)
{
    if (r < TREG_F0 || r > TREG_F7)
        tcc_error("compiler error! register %i is no vfp register", r);
    return r - TREG_F0;
}

static uint32_t intr(int r)
{
    if (r == TREG_R12)
        return IP;
    if (r >= TREG_R0 && r <= TREG_R3)
        return r - TREG_R0;
    if (r == TREG_SP)
        return SP;
    if (r == TREG_LR)
        return LR;
    tcc_error("compiler error! register %i is no int register", r);
    return 0;
}

/* 条件の番号 (ARM と同じ: EQ 0 NE 1 HS 2 LO 3 MI 4 PL 5 HI 8 LS 9 GE 10 LT 11 GT 12 LE 13) */
static int mapcc(int cc)
{
    switch (cc) {
    case TOK_ULT: return 3;
    case TOK_UGE: return 2;
    case TOK_EQ: return 0;
    case TOK_NE: return 1;
    case TOK_ULE: return 9;
    case TOK_UGT: return 8;
    case TOK_Nset: return 4;
    case TOK_Nclear: return 5;
    case TOK_LT: return 11;
    case TOK_GE: return 10;
    case TOK_LE: return 13;
    case TOK_GT: return 12;
    }
    tcc_error("unexpected condition code");
    return 14;
}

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

/* load 'r' from value 'sv' */
ST_FUNC void load(int r, SValue *sv)
{
    int v, ft, fc, fr;
    SValue v1;

    fr = sv->r;
    ft = sv->type.t;
    fc = sv->c.i;
    v = fr & VT_VALMASK;

    if (fr & VT_LVAL) {
        int base = FP;
        if (v == VT_LLOCAL) {
            v1.type.t = VT_PTR;
            v1.r = VT_LOCAL | VT_LVAL;
            v1.c.i = sv->c.i;
            load(TREG_LR, &v1);
            base = LR;
            fc = 0;
        } else if (v == VT_CONST) {
            v1.type.t = VT_PTR;
            v1.r = fr & ~VT_LVAL;
            v1.c.i = sv->c.i;
            v1.sym = sv->sym;
            load(TREG_LR, &v1);
            base = LR;
            fc = 0;
        } else if (v < VT_CONST) {
            base = intr(v);
            fc = 0;
        }
        if (is_float(ft))
            spr_mem((ft & VT_BTYPE) == VT_FLOAT ? SPR_FLDS : SPR_FLDD, vfpr(r), base, fc);
        else if ((ft & (VT_BTYPE | VT_UNSIGNED)) == VT_BYTE)
            spr_mem(SPR_LDBS, intr(r), base, fc);
        else if ((ft & VT_BTYPE) == VT_BYTE || (ft & VT_BTYPE) == VT_BOOL)
            spr_mem(SPR_LDB, intr(r), base, fc);
        else if ((ft & VT_BTYPE) == VT_SHORT)
            spr_mem(ft & VT_UNSIGNED ? SPR_LDH : SPR_LDHS, intr(r), base, fc);
        else
            spr_mem(SPR_LDW, intr(r), base, fc);
        return;
    }
    if (v == VT_CONST) {
        if (fr & VT_SYM)
            spr_sym(intr(r), sv->sym, fc);
        else
            spr_movimm(intr(r), (uint32_t)sv->c.i);
        return;
    }
    if (v == VT_LOCAL) {
        spr_addi(intr(r), FP, fc);
        return;
    }
    if (v == VT_CMP) {
        spr_r(SPR_CSET, intr(r), 0, 0, mapcc(sv->c.i));
        return;
    }
    if (v == VT_JMP || v == VT_JMPI) {
        int t = v & 1;
        spr_movimm(intr(r), t);
        o((uint32_t)SPR_B << 24 | 2); // 次の 1 つを飛ばす
        gsym(sv->c.i);
        spr_movimm(intr(r), t ^ 1);
        return;
    }
    if (v < VT_CONST) {
        if (is_float(ft))
            spr_r(SPR_FMOV, vfpr(r), vfpr(v), 0, 0);
        else
            spr_mov(intr(r), intr(v));
        return;
    }
    tcc_error("load unimplemented!");
}

/* store register 'r' in lvalue 'v' */
ST_FUNC void store(int r, SValue *sv)
{
    SValue v1;
    int v, ft, fc, fr;

    fr = sv->r;
    ft = sv->type.t;
    fc = sv->c.i;
    v = fr & VT_VALMASK;

    if (fr & VT_LVAL || fr == VT_LOCAL) {
        int base = FP;
        if (v < VT_CONST) {
            base = intr(v);
            v = VT_LOCAL;
            fc = 0;
        } else if (v == VT_CONST) {
            v1.type.t = ft;
            v1.r = fr & ~VT_LVAL;
            v1.c.i = sv->c.i;
            v1.sym = sv->sym;
            load(TREG_LR, &v1);
            base = LR;
            fc = 0;
            v = VT_LOCAL;
        }
        if (v == VT_LOCAL) {
            if (is_float(ft))
                spr_mem((ft & VT_BTYPE) == VT_FLOAT ? SPR_FSTS : SPR_FSTD, vfpr(r), base, fc);
            else if ((ft & VT_BTYPE) == VT_SHORT)
                spr_mem(SPR_STH, intr(r), base, fc);
            else if ((ft & VT_BTYPE) == VT_BYTE || (ft & VT_BTYPE) == VT_BOOL)
                spr_mem(SPR_STB, intr(r), base, fc);
            else
                spr_mem(SPR_STW, intr(r), base, fc);
            return;
        }
    }
    tcc_error("store unimplemented");
}

/* 'is_jmp' is '1' if it is a jump */
static void gcall_or_jmp(int is_jmp)
{
    int r;
    if ((vtop->r & (VT_VALMASK | VT_LVAL)) == VT_CONST) {
        if (vtop->r & VT_SYM) {
            if (vtop->c.i) {
                spr_sym(AT, vtop->sym, vtop->c.i);
                spr_r(is_jmp ? SPR_BR : SPR_BLR, 0, AT, 0, 0);
            } else {
                greloc(cur_text_section, vtop->sym, ind, is_jmp ? R_ARM_JUMP24 : R_ARM_CALL);
                o((uint32_t)(is_jmp ? SPR_B : SPR_BL) << 24);
            }
        } else {
            spr_movimm(AT, (uint32_t)vtop->c.i);
            spr_r(is_jmp ? SPR_BR : SPR_BLR, 0, AT, 0, 0);
        }
    } else {
        r = gv(RC_INT);
        spr_r(is_jmp ? SPR_BR : SPR_BLR, 0, intr(r), 0, 0);
    }
}

static int unalias_ldbl(int btype)
{
    if (btype == VT_LDOUBLE)
        btype = VT_DOUBLE;
    return btype;
}

/* Return whether a structure is an homogeneous float aggregate or not. */
static int is_hgen_float_aggr(CType *type)
{
  if ((type->t & VT_BTYPE) == VT_STRUCT) {
    struct Sym *ref;
    int btype, nb_fields = 0;

    ref = type->ref->next;
    if (ref) {
      btype = unalias_ldbl(ref->type.t & VT_BTYPE);
      if (btype == VT_FLOAT || btype == VT_DOUBLE) {
        for(; ref && btype == unalias_ldbl(ref->type.t & VT_BTYPE); ref = ref->next, nb_fields++);
        return !ref && nb_fields <= 4;
      }
    }
  }
  return 0;
}

struct avail_regs {
  signed char avail[3];
  int first_hole;
  int last_hole;
  int first_free_reg;
};

static int assign_vfpreg(struct avail_regs *avregs, int align, int size)
{
  int first_reg = 0;

  if (avregs->first_free_reg == -1)
    return -1;
  if (align >> 3) {
    first_reg = avregs->first_free_reg;
    if (first_reg & 1)
      avregs->avail[avregs->last_hole++] = first_reg++;
  } else {
    if (size == 4 && avregs->first_hole != avregs->last_hole)
      return avregs->avail[avregs->first_hole++];
    else
      first_reg = avregs->first_free_reg;
  }
  if (first_reg + size / 4 <= 16) {
    avregs->first_free_reg = first_reg + size / 4;
    return first_reg;
  }
  avregs->first_free_reg = -1;
  return -1;
}

/* 構造体は 4 バイト以下なら r0 で返す (AAPCS)。それより大きいものは場所を渡してもらう */
ST_FUNC int gfunc_sret(CType *vt, int variadic, CType *ret, int *ret_align, int *regsize) {
    int size, align;
    size = type_size(vt, &align);
    if (size > 0 && size <= 4) {
        *ret_align = 4;
        *regsize = 4;
        ret->ref = NULL;
        ret->t = VT_INT;
        return 1;
    } else
        return 0;
}

enum reg_class {
	STACK_CLASS = 0,
	CORE_STRUCT_CLASS,
	VFP_CLASS,
	VFP_STRUCT_CLASS,
	CORE_CLASS,
	NB_CLASSES
};

struct param_plan {
    int start;
    int end;
    SValue *sval;
    struct param_plan *prev;
};

struct plan {
    struct param_plan *pplans;
    struct param_plan *clsplans[NB_CLASSES];
    int nb_plans;
};

static void add_param_plan(struct plan* plan, int cls, int start, int end, SValue *v)
{
    struct param_plan *p = &plan->pplans[plan->nb_plans++];
    p->prev = plan->clsplans[cls];
    plan->clsplans[cls] = p;
    p->start = start, p->end = end, p->sval = v;
}

/* 引数を r0-r3 とスタックに割り当てる (AAPCS、softfp)。スタックに積む大きさを返す */
static int assign_regs(int nb_args, int float_abi, struct plan *plan, int *todo)
{
  int i, size, align;
  int ncrn, nsaa;

  ncrn = nsaa = 0;
  *todo = 0;

  for(i = nb_args; i-- ;) {
    int j;
    CType type = vtop[-i].type;
    type.t &= ~VT_ARRAY;
    size = type_size(&type, &align);
    size = (size + 3) & ~3;
    align = (align + 3) & ~3;
    switch(vtop[-i].type.t & VT_BTYPE) {
      case VT_STRUCT:
      case VT_FLOAT:
      case VT_DOUBLE:
      case VT_LDOUBLE:
      ncrn = (ncrn + (align-1)/4) & ~((align/4) - 1);
      if (ncrn + size/4 <= 4 || ncrn < 4) {
        for (j = ncrn; j < 4 && j < ncrn + size / 4; j++)
          *todo|=(1<<j);
        add_param_plan(plan, CORE_STRUCT_CLASS, ncrn, j, &vtop[-i]);
        ncrn += size/4;
        if (ncrn > 4)
          nsaa = (ncrn - 4) * 4;
      } else {
        ncrn = 4;
        break;
      }
      continue;
      default:
      if (ncrn < 4) {
        int is_long = (vtop[-i].type.t & VT_BTYPE) == VT_LLONG;

        if (is_long) {
          ncrn = (ncrn + 1) & -2;
          if (ncrn == 4)
            break;
        }
        add_param_plan(plan, CORE_CLASS, ncrn, ncrn + is_long, &vtop[-i]);
        ncrn += 1 + is_long;
        continue;
      }
    }
    nsaa = (nsaa + (align - 1)) & ~(align - 1);
    add_param_plan(plan, STACK_CLASS, nsaa, nsaa + size, &vtop[-i]);
    nsaa += size;
  }
  return nsaa;
}

/* 引数を決めた場所 (r0-r3・スタック) へ写す。値スタックに足した数を返す */
static int copy_params(int nb_args, struct plan *plan, int todo)
{
  int size, align, r, i, nb_extra_sval = 0;
  struct param_plan *pplan;
  int pass = 0;

again:
  for(i = 0; i < NB_CLASSES; i++) {
    for(pplan = plan->clsplans[i]; pplan; pplan = pplan->prev) {

      if (pass
          && (i != CORE_CLASS || pplan->sval->r < VT_CONST))
        continue;

      vpushv(pplan->sval);
      pplan->sval->r = pplan->sval->r2 = VT_CONST; /* disable entry */
      switch(i) {
        case STACK_CLASS:
        case CORE_STRUCT_CLASS:
        case VFP_STRUCT_CLASS:
          if ((pplan->sval->type.t & VT_BTYPE) == VT_STRUCT) {
            int padding = 0;
            size = type_size(&pplan->sval->type, &align);
            size = (size + 3) & ~3;
            if (i == STACK_CLASS && pplan->prev)
              padding = pplan->start - pplan->prev->end;
            size += padding;
            gadd_sp(-size);
            r = get_reg(RC_INT);
            spr_addi(intr(r), SP, padding);
            vset(&vtop->type, r | VT_LVAL, 0);
            vswap();
            vstore(); /* memcpy to current sp + potential padding */
          } else {
            if (is_float(pplan->sval->type.t)) {
              r = vfpr(gv(RC_FLOAT));
              if ((pplan->sval->type.t & VT_BTYPE) == VT_FLOAT) {
                gadd_sp(-4);
                spr_i(SPR_FSTS, r, SP, 0);
              } else {
                gadd_sp(-8);
                spr_i(SPR_FSTD, r, SP, 0);
              }
            } else {
              if ((pplan->sval->type.t & VT_BTYPE) == VT_LLONG) {
                lexpand();
                r = gv(RC_INT);
                spr_push(intr(r));
                vtop--;
              }
              r = gv(RC_INT);
              spr_push(intr(r));
            }
            if (i == STACK_CLASS && pplan->prev)
              gadd_sp(pplan->prev->end - pplan->start); /* Add padding if any */
          }
          break;

        case VFP_CLASS:
          tcc_error("SPR32: hard float の引数には対応していません");
          break;

        case CORE_CLASS:
          if ((pplan->sval->type.t & VT_BTYPE) == VT_LLONG) {
            lexpand();
            gv(regmask(pplan->end));
            pplan->sval->r2 = vtop->r;
            vtop--;
          }
          gv(regmask(pplan->start));
          pplan->sval->r = vtop->r;
          break;
      }
      vtop--;
    }
  }

  if (++pass < 2)
    goto again;

  save_regs(nb_args);

  if(todo) {
    /* pop {todo}: 番号の小さいレジスタから、低い場所の値を読む */
    int j, k = 0;
    for (j = 0; j < 4; j++)
      if (todo & (1 << j))
        spr_i(SPR_LDW, j, SP, 4 * k++);
    gadd_sp(4 * k);
    for(pplan = plan->clsplans[CORE_STRUCT_CLASS]; pplan; pplan = pplan->prev) {
      int r;
      pplan->sval->r = pplan->start;
      for (r = pplan->start + 1; r <= pplan->end; r++) {
        if (todo & (1 << r)) {
          nb_extra_sval++;
          vpushi(0);
          vtop->r = r;
        }
      }
    }
  }
  return nb_extra_sval;
}

ST_FUNC void gfunc_call(int nb_args)
{
  int r, args_size;
  int todo;
  struct plan plan;

  r = vtop->r & VT_VALMASK;
  if (r == VT_CMP || (r & ~1) == VT_JMP)
    gv(RC_INT);

  memset(&plan, 0, sizeof plan);
  if (nb_args)
    plan.pplans = tcc_malloc(nb_args * sizeof(*plan.pplans));

  args_size = assign_regs(nb_args, float_abi, &plan, &todo);

  if (args_size & 7) { /* 呼ぶときの sp は 8 バイトの区切り */
    args_size = (args_size + 7) & ~7;
    gadd_sp(-4);
  }

  nb_args += copy_params(nb_args, &plan, todo);
  tcc_free(plan.pplans);

  vrotb(nb_args + 1);
  gcall_or_jmp(0);
  if (args_size)
      gadd_sp(args_size);
  /* softfp: 浮動小数点の戻り値は r0 (・r1) に来るので、v0 へ移す */
  if (is_float(vtop->type.ref->type.t)) {
    spr_r(SPR_VINSW, 0, 0, 0, 0);
    if ((vtop->type.ref->type.t & VT_BTYPE) != VT_FLOAT)
      spr_r(SPR_VINSW, 0, 1, 0, 1);
  }
  vtop -= nb_args + 1;
  leaffunc = 0;
}

/* generate function prolog of type 't' */
ST_FUNC void gfunc_prolog(Sym *func_sym)
{
  CType *func_type = &func_sym->type;
  Sym *sym,*sym2;
  int n, size, align, rs, struct_ret = 0, i;
  int addr, pn, sn;
  CType ret_type;

  sym = func_type->ref;

  n = 0;
  if ((func_vt.t & VT_BTYPE) == VT_STRUCT &&
      !gfunc_sret(&func_vt, func_var, &ret_type, &align, &rs))
  {
    n++;
    struct_ret = 1;
    func_vc = 12; /* Offset from fp of the place to store the result */
  }
  for(sym2 = sym->next; sym2 && n < 4; sym2 = sym2->next) {
    size = type_size(&sym2->type, &align);
    n += (size + 3) / 4;
  }
  spr_mov(IP, SP);                            /* mov ip, sp */
  if (func_var)
    n=4;
  if (n) {
    if(n>4)
      n=4;
    n=(n+1)&-2;
    gadd_sp(-4 * n);                          /* push {r0..} */
    for (i = 0; i < n; i++)
      spr_i(SPR_STW, i, SP, 4 * i);
  }
  gadd_sp(-12);                               /* push {fp, ip, lr} */
  spr_i(SPR_STW, FP, SP, 0);
  spr_i(SPR_STW, IP, SP, 4);
  spr_i(SPR_STW, LR, SP, 8);
  spr_mov(FP, SP);                            /* mov fp, sp */
  func_sub_sp_offset = ind;
  /* gfunc_epilog で、枠の大きさだけ sp を下げる命令に置き換える */
  o(enc_r(SPR_NOP, 0, 0, 0, 0));
  o(enc_r(SPR_NOP, 0, 0, 0, 0));
  o(enc_r(SPR_NOP, 0, 0, 0, 0));

  pn = struct_ret, sn = 0;
  while ((sym = sym->next)) {
    CType *type;
    type = &sym->type;
    size = type_size(type, &align);
    size = (size + 3) >> 2;
    align = (align + 3) & ~3;
    if (pn < 4) {
      pn = (pn + (align-1)/4) & -(align/4);
      addr = pn * 4;
      pn += size;
      if (!sn && pn > 4)
        sn = (pn - 4);
    } else {
      sn = (sn + (align-1)/4) & -(align/4);
      addr = (n + sn) * 4;
      sn += size;
    }
    sym_push(sym->v & ~SYM_FIELD, type, VT_LOCAL | VT_LVAL,
             addr + 12);
  }
  leaffunc = 1;
  loc = 0;
}

/* generate function epilog */
ST_FUNC void gfunc_epilog(void)
{
  int diff;

  /* softfp: 浮動小数点の戻り値は r0 (・r1) で返す */
  if (is_float(func_vt.t)) {
    spr_r(SPR_VMOVW, 0, 0, 0, 0);
    if ((func_vt.t & VT_BTYPE) != VT_FLOAT)
      spr_r(SPR_VMOVW, 1, 0, 0, 1);
  }
  /* restore fp, sp, pc */
  spr_i(SPR_LDW, LR, FP, 8);
  spr_i(SPR_LDW, AT, FP, 4);
  spr_i(SPR_LDW, FP, FP, 0);
  spr_mov(SP, AT);
  spr_r(SPR_RET, 0, LR, 0, 0);

  diff = (-loc + 3) & -4;
  if(!leaffunc)
    diff = ((diff + 11) & -8) - 4;
  if(diff > 0) {
    unsigned char *ptr = cur_text_section->data + func_sub_sp_offset;
    if (fits14(-diff))
      write32le(ptr, enc_i(SPR_ADDI, SP, FP, -diff));
    else {
      write32le(ptr, enc_i(SPR_LIW, AT, 0, 0));
      write32le(ptr + 4, (uint32_t)diff);
      write32le(ptr + 8, enc_r(SPR_ALU, SP, FP, AT, A_SUB));
    }
  }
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
    o((uint32_t)SPR_B << 24 | ((uint32_t)(diff >> 2) & 0xffffff));
}

ST_FUNC int gjmp_cond(int op, int t)
{
    if (nocode_wanted)
        return t;
    /* 条件が合わなければ次の B を飛ばす */
    spr_i(SPR_BCC, mapcc(op) ^ 1, 0, 2);
    return gjmp(t);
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

static int is_const(SValue *sv)
{
    return (sv->r & (VT_VALMASK | VT_LVAL | VT_SYM)) == VT_CONST;
}

/* generate an integer binary operation */
ST_FUNC void gen_opi(int op)
{
  int fn = -1, c, rev = 0, is_cmp = 0;
  uint32_t r, fr;

  switch(op) {
    case '+': fn = A_ADD; break;
    case TOK_ADDC1: fn = A_ADDS; break;     /* add with carry generation */
    case '-': fn = A_SUB; rev = 1; break;
    case TOK_SUBC1: fn = A_SUBS; rev = 1; break;
    case TOK_ADDC2: fn = A_ADC; break;      /* add with carry use */
    case TOK_SUBC2: fn = A_SBC; rev = 1; break;
    case '&': fn = A_AND; break;
    case '^': fn = A_XOR; break;
    case '|': fn = A_OR; break;
    case '*':
    case '/':
    case TOK_PDIV:
    case TOK_UDIV:
    case '%':
    case TOK_UMOD: {
      uint32_t a, b;
      gv2(RC_INT, RC_INT);
      a = intr(vtop[-1].r);
      b = intr(vtop[0].r);
      vtop--;
      switch (op) {
      case '*': spr_alu(A_MUL, a, a, b); break;
      case '/': case TOK_PDIV: spr_alu(A_SDIV, a, a, b); break;
      case TOK_UDIV: spr_alu(A_UDIV, a, a, b); break;
      case '%':
        spr_alu(A_SDIV, AT, a, b);
        spr_alu(A_MUL, AT, AT, b);
        spr_alu(A_SUB, a, a, AT);
        break;
      default:
        spr_alu(A_UDIV, AT, a, b);
        spr_alu(A_MUL, AT, AT, b);
        spr_alu(A_SUB, a, a, AT);
        break;
      }
      return;
    }
    case TOK_SHL:
    case TOK_SHR:
    case TOK_SAR: {
      int kind = op == TOK_SHL ? 0 : op == TOK_SHR ? 1 : 2;
      if ((vtop->r & VT_VALMASK) == VT_CMP ||
          (vtop->r & (VT_VALMASK & ~1)) == VT_JMP)
        gv(RC_INT);
      vswap();
      r = intr(gv(RC_INT));
      vswap();
      if (is_const(vtop)) {
        fr = intr(vtop[-1].r = get_reg_ex(RC_INT, regmask(vtop[-1].r)));
        c = vtop->c.i & 0x1f;
        spr_r(SPR_SHI, fr, r, 0, c | kind << 6);
      } else {
        fr = intr(gv(RC_INT));
        c = intr(vtop[-1].r = get_reg_ex(RC_INT, two2mask(vtop->r, vtop[-1].r)));
        spr_alu(kind == 0 ? A_SHL : kind == 1 ? A_SHR : A_SAR, c, r, fr);
      }
      vtop--;
      return;
    }
    case TOK_UMULL: {
      uint32_t hi;
      gv2(RC_INT, RC_INT);
      hi = intr(vtop[-1].r2 = get_reg(RC_INT));
      c = vtop[-1].r;
      vtop[-1].r = get_reg_ex(RC_INT, regmask(c));
      vtop--;
      spr_alu(A_MULHU, hi, intr(c), intr(vtop[1].r));
      spr_alu(A_MUL, intr(vtop->r), intr(c), intr(vtop[1].r));
      return;
    }
    default:
      fn = A_SUBS; /* 比べる: フラグだけ決める */
      is_cmp = 1;
      break;
  }

  /* 定数 - x は、入れ替えて (x を左に) 逆向きに引く */
  if (rev && is_const(&vtop[-1]))
    vswap();
  else
    rev = 0;
  if ((vtop->r & VT_VALMASK) == VT_CMP ||
      (vtop->r & (VT_VALMASK & ~1)) == VT_JMP)
    gv(RC_INT);
  vswap();
  c = intr(gv(RC_INT));
  vswap();
  if (is_const(vtop)) {
    /* 先に置き場所を決める (決めるときに書き出しが起き、AT を使うことがあるため) */
    if (is_cmp)
      r = AT;
    else
      r = intr(vtop[-1].r = get_reg_ex(RC_INT, regmask(vtop[-1].r)));
    spr_movimm(AT, (uint32_t)vtop->c.i);
    fr = AT;
  } else {
    fr = intr(gv(RC_INT));
    if (is_cmp)
      r = AT;
    else
      r = intr(vtop[-1].r = get_reg_ex(RC_INT, two2mask(vtop->r, vtop[-1].r)));
  }
  if (rev)
    spr_alu(fn, r, fr, c);
  else
    spr_alu(fn, r, c, fr);
  vtop--;
  if (op >= TOK_ULT && op <= TOK_GT)
    vset_VT_CMP(op);
}

static int is_zero(int i)
{
  if((vtop[i].r & (VT_VALMASK | VT_LVAL | VT_SYM)) != VT_CONST)
    return 0;
  if (vtop[i].type.t == VT_FLOAT)
    return (vtop[i].c.f == 0.f);
  else if (vtop[i].type.t == VT_DOUBLE)
    return (vtop[i].c.d == 0.0);
  return (vtop[i].c.ld == 0.l);
}

/* generate a floating point operation 'v = t1 op t2' instruction. */
ST_FUNC void gen_opf(int op)
{
  int fop = 0, dbl, fneg = 0, r, m, n = 0, mask;
  dbl = (vtop->type.t & VT_BTYPE) != VT_FLOAT;
  switch(op) {
    case '+':
      if(is_zero(-1))
        vswap();
      if(is_zero(0)) {
        vtop--;
        return;
      }
      fop = 0;
      break;
    case '-':
      fop = 1;
      if(is_zero(0)) {
        vtop--;
        return;
      }
      if(is_zero(-1)) {
        fop = 4; /* 符号を反転 */
        vswap();
        vtop--;
        fneg=1;
      }
      break;
    case '*':
      fop = 2;
      break;
    case '/':
      fop = 3;
      break;
    default:
      if(op < TOK_ULT || op > TOK_GT) {
        tcc_error("unknown fp op %x!",op);
        return;
      }
      if(is_zero(-1)) {
        vswap();
        switch(op) {
          case TOK_LT: op=TOK_GT; break;
          case TOK_GE: op=TOK_ULE; break;
          case TOK_LE: op=TOK_GE; break;
          case TOK_GT: op=TOK_ULT; break;
        }
      }
      if(is_zero(0)) {
        vtop--;
        spr_r(SPR_FCMP, 0, vfpr(gv(RC_FLOAT)), 0, dbl << 3 | 1 << 5);
      } else {
        gv2(RC_FLOAT,RC_FLOAT);
        spr_r(SPR_FCMP, 0, vfpr(vtop[-1].r), vfpr(vtop[0].r), dbl << 3);
        vtop--;
      }
      /* フラグの決まり方は ARM の VFP と同じ (順序が付かないときは C と V が立つ) */
      switch(op) {
        case TOK_LE: op=TOK_ULE; break;
        case TOK_LT: op=TOK_ULT; break;
        case TOK_UGE: op=TOK_GE; break;
        case TOK_UGT: op=TOK_GT; break;
      }
      vset_VT_CMP(op);
      return;
  }
  r=gv(RC_FLOAT);
  m=vfpr(r);
  mask=regmask(r);
  if(!fneg) {
    int r2;
    vswap();
    r2=gv(RC_FLOAT);
    n=vfpr(r2);
    mask|=regmask(r2);
  }
  vtop->r=get_reg_ex(RC_FLOAT,mask);
  if(!fneg)
    vtop--;
  spr_r(SPR_FALU, vfpr(vtop->r), n, m, fop | dbl << 3);
}

ST_FUNC void gen_cvt_itof(int t)
{
  uint32_t r, r2;
  int bt;
  bt=vtop->type.t & VT_BTYPE;
  if(bt == VT_INT || bt == VT_SHORT || bt == VT_BYTE) {
    r=intr(gv(RC_INT));
    r2=vfpr(vtop->r=get_reg(RC_FLOAT));
    spr_r(SPR_SCVTF, r2, r, 0, !!(vtop->type.t & VT_UNSIGNED) | ((t & VT_BTYPE) != VT_FLOAT) << 2);
    return;
  } else if(bt == VT_LLONG) {
    int func;
    CType *func_type = 0;
    if((t & VT_BTYPE) == VT_FLOAT) {
      func_type = &func_float_type;
      if(vtop->type.t & VT_UNSIGNED)
        func=TOK___floatundisf;
      else
        func=TOK___floatdisf;
    } else {
      func_type = &func_double_type;
      if(vtop->type.t & VT_UNSIGNED)
        func=TOK___floatundidf;
      else
        func=TOK___floatdidf;
    }
    vpushsym(func_type, external_helper_sym(func));
    vswap();
    gfunc_call(1);
    vpushi(0);
    vtop->r=TREG_F0;
    return;
  }
  tcc_error("unimplemented gen_cvt_itof %x!",vtop->type.t);
}

ST_FUNC void gen_cvt_ftoi(int t)
{
  uint32_t r, r2;
  int u, func = 0;
  u=t&VT_UNSIGNED;
  t&=VT_BTYPE;
  r2=vtop->type.t & VT_BTYPE;
  if(t==VT_INT) {
    int srcd = r2 != VT_FLOAT;
    r=vfpr(gv(RC_FLOAT));
    r2=intr(vtop->r=get_reg(RC_INT));
    spr_r(SPR_FCVTZ, r2, r, 0, !!u | srcd << 2);
    return;
  } else if(t == VT_LLONG) {
    if(r2 == VT_FLOAT)
      func=TOK___fixsfdi;
    else
      func=TOK___fixdfdi;
  }
  if(func) {
    vpush_helper_func(func);
    vswap();
    gfunc_call(1);
    vpushi(0);
    if(t == VT_LLONG)
      vtop->r2 = REG_IRE2;
    vtop->r = REG_IRET;
    return;
  }
  tcc_error("unimplemented gen_cvt_ftoi!");
}

ST_FUNC void gen_cvt_ftof(int t)
{
  if(((vtop->type.t & VT_BTYPE) == VT_FLOAT) != ((t & VT_BTYPE) == VT_FLOAT)) {
    uint32_t r = vfpr(gv(RC_FLOAT));
    spr_r(SPR_FCVT, r, r, 0, (vtop->type.t & VT_BTYPE) == VT_FLOAT ? 0 : 1);
  }
}

/* increment tcov counter (64bit) */
ST_FUNC void gen_increment_tcov (SValue *sv)
{
  int r1, r2;

  vpushv(sv);
  vtop->r = r1 = get_reg(RC_INT);
  r2 = get_reg(RC_INT);
  spr_sym(intr(r1), sv->sym, 0);
  spr_i(SPR_LDW, intr(r2), intr(r1), 0);
  spr_movimm(AT, 1);
  spr_alu(A_ADDS, intr(r2), intr(r2), AT);
  spr_i(SPR_STW, intr(r2), intr(r1), 0);
  spr_i(SPR_LDW, intr(r2), intr(r1), 4);
  spr_movimm(AT, 0);
  spr_alu(A_ADC, intr(r2), intr(r2), AT);
  spr_i(SPR_STW, intr(r2), intr(r1), 4);
  vpop();
}

ST_FUNC void ggoto(void)
{
  gcall_or_jmp(1);
  vtop--;
}

ST_FUNC void gen_clear_cache(void)
{
    gv2(RC_INT, RC_INT);
    vtop -= 2;
}

ST_FUNC void gen_vla_sp_save(int addr) {
    SValue v;
    v.type.t = VT_PTR;
    v.r = VT_LOCAL | VT_LVAL;
    v.c.i = addr;
    store(TREG_SP, &v);
}

ST_FUNC void gen_vla_sp_restore(int addr) {
    SValue v;
    v.type.t = VT_PTR;
    v.r = VT_LOCAL | VT_LVAL;
    v.c.i = addr;
    load(TREG_SP, &v);
}

ST_FUNC void gen_vla_alloc(CType *type, int align) {
    int r;
    r = intr(gv(RC_INT));
    spr_alu(A_SUB, r, SP, r);
    if (align < 8)
        align = 8;
    if (align & (align - 1))
        tcc_error("alignment is not a power of 2: %i", align);
    spr_movimm(AT, -align);
    spr_alu(A_AND, SP, r, AT);
    vpop();
}

/* end of SPR32 code generator */
/*************************************************************/
#endif
/*************************************************************/
