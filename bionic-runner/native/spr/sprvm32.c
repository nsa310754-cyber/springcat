/*
 * sprvm32 — SPR32 (Bionic Runner 独自の CPU、32bit) のプログラムを動かす (32bit の ARM の Android 用)
 *
 *   使い方: sprvm32 <SPR32 の ELF> [引数...]
 *
 * SPR32 の命令を 1 つずつ読んで実行する。SPR32 の呼び出し規約・データの形は Android の armeabi-v7a
 * (AAPCS、softfp) と同じにしてあるので、プログラムが使う libc などの関数は、端末の 32bit の bionic の
 * ものをそのまま呼ぶ (r0-r3 とスタックをそのまま渡す)。メモリも端末と同じ場所 (ポインタはそのまま使える)。
 *  - SPR32 のプログラムの命令は「実行できない」メモリに置く。bionic の側が SPR32 の関数を呼んだとき
 *    (qsort の比べる関数・pthread_create・atexit・signal など) は、そこで止まる (SIGSEGV) ので、
 *    それを受けて SPR32 の関数として動かし、結果を返す
 *  - setjmp・longjmp・vfork だけは、sprvm32 の中で SPR32 のために作り直したものを使う
 * 32bit のプログラムを動かせる端末 (/system/bin/linker がある端末) だけで動く。
 * 命令の一覧は native/spr/SPR32.md。
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>

#include "spr-atomic.h"

#if !defined(__arm__) || defined(__thumb__)
#error "sprvm32 は 32bit の ARM (armeabi-v7a) の ARM 命令 (-marm) で作ります"
#endif

#define EM_SPR32 0x5351
#define R_ABS32 2
#define R_GLOB_DAT 21
#define R_JUMP_SLOT 22
#define R_RELATIVE 23

typedef struct {
    uint32_t x[32];          /* x[31] は sp、x[14] は lr */
    uint64_t v[32];          /* 浮動小数点のレジスタ (float は下の 32bit) */
    uint32_t pc;
    int fn, fz, fc, fv;      /* フラグ N Z C V */
} Cpu;

/* ------------------------------------------------------------ 読み込んだプログラム */
static uint8_t *img_base;
static uint32_t img_lo, img_hi;        /* 命令のある範囲 (実行の印の付いた区切り) */
static const char *prog_name = "sprvm32";

static char ret_marker;                /* SPR32 の関数から bionic へ戻るときの印 (この場所) */
#define RET_MAGIC ((uint32_t)&ret_marker)

/* sprvm32 が自分で用意する関数 (setjmp など) と、見つからなかった関数 */
enum { B_SETJMP, B_SIGSETJMP, B_LONGJMP, B_SIGLONGJMP, B_VFORK, B_UNRESOLVED, B_COUNT = 64 };
static char builtin_slots[B_COUNT];
static const char *unresolved_name[B_COUNT];
static int unresolved_count;

static int in_code(uint32_t a) { return a >= img_lo && a < img_hi; }

static __thread uint32_t cur_guest_pc;    /* 止まったときの表示用 */

static void die(const char *fmt, const char *a)
{
    fprintf(stderr, "sprvm32: ");
    fprintf(stderr, fmt, a);
    fputc('\n', stderr);
    _exit(127);
}

/* ------------------------------------------------------------ bionic を呼ぶ (ARM のアセンブラ) */
/*
 * void spr_hostcall(void *fn, uint32_t *r, uint32_t guest_sp)
 * r[0..3] を r0-r3 に入れて fn を呼び、戻り値 (r0・r1) を r[0]・r[1] に書く。
 * スタックで渡す引数 (5 個目から・可変長の残り) のために、SPR32 の sp から 256 バイトを写してから呼ぶ。
 */
void spr_hostcall(void *fn, uint32_t *r, uint32_t guest_sp);
__asm__(
    ".text\n"
    ".arm\n"
    ".globl spr_hostcall\n"
    ".type spr_hostcall, %function\n"
    "spr_hostcall:\n"
    "  push {r4, r5, r6, r7, r11, lr}\n"
    "  mov r11, sp\n"
    "  sub sp, sp, #256\n"
    "  mov r4, r0\n"
    "  mov r5, r1\n"
    "  mov r3, #0\n"
    "1:\n"
    "  ldr r12, [r2, r3]\n"
    "  str r12, [sp, r3]\n"
    "  add r3, r3, #4\n"
    "  cmp r3, #256\n"
    "  blo 1b\n"
    "  ldr r0, [r5, #0]\n"
    "  ldr r1, [r5, #4]\n"
    "  ldr r2, [r5, #8]\n"
    "  ldr r3, [r5, #12]\n"
    "  blx r4\n"
    "  str r0, [r5, #0]\n"
    "  str r1, [r5, #4]\n"
    "  mov sp, r11\n"
    "  pop {r4, r5, r6, r7, r11, pc}\n"
    ".size spr_hostcall, .-spr_hostcall\n");

/*
 * bionic の側が SPR32 の関数を呼んだとき、SIGSEGV の受け手がここへ移す (r12 = SPR32 の関数)。
 * r0-r3 をスタックに積むと、呼んだ側がスタックに置いた 5 個目からの引数とつながる。
 * その場所を spr_callback に渡し、戻り値 (先頭の 2 つ) を r0・r1 に戻して帰る。
 */
void spr_cb_entry(void);
void spr_callback(uint32_t fn, uint32_t *args);
__asm__(
    ".text\n"
    ".arm\n"
    ".globl spr_cb_entry\n"
    ".type spr_cb_entry, %function\n"
    "spr_cb_entry:\n"
    "  push {r0, r1, r2, r3}\n"
    "  push {r11, lr}\n"
    "  mov r11, sp\n"
    "  mov r0, r12\n"
    "  add r1, sp, #8\n"
    "  bl spr_callback\n"
    "  ldr r0, [sp, #8]\n"
    "  ldr r1, [sp, #12]\n"
    "  pop {r11, lr}\n"
    "  add sp, sp, #16\n"
    "  bx lr\n"
    ".size spr_cb_entry, .-spr_cb_entry\n");

/* ------------------------------------------------------------ 命令の実行 */
static inline int32_t sx(uint32_t v, int bits) { return (int32_t)(v << (32 - bits)) >> (32 - bits); }

static int cond(const Cpu *c, int cc)
{
    switch (cc) {
    case 0: return c->fz;
    case 1: return !c->fz;
    case 2: return c->fc;
    case 3: return !c->fc;
    case 4: return c->fn;
    case 5: return !c->fn;
    case 6: return c->fv;
    case 7: return !c->fv;
    case 8: return c->fc && !c->fz;
    case 9: return !c->fc || c->fz;
    case 10: return c->fn == c->fv;
    case 11: return c->fn != c->fv;
    case 12: return !c->fz && c->fn == c->fv;
    case 13: return c->fz || c->fn != c->fv;
    case 14: return 1;
    }
    return 0;
}

/* 足し算 (繰り上がり付き) をしてフラグを決める。引き算は a + ~b + 1 */
static uint32_t addc(Cpu *c, uint32_t a, uint32_t b, int cin)
{
    uint64_t s = (uint64_t)a + b + (unsigned)cin;
    uint32_t r = (uint32_t)s;
    c->fn = r >> 31;
    c->fz = r == 0;
    c->fc = (int)(s >> 32);
    c->fv = (int)((~(a ^ b) & (a ^ r)) >> 31);
    return r;
}

static void fcmp(Cpu *c, double a, double b)
{
    /* ARM の VFP と同じ: 等しい 0110 / 小さい 1000 / 大きい 0010 / 比べられない (NaN) 0011 */
    if (a != a || b != b) { c->fn = 0; c->fz = 0; c->fc = 1; c->fv = 1; }
    else if (a == b) { c->fn = 0; c->fz = 1; c->fc = 1; c->fv = 0; }
    else if (a < b) { c->fn = 1; c->fz = 0; c->fc = 0; c->fv = 0; }
    else { c->fn = 0; c->fz = 0; c->fc = 1; c->fv = 0; }
}

static float vf(Cpu *c, int r) { float f; uint32_t u = (uint32_t)c->v[r]; memcpy(&f, &u, 4); return f; }
static double vd(Cpu *c, int r) { double d; memcpy(&d, &c->v[r], 8); return d; }
static void setf(Cpu *c, int r, float f) { uint32_t u; memcpy(&u, &f, 4); c->v[r] = u; }
static void setd(Cpu *c, int r, double d) { memcpy(&c->v[r], &d, 8); }

static uint32_t fcvtz(double d, int u)
{
    if (d != d)
        return 0;
    if (u) {
        if (d <= 0) return 0;
        if (d >= 4294967295.0) return UINT32_MAX;
        return (uint32_t)d;
    }
    if (d >= 2147483647.0) return (uint32_t)INT32_MAX;
    if (d <= -2147483648.0) return (uint32_t)INT32_MIN;
    return (uint32_t)(int32_t)d;
}

static void host_call(Cpu *c, uint32_t fn);
static int builtin(Cpu *c, int idx);

/* 飛び先 t へ。SPR32 の命令なら pc を変えて 1、bionic の関数を呼んだなら戻り先へ、戻る印なら 0 */
static int jump_to(Cpu *c, uint32_t t)
{
    if (t == RET_MAGIC)
        return 0;
    if (in_code(t)) {
        c->pc = t;
        return 1;
    }
    if (t >= (uint32_t)builtin_slots && t < (uint32_t)builtin_slots + B_COUNT) {
        if (!builtin(c, (int)(t - (uint32_t)builtin_slots)))
            return 1;   /* longjmp などは pc を自分で決める */
    } else
        host_call(c, t);
    /* 呼んだ関数から戻る: 戻り先は lr (x[14]) */
    if (c->x[14] == RET_MAGIC)
        return 0;
    c->pc = c->x[14];
    return 1;
}

/* このスレッドでいちばん内側の、動いている SPR32 の CPU (呼ばれた関数のスタックを決めるのに使う) */
static __thread Cpu *cur_cpu;

static void run_loop(Cpu *c);

static void run(Cpu *c)
{
    Cpu *outer = cur_cpu;
    cur_cpu = c;
    run_loop(c);
    cur_cpu = outer;
}

static void run_loop(Cpu *c)
{
    for (;;) {
        uint32_t pc = c->pc;
        uint32_t w = *(const uint32_t *)pc;
        unsigned op = w >> 24, d = (w >> 19) & 31, n = (w >> 14) & 31, m = (w >> 9) & 31, f = w & 511;
        int32_t imm = sx(w & 0x3fff, 14);
        uint32_t *x = c->x;
        cur_guest_pc = pc;
        c->pc = pc + 4;
        switch (op) {
        case 0x01: break;                                       /* NOP */
        case 0x02: c->pc = pc + ((uint32_t)sx(w & 0xffffff, 24) << 2); break;          /* B */
        case 0x03: x[14] = pc + 4; c->pc = pc + ((uint32_t)sx(w & 0xffffff, 24) << 2); break; /* BL */
        case 0x04: {                                            /* CB */
            uint32_t v = x[d];
            int t = n == 0 ? v == 0 : n == 1 ? v != 0 : n == 4 ? (int32_t)v <= 0 : 0;
            if (t) c->pc = pc + ((uint32_t)imm << 2);
            break;
        }
        case 0x05: if (!jump_to(c, x[n])) return; break;        /* BR */
        case 0x06: {                                            /* BLR */
            uint32_t t = x[n];
            x[14] = pc + 4;
            if (!jump_to(c, t)) return;
            break;
        }
        case 0x07: if (!jump_to(c, x[n])) return; break;        /* RET */
        case 0x08: if (cond(c, (int)d)) c->pc = pc + ((uint32_t)imm << 2); break;  /* BCC */
        case 0x10: {                                            /* ALU */
            uint32_t a = x[n], b = x[m], r;
            switch (f & 31) {
            case 0: r = a + b; break;
            case 1: r = a - b; break;
            case 2: r = a * b; break;
            case 3: {
                int32_t p = (int32_t)a, q = (int32_t)b;
                r = (uint32_t)(q == 0 ? 0 : (p == INT32_MIN && q == -1) ? p : p / q);
                break;
            }
            case 4: r = b ? a / b : 0; break;
            case 5: r = a & b; break;
            case 6: r = a | b; break;
            case 7: r = a ^ b; break;
            case 8: r = a << (b & 31); break;
            case 9: r = a >> (b & 31); break;
            case 10: r = (uint32_t)((int32_t)a >> (b & 31)); break;
            case 11: r = -a; break;
            case 12: r = ~a; break;
            case 13: r = (uint32_t)(((uint64_t)a * b) >> 32); break;   /* MULHU */
            case 14: r = addc(c, a, b, 0); break;                     /* ADDS */
            case 15: r = addc(c, a, b, c->fc); break;                 /* ADC */
            case 16: r = addc(c, a, ~b, 1); break;                    /* SUBS */
            case 17: r = addc(c, a, ~b, c->fc); break;                /* SBC */
            default: goto bad;
            }
            x[d] = r;
            break;
        }
        case 0x11: x[d] = x[n] + (uint32_t)imm; break;          /* ADDI */
        case 0x13: {                                            /* SHI */
            unsigned amt = f & 31, kind = (f >> 6) & 3;
            uint32_t a = x[n];
            x[d] = kind == 0 ? a << amt : kind == 1 ? a >> amt : (uint32_t)((int32_t)a >> amt);
            break;
        }
        case 0x14: {                                            /* EXT */
            uint32_t a = x[n];
            switch (f) {
            case 0: case 6: x[d] = (uint32_t)(int32_t)(int8_t)a; break;
            case 1: case 7: x[d] = (uint32_t)(int32_t)(int16_t)a; break;
            case 2: case 5: x[d] = a; break;
            case 3: x[d] = (uint8_t)a; break;
            case 4: x[d] = (uint16_t)a; break;
            default: goto bad;
            }
            break;
        }
        case 0x15: x[d] = (uint32_t)imm; break;                 /* LI */
        case 0x16: x[d] = *(const uint32_t *)(pc + 4); c->pc = pc + 8; break;   /* LIW */
        case 0x1b: x[d] = (uint32_t)cond(c, (int)(f & 15)); break;              /* CSET */
        case 0x1c:                                              /* FCMP */
            if (f & 8) fcmp(c, vd(c, n), (f & 32) ? 0.0 : vd(c, m));
            else fcmp(c, vf(c, n), (f & 32) ? 0.0f : vf(c, m));
            break;
#define EA (x[n] + (uint32_t)imm)
        case 0x20: x[d] = *(const uint8_t *)EA; break;
        case 0x21: x[d] = (uint32_t)(int32_t)*(const int8_t *)EA; break;
        case 0x22: { uint16_t t; memcpy(&t, (void *)EA, 2); x[d] = t; break; }
        case 0x23: { int16_t t; memcpy(&t, (void *)EA, 2); x[d] = (uint32_t)(int32_t)t; break; }
        case 0x24: memcpy(&x[d], (void *)EA, 4); break;
        case 0x28: *(uint8_t *)EA = (uint8_t)x[d]; break;
        case 0x29: { uint16_t t = (uint16_t)x[d]; memcpy((void *)EA, &t, 2); break; }
        case 0x2a: memcpy((void *)EA, &x[d], 4); break;
        case 0x2c: { uint32_t t; memcpy(&t, (void *)EA, 4); c->v[d] = t; break; }
        case 0x2d: memcpy(&c->v[d], (void *)EA, 8); break;
        case 0x30: { uint32_t t = (uint32_t)c->v[d]; memcpy((void *)EA, &t, 4); break; }
        case 0x31: memcpy((void *)EA, &c->v[d], 8); break;
#undef EA
        case 0x40: {                                            /* FALU */
            if (f & 8) {
                double a = vd(c, n), b = vd(c, m), r;
                switch (f & 7) {
                case 0: r = a + b; break; case 1: r = a - b; break;
                case 2: r = a * b; break; case 3: r = a / b; break;
                case 4: r = -a; break; default: goto bad;
                }
                setd(c, d, r);
            } else {
                float a = vf(c, n), b = vf(c, m), r;
                switch (f & 7) {
                case 0: r = a + b; break; case 1: r = a - b; break;
                case 2: r = a * b; break; case 3: r = a / b; break;
                case 4: r = -a; break; default: goto bad;
                }
                setf(c, d, r);
            }
            break;
        }
        case 0x41: c->v[d] = c->v[n]; break;                    /* FMOV */
        case 0x42: if (f == 0) setd(c, d, (double)vf(c, n)); else setf(c, d, (float)vd(c, n)); break;
        case 0x43: {                                            /* SCVTF */
            uint32_t a = x[n];
            if (f & 4) setd(c, d, (f & 1) ? (double)a : (double)(int32_t)a);
            else setf(c, d, (f & 1) ? (float)a : (float)(int32_t)a);
            break;
        }
        case 0x44:                                              /* FCVTZ */
            x[d] = fcvtz((f & 4) ? vd(c, n) : (double)vf(c, n), f & 1);
            break;
        case 0x46: x[d] = (uint32_t)(c->v[n] >> ((f & 1) * 32)); break;          /* VMOVW */
        case 0x47:                                              /* VINSW */
            if (f & 1) c->v[d] = (c->v[d] & 0xffffffffu) | (uint64_t)x[n] << 32;
            else c->v[d] = (c->v[d] & ~(uint64_t)0xffffffffu) | x[n];
            break;
        case 0x50: x[d] = pc + 4 + *(const uint32_t *)(pc + 4); c->pc = pc + 8; break;  /* ADR */
        case 0x51: memcpy(&x[d], (void *)(pc + 4 + *(const uint32_t *)(pc + 4)), 4);   /* LDPC */
                   c->pc = pc + 8; break;
        default:
        bad:
            fprintf(stderr, "sprvm32: %s: 知らない命令 %08x (場所 0x%x)\n", prog_name, (unsigned)w,
                    (unsigned)(pc - (uint32_t)img_base));
            _exit(132);
        }
    }
}

/* ------------------------------------------------------------ bionic との行き来 */
static void host_call(Cpu *c, uint32_t fn)
{
    uint32_t r[4];
    memcpy(r, c->x, sizeof r);
    /* bionic の関数は sprvm32 自身のスタックで動く。SPR32 のスタックの sp より下は空いたまま */
    spr_hostcall((void *)fn, r, c->x[31]);
    c->x[0] = r[0];
    c->x[1] = r[1];
}

#define GUEST_STACK (8u << 20)
#define STACK_PAD 4096   /* sp の上に、写すための余白 (spr_hostcall が 256 バイト読む) */
#define CB_STACK_ARGS 64 /* bionic から呼ばれたとき、スタックの引数を写す大きさ */

static pthread_key_t stack_key;

static uint32_t new_stack(size_t size)
{
    uint8_t *p = mmap(NULL, size + STACK_PAD, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (p == MAP_FAILED)
        die("SPR32 のスタックを用意できません%s", "");
    return ((uint32_t)p + size) & ~(uint32_t)15;
}

static void free_stack(void *top)
{
    uint32_t t = (uint32_t)top;
    munmap((void *)(t - (1u << 20)), (1u << 20) + STACK_PAD);
}

/* SPR32 の関数 fn を呼ぶ。args は r0-r3 とそれに続くスタックの引数 (戻り値は args[0]・args[1] に) */
static void call_guest(uint32_t fn, uint32_t *args)
{
    Cpu c;
    uint32_t sp;
    if (cur_cpu) {
        /* 動いている SPR32 の関数のスタックの下を使う (SPR32 の sp より下は使われていない) */
        sp = (cur_cpu->x[31] - 512) & ~(uint32_t)15;
    } else {
        /* このスレッドで SPR32 が動いていない (pthread_create で作られたスレッドなど): スレッドごとのスタック */
        sp = (uint32_t)pthread_getspecific(stack_key);
        if (!sp) {
            sp = new_stack(1u << 20);
            pthread_setspecific(stack_key, (void *)sp);
        }
    }
    sp -= CB_STACK_ARGS;
    memcpy((void *)sp, args + 4, CB_STACK_ARGS);
    memset(&c, 0, sizeof c);
    memcpy(c.x, args, 4 * 4);
    c.x[31] = sp;
    c.x[14] = RET_MAGIC;
    c.pc = fn;
    {
        uint32_t saved_pc = cur_guest_pc;
        run(&c);
        cur_guest_pc = saved_pc;
    }
    args[0] = c.x[0];
    args[1] = c.x[1];
}

void spr_callback(uint32_t fn, uint32_t *args)
{
    call_guest(fn, args);
}

static uint32_t call0(uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2)
{
    uint32_t a[4 + CB_STACK_ARGS / 4];
    memset(a, 0, sizeof a);
    a[0] = a0;
    a[1] = a1;
    a[2] = a2;
    call_guest(fn, a);
    return a[0];
}

static struct sigaction old_segv;

static void on_segv(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = ctx;
    uint32_t pc = uc->uc_mcontext.arm_pc;
    if (in_code(pc)) {
        /* bionic の側が SPR32 の関数を呼んだ: spr_cb_entry に動かしてもらう (ARM 命令で) */
        uc->uc_mcontext.arm_ip = pc;   /* r12 */
        uc->uc_mcontext.arm_pc = (uint32_t)spr_cb_entry;
        uc->uc_mcontext.arm_cpsr &= ~(uint32_t)(1u << 5);   /* Thumb の印を消す */
        return;
    }
    {
        char buf[200];
        int len = snprintf(buf, sizeof buf, "sprvm32: %s: メモリの読み書きで止まりました (場所 %p、SPR32 の命令 0x%x)\n",
                           prog_name, si->si_addr,
                           (unsigned)(cur_guest_pc ? cur_guest_pc - (uint32_t)img_base : 0));
        if (len > 0) write(2, buf, (size_t)len);
    }
    sigaction(SIGSEGV, &old_segv, NULL);
    (void)sig;
}

/* ------------------------------------------------------------ sprvm32 が用意する関数 */
/*
 * setjmp の置き場所 (bionic の jmp_buf は 256 バイト): [0..8) r4-r11, [8] sp, [9] lr,
 * [10..26) v8-v15, [26] 合図 (sigsetjmp で信号の印を保存したか), [27..29) 信号の印
 */
static int builtin(Cpu *c, int idx)
{
    uint32_t *jb = (uint32_t *)c->x[0];
    switch (idx) {
    case B_SIGSETJMP:
        jb[26] = c->x[1] != 0;
        if (c->x[1]) {
            sigset_t s;
            sigprocmask(SIG_BLOCK, NULL, &s);
            memcpy(&jb[27], &s, sizeof s < 8 ? sizeof s : 8);
        }
        /* fall through */
    case B_SETJMP: {
        int i;
        if (idx == B_SETJMP) jb[26] = 0;
        for (i = 0; i < 8; i++) jb[i] = c->x[4 + i];
        jb[8] = c->x[31];
        jb[9] = c->x[14];
        memcpy(&jb[10], &c->v[8], 8 * 8);
        c->x[0] = 0;
        return 1;
    }
    case B_LONGJMP:
    case B_SIGLONGJMP: {
        int i;
        int val = (int)c->x[1];
        if (jb[26]) {
            sigset_t s;
            memset(&s, 0, sizeof s);
            memcpy(&s, &jb[27], sizeof s < 8 ? sizeof s : 8);
            sigprocmask(SIG_SETMASK, &s, NULL);
        }
        for (i = 0; i < 8; i++) c->x[4 + i] = jb[i];
        c->x[31] = jb[8];
        c->x[14] = jb[9];
        memcpy(&c->v[8], &jb[10], 8 * 8);
        c->x[0] = val ? (uint32_t)val : 1;
        if (c->x[14] == RET_MAGIC)
            die("longjmp の戻り先がありません%s", "");
        c->pc = c->x[14];
        return 0;
    }
    case B_VFORK:
        /* vfork は戻り先のスタックを親と子で分け合うので、ここでは fork にする */
        c->x[0] = (uint32_t)fork();
        return 1;
    default:
        if (idx >= B_UNRESOLVED) {
            const char *nm = unresolved_name[idx] ? unresolved_name[idx] : "?";
            fprintf(stderr, "sprvm32: %s: 関数 %s が端末の bionic に見つかりません\n", prog_name, nm);
            _exit(127);
        }
    }
    return 1;
}

/* ------------------------------------------------------------ 読み込み */
static void *handles[32];
static int nhandles;

/* bionic では crtbegin (プログラムの側) に入っていて、libc.so には無い関数 */
extern int __cxa_atexit(void (*)(void *), void *, void *);
extern int __register_atfork(void (*)(void), void (*)(void), void (*)(void), void *);
static char sprvm_dso;
static int spr_atexit(void (*fn)(void)) { return __cxa_atexit((void (*)(void *))fn, NULL, &sprvm_dso); }
static int spr_pthread_atfork(void (*a)(void), void (*b)(void), void (*c)(void))
{
    return __register_atfork(a, b, c, &sprvm_dso);
}

static uint32_t resolve(const char *name, int weak)
{
    if (!strcmp(name, "atexit"))
        return (uint32_t)spr_atexit;
    if (!strcmp(name, "pthread_atfork"))
        return (uint32_t)spr_pthread_atfork;
    static const struct { const char *n; int b; } own[] = {
        {"setjmp", B_SETJMP}, {"_setjmp", B_SETJMP}, {"sigsetjmp", B_SIGSETJMP},
        {"longjmp", B_LONGJMP}, {"_longjmp", B_LONGJMP}, {"siglongjmp", B_SIGLONGJMP},
        {"vfork", B_VFORK},
    };
    void *p;
    int i;
    for (i = 0; i < (int)(sizeof own / sizeof own[0]); i++)
        if (!strcmp(name, own[i].n))
            return (uint32_t)&builtin_slots[own[i].b];
    p = spr_atomic_lookup(name);   /* __atomic_* (C11 の stdatomic.h) は sprvm が用意する */
    if (!p)
        p = dlsym(RTLD_DEFAULT, name);
    for (i = 0; !p && i < nhandles; i++)
        p = dlsym(handles[i], name);
    if (p)
        return (uint32_t)p;
    if (weak)
        return 0;
    i = B_UNRESOLVED + unresolved_count;
    if (i >= B_COUNT)
        i = B_COUNT - 1;
    else
        unresolved_count++;
    unresolved_name[i] = name;
    return (uint32_t)&builtin_slots[i];
}

static uint32_t init_array, init_count, fini_array, fini_count;

static void run_fini(void)
{
    uint32_t i;
    for (i = fini_count; i > 0; i--) {
        uint32_t fn = ((uint32_t *)fini_array)[i - 1];
        if (fn && fn != (uint32_t)-1)
            call0(fn, 0, 0, 0);
    }
}

static uint32_t load(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    uint8_t *file;
    Elf32_Ehdr *eh;
    Elf32_Phdr *ph;
    uint32_t lo = UINT32_MAX, hi = 0;
    int i;
    Elf32_Dyn *dyn = NULL;

    if (fd < 0 || fstat(fd, &st) != 0)
        die("%s を開けません", path);
    file = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (file == MAP_FAILED || st.st_size < (off_t)sizeof(Elf32_Ehdr))
        die("%s を読めません", path);
    eh = (Elf32_Ehdr *)file;
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS32 ||
        eh->e_machine != EM_SPR32)
        die("%s は SPR32 のプログラムではありません", path);
    ph = (Elf32_Phdr *)(file + eh->e_phoff);
    for (i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_vaddr < lo) lo = ph[i].p_vaddr;
        if (ph[i].p_vaddr + ph[i].p_memsz > hi) hi = ph[i].p_vaddr + ph[i].p_memsz;
    }
    lo &= ~(uint32_t)0xffff;
    /* 実行の印は付けない (bionic の側から SPR32 の関数が呼ばれたことに気づくため) */
    img_base = mmap(NULL, (size_t)(hi - lo), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (img_base == MAP_FAILED)
        die("%s のためのメモリが足りません", path);
    img_base -= lo;
    img_lo = UINT32_MAX;
    img_hi = 0;
    for (i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type == PT_DYNAMIC)
            dyn = (Elf32_Dyn *)(img_base + ph[i].p_vaddr);
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_offset + ph[i].p_filesz > (uint32_t)st.st_size)
            die("%s が途中で切れています", path);
        memcpy(img_base + ph[i].p_vaddr, file + ph[i].p_offset, ph[i].p_filesz);
        if (ph[i].p_flags & PF_X) {
            uint32_t a = (uint32_t)img_base + ph[i].p_vaddr, b = a + ph[i].p_memsz;
            if (a < img_lo) img_lo = a;
            if (b > img_hi) img_hi = b;
        }
    }
    if (!dyn)
        die("%s に動的リンクの情報がありません", path);
    {
        Elf32_Rel *rel = NULL, *jmprel = NULL;
        uint32_t relsz = 0, pltsz = 0;
        Elf32_Sym *symtab = NULL;
        const char *strtab = NULL;
        Elf32_Dyn *e;
        for (e = dyn; e->d_tag != DT_NULL; e++) {
            switch (e->d_tag) {
            case DT_REL: rel = (Elf32_Rel *)(img_base + e->d_un.d_ptr); break;
            case DT_RELSZ: relsz = e->d_un.d_val; break;
            case DT_JMPREL: jmprel = (Elf32_Rel *)(img_base + e->d_un.d_ptr); break;
            case DT_PLTRELSZ: pltsz = e->d_un.d_val; break;
            case DT_SYMTAB: symtab = (Elf32_Sym *)(img_base + e->d_un.d_ptr); break;
            case DT_STRTAB: strtab = (const char *)(img_base + e->d_un.d_ptr); break;
            case DT_INIT_ARRAY: init_array = (uint32_t)(img_base + e->d_un.d_ptr); break;
            case DT_INIT_ARRAYSZ: init_count = e->d_un.d_val / 4; break;
            case DT_FINI_ARRAY: fini_array = (uint32_t)(img_base + e->d_un.d_ptr); break;
            case DT_FINI_ARRAYSZ: fini_count = e->d_un.d_val / 4; break;
            }
        }
        /* DT_NEEDED のライブラリ (-lz など) を開いておく */
        for (e = dyn; strtab && e->d_tag != DT_NULL; e++) {
            if (e->d_tag == DT_NEEDED && nhandles < 32) {
                const char *nm = strtab + e->d_un.d_val;
                void *h = dlopen(nm, RTLD_NOW | RTLD_GLOBAL);
                if (h) handles[nhandles++] = h;
                else if (strcmp(nm, "libc.so") && strcmp(nm, "libm.so") && strcmp(nm, "libdl.so"))
                    fprintf(stderr, "sprvm32: ライブラリ %s を開けませんでした: %s\n", nm, dlerror());
            }
        }
        for (i = 0; i < 2; i++) {
            Elf32_Rel *r = i ? jmprel : rel;
            uint32_t k, cnt = (i ? pltsz : relsz) / sizeof(Elf32_Rel);
            for (k = 0; r && k < cnt; k++) {
                uint32_t *where = (uint32_t *)(img_base + r[k].r_offset);
                uint32_t type = ELF32_R_TYPE(r[k].r_info), si = ELF32_R_SYM(r[k].r_info);
                uint32_t s = 0;
                if (si && symtab) {
                    Elf32_Sym *sym = &symtab[si];
                    if (sym->st_shndx != SHN_UNDEF)
                        s = (uint32_t)img_base + sym->st_value;
                    else
                        s = resolve(strtab + sym->st_name, ELF32_ST_BIND(sym->st_info) == STB_WEAK);
                }
                switch (type) {
                case R_RELATIVE: *where += (uint32_t)img_base; break;
                case R_ABS32: *where += s; break;
                case R_GLOB_DAT:
                case R_JUMP_SLOT: *where = s; break;
                case 0: break;
                default: {
                    char t[16];
                    snprintf(t, sizeof t, "%u", (unsigned)type);
                    die("知らない再配置 %s", t);
                }
                }
            }
        }
    }
    {
        uint32_t entry = (uint32_t)img_base + eh->e_entry;
        munmap(file, (size_t)st.st_size);
        return entry;
    }
}

int main(int argc, char **argv)
{
    uint32_t entry, i;
    struct sigaction sa;
    Cpu c;
    extern char **environ;

    if (argc < 2) {
        fprintf(stderr, "使い方: sprvm32 <SPR32 のプログラム> [引数...]\n");
        return 2;
    }
    prog_name = argv[1];
    pthread_key_create(&stack_key, free_stack);
    {
        /* よく使うライブラリは、-l を付けなくても使えるよう先に開いておく (無ければ飛ばす) */
        static const char *libs[] = {"libm.so", "libz.so", "liblog.so", "libandroid.so", "libdl.so"};
        for (i = 0; i < sizeof libs / sizeof libs[0]; i++) {
            void *h = dlopen(libs[i], RTLD_NOW | RTLD_GLOBAL);
            if (h) handles[nhandles++] = h;
        }
    }
    entry = load(argv[1]);

    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &old_segv);

    memset(&c, 0, sizeof c);
    c.x[31] = new_stack(GUEST_STACK);
    for (i = 0; i < init_count; i++) {
        uint32_t fn = ((uint32_t *)init_array)[i];
        if (fn && fn != (uint32_t)-1)
            call0(fn, (uint32_t)(argc - 1), (uint32_t)(argv + 1), (uint32_t)environ);
    }
    if (fini_count)
        atexit(run_fini);
    c.x[0] = (uint32_t)(argc - 1);
    c.x[1] = (uint32_t)(argv + 1);
    c.x[2] = (uint32_t)environ;
    c.x[14] = RET_MAGIC;
    c.pc = entry;
    run(&c);
    /* _start は exit を呼ぶので、ここへは来ない。来たら main の戻り値で終わる */
    return (int)c.x[0];
}
