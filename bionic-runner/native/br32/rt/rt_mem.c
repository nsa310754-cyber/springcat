/*
 * br32: 下の 4GB のメモリ。ゲスト (32bit) はこの中の番地しか使えないので、
 * ゲストの malloc・mmap・スタックは、すべてここから取る。
 */
#include <errno.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "rt.h"

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

static pthread_mutex_t mem_lock = PTHREAD_MUTEX_INITIALIZER;
static u32 next_hint = 0x20000000u;

/* 下の 4GB に size バイト (ページ単位) を取る */
u32 lo_map(u32 size, int prot) {
    size = (size + 0xffffu) & ~0xffffu;
    pthread_mutex_lock(&mem_lock);
    u32 start = next_hint;
    for (int round = 0; round < 2; round++) {
        for (u64 a = start; a + size <= 0xfff00000ull; a += 0x100000) {
            void *m = mmap((void *) (uintptr_t) a, size, prot, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
            if (m == MAP_FAILED) continue;
            if ((uintptr_t) m != a) {
                /* 古いカーネルは MAP_FIXED_NOREPLACE を知らず、別の場所に置くことがある */
                munmap(m, size);
                continue;
            }
            next_hint = (u32) (a + size);
            pthread_mutex_unlock(&mem_lock);
            return (u32) a;
        }
        start = 0x01000000u;
    }
    pthread_mutex_unlock(&mem_lock);
    return 0;
}

void lo_unmap(u32 addr, u32 size) {
    size = (size + 0xffffu) & ~0xffffu;
    munmap(G(addr), size);
}

/* ------------------------------------------------------------------ malloc
 * 大きさの組ごとの空きの鎖 (16・32・…・2048 は 16 刻み、そのあとは 2 倍ずつ 1MB まで)。
 * それより大きいものは lo_map で直接。各ブロックの前に 16 バイトの頭 (大きさ・組の番号) を置く。
 */
#define HDR 16u
#define NSMALL 128           /* 16 刻みで 2048 まで */
#define NBIG 10              /* 4096〜2MB (2 倍ずつ) */
#define BIGMAX (1u << 21)
#define ARENA (64u << 20)

typedef struct { u32 size; u32 cls; u32 magic; u32 pad; } hdr_t;
#define HMAGIC 0xb32a110cu
#define HMAGIC_FREE 0xb32af7eeu

static pthread_mutex_t heap_lock = PTHREAD_MUTEX_INITIALIZER; /* lo_map の鍵とは別 */
static u32 freelist[NSMALL + NBIG];
static u32 arena_cur, arena_end;

static int cls_of(u32 size, u32 *csize) {
    if (size <= 2048) {
        u32 c = (size + 15) / 16;
        if (c == 0) c = 1;
        *csize = c * 16;
        return (int) c - 1;
    }
    u32 s = 4096;
    for (int i = 0; i < NBIG; i++, s <<= 1) {
        if (size <= s) { *csize = s; return NSMALL + i; }
    }
    return -1;
}

static u32 arena_take(u32 n) {
    if (arena_cur + n > arena_end || arena_cur == 0) {
        u32 a = lo_map(ARENA, PROT_READ | PROT_WRITE);
        if (!a) return 0;
        arena_cur = a;
        arena_end = a + ARENA;
    }
    u32 r = arena_cur;
    arena_cur += n;
    return r;
}

u32 g_malloc(u32 size) {
    u32 csize;
    int cls = cls_of(size, &csize);
    if (cls < 0) {
        /* 大きいもの: 直接 */
        u32 total = (size + HDR + 0xffffu) & ~0xffffu;
        if (total < size) return 0;
        u32 a = lo_map(total, PROT_READ | PROT_WRITE);
        if (!a) { errno = ENOMEM; return 0; }
        hdr_t *h = G(a);
        h->size = total - HDR;
        h->cls = 0xffffffffu;
        h->magic = HMAGIC;
        return a + HDR;
    }
    pthread_mutex_lock(&heap_lock);
    u32 b = freelist[cls];
    if (b) {
        freelist[cls] = *(u32 *) G(b + HDR);
    } else {
        b = arena_take(csize + HDR);
        if (!b) { pthread_mutex_unlock(&heap_lock); errno = ENOMEM; return 0; }
    }
    pthread_mutex_unlock(&heap_lock);
    hdr_t *h = G(b);
    h->size = csize;
    h->cls = (u32) cls;
    h->magic = HMAGIC;
    return b + HDR;
}

void g_free(u32 p) {
    if (!p) return;
    hdr_t *h = G(p - HDR);
    if (h->magic == HMAGIC + 1) { /* memalign で前をずらしたもの */
        p = h->size;
        h = G(p - HDR);
    }
    if (h->magic != HMAGIC) {
        rt_log("free: おかしな番地 %08x (しるし %08x)", p, h->magic);
        return;
    }
    if (h->cls == 0xffffffffu) {
        lo_unmap(p - HDR, h->size + HDR);
        return;
    }
    h->magic = HMAGIC_FREE;
    pthread_mutex_lock(&heap_lock);
    *(u32 *) G(p) = freelist[h->cls];
    freelist[h->cls] = p - HDR;
    pthread_mutex_unlock(&heap_lock);
}

u32 g_usable(u32 p) {
    if (!p) return 0;
    hdr_t *h = G(p - HDR);
    if (h->magic == HMAGIC + 1) {
        u32 real = h->size;
        hdr_t *r = G(real - HDR);
        return r->size - (p - real);
    }
    return h->size;
}

u32 g_calloc(u32 n, u32 size) {
    u64 t = (u64) n * size;
    if (t > 0xffffffffull) { errno = ENOMEM; return 0; }
    u32 p = g_malloc((u32) t);
    if (p) memset(G(p), 0, (size_t) t);
    return p;
}

u32 g_realloc(u32 p, u32 size) {
    if (!p) return g_malloc(size);
    if (size == 0) { g_free(p); return 0; }
    u32 old = g_usable(p);
    if (size <= old) return p;
    u32 n = g_malloc(size);
    if (!n) return 0;
    memcpy(G(n), G(p), old);
    g_free(p);
    return n;
}

u32 g_memalign(u32 align, u32 size) {
    if (align <= 16) return g_malloc(size);
    if (align & (align - 1)) { errno = EINVAL; return 0; }
    u32 raw = g_malloc(size + align + HDR);
    if (!raw) return 0;
    u32 p = (raw + HDR + align - 1) & ~(align - 1);
    if (p == raw) return raw;
    hdr_t *h = G(p - HDR);
    h->size = raw;           /* もとの番地 */
    h->cls = 0;
    h->magic = HMAGIC + 1;
    return p;
}

u32 g_strdup(const char *s) {
    if (!s) return 0;
    size_t n = strlen(s) + 1;
    u32 p = g_malloc((u32) n);
    if (p) memcpy(G(p), s, n);
    return p;
}

u32 g_memdup(const void *s, u32 n) {
    u32 p = g_malloc(n ? n : 1);
    if (p && n) memcpy(G(p), s, n);
    return p;
}
