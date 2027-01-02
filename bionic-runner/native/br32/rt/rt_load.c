/*
 * br32: ゲストの部品 (32bit の ARM の .so) を下の 4GB に置き、つなぎ (再配置) をして、初めの処理を動かす。
 */
#include <dlfcn.h>
#include <elf.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <android/log.h>
#include "rt.h"

glib_t *g_libs;
pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_stderr_log = -1;

void rt_log(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    __android_log_write(ANDROID_LOG_INFO, "br32", buf);
    if (g_stderr_log < 0) g_stderr_log = getenv("BR32_STDERR") != NULL;
    if (g_stderr_log) fprintf(stderr, "[br32] %s\n", buf);
}

void rt_fatal(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    __android_log_write(ANDROID_LOG_FATAL, "br32", buf);
    fprintf(stderr, "[br32] 止まります: %s\n", buf);
    abort();
}

/* ------------------------------------------------------------------ 記号の表 */

#ifndef R_ARM_RELATIVE
#define R_ARM_RELATIVE 23
#endif
#define R_ARM_ABS32_ 2
#define R_ARM_REL32_ 3
#define R_ARM_GLOB_DAT_ 21
#define R_ARM_JUMP_SLOT_ 22
#define R_ARM_IRELATIVE_ 160
#define DT_ANDROID_REL_ 0x6000000f
#define DT_ANDROID_RELSZ_ 0x60000010
#define DT_RELR_ 36
#define DT_RELRSZ_ 35
#define DT_ANDROID_RELR_ 0x6fffe000
#define DT_ANDROID_RELRSZ_ 0x6fffe001

static Elf32_Sym *lib_sym(glib_t *l, u32 i) { return (Elf32_Sym *) G(l->base + l->dynsym) + i; }
static const char *lib_str(glib_t *l, u32 off) { return (const char *) G(l->base + l->dynstr + off); }

static u32 elf_hash(const char *s) {
    u32 h = 0, g;
    while (*s) {
        h = (h << 4) + (u8) *s++;
        g = h & 0xf0000000u;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static u32 gnu_hash(const char *s) {
    u32 h = 5381;
    while (*s) h = h * 33 + (u8) *s++;
    return h;
}

/* 部品の中で定義された記号を探す */
static u32 lib_lookup(glib_t *l, const char *name, int *found) {
    *found = 0;
    if (l->gnuhash) {
        u32 *gh = G(l->base + l->gnuhash);
        u32 nbuckets = gh[0], symoffset = gh[1], bloom_size = gh[2];
        u32 *buckets = gh + 4 + bloom_size;
        u32 *chain = buckets + nbuckets;
        u32 h = gnu_hash(name);
        u32 i = buckets[h % nbuckets];
        if (i < symoffset) return 0;
        for (;; i++) {
            u32 ch = chain[i - symoffset];
            if ((ch | 1) == (h | 1)) {
                Elf32_Sym *s = lib_sym(l, i);
                if (s->st_shndx != SHN_UNDEF && !strcmp(lib_str(l, s->st_name), name)) {
                    *found = 1;
                    return ELF32_ST_TYPE(s->st_info) == STT_TLS ? 0 : l->base + s->st_value;
                }
            }
            if (ch & 1) break;
        }
        return 0;
    }
    if (l->hash) {
        u32 *hh = G(l->base + l->hash);
        u32 nbucket = hh[0];
        u32 *bucket = hh + 2, *chain = bucket + nbucket;
        for (u32 i = bucket[elf_hash(name) % nbucket]; i; i = chain[i]) {
            Elf32_Sym *s = lib_sym(l, i);
            if (s->st_shndx != SHN_UNDEF && ELF32_ST_BIND(s->st_info) != STB_LOCAL && !strcmp(lib_str(l, s->st_name), name)) {
                *found = 1;
                return l->base + s->st_value;
            }
        }
    }
    return 0;
}

u32 rt_dlsym_guest(glib_t *l, const char *name, int *found) { return lib_lookup(l, name, found); }

u32 rt_find_guest_sym(const char *name, glib_t *skip) {
    int f;
    for (glib_t *l = g_libs; l; l = l->next) {
        if (l == skip) continue;
        u32 v = lib_lookup(l, name, &f);
        if (f) return v;
    }
    return 0;
}

glib_t *rt_lib_of(u32 addr) {
    for (glib_t *l = g_libs; l; l = l->next) if (addr >= l->base && addr < l->base + l->size) return l;
    return NULL;
}

/* 記号を解く: 自分 → ほかのゲストの部品 → 橋渡し */
static u32 resolve_sym(glib_t *l, u32 symi, int *ok) {
    Elf32_Sym *s = lib_sym(l, symi);
    const char *name = lib_str(l, s->st_name);
    int f;
    *ok = 1;
    if (s->st_shndx != SHN_UNDEF) {
        if (ELF32_ST_BIND(s->st_info) == STB_LOCAL) return l->base + s->st_value;
        u32 v = lib_lookup(l, name, &f);
        if (f) return v;
        return l->base + s->st_value;
    }
    for (glib_t *o = g_libs; o; o = o->next) {
        if (o == l) continue;
        u32 v = lib_lookup(o, name, &f);
        if (f) return v;
    }
    int is_data = 0;
    u32 t = thunk_for_symbol(name, &is_data);
    if (t) return t;
    if (ELF32_ST_BIND(s->st_info) == STB_WEAK) return 0;
    *ok = 0;
    rt_log("%s: 記号 %s が見つかりません", l->name, name);
    return 0;
}

static void do_rel(glib_t *l, u32 off, u32 info, int *bad) {
    u32 type = ELF32_R_TYPE(info), symi = ELF32_R_SYM(info);
    u32 *p = G(l->base + off);
    int ok;
    switch (type) {
        case 0: break;
        case R_ARM_RELATIVE: *p += l->base; break;
        case R_ARM_ABS32_: *p += resolve_sym(l, symi, &ok); break;
        case R_ARM_REL32_: *p += resolve_sym(l, symi, &ok) - (l->base + off); break;
        case R_ARM_GLOB_DAT_: case R_ARM_JUMP_SLOT_: {
            u32 v = resolve_sym(l, symi, &ok);
            *p = v;
            if (!ok) (*bad)++;
            break;
        }
        case R_ARM_IRELATIVE_: {
            u32 r = gcall(l->base + *p, 0, NULL);
            *p = r;
            break;
        }
        default:
            rt_log("%s: 知らない再配置 %u (場所 %x)", l->name, type, off);
            (*bad)++;
            break;
    }
}

static u32 sleb(const u8 **pp) {
    const u8 *p = *pp;
    u32 r = 0;
    int sh = 0;
    u8 b;
    do {
        b = *p++;
        r |= (u32) (b & 0x7f) << sh;
        sh += 7;
    } while (b & 0x80);
    if (sh < 32 && (b & 0x40)) r |= ~0u << sh;
    *pp = p;
    return r;
}

/* Android の詰めた再配置 (APS2) */
static void do_android_rel(glib_t *l, const u8 *p, u32 size, int *bad) {
    if (size < 4 || memcmp(p, "APS2", 4)) { rt_log("%s: APS2 ではありません", l->name); (*bad)++; return; }
    p += 4;
    u32 n = sleb(&p), off = sleb(&p);
    u32 done = 0;
    while (done < n) {
        u32 gsize = sleb(&p), gflags = sleb(&p);
        u32 odelta = 0, info = 0;
        if (gflags & 2) odelta = sleb(&p);
        if (gflags & 1) info = sleb(&p);
        if (gflags & 8) { if (gflags & 4) sleb(&p); }
        for (u32 i = 0; i < gsize; i++) {
            off += (gflags & 2) ? odelta : sleb(&p);
            if (!(gflags & 1)) info = sleb(&p);
            if ((gflags & 8) && !(gflags & 4)) sleb(&p);
            do_rel(l, off, info, bad);
        }
        done += gsize;
    }
}

static void do_relr(glib_t *l, const u32 *r, u32 size) {
    u32 where = 0;
    for (u32 i = 0; i < size / 4; i++) {
        u32 e = r[i];
        if (!(e & 1)) {
            where = e;
            *(u32 *) G(l->base + where) += l->base;
            where += 4;
        } else {
            u32 w = where;
            for (e >>= 1; e; e >>= 1, w += 4) if (e & 1) *(u32 *) G(l->base + w) += l->base;
            where += 31 * 4;
        }
    }
}

/* ------------------------------------------------------------------ 読み込み */

static const br32_desc_t *g_pending[64];

static glib_t *map_guest(const char *name, const u8 *file, u32 fsize) {
    const Elf32_Ehdr *e = (const Elf32_Ehdr *) file;
    if (fsize < sizeof *e || memcmp(e->e_ident, ELFMAG, 4) || e->e_machine != EM_ARM) {
        rt_log("%s: 32bit の ARM の ELF ではありません", name);
        return NULL;
    }
    const Elf32_Phdr *ph = (const Elf32_Phdr *) (file + e->e_phoff);
    u32 lo = 0xffffffffu, hi = 0;
    for (int i = 0; i < e->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_vaddr < lo) lo = ph[i].p_vaddr;
        if (ph[i].p_vaddr + ph[i].p_memsz > hi) hi = ph[i].p_vaddr + ph[i].p_memsz;
    }
    lo &= ~0xfffu;
    u32 size = ((hi - lo) + 0xffffu) & ~0xffffu;
    u32 m = lo_map(size, PROT_READ | PROT_WRITE);
    if (!m) { rt_log("%s: 下の 4GB に場所がありません (%u バイト)", name, size); return NULL; }
    glib_t *l = calloc(1, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", name);
    l->base = m - lo;
    l->size = size;
    l->file = file;
    l->file_size = fsize;
    for (int i = 0; i < e->e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD) {
            memcpy(G(l->base + ph[i].p_vaddr), file + ph[i].p_offset, ph[i].p_filesz);
        } else if (ph[i].p_type == 0x70000001) { /* PT_ARM_EXIDX */
            l->exidx = ph[i].p_vaddr;
            l->exidx_count = ph[i].p_memsz / 8;
        } else if (ph[i].p_type == PT_PHDR) {
            l->phdr = ph[i].p_vaddr;
        }
    }
    if (!l->phdr) l->phdr = lo + e->e_phoff; /* 最初の PT_LOAD に入っているはず */
    l->phnum = e->e_phnum;
    return l;
}

static int link_guest(glib_t *l) {
    const Elf32_Ehdr *e = (const Elf32_Ehdr *) l->file;
    const Elf32_Phdr *ph = (const Elf32_Phdr *) (l->file + e->e_phoff);
    const Elf32_Dyn *dyn = NULL;
    for (int i = 0; i < e->e_phnum; i++) if (ph[i].p_type == PT_DYNAMIC) dyn = G(l->base + ph[i].p_vaddr);
    if (!dyn) return -1;
    u32 rel = 0, relsz = 0, jmprel = 0, pltrelsz = 0, arel = 0, arelsz = 0, relr = 0, relrsz = 0;
    int nneeded = 0;
    for (const Elf32_Dyn *d = dyn; d->d_tag != DT_NULL; d++) {
        switch (d->d_tag) {
            case DT_SYMTAB: l->dynsym = d->d_un.d_ptr; break;
            case DT_STRTAB: l->dynstr = d->d_un.d_ptr; break;
            case DT_HASH: l->hash = d->d_un.d_ptr; break;
            case DT_GNU_HASH: l->gnuhash = d->d_un.d_ptr; break;
            case DT_REL: rel = d->d_un.d_ptr; break;
            case DT_RELSZ: relsz = d->d_un.d_val; break;
            case DT_JMPREL: jmprel = d->d_un.d_ptr; break;
            case DT_PLTRELSZ: pltrelsz = d->d_un.d_val; break;
            case DT_ANDROID_REL_: arel = d->d_un.d_ptr; break;
            case DT_ANDROID_RELSZ_: arelsz = d->d_un.d_val; break;
            case DT_RELR_: case DT_ANDROID_RELR_: relr = d->d_un.d_ptr; break;
            case DT_RELRSZ_: case DT_ANDROID_RELRSZ_: relrsz = d->d_un.d_val; break;
            case DT_NEEDED: nneeded++; break;
            default: break;
        }
    }
    l->needed = calloc((size_t) nneeded + 1, sizeof(char *));
    for (const Elf32_Dyn *d = dyn; d->d_tag != DT_NULL; d++) if (d->d_tag == DT_NEEDED) l->needed[l->nneeded++] = lib_str(l, d->d_un.d_val);
    /* 先に、必要なゲストの部品を読み込む */
    for (int i = 0; i < l->nneeded; i++) {
        const char *n = l->needed[i];
        int have = 0;
        for (glib_t *o = g_libs; o; o = o->next) if (!strcmp(o->name, n)) have = 1;
        if (!have) rt_load_by_name(n);
    }
    int bad = 0;
    if (relr) do_relr(l, G(l->base + relr), relrsz);
    if (arel) do_android_rel(l, G(l->base + arel), arelsz, &bad);
    for (u32 i = 0; i < relsz / 8; i++) {
        const Elf32_Rel *r = (const Elf32_Rel *) G(l->base + rel) + i;
        do_rel(l, r->r_offset, r->r_info, &bad);
    }
    for (u32 i = 0; i < pltrelsz / 8; i++) {
        const Elf32_Rel *r = (const Elf32_Rel *) G(l->base + jmprel) + i;
        do_rel(l, r->r_offset, r->r_info, &bad);
    }
    if (bad) rt_log("%s: つなげなかった記号が %d 個あります (呼ばれると止まります)", l->name, bad);
    return 0;
}

static void init_guest(glib_t *l) {
    const Elf32_Ehdr *e = (const Elf32_Ehdr *) l->file;
    const Elf32_Phdr *ph = (const Elf32_Phdr *) (l->file + e->e_phoff);
    const Elf32_Dyn *dyn = NULL;
    for (int i = 0; i < e->e_phnum; i++) if (ph[i].p_type == PT_DYNAMIC) dyn = G(l->base + ph[i].p_vaddr);
    u32 init = 0, arr = 0, arrsz = 0;
    for (const Elf32_Dyn *d = dyn; d && d->d_tag != DT_NULL; d++) {
        if (d->d_tag == DT_INIT) init = d->d_un.d_ptr;
        if (d->d_tag == DT_INIT_ARRAY) arr = d->d_un.d_ptr;
        if (d->d_tag == DT_INIT_ARRAYSZ) arrsz = d->d_un.d_val;
    }
    u32 args[3] = {0, 0, 0};
    if (init) gcall(l->base + init, 3, args);
    for (u32 i = 0; i < arrsz / 4; i++) {
        u32 f = ((u32 *) G(l->base + arr))[i];
        if (f && f != 0xffffffffu) gcall(f, 3, args);
    }
    l->inited = 1;
}

static void rt_global_init(void);

/* 生成した .so の初めの処理から呼ばれる */
void br32_register(const br32_desc_t *d) {
    rt_global_init();
    if (d->magic != BR32_MAGIC) rt_fatal("部品の情報がこわれています");
    const char *name = (const char *) d + d->name;
    pthread_mutex_lock(&g_lock);
    for (glib_t *o = g_libs; o; o = o->next) if (!strcmp(o->name, name)) { pthread_mutex_unlock(&g_lock); return; }
    glib_t *l = map_guest(name, (const u8 *) d + d->guest, (u32) d->guest_size);
    if (!l) { pthread_mutex_unlock(&g_lock); rt_fatal("%s を置けません", name); }
    /* 翻訳したコードの入口 */
    const u8 *code = (const u8 *) d + d->code;
    const br32_ent_t *ents = (const br32_ent_t *) ((const u8 *) d + d->ents);
    for (u64 i = 0; i < d->nent; i++) rt_add(l->base + ents[i].key, l->base, (u64) (uintptr_t) (code + ents[i].off));
    l->desc = d;
    l->next = g_libs;
    g_libs = l;
    pthread_mutex_unlock(&g_lock);
    gthread_t *t = rt_self();
    rt_cpu_init(&t->c);
    if (link_guest(l)) rt_log("%s: つなぎに失敗しました", name);
    rt_log("%s を読み込みました (場所 %08x、入口 %llu 個)", name, l->base, (unsigned long long) d->nent);
    init_guest(l);
}

glib_t *rt_load_by_name(const char *name) {
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    for (glib_t *o = g_libs; o; o = o->next) if (!strcmp(o->name, base)) return o;
    /* 生成した .so は、同じ名前でアプリの中にある。dlopen すると br32_register が呼ばれる */
    void *h = dlopen(base, RTLD_NOW | RTLD_GLOBAL);
    if (!h) return NULL;
    for (glib_t *o = g_libs; o; o = o->next) if (!strcmp(o->name, base)) { o->host_handle = h; return o; }
    return NULL;
}

/* ------------------------------------------------------------------ 全体の初め */

static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void do_global_init(void) {
    u32 exitpage = lo_map(0x10000, PROT_READ);
    rt_init(exitpage);
    g_rt.thunk = thunk_dispatch;
    thunk_init();
    libc_init();
    jni_init();
    (void) g_pending;
}

static void rt_global_init(void) { pthread_once(&g_once, do_global_init); }
