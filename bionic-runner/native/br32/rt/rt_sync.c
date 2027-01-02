/*
 * br32: ゲストの pthread_mutex_t などは 4 バイト (32bit の bionic)。ホストのものは大きいので、
 * ゲストの最初の 4 バイトに「札の番号 | 0x80000000」を書き、ホストの物は別の表に置く。
 * ゲストが 0 (や PTHREAD_RECURSIVE_MUTEX_INITIALIZER) で初めにしたときは、使うときに作る。
 */
#include <errno.h>
#include <semaphore.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "rt.h"

#define CHUNK 1024
#define NCHUNK 1024
#define MARK 0x80000000u

typedef union {
    pthread_mutex_t m;
    pthread_cond_t c;
    pthread_rwlock_t rw;
    sem_t s;
} hobj_t;

typedef struct {
    u32 gaddr;
    int kind;
    hobj_t o;
} sslot_t;

static sslot_t *g_chunks[NCHUNK];
static u32 g_n, g_free_head; /* g_free_head = 番号 + 1 */
static u32 *g_next_free;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

static sslot_t *slot(u32 i) { return &g_chunks[i / CHUNK][i % CHUNK]; }

/* ゲストの mutex の種類 (bionic: 0x4000 = 繰り返し、0x8000 = 確かめる) */
static int mutex_type(u32 w) {
    if ((w & 0xc000) == 0x4000) return PTHREAD_MUTEX_RECURSIVE;
    if ((w & 0xc000) == 0x8000) return PTHREAD_MUTEX_ERRORCHECK;
    return PTHREAD_MUTEX_NORMAL;
}

static void make(sslot_t *s, int kind, u32 w, u32 attr) {
    switch (kind) {
        case SY_MUTEX: {
            pthread_mutexattr_t a;
            pthread_mutexattr_init(&a);
            pthread_mutexattr_settype(&a, mutex_type(w));
            pthread_mutex_init(&s->o.m, &a);
            pthread_mutexattr_destroy(&a);
            break;
        }
        case SY_COND: {
            pthread_condattr_t a;
            pthread_condattr_init(&a);
            if (attr) pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
            pthread_cond_init(&s->o.c, &a);
            pthread_condattr_destroy(&a);
            break;
        }
        case SY_RWLOCK: pthread_rwlock_init(&s->o.rw, NULL); break;
        case SY_SEM: sem_init(&s->o.s, 0, w); break;
        default: break;
    }
}

static void *get(u32 gaddr, int kind, u32 attr, int fresh, u32 init_w) {
    if (!gaddr) return NULL;
    volatile u32 *gw = G(gaddr);
    u32 w = *gw;
    if (!fresh && (w & MARK)) {
        u32 i = w & ~MARK;
        if (i < g_n) {
            sslot_t *s = slot(i);
            if (s->gaddr == gaddr && s->kind == kind) return &s->o;
        }
    }
    pthread_mutex_lock(&s_lock);
    /* 鍵を取る間に、ほかのスレッドが作ったかもしれない */
    w = *gw;
    if (!fresh && (w & MARK)) {
        u32 i = w & ~MARK;
        if (i < g_n) {
            sslot_t *s = slot(i);
            if (s->gaddr == gaddr && s->kind == kind) { pthread_mutex_unlock(&s_lock); return &s->o; }
        }
    }
    u32 i;
    if (g_free_head) {
        i = g_free_head - 1;
        g_free_head = g_next_free[i];
    } else {
        if (g_n >= CHUNK * NCHUNK) { pthread_mutex_unlock(&s_lock); rt_fatal("pthread の物が多すぎます"); }
        i = g_n;
        if (!g_chunks[i / CHUNK]) {
            g_chunks[i / CHUNK] = calloc(CHUNK, sizeof(sslot_t));
            g_next_free = realloc(g_next_free, (size_t) (i / CHUNK + 1) * CHUNK * sizeof(u32));
        }
        g_n++;
    }
    sslot_t *s = slot(i);
    s->gaddr = gaddr;
    s->kind = kind;
    make(s, kind, fresh ? init_w : w, attr);
    *gw = MARK | i;
    pthread_mutex_unlock(&s_lock);
    return &s->o;
}

void *sync_obj(u32 gaddr, int kind) { return get(gaddr, kind, 0, 0, 0); }

void sync_del(u32 gaddr, int kind) {
    if (!gaddr) return;
    u32 w = *(volatile u32 *) G(gaddr);
    if (!(w & MARK)) return;
    u32 i = w & ~MARK;
    pthread_mutex_lock(&s_lock);
    if (i < g_n) {
        sslot_t *s = slot(i);
        if (s->gaddr == gaddr && s->kind == kind) {
            switch (kind) {
                case SY_MUTEX: pthread_mutex_destroy(&s->o.m); break;
                case SY_COND: pthread_cond_destroy(&s->o.c); break;
                case SY_RWLOCK: pthread_rwlock_destroy(&s->o.rw); break;
                case SY_SEM: sem_destroy(&s->o.s); break;
                default: break;
            }
            s->gaddr = 0;
            g_next_free[i] = g_free_head;
            g_free_head = i + 1;
        }
    }
    pthread_mutex_unlock(&s_lock);
    *(u32 *) G(gaddr) = 0;
}

/* ------------------------------------------------------------------ 橋渡し */

static pthread_mutex_t *M(u32 a) { return get(a, SY_MUTEX, 0, 0, 0); }

/* 時間 (ゲストの timespec は 32bit の 2 つ) */
static struct timespec *ts_in(u32 a, struct timespec *t) {
    if (!a) return NULL;
    t->tv_sec = *(s32 *) G(a);
    t->tv_nsec = *(s32 *) G(a + 4);
    return t;
}

void th_mutex_init(cpu_t *c, void *d) {
    (void) d;
    u32 type = c->r[1] ? *(u32 *) G(c->r[1]) : 0;
    u32 w = type == PTHREAD_MUTEX_RECURSIVE ? 0x4000 : type == PTHREAD_MUTEX_ERRORCHECK ? 0x8000 : 0;
    sync_del(c->r[0], SY_MUTEX);
    get(c->r[0], SY_MUTEX, 0, 1, w);
    ret_u32(c, 0);
}
void th_mutex_destroy(cpu_t *c, void *d) { (void) d; sync_del(c->r[0], SY_MUTEX); ret_u32(c, 0); }
void th_mutex_lock(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_mutex_lock(M(c->r[0]))); }
void th_mutex_unlock(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_mutex_unlock(M(c->r[0]))); }
void th_mutex_trylock(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_mutex_trylock(M(c->r[0]))); }
void th_mutex_timedlock(cpu_t *c, void *d) {
    (void) d;
    struct timespec t;
    ret_u32(c, (u32) pthread_mutex_timedlock(M(c->r[0]), ts_in(c->r[1], &t)));
}

/* pthread_mutexattr_t・pthread_condattr_t は 4 バイト: 種類をそのまま入れる */
void th_attr4_init(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[0]) = 0; ret_u32(c, 0); }
void th_attr4_set(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[0]) = c->r[1]; ret_u32(c, 0); }
void th_attr4_get(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[1]) = *(u32 *) G(c->r[0]); ret_u32(c, 0); }
void th_ok0(cpu_t *c, void *d) { (void) d; ret_u32(c, 0); }

void th_cond_init(cpu_t *c, void *d) {
    (void) d;
    u32 clk = c->r[1] ? *(u32 *) G(c->r[1]) : 0;
    sync_del(c->r[0], SY_COND);
    get(c->r[0], SY_COND, clk == CLOCK_MONOTONIC, 1, 0);
    ret_u32(c, 0);
}
void th_cond_destroy(cpu_t *c, void *d) { (void) d; sync_del(c->r[0], SY_COND); ret_u32(c, 0); }
void th_cond_signal(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_cond_signal(sync_obj(c->r[0], SY_COND))); }
void th_cond_broadcast(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_cond_broadcast(sync_obj(c->r[0], SY_COND))); }
void th_cond_wait(cpu_t *c, void *d) {
    (void) d;
    ret_u32(c, (u32) pthread_cond_wait(sync_obj(c->r[0], SY_COND), M(c->r[1])));
}
void th_cond_timedwait(cpu_t *c, void *d) {
    (void) d;
    struct timespec t;
    ret_u32(c, (u32) pthread_cond_timedwait(sync_obj(c->r[0], SY_COND), M(c->r[1]), ts_in(c->r[2], &t)));
}
/* 古い Android の pthread_cond_timedwait_relative_np / timedwait_monotonic_np */
void th_cond_timedwait_rel(cpu_t *c, void *d) {
    (void) d;
    struct timespec rel, now, abs;
    ts_in(c->r[2], &rel);
    clock_gettime(CLOCK_REALTIME, &now);
    abs.tv_sec = now.tv_sec + rel.tv_sec;
    abs.tv_nsec = now.tv_nsec + rel.tv_nsec;
    if (abs.tv_nsec >= 1000000000) { abs.tv_sec++; abs.tv_nsec -= 1000000000; }
    ret_u32(c, (u32) pthread_cond_timedwait(sync_obj(c->r[0], SY_COND), M(c->r[1]), &abs));
}

void th_rw_init(cpu_t *c, void *d) { (void) d; sync_del(c->r[0], SY_RWLOCK); get(c->r[0], SY_RWLOCK, 0, 1, 0); ret_u32(c, 0); }
void th_rw_destroy(cpu_t *c, void *d) { (void) d; sync_del(c->r[0], SY_RWLOCK); ret_u32(c, 0); }
void th_rw_rdlock(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_rwlock_rdlock(sync_obj(c->r[0], SY_RWLOCK))); }
void th_rw_wrlock(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_rwlock_wrlock(sync_obj(c->r[0], SY_RWLOCK))); }
void th_rw_tryrdlock(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_rwlock_tryrdlock(sync_obj(c->r[0], SY_RWLOCK))); }
void th_rw_trywrlock(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_rwlock_trywrlock(sync_obj(c->r[0], SY_RWLOCK))); }
void th_rw_unlock(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) pthread_rwlock_unlock(sync_obj(c->r[0], SY_RWLOCK))); }

void th_sem_init(cpu_t *c, void *d) { (void) d; sync_del(c->r[0], SY_SEM); get(c->r[0], SY_SEM, 0, 1, c->r[2]); ret_u32(c, 0); }
void th_sem_destroy(cpu_t *c, void *d) { (void) d; sync_del(c->r[0], SY_SEM); ret_u32(c, 0); }
void th_sem_wait(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) sem_wait(sync_obj(c->r[0], SY_SEM))); }
void th_sem_trywait(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) sem_trywait(sync_obj(c->r[0], SY_SEM))); }
void th_sem_post(cpu_t *c, void *d) { (void) d; ret_u32(c, (u32) sem_post(sync_obj(c->r[0], SY_SEM))); }
void th_sem_timedwait(cpu_t *c, void *d) {
    (void) d;
    struct timespec t;
    ret_u32(c, (u32) sem_timedwait(sync_obj(c->r[0], SY_SEM), ts_in(c->r[1], &t)));
}
void th_sem_getvalue(cpu_t *c, void *d) {
    (void) d;
    int v = 0;
    int r = sem_getvalue(sync_obj(c->r[0], SY_SEM), &v);
    *(s32 *) G(c->r[1]) = v;
    ret_u32(c, (u32) r);
}

/* pthread_once: 0 = まだ、1 = 動いている、2 = 済み */
void th_once(cpu_t *c, void *d) {
    (void) d;
    volatile u32 *o = G(c->r[0]);
    u32 fn = c->r[1];
    for (;;) {
        u32 v = __atomic_load_n(o, __ATOMIC_ACQUIRE);
        if (v == 2) break;
        u32 z = 0;
        if (v == 0 && __atomic_compare_exchange_n(o, &z, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            gcall(fn, 0, NULL);
            __atomic_store_n(o, 2, __ATOMIC_RELEASE);
            break;
        }
        sched_yield();
    }
    ret_u32(c, 0);
}

/* C++ の static の初め (__cxa_guard_*)。libc++ を持たない古いアプリ用 */
static pthread_mutex_t guard_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
void th_guard_acquire(cpu_t *c, void *d) {
    (void) d;
    u8 *g = G(c->r[0]);
    if (__atomic_load_n(g, __ATOMIC_ACQUIRE)) { ret_u32(c, 0); return; }
    pthread_mutex_lock(&guard_lock);
    if (*g) { pthread_mutex_unlock(&guard_lock); ret_u32(c, 0); return; }
    ret_u32(c, 1);
}
void th_guard_release(cpu_t *c, void *d) {
    (void) d;
    __atomic_store_n((u8 *) G(c->r[0]), 1, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&guard_lock);
    ret_u32(c, 0);
}
void th_guard_abort(cpu_t *c, void *d) { (void) d; pthread_mutex_unlock(&guard_lock); ret_u32(c, 0); }
