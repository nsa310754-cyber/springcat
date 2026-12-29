/*
 * br32: stdio (FILE*・printf・scanf) の橋渡し。
 * ゲストの FILE* は下の 4GB の小さな箱 (中身は使わない) で、ホストの FILE* と対応させる。
 * printf の仲間は、書式を 1 つずつ読み、ゲストの引数 (32bit の並び) をホストの型にしてから書く。
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <unistd.h>
#include <android/log.h>
#include "rt.h"

#define FBOX 96u

u32 g_sF;                       /* __sF (stdin・stdout・stderr の 3 つ、84 バイトずつ) */
static u32 g_std_vars;          /* stdin・stdout・stderr の変数 (3 つの番地) */

typedef struct { u32 g; FILE *h; } fmap_t;
static fmap_t *g_fm;
static u32 g_fmn, g_fmcap;
static pthread_mutex_t fm_lock = PTHREAD_MUTEX_INITIALIZER;

void stdio_init(void) {
    g_sF = g_calloc(3, 84);
    g_std_vars = g_calloc(3, 4);
    u32 *v = G(g_std_vars);
    v[0] = g_sF;
    v[1] = g_sF + 84;
    v[2] = g_sF + 168;
}

u32 stdio_var(int i) { return g_std_vars + 4u * (u32) i; }

void *gfile_get(u32 g) {
    if (!g) return NULL;
    if (g == g_sF) return stdin;
    if (g == g_sF + 84) return stdout;
    if (g == g_sF + 168) return stderr;
    pthread_mutex_lock(&fm_lock);
    for (u32 i = 0; i < g_fmn; i++) if (g_fm[i].g == g) { FILE *h = g_fm[i].h; pthread_mutex_unlock(&fm_lock); return h; }
    pthread_mutex_unlock(&fm_lock);
    rt_log("知らない FILE* %08x", g);
    return NULL;
}

u32 gfile_put(void *host) {
    if (!host) return 0;
    if (host == stdin) return g_sF;
    if (host == stdout) return g_sF + 84;
    if (host == stderr) return g_sF + 168;
    pthread_mutex_lock(&fm_lock);
    for (u32 i = 0; i < g_fmn; i++) if (g_fm[i].h == host) { u32 g = g_fm[i].g; pthread_mutex_unlock(&fm_lock); return g; }
    if (g_fmn == g_fmcap) {
        g_fmcap = g_fmcap ? g_fmcap * 2 : 64;
        g_fm = realloc(g_fm, g_fmcap * sizeof(fmap_t));
    }
    u32 g = g_calloc(1, FBOX);
    g_fm[g_fmn].g = g;
    g_fm[g_fmn].h = host;
    g_fmn++;
    pthread_mutex_unlock(&fm_lock);
    return g;
}

void gfile_del(u32 g) {
    pthread_mutex_lock(&fm_lock);
    for (u32 i = 0; i < g_fmn; i++) {
        if (g_fm[i].g == g) {
            g_fm[i] = g_fm[--g_fmn];
            pthread_mutex_unlock(&fm_lock);
            g_free(g);
            return;
        }
    }
    pthread_mutex_unlock(&fm_lock);
}

/* ------------------------------------------------------------------ 書式 */

typedef struct { gargs_t *g; u32 ptr; int use_ptr; } va_t;

static u32 va_u32(va_t *v) {
    if (v->use_ptr) {
        u32 x = *(u32 *) G(v->ptr);
        v->ptr += 4;
        return x;
    }
    return ga_u32(v->g);
}

static u64 va_u64(va_t *v) {
    if (v->use_ptr) {
        v->ptr = (v->ptr + 7) & ~7u;
        u64 x;
        memcpy(&x, G(v->ptr), 8);
        v->ptr += 8;
        return x;
    }
    return ga_u64(v->g);
}

typedef struct { char *b; size_t n, cap; } sbuf_t;

static void sb_add(sbuf_t *s, const char *p, size_t n) {
    if (s->n + n + 1 > s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 256;
        while (nc < s->n + n + 1) nc *= 2;
        s->b = realloc(s->b, nc);
        s->cap = nc;
    }
    memcpy(s->b + s->n, p, n);
    s->n += n;
    s->b[s->n] = 0;
}

/* 書式 fmt でゲストの引数を書く。結果は s (ホストのメモリ) */
static void vformat(sbuf_t *s, const char *fmt, va_t *va) {
    char spec[64], tmp[512];
    const char *p = fmt;
    while (*p) {
        if (*p != '%') {
            const char *q = strchr(p, '%');
            size_t n = q ? (size_t) (q - p) : strlen(p);
            sb_add(s, p, n);
            p += n;
            continue;
        }
        const char *st = p++;
        if (*p == '%') { sb_add(s, "%", 1); p++; continue; }
        /* 旗 */
        while (*p && strchr("-+ #0'", *p)) p++;
        int width = -1, prec = -1, star_w = 0, star_p = 0;
        if (*p == '*') { star_w = 1; p++; } else while (*p >= '0' && *p <= '9') p++;
        if (*p == '.') {
            p++;
            if (*p == '*') { star_p = 1; p++; } else while (*p >= '0' && *p <= '9') p++;
        }
        /* 長さ */
        int len = 0; /* 0 = int、1 = long (32bit)、2 = long long、3 = hh、4 = h、5 = L、6 = j (64)、7 = z/t (32) */
        if (p[0] == 'h' && p[1] == 'h') { len = 3; p += 2; }
        else if (p[0] == 'h') { len = 4; p++; }
        else if (p[0] == 'l' && p[1] == 'l') { len = 2; p += 2; }
        else if (p[0] == 'l') { len = 1; p++; }
        else if (p[0] == 'L') { len = 5; p++; }
        else if (p[0] == 'q') { len = 2; p++; }
        else if (p[0] == 'j') { len = 6; p++; }
        else if (p[0] == 'z' || p[0] == 't') { len = 7; p++; }
        char conv = *p;
        if (!conv) break;
        p++;
        /* ホスト用の書式を作る (長さは付け直す) */
        size_t sl = 0;
        spec[sl++] = '%';
        for (const char *q = st + 1; q < p - 1 && sl < 40; q++) {
            if (strchr("hlLqjzt", *q)) continue;
            spec[sl++] = *q;
        }
        if (star_w) width = (s32) va_u32(va);
        if (star_p) prec = (s32) va_u32(va);
        int n = 0;
        char *out = tmp;
        size_t outcap = sizeof tmp;
        char *big = NULL;
#define EMIT(...) do { \
            n = snprintf(out, outcap, __VA_ARGS__); \
            if (n >= (int) outcap) { big = malloc((size_t) n + 1); snprintf(big, (size_t) n + 1, __VA_ARGS__); out = big; } \
        } while (0)
        switch (conv) {
            case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': {
                int sgn = conv == 'd' || conv == 'i';
                s64 sv;
                u64 uv;
                if (len == 2 || len == 6) { uv = va_u64(va); sv = (s64) uv; }
                else {
                    u32 w = va_u32(va);
                    if (len == 3) { sv = (s8) w; uv = (u8) w; }
                    else if (len == 4) { sv = (int16_t) w; uv = (u16) w; }
                    else { sv = (s32) w; uv = w; }
                }
                spec[sl] = 'l'; spec[sl + 1] = 'l'; spec[sl + 2] = conv; spec[sl + 3] = 0;
                if (star_w && star_p) { if (sgn) EMIT(spec, width, prec, (long long) sv); else EMIT(spec, width, prec, (unsigned long long) uv); }
                else if (star_w || star_p) { int a = star_w ? width : prec; if (sgn) EMIT(spec, a, (long long) sv); else EMIT(spec, a, (unsigned long long) uv); }
                else { if (sgn) EMIT(spec, (long long) sv); else EMIT(spec, (unsigned long long) uv); }
                break;
            }
            case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A': {
                u64 b = va_u64(va);
                double d;
                memcpy(&d, &b, 8);
                spec[sl] = conv; spec[sl + 1] = 0;
                if (star_w && star_p) EMIT(spec, width, prec, d);
                else if (star_w || star_p) EMIT(spec, star_w ? width : prec, d);
                else EMIT(spec, d);
                break;
            }
            case 'c': {
                u32 w = va_u32(va);
                if (len == 1) { spec[sl] = 'l'; spec[sl + 1] = 'c'; spec[sl + 2] = 0; }
                else { spec[sl] = 'c'; spec[sl + 1] = 0; }
                if (star_w) EMIT(spec, width, (int) w); else EMIT(spec, (int) w);
                break;
            }
            case 's': {
                u32 a = va_u32(va);
                if (len == 1) { spec[sl] = 'l'; spec[sl + 1] = 's'; spec[sl + 2] = 0; }
                else { spec[sl] = 's'; spec[sl + 1] = 0; }
                const void *sp = a ? G(a) : NULL;
                if (!sp) sp = len == 1 ? (const void *) L"(null)" : (const void *) "(null)";
                if (star_w && star_p) EMIT(spec, width, prec, sp);
                else if (star_w || star_p) EMIT(spec, star_w ? width : prec, sp);
                else EMIT(spec, sp);
                break;
            }
            case 'p': {
                u32 a = va_u32(va);
                if (a) { spec[sl] = '#'; spec[sl + 1] = 'x'; spec[sl + 2] = 0; }
                else { spec[sl] = 's'; spec[sl + 1] = 0; }
                if (star_w) { if (a) EMIT(spec, width, a); else EMIT(spec, width, "(nil)"); }
                else { if (a) EMIT(spec, a); else EMIT(spec, "(nil)"); }
                break;
            }
            case 'n': {
                u32 a = va_u32(va);
                if (a) {
                    if (len == 2 || len == 6) { s64 v = (s64) s->n; memcpy(G(a), &v, 8); }
                    else if (len == 4) *(int16_t *) G(a) = (int16_t) s->n;
                    else if (len == 3) *(s8 *) G(a) = (s8) s->n;
                    else *(s32 *) G(a) = (s32) s->n;
                }
                n = 0;
                break;
            }
            case 'm': {
                spec[sl] = 'm'; spec[sl + 1] = 0;
                EMIT("%s", strerror(errno));
                break;
            }
            default:
                /* 知らない書式は、そのまま書く */
                n = (int) (p - st);
                memcpy(tmp, st, (size_t) n);
                break;
        }
#undef EMIT
        if (n > 0) sb_add(s, out, (size_t) n);
        free(big);
        (void) width;
        (void) prec;
    }
}

int g_format(char *out, size_t cap, const char *fmt, gargs_t *ga, u32 va_ptr, int use_ptr) {
    va_t va = {ga, va_ptr, use_ptr};
    sbuf_t s = {0};
    vformat(&s, fmt, &va);
    int n = (int) s.n;
    if (out && cap) {
        size_t k = s.n < cap - 1 ? s.n : cap - 1;
        if (s.b) memcpy(out, s.b, k);
        out[k] = 0;
    }
    free(s.b);
    return n;
}

static char *format_alloc(const char *fmt, gargs_t *ga, u32 va_ptr, int use_ptr, size_t *len) {
    va_t va = {ga, va_ptr, use_ptr};
    sbuf_t s = {0};
    vformat(&s, fmt, &va);
    if (!s.b) { s.b = malloc(1); s.b[0] = 0; }
    *len = s.n;
    return s.b;
}

/* ------------------------------------------------------------------ printf の仲間 (橋渡し) */

static const char *gstr(u32 a) { return a ? (const char *) G(a) : ""; }

void th_printf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    const char *fmt = gstr(ga_u32(&g));
    size_t n;
    char *s = format_alloc(fmt, &g, 0, 0, &n);
    fwrite(s, 1, n, stdout);
    free(s);
    ret_u32(c, (u32) n);
}

void th_vprintf(cpu_t *c, void *d) {
    (void) d;
    size_t n;
    char *s = format_alloc(gstr(c->r[0]), NULL, c->r[1], 1, &n);
    fwrite(s, 1, n, stdout);
    free(s);
    ret_u32(c, (u32) n);
}

void th_fprintf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    FILE *f = gfile_get(ga_u32(&g));
    const char *fmt = gstr(ga_u32(&g));
    size_t n;
    char *s = format_alloc(fmt, &g, 0, 0, &n);
    if (f) fwrite(s, 1, n, f);
    free(s);
    ret_u32(c, f ? (u32) n : (u32) -1);
}

void th_vfprintf(cpu_t *c, void *d) {
    (void) d;
    FILE *f = gfile_get(c->r[0]);
    size_t n;
    char *s = format_alloc(gstr(c->r[1]), NULL, c->r[2], 1, &n);
    if (f) fwrite(s, 1, n, f);
    free(s);
    ret_u32(c, f ? (u32) n : (u32) -1);
}

void th_dprintf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    int fd = (int) ga_u32(&g);
    const char *fmt = gstr(ga_u32(&g));
    size_t n;
    char *s = format_alloc(fmt, &g, 0, 0, &n);
    ssize_t w = write(fd, s, n);
    free(s);
    ret_u32(c, (u32) w);
}

void th_sprintf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    u32 buf = ga_u32(&g);
    const char *fmt = gstr(ga_u32(&g));
    size_t n;
    char *s = format_alloc(fmt, &g, 0, 0, &n);
    memcpy(G(buf), s, n + 1);
    free(s);
    ret_u32(c, (u32) n);
}

void th_vsprintf(cpu_t *c, void *d) {
    (void) d;
    size_t n;
    char *s = format_alloc(gstr(c->r[1]), NULL, c->r[2], 1, &n);
    memcpy(G(c->r[0]), s, n + 1);
    free(s);
    ret_u32(c, (u32) n);
}

void th_snprintf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    u32 buf = ga_u32(&g), cap = ga_u32(&g);
    const char *fmt = gstr(ga_u32(&g));
    ret_u32(c, (u32) g_format(buf ? G(buf) : NULL, buf ? cap : 0, fmt, &g, 0, 0));
}

void th_vsnprintf(cpu_t *c, void *d) {
    (void) d;
    u32 buf = c->r[0], cap = c->r[1];
    ret_u32(c, (u32) g_format(buf ? G(buf) : NULL, buf ? cap : 0, gstr(c->r[2]), NULL, c->r[3], 1));
}

/* __snprintf_chk(buf, maxlen, flags, slen, fmt, ...) */
void th_snprintf_chk(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    u32 buf = ga_u32(&g), cap = ga_u32(&g);
    ga_u32(&g);
    ga_u32(&g);
    const char *fmt = gstr(ga_u32(&g));
    ret_u32(c, (u32) g_format(buf ? G(buf) : NULL, buf ? cap : 0, fmt, &g, 0, 0));
}

/* __vsnprintf_chk(buf, maxlen, flags, slen, fmt, va) */
void th_vsnprintf_chk(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    u32 buf = ga_u32(&g), cap = ga_u32(&g);
    ga_u32(&g);
    ga_u32(&g);
    u32 fmt = ga_u32(&g), va = ga_u32(&g);
    ret_u32(c, (u32) g_format(buf ? G(buf) : NULL, buf ? cap : 0, gstr(fmt), NULL, va, 1));
}

/* __sprintf_chk(buf, flags, slen, fmt, ...) */
void th_sprintf_chk(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    u32 buf = ga_u32(&g);
    ga_u32(&g);
    ga_u32(&g);
    const char *fmt = gstr(ga_u32(&g));
    size_t n;
    char *s = format_alloc(fmt, &g, 0, 0, &n);
    memcpy(G(buf), s, n + 1);
    free(s);
    ret_u32(c, (u32) n);
}

void th_vsprintf_chk(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    u32 buf = ga_u32(&g);
    ga_u32(&g);
    ga_u32(&g);
    u32 fmt = ga_u32(&g), va = ga_u32(&g);
    size_t n;
    char *s = format_alloc(gstr(fmt), NULL, va, 1, &n);
    memcpy(G(buf), s, n + 1);
    free(s);
    ret_u32(c, (u32) n);
}

void th_asprintf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    u32 out = ga_u32(&g);
    const char *fmt = gstr(ga_u32(&g));
    size_t n;
    char *s = format_alloc(fmt, &g, 0, 0, &n);
    u32 p = g_memdup(s, (u32) n + 1);
    free(s);
    *(u32 *) G(out) = p;
    ret_u32(c, p ? (u32) n : (u32) -1);
}

void th_vasprintf(cpu_t *c, void *d) {
    (void) d;
    size_t n;
    char *s = format_alloc(gstr(c->r[1]), NULL, c->r[2], 1, &n);
    u32 p = g_memdup(s, (u32) n + 1);
    free(s);
    *(u32 *) G(c->r[0]) = p;
    ret_u32(c, p ? (u32) n : (u32) -1);
}

/* __android_log_print(prio, tag, fmt, ...) */
void th_log_print(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    int prio = (int) ga_u32(&g);
    const char *tag = gstr(ga_u32(&g));
    const char *fmt = gstr(ga_u32(&g));
    size_t n;
    char *s = format_alloc(fmt, &g, 0, 0, &n);
    int r = __android_log_write(prio, tag, s);
    if (getenv("BR32_STDERR")) fprintf(stderr, "[log %s] %s\n", tag, s);
    free(s);
    ret_u32(c, (u32) r);
}

void th_log_vprint(cpu_t *c, void *d) {
    (void) d;
    size_t n;
    char *s = format_alloc(gstr(c->r[2]), NULL, c->r[3], 1, &n);
    int r = __android_log_write((int) c->r[0], gstr(c->r[1]), s);
    if (getenv("BR32_STDERR")) fprintf(stderr, "[log %s] %s\n", gstr(c->r[1]), s);
    free(s);
    ret_u32(c, (u32) r);
}

void th_log_write(cpu_t *c, void *d) {
    (void) d;
    if (getenv("BR32_STDERR")) fprintf(stderr, "[log %s] %s\n", gstr(c->r[1]), gstr(c->r[2]));
    ret_u32(c, (u32) __android_log_write((int) c->r[0], gstr(c->r[1]), gstr(c->r[2])));
}

/* __android_log_assert(cond, tag, fmt, ...) */
void th_log_assert(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    ga_u32(&g);
    const char *tag = gstr(ga_u32(&g));
    u32 fmt = ga_u32(&g);
    size_t n;
    char *s = fmt ? format_alloc(gstr(fmt), &g, 0, 0, &n) : strdup("assert");
    rt_fatal("%s: %s", tag, s);
}

/* ------------------------------------------------------------------ scanf の仲間
 * 書式を 1 つずつに分け、ホストの sscanf/fscanf を "%n" 付きで呼ぶ。
 */
typedef struct { const char *s; FILE *f; int pos; } sin_t;

static int scan_piece(sin_t *in, const char *fmt, void *arg, int *used) {
    char f2[80];
    int n = -1, r;
    snprintf(f2, sizeof f2, "%s%%n", fmt);
    if (in->f) r = arg ? fscanf(in->f, f2, arg, &n) : fscanf(in->f, f2, &n);
    else r = arg ? sscanf(in->s + in->pos, f2, arg, &n) : sscanf(in->s + in->pos, f2, &n);
    if (n < 0) return r == EOF ? -1 : 0;
    *used = n;
    in->pos += n;
    return 1;
}

static int vscan(sin_t *in, const char *fmt, va_t *va) {
    int count = 0;
    const char *p = fmt;
    char piece[64];
    while (*p) {
        int used = 0;
        if (*p != '%') {
            /* 空白か、文字そのもの */
            size_t k = 0;
            if (*p == ' ' || *p == '\t' || *p == '\n') {
                while (*p == ' ' || *p == '\t' || *p == '\n') p++;
                piece[k++] = ' ';
            } else {
                piece[k++] = *p++;
            }
            piece[k] = 0;
            int r = scan_piece(in, piece, NULL, &used);
            if (r <= 0) return count ? count : (r < 0 ? -1 : 0);
            continue;
        }
        const char *st = p++;
        if (*p == '%') {
            int r = scan_piece(in, "%%", NULL, &used);
            p++;
            if (r <= 0) return count;
            continue;
        }
        int skip = 0;
        if (*p == '*') { skip = 1; p++; }
        const char *ws = p;
        while (*p >= '0' && *p <= '9') p++;
        int wlen = (int) (p - ws);
        int len = 0;
        if (p[0] == 'h' && p[1] == 'h') { len = 3; p += 2; }
        else if (p[0] == 'h') { len = 4; p++; }
        else if (p[0] == 'l' && p[1] == 'l') { len = 2; p += 2; }
        else if (p[0] == 'l') { len = 1; p++; }
        else if (p[0] == 'L' || p[0] == 'q' || p[0] == 'j') { len = 2; p++; }
        else if (p[0] == 'z' || p[0] == 't') { len = 0; p++; }
        char conv = *p;
        if (!conv) break;
        p++;
        char setb[48];
        if (conv == '[') {
            const char *q = p;
            if (*q == '^') q++;
            if (*q == ']') q++;
            while (*q && *q != ']') q++;
            snprintf(setb, sizeof setb, "[%.*s]", (int) (q - p), p);
            p = *q ? q + 1 : q;
        } else {
            setb[0] = conv;
            setb[1] = 0;
        }
        (void) st;
        snprintf(piece, sizeof piece, "%%%s%.*s%s", skip ? "*" : "", wlen, ws, setb);
        if (skip) {
            int r = scan_piece(in, piece, NULL, &used);
            if (r <= 0) return count ? count : (r < 0 ? -1 : 0);
            continue;
        }
        if (conv == 'n') {
            u32 a = va_u32(va);
            if (a) *(s32 *) G(a) = in->pos;
            continue;
        }
        u32 dst = va_u32(va);
        int r;
        switch (conv) {
            case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': {
                long long v = 0;
                char hp[64];
                snprintf(hp, sizeof hp, "%.*sll%c", (int) (strlen(piece) - 1), piece, conv);
                r = scan_piece(in, hp, &v, &used);
                if (r == 1) {
                    if (len == 2) memcpy(G(dst), &v, 8);
                    else if (len == 4) *(int16_t *) G(dst) = (int16_t) v;
                    else if (len == 3) *(s8 *) G(dst) = (s8) v;
                    else *(s32 *) G(dst) = (s32) v;
                }
                break;
            }
            case 'f': case 'e': case 'g': case 'a': case 'E': case 'G': case 'F': case 'A': {
                double v = 0;
                char hp[64];
                snprintf(hp, sizeof hp, "%.*sl%c", (int) (strlen(piece) - 1), piece, conv);
                r = scan_piece(in, hp, &v, &used);
                if (r == 1) {
                    if (len == 1 || len == 2) memcpy(G(dst), &v, 8);
                    else { float fv = (float) v; memcpy(G(dst), &fv, 4); }
                }
                break;
            }
            case 'p': {
                void *v = NULL;
                r = scan_piece(in, piece, &v, &used);
                if (r == 1) *(u32 *) G(dst) = (u32) (uintptr_t) v;
                break;
            }
            default: /* s・c・[ はゲストの場所へ直接 */
                r = scan_piece(in, piece, G(dst), &used);
                break;
        }
        if (r <= 0) return count ? count : (r < 0 ? -1 : 0);
        count++;
    }
    return count;
}

void th_sscanf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    sin_t in = {gstr(ga_u32(&g)), NULL, 0};
    const char *fmt = gstr(ga_u32(&g));
    va_t va = {&g, 0, 0};
    ret_u32(c, (u32) vscan(&in, fmt, &va));
}

void th_vsscanf(cpu_t *c, void *d) {
    (void) d;
    sin_t in = {gstr(c->r[0]), NULL, 0};
    va_t va = {NULL, c->r[2], 1};
    ret_u32(c, (u32) vscan(&in, gstr(c->r[1]), &va));
}

void th_fscanf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    sin_t in = {NULL, gfile_get(ga_u32(&g)), 0};
    const char *fmt = gstr(ga_u32(&g));
    va_t va = {&g, 0, 0};
    ret_u32(c, in.f ? (u32) vscan(&in, fmt, &va) : (u32) -1);
}

void th_scanf(cpu_t *c, void *d) {
    (void) d;
    gargs_t g; ga_init(&g, c);
    sin_t in = {NULL, stdin, 0};
    const char *fmt = gstr(ga_u32(&g));
    va_t va = {&g, 0, 0};
    ret_u32(c, (u32) vscan(&in, fmt, &va));
}

/* ------------------------------------------------------------------ FILE の開け閉め */

void th_fclose(cpu_t *c, void *d) {
    (void) d;
    u32 g = c->r[0];
    FILE *f = gfile_get(g);
    int r = f ? fclose(f) : -1;
    if (f && f != stdin && f != stdout && f != stderr) gfile_del(g);
    ret_u32(c, (u32) r);
}

void th_pclose(cpu_t *c, void *d) {
    (void) d;
    u32 g = c->r[0];
    FILE *f = gfile_get(g);
    int r = f ? pclose(f) : -1;
    if (f) gfile_del(g);
    ret_u32(c, (u32) r);
}

/* getline(char **line, size_t *n, FILE *f) */
void th_getline(cpu_t *c, void *d) {
    int delim = d ? (int) c->r[2] : '\n';
    u32 lp = c->r[0], np = c->r[1];
    FILE *f = gfile_get(d ? c->r[3] : c->r[2]);
    char *line = NULL;
    size_t cap = 0;
    ssize_t n = f ? getdelim(&line, &cap, delim, f) : -1;
    if (n >= 0) {
        u32 buf = *(u32 *) G(lp), have = *(u32 *) G(np);
        if (!buf || have < (u32) n + 1) {
            buf = g_realloc(buf, (u32) n + 1);
            *(u32 *) G(lp) = buf;
            *(u32 *) G(np) = (u32) n + 1;
        }
        memcpy(G(buf), line, (size_t) n + 1);
    }
    free(line);
    ret_u32(c, (u32) n);
}
