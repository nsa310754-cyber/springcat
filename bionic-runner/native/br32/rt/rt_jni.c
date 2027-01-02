/*
 * br32: JNI の橋渡し。
 *  - ゲストに渡す JNIEnv・JavaVM は下の 4GB に作った表 (中身は橋渡しの番地)
 *  - Java の物 (jobject) は 32bit の札にする: 局所 = (番号 << 2) | 1、大域 = | 2、弱い大域 = | 3
 *  - jmethodID・jfieldID も 32bit の札。メソッドは型の文字列も覚える (可変長の引数を読むため)
 */
#include <jni.h>
#include <android/asset_manager_jni.h>
#include <android/bitmap.h>
#include <android/native_window_jni.h>
#include <stdlib.h>
#include <string.h>
#include "rt.h"

void *g_host_vm;
static u32 g_genv;      /* ゲストの JNIEnv* (表への番地が入った 4 バイト) */
static u32 g_gvm;       /* ゲストの JavaVM* */

/* ------------------------------------------------------------------ 札 */

static JNIEnv *henv(gthread_t *t) {
    if (t->host_env) return t->host_env;
    JavaVM *vm = g_host_vm;
    JNIEnv *e = NULL;
    if (!vm) rt_fatal("JavaVM がまだありません");
    if ((*vm)->GetEnv(vm, (void **) &e, JNI_VERSION_1_6) != JNI_OK) {
        (*vm)->AttachCurrentThread(vm, &e, NULL);
        t->attached_by_us = 1;
    }
    t->host_env = e;
    return e;
}

u32 jni_local(gthread_t *t, void *obj) {
    if (!obj) return 0;
    if (t->nlocals == t->caplocals) {
        t->caplocals = t->caplocals ? t->caplocals * 2 : 256;
        t->locals = realloc(t->locals, t->caplocals * sizeof(void *));
    }
    t->locals[t->nlocals] = obj;
    return (t->nlocals++ << 2) | 1;
}

static void **g_globals;
static u32 g_nglobals, g_capglobals, g_gfree;   /* g_gfree = 番号 + 1 */
static pthread_mutex_t j_lock = PTHREAD_MUTEX_INITIALIZER;

static u32 global_put(void *obj, int weak) {
    if (!obj) return 0;
    pthread_mutex_lock(&j_lock);
    u32 i;
    if (g_gfree) {
        i = g_gfree - 1;
        g_gfree = (u32) (uintptr_t) g_globals[i];
    } else {
        if (g_nglobals == g_capglobals) {
            g_capglobals = g_capglobals ? g_capglobals * 2 : 1024;
            g_globals = realloc(g_globals, g_capglobals * sizeof(void *));
        }
        i = g_nglobals++;
    }
    g_globals[i] = obj;
    pthread_mutex_unlock(&j_lock);
    return (i << 2) | (weak ? 3u : 2u);
}

static void global_free(u32 h) {
    pthread_mutex_lock(&j_lock);
    u32 i = h >> 2;
    if (i < g_nglobals) {
        g_globals[i] = (void *) (uintptr_t) g_gfree;
        g_gfree = i + 1;
    }
    pthread_mutex_unlock(&j_lock);
}

void *jni_obj(gthread_t *t, u32 h) {
    if (!h) return NULL;
    u32 i = h >> 2;
    switch (h & 3) {
        case 1:
            if (i < t->nlocals) return t->locals[i];
            rt_log("JNI: こわれた局所の参照 %08x", h);
            return NULL;
        case 2: case 3: {
            pthread_mutex_lock(&j_lock);
            void *o = i < g_nglobals ? g_globals[i] : NULL;
            pthread_mutex_unlock(&j_lock);
            return o;
        }
        default:
            rt_log("JNI: 札ではない値 %08x", h);
            return NULL;
    }
}

void jni_push_frame(gthread_t *t) {
    if (t->nframes == t->capframes) {
        t->capframes = t->capframes ? t->capframes * 2 : 16;
        t->frames = realloc(t->frames, t->capframes * sizeof(u32));
    }
    t->frames[t->nframes++] = t->nlocals;
}

void jni_pop_frame(gthread_t *t) {
    if (!t->nframes) return;
    t->nlocals = t->frames[--t->nframes];
}

/* ID (メソッド・フィールド) */
typedef struct { void *id; char *sig; } jid_t;
static jid_t *g_ids;
static u32 g_nids, g_capids;
static u32 *g_idhash;
static u32 g_idhcap;

static u32 phash(void *p) { u64 v = (u64) (uintptr_t) p; v ^= v >> 29; v *= 0xbf58476d1ce4e5b9ull; return (u32) (v >> 32); }

static u32 id_put(void *id, const char *sig) {
    if (!id) return 0;
    pthread_mutex_lock(&j_lock);
    if ((g_nids + 1) * 2 > g_idhcap) {
        u32 nc = g_idhcap ? g_idhcap * 2 : 4096;
        u32 *nh = calloc(nc, sizeof(u32));
        for (u32 k = 0; k < g_nids; k++) {
            u32 j = phash(g_ids[k].id) & (nc - 1);
            while (nh[j]) j = (j + 1) & (nc - 1);
            nh[j] = k + 1;
        }
        free(g_idhash);
        g_idhash = nh;
        g_idhcap = nc;
    }
    u32 j = phash(id) & (g_idhcap - 1);
    while (g_idhash[j]) {
        jid_t *e = &g_ids[g_idhash[j] - 1];
        if (e->id == id) {
            if (!e->sig && sig) e->sig = strdup(sig);
            u32 r = g_idhash[j];
            pthread_mutex_unlock(&j_lock);
            return r << 2;
        }
        j = (j + 1) & (g_idhcap - 1);
    }
    if (g_nids == g_capids) {
        g_capids = g_capids ? g_capids * 2 : 2048;
        g_ids = realloc(g_ids, g_capids * sizeof(jid_t));
    }
    g_ids[g_nids].id = id;
    g_ids[g_nids].sig = sig ? strdup(sig) : NULL;
    g_nids++;
    g_idhash[j] = g_nids;
    u32 r = g_nids;
    pthread_mutex_unlock(&j_lock);
    return r << 2;
}

static void *id_get(u32 h, const char **sig) {
    if (!h) { if (sig) *sig = NULL; return NULL; }
    pthread_mutex_lock(&j_lock);
    u32 i = (h >> 2) - 1;
    void *r = NULL;
    const char *s = NULL;
    if (i < g_nids) { r = g_ids[i].id; s = g_ids[i].sig; }
    pthread_mutex_unlock(&j_lock);
    if (sig) *sig = s;
    return r;
}

/* "(ILjava/lang/String;[J)V" → 引数の文字 "ILL" と戻り値 'V' */
static int parse_sig(const char *sig, char *args, int cap, char *ret) {
    int n = 0;
    *ret = 'V';
    if (!sig || *sig != '(') return -1;
    const char *p = sig + 1;
    while (*p && *p != ')') {
        char t = *p;
        if (t == '[') {
            while (*p == '[') p++;
            if (*p == 'L') { while (*p && *p != ';') p++; }
            if (*p) p++;
            t = 'L';
        } else if (t == 'L') {
            while (*p && *p != ';') p++;
            if (*p) p++;
        } else p++;
        if (n < cap - 1) args[n++] = t;
    }
    args[n] = 0;
    if (*p == ')') { p++; *ret = (*p == '[') ? 'L' : *p; }
    return n;
}

/* ------------------------------------------------------------------ 引数の読み手 (... と va_list と jvalue*) */

typedef struct { int mode; gargs_t g; u32 va; } jargs_t; /* mode 0 = ...、1 = va_list、2 = jvalue* */

static u32 ja_u32(jargs_t *a) {
    if (a->mode == 0) return ga_u32(&a->g);
    u32 v = *(u32 *) G(a->va);
    a->va += a->mode == 2 ? 8 : 4;
    return v;
}

static u64 ja_u64(jargs_t *a) {
    if (a->mode == 0) return ga_u64(&a->g);
    if (a->mode == 1) a->va = (a->va + 7) & ~7u;
    u64 v;
    memcpy(&v, G(a->va), 8);
    a->va += 8;
    return v;
}

static void read_args(gthread_t *t, jargs_t *a, const char *types, jvalue *out) {
    for (int i = 0; types[i]; i++) {
        switch (types[i]) {
            case 'Z': out[i].z = (jboolean) ja_u32(a); break;
            case 'B': out[i].b = (jbyte) ja_u32(a); break;
            case 'C': out[i].c = (jchar) ja_u32(a); break;
            case 'S': out[i].s = (jshort) ja_u32(a); break;
            case 'I': out[i].i = (jint) ja_u32(a); break;
            case 'J': out[i].j = (jlong) ja_u64(a); break;
            case 'F':
                if (a->mode == 2) { u32 b = ja_u32(a); memcpy(&out[i].f, &b, 4); }
                else { u64 b = ja_u64(a); double d; memcpy(&d, &b, 8); out[i].f = (float) d; } /* ... では double に広がる */
                break;
            case 'D': { u64 b = ja_u64(a); memcpy(&out[i].d, &b, 8); break; }
            default: out[i].l = jni_obj(t, ja_u32(a)); break;
        }
    }
}

static void ret_jvalue(gthread_t *t, cpu_t *c, char r, jvalue v) {
    switch (r) {
        case 'V': break;
        case 'Z': ret_u32(c, v.z); break;
        case 'B': ret_u32(c, (u32) (s32) v.b); break;
        case 'C': ret_u32(c, v.c); break;
        case 'S': ret_u32(c, (u32) (s32) v.s); break;
        case 'I': ret_u32(c, (u32) v.i); break;
        case 'J': ret_u64(c, (u64) v.j); break;
        case 'F': { u32 b; memcpy(&b, &v.f, 4); ret_u32(c, b); break; }
        case 'D': { u64 b; memcpy(&b, &v.d, 8); ret_u64(c, b); break; }
        default: ret_u32(c, jni_local(t, v.l)); break;
    }
}

static const char TYPES[] = "LZBCSIJFDV"; /* Call<T>Method の並び */

/* call: 0 = 仮想、1 = 非仮想、2 = static、3 = NewObject */
static void do_call(gthread_t *t, cpu_t *c, int call, char rt, int mode) {
    JNIEnv *e = henv(t);
    jargs_t a;
    a.mode = mode;
    ga_init(&a.g, c);
    ga_u32(&a.g); /* env */
    u32 objh = ga_u32(&a.g);
    u32 clsh = call == 1 ? ga_u32(&a.g) : 0;
    u32 midh = ga_u32(&a.g);
    if (mode) a.va = ga_u32(&a.g);
    const char *sig;
    jmethodID mid = id_get(midh, &sig);
    char types[256], r;
    if (parse_sig(sig, types, sizeof types, &r) < 0) {
        rt_log("JNI: メソッドの型が分かりません (札 %08x)", midh);
        types[0] = 0;
    }
    jvalue args[256], v;
    v.j = 0;
    read_args(t, &a, types, args);
    jobject obj = jni_obj(t, objh);
    switch (call) {
        case 0:
            switch (rt) {
                case 'L': v.l = (*e)->CallObjectMethodA(e, obj, mid, args); break;
                case 'Z': v.z = (*e)->CallBooleanMethodA(e, obj, mid, args); break;
                case 'B': v.b = (*e)->CallByteMethodA(e, obj, mid, args); break;
                case 'C': v.c = (*e)->CallCharMethodA(e, obj, mid, args); break;
                case 'S': v.s = (*e)->CallShortMethodA(e, obj, mid, args); break;
                case 'I': v.i = (*e)->CallIntMethodA(e, obj, mid, args); break;
                case 'J': v.j = (*e)->CallLongMethodA(e, obj, mid, args); break;
                case 'F': v.f = (*e)->CallFloatMethodA(e, obj, mid, args); break;
                case 'D': v.d = (*e)->CallDoubleMethodA(e, obj, mid, args); break;
                default: (*e)->CallVoidMethodA(e, obj, mid, args); break;
            }
            break;
        case 1: {
            jclass cls = jni_obj(t, clsh);
            switch (rt) {
                case 'L': v.l = (*e)->CallNonvirtualObjectMethodA(e, obj, cls, mid, args); break;
                case 'Z': v.z = (*e)->CallNonvirtualBooleanMethodA(e, obj, cls, mid, args); break;
                case 'B': v.b = (*e)->CallNonvirtualByteMethodA(e, obj, cls, mid, args); break;
                case 'C': v.c = (*e)->CallNonvirtualCharMethodA(e, obj, cls, mid, args); break;
                case 'S': v.s = (*e)->CallNonvirtualShortMethodA(e, obj, cls, mid, args); break;
                case 'I': v.i = (*e)->CallNonvirtualIntMethodA(e, obj, cls, mid, args); break;
                case 'J': v.j = (*e)->CallNonvirtualLongMethodA(e, obj, cls, mid, args); break;
                case 'F': v.f = (*e)->CallNonvirtualFloatMethodA(e, obj, cls, mid, args); break;
                case 'D': v.d = (*e)->CallNonvirtualDoubleMethodA(e, obj, cls, mid, args); break;
                default: (*e)->CallNonvirtualVoidMethodA(e, obj, cls, mid, args); break;
            }
            break;
        }
        case 2:
            switch (rt) {
                case 'L': v.l = (*e)->CallStaticObjectMethodA(e, obj, mid, args); break;
                case 'Z': v.z = (*e)->CallStaticBooleanMethodA(e, obj, mid, args); break;
                case 'B': v.b = (*e)->CallStaticByteMethodA(e, obj, mid, args); break;
                case 'C': v.c = (*e)->CallStaticCharMethodA(e, obj, mid, args); break;
                case 'S': v.s = (*e)->CallStaticShortMethodA(e, obj, mid, args); break;
                case 'I': v.i = (*e)->CallStaticIntMethodA(e, obj, mid, args); break;
                case 'J': v.j = (*e)->CallStaticLongMethodA(e, obj, mid, args); break;
                case 'F': v.f = (*e)->CallStaticFloatMethodA(e, obj, mid, args); break;
                case 'D': v.d = (*e)->CallStaticDoubleMethodA(e, obj, mid, args); break;
                default: (*e)->CallStaticVoidMethodA(e, obj, mid, args); break;
            }
            break;
        default:
            v.l = (*e)->NewObjectA(e, obj, mid, args);
            rt = 'L';
            break;
    }
    ret_jvalue(t, c, rt, v);
}

/* ------------------------------------------------------------------ 配列 */

static const u8 ESZ[8] = {1, 1, 2, 2, 4, 8, 4, 8}; /* Z B C S I J F D */
static jclass g_arrcls[8];

static int array_kind(JNIEnv *e, jobject arr) {
    static const char *names[8] = {"[Z", "[B", "[C", "[S", "[I", "[J", "[F", "[D"};
    for (int k = 0; k < 8; k++) {
        if (!g_arrcls[k]) {
            jclass c = (*e)->FindClass(e, names[k]);
            g_arrcls[k] = (*e)->NewGlobalRef(e, c);
            (*e)->DeleteLocalRef(e, c);
        }
        if ((*e)->IsInstanceOf(e, arr, g_arrcls[k])) return k;
    }
    return 1;
}

static void region(JNIEnv *e, int k, int set, jarray a, jsize start, jsize len, void *buf) {
    switch (k) {
        case 0: if (set) (*e)->SetBooleanArrayRegion(e, a, start, len, buf); else (*e)->GetBooleanArrayRegion(e, a, start, len, buf); break;
        case 1: if (set) (*e)->SetByteArrayRegion(e, a, start, len, buf); else (*e)->GetByteArrayRegion(e, a, start, len, buf); break;
        case 2: if (set) (*e)->SetCharArrayRegion(e, a, start, len, buf); else (*e)->GetCharArrayRegion(e, a, start, len, buf); break;
        case 3: if (set) (*e)->SetShortArrayRegion(e, a, start, len, buf); else (*e)->GetShortArrayRegion(e, a, start, len, buf); break;
        case 4: if (set) (*e)->SetIntArrayRegion(e, a, start, len, buf); else (*e)->GetIntArrayRegion(e, a, start, len, buf); break;
        case 5: if (set) (*e)->SetLongArrayRegion(e, a, start, len, buf); else (*e)->GetLongArrayRegion(e, a, start, len, buf); break;
        case 6: if (set) (*e)->SetFloatArrayRegion(e, a, start, len, buf); else (*e)->GetFloatArrayRegion(e, a, start, len, buf); break;
        default: if (set) (*e)->SetDoubleArrayRegion(e, a, start, len, buf); else (*e)->GetDoubleArrayRegion(e, a, start, len, buf); break;
    }
}

static u32 elems_get(gthread_t *t, int k, u32 arrh, u32 iscopy) {
    JNIEnv *e = henv(t);
    jarray a = jni_obj(t, arrh);
    if (!a) return 0;
    jsize n = (*e)->GetArrayLength(e, a);
    u32 g = g_malloc((u32) n * ESZ[k] + 8);
    if (!g) return 0;
    region(e, k, 0, a, 0, n, G(g));
    if (iscopy) *(u8 *) G(iscopy) = 1;
    return g;
}

static void elems_release(gthread_t *t, int k, u32 arrh, u32 g, u32 mode) {
    JNIEnv *e = henv(t);
    jarray a = jni_obj(t, arrh);
    if (!g) return;
    if (a && mode != JNI_ABORT) region(e, k, 1, a, 0, (*e)->GetArrayLength(e, a), G(g));
    if (mode != JNI_COMMIT) g_free(g);
}

/* ------------------------------------------------------------------ 表の 1 つずつ */

static void jni_fn(cpu_t *c, void *data) {
    int idx = (int) (intptr_t) data;
    gthread_t *t = (gthread_t *) c;
    JNIEnv *e = henv(t);
    u32 *r = c->r;
    gargs_t g;
    /* Call<T>Method の仲間 */
    if (idx >= 34 && idx <= 63) { int k = (idx - 34) / 3; do_call(t, c, 0, TYPES[k], (idx - 34) % 3 == 0 ? 0 : (idx - 34) % 3); return; }
    if (idx >= 64 && idx <= 93) { int k = (idx - 64) / 3; do_call(t, c, 1, TYPES[k], (idx - 64) % 3); return; }
    if (idx >= 114 && idx <= 143) { int k = (idx - 114) / 3; do_call(t, c, 2, TYPES[k], (idx - 114) % 3); return; }
    if (idx >= 28 && idx <= 30) { do_call(t, c, 3, 'L', idx - 28); return; }
    /* フィールド */
    if ((idx >= 95 && idx <= 103) || (idx >= 145 && idx <= 153)) {
        int st = idx >= 145, k = idx - (st ? 145 : 95);
        jobject o = jni_obj(t, r[1]);
        jfieldID f = id_get(r[2], NULL);
        jvalue v;
        v.j = 0;
        switch (k) {
            case 0: v.l = st ? (*e)->GetStaticObjectField(e, o, f) : (*e)->GetObjectField(e, o, f); break;
            case 1: v.z = st ? (*e)->GetStaticBooleanField(e, o, f) : (*e)->GetBooleanField(e, o, f); break;
            case 2: v.b = st ? (*e)->GetStaticByteField(e, o, f) : (*e)->GetByteField(e, o, f); break;
            case 3: v.c = st ? (*e)->GetStaticCharField(e, o, f) : (*e)->GetCharField(e, o, f); break;
            case 4: v.s = st ? (*e)->GetStaticShortField(e, o, f) : (*e)->GetShortField(e, o, f); break;
            case 5: v.i = st ? (*e)->GetStaticIntField(e, o, f) : (*e)->GetIntField(e, o, f); break;
            case 6: v.j = st ? (*e)->GetStaticLongField(e, o, f) : (*e)->GetLongField(e, o, f); break;
            case 7: v.f = st ? (*e)->GetStaticFloatField(e, o, f) : (*e)->GetFloatField(e, o, f); break;
            default: v.d = st ? (*e)->GetStaticDoubleField(e, o, f) : (*e)->GetDoubleField(e, o, f); break;
        }
        ret_jvalue(t, c, "LZBCSIJFD"[k], v);
        return;
    }
    if ((idx >= 104 && idx <= 112) || (idx >= 154 && idx <= 162)) {
        int st = idx >= 154, k = idx - (st ? 154 : 104);
        ga_init(&g, c);
        ga_u32(&g);
        jobject o = jni_obj(t, ga_u32(&g));
        jfieldID f = id_get(ga_u32(&g), NULL);
        u64 x = (k == 6 || k == 8) ? ga_u64(&g) : ga_u32(&g);
        float fv;
        double dv;
        u32 xb = (u32) x;
        memcpy(&fv, &xb, 4);
        memcpy(&dv, &x, 8);
        switch (k) {
            case 0: if (st) (*e)->SetStaticObjectField(e, o, f, jni_obj(t, (u32) x)); else (*e)->SetObjectField(e, o, f, jni_obj(t, (u32) x)); break;
            case 1: if (st) (*e)->SetStaticBooleanField(e, o, f, (jboolean) x); else (*e)->SetBooleanField(e, o, f, (jboolean) x); break;
            case 2: if (st) (*e)->SetStaticByteField(e, o, f, (jbyte) x); else (*e)->SetByteField(e, o, f, (jbyte) x); break;
            case 3: if (st) (*e)->SetStaticCharField(e, o, f, (jchar) x); else (*e)->SetCharField(e, o, f, (jchar) x); break;
            case 4: if (st) (*e)->SetStaticShortField(e, o, f, (jshort) x); else (*e)->SetShortField(e, o, f, (jshort) x); break;
            case 5: if (st) (*e)->SetStaticIntField(e, o, f, (jint) x); else (*e)->SetIntField(e, o, f, (jint) x); break;
            case 6: if (st) (*e)->SetStaticLongField(e, o, f, (jlong) x); else (*e)->SetLongField(e, o, f, (jlong) x); break;
            case 7: if (st) (*e)->SetStaticFloatField(e, o, f, fv); else (*e)->SetFloatField(e, o, f, fv); break;
            default: if (st) (*e)->SetStaticDoubleField(e, o, f, dv); else (*e)->SetDoubleField(e, o, f, dv); break;
        }
        return;
    }
    /* 配列 */
    if (idx >= 175 && idx <= 182) {
        jsize n = (jsize) r[1];
        jarray a;
        switch (idx - 175) {
            case 0: a = (*e)->NewBooleanArray(e, n); break;
            case 1: a = (*e)->NewByteArray(e, n); break;
            case 2: a = (*e)->NewCharArray(e, n); break;
            case 3: a = (*e)->NewShortArray(e, n); break;
            case 4: a = (*e)->NewIntArray(e, n); break;
            case 5: a = (*e)->NewLongArray(e, n); break;
            case 6: a = (*e)->NewFloatArray(e, n); break;
            default: a = (*e)->NewDoubleArray(e, n); break;
        }
        ret_u32(c, jni_local(t, a));
        return;
    }
    if (idx >= 183 && idx <= 190) { ret_u32(c, elems_get(t, idx - 183, r[1], r[2])); return; }
    if (idx >= 191 && idx <= 198) { elems_release(t, idx - 191, r[1], r[2], r[3]); return; }
    if (idx >= 199 && idx <= 214) {
        int set = idx >= 207, k = idx - (set ? 207 : 199);
        u32 buf = *(u32 *) G(r[13]);
        region(e, k, set, jni_obj(t, r[1]), (jsize) r[2], (jsize) r[3], G(buf));
        return;
    }
    switch (idx) {
        case 4: ret_u32(c, 0x00010006); return;
        case 5: { /* DefineClass(env, name, loader, buf, len) */
            ga_init(&g, c);
            ga_u32(&g);
            u32 name = ga_u32(&g), loader = ga_u32(&g), buf = ga_u32(&g), len = ga_u32(&g);
            ret_u32(c, jni_local(t, (*e)->DefineClass(e, G(name), jni_obj(t, loader), G(buf), (jsize) len)));
            return;
        }
        case 6: ret_u32(c, jni_local(t, (*e)->FindClass(e, G(r[1])))); return;
        case 7: ret_u32(c, id_put((*e)->FromReflectedMethod(e, jni_obj(t, r[1])), NULL)); return;
        case 8: ret_u32(c, id_put((*e)->FromReflectedField(e, jni_obj(t, r[1])), NULL)); return;
        case 9: ret_u32(c, jni_local(t, (*e)->ToReflectedMethod(e, jni_obj(t, r[1]), id_get(r[2], NULL), (jboolean) r[3]))); return;
        case 10: ret_u32(c, jni_local(t, (*e)->GetSuperclass(e, jni_obj(t, r[1])))); return;
        case 11: ret_u32(c, (*e)->IsAssignableFrom(e, jni_obj(t, r[1]), jni_obj(t, r[2]))); return;
        case 12: ret_u32(c, jni_local(t, (*e)->ToReflectedField(e, jni_obj(t, r[1]), id_get(r[2], NULL), (jboolean) r[3]))); return;
        case 13: ret_u32(c, (u32) (*e)->Throw(e, jni_obj(t, r[1]))); return;
        case 14: ret_u32(c, (u32) (*e)->ThrowNew(e, jni_obj(t, r[1]), G(r[2]))); return;
        case 15: ret_u32(c, jni_local(t, (*e)->ExceptionOccurred(e))); return;
        case 16: (*e)->ExceptionDescribe(e); return;
        case 17: (*e)->ExceptionClear(e); return;
        case 18: rt_fatal("JNI FatalError: %s", (const char *) G(r[1]));
        case 19: jni_push_frame(t); ret_u32(c, 0); return;
        case 20: {
            void *res = jni_obj(t, r[1]);
            jni_pop_frame(t);
            ret_u32(c, jni_local(t, res));
            return;
        }
        case 21: ret_u32(c, global_put((*e)->NewGlobalRef(e, jni_obj(t, r[1])), 0)); return;
        case 22: {
            if ((r[1] & 3) == 2) { (*e)->DeleteGlobalRef(e, jni_obj(t, r[1])); global_free(r[1]); }
            return;
        }
        case 23: {
            if ((r[1] & 3) == 1 && (r[1] >> 2) < t->nlocals) {
                void *o = t->locals[r[1] >> 2];
                if (o) (*e)->DeleteLocalRef(e, o);
                t->locals[r[1] >> 2] = NULL;
            }
            return;
        }
        case 24: ret_u32(c, (*e)->IsSameObject(e, jni_obj(t, r[1]), jni_obj(t, r[2]))); return;
        case 25: ret_u32(c, jni_local(t, (*e)->NewLocalRef(e, jni_obj(t, r[1])))); return;
        case 26: ret_u32(c, 0); return;
        case 27: ret_u32(c, jni_local(t, (*e)->AllocObject(e, jni_obj(t, r[1])))); return;
        case 31: ret_u32(c, jni_local(t, (*e)->GetObjectClass(e, jni_obj(t, r[1])))); return;
        case 32: ret_u32(c, (*e)->IsInstanceOf(e, jni_obj(t, r[1]), jni_obj(t, r[2]))); return;
        case 33: ret_u32(c, id_put((*e)->GetMethodID(e, jni_obj(t, r[1]), G(r[2]), G(r[3])), G(r[3]))); return;
        case 94: ret_u32(c, id_put((*e)->GetFieldID(e, jni_obj(t, r[1]), G(r[2]), G(r[3])), NULL)); return;
        case 113: ret_u32(c, id_put((*e)->GetStaticMethodID(e, jni_obj(t, r[1]), G(r[2]), G(r[3])), G(r[3]))); return;
        case 144: ret_u32(c, id_put((*e)->GetStaticFieldID(e, jni_obj(t, r[1]), G(r[2]), G(r[3])), NULL)); return;
        case 163: ret_u32(c, jni_local(t, (*e)->NewString(e, G(r[1]), (jsize) r[2]))); return;
        case 164: ret_u32(c, (u32) (*e)->GetStringLength(e, jni_obj(t, r[1]))); return;
        case 165: case 224: {
            jstring s = jni_obj(t, r[1]);
            if (!s) { ret_u32(c, 0); return; }
            jsize n = (*e)->GetStringLength(e, s);
            u32 b = g_malloc((u32) n * 2 + 2);
            (*e)->GetStringRegion(e, s, 0, n, G(b));
            ((u16 *) G(b))[n] = 0;
            if (r[2]) *(u8 *) G(r[2]) = 1;
            ret_u32(c, b);
            return;
        }
        case 166: case 170: case 225: g_free(r[2]); return;
        case 167: ret_u32(c, jni_local(t, (*e)->NewStringUTF(e, r[1] ? G(r[1]) : NULL))); return;
        case 168: ret_u32(c, (u32) (*e)->GetStringUTFLength(e, jni_obj(t, r[1]))); return;
        case 169: {
            jstring s = jni_obj(t, r[1]);
            if (!s) { ret_u32(c, 0); return; }
            const char *h = (*e)->GetStringUTFChars(e, s, NULL);
            if (!h) { ret_u32(c, 0); return; }
            u32 b = g_strdup(h);
            (*e)->ReleaseStringUTFChars(e, s, h);
            if (r[2]) *(u8 *) G(r[2]) = 1;
            ret_u32(c, b);
            return;
        }
        case 171: ret_u32(c, (u32) (*e)->GetArrayLength(e, jni_obj(t, r[1]))); return;
        case 172: ret_u32(c, jni_local(t, (*e)->NewObjectArray(e, (jsize) r[1], jni_obj(t, r[2]), jni_obj(t, r[3])))); return;
        case 173: ret_u32(c, jni_local(t, (*e)->GetObjectArrayElement(e, jni_obj(t, r[1]), (jsize) r[2]))); return;
        case 174: (*e)->SetObjectArrayElement(e, jni_obj(t, r[1]), (jsize) r[2], jni_obj(t, r[3])); return;
        case 215: ret_u32(c, (u32) jni_register_natives(t, jni_obj(t, r[1]), r[2], (int) r[3])); return;
        case 216: ret_u32(c, (u32) (*e)->UnregisterNatives(e, jni_obj(t, r[1]))); return;
        case 217: ret_u32(c, (u32) (*e)->MonitorEnter(e, jni_obj(t, r[1]))); return;
        case 218: ret_u32(c, (u32) (*e)->MonitorExit(e, jni_obj(t, r[1]))); return;
        case 219: *(u32 *) G(r[1]) = g_gvm; ret_u32(c, 0); return;
        case 220: case 221: {
            u32 buf = *(u32 *) G(r[13]);
            if (idx == 220) (*e)->GetStringRegion(e, jni_obj(t, r[1]), (jsize) r[2], (jsize) r[3], G(buf));
            else (*e)->GetStringUTFRegion(e, jni_obj(t, r[1]), (jsize) r[2], (jsize) r[3], G(buf));
            return;
        }
        case 222: {
            jarray a = jni_obj(t, r[1]);
            if (!a) { ret_u32(c, 0); return; }
            ret_u32(c, elems_get(t, array_kind(e, a), r[1], r[2]));
            return;
        }
        case 223: {
            jarray a = jni_obj(t, r[1]);
            if (a) elems_release(t, array_kind(e, a), r[1], r[2], r[3]);
            return;
        }
        case 226: ret_u32(c, global_put((*e)->NewWeakGlobalRef(e, jni_obj(t, r[1])), 1)); return;
        case 227: if ((r[1] & 3) == 3) { (*e)->DeleteWeakGlobalRef(e, jni_obj(t, r[1])); global_free(r[1]); } return;
        case 228: ret_u32(c, (*e)->ExceptionCheck(e)); return;
        case 229: {
            u64 cap = (u64) r[2] | (u64) r[3] << 32;
            ret_u32(c, jni_local(t, (*e)->NewDirectByteBuffer(e, G(r[1]), (jlong) cap)));
            return;
        }
        case 230: {
            void *p = (*e)->GetDirectBufferAddress(e, jni_obj(t, r[1]));
            if (p && !is_low(p)) rt_log("JNI: ByteBuffer の場所 %p が下の 4GB の外です", p);
            ret_u32(c, GA(p));
            return;
        }
        case 231: ret_u64(c, (u64) (*e)->GetDirectBufferCapacity(e, jni_obj(t, r[1]))); return;
        case 232: ret_u32(c, r[1] ? (r[1] & 3) : 0); return;
        default:
            rt_log("JNI: まだ用意していない関数 %d", idx);
            ret_u32(c, 0);
            return;
    }
}

/* ------------------------------------------------------------------ JavaVM */

static void jvm_fn(cpu_t *c, void *data) {
    int idx = (int) (intptr_t) data;
    gthread_t *t = (gthread_t *) c;
    JavaVM *vm = g_host_vm;
    switch (idx) {
        case 3: ret_u32(c, (u32) JNI_ERR); return;            /* DestroyJavaVM */
        case 4: case 7: {                                       /* AttachCurrentThread(AsDaemon) */
            JNIEnv *e = NULL;
            JavaVMAttachArgs aa, *ap = NULL;
            if (c->r[2]) {
                const u32 *ga = G(c->r[2]);
                aa.version = (jint) ga[0];
                aa.name = ga[1] ? G(ga[1]) : NULL;
                aa.group = jni_obj(t, ga[2]);
                ap = &aa;
            }
            jint r = idx == 4 ? (*vm)->AttachCurrentThread(vm, &e, ap) : (*vm)->AttachCurrentThreadAsDaemon(vm, &e, ap);
            if (r == JNI_OK) { t->host_env = e; *(u32 *) G(c->r[1]) = g_genv; }
            ret_u32(c, (u32) r);
            return;
        }
        case 5: {                                               /* DetachCurrentThread */
            jint r = (*vm)->DetachCurrentThread(vm);
            t->host_env = NULL;
            t->nlocals = 0;
            t->nframes = 0;
            ret_u32(c, (u32) r);
            return;
        }
        case 6: {                                               /* GetEnv */
            JNIEnv *e = NULL;
            jint r = (*vm)->GetEnv(vm, (void **) &e, (jint) c->r[2]);
            if (r == JNI_OK) { t->host_env = e; *(u32 *) G(c->r[1]) = g_genv; }
            else *(u32 *) G(c->r[1]) = 0;
            ret_u32(c, (u32) r);
            return;
        }
        default: ret_u32(c, (u32) JNI_ERR); return;
    }
}

void jni_init(void) {
    u32 tab = g_calloc(233, 4);
    for (int i = 0; i < 233; i++) ((u32 *) G(tab))[i] = i < 4 ? 0 : thunk_new(jni_fn, (void *) (intptr_t) i, "JNIEnv");
    g_genv = g_calloc(1, 4);
    *(u32 *) G(g_genv) = tab;
    u32 vt = g_calloc(8, 4);
    for (int i = 3; i < 8; i++) ((u32 *) G(vt))[i] = thunk_new(jvm_fn, (void *) (intptr_t) i, "JavaVM");
    g_gvm = g_calloc(1, 4);
    *(u32 *) G(g_gvm) = vt;
}

u32 jni_guest_vm(void *host_vm) {
    if (host_vm) g_host_vm = host_vm;
    return g_gvm;
}

u32 jni_guest_env(gthread_t *t, void *host_env) {
    t->host_env = host_env;
    return g_genv;
}

/* ------------------------------------------------------------------ Java → ゲスト */

typedef struct { u32 magic; u32 key; int kind; char ret; char args[255]; } jfunc_t;
#define JF_MAGIC 0x4a463332u
#define NTRAMP 4096
extern char br32_tramp[];
static jfunc_t *g_tramps[NTRAMP];
static int g_ntramp;

typedef struct { u64 x[8]; double d[8]; u64 sp; } jregs_t;

static int shorty_to(const char *sh, char *ret, char *args) {
    /* shorty: 1 文字目が戻り値 */
    *ret = sh[0] ? sh[0] : 'V';
    int n = 0;
    for (const char *p = sh + 1; *p && n < 254; p++) args[n++] = *p;
    args[n] = 0;
    return n;
}

static void call_guest(jfunc_t *f, jregs_t *rg) {
    gthread_t *t = rt_self();
    void *prev_env = t->host_env;
    t->host_env = (void *) (uintptr_t) rg->x[0];
    jni_push_frame(t);
    u32 a[300];
    int n = 0, ngrn = 1, nsrn = 0;
    u32 so = 0;
    const u8 *stk = (const u8 *) (uintptr_t) rg->sp;
    a[n++] = g_genv;
    if (f->kind == 0) {
        /* JNI_OnLoad(vm, reserved) */
        a[0] = jni_guest_vm((void *) (uintptr_t) rg->x[0]);
        t->host_env = prev_env;
        a[n++] = 0;
    } else {
        a[n++] = jni_local(t, (void *) (uintptr_t) rg->x[1]);
        ngrn = 2;
        for (const char *p = f->args; *p; p++) {
            u64 v;
            int fp = (*p == 'F' || *p == 'D');
            if (fp) {
                if (nsrn < 8) { memcpy(&v, &rg->d[nsrn++], 8); }
                else { memcpy(&v, stk + so, 8); so += 8; }
                if (*p == 'F') v &= 0xffffffffu;
            } else {
                if (ngrn < 8) v = rg->x[ngrn++];
                else { memcpy(&v, stk + so, 8); so += 8; }
            }
            switch (*p) {
                case 'J': case 'D':
                    if (n & 1) a[n++] = 0;
                    a[n++] = (u32) v;
                    a[n++] = (u32) (v >> 32);
                    break;
                case 'L': case '[': a[n++] = jni_local(t, (void *) (uintptr_t) v); break;
                case 'Z': a[n++] = (u8) v; break;
                case 'B': a[n++] = (u32) (s32) (s8) v; break;
                case 'C': a[n++] = (u16) v; break;
                case 'S': a[n++] = (u32) (s32) (int16_t) v; break;
                default: a[n++] = (u32) v; break;
            }
            if (n > 290) break;
        }
    }
    u64 r = gcall64(f->key, n, a);
    u64 out = 0;
    double dout = 0;
    switch (f->kind == 0 ? 'I' : f->ret) {
        case 'V': break;
        case 'Z': out = (u8) r; break;
        case 'B': out = (u64) (s64) (s8) r; break;
        case 'C': out = (u16) r; break;
        case 'S': out = (u64) (s64) (int16_t) r; break;
        case 'I': out = (u64) (s64) (s32) r; break;
        case 'J': out = r; break;
        case 'F': { u64 b = (u32) r; memcpy(&dout, &b, 8); break; }
        case 'D': memcpy(&dout, &r, 8); break;
        default: {
            void *o = jni_obj(t, (u32) r);
            /* ゲストの局所の参照はこの呼び出しの中だけ。ホストの局所の参照にして返す */
            JNIEnv *e = henv(t);
            if (o && ((u32) r & 3) != 1) o = (*e)->NewLocalRef(e, o);
            out = (u64) (uintptr_t) o;
            break;
        }
    }
    jni_pop_frame(t);
    t->host_env = prev_env;
    rg->x[0] = out;
    rg->d[0] = dout;
}

static pthread_mutex_t jf_lock = PTHREAD_MUTEX_INITIALIZER;
typedef struct jfc { const br32_func_t *src; jfunc_t *f; struct jfc *next; } jfc_t;
static jfc_t *g_jfc[256];

/* 生成した .so の br32_func_t → 実行の時の形 */
static jfunc_t *from_export(const br32_func_t *bf) {
    u32 h = (u32) ((uintptr_t) bf >> 4) & 255;
    pthread_mutex_lock(&jf_lock);
    for (jfc_t *e = g_jfc[h]; e; e = e->next) if (e->src == bf) { pthread_mutex_unlock(&jf_lock); return e->f; }
    pthread_mutex_unlock(&jf_lock);
    const br32_desc_t *d = (const br32_desc_t *) ((const u8 *) bf + bf->desc);
    glib_t *l = NULL;
    for (glib_t *x = g_libs; x; x = x->next) if (x->desc == d) l = x;
    if (!l) {
        br32_register(d);
        for (glib_t *x = g_libs; x; x = x->next) if (x->desc == d) l = x;
        if (!l) rt_fatal("JNI: 部品が見つかりません");
    }
    jfunc_t *f = calloc(1, sizeof *f);
    f->magic = JF_MAGIC;
    f->key = l->base + bf->key;
    f->kind = (int) bf->kind;
    if (bf->kind == 2 && bf->sig) shorty_to((const char *) bf + bf->sig, &f->ret, f->args);
    else if (bf->kind == 3) { f->ret = 'J'; strcpy(f->args, "JJJJJJ"); }
    else f->ret = 'I';
    jfc_t *e = malloc(sizeof *e);
    e->src = bf;
    e->f = f;
    pthread_mutex_lock(&jf_lock);
    e->next = g_jfc[h];
    g_jfc[h] = e;
    pthread_mutex_unlock(&jf_lock);
    return f;
}

__attribute__((visibility("hidden"))) void br32_jni_call_local(void *fd, jregs_t *rg, int kind) {
    jfunc_t *f;
    if (kind == 1) {
        u32 i = (u32) (uintptr_t) fd;
        f = i < NTRAMP ? g_tramps[i] : NULL;
        if (!f) rt_fatal("JNI: 踏み台 %u が空です", i);
    } else f = from_export(fd);
    call_guest(f, rg);
}

int jni_register_natives(gthread_t *t, void *cls, u32 methods, int n) {
    JNIEnv *e = henv(t);
    JNINativeMethod *hm = calloc((size_t) (n > 0 ? n : 1), sizeof *hm);
    for (int i = 0; i < n; i++) {
        const u32 *m = G(methods + 12u * (u32) i);
        const char *name = G(m[0]), *sig = G(m[1]);
        u32 fn = m[2];
        jfunc_t *f = calloc(1, sizeof *f);
        f->magic = JF_MAGIC;
        f->key = fn;
        f->kind = 2;
        char args[256], ret;
        parse_sig(sig, args, sizeof args, &ret);
        f->ret = ret;
        strcpy(f->args, args);
        pthread_mutex_lock(&jf_lock);
        if (g_ntramp >= NTRAMP) { pthread_mutex_unlock(&jf_lock); rt_fatal("JNI: 踏み台が足りません"); }
        int ti = g_ntramp++;
        g_tramps[ti] = f;
        pthread_mutex_unlock(&jf_lock);
        hm[i].name = name;
        hm[i].signature = sig;
        hm[i].fnPtr = br32_tramp + 8 * ti;
    }
    jint r = (*e)->RegisterNatives(e, cls, hm, n);
    free(hm);
    return r;
}

/* ------------------------------------------------------------------ NDK の窓・資産・画像
 * libandroid.so などは直接つながず、使うときに探す (読み込みを軽くするため) */
#define HFN(n) ((__typeof__(&n)) host_sym(#n))

void th_anw_from_surface(cpu_t *c, void *d) {
    (void) d;
    gthread_t *t = (gthread_t *) c;
    ANativeWindow *w = HFN(ANativeWindow_fromSurface)(henv(t), jni_obj(t, c->r[1]));
    ret_u32(c, w ? handle_put(w, H_ANDROID) : 0);
}

void th_asset_mgr_from_java(cpu_t *c, void *d) {
    (void) d;
    gthread_t *t = (gthread_t *) c;
    AAssetManager *m = HFN(AAssetManager_fromJava)(henv(t), jni_obj(t, c->r[1]));
    ret_u32(c, m ? handle_put(m, H_ANDROID) : 0);
}

typedef struct shadow { void *host; u32 g, size; void *aux; struct shadow *next; } shadow_t;
static shadow_t *g_shadows;
static pthread_mutex_t sh_lock = PTHREAD_MUTEX_INITIALIZER;

static void shadow_add(void *host, u32 g, u32 size, void *aux) {
    shadow_t *s = malloc(sizeof *s);
    s->host = host; s->g = g; s->size = size; s->aux = aux;
    pthread_mutex_lock(&sh_lock);
    s->next = g_shadows;
    g_shadows = s;
    pthread_mutex_unlock(&sh_lock);
}

static shadow_t *shadow_take(void *host) {
    pthread_mutex_lock(&sh_lock);
    for (shadow_t **pp = &g_shadows; *pp; pp = &(*pp)->next) {
        if ((*pp)->host == host) {
            shadow_t *s = *pp;
            *pp = s->next;
            pthread_mutex_unlock(&sh_lock);
            return s;
        }
    }
    pthread_mutex_unlock(&sh_lock);
    return NULL;
}

void th_asset_get_buffer(cpu_t *c, void *d) {
    (void) d;
    AAsset *a = handle_get(c->r[0], H_ANDROID);
    const void *b = HFN(AAsset_getBuffer)(a);
    if (!b) { ret_u32(c, 0); return; }
    if (is_low(b)) { ret_u32(c, GA(b)); return; }
    pthread_mutex_lock(&sh_lock);
    for (shadow_t *s = g_shadows; s; s = s->next) if (s->host == a) { pthread_mutex_unlock(&sh_lock); ret_u32(c, s->g); return; }
    pthread_mutex_unlock(&sh_lock);
    off64_t n = HFN(AAsset_getLength64)(a);
    u32 g = g_malloc((u32) n + 1);
    if (g) memcpy(G(g), b, (size_t) n);
    shadow_add(a, g, (u32) n, NULL);
    ret_u32(c, g);
}

void th_asset_close(cpu_t *c, void *d) {
    (void) d;
    AAsset *a = handle_get(c->r[0], H_ANDROID);
    shadow_t *s = shadow_take(a);
    if (s) { g_free(s->g); free(s); }
    HFN(AAsset_close)(a);
    handle_del(c->r[0]);
}

void th_egl_get_proc(cpu_t *c, void *d) {
    (void) d;
    const char *name = G(c->r[0]);
    if (!host_sym(name)) {
        void *(*gp)(const char *) = host_sym("eglGetProcAddress");
        if (!gp || !gp(name)) { ret_u32(c, 0); return; }
    }
    int dd;
    ret_u32(c, thunk_for_symbol(name, &dd));
}

void th_bitmap_get_info(cpu_t *c, void *d) {
    (void) d;
    gthread_t *t = (gthread_t *) c;
    ret_u32(c, (u32) HFN(AndroidBitmap_getInfo)(henv(t), jni_obj(t, c->r[1]), G(c->r[2])));
}

void th_bitmap_lock(cpu_t *c, void *d) {
    (void) d;
    gthread_t *t = (gthread_t *) c;
    JNIEnv *e = henv(t);
    jobject bm = jni_obj(t, c->r[1]);
    void *px = NULL;
    int r = HFN(AndroidBitmap_lockPixels)(e, bm, &px);
    if (r) { ret_u32(c, (u32) r); return; }
    if (is_low(px)) { if (c->r[2]) *(u32 *) G(c->r[2]) = GA(px); ret_u32(c, 0); return; }
    AndroidBitmapInfo info;
    HFN(AndroidBitmap_getInfo)(e, bm, &info);
    u32 size = info.stride * info.height;
    u32 g = g_malloc(size);
    memcpy(G(g), px, size);
    shadow_add(px, g, size, (*e)->NewGlobalRef(e, bm));
    if (c->r[2]) *(u32 *) G(c->r[2]) = g;
    ret_u32(c, 0);
}

void th_bitmap_unlock(cpu_t *c, void *d) {
    (void) d;
    gthread_t *t = (gthread_t *) c;
    JNIEnv *e = henv(t);
    jobject bm = jni_obj(t, c->r[1]);
    shadow_t *found = NULL;
    pthread_mutex_lock(&sh_lock);
    for (shadow_t **pp = &g_shadows; *pp; pp = &(*pp)->next) {
        if ((*pp)->aux && (*e)->IsSameObject(e, (*pp)->aux, bm)) { found = *pp; *pp = found->next; break; }
    }
    pthread_mutex_unlock(&sh_lock);
    if (found) {
        memcpy(found->host, G(found->g), found->size);
        g_free(found->g);
        (*e)->DeleteGlobalRef(e, found->aux);
        free(found);
    }
    ret_u32(c, (u32) HFN(AndroidBitmap_unlockPixels)(e, bm));
}

/* ANativeWindow_Buffer: ゲストは 44 バイト (bits が 4 バイト) */
void th_anw_lock(cpu_t *c, void *d) {
    (void) d;
    ANativeWindow *w = handle_get(c->r[0], H_ANDROID);
    ANativeWindow_Buffer b;
    int r = HFN(ANativeWindow_lock)(w, &b, c->r[2] ? G(c->r[2]) : NULL);
    if (r) { ret_u32(c, (u32) r); return; }
    u32 bpp = (b.format == 4) ? 2 : 4;
    u32 size = (u32) b.stride * (u32) b.height * bpp;
    u32 g = GA(b.bits);
    if (!is_low(b.bits)) {
        g = g_malloc(size);
        memcpy(G(g), b.bits, size);
        shadow_add(w, g, size, b.bits);
    }
    s32 *o = G(c->r[1]);
    o[0] = b.width; o[1] = b.height; o[2] = b.stride; o[3] = b.format;
    o[4] = (s32) g;
    memset(o + 5, 0, 24);
    ret_u32(c, 0);
}

void th_anw_unlock_post(cpu_t *c, void *d) {
    (void) d;
    ANativeWindow *w = handle_get(c->r[0], H_ANDROID);
    shadow_t *s = shadow_take(w);
    if (s) {
        memcpy(s->aux, G(s->g), s->size);
        g_free(s->g);
        free(s);
    }
    ret_u32(c, (u32) HFN(ANativeWindow_unlockAndPost)(w));
}
