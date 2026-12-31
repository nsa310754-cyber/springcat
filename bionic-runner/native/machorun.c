/*
 * machorun: Mac (Apple シリコン = arm64) の Mach-O 実行ファイルを、Android の上で動かす小さなローダー。
 *
 * Mac のコマンドのプログラムと、この端末は CPU (arm64) が同じなので、機械語はそのまま動く。違うのは、
 * プログラムが呼ぶ Mac の部品 (libSystem: printf・malloc・open など) だけ。そこで:
 *   1. Mach-O を読み、セグメントをメモリに置く (ファイルからは直接 mmap しない。Android はアプリの
 *      ファイルを実行できないので、名前の無いメモリに写してから、実行できるようにする)
 *   2. 場所の付け替え (rebase) と、部品の関数のつなぎ (bind) をする。古い形 (LC_DYLD_INFO) と
 *      新しい形 (LC_DYLD_CHAINED_FIXUPS) の両方
 *   3. Mac の関数の名前 (_printf など) を、Android の bionic の同じ働きの関数につなぐ。Mac と Linux で
 *      呼び方 (可変長の引数の渡し方)・数字の意味 (open のフラグ・struct stat の形など) が違うところは、
 *      ここの包み (sh_ で始まる関数) で直す
 *   4. main を呼ぶ
 * 知らない関数は、呼ばれた (読まれた) ときに「未対応の Mac の関数: 名前」と出して止める。
 *
 * 動かせるのは、libSystem の基本的な関数を使うコマンドのプログラムと、Objective-C・Foundation・GCD・
 * AppKit の一部 (自作。窓は Bionic Runner の画面に出す) を使うもの。nib・storyboard・Swift・
 * iPhone のアプリ (UIKit)・Intel Mac 用 (x86_64) は動かせない。
 * Apple のものは何も含まない (Mac の部品の中身は使わず、同じ働きを bionic でしている)。
 *
 * 使い方: libmachorun.so プログラム [引数…]
 * ビルド: build-machorun.sh (Android NDK の clang)
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <ucontext.h>
#include <sys/mman.h>
#include <malloc.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <getopt.h>
#include <inttypes.h>
#include <setjmp.h>
#include <wchar.h>
#include <libgen.h>
#include <dlfcn.h>
#include <sys/syscall.h>

#include "machorun.h"

/* ------------------------------------------------------------------ 知らせ */

static const char *prog_name = "machorun";
const char *machorun_progname(void) { return prog_name; }

static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "machorun: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(126);
}

/* ------------------------------------------------------------------ Mac と Linux の、可変長の引数の違い
 * Mac (Apple の arm64) は、... の引数を全部スタックに 8 バイトずつ並べる。Linux は、レジスタの残りから使う。
 * va_list の「レジスタの残り」を 0 にすると、Linux の va_arg もスタックから読むので、同じ並びを読める。
 * Mac の va_list は、スタックの並びを指すポインタ 1 つ。 */

#if defined(__aarch64__)
#define VA_MAC(ap) do { (ap).__gr_offs = 0; (ap).__vr_offs = 0; } while (0)

static void va_from_mac(va_list *out, void *p) {
    memset(out, 0, sizeof(*out));
    out->__stack = p;
}
#else
/* Intel Mac (x86_64) の ... の渡し方は Linux と同じ。Mac の va_list は、Linux と同じ形の物を指すポインタ */
#define VA_MAC(ap) do { } while (0)

static void va_from_mac(va_list *out, void *p) {
    memcpy(out, p, sizeof(*out));
}
#endif

/* ------------------------------------------------------------------ 書式の違い (long double)
 * Mac の arm64 の long double は double と同じ 8 バイト。Android の arm64 は 16 バイトなので、%Lf などを
 * そのまま渡すと違う数になる (scanf では書きすぎる)。printf の形は L を外し、scanf の形は l (double) にする */
static const char *mac_fmt(const char *fmt, int scan, char **to_free) {
    *to_free = NULL;
#if !defined(__aarch64__)
    /* Intel Mac の long double (x87 の 80bit) は、下の mac_ld_vformat で別に扱う */
    (void) scan;
    return fmt;
#endif
    if (!fmt || !strchr(fmt, 'L')) return fmt;
    size_t n = strlen(fmt);
    char *o = malloc(n + 1);
    if (!o) return fmt;
    size_t j = 0;
    for (size_t i = 0; i < n; ) {
        if (fmt[i] != '%') { o[j++] = fmt[i++]; continue; }
        o[j++] = fmt[i++];
        if (i < n && fmt[i] == '%') { o[j++] = fmt[i++]; continue; }
        while (i < n && strchr("-+ #0'123456789.*$", fmt[i])) o[j++] = fmt[i++];
        if (i + 1 < n && fmt[i] == 'L' && strchr("aAeEfFgG", fmt[i + 1])) {
            if (scan) o[j++] = 'l';
            i++;
        }
    }
    o[j] = 0;
    *to_free = o;
    return o;
}
#if !defined(__aarch64__)
/* ---- Intel Mac の long double (x87 の 80bit)
 * Intel Mac の long double は x87 の 80bit で、... ではメモリ (スタック) に 16 バイトで置かれる。
 * Android の x86_64 の long double は 128bit で、xmm のレジスタから読むので、そのままでは違う数になる。
 * 書式に %Lf などがあるときだけ、ここで 1 つずつ読んで (x87 の数は double に直して) 書く */
static double x87_to_double(const void *p) {
    double d;
    __asm__ volatile("fldt (%1)\n fstpl %0" : "=m"(d) : "r"(p) : "st");
    return d;
}
static double va_x87(va_list ap) {
    uintptr_t q = ((uintptr_t) ap->overflow_arg_area + 15) & ~(uintptr_t) 15;
    ap->overflow_arg_area = (void *) (q + 16);
    return x87_to_double((const void *) q);
}
static int has_ld(const char *f) {
    for (const char *p = f; p && (p = strchr(p, '%')); ) {
        p++;
        while (*p && strchr("-+ #0'123456789.*", *p)) p++;
        if (*p == 'L' && p[1] && strchr("aAeEfFgG", p[1])) return 1;
        if (*p == '%') p++;
    }
    return 0;
}
static int ld_vasprintf(char **out, const char *fmt, va_list ap) {
    if (strchr(fmt, '$')) return vasprintf(out, fmt, ap); /* 番号付きは、ふつうの形で */
    size_t cap = 256, len = 0;
    char *o = malloc(cap);
    if (!o) return -1;
#define LD_PUT(sx, lx) do { size_t L_ = (lx); if (len + L_ + 1 > cap) { cap = (len + L_) * 2 + 16; char *n_ = realloc(o, cap); if (!n_) { free(o); return -1; } o = n_; } memcpy(o + len, sx, L_); len += L_; } while (0)
    for (const char *p = fmt; *p;) {
        if (*p != '%') { LD_PUT(p, 1); p++; continue; }
        if (p[1] == '%') { LD_PUT("%", 1); p += 2; continue; }
        char spec[64];
        size_t sl = 0;
        spec[sl++] = *p++;
        while (*p && strchr("-+ #0'", *p)) { if (sl < 40) spec[sl++] = *p; p++; }
        if (*p == '*') { sl += (size_t) snprintf(spec + sl, 16, "%d", va_arg(ap, int)); p++; }
        while (*p >= '0' && *p <= '9') { if (sl < 48) spec[sl++] = *p; p++; }
        if (*p == '.') {
            spec[sl++] = *p++;
            if (*p == '*') { sl += (size_t) snprintf(spec + sl, 16, "%d", va_arg(ap, int)); p++; }
            while (*p >= '0' && *p <= '9') { if (sl < 56) spec[sl++] = *p; p++; }
        }
        char lm[4] = {0};
        size_t ll = 0;
        while (*p && strchr("hlqLzjt", *p) && ll < 3) lm[ll++] = *p++;
        char cv = *p ? *p++ : 0;
        char *piece = NULL;
        int n = 0;
        spec[sl] = 0;
        char full[80];
        if (cv && strchr("aAeEfFgG", cv)) {
            double v = strchr(lm, 'L') ? va_x87(ap) : va_arg(ap, double);
            snprintf(full, sizeof(full), "%s%c", spec, cv);
            n = asprintf(&piece, full, v);
        } else if (cv && strchr("diouxXc", cv)) {
            int wide = strchr(lm, 'l') || strchr(lm, 'q') || strchr(lm, 'j') || strchr(lm, 'z') || strchr(lm, 't');
            snprintf(full, sizeof(full), "%s%s%c", spec, strchr(lm, 'q') ? "ll" : lm, cv);
            if (wide) n = asprintf(&piece, full, va_arg(ap, long long));
            else n = asprintf(&piece, full, va_arg(ap, int));
        } else if (cv == 's' || cv == 'p' || cv == 'S') {
            snprintf(full, sizeof(full), "%s%s%c", spec, lm, cv);
            n = asprintf(&piece, full, va_arg(ap, void *));
        } else if (cv == 'C') {
            snprintf(full, sizeof(full), "%sC", spec);
            n = asprintf(&piece, full, va_arg(ap, int));
        } else if (cv == 'n') {
            int *np = va_arg(ap, int *);
            if (np) *np = (int) len;
            continue;
        } else {
            LD_PUT(spec, sl);
            if (cv) LD_PUT(&cv, 1);
            continue;
        }
        if (n > 0 && piece) LD_PUT(piece, (size_t) n);
        free(piece);
    }
#undef LD_PUT
    o[len] = 0;
    *out = o;
    return (int) len;
}
static int ld_vprintf(const char *f, va_list ap) {
    if (!has_ld(f)) return vprintf(f, ap);
    char *s; int n = ld_vasprintf(&s, f, ap);
    if (n >= 0) { fwrite(s, 1, (size_t) n, stdout); free(s); }
    return n;
}
static int ld_vfprintf(FILE *fp, const char *f, va_list ap) {
    if (!has_ld(f)) return vfprintf(fp, f, ap);
    char *s; int n = ld_vasprintf(&s, f, ap);
    if (n >= 0) { fwrite(s, 1, (size_t) n, fp); free(s); }
    return n;
}
static int ld_vsnprintf(char *d, size_t sz, const char *f, va_list ap) {
    if (!has_ld(f)) return vsnprintf(d, sz, f, ap);
    char *s; int n = ld_vasprintf(&s, f, ap);
    if (n < 0) return n;
    if (sz) { size_t c = (size_t) n < sz - 1 ? (size_t) n : sz - 1; memcpy(d, s, c); d[c] = 0; }
    free(s);
    return n;
}
static int ld_vsprintf(char *d, const char *f, va_list ap) {
    if (!has_ld(f)) return vsprintf(d, f, ap);
    char *s; int n = ld_vasprintf(&s, f, ap);
    if (n >= 0) { memcpy(d, s, (size_t) n + 1); free(s); }
    return n;
}
static int ld_vasprintf2(char **d, const char *f, va_list ap) { return has_ld(f) ? ld_vasprintf(d, f, ap) : vasprintf(d, f, ap); }
static int ld_vdprintf(int fd, const char *f, va_list ap) {
    if (!has_ld(f)) return vdprintf(fd, f, ap);
    char *s; int n = ld_vasprintf(&s, f, ap);
    if (n >= 0) { ssize_t w = write(fd, s, (size_t) n); (void) w; free(s); }
    return n;
}
#define vprintf ld_vprintf
#define vfprintf ld_vfprintf
#define vsnprintf ld_vsnprintf
#define vsprintf ld_vsprintf
#define vasprintf ld_vasprintf2
#define vdprintf ld_vdprintf
#endif
#define MACFMT(scan) char *fmt_free_; fmt = mac_fmt(fmt, scan, &fmt_free_)
#define MACFMT_END free(fmt_free_)

/* ------------------------------------------------------------------ stdio の包み */

#define VSHIM_FMT(name, call, SCAN)                                 \
    static int sh_##name(const char *fmt, ...) {                 \
        va_list ap; MACFMT(SCAN); va_start(ap, fmt); VA_MAC(ap); \
        int r = call; va_end(ap); MACFMT_END; return r;          \
    }

VSHIM_FMT(printf, vprintf(fmt, ap), 0)
VSHIM_FMT(scanf, vscanf(fmt, ap), 1)

static int sh_fprintf(FILE *f, const char *fmt, ...) {
    MACFMT(0);
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vfprintf(f, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_sprintf(char *s, const char *fmt, ...) {
    MACFMT(0);
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vsprintf(s, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_snprintf(char *s, size_t n, const char *fmt, ...) {
    MACFMT(0);
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vsnprintf(s, n, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_asprintf(char **s, const char *fmt, ...) {
    MACFMT(0);
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vasprintf(s, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_dprintf(int fd, const char *fmt, ...) {
    MACFMT(0);
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vdprintf(fd, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_sscanf(const char *s, const char *fmt, ...) {
    MACFMT(1);
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vsscanf(s, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_fscanf(FILE *f, const char *fmt, ...) {
    MACFMT(1);
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vfscanf(f, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_snprintf_l(char *s, size_t n, void *l, const char *fmt, ...) {
    MACFMT(0);
    (void)l; va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vsnprintf(s, n, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_asprintf_l(char **s, void *l, const char *fmt, ...) {
    MACFMT(0);
    (void)l; va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vasprintf(s, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_sscanf_l(const char *s, void *l, const char *fmt, ...) {
    MACFMT(1);
    (void)l; va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vsscanf(s, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_swprintf(wchar_t *s, size_t n, const wchar_t *fmt, ...) {
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vswprintf(s, n, fmt, ap); va_end(ap); return r;
}

/* va_list を受け取るもの (Mac の va_list はポインタ) */
static int sh_vprintf(const char *fmt, void *m) { MACFMT(0); va_list ap; va_from_mac(&ap, m); int r_ = vprintf(fmt, ap); MACFMT_END; return r_; }
static int sh_vfprintf(FILE *f, const char *fmt, void *m) { MACFMT(0); va_list ap; va_from_mac(&ap, m); int r_ = vfprintf(f, fmt, ap); MACFMT_END; return r_; }
static int sh_vsprintf(char *s, const char *fmt, void *m) { MACFMT(0); va_list ap; va_from_mac(&ap, m); int r_ = vsprintf(s, fmt, ap); MACFMT_END; return r_; }
static int sh_vsnprintf(char *s, size_t n, const char *fmt, void *m) { MACFMT(0); va_list ap; va_from_mac(&ap, m); int r_ = vsnprintf(s, n, fmt, ap); MACFMT_END; return r_; }
static int sh_vasprintf(char **s, const char *fmt, void *m) { MACFMT(0); va_list ap; va_from_mac(&ap, m); int r_ = vasprintf(s, fmt, ap); MACFMT_END; return r_; }
static int sh_vsscanf(const char *s, const char *fmt, void *m) { MACFMT(1); va_list ap; va_from_mac(&ap, m); int r_ = vsscanf(s, fmt, ap); MACFMT_END; return r_; }
static int sh_vfscanf(FILE *f, const char *fmt, void *m) { MACFMT(1); va_list ap; va_from_mac(&ap, m); int r_ = vfscanf(f, fmt, ap); MACFMT_END; return r_; }

/* _FORTIFY_SOURCE の形 (Mac の Xcode は最初から使う) */
static int sh_sprintf_chk(char *s, int flag, size_t slen, const char *fmt, ...) {
    MACFMT(0);
    (void) flag;
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = slen == (size_t) -1 ? vsprintf(s, fmt, ap) : vsnprintf(s, slen, fmt, ap);
    va_end(ap); MACFMT_END; return r;
}
static int sh_snprintf_chk(char *s, size_t n, int flag, size_t slen, const char *fmt, ...) {
    MACFMT(0);
    (void) flag; (void) slen;
    va_list ap; va_start(ap, fmt); VA_MAC(ap);
    int r = vsnprintf(s, n, fmt, ap); va_end(ap); MACFMT_END; return r;
}
static int sh_vsprintf_chk(char *s, int flag, size_t slen, const char *fmt, void *m) {
    MACFMT(0);
    (void) flag; va_list ap; va_from_mac(&ap, m);
    int r_ = slen == (size_t) -1 ? vsprintf(s, fmt, ap) : vsnprintf(s, slen, fmt, ap); MACFMT_END; return r_;
}
static int sh_vsnprintf_chk(char *s, size_t n, int flag, size_t slen, const char *fmt, void *m) {
    MACFMT(0);
    (void) flag; (void) slen; va_list ap; va_from_mac(&ap, m); return vsnprintf(s, n, fmt, ap);
}
static void chk_fail(void) {
    fprintf(stderr, "machorun: Mac のプログラムが、用意した場所より多く書こうとしました (止めました)\n");
    abort();
}
static void *sh_memcpy_chk(void *d, const void *s, size_t n, size_t dl) { if (n > dl) chk_fail(); return memcpy(d, s, n); }
static void *sh_memmove_chk(void *d, const void *s, size_t n, size_t dl) { if (n > dl) chk_fail(); return memmove(d, s, n); }
static void *sh_memset_chk(void *d, int c, size_t n, size_t dl) { if (n > dl) chk_fail(); return memset(d, c, n); }
static char *sh_strcpy_chk(char *d, const char *s, size_t dl) { if (strlen(s) >= dl) chk_fail(); return strcpy(d, s); }
static char *sh_stpcpy_chk(char *d, const char *s, size_t dl) { if (strlen(s) >= dl) chk_fail(); return stpcpy(d, s); }
static char *sh_strncpy_chk(char *d, const char *s, size_t n, size_t dl) { if (n > dl) chk_fail(); return strncpy(d, s, n); }
static char *sh_strcat_chk(char *d, const char *s, size_t dl) { if (strlen(d) + strlen(s) >= dl) chk_fail(); return strcat(d, s); }
static char *sh_strncat_chk(char *d, const char *s, size_t n, size_t dl) {
    size_t a = strlen(d), b = strnlen(s, n);
    if (a + b >= dl) chk_fail();
    return strncat(d, s, n);
}
static size_t sh_strlcpy_chk(char *d, const char *s, size_t n, size_t dl) { if (n > dl) chk_fail(); return strlcpy(d, s, n); }
static size_t sh_strlcat_chk(char *d, const char *s, size_t n, size_t dl) { if (n > dl) chk_fail(); return strlcat(d, s, n); }

static long mac_stack_guard = 0x5a17c0de5a17c0deL;
static void sh_stack_chk_fail(void) {
    fprintf(stderr, "machorun: Mac のプログラムのスタックが壊れました (止めました)\n");
    abort();
}

/* ------------------------------------------------------------------ 数字の意味が違うもの */

/* open のフラグ (Mac → Linux) */
static int oflags(int m) {
    int f = m & 3;
    if (m & 0x4) f |= O_NONBLOCK;
    if (m & 0x8) f |= O_APPEND;
    if (m & 0x100) f |= O_NOFOLLOW;
    if (m & 0x200) f |= O_CREAT;
    if (m & 0x400) f |= O_TRUNC;
    if (m & 0x800) f |= O_EXCL;
    if (m & 0x20000) f |= O_NOCTTY;
    if (m & 0x100000) f |= O_DIRECTORY;
    if (m & 0x1000000) f |= O_CLOEXEC;
    return f;
}
int machorun_oflags(int m) { return oflags(m); }
static int oflags_back(int f) {
    int m = f & 3;
    if (f & O_NONBLOCK) m |= 0x4;
    if (f & O_APPEND) m |= 0x8;
    return m;
}
static int sh_open(const char *p, int fl, ...) {
    int mode = 0;
    if (fl & 0x200) { va_list ap; va_start(ap, fl); VA_MAC(ap); mode = va_arg(ap, int); va_end(ap); }
    return open(p, oflags(fl), mode);
}
static int sh_openat(int dfd, const char *p, int fl, ...) {
    int mode = 0;
    if (fl & 0x200) { va_list ap; va_start(ap, fl); VA_MAC(ap); mode = va_arg(ap, int); va_end(ap); }
    return openat(dfd == -2 ? AT_FDCWD : dfd, p, oflags(fl), mode);
}
static int sh_fcntl(int fd, int cmd, ...) {
    va_list ap; va_start(ap, cmd); VA_MAC(ap);
    long a = va_arg(ap, long); va_end(ap);
    switch (cmd) {
        case 3: return oflags_back(fcntl(fd, F_GETFL));       /* F_GETFL */
        case 4: return fcntl(fd, F_SETFL, oflags((int) a));   /* F_SETFL */
        case 0: return fcntl(fd, F_DUPFD, (int) a);
        case 67: return fcntl(fd, F_DUPFD_CLOEXEC, (int) a);
        case 1: case 2: return fcntl(fd, cmd, (int) a);       /* F_GETFD・F_SETFD (同じ) */
        default: errno = EINVAL; return -1;
    }
}
static int sh_ioctl(int fd, unsigned long req, ...) {
    va_list ap; va_start(ap, req); VA_MAC(ap);
    void *a = va_arg(ap, void *); va_end(ap);
    if (req == 0x40087468UL) return ioctl(fd, TIOCGWINSZ, a);  /* Mac の TIOCGWINSZ */
    errno = ENOTTY; return -1;
}

/* struct stat (Mac の形: 144 バイト) */
struct mac_stat {
    int32_t dev; uint16_t mode, nlink; uint64_t ino; uint32_t uid, gid; int32_t rdev, pad;
    struct timespec atim, mtim, ctim, btim;
    int64_t size, blocks; int32_t blksize; uint32_t flags, gen; int32_t lspare; int64_t qspare[2];
};
static int to_mac_stat(int r, const struct stat *s, struct mac_stat *m) {
    if (r != 0) return r;
    memset(m, 0, sizeof(*m));
    m->dev = (int32_t) s->st_dev; m->mode = (uint16_t) s->st_mode; m->nlink = (uint16_t) s->st_nlink;
    m->ino = s->st_ino; m->uid = s->st_uid; m->gid = s->st_gid; m->rdev = (int32_t) s->st_rdev;
    m->atim = s->st_atim; m->mtim = s->st_mtim; m->ctim = s->st_ctim; m->btim = s->st_mtim;
    m->size = s->st_size; m->blocks = s->st_blocks; m->blksize = (int32_t) s->st_blksize;
    return 0;
}
static int sh_stat(const char *p, struct mac_stat *m) { struct stat s; return to_mac_stat(stat(p, &s), &s, m); }
static int sh_lstat(const char *p, struct mac_stat *m) { struct stat s; return to_mac_stat(lstat(p, &s), &s, m); }
static int sh_fstat(int fd, struct mac_stat *m) { struct stat s; return to_mac_stat(fstat(fd, &s), &s, m); }
static int sh_fstatat(int dfd, const char *p, struct mac_stat *m, int fl) {
    struct stat s;
    return to_mac_stat(fstatat(dfd == -2 ? AT_FDCWD : dfd, p, &s, (fl & 0x20) ? AT_SYMLINK_NOFOLLOW : 0), &s, m);
}
static int sh_mkdirat(int dfd, const char *p, mode_t m) { return mkdirat(dfd == -2 ? AT_FDCWD : dfd, p, m); }

/* struct dirent (Mac の形) */
struct mac_dirent { uint64_t ino, seekoff; uint16_t reclen, namlen; uint8_t type; char name[1024]; };
static struct mac_dirent mac_de;
static struct mac_dirent *sh_readdir(DIR *d) {
    struct dirent *e = readdir(d);
    if (!e) return NULL;
    memset(&mac_de, 0, sizeof(mac_de));
    mac_de.ino = e->d_ino; mac_de.type = e->d_type;
    size_t n = strlen(e->d_name);
    if (n > 1023) n = 1023;
    memcpy(mac_de.name, e->d_name, n);
    mac_de.namlen = (uint16_t) n;
    mac_de.reclen = (uint16_t) sizeof(mac_de);
    return &mac_de;
}

/* シグナル (番号・sigaction など) は machorun_posix.c */

/* 時計の番号 (Mac → Linux) */
static int sh_clock_gettime(int id, struct timespec *t) {
    clockid_t c;
    switch (id) {
        case 0: c = CLOCK_REALTIME; break;
        case 4: case 5: c = CLOCK_MONOTONIC_RAW; break;
        case 6: case 7: case 8: case 9: c = CLOCK_MONOTONIC; break;
        case 12: c = CLOCK_PROCESS_CPUTIME_ID; break;
        case 16: c = CLOCK_THREAD_CPUTIME_ID; break;
        default: errno = EINVAL; return -1;
    }
    return clock_gettime(c, t);
}
static uint64_t sh_clock_gettime_nsec_np(int id) {
    struct timespec t;
    if (sh_clock_gettime(id, &t) != 0) return 0;
    return (uint64_t) t.tv_sec * 1000000000ULL + (uint64_t) t.tv_nsec;
}
static uint64_t sh_mach_absolute_time(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t) t.tv_sec * 1000000000ULL + (uint64_t) t.tv_nsec;
}
static int sh_mach_timebase_info(uint32_t *i) { i[0] = 1; i[1] = 1; return 0; }
/* スレッドの番号 (Mac の mach のスレッドの番号の代わりに、Linux のスレッドの番号を使う)。
 * zig c++ などが中に入れる libc++ が、スレッドの id を取るのに使う */
static unsigned sh_pthread_mach_thread_np(pthread_t t) { return (unsigned)pthread_gettid_np(t); }
static int sh_pthread_threadid_np(pthread_t t, uint64_t *id) {
    if (!id) return EINVAL;
    *id = (uint64_t)pthread_gettid_np(t ? t : pthread_self());
    return 0;
}

/* mmap のフラグ (MAP_ANON が違う) */
static void *sh_mmap(void *a, size_t n, int prot, int fl, int fd, off_t off) {
    int f = fl & 0x13;  /* SHARED・PRIVATE・FIXED は同じ */
    if (fl & 0x1000) f |= MAP_ANONYMOUS;
    return mmap(a, n, prot, f, (fl & 0x1000) ? -1 : fd, off);
}

/* ------------------------------------------------------------------ ctype (Mac の <ctype.h> は表を直接読む) */

struct mac_runelocale {
    char magic[8], encoding[32];
    void *sgetrune, *sputrune;
    int32_t invalid;
    uint32_t runetype[256];
    int32_t maplower[256], mapupper[256];
    char rest[256];
};
static struct mac_runelocale mac_rune;
static void init_rune(void) {
    memcpy(mac_rune.magic, "RuneMagA", 8);
    strcpy(mac_rune.encoding, "NONE");
    for (int c = 0; c < 256; c++) {
        uint32_t f = 0;
        if (c < 128) {
            if (isalpha(c)) f |= 0x100;
            if (iscntrl(c)) f |= 0x200;
            if (isdigit(c)) f |= 0x400 | 0x80000 | (uint32_t) (c - '0');
            if (isgraph(c)) f |= 0x800;
            if (islower(c)) f |= 0x1000;
            if (ispunct(c)) f |= 0x2000;
            if (isspace(c)) f |= 0x4000;
            if (isupper(c)) f |= 0x8000;
            if (isxdigit(c)) f |= 0x10000;
            if (c == ' ' || c == '\t') f |= 0x20000;
            if (isprint(c)) f |= 0x40000 | 0x20000000;  /* _CTYPE_R と、幅 1 (_CTYPE_SW1) */
        }
        mac_rune.runetype[c] = f;
        mac_rune.maplower[c] = c < 128 ? tolower(c) : c;
        mac_rune.mapupper[c] = c < 128 ? toupper(c) : c;
    }
}
static unsigned long sh_maskrune(int c, unsigned long m) { return (c >= 0 && c < 256) ? (mac_rune.runetype[c] & m) : 0; }
static int sh_tolower_rune(int c) { return (c >= 0 && c < 256) ? mac_rune.maplower[c] : c; }
static int sh_toupper_rune(int c) { return (c >= 0 && c < 256) ? mac_rune.mapupper[c] : c; }
static int sh_istype(int c, unsigned long m) { return sh_maskrune(c, m) != 0; }

/* ------------------------------------------------------------------ 地域の設定付きの関数 (…_l)
 * Mac の libc++ (zig c++ などが中に入れるもの) が使う。地域の設定は 1 つ (UTF-8) だけなので、設定は無視して
 * ふつうの関数を呼ぶ。newlocale は、空でない印を返すだけ */
static int mac_locale_mark;
static void *sh_newlocale(int mask, const char *name, void *base) { (void)mask; (void)name; (void)base; return &mac_locale_mark; }
static void sh_freelocale(void *l) { (void)l; }
static void *sh_uselocale(void *l) { (void)l; return &mac_locale_mark; }
static unsigned long sh_maskrune_l(int c, unsigned long m, void *l) { (void)l; return sh_maskrune(c, m); }
static int sh_tolower_l(int c, void *l) { (void)l; return sh_tolower_rune(c); }
static int sh_toupper_l(int c, void *l) { (void)l; return sh_toupper_rune(c); }
static int sh_mb_cur_max(void) { return (int)MB_CUR_MAX; }
static int sh_mb_cur_max_l(void *l) { (void)l; return (int)MB_CUR_MAX; }
static int sh_mbtowc_l(wchar_t *w, const char *s, size_t n, void *l) { (void)l; return mbtowc(w, s, n); }
static size_t sh_mbrtowc_l(wchar_t *w, const char *s, size_t n, mbstate_t *ps, void *l) { (void)l; return mbrtowc(w, s, n, ps); }
static size_t sh_mbrlen_l(const char *s, size_t n, mbstate_t *ps, void *l) { (void)l; return mbrlen(s, n, ps); }
static size_t sh_mbsrtowcs_l(wchar_t *d, const char **s, size_t n, mbstate_t *ps, void *l) { (void)l; return mbsrtowcs(d, s, n, ps); }
static size_t sh_mbsnrtowcs_l(wchar_t *d, const char **s, size_t m, size_t n, mbstate_t *ps, void *l) { (void)l; return mbsnrtowcs(d, s, m, n, ps); }
static size_t sh_wcrtomb_l(char *s, wchar_t w, mbstate_t *ps, void *l) { (void)l; return wcrtomb(s, w, ps); }
static size_t sh_wcsnrtombs_l(char *d, const wchar_t **s, size_t m, size_t n, mbstate_t *ps, void *l) { (void)l; return wcsnrtombs(d, s, m, n, ps); }
static wint_t sh_btowc_l(int c, void *l) { (void)l; return btowc(c); }
static int sh_wctob_l(wint_t c, void *l) { (void)l; return wctob(c); }
/* Mac の arm64 の long double は double と同じ (Android の arm64 は 128bit) なので、strtod で読む */
#if defined(__aarch64__)
static double sh_strtold(const char *s, char **e) { return strtod(s, e); }
static double sh_wcstold(const wchar_t *s, wchar_t **e) { return wcstod(s, e); }
#else
/* Intel Mac: long double は x87 のレジスタ (st0) で返す。strtod の答え (xmm0) を st0 に積み直す */
__asm__(".text\n .p2align 4\n .type mr_strtold, @function\nmr_strtold:\n"
        " subq $8, %rsp\n call strtod\n movsd %xmm0, (%rsp)\n fldl (%rsp)\n addq $8, %rsp\n ret\n"
        ".type mr_wcstold, @function\nmr_wcstold:\n"
        " subq $8, %rsp\n call wcstod\n movsd %xmm0, (%rsp)\n fldl (%rsp)\n addq $8, %rsp\n ret\n"
        /* nexttoward(double, long double): 2 つめはスタックの x87 の数。double に直して nextafter へ */
        ".type mr_nexttoward, @function\nmr_nexttoward:\n"
        " fldt 8(%rsp)\n fstpl -8(%rsp)\n movsd -8(%rsp), %xmm1\n jmp nextafter\n");
extern char mr_strtold[], mr_wcstold[], mr_nexttoward[];
#define sh_strtold mr_strtold
#define sh_wcstold mr_wcstold
#endif
static double sh_strtod_l(const char *s, char **e, void *l) { (void)l; return strtod(s, e); }
static float sh_strtof_l(const char *s, char **e, void *l) { (void)l; return strtof(s, e); }
static int sh_strcoll_l(const char *a, const char *b, void *l) { (void)l; return strcoll(a, b); }
static size_t sh_strxfrm_l(char *d, const char *s, size_t n, void *l) { (void)l; return strxfrm(d, s, n); }
static int sh_wcscoll_l(const wchar_t *a, const wchar_t *b, void *l) { (void)l; return wcscoll(a, b); }
static size_t sh_wcsxfrm_l(wchar_t *d, const wchar_t *s, size_t n, void *l) { (void)l; return wcsxfrm(d, s, n); }
static size_t sh_strftime_l(char *s, size_t n, const char *f, const struct tm *t, void *l) { (void)l; return strftime(s, n, f, t); }
static struct lconv *sh_localeconv_l(void *l) { (void)l; return localeconv(); }
/* aligned_alloc は Android 9 からなので、memalign で代える */
static void *sh_aligned_alloc(size_t a, size_t n) { return memalign(a, n); }
/* メッセージの一覧 (catopen) は無い: いつも「開けない」にして、渡された文をそのまま返す */
static void *sh_catopen(const char *n, int f) { (void)n; (void)f; errno = ENOENT; return (void *)-1; }
static char *sh_catgets(void *c, int set, int num, const char *d) { (void)c; (void)set; (void)num; return (char *)d; }
static int sh_catclose(void *c) { (void)c; return 0; }
/* dlopen・dlsym: Mac のプログラムが自分の部品 (libSystem など) の関数を名前で探すとき。ローダーの表から探す
 * (Mac の名前は先頭に _ が付く)。ほかのファイル (.dylib) は読み込めない */
static void *lookup(const char *name, int *found);
static int mac_dl_mark;
static const char *mac_dl_error;
static void *sh_dlopen(const char *path, int mode) {
    (void)mode;
    if (path == NULL || strncmp(path, "/usr/lib/libSystem", 18) == 0 || strncmp(path, "/usr/lib/libc++", 15) == 0) return &mac_dl_mark;
    mac_dl_error = "machorun: Mac のライブラリ (.dylib) は読み込めません";
    return NULL;
}
static void *sh_dlsym(void *h, const char *name) {
    (void)h;
    char buf[512];
    int found = 0;
    if (!name || strlen(name) + 2 > sizeof(buf)) return NULL;
    buf[0] = '_';
    strcpy(buf + 1, name);
    void *p = lookup(buf, &found);
    if (!found) { mac_dl_error = "machorun: その関数はありません"; return NULL; }
    return p;
}
static int sh_dlclose(void *h) { (void)h; return 0; }
static char *sh_dlerror(void) { const char *e = mac_dl_error; mac_dl_error = NULL; return (char *)e; }

/* ------------------------------------------------------------------ そのほか */

static char *mac_exec_path = "";
static int mac_argc;
static char **mac_argv, **mac_envp;

static int *sh_error(void) { return &errno; }
static int sh_NSGetExecutablePath(char *b, uint32_t *n) {
    size_t l = strlen(mac_exec_path) + 1;
    if (l > *n) { *n = (uint32_t) l; return -1; }
    memcpy(b, mac_exec_path, l);
    return 0;
}
static int *sh_NSGetArgc(void) { return &mac_argc; }
static char ***sh_NSGetArgv(void) { return &mac_argv; }
static char ***sh_NSGetEnviron(void) { return &environ; }
static const char *sh_getprogname(void) { return prog_name; }
static void sh_setprogname(const char *p) { prog_name = p; }
static int sh_sysctlbyname(const char *n, void *o, size_t *ol, void *nv, size_t nl) {
    (void) n; (void) o; (void) ol; (void) nv; (void) nl; errno = ENOENT; return -1;
}
static int sh_sysctl(int *n, unsigned c, void *o, size_t *ol, void *nv, size_t nl) {
    (void) n; (void) c; (void) o; (void) ol; (void) nv; (void) nl; errno = ENOENT; return -1;
}
static char *sh_setlocale(int c, const char *l) { (void) c; (void) l; return "C"; }
static void sh_memset_pattern(void *d, const void *p, size_t n, size_t k) {
    unsigned char *o = d;
    for (size_t i = 0; i < n; i++) o[i] = ((const unsigned char *) p)[i % k];
}
static void sh_memset_pattern4(void *d, const void *p, size_t n) { sh_memset_pattern(d, p, n, 4); }
static void sh_memset_pattern8(void *d, const void *p, size_t n) { sh_memset_pattern(d, p, n, 8); }
static void sh_memset_pattern16(void *d, const void *p, size_t n) { sh_memset_pattern(d, p, n, 16); }
static void sh_bzero(void *d, size_t n) { memset(d, 0, n); }
static void sh_bcopy(const void *s, void *d, size_t n) { memmove(d, s, n); }
static int sh_system(const char *c) { return system(c); }
static void sh_exit(int c) { exit(c); }
static int sh_atexit(void (*f)(void)) { return atexit(f); }
static int sh_cxa_atexit(void (*f)(void *), void *a, void *d) {
    (void) d;
    extern int __cxa_atexit(void (*)(void *), void *, void *);
    return __cxa_atexit(f, a, NULL);
}

/* pthread: Mac の「最初から決まった値」(PTHREAD_MUTEX_INITIALIZER など) は、bionic では 0 */
#define MAC_MUTEX_SIG 0x32AAABA7L
#define MAC_COND_SIG 0x3CB0B1BBL
static void fix_mutex(pthread_mutex_t *m) { if (*(long *) m == MAC_MUTEX_SIG) memset(m, 0, sizeof(*m)); }
static void fix_cond(pthread_cond_t *c) { if (*(long *) c == MAC_COND_SIG) memset(c, 0, sizeof(*c)); }
static int sh_mutex_lock(pthread_mutex_t *m) { fix_mutex(m); return pthread_mutex_lock(m); }
static int sh_mutex_trylock(pthread_mutex_t *m) { fix_mutex(m); return pthread_mutex_trylock(m); }
static int sh_mutex_unlock(pthread_mutex_t *m) { fix_mutex(m); return pthread_mutex_unlock(m); }
static int sh_mutex_init(pthread_mutex_t *m, const void *a) { (void) a; return pthread_mutex_init(m, NULL); }
static int sh_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { fix_cond(c); fix_mutex(m); return pthread_cond_wait(c, m); }
static int sh_cond_signal(pthread_cond_t *c) { fix_cond(c); return pthread_cond_signal(c); }
static int sh_cond_broadcast(pthread_cond_t *c) { fix_cond(c); return pthread_cond_broadcast(c); }
static int sh_cond_init(pthread_cond_t *c, const void *a) { (void) a; return pthread_cond_init(c, NULL); }
static int sh_pthread_create(pthread_t *t, const void *a, void *(*f)(void *), void *arg) {
    (void) a; return pthread_create(t, NULL, f, arg);
}
/*
 * 中の libc++ が呼ぶ pthread の関数も、ここを通す (build-machorun.sh の --wrap)。Mac のプログラムの中で
 * 「最初から決まった値」で作られた std::mutex などを、libc++ が直接使うことがあるため。
 */
#define WRAP1(fn, T, fix)                                                \
    int __real_##fn(T *);                                                \
    int __wrap_##fn(T *a);                                               \
    int __wrap_##fn(T *a) { fix(a); return __real_##fn(a); }
WRAP1(pthread_mutex_lock, pthread_mutex_t, fix_mutex)
WRAP1(pthread_mutex_trylock, pthread_mutex_t, fix_mutex)
WRAP1(pthread_mutex_unlock, pthread_mutex_t, fix_mutex)
WRAP1(pthread_mutex_destroy, pthread_mutex_t, fix_mutex)
WRAP1(pthread_cond_signal, pthread_cond_t, fix_cond)
WRAP1(pthread_cond_broadcast, pthread_cond_t, fix_cond)
WRAP1(pthread_cond_destroy, pthread_cond_t, fix_cond)
int __real_pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);
int __wrap_pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);
int __wrap_pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { fix_cond(c); fix_mutex(m); return __real_pthread_cond_wait(c, m); }
int __real_pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t);
int __wrap_pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t);
int __wrap_pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t) {
    fix_cond(c); fix_mutex(m); return __real_pthread_cond_timedwait(c, m, t);
}

/* pthread_once (Mac の形は 16 バイトで、2 つめの 8 バイトを使う) */
static pthread_mutex_t once_lock = PTHREAD_MUTEX_INITIALIZER;
static int sh_pthread_once(long *o, void (*f)(void)) {
    pthread_mutex_lock(&once_lock);
    if (o[1] == 0) { o[1] = 1; pthread_mutex_unlock(&once_lock); f(); return 0; }
    pthread_mutex_unlock(&once_lock);
    return 0;
}

/* スタックの確かめ (大きな関数の入口で呼ばれる)。スタックは十分あるので何もしない */
__attribute__((naked)) static void sh_chkstk(void) { __asm__ volatile("ret"); }

static FILE *mac_stdinp, *mac_stdoutp, *mac_stderrp;

static void sh_assert_rtn(const char *fn, const char *file, int line, const char *expr) {
    fflush(stdout);
    fprintf(stderr, "Assertion failed: (%s), function %s, file %s, line %d.\n", expr, fn, file, line);
    abort();
}
static double sh_exp10(double x) { return pow(10.0, x); }
/* Mac の long double は double と同じ (Linux の arm64 は 16 バイト) */
#if defined(__aarch64__)
static double sh_nexttoward(double x, double y) { return nextafter(x, y); }
#else
#define sh_nexttoward mr_nexttoward
#endif
static double sh_scalb(double x, double n) { return ldexp(x, (int) n); }
static long sh_pathconf(const char *p, int n) { (void) p; (void) n; errno = EINVAL; return -1; }

/* ------------------------------------------------------------------ 名前の表 (Mac の名前 → 中身) */

struct sym { const char *name; void *addr; };
#define F(n) {"_" #n, (void *) n}
#define S(n, f) {n, (void *) f}
static struct sym syms[] = {
    /* stdio */
    S("_printf", sh_printf), S("_fprintf", sh_fprintf), S("_sprintf", sh_sprintf), S("_snprintf", sh_snprintf),
    S("_asprintf", sh_asprintf), S("_dprintf", sh_dprintf), S("_scanf", sh_scanf), S("_sscanf", sh_sscanf),
    S("_fscanf", sh_fscanf), S("_vprintf", sh_vprintf), S("_vfprintf", sh_vfprintf), S("_vsprintf", sh_vsprintf),
    S("_vsnprintf", sh_vsnprintf), S("_vasprintf", sh_vasprintf), S("_vsscanf", sh_vsscanf), S("_vfscanf", sh_vfscanf),
    S("___sprintf_chk", sh_sprintf_chk), S("___snprintf_chk", sh_snprintf_chk),
    S("___vsprintf_chk", sh_vsprintf_chk), S("___vsnprintf_chk", sh_vsnprintf_chk),
    F(puts), F(putchar), F(getchar), F(fputs), F(fputc), F(fgetc), F(getc), F(putc), F(ungetc), F(fgets),
    F(fopen), F(fdopen), F(freopen), F(fclose), F(fflush), F(fread), F(fwrite), F(fseek), F(ftell), F(fseeko),
    F(ftello), F(rewind), F(feof), F(ferror), F(clearerr), F(fileno), F(perror), F(setvbuf), F(setbuf),
    F(remove), F(rename), F(tmpfile), F(getline), F(getdelim), F(popen), F(pclose),
    F(putchar_unlocked), F(getchar_unlocked), F(putc_unlocked), F(getc_unlocked), F(flockfile), F(funlockfile),
    S("___stdinp", &mac_stdinp), S("___stdoutp", &mac_stdoutp), S("___stderrp", &mac_stderrp),
    /* メモリ・文字列 */
    F(malloc), F(calloc), F(realloc), F(free), F(posix_memalign),
    S("_malloc_size", malloc_usable_size), S("_malloc_good_size", NULL),
    F(memcpy), F(memmove), F(memset), F(memcmp), F(memchr), F(memrchr), F(memmem), S("_bcmp", memcmp), S("_bcopy", sh_bcopy),
    S("_bzero", sh_bzero), S("___bzero", sh_bzero),
    S("_memset_pattern4", sh_memset_pattern4), S("_memset_pattern8", sh_memset_pattern8),
    S("_memset_pattern16", sh_memset_pattern16),
    F(strlen), F(strnlen), F(strcmp), F(strncmp), F(strcpy), F(strncpy), F(stpcpy), F(stpncpy), F(strcat),
    F(strncat), F(strchr), F(strrchr), F(strstr), F(strcasestr), F(strtok), F(strtok_r), F(strsep), F(strdup),
    F(strndup), F(strspn), F(strcspn), F(strpbrk), F(strcasecmp), F(strncasecmp), F(strerror), F(strerror_r),
    F(strlcpy), F(strlcat), F(strcoll), F(strxfrm), F(strsignal),
    S("___memcpy_chk", sh_memcpy_chk), S("___memmove_chk", sh_memmove_chk), S("___memset_chk", sh_memset_chk),
    S("___strcpy_chk", sh_strcpy_chk), S("___stpcpy_chk", sh_stpcpy_chk), S("___strncpy_chk", sh_strncpy_chk),
    S("___strcat_chk", sh_strcat_chk), S("___strncat_chk", sh_strncat_chk),
    S("___strlcpy_chk", sh_strlcpy_chk), S("___strlcat_chk", sh_strlcat_chk),
    S("___stack_chk_guard", &mac_stack_guard), S("___stack_chk_fail", sh_stack_chk_fail),
    /* 数・変換 */
    F(atoi), F(atol), F(atoll), F(atof), F(strtol), F(strtoul), F(strtoll), F(strtoull), F(strtod), F(strtof),
    S("_strtold", sh_strtold), F(strtoimax), F(strtoumax), F(abs), F(labs), F(llabs), F(div), F(ldiv),
    F(rand), F(srand), F(random), F(srandom), F(rand_r), F(drand48), F(srand48), F(lrand48),
    F(arc4random), F(arc4random_uniform), F(arc4random_buf), F(qsort), F(bsearch),
    F(toupper), F(tolower), F(isalpha), F(isdigit), F(isalnum), F(isspace), F(isupper), F(islower), F(isxdigit),
    F(ispunct), F(isprint), F(iscntrl), F(isgraph), F(isblank), F(isascii), F(toascii),
    S("___maskrune", sh_maskrune), S("___tolower", sh_tolower_rune), S("___toupper", sh_toupper_rune),
    S("___istype", sh_istype), S("__DefaultRuneLocale", &mac_rune),
    /* 数学 */
    F(sin), F(cos), F(tan), F(asin), F(acos), F(atan), F(atan2), F(sinh), F(cosh), F(tanh), F(exp), F(exp2),
    F(log), F(log2), F(log10), F(log1p), F(expm1), F(pow), F(sqrt), F(cbrt), F(hypot), F(floor), F(ceil),
    F(round), F(trunc), F(fabs), F(fmod), F(modf), F(frexp), F(ldexp), F(fmin), F(fmax), F(lround), F(llround),
    F(rint), F(nearbyint), F(remainder), F(copysign), F(nan), F(erf), F(erfc), F(tgamma), F(lgamma),
    F(sinf), F(cosf), F(tanf), F(atan2f), F(sqrtf), F(powf), F(expf), F(logf), F(floorf), F(ceilf), F(fabsf),
    F(fmodf), F(roundf), F(truncf), F(fminf), F(fmaxf), F(hypotf), F(atanf), F(asinf), F(acosf), F(log10f), F(log2f),
    /* 時間 */
    F(time), F(clock), F(difftime), F(mktime), F(localtime), F(localtime_r), F(gmtime), F(gmtime_r),
    F(strftime), F(asctime), F(ctime), F(ctime_r), F(timegm), F(tzset), F(gettimeofday), F(sleep), F(usleep),
    F(nanosleep), S("_clock_gettime", sh_clock_gettime), S("_clock_gettime_nsec_np", sh_clock_gettime_nsec_np),
    S("_mach_absolute_time", sh_mach_absolute_time), S("_mach_timebase_info", sh_mach_timebase_info),
    S("_mach_continuous_time", sh_mach_absolute_time),
    /* POSIX */
    S("_open", sh_open), S("_openat", sh_openat), S("_fcntl", sh_fcntl), S("_ioctl", sh_ioctl),
    F(read), F(write), F(close), F(lseek), F(pread), F(pwrite), F(dup), F(dup2), F(pipe), F(unlink), F(rmdir),
    F(mkdir), F(chdir), F(getcwd), F(access), F(chmod), F(fchmod), F(chown), F(truncate), F(ftruncate),
    F(isatty), F(getpid), F(getppid), F(getuid), F(geteuid), F(getgid), F(getegid), F(fsync), F(symlink),
    F(readlink), F(link), F(realpath), S("_realpath$DARWIN_EXTSN", realpath), F(umask), F(ttyname),
    S("_stat", sh_stat), S("_lstat", sh_lstat), S("_fstat", sh_fstat), S("_fstatat", sh_fstatat),
    S("_mkdirat", sh_mkdirat), F(unlinkat), F(faccessat), F(fchdir),
    F(opendir), F(closedir), S("_readdir", sh_readdir), F(rewinddir), F(dirfd), F(fdopendir),
    S("___assert_rtn", sh_assert_rtn), S("___exp10", sh_exp10), S("_nexttoward", sh_nexttoward),
    S("_scalb", sh_scalb), S("_pathconf", sh_pathconf), S("_environ", &environ),
    F(acosh), F(asinh), F(atanh), F(dirname), F(basename), F(fdim), F(j0), F(j1), F(jn), F(y0), F(y1), F(yn),
    F(lgamma_r), F(logb), F(nextafter), F(scalbln), F(scalbn), F(strptime), F(ilogb), F(fma), F(nexttowardf),
    F(getenv), F(setenv), F(unsetenv), F(putenv), S("_system", sh_system), F(fork), F(waitpid), F(wait),
    F(_exit), S("__exit", _exit), S("_exit", sh_exit), F(abort),
    S("_atexit", sh_atexit), S("___cxa_atexit", sh_cxa_atexit),
    F(alarm), F(pause),
    S("_mmap", sh_mmap), F(munmap), F(mprotect), F(sysconf), F(gethostname), F(getpagesize),
    F(getopt), F(getopt_long), S("_optarg", &optarg), S("_optind", &optind), S("_opterr", &opterr),
    S("_optopt", &optopt),
    F(wcslen), F(wcscpy), F(mbstowcs), F(wcstombs), F(mbtowc), F(wctomb),
    S("_setlocale", sh_setlocale), S("___error", sh_error),
    S("__NSGetExecutablePath", sh_NSGetExecutablePath), S("__NSGetArgc", sh_NSGetArgc),
    S("__NSGetArgv", sh_NSGetArgv), S("__NSGetEnviron", sh_NSGetEnviron),
    S("_getprogname", sh_getprogname), S("_setprogname", sh_setprogname),
    S("_sysctlbyname", sh_sysctlbyname), S("_sysctl", sh_sysctl), S("___chkstk_darwin", sh_chkstk),
    /* スレッド */
    S("_pthread_create", sh_pthread_create), F(pthread_join), F(pthread_detach), F(pthread_self),
    F(pthread_equal), S("_pthread_mutex_init", sh_mutex_init), F(pthread_mutex_destroy),
    S("_pthread_mutex_lock", sh_mutex_lock), S("_pthread_mutex_trylock", sh_mutex_trylock),
    S("_pthread_mutex_unlock", sh_mutex_unlock), S("_pthread_cond_init", sh_cond_init), F(pthread_cond_destroy),
    S("_pthread_cond_wait", sh_cond_wait), S("_pthread_cond_signal", sh_cond_signal),
    S("_pthread_cond_broadcast", sh_cond_broadcast), S("_pthread_once", sh_pthread_once),
    F(pthread_key_create), F(pthread_getspecific), F(pthread_setspecific), F(sched_yield),
    S("_pthread_mach_thread_np", sh_pthread_mach_thread_np), S("_pthread_threadid_np", sh_pthread_threadid_np),
    /* 地域の設定付き (…_l)・ワイド文字の残り (zig c++ などの libc++ が使う) */
    S("_newlocale", sh_newlocale), S("_freelocale", sh_freelocale), S("_uselocale", sh_uselocale),
    S("___maskrune_l", sh_maskrune_l), S("____tolower_l", sh_tolower_l), S("____toupper_l", sh_toupper_l),
    S("____mb_cur_max", sh_mb_cur_max), S("____mb_cur_max_l", sh_mb_cur_max_l),
    S("_mbtowc_l", sh_mbtowc_l), S("_mbrtowc_l", sh_mbrtowc_l), S("_mbrlen_l", sh_mbrlen_l),
    S("_mbsrtowcs_l", sh_mbsrtowcs_l), S("_mbsnrtowcs_l", sh_mbsnrtowcs_l), S("_wcrtomb_l", sh_wcrtomb_l),
    S("_wcsnrtombs_l", sh_wcsnrtombs_l), S("_btowc_l", sh_btowc_l), S("_wctob_l", sh_wctob_l),
    S("_strtod_l", sh_strtod_l), S("_strtof_l", sh_strtof_l), S("_strtold_l", sh_strtod_l),
    S("_strcoll_l", sh_strcoll_l), S("_strxfrm_l", sh_strxfrm_l), S("_wcscoll_l", sh_wcscoll_l),
    S("_wcsxfrm_l", sh_wcsxfrm_l), S("_strftime_l", sh_strftime_l), S("_localeconv_l", sh_localeconv_l),
    S("_snprintf_l", sh_snprintf_l), S("_asprintf_l", sh_asprintf_l), S("_sscanf_l", sh_sscanf_l),
    S("_swprintf", sh_swprintf), S("_wcstold", sh_wcstold), F(wcstof), F(wcstoll), F(wcstoul), F(wcstoull),
    F(fputwc), F(getwc), F(ungetwc), F(btowc), F(wctob), F(mbrlen), F(mbsrtowcs), F(mbsnrtowcs), F(wcsnrtombs),
    F(strcoll), F(strxfrm), F(wcscoll), F(wcsxfrm), F(localeconv),
    S("_aligned_alloc", sh_aligned_alloc), S("_catopen", sh_catopen), S("_catgets", sh_catgets),
    S("_catclose", sh_catclose), S("_dlopen", sh_dlopen), S("_dlsym", sh_dlsym), S("_dlclose", sh_dlclose),
    S("_dlerror", sh_dlerror),
};

static void *lookup(const char *name, int *found) {
    char base[256];
    for (int pass = 0; pass < 2; pass++) {
        const char *n = name;
        if (pass == 1) {
            const char *d = strchr(name, '$');
            if (!d || (size_t) (d - name) >= sizeof(base)) break;
            memcpy(base, name, (size_t) (d - name));
            base[d - name] = 0;
            n = base;
        }
        for (size_t i = 0; i < sizeof(syms) / sizeof(syms[0]); i++) {
            if (strcmp(syms[i].name, n) == 0 && syms[i].addr) { *found = 1; return syms[i].addr; }
        }
    }
    /* POSIX の残り (シグナル・プロセスなど)、Mac の部品の一部 (Security・CoreGraphics など)、C++ (libc++) */
    void *a = posix_lookup(name, found);
    if (*found) return a;
    a = fw_lookup(name, found);
    if (*found) return a;
    return cxx_lookup(name, found);
}

static uint64_t min_vm = UINT64_MAX, max_vm;
static uintptr_t slide, image_base;

/* 知らない名前: 触ると止まる場所 (読み書きも実行もできない) を割り当て、触ったときに名前を出す */
#define MAX_UNKNOWN 4096
static char *unknown_names[MAX_UNKNOWN];
static int unknown_count;
static uintptr_t trap_base;
static const char *dylibs[64];
static int dylib_count;

static uintptr_t unknown_addr(const char *name) {
    for (int i = 0; i < unknown_count; i++) if (strcmp(unknown_names[i], name) == 0) return trap_base + (uintptr_t) i * 16;
    if (unknown_count >= MAX_UNKNOWN) return trap_base;
    unknown_names[unknown_count] = strdup(name);
    return trap_base + (uintptr_t) (unknown_count++) * 16;
}

/* Mach-O 自身が外に見せている名前 (export trie) */
static const uint8_t *trie;
static uint32_t trie_size;
static uint64_t uleb(const uint8_t **p, const uint8_t *end);

static uintptr_t trie_find(const char *name) {
    if (!trie) return 0;
    const uint8_t *end = trie + trie_size, *p = trie;
    const char *s = name;
    for (int depth = 0; depth < 1024; depth++) {
        const uint8_t *q = p;
        uint64_t tsize = uleb(&q, end);
        const uint8_t *kids = q + tsize;
        if (*s == 0) {
            if (tsize == 0) return 0;
            uint64_t flags = uleb(&q, end);
            if (flags & 0x08) return 0;            /* ほかの部品のものを見せているだけ */
            uint64_t addr = uleb(&q, end);
            if ((flags & 3) == 2) return (uintptr_t) addr; /* そのままの値 */
            if ((flags & 3) == 1) return 0;        /* スレッドごとの変数 */
            return image_base + (uintptr_t) addr;
        }
        if (kids >= end) return 0;
        q = kids;
        unsigned n = *q++;
        const uint8_t *next = NULL;
        size_t adv = 0;
        for (unsigned i = 0; i < n && q < end; i++) {
            const char *e = (const char *) q;
            size_t el = strnlen(e, (size_t) (end - q));
            q += el + 1;
            uint64_t off = uleb(&q, end);
            if (!next && strncmp(s, e, el) == 0) {
                next = trie + off;
                adv = el;
            }
        }
        if (!next || next >= end) return 0;
        s += adv;
        p = next;
    }
    return 0;
}

static uintptr_t resolve(const char *name, int weak, int ord) {
    int found;
    if (ord <= 0) {
        uintptr_t t = trie_find(name);
        if (t) return t;
    }
    void *a = lookup(name, &found);
    if (found) return (uintptr_t) a;
    /* Intel Mac の古い名前の印 (_stat$INODE64・_fopen$DARWIN_EXTSN・_write$NOCANCEL など): 印を外した名前で探す
       (ここの包みは、64bit の inode などの新しい形で作ってある) */
    const char *dollar = strchr(name, '$');
    if (dollar && dollar > name) {
        char base[256];
        size_t bl = (size_t) (dollar - name);
        if (bl < sizeof(base)) {
            memcpy(base, name, bl);
            base[bl] = 0;
            a = lookup(base, &found);
            if (found) return (uintptr_t) a;
        }
    }
    /* 遅延のつなぎ (lazy bind) は最初に全部つなぐので、dyld の手伝いの関数は呼ばれない */
    if (strcmp(name, "dyld_stub_binder") == 0) return unknown_addr(name);
    uintptr_t t = trie_find(name);
    if (t) return t;
    if (weak) return 0;
    return unknown_addr(name);
}

static const char *basename_of(const char *p);

/* このローダーが (一部でも) 持っている部品か */
static int supported_dylib(const char *d) {
    static const char *const ok[] = {"/usr/lib/libSystem", "/usr/lib/libc++", "/usr/lib/libz", "/Security.framework/",
                                     "/CoreGraphics.framework/", "/CoreFoundation.framework/", "/usr/lib/libobjc", "/CoreText.framework/",
                                     "/ImageIO.framework/", "/CoreServices.framework/", "/ApplicationServices.framework/",
                                     "/Foundation.framework/", "/AppKit.framework/", "/Cocoa.framework/", "/QuartzCore.framework/", NULL};
    for (int i = 0; ok[i]; i++) if (strstr(d, ok[i])) return 1;
    return 0;
}

static void wr(const char *s) { ssize_t r = write(2, s, strlen(s)); (void) r; }

static void on_fault(int sig, siginfo_t *si, void *uc) {
    uintptr_t a = (uintptr_t) si->si_addr;
    fflush(stdout);
    if (trap_base && a >= trap_base && a < trap_base + MAX_UNKNOWN * 16) {
        int i = (int) ((a - trap_base) / 16);
        wr("\nmachorun: 未対応の Mac の関数が呼ばれました: ");
        const char *nm = i < unknown_count ? unknown_names[i] + 1 : "?";
        wr(nm);
        if (nm[0] == '_' && nm[1] == 'Z') wr(" (C++ の関数。Android の libc++ に無いもの)");
        wr("\n(この Mac のプログラムは、まだ動かせません。");
        int other = 0;
        for (int k = 0; k < dylib_count; k++) {
            if (supported_dylib(dylibs[k])) continue;
            wr(other++ ? "・" : "入っていない Mac の部品を使います: ");
            wr(basename_of(dylibs[k]));
        }
        wr(")\n");
        _exit(127);
    }
    char buf[320];
    ucontext_t *u = uc;
#if defined(__aarch64__)
    uintptr_t pc = (uintptr_t) u->uc_mcontext.pc, lr = (uintptr_t) u->uc_mcontext.regs[30];
#else
    /* 戻り先は分からない (x86_64 はレジスタに無い) */
    uintptr_t pc = (uintptr_t) u->uc_mcontext.gregs[REG_RIP], lr = 0;
#endif
    uintptr_t lo = (uintptr_t) (min_vm + slide), hi = (uintptr_t) (max_vm + slide);
    snprintf(buf, sizeof(buf), "\nmachorun: Mac のプログラムが止まりました (シグナル %d、場所 0x%lx、命令 %s+0x%lx、戻り先 %s+0x%lx)\n",
             sig, (unsigned long) a, pc >= lo && pc < hi ? "Mac" : "", (unsigned long) (pc >= lo && pc < hi ? pc - lo : pc),
             lr >= lo && lr < hi ? "Mac" : "", (unsigned long) (lr >= lo && lr < hi ? lr - lo : lr));
    wr(buf);
    _exit(128 + sig);
}

/* ------------------------------------------------------------------ Mach-O を読む */

#define MH_MAGIC_64 0xfeedfacfu
#define FAT_MAGIC 0xcafebabeu
#define FAT_MAGIC_64 0xcafebabfu
#define CPU_ARM64 0x0100000c
#define CPU_X86_64 0x01000007
#define LC_SEGMENT_64 0x19
#define LC_LOAD_DYLIB 0xc
#define LC_LOAD_WEAK_DYLIB 0x80000018
#define LC_REEXPORT_DYLIB 0x8000001f
#define LC_LAZY_LOAD_DYLIB 0x20
#define LC_DYLD_INFO 0x22
#define LC_DYLD_INFO_ONLY 0x80000022
#define LC_MAIN 0x80000028
#define LC_DYLD_CHAINED_FIXUPS 0x80000034
#define LC_UNIXTHREAD 0x5

struct seg {
    char name[17];
    uint64_t vmaddr, vmsize, fileoff, filesize;
    uint32_t maxprot, initprot, nsects;
    const uint8_t *sects;
};

#if defined(__aarch64__)
#define CPU_HERE CPU_ARM64
#define CPU_HERE_NAME "Apple シリコン (arm64)"
#else
#define CPU_HERE CPU_X86_64
#define CPU_HERE_NAME "Intel Mac (x86_64)"
#endif

static uint8_t *file;       /* Mach-O (ユニバーサルなら、この CPU の部分) */
static size_t file_size;
static struct seg segs[32];
static int nseg;

static uint32_t be32(const uint8_t *p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t) be32(p) << 32 | be32(p + 4); }
static uint32_t le32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t le64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }

static uint64_t uleb(const uint8_t **p, const uint8_t *end) {
    uint64_t r = 0; int s = 0;
    while (*p < end) {
        uint8_t b = *(*p)++;
        if (s < 64) r |= (uint64_t) (b & 0x7f) << s;
        s += 7;
        if (!(b & 0x80)) break;
    }
    return r;
}
static int64_t sleb(const uint8_t **p, const uint8_t *end) {
    int64_t r = 0; int s = 0; uint8_t b = 0;
    while (*p < end) {
        b = *(*p)++;
        if (s < 64) r |= (int64_t) (b & 0x7f) << s;
        s += 7;
        if (!(b & 0x80)) break;
    }
    if (s < 64 && (b & 0x40)) r |= -((int64_t) 1 << s);
    return r;
}

static const uint8_t *fdata(uint64_t off, uint64_t n) {
    if (off > file_size || n > file_size - off) die("Mach-O が壊れています (範囲の外: 0x%llx)", (unsigned long long) off);
    return file + off;
}

static uint64_t *slot(int segi, uint64_t off) {
    if (segi < 0 || segi >= nseg || off + 8 > segs[segi].vmsize) die("Mach-O が壊れています (付け替えの場所が範囲の外: セグメント %d・0x%llx)", segi, (unsigned long long) off);
    return (uint64_t *) (segs[segi].vmaddr + slide + off);
}

/* 古い形: rebase の命令 */
static void do_rebase(const uint8_t *p, const uint8_t *end) {
    int segi = 0; uint64_t off = 0;
    while (p < end) {
        uint8_t b = *p++, op = b & 0xf0, imm = b & 0x0f;
        switch (op) {
            case 0x00: return;
            case 0x10: break;
            case 0x20: segi = imm; off = uleb(&p, end); break;
            case 0x30: off += uleb(&p, end); break;
            case 0x40: off += (uint64_t) imm * 8; break;
            case 0x50: for (int i = 0; i < imm; i++) { *slot(segi, off) += slide; off += 8; } break;
            case 0x60: { uint64_t n = uleb(&p, end); for (uint64_t i = 0; i < n; i++) { *slot(segi, off) += slide; off += 8; } break; }
            case 0x70: *slot(segi, off) += slide; off += 8 + uleb(&p, end); break;
            case 0x80: {
                uint64_t n = uleb(&p, end), skip = uleb(&p, end);
                for (uint64_t i = 0; i < n; i++) { *slot(segi, off) += slide; off += 8 + skip; }
                break;
            }
            default: die("知らない rebase の命令 0x%x", b);
        }
    }
}

/* 古い形: bind の命令 (lazy は、名前ごとに DONE で区切られている) */
static void do_bind(const uint8_t *p, const uint8_t *end, int lazy) {
    int segi = 0; uint64_t off = 0; int64_t addend = 0; const char *name = ""; int weak = 0, ord = 1;
    while (p < end) {
        uint8_t b = *p++, op = b & 0xf0, imm = b & 0x0f;
        switch (op) {
            case 0x00: if (!lazy) return; break;
            case 0x10: ord = imm; break;
            case 0x20: ord = (int) uleb(&p, end); break;
            case 0x30: ord = imm ? (int) (int8_t) (0xf0 | imm) : 0; break;
            case 0x40: name = (const char *) p; weak = imm & 1; while (p < end && *p) p++; p++; break;
            case 0x50: break;
            case 0x60: addend = sleb(&p, end); break;
            case 0x70: segi = imm; off = uleb(&p, end); break;
            case 0x80: off += uleb(&p, end); break;
            case 0x90: *slot(segi, off) = resolve(name, weak, ord) + (uint64_t) addend; off += 8; break;
            case 0xa0: *slot(segi, off) = resolve(name, weak, ord) + (uint64_t) addend; off += 8 + uleb(&p, end); break;
            case 0xb0: *slot(segi, off) = resolve(name, weak, ord) + (uint64_t) addend; off += 8 + (uint64_t) imm * 8; break;
            case 0xc0: {
                uint64_t n = uleb(&p, end), skip = uleb(&p, end);
                for (uint64_t i = 0; i < n; i++) { *slot(segi, off) = resolve(name, weak, ord) + (uint64_t) addend; off += 8 + skip; }
                break;
            }
            default: die("知らない bind の命令 0x%x", b);
        }
    }
}

/* 新しい形: chained fixups */
static void do_chained(const uint8_t *h, uint32_t size) {
    if (size < 28) die("chained fixups が短すぎます");
    uint32_t starts_off = le32(h + 4), imports_off = le32(h + 8), symbols_off = le32(h + 12);
    uint32_t count = le32(h + 16), ifmt = le32(h + 20), sfmt = le32(h + 24);
    if (sfmt != 0) die("圧縮した名前の表 (chained fixups の symbols_format %u) には対応していません", sfmt);
    if (count > 1000000 || starts_off >= size || imports_off > size || symbols_off > size) die("chained fixups が壊れています");
    uintptr_t *imp = calloc(count ? count : 1, sizeof(uintptr_t));
    const uint8_t *ip = h + imports_off;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t noff = 0; int weak = 0, ord = 1; int64_t add = 0;
        if (ifmt == 1) { uint32_t v = le32(ip + i * 4); ord = (int8_t) (v & 0xff); weak = (v >> 8) & 1; noff = v >> 9; }
        else if (ifmt == 2) { uint32_t v = le32(ip + i * 8); ord = (int8_t) (v & 0xff); weak = (v >> 8) & 1; noff = v >> 9; add = (int32_t) le32(ip + i * 8 + 4); }
        else if (ifmt == 3) { uint64_t v = le64(ip + i * 16); ord = (int16_t) (v & 0xffff); weak = (v >> 16) & 1; noff = (uint32_t) (v >> 32); add = (int64_t) le64(ip + i * 16 + 8); }
        else die("知らない imports_format %u", ifmt);
        if (symbols_off + noff >= size) die("chained fixups の名前が範囲の外です");
        imp[i] = resolve((const char *) h + symbols_off + noff, weak, ord) + (uintptr_t) add;
    }
    const uint8_t *si = h + starts_off;
    uint32_t nsegs = le32(si);
    for (uint32_t s = 0; s < nsegs; s++) {
        uint32_t so = le32(si + 4 + s * 4);
        if (so == 0) continue;
        const uint8_t *ss = si + so;
        uint16_t page_size = (uint16_t) (ss[4] | ss[5] << 8), fmt = (uint16_t) (ss[6] | ss[7] << 8);
        uint64_t seg_off = le64(ss + 8);
        uint16_t pages = (uint16_t) (ss[20] | ss[21] << 8);
        if (fmt != 2 && fmt != 6) {
            die("この形の付け替え (pointer_format %u) には対応していません%s", fmt,
                fmt == 1 || fmt == 9 || fmt == 12 ? " (arm64e: Apple のシステムのプログラムの形)" : "");
        }
        for (uint32_t pg = 0; pg < pages; pg++) {
            uint16_t start = (uint16_t) (ss[22 + pg * 2] | ss[23 + pg * 2] << 8);
            if (start == 0xffff) continue;
            if (start & 0x8000) die("chained fixups の MULTI の形には対応していません");
            uint8_t *p = (uint8_t *) (image_base + seg_off + (uint64_t) pg * page_size + start);
            for (;;) {
                uint64_t v = le64(p), nv;
                uint32_t next = (uint32_t) ((v >> 51) & 0xfff);
                if (v >> 63) {
                    uint32_t ord = (uint32_t) (v & 0xffffff);
                    int64_t add = (int64_t) ((v >> 24) & 0xff);
                    if (ord >= count) die("chained fixups の番号 %u が範囲の外です", ord);
                    nv = imp[ord] + (uint64_t) add;
                } else {
                    uint64_t target = v & 0xfffffffffULL, high8 = (v >> 36) & 0xff;
                    nv = (fmt == 2 ? target + slide : image_base + target) | high8 << 56;
                }
                memcpy(p, &nv, 8);
                if (next == 0) break;
                p += next * 4;
            }
        }
    }
    free(imp);
}

/* 区切り (section) を名前で探す。返り値は、メモリの中の場所 */
static uint8_t *find_sect(const char *seg, const char *sect, uint64_t *size) {
    for (int i = 0; i < nseg; i++) {
        const uint8_t *sp = segs[i].sects;
        for (uint32_t k = 0; k < segs[i].nsects; k++, sp += 80) {
            if (strncmp((const char *) sp, sect, 16) == 0 && strncmp((const char *) sp + 16, seg, 16) == 0) {
                *size = le64(sp + 40);
                return (uint8_t *) (uintptr_t) (le64(sp + 32) + slide);
            }
        }
    }
    *size = 0;
    return NULL;
}

/* 区切りを名前だけで探す (Objective-C の表は __DATA・__DATA_CONST のどちらにもある) */
uint8_t *machorun_sect(const char *name, uint64_t *size) {
    for (int i = 0; i < nseg; i++) {
        const uint8_t *sp = segs[i].sects;
        for (uint32_t k = 0; k < segs[i].nsects; k++, sp += 80) {
            if (strncmp((const char *) sp, name, 16) == 0) {
                *size = le64(sp + 40);
                return (uint8_t *) (uintptr_t) (le64(sp + 32) + slide);
            }
        }
    }
    *size = 0;
    return NULL;
}
const char *machorun_exec_path(void) { return mac_exec_path; }

static void setup_sections(void) {
    uint64_t uis, ehs;
    uint8_t *ui = find_sect("__TEXT", "__unwind_info", &uis);
    uint8_t *eh = find_sect("__TEXT", "__eh_frame", &ehs);
    if (ui) {
        int n = cxx_register_unwind(image_base, ui, uis, eh, ehs);
        if (getenv("MACHORUN_DEBUG")) fprintf(stderr, "machorun: 例外の表 %d 個\n", n);
    }
    /* スレッドごとの変数: 最初の値 (種類 0x11・0x12) と、目印 (0x13) */
    uint64_t t0 = UINT64_MAX, t1 = 0;
    for (int i = 0; i < nseg; i++) {
        const uint8_t *sp = segs[i].sects;
        for (uint32_t k = 0; k < segs[i].nsects; k++, sp += 80) {
            uint32_t type = le32(sp + 64) & 0xff;
            uint64_t a = le64(sp + 32), sz = le64(sp + 40);
            if ((type == 0x11 || type == 0x12) && sz) {
                if (a < t0) t0 = a;
                if (a + sz > t1) t1 = a + sz;
            }
        }
    }
    for (int i = 0; i < nseg; i++) {
        const uint8_t *sp = segs[i].sects;
        for (uint32_t k = 0; k < segs[i].nsects; k++, sp += 80) {
            if ((le32(sp + 64) & 0xff) != 0x13) continue;
            uint64_t a = le64(sp + 32), sz = le64(sp + 40);
            if (t0 == UINT64_MAX) { t0 = t1 = a; }
            cxx_setup_tlv((const uint8_t *) (uintptr_t) (t0 + slide), (size_t) (t1 - t0), (uint8_t *) (uintptr_t) (a + slide), (size_t) sz);
        }
    }
}

static int prot_of(uint32_t vp) {
    return ((vp & 1) ? PROT_READ : 0) | ((vp & 2) ? PROT_WRITE : 0) | ((vp & 4) ? PROT_EXEC : 0);
}

static const char *basename_of(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

#if defined(__aarch64__)
/*
 * Intel Mac (x86_64) 用のプログラム: x86_64 用のローダー (同じソースを x86_64 用に作ったもの) を、
 * x86_64 の CPU エミュレータ (QEMU) の上で動かす。場所は Bionic Runner が環境変数で渡す:
 *   BR_MACHO_X86     x86_64 用のローダー (libmachorun_x86_64.so)
 *   BR_MACHO_X86_Q   QEMU を動かすコマンド (空白で区切った語。Android のローダを前に付けることがある)
 *   BR_MACHO_X86_LIB QEMU 自身が使うライブラリの場所
 */
static void run_x86(int argc, char **argv) {
    const char *ld = getenv("BR_MACHO_X86"), *q = getenv("BR_MACHO_X86_Q"), *lib = getenv("BR_MACHO_X86_LIB");
    if (!ld || !*ld || access(ld, R_OK) != 0)
        die("Intel Mac (x86_64) 用のプログラムです。Bionic Runner のコマンドプロンプトから動かしてください");
    if (!q || !*q)
        die("Intel Mac (x86_64) 用のプログラムです。動かすには x86_64 の CPU エミュレータ (QEMU) が要ります。"
            "Bionic Runner の追加機能の「CPU エミュレータ」で、x86_64 (PC 用の 64bit) を入れてください");
    char *qs = strdup(q);
    char **args = calloc((size_t) argc + 16, sizeof(char *));
    if (!qs || !args) die("メモリが足りません");
    int n = 0;
    for (char *t = strtok(qs, " "); t && n < 8; t = strtok(NULL, " ")) args[n++] = t;
    if (n == 0) die("QEMU の場所が空です");
    /* QEMU 自身のライブラリの場所は、中で動くプログラム (とその子) には渡さない */
    args[n++] = "-U";
    args[n++] = "LD_LIBRARY_PATH";
    args[n++] = (char *) ld;
    for (int i = 1; i < argc; i++) args[n++] = argv[i];
    args[n] = NULL;
    if (lib && *lib) setenv("LD_LIBRARY_PATH", lib, 1);
    fflush(stdout);
    execv(args[0], args);
    die("x86_64 の CPU エミュレータ (QEMU) を起動できません: %s (%s)", args[0], strerror(errno));
}
#endif

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "使い方: machorun Mac のプログラム (Mach-O・" CPU_HERE_NAME ") [引数…]\n");
        return 2;
    }
    const char *path = argv[1];
    FILE *f = fopen(path, "rb");
    if (!f) die("開けません: %s (%s)", path, strerror(errno));
    /*
     * Mac のフォルダ (/Users・/Applications など。補助ライブラリ libbrpath.so が作業領域の Mac フォルダに
     * 書き換える) が使えるときは、ホームを Mac と同じ /Users/user にする (~/Downloads などがそこに入る)
     */
    {
        const char *mac = getenv("BR_MAC_DIR"), *pre = getenv("LD_PRELOAD");
        if (mac && *mac && pre && strstr(pre, "libbrpath")) {
            setenv("HOME", "/Users/user", 1);
            setenv("USER", "user", 1);
        }
    }
    fseek(f, 0, SEEK_END);
    long fl = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fl < 32) die("短すぎます: %s", path);
    uint8_t *all = malloc((size_t) fl);
    if (!all || fread(all, 1, (size_t) fl, f) != (size_t) fl) die("読めません: %s", path);
    fclose(f);
    file = all; file_size = (size_t) fl;
    /* ユニバーサル (いくつかの CPU 用をまとめたもの) なら、arm64 の部分を使う */
    uint32_t m = be32(all);
    if (m == FAT_MAGIC || m == FAT_MAGIC_64) {
        uint32_t n = be32(all + 4);
        int found = 0, has_other = 0, has_x86 = 0;
        for (uint32_t i = 0; i < n && i < 32; i++) {
            const uint8_t *a = all + 8 + i * (m == FAT_MAGIC ? 20 : 32);
            if ((size_t) (a - all) + 20 > file_size) break;
            uint32_t ct = be32(a), sub = be32(a + 4) & 0xffffff;
            uint64_t off = m == FAT_MAGIC ? be32(a + 8) : be64(a + 8);
            uint64_t sz = m == FAT_MAGIC ? be32(a + 12) : be64(a + 16);
            if (ct == CPU_X86_64 || ct == CPU_ARM64) has_other = 1;
            if (ct == CPU_X86_64) has_x86 = 1;
            if (ct == CPU_HERE && (CPU_HERE != CPU_ARM64 || sub != 2) && off < file_size && sz <= file_size - off) {
                file = all + off; file_size = (size_t) sz; found = 1; break;
            }
        }
#if defined(__aarch64__)
        if (!found && has_x86) run_x86(argc, argv);
#endif
        (void) has_x86;
        if (!found) die(has_other ? "%s の部分がありません (このローダーは %s 用です。もう一方のローダーで動かしてください)"
                                  : "%s の部分がありません", CPU_HERE_NAME, CPU_HERE_NAME);
    }
    if (le32(file) != MH_MAGIC_64) {
        if (le32(file) == 0xfeedface) die("32bit の Mac のプログラム (i386・PowerPC) です。動かせるのは 64bit (arm64・x86_64) だけです");
        die("Mach-O (Mac の実行ファイル) ではありません: %s", path);
    }
    uint32_t cpu = le32(file + 4), sub = le32(file + 8) & 0xffffff, ftype = le32(file + 12);
    uint32_t ncmds = le32(file + 16), sizeofcmds = le32(file + 20);
#if defined(__aarch64__)
    if (cpu == CPU_X86_64) run_x86(argc, argv);
#endif
    if (cpu != CPU_HERE) {
        if (cpu == CPU_X86_64 || cpu == CPU_ARM64)
            die("%s 用のプログラムです。このローダーは %s 用です", cpu == CPU_X86_64 ? "Intel Mac (x86_64)" : "Apple シリコン (arm64)", CPU_HERE_NAME);
        die("この CPU 用の Mach-O は動かせません (cputype 0x%x)", cpu);
    }
    if (cpu == CPU_ARM64 && sub == 2) die("arm64e (Apple のシステムのプログラムの形) は動かせません");
    if (ftype != 2) die("実行ファイルではありません (Mach-O の種類 %u。2 = 実行ファイル)", ftype);
    if (32 + (uint64_t) sizeofcmds > file_size) die("Mach-O が壊れています");

    uint64_t entryoff = 0; int has_main = 0;
    const uint8_t *dyld_info = NULL, *chained = NULL;
    uint32_t chained_size = 0;
    const uint8_t *lc = file + 32, *lcend = lc + sizeofcmds;
    for (uint32_t i = 0; i < ncmds; i++) {
        if (lc + 8 > lcend) die("Mach-O の命令が壊れています");
        uint32_t cmd = le32(lc), cs = le32(lc + 4);
        if (cs < 8 || lc + cs > lcend) die("Mach-O の命令が壊れています");
        if (cmd == LC_SEGMENT_64) {
            if (nseg >= 32) die("セグメントが多すぎます");
            struct seg *s = &segs[nseg++];
            memcpy(s->name, lc + 8, 16); s->name[16] = 0;
            s->vmaddr = le64(lc + 24); s->vmsize = le64(lc + 32); s->fileoff = le64(lc + 40); s->filesize = le64(lc + 48);
            s->maxprot = le32(lc + 56); s->initprot = le32(lc + 60); s->nsects = le32(lc + 64);
            s->sects = lc + 72;
            if (s->vmsize && s->initprot) {
                if (s->vmaddr < min_vm) min_vm = s->vmaddr;
                if (s->vmaddr + s->vmsize > max_vm) max_vm = s->vmaddr + s->vmsize;
            }
        } else if (cmd == LC_MAIN) {
            entryoff = le64(lc + 8); has_main = 1;
        } else if (cmd == LC_DYLD_INFO || cmd == LC_DYLD_INFO_ONLY) {
            dyld_info = lc;
            if (le32(lc + 44)) {
                trie = fdata(le32(lc + 40), le32(lc + 44));
                trie_size = le32(lc + 44);
            }
        } else if (cmd == 0x80000033) { /* LC_DYLD_EXPORTS_TRIE */
            trie = fdata(le32(lc + 8), le32(lc + 12));
            trie_size = le32(lc + 12);
        } else if (cmd == LC_DYLD_CHAINED_FIXUPS) {
            chained = fdata(le32(lc + 8), le32(lc + 12));
            chained_size = le32(lc + 12);
        } else if (cmd == LC_LOAD_DYLIB || cmd == LC_LOAD_WEAK_DYLIB || cmd == LC_REEXPORT_DYLIB || cmd == LC_LAZY_LOAD_DYLIB) {
            uint32_t no = le32(lc + 8);
            if (no < cs && dylib_count < 64) dylibs[dylib_count++] = (const char *) lc + no;
        } else if (cmd == LC_UNIXTHREAD) {
            die("古い形 (LC_UNIXTHREAD) の Mach-O には対応していません");
        }
        lc += cs;
    }
    if (!has_main) die("入口 (LC_MAIN) がありません");
    /* 画面のある Mac アプリの部品などは無い */
    for (int i = 0; i < dylib_count; i++) {
        const char *d = dylibs[i];
        if (strstr(d, "UIKit") || strstr(d, "SwiftUI")) {
            die("iPhone・SwiftUI のアプリです (%s を使います)。動かせるのは、コマンドのプログラムと、AppKit の一部を使うアプリだけです", basename_of(d));
        }
    }
    if (min_vm >= max_vm) die("読み込むセグメントがありません");

    /* 場所を取る (16KB の境界にそろえる) */
    uint64_t span = (max_vm - min_vm + 0x3fff) & ~(uint64_t) 0x3fff;
    uint8_t *res = mmap(NULL, span + 0x4000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (res == MAP_FAILED) die("メモリを取れません");
    uintptr_t base = ((uintptr_t) res + 0x3fff) & ~(uintptr_t) 0x3fff;
    slide = base - (uintptr_t) min_vm;
    for (int i = 0; i < nseg; i++) {
        struct seg *s = &segs[i];
        if (!s->vmsize || !s->initprot) continue;
        uintptr_t a = (uintptr_t) (s->vmaddr + slide);
        uint64_t sz = (s->vmsize + 0x3fff) & ~(uint64_t) 0x3fff;
        if (mmap((void *) a, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
            die("セグメント %s を置けません", s->name);
        }
        uint64_t n = s->filesize < s->vmsize ? s->filesize : s->vmsize;
        if (n) memcpy((void *) a, fdata(s->fileoff, n), n);
        if (s->fileoff == 0 && s->filesize) image_base = a;
    }
    if (!image_base) die("Mach-O の見出しのあるセグメント (__TEXT) がありません");

    /* 知らない関数の行き先 (触ると止まる場所) */
    void *trap = mmap(NULL, MAX_UNKNOWN * 16, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (trap == MAP_FAILED) die("メモリを取れません");
    trap_base = (uintptr_t) trap;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    static uint8_t altstack[65536];
    stack_t st = {.ss_sp = altstack, .ss_size = sizeof(altstack), .ss_flags = 0};
    sigaltstack(&st, NULL);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);

    init_rune();
    mac_stdinp = stdin; mac_stdoutp = stdout; mac_stderrp = stderr;

    /* 付け替えとつなぎ */
    if (chained) {
        do_chained(chained, chained_size);
    } else if (dyld_info) {
        uint32_t ro = le32(dyld_info + 8), rs = le32(dyld_info + 12), bo = le32(dyld_info + 16), bs = le32(dyld_info + 20);
        uint32_t lo = le32(dyld_info + 32), ls = le32(dyld_info + 36);
        if (rs) { const uint8_t *p = fdata(ro, rs); do_rebase(p, p + rs); }
        if (bs) { const uint8_t *p = fdata(bo, bs); do_bind(p, p + bs, 0); }
        if (ls) { const uint8_t *p = fdata(lo, ls); do_bind(p, p + ls, 1); }
    }

    if (getenv("MACHORUN_DEBUG")) {
        fprintf(stderr, "machorun: 入っていない関数 %d 個:", unknown_count);
        for (int i = 0; i < unknown_count; i++) fprintf(stderr, " %s", unknown_names[i] + (unknown_names[i][0] == '_'));
        fprintf(stderr, "\n");
    }
    /* C++ の例外のための表と、スレッドごとの変数 */
    setup_sections();
    /* 引数: Mac のプログラムから見て argv[0] はプログラム自身 */
    mac_argc = argc - 1;
    mac_argv = argv + 1;
    mac_exec_path = realpath(path, NULL);
    if (!mac_exec_path) mac_exec_path = (char *) path;
    /* Objective-C のクラス・名前・約束を読む (書けるうちに) */
    machorun_objc_start(&mac_argc, &mac_argv);

    /* 守りを元に戻す (実行するところは、書けなくしてから実行できるようにする) */
    for (int i = 0; i < nseg; i++) {
        struct seg *s = &segs[i];
        if (!s->vmsize || !s->initprot) continue;
        uint64_t sz = (s->vmsize + 0x3fff) & ~(uint64_t) 0x3fff;
        void *a = (void *) (uintptr_t) (s->vmaddr + slide);
        int pr = prot_of(s->initprot);
        if ((pr & PROT_EXEC) && (getenv("MACHORUN_MEMFD") || mprotect(a, sz, pr) != 0)) {
            /* 名前の無いメモリの実行を禁じた端末: memfd (メモリの中のファイル) に写して置き換える */
            int fd = (int) syscall(SYS_memfd_create, "machorun", 1 /* CLOEXEC */);
            if (fd >= 0 && ftruncate(fd, (off_t) sz) == 0 && pwrite(fd, a, sz, 0) == (ssize_t) sz
                    && mmap(a, sz, pr, MAP_SHARED | MAP_FIXED, fd, 0) == a) {
                close(fd);
                continue;
            }
            if (fd >= 0) close(fd);
            errno = EACCES;
        } else if (mprotect(a, sz, pr) == 0) {
            continue;
        }
        {
            die("セグメント %s を実行できるようにできません (%s)。この端末はメモリの実行を禁じています",
                s->name, strerror(errno));
        }
    }
    __builtin___clear_cache((char *) base, (char *) base + span);

    mac_envp = environ;
    prog_name = basename_of(path);
    char *apple_buf = malloc(strlen(mac_exec_path) + 32);
    sprintf(apple_buf, "executable_path=%s", mac_exec_path);
    static char *apple[2];
    apple[0] = apple_buf;
    apple[1] = NULL;

    /* Objective-C の +load */
    machorun_objc_load();
    /* 初期化の関数 (C++ の大域変数など) */
    typedef void (*initf)(int, char **, char **, char **);
    for (int i = 0; i < nseg; i++) {
        const uint8_t *sp = segs[i].sects;
        for (uint32_t k = 0; k < segs[i].nsects; k++, sp += 80) {
            uint32_t type = le32(sp + 64) & 0xff;
            uint64_t addr = le64(sp + 32), size = le64(sp + 40);
            if (type == 0x9) {
                for (uint64_t o = 0; o + 8 <= size; o += 8) ((initf) *(uintptr_t *) (addr + slide + o))(mac_argc, mac_argv, mac_envp, apple);
            } else if (type == 0x16) {
                for (uint64_t o = 0; o + 4 <= size; o += 4) ((initf) (image_base + *(uint32_t *) (addr + slide + o)))(mac_argc, mac_argv, mac_envp, apple);
            }
        }
    }
    typedef int (*mainf)(int, char **, char **, char **);
    int r = ((mainf) (image_base + entryoff))(mac_argc, mac_argv, mac_envp, apple);
    exit(r);
}
