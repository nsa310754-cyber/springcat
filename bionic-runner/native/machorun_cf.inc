/*
 * machorun の CoreFoundation の一部 (machorun_fw.c の中に入れて使う)。中身は自作。
 * CFString (CFSTR("…") の決まった文字列も)・CFNumber・CFBoolean・CFArray・CFDictionary・CFData・CFURL・
 * CFAttributedString。CoreText・ImageIO が使う分と、よく使う関数だけ。
 */
#include <pthread.h>

#define CF_MAGIC 0x4d52434fu
enum {
    T_OTHER = 1, T_STR = 7, T_DICT = 18, T_ARRAY = 19, T_DATA = 20, T_BOOL = 21, T_NUM = 22, T_NULL = 16,
    T_URL = 29, T_ASTR = 62, T_CS = 70, T_COLOR = 71, T_IMAGE = 72, T_PROV = 73, T_CTX = 74, T_PATH = 75,
    T_CGFONT = 76, T_CTFONT = 80, T_FDESC = 81, T_LINE = 82, T_RUN = 83, T_FSET = 84, T_FRAME = 85,
    T_PSTYLE = 86, T_ISRC = 90, T_IDST = 91
};
struct cfhdr { uint32_t magic; int32_t rc; void (*fin)(void *); int type; };
typedef struct { long loc, len; } CFRange;

static void *cf_newt(size_t size, void (*fin)(void *), int type) {
    struct cfhdr *h = calloc(1, size);
    if (!h) return NULL;
    h->magic = CF_MAGIC;
    h->rc = 1;
    h->fin = fin;
    h->type = type;
    return h;
}
static int is_cf(const void *p) { return p && ((const struct cfhdr *) p)->magic == CF_MAGIC; }
static int cf_type(const void *p);
/* Objective-C の物 (machorun_objc.inc が入れる): CF の関数に渡されたときに使う */
static struct objc_hooks {
    int (*is_obj)(const void *);
    void *(*retain)(void *);
    void (*release)(void *);
    void *(*autorelease)(void *);
    int (*equal)(const void *, const void *);
    unsigned long (*hash)(const void *);
    char *(*desc)(const void *);
} oh;
static int is_oobj(const void *p) { return p && !((uintptr_t) p & 7) && oh.is_obj && oh.is_obj(p); }

static const void *sh_CFRetain(const void *p) {
    if (is_cf(p)) { if (((struct cfhdr *) p)->rc > 0) __atomic_add_fetch(&((struct cfhdr *) p)->rc, 1, __ATOMIC_RELAXED); }
    else if (is_oobj(p)) oh.retain((void *) p);
    return p;
}
static void sh_CFRelease(const void *p) {
    struct cfhdr *h = (struct cfhdr *) p;
    if (!is_cf(h)) { if (is_oobj(p)) oh.release((void *) p); return; }
    if (h->rc <= 0) return; /* rc <= 0 は、ずっとある物 */
    if (__atomic_sub_fetch(&h->rc, 1, __ATOMIC_ACQ_REL) == 0) {
        if (h->fin) h->fin(h);
        h->magic = 0;
        free(h);
    }
}
static long sh_CFGetRetainCount(const void *p) { return is_cf(p) ? ((const struct cfhdr *) p)->rc : 1; }
static const void *sh_CFAutorelease(const void *p) { return oh.autorelease && p ? oh.autorelease((void *) p) : p; }
static void *cf_retain(const void *p) { return (void *) sh_CFRetain(p); }

static void *kCFAllocatorDefault_v = NULL;

/* ---------------------------------------------------------------- 文字列 */

/* CFSTR("…") は、Mac のプログラムの中に {isa, 目印, 文字へのポインタ, 長さ} の形で入っている */
static uint64_t cfconst_class[16];
struct mac_cfconst { void *isa; uint64_t info; const void *ptr; long len; };
static int is_cconst(const void *p) { return p && ((const struct mac_cfconst *) p)->isa == (void *) cfconst_class; }

struct cfstr { struct cfhdr h; uint16_t *u; long n; char *u8; };

static void str_fin(void *p) {
    struct cfstr *s = p;
    free(s->u);
    free(s->u8);
}

static uint16_t *utf8_to_u16(const char *s, long len, long *out) {
    uint16_t *u = malloc(sizeof(uint16_t) * (size_t) (len + 1) * 2 + 2);
    long n = 0;
    const unsigned char *p = (const unsigned char *) s, *e = p + len;
    while (p < e) {
        uint32_t c = *p++;
        if (c >= 0xc0 && c < 0xe0 && p < e) c = (c & 0x1f) << 6 | (*p++ & 0x3f);
        else if (c >= 0xe0 && c < 0xf0 && p + 1 < e) { c = (c & 0x0f) << 12 | (p[0] & 0x3f) << 6 | (p[1] & 0x3f); p += 2; }
        else if (c >= 0xf0 && p + 2 < e) { c = (c & 0x07) << 18 | (p[0] & 0x3f) << 12 | (p[1] & 0x3f) << 6 | (p[2] & 0x3f); p += 3; }
        else if (c >= 0x80) c = 0xfffd;
        if (c >= 0x10000) {
            c -= 0x10000;
            u[n++] = (uint16_t) (0xd800 | (c >> 10));
            u[n++] = (uint16_t) (0xdc00 | (c & 0x3ff));
        } else {
            u[n++] = (uint16_t) c;
        }
    }
    *out = n;
    return u;
}
static char *u16_to_utf8(const uint16_t *u, long n) {
    char *s = malloc((size_t) n * 3 + 1);
    long k = 0;
    for (long i = 0; i < n; i++) {
        uint32_t c = u[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && u[i + 1] >= 0xdc00 && u[i + 1] < 0xe000) {
            c = 0x10000 + ((c - 0xd800) << 10) + (u[i + 1] - 0xdc00);
            i++;
        }
        if (c < 0x80) s[k++] = (char) c;
        else if (c < 0x800) { s[k++] = (char) (0xc0 | c >> 6); s[k++] = (char) (0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { s[k++] = (char) (0xe0 | c >> 12); s[k++] = (char) (0x80 | ((c >> 6) & 0x3f)); s[k++] = (char) (0x80 | (c & 0x3f)); }
        else { s[k++] = (char) (0xf0 | c >> 18); s[k++] = (char) (0x80 | ((c >> 12) & 0x3f)); s[k++] = (char) (0x80 | ((c >> 6) & 0x3f)); s[k++] = (char) (0x80 | (c & 0x3f)); }
    }
    s[k] = 0;
    return s;
}

/* 決まった文字列の中身 (変換したものを覚えておく) */
struct cconst_cache { const void *key; uint16_t *u; long n; char *u8; struct cconst_cache *next; };
static struct cconst_cache *cc_head;
static pthread_mutex_t cc_lock = PTHREAD_MUTEX_INITIALIZER;
static struct cconst_cache *cconst_get(const struct mac_cfconst *k) {
    pthread_mutex_lock(&cc_lock);
    for (struct cconst_cache *c = cc_head; c; c = c->next) {
        if (c->key == k) { pthread_mutex_unlock(&cc_lock); return c; }
    }
    struct cconst_cache *c = calloc(1, sizeof(*c));
    c->key = k;
    long n = k->len < 0 ? 0 : k->len;
    if ((k->info & 0x10) && !(k->info & 0x08)) {
        /* UTF-16 */
        c->u = malloc(sizeof(uint16_t) * (size_t) n + 2);
        memcpy(c->u, k->ptr, sizeof(uint16_t) * (size_t) n);
        c->n = n;
    } else {
        const unsigned char *b = k->ptr;
        c->u = malloc(sizeof(uint16_t) * (size_t) n + 2);
        for (long i = 0; i < n; i++) c->u[i] = b[i];
        c->n = n;
    }
    c->u8 = u16_to_utf8(c->u, c->n);
    c->next = cc_head;
    cc_head = c;
    pthread_mutex_unlock(&cc_lock);
    return c;
}

static int is_str(const void *p) { return is_cconst(p) || (is_cf(p) && ((const struct cfhdr *) p)->type == T_STR); }
static void str_fill(struct cfstr *s) {
    if (!s->u && s->u8) s->u = utf8_to_u16(s->u8, (long) strlen(s->u8), &s->n);
}
/* 文字列の UTF-16 の中身 (どちらの形でも) */
static int str_get(const void *p, const uint16_t **u, long *n) {
    static const uint16_t empty[1] = {0};
    if (is_cconst(p)) {
        struct cconst_cache *c = cconst_get(p);
        *u = c->u; *n = c->n;
        return 1;
    }
    if (is_str(p)) {
        struct cfstr *s = (struct cfstr *) p;
        str_fill(s);
        *u = s->u ? s->u : empty; *n = s->n;
        return 1;
    }
    *u = empty; *n = 0;
    return 0;
}
/* UTF-8 の中身 (ポインタは文字列が生きている間だけ使える) */
static const char *str_c(const void *p) {
    if (is_cconst(p)) return cconst_get(p)->u8;
    if (!is_str(p)) return "";
    struct cfstr *s = (struct cfstr *) p;
    if (!s->u8) s->u8 = u16_to_utf8(s->u, s->n);
    return s->u8;
}
static void str_dirty(struct cfstr *s) {
    if (s->h.rc <= 0) return;
    str_fill(s);
    free(s->u8);
    s->u8 = NULL;
}
static struct cfstr *str_new_u16(const uint16_t *u, long n) {
    struct cfstr *s = cf_newt(sizeof(*s), str_fin, T_STR);
    if (!s) return NULL;
    s->u = malloc(sizeof(uint16_t) * (size_t) (n > 0 ? n : 0) + 2);
    if (n > 0) memcpy(s->u, u, sizeof(uint16_t) * (size_t) n);
    s->n = n > 0 ? n : 0;
    return s;
}
static struct cfstr *str_new_c(const char *c) {
    struct cfstr *s = cf_newt(sizeof(*s), str_fin, T_STR);
    if (!s) return NULL;
    s->u = utf8_to_u16(c, (long) strlen(c), &s->n);
    return s;
}
/* 決まった名前の文字列 (ずっとある物) */
#define CSTR(v, text) static struct cfstr v = {{CF_MAGIC, 0, NULL, T_STR}, NULL, 0, (char *) text}; static void *v##_p = &v;
CSTR(cf_empty_str, "")
#define NAME CSTR

static int enc_is_16(uint32_t e) { return e == 0x100 || e == 0x10000100 || e == 0x14000100 || e == 0x18000100; }
static void *sh_CFStringCreateWithCString(void *a, const char *c, uint32_t enc) {
    (void) a;
    if (!c) return NULL;
    if (enc == 0 || enc == 0x0201) { /* MacRoman・Latin-1 は 1 文字 1 バイトのまま */
        int ascii = 1;
        for (const char *p = c; *p; p++) if ((unsigned char) *p >= 0x80) ascii = 0;
        if (!ascii) {
            long n = (long) strlen(c);
            uint16_t *u = malloc(sizeof(uint16_t) * (size_t) n + 2);
            for (long i = 0; i < n; i++) u[i] = (unsigned char) c[i];
            struct cfstr *s = str_new_u16(u, n);
            free(u);
            return s;
        }
    }
    return str_new_c(c);
}
static void *sh_CFStringCreateWithBytes(void *a, const uint8_t *b, long n, uint32_t enc, int ext) {
    (void) a; (void) ext;
    if (enc_is_16(enc)) {
        int be = enc == 0x10000100;
        long m = n / 2, off = 0;
        if (enc == 0x100 && m > 0 && ((b[0] == 0xfe && b[1] == 0xff) || (b[0] == 0xff && b[1] == 0xfe))) {
            be = b[0] == 0xfe;
            off = 1;
        }
        uint16_t *u = malloc(sizeof(uint16_t) * (size_t) m + 2);
        for (long i = off; i < m; i++) u[i - off] = be ? (uint16_t) (b[i * 2] << 8 | b[i * 2 + 1]) : (uint16_t) (b[i * 2] | b[i * 2 + 1] << 8);
        struct cfstr *s = str_new_u16(u, m - off);
        free(u);
        return s;
    }
    char *t = malloc((size_t) n + 1);
    memcpy(t, b, (size_t) n);
    t[n] = 0;
    void *s = sh_CFStringCreateWithCString(NULL, t, enc);
    free(t);
    return s;
}
static void *sh_CFStringCreateWithCharacters(void *a, const uint16_t *u, long n) { (void) a; return str_new_u16(u, n); }
static void *sh_CFStringCreateCopy(void *a, const void *s) {
    (void) a;
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    return str_new_u16(u, n);
}
static void *sh_CFStringCreateMutable(void *a, long max) { (void) a; (void) max; return str_new_u16(NULL, 0); }
static void *sh_CFStringCreateMutableCopy(void *a, long max, const void *s) { (void) max; return sh_CFStringCreateCopy(a, s); }
static void *sh_CFStringCreateWithSubstring(void *a, const void *s, CFRange r) {
    (void) a;
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    if (r.loc < 0 || r.len < 0 || r.loc + r.len > n) return NULL;
    return str_new_u16(u + r.loc, r.len);
}
static long sh_CFStringGetLength(const void *s) { const uint16_t *u; long n; str_get(s, &u, &n); return n; }
static uint16_t sh_CFStringGetCharacterAtIndex(const void *s, long i) {
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    return i >= 0 && i < n ? u[i] : 0;
}
static void sh_CFStringGetCharacters(const void *s, CFRange r, uint16_t *buf) {
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    for (long i = 0; i < r.len; i++) buf[i] = r.loc + i < n ? u[r.loc + i] : 0;
}
static const uint16_t *sh_CFStringGetCharactersPtr(const void *s) { const uint16_t *u; long n; str_get(s, &u, &n); return u; }
static int sh_CFStringGetCString(const void *s, char *buf, long size, uint32_t enc) {
    (void) enc;
    if (!buf || size <= 0) return 0;
    const char *c = str_c(s);
    size_t l = strlen(c);
    if ((long) l + 1 > size) { buf[0] = 0; return 0; }
    memcpy(buf, c, l + 1);
    return 1;
}
static const char *sh_CFStringGetCStringPtr(const void *s, uint32_t enc) {
    (void) enc;
    return is_str(s) ? str_c(s) : NULL;
}
static long sh_CFStringGetMaximumSizeForEncoding(long n, uint32_t enc) { return enc_is_16(enc) ? n * 2 : n * 4; }
static long sh_CFStringGetBytes(const void *s, CFRange r, uint32_t enc, uint8_t lossByte, int ext, uint8_t *buf, long max, long *used) {
    (void) lossByte; (void) ext;
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    if (r.loc < 0 || r.loc + r.len > n) r.len = 0;
    long k = 0;
    if (enc_is_16(enc)) {
        for (long i = 0; i < r.len && (!buf || k + 2 <= max); i++) {
            if (buf) { buf[k] = (uint8_t) u[r.loc + i]; buf[k + 1] = (uint8_t) (u[r.loc + i] >> 8); }
            k += 2;
        }
    } else {
        char *t = u16_to_utf8(u + r.loc, r.len);
        long l = (long) strlen(t);
        if (buf && l > max) l = max;
        if (buf) memcpy(buf, t, (size_t) l);
        k = l;
        free(t);
    }
    if (used) *used = k;
    return r.len;
}
static int sh_CFStringGetFileSystemRepresentation(const void *s, char *buf, long max) { return sh_CFStringGetCString(s, buf, max, 0x08000100); }
static long sh_CFStringGetMaximumSizeOfFileSystemRepresentation(const void *s) { return sh_CFStringGetLength(s) * 3 + 1; }

static void str_append_u16(struct cfstr *s, const uint16_t *u, long n) {
    if (!is_cf(s) || s->h.type != T_STR || s->h.rc <= 0 || n <= 0) return;
    str_fill(s);
    s->u = realloc(s->u, sizeof(uint16_t) * (size_t) (s->n + n) + 2);
    memcpy(s->u + s->n, u, sizeof(uint16_t) * (size_t) n);
    s->n += n;
    str_dirty(s);
}
static void sh_CFStringAppend(struct cfstr *s, const void *t) {
    const uint16_t *u; long n;
    str_get(t, &u, &n);
    uint16_t *copy = malloc(sizeof(uint16_t) * (size_t) n + 2);
    memcpy(copy, u, sizeof(uint16_t) * (size_t) n);
    str_append_u16(s, copy, n);
    free(copy);
}
static void sh_CFStringAppendCString(struct cfstr *s, const char *c, uint32_t enc) {
    struct cfstr *t = sh_CFStringCreateWithCString(NULL, c, enc);
    sh_CFStringAppend(s, t);
    sh_CFRelease(t);
}
static void sh_CFStringAppendCharacters(struct cfstr *s, const uint16_t *u, long n) { str_append_u16(s, u, n); }
static void sh_CFStringReplaceAll(struct cfstr *s, const void *t) {
    if (!is_cf(s) || s->h.type != T_STR || s->h.rc <= 0) return;
    str_fill(s);
    s->n = 0;
    sh_CFStringAppend(s, t);
}
static void sh_CFStringDelete(struct cfstr *s, CFRange r) {
    if (!is_cf(s) || s->h.type != T_STR || s->h.rc <= 0) return;
    str_fill(s);
    if (r.loc < 0 || r.len <= 0 || r.loc + r.len > s->n) return;
    memmove(s->u + r.loc, s->u + r.loc + r.len, sizeof(uint16_t) * (size_t) (s->n - r.loc - r.len));
    s->n -= r.len;
    str_dirty(s);
}
static uint16_t fold(uint16_t c) { return c >= 'A' && c <= 'Z' ? (uint16_t) (c + 32) : c; }
static long sh_CFStringCompare(const void *a, const void *b, unsigned long opt) {
    const uint16_t *u, *v; long n, m;
    str_get(a, &u, &n);
    str_get(b, &v, &m);
    for (long i = 0; i < n && i < m; i++) {
        uint16_t x = u[i], y = v[i];
        if (opt & 1) { x = fold(x); y = fold(y); }
        if (x != y) return x < y ? -1 : 1;
    }
    return n == m ? 0 : n < m ? -1 : 1;
}
static int str_eq(const void *a, const void *b) { return sh_CFStringCompare(a, b, 0) == 0; }
static int sh_CFStringHasPrefix(const void *s, const void *p) {
    const uint16_t *u, *v; long n, m;
    str_get(s, &u, &n);
    str_get(p, &v, &m);
    return m <= n && memcmp(u, v, sizeof(uint16_t) * (size_t) m) == 0;
}
static int sh_CFStringHasSuffix(const void *s, const void *p) {
    const uint16_t *u, *v; long n, m;
    str_get(s, &u, &n);
    str_get(p, &v, &m);
    return m <= n && memcmp(u + n - m, v, sizeof(uint16_t) * (size_t) m) == 0;
}
static CFRange sh_CFStringFind(const void *s, const void *f, unsigned long opt) {
    const uint16_t *u, *v; long n, m;
    str_get(s, &u, &n);
    str_get(f, &v, &m);
    CFRange r = {-1, 0};
    if (m == 0) return r;
    for (long i = 0; i + m <= n; i++) {
        long j = 0;
        for (; j < m; j++) {
            uint16_t x = u[i + j], y = v[j];
            if (opt & 1) { x = fold(x); y = fold(y); }
            if (x != y) break;
        }
        if (j == m) { r.loc = i; r.len = m; if (!(opt & 4)) return r; }
    }
    return r;
}
static int sh_CFStringGetIntValue(const void *s) { return atoi(str_c(s)); }
static double sh_CFStringGetDoubleValue(const void *s) { return atof(str_c(s)); }

/* ---------------------------------------------------------------- 数・真偽 */

struct cfnum { struct cfhdr h; int isf; int64_t i; double d; int type; };
struct cfbool { struct cfhdr h; int v; };
static struct cfbool cf_true = {{CF_MAGIC, 0, NULL, T_BOOL}, 1}, cf_false = {{CF_MAGIC, 0, NULL, T_BOOL}, 0};
static struct cfbool cf_null = {{CF_MAGIC, 0, NULL, T_NULL}, 0};
static void *kCFBooleanTrue_v = &cf_true, *kCFBooleanFalse_v = &cf_false, *kCFNull_v = &cf_null;
static int sh_CFBooleanGetValue(const struct cfbool *b) { return is_cf(b) && b->h.type == T_BOOL ? b->v : 0; }

static void *sh_CFNumberCreate(void *a, long type, const void *p) {
    (void) a;
    struct cfnum *n = cf_newt(sizeof(*n), NULL, T_NUM);
    if (!n || !p) return n;
    n->type = (int) type;
    switch (type) {
        case 1: case 7: n->i = *(const int8_t *) p; break;
        case 2: case 8: n->i = *(const int16_t *) p; break;
        case 3: case 9: n->i = *(const int32_t *) p; break;
        case 4: case 10: case 11: case 14: case 15: n->i = *(const int64_t *) p; break;
        case 5: case 12: n->isf = 1; n->d = *(const float *) p; break;
        default: n->isf = 1; n->d = *(const double *) p; break;
    }
    if (n->isf) n->i = (int64_t) n->d; else n->d = (double) n->i;
    return n;
}
static int num_get(const void *o, double *d, int64_t *i) {
    if (is_cf(o) && ((const struct cfhdr *) o)->type == T_NUM) {
        const struct cfnum *n = o;
        if (d) *d = n->d;
        if (i) *i = n->i;
        return 1;
    }
    if (is_cf(o) && ((const struct cfhdr *) o)->type == T_BOOL) {
        int v = ((const struct cfbool *) o)->v;
        if (d) *d = v;
        if (i) *i = v;
        return 1;
    }
    return 0;
}
static int sh_CFNumberGetValue(const struct cfnum *n, long type, void *p) {
    double d = 0; int64_t i = 0;
    if (!num_get(n, &d, &i) || !p) return 0;
    switch (type) {
        case 1: case 7: *(int8_t *) p = (int8_t) i; break;
        case 2: case 8: *(int16_t *) p = (int16_t) i; break;
        case 3: case 9: *(int32_t *) p = (int32_t) i; break;
        case 4: case 10: case 11: case 14: case 15: *(int64_t *) p = i; break;
        case 5: case 12: *(float *) p = (float) d; break;
        default: *(double *) p = d; break;
    }
    return 1;
}
static long sh_CFNumberGetType(const struct cfnum *n) { return is_cf(n) && n->h.type == T_NUM ? n->type : 0; }
static int sh_CFNumberIsFloatType(const struct cfnum *n) { return is_cf(n) && n->h.type == T_NUM && n->isf; }
static long sh_CFNumberCompare(const void *a, const void *b, void *ctx) {
    (void) ctx;
    double x = 0, y = 0;
    num_get(a, &x, NULL);
    num_get(b, &y, NULL);
    return x < y ? -1 : x > y;
}

/* ---------------------------------------------------------------- 配列 */

struct cfarr { struct cfhdr h; void **v; long n, cap; int ret; };
static void arr_fin(void *p) {
    struct cfarr *a = p;
    if (a->ret) for (long i = 0; i < a->n; i++) sh_CFRelease(a->v[i]);
    free(a->v);
}
static struct cfarr *arr_new(int ret) {
    struct cfarr *a = cf_newt(sizeof(*a), arr_fin, T_ARRAY);
    if (a) a->ret = ret;
    return a;
}
static void arr_push(struct cfarr *a, const void *v) {
    if (a->n == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 8;
        a->v = realloc(a->v, sizeof(void *) * (size_t) a->cap);
    }
    a->v[a->n++] = a->ret ? cf_retain(v) : (void *) v;
}
static int is_arr(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_ARRAY; }
static uint64_t kCFTypeArrayCallBacks_v[5] = {0, 1, 1, 1, 1};
static void *sh_CFArrayCreate(void *al, const void **v, long n, const void *cb) {
    (void) al;
    struct cfarr *a = arr_new(cb != NULL);
    for (long i = 0; a && i < n; i++) arr_push(a, v[i]);
    return a;
}
static void *sh_CFArrayCreateMutable(void *al, long cap, const void *cb) { (void) al; (void) cap; return arr_new(cb != NULL); }
static void *sh_CFArrayCreateCopy(void *al, const struct cfarr *s) {
    (void) al;
    if (!is_arr(s)) return NULL;
    return sh_CFArrayCreate(NULL, (const void **) s->v, s->n, kCFTypeArrayCallBacks_v);
}
static void *sh_CFArrayCreateMutableCopy(void *al, long cap, const struct cfarr *s) { (void) cap; return sh_CFArrayCreateCopy(al, s); }
static long sh_CFArrayGetCount(const struct cfarr *a) { return is_arr(a) ? a->n : 0; }
static const void *sh_CFArrayGetValueAtIndex(const struct cfarr *a, long i) { return is_arr(a) && i >= 0 && i < a->n ? a->v[i] : NULL; }
static void sh_CFArrayGetValues(const struct cfarr *a, CFRange r, const void **out) {
    for (long i = 0; i < r.len; i++) out[i] = sh_CFArrayGetValueAtIndex(a, r.loc + i);
}
static void sh_CFArrayAppendValue(struct cfarr *a, const void *v) { if (is_arr(a)) arr_push(a, v); }
static void sh_CFArrayInsertValueAtIndex(struct cfarr *a, long i, const void *v) {
    if (!is_arr(a) || i < 0 || i > a->n) return;
    arr_push(a, v);
    void *x = a->v[a->n - 1];
    memmove(a->v + i + 1, a->v + i, sizeof(void *) * (size_t) (a->n - 1 - i));
    a->v[i] = x;
}
static void sh_CFArraySetValueAtIndex(struct cfarr *a, long i, const void *v) {
    if (!is_arr(a) || i < 0 || i > a->n) return;
    if (i == a->n) { arr_push(a, v); return; }
    void *old = a->v[i];
    a->v[i] = a->ret ? cf_retain(v) : (void *) v;
    if (a->ret) sh_CFRelease(old);
}
static void sh_CFArrayRemoveValueAtIndex(struct cfarr *a, long i) {
    if (!is_arr(a) || i < 0 || i >= a->n) return;
    if (a->ret) sh_CFRelease(a->v[i]);
    memmove(a->v + i, a->v + i + 1, sizeof(void *) * (size_t) (a->n - 1 - i));
    a->n--;
}
static void sh_CFArrayRemoveAllValues(struct cfarr *a) {
    if (!is_arr(a)) return;
    if (a->ret) for (long i = 0; i < a->n; i++) sh_CFRelease(a->v[i]);
    a->n = 0;
}
static void sh_CFArrayAppendArray(struct cfarr *a, const struct cfarr *b, CFRange r) {
    for (long i = 0; i < r.len; i++) sh_CFArrayAppendValue(a, sh_CFArrayGetValueAtIndex(b, r.loc + i));
}

/* ---------------------------------------------------------------- 辞書 */

static int sh_CFEqual(const void *a, const void *b);
struct cfdict { struct cfhdr h; void **k, **v; long n, cap; int ret; };
static void dict_fin(void *p) {
    struct cfdict *d = p;
    if (d->ret) for (long i = 0; i < d->n; i++) { sh_CFRelease(d->k[i]); sh_CFRelease(d->v[i]); }
    free(d->k);
    free(d->v);
}
static int is_dict(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_DICT; }
static struct cfdict *dict_new(int ret) {
    struct cfdict *d = cf_newt(sizeof(*d), dict_fin, T_DICT);
    if (d) d->ret = ret;
    return d;
}
static long dict_find(const struct cfdict *d, const void *k) {
    for (long i = 0; i < d->n; i++) if (d->k[i] == k) return i;
    for (long i = 0; i < d->n; i++) if (sh_CFEqual(d->k[i], k)) return i;
    return -1;
}
static void dict_set(struct cfdict *d, const void *k, const void *v) {
    long i = dict_find(d, k);
    if (i >= 0) {
        void *old = d->v[i];
        d->v[i] = d->ret ? cf_retain(v) : (void *) v;
        if (d->ret) sh_CFRelease(old);
        return;
    }
    if (d->n == d->cap) {
        d->cap = d->cap ? d->cap * 2 : 8;
        d->k = realloc(d->k, sizeof(void *) * (size_t) d->cap);
        d->v = realloc(d->v, sizeof(void *) * (size_t) d->cap);
    }
    d->k[d->n] = d->ret ? cf_retain(k) : (void *) k;
    d->v[d->n] = d->ret ? cf_retain(v) : (void *) v;
    d->n++;
}
static const void *dict_get(const void *d, const void *k) {
    if (!is_dict(d)) return NULL;
    long i = dict_find(d, k);
    return i >= 0 ? ((const struct cfdict *) d)->v[i] : NULL;
}
static uint64_t kCFTypeDictionaryKeyCallBacks_v[6] = {0, 1, 1, 1, 1, 1};
static uint64_t kCFTypeDictionaryValueCallBacks_v[5] = {0, 1, 1, 1, 1};
static uint64_t kCFCopyStringDictionaryKeyCallBacks_v[6] = {0, 1, 1, 1, 1, 1};
static void *sh_CFDictionaryCreate(void *al, const void **k, const void **v, long n, const void *kcb, const void *vcb) {
    (void) al;
    struct cfdict *d = dict_new(kcb != NULL || vcb != NULL);
    for (long i = 0; d && i < n; i++) dict_set(d, k[i], v[i]);
    return d;
}
static void *sh_CFDictionaryCreateMutable(void *al, long cap, const void *kcb, const void *vcb) {
    (void) al; (void) cap;
    return dict_new(kcb != NULL || vcb != NULL);
}
static struct cfdict *dict_copy(const struct cfdict *s) {
    struct cfdict *d = dict_new(1);
    for (long i = 0; is_dict(s) && i < s->n; i++) dict_set(d, s->k[i], s->v[i]);
    return d;
}
static void *sh_CFDictionaryCreateCopy(void *al, const struct cfdict *s) { (void) al; return dict_copy(s); }
static void *sh_CFDictionaryCreateMutableCopy(void *al, long cap, const struct cfdict *s) { (void) al; (void) cap; return dict_copy(s); }
static long sh_CFDictionaryGetCount(const struct cfdict *d) { return is_dict(d) ? d->n : 0; }
static const void *sh_CFDictionaryGetValue(const struct cfdict *d, const void *k) { return dict_get(d, k); }
static int sh_CFDictionaryGetValueIfPresent(const struct cfdict *d, const void *k, const void **v) {
    if (!is_dict(d)) return 0;
    long i = dict_find(d, k);
    if (i < 0) return 0;
    if (v) *v = d->v[i];
    return 1;
}
static int sh_CFDictionaryContainsKey(const struct cfdict *d, const void *k) { return is_dict(d) && dict_find(d, k) >= 0; }
static void sh_CFDictionarySetValue(struct cfdict *d, const void *k, const void *v) { if (is_dict(d)) dict_set(d, k, v); }
static void sh_CFDictionaryAddValue(struct cfdict *d, const void *k, const void *v) { if (is_dict(d) && dict_find(d, k) < 0) dict_set(d, k, v); }
static void sh_CFDictionaryReplaceValue(struct cfdict *d, const void *k, const void *v) { if (is_dict(d) && dict_find(d, k) >= 0) dict_set(d, k, v); }
static void sh_CFDictionaryRemoveValue(struct cfdict *d, const void *k) {
    if (!is_dict(d)) return;
    long i = dict_find(d, k);
    if (i < 0) return;
    if (d->ret) { sh_CFRelease(d->k[i]); sh_CFRelease(d->v[i]); }
    memmove(d->k + i, d->k + i + 1, sizeof(void *) * (size_t) (d->n - 1 - i));
    memmove(d->v + i, d->v + i + 1, sizeof(void *) * (size_t) (d->n - 1 - i));
    d->n--;
}
static void sh_CFDictionaryRemoveAllValues(struct cfdict *d) {
    if (!is_dict(d)) return;
    if (d->ret) for (long i = 0; i < d->n; i++) { sh_CFRelease(d->k[i]); sh_CFRelease(d->v[i]); }
    d->n = 0;
}
static void sh_CFDictionaryGetKeysAndValues(const struct cfdict *d, const void **k, const void **v) {
    for (long i = 0; is_dict(d) && i < d->n; i++) { if (k) k[i] = d->k[i]; if (v) v[i] = d->v[i]; }
}
static void sh_CFDictionaryApplyFunction(const struct cfdict *d, void (*fn)(const void *, const void *, void *), void *ctx) {
    for (long i = 0; is_dict(d) && i < d->n; i++) fn(d->k[i], d->v[i], ctx);
}

/* ---------------------------------------------------------------- データ */

struct cfdata { struct cfhdr h; uint8_t *bytes; long len, cap; };
static void cfdata_fin(void *p) { free(((struct cfdata *) p)->bytes); }
static int is_data(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_DATA; }
static struct cfdata *cfdata_make(const void *b, long n) {
    struct cfdata *d = cf_newt(sizeof(*d), cfdata_fin, T_DATA);
    if (!d) return NULL;
    if (n < 0) n = 0;
    d->bytes = malloc((size_t) n + 1);
    if (n > 0 && b) memcpy(d->bytes, b, (size_t) n);
    d->len = d->cap = n;
    return d;
}
static void cfdata_append(struct cfdata *d, const void *b, long n) {
    if (!is_data(d) || n <= 0) return;
    if (d->len + n > d->cap) {
        d->cap = (d->len + n) * 2;
        d->bytes = realloc(d->bytes, (size_t) d->cap + 1);
    }
    if (b) memcpy(d->bytes + d->len, b, (size_t) n);
    else memset(d->bytes + d->len, 0, (size_t) n);
    d->len += n;
}
static void *sh_CFDataCreate(void *alloc, const void *b, long n) { (void) alloc; return cfdata_make(b, n); }
static void *sh_CFDataCreateWithBytesNoCopy(void *alloc, const void *b, long n, void *dealloc) { (void) alloc; (void) dealloc; return cfdata_make(b, n); }
static void *sh_CFDataCreateMutable(void *alloc, long cap) { (void) alloc; (void) cap; return cfdata_make(NULL, 0); }
static void *sh_CFDataCreateCopy(void *alloc, const struct cfdata *s) { (void) alloc; return is_data(s) ? cfdata_make(s->bytes, s->len) : NULL; }
static void *sh_CFDataCreateMutableCopy(void *alloc, long cap, const struct cfdata *s) { (void) cap; return sh_CFDataCreateCopy(alloc, s); }
static const uint8_t *sh_CFDataGetBytePtr(const struct cfdata *d) { return is_data(d) ? d->bytes : NULL; }
static uint8_t *sh_CFDataGetMutableBytePtr(struct cfdata *d) { return is_data(d) ? d->bytes : NULL; }
static long sh_CFDataGetLength(const struct cfdata *d) { return is_data(d) ? d->len : 0; }
static void sh_CFDataGetBytes(const struct cfdata *d, CFRange r, uint8_t *buf) {
    if (is_data(d) && r.loc >= 0 && r.loc + r.len <= d->len) memcpy(buf, d->bytes + r.loc, (size_t) r.len);
}
static void sh_CFDataAppendBytes(struct cfdata *d, const uint8_t *b, long n) { cfdata_append(d, b, n); }
static void sh_CFDataSetLength(struct cfdata *d, long n) {
    if (!is_data(d) || n < 0) return;
    if (n > d->len) cfdata_append(d, NULL, n - d->len);
    else d->len = n;
}
static void sh_CFDataIncreaseLength(struct cfdata *d, long n) { cfdata_append(d, NULL, n); }

/* ---------------------------------------------------------------- URL (ファイルの場所だけ) */

struct cfurl { struct cfhdr h; char *path; struct cfstr *s; int dir; };
static void url_fin(void *p) {
    struct cfurl *u = p;
    free(u->path);
    sh_CFRelease(u->s);
}
static int is_url(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_URL; }
static struct cfurl *url_new(const char *path, int dir) {
    struct cfurl *u = cf_newt(sizeof(*u), url_fin, T_URL);
    if (!u) return NULL;
    u->path = strdup(path);
    u->dir = dir;
    return u;
}
static void *sh_CFURLCreateWithFileSystemPath(void *a, const void *s, long style, int dir) { (void) a; (void) style; return url_new(str_c(s), dir); }
static void *sh_CFURLCreateFromFileSystemRepresentation(void *a, const uint8_t *b, long n, int dir) {
    (void) a;
    char *t = malloc((size_t) n + 1);
    memcpy(t, b, (size_t) n);
    t[n] = 0;
    struct cfurl *u = url_new(t, dir);
    free(t);
    return u;
}
static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }
static void *sh_CFURLCreateWithString(void *a, const void *s, const struct cfurl *base) {
    (void) a;
    const char *c = str_c(s);
    if (strncmp(c, "file://", 7) == 0) {
        c += 7;
        if (strncmp(c, "localhost", 9) == 0) c += 9;
        char *t = malloc(strlen(c) + 1);
        size_t k = 0;
        for (const char *p = c; *p; p++) {
            if (*p == '%' && hexv(p[1]) >= 0 && hexv(p[2]) >= 0) { t[k++] = (char) (hexv(p[1]) * 16 + hexv(p[2])); p += 2; }
            else t[k++] = *p;
        }
        t[k] = 0;
        struct cfurl *u = url_new(t, k > 0 && t[k - 1] == '/');
        free(t);
        return u;
    }
    if (is_url(base) && c[0] != '/' && !strstr(c, "://")) {
        char *t = malloc(strlen(base->path) + strlen(c) + 2);
        sprintf(t, "%s/%s", base->path, c);
        struct cfurl *u = url_new(t, 0);
        free(t);
        return u;
    }
    return url_new(c, 0);
}
static int sh_CFURLGetFileSystemRepresentation(const struct cfurl *u, int resolve, uint8_t *buf, long max) {
    (void) resolve;
    if (!is_url(u) || (long) strlen(u->path) + 1 > max) return 0;
    strcpy((char *) buf, u->path);
    return 1;
}
static void *sh_CFURLCopyFileSystemPath(const struct cfurl *u, long style) { (void) style; return is_url(u) ? str_new_c(u->path) : NULL; }
static const void *sh_CFURLGetString(struct cfurl *u) {
    if (!is_url(u)) return NULL;
    if (!u->s) {
        char *t = malloc(strlen(u->path) + 8);
        sprintf(t, "file://%s", u->path);
        u->s = str_new_c(t);
        free(t);
    }
    return u->s;
}
static void *sh_CFURLCopyPathExtension(const struct cfurl *u) {
    if (!is_url(u)) return NULL;
    const char *b = strrchr(u->path, '/'), *d = strrchr(u->path, '.');
    if (!d || (b && d < b)) return NULL;
    return str_new_c(d + 1);
}
static void *sh_CFURLCopyLastPathComponent(const struct cfurl *u) {
    if (!is_url(u)) return NULL;
    const char *b = strrchr(u->path, '/');
    return str_new_c(b ? b + 1 : u->path);
}
static int sh_CFURLHasDirectoryPath(const struct cfurl *u) { return is_url(u) && u->dir; }

/* ---------------------------------------------------------------- 飾り付きの文字列 (CFAttributedString) */

/* 1 文字ごとに飾り (辞書) を持つ。NULL は飾りなし */
struct cfastr { struct cfhdr h; struct cfstr *s; struct cfdict **a; long cap; };
static void astr_fin(void *p) {
    struct cfastr *x = p;
    for (long i = 0; x->s && i < x->s->n; i++) sh_CFRelease(x->a[i]);
    free(x->a);
    sh_CFRelease(x->s);
}
static int is_astr(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_ASTR; }
static void astr_reserve(struct cfastr *x, long n) {
    if (n <= x->cap) return;
    x->cap = n * 2 + 8;
    x->a = realloc(x->a, sizeof(void *) * (size_t) x->cap);
}
static struct cfastr *astr_new(const void *str, const struct cfdict *attrs) {
    struct cfastr *x = cf_newt(sizeof(*x), astr_fin, T_ASTR);
    if (!x) return NULL;
    x->s = sh_CFStringCreateCopy(NULL, str);
    astr_reserve(x, x->s->n);
    struct cfdict *d = is_dict(attrs) ? dict_copy(attrs) : NULL;
    for (long i = 0; i < x->s->n; i++) x->a[i] = cf_retain(d);
    sh_CFRelease(d);
    return x;
}
static void *sh_CFAttributedStringCreate(void *al, const void *s, const struct cfdict *attrs) { (void) al; return astr_new(s, attrs); }
static void *sh_CFAttributedStringCreateMutable(void *al, long max) { (void) al; (void) max; return astr_new(NULL, NULL); }
static void *sh_CFAttributedStringCreateMutableCopy(void *al, long max, const struct cfastr *s) {
    (void) al; (void) max;
    if (!is_astr(s)) return NULL;
    struct cfastr *x = astr_new(s->s, NULL);
    for (long i = 0; i < x->s->n; i++) x->a[i] = cf_retain(s->a[i]);
    return x;
}
static void *sh_CFAttributedStringCreateCopy(void *al, const struct cfastr *s) { return sh_CFAttributedStringCreateMutableCopy(al, 0, s); }
static const void *sh_CFAttributedStringGetString(const struct cfastr *x) { return is_astr(x) ? x->s : NULL; }
static long sh_CFAttributedStringGetLength(const struct cfastr *x) { return is_astr(x) ? x->s->n : 0; }
static const void *sh_CFAttributedStringGetAttributes(const struct cfastr *x, long loc, CFRange *eff) {
    if (!is_astr(x) || loc < 0 || loc >= x->s->n) return NULL;
    if (eff) {
        long s = loc, e = loc;
        while (s > 0 && x->a[s - 1] == x->a[loc]) s--;
        while (e + 1 < x->s->n && x->a[e + 1] == x->a[loc]) e++;
        eff->loc = s;
        eff->len = e - s + 1;
    }
    return x->a[loc];
}
static const void *sh_CFAttributedStringGetAttribute(const struct cfastr *x, long loc, const void *name, CFRange *eff) {
    if (!is_astr(x) || loc < 0 || loc >= x->s->n) return NULL;
    const void *v = dict_get(x->a[loc], name);
    if (eff) {
        long s = loc, e = loc;
        while (s > 0 && dict_get(x->a[s - 1], name) == v) s--;
        while (e + 1 < x->s->n && dict_get(x->a[e + 1], name) == v) e++;
        eff->loc = s;
        eff->len = e - s + 1;
    }
    return v;
}
static void sh_CFAttributedStringReplaceString(struct cfastr *x, CFRange r, const void *str) {
    if (!is_astr(x) || r.loc < 0 || r.len < 0 || r.loc + r.len > x->s->n) return;
    const uint16_t *u; long n;
    str_get(str, &u, &n);
    uint16_t *ins = malloc(sizeof(uint16_t) * (size_t) n + 2);
    memcpy(ins, u, sizeof(uint16_t) * (size_t) n);
    struct cfdict *inh = r.len > 0 ? x->a[r.loc] : r.loc > 0 ? x->a[r.loc - 1] : x->s->n > 0 ? x->a[0] : NULL;
    inh = cf_retain(inh);
    for (long i = r.loc; i < r.loc + r.len; i++) sh_CFRelease(x->a[i]);
    long old = x->s->n, nn = old - r.len + n;
    astr_reserve(x, nn);
    memmove(x->a + r.loc + n, x->a + r.loc + r.len, sizeof(void *) * (size_t) (old - r.loc - r.len));
    for (long i = 0; i < n; i++) x->a[r.loc + i] = cf_retain(inh);
    sh_CFRelease(inh);
    struct cfstr *s = x->s;
    s->u = realloc(s->u, sizeof(uint16_t) * (size_t) nn + 2);
    memmove(s->u + r.loc + n, s->u + r.loc + r.len, sizeof(uint16_t) * (size_t) (old - r.loc - r.len));
    memcpy(s->u + r.loc, ins, sizeof(uint16_t) * (size_t) n);
    s->n = nn;
    str_dirty(s);
    free(ins);
}
/* 範囲の飾りを変える。fn が古い辞書から新しい辞書を作る (同じ古い辞書は 1 回だけ作る) */
static void astr_apply(struct cfastr *x, CFRange r, struct cfdict *(*fn)(const struct cfdict *, const void *, const void *),
                       const void *k, const void *v) {
    if (!is_astr(x) || r.loc < 0 || r.len <= 0 || r.loc + r.len > x->s->n) return;
    struct cfdict *last_old = (struct cfdict *) -1, *last_new = NULL;
    for (long i = r.loc; i < r.loc + r.len; i++) {
        struct cfdict *o = x->a[i];
        if (o != last_old) {
            sh_CFRelease(last_new);
            last_old = o;
            last_new = fn(o, k, v);
        }
        x->a[i] = cf_retain(last_new);
        sh_CFRelease(o);
    }
    sh_CFRelease(last_new);
}
static struct cfdict *fn_set(const struct cfdict *o, const void *k, const void *v) { struct cfdict *d = dict_copy(o); dict_set(d, k, v); return d; }
static struct cfdict *fn_remove(const struct cfdict *o, const void *k, const void *v) {
    (void) v;
    struct cfdict *d = dict_copy(o);
    sh_CFDictionaryRemoveValue(d, k);
    return d;
}
static struct cfdict *fn_merge(const struct cfdict *o, const void *k, const void *v) {
    (void) v;
    struct cfdict *d = dict_copy(o);
    const struct cfdict *add = k;
    for (long i = 0; is_dict(add) && i < add->n; i++) dict_set(d, add->k[i], add->v[i]);
    return d;
}
static struct cfdict *fn_replace(const struct cfdict *o, const void *k, const void *v) { (void) o; (void) v; return dict_copy(k); }
static void sh_CFAttributedStringSetAttribute(struct cfastr *x, CFRange r, const void *k, const void *v) { astr_apply(x, r, fn_set, k, v); }
static void sh_CFAttributedStringRemoveAttribute(struct cfastr *x, CFRange r, const void *k) { astr_apply(x, r, fn_remove, k, NULL); }
static void sh_CFAttributedStringSetAttributes(struct cfastr *x, CFRange r, const struct cfdict *d, int clear) {
    astr_apply(x, r, clear ? fn_replace : fn_merge, d, NULL);
}
static void sh_CFAttributedStringBeginEditing(struct cfastr *x) { (void) x; }

/* ---------------------------------------------------------------- 共通 */

static int cf_type(const void *p) {
    if (is_cconst(p)) return T_STR;
    return is_cf(p) ? ((const struct cfhdr *) p)->type : T_OTHER;
}
static long sh_CFGetTypeID(const void *p) { return cf_type(p); }
static long tid_str(void) { return T_STR; }
static long tid_dict(void) { return T_DICT; }
static long tid_arr(void) { return T_ARRAY; }
static long tid_data(void) { return T_DATA; }
static long tid_bool(void) { return T_BOOL; }
static long tid_num(void) { return T_NUM; }
static long tid_null(void) { return T_NULL; }
static long tid_url(void) { return T_URL; }
static long tid_astr(void) { return T_ASTR; }

static int sh_CFEqual(const void *a, const void *b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (!is_cf(a) && !is_cconst(a) && is_oobj(a)) return oh.equal(a, b);
    if (is_str(a) && is_str(b)) return str_eq(a, b);
    double x, y;
    if (num_get(a, &x, NULL) && num_get(b, &y, NULL)) return x == y;
    if (is_url(a) && is_url(b)) return strcmp(((const struct cfurl *) a)->path, ((const struct cfurl *) b)->path) == 0;
    if (is_data(a) && is_data(b)) {
        const struct cfdata *p = a, *q = b;
        return p->len == q->len && memcmp(p->bytes, q->bytes, (size_t) p->len) == 0;
    }
    return 0;
}
static unsigned long sh_CFHash(const void *p) {
    if (p && !is_cf(p) && !is_cconst(p) && is_oobj(p)) return oh.hash(p);
    if (is_str(p)) {
        const uint16_t *u; long n;
        str_get(p, &u, &n);
        unsigned long h = 5381;
        for (long i = 0; i < n; i++) h = h * 33 + u[i];
        return h;
    }
    return (unsigned long) (uintptr_t) p;
}

/* 物の説明 (CFShow・%@ のため)。malloc したものを返す */
static char *cf_desc(const void *p) {
    char *r = NULL;
    if (!p) return strdup("(null)");
    if (is_str(p)) return strdup(str_c(p));
    if (!is_cf(p) && is_oobj(p) && (r = oh.desc(p))) return r;
    switch (cf_type(p)) {
        case T_NUM: {
            const struct cfnum *n = p;
            if (n->isf) { if (asprintf(&r, "%g", n->d) < 0) r = NULL; }
            else if (asprintf(&r, "%lld", (long long) n->i) < 0) r = NULL;
            return r;
        }
        case T_BOOL: return strdup(((const struct cfbool *) p)->v ? "true" : "false");
        case T_NULL: return strdup("<null>");
        case T_URL: return strdup(str_c(sh_CFURLGetString((struct cfurl *) p)));
        case T_ARRAY: {
            const struct cfarr *a = p;
            size_t cap = 64, len = 0;
            r = malloc(cap);
            len += (size_t) sprintf(r, "(");
            for (long i = 0; i < a->n; i++) {
                char *e = cf_desc(a->v[i]);
                size_t l = strlen(e);
                if (len + l + 8 > cap) { cap = (len + l) * 2 + 8; r = realloc(r, cap); }
                len += (size_t) sprintf(r + len, "%s%s", i ? ", " : "", e);
                free(e);
            }
            sprintf(r + len, ")");
            return r;
        }
        case T_DICT: {
            const struct cfdict *d = p;
            size_t cap = 64, len = 0;
            r = malloc(cap);
            len += (size_t) sprintf(r, "{");
            for (long i = 0; i < d->n; i++) {
                char *k = cf_desc(d->k[i]), *v = cf_desc(d->v[i]);
                size_t l = strlen(k) + strlen(v);
                if (len + l + 8 > cap) { cap = (len + l) * 2 + 8; r = realloc(r, cap); }
                len += (size_t) sprintf(r + len, "%s%s = %s", i ? "; " : "", k, v);
                free(k);
                free(v);
            }
            sprintf(r + len, "}");
            return r;
        }
        case T_DATA: if (asprintf(&r, "<data %ld bytes>", ((const struct cfdata *) p)->len) < 0) r = NULL; return r;
        case T_ASTR: return strdup(str_c(((const struct cfastr *) p)->s));
        default: if (asprintf(&r, "<CFType %p>", p) < 0) r = NULL; return r;
    }
}
static void *sh_CFCopyDescription(const void *p) {
    char *d = cf_desc(p);
    void *s = str_new_c(d);
    free(d);
    return s;
}
static void sh_CFShow(const void *p) {
    char *d = cf_desc(p);
    fprintf(stderr, "%s\n", d);
    free(d);
}
static void sh_CFShowStr(const void *p) { sh_CFShow(p); }

/* 書式 (%@ も)。Mac の可変引数は 8 バイトずつ並んでいる */
static char *fmt_mac(const char *f, const uint64_t *a) {
    size_t cap = 128, len = 0;
    char *out = malloc(cap);
    int ai = 0;
#define PUT(s, l) do { size_t L_ = (l); if (len + L_ + 1 > cap) { cap = (len + L_) * 2 + 16; out = realloc(out, cap); } memcpy(out + len, s, L_); len += L_; } while (0)
    for (const char *p = f; *p;) {
        if (*p != '%') { PUT(p, 1); p++; continue; }
        const char *st = p++;
        if (*p == '%') { PUT("%", 1); p++; continue; }
        /* 1$ のような番号付きは、そのまま前から順に使う */
        const char *q = p;
        while (*q >= '0' && *q <= '9') q++;
        if (*q == '$') p = q + 1;
        char spec[64];
        size_t sl = 0;
        spec[sl++] = '%';
        while (*p && strchr("-+ #0'", *p)) { if (sl < 40) spec[sl++] = *p; p++; }
        if (*p == '*') { sl += (size_t) snprintf(spec + sl, 12, "%d", (int) a[ai++]); p++; }
        while (*p >= '0' && *p <= '9') { if (sl < 40) spec[sl++] = *p; p++; }
        if (*p == '.') {
            spec[sl++] = *p++;
            if (*p == '*') { sl += (size_t) snprintf(spec + sl, 12, "%d", (int) a[ai++]); p++; }
            while (*p >= '0' && *p <= '9') { if (sl < 50) spec[sl++] = *p; p++; }
        }
        int lm = 0; /* 0: int, 1: long, 2: short, 3: char */
        while (*p && strchr("hlqLzjt", *p)) {
            if (*p == 'h') lm = lm == 2 ? 3 : 2;
            else lm = 1;
            p++;
        }
        char cv = *p ? *p++ : 0;
        char buf[512];
        int n = 0;
        spec[sl] = 0;
        switch (cv) {
            case '@': {
                char *d = cf_desc((const void *) (uintptr_t) a[ai++]);
                PUT(d, strlen(d));
                free(d);
                continue;
            }
            case 'd': case 'i': {
                long long v = (long long) a[ai++];
                if (lm == 0) v = (int) v; else if (lm == 2) v = (short) v; else if (lm == 3) v = (signed char) v;
                spec[sl] = 'l'; spec[sl + 1] = 'l'; spec[sl + 2] = cv; spec[sl + 3] = 0;
                n = snprintf(buf, sizeof(buf), spec, v);
                break;
            }
            case 'u': case 'o': case 'x': case 'X': {
                unsigned long long v = a[ai++];
                if (lm == 0) v = (unsigned) v; else if (lm == 2) v = (unsigned short) v; else if (lm == 3) v = (unsigned char) v;
                spec[sl] = 'l'; spec[sl + 1] = 'l'; spec[sl + 2] = cv; spec[sl + 3] = 0;
                n = snprintf(buf, sizeof(buf), spec, v);
                break;
            }
            case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A': {
                double v;
                memcpy(&v, &a[ai++], 8);
                spec[sl] = cv; spec[sl + 1] = 0;
                n = snprintf(buf, sizeof(buf), spec, v);
                break;
            }
            case 'c': case 'C': {
                uint32_t c = (uint32_t) a[ai++];
                if (c < 0x80) { buf[0] = (char) c; n = 1; }
                else { uint16_t u = (uint16_t) c; char *t = u16_to_utf8(&u, 1); n = snprintf(buf, sizeof(buf), "%s", t); free(t); }
                break;
            }
            case 's': {
                const char *s = (const char *) (uintptr_t) a[ai++];
                spec[sl] = 's'; spec[sl + 1] = 0;
                char *t = NULL;
                int m = asprintf(&t, spec, s ? s : "(null)");
                if (m > 0) PUT(t, (size_t) m);
                free(t);
                continue;
            }
            case 'S': {
                const uint16_t *u = (const uint16_t *) (uintptr_t) a[ai++];
                long l = 0;
                while (u && u[l]) l++;
                char *t = u16_to_utf8(u, l);
                PUT(t, strlen(t));
                free(t);
                continue;
            }
            case 'p': n = snprintf(buf, sizeof(buf), "%p", (void *) (uintptr_t) a[ai++]); break;
            default: PUT(st, (size_t) (p - st)); continue;
        }
        if (n > 0) PUT(buf, (size_t) (n < (int) sizeof(buf) ? n : (int) sizeof(buf) - 1));
    }
#undef PUT
    out[len] = 0;
    return out;
}

/* ---- Mac の ... の引数を、8 バイトずつの並び (slots) にする
 * Apple シリコン (arm64): Mac の ... は、もともとスタックに 8 バイトずつ並んでいるので、そのまま使う。
 * Intel Mac (x86_64): ... は整数と小数で別のレジスタから使う (Linux と同じ)。書式を見て、arm64 と同じ並びに直す */
#define MAC_NSLOTS 128
#if !defined(__aarch64__)
static const uint64_t *slots_from_va(const char *f, va_list ap, uint64_t *buf) {
    int n = 0;
    for (const char *p = f ? f : ""; *p && n < MAC_NSLOTS - 1;) {
        if (*p++ != '%') continue;
        if (*p == '%') { p++; continue; }
        const char *q = p;
        while (*q >= '0' && *q <= '9') q++;
        if (*q == '$') p = q + 1;
        while (*p && strchr("-+ #0'", *p)) p++;
        if (*p == '*') { buf[n++] = (uint64_t) (int64_t) va_arg(ap, int); p++; }
        while (*p >= '0' && *p <= '9') p++;
        if (*p == '.') {
            p++;
            if (*p == '*' && n < MAC_NSLOTS - 1) { buf[n++] = (uint64_t) (int64_t) va_arg(ap, int); p++; }
            while (*p >= '0' && *p <= '9') p++;
        }
        while (*p && strchr("hlqLzjt", *p)) p++;
        char cv = *p ? *p++ : 0;
        if (!cv || n >= MAC_NSLOTS - 1) break;
        if (strchr("eEfFgGaA", cv)) {
            double d = va_arg(ap, double);
            memcpy(&buf[n++], &d, 8);
        } else if (strchr("@diuoxXcCsSp", cv)) {
            buf[n++] = va_arg(ap, uint64_t);
        }
    }
    buf[n] = 0;
    return buf;
}
/* nil で終わる並び (arrayWithObjects: など) */
static const uint64_t *slots_from_nil(va_list ap, uint64_t *buf) {
    int n = 0;
    while (n < MAC_NSLOTS - 1) {
        uint64_t v = va_arg(ap, uint64_t);
        buf[n++] = v;
        if (!v) break;
    }
    buf[n] = 0;
    return buf;
}
/* Mac の va_list (Linux と同じ形の物を指すポインタ) から */
static const uint64_t *slots_from_mac_va(const char *f, const void *mac_ap, uint64_t *buf) {
    va_list ap;
    memcpy(&ap, mac_ap, sizeof(ap));
    return slots_from_va(f, ap, buf);
}
#define CF_FSLOTS(last) uint64_t sbuf_[MAC_NSLOTS]; const uint64_t *slots = slots_from_va(str_c(last), ap, sbuf_)
#define MAC_VSLOTS(fmt, args) slots_from_mac_va(str_c(fmt), (args), (uint64_t[MAC_NSLOTS]){0})
#else
#define CF_FSLOTS(last) const uint64_t *slots = ap.__stack
#define MAC_VSLOTS(fmt, args) ((const uint64_t *) (args))
#endif
static void *sh_CFStringCreateWithFormat(void *al, const void *opt, const void *fmt, ...) {
    (void) al; (void) opt;
    va_list ap;
    va_start(ap, fmt);
    CF_FSLOTS(fmt);
    char *s = fmt_mac(str_c(fmt), slots);
    va_end(ap);
    void *r = str_new_c(s);
    free(s);
    return r;
}
static void *sh_CFStringCreateWithFormatAndArguments(void *al, const void *opt, const void *fmt, const uint64_t *args) {
    (void) al; (void) opt;
    char *s = fmt_mac(str_c(fmt), MAC_VSLOTS(fmt, args));
    void *r = str_new_c(s);
    free(s);
    return r;
}
static void sh_CFStringAppendFormat(struct cfstr *d, const void *opt, const void *fmt, ...) {
    (void) opt;
    va_list ap;
    va_start(ap, fmt);
    CF_FSLOTS(fmt);
    char *s = fmt_mac(str_c(fmt), slots);
    va_end(ap);
    struct cfstr *t = str_new_c(s);
    sh_CFStringAppend(d, t);
    sh_CFRelease(t);
    free(s);
}

#define CF_ENTRIES \
    S("_CFRetain", sh_CFRetain), S("_CFRelease", sh_CFRelease), S("_CFGetRetainCount", sh_CFGetRetainCount), \
    S("_CFAutorelease", sh_CFAutorelease), S("_CFGetTypeID", sh_CFGetTypeID), S("_CFEqual", sh_CFEqual), \
    S("_CFHash", sh_CFHash), S("_CFCopyDescription", sh_CFCopyDescription), S("_CFShow", sh_CFShow), \
    S("_CFShowStr", sh_CFShowStr), \
    S("_kCFAllocatorDefault", &kCFAllocatorDefault_v), S("_kCFAllocatorSystemDefault", &kCFAllocatorDefault_v), \
    S("_kCFAllocatorMalloc", &kCFAllocatorDefault_v), S("_kCFAllocatorNull", &kCFAllocatorDefault_v), \
    S("___CFConstantStringClassReference", cfconst_class), \
    S("_CFStringGetTypeID", tid_str), S("_CFDictionaryGetTypeID", tid_dict), S("_CFArrayGetTypeID", tid_arr), \
    S("_CFDataGetTypeID", tid_data), S("_CFBooleanGetTypeID", tid_bool), S("_CFNumberGetTypeID", tid_num), \
    S("_CFNullGetTypeID", tid_null), S("_CFURLGetTypeID", tid_url), S("_CFAttributedStringGetTypeID", tid_astr), \
    S("_CFStringCreateWithCString", sh_CFStringCreateWithCString), S("_CFStringCreateWithBytes", sh_CFStringCreateWithBytes), \
    S("_CFStringCreateWithCharacters", sh_CFStringCreateWithCharacters), S("_CFStringCreateCopy", sh_CFStringCreateCopy), \
    S("_CFStringCreateWithCStringNoCopy", sh_CFStringCreateWithCString), \
    S("_CFStringCreateMutable", sh_CFStringCreateMutable), S("_CFStringCreateMutableCopy", sh_CFStringCreateMutableCopy), \
    S("_CFStringCreateWithSubstring", sh_CFStringCreateWithSubstring), S("_CFStringGetLength", sh_CFStringGetLength), \
    S("_CFStringGetCharacterAtIndex", sh_CFStringGetCharacterAtIndex), S("_CFStringGetCharacters", sh_CFStringGetCharacters), \
    S("_CFStringGetCharactersPtr", sh_CFStringGetCharactersPtr), S("_CFStringGetCString", sh_CFStringGetCString), \
    S("_CFStringGetCStringPtr", sh_CFStringGetCStringPtr), S("_CFStringGetBytes", sh_CFStringGetBytes), \
    S("_CFStringGetMaximumSizeForEncoding", sh_CFStringGetMaximumSizeForEncoding), \
    S("_CFStringGetFileSystemRepresentation", sh_CFStringGetFileSystemRepresentation), \
    S("_CFStringGetMaximumSizeOfFileSystemRepresentation", sh_CFStringGetMaximumSizeOfFileSystemRepresentation), \
    S("_CFStringAppend", sh_CFStringAppend), S("_CFStringAppendCString", sh_CFStringAppendCString), \
    S("_CFStringAppendCharacters", sh_CFStringAppendCharacters), S("_CFStringAppendFormat", sh_CFStringAppendFormat), \
    S("_CFStringReplaceAll", sh_CFStringReplaceAll), S("_CFStringDelete", sh_CFStringDelete), \
    S("_CFStringCompare", sh_CFStringCompare), S("_CFStringHasPrefix", sh_CFStringHasPrefix), \
    S("_CFStringHasSuffix", sh_CFStringHasSuffix), S("_CFStringFind", sh_CFStringFind), \
    S("_CFStringGetIntValue", sh_CFStringGetIntValue), S("_CFStringGetDoubleValue", sh_CFStringGetDoubleValue), \
    S("_CFStringCreateWithFormat", sh_CFStringCreateWithFormat), \
    S("_CFStringCreateWithFormatAndArguments", sh_CFStringCreateWithFormatAndArguments), \
    S("_kCFBooleanTrue", &kCFBooleanTrue_v), S("_kCFBooleanFalse", &kCFBooleanFalse_v), S("_kCFNull", &kCFNull_v), \
    S("_CFBooleanGetValue", sh_CFBooleanGetValue), S("_CFNumberCreate", sh_CFNumberCreate), \
    S("_CFNumberGetValue", sh_CFNumberGetValue), S("_CFNumberGetType", sh_CFNumberGetType), \
    S("_CFNumberIsFloatType", sh_CFNumberIsFloatType), S("_CFNumberCompare", sh_CFNumberCompare), \
    S("_kCFTypeArrayCallBacks", kCFTypeArrayCallBacks_v), S("_CFArrayCreate", sh_CFArrayCreate), \
    S("_CFArrayCreateMutable", sh_CFArrayCreateMutable), S("_CFArrayCreateCopy", sh_CFArrayCreateCopy), \
    S("_CFArrayCreateMutableCopy", sh_CFArrayCreateMutableCopy), S("_CFArrayGetCount", sh_CFArrayGetCount), \
    S("_CFArrayGetValueAtIndex", sh_CFArrayGetValueAtIndex), S("_CFArrayGetValues", sh_CFArrayGetValues), \
    S("_CFArrayAppendValue", sh_CFArrayAppendValue), S("_CFArrayInsertValueAtIndex", sh_CFArrayInsertValueAtIndex), \
    S("_CFArraySetValueAtIndex", sh_CFArraySetValueAtIndex), S("_CFArrayRemoveValueAtIndex", sh_CFArrayRemoveValueAtIndex), \
    S("_CFArrayRemoveAllValues", sh_CFArrayRemoveAllValues), S("_CFArrayAppendArray", sh_CFArrayAppendArray), \
    S("_kCFTypeDictionaryKeyCallBacks", kCFTypeDictionaryKeyCallBacks_v), \
    S("_kCFTypeDictionaryValueCallBacks", kCFTypeDictionaryValueCallBacks_v), \
    S("_kCFCopyStringDictionaryKeyCallBacks", kCFCopyStringDictionaryKeyCallBacks_v), \
    S("_CFDictionaryCreate", sh_CFDictionaryCreate), S("_CFDictionaryCreateMutable", sh_CFDictionaryCreateMutable), \
    S("_CFDictionaryCreateCopy", sh_CFDictionaryCreateCopy), S("_CFDictionaryCreateMutableCopy", sh_CFDictionaryCreateMutableCopy), \
    S("_CFDictionaryGetCount", sh_CFDictionaryGetCount), S("_CFDictionaryGetValue", sh_CFDictionaryGetValue), \
    S("_CFDictionaryGetValueIfPresent", sh_CFDictionaryGetValueIfPresent), S("_CFDictionaryContainsKey", sh_CFDictionaryContainsKey), \
    S("_CFDictionarySetValue", sh_CFDictionarySetValue), S("_CFDictionaryAddValue", sh_CFDictionaryAddValue), \
    S("_CFDictionaryReplaceValue", sh_CFDictionaryReplaceValue), S("_CFDictionaryRemoveValue", sh_CFDictionaryRemoveValue), \
    S("_CFDictionaryRemoveAllValues", sh_CFDictionaryRemoveAllValues), \
    S("_CFDictionaryGetKeysAndValues", sh_CFDictionaryGetKeysAndValues), \
    S("_CFDictionaryApplyFunction", sh_CFDictionaryApplyFunction), \
    S("_CFDataCreate", sh_CFDataCreate), S("_CFDataCreateWithBytesNoCopy", sh_CFDataCreateWithBytesNoCopy), \
    S("_CFDataCreateMutable", sh_CFDataCreateMutable), S("_CFDataCreateCopy", sh_CFDataCreateCopy), \
    S("_CFDataCreateMutableCopy", sh_CFDataCreateMutableCopy), S("_CFDataGetBytePtr", sh_CFDataGetBytePtr), \
    S("_CFDataGetMutableBytePtr", sh_CFDataGetMutableBytePtr), S("_CFDataGetLength", sh_CFDataGetLength), \
    S("_CFDataGetBytes", sh_CFDataGetBytes), S("_CFDataAppendBytes", sh_CFDataAppendBytes), \
    S("_CFDataSetLength", sh_CFDataSetLength), S("_CFDataIncreaseLength", sh_CFDataIncreaseLength), \
    S("_CFURLCreateWithFileSystemPath", sh_CFURLCreateWithFileSystemPath), \
    S("_CFURLCreateFromFileSystemRepresentation", sh_CFURLCreateFromFileSystemRepresentation), \
    S("_CFURLCreateWithString", sh_CFURLCreateWithString), \
    S("_CFURLGetFileSystemRepresentation", sh_CFURLGetFileSystemRepresentation), \
    S("_CFURLCopyFileSystemPath", sh_CFURLCopyFileSystemPath), S("_CFURLGetString", sh_CFURLGetString), \
    S("_CFURLCopyPathExtension", sh_CFURLCopyPathExtension), S("_CFURLCopyLastPathComponent", sh_CFURLCopyLastPathComponent), \
    S("_CFURLHasDirectoryPath", sh_CFURLHasDirectoryPath), \
    S("_CFAttributedStringCreate", sh_CFAttributedStringCreate), \
    S("_CFAttributedStringCreateMutable", sh_CFAttributedStringCreateMutable), \
    S("_CFAttributedStringCreateMutableCopy", sh_CFAttributedStringCreateMutableCopy), \
    S("_CFAttributedStringCreateCopy", sh_CFAttributedStringCreateCopy), \
    S("_CFAttributedStringGetString", sh_CFAttributedStringGetString), \
    S("_CFAttributedStringGetLength", sh_CFAttributedStringGetLength), \
    S("_CFAttributedStringGetAttributes", sh_CFAttributedStringGetAttributes), \
    S("_CFAttributedStringGetAttribute", sh_CFAttributedStringGetAttribute), \
    S("_CFAttributedStringReplaceString", sh_CFAttributedStringReplaceString), \
    S("_CFAttributedStringSetAttribute", sh_CFAttributedStringSetAttribute), \
    S("_CFAttributedStringSetAttributes", sh_CFAttributedStringSetAttributes), \
    S("_CFAttributedStringRemoveAttribute", sh_CFAttributedStringRemoveAttribute), \
    S("_CFAttributedStringBeginEditing", sh_CFAttributedStringBeginEditing), \
    S("_CFAttributedStringEndEditing", sh_CFAttributedStringBeginEditing),
