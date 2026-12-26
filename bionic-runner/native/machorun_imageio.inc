/*
 * machorun の ImageIO の一部 (machorun_fw.c の中に入れて使う)。中身は自作。
 * 読む: PNG・JPEG (ふつう・プログレッシブ)・GIF (動くものもこま毎に)・BMP・TIFF (圧縮なし・LZW・PackBits)。
 *       ほか (WebP・HEIC など) は、Android 11 からある端末の画像の読み取り (AImageDecoder) があれば使う。
 * 書く: PNG・JPEG・GIF (色は決まった 252 色にする)・BMP・TIFF (圧縮なし)。
 * CGImageSource・CGImageDestination と、kUTType… の名前。
 */
#include <dlfcn.h>

/* 読んだ画像: RGBA (掛けていない形) */
struct rgba { int w, h; uint8_t *p; int alpha, gray; int delay; int orient; };

static int rgba_alloc(struct rgba *im, int w, int h) {
    if (w <= 0 || h <= 0 || (int64_t) w * h > 200000000) return 0;
    im->w = w;
    im->h = h;
    im->p = calloc((size_t) w * (size_t) h, 4);
    return im->p != NULL;
}

/* ---------------------------------------------------------------- PNG */

static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
static int png_decode(const uint8_t *d, size_t n, struct rgba *im) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    if (n < 33 || memcmp(d, sig, 8)) return 0;
    size_t p = 8;
    int w = 0, h = 0, bd = 0, ct = 0, il = 0;
    uint8_t pal[256 * 4];
    memset(pal, 0xff, sizeof(pal));
    int npal = 0, trns = 0;
    uint16_t key[3] = {0, 0, 0};
    uint8_t *idat = NULL;
    size_t nid = 0, cid = 0;
    while (p + 12 <= n) {
        uint32_t len = be32(d + p);
        const uint8_t *t = d + p + 4, *cd = d + p + 8;
        if (len > n - p - 12) break;
        if (!memcmp(t, "IHDR", 4) && len >= 13) {
            w = (int) be32(cd); h = (int) be32(cd + 4); bd = cd[8]; ct = cd[9]; il = cd[12];
        } else if (!memcmp(t, "PLTE", 4)) {
            npal = (int) (len / 3 > 256 ? 256 : len / 3);
            for (int i = 0; i < npal; i++) { pal[i * 4] = cd[i * 3]; pal[i * 4 + 1] = cd[i * 3 + 1]; pal[i * 4 + 2] = cd[i * 3 + 2]; }
        } else if (!memcmp(t, "tRNS", 4)) {
            trns = 1;
            if (ct == 3) for (uint32_t i = 0; i < len && i < 256; i++) pal[i * 4 + 3] = cd[i];
            else if (ct == 0 && len >= 2) key[0] = (uint16_t) (cd[0] << 8 | cd[1]);
            else if (ct == 2 && len >= 6) for (int i = 0; i < 3; i++) key[i] = (uint16_t) (cd[i * 2] << 8 | cd[i * 2 + 1]);
        } else if (!memcmp(t, "IDAT", 4)) {
            if (nid + len > cid) { cid = (nid + len) * 2; idat = realloc(idat, cid); }
            memcpy(idat + nid, cd, len);
            nid += len;
        } else if (!memcmp(t, "IEND", 4)) break;
        p += 12 + len;
    }
    int ch = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0;
    if (!ch || !w || !h || !idat || (bd != 1 && bd != 2 && bd != 4 && bd != 8 && bd != 16) || !rgba_alloc(im, w, h)) { free(idat); return 0; }
    int bits = ch * bd, bpp = bits >= 8 ? bits / 8 : 1;
    static const int xs[7] = {0, 4, 0, 2, 0, 1, 0}, ys[7] = {0, 0, 4, 0, 2, 0, 1}, dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
    size_t total = 0;
    for (int ps = 0; ps < (il ? 7 : 1); ps++) {
        size_t pw = il ? (size_t) ((w - xs[ps] + dx[ps] - 1) / dx[ps]) : (size_t) w, ph = il ? (size_t) ((h - ys[ps] + dy[ps] - 1) / dy[ps]) : (size_t) h;
        if (w <= xs[ps] || h <= ys[ps]) continue;
        total += ph * (1 + (pw * (size_t) bits + 7) / 8);
    }
    uint8_t *raw = malloc(total + 1);
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    inflateInit(&zs);
    zs.next_in = idat;
    zs.avail_in = (uInt) nid;
    zs.next_out = raw;
    zs.avail_out = (uInt) total;
    inflate(&zs, Z_FINISH);
    size_t got = total - zs.avail_out;
    inflateEnd(&zs);
    free(idat);
    memset(raw + got, 0, total - got);
    im->alpha = ct == 4 || ct == 6 || trns;
    im->gray = ct == 0 || ct == 4;
    size_t off = 0;
    for (int ps = 0; ps < (il ? 7 : 1); ps++) {
        int X0 = il ? xs[ps] : 0, Y0 = il ? ys[ps] : 0, DX = il ? dx[ps] : 1, DY = il ? dy[ps] : 1;
        if (w <= X0 || h <= Y0) continue;
        size_t pw = (size_t) ((w - X0 + DX - 1) / DX), ph = (size_t) ((h - Y0 + DY - 1) / DY);
        size_t rb = (pw * (size_t) bits + 7) / 8;
        uint8_t *prev = calloc(rb + 1, 1);
        for (size_t y = 0; y < ph; y++) {
            uint8_t *row = raw + off + 1;
            int ft = raw[off];
            for (size_t i = 0; i < rb; i++) {
                int a = i >= (size_t) bpp ? row[i - (size_t) bpp] : 0, b = prev[i], c = i >= (size_t) bpp ? prev[i - (size_t) bpp] : 0;
                int v = row[i];
                if (ft == 1) v += a;
                else if (ft == 2) v += b;
                else if (ft == 3) v += (a + b) / 2;
                else if (ft == 4) v += paeth(a, b, c);
                row[i] = (uint8_t) v;
            }
            for (size_t x = 0; x < pw; x++) {
                uint32_t s[4] = {0, 0, 0, 0};
                for (int k = 0; k < ch; k++) {
                    size_t bit = (x * (size_t) ch + (size_t) k) * (size_t) bd;
                    if (bd == 16) s[k] = (uint32_t) (row[bit / 8] << 8 | row[bit / 8 + 1]);
                    else if (bd == 8) s[k] = row[bit / 8];
                    else s[k] = (uint32_t) (row[bit / 8] >> (8 - bd - (int) (bit % 8))) & ((1u << bd) - 1);
                }
                uint8_t *q = im->p + ((size_t) (Y0 + (int) y * DY) * (size_t) w + (size_t) (X0 + (int) x * DX)) * 4;
                int mx = (1 << bd) - 1;
#define SC(v) (bd == 16 ? (uint8_t) ((v) >> 8) : (uint8_t) ((v) * 255 / mx))
                if (ct == 3) { memcpy(q, pal + (s[0] & 255) * 4, 4); }
                else if (ct == 0) { q[0] = q[1] = q[2] = SC(s[0]); q[3] = trns && s[0] == key[0] ? 0 : 255; }
                else if (ct == 4) { q[0] = q[1] = q[2] = SC(s[0]); q[3] = SC(s[1]); }
                else if (ct == 2) {
                    q[0] = SC(s[0]); q[1] = SC(s[1]); q[2] = SC(s[2]);
                    q[3] = trns && s[0] == key[0] && s[1] == key[1] && s[2] == key[2] ? 0 : 255;
                } else { q[0] = SC(s[0]); q[1] = SC(s[1]); q[2] = SC(s[2]); q[3] = SC(s[3]); }
#undef SC
            }
            memcpy(prev, row, rb);
            off += rb + 1;
        }
        free(prev);
    }
    free(raw);
    return 1;
}
static void put32be(uint8_t *p, uint32_t v) { p[0] = (uint8_t) (v >> 24); p[1] = (uint8_t) (v >> 16); p[2] = (uint8_t) (v >> 8); p[3] = (uint8_t) v; }
static void png_chunk(struct cfdata *o, const char *type, const uint8_t *d, uint32_t len) {
    uint8_t h[8];
    put32be(h, len);
    memcpy(h + 4, type, 4);
    cfdata_append(o, h, 8);
    cfdata_append(o, d, len);
    uLong c = crc32(0, (const Bytef *) type, 4);
    if (len) c = crc32(c, d, len);
    put32be(h, (uint32_t) c);
    cfdata_append(o, h, 4);
}
static int png_encode(const struct rgba *im, struct cfdata *o) {
    int ch = im->alpha ? 4 : 3;
    if (im->gray) ch = im->alpha ? 2 : 1;
    size_t rb = (size_t) im->w * (size_t) ch;
    uint8_t *raw = malloc((rb + 1) * (size_t) im->h), *cur = malloc(rb), *prev = calloc(rb, 1), *best = malloc(rb), *tmp = malloc(rb);
    for (int y = 0; y < im->h; y++) {
        for (int x = 0; x < im->w; x++) {
            const uint8_t *s = im->p + ((size_t) y * (size_t) im->w + (size_t) x) * 4;
            uint8_t *d = cur + (size_t) x * (size_t) ch;
            if (ch == 1) d[0] = s[0];
            else if (ch == 2) { d[0] = s[0]; d[1] = s[3]; }
            else { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; if (ch == 4) d[3] = s[3]; }
        }
        /* 行ごとに、一番小さくなりそうな方法を選ぶ */
        long bs = -1;
        int bf = 0;
        for (int ft = 0; ft < 5; ft++) {
            long sum = 0;
            for (size_t i = 0; i < rb; i++) {
                int a = i >= (size_t) ch ? cur[i - (size_t) ch] : 0, b = prev[i], c = i >= (size_t) ch ? prev[i - (size_t) ch] : 0, v = cur[i];
                if (ft == 1) v -= a; else if (ft == 2) v -= b; else if (ft == 3) v -= (a + b) / 2; else if (ft == 4) v -= paeth(a, b, c);
                tmp[i] = (uint8_t) v;
                sum += (int8_t) tmp[i] < 0 ? -(int8_t) tmp[i] : (int8_t) tmp[i];
            }
            if (bs < 0 || sum < bs) { bs = sum; bf = ft; memcpy(best, tmp, rb); }
        }
        raw[(size_t) y * (rb + 1)] = (uint8_t) bf;
        memcpy(raw + (size_t) y * (rb + 1) + 1, best, rb);
        memcpy(prev, cur, rb);
    }
    uLongf zl = compressBound((uLong) ((rb + 1) * (size_t) im->h));
    uint8_t *z = malloc(zl);
    int ok = compress2(z, &zl, raw, (uLong) ((rb + 1) * (size_t) im->h), 6) == Z_OK;
    if (ok) {
        static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
        cfdata_append(o, sig, 8);
        uint8_t ih[13];
        put32be(ih, (uint32_t) im->w);
        put32be(ih + 4, (uint32_t) im->h);
        ih[8] = 8;
        ih[9] = (uint8_t) (ch == 1 ? 0 : ch == 2 ? 4 : ch == 3 ? 2 : 6);
        ih[10] = ih[11] = ih[12] = 0;
        png_chunk(o, "IHDR", ih, 13);
        png_chunk(o, "IDAT", z, (uint32_t) zl);
        png_chunk(o, "IEND", NULL, 0);
    }
    free(z); free(raw); free(cur); free(prev); free(best); free(tmp);
    return ok;
}

/* ---------------------------------------------------------------- JPEG */

static const uint8_t zz[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21,
                               28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61,
                               54, 47, 55, 62, 63};
struct jhuff { uint8_t fast[512], fastlen[512]; int32_t maxcode[18], valptr[17]; uint16_t mincode[17]; uint8_t vals[256]; int ok; };
struct jcomp { int id, h, v, tq, td, ta, bw, bh, cw, chh, pred; int16_t *coef; uint8_t *pix; };
struct jdec {
    const uint8_t *p, *e;
    uint32_t bits;
    int nb, marker;
    uint16_t q[4][64];
    struct jhuff dc[4], ac[4];
    struct jcomp c[4];
    int nc, w, h, hmax, vmax, mcux, mcuy, prog, rst, eobrun, ss, se, ah, al, ns, sc[4], adobe, transform, orient;
};
static void jh_build(struct jhuff *h, const uint8_t *bits, const uint8_t *vals) {
    memset(h, 0, sizeof(*h));
    int k = 0, code = 0;
    for (int l = 1; l <= 16; l++) {
        h->valptr[l] = k;
        h->mincode[l] = (uint16_t) code;
        for (int i = 0; i < bits[l - 1] && k < 256; i++) {
            h->vals[k] = vals[k];
            if (l <= 9) {
                int sh = 9 - l;
                for (int j = 0; j < (1 << sh); j++) {
                    int idx = (code << sh) | j;
                    if (idx < 512) { h->fast[idx] = vals[k]; h->fastlen[idx] = (uint8_t) l; }
                }
            }
            code++;
            k++;
        }
        h->maxcode[l] = bits[l - 1] ? code - 1 : -1;
        code <<= 1;
    }
    h->maxcode[17] = 0x7fffffff;
    h->ok = 1;
}
static void jfill(struct jdec *j) {
    while (j->nb <= 24) {
        int b = 0;
        if (!j->marker && j->p < j->e) {
            b = *j->p++;
            if (b == 0xff) {
                int c = j->p < j->e ? *j->p : 0;
                if (c == 0) j->p++;
                else { j->marker = c; j->p--; b = 0; }
            }
        }
        j->bits |= (uint32_t) b << (24 - j->nb);
        j->nb += 8;
    }
}
static int jbits(struct jdec *j, int n) {
    if (!n) return 0;
    jfill(j);
    int v = (int) (j->bits >> (32 - n));
    j->bits <<= n;
    j->nb -= n;
    return v;
}
static int jbit(struct jdec *j) { return jbits(j, 1); }
static int jdecode(struct jdec *j, const struct jhuff *h) {
    jfill(j);
    int f = (int) (j->bits >> 23);
    if (h->fastlen[f]) {
        int l = h->fastlen[f];
        j->bits <<= l;
        j->nb -= l;
        return h->fast[f];
    }
    int code = 0;
    for (int l = 1; l <= 16; l++) {
        code = (code << 1) | (int) (j->bits >> 31);
        j->bits <<= 1;
        j->nb--;
        if (h->maxcode[l] >= 0 && code <= h->maxcode[l]) {
            int k = h->valptr[l] + code - h->mincode[l];
            return k >= 0 && k < 256 ? h->vals[k] : 0;
        }
    }
    return 0;
}
static int jext(int v, int s) { return s == 0 ? 0 : v < (1 << (s - 1)) ? v - (1 << s) + 1 : v; }
static void jblock(struct jdec *j, struct jcomp *c, int16_t *b) {
    if (!j->prog) {
        int t = jdecode(j, &j->dc[c->td]);
        int diff = t ? jext(jbits(j, t), t) : 0;
        c->pred += diff;
        b[0] = (int16_t) c->pred;
        for (int k = 1; k < 64;) {
            int rs = jdecode(j, &j->ac[c->ta]), r = rs >> 4, s = rs & 15;
            if (!s) { if (r < 15) break; k += 16; continue; }
            k += r;
            if (k > 63) break;
            b[zz[k]] = (int16_t) jext(jbits(j, s), s);
            k++;
        }
        return;
    }
    if (j->ss == 0) {
        if (j->ah == 0) {
            int t = jdecode(j, &j->dc[c->td]);
            int diff = t ? jext(jbits(j, t), t) : 0;
            c->pred += diff;
            b[0] = (int16_t) (c->pred * (1 << j->al));
        } else if (jbit(j)) {
            b[0] = (int16_t) (b[0] | (1 << j->al));
        }
        return;
    }
    if (j->ah == 0) {
        if (j->eobrun) { j->eobrun--; return; }
        for (int k = j->ss; k <= j->se;) {
            int rs = jdecode(j, &j->ac[c->ta]), r = rs >> 4, s = rs & 15;
            if (!s) {
                if (r < 15) { j->eobrun = (1 << r) - 1; if (r) j->eobrun += jbits(j, r); break; }
                k += 16;
                continue;
            }
            k += r;
            if (k > 63) break;
            b[zz[k]] = (int16_t) (jext(jbits(j, s), s) * (1 << j->al));
            k++;
        }
        return;
    }
    int bit = 1 << j->al;
    int k = j->ss;
    if (j->eobrun) {
        j->eobrun--;
        for (; k <= j->se; k++) {
            int16_t *p = &b[zz[k]];
            if (*p && jbit(j) && !(*p & bit)) *p = (int16_t) (*p > 0 ? *p + bit : *p - bit);
        }
        return;
    }
    do {
        int rs = jdecode(j, &j->ac[c->ta]), r = rs >> 4, s = rs & 15;
        if (!s) {
            if (r < 15) { j->eobrun = (1 << r) - 1; if (r) j->eobrun += jbits(j, r); r = 64; }
        } else {
            s = jbit(j) ? bit : -bit;
        }
        while (k <= j->se) {
            int16_t *p = &b[zz[k++]];
            if (*p) {
                if (jbit(j) && !(*p & bit)) *p = (int16_t) (*p > 0 ? *p + bit : *p - bit);
            } else {
                if (r == 0) { *p = (int16_t) s; break; }
                r--;
            }
        }
    } while (k <= j->se);
}
static void jreset(struct jdec *j) {
    j->bits = 0;
    j->nb = 0;
    j->eobrun = 0;
    for (int i = 0; i < j->nc; i++) j->c[i].pred = 0;
    /* RSTn を読み飛ばす */
    if (j->marker >= 0xd0 && j->marker <= 0xd7) { j->p += 2; }
    j->marker = 0;
}
static void jscan(struct jdec *j) {
    int n = 0;
    if (j->ns == 1) {
        struct jcomp *c = &j->c[j->sc[0]];
        int bx = (c->cw + 7) / 8, by = (c->chh + 7) / 8;
        for (int y = 0; y < by; y++)
            for (int x = 0; x < bx; x++) {
                if (j->rst && n && n % j->rst == 0) jreset(j);
                jblock(j, c, c->coef + ((size_t) y * (size_t) c->bw + (size_t) x) * 64);
                n++;
            }
        return;
    }
    for (int my = 0; my < j->mcuy; my++)
        for (int mx = 0; mx < j->mcux; mx++) {
            if (j->rst && n && n % j->rst == 0) jreset(j);
            for (int s = 0; s < j->ns; s++) {
                struct jcomp *c = &j->c[j->sc[s]];
                for (int v = 0; v < c->v; v++)
                    for (int h = 0; h < c->h; h++) {
                        size_t bx = (size_t) (mx * c->h + h), by = (size_t) (my * c->v + v);
                        jblock(j, c, c->coef + (by * (size_t) c->bw + bx) * 64);
                    }
            }
            n++;
        }
}
static double jcos[8][8];
static void jcos_init(void) {
    static int done;
    if (done) return;
    for (int x = 0; x < 8; x++)
        for (int u = 0; u < 8; u++) jcos[x][u] = (u ? 1 : M_SQRT1_2) * cos((2 * x + 1) * u * M_PI / 16) / 2;
    done = 1;
}
static void jidct(const int16_t *in, const uint16_t *q, uint8_t *out, int stride) {
    double t[64], f[64];
    for (int i = 0; i < 64; i++) f[i] = in[i] * q[i];
    for (int v = 0; v < 8; v++)
        for (int x = 0; x < 8; x++) {
            double s = 0;
            for (int u = 0; u < 8; u++) s += jcos[x][u] * f[v * 8 + u];
            t[v * 8 + x] = s;
        }
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            double s = 0;
            for (int v = 0; v < 8; v++) s += jcos[y][v] * t[v * 8 + x];
            int p = (int) lrint(s + 128);
            out[y * stride + x] = (uint8_t) (p < 0 ? 0 : p > 255 ? 255 : p);
        }
}
static int read_exif_orient(const uint8_t *d, size_t n) {
    if (n < 14 || memcmp(d, "Exif\0\0", 6)) return 0;
    const uint8_t *t = d + 6;
    size_t tn = n - 6;
    int le = t[0] == 'I';
#define R16(o) ((o) + 2 <= tn ? (le ? (t[o] | t[(o) + 1] << 8) : (t[o] << 8 | t[(o) + 1])) : 0)
#define R32(o) ((o) + 4 <= tn ? (le ? ((uint32_t) t[o] | (uint32_t) t[(o) + 1] << 8 | (uint32_t) t[(o) + 2] << 16 | (uint32_t) t[(o) + 3] << 24) : be32(t + (o))) : 0)
    uint32_t ifd = R32(4);
    int cnt = R16(ifd);
    for (int i = 0; i < cnt && i < 256; i++) {
        uint32_t e = ifd + 2 + (uint32_t) i * 12;
        if (R16(e) == 0x112) return R16(e + 8);
    }
#undef R16
#undef R32
    return 0;
}
static int jpeg_decode(const uint8_t *d, size_t n, struct rgba *im) {
    if (n < 4 || d[0] != 0xff || d[1] != 0xd8) return 0;
    struct jdec *j = calloc(1, sizeof(*j));
    j->e = d + n;
    const uint8_t *p = d + 2;
    int ok = 0, have_frame = 0;
    jcos_init();
    while (p + 4 <= d + n) {
        if (*p != 0xff) { p++; continue; }
        int m = p[1];
        if (m == 0xff) { p++; continue; }
        p += 2;
        if (m == 0xd8 || (m >= 0xd0 && m <= 0xd7) || m == 0x01) continue;
        if (m == 0xd9) break;
        if (p + 2 > d + n) break;
        size_t L = (size_t) (p[0] << 8 | p[1]);
        const uint8_t *s = p + 2, *se = p + L;
        if (se > d + n || L < 2) break;
        if (m == 0xdb) {
            while (s < se) {
                int pq = *s >> 4, tq = *s & 3;
                s++;
                for (int k = 0; k < 64; k++) {
                    int v = pq ? (s[0] << 8 | s[1]) : s[0];
                    s += pq ? 2 : 1;
                    j->q[tq][zz[k]] = (uint16_t) v;
                }
            }
        } else if (m == 0xc4) {
            while (s + 17 <= se) {
                int tc = *s >> 4, th = *s & 3;
                const uint8_t *bits = s + 1;
                int tot = 0;
                for (int i = 0; i < 16; i++) tot += bits[i];
                if (s + 17 + tot > se) break;
                jh_build(tc ? &j->ac[th] : &j->dc[th], bits, s + 17);
                s += 17 + tot;
            }
        } else if (m == 0xc0 || m == 0xc1 || m == 0xc2) {
            if (s[0] != 8) goto done;
            j->prog = m == 0xc2;
            j->h = s[1] << 8 | s[2];
            j->w = s[3] << 8 | s[4];
            j->nc = s[5];
            if (j->nc < 1 || j->nc > 4 || !j->w || !j->h) goto done;
            for (int i = 0; i < j->nc; i++) {
                struct jcomp *c = &j->c[i];
                c->id = s[6 + i * 3];
                c->h = s[7 + i * 3] >> 4;
                c->v = s[7 + i * 3] & 15;
                c->tq = s[8 + i * 3] & 3;
                if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4) goto done;
                if (c->h > j->hmax) j->hmax = c->h;
                if (c->v > j->vmax) j->vmax = c->v;
            }
            j->mcux = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
            j->mcuy = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
            for (int i = 0; i < j->nc; i++) {
                struct jcomp *c = &j->c[i];
                c->bw = j->mcux * c->h;
                c->bh = j->mcuy * c->v;
                c->cw = (j->w * c->h + j->hmax - 1) / j->hmax;
                c->chh = (j->h * c->v + j->vmax - 1) / j->vmax;
                c->coef = calloc((size_t) c->bw * (size_t) c->bh, 64 * sizeof(int16_t));
                if (!c->coef) goto done;
            }
            have_frame = 1;
        } else if ((m >= 0xc3 && m <= 0xcf) && m != 0xc4 && m != 0xc8 && m != 0xcc) {
            goto done; /* 算術符号化・ロスレスなどは読めない */
        } else if (m == 0xdd) {
            j->rst = s[0] << 8 | s[1];
        } else if (m == 0xee && L >= 14 && !memcmp(s, "Adobe", 5)) {
            j->adobe = 1;
            j->transform = s[11];
        } else if (m == 0xe1) {
            int o = read_exif_orient(s, (size_t) (se - s));
            if (o) j->orient = o;
        } else if (m == 0xda) {
            if (!have_frame) goto done;
            j->ns = s[0];
            if (j->ns < 1 || j->ns > 4) goto done;
            for (int i = 0; i < j->ns; i++) {
                int id = s[1 + i * 2], t = s[2 + i * 2], k;
                for (k = 0; k < j->nc; k++) if (j->c[k].id == id) break;
                if (k == j->nc) goto done;
                j->sc[i] = k;
                j->c[k].td = t >> 4 & 3;
                j->c[k].ta = t & 3;
            }
            j->ss = s[1 + j->ns * 2];
            j->se = s[2 + j->ns * 2];
            j->ah = s[3 + j->ns * 2] >> 4;
            j->al = s[3 + j->ns * 2] & 15;
            if (!j->prog) { j->ss = 0; j->se = 63; j->ah = j->al = 0; }
            j->p = se;
            j->bits = 0;
            j->nb = 0;
            j->marker = 0;
            j->eobrun = 0;
            for (int i = 0; i < j->nc; i++) j->c[i].pred = 0;
            jscan(j);
            /* 次の印 (marker) まで進む */
            p = j->p;
            while (p + 1 < d + n && !(p[0] == 0xff && p[1] != 0 && !(p[1] >= 0xd0 && p[1] <= 0xd7))) p++;
            continue;
        }
        p = se;
    }
    if (!have_frame || !rgba_alloc(im, j->w, j->h)) goto done;
    /* 戻す (逆 DCT) */
    for (int i = 0; i < j->nc; i++) {
        struct jcomp *c = &j->c[i];
        size_t pw = (size_t) c->bw * 8;
        c->pix = malloc(pw * (size_t) c->bh * 8);
        for (int by = 0; by < c->bh; by++)
            for (int bx = 0; bx < c->bw; bx++)
                jidct(c->coef + ((size_t) by * (size_t) c->bw + (size_t) bx) * 64, j->q[c->tq], c->pix + (size_t) by * 8 * pw + (size_t) bx * 8, (int) pw);
    }
    for (int y = 0; y < j->h; y++)
        for (int x = 0; x < j->w; x++) {
            int v[4];
            for (int i = 0; i < j->nc; i++) {
                struct jcomp *c = &j->c[i];
                size_t pw = (size_t) c->bw * 8;
                if (c->h == j->hmax && c->v == j->vmax) { v[i] = c->pix[(size_t) y * pw + (size_t) x]; continue; }
                /* 間引いた色は、となりと混ぜて広げる (libjpeg と同じ考え方) */
                double fx = (x + 0.5) * c->h / j->hmax - 0.5, fy = (y + 0.5) * c->v / j->vmax - 0.5;
                if (fx < 0) fx = 0;
                if (fy < 0) fy = 0;
                int x0 = (int) fx, y0 = (int) fy, x1 = x0 + 1 < c->cw ? x0 + 1 : x0, y1 = y0 + 1 < c->chh ? y0 + 1 : y0;
                double ax = fx - x0, ay = fy - y0;
                const uint8_t *r0 = c->pix + (size_t) y0 * pw, *r1 = c->pix + (size_t) y1 * pw;
                double t = (r0[x0] * (1 - ax) + r0[x1] * ax) * (1 - ay) + (r1[x0] * (1 - ax) + r1[x1] * ax) * ay;
                v[i] = (int) lrint(t);
            }
            uint8_t *q = im->p + ((size_t) y * (size_t) j->w + (size_t) x) * 4;
            int r, g, b;
            if (j->nc == 1) { r = g = b = v[0]; }
            else if (j->nc == 3 && j->adobe && j->transform == 0) { r = v[0]; g = v[1]; b = v[2]; }
            else {
                double Y = v[0], cb = v[1] - 128.0, cr = v[2] - 128.0;
                r = (int) lrint(Y + 1.402 * cr);
                g = (int) lrint(Y - 0.344136 * cb - 0.714136 * cr);
                b = (int) lrint(Y + 1.772 * cb);
                r = r < 0 ? 0 : r > 255 ? 255 : r;
                g = g < 0 ? 0 : g > 255 ? 255 : g;
                b = b < 0 ? 0 : b > 255 ? 255 : b;
                if (j->nc == 4) {
                    if (j->transform == 0) { r = v[0]; g = v[1]; b = v[2]; }
                    if (j->adobe) { r = r * v[3] / 255; g = g * v[3] / 255; b = b * v[3] / 255; }
                    else { r = (255 - r) * (255 - v[3]) / 255; g = (255 - g) * (255 - v[3]) / 255; b = (255 - b) * (255 - v[3]) / 255; }
                }
            }
            q[0] = (uint8_t) r; q[1] = (uint8_t) g; q[2] = (uint8_t) b; q[3] = 255;
        }
    im->gray = j->nc == 1;
    im->orient = j->orient;
    ok = 1;
done:
    for (int i = 0; i < 4; i++) { free(j->c[i].coef); free(j->c[i].pix); }
    free(j);
    if (!ok) { free(im->p); im->p = NULL; }
    return ok;
}

/* JPEG を書く (4:4:4・決まったハフマン表) */
static const uint8_t std_lq[64] = {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22,
                                   29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87,
                                   103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
static const uint8_t std_cq[64] = {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99,
                                   99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                                   99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
static const uint8_t dcl_bits[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t dcc_bits[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
static const uint8_t dc_vals[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t acl_bits[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d};
static const uint8_t acl_vals[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1,
    0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26,
    0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56,
    0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85,
    0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
    0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6,
    0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9,
    0xfa};
static const uint8_t acc_bits[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77};
static const uint8_t acc_vals[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42,
    0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19,
    0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55,
    0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83,
    0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8,
    0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4,
    0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9,
    0xfa};
struct jenc_h { uint16_t code[256]; uint8_t len[256]; };
static void jeh_build(struct jenc_h *h, const uint8_t *bits, const uint8_t *vals) {
    memset(h, 0, sizeof(*h));
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        for (int i = 0; i < bits[l - 1]; i++) { h->code[vals[k]] = (uint16_t) code; h->len[vals[k]] = (uint8_t) l; code++; k++; }
        code <<= 1;
    }
}
struct jw { struct cfdata *o; uint32_t acc; int n; };
static void jw_bits(struct jw *w, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) {
        w->acc = w->acc << 1 | ((v >> i) & 1);
        if (++w->n == 8) {
            uint8_t b = (uint8_t) w->acc;
            cfdata_append(w->o, &b, 1);
            if (b == 0xff) { uint8_t z = 0; cfdata_append(w->o, &z, 1); }
            w->acc = 0;
            w->n = 0;
        }
    }
}
static int jcat(int v) { int a = v < 0 ? -v : v, s = 0; while (a) { s++; a >>= 1; } return s; }
static void jenc_block(struct jw *w, const double *blk, const uint8_t *q, const struct jenc_h *dc, const struct jenc_h *ac, int *pred) {
    double f[64], t[64];
    jcos_init();
    for (int u = 0; u < 8; u++)
        for (int y = 0; y < 8; y++) {
            double s = 0;
            for (int x = 0; x < 8; x++) s += jcos[x][u] * blk[y * 8 + x];
            t[y * 8 + u] = s;
        }
    for (int v = 0; v < 8; v++)
        for (int u = 0; u < 8; u++) {
            double s = 0;
            for (int y = 0; y < 8; y++) s += jcos[y][v] * t[y * 8 + u];
            f[v * 8 + u] = s;
        }
    int c[64];
    for (int k = 0; k < 64; k++) c[k] = (int) lrint(f[zz[k]] / q[zz[k]]);
    int diff = c[0] - *pred;
    *pred = c[0];
    int s = jcat(diff);
    jw_bits(w, dc->code[s], dc->len[s]);
    if (s) jw_bits(w, (uint32_t) (diff < 0 ? diff - 1 : diff) & ((1u << s) - 1), s);
    int run = 0;
    for (int k = 1; k < 64; k++) {
        if (!c[k]) { run++; continue; }
        while (run > 15) { jw_bits(w, ac->code[0xf0], ac->len[0xf0]); run -= 16; }
        s = jcat(c[k]);
        int sym = run << 4 | s;
        jw_bits(w, ac->code[sym], ac->len[sym]);
        jw_bits(w, (uint32_t) (c[k] < 0 ? c[k] - 1 : c[k]) & ((1u << s) - 1), s);
        run = 0;
    }
    if (run) jw_bits(w, ac->code[0], ac->len[0]);
}
static void jseg(struct cfdata *o, int m, const uint8_t *d, int n) {
    uint8_t h[4] = {0xff, (uint8_t) m, (uint8_t) ((n + 2) >> 8), (uint8_t) (n + 2)};
    cfdata_append(o, h, 4);
    cfdata_append(o, d, n);
}
static int jpeg_encode(const struct rgba *im, struct cfdata *o, double quality) {
    int ql = (int) lrint(quality * 100);
    if (ql < 1) ql = 1;
    if (ql > 100) ql = 100;
    int sc = ql < 50 ? 5000 / ql : 200 - ql * 2;
    uint8_t lq[64], cq[64];
    for (int i = 0; i < 64; i++) {
        int a = (std_lq[i] * sc + 50) / 100, b = (std_cq[i] * sc + 50) / 100;
        lq[i] = (uint8_t) (a < 1 ? 1 : a > 255 ? 255 : a);
        cq[i] = (uint8_t) (b < 1 ? 1 : b > 255 ? 255 : b);
    }
    int nc = im->gray ? 1 : 3;
    uint8_t soi[2] = {0xff, 0xd8};
    cfdata_append(o, soi, 2);
    static const uint8_t jfif[14] = {'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 72, 0, 72, 0, 0};
    jseg(o, 0xe0, jfif, 14);
    uint8_t dqt[130];
    dqt[0] = 0;
    for (int k = 0; k < 64; k++) dqt[1 + k] = lq[zz[k]];
    dqt[65] = 1;
    for (int k = 0; k < 64; k++) dqt[66 + k] = cq[zz[k]];
    jseg(o, 0xdb, dqt, nc == 1 ? 65 : 130);
    uint8_t sof[15] = {8, (uint8_t) (im->h >> 8), (uint8_t) im->h, (uint8_t) (im->w >> 8), (uint8_t) im->w, (uint8_t) nc, 1, 0x11, 0, 2, 0x11, 1, 3, 0x11, 1};
    jseg(o, 0xc0, sof, 6 + nc * 3);
    uint8_t dht[420];
    int dn = 0;
#define DHT(cls, bits, vals, nv) do { dht[dn++] = (uint8_t) (cls); memcpy(dht + dn, bits, 16); dn += 16; memcpy(dht + dn, vals, nv); dn += nv; } while (0)
    DHT(0x00, dcl_bits, dc_vals, 12);
    DHT(0x10, acl_bits, acl_vals, 162);
    if (nc == 3) { DHT(0x01, dcc_bits, dc_vals, 12); DHT(0x11, acc_bits, acc_vals, 162); }
#undef DHT
    jseg(o, 0xc4, dht, dn);
    uint8_t sos[10] = {(uint8_t) nc, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0};
    uint8_t sos1[6] = {1, 1, 0x00, 0, 63, 0};
    if (nc == 1) jseg(o, 0xda, sos1, 6);
    else jseg(o, 0xda, sos, 10);
    struct jenc_h hdl, hal, hdc, hac;
    jeh_build(&hdl, dcl_bits, dc_vals);
    jeh_build(&hal, acl_bits, acl_vals);
    jeh_build(&hdc, dcc_bits, dc_vals);
    jeh_build(&hac, acc_bits, acc_vals);
    struct jw w = {o, 0, 0};
    int pred[3] = {0, 0, 0};
    double blk[3][64];
    for (int by = 0; by < (im->h + 7) / 8; by++)
        for (int bx = 0; bx < (im->w + 7) / 8; bx++) {
            for (int y = 0; y < 8; y++)
                for (int x = 0; x < 8; x++) {
                    int sx = bx * 8 + x, sy = by * 8 + y;
                    if (sx >= im->w) sx = im->w - 1;
                    if (sy >= im->h) sy = im->h - 1;
                    const uint8_t *p = im->p + ((size_t) sy * (size_t) im->w + (size_t) sx) * 4;
                    /* 透明なところは白にする */
                    double a = p[3] / 255.0, r = p[0] * a + 255 * (1 - a), g = p[1] * a + 255 * (1 - a), b = p[2] * a + 255 * (1 - a);
                    blk[0][y * 8 + x] = 0.299 * r + 0.587 * g + 0.114 * b - 128;
                    blk[1][y * 8 + x] = -0.168736 * r - 0.331264 * g + 0.5 * b;
                    blk[2][y * 8 + x] = 0.5 * r - 0.418688 * g - 0.081312 * b;
                }
            jenc_block(&w, blk[0], lq, &hdl, &hal, &pred[0]);
            if (nc == 3) {
                jenc_block(&w, blk[1], cq, &hdc, &hac, &pred[1]);
                jenc_block(&w, blk[2], cq, &hdc, &hac, &pred[2]);
            }
        }
    if (w.n) jw_bits(&w, 0x7f, 8 - w.n);
    uint8_t eoi[2] = {0xff, 0xd9};
    cfdata_append(o, eoi, 2);
    return 1;
}

/* ---------------------------------------------------------------- GIF */

struct gif_info { int frames; int delay; int loop; };
/* index 番目のこまを、前のこまに重ねた形で作る (index < 0 なら数えるだけ) */
static int gif_decode(const uint8_t *d, size_t n, int index, struct rgba *im, struct gif_info *gi) {
    if (n < 13 || memcmp(d, "GIF8", 4)) return 0;
    int W = d[6] | d[7] << 8, H = d[8] | d[9] << 8, gf = d[10];
    if (!W || !H) return 0;
    size_t p = 13;
    uint8_t gpal[768];
    int gn = 0;
    memset(gpal, 0, sizeof(gpal));
    if (gf & 0x80) {
        gn = 2 << (gf & 7);
        if (p + (size_t) gn * 3 > n) return 0;
        memcpy(gpal, d + p, (size_t) gn * 3);
        p += (size_t) gn * 3;
    }
    uint8_t *canvas = NULL, *save = NULL;
    if (index >= 0) {
        canvas = calloc((size_t) W * (size_t) H, 4);
        save = malloc((size_t) W * (size_t) H * 4);
    }
    int frame = 0, disp = 0, trans = -1, delay = 0, done = 0, pdisp = 0, loop = 1;
    int px = 0, py = 0, pw = 0, ph = 0;
    uint16_t *prefix = malloc(sizeof(uint16_t) * 4096);
    uint8_t *suffix = malloc(4096), *stack = malloc(4097), *idx = NULL;
    while (p < n && !done) {
        int b = d[p++];
        if (b == 0x3b) break;
        if (b == 0x21) {
            if (p >= n) break;
            int lab = d[p++];
            if (lab == 0xf9 && p + 5 < n && d[p] == 4) {
                disp = (d[p + 1] >> 2) & 7;
                delay = d[p + 2] | d[p + 3] << 8;
                trans = (d[p + 1] & 1) ? d[p + 4] : -1;
            }
            if (lab == 0xff && p + 14 < n && !memcmp(d + p + 1, "NETSCAPE2.0", 11) && d[p + 12] == 3) loop = d[p + 14] | d[p + 15] << 8;
            while (p < n && d[p]) p += (size_t) d[p] + 1;
            p++;
            continue;
        }
        if (b != 0x2c || p + 9 > n) break;
        int fx = d[p] | d[p + 1] << 8, fy = d[p + 2] | d[p + 3] << 8, fw = d[p + 4] | d[p + 5] << 8, fh = d[p + 6] | d[p + 7] << 8, lf = d[p + 8];
        p += 9;
        uint8_t lpal[768];
        const uint8_t *pal = gpal;
        if (lf & 0x80) {
            int ln = 2 << (lf & 7);
            if (p + (size_t) ln * 3 > n) break;
            memcpy(lpal, d + p, (size_t) ln * 3);
            p += (size_t) ln * 3;
            pal = lpal;
        }
        if (p >= n) break;
        int mcs = d[p++];
        /* LZW のデータを集める */
        size_t ds = p, tot = 0;
        while (ds < n && d[ds]) { tot += d[ds]; ds += (size_t) d[ds] + 1; }
        int want = index >= 0 && frame <= index;
        if (want && fw > 0 && fh > 0 && mcs >= 2 && mcs <= 11) {
            uint8_t *buf = malloc(tot + 4);
            size_t k = 0;
            for (size_t q = p; q < n && d[q]; q += (size_t) d[q] + 1) {
                size_t l = d[q];
                if (q + 1 + l > n) l = n - q - 1;
                memcpy(buf + k, d + q + 1, l);
                k += l;
            }
            memset(buf + k, 0, 4);
            free(idx);
            idx = calloc((size_t) fw * (size_t) fh, 1);
            int clear = 1 << mcs, eoi = clear + 1, next = clear + 2, csz = mcs + 1, old = -1, first = 0;
            size_t bitpos = 0, outp = 0, maxo = (size_t) fw * (size_t) fh;
            for (int i = 0; i < clear; i++) { prefix[i] = 0xffff; suffix[i] = (uint8_t) i; }
            while (outp < maxo && bitpos + (size_t) csz <= k * 8) {
                int code = 0;
                for (int i = 0; i < csz; i++) code |= ((buf[(bitpos + (size_t) i) >> 3] >> ((bitpos + (size_t) i) & 7)) & 1) << i;
                bitpos += (size_t) csz;
                if (code == clear) { next = clear + 2; csz = mcs + 1; old = -1; continue; }
                if (code == eoi) break;
                int in = code, sp = 0;
                if (old < 0) {
                    if (code >= clear) break;
                    idx[outp++] = (uint8_t) code;
                    old = code;
                    first = code;
                    continue;
                }
                if (code >= next) { stack[sp++] = (uint8_t) first; code = old; }
                while (code >= clear && sp < 4096) { stack[sp++] = suffix[code]; code = prefix[code]; }
                first = code;
                stack[sp++] = (uint8_t) code;
                while (sp > 0 && outp < maxo) idx[outp++] = stack[--sp];
                if (next < 4096) { prefix[next] = (uint16_t) old; suffix[next] = (uint8_t) first; next++; }
                if (next >= (1 << csz) && csz < 12) csz++;
                old = in;
            }
            free(buf);
            /* 前のこまの片付け */
            if (frame > 0) {
                if (pdisp == 2) {
                    for (int y = py; y < py + ph && y < H; y++)
                        for (int x = px; x < px + pw && x < W; x++) memset(canvas + ((size_t) y * (size_t) W + (size_t) x) * 4, 0, 4);
                } else if (pdisp == 3) {
                    memcpy(canvas, save, (size_t) W * (size_t) H * 4);
                }
            }
            if (disp == 3) memcpy(save, canvas, (size_t) W * (size_t) H * 4);
            int inter = lf & 0x40;
            for (int r = 0; r < fh; r++) {
                int y;
                if (inter) {
                    int g1 = (fh + 7) / 8, g2 = (fh + 3) / 8, g3 = (fh + 1) / 4;
                    if (r < g1) y = r * 8;
                    else if (r < g1 + g2) y = (r - g1) * 8 + 4;
                    else if (r < g1 + g2 + g3) y = (r - g1 - g2) * 4 + 2;
                    else y = (r - g1 - g2 - g3) * 2 + 1;
                } else y = r;
                int cy = fy + y;
                if (cy >= H) continue;
                for (int x = 0; x < fw; x++) {
                    int cx = fx + x;
                    if (cx >= W) continue;
                    int c = idx[(size_t) r * (size_t) fw + (size_t) x];
                    if (c == trans) continue;
                    uint8_t *q = canvas + ((size_t) cy * (size_t) W + (size_t) cx) * 4;
                    q[0] = pal[c * 3]; q[1] = pal[c * 3 + 1]; q[2] = pal[c * 3 + 2]; q[3] = 255;
                }
            }
            if (frame == index) {
                im->w = W; im->h = H; im->p = canvas; canvas = NULL;
                im->alpha = 1;
                im->delay = delay;
                done = 1;
            }
        }
        if (gi && frame == 0) gi->delay = delay;
        pdisp = disp; px = fx; py = fy; pw = fw; ph = fh;
        disp = 0; trans = -1;
        frame++;
        p = ds + 1;
    }
    free(prefix); free(suffix); free(stack); free(idx); free(canvas); free(save);
    if (gi) { gi->frames = frame; gi->loop = loop; }
    return index < 0 ? frame > 0 : done;
}
/* GIF を書く: 色は決まった 252 色 (赤 6・緑 7・青 6) と透明 */
static int gif_pal_index(const uint8_t *p) {
    if (p[3] < 128) return 252;
    int r = (p[0] * 5 + 127) / 255, g = (p[1] * 6 + 127) / 255, b = (p[2] * 5 + 127) / 255;
    return r * 42 + g * 6 + b;
}
struct lzw_out { struct cfdata *o; uint8_t blk[256]; int bn; uint32_t acc; int an; };
static void lzw_byte(struct lzw_out *w, uint8_t b) {
    w->blk[1 + w->bn++] = b;
    if (w->bn == 255) { w->blk[0] = 255; cfdata_append(w->o, w->blk, 256); w->bn = 0; }
}
static void lzw_code(struct lzw_out *w, int code, int size) {
    w->acc |= (uint32_t) code << w->an;
    w->an += size;
    while (w->an >= 8) { lzw_byte(w, (uint8_t) w->acc); w->acc >>= 8; w->an -= 8; }
}
static void gif_frame(struct cfdata *o, const struct rgba *im, int delay) {
    uint8_t gce[8] = {0x21, 0xf9, 4, (uint8_t) (im->alpha ? 0x09 : 0x08), (uint8_t) delay, (uint8_t) (delay >> 8), 252, 0};
    cfdata_append(o, gce, 8);
    uint8_t desc[10] = {0x2c, 0, 0, 0, 0, (uint8_t) im->w, (uint8_t) (im->w >> 8), (uint8_t) im->h, (uint8_t) (im->h >> 8), 0};
    cfdata_append(o, desc, 10);
    uint8_t mcs = 8;
    cfdata_append(o, &mcs, 1);
    struct lzw_out w = {o, {0}, 0, 0, 0};
    /* 簡単な LZW: 表を作りながら、いっぱいになったら初めからにする */
    int clear = 256, eoi = 257, next = 258, size = 9;
    int16_t *tab = malloc(sizeof(int16_t) * 4096 * 256);
    memset(tab, 0xff, sizeof(int16_t) * 4096 * 256);
    lzw_code(&w, clear, size);
    size_t np = (size_t) im->w * (size_t) im->h;
    int cur = -1;
    for (size_t i = 0; i < np; i++) {
        int c = gif_pal_index(im->p + i * 4);
        if (cur < 0) { cur = c; continue; }
        int nx = tab[(size_t) cur * 256 + (size_t) c];
        if (nx >= 0) { cur = nx; continue; }
        lzw_code(&w, cur, size);
        if (next < 4096) {
            tab[(size_t) cur * 256 + (size_t) c] = (int16_t) next;
            if (next == (1 << size) && size < 12) size++;
            next++;
        } else {
            lzw_code(&w, clear, size);
            memset(tab, 0xff, sizeof(int16_t) * 4096 * 256);
            next = 258;
            size = 9;
        }
        cur = c;
    }
    if (cur >= 0) lzw_code(&w, cur, size);
    lzw_code(&w, eoi, size);
    if (w.an) lzw_byte(&w, (uint8_t) w.acc);
    if (w.bn) { w.blk[0] = (uint8_t) w.bn; cfdata_append(o, w.blk, (long) w.bn + 1); }
    uint8_t z = 0;
    cfdata_append(o, &z, 1);
    free(tab);
}
static void gif_header(struct cfdata *o, int w, int h, int loop, int anim) {
    uint8_t hd[13] = {'G', 'I', 'F', '8', '9', 'a', (uint8_t) w, (uint8_t) (w >> 8), (uint8_t) h, (uint8_t) (h >> 8), 0xf7, 0, 0};
    cfdata_append(o, hd, 13);
    uint8_t pal[768];
    memset(pal, 0, sizeof(pal));
    for (int i = 0; i < 252; i++) {
        pal[i * 3] = (uint8_t) (i / 42 * 51);
        pal[i * 3 + 1] = (uint8_t) ((i / 6) % 7 * 255 / 6);
        pal[i * 3 + 2] = (uint8_t) (i % 6 * 51);
    }
    cfdata_append(o, pal, 768);
    if (anim) {
        uint8_t ns[19] = {0x21, 0xff, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1, (uint8_t) loop, (uint8_t) (loop >> 8), 0};
        cfdata_append(o, ns, 19);
    }
}

/* ---------------------------------------------------------------- BMP */

static uint32_t rd32le(const uint8_t *p) { return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24; }
static int bmp_decode(const uint8_t *d, size_t n, struct rgba *im) {
    if (n < 54 || d[0] != 'B' || d[1] != 'M') return 0;
    uint32_t off = rd32le(d + 10), hs = rd32le(d + 14);
    if (hs < 40 || 14 + hs > n) return 0;
    int w = (int32_t) rd32le(d + 18), h = (int32_t) rd32le(d + 22), bpp = d[28] | d[29] << 8;
    uint32_t comp = rd32le(d + 30), ncol = rd32le(d + 46);
    int top = h < 0;
    if (top) h = -h;
    if (comp != 0 && comp != 3) return 0;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return 0;
    if (!rgba_alloc(im, w, h)) return 0;
    const uint8_t *pal = d + 14 + hs;
    if (!ncol && bpp <= 8) ncol = 1u << bpp;
    size_t rb = ((size_t) w * (size_t) bpp + 31) / 32 * 4;
    int any_a = 0;
    for (int y = 0; y < h; y++) {
        size_t ro = off + (size_t) (top ? y : h - 1 - y) * rb;
        if (ro + rb > n) break;
        const uint8_t *r = d + ro;
        for (int x = 0; x < w; x++) {
            uint8_t *q = im->p + ((size_t) y * (size_t) w + (size_t) x) * 4;
            if (bpp <= 8) {
                int i = bpp == 8 ? r[x] : bpp == 4 ? (r[x / 2] >> (x & 1 ? 0 : 4)) & 15 : (r[x / 8] >> (7 - x % 8)) & 1;
                if ((uint32_t) i < ncol && pal + i * 4 + 3 < d + n) { q[0] = pal[i * 4 + 2]; q[1] = pal[i * 4 + 1]; q[2] = pal[i * 4]; }
                q[3] = 255;
            } else if (bpp == 16) {
                int v = r[x * 2] | r[x * 2 + 1] << 8;
                q[0] = (uint8_t) ((v >> 10 & 31) * 255 / 31); q[1] = (uint8_t) ((v >> 5 & 31) * 255 / 31); q[2] = (uint8_t) ((v & 31) * 255 / 31);
                q[3] = 255;
            } else {
                const uint8_t *s = r + x * (bpp / 8);
                q[0] = s[2]; q[1] = s[1]; q[2] = s[0];
                q[3] = bpp == 32 ? s[3] : 255;
                if (bpp == 32 && s[3]) any_a = 1;
            }
        }
    }
    if (bpp == 32 && !any_a) for (size_t i = 0; i < (size_t) w * (size_t) h; i++) im->p[i * 4 + 3] = 255;
    im->alpha = bpp == 32 && any_a;
    return 1;
}
static void put32le(uint8_t *p, uint32_t v) { p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); p[2] = (uint8_t) (v >> 16); p[3] = (uint8_t) (v >> 24); }
static int bmp_encode(const struct rgba *im, struct cfdata *o) {
    int bpp = im->alpha ? 32 : 24;
    size_t rb = ((size_t) im->w * (size_t) bpp + 31) / 32 * 4, sz = rb * (size_t) im->h;
    uint8_t h[54];
    memset(h, 0, sizeof(h));
    h[0] = 'B'; h[1] = 'M';
    put32le(h + 2, (uint32_t) (54 + sz));
    put32le(h + 10, 54);
    put32le(h + 14, 40);
    put32le(h + 18, (uint32_t) im->w);
    put32le(h + 22, (uint32_t) im->h);
    h[26] = 1;
    h[28] = (uint8_t) bpp;
    put32le(h + 34, (uint32_t) sz);
    put32le(h + 38, 2835);
    put32le(h + 42, 2835);
    cfdata_append(o, h, 54);
    uint8_t *row = calloc(rb, 1);
    for (int y = im->h - 1; y >= 0; y--) {
        for (int x = 0; x < im->w; x++) {
            const uint8_t *s = im->p + ((size_t) y * (size_t) im->w + (size_t) x) * 4;
            uint8_t *q = row + (size_t) x * (size_t) (bpp / 8);
            q[0] = s[2]; q[1] = s[1]; q[2] = s[0];
            if (bpp == 32) q[3] = s[3];
        }
        cfdata_append(o, row, (long) rb);
    }
    free(row);
    return 1;
}

/* ---------------------------------------------------------------- TIFF */

struct tiffr { const uint8_t *d; size_t n; int le; };
static uint32_t t16(const struct tiffr *t, size_t o) { return o + 2 <= t->n ? (t->le ? (uint32_t) (t->d[o] | t->d[o + 1] << 8) : (uint32_t) (t->d[o] << 8 | t->d[o + 1])) : 0; }
static uint32_t t32(const struct tiffr *t, size_t o) { return o + 4 <= t->n ? (t->le ? rd32le(t->d + o) : be32(t->d + o)) : 0; }
/* 項目の値 (i 番目)。値は項目の中か、別の場所にある */
static uint32_t tval(const struct tiffr *t, size_t e, uint32_t i) {
    uint32_t ty = t16(t, e + 2), cnt = t32(t, e + 4);
    int sz = ty == 3 ? 2 : ty == 4 ? 4 : 1;
    if (i >= cnt) return 0;
    size_t base = (size_t) cnt * (size_t) sz <= 4 ? e + 8 : t32(t, e + 8);
    if (sz == 2) return t16(t, base + i * 2);
    if (sz == 4) return t32(t, base + i * 4);
    return base + i < t->n ? t->d[base + i] : 0;
}
static size_t lzw_tiff(const uint8_t *s, size_t sn, uint8_t *o, size_t on) {
    /* TIFF の LZW (上の桁から読む) */
    static uint8_t *str[4096];
    static uint16_t len[4096];
    uint8_t *pool = malloc(1 << 22);
    size_t pp = 0, op = 0, bp = 0;
    int next = 258, csz = 9, old = -1;
    for (int i = 0; i < 256; i++) { pool[i] = (uint8_t) i; str[i] = pool + i; len[i] = 1; }
    pp = 256;
    while (bp + (size_t) csz <= sn * 8 && op < on) {
        int code = 0;
        for (int i = 0; i < csz; i++) code = code << 1 | ((s[(bp + (size_t) i) >> 3] >> (7 - ((bp + (size_t) i) & 7))) & 1);
        bp += (size_t) csz;
        if (code == 256) { next = 258; csz = 9; old = -1; pp = 256; continue; }
        if (code == 257) break;
        const uint8_t *src;
        int sl;
        uint8_t tmp[4097];
        if (code < next && (code < 256 || code > 257)) {
            src = str[code]; sl = len[code];
            if (old >= 0 && next < 4096 && pp + (size_t) len[old] + 1 < (1 << 22)) {
                memcpy(pool + pp, str[old], len[old]);
                pool[pp + len[old]] = src[0];
                str[next] = pool + pp; len[next] = (uint16_t) (len[old] + 1);
                pp += (size_t) len[old] + 1;
                next++;
            }
        } else if (old >= 0) {
            sl = len[old] + 1;
            if (sl > 4096) break;
            memcpy(tmp, str[old], len[old]);
            tmp[len[old]] = str[old][0];
            src = tmp;
            if (next < 4096 && pp + (size_t) sl < (1 << 22)) {
                memcpy(pool + pp, tmp, (size_t) sl);
                str[next] = pool + pp; len[next] = (uint16_t) sl;
                pp += (size_t) sl;
                next++;
            }
        } else break;
        for (int i = 0; i < sl && op < on; i++) o[op++] = src[i];
        old = code;
        if (next + 1 >= (1 << csz) && csz < 12) csz++;
    }
    free(pool);
    return op;
}
static int tiff_decode(const uint8_t *d, size_t n, struct rgba *im) {
    if (n < 8) return 0;
    struct tiffr t = {d, n, d[0] == 'I'};
    if (t16(&t, 2) != 42) return 0;
    size_t ifd = t32(&t, 4);
    uint32_t cnt = t16(&t, ifd);
    uint32_t w = 0, h = 0, bps = 1, comp = 1, photo = 1, spp = 1, rps = 0xffffffff, pred = 1, planar = 1, extra = 0;
    size_t so = 0, sbc = 0, cmap = 0;
    uint32_t nstrip = 0;
    for (uint32_t i = 0; i < cnt && i < 512; i++) {
        size_t e = ifd + 2 + i * 12;
        uint32_t tag = t16(&t, e);
        switch (tag) {
            case 256: w = tval(&t, e, 0); break;
            case 257: h = tval(&t, e, 0); break;
            case 258: bps = tval(&t, e, 0); break;
            case 259: comp = tval(&t, e, 0); break;
            case 262: photo = tval(&t, e, 0); break;
            case 273: so = e; nstrip = t32(&t, e + 4); break;
            case 277: spp = tval(&t, e, 0); break;
            case 278: rps = tval(&t, e, 0); break;
            case 279: sbc = e; break;
            case 284: planar = tval(&t, e, 0); break;
            case 317: pred = tval(&t, e, 0); break;
            case 320: cmap = e; break;
            case 338: extra = tval(&t, e, 0); break;
        }
    }
    if (!w || !h || !so || !sbc || planar != 1 || (bps != 8 && bps != 1) || (comp != 1 && comp != 5 && comp != 32773) || spp < 1 || spp > 4) return 0;
    if (!rgba_alloc(im, (int) w, (int) h)) return 0;
    size_t rb = ((size_t) w * spp * bps + 7) / 8, need = rb * h;
    uint8_t *buf = calloc(need + 1, 1);
    size_t got = 0;
    for (uint32_t s = 0; s < nstrip && got < need; s++) {
        size_t o = tval(&t, so, s), l = tval(&t, sbc, s);
        if (o >= n) break;
        if (o + l > n) l = n - o;
        size_t sl = rps == 0xffffffff ? need - got : rb * rps;
        if (sl > need - got) sl = need - got;
        if (comp == 1) { memcpy(buf + got, d + o, l < sl ? l : sl); }
        else if (comp == 5) lzw_tiff(d + o, l, buf + got, sl);
        else {
            size_t ip = 0, op = 0;
            while (ip < l && op < sl) {
                int8_t c = (int8_t) d[o + ip++];
                if (c >= 0) { for (int k = 0; k <= c && ip < l && op < sl; k++) buf[got + op++] = d[o + ip++]; }
                else if (c != -128) { uint8_t v = ip < l ? d[o + ip++] : 0; for (int k = 0; k < 1 - c && op < sl; k++) buf[got + op++] = v; }
            }
        }
        got += sl;
    }
    if (pred == 2 && bps == 8)
        for (uint32_t y = 0; y < h; y++)
            for (size_t x = spp; x < rb; x++) buf[y * rb + x] = (uint8_t) (buf[y * rb + x] + buf[y * rb + x - spp]);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            uint8_t *q = im->p + ((size_t) y * w + x) * 4;
            const uint8_t *s = buf + y * rb + (size_t) x * spp;
            if (bps == 1) {
                int b = (buf[y * rb + x / 8] >> (7 - x % 8)) & 1;
                q[0] = q[1] = q[2] = (uint8_t) ((photo == 0) ^ b ? 255 : 0);
                q[3] = 255;
                continue;
            }
            if (photo == 3 && cmap) {
                uint32_t cn = 1u << bps;
                q[0] = (uint8_t) (tval(&t, cmap, s[0]) >> 8); q[1] = (uint8_t) (tval(&t, cmap, cn + s[0]) >> 8); q[2] = (uint8_t) (tval(&t, cmap, 2 * cn + s[0]) >> 8);
                q[3] = 255;
            } else if (spp >= 3) {
                q[0] = s[0]; q[1] = s[1]; q[2] = s[2]; q[3] = spp == 4 ? s[3] : 255;
                if (spp == 4 && extra == 1 && s[3]) for (int k = 0; k < 3; k++) { int v = s[k] * 255 / s[3]; q[k] = (uint8_t) (v > 255 ? 255 : v); }
            } else {
                uint8_t g = photo == 0 ? (uint8_t) (255 - s[0]) : s[0];
                q[0] = q[1] = q[2] = g;
                q[3] = spp == 2 ? s[1] : 255;
            }
        }
    im->alpha = spp == 4 || spp == 2;
    im->gray = spp <= 2 && photo != 3;
    free(buf);
    return 1;
}
static int tiff_encode(const struct rgba *im, struct cfdata *o) {
    int spp = im->alpha ? 4 : 3;
    size_t sz = (size_t) im->w * (size_t) im->h * (size_t) spp;
    int ntag = im->alpha ? 13 : 12;
    uint32_t ifd = 8, bpsoff = ifd + 2 + (uint32_t) ntag * 12 + 4, resoff = bpsoff + 8, data = resoff + 16;
    uint8_t *b = calloc(data, 1);
    b[0] = 'I'; b[1] = 'I'; b[2] = 42;
    put32le(b + 4, ifd);
    b[ifd] = (uint8_t) ntag;
    int k = 0;
#define TAG(tg, ty, cnt, val) do { uint8_t *e = b + ifd + 2 + k * 12; e[0] = (uint8_t) (tg); e[1] = (uint8_t) ((tg) >> 8); e[2] = (uint8_t) (ty); \
        put32le(e + 4, cnt); if ((ty) == 3 && (cnt) == 1) { e[8] = (uint8_t) (val); e[9] = (uint8_t) ((val) >> 8); } else put32le(e + 8, val); k++; } while (0)
    TAG(256, 4, 1, (uint32_t) im->w);
    TAG(257, 4, 1, (uint32_t) im->h);
    TAG(258, 3, (uint32_t) spp, bpsoff);
    TAG(259, 3, 1, 1);
    TAG(262, 3, 1, 2);
    TAG(273, 4, 1, data);
    TAG(277, 3, 1, (uint32_t) spp);
    TAG(278, 4, 1, (uint32_t) im->h);
    TAG(279, 4, 1, (uint32_t) sz);
    TAG(282, 5, 1, resoff);
    TAG(283, 5, 1, resoff + 8);
    TAG(284, 3, 1, 1);
    if (im->alpha) TAG(338, 3, 1, 2);
#undef TAG
    /* ResolutionUnit は無くてもよい (インチ) */
    for (int i = 0; i < spp; i++) b[bpsoff + i * 2] = 8;
    put32le(b + resoff, 72); put32le(b + resoff + 4, 1); put32le(b + resoff + 8, 72); put32le(b + resoff + 12, 1);
    cfdata_append(o, b, data);
    free(b);
    uint8_t *row = malloc((size_t) im->w * 4);
    for (int y = 0; y < im->h; y++) {
        for (int x = 0; x < im->w; x++) memcpy(row + (size_t) x * (size_t) spp, im->p + ((size_t) y * (size_t) im->w + (size_t) x) * 4, (size_t) spp);
        cfdata_append(o, row, (long) im->w * spp);
    }
    free(row);
    return 1;
}

/* ---------------------------------------------------------------- Android の画像の読み取り (あれば) */

static int android_decode(const uint8_t *d, size_t n, struct rgba *im) {
    static void *lib;
    static int tried;
    static int (*create)(const void *, size_t, void **);
    static const void *(*hinfo)(const void *);
    static int32_t (*gw)(const void *), (*gh)(const void *);
    static int (*setfmt)(void *, int32_t), (*unpre)(void *, int);
    static size_t (*stride)(void *);
    static int (*decode)(void *, void *, size_t, size_t);
    static void (*del)(void *);
    if (!tried) {
        tried = 1;
        lib = dlopen("libjnigraphics.so", RTLD_NOW);
        if (lib) {
            create = (int (*)(const void *, size_t, void **)) dlsym(lib, "AImageDecoder_createFromBuffer");
            hinfo = (const void *(*)(const void *)) dlsym(lib, "AImageDecoder_getHeaderInfo");
            gw = (int32_t (*)(const void *)) dlsym(lib, "AImageDecoderHeaderInfo_getWidth");
            gh = (int32_t (*)(const void *)) dlsym(lib, "AImageDecoderHeaderInfo_getHeight");
            setfmt = (int (*)(void *, int32_t)) dlsym(lib, "AImageDecoder_setAndroidBitmapFormat");
            unpre = (int (*)(void *, int)) dlsym(lib, "AImageDecoder_setUnpremultipliedRequired");
            stride = (size_t (*)(void *)) dlsym(lib, "AImageDecoder_getMinimumStride");
            decode = (int (*)(void *, void *, size_t, size_t)) dlsym(lib, "AImageDecoder_decodeImage");
            del = (void (*)(void *)) dlsym(lib, "AImageDecoder_delete");
        }
    }
    if (!create || !hinfo || !gw || !gh || !setfmt || !stride || !decode || !del) return 0;
    void *dec = NULL;
    if (create(d, n, &dec) != 0 || !dec) return 0;
    const void *hi = hinfo(dec);
    int w = gw(hi), h = gh(hi), ok = 0;
    setfmt(dec, 1);
    if (unpre) unpre(dec, 1);
    size_t st = stride(dec);
    if (st == (size_t) w * 4 && rgba_alloc(im, w, h)) {
        ok = decode(dec, im->p, st, st * (size_t) h) == 0;
        if (!ok) { free(im->p); im->p = NULL; }
        else {
            im->alpha = 0;
            for (size_t i = 0; i < (size_t) w * (size_t) h; i++) if (im->p[i * 4 + 3] != 255) { im->alpha = 1; break; }
        }
    }
    del(dec);
    return ok;
}

/* ---------------------------------------------------------------- 種類の名前 */

CSTR(uti_png, "public.png")
CSTR(uti_jpeg, "public.jpeg")
CSTR(uti_gif, "com.compuserve.gif")
CSTR(uti_bmp, "com.microsoft.bmp")
CSTR(uti_tiff, "public.tiff")
CSTR(uti_webp, "org.webmproject.webp")
CSTR(uti_heic, "public.heic")
CSTR(uti_heif, "public.heif")
CSTR(uti_ico, "com.microsoft.ico")
CSTR(uti_jp2, "public.jpeg-2000")
CSTR(uti_image, "public.image")
CSTR(uti_data, "public.data")
static const void *sniff(const uint8_t *d, size_t n) {
    if (n >= 8 && d[0] == 0x89 && !memcmp(d + 1, "PNG", 3)) return &uti_png;
    if (n >= 3 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff) return &uti_jpeg;
    if (n >= 6 && !memcmp(d, "GIF8", 4)) return &uti_gif;
    if (n >= 14 && d[0] == 'B' && d[1] == 'M') return &uti_bmp;
    if (n >= 8 && (!memcmp(d, "II*\0", 4) || !memcmp(d, "MM\0*", 4))) return &uti_tiff;
    if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) return &uti_webp;
    if (n >= 12 && !memcmp(d + 4, "ftyp", 4)) {
        if (!memcmp(d + 8, "heic", 4) || !memcmp(d + 8, "heix", 4)) return &uti_heic;
        if (!memcmp(d + 8, "mif1", 4) || !memcmp(d + 8, "msf1", 4) || !memcmp(d + 8, "avif", 4)) return &uti_heif;
    }
    if (n >= 4 && d[0] == 0 && d[1] == 0 && d[2] == 1 && d[3] == 0) return &uti_ico;
    return NULL;
}
static int decode_any(const uint8_t *d, size_t n, int index, struct rgba *im) {
    memset(im, 0, sizeof(*im));
    const void *t = sniff(d, n);
    if (t == &uti_gif) return gif_decode(d, n, index, im, NULL);
    if (index > 0) return 0;
    if (t == &uti_png && png_decode(d, n, im)) return 1;
    if (t == &uti_jpeg && jpeg_decode(d, n, im)) return 1;
    if (t == &uti_bmp && bmp_decode(d, n, im)) return 1;
    if (t == &uti_tiff && tiff_decode(d, n, im)) return 1;
    return android_decode(d, n, im);
}

/* RGBA → CGImage (透明があれば前もって掛けた形) */
static struct cgimage *image_of_rgba(struct rgba *im) {
    struct cgimage *i = cf_newt(sizeof(*i), image_fin, T_IMAGE);
    if (!i) { free(im->p); return NULL; }
    uint32_t info = im->alpha ? 1 : 5;
    pix_layout(&i->p, 3, 8, 32, info);
    i->p.w = (size_t) im->w;
    i->p.h = (size_t) im->h;
    i->p.bpr = (size_t) im->w * 4;
    if (im->alpha) {
        for (size_t k = 0; k < (size_t) im->w * (size_t) im->h; k++) {
            uint8_t *q = im->p + k * 4;
            for (int c = 0; c < 3; c++) q[c] = (uint8_t) ((q[c] * q[3] + 127) / 255);
        }
    } else {
        for (size_t k = 0; k < (size_t) im->w * (size_t) im->h; k++) im->p[k * 4 + 3] = 0xff;
    }
    i->p.data = im->p;
    im->p = NULL;
    i->cs = cs_new(3);
    i->info = info;
    return i;
}
/* CGImage → RGBA (掛けていない形) */
static int rgba_of_image(const struct cgimage *i, struct rgba *im) {
    memset(im, 0, sizeof(*im));
    if (!is_cf(i) || !rgba_alloc(im, (int) i->p.w, (int) i->p.h)) return 0;
    im->gray = i->p.bpp == 1;
    for (size_t y = 0; y < i->p.h; y++)
        for (size_t x = 0; x < i->p.w; x++) {
            double c[4];
            pix_read(&i->p, x, y, c);
            uint8_t *q = im->p + (y * i->p.w + x) * 4;
            for (int k = 0; k < 4; k++) q[k] = (uint8_t) lrint((c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k]) * 255);
            if (q[3] != 255) im->alpha = 1;
        }
    return 1;
}
/* 向き (EXIF の 1〜8) に合わせて回す */
static void rgba_orient(struct rgba *im, int o) {
    if (o <= 1 || o > 8) return;
    int w = im->w, h = im->h, sw = o >= 5;
    int nw = sw ? h : w, nh = sw ? w : h;
    uint8_t *n = malloc((size_t) w * (size_t) h * 4);
    for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++) {
            int sx, sy;
            switch (o) {
                case 2: sx = w - 1 - x; sy = y; break;
                case 3: sx = w - 1 - x; sy = h - 1 - y; break;
                case 4: sx = x; sy = h - 1 - y; break;
                case 5: sx = y; sy = x; break;
                case 6: sx = y; sy = h - 1 - x; break;
                case 7: sx = w - 1 - y; sy = h - 1 - x; break;
                default: sx = w - 1 - y; sy = x; break;
            }
            memcpy(n + ((size_t) y * (size_t) nw + (size_t) x) * 4, im->p + ((size_t) sy * (size_t) w + (size_t) sx) * 4, 4);
        }
    free(im->p);
    im->p = n;
    im->w = nw;
    im->h = nh;
}
/* 縮める (面積の平均) */
static void rgba_shrink(struct rgba *im, int maxs) {
    int m = im->w > im->h ? im->w : im->h;
    if (maxs <= 0 || m <= maxs) return;
    double s = (double) maxs / m;
    int nw = (int) lrint(im->w * s), nh = (int) lrint(im->h * s);
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    uint8_t *n = malloc((size_t) nw * (size_t) nh * 4);
    for (int y = 0; y < nh; y++)
        for (int x = 0; x < nw; x++) {
            int x0 = x * im->w / nw, x1 = (x + 1) * im->w / nw, y0 = y * im->h / nh, y1 = (y + 1) * im->h / nh;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            double acc[4] = {0, 0, 0, 0};
            int cnt = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    const uint8_t *p = im->p + ((size_t) yy * (size_t) im->w + (size_t) xx) * 4;
                    acc[0] += p[0] * p[3]; acc[1] += p[1] * p[3]; acc[2] += p[2] * p[3]; acc[3] += p[3];
                    cnt++;
                }
            uint8_t *q = n + ((size_t) y * (size_t) nw + (size_t) x) * 4;
            for (int k = 0; k < 3; k++) q[k] = acc[3] > 0 ? (uint8_t) lrint(acc[k] / acc[3]) : 0;
            q[3] = (uint8_t) lrint(acc[3] / cnt);
        }
    free(im->p);
    im->p = n;
    im->w = nw;
    im->h = nh;
}

/* ---------------------------------------------------------------- CGImageSource */

CSTR(o_cache, "kCGImageSourceShouldCache")
CSTR(o_cacheimm, "kCGImageSourceShouldCacheImmediately")
CSTR(o_float, "kCGImageSourceShouldAllowFloat")
CSTR(o_tifabsent, "kCGImageSourceCreateThumbnailFromImageIfAbsent")
CSTR(o_talways, "kCGImageSourceCreateThumbnailFromImageAlways")
CSTR(o_tmax, "kCGImageSourceThumbnailMaxPixelSize")
CSTR(o_ttrans, "kCGImageSourceCreateThumbnailWithTransform")
CSTR(o_hint, "kCGImageSourceTypeIdentifierHint")
CSTR(o_quality, "kCGImageDestinationLossyCompressionQuality")
CSTR(o_bg, "kCGImageDestinationBackgroundColor")
CSTR(p_w, "PixelWidth")
CSTR(p_h, "PixelHeight")
CSTR(p_depth, "Depth")
CSTR(p_orient, "Orientation")
CSTR(p_dpiw, "DPIWidth")
CSTR(p_dpih, "DPIHeight")
CSTR(p_model, "ColorModel")
CSTR(p_alpha, "HasAlpha")
CSTR(p_rgb, "RGB")
CSTR(p_gray, "Gray")
CSTR(p_fsize, "FileSize")
CSTR(p_float, "IsFloat")
CSTR(p_indexed, "IsIndexed")
CSTR(p_profile, "ProfileName")
CSTR(p_gifd, "{GIF}")
CSTR(p_pngd, "{PNG}")
CSTR(p_jfifd, "{JFIF}")
CSTR(p_exifd, "{Exif}")
CSTR(p_tiffd, "{TIFF}")
CSTR(p_delay, "DelayTime")
CSTR(p_udelay, "UnclampedDelayTime")
CSTR(p_loop, "LoopCount")
CSTR(p_hasgmap, "HasGlobalColorMap")

struct isrc { struct cfhdr h; struct cfdata *data; const void *uti; int count, loop; int final; };
static void isrc_fin(void *p) { sh_CFRelease(((struct isrc *) p)->data); }
static int is_isrc(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_ISRC; }
static void isrc_scan(struct isrc *s) {
    s->uti = sniff(s->data->bytes, (size_t) s->data->len);
    s->count = s->uti ? 1 : 0;
    if (s->uti == &uti_gif) {
        struct gif_info gi = {0, 0, 1};
        gif_decode(s->data->bytes, (size_t) s->data->len, -1, NULL, &gi);
        s->count = gi.frames;
        s->loop = gi.loop;
    }
}
static struct isrc *isrc_new(struct cfdata *d) {
    struct isrc *s = cf_newt(sizeof(*s), isrc_fin, T_ISRC);
    if (!s) { sh_CFRelease(d); return NULL; }
    s->data = d;
    s->final = 1;
    isrc_scan(s);
    return s;
}
static struct cfdata *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    struct cfdata *d = cfdata_make(NULL, 0);
    uint8_t buf[65536];
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) cfdata_append(d, buf, (long) r);
    fclose(f);
    return d;
}
static void *sh_CGImageSourceCreateWithURL(const struct cfurl *u, const void *opt) {
    (void) opt;
    if (!is_url(u)) return NULL;
    struct cfdata *d = read_file(u->path);
    return d ? isrc_new(d) : NULL;
}
static void *sh_CGImageSourceCreateWithData(const struct cfdata *d, const void *opt) {
    (void) opt;
    return is_data(d) ? isrc_new(cfdata_make(d->bytes, d->len)) : NULL;
}
static void *sh_CGImageSourceCreateWithDataProvider(const struct cgprov *p, const void *opt) {
    (void) opt;
    return is_cf(p) ? isrc_new(cfdata_make(p->data, (long) p->len)) : NULL;
}
static void *sh_CGImageSourceCreateIncremental(const void *opt) {
    (void) opt;
    struct isrc *s = isrc_new(cfdata_make(NULL, 0));
    if (s) s->final = 0;
    return s;
}
static void sh_CGImageSourceUpdateData(struct isrc *s, const struct cfdata *d, int final) {
    if (!is_isrc(s) || !is_data(d)) return;
    sh_CFRelease(s->data);
    s->data = cfdata_make(d->bytes, d->len);
    s->final = final;
    isrc_scan(s);
}
static size_t sh_CGImageSourceGetCount(const struct isrc *s) { return is_isrc(s) ? (size_t) s->count : 0; }
static const void *sh_CGImageSourceGetType(const struct isrc *s) { return is_isrc(s) ? s->uti : NULL; }
static int sh_CGImageSourceGetStatus(const struct isrc *s) {
    if (!is_isrc(s)) return -4;
    if (!s->final) return -1;
    return s->uti ? 0 : s->data->len ? -3 : -2;
}
static int sh_CGImageSourceGetStatusAtIndex(const struct isrc *s, size_t i) {
    int st = sh_CGImageSourceGetStatus(s);
    return st == 0 && i >= (size_t) s->count ? -4 : st;
}
static void *sh_CGImageSourceCreateImageAtIndex(const struct isrc *s, size_t i, const void *opt) {
    (void) opt;
    if (!is_isrc(s) || i >= (size_t) s->count) return NULL;
    struct rgba im;
    if (!decode_any(s->data->bytes, (size_t) s->data->len, (int) i, &im)) return NULL;
    return image_of_rgba(&im);
}
static void *sh_CGImageSourceCreateThumbnailAtIndex(const struct isrc *s, size_t i, const struct cfdict *opt) {
    if (!is_isrc(s) || i >= (size_t) s->count) return NULL;
    struct rgba im;
    if (!decode_any(s->data->bytes, (size_t) s->data->len, (int) i, &im)) return NULL;
    double mx = 0;
    num_get(dict_get(opt, &o_tmax), &mx, NULL);
    if (sh_CFBooleanGetValue(dict_get(opt, &o_ttrans))) rgba_orient(&im, im.orient);
    rgba_shrink(&im, (int) mx);
    return image_of_rgba(&im);
}
static void dict_num(struct cfdict *d, const void *k, double v) {
    void *n = sh_CFNumberCreate(NULL, 13, &v);
    dict_set(d, k, n);
    sh_CFRelease(n);
}
static void dict_int(struct cfdict *d, const void *k, long v) {
    void *n = sh_CFNumberCreate(NULL, 10, &v);
    dict_set(d, k, n);
    sh_CFRelease(n);
}
static void *sh_CGImageSourceCopyPropertiesAtIndex(const struct isrc *s, size_t i, const void *opt) {
    (void) opt;
    if (!is_isrc(s) || i >= (size_t) s->count) return NULL;
    struct rgba im;
    if (!decode_any(s->data->bytes, (size_t) s->data->len, (int) i, &im)) return NULL;
    struct cfdict *d = dict_new(1);
    dict_int(d, &p_w, im.w);
    dict_int(d, &p_h, im.h);
    dict_int(d, &p_depth, 8);
    dict_set(d, &p_model, im.gray ? (const void *) &p_gray : (const void *) &p_rgb);
    dict_set(d, &p_alpha, im.alpha ? &cf_true : &cf_false);
    dict_int(d, &p_dpiw, 72);
    dict_int(d, &p_dpih, 72);
    if (im.orient) dict_int(d, &p_orient, im.orient);
    if (s->uti == &uti_gif) {
        struct cfdict *g = dict_new(1);
        dict_num(g, &p_delay, im.delay < 2 ? 0.1 : im.delay / 100.0);
        dict_num(g, &p_udelay, im.delay / 100.0);
        dict_set(d, &p_gifd, g);
        sh_CFRelease(g);
    }
    free(im.p);
    return d;
}
static void *sh_CGImageSourceCopyProperties(const struct isrc *s, const void *opt) {
    (void) opt;
    if (!is_isrc(s)) return NULL;
    struct cfdict *d = dict_new(1);
    dict_int(d, &p_fsize, s->data->len);
    if (s->uti == &uti_gif) {
        struct cfdict *g = dict_new(1);
        dict_int(g, &p_loop, s->loop);
        dict_set(g, &p_hasgmap, &cf_true);
        dict_set(d, &p_gifd, g);
        sh_CFRelease(g);
    }
    return d;
}
static void *sh_CGImageSourceCopyTypeIdentifiers(void) {
    const void *v[] = {&uti_png, &uti_jpeg, &uti_gif, &uti_bmp, &uti_tiff, &uti_webp, &uti_heic, &uti_heif};
    return sh_CFArrayCreate(NULL, v, 8, kCFTypeArrayCallBacks_v);
}
static size_t sh_CGImageSourceGetPrimaryImageIndex(const struct isrc *s) { (void) s; return 0; }
static long tid_isrc(void) { return T_ISRC; }
static long tid_idst(void) { return T_IDST; }

/* ---------------------------------------------------------------- CGImageDestination */

struct idst { struct cfhdr h; char *path; struct cfdata *out; const void *uti; long count; struct cfarr *imgs; struct cfarr *props; int loop, done; };
static void idst_fin(void *p) {
    struct idst *d = p;
    free(d->path);
    sh_CFRelease(d->out);
    sh_CFRelease(d->imgs);
    sh_CFRelease(d->props);
}
static int is_idst(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_IDST; }
static const void *uti_write(const void *t) {
    const void *ok[] = {&uti_png, &uti_jpeg, &uti_gif, &uti_bmp, &uti_tiff};
    for (int i = 0; i < 5; i++) if (str_eq(t, ok[i])) return ok[i];
    return NULL;
}
static struct idst *idst_new(const void *type, long count) {
    const void *u = uti_write(type);
    if (!u) {
        fprintf(stderr, "machorun: CGImageDestination: この種類の画像は書けません: %s (書けるのは PNG・JPEG・GIF・BMP・TIFF)\n", str_c(type));
        return NULL;
    }
    struct idst *d = cf_newt(sizeof(*d), idst_fin, T_IDST);
    if (!d) return NULL;
    d->uti = u;
    d->count = count;
    d->imgs = arr_new(1);
    d->props = arr_new(1);
    d->loop = 0;
    return d;
}
static void *sh_CGImageDestinationCreateWithURL(const struct cfurl *u, const void *type, size_t count, const void *opt) {
    (void) opt;
    if (!is_url(u)) return NULL;
    struct idst *d = idst_new(type, (long) count);
    if (d) d->path = strdup(u->path);
    return d;
}
static void *sh_CGImageDestinationCreateWithData(struct cfdata *data, const void *type, size_t count, const void *opt) {
    (void) opt;
    if (!is_data(data)) return NULL;
    struct idst *d = idst_new(type, (long) count);
    if (d) d->out = cf_retain(data);
    return d;
}
static void sh_CGImageDestinationAddImage(struct idst *d, const struct cgimage *im, const void *props) {
    if (!is_idst(d) || !is_cf(im)) return;
    arr_push(d->imgs, im);
    arr_push(d->props, props ? props : (const void *) &cf_null);
}
static void sh_CGImageDestinationAddImageFromSource(struct idst *d, const struct isrc *s, size_t i, const void *props) {
    struct cgimage *im = sh_CGImageSourceCreateImageAtIndex(s, i, NULL);
    if (im) { sh_CGImageDestinationAddImage(d, im, props); sh_CFRelease(im); }
}
static void sh_CGImageDestinationSetProperties(struct idst *d, const void *props) {
    if (!is_idst(d)) return;
    int64_t lp = 0;
    if (num_get(dict_get(dict_get(props, &p_gifd), &p_loop), NULL, &lp)) d->loop = (int) lp;
}
static int sh_CGImageDestinationFinalize(struct idst *d) {
    if (!is_idst(d) || d->done || d->imgs->n == 0) return 0;
    d->done = 1;
    struct cfdata *o = cfdata_make(NULL, 0);
    int ok = 1;
    for (long i = 0; i < d->imgs->n && ok; i++) {
        const void *pr = d->props->v[i];
        struct rgba im;
        if (!rgba_of_image(d->imgs->v[i], &im)) { ok = 0; break; }
        if (d->uti == &uti_gif) {
            if (i == 0) gif_header(o, im.w, im.h, d->loop, d->imgs->n > 1);
            double dl = 0;
            num_get(dict_get(dict_get(pr, &p_gifd), &p_delay), &dl, NULL);
            gif_frame(o, &im, (int) lrint(dl * 100));
        } else if (i == 0) {
            double q = 0.85;
            num_get(dict_get(pr, &o_quality), &q, NULL);
            if (d->uti == &uti_png) ok = png_encode(&im, o);
            else if (d->uti == &uti_jpeg) ok = jpeg_encode(&im, o, q);
            else if (d->uti == &uti_bmp) ok = bmp_encode(&im, o);
            else ok = tiff_encode(&im, o);
        }
        free(im.p);
    }
    if (ok && d->uti == &uti_gif) { uint8_t t = 0x3b; cfdata_append(o, &t, 1); }
    if (ok) {
        if (d->out) {
            cfdata_append(d->out, o->bytes, o->len);
        } else {
            FILE *f = fopen(d->path, "wb");
            if (!f || fwrite(o->bytes, 1, (size_t) o->len, f) != (size_t) o->len) ok = 0;
            if (f && fclose(f) != 0) ok = 0;
        }
    }
    sh_CFRelease(o);
    return ok;
}
static void *sh_CGImageDestinationCopyTypeIdentifiers(void) {
    const void *v[] = {&uti_png, &uti_jpeg, &uti_gif, &uti_bmp, &uti_tiff};
    return sh_CFArrayCreate(NULL, v, 5, kCFTypeArrayCallBacks_v);
}

#define IMG_ENTRIES \
    S("_kUTTypePNG", &uti_png_p), S("_kUTTypeJPEG", &uti_jpeg_p), S("_kUTTypeGIF", &uti_gif_p), S("_kUTTypeBMP", &uti_bmp_p), \
    S("_kUTTypeTIFF", &uti_tiff_p), S("_kUTTypeJPEG2000", &uti_jp2_p), S("_kUTTypeImage", &uti_image_p), \
    S("_kUTTypeData", &uti_data_p), S("_kUTTypeICO", &uti_ico_p), \
    S("_kCGImageSourceShouldCache", &o_cache_p), S("_kCGImageSourceShouldCacheImmediately", &o_cacheimm_p), \
    S("_kCGImageSourceShouldAllowFloat", &o_float_p), S("_kCGImageSourceCreateThumbnailFromImageIfAbsent", &o_tifabsent_p), \
    S("_kCGImageSourceCreateThumbnailFromImageAlways", &o_talways_p), S("_kCGImageSourceThumbnailMaxPixelSize", &o_tmax_p), \
    S("_kCGImageSourceCreateThumbnailWithTransform", &o_ttrans_p), S("_kCGImageSourceTypeIdentifierHint", &o_hint_p), \
    S("_kCGImageDestinationLossyCompressionQuality", &o_quality_p), S("_kCGImageDestinationBackgroundColor", &o_bg_p), \
    S("_kCGImagePropertyPixelWidth", &p_w_p), S("_kCGImagePropertyPixelHeight", &p_h_p), S("_kCGImagePropertyDepth", &p_depth_p), \
    S("_kCGImagePropertyOrientation", &p_orient_p), S("_kCGImagePropertyDPIWidth", &p_dpiw_p), \
    S("_kCGImagePropertyDPIHeight", &p_dpih_p), S("_kCGImagePropertyColorModel", &p_model_p), \
    S("_kCGImagePropertyHasAlpha", &p_alpha_p), S("_kCGImagePropertyColorModelRGB", &p_rgb_p), \
    S("_kCGImagePropertyColorModelGray", &p_gray_p), S("_kCGImagePropertyFileSize", &p_fsize_p), \
    S("_kCGImagePropertyIsFloat", &p_float_p), S("_kCGImagePropertyIsIndexed", &p_indexed_p), \
    S("_kCGImagePropertyProfileName", &p_profile_p), S("_kCGImagePropertyGIFDictionary", &p_gifd_p), \
    S("_kCGImagePropertyPNGDictionary", &p_pngd_p), S("_kCGImagePropertyJFIFDictionary", &p_jfifd_p), \
    S("_kCGImagePropertyExifDictionary", &p_exifd_p), S("_kCGImagePropertyTIFFDictionary", &p_tiffd_p), \
    S("_kCGImagePropertyGIFDelayTime", &p_delay_p), S("_kCGImagePropertyGIFUnclampedDelayTime", &p_udelay_p), \
    S("_kCGImagePropertyGIFLoopCount", &p_loop_p), S("_kCGImagePropertyGIFHasGlobalColorMap", &p_hasgmap_p), \
    S("_kCGImagePropertyTIFFOrientation", &p_orient_p), \
    S("_CGImageSourceGetTypeID", tid_isrc), S("_CGImageDestinationGetTypeID", tid_idst), \
    S("_CGImageSourceCreateWithURL", sh_CGImageSourceCreateWithURL), S("_CGImageSourceCreateWithData", sh_CGImageSourceCreateWithData), \
    S("_CGImageSourceCreateWithDataProvider", sh_CGImageSourceCreateWithDataProvider), \
    S("_CGImageSourceCreateIncremental", sh_CGImageSourceCreateIncremental), \
    S("_CGImageSourceUpdateData", sh_CGImageSourceUpdateData), S("_CGImageSourceGetCount", sh_CGImageSourceGetCount), \
    S("_CGImageSourceGetType", sh_CGImageSourceGetType), S("_CGImageSourceGetStatus", sh_CGImageSourceGetStatus), \
    S("_CGImageSourceGetStatusAtIndex", sh_CGImageSourceGetStatusAtIndex), \
    S("_CGImageSourceCreateImageAtIndex", sh_CGImageSourceCreateImageAtIndex), \
    S("_CGImageSourceCreateThumbnailAtIndex", sh_CGImageSourceCreateThumbnailAtIndex), \
    S("_CGImageSourceCopyPropertiesAtIndex", sh_CGImageSourceCopyPropertiesAtIndex), \
    S("_CGImageSourceCopyProperties", sh_CGImageSourceCopyProperties), \
    S("_CGImageSourceCopyTypeIdentifiers", sh_CGImageSourceCopyTypeIdentifiers), \
    S("_CGImageSourceGetPrimaryImageIndex", sh_CGImageSourceGetPrimaryImageIndex), \
    S("_CGImageDestinationCreateWithURL", sh_CGImageDestinationCreateWithURL), \
    S("_CGImageDestinationCreateWithData", sh_CGImageDestinationCreateWithData), \
    S("_CGImageDestinationAddImage", sh_CGImageDestinationAddImage), \
    S("_CGImageDestinationAddImageFromSource", sh_CGImageDestinationAddImageFromSource), \
    S("_CGImageDestinationSetProperties", sh_CGImageDestinationSetProperties), \
    S("_CGImageDestinationFinalize", sh_CGImageDestinationFinalize), \
    S("_CGImageDestinationCopyTypeIdentifiers", sh_CGImageDestinationCopyTypeIdentifiers),
