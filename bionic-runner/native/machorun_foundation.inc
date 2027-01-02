/*
 * machorun の Foundation の一部 (machorun_fw.c の中に入れて使う)。中身は自作。
 * NSString・NSNumber・NSArray・NSDictionary・NSData・NSURL・NSAttributedString は、CoreFoundation の物
 * (CFString など) をそのまま使う。ほか: NSObject の続き・NSSet・NSDate・NSTimer・NSRunLoop・NSThread・
 * NSNotificationCenter・NSUserDefaults (メモリの中だけ)・NSProcessInfo・NSBundle・NSFileManager・NSError・
 * NSException・NSValue・NSAutoreleasePool・NSOperationQueue・NSUUID・NSCharacterSet・NSLog など。
 */

typedef struct { unsigned long loc, len; } NSRange;
#define NSNotFound ((unsigned long) LONG_MAX)
typedef struct { double x, y; } NSPoint;
typedef struct { double w, h; } NSSize;
typedef struct { NSPoint o; NSSize s; } NSRect;

/* Mac の可変引数 (... の部分) の並び */
#if defined(__aarch64__)
#define MAC_SLOTS(last) va_list ap_; va_start(ap_, last); const uint64_t *slots = (const uint64_t *) ap_.__stack; va_end(ap_)
#define MAC_FSLOTS(last) MAC_SLOTS(last)
#else
/* Intel Mac: 並び (nil で終わる) と、書式 (中の % を見て読む) で読み方を変える */
#define MAC_SLOTS(last) va_list ap_; va_start(ap_, last); uint64_t sbuf_[MAC_NSLOTS]; \
    const uint64_t *slots = slots_from_nil(ap_, sbuf_); va_end(ap_)
#define MAC_FSLOTS(last) va_list ap_; va_start(ap_, last); uint64_t sbuf_[MAC_NSLOTS]; \
    const uint64_t *slots = slots_from_va(str_c(last), ap_, sbuf_); va_end(ap_)
#endif

static void *ar(void *o) { return objc_autorelease(o); }
/* alloc で作った仮の物か (init で本当の CF の物に取り替える) */
static int is_ph(const void *self) { return obj_kind(self) == K_OBJ && obj_class(self)->info->builtin; }
static void *consume(void *self, void *r) { if (is_ph(self)) objc_release(self); return r; }
__attribute__((unused)) static void *str_of_c(const char *s) { return str_new_c(s ? s : ""); }
static char *fmt_slots(const void *fmt, const uint64_t *slots) { return fmt_mac(str_c(fmt), slots); }
static void *str_fmt(const void *fmt, const uint64_t *slots) {
    char *s = fmt_slots(fmt, slots);
    void *r = str_new_c(s);
    free(s);
    return r;
}

/* ---------------------------------------------------------------- NSString */

static unsigned long ns_str_length(void *s, SEL c) { (void) c; const uint16_t *u; long n; str_get(s, &u, &n); return (unsigned long) n; }
static uint16_t ns_str_charAt(void *s, SEL c, unsigned long i) {
    (void) c;
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    return i < (unsigned long) n ? u[i] : 0;
}
static void ns_str_getChars(void *s, SEL c, uint16_t *buf, NSRange r) {
    (void) c;
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    for (unsigned long i = 0; i < r.len && r.loc + i < (unsigned long) n; i++) buf[i] = u[r.loc + i];
}
static const char *ns_str_utf8(void *s, SEL c) { (void) c; return str_c(s); }
static const char *ns_str_cstr(void *s, SEL c, unsigned long enc) { (void) c; (void) enc; return str_c(s); }
static long ns_str_getCString(void *s, SEL c, char *buf, unsigned long max, unsigned long enc) {
    (void) c; (void) enc;
    const char *t = str_c(s);
    if (strlen(t) + 1 > max) return 0;
    strcpy(buf, t);
    return 1;
}
static unsigned long ns_str_lenBytes(void *s, SEL c, unsigned long enc) {
    (void) c;
    if (enc == 10 || enc == 0x90000100) return ns_str_length(s, c) * 2;
    return strlen(str_c(s));
}
static unsigned long ns_str_maxLenBytes(void *s, SEL c, unsigned long enc) { (void) enc; return ns_str_length(s, c) * 3; }
static void *ns_str_data(void *s, SEL c, unsigned long enc) {
    (void) c;
    if (enc == 10 || enc == 0x90000100) {
        const uint16_t *u; long n;
        str_get(s, &u, &n);
        return ar(cfdata_make(u, n * 2));
    }
    const char *t = str_c(s);
    return ar(cfdata_make(t, (long) strlen(t)));
}
static void *ns_str_data2(void *s, SEL c, unsigned long enc, long lossy) { (void) lossy; return ns_str_data(s, c, enc); }
static void *ns_str_desc(void *s, SEL c) { (void) c; return s; }
static long ns_str_isEqual(void *s, SEL c, void *o) { (void) c; return o == s || (is_str(o) && str_eq(s, o)); }
static unsigned long ns_str_hash(void *s, SEL c) { (void) c; return sh_CFHash(s); }
static long ns_str_compare(void *s, SEL c, void *o) { (void) c; return sh_CFStringCompare(s, o, 0); }
static long ns_str_compareOpt(void *s, SEL c, void *o, unsigned long opt) { (void) c; return sh_CFStringCompare(s, o, opt & 1); }
static long ns_str_icompare(void *s, SEL c, void *o) { (void) c; return sh_CFStringCompare(s, o, 1); }
static long ns_str_hasPrefix(void *s, SEL c, void *p) { (void) c; return sh_CFStringHasPrefix(s, p); }
static long ns_str_hasSuffix(void *s, SEL c, void *p) { (void) c; return sh_CFStringHasSuffix(s, p); }
static NSRange ns_str_rangeOpt(void *s, SEL c, void *f, unsigned long opt) {
    (void) c;
    CFRange r = sh_CFStringFind(s, f, opt);
    NSRange n = {r.loc < 0 ? NSNotFound : (unsigned long) r.loc, r.loc < 0 ? 0 : (unsigned long) r.len};
    return n;
}
static NSRange ns_str_range(void *s, SEL c, void *f) { return ns_str_rangeOpt(s, c, f, 0); }
static long ns_str_contains(void *s, SEL c, void *f) { return ns_str_range(s, c, f).loc != NSNotFound; }
static long ns_str_icontains(void *s, SEL c, void *f) { return ns_str_rangeOpt(s, c, f, 1).loc != NSNotFound; }
static void *str_concat(const void *a, const void *b) {
    struct cfstr *r = sh_CFStringCreateMutableCopy(NULL, 0, a);
    sh_CFStringAppend(r, b);
    return r;
}
static void *ns_str_append(void *s, SEL c, void *o) { (void) c; return ar(str_concat(s, o)); }
static void *ns_str_appendFormat(void *s, SEL c, void *fmt, ...) {
    (void) c;
    MAC_FSLOTS(fmt);
    void *t = str_fmt(fmt, slots);
    void *r = str_concat(s, t);
    sh_CFRelease(t);
    return ar(r);
}
static void *substr(const void *s, long loc, long len) {
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    if (loc < 0) loc = 0;
    if (loc > n) loc = n;
    if (len < 0 || loc + len > n) len = n - loc;
    return str_new_u16(u + loc, len);
}
static void *ns_str_from(void *s, SEL c, unsigned long i) { (void) c; return ar(substr(s, (long) i, -1)); }
static void *ns_str_to(void *s, SEL c, unsigned long i) { (void) c; return ar(substr(s, 0, (long) i)); }
static void *ns_str_sub(void *s, SEL c, NSRange r) { (void) c; return ar(substr(s, (long) r.loc, (long) r.len)); }
static void *ns_str_split(void *s, SEL c, void *sep) {
    (void) c;
    struct cfarr *a = arr_new(1);
    const uint16_t *u, *v; long n, m;
    str_get(s, &u, &n);
    str_get(sep, &v, &m);
    long st = 0;
    for (long i = 0; m > 0 && i + m <= n;) {
        if (memcmp(u + i, v, sizeof(uint16_t) * (size_t) m) == 0) {
            void *p = str_new_u16(u + st, i - st);
            arr_push(a, p);
            sh_CFRelease(p);
            i += m;
            st = i;
        } else i++;
    }
    void *p = str_new_u16(u + st, n - st);
    arr_push(a, p);
    sh_CFRelease(p);
    return ar(a);
}
static void *str_replace(const void *s, const void *f, const void *t) {
    const uint16_t *u, *v, *w; long n, m, k;
    str_get(s, &u, &n);
    str_get(f, &v, &m);
    str_get(t, &w, &k);
    struct cfstr *r = str_new_u16(NULL, 0);
    long st = 0;
    for (long i = 0; m > 0 && i + m <= n;) {
        if (memcmp(u + i, v, sizeof(uint16_t) * (size_t) m) == 0) {
            str_append_u16(r, u + st, i - st);
            str_append_u16(r, w, k);
            i += m;
            st = i;
        } else i++;
    }
    str_append_u16(r, u + st, n - st);
    return r;
}
static void *ns_str_replace(void *s, SEL c, void *f, void *t) { (void) c; return ar(str_replace(s, f, t)); }
static void *ns_str_replace4(void *s, SEL c, void *f, void *t, unsigned long opt, NSRange r) { (void) opt; (void) r; return ns_str_replace(s, c, f, t); }

/* 文字の集まり (NSCharacterSet) */
struct ocset { void *isa; int kind; void *chars; };
static ocls *C_NSCharSet;
static int cset_has(const struct ocset *cs, uint32_t ch) {
    if (!cs) return 0;
    switch (cs->kind) {
        case 1: return ch == ' ' || ch == '\t' || ch == 0x3000 || ch == 0xa0;
        case 2: return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == 0x3000 || ch == 0xa0 || ch == 0x2028 || ch == 0x2029;
        case 3: return ch == '\n' || ch == '\r' || ch == 0x2028 || ch == 0x2029;
        case 4: return ch >= '0' && ch <= '9';
        case 5: return isalnum((int) (ch & 0x7f)) && ch < 0x80 ? 1 : ch >= 0x80;
        case 6: return (ch < 0x80 && isalpha((int) ch)) || ch >= 0x80;
        case 7: return ch < 0x80 && ispunct((int) ch);
        case 8: return ch >= 'A' && ch <= 'Z';
        case 9: return ch >= 'a' && ch <= 'z';
        case 10: {
            const uint16_t *u; long n;
            str_get(cs->chars, &u, &n);
            for (long i = 0; i < n; i++) if (u[i] == ch) return 1;
            return 0;
        }
        default: return 0;
    }
}
static void *cset_make(int kind, void *chars) {
    struct ocset *c = class_createInstance_(C_NSCharSet, 0);
    c->kind = kind;
    c->chars = objc_retain(chars);
    return ar(c);
}
static void *cs_ws(void *c, SEL s) { (void) c; (void) s; return cset_make(1, NULL); }
static void *cs_wsnl(void *c, SEL s) { (void) c; (void) s; return cset_make(2, NULL); }
static void *cs_nl(void *c, SEL s) { (void) c; (void) s; return cset_make(3, NULL); }
static void *cs_digit(void *c, SEL s) { (void) c; (void) s; return cset_make(4, NULL); }
static void *cs_alnum(void *c, SEL s) { (void) c; (void) s; return cset_make(5, NULL); }
static void *cs_letter(void *c, SEL s) { (void) c; (void) s; return cset_make(6, NULL); }
static void *cs_punct(void *c, SEL s) { (void) c; (void) s; return cset_make(7, NULL); }
static void *cs_upper(void *c, SEL s) { (void) c; (void) s; return cset_make(8, NULL); }
static void *cs_lower(void *c, SEL s) { (void) c; (void) s; return cset_make(9, NULL); }
static void *cs_withChars(void *c, SEL s, void *str) { (void) c; (void) s; return cset_make(10, str); }
static long cs_member(struct ocset *cs, SEL s, uint16_t ch) { (void) s; return cset_has(cs, ch); }
static void cs_dealloc(struct ocset *cs, SEL s) { (void) s; objc_release(cs->chars); objc_dispose(cs); }

static void *ns_str_trim(void *s, SEL c, void *set) {
    (void) c;
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    long a = 0, b = n;
    while (a < b && cset_has(set, u[a])) a++;
    while (b > a && cset_has(set, u[b - 1])) b--;
    return ar(str_new_u16(u + a, b - a));
}
static void *str_case(const void *s, int up, int cap) {
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    struct cfstr *r = str_new_u16(u, n);
    int start = 1;
    for (long i = 0; i < n; i++) {
        uint16_t ch = r->u[i];
        int toup = up || (cap && start);
        if (toup && ch >= 'a' && ch <= 'z') ch = (uint16_t) (ch - 32);
        else if (!toup && (cap || !up) && ch >= 'A' && ch <= 'Z') ch = (uint16_t) (ch + 32);
        r->u[i] = ch;
        start = ch == ' ' || ch == '\t' || ch == '\n';
    }
    return r;
}
static void *ns_str_upper(void *s, SEL c) { (void) c; return ar(str_case(s, 1, 0)); }
static void *ns_str_lower(void *s, SEL c) { (void) c; return ar(str_case(s, 0, 0)); }
static void *ns_str_cap(void *s, SEL c) { (void) c; return ar(str_case(s, 0, 1)); }
static int ns_str_int(void *s, SEL c) { (void) c; return atoi(str_c(s)); }
static long ns_str_long(void *s, SEL c) { (void) c; return atol(str_c(s)); }
static float ns_str_float(void *s, SEL c) { (void) c; return (float) atof(str_c(s)); }
static double ns_str_double(void *s, SEL c) { (void) c; return atof(str_c(s)); }
static long ns_str_bool(void *s, SEL c) {
    (void) c;
    const char *t = str_c(s);
    while (*t == ' ' || *t == '+' || *t == '-' || *t == '0') { if (*t == '0' && t[1] >= '1' && t[1] <= '9') break; t++; }
    return *t == 'Y' || *t == 'y' || *t == 'T' || *t == 't' || (*t >= '1' && *t <= '9');
}
static void *ns_str_copy(void *s, SEL c, void *z) { (void) c; (void) z; return is_cconst(s) ? s : sh_CFStringCreateCopy(NULL, s); }
static void *ns_str_mcopy(void *s, SEL c, void *z) { (void) c; (void) z; return sh_CFStringCreateMutableCopy(NULL, 0, s); }
/* 場所の文字列 */
static void *ns_str_lastPath(void *s, SEL c) {
    (void) c;
    const char *t = str_c(s);
    size_t l = strlen(t);
    while (l > 1 && t[l - 1] == '/') l--;
    size_t b = l;
    while (b > 0 && t[b - 1] != '/') b--;
    char *x = strndup(t + b, l - b);
    void *r = str_new_c(x);
    free(x);
    return ar(r);
}
static void *ns_str_ext(void *s, SEL c) {
    (void) c;
    const char *t = str_c(s), *sl = strrchr(t, '/'), *d = strrchr(t, '.');
    if (!d || (sl && d < sl)) return ar(str_new_c(""));
    return ar(str_new_c(d + 1));
}
static void *ns_str_delLast(void *s, SEL c) {
    (void) c;
    char *t = strdup(str_c(s));
    size_t l = strlen(t);
    while (l > 1 && t[l - 1] == '/') t[--l] = 0;
    char *sl = strrchr(t, '/');
    if (!sl) t[0] = 0;
    else if (sl == t) t[1] = 0;
    else *sl = 0;
    void *r = str_new_c(t);
    free(t);
    return ar(r);
}
static void *ns_str_delExt(void *s, SEL c) {
    (void) c;
    char *t = strdup(str_c(s));
    char *sl = strrchr(t, '/'), *d = strrchr(t, '.');
    if (d && (!sl || d > sl) && d != t) *d = 0;
    void *r = str_new_c(t);
    free(t);
    return ar(r);
}
static void *ns_str_addPath(void *s, SEL c, void *p) {
    (void) c;
    const char *a = str_c(s), *b = str_c(p);
    size_t l = strlen(a);
    char *t = malloc(l + strlen(b) + 2);
    if (l == 0) strcpy(t, b);
    else sprintf(t, "%s%s%s", a, a[l - 1] == '/' ? "" : "/", b[0] == '/' ? b + 1 : b);
    void *r = str_new_c(t);
    free(t);
    return ar(r);
}
static void *ns_str_addExt(void *s, SEL c, void *e) {
    (void) c;
    char *t = NULL;
    if (asprintf(&t, "%s.%s", str_c(s), str_c(e)) < 0) return NULL;
    void *r = str_new_c(t);
    free(t);
    return ar(r);
}
static void *ns_str_tilde(void *s, SEL c) {
    (void) c;
    const char *t = str_c(s);
    if (t[0] != '~') return s;
    const char *h = getenv("HOME");
    char *x = NULL;
    if (asprintf(&x, "%s%s", h ? h : "", t + 1) < 0) return s;
    void *r = str_new_c(x);
    free(x);
    return ar(r);
}
static void *ns_str_pathComps(void *s, SEL c) {
    (void) c;
    const char *t = str_c(s);
    struct cfarr *a = arr_new(1);
    if (t[0] == '/') { void *p = str_new_c("/"); arr_push(a, p); sh_CFRelease(p); }
    char *d = strdup(t), *save = NULL;
    for (char *tok = strtok_r(d, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) { void *p = str_new_c(tok); arr_push(a, p); sh_CFRelease(p); }
    free(d);
    return ar(a);
}
static long ns_str_isAbs(void *s, SEL c) { (void) c; return str_c(s)[0] == '/'; }
static long write_file(const char *path, const void *b, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t w = fwrite(b, 1, n, f);
    return fclose(f) == 0 && w == n;
}
static long ns_str_write(void *s, SEL c, void *path, long atom, unsigned long enc, void **err) {
    (void) c; (void) atom; (void) enc;
    if (err) *err = NULL;
    const char *t = str_c(s);
    return write_file(str_c(path), t, strlen(t));
}
static long ns_str_writeURL(void *s, SEL c, struct cfurl *u, long atom, unsigned long enc, void **err) {
    return is_url(u) ? ns_str_write(s, c, objc_autorelease(str_new_c(u->path)), atom, enc, err) : 0;
}
/* 作る */
static void *ns_str_cl_string(void *c, SEL s) { (void) c; (void) s; return ar(str_new_u16(NULL, 0)); }
static void *ns_str_cl_withString(void *c, SEL s, void *o) { (void) c; (void) s; return ar(sh_CFStringCreateMutableCopy(NULL, 0, o)); }
static void *ns_str_cl_utf8(void *c, SEL s, const char *t) { (void) c; (void) s; return t ? ar(str_new_c(t)) : NULL; }
static void *ns_str_cl_cstr(void *c, SEL s, const char *t, unsigned long enc) { (void) enc; return ns_str_cl_utf8(c, s, t); }
static void *ns_str_cl_format(void *c, SEL s, void *fmt, ...) { (void) c; (void) s; MAC_FSLOTS(fmt); return ar(str_fmt(fmt, slots)); }
static void *ns_str_cl_chars(void *c, SEL s, const uint16_t *u, unsigned long n) { (void) c; (void) s; return ar(str_new_u16(u, (long) n)); }
static void *read_all(const char *path, long *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    struct cfdata *d = cfdata_make(NULL, 0);
    char buf[65536];
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) cfdata_append(d, buf, (long) r);
    fclose(f);
    if (len) *len = d->len;
    return d;
}
static void *str_from_bytes(const void *b, long n) {
    char *t = malloc((size_t) n + 1);
    memcpy(t, b, (size_t) n);
    t[n] = 0;
    void *r = str_new_c(t);
    free(t);
    return r;
}
static void *ns_str_cl_file(void *c, SEL s, void *path, unsigned long enc, void **err) {
    (void) c; (void) s; (void) enc;
    if (err) *err = NULL;
    struct cfdata *d = read_all(str_c(path), NULL);
    if (!d) return NULL;
    void *r = str_from_bytes(d->bytes, d->len);
    sh_CFRelease(d);
    return ar(r);
}
static void *ns_str_cl_url(void *c, SEL s, struct cfurl *u, unsigned long enc, void **err) {
    return is_url(u) ? ns_str_cl_file(c, s, objc_autorelease(str_new_c(u->path)), enc, err) : NULL;
}
static void *ns_str_init(void *self, SEL s) { (void) s; return is_ph(self) ? consume(self, str_new_u16(NULL, 0)) : self; }
static void *ns_str_initWithString(void *self, SEL s, void *o) { (void) s; return consume(self, sh_CFStringCreateMutableCopy(NULL, 0, o)); }
static void *ns_str_initUtf8(void *self, SEL s, const char *t) { (void) s; return consume(self, t ? str_new_c(t) : NULL); }
static void *ns_str_initCstr(void *self, SEL s, const char *t, unsigned long enc) { (void) enc; return ns_str_initUtf8(self, s, t); }
static void *ns_str_initFormat(void *self, SEL s, void *fmt, ...) { (void) s; MAC_FSLOTS(fmt); return consume(self, str_fmt(fmt, slots)); }
static void *ns_str_initFormatArgs(void *self, SEL s, void *fmt, const uint64_t *args) { (void) s; return consume(self, str_fmt(fmt, MAC_VSLOTS(fmt, args))); }
static void *ns_str_initChars(void *self, SEL s, const uint16_t *u, unsigned long n) { (void) s; return consume(self, str_new_u16(u, (long) n)); }
static void *ns_str_initBytes(void *self, SEL s, const void *b, unsigned long n, unsigned long enc) {
    (void) s;
    if (enc == 10 || enc == 0x90000100) return consume(self, str_new_u16(b, (long) n / 2));
    return consume(self, str_from_bytes(b, (long) n));
}
static void *ns_str_initData(void *self, SEL s, struct cfdata *d, unsigned long enc) {
    return is_data(d) ? ns_str_initBytes(self, s, d->bytes, (unsigned long) d->len, enc) : consume(self, NULL);
}
static void *ns_str_initFile(void *self, SEL s, void *path, unsigned long enc, void **err) {
    void *r = ns_str_cl_file(NULL, s, path, enc, err);
    return consume(self, objc_retain(r));
}
static void *ns_str_initCap(void *self, SEL s, unsigned long n) { (void) n; return ns_str_init(self, s); }
/* 変えられる文字列 */
static int str_mutable(void *s) { return is_cf(s) && ((struct cfhdr *) s)->type == T_STR && ((struct cfhdr *) s)->rc > 0; }
static void ns_mstr_append(void *s, SEL c, void *o) { (void) c; if (str_mutable(s)) sh_CFStringAppend(s, o); }
static void ns_mstr_appendFormat(void *s, SEL c, void *fmt, ...) {
    (void) c;
    MAC_FSLOTS(fmt);
    void *t = str_fmt(fmt, slots);
    if (str_mutable(s)) sh_CFStringAppend(s, t);
    sh_CFRelease(t);
}
static void ns_mstr_set(void *s, SEL c, void *o) { (void) c; if (str_mutable(s)) sh_CFStringReplaceAll(s, o); }
static void str_replace_range(struct cfstr *s, NSRange r, const void *with) {
    if (!str_mutable(s)) return;
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    if (r.loc > (unsigned long) n) return;
    if (r.loc + r.len > (unsigned long) n) r.len = (unsigned long) n - r.loc;
    const uint16_t *w; long k;
    str_get(with, &w, &k);
    uint16_t *nu = malloc(sizeof(uint16_t) * (size_t) (n - (long) r.len + k) + 2);
    memcpy(nu, u, sizeof(uint16_t) * r.loc);
    memcpy(nu + r.loc, w, sizeof(uint16_t) * (size_t) k);
    memcpy(nu + r.loc + (unsigned long) k, u + r.loc + r.len, sizeof(uint16_t) * ((size_t) n - r.loc - r.len));
    free(s->u);
    s->u = nu;
    s->n = n - (long) r.len + k;
    free(s->u8);
    s->u8 = NULL;
}
static void ns_mstr_insert(void *s, SEL c, void *o, unsigned long i) { (void) c; str_replace_range(s, (NSRange) {i, 0}, o); }
static void ns_mstr_delete(void *s, SEL c, NSRange r) { (void) c; str_replace_range(s, r, &cf_empty_str); }
static void ns_mstr_replaceRange(void *s, SEL c, NSRange r, void *o) { (void) c; str_replace_range(s, r, o); }
static unsigned long ns_mstr_replaceOcc(void *s, SEL c, void *f, void *t, unsigned long opt, NSRange r) {
    (void) c; (void) opt; (void) r;
    if (!str_mutable(s)) return 0;
    void *n = str_replace(s, f, t);
    sh_CFStringReplaceAll(s, n);
    sh_CFRelease(n);
    return 1;
}

/* ---------------------------------------------------------------- NSNumber */

static void *num_i(long v) { return sh_CFNumberCreate(NULL, 4, &v); }
static void *num_d(double v) { return sh_CFNumberCreate(NULL, 6, &v); }
static void *num_b(long v) { return v ? (void *) &cf_true : (void *) &cf_false; }
static void *ns_num_bool(void *c, SEL s, int v) { (void) c; (void) s; return num_b((signed char) v); }
static void *ns_num_char(void *c, SEL s, int v) { (void) c; (void) s; return ar(num_i((signed char) v)); }
static void *ns_num_uchar(void *c, SEL s, int v) { (void) c; (void) s; return ar(num_i((unsigned char) v)); }
static void *ns_num_short(void *c, SEL s, int v) { (void) c; (void) s; return ar(num_i((short) v)); }
static void *ns_num_ushort(void *c, SEL s, int v) { (void) c; (void) s; return ar(num_i((unsigned short) v)); }
static void *ns_num_int(void *c, SEL s, int v) { (void) c; (void) s; return ar(num_i(v)); }
static void *ns_num_uint(void *c, SEL s, unsigned v) { (void) c; (void) s; return ar(num_i((long) v)); }
static void *ns_num_long(void *c, SEL s, long v) { (void) c; (void) s; return ar(num_i(v)); }
static void *ns_num_float(void *c, SEL s, float v) { (void) c; (void) s; return ar(num_d(v)); }
static void *ns_num_double(void *c, SEL s, double v) { (void) c; (void) s; return ar(num_d(v)); }
static void *ns_num_initInt(void *self, SEL s, int v) { (void) s; return consume(self, num_i(v)); }
static void *ns_num_initLong(void *self, SEL s, long v) { (void) s; return consume(self, num_i(v)); }
static void *ns_num_initDouble(void *self, SEL s, double v) { (void) s; return consume(self, num_d(v)); }
static void *ns_num_initFloat(void *self, SEL s, float v) { (void) s; return consume(self, num_d(v)); }
static void *ns_num_initBool(void *self, SEL s, int v) { (void) s; return consume(self, num_b((signed char) v)); }
static int64_t numI(const void *o) { int64_t i = 0; double d = 0; if (num_get(o, &d, &i)) return i; if (is_str(o)) return atoll(str_c(o)); return 0; }
static double numD(const void *o) { int64_t i = 0; double d = 0; if (num_get(o, &d, &i)) return d; if (is_str(o)) return atof(str_c(o)); return 0; }
static long ns_num_boolV(void *o, SEL s) { (void) s; return numD(o) != 0; }
static int ns_num_intV(void *o, SEL s) { (void) s; return (int) numI(o); }
static long ns_num_longV(void *o, SEL s) { (void) s; return (long) numI(o); }
static int ns_num_charV(void *o, SEL s) { (void) s; return (signed char) numI(o); }
static int ns_num_shortV(void *o, SEL s) { (void) s; return (short) numI(o); }
static float ns_num_floatV(void *o, SEL s) { (void) s; return (float) numD(o); }
static double ns_num_doubleV(void *o, SEL s) { (void) s; return numD(o); }
static void *ns_num_stringV(void *o, SEL s) { (void) s; char *d = cf_desc(o); void *r = str_new_c(d); free(d); return ar(r); }
static long ns_num_isEqual(void *o, SEL s, void *p) { (void) s; double a, b; return o == p || (num_get(o, &a, NULL) && num_get(p, &b, NULL) && a == b); }
static long ns_num_compare(void *o, SEL s, void *p) { (void) s; double a = numD(o), b = numD(p); return a < b ? -1 : a > b ? 1 : 0; }
static unsigned long ns_num_hash(void *o, SEL s) { (void) s; return (unsigned long) numI(o); }
static const char *ns_num_type(void *o, SEL s) {
    (void) s;
    if (cf_type(o) == T_BOOL) return "c";
    return ((const struct cfnum *) o)->isf ? "d" : "q";
}
static void *ns_self_copy(void *o, SEL s, void *z) { (void) s; (void) z; return objc_retain(o); }

/* ---------------------------------------------------------------- NSArray */

static int nonnil(const void *v, const char *what) {
    if (v) return 1;
    fprintf(stderr, "machorun: %s に nil は入れられません (飛ばします)\n", what);
    return 0;
}
static void *arr_from(const void *const *v, long n) {
    struct cfarr *a = arr_new(1);
    for (long i = 0; i < n; i++) if (nonnil(v[i], "NSArray")) arr_push(a, v[i]);
    return a;
}
static void *arr_from_slots(const void *first, const uint64_t *slots) {
    struct cfarr *a = arr_new(1);
    if (first) {
        arr_push(a, first);
        for (int i = 0; slots[i]; i++) arr_push(a, (void *) (uintptr_t) slots[i]);
    }
    return a;
}
static void *ns_arr_cl_array(void *c, SEL s) { (void) c; (void) s; return ar(arr_new(1)); }
static void *ns_arr_cl_obj(void *c, SEL s, void *o) { (void) c; (void) s; return ar(arr_from((const void *const *) &o, 1)); }
static void *ns_arr_cl_objs(void *c, SEL s, void *first, ...) { (void) c; (void) s; MAC_SLOTS(first); return ar(arr_from_slots(first, slots)); }
static void *ns_arr_cl_objsCount(void *c, SEL s, const void *const *v, unsigned long n) { (void) c; (void) s; return ar(arr_from(v, (long) n)); }
static void *ns_arr_cl_arr(void *c, SEL s, struct cfarr *o) { (void) c; (void) s; return ar(is_arr(o) ? arr_from((const void *const *) o->v, o->n) : arr_new(1)); }
static void *ns_arr_cl_cap(void *c, SEL s, unsigned long n) { (void) c; (void) s; (void) n; return ar(arr_new(1)); }
static void *ns_arr_init(void *self, SEL s) { (void) s; return is_ph(self) ? consume(self, arr_new(1)) : self; }
static void *ns_arr_initObjs(void *self, SEL s, void *first, ...) { (void) s; MAC_SLOTS(first); return consume(self, arr_from_slots(first, slots)); }
static void *ns_arr_initObjsCount(void *self, SEL s, const void *const *v, unsigned long n) { (void) s; return consume(self, arr_from(v, (long) n)); }
static void *ns_arr_initArr(void *self, SEL s, struct cfarr *o) { (void) s; return consume(self, is_arr(o) ? arr_from((const void *const *) o->v, o->n) : arr_new(1)); }
static void *ns_arr_initArrCopy(void *self, SEL s, struct cfarr *o, long cp) { (void) cp; return ns_arr_initArr(self, s, o); }
static void *ns_arr_initCap(void *self, SEL s, unsigned long n) { (void) n; return ns_arr_init(self, s); }
static unsigned long ns_arr_count(struct cfarr *a, SEL s) { (void) s; return is_arr(a) ? (unsigned long) a->n : 0; }
static void *ns_arr_at(struct cfarr *a, SEL s, unsigned long i) {
    (void) s;
    if (!is_arr(a) || i >= (unsigned long) a->n) {
        fprintf(stderr, "machorun: NSArray の範囲の外 (%lu 番目・数は %ld)\n", i, is_arr(a) ? a->n : 0);
        return NULL;
    }
    return a->v[i];
}
static void *ns_arr_first(struct cfarr *a, SEL s) { (void) s; return a->n ? a->v[0] : NULL; }
static void *ns_arr_last(struct cfarr *a, SEL s) { (void) s; return a->n ? a->v[a->n - 1] : NULL; }
static int obj_eq(const void *a, const void *b) { return a == b || (a && b && sh_CFEqual(a, b)); }
static unsigned long ns_arr_indexOf(struct cfarr *a, SEL s, void *o) {
    (void) s;
    for (long i = 0; i < a->n; i++) if (obj_eq(a->v[i], o)) return (unsigned long) i;
    return NSNotFound;
}
static unsigned long ns_arr_indexOfId(struct cfarr *a, SEL s, void *o) {
    (void) s;
    for (long i = 0; i < a->n; i++) if (a->v[i] == o) return (unsigned long) i;
    return NSNotFound;
}
static long ns_arr_contains(struct cfarr *a, SEL s, void *o) { return ns_arr_indexOf(a, s, o) != NSNotFound; }
struct fastenum { unsigned long state; void **items; unsigned long *mut; unsigned long extra[5]; };
static unsigned long fe_mut;
static unsigned long ns_arr_enum(struct cfarr *a, SEL s, struct fastenum *st, void **buf, unsigned long len) {
    (void) s; (void) buf; (void) len;
    if (st->state) return 0;
    st->state = 1;
    st->items = a->v;
    st->mut = &fe_mut;
    return (unsigned long) a->n;
}
static void *ns_arr_join(struct cfarr *a, SEL s, void *sep) {
    (void) s;
    struct cfstr *r = str_new_u16(NULL, 0);
    for (long i = 0; i < a->n; i++) {
        if (i) sh_CFStringAppend(r, sep);
        void *d = is_str(a->v[i]) ? a->v[i] : NULL;
        if (d) sh_CFStringAppend(r, d);
        else { char *t = objc_desc_c(a->v[i]); sh_CFStringAppendCString(r, t, 0x08000100); free(t); }
    }
    return ar(r);
}
static void *ns_arr_adding(struct cfarr *a, SEL s, void *o) {
    (void) s;
    struct cfarr *r = arr_from((const void *const *) a->v, a->n);
    if (nonnil(o, "NSArray")) arr_push(r, o);
    return ar(r);
}
static void *ns_arr_addingArr(struct cfarr *a, SEL s, struct cfarr *b) {
    (void) s;
    struct cfarr *r = arr_from((const void *const *) a->v, a->n);
    for (long i = 0; is_arr(b) && i < b->n; i++) arr_push(r, b->v[i]);
    return ar(r);
}
static void *ns_arr_sub(struct cfarr *a, SEL s, NSRange r) {
    (void) s;
    if (r.loc > (unsigned long) a->n) r.loc = (unsigned long) a->n;
    if (r.loc + r.len > (unsigned long) a->n) r.len = (unsigned long) a->n - r.loc;
    return ar(arr_from((const void *const *) a->v + r.loc, (long) r.len));
}
/* 並べ替え (安定したマージソート) */
typedef long (*cmpf)(const void *a, const void *b, const void *ctx);
static void msort(void **v, void **tmp, long n, cmpf f, const void *ctx) {
    if (n < 2) return;
    long m = n / 2;
    msort(v, tmp, m, f, ctx);
    msort(v + m, tmp, n - m, f, ctx);
    long i = 0, j = m, k = 0;
    while (i < m && j < n) tmp[k++] = f(v[j], v[i], ctx) < 0 ? v[j++] : v[i++];
    while (i < m) tmp[k++] = v[i++];
    while (j < n) tmp[k++] = v[j++];
    memcpy(v, tmp, sizeof(void *) * (size_t) n);
}
static void sort_arr(struct cfarr *a, cmpf f, const void *ctx) {
    void **tmp = malloc(sizeof(void *) * (size_t) (a->n + 1));
    msort(a->v, tmp, a->n, f, ctx);
    free(tmp);
}
static long cmp_sel(const void *a, const void *b, const void *ctx) { return (long) callL1(a, (SEL) ctx, b); }
static long cmp_blk(const void *a, const void *b, const void *ctx) { return (long) (intptr_t) blk_call2(ctx, a, b); }
struct cmpfn { long (*f)(const void *, const void *, void *); void *ctx; };
static long cmp_fn(const void *a, const void *b, const void *ctx) { const struct cmpfn *c = ctx; return c->f(a, b, c->ctx); }
static void *ns_arr_sortSel(struct cfarr *a, SEL s, SEL q) {
    (void) s;
    struct cfarr *r = arr_from((const void *const *) a->v, a->n);
    sort_arr(r, cmp_sel, q);
    return ar(r);
}
static void *ns_arr_sortBlk(struct cfarr *a, SEL s, void *b) {
    (void) s;
    struct cfarr *r = arr_from((const void *const *) a->v, a->n);
    sort_arr(r, cmp_blk, b);
    return ar(r);
}
static void *ns_arr_sortFn(struct cfarr *a, SEL s, long (*f)(const void *, const void *, void *), void *ctx) {
    (void) s;
    struct cfarr *r = arr_from((const void *const *) a->v, a->n);
    struct cmpfn c = {f, ctx};
    sort_arr(r, cmp_fn, &c);
    return ar(r);
}
static void ns_marr_sortSel(struct cfarr *a, SEL s, SEL q) { (void) s; sort_arr(a, cmp_sel, q); }
static void ns_marr_sortBlk(struct cfarr *a, SEL s, void *b) { (void) s; sort_arr(a, cmp_blk, b); }
static void ns_marr_sortFn(struct cfarr *a, SEL s, long (*f)(const void *, const void *, void *), void *ctx) {
    (void) s;
    struct cfmpfn_dummy { int x; };
    struct cmpfn c = {f, ctx};
    sort_arr(a, cmp_fn, &c);
}
static void ns_arr_each(struct cfarr *a, SEL s, void *b) {
    (void) s;
    signed char stop = 0;
    for (long i = 0; i < a->n && !stop; i++)
        ((void (*)(void *, void *, unsigned long, signed char *)) ((struct blk *) b)->invoke)(b, a->v[i], (unsigned long) i, &stop);
}
static void ns_arr_eachOpt(struct cfarr *a, SEL s, unsigned long opt, void *b) {
    (void) s;
    signed char stop = 0;
    if (opt & 2) {
        for (long i = a->n - 1; i >= 0 && !stop; i--)
            ((void (*)(void *, void *, unsigned long, signed char *)) ((struct blk *) b)->invoke)(b, a->v[i], (unsigned long) i, &stop);
    } else ns_arr_each(a, s, b);
}
static unsigned long ns_arr_indexPassing(struct cfarr *a, SEL s, void *b) {
    (void) s;
    signed char stop = 0;
    for (long i = 0; i < a->n && !stop; i++)
        if (((signed char (*)(void *, void *, unsigned long, signed char *)) ((struct blk *) b)->invoke)(b, a->v[i], (unsigned long) i, &stop)) return (unsigned long) i;
    return NSNotFound;
}
static void ns_arr_perform(struct cfarr *a, SEL s, SEL q) { (void) s; for (long i = 0; i < a->n; i++) call0(a->v[i], q); }
static void ns_arr_perform1(struct cfarr *a, SEL s, SEL q, void *o) { (void) s; for (long i = 0; i < a->n; i++) call1(a->v[i], q, o); }
static long ns_arr_isEqual(struct cfarr *a, SEL s, struct cfarr *b) {
    (void) s;
    if (a == b) return 1;
    if (!is_arr(b) || a->n != b->n) return 0;
    for (long i = 0; i < a->n; i++) if (!obj_eq(a->v[i], b->v[i])) return 0;
    return 1;
}
static void ns_arr_getObjs(struct cfarr *a, SEL s, void **buf, NSRange r) {
    (void) s;
    for (unsigned long i = 0; i < r.len && r.loc + i < (unsigned long) a->n; i++) buf[i] = a->v[r.loc + i];
}
static void *ns_arr_copy(struct cfarr *a, SEL s, void *z) { (void) s; (void) z; return arr_from((const void *const *) a->v, a->n); }
static void *ns_arr_valueForKey(struct cfarr *a, SEL s, void *key) {
    (void) s;
    struct cfarr *r = arr_new(1);
    SEL q = sel_intern(str_c(key));
    for (long i = 0; i < a->n; i++) { void *v = call0(a->v[i], q); arr_push(r, v ? v : (void *) &cf_null); }
    return ar(r);
}
/* 数え上げ (NSEnumerator) */
struct oenum { void *isa; struct cfarr *a; long i; int rev; };
static ocls *C_NSEnumerator;
static void *enum_make(struct cfarr *a, int rev) {
    struct oenum *e = class_createInstance_(C_NSEnumerator, 0);
    e->a = arr_from((const void *const *) a->v, a->n);
    e->rev = rev;
    e->i = rev ? a->n - 1 : 0;
    return ar(e);
}
static void *ns_enum_next(struct oenum *e, SEL s) {
    (void) s;
    if (e->rev ? e->i < 0 : e->i >= e->a->n) return NULL;
    void *v = e->a->v[e->i];
    e->i += e->rev ? -1 : 1;
    return v;
}
static void *ns_enum_all(struct oenum *e, SEL s) {
    (void) s;
    struct cfarr *r = arr_new(1);
    void *v;
    while ((v = ns_enum_next(e, s))) arr_push(r, v);
    return ar(r);
}
static void ns_enum_dealloc(struct oenum *e, SEL s) { (void) s; sh_CFRelease(e->a); objc_dispose(e); }
static unsigned long ns_enum_fast(struct oenum *e, SEL s, struct fastenum *st, void **buf, unsigned long len) {
    (void) s;
    unsigned long k = 0;
    void *v;
    while (k < len && (v = ns_enum_next(e, s))) buf[k++] = v;
    st->state = 1;
    st->items = buf;
    st->mut = &fe_mut;
    return k;
}
static void *ns_arr_objEnum(struct cfarr *a, SEL s) { (void) s; return enum_make(a, 0); }
static void *ns_arr_revEnum(struct cfarr *a, SEL s) { (void) s; return enum_make(a, 1); }
static void *ns_arr_revObjects(struct cfarr *a, SEL s) {
    (void) s;
    struct cfarr *r = arr_new(1);
    for (long i = a->n - 1; i >= 0; i--) arr_push(r, a->v[i]);
    return ar(r);
}
/* 変えられる配列 */
static void ns_marr_add(struct cfarr *a, SEL s, void *o) { (void) s; if (nonnil(o, "NSMutableArray")) sh_CFArrayAppendValue(a, o); }
static void ns_marr_addArr(struct cfarr *a, SEL s, struct cfarr *b) {
    (void) s;
    if (!is_arr(b)) return;
    long n = b->n;
    void **tmp = malloc(sizeof(void *) * (size_t) (n + 1));
    memcpy(tmp, b->v, sizeof(void *) * (size_t) n);
    for (long i = 0; i < n; i++) sh_CFArrayAppendValue(a, tmp[i]);
    free(tmp);
}
static void ns_marr_insert(struct cfarr *a, SEL s, void *o, unsigned long i) { (void) s; if (nonnil(o, "NSMutableArray")) sh_CFArrayInsertValueAtIndex(a, (long) i, o); }
static void ns_marr_removeAt(struct cfarr *a, SEL s, unsigned long i) { (void) s; sh_CFArrayRemoveValueAtIndex(a, (long) i); }
static void ns_marr_removeLast(struct cfarr *a, SEL s) { (void) s; if (a->n) sh_CFArrayRemoveValueAtIndex(a, a->n - 1); }
static void ns_marr_removeAll(struct cfarr *a, SEL s) { (void) s; sh_CFArrayRemoveAllValues(a); }
static void ns_marr_remove(struct cfarr *a, SEL s, void *o) {
    (void) s;
    objc_retain(o);
    for (long i = a->n - 1; i >= 0; i--) if (obj_eq(a->v[i], o)) sh_CFArrayRemoveValueAtIndex(a, i);
    objc_release(o);
}
static void ns_marr_removeId(struct cfarr *a, SEL s, void *o) {
    (void) s;
    for (long i = a->n - 1; i >= 0; i--) if (a->v[i] == o) sh_CFArrayRemoveValueAtIndex(a, i);
}
static void ns_marr_removeRange(struct cfarr *a, SEL s, NSRange r) {
    (void) s;
    for (unsigned long k = 0; k < r.len && r.loc < (unsigned long) a->n; k++) sh_CFArrayRemoveValueAtIndex(a, (long) r.loc);
}
static void ns_marr_removeArr(struct cfarr *a, SEL s, struct cfarr *b) {
    for (long i = 0; is_arr(b) && i < b->n; i++) ns_marr_remove(a, s, b->v[i]);
}
static void ns_marr_replace(struct cfarr *a, SEL s, unsigned long i, void *o) { (void) s; if (nonnil(o, "NSMutableArray")) sh_CFArraySetValueAtIndex(a, (long) i, o); }
static void ns_marr_setAt(struct cfarr *a, SEL s, void *o, unsigned long i) { ns_marr_replace(a, s, i, o); }
static void ns_marr_exchange(struct cfarr *a, SEL s, unsigned long i, unsigned long j) {
    (void) s;
    if (i < (unsigned long) a->n && j < (unsigned long) a->n) { void *t = a->v[i]; a->v[i] = a->v[j]; a->v[j] = t; }
}
static void ns_marr_setArr(struct cfarr *a, SEL s, struct cfarr *b) {
    (void) s;
    struct cfarr *t = is_arr(b) ? arr_from((const void *const *) b->v, b->n) : arr_new(1);
    sh_CFArrayRemoveAllValues(a);
    for (long i = 0; i < t->n; i++) arr_push(a, t->v[i]);
    sh_CFRelease(t);
}

/* ---------------------------------------------------------------- NSDictionary */

static void *dict_from(const void *const *v, const void *const *k, long n) {
    struct cfdict *d = dict_new(1);
    for (long i = 0; i < n; i++) if (k[i] && v[i]) dict_set(d, k[i], v[i]);
    return d;
}
static void *dict_from_slots(const void *first, const uint64_t *slots) {
    struct cfdict *d = dict_new(1);
    if (!first) return d;
    const void *v = first;
    for (int i = 0;; i += 2) {
        const void *k = (const void *) (uintptr_t) slots[i];
        if (!k) break;
        dict_set(d, k, v);
        v = (const void *) (uintptr_t) slots[i + 1];
        if (!v) break;
    }
    return d;
}
static void *ns_dict_cl_dict(void *c, SEL s) { (void) c; (void) s; return ar(dict_new(1)); }
static void *ns_dict_cl_objKey(void *c, SEL s, void *v, void *k) { (void) c; (void) s; return ar(dict_from((const void *const *) &v, (const void *const *) &k, 1)); }
static void *ns_dict_cl_objsKeysCount(void *c, SEL s, const void *const *v, const void *const *k, unsigned long n) {
    (void) c; (void) s;
    return ar(dict_from(v, k, (long) n));
}
static void *ns_dict_cl_objsAndKeys(void *c, SEL s, void *first, ...) { (void) c; (void) s; MAC_SLOTS(first); return ar(dict_from_slots(first, slots)); }
static void *ns_dict_cl_dictD(void *c, SEL s, struct cfdict *o) { (void) c; (void) s; return ar(is_dict(o) ? dict_copy(o) : dict_new(1)); }
static void *ns_dict_cl_objsKeys(void *c, SEL s, struct cfarr *v, struct cfarr *k) {
    (void) c; (void) s;
    long n = is_arr(v) && is_arr(k) ? (v->n < k->n ? v->n : k->n) : 0;
    return ar(dict_from(n ? (const void *const *) v->v : NULL, n ? (const void *const *) k->v : NULL, n));
}
static void *ns_dict_cl_cap(void *c, SEL s, unsigned long n) { (void) c; (void) s; (void) n; return ar(dict_new(1)); }
static void *ns_dict_init(void *self, SEL s) { (void) s; return is_ph(self) ? consume(self, dict_new(1)) : self; }
static void *ns_dict_initObjsKeysCount(void *self, SEL s, const void *const *v, const void *const *k, unsigned long n) { (void) s; return consume(self, dict_from(v, k, (long) n)); }
static void *ns_dict_initObjsAndKeys(void *self, SEL s, void *first, ...) { (void) s; MAC_SLOTS(first); return consume(self, dict_from_slots(first, slots)); }
static void *ns_dict_initDict(void *self, SEL s, struct cfdict *o) { (void) s; return consume(self, is_dict(o) ? dict_copy(o) : dict_new(1)); }
static void *ns_dict_initObjsKeys(void *self, SEL s, struct cfarr *v, struct cfarr *k) { void *r = ns_dict_cl_objsKeys(NULL, s, v, k); return consume(self, objc_retain(r)); }
static void *ns_dict_initCap(void *self, SEL s, unsigned long n) { (void) n; return ns_dict_init(self, s); }
static unsigned long ns_dict_count(struct cfdict *d, SEL s) { (void) s; return (unsigned long) d->n; }
static void *ns_dict_get(struct cfdict *d, SEL s, void *k) { (void) s; return k ? (void *) dict_get(d, k) : NULL; }
static void *ns_dict_keys(struct cfdict *d, SEL s) { (void) s; return ar(arr_from((const void *const *) d->k, d->n)); }
static void *ns_dict_vals(struct cfdict *d, SEL s) { (void) s; return ar(arr_from((const void *const *) d->v, d->n)); }
static void *ns_dict_keysFor(struct cfdict *d, SEL s, void *o) {
    (void) s;
    struct cfarr *r = arr_new(1);
    for (long i = 0; i < d->n; i++) if (obj_eq(d->v[i], o)) arr_push(r, d->k[i]);
    return ar(r);
}
static unsigned long ns_dict_enum(struct cfdict *d, SEL s, struct fastenum *st, void **buf, unsigned long len) {
    (void) s; (void) buf; (void) len;
    if (st->state) return 0;
    st->state = 1;
    st->items = d->k;
    st->mut = &fe_mut;
    return (unsigned long) d->n;
}
static void *ns_dict_keyEnum(struct cfdict *d, SEL s) {
    (void) s;
    struct cfarr *a = arr_from((const void *const *) d->k, d->n);
    void *e = enum_make(a, 0);
    sh_CFRelease(a);
    return e;
}
static void *ns_dict_objEnum(struct cfdict *d, SEL s) {
    (void) s;
    struct cfarr *a = arr_from((const void *const *) d->v, d->n);
    void *e = enum_make(a, 0);
    sh_CFRelease(a);
    return e;
}
static void ns_dict_each(struct cfdict *d, SEL s, void *b) {
    (void) s;
    signed char stop = 0;
    struct cfarr *k = arr_from((const void *const *) d->k, d->n), *v = arr_from((const void *const *) d->v, d->n);
    for (long i = 0; i < k->n && !stop; i++)
        ((void (*)(void *, void *, void *, signed char *)) ((struct blk *) b)->invoke)(b, k->v[i], v->v[i], &stop);
    sh_CFRelease(k);
    sh_CFRelease(v);
}
static long ns_dict_isEqual(struct cfdict *a, SEL s, struct cfdict *b) {
    (void) s;
    if (a == b) return 1;
    if (!is_dict(b) || a->n != b->n) return 0;
    for (long i = 0; i < a->n; i++) if (!obj_eq(a->v[i], dict_get(b, a->k[i]))) return 0;
    return 1;
}
static void *ns_dict_copy(struct cfdict *d, SEL s, void *z) { (void) s; (void) z; return dict_copy(d); }
static void ns_mdict_set(struct cfdict *d, SEL s, void *v, void *k) {
    (void) s;
    if (!k) return;
    if (!v) { sh_CFDictionaryRemoveValue(d, k); return; }
    void *kc = is_str(k) && !is_cconst(k) ? sh_CFStringCreateCopy(NULL, k) : objc_retain(k);
    dict_set(d, kc, v);
    objc_release(kc);
}
static void ns_mdict_remove(struct cfdict *d, SEL s, void *k) { (void) s; if (k) sh_CFDictionaryRemoveValue(d, k); }
static void ns_mdict_removeAll(struct cfdict *d, SEL s) { (void) s; sh_CFDictionaryRemoveAllValues(d); }
static void ns_mdict_addEntries(struct cfdict *d, SEL s, struct cfdict *o) {
    (void) s;
    for (long i = 0; is_dict(o) && i < o->n; i++) dict_set(d, o->k[i], o->v[i]);
}
static void ns_mdict_removeKeys(struct cfdict *d, SEL s, struct cfarr *k) {
    (void) s;
    for (long i = 0; is_arr(k) && i < k->n; i++) sh_CFDictionaryRemoveValue(d, k->v[i]);
}

/* ---------------------------------------------------------------- NSSet (配列で持つ) */

struct oset { void *isa; struct cfarr *a; };
static ocls *C_NSSet, *C_NSMutableSet;
static void *set_make(ocls *c) { struct oset *s = class_createInstance_(c, 0); s->a = arr_new(1); return s; }
static void set_add(struct oset *s, const void *o) {
    if (!o) return;
    for (long i = 0; i < s->a->n; i++) if (obj_eq(s->a->v[i], o)) return;
    arr_push(s->a, o);
}
static void *set_init_ph(void *self) { void *s = set_make(obj_class(self) == C_NSSet ? C_NSSet : C_NSMutableSet); objc_release(self); return s; }
static void *ns_set_cl_set(ocls *c, SEL s) { (void) s; return ar(set_make(c)); }
static void *ns_set_cl_obj(ocls *c, SEL s, void *o) { (void) s; struct oset *r = set_make(c); set_add(r, o); return ar(r); }
static void *ns_set_cl_objs(ocls *c, SEL s, void *first, ...) {
    (void) s;
    MAC_SLOTS(first);
    struct oset *r = set_make(c);
    if (first) { set_add(r, first); for (int i = 0; slots[i]; i++) set_add(r, (void *) (uintptr_t) slots[i]); }
    return ar(r);
}
static void *ns_set_cl_arr(ocls *c, SEL s, struct cfarr *a) { (void) s; struct oset *r = set_make(c); for (long i = 0; is_arr(a) && i < a->n; i++) set_add(r, a->v[i]); return ar(r); }
static void *ns_set_cl_objsCount(ocls *c, SEL s, void **v, unsigned long n) { (void) s; struct oset *r = set_make(c); for (unsigned long i = 0; i < n; i++) set_add(r, v[i]); return ar(r); }
static void *ns_set_init(void *self, SEL s) { (void) s; return obj_kind(self) == K_OBJ && !((struct oset *) self)->a ? set_init_ph(self) : self; }
static void *ns_set_initArr(void *self, SEL s, struct cfarr *a) {
    struct oset *r = ns_set_init(self, s);
    for (long i = 0; is_arr(a) && i < a->n; i++) set_add(r, a->v[i]);
    return r;
}
static void *ns_set_initCap(void *self, SEL s, unsigned long n) { (void) n; return ns_set_init(self, s); }
static unsigned long ns_set_count(struct oset *s, SEL c) { (void) c; return s->a ? (unsigned long) s->a->n : 0; }
static void *ns_set_member(struct oset *s, SEL c, void *o) {
    (void) c;
    for (long i = 0; s->a && i < s->a->n; i++) if (obj_eq(s->a->v[i], o)) return s->a->v[i];
    return NULL;
}
static long ns_set_contains(struct oset *s, SEL c, void *o) { return ns_set_member(s, c, o) != NULL; }
static void *ns_set_all(struct oset *s, SEL c) { (void) c; return ar(arr_from((const void *const *) s->a->v, s->a->n)); }
static void *ns_set_any(struct oset *s, SEL c) { (void) c; return s->a->n ? s->a->v[0] : NULL; }
static unsigned long ns_set_enum(struct oset *s, SEL c, struct fastenum *st, void **b, unsigned long l) { return ns_arr_enum(s->a, c, st, b, l); }
static void *ns_set_objEnum(struct oset *s, SEL c) { (void) c; return enum_make(s->a, 0); }
static void ns_set_add(struct oset *s, SEL c, void *o) { (void) c; set_add(s, o); }
static void ns_set_addArr(struct oset *s, SEL c, struct cfarr *a) { (void) c; for (long i = 0; is_arr(a) && i < a->n; i++) set_add(s, a->v[i]); }
static void ns_set_remove(struct oset *s, SEL c, void *o) { ns_marr_remove(s->a, c, o); }
static void ns_set_removeAll(struct oset *s, SEL c) { (void) c; sh_CFArrayRemoveAllValues(s->a); }
static void ns_set_each(struct oset *s, SEL c, void *b) {
    (void) c;
    signed char stop = 0;
    for (long i = 0; i < s->a->n && !stop; i++) ((void (*)(void *, void *, signed char *)) ((struct blk *) b)->invoke)(b, s->a->v[i], &stop);
}
static void *ns_set_copy(struct oset *s, SEL c, void *z) { (void) c; (void) z; struct oset *r = set_make(obj_class(s)); for (long i = 0; i < s->a->n; i++) arr_push(r->a, s->a->v[i]); return r; }
static void *ns_set_mcopy(struct oset *s, SEL c, void *z) { (void) c; (void) z; struct oset *r = set_make(C_NSMutableSet); for (long i = 0; i < s->a->n; i++) arr_push(r->a, s->a->v[i]); return r; }
static void ns_set_dealloc(struct oset *s, SEL c) { (void) c; sh_CFRelease(s->a); objc_dispose(s); }
static void *ns_set_desc(struct oset *s, SEL c) { (void) c; char *d = cf_desc(s->a); void *r = str_new_c(d); free(d); return ar(r); }

/* ---------------------------------------------------------------- NSData */

static void *ns_data_cl_data(void *c, SEL s) { (void) c; (void) s; return ar(cfdata_make(NULL, 0)); }
static void *ns_data_cl_bytes(void *c, SEL s, const void *b, unsigned long n) { (void) c; (void) s; return ar(cfdata_make(b, (long) n)); }
static void *ns_data_cl_bytesNC(void *c, SEL s, void *b, unsigned long n) { (void) c; (void) s; return ar(cfdata_make(b, (long) n)); }
static void *ns_data_cl_bytesNCF(void *c, SEL s, void *b, unsigned long n, long fr) {
    (void) c; (void) s;
    void *r = cfdata_make(b, (long) n);
    if (fr) free(b);
    return ar(r);
}
static void *ns_data_cl_file(void *c, SEL s, void *path) { (void) c; (void) s; void *d = read_all(str_c(path), NULL); return d ? ar(d) : NULL; }
static void *ns_data_cl_url(void *c, SEL s, struct cfurl *u) { (void) c; (void) s; void *d = is_url(u) ? read_all(u->path, NULL) : NULL; return d ? ar(d) : NULL; }
static void *ns_data_cl_data2(void *c, SEL s, struct cfdata *o) { (void) c; (void) s; return ar(is_data(o) ? cfdata_make(o->bytes, o->len) : cfdata_make(NULL, 0)); }
static void *ns_data_cl_len(void *c, SEL s, unsigned long n) { (void) c; (void) s; struct cfdata *d = cfdata_make(NULL, 0); cfdata_append(d, NULL, (long) n); return ar(d); }
static void *ns_data_cl_cap(void *c, SEL s, unsigned long n) { (void) c; (void) s; (void) n; return ar(cfdata_make(NULL, 0)); }
static void *ns_data_init(void *self, SEL s) { (void) s; return is_ph(self) ? consume(self, cfdata_make(NULL, 0)) : self; }
static void *ns_data_initBytes(void *self, SEL s, const void *b, unsigned long n) { (void) s; return consume(self, cfdata_make(b, (long) n)); }
static void *ns_data_initBytesNCF(void *self, SEL s, void *b, unsigned long n, long fr) { void *r = cfdata_make(b, (long) n); (void) s; if (fr) free(b); return consume(self, r); }
static void *ns_data_initFile(void *self, SEL s, void *path) { (void) s; return consume(self, read_all(str_c(path), NULL)); }
static void *ns_data_initURL(void *self, SEL s, struct cfurl *u) { (void) s; return consume(self, is_url(u) ? read_all(u->path, NULL) : NULL); }
static void *ns_data_initData(void *self, SEL s, struct cfdata *o) { (void) s; return consume(self, is_data(o) ? cfdata_make(o->bytes, o->len) : cfdata_make(NULL, 0)); }
static void *ns_data_initLen(void *self, SEL s, unsigned long n) { (void) s; struct cfdata *d = cfdata_make(NULL, 0); cfdata_append(d, NULL, (long) n); return consume(self, d); }
static const void *ns_data_bytes(struct cfdata *d, SEL s) { (void) s; return d->bytes; }
static unsigned long ns_data_len(struct cfdata *d, SEL s) { (void) s; return (unsigned long) d->len; }
static void ns_data_getBytes(struct cfdata *d, SEL s, void *b, unsigned long n) { (void) s; memcpy(b, d->bytes, n < (unsigned long) d->len ? n : (unsigned long) d->len); }
static void ns_data_getBytesR(struct cfdata *d, SEL s, void *b, NSRange r) {
    (void) s;
    if (r.loc >= (unsigned long) d->len) return;
    if (r.loc + r.len > (unsigned long) d->len) r.len = (unsigned long) d->len - r.loc;
    memcpy(b, d->bytes + r.loc, r.len);
}
static void *ns_data_sub(struct cfdata *d, SEL s, NSRange r) {
    (void) s;
    if (r.loc > (unsigned long) d->len) r.loc = (unsigned long) d->len;
    if (r.loc + r.len > (unsigned long) d->len) r.len = (unsigned long) d->len - r.loc;
    return ar(cfdata_make(d->bytes + r.loc, (long) r.len));
}
static long ns_data_isEqual(struct cfdata *d, SEL s, void *o) { (void) s; return sh_CFEqual(d, o); }
static long ns_data_write(struct cfdata *d, SEL s, void *path, long atom) { (void) s; (void) atom; return write_file(str_c(path), d->bytes, (size_t) d->len); }
static long ns_data_writeURL(struct cfdata *d, SEL s, struct cfurl *u, long atom) { (void) s; (void) atom; return is_url(u) && write_file(u->path, d->bytes, (size_t) d->len); }
static long ns_data_writeOpt(struct cfdata *d, SEL s, void *path, unsigned long opt, void **err) { (void) opt; if (err) *err = NULL; return ns_data_write(d, s, path, 0); }
static const char b64c[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void *ns_data_b64(struct cfdata *d, SEL s, unsigned long opt) {
    (void) s; (void) opt;
    size_t n = (size_t) d->len, k = 0;
    char *o = malloc((n + 2) / 3 * 4 + 1);
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t) d->bytes[i] << 16 | (i + 1 < n ? (uint32_t) d->bytes[i + 1] << 8 : 0) | (i + 2 < n ? d->bytes[i + 2] : 0);
        o[k++] = b64c[v >> 18 & 63];
        o[k++] = b64c[v >> 12 & 63];
        o[k++] = i + 1 < n ? b64c[v >> 6 & 63] : '=';
        o[k++] = i + 2 < n ? b64c[v & 63] : '=';
    }
    o[k] = 0;
    void *r = str_new_c(o);
    free(o);
    return ar(r);
}
static void *ns_data_initB64(void *self, SEL s, void *str, unsigned long opt) {
    (void) s; (void) opt;
    const char *t = str_c(str);
    struct cfdata *d = cfdata_make(NULL, 0);
    uint32_t acc = 0;
    int bits = 0;
    for (; *t; t++) {
        const char *p = strchr(b64c, *t);
        if (!p || !*t) continue;
        acc = acc << 6 | (uint32_t) (p - b64c);
        bits += 6;
        if (bits >= 8) { bits -= 8; uint8_t b = (uint8_t) (acc >> bits); cfdata_append(d, &b, 1); }
    }
    return consume(self, d);
}
static void *ns_data_desc(struct cfdata *d, SEL s) {
    (void) s;
    size_t n = (size_t) d->len > 64 ? 64 : (size_t) d->len;
    char *o = malloc(n * 2 + n / 4 + 16);
    size_t k = 0;
    o[k++] = '<';
    for (size_t i = 0; i < n; i++) { if (i && i % 4 == 0) o[k++] = ' '; k += (size_t) sprintf(o + k, "%02x", d->bytes[i]); }
    if ((size_t) d->len > n) { strcpy(o + k, " ..."); k += 4; }
    o[k++] = '>';
    o[k] = 0;
    void *r = str_new_c(o);
    free(o);
    return ar(r);
}
static void *ns_data_copy(struct cfdata *d, SEL s, void *z) { (void) s; (void) z; return cfdata_make(d->bytes, d->len); }
static void *ns_mdata_bytes(struct cfdata *d, SEL s) { (void) s; return d->bytes; }
static void ns_mdata_append(struct cfdata *d, SEL s, const void *b, unsigned long n) { (void) s; cfdata_append(d, b, (long) n); }
static void ns_mdata_appendData(struct cfdata *d, SEL s, struct cfdata *o) { (void) s; if (is_data(o)) { struct cfdata *t = cfdata_make(o->bytes, o->len); cfdata_append(d, t->bytes, t->len); sh_CFRelease(t); } }
static void ns_mdata_setLen(struct cfdata *d, SEL s, unsigned long n) { (void) s; sh_CFDataSetLength(d, (long) n); }
static void ns_mdata_incLen(struct cfdata *d, SEL s, unsigned long n) { (void) s; cfdata_append(d, NULL, (long) n); }
static void ns_mdata_replace(struct cfdata *d, SEL s, NSRange r, const void *b) {
    (void) s;
    if (r.loc + r.len > (unsigned long) d->len) sh_CFDataSetLength(d, (long) (r.loc + r.len));
    memcpy(d->bytes + r.loc, b, r.len);
}
static void ns_mdata_reset(struct cfdata *d, SEL s, NSRange r) {
    (void) s;
    if (r.loc + r.len > (unsigned long) d->len) sh_CFDataSetLength(d, (long) (r.loc + r.len));
    memset(d->bytes + r.loc, 0, r.len);
}

/* ---------------------------------------------------------------- NSURL */

static void *ns_url_cl_file(void *c, SEL s, void *path) { (void) c; (void) s; return ar(url_new(str_c(path), 0)); }
static void *ns_url_cl_fileDir(void *c, SEL s, void *path, long dir) { (void) c; (void) s; return ar(url_new(str_c(path), (int) dir)); }
static void *ns_url_cl_str(void *c, SEL s, void *str) { (void) c; (void) s; return str ? ar(sh_CFURLCreateWithString(NULL, str, NULL)) : NULL; }
static void *ns_url_cl_strRel(void *c, SEL s, void *str, void *base) { (void) c; (void) s; return str ? ar(sh_CFURLCreateWithString(NULL, str, base)) : NULL; }
static void *ns_url_initFile(void *self, SEL s, void *path) { (void) s; return consume(self, url_new(str_c(path), 0)); }
static void *ns_url_initStr(void *self, SEL s, void *str) { (void) s; return consume(self, str ? sh_CFURLCreateWithString(NULL, str, NULL) : NULL); }
static void *ns_url_path(struct cfurl *u, SEL s) { (void) s; return ar(str_new_c(u->path)); }
static void *ns_url_abs(struct cfurl *u, SEL s) { (void) s; return (void *) sh_CFURLGetString(u); }
static const char *ns_url_fsr(struct cfurl *u, SEL s) { (void) s; return u->path; }
static void *ns_url_last(struct cfurl *u, SEL s) { return ns_str_lastPath(ns_url_path(u, s), s); }
static void *ns_url_ext(struct cfurl *u, SEL s) { return ns_str_ext(ns_url_path(u, s), s); }
static void *ns_url_addPath(struct cfurl *u, SEL s, void *p) { return ar(url_new(str_c(ns_str_addPath(ns_url_path(u, s), s, p)), 0)); }
static void *ns_url_delLast(struct cfurl *u, SEL s) { return ar(url_new(str_c(ns_str_delLast(ns_url_path(u, s), s)), 1)); }
static void *ns_url_addExt(struct cfurl *u, SEL s, void *e) { return ar(url_new(str_c(ns_str_addExt(ns_url_path(u, s), s, e)), 0)); }
static void *ns_url_scheme(struct cfurl *u, SEL s) { (void) u; (void) s; return ar(str_new_c("file")); }
static long ns_url_isEqual(struct cfurl *u, SEL s, void *o) { (void) s; return sh_CFEqual(u, o); }

/* ---------------------------------------------------------------- 飾り付きの文字列・段落の形 */

static void *ns_astr_initStr(void *self, SEL s, void *str) { (void) s; return consume(self, astr_new(str, NULL)); }
static void *ns_astr_initStrAttrs(void *self, SEL s, void *str, struct cfdict *a) { (void) s; return consume(self, astr_new(str, a)); }
static void *ns_astr_initAStr(void *self, SEL s, struct cfastr *o) { (void) s; return consume(self, is_astr(o) ? sh_CFAttributedStringCreateMutableCopy(NULL, 0, o) : astr_new(NULL, NULL)); }
static void *ns_astr_init(void *self, SEL s) { (void) s; return is_ph(self) ? consume(self, astr_new(NULL, NULL)) : self; }
static void *ns_astr_string(struct cfastr *x, SEL s) { (void) s; return x->s; }
static unsigned long ns_astr_len(struct cfastr *x, SEL s) { (void) s; return (unsigned long) x->s->n; }
static void *ns_astr_attrsAt(struct cfastr *x, SEL s, unsigned long i, NSRange *eff) {
    (void) s;
    CFRange r;
    const void *d = sh_CFAttributedStringGetAttributes(x, (long) i, &r);
    if (eff) { eff->loc = (unsigned long) r.loc; eff->len = (unsigned long) r.len; }
    return d ? (void *) d : ar(dict_new(1));
}
static void *ns_astr_attrAt(struct cfastr *x, SEL s, void *k, unsigned long i, NSRange *eff) {
    (void) s;
    CFRange r;
    const void *v = sh_CFAttributedStringGetAttribute(x, (long) i, k, &r);
    if (eff) { eff->loc = (unsigned long) r.loc; eff->len = (unsigned long) r.len; }
    return (void *) v;
}
static void *ns_astr_copy(struct cfastr *x, SEL s, void *z) { (void) s; (void) z; return sh_CFAttributedStringCreateMutableCopy(NULL, 0, x); }
static CFRange cfr(NSRange r) { CFRange c = {(long) r.loc, (long) r.len}; return c; }
static void ns_mastr_addAttr(struct cfastr *x, SEL s, void *k, void *v, NSRange r) { (void) s; sh_CFAttributedStringSetAttribute(x, cfr(r), k, v); }
static void ns_mastr_addAttrs(struct cfastr *x, SEL s, struct cfdict *d, NSRange r) { (void) s; sh_CFAttributedStringSetAttributes(x, cfr(r), d, 0); }
static void ns_mastr_setAttrs(struct cfastr *x, SEL s, struct cfdict *d, NSRange r) { (void) s; sh_CFAttributedStringSetAttributes(x, cfr(r), d, 1); }
static void ns_mastr_removeAttr(struct cfastr *x, SEL s, void *k, NSRange r) { (void) s; sh_CFAttributedStringRemoveAttribute(x, cfr(r), k); }
static void ns_mastr_replace(struct cfastr *x, SEL s, NSRange r, void *str) { (void) s; sh_CFAttributedStringReplaceString(x, cfr(r), str); }
static void ns_mastr_appendA(struct cfastr *x, SEL s, struct cfastr *o) {
    (void) s;
    if (!is_astr(o)) return;
    long at = x->s->n, n = o->s->n;
    struct cfastr *c = sh_CFAttributedStringCreateMutableCopy(NULL, 0, o);
    sh_CFAttributedStringReplaceString(x, (CFRange) {at, 0}, c->s);
    for (long i = 0; i < n; i++) { sh_CFRelease(x->a[at + i]); x->a[at + i] = cf_retain(c->a[i]); }
    sh_CFRelease(c);
}
static void ns_mastr_append(struct cfastr *x, SEL s, void *str) { (void) s; sh_CFAttributedStringReplaceString(x, (CFRange) {x->s->n, 0}, str); }
static void ns_mastr_setStr(struct cfastr *x, SEL s, struct cfastr *o) {
    (void) s;
    sh_CFAttributedStringReplaceString(x, (CFRange) {0, x->s->n}, is_astr(o) ? o->s : (void *) &cf_empty_str);
    if (is_astr(o)) for (long i = 0; i < o->s->n; i++) { sh_CFRelease(x->a[i]); x->a[i] = cf_retain(o->a[i]); }
}

/* 揃え: Mac の NSTextAlignment (左 0・右 1・中 2) と CoreText (左 0・中 1・右 2) は違う */
static int align_from_ns(long a) { return a == 1 ? 2 : a == 2 ? 1 : (int) a; }
static long align_to_ns(int a) { return a == 1 ? 2 : a == 2 ? 1 : a; }
static void *ns_ps_default(void *c, SEL s) { (void) c; (void) s; return ar(sh_CTParagraphStyleCreate(NULL, 0)); }
static void *ns_ps_init(void *self, SEL s) { (void) s; return is_ph(self) ? consume(self, sh_CTParagraphStyleCreate(NULL, 0)) : self; }
static void *ns_ps_copy(struct ctps *p, SEL s, void *z) {
    (void) s; (void) z;
    struct ctps *n = sh_CTParagraphStyleCreate(NULL, 0);
    memcpy((char *) n + sizeof(struct cfhdr), (char *) p + sizeof(struct cfhdr), sizeof(*p) - sizeof(struct cfhdr));
    return n;
}
static long ns_ps_align(struct ctps *p, SEL s) { (void) s; return align_to_ns(p->align); }
static void ns_ps_setAlign(struct ctps *p, SEL s, long a) { (void) s; p->align = align_from_ns(a); }
static void ns_ps_setLB(struct ctps *p, SEL s, long a) { (void) s; p->lbmode = (int) a; }
static long ns_ps_lb(struct ctps *p, SEL s) { (void) s; return p->lbmode; }
#define PS_D(name, field) \
    static double ns_ps_##name(struct ctps *p, SEL s) { (void) s; return p->field; } \
    static void ns_ps_set_##name(struct ctps *p, SEL s, double v) { (void) s; p->field = v; }
PS_D(lineSpacing, adjust)
PS_D(paraSpacing, after)
PS_D(paraSpacingBefore, before)
PS_D(firstIndent, first)
PS_D(headIndent, head)
PS_D(tailIndent, tail)
PS_D(lineMult, mult)
PS_D(minLine, minh)
PS_D(maxLine, maxh)
PS_D(tabInterval, tabint)

/* ---------------------------------------------------------------- NSDate・NSTimer・NSRunLoop・NSThread */

struct odate { void *isa; double t; };
static ocls *C_NSDate;
static double ref_now(void) { return sh_CFAbsoluteTimeGetCurrent(); }
static void *date_make(double t) { struct odate *d = class_createInstance_(C_NSDate, 0); d->t = t; return d; }
static void *ns_date_cl_date(void *c, SEL s) { (void) c; (void) s; return ar(date_make(ref_now())); }
static void *ns_date_cl_sinceNow(void *c, SEL s, double v) { (void) c; (void) s; return ar(date_make(ref_now() + v)); }
static void *ns_date_cl_since1970(void *c, SEL s, double v) { (void) c; (void) s; return ar(date_make(v - 978307200.0)); }
static void *ns_date_cl_sinceRef(void *c, SEL s, double v) { (void) c; (void) s; return ar(date_make(v)); }
static void *ns_date_cl_future(void *c, SEL s) { (void) c; (void) s; return ar(date_make(63113904000.0)); }
static void *ns_date_cl_past(void *c, SEL s) { (void) c; (void) s; return ar(date_make(-63114076800.0)); }
static double ns_date_cl_refNow(void *c, SEL s) { (void) c; (void) s; return ref_now(); }
static void *ns_date_init(struct odate *d, SEL s) { (void) s; d->t = ref_now(); return d; }
static void *ns_date_initSinceNow(struct odate *d, SEL s, double v) { (void) s; d->t = ref_now() + v; return d; }
static void *ns_date_initSince1970(struct odate *d, SEL s, double v) { (void) s; d->t = v - 978307200.0; return d; }
static void *ns_date_initSinceRef(struct odate *d, SEL s, double v) { (void) s; d->t = v; return d; }
static double ns_date_ref(struct odate *d, SEL s) { (void) s; return d->t; }
static double ns_date_1970(struct odate *d, SEL s) { (void) s; return d->t + 978307200.0; }
static double ns_date_sinceNow(struct odate *d, SEL s) { (void) s; return d->t - ref_now(); }
static double ns_date_since(struct odate *d, SEL s, struct odate *o) { (void) s; return o ? d->t - o->t : 0; }
static void *ns_date_adding(struct odate *d, SEL s, double v) { (void) s; return ar(date_make(d->t + v)); }
static long ns_date_compare(struct odate *d, SEL s, struct odate *o) { (void) s; return d->t < o->t ? -1 : d->t > o->t ? 1 : 0; }
static long ns_date_isEqual(struct odate *d, SEL s, struct odate *o) { (void) s; return o && obj_class(o) == C_NSDate && o->t == d->t; }
static void *ns_date_earlier(struct odate *d, SEL s, struct odate *o) { (void) s; return o && o->t < d->t ? (void *) o : (void *) d; }
static void *ns_date_later(struct odate *d, SEL s, struct odate *o) { (void) s; return o && o->t > d->t ? (void *) o : (void *) d; }
static void *ns_date_desc(struct odate *d, SEL s) {
    (void) s;
    time_t t = (time_t) (d->t + 978307200.0);
    struct tm tm;
    gmtime_r(&t, &tm);
    char b[64];
    strftime(b, sizeof(b), "%Y-%m-%d %H:%M:%S +0000", &tm);
    return ar(str_new_c(b));
}
static double date_val(const void *d) { return d && obj_class(d) == C_NSDate ? ((const struct odate *) d)->t : 1e300; }

struct otimer { void *isa; struct rtimer *rt; void *target; SEL sel; void *info; void *block; double interval; int repeats, scheduled; };
static ocls *C_NSTimer;
static void timer_fire_cb(void *p) {
    struct otimer *t = p;
    objc_retain(t);
    if (t->block) ((void (*)(void *, void *)) ((struct blk *) t->block)->invoke)(t->block, t);
    else if (t->target) ((void (*)(void *, SEL, void *)) objc_imp(t->target, t->sel))(t->target, t->sel, t);
    if (!t->repeats && t->rt) { t->rt = NULL; objc_release(t); }
    objc_release(t);
}
static struct otimer *timer_make(double iv, void *target, SEL sel, void *info, int rep, void *blk) {
    struct otimer *t = class_createInstance_(C_NSTimer, 0);
    t->interval = iv;
    t->target = objc_retain(target);
    t->sel = sel;
    t->info = objc_retain(info);
    t->block = blk ? sh_Block_copy(blk) : NULL;
    t->repeats = rep;
    return t;
}
static void timer_schedule(struct otimer *t, double delay) {
    if (t->rt) return;
    objc_retain(t); /* 輪が持つ */
    t->rt = rl_timer(delay, t->interval > 0.0001 ? t->interval : 0.0001, t->repeats, timer_fire_cb, t);
}
static void *ns_timer_cl_sched(void *c, SEL s, double iv, void *target, SEL sel, void *info, int rep) {
    (void) c; (void) s;
    struct otimer *t = timer_make(iv, target, sel, info, (signed char) rep, NULL);
    timer_schedule(t, iv);
    return ar(t);
}
static void *ns_timer_cl_schedBlk(void *c, SEL s, double iv, int rep, void *blk) {
    (void) c; (void) s;
    struct otimer *t = timer_make(iv, NULL, NULL, NULL, (signed char) rep, blk);
    timer_schedule(t, iv);
    return ar(t);
}
static void *ns_timer_cl_make(void *c, SEL s, double iv, void *target, SEL sel, void *info, int rep) {
    (void) c; (void) s;
    return ar(timer_make(iv, target, sel, info, (signed char) rep, NULL));
}
static void *ns_timer_cl_makeBlk(void *c, SEL s, double iv, int rep, void *blk) { (void) c; (void) s; return ar(timer_make(iv, NULL, NULL, NULL, (signed char) rep, blk)); }
static void ns_timer_invalidate(struct otimer *t, SEL s) {
    (void) s;
    if (t->rt) { t->rt->valid = 0; t->rt = NULL; objc_release(t); }
}
static void ns_timer_fire(struct otimer *t, SEL s) { (void) s; objc_retain(t); timer_fire_cb(t); }
static long ns_timer_valid(struct otimer *t, SEL s) { (void) s; return t->rt != NULL; }
static void *ns_timer_info(struct otimer *t, SEL s) { (void) s; return t->info; }
static double ns_timer_interval(struct otimer *t, SEL s) { (void) s; return t->interval; }
static void ns_timer_dealloc(struct otimer *t, SEL s) {
    (void) s;
    objc_release(t->target);
    objc_release(t->info);
    if (t->block) sh_Block_release(t->block);
    objc_dispose(t);
}
static void ns_timer_setTol(struct otimer *t, SEL s, double v) { (void) t; (void) s; (void) v; }
static void *ns_timer_fireDate(struct otimer *t, SEL s) { (void) s; return ar(date_make(t->rt ? ref_now() + (t->rt->fire - now_sec()) : ref_now())); }
static void ns_timer_setFireDate(struct otimer *t, SEL s, void *d) { (void) s; if (t->rt) t->rt->fire = now_sec() + (date_val(d) - ref_now()); }

/* 遅らせて呼ぶ (performSelector:withObject:afterDelay:) */
struct perf { void *target; SEL sel; void *arg; struct rtimer *rt; };
static struct perf **perfs;
static int nperfs, cperfs;
static void perf_cb(void *p) {
    struct perf *f = p;
    for (int i = 0; i < nperfs; i++) if (perfs[i] == f) { perfs[i] = perfs[--nperfs]; break; }
    call1(f->target, f->sel, f->arg);
    objc_release(f->target);
    objc_release(f->arg);
    free(f);
}
static void perf_later(void *target, SEL sel, void *arg, double delay) {
    struct perf *f = calloc(1, sizeof(*f));
    f->target = objc_retain(target);
    f->sel = sel;
    f->arg = objc_retain(arg);
    if (nperfs == cperfs) { cperfs = cperfs ? cperfs * 2 : 16; perfs = realloc(perfs, sizeof(*perfs) * (size_t) cperfs); }
    perfs[nperfs++] = f;
    f->rt = rl_timer(delay, 0, 0, perf_cb, f);
}
static void o_performAfter(void *o, SEL s, SEL q, void *a, double d) { (void) s; perf_later(o, q, a, d); }
static void o_performAfterModes(void *o, SEL s, SEL q, void *a, double d, void *modes) { (void) modes; o_performAfter(o, s, q, a, d); }
static void o_cancelPerf(void *c, SEL s, void *target, SEL q, void *arg) {
    (void) c; (void) s;
    for (int i = nperfs - 1; i >= 0; i--) {
        struct perf *f = perfs[i];
        if (f->target == target && (!q || f->sel == q) && (!q || f->arg == arg)) {
            f->rt->valid = 0;
            perfs[i] = perfs[--nperfs];
            objc_release(f->target);
            objc_release(f->arg);
            free(f);
        }
    }
}
static void o_cancelPerfAll(void *c, SEL s, void *target) { o_cancelPerf(c, s, target, NULL, NULL); }
struct pmain { void *target; SEL sel; void *arg; };
static void pmain_cb(void *p) {
    struct pmain *m = p;
    call1(m->target, m->sel, m->arg);
    objc_release(m->target);
    objc_release(m->arg);
    free(m);
}
static void o_performMain(void *o, SEL s, SEL q, void *a, int wait) {
    (void) s;
    struct pmain *m = malloc(sizeof(*m));
    *m = (struct pmain) {objc_retain(o), q, objc_retain(a)};
    if ((signed char) wait) sync_run(&main_q.q, work_f(m, pmain_cb));
    else q_push(&main_q.q, work_f(m, pmain_cb));
}
static void o_performBg(void *o, SEL s, SEL q, void *a) {
    (void) s;
    struct pmain *m = malloc(sizeof(*m));
    *m = (struct pmain) {objc_retain(o), q, objc_retain(a)};
    q_push(&global_q[1].q, work_f(m, pmain_cb));
}

/* NSRunLoop */
static ocls *C_NSRunLoop;
static struct { struct ohdr h; void *isa; } main_rl = {{OHDR_MAGIC, -1, 0, 0}, NULL};
static void (*rl_send_events)(void);
static void *ns_rl_main(void *c, SEL s) { (void) c; (void) s; return &main_rl.isa; }
static void ns_rl_run(void *r, SEL s) { (void) r; (void) s; for (;;) { void *p = sh_objc_autoreleasePoolPush(); rl_run_once(1e9); if (rl_send_events) rl_send_events(); sh_objc_autoreleasePoolPop(p); } }
static void ns_rl_runUntil(void *r, SEL s, void *date) {
    (void) r; (void) s;
    double end = date_val(date);
    while (ref_now() < end) {
        void *p = sh_objc_autoreleasePoolPush();
        double w = end - ref_now();
        rl_run_once(w > 0 ? w : 0);
        if (rl_send_events) rl_send_events();
        sh_objc_autoreleasePoolPop(p);
    }
}
static long ns_rl_runMode(void *r, SEL s, void *mode, void *date) {
    (void) r; (void) s; (void) mode;
    double w = date_val(date) - ref_now();
    rl_run_once(w > 0 ? w : 0);
    if (rl_send_events) rl_send_events();
    return 1;
}
static void ns_rl_addTimer(void *r, SEL s, struct otimer *t, void *mode) { (void) r; (void) s; (void) mode; if (t && obj_class(t) == C_NSTimer) timer_schedule(t, t->interval); }
static void *ns_rl_currentMode(void *r, SEL s) { (void) r; (void) s; return &cf_default_mode; }

static ocls *C_NSThread;
static struct { struct ohdr h; void *isa; } main_thr = {{OHDR_MAGIC, -1, 0, 0}, NULL};
static long ns_thr_isMain(void *c, SEL s) { (void) c; (void) s; return is_main_thread(); }
static void *ns_thr_main(void *c, SEL s) { (void) c; (void) s; return &main_thr.isa; }
static void ns_thr_sleep(void *c, SEL s, double t) {
    (void) c; (void) s;
    if (t <= 0) return;
    struct timespec ts = {(time_t) t, (long) ((t - floor(t)) * 1e9)};
    nanosleep(&ts, NULL);
}
static void ns_thr_sleepUntil(void *c, SEL s, void *date) { ns_thr_sleep(c, s, date_val(date) - ref_now()); }
static void ns_thr_detachBlk(void *c, SEL s, void *b) { (void) c; (void) s; q_push(&global_q[1].q, work_blk(b)); }
static void ns_thr_detachSel(void *c, SEL s, SEL q, void *target, void *arg) { (void) c; (void) s; o_performBg(target, s, q, arg); }
static void ns_thr_exit(void *c, SEL s) { (void) c; (void) s; pthread_exit(NULL); }

/* ---------------------------------------------------------------- 知らせ (NSNotificationCenter) */

struct onote { void *isa; void *name, *object, *info; };
static ocls *C_NSNotification, *C_NSNotifCenter;
struct observer { void *obs; SEL sel; void *name; void *object; void *block; void *queue; void *token; };
static struct observer *observers;
static int nobservers, cobservers;
static pthread_mutex_t obs_lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static struct { struct ohdr h; void *isa; } def_center = {{OHDR_MAGIC, -1, 0, 0}, NULL};
static void *note_make(void *name, void *obj, void *info) {
    struct onote *n = class_createInstance_(C_NSNotification, 0);
    n->name = objc_retain(name);
    n->object = objc_retain(obj);
    n->info = objc_retain(info);
    return n;
}
static void ns_note_dealloc(struct onote *n, SEL s) { (void) s; objc_release(n->name); objc_release(n->object); objc_release(n->info); objc_dispose(n); }
static void *ns_note_name(struct onote *n, SEL s) { (void) s; return n->name; }
static void *ns_note_object(struct onote *n, SEL s) { (void) s; return n->object; }
static void *ns_note_info(struct onote *n, SEL s) { (void) s; return n->info; }
static void *ns_note_cl_make(void *c, SEL s, void *name, void *obj) { (void) c; (void) s; return ar(note_make(name, obj, NULL)); }
static void *ns_note_cl_make3(void *c, SEL s, void *name, void *obj, void *info) { (void) c; (void) s; return ar(note_make(name, obj, info)); }
static void *ns_nc_default(void *c, SEL s) { (void) c; (void) s; return &def_center.isa; }
static void obs_add(struct observer o) {
    pthread_mutex_lock(&obs_lock);
    if (nobservers == cobservers) { cobservers = cobservers ? cobservers * 2 : 32; observers = realloc(observers, sizeof(*observers) * (size_t) cobservers); }
    observers[nobservers++] = o;
    pthread_mutex_unlock(&obs_lock);
}
static void ns_nc_add(void *nc, SEL s, void *obs, SEL sel, void *name, void *obj) {
    (void) nc; (void) s;
    obs_add((struct observer) {obs, sel, objc_retain(name), obj, NULL, NULL, NULL});
}
static ocls *C_NSObserverToken;
static void *ns_nc_addBlk(void *nc, SEL s, void *name, void *obj, void *queue, void *b) {
    (void) nc; (void) s;
    void *tok = class_createInstance_(C_NSObserverToken, 0);
    obs_add((struct observer) {NULL, NULL, objc_retain(name), obj, sh_Block_copy(b), queue, tok});
    return ar(tok);
}
static void obs_remove(void *obs, void *name, void *obj) {
    pthread_mutex_lock(&obs_lock);
    for (int i = nobservers - 1; i >= 0; i--) {
        struct observer *o = &observers[i];
        if ((o->obs == obs || o->token == obs) && (!name || obj_eq(o->name, name)) && (!obj || o->object == obj)) {
            objc_release(o->name);
            if (o->block) sh_Block_release(o->block);
            if (o->token) objc_release(o->token);
            observers[i] = observers[--nobservers];
        }
    }
    pthread_mutex_unlock(&obs_lock);
}
static void ns_nc_remove(void *nc, SEL s, void *obs) { (void) nc; (void) s; obs_remove(obs, NULL, NULL); }
static void ns_nc_remove3(void *nc, SEL s, void *obs, void *name, void *obj) { (void) nc; (void) s; obs_remove(obs, name, obj); }
static void note_post(struct onote *n) {
    pthread_mutex_lock(&obs_lock);
    int cnt = nobservers;
    struct observer *copy = malloc(sizeof(*copy) * (size_t) (cnt + 1));
    memcpy(copy, observers, sizeof(*copy) * (size_t) cnt);
    for (int i = 0; i < cnt; i++) { if (copy[i].block) copy[i].block = sh_Block_copy(copy[i].block); objc_retain(copy[i].obs); }
    pthread_mutex_unlock(&obs_lock);
    for (int i = 0; i < cnt; i++) {
        struct observer *o = &copy[i];
        if (o->name && !obj_eq(o->name, n->name)) goto next;
        if (o->object && o->object != n->object) goto next;
        if (o->block) ((void (*)(void *, void *)) ((struct blk *) o->block)->invoke)(o->block, n);
        else if (o->obs) call1(o->obs, o->sel, n);
    next:
        if (o->block) sh_Block_release(o->block);
        objc_release(o->obs);
    }
    free(copy);
}
static void ns_nc_post(void *nc, SEL s, struct onote *n) { (void) nc; (void) s; if (n) note_post(n); }
static void ns_nc_postName(void *nc, SEL s, void *name, void *obj) { (void) nc; (void) s; struct onote *n = note_make(name, obj, NULL); note_post(n); objc_release(n); }
static void ns_nc_postName3(void *nc, SEL s, void *name, void *obj, void *info) { (void) nc; (void) s; struct onote *n = note_make(name, obj, info); note_post(n); objc_release(n); }
__attribute__((unused)) static void post_note(void *name, void *obj) { ns_nc_postName(NULL, NULL, name, obj); }

/* ---------------------------------------------------------------- 設定 (NSUserDefaults: メモリの中だけ) */

static ocls *C_NSUserDefaults;
static struct { struct ohdr h; void *isa; } std_defaults = {{OHDR_MAGIC, -1, 0, 0}, NULL};
static struct cfdict *defaults_d, *defaults_reg;
static struct cfdict *defs(void) { if (!defaults_d) { defaults_d = dict_new(1); defaults_reg = dict_new(1); } return defaults_d; }
static void *ns_ud_std(void *c, SEL s) { (void) c; (void) s; defs(); return &std_defaults.isa; }
static void *ns_ud_get(void *u, SEL s, void *k) { (void) u; (void) s; const void *v = dict_get(defs(), k); if (!v) v = dict_get(defaults_reg, k); return (void *) v; }
static void ns_ud_set(void *u, SEL s, void *v, void *k) { (void) u; (void) s; if (!k) return; if (v) dict_set(defs(), k, v); else sh_CFDictionaryRemoveValue(defs(), k); }
static void ns_ud_remove(void *u, SEL s, void *k) { (void) u; (void) s; if (k) sh_CFDictionaryRemoveValue(defs(), k); }
static long ns_ud_int(void *u, SEL s, void *k) { return (long) numI(ns_ud_get(u, s, k)); }
static double ns_ud_dbl(void *u, SEL s, void *k) { return numD(ns_ud_get(u, s, k)); }
static float ns_ud_flt(void *u, SEL s, void *k) { return (float) numD(ns_ud_get(u, s, k)); }
static long ns_ud_bool(void *u, SEL s, void *k) { void *v = ns_ud_get(u, s, k); return v && (is_str(v) ? ns_str_bool(v, s) : numD(v) != 0); }
static void *ns_ud_str(void *u, SEL s, void *k) { void *v = ns_ud_get(u, s, k); return is_str(v) ? v : NULL; }
static void ns_ud_setInt(void *u, SEL s, long v, void *k) { void *n = num_i(v); ns_ud_set(u, s, n, k); sh_CFRelease(n); }
static void ns_ud_setDbl(void *u, SEL s, double v, void *k) { void *n = num_d(v); ns_ud_set(u, s, n, k); sh_CFRelease(n); }
static void ns_ud_setFlt(void *u, SEL s, float v, void *k) { ns_ud_setDbl(u, s, v, k); }
static void ns_ud_setBool(void *u, SEL s, int v, void *k) { ns_ud_set(u, s, num_b((signed char) v), k); }
static void ns_ud_register(void *u, SEL s, struct cfdict *d) { (void) u; (void) s; defs(); for (long i = 0; is_dict(d) && i < d->n; i++) dict_set(defaults_reg, d->k[i], d->v[i]); }
static void *ns_ud_dict(void *u, SEL s) { (void) u; (void) s; return ar(dict_copy(defs())); }

/* ---------------------------------------------------------------- NSProcessInfo・NSBundle・NSFileManager */

static ocls *C_NSProcessInfo, *C_NSBundle, *C_NSFileManager;
static struct { struct ohdr h; void *isa; } proc_info = {{OHDR_MAGIC, -1, 0, 0}, NULL}, main_bundle = {{OHDR_MAGIC, -1, 0, 0}, NULL},
                                             file_mgr = {{OHDR_MAGIC, -1, 0, 0}, NULL};
static int *mac_argc_p;
static char ***mac_argv_p;
static const char *exec_path_c(void);
static void *ns_pi_info(void *c, SEL s) { (void) c; (void) s; return &proc_info.isa; }
static void *ns_pi_args(void *p, SEL s) {
    (void) p; (void) s;
    struct cfarr *a = arr_new(1);
    for (int i = 0; mac_argc_p && i < *mac_argc_p; i++) { void *t = str_new_c((*mac_argv_p)[i]); arr_push(a, t); sh_CFRelease(t); }
    return ar(a);
}
static void *ns_pi_env(void *p, SEL s) {
    (void) p; (void) s;
    struct cfdict *d = dict_new(1);
    for (char **e = environ; *e; e++) {
        const char *eq = strchr(*e, '=');
        if (!eq) continue;
        char *k = strndup(*e, (size_t) (eq - *e));
        void *ks = str_new_c(k), *vs = str_new_c(eq + 1);
        dict_set(d, ks, vs);
        sh_CFRelease(ks);
        sh_CFRelease(vs);
        free(k);
    }
    return ar(d);
}
static void *ns_pi_name(void *p, SEL s) { (void) p; (void) s; return ar(str_new_c(machorun_progname())); }
static int ns_pi_pid(void *p, SEL s) { (void) p; (void) s; return getpid(); }
static double ns_pi_uptime(void *p, SEL s) { (void) p; (void) s; return now_sec(); }
static unsigned long ns_pi_cpus(void *p, SEL s) { (void) p; (void) s; long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (unsigned long) n : 1; }
static unsigned long long ns_pi_mem(void *p, SEL s) { (void) p; (void) s; return (unsigned long long) sysconf(_SC_PHYS_PAGES) * (unsigned long long) sysconf(_SC_PAGESIZE); }
static void *ns_pi_osver(void *p, SEL s) { (void) p; (void) s; return ar(str_new_c("Version 14.0 (machorun)")); }
static void *ns_pi_host(void *p, SEL s) { (void) p; (void) s; char h[256] = "localhost"; gethostname(h, sizeof(h)); return ar(str_new_c(h)); }
static void *ns_pi_guid(void *p, SEL s) { (void) p; (void) s; char b[64]; snprintf(b, sizeof(b), "%d-%llx", getpid(), (unsigned long long) now_ns()); return ar(str_new_c(b)); }
struct osver { long major, minor, patch; };
static struct osver ns_pi_osv(void *p, SEL s) { (void) p; (void) s; struct osver v = {14, 0, 0}; return v; }
static long ns_pi_atLeast(void *p, SEL s, struct osver v) { (void) p; (void) s; return v.major < 14 || (v.major == 14 && v.minor == 0 && v.patch == 0); }
static void ns_pi_nop(void *p, SEL s, void *a) { (void) p; (void) s; (void) a; }
static void *ns_pi_begin(void *p, SEL s, unsigned long long o, void *r) { (void) p; (void) s; (void) o; (void) r; return ar(class_createInstance_(C_NSObject, 0)); }
/* プログラムのある場所 (X.app/Contents/MacOS/X なら X.app) */
static char *bundle_dir(void) {
    char *p = strdup(exec_path_c());
    char *sl = strrchr(p, '/');
    if (sl) *sl = 0;
    size_t l = strlen(p);
    if (l > 15 && strcmp(p + l - 15, "/Contents/MacOS") == 0) p[l - 15] = 0;
    return p;
}
static char *resource_dir(void) {
    char *b = bundle_dir(), *r = NULL;
    if (asprintf(&r, "%s/Contents/Resources", b) < 0) r = NULL;
    struct stat st;
    if (!r || stat(r, &st) != 0) { free(r); return b; }
    free(b);
    return r;
}
static void *ns_bundle_main(void *c, SEL s) { (void) c; (void) s; return &main_bundle.isa; }
static void *ns_bundle_path(void *b, SEL s) { (void) b; (void) s; char *p = bundle_dir(); void *r = str_new_c(p); free(p); return ar(r); }
static void *ns_bundle_res(void *b, SEL s) { (void) b; (void) s; char *p = resource_dir(); void *r = str_new_c(p); free(p); return ar(r); }
static void *ns_bundle_exec(void *b, SEL s) { (void) b; (void) s; return ar(str_new_c(exec_path_c())); }
static void *ns_bundle_url(void *b, SEL s) { (void) b; (void) s; char *p = bundle_dir(); void *r = url_new(p, 1); free(p); return ar(r); }
static void *ns_bundle_resURL(void *b, SEL s) { (void) b; (void) s; char *p = resource_dir(); void *r = url_new(p, 1); free(p); return ar(r); }
static char *find_resource(const char *name, const char *type) {
    char *dir = resource_dir(), *p = NULL;
    if (type && *type) { if (asprintf(&p, "%s/%s.%s", dir, name, type) < 0) p = NULL; }
    else if (asprintf(&p, "%s/%s", dir, name) < 0) p = NULL;
    free(dir);
    struct stat st;
    if (p && stat(p, &st) == 0) return p;
    free(p);
    return NULL;
}
static void *ns_bundle_pathFor(void *b, SEL s, void *name, void *type) {
    (void) b; (void) s;
    char *p = find_resource(str_c(name), type ? str_c(type) : NULL);
    if (!p) return NULL;
    void *r = str_new_c(p);
    free(p);
    return ar(r);
}
static void *ns_bundle_urlFor(void *b, SEL s, void *name, void *type) {
    (void) b; (void) s;
    char *p = find_resource(str_c(name), type ? str_c(type) : NULL);
    if (!p) return NULL;
    void *r = url_new(p, 0);
    free(p);
    return ar(r);
}
static void *ns_bundle_info(void *b, SEL s) { (void) b; (void) s; return ar(dict_new(1)); }
static void *ns_bundle_infoKey(void *b, SEL s, void *k) { (void) b; (void) s; (void) k; return NULL; }
static void *ns_bundle_localized(void *b, SEL s, void *key, void *val, void *table) { (void) b; (void) s; (void) table; return val && sh_CFStringGetLength(val) ? val : key; }
static long ns_bundle_load(void *b, SEL s, void *a, void *c, void *d) { (void) b; (void) s; (void) a; (void) c; (void) d; return 0; }

static void *ns_fm_default(void *c, SEL s) { (void) c; (void) s; return &file_mgr.isa; }
static long ns_fm_exists(void *f, SEL s, void *path) { (void) f; (void) s; struct stat st; return stat(str_c(path), &st) == 0; }
static long ns_fm_existsDir(void *f, SEL s, void *path, signed char *dir) {
    (void) f; (void) s;
    struct stat st;
    if (stat(str_c(path), &st) != 0) return 0;
    if (dir) *dir = S_ISDIR(st.st_mode);
    return 1;
}
static void *ns_fm_contents(void *f, SEL s, void *path, void **err) {
    (void) f; (void) s;
    if (err) *err = NULL;
    DIR *d = opendir(str_c(path));
    if (!d) return NULL;
    struct cfarr *a = arr_new(1);
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        void *t = str_new_c(e->d_name);
        arr_push(a, t);
        sh_CFRelease(t);
    }
    closedir(d);
    return ar(a);
}
static int mkdirs(const char *p) {
    char *t = strdup(p);
    for (char *q = t + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(t, 0755); *q = '/'; }
    int r = mkdir(t, 0755);
    free(t);
    return r == 0 || errno == EEXIST;
}
static long ns_fm_mkdir(void *f, SEL s, void *path, long inter, void *attrs, void **err) {
    (void) f; (void) s; (void) attrs;
    if (err) *err = NULL;
    return inter ? mkdirs(str_c(path)) : mkdir(str_c(path), 0755) == 0;
}
static long ns_fm_mkdirURL(void *f, SEL s, struct cfurl *u, long inter, void *attrs, void **err) {
    return is_url(u) ? ns_fm_mkdir(f, s, objc_autorelease(str_new_c(u->path)), inter, attrs, err) : 0;
}
static long ns_fm_remove(void *f, SEL s, void *path, void **err) { (void) f; (void) s; if (err) *err = NULL; return remove(str_c(path)) == 0; }
static long ns_fm_removeURL(void *f, SEL s, struct cfurl *u, void **err) { (void) f; (void) s; if (err) *err = NULL; return is_url(u) && remove(u->path) == 0; }
static long ns_fm_move(void *f, SEL s, void *a, void *b, void **err) { (void) f; (void) s; if (err) *err = NULL; return rename(str_c(a), str_c(b)) == 0; }
static long ns_fm_copy(void *f, SEL s, void *a, void *b, void **err) {
    (void) f; (void) s;
    if (err) *err = NULL;
    struct cfdata *d = read_all(str_c(a), NULL);
    if (!d) return 0;
    long r = write_file(str_c(b), d->bytes, (size_t) d->len);
    sh_CFRelease(d);
    return r;
}
static void *ns_fm_cwd(void *f, SEL s) { (void) f; (void) s; char b[4096]; return ar(str_new_c(getcwd(b, sizeof(b)) ? b : "/")); }
static long ns_fm_chdir(void *f, SEL s, void *p) { (void) f; (void) s; return chdir(str_c(p)) == 0; }
static long ns_fm_create(void *f, SEL s, void *path, struct cfdata *d, void *attrs) {
    (void) f; (void) s; (void) attrs;
    return write_file(str_c(path), is_data(d) ? d->bytes : (const uint8_t *) "", is_data(d) ? (size_t) d->len : 0);
}
static void *ns_fm_contentsAt(void *f, SEL s, void *path) { (void) f; (void) s; void *d = read_all(str_c(path), NULL); return d ? ar(d) : NULL; }
static long ns_fm_readable(void *f, SEL s, void *path) { (void) f; (void) s; return access(str_c(path), R_OK) == 0; }
static long ns_fm_writable(void *f, SEL s, void *path) { (void) f; (void) s; return access(str_c(path), W_OK) == 0; }
static void *home_sub(const char *sub) {
    const char *h = getenv("HOME");
    char *p = NULL;
    if (asprintf(&p, "%s%s%s", h ? h : "/", sub[0] ? "/" : "", sub) < 0) return NULL;
    void *r = str_new_c(p);
    free(p);
    return r;
}
static const char *dir_name(unsigned long d) {
    switch (d) {
        case 9: return "Documents";
        case 12: return "Desktop";
        case 13: return "Library/Caches";
        case 14: return "Library/Application Support";
        case 15: return "Downloads";
        case 5: return "Library";
        case 17: return "Movies";
        case 18: return "Music";
        case 19: return "Pictures";
        default: return "Library";
    }
}
static void *ns_fm_urls(void *f, SEL s, unsigned long dir, unsigned long mask) {
    (void) f; (void) s; (void) mask;
    void *p = home_sub(dir_name(dir));
    struct cfurl *u = url_new(str_c(p), 1);
    sh_CFRelease(p);
    struct cfarr *a = arr_new(1);
    arr_push(a, u);
    sh_CFRelease(u);
    return ar(a);
}
static void *ns_fm_url(void *f, SEL s, unsigned long dir, unsigned long mask, void *appro, long create, void **err) {
    (void) appro; (void) err;
    struct cfarr *a = ns_fm_urls(f, s, dir, mask);
    struct cfurl *u = a->v[0];
    if (create) mkdirs(u->path);
    return u;
}
static void *ns_fm_tmp(void *f, SEL s) { (void) f; (void) s; const char *t = getenv("TMPDIR"); return ar(url_new(t ? t : "/data/local/tmp", 1)); }
static void *ns_fm_home(void *f, SEL s) { (void) f; (void) s; const char *h = getenv("HOME"); return ar(url_new(h ? h : "/", 1)); }
static void *ns_fm_attrs(void *f, SEL s, void *path, void **err) {
    (void) f; (void) s;
    if (err) *err = NULL;
    struct stat st;
    if (stat(str_c(path), &st) != 0) return NULL;
    struct cfdict *d = dict_new(1);
    void *n = num_i((long) st.st_size), *k = str_new_c("NSFileSize");
    dict_set(d, k, n);
    sh_CFRelease(n);
    sh_CFRelease(k);
    return ar(d);
}

/* ---------------------------------------------------------------- 例外・誤り・値 */

struct oexc { void *isa; void *name, *reason, *info; };
static ocls *C_NSException, *C_NSError;
static void *exc_make(void *name, void *reason, void *info) {
    struct oexc *e = class_createInstance_(C_NSException, 0);
    e->name = objc_retain(name);
    e->reason = objc_retain(reason);
    e->info = objc_retain(info);
    return e;
}
static void *ns_exc_cl_make(void *c, SEL s, void *n, void *r, void *i) { (void) c; (void) s; return ar(exc_make(n, r, i)); }
static void ns_exc_cl_raise(void *c, SEL s, void *n, void *fmt, ...) {
    (void) c; (void) s;
    MAC_FSLOTS(fmt);
    void *r = str_fmt(fmt, slots);
    sh_objc_exception_throw(exc_make(n, r, NULL));
}
static void *ns_exc_init(struct oexc *e, SEL s, void *n, void *r, void *i) { (void) s; e->name = objc_retain(n); e->reason = objc_retain(r); e->info = objc_retain(i); return e; }
static void ns_exc_raise(void *e, SEL s) { (void) s; sh_objc_exception_throw(e); }
static void *ns_exc_name(struct oexc *e, SEL s) { (void) s; return e->name; }
static void *ns_exc_reason(struct oexc *e, SEL s) { (void) s; return e->reason; }
static void *ns_exc_info(struct oexc *e, SEL s) { (void) s; return e->info; }
static void *ns_exc_desc(struct oexc *e, SEL s) {
    (void) s;
    char *t = NULL;
    if (asprintf(&t, "%s: %s", str_c(e->name), str_c(e->reason)) < 0) return NULL;
    void *r = str_new_c(t);
    free(t);
    return ar(r);
}
struct oerr { void *isa; void *domain; long code; void *info; };
static void *ns_err_cl_make(void *c, SEL s, void *d, long code, void *info) {
    (void) c; (void) s;
    struct oerr *e = class_createInstance_(C_NSError, 0);
    e->domain = objc_retain(d);
    e->code = code;
    e->info = objc_retain(info);
    return ar(e);
}
static void *ns_err_init(struct oerr *e, SEL s, void *d, long code, void *info) { (void) s; e->domain = objc_retain(d); e->code = code; e->info = objc_retain(info); return e; }
static void *ns_err_domain(struct oerr *e, SEL s) { (void) s; return e->domain; }
static long ns_err_code(struct oerr *e, SEL s) { (void) s; return e->code; }
static void *ns_err_info(struct oerr *e, SEL s) { (void) s; return e->info; }
CSTR(k_locdesc, "NSLocalizedDescription")
static void *ns_err_desc(struct oerr *e, SEL s) {
    (void) s;
    const void *d = is_dict(e->info) ? dict_get(e->info, &k_locdesc) : NULL;
    if (d) return (void *) d;
    char *t = NULL;
    if (asprintf(&t, "%s の誤り %ld", str_c(e->domain), e->code) < 0) return NULL;
    void *r = str_new_c(t);
    free(t);
    return ar(r);
}

struct ovalue { void *isa; char type[32]; uint8_t b[32]; };
static ocls *C_NSValue;
static void *val_make(const void *p, size_t n, const char *type) {
    struct ovalue *v = class_createInstance_(C_NSValue, 0);
    if (n > sizeof(v->b)) n = sizeof(v->b);
    memcpy(v->b, p, n);
    snprintf(v->type, sizeof(v->type), "%s", type ? type : "");
    return v;
}
static size_t type_size(const char *t) {
    if (!t) return 8;
    if (strstr(t, "CGRect") || strstr(t, "NSRect")) return 32;
    if (strstr(t, "CGPoint") || strstr(t, "NSPoint") || strstr(t, "CGSize") || strstr(t, "NSSize") || strstr(t, "NSRange") || strstr(t, "_NSRange")) return 16;
    if (t[0] == '{') return 32;
    if (t[0] == 'c' || t[0] == 'C' || t[0] == 'B') return 1;
    if (t[0] == 's' || t[0] == 'S') return 2;
    if (t[0] == 'i' || t[0] == 'I' || t[0] == 'f') return 4;
    return 8;
}
static void *ns_val_cl_bytes(void *c, SEL s, const void *p, const char *t) { (void) c; (void) s; return ar(val_make(p, type_size(t), t)); }
static void *ns_val_cl_ptr(void *c, SEL s, const void *p) { (void) c; (void) s; return ar(val_make(&p, 8, "^v")); }
static void *ns_val_cl_nonret(void *c, SEL s, const void *p) { (void) c; (void) s; return ar(val_make(&p, 8, "@")); }
static void *ns_val_cl_point(void *c, SEL s, NSPoint p) { (void) c; (void) s; return ar(val_make(&p, sizeof(p), "{CGPoint=dd}")); }
static void *ns_val_cl_size(void *c, SEL s, NSSize p) { (void) c; (void) s; return ar(val_make(&p, sizeof(p), "{CGSize=dd}")); }
static void *ns_val_cl_rect(void *c, SEL s, NSRect p) { (void) c; (void) s; return ar(val_make(&p, sizeof(p), "{CGRect={CGPoint=dd}{CGSize=dd}}")); }
static void *ns_val_cl_range(void *c, SEL s, NSRange p) { (void) c; (void) s; return ar(val_make(&p, sizeof(p), "{_NSRange=QQ}")); }
static NSPoint ns_val_point(struct ovalue *v, SEL s) { (void) s; NSPoint p; memcpy(&p, v->b, sizeof(p)); return p; }
static NSSize ns_val_size(struct ovalue *v, SEL s) { (void) s; NSSize p; memcpy(&p, v->b, sizeof(p)); return p; }
static NSRect ns_val_rect(struct ovalue *v, SEL s) { (void) s; NSRect p; memcpy(&p, v->b, sizeof(p)); return p; }
static NSRange ns_val_range(struct ovalue *v, SEL s) { (void) s; NSRange p; memcpy(&p, v->b, sizeof(p)); return p; }
static void *ns_val_ptr(struct ovalue *v, SEL s) { (void) s; void *p; memcpy(&p, v->b, 8); return p; }
static void ns_val_getValue(struct ovalue *v, SEL s, void *out) { (void) s; memcpy(out, v->b, type_size(v->type)); }
static void ns_val_getValueSize(struct ovalue *v, SEL s, void *out, unsigned long n) { (void) s; memcpy(out, v->b, n < sizeof(v->b) ? n : sizeof(v->b)); }
static const char *ns_val_type(struct ovalue *v, SEL s) { (void) s; return v->type; }
static long ns_val_isEqual(struct ovalue *v, SEL s, struct ovalue *o) { (void) s; return o && obj_class(o) == C_NSValue && !memcmp(v->b, o->b, sizeof(v->b)) && !strcmp(v->type, o->type); }

/* NSAutoreleasePool (ARC でないプログラム) */
struct opool { void *isa; void *tok; };
static ocls *C_NSAutoreleasePool;
static void *ns_pool_init(struct opool *p, SEL s) { (void) s; p->tok = sh_objc_autoreleasePoolPush(); return p; }
static void ns_pool_drain(struct opool *p, SEL s) { (void) s; sh_objc_autoreleasePoolPop(p->tok); objc_dispose(p); }
static void ns_pool_add(void *c, SEL s, void *o) { (void) c; (void) s; objc_autorelease(o); }

/* NSOperationQueue (ブロックだけ) */
struct oopq { void *isa; struct dq *q; };
static ocls *C_NSOperationQueue;
static struct { struct ohdr h; struct oopq q; } main_opq = {{OHDR_MAGIC, -1, 0, 0}, {NULL, NULL}};
static void *ns_opq_main(void *c, SEL s) { (void) c; (void) s; main_opq.q.q = &main_q.q; return &main_opq.q; }
static void *ns_opq_current(void *c, SEL s) { return is_main_thread() ? ns_opq_main(c, s) : NULL; }
static void *ns_opq_init(struct oopq *o, SEL s) { (void) s; o->q = sh_dispatch_queue_create("NSOperationQueue", dq_attr_concurrent); return o; }
static void ns_opq_addBlk(struct oopq *o, SEL s, void *b) { (void) s; sh_dispatch_async(o->q, b); }
static void ns_opq_nop(void *o, SEL s, long v) { (void) o; (void) s; (void) v; }
static void ns_opq_wait(void *o, SEL s) { (void) o; (void) s; }

/* NSUUID */
struct ouuid { void *isa; uint8_t b[16]; };
static ocls *C_NSUUID;
static void *ns_uuid_init(struct ouuid *u, SEL s) {
    (void) s;
    sh_SecRandomCopyBytes(NULL, 16, u->b);
    u->b[6] = (uint8_t) ((u->b[6] & 0x0f) | 0x40);
    u->b[8] = (uint8_t) ((u->b[8] & 0x3f) | 0x80);
    return u;
}
static void *ns_uuid_cl(void *c, SEL s) { (void) c; return ar(ns_uuid_init(class_createInstance_(C_NSUUID, 0), s)); }
static void *ns_uuid_str(struct ouuid *u, SEL s) {
    (void) s;
    char b[40];
    const uint8_t *x = u->b;
    snprintf(b, sizeof(b), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X", x[0], x[1], x[2], x[3], x[4], x[5],
             x[6], x[7], x[8], x[9], x[10], x[11], x[12], x[13], x[14], x[15]);
    return ar(str_new_c(b));
}

/* NSFileHandle (標準の入出力だけ) */
struct ofh { void *isa; int fd; };
static ocls *C_NSFileHandle;
static void *fh_make(int fd) { struct ofh *f = class_createInstance_(C_NSFileHandle, 0); f->fd = fd; return ar(f); }
static void *ns_fh_out(void *c, SEL s) { (void) c; (void) s; return fh_make(1); }
static void *ns_fh_err(void *c, SEL s) { (void) c; (void) s; return fh_make(2); }
static void *ns_fh_in(void *c, SEL s) { (void) c; (void) s; return fh_make(0); }
static void ns_fh_write(struct ofh *f, SEL s, struct cfdata *d) {
    (void) s;
    if (!is_data(d)) return;
    fflush(stdout);
    long o = 0;
    while (o < d->len) { ssize_t w = write(f->fd, d->bytes + o, (size_t) (d->len - o)); if (w <= 0) break; o += w; }
}
static void *ns_fh_readAll(struct ofh *f, SEL s) {
    (void) s;
    struct cfdata *d = cfdata_make(NULL, 0);
    char b[65536];
    ssize_t r;
    while ((r = read(f->fd, b, sizeof(b))) > 0) cfdata_append(d, b, r);
    return ar(d);
}
static void *ns_fh_avail(struct ofh *f, SEL s) {
    (void) s;
    struct cfdata *d = cfdata_make(NULL, 0);
    char b[65536];
    ssize_t r = read(f->fd, b, sizeof(b));
    if (r > 0) cfdata_append(d, b, r);
    return ar(d);
}

/* ---------------------------------------------------------------- C の関数 */

static void nslog_out(const char *msg) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    char tb[64];
    strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M:%S", &tm);
    fflush(stdout);
    fprintf(stderr, "%s.%03ld %s[%d:%lx] %s\n", tb, ts.tv_nsec / 1000000, machorun_progname(), getpid(), (unsigned long) gettid(), msg);
}
static void sh_NSLog(const void *fmt, ...) {
    MAC_FSLOTS(fmt);
    char *s = fmt_slots(fmt, slots);
    nslog_out(s);
    free(s);
}
static void sh_NSLogv(const void *fmt, const uint64_t *args) { char *s = fmt_slots(fmt, MAC_VSLOTS(fmt, args)); nslog_out(s); free(s); }
static void *sh_NSStringFromClass(const ocls *c) { return is_class_ptr(c) ? ar(str_new_c(c->info->name)) : NULL; }
static void *sh_NSClassFromString(const void *s) { return s ? class_named(str_c(s)) : NULL; }
static void *sh_NSStringFromSelector(SEL s) { return s ? ar(str_new_c(s)) : NULL; }
static SEL sh_NSSelectorFromString(const void *s) { return s ? sel_intern(str_c(s)) : NULL; }
static void *sh_NSStringFromProtocol(const void *p) { return ar(str_new_c(proto_name(p))); }
static void *strf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *t = NULL;
    if (vasprintf(&t, fmt, ap) < 0) t = NULL;
    va_end(ap);
    void *r = str_new_c(t ? t : "");
    free(t);
    return ar(r);
}
static void *sh_NSStringFromRect(NSRect r) { return strf("{{%g, %g}, {%g, %g}}", r.o.x, r.o.y, r.s.w, r.s.h); }
static void *sh_NSStringFromPoint(NSPoint p) { return strf("{%g, %g}", p.x, p.y); }
static void *sh_NSStringFromSize(NSSize p) { return strf("{%g, %g}", p.w, p.h); }
static void *sh_NSStringFromRange(NSRange r) { return strf("{%lu, %lu}", r.loc, r.len); }
static NSRect sh_NSRectFromString(const void *s) { NSRect r = {{0, 0}, {0, 0}}; sscanf(str_c(s), "{{%lf, %lf}, {%lf, %lf}}", &r.o.x, &r.o.y, &r.s.w, &r.s.h); return r; }
static NSPoint sh_NSPointFromString(const void *s) { NSPoint p = {0, 0}; sscanf(str_c(s), "{%lf, %lf}", &p.x, &p.y); return p; }
static NSSize sh_NSSizeFromString(const void *s) { NSSize p = {0, 0}; sscanf(str_c(s), "{%lf, %lf}", &p.w, &p.h); return p; }
static void *sh_NSHomeDirectory(void) { return ar(home_sub("")); }
static void *sh_NSTemporaryDirectory(void) { const char *t = getenv("TMPDIR"); return strf("%s/", t ? t : "/data/local/tmp"); }
static void *sh_NSUserName(void) { const char *u = getenv("USER"); return ar(str_new_c(u ? u : "user")); }
static void *sh_NSSearchPath(unsigned long dir, unsigned long mask, int expand) {
    (void) mask; (void) expand;
    struct cfarr *a = arr_new(1);
    void *p = home_sub(dir_name(dir));
    arr_push(a, p);
    sh_CFRelease(p);
    return ar(a);
}
static int sh_NSEqualRects(NSRect a, NSRect b) { return a.o.x == b.o.x && a.o.y == b.o.y && a.s.w == b.s.w && a.s.h == b.s.h; }
static int sh_NSEqualPoints(NSPoint a, NSPoint b) { return a.x == b.x && a.y == b.y; }
static int sh_NSEqualSizes(NSSize a, NSSize b) { return a.w == b.w && a.h == b.h; }
static int sh_NSIsEmptyRect(NSRect r) { return !(r.s.w > 0 && r.s.h > 0); }
static int sh_NSPointInRect(NSPoint p, NSRect r) { return p.x >= r.o.x && p.y >= r.o.y && p.x < r.o.x + r.s.w && p.y < r.o.y + r.s.h; }
static int sh_NSMouseInRect(NSPoint p, NSRect r, int flipped) {
    if ((signed char) flipped) return p.x >= r.o.x && p.y >= r.o.y && p.x < r.o.x + r.s.w && p.y < r.o.y + r.s.h;
    return p.x >= r.o.x && p.y > r.o.y && p.x < r.o.x + r.s.w && p.y <= r.o.y + r.s.h;
}
static NSRect sh_NSInsetRect(NSRect r, double dx, double dy) { r.o.x += dx; r.o.y += dy; r.s.w -= 2 * dx; r.s.h -= 2 * dy; return r; }
static NSRect sh_NSOffsetRect(NSRect r, double dx, double dy) { r.o.x += dx; r.o.y += dy; return r; }
static NSRect sh_NSIntegralRect(NSRect r) {
    if (sh_NSIsEmptyRect(r)) return (NSRect) {{0, 0}, {0, 0}};
    double x0 = floor(r.o.x), y0 = floor(r.o.y), x1 = ceil(r.o.x + r.s.w), y1 = ceil(r.o.y + r.s.h);
    return (NSRect) {{x0, y0}, {x1 - x0, y1 - y0}};
}
static NSRect sh_NSUnionRect(NSRect a, NSRect b) {
    if (sh_NSIsEmptyRect(a)) return b;
    if (sh_NSIsEmptyRect(b)) return a;
    double x0 = fmin(a.o.x, b.o.x), y0 = fmin(a.o.y, b.o.y), x1 = fmax(a.o.x + a.s.w, b.o.x + b.s.w), y1 = fmax(a.o.y + a.s.h, b.o.y + b.s.h);
    return (NSRect) {{x0, y0}, {x1 - x0, y1 - y0}};
}
static NSRect sh_NSIntersectionRect(NSRect a, NSRect b) {
    double x0 = fmax(a.o.x, b.o.x), y0 = fmax(a.o.y, b.o.y), x1 = fmin(a.o.x + a.s.w, b.o.x + b.s.w), y1 = fmin(a.o.y + a.s.h, b.o.y + b.s.h);
    if (x1 <= x0 || y1 <= y0) return (NSRect) {{0, 0}, {0, 0}};
    return (NSRect) {{x0, y0}, {x1 - x0, y1 - y0}};
}
static int sh_NSIntersectsRect(NSRect a, NSRect b) { return !sh_NSIsEmptyRect(sh_NSIntersectionRect(a, b)); }
static int sh_NSContainsRect(NSRect a, NSRect b) {
    return !sh_NSIsEmptyRect(b) && b.o.x >= a.o.x && b.o.y >= a.o.y && b.o.x + b.s.w <= a.o.x + a.s.w && b.o.y + b.s.h <= a.o.y + a.s.h;
}
static void sh_NSDivideRect(NSRect r, NSRect *slice, NSRect *rem, double amt, long edge) {
    NSRect s = r, m = r;
    if (edge == 0 || edge == 2) { amt = fmin(amt, r.s.w); s.s.w = amt; m.s.w = r.s.w - amt; if (edge == 0) m.o.x += amt; else { s.o.x = r.o.x + r.s.w - amt; } }
    else { amt = fmin(amt, r.s.h); s.s.h = amt; m.s.h = r.s.h - amt; if (edge == 1) m.o.y += amt; else { s.o.y = r.o.y + r.s.h - amt; } }
    if (slice) *slice = s;
    if (rem) *rem = m;
}
static NSRange sh_NSUnionRange(NSRange a, NSRange b) {
    unsigned long s = a.loc < b.loc ? a.loc : b.loc, e = a.loc + a.len > b.loc + b.len ? a.loc + a.len : b.loc + b.len;
    return (NSRange) {s, e - s};
}
static NSRange sh_NSIntersectionRange(NSRange a, NSRange b) {
    unsigned long s = a.loc > b.loc ? a.loc : b.loc, e = a.loc + a.len < b.loc + b.len ? a.loc + a.len : b.loc + b.len;
    return e > s ? (NSRange) {s, e - s} : (NSRange) {0, 0};
}
static void *sh_NSAllocateObject(ocls *c, unsigned long extra, void *z) { (void) z; return class_createInstance_(c, extra); }
static void sh_NSDeallocateObject(void *o) { objc_dispose(o); }
static unsigned long sh_NSPageSize(void) { return (unsigned long) sysconf(_SC_PAGESIZE); }

CSTR(fk_generic, "NSGenericException")
CSTR(fk_invalidArg, "NSInvalidArgumentException")
CSTR(fk_range, "NSRangeException")
CSTR(fk_internal, "NSInternalInconsistencyException")
CSTR(fk_cocoaDomain, "NSCocoaErrorDomain")
CSTR(fk_posixDomain, "NSPOSIXErrorDomain")
CSTR(fk_osstatusDomain, "NSOSStatusErrorDomain")
CSTR(fk_defMode, "kCFRunLoopDefaultMode")
CSTR(fk_commonModes, "kCFRunLoopCommonModes")
CSTR(fk_trackMode, "NSEventTrackingRunLoopMode")
CSTR(fk_modalMode, "NSModalPanelRunLoopMode")
CSTR(fk_failReason, "NSLocalizedFailureReason")
CSTR(fk_underlying, "NSUnderlyingError")
CSTR(fk_filePath, "NSFilePath")
CSTR(fk_fileSize, "NSFileSize")
CSTR(fk_threadWill, "NSThreadWillExitNotification")
CSTR(fk_udChanged, "NSUserDefaultsDidChangeNotification")
static double ns_found_version = 1953.0;
static NSRect ns_zero_rect = {{0, 0}, {0, 0}};

#define FND_ENTRIES \
    S("_NSLog", sh_NSLog), S("_NSLogv", sh_NSLogv), S("_NSStringFromClass", sh_NSStringFromClass), \
    S("_NSClassFromString", sh_NSClassFromString), S("_NSStringFromSelector", sh_NSStringFromSelector), \
    S("_NSSelectorFromString", sh_NSSelectorFromString), S("_NSStringFromProtocol", sh_NSStringFromProtocol), \
    S("_NSStringFromRect", sh_NSStringFromRect), S("_NSStringFromPoint", sh_NSStringFromPoint), \
    S("_NSStringFromSize", sh_NSStringFromSize), S("_NSStringFromRange", sh_NSStringFromRange), \
    S("_NSRectFromString", sh_NSRectFromString), S("_NSPointFromString", sh_NSPointFromString), \
    S("_NSSizeFromString", sh_NSSizeFromString), S("_NSHomeDirectory", sh_NSHomeDirectory), \
    S("_NSTemporaryDirectory", sh_NSTemporaryDirectory), S("_NSUserName", sh_NSUserName), S("_NSFullUserName", sh_NSUserName), \
    S("_NSSearchPathForDirectoriesInDomains", sh_NSSearchPath), S("_NSEqualRects", sh_NSEqualRects), \
    S("_NSEqualPoints", sh_NSEqualPoints), S("_NSEqualSizes", sh_NSEqualSizes), S("_NSIsEmptyRect", sh_NSIsEmptyRect), \
    S("_NSPointInRect", sh_NSPointInRect), S("_NSMouseInRect", sh_NSMouseInRect), S("_NSInsetRect", sh_NSInsetRect), \
    S("_NSOffsetRect", sh_NSOffsetRect), S("_NSIntegralRect", sh_NSIntegralRect), S("_NSUnionRect", sh_NSUnionRect), \
    S("_NSIntersectionRect", sh_NSIntersectionRect), S("_NSIntersectsRect", sh_NSIntersectsRect), \
    S("_NSContainsRect", sh_NSContainsRect), S("_NSDivideRect", sh_NSDivideRect), S("_NSUnionRange", sh_NSUnionRange), \
    S("_NSIntersectionRange", sh_NSIntersectionRange), S("_NSAllocateObject", sh_NSAllocateObject), \
    S("_NSDeallocateObject", sh_NSDeallocateObject), S("_NSPageSize", sh_NSPageSize), \
    S("_NSGenericException", &fk_generic_p), S("_NSInvalidArgumentException", &fk_invalidArg_p), \
    S("_NSRangeException", &fk_range_p), S("_NSInternalInconsistencyException", &fk_internal_p), \
    S("_NSCocoaErrorDomain", &fk_cocoaDomain_p), S("_NSPOSIXErrorDomain", &fk_posixDomain_p), \
    S("_NSOSStatusErrorDomain", &fk_osstatusDomain_p), S("_NSLocalizedDescriptionKey", &k_locdesc_p), \
    S("_NSLocalizedFailureReasonErrorKey", &fk_failReason_p), S("_NSUnderlyingErrorKey", &fk_underlying_p), \
    S("_NSFilePathErrorKey", &fk_filePath_p), S("_NSFileSize", &fk_fileSize_p), \
    S("_NSDefaultRunLoopMode", &fk_defMode_p), S("_NSRunLoopCommonModes", &fk_commonModes_p), \
    S("_NSEventTrackingRunLoopMode", &fk_trackMode_p), S("_NSModalPanelRunLoopMode", &fk_modalMode_p), \
    S("_NSThreadWillExitNotification", &fk_threadWill_p), S("_NSUserDefaultsDidChangeNotification", &fk_udChanged_p), \
    S("_NSFoundationVersionNumber", &ns_found_version), S("_NSZeroRect", &ns_zero_rect), S("_NSZeroPoint", &ns_zero_rect), \
    S("_NSZeroSize", &ns_zero_rect),

/* クラスとメソッドをそろえる */
static void fnd_init(void) {
    ocls *O = C_NSObject;
    /* 文字列 */
    C_NSString = bclass("NSString", O, 0);
    C_NSMutableString = bclass("NSMutableString", C_NSString, 0);
    C_NSCFString = bclass("__NSCFString", C_NSMutableString, 0);
    C_NSConstStr = bclass("__NSCFConstantString", C_NSCFString, 0);
    bclass("NSConstantString", C_NSConstStr, 0);
    bproto(C_NSString, "NSCopying"); bproto(C_NSString, "NSMutableCopying"); bproto(C_NSString, "NSSecureCoding");
    ocls *c = C_NSString;
    bmeth(c, "+string", ns_str_cl_string); bmeth(c, "+stringWithString:", ns_str_cl_withString);
    bmeth(c, "+stringWithUTF8String:", ns_str_cl_utf8); bmeth(c, "+stringWithCString:encoding:", ns_str_cl_cstr);
    bmeth(c, "+stringWithCString:", ns_str_cl_utf8);
    bmeth(c, "+stringWithFormat:", ns_str_cl_format); bmeth(c, "+localizedStringWithFormat:", ns_str_cl_format);
    bmeth(c, "+stringWithCharacters:length:", ns_str_cl_chars);
    bmeth(c, "+stringWithContentsOfFile:encoding:error:", ns_str_cl_file); bmeth(c, "+stringWithContentsOfURL:encoding:error:", ns_str_cl_url);
    bmeth(c, "-init", ns_str_init); bmeth(c, "-initWithString:", ns_str_initWithString); bmeth(c, "-initWithUTF8String:", ns_str_initUtf8);
    bmeth(c, "-initWithCString:encoding:", ns_str_initCstr); bmeth(c, "-initWithFormat:", ns_str_initFormat);
    bmeth(c, "-initWithFormat:arguments:", ns_str_initFormatArgs); bmeth(c, "-initWithCharacters:length:", ns_str_initChars);
    bmeth(c, "-initWithBytes:length:encoding:", ns_str_initBytes); bmeth(c, "-initWithData:encoding:", ns_str_initData);
    bmeth(c, "-initWithContentsOfFile:encoding:error:", ns_str_initFile); bmeth(c, "-initWithCapacity:", ns_str_initCap);
    bmeth(c, "-length", ns_str_length); bmeth(c, "-characterAtIndex:", ns_str_charAt); bmeth(c, "-getCharacters:range:", ns_str_getChars);
    bmeth(c, "-UTF8String", ns_str_utf8); bmeth(c, "-cStringUsingEncoding:", ns_str_cstr); bmeth(c, "-fileSystemRepresentation", ns_str_utf8);
    bmeth(c, "-cString", ns_str_utf8); bmeth(c, "-getCString:maxLength:encoding:", ns_str_getCString);
    bmeth(c, "-lengthOfBytesUsingEncoding:", ns_str_lenBytes); bmeth(c, "-maximumLengthOfBytesUsingEncoding:", ns_str_maxLenBytes);
    bmeth(c, "-dataUsingEncoding:", ns_str_data); bmeth(c, "-dataUsingEncoding:allowLossyConversion:", ns_str_data2);
    bmeth(c, "-description", ns_str_desc); bmeth(c, "-isEqual:", ns_str_isEqual); bmeth(c, "-isEqualToString:", ns_str_isEqual);
    bmeth(c, "-hash", ns_str_hash); bmeth(c, "-compare:", ns_str_compare); bmeth(c, "-compare:options:", ns_str_compareOpt);
    bmeth(c, "-caseInsensitiveCompare:", ns_str_icompare); bmeth(c, "-localizedCompare:", ns_str_compare);
    bmeth(c, "-localizedCaseInsensitiveCompare:", ns_str_icompare); bmeth(c, "-localizedStandardCompare:", ns_str_icompare);
    bmeth(c, "-hasPrefix:", ns_str_hasPrefix); bmeth(c, "-hasSuffix:", ns_str_hasSuffix); bmeth(c, "-containsString:", ns_str_contains);
    bmeth(c, "-localizedCaseInsensitiveContainsString:", ns_str_icontains);
    bmeth(c, "-rangeOfString:", ns_str_range); bmeth(c, "-rangeOfString:options:", ns_str_rangeOpt);
    bmeth(c, "-stringByAppendingString:", ns_str_append); bmeth(c, "-stringByAppendingFormat:", ns_str_appendFormat);
    bmeth(c, "-substringFromIndex:", ns_str_from); bmeth(c, "-substringToIndex:", ns_str_to); bmeth(c, "-substringWithRange:", ns_str_sub);
    bmeth(c, "-componentsSeparatedByString:", ns_str_split);
    bmeth(c, "-stringByReplacingOccurrencesOfString:withString:", ns_str_replace);
    bmeth(c, "-stringByReplacingOccurrencesOfString:withString:options:range:", ns_str_replace4);
    bmeth(c, "-stringByTrimmingCharactersInSet:", ns_str_trim);
    bmeth(c, "-uppercaseString", ns_str_upper); bmeth(c, "-lowercaseString", ns_str_lower); bmeth(c, "-capitalizedString", ns_str_cap);
    bmeth(c, "-localizedUppercaseString", ns_str_upper); bmeth(c, "-localizedLowercaseString", ns_str_lower);
    bmeth(c, "-intValue", ns_str_int); bmeth(c, "-integerValue", ns_str_long); bmeth(c, "-longLongValue", ns_str_long);
    bmeth(c, "-floatValue", ns_str_float); bmeth(c, "-doubleValue", ns_str_double); bmeth(c, "-boolValue", ns_str_bool);
    bmeth(c, "-copyWithZone:", ns_str_copy); bmeth(c, "-mutableCopyWithZone:", ns_str_mcopy);
    bmeth(c, "-lastPathComponent", ns_str_lastPath); bmeth(c, "-pathExtension", ns_str_ext);
    bmeth(c, "-stringByDeletingLastPathComponent", ns_str_delLast); bmeth(c, "-stringByDeletingPathExtension", ns_str_delExt);
    bmeth(c, "-stringByAppendingPathComponent:", ns_str_addPath); bmeth(c, "-stringByAppendingPathExtension:", ns_str_addExt);
    bmeth(c, "-stringByExpandingTildeInPath", ns_str_tilde); bmeth(c, "-stringByStandardizingPath", ns_str_tilde);
    bmeth(c, "-pathComponents", ns_str_pathComps); bmeth(c, "-isAbsolutePath", ns_str_isAbs);
    bmeth(c, "-writeToFile:atomically:encoding:error:", ns_str_write); bmeth(c, "-writeToURL:atomically:encoding:error:", ns_str_writeURL);
    c = C_NSMutableString;
    bmeth(c, "+stringWithCapacity:", ns_str_cl_string);
    bmeth(c, "-appendString:", ns_mstr_append); bmeth(c, "-appendFormat:", ns_mstr_appendFormat); bmeth(c, "-setString:", ns_mstr_set);
    bmeth(c, "-insertString:atIndex:", ns_mstr_insert); bmeth(c, "-deleteCharactersInRange:", ns_mstr_delete);
    bmeth(c, "-replaceCharactersInRange:withString:", ns_mstr_replaceRange);
    bmeth(c, "-replaceOccurrencesOfString:withString:options:range:", ns_mstr_replaceOcc);
    C_NSCharSet = bclass("NSCharacterSet", O, sizeof(struct ocset));
    bclass("NSMutableCharacterSet", C_NSCharSet, 0);
    c = C_NSCharSet;
    bmeth(c, "+whitespaceCharacterSet", cs_ws); bmeth(c, "+whitespaceAndNewlineCharacterSet", cs_wsnl);
    bmeth(c, "+newlineCharacterSet", cs_nl); bmeth(c, "+decimalDigitCharacterSet", cs_digit);
    bmeth(c, "+alphanumericCharacterSet", cs_alnum); bmeth(c, "+letterCharacterSet", cs_letter);
    bmeth(c, "+punctuationCharacterSet", cs_punct); bmeth(c, "+uppercaseLetterCharacterSet", cs_upper);
    bmeth(c, "+lowercaseLetterCharacterSet", cs_lower); bmeth(c, "+characterSetWithCharactersInString:", cs_withChars);
    bmeth(c, "-characterIsMember:", cs_member); bmeth(c, "-dealloc", cs_dealloc);

    /* 数 */
    ocls *val = C_NSValue = bclass("NSValue", O, sizeof(struct ovalue));
    C_NSNumber = bclass("NSNumber", val, sizeof(void *));
    C_NSCFNumber = bclass("__NSCFNumber", C_NSNumber, 0);
    C_NSCFBool = bclass("__NSCFBoolean", C_NSNumber, 0);
    c = C_NSNumber;
    bproto(c, "NSCopying");
    bmeth(c, "+numberWithBool:", ns_num_bool); bmeth(c, "+numberWithChar:", ns_num_char); bmeth(c, "+numberWithUnsignedChar:", ns_num_uchar);
    bmeth(c, "+numberWithShort:", ns_num_short); bmeth(c, "+numberWithUnsignedShort:", ns_num_ushort);
    bmeth(c, "+numberWithInt:", ns_num_int); bmeth(c, "+numberWithUnsignedInt:", ns_num_uint);
    bmeth(c, "+numberWithLong:", ns_num_long); bmeth(c, "+numberWithUnsignedLong:", ns_num_long);
    bmeth(c, "+numberWithLongLong:", ns_num_long); bmeth(c, "+numberWithUnsignedLongLong:", ns_num_long);
    bmeth(c, "+numberWithInteger:", ns_num_long); bmeth(c, "+numberWithUnsignedInteger:", ns_num_long);
    bmeth(c, "+numberWithFloat:", ns_num_float); bmeth(c, "+numberWithDouble:", ns_num_double);
    bmeth(c, "-initWithInt:", ns_num_initInt); bmeth(c, "-initWithInteger:", ns_num_initLong); bmeth(c, "-initWithLong:", ns_num_initLong);
    bmeth(c, "-initWithLongLong:", ns_num_initLong); bmeth(c, "-initWithUnsignedInteger:", ns_num_initLong);
    bmeth(c, "-initWithDouble:", ns_num_initDouble); bmeth(c, "-initWithFloat:", ns_num_initFloat); bmeth(c, "-initWithBool:", ns_num_initBool);
    bmeth(c, "-boolValue", ns_num_boolV); bmeth(c, "-charValue", ns_num_charV); bmeth(c, "-unsignedCharValue", ns_num_charV);
    bmeth(c, "-shortValue", ns_num_shortV); bmeth(c, "-intValue", ns_num_intV); bmeth(c, "-unsignedIntValue", ns_num_intV);
    bmeth(c, "-integerValue", ns_num_longV); bmeth(c, "-unsignedIntegerValue", ns_num_longV); bmeth(c, "-longValue", ns_num_longV);
    bmeth(c, "-unsignedLongValue", ns_num_longV); bmeth(c, "-longLongValue", ns_num_longV); bmeth(c, "-unsignedLongLongValue", ns_num_longV);
    bmeth(c, "-floatValue", ns_num_floatV); bmeth(c, "-doubleValue", ns_num_doubleV); bmeth(c, "-stringValue", ns_num_stringV);
    bmeth(c, "-description", ns_num_stringV); bmeth(c, "-descriptionWithLocale:", ns_num_stringV);
    bmeth(c, "-isEqual:", ns_num_isEqual); bmeth(c, "-isEqualToNumber:", ns_num_isEqual); bmeth(c, "-compare:", ns_num_compare);
    bmeth(c, "-hash", ns_num_hash); bmeth(c, "-objCType", ns_num_type); bmeth(c, "-copyWithZone:", ns_self_copy);
    c = C_NSValue;
    bmeth(c, "+valueWithBytes:objCType:", ns_val_cl_bytes); bmeth(c, "+value:withObjCType:", ns_val_cl_bytes);
    bmeth(c, "+valueWithPointer:", ns_val_cl_ptr); bmeth(c, "+valueWithNonretainedObject:", ns_val_cl_nonret);
    bmeth(c, "+valueWithPoint:", ns_val_cl_point); bmeth(c, "+valueWithSize:", ns_val_cl_size); bmeth(c, "+valueWithRect:", ns_val_cl_rect);
    bmeth(c, "+valueWithRange:", ns_val_cl_range);
    bmeth(c, "-pointValue", ns_val_point); bmeth(c, "-sizeValue", ns_val_size); bmeth(c, "-rectValue", ns_val_rect);
    bmeth(c, "-rangeValue", ns_val_range); bmeth(c, "-pointerValue", ns_val_ptr); bmeth(c, "-nonretainedObjectValue", ns_val_ptr);
    bmeth(c, "-getValue:", ns_val_getValue); bmeth(c, "-getValue:size:", ns_val_getValueSize); bmeth(c, "-objCType", ns_val_type);
    bmeth(c, "-isEqual:", ns_val_isEqual); bmeth(c, "-copyWithZone:", ns_self_copy);
    C_NSNull = bclass("NSNull", O, 0);
    bmeth(C_NSNull, "+null", o_nil); /* 下で置きかえる */

    /* 配列 */
    C_NSArray = bclass("NSArray", O, 0);
    C_NSMutableArray = bclass("NSMutableArray", C_NSArray, 0);
    C_NSCFArray = bclass("__NSCFArray", C_NSMutableArray, 0);
    bclass("__NSArrayI", C_NSCFArray, 0);
    bclass("__NSArrayM", C_NSCFArray, 0);
    bproto(C_NSArray, "NSCopying"); bproto(C_NSArray, "NSMutableCopying"); bproto(C_NSArray, "NSFastEnumeration");
    c = C_NSArray;
    bmeth(c, "+array", ns_arr_cl_array); bmeth(c, "+arrayWithObject:", ns_arr_cl_obj); bmeth(c, "+arrayWithObjects:", ns_arr_cl_objs);
    bmeth(c, "+arrayWithObjects:count:", ns_arr_cl_objsCount); bmeth(c, "+arrayWithArray:", ns_arr_cl_arr);
    bmeth(c, "-init", ns_arr_init); bmeth(c, "-initWithObjects:", ns_arr_initObjs); bmeth(c, "-initWithObjects:count:", ns_arr_initObjsCount);
    bmeth(c, "-initWithArray:", ns_arr_initArr); bmeth(c, "-initWithArray:copyItems:", ns_arr_initArrCopy); bmeth(c, "-initWithCapacity:", ns_arr_initCap);
    bmeth(c, "-count", ns_arr_count); bmeth(c, "-objectAtIndex:", ns_arr_at); bmeth(c, "-objectAtIndexedSubscript:", ns_arr_at);
    bmeth(c, "-firstObject", ns_arr_first); bmeth(c, "-lastObject", ns_arr_last); bmeth(c, "-containsObject:", ns_arr_contains);
    bmeth(c, "-indexOfObject:", ns_arr_indexOf); bmeth(c, "-indexOfObjectIdenticalTo:", ns_arr_indexOfId);
    bmeth(c, "-countByEnumeratingWithState:objects:count:", ns_arr_enum); bmeth(c, "-objectEnumerator", ns_arr_objEnum);
    bmeth(c, "-reverseObjectEnumerator", ns_arr_revEnum); bmeth(c, "-reverseObjects", ns_arr_revObjects);
    bmeth(c, "-componentsJoinedByString:", ns_arr_join);
    bmeth(c, "-arrayByAddingObject:", ns_arr_adding); bmeth(c, "-arrayByAddingObjectsFromArray:", ns_arr_addingArr);
    bmeth(c, "-subarrayWithRange:", ns_arr_sub); bmeth(c, "-sortedArrayUsingSelector:", ns_arr_sortSel);
    bmeth(c, "-sortedArrayUsingComparator:", ns_arr_sortBlk); bmeth(c, "-sortedArrayUsingFunction:context:", ns_arr_sortFn);
    bmeth(c, "-enumerateObjectsUsingBlock:", ns_arr_each); bmeth(c, "-enumerateObjectsWithOptions:usingBlock:", ns_arr_eachOpt);
    bmeth(c, "-indexOfObjectPassingTest:", ns_arr_indexPassing);
    bmeth(c, "-makeObjectsPerformSelector:", ns_arr_perform); bmeth(c, "-makeObjectsPerformSelector:withObject:", ns_arr_perform1);
    bmeth(c, "-isEqual:", ns_arr_isEqual); bmeth(c, "-isEqualToArray:", ns_arr_isEqual); bmeth(c, "-getObjects:range:", ns_arr_getObjs);
    bmeth(c, "-copyWithZone:", ns_arr_copy); bmeth(c, "-mutableCopyWithZone:", ns_arr_copy); bmeth(c, "-valueForKey:", ns_arr_valueForKey);
    c = C_NSMutableArray;
    bmeth(c, "+arrayWithCapacity:", ns_arr_cl_cap);
    bmeth(c, "-addObject:", ns_marr_add); bmeth(c, "-addObjectsFromArray:", ns_marr_addArr); bmeth(c, "-insertObject:atIndex:", ns_marr_insert);
    bmeth(c, "-removeObjectAtIndex:", ns_marr_removeAt); bmeth(c, "-removeLastObject", ns_marr_removeLast);
    bmeth(c, "-removeAllObjects", ns_marr_removeAll); bmeth(c, "-removeObject:", ns_marr_remove);
    bmeth(c, "-removeObjectIdenticalTo:", ns_marr_removeId); bmeth(c, "-removeObjectsInRange:", ns_marr_removeRange);
    bmeth(c, "-removeObjectsInArray:", ns_marr_removeArr); bmeth(c, "-replaceObjectAtIndex:withObject:", ns_marr_replace);
    bmeth(c, "-setObject:atIndexedSubscript:", ns_marr_setAt); bmeth(c, "-exchangeObjectAtIndex:withObjectAtIndex:", ns_marr_exchange);
    bmeth(c, "-sortUsingSelector:", ns_marr_sortSel); bmeth(c, "-sortUsingComparator:", ns_marr_sortBlk);
    bmeth(c, "-sortUsingFunction:context:", ns_marr_sortFn); bmeth(c, "-setArray:", ns_marr_setArr);
    C_NSEnumerator = bclass("NSEnumerator", O, sizeof(struct oenum));
    c = C_NSEnumerator;
    bmeth(c, "-nextObject", ns_enum_next); bmeth(c, "-allObjects", ns_enum_all); bmeth(c, "-dealloc", ns_enum_dealloc);
    bmeth(c, "-countByEnumeratingWithState:objects:count:", ns_enum_fast);

    /* 辞書 */
    C_NSDictionary = bclass("NSDictionary", O, 0);
    C_NSMutableDictionary = bclass("NSMutableDictionary", C_NSDictionary, 0);
    C_NSCFDictionary = bclass("__NSCFDictionary", C_NSMutableDictionary, 0);
    bclass("__NSDictionaryI", C_NSCFDictionary, 0);
    bclass("__NSDictionaryM", C_NSCFDictionary, 0);
    bproto(C_NSDictionary, "NSCopying"); bproto(C_NSDictionary, "NSFastEnumeration");
    c = C_NSDictionary;
    bmeth(c, "+dictionary", ns_dict_cl_dict); bmeth(c, "+dictionaryWithObject:forKey:", ns_dict_cl_objKey);
    bmeth(c, "+dictionaryWithObjects:forKeys:count:", ns_dict_cl_objsKeysCount); bmeth(c, "+dictionaryWithObjectsAndKeys:", ns_dict_cl_objsAndKeys);
    bmeth(c, "+dictionaryWithDictionary:", ns_dict_cl_dictD); bmeth(c, "+dictionaryWithObjects:forKeys:", ns_dict_cl_objsKeys);
    bmeth(c, "-init", ns_dict_init); bmeth(c, "-initWithObjects:forKeys:count:", ns_dict_initObjsKeysCount);
    bmeth(c, "-initWithObjectsAndKeys:", ns_dict_initObjsAndKeys); bmeth(c, "-initWithDictionary:", ns_dict_initDict);
    bmeth(c, "-initWithObjects:forKeys:", ns_dict_initObjsKeys); bmeth(c, "-initWithCapacity:", ns_dict_initCap);
    bmeth(c, "-count", ns_dict_count); bmeth(c, "-objectForKey:", ns_dict_get); bmeth(c, "-objectForKeyedSubscript:", ns_dict_get);
    bmeth(c, "-valueForKey:", ns_dict_get); bmeth(c, "-allKeys", ns_dict_keys); bmeth(c, "-allValues", ns_dict_vals);
    bmeth(c, "-allKeysForObject:", ns_dict_keysFor); bmeth(c, "-countByEnumeratingWithState:objects:count:", ns_dict_enum);
    bmeth(c, "-keyEnumerator", ns_dict_keyEnum); bmeth(c, "-objectEnumerator", ns_dict_objEnum);
    bmeth(c, "-enumerateKeysAndObjectsUsingBlock:", ns_dict_each); bmeth(c, "-isEqual:", ns_dict_isEqual);
    bmeth(c, "-isEqualToDictionary:", ns_dict_isEqual); bmeth(c, "-copyWithZone:", ns_dict_copy); bmeth(c, "-mutableCopyWithZone:", ns_dict_copy);
    c = C_NSMutableDictionary;
    bmeth(c, "+dictionaryWithCapacity:", ns_dict_cl_cap);
    bmeth(c, "-setObject:forKey:", ns_mdict_set); bmeth(c, "-setObject:forKeyedSubscript:", ns_mdict_set); bmeth(c, "-setValue:forKey:", ns_mdict_set);
    bmeth(c, "-removeObjectForKey:", ns_mdict_remove); bmeth(c, "-removeAllObjects", ns_mdict_removeAll);
    bmeth(c, "-addEntriesFromDictionary:", ns_mdict_addEntries); bmeth(c, "-removeObjectsForKeys:", ns_mdict_removeKeys);

    /* 集まり */
    C_NSSet = bclass("NSSet", O, sizeof(struct oset));
    C_NSMutableSet = bclass("NSMutableSet", C_NSSet, 0);
    c = C_NSSet;
    bmeth(c, "+set", ns_set_cl_set); bmeth(c, "+setWithObject:", ns_set_cl_obj); bmeth(c, "+setWithObjects:", ns_set_cl_objs);
    bmeth(c, "+setWithArray:", ns_set_cl_arr); bmeth(c, "+setWithObjects:count:", ns_set_cl_objsCount);
    bmeth(c, "-init", ns_set_init); bmeth(c, "-initWithArray:", ns_set_initArr); bmeth(c, "-initWithCapacity:", ns_set_initCap);
    bmeth(c, "-count", ns_set_count); bmeth(c, "-member:", ns_set_member); bmeth(c, "-containsObject:", ns_set_contains);
    bmeth(c, "-allObjects", ns_set_all); bmeth(c, "-anyObject", ns_set_any); bmeth(c, "-countByEnumeratingWithState:objects:count:", ns_set_enum);
    bmeth(c, "-objectEnumerator", ns_set_objEnum); bmeth(c, "-enumerateObjectsUsingBlock:", ns_set_each);
    bmeth(c, "-copyWithZone:", ns_set_copy); bmeth(c, "-mutableCopyWithZone:", ns_set_mcopy); bmeth(c, "-dealloc", ns_set_dealloc);
    bmeth(c, "-description", ns_set_desc);
    c = C_NSMutableSet;
    bmeth(c, "+setWithCapacity:", ns_set_cl_set);
    bmeth(c, "-addObject:", ns_set_add); bmeth(c, "-addObjectsFromArray:", ns_set_addArr); bmeth(c, "-removeObject:", ns_set_remove);
    bmeth(c, "-removeAllObjects", ns_set_removeAll);

    /* データ */
    C_NSData = bclass("NSData", O, 0);
    C_NSMutableData = bclass("NSMutableData", C_NSData, 0);
    C_NSCFData = bclass("__NSCFData", C_NSMutableData, 0);
    c = C_NSData;
    bmeth(c, "+data", ns_data_cl_data); bmeth(c, "+dataWithBytes:length:", ns_data_cl_bytes);
    bmeth(c, "+dataWithBytesNoCopy:length:", ns_data_cl_bytesNC); bmeth(c, "+dataWithBytesNoCopy:length:freeWhenDone:", ns_data_cl_bytesNCF);
    bmeth(c, "+dataWithContentsOfFile:", ns_data_cl_file); bmeth(c, "+dataWithContentsOfURL:", ns_data_cl_url);
    bmeth(c, "+dataWithData:", ns_data_cl_data2);
    bmeth(c, "-init", ns_data_init); bmeth(c, "-initWithBytes:length:", ns_data_initBytes);
    bmeth(c, "-initWithBytesNoCopy:length:freeWhenDone:", ns_data_initBytesNCF); bmeth(c, "-initWithContentsOfFile:", ns_data_initFile);
    bmeth(c, "-initWithContentsOfURL:", ns_data_initURL); bmeth(c, "-initWithData:", ns_data_initData);
    bmeth(c, "-initWithBase64EncodedString:options:", ns_data_initB64);
    bmeth(c, "-bytes", ns_data_bytes); bmeth(c, "-length", ns_data_len); bmeth(c, "-getBytes:length:", ns_data_getBytes);
    bmeth(c, "-getBytes:range:", ns_data_getBytesR); bmeth(c, "-subdataWithRange:", ns_data_sub);
    bmeth(c, "-isEqual:", ns_data_isEqual); bmeth(c, "-isEqualToData:", ns_data_isEqual);
    bmeth(c, "-writeToFile:atomically:", ns_data_write); bmeth(c, "-writeToURL:atomically:", ns_data_writeURL);
    bmeth(c, "-writeToFile:options:error:", ns_data_writeOpt); bmeth(c, "-base64EncodedStringWithOptions:", ns_data_b64);
    bmeth(c, "-description", ns_data_desc); bmeth(c, "-copyWithZone:", ns_data_copy); bmeth(c, "-mutableCopyWithZone:", ns_data_copy);
    c = C_NSMutableData;
    bmeth(c, "+dataWithLength:", ns_data_cl_len); bmeth(c, "+dataWithCapacity:", ns_data_cl_cap);
    bmeth(c, "-initWithLength:", ns_data_initLen); bmeth(c, "-initWithCapacity:", ns_data_initLen);
    bmeth(c, "-mutableBytes", ns_mdata_bytes); bmeth(c, "-appendBytes:length:", ns_mdata_append); bmeth(c, "-appendData:", ns_mdata_appendData);
    bmeth(c, "-setLength:", ns_mdata_setLen); bmeth(c, "-increaseLengthBy:", ns_mdata_incLen);
    bmeth(c, "-replaceBytesInRange:withBytes:", ns_mdata_replace); bmeth(c, "-resetBytesInRange:", ns_mdata_reset);

    /* URL */
    C_NSURL = bclass("NSURL", O, 0);
    c = C_NSURL;
    bmeth(c, "+fileURLWithPath:", ns_url_cl_file); bmeth(c, "+fileURLWithPath:isDirectory:", ns_url_cl_fileDir);
    bmeth(c, "+URLWithString:", ns_url_cl_str); bmeth(c, "+URLWithString:relativeToURL:", ns_url_cl_strRel);
    bmeth(c, "-initFileURLWithPath:", ns_url_initFile); bmeth(c, "-initWithString:", ns_url_initStr);
    bmeth(c, "-path", ns_url_path); bmeth(c, "-absoluteString", ns_url_abs); bmeth(c, "-description", ns_url_abs);
    bmeth(c, "-relativePath", ns_url_path); bmeth(c, "-fileSystemRepresentation", ns_url_fsr);
    bmeth(c, "-lastPathComponent", ns_url_last); bmeth(c, "-pathExtension", ns_url_ext);
    bmeth(c, "-URLByAppendingPathComponent:", ns_url_addPath); bmeth(c, "-URLByDeletingLastPathComponent", ns_url_delLast);
    bmeth(c, "-URLByAppendingPathExtension:", ns_url_addExt); bmeth(c, "-isFileURL", o_yes); bmeth(c, "-scheme", ns_url_scheme);
    bmeth(c, "-isEqual:", ns_url_isEqual); bmeth(c, "-copyWithZone:", ns_self_copy);
    bmeth(c, "-startAccessingSecurityScopedResource", o_yes); bmeth(c, "-stopAccessingSecurityScopedResource", o_nop);

    /* 飾り付き文字列・段落 */
    C_NSAttrStr = bclass("NSAttributedString", O, 0);
    C_NSMutAttrStr = bclass("NSMutableAttributedString", C_NSAttrStr, 0);
    C_NSCFAttrStr = bclass("__NSCFAttributedString", C_NSMutAttrStr, 0);
    c = C_NSAttrStr;
    bmeth(c, "-init", ns_astr_init); bmeth(c, "-initWithString:", ns_astr_initStr); bmeth(c, "-initWithString:attributes:", ns_astr_initStrAttrs);
    bmeth(c, "-initWithAttributedString:", ns_astr_initAStr); bmeth(c, "-string", ns_astr_string); bmeth(c, "-length", ns_astr_len);
    bmeth(c, "-attributesAtIndex:effectiveRange:", ns_astr_attrsAt); bmeth(c, "-attribute:atIndex:effectiveRange:", ns_astr_attrAt);
    bmeth(c, "-copyWithZone:", ns_astr_copy); bmeth(c, "-mutableCopyWithZone:", ns_astr_copy);
    c = C_NSMutAttrStr;
    bmeth(c, "-addAttribute:value:range:", ns_mastr_addAttr); bmeth(c, "-addAttributes:range:", ns_mastr_addAttrs);
    bmeth(c, "-setAttributes:range:", ns_mastr_setAttrs); bmeth(c, "-removeAttribute:range:", ns_mastr_removeAttr);
    bmeth(c, "-replaceCharactersInRange:withString:", ns_mastr_replace); bmeth(c, "-appendAttributedString:", ns_mastr_appendA);
    bmeth(c, "-setAttributedString:", ns_mastr_setStr); bmeth(c, "-beginEditing", o_nop); bmeth(c, "-endEditing", o_nop);
    bmeth(c, "-appendString:", ns_mastr_append);
    C_NSParaStyle = bclass("NSParagraphStyle", O, 0);
    C_NSMutParaStyle = bclass("NSMutableParagraphStyle", C_NSParaStyle, 0);
    c = C_NSParaStyle;
    bmeth(c, "+defaultParagraphStyle", ns_ps_default); bmeth(c, "-init", ns_ps_init); bmeth(c, "-copyWithZone:", ns_ps_copy);
    bmeth(c, "-mutableCopyWithZone:", ns_ps_copy); bmeth(c, "-alignment", ns_ps_align); bmeth(c, "-lineBreakMode", ns_ps_lb);
    bmeth(c, "-setAlignment:", ns_ps_setAlign); bmeth(c, "-setLineBreakMode:", ns_ps_setLB);
#define PS_REG(name, get, set) bmeth(c, "-" get, ns_ps_##name); bmeth(c, "-" set ":", ns_ps_set_##name);
    PS_REG(lineSpacing, "lineSpacing", "setLineSpacing") PS_REG(paraSpacing, "paragraphSpacing", "setParagraphSpacing")
    PS_REG(paraSpacingBefore, "paragraphSpacingBefore", "setParagraphSpacingBefore")
    PS_REG(firstIndent, "firstLineHeadIndent", "setFirstLineHeadIndent") PS_REG(headIndent, "headIndent", "setHeadIndent")
    PS_REG(tailIndent, "tailIndent", "setTailIndent") PS_REG(lineMult, "lineHeightMultiple", "setLineHeightMultiple")
    PS_REG(minLine, "minimumLineHeight", "setMinimumLineHeight") PS_REG(maxLine, "maximumLineHeight", "setMaximumLineHeight")
    PS_REG(tabInterval, "defaultTabInterval", "setDefaultTabInterval")

    /* 時間 */
    C_NSDate = bclass("NSDate", O, sizeof(struct odate));
    c = C_NSDate;
    bmeth(c, "+date", ns_date_cl_date); bmeth(c, "+now", ns_date_cl_date); bmeth(c, "+dateWithTimeIntervalSinceNow:", ns_date_cl_sinceNow);
    bmeth(c, "+dateWithTimeIntervalSince1970:", ns_date_cl_since1970); bmeth(c, "+dateWithTimeIntervalSinceReferenceDate:", ns_date_cl_sinceRef);
    bmeth(c, "+distantFuture", ns_date_cl_future); bmeth(c, "+distantPast", ns_date_cl_past);
    bmeth(c, "+timeIntervalSinceReferenceDate", ns_date_cl_refNow);
    bmeth(c, "-init", ns_date_init); bmeth(c, "-initWithTimeIntervalSinceNow:", ns_date_initSinceNow);
    bmeth(c, "-initWithTimeIntervalSince1970:", ns_date_initSince1970); bmeth(c, "-initWithTimeIntervalSinceReferenceDate:", ns_date_initSinceRef);
    bmeth(c, "-timeIntervalSinceReferenceDate", ns_date_ref); bmeth(c, "-timeIntervalSince1970", ns_date_1970);
    bmeth(c, "-timeIntervalSinceNow", ns_date_sinceNow); bmeth(c, "-timeIntervalSinceDate:", ns_date_since);
    bmeth(c, "-dateByAddingTimeInterval:", ns_date_adding); bmeth(c, "-compare:", ns_date_compare); bmeth(c, "-isEqual:", ns_date_isEqual);
    bmeth(c, "-isEqualToDate:", ns_date_isEqual); bmeth(c, "-earlierDate:", ns_date_earlier); bmeth(c, "-laterDate:", ns_date_later);
    bmeth(c, "-description", ns_date_desc); bmeth(c, "-copyWithZone:", ns_self_copy);
    C_NSTimer = bclass("NSTimer", O, sizeof(struct otimer));
    c = C_NSTimer;
    bmeth(c, "+scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:", ns_timer_cl_sched);
    bmeth(c, "+scheduledTimerWithTimeInterval:repeats:block:", ns_timer_cl_schedBlk);
    bmeth(c, "+timerWithTimeInterval:target:selector:userInfo:repeats:", ns_timer_cl_make);
    bmeth(c, "+timerWithTimeInterval:repeats:block:", ns_timer_cl_makeBlk);
    bmeth(c, "-invalidate", ns_timer_invalidate); bmeth(c, "-fire", ns_timer_fire); bmeth(c, "-isValid", ns_timer_valid);
    bmeth(c, "-userInfo", ns_timer_info); bmeth(c, "-timeInterval", ns_timer_interval); bmeth(c, "-dealloc", ns_timer_dealloc);
    bmeth(c, "-setTolerance:", ns_timer_setTol); bmeth(c, "-fireDate", ns_timer_fireDate); bmeth(c, "-setFireDate:", ns_timer_setFireDate);
    C_NSRunLoop = bclass("NSRunLoop", O, 0);
    main_rl.isa = C_NSRunLoop;
    c = C_NSRunLoop;
    bmeth(c, "+mainRunLoop", ns_rl_main); bmeth(c, "+currentRunLoop", ns_rl_main); bmeth(c, "-run", ns_rl_run);
    bmeth(c, "-runUntilDate:", ns_rl_runUntil); bmeth(c, "-runMode:beforeDate:", ns_rl_runMode); bmeth(c, "-addTimer:forMode:", ns_rl_addTimer);
    bmeth(c, "-currentMode", ns_rl_currentMode); bmeth(c, "-getCFRunLoop", sh_CFRunLoopGetMain);
    C_NSThread = bclass("NSThread", O, 0);
    main_thr.isa = C_NSThread;
    c = C_NSThread;
    bmeth(c, "+isMainThread", ns_thr_isMain); bmeth(c, "-isMainThread", ns_thr_isMain); bmeth(c, "+mainThread", ns_thr_main);
    bmeth(c, "+currentThread", ns_thr_main); bmeth(c, "+sleepForTimeInterval:", ns_thr_sleep); bmeth(c, "+sleepUntilDate:", ns_thr_sleepUntil);
    bmeth(c, "+detachNewThreadWithBlock:", ns_thr_detachBlk); bmeth(c, "+detachNewThreadSelector:toTarget:withObject:", ns_thr_detachSel);
    bmeth(c, "+exit", ns_thr_exit); bmeth(c, "+isMultiThreaded", o_yes); bmeth(c, "-setName:", o_nop1); bmeth(c, "-name", o_nil);
    bmeth(c, "-threadDictionary", ns_dict_cl_dict);

    /* 知らせ */
    C_NSNotification = bclass("NSNotification", O, sizeof(struct onote));
    c = C_NSNotification;
    bmeth(c, "+notificationWithName:object:", ns_note_cl_make); bmeth(c, "+notificationWithName:object:userInfo:", ns_note_cl_make3);
    bmeth(c, "-name", ns_note_name); bmeth(c, "-object", ns_note_object); bmeth(c, "-userInfo", ns_note_info); bmeth(c, "-dealloc", ns_note_dealloc);
    C_NSNotifCenter = bclass("NSNotificationCenter", O, 0);
    def_center.isa = C_NSNotifCenter;
    C_NSObserverToken = bclass("__NSObserver", O, 0);
    c = C_NSNotifCenter;
    bmeth(c, "+defaultCenter", ns_nc_default); bmeth(c, "-addObserver:selector:name:object:", ns_nc_add);
    bmeth(c, "-addObserverForName:object:queue:usingBlock:", ns_nc_addBlk); bmeth(c, "-removeObserver:", ns_nc_remove);
    bmeth(c, "-removeObserver:name:object:", ns_nc_remove3); bmeth(c, "-postNotification:", ns_nc_post);
    bmeth(c, "-postNotificationName:object:", ns_nc_postName); bmeth(c, "-postNotificationName:object:userInfo:", ns_nc_postName3);
    bclass("NSDistributedNotificationCenter", C_NSNotifCenter, 0);
    C_NSUserDefaults = bclass("NSUserDefaults", O, 0);
    std_defaults.isa = C_NSUserDefaults;
    c = C_NSUserDefaults;
    bmeth(c, "+standardUserDefaults", ns_ud_std); bmeth(c, "-objectForKey:", ns_ud_get); bmeth(c, "-setObject:forKey:", ns_ud_set);
    bmeth(c, "-removeObjectForKey:", ns_ud_remove); bmeth(c, "-integerForKey:", ns_ud_int); bmeth(c, "-doubleForKey:", ns_ud_dbl);
    bmeth(c, "-floatForKey:", ns_ud_flt); bmeth(c, "-boolForKey:", ns_ud_bool); bmeth(c, "-stringForKey:", ns_ud_str);
    bmeth(c, "-arrayForKey:", ns_ud_get); bmeth(c, "-dictionaryForKey:", ns_ud_get); bmeth(c, "-dataForKey:", ns_ud_get);
    bmeth(c, "-setInteger:forKey:", ns_ud_setInt); bmeth(c, "-setDouble:forKey:", ns_ud_setDbl); bmeth(c, "-setFloat:forKey:", ns_ud_setFlt);
    bmeth(c, "-setBool:forKey:", ns_ud_setBool); bmeth(c, "-setValue:forKey:", ns_ud_set); bmeth(c, "-valueForKey:", ns_ud_get);
    bmeth(c, "-registerDefaults:", ns_ud_register); bmeth(c, "-synchronize", o_yes); bmeth(c, "-dictionaryRepresentation", ns_ud_dict);

    /* プロセス・束 (bundle)・ファイル */
    C_NSProcessInfo = bclass("NSProcessInfo", O, 0);
    proc_info.isa = C_NSProcessInfo;
    c = C_NSProcessInfo;
    bmeth(c, "+processInfo", ns_pi_info); bmeth(c, "-arguments", ns_pi_args); bmeth(c, "-environment", ns_pi_env);
    bmeth(c, "-processName", ns_pi_name); bmeth(c, "-processIdentifier", ns_pi_pid); bmeth(c, "-systemUptime", ns_pi_uptime);
    bmeth(c, "-processorCount", ns_pi_cpus); bmeth(c, "-activeProcessorCount", ns_pi_cpus); bmeth(c, "-physicalMemory", ns_pi_mem);
    bmeth(c, "-operatingSystemVersionString", ns_pi_osver); bmeth(c, "-hostName", ns_pi_host); bmeth(c, "-globallyUniqueString", ns_pi_guid);
    bmeth(c, "-operatingSystemVersion", ns_pi_osv); bmeth(c, "-isOperatingSystemAtLeastVersion:", ns_pi_atLeast);
    bmeth(c, "-disableSuddenTermination", o_nop); bmeth(c, "-enableSuddenTermination", o_nop);
    bmeth(c, "-disableAutomaticTermination:", ns_pi_nop); bmeth(c, "-enableAutomaticTermination:", ns_pi_nop);
    bmeth(c, "-beginActivityWithOptions:reason:", ns_pi_begin); bmeth(c, "-endActivity:", ns_pi_nop);
    bmeth(c, "-thermalState", o_no); bmeth(c, "-isLowPowerModeEnabled", o_no);
    C_NSBundle = bclass("NSBundle", O, 0);
    main_bundle.isa = C_NSBundle;
    c = C_NSBundle;
    bmeth(c, "+mainBundle", ns_bundle_main); bmeth(c, "+bundleForClass:", ns_bundle_main); bmeth(c, "+bundleWithIdentifier:", o_nil1);
    bmeth(c, "-bundlePath", ns_bundle_path); bmeth(c, "-resourcePath", ns_bundle_res); bmeth(c, "-executablePath", ns_bundle_exec);
    bmeth(c, "-bundleURL", ns_bundle_url); bmeth(c, "-resourceURL", ns_bundle_resURL);
    bmeth(c, "-pathForResource:ofType:", ns_bundle_pathFor); bmeth(c, "-URLForResource:withExtension:", ns_bundle_urlFor);
    bmeth(c, "-infoDictionary", ns_bundle_info); bmeth(c, "-objectForInfoDictionaryKey:", ns_bundle_infoKey);
    bmeth(c, "-bundleIdentifier", o_nil); bmeth(c, "-localizedStringForKey:value:table:", ns_bundle_localized);
    bmeth(c, "-loadNibNamed:owner:topLevelObjects:", ns_bundle_load);
    C_NSFileManager = bclass("NSFileManager", O, 0);
    file_mgr.isa = C_NSFileManager;
    c = C_NSFileManager;
    bmeth(c, "+defaultManager", ns_fm_default); bmeth(c, "-fileExistsAtPath:", ns_fm_exists);
    bmeth(c, "-fileExistsAtPath:isDirectory:", ns_fm_existsDir); bmeth(c, "-contentsOfDirectoryAtPath:error:", ns_fm_contents);
    bmeth(c, "-createDirectoryAtPath:withIntermediateDirectories:attributes:error:", ns_fm_mkdir);
    bmeth(c, "-createDirectoryAtURL:withIntermediateDirectories:attributes:error:", ns_fm_mkdirURL);
    bmeth(c, "-removeItemAtPath:error:", ns_fm_remove); bmeth(c, "-removeItemAtURL:error:", ns_fm_removeURL);
    bmeth(c, "-moveItemAtPath:toPath:error:", ns_fm_move); bmeth(c, "-copyItemAtPath:toPath:error:", ns_fm_copy);
    bmeth(c, "-currentDirectoryPath", ns_fm_cwd); bmeth(c, "-changeCurrentDirectoryPath:", ns_fm_chdir);
    bmeth(c, "-createFileAtPath:contents:attributes:", ns_fm_create); bmeth(c, "-contentsAtPath:", ns_fm_contentsAt);
    bmeth(c, "-isReadableFileAtPath:", ns_fm_readable); bmeth(c, "-isWritableFileAtPath:", ns_fm_writable);
    bmeth(c, "-URLsForDirectory:inDomains:", ns_fm_urls);
    bmeth(c, "-URLForDirectory:inDomain:appropriateForURL:create:error:", ns_fm_url);
    bmeth(c, "-temporaryDirectory", ns_fm_tmp); bmeth(c, "-homeDirectoryForCurrentUser", ns_fm_home);
    bmeth(c, "-attributesOfItemAtPath:error:", ns_fm_attrs);

    /* 例外・誤り */
    C_NSException = bclass("NSException", O, sizeof(struct oexc));
    c = C_NSException;
    bmeth(c, "+exceptionWithName:reason:userInfo:", ns_exc_cl_make); bmeth(c, "+raise:format:", ns_exc_cl_raise);
    bmeth(c, "-initWithName:reason:userInfo:", ns_exc_init); bmeth(c, "-raise", ns_exc_raise); bmeth(c, "-name", ns_exc_name);
    bmeth(c, "-reason", ns_exc_reason); bmeth(c, "-userInfo", ns_exc_info); bmeth(c, "-description", ns_exc_desc);
    C_NSError = bclass("NSError", O, sizeof(struct oerr));
    c = C_NSError;
    bmeth(c, "+errorWithDomain:code:userInfo:", ns_err_cl_make); bmeth(c, "-initWithDomain:code:userInfo:", ns_err_init);
    bmeth(c, "-domain", ns_err_domain); bmeth(c, "-code", ns_err_code); bmeth(c, "-userInfo", ns_err_info);
    bmeth(c, "-localizedDescription", ns_err_desc); bmeth(c, "-description", ns_err_desc);

    C_NSAutoreleasePool = bclass("NSAutoreleasePool", O, sizeof(struct opool));
    c = C_NSAutoreleasePool;
    bmeth(c, "-init", ns_pool_init); bmeth(c, "-drain", ns_pool_drain); bmeth(c, "-release", ns_pool_drain); bmeth(c, "+addObject:", ns_pool_add);
    C_NSOperationQueue = bclass("NSOperationQueue", O, sizeof(struct oopq));
    main_opq.q.isa = C_NSOperationQueue;
    c = C_NSOperationQueue;
    bmeth(c, "+mainQueue", ns_opq_main); bmeth(c, "+currentQueue", ns_opq_current); bmeth(c, "-init", ns_opq_init);
    bmeth(c, "-addOperationWithBlock:", ns_opq_addBlk); bmeth(c, "-setMaxConcurrentOperationCount:", ns_opq_nop);
    bmeth(c, "-waitUntilAllOperationsAreFinished", ns_opq_wait); bmeth(c, "-setName:", o_nop1); bmeth(c, "-setQualityOfService:", ns_opq_nop);
    C_NSUUID = bclass("NSUUID", O, sizeof(struct ouuid));
    bmeth(C_NSUUID, "+UUID", ns_uuid_cl); bmeth(C_NSUUID, "-init", ns_uuid_init); bmeth(C_NSUUID, "-UUIDString", ns_uuid_str);
    bmeth(C_NSUUID, "-description", ns_uuid_str);
    C_NSFileHandle = bclass("NSFileHandle", O, sizeof(struct ofh));
    c = C_NSFileHandle;
    bmeth(c, "+fileHandleWithStandardOutput", ns_fh_out); bmeth(c, "+fileHandleWithStandardError", ns_fh_err);
    bmeth(c, "+fileHandleWithStandardInput", ns_fh_in); bmeth(c, "-writeData:", ns_fh_write);
    bmeth(c, "-readDataToEndOfFile", ns_fh_readAll); bmeth(c, "-availableData", ns_fh_avail);

    /* NSObject の残り (時間をおいて呼ぶなど) */
    c = O;
    bmeth(c, "-performSelector:withObject:afterDelay:", o_performAfter);
    bmeth(c, "-performSelector:withObject:afterDelay:inModes:", o_performAfterModes);
    bmeth(c, "+cancelPreviousPerformRequestsWithTarget:selector:object:", o_cancelPerf);
    bmeth(c, "+cancelPreviousPerformRequestsWithTarget:", o_cancelPerfAll);
    bmeth(c, "-performSelectorOnMainThread:withObject:waitUntilDone:", o_performMain);
    bmeth(c, "-performSelectorInBackground:withObject:", o_performBg);
}
