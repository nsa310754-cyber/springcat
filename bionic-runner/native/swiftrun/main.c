/* swiftrun: Swift のソース (.swift) を読んで動かす。--check は文法だけ調べる */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sw.h"

static char *read_all(const char *path, size_t *n) {
    FILE *f = strcmp(path, "-") ? fopen(path, "rb") : stdin;
    if (!f) return NULL;
    size_t cap = 65536, len = 0;
    char *b = xmalloc(cap);
    size_t k;
    while ((k = fread(b + len, 1, cap - len - 1, f)) > 0) {
        len += k;
        if (len + 1 >= cap) { cap *= 2; b = xrealloc(b, cap); }
    }
    if (f != stdin) fclose(f);
    b[len] = 0;
    *n = len;
    return b;
}

/*
 * 本物の Swift (swift.org の Swift。アプリの「追加機能」から入れる) が入っていれば、そちらに任せる。
 * 場所はシェルの環境変数 BR_SWIFT (起動用のスクリプト)。swiftrun という名前で呼ばれたときと、
 * 最初の引数が --mini のときは、任せずにこの処理系で動かす。
 */
static void hand_over(int argc, char **argv) {
#ifdef __wasi__
    (void)argc; (void)argv; /* ブラウザ用 (WebAssembly) には任せる先が無い */
#else
    const char *me = strrchr(argv[0], '/');
    me = me ? me + 1 : argv[0];
    if (!strcmp(me, "swiftrun")) return;
    const char *real = getenv("BR_SWIFT");
    if (!real || !*real || access(real, R_OK) != 0) return;
    char **a = xmalloc(sizeof(char *) * (size_t)(argc + 2));
    a[0] = "sh";
    a[1] = (char *)real;
    for (int i = 1; i < argc; i++) a[i + 1] = argv[i];
    a[argc + 1] = NULL;
    execv("/system/bin/sh", a);
    execv("/bin/sh", a);
    free(a); /* 動かせなければ、この処理系で続ける */
#endif
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--mini")) {
        argv[1] = argv[0];
        argv++;
        argc--;
    } else {
        hand_over(argc, argv);
    }
    int check = 0;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--check")) check = 1;
        else if (!strcmp(argv[i], "--version")) { printf("swiftrun 1.0 (Swift の一部を動かす自作の処理系)\n"); return 0; }
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printf("使い方: swift ファイル.swift   (--check で文法だけ調べる)\n"
                   "本物の Swift は「追加機能」から入れられます。入れたあとも swiftrun ファイル.swift で、この処理系を使えます\n");
            return 0;
        } else if (!path) path = argv[i];
    }
    if (!path) { fprintf(stderr, "使い方: swift ファイル.swift\n"); return 2; }
    size_t n;
    char *src = read_all(path, &n);
    if (!src) { fprintf(stderr, "swift: ファイルを開けません: %s\n", path); return 1; }
    if (memchr(src, 0, n)) { fprintf(stderr, "swift: 文字のファイルではありません: %s\n", path); return 1; }
    /* ファイルの名前 (ふつうは main) */
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    g_file = base;
    char *mod = xstrdup(base);
    char *dot = strrchr(mod, '.');
    if (dot) *dot = 0;
    g_module = mod;
    if (isatty(1)) setvbuf(stdout, NULL, _IOLBF, 0);
    int nt;
    Token *t = lex(src, 1, &nt);
    int ns;
    Node *prog = parse_program(t, nt, &ns);
    if (check) return 0;
    return run_program(prog->list, prog->n);
}
