/*
 * br32: libc の橋渡しのうち、型の文字列だけでは足りないもの (並びの違う構造・ゲストの関数を受け取るもの など)。
 * 32bit の Android (bionic) の並びに合わせる。
 */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <locale.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include "rt.h"

static const char *gstr(u32 a) { return a ? (const char *) G(a) : NULL; }

/* ------------------------------------------------------------------ 文字列を下の 4GB に */

typedef struct istr { struct istr *next; u32 h, g; char *s; } istr_t;
static istr_t *g_itab[1024];
static pthread_mutex_t i_lock = PTHREAD_MUTEX_INITIALIZER;

u32 g_intern(const char *s) {
    if (!s) return 0;
    if (is_low(s)) return GA(s);
    u32 h = 2166136261u;
    for (const char *p = s; *p; p++) h = (h ^ (u8) *p) * 16777619u;
    pthread_mutex_lock(&i_lock);
    for (istr_t *e = g_itab[h & 1023]; e; e = e->next) {
        if (e->h == h && !strcmp(e->s, s)) { pthread_mutex_unlock(&i_lock); return e->g; }
    }
    istr_t *e = malloc(sizeof *e);
    e->h = h;
    e->g = g_strdup(s);
    e->s = G(e->g);
    e->next = g_itab[h & 1023];
    g_itab[h & 1023] = e;
    pthread_mutex_unlock(&i_lock);
    return e->g;
}

/* ------------------------------------------------------------------ メモリ */

void th_malloc(cpu_t *c, void *d) { (void) d; ret_u32(c, g_malloc(c->r[0])); }
void th_free(cpu_t *c, void *d) { (void) d; g_free(c->r[0]); }
void th_calloc(cpu_t *c, void *d) { (void) d; ret_u32(c, g_calloc(c->r[0], c->r[1])); }
void th_realloc(cpu_t *c, void *d) { (void) d; ret_u32(c, g_realloc(c->r[0], c->r[1])); }
void th_memalign(cpu_t *c, void *d) { (void) d; ret_u32(c, g_memalign(c->r[0], c->r[1])); }
void th_valloc(cpu_t *c, void *d) { (void) d; ret_u32(c, g_memalign(4096, c->r[0])); }
void th_posix_memalign(cpu_t *c, void *d) {
    (void) d;
    u32 p = g_memalign(c->r[1], c->r[2]);
    if (!p) { ret_u32(c, ENOMEM); return; }
    *(u32 *) G(c->r[0]) = p;
    ret_u32(c, 0);
}
void th_usable(cpu_t *c, void *d) { (void) d; ret_u32(c, g_usable(c->r[0])); }
void th_strdup(cpu_t *c, void *d) { (void) d; ret_u32(c, c->r[0] ? g_strdup(G(c->r[0])) : 0); }
void th_strndup(cpu_t *c, void *d) {
    (void) d;
    const char *s = G(c->r[0]);
    u32 n = (u32) strnlen(s, c->r[1]);
    u32 p = g_malloc(n + 1);
    if (p) { memcpy(G(p), s, n); ((char *) G(p))[n] = 0; }
    ret_u32(c, p);
}
/* operator new / delete (古い libstdc++ 用) */
void th_new(cpu_t *c, void *d) { (void) d; u32 p = g_malloc(c->r[0] ? c->r[0] : 1); if (!p) rt_fatal("new: メモリが足りません"); ret_u32(c, p); }
void th_new_nothrow(cpu_t *c, void *d) { (void) d; ret_u32(c, g_malloc(c->r[0] ? c->r[0] : 1)); }

void th_mmap(cpu_t *c, void *d) {
    gargs_t g;
    ga_init(&g, c);
    u32 addr = ga_u32(&g), len = ga_u32(&g);
    int prot = (int) ga_u32(&g), flags = (int) ga_u32(&g), fd = (int) ga_u32(&g);
    s64 off = d ? (s64) ga_u64(&g) : (s64) (s32) ga_u32(&g); /* d != NULL なら mmap64 */
    void *r;
    if (flags & MAP_FIXED) {
        r = mmap(G(addr), len, prot, flags, fd, off);
    } else {
        u32 a = lo_map(len, PROT_NONE);
        if (!a) { errno = ENOMEM; ret_u32(c, 0xffffffffu); return; }
        r = mmap(G(a), len, prot, flags | MAP_FIXED, fd, off);
        if (r == MAP_FAILED) { int e = errno; munmap(G(a), len); errno = e; }
    }
    ret_u32(c, r == MAP_FAILED ? 0xffffffffu : GA(r));
}

void th_mremap(cpu_t *c, void *d) {
    (void) d;
    u32 old = c->r[0], olen = c->r[1], nlen = c->r[2], fl = c->r[3];
    void *r = mremap(G(old), olen, nlen, 0);
    if (r == MAP_FAILED && (fl & MREMAP_MAYMOVE)) {
        u32 a = lo_map(nlen, PROT_NONE);
        if (a) r = mremap(G(old), olen, nlen, MREMAP_MAYMOVE | MREMAP_FIXED, G(a));
    }
    ret_u32(c, r == MAP_FAILED ? 0xffffffffu : GA(r));
}

/* ------------------------------------------------------------------ errno・TLS など */

void th_errno(cpu_t *c, void *d) { (void) d; ret_u32(c, ((gthread_t *) c)->errno_addr); }

void th_stack_chk_fail(cpu_t *c, void *d) { (void) d; rt_fatal("スタックがこわれました (__stack_chk_fail、pc の戻り先 %08x)", c->r[14]); }

void th_assert2(cpu_t *c, void *d) {
    (void) d;
    rt_fatal("%s:%u: %s: 確かめに失敗: %s", gstr(c->r[0]) ?: "?", c->r[1], gstr(c->r[2]) ?: "?", gstr(c->r[3]) ?: "?");
}
void th_assert(cpu_t *c, void *d) {
    (void) d;
    rt_fatal("%s:%u: 確かめに失敗: %s", gstr(c->r[0]) ?: "?", c->r[1], gstr(c->r[2]) ?: "?");
}

void th_abort(cpu_t *c, void *d) { (void) d; rt_fatal("ゲストが abort しました (戻り先 %08x)", c->r[14]); }

/* 32bit の ARM が持つ機能 (HWCAP) */
#define HWCAP_ARM_ (1u << 1 | 1u << 2 | 1u << 3 | 1u << 6 | 1u << 7 | 1u << 12 | 1u << 13 | 1u << 15 | 1u << 16 | 1u << 17 | 1u << 18 | 1u << 19 | 1u << 22)
#define HWCAP2_ARM_ 0u

void th_getauxval(cpu_t *c, void *d) {
    (void) d;
    u32 t = c->r[0];
    if (t == AT_HWCAP) { ret_u32(c, HWCAP_ARM_); return; }
    if (t == AT_HWCAP2) {
        /* AES・PMULL・SHA1・SHA2・CRC32 は、ホストが持っていれば (仮想 CPU は持つ) */
        unsigned long h = getauxval(AT_HWCAP);
        u32 v = 0;
        if (h & (1ul << 3)) v |= 1u << 0 | 1u << 1;  /* aes / pmull */
        if (h & (1ul << 5)) v |= 1u << 2;            /* sha1 */
        if (h & (1ul << 6)) v |= 1u << 3;            /* sha2 */
        if (h & (1ul << 7)) v |= 1u << 4;            /* crc32 */
        (void) v;
        ret_u32(c, 0); /* 仮想 CPU が暗号の命令をまだ持たないので、無いことにする */
        return;
    }
    if (t == AT_PAGESZ) { ret_u32(c, (u32) getpagesize()); return; }
    if (t == AT_RANDOM) {
        static u32 rnd;
        if (!rnd) { rnd = g_malloc(16); arc4random_buf(G(rnd), 16); }
        ret_u32(c, rnd);
        return;
    }
    if (t == AT_PLATFORM) { ret_u32(c, g_intern("v8l")); return; }
    ret_u32(c, (u32) getauxval(t));
}

void th_uname(cpu_t *c, void *d) {
    (void) d;
    struct utsname *u = G(c->r[0]);
    int r = uname(u);
    if (!r) snprintf(u->machine, sizeof u->machine, "armv8l");
    ret_u32(c, (u32) r);
}

/* ------------------------------------------------------------------ 時間 (ゲストの time_t は 32bit) */

typedef struct { s32 sec, nsec; } gts_t;
typedef struct { s32 tm[9]; s32 gmtoff; u32 zone; } gtm_t;

static void tm_out(u32 g, const struct tm *t) {
    gtm_t *o = G(g);
    o->tm[0] = t->tm_sec; o->tm[1] = t->tm_min; o->tm[2] = t->tm_hour; o->tm[3] = t->tm_mday; o->tm[4] = t->tm_mon;
    o->tm[5] = t->tm_year; o->tm[6] = t->tm_wday; o->tm[7] = t->tm_yday; o->tm[8] = t->tm_isdst;
    o->gmtoff = (s32) t->tm_gmtoff;
    o->zone = g_intern(t->tm_zone);
}

static void tm_in(u32 g, struct tm *t) {
    const gtm_t *o = G(g);
    memset(t, 0, sizeof *t);
    t->tm_sec = o->tm[0]; t->tm_min = o->tm[1]; t->tm_hour = o->tm[2]; t->tm_mday = o->tm[3]; t->tm_mon = o->tm[4];
    t->tm_year = o->tm[5]; t->tm_wday = o->tm[6]; t->tm_yday = o->tm[7]; t->tm_isdst = o->tm[8];
    t->tm_gmtoff = o->gmtoff;
    t->tm_zone = o->zone ? G(o->zone) : NULL;
}

static u32 tls_buf(int which, u32 size) {
    gthread_t *t = rt_self();
    u32 *slots = G(t->tls_block + 256);
    if (!slots[which]) slots[which] = g_calloc(1, size);
    return slots[which];
}

void th_time(cpu_t *c, void *d) {
    (void) d;
    time_t t = time(NULL);
    if (c->r[0]) *(s32 *) G(c->r[0]) = (s32) t;
    ret_u32(c, (u32) t);
}

void th_gettimeofday(cpu_t *c, void *d) {
    (void) d;
    struct timeval tv;
    int r = gettimeofday(&tv, NULL);
    if (c->r[0]) { s32 *o = G(c->r[0]); o[0] = (s32) tv.tv_sec; o[1] = (s32) tv.tv_usec; }
    if (c->r[1]) memset(G(c->r[1]), 0, 8);
    ret_u32(c, (u32) r);
}

void th_settimeofday(cpu_t *c, void *d) { (void) d; errno = EPERM; ret_u32(c, (u32) -1); }

void th_clock_gettime(cpu_t *c, void *d) {
    (void) d;
    struct timespec ts;
    int r = clock_gettime((clockid_t) c->r[0], &ts);
    if (!r && c->r[1]) { gts_t *o = G(c->r[1]); o->sec = (s32) ts.tv_sec; o->nsec = (s32) ts.tv_nsec; }
    ret_u32(c, (u32) r);
}

void th_clock_getres(cpu_t *c, void *d) {
    (void) d;
    struct timespec ts;
    int r = clock_getres((clockid_t) c->r[0], &ts);
    if (!r && c->r[1]) { gts_t *o = G(c->r[1]); o->sec = (s32) ts.tv_sec; o->nsec = (s32) ts.tv_nsec; }
    ret_u32(c, (u32) r);
}

void th_nanosleep(cpu_t *c, void *d) {
    (void) d;
    const gts_t *i = G(c->r[0]);
    struct timespec a = {i->sec, i->nsec}, rem = {0, 0};
    int r = nanosleep(&a, &rem);
    if (c->r[1]) { gts_t *o = G(c->r[1]); o->sec = (s32) rem.tv_sec; o->nsec = (s32) rem.tv_nsec; }
    ret_u32(c, (u32) r);
}

void th_clock_nanosleep(cpu_t *c, void *d) {
    (void) d;
    const gts_t *i = G(c->r[2]);
    struct timespec a = {i->sec, i->nsec}, rem = {0, 0};
    int r = clock_nanosleep((clockid_t) c->r[0], (int) c->r[1], &a, &rem);
    if (c->r[3]) { gts_t *o = G(c->r[3]); o->sec = (s32) rem.tv_sec; o->nsec = (s32) rem.tv_nsec; }
    ret_u32(c, (u32) r);
}

void th_localtime_r(cpu_t *c, void *d) {
    time_t t = *(s32 *) G(c->r[0]);
    struct tm tm;
    struct tm *r = d ? gmtime_r(&t, &tm) : localtime_r(&t, &tm);
    if (!r) { ret_u32(c, 0); return; }
    tm_out(c->r[1], &tm);
    ret_u32(c, c->r[1]);
}

void th_localtime(cpu_t *c, void *d) {
    time_t t = *(s32 *) G(c->r[0]);
    struct tm tm;
    struct tm *r = d ? gmtime_r(&t, &tm) : localtime_r(&t, &tm);
    if (!r) { ret_u32(c, 0); return; }
    u32 b = tls_buf(0, sizeof(gtm_t));
    tm_out(b, &tm);
    ret_u32(c, b);
}

void th_mktime(cpu_t *c, void *d) {
    struct tm tm;
    tm_in(c->r[0], &tm);
    time_t t = d ? timegm(&tm) : mktime(&tm);
    if (t != (time_t) -1) tm_out(c->r[0], &tm);
    ret_u32(c, (u32) t);
}

void th_strftime(cpu_t *c, void *d) {
    (void) d;
    struct tm tm;
    tm_in(c->r[3], &tm);
    ret_u32(c, (u32) strftime(G(c->r[0]), c->r[1], gstr(c->r[2]), &tm));
}

void th_strptime(cpu_t *c, void *d) {
    (void) d;
    struct tm tm;
    tm_in(c->r[2], &tm);
    char *r = strptime(gstr(c->r[0]), gstr(c->r[1]), &tm);
    tm_out(c->r[2], &tm);
    ret_u32(c, GA(r));
}

void th_asctime(cpu_t *c, void *d) {
    (void) d;
    struct tm tm;
    tm_in(c->r[0], &tm);
    char buf[64];
    u32 b = tls_buf(1, 64);
    asctime_r(&tm, buf);
    memcpy(G(b), buf, 64);
    ret_u32(c, b);
}

void th_ctime(cpu_t *c, void *d) {
    (void) d;
    time_t t = *(s32 *) G(c->r[0]);
    char buf[64];
    u32 b = tls_buf(1, 64);
    if (!ctime_r(&t, buf)) { ret_u32(c, 0); return; }
    memcpy(G(b), buf, 64);
    ret_u32(c, b);
}

void th_difftime(cpu_t *c, void *d) {
    (void) d;
    double r = (double) (s32) c->r[0] - (double) (s32) c->r[1];
    u64 b;
    memcpy(&b, &r, 8);
    ret_u64(c, b);
}

void th_select(cpu_t *c, void *d) {
    (void) d;
    gargs_t g;
    ga_init(&g, c);
    int n = (int) ga_u32(&g);
    u32 r = ga_u32(&g), w = ga_u32(&g), e = ga_u32(&g), tv = ga_u32(&g);
    struct timeval t, *tp = NULL;
    if (tv) { s32 *i = G(tv); t.tv_sec = i[0]; t.tv_usec = i[1]; tp = &t; }
    int res = select(n, G(r), G(w), G(e), tp);
    if (tv) { s32 *o = G(tv); o[0] = (s32) t.tv_sec; o[1] = (s32) t.tv_usec; }
    ret_u32(c, (u32) res);
}

/* ------------------------------------------------------------------ stat (32bit の並び、104 バイト) */

static void stat_out(u32 g, const struct stat *s) {
    u8 *o = G(g);
    memset(o, 0, 104);
    u64 v;
    v = s->st_dev; memcpy(o + 0, &v, 8);
    *(u32 *) (o + 12) = (u32) s->st_ino;
    *(u32 *) (o + 16) = s->st_mode;
    *(u32 *) (o + 20) = (u32) s->st_nlink;
    *(u32 *) (o + 24) = s->st_uid;
    *(u32 *) (o + 28) = s->st_gid;
    v = s->st_rdev; memcpy(o + 32, &v, 8);
    s64 sz = s->st_size; memcpy(o + 48, &sz, 8);
    *(u32 *) (o + 56) = (u32) s->st_blksize;
    v = (u64) s->st_blocks; memcpy(o + 64, &v, 8);
    *(u32 *) (o + 72) = (u32) s->st_atim.tv_sec; *(u32 *) (o + 76) = (u32) s->st_atim.tv_nsec;
    *(u32 *) (o + 80) = (u32) s->st_mtim.tv_sec; *(u32 *) (o + 84) = (u32) s->st_mtim.tv_nsec;
    *(u32 *) (o + 88) = (u32) s->st_ctim.tv_sec; *(u32 *) (o + 92) = (u32) s->st_ctim.tv_nsec;
    v = s->st_ino; memcpy(o + 96, &v, 8);
}

void th_stat(cpu_t *c, void *d) {
    struct stat s;
    int r = d ? lstat(gstr(c->r[0]), &s) : stat(gstr(c->r[0]), &s);
    if (!r) stat_out(c->r[1], &s);
    ret_u32(c, (u32) r);
}
void th_fstat(cpu_t *c, void *d) {
    (void) d;
    struct stat s;
    int r = fstat((int) c->r[0], &s);
    if (!r) stat_out(c->r[1], &s);
    ret_u32(c, (u32) r);
}
void th_fstatat(cpu_t *c, void *d) {
    (void) d;
    gargs_t g;
    ga_init(&g, c);
    int dfd = (int) ga_u32(&g);
    u32 path = ga_u32(&g), buf = ga_u32(&g);
    int fl = (int) ga_u32(&g);
    struct stat s;
    int r = fstatat(dfd, gstr(path), &s, fl);
    if (!r) stat_out(buf, &s);
    ret_u32(c, (u32) r);
}

void th_statvfs(cpu_t *c, void *d) {
    struct statvfs s;
    int r = d ? fstatvfs((int) c->r[0], &s) : statvfs(gstr(c->r[0]), &s);
    if (!r) {
        u8 *o = G(c->r[1]);
        memset(o, 0, 72);
        *(u32 *) (o + 0) = (u32) s.f_bsize;
        *(u32 *) (o + 4) = (u32) s.f_frsize;
        u64 v;
        v = s.f_blocks; memcpy(o + 8, &v, 8);
        v = s.f_bfree; memcpy(o + 16, &v, 8);
        v = s.f_bavail; memcpy(o + 24, &v, 8);
        v = s.f_files; memcpy(o + 32, &v, 8);
        v = s.f_ffree; memcpy(o + 40, &v, 8);
        v = s.f_favail; memcpy(o + 48, &v, 8);
        *(u32 *) (o + 56) = (u32) s.f_fsid;
        *(u32 *) (o + 60) = (u32) s.f_flag;
        *(u32 *) (o + 64) = (u32) s.f_namemax;
    }
    ret_u32(c, (u32) r);
}

/* ------------------------------------------------------------------ ディレクトリ */

typedef struct { DIR *d; u32 ent; } gdir_t;

void th_opendir(cpu_t *c, void *d) {
    DIR *h = d ? fdopendir((int) c->r[0]) : opendir(gstr(c->r[0]));
    if (!h) { ret_u32(c, 0); return; }
    gdir_t *gd = calloc(1, sizeof *gd);
    gd->d = h;
    gd->ent = g_calloc(1, sizeof(struct dirent));
    ret_u32(c, handle_put(gd, H_DIR));
}

void th_readdir(cpu_t *c, void *d) {
    (void) d;
    gdir_t *gd = handle_get(c->r[0], H_DIR);
    if (!gd || is_low(gd)) { ret_u32(c, 0); return; }
    struct dirent *e = readdir(gd->d);
    if (!e) { ret_u32(c, 0); return; }
    memcpy(G(gd->ent), e, sizeof *e); /* dirent は 32bit も 64bit も同じ並び */
    ret_u32(c, gd->ent);
}

void th_readdir_r(cpu_t *c, void *d) {
    (void) d;
    gdir_t *gd = handle_get(c->r[0], H_DIR);
    struct dirent *e = gd ? readdir(gd->d) : NULL;
    if (e) memcpy(G(c->r[1]), e, sizeof *e);
    *(u32 *) G(c->r[2]) = e ? c->r[1] : 0;
    ret_u32(c, 0);
}

void th_closedir(cpu_t *c, void *d) {
    (void) d;
    gdir_t *gd = handle_get(c->r[0], H_DIR);
    if (!gd || is_low(gd)) { ret_u32(c, (u32) -1); return; }
    int r = closedir(gd->d);
    g_free(gd->ent);
    free(gd);
    handle_del(c->r[0]);
    ret_u32(c, (u32) r);
}

void th_dirfd(cpu_t *c, void *d) {
    (void) d;
    gdir_t *gd = handle_get(c->r[0], H_DIR);
    ret_u32(c, gd ? (u32) dirfd(gd->d) : (u32) -1);
}

void th_rewinddir(cpu_t *c, void *d) {
    (void) d;
    gdir_t *gd = handle_get(c->r[0], H_DIR);
    if (gd) rewinddir(gd->d);
}

/* ------------------------------------------------------------------ 文字列を返すもの */

void th_getenv(cpu_t *c, void *d) { (void) d; ret_u32(c, g_intern(getenv(gstr(c->r[0])))); }
void th_strerror(cpu_t *c, void *d) { (void) d; ret_u32(c, g_intern(strerror((int) c->r[0]))); }
void th_strsignal(cpu_t *c, void *d) { (void) d; ret_u32(c, g_intern(strsignal((int) c->r[0]))); }
void th_setlocale(cpu_t *c, void *d) { (void) d; ret_u32(c, g_intern(setlocale((int) c->r[0], gstr(c->r[1])))); }
void th_gai_strerror(cpu_t *c, void *d) { (void) d; ret_u32(c, g_intern(gai_strerror((int) c->r[0]))); }

void th_realpath(cpu_t *c, void *d) {
    (void) d;
    char buf[4096];
    char *r = realpath(gstr(c->r[0]), buf);
    if (!r) { ret_u32(c, 0); return; }
    if (c->r[1]) { strcpy(G(c->r[1]), buf); ret_u32(c, c->r[1]); }
    else ret_u32(c, g_strdup(buf));
}

void th_getcwd(cpu_t *c, void *d) {
    (void) d;
    char buf[4096];
    if (!getcwd(buf, sizeof buf)) { ret_u32(c, 0); return; }
    if (c->r[0]) {
        if (strlen(buf) + 1 > c->r[1]) { errno = ERANGE; ret_u32(c, 0); return; }
        strcpy(G(c->r[0]), buf);
        ret_u32(c, c->r[0]);
    } else ret_u32(c, g_strdup(buf));
}

/* strtod・strtol など: endptr は 4 バイト */
void th_strtod(cpu_t *c, void *d) {
    char *end = NULL;
    const char *s = gstr(c->r[0]);
    u64 b;
    if (d) { float f = strtof(s, &end); u32 x; memcpy(&x, &f, 4); b = x; }
    else { double v = strtod(s, &end); memcpy(&b, &v, 8); }
    if (c->r[1]) *(u32 *) G(c->r[1]) = GA(end);
    ret_u64(c, b);
}

void th_strtol(cpu_t *c, void *d) {
    char *end = NULL;
    const char *s = gstr(c->r[0]);
    int base = (int) c->r[2];
    u64 r;
    switch ((int) (intptr_t) d) {
        case 0: { long v = strtol(s, &end, base); if (v > 0x7fffffffL) { v = 0x7fffffff; errno = ERANGE; } if (v < -0x80000000L) { v = -0x80000000L; errno = ERANGE; } r = (u32) (s32) v; break; }
        case 1: { unsigned long v = strtoul(s, &end, base); if (v > 0xffffffffUL && v < (unsigned long) -0x80000000L) { v = 0xffffffffu; errno = ERANGE; } r = (u32) v; break; }
        case 2: r = (u64) strtoll(s, &end, base); break;
        default: r = strtoull(s, &end, base); break;
    }
    if (c->r[1]) *(u32 *) G(c->r[1]) = GA(end);
    ret_u64(c, r);
}

/* ------------------------------------------------------------------ ゲストの関数を受け取るもの */

static __thread u32 t_cmp;
static int host_cmp(const void *a, const void *b) {
    u32 args[2] = {GA(a), GA(b)};
    return (s32) gcall(t_cmp, 2, args);
}

void th_qsort(cpu_t *c, void *d) {
    (void) d;
    u32 old = t_cmp;
    t_cmp = c->r[3];
    qsort(G(c->r[0]), c->r[1], c->r[2], host_cmp);
    t_cmp = old;
}

void th_bsearch(cpu_t *c, void *d) {
    (void) d;
    gargs_t g;
    ga_init(&g, c);
    u32 key = ga_u32(&g), base = ga_u32(&g), n = ga_u32(&g), sz = ga_u32(&g), cmp = ga_u32(&g);
    u32 old = t_cmp;
    t_cmp = cmp;
    void *r = bsearch(G(key), G(base), n, sz, host_cmp);
    t_cmp = old;
    ret_u32(c, GA(r));
}

/* 終わりの処理 (__cxa_atexit など): Android のアプリでは部品が外されないので、覚えるだけ */
void th_atexit(cpu_t *c, void *d) { (void) d; ret_u32(c, 0); }

/* signal・sigaction: ゲストの手当ては、まだ登録しない (ホストの手当てを壊さないため) */
void th_signal(cpu_t *c, void *d) {
    (void) d;
    rt_log("signal(%u) の手当ての登録は無視します", c->r[0]);
    ret_u32(c, 0);
}

void th_sigaction(cpu_t *c, void *d) {
    (void) d;
    if (c->r[2]) memset(G(c->r[2]), 0, 16);
    if (c->r[1]) rt_log("sigaction(%u) の手当ての登録は無視します", c->r[0]);
    ret_u32(c, 0);
}

/* sigset_t は 32bit では 4 バイト */
void th_sigemptyset(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[0]) = 0; ret_u32(c, 0); }
void th_sigfillset(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[0]) = 0xffffffffu; ret_u32(c, 0); }
void th_sigaddset(cpu_t *c, void *d) {
    (void) d;
    u32 s = c->r[1];
    if (s < 1 || s > 32) { errno = EINVAL; ret_u32(c, (u32) -1); return; }
    *(u32 *) G(c->r[0]) |= 1u << (s - 1);
    ret_u32(c, 0);
}
void th_sigdelset(cpu_t *c, void *d) {
    (void) d;
    u32 s = c->r[1];
    if (s < 1 || s > 32) { errno = EINVAL; ret_u32(c, (u32) -1); return; }
    *(u32 *) G(c->r[0]) &= ~(1u << (s - 1));
    ret_u32(c, 0);
}
void th_sigismember(cpu_t *c, void *d) {
    (void) d;
    u32 s = c->r[1];
    if (s < 1 || s > 32) { errno = EINVAL; ret_u32(c, (u32) -1); return; }
    ret_u32(c, (*(u32 *) G(c->r[0]) >> (s - 1)) & 1);
}
void th_sigprocmask(cpu_t *c, void *d) {
    (void) d;
    sigset_t in, out;
    sigemptyset(&in);
    if (c->r[1]) {
        u32 m = *(u32 *) G(c->r[1]);
        for (int i = 1; i <= 32; i++) if (m & (1u << (i - 1))) sigaddset(&in, i);
        /* ホストが使うシグナルは止めさせない */
        sigdelset(&in, SIGSEGV);
        sigdelset(&in, SIGBUS);
    }
    int r = pthread_sigmask((int) c->r[0], c->r[1] ? &in : NULL, &out);
    if (c->r[2]) {
        u32 m = 0;
        for (int i = 1; i <= 32; i++) if (sigismember(&out, i)) m |= 1u << (i - 1);
        *(u32 *) G(c->r[2]) = m;
    }
    ret_u32(c, (u32) r);
}

/* setjmp / longjmp: ゲストの r4〜r14 と d8〜d15 を jmp_buf に入れる */
void th_setjmp(cpu_t *c, void *d) {
    (void) d;
    u32 *b = G(c->r[0]);
    for (int i = 4; i <= 14; i++) b[i - 4] = c->r[i];
    memcpy(b + 12, &c->d[8], 64);
    b[28] = c->fpscr;
    ret_u32(c, 0);
}

void th_longjmp(cpu_t *c, void *d) {
    (void) d;
    const u32 *b = G(c->r[0]);
    u32 v = c->r[1] ? c->r[1] : 1;
    for (int i = 4; i <= 14; i++) c->r[i] = b[i - 4];
    memcpy(&c->d[8], b + 12, 64);
    c->fpscr = b[28];
    c->r[0] = v;
    /* 戻り先は setjmp を呼んだところ (lr)。thunk_dispatch が lr へ戻る */
}

/* ------------------------------------------------------------------ 読み書き (iovec は 8 バイト) */

void th_writev(cpu_t *c, void *d) {
    int fd = (int) c->r[0], n = (int) c->r[2];
    const u32 *v = G(c->r[1]);
    if (n < 0 || n > 1024) { errno = EINVAL; ret_u32(c, (u32) -1); return; }
    struct iovec iov[1024];
    for (int i = 0; i < n; i++) { iov[i].iov_base = G(v[2 * i]); iov[i].iov_len = v[2 * i + 1]; }
    ret_u32(c, (u32) (d ? readv(fd, iov, n) : writev(fd, iov, n)));
}

/* ------------------------------------------------------------------ 資源 (rlimit は 4 バイトの 2 つ) */

void th_getrlimit(cpu_t *c, void *d) {
    (void) d;
    struct rlimit r;
    int x = getrlimit((int) c->r[0], &r);
    if (!x) {
        u32 *o = G(c->r[1]);
        o[0] = r.rlim_cur > 0xffffffffull ? 0xffffffffu : (u32) r.rlim_cur;
        o[1] = r.rlim_max > 0xffffffffull ? 0xffffffffu : (u32) r.rlim_max;
    }
    ret_u32(c, (u32) x);
}

void th_setrlimit(cpu_t *c, void *d) {
    (void) d;
    const u32 *i = G(c->r[1]);
    struct rlimit r = {i[0] == 0xffffffffu ? RLIM_INFINITY : i[0], i[1] == 0xffffffffu ? RLIM_INFINITY : i[1]};
    ret_u32(c, (u32) setrlimit((int) c->r[0], &r));
}

/* ------------------------------------------------------------------ 名前解決 (addrinfo の並びを直す) */

void th_getaddrinfo(cpu_t *c, void *d) {
    (void) d;
    struct addrinfo hints, *hp = NULL, *res = NULL;
    if (c->r[2]) {
        const s32 *h = G(c->r[2]);
        memset(&hints, 0, sizeof hints);
        hints.ai_flags = h[0];
        hints.ai_family = h[1];
        hints.ai_socktype = h[2];
        hints.ai_protocol = h[3];
        hp = &hints;
    }
    int r = getaddrinfo(gstr(c->r[0]), gstr(c->r[1]), hp, &res);
    if (r) { ret_u32(c, (u32) r); return; }
    u32 head = 0, *link = &head;
    for (struct addrinfo *a = res; a; a = a->ai_next) {
        u32 g = g_calloc(1, 32 + a->ai_addrlen);
        u32 *o = G(g);
        o[0] = (u32) a->ai_flags; o[1] = (u32) a->ai_family; o[2] = (u32) a->ai_socktype; o[3] = (u32) a->ai_protocol;
        o[4] = a->ai_addrlen;
        o[5] = a->ai_canonname ? g_strdup(a->ai_canonname) : 0;
        o[6] = g + 32;
        memcpy(G(g + 32), a->ai_addr, a->ai_addrlen);
        o[7] = 0;
        *link = g;
        link = &o[7];
    }
    freeaddrinfo(res);
    *(u32 *) G(c->r[3]) = head;
    ret_u32(c, 0);
}

void th_freeaddrinfo(cpu_t *c, void *d) {
    (void) d;
    u32 p = c->r[0];
    while (p) {
        u32 *o = G(p);
        u32 next = o[7];
        if (o[5]) g_free(o[5]);
        g_free(p);
        p = next;
    }
}

void th_inet_ntoa(cpu_t *c, void *d) {
    (void) d;
    struct in_addr a;
    a.s_addr = c->r[0];
    char buf[32];
    inet_ntop(AF_INET, &a, buf, sizeof buf);
    u32 b = tls_buf(2, 32);
    strcpy(G(b), buf);
    ret_u32(c, b);
}

/* ------------------------------------------------------------------ pthread (スレッド・属性・TLS の鍵) */

/* ゲストの pthread_attr_t (24 バイト): flags, stack_base, stack_size, guard_size, policy, priority */
typedef struct { u32 flags, stack_base, stack_size, guard_size; s32 policy, priority; } gattr_t;

void th_attr_init(cpu_t *c, void *d) {
    (void) d;
    gattr_t *a = G(c->r[0]);
    memset(a, 0, sizeof *a);
    a->stack_size = 1u << 20;
    a->guard_size = 4096;
    ret_u32(c, 0);
}
void th_attr_setdetach(cpu_t *c, void *d) {
    (void) d;
    gattr_t *a = G(c->r[0]);
    if (c->r[1]) a->flags |= 1; else a->flags &= ~1u;
    ret_u32(c, 0);
}
void th_attr_getdetach(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[1]) = ((gattr_t *) G(c->r[0]))->flags & 1; ret_u32(c, 0); }
void th_attr_setstacksize(cpu_t *c, void *d) { (void) d; ((gattr_t *) G(c->r[0]))->stack_size = c->r[1]; ret_u32(c, 0); }
void th_attr_getstacksize(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[1]) = ((gattr_t *) G(c->r[0]))->stack_size; ret_u32(c, 0); }
void th_attr_setguard(cpu_t *c, void *d) { (void) d; ((gattr_t *) G(c->r[0]))->guard_size = c->r[1]; ret_u32(c, 0); }
void th_attr_getguard(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[1]) = ((gattr_t *) G(c->r[0]))->guard_size; ret_u32(c, 0); }
void th_attr_setstack(cpu_t *c, void *d) {
    (void) d;
    gattr_t *a = G(c->r[0]);
    a->stack_base = c->r[1];
    a->stack_size = c->r[2];
    ret_u32(c, 0);
}
void th_attr_getstack(cpu_t *c, void *d) {
    (void) d;
    gattr_t *a = G(c->r[0]);
    *(u32 *) G(c->r[1]) = a->stack_base;
    *(u32 *) G(c->r[2]) = a->stack_size;
    ret_u32(c, 0);
}
void th_attr_setpolicy(cpu_t *c, void *d) { (void) d; ((gattr_t *) G(c->r[0]))->policy = (s32) c->r[1]; ret_u32(c, 0); }
void th_attr_getpolicy(cpu_t *c, void *d) { (void) d; *(s32 *) G(c->r[1]) = ((gattr_t *) G(c->r[0]))->policy; ret_u32(c, 0); }
void th_attr_setparam(cpu_t *c, void *d) { (void) d; ((gattr_t *) G(c->r[0]))->priority = *(s32 *) G(c->r[1]); ret_u32(c, 0); }
void th_attr_getparam(cpu_t *c, void *d) { (void) d; *(s32 *) G(c->r[1]) = ((gattr_t *) G(c->r[0]))->priority; ret_u32(c, 0); }
void th_attr_getscope(cpu_t *c, void *d) { (void) d; *(u32 *) G(c->r[1]) = PTHREAD_SCOPE_SYSTEM; ret_u32(c, 0); }

typedef struct { u32 fn, arg; } start_t;

static void *thread_start(void *p) {
    start_t s = *(start_t *) p;
    free(p);
    gthread_t *t = rt_self();
    (void) t;
    u32 r = gcall(s.fn, 1, &s.arg);
    return (void *) (uintptr_t) r;
}

/* pthread_t をゲストの札に: スレッドごとに 1 つ */
static u32 thread_handle(pthread_t h) { return handle_put((void *) (uintptr_t) h, H_PTHREAD); }

void th_pthread_create(cpu_t *c, void *d) {
    (void) d;
    u32 out = c->r[0];
    pthread_attr_t a;
    pthread_attr_init(&a);
    if (c->r[1]) {
        gattr_t *ga = G(c->r[1]);
        if (ga->flags & 1) pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        /* ホストのスタック (C の橋渡し用)。ゲストのスタックは別に取る */
        size_t ss = ga->stack_size > (256u << 10) ? ga->stack_size : (256u << 10);
        pthread_attr_setstacksize(&a, ss);
    }
    start_t *s = malloc(sizeof *s);
    s->fn = c->r[2];
    s->arg = c->r[3];
    pthread_t h;
    int r = pthread_create(&h, &a, thread_start, s);
    pthread_attr_destroy(&a);
    if (r) { free(s); ret_u32(c, (u32) r); return; }
    if (out) *(u32 *) G(out) = thread_handle(h);
    ret_u32(c, 0);
}

void th_pthread_self(cpu_t *c, void *d) {
    (void) d;
    gthread_t *t = (gthread_t *) c;
    static __thread u32 mine;
    if (!mine) mine = thread_handle(pthread_self());
    (void) t;
    ret_u32(c, mine);
}

void th_pthread_join(cpu_t *c, void *d) {
    (void) d;
    void *ret = NULL;
    int r = pthread_join((pthread_t) (uintptr_t) handle_get(c->r[0], H_PTHREAD), &ret);
    if (!r && c->r[1]) *(u32 *) G(c->r[1]) = (u32) (uintptr_t) ret;
    ret_u32(c, (u32) r);
}

void th_pthread_getattr_np(cpu_t *c, void *d) {
    (void) d;
    gattr_t *a = G(c->r[1]);
    memset(a, 0, sizeof *a);
    gthread_t *t = rt_self();
    a->stack_base = t->stack_lo;
    a->stack_size = t->stack_size;
    a->guard_size = 4096;
    ret_u32(c, 0);
}

void th_key_create(cpu_t *c, void *d) {
    (void) d;
    pthread_key_t k;
    /* ゲストの後片付けの関数は呼ばない (スレッドの終わりにホストの C から呼べないため) */
    int r = pthread_key_create(&k, NULL);
    if (!r) *(s32 *) G(c->r[0]) = (s32) k;
    ret_u32(c, (u32) r);
}

/* ------------------------------------------------------------------ dl* (ゲストの部品とホスト) */

#define G_RTLD_DEFAULT 0xffffffffu
#define G_RTLD_NEXT 0xfffffffeu
static __thread char t_dlerr[256];
static __thread u32 t_dlerr_g;

static u32 dl_handle_of(glib_t *l) { return handle_put(l, H_DL); }

void th_dlopen(cpu_t *c, void *d) {
    (void) d;
    const char *name = gstr(c->r[0]);
    if (!name) { ret_u32(c, G_RTLD_DEFAULT); return; }
    glib_t *l = rt_load_by_name(name);
    if (l) { ret_u32(c, dl_handle_of(l)); return; }
    /* システムの部品なら、ホストのものを開く (記号は橋渡しで) */
    const char *b = strrchr(name, '/');
    b = b ? b + 1 : name;
    void *h = dlopen(b, RTLD_NOW);
    if (h) {
        host_lib_open(b);
        ret_u32(c, handle_put(h, H_ANY) | 0); /* ホストの部品の札 */
        return;
    }
    snprintf(t_dlerr, sizeof t_dlerr, "dlopen failed: library \"%s\" not found", name);
    ret_u32(c, 0);
}

void th_dlsym(cpu_t *c, void *d) {
    (void) d;
    u32 h = c->r[0];
    const char *name = gstr(c->r[1]);
    if (!name) { ret_u32(c, 0); return; }
    int f = 0;
    if (h != G_RTLD_DEFAULT && h != G_RTLD_NEXT) {
        void *p = handle_get(h, H_ANY);
        for (glib_t *l = g_libs; l; l = l->next) {
            if (l == p) {
                u32 v = rt_dlsym_guest(l, name, &f);
                if (f) { ret_u32(c, v); return; }
                snprintf(t_dlerr, sizeof t_dlerr, "undefined symbol: %s", name);
                ret_u32(c, 0);
                return;
            }
        }
        /* ホストの部品: その中にあるときだけ */
        if (!dlsym(p, name)) { snprintf(t_dlerr, sizeof t_dlerr, "undefined symbol: %s", name); ret_u32(c, 0); return; }
    } else {
        u32 v = rt_find_guest_sym(name, NULL);
        if (v) { ret_u32(c, v); return; }
        if (!host_sym(name)) {
            snprintf(t_dlerr, sizeof t_dlerr, "undefined symbol: %s", name);
            ret_u32(c, 0);
            return;
        }
    }
    int is_data;
    ret_u32(c, thunk_for_symbol(name, &is_data));
}

void th_dlclose(cpu_t *c, void *d) { (void) d; ret_u32(c, 0); }

void th_dlerror(cpu_t *c, void *d) {
    (void) d;
    if (!t_dlerr[0]) { ret_u32(c, 0); return; }
    if (!t_dlerr_g) t_dlerr_g = g_malloc(256);
    memcpy(G(t_dlerr_g), t_dlerr, 256);
    t_dlerr[0] = 0;
    ret_u32(c, t_dlerr_g);
}

/* Dl_info: fname, fbase, sname, saddr */
void th_dladdr(cpu_t *c, void *d) {
    (void) d;
    glib_t *l = rt_lib_of(c->r[0]);
    if (!l) { ret_u32(c, 0); return; }
    u32 *o = G(c->r[1]);
    o[0] = g_intern(l->name);
    o[1] = l->base;
    o[2] = 0;
    o[3] = 0;
    ret_u32(c, 1);
}

/* C++ の例外: pc を含む部品の .ARM.exidx */
void th_find_exidx(cpu_t *c, void *d) {
    (void) d;
    glib_t *l = rt_lib_of(c->r[0]);
    if (!l || !l->exidx) { if (c->r[1]) *(u32 *) G(c->r[1]) = 0; ret_u32(c, 0); return; }
    if (c->r[1]) *(u32 *) G(c->r[1]) = l->exidx_count;
    ret_u32(c, l->base + l->exidx);
}

/* dl_iterate_phdr(cb, data): ゲストの部品だけを渡す。dl_phdr_info (32bit) = addr, name, phdr, phnum (16bit) */
void th_dl_iterate_phdr(cpu_t *c, void *d) {
    (void) d;
    u32 cb = c->r[0], data = c->r[1];
    u32 info = g_calloc(1, 32);
    u32 r = 0;
    for (glib_t *l = g_libs; l && !r; l = l->next) {
        u32 *o = G(info);
        o[0] = l->base;
        o[1] = g_intern(l->name);
        o[2] = l->base + l->phdr;
        *(u16 *) (o + 3) = (u16) l->phnum;
        u32 args[3] = {info, 16, data};
        r = gcall(cb, 3, args);
    }
    g_free(info);
    ret_u32(c, r);
}

/* ------------------------------------------------------------------ __aeabi の助け */

void th_aeabi_memcpy(cpu_t *c, void *d) { (void) d; memcpy(G(c->r[0]), G(c->r[1]), c->r[2]); }
void th_aeabi_memmove(cpu_t *c, void *d) { (void) d; memmove(G(c->r[0]), G(c->r[1]), c->r[2]); }
void th_aeabi_memset(cpu_t *c, void *d) { (void) d; memset(G(c->r[0]), (int) c->r[2], c->r[1]); } /* (dest, n, c) */
void th_aeabi_memclr(cpu_t *c, void *d) { (void) d; memset(G(c->r[0]), 0, c->r[1]); }
void th_aeabi_idiv(cpu_t *c, void *d) {
    (void) d;
    s32 a = (s32) c->r[0], b = (s32) c->r[1];
    s32 q = b ? (a == INT32_MIN && b == -1 ? a : a / b) : 0;
    s32 m = b ? (a == INT32_MIN && b == -1 ? 0 : a % b) : a;
    c->r[0] = (u32) q;
    c->r[1] = (u32) m;
}
void th_aeabi_uidiv(cpu_t *c, void *d) {
    (void) d;
    u32 a = c->r[0], b = c->r[1];
    c->r[0] = b ? a / b : 0;
    c->r[1] = b ? a % b : a;
}
void th_aeabi_ldivmod(cpu_t *c, void *d) {
    (void) d;
    s64 a = (s64) ((u64) c->r[0] | (u64) c->r[1] << 32), b = (s64) ((u64) c->r[2] | (u64) c->r[3] << 32);
    s64 q = b ? (a == INT64_MIN && b == -1 ? a : a / b) : 0, m = b ? (a == INT64_MIN && b == -1 ? 0 : a % b) : a;
    c->r[0] = (u32) q; c->r[1] = (u32) ((u64) q >> 32);
    c->r[2] = (u32) m; c->r[3] = (u32) ((u64) m >> 32);
}
void th_aeabi_uldivmod(cpu_t *c, void *d) {
    (void) d;
    u64 a = (u64) c->r[0] | (u64) c->r[1] << 32, b = (u64) c->r[2] | (u64) c->r[3] << 32;
    u64 q = b ? a / b : 0, m = b ? a % b : a;
    c->r[0] = (u32) q; c->r[1] = (u32) (q >> 32);
    c->r[2] = (u32) m; c->r[3] = (u32) (m >> 32);
}

/* ------------------------------------------------------------------ 強めた版 (__*_chk) で、自分で作るもの */

void th_fd_set_chk(cpu_t *c, void *d) {
    int fd = (int) c->r[0];
    u32 *set = G(c->r[1]);
    if (fd < 0 || fd >= 1024) rt_fatal("FD_SET: fd %d が範囲の外です", fd);
    switch ((int) (intptr_t) d) {
        case 0: set[fd / 32] |= 1u << (fd % 32); break;
        case 1: set[fd / 32] &= ~(1u << (fd % 32)); break;
        default: ret_u32(c, (set[fd / 32] >> (fd % 32)) & 1); break;
    }
}

/* ------------------------------------------------------------------ syscall (番号の付け替え) */

typedef struct { u16 arm, a64; } scmap_t;
static const scmap_t SCMAP[] = {
    {1, 93}, {3, 63}, {4, 64}, {6, 57}, {20, 172}, {37, 129}, {54, 29}, {125, 226}, {158, 124}, {172, 167},
    {220, 233}, {224, 178}, {240, 98}, {241, 122}, {242, 123}, {248, 94}, {263, 113}, {264, 114}, {268, 131},
    {322, 56}, {345, 168}, {356, 19}, {357, 20}, {358, 24}, {359, 59}, {364, 241}, {384, 278}, {385, 279},
    {389, 283}, {11, 221}, {120, 220}, {174, 134}, {175, 135}, {186, 132}, {199, 174}, {200, 176}, {201, 175},
    {202, 177}, {191, 163}, {256, 96}, {257, 112}, {162, 101}, {255, 74}, {360, 75},
};

static long do_syscall(u32 n, const u32 *a) {
    long hn = -1;
    for (size_t i = 0; i < sizeof SCMAP / sizeof SCMAP[0]; i++) if (SCMAP[i].arm == n) hn = SCMAP[i].a64;
    if (hn < 0) { rt_log("syscall %u はまだつないでいません", n); errno = ENOSYS; return -1; }
    /* timespec を受け取るもの */
    struct timespec ts;
    if (n == 240) { /* futex(uaddr, op, val, timeout, uaddr2, val3) */
        u32 op = a[1] & 127;
        void *to = NULL;
        if ((op == 0 || op == 9) && a[3]) { ts.tv_sec = *(s32 *) G(a[3]); ts.tv_nsec = *(s32 *) G(a[3] + 4); to = &ts; }
        else to = (void *) (uintptr_t) a[3];
        return syscall(hn, G(a[0]), (long) a[1], (long) a[2], to, G(a[4]), (long) a[5]);
    }
    if (n == 263 || n == 264) {
        long r = syscall(hn, (long) a[0], &ts);
        if (!r && a[1]) { *(s32 *) G(a[1]) = (s32) ts.tv_sec; *(s32 *) G(a[1] + 4) = (s32) ts.tv_nsec; }
        return r;
    }
    if (n == 174 || n == 175 || n == 186) { errno = ENOSYS; return -1; } /* rt_sigaction などは使わせない */
    if (n == 11 || n == 120 || n == 162) { errno = ENOSYS; return -1; }   /* execve・clone・nanosleep (古い) */
    return syscall(hn, (long) (s32) a[0], (long) a[1], (long) a[2], (long) a[3], (long) a[4], (long) a[5]);
}

void th_syscall(cpu_t *c, void *d) {
    (void) d;
    gargs_t g;
    ga_init(&g, c);
    u32 n = ga_u32(&g);
    u32 a[6];
    for (int i = 0; i < 6; i++) a[i] = ga_u32(&g);
    ret_u32(c, (u32) do_syscall(n, a));
}

/* ゲストのコードが svc を直接使ったとき */
static void svc_hook(cpu_t *c, u32 imm) {
    (void) imm;
    u32 a[6] = {c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5]};
    errno = 0;
    long r = do_syscall(c->r[7], a);
    c->r[0] = r == -1 && errno ? (u32) -errno : (u32) r;
}

static hooks_t g_rt_hooks;

void syscall_hook_init(void) {
    g_rt_hooks.svc = svc_hook;
    g_hooks = &g_rt_hooks;
}

/* ------------------------------------------------------------------ データの記号 */

static u32 g_environ, g_stack_guard, g_ctype, g_tolower, g_toupper, g_progname;
u32 stdio_var(int i);
extern u32 g_sF;

static u32 copy_host_data(const char *name, u32 size) {
    void *p = dlsym(RTLD_DEFAULT, name);
    if (!p) return 0;
    return g_memdup(p, size);
}

void libc_init(void) {
    stdio_init();
    syscall_hook_init();
    extern char **environ;
    u32 n = 0;
    while (environ[n]) n++;
    g_environ = g_calloc(1, 4);
    u32 arr = g_calloc(n + 1, 4);
    for (u32 i = 0; i < n; i++) ((u32 *) G(arr))[i] = g_strdup(environ[i]);
    *(u32 *) G(g_environ) = arr;
    g_stack_guard = g_malloc(4);
    arc4random_buf(G(g_stack_guard), 4);
    g_ctype = copy_host_data("_ctype_", 257);
    g_tolower = copy_host_data("_tolower_tab_", 257 * 2);
    g_toupper = copy_host_data("_toupper_tab_", 257 * 2);
    g_progname = g_calloc(1, 4);
    *(u32 *) G(g_progname) = g_strdup(getprogname() ? getprogname() : "app");
}

u32 libc_data_symbol(const char *name) {
    if (!strcmp(name, "__sF")) return g_sF;
    if (!strcmp(name, "stdin")) return stdio_var(0);
    if (!strcmp(name, "stdout")) return stdio_var(1);
    if (!strcmp(name, "stderr")) return stdio_var(2);
    if (!strcmp(name, "environ") || !strcmp(name, "__environ")) return g_environ;
    if (!strcmp(name, "__stack_chk_guard")) return g_stack_guard;
    if (!strcmp(name, "_ctype_")) return g_ctype;
    if (!strcmp(name, "_tolower_tab_")) return g_tolower;
    if (!strcmp(name, "_toupper_tab_")) return g_toupper;
    if (!strcmp(name, "__progname")) return g_progname;
    return 0;
}
