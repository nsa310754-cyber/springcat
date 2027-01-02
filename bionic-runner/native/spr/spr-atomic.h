/*
 * sprvm・sprvm32 が用意する、不可分な (atomic な) 操作の関数 (__atomic_*)。
 *
 * TCC は C11 の <stdatomic.h> の操作を __atomic_fetch_add_4 などの関数の呼び出しにする。
 * TCC の補助ライブラリ (lib/stdatomic.c・atomic.S) は CPU の命令を直に書いているので SPR では使えない。
 * SPR のプログラムのメモリは端末のメモリそのものなので、ここで端末の CPU の本物の不可分な命令を使って
 * 作り、SPR のプログラムから呼べるようにする (呼び出し規約は bionic の関数と同じ)。
 * 順序の指定 (memorder) は、いちばん強い SEQ_CST として扱う。
 */
#ifndef SPR_ATOMIC_H
#define SPR_ATOMIC_H

#include <stdint.h>
#include <string.h>

#define SPR_SC __ATOMIC_SEQ_CST
#define SPR_AT_OP(T, N, name, op) \
    static T spr_at_##name##_##N(volatile T *p, T v, int mo) \
    { (void)mo; return __atomic_##op(p, v, SPR_SC); }

#define SPR_AT_GEN(T, N) \
    static T spr_at_load_##N(volatile T *p, int mo) { (void)mo; return __atomic_load_n(p, SPR_SC); } \
    static void spr_at_store_##N(volatile T *p, T v, int mo) { (void)mo; __atomic_store_n(p, v, SPR_SC); } \
    static T spr_at_exchange_##N(volatile T *p, T v, int mo) { (void)mo; return __atomic_exchange_n(p, v, SPR_SC); } \
    static _Bool spr_at_compare_exchange_##N(volatile T *p, T *e, T d, _Bool w, int s, int f) \
    { (void)w; (void)s; (void)f; return __atomic_compare_exchange_n(p, e, d, 0, SPR_SC, SPR_SC); } \
    SPR_AT_OP(T, N, fetch_add, fetch_add) SPR_AT_OP(T, N, fetch_sub, fetch_sub) \
    SPR_AT_OP(T, N, fetch_and, fetch_and) SPR_AT_OP(T, N, fetch_or, fetch_or) \
    SPR_AT_OP(T, N, fetch_xor, fetch_xor) SPR_AT_OP(T, N, fetch_nand, fetch_nand) \
    SPR_AT_OP(T, N, add_fetch, add_fetch) SPR_AT_OP(T, N, sub_fetch, sub_fetch) \
    SPR_AT_OP(T, N, and_fetch, and_fetch) SPR_AT_OP(T, N, or_fetch, or_fetch) \
    SPR_AT_OP(T, N, xor_fetch, xor_fetch) SPR_AT_OP(T, N, nand_fetch, nand_fetch)

SPR_AT_GEN(uint8_t, 1)
SPR_AT_GEN(uint16_t, 2)
SPR_AT_GEN(uint32_t, 4)
SPR_AT_GEN(uint64_t, 8)

static _Bool spr_at_test_and_set(volatile void *p, int mo) { (void)mo; return __atomic_test_and_set(p, SPR_SC); }
static void spr_at_clear(volatile _Bool *p, int mo) { (void)mo; __atomic_clear(p, SPR_SC); }
static void spr_at_thread_fence(int mo) { (void)mo; __atomic_thread_fence(SPR_SC); }
static void spr_at_signal_fence(int mo) { (void)mo; __atomic_signal_fence(SPR_SC); }
static _Bool spr_at_is_lock_free(size_t size, void *p) { (void)p; return size == 1 || size == 2 || size == 4 || size == 8; }

#define SPR_AT_NAMES(N) \
    {"__atomic_load_" #N, (void *)spr_at_load_##N}, {"__atomic_store_" #N, (void *)spr_at_store_##N}, \
    {"__atomic_exchange_" #N, (void *)spr_at_exchange_##N}, \
    {"__atomic_compare_exchange_" #N, (void *)spr_at_compare_exchange_##N}, \
    {"__atomic_fetch_add_" #N, (void *)spr_at_fetch_add_##N}, {"__atomic_fetch_sub_" #N, (void *)spr_at_fetch_sub_##N}, \
    {"__atomic_fetch_and_" #N, (void *)spr_at_fetch_and_##N}, {"__atomic_fetch_or_" #N, (void *)spr_at_fetch_or_##N}, \
    {"__atomic_fetch_xor_" #N, (void *)spr_at_fetch_xor_##N}, {"__atomic_fetch_nand_" #N, (void *)spr_at_fetch_nand_##N}, \
    {"__atomic_add_fetch_" #N, (void *)spr_at_add_fetch_##N}, {"__atomic_sub_fetch_" #N, (void *)spr_at_sub_fetch_##N}, \
    {"__atomic_and_fetch_" #N, (void *)spr_at_and_fetch_##N}, {"__atomic_or_fetch_" #N, (void *)spr_at_or_fetch_##N}, \
    {"__atomic_xor_fetch_" #N, (void *)spr_at_xor_fetch_##N}, {"__atomic_nand_fetch_" #N, (void *)spr_at_nand_fetch_##N}

/* 名前から関数を探す (無ければ NULL) */
static void *spr_atomic_lookup(const char *name)
{
    static const struct { const char *n; void *f; } tab[] = {
        SPR_AT_NAMES(1), SPR_AT_NAMES(2), SPR_AT_NAMES(4), SPR_AT_NAMES(8),
        {"__atomic_test_and_set", (void *)spr_at_test_and_set},
        {"__atomic_clear", (void *)spr_at_clear},
        {"__atomic_thread_fence", (void *)spr_at_thread_fence},
        {"__atomic_signal_fence", (void *)spr_at_signal_fence},
        {"__atomic_is_lock_free", (void *)spr_at_is_lock_free},
    };
    size_t i;
    if (strncmp(name, "__atomic_", 9) != 0)
        return NULL;
    for (i = 0; i < sizeof tab / sizeof tab[0]; i++)
        if (!strcmp(name, tab[i].n))
            return tab[i].f;
    return NULL;
}

#endif
