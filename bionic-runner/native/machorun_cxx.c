/*
 * machorun の C++ の部分: Mac の libc++ (libc++.1.dylib) を、Android の NDK の libc++ でまかなう。
 *
 * - 中身: LLVM の libc++ を、Mac と同じ作り (std::__1・arm64 の std::string の並び・ctype の印・
 *   mbstate_t と pthread の型の大きさ) でビルドし (build-machorun-libcxx.sh)、このローダーに丸ごと入れてある。
 *   名前も Mac と同じなので、そのまま探せる。
 * - 例外: Mac のプログラムは、例外のときの「さかのぼり方」を __unwind_info (Apple の短い形) に書いている。
 *   Android のさかのぼりの仕組み (libunwind) は、その形を読めないので、ふつうの形 (DWARF の FDE) に
 *   書き直して登録する。
 * - スレッドごとの変数 (thread_local・__thread): Mac の形 (__thread_vars) を、ここで用意する。
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "machorun.h"

/* ------------------------------------------------------------------ C++ の決まりの関数 (libc++abi・libunwind) */

#define X(n) extern void n(void);
X(__cxa_allocate_exception) X(__cxa_free_exception) X(__cxa_throw) X(__cxa_rethrow) X(__cxa_begin_catch)
X(__cxa_end_catch) X(__cxa_get_exception_ptr) X(__cxa_current_exception_type) X(__cxa_uncaught_exception)
X(__cxa_uncaught_exceptions) X(__cxa_guard_acquire) X(__cxa_guard_release) X(__cxa_guard_abort)
X(__cxa_pure_virtual) X(__cxa_deleted_virtual) X(__cxa_bad_cast) X(__cxa_bad_typeid)
X(__cxa_throw_bad_array_new_length) X(__cxa_demangle) X(__cxa_call_unexpected) X(__dynamic_cast)
X(__gxx_personality_v0) X(_Unwind_Resume) X(_Unwind_RaiseException) X(_Unwind_DeleteException)
X(_Unwind_GetIP) X(_Unwind_GetLanguageSpecificData) X(_Unwind_GetRegionStart) X(_Unwind_Backtrace)
X(__cxa_vec_new) X(__cxa_vec_delete) X(__cxa_vec_ctor) X(__cxa_vec_dtor) X(__cxa_current_primary_exception)
X(__cxa_decrement_exception_refcount) X(__cxa_increment_exception_refcount) X(__cxa_rethrow_primary_exception)
X(_Unwind_SetGR) X(_Unwind_SetIP) X(_Unwind_GetGR) X(_Unwind_GetCFA) X(_Unwind_GetIPInfo) X(_Unwind_ForcedUnwind)
X(_Unwind_FindEnclosingFunction) X(_Unwind_GetDataRelBase) X(_Unwind_GetTextRelBase) X(_Unwind_Resume_or_Rethrow)
#undef X
extern void __unw_add_dynamic_fde(uintptr_t fde);
extern int __cxa_thread_atexit_impl(void (*f)(void *), void *obj, void *dso);
extern char __dso_handle;

static void *tlv_thunk_addr(void);
static void sh_tlv_atexit(void (*f)(void *), void *obj) { __cxa_thread_atexit_impl(f, obj, &__dso_handle); }

#define A(n) {"_" #n, (void *) n}
static const struct { const char *name; void *addr; } abi[] = {
    A(__cxa_allocate_exception), A(__cxa_free_exception), A(__cxa_throw), A(__cxa_rethrow), A(__cxa_begin_catch),
    A(__cxa_end_catch), A(__cxa_get_exception_ptr), A(__cxa_current_exception_type), A(__cxa_uncaught_exception),
    A(__cxa_uncaught_exceptions), A(__cxa_guard_acquire), A(__cxa_guard_release), A(__cxa_guard_abort),
    A(__cxa_pure_virtual), A(__cxa_deleted_virtual), A(__cxa_bad_cast), A(__cxa_bad_typeid),
    A(__cxa_throw_bad_array_new_length), A(__cxa_demangle), A(__cxa_call_unexpected), A(__dynamic_cast),
    A(__gxx_personality_v0), A(_Unwind_Resume), A(_Unwind_RaiseException), A(_Unwind_DeleteException),
    A(_Unwind_GetIP), A(_Unwind_GetLanguageSpecificData), A(_Unwind_GetRegionStart), A(_Unwind_Backtrace),
    A(__cxa_vec_new), A(__cxa_vec_delete), A(__cxa_vec_ctor), A(__cxa_vec_dtor), A(__cxa_current_primary_exception),
    A(__cxa_decrement_exception_refcount), A(__cxa_increment_exception_refcount),
    A(__cxa_rethrow_primary_exception),
    /* 名前で探すと、Android の libc にある古い同じ名前の関数 (呼ぶと止まるだけ) が見つかってしまうので、
     * 中に入れた libunwind のものを直接渡す (zig c++ などが中に入れる libc++abi が使う) */
    A(_Unwind_SetGR), A(_Unwind_SetIP), A(_Unwind_GetGR), A(_Unwind_GetCFA), A(_Unwind_GetIPInfo),
    A(_Unwind_ForcedUnwind), A(_Unwind_FindEnclosingFunction), A(_Unwind_GetDataRelBase), A(_Unwind_GetTextRelBase),
    A(_Unwind_Resume_or_Rethrow),
    {"__tlv_atexit", (void *) sh_tlv_atexit},
};

#ifdef MACHORUN_STATIC
/*
 * C++ の関数・決まりの関数の表 (名前の順)。build-machorun-pc.sh が、中に入れた libc++・libc++abi・libunwind の
 * 名前の一覧から machorun_static_syms.inc を作る。中身は SYM(番号, "名前") の並び
 */
#define SYM(n, name) extern char machorun_sym_##n __asm__(name);
#include "machorun_static_syms.inc"
#undef SYM
static const struct { const char *name; void *addr; } static_syms[] = {
#define SYM(n, name) {name, &machorun_sym_##n},
#include "machorun_static_syms.inc"
#undef SYM
};

static void *static_sym(const char *name) {
    size_t lo = 0, hi = sizeof(static_syms) / sizeof(static_syms[0]);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int c = strcmp(static_syms[mid].name, name);
        if (c == 0) return static_syms[mid].addr;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}
#endif

/* Mac の名前は、先頭に _ が 1 つ多い。中の libc++ は Mac と同じ std::__1 なので、そのほかは同じ */
static int ndk_name(const char *mac, char *out, size_t n) {
    size_t l = strlen(mac + 1);
    if (l + 1 > n) return 0;
    memcpy(out, mac + 1, l + 1);
    return 1;
}

void *cxx_lookup(const char *name, int *found) {
    *found = 0;
    if (strcmp(name, "__tlv_bootstrap") == 0) {
        *found = 1;
        return tlv_thunk_addr();
    }
    for (size_t i = 0; i < sizeof(abi) / sizeof(abi[0]); i++) {
        if (strcmp(abi[i].name, name) == 0) {
            *found = 1;
            return abi[i].addr;
        }
    }
    /* C++ の名前 (__Z…) と、決まりの関数の残り (___cxa_…・__Unwind_…) */
    if (strncmp(name, "__Z", 3) == 0 || strncmp(name, "___cxa_", 7) == 0 || strncmp(name, "__Unwind_", 9) == 0) {
        char buf[2048];
        if (!ndk_name(name, buf, sizeof(buf))) return NULL;
#ifdef MACHORUN_STATIC
        /* 静的にリンクした版 (PC 版の仮想マシンの中で使う) には dlsym が無いので、ビルドのときに作った表から探す */
        void *p = static_sym(buf);
#else
        void *p = dlsym(RTLD_DEFAULT, buf);
#endif
        if (p) *found = 1;
        return p;
    }
    return NULL;
}

/* ------------------------------------------------------------------ 例外: __unwind_info → DWARF の FDE */

static uint8_t *fb;
static size_t fl, fc;

static void put(const void *p, size_t n) {
    if (fl + n > fc) {
        fc = (fl + n) * 2 + 4096;
        fb = realloc(fb, fc);
        if (!fb) abort();
    }
    memcpy(fb + fl, p, n);
    fl += n;
}
static void put8(uint8_t v) { put(&v, 1); }
static void put32(uint32_t v) { put(&v, 4); }
static void put64(uint64_t v) { put(&v, 8); }
static void putu(uint64_t v) {
    do {
        uint8_t b = v & 0x7f;
        v >>= 7;
        put8(v ? (b | 0x80) : b);
    } while (v);
}
static void put_cfa_offset(int reg, unsigned n) {
    if (reg < 64) {
        put8((uint8_t) (0x80 | reg));
    } else {
        put8(0x05);
        putu((uint64_t) reg);
    }
    putu(n);
}
static void pad8(size_t start) {
    while ((fl - start) % 8) put8(0);
}

/* personality ごとの CIE (場所は fb の中のずれ)。0 番は personality なし */
static size_t cie_off[4];
static int cie_made[4];

static size_t make_cie(int pi, uint64_t personality) {
    if (cie_made[pi]) return cie_off[pi];
    size_t start = fl;
    put32(0);
    put32(0); /* CIE の印 */
    put8(1);
    if (pi) put("zPLR", 5); else put("zR", 3);
    putu(1);       /* code_align */
    put8(0x78);    /* data_align = -8 */
#if defined(__aarch64__)
    putu(30);      /* 戻り先は x30 */
#else
    putu(16);      /* 戻り先は rip (DWARF の 16 番) */
#endif
    if (pi) {
        putu(1 + 8 + 1 + 1);
        put8(0x00);
        put64(personality);
        put8(0x00); /* LSDA は絶対の場所 */
        put8(0x00); /* FDE の場所も */
    } else {
        putu(1);
        put8(0x00);
    }
#if defined(__aarch64__)
    put8(0x0c); putu(31); putu(0); /* 最初: CFA = sp */
#else
    put8(0x0c); putu(7); putu(8);  /* 最初: CFA = rsp + 8 (戻り先は CFA - 8) */
    put_cfa_offset(16, 1);
#endif
    pad8(start + 4);
    uint32_t len = (uint32_t) (fl - start - 4);
    memcpy(fb + start, &len, 4);
    cie_made[pi] = 1;
    cie_off[pi] = start;
    return start;
}

#if !defined(__aarch64__)
/* Intel Mac の compact unwind の 1 つの関数を、DWARF の命令にする (libunwind の CompactUnwinder と同じ読み方)。
   レジスタの番号 (Mac): 1 rbx・2 r12・3 r13・4 r14・5 r15・6 rbp → DWARF: 3・12・13・14・15・6 */
static const int x86_dwarf_reg[7] = {-1, 3, 12, 13, 14, 15, 6};

static void x86_frame(uint32_t enc, uint32_t mode, uint64_t func) {
    if (mode == 0x01000000) {
        /* rbp のフレーム: CFA = rbp + 16、戻り先は CFA - 8、rbp は CFA - 16、残したレジスタは rbp - 8×ずれ から */
        uint32_t off = (enc >> 16) & 0xff, regs = enc & 0x7fff;
        put8(0x0c); putu(6); putu(16);
        put_cfa_offset(16, 1);
        put_cfa_offset(6, 2);
        for (int i = 0; i < 5; i++, regs >>= 3) {
            int r = (int) (regs & 7);
            if (r >= 1 && r <= 6) put_cfa_offset(x86_dwarf_reg[r], 2 + off - (unsigned) i);
        }
        return;
    }
    /* フレームなし: CFA = rsp + 大きさ */
    uint32_t size = ((enc >> 16) & 0xff) * 8;
    if (mode == 0x03000000) {
        uint32_t at = (enc >> 16) & 0xff, adj = (enc >> 13) & 7;
        uint32_t v;
        memcpy(&v, (const void *) (uintptr_t) (func + at), 4);
        size = v + adj * 8;
    }
    uint32_t count = (enc >> 10) & 7, perm = enc & 0x3ff;
    int pu[6] = {0};
    switch (count) {
        case 6: pu[0] = perm / 120; perm -= pu[0] * 120; pu[1] = perm / 24; perm -= pu[1] * 24;
            pu[2] = perm / 6; perm -= pu[2] * 6; pu[3] = perm / 2; perm -= pu[3] * 2; pu[4] = perm; pu[5] = 0; break;
        case 5: pu[0] = perm / 120; perm -= pu[0] * 120; pu[1] = perm / 24; perm -= pu[1] * 24;
            pu[2] = perm / 6; perm -= pu[2] * 6; pu[3] = perm / 2; perm -= pu[3] * 2; pu[4] = perm; break;
        case 4: pu[0] = perm / 60; perm -= pu[0] * 60; pu[1] = perm / 12; perm -= pu[1] * 12;
            pu[2] = perm / 3; perm -= pu[2] * 3; pu[3] = perm; break;
        case 3: pu[0] = perm / 20; perm -= pu[0] * 20; pu[1] = perm / 4; perm -= pu[1] * 4; pu[2] = perm; break;
        case 2: pu[0] = perm / 5; perm -= pu[0] * 5; pu[1] = perm; break;
        case 1: pu[0] = perm; break;
        default: break;
    }
    int reg[6] = {0}, used[7] = {0};
    for (uint32_t i = 0; i < count && i < 6; i++) {
        int renum = 0;
        for (int u = 1; u < 7; u++) {
            if (used[u]) continue;
            if (renum == pu[i]) { reg[i] = u; used[u] = 1; break; }
            renum++;
        }
    }
    put8(0x0c); putu(7); putu(size);
    put_cfa_offset(16, 1);
    for (uint32_t i = 0; i < count && i < 6; i++) {
        if (reg[i] >= 1 && reg[i] <= 6) put_cfa_offset(x86_dwarf_reg[reg[i]], 1 + count - i);
    }
}
#endif

struct ufunc { uint32_t off, enc; };

static int cmp_ufunc(const void *a, const void *b) {
    uint32_t x = ((const struct ufunc *) a)->off, y = ((const struct ufunc *) b)->off;
    return x < y ? -1 : x > y;
}

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

/*
 * ui: __unwind_info の中身 (メモリの中)、eh: __eh_frame (無ければ NULL)。base は Mach-O の先頭の場所。
 * 返り値: 登録した数
 */
int cxx_register_unwind(uintptr_t base, const uint8_t *ui, uint64_t ui_size, const uint8_t *eh, uint64_t eh_size) {
    if (ui_size < 28 || rd32(ui) != 1) return 0;
    uint32_t common_off = rd32(ui + 4), common_n = rd32(ui + 8);
    uint32_t pers_off = rd32(ui + 12), pers_n = rd32(ui + 16);
    uint32_t idx_off = rd32(ui + 20), idx_n = rd32(ui + 24);
    if (idx_n < 2 || idx_off + (uint64_t) idx_n * 12 > ui_size || common_off + (uint64_t) common_n * 4 > ui_size
            || pers_off + (uint64_t) pers_n * 4 > ui_size) return 0;
    size_t cap = 1024, n = 0;
    struct ufunc *fs = malloc(cap * sizeof(*fs));
    for (uint32_t i = 0; i + 1 < idx_n; i++) {
        const uint8_t *ie = ui + idx_off + i * 12;
        uint32_t fbase = rd32(ie), page = rd32(ie + 4);
        if (page == 0 || page + 8 > ui_size) continue;
        const uint8_t *pg = ui + page;
        uint32_t kind = rd32(pg);
        uint16_t eoff = rd16(pg + 4), ecount = rd16(pg + 6);
        for (uint32_t k = 0; k < ecount; k++) {
            uint32_t off, enc;
            if (kind == 2) {
                if (page + eoff + (k + 1) * 8 > ui_size) break;
                off = rd32(pg + eoff + k * 8);
                enc = rd32(pg + eoff + k * 8 + 4);
            } else if (kind == 3) {
                uint16_t encoff = rd16(pg + 8), encn = rd16(pg + 10);
                if (page + eoff + (k + 1) * 4 > ui_size) break;
                uint32_t e = rd32(pg + eoff + k * 4);
                uint32_t ei = e >> 24;
                off = fbase + (e & 0xffffff);
                if (ei < common_n) enc = rd32(ui + common_off + ei * 4);
                else if (ei - common_n < encn && page + encoff + (ei - common_n + 1) * 4 <= ui_size)
                    enc = rd32(pg + encoff + (ei - common_n) * 4);
                else continue;
            } else {
                break;
            }
            if (n == cap) {
                cap *= 2;
                fs = realloc(fs, cap * sizeof(*fs));
            }
            fs[n].off = off;
            fs[n].enc = enc;
            n++;
        }
    }
    uint32_t end_off = rd32(ui + idx_off + (idx_n - 1) * 12);
    /* LSDA の表: 最初の索引から最後 (終わりの印) の索引まで */
    uint32_t lsda_a = rd32(ui + idx_off + 8), lsda_b = rd32(ui + idx_off + (idx_n - 1) * 12 + 8);
    if (lsda_b < lsda_a || lsda_b > ui_size) lsda_b = lsda_a;
    qsort(fs, n, sizeof(*fs), cmp_ufunc);

    fl = 0;
    memset(cie_made, 0, sizeof(cie_made));
    size_t *fde_at = malloc((n ? n : 1) * sizeof(size_t));
    size_t nfde = 0, li = lsda_a;
    int dwarf = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t enc = fs[i].enc, mode = enc & 0x0f000000;
        uint32_t next = i + 1 < n ? fs[i + 1].off : end_off;
        if (enc == 0 || next <= fs[i].off) continue;
#if defined(__aarch64__)
        if (mode == 0x03000000) {
            /* もともと DWARF の形: __eh_frame の中の FDE をそのまま登録する */
            uint32_t o = enc & 0x00ffffff;
            if (eh && o + 8 <= eh_size) {
                __unw_add_dynamic_fde((uintptr_t) (eh + o));
                dwarf++;
            }
            continue;
        }
        if (mode != 0x04000000 && mode != 0x02000000) continue;
#else
        /* Intel Mac: 1 = rbp のフレーム、2 = スタックの大きさが命令の中に直接、3 = 関数の中の命令から読む、4 = DWARF */
        if (mode == 0x04000000) {
            uint32_t o = enc & 0x00ffffff;
            if (eh && o + 8 <= eh_size) {
                __unw_add_dynamic_fde((uintptr_t) (eh + o));
                dwarf++;
            }
            continue;
        }
        if (mode != 0x01000000 && mode != 0x02000000 && mode != 0x03000000) continue;
#endif
        int pi = (int) ((enc >> 28) & 3);
        uint64_t pers = 0;
        if (pi) {
            if ((uint32_t) pi > pers_n) pi = 0;
            else pers = *(uint64_t *) (base + rd32(ui + pers_off + (pi - 1) * 4));
        }
        uint64_t lsda = 0;
        if (enc & 0x40000000) {
            while (li + 8 <= lsda_b && rd32(ui + li) < fs[i].off) li += 8;
            if (li + 8 <= lsda_b && rd32(ui + li) == fs[i].off) lsda = base + rd32(ui + li + 4);
        }
        size_t cie = make_cie(pi, pers);
        size_t start = fl;
        put32(0);
        put32((uint32_t) (fl - cie));
        put64(base + fs[i].off);
        put64(next - fs[i].off);
        if (pi) {
            putu(8);
            put64(lsda);
        } else {
            putu(0);
        }
#if !defined(__aarch64__)
        x86_frame(enc, mode, base + fs[i].off);
#else
        if (mode == 0x04000000) {
            /* フレームあり: CFA = x29 + 16、x30 と x29 はその下、残しておくレジスタはさらに下 */
            put8(0x0c); putu(29); putu(16);
            put_cfa_offset(30, 1);
            put_cfa_offset(29, 2);
            unsigned at = 3;
            for (int b = 0; b < 5; b++) {
                if (enc & (1u << b)) {
                    put_cfa_offset(19 + b * 2, at++);
                    put_cfa_offset(20 + b * 2, at++);
                }
            }
            for (int b = 0; b < 4; b++) {
                if (enc & (0x100u << b)) {
                    put_cfa_offset(72 + b * 2, at++);
                    put_cfa_offset(73 + b * 2, at++);
                }
            }
        } else {
            /* フレームなし (葉の関数): CFA = sp + 大きさ */
            put8(0x0c); putu(31); putu(16 * ((enc >> 12) & 0xfff));
        }
#endif
        pad8(start + 4);
        uint32_t len = (uint32_t) (fl - start - 4);
        memcpy(fb + start, &len, 4);
        fde_at[nfde++] = start;
        put32(0); /* 区切り */
    }
    /* fb は動かないメモリに写してから登録する (登録した場所はずっと使われる) */
    uint8_t *keep = malloc(fl ? fl : 1);
    memcpy(keep, fb, fl);
    for (size_t i = 0; i < nfde; i++) __unw_add_dynamic_fde((uintptr_t) (keep + fde_at[i]));
    free(fb);
    fb = NULL;
    fl = fc = 0;
    free(fde_at);
    free(fs);
    return (int) nfde + dwarf;
}

/* ------------------------------------------------------------------ スレッドごとの変数 (TLV) */

struct tlv_desc { void *thunk; unsigned long key; unsigned long offset; };

static pthread_key_t tlv_key;
static uint8_t *tlv_tmpl;
static size_t tlv_size;

void *machorun_tlv_get(struct tlv_desc *d);
void *machorun_tlv_get(struct tlv_desc *d) {
    uint8_t *blk = pthread_getspecific(tlv_key);
    if (!blk) {
        blk = calloc(1, tlv_size ? tlv_size : 1);
        if (!blk) abort();
        memcpy(blk, tlv_tmpl, tlv_size);
        pthread_setspecific(tlv_key, blk);
    }
    return blk + d->offset;
}

/*
 * Mac の決まり: この関数は x0 しか変えてはいけない (x16・x17 は使ってよい)。
 * C の関数を呼ぶ前に、ほかのレジスタ (浮動小数点も全部) を残しておく。
 */
#if defined(__aarch64__)
__asm__(
    ".text\n"
    ".p2align 2\n"
    ".globl machorun_tlv_thunk\n"
    ".type machorun_tlv_thunk, %function\n"
    "machorun_tlv_thunk:\n"
    "  stp x29, x30, [sp, #-16]!\n"
    "  mov x29, sp\n"
    "  sub sp, sp, #640\n"
    "  stp x1, x2, [sp, #0]\n"
    "  stp x3, x4, [sp, #16]\n"
    "  stp x5, x6, [sp, #32]\n"
    "  stp x7, x8, [sp, #48]\n"
    "  stp x9, x10, [sp, #64]\n"
    "  stp x11, x12, [sp, #80]\n"
    "  stp x13, x14, [sp, #96]\n"
    "  stp x15, x18, [sp, #112]\n"
    "  stp q0, q1, [sp, #128]\n"
    "  stp q2, q3, [sp, #160]\n"
    "  stp q4, q5, [sp, #192]\n"
    "  stp q6, q7, [sp, #224]\n"
    "  stp q8, q9, [sp, #256]\n"
    "  stp q10, q11, [sp, #288]\n"
    "  stp q12, q13, [sp, #320]\n"
    "  stp q14, q15, [sp, #352]\n"
    "  stp q16, q17, [sp, #384]\n"
    "  stp q18, q19, [sp, #416]\n"
    "  stp q20, q21, [sp, #448]\n"
    "  stp q22, q23, [sp, #480]\n"
    "  stp q24, q25, [sp, #512]\n"
    "  stp q26, q27, [sp, #544]\n"
    "  stp q28, q29, [sp, #576]\n"
    "  stp q30, q31, [sp, #608]\n"
    "  bl machorun_tlv_get\n"
    "  ldp x1, x2, [sp, #0]\n"
    "  ldp x3, x4, [sp, #16]\n"
    "  ldp x5, x6, [sp, #32]\n"
    "  ldp x7, x8, [sp, #48]\n"
    "  ldp x9, x10, [sp, #64]\n"
    "  ldp x11, x12, [sp, #80]\n"
    "  ldp x13, x14, [sp, #96]\n"
    "  ldp x15, x18, [sp, #112]\n"
    "  ldp q0, q1, [sp, #128]\n"
    "  ldp q2, q3, [sp, #160]\n"
    "  ldp q4, q5, [sp, #192]\n"
    "  ldp q6, q7, [sp, #224]\n"
    "  ldp q8, q9, [sp, #256]\n"
    "  ldp q10, q11, [sp, #288]\n"
    "  ldp q12, q13, [sp, #320]\n"
    "  ldp q14, q15, [sp, #352]\n"
    "  ldp q16, q17, [sp, #384]\n"
    "  ldp q18, q19, [sp, #416]\n"
    "  ldp q20, q21, [sp, #448]\n"
    "  ldp q22, q23, [sp, #480]\n"
    "  ldp q24, q25, [sp, #512]\n"
    "  ldp q26, q27, [sp, #544]\n"
    "  ldp q28, q29, [sp, #576]\n"
    "  ldp q30, q31, [sp, #608]\n"
    "  add sp, sp, #640\n"
    "  ldp x29, x30, [sp], #16\n"
    "  ret\n"
    ".size machorun_tlv_thunk, .-machorun_tlv_thunk\n");
#else
/* Intel Mac: 呼ばれた側は rax しか変えてはいけない。ほかのレジスタ (xmm も) を残して C の関数を呼ぶ */
__asm__(
    ".text\n"
    ".p2align 4\n"
    ".globl machorun_tlv_thunk\n"
    ".type machorun_tlv_thunk, @function\n"
    "machorun_tlv_thunk:\n"
    "  pushq %rbp\n"
    "  movq %rsp, %rbp\n"
    "  pushq %rdi\n  pushq %rsi\n  pushq %rdx\n  pushq %rcx\n"
    "  pushq %r8\n  pushq %r9\n  pushq %r10\n  pushq %r11\n"
    "  subq $256, %rsp\n"
    "  movdqu %xmm0, 0(%rsp)\n  movdqu %xmm1, 16(%rsp)\n  movdqu %xmm2, 32(%rsp)\n  movdqu %xmm3, 48(%rsp)\n"
    "  movdqu %xmm4, 64(%rsp)\n  movdqu %xmm5, 80(%rsp)\n  movdqu %xmm6, 96(%rsp)\n  movdqu %xmm7, 112(%rsp)\n"
    "  movdqu %xmm8, 128(%rsp)\n  movdqu %xmm9, 144(%rsp)\n  movdqu %xmm10, 160(%rsp)\n  movdqu %xmm11, 176(%rsp)\n"
    "  movdqu %xmm12, 192(%rsp)\n  movdqu %xmm13, 208(%rsp)\n  movdqu %xmm14, 224(%rsp)\n  movdqu %xmm15, 240(%rsp)\n"
    "  call machorun_tlv_get\n"
    "  movdqu 0(%rsp), %xmm0\n  movdqu 16(%rsp), %xmm1\n  movdqu 32(%rsp), %xmm2\n  movdqu 48(%rsp), %xmm3\n"
    "  movdqu 64(%rsp), %xmm4\n  movdqu 80(%rsp), %xmm5\n  movdqu 96(%rsp), %xmm6\n  movdqu 112(%rsp), %xmm7\n"
    "  movdqu 128(%rsp), %xmm8\n  movdqu 144(%rsp), %xmm9\n  movdqu 160(%rsp), %xmm10\n  movdqu 176(%rsp), %xmm11\n"
    "  movdqu 192(%rsp), %xmm12\n  movdqu 208(%rsp), %xmm13\n  movdqu 224(%rsp), %xmm14\n  movdqu 240(%rsp), %xmm15\n"
    "  addq $256, %rsp\n"
    "  popq %r11\n  popq %r10\n  popq %r9\n  popq %r8\n"
    "  popq %rcx\n  popq %rdx\n  popq %rsi\n  popq %rdi\n"
    "  popq %rbp\n"
    "  ret\n"
    ".size machorun_tlv_thunk, .-machorun_tlv_thunk\n");
#endif
extern void machorun_tlv_thunk(void);
static void *tlv_thunk_addr(void) { return (void *) machorun_tlv_thunk; }

/* tmpl・size: 最初の値 (__thread_data と __thread_bss を並べたもの)。descs: __thread_vars */
void cxx_setup_tlv(const uint8_t *tmpl, size_t size, uint8_t *descs, size_t dsize) {
    static int made;
    if (!made) {
        pthread_key_create(&tlv_key, free);
        made = 1;
    }
    tlv_tmpl = malloc(size ? size : 1);
    memcpy(tlv_tmpl, tmpl, size);
    tlv_size = size;
    for (size_t o = 0; o + sizeof(struct tlv_desc) <= dsize; o += sizeof(struct tlv_desc)) {
        struct tlv_desc *d = (struct tlv_desc *) (descs + o);
        d->thunk = (void *) machorun_tlv_thunk;
        d->key = (unsigned long) tlv_key;
    }
}
