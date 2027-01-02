/*
 * brwx: Java (HotSpot) などの JIT を、メモリの実行を禁じた端末でも動かすための補助ライブラリ。
 * Linux 環境 (Alpine, musl) の中で LD_PRELOAD で読み込ませる (/usr/local/bin/java の包みが付ける)。
 *
 * 一部の端末 (Android の新しい版・メーカーの設定・GrapheneOS など) は、アプリが「名前の無いメモリ」
 * (malloc や mmap(MAP_ANONYMOUS) で取ったもの) を実行できる形にすることを禁じている (SELinux の execmem)。
 * HotSpot は起動するとすぐ、その形のメモリを作れるかを確かめ、できなければ
 *   "Failed to mark memory page as executable - check if grsecurity/PaX is enabled"
 * と出して終わる。
 *
 * 一方、memfd (メモリの中のファイル) を共有で割り当てたメモリは「ファイル」の扱いなので、
 * 実行できる形にしてよい (Android の ART の JIT も同じ仕組みを使う)。そこで mmap と mprotect で
 * 実行の印 (PROT_EXEC) が断られたときだけ、その範囲を memfd の共有のメモリに置き換えてやり直す。
 * 中身は写してから置き換えるので、プログラムからは同じメモリに見える。断られなければ何もしない。
 *
 * 置き換えたメモリは、fork した子とも共有になる (HotSpot は子プロセスを posix_spawn で作るので困らない)。
 * libc にはつながず (どの libc の中でも読み込めるように)、システムコールを直接呼ぶ。64bit の CPU だけ。
 * 環境変数 BRWX_FORCE=1 のときは、断られていなくても置き換える (この仕組みの試験用)。
 */
#include <stddef.h>
#include <sys/types.h>

#define PROT_READ 1
#define PROT_EXEC 4
#define MAP_SHARED 0x01
#define MAP_PRIVATE 0x02
#define MAP_FIXED 0x10
#define MAP_ANONYMOUS 0x20
#define EPERM 1
#define EACCES 13
#define MFD_CLOEXEC 1U

#if defined(__aarch64__)
#define NR_mmap 222
#define NR_mprotect 226
#define NR_memfd_create 279
#define NR_ftruncate 46
#define NR_pwrite64 68
#define NR_close 57
static long sys6(long n, long a, long b, long c, long d, long e, long f) {
    register long x8 __asm__("x8") = n;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    register long x4 __asm__("x4") = e;
    register long x5 __asm__("x5") = f;
    __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
    return x0;
}
#elif defined(__x86_64__)
#define NR_mmap 9
#define NR_mprotect 10
#define NR_memfd_create 319
#define NR_ftruncate 77
#define NR_pwrite64 18
#define NR_close 3
static long sys6(long n, long a, long b, long c, long d, long e, long f) {
    long ret;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}
#else
#error "64bit の ARM と x86_64 だけ"
#endif

/* errno は libc のもの (musl も glibc もこの関数を持つ) */
extern int *__errno_location(void);
extern char **environ;

extern unsigned long getauxval(unsigned long type);
static long page_size = 0;

static void init_page(void) {
    if (!page_size) {
        page_size = (long) getauxval(6 /* AT_PAGESZ */);
        if (page_size < 4096) page_size = 4096;
    }
}

static int force(void) {
    static int v = -1;
    if (v < 0) {
        v = 0;
        if (environ) {
            for (char **e = environ; *e; e++) {
                const char *s = *e, *k = "BRWX_FORCE=1";
                while (*k && *s == *k) { s++; k++; }
                if (!*k && !*s) { v = 1; break; }
            }
        }
    }
    return v;
}

static int denied(long r) {
    return r == -EACCES || r == -EPERM;
}

static int all_zero(const unsigned char *p, long n) {
    const unsigned long *w = (const unsigned long *) p;
    for (long i = 0; i < n / (long) sizeof(long); i++) if (w[i]) return 0;
    return 1;
}

/* [addr, addr+len) を、同じ中身の memfd の共有のメモリに置き換える。copy が 0 なら中身は 0 のまま */
static long remap_shared(void *addr, size_t len, int prot, int flags, int copy) {
    init_page();
    long fd = sys6(NR_memfd_create, (long) "brwx", MFD_CLOEXEC, 0, 0, 0, 0);
    if (fd < 0) return fd;
    long r = sys6(NR_ftruncate, fd, (long) len, 0, 0, 0, 0);
    if (r == 0 && copy) {
        const unsigned char *p = addr;
        for (size_t off = 0; off < len && r == 0; off += page_size) {
            if (all_zero(p + off, page_size)) continue; /* 0 のページは写さない (メモリを使わないため) */
            long w = sys6(NR_pwrite64, fd, (long) (p + off), page_size, (long) off, 0, 0);
            if (w != page_size) r = w < 0 ? w : -EACCES;
        }
    }
    if (r == 0) {
        flags = (flags & ~(MAP_PRIVATE | MAP_ANONYMOUS)) | MAP_SHARED;
        r = sys6(NR_mmap, (long) addr, (long) len, prot, flags, fd, 0);
    }
    sys6(NR_close, fd, 0, 0, 0, 0, 0);
    return r;
}

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    long r;
    int anon_exec = (prot & PROT_EXEC) && (flags & MAP_ANONYMOUS) && !(flags & MAP_SHARED);
    if (anon_exec && force()) r = -EACCES;
    else r = sys6(NR_mmap, (long) addr, (long) len, prot, flags, fd, (long) off);
    if (anon_exec && denied(r)) {
        long r2 = remap_shared(addr, len, prot, flags, 0);
        if (r2 >= 0 || r2 < -4095) r = r2;
    }
    if (r < 0 && r > -4096) {
        *__errno_location() = (int) -r;
        return (void *) -1;
    }
    return (void *) r;
}

void *mmap64(void *addr, size_t len, int prot, int flags, int fd, off_t off) {
    return mmap(addr, len, prot, flags, fd, off);
}

int mprotect(void *addr, size_t len, int prot) {
    long r;
    init_page();
    if ((prot & PROT_EXEC) && force()) r = -EACCES;
    else r = sys6(NR_mprotect, (long) addr, (long) len, prot, 0, 0, 0);
    if ((prot & PROT_EXEC) && denied(r) && ((unsigned long) addr & (page_size - 1)) == 0) {
        size_t n = (len + page_size - 1) & ~(size_t) (page_size - 1);
        /* 中身を読めるようにしてから写す (実行の印が無ければ断られない) */
        long q = sys6(NR_mprotect, (long) addr, (long) n, PROT_READ, 0, 0, 0);
        if (q == 0) {
            long m = remap_shared(addr, n, prot, MAP_FIXED, 1);
            r = (m == (long) addr) ? 0 : (m < 0 ? m : -EACCES);
        }
    }
    if (r < 0) {
        *__errno_location() = (int) -r;
        return -1;
    }
    return 0;
}
