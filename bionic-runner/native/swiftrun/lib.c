/* swiftrun: 組み込みの関数と、Int・String・Array・Dictionary などのメソッド */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "sw.h"

#define L(i) (labels && (i) < argc ? labels[i] : NULL)
static inline int IS(const char *a, const char *b) { return a && b && strcmp(a, b) == 0; }
#define LB(i, s) (L(i) && IS(L(i), s))

static Value tostr(char *s) { return vstr_take(s, (int64_t) strlen(s)); }
static Value call1(Value f, Value a, int line) { return call_value(f, 1, &a, NULL, line); }
static Value call2(Value f, Value a, Value b, int line) { Value v[2] = {a, b}; return call_value(f, 2, v, NULL, line); }
static int btrue(Value v, int line) {
    if (v.t != V_BOOL) fatal(line, "ここでは Bool を返すクロージャが要ります (%s でした)", type_name_of(v));
    return (int) v.i;
}
static Value opt(Value v) { if (v.t != V_NIL) v.opt = 1; return v; }
static int64_t need_int(Value v, int line, const char *what) {
    if (v.t == V_DBL && v.d == floor(v.d)) return (int64_t) v.d;
    if (v.t != V_INT) fatal(line, "%s には Int が要ります (%s でした)", what, type_name_of(v));
    return v.i;
}
static double need_num(Value v, int line) {
    if (v.t == V_INT) return (double) v.i;
    if (v.t == V_DBL) return v.d;
    fatal(line, "数が要ります (%s でした)", type_name_of(v));
}
static void need_args(int argc, int n, int line, const char *name) {
    if (argc != n) fatal(line, "%s の引数は %d 個です (%d 個ありました)", name, n, argc);
}

/* ---------------------------------------------------------------- 乱数 */

static uint64_t rs;
static uint64_t rnd(void) {
    if (!rs) rs = (uint64_t) time(NULL) * 0x9E3779B97F4A7C15ull ^ (uint64_t) getpid();
    rs ^= rs >> 12;
    rs ^= rs << 25;
    rs ^= rs >> 27;
    return rs * 2685821657736338717ull;
}
static int64_t rnd_range(int64_t lo, int64_t hi) { /* lo 以上 hi 以下 */
    uint64_t span = (uint64_t) (hi - lo) + 1;
    if (!span) return (int64_t) rnd();
    return lo + (int64_t) (rnd() % span);
}
static double rnd01(void) { return (double) (rnd() >> 11) / 9007199254740992.0; }

/* ---------------------------------------------------------------- 文字 */

typedef struct { const char *p; int64_t n; } Piece;
/* 文字列を 1 文字ずつに分ける */
static Piece *chars_of(Value s, int64_t *cnt) {
    const char *p = vs(s), *end = p + vslen(s);
    int64_t n = 0, cap = 16;
    Piece *r = xmalloc(sizeof(Piece) * (size_t) cap);
    while (p < end) {
        const char *q = gnext(p, end);
        if (n == cap) { cap *= 2; r = xrealloc(r, sizeof(Piece) * (size_t) cap); }
        r[n].p = p;
        r[n].n = q - p;
        n++;
        p = q;
    }
    *cnt = n;
    return r;
}
static Value vch(const char *p, int64_t n) { Value v = vstr_n(p, n); v.ch = 1; return v; }
static Value str_chars(Value s) {
    int64_t n;
    Piece *c = chars_of(s, &n);
    Arr *a = arr_new(n);
    for (int64_t i = 0; i < n; i++) arr_push(a, vch(c[i].p, c[i].n));
    free(c);
    return varr(a);
}
static uint32_t first_cp(Value s) { const char *p = vs(s); return *p ? utf8_dec(&p) : 0; }
static Value substr_chars(Value s, int64_t from, int64_t to) { /* from 文字目から to 文字目の前まで */
    int64_t n;
    Piece *c = chars_of(s, &n);
    if (from < 0) from = 0;
    if (to > n) to = n;
    Value r;
    if (from >= to) r = vstr("");
    else r = vstr_n(c[from].p, c[to - 1].p + c[to - 1].n - c[from].p);
    free(c);
    return r;
}
static int is_ws(uint32_t c) { return c == ' ' || c == '\t' || c == 0x3000 || c == 0xA0; }
static int is_nl(uint32_t c) { return c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029 || c == 0x85; }
static int in_set(uint32_t c, Value set) {
    if (set.t == V_STR && set.ch == 2) {
        const char *n = vs(set);
        if (IS(n, "whitespaces")) return is_ws(c);
        if (IS(n, "newlines")) return is_nl(c);
        if (IS(n, "whitespacesAndNewlines")) return is_ws(c) || is_nl(c);
        if (IS(n, "punctuationCharacters")) return c < 128 && ispunct((int) c);
        if (IS(n, "decimalDigits")) return c >= '0' && c <= '9';
        if (IS(n, "letters")) return c < 128 ? isalpha((int) c) : c > 0xBF;
        if (IS(n, "alphanumerics")) return c < 128 ? isalnum((int) c) : c > 0xBF;
        if (IS(n, "uppercaseLetters")) return c < 128 && isupper((int) c);
        if (IS(n, "lowercaseLetters")) return c < 128 && islower((int) c);
        return 0;
    }
    const char *p = vs(set);
    while (*p) if (utf8_dec(&p) == c) return 1;
    return 0;
}
static char *case_map(const char *s, int up) {
    size_t n = strlen(s);
    char *r = xmalloc(n * 2 + 1), *o = r;
    const char *p = s;
    while (*p) {
        uint32_t c = utf8_dec(&p);
        if (c < 128) c = (uint32_t) (up ? toupper((int) c) : tolower((int) c));
        else if (up && c >= 0xE0 && c <= 0xFE && c != 0xF7) c -= 32;
        else if (!up && c >= 0xC0 && c <= 0xDE && c != 0xD7) c += 32;
        else if (up && c >= 0xFF41 && c <= 0xFF5A) c -= 32; /* 全角 */
        else if (!up && c >= 0xFF21 && c <= 0xFF3A) c += 32;
        o += utf8_enc(c, o);
    }
    *o = 0;
    return r;
}
static Value str_concat_arr(Arr *a, const char *sep) {
    size_t cap = 64, len = 0, sl = strlen(sep);
    char *b = xmalloc(cap);
    for (int64_t i = 0; i < a->n; i++) {
        char *d = a->v[i].t == V_STR ? NULL : vdesc(a->v[i], 0);
        const char *p = d ? d : vs(a->v[i]);
        size_t k = d ? strlen(d) : (size_t) vslen(a->v[i]);
        size_t need = len + k + sl + 1;
        if (need > cap) { cap = need * 2; b = xrealloc(b, cap); }
        if (i) { memcpy(b + len, sep, sl); len += sl; }
        memcpy(b + len, p, k);
        len += k;
        free(d);
    }
    b[len] = 0;
    return vstr_take(b, (int64_t) len);
}
static const char *find_sub(const char *h, int64_t hn, const char *nd, int64_t nn) {
    if (nn == 0) return h;
    for (int64_t i = 0; i + nn <= hn; i++) if (memcmp(h + i, nd, (size_t) nn) == 0) return h + i;
    return NULL;
}
static int64_t byte_to_char(Value s, const char *at) {
    int64_t n = 0;
    const char *p = vs(s), *end = p + vslen(s);
    while (p < end && p < at) { p = gnext(p, end); n++; }
    return n;
}

/* ---------------------------------------------------------------- 並べかえ */

static Value g_cmpf;
static int g_cmp_line, g_cmp_desc;
static int lessv(Value a, Value b) {
    if (g_cmpf.t == V_FUNC) return btrue(call2(g_cmpf, a, b, g_cmp_line), g_cmp_line);
    int r = vcmp(a, b, g_cmp_line);
    return g_cmp_desc ? r > 0 : r < 0;
}
static void msort(Value *v, Value *tmp, int64_t n) {
    if (n < 2) return;
    if (n <= 8) { /* 少ないときは挿入 */
        for (int64_t i = 1; i < n; i++) {
            Value x = v[i];
            int64_t j = i;
            while (j > 0 && lessv(x, v[j - 1])) { v[j] = v[j - 1]; j--; }
            v[j] = x;
        }
        return;
    }
    int64_t m = n / 2;
    msort(v, tmp, m);
    msort(v + m, tmp, n - m);
    int64_t i = 0, j = m, k = 0;
    while (i < m && j < n) tmp[k++] = lessv(v[j], v[i]) ? v[j++] : v[i++];
    while (i < m) tmp[k++] = v[i++];
    while (j < n) tmp[k++] = v[j++];
    memcpy(v, tmp, sizeof(Value) * (size_t) n);
}
static void sort_arr(Arr *a, Value f, int desc, int line) {
    Value sf = g_cmpf;
    int sl = g_cmp_line, sd = g_cmp_desc;
    g_cmpf = f;
    g_cmp_line = line;
    g_cmp_desc = desc;
    Value *tmp = xmalloc(sizeof(Value) * (size_t) (a->n + 1));
    msort(a->v, tmp, a->n);
    free(tmp);
    g_cmpf = sf;
    g_cmp_line = sl;
    g_cmp_desc = sd;
}
static Value copy_arr(Arr *a) {
    Arr *b = arr_new(a->n);
    for (int64_t i = 0; i < a->n; i++) b->v[i] = vref(a->v[i]);
    b->n = a->n;
    return varr(b);
}

/* ---------------------------------------------------------------- 並び (配列にして使う) */

Value seq_to_array(Value v, int line) {
    switch (v.t) {
        case V_ARR: return v;
        case V_STR: { Value r = str_chars(v); vdrop(v); return r; }
        case V_SET: {
            Dict *d = (Dict *) v.o;
            Arr *a = arr_new(d->n);
            for (int64_t i = 0; i < d->n; i++) arr_push(a, vref(d->k[i]));
            vdrop(v);
            return varr(a);
        }
        case V_DICT: {
            Dict *d = (Dict *) v.o;
            static const char *kv[2];
            if (!kv[0]) { kv[0] = intern("key"); kv[1] = intern("value"); }
            Arr *a = arr_new(d->n);
            for (int64_t i = 0; i < d->n; i++) {
                Tuple *t = tuple_new(2);
                t->labels = kv;
                t->v[0] = vref(d->k[i]);
                t->v[1] = vref(d->v[i]);
                arr_push(a, vtuple(t));
            }
            vdrop(v);
            return varr(a);
        }
        case V_RANGE: {
            Range *r = (Range *) v.o;
            if (!r->has_lo || !r->has_hi) fatal(line, "終わりのない範囲は配列にできません");
            if (r->lo.t != V_INT || r->hi.t != V_INT) fatal(line, "Int の範囲だけ数えられます");
            int64_t lo = r->lo.i, hi = r->hi.i - (r->closed ? 0 : 1);
            if (hi - lo > 100000000) fatal(line, "範囲が大きすぎます");
            Arr *a = arr_new(hi >= lo ? hi - lo + 1 : 0);
            for (int64_t i = lo; i <= hi; i++) arr_push(a, vint(i));
            vdrop(v);
            return varr(a);
        }
        case V_NIL: fatal(line, "nil は繰り返せません");
        default: fatal(line, "%s は繰り返せません", type_name_of(v));
    }
}

/* 配列のメソッド (文字列・範囲・辞書・集合からも使う)。a は借りる */
static int seq_method(Arr *a, Value orig, const char *name, int argc, Value *argv, const char **labels, Value *out, int line) {
    int64_t n = a->n;
    Value f = argc > 0 ? argv[argc - 1] : NILV;
    if (IS(name, "map")) {
        need_args(argc, 1, line, "map");
        Arr *r = arr_new(n);
        for (int64_t i = 0; i < n; i++) arr_push(r, call1(f, a->v[i], line));
        *out = varr(r);
        return 1;
    }
    if (IS(name, "compactMap")) {
        Arr *r = arr_new(n);
        for (int64_t i = 0; i < n; i++) { Value x = call1(f, a->v[i], line); if (x.t != V_NIL) { x.opt = 0; arr_push(r, x); } }
        *out = varr(r);
        return 1;
    }
    if (IS(name, "flatMap")) {
        Arr *r = arr_new(n);
        for (int64_t i = 0; i < n; i++) {
            Value x = call1(f, a->v[i], line);
            if (x.t == V_NIL) continue;
            if (x.t == V_ARR || x.t == V_STR || x.t == V_SET || x.t == V_RANGE) {
                Value xa = seq_to_array(x, line);
                Arr *xx = (Arr *) xa.o;
                for (int64_t k = 0; k < xx->n; k++) arr_push(r, vref(xx->v[k]));
                vdrop(xa);
            } else arr_push(r, x);
        }
        *out = varr(r);
        return 1;
    }
    if (IS(name, "filter")) {
        Arr *r = arr_new(n);
        for (int64_t i = 0; i < n; i++) if (btrue(call1(f, a->v[i], line), line)) arr_push(r, vref(a->v[i]));
        *out = varr(r);
        return 1;
    }
    if (IS(name, "forEach")) {
        for (int64_t i = 0; i < n; i++) vdrop(call1(f, a->v[i], line));
        *out = NILV;
        return 1;
    }
    if (IS(name, "reduce")) {
        need_args(argc, 2, line, "reduce");
        if (LB(0, "into")) {
            Value acc = vref(argv[0]);
            for (int64_t i = 0; i < n; i++) call_inout0(f, &acc, a->v[i], line);
            *out = acc;
            return 1;
        }
        Value acc = vref(argv[0]);
        for (int64_t i = 0; i < n; i++) { Value nx = call2(f, acc, a->v[i], line); vdrop(acc); acc = nx; }
        *out = acc;
        return 1;
    }
    if (IS(name, "contains")) {
        need_args(argc, 1, line, "contains");
        int where = LB(0, "where") || (argv[0].t == V_FUNC && !L(0));
        for (int64_t i = 0; i < n; i++)
            if (where ? btrue(call1(f, a->v[i], line), line) : veq(a->v[i], argv[0])) { *out = vbool(1); return 1; }
        *out = vbool(0);
        return 1;
    }
    if (IS(name, "allSatisfy")) {
        for (int64_t i = 0; i < n; i++) if (!btrue(call1(f, a->v[i], line), line)) { *out = vbool(0); return 1; }
        *out = vbool(1);
        return 1;
    }
    if (IS(name, "first") || IS(name, "last")) {
        int last = name[0] == 'l';
        for (int64_t k = 0; k < n; k++) {
            int64_t i = last ? n - 1 - k : k;
            if (btrue(call1(f, a->v[i], line), line)) { *out = opt(vref(a->v[i])); return 1; }
        }
        *out = NILV;
        return 1;
    }
    if (IS(name, "firstIndex") || IS(name, "lastIndex") || IS(name, "index")) {
        int last = name[0] == 'l';
        int where = LB(0, "where");
        for (int64_t k = 0; k < n; k++) {
            int64_t i = last ? n - 1 - k : k;
            if (where ? btrue(call1(f, a->v[i], line), line) : veq(a->v[i], argv[0])) { *out = opt(vint(i)); return 1; }
        }
        *out = NILV;
        return 1;
    }
    if (IS(name, "count")) { /* count(where:) */
        int64_t c = 0;
        for (int64_t i = 0; i < n; i++) if (btrue(call1(f, a->v[i], line), line)) c++;
        *out = vint(c);
        return 1;
    }
    if (IS(name, "sorted")) {
        Value r = copy_arr(a);
        sort_arr((Arr *) r.o, argc ? f : NILV, 0, line);
        *out = r;
        return 1;
    }
    if (IS(name, "min") || IS(name, "max")) {
        if (!n) { *out = NILV; return 1; }
        int mx = name[1] == 'a';
        Value best = a->v[0];
        for (int64_t i = 1; i < n; i++) {
            int less;
            if (argc) less = mx ? btrue(call2(f, best, a->v[i], line), line) : btrue(call2(f, a->v[i], best, line), line);
            else less = mx ? vcmp(a->v[i], best, line) > 0 : vcmp(a->v[i], best, line) < 0;
            if (less) best = a->v[i];
        }
        *out = opt(vref(best));
        return 1;
    }
    if (IS(name, "enumerated")) {
        static const char *oe[2];
        if (!oe[0]) { oe[0] = intern("offset"); oe[1] = intern("element"); }
        Arr *r = arr_new(n);
        for (int64_t i = 0; i < n; i++) {
            Tuple *t = tuple_new(2);
            t->labels = oe;
            t->v[0] = vint(i);
            t->v[1] = vref(a->v[i]);
            arr_push(r, vtuple(t));
        }
        *out = varr(r);
        return 1;
    }
    if (IS(name, "reversed")) {
        Arr *r = arr_new(n);
        for (int64_t i = n - 1; i >= 0; i--) arr_push(r, vref(a->v[i]));
        *out = varr(r);
        return 1;
    }
    if (IS(name, "joined")) {
        const char *sep = argc ? vs(argv[0]) : "";
        int all_seq = n > 0;
        for (int64_t i = 0; i < n; i++) if (a->v[i].t != V_ARR) all_seq = 0;
        if (all_seq) {
            Arr *r = arr_new(n);
            for (int64_t i = 0; i < n; i++) {
                Arr *x = (Arr *) a->v[i].o;
                if (i && argc && argv[0].t == V_ARR) { Arr *s = (Arr *) argv[0].o; for (int64_t k = 0; k < s->n; k++) arr_push(r, vref(s->v[k])); }
                for (int64_t k = 0; k < x->n; k++) arr_push(r, vref(x->v[k]));
            }
            *out = varr(r);
            return 1;
        }
        *out = str_concat_arr(a, sep);
        return 1;
    }
    if (IS(name, "prefix") || IS(name, "suffix") || IS(name, "dropFirst") || IS(name, "dropLast")) {
        if (argc && LB(0, "while")) {
            int64_t k = 0;
            while (k < n && btrue(call1(f, a->v[k], line), line)) k++;
            Arr *r = arr_new(k);
            for (int64_t i = 0; i < k; i++) arr_push(r, vref(a->v[i]));
            *out = varr(r);
            return 1;
        }
        int64_t k = argc ? need_int(argv[0], line, name) : 1;
        if (k < 0) fatal(line, "%s に負の数は使えません", name);
        int64_t lo = 0, hi = n;
        if (IS(name, "prefix")) hi = k < n ? k : n;
        else if (IS(name, "suffix")) lo = k < n ? n - k : 0;
        else if (IS(name, "dropFirst")) lo = k < n ? k : n;
        else hi = k < n ? n - k : 0;
        Arr *r = arr_new(hi - lo);
        for (int64_t i = lo; i < hi; i++) arr_push(r, vref(a->v[i]));
        *out = varr(r);
        return 1;
    }
    if (IS(name, "drop")) { /* drop(while:) */
        int64_t k = 0;
        while (k < n && btrue(call1(f, a->v[k], line), line)) k++;
        Arr *r = arr_new(n - k);
        for (int64_t i = k; i < n; i++) arr_push(r, vref(a->v[i]));
        *out = varr(r);
        return 1;
    }
    if (IS(name, "shuffled")) {
        Value r = copy_arr(a);
        Arr *x = (Arr *) r.o;
        for (int64_t i = x->n - 1; i > 0; i--) { int64_t j = rnd_range(0, i); Value t = x->v[i]; x->v[i] = x->v[j]; x->v[j] = t; }
        *out = r;
        return 1;
    }
    if (IS(name, "randomElement")) {
        *out = n ? opt(vref(a->v[rnd_range(0, n - 1)])) : NILV;
        return 1;
    }
    if (IS(name, "starts")) {
        Value p = seq_to_array(vref(argv[0]), line);
        Arr *pa = (Arr *) p.o;
        int ok = pa->n <= n;
        for (int64_t i = 0; ok && i < pa->n; i++) ok = veq(a->v[i], pa->v[i]);
        vdrop(p);
        *out = vbool(ok);
        return 1;
    }
    if (IS(name, "elementsEqual")) {
        Value p = seq_to_array(vref(argv[0]), line);
        Arr *pa = (Arr *) p.o;
        int ok = pa->n == n;
        for (int64_t i = 0; ok && i < n; i++) ok = veq(a->v[i], pa->v[i]);
        vdrop(p);
        *out = vbool(ok);
        return 1;
    }
    if (IS(name, "split")) {
        Arr *r = arr_new(4), *cur = arr_new(4);
        int where = LB(0, "whereSeparator");
        for (int64_t i = 0; i < n; i++) {
            int sep = where ? btrue(call1(argv[0], a->v[i], line), line) : veq(a->v[i], argv[0]);
            if (sep) { if (cur->n) { arr_push(r, varr(cur)); cur = arr_new(4); } }
            else arr_push(cur, vref(a->v[i]));
        }
        if (cur->n) arr_push(r, varr(cur));
        else vdrop(varr(cur));
        *out = varr(r);
        return 1;
    }
    if (IS(name, "lazy")) { *out = copy_arr(a); return 1; }
    (void) orig;
    return 0;
}

/* ---------------------------------------------------------------- 形をそろえた書き出し (String(format:)) */

static Value format_str(const char *fmt, int argc, Value *argv, int line) {
    size_t cap = 64, len = 0;
    char *b = xmalloc(cap);
    int ai = 0;
    for (const char *p = fmt; *p;) {
        char piece[512];
        size_t pn;
        if (*p != '%') {
            const char *q = p;
            while (*q && *q != '%') q++;
            pn = (size_t) (q - p);
            if (len + pn + 1 > cap) { cap = (len + pn + 1) * 2; b = xrealloc(b, cap); }
            memcpy(b + len, p, pn);
            len += pn;
            p = q;
            continue;
        }
        const char *st = p++;
        if (*p == '%') { p++; snprintf(piece, sizeof(piece), "%%"); goto put; }
        while (*p && strchr("-+ #0'", *p)) p++;
        while (*p && (isdigit((unsigned char) *p) || *p == '.' || *p == '*')) p++;
        while (*p == 'l' || *p == 'h' || *p == 'q' || *p == 'z' || *p == 'j' || *p == 't') p++;
        {
            char spec[32];
            char conv = *p ? *p++ : 'd';
            size_t sl = 0;
            for (const char *q = st; q < p - 1 && sl < 20; q++) if (*q != 'l' && *q != 'h' && *q != 'q' && *q != 'z' && *q != 'j' && *q != 't' && *q != '\'') spec[sl++] = *q;
            Value v = ai < argc ? argv[ai++] : vint(0);
            switch (conv) {
                case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c':
                    spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = conv == 'u' ? 'u' : conv == 'c' ? 'c' : conv; spec[sl] = 0;
                    if (conv == 'c') { spec[sl - 3] = 'c'; spec[sl - 2] = 0; snprintf(piece, sizeof(piece), spec, (int) need_num(v, line)); }
                    else snprintf(piece, sizeof(piece), spec, (long long) (v.t == V_DBL ? (long long) v.d : need_int(v, line, "%d")));
                    break;
                case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a':
                    spec[sl++] = conv; spec[sl] = 0;
                    snprintf(piece, sizeof(piece), spec, need_num(v, line));
                    break;
                case 's': case '@': {
                    spec[sl++] = 's'; spec[sl] = 0;
                    char *d = vdesc(v, 0);
                    snprintf(piece, sizeof(piece), spec, d);
                    free(d);
                    break;
                }
                default: snprintf(piece, sizeof(piece), "%c", conv);
            }
        }
    put:
        pn = strlen(piece);
        if (len + pn + 1 > cap) { cap = (len + pn + 1) * 2; b = xrealloc(b, cap); }
        memcpy(b + len, piece, pn);
        len += pn;
    }
    b[len] = 0;
    return vstr_take(b, (int64_t) len);
}

/* ---------------------------------------------------------------- 組み込みの関数 */

static void out_str(const char *s, size_t n) { fwrite(s, 1, n, stdout); }

static Value f_print(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) line;
    const char *sep = " ", *term = "\n";
    int n = 0;
    for (int i = 0; i < argc; i++) {
        if (LB(i, "separator")) sep = vs(argv[i]);
        if (LB(i, "terminator")) term = vs(argv[i]);
    }
    for (int i = 0; i < argc; i++) {
        if (LB(i, "separator") || LB(i, "terminator")) continue;
        if (LB(i, "to")) continue;
        if (n++) out_str(sep, strlen(sep));
        if (argv[i].t == V_STR) out_str(vs(argv[i]), (size_t) vslen(argv[i]));
        else { char *d = vdesc(argv[i], 0); out_str(d, strlen(d)); free(d); }
    }
    out_str(term, strlen(term));
    if (strchr(term, '\n') == NULL || isatty(1)) fflush(stdout);
    return NILV;
}
static Value f_debugPrint(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) line;
    const char *sep = " ", *term = "\n";
    int n = 0;
    for (int i = 0; i < argc; i++) {
        if (LB(i, "separator")) sep = vs(argv[i]);
        if (LB(i, "terminator")) term = vs(argv[i]);
    }
    for (int i = 0; i < argc; i++) {
        if (LB(i, "separator") || LB(i, "terminator")) continue;
        if (n++) out_str(sep, strlen(sep));
        char *d = vdesc(argv[i], 1);
        out_str(d, strlen(d));
        free(d);
    }
    out_str(term, strlen(term));
    return NILV;
}
static Value f_readLine(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels; (void) line;
    int strip = !(argc && argv[0].t == V_BOOL && !argv[0].i);
    fflush(stdout);
    size_t cap = 128, len = 0;
    char *b = xmalloc(cap);
    int c;
    while ((c = getchar()) != EOF) {
        if (len + 2 > cap) { cap *= 2; b = xrealloc(b, cap); }
        b[len++] = (char) c;
        if (c == '\n') break;
    }
    if (len == 0 && c == EOF) { free(b); return NILV; }
    if (strip && len && b[len - 1] == '\n') { len--; if (len && b[len - 1] == '\r') len--; }
    b[len] = 0;
    return opt(vstr_take(b, (int64_t) len));
}
static Value minmax(int argc, Value *argv, int mx, int line) {
    if (argc == 0) fatal(line, "%s に引数が要ります", mx ? "max" : "min");
    Value best = argv[0];
    for (int i = 1; i < argc; i++) {
        int r = vcmp(argv[i], best, line);
        if (mx ? r > 0 : r < 0) best = argv[i];
    }
    if (best.t == V_INT) for (int i = 0; i < argc; i++) if (argv[i].t == V_DBL) return vdbl((double) best.i);
    return vref(best);
}
static Value f_min(Value self, int argc, Value *argv, const char **labels, int line) { (void) self; (void) labels; return minmax(argc, argv, 0, line); }
static Value f_max(Value self, int argc, Value *argv, const char **labels, int line) { (void) self; (void) labels; return minmax(argc, argv, 1, line); }
static Value f_abs(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    need_args(argc, 1, line, "abs");
    if (argv[0].t == V_INT) { if (argv[0].i == INT64_MIN) fatal(line, "abs があふれました"); return vint(argv[0].i < 0 ? -argv[0].i : argv[0].i); }
    return vdbl(fabs(need_num(argv[0], line)));
}
static Value f_stride(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self;
    if (argc != 3) fatal(line, "stride(from:to:by:) か stride(from:through:by:) の形で書きます");
    int through = LB(1, "through");
    int allint = argv[0].t == V_INT && argv[1].t == V_INT && argv[2].t == V_INT;
    Arr *a = arr_new(16);
    if (allint) {
        int64_t from = argv[0].i, to = argv[1].i, by = argv[2].i;
        if (by == 0) fatal(line, "stride の by に 0 は使えません");
        for (int64_t i = from; by > 0 ? (through ? i <= to : i < to) : (through ? i >= to : i > to); i += by) {
            arr_push(a, vint(i));
            if (a->n > 100000000) fatal(line, "stride が大きすぎます");
        }
    } else {
        double from = need_num(argv[0], line), to = need_num(argv[1], line), by = need_num(argv[2], line);
        if (by == 0) fatal(line, "stride の by に 0 は使えません");
        for (int64_t k = 0;; k++) {
            double x = from + by * (double) k;
            if (by > 0 ? (through ? x > to + 1e-12 : x >= to) : (through ? x < to - 1e-12 : x <= to)) break;
            arr_push(a, vdbl(x));
            if (a->n > 100000000) fatal(line, "stride が大きすぎます");
        }
    }
    return varr(a);
}
static Value f_zip(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    need_args(argc, 2, line, "zip");
    Value x = seq_to_array(vref(argv[0]), line), y = seq_to_array(vref(argv[1]), line);
    Arr *a = (Arr *) x.o, *b = (Arr *) y.o;
    int64_t n = a->n < b->n ? a->n : b->n;
    Arr *r = arr_new(n);
    for (int64_t i = 0; i < n; i++) {
        Tuple *t = tuple_new(2);
        t->v[0] = vref(a->v[i]);
        t->v[1] = vref(b->v[i]);
        arr_push(r, vtuple(t));
    }
    vdrop(x);
    vdrop(y);
    return varr(r);
}
#define MATH1(nm, fn) static Value f_##nm(Value self, int argc, Value *argv, const char **labels, int line) { (void) self; (void) labels; need_args(argc, 1, line, #nm); return vdbl(fn(need_num(argv[0], line))); }
MATH1(sqrt, sqrt) MATH1(sin, sin) MATH1(cos, cos) MATH1(tan, tan) MATH1(asin, asin) MATH1(acos, acos) MATH1(atan, atan)
MATH1(exp, exp) MATH1(log, log) MATH1(log2, log2) MATH1(log10, log10) MATH1(floor, floor) MATH1(ceil, ceil)
MATH1(round, round) MATH1(trunc, trunc) MATH1(fabs, fabs) MATH1(cbrt, cbrt) MATH1(sinh, sinh) MATH1(cosh, cosh) MATH1(tanh, tanh)
MATH1(exp2, exp2) MATH1(log1p, log1p) MATH1(expm1, expm1)
#define MATH2(nm, fn) static Value f_##nm(Value self, int argc, Value *argv, const char **labels, int line) { (void) self; (void) labels; need_args(argc, 2, line, #nm); return vdbl(fn(need_num(argv[0], line), need_num(argv[1], line))); }
MATH2(pow, pow) MATH2(atan2, atan2) MATH2(hypot, hypot) MATH2(fmod, fmod) MATH2(fmin, fmin) MATH2(fmax, fmax) MATH2(remainder, remainder)

static Value f_type(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    need_args(argc, 1, line, "type(of:)");
    Type *t = builtin_type_of(argv[0]);
    if (t) return vtype(t);
    return vstr(type_name_of(argv[0]));
}
static Value f_fatalError(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    fatal(line, "fatalError: %s", argc ? vs(argv[0]) : "");
}
static Value f_precondition(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    if (argc && argv[0].t == V_BOOL && !argv[0].i) fatal(line, "条件が成り立ちません (precondition/assert)%s%s", argc > 1 ? ": " : "", argc > 1 ? vs(argv[1]) : "");
    return NILV;
}
static Value f_failure(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    fatal(line, "失敗 (assertionFailure/preconditionFailure)%s%s", argc ? ": " : "", argc ? vs(argv[0]) : "");
}
static Value f_sleep(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    fflush(stdout);
    if (argc) sleep((unsigned) need_num(argv[0], line));
    return vint(0);
}
static Value f_usleep(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    fflush(stdout);
    if (argc) usleep((useconds_t) need_num(argv[0], line));
    return vint(0);
}
static Value f_exit(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    fflush(stdout);
    exit(argc ? (int) need_int(argv[0], line, "exit") : 0);
}
static Value f_swap(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) argc; (void) argv; (void) labels;
    fatal(line, "swap は swap(&a, &b) の形で書きます");
}
static Value f_repeatElement(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    need_args(argc, 2, line, "repeatElement");
    int64_t n = need_int(argv[1], line, "count");
    Arr *a = arr_new(n);
    for (int64_t i = 0; i < n; i++) arr_push(a, vref(argv[0]));
    return varr(a);
}
static Value f_scalar(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    need_args(argc, 1, line, "UnicodeScalar");
    if (argv[0].t == V_STR) return vref(argv[0]);
    int64_t c = need_int(argv[0], line, "UnicodeScalar");
    if (c < 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) return NILV;
    return opt(vchar_cp((uint32_t) c));
}
static Value f_arc4random_uniform(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    need_args(argc, 1, line, "arc4random_uniform");
    int64_t n = need_int(argv[0], line, "arc4random_uniform");
    return vint(n <= 0 ? 0 : rnd_range(0, n - 1));
}
static Value f_arc4random(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) argc; (void) argv; (void) labels; (void) line;
    return vint((int64_t) (rnd() & 0xFFFFFFFFu));
}
static Value f_ident(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) labels;
    need_args(argc, 1, line, "numericCast");
    return vref(argv[0]);
}

static void def_nat(Env *g, const char *name, NatFn fn) {
    Func *f = xmalloc(sizeof(Func));
    f->h.rc = 1;
    f->h.t = V_FUNC;
    f->nat = fn;
    f->name = intern(name);
    env_def(g, intern(name), vobj(V_FUNC, f), 0);
}

void lib_init(Env *g) {
    def_nat(g, "print", f_print);
    def_nat(g, "debugPrint", f_debugPrint);
    def_nat(g, "dump", f_debugPrint);
    def_nat(g, "readLine", f_readLine);
    def_nat(g, "min", f_min);
    def_nat(g, "max", f_max);
    def_nat(g, "abs", f_abs);
    def_nat(g, "stride", f_stride);
    def_nat(g, "zip", f_zip);
    def_nat(g, "sqrt", f_sqrt); def_nat(g, "sin", f_sin); def_nat(g, "cos", f_cos); def_nat(g, "tan", f_tan);
    def_nat(g, "asin", f_asin); def_nat(g, "acos", f_acos); def_nat(g, "atan", f_atan); def_nat(g, "exp", f_exp);
    def_nat(g, "log", f_log); def_nat(g, "log2", f_log2); def_nat(g, "log10", f_log10); def_nat(g, "floor", f_floor);
    def_nat(g, "ceil", f_ceil); def_nat(g, "round", f_round); def_nat(g, "trunc", f_trunc); def_nat(g, "fabs", f_fabs);
    def_nat(g, "cbrt", f_cbrt); def_nat(g, "sinh", f_sinh); def_nat(g, "cosh", f_cosh); def_nat(g, "tanh", f_tanh);
    def_nat(g, "exp2", f_exp2); def_nat(g, "log1p", f_log1p); def_nat(g, "expm1", f_expm1);
    def_nat(g, "pow", f_pow); def_nat(g, "atan2", f_atan2); def_nat(g, "hypot", f_hypot); def_nat(g, "fmod", f_fmod);
    def_nat(g, "fmin", f_fmin); def_nat(g, "fmax", f_fmax); def_nat(g, "remainder", f_remainder);
    def_nat(g, "type", f_type);
    def_nat(g, "fatalError", f_fatalError);
    def_nat(g, "precondition", f_precondition);
    def_nat(g, "assert", f_precondition);
    def_nat(g, "assertionFailure", f_failure);
    def_nat(g, "preconditionFailure", f_failure);
    def_nat(g, "sleep", f_sleep);
    def_nat(g, "usleep", f_usleep);
    def_nat(g, "exit", f_exit);
    def_nat(g, "swap", f_swap);
    def_nat(g, "repeatElement", f_repeatElement);
    def_nat(g, "UnicodeScalar", f_scalar);
    def_nat(g, "arc4random_uniform", f_arc4random_uniform);
    def_nat(g, "arc4random", f_arc4random);
    def_nat(g, "numericCast", f_ident);
    env_def(g, intern("M_PI"), vdbl(M_PI), 1);
}

/* ---------------------------------------------------------------- 性質 (かっこなし) */

static int char_prop(Value v, const char *name, Value *out) {
    uint32_t c = first_cp(v);
    int ascii = c < 128;
    if (IS(name, "isLetter")) { *out = vbool(ascii ? isalpha((int) c) : (c >= 0xC0 && !(c >= 0x3000 && c <= 0x303F) && !(c >= 0xFF00 && c <= 0xFF0F) && !(c >= 0x2000 && c <= 0x2BFF))); return 1; }
    if (IS(name, "isNumber")) { *out = vbool((c >= '0' && c <= '9') || (c >= 0xFF10 && c <= 0xFF19)); return 1; }
    if (IS(name, "isWholeNumber")) { *out = vbool((c >= '0' && c <= '9') || (c >= 0xFF10 && c <= 0xFF19)); return 1; }
    if (IS(name, "wholeNumberValue")) {
        if (c >= '0' && c <= '9') *out = opt(vint(c - '0'));
        else if (c >= 0xFF10 && c <= 0xFF19) *out = opt(vint(c - 0xFF10));
        else *out = NILV;
        return 1;
    }
    if (IS(name, "isHexDigit")) { *out = vbool(ascii && isxdigit((int) c)); return 1; }
    if (IS(name, "hexDigitValue")) {
        if (ascii && isxdigit((int) c)) *out = opt(vint(isdigit((int) c) ? c - '0' : tolower((int) c) - 'a' + 10));
        else *out = NILV;
        return 1;
    }
    if (IS(name, "isUppercase")) { *out = vbool(ascii ? isupper((int) c) : (c >= 0xC0 && c <= 0xDE) || (c >= 0xFF21 && c <= 0xFF3A)); return 1; }
    if (IS(name, "isLowercase")) { *out = vbool(ascii ? islower((int) c) : (c >= 0xDF && c <= 0xFF) || (c >= 0xFF41 && c <= 0xFF5A)); return 1; }
    if (IS(name, "isCased")) { *out = vbool(ascii && isalpha((int) c)); return 1; }
    if (IS(name, "isWhitespace")) { *out = vbool(is_ws(c) || is_nl(c)); return 1; }
    if (IS(name, "isNewline")) { *out = vbool(is_nl(c)); return 1; }
    if (IS(name, "isPunctuation")) { *out = vbool((ascii && ispunct((int) c) && !strchr("$+<=>^`|~", (int) c)) || (c >= 0x3000 && c <= 0x303F)); return 1; }
    if (IS(name, "isSymbol")) { *out = vbool(ascii && strchr("$+<=>^`|~", (int) c) && c); return 1; }
    if (IS(name, "isMathSymbol")) { *out = vbool(ascii && strchr("+<=>|~", (int) c) && c); return 1; }
    if (IS(name, "isASCII")) { *out = vbool(ascii && vslen(v) == 1); return 1; }
    if (IS(name, "asciiValue")) { *out = ascii && vslen(v) == 1 ? opt(vint(c)) : NILV; return 1; }
    if (IS(name, "value")) { *out = vint(c); return 1; }
    if (IS(name, "properties")) { *out = vref(v); return 1; }
    if (IS(name, "isEmoji") || IS(name, "isEmojiPresentation")) { *out = vbool(c >= 0x1F300); return 1; }
    return 0;
}

int lib_member(Value recv, const char *name, Value *out, int line) {
    switch (recv.t) {
        case V_INT: {
            int64_t x = recv.i;
            if (IS(name, "description")) { char b[32]; snprintf(b, sizeof(b), "%lld", (long long) x); *out = vstr(b); return 1; }
            if (IS(name, "magnitude")) { *out = vint(x < 0 ? -x : x); return 1; }
            if (IS(name, "bitWidth")) { *out = vint(64); return 1; }
            if (IS(name, "nonzeroBitCount")) { *out = vint(__builtin_popcountll((unsigned long long) x)); return 1; }
            if (IS(name, "leadingZeroBitCount")) { *out = vint(x ? __builtin_clzll((unsigned long long) x) : 64); return 1; }
            if (IS(name, "trailingZeroBitCount")) { *out = vint(x ? __builtin_ctzll((unsigned long long) x) : 64); return 1; }
            if (IS(name, "isZero")) { *out = vbool(x == 0); return 1; }
            if (IS(name, "hashValue")) { *out = vint((int64_t) vhash(recv)); return 1; }
            return 0;
        }
        case V_DBL: {
            double d = recv.d;
            if (IS(name, "description")) { *out = tostr(fmt_double(d)); return 1; }
            if (IS(name, "isNaN")) { *out = vbool(isnan(d)); return 1; }
            if (IS(name, "isInfinite")) { *out = vbool(isinf(d)); return 1; }
            if (IS(name, "isFinite")) { *out = vbool(isfinite(d)); return 1; }
            if (IS(name, "isZero")) { *out = vbool(d == 0); return 1; }
            if (IS(name, "magnitude")) { *out = vdbl(fabs(d)); return 1; }
            if (IS(name, "sign")) { *out = vint(signbit(d) ? 1 : 0); return 1; }
            if (IS(name, "ulp")) { *out = vdbl(nextafter(fabs(d), INFINITY) - fabs(d)); return 1; }
            return 0;
        }
        case V_BOOL:
            if (IS(name, "description")) { *out = vstr(recv.i ? "true" : "false"); return 1; }
            return 0;
        case V_STR: {
            if (recv.ch == 1 && char_prop(recv, name, out)) return 1;
            Str *s = (Str *) recv.o;
            if (IS(name, "count")) { *out = vint(str_count(s)); return 1; }
            if (IS(name, "isEmpty")) { *out = vbool(s->len == 0); return 1; }
            if (IS(name, "description") || IS(name, "debugDescription")) { *out = IS(name, "description") ? vstr_n(s->s, s->len) : tostr(vdesc(recv, 1)); return 1; }
            if (IS(name, "first") || IS(name, "last")) {
                if (!s->len) { *out = NILV; return 1; }
                int64_t n;
                Piece *c = chars_of(recv, &n);
                Piece pc = name[0] == 'f' ? c[0] : c[n - 1];
                *out = opt(vch(pc.p, pc.n));
                free(c);
                return 1;
            }
            if (IS(name, "startIndex")) { *out = vint(0); return 1; }
            if (IS(name, "endIndex")) { *out = vint(str_count(s)); return 1; }
            if (IS(name, "indices")) { Range *r = range_new(); r->lo = vint(0); r->hi = vint(str_count(s)); r->has_lo = r->has_hi = 1; *out = vobj(V_RANGE, r); return 1; }
            if (IS(name, "utf8")) {
                Arr *a = arr_new(s->len);
                for (int64_t i = 0; i < s->len; i++) arr_push(a, vint((uint8_t) s->s[i]));
                *out = varr(a);
                return 1;
            }
            if (IS(name, "utf16")) {
                Arr *a = arr_new(s->len);
                const char *p = s->s, *end = s->s + s->len;
                while (p < end) {
                    uint32_t c = utf8_dec(&p);
                    if (c >= 0x10000) { c -= 0x10000; arr_push(a, vint(0xD800 + (c >> 10))); arr_push(a, vint(0xDC00 + (c & 0x3FF))); }
                    else arr_push(a, vint(c));
                }
                *out = varr(a);
                return 1;
            }
            if (IS(name, "unicodeScalars")) {
                Arr *a = arr_new(s->len);
                const char *p = s->s, *end = s->s + s->len;
                while (p < end) arr_push(a, vchar_cp(utf8_dec(&p)));
                *out = varr(a);
                return 1;
            }
            if (IS(name, "capitalized")) {
                char *r = xstrdup(s->s);
                int start = 1;
                for (char *p = r; *p; p++) {
                    unsigned char c = (unsigned char) *p;
                    if (isalpha(c)) { *p = (char) (start ? toupper(c) : tolower(c)); start = 0; }
                    else if (c < 128) start = !isalnum(c);
                    else start = 0;
                }
                *out = tostr(r);
                return 1;
            }
            if (IS(name, "characters") || IS(name, "lazy")) { *out = vref(recv); return 1; }
            if (IS(name, "hashValue")) { *out = vint((int64_t) vhash(recv)); return 1; }
            if (IS(name, "lines")) { return 0; }
            return 0;
        }
        case V_ARR: {
            Arr *a = (Arr *) recv.o;
            if (IS(name, "count")) { *out = vint(a->n); return 1; }
            if (IS(name, "isEmpty")) { *out = vbool(a->n == 0); return 1; }
            if (IS(name, "first")) { *out = a->n ? opt(vref(a->v[0])) : NILV; return 1; }
            if (IS(name, "last")) { *out = a->n ? opt(vref(a->v[a->n - 1])) : NILV; return 1; }
            if (IS(name, "startIndex")) { *out = vint(0); return 1; }
            if (IS(name, "endIndex")) { *out = vint(a->n); return 1; }
            if (IS(name, "capacity")) { *out = vint(a->cap); return 1; }
            if (IS(name, "indices")) { Range *r = range_new(); r->lo = vint(0); r->hi = vint(a->n); r->has_lo = r->has_hi = 1; *out = vobj(V_RANGE, r); return 1; }
            if (IS(name, "description") || IS(name, "debugDescription")) { *out = tostr(vdesc(recv, 0)); return 1; }
            if (IS(name, "lazy")) { *out = vref(recv); return 1; }
            if (IS(name, "value")) { /* unicodeScalars.first!.value のため */ return 0; }
            return 0;
        }
        case V_DICT: case V_SET: {
            Dict *d = (Dict *) recv.o;
            if (IS(name, "count")) { *out = vint(d->n); return 1; }
            if (IS(name, "isEmpty")) { *out = vbool(d->n == 0); return 1; }
            if (IS(name, "keys") || (recv.t == V_SET && IS(name, "lazy"))) {
                Arr *a = arr_new(d->n);
                for (int64_t i = 0; i < d->n; i++) arr_push(a, vref(d->k[i]));
                *out = varr(a);
                return 1;
            }
            if (IS(name, "values") && recv.t == V_DICT) {
                Arr *a = arr_new(d->n);
                for (int64_t i = 0; i < d->n; i++) arr_push(a, vref(d->v[i]));
                *out = varr(a);
                return 1;
            }
            if (IS(name, "first")) {
                if (!d->n) { *out = NILV; return 1; }
                if (recv.t == V_SET) { *out = opt(vref(d->k[0])); return 1; }
                Value arr = seq_to_array(vref(recv), line);
                *out = opt(vref(((Arr *) arr.o)->v[0]));
                vdrop(arr);
                return 1;
            }
            if (IS(name, "description")) { *out = tostr(vdesc(recv, 0)); return 1; }
            if (IS(name, "lazy")) { *out = vref(recv); return 1; }
            return 0;
        }
        case V_RANGE: {
            Range *r = (Range *) recv.o;
            if (IS(name, "lowerBound")) { *out = vref(r->lo); return 1; }
            if (IS(name, "upperBound")) { *out = vref(r->hi); return 1; }
            if (IS(name, "count") && r->lo.t == V_INT && r->hi.t == V_INT) {
                int64_t c = r->hi.i - r->lo.i + (r->closed ? 1 : 0);
                *out = vint(c < 0 ? 0 : c);
                return 1;
            }
            if (IS(name, "isEmpty")) { *out = vbool(r->closed ? 0 : veq(r->lo, r->hi)); return 1; }
            if (IS(name, "description")) { *out = tostr(vdesc(recv, 0)); return 1; }
            if (IS(name, "first") || IS(name, "last") || IS(name, "lazy") || IS(name, "indices")) {
                Value a = seq_to_array(vref(recv), line);
                Arr *x = (Arr *) a.o;
                if (IS(name, "lazy") || IS(name, "indices")) { *out = a; return 1; }
                *out = x->n ? opt(vref(name[0] == 'f' ? x->v[0] : x->v[x->n - 1])) : NILV;
                vdrop(a);
                return 1;
            }
            return 0;
        }
        case V_FUNC:
            return 0;
        default: return 0;
    }
}

/* ---------------------------------------------------------------- メソッド */

int lib_is_mutating(Value recv, const char *name) {
    static const char *ms[] = {"append", "insert", "remove", "removeFirst", "removeLast", "popLast", "popFirst", "removeAll",
                               "removeSubrange", "sort", "reverse", "shuffle", "swapAt", "toggle", "updateValue", "removeValue",
                               "merge", "formUnion", "formIntersection", "subtract", "formSymmetricDifference", "negate",
                               "replaceSubrange", "removeDuplicates", NULL};
    if (recv.t == V_INST || recv.t == V_ENUM || recv.t == V_TYPE) return 0;
    if (recv.t == V_INT && IS(name, "negate")) return 1;
    if (recv.t == V_INT || recv.t == V_DBL) return 0;
    for (int i = 0; ms[i]; i++) if (IS(ms[i], name)) return 1;
    return 0;
}

static int64_t check_index(int64_t i, int64_t n, int line) {
    if (i < 0 || i >= n) fatal(line, "範囲の外です (添字 %lld・数 %lld)", (long long) i, (long long) n);
    return i;
}
static void range_bounds(Value rv, int64_t n, int64_t *lo, int64_t *hi, int line) {
    Range *r = (Range *) rv.o;
    *lo = r->has_lo ? need_int(r->lo, line, "範囲") : 0;
    *hi = r->has_hi ? need_int(r->hi, line, "範囲") + (r->closed ? 1 : 0) : n;
    if (*lo < 0 || *hi > n || *lo > *hi) fatal(line, "範囲の外です (%lld..<%lld・数 %lld)", (long long) *lo, (long long) *hi, (long long) n);
}

static Value str_split(Value s, Value sep, int omit, int64_t maxsplit, int where_f, int line) {
    int64_t n;
    Piece *c = chars_of(s, &n);
    Arr *r = arr_new(4);
    int64_t start = 0, splits = 0;
    for (int64_t i = 0; i < n; i++) {
        int is_sep;
        if (where_f) { Value ch = vch(c[i].p, c[i].n); is_sep = btrue(call1(sep, ch, line), line); vdrop(ch); }
        else is_sep = (int64_t) c[i].n == vslen(sep) && memcmp(c[i].p, vs(sep), (size_t) c[i].n) == 0;
        if (is_sep && splits < maxsplit) {
            if (!(omit && i == start)) arr_push(r, vstr_n(c[start].p, i > start ? c[i - 1].p + c[i - 1].n - c[start].p : 0));
            start = i + 1;
            splits++;
        }
    }
    if (!(omit && start >= n)) arr_push(r, start < n ? vstr_n(c[start].p, c[n - 1].p + c[n - 1].n - c[start].p) : vstr(""));
    free(c);
    return varr(r);
}

static int string_method(Value *rp, Value recv, const char *name, int argc, Value *argv, const char **labels, Value *out, int line) {
    Str *s = (Str *) recv.o;
    if (IS(name, "subscript")) {
        need_args(argc, 1, line, "[ ]");
        if (argv[0].t == V_RANGE) {
            int64_t lo, hi;
            range_bounds(argv[0], str_count(s), &lo, &hi, line);
            *out = substr_chars(recv, lo, hi);
            return 1;
        }
        int64_t i = need_int(argv[0], line, "文字列の添字");
        int64_t n;
        Piece *c = chars_of(recv, &n);
        check_index(i, n, line);
        *out = vch(c[i].p, c[i].n);
        free(c);
        return 1;
    }
    if (IS(name, "uppercased")) { *out = tostr(case_map(s->s, 1)); if (recv.ch == 1) out->ch = 0; return 1; }
    if (IS(name, "lowercased")) { *out = tostr(case_map(s->s, 0)); return 1; }
    if (IS(name, "hasPrefix") || IS(name, "starts")) {
        int64_t k = vslen(argv[0]);
        *out = vbool(k <= s->len && memcmp(s->s, vs(argv[0]), (size_t) k) == 0);
        return 1;
    }
    if (IS(name, "hasSuffix")) {
        int64_t k = vslen(argv[0]);
        *out = vbool(k <= s->len && memcmp(s->s + s->len - k, vs(argv[0]), (size_t) k) == 0);
        return 1;
    }
    if (IS(name, "contains") && argc == 1 && argv[0].t == V_STR) {
        *out = vbool(find_sub(s->s, s->len, vs(argv[0]), vslen(argv[0])) != NULL);
        return 1;
    }
    if (IS(name, "localizedCaseInsensitiveContains") || IS(name, "localizedStandardContains")) {
        char *a = case_map(s->s, 0), *b = case_map(vs(argv[0]), 0);
        *out = vbool(strstr(a, b) != NULL);
        free(a);
        free(b);
        return 1;
    }
    if (IS(name, "range")) {
        const char *at = find_sub(s->s, s->len, vs(argv[0]), vslen(argv[0]));
        if (!at) { *out = NILV; return 1; }
        Range *r = range_new();
        r->lo = vint(byte_to_char(recv, at));
        r->hi = vint(byte_to_char(recv, at + vslen(argv[0])));
        r->has_lo = r->has_hi = 1;
        *out = opt(vobj(V_RANGE, r));
        return 1;
    }
    if (IS(name, "split")) {
        int omit = 1;
        int64_t maxs = INT64_MAX;
        Value sep = NILV;
        int wf = 0;
        for (int i = 0; i < argc; i++) {
            if (LB(i, "separator")) sep = argv[i];
            else if (LB(i, "omittingEmptySubsequences")) omit = (int) argv[i].i;
            else if (LB(i, "maxSplits")) maxs = need_int(argv[i], line, "maxSplits");
            else if (LB(i, "whereSeparator") || (!L(i) && argv[i].t == V_FUNC)) { sep = argv[i]; wf = 1; }
            else sep = argv[i];
        }
        if (sep.t == V_NIL) fatal(line, "split には separator: が要ります");
        *out = str_split(recv, sep, omit, maxs, wf, line);
        return 1;
    }
    if (IS(name, "components")) {
        need_args(argc, 1, line, "components(separatedBy:)");
        Value sep = argv[0];
        Arr *r = arr_new(4);
        if (sep.t == V_STR && sep.ch == 2) {
            const char *p = s->s, *end = s->s + s->len, *st = p;
            while (p < end) {
                const char *q = p;
                uint32_t c = utf8_dec(&q);
                if (in_set(c, sep)) { arr_push(r, vstr_n(st, p - st)); st = q; }
                p = q;
            }
            arr_push(r, vstr_n(st, end - st));
        } else {
            int64_t k = vslen(sep);
            const char *p = s->s, *end = s->s + s->len;
            if (!k) { arr_push(r, vref(recv)); *out = varr(r); return 1; }
            for (;;) {
                const char *at = find_sub(p, end - p, vs(sep), k);
                if (!at) { arr_push(r, vstr_n(p, end - p)); break; }
                arr_push(r, vstr_n(p, at - p));
                p = at + k;
            }
        }
        *out = varr(r);
        return 1;
    }
    if (IS(name, "replacingOccurrences")) {
        Value of = NILV, with = NILV;
        for (int i = 0; i < argc; i++) { if (LB(i, "of")) of = argv[i]; else if (LB(i, "with")) with = argv[i]; }
        int64_t k = vslen(of), wl = vslen(with);
        if (!k) { *out = vref(recv); return 1; }
        size_t cap = (size_t) s->len + 16, len = 0;
        char *b = xmalloc(cap);
        const char *p = s->s, *end = s->s + s->len;
        for (;;) {
            const char *at = find_sub(p, end - p, vs(of), k);
            size_t seg = (size_t) ((at ? at : end) - p);
            if (len + seg + (size_t) wl + 1 > cap) { cap = (len + seg + (size_t) wl + 1) * 2; b = xrealloc(b, cap); }
            memcpy(b + len, p, seg);
            len += seg;
            if (!at) break;
            memcpy(b + len, vs(with), (size_t) wl);
            len += (size_t) wl;
            p = at + k;
        }
        b[len] = 0;
        *out = vstr_take(b, (int64_t) len);
        return 1;
    }
    if (IS(name, "trimmingCharacters")) {
        Value set = argc ? argv[0] : NILV;
        const char *p = s->s, *end = s->s + s->len;
        while (p < end) { const char *q = p; if (!in_set(utf8_dec(&q), set)) break; p = q; }
        const char *e = end;
        while (e > p) {
            const char *q = e - 1;
            while (q > p && ((unsigned char) *q & 0xC0) == 0x80) q--;
            const char *t = q;
            if (!in_set(utf8_dec(&t), set)) break;
            e = q;
        }
        *out = vstr_n(p, e - p);
        return 1;
    }
    if (IS(name, "padding")) {
        int64_t len = 0;
        Value pad = vstr(" ");
        int padown = 0;
        for (int i = 0; i < argc; i++) {
            if (LB(i, "toLength")) len = need_int(argv[i], line, "toLength");
            else if (LB(i, "withPad")) { pad = argv[i]; padown = 1; }
        }
        int64_t n = str_count(s);
        Value r;
        if (n >= len) r = substr_chars(recv, 0, len);
        else {
            Arr *a = arr_new(2);
            arr_push(a, vref(recv));
            int64_t pn = str_count((Str *) pad.o);
            for (int64_t k = 0; k < len - n && pn; k++) {
                Value pc = substr_chars(pad, k % pn, k % pn + 1);
                arr_push(a, pc);
            }
            r = str_concat_arr(a, "");
            vdrop(varr(a));
        }
        if (!padown) vdrop(pad);
        *out = r;
        return 1;
    }
    if (IS(name, "prefix") || IS(name, "suffix") || IS(name, "dropFirst") || IS(name, "dropLast")) {
        if (argc && L(0) && IS(L(0), "while")) goto generic;
        int64_t k = argc ? need_int(argv[0], line, name) : 1, n = str_count(s);
        if (k < 0) fatal(line, "%s に負の数は使えません", name);
        int64_t lo = 0, hi = n;
        if (IS(name, "prefix")) hi = k < n ? k : n;
        else if (IS(name, "suffix")) lo = k < n ? n - k : 0;
        else if (IS(name, "dropFirst")) lo = k < n ? k : n;
        else hi = k < n ? n - k : 0;
        *out = substr_chars(recv, lo, hi);
        return 1;
    }
    if (IS(name, "index")) {
        int64_t base = 0, off = 0;
        if (argc == 2 && LB(1, "offsetBy")) { base = need_int(argv[0], line, "index"); off = need_int(argv[1], line, "offsetBy"); }
        else if (argc >= 1 && LB(0, "after")) { base = need_int(argv[0], line, "index"); off = 1; }
        else if (argc >= 1 && LB(0, "before")) { base = need_int(argv[0], line, "index"); off = -1; }
        else if (argc >= 1 && LB(0, "of")) goto generic;
        else fatal(line, "index(_:offsetBy:) か index(after:) の形で書きます");
        int64_t r = base + off;
        if (r < 0 || r > str_count(s)) fatal(line, "文字列の範囲の外です");
        *out = vint(r);
        return 1;
    }
    if (IS(name, "distance")) {
        *out = vint(need_int(argv[1], line, "to") - need_int(argv[0], line, "from"));
        return 1;
    }
    if (IS(name, "filter")) {
        Value a = str_chars(recv);
        Value tmp;
        seq_method((Arr *) a.o, recv, name, argc, argv, labels, &tmp, line);
        *out = str_concat_arr((Arr *) tmp.o, "");
        vdrop(tmp);
        vdrop(a);
        return 1;
    }
    if (IS(name, "reversed")) {
        int64_t n;
        Piece *c = chars_of(recv, &n);
        Arr *a = arr_new(n);
        for (int64_t i = n - 1; i >= 0; i--) arr_push(a, vch(c[i].p, c[i].n));
        free(c);
        *out = varr(a);
        return 1;
    }
    if (IS(name, "isEqual") || IS(name, "compare")) return 0;
    /* 書きかえるメソッド */
    if (rp) {
        if (IS(name, "append")) {
            need_args(argc, 1, line, "append");
            Value add = argv[0];
            if (add.t == V_ARR) add = str_concat_arr((Arr *) add.o, "");
            else if (add.t != V_STR) fatal(line, "文字列に append できるのは文字だけです");
            else vref(add);
            int64_t k = vslen(add);
            if (s->len + k + 1 > s->cap) { s->cap = (s->len + k + 1) * 2; s->s = xrealloc(s->s, (size_t) s->cap); }
            memcpy(s->s + s->len, vs(add), (size_t) k);
            s->len += k;
            s->s[s->len] = 0;
            s->nch = -1;
            rp->ch = 0;
            vdrop(add);
            *out = NILV;
            return 1;
        }
        if (IS(name, "insert")) {
            int64_t at = argc > 1 ? need_int(argv[1], line, "at") : 0, n = str_count(s);
            if (at < 0 || at > n) fatal(line, "文字列の範囲の外です");
            Value a = substr_chars(recv, 0, at), b = substr_chars(recv, at, n);
            Arr *x = arr_new(3);
            arr_push(x, a);
            arr_push(x, vref(argv[0]));
            arr_push(x, b);
            Value r = str_concat_arr(x, "");
            vdrop(varr(x));
            vset(rp, r);
            *out = NILV;
            return 1;
        }
        if (IS(name, "remove") || IS(name, "removeFirst") || IS(name, "removeLast") || IS(name, "popLast")) {
            int64_t n = str_count(s);
            if (IS(name, "popLast") && !n) { *out = NILV; return 1; }
            if (!n) fatal(line, "空の文字列からは取り出せません");
            int64_t k = 1;
            int64_t at = IS(name, "remove") ? need_int(argv[0], line, "at") : IS(name, "removeFirst") ? 0 : n - 1;
            if ((IS(name, "removeFirst") || IS(name, "removeLast")) && argc) {
                k = need_int(argv[0], line, name);
                if (k > n) fatal(line, "文字が足りません");
                at = IS(name, "removeFirst") ? 0 : n - k;
            }
            check_index(at, n, line);
            Value ch = substr_chars(recv, at, at + 1);
            ch.ch = 1;
            Value a = substr_chars(recv, 0, at), b = substr_chars(recv, at + k, n);
            Arr *x = arr_new(2);
            arr_push(x, a);
            arr_push(x, b);
            Value r = str_concat_arr(x, "");
            vdrop(varr(x));
            vset(rp, r);
            *out = k == 1 ? (IS(name, "popLast") ? opt(ch) : ch) : NILV;
            if (k != 1) vdrop(ch);
            return 1;
        }
        if (IS(name, "removeAll")) {
            if (argc) {
                Value a = str_chars(recv);
                Arr *x = (Arr *) a.o, *k = arr_new(x->n);
                for (int64_t i = 0; i < x->n; i++) if (!btrue(call1(argv[argc - 1], x->v[i], line), line)) arr_push(k, vref(x->v[i]));
                Value r = str_concat_arr(k, "");
                vdrop(varr(k));
                vdrop(a);
                vset(rp, r);
            } else vset(rp, vstr(""));
            *out = NILV;
            return 1;
        }
    }
generic: {
        Value a = str_chars(recv);
        int ok = seq_method((Arr *) a.o, recv, name, argc, argv, labels, out, line);
        vdrop(a);
        if (ok && (IS(name, "firstIndex") || IS(name, "lastIndex") || IS(name, "index"))) {}
        return ok;
    }
}

static int number_method(Value recv, const char *name, int argc, Value *argv, const char **labels, Value *out, int line) {
    if (recv.t == V_INT) {
        int64_t x = recv.i;
        if (IS(name, "isMultiple")) { int64_t y = need_int(argv[0], line, "of"); *out = vbool(y == 0 ? x == 0 : x % y == 0); return 1; }
        if (IS(name, "signum")) { *out = vint(x > 0 ? 1 : x < 0 ? -1 : 0); return 1; }
        if (IS(name, "quotientAndRemainder")) {
            int64_t y = need_int(argv[0], line, "dividingBy");
            if (!y) fatal(line, "0 で割りました");
            static const char *qr[2];
            if (!qr[0]) { qr[0] = intern("quotient"); qr[1] = intern("remainder"); }
            Tuple *t = tuple_new(2);
            t->labels = qr;
            t->v[0] = vint(x / y);
            t->v[1] = vint(x % y);
            *out = vtuple(t);
            return 1;
        }
        if (IS(name, "advanced")) { *out = vint(x + need_int(argv[0], line, "by")); return 1; }
        if (IS(name, "distance")) { *out = vint(need_int(argv[0], line, "to") - x); return 1; }
        if (IS(name, "formatted")) { char b[32]; snprintf(b, sizeof(b), "%lld", (long long) x); *out = vstr(b); return 1; }
        if (IS(name, "addingReportingOverflow") || IS(name, "multipliedReportingOverflow")) {
            int64_t r;
            int ov = name[0] == 'a' ? __builtin_add_overflow(x, need_int(argv[0], line, name), &r) : __builtin_mul_overflow(x, need_int(argv[0], line, name), &r);
            static const char *pl[2];
            if (!pl[0]) { pl[0] = intern("partialValue"); pl[1] = intern("overflow"); }
            Tuple *t = tuple_new(2);
            t->labels = pl;
            t->v[0] = vint(r);
            t->v[1] = vbool(ov);
            *out = vtuple(t);
            return 1;
        }
        return 0;
    }
    if (recv.t == V_DBL) {
        double d = recv.d;
        if (IS(name, "rounded")) {
            const char *mode = argc ? vs(argv[0]) : "toNearestOrAwayFromZero";
            double r;
            if (IS(mode, "down")) r = floor(d);
            else if (IS(mode, "up")) r = ceil(d);
            else if (IS(mode, "towardZero")) r = trunc(d);
            else if (IS(mode, "toNearestOrEven")) r = nearbyint(d);
            else if (IS(mode, "awayFromZero")) r = d < 0 ? floor(d) : ceil(d);
            else r = round(d);
            *out = vdbl(r);
            return 1;
        }
        if (IS(name, "squareRoot")) { *out = vdbl(sqrt(d)); return 1; }
        if (IS(name, "truncatingRemainder")) { *out = vdbl(fmod(d, need_num(argv[0], line))); return 1; }
        if (IS(name, "remainder")) { *out = vdbl(remainder(d, need_num(argv[0], line))); return 1; }
        if (IS(name, "formatted")) { *out = tostr(fmt_double(d)); return 1; }
        if (IS(name, "advanced")) { *out = vdbl(d + need_num(argv[0], line)); return 1; }
        if (IS(name, "distance")) { *out = vdbl(need_num(argv[0], line) - d); return 1; }
        if (IS(name, "isLess")) { *out = vbool(d < need_num(argv[0], line)); return 1; }
        return 0;
    }
    (void) labels;
    return 0;
}

static int array_method(Value *rp, Value recv, const char *name, int argc, Value *argv, const char **labels, Value *out, int line) {
    Arr *a = (Arr *) recv.o;
    if (IS(name, "subscript")) {
        need_args(argc, 1, line, "[ ]");
        if (argv[0].t == V_RANGE) {
            int64_t lo, hi;
            range_bounds(argv[0], a->n, &lo, &hi, line);
            Arr *r = arr_new(hi - lo);
            for (int64_t i = lo; i < hi; i++) arr_push(r, vref(a->v[i]));
            *out = varr(r);
            return 1;
        }
        int64_t i = need_int(argv[0], line, "配列の添字");
        if (i < 0 || i >= a->n) fatal(line, "配列の範囲の外です (添字 %lld・数 %lld)", (long long) i, (long long) a->n);
        *out = vref(a->v[i]);
        return 1;
    }
    if (rp) {
        if (IS(name, "append")) {
            need_args(argc, 1, line, "append");
            if (LB(0, "contentsOf")) {
                Value x = seq_to_array(vref(argv[0]), line);
                Arr *xa = (Arr *) x.o;
                for (int64_t i = 0; i < xa->n; i++) arr_push(a, vref(xa->v[i]));
                vdrop(x);
            } else arr_push(a, vref(argv[0]));
            *out = NILV;
            return 1;
        }
        if (IS(name, "insert")) {
            int64_t at = need_int(argv[argc - 1], line, "at");
            if (at < 0 || at > a->n) fatal(line, "配列の範囲の外です (at: %lld・数 %lld)", (long long) at, (long long) a->n);
            Value items = LB(0, "contentsOf") ? seq_to_array(vref(argv[0]), line) : NILV;
            int64_t k = items.t == V_ARR ? ((Arr *) items.o)->n : 1;
            for (int64_t j = 0; j < k; j++) arr_push(a, NILV);
            memmove(a->v + at + k, a->v + at, sizeof(Value) * (size_t) (a->n - k - at));
            if (items.t == V_ARR) { for (int64_t j = 0; j < k; j++) a->v[at + j] = vref(((Arr *) items.o)->v[j]); vdrop(items); }
            else a->v[at] = vref(argv[0]);
            *out = NILV;
            return 1;
        }
        if (IS(name, "remove")) {
            int64_t at = need_int(argv[0], line, "at");
            check_index(at, a->n, line);
            *out = a->v[at];
            memmove(a->v + at, a->v + at + 1, sizeof(Value) * (size_t) (a->n - at - 1));
            a->n--;
            return 1;
        }
        if (IS(name, "removeFirst") || IS(name, "removeLast") || IS(name, "popLast") || IS(name, "popFirst")) {
            int pop = name[0] == 'p';
            if (!a->n) {
                if (pop) { *out = NILV; return 1; }
                fatal(line, "空の配列からは %s できません", name);
            }
            int first = IS(name, "removeFirst") || IS(name, "popFirst");
            int64_t k = argc ? need_int(argv[0], line, name) : 1;
            if (k > a->n) fatal(line, "配列の数が足りません");
            if (argc) {
                if (first) { for (int64_t i = 0; i < k; i++) vdrop(a->v[i]); memmove(a->v, a->v + k, sizeof(Value) * (size_t) (a->n - k)); }
                else for (int64_t i = a->n - k; i < a->n; i++) vdrop(a->v[i]);
                a->n -= k;
                *out = NILV;
                return 1;
            }
            if (first) { *out = a->v[0]; memmove(a->v, a->v + 1, sizeof(Value) * (size_t) (a->n - 1)); }
            else *out = a->v[a->n - 1];
            a->n--;
            if (pop) *out = opt(*out);
            return 1;
        }
        if (IS(name, "removeAll")) {
            int64_t k = 0;
            if (argc && (LB(0, "where") || argv[0].t == V_FUNC)) {
                for (int64_t i = 0; i < a->n; i++) {
                    if (btrue(call1(argv[0], a->v[i], line), line)) vdrop(a->v[i]);
                    else a->v[k++] = a->v[i];
                }
            } else for (int64_t i = 0; i < a->n; i++) vdrop(a->v[i]);
            a->n = k;
            *out = NILV;
            return 1;
        }
        if (IS(name, "removeSubrange")) {
            int64_t lo, hi;
            range_bounds(argv[0], a->n, &lo, &hi, line);
            for (int64_t i = lo; i < hi; i++) vdrop(a->v[i]);
            memmove(a->v + lo, a->v + hi, sizeof(Value) * (size_t) (a->n - hi));
            a->n -= hi - lo;
            *out = NILV;
            return 1;
        }
        if (IS(name, "sort")) { sort_arr(a, argc ? argv[argc - 1] : NILV, 0, line); *out = NILV; return 1; }
        if (IS(name, "reverse")) {
            for (int64_t i = 0, j = a->n - 1; i < j; i++, j--) { Value t = a->v[i]; a->v[i] = a->v[j]; a->v[j] = t; }
            *out = NILV;
            return 1;
        }
        if (IS(name, "shuffle")) {
            for (int64_t i = a->n - 1; i > 0; i--) { int64_t j = rnd_range(0, i); Value t = a->v[i]; a->v[i] = a->v[j]; a->v[j] = t; }
            *out = NILV;
            return 1;
        }
        if (IS(name, "swapAt")) {
            int64_t i = check_index(need_int(argv[0], line, "swapAt"), a->n, line), j = check_index(need_int(argv[1], line, "swapAt"), a->n, line);
            Value t = a->v[i];
            a->v[i] = a->v[j];
            a->v[j] = t;
            *out = NILV;
            return 1;
        }
    }
    return seq_method(a, recv, name, argc, argv, labels, out, line);
}

static int dict_method(Value *rp, Value recv, const char *name, int argc, Value *argv, const char **labels, Value *out, int line) {
    Dict *d = (Dict *) recv.o;
    int set = recv.t == V_SET;
    if (IS(name, "subscript") && !set) {
        int64_t i = dict_find(d, argv[0]);
        if (i >= 0) { *out = opt(vref(d->v[i])); return 1; }
        *out = argc > 1 && LB(1, "default") ? vref(argv[1]) : NILV;
        return 1;
    }
    if (set) {
        if (IS(name, "contains") && !(argc && (LB(0, "where") || argv[0].t == V_FUNC))) { *out = vbool(dict_find(d, argv[0]) >= 0); return 1; }
        if (IS(name, "union") || IS(name, "intersection") || IS(name, "subtracting") || IS(name, "symmetricDifference") ||
            IS(name, "isSubset") || IS(name, "isSuperset") || IS(name, "isDisjoint") || IS(name, "isStrictSubset") || IS(name, "isStrictSuperset") ||
            (rp && (IS(name, "formUnion") || IS(name, "formIntersection") || IS(name, "subtract") || IS(name, "formSymmetricDifference")))) {
            Value ov = argv[0];
            Value oa = seq_to_array(vref(ov), line);
            Arr *o = (Arr *) oa.o;
            Dict *od = dict_new();
            for (int64_t i = 0; i < o->n; i++) dict_set(od, vref(o->v[i]), NILV);
            vdrop(oa);
            Dict *r = dict_new();
            int bres = -1;
            if (IS(name, "union") || IS(name, "formUnion")) {
                for (int64_t i = 0; i < d->n; i++) dict_set(r, vref(d->k[i]), NILV);
                for (int64_t i = 0; i < od->n; i++) dict_set(r, vref(od->k[i]), NILV);
            } else if (IS(name, "intersection") || IS(name, "formIntersection")) {
                for (int64_t i = 0; i < d->n; i++) if (dict_find(od, d->k[i]) >= 0) dict_set(r, vref(d->k[i]), NILV);
            } else if (IS(name, "subtracting") || IS(name, "subtract")) {
                for (int64_t i = 0; i < d->n; i++) if (dict_find(od, d->k[i]) < 0) dict_set(r, vref(d->k[i]), NILV);
            } else if (IS(name, "symmetricDifference") || IS(name, "formSymmetricDifference")) {
                for (int64_t i = 0; i < d->n; i++) if (dict_find(od, d->k[i]) < 0) dict_set(r, vref(d->k[i]), NILV);
                for (int64_t i = 0; i < od->n; i++) if (dict_find(d, od->k[i]) < 0) dict_set(r, vref(od->k[i]), NILV);
            } else {
                int sub = 1, sup = 1, dis = 1;
                for (int64_t i = 0; i < d->n; i++) { if (dict_find(od, d->k[i]) < 0) sub = 0; else dis = 0; }
                for (int64_t i = 0; i < od->n; i++) if (dict_find(d, od->k[i]) < 0) sup = 0;
                if (IS(name, "isSubset")) bres = sub;
                else if (IS(name, "isSuperset")) bres = sup;
                else if (IS(name, "isStrictSubset")) bres = sub && d->n < od->n;
                else if (IS(name, "isStrictSuperset")) bres = sup && d->n > od->n;
                else bres = dis;
            }
            vdrop(vdict(od, 1));
            if (bres >= 0) { vdrop(vdict(r, 1)); *out = vbool(bres); return 1; }
            if (rp) {
                if (IS(name, "formUnion") || IS(name, "formIntersection") || IS(name, "subtract") || IS(name, "formSymmetricDifference")) {
                    vset(rp, vdict(r, 1));
                    *out = NILV;
                    return 1;
                }
            }
            *out = vdict(r, 1);
            return 1;
        }
        if (rp && IS(name, "insert")) {
            static const char *il[2];
            if (!il[0]) { il[0] = intern("inserted"); il[1] = intern("memberAfterInsert"); }
            int had = dict_find(d, argv[0]) >= 0;
            if (!had) dict_set(d, vref(argv[0]), NILV);
            Tuple *t = tuple_new(2);
            t->labels = il;
            t->v[0] = vbool(!had);
            t->v[1] = vref(argv[0]);
            *out = vtuple(t);
            return 1;
        }
        if (rp && IS(name, "remove")) {
            int had = dict_find(d, argv[0]) >= 0;
            Value k = vref(argv[0]);
            dict_remove(d, argv[0]);
            *out = had ? opt(k) : NILV;
            if (!had) vdrop(k);
            return 1;
        }
        if (rp && IS(name, "removeAll")) {
            for (int64_t i = 0; i < d->n; i++) { vdrop(d->k[i]); vdrop(d->v[i]); }
            d->n = 0;
            free(d->ix);
            d->ix = NULL;
            *out = NILV;
            return 1;
        }
        if (rp && IS(name, "removeFirst")) {
            if (!d->n) fatal(line, "空の集合からは取り出せません");
            Value k = vref(d->k[0]);
            dict_remove(d, k);
            *out = k;
            return 1;
        }
        if (IS(name, "filter")) {
            Dict *r = dict_new();
            for (int64_t i = 0; i < d->n; i++) if (btrue(call1(argv[argc - 1], d->k[i], line), line)) dict_set(r, vref(d->k[i]), NILV);
            *out = vdict(r, 1);
            return 1;
        }
    } else {
        if (rp && IS(name, "updateValue")) {
            Value key = argv[1];
            int64_t i = dict_find(d, key);
            Value old = i >= 0 ? opt(vref(d->v[i])) : NILV;
            dict_set(d, vref(key), vref(argv[0]));
            *out = old;
            return 1;
        }
        if (rp && IS(name, "removeValue")) {
            int64_t i = dict_find(d, argv[0]);
            Value old = i >= 0 ? opt(vref(d->v[i])) : NILV;
            dict_remove(d, argv[0]);
            *out = old;
            return 1;
        }
        if (rp && IS(name, "removeAll")) {
            if (argc) {
                Dict *r = dict_new();
                Value arr = seq_to_array(vref(recv), line);
                Arr *x = (Arr *) arr.o;
                for (int64_t i = 0; i < x->n; i++)
                    if (!btrue(call1(argv[argc - 1], x->v[i], line), line)) dict_set(r, vref(d->k[i]), vref(d->v[i]));
                vdrop(arr);
                vset(rp, vdict(r, 0));
            } else {
                for (int64_t i = 0; i < d->n; i++) { vdrop(d->k[i]); vdrop(d->v[i]); }
                d->n = 0;
                free(d->ix);
                d->ix = NULL;
            }
            *out = NILV;
            return 1;
        }
        if ((rp && IS(name, "merge")) || IS(name, "merging")) {
            Dict *r = d;
            Value rv = NILV;
            if (!rp) {
                r = dict_new();
                for (int64_t i = 0; i < d->n; i++) dict_set(r, vref(d->k[i]), vref(d->v[i]));
                rv = vdict(r, 0);
            }
            Value other = seq_to_array(vref(argv[0]), line);
            Arr *o = (Arr *) other.o;
            for (int64_t i = 0; i < o->n; i++) {
                Tuple *t = (Tuple *) o->v[i].o;
                int64_t j = dict_find(r, t->v[0]);
                if (j >= 0 && argc > 1) dict_set(r, vref(t->v[0]), call2(argv[1], r->v[j], t->v[1], line));
                else dict_set(r, vref(t->v[0]), vref(t->v[1]));
            }
            vdrop(other);
            *out = rp ? NILV : rv;
            return 1;
        }
        if (IS(name, "mapValues") || IS(name, "compactMapValues")) {
            Dict *r = dict_new();
            int compact = name[0] == 'c';
            for (int64_t i = 0; i < d->n; i++) {
                Value v = call1(argv[0], d->v[i], line);
                if (compact && v.t == V_NIL) continue;
                v.opt = 0;
                dict_set(r, vref(d->k[i]), v);
            }
            *out = vdict(r, 0);
            return 1;
        }
        if (IS(name, "filter")) {
            Dict *r = dict_new();
            Value arr = seq_to_array(vref(recv), line);
            Arr *x = (Arr *) arr.o;
            for (int64_t i = 0; i < x->n; i++)
                if (btrue(call1(argv[argc - 1], x->v[i], line), line)) dict_set(r, vref(d->k[i]), vref(d->v[i]));
            vdrop(arr);
            *out = vdict(r, 0);
            return 1;
        }
        if (IS(name, "index")) {
            int64_t i = dict_find(d, argv[0]);
            *out = i >= 0 ? opt(vint(i)) : NILV;
            return 1;
        }
    }
    Value arr = seq_to_array(vref(recv), line);
    int ok = seq_method((Arr *) arr.o, recv, name, argc, argv, labels, out, line);
    if (ok && set && IS(name, "map")) {}
    vdrop(arr);
    return ok;
}

int lib_method(Value *rp, Value recv, const char *name, int argc, Value *argv, const char **labels, Value *out, int line) {
    if (IS(name, "description") && argc == 0) return lib_member(recv, name, out, line);
    switch (recv.t) {
        case V_INT:
            if (rp && IS(name, "negate")) { if (rp->i == INT64_MIN) fatal(line, "あふれました"); rp->i = -rp->i; *out = NILV; return 1; }
            /* fallthrough */
        case V_DBL: return number_method(recv, name, argc, argv, labels, out, line);
        case V_BOOL:
            if (rp && IS(name, "toggle")) { rp->i = !rp->i; *out = NILV; return 1; }
            return 0;
        case V_STR:
            if (recv.ch == 1 && (IS(name, "uppercased") || IS(name, "lowercased"))) {
                *out = tostr(case_map(vs(recv), name[0] == 'u'));
                return 1;
            }
            return string_method(rp, recv, name, argc, argv, labels, out, line);
        case V_ARR: return array_method(rp, recv, name, argc, argv, labels, out, line);
        case V_DICT: case V_SET: return dict_method(rp, recv, name, argc, argv, labels, out, line);
        case V_RANGE: {
            Range *r = (Range *) recv.o;
            if (IS(name, "contains") && argc == 1 && argv[0].t != V_FUNC) {
                Value b = binop("~=", recv, argv[0], line);
                *out = b;
                return 1;
            }
            if (IS(name, "clamped")) {
                Range *o = (Range *) argv[0].o, *nr = range_new();
                nr->lo = vref(vcmp(r->lo, o->lo, line) < 0 ? o->lo : r->lo);
                nr->hi = vref(vcmp(r->hi, o->hi, line) > 0 ? o->hi : r->hi);
                nr->has_lo = nr->has_hi = 1;
                nr->closed = r->closed;
                *out = vobj(V_RANGE, nr);
                return 1;
            }
            if (IS(name, "randomElement") && r->lo.t == V_INT) {
                int64_t hi = r->hi.i - (r->closed ? 0 : 1);
                *out = hi >= r->lo.i ? opt(vint(rnd_range(r->lo.i, hi))) : NILV;
                return 1;
            }
            Value arr = seq_to_array(vref(recv), line);
            int ok = seq_method((Arr *) arr.o, recv, name, argc, argv, labels, out, line);
            vdrop(arr);
            return ok;
        }
        default: return 0;
    }
}

/* ---------------------------------------------------------------- 型の static (Int.max・Int.random など) */

static Value rand_in(Value rv, int line, int dbl) {
    if (rv.t != V_RANGE) fatal(line, "random(in:) には範囲 (a...b や a..<b) が要ります");
    Range *r = (Range *) rv.o;
    if (dbl || r->lo.t == V_DBL || r->hi.t == V_DBL) {
        double lo = need_num(r->lo, line), hi = need_num(r->hi, line);
        return vdbl(lo + (hi - lo) * rnd01());
    }
    int64_t lo = r->lo.i, hi = r->hi.i - (r->closed ? 0 : 1);
    if (hi < lo) fatal(line, "空の範囲からは選べません");
    return vint(rnd_range(lo, hi));
}

int lib_static(Type *t, const char *name, int argc, Value *argv, const char **labels, Value *out, int line, int call) {
    (void) labels;
    if (t == T_Int) {
        if (!call && IS(name, "max")) { *out = vint(INT64_MAX); return 1; }
        if (!call && IS(name, "min")) { *out = vint(INT64_MIN); return 1; }
        if (!call && IS(name, "zero")) { *out = vint(0); return 1; }
        if (!call && IS(name, "bitWidth")) { *out = vint(64); return 1; }
        if (call && IS(name, "random")) { *out = rand_in(argv[0], line, 0); return 1; }
    }
    if (t == T_Double) {
        if (!call && IS(name, "pi")) { *out = vdbl(M_PI); return 1; }
        if (!call && IS(name, "infinity")) { *out = vdbl(INFINITY); return 1; }
        if (!call && (IS(name, "nan") || IS(name, "signalingNaN"))) { *out = vdbl(NAN); return 1; }
        if (!call && IS(name, "greatestFiniteMagnitude")) { *out = vdbl(1.7976931348623157e308); return 1; }
        if (!call && IS(name, "leastNormalMagnitude")) { *out = vdbl(2.2250738585072014e-308); return 1; }
        if (!call && IS(name, "leastNonzeroMagnitude")) { *out = vdbl(4.9406564584124654e-324); return 1; }
        if (!call && IS(name, "ulpOfOne")) { *out = vdbl(2.220446049250313e-16); return 1; }
        if (!call && IS(name, "zero")) { *out = vdbl(0); return 1; }
        if (call && IS(name, "random")) { *out = rand_in(argv[0], line, 1); return 1; }
        if (call && IS(name, "maximum")) { *out = vdbl(fmax(need_num(argv[0], line), need_num(argv[1], line))); return 1; }
        if (call && IS(name, "minimum")) { *out = vdbl(fmin(need_num(argv[0], line), need_num(argv[1], line))); return 1; }
    }
    if (t == T_Bool && call && IS(name, "random")) { *out = vbool(rnd() & 1); return 1; }
    (void) argc;
    return 0;
}

/* ---------------------------------------------------------------- 型を呼んで作る (Int("3") など) */

Value lib_construct(Type *t, int argc, Value *argv, const char **labels, int line, int *ok) {
    *ok = 1;
    Value a0 = argc ? argv[0] : NILV;
    if (t == T_Int) {
        if (!argc) return vint(0);
        if (argc == 2 && LB(1, "radix")) {
            char *e;
            const char *s = vs(a0);
            if (!*s) return NILV;
            long long v = strtoll(s, &e, (int) need_int(argv[1], line, "radix"));
            return *e ? NILV : opt(vint(v));
        }
        if (LB(0, "truncatingIfNeeded") || LB(0, "clamping") || LB(0, "exactly") || LB(0, "bitPattern")) {
            if (a0.t == V_DBL) { if (LB(0, "exactly")) return a0.d == floor(a0.d) ? opt(vint((int64_t) a0.d)) : NILV; return vint((int64_t) a0.d); }
            return vref(a0);
        }
        if (a0.t == V_INT) return a0;
        if (a0.t == V_DBL) {
            if (isnan(a0.d) || isinf(a0.d) || a0.d >= 9.3e18 || a0.d <= -9.3e18) fatal(line, "Double の %s は Int にできません", fmt_double(a0.d));
            return vint((int64_t) a0.d);
        }
        if (a0.t == V_BOOL) return vint(a0.i);
        if (a0.t == V_STR) {
            const char *s = vs(a0);
            char *e;
            if (!*s || isspace((unsigned char) *s)) return NILV;
            if (*s == '+' && !s[1]) return NILV;
            long long v = strtoll(s, &e, 10);
            return *e ? NILV : opt(vint(v));
        }
    }
    if (t == T_Double) {
        if (!argc) return vdbl(0);
        if (a0.t == V_INT) return vdbl((double) a0.i);
        if (a0.t == V_DBL) return a0;
        if (a0.t == V_STR) {
            const char *s = vs(a0);
            char *e;
            if (!*s || isspace((unsigned char) *s)) return NILV;
            double v = strtod(s, &e);
            return *e ? NILV : opt(vdbl(v));
        }
    }
    if (t == T_Bool) {
        if (!argc) return vbool(0);
        if (a0.t == V_BOOL) return a0;
        if (a0.t == V_STR) {
            if (IS(vs(a0), "true")) return opt(vbool(1));
            if (IS(vs(a0), "false")) return opt(vbool(0));
            return NILV;
        }
    }
    if (t == T_String) {
        if (!argc) return vstr("");
        if (LB(0, "repeating")) {
            int64_t n = argc > 1 ? need_int(argv[1], line, "count") : 0;
            if (n < 0) fatal(line, "count に負の数は使えません");
            int64_t k = vslen(a0);
            char *b = xmalloc((size_t) (k * n + 1));
            for (int64_t i = 0; i < n; i++) memcpy(b + i * k, vs(a0), (size_t) k);
            b[k * n] = 0;
            return vstr_take(b, k * n);
        }
        if (LB(0, "format")) return format_str(vs(a0), argc - 1, argv + 1, line);
        if (argc == 2 && LB(1, "radix")) {
            int64_t v = need_int(a0, line, "String(_:radix:)"), r = need_int(argv[1], line, "radix");
            if (r < 2 || r > 36) fatal(line, "radix は 2〜36 です");
            char b[80];
            int n = 0, neg = v < 0;
            uint64_t u = neg ? (uint64_t) 0 - (uint64_t) v : (uint64_t) v;
            do { int dgt = (int) (u % (uint64_t) r); b[n++] = (char) (dgt < 10 ? '0' + dgt : 'a' + dgt - 10); u /= (uint64_t) r; } while (u);
            if (neg) b[n++] = '-';
            char o[80];
            for (int i = 0; i < n; i++) o[i] = b[n - 1 - i];
            o[n] = 0;
            if (argc > 2 && argv[2].t == V_BOOL && argv[2].i) { char *u2 = case_map(o, 1); Value rv = tostr(u2); return rv; }
            return vstr(o);
        }
        if (a0.t == V_ARR && !LB(0, "describing")) { /* [Character] → String */
            Arr *a = (Arr *) a0.o;
            int allc = 1;
            for (int64_t i = 0; i < a->n; i++) if (a->v[i].t != V_STR) allc = 0;
            if (allc) return str_concat_arr(a, "");
        }
        if (a0.t == V_STR) { Value v = vref(a0); v.ch = 0; v.opt = 0; return make_unique(&v); }
        return tostr(vdesc(a0, LB(0, "reflecting")));
    }
    if (t == T_Character) {
        if (a0.t == V_STR) {
            Value v = vref(a0);
            v = make_unique(&v);
            v.ch = 1;
            return v;
        }
        if (a0.t == V_INT) return vchar_cp((uint32_t) a0.i);
    }
    if (t == T_Array) {
        if (!argc) return varr(arr_new(4));
        if (LB(0, "repeating")) {
            int64_t n = argc > 1 ? need_int(argv[1], line, "count") : 0;
            if (n < 0) fatal(line, "count に負の数は使えません");
            Arr *a = arr_new(n);
            for (int64_t i = 0; i < n; i++) arr_push(a, vref(a0));
            return varr(a);
        }
        Value r = seq_to_array(vref(a0), line);
        if (r.o == a0.o) { Value c = copy_arr((Arr *) r.o); vdrop(r); return c; }
        return r;
    }
    if (t == T_Set) {
        Dict *d = dict_new();
        if (argc) {
            Value r = seq_to_array(vref(a0), line);
            Arr *a = (Arr *) r.o;
            for (int64_t i = 0; i < a->n; i++) dict_set(d, vref(a->v[i]), NILV);
            vdrop(r);
        }
        return vdict(d, 1);
    }
    if (t == T_Dict) {
        Dict *d = dict_new();
        if (!argc) return vdict(d, 0);
        if (LB(0, "grouping")) {
            Value r = seq_to_array(vref(a0), line);
            Arr *a = (Arr *) r.o;
            for (int64_t i = 0; i < a->n; i++) {
                Value k = call1(argv[1], a->v[i], line);
                int64_t j = dict_find(d, k);
                if (j < 0) { dict_set(d, vref(k), varr(arr_new(4))); j = dict_find(d, k); }
                arr_push((Arr *) d->v[j].o, vref(a->v[i]));
                vdrop(k);
            }
            vdrop(r);
            return vdict(d, 0);
        }
        Value r = seq_to_array(vref(a0), line);
        Arr *a = (Arr *) r.o;
        for (int64_t i = 0; i < a->n; i++) {
            if (a->v[i].t != V_TUPLE || ((Tuple *) a->v[i].o)->n != 2) fatal(line, "Dictionary を作るには (キー, 値) の組が要ります");
            Tuple *tu = (Tuple *) a->v[i].o;
            int64_t j = dict_find(d, tu->v[0]);
            if (j >= 0 && LB(0, "uniqueKeysWithValues")) fatal(line, "同じキー %s が 2 回あります", vdesc(tu->v[0], 1));
            if (j >= 0 && argc > 1) dict_set(d, vref(tu->v[0]), call2(argv[1], d->v[j], tu->v[1], line));
            else dict_set(d, vref(tu->v[0]), vref(tu->v[1]));
        }
        vdrop(r);
        return vdict(d, 0);
    }
    *ok = 0;
    return NILV;
}
