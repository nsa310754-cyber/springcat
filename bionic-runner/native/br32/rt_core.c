/*
 * br32: 翻訳したコードを動かす仕組みの真ん中。
 */
#include <stdlib.h>
#include <string.h>
#ifdef BR32_DEBUG
#include <stdio.h>
#endif
#include "rt_core.h"

rt_t g_rt;

static u32 hk(u32 k) { return k * 0x9E3779B1u; }

void rt_init(u32 exit_key) {
    memset(&g_rt, 0, sizeof g_rt);
    g_rt.bits = 12;
    g_rt.mask = (1u << g_rt.bits) - 1;
    g_rt.tab = calloc(1u << g_rt.bits, sizeof(rt_hent_t));
    g_rt.exit_key = exit_key;
}

static void put(rt_hent_t *tab, u32 bits, u32 key, u32 base, u64 host) {
    u32 mask = (1u << bits) - 1, i = hk(key) >> (32 - bits);
    while (tab[i].key && tab[i].key != key) i = (i + 1) & mask;
    tab[i].key = key;
    tab[i].base = base;
    tab[i].host = host;
}

/* 表は、動いているスレッドが読んでいても壊れないように、大きくするときは新しく作って差し替える
   (古いものは捨てない: 読んでいる途中かもしれないため) */
void rt_add(u32 key, u32 base, u64 host) {
    if (!key) return;
    if ((g_rt.n + 1) * 2 > (1u << g_rt.bits)) {
        u32 nb = g_rt.bits + 1;
        rt_hent_t *nt = calloc(1u << nb, sizeof(rt_hent_t));
        for (u32 i = 0; i <= g_rt.mask; i++) if (g_rt.tab[i].key) put(nt, nb, g_rt.tab[i].key, g_rt.tab[i].base, g_rt.tab[i].host);
        __atomic_store_n(&g_rt.tab, nt, __ATOMIC_RELEASE);
        g_rt.bits = nb;
        g_rt.mask = (1u << nb) - 1;
    }
    put(g_rt.tab, g_rt.bits, key, base, host);
    g_rt.n++;
}

static const rt_hent_t *find(u32 key) {
    rt_hent_t *tab = __atomic_load_n(&g_rt.tab, __ATOMIC_ACQUIRE);
    u32 mask = g_rt.mask, i = hk(key) >> (32 - g_rt.bits);
    for (;;) {
        if (tab[i].key == key) return &tab[i];
        if (!tab[i].key) return NULL;
        i = (i + 1) & mask;
    }
}

void rt_cpu_init(cpu_t *c) {
    c->fn_dispatch = (u64) (uintptr_t) br32_dispatch;
    c->fn_fallback = (u64) (uintptr_t) br32_fallback;
    c->htab = (u64) (uintptr_t) g_rt.tab;
    c->hmask = g_rt.mask;
    c->hshift = 32 - g_rt.bits;
}

static void sync_tab(cpu_t *c) {
    if (c->htab != (u64) (uintptr_t) g_rt.tab) {
        c->htab = (u64) (uintptr_t) g_rt.tab;
        c->hmask = g_rt.mask;
        c->hshift = 32 - g_rt.bits;
    }
}

static u32 cur_key(cpu_t *c) { return c->r[15] | (c->thumb ? 1u : 0u); }

static void set_pc(cpu_t *c, u32 key) {
    if (key & 1) { c->thumb = 1; c->r[15] = key & ~1u; }
    else { c->thumb = 0; c->r[15] = key & ~3u; }
}

/* いまの pc から、翻訳したコードへ移れるところまで動かす。戻り値: ホストの番地、1 なら C へ帰る */
static u64 resolve(cpu_t *c) {
    sync_tab(c);
    for (;;) {
        u32 key = cur_key(c);
        if (key == g_rt.exit_key || c->exit_reason) return 1;
        const rt_hent_t *e = find(key);
        if (e) {
            c->save_x20 = e->base;
            return e->host;
        }
        if (g_rt.thunk && g_rt.thunk(c, key)) continue;
#ifdef BR32_DEBUG
        fprintf(stderr, "[interp %08x]\n", key);
#endif
        /* 仮想 CPU で 1 つ動かす (分岐の先が表にあれば、次の回りで移る) */
        c->itstate = 0;
        u32 before = c->r[15];
        int r = interp_step(c);
        if (r == 2) { c->exit_reason = 2; return 1; }
        /* IT の中は、終わるまで仮想 CPU で */
        while (c->thumb && (c->itstate & 0xf) && !c->exit_reason) {
            if (interp_step(c) == 2) { c->exit_reason = 2; return 1; }
        }
        (void) before;
    }
}

u64 br32_miss(cpu_t *c, u32 key) {
#ifdef BR32_DEBUG
    fprintf(stderr, "[miss %08x lr=%08x sp=%08x r0=%08x]\n", key, c->r[14], c->r[13], c->r[0]);
#endif
    set_pc(c, key);
    return resolve(c);
}

u64 br32_fb(cpu_t *c, u32 key, u32 in_it) {
#ifdef BR32_DEBUG
    fprintf(stderr, "[fb %08x]\n", key);
#endif
    set_pc(c, key);
    int r = interp_exec_one(c, (int) in_it);
    if (c->exit_reason) return 1;
    if (r == 0) return 0;
    if (r == 2) { c->exit_reason = 2; return 1; }
    return resolve(c);
}

void rt_call(cpu_t *c, u32 key) {
    /* 呼ぶ前のゲストの状態 (戻り値の r0・r1 以外) を残す */
    u32 save_r[16], nzcv = c->nzcv, thumb = c->thumb, itst = c->itstate;
    u64 sx20 = c->save_x20, sx30 = c->save_x30;
    memcpy(save_r, c->r, sizeof save_r);
    c->r[14] = g_rt.exit_key;
    set_pc(c, key);
    c->depth++;
    u64 h = resolve(c);
    if (h != 1) br32_enter(c, (void *) (uintptr_t) h);
    c->depth--;
    u32 r0 = c->r[0], r1 = c->r[1];
    memcpy(c->r, save_r, sizeof save_r);
    c->r[0] = r0;
    c->r[1] = r1;
    c->nzcv = nzcv;
    c->thumb = thumb;
    c->itstate = itst;
    c->save_x20 = sx20;
    c->save_x30 = sx30;
}
