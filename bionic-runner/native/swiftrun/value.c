/* swiftrun: 値 (数・文字・配列・辞書など) の扱い */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sw.h"

Value NILV = {V_NIL, 0, 0, {0}};

Value vint(int64_t i) { Value v = {V_INT, 0, 0, {0}}; v.i = i; return v; }
Value vdbl(double d) { Value v = {V_DBL, 0, 0, {0}}; v.d = d; return v; }
Value vbool(int b) { Value v = {V_BOOL, 0, 0, {0}}; v.i = b != 0; return v; }
Value vobj(int t, void *o) { Value v = {(uint8_t) t, 0, 0, {0}}; v.o = o; return v; }
Value vtype(Type *t) { Value v = {V_TYPE, 0, 0, {0}}; v.ty = t; return v; }

static int is_obj(Value v) { return v.t >= V_STR && v.t != V_TYPE && v.o; }
Value vref(Value v) { if (is_obj(v)) v.o->rc++; return v; }

void env_drop(Env *e);
static void free_obj(Obj *o, int t) {
    switch (t) {
        case V_STR: free(((Str *) o)->s); break;
        case V_ARR: { Arr *a = (Arr *) o; for (int64_t i = 0; i < a->n; i++) vdrop(a->v[i]); free(a->v); break; }
        case V_DICT: case V_SET: {
            Dict *d = (Dict *) o;
            for (int64_t i = 0; i < d->n; i++) { vdrop(d->k[i]); vdrop(d->v[i]); }
            free(d->k); free(d->v); free(d->ix);
            break;
        }
        case V_TUPLE: { Tuple *t2 = (Tuple *) o; for (int i = 0; i < t2->n; i++) vdrop(t2->v[i]); break; }
        case V_FUNC: { Func *f = (Func *) o; if (f->has_self) vdrop(f->self); return; /* 関数は消さない (ほかからも指されるため) */ }
        case V_INST: { Inst *in = (Inst *) o; for (int i = 0; i < in->n; i++) vdrop(in->f[i]); break; }
        case V_ENUM: { EnumV *e = (EnumV *) o; for (int i = 0; i < e->n; i++) vdrop(e->v[i]); break; }
        case V_RANGE: { Range *r = (Range *) o; vdrop(r->lo); vdrop(r->hi); break; }
        default: return;
    }
    free(o);
}
void vdrop(Value v) {
    if (!is_obj(v)) return;
    if (--v.o->rc == 0) {
        /* クラスは、ほかの場所 (自分を指す性質など) から使われることがあるので消さない */
        if (v.t == V_INST && ((Inst *) v.o)->ty->kind == TD_CLASS) { v.o->rc = 1 << 30; return; }
        free_obj(v.o, v.t);
    }
}
void vset(Value *slot, Value v) { Value old = *slot; *slot = v; vdrop(old); }

/* ---------------------------------------------------------------- 文字 */

int utf8_enc(uint32_t c, char *o) {
    if (c < 0x80) { o[0] = (char) c; return 1; }
    if (c < 0x800) { o[0] = (char) (0xC0 | (c >> 6)); o[1] = (char) (0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char) (0xE0 | (c >> 12)); o[1] = (char) (0x80 | ((c >> 6) & 63)); o[2] = (char) (0x80 | (c & 63)); return 3; }
    o[0] = (char) (0xF0 | (c >> 18)); o[1] = (char) (0x80 | ((c >> 12) & 63)); o[2] = (char) (0x80 | ((c >> 6) & 63)); o[3] = (char) (0x80 | (c & 63));
    return 4;
}
uint32_t utf8_dec(const char **pp) {
    const unsigned char *p = (const unsigned char *) *pp;
    uint32_t c = *p;
    int n = 0;
    if (c < 0x80) n = 0;
    else if ((c & 0xE0) == 0xC0) { c &= 0x1F; n = 1; }
    else if ((c & 0xF0) == 0xE0) { c &= 0x0F; n = 2; }
    else if ((c & 0xF8) == 0xF0) { c &= 0x07; n = 3; }
    p++;
    while (n-- > 0 && (*p & 0xC0) == 0x80) c = (c << 6) | (*p++ & 63);
    *pp = (const char *) p;
    return c;
}
static int is_extend(uint32_t c) {
    return (c >= 0x300 && c <= 0x36F) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x20D0 && c <= 0x20FF) ||
           (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F) ||
           c == 0x3099 || c == 0x309A || c == 0x200C;
}
/* 1 文字 (人が見て 1 つの字) の終わり */
const char *gnext(const char *p, const char *end) {
    if (p >= end) return end;
    const char *q = p;
    uint32_t c = utf8_dec(&q);
    if (c == '\r' && q < end && *q == '\n') return q + 1;
    int ri = c >= 0x1F1E6 && c <= 0x1F1FF;
    while (q < end) {
        const char *r = q;
        uint32_t d = utf8_dec(&r);
        if (is_extend(d)) { q = r; continue; }
        if (d == 0x200D) { q = r; if (q < end) utf8_dec(&q); continue; }
        if (ri && d >= 0x1F1E6 && d <= 0x1F1FF) { q = r; ri = 0; continue; }
        break;
    }
    return q;
}

static Str *str_alloc(int64_t n) {
    Str *s = xmalloc(sizeof(Str));
    s->h.rc = 1;
    s->h.t = V_STR;
    s->cap = n + 1;
    s->s = xmalloc((size_t) s->cap);
    s->len = n;
    s->nch = -1;
    return s;
}
Value vstr_n(const char *p, int64_t n) {
    Str *s = str_alloc(n);
    memcpy(s->s, p, (size_t) n);
    s->s[n] = 0;
    return vobj(V_STR, s);
}
Value vstr(const char *p) { return vstr_n(p, (int64_t) strlen(p)); }
Value vstr_take(char *p, int64_t n) {
    Str *s = xmalloc(sizeof(Str));
    s->h.rc = 1;
    s->h.t = V_STR;
    s->s = p;
    s->len = n;
    s->cap = n + 1;
    s->nch = -1;
    return vobj(V_STR, s);
}
Value vchar_cp(uint32_t cp) {
    char b[5];
    int n = utf8_enc(cp, b);
    Value v = vstr_n(b, n);
    v.ch = 1;
    return v;
}
const char *vs(Value v) { return v.t == V_STR ? ((Str *) v.o)->s : ""; }
int64_t vslen(Value v) { return v.t == V_STR ? ((Str *) v.o)->len : 0; }
int64_t str_count(Str *s) {
    if (s->nch >= 0) return s->nch;
    int64_t n = 0;
    const char *p = s->s, *e = s->s + s->len;
    while (p < e) { p = gnext(p, e); n++; }
    s->nch = n;
    return n;
}

/* ---------------------------------------------------------------- 配列・辞書・組 */

Arr *arr_new(int64_t cap) {
    Arr *a = xmalloc(sizeof(Arr));
    a->h.rc = 1;
    a->h.t = V_ARR;
    a->cap = cap > 4 ? cap : 4;
    a->v = xmalloc(sizeof(Value) * (size_t) a->cap);
    return a;
}
void arr_push(Arr *a, Value v) {
    if (a->n == a->cap) { a->cap *= 2; a->v = xrealloc(a->v, sizeof(Value) * (size_t) a->cap); }
    a->v[a->n++] = v;
}
Value varr(Arr *a) { return vobj(V_ARR, a); }

Dict *dict_new(void) {
    Dict *d = xmalloc(sizeof(Dict));
    d->h.rc = 1;
    d->h.t = V_DICT;
    return d;
}
Value vdict(Dict *d, int set) { d->h.t = set ? V_SET : V_DICT; return vobj(set ? V_SET : V_DICT, d); }
static void dict_reindex(Dict *d) {
    int64_t ic = 16;
    while (ic < d->n * 2 + 2) ic *= 2;
    free(d->ix);
    d->ix = xmalloc(sizeof(int64_t) * (size_t) ic);
    for (int64_t i = 0; i < ic; i++) d->ix[i] = -1;
    d->icap = ic;
    for (int64_t i = 0; i < d->n; i++) {
        uint64_t h = vhash(d->k[i]) & (uint64_t) (ic - 1);
        while (d->ix[h] >= 0) h = (h + 1) & (uint64_t) (ic - 1);
        d->ix[h] = i;
    }
}
int64_t dict_find(Dict *d, Value k) {
    if (d->n == 0) return -1;
    if (!d->ix) dict_reindex(d);
    uint64_t h = vhash(k) & (uint64_t) (d->icap - 1);
    while (d->ix[h] >= 0) {
        if (veq(d->k[d->ix[h]], k)) return d->ix[h];
        h = (h + 1) & (uint64_t) (d->icap - 1);
    }
    return -1;
}
void dict_set(Dict *d, Value k, Value v) {
    int64_t i = dict_find(d, k);
    if (i >= 0) { vdrop(k); vset(&d->v[i], v); return; }
    if (d->n == d->cap) {
        d->cap = d->cap ? d->cap * 2 : 8;
        d->k = xrealloc(d->k, sizeof(Value) * (size_t) d->cap);
        d->v = xrealloc(d->v, sizeof(Value) * (size_t) d->cap);
    }
    d->k[d->n] = k;
    d->v[d->n] = v;
    d->n++;
    if (!d->ix || d->n * 2 > d->icap) dict_reindex(d);
    else {
        uint64_t h = vhash(k) & (uint64_t) (d->icap - 1);
        while (d->ix[h] >= 0) h = (h + 1) & (uint64_t) (d->icap - 1);
        d->ix[h] = d->n - 1;
    }
}
int dict_remove(Dict *d, Value k) {
    int64_t i = dict_find(d, k);
    if (i < 0) return 0;
    vdrop(d->k[i]);
    vdrop(d->v[i]);
    memmove(d->k + i, d->k + i + 1, sizeof(Value) * (size_t) (d->n - i - 1));
    memmove(d->v + i, d->v + i + 1, sizeof(Value) * (size_t) (d->n - i - 1));
    d->n--;
    dict_reindex(d);
    return 1;
}
Tuple *tuple_new(int n) {
    Tuple *t = xmalloc(sizeof(Tuple) + sizeof(Value) * (size_t) n);
    t->h.rc = 1;
    t->h.t = V_TUPLE;
    t->n = n;
    return t;
}
Value vtuple(Tuple *t) { return vobj(V_TUPLE, t); }
Range *range_new(void) { Range *r = xmalloc(sizeof(Range)); r->h.rc = 1; r->h.t = V_RANGE; return r; }
Inst *inst_new(Type *ty, int n) {
    Inst *in = xmalloc(sizeof(Inst) + sizeof(Value) * (size_t) n);
    in->h.rc = 1;
    in->h.t = V_INST;
    in->ty = ty;
    in->n = n;
    return in;
}
EnumV *enumv_new(Type *ty, int ci, int n) {
    EnumV *e = xmalloc(sizeof(EnumV) + sizeof(Value) * (size_t) n);
    e->h.rc = 1;
    e->h.t = V_ENUM;
    e->ty = ty;
    e->ci = ci;
    e->n = n;
    return e;
}

/* 書く前に、ほかと分ける (値の型だけ。クラスはそのまま) */
Value make_unique(Value *slot) {
    Value v = *slot;
    if (!is_obj(v) || v.o->rc <= 1) return v;
    Value nv = v;
    switch (v.t) {
        case V_STR: { Str *s = (Str *) v.o; nv = vstr_n(s->s, s->len); nv.ch = v.ch; break; }
        case V_ARR: {
            Arr *a = (Arr *) v.o, *b = arr_new(a->n);
            for (int64_t i = 0; i < a->n; i++) b->v[i] = vref(a->v[i]);
            b->n = a->n;
            nv = varr(b);
            break;
        }
        case V_DICT: case V_SET: {
            Dict *a = (Dict *) v.o, *b = dict_new();
            for (int64_t i = 0; i < a->n; i++) dict_set(b, vref(a->k[i]), vref(a->v[i]));
            nv = vdict(b, v.t == V_SET);
            break;
        }
        case V_TUPLE: {
            Tuple *a = (Tuple *) v.o, *b = tuple_new(a->n);
            b->labels = a->labels;
            for (int i = 0; i < a->n; i++) b->v[i] = vref(a->v[i]);
            nv = vtuple(b);
            break;
        }
        case V_INST: {
            Inst *a = (Inst *) v.o;
            if (a->ty->kind == TD_CLASS) return v;
            Inst *b = inst_new(a->ty, a->n);
            for (int i = 0; i < a->n; i++) b->f[i] = vref(a->f[i]);
            nv = vobj(V_INST, b);
            break;
        }
        case V_ENUM: {
            EnumV *a = (EnumV *) v.o, *b = enumv_new(a->ty, a->ci, a->n);
            for (int i = 0; i < a->n; i++) b->v[i] = vref(a->v[i]);
            nv = vobj(V_ENUM, b);
            break;
        }
        default: return v;
    }
    nv.opt = v.opt;
    v.o->rc--;
    *slot = nv;
    return nv;
}

/* ---------------------------------------------------------------- 比べる */

static Func *user_op(Value a, const char *op);
int veq(Value a, Value b) {
    if (a.t == V_INT && b.t == V_DBL) return (double) a.i == b.d;
    if (a.t == V_DBL && b.t == V_INT) return a.d == (double) b.i;
    if (a.t != b.t) return 0;
    switch (a.t) {
        case V_NIL: return 1;
        case V_BOOL: case V_INT: return a.i == b.i;
        case V_DBL: return a.d == b.d;
        case V_STR: { Str *x = (Str *) a.o, *y = (Str *) b.o; return x->len == y->len && memcmp(x->s, y->s, (size_t) x->len) == 0; }
        case V_ARR: {
            Arr *x = (Arr *) a.o, *y = (Arr *) b.o;
            if (x->n != y->n) return 0;
            for (int64_t i = 0; i < x->n; i++) if (!veq(x->v[i], y->v[i])) return 0;
            return 1;
        }
        case V_DICT: case V_SET: {
            Dict *x = (Dict *) a.o, *y = (Dict *) b.o;
            if (x->n != y->n) return 0;
            for (int64_t i = 0; i < x->n; i++) {
                int64_t j = dict_find(y, x->k[i]);
                if (j < 0) return 0;
                if (a.t == V_DICT && !veq(x->v[i], y->v[j])) return 0;
            }
            return 1;
        }
        case V_TUPLE: {
            Tuple *x = (Tuple *) a.o, *y = (Tuple *) b.o;
            if (x->n != y->n) return 0;
            for (int i = 0; i < x->n; i++) if (!veq(x->v[i], y->v[i])) return 0;
            return 1;
        }
        case V_ENUM: {
            EnumV *x = (EnumV *) a.o, *y = (EnumV *) b.o;
            if (x->ty != y->ty || x->ci != y->ci) return 0;
            Func *f = user_op(a, "==");
            if (f) { Value args[2] = {a, b}; Value r = call_value(vobj(V_FUNC, f), 2, args, NULL, 0); return r.t == V_BOOL && r.i; }
            for (int i = 0; i < x->n && i < y->n; i++) if (!veq(x->v[i], y->v[i])) return 0;
            return 1;
        }
        case V_INST: {
            Inst *x = (Inst *) a.o, *y = (Inst *) b.o;
            Func *f = user_op(a, "==");
            if (f) { Value args[2] = {a, b}; Value r = call_value(vobj(V_FUNC, f), 2, args, NULL, 0); return r.t == V_BOOL && r.i; }
            if (x == y) return 1;
            if (x->ty != y->ty || x->ty->kind == TD_CLASS) return 0;
            for (int i = 0; i < x->n; i++) if (!veq(x->f[i], y->f[i])) return 0;
            return 1;
        }
        case V_TYPE: return a.ty == b.ty;
        case V_RANGE: {
            Range *x = (Range *) a.o, *y = (Range *) b.o;
            return x->closed == y->closed && veq(x->lo, y->lo) && veq(x->hi, y->hi);
        }
        default: return a.o == b.o;
    }
}

/* 型に書いた演算子 (static func == など) を探す */
Func *find_static_method(Type *t, const char *name);
static Func *user_op(Value a, const char *op) {
    Type *t = a.t == V_INST ? ((Inst *) a.o)->ty : a.t == V_ENUM ? ((EnumV *) a.o)->ty : NULL;
    if (!t) return NULL;
    return find_static_method(t, intern(op));
}

int vcmp(Value a, Value b, int line) {
    if ((a.t == V_INT || a.t == V_DBL) && (b.t == V_INT || b.t == V_DBL)) {
        if (a.t == V_INT && b.t == V_INT) return a.i < b.i ? -1 : a.i > b.i;
        double x = a.t == V_INT ? (double) a.i : a.d, y = b.t == V_INT ? (double) b.i : b.d;
        return x < y ? -1 : x > y;
    }
    if (a.t == V_STR && b.t == V_STR) {
        int r = strcmp(vs(a), vs(b));
        return r < 0 ? -1 : r > 0;
    }
    if (a.t == V_BOOL && b.t == V_BOOL) return (int) (a.i - b.i);
    if (a.t == V_TUPLE && b.t == V_TUPLE) {
        Tuple *x = (Tuple *) a.o, *y = (Tuple *) b.o;
        for (int i = 0; i < x->n && i < y->n; i++) {
            int r = vcmp(x->v[i], y->v[i], line);
            if (r) return r;
        }
        return x->n - y->n;
    }
    if (a.t == V_ARR && b.t == V_ARR) { /* 配列の順 (sorted で使う) */
        Arr *x = (Arr *) a.o, *y = (Arr *) b.o;
        for (int64_t i = 0; i < x->n && i < y->n; i++) {
            int r = vcmp(x->v[i], y->v[i], line);
            if (r) return r;
        }
        return x->n < y->n ? -1 : x->n > y->n;
    }
    if (a.t == V_INST || a.t == V_ENUM) {
        Func *f = user_op(a, "<");
        if (f) {
            Value args[2] = {a, b};
            Value r = call_value(vobj(V_FUNC, f), 2, args, NULL, line);
            if (r.t == V_BOOL && r.i) return -1;
            Value args2[2] = {b, a};
            r = call_value(vobj(V_FUNC, f), 2, args2, NULL, line);
            return r.t == V_BOOL && r.i ? 1 : 0;
        }
        if (a.t == V_ENUM && b.t == V_ENUM) {
            int x = ((EnumV *) a.o)->ci, y = ((EnumV *) b.o)->ci;
            return x < y ? -1 : x > y;
        }
    }
    fatal(line, "%s と %s は大小を比べられません", type_name_of(a), type_name_of(b));
}

uint64_t vhash(Value v) {
    uint64_t h;
    switch (v.t) {
        case V_NIL: return 7;
        case V_BOOL: return (uint64_t) v.i + 11;
        case V_INT: h = (uint64_t) v.i; break;
        case V_DBL:
            if (v.d == floor(v.d) && fabs(v.d) < 9e18) h = (uint64_t) (int64_t) v.d;
            else memcpy(&h, &v.d, 8);
            break;
        case V_STR: {
            Str *s = (Str *) v.o;
            h = 1469598103934665603ull;
            for (int64_t i = 0; i < s->len; i++) h = (h ^ (uint8_t) s->s[i]) * 1099511628211ull;
            return h;
        }
        case V_TUPLE: {
            Tuple *t = (Tuple *) v.o;
            h = 99;
            for (int i = 0; i < t->n; i++) h = h * 31 + vhash(t->v[i]);
            break;
        }
        case V_ARR: {
            Arr *a = (Arr *) v.o;
            h = 77;
            for (int64_t i = 0; i < a->n; i++) h = h * 31 + vhash(a->v[i]);
            break;
        }
        case V_ENUM: {
            EnumV *e = (EnumV *) v.o;
            h = (uint64_t) (uintptr_t) e->ty * 31 + (uint64_t) e->ci;
            for (int i = 0; i < e->n; i++) h = h * 31 + vhash(e->v[i]);
            break;
        }
        case V_INST: {
            Inst *in = (Inst *) v.o;
            if (in->ty->kind == TD_CLASS) { h = (uint64_t) (uintptr_t) in; break; }
            h = (uint64_t) (uintptr_t) in->ty;
            for (int i = 0; i < in->n; i++) h = h * 31 + vhash(in->f[i]);
            break;
        }
        case V_TYPE: h = (uint64_t) (uintptr_t) v.ty; break;
        default: h = (uint64_t) (uintptr_t) v.o; break;
    }
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    h ^= h >> 33;
    return h;
}

int truthy(Value v, int line) {
    if (v.t != V_BOOL) fatal(line, "条件には Bool (true か false) が要ります (%s でした)", type_name_of(v));
    return v.i != 0;
}

/* ---------------------------------------------------------------- 説明の文字 */

typedef struct SB { char *s; size_t n, cap; } SB;
static void sb_put(SB *b, const char *s, size_t k) {
    if (b->n + k + 1 > b->cap) { b->cap = (b->n + k + 1) * 2 + 16; b->s = xrealloc(b->s, b->cap); }
    memcpy(b->s + b->n, s, k);
    b->n += k;
    b->s[b->n] = 0;
}
static void sb_puts(SB *b, const char *s) { sb_put(b, s, strlen(s)); }

char *fmt_double(double d) {
    char buf[64];
    if (isnan(d)) return xstrdup("nan");
    if (isinf(d)) return xstrdup(d < 0 ? "-inf" : "inf");
    if (d == 0) return xstrdup(signbit(d) ? "-0.0" : "0.0");
    int p;
    for (p = 1; p <= 17; p++) {
        snprintf(buf, sizeof(buf), "%.*e", p - 1, d);
        if (strtod(buf, NULL) == d) break;
    }
    /* buf: d.ddde±XX */
    char mant[40];
    int ex;
    char *e = strchr(buf, 'e');
    ex = atoi(e + 1);
    size_t mn = 0;
    int neg = buf[0] == '-';
    for (char *q = buf + neg; q < e; q++) if (*q != '.') mant[mn++] = *q;
    mant[mn] = 0;
    while (mn > 1 && mant[mn - 1] == '0') mant[--mn] = 0;
    SB b = {0};
    if (neg) sb_puts(&b, "-");
    if (ex < -4 || ex >= 16) {
        sb_put(&b, mant, 1);
        if (mn > 1) { sb_puts(&b, "."); sb_puts(&b, mant + 1); }
        char eb[16];
        snprintf(eb, sizeof(eb), "e%c%02d", ex < 0 ? '-' : '+', ex < 0 ? -ex : ex);
        sb_puts(&b, eb);
    } else if (ex < 0) {
        sb_puts(&b, "0.");
        for (int i = 0; i < -ex - 1; i++) sb_puts(&b, "0");
        sb_puts(&b, mant);
    } else {
        for (int i = 0; i <= ex; i++) sb_put(&b, i < (int) mn ? mant + i : "0", 1);
        sb_puts(&b, ".");
        if ((int) mn > ex + 1) sb_puts(&b, mant + ex + 1);
        else sb_puts(&b, "0");
    }
    return b.s;
}

int find_comp(Type *t, const char *name, Prop **out);
static void desc_into(SB *b, Value v, int debug);
static void desc_str_debug(SB *b, Value v) {
    sb_puts(b, "\"");
    for (const char *p = vs(v); *p; p++) {
        switch (*p) {
            case '"': sb_puts(b, "\\\""); break;
            case '\\': sb_puts(b, "\\\\"); break;
            case '\n': sb_puts(b, "\\n"); break;
            case '\t': sb_puts(b, "\\t"); break;
            case '\r': sb_puts(b, "\\r"); break;
            default: sb_put(b, p, 1);
        }
    }
    sb_puts(b, "\"");
}
static int user_desc(SB *b, Value v) {
    Type *t = v.t == V_INST ? ((Inst *) v.o)->ty : ((EnumV *) v.o)->ty;
    Prop *p;
    if (find_comp(t, intern("description"), &p)) {
        Value r = call_method_name(v, intern("description"), -1, NULL, NULL, 0);
        if (r.t == V_STR) sb_put(b, vs(r), (size_t) vslen(r));
        else desc_into(b, r, 0);
        vdrop(r);
        return 1;
    }
    return 0;
}
static void desc_into(SB *b, Value v, int debug) {
    char tmp[64];
    switch (v.t) {
        case V_NIL: sb_puts(b, "nil"); break;
        case V_BOOL: sb_puts(b, v.i ? "true" : "false"); break;
        case V_INT: snprintf(tmp, sizeof(tmp), "%lld", (long long) v.i); sb_puts(b, tmp); break;
        case V_DBL: { char *s = fmt_double(v.d); sb_puts(b, s); free(s); break; }
        case V_STR:
            if (debug) desc_str_debug(b, v);
            else sb_put(b, vs(v), (size_t) vslen(v));
            break;
        case V_ARR: case V_SET: {
            sb_puts(b, "[");
            if (v.t == V_ARR) {
                Arr *a = (Arr *) v.o;
                for (int64_t i = 0; i < a->n; i++) { if (i) sb_puts(b, ", "); desc_into(b, a->v[i], 1); }
            } else {
                Dict *d = (Dict *) v.o;
                for (int64_t i = 0; i < d->n; i++) { if (i) sb_puts(b, ", "); desc_into(b, d->k[i], 1); }
            }
            sb_puts(b, "]");
            break;
        }
        case V_DICT: {
            Dict *d = (Dict *) v.o;
            if (!d->n) { sb_puts(b, "[:]"); break; }
            sb_puts(b, "[");
            for (int64_t i = 0; i < d->n; i++) {
                if (i) sb_puts(b, ", ");
                desc_into(b, d->k[i], 1);
                sb_puts(b, ": ");
                desc_into(b, d->v[i], 1);
            }
            sb_puts(b, "]");
            break;
        }
        case V_TUPLE: {
            Tuple *t = (Tuple *) v.o;
            sb_puts(b, "(");
            for (int i = 0; i < t->n; i++) {
                if (i) sb_puts(b, ", ");
                if (t->labels && t->labels[i]) { sb_puts(b, t->labels[i]); sb_puts(b, ": "); }
                desc_into(b, t->v[i], 1);
            }
            sb_puts(b, ")");
            break;
        }
        case V_FUNC: sb_puts(b, "(Function)"); break;
        case V_TYPE: sb_puts(b, v.ty->name); break;
        case V_RANGE: {
            Range *r = (Range *) v.o;
            if (r->has_lo) desc_into(b, r->lo, 0);
            sb_puts(b, r->closed ? "..." : "..<");
            if (r->has_hi) desc_into(b, r->hi, 0);
            break;
        }
        case V_INST: {
            if (user_desc(b, v)) break;
            Inst *in = (Inst *) v.o;
            if (in->ty->kind == TD_CLASS) { sb_puts(b, g_module); sb_puts(b, "."); sb_puts(b, in->ty->name); break; }
            sb_puts(b, in->ty->name);
            sb_puts(b, "(");
            for (int i = 0; i < in->n && i < in->ty->nprops; i++) {
                if (i) sb_puts(b, ", ");
                sb_puts(b, in->ty->props[i].name);
                sb_puts(b, ": ");
                desc_into(b, in->f[i], 1);
            }
            sb_puts(b, ")");
            break;
        }
        case V_ENUM: {
            if (user_desc(b, v)) break;
            EnumV *e = (EnumV *) v.o;
            Case *c = &e->ty->cases[e->ci];
            if (debug) { sb_puts(b, g_module); sb_puts(b, "."); sb_puts(b, e->ty->name); sb_puts(b, "."); }
            sb_puts(b, c->name);
            if (e->n) {
                sb_puts(b, "(");
                for (int i = 0; i < e->n; i++) {
                    if (i) sb_puts(b, ", ");
                    if (c->alabels && c->alabels[i]) { sb_puts(b, c->alabels[i]); sb_puts(b, ": "); }
                    desc_into(b, e->v[i], 1);
                }
                sb_puts(b, ")");
            }
            break;
        }
    }
}
char *vdesc(Value v, int debug) {
    SB b = {0};
    sb_puts(&b, "");
    desc_into(&b, v, debug);
    return b.s;
}

const char *type_name_of(Value v) {
    switch (v.t) {
        case V_NIL: return "nil";
        case V_BOOL: return "Bool";
        case V_INT: return "Int";
        case V_DBL: return "Double";
        case V_STR: return v.ch ? "Character" : "String";
        case V_ARR: return "Array";
        case V_DICT: return "Dictionary";
        case V_SET: return "Set";
        case V_TUPLE: return "タプル";
        case V_FUNC: return "関数";
        case V_INST: return ((Inst *) v.o)->ty->name;
        case V_ENUM: return ((EnumV *) v.o)->ty->name;
        case V_TYPE: return "型";
        case V_RANGE: return "Range";
    }
    return "?";
}

/* ---------------------------------------------------------------- 名前の置き場 */

Env *env_new(Env *parent) {
    Env *e = xmalloc(sizeof(Env));
    e->h.rc = 1;
    e->parent = parent;
    return e;
}
void env_def(Env *e, const char *name, Value v, int isconst) {
    for (int i = 0; i < e->n; i++)
        if (e->names[i] == name) { vset(&e->vals[i], v); e->isconst[i] = (uint8_t) isconst; return; }
    if (e->n == e->cap) {
        e->cap = e->cap ? e->cap * 2 : 4;
        e->names = xrealloc(e->names, sizeof(char *) * (size_t) e->cap);
        e->vals = xrealloc(e->vals, sizeof(Value) * (size_t) e->cap);
        e->isconst = xrealloc(e->isconst, (size_t) e->cap);
    }
    e->names[e->n] = name;
    e->vals[e->n] = v;
    e->isconst[e->n] = (uint8_t) isconst;
    e->n++;
}
Value *env_find(Env *e, const char *name, int *isconst) {
    for (; e; e = e->parent)
        for (int i = e->n - 1; i >= 0; i--)
            if (e->names[i] == name) { if (isconst) *isconst = e->isconst[i]; return &e->vals[i]; }
    return NULL;
}
void env_drop(Env *e) {
    if (!e || e->captured) return;
    for (int i = 0; i < e->n; i++) vdrop(e->vals[i]);
    free(e->names);
    free(e->vals);
    free(e->isconst);
    free(e);
}
