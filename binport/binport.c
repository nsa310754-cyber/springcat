/*
 * binport - 実行ファイル (ELF / Windows の EXE) の中からソースコードを探し、
 *           見つかったら、もう一方の形式 (ELF → EXE / EXE → ELF) 用に作り直す一式を作る。
 *
 * Bionic Runner (Android) の簡易端末 (TERM=dumb) 用。標準入力から 1 行ずつ読む対話形式。
 *
 * できること:
 *   - ELF・PE (EXE/DLL) の種類 (CPU・Windows 用か・.NET か・作ったコンパイラなど) を調べる
 *   - 中に埋め込まれたソースコード (clang -gembed-source のデバッグ情報、文字列として入ったスクリプト、
 *     後ろにくっついた zip/7z の中のソースファイルなど) を探して取り出す
 *   - 取り出したソースから、相手の形式でビルドする一式 (ソース・build.sh・GitHub Actions の
 *     .github/workflows/build.yml・説明) を作る。スクリプト (sh・Python・Lua) はそのまま使える形で出す
 *
 * できないこと (正直に): ソースが入っていない普通の実行ファイル (機械語だけのもの) から元のソースを
 * 作ることはできない。そのときは、見つかった手がかり (ソースのファイル名・コンパイラ) だけを表示する。
 * この端末にはコンパイラが無いので、コンパイルは GitHub Actions (または PC) で行う。
 *
 * ビルド (Android NDK・bionic):
 *   $NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang -O2 -o binport binport.c
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <ftw.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define MAX_FILE (512UL * 1024 * 1024)
#define MAX_SRC 64
#define MAX_NAMES 400

/* ------------------------------------------------------------------ 言語 */

enum { L_NONE, L_C, L_CPP, L_GO, L_RUST, L_PY, L_LUA, L_SH, L_CS, L_JAVA, L_COUNT };
static const char *LNAME[L_COUNT] = {"不明", "C", "C++", "Go", "Rust", "Python", "Lua", "シェル", "C#", "Java"};
static const char *LEXT[L_COUNT] = {"txt", "c", "cpp", "go", "rs", "py", "lua", "sh", "cs", "java"};

/* 言語ごとの手がかり (出てきた回数を数える) */
static const char *KW_C[] = {"#include", "int main", "printf(", "return 0;", "void ", "struct ", "malloc(", "char *", "#define ", NULL};
static const char *KW_CPP[] = {"std::", "#include <iostream>", "cout <<", "namespace ", "template<", "template <", "class ", "public:", "nullptr", NULL};
static const char *KW_GO[] = {"package main", "func ", "import (", ":= ", "fmt.", "go func", "err != nil", NULL};
static const char *KW_RUST[] = {"fn main", "let mut ", "println!", "use std::", "impl ", "pub fn ", "-> ", "match ", NULL};
static const char *KW_PY[] = {"def ", "import ", "print(", "if __name__", "self.", "elif ", "    return ", "from ", NULL};
static const char *KW_LUA[] = {"local ", "function ", "end\n", "require(", "then\n", "~=", "ipairs(", "pairs(", NULL};
static const char *KW_SH[] = {"#!/bin/sh", "#!/usr/bin/env bash", "#!/bin/bash", "#!/system/bin/sh", "echo ", "fi\n", "then\n", "done\n", "esac", NULL};
static const char *KW_CS[] = {"using System", "namespace ", "static void Main", "Console.Write", "public class ", "private ", "{ get;", NULL};
static const char *KW_JAVA[] = {"public static void main", "System.out.println", "public class ", "import java.", "private ", "@Override", NULL};
static const char **KW[L_COUNT] = {NULL, KW_C, KW_CPP, KW_GO, KW_RUST, KW_PY, KW_LUA, KW_SH, KW_CS, KW_JAVA};

static int count_sub(const char *t, size_t n, const char *k) {
    int c = 0;
    size_t kl = strlen(k);
    const char *p = t, *end = t + n;
    while (p < end) {
        const char *q = memmem(p, (size_t)(end - p), k, kl);
        if (!q) break;
        c++;
        if (c >= 50) break;
        p = q + kl;
    }
    return c;
}

/* 文章の言語を当てる。点数を *score に入れる */
static int guess_lang(const char *t, size_t n, int *score) {
    int best = L_NONE, bs = 0;
    for (int l = 1; l < L_COUNT; l++) {
        int s = 0, kinds = 0;
        for (int i = 0; KW[l][i]; i++) {
            int c = count_sub(t, n, KW[l][i]);
            if (c) kinds++;
            s += c > 5 ? 5 : c;
        }
        s += kinds * 2; /* いろいろな手がかりが出るほど確か */
        if (l == L_CPP && count_sub(t, n, "std::") == 0 && count_sub(t, n, "class ") == 0) s /= 2;
        if (s > bs) {
            bs = s;
            best = l;
        }
    }
    /* C と C++ の区別: C++ の手がかりがあれば C++ */
    if (best == L_C) {
        if (count_sub(t, n, "std::") || count_sub(t, n, "#include <iostream>") || count_sub(t, n, "cout <<")) best = L_CPP;
    }
    *score = bs;
    return bs >= 8 ? best : L_NONE;
}

static int lang_from_ext(const char *name) {
    const char *d = strrchr(name, '.');
    if (!d) return L_NONE;
    d++;
    if (!strcasecmp(d, "c") || !strcasecmp(d, "h")) return L_C;
    if (!strcasecmp(d, "cpp") || !strcasecmp(d, "cc") || !strcasecmp(d, "cxx") || !strcasecmp(d, "hpp") || !strcasecmp(d, "hh")) return L_CPP;
    if (!strcasecmp(d, "go")) return L_GO;
    if (!strcasecmp(d, "rs")) return L_RUST;
    if (!strcasecmp(d, "py")) return L_PY;
    if (!strcasecmp(d, "lua")) return L_LUA;
    if (!strcasecmp(d, "sh") || !strcasecmp(d, "bash")) return L_SH;
    if (!strcasecmp(d, "cs")) return L_CS;
    if (!strcasecmp(d, "java")) return L_JAVA;
    return L_NONE;
}

static int is_compiled(int l) {
    return l == L_C || l == L_CPP || l == L_GO || l == L_RUST;
}

static int is_script(int l) {
    return l == L_PY || l == L_LUA || l == L_SH;
}

/* ------------------------------------------------------------------ 見つかったもの */

typedef struct {
    char *text;
    size_t len;
    int lang;
    int score;
    int sys;          /* 標準ライブラリの部品 (stdio.h など)。変換には使わない */
    char name[160];   /* 保存するときのファイル名 */
    char origin[200]; /* どこで見つけたか */
} Src;

typedef struct {
    char path[4096];
    unsigned char *data;
    size_t size;
    int fmt; /* 0 不明 1 ELF 2 PE 3 文章 (スクリプトなど) */
    char arch[160];
    int arm64;       /* 64bit ARM 用か */
    int bits;
    char kind[200];  /* 実行の仕組み (静的リンク・bionic・glibc・Windows のコンソールなど) */
    char compiler[300];
    int dotnet, pyinstaller, go, rust, has_debug;
    char pdb[300];
    size_t overlay_off;
    char overlay[120];
    int overlay_archive; /* 1 = 7z で開けそう (zip・7z) */
} Bin;

static Bin B;
static Src S[MAX_SRC];
static int NS;
static char *NAMES[MAX_NAMES]; /* 中に書かれていたソースのファイル名 */
static int NN;
static char OUTDIR[4096];
static char TMP[4096];

/* ------------------------------------------------------------------ 小さな道具 */

static void out(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void out(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    fflush(stdout);
}

/* 1 行読む。入力が終わったら NULL */
static char *ask(const char *prompt) {
    static char line[4096];
    out("%s\n> ", prompt);
    if (!fgets(line, sizeof line, stdin)) return NULL;
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    n = strlen(p);
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) p[--n] = 0;
    /* 前後の引用符を外す (パスを '...' で貼ったとき) */
    if (n >= 2 && ((p[0] == '\'' && p[n - 1] == '\'') || (p[0] == '"' && p[n - 1] == '"'))) {
        p[n - 1] = 0;
        p++;
    }
    return p;
}

/* シェルに渡すため '...' で囲む */
static char *sq(const char *s) {
    size_t n = 2;
    for (const char *p = s; *p; p++) n += *p == '\'' ? 4 : 1;
    char *r = malloc(n + 1), *w = r;
    if (!r) exit(1);
    *w++ = '\'';
    for (const char *p = s; *p; p++) {
        if (*p == '\'') {
            memcpy(w, "'\\''", 4);
            w += 4;
        } else {
            *w++ = *p;
        }
    }
    *w++ = '\'';
    *w = 0;
    return r;
}

static int mkdirs(const char *path) {
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(buf, 0755) && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(buf, 0755) && errno != EEXIST) return -1;
    return 0;
}

static int write_file(const char *path, const char *data, size_t len, int exec) {
    char dir[4096];
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl && sl != dir) {
        *sl = 0;
        mkdirs(dir);
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        out("  書けませんでした: %s (%s)\n", path, strerror(errno));
        return -1;
    }
    fwrite(data, 1, len, f);
    fclose(f);
    chmod(path, exec ? 0755 : 0644);
    return 0;
}

static int write_str(const char *path, const char *s, int exec) {
    return write_file(path, s, strlen(s), exec);
}

/* ファイル名に使える文字だけにする */
static void safe_name(char *dst, size_t cap, const char *src) {
    size_t w = 0;
    for (const char *p = src; *p && w + 1 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        dst[w++] = (isalnum(c) || c == '.' || c == '_' || c == '-') ? (char)c : '_';
    }
    dst[w] = 0;
    if (!w) snprintf(dst, cap, "app");
}

static const char *base_name(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* 拡張子を除いた名前 (コマンド名にもなる) */
static void prog_name(char *dst, size_t cap) {
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s", base_name(B.path));
    char *d = strrchr(tmp, '.');
    if (d && d != tmp) *d = 0;
    safe_name(dst, cap, tmp);
}

static uint16_t rd16(size_t o) {
    return o + 2 <= B.size ? (uint16_t)(B.data[o] | B.data[o + 1] << 8) : 0;
}
static uint32_t rd32(size_t o) {
    return o + 4 <= B.size ? (uint32_t)B.data[o] | (uint32_t)B.data[o + 1] << 8 | (uint32_t)B.data[o + 2] << 16 | (uint32_t)B.data[o + 3] << 24 : 0;
}
static uint64_t rd64(size_t o) {
    return (uint64_t)rd32(o) | (uint64_t)rd32(o + 4) << 32;
}

static int has(const char *k) {
    return memmem(B.data, B.size, k, strlen(k)) != NULL;
}

/* k のあとの印字できる文字 (最大 n 文字) を dst に */
static int grab_after(const char *k, char *dst, size_t cap) {
    unsigned char *p = memmem(B.data, B.size, k, strlen(k));
    if (!p) return 0;
    size_t w = 0;
    for (unsigned char *q = p; q < B.data + B.size && w + 1 < cap && *q >= 0x20 && *q < 0x7f; q++) dst[w++] = (char)*q;
    dst[w] = 0;
    return 1;
}

static void add_compiler(const char *s) {
    size_t l = strlen(B.compiler);
    if (strstr(B.compiler, s)) return;
    snprintf(B.compiler + l, sizeof B.compiler - l, "%s%s", l ? " / " : "", s);
}

/* ------------------------------------------------------------------ 後片付け */

static int rm_one(const char *p, const struct stat *st, int flag, struct FTW *f) {
    (void)st;
    (void)flag;
    (void)f;
    return remove(p);
}

static void rm_tree(const char *p) {
    nftw(p, rm_one, 16, FTW_DEPTH | FTW_PHYS);
}

static void clear_all(void) {
    for (int i = 0; i < NS; i++) free(S[i].text);
    NS = 0;
    for (int i = 0; i < NN; i++) free(NAMES[i]);
    NN = 0;
    free(B.data);
    memset(&B, 0, sizeof B);
}

/* ------------------------------------------------------------------ 読み込み */

static int load(const char *path) {
    clear_all();
    snprintf(B.path, sizeof B.path, "%s", path);
    FILE *f = fopen(path, "rb");
    if (!f) {
        out("開けません: %s (%s)\n", path, strerror(errno));
        return -1;
    }
    struct stat st;
    if (fstat(fileno(f), &st) || !S_ISREG(st.st_mode)) {
        out("普通のファイルではありません: %s\n", path);
        fclose(f);
        return -1;
    }
    if ((unsigned long)st.st_size > MAX_FILE) {
        out("大きすぎます (512MB まで): %s\n", path);
        fclose(f);
        return -1;
    }
    B.size = (size_t)st.st_size;
    B.data = malloc(B.size + 1);
    if (!B.data) {
        out("メモリが足りません\n");
        fclose(f);
        return -1;
    }
    if (fread(B.data, 1, B.size, f) != B.size) {
        out("読み込めませんでした: %s\n", path);
        fclose(f);
        return -1;
    }
    B.data[B.size] = 0;
    fclose(f);
    return 0;
}

/* ------------------------------------------------------------------ ELF */

static const char *elf_machine(int m) {
    switch (m) {
    case 183: return "64bit の ARM (aarch64 / arm64)";
    case 62: return "PC 用の 64bit (x86_64 / amd64)";
    case 40: return "32bit の ARM";
    case 3: return "PC 用の 32bit (x86)";
    case 243: return "RISC-V";
    case 8: return "MIPS";
    case 21: return "PowerPC64";
    default: return "その他";
    }
}

static void parse_elf(void) {
    B.fmt = 1;
    int is64 = B.data[4] == 2;
    B.bits = is64 ? 64 : 32;
    if (B.data[5] != 1) {
        snprintf(B.arch, sizeof B.arch, "ビッグエンディアンの CPU (詳しくは調べません)");
        return;
    }
    int machine = rd16(18);
    snprintf(B.arch, sizeof B.arch, "%s", elf_machine(machine));
    B.arm64 = machine == 183;
    uint64_t phoff = is64 ? rd64(32) : rd32(28);
    uint64_t shoff = is64 ? rd64(40) : rd32(32);
    int phentsize = rd16(is64 ? 54 : 42), phnum = rd16(is64 ? 56 : 44);
    int shentsize = rd16(is64 ? 58 : 46), shnum = rd16(is64 ? 60 : 48), shstrndx = rd16(is64 ? 62 : 50);
    uint64_t end = phoff + (uint64_t)phentsize * phnum;
    char interp[256] = "";
    int dynamic = 0;
    for (int i = 0; i < phnum && phentsize; i++) {
        size_t o = (size_t)(phoff + (uint64_t)i * phentsize);
        if (o + (is64 ? 56 : 32) > B.size) break;
        uint32_t type = rd32(o);
        uint64_t off = is64 ? rd64(o + 8) : rd32(o + 4);
        uint64_t fsz = is64 ? rd64(o + 32) : rd32(o + 16);
        if (off + fsz > end) end = off + fsz;
        if (type == 2) dynamic = 1;
        if (type == 3 && off < B.size) {
            size_t w = 0;
            for (size_t k = (size_t)off; k < B.size && B.data[k] && w + 1 < sizeof interp; k++) interp[w++] = (char)B.data[k];
            interp[w] = 0;
        }
    }
    if (interp[0]) {
        if (strstr(interp, "/system/bin/linker")) snprintf(B.kind, sizeof B.kind, "Android 用 (bionic を動的リンク・%s)", interp);
        else if (strstr(interp, "ld-musl")) snprintf(B.kind, sizeof B.kind, "musl を動的リンク (%s)", interp);
        else if (strstr(interp, "ld-linux")) snprintf(B.kind, sizeof B.kind, "glibc を動的リンク (%s)", interp);
        else snprintf(B.kind, sizeof B.kind, "動的リンク (%s)", interp);
    } else {
        snprintf(B.kind, sizeof B.kind, dynamic ? "静的リンク (PIE)" : "静的リンク");
    }
    /* 節 (section) */
    if (shoff + (uint64_t)shentsize * shnum > end) end = shoff + (uint64_t)shentsize * shnum;
    size_t stro = 0, strsz = 0;
    if (shstrndx < shnum && shentsize) {
        size_t o = (size_t)(shoff + (uint64_t)shstrndx * shentsize);
        stro = (size_t)(is64 ? rd64(o + 24) : rd32(o + 16));
        strsz = (size_t)(is64 ? rd64(o + 32) : rd32(o + 20));
        if (stro > B.size || strsz > B.size - stro) stro = strsz = 0;
    }
    for (int i = 0; i < shnum && shentsize; i++) {
        size_t o = (size_t)(shoff + (uint64_t)i * shentsize);
        if (o + (is64 ? 64 : 40) > B.size) break;
        uint32_t name = rd32(o), type = rd32(o + 4);
        uint64_t off = is64 ? rd64(o + 24) : rd32(o + 16);
        uint64_t sz = is64 ? rd64(o + 32) : rd32(o + 20);
        if (type != 8 && off + sz > end) end = off + sz;
        if (strsz && name < strsz) {
            const char *n = (const char *)B.data + stro + name;
            if (!strncmp(n, ".debug_info", 11) || !strncmp(n, ".debug_line", 11)) B.has_debug = 1;
            if (!strcmp(n, ".go.buildinfo")) B.go = 1;
            if (!strcmp(n, ".rustc")) B.rust = 1;
        }
    }
    if (end < B.size && B.size - end > 64) B.overlay_off = (size_t)end;
}

/* ------------------------------------------------------------------ PE (Windows の EXE / DLL) */

static void parse_pe(void) {
    B.fmt = 2;
    size_t pe = rd32(0x3c);
    if (pe + 24 > B.size || memcmp(B.data + pe, "PE\0\0", 4)) {
        B.fmt = 0;
        return;
    }
    int machine = rd16(pe + 4), nsec = rd16(pe + 6), optsz = rd16(pe + 20), ch = rd16(pe + 22);
    switch (machine) {
    case 0x8664: snprintf(B.arch, sizeof B.arch, "PC 用の 64bit (x64 / amd64)"); break;
    case 0x14c: snprintf(B.arch, sizeof B.arch, "PC 用の 32bit (x86)"); break;
    case 0xaa64: snprintf(B.arch, sizeof B.arch, "64bit の ARM (ARM64)"); B.arm64 = 1; break;
    case 0x1c4: snprintf(B.arch, sizeof B.arch, "32bit の ARM"); break;
    default: snprintf(B.arch, sizeof B.arch, "その他 (0x%x)", machine);
    }
    size_t opt = pe + 24;
    int magic = rd16(opt);
    B.bits = magic == 0x20b ? 64 : 32;
    int sub = rd16(opt + 68);
    const char *subs = sub == 2 ? "Windows の画面のあるプログラム (GUI)" : sub == 3 ? "Windows のコンソールのプログラム" : "Windows 用";
    snprintf(B.kind, sizeof B.kind, "%s%s", subs, (ch & 0x2000) ? " (DLL)" : "");
    size_t dd = opt + (magic == 0x20b ? 112 : 96);
    uint32_t ndd = rd32(opt + (magic == 0x20b ? 108 : 92));
    if (ndd > 14 && rd32(dd + 14 * 8) && rd32(dd + 14 * 8 + 4)) B.dotnet = 1;
    uint32_t cert_off = ndd > 4 ? rd32(dd + 4 * 8) : 0, cert_sz = ndd > 4 ? rd32(dd + 4 * 8 + 4) : 0;
    size_t sec = opt + optsz, end = sec + (size_t)nsec * 40;
    for (int i = 0; i < nsec; i++) {
        size_t o = sec + (size_t)i * 40;
        if (o + 40 > B.size) break;
        uint32_t rawsz = rd32(o + 16), rawptr = rd32(o + 20);
        if ((size_t)rawptr + rawsz > end) end = (size_t)rawptr + rawsz;
    }
    if (cert_off && cert_off == end) end = (size_t)cert_off + cert_sz; /* 署名は数えない */
    if (end < B.size && B.size - end > 64) B.overlay_off = end;
    /* PDB (デバッグ情報) の場所 */
    unsigned char *r = memmem(B.data, B.size, "RSDS", 4);
    if (r && (size_t)(r - B.data) + 24 < B.size) {
        size_t w = 0;
        for (unsigned char *q = r + 24; q < B.data + B.size && *q >= 0x20 && w + 1 < sizeof B.pdb; q++) B.pdb[w++] = (char)*q;
        B.pdb[w] = 0;
        if (w < 5 || !strstr(B.pdb, ".pdb")) B.pdb[0] = 0;
    }
}

/* ------------------------------------------------------------------ 手がかり */

static void find_hints(void) {
    char buf[200];
    if (grab_after("GCC: (", buf, sizeof buf)) add_compiler(buf);
    if (grab_after("Android (", buf, sizeof buf)) add_compiler(buf);
    else if (grab_after("clang version", buf, sizeof buf)) add_compiler(buf);
    if (has("Go build ID") || has("runtime.goexit")) B.go = 1;
    if (B.go) add_compiler("Go");
    if (has("/rustc/") || has("rust_panic")) B.rust = 1;
    if (B.rust) add_compiler("Rust");
    if (has("Mingw-w64 runtime") || has("mingw_")) add_compiler("MinGW (GCC の Windows 版)");
    if (B.dotnet) add_compiler(".NET (C# など)");
    if (has("MEI\014\013\012\013\016") || has("pyi-runtime-tmpdir") || has("_MEIPASS")) B.pyinstaller = 1;
    if (B.pyinstaller) add_compiler("PyInstaller (Python)");
    if (has("Nullsoft") && has("NSIS")) add_compiler("NSIS のインストーラー");
    if (has("Inno Setup")) add_compiler("Inno Setup のインストーラー");
}

static void find_overlay(void) {
    if (!B.overlay_off) return;
    size_t n = B.size - B.overlay_off;
    size_t look = n < (4u << 20) ? n : (4u << 20);
    unsigned char *base = B.data + B.overlay_off;
    unsigned char *zip = memmem(base, look, "PK\003\004", 4);
    unsigned char *sz = memmem(base, look, "7z\xbc\xaf\x27\x1c", 6);
    if (zip) {
        snprintf(B.overlay, sizeof B.overlay, "zip (%zu バイト)", n);
        B.overlay_archive = 1;
    } else if (sz) {
        snprintf(B.overlay, sizeof B.overlay, "7z (%zu バイト)", n);
        B.overlay_archive = 1;
    } else {
        snprintf(B.overlay, sizeof B.overlay, "不明なデータ (%zu バイト)", n);
    }
}

/* 中に書かれているソースのファイル名 (デバッグ情報や、エラーの表示用に残っているもの) */
static void find_names(void) {
    size_t i = 0;
    while (i < B.size && NN < MAX_NAMES) {
        size_t st = i;
        while (i < B.size && B.data[i] >= 0x21 && B.data[i] < 0x7f) i++;
        size_t len = i - st;
        i++;
        if (len < 3 || len > 200) continue;
        char s[256];
        memcpy(s, B.data + st, len);
        s[len] = 0;
        int l = lang_from_ext(s);
        if (l == L_NONE || l == L_SH) continue;
        const char *d = strrchr(s, '.');
        if (!d || d == s || strchr(d, '/')) continue;
        /* 偶然の並び (W.H など) を除く: 名前は 2 文字以上、拡張子は小文字 */
        const char *b = strrchr(s, '/');
        b = b ? b + 1 : s;
        if (d - b < 2) continue;
        int upper = 0;
        for (const char *q = d + 1; *q; q++) upper |= isupper((unsigned char)*q);
        if (upper) continue;
        /* 標準ライブラリの物は数えない */
        if (strstr(s, "/go/src/") || strstr(s, "/rustc/") || strstr(s, "/.cargo/") || strstr(s, "/usr/include")
            || strstr(s, "/usr/lib") || strstr(s, "/toolchains/") || strstr(s, "/sysroot/") || strstr(s, "crt") == s
            || strstr(s, "/mingw") || strstr(s, "/build/glibc") || strstr(s, "bionic/") || strstr(s, "runtime/") == s)
            continue;
        int dup = 0;
        for (int k = 0; k < NN; k++) {
            if (!strcmp(NAMES[k], s)) {
                dup = 1;
                break;
            }
        }
        if (!dup) NAMES[NN++] = strdup(s);
    }
}

/* ------------------------------------------------------------------ ソースを探す */

/* 標準ライブラリやコンパイラ付属の部品か (デバッグ情報にソースを埋め込むと、これらも入る) */
static int is_system_part(const char *t, size_t n) {
    static const char *marks[] = {"This file is part of the GNU C Library", "__BEGIN_DECLS", "_LIBCPP_", "__GLIBC_",
                                  "#pragma GCC system_header", "#pragma clang system_header", "__BIONIC_", "_SYS_CDEFS_H",
                                  "LLVM Exceptions", "Free Software Foundation", "__MINGW", "_GLIBCXX_", NULL};
    for (int i = 0; marks[i]; i++) {
        if (memmem(t, n, marks[i], strlen(marks[i]))) return 1;
    }
    return 0;
}

static int add_src(const char *text, size_t len, int lang, int score, const char *name, const char *origin) {
    if (NS >= MAX_SRC) return -1;
    for (int k = 0; k < NS; k++) {
        if (S[k].len == len && !memcmp(S[k].text, text, len)) return -1; /* 同じもの */
    }
    Src *s = &S[NS];
    s->text = malloc(len + 1);
    if (!s->text) return -1;
    memcpy(s->text, text, len);
    s->text[len] = 0;
    s->len = len;
    s->lang = lang;
    s->score = score;
    s->sys = is_system_part(text, len);
    snprintf(s->origin, sizeof s->origin, "%s", origin);
    if (name && *name) {
        snprintf(s->name, sizeof s->name, "%s", name);
    } else {
        /* 中に書かれていたファイル名のうち、同じ言語でまだ使っていないもの */
        s->name[0] = 0;
        for (int k = 0; k < NN && !s->name[0]; k++) {
            if (lang_from_ext(NAMES[k]) != lang) continue;
            char sn[160];
            safe_name(sn, sizeof sn, base_name(NAMES[k]));
            int used = 0;
            for (int j = 0; j < NS; j++) used |= !strcmp(S[j].name, sn);
            if (!used) snprintf(s->name, sizeof s->name, "%s", sn);
        }
        if (!s->name[0]) {
            if (lang == L_GO) snprintf(s->name, sizeof s->name, NS ? "main%d.go" : "main.go", NS + 1);
            else if (lang == L_RUST) snprintf(s->name, sizeof s->name, NS ? "part%d.rs" : "main.rs", NS + 1);
            else snprintf(s->name, sizeof s->name, "source%d.%s", NS + 1, LEXT[lang]);
        }
    }
    NS++;
    return 0;
}

static int text_byte(unsigned char c) {
    return c == '\t' || c == '\n' || c == '\r' || (c >= 0x20 && c < 0x7f) || c >= 0x80;
}

/* UTF-8 として正しくない並びの数 */
static size_t bad_utf8(const unsigned char *p, size_t n) {
    size_t bad = 0;
    for (size_t i = 0; i < n;) {
        unsigned char c = p[i];
        int need = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : -1;
        if (need < 0) {
            bad++;
            i++;
            continue;
        }
        int ok = 1;
        for (int k = 1; k <= need; k++) ok &= i + k < n && (p[i + k] & 0xc0) == 0x80;
        if (!ok) bad++;
        i += ok ? (size_t)need + 1 : 1;
    }
    return bad;
}

static void scan_text_blocks(void) {
    size_t i = 0;
    while (i < B.size) {
        size_t st = i, nl = 0;
        while (i < B.size && text_byte(B.data[i])) {
            if (B.data[i] == '\n') nl++;
            i++;
        }
        size_t len = i - st;
        i++;
        if (len < 120 || nl < 4) continue;
        const unsigned char *p = B.data + st;
        if (bad_utf8(p, len) > len / 50) continue;
        size_t hi = 0;
        for (size_t k = 0; k < len; k++) hi += p[k] >= 0x80;
        if (hi > len / 3) continue;
        int score;
        int lang = guess_lang((const char *)p, len, &score);
        if (lang == L_NONE) continue;
        char origin[200];
        snprintf(origin, sizeof origin, "ファイルの %zu バイト目から (%zu 行)", st, nl + 1);
        add_src((const char *)p, len, lang, score, NULL, origin);
    }
}

/* 後ろにくっついた zip / 7z を 7z で取り出し、ソースのファイルを拾う */
static char WALK_ROOT[4400];
static int PYC;

static int walk_one(const char *p, const struct stat *st, int flag, struct FTW *f) {
    (void)f;
    if (flag != FTW_F || !S_ISREG(st->st_mode)) return 0;
    const char *d = strrchr(p, '.');
    if (d && !strcasecmp(d, ".pyc")) PYC++;
    int l = lang_from_ext(p);
    if (l == L_NONE || st->st_size <= 0 || st->st_size > (4 << 20)) return 0;
    FILE *fp = fopen(p, "rb");
    if (!fp) return 0;
    char *buf = malloc((size_t)st->st_size + 1);
    if (buf && fread(buf, 1, (size_t)st->st_size, fp) == (size_t)st->st_size) {
        const char *rel = p + strlen(WALK_ROOT);
        while (*rel == '/') rel++;
        char name[160], origin[200];
        safe_name(name, sizeof name, base_name(p));
        snprintf(origin, sizeof origin, "くっついていた圧縮ファイルの中: %s", rel);
        int score;
        guess_lang(buf, (size_t)st->st_size, &score);
        add_src(buf, (size_t)st->st_size, l, score, name, origin);
    }
    free(buf);
    fclose(fp);
    return NS >= MAX_SRC;
}

static void scan_overlay_archive(void) {
    if (!B.overlay_archive) return;
    char dir[4200];
    snprintf(dir, sizeof dir, "%s/binport-%d", TMP, (int)getpid());
    rm_tree(dir);
    mkdirs(dir);
    char *qd = sq(dir), *qf = sq(B.path);
    char cmd[9000];
    snprintf(cmd, sizeof cmd, "7z x -y -bd -o%s -- %s >/dev/null 2>&1", qd, qf);
    out("  くっついている圧縮ファイルを 7z で開いています…\n");
    int rc = system(cmd);
    free(qd);
    free(qf);
    PYC = 0;
    snprintf(WALK_ROOT, sizeof WALK_ROOT, "%s", dir);
    nftw(dir, walk_one, 16, FTW_PHYS);
    if (rc != 0 && NS == 0) out("  (7z では開けませんでした)\n");
    if (PYC) out("  コンパイル済みの Python (.pyc) が %d 個ありました。.pyc はソースではないので、ここでは戻せません\n", PYC);
    rm_tree(dir);
}

/* ------------------------------------------------------------------ 調べる */

static void analyze(void) {
    out("\n調べています: %s (%zu バイト)\n", B.path, B.size);
    if (B.size >= 4 && !memcmp(B.data, "\177ELF", 4)) parse_elf();
    else if (B.size >= 64 && B.data[0] == 'M' && B.data[1] == 'Z') parse_pe();
    if (B.fmt == 0) {
        /* 文章のファイル (スクリプトやソースそのもの) か */
        size_t bad = 0;
        for (size_t i = 0; i < B.size; i++) bad += !text_byte(B.data[i]);
        if (B.size && bad == 0) B.fmt = 3;
    }
    find_hints();
    find_overlay();
    find_names();
    if (B.fmt == 3) {
        int score, l = lang_from_ext(B.path);
        int g = guess_lang((const char *)B.data, B.size, &score);
        if (l == L_NONE) l = g;
        if (l == L_NONE && B.size > 2 && B.data[0] == '#' && B.data[1] == '!') l = L_SH;
        if (l != L_NONE) {
            char name[160];
            safe_name(name, sizeof name, base_name(B.path));
            if (!strchr(name, '.')) {
                size_t n = strlen(name);
                snprintf(name + n, sizeof name - n, ".%s", LEXT[l]);
            }
            add_src((const char *)B.data, B.size, l, score, name, "ファイルそのもの");
        }
    } else {
        scan_text_blocks();
        scan_overlay_archive();
    }

    out("\n===== 結果 =====\n");
    const char *fmt = B.fmt == 1 ? "ELF (Linux・Android の実行ファイル)" : B.fmt == 2 ? "PE (Windows の EXE / DLL)"
                    : B.fmt == 3 ? "文章のファイル (スクリプトやソース)" : "不明 (実行ファイルではなさそうです)";
    out("形式     : %s\n", fmt);
    if (B.arch[0]) out("CPU      : %s (%dbit)\n", B.arch, B.bits);
    if (B.kind[0]) out("種類     : %s\n", B.kind);
    if (B.compiler[0]) out("作った物 : %s\n", B.compiler);
    if (B.fmt == 1) out("デバッグ情報: %s\n", B.has_debug ? "あり" : "なし");
    if (B.pdb[0]) out("PDB      : %s (デバッグ情報は別のファイル。exe の中には入っていません)\n", B.pdb);
    if (B.overlay[0]) out("後ろに付いたデータ: %s\n", B.overlay);
    if (NN) {
        out("中に書かれていたソースのファイル名 (%d 個%s):\n", NN, NN > 15 ? "。初めの 15 個" : "");
        for (int i = 0; i < NN && i < 15; i++) out("  - %s\n", NAMES[i]);
    }
    if (B.fmt == 1 && B.arm64 && !strstr(B.kind, "musl")) {
        out("\n※ この ELF は 64bit の ARM 用なので、変換しなくても Bionic Runner でそのまま動くはずです\n");
    }
    if (B.dotnet) {
        out("\n※ .NET の EXE です。C# のソースに近い形は、Bionic Runner の「ソースコードの復元」(ILSpy) で作れます\n");
    }
    out("\n見つかったソース: %d 個\n", NS);
    for (int i = 0; i < NS; i++) {
        out("  [%d] %-22s %-6s %zu バイト  (%s)%s\n", i + 1, S[i].name, LNAME[S[i].lang], S[i].len, S[i].origin,
            S[i].sys ? " [標準ライブラリの部品]" : "");
    }
    if (!NS) {
        out("\nソースコードは入っていませんでした。\n"
            "普通の実行ファイルには機械語だけが入っていて、元のソースは入っていません。\n"
            "そのため、このファイルを別の形式用に作り直すことはできません。\n");
        if (NN) out("(上のファイル名が手がかりです。元のソースが手に入れば、それを binport に渡すと変換の一式を作れます)\n");
    }
}

/* ------------------------------------------------------------------ 表示・保存 */

static void show_src(void) {
    if (!NS) {
        out("見つかったソースはありません\n");
        return;
    }
    char *a = ask("表示する番号を入力してください (例: 1)");
    if (!a) return;
    int n = atoi(a);
    if (n < 1 || n > NS) {
        out("番号が違います\n");
        return;
    }
    Src *s = &S[n - 1];
    out("----- [%d] %s (%s) -----\n", n, s->name, LNAME[s->lang]);
    int lines = 0;
    for (size_t i = 0; i < s->len; i++) {
        putchar(s->text[i]);
        if (s->text[i] == '\n' && ++lines >= 200) {
            out("\n… (200 行より先は省きました。全部は「保存」で見てください)\n");
            break;
        }
    }
    out("\n----- ここまで -----\n");
}

static int ask_outdir(void) {
    char prompt[4300];
    snprintf(prompt, sizeof prompt, "保存先のフォルダ (Enter で %s)", OUTDIR);
    char *a = ask(prompt);
    if (!a) return -1;
    if (*a) snprintf(OUTDIR, sizeof OUTDIR, "%s", a);
    if (mkdirs(OUTDIR)) {
        out("フォルダを作れません: %s (%s)\n", OUTDIR, strerror(errno));
        return -1;
    }
    return 0;
}

static void save_all(void) {
    if (!NS) {
        out("見つかったソースはありません\n");
        return;
    }
    if (ask_outdir()) return;
    char name[256], dir[4500];
    prog_name(name, sizeof name);
    snprintf(dir, sizeof dir, "%s/%s_source", OUTDIR, name);
    mkdirs(dir);
    for (int i = 0; i < NS; i++) {
        char p[4800];
        snprintf(p, sizeof p, "%s/%s", dir, S[i].name);
        if (!write_file(p, S[i].text, S[i].len, S[i].lang == L_SH)) out("  保存しました: %s\n", p);
    }
}

/* ------------------------------------------------------------------ 変換の一式 */

static const char *YML_HEAD =
    "name: build\n"
    "on:\n"
    "  push:\n"
    "  workflow_dispatch:\n"
    "jobs:\n"
    "  build:\n";

/* 相手の形式でビルドする GitHub Actions と build.sh を作る */
static void make_build_files(const char *dir, const char *name, int lang, int to_exe, int win_arm) {
    char yml[8192], sh[4096], path[4800];
    const char *wt = win_arm ? "aarch64-windows-gnu" : "x86_64-windows-gnu";
    const char *goarch = win_arm ? "arm64" : "amd64";
    const char *rt = win_arm ? "aarch64-pc-windows-msvc" : "x86_64-pc-windows-gnu";
    const char *out_file = to_exe ? "%s.exe" : "%s";
    char bin[300];
    snprintf(bin, sizeof bin, out_file, name);
    const char *cc = lang == L_CPP ? "c++" : "cc";
    const char *glob = lang == L_CPP ? "src/*.cpp src/*.cc src/*.cxx" : "src/*.c";

    if ((lang == L_C || lang == L_CPP) && to_exe) {
        snprintf(yml, sizeof yml,
                 "%s"
                 "    runs-on: ubuntu-latest\n"
                 "    steps:\n"
                 "      - uses: actions/checkout@v4\n"
                 "      - uses: mlugg/setup-zig@v2\n"
                 "        with:\n"
                 "          version: 0.14.1\n"
                 "      - name: build\n"
                 "        run: |\n"
                 "          shopt -s nullglob\n"
                 "          zig %s -target %s -O2 -o %s %s%s\n"
                 "      - uses: actions/upload-artifact@v4\n"
                 "        with:\n"
                 "          name: %s\n"
                 "          path: %s\n",
                 YML_HEAD, cc, wt, bin, glob, lang == L_C ? " -lm" : "", bin, bin);
        snprintf(sh, sizeof sh,
                 "#!/usr/bin/env bash\n# PC (zig が入っているもの) で Windows 用の exe を作る\nset -e\nshopt -s nullglob\n"
                 "zig %s -target %s -O2 -o %s %s%s\necho \"できました: %s\"\n",
                 cc, wt, bin, glob, lang == L_C ? " -lm" : "", bin);
    } else if (lang == L_C || lang == L_CPP) {
        const char *clang = lang == L_CPP ? "aarch64-linux-android24-clang++" : "aarch64-linux-android24-clang";
        snprintf(yml, sizeof yml,
                 "%s"
                 "    runs-on: ubuntu-latest\n"
                 "    steps:\n"
                 "      - uses: actions/checkout@v4\n"
                 "      - name: build (Android NDK・bionic)\n"
                 "        run: |\n"
                 "          shopt -s nullglob\n"
                 "          NDK=\"${ANDROID_NDK_LATEST_HOME:-$ANDROID_NDK_HOME}\"\n"
                 "          \"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/%s\" -O2 %s-o %s %s%s\n"
                 "      - uses: actions/upload-artifact@v4\n"
                 "        with:\n"
                 "          name: %s\n"
                 "          path: %s\n",
                 YML_HEAD, clang, lang == L_CPP ? "-static-libstdc++ " : "", bin, glob, lang == L_C ? " -lm" : "", bin, bin);
        snprintf(sh, sizeof sh,
                 "#!/usr/bin/env bash\n# PC で Android (bionic・arm64) 用の ELF を作る。NDK の場所を NDK に入れて実行\nset -e\nshopt -s nullglob\n"
                 ": \"${NDK:?NDK に Android NDK の場所を入れてください}\"\n"
                 "\"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/%s\" -O2 %s-o %s %s%s\necho \"できました: %s\"\n",
                 clang, lang == L_CPP ? "-static-libstdc++ " : "", bin, glob, lang == L_C ? " -lm" : "", bin);
    } else if (lang == L_GO) {
        snprintf(yml, sizeof yml,
                 "%s"
                 "    runs-on: ubuntu-latest\n"
                 "    steps:\n"
                 "      - uses: actions/checkout@v4\n"
                 "      - uses: actions/setup-go@v5\n"
                 "        with:\n"
                 "          go-version: stable\n"
                 "      - name: build\n"
                 "        working-directory: src\n"
                 "        run: |\n"
                 "          [ -f go.mod ] || go mod init %s\n"
                 "          go mod tidy\n"
                 "          CGO_ENABLED=0 GOOS=%s GOARCH=%s go build -o ../%s .\n"
                 "      - uses: actions/upload-artifact@v4\n"
                 "        with:\n"
                 "          name: %s\n"
                 "          path: %s\n",
                 YML_HEAD, name, to_exe ? "windows" : "linux", to_exe ? goarch : "arm64", bin, bin, bin);
        snprintf(sh, sizeof sh,
                 "#!/usr/bin/env bash\n# PC (Go が入っているもの) でビルドする\nset -e\ncd src\n[ -f go.mod ] || go mod init %s\ngo mod tidy\n"
                 "CGO_ENABLED=0 GOOS=%s GOARCH=%s go build -o ../%s .\necho \"できました: %s\"\n",
                 name, to_exe ? "windows" : "linux", to_exe ? goarch : "arm64", bin, bin);
    } else { /* Rust */
        const char *runner = to_exe ? (win_arm ? "windows-latest" : "ubuntu-latest") : "ubuntu-24.04-arm";
        const char *target = to_exe ? rt : "aarch64-unknown-linux-musl";
        const char *extra = (to_exe && !win_arm) ? "      - run: sudo apt-get update && sudo apt-get install -y gcc-mingw-w64-x86-64\n" : "";
        snprintf(yml, sizeof yml,
                 "%s"
                 "    runs-on: %s\n"
                 "    defaults:\n"
                 "      run:\n"
                 "        shell: bash\n"
                 "    steps:\n"
                 "      - uses: actions/checkout@v4\n"
                 "      - uses: dtolnay/rust-toolchain@stable\n"
                 "        with:\n"
                 "          targets: %s\n"
                 "%s"
                 "      - name: build\n"
                 "        run: |\n"
                 "          cargo new --bin --vcs none app_build\n"
                 "          cp src/*.rs app_build/src/\n"
                 "          cd app_build\n"
                 "          cargo build --release --target %s\n"
                 "          cp target/%s/release/app_build%s ../%s\n"
                 "      - uses: actions/upload-artifact@v4\n"
                 "        with:\n"
                 "          name: %s\n"
                 "          path: %s\n",
                 YML_HEAD, runner, target, extra, target, target, to_exe ? ".exe" : "", bin, bin, bin);
        snprintf(sh, sizeof sh,
                 "#!/usr/bin/env bash\n# PC (Rust が入っているもの) でビルドする\nset -e\nrustup target add %s\n"
                 "rm -rf app_build\ncargo new --bin --vcs none app_build\ncp src/*.rs app_build/src/\n"
                 "(cd app_build && cargo build --release --target %s)\ncp app_build/target/%s/release/app_build%s %s\necho \"できました: %s\"\n",
                 target, target, target, to_exe ? ".exe" : "", bin, bin);
    }
    snprintf(path, sizeof path, "%s/.github/workflows/build.yml", dir);
    write_str(path, yml, 0);
    snprintf(path, sizeof path, "%s/build.sh", dir);
    write_str(path, sh, 1);
}

/* 相手の OS では使えないものが入っていないか */
static void portability_warn(int lang, int to_exe, const int *use, int nuse) {
    static const char *posix[] = {"<unistd.h>", "<sys/socket.h>", "<sys/mman.h>", "<termios.h>", "<sys/ioctl.h>", "fork(", "<dlfcn.h>", "<android/", "syscall.Fork", "\"syscall\"", "std::os::unix", NULL};
    static const char *win[] = {"<windows.h>", "<conio.h>", "<winsock2.h>", "_getch(", "MessageBox", "<direct.h>", "golang.org/x/sys/windows", "std::os::windows", "winapi::", NULL};
    const char **list = to_exe ? posix : win;
    int shown = 0;
    for (int i = 0; i < nuse; i++) {
        Src *s = &S[use[i]];
        for (int k = 0; list[k]; k++) {
            if (memmem(s->text, s->len, list[k], strlen(list[k]))) {
                if (!shown++) out("\n⚠ %s 用の機能が使われています。ビルドで失敗したら、その部分を書き直す必要があります:\n", to_exe ? "Linux / Android" : "Windows");
                out("  - %s の中: %s\n", s->name, list[k]);
            }
        }
    }
    (void)lang;
}

static void make_kit(void) {
    if (!NS) {
        out("ソースが見つかっていないので、変換の一式は作れません\n");
        return;
    }
    /* 向き */
    int to_exe;
    if (B.fmt == 1) to_exe = 1;
    else if (B.fmt == 2) to_exe = 0;
    else {
        char *a = ask("どちら用に作りますか?\n 1) Windows の EXE\n 2) Android (Bionic Runner) の ELF");
        if (!a) return;
        to_exe = atoi(a) == 1;
    }
    /* 言語: 点数の合計がいちばん多いもの。複数あれば選んでもらう */
    int total[L_COUNT] = {0}, kinds = 0, lang = L_NONE;
    for (int i = 0; i < NS; i++) if (!S[i].sys) total[S[i].lang] += S[i].score + 1;
    if (lang == L_NONE) {
        int any = 0;
        for (int i = 0; i < NS; i++) any |= !S[i].sys;
        if (!any) {
            out("見つかったのは標準ライブラリの部品 (stdio.h など) だけでした。プログラム自身のソースが無いので、変換の一式は作れません\n");
            return;
        }
    }
    for (int l = 1; l < L_COUNT; l++) {
        if (!total[l]) continue;
        kinds++;
        if (lang == L_NONE || total[l] > total[lang]) lang = l;
    }
    if (kinds > 1) {
        out("いくつかの言語のソースがあります:\n");
        for (int l = 1; l < L_COUNT; l++) if (total[l]) out("  %d) %s\n", l, LNAME[l]);
        char prompt[200];
        snprintf(prompt, sizeof prompt, "使う言語の番号 (Enter で %s)", LNAME[lang]);
        char *a = ask(prompt);
        if (!a) return;
        if (*a) {
            int l = atoi(a);
            if (l > 0 && l < L_COUNT && total[l]) lang = l;
        }
    }
    int use[MAX_SRC], nuse = 0;
    for (int i = 0; i < NS; i++) if (S[i].lang == lang && !S[i].sys) use[nuse++] = i;
    if (nuse > 1) {
        out("%s のソースが %d 個あります:\n", LNAME[lang], nuse);
        for (int i = 0; i < nuse; i++) out("  [%d] %s (%zu バイト)\n", use[i] + 1, S[use[i]].name, S[use[i]].len);
        char *a = ask("使う番号をスペースで区切って入力 (Enter ですべて使う)");
        if (!a) return;
        if (*a) {
            int pick[MAX_SRC], np = 0;
            for (char *t = strtok(a, " ,"); t && np < MAX_SRC; t = strtok(NULL, " ,")) {
                int n = atoi(t) - 1;
                if (n >= 0 && n < NS && S[n].lang == lang && !S[n].sys) pick[np++] = n;
            }
            if (np) {
                memcpy(use, pick, sizeof(int) * (size_t)np);
                nuse = np;
            }
        }
    }
    if (lang == L_CS || lang == L_JAVA) {
        out("%s は、このアプリでは変換の一式を作れません (ソースの保存だけできます)。\n"
            "C# なら dotnet、Java なら JDK で、それぞれの OS 用にビルドしてください\n", LNAME[lang]);
        return;
    }
    int win_arm = 0;
    if (to_exe && is_compiled(lang)) {
        char *a = ask("Windows のどの CPU 用にしますか?\n 1) 64bit の PC (x64) ← ふつうはこちら\n 2) ARM64 の Windows");
        if (!a) return;
        win_arm = atoi(a) == 2;
    }
    if (ask_outdir()) return;

    char name[256], dir[4500], path[4800];
    prog_name(name, sizeof name);
    snprintf(dir, sizeof dir, "%s/%s-to-%s", OUTDIR, name, to_exe ? "exe" : "elf");
    rm_tree(dir);
    mkdirs(dir);

    if (is_script(lang)) {
        /* スクリプト: ビルドは要らない。そのまま使える形で出す */
        for (int i = 0; i < nuse; i++) {
            Src *s = &S[use[i]];
            snprintf(path, sizeof path, "%s/%s", dir, s->name);
            if (lang == L_SH && !to_exe && !(s->len > 2 && s->text[0] == '#' && s->text[1] == '!')) {
                /* 1 行目に #! が無ければ足す (Bionic Runner でそのまま動くように) */
                size_t n = s->len + 32;
                char *b = malloc(n);
                if (!b) return;
                int h = snprintf(b, n, "#!/usr/bin/env bash\n");
                memcpy(b + h, s->text, s->len);
                write_file(path, b, (size_t)h + s->len, 1);
                free(b);
            } else {
                write_file(path, s->text, s->len, 1);
            }
            out("  作りました: %s\n", path);
        }
        char readme[2048];
        if (to_exe) {
            snprintf(readme, sizeof readme,
                     "%s のスクリプトは、コンパイルしなくても Windows で動かせます。\r\n"
                     "%s\r\n",
                     LNAME[lang],
                     lang == L_PY ? "Windows に Python を入れて、コマンドプロンプトで  python ファイル名.py" :
                     lang == L_LUA ? "Windows に Lua を入れて、コマンドプロンプトで  lua ファイル名.lua" :
                     "Windows に Git for Windows (Git Bash) か WSL を入れて、その中で  bash ファイル名.sh");
        } else {
            snprintf(readme, sizeof readme,
                     "%s のスクリプトは、コンパイルしなくても Bionic Runner でそのまま動きます。\n"
                     "%s\n",
                     LNAME[lang],
                     lang == L_PY ? "コマンドプロンプトで  python3 ファイル名.py  (同梱の Python は MicroPython なので、使えない機能もあります)" :
                     lang == L_LUA ? "コマンドプロンプトで  lua ファイル名.lua" :
                     "コマンドプロンプトで  ./ファイル名.sh  (または bash ファイル名.sh)");
        }
        snprintf(path, sizeof path, "%s/README.txt", dir);
        write_str(path, readme, 0);
        out("\nスクリプトなので、ビルドしなくても使えます。説明: %s\n", path);
        return;
    }

    /* コンパイルする言語: ソース・build.sh・GitHub Actions・説明 */
    for (int i = 0; i < nuse; i++) {
        Src *s = &S[use[i]];
        char fname[200];
        snprintf(fname, sizeof fname, "%s", s->name);
        /* Rust は fn main のあるものを main.rs に */
        if (lang == L_RUST && memmem(s->text, s->len, "fn main", 7)) snprintf(fname, sizeof fname, "main.rs");
        /* C/C++ のヘッダーでない物は、ビルドで拾えるよう拡張子を揃える */
        if ((lang == L_C || lang == L_CPP) && lang_from_ext(fname) != lang) {
            char *d = strrchr(fname, '.');
            if (d) *d = 0;
            size_t n = strlen(fname);
            snprintf(fname + n, sizeof fname - n, ".%s", LEXT[lang]);
        }
        snprintf(path, sizeof path, "%s/src/%s", dir, fname);
        write_file(path, s->text, s->len, 0);
        out("  ソース: %s\n", path);
    }
    make_build_files(dir, name, lang, to_exe, win_arm);
    char readme[4096];
    snprintf(readme, sizeof readme,
             "%s → %s 用に作り直す一式 (binport が作成)\n"
             "\n"
             "この端末にはコンパイラが無いので、GitHub Actions でビルドします。\n"
             "\n"
             "1. GitHub で新しいリポジトリを作る (Private でよい)\n"
             "2. 「Add file」→「Upload files」で、このフォルダの中身をすべて入れる\n"
             "   (.github/workflows/build.yml も必ず入れる。src フォルダもそのまま)\n"
             "   ※ ブラウザで「.」で始まるフォルダが選べないときは、同じ場所にできた zip を\n"
             "     PC で展開して入れるか、「Create new file」で名前に .github/workflows/build.yml と打って中身を貼る\n"
             "3. 「Actions」タブで build が終わるのを待つ (緑のチェック)\n"
             "4. その実行を開いて、下の「Artifacts」の %s をダウンロード (zip になっている)\n"
             "\n"
             "%s"
             "PC でビルドするときは build.sh を使う。\n"
             "\n"
             "注意: 取り出したソースが元のプログラムの全部とは限りません。足りない部分があるとビルドに失敗します。\n"
             "使ってよいかどうか (ライセンス) は、元のプログラムの作者の条件に従ってください。\n",
             B.fmt == 1 ? "ELF" : B.fmt == 2 ? "EXE" : "ソース", to_exe ? (win_arm ? "Windows (ARM64) の EXE" : "Windows (x64) の EXE") : "Android (Bionic Runner・arm64) の ELF",
             name,
             to_exe ? "Windows では、取り出した exe をダブルクリックか、コマンドプロンプトから実行します。\n\n"
                    : "Bionic Runner で、取り出したファイルを開いて実行します (コマンドプロンプトなら chmod +x してから ./名前)。\n\n");
    snprintf(path, sizeof path, "%s/README.txt", dir);
    write_str(path, readme, 0);
    portability_warn(lang, to_exe, use, nuse);

    /* アップロードしやすいよう zip にもする */
    char zip[4700];
    snprintf(zip, sizeof zip, "%s.zip", dir);
    remove(zip);
    char *qd = sq(dir), *qz = sq(zip);
    char cmd[9800];
    snprintf(cmd, sizeof cmd, "cd %s && 7z a -tzip -bd -y %s . >/dev/null 2>&1", qd, qz);
    int rc = system(cmd);
    free(qd);
    free(qz);
    out("\nできました: %s\n", dir);
    if (rc == 0) out("zip にもしました: %s\n", zip);
    out("中の README.txt の手順で、GitHub Actions でビルドしてください\n");
}

/* ------------------------------------------------------------------ 本体 */

static void usage(void) {
    out("使い方: binport [調べるファイル] [保存先のフォルダ]\n"
        "  引数を省くと、入力欄で聞きます。\n"
        "  ELF・EXE (DLL)・スクリプトを調べ、中にソースコードが入っていれば取り出して、\n"
        "  ELF → EXE (Windows) / EXE → ELF (Android・Bionic Runner) 用に作り直す一式を作ります。\n");
}

static int choose_file(const char *given) {
    char path[4096];
    if (given) {
        snprintf(path, sizeof path, "%s", given);
    } else {
        char *a = ask("調べるファイルのパスを入力してください (例: /sdcard/Download/app.exe)。q で終わる");
        if (!a || !strcmp(a, "q")) return -1;
        if (!*a) return 1;
        snprintf(path, sizeof path, "%s", a);
    }
    if (load(path)) return 1;
    analyze();
    return 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        usage();
        return 0;
    }
    const char *t = getenv("TMPDIR");
    const char *home = getenv("HOME");
    snprintf(TMP, sizeof TMP, "%s", t && *t ? t : home && *home ? home : ".");
    if (argc > 2) snprintf(OUTDIR, sizeof OUTDIR, "%s", argv[2]);
    else snprintf(OUTDIR, sizeof OUTDIR, "%s/binport-out", home && *home ? home : ".");

    out("binport: 実行ファイルからソースコードを探して、ELF ⇄ EXE 用に作り直します\n");
    int r;
    while ((r = choose_file(argc > 1 ? argv[1] : NULL)) == 1) argc = 1;
    if (r < 0) return 0;
    argc = 1;
    for (;;) {
        char *a = ask("\n何をしますか? 番号を入力してください\n"
                      " 1) 見つかったソースの一覧\n"
                      " 2) ソースを 1 つ表示する\n"
                      " 3) 見つかったソースをすべて保存する\n"
                      " 4) 変換の一式を作る (ELF → EXE / EXE → ELF)\n"
                      " 5) 別のファイルを調べる\n"
                      " 0) 終わる");
        if (!a) break;
        int c = atoi(a);
        if (!strcmp(a, "q")) c = 0;
        if (c == 0 && *a != '0' && strcmp(a, "q")) {
            out("番号を入力してください\n");
            continue;
        }
        if (c == 0) break;
        if (c == 1) {
            out("見つかったソース: %d 個\n", NS);
            for (int i = 0; i < NS; i++) out("  [%d] %-22s %-6s %zu バイト  (%s)%s\n", i + 1, S[i].name, LNAME[S[i].lang], S[i].len, S[i].origin,
            S[i].sys ? " [標準ライブラリの部品]" : "");
        } else if (c == 2) {
            show_src();
        } else if (c == 3) {
            save_all();
        } else if (c == 4) {
            make_kit();
        } else if (c == 5) {
            while ((r = choose_file(NULL)) == 1) {
            }
            if (r < 0) break;
        } else {
            out("1〜5 か 0 を入力してください\n");
        }
    }
    clear_all();
    out("終わります\n");
    return 0;
}
