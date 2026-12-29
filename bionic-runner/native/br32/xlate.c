/*
 * br32: 32bit の ARM のコード → AArch64 のコード (前もってすべて翻訳する)。
 * 決まりは xlate.h を見ること。翻訳できない命令は、仮想 CPU (interp.c) で 1 つだけ動かす呼び出しにする。
 */
#include <stdlib.h>
#include <string.h>
#include "xlate.h"
#include "a64.h"
#include "cpu.h"

#define FN 8
#define FZ 4
#define FC 2
#define FV 1

/* 使い捨てのレジスタ */
#define T15 15
#define T16 16
#define T17 17
#define TPC 21   /* pc の値 (rn) */
#define TPC2 25  /* pc の値 (rm) */
#define TOLD 22  /* もとのフラグ */
#define TNEW 23
#define TCAR 24
#define TF0 16   /* 浮動小数点の使い捨て (v16〜v18) */
#define TF1 17
#define TF2 18

typedef struct { u32 *k; u32 *v; u32 cap, n; } map_t;

typedef struct { u32 at; u32 key; } fix_t;

struct xl_priv {
    map_t done;     /* key → コードの位置 (4 バイト単位) */
    map_t ents;     /* 入口にした key */
    u32 *work;
    u32 nwork, capwork;
    fix_t *fix;
    u32 nfix, capfix;
    /* いまの命令 */
    const insn_t *in;
    int T;
};

/* ------------------------------------------------------------------ 表 */

static u32 hk(u32 k) { return k * 0x9E3779B1u; }

static void map_init(map_t *m, u32 cap) {
    m->cap = cap;
    m->n = 0;
    m->k = calloc(cap, 4);
    m->v = calloc(cap, 4);
}

static int map_get(const map_t *m, u32 key, u32 *val) {
    u32 i = hk(key + 1) & (m->cap - 1);
    for (;;) {
        if (m->k[i] == 0) return 0;
        if (m->k[i] == key + 1) { if (val) *val = m->v[i]; return 1; }
        i = (i + 1) & (m->cap - 1);
    }
}

static void map_put(map_t *m, u32 key, u32 val);

static void map_grow(map_t *m) {
    map_t n;
    map_init(&n, m->cap * 2);
    for (u32 i = 0; i < m->cap; i++) if (m->k[i]) map_put(&n, m->k[i] - 1, m->v[i]);
    free(m->k);
    free(m->v);
    *m = n;
}

static void map_put(map_t *m, u32 key, u32 val) {
    if ((m->n + 1) * 2 > m->cap) map_grow(m);
    u32 i = hk(key + 1) & (m->cap - 1);
    for (;;) {
        if (m->k[i] == 0) { m->k[i] = key + 1; m->v[i] = val; m->n++; return; }
        if (m->k[i] == key + 1) { m->v[i] = val; return; }
        i = (i + 1) & (m->cap - 1);
    }
}

/* ------------------------------------------------------------------ 出す */

static void E(xl_t *x, u32 w) {
    if (x->ncode == x->capcode) {
        x->capcode = x->capcode ? x->capcode * 2 : 65536;
        x->code = realloc(x->code, (size_t) x->capcode * 4);
    }
    x->code[x->ncode++] = w;
}

static void push_work(xl_t *x, u32 key) {
    struct xl_priv *p = x->p;
    if (map_get(&p->done, key, NULL)) return;
    if (p->nwork == p->capwork) {
        p->capwork = p->capwork ? p->capwork * 2 : 1024;
        p->work = realloc(p->work, p->capwork * 4);
    }
    p->work[p->nwork++] = key;
}

void xl_add_entry(xl_t *x, u32 key) {
    struct xl_priv *p = x->p;
    if (!map_get(&p->ents, key, NULL)) map_put(&p->ents, key, 1);
    push_work(x, key);
}

/* key へ飛ぶ b (あとで場所を入れる) */
static void emit_b_key(xl_t *x, u32 key) {
    struct xl_priv *p = x->p;
    if (p->nfix == p->capfix) {
        p->capfix = p->capfix ? p->capfix * 2 : 4096;
        p->fix = realloc(p->fix, p->capfix * sizeof(fix_t));
    }
    p->fix[p->nfix].at = x->ncode;
    p->fix[p->nfix].key = key;
    p->nfix++;
    E(x, a_b(0));
    push_work(x, key);
    if (!map_get(&p->ents, key, NULL)) map_put(&p->ents, key, 1);
}

static void mov32(xl_t *x, int rd, u32 v) {
    if ((v >> 16) == 0) E(x, a_movz(0, rd, v, 0));
    else if ((v & 0xffff) == 0) E(x, a_movz(0, rd, v >> 16, 1));
    else if ((~v >> 16) == 0) E(x, a_movn(0, rd, ~v & 0xffff, 0));
    else if ((~v & 0xffff) == 0) E(x, a_movn(0, rd, (~v >> 16) & 0xffff, 1));
    else {
        E(x, a_movz(0, rd, v & 0xffff, 0));
        E(x, a_movk(0, rd, v >> 16, 1));
    }
}

/* rd = 置き場所 + v (ゲストの本当の番地) */
static void gaddr(xl_t *x, int rd, u32 v) {
    if (v < 4096) E(x, a_addsub_i(0, 0, 0, rd, 20, v, 0));
    else if (v < (1u << 24)) {
        E(x, a_addsub_i(0, 0, 0, rd, 20, v >> 12, 1));
        if (v & 0xfff) E(x, a_addsub_i(0, 0, 0, rd, rd, v & 0xfff, 0));
    } else {
        mov32(x, T17, v);
        E(x, a_addsub_r(0, 0, 0, rd, 20, T17, 0, 0));
    }
}

static u32 pcval(xl_t *x) {
    const insn_t *in = x->p->in;
    return in->addr + (in->thumb ? 4 : 8);
}

/* ゲストのレジスタ r を読むホストのレジスタ (r15 なら scratch に作る) */
static int rreg(xl_t *x, int r, int scratch) {
    if (r != 15) return r;
    gaddr(x, scratch, pcval(x));
    return scratch;
}

/* 飛び先を探す (w16 = 番地 | T) */
static void emit_dispatch(xl_t *x) {
    E(x, a_b((s32) (XL_STUB_DISPATCH - (s32) x->ncode * 4)));
}

/* reg の値を pc に書く。mode: 0 = bit0 で Thumb/ARM、1 = Thumb のまま、2 = ARM のまま */
static void emit_write_pc(xl_t *x, int reg, int mode) {
    if (mode == 1) E(x, a_logic_i(1, 0, T16, reg, 0, 0, 0));          /* orr w16, reg, #1 */
    else if (mode == 2) E(x, a_logic_i(0, 0, T16, reg, 0, 30, 29));   /* and w16, reg, #~3 */
    else if (reg != T16) E(x, a_logic_r(1, 0, 0, T16, RZR, reg, 0, 0));
    emit_dispatch(x);
}

/* 仮想 CPU で 1 つだけ動かす */
u32 xl_fb_count[OP_COUNT]; /* 数え (どの命令が仮想 CPU へ行くか) */

static void emit_fallback(xl_t *x) {
    const insn_t *in = x->p->in;
    xl_fb_count[in->op]++;
    gaddr(x, T16, in->addr | (in->thumb ? 1u : 0u));
    E(x, a_movz(0, 26, in->in_it ? 1 : 0, 0)); /* 入口 (stub) は x17 を使うので x26 で渡す */
    E(x, a_bl((s32) (XL_STUB_FALLBACK - (s32) x->ncode * 4)));
    x->n_fallback++;
}

/* ------------------------------------------------------------------ フラグを使うか (前もって調べる) */

static int cond_reads(int cond) {
    switch (cond >> 1) {
        case 0: return FZ;
        case 1: return FC;
        case 2: return FN;
        case 3: return FV;
        case 4: return FC | FZ;
        case 5: return FN | FV;
        case 6: return FZ | FN | FV;
        default: return 0;
    }
}

static int decode_at(xl_t *x, u32 pc, int T, u32 it, insn_t *in) {
    if (pc < x->code_lo || pc + 4 > x->code_hi || pc + 4 > x->size) return 0;
    if (T) {
        u16 h1, h2 = 0;
        memcpy(&h1, x->img + pc, 2);
        if (thumb32(h1)) memcpy(&h2, x->img + pc + 2, 2);
        in->in_it = (u8) ((it & 0xf) != 0);
        in->cond = (u8) (in->in_it ? (it >> 4) & 15 : 14);
        dec_thumb(h1, h2, pc, in);
    } else {
        u32 w;
        memcpy(&w, x->img + pc, 4);
        dec_arm(w, pc, in);
    }
    return 1;
}

static u32 it_next(u32 it) {
    if ((it & 7) == 0) return 0;
    return (it & 0xe0) | ((it << 1) & 0x1f);
}

static int is_arith(int op) {
    return op == OP_ADD || op == OP_SUB || op == OP_RSB || op == OP_ADC || op == OP_SBC || op == OP_RSC || op == OP_CMP || op == OP_CMN;
}

static int is_logic(int op) {
    return op == OP_AND || op == OP_EOR || op == OP_ORR || op == OP_BIC || op == OP_ORN || op == OP_MOV || op == OP_MVN || op == OP_TST || op == OP_TEQ;
}

/* pc から先で、want のフラグが読まれるか */
static int live_from(xl_t *x, u32 pc, int T, u32 it, int want, int budget, int depth) {
    insn_t in;
    while (budget-- > 0) {
        if (!decode_at(x, pc, T, it, &in)) return want;
        int cond = in.cond;
        int reads = cond_reads(cond);
        int op = in.op;
        if (op == OP_ADC || op == OP_SBC || op == OP_RSC) reads |= FC;
        if ((op >= OP_AND && op <= OP_ORN) && in.o.kind == O_REG && in.o.shtype == SH_RRX) reads |= FC;
        if (op == OP_MRS || op == OP_SVC || op == OP_UNDEF || op == OP_UDF || op == OP_BKPT) reads |= FN | FZ | FC | FV;
        if (reads & want) return want;
        int uncond = cond >= 14;
        if (uncond) {
            int writes = 0;
            if ((is_arith(op) && in.s) || op == OP_CMP || op == OP_CMN) writes = FN | FZ | FC | FV;
            else if (is_logic(op) && in.s) writes = FN | FZ;
            else if ((op == OP_MUL || op == OP_MLA) && in.s) writes = FN | FZ;
            else if (op == OP_MSR && (in.imm2 & 8)) writes = FN | FZ | FC | FV;
            else if (op == OP_VMRS && in.rd == 15) writes = FN | FZ | FC | FV;
            want &= ~writes;
            if (!want) return 0;
        }
        u32 nit = T ? it_next(it) : 0;
        if (op == OP_IT) nit = in.imm;
        /* 分岐 */
        if (op == OP_BL || op == OP_BLX_REG) {
            if (uncond) return 0;  /* 呼び出しの先ではフラグは決まっていない */
        } else if (op == OP_BX || op == OP_TBB || op == OP_TBH ||
                   ((op == OP_LDM) && (in.list & 0x8000)) || (op == OP_LDR && in.rd == 15) ||
                   ((op >= OP_AND && op <= OP_ORN) && in.rd == 15 && op != OP_TST && op != OP_TEQ && op != OP_CMP && op != OP_CMN)) {
            if (uncond) return 0;
        } else if (op == OP_B) {
            if (uncond) {
                pc = in.target;
                it = 0;
                continue;
            }
            if (depth > 0 && live_from(x, in.target, T, 0, want, budget / 2, depth - 1)) return want;
            if (depth <= 0) return want;
        } else if (op == OP_CBZ || op == OP_CBNZ) {
            if (depth > 0 && live_from(x, in.target, T, 0, want, budget / 2, depth - 1)) return want;
            if (depth <= 0) return want;
        }
        pc += in.len;
        it = nit;
    }
    return want;
}

/* ------------------------------------------------------------------ フラグ (論理の命令) */

/* 論理の命令のあとのフラグ: N,Z は res から、C は car (-1 ならそのまま、-2 なら TCAR のレジスタ、0/1 は決まった値)、V はそのまま。
   TOLD に前のフラグを入れておくこと */
static void emit_logic_flags(xl_t *x, int res, int car) {
    E(x, a_logic_r(3, 0, 0, RZR, res, res, 0, 0)); /* tst res, res */
    E(x, a_mrs_nzcv(TNEW));
    E(x, a_bfxil(1, TNEW, TOLD, 0, 30));           /* 下の 30bit (C,V など) はもとのまま */
    if (car == -2) E(x, a_bfi(1, TNEW, TCAR, 29, 1));
    else if (car == 0 || car == 1) {
        if (car) E(x, a_logic_i(1, 1, TNEW, TNEW, 1, 35, 0));  /* orr x, x, #(1<<29) */
        else E(x, a_logic_i(0, 1, TNEW, TNEW, 1, 34, 62));     /* and x, x, #~(1<<29) */
    }
    E(x, a_msr_nzcv(TNEW));
}

/* オペランド 2 のシフトの C (O_REG、即値のシフト) を TCAR に。変えないなら -1、決まった値ならその値 */
static int emit_shift_carry(xl_t *x, int rm) {
    const insn_t *in = x->p->in;
    const op2_t *o = &in->o;
    if (o->kind == O_IMM) return o->carry;
    int n = o->shamt;
    switch (o->shtype) {
        case SH_LSL:
            if (n == 0) return -1;
            E(x, a_ubfx(TCAR, rm, 32 - n, 1));
            return -2;
        case SH_LSR: case SH_ASR: case SH_ROR:
            E(x, a_ubfx(TCAR, rm, n - 1, 1));
            return -2;
        default: /* RRX */
            E(x, a_ubfx(TCAR, rm, 0, 1));
            return -2;
    }
}

/* ------------------------------------------------------------------ オペランド 2 */

/* O_REG の即値シフトを dst に作る。そのまま使えるなら rm を返す */
static int emit_shift_imm(xl_t *x, int dst, int rm, int type, int n) {
    switch (type) {
        case SH_LSL:
            if (n == 0) return rm;
            E(x, a_lsl_i(0, dst, rm, n));
            return dst;
        case SH_LSR:
            if (n >= 32) return RZR;
            E(x, a_lsr_i(0, dst, rm, n));
            return dst;
        case SH_ASR:
            E(x, a_asr_i(0, dst, rm, n >= 32 ? 31 : n));
            return dst;
        case SH_ROR:
            E(x, a_extr(0, dst, rm, rm, n & 31));
            return dst;
        default: /* RRX: (C << 31) | (rm >> 1) */
            E(x, a_mrs_nzcv(T17));
            E(x, a_ubfx(T17, T17, 29, 1));
            E(x, a_lsr_i(0, dst, rm, 1));
            E(x, a_logic_r(1, 0, 0, dst, dst, T17, 0, 31));
            return dst;
    }
}

/* オペランド 2 の値をレジスタに (w15 か、もとのレジスタ・wzr) */
static int emit_op2(xl_t *x) {
    const insn_t *in = x->p->in;
    const op2_t *o = &in->o;
    if (o->kind == O_IMM) {
        if (o->imm == 0) return RZR;
        mov32(x, T15, o->imm);
        return T15;
    }
    int rm = rreg(x, o->rm, TPC2);
    if (o->kind == O_REG) return emit_shift_imm(x, T15, rm, o->shtype, o->shamt);
    /* レジスタで量 (下の 8bit)。32 以上は 0 (ASR は符号) */
    int rs = rreg(x, o->rs, TPC);
    E(x, a_logic_i(0, 0, T16, rs, 0, 0, 7)); /* and w16, rs, #0xff */
    switch (o->shtype) {
        case SH_ROR:
            E(x, a_shiftv(3, 0, T15, rm, T16));
            return T15;
        case SH_ASR:
            E(x, a_shiftv(2, 0, T15, rm, T16));
            E(x, a_lsr_i(0, T17, T16, 5));
            E(x, a_cbz(0, 0, T17, 8));
            E(x, a_asr_i(0, T15, rm, 31));
            return T15;
        default:
            E(x, a_shiftv(o->shtype == SH_LSL ? 0 : 1, 0, T15, rm, T16));
            E(x, a_lsr_i(0, T17, T16, 5));
            E(x, a_cbz(0, 0, T17, 8));
            E(x, a_movz(0, T15, 0, 0));
            return T15;
    }
}

/* ------------------------------------------------------------------ データ処理 */

static int imm12_fits(u32 v, u32 *imm, int *lsl) {
    if (v < 4096) { *imm = v; *lsl = 0; return 1; }
    if ((v & 0xfff) == 0 && v < (1u << 24)) { *imm = v >> 12; *lsl = 1; return 1; }
    return 0;
}

static int emit_dp(xl_t *x, int live) {
    const insn_t *in = x->p->in;
    int op = in->op;
    int setf = in->s && live;
    int cmp = op == OP_TST || op == OP_TEQ || op == OP_CMP || op == OP_CMN; /* rd は使わない (15 のことがある) */
    int rd = in->rd == 15 ? T16 : in->rd;
    const op2_t *o = &in->o;
    if ((op == OP_TST || op == OP_TEQ) && !live) return 0;
    if (in->s && in->rd == 15 && !cmp) { emit_fallback(x); return 0; }
    /* RRX・レジスタの量のシフトで、フラグも要る: 仮想 CPU へ */
    if (setf && o->kind == O_REGREG) { emit_fallback(x); return 0; }
    if (is_arith(op)) {
        int rn = 0;
        if (op != OP_RSB && op != OP_RSC) {
            rn = rreg(x, in->rn, TPC);
            if (in->rn == 15 && in->imm2) { /* adr: pc を 4 の倍数に */
                gaddr(x, TPC, pcval(x) & ~3u);
                rn = TPC;
            }
        }
        int dst = (op == OP_CMP || op == OP_CMN) ? RZR : rd;
        int sub = op == OP_SUB || op == OP_CMP || op == OP_RSB || op == OP_RSC || op == OP_SBC;
        int carry_op = op == OP_ADC || op == OP_SBC || op == OP_RSC;
        int fset = setf || op == OP_CMP || op == OP_CMN;
        if (!carry_op && op != OP_RSB) {
            u32 imm;
            int lsl;
            if (o->kind == O_IMM && dst != RZR && imm12_fits(o->imm, &imm, &lsl)) {
                E(x, a_addsub_i(sub, fset, 0, dst, rn, imm, lsl));
            } else if (o->kind == O_IMM && dst == RZR && imm12_fits(o->imm, &imm, &lsl)) {
                /* cmp・cmn: rd = 31 は wzr として使える (即値の形の adds/subs) */
                E(x, a_addsub_i(sub, 1, 0, RZR, rn, imm, lsl));
            } else if (o->kind == O_IMM && !fset && imm12_fits(-o->imm, &imm, &lsl)) {
                E(x, a_addsub_i(!sub, 0, 0, dst, rn, imm, lsl));
            } else if (o->kind == O_REG && o->shtype <= SH_ASR && o->shamt < 32) {
                int rm = rreg(x, o->rm, TPC2);
                E(x, a_addsub_r(sub, fset, 0, dst, rn, rm, o->shtype, o->shamt));
            } else {
                int v = emit_op2(x);
                E(x, a_addsub_r(sub, fset, 0, dst, rn, v, 0, 0));
            }
        } else if (op == OP_RSB) {
            int v = emit_op2(x);
            if (v == RZR) { /* 0 − rn */
                int rn2 = rreg(x, in->rn, TPC);
                E(x, a_addsub_r(1, fset, 0, dst, RZR, rn2, 0, 0));
            } else {
                int rn2 = rreg(x, in->rn, TPC);
                E(x, a_addsub_r(1, fset, 0, dst, v, rn2, 0, 0));
            }
        } else {
            int v = emit_op2(x);
            if (op == OP_RSC) {
                int rn2 = rreg(x, in->rn, TPC);
                E(x, a_adc(1, fset, 0, dst, v, rn2));
            } else {
                E(x, a_adc(op == OP_SBC, fset, 0, dst, rn, v));
            }
        }
        if (in->rd == 15 && dst != RZR) { emit_write_pc(x, T16, in->thumb ? 1 : 0); return 1; }
        return 0;
    }
    /* 論理 */
    int car = -1;
    int dst = (op == OP_TST || op == OP_TEQ) ? T16 : rd;
    if (setf || op == OP_TST || op == OP_TEQ) {
        E(x, a_mrs_nzcv(TOLD));
        if (o->kind != O_REGREG) {
            if (o->kind == O_IMM) car = o->carry;
            else car = emit_shift_carry(x, rreg(x, o->rm, TPC2));
        }
    }
    int rn = (op == OP_MOV || op == OP_MVN) ? RZR : rreg(x, in->rn, TPC);
    int opc, neg;
    switch (op) {
        case OP_AND: case OP_TST: opc = 0; neg = 0; break;
        case OP_BIC: opc = 0; neg = 1; break;
        case OP_ORR: case OP_MOV: opc = 1; neg = 0; break;
        case OP_ORN: case OP_MVN: opc = 1; neg = 1; break;
        default: opc = 2; neg = 0; break; /* EOR・TEQ */
    }
    if (o->kind == O_REG && o->shtype != SH_RRX && o->shamt < 32) {
        int rm = rreg(x, o->rm, TPC2);
        E(x, a_logic_r(opc, neg, 0, dst, rn, rm, o->shtype, o->shamt & 31));
    } else {
        int v = emit_op2(x);
        E(x, a_logic_r(opc, neg, 0, dst, rn, v, 0, 0));
    }
    if (setf || op == OP_TST || op == OP_TEQ) emit_logic_flags(x, dst, car);
    if (in->rd == 15 && op != OP_TST && op != OP_TEQ) { emit_write_pc(x, T16, in->thumb ? 1 : 0); return 1; }
    return 0;
}

/* ------------------------------------------------------------------ 読み書き */

/* 番地を作る。access: 読み書きする番地のレジスタ (x)、imm_ok: そのまま即値で書けるなら 1 を返し *off に。
   wb: 書き戻しの値を T17 に作るか */
typedef struct { int base; s32 off; int has_off; } ea_t;

static void emit_ea(xl_t *x, ea_t *ea, int kind, int need_wb) {
    const insn_t *in = x->p->in;
    const addr_t *a = &in->a;
    ea->has_off = 0;
    ea->off = 0;
    if (a->rn == 15) {
        /* pc からの番地 (literal) は決まっているので、まとめて作る */
        u32 base = pcval(x) & ~3u;
        if (!a->reg) {
            u32 v = a->up ? base + a->imm : base - a->imm;
            gaddr(x, T16, v);
            ea->base = T16;
            return;
        }
        gaddr(x, TPC, base);
    }
    int rn = a->rn == 15 ? TPC : a->rn;
    if (!a->reg) {
        s32 off = a->up ? (s32) a->imm : -(s32) a->imm;
        if (!need_wb && a->pre) {
            if (off == 0) { ea->base = rn; return; }
            if (kind >= 0 && ls_imm_ok(kind, off)) { ea->base = rn; ea->off = off; ea->has_off = 1; return; }
            if (kind >= 0 && off >= -256 && off < 256) { ea->base = rn; ea->off = off; ea->has_off = 2; return; }
        }
        /* w16 = rn ± imm */
        u32 imm;
        int lsl;
        u32 mag = a->imm;
        int dsub = !a->up;
        int target = a->pre ? T16 : T17;
        if (imm12_fits(mag, &imm, &lsl)) E(x, a_addsub_i(dsub, 0, 0, target, rn, imm, lsl));
        else {
            mov32(x, T17, mag);
            E(x, a_addsub_r(dsub, 0, 0, target, rn, T17, 0, 0));
        }
        if (a->pre) {
            ea->base = T16;
            if (need_wb) E(x, a_logic_r(1, 0, 0, T17, RZR, T16, 0, 0)); /* mov w17, w16 */
        } else {
            ea->base = rn;
        }
        return;
    }
    /* レジスタ (シフト付き) */
    int rm = a->rm == 15 ? rreg(x, 15, TPC2) : a->rm;
    int target = a->pre ? T16 : T17;
    if (a->shtype <= SH_ASR && a->shamt < 32) {
        E(x, a_addsub_r(!a->up, 0, 0, target, rn, rm, a->shtype, a->shamt));
    } else {
        int v = emit_shift_imm(x, T15, rm, a->shtype, a->shamt);
        E(x, a_addsub_r(!a->up, 0, 0, target, rn, v, 0, 0));
    }
    if (a->pre) {
        ea->base = T16;
        if (need_wb) E(x, a_logic_r(1, 0, 0, T17, RZR, T16, 0, 0));
    } else {
        ea->base = rn;
    }
}

static void emit_access(xl_t *x, int kind, int rt, const ea_t *ea) {
    if (ea->has_off == 1) E(x, a_ls_i(kind, rt, ea->base, (u32) ea->off));
    else if (ea->has_off == 2) E(x, a_ls_u(kind, rt, ea->base, ea->off));
    else E(x, a_ls_i(kind, rt, ea->base, 0));
}

static int emit_ldst(xl_t *x) {
    const insn_t *in = x->p->in;
    const addr_t *a = &in->a;
    int load = in->op == OP_LDR;
    int kind;
    if (in->size == 1) kind = load ? (in->sign ? LS_LDRSB : LS_LDRB) : LS_STRB;
    else if (in->size == 2) kind = load ? (in->sign ? LS_LDRSH : LS_LDRH) : LS_STRH;
    else kind = load ? LS_LDRW : LS_STRW;
    int wb = a->wback && a->rn != 15;
    ea_t ea;
    emit_ea(x, &ea, kind, wb);
    if (load) {
        int rt = in->rd == 15 ? T16 : in->rd;
        if (in->rd == 15 && ea.base == T16 && !ea.has_off) {
            emit_access(x, kind, T16, &ea);
        } else {
            emit_access(x, kind, rt, &ea);
        }
        if (wb && a->rn != in->rd) E(x, a_logic_r(1, 0, 0, a->rn, RZR, T17, 0, 0));
        if (in->rd == 15) { emit_write_pc(x, T16, 0); return 1; }
    } else {
        int rt = in->rd;
        if (rt == 15) {
            gaddr(x, TPC2, pcval(x));
            rt = TPC2;
        }
        emit_access(x, kind, rt, &ea);
        if (wb) E(x, a_logic_r(1, 0, 0, a->rn, RZR, T17, 0, 0));
    }
    return 0;
}

static int emit_ldrd(xl_t *x) {
    const insn_t *in = x->p->in;
    const addr_t *a = &in->a;
    int wb = a->wback && a->rn != 15;
    /* ldp は 2 つの番号が違うこと (stp は同じでもよい)。ldrd r0, r1, [r0] のような重なりも、ldp なら正しい */
    int load = in->op == OP_LDRD;
    if ((load && in->rd == in->rd2) || in->rd == 15 || in->rd2 == 15) { emit_fallback(x); return 0; }
    ea_t ea;
    emit_ea(x, &ea, -1, wb);
    E(x, a_ldp(load, 0, in->rd, in->rd2, ea.base, 0));
    if (wb && !(load && (a->rn == in->rd || a->rn == in->rd2))) E(x, a_logic_r(1, 0, 0, a->rn, RZR, T17, 0, 0));
    return 0;
}

static int emit_ldm(xl_t *x) {
    const insn_t *in = x->p->in;
    int load = in->op == OP_LDM;
    int n = __builtin_popcount(in->list);
    int rn = in->rn;
    if (rn == 15 || n == 0) { emit_fallback(x); return 0; }
    if (!load && (in->list & 0x8000)) { emit_fallback(x); return 0; }
    /* 始まりの番地 → w16 */
    s32 start;
    switch (in->mode) {
        case 0: start = 0; break;
        case 1: start = 4; break;
        case 2: start = -4 * n + 4; break;
        default: start = -4 * n; break;
    }
    if (start == 0) E(x, a_logic_r(1, 0, 0, T16, RZR, rn, 0, 0));
    else if (start > 0) E(x, a_addsub_i(0, 0, 0, T16, rn, (u32) start, 0));
    else E(x, a_addsub_i(1, 0, 0, T16, rn, (u32) -start, 0));
    int regs[16], k = 0;
    for (int i = 0; i < 16; i++) if ((in->list >> i) & 1) regs[k++] = i == 15 ? T17 : i;
    int i = 0;
    while (i < k) {
        if (i + 1 < k) {
            E(x, a_ldp(load, 0, regs[i], regs[i + 1], T16, 4 * i));
            i += 2;
        } else {
            E(x, a_ls_i(load ? LS_LDRW : LS_STRW, regs[i], T16, (u32) (4 * i)));
            i++;
        }
    }
    if (in->wback && !(load && ((in->list >> rn) & 1))) {
        if (in->mode & 2) E(x, a_addsub_i(1, 0, 0, rn, rn, (u32) (4 * n), 0));
        else E(x, a_addsub_i(0, 0, 0, rn, rn, (u32) (4 * n), 0));
    }
    if (load && (in->list & 0x8000)) {
        emit_write_pc(x, T17, 0);
        return 1;
    }
    return 0;
}

static int emit_excl(xl_t *x) {
    const insn_t *in = x->p->in;
    int base;
    if (in->rn == 15) { emit_fallback(x); return 0; }
    if (in->imm) {
        E(x, a_addsub_i(0, 0, 0, T16, in->rn, in->imm, 0));
        base = T16;
    } else {
        base = in->rn;
    }
    int sz = in->size == 1 ? 0 : in->size == 2 ? 1 : 2;
    if (in->op == OP_LDREX) {
        if (in->size == 8) E(x, a_ldxp_w(in->rd, in->rd2, base));
        else E(x, a_ldxr(sz, in->rd, base));
    } else {
        if (in->size == 8) E(x, a_stxp_w(T17, in->rd, in->rd2, base));
        else E(x, a_stxr(sz, T17, in->rd, base));
        E(x, a_logic_r(1, 0, 0, in->rs, RZR, T17, 0, 0));
    }
    return 0;
}

/* ------------------------------------------------------------------ VFP (レジスタは cpu_t の中) */

static u32 soff(int n) { return CPU_D + 4u * (u32) n; }
static u32 doff(int n) { return CPU_D + 8u * (u32) n; }

static void fld(xl_t *x, int dbl, int hreg, int greg) {
    if (dbl) E(x, a_ls_i(LS_LDRD, hreg, 19, doff(greg)));
    else E(x, a_ls_i(LS_LDRS, hreg, 19, soff(greg)));
}

static void fst(xl_t *x, int dbl, int hreg, int greg) {
    if (dbl) E(x, a_ls_i(LS_STRD, hreg, 19, doff(greg)));
    else E(x, a_ls_i(LS_STRS, hreg, 19, soff(greg)));
}

static int emit_vfp(xl_t *x) {
    const insn_t *in = x->p->in;
    int d = in->dbl;
    switch (in->vop) {
        case V_ADD: case V_SUB: case V_MUL: case V_DIV: case V_NMUL: {
            fld(x, d, TF0, in->vn);
            fld(x, d, TF1, in->vm);
            int op = in->vop == V_ADD ? 2 : in->vop == V_SUB ? 3 : in->vop == V_MUL ? 0 : in->vop == V_DIV ? 1 : 8;
            E(x, a_fp2(op, d, TF0, TF0, TF1));
            fst(x, d, TF0, in->vd);
            return 0;
        }
        case V_MLA: case V_MLS: case V_NMLA: case V_NMLS: {
            /* 掛け算と足し算は別々に丸める (fma ではない) */
            fld(x, d, TF0, in->vn);
            fld(x, d, TF1, in->vm);
            fld(x, d, TF2, in->vd);
            E(x, a_fp2(0, d, TF0, TF0, TF1)); /* p = a*b */
            switch (in->vop) {
                case V_MLA: E(x, a_fp2(2, d, TF2, TF2, TF0)); break;          /* acc + p */
                case V_MLS: E(x, a_fp2(3, d, TF2, TF2, TF0)); break;          /* acc − p */
                case V_NMLA: E(x, a_fp1(2, d, TF2, TF2)); E(x, a_fp2(3, d, TF2, TF2, TF0)); break; /* −acc − p */
                default: E(x, a_fp1(2, d, TF2, TF2)); E(x, a_fp2(2, d, TF2, TF2, TF0)); break;     /* −acc + p */
            }
            fst(x, d, TF2, in->vd);
            return 0;
        }
        case V_FMA: case V_FMS: case V_FNMA: case V_FNMS: {
            fld(x, d, TF0, in->vn);
            fld(x, d, TF1, in->vm);
            fld(x, d, TF2, in->vd);
            /* fma = acc + a*b、fms = acc − a*b、fnma = −acc − a*b、fnms = −acc + a*b */
            int o1 = in->vop == V_FNMA || in->vop == V_FNMS, o0 = in->vop == V_FMS || in->vop == V_FNMA;
            E(x, a_fma(o1, o0, d, TF2, TF0, TF1, TF2));
            fst(x, d, TF2, in->vd);
            return 0;
        }
        case V_MOVI:
            if (d) {
                mov32(x, T16, in->imm);
                E(x, a_lsl_i(1, T16, T16, 32));
                E(x, a_ls_i(LS_STRX, T16, 19, doff(in->vd)));
            } else {
                mov32(x, T16, in->imm);
                E(x, a_ls_i(LS_STRW, T16, 19, soff(in->vd)));
            }
            return 0;
        case V_MOV:
            if (d) { E(x, a_ls_i(LS_LDRX, T16, 19, doff(in->vm))); E(x, a_ls_i(LS_STRX, T16, 19, doff(in->vd))); }
            else { E(x, a_ls_i(LS_LDRW, T16, 19, soff(in->vm))); E(x, a_ls_i(LS_STRW, T16, 19, soff(in->vd))); }
            return 0;
        case V_ABS: case V_NEG: case V_SQRT:
            fld(x, d, TF0, in->vm);
            E(x, a_fp1(in->vop == V_ABS ? 1 : in->vop == V_NEG ? 2 : 3, d, TF0, TF0));
            fst(x, d, TF0, in->vd);
            return 0;
        case V_CMP: case V_CMPE: case V_CMPZ: case V_CMPEZ: {
            int z = in->vop == V_CMPZ || in->vop == V_CMPEZ;
            fld(x, d, TF0, in->vd);
            if (!z) fld(x, d, TF1, in->vm);
            E(x, a_mrs_nzcv(TOLD));
            E(x, a_fcmp(d, TF0, z ? 0 : TF1, z, in->vop == V_CMPE || in->vop == V_CMPEZ));
            E(x, a_mrs_nzcv(TNEW));
            E(x, a_msr_nzcv(TOLD));
            E(x, a_ls_i(LS_STRW, TNEW, 19, CPU_FPFLAGS));
            return 0;
        }
        case V_CVT_DS:
            /* dbl = 元が倍精度 */
            fld(x, d, TF0, in->vm);
            E(x, a_fcvt_sd(!d, TF0, TF0));
            fst(x, !d, TF0, in->vd);
            return 0;
        case V_CVT_FI:
            E(x, a_ls_i(LS_LDRW, T16, 19, soff(in->vm)));
            E(x, a_scvtf(!in->imm, d, TF0, T16));
            fst(x, d, TF0, in->vd);
            return 0;
        case V_CVT_IF:
            if (!((in->imm >> 1) & 1)) { emit_fallback(x); return 0; } /* vcvtr (丸め方は FPSCR) */
            fld(x, d, TF0, in->vm);
            E(x, a_fcvtz(!(in->imm & 1), d, T16, TF0));
            E(x, a_ls_i(LS_STRW, T16, 19, soff(in->vd)));
            return 0;
        default:
            emit_fallback(x);
            return 0;
    }
}

static int emit_vldst(xl_t *x) {
    const insn_t *in = x->p->in;
    int d = in->dbl;
    if (in->op == OP_VLDR || in->op == OP_VSTR) {
        int base;
        s32 off = (s32) in->imm;
        if (in->rn == 15) {
            gaddr(x, T16, (pcval(x) & ~3u) + (u32) off);
            base = T16;
            off = 0;
        } else {
            base = in->rn;
        }
        int lk = d ? LS_LDRX : LS_LDRW, sk = d ? LS_STRX : LS_STRW;
        u32 co = d ? doff(in->vd) : soff(in->vd);
        if (in->op == OP_VLDR) {
            if (off == 0) E(x, a_ls_i(lk, T17, base, 0));
            else if (ls_imm_ok(lk, off)) E(x, a_ls_i(lk, T17, base, (u32) off));
            else if (off >= -256 && off < 256) E(x, a_ls_u(lk, T17, base, off));
            else {
                if (off > 0) E(x, a_addsub_i(0, 0, 0, T16, base, (u32) off, 0));
                else E(x, a_addsub_i(1, 0, 0, T16, base, (u32) -off, 0));
                E(x, a_ls_i(lk, T17, T16, 0));
            }
            E(x, a_ls_i(sk, T17, 19, co));
        } else {
            E(x, a_ls_i(lk, T17, 19, co));
            if (off == 0) E(x, a_ls_i(sk, T17, base, 0));
            else if (ls_imm_ok(sk, off)) E(x, a_ls_i(sk, T17, base, (u32) off));
            else if (off >= -256 && off < 256) E(x, a_ls_u(sk, T17, base, off));
            else {
                if (off > 0) E(x, a_addsub_i(0, 0, 0, T16, base, (u32) off, 0));
                else E(x, a_addsub_i(1, 0, 0, T16, base, (u32) -off, 0));
                E(x, a_ls_i(sk, T17, T16, 0));
            }
        }
        return 0;
    }
    /* vldm・vstm */
    u32 n = in->imm, sz = d ? 8 : 4;
    if (in->rn == 15 || in->vd + n > 32) { emit_fallback(x); return 0; }
    if (in->mode == 3) E(x, a_addsub_i(1, 0, 0, T16, in->rn, n * sz, 0));
    else E(x, a_logic_r(1, 0, 0, T16, RZR, in->rn, 0, 0));
    int lk = d ? LS_LDRX : LS_LDRW, sk = d ? LS_STRX : LS_STRW;
    for (u32 i = 0; i < n; i++) {
        u32 co = d ? doff(in->vd + (int) i) : soff(in->vd + (int) i);
        if (in->op == OP_VLDM) {
            E(x, a_ls_i(lk, T17, T16, i * sz));
            E(x, a_ls_i(sk, T17, 19, co));
        } else {
            E(x, a_ls_i(lk, T17, 19, co));
            E(x, a_ls_i(sk, T17, T16, i * sz));
        }
    }
    if (in->wback) {
        if (in->mode == 3) E(x, a_logic_r(1, 0, 0, in->rn, RZR, T16, 0, 0));
        else E(x, a_addsub_i(0, 0, 0, in->rn, in->rn, n * sz, 0));
    }
    return 0;
}


/* ------------------------------------------------------------------ NEON (よく使うものだけ、AArch64 の NEON へそのまま) */
/*
 * ゲストの D/Q レジスタは cpu_t の中。v16〜v19 に読んで計算して戻す。
 * v1 は「要素を 1 つ使う掛け算」の相手 (v0〜v15 しか書けないため)。
 * 戻り値: 0 = 翻訳した、1 = できない (何も書いていない)。
 */
#define NB(w, h, l) (((w) >> (l)) & ((1u << ((h) - (l) + 1)) - 1))
#define NBIT(w, b) (((w) >> (b)) & 1u)
static void nld(xl_t *x, int q, int h, int g) { E(x, a_ls_i(q ? LS_LDRQ : LS_LDRD, h, 19, doff(g))); }
static void nst(xl_t *x, int q, int h, int g) { E(x, a_ls_i(q ? LS_STRQ : LS_STRD, h, 19, doff(g))); }

static int neon_ldst(xl_t *x, u32 w) {
    if (NBIT(w, 23)) return 1; /* 1 つの要素だけ・全部の要素へ: まだ */
    u32 type = NB(w, 11, 8), size = NB(w, 7, 6), rn = NB(w, 19, 16), rm = NB(w, 3, 0), l = NBIT(w, 21);
    u32 d = NBIT(w, 22) << 4 | NB(w, 15, 12);
    int n, regs, inc = 1;
    switch (type) {
        case 7: n = 1; regs = 1; break;
        case 10: n = 1; regs = 2; break;
        case 6: n = 1; regs = 3; break;
        case 2: n = 1; regs = 4; break;
        case 8: n = 2; regs = 2; break;
        case 9: n = 2; regs = 2; inc = 2; break;
        case 3: n = 2; regs = 4; break;
        case 4: n = 3; regs = 3; break;
        case 5: n = 3; regs = 3; inc = 2; break;
        case 0: n = 4; regs = 4; break;
        case 1: n = 4; regs = 4; inc = 2; break;
        default: return 1;
    }
    if (rn == 15) return 1;
    if (n > 1 && size == 3) return 1;
    u32 last = n == 1 || type == 3 ? d + (u32) regs - 1 : d + (u32) ((n - 1) * inc);
    if (last > 31) return 1;
    if (type == 3 && (d & 1)) return 1;
    if (n == 1) {
        /* 1 つずつの読み書きは、並びがそのまま (リトルエンディアン) */
        for (int i = 0; i < regs; ) {
            if (regs - i >= 2) {
                if (l) { E(x, a_ldp(1, 1, T15, T16, (int) rn, i * 8)); E(x, a_ldp(0, 1, T15, T16, 19, (s32) doff((int) d + i))); }
                else { E(x, a_ldp(1, 1, T15, T16, 19, (s32) doff((int) d + i))); E(x, a_ldp(0, 1, T15, T16, (int) rn, i * 8)); }
                i += 2;
            } else {
                if (l) { E(x, a_ls_i(LS_LDRX, T15, (int) rn, (u32) i * 8)); E(x, a_ls_i(LS_STRX, T15, 19, doff((int) d + i))); }
                else { E(x, a_ls_i(LS_LDRX, T15, 19, doff((int) d + i))); E(x, a_ls_i(LS_STRX, T15, (int) rn, (u32) i * 8)); }
                i++;
            }
        }
    } else {
        int q = type == 3;
        u32 opc = type == 3 ? 8 : type & ~1u;
        u32 ins = 0x0C000000u | (u32) q << 30 | l << 22 | opc << 12 | size << 10 | rn << 5 | TF0;
        if (q) {
            if (!l) { nld(x, 1, TF0, (int) d); nld(x, 1, TF0 + 1, (int) d + 2); }
            E(x, ins);
            if (l) { nst(x, 1, TF0, (int) d); nst(x, 1, TF0 + 1, (int) d + 2); }
        } else {
            if (!l) for (int i = 0; i < n; i++) nld(x, 0, TF0 + i, (int) d + i * inc);
            E(x, ins);
            if (l) for (int i = 0; i < n; i++) nst(x, 0, TF0 + i, (int) d + i * inc);
        }
    }
    int bytes = n == 1 ? regs * 8 : type == 3 ? 32 : n * 8;
    if (rm == 13) E(x, a_addsub_i(0, 0, 0, (int) rn, (int) rn, (u32) bytes, 0));
    else if (rm != 15) E(x, a_addsub_r(0, 0, 0, (int) rn, (int) rn, (int) rm, 0, 0));
    return 0;
}

/* vdup (core)・vmov (8・16bit の要素と core) */
static int neon_core(xl_t *x, u32 w) {
    u32 l = NBIT(w, 20), rt = NB(w, 15, 12);
    if (rt == 15) return 1;
    u32 vn = NBIT(w, 7) << 4 | NB(w, 19, 16);
    if (!l && NBIT(w, 23)) {
        u32 be = NBIT(w, 22) << 1 | NBIT(w, 5), q = NBIT(w, 21);
        if (be == 3 || NBIT(w, 6)) return 1;
        if (q && (vn & 1)) return 1;
        u32 imm5 = be == 0 ? 4 : be == 1 ? 2 : 1;
        E(x, 0x0E000C00u | q << 30 | imm5 << 16 | rt << 5 | TF0);
        nst(x, (int) q, TF0, (int) vn);
        return 0;
    }
    u32 opc = NBIT(w, 22) << 3 | NBIT(w, 21) << 2 | NB(w, 6, 5);
    u32 off, kind;
    if (opc & 8) { off = doff((int) vn) + (opc & 7); kind = l ? (NBIT(w, 23) ? LS_LDRB : LS_LDRSB) : LS_STRB; }
    else if (opc & 1) { off = doff((int) vn) + 2 * ((opc >> 1) & 3); kind = l ? (NBIT(w, 23) ? LS_LDRH : LS_LDRSH) : LS_STRH; }
    else return 1;
    E(x, a_ls_i((int) kind, (int) rt, 19, off));
    return 0;
}

static int neon_dp(xl_t *x, u32 w) {
    u32 u = NBIT(w, 24), q = NBIT(w, 6), b4 = NBIT(w, 4), a = NB(w, 11, 8), size = NB(w, 21, 20);
    u32 d = NBIT(w, 22) << 4 | NB(w, 15, 12), n = NBIT(w, 7) << 4 | NB(w, 19, 16), m = NBIT(w, 5) << 4 | NB(w, 3, 0);
    const u32 V0 = TF0, V1 = TF1, VD = TF2;
    if (!NBIT(w, 23)) {
        /* 3 つのレジスタ (同じ大きさ) */
        if (q && ((d | n | m) & 1)) return 1;
        if (a >= 12) {
            if (size & 1) return 1; /* 倍精度・半精度はない */
            u32 sub = size >> 1;
            int ok = (a == 13 && !b4 && !u) || (a == 13 && b4 && u && !sub) || (a == 13 && b4 && !u) || (a == 15 && !b4 && !u);
            if (!ok) return 1;
            nld(x, (int) q, V0, (int) n);
            nld(x, (int) q, V1, (int) m);
            if (a == 13 && !b4 && !u) E(x, 0x0E20D400u | q << 30 | sub << 23 | V1 << 16 | V0 << 5 | VD);          /* fadd・fsub */
            else if (a == 13 && b4 && u && !sub) E(x, 0x2E20DC00u | q << 30 | V1 << 16 | V0 << 5 | VD);       /* fmul */
            else if (a == 13 && b4 && !u) {                                                                    /* vmla・vmls (別々に丸める) */
                nld(x, (int) q, VD, (int) d);
                E(x, 0x2E20DC00u | q << 30 | V1 << 16 | V0 << 5 | V1);
                E(x, 0x0E20D400u | q << 30 | sub << 23 | V1 << 16 | VD << 5 | VD);
            } else E(x, 0x0E20F400u | q << 30 | sub << 23 | V1 << 16 | V0 << 5 | VD); /* fmax・fmin */
            nst(x, (int) q, VD, (int) d);
            return 0;
        }
        u32 op5 = a << 1 | b4;
        switch (op5) {
            case 1: case 5: case 9: case 11: case 0x16: return 1; /* 飽和 (QC) */
            case 0x17: if (u) return 1; break;
            default: break;
        }
        if (op5 == 3) { /* 論理: size は種類 */ }
        else if (size == 3) {
            if (op5 != 0x10 && op5 != 8 && op5 != 10) return 1;
            if (!q) return 1;
        }
        if ((op5 == 0x14 || op5 == 0x15 || op5 == 0x17) && q) return 1;
        if (op5 == 0x13 && u && size != 0) return 1;
        if (op5 == 0x18 || op5 == 0x19 || op5 > 0x17) return 1;
        int rd = (op5 == 3 && u && size != 0) || op5 == 0xF || op5 == 0x12;
        int swap = op5 == 8 || op5 == 10;
        nld(x, (int) q, V0, (int) n);
        nld(x, (int) q, V1, (int) m);
        if (rd) nld(x, (int) q, VD, (int) d);
        u32 rn_ = swap ? V1 : V0, rm_ = swap ? V0 : V1;
        E(x, 0x0E200400u | q << 30 | u << 29 | size << 22 | rm_ << 16 | op5 << 11 | rn_ << 5 | VD);
        nst(x, (int) q, VD, (int) d);
        return 0;
    }
    if (b4) {
        u32 lb = NBIT(w, 7), imm3 = NB(w, 21, 19);
        if (!lb && !imm3) {
            /* 即値 (vmov・vmvn・vorr・vbic) */
            u32 cmode = a, op = NBIT(w, 5);
            if (q && (d & 1)) return 1;
            if (op && cmode == 15) return 1;
            u32 imm8 = u << 7 | NB(w, 18, 16) << 4 | NB(w, 3, 0);
            int rd = (cmode & 1) && cmode < 12;
            if (rd) nld(x, (int) q, VD, (int) d);
            E(x, 0x0F000400u | q << 30 | op << 29 | (imm8 >> 5) << 16 | cmode << 12 | (imm8 & 31) << 5 | VD);
            nst(x, (int) q, VD, (int) d);
            return 0;
        }
        u32 imm7 = lb << 6 | NB(w, 21, 16);
        if (a <= 5) {
            if (a == 4 && !u) return 1;
            if (q && ((d | m) & 1)) return 1;
            if (lb && !q) return 1;
            int rd = a == 1 || a == 3 || a == 4 || (a == 5 && u);
            nld(x, (int) q, V1, (int) m);
            if (rd) nld(x, (int) q, VD, (int) d);
            E(x, 0x0F000400u | q << 30 | u << 29 | imm7 << 16 | (a << 1) << 11 | V1 << 5 | VD);
            nst(x, (int) q, VD, (int) d);
            return 0;
        }
        if (a == 8 && !u && !lb) { /* vshrn・vrshrn */
            if (m & 1) return 1;
            nld(x, 1, V1, (int) m);
            E(x, 0x0F000400u | imm7 << 16 | (0x10u | q) << 11 | V1 << 5 | VD);
            nst(x, 0, VD, (int) d);
            return 0;
        }
        if (a == 10 && !lb && !q) { /* vshll・vmovl */
            if (d & 1) return 1;
            nld(x, 0, V1, (int) m);
            E(x, 0x0F00A400u | u << 29 | imm7 << 16 | V1 << 5 | VD);
            nst(x, 1, VD, (int) d);
            return 0;
        }
        return 1;
    }
    if (size == 3) {
        if (!u) { /* vext */
            u32 imm4 = a;
            if (q && ((d | n | m) & 1)) return 1;
            if (!q && imm4 >= 8) return 1;
            nld(x, (int) q, V0, (int) n);
            nld(x, (int) q, V1, (int) m);
            E(x, 0x2E000000u | q << 30 | V1 << 16 | imm4 << 11 | V0 << 5 | VD);
            nst(x, (int) q, VD, (int) d);
            return 0;
        }
        if (!NBIT(w, 11)) {
            /* 2 つのレジスタのいろいろ */
            u32 ma = NB(w, 17, 16), op4 = NB(w, 10, 7), sz = NB(w, 19, 18);
            int au = -1, opc = 0, ok = 0, rd = 0, narrow = 0;
            u32 asz = sz;
            if (ma == 0) {
                switch (op4) {
                    case 0: au = 0; opc = 0; ok = sz < 3; break;
                    case 1: au = 1; opc = 0; ok = sz < 2; break;
                    case 2: au = 0; opc = 1; ok = sz == 0; break;
                    case 4: case 5: au = (int) (op4 & 1); opc = 2; ok = sz < 3; break;
                    case 8: au = 0; opc = 4; ok = sz < 3; break;
                    case 9: au = 1; opc = 4; ok = sz < 3; break;
                    case 10: au = 0; opc = 5; ok = sz == 0; break;
                    case 11: au = 1; opc = 5; ok = sz == 0; asz = 0; break;
                    case 12: case 13: au = (int) (op4 & 1); opc = 6; ok = sz < 3; rd = 1; break;
                    default: break;
                }
            } else if (ma == 1) {
                switch (op4) {
                    case 0: au = 0; opc = 8; break;
                    case 1: au = 1; opc = 8; break;
                    case 2: au = 0; opc = 9; break;
                    case 3: au = 1; opc = 9; break;
                    case 4: au = 0; opc = 10; break;
                    case 6: au = 0; opc = 11; break;
                    case 7: au = 1; opc = 11; break;
                    default: break;
                }
                ok = au >= 0 && sz < 3;
            } else if (ma == 2 && op4 == 4 && !q) {
                au = 0; opc = 0x12; ok = sz < 3; narrow = 1;
            }
            if (!ok) return 1;
            if (narrow) {
                if (m & 1) return 1;
                nld(x, 1, V1, (int) m);
                E(x, 0x0E200800u | asz << 22 | (u32) opc << 12 | V1 << 5 | VD);
                nst(x, 0, VD, (int) d);
                return 0;
            }
            if (q && ((d | m) & 1)) return 1;
            nld(x, (int) q, V1, (int) m);
            if (rd) nld(x, (int) q, VD, (int) d);
            E(x, 0x0E200800u | q << 30 | (u32) au << 29 | asz << 22 | (u32) opc << 12 | V1 << 5 | VD);
            nst(x, (int) q, VD, (int) d);
            return 0;
        }
        if (NB(w, 11, 7) == 0x18) { /* vdup (要素) */
            u32 imm4 = NB(w, 19, 16);
            if (!(imm4 & 7)) return 1;
            if (q && (d & 1)) return 1;
            nld(x, 0, V1, (int) m);
            E(x, 0x0E000400u | q << 30 | imm4 << 16 | V1 << 5 | VD);
            nst(x, (int) q, VD, (int) d);
            return 0;
        }
        return 1;
    }
    if (q) {
        /* 要素を 1 つ使う掛け算 (Q は bit24) */
        u32 qq = u, vm, idx;
        if (size == 2) { vm = NB(w, 3, 0); idx = NBIT(w, 5); }
        else if (size == 1) { vm = NB(w, 2, 0); idx = NBIT(w, 5) << 1 | NBIT(w, 3); }
        else return 1;
        if (qq && ((d | n) & 1)) return 1;
        int fl = (int) (a & 1);
        u32 kind = a >> 2;
        if ((a & 2) || kind > 2) return 1;
        if (fl && size != 2) return 1;
        const u32 VE = 1;
        nld(x, (int) qq, V0, (int) n);
        nld(x, 0, (int) VE, (int) vm);
        if (kind != 2) nld(x, (int) qq, VD, (int) d);
        u32 L = size == 2 ? idx : idx >> 1, M = size == 2 ? 0 : idx & 1;
        if (fl) {
            u32 fm = 0x0F809000u | qq << 30 | L << 21 | VE << 16;
            if (kind == 2) E(x, fm | V0 << 5 | VD);
            else {
                E(x, fm | V0 << 5 | V1);
                E(x, 0x0E20D400u | qq << 30 | (kind == 1 ? 1u : 0u) << 23 | V1 << 16 | VD << 5 | VD);
            }
        } else {
            u32 uu = kind == 2 ? 0 : 1, opc = kind == 0 ? 0 : kind == 1 ? 4 : 8;
            E(x, 0x0F000000u | qq << 30 | uu << 29 | size << 22 | L << 21 | M << 20 | VE << 16 | opc << 12 | V0 << 5 | VD);
        }
        nst(x, (int) qq, VD, (int) d);
        return 0;
    }
    return 1;
}

static int emit_neon(xl_t *x) {
    u32 w = x->p->in->imm;
    if ((w & 0xfe000000u) == 0xf2000000u) return neon_dp(x, w);
    if ((w & 0xff100000u) == 0xf4000000u) return neon_ldst(x, w);
    if ((w & 0x0f000f1fu) == 0x0e000b10u) return neon_core(x, w);
    return 1;
}

/* ------------------------------------------------------------------ 1 つの命令 */

/* 戻り値: 1 = 実行されたら必ずよそへ飛ぶ */
u8 xl_force_fb[OP_COUNT]; /* 調べる用: 1 の命令は翻訳しない */

static int emit_body(xl_t *x, int live) {
    const insn_t *in = x->p->in;
    int op = in->op;
    u32 next = (in->addr + in->len) | (in->thumb ? 1u : 0u);
    if (xl_force_fb[op] && op != OP_B && op != OP_BL && op != OP_BX && op != OP_IT) { emit_fallback(x); return 0; }
    switch (op) {
        case OP_AND: case OP_EOR: case OP_SUB: case OP_RSB: case OP_ADD: case OP_ADC: case OP_SBC: case OP_RSC:
        case OP_TST: case OP_TEQ: case OP_CMP: case OP_CMN: case OP_ORR: case OP_MOV: case OP_BIC: case OP_MVN:
        case OP_ORN:
            x->n_native++;
            return emit_dp(x, live);
        case OP_MUL: case OP_MLA: case OP_MLS: {
            if (in->rd == 15) break;
            int ra = op == OP_MUL ? RZR : in->ra;
            int setf = in->s && live;
            if (setf) E(x, a_mrs_nzcv(TOLD));
            E(x, a_madd(op == OP_MLS, 0, in->rd, in->rn, in->rm, ra));
            if (setf) emit_logic_flags(x, in->rd, -1);
            x->n_native++;
            return 0;
        }
        case OP_UMULL: case OP_SMULL: case OP_UMLAL: case OP_SMLAL: case OP_UMAAL: {
            if (in->s || in->rd == 15 || in->rd2 == 15 || in->rd == in->rd2) break;
            int uns = op == OP_UMULL || op == OP_UMLAL || op == OP_UMAAL;
            int acc = RZR;
            if (op == OP_UMLAL || op == OP_SMLAL) {
                E(x, a_lsl_i(1, T17, in->rd2, 32));
                E(x, a_logic_r(1, 0, 1, T17, T17, in->rd, 0, 0));
                acc = T17;
            } else if (op == OP_UMAAL) {
                E(x, a_addsub_r(0, 0, 1, T17, in->rd, in->rd2, 0, 0));
                acc = T17;
            }
            E(x, a_maddl(uns, T16, in->rn, in->rm, acc));
            E(x, a_logic_r(1, 0, 0, in->rd, RZR, T16, 0, 0));
            E(x, a_lsr_i(1, in->rd2, T16, 32));
            x->n_native++;
            return 0;
        }
        case OP_SDIV: case OP_UDIV:
            if (in->rd == 15) break;
            E(x, a_div(op == OP_SDIV, in->rd, in->rn, in->rm));
            x->n_native++;
            return 0;
        case OP_SMMUL: case OP_SMMLA: case OP_SMMLS: {
            if (in->rd == 15) break;
            E(x, a_maddl(0, T16, in->rn, in->rm, RZR));
            if (op != OP_SMMUL) {
                E(x, a_lsl_i(1, T17, in->ra, 32));
                if (op == OP_SMMLA) E(x, a_addsub_r(0, 0, 1, T16, T17, T16, 0, 0));
                else E(x, a_addsub_r(1, 0, 1, T16, T17, T16, 0, 0));
            }
            if (in->imm) { E(x, a_movz(1, T17, 0x8000, 1)); E(x, a_addsub_r(0, 0, 1, T16, T16, T17, 0, 0)); }
            E(x, a_lsr_i(1, in->rd, T16, 32));
            x->n_native++;
            return 0;
        }
        case OP_CLZ: case OP_RBIT: case OP_REV: case OP_REV16:
            if (in->rd == 15) break;
            E(x, a_dp1(op == OP_CLZ ? 4 : op == OP_RBIT ? 0 : op == OP_REV ? 2 : 1, in->rd, in->rm));
            x->n_native++;
            return 0;
        case OP_REVSH:
            if (in->rd == 15) break;
            E(x, a_dp1(1, T16, in->rm));
            E(x, a_sbfx(in->rd, T16, 0, 16));
            x->n_native++;
            return 0;
        case OP_SXTB: case OP_SXTH: case OP_UXTB: case OP_UXTH: {
            if (in->rd == 15 || in->rm == 15) break;
            int src = in->rm;
            if (in->imm & 31) { E(x, a_extr(0, T16, in->rm, in->rm, in->imm & 31)); src = T16; }
            int w = (op == OP_SXTB || op == OP_UXTB) ? 8 : 16;
            int sgn = op == OP_SXTB || op == OP_SXTH;
            if (in->rn == 15) {
                E(x, sgn ? a_sbfx(in->rd, src, 0, w) : a_ubfx(in->rd, src, 0, w));
            } else {
                int opt = (sgn ? 4 : 0) | (w == 16 ? 1 : 0);
                E(x, a_add_ext(0, 0, 0, in->rd, in->rn, src, opt, 0));
            }
            x->n_native++;
            return 0;
        }
        case OP_UBFX: case OP_SBFX:
            if (in->rd == 15 || in->rn == 15 || in->imm2 == 0 || in->imm + in->imm2 > 32) break;
            E(x, op == OP_UBFX ? a_ubfx(in->rd, in->rn, (int) in->imm, in->imm2) : a_sbfx(in->rd, in->rn, (int) in->imm, in->imm2));
            x->n_native++;
            return 0;
        case OP_BFI: case OP_BFC:
            if (in->rd == 15 || in->imm2 == 0 || in->imm + in->imm2 > 32) break;
            E(x, a_bfi(0, in->rd, op == OP_BFC ? RZR : in->rn, (int) in->imm, in->imm2));
            x->n_native++;
            return 0;
        case OP_MOVW:
            if (in->rd == 15) break;
            E(x, a_movz(0, in->rd, in->imm, 0));
            x->n_native++;
            return 0;
        case OP_MOVT:
            if (in->rd == 15) break;
            E(x, a_movk(0, in->rd, in->imm, 1));
            x->n_native++;
            return 0;
        case OP_LDR: case OP_STR:
            x->n_native++;
            return emit_ldst(x);
        case OP_LDRD: case OP_STRD:
            x->n_native++;
            return emit_ldrd(x);
        case OP_LDM: case OP_STM:
            x->n_native++;
            return emit_ldm(x);
        case OP_LDREX: case OP_STREX:
            x->n_native++;
            return emit_excl(x);
        case OP_CLREX: E(x, A_CLREX); x->n_native++; return 0;
        case OP_BARRIER: E(x, A_DMB_ISH); x->n_native++; return 0;
        case OP_NOP: case OP_PLD: case OP_IT: x->n_native++; return 0;
        case OP_B:
            emit_b_key(x, in->target | (in->thumb ? 1u : 0u));
            x->n_native++;
            return 1;
        case OP_BL:
            gaddr(x, 14, next);
            emit_b_key(x, in->target | (in->tmode ? 1u : 0u));
            xl_add_entry(x, next);
            x->n_native++;
            return 1;
        case OP_BX: {
            int rm = rreg(x, in->rm, T16);
            emit_write_pc(x, rm, 0);
            x->n_native++;
            return 1;
        }
        case OP_BLX_REG:
            if (in->rm == 15) break;
            E(x, a_logic_r(1, 0, 0, T16, RZR, in->rm, 0, 0));
            gaddr(x, 14, next);
            emit_dispatch(x);
            xl_add_entry(x, next);
            x->n_native++;
            return 1;
        case OP_CBZ: case OP_CBNZ:
            /* 飛ばないときは次へ */
            E(x, a_cbz(op == OP_CBZ, 0, in->rn, 8));
            emit_b_key(x, in->target | 1u);
            x->n_native++;
            return 0;
        case OP_TBB: case OP_TBH: {
            int rn = rreg(x, in->rn, TPC);
            if (op == OP_TBB) {
                E(x, a_addsub_r(0, 0, 0, T16, rn, in->rm, 0, 0));
                E(x, a_ls_i(LS_LDRB, T16, T16, 0));
            } else {
                E(x, a_addsub_r(0, 0, 0, T16, rn, in->rm, 0, 1));
                E(x, a_ls_i(LS_LDRH, T16, T16, 0));
            }
            gaddr(x, T17, (in->addr + 4) | 1u);
            E(x, a_addsub_r(0, 0, 0, T16, T17, T16, 0, 1));
            emit_dispatch(x);
            x->n_native++;
            return 1;
        }
        case OP_MRC:
            if (in->imm == 0x0d03 && in->rd != 15) {
                E(x, a_ls_i(LS_LDRW, in->rd, 19, CPU_TLS));
                x->n_native++;
                return 0;
            }
            break;
        case OP_VLDR: case OP_VSTR: case OP_VLDM: case OP_VSTM:
            if (in->rn == 15 && in->op != OP_VLDR) break;
            x->n_native++;
            return emit_vldst(x);
        case OP_VMOV_RS:
            if (in->rd == 15) break;
            E(x, a_ls_i(LS_LDRW, in->rd, 19, soff(in->vn)));
            x->n_native++;
            return 0;
        case OP_VMOV_SR:
            if (in->rd == 15) break;
            E(x, a_ls_i(LS_STRW, in->rd, 19, soff(in->vn)));
            x->n_native++;
            return 0;
        case OP_VMOV_RRD:
            if (in->rd == 15 || in->rd2 == 15 || in->rd == in->rd2) break;
            E(x, a_ls_i(LS_LDRW, in->rd, 19, doff(in->vm)));
            E(x, a_ls_i(LS_LDRW, in->rd2, 19, doff(in->vm) + 4));
            x->n_native++;
            return 0;
        case OP_VMOV_DRR:
            if (in->rd == 15 || in->rd2 == 15) break;
            E(x, a_ls_i(LS_STRW, in->rd, 19, doff(in->vm)));
            E(x, a_ls_i(LS_STRW, in->rd2, 19, doff(in->vm) + 4));
            x->n_native++;
            return 0;
        case OP_VMOV_RRSS:
            if (in->rd == 15 || in->rd2 == 15 || in->rd == in->rd2 || in->vm == 31) break;
            E(x, a_ls_i(LS_LDRW, in->rd, 19, soff(in->vm)));
            E(x, a_ls_i(LS_LDRW, in->rd2, 19, soff(in->vm + 1)));
            x->n_native++;
            return 0;
        case OP_VMOV_SSRR:
            if (in->rd == 15 || in->rd2 == 15 || in->vm == 31) break;
            E(x, a_ls_i(LS_STRW, in->rd, 19, soff(in->vm)));
            E(x, a_ls_i(LS_STRW, in->rd2, 19, soff(in->vm + 1)));
            x->n_native++;
            return 0;
        case OP_VMOV_SCALAR_TO_R:
            if (in->rd == 15) break;
            E(x, a_ls_i(LS_LDRW, in->rd, 19, doff(in->vn) + 4 * in->imm));
            x->n_native++;
            return 0;
        case OP_VMOV_R_TO_SCALAR:
            if (in->rd == 15) break;
            E(x, a_ls_i(LS_STRW, in->rd, 19, doff(in->vn) + 4 * in->imm));
            x->n_native++;
            return 0;
        case OP_VMRS:
            if (in->rd == 15 && in->imm != 1) {
                E(x, a_ls_i(LS_LDRW, T16, 19, CPU_FPFLAGS));
                E(x, a_msr_nzcv(T16));
                x->n_native++;
                return 0;
            }
            break;
        case OP_VFP:
            x->n_native++;
            return emit_vfp(x);
        case OP_NEON:
            if (emit_neon(x) == 0) { x->n_native++; return 0; }
            break;
        default:
            break;
    }
    /* 翻訳できない: 仮想 CPU で */
    emit_fallback(x);
    /* 仮想 CPU の中で分岐したかもしれない命令 (svc など) は、続きへ戻る */
    return 0;
}

static int needs_flags(const insn_t *in) {
    if (!in->s) return 0;
    int op = in->op;
    if (is_arith(op) || is_logic(op) || op == OP_MUL || op == OP_MLA) return 1;
    return 0;
}

static void translate_run(xl_t *x, u32 start) {
    struct xl_priv *p = x->p;
    u32 pc = start & ~1u;
    int T = start & 1;
    u32 it = 0;
    for (;;) {
        u32 key = pc | (u32) T;
        u32 have;
        if (map_get(&p->done, key, &have)) {
            E(x, a_b((s32) (have - x->ncode) * 4));
            return;
        }
        map_put(&p->done, key, x->ncode);
        insn_t in;
        if (!decode_at(x, pc, T, it, &in)) {
            /* 範囲の外: 飛び先を探す */
            gaddr(x, T16, key);
            emit_dispatch(x);
            return;
        }
        x->n_insn++;
        p->in = &in;
        u32 nit = T ? it_next(it) : 0;
        if (in.op == OP_IT) nit = in.imm;
        int live = 1;
        if (needs_flags(&in)) live = live_from(x, pc + in.len, T, nit, FN | FZ | FC | FV, 48, 2) != 0;
        int cond = in.cond;
        if (in.op == OP_IT || in.op == OP_NOP) cond = 14;
        u32 skip = 0;
        if (cond < 14) {
            skip = x->ncode;
            E(x, 0);
        }
        int term = emit_body(x, live);
        if (cond < 14) {
            x->code[skip] = a_bcond(cond ^ 1, (s32) (x->ncode - skip) * 4);
            term = 0;
        }
        if (term) return;
        pc += in.len;
        it = nit;
    }
}

void xl_init(xl_t *x, const u8 *img, u32 size, u32 code_lo, u32 code_hi) {
    memset(x, 0, sizeof *x);
    x->img = img;
    x->size = size;
    x->code_lo = code_lo;
    x->code_hi = code_hi;
    x->p = calloc(1, sizeof(struct xl_priv));
    map_init(&x->p->done, 1 << 16);
    map_init(&x->p->ents, 1 << 12);
    /* 決まった入口 */
    E(x, a_ls_i(LS_LDRX, T17, 19, CPU_FN_DISPATCH));
    E(x, a_br(T17));
    E(x, a_ls_i(LS_LDRX, T17, 19, CPU_FN_FALLBACK));
    E(x, a_br(T17));
}

int xl_run(xl_t *x) {
    struct xl_priv *p = x->p;
    while (p->nwork) {
        u32 key = p->work[--p->nwork];
        if (map_get(&p->done, key, NULL)) continue;
        translate_run(x, key);
    }
    for (u32 i = 0; i < p->nfix; i++) {
        u32 at = p->fix[i].at, to;
        if (!map_get(&p->done, p->fix[i].key, &to)) return -1;
        x->code[at] = a_b((s32) (to - at) * 4);
    }
    /* 入口の一覧 */
    for (u32 i = 0; i < p->ents.cap; i++) {
        if (!p->ents.k[i]) continue;
        u32 key = p->ents.k[i] - 1, to;
        if (!map_get(&p->done, key, &to)) continue;
        if (x->nent == x->capent) {
            x->capent = x->capent ? x->capent * 2 : 1024;
            x->ent = realloc(x->ent, x->capent * sizeof(xl_entry_t));
        }
        x->ent[x->nent].key = key;
        x->ent[x->nent].off = to * 4;
        x->nent++;
    }
    return 0;
}

void xl_free(xl_t *x) {
    if (x->p) {
        free(x->p->done.k);
        free(x->p->done.v);
        free(x->p->ents.k);
        free(x->p->ents.v);
        free(x->p->work);
        free(x->p->fix);
        free(x->p);
    }
    free(x->code);
    free(x->ent);
    memset(x, 0, sizeof *x);
}
