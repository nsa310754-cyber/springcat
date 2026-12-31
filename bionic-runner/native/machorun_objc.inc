/*
 * machorun の Objective-C の仕組み (libobjc の代わり)。machorun_fw.c の中に入れて使う。中身は自作。
 *
 * - クラス: Mac のプログラムの中にあるクラス (__objc_classlist など) を読み、こちらで作ったクラス
 *   (NSObject・NSString・NSView など) とつなぐ。クラスの形 (class_t) は Mac と同じ。
 *   クラスの cache の場所 (16 バイト目) に、こちらの情報 (struct cinfo) を入れて使う
 * - メッセージ (objc_msgSend): レジスタをそのまま残して、メソッドを探して飛ぶ (下のアセンブラ)
 * - 物の数え方 (retain・release・autorelease)・ARC の関数・弱い参照 (__weak)・ブロック (^{ })
 * - CoreFoundation の物 (CFString など) は、そのまま NSString などとして使える (toll-free bridge)
 * 無いメソッドを呼ばれたら、1 回だけ知らせて 0 (nil) を返す (MACHORUN_STRICT=1 なら止める)。
 */

typedef void *id;
typedef const char *SEL;
typedef struct ocls ocls;

/* Mac と同じ形のクラス */
struct ocls { ocls *isa; ocls *super; struct cinfo *info; void *vtab; uintptr_t data; };

/* メソッドの表 (名前 → 関数) */
struct mtab { SEL *k; void **v; uint32_t cap, n; };
/* 探した結果の控え (読むのは鍵なし) */
struct centry { SEL k; void *v; };
struct ccache { uint32_t mask, n; struct centry e[]; };

#define CINFO_MAGIC 0x434c5331u
struct cinfo {
    uint32_t magic;
    int meta, builtin, inited, has_cxx, realized, swift;
    const char *name;
    ocls *cls, *nonmeta;
    size_t isize;
    struct mtab own;
    struct ccache *cache;
    const uint8_t *ro;
    const char **protos; int nprotos;   /* こちらのクラスが守る約束 (protocol) の名前 */
    const uint8_t *iprotos;            /* Mac のプログラムのクラスの protocol_list_t */
    void *(*cf_new)(void);
};

static pthread_mutex_t rt_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static void *objc_fwd_ptr(void);
static ocls *C_NSObject, *C_Protocol, *C_NSString, *C_NSCFString, *C_NSConstStr, *C_NSNumber, *C_NSCFNumber,
    *C_NSCFBool, *C_NSNull, *C_NSArray, *C_NSMutableArray, *C_NSCFArray, *C_NSDictionary, *C_NSMutableDictionary,
    *C_NSCFDictionary, *C_NSData, *C_NSMutableData, *C_NSCFData, *C_NSURL, *C_NSAttrStr, *C_NSMutAttrStr,
    *C_NSCFAttrStr, *C_NSFont, *C_NSParaStyle, *C_NSMutParaStyle, *C_NSCFType, *C_GlobalBlock, *C_StackBlock,
    *C_MallocBlock, *C_NSMutableString;

/* ---------------------------------------------------------------- 名前 (selector) */

struct selset { const char **v; uint32_t cap, n; };
static struct selset sels;
static pthread_mutex_t sel_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t str_hash(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) h = (h ^ (uint8_t) *s++) * 16777619u;
    return h;
}
static SEL sel_intern(const char *s) {
    if (!s) return NULL;
    pthread_mutex_lock(&sel_lock);
    if (sels.n * 2 >= sels.cap) {
        uint32_t nc = sels.cap ? sels.cap * 2 : 4096;
        const char **nv = calloc(nc, sizeof(char *));
        for (uint32_t i = 0; i < sels.cap; i++) {
            if (!sels.v[i]) continue;
            uint32_t h = str_hash(sels.v[i]) & (nc - 1);
            while (nv[h]) h = (h + 1) & (nc - 1);
            nv[h] = sels.v[i];
        }
        free(sels.v);
        sels.v = nv;
        sels.cap = nc;
    }
    uint32_t h = str_hash(s) & (sels.cap - 1);
    while (sels.v[h]) {
        if (strcmp(sels.v[h], s) == 0) { const char *r = sels.v[h]; pthread_mutex_unlock(&sel_lock); return r; }
        h = (h + 1) & (sels.cap - 1);
    }
    sels.v[h] = strdup(s);
    sels.n++;
    const char *r = sels.v[h];
    pthread_mutex_unlock(&sel_lock);
    return r;
}

/* ---------------------------------------------------------------- メソッドの表と控え */

static uint32_t ptr_hash(const void *p) { uint64_t x = (uint64_t) (uintptr_t) p; x ^= x >> 17; x *= 0x9e3779b97f4a7c15ull; return (uint32_t) (x >> 32); }
static void *mtab_get(const struct mtab *t, SEL s) {
    if (!t->cap) return NULL;
    uint32_t h = ptr_hash(s) & (t->cap - 1);
    while (t->k[h]) {
        if (t->k[h] == s) return t->v[h];
        h = (h + 1) & (t->cap - 1);
    }
    return NULL;
}
static void mtab_put(struct mtab *t, SEL s, void *imp) {
    if ((t->n + 1) * 2 >= t->cap) {
        uint32_t nc = t->cap ? t->cap * 2 : 16;
        SEL *nk = calloc(nc, sizeof(SEL));
        void **nv = calloc(nc, sizeof(void *));
        for (uint32_t i = 0; i < t->cap; i++) {
            if (!t->k[i]) continue;
            uint32_t h = ptr_hash(t->k[i]) & (nc - 1);
            while (nk[h]) h = (h + 1) & (nc - 1);
            nk[h] = t->k[i];
            nv[h] = t->v[i];
        }
        free(t->k);
        free(t->v);
        t->k = nk;
        t->v = nv;
        t->cap = nc;
    }
    uint32_t h = ptr_hash(s) & (t->cap - 1);
    while (t->k[h] && t->k[h] != s) h = (h + 1) & (t->cap - 1);
    if (!t->k[h]) t->n++;
    t->k[h] = s;
    t->v[h] = imp;
}
static struct ccache empty_cache_v = {0, 0, {{0, 0}}};
static uint64_t objc_empty_cache_sym[4], objc_empty_vtable_sym[4];
static void *cache_get(struct ccache *c, SEL s) {
    uint32_t m = c->mask, h = ptr_hash(s) & m;
    for (;;) {
        SEL k = __atomic_load_n(&c->e[h].k, __ATOMIC_ACQUIRE);
        if (k == s) return __atomic_load_n(&c->e[h].v, __ATOMIC_RELAXED);
        if (!k) return NULL;
        h = (h + 1) & m;
    }
}
/* rt_lock を持って呼ぶ */
static void cache_put(struct cinfo *ci, SEL s, void *imp) {
    struct ccache *c = ci->cache;
    if (c == &empty_cache_v || (c->n + 1) * 4 >= (c->mask + 1) * 3) {
        uint32_t ncap = c == &empty_cache_v ? 16 : (c->mask + 1) * 2;
        struct ccache *nc = calloc(1, sizeof(*nc) + sizeof(struct centry) * ncap);
        nc->mask = ncap - 1;
        if (c != &empty_cache_v) {
            for (uint32_t i = 0; i <= c->mask; i++) {
                if (!c->e[i].k) continue;
                uint32_t h = ptr_hash(c->e[i].k) & nc->mask;
                while (nc->e[h].k) h = (h + 1) & nc->mask;
                nc->e[h] = c->e[i];
                nc->n++;
            }
        }
        /* 古い控えは、ほかのスレッドが読んでいるかもしれないので放さない */
        __atomic_store_n(&ci->cache, nc, __ATOMIC_RELEASE);
        c = nc;
    }
    uint32_t h = ptr_hash(s) & c->mask;
    while (c->e[h].k && c->e[h].k != s) h = (h + 1) & c->mask;
    if (c->e[h].k == s) { __atomic_store_n(&c->e[h].v, imp, __ATOMIC_RELEASE); return; }
    __atomic_store_n(&c->e[h].v, imp, __ATOMIC_RELAXED);
    __atomic_store_n(&c->e[h].k, s, __ATOMIC_RELEASE);
    c->n++;
}

/* ---------------------------------------------------------------- クラスの一覧 */

static struct cinfo **all_classes;
static int nall_classes, call_classes;
static void flush_caches(void) {
    pthread_mutex_lock(&rt_lock);
    for (int i = 0; i < nall_classes; i++) __atomic_store_n(&all_classes[i]->cache, &empty_cache_v, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&rt_lock);
}
static void class_register(struct cinfo *ci) {
    if (nall_classes == call_classes) {
        call_classes = call_classes ? call_classes * 2 : 512;
        all_classes = realloc(all_classes, sizeof(*all_classes) * (size_t) call_classes);
    }
    all_classes[nall_classes++] = ci;
}
static int is_class_ptr(const ocls *c) {
    return c && c->info && (uintptr_t) c->info > 4096 && c->info->magic == CINFO_MAGIC;
}
static ocls *class_named(const char *name) {
    if (!name) return NULL;
    pthread_mutex_lock(&rt_lock);
    for (int i = 0; i < nall_classes; i++)
        if (!all_classes[i]->meta && strcmp(all_classes[i]->name, name) == 0) { ocls *c = all_classes[i]->cls; pthread_mutex_unlock(&rt_lock); return c; }
    pthread_mutex_unlock(&rt_lock);
    return NULL;
}
static struct cinfo *cinfo_new(ocls *c, const char *name, int meta) {
    struct cinfo *ci = calloc(1, sizeof(*ci));
    ci->magic = CINFO_MAGIC;
    ci->name = name;
    ci->cls = c;
    ci->meta = meta;
    ci->cache = &empty_cache_v;
    c->info = ci;
    class_register(ci);
    return ci;
}

/* こちらで作るクラス。super は先に作っておくこと */
static ocls *bclass_at(ocls *c, const char *name, ocls *super, size_t isize) {
    ocls *m = calloc(1, sizeof(ocls) + 64);
    struct cinfo *ci = cinfo_new(c, name, 0), *mi = cinfo_new(m, name, 1);
    ci->builtin = mi->builtin = 1;
    ci->realized = mi->realized = 1;
    ci->isize = isize ? isize : super ? super->info->isize : sizeof(void *);
    ci->nonmeta = mi->nonmeta = c;
    c->isa = m;
    c->super = super;
    if (super) {
        m->super = super->isa;
        m->isa = super->isa->isa; /* 根のメタクラス */
    } else {
        m->super = c;            /* 根のメタクラスの親は、根のクラス */
        m->isa = m;
    }
    return c;
}
static ocls *bclass(const char *name, ocls *super, size_t isize) { return bclass_at(calloc(1, sizeof(ocls) + 64), name, super, isize); }
/* メソッドを足す。"-名前" は物の、"+名前" はクラスのメソッド */
static void bmeth(ocls *c, const char *sel, void *imp) {
    ocls *t = sel[0] == '+' ? c->isa : c;
    pthread_mutex_lock(&rt_lock);
    mtab_put(&t->info->own, sel_intern(sel + 1), imp);
    pthread_mutex_unlock(&rt_lock);
}
static void bproto(ocls *c, const char *name) {
    struct cinfo *ci = c->info;
    ci->protos = realloc(ci->protos, sizeof(char *) * (size_t) (ci->nprotos + 1));
    ci->protos[ci->nprotos++] = name;
}

/* ---------------------------------------------------------------- 物の形と数え方 */

/* こちらで作った物の前に置く見出し */
#define OHDR_MAGIC 0x4f424a43u
struct ohdr { uint32_t magic; int32_t rc; uint32_t flags; uint32_t pad; };
#define OF_DEALLOC 1
#define OF_WEAK 2
#define OF_ASSOC 4
static struct ohdr *hdr_of(const void *o) {
    struct ohdr *h = (struct ohdr *) o - 1;
    return h->magic == OHDR_MAGIC ? h : NULL;
}

/* CF の物の種類に合うクラス */
static ocls *bridge_class(int t) {
    switch (t) {
        case T_STR: return C_NSCFString;
        case T_NUM: return C_NSCFNumber;
        case T_BOOL: return C_NSCFBool;
        case T_NULL: return C_NSNull;
        case T_ARRAY: return C_NSCFArray;
        case T_DICT: return C_NSCFDictionary;
        case T_DATA: return C_NSCFData;
        case T_URL: return C_NSURL;
        case T_ASTR: return C_NSCFAttrStr;
        case T_CTFONT: return C_NSFont;
        case T_PSTYLE: return C_NSMutParaStyle;
        default: return C_NSCFType;
    }
}
static ocls *obj_class(const void *o) {
    uint64_t w = *(const uint64_t *) o;
    if ((uint32_t) w == CF_MAGIC) return bridge_class(((const struct cfhdr *) o)->type);
    if (w == (uint64_t) (uintptr_t) cfconst_class) return C_NSConstStr;
    if (w == 0) return C_Protocol;
    return (ocls *) (uintptr_t) w;
}
/* ずっとある物 (クラス・CFSTR・ブロック・Protocol) か、数え方の種類 */
enum { K_NIL, K_CF, K_CONST, K_CLASS, K_BLOCK, K_OBJ, K_OTHER };
static int obj_kind(const void *o) {
    if (!o) return K_NIL;
    uint64_t w = *(const uint64_t *) o;
    if ((uint32_t) w == CF_MAGIC) return K_CF;
    if (w == (uint64_t) (uintptr_t) cfconst_class || w == 0) return K_CONST;
    ocls *c = (ocls *) (uintptr_t) w;
    if (c == C_GlobalBlock || c == C_StackBlock || c == C_MallocBlock) return K_BLOCK;
    if (c == C_Protocol) return K_CONST;
    if (!is_class_ptr(c)) return K_OTHER;
    if (c->info->meta) return K_CLASS;
    return hdr_of(o) ? K_OBJ : K_OTHER;
}
static int objc_is_obj(const void *o) {
    if (!o || is_cf(o) || is_cconst(o)) return 0;
    if ((uintptr_t) o & 7) return 0;
    uint64_t w = *(const uint64_t *) o;
    return w == 0 || is_class_ptr((const ocls *) (uintptr_t) w);
}

static void *objc_imp(const void *o, SEL s);
static void *call0(const void *o, SEL s) { return o ? ((void *(*)(const void *, SEL)) objc_imp(o, s))(o, s) : NULL; }
static void *call1(const void *o, SEL s, const void *a) { return o ? ((void *(*)(const void *, SEL, const void *)) objc_imp(o, s))(o, s, a) : NULL; }
static void *call2(const void *o, SEL s, const void *a, const void *b) {
    return o ? ((void *(*)(const void *, SEL, const void *, const void *)) objc_imp(o, s))(o, s, a, b) : NULL;
}
__attribute__((unused)) static void *call3(const void *o, SEL s, const void *a, const void *b, const void *c) {
    return o ? ((void *(*)(const void *, SEL, const void *, const void *, const void *)) objc_imp(o, s))(o, s, a, b, c) : NULL;
}
static long callL0(const void *o, SEL s) { return o ? ((long (*)(const void *, SEL)) objc_imp(o, s))(o, s) : 0; }
static long callL1(const void *o, SEL s, const void *a) { return o ? ((long (*)(const void *, SEL, const void *)) objc_imp(o, s))(o, s, a) : 0; }
__attribute__((unused)) static double callD0(const void *o, SEL s) { return o ? ((double (*)(const void *, SEL)) objc_imp(o, s))(o, s) : 0; }

/* よく使う名前 */
static SEL s_alloc, s_init, s_dealloc, s_description, s_isEqual, s_hash, s_copy, s_mutableCopy, s_copyWithZone,
    s_mutableCopyWithZone, s_retain, s_release, s_autorelease, s_initialize, s_load, s_cxx_destruct, s_cxx_construct,
    s_class, s_respondsTo, s_drawRect, s_UTF8String, s_length, s_count, s_objectAtIndex, s_new, s_isKindOfClass;

static void objc_dispose(void *o);
static void *objc_retain(void *o) {
    switch (obj_kind(o)) {
        case K_CF: sh_CFRetain(o); break;
        case K_OBJ: {
            struct ohdr *h = hdr_of(o);
            if (h->rc > 0) __atomic_add_fetch(&h->rc, 1, __ATOMIC_RELAXED);
            break;
        }
        default: break;
    }
    return o;
}
static void objc_release(void *o) {
    switch (obj_kind(o)) {
        case K_CF: sh_CFRelease(o); break;
        case K_BLOCK: if (obj_class(o) == C_MallocBlock) { void sh_Block_release(const void *); sh_Block_release(o); } break;
        case K_OBJ: {
            struct ohdr *h = hdr_of(o);
            if (h->rc <= 0) break;
            if (__atomic_sub_fetch(&h->rc, 1, __ATOMIC_ACQ_REL) == 0) {
                __atomic_or_fetch(&h->flags, OF_DEALLOC, __ATOMIC_ACQ_REL);
                call0(o, s_dealloc);
            }
            break;
        }
        default: break;
    }
}
static long objc_rc(const void *o) {
    switch (obj_kind(o)) {
        case K_CF: return sh_CFGetRetainCount(o);
        case K_OBJ: return hdr_of(o)->rc;
        default: return LONG_MAX;
    }
}

/* 自動で放す入れ物 (autorelease pool)。スレッドごと */
struct apool { void **v; long n, cap; };
static __thread struct apool tpool;
static void *objc_autorelease(void *o) {
    if (!o) return o;
    int k = obj_kind(o);
    if (k != K_CF && k != K_OBJ && !(k == K_BLOCK && obj_class(o) == C_MallocBlock)) return o;
    struct apool *p = &tpool;
    if (p->n == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 1024;
        p->v = realloc(p->v, sizeof(void *) * (size_t) p->cap);
    }
    p->v[p->n++] = o;
    return o;
}
static void *sh_objc_autoreleasePoolPush(void) {
    struct apool *p = &tpool;
    return (void *) (uintptr_t) (p->n + 1);
}
static void sh_objc_autoreleasePoolPop(void *tok) {
    struct apool *p = &tpool;
    long to = (long) (uintptr_t) tok - 1;
    if (to < 0) to = 0;
    while (p->n > to) {
        void *o = p->v[--p->n];
        objc_release(o);
    }
}

/* 弱い参照 (__weak): 物 → それを指す場所の一覧 */
struct wentry { void *obj; void ***locs; int n, cap; };
static struct wentry *wtab;
static int nwtab, cwtab;
static pthread_mutex_t weak_lock = PTHREAD_MUTEX_INITIALIZER;
static struct wentry *weak_find(void *o, int make) {
    for (int i = 0; i < nwtab; i++) if (wtab[i].obj == o) return &wtab[i];
    if (!make) return NULL;
    if (nwtab == cwtab) { cwtab = cwtab ? cwtab * 2 : 64; wtab = realloc(wtab, sizeof(*wtab) * (size_t) cwtab); }
    struct wentry *e = &wtab[nwtab++];
    memset(e, 0, sizeof(*e));
    e->obj = o;
    return e;
}
static void weak_unreg(void **loc, void *o) {
    struct wentry *e = weak_find(o, 0);
    if (!e) return;
    for (int i = 0; i < e->n; i++) if (e->locs[i] == (void **) loc) { e->locs[i] = e->locs[--e->n]; break; }
}
static void *sh_objc_storeWeak(void **loc, void *o) {
    pthread_mutex_lock(&weak_lock);
    void *old = *loc;
    if (old && obj_kind(old) == K_OBJ) weak_unreg(loc, old);
    if (o && obj_kind(o) == K_OBJ) {
        struct ohdr *h = hdr_of(o);
        if (h->flags & OF_DEALLOC) o = NULL;
        else {
            struct wentry *e = weak_find(o, 1);
            if (e->n == e->cap) { e->cap = e->cap ? e->cap * 2 : 4; e->locs = realloc(e->locs, sizeof(void *) * (size_t) e->cap); }
            e->locs[e->n++] = loc;
            __atomic_or_fetch(&h->flags, OF_WEAK, __ATOMIC_RELAXED);
        }
    }
    *loc = o;
    pthread_mutex_unlock(&weak_lock);
    return o;
}
static void *sh_objc_initWeak(void **loc, void *o) { *loc = NULL; return sh_objc_storeWeak(loc, o); }
static void sh_objc_destroyWeak(void **loc) { sh_objc_storeWeak(loc, NULL); }
static void *sh_objc_loadWeakRetained(void **loc) {
    pthread_mutex_lock(&weak_lock);
    void *o = *loc;
    if (o && obj_kind(o) == K_OBJ && (hdr_of(o)->flags & OF_DEALLOC)) o = NULL;
    objc_retain(o);
    pthread_mutex_unlock(&weak_lock);
    return o;
}
static void *sh_objc_loadWeak(void **loc) { return objc_autorelease(sh_objc_loadWeakRetained(loc)); }
static void sh_objc_copyWeak(void **to, void **from) { void *o = sh_objc_loadWeakRetained(from); sh_objc_initWeak(to, o); objc_release(o); }
static void sh_objc_moveWeak(void **to, void **from) { sh_objc_copyWeak(to, from); sh_objc_storeWeak(from, NULL); }
static void weak_clear(void *o) {
    pthread_mutex_lock(&weak_lock);
    struct wentry *e = weak_find(o, 0);
    if (e) {
        for (int i = 0; i < e->n; i++) if (*e->locs[i] == o) *e->locs[i] = NULL;
        free(e->locs);
        *e = wtab[--nwtab];
    }
    pthread_mutex_unlock(&weak_lock);
}

/* 付け足しの物 (objc_setAssociatedObject) */
struct assoc { void *obj; const void *key; void *val; int policy; };
static struct assoc *atab;
static int natab, catab;
static pthread_mutex_t assoc_lock = PTHREAD_MUTEX_INITIALIZER;
static void sh_objc_setAssociatedObject(void *o, const void *key, void *val, long policy) {
    int retain = (policy & 0xff) == 1 || (policy & 0xff) == 3 || policy == 01401 || policy == 01403;
    int copy = (policy & 0xff) == 3;
    if (val && copy) val = call0(val, s_copy);
    else if (val && retain) objc_retain(val);
    void *old = NULL;
    int oldr = 0;
    pthread_mutex_lock(&assoc_lock);
    int i;
    for (i = 0; i < natab; i++) if (atab[i].obj == o && atab[i].key == key) break;
    if (i < natab) { old = atab[i].val; oldr = atab[i].policy; }
    if (val) {
        if (i == natab) {
            if (natab == catab) { catab = catab ? catab * 2 : 64; atab = realloc(atab, sizeof(*atab) * (size_t) catab); }
            natab++;
        }
        atab[i] = (struct assoc) {o, key, val, retain || copy};
        if (obj_kind(o) == K_OBJ) __atomic_or_fetch(&hdr_of(o)->flags, OF_ASSOC, __ATOMIC_RELAXED);
    } else if (i < natab) {
        atab[i] = atab[--natab];
    }
    pthread_mutex_unlock(&assoc_lock);
    if (old && oldr) objc_release(old);
}
static void *sh_objc_getAssociatedObject(void *o, const void *key) {
    void *r = NULL;
    pthread_mutex_lock(&assoc_lock);
    for (int i = 0; i < natab; i++) if (atab[i].obj == o && atab[i].key == key) { r = atab[i].val; break; }
    pthread_mutex_unlock(&assoc_lock);
    return r;
}
static void sh_objc_removeAssociatedObjects(void *o) {
    for (;;) {
        void *v = NULL;
        int r = 0;
        pthread_mutex_lock(&assoc_lock);
        for (int i = 0; i < natab; i++) if (atab[i].obj == o) { v = atab[i].val; r = atab[i].policy; atab[i] = atab[--natab]; break; }
        pthread_mutex_unlock(&assoc_lock);
        if (!v) break;
        if (r) objc_release(v);
    }
}

/* 物を作る・捨てる */
static void cxx_ctor(ocls *c, void *o) {
    if (!c) return;
    cxx_ctor(c->super, o);
    if (c->info->has_cxx) {
        void *f = mtab_get(&c->info->own, s_cxx_construct);
        if (f) ((void *(*)(void *, SEL)) f)(o, s_cxx_construct);
    }
}
static void *class_createInstance_(ocls *c, size_t extra) {
    if (!is_class_ptr(c) || c->info->meta) return NULL;
    size_t sz = c->info->isize + extra;
    if (sz < sizeof(void *)) sz = sizeof(void *);
    struct ohdr *h = calloc(1, sizeof(struct ohdr) + sz);
    if (!h) return NULL;
    h->magic = OHDR_MAGIC;
    h->rc = 1;
    void *o = h + 1;
    *(ocls **) o = c;
    cxx_ctor(c, o);
    return o;
}
static void objc_dispose(void *o) {
    if (obj_kind(o) != K_OBJ) return;
    struct ohdr *h = hdr_of(o);
    /* ARC のクラスの片付け (.cxx_destruct) を、子から順に */
    for (ocls *c = obj_class(o); c; c = c->super) {
        if (!c->info->has_cxx) continue;
        void *f = mtab_get(&c->info->own, s_cxx_destruct);
        if (f) ((void (*)(void *, SEL)) f)(o, s_cxx_destruct);
    }
    if (h->flags & OF_WEAK) weak_clear(o);
    if (h->flags & OF_ASSOC) sh_objc_removeAssociatedObjects(o);
    h->magic = 0;
    *(void **) o = NULL;
    free(h);
}

/* ---------------------------------------------------------------- メソッドを探す */

static void class_init_once(ocls *c);
static void *find_imp(ocls *c, SEL s) {
    for (ocls *k = c; k; k = k->super) {
        if (!is_class_ptr(k)) break;
        void *f = mtab_get(&k->info->own, s);
        if (f) return f;
    }
    return NULL;
}
static void *cls_imp(ocls *c, SEL s) {
    struct cinfo *ci = c->info;
    void *f = cache_get(__atomic_load_n(&ci->cache, __ATOMIC_ACQUIRE), s);
    if (f) return f;
    pthread_mutex_lock(&rt_lock);
    ocls *nm = ci->nonmeta ? ci->nonmeta : c;
    if (!nm->info->inited) class_init_once(nm);
    f = find_imp(c, s);
    if (!f) f = objc_fwd_ptr();
    cache_put(ci, s, f);
    pthread_mutex_unlock(&rt_lock);
    return f;
}
static int bad_obj_warned;
__attribute__((used)) static void *objc_imp(const void *o, SEL s) {
    ocls *c = obj_class(o);
    if (!is_class_ptr(c)) {
        if (!bad_obj_warned++) fprintf(stderr, "machorun: Objective-C の物ではないもの (%p) に [%s] が送られました\n", o, s ? s : "?");
        return objc_fwd_ptr();
    }
    return cls_imp(c, s);
}
struct objc_super { void *receiver; ocls *cls; };
__attribute__((used)) static void *objc_imp_super2(const struct objc_super *sp, SEL s) {
    ocls *c = sp->cls ? sp->cls->super : NULL;
    if (!is_class_ptr(c)) return objc_fwd_ptr();
    return cls_imp(c, s);
}
__attribute__((used)) static void *objc_imp_super(const struct objc_super *sp, SEL s) {
    if (!is_class_ptr(sp->cls)) return objc_fwd_ptr();
    return cls_imp(sp->cls, s);
}
static int responds(const void *o, SEL s) {
    if (!o) return 0;
    ocls *c = obj_class(o);
    if (!is_class_ptr(c)) return 0;
    return cls_imp(c, s) != objc_fwd_ptr();
}

/* 無いメソッド: 1 回だけ知らせる */
struct fwdw { ocls *c; SEL s; };
static struct fwdw fwd_seen[512];
static int nfwd_seen;
__attribute__((used)) static void objc_fwd_warn(const void *o, SEL s) {
    ocls *c = o ? obj_class(o) : NULL;
    int isc = is_class_ptr(c) && c->info->meta;
    const char *cn = is_class_ptr(c) ? c->info->name : "?";
    pthread_mutex_lock(&rt_lock);
    int seen = 0;
    for (int i = 0; i < nfwd_seen; i++) if (fwd_seen[i].c == c && fwd_seen[i].s == s) { seen = 1; break; }
    if (!seen && nfwd_seen < 512) fwd_seen[nfwd_seen++] = (struct fwdw) {c, s};
    pthread_mutex_unlock(&rt_lock);
    if (getenv("MACHORUN_STRICT")) {
        fprintf(stderr, "machorun: 未対応のメソッド %c[%s %s]\n", isc ? '+' : '-', cn, s ? s : "?");
        exit(134);
    }
    if (!seen) fprintf(stderr, "machorun: 未対応のメソッド %c[%s %s] (何もしないで続けます)\n", isc ? '+' : '-', cn, s ? s : "?");
}

/* objc_msgSend など。引数のレジスタ (x0〜x8・q0〜q7) を残したまま、探した関数に飛ぶ */
#if defined(__aarch64__)
#define OBJC_SAVE \
    "stp x29, x30, [sp, #-224]!\n mov x29, sp\n" \
    "stp x0, x1, [sp, #16]\n stp x2, x3, [sp, #32]\n stp x4, x5, [sp, #48]\n stp x6, x7, [sp, #64]\n str x8, [sp, #80]\n" \
    "stp q0, q1, [sp, #96]\n stp q2, q3, [sp, #128]\n stp q4, q5, [sp, #160]\n stp q6, q7, [sp, #192]\n"
#define OBJC_REST \
    "ldp q0, q1, [sp, #96]\n ldp q2, q3, [sp, #128]\n ldp q4, q5, [sp, #160]\n ldp q6, q7, [sp, #192]\n" \
    "ldp x0, x1, [sp, #16]\n ldp x2, x3, [sp, #32]\n ldp x4, x5, [sp, #48]\n ldp x6, x7, [sp, #64]\n ldr x8, [sp, #80]\n" \
    "ldp x29, x30, [sp], #224\n"
#define OBJC_FN(n) ".text\n .p2align 4\n .globl " n "\n .hidden " n "\n .type " n ", %function\n" n ":\n"
__asm__(
    OBJC_FN("mr_objc_msgSend")
    "cbz x0, 1f\n"
    OBJC_SAVE
    "bl objc_imp\n mov x16, x0\n"
    OBJC_REST
    "br x16\n"
    "1: mov x1, #0\n movi d0, #0\n movi d1, #0\n movi d2, #0\n movi d3, #0\n ret\n"
    OBJC_FN("mr_objc_msgSendSuper2")
    OBJC_SAVE
    "bl objc_imp_super2\n mov x16, x0\n"
    OBJC_REST
    "ldr x0, [x0]\n br x16\n"
    OBJC_FN("mr_objc_msgSendSuper")
    OBJC_SAVE
    "bl objc_imp_super\n mov x16, x0\n"
    OBJC_REST
    "ldr x0, [x0]\n br x16\n"
    OBJC_FN("mr_objc_fwd")
    "stp x29, x30, [sp, #-16]!\n mov x29, sp\n"
    "bl objc_fwd_warn\n"
    "ldp x29, x30, [sp], #16\n"
    "mov x0, #0\n mov x1, #0\n movi d0, #0\n movi d1, #0\n movi d2, #0\n movi d3, #0\n ret\n");
extern char mr_objc_msgSend[], mr_objc_msgSendSuper2[], mr_objc_msgSendSuper[], mr_objc_fwd[];
static void *objc_fwd_ptr(void) { return mr_objc_fwd; }

/* objc_retain_x19 など (新しい Xcode が使う): そのレジスタの物を x0 に移して retain・release */
#define RR_REG(n) \
    OBJC_FN("mr_objc_retain_x" #n) "mov x0, x" #n "\n b objc_retain_c\n" \
    OBJC_FN("mr_objc_release_x" #n) "mov x0, x" #n "\n b objc_release_c\n"
__attribute__((used)) static void *objc_retain_c(void *o) { return objc_retain(o); }
__attribute__((used)) static void objc_release_c(void *o) { objc_release(o); }
__asm__(RR_REG(1) RR_REG(2) RR_REG(3) RR_REG(4) RR_REG(5) RR_REG(6) RR_REG(7) RR_REG(8) RR_REG(9) RR_REG(10)
        RR_REG(11) RR_REG(12) RR_REG(13) RR_REG(14) RR_REG(15) RR_REG(19) RR_REG(20) RR_REG(21) RR_REG(22)
        RR_REG(23) RR_REG(24) RR_REG(25) RR_REG(26) RR_REG(27) RR_REG(28));
#define RR_DECL(n) extern char mr_objc_retain_x##n[], mr_objc_release_x##n[];
RR_DECL(1) RR_DECL(2) RR_DECL(3) RR_DECL(4) RR_DECL(5) RR_DECL(6) RR_DECL(7) RR_DECL(8) RR_DECL(9) RR_DECL(10)
RR_DECL(11) RR_DECL(12) RR_DECL(13) RR_DECL(14) RR_DECL(15) RR_DECL(19) RR_DECL(20) RR_DECL(21) RR_DECL(22)
RR_DECL(23) RR_DECL(24) RR_DECL(25) RR_DECL(26) RR_DECL(27) RR_DECL(28)
#define RR_ENT(n) S("_objc_retain_x" #n, mr_objc_retain_x##n), S("_objc_release_x" #n, mr_objc_release_x##n),
#else
/* Intel Mac (x86_64): 引数のレジスタ (rdi rsi rdx rcx r8 r9、... の数の al、xmm0〜7) を残したまま、探した関数に飛ぶ */
#define OBJC_SAVE \
    "pushq %rbp\n movq %rsp, %rbp\n subq $192, %rsp\n" \
    "movq %rdi, 0(%rsp)\n movq %rsi, 8(%rsp)\n movq %rdx, 16(%rsp)\n movq %rcx, 24(%rsp)\n" \
    "movq %r8, 32(%rsp)\n movq %r9, 40(%rsp)\n movq %rax, 48(%rsp)\n" \
    "movdqu %xmm0, 64(%rsp)\n movdqu %xmm1, 80(%rsp)\n movdqu %xmm2, 96(%rsp)\n movdqu %xmm3, 112(%rsp)\n" \
    "movdqu %xmm4, 128(%rsp)\n movdqu %xmm5, 144(%rsp)\n movdqu %xmm6, 160(%rsp)\n movdqu %xmm7, 176(%rsp)\n"
#define OBJC_REST \
    "movdqu 64(%rsp), %xmm0\n movdqu 80(%rsp), %xmm1\n movdqu 96(%rsp), %xmm2\n movdqu 112(%rsp), %xmm3\n" \
    "movdqu 128(%rsp), %xmm4\n movdqu 144(%rsp), %xmm5\n movdqu 160(%rsp), %xmm6\n movdqu 176(%rsp), %xmm7\n" \
    "movq 0(%rsp), %rdi\n movq 8(%rsp), %rsi\n movq 16(%rsp), %rdx\n movq 24(%rsp), %rcx\n" \
    "movq 32(%rsp), %r8\n movq 40(%rsp), %r9\n movq 48(%rsp), %rax\n" \
    "movq %rbp, %rsp\n popq %rbp\n"
#define OBJC_FN(n) ".text\n .p2align 4\n .globl " n "\n .hidden " n "\n .type " n ", @function\n" n ":\n"
#define OBJC_ZERO "xorl %eax, %eax\n xorl %edx, %edx\n xorps %xmm0, %xmm0\n xorps %xmm1, %xmm1\n"
__asm__(
    OBJC_FN("mr_objc_msgSend")
    "testq %rdi, %rdi\n jz 1f\n"
    OBJC_SAVE
    "call objc_imp\n movq %rax, %r11\n"
    OBJC_REST
    "jmp *%r11\n"
    "1: " OBJC_ZERO "ret\n"
    /* long double (x87) を返すもの: 相手が nil なら 0 を x87 に積む */
    OBJC_FN("mr_objc_msgSend_fpret")
    "testq %rdi, %rdi\n jz 1f\n"
    OBJC_SAVE
    "call objc_imp\n movq %rax, %r11\n"
    OBJC_REST
    "jmp *%r11\n"
    "1: " OBJC_ZERO "fldz\n ret\n"
    /* 大きな構造体を返すもの: rdi = 返す場所、rsi = 相手、rdx = 名前 */
    OBJC_FN("mr_objc_msgSend_stret")
    "testq %rsi, %rsi\n jz 1f\n"
    OBJC_SAVE
    "movq %rsi, %rdi\n movq %rdx, %rsi\n call objc_imp\n movq %rax, %r11\n"
    OBJC_REST
    "jmp *%r11\n"
    "1: movq %rdi, %rax\n ret\n"
    OBJC_FN("mr_objc_msgSendSuper2")
    OBJC_SAVE
    "call objc_imp_super2\n movq %rax, %r11\n"
    OBJC_REST
    "movq (%rdi), %rdi\n jmp *%r11\n"
    OBJC_FN("mr_objc_msgSendSuper")
    OBJC_SAVE
    "call objc_imp_super\n movq %rax, %r11\n"
    OBJC_REST
    "movq (%rdi), %rdi\n jmp *%r11\n"
    OBJC_FN("mr_objc_msgSendSuper2_stret")
    OBJC_SAVE
    "movq %rsi, %rdi\n movq %rdx, %rsi\n call objc_imp_super2\n movq %rax, %r11\n"
    OBJC_REST
    "movq (%rsi), %rsi\n jmp *%r11\n"
    OBJC_FN("mr_objc_msgSendSuper_stret")
    OBJC_SAVE
    "movq %rsi, %rdi\n movq %rdx, %rsi\n call objc_imp_super\n movq %rax, %r11\n"
    OBJC_REST
    "movq (%rsi), %rsi\n jmp *%r11\n"
    OBJC_FN("mr_objc_fwd")
    "pushq %rbp\n movq %rsp, %rbp\n"
    "call objc_fwd_warn\n"
    "popq %rbp\n"
    OBJC_ZERO "ret\n");
extern char mr_objc_msgSend[], mr_objc_msgSendSuper2[], mr_objc_msgSendSuper[], mr_objc_fwd[];
extern char mr_objc_msgSend_fpret[], mr_objc_msgSend_stret[], mr_objc_msgSendSuper2_stret[], mr_objc_msgSendSuper_stret[];
static void *objc_fwd_ptr(void) { return mr_objc_fwd; }
/* objc_retain_x19 などは arm64 だけ */
#define RR_ENT(n)
#endif

/* +initialize を 1 回だけ (rt_lock を持って呼ぶ) */
static void class_init_once(ocls *c) {
    if (!is_class_ptr(c) || c->info->inited) return;
    if (c->super) class_init_once(c->super);
    c->info->inited = 1;
    c->isa->info->inited = 1;
    void *f = find_imp(c->isa, s_initialize);
    if (f) ((void (*)(void *, SEL)) f)(c, s_initialize);
}

/* ---------------------------------------------------------------- Mac のプログラムの中のクラスを読む */

static const uint8_t *ro_of(const ocls *c) { return (const uint8_t *) (c->data & 0x00007ffffffffff8ull); }
static void add_mlist(struct mtab *t, const uint8_t *ml, int *has_cxx) {
    if (!ml) return;
    uint32_t ef = *(const uint32_t *) ml, cnt = *(const uint32_t *) (ml + 4);
    uint32_t es = ef & 0xfffc;
    int small = (ef & 0x80000000u) != 0;
    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t *m = ml + 8 + (size_t) i * es;
        const char *name;
        void *imp;
        if (small) {
            int32_t no = *(const int32_t *) m, io = *(const int32_t *) (m + 8);
            const char *const *sref = (const char *const *) (m + no);
            name = (ef & 0x40000000u) ? (const char *) (m + no) : *sref;
            imp = io ? (void *) (m + 8 + io) : NULL;
        } else {
            name = *(const char *const *) m;
            imp = *(void *const *) (m + 16);
        }
        if (!name || !imp) continue;
        SEL s = sel_intern(name);
        if (has_cxx && (s == s_cxx_destruct || s == s_cxx_construct)) *has_cxx = 1;
        mtab_put(t, s, imp);
    }
}
static int swift_warned;
static void realize(ocls *c);
static void realize_one(ocls *c, int meta) {
    const uint8_t *ro = ro_of(c);
    const char *name = *(const char *const *) (ro + 24);
    struct cinfo *ci = cinfo_new(c, name, meta);
    ci->ro = ro;
    ci->realized = 1;
    ci->iprotos = *(const uint8_t *const *) (ro + 40);
    if (c->data & 3) {
        ci->swift = 1;
        if (!swift_warned++) fprintf(stderr, "machorun: Swift のクラス (%s) があります。Swift の部分は動かせません\n", name);
    }
    add_mlist(&ci->own, *(const uint8_t *const *) (ro + 32), &ci->has_cxx);
    uint32_t istart = *(const uint32_t *) (ro + 4), isz = *(const uint32_t *) (ro + 8);
    size_t sup = c->super && is_class_ptr(c->super) ? c->super->info->isize : 0;
    if (meta) { ci->isize = isz; return; }
    /* 親クラスの大きさがプログラムの思っていたのと違うときは、変数 (ivar) の場所をずらす */
    long delta = 0;
    if (sup > istart) delta = (long) ((sup - istart + 15) & ~(size_t) 15);
    const uint8_t *il = *(const uint8_t *const *) (ro + 48);
    if (il && delta) {
        uint32_t es = *(const uint32_t *) il, cnt = *(const uint32_t *) (il + 4);
        for (uint32_t i = 0; i < cnt; i++) {
            uint32_t *off = *(uint32_t *const *) (il + 8 + (size_t) i * es);
            if (off) *off += (uint32_t) delta;
        }
    }
    ci->isize = isz + (size_t) delta;
    if (ci->isize < sup) ci->isize = sup;
}
static void realize(ocls *c) {
    if (!c || is_class_ptr(c)) return;
    if (c->super && !is_class_ptr(c->super)) realize(c->super);
    realize_one(c, 0);
    ocls *m = c->isa;
    if (m && !is_class_ptr(m)) {
            realize_one(m, 1);
    }
    c->info->nonmeta = c;
    if (is_class_ptr(m)) m->info->nonmeta = c;
}
static uint8_t *sect_any(const char *name, uint64_t *sz);
static void objc_image_setup(void) {
    uint64_t n;
    pthread_mutex_lock(&rt_lock);
    const char **sr = (const char **) sect_any("__objc_selrefs", &n);
    for (uint64_t i = 0; sr && i < n / 8; i++) sr[i] = sel_intern(sr[i]);
    void **pl = (void **) sect_any("__objc_protolist", &n);
    for (uint64_t i = 0; pl && i < n / 8; i++) if (pl[i] && !*(void **) pl[i]) *(void **) pl[i] = C_Protocol;
    void **pr = (void **) sect_any("__objc_protorefs", &n);
    for (uint64_t i = 0; pr && i < n / 8; i++) if (pr[i] && !*(void **) pr[i]) *(void **) pr[i] = C_Protocol;
    ocls **cl = (ocls **) sect_any("__objc_classlist", &n);
    for (uint64_t i = 0; cl && i < n / 8; i++) realize(cl[i]);
    /* カテゴリ (あとから足したメソッド) */
    uint8_t **cat = (uint8_t **) sect_any("__objc_catlist", &n);
    for (uint64_t i = 0; cat && i < n / 8; i++) {
        const uint8_t *ct = cat[i];
        ocls *c = *(ocls *const *) (ct + 8);
        if (!c) continue;
        if (!is_class_ptr(c)) realize(c);
        if (!is_class_ptr(c)) continue;
        add_mlist(&c->info->own, *(const uint8_t *const *) (ct + 16), &c->info->has_cxx);
        add_mlist(&c->isa->info->own, *(const uint8_t *const *) (ct + 24), NULL);
    }
    pthread_mutex_unlock(&rt_lock);
    flush_caches();
}
/* +load を呼ぶ (実行できるようにした後) */
static void objc_image_load(void) {
    uint64_t n;
    ocls **cl = (ocls **) sect_any("__objc_nlclslist", &n);
    for (uint64_t i = 0; cl && i < n / 8; i++) {
        if (!is_class_ptr(cl[i])) continue;
        void *f = mtab_get(&cl[i]->isa->info->own, s_load);
        if (f) ((void (*)(void *, SEL)) f)(cl[i], s_load);
    }
    uint8_t **cat = (uint8_t **) sect_any("__objc_nlcatlist", &n);
    for (uint64_t i = 0; cat && i < n / 8; i++) {
        const uint8_t *ct = cat[i];
        ocls *c = *(ocls *const *) (ct + 8);
        const uint8_t *ml = *(const uint8_t *const *) (ct + 24);
        if (!ml || !is_class_ptr(c)) continue;
        struct mtab t = {0};
        add_mlist(&t, ml, NULL);
        void *f = mtab_get(&t, s_load);
        if (f) ((void (*)(void *, SEL)) f)(c, s_load);
        free(t.k);
        free(t.v);
    }
}

/* 名前だけ知っていて、中身の無いクラス (_OBJC_CLASS_$_名前)。親は名前から推しはかる */
static ocls *stub_class(const char *name) {
    ocls *c = class_named(name);
    if (c) return c;
    ocls *sup = C_NSObject;
    size_t l = strlen(name);
    ocls *v = class_named("NSView"), *ctl = class_named("NSControl"), *vc = class_named("NSViewController");
    if (l > 4 && strcmp(name + l - 4, "View") == 0 && v) sup = v;
    else if ((strstr(name, "Button") || strstr(name, "Field") || strstr(name, "Slider")) && ctl) sup = ctl;
    else if (strstr(name, "ViewController") && vc) sup = vc;
    if (getenv("MACHORUN_DEBUG")) fprintf(stderr, "machorun: 入っていないクラス %s (中身の無いクラスにします)\n", name);
    return bclass(strdup(name), sup, 0);
}

/* ---------------------------------------------------------------- ブロック (^{ }) */

struct blk { void *isa; int flags, reserved; void *invoke; struct blkdesc *desc; };
struct blkdesc { unsigned long reserved, size; void (*copy)(void *, const void *); void (*dispose)(const void *); };
#define BLK_NEEDS_FREE (1 << 24)
#define BLK_HAS_COPY (1 << 25)
#define BLK_GLOBAL (1 << 28)
#define BLK_RC 0xfffe
static void *sh_Block_copy(const void *p) {
    struct blk *b = (struct blk *) p;
    if (!b) return NULL;
    if (b->flags & BLK_GLOBAL) return b;
    if (b->flags & BLK_NEEDS_FREE) { __atomic_add_fetch(&b->flags, 2, __ATOMIC_RELAXED); return b; }
    struct blk *n = malloc(b->desc->size);
    memcpy(n, b, b->desc->size);
    n->isa = C_MallocBlock;
    n->flags &= ~BLK_RC;
    n->flags |= BLK_NEEDS_FREE | 2;
    if (b->flags & BLK_HAS_COPY) b->desc->copy(n, b);
    return n;
}
void sh_Block_release(const void *p);
void sh_Block_release(const void *p) {
    struct blk *b = (struct blk *) p;
    if (!b || !(b->flags & BLK_NEEDS_FREE)) return;
    if ((__atomic_sub_fetch(&b->flags, 2, __ATOMIC_ACQ_REL) & BLK_RC) == 0) {
        if (b->flags & BLK_HAS_COPY) b->desc->dispose(b);
        free(b);
    }
}
/* __block の変数 */
struct byref { void *isa; struct byref *fwd; int flags, size; void (*keep)(void *, void *); void (*destroy)(void *); };
static void sh_Block_object_assign(void *dst, const void *obj, int flags) {
    switch (flags & 0x1f) {
        case 3: /* 物 */
            objc_retain((void *) obj);
            *(const void **) dst = obj;
            break;
        case 7: /* ブロック */
            *(void **) dst = sh_Block_copy(obj);
            break;
        case 8: case 24: { /* __block の変数 */
            struct byref *src = (struct byref *) obj;
            src = src->fwd;
            if (!(src->flags & BLK_NEEDS_FREE)) {
                struct byref *c = malloc((size_t) src->size);
                memcpy(c, src, (size_t) src->size);
                c->flags = (src->flags & ~BLK_RC) | BLK_NEEDS_FREE | 4;
                c->fwd = c;
                src->fwd = c;
                if (src->flags & BLK_HAS_COPY) src->keep(c, src);
                src = c;
            } else {
                __atomic_add_fetch(&src->flags, 2, __ATOMIC_RELAXED);
            }
            *(void **) dst = src;
            break;
        }
        default: /* 弱い参照など: そのまま */
            *(const void **) dst = obj;
            break;
    }
}
static void sh_Block_object_dispose(const void *obj, int flags) {
    switch (flags & 0x1f) {
        case 3: objc_release((void *) obj); break;
        case 7: sh_Block_release(obj); break;
        case 8: case 24: {
            struct byref *b = ((struct byref *) obj)->fwd;
            if (!(b->flags & BLK_NEEDS_FREE)) break;
            if ((__atomic_sub_fetch(&b->flags, 2, __ATOMIC_ACQ_REL) & BLK_RC) == 0) {
                if (b->flags & BLK_HAS_COPY) b->destroy(b);
                free(b);
            }
            break;
        }
        default: break;
    }
}
static uint64_t sym_global_block[16], sym_stack_block[16], sym_malloc_block[16];
/* ブロックを呼ぶ */
static void *blk_call0(const void *b) { return b ? ((void *(*)(const void *)) ((const struct blk *) b)->invoke)(b) : NULL; }
__attribute__((unused)) static void *blk_call1(const void *b, const void *a) { return b ? ((void *(*)(const void *, const void *)) ((const struct blk *) b)->invoke)(b, a) : NULL; }
static void *blk_call2(const void *b, const void *a, const void *c) {
    return b ? ((void *(*)(const void *, const void *, const void *)) ((const struct blk *) b)->invoke)(b, a, c) : NULL;
}
__attribute__((unused)) static void *blk_call3(const void *b, const void *a, const void *c, const void *d) {
    return b ? ((void *(*)(const void *, const void *, const void *, const void *)) ((const struct blk *) b)->invoke)(b, a, c, d) : NULL;
}

/* ---------------------------------------------------------------- objc_ の関数 */

static void *sh_objc_retainAutorelease(void *o) { return objc_autorelease(objc_retain(o)); }
static void *sh_objc_retainBlock(void *b) { return sh_Block_copy(b); }
static void sh_objc_storeStrong(void **loc, void *o) {
    void *old = *loc;
    if (old == o) return;
    objc_retain(o);
    *loc = o;
    objc_release(old);
}
static void *sh_objc_unretained(void *o) { return o; }
static void *sh_objc_alloc(ocls *c) { return c ? call0(c, s_alloc) : NULL; }
static void *sh_objc_alloc_init(ocls *c) { return c ? call0(call0(c, s_alloc), s_init) : NULL; }
static void *sh_objc_opt_new(ocls *c) { return c ? call0(c, s_new) : NULL; }
static void *sh_objc_opt_class(void *o) { return o ? call0(o, s_class) : NULL; }
static void *sh_objc_opt_self(void *o) { return o; }
static int sh_objc_opt_isKindOfClass(void *o, ocls *c) { return o ? (int) callL1(o, s_isKindOfClass, c) : 0; }
static int sh_objc_opt_respondsToSelector(void *o, SEL s) { return o ? (int) callL1(o, s_respondsTo, s) : 0; }
static ocls *sh_objc_getClass(const char *n) { return class_named(n); }
static ocls *sh_objc_getMetaClass(const char *n) { ocls *c = class_named(n); return c ? c->isa : NULL; }
static ocls *sh_object_getClass(const void *o) { return o ? obj_class(o) : NULL; }
static ocls *sh_object_setClass(void *o, ocls *c) { ocls *old = o ? obj_class(o) : NULL; if (o && obj_kind(o) == K_OBJ) *(ocls **) o = c; return old; }
static const char *sh_class_getName(const ocls *c) { return is_class_ptr(c) ? c->info->name : "nil"; }
static const char *sh_object_getClassName(const void *o) { return o ? sh_class_getName(obj_class(o)) : "nil"; }
static ocls *sh_class_getSuperclass(const ocls *c) { return is_class_ptr(c) ? c->super : NULL; }
static int sh_class_isMetaClass(const ocls *c) { return is_class_ptr(c) && c->info->meta; }
static size_t sh_class_getInstanceSize(const ocls *c) { return is_class_ptr(c) ? c->info->isize : 0; }
static int sh_class_respondsToSelector(ocls *c, SEL s) { return is_class_ptr(c) && cls_imp(c, s) != objc_fwd_ptr(); }
static void *sh_class_getMethodImplementation(ocls *c, SEL s) { return is_class_ptr(c) ? cls_imp(c, s) : objc_fwd_ptr(); }
static void *sh_class_createInstance(ocls *c, size_t extra) { return class_createInstance_(c, extra); }
static void *sh_object_dispose(void *o) { objc_dispose(o); return NULL; }
static SEL sh_sel_registerName(const char *n) { return sel_intern(n); }
static const char *sh_sel_getName(SEL s) { return s ? s : "<null selector>"; }
static int sh_sel_isEqual(SEL a, SEL b) { return a == b; }

/* メソッドの持ち手 (Method) */
struct omethod { SEL name; const char *types; void *imp; ocls *cls; };
static struct omethod *method_handle(ocls *c, SEL s) {
    if (!is_class_ptr(c)) return NULL;
    ocls *k;
    void *f = NULL;
    for (k = c; k && is_class_ptr(k); k = k->super) if ((f = mtab_get(&k->info->own, s))) break;
    if (!f) return NULL;
    struct omethod *m = calloc(1, sizeof(*m));
    m->name = s;
    m->types = "";
    m->imp = f;
    m->cls = k;
    return m;
}
static void *sh_class_getInstanceMethod(ocls *c, SEL s) { return method_handle(c, s); }
static void *sh_class_getClassMethod(ocls *c, SEL s) { return is_class_ptr(c) ? method_handle(c->isa, s) : NULL; }
static void *sh_method_getImplementation(const struct omethod *m) { return m ? m->imp : NULL; }
static SEL sh_method_getName(const struct omethod *m) { return m ? m->name : NULL; }
static const char *sh_method_getTypeEncoding(const struct omethod *m) { return m ? m->types : NULL; }
static void *sh_method_setImplementation(struct omethod *m, void *imp) {
    if (!m) return NULL;
    void *old = m->imp;
    pthread_mutex_lock(&rt_lock);
    mtab_put(&m->cls->info->own, m->name, imp);
    pthread_mutex_unlock(&rt_lock);
    m->imp = imp;
    flush_caches();
    return old;
}
static void sh_method_exchangeImplementations(struct omethod *a, struct omethod *b) {
    if (!a || !b) return;
    void *ia = a->imp, *ib = b->imp;
    sh_method_setImplementation(a, ib);
    sh_method_setImplementation(b, ia);
}
static int sh_class_addMethod(ocls *c, SEL s, void *imp, const char *types) {
    (void) types;
    if (!is_class_ptr(c)) return 0;
    pthread_mutex_lock(&rt_lock);
    int had = mtab_get(&c->info->own, s) != NULL;
    if (!had) mtab_put(&c->info->own, s, imp);
    pthread_mutex_unlock(&rt_lock);
    flush_caches();
    return !had;
}
static void *sh_class_replaceMethod(ocls *c, SEL s, void *imp, const char *types) {
    (void) types;
    if (!is_class_ptr(c)) return NULL;
    pthread_mutex_lock(&rt_lock);
    void *old = mtab_get(&c->info->own, s);
    mtab_put(&c->info->own, s, imp);
    pthread_mutex_unlock(&rt_lock);
    flush_caches();
    return old;
}
static ocls *sh_objc_allocateClassPair(ocls *sup, const char *name, size_t extra) {
    (void) extra;
    if (class_named(name)) return NULL;
    return bclass(strdup(name), sup, 0);
}
static void sh_objc_registerClassPair(ocls *c) { (void) c; }
static int sh_class_addIvar(ocls *c, const char *name, size_t size, uint8_t align, const char *types) {
    (void) name; (void) types;
    if (!is_class_ptr(c)) return 0;
    size_t a = (size_t) 1 << align;
    c->info->isize = (c->info->isize + a - 1) & ~(a - 1);
    c->info->isize += size;
    return 1;
}

/* 約束 (protocol) */
static int plist_has(const uint8_t *pl, const char *name, int depth) {
    if (!pl || depth > 16) return 0;
    uint64_t n = *(const uint64_t *) pl;
    for (uint64_t i = 0; i < n && i < 256; i++) {
        const uint8_t *p = *(const uint8_t *const *) (pl + 8 + i * 8);
        if (!p) continue;
        const char *pn = *(const char *const *) (p + 8);
        if (pn && strcmp(pn, name) == 0) return 1;
        if (plist_has(*(const uint8_t *const *) (p + 16), name, depth + 1)) return 1;
    }
    return 0;
}
static int class_conforms(const ocls *c, const char *name) {
    for (; c && is_class_ptr(c); c = c->super) {
        const struct cinfo *ci = c->info;
        for (int i = 0; i < ci->nprotos; i++) if (strcmp(ci->protos[i], name) == 0) return 1;
        if (plist_has(ci->iprotos, name, 0)) return 1;
    }
    return 0;
}
static const char *proto_name(const void *p) { return p ? *(const char *const *) ((const uint8_t *) p + 8) : ""; }
static int sh_class_conformsToProtocol(const ocls *c, const void *p) { return p && class_conforms(c, proto_name(p)); }
static const char *sh_protocol_getName(const void *p) { return proto_name(p); }
static void *sh_objc_getProtocol(const char *n) {
    uint64_t sz;
    void **pl = (void **) sect_any("__objc_protolist", &sz);
    for (uint64_t i = 0; pl && i < sz / 8; i++) if (pl[i] && strcmp(proto_name(pl[i]), n) == 0) return pl[i];
    return NULL;
}

/* @synchronized */
static pthread_mutex_t sync_locks[64];
static void sync_init(void) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    for (int i = 0; i < 64; i++) pthread_mutex_init(&sync_locks[i], &a);
}
static int sh_objc_sync_enter(void *o) { if (o) pthread_mutex_lock(&sync_locks[ptr_hash(o) & 63]); return 0; }
static int sh_objc_sync_exit(void *o) { if (o) pthread_mutex_unlock(&sync_locks[ptr_hash(o) & 63]); return 0; }

/* 性質 (property) の読み書き */
static pthread_mutex_t prop_lock = PTHREAD_MUTEX_INITIALIZER;
static void *sh_objc_getProperty(void *self, SEL s, long off, int atomic) {
    (void) s;
    void **slot = (void **) ((char *) self + off);
    if (!atomic) return *slot;
    pthread_mutex_lock(&prop_lock);
    void *v = objc_retain(*slot);
    pthread_mutex_unlock(&prop_lock);
    return objc_autorelease(v);
}
static void set_prop(void *self, long off, void *v, int atomic, int copy) {
    if (copy == 1) v = call0(v, s_copy);
    else if (copy == 2) v = call0(v, s_mutableCopy);
    else objc_retain(v);
    void **slot = (void **) ((char *) self + off);
    if (atomic) pthread_mutex_lock(&prop_lock);
    void *old = *slot;
    *slot = v;
    if (atomic) pthread_mutex_unlock(&prop_lock);
    objc_release(old);
}
static void sh_objc_setProperty(void *self, SEL s, long off, void *v, int atomic, signed char copy) { (void) s; set_prop(self, off, v, atomic, copy); }
static void sh_objc_setProperty_atomic(void *self, SEL s, void *v, long off) { (void) s; set_prop(self, off, v, 1, 0); }
static void sh_objc_setProperty_nonatomic(void *self, SEL s, void *v, long off) { (void) s; set_prop(self, off, v, 0, 0); }
static void sh_objc_setProperty_atomic_copy(void *self, SEL s, void *v, long off) { (void) s; set_prop(self, off, v, 1, 1); }
static void sh_objc_setProperty_nonatomic_copy(void *self, SEL s, void *v, long off) { (void) s; set_prop(self, off, v, 0, 1); }
static void sh_objc_copyStruct(void *d, const void *s, long size, int atomic, int strong) {
    (void) strong;
    if (atomic) pthread_mutex_lock(&prop_lock);
    memcpy(d, s, (size_t) size);
    if (atomic) pthread_mutex_unlock(&prop_lock);
}

/* 例外: 内容を知らせて止める */
static char *objc_desc_c(const void *o);
static void sh_objc_exception_throw(void *e) {
    char *d = objc_desc_c(e);
    fprintf(stderr, "machorun: Objective-C の例外: %s\n", d);
    free(d);
    exit(134);
}
static void sh_objc_enumerationMutation(void *o) {
    (void) o;
    fprintf(stderr, "machorun: 数え上げ (for in) の途中で、入れ物が変えられました\n");
    exit(134);
}
static void *sh_objc_begin_catch(void *e) { return e; }
static void sh_objc_end_catch(void) {}
static void sh_objc_terminate(void) { fprintf(stderr, "machorun: objc_terminate\n"); exit(134); }
static int sh_objc_personality(int v, int act, uint64_t cls, void *ex, void *ctx) {
    (void) v; (void) act; (void) cls; (void) ex; (void) ctx;
    return 8; /* _URC_CONTINUE_UNWIND */
}

/* ---------------------------------------------------------------- NSObject */

static void *o_alloc(ocls *c, SEL s) { (void) s; return class_createInstance_(c, 0); }
static void *o_allocZ(ocls *c, SEL s, void *z) { (void) s; (void) z; return class_createInstance_(c, 0); }
static void *o_new(ocls *c, SEL s) { (void) s; return call0(call0(c, s_alloc), s_init); }
static void *o_self(void *o, SEL s) { (void) s; return o; }
static void *o_class_c(void *o, SEL s) { (void) s; return o; }
static void *o_class(void *o, SEL s) { (void) s; return obj_class(o); }
static void *o_superclass(void *o, SEL s) { (void) s; ocls *c = obj_class(o); return c->super; }
static void *o_superclass_c(ocls *c, SEL s) { (void) s; return c->super; }
static void o_dealloc(void *o, SEL s) { (void) s; objc_dispose(o); }
static void *o_retain(void *o, SEL s) { (void) s; return objc_retain(o); }
static void o_release(void *o, SEL s) { (void) s; objc_release(o); }
static void *o_autorelease(void *o, SEL s) { (void) s; return objc_autorelease(o); }
static long o_retainCount(void *o, SEL s) { (void) s; return objc_rc(o); }
static void *o_zone(void *o, SEL s) { (void) o; (void) s; return NULL; }
static long o_no(void *o, SEL s) { (void) o; (void) s; return 0; }
static long o_yes(void *o, SEL s) { (void) o; (void) s; return 1; }
static void o_nop(void *o, SEL s) { (void) o; (void) s; }
static void o_nop1(void *o, SEL s, void *a) { (void) o; (void) s; (void) a; }
static void o_nop2(void *o, SEL s, void *a, void *b) { (void) o; (void) s; (void) a; (void) b; }
static void o_nop3(void *o, SEL s, void *a, void *b, void *c) { (void) o; (void) s; (void) a; (void) b; (void) c; }
static void o_nop4(void *o, SEL s, void *a, void *b, void *c, void *d) { (void) o; (void) s; (void) a; (void) b; (void) c; (void) d; }
static void *o_nil(void *o, SEL s) { (void) o; (void) s; return NULL; }
static void *o_nil1(void *o, SEL s, void *a) { (void) o; (void) s; (void) a; return NULL; }
static int cls_is_sub(const ocls *c, const ocls *of) {
    for (; c && is_class_ptr(c); c = c->super) if (c == of) return 1;
    return 0;
}
static long o_isKindOf(void *o, SEL s, ocls *c) { (void) s; return cls_is_sub(obj_class(o), c); }
static long o_isMemberOf(void *o, SEL s, ocls *c) { (void) s; return obj_class(o) == c; }
static long o_isSubclassOf(ocls *k, SEL s, ocls *c) { (void) s; return cls_is_sub(k, c); }
static long o_responds(void *o, SEL s, SEL q) { (void) s; return responds(o, q); }
static long o_instResponds(ocls *c, SEL s, SEL q) { (void) s; return is_class_ptr(c) && cls_imp(c, q) != objc_fwd_ptr(); }
static long o_conforms(void *o, SEL s, void *p) { (void) s; return p && class_conforms(obj_class(o), proto_name(p)); }
static long o_conforms_c(ocls *c, SEL s, void *p) { (void) s; return p && class_conforms(c, proto_name(p)); }
static long o_isEqual(void *o, SEL s, void *p) { (void) s; return o == p; }
static unsigned long o_hash(void *o, SEL s) { (void) s; return (unsigned long) (uintptr_t) o >> 4; }
static void *o_desc(void *o, SEL s) {
    (void) s;
    char b[256];
    snprintf(b, sizeof(b), "<%s: %p>", obj_class(o)->info->name, o);
    return objc_autorelease(str_new_c(b));
}
static void *o_desc_c(ocls *c, SEL s) { (void) s; return objc_autorelease(str_new_c(c->info->name)); }
static void *o_copy(void *o, SEL s) { (void) s; return call1(o, s_copyWithZone, NULL); }
static void *o_mcopy(void *o, SEL s) { (void) s; return call1(o, s_mutableCopyWithZone, NULL); }
static void *o_perform0(void *o, SEL s, SEL q) { (void) s; return call0(o, q); }
static void *o_perform1(void *o, SEL s, SEL q, void *a) { (void) s; return call1(o, q, a); }
static void *o_perform2(void *o, SEL s, SEL q, void *a, void *b) { (void) s; return call2(o, q, a, b); }
static void *o_methodFor(void *o, SEL s, SEL q) { (void) s; return objc_imp(o, q); }
static void *o_instMethodFor(ocls *c, SEL s, SEL q) { (void) s; return cls_imp(c, q); }
static void o_dnr(void *o, SEL s, SEL q) { (void) s; objc_fwd_warn(o, q); }
/* 物の説明を C の文字列で (malloc したもの) */
static char *objc_desc_c(const void *o) {
    if (!o) return strdup("(null)");
    if (is_cf(o) || is_cconst(o)) {
        int t = cf_type(o);
        if (t != T_OTHER && t != T_COLOR && t != T_IMAGE) return cf_desc(o);
    }
    if (!objc_is_obj(o) && !is_cf(o)) return cf_desc(o);
    void *d = call0(o, s_description);
    if (!d) return strdup("(null)");
    if (is_str(d)) return strdup(str_c(d));
    return strdup("?");
}

#if defined(__aarch64__)
/* arm64: 大きな構造体を返すときも、返す場所は x8 なので、ふつうの形と同じ */
#define MR_STRET mr_objc_msgSend
#define MR_SUPER2_STRET mr_objc_msgSendSuper2
#define MR_X86_ENTRIES
#else
#define MR_STRET mr_objc_msgSend_stret
#define MR_SUPER2_STRET mr_objc_msgSendSuper2_stret
#define MR_X86_ENTRIES S("_objc_msgSend_fpret", mr_objc_msgSend_fpret), S("_objc_msgSend_fp2ret", mr_objc_msgSend), \
    S("_objc_msgSendSuper_stret", mr_objc_msgSendSuper_stret),
#endif
#define OBJC_ENTRIES \
    S("_objc_msgSend", mr_objc_msgSend), S("_objc_msgSendSuper2", mr_objc_msgSendSuper2), \
    S("_objc_msgSendSuper", mr_objc_msgSendSuper), S("_objc_msgSend_stret", MR_STRET), \
    S("_objc_msgSendSuper2_stret", MR_SUPER2_STRET), S("__objc_empty_cache", objc_empty_cache_sym), \
    MR_X86_ENTRIES \
    S("__objc_empty_vtable", objc_empty_vtable_sym), \
    S("_objc_retain", objc_retain), S("_objc_release", objc_release), S("_objc_autorelease", objc_autorelease), \
    S("_objc_retainAutorelease", sh_objc_retainAutorelease), S("_objc_autoreleaseReturnValue", objc_autorelease), \
    S("_objc_retainAutoreleaseReturnValue", sh_objc_retainAutorelease), \
    S("_objc_retainAutoreleasedReturnValue", objc_retain), S("_objc_claimAutoreleasedReturnValue", objc_retain), \
    S("_objc_unsafeClaimAutoreleasedReturnValue", sh_objc_unretained), S("_objc_retainBlock", sh_objc_retainBlock), \
    S("_objc_storeStrong", sh_objc_storeStrong), S("_objc_autoreleasePoolPush", sh_objc_autoreleasePoolPush), \
    S("_objc_autoreleasePoolPop", sh_objc_autoreleasePoolPop), S("_objc_storeWeak", sh_objc_storeWeak), \
    S("_objc_initWeak", sh_objc_initWeak), S("_objc_destroyWeak", sh_objc_destroyWeak), \
    S("_objc_loadWeakRetained", sh_objc_loadWeakRetained), S("_objc_loadWeak", sh_objc_loadWeak), \
    S("_objc_copyWeak", sh_objc_copyWeak), S("_objc_moveWeak", sh_objc_moveWeak), \
    S("_objc_alloc", sh_objc_alloc), S("_objc_allocWithZone", sh_objc_alloc), S("_objc_alloc_init", sh_objc_alloc_init), \
    S("_objc_opt_new", sh_objc_opt_new), S("_objc_opt_class", sh_objc_opt_class), S("_objc_opt_self", sh_objc_opt_self), \
    S("_objc_opt_isKindOfClass", sh_objc_opt_isKindOfClass), S("_objc_opt_respondsToSelector", sh_objc_opt_respondsToSelector), \
    S("_objc_getClass", sh_objc_getClass), S("_objc_lookUpClass", sh_objc_getClass), S("_objc_getRequiredClass", sh_objc_getClass), \
    S("_objc_getMetaClass", sh_objc_getMetaClass), S("_object_getClass", sh_object_getClass), \
    S("_object_setClass", sh_object_setClass), S("_object_getClassName", sh_object_getClassName), \
    S("_class_getName", sh_class_getName), S("_class_getSuperclass", sh_class_getSuperclass), \
    S("_class_isMetaClass", sh_class_isMetaClass), S("_class_getInstanceSize", sh_class_getInstanceSize), \
    S("_class_respondsToSelector", sh_class_respondsToSelector), \
    S("_class_getMethodImplementation", sh_class_getMethodImplementation), S("_class_createInstance", sh_class_createInstance), \
    S("_object_dispose", sh_object_dispose), S("_sel_registerName", sh_sel_registerName), S("_sel_getUid", sh_sel_registerName), \
    S("_sel_getName", sh_sel_getName), S("_sel_isEqual", sh_sel_isEqual), \
    S("_class_getInstanceMethod", sh_class_getInstanceMethod), S("_class_getClassMethod", sh_class_getClassMethod), \
    S("_method_getImplementation", sh_method_getImplementation), S("_method_getName", sh_method_getName), \
    S("_method_getTypeEncoding", sh_method_getTypeEncoding), S("_method_setImplementation", sh_method_setImplementation), \
    S("_method_exchangeImplementations", sh_method_exchangeImplementations), S("_class_addMethod", sh_class_addMethod), \
    S("_class_replaceMethod", sh_class_replaceMethod), S("_objc_allocateClassPair", sh_objc_allocateClassPair), \
    S("_objc_registerClassPair", sh_objc_registerClassPair), S("_class_addIvar", sh_class_addIvar), \
    S("_class_conformsToProtocol", sh_class_conformsToProtocol), S("_protocol_getName", sh_protocol_getName), \
    S("_objc_getProtocol", sh_objc_getProtocol), S("_objc_setAssociatedObject", sh_objc_setAssociatedObject), \
    S("_objc_getAssociatedObject", sh_objc_getAssociatedObject), \
    S("_objc_removeAssociatedObjects", sh_objc_removeAssociatedObjects), \
    S("_objc_sync_enter", sh_objc_sync_enter), S("_objc_sync_exit", sh_objc_sync_exit), \
    S("_objc_getProperty", sh_objc_getProperty), S("_objc_setProperty", sh_objc_setProperty), \
    S("_objc_setProperty_atomic", sh_objc_setProperty_atomic), S("_objc_setProperty_nonatomic", sh_objc_setProperty_nonatomic), \
    S("_objc_setProperty_atomic_copy", sh_objc_setProperty_atomic_copy), \
    S("_objc_setProperty_nonatomic_copy", sh_objc_setProperty_nonatomic_copy), S("_objc_copyStruct", sh_objc_copyStruct), \
    S("_objc_exception_throw", sh_objc_exception_throw), S("_objc_exception_rethrow", sh_objc_terminate), \
    S("_objc_enumerationMutation", sh_objc_enumerationMutation), S("_objc_begin_catch", sh_objc_begin_catch), \
    S("_objc_end_catch", sh_objc_end_catch), S("_objc_terminate", sh_objc_terminate), \
    S("___objc_personality_v0", sh_objc_personality), \
    S("__NSConcreteGlobalBlock", sym_global_block), S("__NSConcreteStackBlock", sym_stack_block), \
    S("__NSConcreteMallocBlock", sym_malloc_block), S("__Block_copy", sh_Block_copy), S("__Block_release", sh_Block_release), \
    S("__Block_object_assign", sh_Block_object_assign), S("__Block_object_dispose", sh_Block_object_dispose), \
    RR_ENT(1) RR_ENT(2) RR_ENT(3) RR_ENT(4) RR_ENT(5) RR_ENT(6) RR_ENT(7) RR_ENT(8) RR_ENT(9) RR_ENT(10) RR_ENT(11) \
    RR_ENT(12) RR_ENT(13) RR_ENT(14) RR_ENT(15) RR_ENT(19) RR_ENT(20) RR_ENT(21) RR_ENT(22) RR_ENT(23) RR_ENT(24) \
    RR_ENT(25) RR_ENT(26) RR_ENT(27) RR_ENT(28)
