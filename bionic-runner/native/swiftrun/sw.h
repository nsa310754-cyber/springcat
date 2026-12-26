/*
 * swiftrun: Swift のソースをそのまま動かす、小さな処理系 (自作)。Swift の一部だけ。
 * 中身は「字句 → 文の木 → 木をたどって動かす」の 3 段。型はおおまかにしか調べない。
 */
#ifndef SW_H
#define SW_H
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>

/* ---------------------------------------------------------------- 字句 */

enum { TK_EOF, TK_ID, TK_INT, TK_DBL, TK_STR, TK_OP, TK_PUNCT };

typedef struct StrPart { int is_expr; char *text; int line; struct Node *expr; } StrPart;
typedef struct StrLit { int n; StrPart *p; } StrLit;

typedef struct Token {
    int t, line;
    const char *s;    /* 名前・記号 (同じ名前は同じ場所 = intern 済み) */
    int64_t i;
    double d;
    StrLit *str;
    unsigned sp_before : 1, sp_after : 1, nl_before : 1;
} Token;

const char *intern(const char *s);
const char *intern_n(const char *s, size_t n);
Token *lex(const char *src, int line0, int *ntok);

/* ---------------------------------------------------------------- 型の書き方 (おおまか) */

enum { TA_ANY, TA_NAMED, TA_ARR, TA_DICT, TA_OPT, TA_TUPLE, TA_FUNC, TA_SET };
typedef struct TypeAnn { int k; const char *name; struct TypeAnn *a, *b; } TypeAnn;

/* ---------------------------------------------------------------- 文の木 */

enum {
    /* 式 */
    N_INT, N_DBL, N_STR, N_BOOL, N_NIL, N_ID, N_ARRAY, N_DICT, N_TUPLE, N_CALL, N_MEMBER, N_OPTCHAIN, N_INDEX,
    N_UNARY, N_BINARY, N_ASSIGN, N_TERNARY, N_CLOSURE, N_FORCE, N_OPTWRAP, N_RANGE, N_IS, N_AS, N_SELF, N_SUPER,
    N_IMPLICIT, N_TRY, N_INOUT, N_OPFUNC, N_TYPEREF, N_AND, N_OR, N_NILCOAL, N_KEYPATH,
    /* 文 */
    S_EXPR, S_VAR, S_IF, S_GUARD, S_WHILE, S_REPEAT, S_FOR, S_SWITCH, S_RETURN, S_BREAK, S_CONTINUE, S_FALL,
    S_THROW, S_DO, S_DEFER, S_BLOCK, S_FUNC, S_TYPE, S_NOP,
    /* 型の中 */
    D_CASE,
    /* 形 (pattern) */
    P_WILD, P_BIND, P_TUPLE, P_EXPR, P_ENUM, P_IS, P_OPT,
    /* 条件 (if let など) */
    C_EXPR, C_LET, C_CASE
};

typedef struct Node Node;
struct FuncDef;
struct TypeDef;
struct Node {
    int k, line;
    Node *a, *b, *c, *d;
    Node **list;
    int n;
    const char **labels;
    const char *s;
    int64_t i;
    double dv;
    int flags;
    TypeAnn *ta;
    StrLit *str;
    struct FuncDef *fd;
    struct TypeDef *td;
};

/* flags */
#define NF_LET 1        /* let (var でない) */
#define NF_CLOSED 2     /* ... (..< でない) */
#define NF_TRYQ 4       /* try? */
#define NF_TRYBANG 8    /* try! */
#define NF_ASQ 16       /* as? */
#define NF_ASBANG 32    /* as! */
#define NF_STATIC 64
#define NF_TRAILING 128 /* 後ろに付けたクロージャがある */
#define NF_LAZY 256
#define NF_WEAK 512
#define NF_CHAIN 0x10000 /* a?.b の ? の後ろ */

typedef struct Param {
    const char *label; /* 外から見た名前。NULL は _ */
    const char *name;
    TypeAnn *ta;
    Node *def;
    int inout, variadic;
} Param;

typedef struct FuncDef {
    const char *name;
    int np;
    Param *p;
    TypeAnn *ret;
    Node *body;       /* S_BLOCK */
    int mutating, is_static, throws, is_init, failable, is_closure, line;
    int is_getter;    /* 計算した性質 (get) */
} FuncDef;

enum { TD_STRUCT, TD_CLASS, TD_ENUM, TD_PROTOCOL, TD_EXTENSION };
typedef struct TypeDef {
    int kind;
    const char *name;
    int nsup;
    const char **sup;  /* 親のクラス・守る約束 (protocol)・元の値の型 */
    int nm;
    Node **m;          /* 中身 (S_VAR・S_FUNC・D_CASE・S_TYPE) */
    int line;
} TypeDef;

Node *parse_program(Token *t, int nt, int *nstmt);
Node *parse_expr_src(const char *src, int line);
Node *new_node(int k, int line);

/* ---------------------------------------------------------------- 値 */

enum { V_NIL, V_BOOL, V_INT, V_DBL, V_STR, V_ARR, V_DICT, V_SET, V_TUPLE, V_FUNC, V_INST, V_ENUM, V_TYPE, V_RANGE };

typedef struct Obj { int rc, t; } Obj;
typedef struct Value {
    uint8_t t, opt, ch;  /* opt: 「Optional」として作られた値。ch: 1 文字 (Character) */
    union { int64_t i; double d; Obj *o; struct Type *ty; };
} Value;

typedef struct Str { Obj h; int64_t len, cap, nch; char *s; } Str;
typedef struct Arr { Obj h; int64_t n, cap; Value *v; } Arr;
typedef struct Dict { Obj h; int64_t n, cap; Value *k, *v; int64_t *ix; int64_t icap; } Dict;
typedef struct Tuple { Obj h; int n; const char **labels; Value v[]; } Tuple;
typedef struct Env Env;
typedef struct Interp Interp;
typedef Value (*NatFn)(Value self, int argc, Value *argv, const char **labels, int line);
typedef struct Func {
    Obj h;
    FuncDef *fd;
    Env *env;
    Value self;          /* 型のメソッドなら、その物 */
    int has_self;
    struct Type *owner;  /* メソッドを持つ型 (super のため) */
    struct Func *next;   /* 同じ名前の別のもの (引数の名前で選ぶ) */
    NatFn nat;
    const char *name;
    void *data;
} Func;
typedef struct Type Type;
typedef struct Inst { Obj h; Type *ty; int n; Value f[]; } Inst;
typedef struct EnumV { Obj h; Type *ty; int ci, n; Value v[]; } EnumV;
typedef struct Range { Obj h; Value lo, hi; int closed, has_lo, has_hi; } Range;

/* 型 (struct・class・enum・protocol) */
typedef struct Prop { const char *name; Node *init; TypeAnn *ta; int is_let, lazy, done; FuncDef *get, *set, *didset, *willset; } Prop;
typedef struct Case { const char *name; Value raw; int nassoc; const char **alabels; } Case;
struct Type {
    int kind;            /* TD_STRUCT など。組み込みの型は -1 */
    const char *name;
    Type *super;
    int nprops; Prop *props;     /* しまう性質 (順番どおり) */
    int ncomp; Prop *comp;       /* 計算する性質 */
    int nmeth; Func **meth;      /* メソッド (同じ名前は next でつなぐ) */
    int nsmeth; Func **smeth;    /* static のメソッド */
    int nscomp; Prop *scomp;     /* static の計算する性質 */
    Env *statics;                /* static の変数 */
    int ncase; Case *cases;
    int raw_kind;                /* 0 なし / 1 Int / 2 String / 3 Double / 4 Character */
    int nproto; const char **protos;
    Env *defenv;
    int has_init, user_init;
    FuncDef *deinit;
};

/* 値の扱い (value.c) */
extern Value NILV;
Value vint(int64_t i);
Value vdbl(double d);
Value vbool(int b);
Value vstr(const char *s);
Value vstr_n(const char *s, int64_t n);
Value vstr_take(char *s, int64_t n);
Value vchar_cp(uint32_t cp);
Value vobj(int t, void *o);
Value vtype(Type *t);
Value vref(Value v);
void vdrop(Value v);
void vset(Value *slot, Value v);  /* 前の値を捨てて入れる (v はもらう) */
Arr *arr_new(int64_t cap);
void arr_push(Arr *a, Value v);   /* v はもらう */
Value varr(Arr *a);
Dict *dict_new(void);
int64_t dict_find(Dict *d, Value k);
void dict_set(Dict *d, Value k, Value v); /* k・v はもらう */
int dict_remove(Dict *d, Value k);
Value vdict(Dict *d, int set);
Tuple *tuple_new(int n);
Value vtuple(Tuple *t);
Range *range_new(void);
Inst *inst_new(Type *ty, int n);
EnumV *enumv_new(Type *ty, int ci, int n);
Value make_unique(Value *slot);   /* 書く前に、ほかと分ける (コピー オン ライト) */
int veq(Value a, Value b);
int vcmp(Value a, Value b, int line);
uint64_t vhash(Value v);
int truthy(Value v, int line);
char *vdesc(Value v, int debug);  /* 説明の文字 (malloc) */
const char *type_name_of(Value v);
int64_t str_count(Str *s);
const char *vs(Value v);
const char *gnext(const char *p, const char *end);           /* 文字列の中身 (V_STR だけ) */
int64_t vslen(Value v);
uint32_t utf8_dec(const char **p);
int utf8_enc(uint32_t c, char *o);
char *fmt_double(double d);

/* ---------------------------------------------------------------- 名前の置き場 */

struct Env { Obj h; Env *parent; int n, cap; const char **names; Value *vals; uint8_t *isconst; uint8_t captured, fnscope; };
Env *env_new(Env *parent);
void env_def(Env *e, const char *name, Value v, int isconst); /* v はもらう */
Value *env_find(Env *e, const char *name, int *isconst);
void env_drop(Env *e);

/* ---------------------------------------------------------------- 動かす (eval.c) */

extern const char *g_file;
extern const char *g_module;
_Noreturn void fatal(int line, const char *fmt, ...);
Value call_value(Value f, int argc, Value *argv, const char **labels, int line); /* 引数は借りる */
Value call_method_name(Value recv, const char *name, int argc, Value *argv, const char **labels, int line);
Type *find_type(const char *name);
Type *builtin_type_of(Value v);
Value binop(const char *op, Value a, Value b, int line);
void throw_value(Value v);
int run_program(Node **stmts, int n);
extern Type *T_Int, *T_Double, *T_String, *T_Bool, *T_Array, *T_Dict, *T_Set, *T_Character;

/* 組み込み (lib.c) */
void lib_init(Env *g);
int lib_member(Value recv, const char *name, Value *out, int line);            /* 性質 */
int lib_method(Value *recvp, Value recv, const char *name, int argc, Value *argv, const char **labels,
               Value *out, int line);                                         /* メソッド */
int lib_is_mutating(Value recv, const char *name);
int lib_static(Type *t, const char *name, int argc, Value *argv, const char **labels, Value *out, int line, int call);
Value lib_construct(Type *t, int argc, Value *argv, const char **labels, int line, int *ok);
Value coerce(Value v, TypeAnn *ta);
int type_matches(Value v, TypeAnn *ta);
Value seq_to_array(Value v, int line);
void call_inout0(Value f, Value *acc, Value x, int line);
void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
#endif
