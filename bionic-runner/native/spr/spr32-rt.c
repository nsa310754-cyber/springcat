/*
 * SPR32 の補助関数 (libtcc1.a に入る)。
 *
 * SPR32 のレジスタは 32bit なので、long long の割り算・シフト・浮動小数点との変換は関数で行う。
 * TCC は 32bit の ARM の決まり (EABI) どおり、多くを __aeabi_* という名前で呼ぶ。端末の bionic にも
 * 同じ名前の関数があるが、多くは「bionic の中だけで使う」扱い (LIBC_PRIVATE) で、新しい Android では
 * 外から使えない。なので、ここで全部作ってプログラムの中に入れる。
 * Copying and distribution of this file, with or without modification, are permitted in any
 * medium without royalty provided the copyright notice and this notice are preserved.
 */
typedef unsigned int size_t;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long s64;
extern void *memcpy(void *, const void *, size_t);
extern void *memmove(void *, const void *, size_t);
extern void *memset(void *, int, size_t);

#define HI(x) ((u32)((u64)(x) >> 32))
#define LO(x) ((u32)(x))
#define MK(h, l) ((u64)(h) << 32 | (u32)(l))

/* メモリのコピー・埋める (EABI の名前) */
void *__aeabi_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void *__aeabi_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
void *__aeabi_memmove4(void *d, const void *s, size_t n) { return memmove(d, s, n); }
void *__aeabi_memmove8(void *d, const void *s, size_t n) { return memmove(d, s, n); }
/* EABI の memset は引数の順が (場所, 大きさ, 値) */
void *__aeabi_memset(void *d, size_t n, int c) { return memset(d, c, n); }

/* ---- シフト (ずらす数が定数でないとき) */
s64 __aeabi_lasr(s64 a, int b)
{
    u32 lo = LO(a);
    int hi = (int)HI(a);
    b &= 63;
    if (b >= 32) {
        lo = (u32)(hi >> (b - 32));
        hi = hi >> 31;
    } else if (b) {
        lo = (lo >> b) | ((u32)hi << (32 - b));
        hi = hi >> b;
    }
    return (s64)MK(hi, lo);
}
u64 __aeabi_llsr(u64 a, int b)
{
    u32 lo = LO(a), hi = HI(a);
    b &= 63;
    if (b >= 32) {
        lo = hi >> (b - 32);
        hi = 0;
    } else if (b) {
        lo = (lo >> b) | (hi << (32 - b));
        hi = hi >> b;
    }
    return MK(hi, lo);
}
s64 __aeabi_llsl(s64 a, int b)
{
    u32 lo = LO(a), hi = HI(a);
    b &= 63;
    if (b >= 32) {
        hi = lo << (b - 32);
        lo = 0;
    } else if (b) {
        hi = (hi << b) | (lo >> (32 - b));
        lo = lo << b;
    }
    return (s64)MK(hi, lo);
}

/* ---- 割り算・余り */
static u64 udivmod(u64 n, u64 d, u64 *rem)
{
    u64 q = 0, r = 0;
    int i;
    if (d == 0) {           /* 0 で割ったとき (ARM の __aeabi_ldiv0 と同じく 0) */
        if (rem) *rem = 0;
        return 0;
    }
    if (HI(n) == 0 && HI(d) == 0) {     /* 32bit に収まるときは 1 命令で */
        u32 a = LO(n), b = LO(d);
        if (rem) *rem = a % b;
        return a / b;
    }
    for (i = 63; i >= 0; i--) {         /* 1bit ずつ (筆算と同じ) */
        r = r << 1 | ((n >> i) & 1);
        if (r >= d) {
            r -= d;
            q |= (u64)1 << i;
        }
    }
    if (rem) *rem = r;
    return q;
}
u64 __udivdi3(u64 a, u64 b) { return udivmod(a, b, 0); }
u64 __umoddi3(u64 a, u64 b) { u64 r; udivmod(a, b, &r); return r; }
s64 __divdi3(s64 a, s64 b)
{
    int neg = (a < 0) != (b < 0);
    u64 q = udivmod(a < 0 ? -(u64)a : (u64)a, b < 0 ? -(u64)b : (u64)b, 0);
    return neg ? -(s64)q : (s64)q;
}
s64 __moddi3(s64 a, s64 b)
{
    u64 r;
    udivmod(a < 0 ? -(u64)a : (u64)a, b < 0 ? -(u64)b : (u64)b, &r);
    return a < 0 ? -(s64)r : (s64)r;
}

/* ---- 64bit の整数 → 浮動小数点 (32bit ずつ組み立てる) */
double __aeabi_ul2d(u64 a)
{
    return (double)HI(a) * 4294967296.0 + (double)LO(a);   /* 足すときに 1 回だけ丸める */
}
float __aeabi_ul2f(u64 a)
{
    /* 53bit に収めて (はみ出す分は最下位の 1bit に残す) double にすると正確。そこから 1 回だけ丸める */
    double scale = 1.0;
    while (a >> 53) {
        a = (a >> 1) | (a & 1);
        scale *= 2.0;
    }
    return (float)(__aeabi_ul2d(a) * scale);
}
float __aeabi_l2f(s64 a) { return a < 0 ? -__aeabi_ul2f(-(u64)a) : __aeabi_ul2f(a); }
double __aeabi_l2d(s64 a) { return a < 0 ? -__aeabi_ul2d(-(u64)a) : __aeabi_ul2d(a); }

/* ---- 浮動小数点 → 64bit の整数 (0 の方へ切り捨て。範囲の外は端の値) */
u64 __aeabi_d2ulz(double a)
{
    u32 hi, lo;
    if (!(a >= 1.0))            /* 負・0・NaN */
        return 0;
    if (a >= 18446744073709551616.0)
        return ~(u64)0;
    hi = (u32)(a / 4294967296.0);
    lo = (u32)(a - (double)hi * 4294967296.0);
    return MK(hi, lo);
}
s64 __aeabi_d2lz(double a)
{
    if (a != a)
        return 0;
    if (a >= 9223372036854775808.0)
        return (s64)(~(u64)0 >> 1);
    if (a <= -9223372036854775808.0)
        return (s64)((u64)1 << 63);
    return a < 0 ? -(s64)__aeabi_d2ulz(-a) : (s64)__aeabi_d2ulz(a);
}
u64 __aeabi_f2ulz(float a) { return __aeabi_d2ulz(a); }
s64 __aeabi_f2lz(float a) { return __aeabi_d2lz(a); }
