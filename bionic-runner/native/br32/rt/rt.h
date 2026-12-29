/*
 * br32 の実行の仕組み (libbr32rt.so、Android の 64bit の ARM 用)。
 * 翻訳した 32bit の部品 (.so) を、アプリのプロセスの中で動かす。
 *   - ゲストのメモリは下の 4GB に置く (ゲストの番地 = 本物の番地)
 *   - ゲストが使う libc・JNI などの関数は「橋渡し (thunk)」でホストの関数につなぐ
 */
#ifndef BR32_RT_H
#define BR32_RT_H

#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include "../cpu.h"
#include "../rt_core.h"

/* ------------------------------------------------------------------ 記録 */
void rt_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rt_fatal(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));

/* ------------------------------------------------------------------ 下の 4GB のメモリ (rt_mem.c) */
/* 下の 4GB に場所を取る (ページ単位)。取れなければ 0 */
u32 lo_map(u32 size, int prot);
void lo_unmap(u32 addr, u32 size);
/* ゲスト用の malloc (下の 4GB) */
u32 g_malloc(u32 size);
u32 g_calloc(u32 n, u32 size);
u32 g_realloc(u32 p, u32 size);
u32 g_memalign(u32 align, u32 size);
void g_free(u32 p);
u32 g_usable(u32 p);
/* 文字列をゲストのメモリに写す */
u32 g_strdup(const char *s);
u32 g_memdup(const void *p, u32 n);

static inline void *G(u32 a) { return (void *) (uintptr_t) a; }
static inline u32 GA(const void *p) { return (u32) (uintptr_t) p; }
static inline int is_low(const void *p) { return (uintptr_t) p < 0x100000000ull; }

/* ------------------------------------------------------------------ スレッドごと (rt_thread.c) */
typedef struct gthread {
    cpu_t c;                /* 先頭であること */
    u32 stack_lo, stack_size;
    u32 errno_addr;         /* ゲストの errno の場所 */
    u32 tls_block;          /* TPIDRURO が指す場所 */
    void *host_env;         /* JNIEnv* (ホスト) */
    u32 guest_env;          /* ゲストの JNIEnv* */
    /* JNI の局所の参照 */
    void **locals;
    u32 nlocals, caplocals;
    u32 *frames;            /* 局所の枠の始まり */
    u32 nframes, capframes;
    int attached_by_us;
} gthread_t;

gthread_t *rt_self(void);   /* いまのスレッドの状態 (無ければ作る) */
void rt_errno_out(gthread_t *t);  /* ホストの errno をゲストへ */

/* ------------------------------------------------------------------ 部品 (rt_load.c) */
typedef struct glib {
    char name[128];
    u32 base, size;         /* 下の 4GB の置き場所 */
    const u8 *file;         /* もとの 32bit の ELF */
    u32 file_size;
    u32 dynsym, dynstr, nsym;
    u32 hash;               /* DT_HASH (番地、置き場所から) */
    u32 gnuhash;
    u32 exidx, exidx_count; /* C++ の例外の表 */
    u32 phdr, phnum;
    void *host_handle;      /* 生成した arm64 の .so (dlopen の手がかり) */
    const struct br32_desc *desc;
    int inited;
    struct glib *next;
    const char **needed;
    int nneeded;
} glib_t;

extern glib_t *g_libs;
extern pthread_mutex_t g_lock;      /* 部品・橋渡しの表のための鍵 */

/* 名前で記号を探す (ゲストの部品の中)。見つからなければ 0 */
u32 rt_find_guest_sym(const char *name, glib_t *skip);
glib_t *rt_lib_of(u32 addr);
/* 名前のゲストの部品を読み込む (生成した .so を dlopen)。0 なら失敗 */
glib_t *rt_load_by_name(const char *name);

/* ------------------------------------------------------------------ 橋渡し (rt_thunk.c) */
typedef void (*thunk_fn)(cpu_t *c, void *data);

/* 橋渡しを作って、ゲストの番地 (ARM の形) を返す */
u32 thunk_new(thunk_fn fn, void *data, const char *name);
/* 名前からゲストの番地を作る (libc などの関数・知らないものはホストの部品から探す)。
   data_out が 0 以外なら、データの記号 (変数) の場所も探す */
u32 thunk_for_symbol(const char *name, int *is_data);
void thunk_init(void);
int thunk_dispatch(cpu_t *c, u32 key);

/* 引数の読み方 (AAPCS、softfp) */
typedef struct { cpu_t *c; int ncrn; u32 nsaa; } gargs_t;
static inline void ga_init(gargs_t *g, cpu_t *c) { g->c = c; g->ncrn = 0; g->nsaa = 0; }
u32 ga_u32(gargs_t *g);
u64 ga_u64(gargs_t *g);
static inline void ret_u32(cpu_t *c, u32 v) { c->r[0] = v; }
static inline void ret_u64(cpu_t *c, u64 v) { c->r[0] = (u32) v; c->r[1] = (u32) (v >> 32); }

/* ゲストの関数を呼ぶ (引数は u32 の並び。64bit は 2 つで、偶数にそろえて) */
u32 gcall(u32 fn, int n, const u32 *args);
u64 gcall64(u32 fn, int n, const u32 *args);

/* ホストの関数を、型の文字列で呼ぶ (rt_thunk.c) */
u64 host_call(void *fn, const char *sig, cpu_t *c, double *dret);

/* 下の 4GB に置けないホストの物 (FILE* など) を 32bit の札にする */
u32 handle_put(void *host, int kind);
void *handle_get(u32 h, int kind);
void handle_del(u32 h);
enum { H_ANY = 0, H_FILE, H_DIR, H_DL, H_LOCALE, H_EGL, H_ANDROID, H_PTHREAD };

/* ホストの部品から記号を探す */
void *host_sym(const char *name);
void host_lib_open(const char *name);
/* FILE* (rt_stdio.c) */
void *gfile_get(u32 g);
u32 gfile_put(void *host);
void gfile_del(u32 g);
void stdio_init(void);

/* libc の橋渡しの表 (rt_libc.c) */
typedef struct { const char *name; const char *sig; void *fn; thunk_fn special; } tdef_t;
extern const tdef_t g_libc_defs[];
extern const int g_libc_ndefs;
extern const tdef_t g_gl_defs[];
extern const int g_gl_ndefs;
/* データの記号 (stdin など)。見つかれば番地 */
u32 libc_data_symbol(const char *name);
void libc_init(void);
/* 書式つきの出力 (printf の仲間)。va はゲストの引数の読み手 */
int g_format(char *out, size_t cap, const char *fmt, gargs_t *va, u32 va_ptr, int use_ptr);

/* JNI (rt_jni.c) */
void jni_init(void);
u32 jni_guest_vm(void *host_vm);
u32 jni_guest_env(gthread_t *t, void *host_env);
u32 jni_local(gthread_t *t, void *obj);
void *jni_obj(gthread_t *t, u32 h);
void jni_push_frame(gthread_t *t);
void jni_pop_frame(gthread_t *t);
extern void *g_host_vm;

/* 生成した .so の情報 (conv.c と同じ並び) */
typedef struct br32_desc {
    u32 magic;              /* 'B','R','3','2' */
    u32 version;
    s64 name;               /* 部品の名前 (この構造からの差) */
    s64 guest;              /* もとの 32bit の ELF */
    u64 guest_size;
    s64 code;               /* 翻訳したコード */
    u64 code_size;
    s64 ents;               /* 入口の表 (key, off) */
    u64 nent;
    s64 funcs;              /* 外から呼ばれる関数 (JNI) の表 */
    u64 nfunc;
} br32_desc_t;

typedef struct {
    u32 key;                /* ゲストの番地 | T (リンク時) */
    u32 kind;               /* 0 = JNI_OnLoad、1 = JNI_OnUnload、2 = Java_ (shorty)、3 = 型が分からない、4 = C の関数 (sig) */
    s64 sig;                /* 型の文字列 (この構造からの差。無ければ 0) */
    s64 desc;               /* br32_desc_t (この構造からの差) */
} br32_func_t;

typedef struct { u32 key, off; } br32_ent_t;

#define BR32_MAGIC 0x32335242u

/* rt_sync.c: pthread の物 (ゲストの 4 バイトの場所 → ホストの物) */
enum { SY_MUTEX = 1, SY_COND, SY_RWLOCK, SY_SEM };
void *sync_obj(u32 gaddr, int kind);
void sync_del(u32 gaddr, int kind);
/* rt_libc.c */
u32 g_intern(const char *s);       /* ホストの文字列を下の 4GB に写す (同じものは 1 つ) */
void syscall_hook_init(void);
glib_t *rt_lib_of(u32 addr);
u32 rt_dlsym_guest(glib_t *l, const char *name, int *found);
void br32_register(const br32_desc_t *d);
int jni_register_natives(gthread_t *t, void *cls, u32 methods, int n);

#endif
