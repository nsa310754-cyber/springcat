/*
 * br32: 翻訳したコードを動かす仕組みの真ん中 (飛び先の表・仮想 CPU との行き来・関数の呼び出し)。
 */
#ifndef BR32_RT_CORE_H
#define BR32_RT_CORE_H

#include "cpu.h"

typedef struct {
    u32 key;    /* ゲストの番地 | T (0 なら空き) */
    u32 base;   /* その部品の置き場所 (x20) */
    u64 host;   /* 翻訳したコードの番地 */
} rt_hent_t;

typedef struct {
    rt_hent_t *tab;
    u32 bits, mask, n;
    u32 exit_key;   /* ここへ戻ったら C へ帰る */
    /* ホストの関数 (thunk) の呼び出し。key がそれなら動かして 1 を返す (pc は戻り先にしておく) */
    int (*thunk)(cpu_t *c, u32 key);
    /* key がどの部品か (置き場所を返す。分からなければ 0 で、仮想 CPU で動かす) */
    u32 (*base_of)(u32 key);
} rt_t;

extern rt_t g_rt;

void rt_init(u32 exit_key);
void rt_add(u32 key, u32 base, u64 host);
/* cpu_t を使えるように (表などを入れる) */
void rt_cpu_init(cpu_t *c);
/* ゲストの関数 key を呼ぶ。引数は c->r[0..3] とスタックに入れておくこと。戻り値は r0 (r1) */
void rt_call(cpu_t *c, u32 key);

/* rt_a64.S */
void br32_enter(cpu_t *c, void *host);
void br32_dispatch(void);
void br32_fallback(void);
/* rt_a64.S から呼ばれる */
u64 br32_miss(cpu_t *c, u32 key);
u64 br32_fb(cpu_t *c, u32 key, u32 in_it);

#endif
