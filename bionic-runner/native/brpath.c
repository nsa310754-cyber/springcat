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
 * Mac のフォルダ (BR_MAC_DIR = 作業領域の Mac フォルダ。Mac のプログラム (machorun) のため):
 *   /Applications・/Library・/System・/Users・/Volumes (と、その中)  → $BR_MAC_DIR/…
 * Android と Linux には、この名前 (大文字で始まる) のものは無いので、ほかのプログラムには影響しない。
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

static char root_dir[MAXP], opt_dir[MAXP], emu_root[MAXP], fhs_dir[MAXP], mac_dir[MAXP], pseudo_dir[MAXP];
static size_t root_len, opt_len, emu_len, fhs_len, mac_len, pseudo_len;
/* 擬似 root を、/root/Androidsysfile の中だけでなく、すべての場所 (/system など) に効かせるか (擬似 root の sudo) */
static int pseudo_all;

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
    fhs_len = take(fhs_dir, "BR_FHS_DIR");
    mac_len = take(mac_dir, "BR_MAC_DIR");
    pseudo_len = take(pseudo_dir, "BR_PSEUDO_DIR");
    const char *pa = getenv("BR_PSEUDO_ALL");
    pseudo_all = pseudo_len && pa && pa[0] == '1';
}

/* 読み込まれたとき。libc の準備より先に呼ばれて環境変数が読めないこともあるので、最初の呼び出しでもう 1 回読む */
__attribute__((constructor)) static void brpath_init(void) {
    brpath_load();
}

extern char **environ;

/*
 * 最初に使うときに、まだ環境変数を読めていなければ読む。libc の準備 (environ を作る) より前に
 * 呼ばれたときは読めないので、読めるようになるまで「済み」にしない (前は 1 回目で済みにしていたため、
 * bionic で libc の準備中にファイルの関数が呼ばれると、ずっと何もしないままになることがあった)
 */
static void once(void) {
    if (ready) return;
    if (!environ || !environ[0]) return;
    ready = 1;
    if (!root_len && !opt_len && !emu_len && !fhs_len && !mac_len && !pseudo_len) brpath_load();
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

/*
 * 追加機能「Linux のフォルダ一式」(BR_FHS_DIR) で足す、Linux の一番上のフォルダ。
 * Android に本物があれば (/etc/hosts・/bin/sh など) 本物を、無ければ BR_FHS_DIR の中のものを使う (重ね合わせ)
 */
static const char *const FHS[] = {"bin", "boot", "etc", "home", "lib", "lib32", "lib64", "libx32", "media", "mnt",
                                  "run", "sbin", "srv", "tmp", "usr", "var", NULL};

/* p が /<FHS の名前> か /<FHS の名前>/… なら 1 */
static int fhs_name(const char *p) {
    if (!fhs_len || !p || p[0] != '/') return 0;
    for (int i = 0; FHS[i]; i++) {
        const char *n = FHS[i];
        size_t k = slen(n);
        size_t j = 0;
        while (j < k && p[1 + j] == n[j]) j++;
        if (j == k && (p[1 + k] == 0 || p[1 + k] == '/')) return 1;
    }
    return 0;
}

/* Mac の一番上のフォルダ */
static const char *const MAC[] = {"Applications", "Library", "System", "Users", "Volumes", NULL};

/* p が /<Mac の名前> か /<Mac の名前>/… なら 1 */
static int mac_name(const char *p) {
    if (!mac_len || !p || p[0] != '/') return 0;
    for (int i = 0; MAC[i]; i++) {
        const char *n = MAC[i];
        size_t k = slen(n);
        size_t j = 0;
        while (j < k && p[1 + j] == n[j]) j++;
        if (j == k && (p[1 + k] == 0 || p[1 + k] == '/')) return 1;
    }
    return 0;
}

/*
 * スレッドごとの印「いま real_access の中」。
 * libc の access は中で faccessat を呼ぶことがあり (bionic など)、その faccessat もここで差し替えているので、
 * 印が無いと map → fhs_name → real_access → access → faccessat → map … と繰り返してスタックがあふれる。
 * libc にはつながない作りなので __thread (TLS) は使えない。代わりにスレッドの番号 (tid、システムコールで取る)
 * を小さな表に入れておく。表が空のとき (ほとんどいつも) は tid も取らない
 */
static long sys_gettid(void) {
    long r;
#if defined(__aarch64__)
    register long x8 __asm__("x8") = 178;
    register long x0 __asm__("x0");
    __asm__ volatile("svc 0" : "=r"(x0) : "r"(x8) : "memory");
    r = x0;
#elif defined(__arm__)
    register long r7 __asm__("r7") = 224;
    register long r0 __asm__("r0");
    __asm__ volatile("svc 0" : "=r"(r0) : "r"(r7) : "memory");
    r = r0;
#elif defined(__x86_64__)
    __asm__ volatile("syscall" : "=a"(r) : "a"(186L) : "rcx", "r11", "memory");
#elif defined(__i386__)
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(224L) : "memory");
#else
#error "unknown CPU"
#endif
    return r;
}

#define BUSY_MAX 64
static int busy_tid[BUSY_MAX];
static int busy_count;

/* このスレッドが real_access の中なら 1 */
static int in_real(void) {
    if (__atomic_load_n(&busy_count, __ATOMIC_ACQUIRE) == 0) return 0;
    int t = (int) sys_gettid();
    for (int i = 0; i < BUSY_MAX; i++)
        if (__atomic_load_n(&busy_tid[i], __ATOMIC_ACQUIRE) == t) return 1;
    return 0;
}

/* 印を付ける。付けた場所を返す。表がいっぱいなら -1 */
static int busy_enter(void) {
    int t = (int) sys_gettid();
    __atomic_add_fetch(&busy_count, 1, __ATOMIC_ACQ_REL);
    for (int i = 0; i < BUSY_MAX; i++) {
        int z = 0;
        if (__atomic_compare_exchange_n(&busy_tid[i], &z, t, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return i;
    }
    __atomic_sub_fetch(&busy_count, 1, __ATOMIC_ACQ_REL);
    return -1;
}

static void busy_leave(int i) {
    if (i < 0) return;
    __atomic_store_n(&busy_tid[i], 0, __ATOMIC_RELEASE);
    __atomic_sub_fetch(&busy_count, 1, __ATOMIC_ACQ_REL);
}

/* 本物の access (この中の書き換えを通さない) */
static L real_access_m(const char *p, L mode) {
    static L (*ra)(const char *, L);
    if (!ra) ra = (L (*)(const char *, L)) next("access");
    if (!ra) return -1;
    int slot = busy_enter();
    /* 表がいっぱいで印を付けられないときは、調べずに「無い」とする (繰り返しを起こさないことを優先) */
    if (slot < 0) return -1;
    L r = ra(p, mode);
    busy_leave(slot);
    return r;
}

static L real_access(const char *p) {
    return real_access_m(p, 0);
}

static int *errno_ptr(void);

#define SYS_DIR "/root/Androidsysfile"

/*
 * 擬似 root (BR_PSEUDO_DIR = アプリの中の専用領域)。アプリが書き換えられない場所 (Android のシステムなど) への
 * 書き込みを、本物ではなく専用領域の同じ場所に入れる。読むときは、専用領域にあればそちらを使う。
 * 本物の Android のファイルは決して変えない
 */

/* 擬似 root で扱わない場所 (端末そのものの窓口と、専用領域そのもの) */
static int pseudo_skip(const char *r) {
    if (under(r, "/proc", 5) || under(r, "/sys", 4) || under(r, "/dev", 4)) return 1;
    return pseudo_len && under(r, pseudo_dir, pseudo_len) != NULL;
}

static int is_dir(const char *p) {
    static L (*rstat)(const char *, void *);
    if (!rstat) rstat = (L (*)(const char *, void *)) next("stat");
    if (!rstat) return 0;
    int *ep = errno_ptr();
    int saved = ep ? *ep : 0;
    unsigned long long sb[32];
    int busy = busy_enter();
    L r = busy >= 0 ? rstat(p, sb) : -1;
    busy_leave(busy);
    if (ep) *ep = saved;
    if (r != 0) return 0;
#if defined(__x86_64__)
    unsigned int mode = *(unsigned int *) ((char *) sb + 24);
#else
    unsigned int mode = *(unsigned int *) ((char *) sb + 16);
#endif
    return (mode & 0170000) == 0040000;
}

/* 書き込めるか (無ければ、入っているフォルダに作れるか) */
static int writable(const char *r) {
    if (real_access(r) == 0) return real_access_m(r, 2 /* W_OK */) == 0;
    char d[MAXP];
    size_t n = slen(r);
    if (n >= MAXP) return 0;
    scpy(d, r, n);
    while (n > 1 && d[n - 1] != '/') n--;
    if (n > 1) n--;
    d[n] = 0;
    return real_access_m(d, 2) == 0;
}

/* 専用領域に写す: 上のフォルダを作り、本物がファイルなら中身を写す (o = 専用領域の中の場所) */
static void copy_up(const char *r, const char *o) {
    static L (*rmkdir)(const char *, L);
    static L (*ropen)(const char *, L, L);
    static L (*rread)(L, char *, L);
    static L (*rwrite)(L, const char *, L);
    static L (*rclose)(L);
    static L (*rstat)(const char *, void *);
    if (!rmkdir) rmkdir = (L (*)(const char *, L)) next("mkdir");
    if (!ropen) ropen = (L (*)(const char *, L, L)) next("open");
    if (!rread) rread = (L (*)(L, char *, L)) next("read");
    if (!rwrite) rwrite = (L (*)(L, const char *, L)) next("write");
    if (!rclose) rclose = (L (*)(L)) next("close");
    if (!rstat) rstat = (L (*)(const char *, void *)) next("stat");
    if (!rmkdir || !ropen || !rread || !rwrite || !rclose || !rstat) return;
    int *ep = errno_ptr();
    int saved = ep ? *ep : 0;
    char d[MAXP];
    size_t n = slen(o);
    if (n >= MAXP) return;
    scpy(d, o, n);
    for (size_t i = pseudo_len + 1; i < n; i++) {
        if (d[i] != '/') continue;
        d[i] = 0;
        rmkdir(d, 0700);
        d[i] = '/';
    }
    unsigned long long sb[32];
    if (rstat(r, sb) == 0) {
#if defined(__x86_64__)
        unsigned int mode = *(unsigned int *) ((char *) sb + 24);
#else
        unsigned int mode = *(unsigned int *) ((char *) sb + 16);
#endif
        if ((mode & 0170000) == 0040000) {
            rmkdir(o, 0700);
        } else if ((mode & 0170000) == 0100000) {
            L src = ropen(r, 0x80000, 0);
            L dst = src >= 0 ? ropen(o, 0x80000 | 01 | 0100 | 01000, mode & 0777 ? (L) (mode & 0777) | 0200 : 0600) : -1;
            static char cb[65536];
            if (src >= 0 && dst >= 0) {
                L got;
                while ((got = rread(src, cb, (L) sizeof cb)) > 0) {
                    for (L off = 0; off < got;) {
                        L w = rwrite(dst, cb + off, got - off);
                        if (w <= 0) { got = -1; break; }
                        off += w;
                    }
                    if (got < 0) break;
                }
            }
            if (src >= 0) rclose(src);
            if (dst >= 0) rclose(dst);
        }
    }
    if (ep) *ep = saved;
}

/* r (本当の場所) を擬似 root で直す。intent: 0 = 読む、1 = 書く・作る。直したら buf を、そうでなければ r を返す */
static const char *pseudo_map(const char *r, char *buf, int intent) {
    if (!pseudo_len || r[0] != '/' || pseudo_skip(r)) return r;
    size_t rl = slen(r);
    if (pseudo_len + rl >= MAXP) return r;
    char o[MAXP];
    scpy(o, pseudo_dir, pseudo_len);
    if (rl > 1) scpy(o + pseudo_len, r, rl); else o[pseudo_len] = 0;
    /* フォルダへ移るとき (intent 3) は、本物があれば本物 (相対の場所で本物の中身も使えるように) */
    if (intent == 3 && real_access(r) == 0) return r;
    /* 本物も写しもフォルダなら、フォルダそのものは本物を見せる (中の一覧は opendir で合わせる) */
    if (intent == 0 && is_dir(r) && is_dir(o)) return r;
    if (real_access(o) != 0) {
        if (intent != 1 || writable(r)) return r;
        copy_up(r, o);
    }
    scpy(buf, o, slen(o));
    return buf;
}

/* fd (開いたフォルダ) の本当の場所。AT_FDCWD なら今いるフォルダ。分からなければ 0 */
static int fd_path(long dirfd, char *base) {
    if (dirfd == -100) {
        static char *(*rgetcwd)(char *, size_t);
        if (!rgetcwd) rgetcwd = (char *(*)(char *, size_t)) next("getcwd");
        return rgetcwd && rgetcwd(base, MAXP / 2) ? 1 : 0;
    }
    static L (*rreadlink)(const char *, char *, L);
    if (!rreadlink) rreadlink = (L (*)(const char *, char *, L)) next("readlink");
    if (!rreadlink || dirfd < 0) return 0;
    char fdp[40] = "/proc/self/fd/";
    char num[24];
    int k = 0;
    long v = dirfd;
    do { num[k++] = (char) ('0' + v % 10); v /= 10; } while (v && k < 22);
    int at = 14;
    while (k) fdp[at++] = num[--k];
    fdp[at] = 0;
    int busy = busy_enter();
    L n = busy >= 0 ? rreadlink(fdp, base, MAXP / 2 - 1) : -1;
    busy_leave(busy);
    if (n <= 0 || base[0] != '/') return 0;
    base[n] = 0;
    return 1;
}

/* dirfd からの p の本当の場所 (擬似 root で写しを探す元)。擬似 root で扱わない場所なら 0 */
static int real_of(long dirfd, const char *p, char *out) {
    if (!pseudo_len || !p) return 0;
    if (p[0] == '/') {
        const char *rest = under(p, SYS_DIR, sizeof SYS_DIR - 1);
        const char *r = rest ? (rest[0] ? rest : "/") : (pseudo_all ? p : NULL);
        if (!r) return 0;
        size_t n = slen(r);
        if (n >= MAXP / 2) return 0;
        scpy(out, r, n);
        return 1;
    }
    char base[MAXP];
    if (!fd_path(dirfd, base)) return 0;
    size_t a = slen(base), b = slen(p);
    if (a + b + 2 >= MAXP / 2) return 0;
    scpy(out, base, a);
    if (a > 1) out[a++] = '/';
    scpy(out + a, p, b);
    return 1;
}

/* dirfd からの p が、本物も専用領域の写しもフォルダなら 1 (r に本物、o に写しの場所)。一覧を合わせて見せるとき */
__attribute__((unused)) static int both_dirs(long dirfd, const char *p, char *r, char *o) {
    once();
    if (!real_of(dirfd, p, r)) return 0;
    size_t n = slen(r);
    if (pseudo_len + n >= MAXP || pseudo_skip(r)) return 0;
    scpy(o, pseudo_dir, pseudo_len);
    if (n > 1) scpy(o + pseudo_len, r, n); else o[pseudo_len] = 0;
    return is_dir(o) && is_dir(r) && real_access_m(r, 4) == 0;
}

/* 専用領域の中を、本当の場所で直接消したり移したりしようとしているか (削除厳禁)。dirfd は相対の場所の基準 */
static int pseudo_protected_at(long dirfd, const char *p) {
    once();
    if (!pseudo_len || !p) return 0;
    if (p[0] == '/') return under(p, pseudo_dir, pseudo_len) != NULL;
    /* 相対の場所: 基準のフォルダ (今いるフォルダか dirfd) の本当の場所で見る */
    char base[MAXP];
    if (!fd_path(dirfd, base)) return 0;
    return under(base, pseudo_dir, pseudo_len) != NULL;
}

static int pseudo_protected(const char *p) {
    return pseudo_protected_at(-100, p);
}

/*
 * /root/… と /opt/… を本当の場所に直す。Linux のフォルダ一式も (本物が無いときだけ)。
 * /root/Androidsysfile/… は Android の本当の場所 (/…) にする (擬似 root なら、専用領域の写しも使う)。
 * intent は 1 なら書く・作る。直したら buf を、そうでなければ p を返す
 */
static const char *mapi(const char *p, char *buf, int intent) {
    once();
    if (!p) return p;
    /* real_access の中から来た呼び出しは、そのまま通す (繰り返しを止める) */
    if (in_real()) return p;
    char ab[MAXP];
    if (p[0] != '/') {
        /* 擬似 root では、今いるフォルダからの場所も見る (/root/Androidsysfile の中へ移ったときのため) */
        if (!pseudo_len) return p;
        static char *(*rgetcwd)(char *, size_t);
        if (!rgetcwd) rgetcwd = (char *(*)(char *, size_t)) next("getcwd");
        if (!rgetcwd || !rgetcwd(ab, MAXP / 2)) return p;
        size_t a = slen(ab), b = slen(p);
        if (a + b + 2 >= MAXP) return p;
        ab[a] = '/';
        scpy(ab + a + 1, p, b);
        const char *m = pseudo_map(ab, buf, intent);
        return m == buf ? buf : p;
    }
    const char *rest;
    if ((rest = under(p, SYS_DIR, sizeof SYS_DIR - 1))) {
        const char *r = rest[0] ? rest : "/";
        const char *m = pseudo_map(r, buf, intent);
        if (m == buf) return buf;
        size_t n = slen(r);
        scpy(buf, r, n);
        return buf;
    }

    const char *base = NULL;
    size_t blen = 0;
    if (root_len && (rest = under(p, "/root", 5))) { base = root_dir; blen = root_len; }
    else if (opt_len && (rest = under(p, "/opt", 4))) { base = opt_dir; blen = opt_len; }
    else if (mac_name(p)) { base = mac_dir; blen = mac_len; rest = p; }
    else if (fhs_name(p) && real_access(p) != 0) { base = fhs_dir; blen = fhs_len; rest = p; }
    else if (pseudo_all) return pseudo_map(p, buf, intent);
    else return p;
    size_t r = slen(rest);
    if (blen + r >= MAXP) return p;
    scpy(buf, base, blen);
    scpy(buf + blen, rest, r);
    return buf;
}

static const char *map(const char *p, char *buf) {
    return mapi(p, buf, 0);
}

/* QEMU の -L の場所の中か。中なら、-L を取った残り (/root/… など) を返す */
static const char *emu_rest(const char *p) {
    once();
    if (!emu_len || !p) return NULL;
    return under(p, emu_root, emu_len);
}

/*
 * QEMU の -L 用の答え (QEMU は「-L の場所 + 場所」が access(F_OK) で「ある」なら、そちらを使う)。
 * 1: ある / 0: 無い / -1: いつもどおり調べる
 */
static int emu_answer(const char *p) {
    if (in_real()) return -1;
    const char *rest = emu_rest(p);
    if (!rest) return -1;
    /* 一番上 (/) そのものは、本物の / を見せる (-L の場所の中身だけが見えてしまわないように) */
    if (!rest[0] || (rest[0] == '/' && !rest[1])) return 0;
    /* /root・/opt は、まだ無いもの (これから作るファイル) も「ある」 */
    if ((root_len && under(rest, "/root", 5)) || (opt_len && under(rest, "/opt", 4))) return 1;
    /* Linux のフォルダ一式: 一式の中にあれば「ある」。どちらにも無ければ、本物が無いときだけ一式の中に作らせる */
    if (fhs_name(rest)) {
        if (real_access(p) == 0) return 1;
        return real_access(rest) != 0 ? 1 : 0;
    }
    return -1;
}

static const char *atmapi(L dirfd, const char *p, char *buf, int intent);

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
        return real(a, (L) atmapi(a, p, buf, 0), c, d, e, f); \
    }
/* 3 番目が場所の関数 */
#define P3(name) \
    L name(L a, L b, const char *p, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        return real(a, b, (L) atmapi(b, p, buf, 0), d, e, f); \
    }
/* 書く・作る関数 (擬似 root では専用領域へ) */
#define P1W(name) \
    L name(const char *p, L b, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        return real((L) mapi(p, buf, 1), b, c, d, e, f); \
    }
#define P2W(name) \
    L name(L a, const char *p, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        return real(a, (L) atmapi(a, p, buf, 1), c, d, e, f); \
    }
/* 消す関数。専用領域の中を本当の場所で直接消すのは断る (削除厳禁) */
#define P1D(name) \
    L name(const char *p, L b, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        if (pseudo_protected(p)) { int *ep = errno_ptr(); if (ep) *ep = 1; return -1; } \
        return real((L) map(p, buf), b, c, d, e, f); \
    }
#define P2D(name) \
    L name(L a, const char *p, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        if (pseudo_protected_at(a, p)) { int *ep = errno_ptr(); if (ep) *ep = 1; return -1; } \
        return real(a, (L) atmapi(a, p, buf, 0), c, d, e, f); \
    }
/* open の形 (flags で書くかが分かる) */
#define WR(fl) (((fl) & 3) != 0 || ((fl) & (0100 | 01000)) != 0)
#if defined(__x86_64__) || defined(__i386__)
#define O_DIR_FLAG 0200000
#else
#define O_DIR_FLAG 040000
#endif
static L dir_open(L real, int at, L a, const char *p, L fl, L c, L d, L e);
#define PO1(name) \
    L name(const char *p, L b, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        if (b & O_DIR_FLAG) return dir_open((L) real, 0, 0, p, b, c, d, e); \
        return real((L) mapi(p, buf, WR(b)), b, c, d, e, f); \
    }
#define PO2(name) \
    L name(L a, const char *p, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        if (c & O_DIR_FLAG) return dir_open((L) real, 1, a, p, c, d, e, f); \
        return real(a, (L) atmapi(a, p, buf, WR(c)), c, d, e, f); \
    }
/* fopen の形 (mode の文字で書くかが分かる) */
static int fmode_wr(L m) {
    const char *s = (const char *) m;
    if (!s) return 0;
    for (; *s; s++) if (*s == 'w' || *s == 'a' || *s == '+') return 1;
    return 0;
}
#define PF1(name) \
    L name(const char *p, L b, L c, L d, L e, L f) { \
        char buf[MAXP]; NEXT(name); \
        return real((L) mapi(p, buf, fmode_wr(b)), b, c, d, e, f); \
    }
/* 1 番目と 2 番目が場所の関数 (rename・link) */
#define P12(name) \
    L name(const char *p, const char *q, L c, L d, L e, L f) { \
        char b1[MAXP], b2[MAXP]; NEXT(name); \
        if (pseudo_protected(p) || pseudo_protected(q)) { int *ep = errno_ptr(); if (ep) *ep = 1; return -1; } \
        return real((L) map(p, b1), (L) mapi(q, b2, 1), c, d, e, f); \
    }
/* 2 番目と 4 番目が場所の関数 (renameat・linkat) */
#define P24(name) \
    L name(L a, const char *p, L c, const char *q, L e, L f) { \
        char b1[MAXP], b2[MAXP]; NEXT(name); \
        if (pseudo_protected_at(a, p) || pseudo_protected_at(c, q)) { int *ep = errno_ptr(); if (ep) *ep = 1; return -1; } \
        return real(a, (L) atmapi(a, p, b1, 0), c, (L) atmapi(c, q, b2, 1), e, f); \
    }

/* 開く・作る */
PO1(open) PO1(open64) PO1(__open_2) P1W(creat) P1W(creat64)
PO2(openat) PO2(openat64) PO2(__openat_2)
PF1(fopen) PF1(fopen64) PF1(freopen) PF1(freopen64) P1(scandir) P1(scandir64)
P1(dlopen) P1(android_dlopen_ext)
P1W(truncate) P1W(truncate64) P1W(mkfifo) P1W(mknod) P2W(mkfifoat) P2W(mknodat)
/* 調べる */
P1(stat) P1(stat64) P1(lstat) P1(lstat64) P2(fstatat) P2(fstatat64) P2(statx)
P2(__xstat) P2(__xstat64) P2(__lxstat) P2(__lxstat64) P3(__fxstatat) P3(__fxstatat64)
P1(statfs) P1(statfs64) P1(statvfs) P1(statvfs64)
P1(euidaccess) P1(eaccess)
P1(readlink) P2(readlinkat) P1(realpath) P1(__realpath_chk)
P1(getxattr) P1(lgetxattr) P1W(setxattr) P1W(lsetxattr) P1(listxattr) P1(llistxattr)
P1W(removexattr) P1W(lremovexattr)
/* 変える */
P1W(mkdir) P2W(mkdirat) P1D(rmdir) P1D(unlink) P2D(unlinkat) P1D(remove)
P1W(chmod) P2W(fchmodat) P1W(chown) P1W(lchown) P2W(fchownat)
P1W(utime) P1W(utimes) P1W(lutimes) P2W(utimensat) P2W(futimesat)
P12(rename) P24(renameat) P24(renameat2) P12(link) P24(linkat)
/* 場所を移る・動かす */
L chdir(const char *p, L b, L c, L d, L e, L f) {
    char buf[MAXP]; NEXT(chdir);
    return real((L) mapi(p, buf, 3), b, c, d, e, f);
}
P1(execvpe) P2(posix_spawn) P2(posix_spawnp)

/*
 * 擬似 root のフォルダの一覧: 本物の中身と、専用領域の写しを合わせて見せる (同じ名前は 1 つだけ)。
 * 64bit の端末だけ (struct dirent の形が bionic・glibc・musl で同じため)。32bit では本物の中身だけを見せる
 */
#if defined(__LP64__)
#define MSLOTS 8
#define MNAMES 32768
static struct mslot {
    void *dir;
    int real_done;
    size_t len, pos;
    char names[MNAMES];
    unsigned char ent[19 + 256 + 5];
} mslots[MSLOTS];

static const char *ent_name(const void *e) { return (const char *) e + 19; }

/* 写しのフォルダの名前を s に読み込む */
static int load_names(struct mslot *s, const char *o) {
    static L (*ropendir)(const char *);
    static L (*rread)(L);
    static L (*rclose)(L);
    if (!ropendir) ropendir = (L (*)(const char *)) next("opendir");
    if (!rread) rread = (L (*)(L)) next("readdir");
    if (!rclose) rclose = (L (*)(L)) next("closedir");
    if (!ropendir || !rread || !rclose) return 0;
    L od = ropendir(o);
    if (!od) return 0;
    s->len = 0;
    L x;
    while ((x = rread(od)) != 0) {
        const char *n = ent_name((const void *) x);
        if (n[0] == '.' && (!n[1] || (n[1] == '.' && !n[2]))) continue;
        size_t k = slen(n);
        if (s->len + k + 1 >= MNAMES) break;
        scpy(s->names + s->len, n, k);
        s->len += k + 1;
    }
    rclose(od);
    s->real_done = 0;
    s->pos = 0;
    return 1;
}

static struct mslot *free_slot(void) {
    for (int i = 0; i < MSLOTS; i++) if (!mslots[i].dir) return &mslots[i];
    return NULL;
}

/*
 * 擬似 root のフォルダを open(O_DIRECTORY) で開く: 本物と写しの両方がフォルダなら、本物を開く
 * (中の名前は、fdopendir で写しの名前も足し、*at の関数で写しを探す)
 */
static L dir_open(L realf, int at, L a, const char *p, L fl, L c, L d, L e) {
    char buf[MAXP], r[MAXP], o[MAXP];
    fn6 real = (fn6) realf;
    const char *m = at ? atmapi(a, p, buf, 0) : map(p, buf);
    if (!both_dirs(at ? a : -100, p, r, o)) return at ? real(a, (L) m, fl, c, d, e) : real((L) m, fl, c, d, e, 0);
    return at ? real(-100, (L) r, fl, c, d, e) : real((L) r, fl, c, d, e, 0);
}

/* dirfd からの相対の場所も、擬似 root の写しを探す */
static const char *atmapi(L dirfd, const char *p, char *buf, int intent) {
    if (!p || p[0] == '/' || dirfd == -100 || !pseudo_len) return mapi(p, buf, intent);
    char ab[MAXP];
    if (!real_of(dirfd, p, ab)) return p;
    const char *m = pseudo_map(ab, buf, intent);
    return m == buf ? buf : p;
}

L fdopendir(L fd, L b, L c, L d, L e, L f) {
    NEXT(fdopendir);
    L r = real(fd, b, c, d, e, f);
    char rp[MAXP], o[MAXP];
    once();
    if (r && pseudo_len && fd_path(fd, rp)) {
        size_t n = slen(rp);
        if (pseudo_len + n < MAXP && !pseudo_skip(rp)) {
            scpy(o, pseudo_dir, pseudo_len);
            if (n > 1) scpy(o + pseudo_len, rp, n); else o[pseudo_len] = 0;
            struct mslot *s = is_dir(o) ? free_slot() : NULL;
            if (s && load_names(s, o)) s->dir = (void *) r;
        }
    }
    return r;
}

L opendir(const char *p, L b, L c, L d, L e, L f) {
    char buf[MAXP], r[MAXP], o[MAXP]; NEXT(opendir);
    const char *m = map(p, buf);
    /* 本物も写しもフォルダなら、本物を開いて写しの名前を足す */
    if (!both_dirs(-100, p, r, o)) return real((L) m, b, c, d, e, f);
    struct mslot *s = free_slot();
    if (!s || !load_names(s, o)) return real((L) m, b, c, d, e, f);
    L rd = real((L) r, b, c, d, e, f);
    if (!rd) return real((L) m, b, c, d, e, f);
    s->dir = (void *) rd;
    return rd;
}

static struct mslot *mslot_of(L d) {
    if (!d) return NULL;
    for (int i = 0; i < MSLOTS; i++) if (mslots[i].dir == (void *) d) return &mslots[i];
    return NULL;
}

static L merged_readdir(struct mslot *s, L d, L (*real)(L)) {
    while (!s->real_done) {
        L x = real(d);
        if (!x) { s->real_done = 1; break; }
        /* 同じ名前の写しがあれば、写しの側を出さない (名前は 1 つだけ) */
        const char *n = ent_name((const void *) x);
        for (size_t i = 0; i < s->len;) {
            size_t k = slen(s->names + i);
            const char *a = s->names + i, *bb = n;
            while (*a && *a == *bb) { a++; bb++; }
            if (k && !*a && !*bb) { s->names[i] = 1; break; } /* 1 = 出し済みの印 */
            i += k + 1;
        }
        return x;
    }
    while (s->pos < s->len) {
        char *n = s->names + s->pos;
        size_t k = slen(n);
        s->pos += k + 1;
        if (!k || n[0] == 1) continue;
        unsigned char *e = s->ent;
        for (int i = 0; i < 19; i++) e[i] = 0;
        e[0] = 1;                                   /* d_ino */
        unsigned short rl = (unsigned short) ((19 + k + 1 + 7) & ~7u);
        e[16] = (unsigned char) rl; e[17] = (unsigned char) (rl >> 8);
        e[18] = 0;                                  /* d_type: 分からない (stat で調べてもらう) */
        scpy((char *) e + 19, n, k);
        return (L) e;
    }
    return 0;
}

L readdir(L d, L b, L c, L dd, L e, L f) {
    NEXT(readdir);
    struct mslot *s = mslot_of(d);
    if (!s) return real(d, b, c, dd, e, f);
    return merged_readdir(s, d, (L (*)(L)) real);
}

L readdir64(L d, L b, L c, L dd, L e, L f) {
    NEXT(readdir64);
    struct mslot *s = mslot_of(d);
    if (!s) return real(d, b, c, dd, e, f);
    return merged_readdir(s, d, (L (*)(L)) real);
}

L closedir(L d, L b, L c, L dd, L e, L f) {
    NEXT(closedir);
    struct mslot *s = mslot_of(d);
    if (s) s->dir = NULL;
    return real(d, b, c, dd, e, f);
}
#else
P1(opendir)
static const char *atmapi(L dirfd, const char *p, char *buf, int intent) {
    (void) dirfd;
    return mapi(p, buf, intent);
}
static L dir_open(L realf, int at, L a, const char *p, L fl, L c, L d, L e) {
    char buf[MAXP];
    fn6 real = (fn6) realf;
    const char *m = map(p, buf);
    return at ? real(a, (L) m, fl, c, d, e) : real((L) m, fl, c, d, e, 0);
}
#endif

/* symlink は、リンクの中身 (1 番目) はそのまま書き、リンクを作る場所だけ直す */
L symlink(const char *target, const char *p, L c, L d, L e, L f) {
    char buf[MAXP]; NEXT(symlink);
    return real((L) target, (L) mapi(p, buf, 1), c, d, e, f);
}
L symlinkat(const char *target, L fd, const char *p, L d, L e, L f) {
    char buf[MAXP]; NEXT(symlinkat);
    return real((L) target, fd, (L) atmapi(fd, p, buf, 1), d, e, f);
}

/* access は、QEMU の -L の確かめ方 (F_OK = 0) にも答える */
L access(const char *p, L mode, L c, L d, L e, L f) {
    char buf[MAXP]; NEXT(access);
    int a = mode == 0 ? emu_answer(p) : -1;
    if (a >= 0) return a ? 0 : -1;
    return real((L) map(p, buf), mode, c, d, e, f);
}
L faccessat(L fd, const char *p, L mode, L d, L e, L f) {
    char buf[MAXP]; NEXT(faccessat);
    int a = mode == 0 ? emu_answer(p) : -1;
    if (a >= 0) return a ? 0 : -1;
    /*
     * AT_EACCESS (0x200): Android の bionic は、これが付くと必ず EINVAL で断る (setuid のプログラムが無いため)。
     * bash の [ -x ファイル ] はこれを付けて呼ぶので、いつも「実行できない」になってしまう。
     * Android では実効の利用者と本当の利用者が同じなので、外して調べる
     */
    d &= ~(L) 0x200;
    return real(fd, (L) map(p, buf), mode, d, e, f);
}

/* getcwd: 本当の場所を /root/… や /opt/… に直す (直した形は必ず短いので、同じ場所に書ける) */
static void unmap_inplace(char *s) {
    once();
    const char *rest = NULL;
    const char *virt = NULL;
    /* Mac のフォルダの中は /Users/… などの形に (Mac のプログラムが自分の場所を正しく受け取れるように) */
    if (pseudo_len && (rest = under(s, pseudo_dir, pseudo_len))) virt = SYS_DIR;
    else if (mac_len && (rest = under(s, mac_dir, mac_len)) && mac_name(rest)) virt = "";
    else if (root_len && (rest = under(s, root_dir, root_len))) virt = "/root";
    else if (opt_len && (rest = under(s, opt_dir, opt_len))) virt = "/opt";
    else if (fhs_len && (rest = under(s, fhs_dir, fhs_len)) && rest[0]) virt = "";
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

/* errno の場所 (bionic と glibc・musl で関数の名前が違う) */
static int *errno_ptr(void) {
    if (__errno) return __errno();
    if (__errno_location) return __errno_location();
    return NULL;
}

static char native_dir[MAXP], glibc_lib[MAXP], linux_root[MAXP], exec_cache[MAXP];
static size_t native_len, glibc_len, linux_len, cache_len;
static int run_ready;

static void run_load(void) {
    if (run_ready) return;
    run_ready = 1;
    native_len = take(native_dir, "BR_NATIVE");
    glibc_len = take(glibc_lib, "BR_GLIBC_LIB");
    linux_len = take(linux_root, "BR_LINUX");
    cache_len = take(exec_cache, "BR_EXEC_CACHE");
}

/* 動かせなかった理由を 1 行出す (標準エラー出力へ) */
static void say(const char *prog, const char *msg) {
    static L (*rwrite)(L, const char *, L);
    if (!rwrite) rwrite = (L (*)(L, const char *, L)) next("write");
    if (!rwrite) return;
    rwrite(2, prog, (L) slen(prog));
    rwrite(2, ": ", 2);
    rwrite(2, msg, (L) slen(msg));
    rwrite(2, "\n", 1);
}

/* envp から LD_PRELOAD を外した写し (proot に渡す。Linux 環境の musl はこのライブラリを読めない) */
static char *const *env_without_preload(char *const envp[]) {
    static char *out[4096];
    int k = 0;
    for (int i = 0; envp && envp[i] && k < 4095; i++) {
        const char *e = envp[i];
        const char *pre = "LD_PRELOAD=";
        int j = 0;
        while (pre[j] && e[j] == pre[j]) j++;
        if (!pre[j]) continue;
        out[k++] = envp[i];
    }
    out[k] = NULL;
    return out;
}

/*
 * SPR32 用: envp の LD_PRELOAD (64bit のこの補助) を、32bit 版 (libbrpath32.so) に差し替えた写し。
 * 32bit の sprvm32 に 64bit のライブラリを読ませると、Android のローダが毎回警告を出すため。
 * 32bit 版が無ければ LD_PRELOAD を外す
 */
static char *const *env_preload32(char *const envp[], const char *lib32) {
    static char *out[4096];
    static char val[MAXP + 16];
    int k = 0, have = 0;
    if (lib32) {
        size_t n = slen(lib32);
        scpy(val, "LD_PRELOAD=", 11);
        scpy(val + 11, lib32, n);
        val[11 + n] = 0;
    }
    for (int i = 0; envp && envp[i] && k < 4094; i++) {
        const char *e = envp[i];
        const char *pre = "LD_PRELOAD=";
        int j = 0;
        while (pre[j] && e[j] == pre[j]) j++;
        if (!pre[j]) {
            if (lib32 && !have) { out[k++] = val; have = 1; }
            continue;
        }
        out[k++] = envp[i];
    }
    out[k] = NULL;
    return out;
}

static int contains(const char *s, const char *sub) {
    for (; *s; s++) {
        const char *a = s, *b = sub;
        while (*b && *a == *b) { a++; b++; }
        if (!*b) return 1;
    }
    return 0;
}

static size_t join2(char *out, const char *a, size_t al, const char *b) {
    size_t bl = slen(b);
    if (al + bl >= MAXP) return 0;
    scpy(out, a, al);
    scpy(out + al, b, bl);
    return al + bl;
}

/* ELF の読み込み先 (PT_INTERP) を head から探す。無ければ "" (静的リンク)、ELF でなければ NULL */
static const char *elf_interp(const unsigned char *h, L n, int *is64, int *machine) {
    if (n < 52 || h[0] != 0x7f || h[1] != 'E' || h[2] != 'L' || h[3] != 'F' || h[5] != 1) return NULL;
    *is64 = h[4] == 2;
    *machine = h[18] | (h[19] << 8);
    unsigned long phoff, phent, phnum;
#define U16(o) ((unsigned long) h[o] | ((unsigned long) h[(o) + 1] << 8))
#define U32(o) (U16(o) | (U16((o) + 2) << 16))
#define U64(o) ((unsigned long) ((unsigned long long) U32(o) | ((unsigned long long) U32((o) + 4) << 32)))
    if (*is64) { if (n < 64) return NULL; phoff = U64(32); phent = U16(54); phnum = U16(56); }
    else { phoff = U32(28); phent = U16(42); phnum = U16(44); }
    for (unsigned long i = 0; i < phnum && i < 64; i++) {
        unsigned long o = phoff + i * phent;
        if (o + (*is64 ? 56 : 32) > (unsigned long) n) break;
        if (U32(o) != 3 /* PT_INTERP */) continue;
        unsigned long off = *is64 ? U64(o + 8) : U32(o + 4);
        unsigned long sz = *is64 ? U64(o + 32) : U32(o + 16);
        if (off + sz > (unsigned long) n || sz == 0 || sz > 256) return NULL;
        if (h[off + sz - 1] != 0) return NULL;
        return (const char *) h + off;
    }
#undef U64
#undef U32
#undef U16
    return "";
}

/* 内部ストレージ・SD カードの中か (相対の場所なら、今いる場所から考える) */
static int on_storage(const char *m) {
    char full[MAXP];
    const char *path = m;
    if (m[0] != '/') {
        static char *(*rgetcwd)(char *, size_t);
        if (!rgetcwd) rgetcwd = (char *(*)(char *, size_t)) next("getcwd");
        if (!rgetcwd || !rgetcwd(full, sizeof full)) return 0;
        path = full;
    }
    const char *pre[] = {"/storage/", "/sdcard", "/mnt/media_rw/", "/mnt/user/", "/data/media/", NULL};
    for (int i = 0; pre[i]; i++) {
        const char *a = path, *b = pre[i];
        while (*b && *a == *b) { a++; b++; }
        if (!*b) return 1;
    }
    return 0;
}

#if defined(__aarch64__)
#define MY_MACHINE 183
#elif defined(__x86_64__)
#define MY_MACHINE 62
#elif defined(__arm__)
#define MY_MACHINE 40
#elif defined(__i386__)
#define MY_MACHINE 3
#endif

/*
 * su を「擬似 root」で動かす。Bionic Runner の中で動くプログラム (スクリプト・Linux のプログラムなど) が
 * root を求めて su を実行したときに、本物の root の代わりに擬似 root (proot で uid 0 に見せる。変更は
 * 擬似 root の専用領域に入り、本物の Android のファイルは変わらない) を渡す。
 * 働くのは、設定の「擬似 root」がオン (BR_PSEUDO_DIR がある) で、「プログラムが root を求めたら擬似 root を渡す」
 * (BR_PSEUDO_SU=1) か「本物の root の代わりに擬似 root を使う」(BR_PSEUDO_ONLY=1) がオンのときだけ。
 *   - 設定「本物の root の代わりに擬似 root を使う」(BR_PSEUDO_ONLY=1): いつも擬似 root
 *   - そうでなければ: 本物の su が無い (実行できない) ときだけ擬似 root
 * su の引数: su / su - / su root / su 0 / su -c コマンド / su root -c コマンド / -m -p -mm など。
 * ほかの利用者を指定したときは断る。返り値: 扱わなかったら -2
 */
static int su_name(const char *p) {
    const char *b = p;
    for (const char *t = p; *t; t++) if (*t == '/') b = t + 1;
    return b[0] == 's' && b[1] == 'u' && b[2] == 0;
}
static int starts(const char *s, const char *pre) {
    while (*pre && *s == *pre) { s++; pre++; }
    return !*pre;
}
static int seq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
static L pseudo_su(const char *p, char *const argv[], char *const envp[], fn6 real) {
    run_load();
    if (!ready) brpath_load();
    if (!pseudo_len || !native_len) return -2;
    static L (*raccess)(const char *, L);
    if (!raccess) raccess = (L (*)(const char *, L)) next("access");
    if (!raccess) return -2;
    const char *only = getenv("BR_PSEUDO_ONLY"), *want = getenv("BR_PSEUDO_SU");
    if (!(only && only[0] == '1') && !(want && want[0] == '1')) return -2; /* 設定でオフ */
    if (!(only && only[0] == '1')) {
        /* 本物の su がどこかにあれば、本物を使う (PATH の順に探している途中のこともあるので、ここでは扱わない) */
        static const char *const real_su[] = {"/system/bin/su", "/system/xbin/su", "/sbin/su", "/su/bin/su",
                                              "/debug_ramdisk/su", "/data/adb/ksu/bin/su", "/data/adb/ap/bin/su", NULL};
        for (int i = 0; real_su[i]; i++) if (raccess(real_su[i], 0) == 0) return -2;
    }
    char prb[MAXP], ldr[MAXP], ldr32[MAXP], cwd[MAXP];
    static char *(*rgetcwd)(char *, size_t);
    if (!rgetcwd) rgetcwd = (char *(*)(char *, size_t)) next("getcwd");
    if (!join2(prb, native_dir, native_len, "/libproot.so") || raccess(prb, 0) != 0 || !rgetcwd || !rgetcwd(cwd, sizeof cwd))
        return -2;
    /* 引数を読む */
    const char *cmd = NULL;
    int argc = 0;
    while (argv && argv[argc] && argc < 4000) argc++;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (seq(a, "-c") || seq(a, "--command")) { if (i + 1 < argc) cmd = argv[++i]; continue; }
        if (seq(a, "-s") || seq(a, "--shell")) { i++; continue; }
        if (seq(a, "-") || seq(a, "-l") || seq(a, "--login") || seq(a, "-p") || seq(a, "-m") || seq(a, "--preserve-environment")
                || seq(a, "-mm") || seq(a, "-M") || seq(a, "--mount-master") || seq(a, "root") || seq(a, "0") || seq(a, "--")) continue;
        if (a[0] == '-') continue; /* 知らない印は無視する */
        say(p, "擬似 root では、root 以外の利用者にはなれません");
        int *ep = errno_ptr();
        if (ep) *ep = 1; /* EPERM */
        return -1;
    }
    /* 環境: proot が使うローダと一時の場所、擬似 root をすべての場所に効かせる印 */
    static char *out[4100];
    static char e_ldr[MAXP + 16], e_ldr32[MAXP + 20], e_tmp[MAXP + 16];
    int k = 0, have_tmp = 0;
    if (!join2(ldr, native_dir, native_len, "/libproot-loader.so")) return -2;
    scpy(e_ldr, "PROOT_LOADER=", 13); scpy(e_ldr + 13, ldr, slen(ldr));
    out[k++] = e_ldr;
    if (join2(ldr32, native_dir, native_len, "/libproot-loader32.so") && raccess(ldr32, 0) == 0) {
        scpy(e_ldr32, "PROOT_LOADER_32=", 16); scpy(e_ldr32 + 16, ldr32, slen(ldr32));
        out[k++] = e_ldr32;
    }
    static char e_all[] = "BR_PSEUDO_ALL=1";
    out[k++] = e_all;
    for (int i = 0; envp && envp[i] && k < 4096; i++) {
        const char *e = envp[i];
        if (starts(e, "PROOT_LOADER=") || starts(e, "PROOT_LOADER_32=") || starts(e, "BR_PSEUDO_ALL=")) continue;
        if (starts(e, "PROOT_TMP_DIR=")) have_tmp = 1;
        out[k++] = envp[i];
    }
    if (!have_tmp) {
        const char *t = getenv("TMPDIR");
        if (t && t[0] == '/' && slen(t) < MAXP) {
            scpy(e_tmp, "PROOT_TMP_DIR=", 14); scpy(e_tmp + 14, t, slen(t));
            out[k++] = e_tmp;
        }
    }
    out[k] = NULL;
    const char *nv[12];
    (void) argc;
    int j = 0;
    nv[j++] = prb;
    nv[j++] = "-0";
    nv[j++] = "--kill-on-exit";
    nv[j++] = "-w";
    nv[j++] = cwd;
    nv[j++] = "/system/bin/sh";
    if (cmd) { nv[j++] = "-c"; nv[j++] = cmd; }
    nv[j] = NULL;
    say("su", "(擬似 root で実行します。変更は専用領域に入り、本物の Android のファイルは変わりません)");
    return real((L) prb, (L) nv, (L) out, 0, 0, 0);
}

/*
 * execve: 場所を直して実行する。失敗したら (Android 10 からは、アプリの作業領域のファイルを直接は
 * 実行できない。./a.out や ./run.sh がそれで断られる)、ファイルの中身を見て、動かせる形で実行し直す:
 *   - スクリプト (#!): 1 行目の処理系に読み込ませる。処理系が Linux の場所 (#!/bin/bash・#!/usr/bin/env python3 など。
 *     Android の本物には無い) なら、その場所も直す
 *   - Android 用 (bionic) の ELF: Android のローダ (/system/bin/linker64) に読み込ませる
 *   - glibc 用の ELF (この端末の CPU 用): アプリ同梱の glibc のローダ (libbrld.so) に読み込ませる
 *   - SPR64 (Bionic Runner 独自の CPU) の ELF: sprvm (libsprvm.so) に動かしてもらう
 *   - SPR32 (その 32bit 版) の ELF: sprvm32 (libsprvm32.so) に動かしてもらう
 *   - #! の無いテキスト: sh に読ませる
 * どれも、実行の権限 (chmod +x) があるファイルだけ (Linux と同じ)。だめなら、最初の失敗の理由を返す
 */
L execve(const char *p, char *const argv[], char *const envp[], L d, L e, L f) {
    char buf[MAXP]; NEXT(execve);
    /* root を求める su: 擬似 root を渡す (設定でオンのときだけ) */
    if (p && su_name(p)) {
        L s = pseudo_su(p, argv, envp, real);
        if (s != -2) return s;
    }
    const char *m = map(p, buf);
    L r = real((L) m, (L) argv, (L) envp, d, e, f);
    int *ep = errno_ptr();
    int saved = ep ? *ep : 0;
    static L (*ropen)(const char *, L, L);
    static L (*rread)(L, char *, L);
    static L (*rclose)(L);
    static L (*raccess)(const char *, L);
    if (!ropen) ropen = (L (*)(const char *, L, L)) next("open");
    if (!rread) rread = (L (*)(L, char *, L)) next("read");
    if (!rclose) rclose = (L (*)(L)) next("close");
    if (!raccess) raccess = (L (*)(const char *, L)) next("access");
    if (!ropen || !rread || !rclose || !raccess || !m) return r;
    /* 実行の権限 (chmod +x) があるか。access(X_OK) は実行を禁じた場所では必ず断るので、印 (st_mode) を見る */
    {
        static L (*rstat)(const char *, void *);
        if (!rstat) rstat = (L (*)(const char *, void *)) next("stat");
        unsigned long long sb[32];
        if (!rstat || rstat(m, sb) != 0) goto fail;
#if defined(__x86_64__)
        unsigned int mode = *(unsigned int *) ((char *) sb + 24);
#else
        unsigned int mode = *(unsigned int *) ((char *) sb + 16);
#endif
        if ((mode & 0170000) != 0100000) goto fail;
        if (!(mode & 0111)) {
            /*
             * 実行の権限が無い。内部ストレージ・SD カード (/sdcard・/storage) は、Android の仕組みで
             * chmod +x が効かない (いつも権限が無い) ので、そこにあるものは権限が無くても動かす
             */
            if (!on_storage(m)) {
                say(p, "実行の権限がありません。chmod +x で付けてから実行してください (例: chmod +x ./xm)");
                goto fail;
            }
        }
    }
    static unsigned char head[4097];
    L fd = ropen(m, 0x80000 /* O_RDONLY | O_CLOEXEC */, 0);
    if (fd < 0) {
        say(p, "ファイルを読めませんでした (権限が無いか、内部ストレージなら「全ファイルへのアクセス」の許可が要ります)");
        goto fail;
    }
    L n = 0, k;
    while (n < 4096 && (k = rread(fd, (char *) head + n, 4096 - n)) > 0) n += k;
    rclose(fd);
    if (n <= 0) goto fail;
    head[n] = 0;

    int argc = 0;
    while (argv && argv[argc] && argc < 4000) argc++;
    if (argc >= 4000) goto fail;
    const char *nv[4008];
    int j = 0;
    char ib[MAXP], lb[MAXP], pb[MAXP];
    run_load();

    if (head[0] == '#' && head[1] == '!') {
        char line[512];
        L ln = 0;
        while (ln < n && ln < 511 && head[2 + ln] && head[2 + ln] != '\n') { line[ln] = (char) head[2 + ln]; ln++; }
        line[ln] = 0;
        char *q = line;
        while (*q == ' ' || *q == '\t') q++;
        char *interp = q;
        while (*q && *q != ' ' && *q != '\t' && *q != '\r') q++;
        char *arg = NULL;
        if (*q == ' ' || *q == '\t') {
            *q++ = 0;
            while (*q == ' ' || *q == '\t') q++;
            if (*q && *q != '\r') {
                arg = q;
                while (*q && *q != '\r') q++;
                while (q > arg && (q[-1] == ' ' || q[-1] == '\t')) q--;
            }
        }
        *q = 0;
        if (!interp[0]) goto fail;
        const char *mi = map(interp, ib);
        nv[j++] = interp;
        if (arg) nv[j++] = arg;
        nv[j++] = p;
        for (int i = 1; i < argc; i++) nv[j++] = argv[i];
        nv[j] = NULL;
        execve(mi, (char *const *) nv, envp, 0, 0, 0); /* 処理系もアプリの中にあれば、もう一段ここを通る */
        goto fail;
    }

    int is64 = 0, machine = 0;
    const char *in = elf_interp(head, n, &is64, &machine);
    /*
     * 内部ストレージ・SD カードの中のプログラムは、Android がメモリに「実行できる形」で読み込ませない
     * (ローダでも動かせない) ので、アプリの中 ($BR_EXEC_CACHE) に写してから動かす
     */
    char cb[MAXP];
    if (in && machine == MY_MACHINE && on_storage(m)) {
        const char *base = m;
        for (const char *t = m; *t; t++) if (*t == '/') base = t + 1;
        if (!cache_len || !join2(cb, exec_cache, cache_len, "/") || !join2(cb, cb, slen(cb), base)) goto fail;
        static L (*rwrite2)(L, const char *, L);
        if (!rwrite2) rwrite2 = (L (*)(L, const char *, L)) next("write");
        L src = ropen(m, 0x80000, 0);
        L dst = src >= 0 ? ropen(cb, 0x80000 | 01 | 0100 | 01000 /* O_WRONLY|O_CREAT|O_TRUNC */, 0700) : -1;
        int ok = src >= 0 && dst >= 0 && rwrite2;
        static char cpbuf[65536];
        while (ok) {
            L got = rread(src, cpbuf, (L) sizeof cpbuf);
            if (got == 0) break;
            if (got < 0) { ok = 0; break; }
            for (L off = 0; off < got;) {
                L w = rwrite2(dst, cpbuf + off, got - off);
                if (w <= 0) { ok = 0; break; }
                off += w;
            }
        }
        if (src >= 0) rclose(src);
        if (dst >= 0) rclose(dst);
        if (!ok) {
            say(p, "内部ストレージのプログラムを、アプリの中に写せませんでした");
            goto fail;
        }
        m = cb;
    }
    if (in && machine == 0x5350 && is64) {
        /*
         * SPR64 (Bionic Runner 独自の CPU): sprvm が自分でファイルを読んで動かす (実行の許可が無い場所でもよい)。
         * 中のプログラムは端末の bionic の関数を呼ぶので、LD_PRELOAD (この補助) もそのまま残す
         */
        char vm[MAXP];
        if (!native_len || !join2(vm, native_dir, native_len, "/libsprvm.so") || raccess(vm, 0) != 0) {
            say(p, "SPR64 (Bionic Runner 独自の CPU) のプログラムです。64bit の ARM 端末の Bionic Runner のコマンドプロンプトから実行してください");
            goto fail;
        }
        nv[j++] = vm;
        nv[j++] = m;
        for (int i = 1; i < argc; i++) nv[j++] = argv[i];
        nv[j] = NULL;
        real((L) vm, (L) nv, (L) envp, 0, 0, 0);
        say(p, "sprvm で動かせませんでした");
        goto fail;
    }
    if (in && machine == 0x5351 && !is64) {
        /*
         * SPR32 (SPR64 の 32bit 版): sprvm32 (32bit の ARM のプログラム) に動かしてもらう。
         * 端末が 32bit のプログラムを動かせないとき (64bit 専用の端末) は動かない
         */
        char vm[MAXP], b32[MAXP];
        if (!native_len || !join2(vm, native_dir, native_len, "/libsprvm32.so") || raccess(vm, 0) != 0) {
            say(p, "SPR32 (Bionic Runner 独自の CPU、32bit) のプログラムです。Bionic Runner のコマンドプロンプトから実行してください");
            goto fail;
        }
        if (raccess("/system/bin/linker", 0) != 0) {
            say(p, "SPR32 (Bionic Runner 独自の CPU、32bit) のプログラムです。この端末は 32bit のプログラムを動かせないので、動きません (SPR64 で作ってください: mkexe -t spr64)");
            goto fail;
        }
        const char *lib32 = join2(b32, native_dir, native_len, "/libbrpath32.so") && raccess(b32, 0) == 0 ? b32 : NULL;
        nv[j++] = vm;
        nv[j++] = m;
        for (int i = 1; i < argc; i++) nv[j++] = argv[i];
        nv[j] = NULL;
        real((L) vm, (L) nv, (L) env_preload32(envp, lib32), 0, 0, 0);
        say(p, "sprvm32 で動かせませんでした");
        goto fail;
    }
    if (in && machine != MY_MACHINE) {
        say(p, machine == 62 ? "PC 用 (x86_64) のプログラムなので、そのままでは動きません。エクスプローラーで長押し →「実行ファイル」で登録すると、エミュレータ (Box64・QEMU) で動きます"
               : machine == 3 ? "PC 用 (32bit の x86) のプログラムなので、そのままでは動きません。エクスプローラーで長押し →「実行ファイル」で登録すると、エミュレータ (QEMU) で動きます"
               : machine == 40 ? "32bit の ARM 用のプログラムです。この端末で動かないときは、エクスプローラーで長押し →「実行ファイル」で登録すると、エミュレータ (QEMU) で動きます"
               : "この端末と違う CPU 用のプログラムです。エクスプローラーで長押し →「実行ファイル」で登録すると、エミュレータで動くことがあります");
        goto fail;
    }
    /*
     * Linux 環境 (Alpine) の中にローダがあるもの (musl など。Android のローダと、同梱の glibc で動くものは除く)。
     * ld-musl は、無くても下で「Linux 環境が要る」と案内する
     */
    int in_rootfs = 0;
    if (in && in[0] && machine == MY_MACHINE && !contains(in, "/linker") && in[0] == '/') {
        char lp[MAXP];
        int glibc_ok = contains(in, "/ld-linux") && native_len && glibc_len;
        if (!glibc_ok && linux_len && join2(lp, linux_root, linux_len, in) && raccess(lp, 0) == 0) in_rootfs = 1;
    }
    if (in && machine == MY_MACHINE && (!in[0] || contains(in, "ld-musl") || in_rootfs)) {
        /*
         * 静的リンク (読み込み先なし) と、Linux 環境の中のローダを使うもの (musl など): proot (アプリの lib/ に
         * あるので実行できる) に動かしてもらう。proot は自分のローダでプログラムを読み込むので、作業領域の
         * ファイルでも動く。Linux 環境を使うときは、/data などはそのままの場所で見えるようにする
         */
        char cwd[MAXP], prb[MAXP], ldm[MAXP];
        static char *(*rgetcwd)(char *, size_t);
        if (!rgetcwd) rgetcwd = (char *(*)(char *, size_t)) next("getcwd");
        if (!native_len || !join2(prb, native_dir, native_len, "/libproot.so") || !rgetcwd || !rgetcwd(cwd, sizeof cwd))
            goto fail;
        int musl = in[0] != 0;
        if (musl && !in_rootfs) {
            const char *base = in;
            for (const char *t = in; *t; t++) if (*t == '/') base = t + 1;
            if (!linux_len || !join2(ldm, linux_root, linux_len, "/lib/") || !join2(ldm, ldm, slen(ldm), base)
                    || raccess(ldm, 0) != 0) {
                say(p, "musl (Alpine など) 用のプログラムです。動かすには Linux 環境が要ります (追加機能 → Linux の環境を入れてください)");
                goto fail;
            }
        }
        nv[j++] = prb;
        nv[j++] = "--kill-on-exit";
        if (musl) {
            nv[j++] = "--link2symlink";
            nv[j++] = "-r";
            nv[j++] = linux_root;
            nv[j++] = "-b"; nv[j++] = "/dev";
            nv[j++] = "-b"; nv[j++] = "/proc";
            nv[j++] = "-b"; nv[j++] = "/sys";
            nv[j++] = "-b"; nv[j++] = "/data";
            nv[j++] = "-b"; nv[j++] = "/storage";
            nv[j++] = "-b"; nv[j++] = "/system";
        }
        nv[j++] = "-w";
        nv[j++] = cwd;
        nv[j++] = m;
        for (int i = 1; i < argc; i++) nv[j++] = argv[i];
        nv[j] = NULL;
        real((L) prb, (L) nv, (L) env_without_preload(envp), 0, 0, 0);
        say(p, "proot で動かせませんでした");
        goto fail;
    }
    if (in && in[0] && machine == MY_MACHINE) {
        if (contains(in, "/linker")) {
            /* Android 用: Android のローダに読み込ませる (argv[0] は、ローダが本体の場所にする) */
            nv[j++] = in;
            nv[j++] = m;
            for (int i = 1; i < argc; i++) nv[j++] = argv[i];
            nv[j] = NULL;
            real((L) in, (L) nv, (L) envp, 0, 0, 0);
            say(p, "Android のローダ (linker) で動かせませんでした");
        } else if (contains(in, "/ld-linux") && (!native_len || !glibc_len)) {
            say(p, "glibc 用のプログラムです。新しいコマンドプロンプトを開いてから、もう一度実行してください");
        } else if (contains(in, "/ld-linux") && native_len && glibc_len) {
            /* glibc 用: 同梱の glibc のローダ。禁止されたシステムコールで落ちないよう、補助ライブラリも読ませる */
            if (!join2(lb, native_dir, native_len, "/libbrld.so") || !join2(pb, glibc_lib, glibc_len, "/libbrshim.so"))
                goto fail;
            if (raccess(pb, 0) != 0) {
                say(p, "glibc 用のプログラムです。glibc を準備しているところなので、少し待ってからもう一度実行してください (新しいコマンドプロンプトで)");
                goto fail;
            }
            nv[j++] = lb;
            nv[j++] = "--preload";
            nv[j++] = pb;
            nv[j++] = "--library-path";
            nv[j++] = glibc_lib;
            nv[j++] = m;
            for (int i = 1; i < argc; i++) nv[j++] = argv[i];
            nv[j] = NULL;
            real((L) lb, (L) nv, (L) envp, 0, 0, 0);
            say(p, "同梱の glibc のローダで動かせませんでした");
        }
        goto fail;
    }
    if (!in) {
        /* #! の無いテキスト (NUL を含まない) は sh のスクリプト */
        for (L i = 0; i < n; i++) if (head[i] == 0) goto fail;
        nv[j++] = "sh";
        nv[j++] = p;
        for (int i = 1; i < argc; i++) nv[j++] = argv[i];
        nv[j] = NULL;
        real((L) "/system/bin/sh", (L) nv, (L) envp, 0, 0, 0);
    }
fail:
    if (ep) *ep = saved;
    return r;
}


/* execv・execvp (/ を含む場所のとき) も、上の execve を通す */
L execv(const char *p, char *const argv[], L c, L d, L e, L f) {
    return execve(p, argv, environ, 0, 0, 0);
}
L execvp(const char *file, char *const argv[], L c, L d, L e, L f) {
    if (file && contains(file, "/")) return execve(file, argv, environ, 0, 0, 0);
    NEXT(execvp);
    return real((L) file, (L) argv, c, d, e, f);
}
