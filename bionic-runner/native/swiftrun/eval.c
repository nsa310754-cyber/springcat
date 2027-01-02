/* swiftrun: 文の木をたどって動かす */
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sw.h"

const char *g_file = "main.swift";
const char *g_module = "main";
Type *T_Int, *T_Double, *T_String, *T_Bool, *T_Array, *T_Dict, *T_Set, *T_Character;

enum { X_NORMAL, X_BREAK, X_CONTINUE, X_RETURN, X_FALL };

typedef struct Frame { Type *owner; FuncDef *fd; struct Frame *up; } Frame;
typedef struct Handler { jmp_buf jb; Frame *fr; struct Handler *up; } Handler;

static Env *G;
static Frame *g_fr;
static Handler *g_h;
static Value g_thrown;
static Value g_ret;
static const char *g_label;
static int g_line;
static int g_lv_nil;
static int g_init_fail;
static Prop *g_obs;
static TypeAnn *g_hint_ta;
static int g_bind_var;
static Type *g_hint_ty;

static const char *S_self, *S_init, *S_error, *S_newValue, *S_oldValue, *S_subscript, *S_rawValue, *S_allCases,
    *S_default, *S_some, *S_none, *S_swap, *S_description, *S_localized, *S_underscore, *S_dollar[10];

static Type **types;
static int ntypes;

_Noreturn void fatal(int line, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fflush(stdout);
    fprintf(stderr, "%s:%d: 実行エラー: ", g_file, line ? line : g_line);
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    exit(1);
}

static Value eval(Node *n, Env *e);
static int exec(Node *s, Env *e);
static int exec_block(Node *b, Env *e, int newscope);
static Value construct(Type *t, int argc, Value *argv, const char **labels, Node **refs, Env *cenv, int line);
static Value get_member(Value recv, const char *name, int line, Type *from);
static int match_pattern(Node *p, Value v, Env *e);
static void assign(Node *t, Value v, Env *e, int line);
static Value *lval_slot(Node *n, Env *e, int line);
Value binop(const char *op, Value a, Value b, int line);

/* ---------------------------------------------------------------- 型の登録と、探す */

static Type *type_new(int kind, const char *name) {
    Type *t = xmalloc(sizeof(Type));
    t->kind = kind;
    t->name = name;
    t->statics = env_new(NULL);
    t->statics->captured = 1;
    t->defenv = G;
    return t;
}
static void type_register(Type *t) {
    types = xrealloc(types, sizeof(Type *) * (size_t) (ntypes + 1));
    types[ntypes++] = t;
}
static void type_add_proto(Type *t, const char *p) {
    t->protos = xrealloc(t->protos, sizeof(char *) * (size_t) (t->nproto + 1));
    t->protos[t->nproto++] = intern(p);
}
Type *find_type(const char *name) {
    for (int i = ntypes - 1; i >= 0; i--) if (types[i]->name == name) return types[i];
    static const char *ints[] = {"Int64", "Int32", "Int16", "Int8", "UInt", "UInt64", "UInt32", "UInt16", "UInt8", NULL};
    static const char *dbls[] = {"Float", "CGFloat", "Float64", "Float32", "Float80", "TimeInterval", NULL};
    for (int i = 0; ints[i]; i++) if (!strcmp(name, ints[i])) return T_Int;
    for (int i = 0; dbls[i]; i++) if (!strcmp(name, dbls[i])) return T_Double;
    if (!strcmp(name, "Substring")) return T_String;
    return NULL;
}
Type *builtin_type_of(Value v) {
    switch (v.t) {
        case V_INT: return T_Int;
        case V_DBL: return T_Double;
        case V_STR: return v.ch == 1 ? T_Character : T_String;
        case V_BOOL: return T_Bool;
        case V_ARR: return T_Array;
        case V_DICT: return T_Dict;
        case V_SET: return T_Set;
        case V_INST: return ((Inst *) v.o)->ty;
        case V_ENUM: return ((EnumV *) v.o)->ty;
        default: return NULL;
    }
}
static Type *ta_type(TypeAnn *ta) {
    while (ta && ta->k == TA_OPT) ta = ta->a;
    if (!ta) return NULL;
    switch (ta->k) {
        case TA_ARR: return T_Array;
        case TA_DICT: return T_Dict;
        case TA_SET: return T_Set;
        case TA_NAMED: return ta->name ? find_type(ta->name) : NULL;
        default: return NULL;
    }
}

static int prop_index(Type *t, const char *name) {
    for (int i = t->nprops - 1; i >= 0; i--) if (t->props[i].name == name) return i;
    return -1;
}
static Func *meth_in(Func **m, int n, const char *name) {
    for (int i = 0; i < n; i++) if (m[i]->name == name) return m[i];
    return NULL;
}
static Prop *comp_in(Prop *p, int n, const char *name) {
    for (int i = 0; i < n; i++) if (p[i].name == name) return &p[i];
    return NULL;
}
/* 型 → 親 → 守る約束 (protocol) の拡張 の順で探す */
static Func *find_method2(Type *t, const char *name, int stat, int depth) {
    if (!t || depth > 8) return NULL;
    for (Type *x = t; x; x = x->super) {
        Func *f = stat ? meth_in(x->smeth, x->nsmeth, name) : meth_in(x->meth, x->nmeth, name);
        if (f) return f;
    }
    for (Type *x = t; x; x = x->super)
        for (int i = 0; i < x->nproto; i++) {
            Type *p = find_type(x->protos[i]);
            if (p && p != x) { Func *f = find_method2(p, name, stat, depth + 1); if (f) return f; }
        }
    return NULL;
}
static Func *find_method(Type *t, const char *name) { return find_method2(t, name, 0, 0); }
Func *find_static_method(Type *t, const char *name) { return find_method2(t, name, 1, 0); }
static Prop *find_comp2(Type *t, const char *name, Type **owner, int stat, int depth) {
    if (!t || depth > 8) return NULL;
    for (Type *x = t; x; x = x->super) {
        Prop *p = stat ? comp_in(x->scomp, x->nscomp, name) : comp_in(x->comp, x->ncomp, name);
        if (p) { if (owner) *owner = x; return p; }
    }
    for (Type *x = t; x; x = x->super)
        for (int i = 0; i < x->nproto; i++) {
            Type *p = find_type(x->protos[i]);
            if (p && p != x) { Prop *r = find_comp2(p, name, owner, stat, depth + 1); if (r) return r; }
        }
    return NULL;
}
int find_comp(Type *t, const char *name, Prop **out) {
    Prop *p = find_comp2(t, name, NULL, 0, 0);
    if (out) *out = p;
    return p != NULL;
}
static int case_index(Type *t, const char *name) {
    for (int i = 0; i < t->ncase; i++) if (t->cases[i].name == name) return i;
    return -1;
}

/* ---------------------------------------------------------------- 型の合う・合わない */

static int proto_has(Type *t, const char *name, int depth) {
    if (depth > 8) return 0;
    for (Type *x = t; x; x = x->super) {
        if (x->name == name) return 1;
        for (int i = 0; i < x->nproto; i++) {
            if (x->protos[i] == name) return 1;
            Type *p = find_type(x->protos[i]);
            if (p && p != x && proto_has(p, name, depth + 1)) return 1;
        }
    }
    return 0;
}
static int name_matches(Value v, const char *name) {
    if (!strcmp(name, "Any")) return 1;
    Type *bt = find_type(name);
    if (bt == T_Int) return v.t == V_INT;
    if (bt == T_Double) return v.t == V_DBL;
    if (bt == T_String) return v.t == V_STR && v.ch != 1;
    if (bt == T_Character) return v.t == V_STR && v.ch == 1;
    if (bt == T_Bool) return v.t == V_BOOL;
    if (bt == T_Array) return v.t == V_ARR;
    if (bt == T_Dict) return v.t == V_DICT;
    if (bt == T_Set) return v.t == V_SET;
    if (v.t == V_INST || v.t == V_ENUM) {
        Type *t = builtin_type_of(v);
        if (!strcmp(name, "AnyObject")) return t->kind == TD_CLASS;
        if (!strcmp(name, "Error")) return 1;
        return proto_has(t, name, 0);
    }
    if (!strcmp(name, "Equatable") || !strcmp(name, "Hashable") || !strcmp(name, "CustomStringConvertible")) return v.t != V_FUNC && v.t != V_NIL;
    if (!strcmp(name, "Comparable")) return v.t == V_INT || v.t == V_DBL || v.t == V_STR;
    if (!strcmp(name, "Numeric") || !strcmp(name, "SignedNumeric")) return v.t == V_INT || v.t == V_DBL;
    if (!strcmp(name, "BinaryInteger") || !strcmp(name, "FixedWidthInteger") || !strcmp(name, "SignedInteger")) return v.t == V_INT;
    if (!strcmp(name, "FloatingPoint") || !strcmp(name, "BinaryFloatingPoint")) return v.t == V_DBL;
    if (!strcmp(name, "StringProtocol")) return v.t == V_STR;
    if (!strcmp(name, "Sequence") || !strcmp(name, "Collection")) return v.t == V_ARR || v.t == V_STR || v.t == V_DICT || v.t == V_SET || v.t == V_RANGE;
    if (bt && v.t != V_INST && v.t != V_ENUM) return 0;
    return 0;
}
int type_matches(Value v, TypeAnn *ta) {
    if (!ta) return 1;
    switch (ta->k) {
        case TA_OPT: return v.t == V_NIL || type_matches(v, ta->a);
        case TA_ARR: {
            if (v.t != V_ARR) return 0;
            Arr *a = (Arr *) v.o;
            for (int64_t i = 0; i < a->n; i++) if (!type_matches(a->v[i], ta->a)) return 0;
            return 1;
        }
        case TA_DICT: return v.t == V_DICT;
        case TA_SET: return v.t == V_SET;
        case TA_TUPLE: return v.t == V_TUPLE;
        case TA_FUNC: return v.t == V_FUNC;
        case TA_NAMED: return ta->name && name_matches(v, ta->name);
        default: return 1;
    }
}
static Value arr_to_set(Value v) {
    Arr *a = (Arr *) v.o;
    Dict *d = dict_new();
    for (int64_t i = 0; i < a->n; i++) dict_set(d, vref(a->v[i]), NILV);
    vdrop(v);
    return vdict(d, 1);
}
Value coerce(Value v, TypeAnn *ta) {
    if (!ta) return v;
    switch (ta->k) {
        case TA_OPT:
            if (v.t == V_NIL) return v;
            v = coerce(v, ta->a);
            v.opt = 1;
            return v;
        case TA_NAMED: {
            if (!ta->name) return v;
            Type *t = find_type(ta->name);
            if (t == T_Double && v.t == V_INT) return vdbl((double) v.i);
            if (t == T_Character && v.t == V_STR) { v.ch = 1; return v; }
            if (t == T_String && v.t == V_STR) { v.ch = 0; return v; }
            if (t == T_Set && v.t == V_ARR) return arr_to_set(v);
            return v;
        }
        case TA_SET:
            if (v.t == V_ARR) v = arr_to_set(v);
            if (v.t == V_SET && ta->a) {
                Dict *d = (Dict *) v.o;
                Type *et = ta_type(ta->a);
                if (et == T_Double || et == T_Character)
                    for (int64_t i = 0; i < d->n; i++) d->k[i] = coerce(d->k[i], ta->a);
                if (et == T_Double || et == T_Character) { free(d->ix); d->ix = NULL; }
            }
            return v;
        case TA_ARR: {
            if (v.t != V_ARR || !ta->a) return v;
            Arr *a = (Arr *) v.o;
            if (!a->n) return v;
            Type *et = ta_type(ta->a);
            int need = et == T_Double || et == T_Character || et == T_Set || ta->a->k == TA_ARR || ta->a->k == TA_SET || ta->a->k == TA_OPT || ta->a->k == TA_DICT;
            if (!need) return v;
            v = make_unique(&v);
            a = (Arr *) v.o;
            for (int64_t i = 0; i < a->n; i++) a->v[i] = coerce(a->v[i], ta->a);
            return v;
        }
        case TA_DICT: {
            if (v.t != V_DICT || !ta->b) return v;
            Dict *d = (Dict *) v.o;
            Type *et = ta_type(ta->b), *kt = ta_type(ta->a);
            int need = et == T_Double || et == T_Character || ta->b->k == TA_ARR || ta->b->k == TA_SET || kt == T_Character || kt == T_Double;
            if (!need || !d->n) return v;
            v = make_unique(&v);
            d = (Dict *) v.o;
            for (int64_t i = 0; i < d->n; i++) { d->v[i] = coerce(d->v[i], ta->b); d->k[i] = coerce(d->k[i], ta->a); }
            free(d->ix);
            d->ix = NULL;
            return v;
        }
        default: return v;
    }
}

/* ---------------------------------------------------------------- 投げる (throw) */

void throw_value(Value v) {
    if (!g_h) {
        char *d = vdesc(v, 1);
        fatal(g_line, "エラーが投げられ (throw)、どこでも受け止められませんでした: %s", d);
    }
    g_thrown = v;
    longjmp(g_h->jb, 1);
}

/* ---------------------------------------------------------------- 関数を呼ぶ */

static Func *func_new(FuncDef *fd, Env *env, Type *owner, const char *name) {
    Func *f = xmalloc(sizeof(Func));
    f->h.rc = 1;
    f->h.t = V_FUNC;
    f->fd = fd;
    f->env = env;
    f->owner = owner;
    f->name = name;
    return f;
}
static Value bound(Func *m, Value self) {
    Func *f = func_new(m->fd, m->env, m->owner, m->name);
    f->nat = m->nat;
    f->data = m->data;
    f->self = vref(self);
    f->has_self = 1;
    return vobj(V_FUNC, f);
}
static void capture(Env *e) { for (; e; e = e->parent) e->captured = 1; }

static int label_eq(const char *a, const char *b) { return a == b; }

/* 引数の名前と数が合うか (選ぶため) */
static int args_fit(FuncDef *fd, int argc, const char **labels, Value *argv, int strict) {
    if (fd->is_closure) return fd->np < 0 || fd->np == argc || (fd->np > 1 && argc == 1);
    int ai = 0;
    for (int i = 0; i < fd->np; i++) {
        Param *p = &fd->p[i];
        if (p->variadic) {
            if (ai < argc && label_eq(labels ? labels[ai] : NULL, p->label)) {
                ai++;
                while (ai < argc && !(labels && labels[ai])) ai++;
            }
            continue;
        }
        if (ai < argc && label_eq(labels ? labels[ai] : NULL, p->label)) {
            if (strict && argv && p->ta && !p->inout) {
                Value a = argv[ai];
                Type *pt = ta_type(p->ta);
                if (p->ta->k == TA_NAMED && pt && pt->kind < 0 && a.t != V_NIL) {
                    if (pt == T_Double ? (a.t != V_DBL && a.t != V_INT) : !type_matches(a, p->ta)) return 0;
                } else if (p->ta->k == TA_NAMED && pt && pt->kind >= 0 && pt->kind != TD_PROTOCOL && (a.t == V_INST || a.t == V_ENUM)) {
                    if (!type_matches(a, p->ta)) return 0;
                } else if (p->ta->k == TA_ARR && a.t != V_ARR) return 0;
            }
            ai++;
            continue;
        }
        if (p->def) continue;
        return 0;
    }
    return ai == argc;
}
static Func *choose(Func *f, int argc, const char **labels, Value *argv) {
    if (!f->next || !f->fd) return f;
    for (Func *x = f; x; x = x->next) if (x->fd && args_fit(x->fd, argc, labels, argv, 1)) return x;
    for (Func *x = f; x; x = x->next) if (x->fd && args_fit(x->fd, argc, labels, argv, 0)) return x;
    return f;
}

static void bind_params(FuncDef *fd, Env *fe, int argc, Value *argv, const char **labels, int line) {
    if (fd->is_closure) {
        if (fd->np < 0) {
            for (int i = 0; i < argc && i < 10; i++) env_def(fe, S_dollar[i], vref(argv[i]), 1);
            if (argc == 1 && argv[0].t == V_TUPLE) { /* {$0 + $1} を組 1 つで呼んだとき */
                Tuple *t = (Tuple *) argv[0].o;
                for (int i = 1; i < t->n && i < 10; i++) env_def(fe, S_dollar[i], vref(t->v[i]), 1);
            }
            return;
        }
        if (fd->np > 1 && argc == 1 && argv[0].t == V_TUPLE && ((Tuple *) argv[0].o)->n == fd->np) {
            Tuple *t = (Tuple *) argv[0].o;
            for (int i = 0; i < fd->np; i++) if (fd->p[i].name != S_underscore) env_def(fe, fd->p[i].name, coerce(vref(t->v[i]), fd->p[i].ta), 1);
            return;
        }
        for (int i = 0; i < fd->np; i++) {
            Value v = i < argc ? vref(argv[i]) : NILV;
            if (fd->p[i].name != S_underscore) env_def(fe, fd->p[i].name, coerce(v, fd->p[i].ta), 1);
            else vdrop(v);
        }
        return;
    }
    int ai = 0;
    for (int i = 0; i < fd->np; i++) {
        Param *p = &fd->p[i];
        const char *al = ai < argc && labels ? labels[ai] : NULL;
        Value v;
        if (p->variadic) {
            Arr *a = arr_new(4);
            if (ai < argc && label_eq(al, p->label)) {
                TypeAnn *et = p->ta;
                arr_push(a, coerce(vref(argv[ai++]), et));
                while (ai < argc && !(labels && labels[ai])) arr_push(a, coerce(vref(argv[ai++]), et));
            }
            v = varr(a);
        } else if (ai < argc && label_eq(al, p->label)) {
            v = coerce(vref(argv[ai++]), p->ta);
        } else if (p->def) {
            TypeAnn *sh = g_hint_ta;
            g_hint_ta = p->ta;
            v = coerce(eval(p->def, fe), p->ta);
            g_hint_ta = sh;
        } else if (ai < argc && !al && !p->label) {
            v = coerce(vref(argv[ai++]), p->ta);
        } else {
            if (p->label) fatal(line, "%s の引数 %s: が要ります", fd->name ? fd->name : "関数", p->label);
            fatal(line, "%s の引数が足りません", fd->name ? fd->name : "関数");
        }
        env_def(fe, p->name, v, !p->inout);
    }
    if (ai < argc) {
        if (labels && labels[ai]) fatal(line, "%s に %s: という引数はありません", fd->name ? fd->name : "関数", labels[ai]);
        fatal(line, "%s の引数が多すぎます", fd->name ? fd->name : "関数");
    }
}

static int single_expr(Node *body) { return body && body->n == 1 && body->list[0]->k == S_EXPR; }

/* 関数の本体を動かす。self はもらう。self_out があれば、終わったときの self を返す */
static Value run_fd(FuncDef *fd, Type *owner, Env *defenv, int has_self, Value self, Value *self_out, int argc, Value *argv,
                    const char **labels, Node **refs, Env *cenv, int line) {
    Env *fe = env_new(defenv);
    fe->fnscope = 1;
    if (has_self) env_def(fe, S_self, self, 0);
    bind_params(fd, fe, argc, argv, labels, line);
    Frame fr = {owner, fd, g_fr};
    g_fr = &fr;
    Value r = NILV;
    if (!fd->body) fatal(line, "%s には中身がありません", fd->name ? fd->name : "関数");
    int implicit = single_expr(fd->body) && !fd->is_init;
    if (implicit) {
        TypeAnn *sh = g_hint_ta;
        g_hint_ta = fd->ret;
        g_line = fd->body->list[0]->line;
        r = eval(fd->body->list[0]->a, fe);
        g_hint_ta = sh;
    } else {
        int st = exec_block(fd->body, fe, 0);
        if (st == X_RETURN) { r = g_ret; g_ret = NILV; }
        else if (st == X_BREAK || st == X_CONTINUE) fatal(line, "break・continue がループの外にあります");
    }
    g_fr = fr.up;
    if (fd->ret) r = coerce(r, fd->ret);
    /* inout の引数を、呼んだ側に書きもどす */
    if (refs && !fd->is_closure) {
        int ai = 0;
        for (int i = 0; i < fd->np && ai < argc; i++) {
            Param *p = &fd->p[i];
            if (!label_eq(labels ? labels[ai] : NULL, p->label) && p->def) continue;
            if (p->inout && refs[ai]) {
                Value *sv = env_find(fe, p->name, NULL);
                assign(refs[ai], vref(*sv), cenv, line);
            }
            ai++;
        }
    }
    if (self_out) {
        Value *sp = env_find(fe, S_self, NULL);
        *self_out = *sp;
        *sp = NILV;
    }
    env_drop(fe);
    return r;
}

static Value native_keypath(Value self, int argc, Value *argv, const char **labels, int line);
static Value native_opfunc(Value self, int argc, Value *argv, const char **labels, int line);
static Value unop(const char *op, Value a, int line);
static Value enum_case(Type *t, int ci, int argc, Value *argv, int line);
static Value invoke(Func *f, int has_self, Value self, Value *self_out, int argc, Value *argv, const char **labels,
                    Node **refs, Env *cenv, int line) {
    if (f->nat == native_keypath) {
        if (has_self) vdrop(self);
        if (argc < 1) fatal(line, "キーパス (\\.名前) には値が 1 つ要ります");
        Node *kp = f->data;
        Value v = vref(argv[0]);
        for (int i = 0; i < kp->n; i++) { Value nv = get_member(v, kp->labels[i], line, NULL); vdrop(v); v = nv; }
        return v;
    }
    if (f->nat == native_opfunc) {
        if (has_self) vdrop(self);
        if (argc == 2) return binop(f->name, argv[0], argv[1], line);
        if (argc == 1) return unop(f->name, argv[0], line);
        fatal(line, "演算子 %s の引数の数がちがいます", f->name);
    }
    if (f->nat) {
        Value r = f->nat(has_self ? self : NILV, argc, argv, labels, line);
        if (has_self) vdrop(self);
        return r;
    }
    if (!f->fd) {
        if (has_self) vdrop(self);
        if (f->data) return enum_case(f->owner, (int) (intptr_t) f->data - 1, argc, argv, line);
        return construct(f->owner, argc, argv, labels, refs, cenv, line);
    }
    return run_fd(f->fd, f->owner, f->env, has_self, self, self_out, argc, argv, labels, refs, cenv, line);
}

Value call_value(Value fv, int argc, Value *argv, const char **labels, int line) {
    if (fv.t == V_FUNC) {
        Func *f = choose((Func *) fv.o, argc, labels, argv);
        return invoke(f, f->has_self, f->has_self ? vref(f->self) : NILV, NULL, argc, argv, labels, NULL, NULL, line);
    }
    if (fv.t == V_TYPE) return construct(fv.ty, argc, argv, labels, NULL, NULL, line);
    fatal(line, "%s は呼べません (関数ではありません)", type_name_of(fv));
}

Value call_method_name(Value recv, const char *name, int argc, Value *argv, const char **labels, int line) {
    if (argc < 0) return get_member(recv, name, line, NULL);
    Type *t = builtin_type_of(recv);
    Func *m = t ? find_method(t, name) : NULL;
    if (m) return invoke(choose(m, argc, labels, argv), 1, vref(recv), NULL, argc, argv, labels, NULL, NULL, line);
    Value out;
    if (lib_method(NULL, recv, name, argc, argv, labels, &out, line)) return out;
    Value f = get_member(recv, name, line, NULL);
    Value r = call_value(f, argc, argv, labels, line);
    vdrop(f);
    return r;
}

/* reduce(into:) のため: 1 つめの引数を inout として呼ぶ */
void call_inout0(Value fv, Value *acc, Value x, int line) {
    if (fv.t != V_FUNC || !((Func *) fv.o)->fd) fatal(line, "reduce(into:) にはクロージャが要ります");
    Func *f = (Func *) fv.o;
    FuncDef *fd = f->fd;
    Env *fe = env_new(f->env);
    fe->fnscope = 1;
    const char *n0 = fd->np < 0 ? S_dollar[0] : fd->np > 0 ? fd->p[0].name : S_underscore;
    const char *n1 = fd->np < 0 ? S_dollar[1] : fd->np > 1 ? fd->p[1].name : S_underscore;
    env_def(fe, n0, *acc, 0);
    *acc = NILV;
    env_def(fe, n1, vref(x), 1);
    Frame fr = {f->owner, fd, g_fr};
    g_fr = &fr;
    if (single_expr(fd->body)) vdrop(eval(fd->body->list[0]->a, fe));
    else { int st = exec_block(fd->body, fe, 0); if (st == X_RETURN) { vdrop(g_ret); g_ret = NILV; } }
    g_fr = fr.up;
    Value *s = env_find(fe, n0, NULL);
    *acc = *s;
    *s = NILV;
    env_drop(fe);
}

/* ---------------------------------------------------------------- 物を作る */

static Value prop_default(Type *t, Prop *p) {
    if (p->lazy) { Value v = NILV; v.opt = 2; return v; }
    if (!p->init) return NILV;
    TypeAnn *sh = g_hint_ta;
    g_hint_ta = p->ta;
    Value v = coerce(eval(p->init, t->defenv), p->ta);
    g_hint_ta = sh;
    return v;
}
static Inst *new_instance(Type *t) {
    Inst *in = inst_new(t, t->nprops);
    for (int i = 0; i < t->nprops; i++) in->f[i] = prop_default(t, &t->props[i]);
    return in;
}
static Func *find_init(Type *t, int argc, const char **labels, Value *argv) {
    Func *f = meth_in(t->meth, t->nmeth, S_init);
    if (!f && t->kind == TD_CLASS) {
        for (Type *x = t->super; x && !f; x = x->super) f = meth_in(x->meth, x->nmeth, S_init);
    }
    if (!f) {
        /* 拡張 (extension) の init は meth に入っている。約束の拡張の init も見る */
        f = find_method(t, S_init);
    }
    if (!f) return NULL;
    return choose(f, argc, labels, argv);
}

static Value enum_case(Type *t, int ci, int argc, Value *argv, int line) {
    Case *c = &t->cases[ci];
    if (argc != c->nassoc && !(c->nassoc > 1 && argc == 1 && argv[0].t == V_TUPLE))
        fatal(line, "%s.%s の値の数がちがいます (%d 個要ります)", t->name, c->name, c->nassoc);
    EnumV *ev = enumv_new(t, ci, c->nassoc);
    if (argc == c->nassoc) for (int i = 0; i < argc; i++) ev->v[i] = vref(argv[i]);
    else { Tuple *tu = (Tuple *) argv[0].o; for (int i = 0; i < c->nassoc && i < tu->n; i++) ev->v[i] = vref(tu->v[i]); }
    return vobj(V_ENUM, ev);
}

static Value construct(Type *t, int argc, Value *argv, const char **labels, Node **refs, Env *cenv, int line) {
    if (t->kind < 0) {
        int ok = 0;
        Func *ui = find_method(t, S_init); /* extension Int { init(…) } */
        if (ui && ui->fd && args_fit(ui->fd, argc, labels, argv, 1)) {
            Value out = NILV;
            Value r = run_fd(ui->fd, t, ui->env, 1, NILV, &out, argc, argv, labels, refs, cenv, line);
            vdrop(r);
            return out;
        }
        Value v = lib_construct(t, argc, argv, labels, line, &ok);
        if (!ok) fatal(line, "%s をこの引数では作れません", t->name);
        return v;
    }
    if (t->kind == TD_PROTOCOL) fatal(line, "%s は約束 (protocol) なので作れません", t->name);
    if (t->kind == TD_ENUM) {
        Func *ini = find_init(t, argc, labels, argv);
        if (ini) {
            Value out = NILV;
            g_init_fail = 0;
            Value r = run_fd(ini->fd, t, ini->env, 1, NILV, &out, argc, argv, labels, refs, cenv, line);
            vdrop(r);
            if (g_init_fail || out.t == V_NIL) { g_init_fail = 0; vdrop(out); return NILV; }
            return out;
        }
        if (argc == 1 && labels && labels[0] == S_rawValue) {
            for (int i = 0; i < t->ncase; i++)
                if (veq(t->cases[i].raw, argv[0])) { Value v = enum_case(t, i, 0, NULL, line); v.opt = 1; return v; }
            return NILV;
        }
        fatal(line, "%s は %s.case の形で作ります", t->name, t->name);
    }
    Inst *in = new_instance(t);
    Value self = vobj(V_INST, in);
    Func *ini = find_init(t, argc, labels, argv);
    if (ini) {
        Value out = NILV;
        g_init_fail = 0;
        Value r = run_fd(ini->fd, ini->owner, ini->env, 1, self, &out, argc, argv, labels, refs, cenv, line);
        vdrop(r);
        if (g_init_fail) { g_init_fail = 0; vdrop(out); return NILV; }
        if (ini->fd->failable) out.opt = 1;
        return out;
    }
    if (t->kind == TD_CLASS) {
        if (argc) fatal(line, "クラス %s に init がありません", t->name);
        return self;
    }
    /* 構造体のメンバーごとの init */
    int ai = 0;
    for (int i = 0; i < t->nprops; i++) {
        Prop *p = &t->props[i];
        if (ai < argc && labels && labels[ai] == p->name) {
            vset(&in->f[i], coerce(vref(argv[ai]), p->ta));
            ai++;
        } else if (!p->init && !(p->ta && p->ta->k == TA_OPT) && !p->lazy) {
            fatal(line, "%s を作るには %s: が要ります", t->name, p->name);
        }
    }
    if (ai < argc) {
        if (labels && labels[ai]) fatal(line, "%s に %s という性質はありません (または順番がちがいます)", t->name, labels[ai]);
        fatal(line, "%s を作るときは 名前: 値 の形で書きます", t->name);
    }
    return self;
}

/* ---------------------------------------------------------------- static の性質 */

static Value *static_slot(Type *t, const char *name, int line) {
    for (Type *x = t; x; x = x->super) {
        for (int i = 0; i < x->statics->n; i++) if (x->statics->names[i] == name) return &x->statics->vals[i];
        for (int i = 0; i < x->nscomp; i++) {
            Prop *p = &x->scomp[i];
            if (p->name != name || p->get) continue;
            /* 初めて使うときに作る */
            Env *se = env_new(x->defenv);
            se->fnscope = 1;
            env_def(se, S_self, vtype(x), 1);
            TypeAnn *sh = g_hint_ta;
            g_hint_ta = p->ta;
            Value v = p->init ? coerce(eval(p->init, se), p->ta) : NILV;
            g_hint_ta = sh;
            env_drop(se);
            env_def(x->statics, name, v, p->is_let);
            return &x->statics->vals[x->statics->n - 1];
        }
    }
    (void) line;
    return NULL;
}

static Value static_get(Type *t, const char *name, int line, int quiet, int *found) {
    if (found) *found = 1;
    if (name == S_self) return vtype(t);
    if (t->kind == TD_ENUM) {
        int ci = case_index(t, name);
        if (ci >= 0) {
            if (t->cases[ci].nassoc == 0) return enum_case(t, ci, 0, NULL, line);
            Func *f = func_new(NULL, NULL, t, name);
            f->data = (void *) (intptr_t) (ci + 1);
            return vobj(V_FUNC, f);
        }
        if (name == S_allCases) {
            Arr *a = arr_new(t->ncase);
            for (int i = 0; i < t->ncase; i++) if (!t->cases[i].nassoc) arr_push(a, enum_case(t, i, 0, NULL, line));
            return varr(a);
        }
    }
    Value *s = static_slot(t, name, line);
    if (s) return vref(*s);
    Type *ow = NULL;
    Prop *p = find_comp2(t, name, &ow, 1, 0);
    if (p && p->get) return run_fd(p->get, ow, ow->defenv, 1, vtype(t), NULL, 0, NULL, NULL, NULL, NULL, line);
    Func *m = find_static_method(t, name);
    if (m) return bound(m, vtype(t));
    if (name == S_init) return vobj(V_FUNC, func_new(NULL, NULL, t, name));
    Value out;
    if (lib_static(t, name, 0, NULL, NULL, &out, line, 0)) return out;
    if (found) *found = 0;
    if (quiet) return NILV;
    fatal(line, "%s に %s はありません", t->name, name);
}

/* ---------------------------------------------------------------- 性質を読む */

static Value lazy_get(Inst *in, int idx, int line) {
    Prop *p = &in->ty->props[idx];
    Env *se = env_new(in->ty->defenv);
    se->fnscope = 1;
    env_def(se, S_self, vref(vobj(V_INST, in)), 1);
    Value v = p->init ? coerce(eval(p->init, se), p->ta) : NILV;
    env_drop(se);
    vset(&in->f[idx], vref(v));
    (void) line;
    return v;
}

static Value get_member(Value recv, const char *name, int line, Type *from) {
    switch (recv.t) {
        case V_TYPE: return static_get(recv.ty, name, line, 0, NULL);
        case V_INST: {
            Inst *in = (Inst *) recv.o;
            int idx = prop_index(in->ty, name);
            if (idx >= 0 && !from) {
                if (in->f[idx].t == V_NIL && in->f[idx].opt == 2) return lazy_get(in, idx, line);
                return vref(in->f[idx]);
            }
            Type *t = from ? from : in->ty, *ow = NULL;
            Prop *p = find_comp2(t, name, &ow, 0, 0);
            if (p && p->get) return run_fd(p->get, ow, ow->defenv, 1, vref(recv), NULL, 0, NULL, NULL, NULL, NULL, line);
            if (idx >= 0) return vref(in->f[idx]);
            Func *m = find_method(t, name);
            if (m) return bound(m, recv);
            if (name == S_localized) return vstr_take(vdesc(recv, 0), (int64_t) strlen(vdesc(recv, 0)));
            if (!strcmp(name, "hashValue")) return vint((int64_t) vhash(recv));
            fatal(line, "%s に %s という性質はありません", in->ty->name, name);
        }
        case V_ENUM: {
            EnumV *ev = (EnumV *) recv.o;
            Type *t = from ? from : ev->ty, *ow = NULL;
            if (name == S_rawValue && ev->ty->raw_kind) return vref(ev->ty->cases[ev->ci].raw);
            Prop *p = find_comp2(t, name, &ow, 0, 0);
            if (p && p->get) return run_fd(p->get, ow, ow->defenv, 1, vref(recv), NULL, 0, NULL, NULL, NULL, NULL, line);
            Func *m = find_method(t, name);
            if (m) return bound(m, recv);
            if (name == S_localized) { char *d = vdesc(recv, 0); return vstr_take(d, (int64_t) strlen(d)); }
            if (!strcmp(name, "hashValue")) return vint((int64_t) vhash(recv));
            fatal(line, "%s に %s という性質はありません", ev->ty->name, name);
        }
        case V_TUPLE: {
            Tuple *tu = (Tuple *) recv.o;
            if (tu->labels) for (int i = 0; i < tu->n; i++) if (tu->labels[i] == name) return vref(tu->v[i]);
            if (name[0] >= '0' && name[0] <= '9') {
                int i = atoi(name);
                if (i < tu->n) return vref(tu->v[i]);
            }
            fatal(line, "組 (タプル) に %s はありません", name);
        }
        case V_NIL:
            fatal(line, "nil の %s を読もうとしました (? や ! で取り出してください)", name);
        default: break;
    }
    Type *bt = builtin_type_of(recv);
    if (bt) {
        Type *ow = NULL;
        Prop *p = find_comp2(bt, name, &ow, 0, 0);
        if (p && p->get) return run_fd(p->get, ow, ow->defenv, 1, vref(recv), NULL, 0, NULL, NULL, NULL, NULL, line);
        Func *m = find_method(bt, name);
        if (m) return bound(m, recv);
    }
    Value out;
    if (lib_member(recv, name, &out, line)) return out;
    fatal(line, "%s に %s という性質はありません", type_name_of(recv), name);
}

static int has_member(Value self, const char *name) {
    switch (self.t) {
        case V_INST: {
            Inst *in = (Inst *) self.o;
            return prop_index(in->ty, name) >= 0 || find_comp(in->ty, name, NULL) || find_method(in->ty, name);
        }
        case V_ENUM: { Type *t = ((EnumV *) self.o)->ty; return find_comp(t, name, NULL) || find_method(t, name) || (name == S_rawValue && t->raw_kind); }
        case V_TYPE: {
            Type *t = self.ty;
            if (t->kind == TD_ENUM && case_index(t, name) >= 0) return 1;
            for (Type *x = t; x; x = x->super) {
                for (int i = 0; i < x->statics->n; i++) if (x->statics->names[i] == name) return 1;
                if (comp_in(x->scomp, x->nscomp, name)) return 1;
            }
            return find_static_method(t, name) != NULL;
        }
        default: {
            Type *bt = builtin_type_of(self);
            return bt && (find_comp(bt, name, NULL) || find_method(bt, name));
        }
    }
}

/* 名前を探す。1: 変数 (slot)。2: self の性質 (sslot は self の場所)。0: なし */
static int resolve_id(const char *name, Env *e, Value **slot, Value **sslot, uint8_t **isconst) {
    for (Env *x = e; x; x = x->parent) {
        for (int i = x->n - 1; i >= 0; i--)
            if (x->names[i] == name) { *slot = &x->vals[i]; if (isconst) *isconst = &x->isconst[i]; return 1; }
        if (x->fnscope) {
            for (int i = 0; i < x->n; i++)
                if (x->names[i] == S_self) {
                    if (has_member(x->vals[i], name)) { *sslot = &x->vals[i]; return 2; }
                    break;
                }
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- 書きかえる場所 */

static int is_lvalue_node(Node *n) {
    return n->k == N_ID || n->k == N_SELF || n->k == N_MEMBER || n->k == N_INDEX || n->k == N_OPTWRAP || n->k == N_FORCE || n->k == N_SUPER;
}
static Value *self_slot(Env *e) { return env_find(e, S_self, NULL); }

static Value *field_slot(Value *b, const char *name, int line) {
    Value v = *b;
    if (v.t == V_INST) {
        v = make_unique(b);
        Inst *in = (Inst *) v.o;
        int idx = prop_index(in->ty, name);
        if (idx < 0) return NULL;
        if (in->f[idx].t == V_NIL && in->f[idx].opt == 2) vdrop(lazy_get(in, idx, line));
        return &in->f[idx];
    }
    if (v.t == V_TUPLE) {
        v = make_unique(b);
        Tuple *tu = (Tuple *) v.o;
        if (tu->labels) for (int i = 0; i < tu->n; i++) if (tu->labels[i] == name) return &tu->v[i];
        if (name[0] >= '0' && name[0] <= '9' && atoi(name) < tu->n) return &tu->v[atoi(name)];
        return NULL;
    }
    if (v.t == V_TYPE) return static_slot(v.ty, name, line);
    return NULL;
}

static int64_t to_index(Value v, int line) {
    if (v.t != V_INT) fatal(line, "添字 [ ] には Int が要ります (%s でした)", type_name_of(v));
    return v.i;
}

static Value *lval_slot(Node *n, Env *e, int line) {
    switch (n->k) {
        case N_ID: {
            Value *s = NULL, *ss = NULL;
            uint8_t *ic = NULL;
            int r = resolve_id(n->s, e, &s, &ss, &ic);
            if (r == 1) {
                int cls = s->t == V_INST && ((Inst *) s->o)->ty->kind == TD_CLASS;
                if (*ic == 1 && !cls) fatal(line, "let で作った %s は変えられません (var にしてください)", n->s);
                if (*ic == 2) *ic = 1;
                return s;
            }
            if (r == 2) return field_slot(ss, n->s, line);
            if (find_type(n->s)) return NULL;
            fatal(line, "%s という名前が見つかりません", n->s);
        }
        case N_SELF: case N_SUPER: return self_slot(e);
        case N_MEMBER: {
            Value *b = NULL;
            if (is_lvalue_node(n->a)) {
                b = lval_slot(n->a, e, line);
                if (!b && g_lv_nil) return NULL;
            }
            if (!b) {
                Value v = eval(n->a, e);
                if (v.t == V_INST && ((Inst *) v.o)->ty->kind == TD_CLASS) {
                    Inst *in = (Inst *) v.o;
                    int idx = prop_index(in->ty, n->s);
                    vdrop(v);
                    return idx >= 0 ? &in->f[idx] : NULL;
                }
                if (v.t == V_TYPE) return static_slot(v.ty, n->s, line);
                if (v.t == V_NIL && (n->flags & NF_CHAIN)) { g_lv_nil = 1; return NULL; }
                vdrop(v);
                return NULL;
            }
            if (b->t == V_NIL && (n->flags & NF_CHAIN)) { g_lv_nil = 1; return NULL; }
            return field_slot(b, n->s, line);
        }
        case N_INDEX: {
            Value *b = lval_slot(n->a, e, line);
            if (!b) return NULL;
            if (b->t == V_NIL && (n->flags & NF_CHAIN)) { g_lv_nil = 1; return NULL; }
            if (n->n < 1) return NULL;
            if (b->t == V_ARR) {
                Value iv = eval(n->list[0], e);
                if (iv.t != V_INT) { vdrop(iv); return NULL; }
                Value v = make_unique(b);
                Arr *a = (Arr *) v.o;
                if (iv.i < 0 || iv.i >= a->n) fatal(line, "配列の範囲の外です (添字 %lld・数 %lld)", (long long) iv.i, (long long) a->n);
                return &a->v[iv.i];
            }
            if (b->t == V_DICT) {
                Value k = eval(n->list[0], e);
                Value v = make_unique(b);
                Dict *d = (Dict *) v.o;
                int64_t i = dict_find(d, k);
                if (i >= 0) { vdrop(k); return &d->v[i]; }
                if (n->n > 1 && n->labels[1] == S_default) {
                    dict_set(d, k, eval(n->list[1], e));
                    return &d->v[d->n - 1];
                }
                vdrop(k);
                g_lv_nil = 1;
                return NULL;
            }
            return NULL;
        }
        case N_OPTWRAP: {
            Value *b = lval_slot(n->a, e, line);
            if (b && b->t == V_NIL) { g_lv_nil = 1; return NULL; }
            return b;
        }
        case N_FORCE: {
            Value *b = lval_slot(n->a, e, line);
            if (b && b->t == V_NIL) fatal(line, "nil を ! で取り出そうとしました");
            return b;
        }
        default: return NULL;
    }
}

/* struct のメソッド (mutating) を、場所の中の値に対して動かす */
static Value run_on_slot(FuncDef *fd, Type *owner, Env *defenv, Value *slot, int argc, Value *argv, const char **labels,
                         Node **refs, Env *cenv, int line) {
    int cls = slot->t == V_INST && ((Inst *) slot->o)->ty->kind == TD_CLASS;
    if (cls || slot->t == V_TYPE) return run_fd(fd, owner, defenv, 1, vref(*slot), NULL, argc, argv, labels, refs, cenv, line);
    Value self = *slot;
    *slot = NILV;
    Value out = NILV;
    Value r = run_fd(fd, owner, defenv, 1, self, &out, argc, argv, labels, refs, cenv, line);
    vset(slot, out);
    return r;
}

static void assign_member(Value *b, const char *name, Value v, int line) {
    Value bv = *b;
    if (bv.t == V_INST) {
        Inst *in = (Inst *) bv.o;
        Type *t = in->ty;
        int idx = prop_index(t, name);
        if (idx >= 0) {
            Prop *p = &t->props[idx];
            v = coerce(v, p->ta);
            if ((p->didset || p->willset) && g_obs != p) {
                Prop *so = g_obs;
                g_obs = p;
                if (p->willset) vdrop(run_on_slot(p->willset, t, t->defenv, b, 1, &v, NULL, NULL, NULL, line));
                Value *s = field_slot(b, name, line);
                Value old = *s;
                *s = v;
                if (p->didset) vdrop(run_on_slot(p->didset, t, t->defenv, b, 1, &old, NULL, NULL, NULL, line));
                vdrop(old);
                g_obs = so;
                return;
            }
            Value *s = field_slot(b, name, line);
            vset(s, v);
            return;
        }
        Type *ow = NULL;
        Prop *p = find_comp2(t, name, &ow, 0, 0);
        if (p && p->set) { vdrop(run_on_slot(p->set, ow, ow->defenv, b, 1, &v, NULL, NULL, NULL, line)); vdrop(v); return; }
        if (p) fatal(line, "%s.%s は読むだけです (set がありません)", t->name, name);
        fatal(line, "%s に %s という性質はありません", t->name, name);
    }
    if (bv.t == V_TYPE) {
        Value *s = static_slot(bv.ty, name, line);
        if (s) { vset(s, v); return; }
        Type *ow = NULL;
        Prop *p = find_comp2(bv.ty, name, &ow, 1, 0);
        if (p && p->set) { vdrop(run_fd(p->set, ow, ow->defenv, 1, bv, NULL, 1, &v, NULL, NULL, NULL, line)); vdrop(v); return; }
        fatal(line, "%s に static の %s はありません", bv.ty->name, name);
    }
    if (bv.t == V_ENUM || (builtin_type_of(bv) && bv.t != V_NIL)) {
        Type *t = builtin_type_of(bv), *ow = NULL;
        Prop *p = find_comp2(t, name, &ow, 0, 0);
        if (p && p->set) { vdrop(run_on_slot(p->set, ow, ow->defenv, b, 1, &v, NULL, NULL, NULL, line)); vdrop(v); return; }
    }
    Value *s = field_slot(b, name, line);
    if (s) { vset(s, v); return; }
    if (bv.t == V_NIL) fatal(line, "nil の %s には代入できません", name);
    fatal(line, "%s の %s には代入できません", type_name_of(bv), name);
}

static void assign(Node *t, Value v, Env *e, int line) {
    g_lv_nil = 0;
    switch (t->k) {
        case N_ID: {
            if (t->s == S_underscore) { vdrop(v); return; }
            Value *s = NULL, *ss = NULL;
            uint8_t *ic = NULL;
            int r = resolve_id(t->s, e, &s, &ss, &ic);
            if (r == 1) {
                if (*ic == 1) fatal(line, "let で作った %s は変えられません (var にしてください)", t->s);
                if (*ic == 2) *ic = 1;
                vset(s, v);
                return;
            }
            if (r == 2) { assign_member(ss, t->s, v, line); return; }
            fatal(line, "%s という名前が見つかりません (先に var %s = … と書いてください)", t->s, t->s);
        }
        case N_TUPLE: {
            if (v.t != V_TUPLE || ((Tuple *) v.o)->n != t->n) fatal(line, "組 (タプル) の数が合いません");
            Tuple *tu = (Tuple *) v.o;
            for (int i = 0; i < t->n; i++) assign(t->list[i], vref(tu->v[i]), e, line);
            vdrop(v);
            return;
        }
        case N_MEMBER: {
            Value *b = NULL;
            Value tmp = NILV;
            if (is_lvalue_node(t->a)) {
                b = lval_slot(t->a, e, line);
                if (!b && g_lv_nil) { vdrop(v); return; }
            }
            if (!b) {
                tmp = eval(t->a, e);
                if (tmp.t == V_NIL && (t->flags & NF_CHAIN)) { vdrop(v); return; }
                b = &tmp;
            }
            if (b->t == V_NIL && (t->flags & NF_CHAIN)) { vdrop(v); return; }
            assign_member(b, t->s, v, line);
            vdrop(tmp);
            return;
        }
        case N_INDEX: {
            Value *b = lval_slot(t->a, e, line);
            if (!b) {
                if (g_lv_nil) { vdrop(v); return; }
                fatal(line, "ここには代入できません");
            }
            if (b->t == V_NIL && (t->flags & NF_CHAIN)) { vdrop(v); return; }
            Value bv = make_unique(b);
            if (bv.t == V_DICT) {
                Value k = eval(t->list[0], e);
                if (v.t == V_NIL) { dict_remove((Dict *) bv.o, k); vdrop(k); }
                else dict_set((Dict *) bv.o, k, v);
                return;
            }
            if (bv.t == V_ARR) {
                Value iv = eval(t->list[0], e);
                Arr *a = (Arr *) bv.o;
                if (iv.t == V_RANGE) {
                    Range *rg = (Range *) iv.o;
                    int64_t lo = rg->has_lo ? rg->lo.i : 0, hi = rg->has_hi ? rg->hi.i + (rg->closed ? 1 : 0) : a->n;
                    if (lo < 0 || hi > a->n || lo > hi) fatal(line, "配列の範囲の外です");
                    Value nv = seq_to_array(v, line);
                    Arr *na = (Arr *) nv.o;
                    Arr *r = arr_new(a->n - (hi - lo) + na->n);
                    for (int64_t i = 0; i < lo; i++) arr_push(r, vref(a->v[i]));
                    for (int64_t i = 0; i < na->n; i++) arr_push(r, vref(na->v[i]));
                    for (int64_t i = hi; i < a->n; i++) arr_push(r, vref(a->v[i]));
                    vdrop(nv);
                    vdrop(iv);
                    vset(b, varr(r));
                    return;
                }
                int64_t i = to_index(iv, line);
                if (i < 0 || i >= a->n) fatal(line, "配列の範囲の外です (添字 %lld・数 %lld)", (long long) i, (long long) a->n);
                vset(&a->v[i], v);
                return;
            }
            if (bv.t == V_INST || bv.t == V_ENUM) fatal(line, "subscript への代入 (set) は、まだ使えません");
            fatal(line, "%s の添字には代入できません", type_name_of(bv));
        }
        case N_OPTWRAP: case N_FORCE: case N_SELF: {
            Value *s = lval_slot(t, e, line);
            if (!s) { if (g_lv_nil) { vdrop(v); return; } fatal(line, "ここには代入できません"); }
            vset(s, v);
            return;
        }
        case N_CALL: case N_IMPLICIT: default:
            fatal(line, "ここには代入できません");
    }
}

/* ---------------------------------------------------------------- 引数を読む */

typedef struct Args { int n; Value *v; const char **labels; Node **refs; Value buf[8]; Node *rbuf[8]; int has_ref; } Args;

static TypeAnn *param_ta(FuncDef *fd, int i, const char *label) {
    if (!fd || fd->np <= 0) return NULL;
    if (label) for (int k = 0; k < fd->np; k++) if (fd->p[k].label == label) return fd->p[k].ta;
    if (i < fd->np) return fd->p[i].ta;
    return NULL;
}
static void eval_args(Node *call, FuncDef *fd, Env *e, Args *a) {
    a->n = call->n;
    a->labels = call->labels;
    a->v = call->n <= 8 ? a->buf : xmalloc(sizeof(Value) * (size_t) call->n);
    a->refs = call->n <= 8 ? a->rbuf : xmalloc(sizeof(Node *) * (size_t) call->n);
    a->has_ref = 0;
    for (int i = 0; i < call->n; i++) {
        Node *an = call->list[i];
        a->refs[i] = NULL;
        TypeAnn *sh = g_hint_ta;
        Type *sht = g_hint_ty;
        g_hint_ta = param_ta(fd, i, call->labels ? call->labels[i] : NULL);
        g_hint_ty = NULL;
        if (an->k == N_INOUT) { a->refs[i] = an->a; a->has_ref = 1; a->v[i] = eval(an->a, e); }
        else a->v[i] = eval(an, e);
        g_hint_ta = sh;
        g_hint_ty = sht;
    }
}
static void free_args(Args *a) {
    for (int i = 0; i < a->n; i++) vdrop(a->v[i]);
    if (a->v != a->buf) free(a->v);
    if (a->refs != a->rbuf) free(a->refs);
}

/* ---------------------------------------------------------------- 「.名前」 (型を省いた書き方) */

static Type *hint_type(void) {
    if (g_hint_ty) return g_hint_ty;
    return ta_type(g_hint_ta);
}
static Value implicit_get(const char *name, Type *ht, int line) {
    if (ht) {
        int found = 0;
        Value v = static_get(ht, name, line, 1, &found);
        if (found) return v;
    }
    for (int i = 0; i < ntypes; i++) {
        Type *t = types[i];
        if (t->kind == TD_ENUM) {
            int ci = case_index(t, name);
            if (ci >= 0 && !t->cases[ci].nassoc) return enum_case(t, ci, 0, NULL, line);
        }
    }
    for (int i = 0; i < ntypes; i++) {
        Type *t = types[i];
        if (t->kind == TD_PROTOCOL) continue;
        for (int k = 0; k < t->nscomp; k++)
            if (t->scomp[k].name == name) return static_get(t, name, line, 0, NULL);
    }
    Value s = vstr(name);
    s.ch = 2; /* 印 (.whitespaces など) */
    return s;
}
static Value implicit_call(Node *n, const char *name, Env *e) {
    Type *ht = hint_type();
    Type *t = NULL;
    int ci = -1;
    if (ht && ht->kind == TD_ENUM && (ci = case_index(ht, name)) >= 0) t = ht;
    if (!t && ht && (find_static_method(ht, name) || name == S_init)) t = ht;
    if (!t)
        for (int i = 0; i < ntypes && !t; i++) {
            if (types[i]->kind == TD_ENUM && (ci = case_index(types[i], name)) >= 0) t = types[i];
        }
    if (!t)
        for (int i = 0; i < ntypes && !t; i++) if (find_static_method(types[i], name)) t = types[i];
    if (!t && ht && ht->kind < 0) {
        Args a;
        eval_args(n, NULL, e, &a);
        Value out;
        if (lib_static(ht, name, a.n, a.v, a.labels, &out, n->line, 1)) { free_args(&a); return out; }
        free_args(&a);
    }
    if (!t) fatal(n->line, ".%s(…) の型がわかりません (型の名前を前に付けてください)", name);
    Args a;
    Func *m = ci >= 0 ? NULL : name == S_init ? find_init(t, n->n, n->labels, NULL) : find_static_method(t, name);
    eval_args(n, m ? m->fd : NULL, e, &a);
    Value r;
    if (ci >= 0) r = enum_case(t, ci, a.n, a.v, n->line);
    else if (name == S_init) r = construct(t, a.n, a.v, a.labels, a.refs, e, n->line);
    else r = invoke(choose(m, a.n, a.labels, a.v), 1, vtype(t), NULL, a.n, a.v, a.labels, a.has_ref ? a.refs : NULL, e, n->line);
    free_args(&a);
    return r;
}
static int is_implicitish(Node *n) {
    return n && (n->k == N_IMPLICIT || (n->k == N_CALL && n->a->k == N_IMPLICIT) || n->k == N_ARRAY || n->k == N_DICT);
}

/* ---------------------------------------------------------------- 呼び出し */

static Value call_member(Node *n, Node *base, const char *name, Env *e) {
    int line = n->line;
    if (base->k == N_SUPER) {
        Type *ow = g_fr ? g_fr->owner : NULL;
        if (!ow || !ow->super) fatal(line, "super はクラスの親があるときだけ使えます");
        Value *sp = self_slot(e);
        Func *m = name == S_init ? find_init(ow->super, n->n, n->labels, NULL) : find_method(ow->super, name);
        if (!m) fatal(line, "親のクラスに %s がありません", name);
        Args a;
        eval_args(n, m->fd, e, &a);
        m = choose(m, a.n, a.labels, a.v);
        Value r = invoke(m, 1, vref(*sp), NULL, a.n, a.v, a.labels, a.has_ref ? a.refs : NULL, e, line);
        free_args(&a);
        return r;
    }
    if (base->k == N_SELF && name == S_init) { /* self.init(…) (構造体の中から) */
        Value *sp = self_slot(e);
        Type *t = builtin_type_of(*sp);
        if (sp->t == V_NIL && g_fr) t = g_fr->owner;
        Func *m = find_init(t, n->n, n->labels, NULL);
        if (!m) fatal(line, "init がありません");
        Args a;
        eval_args(n, m->fd, e, &a);
        m = choose(m, a.n, a.labels, a.v);
        Value r = run_on_slot(m->fd, m->owner, m->env, sp, a.n, a.v, a.labels, a.has_ref ? a.refs : NULL, e, line);
        free_args(&a);
        return r;
    }
    Value recv = eval(base, e);
    if (recv.t == V_NIL && (n->a->flags & NF_CHAIN || base->k == N_OPTWRAP)) return NILV;
    if (recv.t == V_TYPE) {
        Type *t = recv.ty;
        if (name == S_init) {
            Args a;
            Func *m = t->kind >= 0 ? find_init(t, n->n, n->labels, NULL) : NULL;
            eval_args(n, m ? m->fd : NULL, e, &a);
            Value r = construct(t, a.n, a.v, a.labels, a.refs, e, line);
            free_args(&a);
            return r;
        }
        int ci = t->kind == TD_ENUM ? case_index(t, name) : -1;
        if (ci >= 0) {
            Args a;
            eval_args(n, NULL, e, &a);
            Value r = enum_case(t, ci, a.n, a.v, line);
            free_args(&a);
            return r;
        }
        Func *m = find_static_method(t, name);
        if (m) {
            Args a;
            eval_args(n, m->fd, e, &a);
            m = choose(m, a.n, a.labels, a.v);
            Value r = invoke(m, 1, vtype(t), NULL, a.n, a.v, a.labels, a.has_ref ? a.refs : NULL, e, line);
            free_args(&a);
            return r;
        }
        Args a;
        eval_args(n, NULL, e, &a);
        Value out;
        if (t->kind < 0 && lib_static(t, name, a.n, a.v, a.labels, &out, line, 1)) { free_args(&a); return out; }
        int found = 0;
        Value fv = static_get(t, name, line, 1, &found);
        if (found && (fv.t == V_FUNC || fv.t == V_TYPE)) {
            Value r = call_value(fv, a.n, a.v, a.labels, line);
            vdrop(fv);
            free_args(&a);
            return r;
        }
        fatal(line, "%s に %s(…) はありません", t->name, name);
    }
    Type *ut = builtin_type_of(recv);
    Func *m = ut ? find_method(ut, name) : NULL;
    if (m) {
        Args a;
        eval_args(n, m->fd, e, &a);
        m = choose(m, a.n, a.labels, a.v);
        int cls = recv.t == V_INST && ((Inst *) recv.o)->ty->kind == TD_CLASS;
        Value r;
        if (m->fd && m->fd->mutating && !cls) {
            vdrop(recv);
            g_lv_nil = 0;
            Value *slot = is_lvalue_node(base) ? lval_slot(base, e, line) : NULL;
            if (!slot) {
                if (g_lv_nil) { free_args(&a); return NILV; }
                fatal(line, "mutating の %s は、変えられる値 (var) にしか使えません", name);
            }
            make_unique(slot);
            r = run_on_slot(m->fd, m->owner, m->env, slot, a.n, a.v, a.labels, a.has_ref ? a.refs : NULL, e, line);
        } else {
            r = invoke(m, 1, recv, NULL, a.n, a.v, a.labels, a.has_ref ? a.refs : NULL, e, line);
        }
        free_args(&a);
        return r;
    }
    if (recv.t == V_INST || recv.t == V_ENUM || recv.t == V_TUPLE) {
        /* 性質に入っている関数を呼ぶ */
        if (name == S_subscript) fatal(line, "subscript は [ ] で使います");
        Value fv = get_member(recv, name, line, NULL);
        Args a;
        FuncDef *fd = fv.t == V_FUNC ? ((Func *) fv.o)->fd : NULL;
        eval_args(n, fd, e, &a);
        Value r = call_value(fv, a.n, a.v, a.labels, line);
        vdrop(fv);
        vdrop(recv);
        free_args(&a);
        return r;
    }
    Args a;
    eval_args(n, NULL, e, &a);
    Value out;
    if (lib_is_mutating(recv, name)) {
        vdrop(recv);
        g_lv_nil = 0;
        Value *slot = is_lvalue_node(base) ? lval_slot(base, e, line) : NULL;
        if (!slot) {
            if (g_lv_nil) { free_args(&a); return NILV; }
            fatal(line, "%s は、変えられる値 (var) にしか使えません", name);
        }
        Value cur = make_unique(slot);
        if (!lib_method(slot, cur, name, a.n, a.v, a.labels, &out, line)) fatal(line, "%s に %s(…) はありません", type_name_of(cur), name);
        free_args(&a);
        return out;
    }
    if (lib_method(NULL, recv, name, a.n, a.v, a.labels, &out, line)) {
        vdrop(recv);
        free_args(&a);
        return out;
    }
    if (recv.t == V_NIL) fatal(line, "nil の %s(…) を呼ぼうとしました (? や ! で取り出してください)", name);
    fatal(line, "%s に %s(…) というメソッドはありません", type_name_of(recv), name);
}

static Value call_node(Node *n, Env *e) {
    Node *c = n->a;
    int line = n->line;
    if (c->k == N_ID) {
        Value *s = NULL, *ss = NULL;
        int r = resolve_id(c->s, e, &s, &ss, NULL);
        if (r == 2) {
            if (!n->c) { n->c = new_node(N_SELF, c->line); }
            return call_member(n, n->c, c->s, e);
        }
        if (r == 1) {
            Value fv = *s;
            if (fv.t == V_FUNC) {
                Func *f = (Func *) fv.o;
                if (c->s == S_swap && f->nat && n->n == 2 && n->list[0]->k == N_INOUT && n->list[1]->k == N_INOUT) {
                    Value x = eval(n->list[0]->a, e), y = eval(n->list[1]->a, e);
                    assign(n->list[0]->a, y, e, line);
                    assign(n->list[1]->a, x, e, line);
                    return NILV;
                }
                Args a;
                eval_args(n, f->fd, e, &a);
                f = choose(f, a.n, a.labels, a.v);
                Value rv = invoke(f, f->has_self, f->has_self ? vref(f->self) : NILV, NULL, a.n, a.v, a.labels, a.has_ref ? a.refs : NULL, e, line);
                free_args(&a);
                return rv;
            }
            if (fv.t == V_TYPE) {
                Args a;
                Func *m = fv.ty->kind >= 0 ? find_init(fv.ty, n->n, n->labels, NULL) : NULL;
                eval_args(n, m ? m->fd : NULL, e, &a);
                Value rv = construct(fv.ty, a.n, a.v, a.labels, a.refs, e, line);
                free_args(&a);
                return rv;
            }
            if (fv.t == V_NIL) fatal(line, "%s は nil なので呼べません", c->s);
            fatal(line, "%s は関数ではありません (%s)", c->s, type_name_of(fv));
        }
        Type *t = find_type(c->s);
        if (t) {
            Args a;
            Func *m = t->kind >= 0 ? find_init(t, n->n, n->labels, NULL) : NULL;
            eval_args(n, m ? m->fd : NULL, e, &a);
            Value rv = construct(t, a.n, a.v, a.labels, a.refs, e, line);
            free_args(&a);
            return rv;
        }
        fatal(line, "%s という関数が見つかりません", c->s);
    }
    if (c->k == N_MEMBER) return call_member(n, c->a, c->s, e);
    if (c->k == N_IMPLICIT) return implicit_call(n, c->s, e);
    if (c->k == N_TYPEREF) {
        Type *t = ta_type(c->ta);
        if (!t) fatal(line, "型 %s がわかりません", c->s ? c->s : "?");
        Args a;
        eval_args(n, NULL, e, &a);
        Value rv = construct(t, a.n, a.v, a.labels, a.refs, e, line);
        free_args(&a);
        if (c->ta) rv = coerce(rv, c->ta);
        return rv;
    }
    Value fv = eval(c, e);
    if (fv.t == V_NIL && (n->flags & NF_CHAIN)) return NILV;
    Args a;
    eval_args(n, fv.t == V_FUNC ? ((Func *) fv.o)->fd : NULL, e, &a);
    Value r = call_value(fv, a.n, a.v, a.labels, line);
    vdrop(fv);
    free_args(&a);
    return r;
}

/* ---------------------------------------------------------------- 演算子 */

static Value user_binop(const char *op, Value a, Value b, int line, int *ok) {
    *ok = 1;
    const char *iop = intern(op);
    Value args[2] = {a, b};
    for (int k = 0; k < 2; k++) {
        Type *t = builtin_type_of(args[k]);
        if (!t) continue;
        Func *f = find_static_method(t, iop);
        if (f) return invoke(choose(f, 2, NULL, args), 1, vtype(t), NULL, 2, args, NULL, NULL, NULL, line);
    }
    Value *g = env_find(G, iop, NULL);
    if (g && g->t == V_FUNC && ((Func *) g->o)->fd) return call_value(*g, 2, args, NULL, line);
    *ok = 0;
    return NILV;
}

static int64_t ck(int ov, int64_t r, int line, const char *what) {
    if (ov) fatal(line, "整数の%sがあふれました (オーバーフロー)", what);
    return r;
}

Value binop(const char *op, Value a, Value b, int line) {
    int ok;
    if (a.t == V_INST || a.t == V_ENUM || b.t == V_INST || b.t == V_ENUM || a.t == V_TUPLE) {
        if (!(op[0] == '=' && op[1] == '=' && op[2] == '=') && !(op[0] == '!' && op[1] == '=' && op[2] == '=')) {
            Value r = user_binop(op, a, b, line, &ok);
            if (ok) return r;
            if (!strcmp(op, "!=")) { r = user_binop("==", a, b, line, &ok); if (ok) { int x = r.t == V_BOOL && r.i; return vbool(!x); } }
            if (!strcmp(op, ">")) { r = user_binop("<", b, a, line, &ok); if (ok) return r; }
            if (!strcmp(op, "<=")) { r = user_binop("<", b, a, line, &ok); if (ok) return vbool(!(r.t == V_BOOL && r.i)); }
            if (!strcmp(op, ">=")) { r = user_binop("<", a, b, line, &ok); if (ok) return vbool(!(r.t == V_BOOL && r.i)); }
        }
    }
    char c0 = op[0], c1 = op[1];
    if (c0 == '=' && c1 == '=' && !op[2]) return vbool(veq(a, b));
    if (c0 == '!' && c1 == '=' && !op[2]) return vbool(!veq(a, b));
    if (!strcmp(op, "===")) return vbool(a.t == b.t && (a.t < V_STR ? a.i == b.i : a.o == b.o));
    if (!strcmp(op, "!==")) return vbool(!(a.t == b.t && (a.t < V_STR ? a.i == b.i : a.o == b.o)));
    if ((c0 == '<' || c0 == '>') && (!c1 || (c1 == '=' && !op[2]))) {
        if (a.t == V_NIL || b.t == V_NIL) fatal(line, "nil は大小を比べられません");
        int r = vcmp(a, b, line);
        if (c0 == '<') return vbool(c1 ? r <= 0 : r < 0);
        return vbool(c1 ? r >= 0 : r > 0);
    }
    if (!strcmp(op, "~=")) {
        if (a.t == V_RANGE) {
            Range *r = (Range *) a.o;
            int okk = (!r->has_lo || vcmp(b, r->lo, line) >= 0) && (!r->has_hi || (r->closed ? vcmp(b, r->hi, line) <= 0 : vcmp(b, r->hi, line) < 0));
            return vbool(okk);
        }
        return vbool(veq(a, b));
    }
    if (a.t == V_INT && b.t == V_INT) {
        int64_t x = a.i, y = b.i, r;
        if (!c1) {
            switch (c0) {
                case '+': { int ov = __builtin_add_overflow(x, y, &r); return vint(ck(ov, r, line, "足し算")); }
                case '-': { int ov = __builtin_sub_overflow(x, y, &r); return vint(ck(ov, r, line, "引き算")); }
                case '*': { int ov = __builtin_mul_overflow(x, y, &r); return vint(ck(ov, r, line, "かけ算")); }
                case '/': if (!y) fatal(line, "0 で割りました"); if (x == INT64_MIN && y == -1) fatal(line, "整数の割り算があふれました"); return vint(x / y);
                case '%': if (!y) fatal(line, "0 で割った余りは出せません"); if (y == -1) return vint(0); return vint(x % y);
                case '&': return vint(x & y);
                case '|': return vint(x | y);
                case '^': return vint(x ^ y);
                default: break;
            }
        }
        if (!strcmp(op, "<<")) return vint(y >= 64 ? 0 : y < 0 ? x >> (-y) : (int64_t) ((uint64_t) x << y));
        if (!strcmp(op, ">>")) return vint(y >= 64 ? (x < 0 ? -1 : 0) : y < 0 ? (int64_t) ((uint64_t) x << -y) : x >> y);
        if (!strcmp(op, "&+")) return vint((int64_t) ((uint64_t) x + (uint64_t) y));
        if (!strcmp(op, "&-")) return vint((int64_t) ((uint64_t) x - (uint64_t) y));
        if (!strcmp(op, "&*")) return vint((int64_t) ((uint64_t) x * (uint64_t) y));
    }
    if ((a.t == V_INT || a.t == V_DBL) && (b.t == V_INT || b.t == V_DBL) && !c1) {
        double x = a.t == V_INT ? (double) a.i : a.d, y = b.t == V_INT ? (double) b.i : b.d;
        switch (c0) {
            case '+': return vdbl(x + y);
            case '-': return vdbl(x - y);
            case '*': return vdbl(x * y);
            case '/': return vdbl(x / y);
            case '%': return vdbl(fmod(x, y));
            default: break;
        }
    }
    if (c0 == '+' && !c1) {
        if (a.t == V_STR && b.t == V_STR) {
            int64_t la = vslen(a), lb = vslen(b);
            char *s = xmalloc((size_t) (la + lb + 1));
            memcpy(s, vs(a), (size_t) la);
            memcpy(s + la, vs(b), (size_t) lb);
            s[la + lb] = 0;
            return vstr_take(s, la + lb);
        }
        if (a.t == V_ARR && (b.t == V_ARR || b.t == V_RANGE || b.t == V_SET)) {
            Value bb = seq_to_array(vref(b), line);
            Arr *x = (Arr *) a.o, *y = (Arr *) bb.o, *r = arr_new(x->n + y->n);
            for (int64_t i = 0; i < x->n; i++) arr_push(r, vref(x->v[i]));
            for (int64_t i = 0; i < y->n; i++) arr_push(r, vref(y->v[i]));
            vdrop(bb);
            return varr(r);
        }
    }
    Value r = user_binop(op, a, b, line, &ok);
    if (ok) return r;
    if (a.t == V_NIL || b.t == V_NIL)
        fatal(line, "nil に %s は使えません (? や ! や ?? で取り出してください)", op);
    fatal(line, "%s %s %s はできません", type_name_of(a), op, type_name_of(b));
}

static Value unop(const char *op, Value a, int line) {
    if (a.t == V_INST || a.t == V_ENUM) {
        Type *t = builtin_type_of(a);
        Func *f = find_static_method(t, intern(op));
        if (f) return invoke(f, 1, vtype(t), NULL, 1, &a, NULL, NULL, NULL, line);
    }
    switch (op[0]) {
        case '-':
            if (a.t == V_INT) { if (a.i == INT64_MIN) fatal(line, "整数があふれました"); return vint(-a.i); }
            if (a.t == V_DBL) return vdbl(-a.d);
            break;
        case '+': if (a.t == V_INT || a.t == V_DBL) return a; break;
        case '!': if (a.t == V_BOOL) return vbool(!a.i); break;
        case '~': if (a.t == V_INT) return vint(~a.i); break;
    }
    Value *g = env_find(G, intern(op), NULL);
    if (g && g->t == V_FUNC && ((Func *) g->o)->fd) return call_value(*g, 1, &a, NULL, line);
    fatal(line, "%s%s はできません", op, type_name_of(a));
}

/* ---------------------------------------------------------------- 式 */

static Value str_interp(Node *n, Env *e) {
    StrLit *sl = n->str;
    if (sl->n == 1) return vstr(sl->p[0].text);
    size_t cap = 64, len = 0;
    char *b = xmalloc(cap);
    for (int i = 0; i < sl->n; i++) {
        char *piece;
        int fr = 0;
        if (sl->p[i].is_expr) {
            Value v = eval(sl->p[i].expr, e);
            piece = vdesc(v, 0);
            fr = 1;
            vdrop(v);
        } else piece = sl->p[i].text;
        size_t k = strlen(piece);
        if (len + k + 1 > cap) { cap = (len + k + 1) * 2; b = xrealloc(b, cap); }
        memcpy(b + len, piece, k);
        len += k;
        if (fr) free(piece);
    }
    b[len] = 0;
    return vstr_take(b, (int64_t) len);
}

static int try_handler_eval(Node *n, Env *e, Value *out) {
    Handler h;
    h.fr = g_fr;
    h.up = g_h;
    g_h = &h;
    if (setjmp(h.jb) == 0) {
        *out = eval(n, e);
        g_h = h.up;
        return 1;
    }
    g_h = h.up;
    g_fr = h.fr;
    return 0;
}

static Value index_get(Value b, Node *n, Env *e) {
    int line = n->line;
    if (b.t == V_INST || b.t == V_ENUM) {
        Type *t = builtin_type_of(b);
        Func *m = find_method(t, S_subscript);
        if (!m) fatal(line, "%s には subscript がありません", t->name);
        Args a;
        eval_args(n, m->fd, e, &a);
        m = choose(m, a.n, a.labels, a.v);
        Value r = invoke(m, 1, vref(b), NULL, a.n, a.v, a.labels, NULL, e, line);
        free_args(&a);
        return r;
    }
    if (b.t == V_TYPE) {
        Func *m = find_static_method(b.ty, S_subscript);
        if (!m) fatal(line, "%s には static subscript がありません", b.ty->name);
        Args a;
        eval_args(n, m->fd, e, &a);
        Value r = invoke(m, 1, b, NULL, a.n, a.v, a.labels, NULL, e, line);
        free_args(&a);
        return r;
    }
    Args a;
    eval_args(n, NULL, e, &a);
    Value out;
    if (b.t == V_NIL) fatal(line, "nil に [ ] は使えません (? や ! で取り出してください)");
    if (!lib_method(NULL, b, S_subscript, a.n, a.v, a.labels, &out, line))
        fatal(line, "%s に [ ] は使えません", type_name_of(b));
    free_args(&a);
    return out;
}

static Value eval(Node *n, Env *e) {
    TypeAnn *hta = g_hint_ta;
    Type *hty = g_hint_ty;
    g_hint_ta = NULL;
    g_hint_ty = NULL;
    switch (n->k) {
        case N_INT: if (hta && ta_type(hta) == T_Double) return vdbl((double) n->i); return vint(n->i);
        case N_DBL: return vdbl(n->dv);
        case N_STR: { Value v = str_interp(n, e); if (hta && ta_type(hta) == T_Character) v.ch = 1; return v; }
        case N_BOOL: return vbool((int) n->i);
        case N_NIL: return NILV;
        case N_SELF: {
            Value *s = self_slot(e);
            if (!s) fatal(n->line, "self はメソッドの中だけで使えます");
            return vref(*s);
        }
        case N_SUPER: {
            Value *s = self_slot(e);
            if (!s) fatal(n->line, "super はメソッドの中だけで使えます");
            return vref(*s);
        }
        case N_ID: {
            Value *s = NULL, *ss = NULL;
            int r = resolve_id(n->s, e, &s, &ss, NULL);
            if (r == 1) return vref(*s);
            if (r == 2) return get_member(*ss, n->s, n->line, NULL);
            Type *t = find_type(n->s);
            if (t) return vtype(t);
            fatal(n->line, "%s という名前が見つかりません", n->s);
        }
        case N_TYPEREF: {
            Type *t = ta_type(n->ta);
            if (!t) fatal(n->line, "型がわかりません");
            return vtype(t);
        }
        case N_ARRAY: {
            Arr *a = arr_new(n->n);
            TypeAnn *et = hta && hta->k == TA_ARR ? hta->a : hta && hta->k == TA_SET ? hta->a : NULL;
            for (int i = 0; i < n->n; i++) {
                g_hint_ta = et;
                arr_push(a, eval(n->list[i], e));
            }
            g_hint_ta = NULL;
            Value v = varr(a);
            if (hta && (hta->k == TA_SET || ta_type(hta) == T_Set)) v = arr_to_set(v);
            return v;
        }
        case N_DICT: {
            Dict *d = dict_new();
            TypeAnn *kt = hta && hta->k == TA_DICT ? hta->a : NULL, *vt = hta && hta->k == TA_DICT ? hta->b : NULL;
            for (int i = 0; i + 1 < n->n; i += 2) {
                g_hint_ta = kt;
                Value k = eval(n->list[i], e);
                g_hint_ta = vt;
                Value v = eval(n->list[i + 1], e);
                dict_set(d, k, v);
            }
            g_hint_ta = NULL;
            return vdict(d, 0);
        }
        case N_TUPLE: {
            Tuple *t = tuple_new(n->n);
            int has = 0;
            for (int i = 0; i < n->n; i++) {
                if (hta && hta->k == TA_TUPLE) g_hint_ta = NULL;
                t->v[i] = eval(n->list[i], e);
                if (n->labels && n->labels[i]) has = 1;
            }
            if (has) t->labels = n->labels;
            if (n->n == 0) { free(t); return NILV; }
            return vtuple(t);
        }
        case N_CALL: {
            g_hint_ta = hta;
            g_hint_ty = hty;
            if (n->a->k != N_IMPLICIT) { g_hint_ta = NULL; g_hint_ty = NULL; }
            Value v = call_node(n, e);
            g_hint_ta = NULL;
            g_hint_ty = NULL;
            return v;
        }
        case N_MEMBER: {
            if (n->a->k == N_SUPER) {
                Value *s = self_slot(e);
                Type *ow = g_fr ? g_fr->owner : NULL;
                if (!s || !ow || !ow->super) fatal(n->line, "super はクラスの中だけで使えます");
                return get_member(*s, n->s, n->line, ow->super);
            }
            Value b = eval(n->a, e);
            if (b.t == V_NIL && ((n->flags & NF_CHAIN) || n->a->k == N_OPTWRAP)) return NILV;
            Value r = get_member(b, n->s, n->line, NULL);
            vdrop(b);
            return r;
        }
        case N_INDEX: {
            Value b = eval(n->a, e);
            if (b.t == V_NIL && ((n->flags & NF_CHAIN) || n->a->k == N_OPTWRAP)) return NILV;
            Value r = index_get(b, n, e);
            vdrop(b);
            return r;
        }
        case N_OPTWRAP: return eval(n->a, e);
        case N_FORCE: {
            Value v = eval(n->a, e);
            if (v.t == V_NIL) {
                if ((n->flags & NF_CHAIN)) return v;
                fatal(n->line, "nil を ! で取り出そうとしました (中身がありません)");
            }
            v.opt = 0;
            return v;
        }
        case N_IMPLICIT: {
            Type *t = hty ? hty : ta_type(hta);
            return implicit_get(n->s, t, n->line);
        }
        case N_UNARY: {
            Value a = eval(n->a, e);
            Value r = unop(n->s, a, n->line);
            vdrop(a);
            return r;
        }
        case N_BINARY: {
            Value a, b;
            if (is_implicitish(n->b) && !is_implicitish(n->a)) {
                a = eval(n->a, e);
                g_hint_ty = builtin_type_of(a);
                if (a.t == V_ARR && n->b->k == N_ARRAY) { g_hint_ty = NULL; }
                b = eval(n->b, e);
            } else if (is_implicitish(n->a) && !is_implicitish(n->b)) {
                b = eval(n->b, e);
                g_hint_ty = builtin_type_of(b);
                if (b.t == V_ARR) g_hint_ty = NULL;
                a = eval(n->a, e);
            } else {
                g_hint_ta = (n->s[0] == '+' || n->s[0] == '-' || n->s[0] == '*' || n->s[0] == '/') ? hta : NULL;
                a = eval(n->a, e);
                g_hint_ta = (n->s[0] == '+' || n->s[0] == '-' || n->s[0] == '*' || n->s[0] == '/') ? hta : NULL;
                b = eval(n->b, e);
            }
            Value r = binop(n->s, a, b, n->line);
            vdrop(a);
            vdrop(b);
            return r;
        }
        case N_AND: {
            Value a = eval(n->a, e);
            if (!truthy(a, n->line)) return vbool(0);
            Value b = eval(n->b, e);
            return vbool(truthy(b, n->line));
        }
        case N_OR: {
            Value a = eval(n->a, e);
            if (truthy(a, n->line)) return vbool(1);
            Value b = eval(n->b, e);
            return vbool(truthy(b, n->line));
        }
        case N_NILCOAL: {
            g_hint_ta = hta;
            g_hint_ty = hty;
            Value a = eval(n->a, e);
            if (a.t != V_NIL) { a.opt = 0; return a; }
            g_hint_ta = hta;
            g_hint_ty = hty;
            return eval(n->b, e);
        }
        case N_TERNARY: {
            Value c = eval(n->a, e);
            g_hint_ta = hta;
            g_hint_ty = hty;
            return eval(truthy(c, n->line) ? n->b : n->c, e);
        }
        case N_RANGE: {
            Range *r = range_new();
            if (n->a) { r->lo = eval(n->a, e); r->has_lo = 1; }
            if (n->b) { r->hi = eval(n->b, e); r->has_hi = 1; }
            r->closed = (n->flags & NF_CLOSED) != 0;
            if (r->has_lo && r->has_hi && r->lo.t != V_NIL && r->hi.t != V_NIL && vcmp(r->lo, r->hi, n->line) > 0)
                fatal(n->line, "範囲の始め (%s) が終わりより大きいです", vdesc(r->lo, 0));
            if (r->has_lo && r->has_hi && !r->closed && r->lo.t == V_INT && r->hi.t == V_INT && r->lo.i > r->hi.i)
                fatal(n->line, "範囲がまちがっています");
            return vobj(V_RANGE, r);
        }
        case N_ASSIGN: {
            int line = n->line;
            if (n->s[1] == 0) { /* = */
                if (is_implicitish(n->b) && n->a->k != N_TUPLE) {
                    Value cur = NILV;
                    if (n->a->k == N_ID || n->a->k == N_MEMBER || n->a->k == N_SELF) {
                        Value *s = NULL, *ss = NULL;
                        if (n->a->k == N_ID) {
                            int r = resolve_id(n->a->s, e, &s, &ss, NULL);
                            if (r == 1) cur = vref(*s);
                            else if (r == 2 && ss->t == V_INST) {
                                Inst *in = (Inst *) ss->o;
                                int idx = prop_index(in->ty, n->a->s);
                                if (idx >= 0) { g_hint_ta = in->ty->props[idx].ta; cur = vref(in->f[idx]); }
                            }
                        } else if (n->a->k == N_MEMBER && n->a->a->k != N_SUPER) {
                            Value b = eval(n->a->a, e);
                            if (b.t == V_INST) {
                                Inst *in = (Inst *) b.o;
                                int idx = prop_index(in->ty, n->a->s);
                                if (idx >= 0) { g_hint_ta = in->ty->props[idx].ta; cur = vref(in->f[idx]); }
                            } else if (b.t == V_TYPE) {
                                Value *ssl = static_slot(b.ty, n->a->s, line);
                                if (ssl) cur = vref(*ssl);
                            }
                            vdrop(b);
                        }
                    }
                    TypeAnn *keep = g_hint_ta;
                    g_hint_ty = g_hint_ta ? NULL : builtin_type_of(cur);
                    if (cur.t == V_ARR || cur.t == V_DICT || cur.t == V_SET) g_hint_ty = NULL;
                    g_hint_ta = keep;
                    vdrop(cur);
                }
                Value v = eval(n->b, e);
                assign(n->a, v, e, line);
                return NILV;
            }
            /* += など */
            char op[8];
            size_t L = strlen(n->s);
            if (L >= sizeof(op)) L = sizeof(op) - 1;
            memcpy(op, n->s, L - 1);
            op[L - 1] = 0;
            Value rhs = eval(n->b, e);
            if (op[0] == '+' && !op[1] && is_lvalue_node(n->a)) {
                g_lv_nil = 0;
                Value *s = lval_slot(n->a, e, line);
                if (s && s->t == V_STR && rhs.t == V_STR) {
                    Value cur = make_unique(s);
                    Str *st = (Str *) cur.o;
                    int64_t k = vslen(rhs);
                    if (st->len + k + 1 > st->cap) { st->cap = (st->len + k + 1) * 2; st->s = xrealloc(st->s, (size_t) st->cap); }
                    memcpy(st->s + st->len, vs(rhs), (size_t) k);
                    st->len += k;
                    st->s[st->len] = 0;
                    st->nch = -1;
                    s->ch = 0;
                    vdrop(rhs);
                    return NILV;
                }
                if (s && s->t == V_ARR && (rhs.t == V_ARR || rhs.t == V_RANGE || rhs.t == V_SET)) {
                    Value cur = make_unique(s);
                    Value rr = seq_to_array(rhs, line);
                    Arr *ra = (Arr *) rr.o;
                    for (int64_t i = 0; i < ra->n; i++) arr_push((Arr *) cur.o, vref(ra->v[i]));
                    vdrop(rr);
                    return NILV;
                }
                if (!s && g_lv_nil) { vdrop(rhs); return NILV; }
            }
            Value cur = eval(n->a, e);
            if (cur.t == V_NIL && n->a->k == N_OPTWRAP) { vdrop(rhs); return NILV; }
            Type *ut = builtin_type_of(cur);
            Func *uf = (cur.t == V_INST || cur.t == V_ENUM) && ut ? find_static_method(ut, n->s) : NULL;
            if (uf && uf->fd && uf->fd->np == 2 && uf->fd->p[0].inout) {
                Value args[2] = {cur, rhs};
                Node *refs[2] = {n->a, NULL};
                vdrop(invoke(uf, 1, vtype(ut), NULL, 2, args, NULL, refs, e, line));
                vdrop(cur);
                vdrop(rhs);
                return NILV;
            }
            Value nv = binop(op, cur, rhs, line);
            vdrop(cur);
            vdrop(rhs);
            assign(n->a, nv, e, line);
            return NILV;
        }
        case N_CLOSURE: {
            capture(e);
            Func *f = func_new(n->fd, e, g_fr ? g_fr->owner : NULL, NULL);
            return vobj(V_FUNC, f);
        }
        case N_KEYPATH: {
            Func *f = func_new(NULL, NULL, NULL, NULL);
            f->nat = native_keypath;
            f->data = n;
            return vobj(V_FUNC, f);
        }
        case N_OPFUNC: {
            Func *f = func_new(NULL, NULL, NULL, n->s);
            f->nat = native_opfunc;
            return vobj(V_FUNC, f);
        }
        case N_IS: {
            Value v = eval(n->a, e);
            int r = type_matches(v, n->ta);
            vdrop(v);
            return vbool(r);
        }
        case N_AS: {
            g_hint_ta = n->ta;
            Value v = eval(n->a, e);
            if (n->flags & NF_ASQ) {
                if (v.t != V_NIL && type_matches(v, n->ta)) { v.opt = 1; return v; }
                vdrop(v);
                return NILV;
            }
            if (n->flags & NF_ASBANG) {
                if (!type_matches(v, n->ta)) fatal(n->line, "%s は %s ではありません (as! に失敗)", type_name_of(v), n->ta->name ? n->ta->name : "その型");
                return v;
            }
            return coerce(v, n->ta);
        }
        case N_TRY: {
            if (n->flags & (NF_TRYQ | NF_TRYBANG)) {
                Value v;
                if (try_handler_eval(n->a, e, &v)) { if (n->flags & NF_TRYQ) v.opt = 1; return v; }
                if (n->flags & NF_TRYBANG) {
                    char *d = vdesc(g_thrown, 1);
                    fatal(n->line, "try! でエラーが投げられました: %s", d);
                }
                vdrop(g_thrown);
                return NILV;
            }
            g_hint_ta = hta;
            g_hint_ty = hty;
            return eval(n->a, e);
        }
        case N_INOUT: return eval(n->a, e);
        default: break;
    }
    fatal(n->line, "この書き方は、まだ使えません (%d)", n->k);
}

static Value native_keypath(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) argc; (void) argv; (void) labels;
    fatal(line, "キーパスの呼び出しがまちがっています");
}
static Value native_opfunc(Value self, int argc, Value *argv, const char **labels, int line) {
    (void) self; (void) argc; (void) argv; (void) labels;
    fatal(line, "演算子の関数の呼び出しがまちがっています");
}

/* ---------------------------------------------------------------- 形 (pattern) */

static void bind_name(Env *e, const char *name, Value v, int isconst) {
    if (name == S_underscore) { vdrop(v); return; }
    env_def(e, name, v, isconst);
}

static int match_pattern(Node *p, Value v, Env *e) {
    int ok = 0;
    switch (p->k) {
        case P_WILD: ok = 1; break;
        case P_BIND: bind_name(e, p->s, vref(v), g_bind_var ? 0 : 1); ok = 1; break;
        case P_OPT:
            if (v.t == V_NIL) return 0;
            ok = match_pattern(p->a, v, e);
            break;
        case P_TUPLE: {
            if (v.t != V_TUPLE) {
                if (p->n == 1) { ok = match_pattern(p->list[0], v, e); break; }
                return 0;
            }
            Tuple *t = (Tuple *) v.o;
            if (t->n != p->n) return 0;
            ok = 1;
            for (int i = 0; i < p->n && ok; i++) ok = match_pattern(p->list[i], t->v[i], e);
            break;
        }
        case P_IS:
            ok = type_matches(v, p->ta);
            if (ok && p->s) bind_name(e, p->s, coerce(vref(v), p->ta), 1);
            break;
        case P_ENUM: {
            if (v.t == V_NIL) { ok = p->s == S_none; break; }
            if (p->s == S_some && v.t != V_ENUM) {
                ok = p->n == 1 ? match_pattern(p->list[0], v, e) : 1;
                break;
            }
            if (v.t != V_ENUM) {
                /* static let で作った値 (.red など) と比べる */
                Type *t = builtin_type_of(v);
                if (p->c) { Type *tt = find_type(p->c->s); if (tt) t = tt; }
                Value x = implicit_get(p->s, t, p->line);
                ok = veq(x, v);
                vdrop(x);
                break;
            }
            EnumV *ev = (EnumV *) v.o;
            if (p->c && find_type(p->c->s) && find_type(p->c->s) != ev->ty) return 0;
            if (ev->ty->cases[ev->ci].name != p->s) return 0;
            ok = 1;
            if (p->flags && p->n) {
                if (p->n == ev->n) {
                    for (int i = 0; i < p->n && ok; i++) ok = match_pattern(p->list[i], ev->v[i], e);
                } else if (p->n == 1 && ev->n > 1) {
                    Tuple *t = tuple_new(ev->n);
                    for (int i = 0; i < ev->n; i++) t->v[i] = vref(ev->v[i]);
                    Value tv = vtuple(t);
                    ok = match_pattern(p->list[0], tv, e);
                    vdrop(tv);
                } else ok = 0;
            }
            break;
        }
        case P_EXPR: {
            Node *x = p->a;
            if (x->k == N_ID && x->s == S_underscore) { ok = 1; break; }
            g_hint_ty = builtin_type_of(v);
            if (v.t == V_ARR || v.t == V_DICT) g_hint_ty = NULL;
            Value pv = eval(x, e);
            if (pv.t == V_RANGE) {
                Value r = binop("~=", pv, v, p->line);
                ok = r.i != 0;
            } else if (pv.t == V_TYPE) {
                ok = builtin_type_of(v) == pv.ty;
            } else {
                Type *t = builtin_type_of(pv);
                Func *f = t ? find_static_method(t, intern("~=")) : NULL;
                if (f) { Value args[2] = {pv, v}; Value r = call_value(vobj(V_FUNC, f), 2, args, NULL, p->line); ok = r.t == V_BOOL && r.i; }
                else ok = veq(pv, v);
            }
            vdrop(pv);
            break;
        }
        default: return 0;
    }
    if (ok && p->d) { /* where */
        Value c = eval(p->d->a, e);
        ok = truthy(c, p->line);
    }
    return ok;
}

/* ---------------------------------------------------------------- 文 */

static int conds(Node *s, Env *ce) {
    for (int i = 0; i < s->n; i++) {
        Node *c = s->list[i];
        if (c->k == C_EXPR) {
            Value v = eval(c->a, ce);
            if (!truthy(v, c->line)) return 0;
        } else if (c->k == C_LET) {
            g_hint_ta = c->ta;
            Value v = eval(c->b, ce);
            if (v.t == V_NIL) return 0;
            v.opt = 0;
            v = coerce(v, c->ta);
            if (c->a->k == P_BIND) bind_name(ce, c->a->s, v, (c->flags & NF_LET) ? 1 : 0);
            else { int ok = match_pattern(c->a, v, ce); vdrop(v); if (!ok) return 0; }
        } else if (c->k == C_CASE) {
            Value v = eval(c->b, ce);
            int ok = match_pattern(c->a, v, ce);
            vdrop(v);
            if (!ok) return 0;
        }
    }
    return 1;
}

static void define_func(Env *e, FuncDef *fd) {
    capture(e);
    Func *f = func_new(fd, e, g_fr ? g_fr->owner : NULL, fd->name);
    f->owner = NULL;
    for (int i = 0; i < e->n; i++) {
        if (e->names[i] == fd->name && e->vals[i].t == V_FUNC) {
            Func *old = (Func *) e->vals[i].o;
            for (Func *x = old; x; x = x->next) if (x->fd == fd) return;
            if (old->fd) { /* 同じ名前の別の関数 (引数の名前がちがう) */
                Func *x = old;
                while (x->next) x = x->next;
                x->next = f;
                return;
            }
        }
    }
    env_def(e, fd->name, vobj(V_FUNC, f), 1);
}

static void add_meth(Func ***arr, int *n, Func *f) {
    for (int i = 0; i < *n; i++)
        if ((*arr)[i]->name == f->name) {
            Func *x = (*arr)[i];
            while (x->next) x = x->next;
            x->next = f;
            return;
        }
    *arr = xrealloc(*arr, sizeof(Func *) * (size_t) (*n + 1));
    (*arr)[(*n)++] = f;
}
static void add_prop(Prop **arr, int *n, Prop p) {
    for (int i = 0; i < *n; i++) if ((*arr)[i].name == p.name) { (*arr)[i] = p; return; }
    *arr = xrealloc(*arr, sizeof(Prop) * (size_t) (*n + 1));
    (*arr)[(*n)++] = p;
}

static void define_type(TypeDef *td, Env *e);
static void type_member_var(Type *t, Node *v, int is_proto_decl) {
    if (v->k == S_BLOCK) { for (int i = 0; i < v->n; i++) type_member_var(t, v->list[i], is_proto_decl); return; }
    if (is_proto_decl) return;
    Prop p = {0};
    p.name = v->s;
    p.init = v->b;
    p.ta = v->ta;
    p.is_let = (v->flags & NF_LET) != 0;
    p.lazy = (v->flags & NF_LAZY) != 0;
    p.get = v->fd;
    p.set = (FuncDef *) v->c;
    p.didset = (FuncDef *) v->d;
    p.willset = (FuncDef *) v->list;
    if (!p.name) return;
    if (v->flags & NF_STATIC) add_prop(&t->scomp, &t->nscomp, p);
    else if (p.get) add_prop(&t->comp, &t->ncomp, p);
    else if (t->kind == TD_PROTOCOL || t->kind < 0) {
        /* 約束の拡張に、しまう性質は書けない */
    } else {
        int idx = prop_index(t, p.name);
        if (idx >= 0) t->props[idx] = p;
        else add_prop(&t->props, &t->nprops, p);
    }
}
static void define_type(TypeDef *td, Env *e) {
    Type *t;
    if (td->kind == TD_EXTENSION) {
        t = find_type(td->name);
        if (!t) { t = type_new(TD_PROTOCOL, td->name); type_register(t); }
        for (int i = 0; i < td->nsup; i++) type_add_proto(t, td->sup[i]);
    } else {
        t = type_new(td->kind, td->name);
        t->defenv = e;
        if (e != G) capture(e);
        for (int i = 0; i < td->nsup; i++) {
            const char *s = td->sup[i];
            Type *st = find_type(s);
            if (td->kind == TD_CLASS && st && st->kind == TD_CLASS && !t->super) {
                t->super = st;
                for (int k = 0; k < st->nprops; k++) add_prop(&t->props, &t->nprops, st->props[k]);
                continue;
            }
            if (td->kind == TD_ENUM && i == 0 && st && st->kind < 0) {
                t->raw_kind = st == T_Int ? 1 : st == T_String ? 2 : st == T_Double ? 3 : st == T_Character ? 4 : 0;
                if (t->raw_kind) continue;
            }
            type_add_proto(t, s);
        }
        type_register(t);
    }
    int is_proto_decl = td->kind == TD_PROTOCOL;
    int64_t next_raw = 0;
    for (int i = 0; i < td->nm; i++) {
        Node *m = td->m[i];
        if (m->k == S_VAR || m->k == S_BLOCK) type_member_var(t, m, is_proto_decl);
        else if (m->k == S_FUNC) {
            if (is_proto_decl || !m->fd->body) continue;
            Func *f = func_new(m->fd, t->defenv, t, m->fd->name);
            if (td->kind == TD_EXTENSION) f->env = e;
            if (m->fd->name == intern("deinit")) { t->deinit = m->fd; continue; }
            if (m->fd->is_static) add_meth(&t->smeth, &t->nsmeth, f);
            else add_meth(&t->meth, &t->nmeth, f);
            if (m->fd->is_init) t->has_init = 1;
        } else if (m->k == D_CASE) {
            Case c = {0};
            c.name = m->s;
            c.nassoc = m->n;
            c.alabels = m->labels;
            if (m->a) {
                c.raw = eval(m->a, e);
                if (c.raw.t == V_INT) next_raw = c.raw.i + 1;
                if (t->raw_kind == 3 && c.raw.t == V_INT) c.raw = vdbl((double) c.raw.i);
                if (t->raw_kind == 4) c.raw.ch = 1;
            } else if (t->raw_kind == 1) c.raw = vint(next_raw++);
            else if (t->raw_kind == 2) c.raw = vstr(c.name);
            t->cases = xrealloc(t->cases, sizeof(Case) * (size_t) (t->ncase + 1));
            t->cases[t->ncase++] = c;
        } else if (m->k == S_TYPE) {
            define_type(m->td, e);
        }
    }
}

/* ブロックの中の関数と型を、先に決めておく (後ろに書いたものも使えるように) */
static void hoist(Node *b, Env *e) {
    for (int i = 0; i < b->n; i++) {
        Node *s = b->list[i];
        if (s->k == S_TYPE && s->td->kind != TD_EXTENSION) define_type(s->td, e);
    }
    for (int i = 0; i < b->n; i++) {
        Node *s = b->list[i];
        if (s->k == S_TYPE && s->td->kind == TD_EXTENSION) define_type(s->td, e);
    }
    for (int i = 0; i < b->n; i++) if (b->list[i]->k == S_FUNC) define_func(e, b->list[i]->fd);
}

static int exec_var(Node *s, Env *e) {
    if (s->fd) { /* 計算する変数 (ふつうの場所に書いたもの) */
        Func *f = func_new(s->fd, e, NULL, s->s);
        capture(e);
        (void) f;
        fatal(s->line, "計算する変数 (var x: T { … }) は、型の中だけで使えます");
    }
    Value v;
    int isconst = (s->flags & NF_LET) ? 1 : 0;
    if (s->b) {
        g_hint_ta = s->ta;
        v = eval(s->b, e);
        v = coerce(v, s->ta);
        if (s->ta && s->ta->k != TA_OPT) v.opt = 0;
    } else {
        v = NILV;
        if (isconst) isconst = 2; /* あとで 1 回だけ入れられる */
        else if (!(s->ta && s->ta->k == TA_OPT)) isconst = 0;
    }
    if (s->a->k == P_BIND) bind_name(e, s->a->s, v, isconst);
    else {
        g_bind_var = !(s->flags & NF_LET);
        int okm = match_pattern(s->a, v, e);
        g_bind_var = 0;
        if (!okm) fatal(s->line, "組 (タプル) の形が合いません");
        vdrop(v);
    }
    return X_NORMAL;
}

static int loop_ctl(int *st, const char *label) {
    if (*st == X_BREAK) {
        if (!g_label || g_label == label) { g_label = NULL; *st = X_NORMAL; return 1; }
        return 2;
    }
    if (*st == X_CONTINUE) {
        if (!g_label || g_label == label) { g_label = NULL; *st = X_NORMAL; return 0; }
        return 2;
    }
    if (*st == X_RETURN || *st == X_FALL) return 2;
    return 0;
}

static int for_body(Node *s, Env *e, Value item, int *st) {
    Env *ie = env_new(e);
    int run = 1;
    if (s->a->k == P_BIND) bind_name(ie, s->a->s, item, 1);
    else {
        run = match_pattern(s->a, item, ie);
        vdrop(item);
        if (!run && !s->flags) fatal(s->line, "for の形が合いません");
    }
    if (run && s->c) { Value c = eval(s->c, ie); run = truthy(c, s->line); }
    int r = 0;
    if (run) {
        *st = exec_block(s->d, ie, 0);
        r = loop_ctl(st, s->s);
    }
    env_drop(ie);
    return r;
}

static int exec_for(Node *s, Env *e) {
    Value seq = eval(s->b, e);
    int st = X_NORMAL, r;
    if (seq.t == V_RANGE && ((Range *) seq.o)->lo.t == V_INT) {
        Range *rg = (Range *) seq.o;
        int64_t lo = rg->lo.i;
        int open = !rg->has_hi;
        int64_t hi = open ? INT64_MAX : rg->hi.i;
        if (!open && rg->hi.t != V_INT) fatal(s->line, "範囲の両はしは同じ型にしてください");
        if (!open && !rg->closed) { if (hi == INT64_MIN) { vdrop(seq); return X_NORMAL; } hi--; }
        for (int64_t i = lo; i <= hi; i++) {
            r = for_body(s, e, vint(i), &st);
            if (r == 1) break;
            if (r == 2) { vdrop(seq); return st; }
            if (i == INT64_MAX) break;
        }
        vdrop(seq);
        return X_NORMAL;
    }
    if (seq.t == V_STR) {
        const char *p = vs(seq), *end = p + vslen(seq);
        while (p < end) {
            const char *q = gnext(p, end);
            Value c = vstr_n(p, q - p);
            c.ch = 1;
            p = q;
            r = for_body(s, e, c, &st);
            if (r == 1) break;
            if (r == 2) { vdrop(seq); return st; }
        }
        vdrop(seq);
        return X_NORMAL;
    }
    if (seq.t == V_DICT) {
        Dict *d = (Dict *) seq.o;
        static const char *kv[2];
        if (!kv[0]) { kv[0] = intern("key"); kv[1] = intern("value"); }
        for (int64_t i = 0; i < d->n; i++) {
            Tuple *t = tuple_new(2);
            t->labels = kv;
            t->v[0] = vref(d->k[i]);
            t->v[1] = vref(d->v[i]);
            r = for_body(s, e, vtuple(t), &st);
            if (r == 1) break;
            if (r == 2) { vdrop(seq); return st; }
        }
        vdrop(seq);
        return X_NORMAL;
    }
    Value arr = seq.t == V_ARR ? seq : seq_to_array(seq, s->line);
    Arr *a = (Arr *) arr.o;
    for (int64_t i = 0; i < a->n; i++) {
        r = for_body(s, e, vref(a->v[i]), &st);
        if (r == 1) break;
        if (r == 2) { vdrop(arr); return st; }
    }
    vdrop(arr);
    return X_NORMAL;
}

static int exec_switch(Node *s, Env *e) {
    Value v = eval(s->a, e);
    int st = X_NORMAL;
    int fall = 0;
    for (int i = 0; i < s->n; i++) {
        Node *c = s->list[i];
        Env *ce = env_new(e);
        int hit = fall;
        if (!hit) {
            if (c->flags == 2) hit = 1;
            else
                for (int k = 0; k < c->a->n && !hit; k++) {
                    hit = match_pattern(c->a->list[k], v, ce);
                    if (!hit && ce->n) { env_drop(ce); ce = env_new(e); }
                }
        }
        if (!hit) { env_drop(ce); continue; }
        st = exec_block(c->b, ce, 0);
        env_drop(ce);
        if (st == X_FALL) { fall = 1; st = X_NORMAL; continue; }
        if (st == X_BREAK && (!g_label || g_label == s->s)) { g_label = NULL; st = X_NORMAL; }
        break;
    }
    vdrop(v);
    return st;
}

static int exec_do(Node *s, Env *e) {
    if (!s->n) {
        int st = exec_block(s->a, e, 1);
        if (st == X_BREAK && s->s && g_label == s->s) { g_label = NULL; st = X_NORMAL; }
        return st;
    }
    Handler h;
    h.fr = g_fr;
    h.up = g_h;
    g_h = &h;
    if (setjmp(h.jb) == 0) {
        int st = exec_block(s->a, e, 1);
        g_h = h.up;
        return st;
    }
    g_h = h.up;
    g_fr = h.fr;
    Value err = g_thrown;
    for (int i = 0; i < s->n; i++) {
        Node *c = s->list[i];
        Env *ce = env_new(e);
        int hit = 1;
        if (c->a) hit = match_pattern(c->a, err, ce);
        else env_def(ce, S_error, vref(err), 1);
        if (!hit) { env_drop(ce); continue; }
        int st = exec_block(c->b, ce, 0);
        env_drop(ce);
        vdrop(err);
        return st;
    }
    throw_value(err);
    return X_NORMAL;
}

static int exec(Node *s, Env *e) {
    g_line = s->line;
    switch (s->k) {
        case S_EXPR: {
            Value v = eval(s->a, e);
            vdrop(v);
            return X_NORMAL;
        }
        case S_VAR: return exec_var(s, e);
        case S_BLOCK: {
            for (int i = 0; i < s->n; i++) { int st = exec(s->list[i], e); if (st) return st; }
            return X_NORMAL;
        }
        case S_IF: {
            int need = 0;
            for (int i = 0; i < s->n; i++) if (s->list[i]->k != C_EXPR) need = 1;
            Env *ce = need ? env_new(e) : e;
            int st = X_NORMAL;
            if (conds(s, ce)) st = exec_block(s->a, ce, !need);
            else if (s->b) st = s->b->k == S_IF ? exec(s->b, e) : exec_block(s->b, e, 1);
            if (need) env_drop(ce);
            return st;
        }
        case S_GUARD: {
            if (conds(s, e)) return X_NORMAL;
            int st = exec_block(s->a, e, 1);
            if (st == X_NORMAL) fatal(s->line, "guard の else の中では return・break・continue・throw で抜けてください");
            return st;
        }
        case S_WHILE: {
            for (;;) {
                Env *ce = env_new(e);
                if (!conds(s, ce)) { env_drop(ce); break; }
                int st = exec_block(s->a, ce, 0);
                env_drop(ce);
                int r = loop_ctl(&st, s->s);
                if (r == 1) break;
                if (r == 2) return st;
            }
            return X_NORMAL;
        }
        case S_REPEAT: {
            for (;;) {
                int st = exec_block(s->a, e, 1);
                int r = loop_ctl(&st, s->s);
                if (r == 1) break;
                if (r == 2) return st;
                Value c = eval(s->b, e);
                if (!truthy(c, s->line)) break;
            }
            return X_NORMAL;
        }
        case S_FOR: return exec_for(s, e);
        case S_SWITCH: return exec_switch(s, e);
        case S_RETURN: {
            if (s->a) {
                g_hint_ta = g_fr && g_fr->fd ? g_fr->fd->ret : NULL;
                if (g_fr && g_fr->fd && g_fr->fd->is_init && s->a->k == N_NIL) { g_init_fail = 1; g_ret = NILV; return X_RETURN; }
                g_ret = eval(s->a, e);
            } else {
                g_ret = NILV;
                if (g_fr && g_fr->fd && g_fr->fd->is_init) { /* init の中の return は、そのまま終わる */ }
            }
            return X_RETURN;
        }
        case S_BREAK: g_label = s->s; return X_BREAK;
        case S_CONTINUE: g_label = s->s; return X_CONTINUE;
        case S_FALL: return X_FALL;
        case S_THROW: {
            Value v = eval(s->a, e);
            throw_value(v);
            return X_NORMAL;
        }
        case S_DO: return exec_do(s, e);
        case S_FUNC: define_func(e, s->fd); return X_NORMAL;
        case S_TYPE: define_type(s->td, e); return X_NORMAL;
        case S_DEFER: return X_NORMAL;
        case S_NOP: return X_NORMAL;
        default: fatal(s->line, "この文は、まだ使えません (%d)", s->k);
    }
}

static void run_defers(Node **d, int nd, Env *e) {
    Value sr = g_ret;
    const char *sl = g_label;
    for (int i = nd - 1; i >= 0; i--) exec_block(d[i]->a, e, 1);
    g_ret = sr;
    g_label = sl;
}

static int exec_block(Node *b, Env *e, int newscope) {
    Env *volatile be = newscope ? env_new(e) : e;
    int has_decl = 0;
    volatile int has_defer = 0;
    for (int i = 0; i < b->n; i++) {
        int k = b->list[i]->k;
        if (k == S_FUNC || k == S_TYPE) has_decl = 1;
        else if (k == S_DEFER) has_defer = 1;
    }
    if (has_decl) hoist(b, be);
    int st = X_NORMAL;
    if (!has_defer) {
        for (int i = 0; i < b->n; i++) {
            Node *s = b->list[i];
            if (s->k == S_FUNC || s->k == S_TYPE) continue;
            st = exec(s, be);
            if (st) break;
        }
        if (newscope) env_drop(be);
        return st;
    }
    Node **volatile defers = NULL;
    volatile int nd = 0;
    Handler h;
    h.fr = g_fr;
    h.up = g_h;
    g_h = &h;
    if (setjmp(h.jb) == 0) {
        for (int i = 0; i < b->n; i++) {
            Node *s = b->list[i];
            if (s->k == S_FUNC || s->k == S_TYPE) continue;
            if (s->k == S_DEFER) {
                defers = xrealloc(defers, sizeof(Node *) * (size_t) (nd + 1));
                defers[nd] = s;
                nd = nd + 1;
                continue;
            }
            st = exec(s, be);
            if (st) break;
        }
        g_h = h.up;
        run_defers(defers, nd, be);
        free(defers);
        if (newscope) env_drop(be);
        return st;
    }
    g_h = h.up;
    g_fr = h.fr;
    Value err = g_thrown;
    run_defers(defers, nd, be);
    throw_value(err);
    return X_NORMAL;
}

/* ---------------------------------------------------------------- はじめ */

int run_program(Node **stmts, int n) {
    S_self = intern("self");
    S_init = intern("init");
    S_error = intern("error");
    S_newValue = intern("newValue");
    S_oldValue = intern("oldValue");
    S_subscript = intern("subscript");
    S_rawValue = intern("rawValue");
    S_allCases = intern("allCases");
    S_default = intern("default");
    S_some = intern("some");
    S_none = intern("none");
    S_swap = intern("swap");
    S_description = intern("description");
    S_localized = intern("localizedDescription");
    S_underscore = intern("_");
    for (int i = 0; i < 10; i++) { char b[4] = {'$', (char) ('0' + i), 0}; S_dollar[i] = intern(b); }
    G = env_new(NULL);
    G->captured = 1;
    G->fnscope = 1;
    T_Int = type_new(-1, intern("Int"));
    T_Double = type_new(-1, intern("Double"));
    T_String = type_new(-1, intern("String"));
    T_Bool = type_new(-1, intern("Bool"));
    T_Array = type_new(-1, intern("Array"));
    T_Dict = type_new(-1, intern("Dictionary"));
    T_Set = type_new(-1, intern("Set"));
    T_Character = type_new(-1, intern("Character"));
    Type *bts[] = {T_Int, T_Double, T_String, T_Bool, T_Array, T_Dict, T_Set, T_Character};
    for (int i = 0; i < 8; i++) type_register(bts[i]);
    const char *num[] = {"Numeric", "Comparable", "Equatable", "Hashable", "CustomStringConvertible", "AdditiveArithmetic", NULL};
    for (int i = 0; num[i]; i++) { type_add_proto(T_Int, num[i]); type_add_proto(T_Double, num[i]); }
    type_add_proto(T_Int, "BinaryInteger");
    type_add_proto(T_Int, "FixedWidthInteger");
    type_add_proto(T_Int, "SignedInteger");
    type_add_proto(T_Double, "FloatingPoint");
    type_add_proto(T_Double, "BinaryFloatingPoint");
    const char *col[] = {"Sequence", "Collection", "BidirectionalCollection", "RandomAccessCollection", "Equatable", "Hashable", "CustomStringConvertible", NULL};
    for (int i = 0; col[i]; i++) { type_add_proto(T_Array, col[i]); type_add_proto(T_String, col[i]); type_add_proto(T_Set, col[i]); type_add_proto(T_Dict, col[i]); }
    type_add_proto(T_String, "StringProtocol");
    type_add_proto(T_String, "Comparable");
    type_add_proto(T_Character, "Comparable");
    type_add_proto(T_Character, "Equatable");
    type_add_proto(T_Character, "Hashable");
    lib_init(G);
    Node blk = {0};
    blk.k = S_BLOCK;
    blk.list = stmts;
    blk.n = n;
    int st = exec_block(&blk, G, 0);
    (void) st;
    fflush(stdout);
    return 0;
}

