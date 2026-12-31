/*
 * machorun の POSIX の残り: Mac と Linux で数や形が違うものを、ここで直してつなぐ。
 * - シグナル: 番号・sigset_t (Mac は 32bit の数)・struct sigaction・SIG_BLOCK などの数
 * - プログラムの起動: posix_spawn (Mac の形の目印で自分で作る)・exec… (/bin/sh などは Android の場所に直す。
 *   起動するものが Mac のプログラムなら、このローダーで動かす)
 * - err・warn (BSD のお知らせの関数)、getrlimit の番号、uname・getpwuid・localeconv の形、pselect など
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/times.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utime.h>
#include <wchar.h>

#include "machorun.h"

#if defined(__aarch64__)
#define VA_MAC(ap) do { (ap).__gr_offs = 0; (ap).__vr_offs = 0; } while (0)
#else
#define VA_MAC(ap) do { } while (0)
#endif
#if defined(__aarch64__)
static void va_from_mac(va_list *out, void *p) { memset(out, 0, sizeof(*out)); out->__stack = p; }
#else
/* Intel Mac (x86_64): Mac の va_list は Linux と同じ形の物を指すポインタ */
static void va_from_mac(va_list *out, void *p) { memcpy(out, p, sizeof(*out)); }
#endif

/* ------------------------------------------------------------------ シグナル */

static const int m2l[32] = {0, 1, 2, 3, 4, 5, 6, 0, 8, 9, 7, 11, 31, 13, 14, 15, 23, 19, 20, 18, 17, 21, 22, 29,
                            24, 25, 26, 27, 28, 0, 10, 12};
static int sig_m2l(int s) { return s > 0 && s < 32 ? m2l[s] : 0; }
static int sig_l2m(int l) {
    for (int s = 1; s < 32; s++) if (m2l[s] == l) return s;
    return 0;
}
static void set_m2l(uint32_t m, sigset_t *l) {
    sigemptyset(l);
    for (int s = 1; s < 32; s++) if ((m >> (s - 1)) & 1) { int x = sig_m2l(s); if (x) sigaddset(l, x); }
}
static uint32_t set_l2m(const sigset_t *l) {
    uint32_t m = 0;
    for (int s = 1; s < 32; s++) { int x = sig_m2l(s); if (x && sigismember(l, x) == 1) m |= 1u << (s - 1); }
    return m;
}

struct mac_sigaction { void *handler; uint32_t mask; int flags; };

static void *mac_handler[65];
static int mac_flags[65];

static void tramp(int l, siginfo_t *si, void *uc) {
    int m = sig_l2m(l);
    void *h = mac_handler[l];
    if (!h) return;
    if (mac_flags[l] & 0x40) {
        if (si) si->si_signo = m;
        ((void (*)(int, siginfo_t *, void *)) h)(m, si, uc);
    } else {
        ((void (*)(int)) h)(m);
    }
}

static int sh_sigaction(int m, const struct mac_sigaction *act, struct mac_sigaction *old) {
    int l = sig_m2l(m);
    if (!l) { errno = EINVAL; return -1; }
    struct sigaction la, lo;
    void *prev_h = mac_handler[l];
    int prev_f = mac_flags[l];
    memset(&la, 0, sizeof(la));
    if (act) {
        uintptr_t h = (uintptr_t) act->handler;
        int f = act->flags, lf = 0;
        if (f & 0x1) lf |= SA_ONSTACK;
        if (f & 0x2) lf |= SA_RESTART;
        if (f & 0x4) lf |= SA_RESETHAND;
        if (f & 0x8) lf |= SA_NOCLDSTOP;
        if (f & 0x10) lf |= SA_NODEFER;
        if (f & 0x20) lf |= SA_NOCLDWAIT;
        set_m2l(act->mask, &la.sa_mask);
        if (h == 0 || h == 1 || h == 5) {
            la.sa_handler = h == 0 ? SIG_DFL : SIG_IGN;
            la.sa_flags = lf;
        } else {
            la.sa_sigaction = tramp;
            la.sa_flags = lf | SA_SIGINFO;
        }
    }
    if (sigaction(l, act ? &la : NULL, &lo) != 0) return -1;
    if (act) {
        uintptr_t h = (uintptr_t) act->handler;
        mac_handler[l] = (h == 0 || h == 1 || h == 5) ? NULL : act->handler;
        mac_flags[l] = act->flags;
    }
    if (old) {
        memset(old, 0, sizeof(*old));
        if ((lo.sa_flags & SA_SIGINFO) && lo.sa_sigaction == tramp) {
            old->handler = prev_h;
            old->flags = prev_f;
        } else {
            old->handler = (void *) lo.sa_handler;
            int f = 0;
            if (lo.sa_flags & SA_ONSTACK) f |= 0x1;
            if (lo.sa_flags & SA_RESTART) f |= 0x2;
            if (lo.sa_flags & SA_RESETHAND) f |= 0x4;
            if (lo.sa_flags & SA_NOCLDSTOP) f |= 0x8;
            if (lo.sa_flags & SA_NODEFER) f |= 0x10;
            if (lo.sa_flags & SA_SIGINFO) f |= 0x40;
            old->flags = f;
        }
        old->mask = set_l2m(&lo.sa_mask);
    }
    return 0;
}
static void *sh_signal(int m, void *h) {
    struct mac_sigaction a = {h, 0, 0x2}, o;
    if (sh_sigaction(m, &a, &o) != 0) return (void *) -1;
    return o.handler;
}
static int sh_raise(int m) { int l = sig_m2l(m); if (!l) { errno = EINVAL; return -1; } return raise(l); }
static int sh_kill(pid_t p, int m) {
    int l = m ? sig_m2l(m) : 0;
    if (m && !l) { errno = EINVAL; return -1; }
    return kill(p, l);
}
static int sh_killpg(pid_t p, int m) { return sh_kill(-p, m); }
static int how_m2l(int h) { return h == 1 ? SIG_BLOCK : h == 2 ? SIG_UNBLOCK : SIG_SETMASK; }
static int sh_sigprocmask(int how, const uint32_t *set, uint32_t *old) {
    sigset_t ls, lo;
    if (set) set_m2l(*set, &ls);
    if (sigprocmask(how_m2l(how), set ? &ls : NULL, &lo) != 0) return -1;
    if (old) *old = set_l2m(&lo);
    return 0;
}
static int sh_pthread_sigmask(int how, const uint32_t *set, uint32_t *old) {
    sigset_t ls, lo;
    if (set) set_m2l(*set, &ls);
    int r = pthread_sigmask(how_m2l(how), set ? &ls : NULL, &lo);
    if (r == 0 && old) *old = set_l2m(&lo);
    return r;
}
static int sh_sigpending(uint32_t *set) { sigset_t l; if (sigpending(&l) != 0) return -1; *set = set_l2m(&l); return 0; }
static int sh_sigsuspend(const uint32_t *set) { sigset_t l; set_m2l(*set, &l); return sigsuspend(&l); }
static int sh_sigwait(const uint32_t *set, int *sig) {
    sigset_t l;
    set_m2l(*set, &l);
    int ls = 0, r = sigwait(&l, &ls);
    if (r == 0) *sig = sig_l2m(ls);
    return r;
}
static int sh_sigemptyset(uint32_t *s) { *s = 0; return 0; }
static int sh_sigfillset(uint32_t *s) { *s = 0xffffffffu; return 0; }
static int sh_sigaddset(uint32_t *s, int m) { if (m < 1 || m > 31) { errno = EINVAL; return -1; } *s |= 1u << (m - 1); return 0; }
static int sh_sigdelset(uint32_t *s, int m) { if (m < 1 || m > 31) { errno = EINVAL; return -1; } *s &= ~(1u << (m - 1)); return 0; }
static int sh_sigismember(const uint32_t *s, int m) { if (m < 1 || m > 31) { errno = EINVAL; return -1; } return (*s >> (m - 1)) & 1; }
static const char *sh_strsignal(int m) { return strsignal(sig_m2l(m)); }
static void sh_psignal(int m, const char *s) { psignal(sig_m2l(m), s); }

static int sh_pselect(int n, fd_set *r, fd_set *w, fd_set *e, const struct timespec *t, const uint32_t *mask) {
    sigset_t l;
    if (mask) set_m2l(*mask, &l);
    return pselect(n, r, w, e, t, mask ? &l : NULL);
}
/* Mac の FD_SET が確かめに呼ぶ。fd_set の並びは Mac と同じ (1024 個) */
static int sh_check_fd_set(int fd, const void *set, int unlimited) { (void) set; return fd >= 0 && (unlimited || fd < 1024); }

/* ------------------------------------------------------------------ プログラムの起動 */

/* /bin/sh など Mac の決まった場所を、Android の場所に直す */
static const char *fix_path(const char *p, char *buf, size_t n) {
    if (!p) return p;
    if (access(p, F_OK) == 0) return p;
    const char *pre[] = {"/bin/", "/usr/bin/", "/sbin/", "/usr/sbin/", NULL};
    for (int i = 0; pre[i]; i++) {
        size_t l = strlen(pre[i]);
        if (strncmp(p, pre[i], l) == 0) {
            snprintf(buf, n, "/system/bin/%s", p + l);
            if (access(buf, X_OK) == 0) return buf;
        }
    }
    return p;
}

static int is_macho(const char *p) {
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    unsigned char h[8];
    ssize_t r = read(fd, h, 8);
    close(fd);
    if (r < 8) return 0;
    uint32_t le = (uint32_t) h[0] | (uint32_t) h[1] << 8 | (uint32_t) h[2] << 16 | (uint32_t) h[3] << 24;
    uint32_t be = (uint32_t) h[0] << 24 | (uint32_t) h[1] << 16 | (uint32_t) h[2] << 8 | h[3];
    uint32_t n = (uint32_t) h[4] << 24 | (uint32_t) h[5] << 16 | (uint32_t) h[6] << 8 | h[7];
    return le == 0xfeedfacfu || ((be == 0xcafebabeu || be == 0xcafebabfu) && n > 0 && n < 20);
}

/* PATH から探す (search のとき) */
static const char *find_prog(const char *f, char *buf, size_t n) {
    if (strchr(f, '/')) return f;
    const char *path = getenv("PATH");
    if (!path) path = "/system/bin:/system/xbin";
    while (*path) {
        const char *c = strchr(path, ':');
        size_t l = c ? (size_t) (c - path) : strlen(path);
        snprintf(buf, n, "%.*s/%s", (int) l, path, f);
        if (access(buf, X_OK) == 0) return buf;
        if (!c) break;
        path = c + 1;
    }
    return f;
}

/* exec の本体: Mac のプログラムなら、このローダー (/proc/self/exe) で動かす */
static int do_exec(const char *path, char *const argv[], char *const envp[], int search) {
    char b1[4096], b2[4096];
    const char *p = search ? find_prog(path, b1, sizeof(b1)) : path;
    p = fix_path(p, b2, sizeof(b2));
    if (is_macho(p)) {
        int n = 0;
        while (argv && argv[n]) n++;
        char **a = calloc((size_t) n + 3, sizeof(char *));
        char self[4096];
        ssize_t sl = readlink("/proc/self/exe", self, sizeof(self) - 1);
        if (!a || sl <= 0) { errno = ENOEXEC; return -1; }
        self[sl] = 0;
        a[0] = self;
        a[1] = (char *) p;
        for (int i = 1; i < n; i++) a[i + 1] = argv[i];
        execve(self, a, envp ? envp : environ);
        free(a);
        return -1;
    }
    return execve(p, argv, envp ? envp : environ);
}
static int sh_execve(const char *p, char *const a[], char *const e[]) { return do_exec(p, a, e, 0); }
static int sh_execv(const char *p, char *const a[]) { return do_exec(p, a, NULL, 0); }
static int sh_execvp(const char *p, char *const a[]) { return do_exec(p, a, NULL, 1); }
static int sh_execvP(const char *p, const char *sp, char *const a[]) { (void) sp; return do_exec(p, a, NULL, 1); }
static char **va_args(const char *first, va_list ap, char ***envp) {
    size_t n = 1, cap = 16;
    char **a = malloc(cap * sizeof(char *));
    a[0] = (char *) first;
    for (;;) {
        char *x = va_arg(ap, char *);
        if (n + 1 >= cap) { cap *= 2; a = realloc(a, cap * sizeof(char *)); }
        a[n++] = x;
        if (!x) break;
    }
    if (envp) *envp = va_arg(ap, char **);
    return a;
}
static int sh_execl(const char *p, const char *a0, ...) {
    va_list ap; va_start(ap, a0); VA_MAC(ap);
    char **a = va_args(a0, ap, NULL); va_end(ap);
    int r = do_exec(p, a, NULL, 0); free(a); return r;
}
static int sh_execlp(const char *p, const char *a0, ...) {
    va_list ap; va_start(ap, a0); VA_MAC(ap);
    char **a = va_args(a0, ap, NULL); va_end(ap);
    int r = do_exec(p, a, NULL, 1); free(a); return r;
}
static int sh_execle(const char *p, const char *a0, ...) {
    va_list ap; va_start(ap, a0); VA_MAC(ap);
    char **e; char **a = va_args(a0, ap, &e); va_end(ap);
    int r = do_exec(p, a, e, 0); free(a); return r;
}

/* posix_spawn: Mac の目印 (posix_spawnattr_t・posix_spawn_file_actions_t) は、中身を指すポインタ 1 つ */
struct sp_attr { short flags; uint32_t mask, def; pid_t pgroup; };
struct sp_act { int kind; int fd, fd2, oflag; mode_t mode; char *path; };
struct sp_fa { int n, cap; struct sp_act *a; };

static int sh_spa_init(struct sp_attr **a) { *a = calloc(1, sizeof(**a)); return *a ? 0 : ENOMEM; }
static int sh_spa_destroy(struct sp_attr **a) { free(*a); *a = NULL; return 0; }
static int sh_spa_setflags(struct sp_attr **a, short f) { (*a)->flags = f; return 0; }
static int sh_spa_getflags(struct sp_attr **a, short *f) { *f = (*a)->flags; return 0; }
static int sh_spa_setsigmask(struct sp_attr **a, const uint32_t *m) { (*a)->mask = *m; return 0; }
static int sh_spa_getsigmask(struct sp_attr **a, uint32_t *m) { *m = (*a)->mask; return 0; }
static int sh_spa_setsigdefault(struct sp_attr **a, const uint32_t *m) { (*a)->def = *m; return 0; }
static int sh_spa_getsigdefault(struct sp_attr **a, uint32_t *m) { *m = (*a)->def; return 0; }
static int sh_spa_setpgroup(struct sp_attr **a, pid_t p) { (*a)->pgroup = p; return 0; }
static int sh_spa_getpgroup(struct sp_attr **a, pid_t *p) { *p = (*a)->pgroup; return 0; }
static int sh_spa_ignore(void) { return 0; }

static int sh_spfa_init(struct sp_fa **f) { *f = calloc(1, sizeof(**f)); return *f ? 0 : ENOMEM; }
static int sh_spfa_destroy(struct sp_fa **f) {
    if (*f) {
        for (int i = 0; i < (*f)->n; i++) free((*f)->a[i].path);
        free((*f)->a);
        free(*f);
    }
    *f = NULL;
    return 0;
}
static struct sp_act *fa_add(struct sp_fa *f, int kind) {
    if (f->n == f->cap) {
        f->cap = f->cap ? f->cap * 2 : 8;
        f->a = realloc(f->a, sizeof(struct sp_act) * (size_t) f->cap);
    }
    struct sp_act *x = &f->a[f->n++];
    memset(x, 0, sizeof(*x));
    x->kind = kind;
    return x;
}
static int sh_spfa_addopen(struct sp_fa **f, int fd, const char *p, int of, mode_t m) {
    struct sp_act *x = fa_add(*f, 1);
    x->fd = fd; x->path = strdup(p); x->oflag = machorun_oflags(of); x->mode = m;
    return 0;
}
static int sh_spfa_addclose(struct sp_fa **f, int fd) { fa_add(*f, 2)->fd = fd; return 0; }
static int sh_spfa_adddup2(struct sp_fa **f, int fd, int fd2) { struct sp_act *x = fa_add(*f, 3); x->fd = fd; x->fd2 = fd2; return 0; }
static int sh_spfa_addinherit(struct sp_fa **f, int fd) { fa_add(*f, 4)->fd = fd; return 0; }
static int sh_spfa_addchdir(struct sp_fa **f, const char *p) { fa_add(*f, 5)->path = strdup(p); return 0; }
static int sh_spfa_addfchdir(struct sp_fa **f, int fd) { fa_add(*f, 6)->fd = fd; return 0; }

static int spawn(pid_t *pid, const char *path, struct sp_fa **fa, struct sp_attr **at, char *const argv[],
                 char *const envp[], int search) {
    int pp[2];
    if (pipe2(pp, O_CLOEXEC) != 0) return errno;
    pid_t c = fork();
    if (c < 0) {
        int e = errno;
        close(pp[0]); close(pp[1]);
        return e;
    }
    if (c == 0) {
        struct sp_attr *a = at ? *at : NULL;
        struct sp_fa *f = fa ? *fa : NULL;
        if (a) {
            if (a->flags & 0x2) setpgid(0, a->pgroup);
            if (a->flags & 0x4) for (int s = 1; s < 32; s++) if ((a->def >> (s - 1)) & 1) { int l = sig_m2l(s); if (l) signal(l, SIG_DFL); }
            if (a->flags & 0x8) { sigset_t l; set_m2l(a->mask, &l); sigprocmask(SIG_SETMASK, &l, NULL); }
            if (a->flags & 0x1) { if (setgid(getgid()) != 0 || setuid(getuid()) != 0) _exit(127); }
            if (a->flags & 0x4000) {
                /* 目印で触る fd 以外は、閉じる */
                for (int fd = 3; fd < 1024; fd++) {
                    int keep = fd == pp[1];
                    for (int i = 0; f && i < f->n; i++) if (f->a[i].kind == 4 && f->a[i].fd == fd) keep = 1;
                    if (!keep) fcntl(fd, F_SETFD, FD_CLOEXEC);
                }
            }
        }
        for (int i = 0; f && i < f->n; i++) {
            struct sp_act *x = &f->a[i];
            int ok = 0;
            switch (x->kind) {
                case 1: {
                    int fd = open(x->path, x->oflag, x->mode);
                    if (fd >= 0 && fd != x->fd) { ok = dup2(fd, x->fd) >= 0 ? 0 : -1; close(fd); }
                    else ok = fd >= 0 ? 0 : -1;
                    break;
                }
                case 2: close(x->fd); break;
                case 3: ok = x->fd == x->fd2 ? fcntl(x->fd, F_SETFD, 0) : (dup2(x->fd, x->fd2) >= 0 ? 0 : -1); break;
                case 4: ok = fcntl(x->fd, F_SETFD, 0); break;
                case 5: ok = chdir(x->path); break;
                case 6: ok = fchdir(x->fd); break;
            }
            if (ok != 0) { int e = errno; ssize_t r = write(pp[1], &e, sizeof(e)); (void) r; _exit(127); }
        }
        do_exec(path, argv, envp, search);
        int e = errno;
        ssize_t r = write(pp[1], &e, sizeof(e));
        (void) r;
        _exit(127);
    }
    close(pp[1]);
    int e = 0;
    ssize_t r = read(pp[0], &e, sizeof(e));
    close(pp[0]);
    if (r == (ssize_t) sizeof(e) && e) {
        waitpid(c, NULL, 0);
        return e;
    }
    if (pid) *pid = c;
    return 0;
}
static int sh_posix_spawn(pid_t *p, const char *path, struct sp_fa **f, struct sp_attr **a, char *const av[], char *const ev[]) {
    return spawn(p, path, f, a, av, ev, 0);
}
static int sh_posix_spawnp(pid_t *p, const char *path, struct sp_fa **f, struct sp_attr **a, char *const av[], char *const ev[]) {
    return spawn(p, path, f, a, av, ev, 1);
}
static int sh_system(const char *c) { return system(c); }

/* ------------------------------------------------------------------ err・warn (BSD) */

static void vmsg(int with_err, int e, const char *fmt, va_list ap) {
    fflush(stdout);
    fprintf(stderr, "%s: ", machorun_progname());
    if (fmt) vfprintf(stderr, fmt, ap);
    if (with_err) fprintf(stderr, "%s%s", fmt ? ": " : "", strerror(e));
    fprintf(stderr, "\n");
}
static void sh_err(int ev, const char *fmt, ...) { int e = errno; va_list ap; va_start(ap, fmt); VA_MAC(ap); vmsg(1, e, fmt, ap); va_end(ap); exit(ev); }
static void sh_errx(int ev, const char *fmt, ...) { va_list ap; va_start(ap, fmt); VA_MAC(ap); vmsg(0, 0, fmt, ap); va_end(ap); exit(ev); }
static void sh_errc(int ev, int code, const char *fmt, ...) { va_list ap; va_start(ap, fmt); VA_MAC(ap); vmsg(1, code, fmt, ap); va_end(ap); exit(ev); }
static void sh_warn(const char *fmt, ...) { int e = errno; va_list ap; va_start(ap, fmt); VA_MAC(ap); vmsg(1, e, fmt, ap); va_end(ap); }
static void sh_warnx(const char *fmt, ...) { va_list ap; va_start(ap, fmt); VA_MAC(ap); vmsg(0, 0, fmt, ap); va_end(ap); }
static void sh_warnc(int code, const char *fmt, ...) { va_list ap; va_start(ap, fmt); VA_MAC(ap); vmsg(1, code, fmt, ap); va_end(ap); }
static void sh_verr(int ev, const char *fmt, void *m) { int e = errno; va_list ap; va_from_mac(&ap, m); vmsg(1, e, fmt, ap); exit(ev); }
static void sh_verrx(int ev, const char *fmt, void *m) { va_list ap; va_from_mac(&ap, m); vmsg(0, 0, fmt, ap); exit(ev); }
static void sh_vwarn(const char *fmt, void *m) { int e = errno; va_list ap; va_from_mac(&ap, m); vmsg(1, e, fmt, ap); }
static void sh_vwarnx(const char *fmt, void *m) { va_list ap; va_from_mac(&ap, m); vmsg(0, 0, fmt, ap); }

/* ------------------------------------------------------------------ 形の違うもの */

/* getrlimit の番号 (Mac → Linux) と「限りなし」の値 */
static int res_m2l(int r) {
    static const int t[9] = {RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_DATA, RLIMIT_STACK, RLIMIT_CORE, RLIMIT_AS,
                             RLIMIT_MEMLOCK, RLIMIT_NPROC, RLIMIT_NOFILE};
    return r >= 0 && r < 9 ? t[r] : -1;
}
#define MAC_RLIM_INF 0x7fffffffffffffffULL
static int sh_getrlimit(int r, uint64_t *v) {
    struct rlimit l;
    int lr = res_m2l(r);
    if (lr < 0) { errno = EINVAL; return -1; }
    if (getrlimit(lr, &l) != 0) return -1;
    v[0] = l.rlim_cur == RLIM_INFINITY ? MAC_RLIM_INF : l.rlim_cur;
    v[1] = l.rlim_max == RLIM_INFINITY ? MAC_RLIM_INF : l.rlim_max;
    return 0;
}
static int sh_setrlimit(int r, const uint64_t *v) {
    struct rlimit l;
    int lr = res_m2l(r);
    if (lr < 0) { errno = EINVAL; return -1; }
    l.rlim_cur = v[0] >= MAC_RLIM_INF ? RLIM_INFINITY : v[0];
    l.rlim_max = v[1] >= MAC_RLIM_INF ? RLIM_INFINITY : v[1];
    return setrlimit(lr, &l);
}

/* uname: Mac の形 (256 文字ずつ 5 つ)。Mac のプログラムから見て「Darwin」と答える */
struct mac_utsname { char sysname[256], nodename[256], release[256], version[256], machine[256]; };
static int sh_uname(struct mac_utsname *u) {
    struct utsname l;
    if (uname(&l) != 0) return -1;
    memset(u, 0, sizeof(*u));
    snprintf(u->sysname, 256, "Darwin");
    snprintf(u->nodename, 256, "%s", l.nodename);
    snprintf(u->release, 256, "24.0.0");
    snprintf(u->version, 256, "Bionic Runner machorun (Android / Linux %s)", l.release);
    snprintf(u->machine, 256, "arm64");
    return 0;
}

/* struct passwd (Mac の形) */
struct mac_passwd {
    char *pw_name, *pw_passwd;
    uint32_t pw_uid, pw_gid;
    long pw_change;
    char *pw_class, *pw_gecos, *pw_dir, *pw_shell;
    long pw_expire;
};
static struct mac_passwd mpw;
static struct mac_passwd *conv_pw(struct passwd *p) {
    if (!p) return NULL;
    memset(&mpw, 0, sizeof(mpw));
    mpw.pw_name = p->pw_name;
    mpw.pw_passwd = p->pw_passwd ? p->pw_passwd : "*";
    mpw.pw_uid = p->pw_uid;
    mpw.pw_gid = p->pw_gid;
    mpw.pw_class = "";
    mpw.pw_gecos = p->pw_gecos ? p->pw_gecos : "";
    mpw.pw_dir = getenv("HOME") ? getenv("HOME") : p->pw_dir;
    mpw.pw_shell = p->pw_shell;
    return &mpw;
}
static struct mac_passwd *sh_getpwuid(uid_t u) { return conv_pw(getpwuid(u)); }
static struct mac_passwd *sh_getpwnam(const char *n) { return conv_pw(getpwnam(n)); }

/* localeconv (Mac の並び) */
struct mac_lconv {
    char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point,
        *mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign;
    char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space, p_sign_posn,
        n_sign_posn, int_p_cs_precedes, int_n_cs_precedes, int_p_sep_by_space, int_n_sep_by_space, int_p_sign_posn,
        int_n_sign_posn;
};
static struct mac_lconv mlc;
static struct mac_lconv *sh_localeconv(void) {
    struct lconv *l = localeconv();
    mlc.decimal_point = l->decimal_point; mlc.thousands_sep = l->thousands_sep; mlc.grouping = l->grouping;
    mlc.int_curr_symbol = l->int_curr_symbol; mlc.currency_symbol = l->currency_symbol;
    mlc.mon_decimal_point = l->mon_decimal_point; mlc.mon_thousands_sep = l->mon_thousands_sep;
    mlc.mon_grouping = l->mon_grouping; mlc.positive_sign = l->positive_sign; mlc.negative_sign = l->negative_sign;
    mlc.int_frac_digits = l->int_frac_digits; mlc.frac_digits = l->frac_digits; mlc.p_cs_precedes = l->p_cs_precedes;
    mlc.p_sep_by_space = l->p_sep_by_space; mlc.n_cs_precedes = l->n_cs_precedes; mlc.n_sep_by_space = l->n_sep_by_space;
    mlc.p_sign_posn = l->p_sign_posn; mlc.n_sign_posn = l->n_sign_posn;
    mlc.int_p_cs_precedes = l->int_p_cs_precedes; mlc.int_n_cs_precedes = l->int_n_cs_precedes;
    mlc.int_p_sep_by_space = l->int_p_sep_by_space; mlc.int_n_sep_by_space = l->int_n_sep_by_space;
    mlc.int_p_sign_posn = l->int_p_sign_posn; mlc.int_n_sign_posn = l->int_n_sign_posn;
    return &mlc;
}

static int sh_getloadavg(double *v, int n) {
    FILE *f = fopen("/proc/loadavg", "r");
    if (!f) return -1;
    double a[3] = {0, 0, 0};
    int r = fscanf(f, "%lf %lf %lf", &a[0], &a[1], &a[2]);
    fclose(f);
    if (r < 1) return -1;
    if (n > 3) n = 3;
    for (int i = 0; i < n; i++) v[i] = a[i];
    return n;
}

/* BSD にだけあるもの */
static char *sh_strnstr(const char *s, const char *f, size_t n) {
    size_t l = strlen(f);
    if (!l) return (char *) s;
    for (size_t i = 0; i + l <= n && s[i]; i++) if (strncmp(s + i, f, l) == 0) return (char *) s + i;
    return NULL;
}
static int sh_fls(int v) { return v ? 32 - __builtin_clz((unsigned) v) : 0; }
static int sh_flsl(long v) { return v ? 64 - __builtin_clzl((unsigned long) v) : 0; }

/* ------------------------------------------------------------------ 名前の表 */

#define F(n) {"_" #n, (void *) n}
#define S(n, f) {n, (void *) f}
static const struct { const char *name; void *addr; } px[] = {
    S("_sigaction", sh_sigaction), S("_signal", sh_signal), S("_raise", sh_raise), S("_kill", sh_kill),
    S("_killpg", sh_killpg), S("_sigprocmask", sh_sigprocmask), S("_pthread_sigmask", sh_pthread_sigmask),
    S("_sigpending", sh_sigpending), S("_sigsuspend", sh_sigsuspend), S("_sigwait", sh_sigwait),
    S("_sigemptyset", sh_sigemptyset), S("_sigfillset", sh_sigfillset), S("_sigaddset", sh_sigaddset),
    S("_sigdelset", sh_sigdelset), S("_sigismember", sh_sigismember), S("_strsignal", sh_strsignal),
    S("_psignal", sh_psignal), S("_pselect", sh_pselect), S("___darwin_check_fd_set_overflow", sh_check_fd_set),
    F(select), F(poll),
    S("_execve", sh_execve), S("_execv", sh_execv), S("_execvp", sh_execvp), S("_execvP", sh_execvP),
    S("_execl", sh_execl), S("_execlp", sh_execlp), S("_execle", sh_execle), S("_system", sh_system),
    S("_posix_spawn", sh_posix_spawn), S("_posix_spawnp", sh_posix_spawnp),
    S("_posix_spawnattr_init", sh_spa_init), S("_posix_spawnattr_destroy", sh_spa_destroy),
    S("_posix_spawnattr_setflags", sh_spa_setflags), S("_posix_spawnattr_getflags", sh_spa_getflags),
    S("_posix_spawnattr_setsigmask", sh_spa_setsigmask), S("_posix_spawnattr_getsigmask", sh_spa_getsigmask),
    S("_posix_spawnattr_setsigdefault", sh_spa_setsigdefault), S("_posix_spawnattr_getsigdefault", sh_spa_getsigdefault),
    S("_posix_spawnattr_setpgroup", sh_spa_setpgroup), S("_posix_spawnattr_getpgroup", sh_spa_getpgroup),
    S("_posix_spawnattr_setbinpref_np", sh_spa_ignore), S("_posix_spawnattr_setqos_class_np", sh_spa_ignore),
    S("_posix_spawn_file_actions_init", sh_spfa_init), S("_posix_spawn_file_actions_destroy", sh_spfa_destroy),
    S("_posix_spawn_file_actions_addopen", sh_spfa_addopen), S("_posix_spawn_file_actions_addclose", sh_spfa_addclose),
    S("_posix_spawn_file_actions_adddup2", sh_spfa_adddup2),
    S("_posix_spawn_file_actions_addinherit_np", sh_spfa_addinherit),
    S("_posix_spawn_file_actions_addchdir_np", sh_spfa_addchdir),
    S("_posix_spawn_file_actions_addfchdir_np", sh_spfa_addfchdir),
    S("_err", sh_err), S("_errx", sh_errx), S("_errc", sh_errc), S("_warn", sh_warn), S("_warnx", sh_warnx),
    S("_warnc", sh_warnc), S("_verr", sh_verr), S("_verrx", sh_verrx), S("_vwarn", sh_vwarn), S("_vwarnx", sh_vwarnx),
    S("_getrlimit", sh_getrlimit), S("_setrlimit", sh_setrlimit), S("_uname", sh_uname),
    S("_getpwuid", sh_getpwuid), S("_getpwnam", sh_getpwnam), S("_localeconv", sh_localeconv),
    S("_getloadavg", sh_getloadavg), F(utime), F(utimes), F(wmemchr), F(wmemcpy), F(wmemset), F(wmemcmp),
    F(wmemmove), F(wcschr), F(wcscmp), F(wcsncmp), F(wcsrchr), F(wcsstr), F(wcstol), F(wcstod), F(wcrtomb), F(mbrtowc),
    F(iswspace), F(iswalpha), F(iswdigit), F(iswalnum), F(iswupper), F(iswlower), F(iswprint), F(iswpunct),
    F(towupper), F(towlower), F(wcwidth), F(setsid), F(setpgid), F(getpgrp), F(getpgid), F(tcgetpgrp), F(tcsetpgrp),
    F(getrusage), F(times), F(mkstemp), F(mkdtemp), F(mkstemps), F(nice), F(getlogin), F(getgroups),
    F(chroot), F(sync), F(lchown), F(fchown), F(fchmodat), F(fchownat), F(renameat), F(linkat), F(symlinkat),
    F(readlinkat), F(socketpair), F(getsid), F(getpriority), F(setpriority), F(clock_getres), F(strtok_r),
    S("_strnstr", sh_strnstr), F(ffs), F(ffsl), F(ffsll), S("_fls", sh_fls), S("_flsl", sh_flsl), S("_flsll", sh_flsl),
    F(posix_openpt), F(grantpt), F(unlockpt), F(ptsname),
};

void *posix_lookup(const char *name, int *found) {
    for (size_t i = 0; i < sizeof(px) / sizeof(px[0]); i++) {
        if (strcmp(px[i].name, name) == 0) {
            *found = 1;
            return px[i].addr;
        }
    }
    *found = 0;
    return NULL;
}
