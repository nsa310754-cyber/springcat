/*
 * sprvm — SPR64 (Bionic Runner 独自の CPU) のプログラムを動かす (64bit の ARM の Android 用)
 *
 *   使い方: sprvm <SPR64 の ELF> [引数...]
 *
 * SPR64 の命令を 1 つずつ読んで実行する。SPR64 の呼び出し規約・データの形は Android の arm64
 * (AAPCS64) と同じにしてあるので、プログラムが使う libc などの関数は、端末の bionic のものを
 * そのまま呼ぶ (引数のレジスタをそのまま渡す)。メモリも端末と同じ場所 (ポインタはそのまま使える)。
 *  - SPR64 のプログラムの命令は「実行できない」メモリに置く。bionic の側が SPR64 の関数を呼んだとき
 *    (qsort の比べる関数・pthread_create・atexit・signal など) は、そこで止まる (SIGSEGV) ので、
 *    それを受けて SPR64 の関数として動かし、結果を返す
 *  - setjmp・longjmp・vfork だけは、sprvm の中で SPR64 のために作り直したものを使う
 * 命令の一覧は native/spr/SPR64.md。
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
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

#ifndef __aarch64__
#error "sprvm は 64bit の ARM (arm64-v8a) 用です"
#endif

#define EM_SPR64 0x5350
#define R_ABS64 257
#define R_GLOB_DAT 1025
#define R_JUMP_SLOT 1026
#define R_RELATIVE 1027

typedef struct {
    uint64_t x[32];          /* x[31] は sp */
    uint64_t v[32][2];       /* 128bit のレジスタ (下位が [0]) */
    uint64_t pc;
} Cpu;

/* bionic の関数を呼ぶときに渡すレジスタ (spr_hostcall と spr_cb_entry が使う形) */
typedef struct {
    uint64_t x[10];          /* x0-x8 (x8 は構造体を返す場所)、[9] は詰め物 */
    uint64_t v[8][2];        /* q0-q7 */
} Regs;

/* ------------------------------------------------------------ 読み込んだプログラム */
static uint8_t *img_base;
static uint64_t img_lo, img_hi;        /* 命令のある範囲 (実行の印の付いた区切り) */
static uint64_t img_start, img_end;    /* 全体 */
static const char *prog_name = "sprvm";

#define RET_MAGIC 0x5350525e5e5e5e00ull  /* SPR64 の関数から bionic へ戻るときの印 */

/* sprvm が自分で用意する関数 (setjmp など) と、見つからなかった関数 */
enum { B_SETJMP, B_SIGSETJMP, B_LONGJMP, B_SIGLONGJMP, B_VFORK, B_UNRESOLVED, B_COUNT = 64 };
static char builtin_slots[B_COUNT];
static const char *unresolved_name[B_COUNT];
static int unresolved_count;

static int in_code(uint64_t a) { return a >= img_lo && a < img_hi; }

static __thread uint64_t cur_guest_pc;    /* 止まったときの表示用 */

static void die(const char *fmt, const char *a)
{
    fprintf(stderr, "sprvm: ");
    fprintf(stderr, fmt, a);
    fputc('\n', stderr);
    _exit(127);
}

/* ------------------------------------------------------------ bionic を呼ぶ (arm64 のアセンブラ) */
/*
 * void spr_hostcall(void *fn, Regs *r, uint64_t guest_sp)
 * x0-x8・q0-q7 を r から入れて fn を呼び、戻り値 (x0・x1・q0-q3) を r に書く。
 * スタックで渡す引数 (9 個目から・可変長の残り) のために、SPR64 の sp から 256 バイトを写してから呼ぶ。
 */
void spr_hostcall(void *fn, Regs *r, uint64_t guest_sp);
__asm__(
    ".text\n"
    ".globl spr_hostcall\n"
    ".type spr_hostcall, %function\n"
    "spr_hostcall:\n"
    "  stp x29, x30, [sp, #-48]!\n"
    "  mov x29, sp\n"
    "  stp x19, x20, [sp, #16]\n"
    "  str x21, [sp, #32]\n"
    "  mov x19, x0\n"
    "  mov x20, x1\n"
    "  sub sp, sp, #256\n"
    "  mov x9, #0\n"
    "  mov x12, sp\n"
    "1:\n"
    "  ldp x10, x11, [x2], #16\n"
    "  stp x10, x11, [x12], #16\n"
    "  add x9, x9, #16\n"
    "  cmp x9, #256\n"
    "  b.lo 1b\n"
    "  ldp q0, q1, [x20, #80]\n"
    "  ldp q2, q3, [x20, #112]\n"
    "  ldp q4, q5, [x20, #144]\n"
    "  ldp q6, q7, [x20, #176]\n"
    "  ldp x0, x1, [x20, #0]\n"
    "  ldp x2, x3, [x20, #16]\n"
    "  ldp x4, x5, [x20, #32]\n"
    "  ldp x6, x7, [x20, #48]\n"
    "  ldr x8, [x20, #64]\n"
    "  blr x19\n"
    "  stp x0, x1, [x20, #0]\n"
    "  stp q0, q1, [x20, #80]\n"
    "  stp q2, q3, [x20, #112]\n"
    "  mov sp, x29\n"
    "  ldp x19, x20, [sp, #16]\n"
    "  ldr x21, [sp, #32]\n"
    "  ldp x29, x30, [sp], #48\n"
    "  ret\n"
    ".size spr_hostcall, .-spr_hostcall\n");

/*
 * bionic の側が SPR64 の関数を呼んだとき、SIGSEGV の受け手がここへ移す (x16 = SPR64 の関数)。
 * 引数のレジスタを Regs に並べて spr_callback を呼び、戻り値を戻して元へ帰る。
 */
void spr_cb_entry(void);
void spr_callback(uint64_t fn, Regs *r);
__asm__(
    ".text\n"
    ".globl spr_cb_entry\n"
    ".type spr_cb_entry, %function\n"
    "spr_cb_entry:\n"
    "  stp x29, x30, [sp, #-224]!\n"
    "  mov x29, sp\n"
    "  stp x0, x1, [sp, #16]\n"
    "  stp x2, x3, [sp, #32]\n"
    "  stp x4, x5, [sp, #48]\n"
    "  stp x6, x7, [sp, #64]\n"
    "  str x8, [sp, #80]\n"
    "  stp q0, q1, [sp, #96]\n"
    "  stp q2, q3, [sp, #128]\n"
    "  stp q4, q5, [sp, #160]\n"
    "  stp q6, q7, [sp, #192]\n"
    "  mov x0, x16\n"
    "  add x1, sp, #16\n"
    "  bl spr_callback\n"
    "  ldp x0, x1, [sp, #16]\n"
    "  ldp q0, q1, [sp, #96]\n"
    "  ldp q2, q3, [sp, #128]\n"
    "  ldp x29, x30, [sp], #224\n"
    "  ret\n"
    ".size spr_cb_entry, .-spr_cb_entry\n");

/* ------------------------------------------------------------ 命令の実行 */
static inline int64_t sx(uint64_t v, int bits) { return (int64_t)(v << (64 - bits)) >> (64 - bits); }

static int cond_int(int c, uint64_t a, uint64_t b, int w)
{
    if (w) {
        uint32_t ua = (uint32_t)a, ub = (uint32_t)b;
        int32_t sa = (int32_t)ua, sb = (int32_t)ub;
        switch (c) {
        case 0: return ua == ub;  case 1: return ua != ub;
        case 2: return ua >= ub;  case 3: return ua < ub;
        case 8: return ua > ub;   case 9: return ua <= ub;
        case 10: return sa >= sb; case 11: return sa < sb;
        case 12: return sa > sb;  case 13: return sa <= sb;
        }
    } else {
        int64_t sa = (int64_t)a, sb = (int64_t)b;
        switch (c) {
        case 0: return a == b;    case 1: return a != b;
        case 2: return a >= b;    case 3: return a < b;
        case 8: return a > b;     case 9: return a <= b;
        case 10: return sa >= sb; case 11: return sa < sb;
        case 12: return sa > sb;  case 13: return sa <= sb;
        }
    }
    return 0;
}

static int cond_flt(int c, double a, double b)
{
    switch (c) {
    case 0: return a == b;
    case 1: return !(a == b);     /* NaN のときも「違う」 */
    case 10: return a >= b;
    case 11: return a < b;
    case 12: return a > b;
    case 13: return a <= b;
    }
    return 0;
}

static float vf(Cpu *c, int r) { float f; memcpy(&f, &c->v[r][0], 4); return f; }
static double vd(Cpu *c, int r) { double d; memcpy(&d, &c->v[r][0], 8); return d; }
static void setf(Cpu *c, int r, float f) { uint32_t u; memcpy(&u, &f, 4); c->v[r][0] = u; c->v[r][1] = 0; }
static void setd(Cpu *c, int r, double d) { memcpy(&c->v[r][0], &d, 8); c->v[r][1] = 0; }

static uint64_t fcvtz(double d, int u, int dst64)
{
    if (d != d)
        return 0;
    if (u) {
        double max = dst64 ? 18446744073709551615.0 : 4294967295.0;
        if (d <= 0) return 0;
        if (d >= max) return dst64 ? UINT64_MAX : UINT32_MAX;
        return dst64 ? (uint64_t)d : (uint32_t)d;
    } else {
        if (dst64) {
            if (d >= 9223372036854775807.0) return (uint64_t)INT64_MAX;
            if (d <= -9223372036854775808.0) return (uint64_t)INT64_MIN;
            return (uint64_t)(int64_t)d;
        }
        if (d >= 2147483647.0) return (uint32_t)INT32_MAX;
        if (d <= -2147483648.0) return (uint32_t)INT32_MIN;
        return (uint32_t)(int32_t)d;
    }
}

static void host_call(Cpu *c, uint64_t fn);
static int builtin(Cpu *c, int idx);

/* 飛び先 t へ。SPR64 の命令なら pc を変えて 1、bionic の関数を呼んだなら戻り先へ、戻る印なら 0 */
static int jump_to(Cpu *c, uint64_t t)
{
    if (t == RET_MAGIC)
        return 0;
    if (in_code(t)) {
        c->pc = t;
        return 1;
    }
    if (t >= (uint64_t)builtin_slots && t < (uint64_t)builtin_slots + B_COUNT) {
        if (!builtin(c, (int)(t - (uint64_t)builtin_slots)))
            return 1;   /* longjmp などは pc を自分で決める */
    } else
        host_call(c, t);
    /* 呼んだ関数から戻る: 戻り先は x30 */
    if (c->x[30] == RET_MAGIC)
        return 0;
    c->pc = c->x[30];
    return 1;
}

/* このスレッドでいちばん内側の、動いている SPR64 の CPU (呼ばれた関数のスタックを決めるのに使う) */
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
        uint64_t pc = c->pc;
        uint32_t w = *(const uint32_t *)pc;
        unsigned op = w >> 24, d = (w >> 19) & 31, n = (w >> 14) & 31, m = (w >> 9) & 31, f = w & 511;
        int64_t imm = sx(w & 0x3fff, 14);
        uint64_t *x = c->x;
        cur_guest_pc = pc;
        c->pc = pc + 4;
        switch (op) {
        case 0x01: break;                                       /* NOP */
        case 0x02: c->pc = pc + (sx(w & 0xffffff, 24) << 2); break;          /* B */
        case 0x03: x[30] = pc + 4; c->pc = pc + (sx(w & 0xffffff, 24) << 2); break; /* BL */
        case 0x04: {                                            /* CB */
            uint64_t v = x[d];
            int t;
            switch (n) {
            case 0: t = v == 0; break;
            case 1: t = v != 0; break;
            case 2: t = (uint32_t)v == 0; break;
            case 3: t = (uint32_t)v != 0; break;
            case 4: t = (int32_t)(uint32_t)v <= 0; break;
            default: t = 0;
            }
            if (t) c->pc = pc + (imm << 2);
            break;
        }
        case 0x05: if (!jump_to(c, x[n])) return; break;        /* BR */
        case 0x06: {                                            /* BLR */
            uint64_t t = x[n];
            x[30] = pc + 4;
            if (!jump_to(c, t)) return;
            break;
        }
        case 0x07: if (!jump_to(c, x[30])) return; break;       /* RET */
        case 0x10: {                                            /* ALU */
            uint64_t a = x[n], b = x[m], r = 0;
            int wm = f & 32;
            switch (f & 31) {
            case 0: r = a + b; break;
            case 1: r = a - b; break;
            case 2: r = a * b; break;
            case 3:
                if (wm) {
                    int32_t p = (int32_t)a, q = (int32_t)b;
                    r = (uint32_t)(q == 0 ? 0 : (p == INT32_MIN && q == -1) ? p : p / q);
                } else {
                    int64_t p = (int64_t)a, q = (int64_t)b;
                    r = (uint64_t)(q == 0 ? 0 : (p == INT64_MIN && q == -1) ? p : p / q);
                }
                break;
            case 4:
                if (wm) r = (uint32_t)b ? (uint32_t)a / (uint32_t)b : 0;
                else r = b ? a / b : 0;
                break;
            case 5: r = a & b; break;
            case 6: r = a | b; break;
            case 7: r = a ^ b; break;
            case 8: r = wm ? (uint64_t)((uint32_t)a << (b & 31)) : a << (b & 63); break;
            case 9: r = wm ? (uint64_t)((uint32_t)a >> (b & 31)) : a >> (b & 63); break;
            case 10: r = wm ? (uint64_t)(uint32_t)((int32_t)a >> (b & 31)) : (uint64_t)((int64_t)a >> (b & 63)); break;
            case 11: r = -a; break;
            case 12: r = ~a; break;
            default: goto bad;
            }
            x[d] = wm ? (uint32_t)r : r;
            break;
        }
        case 0x11: x[d] = x[n] + imm; break;                    /* ADDI */
        case 0x12: x[d] = (uint32_t)(x[n] + imm); break;        /* ADDIW */
        case 0x13: {                                            /* SHI */
            unsigned amt = f & 63, kind = (f >> 6) & 3;
            uint64_t a = x[n];
            if (f & 256) {
                amt &= 31;
                x[d] = kind == 0 ? (uint32_t)((uint32_t)a << amt) : kind == 1 ? (uint32_t)a >> amt
                                 : (uint32_t)((int32_t)a >> amt);
            } else
                x[d] = kind == 0 ? a << amt : kind == 1 ? a >> amt : (uint64_t)((int64_t)a >> amt);
            break;
        }
        case 0x14: {                                            /* EXT */
            uint64_t a = x[n];
            switch (f) {
            case 0: x[d] = (uint64_t)(int64_t)(int8_t)a; break;
            case 1: x[d] = (uint64_t)(int64_t)(int16_t)a; break;
            case 2: x[d] = (uint64_t)(int64_t)(int32_t)a; break;
            case 3: x[d] = (uint8_t)a; break;
            case 4: x[d] = (uint16_t)a; break;
            case 5: x[d] = (uint32_t)a; break;
            case 6: x[d] = (uint32_t)(int32_t)(int8_t)a; break;
            case 7: x[d] = (uint32_t)(int32_t)(int16_t)a; break;
            default: goto bad;
            }
            break;
        }
        case 0x15: x[d] = (uint64_t)imm; break;                 /* LI */
        case 0x16: x[d] = (uint64_t)(int64_t)*(const int32_t *)(pc + 4); c->pc = pc + 8; break;
        case 0x17: x[d] = *(const uint32_t *)(pc + 4); c->pc = pc + 8; break;
        case 0x18: x[d] = *(const uint32_t *)(pc + 4) | (uint64_t)*(const uint32_t *)(pc + 8) << 32;
                   c->pc = pc + 12; break;
        case 0x19:                                              /* SETCC */
            x[d] = cond_int(f & 15, x[n], (f & 32) ? 0 : x[m], f & 16);
            break;
        case 0x1a: {                                            /* FSETCC */
            double a, b;
            if (f & 16) { a = vd(c, n); b = (f & 32) ? 0.0 : vd(c, m); }
            else { a = vf(c, n); b = (f & 32) ? 0.0 : vf(c, m); }
            x[d] = cond_flt(f & 15, a, b);
            break;
        }
#define EA (x[n] + imm)
        case 0x20: x[d] = *(const uint8_t *)EA; break;
        case 0x21: x[d] = (uint64_t)(int64_t)*(const int8_t *)EA; break;
        case 0x22: { uint16_t t; memcpy(&t, (void *)EA, 2); x[d] = t; break; }
        case 0x23: { int16_t t; memcpy(&t, (void *)EA, 2); x[d] = (uint64_t)(int64_t)t; break; }
        case 0x24: { uint32_t t; memcpy(&t, (void *)EA, 4); x[d] = t; break; }
        case 0x25: { int32_t t; memcpy(&t, (void *)EA, 4); x[d] = (uint64_t)(int64_t)t; break; }
        case 0x26: memcpy(&x[d], (void *)EA, 8); break;
        case 0x28: *(uint8_t *)EA = (uint8_t)x[d]; break;
        case 0x29: { uint16_t t = (uint16_t)x[d]; memcpy((void *)EA, &t, 2); break; }
        case 0x2a: { uint32_t t = (uint32_t)x[d]; memcpy((void *)EA, &t, 4); break; }
        case 0x2b: memcpy((void *)EA, &x[d], 8); break;
        case 0x2c: { uint32_t t; memcpy(&t, (void *)EA, 4); c->v[d][0] = t; c->v[d][1] = 0; break; }
        case 0x2d: memcpy(&c->v[d][0], (void *)EA, 8); c->v[d][1] = 0; break;
        case 0x2e: memcpy(&c->v[d][0], (void *)EA, 16); break;
        case 0x30: memcpy((void *)EA, &c->v[d][0], 4); break;
        case 0x31: memcpy((void *)EA, &c->v[d][0], 8); break;
        case 0x32: memcpy((void *)EA, &c->v[d][0], 16); break;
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
        case 0x41: c->v[d][0] = c->v[n][0]; c->v[d][1] = c->v[n][1]; break;   /* FMOV */
        case 0x42: if (f == 0) setd(c, d, (double)vf(c, n)); else setf(c, d, (float)vd(c, n)); break;
        case 0x43: {                                            /* SCVTF */
            uint64_t a = x[n];
            int u = f & 1, s64 = f & 2;
            if (f & 4) {
                double r = s64 ? (u ? (double)a : (double)(int64_t)a)
                               : (u ? (double)(uint32_t)a : (double)(int32_t)(uint32_t)a);
                setd(c, d, r);
            } else {
                float r = s64 ? (u ? (float)a : (float)(int64_t)a)
                              : (u ? (float)(uint32_t)a : (float)(int32_t)(uint32_t)a);
                setf(c, d, r);
            }
            break;
        }
        case 0x44: {                                            /* FCVTZ */
            double a = (f & 4) ? vd(c, n) : (double)vf(c, n);
            x[d] = fcvtz(a, f & 1, f & 2);
            break;
        }
        case 0x45: x[d] = c->v[n][f & 1]; break;               /* VMOVX */
        case 0x50: x[d] = pc + 4 + (int64_t)*(const int32_t *)(pc + 4); c->pc = pc + 8; break;  /* ADR */
        case 0x51: memcpy(&x[d], (void *)(pc + 4 + (int64_t)*(const int32_t *)(pc + 4)), 8);    /* LDPC */
                   c->pc = pc + 8; break;
        default:
        bad:
            fprintf(stderr, "sprvm: %s: 知らない命令 %08x (場所 0x%llx)\n", prog_name, w,
                    (unsigned long long)(pc - (uint64_t)img_base));
            _exit(132);
        }
    }
}

/* ------------------------------------------------------------ bionic との行き来 */
static void host_call(Cpu *c, uint64_t fn)
{
    Regs r;
    memcpy(r.x, c->x, 9 * 8);
    r.x[9] = 0;
    memcpy(r.v, c->v, sizeof r.v);
    /* bionic の関数は sprvm 自身のスタックで動く。SPR64 のスタックの sp より下は空いたまま */
    spr_hostcall((void *)fn, &r, c->x[31]);
    c->x[0] = r.x[0];
    c->x[1] = r.x[1];
    memcpy(c->v, r.v, 4 * 16);
}

#define GUEST_STACK (8u << 20)
#define STACK_PAD 4096   /* sp の上に、写すための余白 (spr_hostcall が 256 バイト読む) */

static pthread_key_t stack_key;

static uint64_t new_stack(size_t size)
{
    uint8_t *p = mmap(NULL, size + STACK_PAD, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_STACK, -1, 0);
    if (p == MAP_FAILED)
        die("SPR64 のスタックを用意できません%s", "");
    return ((uint64_t)p + size) & ~(uint64_t)15;
}

static void free_stack(void *top)
{
    uint64_t t = (uint64_t)top;
    munmap((void *)(t - (1u << 20)), (1u << 20) + STACK_PAD);
}

/* SPR64 の関数 fn を、Regs の引数で呼ぶ (戻り値は Regs に) */
static void call_guest(uint64_t fn, Regs *r)
{
    Cpu c;
    uint64_t sp;
    if (cur_cpu) {
        /* 動いている SPR64 の関数のスタックの下を使う (SPR64 の sp より下は使われていない) */
        sp = (cur_cpu->x[31] - 512) & ~(uint64_t)15;
    } else {
        /* このスレッドで SPR64 が動いていない (pthread_create で作られたスレッドなど): スレッドごとのスタック */
        sp = (uint64_t)pthread_getspecific(stack_key);
        if (!sp) {
            sp = new_stack(1u << 20);
            pthread_setspecific(stack_key, (void *)sp);
        }
    }
    memset(&c, 0, sizeof c);
    memcpy(c.x, r->x, 9 * 8);
    memcpy(c.v, r->v, sizeof r->v);
    c.x[31] = sp;
    c.x[30] = RET_MAGIC;
    c.pc = fn;
    {
        uint64_t saved_pc = cur_guest_pc;
        run(&c);
        cur_guest_pc = saved_pc;
    }
    r->x[0] = c.x[0];
    r->x[1] = c.x[1];
    memcpy(r->v, c.v, 4 * 16);
}

void spr_callback(uint64_t fn, Regs *r)
{
    call_guest(fn, r);
}

static uint64_t call0(uint64_t fn, uint64_t a0, uint64_t a1, uint64_t a2)
{
    Regs r;
    memset(&r, 0, sizeof r);
    r.x[0] = a0;
    r.x[1] = a1;
    r.x[2] = a2;
    call_guest(fn, &r);
    return r.x[0];
}

static struct sigaction old_segv;

static void on_segv(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = ctx;
    uint64_t pc = uc->uc_mcontext.pc;
    if (in_code(pc)) {
        /* bionic の側が SPR64 の関数を呼んだ: spr_cb_entry に動かしてもらう */
        uc->uc_mcontext.regs[16] = pc;
        uc->uc_mcontext.pc = (uint64_t)spr_cb_entry;
        return;
    }
    {
        char buf[200];
        int len = snprintf(buf, sizeof buf, "sprvm: %s: メモリの読み書きで止まりました (場所 %p、SPR64 の命令 0x%llx)\n",
                           prog_name, si->si_addr,
                           (unsigned long long)(cur_guest_pc ? cur_guest_pc - (uint64_t)img_base : 0));
        if (len > 0) write(2, buf, (size_t)len);
    }
    sigaction(SIGSEGV, &old_segv, NULL);
    (void)sig;
}

/* ------------------------------------------------------------ sprvm が用意する関数 */
/*
 * setjmp の置き場所 (bionic の jmp_buf は 256 バイト): [0..12) x19-x30, [12] sp, [13..21) v8-v15 の下位,
 * [21] 合図 (sigsetjmp で信号の印を保存したか), [22] 信号の印
 */
static int builtin(Cpu *c, int idx)
{
    uint64_t *jb = (uint64_t *)c->x[0];
    switch (idx) {
    case B_SIGSETJMP:
        jb[21] = c->x[1] != 0;
        if (c->x[1]) {
            sigset_t s;
            sigprocmask(SIG_BLOCK, NULL, &s);
            memcpy(&jb[22], &s, sizeof s < 8 ? sizeof s : 8);
        }
        /* fall through */
    case B_SETJMP: {
        int i;
        if (idx == B_SETJMP) jb[21] = 0;
        for (i = 0; i < 12; i++) jb[i] = c->x[19 + i];
        jb[12] = c->x[31];
        for (i = 0; i < 8; i++) jb[13 + i] = c->v[8 + i][0];
        c->x[0] = 0;
        return 1;
    }
    case B_LONGJMP:
    case B_SIGLONGJMP: {
        int i;
        int val = (int)c->x[1];
        if (jb[21]) {
            sigset_t s;
            memset(&s, 0, sizeof s);
            memcpy(&s, &jb[22], sizeof s < 8 ? sizeof s : 8);
            sigprocmask(SIG_SETMASK, &s, NULL);
        }
        for (i = 0; i < 12; i++) c->x[19 + i] = jb[i];
        c->x[31] = jb[12];
        for (i = 0; i < 8; i++) { c->v[8 + i][0] = jb[13 + i]; c->v[8 + i][1] = 0; }
        c->x[0] = val ? (uint64_t)val : 1;
        c->pc = c->x[30];
        return 0;
    }
    case B_VFORK:
        /* vfork は戻り先のスタックを親と子で分け合うので、ここでは fork にする */
        c->x[0] = (uint64_t)(int64_t)fork();
        return 1;
    default:
        if (idx >= B_UNRESOLVED) {
            const char *nm = unresolved_name[idx] ? unresolved_name[idx] : "?";
            fprintf(stderr, "sprvm: %s: 関数 %s が端末の bionic に見つかりません\n", prog_name, nm);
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

static uint64_t resolve(const char *name, int weak)
{
    if (!strcmp(name, "atexit"))
        return (uint64_t)spr_atexit;
    if (!strcmp(name, "pthread_atfork"))
        return (uint64_t)spr_pthread_atfork;
    static const struct { const char *n; int b; } own[] = {
        {"setjmp", B_SETJMP}, {"_setjmp", B_SETJMP}, {"sigsetjmp", B_SIGSETJMP},
        {"longjmp", B_LONGJMP}, {"_longjmp", B_LONGJMP}, {"siglongjmp", B_SIGLONGJMP},
        {"vfork", B_VFORK},
    };
    void *p;
    int i;
    for (i = 0; i < (int)(sizeof own / sizeof own[0]); i++)
        if (!strcmp(name, own[i].n))
            return (uint64_t)&builtin_slots[own[i].b];
    p = spr_atomic_lookup(name);   /* __atomic_* (C11 の stdatomic.h) は sprvm が用意する */
    if (!p)
        p = dlsym(RTLD_DEFAULT, name);
    for (i = 0; !p && i < nhandles; i++)
        p = dlsym(handles[i], name);
    if (p)
        return (uint64_t)p;
    if (weak)
        return 0;
    i = B_UNRESOLVED + unresolved_count;
    if (i >= B_COUNT)
        i = B_COUNT - 1;
    else
        unresolved_count++;
    unresolved_name[i] = name;
    return (uint64_t)&builtin_slots[i];
}

static uint64_t init_array, init_count, fini_array, fini_count;

static void run_fini(void)
{
    uint64_t i;
    for (i = fini_count; i > 0; i--) {
        uint64_t fn = ((uint64_t *)fini_array)[i - 1];
        if (fn && fn != (uint64_t)-1)
            call0(fn, 0, 0, 0);
    }
}

static uint64_t load(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    uint8_t *file;
    Elf64_Ehdr *eh;
    Elf64_Phdr *ph;
    uint64_t lo = UINT64_MAX, hi = 0;
    int i;
    Elf64_Dyn *dyn = NULL;

    if (fd < 0 || fstat(fd, &st) != 0)
        die("%s を開けません", path);
    file = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (file == MAP_FAILED || st.st_size < (off_t)sizeof(Elf64_Ehdr))
        die("%s を読めません", path);
    eh = (Elf64_Ehdr *)file;
    if (memcmp(eh->e_ident, ELFMAG, SELFMAG) != 0 || eh->e_ident[EI_CLASS] != ELFCLASS64 ||
        eh->e_machine != EM_SPR64)
        die("%s は SPR64 のプログラムではありません", path);
    ph = (Elf64_Phdr *)(file + eh->e_phoff);
    for (i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_vaddr < lo) lo = ph[i].p_vaddr;
        if (ph[i].p_vaddr + ph[i].p_memsz > hi) hi = ph[i].p_vaddr + ph[i].p_memsz;
    }
    lo &= ~(uint64_t)0xffff;
    /* 実行の印は付けない (bionic の側から SPR64 の関数が呼ばれたことに気づくため) */
    img_base = mmap(NULL, (size_t)(hi - lo), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (img_base == MAP_FAILED)
        die("%s のためのメモリが足りません", path);
    img_base -= lo;
    img_start = (uint64_t)img_base + lo;
    img_end = (uint64_t)img_base + hi;
    img_lo = UINT64_MAX;
    img_hi = 0;
    for (i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type == PT_DYNAMIC)
            dyn = (Elf64_Dyn *)(img_base + ph[i].p_vaddr);
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_offset + ph[i].p_filesz > (uint64_t)st.st_size)
            die("%s が途中で切れています", path);
        memcpy(img_base + ph[i].p_vaddr, file + ph[i].p_offset, ph[i].p_filesz);
        if (ph[i].p_flags & PF_X) {
            uint64_t a = (uint64_t)img_base + ph[i].p_vaddr, b = a + ph[i].p_memsz;
            if (a < img_lo) img_lo = a;
            if (b > img_hi) img_hi = b;
        }
    }
    if (!dyn)
        die("%s に動的リンクの情報がありません", path);
    {
        Elf64_Rela *rela = NULL, *jmprel = NULL;
        uint64_t relasz = 0, pltsz = 0;
        Elf64_Sym *symtab = NULL;
        const char *strtab = NULL;
        Elf64_Dyn *e;
        for (e = dyn; e->d_tag != DT_NULL; e++) {
            switch (e->d_tag) {
            case DT_RELA: rela = (Elf64_Rela *)(img_base + e->d_un.d_ptr); break;
            case DT_RELASZ: relasz = e->d_un.d_val; break;
            case DT_JMPREL: jmprel = (Elf64_Rela *)(img_base + e->d_un.d_ptr); break;
            case DT_PLTRELSZ: pltsz = e->d_un.d_val; break;
            case DT_SYMTAB: symtab = (Elf64_Sym *)(img_base + e->d_un.d_ptr); break;
            case DT_STRTAB: strtab = (const char *)(img_base + e->d_un.d_ptr); break;
            case DT_INIT_ARRAY: init_array = (uint64_t)(img_base + e->d_un.d_ptr); break;
            case DT_INIT_ARRAYSZ: init_count = e->d_un.d_val / 8; break;
            case DT_FINI_ARRAY: fini_array = (uint64_t)(img_base + e->d_un.d_ptr); break;
            case DT_FINI_ARRAYSZ: fini_count = e->d_un.d_val / 8; break;
            }
        }
        /* DT_NEEDED のライブラリ (-lz など) を開いておく */
        for (e = dyn; strtab && e->d_tag != DT_NULL; e++) {
            if (e->d_tag == DT_NEEDED && nhandles < 32) {
                const char *nm = strtab + e->d_un.d_val;
                void *h = dlopen(nm, RTLD_NOW | RTLD_GLOBAL);
                if (h) handles[nhandles++] = h;
                else if (strcmp(nm, "libc.so") && strcmp(nm, "libm.so") && strcmp(nm, "libdl.so"))
                    fprintf(stderr, "sprvm: ライブラリ %s を開けませんでした: %s\n", nm, dlerror());
            }
        }
        for (i = 0; i < 2; i++) {
            Elf64_Rela *r = i ? jmprel : rela;
            uint64_t k, cnt = (i ? pltsz : relasz) / sizeof(Elf64_Rela);
            for (k = 0; r && k < cnt; k++) {
                uint64_t *where = (uint64_t *)(img_base + r[k].r_offset);
                uint32_t type = ELF64_R_TYPE(r[k].r_info), si = ELF64_R_SYM(r[k].r_info);
                uint64_t s = 0;
                if (si && symtab) {
                    Elf64_Sym *sym = &symtab[si];
                    if (sym->st_shndx != SHN_UNDEF)
                        s = (uint64_t)img_base + sym->st_value;
                    else
                        s = resolve(strtab + sym->st_name, ELF64_ST_BIND(sym->st_info) == STB_WEAK);
                }
                switch (type) {
                case R_RELATIVE: *where = (uint64_t)img_base + r[k].r_addend; break;
                case R_ABS64: *where = s + r[k].r_addend; break;
                case R_GLOB_DAT:
                case R_JUMP_SLOT: *where = s; break;
                case 0: break;
                default: {
                    char t[16];
                    snprintf(t, sizeof t, "%u", type);
                    die("知らない再配置 %s", t);
                }
                }
            }
        }
    }
    {
        uint64_t entry = (uint64_t)img_base + eh->e_entry;
        munmap(file, (size_t)st.st_size);
        return entry;
    }
}

int main(int argc, char **argv)
{
    uint64_t entry, i;
    struct sigaction sa;
    Cpu c;
    extern char **environ;

    if (argc < 2) {
        fprintf(stderr, "使い方: sprvm <SPR64 のプログラム> [引数...]\n");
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
        uint64_t fn = ((uint64_t *)init_array)[i];
        if (fn && fn != (uint64_t)-1)
            call0(fn, (uint64_t)(argc - 1), (uint64_t)(argv + 1), (uint64_t)environ);
    }
    if (fini_count)
        atexit(run_fini);
    c.x[0] = (uint64_t)(argc - 1);
    c.x[1] = (uint64_t)(argv + 1);
    c.x[2] = (uint64_t)environ;
    c.x[30] = RET_MAGIC;
    c.pc = entry;
    run(&c);
    /* _start は exit を呼ぶので、ここへは来ない。来たら main の戻り値で終わる */
    return (int)c.x[0];
}
