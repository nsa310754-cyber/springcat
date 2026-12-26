/*
 * machorun のフォント読み (machorun_fw.c の中に入れて使う)。中身は自作。
 * 端末のフォント (/system/fonts の .ttf・.otf・.ttc) を読み、文字の形 (線と曲線) を取り出す。
 * - TrueType (glyf) と OpenType (CFF・CFF2 (可変フォントは、決まった太さだけ))
 * - 文字 → 形の番号 (cmap の 0・4・6・12 形式)、文字の幅 (hmtx)、名前 (name)
 * 字の並べ替え (アラビア文字のつながり・合字など) は、しない。色の絵文字 (CBDT) は形が無いので出ない。
 */
#include <dirent.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* 形: 点と命令 (0 移る・1 線・2 2 次曲線・3 3 次曲線・4 閉じる)。フォントの単位 */
struct gout { double *v; uint8_t *op; int nop, cop, nv, cv; double m[6]; };
static void go_add(struct gout *g, int op, const double *p, int np) {
    if (g->nop == g->cop) {
        g->cop = g->cop ? g->cop * 2 : 64;
        g->op = realloc(g->op, (size_t) g->cop);
    }
    if (g->nv + np * 2 > g->cv) {
        g->cv = (g->nv + np * 2) * 2 + 64;
        g->v = realloc(g->v, sizeof(double) * (size_t) g->cv);
    }
    g->op[g->nop++] = (uint8_t) op;
    for (int i = 0; i < np; i++) {
        double x = p[i * 2], y = p[i * 2 + 1];
        g->v[g->nv++] = g->m[0] * x + g->m[2] * y + g->m[4];
        g->v[g->nv++] = g->m[1] * x + g->m[3] * y + g->m[5];
    }
}
static void go_free(struct gout *g) { free(g->v); free(g->op); }
static void go_init(struct gout *g) { memset(g, 0, sizeof(*g)); g->m[0] = g->m[3] = 1; }

struct cidx { const uint8_t *offs, *data, *end; uint32_t count; int osz; };
struct fdpriv { struct cidx subrs; };

struct font {
    const uint8_t *d;
    size_t len;
    int mapped;
    uint32_t dir;
    char *path;
    int index;
    int upem, ng, nhm, locfmt;
    int asc, desc, gap, capH, xH, bb[4], ulpos, ulthick;
    uint32_t cmap, glyf, loca, hmtx, cff, post;
    uint32_t glyf_len, loca_len, hmtx_len, cff_len;
    int cmapfmt, symbol;
    int is_cff, cff2;
    struct cidx cs, gsub;
    int nfd;
    struct fdpriv *fd;
    const uint8_t *fdsel, *cffend;
    int fdselfmt;
    int nvs;
    int vsreg[64];
    char ps[96], family[96], full[128], sub[48];
    int weight, italic, mono;
    struct font *next;
};

static uint32_t f16(const struct font *f, uint32_t o) { return (uint64_t) o + 2 <= f->len ? (uint32_t) (f->d[o] << 8 | f->d[o + 1]) : 0; }
static int32_t fs16(const struct font *f, uint32_t o) { return (int16_t) f16(f, o); }
static uint32_t f32(const struct font *f, uint32_t o) { return (uint64_t) o + 4 <= f->len ? be32(f->d + o) : 0; }

static uint32_t ftable(const struct font *f, const char *tag, uint32_t *len) {
    uint32_t n = f16(f, f->dir + 4);
    for (uint32_t i = 0; i < n && i < 256; i++) {
        uint32_t r = f->dir + 12 + i * 16;
        if (r + 16 > f->len) break;
        if (memcmp(f->d + r, tag, 4) == 0) {
            uint32_t off = f32(f, r + 8), l = f32(f, r + 12);
            if ((uint64_t) off + l > f->len) return 0;
            if (len) *len = l;
            return off;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- 名前 */

static void name_get(const struct font *f, uint32_t nm, int id, char *out, size_t cap) {
    out[0] = 0;
    if (!nm) return;
    uint32_t cnt = f16(f, nm + 2), so = nm + f16(f, nm + 4);
    int best = 0;
    for (uint32_t i = 0; i < cnt && i < 2048; i++) {
        uint32_t r = nm + 6 + i * 12;
        if ((int) f16(f, r + 6) != id) continue;
        uint32_t pl = f16(f, r), en = f16(f, r + 2), la = f16(f, r + 4), l = f16(f, r + 8), o = so + f16(f, r + 10);
        if ((uint64_t) o + l > f->len) continue;
        int score = 0;
        if (pl == 3 && (en == 1 || en == 10)) score = la == 0x409 ? 4 : 3;
        else if (pl == 0) score = 2;
        else if (pl == 1 && en == 0) score = 1;
        if (score <= best) continue;
        best = score;
        if (pl == 1) {
            size_t k = 0;
            for (uint32_t j = 0; j < l && k + 1 < cap; j++) out[k++] = f->d[o + j] < 0x80 ? (char) f->d[o + j] : '?';
            out[k] = 0;
        } else {
            uint16_t *u = malloc(l + 2);
            for (uint32_t j = 0; j + 1 < l; j += 2) u[j / 2] = (uint16_t) (f->d[o + j] << 8 | f->d[o + j + 1]);
            char *t = u16_to_utf8(u, l / 2);
            snprintf(out, cap, "%s", t);
            free(t);
            free(u);
        }
    }
}

/* ---------------------------------------------------------------- CFF */

static uint32_t offn(const uint8_t *p, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v = v << 8 | p[i];
    return v;
}
static const uint8_t *cidx_read(const uint8_t *p, const uint8_t *end, int cff2, struct cidx *x) {
    memset(x, 0, sizeof(*x));
    int hl = cff2 ? 4 : 2;
    if (p + hl > end) return NULL;
    x->count = cff2 ? be32(p) : (uint32_t) (p[0] << 8 | p[1]);
    if (x->count == 0) return p + hl;
    if (p + hl + 1 > end) return NULL;
    x->osz = p[hl];
    if (x->osz < 1 || x->osz > 4) return NULL;
    x->offs = p + hl + 1;
    if ((uint64_t) (x->count + 1) * (uint64_t) x->osz > (uint64_t) (end - x->offs)) return NULL;
    x->data = x->offs + (size_t) (x->count + 1) * (size_t) x->osz - 1;
    uint32_t last = offn(x->offs + (size_t) x->count * (size_t) x->osz, x->osz);
    if ((uint64_t) last > (uint64_t) (end - x->data)) return NULL;
    x->end = x->data + last;
    return x->end;
}
static int cidx_get(const struct cidx *x, uint32_t i, const uint8_t **s, uint32_t *len) {
    if (!x->offs || i >= x->count) return 0;
    uint32_t a = offn(x->offs + (size_t) i * (size_t) x->osz, x->osz), b = offn(x->offs + (size_t) (i + 1) * (size_t) x->osz, x->osz);
    if (a < 1 || b < a || x->data + b > x->end) return 0;
    *s = x->data + a;
    *len = b - a;
    return 1;
}

/* DICT を読み、命令ごとに fn を呼ぶ */
static void cdict(const uint8_t *p, const uint8_t *e, void (*fn)(void *, int, const double *, int), void *ctx) {
    double a[48];
    int n = 0;
    while (p < e) {
        int b = *p++;
        if (b <= 21) {
            int op = b;
            if (b == 12) { if (p >= e) break; op = 1200 + *p++; }
            fn(ctx, op, a, n);
            n = 0;
            continue;
        }
        double v = 0;
        if (b == 28) { if (p + 2 > e) break; v = (int16_t) (p[0] << 8 | p[1]); p += 2; }
        else if (b == 29) { if (p + 4 > e) break; v = (int32_t) be32(p); p += 4; }
        else if (b == 30) {
            char buf[64];
            int k = 0, done = 0;
            while (p < e && !done) {
                int byte = *p++;
                for (int h = 0; h < 2 && !done; h++) {
                    int nib = h ? byte & 15 : byte >> 4;
                    if (k > 56) continue;
                    if (nib <= 9) buf[k++] = (char) ('0' + nib);
                    else if (nib == 0xa) buf[k++] = '.';
                    else if (nib == 0xb) buf[k++] = 'E';
                    else if (nib == 0xc) { buf[k++] = 'E'; buf[k++] = '-'; }
                    else if (nib == 0xe) buf[k++] = '-';
                    else if (nib == 0xf) done = 1;
                }
            }
            buf[k] = 0;
            v = atof(buf);
        } else if (b >= 32 && b <= 246) v = b - 139;
        else if (b >= 247 && b <= 250) { if (p >= e) break; v = (b - 247) * 256 + *p++ + 108; }
        else if (b >= 251 && b <= 254) { if (p >= e) break; v = -(b - 251) * 256 - *p++ - 108; }
        else continue;
        if (n < 48) a[n++] = v;
    }
}

struct topd { long cs, priv_size, priv_off, fdarray, fdselect, vstore; int cid, cstype; long subrs; };
static void top_fn(void *ctx, int op, const double *a, int n) {
    struct topd *t = ctx;
    switch (op) {
        case 17: if (n >= 1) t->cs = (long) a[0]; break;
        case 18: if (n >= 2) { t->priv_size = (long) a[0]; t->priv_off = (long) a[1]; } break;
        case 1230: t->cid = 1; break;
        case 1236: if (n >= 1) t->fdarray = (long) a[0]; break;
        case 1237: if (n >= 1) t->fdselect = (long) a[0]; break;
        case 1206: if (n >= 1) t->cstype = (int) a[0]; break;
        case 24: if (n >= 1) t->vstore = (long) a[0]; break;
        case 19: if (n >= 1) t->subrs = (long) a[0]; break;
    }
}
/* Private DICT から、その部分の Subrs を読む */
static void read_priv(struct font *f, const uint8_t *base, long size, long off, struct fdpriv *fp) {
    memset(fp, 0, sizeof(*fp));
    const uint8_t *p = base + off;
    if (off < 0 || size <= 0 || p + size > f->cffend) return;
    struct topd t = {0};
    t.subrs = -1;
    cdict(p, p + size, top_fn, &t);
    if (t.subrs > 0 && p + t.subrs < f->cffend) cidx_read(p + t.subrs, f->cffend, f->cff2, &fp->subrs);
}
static int cff_open(struct font *f, uint32_t off, uint32_t len, int cff2) {
    const uint8_t *b = f->d + off, *e = b + len;
    f->cffend = e;
    f->cff2 = cff2;
    if (len < 5) return 0;
    struct topd t = {0};
    t.cstype = 2;
    const uint8_t *p;
    if (!cff2) {
        p = b + b[2];
        struct cidx names, tops, strs;
        if (!(p = cidx_read(p, e, 0, &names))) return 0;
        if (!(p = cidx_read(p, e, 0, &tops))) return 0;
        if (!(p = cidx_read(p, e, 0, &strs))) return 0;
        if (!(p = cidx_read(p, e, 0, &f->gsub))) return 0;
        const uint8_t *td;
        uint32_t tl;
        if (!cidx_get(&tops, 0, &td, &tl)) return 0;
        cdict(td, td + tl, top_fn, &t);
    } else {
        uint32_t tl = (uint32_t) (b[3] << 8 | b[4]);
        p = b + b[2];
        if (p + tl > e) return 0;
        cdict(p, p + tl, top_fn, &t);
        if (!cidx_read(p + tl, e, 1, &f->gsub)) return 0;
    }
    if (t.cstype != 2 || t.cs <= 0 || b + t.cs >= e) return 0;
    if (!cidx_read(b + t.cs, e, cff2, &f->cs)) return 0;
    if (t.fdarray > 0 && b + t.fdarray < e) {
        struct cidx fda;
        if (!cidx_read(b + t.fdarray, e, cff2, &fda)) return 0;
        f->nfd = (int) (fda.count > 256 ? 256 : fda.count);
        f->fd = calloc((size_t) f->nfd + 1, sizeof(struct fdpriv));
        for (int i = 0; i < f->nfd; i++) {
            const uint8_t *fdp;
            uint32_t fdl;
            if (!cidx_get(&fda, (uint32_t) i, &fdp, &fdl)) continue;
            struct topd ft = {0};
            cdict(fdp, fdp + fdl, top_fn, &ft);
            read_priv(f, b, ft.priv_size, ft.priv_off, &f->fd[i]);
        }
        if (t.fdselect > 0 && b + t.fdselect < e) {
            f->fdsel = b + t.fdselect;
            f->fdselfmt = *f->fdsel;
        }
    } else {
        f->nfd = 1;
        f->fd = calloc(1, sizeof(struct fdpriv));
        read_priv(f, b, t.priv_size, t.priv_off, &f->fd[0]);
    }
    /* CFF2 の変化の表: 地域の数 (blend の引数を読み飛ばすため) */
    if (cff2 && t.vstore > 0 && b + t.vstore + 2 + 8 < e) {
        const uint8_t *vs = b + t.vstore + 2;
        int cnt = vs[6] << 8 | vs[7];
        for (int i = 0; i < cnt && i < 64; i++) {
            if (vs + 8 + i * 4 + 4 > e) break;
            const uint8_t *iv = vs + be32(vs + 8 + i * 4);
            if (iv + 6 > e) break;
            f->vsreg[i] = iv[4] << 8 | iv[5];
            f->nvs = i + 1;
        }
    }
    f->is_cff = 1;
    return 1;
}
static int fd_of(const struct font *f, uint32_t g) {
    if (!f->fdsel) return 0;
    const uint8_t *p = f->fdsel, *e = f->cffend;
    int r = 0;
    if (f->fdselfmt == 0) {
        if (p + 1 + g < e) r = p[1 + g];
    } else if (f->fdselfmt == 3 && p + 3 <= e) {
        uint32_t n = (uint32_t) (p[1] << 8 | p[2]);
        for (uint32_t i = 0; i < n && p + 3 + i * 3 + 5 <= e; i++) {
            const uint8_t *q = p + 3 + i * 3;
            uint32_t first = (uint32_t) (q[0] << 8 | q[1]), nxt = (uint32_t) (q[3] << 8 | q[4]);
            if (g >= first && g < nxt) { r = q[2]; break; }
        }
    } else if (f->fdselfmt == 4 && p + 5 <= e) {
        uint32_t n = be32(p + 1);
        for (uint32_t i = 0; i < n && p + 5 + i * 6 + 10 <= e; i++) {
            const uint8_t *q = p + 5 + i * 6;
            uint32_t first = be32(q), nxt = be32(q + 6);
            if (g >= first && g < nxt) { r = q[4] << 8 | q[5]; break; }
        }
    }
    return r < f->nfd ? r : 0;
}

struct t2 {
    const struct font *f;
    struct gout *o;
    double x, y, st[514];
    int sp, nst, haveW, open, depth, done, vsi;
    const struct cidx *lsub;
};
static int bias_of(uint32_t n) { return n < 1240 ? 107 : n < 33900 ? 1131 : 32768; }
static void t2_move(struct t2 *t, double dx, double dy) {
    if (t->open) go_add(t->o, 4, NULL, 0);
    t->x += dx; t->y += dy;
    double p[2] = {t->x, t->y};
    go_add(t->o, 0, p, 1);
    t->open = 1;
}
static void t2_line(struct t2 *t, double dx, double dy) {
    if (!t->open) t2_move(t, 0, 0);
    t->x += dx; t->y += dy;
    double p[2] = {t->x, t->y};
    go_add(t->o, 1, p, 1);
}
static void t2_curve(struct t2 *t, double a, double b, double c, double d, double e, double f) {
    if (!t->open) t2_move(t, 0, 0);
    double p[6];
    p[0] = t->x + a; p[1] = t->y + b;
    p[2] = p[0] + c; p[3] = p[1] + d;
    p[4] = p[2] + e; p[5] = p[3] + f;
    t->x = p[4]; t->y = p[5];
    go_add(t->o, 3, p, 3);
}
static void t2_width(struct t2 *t, int cond) {
    if (!t->haveW && !t->f->cff2 && cond && t->sp > 0) {
        memmove(t->st, t->st + 1, sizeof(double) * (size_t) (t->sp - 1));
        t->sp--;
    }
    t->haveW = 1;
}
static void t2_run(struct t2 *t, const uint8_t *p, uint32_t len) {
    const uint8_t *e = p + len;
    double *s = t->st;
    if (++t->depth > 12) { t->depth--; return; }
    while (p < e && !t->done) {
        int b = *p++;
        if (b >= 32 || b == 28) {
            double v;
            if (b == 28) { if (p + 2 > e) break; v = (int16_t) (p[0] << 8 | p[1]); p += 2; }
            else if (b <= 246) v = b - 139;
            else if (b <= 250) { if (p >= e) break; v = (b - 247) * 256 + *p++ + 108; }
            else if (b <= 254) { if (p >= e) break; v = -(b - 251) * 256 - *p++ - 108; }
            else { if (p + 4 > e) break; v = (int32_t) be32(p) / 65536.0; p += 4; }
            if (t->sp < 513) s[t->sp++] = v;
            continue;
        }
        int sp = t->sp, i;
        switch (b) {
            case 1: case 3: case 18: case 23:
                t2_width(t, sp & 1);
                t->nst += t->sp / 2;
                t->sp = 0;
                break;
            case 19: case 20:
                t2_width(t, sp & 1);
                t->nst += t->sp / 2;
                t->sp = 0;
                p += (t->nst + 7) / 8;
                break;
            case 21: t2_width(t, sp > 2); if (t->sp >= 2) t2_move(t, s[t->sp - 2], s[t->sp - 1]); t->sp = 0; break;
            case 22: t2_width(t, sp > 1); if (t->sp >= 1) t2_move(t, s[t->sp - 1], 0); t->sp = 0; break;
            case 4: t2_width(t, sp > 1); if (t->sp >= 1) t2_move(t, 0, s[t->sp - 1]); t->sp = 0; break;
            case 5: for (i = 0; i + 1 < sp; i += 2) t2_line(t, s[i], s[i + 1]); t->sp = 0; break;
            case 6: case 7: {
                int h = b == 6;
                for (i = 0; i < sp; i++, h = !h) t2_line(t, h ? s[i] : 0, h ? 0 : s[i]);
                t->sp = 0;
                break;
            }
            case 8: for (i = 0; i + 5 < sp; i += 6) t2_curve(t, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]); t->sp = 0; break;
            case 24:
                for (i = 0; i + 5 < sp - 2; i += 6) t2_curve(t, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
                if (i + 1 < sp) t2_line(t, s[i], s[i + 1]);
                t->sp = 0;
                break;
            case 25:
                for (i = 0; i + 1 < sp - 6; i += 2) t2_line(t, s[i], s[i + 1]);
                if (i + 5 < sp) t2_curve(t, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
                t->sp = 0;
                break;
            case 26: {
                double d1 = 0;
                i = 0;
                if (sp & 1) d1 = s[i++];
                for (; i + 3 < sp; i += 4) { t2_curve(t, d1, s[i], s[i + 1], s[i + 2], 0, s[i + 3]); d1 = 0; }
                t->sp = 0;
                break;
            }
            case 27: {
                double d1 = 0;
                i = 0;
                if (sp & 1) d1 = s[i++];
                for (; i + 3 < sp; i += 4) { t2_curve(t, s[i], d1, s[i + 1], s[i + 2], s[i + 3], 0); d1 = 0; }
                t->sp = 0;
                break;
            }
            case 30: case 31: {
                int h = b == 31;
                for (i = 0; i + 3 < sp; h = !h) {
                    int last = sp - i == 5;
                    if (h) t2_curve(t, s[i], 0, s[i + 1], s[i + 2], last ? s[i + 4] : 0, s[i + 3]);
                    else t2_curve(t, 0, s[i], s[i + 1], s[i + 2], s[i + 3], last ? s[i + 4] : 0);
                    i += last ? 5 : 4;
                }
                t->sp = 0;
                break;
            }
            case 10: case 29: {
                if (t->sp < 1) break;
                const struct cidx *x = b == 10 ? t->lsub : &t->f->gsub;
                if (!x) { t->sp = 0; break; }
                int idx = (int) s[--t->sp] + bias_of(x->count);
                const uint8_t *sub;
                uint32_t sl;
                if (idx >= 0 && cidx_get(x, (uint32_t) idx, &sub, &sl)) t2_run(t, sub, sl);
                break;
            }
            case 11: t->depth--; return;
            case 14:
                t2_width(t, sp == 1 || sp == 5);
                if (t->open) go_add(t->o, 4, NULL, 0);
                t->open = 0;
                t->done = 1;
                break;
            case 15: if (t->sp > 0) t->vsi = (int) s[--t->sp]; break;
            case 16: {
                if (t->sp < 1) break;
                int n = (int) s[t->sp - 1];
                int k = t->vsi >= 0 && t->vsi < t->f->nvs ? t->f->vsreg[t->vsi] : 0;
                int tot = n * (k + 1) + 1;
                if (n < 0 || tot > t->sp) { t->sp = 0; break; }
                t->sp = t->sp - tot + n;
                break;
            }
            case 12: {
                if (p >= e) break;
                int x = *p++;
                double *a = s;
                switch (x) {
                    case 35: if (sp >= 12) { t2_curve(t, a[0], a[1], a[2], a[3], a[4], a[5]); t2_curve(t, a[6], a[7], a[8], a[9], a[10], a[11]); } break;
                    case 34: if (sp >= 7) { t2_curve(t, a[0], 0, a[1], a[2], a[3], 0); t2_curve(t, a[4], 0, a[5], -a[2], a[6], 0); } break;
                    case 36: if (sp >= 9) { t2_curve(t, a[0], a[1], a[2], a[3], a[4], 0); t2_curve(t, a[5], 0, a[6], a[7], a[8], -(a[1] + a[3] + a[7])); } break;
                    case 37:
                        if (sp >= 11) {
                            double dx = a[0] + a[2] + a[4] + a[6] + a[8], dy = a[1] + a[3] + a[5] + a[7] + a[9];
                            t2_curve(t, a[0], a[1], a[2], a[3], a[4], a[5]);
                            if (fabs(dx) > fabs(dy)) t2_curve(t, a[6], a[7], a[8], a[9], a[10], -dy);
                            else t2_curve(t, a[6], a[7], a[8], a[9], -dx, a[10]);
                        }
                        break;
                    case 9: if (sp >= 1) { a[sp - 1] = fabs(a[sp - 1]); } continue;
                    case 10: if (sp >= 2) { a[sp - 2] += a[sp - 1]; t->sp--; } continue;
                    case 11: if (sp >= 2) { a[sp - 2] -= a[sp - 1]; t->sp--; } continue;
                    case 12: if (sp >= 2) { a[sp - 2] = a[sp - 1] ? a[sp - 2] / a[sp - 1] : 0; t->sp--; } continue;
                    case 14: if (sp >= 1) a[sp - 1] = -a[sp - 1]; continue;
                    case 18: if (sp >= 1) t->sp--; continue;
                    case 24: if (sp >= 2) { a[sp - 2] *= a[sp - 1]; t->sp--; } continue;
                    case 27: if (sp >= 1 && sp < 513) { a[sp] = a[sp - 1]; t->sp++; } continue;
                    case 28: if (sp >= 2) { double v = a[sp - 1]; a[sp - 1] = a[sp - 2]; a[sp - 2] = v; } continue;
                    default: break;
                }
                t->sp = 0;
                break;
            }
            default: t->sp = 0; break;
        }
    }
    t->depth--;
}
static void cff_glyph(const struct font *f, uint32_t g, struct gout *o) {
    const uint8_t *p;
    uint32_t l;
    if (!cidx_get(&f->cs, g, &p, &l)) return;
    struct t2 t;
    memset(&t, 0, sizeof(t));
    t.f = f;
    t.o = o;
    int fd = fd_of(f, g);
    t.lsub = f->fd && f->fd[fd].subrs.count ? &f->fd[fd].subrs : NULL;
    t2_run(&t, p, l);
    if (t.open) go_add(o, 4, NULL, 0);
}

/* ---------------------------------------------------------------- TrueType */

static void tt_glyph(const struct font *f, uint32_t g, struct gout *o, int depth) {
    if (g >= (uint32_t) f->ng || depth > 8) return;
    uint32_t a, b;
    if (f->locfmt == 0) { a = f16(f, f->loca + g * 2) * 2; b = f16(f, f->loca + g * 2 + 2) * 2; }
    else { a = f32(f, f->loca + g * 4); b = f32(f, f->loca + g * 4 + 4); }
    if (b <= a || b > f->glyf_len) return;
    uint32_t s = f->glyf + a, e = f->glyf + b;
    int nc = fs16(f, s);
    if (nc >= 0) {
        if (nc == 0) return;
        uint32_t ep = s + 10;
        int np = (int) f16(f, ep + (uint32_t) (nc - 1) * 2) + 1;
        if (np <= 0 || np > 65535) return;
        uint32_t il = f16(f, ep + (uint32_t) nc * 2);
        uint32_t p = ep + (uint32_t) nc * 2 + 2 + il;
        uint8_t *fl = malloc((size_t) np);
        double *xy = malloc(sizeof(double) * 2 * (size_t) np);
        int k = 0;
        while (k < np && p < e) {
            uint8_t c = f->d[p++];
            fl[k++] = c;
            if (c & 8) {
                int r = p < e ? f->d[p++] : 0;
                while (r-- > 0 && k < np) fl[k++] = c;
            }
        }
        while (k < np) fl[k++] = 0;
        double v = 0;
        for (int i = 0; i < np; i++) {
            if (fl[i] & 2) { int d = p < e ? f->d[p++] : 0; v += (fl[i] & 16) ? d : -d; }
            else if (!(fl[i] & 16)) { v += fs16(f, p); p += 2; }
            xy[i * 2] = v;
        }
        v = 0;
        for (int i = 0; i < np; i++) {
            if (fl[i] & 4) { int d = p < e ? f->d[p++] : 0; v += (fl[i] & 32) ? d : -d; }
            else if (!(fl[i] & 32)) { v += fs16(f, p); p += 2; }
            xy[i * 2 + 1] = v;
        }
        int st = 0;
        for (int ci = 0; ci < nc; ci++) {
            int en = (int) f16(f, ep + (uint32_t) ci * 2);
            if (en >= np || en < st) break;
            int n = en - st + 1;
            double sp[2];
            int first;
            if (fl[st] & 1) { sp[0] = xy[st * 2]; sp[1] = xy[st * 2 + 1]; first = 1; }
            else if (fl[en] & 1) { sp[0] = xy[en * 2]; sp[1] = xy[en * 2 + 1]; first = 0; n--; }
            else { sp[0] = (xy[st * 2] + xy[en * 2]) / 2; sp[1] = (xy[st * 2 + 1] + xy[en * 2 + 1]) / 2; first = 0; }
            go_add(o, 0, sp, 1);
            double off[2];
            int hoff = 0;
            for (int j = first; j < n; j++) {
                int q = st + j;
                double pt[2] = {xy[q * 2], xy[q * 2 + 1]};
                if (fl[q] & 1) {
                    if (hoff) { double c4[4] = {off[0], off[1], pt[0], pt[1]}; go_add(o, 2, c4, 2); }
                    else go_add(o, 1, pt, 1);
                    hoff = 0;
                } else {
                    if (hoff) {
                        double c4[4] = {off[0], off[1], (off[0] + pt[0]) / 2, (off[1] + pt[1]) / 2};
                        go_add(o, 2, c4, 2);
                    }
                    off[0] = pt[0]; off[1] = pt[1];
                    hoff = 1;
                }
            }
            if (hoff) { double c4[4] = {off[0], off[1], sp[0], sp[1]}; go_add(o, 2, c4, 2); }
            go_add(o, 4, NULL, 0);
            st = en + 1;
        }
        free(fl);
        free(xy);
        return;
    }
    /* いくつかの形を組み合わせた字 */
    uint32_t p = s + 10;
    double save[6];
    memcpy(save, o->m, sizeof(save));
    for (int guard = 0; guard < 64 && p + 4 <= e; guard++) {
        uint32_t fl = f16(f, p), gi = f16(f, p + 2);
        p += 4;
        double dx, dy;
        if (fl & 1) { dx = fs16(f, p); dy = fs16(f, p + 2); p += 4; }
        else if (fl & 2) { dx = (int8_t) f->d[p]; dy = (int8_t) f->d[p + 1]; p += 2; }
        else { dx = f->d[p]; dy = f->d[p + 1]; p += 2; }
        if (!(fl & 2)) dx = dy = 0;
        double A = 1, B = 0, C = 0, D = 1;
        if (fl & 8) { A = D = fs16(f, p) / 16384.0; p += 2; }
        else if (fl & 0x40) { A = fs16(f, p) / 16384.0; D = fs16(f, p + 2) / 16384.0; p += 4; }
        else if (fl & 0x80) { A = fs16(f, p) / 16384.0; B = fs16(f, p + 2) / 16384.0; C = fs16(f, p + 4) / 16384.0; D = fs16(f, p + 6) / 16384.0; p += 8; }
        double *m = o->m;
        double n0 = save[0] * A + save[2] * B, n1 = save[1] * A + save[3] * B;
        double n2 = save[0] * C + save[2] * D, n3 = save[1] * C + save[3] * D;
        double n4 = save[0] * dx + save[2] * dy + save[4], n5 = save[1] * dx + save[3] * dy + save[5];
        m[0] = n0; m[1] = n1; m[2] = n2; m[3] = n3; m[4] = n4; m[5] = n5;
        tt_glyph(f, gi, o, depth + 1);
        memcpy(o->m, save, sizeof(save));
        if (!(fl & 0x20)) break;
    }
}

static void glyph_outline(const struct font *f, uint32_t g, struct gout *o) {
    if (!f) return;
    if (f->is_cff) cff_glyph(f, g, o);
    else if (f->glyf) tt_glyph(f, g, o, 0);
}

/* ---------------------------------------------------------------- 文字 → 形の番号 */

static uint32_t cmap_raw(const struct font *f, uint32_t c) {
    uint32_t t = f->cmap;
    if (!t) return 0;
    switch (f->cmapfmt) {
        case 4: {
            if (c > 0xffff) return 0;
            uint32_t seg2 = f16(f, t + 6), ends = t + 14, starts = ends + seg2 + 2, del = starts + seg2, ro = del + seg2;
            uint32_t lo = 0, hi = seg2 / 2;
            while (lo < hi) {
                uint32_t mid = (lo + hi) / 2;
                if (f16(f, ends + mid * 2) < c) lo = mid + 1; else hi = mid;
            }
            if (lo >= seg2 / 2) return 0;
            uint32_t sc = f16(f, starts + lo * 2);
            if (sc > c) return 0;
            uint32_t r = f16(f, ro + lo * 2), d = f16(f, del + lo * 2);
            if (!r) return (c + d) & 0xffff;
            uint32_t gg = f16(f, ro + lo * 2 + r + (c - sc) * 2);
            return gg ? (gg + d) & 0xffff : 0;
        }
        case 12: {
            uint32_t n = f32(f, t + 12), lo = 0, hi = n;
            while (lo < hi) {
                uint32_t mid = (lo + hi) / 2, g = t + 16 + mid * 12;
                if (f32(f, g + 4) < c) lo = mid + 1; else hi = mid;
            }
            if (lo >= n) return 0;
            uint32_t g = t + 16 + lo * 12, s0 = f32(f, g);
            return c >= s0 ? f32(f, g + 8) + (c - s0) : 0;
        }
        case 6: {
            uint32_t first = f16(f, t + 6), cnt = f16(f, t + 8);
            return c >= first && c < first + cnt ? f16(f, t + 10 + (c - first) * 2) : 0;
        }
        case 0: return c < 256 && t + 6 + c < f->len ? f->d[t + 6 + c] : 0;
    }
    return 0;
}
static uint32_t cmap_glyph(const struct font *f, uint32_t c) {
    if (!f) return 0;
    uint32_t g = cmap_raw(f, c);
    if (!g && f->symbol && c < 0x100) g = cmap_raw(f, 0xf000 + c);
    return g < (uint32_t) f->ng ? g : 0;
}
static double glyph_adv(const struct font *f, uint32_t g) {
    if (!f || !f->hmtx || f->nhm <= 0) return f ? f->upem / 2 : 0;
    uint32_t i = g < (uint32_t) f->nhm ? g : (uint32_t) f->nhm - 1;
    return f16(f, f->hmtx + i * 4);
}

/* ---------------------------------------------------------------- 開く */

static int font_setup(struct font *f, uint32_t dir) {
    f->dir = dir;
    uint32_t hl, l;
    uint32_t head = ftable(f, "head", &hl);
    if (!head || hl < 54) return 0;
    f->upem = (int) f16(f, head + 18);
    if (f->upem < 16 || f->upem > 16384) f->upem = 1000;
    f->bb[0] = fs16(f, head + 36); f->bb[1] = fs16(f, head + 38); f->bb[2] = fs16(f, head + 40); f->bb[3] = fs16(f, head + 42);
    f->locfmt = fs16(f, head + 50);
    uint32_t maxp = ftable(f, "maxp", NULL);
    f->ng = maxp ? (int) f16(f, maxp + 4) : 0;
    uint32_t hhea = ftable(f, "hhea", NULL);
    if (hhea) {
        f->asc = fs16(f, hhea + 4);
        f->desc = fs16(f, hhea + 6);
        f->gap = fs16(f, hhea + 8);
        f->nhm = (int) f16(f, hhea + 34);
    }
    f->hmtx = ftable(f, "hmtx", &f->hmtx_len);
    if (f->hmtx && (uint32_t) f->nhm * 4 > f->hmtx_len) f->nhm = (int) (f->hmtx_len / 4);
    uint32_t os2 = ftable(f, "OS/2", &l);
    f->weight = 400;
    if (os2) {
        f->weight = (int) f16(f, os2 + 4);
        uint32_t sel = f16(f, os2 + 62);
        f->italic = sel & 1;
        if (sel & 0x20 && f->weight < 600) f->weight = 700;
        if (f16(f, os2) >= 2 && l >= 90) { f->xH = fs16(f, os2 + 86); f->capH = fs16(f, os2 + 88); }
        if (!f->asc && !f->desc) { f->asc = fs16(f, os2 + 68); f->desc = fs16(f, os2 + 70); f->gap = fs16(f, os2 + 72); }
    }
    if (!f->asc && !f->desc) { f->asc = f->bb[3]; f->desc = f->bb[1]; }
    if (!f->capH) f->capH = f->asc * 7 / 10;
    if (!f->xH) f->xH = f->asc / 2;
    f->post = ftable(f, "post", NULL);
    if (f->post) {
        f->ulpos = fs16(f, f->post + 8);
        f->ulthick = fs16(f, f->post + 10);
        f->mono = f32(f, f->post + 12) != 0;
    }
    if (!f->ulthick) { f->ulthick = f->upem / 20; f->ulpos = -f->upem / 10; }
    /* cmap: 一番よい表を選ぶ */
    uint32_t cm = ftable(f, "cmap", NULL);
    if (cm) {
        uint32_t n = f16(f, cm + 2);
        int best = 0;
        for (uint32_t i = 0; i < n && i < 64; i++) {
            uint32_t r = cm + 4 + i * 8, pl = f16(f, r), en = f16(f, r + 2), st = cm + f32(f, r + 4);
            uint32_t fmt = f16(f, st);
            int sc = 0;
            if (fmt == 12 && ((pl == 3 && en == 10) || pl == 0)) sc = 6;
            else if (fmt == 4 && ((pl == 3 && en == 1) || pl == 0)) sc = 4;
            else if (fmt == 4 && pl == 3 && en == 0) sc = 3;
            else if ((fmt == 6 || fmt == 0) && pl == 1 && en == 0) sc = 1;
            else if (fmt == 6 && pl == 0) sc = 2;
            if (sc > best) { best = sc; f->cmap = st; f->cmapfmt = (int) fmt; f->symbol = pl == 3 && en == 0; }
        }
    }
    uint32_t nm = ftable(f, "name", NULL);
    name_get(f, nm, 6, f->ps, sizeof(f->ps));
    name_get(f, nm, 16, f->family, sizeof(f->family));
    if (!f->family[0]) name_get(f, nm, 1, f->family, sizeof(f->family));
    name_get(f, nm, 17, f->sub, sizeof(f->sub));
    if (!f->sub[0]) name_get(f, nm, 2, f->sub, sizeof(f->sub));
    name_get(f, nm, 4, f->full, sizeof(f->full));
    if (strcasestr(f->sub, "italic") || strcasestr(f->sub, "oblique")) f->italic = 1;
    f->glyf = ftable(f, "glyf", &f->glyf_len);
    f->loca = ftable(f, "loca", &f->loca_len);
    uint32_t co, cl;
    if ((co = ftable(f, "CFF ", &cl))) cff_open(f, co, cl, 0);
    else if ((co = ftable(f, "CFF2", &cl))) cff_open(f, co, cl, 1);
    if (f->glyf) f->glyf_len = f->glyf_len; /* そのまま */
    return f->is_cff || (f->glyf && f->loca) ? 1 : 2; /* 2: 形の無いフォント (色の絵文字など) */
}
static void font_close(struct font *f) {
    if (!f) return;
    if (f->mapped) munmap((void *) f->d, f->len);
    else free((void *) f->d);
    free(f->fd);
    free(f->path);
    free(f);
}
/* ファイルの n 番目のフォント (.ttc は複数入っている)。outline 0 なら名前だけでもよい */
static struct font *font_load(const char *path, int index, int need_outline) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size < 12 || st.st_size > (off_t) 0x7fffffff) { close(fd); return NULL; }
    void *m = mmap(NULL, (size_t) st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (m == MAP_FAILED) return NULL;
    struct font *f = calloc(1, sizeof(*f));
    f->d = m;
    f->len = (size_t) st.st_size;
    f->mapped = 1;
    f->path = strdup(path);
    f->index = index;
    uint32_t dir = 0;
    if (memcmp(f->d, "ttcf", 4) == 0) {
        uint32_t n = f32(f, 8);
        if ((uint32_t) index >= n) { font_close(f); return NULL; }
        dir = f32(f, 12 + (uint32_t) index * 4);
    } else if (index > 0) { font_close(f); return NULL; }
    int r = font_setup(f, dir);
    if (!r || (need_outline && r != 1)) { font_close(f); return NULL; }
    return f;
}
static struct font *font_from_mem(const void *data, size_t len) {
    if (len < 12) return NULL;
    struct font *f = calloc(1, sizeof(*f));
    uint8_t *d = malloc(len);
    memcpy(d, data, len);
    f->d = d;
    f->len = len;
    f->path = strdup("(メモリ)");
    uint32_t dir = memcmp(d, "ttcf", 4) == 0 ? f32(f, 12) : 0;
    if (font_setup(f, dir) != 1) { font_close(f); return NULL; }
    return f;
}
static int font_count_in(const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    uint8_t h[12];
    ssize_t r = read(fd, h, 12);
    close(fd);
    if (r < 12) return 0;
    if (memcmp(h, "ttcf", 4) == 0) { uint32_t n = be32(h + 8); return n > 64 ? 64 : (int) n; }
    return 1;
}

/* ---------------------------------------------------------------- 端末のフォントの一覧と、名前から探す */

struct fent { char *path; int index; char key_ps[96], key_full[128], key_fam[96]; int weight, italic; struct font *f; };
static struct fent *fents;
static int nfent, cfent, indexed;
static pthread_mutex_t font_lock = PTHREAD_MUTEX_INITIALIZER;

/* 比べるための形: 英字は小文字、空白・-・_ は取る */
static void norm(const char *s, char *o, size_t cap) {
    size_t k = 0;
    for (; *s && k + 1 < cap; s++) {
        unsigned char c = (unsigned char) *s;
        if (c == ' ' || c == '-' || c == '_') continue;
        o[k++] = (char) (c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    o[k] = 0;
}
static void fent_add(const char *path, int index, struct font *f) {
    if (nfent == cfent) {
        cfent = cfent ? cfent * 2 : 128;
        fents = realloc(fents, sizeof(struct fent) * (size_t) cfent);
    }
    struct fent *e = &fents[nfent++];
    memset(e, 0, sizeof(*e));
    e->path = strdup(path);
    e->index = index;
    norm(f->ps, e->key_ps, sizeof(e->key_ps));
    norm(f->full, e->key_full, sizeof(e->key_full));
    norm(f->family, e->key_fam, sizeof(e->key_fam));
    e->weight = f->weight;
    e->italic = f->italic;
}
static int font_ext(const char *n) {
    const char *d = strrchr(n, '.');
    return d && (!strcasecmp(d, ".ttf") || !strcasecmp(d, ".otf") || !strcasecmp(d, ".ttc") || !strcasecmp(d, ".otc"));
}
static void scan_dir(const char *dir, int depth) {
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *de;
    char **names = NULL;
    int nn = 0, cn = 0;
    while ((de = readdir(dp))) {
        if (de->d_name[0] == '.') continue;
        if (nn == cn) { cn = cn ? cn * 2 : 64; names = realloc(names, sizeof(char *) * (size_t) cn); }
        names[nn++] = strdup(de->d_name);
    }
    closedir(dp);
    for (int i = 0; i < nn; i++) {
        char p[1024];
        snprintf(p, sizeof(p), "%s/%s", dir, names[i]);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
            if (depth < 4) scan_dir(p, depth + 1);
        } else if (font_ext(names[i])) {
            int n = font_count_in(p);
            for (int k = 0; k < n; k++) {
                struct font *f = font_load(p, k, 0);
                if (!f) continue;
                if (f->is_cff || (f->glyf && f->loca)) fent_add(p, k, f);
                font_close(f);
            }
        }
        free(names[i]);
    }
    free(names);
}
static void font_index(void) {
    if (indexed) return;
    indexed = 1;
    const char *env = getenv("MACHORUN_FONTS");
    if (env && *env) {
        char *e = strdup(env), *sv = NULL;
        for (char *t = strtok_r(e, ":", &sv); t; t = strtok_r(NULL, ":", &sv)) scan_dir(t, 0);
        free(e);
    }
    scan_dir("/system/fonts", 0);
    scan_dir("/product/fonts", 0);
    scan_dir("/system/product/fonts", 0);
}
static struct font *fent_font(struct fent *e) {
    if (!e->f) e->f = font_load(e->path, e->index, 1);
    return e->f;
}

static const char *fam_sans[] = {"roboto", "notosans", "droidsans", "opensans", "sourcesanspro", "dejavusans", "liberationsans",
                                 "arimo", "arial", "helvetica", "freesans", "carlito", "inter", NULL};
static const char *fam_serif[] = {"notoserif", "droidserif", "sourceserifpro", "dejavuserif", "liberationserif", "tinos",
                                  "timesnewroman", "freeserif", NULL};
static const char *fam_mono[] = {"droidsansmono", "notosansmono", "robotomono", "cutivemono", "sourcecodepro", "dejavusansmono",
                                 "liberationmono", "jetbrainsmono", "freemono", NULL};
static const char *fam_cjk[] = {"notosanscjkjp", "notosansjp", "sourcehansansjp", "sourcehansans", "notosanscjk", "ipagothic",
                                "ipapgothic", "ipaexgothic", "takaopgothic", "droidsansjapanese", "droidsansfallback",
                                "wenquanyizenhei", "notosanscjksc", "notosanscjktc", "notosanscjkkr", NULL};
static const char *fam_cjk_serif[] = {"notoserifcjkjp", "notoserifjp", "sourcehanserifjp", "ipamincho", "ipapmincho",
                                      "ipaexmincho", NULL};

static int has_word(const char *k, const char *w) { return strstr(k, w) != NULL; }
/* 決まった家族の中で、太さと斜めが近いもの */
static struct fent *pick_family(const char *fam, int bold, int ital) {
    struct fent *best = NULL;
    int bs = 1 << 30;
    for (int i = 0; i < nfent; i++) {
        struct fent *e = &fents[i];
        if (strcmp(e->key_fam, fam) != 0) continue;
        int sc = abs(e->weight - (bold ? 700 : 400)) + (e->italic != ital ? 300 : 0);
        if (sc < bs) { bs = sc; best = e; }
    }
    return best;
}
static struct fent *pick_list(const char **list, int bold, int ital) {
    for (int i = 0; list[i]; i++) {
        struct fent *e = pick_family(list[i], bold, ital);
        if (e && fent_font(e)) return e;
    }
    return NULL;
}
static struct fent *any_font(void) {
    for (int i = 0; i < nfent; i++) if (fent_font(&fents[i])) return &fents[i];
    return NULL;
}
/* 名前 (PostScript 名・フルネーム・家族の名前、または Mac のフォントの名前) からフォントを選ぶ */
static struct font *font_by_name(const char *name, int *fb, int *fi) {
    pthread_mutex_lock(&font_lock);
    font_index();
    char k[256];
    norm(name ? name : "", k, sizeof(k));
    int bold = has_word(k, "bold") || has_word(k, "black") || has_word(k, "heavy") || has_word(k, "semibold") ||
               has_word(k, "demi") || has_word(k, "w6") || has_word(k, "w7") || has_word(k, "w8");
    int ital = has_word(k, "italic") || has_word(k, "oblique");
    struct fent *e = NULL;
    for (int i = 0; k[0] && i < nfent && !e; i++) if (!strcmp(fents[i].key_ps, k) || !strcmp(fents[i].key_full, k)) e = &fents[i];
    if (e && !fent_font(e)) e = NULL;
    if (!e && k[0]) {
        e = pick_family(k, bold, ital);
        if (e && !fent_font(e)) e = NULL;
    }
    if (!e) {
        /* 家族の名前 + 太さなど (例: "notosans" + "bold") */
        char base[256];
        snprintf(base, sizeof(base), "%s", k);
        const char *sfx[] = {"bolditalic", "boldoblique", "semibold", "bold", "italic", "oblique", "regular", "medium", "light",
                             "black", "heavy", "roman", "book", "mt", "ps", NULL};
        for (int again = 1; again;) {
            again = 0;
            size_t bl = strlen(base);
            for (int i = 0; sfx[i]; i++) {
                size_t sl = strlen(sfx[i]);
                if (bl > sl && !strcmp(base + bl - sl, sfx[i])) { base[bl - sl] = 0; again = 1; break; }
            }
        }
        if (base[0]) { e = pick_family(base, bold, ital); if (e && !fent_font(e)) e = NULL; }
    }
    if (!e) {
        const char **list = fam_sans;
        if (has_word(k, "mincho") || has_word(k, "明朝") || has_word(k, "songti") || has_word(k, "stsong") || has_word(k, "myungjo") ||
            has_word(k, "batang"))
            list = fam_cjk_serif;
        else if (has_word(k, "hiragino") || has_word(k, "ヒラギノ") || has_word(k, "osaka") || has_word(k, "yugothic") ||
                 has_word(k, "游") || has_word(k, "pingfang") || has_word(k, "heiti") || has_word(k, "applesdgothic") ||
                 has_word(k, "msgothic") || has_word(k, "meiryo") || has_word(k, "gothic") || has_word(k, "kaku") ||
                 has_word(k, "ゴシック") || has_word(k, "hei"))
            list = fam_cjk;
        else if (has_word(k, "courier") || has_word(k, "menlo") || has_word(k, "monaco") || has_word(k, "sfmono") ||
                 has_word(k, "andale") || has_word(k, "consolas") || has_word(k, "mono"))
            list = fam_mono;
        else if ((has_word(k, "times") || has_word(k, "georgia") || has_word(k, "palatino") || has_word(k, "baskerville") ||
                  has_word(k, "newyork") || has_word(k, "garamond") || has_word(k, "didot") || has_word(k, "bodoni") ||
                  has_word(k, "cochin") || has_word(k, "hoefler") || has_word(k, "charter") || has_word(k, "serif")) &&
                 !has_word(k, "sansserif"))
            list = fam_serif;
        e = pick_list(list, bold, ital);
        if (!e && list == fam_cjk_serif) e = pick_list(fam_cjk, bold, ital);
        if (!e) e = pick_list(fam_sans, bold, ital);
        if (!e) e = any_font();
    }
    struct font *f = e ? fent_font(e) : NULL;
    if (fb) *fb = f && bold && f->weight < 600;
    if (fi) *fi = f && ital && !f->italic;
    pthread_mutex_unlock(&font_lock);
    return f;
}

/* 字の無い文字のための代わりのフォント (覚えておく) */
#define FB_N 1024
static struct { uint32_t c; struct font *f; int set; } fbcache[FB_N];
static int is_cjk(uint32_t c) {
    return (c >= 0x2e80 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7af) || (c >= 0xf900 && c <= 0xfaff) ||
           (c >= 0xfe30 && c <= 0xfe4f) || (c >= 0xff00 && c <= 0xffef) || (c >= 0x20000 && c <= 0x3ffff) || (c >= 0x3000 && c <= 0x30ff);
}
static struct font *font_fallback(uint32_t c) {
    pthread_mutex_lock(&font_lock);
    font_index();
    uint32_t h = (c * 2654435761u) % FB_N;
    if (fbcache[h].set && fbcache[h].c == c) { struct font *r = fbcache[h].f; pthread_mutex_unlock(&font_lock); return r; }
    struct font *r = NULL;
    const char **lists[3] = {is_cjk(c) ? fam_cjk : fam_sans, is_cjk(c) ? fam_sans : fam_cjk, fam_serif};
    for (int l = 0; l < 3 && !r; l++) {
        for (int i = 0; lists[l][i] && !r; i++) {
            struct fent *e = pick_family(lists[l][i], 0, 0);
            if (e && fent_font(e) && cmap_glyph(e->f, c)) r = e->f;
        }
    }
    for (int i = 0; i < nfent && !r; i++) {
        struct font *f = fent_font(&fents[i]);
        if (f && cmap_glyph(f, c)) r = f;
    }
    fbcache[h].c = c;
    fbcache[h].f = r;
    fbcache[h].set = 1;
    pthread_mutex_unlock(&font_lock);
    return r;
}
/* 自分で足したフォントのファイル (CTFontManagerRegisterFontsForURL)。足した数を返す */
static int font_register(const char *path) {
    pthread_mutex_lock(&font_lock);
    font_index();
    int n = font_count_in(path), added = 0;
    for (int k = 0; k < n; k++) {
        struct font *f = font_load(path, k, 1);
        if (!f) continue;
        fent_add(path, k, f);
        /* 先に探されるように、前へ動かす */
        struct fent e = fents[nfent - 1];
        memmove(fents + 1, fents, sizeof(struct fent) * (size_t) (nfent - 1));
        fents[0] = e;
        fents[0].f = f;
        added++;
    }
    pthread_mutex_unlock(&font_lock);
    return added;
}
