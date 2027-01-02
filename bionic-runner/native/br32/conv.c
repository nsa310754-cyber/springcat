/*
 * br32conv: 32bit の ARM の .so (armeabi-v7a) を、前もって翻訳した 64bit の .so (arm64-v8a) にする。
 *   br32conv 入力.so 出力.so [shorty の一覧]
 * 出力の .so の中身:
 *   - 翻訳したコード (AArch64)
 *   - もとの 32bit の .so (実行の仕組みが下の 4GB に置いて、データや再配置に使う)
 *   - Java から呼ばれる関数 (Java_...・JNI_OnLoad) の入口。libbr32rt.so の br32_jni_entry へ飛ぶ
 *   - 初めの処理: br32_register(情報) を呼ぶ
 * shorty の一覧は 1 行に「関数の名前 空白 shorty」(dex から作る)。
 */
#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xlate.h"

#define PAGE 0x4000u

static u8 *file;
static u32 fsize;
static u8 *img;
static u32 isize;

static void die(const char *m) { fprintf(stderr, "br32conv: %s\n", m); exit(1); }

/* ------------------------------------------------------------------ 出力の入れ物 */
typedef struct { u8 *b; size_t n, cap; } buf_t;
static void bput(buf_t *b, const void *p, size_t n) {
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 4096;
        while (nc < b->n + n) nc *= 2;
        b->b = realloc(b->b, nc);
        b->cap = nc;
    }
    if (p) memcpy(b->b + b->n, p, n); else memset(b->b + b->n, 0, n);
    b->n += n;
}
static void balign(buf_t *b, size_t a) { while (b->n % a) bput(b, NULL, 1); }
static u32 bstr(buf_t *b, const char *s) { u32 o = (u32) b->n; bput(b, s, strlen(s) + 1); return o; }

/* ------------------------------------------------------------------ 入口集め */
static u32 *ents;
static u32 nents, capents;
static u32 code_lo, code_hi;
typedef struct { u32 lo, hi; } rng_t;
static rng_t xr[64];
static int nxr;

static int in_exec(u32 a) {
    a &= ~1u;
    if (nxr) {
        for (int i = 0; i < nxr; i++) if (a >= xr[i].lo && a < xr[i].hi) return 1;
        return 0;
    }
    return a >= code_lo && a < code_hi;
}

static void add_ent(u32 key) {
    if (!in_exec(key)) return;
    if (!(key & 1) && (key & 3)) return; /* ARM の命令は 4 の倍数 */
    if (nents == capents) { capents = capents ? capents * 2 : 1024; ents = realloc(ents, capents * 4); }
    ents[nents++] = key;
}

static u32 rd32(u32 a) { u32 v = 0; if (a + 4 <= isize) memcpy(&v, img + a, 4); return v; }

static u32 sleb(const u8 **pp) {
    const u8 *p = *pp;
    u32 r = 0;
    int sh = 0;
    u8 b;
    do { b = *p++; r |= (u32) (b & 0x7f) << sh; sh += 7; } while (b & 0x80);
    if (sh < 32 && (b & 0x40)) r |= ~0u << sh;
    *pp = p;
    return r;
}

static Elf32_Sym *dsym;
static const char *dstr;
static u32 nsym;

static void rel_one(u32 off, u32 info) {
    u32 t = ELF32_R_TYPE(info), s = ELF32_R_SYM(info);
    if (t == 23) add_ent(rd32(off));                          /* RELATIVE */
    else if ((t == 2 || t == 21 || t == 22) && s && s < nsym && dsym[s].st_shndx != SHN_UNDEF)
        add_ent(dsym[s].st_value + (t == 2 ? rd32(off) : 0));  /* ABS32・GLOB_DAT */
}

static int cmp_u32(const void *a, const void *b) {
    u32 x = (*(const u32 *) a) & ~1u, y = (*(const u32 *) b) & ~1u;
    return x < y ? -1 : x > y;
}

/* ------------------------------------------------------------------ AArch64 の命令 */
static u32 adrp(int rd, u32 pc, u32 target) {
    s64 d = ((s64) (target & ~0xfffu) - (s64) (pc & ~0xfffu)) >> 12;
    u32 lo = (u32) d & 3, hi = ((u32) d >> 2) & 0x7ffff;
    return 0x90000000u | lo << 29 | hi << 5 | (u32) rd;
}
static u32 addi(int rd, int rn, u32 imm) { return 0x91000000u | (imm & 0xfff) << 10 | (u32) rn << 5 | (u32) rd; }
static u32 ldrx(int rt, int rn, u32 off) { return 0xf9400000u | (off / 8) << 10 | (u32) rn << 5 | (u32) rt; }
#define BR_X17 0xd61f0220u

/* ------------------------------------------------------------------ shorty の一覧 */
typedef struct { char *name, *shorty; } sh_t;
static sh_t *shs;
static int nsh;

static const char *find_shorty(const char *name) {
    for (int i = 0; i < nsh; i++) if (!strcmp(shs[i].name, name)) return shs[i].shorty;
    return NULL;
}

static void load_shorty(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof line, f)) {
        char *sp = strchr(line, ' ');
        if (!sp) continue;
        *sp = 0;
        char *s2 = sp + 1;
        s2[strcspn(s2, "\r\n")] = 0;
        shs = realloc(shs, (size_t) (nsh + 1) * sizeof(sh_t));
        shs[nsh].name = strdup(line);
        shs[nsh].shorty = strdup(s2);
        nsh++;
    }
    fclose(f);
}

/* ------------------------------------------------------------------ 本体 */
typedef struct { const char *name; u32 key; u32 kind; const char *sig; } exp_t;

int main(int argc, char **argv) {
    if (argc < 3) die("使い方: br32conv 入力.so 出力.so [shorty の一覧]");
    FILE *f = fopen(argv[1], "rb");
    if (!f) die("入力を開けません");
    fseek(f, 0, SEEK_END);
    fsize = (u32) ftell(f);
    rewind(f);
    file = malloc(fsize);
    if (fread(file, 1, fsize, f) != fsize) die("入力を読めません");
    fclose(f);
    if (argc > 3) load_shorty(argv[3]);
    Elf32_Ehdr *e = (Elf32_Ehdr *) file;
    if (fsize < sizeof *e || memcmp(e->e_ident, ELFMAG, 4) || e->e_ident[EI_CLASS] != ELFCLASS32 || e->e_machine != EM_ARM)
        die("32bit の ARM の ELF ではありません");
    Elf32_Phdr *ph = (Elf32_Phdr *) (file + e->e_phoff);
    u32 end = 0;
    code_lo = ~0u;
    for (int i = 0; i < e->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_vaddr + ph[i].p_memsz > end) end = ph[i].p_vaddr + ph[i].p_memsz;
        if (ph[i].p_flags & PF_X) {
            if (ph[i].p_vaddr < code_lo) code_lo = ph[i].p_vaddr;
            if (ph[i].p_vaddr + ph[i].p_filesz > code_hi) code_hi = ph[i].p_vaddr + ph[i].p_filesz;
        }
    }
    isize = (end + 0xfff) & ~0xfffu;
    img = calloc(1, isize + 16);
    for (int i = 0; i < e->e_phnum; i++)
        if (ph[i].p_type == PT_LOAD) memcpy(img + ph[i].p_vaddr, file + ph[i].p_offset, ph[i].p_filesz);
    /* 命令のある節 (あれば) */
    Elf32_Shdr *sh = e->e_shoff && e->e_shnum ? (Elf32_Shdr *) (file + e->e_shoff) : NULL;
    if (sh) {
        for (int i = 0; i < e->e_shnum && nxr < 64; i++)
            if ((sh[i].sh_flags & SHF_EXECINSTR) && sh[i].sh_size) { xr[nxr].lo = sh[i].sh_addr; xr[nxr].hi = sh[i].sh_addr + sh[i].sh_size; nxr++; }
    }
    /* dynamic */
    Elf32_Dyn *dyn = NULL;
    for (int i = 0; i < e->e_phnum; i++) if (ph[i].p_type == PT_DYNAMIC) dyn = (Elf32_Dyn *) (img + ph[i].p_vaddr);
    if (!dyn) die("PT_DYNAMIC がありません");
    u32 symtab = 0, strtab = 0, hash = 0, gnuhash = 0, rel = 0, relsz = 0, jmprel = 0, pltsz = 0, arel = 0, arelsz = 0, relr = 0, relrsz = 0;
    u32 init = 0, ia = 0, iasz = 0, fa = 0, fasz = 0, soname = 0;
    for (Elf32_Dyn *d = dyn; d->d_tag != DT_NULL; d++) {
        u32 v = d->d_un.d_val;
        switch (d->d_tag) {
            case DT_SYMTAB: symtab = v; break;
            case DT_STRTAB: strtab = v; break;
            case DT_HASH: hash = v; break;
            case DT_GNU_HASH: gnuhash = v; break;
            case DT_REL: rel = v; break;
            case DT_RELSZ: relsz = v; break;
            case DT_JMPREL: jmprel = v; break;
            case DT_PLTRELSZ: pltsz = v; break;
            case 0x6000000f: arel = v; break;
            case 0x60000010: arelsz = v; break;
            case 36: case 0x6fffe000: relr = v; break;
            case 35: case 0x6fffe001: relrsz = v; break;
            case DT_INIT: init = v; break;
            case DT_INIT_ARRAY: ia = v; break;
            case DT_INIT_ARRAYSZ: iasz = v; break;
            case DT_FINI_ARRAY: fa = v; break;
            case DT_FINI_ARRAYSZ: fasz = v; break;
            case DT_SONAME: soname = v; break;
            default: break;
        }
    }
    dsym = (Elf32_Sym *) (img + symtab);
    dstr = (const char *) (img + strtab);
    if (hash) nsym = ((u32 *) (img + hash))[1];
    else if (gnuhash) {
        u32 *gh = (u32 *) (img + gnuhash);
        u32 nb = gh[0], so = gh[1], bs = gh[2];
        u32 *bk = gh + 4 + bs, *ch = bk + nb;
        u32 mx = 0;
        for (u32 i = 0; i < nb; i++) if (bk[i] > mx) mx = bk[i];
        if (mx >= so) { while (!(ch[mx - so] & 1)) mx++; }
        nsym = mx + 1;
    } else nsym = (strtab > symtab) ? (strtab - symtab) / 16 : 0;
    /* 入口: 記号 */
    exp_t *exps = NULL;
    int nexp = 0;
    for (u32 i = 1; i < nsym; i++) {
        Elf32_Sym *s = &dsym[i];
        if (s->st_shndx == SHN_UNDEF || ELF32_ST_TYPE(s->st_info) != STT_FUNC) continue;
        add_ent(s->st_value);
        const char *nm = dstr + s->st_name;
        int kind = -1;
        if (!strcmp(nm, "JNI_OnLoad")) kind = 0;
        else if (!strcmp(nm, "JNI_OnUnload")) kind = 1;
        else if (!strncmp(nm, "Java_", 5)) kind = find_shorty(nm) ? 2 : 3;
        if (kind >= 0 && ELF32_ST_BIND(s->st_info) != STB_LOCAL) {
            exps = realloc(exps, (size_t) (nexp + 1) * sizeof(exp_t));
            exps[nexp].name = nm;
            exps[nexp].key = s->st_value;
            exps[nexp].kind = (u32) kind;
            exps[nexp].sig = kind == 2 ? find_shorty(nm) : NULL;
            nexp++;
        }
    }
    /* .symtab (消されていなければ) */
    if (sh) {
        for (int i = 0; i < e->e_shnum; i++) {
            if (sh[i].sh_type != SHT_SYMTAB) continue;
            Elf32_Sym *sy = (Elf32_Sym *) (file + sh[i].sh_offset);
            const char *st = (const char *) (file + sh[sh[i].sh_link].sh_offset);
            u32 n = sh[i].sh_size / sizeof *sy;
            for (u32 k = 0; k < n; k++) {
                if (sy[k].st_shndx == SHN_UNDEF) continue;
                if (ELF32_ST_TYPE(sy[k].st_info) == STT_FUNC) add_ent(sy[k].st_value);
                else if (!strncmp(st + sy[k].st_name, "$t", 2) && (st[sy[k].st_name + 2] == 0 || st[sy[k].st_name + 2] == '.')) add_ent(sy[k].st_value | 1);
                else if (!strncmp(st + sy[k].st_name, "$a", 2) && (st[sy[k].st_name + 2] == 0 || st[sy[k].st_name + 2] == '.')) add_ent(sy[k].st_value);
            }
        }
    }
    /* 初めと終わりの関数・再配置の先 */
    if (init) add_ent(init);
    for (u32 i = 0; i < iasz / 4; i++) add_ent(rd32(ia + 4 * i));
    for (u32 i = 0; i < fasz / 4; i++) add_ent(rd32(fa + 4 * i));
    for (u32 i = 0; i < relsz / 8; i++) rel_one(rd32(rel + 8 * i), rd32(rel + 8 * i + 4));
    for (u32 i = 0; i < pltsz / 8; i++) rel_one(rd32(jmprel + 8 * i), rd32(jmprel + 8 * i + 4));
    if (arel && arelsz >= 4 && !memcmp(img + arel, "APS2", 4)) {
        const u8 *p = img + arel + 4;
        u32 n = sleb(&p), off = sleb(&p), done = 0;
        while (done < n) {
            u32 gs = sleb(&p), gf = sleb(&p), od = 0, info = 0;
            if (gf & 2) od = sleb(&p);
            if (gf & 1) info = sleb(&p);
            if ((gf & 8) && (gf & 4)) sleb(&p);
            for (u32 i = 0; i < gs; i++) {
                off += (gf & 2) ? od : sleb(&p);
                if (!(gf & 1)) info = sleb(&p);
                if ((gf & 8) && !(gf & 4)) sleb(&p);
                rel_one(off, info);
            }
            done += gs;
        }
    }
    if (relr) {
        u32 where = 0;
        for (u32 i = 0; i < relrsz / 4; i++) {
            u32 en = rd32(relr + 4 * i);
            if (!(en & 1)) { where = en; add_ent(rd32(where)); where += 4; }
            else {
                u32 w = where;
                for (en >>= 1; en; en >>= 1, w += 4) if (en & 1) add_ent(rd32(w));
                where += 31 * 4;
            }
        }
    }
    /* C++ の例外の表 (.ARM.exidx): 関数の始まり。Thumb かどうかは書かれていないので、
       いちばん近い (前の) 分かっている入口に合わせる */
    {
        u32 nk = nents;
        u32 *known = malloc(sizeof(u32) * (nk + 1));
        memcpy(known, ents, sizeof(u32) * nk);
        qsort(known, nk, sizeof(u32), cmp_u32);
        u32 nthumb = 0;
        for (u32 i = 0; i < nk; i++) nthumb += known[i] & 1;
        u32 def_t = nthumb * 2 >= nk ? 1 : 0;
        for (int i = 0; i < e->e_phnum; i++) {
            if (ph[i].p_type != 0x70000001) continue;
            for (u32 k = 0; k < ph[i].p_memsz / 8; k++) {
                u32 a = ph[i].p_vaddr + 8 * k, w = rd32(a);
                u32 off = (w & 0x40000000u) ? (w | 0x80000000u) : (w & 0x7fffffffu);
                u32 fa = (a + off) & ~1u;
                /* 二分探索: fa 以下でいちばん大きい */
                u32 lo = 0, hi = nk, t = def_t;
                while (lo < hi) { u32 m = (lo + hi) / 2; if ((known[m] & ~1u) <= fa) lo = m + 1; else hi = m; }
                if (lo) t = known[lo - 1] & 1;
                add_ent(fa | t);
            }
        }
        free(known);
    }
    /* 試しのため: BR32_FORCE=all か番号の並びで、その命令を仮想 CPU に回す */
    {
        extern u8 xl_force_fb[];
        const char *fs = getenv("BR32_FORCE");
        if (fs) {
            if (!strcmp(fs, "all")) memset(xl_force_fb, 1, OP_COUNT);
            else for (const char *q = fs; *q;) { int v = atoi(q); if (v >= 0 && v < OP_COUNT) xl_force_fb[v] = 1; while (*q && *q != ',') q++; if (*q) q++; }
        }
    }
    /* 翻訳 */
    static xl_t x;
    xl_init(&x, img, isize, code_lo, code_hi);
    for (u32 i = 0; i < nents; i++) xl_add_entry(&x, ents[i]);
    if (xl_run(&x)) die("翻訳に失敗しました");
    fprintf(stderr, "br32conv: 命令 %u (そのまま %u、仮想 CPU %u)、コード %u バイト、入口 %u、Java の関数 %d\n",
            x.n_insn, x.n_native, x.n_fallback, x.ncode * 4, x.nent, nexp);

    if (getenv("BR32_STATS")) {
        extern u32 xl_fb_count[];
        for (int i = 0; i < OP_COUNT; i++) if (xl_fb_count[i]) fprintf(stderr, "  %s: %u\n", op_name(i), xl_fb_count[i]);
    }
    const char *name = strrchr(argv[2], '/');
    name = name ? name + 1 : argv[2];
    if (soname) name = dstr + soname;

    /* ---------------------------------------------------------- 出力を組み立てる */
    enum { S_NULL, S_DYNSYM, S_DYNSTR, S_HASH, S_RELA, S_RODATA, S_TEXT, S_INITARR, S_DYNAMIC, S_GOT, S_SHSTR, S_N };
    int nphdr = 6;
    u32 nds = 4 + (u32) nexp;
    buf_t dstrb = {0};
    bput(&dstrb, "", 1);
    u32 n_rt = bstr(&dstrb, "libbr32rt.so");
    u32 n_so = bstr(&dstrb, name);
    u32 n_entry = bstr(&dstrb, "br32_jni_entry");
    u32 n_reg = bstr(&dstrb, "br32_register");
    u32 n_desc = bstr(&dstrb, "__br32_desc");
    u32 *n_exp = malloc(sizeof(u32) * (size_t) (nexp + 1));
    for (int i = 0; i < nexp; i++) n_exp[i] = bstr(&dstrb, exps[i].name);

    /* R の部分の並び */
    u32 off = 64 + 56 * (u32) nphdr;
    u32 o_dynsym = (off + 7) & ~7u; off = o_dynsym + 24 * nds;
    u32 o_dynstr = off; off += (u32) dstrb.n;
    off = (off + 7) & ~7u;
    u32 nbucket = nds | 1;
    u32 o_hash = off; off += 4 * (2 + nbucket + nds);
    off = (off + 7) & ~7u;
    u32 nrela = 3;
    u32 o_rela = off; off += 24 * nrela;
    off = (off + 15) & ~15u;
    u32 o_ro = off;
    /* rodata: desc (72) | 名前 | 入口の表 | 関数の表 | 型の文字列 | もとの ELF */
    buf_t ro = {0};
    bput(&ro, NULL, sizeof(u32) * 2 + 8 * 9);
    u32 r_name = bstr(&ro, name);
    balign(&ro, 8);
    u32 r_ents = (u32) ro.n;
    for (u32 i = 0; i < x.nent; i++) { u32 kv[2] = {x.ent[i].key, x.ent[i].off}; bput(&ro, kv, 8); }
    u32 r_funcs = (u32) ro.n;
    bput(&ro, NULL, 24 * (size_t) nexp);
    u32 *r_sig = calloc((size_t) nexp + 1, 4);
    for (int i = 0; i < nexp; i++) if (exps[i].sig) r_sig[i] = bstr(&ro, exps[i].sig);
    balign(&ro, 16);
    u32 r_guest = (u32) ro.n;
    bput(&ro, file, fsize);
    off += (u32) ro.n;
    u32 r_end = off;

    /* RX: 入口の踏み台 (5 命令ずつ) + 初めの処理 + 翻訳したコード */
    u32 o_text = (r_end + PAGE - 1) & ~(PAGE - 1);
    u32 o_stubs = o_text;
    u32 o_init = o_stubs + 20 * (u32) nexp;
    u32 o_code = (o_init + 20 + 15) & ~15u;
    u32 text_end = o_code + x.ncode * 4;

    /* RW: init_array (8)・dynamic・GOT (2) */
    u32 o_rw = (text_end + PAGE - 1) & ~(PAGE - 1);
    u32 o_initarr = o_rw;
    u32 ndyn = 18;
    u32 o_dynamic = o_initarr + 8;
    u32 o_got = o_dynamic + 16 * ndyn;
    u32 rw_end = o_got + 16;

    /* desc を書く (この構造からの差) */
    {
        u8 *d = ro.b;
        u32 magic = 0x32335242u, ver = 1;
        memcpy(d, &magic, 4);
        memcpy(d + 4, &ver, 4);
        s64 v[9];
        v[0] = (s64) r_name;
        v[1] = (s64) r_guest;
        v[2] = (s64) fsize;
        v[3] = (s64) o_code - (s64) o_ro;
        v[4] = (s64) x.ncode * 4;
        v[5] = (s64) r_ents;
        v[6] = (s64) x.nent;
        v[7] = (s64) r_funcs;
        v[8] = (s64) nexp;
        memcpy(d + 8, v, sizeof v);
        for (int i = 0; i < nexp; i++) {
            u8 *fp = d + r_funcs + 24 * (u32) i;
            u32 kk[2] = {exps[i].key, exps[i].kind};
            memcpy(fp, kk, 8);
            s64 sg = exps[i].sig ? (s64) r_sig[i] - (s64) (r_funcs + 24 * (u32) i) : 0;
            s64 ds = -(s64) (r_funcs + 24 * (u32) i);
            memcpy(fp + 8, &sg, 8);
            memcpy(fp + 16, &ds, 8);
        }
    }

    buf_t out = {0};
    bput(&out, NULL, rw_end);
    u8 *o = out.b;
    /* ELF ヘッダ */
    Elf64_Ehdr *eh = (Elf64_Ehdr *) o;
    memcpy(eh->e_ident, ELFMAG, 4);
    eh->e_ident[EI_CLASS] = ELFCLASS64;
    eh->e_ident[EI_DATA] = ELFDATA2LSB;
    eh->e_ident[EI_VERSION] = EV_CURRENT;
    eh->e_type = ET_DYN;
    eh->e_machine = EM_AARCH64;
    eh->e_version = EV_CURRENT;
    eh->e_phoff = 64;
    eh->e_ehsize = 64;
    eh->e_phentsize = 56;
    eh->e_phnum = (u16) nphdr;
    eh->e_shentsize = 64;
    eh->e_shnum = S_N;
    eh->e_shstrndx = S_SHSTR;
    Elf64_Phdr *p = (Elf64_Phdr *) (o + 64);
    p[0] = (Elf64_Phdr) {PT_PHDR, PF_R, 64, 64, 64, 56u * (u32) nphdr, 56u * (u32) nphdr, 8};
    p[1] = (Elf64_Phdr) {PT_LOAD, PF_R, 0, 0, 0, r_end, r_end, PAGE};
    p[2] = (Elf64_Phdr) {PT_LOAD, PF_R | PF_X, o_text, o_text, o_text, text_end - o_text, text_end - o_text, PAGE};
    p[3] = (Elf64_Phdr) {PT_LOAD, PF_R | PF_W, o_rw, o_rw, o_rw, rw_end - o_rw, rw_end - o_rw, PAGE};
    p[4] = (Elf64_Phdr) {PT_DYNAMIC, PF_R | PF_W, o_dynamic, o_dynamic, o_dynamic, 16 * ndyn, 16 * ndyn, 8};
    p[5] = (Elf64_Phdr) {PT_GNU_STACK, PF_R | PF_W, 0, 0, 0, 0, 0, 16};
    /* dynsym */
    Elf64_Sym *ds = (Elf64_Sym *) (o + o_dynsym);
    ds[1] = (Elf64_Sym) {n_entry, ELF64_ST_INFO(STB_GLOBAL, STT_FUNC), 0, SHN_UNDEF, 0, 0};
    ds[2] = (Elf64_Sym) {n_reg, ELF64_ST_INFO(STB_GLOBAL, STT_FUNC), 0, SHN_UNDEF, 0, 0};
    ds[3] = (Elf64_Sym) {n_desc, ELF64_ST_INFO(STB_GLOBAL, STT_OBJECT), 0, S_RODATA, o_ro, 72};
    for (int i = 0; i < nexp; i++)
        ds[4 + i] = (Elf64_Sym) {n_exp[i], ELF64_ST_INFO(STB_GLOBAL, STT_FUNC), 0, S_TEXT, o_stubs + 20 * (u32) i, 20};
    memcpy(o + o_dynstr, dstrb.b, dstrb.n);
    /* hash */
    {
        u32 *h = (u32 *) (o + o_hash);
        h[0] = nbucket;
        h[1] = nds;
        u32 *bk = h + 2, *ch = bk + nbucket;
        for (u32 i = 1; i < nds; i++) {
            const char *s = (const char *) dstrb.b + ds[i].st_name;
            u32 hv = 0, g;
            while (*s) { hv = (hv << 4) + (u8) *s++; g = hv & 0xf0000000u; if (g) hv ^= g >> 24; hv &= ~g; }
            u32 b = hv % nbucket;
            ch[i] = bk[b];
            bk[b] = i;
        }
    }
    /* rela */
    Elf64_Rela *ra = (Elf64_Rela *) (o + o_rela);
    ra[0] = (Elf64_Rela) {o_initarr, ELF64_R_INFO(0, R_AARCH64_RELATIVE), (s64) o_init};
    ra[1] = (Elf64_Rela) {o_got, ELF64_R_INFO(1, R_AARCH64_GLOB_DAT), 0};
    ra[2] = (Elf64_Rela) {o_got + 8, ELF64_R_INFO(2, R_AARCH64_GLOB_DAT), 0};
    memcpy(o + o_ro, ro.b, ro.n);
    /* 入口の踏み台: x16 = br32_func_t、x17 = br32_jni_entry */
    for (int i = 0; i < nexp; i++) {
        u32 pc = o_stubs + 20 * (u32) i;
        u32 fd = o_ro + r_funcs + 24 * (u32) i;
        u32 ins[5] = {adrp(16, pc, fd), addi(16, 16, fd & 0xfff), adrp(17, pc + 8, o_got), ldrx(17, 17, o_got & 0xfff), BR_X17};
        memcpy(o + pc, ins, 20);
    }
    /* 初めの処理: x0 = desc、br32_register へ */
    {
        u32 pc = o_init;
        u32 ins[5] = {adrp(0, pc, o_ro), addi(0, 0, o_ro & 0xfff), adrp(17, pc + 8, o_got + 8), ldrx(17, 17, (o_got + 8) & 0xfff), BR_X17};
        memcpy(o + pc, ins, 20);
    }
    memcpy(o + o_code, x.code, x.ncode * 4);
    /* dynamic */
    Elf64_Dyn *dy = (Elf64_Dyn *) (o + o_dynamic);
    int k = 0;
    dy[k++] = (Elf64_Dyn) {DT_NEEDED, {n_rt}};
    dy[k++] = (Elf64_Dyn) {DT_SONAME, {n_so}};
    dy[k++] = (Elf64_Dyn) {DT_HASH, {o_hash}};
    dy[k++] = (Elf64_Dyn) {DT_STRTAB, {o_dynstr}};
    dy[k++] = (Elf64_Dyn) {DT_SYMTAB, {o_dynsym}};
    dy[k++] = (Elf64_Dyn) {DT_STRSZ, {dstrb.n}};
    dy[k++] = (Elf64_Dyn) {DT_SYMENT, {24}};
    dy[k++] = (Elf64_Dyn) {DT_RELA, {o_rela}};
    dy[k++] = (Elf64_Dyn) {DT_RELASZ, {24 * nrela}};
    dy[k++] = (Elf64_Dyn) {DT_RELAENT, {24}};
    dy[k++] = (Elf64_Dyn) {DT_RELACOUNT, {1}};
    dy[k++] = (Elf64_Dyn) {DT_INIT_ARRAY, {o_initarr}};
    dy[k++] = (Elf64_Dyn) {DT_INIT_ARRAYSZ, {8}};
    dy[k++] = (Elf64_Dyn) {DT_FLAGS, {DF_BIND_NOW}};
    dy[k++] = (Elf64_Dyn) {DT_FLAGS_1, {DF_1_NOW}};
    while (k < (int) ndyn) dy[k++] = (Elf64_Dyn) {DT_NULL, {0}};
    /* 節の名前と節の見出し (ファイルの終わり) */
    buf_t shs = {0};
    bput(&shs, "", 1);
    u32 sn[S_N] = {0};
    const char *snames[S_N] = {"", ".dynsym", ".dynstr", ".hash", ".rela.dyn", ".rodata", ".text", ".init_array", ".dynamic", ".got", ".shstrtab"};
    for (int i = 1; i < S_N; i++) sn[i] = bstr(&shs, snames[i]);
    u32 o_shstr = (u32) out.n;
    bput(&out, shs.b, shs.n);
    balign(&out, 8);
    u32 o_sh = (u32) out.n;
    bput(&out, NULL, 64 * S_N);
    o = out.b;
    eh = (Elf64_Ehdr *) o;
    eh->e_shoff = o_sh;
    Elf64_Shdr *s = (Elf64_Shdr *) (o + o_sh);
    s[S_DYNSYM] = (Elf64_Shdr) {sn[S_DYNSYM], SHT_DYNSYM, SHF_ALLOC, o_dynsym, o_dynsym, 24 * nds, S_DYNSTR, 1, 8, 24};
    s[S_DYNSTR] = (Elf64_Shdr) {sn[S_DYNSTR], SHT_STRTAB, SHF_ALLOC, o_dynstr, o_dynstr, dstrb.n, 0, 0, 1, 0};
    s[S_HASH] = (Elf64_Shdr) {sn[S_HASH], SHT_HASH, SHF_ALLOC, o_hash, o_hash, 4 * (2 + nbucket + nds), S_DYNSYM, 0, 8, 4};
    s[S_RELA] = (Elf64_Shdr) {sn[S_RELA], SHT_RELA, SHF_ALLOC, o_rela, o_rela, 24 * nrela, S_DYNSYM, 0, 8, 24};
    s[S_RODATA] = (Elf64_Shdr) {sn[S_RODATA], SHT_PROGBITS, SHF_ALLOC, o_ro, o_ro, ro.n, 0, 0, 16, 0};
    s[S_TEXT] = (Elf64_Shdr) {sn[S_TEXT], SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, o_text, o_text, text_end - o_text, 0, 0, 16, 0};
    s[S_INITARR] = (Elf64_Shdr) {sn[S_INITARR], SHT_INIT_ARRAY, SHF_ALLOC | SHF_WRITE, o_initarr, o_initarr, 8, 0, 0, 8, 8};
    s[S_DYNAMIC] = (Elf64_Shdr) {sn[S_DYNAMIC], SHT_DYNAMIC, SHF_ALLOC | SHF_WRITE, o_dynamic, o_dynamic, 16 * ndyn, S_DYNSTR, 0, 8, 16};
    s[S_GOT] = (Elf64_Shdr) {sn[S_GOT], SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, o_got, o_got, 16, 0, 0, 8, 8};
    s[S_SHSTR] = (Elf64_Shdr) {sn[S_SHSTR], SHT_STRTAB, 0, 0, o_shstr, shs.n, 0, 0, 1, 0};
    FILE *w = fopen(argv[2], "wb");
    if (!w) die("出力を開けません");
    if (fwrite(out.b, 1, out.n, w) != out.n) die("出力を書けません");
    fclose(w);
    return 0;
}
