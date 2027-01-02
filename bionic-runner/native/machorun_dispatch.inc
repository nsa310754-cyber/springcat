/*
 * machorun の GCD (libdispatch の一部) と、メインスレッドの「待ち受けの輪」(run loop)。
 * machorun_fw.c の中に入れて使う。中身は自作。
 * - キュー: メイン・全体 (いくつかのスレッドで並べて動かす)・自分で作るもの (1 つずつ順に)
 * - dispatch_async・sync・after・once・group・semaphore・タイマーの source
 * - run loop: タイマー・メインのキュー・画面 (AppKit) からの知らせを、メインスレッドで順に処理する
 */
#include <poll.h>

static double now_sec(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double) t.tv_sec + t.tv_nsec / 1e9;
}
static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t) t.tv_sec * 1000000000ull + (uint64_t) t.tv_nsec;
}
static pthread_t main_thread;
static int is_main_thread(void) { return pthread_equal(pthread_self(), main_thread); }

/* ---------------------------------------------------------------- キュー */

struct dwork { struct dwork *next; void (*fn)(void *); void *ctx; struct dgroup *grp; int *done; };
struct dq {
    void *isa;
    int kind; /* 0 メイン・1 順に・2 並べて */
    char label[96];
    pthread_mutex_t m;
    struct dwork *head, *tail;
    int running, suspended;
    const void *skey[8]; void *sval[8];
};
struct dgroup { void *isa; long count; pthread_mutex_t m; pthread_cond_t c; struct dwork *notify; struct dq *nq[16]; int nnq; };
struct dsema { void *isa; long count; pthread_mutex_t m; pthread_cond_t c; };
static ocls *C_DQueue, *C_DGroup, *C_DSema, *C_DSource;
/* ずっとあるキュー (見出し付き) */
struct sdq { struct ohdr h; struct dq q; };
static struct sdq main_q = {{OHDR_MAGIC, -1, 0, 0}, {0}}, global_q[3] = {{{OHDR_MAGIC, -1, 0, 0}, {0}}, {{OHDR_MAGIC, -1, 0, 0}, {0}}, {{OHDR_MAGIC, -1, 0, 0}, {0}}};
static uint64_t dq_attr_concurrent[2], dq_attr_serial[2];
static __thread struct dq *cur_queue;

static int wake_fd[2] = {-1, -1};
static void rl_wake(void) {
    if (wake_fd[1] >= 0) { char c = 1; ssize_t r = write(wake_fd[1], &c, 1); (void) r; }
}

/* 働き手のスレッド */
static pthread_mutex_t pool_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pool_c = PTHREAD_COND_INITIALIZER;
static struct dwork *pool_head, *pool_tail;
static int pool_threads, pool_idle;
static void group_leave(struct dgroup *g);
static void run_work(struct dwork *w) {
    w->fn(w->ctx);
    if (w->grp) group_leave(w->grp);
    if (w->done) {
        pthread_mutex_lock(&pool_m);
        *w->done = 1;
        pthread_cond_broadcast(&pool_c);
        pthread_mutex_unlock(&pool_m);
    }
    free(w);
}
static void *pool_main(void *a) {
    (void) a;
    for (;;) {
        pthread_mutex_lock(&pool_m);
        while (!pool_head) {
            pool_idle++;
            pthread_cond_wait(&pool_c, &pool_m);
            pool_idle--;
        }
        struct dwork *w = pool_head;
        pool_head = w->next;
        if (!pool_head) pool_tail = NULL;
        pthread_mutex_unlock(&pool_m);
        void *pool = sh_objc_autoreleasePoolPush();
        run_work(w);
        sh_objc_autoreleasePoolPop(pool);
    }
    return NULL;
}
static void pool_submit(struct dwork *w) {
    w->next = NULL;
    pthread_mutex_lock(&pool_m);
    if (pool_tail) pool_tail->next = w; else pool_head = w;
    pool_tail = w;
    if (!pool_idle && pool_threads < 16) {
        pthread_t t;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&at, 1 << 20);
        if (pthread_create(&t, &at, pool_main, NULL) == 0) pool_threads++;
        pthread_attr_destroy(&at);
    }
    pthread_cond_signal(&pool_c);
    pthread_mutex_unlock(&pool_m);
}
/* 順に動かすキューの中身を、働き手の上で全部動かす */
static void serial_drain(void *p) {
    struct dq *q = p;
    struct dq *prev = cur_queue;
    cur_queue = q;
    for (;;) {
        pthread_mutex_lock(&q->m);
        struct dwork *w = q->suspended ? NULL : q->head;
        if (w) { q->head = w->next; if (!q->head) q->tail = NULL; }
        else q->running = 0;
        pthread_mutex_unlock(&q->m);
        if (!w) break;
        run_work(w);
    }
    cur_queue = prev;
}
static void conc_run(void *p) {
    struct dwork *w = p;
    struct dq *prev = cur_queue;
    cur_queue = (struct dq *) w->next;
    w->next = NULL;
    run_work(w);
    cur_queue = prev;
}
static void q_push(struct dq *q, struct dwork *w) {
    if (!q) q = &global_q[1].q;
    w->next = NULL;
    if (q->kind == 2) {
        struct dwork *x = calloc(1, sizeof(*x));
        x->fn = conc_run;
        x->ctx = w;
        w->next = (struct dwork *) q;
        pool_submit(x);
        return;
    }
    pthread_mutex_lock(&q->m);
    if (q->tail) q->tail->next = w; else q->head = w;
    q->tail = w;
    int start = q->kind == 1 && !q->running && !q->suspended;
    if (start) q->running = 1;
    pthread_mutex_unlock(&q->m);
    if (q->kind == 0) rl_wake();
    else if (start) {
        struct dwork *d = calloc(1, sizeof(*d));
        d->fn = serial_drain;
        d->ctx = q;
        pool_submit(d);
    }
}
/* メインのキューの中身を動かす (メインスレッドで) */
static int main_drain(void) {
    struct dq *q = &main_q.q;
    int n = 0;
    for (;;) {
        pthread_mutex_lock(&q->m);
        struct dwork *w = q->suspended ? NULL : q->head;
        if (w) { q->head = w->next; if (!q->head) q->tail = NULL; }
        pthread_mutex_unlock(&q->m);
        if (!w) break;
        struct dq *prev = cur_queue;
        cur_queue = q;
        run_work(w);
        cur_queue = prev;
        n++;
    }
    return n;
}
static int main_pending(void) {
    pthread_mutex_lock(&main_q.q.m);
    int r = main_q.q.head != NULL && !main_q.q.suspended;
    pthread_mutex_unlock(&main_q.q.m);
    return r;
}

/* ブロックを関数として動かす */
static void blk_run_release(void *b) { blk_call0(b); sh_Block_release(b); }
static struct dwork *work_blk(const void *b) {
    struct dwork *w = calloc(1, sizeof(*w));
    w->fn = blk_run_release;
    w->ctx = sh_Block_copy(b);
    return w;
}
static struct dwork *work_f(void *ctx, void (*fn)(void *)) {
    struct dwork *w = calloc(1, sizeof(*w));
    w->fn = fn;
    w->ctx = ctx;
    return w;
}
static void sh_dispatch_async(struct dq *q, const void *b) { q_push(q, work_blk(b)); }
static void sh_dispatch_async_f(struct dq *q, void *ctx, void (*fn)(void *)) { q_push(q, work_f(ctx, fn)); }
static void sync_run(struct dq *q, struct dwork *w) {
    if (!q) q = &global_q[1].q;
    if (q->kind == 2 || q == cur_queue || (q->kind == 0 && is_main_thread())) {
        struct dq *prev = cur_queue;
        cur_queue = q;
        run_work(w);
        cur_queue = prev;
        return;
    }
    int done = 0;
    w->done = &done;
    q_push(q, w);
    pthread_mutex_lock(&pool_m);
    while (!done) pthread_cond_wait(&pool_c, &pool_m);
    pthread_mutex_unlock(&pool_m);
}
static void blk_run(void *b) { blk_call0(b); }
static void sh_dispatch_sync(struct dq *q, const void *b) { sync_run(q, work_f((void *) b, blk_run)); }
static void sh_dispatch_sync_f(struct dq *q, void *ctx, void (*fn)(void *)) { sync_run(q, work_f(ctx, fn)); }
static struct dq *sh_dispatch_get_global_queue(long id, unsigned long fl) {
    (void) fl;
    return id >= 0x19 ? &global_q[0].q : id <= -2 || id == 0x09 ? &global_q[2].q : &global_q[1].q;
}
static struct dq *sh_dispatch_get_current_queue(void) { return cur_queue ? cur_queue : is_main_thread() ? &main_q.q : &global_q[1].q; }
static struct dq *sh_dispatch_queue_create(const char *label, const void *attr) {
    struct dq *q = class_createInstance_(C_DQueue, 0);
    q->kind = attr == (void *) dq_attr_concurrent ? 2 : 1;
    snprintf(q->label, sizeof(q->label), "%s", label ? label : "");
    pthread_mutex_init(&q->m, NULL);
    return q;
}
static struct dq *sh_dispatch_queue_create_with_target(const char *label, const void *attr, void *t) { (void) t; return sh_dispatch_queue_create(label, attr); }
static const void *sh_dispatch_queue_attr_make(const void *attr, int a, int b) { (void) a; (void) b; return attr; }
static const char *sh_dispatch_queue_get_label(struct dq *q) { if (!q) q = sh_dispatch_get_current_queue(); return q->label; }
static void sh_dispatch_set_target_queue(void *o, void *q) { (void) o; (void) q; }
static void sh_dispatch_suspend(void *o) {
    if (obj_class(o) == C_DQueue || o == &main_q.q) { struct dq *q = o; pthread_mutex_lock(&q->m); q->suspended++; pthread_mutex_unlock(&q->m); }
}
static void dsrc_resume(void *s);
static void sh_dispatch_resume(void *o) {
    if (obj_class(o) == C_DSource) { dsrc_resume(o); return; }
    struct dq *q = o;
    pthread_mutex_lock(&q->m);
    if (q->suspended > 0) q->suspended--;
    int start = q->kind == 1 && !q->suspended && q->head && !q->running;
    if (start) q->running = 1;
    pthread_mutex_unlock(&q->m);
    if (q->kind == 0) rl_wake();
    if (start) {
        struct dwork *d = calloc(1, sizeof(*d));
        d->fn = serial_drain;
        d->ctx = q;
        pool_submit(d);
    }
}
static void sh_dispatch_queue_set_specific(struct dq *q, const void *key, void *v, void (*dtor)(void *)) {
    (void) dtor;
    for (int i = 0; i < 8; i++) if (q->skey[i] == key || !q->skey[i]) { q->skey[i] = key; q->sval[i] = v; return; }
}
static void *sh_dispatch_queue_get_specific(struct dq *q, const void *key) {
    for (int i = 0; q && i < 8; i++) if (q->skey[i] == key) return q->sval[i];
    return NULL;
}
static void *sh_dispatch_get_specific(const void *key) { return sh_dispatch_queue_get_specific(sh_dispatch_get_current_queue(), key); }
static void sh_dispatch_assert_queue(void *q) { (void) q; }

/* 時間 (ナノ秒。0 は今・~0 はずっと) */
static uint64_t sh_dispatch_time(uint64_t when, int64_t delta) {
    if (when == ~0ull) return when;
    uint64_t base = when == 0 ? now_ns() : when;
    return base + (uint64_t) delta;
}
static uint64_t sh_dispatch_walltime(const struct timespec *ts, int64_t delta) {
    struct timespec w;
    clock_gettime(CLOCK_REALTIME, &w);
    int64_t diff = 0;
    if (ts) diff = (int64_t) (ts->tv_sec - w.tv_sec) * 1000000000ll + (ts->tv_nsec - w.tv_nsec);
    return now_ns() + (uint64_t) (diff + delta);
}
static void wait_until(uint64_t t) {
    for (;;) {
        uint64_t n = now_ns();
        if (n >= t) break;
        uint64_t d = t - n;
        struct timespec s = {(time_t) (d / 1000000000ull), (long) (d % 1000000000ull)};
        nanosleep(&s, NULL);
    }
}

/* run loop のタイマー (メインスレッドで動く) */
struct rtimer { double fire, interval; int repeats, valid; void (*fn)(void *); void *ctx; };
static struct rtimer **rtimers;
static int nrtimers, crtimers;
static pthread_mutex_t rt_m = PTHREAD_MUTEX_INITIALIZER;
static struct rtimer *rl_timer(double delay, double interval, int repeats, void (*fn)(void *), void *ctx) {
    struct rtimer *t = calloc(1, sizeof(*t));
    t->fire = now_sec() + (delay > 0 ? delay : 0);
    t->interval = interval;
    t->repeats = repeats;
    t->valid = 1;
    t->fn = fn;
    t->ctx = ctx;
    pthread_mutex_lock(&rt_m);
    if (nrtimers == crtimers) { crtimers = crtimers ? crtimers * 2 : 32; rtimers = realloc(rtimers, sizeof(*rtimers) * (size_t) crtimers); }
    rtimers[nrtimers++] = t;
    pthread_mutex_unlock(&rt_m);
    rl_wake();
    return t;
}
/* 時間の来たタイマーを動かす。次のタイマーまでの秒を返す (無ければ 1e9) */
static double rl_fire_timers(void) {
    double now = now_sec();
    for (;;) {
        struct rtimer *due = NULL;
        pthread_mutex_lock(&rt_m);
        for (int i = 0; i < nrtimers; i++) {
            struct rtimer *t = rtimers[i];
            if (!t->valid) { rtimers[i--] = rtimers[--nrtimers]; free(t); continue; }
            if (t->fire <= now && (!due || t->fire < due->fire)) due = t;
        }
        if (due) {
            if (due->repeats && due->interval > 0) {
                due->fire += due->interval;
                if (due->fire < now) due->fire = now + due->interval;
            } else {
                due->fire = 1e300;
            }
        }
        pthread_mutex_unlock(&rt_m);
        if (!due) break;
        void *pool = sh_objc_autoreleasePoolPush();
        due->fn(due->ctx);
        sh_objc_autoreleasePoolPop(pool);
        if (!due->repeats) due->valid = 0;
    }
    double next = 1e9;
    pthread_mutex_lock(&rt_m);
    for (int i = 0; i < nrtimers; i++) if (rtimers[i]->valid && rtimers[i]->fire - now < next) next = rtimers[i]->fire - now;
    pthread_mutex_unlock(&rt_m);
    return next < 0 ? 0 : next;
}

/* AppKit がつなぐところ: 画面からの知らせを読む fd・待つ前にすること・知らせを読むこと */
static int rl_display_fd = -1;
static void (*rl_before_wait)(void);
static void (*rl_on_display)(void);
static int rl_stop_flag;
/* 1 回まわす。max_wait 秒まで待つ */
static void rl_run_once(double max_wait) {
    if (wake_fd[0] < 0) {
        if (pipe(wake_fd) == 0) { fcntl(wake_fd[0], F_SETFL, O_NONBLOCK); fcntl(wake_fd[1], F_SETFL, O_NONBLOCK); }
    }
    main_drain();
    double next = rl_fire_timers();
    main_drain();
    if (rl_before_wait) rl_before_wait();
    double w = max_wait < next ? max_wait : next;
    if (main_pending()) w = 0;
    struct pollfd p[2];
    int n = 0;
    p[n].fd = wake_fd[0]; p[n].events = POLLIN; n++;
    if (rl_display_fd >= 0) { p[n].fd = rl_display_fd; p[n].events = POLLIN; n++; }
    int ms = w >= 1e6 ? 1000000 : (int) ceil(w * 1000);
    if (poll(p, (nfds_t) n, ms) > 0) {
        if (p[0].revents) { char b[64]; while (read(wake_fd[0], b, sizeof(b)) > 0) {} }
        if (n > 1 && p[1].revents && rl_on_display) rl_on_display();
    }
}
static void sh_dispatch_main(void) {
    for (;;) rl_run_once(1e9);
}

static void after_main(void *p) { struct dwork *w = p; run_work(w); }
struct after_arg { uint64_t when; struct dq *q; struct dwork *w; };
static void *after_thread(void *p) {
    struct after_arg *a = p;
    wait_until(a->when);
    q_push(a->q, a->w);
    free(a);
    return NULL;
}
static void dispatch_after_w(uint64_t when, struct dq *q, struct dwork *w) {
    if (when == ~0ull) { free(w); return; }
    if (!q) q = &global_q[1].q;
    if (q->kind == 0) {
        double d = when > now_ns() ? (double) (when - now_ns()) / 1e9 : 0;
        rl_timer(d, 0, 0, after_main, w);
        return;
    }
    struct after_arg *a = malloc(sizeof(*a));
    *a = (struct after_arg) {when, q, w};
    pthread_t t;
    if (pthread_create(&t, NULL, after_thread, a) == 0) pthread_detach(t);
}
static void sh_dispatch_after(uint64_t when, struct dq *q, const void *b) { dispatch_after_w(when, q, work_blk(b)); }
static void sh_dispatch_after_f(uint64_t when, struct dq *q, void *ctx, void (*fn)(void *)) { dispatch_after_w(when, q, work_f(ctx, fn)); }

/* 1 回だけ */
static pthread_mutex_t once_m = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static void sh_dispatch_once_f(long *pred, void *ctx, void (*fn)(void *)) {
    if (__atomic_load_n(pred, __ATOMIC_ACQUIRE) == ~0l) return;
    pthread_mutex_lock(&once_m);
    if (*pred != ~0l) {
        *pred = 1;
        fn(ctx);
        __atomic_store_n(pred, ~0l, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&once_m);
}
static void sh_dispatch_once(long *pred, const void *b) { sh_dispatch_once_f(pred, (void *) b, blk_run); }

/* 何回か */
static void sh_dispatch_apply(size_t n, void *q, const void *b) {
    (void) q;
    for (size_t i = 0; i < n; i++) ((void (*)(const void *, size_t)) ((const struct blk *) b)->invoke)(b, i);
}
static void sh_dispatch_apply_f(size_t n, void *q, void *ctx, void (*fn)(void *, size_t)) { (void) q; for (size_t i = 0; i < n; i++) fn(ctx, i); }

/* まとまり (group) */
static struct dgroup *sh_dispatch_group_create(void) {
    struct dgroup *g = class_createInstance_(C_DGroup, 0);
    pthread_mutex_init(&g->m, NULL);
    pthread_cond_init(&g->c, NULL);
    return g;
}
static void sh_dispatch_group_enter(struct dgroup *g) { pthread_mutex_lock(&g->m); g->count++; pthread_mutex_unlock(&g->m); objc_retain(g); }
static void group_leave(struct dgroup *g) {
    struct dwork *nl = NULL;
    struct dq *nq[16];
    int nn = 0;
    pthread_mutex_lock(&g->m);
    if (--g->count <= 0) {
        g->count = 0;
        nl = g->notify;
        nn = g->nnq;
        memcpy(nq, g->nq, sizeof(nq));
        g->notify = NULL;
        g->nnq = 0;
        pthread_cond_broadcast(&g->c);
    }
    pthread_mutex_unlock(&g->m);
    for (int i = 0; nl; i++) { struct dwork *w = nl; nl = w->next; q_push(i < nn ? nq[nn - 1 - i] : NULL, w); }
    objc_release(g);
}
static void sh_dispatch_group_leave(struct dgroup *g) { group_leave(g); }
static void sh_dispatch_group_async(struct dgroup *g, struct dq *q, const void *b) {
    sh_dispatch_group_enter(g);
    struct dwork *w = work_blk(b);
    w->grp = g;
    q_push(q, w);
}
static void sh_dispatch_group_async_f(struct dgroup *g, struct dq *q, void *ctx, void (*fn)(void *)) {
    sh_dispatch_group_enter(g);
    struct dwork *w = work_f(ctx, fn);
    w->grp = g;
    q_push(q, w);
}
static long sh_dispatch_group_wait(struct dgroup *g, uint64_t timeout) {
    pthread_mutex_lock(&g->m);
    long r = 0;
    while (g->count > 0) {
        if (timeout == ~0ull) pthread_cond_wait(&g->c, &g->m);
        else {
            uint64_t n = now_ns();
            if (n >= timeout) { r = 1; break; }
            /* 少しずつ待つ (CLOCK_MONOTONIC と cond の時計が違うため) */
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            uint64_t d = timeout - n < 10000000 ? timeout - n : 10000000;
            ts.tv_nsec += (long) d;
            if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
            pthread_cond_timedwait(&g->c, &g->m, &ts);
        }
    }
    pthread_mutex_unlock(&g->m);
    return r;
}
static void group_notify_w(struct dgroup *g, struct dq *q, struct dwork *w) {
    pthread_mutex_lock(&g->m);
    if (g->count <= 0) { pthread_mutex_unlock(&g->m); q_push(q, w); return; }
    w->next = g->notify;
    g->notify = w;
    if (g->nnq < 16) g->nq[g->nnq++] = q;
    pthread_mutex_unlock(&g->m);
}
static void sh_dispatch_group_notify(struct dgroup *g, struct dq *q, const void *b) { group_notify_w(g, q, work_blk(b)); }
static void sh_dispatch_group_notify_f(struct dgroup *g, struct dq *q, void *ctx, void (*fn)(void *)) { group_notify_w(g, q, work_f(ctx, fn)); }

/* 合図 (semaphore) */
static struct dsema *sh_dispatch_semaphore_create(long v) {
    struct dsema *s = class_createInstance_(C_DSema, 0);
    s->count = v;
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    return s;
}
static long sh_dispatch_semaphore_signal(struct dsema *s) {
    pthread_mutex_lock(&s->m);
    s->count++;
    pthread_cond_signal(&s->c);
    pthread_mutex_unlock(&s->m);
    return 0;
}
static long sh_dispatch_semaphore_wait(struct dsema *s, uint64_t timeout) {
    pthread_mutex_lock(&s->m);
    long r = 0;
    while (s->count <= 0) {
        if (timeout == ~0ull) { pthread_cond_wait(&s->c, &s->m); continue; }
        uint64_t n = now_ns();
        if (n >= timeout) { r = 1; break; }
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        uint64_t d = timeout - n < 10000000 ? timeout - n : 10000000;
        ts.tv_nsec += (long) d;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&s->c, &s->m, &ts);
    }
    if (!r) s->count--;
    pthread_mutex_unlock(&s->m);
    return r;
}

/* 知らせの元 (source): タイマーだけ */
struct dsrc { void *isa; int timer; struct dq *q; void *handler, *cancel; void *ctx; void (*hf)(void *); uint64_t start, interval;
              int susp, cancelled, started; unsigned long data; pthread_mutex_t m; pthread_cond_t c; };
static uint64_t dsrc_type_timer[4], dsrc_type_other[4];
static void dsrc_fire(void *p) {
    struct dsrc *s = p;
    if (!s->cancelled) {
        s->data = 1;
        if (s->handler) blk_call0(s->handler);
        else if (s->hf) s->hf(s->ctx);
    }
    objc_release(s);
}
static void *dsrc_thread(void *p) {
    struct dsrc *s = p;
    pthread_mutex_lock(&s->m);
    while (!s->cancelled) {
        if (s->susp > 0 || s->start == ~0ull) { pthread_cond_wait(&s->c, &s->m); continue; }
        uint64_t n = now_ns();
        if (n < s->start) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            uint64_t d = s->start - n < 50000000 ? s->start - n : 50000000;
            ts.tv_nsec += (long) d;
            if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
            pthread_cond_timedwait(&s->c, &s->m, &ts);
            continue;
        }
        s->start = s->interval && s->interval != ~0ull ? s->start + s->interval : ~0ull;
        if (s->start != ~0ull && s->start < n) s->start = n + s->interval;
        objc_retain(s);
        pthread_mutex_unlock(&s->m);
        q_push(s->q, work_f(s, dsrc_fire));
        pthread_mutex_lock(&s->m);
    }
    pthread_mutex_unlock(&s->m);
    if (s->cancel) q_push(s->q, work_blk(s->cancel));
    objc_release(s);
    return NULL;
}
static struct dsrc *sh_dispatch_source_create(const void *type, uintptr_t h, unsigned long mask, struct dq *q) {
    (void) h; (void) mask;
    struct dsrc *s = class_createInstance_(C_DSource, 0);
    s->timer = type == (void *) dsrc_type_timer;
    s->q = q ? q : &global_q[1].q;
    s->susp = 1;
    s->start = ~0ull;
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    if (!s->timer) fprintf(stderr, "machorun: dispatch_source はタイマーだけ使えます\n");
    return s;
}
static void sh_dispatch_source_set_timer(struct dsrc *s, uint64_t start, uint64_t interval, uint64_t leeway) {
    (void) leeway;
    pthread_mutex_lock(&s->m);
    s->start = start == 0 ? now_ns() : start;
    s->interval = interval;
    pthread_cond_broadcast(&s->c);
    pthread_mutex_unlock(&s->m);
}
static void sh_dispatch_source_set_event_handler(struct dsrc *s, const void *b) { void *o = s->handler; s->handler = b ? sh_Block_copy(b) : NULL; if (o) sh_Block_release(o); }
static void sh_dispatch_source_set_event_handler_f(struct dsrc *s, void (*f)(void *)) { s->hf = f; }
static void sh_dispatch_source_set_cancel_handler(struct dsrc *s, const void *b) { s->cancel = b ? sh_Block_copy(b) : NULL; }
static void sh_dispatch_set_context(void *o, void *ctx) { if (obj_class(o) == C_DSource) ((struct dsrc *) o)->ctx = ctx; }
static void *sh_dispatch_get_context(void *o) { return obj_class(o) == C_DSource ? ((struct dsrc *) o)->ctx : NULL; }
static void dsrc_resume(void *p) {
    struct dsrc *s = p;
    pthread_mutex_lock(&s->m);
    if (s->susp > 0) s->susp--;
    int start = !s->started && s->timer;
    if (start) s->started = 1;
    pthread_cond_broadcast(&s->c);
    pthread_mutex_unlock(&s->m);
    if (start) {
        objc_retain(s);
        pthread_t t;
        if (pthread_create(&t, NULL, dsrc_thread, s) == 0) pthread_detach(t);
    }
}
static void sh_dispatch_source_cancel(struct dsrc *s) {
    pthread_mutex_lock(&s->m);
    s->cancelled = 1;
    pthread_cond_broadcast(&s->c);
    pthread_mutex_unlock(&s->m);
}
static long sh_dispatch_source_testcancel(struct dsrc *s) { return s->cancelled; }
static unsigned long sh_dispatch_source_get_data(struct dsrc *s) { return s->data; }
static void *sh_dispatch_retain(void *o) { return objc_retain(o); }
static void sh_dispatch_release(void *o) { objc_release(o); }

static void dispatch_init(void) {
    main_thread = pthread_self();
    C_DQueue = bclass("OS_dispatch_queue", C_NSObject, sizeof(struct dq));
    C_DGroup = bclass("OS_dispatch_group", C_NSObject, sizeof(struct dgroup));
    C_DSema = bclass("OS_dispatch_semaphore", C_NSObject, sizeof(struct dsema));
    C_DSource = bclass("OS_dispatch_source", C_NSObject, sizeof(struct dsrc));
    main_q.q.isa = C_DQueue;
    main_q.q.kind = 0;
    snprintf(main_q.q.label, sizeof(main_q.q.label), "com.apple.main-thread");
    pthread_mutex_init(&main_q.q.m, NULL);
    const char *gl[3] = {"com.apple.root.user-interactive-qos", "com.apple.root.default-qos", "com.apple.root.background-qos"};
    for (int i = 0; i < 3; i++) {
        global_q[i].q.isa = C_DQueue;
        global_q[i].q.kind = 2;
        snprintf(global_q[i].q.label, sizeof(global_q[i].q.label), "%s", gl[i]);
        pthread_mutex_init(&global_q[i].q.m, NULL);
    }
}

/* CFRunLoop も、この輪を使う */
static uint64_t cf_runloop_main[2];
static void *sh_CFRunLoopGetMain(void) { return cf_runloop_main; }
static void sh_CFRunLoopRun(void) {
    rl_stop_flag = 0;
    while (!rl_stop_flag) rl_run_once(1e9);
    rl_stop_flag = 0;
}
static int sh_CFRunLoopRunInMode(const void *mode, double secs, int once) {
    (void) mode;
    double end = now_sec() + secs;
    rl_stop_flag = 0;
    do {
        double w = end - now_sec();
        if (w < 0) w = 0;
        rl_run_once(w);
        if (once) break;
    } while (now_sec() < end && !rl_stop_flag);
    int r = rl_stop_flag ? 2 : 3;
    rl_stop_flag = 0;
    return r;
}
static void sh_CFRunLoopStop(void *rl) { (void) rl; rl_stop_flag = 1; rl_wake(); }
static void sh_CFRunLoopWakeUp(void *rl) { (void) rl; rl_wake(); }
static double sh_CFAbsoluteTimeGetCurrent(void) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return (double) t.tv_sec + t.tv_nsec / 1e9 - 978307200.0;
}
CSTR(cf_default_mode, "kCFRunLoopDefaultMode")
CSTR(cf_common_modes, "kCFRunLoopCommonModes")

#define DISPATCH_ENTRIES \
    S("__dispatch_main_q", &main_q.q), S("__dispatch_queue_attr_concurrent", dq_attr_concurrent), \
    S("__dispatch_source_type_timer", dsrc_type_timer), S("__dispatch_source_type_read", dsrc_type_other), \
    S("__dispatch_source_type_write", dsrc_type_other), S("__dispatch_source_type_signal", dsrc_type_other), \
    S("__dispatch_source_type_data_add", dsrc_type_other), S("__dispatch_source_type_data_or", dsrc_type_other), \
    S("_dispatch_async", sh_dispatch_async), S("_dispatch_async_f", sh_dispatch_async_f), \
    S("_dispatch_sync", sh_dispatch_sync), S("_dispatch_sync_f", sh_dispatch_sync_f), \
    S("_dispatch_barrier_async", sh_dispatch_async), S("_dispatch_barrier_async_f", sh_dispatch_async_f), \
    S("_dispatch_barrier_sync", sh_dispatch_sync), S("_dispatch_barrier_sync_f", sh_dispatch_sync_f), \
    S("_dispatch_async_and_wait", sh_dispatch_sync), \
    S("_dispatch_get_global_queue", sh_dispatch_get_global_queue), S("_dispatch_get_current_queue", sh_dispatch_get_current_queue), \
    S("_dispatch_queue_create", sh_dispatch_queue_create), \
    S("_dispatch_queue_create_with_target$V2", sh_dispatch_queue_create_with_target), \
    S("_dispatch_queue_attr_make_with_qos_class", sh_dispatch_queue_attr_make), \
    S("_dispatch_queue_attr_make_initially_inactive", sh_objc_opt_self), \
    S("_dispatch_queue_attr_make_with_autorelease_frequency", sh_dispatch_queue_attr_make), \
    S("_dispatch_queue_get_label", sh_dispatch_queue_get_label), S("_dispatch_set_target_queue", sh_dispatch_set_target_queue), \
    S("_dispatch_suspend", sh_dispatch_suspend), S("_dispatch_resume", sh_dispatch_resume), S("_dispatch_activate", sh_dispatch_resume), \
    S("_dispatch_queue_set_specific", sh_dispatch_queue_set_specific), S("_dispatch_queue_get_specific", sh_dispatch_queue_get_specific), \
    S("_dispatch_get_specific", sh_dispatch_get_specific), S("_dispatch_assert_queue$V2", sh_dispatch_assert_queue), \
    S("_dispatch_assert_queue_not$V2", sh_dispatch_assert_queue), S("_dispatch_time", sh_dispatch_time), \
    S("_dispatch_walltime", sh_dispatch_walltime), S("_dispatch_main", sh_dispatch_main), \
    S("_dispatch_after", sh_dispatch_after), S("_dispatch_after_f", sh_dispatch_after_f), \
    S("_dispatch_once", sh_dispatch_once), S("_dispatch_once_f", sh_dispatch_once_f), \
    S("_dispatch_apply", sh_dispatch_apply), S("_dispatch_apply_f", sh_dispatch_apply_f), \
    S("_dispatch_group_create", sh_dispatch_group_create), S("_dispatch_group_enter", sh_dispatch_group_enter), \
    S("_dispatch_group_leave", sh_dispatch_group_leave), S("_dispatch_group_async", sh_dispatch_group_async), \
    S("_dispatch_group_async_f", sh_dispatch_group_async_f), S("_dispatch_group_wait", sh_dispatch_group_wait), \
    S("_dispatch_group_notify", sh_dispatch_group_notify), S("_dispatch_group_notify_f", sh_dispatch_group_notify_f), \
    S("_dispatch_semaphore_create", sh_dispatch_semaphore_create), S("_dispatch_semaphore_signal", sh_dispatch_semaphore_signal), \
    S("_dispatch_semaphore_wait", sh_dispatch_semaphore_wait), S("_dispatch_source_create", sh_dispatch_source_create), \
    S("_dispatch_source_set_timer", sh_dispatch_source_set_timer), \
    S("_dispatch_source_set_event_handler", sh_dispatch_source_set_event_handler), \
    S("_dispatch_source_set_event_handler_f", sh_dispatch_source_set_event_handler_f), \
    S("_dispatch_source_set_cancel_handler", sh_dispatch_source_set_cancel_handler), \
    S("_dispatch_source_cancel", sh_dispatch_source_cancel), S("_dispatch_source_testcancel", sh_dispatch_source_testcancel), \
    S("_dispatch_source_get_data", sh_dispatch_source_get_data), S("_dispatch_set_context", sh_dispatch_set_context), \
    S("_dispatch_get_context", sh_dispatch_get_context), S("_dispatch_retain", sh_dispatch_retain), \
    S("_dispatch_release", sh_dispatch_release), \
    S("_CFRunLoopGetMain", sh_CFRunLoopGetMain), S("_CFRunLoopGetCurrent", sh_CFRunLoopGetMain), \
    S("_CFRunLoopRun", sh_CFRunLoopRun), S("_CFRunLoopRunInMode", sh_CFRunLoopRunInMode), \
    S("_CFRunLoopStop", sh_CFRunLoopStop), S("_CFRunLoopWakeUp", sh_CFRunLoopWakeUp), \
    S("_CFAbsoluteTimeGetCurrent", sh_CFAbsoluteTimeGetCurrent), \
    S("_kCFRunLoopDefaultMode", &cf_default_mode_p), S("_kCFRunLoopCommonModes", &cf_common_modes_p),
