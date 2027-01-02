/*
 * br32: スレッドごとの状態 (仮想の CPU・ゲストのスタック・errno)。
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "rt.h"

#define GSTACK (4u << 20)

static pthread_key_t g_key;
static pthread_once_t g_key_once = PTHREAD_ONCE_INIT;

static void thread_gone(void *p) {
    gthread_t *t = p;
    if (!t) return;
    if (t->stack_lo) lo_unmap(t->stack_lo, t->stack_size);
    if (t->tls_block) g_free(t->tls_block);
    free(t->locals);
    free(t->frames);
    free(t);
}

static void make_key(void) { pthread_key_create(&g_key, thread_gone); }

gthread_t *rt_self(void) {
    pthread_once(&g_key_once, make_key);
    gthread_t *t = pthread_getspecific(g_key);
    if (t) return t;
    t = calloc(1, sizeof *t);
    t->stack_size = GSTACK;
    t->stack_lo = lo_map(GSTACK, PROT_READ | PROT_WRITE);
    if (!t->stack_lo) rt_fatal("ゲストのスタックが取れません");
    t->c.r[13] = t->stack_lo + GSTACK - 64;
    /* TLS の場所 (bionic の 32bit と同じ並び: 0 = 自分、1 = スレッドの番号、2 = errno) */
    t->tls_block = g_calloc(1, 512);
    u32 *tls = G(t->tls_block);
    tls[0] = t->tls_block;
    tls[1] = (u32) gettid();
    t->errno_addr = t->tls_block + 8;
    t->c.tls = t->tls_block;
    rt_cpu_init(&t->c);
    pthread_setspecific(g_key, t);
    return t;
}

void rt_errno_out(gthread_t *t) {
    if (t->errno_addr) *(int *) G(t->errno_addr) = errno;
}
