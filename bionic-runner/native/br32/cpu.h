/*
 * br32: 32bit の ARM の CPU の状態。翻訳したコード (AArch64) も、この並びのまま読み書きするので、
 * 並びを変えるときは xlate.c と rt_a64.S の番地 (CPU_...) も変えること。
 */
#ifndef BR32_CPU_H
#define BR32_CPU_H

#include "arm32.h"

typedef struct cpu {
    u32 r[16];          /* 0: r0〜r15 (r15 は動いている命令の番地) */
    u32 nzcv;           /* 64: フラグ (AArch64 の NZCV と同じ並び: bit31=N 30=Z 29=C 28=V) */
    u32 q;              /* 68: 飽和の印 (Q) */
    u32 ge;             /* 72: GE (bit0〜3) */
    u32 thumb;          /* 76: Thumb か */
    u32 itstate;        /* 80: IT の状態 */
    u32 fpscr;          /* 84: FPSCR (フラグ以外) */
    u32 fpflags;        /* 88: VFP の比べた結果 (NZCV の並び) */
    u32 tls;            /* 92: TPIDRURO (スレッドの領域の番地) */
    u64 d[32];          /* 96: VFP・NEON のレジスタ (d0〜d31。s0〜s31 は d0〜d15 の半分ずつ) */
    u64 excl_addr;      /* 352: ldrex の番地 (+1。0 なら無し) */
    u64 excl_val;       /* 360 */
    /* ここからは実行の仕組みが使う */
    void *rt;           /* 368: 実行の仕組み (runtime) の情報 */
    void *host_sp;      /* 376: 翻訳したコードに入ったときの、本物の sp */
    u64 fn_dispatch;    /* 384: 飛び先を探す入口 (rt_a64.S) */
    u64 fn_fallback;    /* 392: 翻訳できなかった命令を仮想 CPU で動かす入口 */
    u64 htab;           /* 400: 飛び先の表 (番地 → 翻訳したコード) */
    u32 hmask;          /* 408: 表の大きさ − 1 */
    u32 hshift;         /* 412: 32 − 表の大きさのビット数 */
    u64 save_x30;       /* 416 */
    u64 save_x20;       /* 424 */
    u64 scratch[2];     /* 432 */
    u32 exit_reason;    /* 448 */
    u32 depth;          /* 452 */
    u64 steps;          /* 456: 仮想 CPU で動かした命令の数 */
} cpu_t;

#define CPU_R 0
#define CPU_NZCV 64
#define CPU_THUMB 76
#define CPU_TLS 92
#define CPU_D 96
#define CPU_RT 368
#define CPU_HOSTSP 376
#define CPU_FPFLAGS 88
#define CPU_FN_DISPATCH 384
#define CPU_FN_FALLBACK 392
#define CPU_HTAB 400
#define CPU_HMASK 408
#define CPU_HSHIFT 412
#define CPU_SAVE_X30 416
#define CPU_SAVE_X20 424

/* 実行の仕組みが用意するもの (interp.c が呼ぶ) */
typedef struct {
    /* svc (システムコール) */
    void (*svc)(cpu_t *c, u32 imm);
    /* 未定義の命令。1 を返せば続ける */
    int (*undef)(cpu_t *c, const insn_t *in, u32 word);
    /* 分岐したとき。0 以外を返すと仮想 CPU を止める (翻訳したコード・関数の呼び出しへ移る) */
    int (*branch)(cpu_t *c, u32 target);
} hooks_t;

extern const hooks_t *g_hooks;

/* 1 つの命令を読み解いて動かす。戻り値: 0 = 続ける、1 = 分岐の印で止まった */
int interp_step(cpu_t *c);
/* 止まるまで動かす (max は最大の命令数。0 なら無制限) */
void interp_run(cpu_t *c, u64 max);
/* c->r[15] の命令を 1 つだけ、条件を見ずに動かす (翻訳したコードから)。in_it は IT の中か。
   戻り値: 0 = 次へ (r15 は進めてある)、1 = 分岐した、2 = 動かせない */
int interp_exec_one(cpu_t *c, int in_it);
/* NEON の命令を動かす (neon.c)。読み解けなければ 0 */
int neon_exec(cpu_t *c, u32 w);
/* 決まった番地のメモリ (ゲストの番地 = 本物の番地) */
#define GMEM(a) ((void *) (uintptr_t) (u32) (a))

#endif
