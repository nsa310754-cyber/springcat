/*
 * br32: 32bit の ARM のコードを、前もって AArch64 のコードへ翻訳する。
 * 翻訳したコードの決まり:
 *   w0〜w14 = ゲストの r0〜r14 (上の 32bit はいつも 0)
 *   x19 = cpu_t、x20 = いま動いている部品 (ライブラリ) の置き場所 (ゲストの番地の 0 の位置)
 *   ゲストの番地 = 本物の番地 (下の 4GB)。VFP・NEON のレジスタは cpu_t の中 (メモリ) に置く。
 *   NZCV はそのまま本物の NZCV。
 *   使い捨て: x15〜x17、x21〜x28 (x18 は使わない)
 */
#ifndef BR32_XLATE_H
#define BR32_XLATE_H

#include "arm32.h"

typedef struct {
    u32 key;        /* ゲストの番地 (リンク時) | Thumb なら 1 */
    u32 off;        /* 翻訳したコードの中の位置 (バイト) */
} xl_entry_t;

typedef struct xl {
    /* 入力 */
    const u8 *img;  /* ゲストの中身 (番地 0 から size まで) */
    u32 size;
    u32 code_lo, code_hi;   /* 命令のある範囲 */
    /* 出力 */
    u32 *code;
    u32 ncode, capcode;     /* 4 バイトの数 */
    xl_entry_t *ent;        /* 外から飛んでこられる場所 */
    u32 nent, capent;
    /* 数え */
    u32 n_insn, n_native, n_fallback;
    /* 内部 */
    struct xl_priv *p;
} xl_t;

void xl_init(xl_t *x, const u8 *img, u32 size, u32 code_lo, u32 code_hi);
/* 入口を足す (関数の番地など。key = 番地 | Thumb) */
void xl_add_entry(xl_t *x, u32 key);
/* すべて翻訳する。0 なら成功 */
int xl_run(xl_t *x);
void xl_free(xl_t *x);

/* 翻訳したコードの頭にある、決まった入口の位置 (バイト) */
#define XL_STUB_DISPATCH 0  /* w16 = 飛び先 (ゲストの番地 | T) */
#define XL_STUB_FALLBACK 8  /* w16 = ゲストの番地 | T、w26 = IT の中か。bl で呼ぶ */
#define XL_STUB_SIZE 16

#endif
