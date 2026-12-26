/*
 * machorun の CGPath と CoreText の一部 (machorun_fw.c の中に入れて使う)。中身は自作。
 * - CGPath (道の物): 作る・足す・調べる・CGContextAddPath
 * - CoreText: CTFont (端末のフォントを名前で選ぶ。Mac の名前 (Helvetica・ヒラギノなど) は近いものにする)、
 *   CTLine・CTRun (1 行)、CTFramesetter・CTFrame (四角の中で折り返す。日本語の禁則も少し)、CTParagraphStyle、
 *   CTFontDescriptor、CTFontManager (フォントのファイルを足す)
 * - CGFont と、CGContext の文字の関数 (SetTextPosition・ShowGlyphs など)
 * 字の並べ替え (合字・アラビア文字など)・縦書き・色の絵文字は無い。
 */

/* ---------------------------------------------------------------- CGPath */

struct cgpath { struct cfhdr h; double *v; uint8_t *op; int nop, cop, nv, cv; double cx, cy, sx, sy; int cur; };
static void path_fin(void *p) { struct cgpath *q = p; free(q->v); free(q->op); }
static int is_path(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_PATH; }
static struct cgpath *path_new(void) { return cf_newt(sizeof(struct cgpath), path_fin, T_PATH); }
static CGPoint at_pt2(const CGAT *m, double x, double y) {
    CGPoint p = {x, y};
    if (m) { p.x = m->a * x + m->c * y + m->tx; p.y = m->b * x + m->d * y + m->ty; }
    return p;
}
static void path_op(struct cgpath *p, int op, const CGAT *m, const double *pts, int np) {
    if (!is_path(p) || p->h.rc <= 0) return;
    if (p->nop == p->cop) { p->cop = p->cop ? p->cop * 2 : 32; p->op = realloc(p->op, (size_t) p->cop); }
    if (p->nv + np * 2 > p->cv) { p->cv = (p->nv + np * 2) * 2 + 32; p->v = realloc(p->v, sizeof(double) * (size_t) p->cv); }
    p->op[p->nop++] = (uint8_t) op;
    for (int i = 0; i < np; i++) {
        CGPoint q = at_pt2(m, pts[i * 2], pts[i * 2 + 1]);
        p->v[p->nv++] = q.x;
        p->v[p->nv++] = q.y;
        p->cx = q.x; p->cy = q.y;
    }
    if (op == 0) { p->sx = p->cx; p->sy = p->cy; p->cur = 1; }
    if (op == 4) { p->cx = p->sx; p->cy = p->sy; }
}
static void *sh_CGPathCreateMutable(void) { return path_new(); }
static void *path_copy(const struct cgpath *s, const CGAT *m) {
    struct cgpath *p = path_new();
    if (!is_path(s)) return p;
    int k = 0;
    for (int i = 0; i < s->nop; i++) {
        int np = s->op[i] == 0 || s->op[i] == 1 ? 1 : s->op[i] == 2 ? 2 : s->op[i] == 3 ? 3 : 0;
        path_op(p, s->op[i], m, s->v + k, np);
        k += np * 2;
    }
    return p;
}
static void *sh_CGPathCreateCopy(const struct cgpath *s) { return path_copy(s, NULL); }
static void *sh_CGPathCreateMutableCopy(const struct cgpath *s) { return path_copy(s, NULL); }
static void *sh_CGPathCreateCopyByTransformingPath(const struct cgpath *s, const CGAT *m) { return path_copy(s, m); }
static void *sh_CGPathCreateMutableCopyByTransformingPath(const struct cgpath *s, const CGAT *m) { return path_copy(s, m); }
static void sh_CGPathMoveToPoint(struct cgpath *p, const CGAT *m, double x, double y) { double v[2] = {x, y}; path_op(p, 0, m, v, 1); }
static void sh_CGPathAddLineToPoint(struct cgpath *p, const CGAT *m, double x, double y) {
    double v[2] = {x, y};
    path_op(p, is_path(p) && p->cur ? 1 : 0, m, v, 1);
}
static void sh_CGPathAddQuadCurveToPoint(struct cgpath *p, const CGAT *m, double cx, double cy, double x, double y) {
    double v[4] = {cx, cy, x, y};
    if (is_path(p) && !p->cur) sh_CGPathMoveToPoint(p, m, cx, cy);
    path_op(p, 2, m, v, 2);
}
static void sh_CGPathAddCurveToPoint(struct cgpath *p, const CGAT *m, double ax, double ay, double bx, double by, double x, double y) {
    double v[6] = {ax, ay, bx, by, x, y};
    if (is_path(p) && !p->cur) sh_CGPathMoveToPoint(p, m, ax, ay);
    path_op(p, 3, m, v, 3);
}
static void sh_CGPathCloseSubpath(struct cgpath *p) { if (is_path(p) && p->cur) path_op(p, 4, NULL, NULL, 0); }
static void path_rect(struct cgpath *p, const CGAT *m, CGRect r) {
    sh_CGPathMoveToPoint(p, m, r.o.x, r.o.y);
    sh_CGPathAddLineToPoint(p, m, r.o.x + r.s.w, r.o.y);
    sh_CGPathAddLineToPoint(p, m, r.o.x + r.s.w, r.o.y + r.s.h);
    sh_CGPathAddLineToPoint(p, m, r.o.x, r.o.y + r.s.h);
    sh_CGPathCloseSubpath(p);
}
static void sh_CGPathAddRect(struct cgpath *p, const CGAT *m, CGRect r) { path_rect(p, m, r); }
static void sh_CGPathAddRects(struct cgpath *p, const CGAT *m, const CGRect *r, size_t n) { for (size_t i = 0; i < n; i++) path_rect(p, m, r[i]); }
static void sh_CGPathAddLines(struct cgpath *p, const CGAT *m, const CGPoint *pt, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (i == 0) sh_CGPathMoveToPoint(p, m, pt[i].x, pt[i].y);
        else sh_CGPathAddLineToPoint(p, m, pt[i].x, pt[i].y);
    }
}
/* 円の一部を 3 次曲線で (90 度ずつ) */
static void path_arc(struct cgpath *p, const CGAT *m, double x, double y, double r, double a0, double d, int move) {
    int n = (int) ceil(fabs(d) / (M_PI / 2) - 1e-9);
    if (n < 1) n = 1;
    double step = d / n, k = 4.0 / 3.0 * tan(step / 4);
    double sx = x + r * cos(a0), sy = y + r * sin(a0);
    if (move || !p->cur) sh_CGPathMoveToPoint(p, m, sx, sy);
    else sh_CGPathAddLineToPoint(p, m, sx, sy);
    for (int i = 0; i < n; i++) {
        double t0 = a0 + step * i, t1 = t0 + step;
        double c0 = cos(t0), s0 = sin(t0), c1 = cos(t1), s1 = sin(t1);
        sh_CGPathAddCurveToPoint(p, m, x + r * (c0 - k * s0), y + r * (s0 + k * c0), x + r * (c1 + k * s1), y + r * (s1 - k * c1),
                                 x + r * c1, y + r * s1);
    }
}
static void sh_CGPathAddArc(struct cgpath *p, const CGAT *m, double x, double y, double r, double a0, double a1, int cw) {
    if (!is_path(p)) return;
    double d = a1 - a0;
    if (cw) { while (d > 0) d -= 2 * M_PI; } else { while (d < 0) d += 2 * M_PI; }
    path_arc(p, m, x, y, r, a0, d, 0);
}
static void sh_CGPathAddRelativeArc(struct cgpath *p, const CGAT *m, double x, double y, double r, double a0, double d) {
    if (is_path(p)) path_arc(p, m, x, y, r, a0, d, 0);
}
static void sh_CGPathAddArcToPoint(struct cgpath *p, const CGAT *m, double x1, double y1, double x2, double y2, double r) {
    if (!is_path(p)) return;
    if (!p->cur) { sh_CGPathMoveToPoint(p, m, x1, y1); return; }
    /* 今の点は変換の後の場所なので、戻して考える */
    CGPoint c = {p->cx, p->cy};
    if (m) { CGAT inv = sh_ATInvert(*m); c = at_pt2(&inv, c.x, c.y); }
    double ux = c.x - x1, uy = c.y - y1, vx = x2 - x1, vy = y2 - y1, lu = hypot(ux, uy), lv = hypot(vx, vy);
    if (lu == 0 || lv == 0 || r <= 0) { sh_CGPathAddLineToPoint(p, m, x1, y1); return; }
    ux /= lu; uy /= lu; vx /= lv; vy /= lv;
    double cosv = ux * vx + uy * vy;
    if (fabs(cosv) > 0.999999) { sh_CGPathAddLineToPoint(p, m, x1, y1); return; }
    double th = acos(cosv), dist = r / tan(th / 2);
    double t1x = x1 + ux * dist, t1y = y1 + uy * dist, t2x = x1 + vx * dist, t2y = y1 + vy * dist;
    double bx = ux + vx, by = uy + vy, lb = hypot(bx, by), cd = r / sin(th / 2);
    double ccx = x1 + bx / lb * cd, ccy = y1 + by / lb * cd;
    double a0 = atan2(t1y - ccy, t1x - ccx), a1 = atan2(t2y - ccy, t2x - ccx), d = a1 - a0;
    while (d > M_PI) d -= 2 * M_PI;
    while (d < -M_PI) d += 2 * M_PI;
    path_arc(p, m, ccx, ccy, r, a0, d, 0);
}
static void sh_CGPathAddEllipseInRect(struct cgpath *p, const CGAT *m, CGRect r) {
    if (!is_path(p)) return;
    r = std_rect(r);
    double k = 0.5522847498, cx = r.o.x + r.s.w / 2, cy = r.o.y + r.s.h / 2, rx = r.s.w / 2, ry = r.s.h / 2;
    sh_CGPathMoveToPoint(p, m, cx + rx, cy);
    sh_CGPathAddCurveToPoint(p, m, cx + rx, cy + ry * k, cx + rx * k, cy + ry, cx, cy + ry);
    sh_CGPathAddCurveToPoint(p, m, cx - rx * k, cy + ry, cx - rx, cy + ry * k, cx - rx, cy);
    sh_CGPathAddCurveToPoint(p, m, cx - rx, cy - ry * k, cx - rx * k, cy - ry, cx, cy - ry);
    sh_CGPathAddCurveToPoint(p, m, cx + rx * k, cy - ry, cx + rx, cy - ry * k, cx + rx, cy);
    sh_CGPathCloseSubpath(p);
}
static void sh_CGPathAddRoundedRect(struct cgpath *p, const CGAT *m, CGRect r, double cw, double ch) {
    if (!is_path(p)) return;
    r = std_rect(r);
    if (cw <= 0 || ch <= 0) { path_rect(p, m, r); return; }
    if (cw > r.s.w / 2) cw = r.s.w / 2;
    if (ch > r.s.h / 2) ch = r.s.h / 2;
    double k = 0.5522847498, x0 = r.o.x, y0 = r.o.y, x1 = x0 + r.s.w, y1 = y0 + r.s.h;
    sh_CGPathMoveToPoint(p, m, x0 + cw, y0);
    sh_CGPathAddLineToPoint(p, m, x1 - cw, y0);
    sh_CGPathAddCurveToPoint(p, m, x1 - cw + cw * k, y0, x1, y0 + ch - ch * k, x1, y0 + ch);
    sh_CGPathAddLineToPoint(p, m, x1, y1 - ch);
    sh_CGPathAddCurveToPoint(p, m, x1, y1 - ch + ch * k, x1 - cw + cw * k, y1, x1 - cw, y1);
    sh_CGPathAddLineToPoint(p, m, x0 + cw, y1);
    sh_CGPathAddCurveToPoint(p, m, x0 + cw - cw * k, y1, x0, y1 - ch + ch * k, x0, y1 - ch);
    sh_CGPathAddLineToPoint(p, m, x0, y0 + ch);
    sh_CGPathAddCurveToPoint(p, m, x0, y0 + ch - ch * k, x0 + cw - cw * k, y0, x0 + cw, y0);
    sh_CGPathCloseSubpath(p);
}
static void sh_CGPathAddPath(struct cgpath *p, const CGAT *m, const struct cgpath *s) {
    if (!is_path(p) || !is_path(s)) return;
    struct cgpath *c = path_copy(s, m);
    int k = 0;
    for (int i = 0; i < c->nop; i++) {
        int np = c->op[i] == 0 || c->op[i] == 1 ? 1 : c->op[i] == 2 ? 2 : c->op[i] == 3 ? 3 : 0;
        path_op(p, c->op[i], NULL, c->v + k, np);
        k += np * 2;
    }
    sh_CFRelease(c);
}
static void *sh_CGPathCreateWithRect(CGRect r, const CGAT *m) { struct cgpath *p = path_new(); path_rect(p, m, r); return p; }
static void *sh_CGPathCreateWithEllipseInRect(CGRect r, const CGAT *m) { struct cgpath *p = path_new(); sh_CGPathAddEllipseInRect(p, m, r); return p; }
static void *sh_CGPathCreateWithRoundedRect(CGRect r, double cw, double ch, const CGAT *m) {
    struct cgpath *p = path_new();
    sh_CGPathAddRoundedRect(p, m, r, cw, ch);
    return p;
}
static int sh_CGPathIsEmpty(const struct cgpath *p) { return !is_path(p) || p->nop == 0; }
static CGRect path_bbox(const struct cgpath *p) {
    if (!is_path(p) || p->nv == 0) return rect_null;
    double x0 = DBL_MAX, y0 = DBL_MAX, x1 = -DBL_MAX, y1 = -DBL_MAX;
    for (int i = 0; i < p->nv; i += 2) {
        x0 = fmin(x0, p->v[i]); x1 = fmax(x1, p->v[i]);
        y0 = fmin(y0, p->v[i + 1]); y1 = fmax(y1, p->v[i + 1]);
    }
    CGRect r = {{x0, y0}, {x1 - x0, y1 - y0}};
    return r;
}
static CGRect sh_CGPathGetBoundingBox(const struct cgpath *p) { return path_bbox(p); }
static CGPoint sh_CGPathGetCurrentPoint(const struct cgpath *p) { CGPoint r = {0, 0}; if (is_path(p)) { r.x = p->cx; r.y = p->cy; } return r; }
static int sh_CGPathIsRect(const struct cgpath *p, CGRect *out) {
    if (!is_path(p) || p->nop < 4 || p->nop > 6) return 0;
    if (p->op[0] != 0) return 0;
    for (int i = 1; i < p->nop; i++) if (p->op[i] != 1 && p->op[i] != 4) return 0;
    CGRect b = path_bbox(p);
    for (int i = 0; i < p->nv; i += 2) {
        int onx = p->v[i] == b.o.x || p->v[i] == b.o.x + b.s.w, ony = p->v[i + 1] == b.o.y || p->v[i + 1] == b.o.y + b.s.h;
        if (!onx || !ony) return 0;
    }
    if (out) *out = b;
    return 1;
}
struct pelem { int type; CGPoint *pts; };
static void sh_CGPathApply(const struct cgpath *p, void *info, void (*fn)(void *, const struct pelem *)) {
    if (!is_path(p) || !fn) return;
    int k = 0;
    for (int i = 0; i < p->nop; i++) {
        int np = p->op[i] == 0 || p->op[i] == 1 ? 1 : p->op[i] == 2 ? 2 : p->op[i] == 3 ? 3 : 0;
        CGPoint pts[3];
        for (int j = 0; j < np; j++) { pts[j].x = p->v[k + j * 2]; pts[j].y = p->v[k + j * 2 + 1]; }
        struct pelem e = {p->op[i], pts};
        fn(info, &e);
        k += np * 2;
    }
}
static int sh_CGPathEqualToPath(const struct cgpath *a, const struct cgpath *b) {
    if (a == b) return 1;
    if (!is_path(a) || !is_path(b) || a->nop != b->nop || a->nv != b->nv) return 0;
    return !memcmp(a->op, b->op, (size_t) a->nop) && !memcmp(a->v, b->v, sizeof(double) * (size_t) a->nv);
}
/* 道を、今の CGContext の道に足す */
static void ctx_add_path(struct cgctx *c, const struct cgpath *p) {
    int k = 0;
    for (int i = 0; i < p->nop; i++) {
        const double *v = p->v + k;
        switch (p->op[i]) {
            case 0: move_to(c, v[0], v[1]); k += 2; break;
            case 1: line_to(c, v[0], v[1]); k += 2; break;
            case 2: sh_AddQuadCurveToPoint(c, v[0], v[1], v[2], v[3]); k += 4; break;
            case 3: sh_AddCurveToPoint(c, v[0], v[1], v[2], v[3], v[4], v[5]); k += 6; break;
            case 4: sh_ClosePath(c); break;
        }
    }
}
static void sh_CGContextAddPath(struct cgctx *c, const struct cgpath *p) { if (is_cf(c) && is_path(p)) ctx_add_path(c, p); }
static int sh_CGPathContainsPoint(const struct cgpath *p, const CGAT *m, CGPoint pt, int eo) {
    if (!is_path(p)) return 0;
    if (m) { CGAT inv = sh_ATInvert(*m); pt = at_pt2(&inv, pt.x, pt.y); }
    /* 線にしてから、横に伸ばした線と交わる数を数える */
    struct cgpath *q = path_copy(p, NULL);
    double *pts = NULL;
    int n = 0, cap = 0, w = 0, k = 0;
    double sx = 0, sy = 0, cx = 0, cy = 0;
#define ADDP(X, Y) do { if (n == cap) { cap = cap ? cap * 2 : 64; pts = realloc(pts, sizeof(double) * 2 * (size_t) cap); } pts[n * 2] = (X); pts[n * 2 + 1] = (Y); n++; } while (0)
    for (int i = 0; i <= q->nop; i++) {
        int op = i < q->nop ? q->op[i] : 0;
        if (op == 0 || op == 4) {
            for (int j = 0; j + 1 < n || (j < n && n > 1); j++) {
                int jn = (j + 1) % n;
                double y0 = pts[j * 2 + 1], y1 = pts[jn * 2 + 1];
                if ((y0 <= pt.y && y1 > pt.y) || (y1 <= pt.y && y0 > pt.y)) {
                    double x = pts[j * 2] + (pt.y - y0) * (pts[jn * 2] - pts[j * 2]) / (y1 - y0);
                    if (x > pt.x) w += y1 > y0 ? 1 : -1;
                }
                if (jn == 0) break;
            }
            n = 0;
        }
        if (i == q->nop) break;
        const double *v = q->v + k;
        if (op == 0) { cx = sx = v[0]; cy = sy = v[1]; ADDP(cx, cy); k += 2; }
        else if (op == 1) { cx = v[0]; cy = v[1]; ADDP(cx, cy); k += 2; }
        else if (op == 2 || op == 3) {
            for (int s = 1; s <= 16; s++) {
                double t = s / 16.0, u = 1 - t, x, y;
                if (op == 2) { x = u * u * cx + 2 * u * t * v[0] + t * t * v[2]; y = u * u * cy + 2 * u * t * v[1] + t * t * v[3]; }
                else {
                    x = u * u * u * cx + 3 * u * u * t * v[0] + 3 * u * t * t * v[2] + t * t * t * v[4];
                    y = u * u * u * cy + 3 * u * u * t * v[1] + 3 * u * t * t * v[3] + t * t * t * v[5];
                }
                ADDP(x, y);
            }
            cx = v[op == 2 ? 2 : 4]; cy = v[op == 2 ? 3 : 5];
            k += op == 2 ? 4 : 6;
        } else { cx = sx; cy = sy; }
    }
#undef ADDP
    free(pts);
    sh_CFRelease(q);
    return eo ? (w & 1) : w != 0;
}

/* ---------------------------------------------------------------- 文字を描く (共通) */

struct ctfont;
/* 形の番号の並びを描く。pos は文字の空間 (text matrix の前) の場所 */
static void draw_glyphs(struct cgctx *c, const struct font *f, double size, const CGAT *fm, int fb, int fi,
                        const uint16_t *g, const CGPoint *pos, long n, const double *col, double strokew) {
    if (!f || n <= 0) return;
    /* 今の道を取っておく */
    double *spt = c->pt; int snpt = c->npt, scpt = c->cpt;
    struct sub *ssb = c->sb; int snsb = c->nsb, scsb = c->csb;
    double scx = c->cx, scy = c->cy; int scur = c->cur;
    c->pt = NULL; c->npt = c->cpt = 0; c->sb = NULL; c->nsb = c->csb = 0; c->cur = 0;
    CGAT saved = c->g.ctm;
    double s = size / f->upem;
    CGAT base = at_concat(c->g.tm, saved);
    for (long i = 0; i < n; i++) {
        struct gout o;
        go_init(&o);
        glyph_outline(f, g[i], &o);
        CGAT gm = {s, 0, fi ? 0.2 * s : 0, s, 0, 0};
        if (fm) gm = at_concat(gm, *fm);
        gm.tx += pos[i].x;
        gm.ty += pos[i].y;
        c->g.ctm = at_concat(gm, base);
        int k = 0;
        for (int j = 0; j < o.nop; j++) {
            const double *v = o.v + k;
            switch (o.op[j]) {
                case 0: move_to(c, v[0], v[1]); k += 2; break;
                case 1: line_to(c, v[0], v[1]); k += 2; break;
                case 2: sh_AddQuadCurveToPoint(c, v[0], v[1], v[2], v[3]); k += 4; break;
                case 3: sh_AddCurveToPoint(c, v[0], v[1], v[2], v[3], v[4], v[5]); k += 6; break;
                case 4: sh_ClosePath(c); break;
            }
        }
        go_free(&o);
    }
    c->g.ctm = saved;
    double sf[4], ss[4], slw = c->g.lw;
    memcpy(sf, c->g.fill, sizeof(sf));
    memcpy(ss, c->g.stroke, sizeof(ss));
    if (col) memcpy(c->g.fill, col, sizeof(sf));
    int mode = c->g.tmode & 3, dm;
    if (strokew > 0) mode = 1;
    else if (strokew < 0) mode = 2;
    if (mode == 3) dm = -1;
    else if (mode == 1) dm = 2;
    else if (mode == 2) dm = 3;
    else dm = 0;
    if (strokew != 0) c->g.lw = fabs(strokew) * size / 100;
    if (fb && dm == 0) {
        /* 太字の代わり: 同じ色で縁も描く */
        memcpy(c->g.stroke, c->g.fill, sizeof(ss));
        c->g.lw = size * 0.035;
        dm = 3;
    }
    if (dm >= 0) draw_path(c, dm);
    memcpy(c->g.fill, sf, sizeof(sf));
    memcpy(c->g.stroke, ss, sizeof(ss));
    c->g.lw = slw;
    free(c->pt);
    free(c->sb);
    c->pt = spt; c->npt = snpt; c->cpt = scpt;
    c->sb = ssb; c->nsb = snsb; c->csb = scsb;
    c->cx = scx; c->cy = scy; c->cur = scur;
}
/* 形の外わく (フォントの単位) */
static CGRect glyph_box(const struct font *f, uint32_t g) {
    struct gout o;
    go_init(&o);
    glyph_outline(f, g, &o);
    CGRect r = rect_zero;
    if (o.nv) {
        double x0 = DBL_MAX, y0 = DBL_MAX, x1 = -DBL_MAX, y1 = -DBL_MAX;
        for (int i = 0; i < o.nv; i += 2) {
            x0 = fmin(x0, o.v[i]); x1 = fmax(x1, o.v[i]);
            y0 = fmin(y0, o.v[i + 1]); y1 = fmax(y1, o.v[i + 1]);
        }
        r.o.x = x0; r.o.y = y0; r.s.w = x1 - x0; r.s.h = y1 - y0;
    }
    go_free(&o);
    return r;
}

/* ---------------------------------------------------------------- CGFont と CGContext の文字 */

struct cgfont { struct cfhdr h; struct font *f; int own; };
static void cgfont_fin(void *p) { struct cgfont *g = p; if (g->own) font_close(g->f); }
static int is_cgfont(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_CGFONT; }
static void *cgfont_of(struct font *f, int own) {
    if (!f) return NULL;
    struct cgfont *g = cf_newt(sizeof(*g), cgfont_fin, T_CGFONT);
    if (g) { g->f = f; g->own = own; }
    return g;
}
static void *sh_CGFontCreateWithFontName(const void *name) { return cgfont_of(font_by_name(str_c(name), NULL, NULL), 0); }
static void *sh_CGFontCreateWithDataProvider(const struct cgprov *p) {
    if (!is_cf(p)) return NULL;
    return cgfont_of(font_from_mem(p->data, p->len), 1);
}
static int sh_CGFontGetUnitsPerEm(const struct cgfont *g) { return is_cgfont(g) ? g->f->upem : 1000; }
static size_t sh_CGFontGetNumberOfGlyphs(const struct cgfont *g) { return is_cgfont(g) ? (size_t) g->f->ng : 0; }
static int sh_CGFontGetAscent(const struct cgfont *g) { return is_cgfont(g) ? g->f->asc : 0; }
static int sh_CGFontGetDescent(const struct cgfont *g) { return is_cgfont(g) ? g->f->desc : 0; }
static int sh_CGFontGetLeading(const struct cgfont *g) { return is_cgfont(g) ? g->f->gap : 0; }
static int sh_CGFontGetCapHeight(const struct cgfont *g) { return is_cgfont(g) ? g->f->capH : 0; }
static int sh_CGFontGetXHeight(const struct cgfont *g) { return is_cgfont(g) ? g->f->xH : 0; }
static double sh_CGFontGetItalicAngle(const struct cgfont *g) { return is_cgfont(g) && g->f->italic ? -12 : 0; }
static CGRect sh_CGFontGetFontBBox(const struct cgfont *g) {
    CGRect r = rect_zero;
    if (is_cgfont(g)) { r.o.x = g->f->bb[0]; r.o.y = g->f->bb[1]; r.s.w = g->f->bb[2] - g->f->bb[0]; r.s.h = g->f->bb[3] - g->f->bb[1]; }
    return r;
}
static int sh_CGFontGetGlyphAdvances(const struct cgfont *g, const uint16_t *gl, size_t n, int *adv) {
    if (!is_cgfont(g)) return 0;
    for (size_t i = 0; i < n; i++) adv[i] = (int) glyph_adv(g->f, gl[i]);
    return 1;
}
static int sh_CGFontGetGlyphBBoxes(const struct cgfont *g, const uint16_t *gl, size_t n, CGRect *r) {
    if (!is_cgfont(g)) return 0;
    for (size_t i = 0; i < n; i++) r[i] = glyph_box(g->f, gl[i]);
    return 1;
}
static void *sh_CGFontCopyPostScriptName(const struct cgfont *g) { return is_cgfont(g) ? str_new_c(g->f->ps) : NULL; }
static void *sh_CGFontCopyFullName(const struct cgfont *g) { return is_cgfont(g) ? str_new_c(g->f->full) : NULL; }

static void sh_CGContextSetFont(struct cgctx *c, struct cgfont *g) {
    if (!is_cf(c) || !is_cgfont(g)) return;
    /* 保存した状態 (SaveGState) からも指すので、放さずに持っておく */
    sh_CFRetain(g);
    c->g.font = g;
}
static void sh_CGContextSetFontSize(struct cgctx *c, double s) { if (is_cf(c)) c->g.fsize = s; }
static void sh_CGContextSelectFont(struct cgctx *c, const char *name, double size, int enc) {
    (void) enc;
    if (!is_cf(c)) return;
    struct cgfont *g = cgfont_of(font_by_name(name, NULL, NULL), 0);
    if (!g) return;
    c->g.font = g;
    c->g.fsize = size;
}
static void sh_CGContextSetTextMatrix(struct cgctx *c, CGAT m) { if (is_cf(c)) c->g.tm = m; }
static CGAT sh_CGContextGetTextMatrix(struct cgctx *c) { return is_cf(c) ? c->g.tm : at_identity; }
static void sh_CGContextSetTextPosition(struct cgctx *c, double x, double y) { if (is_cf(c)) { c->g.tm.tx = x; c->g.tm.ty = y; } }
static CGPoint sh_CGContextGetTextPosition(struct cgctx *c) { CGPoint p = {0, 0}; if (is_cf(c)) { p.x = c->g.tm.tx; p.y = c->g.tm.ty; } return p; }
static void sh_CGContextSetTextDrawingMode(struct cgctx *c, int m) { if (is_cf(c)) c->g.tmode = m; }
static void sh_CGContextSetCharacterSpacing(struct cgctx *c, double s) { (void) c; (void) s; }
/* 形を並べて描き、文字の位置を進める (advances が NULL なら、フォントの幅で) */
static void show_glyphs(struct cgctx *c, const uint16_t *g, const CGSize *adv, size_t n) {
    if (!is_cf(c) || !is_cgfont(c->g.font) || !n) return;
    const struct font *f = ((struct cgfont *) c->g.font)->f;
    CGPoint *pos = malloc(sizeof(CGPoint) * n);
    double x = 0, y = 0;
    for (size_t i = 0; i < n; i++) {
        pos[i].x = x; pos[i].y = y;
        if (adv) { x += adv[i].w; y += adv[i].h; }
        else x += glyph_adv(f, g[i]) * c->g.fsize / f->upem;
    }
    /* 文字の行列の位置を一度 0 にして、基準を今の位置にする */
    draw_glyphs(c, f, c->g.fsize, NULL, 0, 0, g, pos, (long) n, NULL, 0);
    c->g.tm.tx += c->g.tm.a * x + c->g.tm.c * y;
    c->g.tm.ty += c->g.tm.b * x + c->g.tm.d * y;
    free(pos);
}
static void sh_CGContextShowGlyphs(struct cgctx *c, const uint16_t *g, size_t n) { show_glyphs(c, g, NULL, n); }
static void sh_CGContextShowGlyphsAtPoint(struct cgctx *c, double x, double y, const uint16_t *g, size_t n) {
    sh_CGContextSetTextPosition(c, x, y);
    show_glyphs(c, g, NULL, n);
}
static void sh_CGContextShowGlyphsWithAdvances(struct cgctx *c, const uint16_t *g, const CGSize *adv, size_t n) { show_glyphs(c, g, adv, n); }
static void sh_CGContextShowGlyphsAtPositions(struct cgctx *c, const uint16_t *g, const CGPoint *pos, size_t n) {
    if (!is_cf(c) || !is_cgfont(c->g.font) || !n) return;
    const struct font *f = ((struct cgfont *) c->g.font)->f;
    /* 場所は文字の空間で、文字の行列の位置 (tx・ty) は使わない */
    CGAT keep = c->g.tm;
    c->g.tm.tx = c->g.tm.ty = 0;
    draw_glyphs(c, f, c->g.fsize, NULL, 0, 0, g, pos, (long) n, NULL, 0);
    c->g.tm = keep;
}
static void show_text(struct cgctx *c, const char *s, size_t n) {
    if (!is_cf(c) || !is_cgfont(c->g.font)) return;
    const struct font *f = ((struct cgfont *) c->g.font)->f;
    uint16_t *g = malloc(sizeof(uint16_t) * (n + 1));
    for (size_t i = 0; i < n; i++) g[i] = (uint16_t) cmap_glyph(f, (unsigned char) s[i]);
    show_glyphs(c, g, NULL, n);
    free(g);
}
static void sh_CGContextShowText(struct cgctx *c, const char *s, size_t n) { show_text(c, s, n); }
static void sh_CGContextShowTextAtPoint(struct cgctx *c, double x, double y, const char *s, size_t n) {
    sh_CGContextSetTextPosition(c, x, y);
    show_text(c, s, n);
}

/* ---------------------------------------------------------------- CTFont */

CSTR(k_font, "NSFont")
CSTR(k_fg, "CTForegroundColor")
CSTR(k_fgctx, "CTForegroundColorFromContext")
CSTR(k_kern, "NSKern")
CSTR(k_ul, "NSUnderline")
CSTR(k_ulcol, "CTUnderlineColor")
CSTR(k_para, "NSParagraphStyle")
CSTR(k_strokew, "NSStrokeWidth")
CSTR(k_strokec, "CTStrokeColor")
CSTR(k_lig, "NSLigature")
CSTR(k_sup, "NSSuperScript")
CSTR(k_lang, "NSLanguage")
CSTR(k_vert, "CTVerticalForms")
CSTR(k_bg, "CTBackgroundColor")
CSTR(k_baseoff, "CTBaselineOffset")
CSTR(k_fname, "NSFontNameAttribute")
CSTR(k_ffam, "NSFontFamilyAttribute")
CSTR(k_fsize, "NSFontSizeAttribute")
CSTR(k_fdisp, "NSFontVisibleNameAttribute")
CSTR(k_fstyle, "NSFontFaceAttribute")
CSTR(k_ftraits, "NSCTFontTraitsAttribute")
CSTR(k_fsym, "NSCTFontSymbolicTrait")
CSTR(k_fweight, "NSCTFontWeightTrait")
CSTR(k_furl, "NSCTFontFileURLAttribute")
CSTR(k_fmatrix, "NSFontMatrixAttribute")

struct ctfont { struct cfhdr h; struct font *f; double size; CGAT m; int fb, fi; struct ctfont *fbk[8]; int nfbk; };
static void ctfont_fin(void *p) {
    struct ctfont *f = p;
    for (int i = 0; i < f->nfbk; i++) sh_CFRelease(f->fbk[i]);
}
static int is_ctfont(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_CTFONT; }
static struct ctfont *ctfont_make(struct font *f, double size, const CGAT *m, int fb, int fi) {
    if (!f) return NULL;
    struct ctfont *c = cf_newt(sizeof(*c), ctfont_fin, T_CTFONT);
    if (!c) return NULL;
    c->f = f;
    c->size = size > 0 ? size : 12;
    c->m = m ? *m : at_identity;
    c->fb = fb;
    c->fi = fi;
    return c;
}
static void *sh_CTFontCreateWithName(const void *name, double size, const CGAT *m) {
    int fb, fi;
    struct font *f = font_by_name(name ? str_c(name) : "Helvetica", &fb, &fi);
    return ctfont_make(f, size, m, fb, fi);
}
static void *sh_CTFontCreateWithNameAndOptions(const void *name, double size, const CGAT *m, unsigned long opt) {
    (void) opt;
    return sh_CTFontCreateWithName(name, size, m);
}
static void *sh_CTFontCreateUIFontForLanguage(uint32_t type, double size, const void *lang) {
    (void) lang;
    const char *n = "Helvetica";
    if (type == 1) n = "Menlo";
    else if (type == 3 || type == 9 || type == 11 || type == 14 || type == 16 || type == 18 || type == 21 || type == 25) n = "Helvetica Bold";
    struct font *f;
    int fb, fi;
    f = font_by_name(n, &fb, &fi);
    return ctfont_make(f, size > 0 ? size : 13, NULL, fb, fi);
}
static struct ctfont *ctfont_default(void) {
    static struct ctfont *d;
    if (!d) { d = sh_CTFontCreateWithName(NULL, 12, NULL); if (d) d->h.rc = 0; }
    return d;
}
static void *sh_CTFontCreateCopyWithAttributes(const struct ctfont *f, double size, const CGAT *m, const void *desc) {
    (void) desc;
    if (!is_ctfont(f)) return NULL;
    return ctfont_make(f->f, size > 0 ? size : f->size, m ? m : &f->m, f->fb, f->fi);
}
static void *sh_CTFontCreateCopyWithSymbolicTraits(const struct ctfont *f, double size, const CGAT *m, uint32_t val, uint32_t mask) {
    if (!is_ctfont(f)) return NULL;
    int bold = (mask & 2) ? (val & 2) != 0 : (f->fb || f->f->weight >= 600);
    int ital = (mask & 1) ? (val & 1) != 0 : (f->fi || f->f->italic);
    char n[256];
    snprintf(n, sizeof(n), "%s%s%s", f->f->family, bold ? " Bold" : "", ital ? " Italic" : "");
    int fb, fi;
    struct font *nf = font_by_name(n, &fb, &fi);
    return ctfont_make(nf, size > 0 ? size : f->size, m ? m : &f->m, fb, fi);
}
static void *sh_CTFontCreateCopyWithFamily(const struct ctfont *f, double size, const CGAT *m, const void *family) {
    if (!is_ctfont(f)) return NULL;
    int fb, fi;
    struct font *nf = font_by_name(str_c(family), &fb, &fi);
    return ctfont_make(nf, size > 0 ? size : f->size, m ? m : &f->m, fb, fi);
}
static void *sh_CTFontCreateWithGraphicsFont(const struct cgfont *g, double size, const CGAT *m, const void *desc) {
    (void) desc;
    return is_cgfont(g) ? ctfont_make(g->f, size, m, 0, 0) : NULL;
}
static void *sh_CTFontCopyGraphicsFont(const struct ctfont *f, void *desc) {
    if (desc) *(void **) desc = NULL;
    return is_ctfont(f) ? cgfont_of(f->f, 0) : NULL;
}
static double sh_CTFontGetSize(const struct ctfont *f) { return is_ctfont(f) ? f->size : 0; }
static CGAT sh_CTFontGetMatrix(const struct ctfont *f) { return is_ctfont(f) ? f->m : at_identity; }
#define FSC(F_) ((F_)->size / (F_)->f->upem)
static double sh_CTFontGetAscent(const struct ctfont *f) { return is_ctfont(f) ? f->f->asc * FSC(f) : 0; }
static double sh_CTFontGetDescent(const struct ctfont *f) { return is_ctfont(f) ? -f->f->desc * FSC(f) : 0; }
static double sh_CTFontGetLeading(const struct ctfont *f) { return is_ctfont(f) ? f->f->gap * FSC(f) : 0; }
static double sh_CTFontGetCapHeight(const struct ctfont *f) { return is_ctfont(f) ? f->f->capH * FSC(f) : 0; }
static double sh_CTFontGetXHeight(const struct ctfont *f) { return is_ctfont(f) ? f->f->xH * FSC(f) : 0; }
static double sh_CTFontGetUnderlinePosition(const struct ctfont *f) { return is_ctfont(f) ? f->f->ulpos * FSC(f) : 0; }
static double sh_CTFontGetUnderlineThickness(const struct ctfont *f) { return is_ctfont(f) ? f->f->ulthick * FSC(f) : 0; }
static double sh_CTFontGetSlantAngle(const struct ctfont *f) { return is_ctfont(f) && (f->fi || f->f->italic) ? -11.3 : 0; }
static unsigned sh_CTFontGetUnitsPerEm(const struct ctfont *f) { return is_ctfont(f) ? (unsigned) f->f->upem : 0; }
static long sh_CTFontGetGlyphCount(const struct ctfont *f) { return is_ctfont(f) ? f->f->ng : 0; }
static CGRect sh_CTFontGetBoundingBox(const struct ctfont *f) {
    CGRect r = rect_zero;
    if (!is_ctfont(f)) return r;
    double s = FSC(f);
    r.o.x = f->f->bb[0] * s; r.o.y = f->f->bb[1] * s;
    r.s.w = (f->f->bb[2] - f->f->bb[0]) * s; r.s.h = (f->f->bb[3] - f->f->bb[1]) * s;
    return r;
}
static uint32_t sh_CTFontGetSymbolicTraits(const struct ctfont *f) {
    if (!is_ctfont(f)) return 0;
    uint32_t t = 0;
    if (f->fi || f->f->italic) t |= 1;
    if (f->fb || f->f->weight >= 600) t |= 2;
    if (f->f->mono) t |= 0x400;
    return t;
}
static void *sh_CTFontCopyPostScriptName(const struct ctfont *f) { return is_ctfont(f) ? str_new_c(f->f->ps) : NULL; }
static void *sh_CTFontCopyFamilyName(const struct ctfont *f) { return is_ctfont(f) ? str_new_c(f->f->family) : NULL; }
static void *sh_CTFontCopyFullName(const struct ctfont *f) { return is_ctfont(f) ? str_new_c(f->f->full) : NULL; }
static void *sh_CTFontCopyName(const struct ctfont *f, const void *key) {
    if (!is_ctfont(f)) return NULL;
    const char *k = str_c(key);
    if (strstr(k, "Family")) return str_new_c(f->f->family);
    if (strstr(k, "Style") || strstr(k, "SubFamily")) return str_new_c(f->f->sub);
    if (strstr(k, "PostScript")) return str_new_c(f->f->ps);
    return str_new_c(f->f->full);
}
CSTR(k_nfam, "family")
CSTR(k_nfull, "name")
CSTR(k_nps, "postscript")
CSTR(k_nstyle, "style")

/* 文字 (UTF-16) を形の番号に。合わせ文字 (サロゲート) は前の方に番号、後ろは 0 */
static int sh_CTFontGetGlyphsForCharacters(const struct ctfont *f, const uint16_t *u, uint16_t *g, long n) {
    if (!is_ctfont(f)) return 0;
    int all = 1;
    for (long i = 0; i < n; i++) {
        uint32_t c = u[i];
        int two = 0;
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && u[i + 1] >= 0xdc00 && u[i + 1] < 0xe000) {
            c = 0x10000 + ((c - 0xd800) << 10) + (u[i + 1] - 0xdc00);
            two = 1;
        }
        g[i] = (uint16_t) cmap_glyph(f->f, c);
        if (!g[i]) all = 0;
        if (two) g[++i] = 0;
    }
    return all;
}
static double sh_CTFontGetAdvancesForGlyphs(const struct ctfont *f, int orient, const uint16_t *g, CGSize *adv, long n) {
    if (!is_ctfont(f)) return 0;
    double tot = 0, s = FSC(f);
    for (long i = 0; i < n; i++) {
        double a = orient == 2 ? (f->f->asc - f->f->desc) * s : glyph_adv(f->f, g[i]) * s;
        if (adv) { adv[i].w = orient == 2 ? 0 : a; adv[i].h = orient == 2 ? a : 0; }
        tot += a;
    }
    return tot;
}
static CGRect sh_CTFontGetBoundingRectsForGlyphs(const struct ctfont *f, int orient, const uint16_t *g, CGRect *r, long n) {
    (void) orient;
    CGRect u = rect_null;
    if (!is_ctfont(f)) return rect_zero;
    double s = FSC(f);
    for (long i = 0; i < n; i++) {
        CGRect b = glyph_box(f->f, g[i]);
        b.o.x *= s; b.o.y *= s; b.s.w *= s; b.s.h *= s;
        if (r) r[i] = b;
        if (b.s.w > 0 || b.s.h > 0) u = sh_CGRectUnion(u, b);
    }
    return is_null(u) ? rect_zero : u;
}
static void *sh_CTFontCreatePathForGlyph(const struct ctfont *f, uint16_t g, const CGAT *m) {
    if (!is_ctfont(f)) return NULL;
    struct gout o;
    go_init(&o);
    glyph_outline(f->f, g, &o);
    double s = FSC(f);
    CGAT gm = {s, 0, f->fi ? 0.2 * s : 0, s, 0, 0};
    gm = at_concat(gm, f->m);
    if (m) gm = at_concat(gm, *m);
    struct cgpath *p = path_new();
    int k = 0;
    for (int j = 0; j < o.nop; j++) {
        int np = o.op[j] == 0 || o.op[j] == 1 ? 1 : o.op[j] == 2 ? 2 : o.op[j] == 3 ? 3 : 0;
        path_op(p, o.op[j], &gm, o.v + k, np);
        k += np * 2;
    }
    go_free(&o);
    return p;
}
static void sh_CTFontDrawGlyphs(const struct ctfont *f, const uint16_t *g, const CGPoint *pos, size_t n, struct cgctx *c) {
    if (!is_ctfont(f) || !is_cf(c)) return;
    /* 場所は文字の空間 (文字の行列の tx・ty は足さない) */
    CGAT keep = c->g.tm;
    c->g.tm.tx = c->g.tm.ty = 0;
    draw_glyphs(c, f->f, f->size, &f->m, f->fb, f->fi, g, pos, (long) n, NULL, 0);
    c->g.tm = keep;
}
/* 代わりのフォント (同じ大きさ) を覚えておく */
static struct ctfont *ctfont_for(struct ctfont *base, struct font *f) {
    if (f == base->f) return base;
    for (int i = 0; i < base->nfbk; i++) if (base->fbk[i]->f == f) return base->fbk[i];
    struct ctfont *n = ctfont_make(f, base->size, &base->m, base->fb && f->weight < 600, base->fi && !f->italic);
    if (n && base->nfbk < 8) base->fbk[base->nfbk++] = n;
    else if (n) n->h.rc = 0; /* 覚えきれないものは、ずっと残す */
    return n ? n : base;
}
static void *sh_CTFontCreateForString(struct ctfont *f, const void *s, CFRange r) {
    if (!is_ctfont(f)) return NULL;
    const uint16_t *u; long n;
    str_get(s, &u, &n);
    for (long i = r.loc; i < r.loc + r.len && i < n; i++) {
        uint32_t c = u[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n) { c = 0x10000 + ((c - 0xd800) << 10) + (u[i + 1] - 0xdc00); i++; }
        if (c < 0x20 || cmap_glyph(f->f, c)) continue;
        struct font *fb = font_fallback(c);
        if (fb) return cf_retain(ctfont_for(f, fb));
        break;
    }
    return cf_retain(f);
}

/* フォントの説明 (CTFontDescriptor) */
struct ctdesc { struct cfhdr h; struct cfdict *a; };
static void desc_fin(void *p) { sh_CFRelease(((struct ctdesc *) p)->a); }
static int is_desc(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_FDESC; }
static void *sh_CTFontDescriptorCreateWithAttributes(const struct cfdict *a) {
    struct ctdesc *d = cf_newt(sizeof(*d), desc_fin, T_FDESC);
    if (d) d->a = dict_copy(a);
    return d;
}
static void *sh_CTFontDescriptorCreateWithNameAndSize(const void *name, double size) {
    struct ctdesc *d = cf_newt(sizeof(*d), desc_fin, T_FDESC);
    if (!d) return NULL;
    d->a = dict_new(1);
    if (name) dict_set(d->a, &k_fname, name);
    void *n = sh_CFNumberCreate(NULL, 13, &size);
    dict_set(d->a, &k_fsize, n);
    sh_CFRelease(n);
    return d;
}
static void *sh_CTFontDescriptorCopyAttribute(const struct ctdesc *d, const void *k) { return is_desc(d) ? cf_retain(dict_get(d->a, k)) : NULL; }
static void *sh_CTFontDescriptorCopyAttributes(const struct ctdesc *d) { return is_desc(d) ? dict_copy(d->a) : NULL; }
static void *sh_CTFontDescriptorCreateCopyWithAttributes(const struct ctdesc *d, const struct cfdict *a) {
    struct ctdesc *n = sh_CTFontDescriptorCreateWithAttributes(is_desc(d) ? d->a : NULL);
    for (long i = 0; n && is_dict(a) && i < a->n; i++) dict_set(n->a, a->k[i], a->v[i]);
    return n;
}
static void *sh_CTFontCreateWithFontDescriptor(const struct ctdesc *d, double size, const CGAT *m) {
    const void *name = is_desc(d) ? dict_get(d->a, &k_fname) : NULL;
    if (!name && is_desc(d)) name = dict_get(d->a, &k_ffam);
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", name ? str_c(name) : "Helvetica");
    const void *tr = is_desc(d) ? dict_get(d->a, &k_ftraits) : NULL;
    if (tr) {
        int64_t sym = 0;
        double w = 0;
        num_get(dict_get(tr, &k_fsym), NULL, &sym);
        num_get(dict_get(tr, &k_fweight), &w, NULL);
        if ((sym & 2) || w >= 0.3) strncat(buf, " Bold", sizeof(buf) - strlen(buf) - 1);
        if (sym & 1) strncat(buf, " Italic", sizeof(buf) - strlen(buf) - 1);
    }
    double sz = size;
    if (sz <= 0 && is_desc(d)) num_get(dict_get(d->a, &k_fsize), &sz, NULL);
    int fb, fi;
    struct font *f = font_by_name(buf, &fb, &fi);
    return ctfont_make(f, sz, m, fb, fi);
}
static void *sh_CTFontCopyFontDescriptor(const struct ctfont *f) {
    if (!is_ctfont(f)) return NULL;
    void *n = str_new_c(f->f->ps);
    void *d = sh_CTFontDescriptorCreateWithNameAndSize(n, f->size);
    sh_CFRelease(n);
    return d;
}
static void *sh_CTFontCopyAttribute(const struct ctfont *f, const void *k) {
    if (!is_ctfont(f)) return NULL;
    if (str_eq(k, &k_fname)) return str_new_c(f->f->ps);
    if (str_eq(k, &k_ffam)) return str_new_c(f->f->family);
    if (str_eq(k, &k_fdisp)) return str_new_c(f->f->full);
    if (str_eq(k, &k_fstyle)) return str_new_c(f->f->sub);
    if (str_eq(k, &k_fsize)) return sh_CFNumberCreate(NULL, 13, &f->size);
    if (str_eq(k, &k_furl) && f->f->path[0] == '/') return url_new(f->f->path, 0);
    return NULL;
}

/* 自分で足すフォント */
static int sh_CTFontManagerRegisterFontsForURL(const struct cfurl *u, int scope, void **err) {
    (void) scope;
    if (err) *err = NULL;
    return is_url(u) && font_register(u->path) > 0;
}
static int sh_CTFontManagerUnregisterFontsForURL(const void *u, int scope, void **err) { (void) u; (void) scope; if (err) *err = NULL; return 1; }
static void *sh_CTFontManagerCreateFontDescriptorsFromURL(const struct cfurl *u) {
    if (!is_url(u)) return NULL;
    struct cfarr *a = arr_new(1);
    int n = font_count_in(u->path);
    for (int k = 0; k < n; k++) {
        struct font *f = font_load(u->path, k, 1);
        if (!f) continue;
        void *nm = str_new_c(f->ps);
        void *d = sh_CTFontDescriptorCreateWithNameAndSize(nm, 0);
        arr_push(a, d);
        sh_CFRelease(d);
        sh_CFRelease(nm);
        font_close(f);
    }
    return a;
}
static void *sh_CTFontManagerCopyAvailablePostScriptNames(void) {
    pthread_mutex_lock(&font_lock);
    font_index();
    struct cfarr *a = arr_new(1);
    for (int i = 0; i < nfent; i++) {
        struct font *f = font_load(fents[i].path, fents[i].index, 0);
        if (!f) continue;
        void *s = str_new_c(f->ps);
        arr_push(a, s);
        sh_CFRelease(s);
        font_close(f);
    }
    pthread_mutex_unlock(&font_lock);
    return a;
}

/* ---------------------------------------------------------------- 段落の決まり (CTParagraphStyle) */

struct ctps {
    struct cfhdr h;
    int align, lbmode, wdir;
    double first, head, tail, mult, maxh, minh, after, before, adjust, tabint;
};
static int is_ps(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_PSTYLE; }
struct psset { uint32_t spec; size_t size; const void *value; };
static void *sh_CTParagraphStyleCreate(const struct psset *s, size_t n) {
    struct ctps *p = cf_newt(sizeof(*p), NULL, T_PSTYLE);
    if (!p) return NULL;
    p->align = 4;
    p->tabint = 28;
    for (size_t i = 0; s && i < n; i++) {
        const void *v = s[i].value;
        if (!v) continue;
        double d = s[i].size == 8 ? *(const double *) v : 0;
        switch (s[i].spec) {
            case 0: p->align = *(const uint8_t *) v; break;
            case 1: p->first = d; break;
            case 2: p->head = d; break;
            case 3: p->tail = d; break;
            case 5: p->tabint = d; break;
            case 6: p->lbmode = *(const uint8_t *) v; break;
            case 7: p->mult = d; break;
            case 8: p->maxh = d; break;
            case 9: p->minh = d; break;
            case 10: case 16: p->adjust = d; break;
            case 11: p->after = d; break;
            case 12: p->before = d; break;
            case 13: p->wdir = *(const int8_t *) v; break;
        }
    }
    return p;
}
static int sh_CTParagraphStyleGetValueForSpecifier(const struct ctps *p, uint32_t spec, size_t size, void *buf) {
    if (!is_ps(p) || !buf) return 0;
    double d = 0;
    uint8_t b = 0;
    int isb = 0;
    switch (spec) {
        case 0: b = (uint8_t) p->align; isb = 1; break;
        case 1: d = p->first; break;
        case 2: d = p->head; break;
        case 3: d = p->tail; break;
        case 5: d = p->tabint; break;
        case 6: b = (uint8_t) p->lbmode; isb = 1; break;
        case 7: d = p->mult; break;
        case 8: d = p->maxh; break;
        case 9: d = p->minh; break;
        case 10: case 16: d = p->adjust; break;
        case 11: d = p->after; break;
        case 12: d = p->before; break;
        default: return 0;
    }
    if (isb && size >= 1) *(uint8_t *) buf = b;
    else if (!isb && size >= 8) *(double *) buf = d;
    else return 0;
    return 1;
}

/* ---------------------------------------------------------------- 1 行 (CTLine・CTRun) */

struct ctrun {
    struct cfhdr h;
    struct cfdict *attrs;
    struct ctfont *font;
    long n;
    uint16_t *g;
    CGPoint *pos;
    CGSize *adv;
    long *idx;
    CFRange sr;
    double col[4], ulcol[4];
    int ctxcol, ul, hasulcol;
    double strokew, width, base;
};
static void run_fin(void *p) {
    struct ctrun *r = p;
    sh_CFRelease(r->attrs);
    sh_CFRelease(r->font);
    free(r->g); free(r->pos); free(r->adv); free(r->idx);
}
static int is_run(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_RUN; }
struct ctline { struct cfhdr h; struct cfarr *runs; double width, asc, desc, lead, trail; CFRange sr; long ng; struct cfastr *as; };
static void line_fin(void *p) { struct ctline *l = p; sh_CFRelease(l->runs); sh_CFRelease(l->as); }
static int is_line(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_LINE; }

/* AppKit の NSColor から色を取る (machorun_appkit.inc が入れる) */
static int (*nscolor_rgba)(const void *k, double *d);
CSTR(k_nsfg, "NSColor")
CSTR(k_nsulcol, "NSUnderlineColor")
CSTR(k_nsbaseoff, "NSBaselineOffset")
static const void *dict_get2(const void *d, const void *a, const void *b) {
    const void *v = dict_get(d, a);
    return v ? v : dict_get(d, b);
}
static int col_of(const void *k, double *d) {
    if (k && nscolor_rgba && !is_cf(k) && nscolor_rgba(k, d)) return 1;
    if (cf_type(k) != T_COLOR) return 0;
    double c[4] = {0, 0, 0, 1};
    color_to(c, k);
    memcpy(d, c, sizeof(c));
    return 1;
}
static int is_space(uint32_t c) { return c == ' ' || c == '\t' || c == 0x3000 || c == 0xa0; }
static int is_break(uint32_t c) { return c == '\n' || c == '\r' || c == 0x2028 || c == 0x2029 || c == 0x85 || c == 0x0b || c == 0x0c; }

/* 飾り付き文字列の範囲を 1 行に並べる */
static struct ctline *line_make(const struct cfastr *as, CFRange r) {
    struct ctline *l = cf_newt(sizeof(*l), line_fin, T_LINE);
    if (!l) return NULL;
    l->runs = arr_new(1);
    l->sr = r;
    l->as = cf_retain(as);
    const uint16_t *u = as->s->u;
    long end = r.loc + r.len;
    double x = 0, tab = 28;
    struct ctrun *cur = NULL;
    const void *cur_d = (void *) -1;
    for (long i = r.loc; i < end;) {
        uint32_t c = u[i];
        int clen = 1;
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < end && u[i + 1] >= 0xdc00 && u[i + 1] < 0xe000) {
            c = 0x10000 + ((c - 0xd800) << 10) + (u[i + 1] - 0xdc00);
            clen = 2;
        }
        const struct cfdict *d = as->a[i];
        struct ctfont *bf = (struct ctfont *) dict_get(d, &k_font);
        if (!is_ctfont(bf)) bf = ctfont_default();
        if (!bf) break;
        const struct ctps *ps = dict_get(d, &k_para);
        if (is_ps(ps) && ps->tabint > 0) tab = ps->tabint;
        struct ctfont *uf = bf;
        uint32_t g = 0;
        if (c >= 0x20 && !is_break(c)) {
            g = cmap_glyph(bf->f, c);
            if (!g && c != 0x200b && c != 0xfeff) {
                struct font *fb = font_fallback(c);
                if (fb) { uf = ctfont_for(bf, fb); g = cmap_glyph(fb, c); }
            }
        }
        if (!cur || d != cur_d || uf != cur->font) {
            cur = cf_newt(sizeof(*cur), run_fin, T_RUN);
            cur->attrs = cf_retain(d);
            if (uf != bf) {
                struct cfdict *nd = dict_copy(d);
                dict_set(nd, &k_font, uf);
                sh_CFRelease(cur->attrs);
                cur->attrs = nd;
            }
            cur->font = cf_retain(uf);
            cur->sr.loc = i;
            cur->ctxcol = 0;
            cur->col[0] = cur->col[1] = cur->col[2] = 0;
            cur->col[3] = 1;
            const void *fc = dict_get(d, &k_fgctx);
            if (!col_of(dict_get2(d, &k_fg, &k_nsfg), cur->col) || (fc && sh_CFBooleanGetValue(fc))) {
                if (!dict_get2(d, &k_fg, &k_nsfg) && !fc) { /* 色の指定なし: 黒 */ }
                else if (fc && sh_CFBooleanGetValue(fc)) cur->ctxcol = 1;
            }
            int64_t ul = 0;
            num_get(dict_get(d, &k_ul), NULL, &ul);
            cur->ul = (int) ul;
            cur->hasulcol = col_of(dict_get2(d, &k_ulcol, &k_nsulcol), cur->ulcol);
            num_get(dict_get(d, &k_strokew), &cur->strokew, NULL);
            num_get(dict_get2(d, &k_baseoff, &k_nsbaseoff), &cur->base, NULL);
            arr_push(l->runs, cur);
            sh_CFRelease(cur);
            cur_d = d;
        }
        double kern = 0;
        num_get(dict_get(d, &k_kern), &kern, NULL);
        double a;
        if (c == '\t') {
            a = tab - fmod(x, tab);
            if (a < 1) a += tab;
        } else if (c < 0x20 || is_break(c) || c == 0x200b || c == 0xfeff) {
            a = 0;
        } else {
            a = glyph_adv(uf->f, g) * uf->size / uf->f->upem + kern;
        }
        long k = cur->n;
        cur->g = realloc(cur->g, sizeof(uint16_t) * (size_t) (k + 1));
        cur->pos = realloc(cur->pos, sizeof(CGPoint) * (size_t) (k + 1));
        cur->adv = realloc(cur->adv, sizeof(CGSize) * (size_t) (k + 1));
        cur->idx = realloc(cur->idx, sizeof(long) * (size_t) (k + 1));
        cur->g[k] = (uint16_t) (c == '\t' || c < 0x20 || is_break(c) || c == 0x200b || c == 0xfeff ? cmap_glyph(uf->f, ' ') : g);
        cur->pos[k].x = x;
        cur->pos[k].y = cur->base;
        cur->adv[k].w = a;
        cur->adv[k].h = 0;
        cur->idx[k] = i;
        cur->n++;
        cur->width += a;
        cur->sr.len = i + clen - cur->sr.loc;
        x += a;
        l->ng++;
        i += clen;
    }
    l->width = x;
    /* 行の終わりの空白の幅 */
    double tw = 0;
    for (long ri = l->runs->n - 1; ri >= 0; ri--) {
        struct ctrun *rr = l->runs->v[ri];
        long gi = rr->n - 1;
        for (; gi >= 0; gi--) {
            uint32_t c = u[rr->idx[gi]];
            if (!is_space(c) && !is_break(c)) break;
            tw += rr->adv[gi].w;
        }
        if (gi >= 0) break;
    }
    l->trail = tw;
    /* 高さ: 使ったフォントの一番大きいもの */
    for (long ri = 0; ri < l->runs->n; ri++) {
        struct ctrun *rr = l->runs->v[ri];
        l->asc = fmax(l->asc, sh_CTFontGetAscent(rr->font));
        l->desc = fmax(l->desc, sh_CTFontGetDescent(rr->font));
        l->lead = fmax(l->lead, sh_CTFontGetLeading(rr->font));
    }
    if (l->runs->n == 0) {
        struct ctfont *df = NULL;
        if (r.loc < as->s->n) df = (struct ctfont *) dict_get(as->a[r.loc], &k_font);
        if (!is_ctfont(df)) df = ctfont_default();
        if (df) { l->asc = sh_CTFontGetAscent(df); l->desc = sh_CTFontGetDescent(df); l->lead = sh_CTFontGetLeading(df); }
    }
    return l;
}
static void *sh_CTLineCreateWithAttributedString(const struct cfastr *as) {
    if (!is_astr(as)) return NULL;
    CFRange r = {0, as->s->n};
    return line_make(as, r);
}
static void run_draw(const struct ctrun *r, struct cgctx *c, CFRange rg, double ox) {
    long s = rg.loc, n = rg.len ? rg.len : r->n - rg.loc;
    if (s < 0 || s >= r->n) return;
    if (s + n > r->n) n = r->n - s;
    CGPoint *pos = malloc(sizeof(CGPoint) * (size_t) n);
    for (long i = 0; i < n; i++) { pos[i].x = r->pos[s + i].x + ox; pos[i].y = r->pos[s + i].y; }
    const double *col = r->ctxcol ? NULL : r->col;
    draw_glyphs(c, r->font->f, r->font->size, &r->font->m, r->font->fb, r->font->fi, r->g + s, pos, n, col, r->strokew);
    if (r->ul) {
        /* 下線: 文字の空間で四角を塗る */
        double y = sh_CTFontGetUnderlinePosition(r->font), t = fmax(sh_CTFontGetUnderlineThickness(r->font), 0.5);
        double x0 = pos[0].x, x1 = pos[n - 1].x + r->adv[s + n - 1].w;
        CGAT keep = c->g.ctm;
        c->g.ctm = at_concat(c->g.tm, keep);
        double sf[4];
        memcpy(sf, c->g.fill, sizeof(sf));
        if (r->hasulcol) memcpy(c->g.fill, r->ulcol, sizeof(sf));
        else if (col) memcpy(c->g.fill, col, sizeof(sf));
        double *spt = c->pt; int snpt = c->npt, scpt = c->cpt;
        struct sub *ssb = c->sb; int snsb = c->nsb, scsb = c->csb;
        c->pt = NULL; c->npt = c->cpt = 0; c->sb = NULL; c->nsb = c->csb = 0; c->cur = 0;
        CGRect ur = {{x0, y - t / 2}, {x1 - x0, t}};
        add_rect(c, ur);
        if ((r->ul & 0xff) == 9) { CGRect u2 = {{x0, y - t * 2.5}, {x1 - x0, t}}; add_rect(c, u2); }
        draw_path(c, 0);
        free(c->pt); free(c->sb);
        c->pt = spt; c->npt = snpt; c->cpt = scpt; c->sb = ssb; c->nsb = snsb; c->csb = scsb;
        memcpy(c->g.fill, sf, sizeof(sf));
        c->g.ctm = keep;
    }
    free(pos);
}
static void line_draw(const struct ctline *l, struct cgctx *c, double ox) {
    for (long i = 0; i < l->runs->n; i++) {
        CFRange all = {0, 0};
        run_draw(l->runs->v[i], c, all, ox);
    }
}
static void sh_CTLineDraw(const struct ctline *l, struct cgctx *c) { if (is_line(l) && is_cf(c)) line_draw(l, c, 0); }
static double sh_CTLineGetTypographicBounds(const struct ctline *l, double *a, double *d, double *ld) {
    if (!is_line(l)) return 0;
    if (a) *a = l->asc;
    if (d) *d = l->desc;
    if (ld) *ld = l->lead;
    return l->width;
}
static double sh_CTLineGetTrailingWhitespaceWidth(const struct ctline *l) { return is_line(l) ? l->trail : 0; }
static long sh_CTLineGetGlyphCount(const struct ctline *l) { return is_line(l) ? l->ng : 0; }
static const void *sh_CTLineGetGlyphRuns(const struct ctline *l) { return is_line(l) ? l->runs : NULL; }
static CFRange sh_CTLineGetStringRange(const struct ctline *l) { CFRange z = {0, 0}; return is_line(l) ? l->sr : z; }
static CGRect sh_CTLineGetImageBounds(const struct ctline *l, struct cgctx *c) {
    if (!is_line(l)) return rect_null;
    CGRect u = rect_null;
    for (long i = 0; i < l->runs->n; i++) {
        struct ctrun *r = l->runs->v[i];
        double s = FSC(r->font);
        for (long k = 0; k < r->n; k++) {
            CGRect b = glyph_box(r->font->f, r->g[k]);
            if (b.s.w <= 0 && b.s.h <= 0) continue;
            b.o.x = b.o.x * s + r->pos[k].x; b.o.y = b.o.y * s + r->pos[k].y; b.s.w *= s; b.s.h *= s;
            u = sh_CGRectUnion(u, b);
        }
    }
    if (is_null(u)) return u;
    if (is_cf(c)) { u.o.x += c->g.tm.tx; u.o.y += c->g.tm.ty; }
    return u;
}
static double sh_CTLineGetOffsetForStringIndex(const struct ctline *l, long idx, double *sec) {
    double x = is_line(l) ? l->width : 0;
    if (is_line(l)) {
        for (long i = 0; i < l->runs->n; i++) {
            struct ctrun *r = l->runs->v[i];
            for (long k = 0; k < r->n; k++) if (r->idx[k] >= idx) { x = r->pos[k].x; goto done; }
        }
    }
done:
    if (sec) *sec = x;
    return x;
}
static long sh_CTLineGetStringIndexForPosition(const struct ctline *l, CGPoint p) {
    if (!is_line(l)) return -1;
    long best = l->sr.loc + l->sr.len;
    for (long i = 0; i < l->runs->n; i++) {
        struct ctrun *r = l->runs->v[i];
        for (long k = 0; k < r->n; k++) if (p.x < r->pos[k].x + r->adv[k].w / 2) return r->idx[k];
    }
    return best;
}
static double sh_CTLineGetPenOffsetForFlush(const struct ctline *l, double flush, double width) {
    if (!is_line(l)) return 0;
    double w = l->width - l->trail;
    double o = (width - w) * (flush < 0 ? 0 : flush > 1 ? 1 : flush);
    return o > 0 ? o : 0;
}
/* はみ出す行を切って、最後に token (…など) を付ける (後ろを切る形だけ) */
static void *sh_CTLineCreateTruncatedLine(const struct ctline *l, double width, int type, const struct ctline *tok) {
    (void) type;
    if (!is_line(l)) return NULL;
    if (l->width - l->trail <= width) return cf_retain(l);
    double tw = is_line(tok) ? tok->width : 0;
    long lo = 0, hi = l->sr.len;
    while (lo < hi) {
        long mid = (lo + hi + 1) / 2;
        CFRange r = {l->sr.loc, mid};
        struct ctline *t = line_make(l->as, r);
        double w = t->width - t->trail;
        sh_CFRelease(t);
        if (w + tw <= width) lo = mid; else hi = mid - 1;
    }
    CFRange r = {l->sr.loc, lo};
    struct ctline *n = line_make(l->as, r);
    if (is_line(tok)) {
        for (long i = 0; i < tok->runs->n; i++) {
            struct ctrun *o = tok->runs->v[i];
            struct ctrun *c = cf_newt(sizeof(*c), run_fin, T_RUN);
            *c = *o;
            c->h.rc = 1;
            c->attrs = cf_retain(o->attrs);
            c->font = cf_retain(o->font);
            c->g = malloc(sizeof(uint16_t) * (size_t) o->n + 2);
            c->pos = malloc(sizeof(CGPoint) * (size_t) o->n + 1);
            c->adv = malloc(sizeof(CGSize) * (size_t) o->n + 1);
            c->idx = malloc(sizeof(long) * (size_t) o->n + 1);
            memcpy(c->g, o->g, sizeof(uint16_t) * (size_t) o->n);
            memcpy(c->adv, o->adv, sizeof(CGSize) * (size_t) o->n);
            for (long k = 0; k < o->n; k++) { c->pos[k] = o->pos[k]; c->pos[k].x += n->width - n->trail; c->idx[k] = r.loc + lo; }
            arr_push(n->runs, c);
            sh_CFRelease(c);
        }
        n->width = n->width - n->trail + tw;
        n->trail = 0;
        n->asc = fmax(n->asc, tok->asc);
        n->desc = fmax(n->desc, tok->desc);
    }
    return n;
}
static void *sh_CTLineCreateJustifiedLine(const struct ctline *l, double f, double w) { (void) f; (void) w; return cf_retain(l); }

static long sh_CTRunGetGlyphCount(const struct ctrun *r) { return is_run(r) ? r->n : 0; }
static const void *sh_CTRunGetAttributes(const struct ctrun *r) { return is_run(r) ? r->attrs : NULL; }
static uint32_t sh_CTRunGetStatus(const struct ctrun *r) { (void) r; return 0; }
static const uint16_t *sh_CTRunGetGlyphsPtr(const struct ctrun *r) { return is_run(r) ? r->g : NULL; }
static const CGPoint *sh_CTRunGetPositionsPtr(const struct ctrun *r) { return is_run(r) ? r->pos : NULL; }
static const CGSize *sh_CTRunGetAdvancesPtr(const struct ctrun *r) { return is_run(r) ? r->adv : NULL; }
static const long *sh_CTRunGetStringIndicesPtr(const struct ctrun *r) { return is_run(r) ? r->idx : NULL; }
static CFRange sh_CTRunGetStringRange(const struct ctrun *r) { CFRange z = {0, 0}; return is_run(r) ? r->sr : z; }
static CGAT sh_CTRunGetTextMatrix(const struct ctrun *r) { (void) r; return at_identity; }
#define RUN_COPY(name, type, field) \
    static void name(const struct ctrun *r, CFRange rg, type *buf) { \
        if (!is_run(r) || !buf) return; \
        long n = rg.len ? rg.len : r->n - rg.loc; \
        for (long i = 0; i < n && rg.loc + i < r->n; i++) buf[i] = r->field[rg.loc + i]; \
    }
RUN_COPY(sh_CTRunGetGlyphs, uint16_t, g)
RUN_COPY(sh_CTRunGetPositions, CGPoint, pos)
RUN_COPY(sh_CTRunGetAdvances, CGSize, adv)
RUN_COPY(sh_CTRunGetStringIndices, long, idx)
static double sh_CTRunGetTypographicBounds(const struct ctrun *r, CFRange rg, double *a, double *d, double *l) {
    if (!is_run(r)) return 0;
    if (a) *a = sh_CTFontGetAscent(r->font);
    if (d) *d = sh_CTFontGetDescent(r->font);
    if (l) *l = sh_CTFontGetLeading(r->font);
    long n = rg.len ? rg.len : r->n - rg.loc;
    double w = 0;
    for (long i = 0; i < n && rg.loc + i < r->n; i++) w += r->adv[rg.loc + i].w;
    return w;
}
static void sh_CTRunDraw(const struct ctrun *r, struct cgctx *c, CFRange rg) { if (is_run(r) && is_cf(c)) run_draw(r, c, rg, 0); }
static long tid_ctfont(void) { return T_CTFONT; }
static long tid_line(void) { return T_LINE; }
static long tid_run(void) { return T_RUN; }

/* ---------------------------------------------------------------- 折り返し (CTFramesetter・CTFrame・CTTypesetter) */

/* 行の頭に来てはいけない字・行の終わりに来てはいけない字 (日本語の禁則のおもなもの) */
static int no_start(uint32_t c) {
    static const uint16_t s[] = {0x3001, 0x3002, 0xff0c, 0xff0e, 0x30fb, 0xff1a, 0xff1b, 0xff1f, 0xff01, 0xff09, 0x300d, 0x300f,
                                 0x3011, 0x3009, 0x300b, 0x3015, 0x30fc, 0x3005, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063,
                                 0x3083, 0x3085, 0x3087, 0x308e, 0x30a1, 0x30a3, 0x30a5, 0x30a7, 0x30a9, 0x30c3, 0x30e3, 0x30e5,
                                 0x30e7, 0x30ee, 0x30f5, 0x30f6, 0x309d, 0x309e, 0x30fd, 0x30fe, ',', '.', ')', ']', '}', ':',
                                 ';', '?', '!', 0xff3d, 0xff5d, 0x2019, 0x201d, 0};
    for (int i = 0; s[i]; i++) if (s[i] == c) return 1;
    return 0;
}
static int no_end(uint32_t c) {
    static const uint16_t s[] = {0x300c, 0x300e, 0x3010, 0x3008, 0x300a, 0x3014, 0xff08, 0xff3b, 0xff5b, '(', '[', '{', 0x2018,
                                 0x201c, 0};
    for (int i = 0; s[i]; i++) if (s[i] == c) return 1;
    return 0;
}
/* i の前で行を切ってよいか */
static int can_break(const uint16_t *u, long s, long i) {
    if (i <= s) return 0;
    uint32_t a = u[i - 1], b = u[i];
    if (b >= 0xdc00 && b < 0xe000) return 0;
    if (no_start(b) || no_end(a)) return 0;
    if (is_space(a) && !is_space(b)) return 1;
    if (is_cjk(a) || is_cjk(b)) return 1;
    if (a == '-' && !is_space(b)) return 1;
    return 0;
}
/* 1 行に入る長さ (文字の数)。少なくとも 1 文字 */
static long fit_line(const struct cfastr *as, long s, long pe, double width, const struct ctps *ps, int first) {
    const uint16_t *u = as->s->u;
    double w = width - (ps ? (first ? ps->first : ps->head) + (ps->tail > 0 ? ps->tail : 0) : 0);
    if (ps && ps->tail < 0) w += ps->tail;
    CFRange r = {s, pe - s};
    struct ctline *l = line_make(as, r);
    /* 文字ごとの右はし */
    long n = pe - s;
    double *xr = calloc((size_t) n + 1, sizeof(double));
    for (long ri = 0; ri < l->runs->n; ri++) {
        struct ctrun *rr = l->runs->v[ri];
        for (long k = 0; k < rr->n; k++) {
            long ci = rr->idx[k] - s;
            if (ci >= 0 && ci < n) xr[ci] = rr->pos[k].x + rr->adv[k].w;
        }
    }
    sh_CFRelease(l);
    for (long i = 1; i < n; i++) if (xr[i] < xr[i - 1]) xr[i] = xr[i - 1];
    long e = s;
    while (e < pe && (xr[e - s] <= w + 1e-6 || is_space(u[e]))) e++;
    free(xr);
    if (e >= pe) return pe - s;
    long b = e;
    while (b > s && !can_break(u, s, b)) b--;
    if (b > s) e = b;
    if (e <= s) e = s + 1;
    if (e < pe && u[e] >= 0xdc00 && u[e] < 0xe000) e++;
    return e - s;
}

struct ctfs { struct cfhdr h; struct cfastr *as; };
static void fs_fin(void *p) { sh_CFRelease(((struct ctfs *) p)->as); }
static int is_fs(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_FSET; }
struct ctframe { struct cfhdr h; struct cfarr *lines; CGPoint *org; long n; CFRange sr, vis; CGRect box; struct cgpath *path; };
static void frame_fin(void *p) { struct ctframe *f = p; sh_CFRelease(f->lines); free(f->org); sh_CFRelease(f->path); }
static int is_frame(const void *p) { return is_cf(p) && ((const struct cfhdr *) p)->type == T_FRAME; }

static void *sh_CTFramesetterCreateWithAttributedString(const struct cfastr *as) {
    if (!is_astr(as)) return NULL;
    struct ctfs *f = cf_newt(sizeof(*f), fs_fin, T_FSET);
    if (f) f->as = sh_CFAttributedStringCreateCopy(NULL, as);
    return f;
}
/* 並べる。top から下へ。高さ maxh を越える行は入れない。lines・org が NULL なら数えるだけ */
static void layout(const struct cfastr *as, CFRange r, double width, double maxh, struct cfarr *lines, CGPoint **org,
                   long *nl, double *used_h, double *used_w, long *end_out) {
    const uint16_t *u = as->s->u;
    long end = r.loc + r.len, i = r.loc, n = 0, cap = 0;
    double y = 0, mw = 0, prev_after = 0;
    int first_line = 1;
    while (i < end) {
        /* 段落の終わり */
        long pe = i;
        while (pe < end && !is_break(u[pe])) pe++;
        long pnext = pe;
        if (pnext < end) {
            if (u[pnext] == '\r' && pnext + 1 < end && u[pnext + 1] == '\n') pnext += 2;
            else pnext++;
        }
        const struct ctps *ps = dict_get(as->a[i < as->s->n ? i : as->s->n - 1], &k_para);
        if (!is_ps(ps)) ps = NULL;
        int pfirst = 1;
        long s = i;
        do {
            long cnt = s < pe ? fit_line(as, s, pe, width, ps, pfirst) : 0;
            long le = s + cnt;
            /* 段落の最後の行は、改行の文字も行に入れる */
            CFRange lr = {s, (le >= pe ? pnext : le) - s};
            struct ctline *l = line_make(as, lr);
            double asc = l->asc, desc = l->desc, lead = l->lead;
            double lh = asc + desc + lead;
            if (ps) {
                if (ps->mult > 0) lh *= ps->mult;
                if (ps->minh > 0 && lh < ps->minh) lh = ps->minh;
                if (ps->maxh > 0 && lh > ps->maxh) lh = ps->maxh;
                lh += ps->adjust;
            }
            double before = (pfirst && ps && !first_line) ? fmax(ps->before, prev_after) : (pfirst && !first_line ? prev_after : 0);
            double base = y + before + (first_line ? asc : lh - desc);
            if (first_line && ps && ps->mult > 0) base = y + asc * ps->mult;
            if (base + desc > maxh + 0.01 && n > 0) { sh_CFRelease(l); goto out; }
            double x = 0, avail = width;
            if (ps) {
                x = pfirst ? ps->first : ps->head;
                avail = width - x - (ps->tail > 0 ? ps->tail : 0);
                if (ps->tail < 0) avail += ps->tail;
                double lw = l->width - l->trail;
                if (ps->align == 1) x += (avail - lw) / 2;
                else if (ps->align == 2) x += avail - lw;
            }
            if (lines) {
                arr_push(lines, l);
                if (n == cap) { cap = cap ? cap * 2 : 16; *org = realloc(*org, sizeof(CGPoint) * (size_t) cap); }
                (*org)[n].x = x;
                (*org)[n].y = -base;
            }
            n++;
            mw = fmax(mw, x + l->width - l->trail);
            y = base + desc;
            if (!first_line && !pfirst) { /* そのまま */ }
            sh_CFRelease(l);
            first_line = 0;
            pfirst = 0;
            s = le;
            if (end_out) *end_out = lr.loc + lr.len;
        } while (s < pe);
        prev_after = ps ? ps->after : 0;
        i = pnext;
        if (end_out) *end_out = i;
    }
out:
    if (nl) *nl = n;
    if (used_h) *used_h = y;
    if (used_w) *used_w = mw;
}
static void *sh_CTFramesetterCreateFrame(const struct ctfs *fs, CFRange r, const struct cgpath *path, const void *attrs) {
    (void) attrs;
    if (!is_fs(fs)) return NULL;
    struct ctframe *f = cf_newt(sizeof(*f), frame_fin, T_FRAME);
    if (!f) return NULL;
    long total = fs->as->s->n;
    if (r.len == 0) r.len = total - r.loc;
    if (r.loc < 0 || r.loc + r.len > total) { r.loc = 0; r.len = total; }
    f->sr = r;
    f->box = is_path(path) ? path_bbox(path) : rect_zero;
    if (is_null(f->box)) f->box = rect_zero;
    f->path = is_path(path) ? cf_retain(path) : NULL;
    f->lines = arr_new(1);
    long e = r.loc;
    layout(fs->as, r, f->box.s.w, f->box.s.h, f->lines, &f->org, &f->n, NULL, NULL, &e);
    for (long i = 0; i < f->n; i++) f->org[i].y += f->box.s.h;
    f->vis.loc = r.loc;
    f->vis.len = (f->n ? e : r.loc) - r.loc;
    return f;
}
static CGSize sh_CTFramesetterSuggestFrameSizeWithConstraints(const struct ctfs *fs, CFRange r, const void *attrs, CGSize cons, CFRange *fit) {
    (void) attrs;
    CGSize z = {0, 0};
    if (!is_fs(fs)) return z;
    long total = fs->as->s->n;
    if (r.len == 0) r.len = total - r.loc;
    double w = cons.w <= 0 || cons.w > 1e15 ? 1e15 : cons.w, h = cons.h <= 0 || cons.h > 1e15 ? 1e15 : cons.h;
    double uh = 0, uw = 0;
    long e = r.loc, n = 0;
    layout(fs->as, r, w, h, NULL, NULL, &n, &uh, &uw, &e);
    if (fit) { fit->loc = r.loc; fit->len = e - r.loc; }
    z.w = ceil(uw);
    z.h = ceil(uh);
    return z;
}
static const void *sh_CTFramesetterGetTypesetter(const struct ctfs *fs) { return fs; }
static void *sh_CTTypesetterCreateWithAttributedString(const struct cfastr *as) { return sh_CTFramesetterCreateWithAttributedString(as); }
static long sh_CTTypesetterSuggestLineBreak(const struct ctfs *ts, long start, double width) {
    if (!is_fs(ts) || start < 0 || start >= ts->as->s->n) return 0;
    const uint16_t *u = ts->as->s->u;
    long pe = start;
    while (pe < ts->as->s->n && !is_break(u[pe])) pe++;
    if (pe == start) return 1;
    long n = fit_line(ts->as, start, pe, width, NULL, 0);
    if (start + n == pe && pe < ts->as->s->n) n++;
    return n;
}
static long sh_CTTypesetterSuggestClusterBreak(const struct ctfs *ts, long start, double width) { return sh_CTTypesetterSuggestLineBreak(ts, start, width); }
static void *sh_CTTypesetterCreateLine(const struct ctfs *ts, CFRange r) {
    if (!is_fs(ts)) return NULL;
    if (r.len == 0) r.len = ts->as->s->n - r.loc;
    if (r.loc < 0 || r.loc + r.len > ts->as->s->n) return NULL;
    return line_make(ts->as, r);
}
static const void *sh_CTFrameGetLines(const struct ctframe *f) { return is_frame(f) ? f->lines : NULL; }
static void sh_CTFrameGetLineOrigins(const struct ctframe *f, CFRange r, CGPoint *o) {
    if (!is_frame(f) || !o) return;
    long n = r.len ? r.len : f->n - r.loc;
    for (long i = 0; i < n && r.loc + i < f->n; i++) o[i] = f->org[r.loc + i];
}
static CFRange sh_CTFrameGetVisibleStringRange(const struct ctframe *f) { CFRange z = {0, 0}; return is_frame(f) ? f->vis : z; }
static CFRange sh_CTFrameGetStringRange(const struct ctframe *f) { CFRange z = {0, 0}; return is_frame(f) ? f->sr : z; }
static const void *sh_CTFrameGetPath(const struct ctframe *f) { return is_frame(f) ? f->path : NULL; }
static const void *sh_CTFrameGetFrameAttributes(const struct ctframe *f) { (void) f; return NULL; }
static void sh_CTFrameDraw(const struct ctframe *f, struct cgctx *c) {
    if (!is_frame(f) || !is_cf(c)) return;
    for (long i = 0; i < f->n; i++) {
        sh_CGContextSetTextPosition(c, f->box.o.x + f->org[i].x, f->box.o.y + f->org[i].y);
        line_draw(f->lines->v[i], c, 0);
    }
}
static long tid_fs(void) { return T_FSET; }
static long tid_frame(void) { return T_FRAME; }

#define CT_ENTRIES \
    S("_CGPathCreateMutable", sh_CGPathCreateMutable), S("_CGPathCreateCopy", sh_CGPathCreateCopy), \
    S("_CGPathCreateMutableCopy", sh_CGPathCreateMutableCopy), \
    S("_CGPathCreateCopyByTransformingPath", sh_CGPathCreateCopyByTransformingPath), \
    S("_CGPathCreateMutableCopyByTransformingPath", sh_CGPathCreateMutableCopyByTransformingPath), \
    S("_CGPathMoveToPoint", sh_CGPathMoveToPoint), S("_CGPathAddLineToPoint", sh_CGPathAddLineToPoint), \
    S("_CGPathAddQuadCurveToPoint", sh_CGPathAddQuadCurveToPoint), S("_CGPathAddCurveToPoint", sh_CGPathAddCurveToPoint), \
    S("_CGPathCloseSubpath", sh_CGPathCloseSubpath), S("_CGPathAddRect", sh_CGPathAddRect), S("_CGPathAddRects", sh_CGPathAddRects), \
    S("_CGPathAddLines", sh_CGPathAddLines), S("_CGPathAddArc", sh_CGPathAddArc), S("_CGPathAddRelativeArc", sh_CGPathAddRelativeArc), \
    S("_CGPathAddArcToPoint", sh_CGPathAddArcToPoint), S("_CGPathAddEllipseInRect", sh_CGPathAddEllipseInRect), \
    S("_CGPathAddRoundedRect", sh_CGPathAddRoundedRect), S("_CGPathAddPath", sh_CGPathAddPath), \
    S("_CGPathCreateWithRect", sh_CGPathCreateWithRect), S("_CGPathCreateWithEllipseInRect", sh_CGPathCreateWithEllipseInRect), \
    S("_CGPathCreateWithRoundedRect", sh_CGPathCreateWithRoundedRect), S("_CGPathIsEmpty", sh_CGPathIsEmpty), \
    S("_CGPathGetBoundingBox", sh_CGPathGetBoundingBox), S("_CGPathGetPathBoundingBox", sh_CGPathGetBoundingBox), \
    S("_CGPathGetCurrentPoint", sh_CGPathGetCurrentPoint), S("_CGPathIsRect", sh_CGPathIsRect), S("_CGPathApply", sh_CGPathApply), \
    S("_CGPathEqualToPath", sh_CGPathEqualToPath), S("_CGPathContainsPoint", sh_CGPathContainsPoint), \
    S("_CGPathRelease", sh_CFRelease), S("_CGPathRetain", sh_CFRetain), S("_CGContextAddPath", sh_CGContextAddPath), \
    S("_CGFontCreateWithFontName", sh_CGFontCreateWithFontName), S("_CGFontCreateWithDataProvider", sh_CGFontCreateWithDataProvider), \
    S("_CGFontGetUnitsPerEm", sh_CGFontGetUnitsPerEm), S("_CGFontGetNumberOfGlyphs", sh_CGFontGetNumberOfGlyphs), \
    S("_CGFontGetAscent", sh_CGFontGetAscent), S("_CGFontGetDescent", sh_CGFontGetDescent), S("_CGFontGetLeading", sh_CGFontGetLeading), \
    S("_CGFontGetCapHeight", sh_CGFontGetCapHeight), S("_CGFontGetXHeight", sh_CGFontGetXHeight), \
    S("_CGFontGetItalicAngle", sh_CGFontGetItalicAngle), S("_CGFontGetFontBBox", sh_CGFontGetFontBBox), \
    S("_CGFontGetGlyphAdvances", sh_CGFontGetGlyphAdvances), S("_CGFontGetGlyphBBoxes", sh_CGFontGetGlyphBBoxes), \
    S("_CGFontCopyPostScriptName", sh_CGFontCopyPostScriptName), S("_CGFontCopyFullName", sh_CGFontCopyFullName), \
    S("_CGFontRelease", sh_CFRelease), S("_CGFontRetain", sh_CFRetain), \
    S("_CGContextSetFont", sh_CGContextSetFont), S("_CGContextSetFontSize", sh_CGContextSetFontSize), \
    S("_CGContextSelectFont", sh_CGContextSelectFont), S("_CGContextSetTextMatrix", sh_CGContextSetTextMatrix), \
    S("_CGContextGetTextMatrix", sh_CGContextGetTextMatrix), S("_CGContextSetTextPosition", sh_CGContextSetTextPosition), \
    S("_CGContextGetTextPosition", sh_CGContextGetTextPosition), S("_CGContextSetTextDrawingMode", sh_CGContextSetTextDrawingMode), \
    S("_CGContextSetCharacterSpacing", sh_CGContextSetCharacterSpacing), S("_CGContextShowGlyphs", sh_CGContextShowGlyphs), \
    S("_CGContextShowGlyphsAtPoint", sh_CGContextShowGlyphsAtPoint), \
    S("_CGContextShowGlyphsWithAdvances", sh_CGContextShowGlyphsWithAdvances), \
    S("_CGContextShowGlyphsAtPositions", sh_CGContextShowGlyphsAtPositions), S("_CGContextShowText", sh_CGContextShowText), \
    S("_CGContextShowTextAtPoint", sh_CGContextShowTextAtPoint), \
    S("_kCTFontAttributeName", &k_font_p), S("_kCTForegroundColorAttributeName", &k_fg_p), \
    S("_kCTForegroundColorFromContextAttributeName", &k_fgctx_p), S("_kCTKernAttributeName", &k_kern_p), \
    S("_kCTUnderlineStyleAttributeName", &k_ul_p), S("_kCTUnderlineColorAttributeName", &k_ulcol_p), \
    S("_kCTParagraphStyleAttributeName", &k_para_p), S("_kCTStrokeWidthAttributeName", &k_strokew_p), \
    S("_kCTStrokeColorAttributeName", &k_strokec_p), S("_kCTLigatureAttributeName", &k_lig_p), \
    S("_kCTSuperscriptAttributeName", &k_sup_p), S("_kCTLanguageAttributeName", &k_lang_p), \
    S("_kCTVerticalFormsAttributeName", &k_vert_p), S("_kCTBackgroundColorAttributeName", &k_bg_p), \
    S("_kCTBaselineOffsetAttributeName", &k_baseoff_p), \
    S("_kCTFontNameAttribute", &k_fname_p), S("_kCTFontFamilyNameAttribute", &k_ffam_p), S("_kCTFontSizeAttribute", &k_fsize_p), \
    S("_kCTFontDisplayNameAttribute", &k_fdisp_p), S("_kCTFontStyleNameAttribute", &k_fstyle_p), \
    S("_kCTFontTraitsAttribute", &k_ftraits_p), S("_kCTFontSymbolicTrait", &k_fsym_p), S("_kCTFontWeightTrait", &k_fweight_p), \
    S("_kCTFontURLAttribute", &k_furl_p), S("_kCTFontMatrixAttribute", &k_fmatrix_p), \
    S("_kCTFontFamilyNameKey", &k_nfam_p), S("_kCTFontFullNameKey", &k_nfull_p), S("_kCTFontPostScriptNameKey", &k_nps_p), \
    S("_kCTFontStyleNameKey", &k_nstyle_p), \
    S("_CTFontGetTypeID", tid_ctfont), S("_CTLineGetTypeID", tid_line), S("_CTRunGetTypeID", tid_run), \
    S("_CTFramesetterGetTypeID", tid_fs), S("_CTFrameGetTypeID", tid_frame), \
    S("_CTFontCreateWithName", sh_CTFontCreateWithName), S("_CTFontCreateWithNameAndOptions", sh_CTFontCreateWithNameAndOptions), \
    S("_CTFontCreateUIFontForLanguage", sh_CTFontCreateUIFontForLanguage), \
    S("_CTFontCreateCopyWithAttributes", sh_CTFontCreateCopyWithAttributes), \
    S("_CTFontCreateCopyWithSymbolicTraits", sh_CTFontCreateCopyWithSymbolicTraits), \
    S("_CTFontCreateCopyWithFamily", sh_CTFontCreateCopyWithFamily), \
    S("_CTFontCreateWithGraphicsFont", sh_CTFontCreateWithGraphicsFont), S("_CTFontCopyGraphicsFont", sh_CTFontCopyGraphicsFont), \
    S("_CTFontGetSize", sh_CTFontGetSize), S("_CTFontGetMatrix", sh_CTFontGetMatrix), S("_CTFontGetAscent", sh_CTFontGetAscent), \
    S("_CTFontGetDescent", sh_CTFontGetDescent), S("_CTFontGetLeading", sh_CTFontGetLeading), \
    S("_CTFontGetCapHeight", sh_CTFontGetCapHeight), S("_CTFontGetXHeight", sh_CTFontGetXHeight), \
    S("_CTFontGetUnderlinePosition", sh_CTFontGetUnderlinePosition), \
    S("_CTFontGetUnderlineThickness", sh_CTFontGetUnderlineThickness), S("_CTFontGetSlantAngle", sh_CTFontGetSlantAngle), \
    S("_CTFontGetUnitsPerEm", sh_CTFontGetUnitsPerEm), S("_CTFontGetGlyphCount", sh_CTFontGetGlyphCount), \
    S("_CTFontGetBoundingBox", sh_CTFontGetBoundingBox), S("_CTFontGetSymbolicTraits", sh_CTFontGetSymbolicTraits), \
    S("_CTFontCopyPostScriptName", sh_CTFontCopyPostScriptName), S("_CTFontCopyFamilyName", sh_CTFontCopyFamilyName), \
    S("_CTFontCopyFullName", sh_CTFontCopyFullName), S("_CTFontCopyDisplayName", sh_CTFontCopyFullName), \
    S("_CTFontCopyName", sh_CTFontCopyName), S("_CTFontCopyLocalizedName", sh_CTFontCopyName), \
    S("_CTFontGetGlyphsForCharacters", sh_CTFontGetGlyphsForCharacters), \
    S("_CTFontGetAdvancesForGlyphs", sh_CTFontGetAdvancesForGlyphs), \
    S("_CTFontGetBoundingRectsForGlyphs", sh_CTFontGetBoundingRectsForGlyphs), \
    S("_CTFontGetOpticalBoundsForGlyphs", sh_CTFontGetBoundingRectsForGlyphs), \
    S("_CTFontCreatePathForGlyph", sh_CTFontCreatePathForGlyph), S("_CTFontDrawGlyphs", sh_CTFontDrawGlyphs), \
    S("_CTFontCreateForString", sh_CTFontCreateForString), S("_CTFontCopyFontDescriptor", sh_CTFontCopyFontDescriptor), \
    S("_CTFontCopyAttribute", sh_CTFontCopyAttribute), \
    S("_CTFontDescriptorCreateWithAttributes", sh_CTFontDescriptorCreateWithAttributes), \
    S("_CTFontDescriptorCreateWithNameAndSize", sh_CTFontDescriptorCreateWithNameAndSize), \
    S("_CTFontDescriptorCopyAttribute", sh_CTFontDescriptorCopyAttribute), \
    S("_CTFontDescriptorCopyAttributes", sh_CTFontDescriptorCopyAttributes), \
    S("_CTFontDescriptorCreateCopyWithAttributes", sh_CTFontDescriptorCreateCopyWithAttributes), \
    S("_CTFontCreateWithFontDescriptor", sh_CTFontCreateWithFontDescriptor), \
    S("_CTFontManagerRegisterFontsForURL", sh_CTFontManagerRegisterFontsForURL), \
    S("_CTFontManagerUnregisterFontsForURL", sh_CTFontManagerUnregisterFontsForURL), \
    S("_CTFontManagerCreateFontDescriptorsFromURL", sh_CTFontManagerCreateFontDescriptorsFromURL), \
    S("_CTFontManagerCopyAvailablePostScriptNames", sh_CTFontManagerCopyAvailablePostScriptNames), \
    S("_CTParagraphStyleCreate", sh_CTParagraphStyleCreate), \
    S("_CTParagraphStyleGetValueForSpecifier", sh_CTParagraphStyleGetValueForSpecifier), \
    S("_CTLineCreateWithAttributedString", sh_CTLineCreateWithAttributedString), S("_CTLineDraw", sh_CTLineDraw), \
    S("_CTLineGetTypographicBounds", sh_CTLineGetTypographicBounds), \
    S("_CTLineGetTrailingWhitespaceWidth", sh_CTLineGetTrailingWhitespaceWidth), \
    S("_CTLineGetGlyphCount", sh_CTLineGetGlyphCount), S("_CTLineGetGlyphRuns", sh_CTLineGetGlyphRuns), \
    S("_CTLineGetStringRange", sh_CTLineGetStringRange), S("_CTLineGetImageBounds", sh_CTLineGetImageBounds), \
    S("_CTLineGetOffsetForStringIndex", sh_CTLineGetOffsetForStringIndex), \
    S("_CTLineGetStringIndexForPosition", sh_CTLineGetStringIndexForPosition), \
    S("_CTLineGetPenOffsetForFlush", sh_CTLineGetPenOffsetForFlush), \
    S("_CTLineCreateTruncatedLine", sh_CTLineCreateTruncatedLine), S("_CTLineCreateJustifiedLine", sh_CTLineCreateJustifiedLine), \
    S("_CTRunGetGlyphCount", sh_CTRunGetGlyphCount), S("_CTRunGetAttributes", sh_CTRunGetAttributes), \
    S("_CTRunGetStatus", sh_CTRunGetStatus), S("_CTRunGetGlyphsPtr", sh_CTRunGetGlyphsPtr), \
    S("_CTRunGetPositionsPtr", sh_CTRunGetPositionsPtr), S("_CTRunGetAdvancesPtr", sh_CTRunGetAdvancesPtr), \
    S("_CTRunGetStringIndicesPtr", sh_CTRunGetStringIndicesPtr), S("_CTRunGetStringRange", sh_CTRunGetStringRange), \
    S("_CTRunGetTextMatrix", sh_CTRunGetTextMatrix), S("_CTRunGetGlyphs", sh_CTRunGetGlyphs), \
    S("_CTRunGetPositions", sh_CTRunGetPositions), S("_CTRunGetAdvances", sh_CTRunGetAdvances), \
    S("_CTRunGetStringIndices", sh_CTRunGetStringIndices), S("_CTRunGetTypographicBounds", sh_CTRunGetTypographicBounds), \
    S("_CTRunDraw", sh_CTRunDraw), \
    S("_CTFramesetterCreateWithAttributedString", sh_CTFramesetterCreateWithAttributedString), \
    S("_CTFramesetterCreateFrame", sh_CTFramesetterCreateFrame), \
    S("_CTFramesetterSuggestFrameSizeWithConstraints", sh_CTFramesetterSuggestFrameSizeWithConstraints), \
    S("_CTFramesetterGetTypesetter", sh_CTFramesetterGetTypesetter), \
    S("_CTTypesetterCreateWithAttributedString", sh_CTTypesetterCreateWithAttributedString), \
    S("_CTTypesetterSuggestLineBreak", sh_CTTypesetterSuggestLineBreak), \
    S("_CTTypesetterSuggestClusterBreak", sh_CTTypesetterSuggestClusterBreak), \
    S("_CTTypesetterCreateLine", sh_CTTypesetterCreateLine), \
    S("_CTFrameGetLines", sh_CTFrameGetLines), S("_CTFrameGetLineOrigins", sh_CTFrameGetLineOrigins), \
    S("_CTFrameGetVisibleStringRange", sh_CTFrameGetVisibleStringRange), S("_CTFrameGetStringRange", sh_CTFrameGetStringRange), \
    S("_CTFrameGetPath", sh_CTFrameGetPath), S("_CTFrameGetFrameAttributes", sh_CTFrameGetFrameAttributes), \
    S("_CTFrameDraw", sh_CTFrameDraw),
