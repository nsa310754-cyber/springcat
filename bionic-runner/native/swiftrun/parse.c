/* swiftrun: 字句 (lex) と、文の木を作る (parse) */
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sw.h"

/* ---------------------------------------------------------------- 名前を 1 つにまとめる */

static struct { const char **v; size_t cap, n; } itab;
static uint64_t hstr(const char *s, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t) s[i]) * 1099511628211ull;
    return h;
}
const char *intern_n(const char *s, size_t n) {
    if (itab.n * 2 >= itab.cap) {
        size_t nc = itab.cap ? itab.cap * 2 : 4096;
        const char **nv = calloc(nc, sizeof(char *));
        for (size_t i = 0; i < itab.cap; i++) {
            const char *x = itab.v[i];
            if (!x) continue;
            size_t j = hstr(x, strlen(x)) & (nc - 1);
            while (nv[j]) j = (j + 1) & (nc - 1);
            nv[j] = x;
        }
        free(itab.v);
        itab.v = nv;
        itab.cap = nc;
    }
    size_t j = hstr(s, n) & (itab.cap - 1);
    while (itab.v[j]) {
        if (strlen(itab.v[j]) == n && memcmp(itab.v[j], s, n) == 0) return itab.v[j];
        j = (j + 1) & (itab.cap - 1);
    }
    char *c = malloc(n + 1);
    memcpy(c, s, n);
    c[n] = 0;
    itab.v[j] = c;
    itab.n++;
    return c;
}
const char *intern(const char *s) { return intern_n(s, strlen(s)); }

void *xmalloc(size_t n) {
    void *p = calloc(1, n ? n : 1);
    if (!p) { fprintf(stderr, "swift: メモリが足りません\n"); exit(1); }
    return p;
}
void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) { fprintf(stderr, "swift: メモリが足りません\n"); exit(1); }
    return p;
}
char *xstrdup(const char *s) { size_t n = strlen(s); char *c = xmalloc(n + 1); memcpy(c, s, n + 1); return c; }

static _Noreturn void lerr(int line, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s:%d: エラー: ", g_file, line);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

/* ---------------------------------------------------------------- 字句 */

static int is_opch(int c) { return c && strchr("=-+*/%<>&|^~!?", c) != NULL; }
static int is_idst(int c) { return isalpha(c) || c == '_' || (c & 0x80); }
static int is_idch(int c) { return isalnum(c) || c == '_' || (c & 0x80); }

static void sb_add(char **b, size_t *n, size_t *cap, const char *s, size_t k) {
    if (*n + k + 1 > *cap) { *cap = (*n + k + 1) * 2; *b = xrealloc(*b, *cap); }
    memcpy(*b + *n, s, k);
    *n += k;
    (*b)[*n] = 0;
}

/* 文字列の字句。p は " の次。multi は """ */
static StrLit *lex_string(const char **pp, int *line, int multi) {
    const char *p = *pp;
    StrLit *sl = xmalloc(sizeof(StrLit));
    char *b = NULL;
    size_t n = 0, cap = 0;
    int sline = *line;
    if (multi) { /* """ の後ろの改行は入れない */
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\r') p++;
        if (*p == '\n') { p++; (*line)++; }
    }
    sb_add(&b, &n, &cap, "", 0);
    for (;;) {
        if (!*p) lerr(sline, "文字列が閉じていません");
        if (!multi && *p == '\n') lerr(sline, "文字列が閉じていません");
        if (multi && p[0] == '"' && p[1] == '"' && p[2] == '"') { p += 3; break; }
        if (!multi && *p == '"') { p++; break; }
        if (*p == '\\') {
            p++;
            char c = *p++;
            switch (c) {
                case 'n': sb_add(&b, &n, &cap, "\n", 1); break;
                case 't': sb_add(&b, &n, &cap, "\t", 1); break;
                case 'r': sb_add(&b, &n, &cap, "\r", 1); break;
                case '0': sb_add(&b, &n, &cap, "", 0); { char z = 0; sb_add(&b, &n, &cap, &z, 1); } break;
                case '\\': sb_add(&b, &n, &cap, "\\", 1); break;
                case '"': sb_add(&b, &n, &cap, "\"", 1); break;
                case '\'': sb_add(&b, &n, &cap, "'", 1); break;
                case '\n': (*line)++; break; /* 行の終わりの \ はつなぐ */
                case 'u': {
                    if (*p != '{') lerr(*line, "\\u{…} の形で書いてください");
                    p++;
                    uint32_t cp = (uint32_t) strtoul(p, (char **) &p, 16);
                    if (*p != '}') lerr(*line, "\\u{…} が閉じていません");
                    p++;
                    char u[4];
                    int k = utf8_enc(cp, u);
                    sb_add(&b, &n, &cap, u, (size_t) k);
                    break;
                }
                case '(': {
                    /* 文字の中の式。対応する ) まで (中の文字列も考える) */
                    const char *st = p;
                    int depth = 1, eline = *line;
                    while (*p && depth) {
                        if (*p == '"') {
                            p++;
                            while (*p && *p != '"') { if (*p == '\\') p++; if (*p) p++; }
                            if (*p) p++;
                            continue;
                        }
                        if (*p == '(') depth++;
                        else if (*p == ')') depth--;
                        else if (*p == '\n') (*line)++;
                        if (depth) p++;
                    }
                    if (!*p) lerr(eline, "文字の中の \\( が閉じていません");
                    sl->p = xrealloc(sl->p, sizeof(StrPart) * (size_t) (sl->n + 2));
                    sl->p[sl->n++] = (StrPart) {0, b, sline, NULL};
                    b = NULL; n = cap = 0;
                    sb_add(&b, &n, &cap, "", 0);
                    char *ex = xmalloc((size_t) (p - st) + 1);
                    memcpy(ex, st, (size_t) (p - st));
                    sl->p[sl->n++] = (StrPart) {1, ex, eline, NULL};
                    p++;
                    break;
                }
                default: lerr(*line, "知らない \\%c です", c);
            }
            continue;
        }
        if (*p == '\n') (*line)++;
        sb_add(&b, &n, &cap, p, 1);
        p++;
    }
    sl->p = xrealloc(sl->p, sizeof(StrPart) * (size_t) (sl->n + 1));
    sl->p[sl->n++] = (StrPart) {0, b, sline, NULL};
    if (multi) {
        /* 閉じる """ の前の字下げを、各行から取る */
        StrPart *last = &sl->p[sl->n - 1];
        char *t = last->text;
        size_t L = strlen(t);
        size_t k = L;
        while (k > 0 && (t[k - 1] == ' ' || t[k - 1] == '\t')) k--;
        size_t indent = L - k;
        if (k > 0 && t[k - 1] == '\n') k--; /* 最後の改行も入れない */
        else if (k == 0 && sl->n > 1) { /* なし */ }
        t[k] = 0;
        if (indent > 0) {
            for (int i = 0; i < sl->n; i++) {
                if (sl->p[i].is_expr) continue;
                char *s = sl->p[i].text, *o = s;
                int at_line_start = (i == 0);
                for (char *q = s; *q;) {
                    if (at_line_start) {
                        size_t m = 0;
                        while (m < indent && (q[m] == ' ' || q[m] == '\t')) m++;
                        q += m;
                        at_line_start = 0;
                        continue;
                    }
                    if (*q == '\n') at_line_start = 1;
                    *o++ = *q++;
                }
                *o = 0;
            }
        }
    }
    *pp = p;
    return sl;
}

Token *lex(const char *src, int line0, int *ntok) {
    Token *t = NULL;
    int n = 0, cap = 0, line = line0;
    const char *p = src;
    int sp = 1, nl = 1;
    for (;;) {
        /* すき間・説明 (コメント) */
        for (;;) {
            if (*p == ' ' || *p == '\t' || *p == '\r') { p++; sp = 1; continue; }
            if (*p == '\n') { p++; line++; sp = 1; nl = 1; continue; }
            if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; sp = 1; continue; }
            if (p[0] == '/' && p[1] == '*') {
                int depth = 0;
                do {
                    if (p[0] == '/' && p[1] == '*') { depth++; p += 2; continue; }
                    if (p[0] == '*' && p[1] == '/') { depth--; p += 2; continue; }
                    if (*p == '\n') line++;
                    if (!*p) break;
                    p++;
                } while (depth > 0);
                sp = 1;
                continue;
            }
            if (p == src && p[0] == '#' && p[1] == '!') { while (*p && *p != '\n') p++; continue; }
            break;
        }
        if (n == cap) { cap = cap ? cap * 2 : 1024; t = xrealloc(t, sizeof(Token) * (size_t) cap); }
        Token *k = &t[n];
        memset(k, 0, sizeof(*k));
        k->line = line;
        k->sp_before = sp;
        k->nl_before = nl;
        if (n > 0) t[n - 1].sp_after = sp;
        sp = 0;
        nl = 0;
        if (!*p) { k->t = TK_EOF; k->s = intern(""); n++; break; }
        char c = *p;
        if (is_idst((unsigned char) c) || (c == '$' && isdigit((unsigned char) p[1])) || c == '`') {
            const char *st = p;
            if (c == '`') {
                st = ++p;
                while (*p && *p != '`') p++;
                k->s = intern_n(st, (size_t) (p - st));
                if (*p) p++;
            } else {
                p++;
                while (is_idch((unsigned char) *p)) p++;
                k->s = intern_n(st, (size_t) (p - st));
            }
            k->t = TK_ID;
        } else if (isdigit((unsigned char) c)) {
            const char *st = p;
            char buf[128];
            size_t bn = 0;
            int isf = 0, base = 10;
            if (c == '0' && (p[1] == 'x' || p[1] == 'b' || p[1] == 'o')) {
                base = p[1] == 'x' ? 16 : p[1] == 'b' ? 2 : 8;
                p += 2;
                while (isxdigit((unsigned char) *p) || *p == '_') { if (*p != '_' && bn < 120) buf[bn++] = *p; p++; }
                buf[bn] = 0;
                k->t = TK_INT;
                k->i = (int64_t) strtoull(buf, NULL, base);
            } else {
                int after_dot = n > 0 && t[n - 1].t == TK_PUNCT && t[n - 1].s[0] == '.' && !t[n - 1].s[1];
                while (isdigit((unsigned char) *p) || *p == '_') { if (*p != '_' && bn < 120) buf[bn++] = *p; p++; }
                if (!after_dot && *p == '.' && isdigit((unsigned char) p[1])) {
                    isf = 1;
                    buf[bn++] = *p++;
                    while (isdigit((unsigned char) *p) || *p == '_') { if (*p != '_' && bn < 120) buf[bn++] = *p; p++; }
                }
                if (!after_dot && (*p == 'e' || *p == 'E') && (isdigit((unsigned char) p[1]) || ((p[1] == '-' || p[1] == '+') && isdigit((unsigned char) p[2])))) {
                    isf = 1;
                    buf[bn++] = *p++;
                    if (*p == '-' || *p == '+') buf[bn++] = *p++;
                    while (isdigit((unsigned char) *p)) { if (bn < 120) buf[bn++] = *p; p++; }
                }
                buf[bn] = 0;
                if (isf) { k->t = TK_DBL; k->d = strtod(buf, NULL); }
                else {
                    k->t = TK_INT;
                    unsigned long long v = strtoull(buf, NULL, 10);
                    if (v > (unsigned long long) INT64_MAX) lerr(line, "整数が大きすぎます: %s", buf);
                    k->i = (int64_t) v;
                }
            }
            (void) st;
        } else if (c == '"') {
            int multi = p[1] == '"' && p[2] == '"';
            p += multi ? 3 : 1;
            k->t = TK_STR;
            k->str = lex_string(&p, &line, multi);
        } else if (c == '.' && p[1] == '.' && (p[2] == '.' || p[2] == '<')) {
            k->t = TK_OP;
            k->s = intern_n(p, 3);
            p += 3;
        } else if (is_opch((unsigned char) c)) {
            const char *st = p;
            /* ! と ? は、続けて書いた演算子にしない (a!.b・x?? など) */
            if (c == '?' || (c == '!' && p[1] != '=')) {
                p++;
                if (c == '?' && *p == '?') p++;
            } else {
                while (is_opch((unsigned char) *p)) {
                    if (p > st && (*p == '!' || *p == '?') && !(p[0] == '!' && p[1] == '=')) break;
                    p++;
                }
            }
            k->t = TK_OP;
            k->s = intern_n(st, (size_t) (p - st));
        } else if (strchr("()[]{},:;.@#\\", c)) {
            k->t = TK_PUNCT;
            k->s = intern_n(p, 1);
            p++;
        } else if (c == '\'') {
            lerr(line, "Swift の文字は \"…\" で書きます ('…' は使えません)");
        } else {
            lerr(line, "知らない文字です: %c", c);
        }
        n++;
        sp = 0;
    }
    t[n - 1].sp_after = 1;
    *ntok = n;
    return t;
}

/* ---------------------------------------------------------------- 文の木を作る */

static Token *T;
static int P, NT;
static int no_trailing; /* if の条件などでは、後ろのクロージャを取らない */

Node *new_node(int k, int line) { Node *n = xmalloc(sizeof(Node)); n->k = k; n->line = line; return n; }
static Token *cur(void) { return &T[P]; }
static Token *peekn(int k) { return &T[P + k < NT ? P + k : NT - 1]; }
static int is_p(const char *s) { Token *t = cur(); return (t->t == TK_PUNCT || t->t == TK_OP) && strcmp(t->s, s) == 0; }
static int is_id(const char *s) { Token *t = cur(); return t->t == TK_ID && strcmp(t->s, s) == 0; }
static int accept_p(const char *s) { if (is_p(s)) { P++; return 1; } return 0; }
static int accept_id(const char *s) { if (is_id(s)) { P++; return 1; } return 0; }
static _Noreturn void perr(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    Token *t = cur();
    int line = t->t == TK_EOF && P > 0 ? T[P - 1].line : t->line;
    fprintf(stderr, "%s:%d: エラー: ", g_file, line);
    vfprintf(stderr, fmt, ap);
    if (t->t == TK_EOF) fprintf(stderr, " (ファイルの終わり)");
    else if (t->t == TK_ID || t->t == TK_OP || t->t == TK_PUNCT) fprintf(stderr, " (「%s」のところ)", t->s);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}
static void expect_p(const char *s) { if (!accept_p(s)) perr("「%s」が要ります", s); }
static const char *expect_name(void) {
    Token *t = cur();
    if (t->t != TK_ID) perr("名前が要ります");
    P++;
    return t->s;
}
static void skip_semis(void) { while (accept_p(";")) {} }

static void list_add(Node ***l, int *n, Node *x) { *l = xrealloc(*l, sizeof(Node *) * (size_t) (*n + 1)); (*l)[(*n)++] = x; }

static const char *kw_list[] = {"let", "var", "func", "if", "else", "guard", "while", "repeat", "for", "in", "switch", "case",
                                "default", "return", "break", "continue", "fallthrough", "throw", "do", "catch", "defer",
                                "struct", "class", "enum", "protocol", "extension", "import", "typealias", "init", "deinit",
                                "where", "is", "as", "try", NULL};
static int is_kw(const char *s) { for (int i = 0; kw_list[i]; i++) if (strcmp(kw_list[i], s) == 0) return 1; return 0; }

/* 型の書き方を読む */
static TypeAnn *ta_new(int k, const char *name) { TypeAnn *a = xmalloc(sizeof(TypeAnn)); a->k = k; a->name = name; return a; }
static void split_gt(void) {
    Token *t = cur();
    if (t->t == TK_OP && t->s[0] == '>' && t->s[1]) { /* >> を > と > に */
        t->s = intern(t->s + 1);
        t->sp_before = 0;
        return;
    }
}
static TypeAnn *parse_type(void);
static TypeAnn *parse_type_base(void) {
    accept_id("inout");
    accept_id("some");
    accept_id("any");
    while (accept_p("@")) { expect_name(); }
    if (accept_p("[")) {
        TypeAnn *a = parse_type();
        if (accept_p(":")) {
            TypeAnn *d = ta_new(TA_DICT, "Dictionary");
            d->a = a;
            d->b = parse_type();
            expect_p("]");
            return d;
        }
        expect_p("]");
        TypeAnn *r = ta_new(TA_ARR, "Array");
        r->a = a;
        return r;
    }
    if (accept_p("(")) {
        TypeAnn *tu = ta_new(TA_TUPLE, NULL);
        int cnt = 0;
        TypeAnn *first = NULL;
        while (!is_p(")")) {
            if (cur()->t == TK_ID && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == ':') P += 2;
            if (cur()->t == TK_ID && peekn(1)->t == TK_ID && peekn(2)->t == TK_PUNCT && peekn(2)->s[0] == ':') P += 3;
            TypeAnn *x = parse_type();
            if (!first) first = x;
            cnt++;
            if (accept_p("...")) {}
            if (!accept_p(",")) break;
        }
        expect_p(")");
        if (accept_id("async")) {}
        if (accept_id("throws")) {}
        if (accept_p("->")) {
            TypeAnn *f = ta_new(TA_FUNC, NULL);
            f->b = parse_type();
            return f;
        }
        if (cnt == 1) return first;
        return tu;
    }
    const char *name = expect_name();
    while (is_p(".") && peekn(1)->t == TK_ID) { P++; name = intern(cur()->s); P++; }
    TypeAnn *r = ta_new(TA_NAMED, name);
    if (is_p("<") && !cur()->sp_before) {
        P++;
        TypeAnn *g1 = parse_type(), *g2 = NULL;
        if (accept_p(",")) g2 = parse_type();
        while (accept_p(",")) parse_type();
        split_gt();
        expect_p(">");
        if (strcmp(name, "Array") == 0) { r->k = TA_ARR; r->a = g1; }
        else if (strcmp(name, "Dictionary") == 0) { r->k = TA_DICT; r->a = g1; r->b = g2; }
        else if (strcmp(name, "Set") == 0) { r->k = TA_SET; r->a = g1; }
        else if (strcmp(name, "Optional") == 0) { r->k = TA_OPT; r->a = g1; }
        else r->a = g1;
    }
    return r;
}
static TypeAnn *parse_type(void) {
    TypeAnn *t = parse_type_base();
    for (;;) {
        if ((is_p("?") || is_p("!")) && !cur()->sp_before) {
            P++;
            TypeAnn *o = ta_new(TA_OPT, NULL);
            o->a = t;
            t = o;
            continue;
        }
        if (is_p("&")) { P++; parse_type_base(); continue; }
        if (is_p("->")) { /* 括弧なしの関数の型 */
            P++;
            TypeAnn *f = ta_new(TA_FUNC, NULL);
            f->b = parse_type();
            return f;
        }
        break;
    }
    return t;
}
static void skip_generic_params(void) {
    if (!is_p("<")) return;
    int depth = 0;
    do {
        Token *t = cur();
        if (t->t == TK_OP) for (const char *c = t->s; *c; c++) { if (*c == '<') depth++; else if (*c == '>') depth--; }
        P++;
    } while (depth > 0 && cur()->t != TK_EOF);
}
static void skip_where(void) {
    if (!accept_id("where")) return;
    while (!is_p("{") && cur()->t != TK_EOF) P++;
}
static void skip_attrs_mods(int *is_static, int *flags) {
    for (;;) {
        if (is_p("@")) {
            P++;
            expect_name();
            if (is_p("(") && !cur()->sp_before) {
                int d = 0;
                do { if (is_p("(")) d++; else if (is_p(")")) d--; P++; } while (d > 0);
            }
            continue;
        }
        Token *t = cur();
        if (t->t != TK_ID) break;
        const char *s = t->s;
        if (!strcmp(s, "static") || !strcmp(s, "class") ) {
            /* class func / class var は static と同じ。class Foo {} は型 */
            if (!strcmp(s, "class") && !(peekn(1)->t == TK_ID && (!strcmp(peekn(1)->s, "func") || !strcmp(peekn(1)->s, "var") || !strcmp(peekn(1)->s, "let") || !strcmp(peekn(1)->s, "override") || !strcmp(peekn(1)->s, "final")))) break;
            if (is_static) *is_static = 1;
            P++;
            continue;
        }
        if (!strcmp(s, "private") || !strcmp(s, "fileprivate") || !strcmp(s, "public") || !strcmp(s, "internal") || !strcmp(s, "open")) {
            P++;
            if (is_p("(") && !cur()->sp_before) { P++; expect_name(); expect_p(")"); }
            continue;
        }
        if (!strcmp(s, "final") || !strcmp(s, "override") || !strcmp(s, "required") || !strcmp(s, "convenience") ||
            !strcmp(s, "dynamic") || !strcmp(s, "nonisolated") || !strcmp(s, "indirect") || !strcmp(s, "nonmutating") ||
            !strcmp(s, "optional") || !strcmp(s, "unowned") || !strcmp(s, "prefix") || !strcmp(s, "postfix") ||
            !strcmp(s, "infix") || !strcmp(s, "consuming") || !strcmp(s, "borrowing")) {
            P++;
            if (!strcmp(s, "unowned") && is_p("(")) { P++; expect_name(); expect_p(")"); }
            continue;
        }
        if (!strcmp(s, "mutating")) { P++; if (flags) *flags |= 1; continue; }
        if (!strcmp(s, "lazy")) { P++; if (flags) *flags |= NF_LAZY; continue; }
        if (!strcmp(s, "weak")) { P++; if (flags) *flags |= NF_WEAK; continue; }
        break;
    }
}

static Node *parse_expr(void);
static Node *parse_expr_nt(void) { int k = no_trailing; no_trailing = 1; Node *e = parse_expr(); no_trailing = k; return e; }
static Node *parse_block(void);
static Node *parse_stmt(void);
static Node *parse_pattern(int bind);
static Node *parse_closure(void);

/* 文字列の中の式を、文の木にする */
static Node *str_node(StrLit *sl, int line) {
    Node *n = new_node(N_STR, line);
    n->str = sl;
    for (int i = 0; i < sl->n; i++) if (sl->p[i].is_expr) sl->p[i].expr = parse_expr_src(sl->p[i].text, sl->p[i].line);
    return n;
}

/* 呼び出しの引数 ( … ) を読む。名前 (ラベル) も */
static void parse_args(Node *call, const char *close) {
    while (!is_p(close)) {
        const char *label = NULL;
        if (cur()->t == TK_ID && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == ':' && !(peekn(2)->t == TK_PUNCT && peekn(2)->s[0] == ':')) {
            label = cur()->s;
            P += 2;
        }
        Node *a;
        Token *t = cur();
        /* 演算子をそのまま関数として渡す: reduce(0, +) */
        if (t->t == TK_OP && (peekn(1)->t == TK_PUNCT && (peekn(1)->s[0] == ')' || peekn(1)->s[0] == ',' || peekn(1)->s[0] == ']'))) {
            a = new_node(N_OPFUNC, t->line);
            a->s = t->s;
            P++;
        } else {
            int k = no_trailing;
            no_trailing = 0;
            a = parse_expr();
            no_trailing = k;
        }
        call->labels = xrealloc(call->labels, sizeof(char *) * (size_t) (call->n + 1));
        call->labels[call->n] = label;
        list_add(&call->list, &call->n, a);
        if (!accept_p(",")) break;
    }
    expect_p(close);
}
static void add_trailing(Node *call) {
    while (is_p("{") && !no_trailing) {
        Node *cl = parse_closure();
        call->labels = xrealloc(call->labels, sizeof(char *) * (size_t) (call->n + 1));
        call->labels[call->n] = NULL;
        list_add(&call->list, &call->n, cl);
        call->flags |= NF_TRAILING;
        /* 2 つめからの後ろのクロージャ: label: { } */
        if (cur()->t == TK_ID && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == ':' && peekn(2)->t == TK_PUNCT && peekn(2)->s[0] == '{' && !cur()->nl_before) {
            const char *lb = cur()->s;
            P += 2;
            Node *c2 = parse_closure();
            call->labels = xrealloc(call->labels, sizeof(char *) * (size_t) (call->n + 1));
            call->labels[call->n] = lb;
            list_add(&call->list, &call->n, c2);
        }
        break;
    }
}

static int looks_like_closure_params(void) {
    /* { の次から in までが引数だけか */
    int depth = 0;
    for (int k = 0; k < 200; k++) {
        Token *t = peekn(k);
        if (t->t == TK_EOF) return 0;
        if (t->t == TK_ID && strcmp(t->s, "in") == 0 && depth == 0) return k + 1;
        if (t->t == TK_PUNCT && (t->s[0] == '(' || t->s[0] == '[')) { depth++; continue; }
        if (t->t == TK_PUNCT && (t->s[0] == ')' || t->s[0] == ']')) { depth--; continue; }
        if (t->t == TK_PUNCT && (t->s[0] == '{' || t->s[0] == '}' || t->s[0] == ';')) return 0;
        if (t->t == TK_ID || (t->t == TK_PUNCT && (t->s[0] == ',' || t->s[0] == ':' || t->s[0] == '.' || t->s[0] == '@'))) continue;
        if (t->t == TK_OP && (!strcmp(t->s, "->") || !strcmp(t->s, "?") || !strcmp(t->s, "!") || !strcmp(t->s, "<") || !strcmp(t->s, ">") || !strcmp(t->s, "..."))) continue;
        if (t->t == TK_OP && !strcmp(t->s, "=") && depth > 0) continue;
        return 0;
    }
    return 0;
}

static FuncDef *new_fd(void) { FuncDef *f = xmalloc(sizeof(FuncDef)); return f; }
static void fd_add_param(FuncDef *f, Param p) { f->p = xrealloc(f->p, sizeof(Param) * (size_t) (f->np + 1)); f->p[f->np++] = p; }

static Node *parse_closure(void) {
    int line = cur()->line;
    expect_p("{");
    Node *n = new_node(N_CLOSURE, line);
    FuncDef *f = new_fd();
    f->is_closure = 1;
    f->line = line;
    f->np = -1; /* 引数を書いていない ($0 を使う) */
    if (is_p("[")) { /* [weak self] など (取りこむものの一覧) は読み飛ばす */
        int save = P, d = 0;
        do { if (is_p("[")) d++; else if (is_p("]")) d--; P++; } while (d > 0 && cur()->t != TK_EOF);
        if (!(is_id("in") || looks_like_closure_params())) P = save;
        else if (accept_id("in")) goto body;
    }
    if (looks_like_closure_params()) {
        f->np = 0;
        if (accept_p("(")) {
            while (!is_p(")")) {
                Param p = {0};
                const char *a = expect_name();
                if (cur()->t == TK_ID && !is_id("in")) { p.label = a; p.name = expect_name(); }
                else p.name = a;
                if (accept_p(":")) p.ta = parse_type();
                if (accept_p("...")) p.variadic = 1;
                fd_add_param(f, p);
                if (!accept_p(",")) break;
            }
            expect_p(")");
        } else {
            while (cur()->t == TK_ID && !is_id("in")) {
                Param p = {0};
                p.name = expect_name();
                fd_add_param(f, p);
                if (!accept_p(",")) break;
            }
        }
        accept_id("async");
        accept_id("throws");
        if (accept_p("->")) f->ret = parse_type();
        if (!accept_id("in")) perr("クロージャの in が要ります");
    }
body:;
    Node *b = new_node(S_BLOCK, line);
    int k = no_trailing;
    no_trailing = 0;
    while (!is_p("}")) {
        if (cur()->t == TK_EOF) perr("クロージャの } が要ります");
        Node *s = parse_stmt();
        if (s) list_add(&b->list, &b->n, s);
        skip_semis();
    }
    no_trailing = k;
    expect_p("}");
    f->body = b;
    n->fd = f;
    return n;
}


static Node *parse_primary(void) {
    Token *t = cur();
    int line = t->line;
    Node *n;
    switch (t->t) {
        case TK_INT: P++; n = new_node(N_INT, line); n->i = t->i; return n;
        case TK_DBL: P++; n = new_node(N_DBL, line); n->dv = t->d; return n;
        case TK_STR: P++; return str_node(t->str, line);
        default: break;
    }
    if (t->t == TK_ID) {
        const char *s = t->s;
        if (!strcmp(s, "true") || !strcmp(s, "false")) { P++; n = new_node(N_BOOL, line); n->i = s[0] == 't'; return n; }
        if (!strcmp(s, "nil")) { P++; return new_node(N_NIL, line); }
        if (!strcmp(s, "self")) { P++; return new_node(N_SELF, line); }
        if (!strcmp(s, "super")) { P++; return new_node(N_SUPER, line); }
        if (!strcmp(s, "try")) {
            P++;
            int fl = 0;
            if (is_p("?") && !cur()->sp_before) { P++; fl = NF_TRYQ; }
            else if (is_p("!") && !cur()->sp_before) { P++; fl = NF_TRYBANG; }
            n = new_node(N_TRY, line);
            n->flags = fl;
            n->a = parse_expr();
            return n;
        }
        if (!strcmp(s, "await")) { P++; return parse_primary(); }
        if (!strcmp(s, "_")) { P++; n = new_node(N_ID, line); n->s = t->s; return n; }
        P++;
        n = new_node(N_ID, line);
        n->s = s;
        /* 型の引数 Array<Int>() など */
        if (is_p("<") && !cur()->sp_before && isupper((unsigned char) s[0])) {
            int save = P;
            P--;
            TypeAnn *ta = parse_type_base();
            if (is_p("(") || is_p(".")) {
                n = new_node(N_TYPEREF, line);
                n->ta = ta;
                n->s = ta->name;
                return n;
            }
            P = save;
        }
        return n;
    }
    if (is_p("(")) {
        P++;
        if (accept_p(")")) { n = new_node(N_TUPLE, line); return n; }
        n = new_node(N_TUPLE, line);
        int k = no_trailing;
        no_trailing = 0;
        parse_args(n, ")");
        no_trailing = k;
        if (n->n == 1 && !n->labels[0]) { Node *x = n->list[0]; return x; }
        return n;
    }
    if (is_p("[")) {
        int save = P;
        /* [Int]() や [String: Int]() は型 */
        P++;
        if (cur()->t == TK_ID && isupper((unsigned char) cur()->s[0])) {
            P = save;
            int ok = 1;
            TypeAnn *ta = NULL;
            /* 型として読めるか試す (読めないときは配列) */
            int depth = 0, k = 0;
            for (;; k++) {
                Token *x = peekn(k);
                if (x->t == TK_EOF) { ok = 0; break; }
                if (x->t == TK_PUNCT && x->s[0] == '[') depth++;
                else if (x->t == TK_PUNCT && x->s[0] == ']') { if (--depth == 0) break; }
                else if (x->t == TK_ID || (x->t == TK_PUNCT && (x->s[0] == ':' || x->s[0] == '.' || x->s[0] == ',' || x->s[0] == '(' || x->s[0] == ')')) || (x->t == TK_OP && (!strcmp(x->s, "?") || x->s[0] == '<' || x->s[0] == '>'))) continue;
                else { ok = 0; break; }
            }
            if (ok) {
                Token *after = peekn(k + 1);
                if ((after->t == TK_PUNCT && (after->s[0] == '(' || after->s[0] == '.')) && !after->sp_before) {
                    ta = parse_type_base();
                    n = new_node(N_TYPEREF, line);
                    n->ta = ta;
                    n->s = ta->name;
                    return n;
                }
            }
            P = save + 1;
        }
        if (accept_p(":")) { expect_p("]"); return new_node(N_DICT, line); }
        if (accept_p("]")) return new_node(N_ARRAY, line);
        int k2 = no_trailing;
        no_trailing = 0;
        Node *first = parse_expr();
        if (accept_p(":")) {
            n = new_node(N_DICT, line);
            list_add(&n->list, &n->n, first);
            list_add(&n->list, &n->n, parse_expr());
            while (accept_p(",")) {
                if (is_p("]")) break;
                list_add(&n->list, &n->n, parse_expr());
                expect_p(":");
                list_add(&n->list, &n->n, parse_expr());
            }
        } else {
            n = new_node(N_ARRAY, line);
            list_add(&n->list, &n->n, first);
            while (accept_p(",")) {
                if (is_p("]")) break;
                list_add(&n->list, &n->n, parse_expr());
            }
        }
        no_trailing = k2;
        expect_p("]");
        return n;
    }
    if (is_p("{")) return parse_closure();
    if (is_p(".") && peekn(1)->t == TK_ID) {
        P++;
        n = new_node(N_IMPLICIT, line);
        n->s = expect_name();
        return n;
    }
    if (is_p("\\")) { /* \.name を { $0.name } に */
        P++;
        if (cur()->t == TK_ID && isupper((unsigned char) cur()->s[0])) P++;
        n = new_node(N_KEYPATH, line);
        while (accept_p(".")) {
            const char *nm = expect_name();
            n->labels = xrealloc(n->labels, sizeof(char *) * (size_t) (n->n + 1));
            n->labels[n->n++] = nm;
        }
        return n;
    }
    if (is_p("#")) {
        P++;
        const char *s = expect_name();
        if (!strcmp(s, "line")) { n = new_node(N_INT, line); n->i = line; return n; }
        if (!strcmp(s, "file") || !strcmp(s, "filePath") || !strcmp(s, "fileID")) {
            n = new_node(N_STR, line);
            StrLit *sl = xmalloc(sizeof(StrLit));
            sl->n = 1;
            sl->p = xmalloc(sizeof(StrPart));
            sl->p[0].text = xstrdup(g_file);
            n->str = sl;
            return n;
        }
        if (!strcmp(s, "function")) {
            n = new_node(N_STR, line);
            StrLit *sl = xmalloc(sizeof(StrLit));
            sl->n = 1;
            sl->p = xmalloc(sizeof(StrPart));
            sl->p[0].text = xstrdup("main");
            n->str = sl;
            return n;
        }
        perr("#%s は使えません", s);
    }
    perr("式が要ります");
}

static Node *parse_postfix(Node *e) {
    int chain = 0;
    for (;;) {
        Token *t = cur();
        if (is_p("(") && !t->nl_before && !t->sp_before) {
            P++;
            Node *c = new_node(N_CALL, t->line);
            c->a = e;
            parse_args(c, ")");
            add_trailing(c);
            c->flags |= chain;
            e = c;
            continue;
        }
        if (is_p("(") && !t->nl_before && t->sp_before && (e->k == N_ID || e->k == N_MEMBER) && 0) continue;
        if (is_p("{") && !no_trailing && !t->nl_before && (e->k == N_ID || e->k == N_MEMBER || e->k == N_TYPEREF || e->k == N_IMPLICIT)) {
            Node *c = new_node(N_CALL, t->line);
            c->a = e;
            add_trailing(c);
            c->flags |= chain;
            e = c;
            continue;
        }
        if (is_p("[") && !t->nl_before && !t->sp_before) {
            P++;
            Node *c = new_node(N_INDEX, t->line);
            c->a = e;
            parse_args(c, "]");
            c->flags |= chain;
            e = c;
            continue;
        }
        if (is_p(".")) {
            Token *nx = peekn(1);
            if (nx->t == TK_ID || nx->t == TK_INT) {
                P += 2;
                Node *m = new_node(N_MEMBER, t->line);
                m->a = e;
                if (nx->t == TK_INT) { char b[32]; snprintf(b, sizeof(b), "%lld", (long long) nx->i); m->s = intern(b); }
                else m->s = nx->s;
                m->flags |= chain;
                e = m;
                continue;
            }
        }
        if (is_p("?") && !t->sp_before) {
            P++;
            Node *w = new_node(N_OPTWRAP, t->line);
            w->a = e;
            e = w;
            chain = 0x10000;
            continue;
        }
        if (is_p("!") && !t->sp_before) {
            P++;
            Node *f = new_node(N_FORCE, t->line);
            f->a = e;
            f->flags |= chain;
            e = f;
            continue;
        }
        if (t->t == TK_OP && (!strcmp(t->s, "...") || !strcmp(t->s, "..<")) && !t->sp_before && (peekn(1)->t == TK_PUNCT && (peekn(1)->s[0] == ']' || peekn(1)->s[0] == ')'))) {
            P++;
            Node *r = new_node(N_RANGE, t->line);
            r->a = e;
            r->flags = NF_CLOSED;
            e = r;
            continue;
        }
        break;
    }
    return e;
}

static Node *parse_unary(void) {
    Token *t = cur();
    if (t->t == TK_OP && (!strcmp(t->s, "-") || !strcmp(t->s, "+") || !strcmp(t->s, "!") || !strcmp(t->s, "~")) && !t->sp_after) {
        P++;
        Node *a = parse_unary();
        if (t->s[0] == '-' && a->k == N_INT) { a->i = -a->i; return a; }
        if (t->s[0] == '-' && a->k == N_DBL) { a->dv = -a->dv; return a; }
        Node *n = new_node(N_UNARY, t->line);
        n->s = t->s;
        n->a = a;
        return n;
    }
    if (t->t == TK_OP && !strcmp(t->s, "&") && !t->sp_after) {
        P++;
        Node *n = new_node(N_INOUT, t->line);
        n->a = parse_unary();
        return n;
    }
    if (t->t == TK_OP && (!strcmp(t->s, "...") || !strcmp(t->s, "..<")) && !t->sp_after) {
        P++;
        Node *r = new_node(N_RANGE, t->line);
        r->b = parse_unary();
        if (t->s[2] == '.') r->flags = NF_CLOSED;
        return r;
    }
    return parse_postfix(parse_primary());
}

/* 演算子の強さ */
static int binprec(Token *t) {
    if (t->t == TK_ID) {
        if (!strcmp(t->s, "is") || !strcmp(t->s, "as")) return 60;
        return -1;
    }
    if (t->t != TK_OP) return -1;
    /* 前と後ろのすき間が同じものだけ 2 つの間の演算子 */
    if (t->sp_before != t->sp_after) return -1;
    const char *s = t->s;
    if (!strcmp(s, "<<") || !strcmp(s, ">>")) return 100;
    if (!strcmp(s, "*") || !strcmp(s, "/") || !strcmp(s, "%") || !strcmp(s, "&") || !strcmp(s, "&*")) return 90;
    if (!strcmp(s, "+") || !strcmp(s, "-") || !strcmp(s, "|") || !strcmp(s, "^") || !strcmp(s, "&+") || !strcmp(s, "&-")) return 80;
    if (!strcmp(s, "...") || !strcmp(s, "..<")) return 70;
    if (!strcmp(s, "??")) return 50;
    if (!strcmp(s, "==") || !strcmp(s, "!=") || !strcmp(s, "<") || !strcmp(s, ">") || !strcmp(s, "<=") || !strcmp(s, ">=") ||
        !strcmp(s, "===") || !strcmp(s, "!==") || !strcmp(s, "~=")) return 40;
    if (!strcmp(s, "&&")) return 30;
    if (!strcmp(s, "||")) return 20;
    return -1;
}

static Node *parse_binary(int minp) {
    Node *l = parse_unary();
    for (;;) {
        Token *t = cur();
        int p = binprec(t);
        if (p < minp || p < 0) break;
        P++;
        if (t->t == TK_ID) { /* is・as */
            Node *n = new_node(!strcmp(t->s, "is") ? N_IS : N_AS, t->line);
            if (n->k == N_AS) {
                if (is_p("?") && !cur()->sp_before) { P++; n->flags = NF_ASQ; }
                else if (is_p("!") && !cur()->sp_before) { P++; n->flags = NF_ASBANG; }
            }
            n->a = l;
            n->ta = parse_type();
            l = n;
            continue;
        }
        const char *op = t->s;
        Node *r = parse_binary(!strcmp(op, "??") ? p : p + 1);
        Node *n;
        if (!strcmp(op, "&&")) n = new_node(N_AND, t->line);
        else if (!strcmp(op, "||")) n = new_node(N_OR, t->line);
        else if (!strcmp(op, "??")) n = new_node(N_NILCOAL, t->line);
        else if (!strcmp(op, "...") || !strcmp(op, "..<")) { n = new_node(N_RANGE, t->line); if (op[2] == '.') n->flags = NF_CLOSED; }
        else { n = new_node(N_BINARY, t->line); n->s = op; }
        n->a = l;
        n->b = r;
        l = n;
    }
    return l;
}

static int is_assign_op(Token *t) {
    if (t->t != TK_OP) return 0;
    const char *s = t->s;
    size_t L = strlen(s);
    if (!strcmp(s, "=")) return 1;
    if (L >= 2 && s[L - 1] == '=' && strcmp(s, "==") && strcmp(s, "!=") && strcmp(s, "<=") && strcmp(s, ">=") && strcmp(s, "===") && strcmp(s, "!==")) return 1;
    return 0;
}

static Node *parse_ternary(void) {
    Node *c = parse_binary(0);
    if (is_p("?") && cur()->sp_before) {
        int line = cur()->line;
        P++;
        Node *n = new_node(N_TERNARY, line);
        n->a = c;
        n->b = parse_ternary();
        expect_p(":");
        n->c = parse_ternary();
        return n;
    }
    return c;
}

static Node *parse_expr(void) {
    Node *l = parse_ternary();
    if (is_assign_op(cur())) {
        Token *t = cur();
        P++;
        Node *n = new_node(N_ASSIGN, t->line);
        n->s = t->s;
        n->a = l;
        n->b = parse_expr();
        return n;
    }
    return l;
}

Node *parse_expr_src(const char *src, int line) {
    Token *st = T;
    int sp = P, sn = NT, snt = no_trailing;
    int nt;
    T = lex(src, line, &nt);
    NT = nt;
    P = 0;
    no_trailing = 0;
    Node *e = parse_expr();
    if (cur()->t != TK_EOF) perr("文字の中の式が、まちがっています");
    T = st;
    P = sp;
    NT = sn;
    no_trailing = snt;
    return e;
}

/* ---------------------------------------------------------------- 形 (pattern) */

static Node *parse_pattern(int bind) {
    Token *t = cur();
    int line = t->line;
    if (accept_id("_")) return new_node(P_WILD, line);
    if (is_id("let") || is_id("var")) {
        P++;
        return parse_pattern(1);
    }
    if (accept_id("is")) {
        Node *n = new_node(P_IS, line);
        n->ta = parse_type();
        return n;
    }
    if (is_p("(")) {
        /* ( … ) は形の組 */
        P++;
        Node *n = new_node(P_TUPLE, line);
        while (!is_p(")")) {
            if (cur()->t == TK_ID && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == ':') P += 2;
            list_add(&n->list, &n->n, parse_pattern(bind));
            if (!accept_p(",")) break;
        }
        expect_p(")");
        if (n->n == 1) return n->list[0];
        return n;
    }
    if (bind && t->t == TK_ID && !is_kw(t->s) && !(peekn(1)->t == TK_PUNCT && (peekn(1)->s[0] == '.' || peekn(1)->s[0] == '('))) {
        P++;
        Node *n = new_node(P_BIND, line);
        n->s = t->s;
        if (accept_id("as")) { Node *c = new_node(P_IS, line); c->ta = parse_type(); c->s = n->s; return c; }
        if (is_p("?") && !cur()->sp_before) { P++; Node *o = new_node(P_OPT, line); o->a = n; return o; }
        return n;
    }
    /* .case(…) や Type.case(…) */
    int save = P;
    if (is_p(".") && peekn(1)->t == TK_ID) {
        P++;
        Node *n = new_node(P_ENUM, line);
        n->s = expect_name();
        if (is_p("(") && !cur()->sp_before) {
            P++;
            while (!is_p(")")) {
                if (cur()->t == TK_ID && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == ':' ) P += 2;
                list_add(&n->list, &n->n, parse_pattern(bind));
                if (!accept_p(",")) break;
            }
            expect_p(")");
            n->flags = 1;
        }
        return n;
    }
    if (t->t == TK_ID && isupper((unsigned char) t->s[0]) && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == '.' && peekn(2)->t == TK_ID) {
        P += 2;
        Node *n = new_node(P_ENUM, line);
        n->c = new_node(N_ID, line);
        n->c->s = t->s;
        n->s = expect_name();
        if (is_p("(") && !cur()->sp_before) {
            P++;
            while (!is_p(")")) {
                if (cur()->t == TK_ID && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == ':') P += 2;
                list_add(&n->list, &n->n, parse_pattern(bind));
                if (!accept_p(",")) break;
            }
            expect_p(")");
            n->flags = 1;
        } else if (!(is_p(":") || is_p(",") || is_id("where") || is_p("=") || is_id("in"))) {
            P = save; /* Type.member の式だった */
            goto expr;
        }
        return n;
    }
expr:;
    Node *n = new_node(P_EXPR, line);
    n->a = parse_expr_nt();
    if (n->a->k == N_ID && bind) { n->k = P_BIND; n->s = n->a->s; }
    return n;
}

/* ---------------------------------------------------------------- 文 */

static Node *parse_block(void) {
    int line = cur()->line;
    expect_p("{");
    Node *b = new_node(S_BLOCK, line);
    int k = no_trailing;
    no_trailing = 0;
    while (!is_p("}")) {
        if (cur()->t == TK_EOF) perr("「}」が要ります (%d 行目の { に対して)", line);
        Node *s = parse_stmt();
        if (s) list_add(&b->list, &b->n, s);
        skip_semis();
    }
    no_trailing = k;
    expect_p("}");
    return b;
}

/* if・guard・while の条件 (コンマで並べる) */
static void parse_conds(Node *n) {
    for (;;) {
        Token *t = cur();
        Node *c;
        if (is_id("let") || is_id("var")) {
            P++;
            c = new_node(C_LET, t->line);
            c->flags = t->s[0] == 'l' ? NF_LET : 0;
            c->a = parse_pattern(1);
            if (accept_p(":")) c->ta = parse_type();
            if (accept_p("=")) c->b = parse_expr_nt();
            else { /* if let x (同じ名前) */
                c->b = new_node(N_ID, t->line);
                c->b->s = c->a->s;
            }
        } else if (is_id("case")) {
            P++;
            c = new_node(C_CASE, t->line);
            c->a = parse_pattern(0);
            expect_p("=");
            c->b = parse_expr_nt();
        } else {
            c = new_node(C_EXPR, t->line);
            c->a = parse_expr_nt();
        }
        list_add(&n->list, &n->n, c);
        if (!accept_p(",")) break;
    }
}

static Node *parse_func(int is_static, int mut) {
    int line = cur()->line;
    FuncDef *f = new_fd();
    f->line = line;
    f->is_static = is_static;
    f->mutating = mut;
    if (accept_id("init")) {
        f->is_init = 1;
        f->name = intern("init");
        if (is_p("?") || is_p("!")) { P++; f->failable = 1; }
    } else {
        expect_name(); /* func */
        Token *t = cur();
        if (t->t == TK_OP) { f->name = t->s; P++; }
        else f->name = expect_name();
    }
    skip_generic_params();
    expect_p("(");
    while (!is_p(")")) {
        while (accept_p("@")) expect_name();
        Param p = {0};
        const char *a = expect_name();
        if (cur()->t == TK_ID) { p.label = !strcmp(a, "_") ? NULL : a; p.name = expect_name(); }
        else { p.label = f->is_closure ? NULL : a; p.name = a; }
        if (f->name && !is_idst((unsigned char) f->name[0])) p.label = NULL; /* 演算子の引数に名前はない */
        expect_p(":");
        if (accept_id("inout")) p.inout = 1;
        p.ta = parse_type();
        if (accept_p("...")) p.variadic = 1;
        if (accept_p("=")) p.def = parse_expr();
        fd_add_param(f, p);
        if (!accept_p(",")) break;
    }
    expect_p(")");
    accept_id("async");
    if (accept_id("throws") || accept_id("rethrows")) f->throws = 1;
    if (accept_p("->")) f->ret = parse_type();
    skip_where();
    if (is_p("{")) f->body = parse_block();
    Node *n = new_node(S_FUNC, line);
    n->fd = f;
    n->s = f->name;
    return n;
}

/* 計算する性質 { get set } や didSet を読む */
static void parse_accessors(Node *v) {
    int line = cur()->line;
    expect_p("{");
    if (is_id("get") || is_id("set") || is_id("didSet") || is_id("willSet") || is_id("mutating") || is_id("nonmutating") || is_id("_modify")) {
        while (!is_p("}")) {
            skip_attrs_mods(NULL, NULL);
            const char *w = expect_name();
            FuncDef *f = new_fd();
            f->line = cur()->line;
            if (!strcmp(w, "set") || !strcmp(w, "willSet") || !strcmp(w, "didSet")) {
                Param p = {0};
                p.name = intern(!strcmp(w, "didSet") ? "oldValue" : "newValue");
                if (accept_p("(")) { p.name = expect_name(); expect_p(")"); }
                fd_add_param(f, p);
            }
            if (accept_id("throws")) {}
            if (is_p("{")) f->body = parse_block();
            else f->body = new_node(S_BLOCK, f->line);
            if (!strcmp(w, "get")) { f->is_getter = 1; v->fd = f; }
            else if (!strcmp(w, "set")) v->c = (Node *) f;
            else if (!strcmp(w, "didSet")) v->d = (Node *) f;
            else if (!strcmp(w, "willSet")) v->list = (Node **) f;
            skip_semis();
        }
        expect_p("}");
        return;
    }
    /* { の中が、そのまま get */
    P--;
    FuncDef *f = new_fd();
    f->line = line;
    f->is_getter = 1;
    f->body = parse_block();
    v->fd = f;
}

static Node *parse_var(int is_static, int flags) {
    Token *t = cur();
    int is_let = !strcmp(t->s, "let");
    P++;
    Node *first = NULL, *last = NULL;
    do {
        Node *n = new_node(S_VAR, t->line);
        n->flags = (is_let ? NF_LET : 0) | (is_static ? NF_STATIC : 0) | flags;
        if (is_p("(")) n->a = parse_pattern(1);
        else {
            Node *b = new_node(P_BIND, cur()->line);
            b->s = expect_name();
            n->a = b;
            n->s = b->s;
        }
        if (accept_p(":")) n->ta = parse_type();
        if (accept_p("=")) n->b = parse_expr();
        if (is_p("{") && !cur()->nl_before) parse_accessors(n);
        else if (is_p("{") && n->ta && !n->b) parse_accessors(n);
        if (!first) first = n;
        else last->d = n; /* つづき (let a = 1, b = 2) は d でつなぐ */
        if (last && last != first) {}
        last = n;
        if (n->d) {}
    } while (accept_p(","));
    /* d でつないだものを block にする */
    if (first == last) return first;
    Node *b = new_node(S_BLOCK, first->line);
    b->flags = 1; /* 中の名前は外に見せる */
    for (Node *x = first; x; ) {
        Node *nx = x == last ? NULL : x->d;
        if (x->k == S_VAR && x->d && x != last) x->d = NULL;
        list_add(&b->list, &b->n, x);
        x = nx;
    }
    return b;
}

static Node *parse_type_decl(int kind) {
    int line = cur()->line;
    P++;
    TypeDef *td = xmalloc(sizeof(TypeDef));
    td->kind = kind;
    td->line = line;
    td->name = expect_name();
    while (is_p(".") && peekn(1)->t == TK_ID) { P++; td->name = expect_name(); }
    skip_generic_params();
    if (accept_p(":")) {
        do {
            TypeAnn *a = parse_type();
            td->sup = xrealloc(td->sup, sizeof(char *) * (size_t) (td->nsup + 1));
            td->sup[td->nsup++] = a->name ? a->name : intern("?");
        } while (accept_p(","));
    }
    skip_where();
    expect_p("{");
    while (!is_p("}")) {
        if (cur()->t == TK_EOF) perr("「}」が要ります (%d 行目の型に対して)", line);
        int st = 0, fl = 0;
        skip_attrs_mods(&st, &fl);
        Token *t = cur();
        Node *m = NULL;
        if (is_id("case")) {
            P++;
            do {
                Node *c = new_node(D_CASE, cur()->line);
                c->s = expect_name();
                if (accept_p("(")) {
                    while (!is_p(")")) {
                        const char *lb = NULL;
                        if (cur()->t == TK_ID && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == ':') { lb = cur()->s; P += 2; }
                        parse_type();
                        if (accept_p("=")) parse_expr();
                        c->labels = xrealloc(c->labels, sizeof(char *) * (size_t) (c->n + 1));
                        c->labels[c->n] = lb;
                        c->n++;
                        if (!accept_p(",")) break;
                    }
                    expect_p(")");
                }
                if (accept_p("=")) c->a = parse_expr();
                td->m = xrealloc(td->m, sizeof(Node *) * (size_t) (td->nm + 1));
                td->m[td->nm++] = c;
            } while (accept_p(","));
            skip_semis();
            continue;
        }
        if (is_id("let") || is_id("var")) m = parse_var(st, fl);
        else if (is_id("func") || is_id("init")) m = parse_func(st, fl & 1);
        else if (is_id("deinit")) {
            P++;
            Node *d = new_node(S_FUNC, t->line);
            FuncDef *f = new_fd();
            f->name = intern("deinit");
            f->body = parse_block();
            d->fd = f;
            d->s = f->name;
            m = d;
        } else if (is_id("subscript")) {
            P++;
            P--;
            /* subscript(…) -> T { … } はメソッド subscript */
            Token *sv = cur();
            (void) sv;
            int line2 = cur()->line;
            P++;
            FuncDef *f = new_fd();
            f->line = line2;
            f->name = intern("subscript");
            f->is_static = st;
            expect_p("(");
            while (!is_p(")")) {
                Param p = {0};
                const char *a = expect_name();
                if (cur()->t == TK_ID) { p.label = !strcmp(a, "_") ? NULL : a; p.name = expect_name(); }
                else { p.label = NULL; p.name = a; }
                expect_p(":");
                p.ta = parse_type();
                if (accept_p("=")) p.def = parse_expr();
                fd_add_param(f, p);
                if (!accept_p(",")) break;
            }
            expect_p(")");
            if (accept_p("->")) f->ret = parse_type();
            Node *holder = new_node(S_VAR, line2);
            parse_accessors(holder);
            f->body = holder->fd ? holder->fd->body : new_node(S_BLOCK, line2);
            Node *d = new_node(S_FUNC, line2);
            d->fd = f;
            d->s = f->name;
            m = d;
        } else if (is_id("struct")) m = parse_type_decl(TD_STRUCT);
        else if (is_id("class") || is_id("actor")) m = parse_type_decl(TD_CLASS);
        else if (is_id("enum")) m = parse_type_decl(TD_ENUM);
        else if (is_id("protocol")) m = parse_type_decl(TD_PROTOCOL);
        else if (is_id("typealias") || is_id("associatedtype")) {
            P++;
            expect_name();
            if (accept_p(":")) parse_type();
            if (accept_p("=")) parse_type();
        } else perr("型の中に書けないものです");
        if (m) {
            td->m = xrealloc(td->m, sizeof(Node *) * (size_t) (td->nm + 1));
            td->m[td->nm++] = m;
        }
        skip_semis();
    }
    expect_p("}");
    Node *n = new_node(S_TYPE, line);
    n->td = td;
    n->s = td->name;
    return n;
}

static Node *parse_switch(void) {
    int line = cur()->line;
    P++;
    Node *n = new_node(S_SWITCH, line);
    n->a = parse_expr_nt();
    expect_p("{");
    while (!is_p("}")) {
        Token *t = cur();
        Node *c = new_node(S_BLOCK, t->line); /* list: 文。c->a: 形 (P_TUPLE の list で並べる)・c->b: where */
        Node *pats = new_node(P_TUPLE, t->line);
        if (accept_id("default")) {
            c->flags = 2;
        } else if (accept_id("case")) {
            do {
                Node *pt = parse_pattern(0);
                if (accept_id("where")) {
                    Node *w = new_node(C_EXPR, cur()->line);
                    w->a = parse_expr_nt();
                    pt->d = w;
                }
                list_add(&pats->list, &pats->n, pt);
            } while (accept_p(","));
        } else if (is_p("@")) { P++; expect_name(); continue; }
        else perr("case か default が要ります");
        expect_p(":");
        c->a = pats;
        Node *body = new_node(S_BLOCK, t->line);
        while (!is_id("case") && !is_id("default") && !is_p("}")) {
            if (cur()->t == TK_EOF) perr("switch の「}」が要ります");
            Node *s = parse_stmt();
            if (s) list_add(&body->list, &body->n, s);
            skip_semis();
        }
        c->b = body;
        list_add(&n->list, &n->n, c);
    }
    expect_p("}");
    return n;
}

static Node *parse_stmt(void) {
    skip_semis();
    Token *t = cur();
    int line = t->line;
    Node *n;
    if (t->t == TK_ID && peekn(1)->t == TK_PUNCT && peekn(1)->s[0] == ':' && peekn(2)->t == TK_ID &&
        (!strcmp(peekn(2)->s, "for") || !strcmp(peekn(2)->s, "while") || !strcmp(peekn(2)->s, "repeat") || !strcmp(peekn(2)->s, "switch") || !strcmp(peekn(2)->s, "do") || !strcmp(peekn(2)->s, "if"))) {
        const char *label = t->s;
        P += 2;
        n = parse_stmt();
        n->s = label;
        return n;
    }
    if (t->t == TK_ID || is_p("@")) {
        int st = 0, fl = 0;
        int save = P;
        skip_attrs_mods(&st, &fl);
        t = cur();
        if (is_id("let") || is_id("var")) return parse_var(st, fl);
        if (is_id("func")) return parse_func(st, fl & 1);
        if (is_id("struct")) return parse_type_decl(TD_STRUCT);
        if (is_id("class") || is_id("actor")) return parse_type_decl(TD_CLASS);
        if (is_id("enum")) return parse_type_decl(TD_ENUM);
        if (is_id("protocol")) return parse_type_decl(TD_PROTOCOL);
        if (is_id("extension")) return parse_type_decl(TD_EXTENSION);
        P = save;
        t = cur();
    }
    if (t->t == TK_ID) {
        const char *s = t->s;
        if (!strcmp(s, "import")) {
            P++;
            accept_id("struct"); accept_id("class"); accept_id("func");
            expect_name();
            while (accept_p(".")) expect_name();
            return NULL;
        }
        if (!strcmp(s, "typealias")) {
            P++;
            expect_name();
            skip_generic_params();
            expect_p("=");
            parse_type();
            return NULL;
        }
        if (!strcmp(s, "if")) {
            P++;
            n = new_node(S_IF, line);
            parse_conds(n);
            n->a = parse_block();
            if (accept_id("else")) {
                if (is_id("if")) n->b = parse_stmt();
                else n->b = parse_block();
            }
            return n;
        }
        if (!strcmp(s, "guard")) {
            P++;
            n = new_node(S_GUARD, line);
            parse_conds(n);
            if (!accept_id("else")) perr("guard には else が要ります");
            n->a = parse_block();
            return n;
        }
        if (!strcmp(s, "while")) {
            P++;
            n = new_node(S_WHILE, line);
            parse_conds(n);
            n->a = parse_block();
            return n;
        }
        if (!strcmp(s, "repeat")) {
            P++;
            n = new_node(S_REPEAT, line);
            n->a = parse_block();
            if (!accept_id("while")) perr("repeat には while が要ります");
            n->b = parse_expr_nt();
            return n;
        }
        if (!strcmp(s, "for")) {
            P++;
            n = new_node(S_FOR, line);
            if (accept_id("case")) n->flags = 1;
            n->a = parse_pattern(1);
            if (accept_p(":")) parse_type();
            if (!accept_id("in")) perr("for には in が要ります");
            n->b = parse_expr_nt();
            if (accept_id("where")) n->c = parse_expr_nt();
            n->d = parse_block();
            return n;
        }
        if (!strcmp(s, "switch")) return parse_switch();
        if (!strcmp(s, "return")) {
            P++;
            n = new_node(S_RETURN, line);
            Token *nx = cur();
            if (!nx->nl_before && !(nx->t == TK_PUNCT && (nx->s[0] == '}' || nx->s[0] == ';')) && nx->t != TK_EOF &&
                !(nx->t == TK_ID && (!strcmp(nx->s, "case") || !strcmp(nx->s, "default"))))
                n->a = parse_expr();
            return n;
        }
        if (!strcmp(s, "break") || !strcmp(s, "continue")) {
            P++;
            n = new_node(s[0] == 'b' ? S_BREAK : S_CONTINUE, line);
            if (cur()->t == TK_ID && !cur()->nl_before && !is_kw(cur()->s)) n->s = expect_name();
            return n;
        }
        if (!strcmp(s, "fallthrough")) { P++; return new_node(S_FALL, line); }
        if (!strcmp(s, "throw")) { P++; n = new_node(S_THROW, line); n->a = parse_expr(); return n; }
        if (!strcmp(s, "defer")) { P++; n = new_node(S_DEFER, line); n->a = parse_block(); return n; }
        if (!strcmp(s, "do")) {
            P++;
            n = new_node(S_DO, line);
            n->a = parse_block();
            while (accept_id("catch")) {
                Node *c = new_node(S_BLOCK, cur()->line);
                if (!is_p("{")) {
                    c->a = parse_pattern(0);
                    if (accept_id("where")) { Node *w = new_node(C_EXPR, cur()->line); w->a = parse_expr_nt(); c->a->d = w; }
                }
                c->b = parse_block();
                list_add(&n->list, &n->n, c);
            }
            return n;
        }
    }
    n = new_node(S_EXPR, line);
    n->a = parse_expr();
    Token *nx = cur();
    if (nx->t != TK_EOF && !nx->nl_before && !(nx->t == TK_PUNCT && (nx->s[0] == '}' || nx->s[0] == ';' || nx->s[0] == ')')) &&
        !(nx->t == TK_ID && (!strcmp(nx->s, "case") || !strcmp(nx->s, "default"))))
        perr("文の終わりがおかしいです (1 行に 2 つの文を書くときは ; で区切ります)");
    return n;
}

Node *parse_program(Token *t, int nt, int *nstmt) {
    T = t;
    NT = nt;
    P = 0;
    Node **l = NULL;
    int n = 0;
    while (cur()->t != TK_EOF) {
        if (is_p("}")) perr("「}」が多すぎます");
        Node *s = parse_stmt();
        if (s) list_add(&l, &n, s);
        skip_semis();
    }
    *nstmt = n;
    Node *b = new_node(S_BLOCK, 1);
    b->list = l;
    b->n = n;
    return b;
}
