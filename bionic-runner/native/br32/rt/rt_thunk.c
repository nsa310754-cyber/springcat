/*
 * br32: 橋渡し (thunk)。ゲストが呼ぶ libc などの関数は、下の 4GB の「橋渡しの場所」の番地にしておき、
 * そこへ飛んできたら C の関数を動かす。引数は 32bit の ARM の決まり (AAPCS、softfp) で読む。
 */
#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "rt.h"

#define MAXTHUNK 65536

typedef struct { thunk_fn fn; void *data; const char *name; } thunk_t;

static thunk_t *g_thunks;
static u32 g_nthunk;
static u32 g_thunk_base;

/* 名前 → 番地 */
typedef struct { const char *name; u32 addr; } nm_t;
static nm_t *g_names;
static u32 g_names_cap, g_names_n;

static u32 shash(const char *s) {
    u32 h = 2166136261u;
    while (*s) h = (h ^ (u8) *s++) * 16777619u;
    return h;
}

static u32 names_get(const char *n) {
    if (!g_names) return 0;
    for (u32 i = shash(n) & (g_names_cap - 1);; i = (i + 1) & (g_names_cap - 1)) {
        if (!g_names[i].name) return 0;
        if (!strcmp(g_names[i].name, n)) return g_names[i].addr;
    }
}

static void names_put(const char *n, u32 addr) {
    if ((g_names_n + 1) * 2 > g_names_cap) {
        u32 nc = g_names_cap ? g_names_cap * 2 : 4096;
        nm_t *nt = calloc(nc, sizeof(nm_t));
        for (u32 i = 0; i < g_names_cap; i++) {
            if (!g_names[i].name) continue;
            u32 j = shash(g_names[i].name) & (nc - 1);
            while (nt[j].name) j = (j + 1) & (nc - 1);
            nt[j] = g_names[i];
        }
        free(g_names);
        g_names = nt;
        g_names_cap = nc;
    }
    u32 j = shash(n) & (g_names_cap - 1);
    while (g_names[j].name) {
        if (!strcmp(g_names[j].name, n)) { g_names[j].addr = addr; return; }
        j = (j + 1) & (g_names_cap - 1);
    }
    g_names[j].name = strdup(n);
    g_names[j].addr = addr;
    g_names_n++;
}

void thunk_init(void) {
    g_thunk_base = lo_map(MAXTHUNK * 4, PROT_READ | PROT_WRITE);
    if (!g_thunk_base) rt_fatal("橋渡しの場所が取れません");
    /* 中身は udf (読まれても命令にならない) */
    u32 *p = G(g_thunk_base);
    for (u32 i = 0; i < MAXTHUNK; i++) p[i] = 0xe7f000f0u;
    g_thunks = calloc(MAXTHUNK, sizeof(thunk_t));
}

u32 thunk_new(thunk_fn fn, void *data, const char *name) {
    pthread_mutex_lock(&g_lock);
    if (g_nthunk >= MAXTHUNK) { pthread_mutex_unlock(&g_lock); rt_fatal("橋渡しが多すぎます"); }
    u32 i = g_nthunk++;
    g_thunks[i].fn = fn;
    g_thunks[i].data = data;
    g_thunks[i].name = name;
    pthread_mutex_unlock(&g_lock);
    return g_thunk_base + 4 * i;
}

int thunk_dispatch(cpu_t *c, u32 key) {
    u32 a = key & ~1u;
    if (a < g_thunk_base || a >= g_thunk_base + 4 * g_nthunk) return 0;
    thunk_t *t = &g_thunks[(a - g_thunk_base) / 4];
    static int trace = -1;
    if (trace < 0) trace = getenv("BR32_TRACE") != NULL;
    if (trace) rt_log("呼ぶ %s (%08x %08x %08x %08x) 戻り %08x sp %08x", t->name ? t->name : "?", c->r[0], c->r[1], c->r[2], c->r[3], c->r[14], c->r[13]);
    c->r[15] = a;
    c->thumb = 0;
    errno = 0;
    t->fn(c, t->data);
    if (trace) rt_log("  → %08x %08x", c->r[0], c->r[1]);
    gthread_t *th = (gthread_t *) c;
    if (th->errno_addr && errno) *(int *) G(th->errno_addr) = errno;
    /* 橋渡しが pc を変えていなければ、呼んだところへ戻る */
    if (c->r[15] == a && !c->thumb) {
        u32 lr = c->r[14];
        if (lr & 1) { c->thumb = 1; c->r[15] = lr & ~1u; }
        else { c->thumb = 0; c->r[15] = lr & ~3u; }
    }
    return 1;
}

/* ------------------------------------------------------------------ 引数 */

u32 ga_u32(gargs_t *g) {
    if (g->ncrn < 4) return g->c->r[g->ncrn++];
    u32 v = *(u32 *) G(g->c->r[13] + g->nsaa);
    g->nsaa += 4;
    return v;
}

u64 ga_u64(gargs_t *g) {
    if (g->ncrn & 1) g->ncrn++;
    if (g->ncrn <= 2) {
        u64 v = (u64) g->c->r[g->ncrn] | (u64) g->c->r[g->ncrn + 1] << 32;
        g->ncrn += 2;
        return v;
    }
    g->ncrn = 4;
    g->nsaa = (g->nsaa + 7) & ~7u;
    u64 v;
    memcpy(&v, G(g->c->r[13] + g->nsaa), 8);
    g->nsaa += 8;
    return v;
}

/* ------------------------------------------------------------------ ホストの関数を呼ぶ */

typedef u64 (*fi_t)(u64, u64, u64, u64, u64, u64, u64, u64, double, double, double, double, double, double, double, double,
                    u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64);
typedef double (*fd_t)(u64, u64, u64, u64, u64, u64, u64, u64, double, double, double, double, double, double, double, double,
                       u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64, u64);

static double bits_d(u64 v) { double d; memcpy(&d, &v, 8); return d; }

u64 host_call(void *fn, const char *sig, cpu_t *c, double *dret) {
    gargs_t g;
    ga_init(&g, c);
    u64 x[8] = {0}, st[12] = {0};
    double d[8] = {0};
    int nx = 0, nd = 0, ns = 0;
    u64 tmp[6];
    u32 slot[6];
    char tk[6];
    int ntmp = 0;
    char rt = sig[0];
    for (const char *p = sig + 1; *p; p++) {
        u64 v = 0;
        int fp = 0;
        switch (*p) {
            case 'i': v = (u64) (s64) (s32) ga_u32(&g); break;
            case 'u': case 'p': case 'z': v = ga_u32(&g); break;
            case 'L': v = (u64) (s64) (s32) ga_u32(&g); break;
            case 'l': v = ga_u64(&g); break;
            case 'f': v = ga_u32(&g); fp = 1; break;
            case 'd': v = ga_u64(&g); fp = 1; break;
            case 'h': {
                u32 hv = ga_u32(&g);
                v = hv == 0xffffffffu ? ~0ull : (u64) (uintptr_t) handle_get(hv, H_ANY);
                break;
            }
            case 'F': v = (u64) (uintptr_t) gfile_get(ga_u32(&g)); break;
            case 'M': {
                /* mbstate_t: ゲストは 4 バイト、ホストは 8 バイト */
                u32 a = ga_u32(&g);
                if (a && ntmp < 6) {
                    tmp[ntmp] = *(u32 *) G(a);
                    slot[ntmp] = a;
                    tk[ntmp] = 'M';
                    v = (u64) (uintptr_t) &tmp[ntmp];
                    ntmp++;
                }
                break;
            }
            case 'P': case 'Z': {
                u32 a = ga_u32(&g);
                if (a && ntmp < 6) {
                    tmp[ntmp] = *(u32 *) G(a);
                    slot[ntmp] = a;
                    tk[ntmp] = *p;
                    v = (u64) (uintptr_t) &tmp[ntmp];
                    ntmp++;
                }
                break;
            }
            default: break;
        }
        if (fp) {
            if (nd < 8) d[nd++] = bits_d(v);
            else if (ns < 12) st[ns++] = v;
        } else {
            if (nx < 8) x[nx++] = v;
            else if (ns < 12) st[ns++] = v;
        }
    }
    u64 r;
    if (rt == 'f' || rt == 'd') {
        double dv = ((fd_t) fn)(x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7], d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
                               st[0], st[1], st[2], st[3], st[4], st[5], st[6], st[7], st[8], st[9], st[10], st[11]);
        memcpy(&r, &dv, 8);
        if (dret) *dret = dv;
    } else {
        r = ((fi_t) fn)(x[0], x[1], x[2], x[3], x[4], x[5], x[6], x[7], d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
                        st[0], st[1], st[2], st[3], st[4], st[5], st[6], st[7], st[8], st[9], st[10], st[11]);
    }
    for (int i = 0; i < ntmp; i++) {
        if (tk[i] == 'P' && tmp[i] > 0xffffffffull) rt_log("ホストの番地 %llx が下の 4GB の外です", (unsigned long long) tmp[i]);
        *(u32 *) G(slot[i]) = (u32) tmp[i];
    }
    switch (rt) {
        case 'v': break;
        case 'l': case 'd': ret_u64(c, r); break;
        case 'f': ret_u32(c, (u32) r); break;
        case 'h': ret_u32(c, r == ~0ull ? 0xffffffffu : r ? handle_put((void *) (uintptr_t) r, H_ANY) : 0); break;
        case 'S': ret_u32(c, g_intern((const char *) (uintptr_t) r)); break;
        case 'F': ret_u32(c, gfile_put((void *) (uintptr_t) r)); break;
        case 'p':
            if (r > 0xffffffffull) rt_log("ホストの関数が下の 4GB の外の番地 %llx を返しました", (unsigned long long) r);
            ret_u32(c, (u32) r);
            break;
        default: ret_u32(c, (u32) r); break;
    }
    return r;
}

typedef struct { void *fn; const char *sig; const char *name; } gen_t;

static void th_generic(cpu_t *c, void *data) {
    gen_t *g = data;
    host_call(g->fn, g->sig, c, NULL);
}

static void th_missing(cpu_t *c, void *data) {
    rt_log("まだ用意していない関数 %s が呼ばれました (0 を返します)", (const char *) data);
    c->r[0] = 0;
    c->r[1] = 0;
}

/* ------------------------------------------------------------------ 札 (handle) */

typedef struct { void *p; int kind; } hslot_t;
static hslot_t *g_h;
static u32 g_hn, g_hcap, g_hbase, g_hfree = 0;
#define HSTRIDE 16u
#define HMAX (1u << 20)

u32 handle_put(void *host, int kind) {
    if (!host) return 0;
    if (is_low(host) && kind == H_ANY) return (u32) (uintptr_t) host;
    pthread_mutex_lock(&g_lock);
    if (!g_hbase) {
        g_hbase = lo_map(HMAX * HSTRIDE / 16, PROT_READ | PROT_WRITE);
        g_hcap = HMAX / 16;
        g_h = calloc(g_hcap, sizeof(hslot_t));
    }
    /* 同じ物なら同じ札 (EGL などは比べられることがある) */
    for (u32 i = 0; i < g_hn; i++) if (g_h[i].p == host) { pthread_mutex_unlock(&g_lock); return g_hbase + HSTRIDE * i; }
    u32 i;
    if (g_hfree) { i = g_hfree - 1; g_hfree = 0; }
    else {
        if (g_hn >= g_hcap) { pthread_mutex_unlock(&g_lock); rt_log("札が足りません"); return 0; }
        i = g_hn++;
    }
    g_h[i].p = host;
    g_h[i].kind = kind;
    pthread_mutex_unlock(&g_lock);
    return g_hbase + HSTRIDE * i;
}

void *handle_get(u32 h, int kind) {
    (void) kind;
    if (!h) return NULL;
    if (g_hbase && h >= g_hbase && h < g_hbase + HSTRIDE * g_hcap && ((h - g_hbase) % HSTRIDE) == 0) {
        u32 i = (h - g_hbase) / HSTRIDE;
        if (i < g_hn) return g_h[i].p;
    }
    return (void *) (uintptr_t) h;
}

void handle_del(u32 h) {
    if (g_hbase && h >= g_hbase && h < g_hbase + HSTRIDE * g_hcap) {
        u32 i = (h - g_hbase) / HSTRIDE;
        pthread_mutex_lock(&g_lock);
        if (i < g_hn) { g_h[i].p = NULL; g_hfree = i + 1; }
        pthread_mutex_unlock(&g_lock);
    }
}

/* ------------------------------------------------------------------ ホストの部品 */

static void *g_hostlibs[64];
static int g_nhostlibs;
static const char *const DEFAULT_LIBS[] = {"libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so", "libz.so",
                                           "libEGL.so", "libGLESv2.so", "libGLESv3.so", "libGLESv1_CM.so", "libOpenSLES.so",
                                           "libjnigraphics.so", NULL};
static int g_defaults_opened;

void host_lib_open(const char *name) {
    void *h = dlopen(name, RTLD_NOW);
    if (!h) return;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < g_nhostlibs; i++) if (g_hostlibs[i] == h) { pthread_mutex_unlock(&g_lock); return; }
    if (g_nhostlibs < 64) g_hostlibs[g_nhostlibs++] = h;
    pthread_mutex_unlock(&g_lock);
}

void *host_sym(const char *name) {
    void *f = dlsym(RTLD_DEFAULT, name);
    if (f) return f;
    if (!g_defaults_opened) {
        g_defaults_opened = 1;
        for (int i = 0; DEFAULT_LIBS[i]; i++) host_lib_open(DEFAULT_LIBS[i]);
    }
    for (int i = 0; i < g_nhostlibs; i++) {
        f = dlsym(g_hostlibs[i], name);
        if (f) return f;
    }
    return NULL;
}

/* ------------------------------------------------------------------ 記号 → 橋渡し */

static const tdef_t *find_def(const tdef_t *t, int n, const char *name) {
    for (int i = 0; i < n; i++) if (!strcmp(t[i].name, name)) return &t[i];
    return NULL;
}

u32 thunk_for_symbol(const char *name, int *is_data) {
    *is_data = 0;
    pthread_mutex_lock(&g_lock);
    u32 have = names_get(name);
    pthread_mutex_unlock(&g_lock);
    if (have) return have;
    u32 a = libc_data_symbol(name);
    if (a) {
        *is_data = 1;
        pthread_mutex_lock(&g_lock);
        names_put(name, a);
        pthread_mutex_unlock(&g_lock);
        return a;
    }
    const tdef_t *d = find_def(g_libc_defs, g_libc_ndefs, name);
    if (!d) d = find_def(g_gl_defs, g_gl_ndefs, name);
    if (d) {
        if (d->special) a = thunk_new(d->special, d->sig ? (void *) (intptr_t) *(const int *) d->sig : NULL, d->name);
        else {
            void *fn = d->fn ? d->fn : host_sym(name);
            if (!fn) a = thunk_new(th_missing, (void *) d->name, d->name);
            else {
                gen_t *g = malloc(sizeof *g);
                g->fn = fn;
                g->sig = d->sig;
                g->name = d->name;
                a = thunk_new(th_generic, g, d->name);
            }
        }
    } else {
        /* 表に無い: ホストの部品にあれば、引数はすべて整数として渡す */
        void *fn = host_sym(name);
        if (fn) {
            gen_t *g = malloc(sizeof *g);
            g->fn = fn;
            g->sig = "luuuuuuuu";
            g->name = strdup(name);
            a = thunk_new(th_generic, g, g->name);
            rt_log("型の分からない関数 %s を、整数の引数としてつなぎます", name);
        } else {
            a = thunk_new(th_missing, strdup(name), name);
        }
    }
    pthread_mutex_lock(&g_lock);
    names_put(name, a);
    pthread_mutex_unlock(&g_lock);
    return a;
}

/* ------------------------------------------------------------------ ゲストの関数を呼ぶ */

u64 gcall64(u32 fn, int n, const u32 *args) {
    gthread_t *t = rt_self();
    cpu_t *c = &t->c;
    u32 sp = c->r[13];
    int i;
    for (i = 0; i < n && i < 4; i++) c->r[i] = args[i];
    if (n > 4) {
        u32 nsp = (sp - 4 * (u32) (n - 4)) & ~7u;
        for (int k = 4; k < n; k++) *(u32 *) G(nsp + 4 * (u32) (k - 4)) = args[k];
        c->r[13] = nsp;
    }
    rt_call(c, fn);
    if (c->exit_reason == 2) {
        const u32 *f = (const u32 *) c->scratch;
        u32 pc = f[0] & ~1u;
        int th = (int) (f[0] & 1);
        glib_t *l = rt_lib_of(pc), *ll = rt_lib_of(f[1]);
        u32 w = pc < 0x10000 ? 0 : th ? (u32) *(u16 *) G(pc) | (u32) *(u16 *) G(pc + 2) << 16 : *(u32 *) G(pc);
        rt_fatal("動かせない命令 %08x (%s) at %08x (%s +%x)、lr %08x (%s +%x)、sp %08x", w, th ? "Thumb" : "ARM", pc,
                 l ? l->name : "?", l ? pc - l->base : 0, f[1], ll ? ll->name : "?", ll ? f[1] - ll->base : 0, f[2]);
    }
    c->r[13] = sp;
    return (u64) c->r[0] | (u64) c->r[1] << 32;
}

u32 gcall(u32 fn, int n, const u32 *args) { return (u32) gcall64(fn, n, args); }
