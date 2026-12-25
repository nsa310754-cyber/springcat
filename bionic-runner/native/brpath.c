/*
 * brpath: プログラムからも /root と /opt を使えるようにする補助ライブラリ (LD_PRELOAD で読み込ませる)。
 *
 * Android には /root と /opt が無い (あっても root でしか見られない)。エクスプローラーの一番上に見せている
 * /root (= アプリの作業領域, HOME) と /opt (= files/opt) と同じものを、コマンドプロンプトで動かす
 * プログラム (Android 用 = bionic、glibc 用、Box64) からも使えるよう、ファイルを扱う libc の関数で
 * 場所を書き換えてから本物を呼ぶ:
 *   /root, /root/…  → $BR_ROOT_DIR, $BR_ROOT_DIR/…
 *   /opt,  /opt/…   → $BR_OPT_DIR,  $BR_OPT_DIR/…
 * 逆に getcwd は、本当の場所を /root/… や /opt/… に直して返す (pwd が Linux らしく見えるように)。
 *
 * QEMU (ほかの CPU 用のプログラム) は、中のプログラムのシステムコールを libc を通さずに出すので、ここでは
 * 書き換えられない。代わりに QEMU の -L (場所の前に付ける場所) に $BR_EMU_ROOT (中に root・opt の
 * リンクがある) を渡す。QEMU は「$BR_EMU_ROOT/場所 があるか」を access で確かめてから使うので、
 * まだ無いファイル (これから作るもの) でも「ある」と答えて、リンクの先に作らせる。
 *
 * libc にはつながない (DT_NEEDED なし) ので、Android の bionic でも glibc でも musl でも読み込める。
 * 本物の関数は dlsym(RTLD_NEXT) で探す。環境変数が無ければ何もしない。
 */
#include <stddef.h>
#include <stdarg.h>

typedef long L;

extern void *dlsym(void *handle, const char *name);
extern char *getenv(const char *name);
/* bionic だけにある関数 (どの libc の中かを見分けるため) */
extern int *__errno(void) __attribute__((weak));
extern int *__errno_location(void) __attribute__((weak));

#define MAXP 4096

static char root_dir[MAXP], opt_dir[MAXP], emu_root[MAXP];
static size_t root_len, opt_len, emu_len;

static size_t slen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static void scpy(char *d, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) d[i] = s[i];
    d[n] = 0;
}

static size_t take(char *dst, const char *name) {
    const char *v = getenv(name);
    if (!v || v[0] != '/') return 0;
    size_t n = slen(v);
    while (n > 1 && v[n - 1] == '/') n--;
    if (n >= MAXP / 2) return 0;
    scpy(dst, v, n);
    return n;
}

static int ready;

static void brpath_load(void) {
    root_len = take(root_dir, "BR_ROOT_DIR");
    opt_len = take(opt_dir, "BR_OPT_DIR");
    emu_len = take(emu_root, "BR_EMU_ROOT");
}

/* 読み込まれたとき。libc の準備より先に呼ばれて環境変数が読めないこともあるので、最初の呼び出しでもう 1 回読む */
__attribute__((constructor)) static void brpath_init(void) {
    brpath_load();
}

static void once(void) {
    if (!ready) {
        ready = 1;
        if (!root_len && !opt_len && !emu_len) brpath_load();
    }
}

static void *next(const char *name) {
#if defined(__LP64__)
    void *rtld_next = (void *) -1L;
#else
    /* bionic の 32bit だけ RTLD_NEXT の値が違う */
    void *rtld_next = __errno ? (void *) 0xfffffffeUL : (void *) -1L;
#endif
    return dlsym(rtld_next, name);
}

/* p が prefix そのものか、prefix/… なら、残りの部分 (先頭の / を含む。そのものなら "") を返す */
static const char *under(const char *p, const char *prefix, size_t n) {
    for (size_t i = 0; i < n; i++) if (p[i] != prefix[i]) return NULL;
    if (p[n] == 0 || p[n] == '/') return p + n;
    return NULL;
}

/* /root/… と /opt/… を本当の場所に直す。直したら buf を、そうでなければ p を返す */
static const char *map(const char *p, char *buf) {
    once();
    if (!p || p[0] != '/') return p;
    const char *rest;
    const char *base = NULL;
    size_t blen = 0;
    if (root_len && (rest = under(p, "/root", 5))) { base = root_dir; blen = root_len; }
    else if (opt_len && (rest = under(p, "/opt", 4))) { base = opt_dir; blen = opt_len; }
    else return p;
    size_t r = slen(rest);
    if (blen + r >= MAXP) return p;
    scpy(buf, base, blen);
    scpy(buf + blen, rest, r);
    return buf;
}

/* QEMU の -L 用: $BR_EMU_ROOT/root/… と $BR_EMU_ROOT/opt/… は「ある」ことにする */
static int emu_virtual(const char *p) {
    once();
    if (!emu_len || !p) return 0;
    const char *rest = under(p, emu_root, emu_len);
    if (!rest || !rest[0]) return 0;
    return (root_len && under(rest, "/root", 5)) || (opt_len && under(rest, "/opt", 4));
}

/* 引数を 6 個 (整数・ポインタ) まで、そのままの位置で渡し直す */
typedef L (*fn6)(L, L, L, L, L, L);

#define NEXT(name) static fn6 real; if (!real) real = (fn6) next(#name); if (!real) return -1

/* 1 番目が場所の関数 */
#define P1(name) \
    L name(const char *p, L b, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        return real((L) map(p, buf), b, c, d, e, f); \
    }
/* 2 番目が場所の関数 (…at の形など) */
#define P2(name) \
    L name(L a, const char *p, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        return real(a, (L) map(p, buf), c, d, e, f); \
    }
/* 3 番目が場所の関数 */
#define P3(name) \
    L name(L a, L b, const char *p, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        return real(a, b, (L) map(p, buf), d, e, f); \
    }
/* 1 番目と 2 番目が場所の関数 (rename・link) */
#define P12(name) \
    L name(const char *p, const char *q, L c, L d, L e, L f) { \
        char b1[MAXP], b2[MAXP]; NEXT(name); \
        return real((L) map(p, b1), (L) map(q, b2), c, d, e, f); \
    }
/* 2 番目と 4 番目が場所の関数 (renameat・linkat) */
#define P24(name) \
    L name(L a, const char *p, L c, const char *q, L e, L f) { \
        char b1[MAXP], b2[MAXP]; NEXT(name); \
        return real(a, (L) map(p, b1), c, (L) map(q, b2), e, f); \
    }

/* 開く・作る */
P1(open) P1(open64) P1(__open_2) P1(creat) P1(creat64)
P2(openat) P2(openat64) P2(__openat_2)
P1(fopen) P1(fopen64) P1(freopen) P1(freopen64) P1(opendir) P1(scandir) P1(scandir64)
P1(dlopen) P1(android_dlopen_ext)
P1(truncate) P1(truncate64) P1(mkfifo) P1(mknod) P2(mkfifoat) P2(mknodat)
/* 調べる */
P1(stat) P1(stat64) P1(lstat) P1(lstat64) P2(fstatat) P2(fstatat64) P2(statx)
P2(__xstat) P2(__xstat64) P2(__lxstat) P2(__lxstat64) P3(__fxstatat) P3(__fxstatat64)
P1(statfs) P1(statfs64) P1(statvfs) P1(statvfs64)
P1(euidaccess) P1(eaccess)
P1(readlink) P2(readlinkat) P1(realpath) P1(__realpath_chk)
P1(getxattr) P1(lgetxattr) P1(setxattr) P1(lsetxattr) P1(listxattr) P1(llistxattr)
P1(removexattr) P1(lremovexattr)
/* 変える */
P1(mkdir) P2(mkdirat) P1(rmdir) P1(unlink) P2(unlinkat) P1(remove)
P1(chmod) P2(fchmodat) P1(chown) P1(lchown) P2(fchownat)
P1(utime) P1(utimes) P1(lutimes) P2(utimensat) P2(futimesat)
P12(rename) P24(renameat) P24(renameat2) P12(link) P24(linkat)
/* 場所を移る・動かす */
P1(chdir) P1(execve) P1(execv) P1(execvp) P1(execvpe) P2(posix_spawn) P2(posix_spawnp)

/* symlink は、リンクの中身 (1 番目) はそのまま書き、リンクを作る場所だけ直す */
L symlink(const char *target, const char *p, L c, L d, L e, L f) {
    char buf[MAXP]; NEXT(symlink);
    return real((L) target, (L) map(p, buf), c, d, e, f);
}
L symlinkat(const char *target, L fd, const char *p, L d, L e, L f) {
    char buf[MAXP]; NEXT(symlinkat);
    return real((L) target, fd, (L) map(p, buf), d, e, f);
}

/* access は、QEMU の -L の確かめ方 (F_OK = 0) にも答える */
L access(const char *p, L mode, L c, L d, L e, L f) {
    char buf[MAXP]; NEXT(access);
    if (mode == 0 && emu_virtual(p)) return 0;
    return real((L) map(p, buf), mode, c, d, e, f);
}
L faccessat(L fd, const char *p, L mode, L d, L e, L f) {
    char buf[MAXP]; NEXT(faccessat);
    if (mode == 0 && emu_virtual(p)) return 0;
    return real(fd, (L) map(p, buf), mode, d, e, f);
}

/* getcwd: 本当の場所を /root/… や /opt/… に直す (直した形は必ず短いので、同じ場所に書ける) */
static void unmap_inplace(char *s) {
    once();
    const char *rest = NULL;
    const char *virt = NULL;
    if (root_len && (rest = under(s, root_dir, root_len))) virt = "/root";
    else if (opt_len && (rest = under(s, opt_dir, opt_len))) virt = "/opt";
    if (!virt) return;
    size_t v = slen(virt), r = slen(rest);
    char tmp[MAXP];
    if (v + r >= MAXP) return;
    scpy(tmp, virt, v);
    scpy(tmp + v, rest, r);
    scpy(s, tmp, v + r);
}

char *getcwd(char *buf, size_t size) {
    static char *(*real)(char *, size_t);
    if (!real) real = (char *(*)(char *, size_t)) next("getcwd");
    if (!real) return NULL;
    char *r = real(buf, size);
    if (r) unmap_inplace(r);
    return r;
}

char *get_current_dir_name(void) {
    static char *(*real)(void);
    if (!real) real = (char *(*)(void)) next("get_current_dir_name");
    if (!real) return NULL;
    char *r = real();
    if (r) unmap_inplace(r);
    return r;
}
