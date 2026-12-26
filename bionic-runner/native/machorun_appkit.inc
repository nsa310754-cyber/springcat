/*
 * machorun の AppKit の一部 (machorun_fw.c の中に入れて使う)。中身はすべて自作。
 * 窓 (NSWindow) を Bionic Runner の画面 (DisplayServer: BR_DISPLAY) に描いて送る。
 * 窓の上の帯 (題名と × ボタン) は、こちらで考えた形 (Mac の形ではない)。
 * 入っているもの: NSApplication・NSWindow・NSView・NSControl・NSButton・NSTextField・NSSlider・
 * NSImageView・NSProgressIndicator・NSTextView (かんたん)・NSScrollView (かんたん)・NSStackView (かんたん)・
 * NSColor・NSFont・NSBezierPath・NSImage・NSBitmapImageRep・NSGraphicsContext・NSEvent・NSMenu・
 * NSAlert・NSScreen・NSCursor・NSViewController・NSWindowController・NSAffineTransform・NSPasteboard など。
 * nib・storyboard は読めない。キーの中身は、どこにも書き出さない (ログにも出さない)。
 */

#define B(v) (((int) (v)) & 0xff)
static double ak_scale_max = 2;
#define TITLE_H 28.0

/* ---------------------------------------------------------------- 物の形 */

struct oresp { void *isa; void *next; };
struct owin;
struct oview {
    void *isa; void *next;
    NSRect frame, bounds;
    struct oview *super;
    struct cfarr *subs;
    struct owin *win;
    int hidden, needs, wants_layer, autoresize, kind;
    long tag;
    double alpha;
    struct cfarr *tracking;
    /* 部品 (control) */
    void *target; SEL action;
    int enabled, state, highlighted, continuous, align, bezel, btype, editable, selectable, bordered, bezeled;
    int draws_bg, secure, wraps, is_default, vertical, indeterminate, spacing_set;
    void *str, *font, *text_color, *bg_color, *placeholder, *image, *key_equiv, *delegate, *tooltip;
    double dval, minv, maxv, spacing;
    void *vc;
    long img_scaling;
};
enum { KV_VIEW, KV_BUTTON, KV_TEXT, KV_SLIDER, KV_IMAGE, KV_PROGRESS, KV_TEXTVIEW, KV_SCROLL, KV_STACK, KV_BOX };
struct owin {
    void *isa; void *next;
    NSRect frame;
    struct oview *content;
    void *title, *delegate;
    unsigned long style;
    int visible, released_when_closed, accepts_moved, closed, is_panel;
    long level, num;
    void *first, *bg, *wc, *vc, *initial_first, *mouse_target, *hover;
    NSSize minsz;
};
struct oapp { void *isa; void *next; void *delegate; void *main_menu; int running, stop, in_modal; long modal_code; void *modal_win; long policy; void *cur_event; void *win_menu; };
struct ocolor { void *isa; double c[4]; void *cg; };
struct obez { void *isa; struct cgpath *p; double lw; int eo, cap, join; NSPoint cur; };
struct oimage { void *isa; struct cgimage *cg; NSSize size; struct cgctx *focus; void *name, *handler; int handler_flipped, tmpl; void *saved; };
struct orep { void *isa; struct cgimage *cg; uint8_t *data; long w, h; struct cgctx *ctx; };
struct ogctx { void *isa; struct cgctx *cg; int flipped; };
struct oevent { void *isa; long type; NSPoint loc; struct owin *win; unsigned long flags; double ts; void *chars, *chars_ign; unsigned short key; long clicks; double dx, dy; int repeat; long subtype, d1, d2; };
struct omenu { void *isa; void *title; struct cfarr *items; void *delegate; int autoenable; };
struct omitem { void *isa; void *title; SEL action; void *target; void *key; unsigned long mask; void *submenu; long tag; int state, enabled, hidden, sep; void *rep; void *image; };
struct oalert { void *isa; void *msg, *info; struct cfarr *buttons; long style; void *accessory; void *icon; long result; };
struct ovc { void *isa; void *next; void *view; void *title; void *rep; NSSize pref; void *nib; };
struct owc { void *isa; void *next; struct owin *win; void *vc; void *owner; };
struct otrack { void *isa; NSRect rect; unsigned long opts; void *owner; void *info; };
struct oat { void *isa; CGAT t; };
struct oshadow { void *isa; NSSize off; double blur; void *color; };

static ocls *C_NSResponder, *C_NSView, *C_NSControl, *C_NSButton, *C_NSTextField, *C_NSSecureTextField, *C_NSSlider,
    *C_NSImageView, *C_NSProgress, *C_NSTextView, *C_NSScrollView, *C_NSStackView, *C_NSBox, *C_NSWindow, *C_NSPanel,
    *C_NSApplication, *C_NSColor, *C_NSBezierPath, *C_NSImage, *C_NSBitmapImageRep, *C_NSGraphicsContext, *C_NSEvent,
    *C_NSMenu, *C_NSMenuItem, *C_NSAlert, *C_NSScreen, *C_NSCursor, *C_NSViewController, *C_NSWindowController,
    *C_NSTrackingArea, *C_NSAffineTransform, *C_NSShadow, *C_NSPasteboard, *C_NSOpenPanel, *C_NSSavePanel,
    *C_NSWorkspace, *C_NSClipView;

static struct oapp *NSApp_v;
static void *NSApp_sym[1];
static struct cfarr *ak_windows; /* 後ろから前の順 */
static int ak_dirty;
static long ak_next_num = 1;

static SEL s_mouseDown, s_mouseUp, s_mouseDragged, s_mouseMoved, s_mouseEntered, s_mouseExited, s_keyDown, s_keyUp,
    s_flagsChanged, s_hitTest, s_isFlipped, s_acceptsFirstResponder, s_becomeFirstResponder, s_resignFirstResponder,
    s_scrollWheel, s_rightMouseDown, s_rightMouseUp, s_viewDidMoveToWindow, s_viewWillMoveToWindow, s_layout,
    s_sendEvent, s_performKeyEquivalent, s_insertText, s_doCommandBySelector, s_viewDidLoad, s_loadView,
    s_updateTrackingAreas, s_isOpaque, s_drawInteriorWithFrame;

/* 送り先が知っていれば呼ぶ */
static void *dcall0(void *o, const char *sel) { SEL s = sel_intern(sel); return o && responds(o, s) ? call0(o, s) : NULL; }
static void *dcall1(void *o, const char *sel, const void *a) { SEL s = sel_intern(sel); return o && responds(o, s) ? call1(o, s, a) : NULL; }
static int dhas(void *o, const char *sel) { return o && responds(o, sel_intern(sel)); }
static void dset(void **slot, void *v) { void *old = *slot; *slot = objc_retain(v); objc_release(old); }
static void ak_wake_dirty(void) { ak_dirty = 1; if (!is_main_thread()) rl_wake(); }

/* ---------------------------------------------------------------- 色 */

static void *color_make(double r, double g, double b, double a) {
    struct ocolor *c = class_createInstance_(C_NSColor, 0);
    c->c[0] = r; c->c[1] = g; c->c[2] = b; c->c[3] = a;
    return c;
}
static int nscolor_get(const void *k, double *d) {
    if (!k || obj_kind(k) != K_OBJ || !cls_is_sub(obj_class(k), C_NSColor)) return 0;
    memcpy(d, ((const struct ocolor *) k)->c, sizeof(double) * 4);
    return 1;
}
static void col_or(const void *k, double *d, double r, double g, double b, double a) {
    if (!nscolor_get(k, d) && !(k && cf_type(k) == T_COLOR && (color_to(d, k), 1))) { d[0] = r; d[1] = g; d[2] = b; d[3] = a; }
}
#define CDEF(name, r, g, b, a) static void *cl_##name(void *c, SEL s) { (void) c; (void) s; return ar(color_make(r, g, b, a)); }
CDEF(black, 0, 0, 0, 1) CDEF(white, 1, 1, 1, 1) CDEF(red, 1, 0, 0, 1) CDEF(green, 0, 1, 0, 1) CDEF(blue, 0, 0, 1, 1)
CDEF(gray, .5, .5, .5, 1) CDEF(lightGray, 2. / 3, 2. / 3, 2. / 3, 1) CDEF(darkGray, 1. / 3, 1. / 3, 1. / 3, 1) CDEF(clear, 0, 0, 0, 0)
CDEF(yellow, 1, 1, 0, 1) CDEF(orange, 1, .5, 0, 1) CDEF(purple, .5, 0, .5, 1) CDEF(brown, .6, .4, .2, 1) CDEF(cyan, 0, 1, 1, 1)
CDEF(magenta, 1, 0, 1, 1) CDEF(sysRed, 1, .23, .19, 1) CDEF(sysGreen, .2, .78, .35, 1) CDEF(sysBlue, 0, .48, 1, 1)
CDEF(sysOrange, 1, .58, 0, 1) CDEF(sysYellow, 1, .8, 0, 1) CDEF(sysPurple, .69, .32, .87, 1) CDEF(sysPink, 1, .18, .33, 1)
CDEF(sysTeal, .35, .78, .98, 1) CDEF(sysIndigo, .35, .34, .84, 1) CDEF(sysBrown, .64, .52, .37, 1) CDEF(sysGray, .56, .56, .58, 1)
CDEF(winBg, .93, .93, .93, 1) CDEF(ctlBg, 1, 1, 1, 1) CDEF(label, 0, 0, 0, .85) CDEF(label2, 0, 0, 0, .5) CDEF(label3, 0, 0, 0, .26)
CDEF(ctl, 1, 1, 1, 1) CDEF(sep, 0, 0, 0, .1) CDEF(accent, 0, .48, 1, 1) CDEF(selBg, .7, .84, 1, 1)
static void *cl_rgba(void *c, SEL s, double r, double g, double b, double a) { (void) c; (void) s; return ar(color_make(r, g, b, a)); }
static void *cl_white_a(void *c, SEL s, double w, double a) { (void) c; (void) s; return ar(color_make(w, w, w, a)); }
static void hsb_rgb(double h, double s, double v, double *r, double *g, double *b) {
    h = fmod(h, 1.0) * 6;
    if (h < 0) h += 6;
    int i = (int) h;
    double f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    switch (i) {
        case 0: *r = v; *g = t; *b = p; break;
        case 1: *r = q; *g = v; *b = p; break;
        case 2: *r = p; *g = v; *b = t; break;
        case 3: *r = p; *g = q; *b = v; break;
        case 4: *r = t; *g = p; *b = v; break;
        default: *r = v; *g = p; *b = q; break;
    }
}
static void *cl_hsba(void *c, SEL s, double h, double sa, double v, double a) {
    (void) c; (void) s;
    double r, g, b;
    hsb_rgb(h, sa, v, &r, &g, &b);
    return ar(color_make(r, g, b, a));
}
static void *cl_cg(void *c, SEL s, const void *cg) {
    (void) c; (void) s;
    double d[4] = {0, 0, 0, 1};
    if (cf_type(cg) == T_COLOR) color_to(d, cg);
    return ar(color_make(d[0], d[1], d[2], d[3]));
}
static void *cl_pattern(void *c, SEL s, void *img) { (void) img; return cl_winBg(c, s); }
static struct ogctx *cur_gctx(void);
static void col_set_fill(struct ocolor *c, SEL s) { (void) s; struct ogctx *g = cur_gctx(); if (g && g->cg) sh_SetRGBFill(g->cg, c->c[0], c->c[1], c->c[2], c->c[3]); }
static void col_set_stroke(struct ocolor *c, SEL s) { (void) s; struct ogctx *g = cur_gctx(); if (g && g->cg) sh_SetRGBStroke(g->cg, c->c[0], c->c[1], c->c[2], c->c[3]); }
static void col_set(struct ocolor *c, SEL s) { col_set_fill(c, s); col_set_stroke(c, s); }
static void *col_cg(struct ocolor *c, SEL s) {
    (void) s;
    if (!c->cg) c->cg = sh_CGColorCreateGenericRGB(c->c[0], c->c[1], c->c[2], c->c[3]);
    return c->cg;
}
static double col_r(struct ocolor *c, SEL s) { (void) s; return c->c[0]; }
static double col_g(struct ocolor *c, SEL s) { (void) s; return c->c[1]; }
static double col_b(struct ocolor *c, SEL s) { (void) s; return c->c[2]; }
static double col_a(struct ocolor *c, SEL s) { (void) s; return c->c[3]; }
static double col_white(struct ocolor *c, SEL s) { (void) s; return (c->c[0] + c->c[1] + c->c[2]) / 3; }
static void col_getRGBA(struct ocolor *c, SEL s, double *r, double *g, double *b, double *a) {
    (void) s;
    if (r) *r = c->c[0];
    if (g) *g = c->c[1];
    if (b) *b = c->c[2];
    if (a) *a = c->c[3];
}
static void col_getHSBA(struct ocolor *c, SEL s, double *h, double *sa, double *v, double *a) {
    (void) s;
    double r = c->c[0], g = c->c[1], b = c->c[2], mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)), d = mx - mn, hh = 0;
    if (d > 0) {
        if (mx == r) hh = fmod((g - b) / d, 6);
        else if (mx == g) hh = (b - r) / d + 2;
        else hh = (r - g) / d + 4;
        hh /= 6;
        if (hh < 0) hh += 1;
    }
    if (h) *h = hh;
    if (sa) *sa = mx > 0 ? d / mx : 0;
    if (v) *v = mx;
    if (a) *a = c->c[3];
}
static double col_hue(struct ocolor *c, SEL s) { double h; col_getHSBA(c, s, &h, NULL, NULL, NULL); return h; }
static double col_sat(struct ocolor *c, SEL s) { double v; col_getHSBA(c, s, NULL, &v, NULL, NULL); return v; }
static double col_bri(struct ocolor *c, SEL s) { double v; col_getHSBA(c, s, NULL, NULL, &v, NULL); return v; }
static void *col_withAlpha(struct ocolor *c, SEL s, double a) { (void) s; return ar(color_make(c->c[0], c->c[1], c->c[2], a)); }
static void *col_blend(struct ocolor *c, SEL s, double f, struct ocolor *o) {
    (void) s;
    double d[4];
    col_or(o, d, 0, 0, 0, 1);
    return ar(color_make(c->c[0] + (d[0] - c->c[0]) * f, c->c[1] + (d[1] - c->c[1]) * f, c->c[2] + (d[2] - c->c[2]) * f, c->c[3] + (d[3] - c->c[3]) * f));
}
static void *col_highlight(struct ocolor *c, SEL s, double f) { struct ocolor w = {NULL, {1, 1, 1, 1}, NULL}; return col_blend(c, s, f, &w); }
static void *col_shadow(struct ocolor *c, SEL s, double f) { struct ocolor k = {NULL, {0, 0, 0, 1}, NULL}; return col_blend(c, s, f, &k); }
static void *col_self1(void *c, SEL s, void *a) { (void) s; (void) a; return c; }
static void col_dealloc(struct ocolor *c, SEL s) { (void) s; sh_CFRelease(c->cg); objc_dispose(c); }
static long col_isEqual(struct ocolor *c, SEL s, struct ocolor *o) { (void) s; double d[4]; return nscolor_get(o, d) && !memcmp(d, c->c, sizeof(d)); }
static void *col_desc(struct ocolor *c, SEL s) { (void) s; return strf("NSColor rgba(%g, %g, %g, %g)", c->c[0], c->c[1], c->c[2], c->c[3]); }

/* ---------------------------------------------------------------- 文字の形 (NSFont = CTFont) */

CSTR(fn_helv, "Helvetica")
CSTR(fn_helvb, "Helvetica-Bold")
CSTR(fn_mono, "Menlo-Regular")
CSTR(fn_monob, "Menlo-Bold")
static void *font_make(const void *name, double size) { if (size <= 0) size = 13; return sh_CTFontCreateWithName(name, size, NULL); }
static void *nf_system(void *c, SEL s, double sz) { (void) c; (void) s; return ar(font_make(&fn_helv, sz)); }
static void *nf_bold(void *c, SEL s, double sz) { (void) c; (void) s; return ar(font_make(&fn_helvb, sz)); }
static void *nf_weight(void *c, SEL s, double sz, double w) { (void) c; (void) s; return ar(font_make(w >= 0.23 ? &fn_helvb : &fn_helv, sz)); }
static void *nf_mono(void *c, SEL s, double sz, double w) { (void) c; (void) s; return ar(font_make(w >= 0.23 ? &fn_monob : &fn_mono, sz)); }
static void *nf_mono1(void *c, SEL s, double sz) { return nf_mono(c, s, sz, 0); }
static void *nf_named(void *c, SEL s, void *name, double sz) { (void) c; (void) s; return name ? ar(font_make(name, sz)) : NULL; }
static double nf_sysSize(void *c, SEL s) { (void) c; (void) s; return 13; }
static double nf_smallSize(void *c, SEL s) { (void) c; (void) s; return 11; }
static double nf_labelSize(void *c, SEL s) { (void) c; (void) s; return 10; }
static double nf_size(struct ctfont *f, SEL s) { (void) s; return sh_CTFontGetSize(f); }
static void *nf_name(struct ctfont *f, SEL s) { (void) s; return ar(sh_CTFontCopyPostScriptName(f)); }
static void *nf_family(struct ctfont *f, SEL s) { (void) s; return ar(sh_CTFontCopyFamilyName(f)); }
static void *nf_display(struct ctfont *f, SEL s) { (void) s; return ar(sh_CTFontCopyFullName(f)); }
static double nf_asc(struct ctfont *f, SEL s) { (void) s; return sh_CTFontGetAscent(f); }
static double nf_desc(struct ctfont *f, SEL s) { (void) s; return -sh_CTFontGetDescent(f); }
static double nf_lead(struct ctfont *f, SEL s) { (void) s; return sh_CTFontGetLeading(f); }
static double nf_cap(struct ctfont *f, SEL s) { (void) s; return sh_CTFontGetCapHeight(f); }
static double nf_xh(struct ctfont *f, SEL s) { (void) s; return sh_CTFontGetXHeight(f); }
static void *nf_withSize(struct ctfont *f, SEL s, double sz) { (void) s; return ar(sh_CTFontCreateCopyWithAttributes(f, sz, NULL, NULL)); }
static NSRect nf_bbox(struct ctfont *f, SEL s) {
    (void) s;
    double sz = sh_CTFontGetSize(f);
    return (NSRect) {{0, -sh_CTFontGetDescent(f)}, {sz, sh_CTFontGetAscent(f) + sh_CTFontGetDescent(f)}};
}
static void font_set(struct ctfont *f, SEL s) { (void) f; (void) s; }
static double font_lineh(const void *f) {
    if (!is_cf(f)) f = ctfont_default();
    return sh_CTFontGetAscent(f) + sh_CTFontGetDescent(f) + sh_CTFontGetLeading(f);
}

/* ---------------------------------------------------------------- いま描いているところ (NSGraphicsContext) */

static struct { struct ohdr h; struct ogctx g; } gctx_main = {{OHDR_MAGIC, -1, 0, 0}, {NULL, NULL, 0}};
static struct ogctx *gctx_cur;
static struct ogctx *gstack[32];
static int ngstack;
static struct ogctx *cur_gctx(void) { return gctx_cur && gctx_cur->cg ? gctx_cur : NULL; }
static struct cgctx *cur_cg(void) { struct ogctx *g = cur_gctx(); return g ? g->cg : NULL; }
static int cur_flipped(void) { struct ogctx *g = cur_gctx(); return g && g->flipped; }
static void gctx_push(struct ogctx *g) { if (ngstack < 32) gstack[ngstack++] = gctx_cur; gctx_cur = objc_retain(g); }
static void gctx_pop(void) { struct ogctx *o = gctx_cur; gctx_cur = ngstack ? gstack[--ngstack] : NULL; objc_release(o); }
static void *ng_current(void *c, SEL s) { (void) c; (void) s; return cur_gctx(); }
static void ng_setCurrent(void *c, SEL s, struct ogctx *g) { (void) c; (void) s; struct ogctx *o = gctx_cur; gctx_cur = objc_retain(g); objc_release(o); }
static void ng_save(void *c, SEL s) { (void) c; (void) s; if (cur_cg()) sh_CGContextSaveGState(cur_cg()); }
static void ng_restore(void *c, SEL s) { (void) c; (void) s; if (cur_cg()) sh_CGContextRestoreGState(cur_cg()); }
static void *ng_cg(struct ogctx *g, SEL s) { (void) s; return g->cg; }
static long ng_flipped(struct ogctx *g, SEL s) { (void) s; return g->flipped; }
static void ng_setAA(struct ogctx *g, SEL s, int v) { (void) s; if (g->cg) sh_SetAA(g->cg, B(v)); }
static void *ng_withCG(void *c, SEL s, struct cgctx *cg, int flipped) {
    (void) c; (void) s;
    struct ogctx *g = class_createInstance_(C_NSGraphicsContext, 0);
    g->cg = cf_retain(cg);
    g->flipped = B(flipped);
    return ar(g);
}
static void ng_dealloc(struct ogctx *g, SEL s) { (void) s; sh_CFRelease(g->cg); objc_dispose(g); }

/* 塗る (NSRectFill など)。色は [NSColor set] で決めたもの */
static CGRect cgr(NSRect r) { CGRect c; memcpy(&c, &r, sizeof(c)); return c; }
static void sh_NSRectFill(NSRect r) { if (cur_cg()) sh_FillRect(cur_cg(), cgr(r)); }
static void sh_NSRectFillUsingOperation(NSRect r, unsigned long op) {
    struct cgctx *c = cur_cg();
    if (!c) return;
    if (op == 0) sh_ClearRect(c, cgr(r)); /* NSCompositingOperationClear */
    else sh_FillRect(c, cgr(r));
}
static void sh_NSRectFillList(const NSRect *r, long n) { for (long i = 0; i < n; i++) sh_NSRectFill(r[i]); }
static void sh_NSFrameRectWithWidth(NSRect r, double w) {
    struct cgctx *c = cur_cg();
    if (!c) return;
    sh_FillRect(c, (CGRect) {{r.o.x, r.o.y}, {r.s.w, w}});
    sh_FillRect(c, (CGRect) {{r.o.x, r.o.y + r.s.h - w}, {r.s.w, w}});
    sh_FillRect(c, (CGRect) {{r.o.x, r.o.y + w}, {w, r.s.h - 2 * w}});
    sh_FillRect(c, (CGRect) {{r.o.x + r.s.w - w, r.o.y + w}, {w, r.s.h - 2 * w}});
}
static void sh_NSFrameRect(NSRect r) { sh_NSFrameRectWithWidth(r, 1); }
static void sh_NSEraseRect(NSRect r) {
    struct cgctx *c = cur_cg();
    if (!c) return;
    sh_CGContextSaveGState(c);
    sh_SetRGBFill(c, 1, 1, 1, 1);
    sh_FillRect(c, cgr(r));
    sh_CGContextRestoreGState(c);
}
static void sh_NSRectClip(NSRect r) { if (cur_cg()) sh_ClipToRect(cur_cg(), cgr(r)); }
static void sh_NSRectClipList(const NSRect *r, long n) { if (n > 0) sh_NSRectClip(r[0]); }
static void sh_NSBeep(void) {}
static void sh_NSDrawWindowBackground(NSRect r) {
    struct cgctx *c = cur_cg();
    if (!c) return;
    sh_CGContextSaveGState(c);
    sh_SetRGBFill(c, .93, .93, .93, 1);
    sh_FillRect(c, cgr(r));
    sh_CGContextRestoreGState(c);
}

/* ---------------------------------------------------------------- 文字を描く */

static void *dflt_font(void) {
    static void *f;
    if (!f) f = font_make(&fn_helv, 13);
    return f;
}
/* 文字と飾りから飾り付き文字列を作る (足りない飾りは足す) */
static struct cfastr *astr_with(const void *str, const void *font, const void *color, int align, int wrap) {
    struct cfdict *d = dict_new(1);
    dict_set(d, &k_font, font ? font : dflt_font());
    if (color) dict_set(d, &k_nsfg, color);
    if (align >= 0 || !wrap) {
        struct ctps *ps = sh_CTParagraphStyleCreate(NULL, 0);
        ps->align = align >= 0 ? align_from_ns(align) : 4;
        ps->lbmode = wrap ? 0 : 4;
        dict_set(d, &k_para, ps);
        sh_CFRelease(ps);
    }
    struct cfastr *a = astr_new(str ? str : (void *) &cf_empty_str, d);
    sh_CFRelease(d);
    return a;
}
static struct cfastr *astr_attrs(const void *str, const struct cfdict *attrs) {
    struct cfdict *d = is_dict(attrs) ? dict_copy(attrs) : dict_new(1);
    if (!dict_get(d, &k_font)) dict_set(d, &k_font, font_make(&fn_helv, 12)), sh_CFRelease(dict_get(d, &k_font));
    struct cfastr *a = astr_new(str ? str : (void *) &cf_empty_str, d);
    sh_CFRelease(d);
    return a;
}
static NSSize astr_measure(const struct cfastr *as, double maxw) {
    if (!is_astr(as) || as->s->n == 0) {
        const void *f = as && as->s->n ? NULL : dflt_font();
        (void) f;
        return (NSSize) {0, as ? font_lineh(is_astr(as) && as->s->n ? dict_get(as->a[0], &k_font) : dflt_font()) : 0};
    }
    struct ctfs *fs = sh_CTFramesetterCreateWithAttributedString(as);
    CGSize z = sh_CTFramesetterSuggestFrameSizeWithConstraints(fs, (CFRange) {0, 0}, NULL, (CGSize) {maxw, 1e7}, NULL);
    sh_CFRelease(fs);
    return (NSSize) {ceil(z.w), ceil(z.h)};
}
static void astr_draw_rect(const struct cfastr *as, NSRect r) {
    struct cgctx *c = cur_cg();
    if (!c || !is_astr(as) || as->s->n == 0) return;
    sh_CGContextSaveGState(c);
    sh_CGContextSetTextMatrix(c, at_identity);
    CGRect pr;
    if (cur_flipped()) {
        sh_CGContextTranslateCTM(c, r.o.x, r.o.y + r.s.h);
        sh_CGContextScaleCTM(c, 1, -1);
        pr = (CGRect) {{0, 0}, {r.s.w, r.s.h}};
    } else pr = cgr(r);
    struct ctfs *fs = sh_CTFramesetterCreateWithAttributedString(as);
    struct cgpath *p = sh_CGPathCreateWithRect(pr, NULL);
    void *fr = sh_CTFramesetterCreateFrame(fs, (CFRange) {0, 0}, p, NULL);
    sh_CTFrameDraw(fr, c);
    sh_CFRelease(fr);
    sh_CFRelease(p);
    sh_CFRelease(fs);
    sh_CGContextRestoreGState(c);
}
static void astr_draw_at(const struct cfastr *as, NSPoint p) {
    NSSize z = astr_measure(as, 1e6);
    astr_draw_rect(as, (NSRect) {p, {z.w + 1, z.h + 1}});
}
static void ns_str_drawAt(void *s, SEL c, NSPoint p, struct cfdict *a) { (void) c; struct cfastr *x = astr_attrs(s, a); astr_draw_at(x, p); sh_CFRelease(x); }
static void ns_str_drawIn(void *s, SEL c, NSRect r, struct cfdict *a) { (void) c; struct cfastr *x = astr_attrs(s, a); astr_draw_rect(x, r); sh_CFRelease(x); }
static void ns_str_drawWith(void *s, SEL c, NSRect r, unsigned long o, struct cfdict *a, void *ctx) { (void) o; (void) ctx; ns_str_drawIn(s, c, r, a); }
static NSSize ns_str_size(void *s, SEL c, struct cfdict *a) { (void) c; struct cfastr *x = astr_attrs(s, a); NSSize z = astr_measure(x, 1e6); sh_CFRelease(x); return z; }
static NSRect ns_str_bounding(void *s, SEL c, NSSize sz, unsigned long o, struct cfdict *a, void *ctx) {
    (void) c; (void) o; (void) ctx;
    struct cfastr *x = astr_attrs(s, a);
    NSSize z = astr_measure(x, sz.w > 0 ? sz.w : 1e6);
    sh_CFRelease(x);
    return (NSRect) {{0, 0}, z};
}
static void ns_astr_drawAt(struct cfastr *x, SEL c, NSPoint p) { (void) c; astr_draw_at(x, p); }
static void ns_astr_drawIn(struct cfastr *x, SEL c, NSRect r) { (void) c; astr_draw_rect(x, r); }
static NSSize ns_astr_size(struct cfastr *x, SEL c) { (void) c; return astr_measure(x, 1e6); }
static NSRect ns_astr_bounding(struct cfastr *x, SEL c, NSSize sz, unsigned long o) { (void) c; (void) o; return (NSRect) {{0, 0}, astr_measure(x, sz.w > 0 ? sz.w : 1e6)}; }
static NSRect ns_astr_bounding2(struct cfastr *x, SEL c, NSSize sz, unsigned long o, void *ctx) { (void) ctx; return ns_astr_bounding(x, c, sz, o); }

/* 1 行の文字を、四角の中に (たて真ん中・揃えつき) 描く */
static void text_line_in(const void *str, const void *font, const void *color, int align, NSRect r, int wrap) {
    struct cfastr *x = astr_with(str, font, color, align, wrap);
    NSSize z = astr_measure(x, wrap ? r.s.w : 1e6);
    NSRect t = r;
    if (!wrap || z.h < r.s.h) {
        double h = z.h > 0 ? z.h : font_lineh(font);
        if (h > r.s.h) h = r.s.h;
        t.s.h = h + 1;
        double off = floor((r.s.h - h) / 2);
        if (cur_flipped()) t.o.y = r.o.y + off;
        else t.o.y = r.o.y + r.s.h - off - h - 1;
    }
    astr_draw_rect(x, t);
    sh_CFRelease(x);
}

/* ---------------------------------------------------------------- 形 (NSBezierPath) */

static double bez_default_lw = 1;
static void *bez_make(void) { struct obez *b = class_createInstance_(C_NSBezierPath, 0); b->p = sh_CGPathCreateMutable(); b->lw = bez_default_lw; return b; }
static void *nb_path(void *c, SEL s) { (void) c; (void) s; return ar(bez_make()); }
static void *nb_rect(void *c, SEL s, NSRect r) { (void) c; (void) s; struct obez *b = bez_make(); sh_CGPathAddRect(b->p, NULL, cgr(r)); return ar(b); }
static void *nb_oval(void *c, SEL s, NSRect r) { (void) c; (void) s; struct obez *b = bez_make(); sh_CGPathAddEllipseInRect(b->p, NULL, cgr(r)); return ar(b); }
static void *nb_round(void *c, SEL s, NSRect r, double rx, double ry) {
    (void) c; (void) s;
    struct obez *b = bez_make();
    rx = fmin(rx, r.s.w / 2);
    ry = fmin(ry, r.s.h / 2);
    if (rx > 0 && ry > 0) sh_CGPathAddRoundedRect(b->p, NULL, cgr(r), rx, ry);
    else sh_CGPathAddRect(b->p, NULL, cgr(r));
    return ar(b);
}
static void bez_paint(struct obez *b, int mode) {
    struct cgctx *c = cur_cg();
    if (!c) return;
    sh_CGContextSaveGState(c);
    sh_SetLineWidth(c, b->lw);
    sh_BeginPath(c);
    sh_CGContextAddPath(c, b->p);
    if (mode == 2) sh_StrokePath(c);
    else if (b->eo) sh_EOFillPath(c);
    else sh_FillPath(c);
    sh_CGContextRestoreGState(c);
}
static void nb_fill(struct obez *b, SEL s) { (void) s; bez_paint(b, 0); }
static void nb_stroke(struct obez *b, SEL s) { (void) s; bez_paint(b, 2); }
static void nb_addClip(struct obez *b, SEL s) {
    (void) s;
    struct cgctx *c = cur_cg();
    if (!c) return;
    sh_BeginPath(c);
    sh_CGContextAddPath(c, b->p);
    sh_Clip(c);
}
static void nb_fillRect(void *c, SEL s, NSRect r) { (void) c; (void) s; sh_NSRectFill(r); }
static void nb_strokeRect(void *c, SEL s, NSRect r) {
    (void) c; (void) s;
    struct cgctx *g = cur_cg();
    if (!g) return;
    sh_SetLineWidth(g, bez_default_lw);
    sh_StrokeRect(g, cgr(r));
}
static void nb_strokeLine(void *c, SEL s, NSPoint a, NSPoint b) {
    (void) c; (void) s;
    struct cgctx *g = cur_cg();
    if (!g) return;
    sh_SetLineWidth(g, bez_default_lw);
    sh_BeginPath(g);
    sh_MoveToPoint(g, a.x, a.y);
    sh_AddLineToPoint(g, b.x, b.y);
    sh_StrokePath(g);
}
static void nb_setDefaultLW(void *c, SEL s, double w) { (void) c; (void) s; bez_default_lw = w; }
static void nb_move(struct obez *b, SEL s, NSPoint p) { (void) s; sh_CGPathMoveToPoint(b->p, NULL, p.x, p.y); b->cur = p; }
static void nb_line(struct obez *b, SEL s, NSPoint p) { (void) s; sh_CGPathAddLineToPoint(b->p, NULL, p.x, p.y); b->cur = p; }
static void nb_rmove(struct obez *b, SEL s, NSPoint p) { nb_move(b, s, (NSPoint) {b->cur.x + p.x, b->cur.y + p.y}); }
static void nb_rline(struct obez *b, SEL s, NSPoint p) { nb_line(b, s, (NSPoint) {b->cur.x + p.x, b->cur.y + p.y}); }
static void nb_curve(struct obez *b, SEL s, NSPoint p, NSPoint c1, NSPoint c2) {
    (void) s;
    sh_CGPathAddCurveToPoint(b->p, NULL, c1.x, c1.y, c2.x, c2.y, p.x, p.y);
    b->cur = p;
}
static void nb_close(struct obez *b, SEL s) { (void) s; sh_CGPathCloseSubpath(b->p); }
static void nb_appRect(struct obez *b, SEL s, NSRect r) { (void) s; sh_CGPathAddRect(b->p, NULL, cgr(r)); }
static void nb_appOval(struct obez *b, SEL s, NSRect r) { (void) s; sh_CGPathAddEllipseInRect(b->p, NULL, cgr(r)); }
static void nb_appRound(struct obez *b, SEL s, NSRect r, double rx, double ry) { (void) s; sh_CGPathAddRoundedRect(b->p, NULL, cgr(r), fmin(rx, r.s.w / 2), fmin(ry, r.s.h / 2)); }
static void nb_appArcCW(struct obez *b, SEL s, NSPoint c, double r, double a0, double a1, int cw) {
    (void) s;
    double d = M_PI / 180;
    if (b->p->nop == 0) sh_CGPathMoveToPoint(b->p, NULL, c.x + r * cos(a0 * d), c.y + r * sin(a0 * d));
    sh_CGPathAddArc(b->p, NULL, c.x, c.y, r, a0 * d, a1 * d, B(cw));
    b->cur = (NSPoint) {c.x + r * cos(a1 * d), c.y + r * sin(a1 * d)};
}
static void nb_appArc(struct obez *b, SEL s, NSPoint c, double r, double a0, double a1) { nb_appArcCW(b, s, c, r, a0, a1, 0); }
static void nb_appPath(struct obez *b, SEL s, struct obez *o) { (void) s; if (o) sh_CGPathAddPath(b->p, NULL, o->p); }
static void nb_setLW(struct obez *b, SEL s, double w) { (void) s; b->lw = w; }
static double nb_lw(struct obez *b, SEL s) { (void) s; return b->lw; }
static void nb_setWinding(struct obez *b, SEL s, long r) { (void) s; b->eo = r == 1; }
static void nb_setInt(struct obez *b, SEL s, long v) { (void) b; (void) s; (void) v; }
static void nb_setDash(struct obez *b, SEL s, const double *p, long n, double ph) { (void) b; (void) s; (void) p; (void) n; (void) ph; }
static long nb_contains(struct obez *b, SEL s, NSPoint p) { (void) s; return sh_CGPathContainsPoint(b->p, NULL, (CGPoint) {p.x, p.y}, b->eo); }
static NSRect nb_bounds(struct obez *b, SEL s) { (void) s; CGRect r = sh_CGPathGetBoundingBox(b->p); NSRect n; memcpy(&n, &r, sizeof(n)); return n; }
static long nb_empty(struct obez *b, SEL s) { (void) s; return sh_CGPathIsEmpty(b->p); }
static void nb_removeAll(struct obez *b, SEL s) { (void) s; sh_CFRelease(b->p); b->p = sh_CGPathCreateMutable(); }
static NSPoint nb_cur(struct obez *b, SEL s) { (void) s; return b->cur; }
static void nb_transform(struct obez *b, SEL s, struct oat *t) {
    (void) s;
    if (!t) return;
    struct cgpath *n = sh_CGPathCreateMutableCopyByTransformingPath(b->p, &t->t);
    sh_CFRelease(b->p);
    b->p = n;
}
static void *nb_copy(struct obez *b, SEL s, void *z) {
    (void) s; (void) z;
    struct obez *n = bez_make();
    sh_CFRelease(n->p);
    n->p = sh_CGPathCreateMutableCopy(b->p);
    n->lw = b->lw;
    n->eo = b->eo;
    n->cur = b->cur;
    return n;
}
static void *nb_cgpath(struct obez *b, SEL s) { (void) s; return b->p; }
static void nb_dealloc(struct obez *b, SEL s) { (void) s; sh_CFRelease(b->p); objc_dispose(b); }

/* NSAffineTransform */
static void *at_make(CGAT t) { struct oat *a = class_createInstance_(C_NSAffineTransform, 0); a->t = t; return a; }
static void *na_transform(void *c, SEL s) { (void) c; (void) s; return ar(at_make(at_identity)); }
static void *na_init(struct oat *a, SEL s) { (void) s; a->t = at_identity; return a; }
static void na_translate(struct oat *a, SEL s, double x, double y) { (void) s; a->t = at_concat(sh_ATMakeTranslation(x, y), a->t); }
static void na_rotDeg(struct oat *a, SEL s, double d) { (void) s; a->t = at_concat(sh_ATMakeRotation(d * M_PI / 180), a->t); }
static void na_rotRad(struct oat *a, SEL s, double d) { (void) s; a->t = at_concat(sh_ATMakeRotation(d), a->t); }
static void na_scale(struct oat *a, SEL s, double k) { (void) s; a->t = at_concat(sh_ATMakeScale(k, k), a->t); }
static void na_scaleXY(struct oat *a, SEL s, double x, double y) { (void) s; a->t = at_concat(sh_ATMakeScale(x, y), a->t); }
static void na_append(struct oat *a, SEL s, struct oat *b) { (void) s; if (b) a->t = at_concat(a->t, b->t); }
static void na_prepend(struct oat *a, SEL s, struct oat *b) { (void) s; if (b) a->t = at_concat(b->t, a->t); }
static void na_invert(struct oat *a, SEL s) { (void) s; a->t = sh_ATInvert(a->t); }
static NSPoint na_point(struct oat *a, SEL s, NSPoint p) { (void) s; CGPoint q = sh_PointApply((CGPoint) {p.x, p.y}, a->t); return (NSPoint) {q.x, q.y}; }
static NSSize na_size(struct oat *a, SEL s, NSSize p) { (void) s; return (NSSize) {a->t.a * p.w + a->t.c * p.h, a->t.b * p.w + a->t.d * p.h}; }
static void na_concat(struct oat *a, SEL s) { (void) s; if (cur_cg()) sh_CGContextConcatCTM(cur_cg(), a->t); }
static CGAT na_struct(struct oat *a, SEL s) { (void) s; return a->t; }
static void na_setStruct(struct oat *a, SEL s, CGAT t) { (void) s; a->t = t; }
static void *na_copy(struct oat *a, SEL s, void *z) { (void) s; (void) z; return at_make(a->t); }

/* NSShadow (覚えるだけ) */
static void *nsh_init(struct oshadow *o, SEL s) { (void) s; o->off = (NSSize) {0, -3}; o->blur = 0; return o; }
static void nsh_setOff(struct oshadow *o, SEL s, NSSize z) { (void) s; o->off = z; }
static void nsh_setBlur(struct oshadow *o, SEL s, double b) { (void) s; o->blur = b; }
static void nsh_setColor(struct oshadow *o, SEL s, void *c) { (void) s; dset(&o->color, c); }

/* ---------------------------------------------------------------- 絵 (NSImage・NSBitmapImageRep) */

static void *img_make(struct cgimage *cg, NSSize sz) {
    struct oimage *i = class_createInstance_(C_NSImage, 0);
    i->cg = cg;
    i->size = sz.w > 0 ? sz : cg ? (NSSize) {(double) cg->p.w, (double) cg->p.h} : (NSSize) {0, 0};
    return i;
}
static struct cgimage *img_load_data(const struct cfdata *d) {
    if (!is_data(d)) return NULL;
    void *src = sh_CGImageSourceCreateWithData(d, NULL);
    struct cgimage *im = src ? sh_CGImageSourceCreateImageAtIndex(src, 0, NULL) : NULL;
    sh_CFRelease(src);
    return im;
}
static struct cgimage *img_load_path(const char *path) {
    struct cfdata *d = read_all(path, NULL);
    struct cgimage *im = img_load_data(d);
    sh_CFRelease(d);
    return im;
}
static void *img_fill(struct oimage *i, struct cgimage *cg) {
    if (!cg) { objc_release(i); return NULL; }
    i->cg = cg;
    i->size = (NSSize) {(double) cg->p.w, (double) cg->p.h};
    return i;
}
static void *ni_initFile(struct oimage *i, SEL s, void *path) { (void) s; return img_fill(i, img_load_path(str_c(path))); }
static void *ni_initURL(struct oimage *i, SEL s, struct cfurl *u) { (void) s; return img_fill(i, is_url(u) ? img_load_path(u->path) : NULL); }
static void *ni_initData(struct oimage *i, SEL s, struct cfdata *d) { (void) s; return img_fill(i, img_load_data(d)); }
static void *ni_initSize(struct oimage *i, SEL s, NSSize z) { (void) s; i->size = z; return i; }
static void *ni_initCG(struct oimage *i, SEL s, struct cgimage *cg, NSSize z) {
    (void) s;
    i->cg = cf_retain(cg);
    i->size = z.w > 0 ? z : cg ? (NSSize) {(double) cg->p.w, (double) cg->p.h} : (NSSize) {0, 0};
    return i;
}
static struct cfdict *named_images;
static void *ni_named(void *c, SEL s, void *name) {
    (void) c; (void) s;
    if (!name) return NULL;
    if (!named_images) named_images = dict_new(1);
    void *hit = (void *) dict_get(named_images, name);
    if (hit) return hit;
    const char *n = str_c(name);
    const char *exts[] = {NULL, "png", "jpg", "jpeg", "gif", "bmp", "tiff", "tif"};
    char *path = NULL;
    for (size_t k = 0; k < sizeof(exts) / sizeof(exts[0]) && !path; k++) path = find_resource(n, exts[k]);
    if (!path) return NULL;
    struct cgimage *cg = img_load_path(path);
    free(path);
    if (!cg) return NULL;
    struct oimage *i = img_make(cg, (NSSize) {0, 0});
    i->name = objc_retain(name);
    dict_set(named_images, name, i);
    objc_release(i);
    return i;
}
static void *ni_symbol(void *c, SEL s, void *name, void *desc) { (void) c; (void) s; (void) name; (void) desc; return NULL; }
static void *ni_withSizeHandler(void *c, SEL s, NSSize z, int flipped, void *blk) {
    (void) c; (void) s;
    struct oimage *i = img_make(NULL, z);
    i->size = z;
    i->handler = sh_Block_copy(blk);
    i->handler_flipped = B(flipped);
    return ar(i);
}
static NSSize ni_size(struct oimage *i, SEL s) { (void) s; return i->size; }
static void ni_setSize(struct oimage *i, SEL s, NSSize z) { (void) s; i->size = z; }
static long ni_valid(struct oimage *i, SEL s) { (void) s; return i->cg != NULL || i->handler != NULL || i->size.w > 0; }
static void ni_setTemplate(struct oimage *i, SEL s, int v) { (void) s; i->tmpl = B(v); }
static long ni_template(struct oimage *i, SEL s) { (void) s; return i->tmpl; }
static void *ni_name(struct oimage *i, SEL s) { (void) s; return i->name; }
/* 描くための絵 (handler があるなら、ここで描く) */
static struct cgimage *img_cg(struct oimage *i) {
    if (i->cg || !i->handler || i->size.w <= 0 || i->size.h <= 0) return i->cg;
    long w = (long) ceil(i->size.w * ak_scale_max), h = (long) ceil(i->size.h * ak_scale_max);
    void *cs = sh_CGColorSpaceCreateDeviceRGB();
    struct cgctx *c = sh_CGBitmapContextCreate(NULL, (size_t) w, (size_t) h, 8, 0, cs, 1);
    sh_CFRelease(cs);
    if (!c) return NULL;
    sh_CGContextScaleCTM(c, ak_scale_max, ak_scale_max);
    struct ogctx *g = class_createInstance_(C_NSGraphicsContext, 0);
    g->cg = c;
    g->flipped = i->handler_flipped;
    if (g->flipped) { sh_CGContextTranslateCTM(c, 0, i->size.h); sh_CGContextScaleCTM(c, 1, -1); }
    gctx_push(g);
    objc_release(g);
    NSRect r = {{0, 0}, i->size};
    ((signed char (*)(void *, NSRect)) ((struct blk *) i->handler)->invoke)(i->handler, r);
    gctx_pop();
    i->cg = sh_CGBitmapContextCreateImage(c);
    return i->cg;
}
static void img_draw(struct oimage *i, NSRect dst, double frac) {
    struct cgctx *c = cur_cg();
    struct cgimage *cg = i ? img_cg(i) : NULL;
    if (!c || !cg) return;
    sh_CGContextSaveGState(c);
    sh_SetAlpha(c, c->g.alpha * frac);
    if (cur_flipped()) {
        sh_CGContextTranslateCTM(c, dst.o.x, dst.o.y + dst.s.h);
        sh_CGContextScaleCTM(c, 1, -1);
        dst.o.x = dst.o.y = 0;
    }
    sh_DrawImage(c, cgr(dst), cg);
    sh_CGContextRestoreGState(c);
}
static void ni_drawInRect(struct oimage *i, SEL s, NSRect r) { (void) s; img_draw(i, r, 1); }
static void ni_drawInRectFrac(struct oimage *i, SEL s, NSRect r, NSRect from, unsigned long op, double f) { (void) s; (void) from; (void) op; img_draw(i, r, f); }
static void ni_drawInRectFull(struct oimage *i, SEL s, NSRect r, NSRect from, unsigned long op, double f, int rf, void *hints) {
    (void) s; (void) from; (void) op; (void) rf; (void) hints;
    img_draw(i, r, f);
}
static void ni_drawAtPoint(struct oimage *i, SEL s, NSPoint p, NSRect from, unsigned long op, double f) {
    (void) s; (void) from; (void) op;
    img_draw(i, (NSRect) {p, i->size}, f);
}
static void *ni_cgimage(struct oimage *i, SEL s, NSRect *r, void *ctx, void *hints) { (void) s; (void) r; (void) ctx; (void) hints; return img_cg(i); }
static void ni_lockFocus(struct oimage *i, SEL s) {
    (void) s;
    if (i->size.w <= 0 || i->size.h <= 0) return;
    long w = (long) ceil(i->size.w), h = (long) ceil(i->size.h);
    void *cs = sh_CGColorSpaceCreateDeviceRGB();
    struct cgctx *c = sh_CGBitmapContextCreate(NULL, (size_t) w, (size_t) h, 8, 0, cs, 1);
    sh_CFRelease(cs);
    if (!c) return;
    if (i->cg) sh_DrawImage(c, (CGRect) {{0, 0}, {(double) w, (double) h}}, i->cg);
    i->focus = c;
    struct ogctx *g = class_createInstance_(C_NSGraphicsContext, 0);
    g->cg = c;
    gctx_push(g);
    objc_release(g);
}
static void ni_unlockFocus(struct oimage *i, SEL s) {
    (void) s;
    if (!i->focus) return;
    gctx_pop();
    sh_CFRelease(i->cg);
    i->cg = sh_CGBitmapContextCreateImage(i->focus);
    sh_CFRelease(i->focus);
    i->focus = NULL;
}
static struct cfdata *img_encode(struct cgimage *cg, unsigned long type) {
    struct rgba im;
    if (!cg || !rgba_of_image(cg, &im)) return NULL;
    struct cfdata *o = cfdata_make(NULL, 0);
    int ok;
    switch (type) {
        case 0: ok = tiff_encode(&im, o); break;
        case 1: ok = bmp_encode(&im, o); break;
        case 3: im.alpha = 0; ok = jpeg_encode(&im, o, 0.9); break;
        default: ok = png_encode(&im, o); break;
    }
    free(im.p);
    if (!ok) { sh_CFRelease(o); return NULL; }
    return o;
}
static void *ni_tiff(struct oimage *i, SEL s) { (void) s; struct cfdata *d = img_encode(img_cg(i), 0); return d ? ar(d) : NULL; }
static void *rep_make(struct cgimage *cg) {
    struct orep *r = class_createInstance_(C_NSBitmapImageRep, 0);
    r->cg = cg;
    if (cg) { r->w = (long) cg->p.w; r->h = (long) cg->p.h; }
    return r;
}
static void *ni_reps(struct oimage *i, SEL s) {
    (void) s;
    struct cfarr *a = arr_new(1);
    struct cgimage *cg = img_cg(i);
    if (cg) { struct orep *r = rep_make(cf_retain(cg)); arr_push(a, r); objc_release(r); }
    return ar(a);
}
static void ni_addRep(struct oimage *i, SEL s, struct orep *r) {
    (void) s;
    if (!r || i->cg) return;
    if (r->ctx) { r->cg = sh_CGBitmapContextCreateImage(r->ctx); }
    i->cg = cf_retain(r->cg);
    if (i->size.w <= 0) i->size = (NSSize) {(double) r->w, (double) r->h};
}
static void *ni_copy(struct oimage *i, SEL s, void *z) { (void) s; (void) z; struct oimage *n = img_make(cf_retain(img_cg(i)), i->size); return n; }
static void ni_dealloc(struct oimage *i, SEL s) {
    (void) s;
    sh_CFRelease(i->cg);
    sh_CFRelease(i->focus);
    objc_release(i->name);
    if (i->handler) sh_Block_release(i->handler);
    objc_dispose(i);
}
static void *nr_initCG(struct orep *r, SEL s, struct cgimage *cg) { (void) s; r->cg = cf_retain(cg); if (cg) { r->w = (long) cg->p.w; r->h = (long) cg->p.h; } return r; }
static void *nr_initData(struct orep *r, SEL s, struct cfdata *d) {
    (void) s;
    struct cgimage *cg = img_load_data(d);
    if (!cg) { objc_release(r); return NULL; }
    r->cg = cg;
    r->w = (long) cg->p.w;
    r->h = (long) cg->p.h;
    return r;
}
static void *nr_withData(void *c, SEL s, struct cfdata *d) { (void) c; return ar(nr_initData(class_createInstance_(C_NSBitmapImageRep, 0), s, d)); }
static void *nr_initPlanes(struct orep *r, SEL s, uint8_t **planes, long w, long h, long bps, long spp, int alpha, int planar,
                           void *csname, long bpr, long bpp) {
    (void) s; (void) planes; (void) bps; (void) spp; (void) alpha; (void) planar; (void) csname; (void) bpr; (void) bpp;
    if (w <= 0 || h <= 0) { objc_release(r); return NULL; }
    void *cs = sh_CGColorSpaceCreateDeviceRGB();
    r->ctx = sh_CGBitmapContextCreate(NULL, (size_t) w, (size_t) h, 8, 0, cs, 1);
    sh_CFRelease(cs);
    r->w = w;
    r->h = h;
    r->data = r->ctx ? r->ctx->p.data : NULL;
    return r;
}
static struct cgimage *rep_cg(struct orep *r) {
    if (r->ctx) { sh_CFRelease(r->cg); r->cg = sh_CGBitmapContextCreateImage(r->ctx); }
    return r->cg;
}
static void *nr_cg(struct orep *r, SEL s) { (void) s; return rep_cg(r); }
static long nr_w(struct orep *r, SEL s) { (void) s; return r->w; }
static long nr_h(struct orep *r, SEL s) { (void) s; return r->h; }
static NSSize nr_size(struct orep *r, SEL s) { (void) s; return (NSSize) {(double) r->w, (double) r->h}; }
static void *nr_data(struct orep *r, SEL s) { (void) s; return r->data; }
static long nr_bpr(struct orep *r, SEL s) { (void) s; return r->ctx ? (long) r->ctx->p.bpr : r->w * 4; }
static void *nr_rep(struct orep *r, SEL s, unsigned long type, void *props) { (void) s; (void) props; struct cfdata *d = img_encode(rep_cg(r), type); return d ? ar(d) : NULL; }
static void *nr_tiff(struct orep *r, SEL s) { return nr_rep(r, s, 0, NULL); }
static void *nr_colorAt(struct orep *r, SEL s, long x, long y) {
    (void) s;
    struct cgimage *cg = rep_cg(r);
    if (!cg || x < 0 || y < 0 || x >= r->w || y >= r->h) return NULL;
    double c[4];
    pix_read(&cg->p, (size_t) x, (size_t) y, c);
    return ar(color_make(c[0], c[1], c[2], c[3]));
}
static void nr_setColorAt(struct orep *r, SEL s, struct ocolor *col, long x, long y) {
    (void) s;
    if (!r->ctx || x < 0 || y < 0 || x >= r->w || y >= r->h) return;
    double c[4];
    col_or(col, c, 0, 0, 0, 1);
    uint8_t *p = r->ctx->p.data + (size_t) y * r->ctx->p.bpr + (size_t) x * 4;
    for (int k = 0; k < 3; k++) p[k] = (uint8_t) lround(c[k] * c[3] * 255);
    p[3] = (uint8_t) lround(c[3] * 255);
}
static void nr_dealloc(struct orep *r, SEL s) { (void) s; sh_CFRelease(r->cg); sh_CFRelease(r->ctx); objc_dispose(r); }
static void *ng_withRep(void *c, SEL s, struct orep *r) {
    (void) c; (void) s;
    if (!r || !r->ctx) return NULL;
    struct ogctx *g = class_createInstance_(C_NSGraphicsContext, 0);
    g->cg = cf_retain(r->ctx);
    return ar(g);
}

/* ---------------------------------------------------------------- 知らせ (NSEvent) */

enum { EV_LDOWN = 1, EV_LUP = 2, EV_RDOWN = 3, EV_RUP = 4, EV_MOVED = 5, EV_LDRAG = 6, EV_ENTER = 8, EV_EXIT = 9,
       EV_KDOWN = 10, EV_KUP = 11, EV_FLAGS = 12, EV_APPDEF = 15, EV_SCROLL = 22 };
static struct cfarr *ev_queue;
static unsigned long ak_mods;
static NSPoint ak_mouse_screen = {0, 0};
static int ak_mouse_down;
static double last_click_t;
static NSPoint last_click_p;
static long click_count;
static void *ev_make(long type, NSPoint loc, struct owin *w) {
    struct oevent *e = class_createInstance_(C_NSEvent, 0);
    e->type = type;
    e->loc = loc;
    e->win = w;
    e->flags = ak_mods;
    e->ts = now_sec();
    return e;
}
static void ev_dealloc(struct oevent *e, SEL s) { (void) s; objc_release(e->chars); objc_release(e->chars_ign); objc_dispose(e); }
static long ev_type(struct oevent *e, SEL s) { (void) s; return e->type; }
static NSPoint ev_loc(struct oevent *e, SEL s) { (void) s; return e->loc; }
static void *ev_win(struct oevent *e, SEL s) { (void) s; return e->win; }
static long ev_winNum(struct oevent *e, SEL s) { (void) s; return e->win ? e->win->num : 0; }
static unsigned long ev_flags(struct oevent *e, SEL s) { (void) s; return e->flags; }
static double ev_ts(struct oevent *e, SEL s) { (void) s; return e->ts; }
static void *ev_chars(struct oevent *e, SEL s) { (void) s; return e->chars ? e->chars : (void *) &cf_empty_str; }
static void *ev_charsIgn(struct oevent *e, SEL s) { (void) s; return e->chars_ign ? e->chars_ign : e->chars ? e->chars : (void *) &cf_empty_str; }
static unsigned short ev_key(struct oevent *e, SEL s) { (void) s; return e->key; }
static long ev_clicks(struct oevent *e, SEL s) { (void) s; return e->clicks; }
static double ev_dx(struct oevent *e, SEL s) { (void) s; return e->dx; }
static double ev_dy(struct oevent *e, SEL s) { (void) s; return e->dy; }
static long ev_repeat(struct oevent *e, SEL s) { (void) s; return e->repeat; }
static long ev_button(struct oevent *e, SEL s) { (void) s; return e->type == EV_RDOWN || e->type == EV_RUP ? 1 : 0; }
static double ev_pressure(struct oevent *e, SEL s) { (void) s; return e->type == EV_LDOWN || e->type == EV_LDRAG ? 1 : 0; }
static long ev_subtype(struct oevent *e, SEL s) { (void) s; return e->subtype; }
static long ev_d1(struct oevent *e, SEL s) { (void) s; return e->d1; }
static long ev_d2(struct oevent *e, SEL s) { (void) s; return e->d2; }
static NSPoint ev_cl_mouse(void *c, SEL s) { (void) c; (void) s; return ak_mouse_screen; }
static unsigned long ev_cl_mods(void *c, SEL s) { (void) c; (void) s; return ak_mods; }
static unsigned long ev_cl_buttons(void *c, SEL s) { (void) c; (void) s; return (unsigned long) ak_mouse_down; }
static double ev_cl_dbl(void *c, SEL s) { (void) c; (void) s; return 0.5; }
static void *ev_cl_other(void *c, SEL s, long type, NSPoint loc, unsigned long flags, double ts, long wn, void *ctx, int sub, long d1, long d2) {
    (void) c; (void) s; (void) wn; (void) ctx;
    struct oevent *e = ev_make(type, loc, NULL);
    e->flags = flags;
    e->ts = ts;
    e->subtype = (short) sub;
    e->d1 = d1;
    e->d2 = d2;
    return ar(e);
}
static void *ev_cl_key(void *c, SEL s, long type, NSPoint loc, unsigned long flags, double ts, long wn, void *ctx, void *chars,
                       void *ign, int rep, int code) {
    (void) c; (void) s; (void) wn; (void) ctx;
    struct oevent *e = ev_make(type, loc, NULL);
    e->flags = flags;
    e->ts = ts;
    e->chars = objc_retain(chars);
    e->chars_ign = objc_retain(ign);
    e->repeat = B(rep);
    e->key = (unsigned short) code;
    return ar(e);
}
static void *ev_cl_mouseEv(void *c, SEL s, long type, NSPoint loc, unsigned long flags, double ts, long wn, void *ctx, long en, long cc, float pr) {
    (void) c; (void) s; (void) wn; (void) ctx; (void) en; (void) pr;
    struct oevent *e = ev_make(type, loc, NULL);
    e->flags = flags;
    e->ts = ts;
    e->clicks = cc;
    return ar(e);
}
/* 見張り (addLocalMonitorForEventsMatchingMask:handler:) */
struct monitor { unsigned long long mask; void *blk; void *tok; };
static struct monitor *monitors;
static int nmonitors;
static ocls *C_NSEventMonitor;
static void *ev_cl_addMonitor(void *c, SEL s, unsigned long long mask, void *blk) {
    (void) c; (void) s;
    monitors = realloc(monitors, sizeof(*monitors) * (size_t) (nmonitors + 1));
    void *tok = class_createInstance_(C_NSEventMonitor, 0);
    monitors[nmonitors++] = (struct monitor) {mask, sh_Block_copy(blk), tok};
    return ar(objc_retain(tok));
}
static void *ev_cl_addGlobal(void *c, SEL s, unsigned long long mask, void *blk) { (void) c; (void) s; (void) mask; (void) blk; return NULL; }
static void ev_cl_removeMonitor(void *c, SEL s, void *tok) {
    (void) c; (void) s;
    for (int i = 0; i < nmonitors; i++)
        if (monitors[i].tok == tok) {
            sh_Block_release(monitors[i].blk);
            objc_release(monitors[i].tok);
            monitors[i] = monitors[--nmonitors];
            return;
        }
}
static unsigned long long ev_mask(long type) { return type > 0 && type < 64 ? 1ull << type : 0; }
static void *ev_monitored(struct oevent *e) {
    for (int i = 0; i < nmonitors && e; i++)
        if (monitors[i].mask & ev_mask(e->type)) {
            void *b = monitors[i].blk;
            e = ((void *(*)(void *, void *)) ((struct blk *) b)->invoke)(b, e);
        }
    return e;
}

/* ---------------------------------------------------------------- NSResponder */

static void *nr_next(struct oresp *r, SEL s) { (void) s; return r->next; }
static void nr_setNext(struct oresp *r, SEL s, void *n) { (void) s; r->next = n; }
static void nr_fwd(struct oresp *r, SEL s, void *e) { if (r->next) call1(r->next, s, e); }
static void nr_keyDown(struct oresp *r, SEL s, void *e) { if (r->next) call1(r->next, s, e); }
static long nr_tryPerform(struct oresp *r, SEL s, SEL a, void *o) {
    (void) s;
    for (void *x = r; x; x = obj_kind(x) == K_OBJ && cls_is_sub(obj_class(x), C_NSResponder) ? ((struct oresp *) x)->next : NULL)
        if (responds(x, a)) { call1(x, a, o); return 1; }
    return 0;
}
static void ins_text(void *self, void *str);
static void ins_command(void *self, SEL cmd);
static void nr_interpret(struct oresp *r, SEL s, struct cfarr *evs) {
    (void) s;
    for (long i = 0; is_arr(evs) && i < evs->n; i++) {
        struct oevent *e = evs->v[i];
        if (!e || e->type != EV_KDOWN) continue;
        const uint16_t *u; long n;
        str_get(e->chars, &u, &n);
        SEL cmd = NULL;
        switch (e->key) {
            case 51: cmd = sel_intern("deleteBackward:"); break;
            case 117: cmd = sel_intern("deleteForward:"); break;
            case 36: case 76: cmd = sel_intern("insertNewline:"); break;
            case 48: cmd = sel_intern((e->flags & (1 << 17)) ? "insertBacktab:" : "insertTab:"); break;
            case 53: cmd = sel_intern("cancelOperation:"); break;
            case 123: cmd = sel_intern("moveLeft:"); break;
            case 124: cmd = sel_intern("moveRight:"); break;
            case 125: cmd = sel_intern("moveDown:"); break;
            case 126: cmd = sel_intern("moveUp:"); break;
            default: break;
        }
        if (cmd) ins_command(r, cmd);
        else if (n > 0 && u[0] >= 0x20 && !(u[0] >= 0xf700 && u[0] < 0xf900)) ins_text(r, e->chars);
    }
}
static void ins_text(void *self, void *str) {
    SEL q = sel_intern("insertText:");
    if (responds(self, q)) call1(self, q, str);
}
static void ins_command(void *self, SEL cmd) {
    SEL q = s_doCommandBySelector;
    if (responds(self, q)) ((void (*)(void *, SEL, SEL)) objc_imp(self, q))(self, q, cmd);
    else if (responds(self, cmd)) call1(self, cmd, NULL);
}
static void nr_doCommand(void *self, SEL s, SEL cmd) { (void) s; if (responds(self, cmd)) call1(self, cmd, NULL); }

/* ---------------------------------------------------------------- NSView */

static int view_flipped(void *v) { return v && callL0(v, s_isFlipped) != 0; }
static void view_mark(struct oview *v) { if (v) { v->needs = 1; ak_wake_dirty(); } }
static void *nv_initFrame(struct oview *v, SEL s, NSRect f) {
    (void) s;
    v->frame = f;
    v->bounds = (NSRect) {{0, 0}, f.s};
    v->alpha = 1;
    v->enabled = 1;
    v->needs = 1;
    v->align = 4;
    v->maxv = 1;
    return v;
}
static void *nv_init(struct oview *v, SEL s) {
    NSRect z = {{0, 0}, {0, 0}};
    SEL q = sel_intern("initWithFrame:");
    return ((void *(*)(void *, SEL, NSRect)) objc_imp(v, q))(v, q, z);
    (void) s;
}
static void *nv_initCoder(struct oview *v, SEL s, void *c) { (void) c; return nv_init(v, s); }
static void nv_dealloc(struct oview *v, SEL s) {
    (void) s;
    for (long i = 0; v->subs && i < v->subs->n; i++) ((struct oview *) v->subs->v[i])->super = NULL;
    sh_CFRelease(v->subs);
    sh_CFRelease(v->tracking);
    objc_release(v->str); objc_release(v->font); objc_release(v->text_color); objc_release(v->bg_color);
    objc_release(v->placeholder); objc_release(v->image); objc_release(v->key_equiv); objc_release(v->tooltip);
    objc_dispose(v);
}
static NSRect nv_frame(struct oview *v, SEL s) { (void) s; return v->frame; }
static NSRect nv_bounds(struct oview *v, SEL s) { (void) s; return v->bounds; }
static void view_resize_subs(struct oview *v, NSSize old);
static void post_frame_changed(struct oview *v);
static void nv_setFrame(struct oview *v, SEL s, NSRect f) {
    (void) s;
    NSSize old = v->frame.s;
    int sized = old.w != f.s.w || old.h != f.s.h;
    v->frame = f;
    if (sized) {
        v->bounds.s = f.s;
        view_resize_subs(v, old);
    }
    view_mark(v->super ? v->super : v);
    post_frame_changed(v);
}
static void view_set_frame(struct oview *v, NSRect f) {
    SEL q = sel_intern("setFrame:");
    ((void (*)(void *, SEL, NSRect)) objc_imp(v, q))(v, q, f);
}
static void nv_setFrameOrigin(struct oview *v, SEL s, NSPoint p) { (void) s; view_set_frame(v, (NSRect) {p, v->frame.s}); }
static void nv_setFrameSize(struct oview *v, SEL s, NSSize z) { (void) s; view_set_frame(v, (NSRect) {v->frame.o, z}); }
static void nv_setBounds(struct oview *v, SEL s, NSRect b) { (void) s; v->bounds = b; view_mark(v); }
static void nv_setBoundsOrigin(struct oview *v, SEL s, NSPoint p) { (void) s; v->bounds.o = p; view_mark(v); }
static void nv_setBoundsSize(struct oview *v, SEL s, NSSize z) { (void) s; v->bounds.s = z; view_mark(v); }
static void nv_translateOrigin(struct oview *v, SEL s, NSPoint p) { (void) s; v->bounds.o.x -= p.x; v->bounds.o.y -= p.y; view_mark(v); }
static void nv_scaleUnit(struct oview *v, SEL s, NSSize z) {
    (void) s;
    if (z.w > 0 && z.h > 0) { v->bounds.s.w /= z.w; v->bounds.s.h /= z.h; }
    view_mark(v);
}
/* 窓に入ったことを、下の view まで知らせる */
static void view_set_window(struct oview *v, struct owin *w) {
    if (!v) return;
    if (v->win != w) {
        if (responds(v, s_viewWillMoveToWindow)) call1(v, s_viewWillMoveToWindow, w);
        v->win = w;
        if (responds(v, s_viewDidMoveToWindow)) call0(v, s_viewDidMoveToWindow);
    }
    for (long i = 0; v->subs && i < v->subs->n; i++) view_set_window(v->subs->v[i], w);
}
static void view_detach(struct oview *v) {
    struct oview *p = v->super;
    if (!p) return;
    if (v->win && v->win->first == v) v->win->first = NULL;
    if (v->win && v->win->mouse_target == v) v->win->mouse_target = NULL;
    if (v->win && v->win->hover == v) v->win->hover = NULL;
    if (v->next == p) v->next = NULL;
    v->super = NULL;
    view_mark(p);
    view_set_window(v, NULL);
    for (long i = 0; p->subs && i < p->subs->n; i++)
        if (p->subs->v[i] == v) { sh_CFArrayRemoveValueAtIndex(p->subs, i); break; }
}
static void view_add(struct oview *p, struct oview *v, long at) {
    if (!v || v == p) return;
    objc_retain(v);
    view_detach(v);
    if (!p->subs) p->subs = arr_new(1);
    if (at < 0 || at > p->subs->n) at = p->subs->n;
    sh_CFArrayInsertValueAtIndex(p->subs, at, v);
    objc_release(v);
    v->super = p;
    if (!v->next || !v->vc) v->next = v->vc ? v->vc : p;
    if (v->vc) ((struct ovc *) v->vc)->next = p;
    view_set_window(v, p->win);
    if (dhas(v, "viewDidMoveToSuperview")) dcall0(v, "viewDidMoveToSuperview");
    if (dhas(p, "didAddSubview:")) dcall1(p, "didAddSubview:", v);
    view_mark(v);
}
static void nv_addSub(struct oview *p, SEL s, struct oview *v) { (void) s; view_add(p, v, -1); }
static void nv_addSubPos(struct oview *p, SEL s, struct oview *v, long pos, struct oview *rel) {
    (void) s;
    long at = -1;
    for (long i = 0; rel && p->subs && i < p->subs->n; i++) if (p->subs->v[i] == rel) at = pos == 1 ? i + 1 : i;
    if (at < 0 && pos == -1) at = 0;
    view_add(p, v, at);
}
static void nv_remove(struct oview *v, SEL s) { (void) s; view_detach(v); }
static void *nv_subs(struct oview *v, SEL s) { (void) s; return v->subs ? ar(arr_from((const void *const *) v->subs->v, v->subs->n)) : ar(arr_new(1)); }
static void nv_setSubs(struct oview *v, SEL s, struct cfarr *a) {
    (void) s;
    while (v->subs && v->subs->n) view_detach(v->subs->v[v->subs->n - 1]);
    for (long i = 0; is_arr(a) && i < a->n; i++) view_add(v, a->v[i], -1);
}
static void *nv_super(struct oview *v, SEL s) { (void) s; return v->super; }
static void *nv_window(struct oview *v, SEL s) { (void) s; return v->win; }
static void nv_setNeeds(struct oview *v, SEL s, int b) { (void) s; if (B(b)) view_mark(v); }
static void nv_setNeedsRect(struct oview *v, SEL s, NSRect r) { (void) s; (void) r; view_mark(v); }
static long nv_needs(struct oview *v, SEL s) { (void) s; return v->needs; }
static void ak_render(void);
static void nv_display(struct oview *v, SEL s) { (void) s; view_mark(v); ak_render(); }
static void nv_displayIfNeeded(struct oview *v, SEL s) { (void) v; (void) s; if (ak_dirty) ak_render(); }
static long nv_isHidden(struct oview *v, SEL s) { (void) s; return v->hidden; }
static void nv_setHidden(struct oview *v, SEL s, int h) { (void) s; v->hidden = B(h); view_mark(v->super ? v->super : v); }
static long nv_hiddenOrAnc(struct oview *v, SEL s) { (void) s; for (; v; v = v->super) if (v->hidden) return 1; return 0; }
static void nv_drawRect(struct oview *v, SEL s, NSRect r) { (void) v; (void) s; (void) r; }
static long nv_tag(struct oview *v, SEL s) { (void) s; return v->tag; }
static void nv_setTag(struct oview *v, SEL s, long t) { (void) s; v->tag = t; }
static void *view_with_tag(struct oview *v, long t) {
    if (v->tag == t) return v;
    for (long i = 0; v->subs && i < v->subs->n; i++) { void *r = view_with_tag(v->subs->v[i], t); if (r) return r; }
    return NULL;
}
static void *nv_viewWithTag(struct oview *v, SEL s, long t) { (void) s; return view_with_tag(v, t); }
static unsigned long nv_autoresize(struct oview *v, SEL s) { (void) s; return (unsigned long) v->autoresize; }
static void nv_setAutoresize(struct oview *v, SEL s, unsigned long m) { (void) s; v->autoresize = (int) m; }
static long nv_wantsLayer(struct oview *v, SEL s) { (void) s; return v->wants_layer; }
static void nv_setWantsLayer(struct oview *v, SEL s, int b) { (void) s; v->wants_layer = B(b); }
static double nv_alpha(struct oview *v, SEL s) { (void) s; return v->alpha; }
static void nv_setAlpha(struct oview *v, SEL s, double a) { (void) s; v->alpha = a; view_mark(v); }
static void nv_setToolTip(struct oview *v, SEL s, void *t) { (void) s; dset(&v->tooltip, t); }
static void *nv_toolTip(struct oview *v, SEL s) { (void) s; return v->tooltip; }
static long nv_isDesc(struct oview *v, SEL s, struct oview *a) { (void) s; for (; v; v = v->super) if (v == a) return 1; return 0; }
static NSRect nv_visibleRect(struct oview *v, SEL s) { (void) s; return v->bounds; }
static NSRect nv_centerScan(struct oview *v, SEL s, NSRect r) { (void) v; (void) s; return r; }
static NSSize nv_intrinsic(struct oview *v, SEL s) { (void) v; (void) s; return (NSSize) {-1, -1}; }
static NSSize nv_fitting(struct oview *v, SEL s) { (void) s; return v->frame.s; }
static void *nv_layer(struct oview *v, SEL s) { (void) v; (void) s; return NULL; }
static void *nv_menu(struct oview *v, SEL s) { (void) v; (void) s; return NULL; }
/* 自動で大きさを合わせる (autoresizingMask) */
static void view_resize_subs(struct oview *v, NSSize old) {
    double dw = v->frame.s.w - old.w, dh = v->frame.s.h - old.h;
    for (long i = 0; v->subs && i < v->subs->n; i++) {
        struct oview *c = v->subs->v[i];
        int m = c->autoresize;
        if (!m) continue;
        NSRect f = c->frame;
        int nx = !!(m & 1) + !!(m & 2) + !!(m & 4), ny = !!(m & 8) + !!(m & 16) + !!(m & 32);
        if (nx) {
            double part = dw / nx;
            if (m & 1) f.o.x += part;
            if (m & 2) f.s.w += part;
        }
        if (ny) {
            double part = dh / ny;
            /* 下の余白 (MinY = 8) は、上下が逆の view では上の余白 */
            if (m & (view_flipped(v) ? 32 : 8)) f.o.y += part;
            if (m & 16) f.s.h += part;
        }
        if (f.s.w < 0) f.s.w = 0;
        if (f.s.h < 0) f.s.h = 0;
        view_set_frame(c, f);
    }
    if (dhas(v, "layout")) dcall0(v, "layout");
}
static void nv_resizeSubs(struct oview *v, SEL s, NSSize old) { (void) s; view_resize_subs(v, old); }
/* 場所の取りかえ */
static NSPoint view_from_win(struct oview *v, NSPoint p) {
    if (!v) return p;
    NSPoint q = v->super ? view_from_win(v->super, p) : p;
    int pf = v->super ? view_flipped(v->super) : 0;
    NSPoint l = {q.x - v->frame.o.x, q.y - v->frame.o.y};
    if (pf != view_flipped(v)) l.y = v->frame.s.h - l.y;
    if (v->frame.s.w > 0 && v->frame.s.h > 0) { l.x *= v->bounds.s.w / v->frame.s.w; l.y *= v->bounds.s.h / v->frame.s.h; }
    l.x += v->bounds.o.x;
    l.y += v->bounds.o.y;
    return l;
}
static NSPoint view_to_win(struct oview *v, NSPoint l) {
    if (!v) return l;
    l.x -= v->bounds.o.x;
    l.y -= v->bounds.o.y;
    if (v->bounds.s.w > 0 && v->bounds.s.h > 0) { l.x *= v->frame.s.w / v->bounds.s.w; l.y *= v->frame.s.h / v->bounds.s.h; }
    int pf = v->super ? view_flipped(v->super) : 0;
    if (pf != view_flipped(v)) l.y = v->frame.s.h - l.y;
    NSPoint q = {l.x + v->frame.o.x, l.y + v->frame.o.y};
    return v->super ? view_to_win(v->super, q) : q;
}
static NSPoint nv_convFrom(struct oview *v, SEL s, NSPoint p, struct oview *o) { (void) s; return view_from_win(v, o ? view_to_win(o, p) : p); }
static NSPoint nv_convTo(struct oview *v, SEL s, NSPoint p, struct oview *o) { (void) s; NSPoint w = view_to_win(v, p); return o ? view_from_win(o, w) : w; }
static NSRect conv_rect(NSRect r, NSPoint (*f)(struct oview *, SEL, NSPoint, struct oview *), struct oview *v, struct oview *o) {
    NSPoint a = f(v, NULL, r.o, o), b = f(v, NULL, (NSPoint) {r.o.x + r.s.w, r.o.y + r.s.h}, o);
    return (NSRect) {{fmin(a.x, b.x), fmin(a.y, b.y)}, {fabs(b.x - a.x), fabs(b.y - a.y)}};
}
static NSRect nv_convRectFrom(struct oview *v, SEL s, NSRect r, struct oview *o) { (void) s; return conv_rect(r, nv_convFrom, v, o); }
static NSRect nv_convRectTo(struct oview *v, SEL s, NSRect r, struct oview *o) { (void) s; return conv_rect(r, nv_convTo, v, o); }
static NSRect nv_backing(struct oview *v, SEL s, NSRect r) { (void) v; (void) s; return r; }
static long nv_mouseInRect(struct oview *v, SEL s, NSPoint p, NSRect r) { (void) s; return sh_NSMouseInRect(p, r, view_flipped(v)); }
static void *nv_hitTest(struct oview *v, SEL s, NSPoint p) {
    (void) s;
    if (v->hidden) return NULL;
    NSRect f = v->frame;
    if (!(p.x >= f.o.x && p.y >= f.o.y && p.x < f.o.x + f.s.w && p.y < f.o.y + f.s.h)) return NULL;
    int pf = v->super ? view_flipped(v->super) : 0;
    NSPoint l = {p.x - f.o.x, p.y - f.o.y};
    if (pf != view_flipped(v)) l.y = f.s.h - l.y;
    if (f.s.w > 0 && f.s.h > 0) { l.x *= v->bounds.s.w / f.s.w; l.y *= v->bounds.s.h / f.s.h; }
    l.x += v->bounds.o.x;
    l.y += v->bounds.o.y;
    for (long i = v->subs ? v->subs->n - 1 : -1; i >= 0; i--) {
        void *sub = v->subs->v[i];
        void *r = ((void *(*)(void *, SEL, NSPoint)) objc_imp(sub, s_hitTest))(sub, s_hitTest, l);
        if (r) return r;
    }
    return v;
}
static void nv_lockFocus(struct oview *v, SEL s);
static void nv_unlockFocus(struct oview *v, SEL s);
/* トラッキング (マウスが上に来たかどうか) */
static void *nt_init(struct otrack *t, SEL s, NSRect r, unsigned long opts, void *owner, void *info) {
    (void) s;
    t->rect = r;
    t->opts = opts;
    t->owner = owner;
    t->info = objc_retain(info);
    return t;
}
static NSRect nt_rect(struct otrack *t, SEL s) { (void) s; return t->rect; }
static unsigned long nt_opts(struct otrack *t, SEL s) { (void) s; return t->opts; }
static void *nt_owner(struct otrack *t, SEL s) { (void) s; return t->owner; }
static void *nt_info(struct otrack *t, SEL s) { (void) s; return t->info; }
static void nv_addTracking(struct oview *v, SEL s, void *t) { (void) s; if (!v->tracking) v->tracking = arr_new(1); if (t) arr_push(v->tracking, t); }
static void nv_removeTracking(struct oview *v, SEL s, void *t) { if (v->tracking) ns_marr_removeId(v->tracking, s, t); }
static void *nv_trackings(struct oview *v, SEL s) { (void) s; return v->tracking ? ar(arr_from((const void *const *) v->tracking->v, v->tracking->n)) : ar(arr_new(1)); }
/* NSViewController が持つ view */
static void post_frame_changed(struct oview *v) { (void) v; }

/* ---------------------------------------------------------------- 描く */

static void draw_control(struct oview *v);
static struct ogctx draw_g; /* view を描くときの NSGraphicsContext (中身) */
static void draw_view(struct cgctx *c, struct oview *v, int parent_flipped) {
    if (!v || v->hidden) return;
    NSRect f = v->frame;
    sh_CGContextSaveGState(c);
    sh_CGContextTranslateCTM(c, f.o.x, f.o.y);
    int fl = view_flipped(v);
    if (v->kind != KV_SCROLL || 1) sh_ClipToRect(c, (CGRect) {{0, 0}, {f.s.w, f.s.h}});
    if (fl != parent_flipped) {
        sh_CGContextTranslateCTM(c, 0, f.s.h);
        sh_CGContextScaleCTM(c, 1, -1);
    }
    if (v->bounds.s.w > 0 && v->bounds.s.h > 0 && (v->bounds.s.w != f.s.w || v->bounds.s.h != f.s.h))
        sh_CGContextScaleCTM(c, f.s.w / v->bounds.s.w, f.s.h / v->bounds.s.h);
    sh_CGContextTranslateCTM(c, -v->bounds.o.x, -v->bounds.o.y);
    if (v->alpha < 1) sh_SetAlpha(c, c->g.alpha * v->alpha);
    struct ogctx *g = gctx_cur;
    int old_fl = g ? g->flipped : 0;
    if (g) g->flipped = fl;
    sh_CGContextSaveGState(c);
    sh_SetRGBFill(c, 0, 0, 0, 1);
    sh_SetRGBStroke(c, 0, 0, 0, 1);
    sh_SetLineWidth(c, 1);
    ((void (*)(void *, SEL, NSRect)) objc_imp(v, s_drawRect))(v, s_drawRect, v->bounds);
    sh_CGContextRestoreGState(c);
    v->needs = 0;
    for (long i = 0; v->subs && i < v->subs->n; i++) draw_view(c, v->subs->v[i], fl);
    if (g) g->flipped = old_fl;
    sh_CGContextRestoreGState(c);
}

/* ---------------------------------------------------------------- 部品 (NSControl とその仲間) */

static void *ctl_font(struct oview *v) { return v->font ? v->font : dflt_font(); }
static void ctl_send(struct oview *v) {
    if (!v->action) return;
    SEL q = sel_intern("sendAction:to:from:");
    if (NSApp_v) ((long (*)(void *, SEL, SEL, void *, void *)) objc_imp(NSApp_v, q))(NSApp_v, q, v->action, v->target, v);
}
static void *nc_initFrame(struct oview *v, SEL s, NSRect f) {
    nv_initFrame(v, s, f);
    ocls *c = obj_class(v);
    if (cls_is_sub(c, C_NSButton)) { v->kind = KV_BUTTON; v->str = objc_retain(&cf_empty_str); v->bezel = 1; v->align = 2; }
    else if (cls_is_sub(c, C_NSTextField)) {
        v->kind = KV_TEXT; v->editable = 1; v->selectable = 1; v->bezeled = 1; v->draws_bg = 1; v->str = objc_retain(&cf_empty_str);
        v->secure = cls_is_sub(c, C_NSSecureTextField);
    } else if (cls_is_sub(c, C_NSSlider)) { v->kind = KV_SLIDER; v->minv = 0; v->maxv = 1; v->continuous = 1; }
    else if (cls_is_sub(c, C_NSImageView)) v->kind = KV_IMAGE;
    return v;
}
static void *nc_target(struct oview *v, SEL s) { (void) s; return v->target; }
static void nc_setTarget(struct oview *v, SEL s, void *t) { (void) s; v->target = t; }
static SEL nc_action(struct oview *v, SEL s) { (void) s; return v->action; }
static void nc_setAction(struct oview *v, SEL s, SEL a) { (void) s; v->action = a; }
static long nc_enabled(struct oview *v, SEL s) { (void) s; return v->enabled; }
static void nc_setEnabled(struct oview *v, SEL s, int e) { (void) s; v->enabled = B(e); view_mark(v); }
static long nc_continuous(struct oview *v, SEL s) { (void) s; return v->continuous; }
static void nc_setContinuous(struct oview *v, SEL s, int e) { (void) s; v->continuous = B(e); }
static void *nc_str(struct oview *v, SEL s) {
    (void) s;
    if (v->kind == KV_SLIDER || v->kind == KV_PROGRESS) return strf("%g", v->dval);
    return v->str ? v->str : (void *) &cf_empty_str;
}
static void text_changed(struct oview *v) { view_mark(v); }
static void nc_setStr(struct oview *v, SEL s, void *str) {
    (void) s;
    if (v->kind == KV_SLIDER || v->kind == KV_PROGRESS) { v->dval = numD(str); view_mark(v); return; }
    void *c = str ? sh_CFStringCreateCopy(NULL, is_str(str) ? str : (void *) &cf_empty_str) : objc_retain(&cf_empty_str);
    if (str && !is_str(str)) { char *d = objc_desc_c(str); sh_CFRelease(c); c = str_new_c(d); free(d); }
    objc_release(v->str);
    v->str = c;
    text_changed(v);
}
static double nc_dval(struct oview *v, SEL s) { (void) s; return v->kind == KV_SLIDER || v->kind == KV_PROGRESS || !v->str ? v->dval : atof(str_c(v->str)); }
static void nc_setDval(struct oview *v, SEL s, double d) {
    (void) s;
    if (v->kind == KV_SLIDER || v->kind == KV_PROGRESS || v->kind == KV_VIEW) {
        if (v->kind == KV_SLIDER) d = fmax(v->minv, fmin(v->maxv, d));
        v->dval = d;
        view_mark(v);
        return;
    }
    void *t = strf("%g", d);
    nc_setStr(v, s, t);
}
static int nc_ival(struct oview *v, SEL s) { return (int) lround(nc_dval(v, s)); }
static long nc_lval(struct oview *v, SEL s) { return lround(nc_dval(v, s)); }
static float nc_fval(struct oview *v, SEL s) { return (float) nc_dval(v, s); }
static void nc_setIval(struct oview *v, SEL s, int i) { if (v->kind == KV_SLIDER || v->kind == KV_PROGRESS) nc_setDval(v, s, i); else nc_setStr(v, s, strf("%d", i)); }
static void nc_setLval(struct oview *v, SEL s, long i) { if (v->kind == KV_SLIDER || v->kind == KV_PROGRESS) nc_setDval(v, s, (double) i); else nc_setStr(v, s, strf("%ld", i)); }
static void nc_setFval(struct oview *v, SEL s, float f) { nc_setDval(v, s, f); }
static void *nc_objVal(struct oview *v, SEL s) { return v->kind == KV_SLIDER ? ar(num_d(v->dval)) : nc_str(v, s); }
static void nc_setObjVal(struct oview *v, SEL s, void *o) {
    if (o && !is_str(o) && num_get(o, NULL, NULL)) nc_setDval(v, s, numD(o));
    else nc_setStr(v, s, o);
}
static void *nc_astr(struct oview *v, SEL s) { (void) s; return ar(astr_with(v->str, ctl_font(v), v->text_color, -1, 1)); }
static void nc_setAstr(struct oview *v, SEL s, struct cfastr *a) {
    if (!is_astr(a)) { nc_setStr(v, s, a); return; }
    if (a->s->n && !v->text_color) {
        const void *col = dict_get2(a->a[0], &k_nsfg, &k_fg);
        if (col && obj_kind(col) == K_OBJ) dset(&v->text_color, (void *) col);
        const void *f = dict_get(a->a[0], &k_font);
        if (f) dset(&v->font, (void *) f);
    }
    nc_setStr(v, s, a->s);
}
static void *nc_getFont(struct oview *v, SEL s) { (void) s; return ctl_font(v); }
static void nc_setFont(struct oview *v, SEL s, void *f) { (void) s; dset(&v->font, f); view_mark(v); }
static long nc_align(struct oview *v, SEL s) { (void) s; return v->align; }
static void nc_setAlign(struct oview *v, SEL s, long a) { (void) s; v->align = (int) a; view_mark(v); }
static void *nc_cell(struct oview *v, SEL s) { (void) s; return v; } /* 細胞 (cell) は、部品そのもので代わりにする */
static long nc_sendAction(struct oview *v, SEL s, SEL a, void *t) {
    (void) s;
    SEL q = sel_intern("sendAction:to:from:");
    return NSApp_v ? ((long (*)(void *, SEL, SEL, void *, void *)) objc_imp(NSApp_v, q))(NSApp_v, q, a, t, v) : 0;
}
static void nc_perform(struct oview *v, SEL s, void *sender) {
    (void) s; (void) sender;
    if (!v->enabled) return;
    if (v->kind == KV_BUTTON) {
        if (v->btype == 3) v->state = !v->state;
        else if (v->btype == 4) {
            v->state = 1;
            for (long i = 0; v->super && v->super->subs && i < v->super->subs->n; i++) {
                struct oview *o = v->super->subs->v[i];
                if (o != v && o->kind == KV_BUTTON && o->btype == 4 && o->action == v->action) { o->state = 0; view_mark(o); }
            }
        } else if (v->btype == 1 || v->btype == 6) v->state = !v->state;
    }
    view_mark(v);
    ctl_send(v);
}
static void nc_setNop(void *v, SEL s, long x) { (void) v; (void) s; (void) x; }
static long nc_zero(void *v, SEL s) { (void) v; (void) s; return 0; }
/* 文字に合わせた大きさ */
static NSSize ctl_text_size(struct oview *v, void *str) {
    struct cfastr *x = astr_with(str, ctl_font(v), NULL, -1, 0);
    NSSize z = astr_measure(x, 1e6);
    sh_CFRelease(x);
    if (z.h <= 0) z.h = font_lineh(ctl_font(v));
    return z;
}
static void nc_sizeToFit(struct oview *v, SEL s) {
    (void) s;
    NSSize z = ctl_text_size(v, v->str);
    NSRect f = v->frame;
    switch (v->kind) {
        case KV_BUTTON:
            if (v->btype == 3 || v->btype == 4) { f.s.w = z.w + 22; f.s.h = fmax(18, z.h + 2); }
            else { f.s.w = fmax(z.w + 28, v->image ? 32 : 60); f.s.h = 24; }
            break;
        case KV_TEXT: f.s.w = z.w + (v->bezeled || v->bordered ? 8 : 4); f.s.h = z.h + (v->bezeled || v->bordered ? 6 : 2); break;
        default: return;
    }
    view_set_frame(v, f);
}
static NSSize nc_intrinsic(struct oview *v, SEL s) {
    NSRect keep = v->frame;
    nc_sizeToFit(v, s);
    NSSize z = v->frame.s;
    v->frame = keep;
    v->bounds.s = keep.s;
    return z;
}
static long nc_acceptsFR(struct oview *v, SEL s) { (void) s; return v->kind == KV_TEXT ? v->editable || v->selectable : v->kind == KV_TEXTVIEW ? 1 : 0; }
/* マウスで押す */
static void slider_track(struct oview *v, NSPoint l) {
    double w = v->bounds.s.w - 16, t = w > 0 ? (l.x - v->bounds.o.x - 8) / w : 0;
    if (v->vertical) { double h = v->bounds.s.h - 16; t = h > 0 ? (l.y - 8) / h : 0; if (view_flipped(v)) t = 1 - t; }
    t = fmax(0, fmin(1, t));
    v->dval = v->minv + (v->maxv - v->minv) * t;
    view_mark(v);
}
static NSPoint ev_local(struct oview *v, struct oevent *e) { return view_from_win(v, e->loc); }
static int inside(struct oview *v, NSPoint l) { return l.x >= v->bounds.o.x && l.y >= v->bounds.o.y && l.x < v->bounds.o.x + v->bounds.s.w && l.y < v->bounds.o.y + v->bounds.s.h; }
static void wmake_first(struct owin *w, void *r);
static void nc_mouseDown(struct oview *v, SEL s, struct oevent *e) {
    (void) s;
    if (!v->enabled) return;
    if (v->kind == KV_BUTTON) { v->highlighted = 1; view_mark(v); }
    else if (v->kind == KV_SLIDER) { slider_track(v, ev_local(v, e)); if (v->continuous) ctl_send(v); }
    else if ((v->kind == KV_TEXT && (v->editable || v->selectable)) || v->kind == KV_TEXTVIEW) { if (v->win) wmake_first(v->win, v); }
    else if (v->next) call1(v->next, s, e);
}
static void nc_mouseDragged(struct oview *v, SEL s, struct oevent *e) {
    (void) s;
    if (!v->enabled) return;
    NSPoint l = ev_local(v, e);
    if (v->kind == KV_BUTTON) { int h = inside(v, l); if (h != v->highlighted) { v->highlighted = h; view_mark(v); } }
    else if (v->kind == KV_SLIDER) { slider_track(v, l); if (v->continuous) ctl_send(v); }
}
static void nc_mouseUp(struct oview *v, SEL s, struct oevent *e) {
    if (!v->enabled) return;
    NSPoint l = ev_local(v, e);
    if (v->kind == KV_BUTTON) {
        int was = v->highlighted;
        v->highlighted = 0;
        view_mark(v);
        if (was && inside(v, l)) nc_perform(v, s, v);
    } else if (v->kind == KV_SLIDER) { slider_track(v, l); ctl_send(v); }
}
/* 文字を打つ (NSTextField・NSTextView)。中身はログに出さない */
static void post_text_note(struct oview *v, const char *name) {
    void *n = str_new_c(name);
    struct onote *nt = note_make(n, v, NULL);
    sh_CFRelease(n);
    if (v->delegate) {
        const char *sel = strcmp(name, "NSControlTextDidChangeNotification") == 0 ? "controlTextDidChange:" :
                          strcmp(name, "NSTextDidChangeNotification") == 0 ? "textDidChange:" : "controlTextDidEndEditing:";
        dcall1(v->delegate, sel, nt);
    }
    note_post(nt);
    objc_release(nt);
}
static void text_edit_del(struct oview *v) {
    const uint16_t *u; long n;
    str_get(v->str, &u, &n);
    if (n <= 0) return;
    long k = n - 1;
    if (k > 0 && u[k] >= 0xdc00 && u[k] < 0xe000 && u[k - 1] >= 0xd800 && u[k - 1] < 0xdc00) k--;
    void *t = str_new_u16(u, k);
    objc_release(v->str);
    v->str = t;
}
static void text_edit_add(struct oview *v, void *ins) {
    struct cfstr *t = sh_CFStringCreateMutableCopy(NULL, 0, v->str ? v->str : (void *) &cf_empty_str);
    sh_CFStringAppend(t, ins);
    objc_release(v->str);
    v->str = t;
}
static void collect_fields(struct oview *v, struct cfarr *out) {
    if (!v || v->hidden) return;
    if ((v->kind == KV_TEXT && v->editable && v->enabled) || v->kind == KV_TEXTVIEW) arr_push(out, v);
    for (long i = 0; v->subs && i < v->subs->n; i++) collect_fields(v->subs->v[i], out);
}
static void focus_next_field(struct oview *v, int back) {
    if (!v->win || !v->win->content) return;
    struct cfarr *a = arr_new(0);
    collect_fields(v->win->content, a);
    long at = -1;
    for (long i = 0; i < a->n; i++) if (a->v[i] == v) at = i;
    if (a->n > 1 && at >= 0) wmake_first(v->win, a->v[(at + (back ? a->n - 1 : 1)) % a->n]);
    sh_CFRelease(a);
}
static void nc_keyDown(struct oview *v, SEL s, struct oevent *e) {
    if (!((v->kind == KV_TEXT && v->editable) || (v->kind == KV_TEXTVIEW && v->editable)) || !v->enabled) {
        if (v->next) call1(v->next, s, e);
        return;
    }
    int changed = 0;
    if (e->key == 51) { text_edit_del(v); changed = 1; }
    else if (e->key == 36 || e->key == 76) {
        if (v->kind == KV_TEXTVIEW) { text_edit_add(v, strf("\n")); changed = 1; }
        else { post_text_note(v, "NSControlTextDidEndEditingNotification"); ctl_send(v); }
    } else if (e->key == 48 && v->kind == KV_TEXT) { focus_next_field(v, (e->flags & (1 << 17)) != 0); return; }
    else if (e->key == 53) {
        if (v->next) call1(v->next, s, e);
        return;
    } else if (!(e->flags & ((1 << 20) | (1 << 18)))) {
        const uint16_t *u; long n;
        str_get(e->chars, &u, &n);
        if (n > 0 && (u[0] >= 0x20 || u[0] == '\t') && u[0] != 0x7f && !(u[0] >= 0xf700 && u[0] < 0xf900)) { text_edit_add(v, e->chars); changed = 1; }
    } else if (v->next) { call1(v->next, s, e); return; }
    if (changed) {
        view_mark(v);
        post_text_note(v, v->kind == KV_TEXTVIEW ? "NSTextDidChangeNotification" : "NSControlTextDidChangeNotification");
        if (v->kind == KV_TEXT && v->continuous) ctl_send(v);
    }
}
static void nc_insertText(struct oview *v, SEL s, void *str) { (void) s; if (v->editable) { text_edit_add(v, is_astr(str) ? ((struct cfastr *) str)->s : str); view_mark(v); } }
/* ボタン */
static void *btn_make(void *title, void *image, void *target, SEL action, int type) {
    struct oview *b = class_createInstance_(C_NSButton, 0);
    nc_initFrame(b, NULL, (NSRect) {{0, 0}, {80, 24}});
    nc_setStr(b, NULL, title ? title : (void *) &cf_empty_str);
    b->image = objc_retain(image);
    b->target = target;
    b->action = action;
    b->btype = type;
    if (type == 3 || type == 4) { b->bezel = 0; b->align = 4; }
    nc_sizeToFit(b, NULL);
    return ar(b);
}
static void *nb_cl_title(void *c, SEL s, void *t, void *target, SEL a) { (void) c; (void) s; return btn_make(t, NULL, target, a, 7); }
static void *nb_cl_image(void *c, SEL s, void *img, void *target, SEL a) { (void) c; (void) s; return btn_make(NULL, img, target, a, 7); }
static void *nb_cl_titleImage(void *c, SEL s, void *t, void *img, void *target, SEL a) { (void) c; (void) s; return btn_make(t, img, target, a, 7); }
static void *nb_cl_check(void *c, SEL s, void *t, void *target, SEL a) { (void) c; (void) s; return btn_make(t, NULL, target, a, 3); }
static void *nb_cl_radio(void *c, SEL s, void *t, void *target, SEL a) { (void) c; (void) s; return btn_make(t, NULL, target, a, 4); }
static void *nb_title(struct oview *v, SEL s) { return nc_str(v, s); }
static void nb_setTitle(struct oview *v, SEL s, void *t) { nc_setStr(v, s, t); }
static void nb_setType(struct oview *v, SEL s, unsigned long t) { (void) s; v->btype = (int) t; if (t == 3 || t == 4) { v->bezel = 0; v->align = 4; } view_mark(v); }
static void nb_setBezel(struct oview *v, SEL s, unsigned long b) { (void) s; v->bezel = (int) b; view_mark(v); }
static unsigned long nb_bezel(struct oview *v, SEL s) { (void) s; return (unsigned long) v->bezel; }
static long nb_state(struct oview *v, SEL s) { (void) s; return v->state; }
static void nb_setState(struct oview *v, SEL s, long st) { (void) s; v->state = st ? 1 : 0; view_mark(v); }
static void nb_setKey(struct oview *v, SEL s, void *k) {
    (void) s;
    dset(&v->key_equiv, k);
    const char *t = str_c(k);
    v->is_default = t[0] == '\r' && !t[1];
    view_mark(v);
}
static void *nb_key(struct oview *v, SEL s) { (void) s; return v->key_equiv ? v->key_equiv : (void *) &cf_empty_str; }
static void nb_setImage(struct oview *v, SEL s, void *i) { (void) s; dset(&v->image, i); view_mark(v); }
static void *nb_image(struct oview *v, SEL s) { (void) s; return v->image; }
static void nb_setBordered(struct oview *v, SEL s, int b) { (void) s; if (!B(b)) v->bezel = 0; else if (!v->bezel) v->bezel = 1; view_mark(v); }
static long nb_bordered(struct oview *v, SEL s) { (void) s; return v->bezel != 0; }
static void nb_setHighlighted(struct oview *v, SEL s, int h) { (void) s; v->highlighted = B(h); view_mark(v); }
static void nb_highlight(struct oview *v, SEL s, int h) { nb_setHighlighted(v, s, h); }
/* 文字の欄 */
static void *tf_make(void *str, int label, int wraps) {
    struct oview *t = class_createInstance_(C_NSTextField, 0);
    nc_initFrame(t, NULL, (NSRect) {{0, 0}, {100, 22}});
    nc_setStr(t, NULL, str);
    if (label) { t->editable = 0; t->selectable = 0; t->bezeled = 0; t->draws_bg = 0; t->wraps = wraps; }
    nc_sizeToFit(t, NULL);
    return ar(t);
}
static void *tf_cl_label(void *c, SEL s, void *str) { (void) c; (void) s; return tf_make(str, 1, 0); }
static void *tf_cl_wrapping(void *c, SEL s, void *str) { (void) c; (void) s; return tf_make(str, 1, 1); }
static void *tf_cl_field(void *c, SEL s, void *str) { (void) c; (void) s; return tf_make(str, 0, 0); }
static void *tf_cl_alabel(void *c, SEL s, struct cfastr *a) {
    struct oview *t = tf_cl_label(c, s, is_astr(a) ? a->s : (void *) a);
    nc_setAstr(t, s, a);
    nc_sizeToFit(t, s);
    return t;
}
#define TF_FLAG(get, set, field) \
    static long tf_##get(struct oview *v, SEL s) { (void) s; return v->field; } \
    static void tf_##set(struct oview *v, SEL s, int b) { (void) s; v->field = B(b); view_mark(v); }
TF_FLAG(editable, setEditable, editable)
TF_FLAG(selectable, setSelectable, selectable)
TF_FLAG(bezeled, setBezeled, bezeled)
TF_FLAG(bordered, setBordered, bordered)
TF_FLAG(drawsBg, setDrawsBg, draws_bg)
static void tf_setTextColor(struct oview *v, SEL s, void *c) { (void) s; dset(&v->text_color, c); view_mark(v); }
static void *tf_textColor(struct oview *v, SEL s) { (void) s; return v->text_color ? v->text_color : cl_black(NULL, NULL); }
static void tf_setBgColor(struct oview *v, SEL s, void *c) { (void) s; dset(&v->bg_color, c); view_mark(v); }
static void *tf_bgColor(struct oview *v, SEL s) { (void) s; return v->bg_color ? v->bg_color : cl_white(NULL, NULL); }
static void tf_setPlaceholder(struct oview *v, SEL s, void *p) { (void) s; dset(&v->placeholder, is_astr(p) ? ((struct cfastr *) p)->s : p); view_mark(v); }
static void *tf_placeholder(struct oview *v, SEL s) { (void) s; return v->placeholder; }
static void tf_setDelegate(struct oview *v, SEL s, void *d) { (void) s; v->delegate = d; }
static void *tf_delegate(struct oview *v, SEL s) { (void) s; return v->delegate; }
static void tf_setLB(struct oview *v, SEL s, unsigned long m) { (void) s; v->wraps = m == 0 || m == 1; view_mark(v); }
static void tf_setWraps(struct oview *v, SEL s, int b) { (void) s; v->wraps = B(b); view_mark(v); }
static void tf_setMaxLines(struct oview *v, SEL s, long n) { (void) s; if (n != 1) v->wraps = 1; }
static void tf_selectText(struct oview *v, SEL s, void *o) { (void) s; (void) o; if (v->win) wmake_first(v->win, v); }
static void *tf_currentEditor(struct oview *v, SEL s) { (void) s; return v->win && v->win->first == v ? v : NULL; }
/* つまみ (NSSlider)・進み具合 (NSProgressIndicator) */
static void *sl_cl_make(void *c, SEL s, double val, double mn, double mx, void *target, SEL a) {
    (void) c; (void) s;
    struct oview *v = class_createInstance_(C_NSSlider, 0);
    nc_initFrame(v, NULL, (NSRect) {{0, 0}, {120, 22}});
    v->minv = mn; v->maxv = mx; v->dval = val; v->target = target; v->action = a;
    return ar(v);
}
static double sl_min(struct oview *v, SEL s) { (void) s; return v->minv; }
static double sl_max(struct oview *v, SEL s) { (void) s; return v->maxv; }
static void sl_setMin(struct oview *v, SEL s, double d) { (void) s; v->minv = d; view_mark(v); }
static void sl_setMax(struct oview *v, SEL s, double d) { (void) s; v->maxv = d; view_mark(v); }
static void sl_setVertical(struct oview *v, SEL s, int b) { (void) s; v->vertical = B(b); view_mark(v); }
static long sl_vertical(struct oview *v, SEL s) { (void) s; return v->vertical; }
static void *pi_initFrame(struct oview *v, SEL s, NSRect f) { nv_initFrame(v, s, f); v->kind = KV_PROGRESS; v->minv = 0; v->maxv = 100; return v; }
static void pi_setIndet(struct oview *v, SEL s, int b) { (void) s; v->indeterminate = B(b); view_mark(v); }
static long pi_indet(struct oview *v, SEL s) { (void) s; return v->indeterminate; }
static void pi_inc(struct oview *v, SEL s, double d) { (void) s; v->dval = fmin(v->maxv, v->dval + d); view_mark(v); }
static void pi_anim(struct oview *v, SEL s, void *o) { (void) v; (void) s; (void) o; }
/* 絵を見せる (NSImageView) */
static void *iv_cl_image(void *c, SEL s, struct oimage *i) {
    (void) c; (void) s;
    struct oview *v = class_createInstance_(C_NSImageView, 0);
    nc_initFrame(v, NULL, (NSRect) {{0, 0}, i ? i->size : (NSSize) {0, 0}});
    v->image = objc_retain(i);
    return ar(v);
}
static void iv_setScaling(struct oview *v, SEL s, long m) { (void) s; v->img_scaling = m; view_mark(v); }
/* 文字の場所 (NSTextView・かんたん) */
static void *tv_initFrame(struct oview *v, SEL s, NSRect f) {
    nv_initFrame(v, s, f);
    v->kind = KV_TEXTVIEW; v->editable = 1; v->selectable = 1; v->draws_bg = 1; v->wraps = 1;
    v->str = objc_retain(&cf_empty_str);
    return v;
}
static void *tv_string(struct oview *v, SEL s) { return nc_str(v, s); }
static void tv_setString(struct oview *v, SEL s, void *t) { nc_setStr(v, s, t); }
static void *tv_storage(struct oview *v, SEL s) { (void) v; (void) s; return NULL; }
static void *tv_scrollable(void *c, SEL s) {
    (void) c; (void) s;
    struct oview *sc = class_createInstance_(C_NSScrollView, 0);
    nv_initFrame(sc, NULL, (NSRect) {{0, 0}, {200, 100}});
    sc->kind = KV_SCROLL;
    struct oview *tv = class_createInstance_(C_NSTextView, 0);
    tv_initFrame(tv, NULL, sc->bounds);
    tv->autoresize = 2 | 16;
    view_add(sc, tv, -1);
    objc_release(tv);
    return ar(sc);
}
static void *sv_initFrame(struct oview *v, SEL s, NSRect f) { nv_initFrame(v, s, f); v->kind = KV_SCROLL; return v; }
static void *sv_doc(struct oview *v, SEL s) { (void) s; return v->subs && v->subs->n ? v->subs->v[0] : NULL; }
static void sv_setDoc(struct oview *v, SEL s, struct oview *d) {
    (void) s;
    while (v->subs && v->subs->n) view_detach(v->subs->v[0]);
    if (!d) return;
    if (d->frame.s.w <= 0) view_set_frame(d, (NSRect) {{0, 0}, v->frame.s});
    view_add(v, d, -1);
}
static void *sv_self(struct oview *v, SEL s) { (void) s; return v; }
static NSSize sv_content(struct oview *v, SEL s) { (void) s; return v->frame.s; }
static long sv_flipped(struct oview *v, SEL s) { (void) v; (void) s; return 1; }
/* 並べる (NSStackView・かんたん) */
static void stack_layout(struct oview *v) {
    double sp = v->spacing_set ? v->spacing : 8, pos = 0;
    int flip = view_flipped(v);
    for (long i = 0; v->subs && i < v->subs->n; i++) {
        struct oview *c = v->subs->v[i];
        if (c->hidden) continue;
        NSRect f = c->frame;
        if (f.s.w <= 0 || f.s.h <= 0) { nc_sizeToFit(c, NULL); f = c->frame; }
        if (!v->vertical) { f.o.x = pos; f.o.y = (v->frame.s.h - f.s.h) / 2; pos += f.s.w + sp; }
        else { f.o.x = v->align == 1 ? v->frame.s.w - f.s.w : v->align == 2 ? (v->frame.s.w - f.s.w) / 2 : 0; f.o.y = flip ? pos : v->frame.s.h - pos - f.s.h; pos += f.s.h + sp; }
        c->frame = f;
        c->bounds.s = f.s;
    }
    view_mark(v);
}
static void *st_cl_views(void *c, SEL s, struct cfarr *views) {
    (void) c; (void) s;
    struct oview *v = class_createInstance_(C_NSStackView, 0);
    nv_initFrame(v, NULL, (NSRect) {{0, 0}, {100, 100}});
    v->kind = KV_STACK;
    for (long i = 0; is_arr(views) && i < views->n; i++) view_add(v, views->v[i], -1);
    stack_layout(v);
    return ar(v);
}
static void *st_initFrame(struct oview *v, SEL s, NSRect f) { nv_initFrame(v, s, f); v->kind = KV_STACK; return v; }
static void st_addArranged(struct oview *v, SEL s, struct oview *c) { (void) s; view_add(v, c, -1); stack_layout(v); }
static void st_setOrient(struct oview *v, SEL s, long o) { (void) s; v->vertical = o == 1; stack_layout(v); }
static void st_setSpacing(struct oview *v, SEL s, double d) { (void) s; v->spacing = d; v->spacing_set = 1; stack_layout(v); }
static void st_setAlign(struct oview *v, SEL s, long a) { (void) s; v->align = a == 2 || a == 6 ? 1 : a == 9 || a == 10 || a == 12 ? 2 : 0; stack_layout(v); }
static void st_setFrame(struct oview *v, SEL s, NSRect f) { nv_setFrame(v, s, f); if (v->kind == KV_STACK) stack_layout(v); }
static void *st_arranged(struct oview *v, SEL s) { return nv_subs(v, s); }
/* 箱 (NSBox) */
static void *bx_initFrame(struct oview *v, SEL s, NSRect f) {
    nv_initFrame(v, s, f);
    v->kind = KV_BOX;
    struct oview *cv = class_createInstance_(C_NSView, 0);
    nv_initFrame(cv, NULL, (NSRect) {{6, 6}, {fmax(0, f.s.w - 12), fmax(0, f.s.h - 26)}});
    cv->autoresize = 2 | 16;
    view_add(v, cv, -1);
    objc_release(cv);
    return v;
}
static void *bx_content(struct oview *v, SEL s) { (void) s; return v->subs && v->subs->n ? v->subs->v[0] : NULL; }
static void bx_setTitle(struct oview *v, SEL s, void *t) { nc_setStr(v, s, t); }
static void *bx_title(struct oview *v, SEL s) { return nc_str(v, s); }

/* 部品の形を描く (Mac の見た目をまねない、こちらの形) */
static void fill_rgba(struct cgctx *c, double r, double g, double b, double a) { sh_SetRGBFill(c, r, g, b, a); }
static void round_rect(struct cgctx *c, NSRect r, double rad, int stroke) {
    struct cgpath *p = sh_CGPathCreateMutable();
    rad = fmin(rad, fmin(r.s.w, r.s.h) / 2);
    if (rad > 0) sh_CGPathAddRoundedRect(p, NULL, cgr(r), rad, rad);
    else sh_CGPathAddRect(p, NULL, cgr(r));
    sh_BeginPath(c);
    sh_CGContextAddPath(c, p);
    if (stroke) sh_StrokePath(c);
    else sh_FillPath(c);
    sh_CFRelease(p);
}
static void draw_caret(struct cgctx *c, struct oview *v, NSRect r, void *shown) {
    if (!v->win || v->win->first != v || !NSApp_v) return;
    NSSize z = ctl_text_size(v, shown);
    double lh = font_lineh(ctl_font(v));
    double x = r.o.x + (v->align == 2 ? (r.s.w + z.w) / 2 : v->align == 1 ? r.s.w : z.w) + 1;
    double y = r.o.y + (r.s.h - lh) / 2;
    fill_rgba(c, 0.1, 0.1, 0.1, 1);
    sh_FillRect(c, (CGRect) {{fmin(x, r.o.x + r.s.w - 1), y}, {1, lh}});
}
static void *bullets(void *str) {
    long n = sh_CFStringGetLength(str);
    struct cfstr *t = str_new_u16(NULL, 0);
    uint16_t b = 0x2022;
    for (long i = 0; i < n; i++) str_append_u16(t, &b, 1);
    return ar(t);
}
static void draw_control(struct oview *v) {
    struct cgctx *c = cur_cg();
    if (!c) return;
    NSRect r = v->bounds;
    double dim = v->enabled ? 1 : 0.45;
    double tc[4];
    col_or(v->text_color, tc, 0, 0, 0, 0.85);
    void *tcol = color_make(tc[0], tc[1], tc[2], tc[3] * dim);
    switch (v->kind) {
        case KV_BUTTON: {
            if (v->btype == 3 || v->btype == 4) {
                double bs = 14, by = r.o.y + (r.s.h - bs) / 2;
                NSRect box = {{r.o.x + 1, by}, {bs, bs}};
                fill_rgba(c, v->state ? 0.16 : 1, v->state ? 0.45 : 1, v->state ? 0.85 : 1, dim);
                round_rect(c, box, v->btype == 4 ? bs / 2 : 3, 0);
                sh_SetRGBStroke(c, 0.55, 0.55, 0.55, dim);
                round_rect(c, box, v->btype == 4 ? bs / 2 : 3, 1);
                if (v->state) {
                    fill_rgba(c, 1, 1, 1, 1);
                    if (v->btype == 4) round_rect(c, (NSRect) {{box.o.x + 4.5, box.o.y + 4.5}, {5, 5}}, 2.5, 0);
                    else {
                        sh_SetRGBStroke(c, 1, 1, 1, 1);
                        sh_SetLineWidth(c, 2);
                        sh_BeginPath(c);
                        int fl = cur_flipped();
                        double y0 = fl ? box.o.y + 7 : box.o.y + 7, y1 = fl ? box.o.y + 10.5 : box.o.y + 3.5, y2 = fl ? box.o.y + 3.5 : box.o.y + 10.5;
                        sh_MoveToPoint(c, box.o.x + 3.5, y0);
                        sh_AddLineToPoint(c, box.o.x + 6, y1);
                        sh_AddLineToPoint(c, box.o.x + 10.5, y2);
                        sh_StrokePath(c);
                    }
                }
                text_line_in(v->str, ctl_font(v), tcol, 0, (NSRect) {{r.o.x + bs + 6, r.o.y}, {r.s.w - bs - 6, r.s.h}}, 0);
                break;
            }
            int on = v->highlighted || ((v->btype == 1 || v->btype == 6) && v->state);
            if (v->bezel) {
                NSRect b = {{r.o.x + 2, r.o.y + 2}, {r.s.w - 4, r.s.h - 4}};
                if (v->is_default && !on) fill_rgba(c, 0.16, 0.45, 0.85, dim);
                else if (on) fill_rgba(c, 0.62, 0.68, 0.76, 1);
                else fill_rgba(c, 0.98, 0.98, 0.98, dim);
                round_rect(c, b, 5, 0);
                sh_SetRGBStroke(c, 0.6, 0.6, 0.6, dim);
                round_rect(c, b, 5, 1);
                if (v->is_default && !on) { void *w = color_make(1, 1, 1, 1); objc_release(tcol); tcol = w; }
            } else if (on) {
                fill_rgba(c, 0, 0, 0, 0.12);
                round_rect(c, r, 4, 0);
            }
            NSRect tr = {{r.o.x + 4, r.o.y}, {r.s.w - 8, r.s.h}};
            if (v->image) {
                struct oimage *im = v->image;
                double ih = fmin(im->size.h, r.s.h - 6), iw = im->size.h > 0 ? im->size.w * ih / im->size.h : 0;
                int has_t = sh_CFStringGetLength(v->str) > 0;
                NSRect ir = {{has_t ? r.o.x + 6 : r.o.x + (r.s.w - iw) / 2, r.o.y + (r.s.h - ih) / 2}, {iw, ih}};
                img_draw(im, ir, dim);
                if (has_t) { tr.o.x = ir.o.x + iw + 4; tr.s.w = r.s.w - (tr.o.x - r.o.x) - 4; }
            }
            text_line_in(v->str, ctl_font(v), tcol, v->image ? 0 : 2, tr, 0);
            break;
        }
        case KV_TEXT: {
            NSRect in = r;
            if (v->bezeled || v->bordered || v->draws_bg) {
                double bg[4];
                col_or(v->bg_color, bg, 1, 1, 1, 1);
                if (v->draws_bg || v->bezeled) { fill_rgba(c, bg[0], bg[1], bg[2], bg[3]); sh_FillRect(c, cgr(r)); }
                if (v->bezeled || v->bordered) {
                    int focus = v->win && v->win->first == v;
                    if (focus) { sh_SetRGBStroke(c, 0.16, 0.45, 0.85, 1); sh_SetLineWidth(c, 2); }
                    else { sh_SetRGBStroke(c, 0.65, 0.65, 0.65, 1); sh_SetLineWidth(c, 1); }
                    sh_StrokeRect(c, (CGRect) {{r.o.x + 0.5, r.o.y + 0.5}, {r.s.w - 1, r.s.h - 1}});
                }
                in = (NSRect) {{r.o.x + 4, r.o.y + 1}, {r.s.w - 8, r.s.h - 2}};
            } else in = (NSRect) {{r.o.x + 2, r.o.y}, {r.s.w - 4, r.s.h}};
            void *shown = v->secure ? bullets(v->str) : v->str;
            if (sh_CFStringGetLength(shown) == 0 && v->placeholder) {
                void *pc = color_make(0, 0, 0, 0.3);
                text_line_in(v->placeholder, ctl_font(v), pc, v->align, in, 0);
                objc_release(pc);
            } else if (v->wraps && !v->editable) {
                struct cfastr *x = astr_with(shown, ctl_font(v), tcol, v->align, 1);
                astr_draw_rect(x, in);
                sh_CFRelease(x);
            } else text_line_in(shown, ctl_font(v), tcol, v->align, in, 0);
            if (v->editable) draw_caret(c, v, in, shown);
            break;
        }
        case KV_SLIDER: {
            double t = v->maxv > v->minv ? (v->dval - v->minv) / (v->maxv - v->minv) : 0;
            if (!v->vertical) {
                double y = r.o.y + r.s.h / 2, x0 = r.o.x + 8, w = r.s.w - 16;
                fill_rgba(c, 0.78, 0.78, 0.78, dim);
                round_rect(c, (NSRect) {{x0, y - 2}, {w, 4}}, 2, 0);
                fill_rgba(c, 0.16, 0.45, 0.85, dim);
                round_rect(c, (NSRect) {{x0, y - 2}, {w * t, 4}}, 2, 0);
                fill_rgba(c, 1, 1, 1, 1);
                NSRect k = {{x0 + w * t - 8, y - 8}, {16, 16}};
                round_rect(c, k, 8, 0);
                sh_SetRGBStroke(c, 0.55, 0.55, 0.55, 1);
                round_rect(c, k, 8, 1);
            } else {
                double x = r.o.x + r.s.w / 2, y0 = r.o.y + 8, h = r.s.h - 16;
                if (cur_flipped()) t = 1 - t;
                fill_rgba(c, 0.78, 0.78, 0.78, dim);
                round_rect(c, (NSRect) {{x - 2, y0}, {4, h}}, 2, 0);
                fill_rgba(c, 1, 1, 1, 1);
                NSRect k = {{x - 8, y0 + h * t - 8}, {16, 16}};
                round_rect(c, k, 8, 0);
                sh_SetRGBStroke(c, 0.55, 0.55, 0.55, 1);
                round_rect(c, k, 8, 1);
            }
            break;
        }
        case KV_PROGRESS: {
            double t = v->maxv > v->minv ? (v->dval - v->minv) / (v->maxv - v->minv) : 0;
            if (v->indeterminate) t = fmod(now_sec(), 1.0);
            double y = r.o.y + r.s.h / 2;
            fill_rgba(c, 0.85, 0.85, 0.85, 1);
            round_rect(c, (NSRect) {{r.o.x, y - 3}, {r.s.w, 6}}, 3, 0);
            fill_rgba(c, 0.16, 0.45, 0.85, 1);
            round_rect(c, (NSRect) {{r.o.x, y - 3}, {r.s.w * fmax(0, fmin(1, t)), 6}}, 3, 0);
            break;
        }
        case KV_IMAGE: {
            struct oimage *im = v->image;
            if (!im || im->size.w <= 0 || im->size.h <= 0) break;
            NSRect d = r;
            if (v->img_scaling == 1) d = r; /* 合わせて伸ばす */
            else {
                double k = fmin(r.s.w / im->size.w, r.s.h / im->size.h);
                if (v->img_scaling == 2 || (v->img_scaling == 0 && k > 1)) k = fmin(1, k);
                if (v->img_scaling == 3) k = fmin(r.s.w / im->size.w, r.s.h / im->size.h);
                d.s = (NSSize) {im->size.w * k, im->size.h * k};
                d.o = (NSPoint) {r.o.x + (r.s.w - d.s.w) / 2, r.o.y + (r.s.h - d.s.h) / 2};
            }
            img_draw(im, d, 1);
            break;
        }
        case KV_TEXTVIEW: {
            if (v->draws_bg) { double bg[4]; col_or(v->bg_color, bg, 1, 1, 1, 1); fill_rgba(c, bg[0], bg[1], bg[2], bg[3]); sh_FillRect(c, cgr(r)); }
            NSRect in = {{r.o.x + 4, r.o.y + 2}, {r.s.w - 8, r.s.h - 4}};
            struct cfastr *x = astr_with(v->str, ctl_font(v), tcol, v->align == 4 ? -1 : v->align, 1);
            astr_draw_rect(x, in);
            sh_CFRelease(x);
            break;
        }
        case KV_BOX: {
            sh_SetRGBStroke(c, 0.75, 0.75, 0.75, 1);
            round_rect(c, (NSRect) {{r.o.x + 0.5, r.o.y + 0.5}, {r.s.w - 1, r.s.h - 17}}, 5, 1);
            if (v->str && sh_CFStringGetLength(v->str)) {
                NSRect tr = {{r.o.x + 4, cur_flipped() ? r.o.y : r.o.y + r.s.h - 16}, {r.s.w - 8, 16}};
                text_line_in(v->str, ctl_font(v), tcol, 0, tr, 0);
            }
            break;
        }
        case KV_SCROLL: {
            sh_SetRGBStroke(c, 0.7, 0.7, 0.7, 1);
            sh_StrokeRect(c, (CGRect) {{r.o.x + 0.5, r.o.y + 0.5}, {r.s.w - 1, r.s.h - 1}});
            break;
        }
        default: break;
    }
    objc_release(tcol);
}
static void nc_drawRect(struct oview *v, SEL s, NSRect r) { (void) s; (void) r; draw_control(v); }
static long nc_flipped(struct oview *v, SEL s) { (void) s; return v->kind == KV_TEXTVIEW || v->kind == KV_STACK ? 1 : 0; }

/* ---------------------------------------------------------------- NSWindow */

static struct owin *key_win;
static void win_order_front(struct owin *w);
static void wmake_first(struct owin *w, void *r) {
    if (!w || w->first == r) return;
    void *old = w->first;
    if (old && responds(old, s_resignFirstResponder) && !callL0(old, s_resignFirstResponder)) return;
    w->first = r;
    if (r && responds(r, s_becomeFirstResponder)) callL0(r, s_becomeFirstResponder);
    if (old && obj_kind(old) == K_OBJ && cls_is_sub(obj_class(old), C_NSView)) view_mark(old);
    if (r && obj_kind(r) == K_OBJ && cls_is_sub(obj_class(r), C_NSView)) view_mark(r);
}
static void *wn_initRect(struct owin *w, SEL s, NSRect r, unsigned long style, unsigned long backing, int defer) {
    (void) s; (void) backing; (void) defer;
    w->style = style;
    double th = (style & 1) ? TITLE_H : 0;
    w->frame = (NSRect) {r.o, {r.s.w, r.s.h + th}};
    w->released_when_closed = !cls_is_sub(obj_class(w), C_NSPanel);
    w->is_panel = cls_is_sub(obj_class(w), C_NSPanel);
    w->num = ak_next_num++;
    w->title = objc_retain(&cf_empty_str);
    struct oview *cv = class_createInstance_(C_NSView, 0);
    nv_initFrame(cv, NULL, (NSRect) {{0, 0}, r.s});
    cv->autoresize = 2 | 16;
    cv->next = w;
    w->content = cv;
    view_set_window(cv, w);
    return w;
}
static void *wn_initRectScreen(struct owin *w, SEL s, NSRect r, unsigned long st, unsigned long b, int d, void *scr) { (void) scr; return wn_initRect(w, s, r, st, b, d); }
static void *wn_init(struct owin *w, SEL s) { return wn_initRect(w, s, (NSRect) {{0, 0}, {480, 270}}, 15, 2, 0); }
static double title_h(struct owin *w) { return (w->style & 1) && !(w->style & (1u << 15)) ? TITLE_H : 0; }
static NSRect wn_contentRectFor(struct owin *w, SEL s, NSRect f) { (void) s; f.s.h -= title_h(w); return f; }
static NSRect wn_frameRectFor(struct owin *w, SEL s, NSRect c) { (void) s; c.s.h += title_h(w); return c; }
static NSRect wn_cl_contentRect(void *c, SEL s, NSRect f, unsigned long st) { (void) c; (void) s; if (st & 1) f.s.h -= TITLE_H; return f; }
static NSRect wn_cl_frameRect(void *c, SEL s, NSRect r, unsigned long st) { (void) c; (void) s; if (st & 1) r.s.h += TITLE_H; return r; }
static void *wn_content(struct owin *w, SEL s) { (void) s; return w->content; }
static void wn_setContent(struct owin *w, SEL s, struct oview *v) {
    (void) s;
    if (v == w->content) return;
    struct oview *old = w->content;
    if (old) { view_set_window(old, NULL); if (old->next == w) old->next = NULL; }
    w->content = objc_retain(v);
    if (v) {
        objc_retain(v);
        view_detach(v);
        objc_release(v);
        if (!v->next) v->next = w;
        else if (v->vc) ((struct ovc *) v->vc)->next = w;
        NSRect f = {{0, 0}, {w->frame.s.w, w->frame.s.h - title_h(w)}};
        view_set_frame(v, f);
        view_set_window(v, w);
    }
    objc_release(old);
    ak_wake_dirty();
}
static void *wn_title(struct owin *w, SEL s) { (void) s; return w->title; }
static void wn_setTitle(struct owin *w, SEL s, void *t) { (void) s; void *c = sh_CFStringCreateCopy(NULL, t ? t : (void *) &cf_empty_str); objc_release(w->title); w->title = c; ak_wake_dirty(); }
static void win_note(struct owin *w, const char *name, const char *dsel) {
    void *n = str_new_c(name);
    struct onote *nt = note_make(n, w, NULL);
    sh_CFRelease(n);
    if (dsel) dcall1(w->delegate, dsel, nt);
    note_post(nt);
    objc_release(nt);
}
static void win_set_key(struct owin *w) {
    if (key_win == w) return;
    struct owin *old = key_win;
    key_win = w;
    if (old) win_note(old, "NSWindowDidResignKeyNotification", "windowDidResignKey:");
    if (w) {
        if (!w->first && w->initial_first) wmake_first(w, w->initial_first);
        win_note(w, "NSWindowDidBecomeKeyNotification", "windowDidBecomeKey:");
    }
    ak_wake_dirty();
}
static void ak_connect(void);
static void win_order_front(struct owin *w) {
    if (!ak_windows) ak_windows = arr_new(1);
    objc_retain(w);
    for (long i = 0; i < ak_windows->n; i++) if (ak_windows->v[i] == w) { sh_CFArrayRemoveValueAtIndex(ak_windows, i); break; }
    long at = ak_windows->n;
    while (at > 0 && ((struct owin *) ak_windows->v[at - 1])->level > w->level) at--;
    sh_CFArrayInsertValueAtIndex(ak_windows, at, w);
    objc_release(w);
    w->visible = 1;
    w->closed = 0;
    ak_connect();
    ak_wake_dirty();
}
static void wn_makeKeyFront(struct owin *w, SEL s, void *sender) { (void) s; (void) sender; win_order_front(w); win_set_key(w); }
static void wn_orderFront(struct owin *w, SEL s, void *sender) { (void) s; (void) sender; win_order_front(w); }
static void wn_makeKey(struct owin *w, SEL s) { (void) s; win_set_key(w); }
static void win_remove(struct owin *w) {
    w->visible = 0;
    if (ak_windows) for (long i = 0; i < ak_windows->n; i++) if (ak_windows->v[i] == w) {
        objc_retain(w);
        sh_CFArrayRemoveValueAtIndex(ak_windows, i);
        objc_autorelease(w);
        break;
    }
    if (key_win == w) {
        key_win = NULL;
        for (long i = ak_windows ? ak_windows->n - 1 : -1; i >= 0; i--) {
            struct owin *o = ak_windows->v[i];
            if (o->visible) { win_set_key(o); break; }
        }
    }
    ak_wake_dirty();
}
static void wn_orderOut(struct owin *w, SEL s, void *sender) { (void) s; (void) sender; win_remove(w); }
static void wn_setVisible(struct owin *w, SEL s, int v) { (void) s; if (B(v)) win_order_front(w); else win_remove(w); }
static void app_check_last_window(void);
static void wn_close(struct owin *w, SEL s) {
    (void) s;
    if (w->closed) return;
    w->closed = 1;
    objc_retain(w);
    win_note(w, "NSWindowWillCloseNotification", "windowWillClose:");
    win_remove(w);
    app_check_last_window();
    if (w->released_when_closed) objc_release(w);
    objc_autorelease(w);
}
static void wn_performClose(struct owin *w, SEL s, void *sender) {
    (void) sender;
    SEL q = sel_intern("windowShouldClose:");
    if (w->delegate && responds(w->delegate, q) && !callL1(w->delegate, q, w)) return;
    SEL c = sel_intern("close");
    call0(w, c);
    (void) s;
}
static long wn_isVisible(struct owin *w, SEL s) { (void) s; return w->visible; }
static long wn_isKey(struct owin *w, SEL s) { (void) s; return key_win == w; }
static NSRect wn_frame(struct owin *w, SEL s) { (void) s; return w->frame; }
static NSRect wn_contentLayoutRect(struct owin *w, SEL s) { (void) s; return (NSRect) {{0, 0}, {w->frame.s.w, w->frame.s.h - title_h(w)}}; }
static void win_set_frame(struct owin *w, NSRect f) {
    NSRect old = w->frame;
    w->frame = f;
    if (w->content) view_set_frame(w->content, (NSRect) {{0, 0}, {f.s.w, f.s.h - title_h(w)}});
    if (old.s.w != f.s.w || old.s.h != f.s.h) win_note(w, "NSWindowDidResizeNotification", "windowDidResize:");
    if (old.o.x != f.o.x || old.o.y != f.o.y) win_note(w, "NSWindowDidMoveNotification", "windowDidMove:");
    ak_wake_dirty();
}
static void wn_setFrameDisplay(struct owin *w, SEL s, NSRect f, int d) { (void) s; (void) d; win_set_frame(w, f); }
static void wn_setFrameDisplayAnim(struct owin *w, SEL s, NSRect f, int d, int a) { (void) a; wn_setFrameDisplay(w, s, f, d); }
static void wn_setFrameOrigin(struct owin *w, SEL s, NSPoint p) { (void) s; win_set_frame(w, (NSRect) {p, w->frame.s}); }
static void wn_setFrameTopLeft(struct owin *w, SEL s, NSPoint p) { (void) s; win_set_frame(w, (NSRect) {{p.x, p.y - w->frame.s.h}, w->frame.s}); }
static NSPoint wn_cascade(struct owin *w, SEL s, NSPoint p) {
    (void) s;
    if (p.x == 0 && p.y == 0) return (NSPoint) {w->frame.o.x, w->frame.o.y + w->frame.s.h};
    win_set_frame(w, (NSRect) {{p.x, p.y - w->frame.s.h}, w->frame.s});
    return (NSPoint) {p.x + 20, p.y - 20};
}
static void wn_setContentSize(struct owin *w, SEL s, NSSize z) {
    (void) s;
    double top = w->frame.o.y + w->frame.s.h;
    win_set_frame(w, (NSRect) {{w->frame.o.x, top - z.h - title_h(w)}, {z.w, z.h + title_h(w)}});
}
static void wn_center(struct owin *w, SEL s) {
    (void) s;
    w->frame.o.x = floor((1440 - w->frame.s.w) / 2);
    w->frame.o.y = floor((900 - w->frame.s.h) * 2 / 3);
    ak_wake_dirty();
}
static void *wn_delegate(struct owin *w, SEL s) { (void) s; return w->delegate; }
static void wn_setDelegate(struct owin *w, SEL s, void *d) { (void) s; w->delegate = d; }
static void *wn_first(struct owin *w, SEL s) { (void) s; return w->first ? w->first : w; }
static long wn_makeFirst(struct owin *w, SEL s, void *r) {
    (void) s;
    if (r == w) r = NULL;
    if (r && responds(r, s_acceptsFirstResponder) && !callL0(r, s_acceptsFirstResponder)) return 0;
    wmake_first(w, r);
    return 1;
}
static void wn_setAccMoved(struct owin *w, SEL s, int b) { (void) s; w->accepts_moved = B(b); }
static long wn_accMoved(struct owin *w, SEL s) { (void) s; return w->accepts_moved; }
static void wn_setBg(struct owin *w, SEL s, void *c) { (void) s; dset(&w->bg, c); ak_wake_dirty(); }
static void *wn_bg(struct owin *w, SEL s) { (void) s; return w->bg ? w->bg : cl_winBg(NULL, NULL); }
static void wn_setRWC(struct owin *w, SEL s, int b) { (void) s; w->released_when_closed = B(b); }
static long wn_RWC(struct owin *w, SEL s) { (void) s; return w->released_when_closed; }
static unsigned long wn_style(struct owin *w, SEL s) { (void) s; return w->style; }
static void wn_setStyle(struct owin *w, SEL s, unsigned long st) {
    (void) s;
    double ch = w->frame.s.h - title_h(w);
    w->style = st;
    w->frame.s.h = ch + title_h(w);
    ak_wake_dirty();
}
static void wn_setLevel(struct owin *w, SEL s, long l) { (void) s; w->level = l; }
static long wn_level(struct owin *w, SEL s) { (void) s; return w->level; }
static double wn_scale(struct owin *w, SEL s) { (void) w; (void) s; return 2; }
static long wn_num(struct owin *w, SEL s) { (void) s; return w->num; }
static void *wn_wc(struct owin *w, SEL s) { (void) s; return w->wc; }
static void wn_setWC(struct owin *w, SEL s, void *c) { (void) s; w->wc = c; }
static void *wn_vc(struct owin *w, SEL s) { (void) s; return w->vc; }
static void *vc_view(struct ovc *c, SEL s);
static void wn_setVC(struct owin *w, SEL s, struct ovc *vc) {
    dset(&w->vc, vc);
    if (!vc) return;
    struct oview *v = vc_view(vc, s);
    if (v && v->frame.s.w > 0 && v->frame.s.h > 0) wn_setContentSize(w, s, v->frame.s);
    if (vc->title && sh_CFStringGetLength(w->title) == 0) wn_setTitle(w, s, vc->title);
    wn_setContent(w, s, v);
    if (v) v->next = vc, vc->next = w;
}
static void *wn_cl_withVC(void *c, SEL s, struct ovc *vc) {
    struct owin *w = class_createInstance_(c, 0);
    wn_initRect(w, s, (NSRect) {{200, 200}, {480, 270}}, 15, 2, 0);
    wn_setVC(w, s, vc);
    return ar(w);
}
static void *wn_initialFirst(struct owin *w, SEL s) { (void) s; return w->initial_first; }
static void wn_setInitialFirst(struct owin *w, SEL s, void *v) { (void) s; w->initial_first = v; }
static void wn_display(struct owin *w, SEL s) { (void) w; (void) s; ak_wake_dirty(); ak_render(); }
static void wn_setViewsNeed(struct owin *w, SEL s, int b) { (void) w; (void) s; if (B(b)) ak_wake_dirty(); }
static void wn_setMin(struct owin *w, SEL s, NSSize z) { (void) s; w->minsz = z; }
static NSSize wn_min(struct owin *w, SEL s) { (void) s; return w->minsz; }
static NSPoint wn_toScreen(struct owin *w, SEL s, NSPoint p) { (void) s; return (NSPoint) {p.x + w->frame.o.x, p.y + w->frame.o.y}; }
static NSPoint wn_fromScreen(struct owin *w, SEL s, NSPoint p) { (void) s; return (NSPoint) {p.x - w->frame.o.x, p.y - w->frame.o.y}; }
static NSRect wn_rectToScreen(struct owin *w, SEL s, NSRect r) { (void) s; r.o.x += w->frame.o.x; r.o.y += w->frame.o.y; return r; }
static NSRect wn_rectFromScreen(struct owin *w, SEL s, NSRect r) { (void) s; r.o.x -= w->frame.o.x; r.o.y -= w->frame.o.y; return r; }
static NSPoint wn_mouseLoc(struct owin *w, SEL s) { return wn_fromScreen(w, s, ak_mouse_screen); }
static void *wn_screen(struct owin *w, SEL s);
static void wn_dealloc(struct owin *w, SEL s) {
    (void) s;
    if (key_win == w) key_win = NULL;
    if (w->content) { view_set_window(w->content, NULL); objc_release(w->content); }
    objc_release(w->title);
    objc_release(w->bg);
    objc_release(w->vc);
    objc_dispose(w);
}
static void *wn_fieldEditor(struct owin *w, SEL s, int c, void *o) { (void) w; (void) s; (void) c; (void) o; return NULL; }
static void wn_keyDown(struct owin *w, SEL s, struct oevent *e) { (void) w; (void) s; (void) e; }
static void deliver_event(struct owin *w, struct oevent *e);
static void wn_sendEvent(struct owin *w, SEL s, struct oevent *e) { (void) s; deliver_event(w, e); }
static void *wn_standardButton(struct owin *w, SEL s, long b) { (void) w; (void) s; (void) b; return NULL; }

/* ---------------------------------------------------------------- 画面 (NSScreen) */

static struct { struct ohdr h; void *isa; } main_screen = {{OHDR_MAGIC, -1, 0, 0}, NULL};
static void *sc_main(void *c, SEL s) { (void) c; (void) s; return &main_screen.isa; }
static void *sc_screens(void *c, SEL s) { (void) c; (void) s; struct cfarr *a = arr_new(1); arr_push(a, &main_screen.isa); return ar(a); }
static NSRect sc_frame(void *o, SEL s) { (void) o; (void) s; return (NSRect) {{0, 0}, {1440, 900}}; }
static NSRect sc_visible(void *o, SEL s) { (void) o; (void) s; return (NSRect) {{0, 0}, {1440, 875}}; }
static double sc_scale(void *o, SEL s) { (void) o; (void) s; return 2; }
static void *sc_desc(void *o, SEL s) { (void) o; (void) s; return ar(dict_new(1)); }
static void *sc_name(void *o, SEL s) { (void) o; (void) s; return ar(str_new_c("Bionic Runner")); }
static void *wn_screen(struct owin *w, SEL s) { (void) w; return sc_main(NULL, s); }

/* ---------------------------------------------------------------- 献立 (NSMenu・覚えるだけ。キーの近道だけ使う) */

static void *mn_initTitle(struct omenu *m, SEL s, void *t) { (void) s; m->title = objc_retain(t); m->items = arr_new(1); m->autoenable = 1; return m; }
static void *mn_init(struct omenu *m, SEL s) { return mn_initTitle(m, s, &cf_empty_str); }
static void mn_dealloc(struct omenu *m, SEL s) { (void) s; objc_release(m->title); sh_CFRelease(m->items); objc_dispose(m); }
static void mn_add(struct omenu *m, SEL s, void *it) { (void) s; if (it) { if (!m->items) m->items = arr_new(1); arr_push(m->items, it); } }
static void *mi_initFull(struct omitem *i, SEL s, void *t, SEL a, void *k);
static void *mn_addWith(struct omenu *m, SEL s, void *t, SEL a, void *k) {
    struct omitem *i = mi_initFull(class_createInstance_(C_NSMenuItem, 0), s, t, a, k);
    mn_add(m, s, i);
    objc_release(i);
    return i;
}
static void mn_insert(struct omenu *m, SEL s, void *it, long at) { (void) s; if (it) sh_CFArrayInsertValueAtIndex(m->items, at, it); }
static void mn_removeAt(struct omenu *m, SEL s, long at) { (void) s; sh_CFArrayRemoveValueAtIndex(m->items, at); }
static void mn_removeAll(struct omenu *m, SEL s) { (void) s; sh_CFArrayRemoveAllValues(m->items); }
static void *mn_items(struct omenu *m, SEL s) { (void) s; return ar(arr_from((const void *const *) m->items->v, m->items->n)); }
static long mn_count(struct omenu *m, SEL s) { (void) s; return m->items ? m->items->n : 0; }
static void *mn_itemAt(struct omenu *m, SEL s, long i) { (void) s; return i >= 0 && i < m->items->n ? m->items->v[i] : NULL; }
static void *mn_itemTitled(struct omenu *m, SEL s, void *t) {
    (void) s;
    for (long i = 0; i < m->items->n; i++) if (obj_eq(((struct omitem *) m->items->v[i])->title, t)) return m->items->v[i];
    return NULL;
}
static void *mn_itemTag(struct omenu *m, SEL s, long t) {
    (void) s;
    for (long i = 0; i < m->items->n; i++) if (((struct omitem *) m->items->v[i])->tag == t) return m->items->v[i];
    return NULL;
}
static void mn_setSub(struct omenu *m, SEL s, struct omenu *sub, struct omitem *it) { (void) m; (void) s; if (it) dset(&it->submenu, sub); }
static void *mn_title(struct omenu *m, SEL s) { (void) s; return m->title; }
static void mn_setTitle(struct omenu *m, SEL s, void *t) { (void) s; dset(&m->title, t); }
static void mn_setAutoenable(struct omenu *m, SEL s, int b) { (void) s; m->autoenable = B(b); }
static void *mi_sep(void *c, SEL s) { (void) c; (void) s; struct omitem *i = class_createInstance_(C_NSMenuItem, 0); i->sep = 1; i->enabled = 1; i->title = objc_retain(&cf_empty_str); return ar(i); }
static void *mi_initFull(struct omitem *i, SEL s, void *t, SEL a, void *k) {
    (void) s;
    i->title = objc_retain(t ? t : (void *) &cf_empty_str);
    i->action = a;
    i->key = objc_retain(k ? k : (void *) &cf_empty_str);
    i->mask = 1 << 20;
    i->enabled = 1;
    return i;
}
static void *mi_init(struct omitem *i, SEL s) { return mi_initFull(i, s, NULL, NULL, NULL); }
static void mi_dealloc(struct omitem *i, SEL s) { (void) s; objc_release(i->title); objc_release(i->key); objc_release(i->submenu); objc_release(i->rep); objc_release(i->image); objc_dispose(i); }
#define MI_OBJ(get, set, f) \
    static void *mi_##get(struct omitem *i, SEL s) { (void) s; return i->f; } \
    static void mi_##set(struct omitem *i, SEL s, void *v) { (void) s; dset(&i->f, v); }
MI_OBJ(title, setTitle, title)
MI_OBJ(key, setKey, key)
MI_OBJ(submenu, setSubmenu, submenu)
MI_OBJ(rep, setRep, rep)
MI_OBJ(image, setImage, image)
static void *mi_target(struct omitem *i, SEL s) { (void) s; return i->target; }
static void mi_setTarget(struct omitem *i, SEL s, void *t) { (void) s; i->target = t; }
static SEL mi_action(struct omitem *i, SEL s) { (void) s; return i->action; }
static void mi_setAction(struct omitem *i, SEL s, SEL a) { (void) s; i->action = a; }
static unsigned long mi_mask(struct omitem *i, SEL s) { (void) s; return i->mask; }
static void mi_setMask(struct omitem *i, SEL s, unsigned long m) { (void) s; i->mask = m; }
static long mi_tag(struct omitem *i, SEL s) { (void) s; return i->tag; }
static void mi_setTag(struct omitem *i, SEL s, long t) { (void) s; i->tag = t; }
static long mi_state(struct omitem *i, SEL s) { (void) s; return i->state; }
static void mi_setState(struct omitem *i, SEL s, long st) { (void) s; i->state = (int) st; }
static long mi_enabled(struct omitem *i, SEL s) { (void) s; return i->enabled; }
static void mi_setEnabled(struct omitem *i, SEL s, int b) { (void) s; i->enabled = B(b); }
static long mi_hidden(struct omitem *i, SEL s) { (void) s; return i->hidden; }
static void mi_setHidden(struct omitem *i, SEL s, int b) { (void) s; i->hidden = B(b); }
static long mi_isSep(struct omitem *i, SEL s) { (void) s; return i->sep; }
static long mi_hasSub(struct omitem *i, SEL s) { (void) s; return i->submenu != NULL; }
static long send_action(SEL a, void *to, void *from);
/* キーの近道を献立から探す */
static int menu_key(struct omenu *m, struct oevent *e) {
    for (long i = 0; m && m->items && i < m->items->n; i++) {
        struct omitem *it = m->items->v[i];
        if (it->submenu && menu_key(it->submenu, e)) return 1;
        if (!it->enabled || it->hidden || !it->action || !it->key || sh_CFStringGetLength(it->key) == 0) continue;
        unsigned long need = it->mask & ((1 << 17) | (1 << 18) | (1 << 19) | (1 << 20));
        const char *k = str_c(it->key);
        unsigned long have = e->flags & ((1 << 17) | (1 << 18) | (1 << 19) | (1 << 20));
        int upper = k[0] >= 'A' && k[0] <= 'Z' && !k[1];
        if (upper) need |= 1 << 17;
        if (need != have) continue;
        const char *c = str_c(e->chars_ign ? e->chars_ign : e->chars);
        if (strlen(c) == strlen(k) && strncasecmp(c, k, strlen(k)) == 0) {
            send_action(it->action, it->target, it);
            return 1;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- NSViewController・NSWindowController */

static void *vc_initNib(struct ovc *c, SEL s, void *nib, void *bundle) {
    (void) s; (void) bundle;
    c->nib = objc_retain(nib);
    if (nib) fprintf(stderr, "machorun: nib (%s) は読めません。view はコードで作ってください\n", str_c(nib));
    return c;
}
static void *vc_init(struct ovc *c, SEL s) { return vc_initNib(c, s, NULL, NULL); }
static void vc_loadView(struct ovc *c, SEL s) {
    (void) s;
    struct oview *v = class_createInstance_(C_NSView, 0);
    nv_initFrame(v, NULL, (NSRect) {{0, 0}, {c->pref.w > 0 ? c->pref.w : 480, c->pref.h > 0 ? c->pref.h : 270}});
    c->view = v;
    v->vc = c;
    v->next = c;
}
static void *vc_view(struct ovc *c, SEL s) {
    (void) s;
    if (!c->view) {
        call0(c, s_loadView);
        if (c->view) call0(c, s_viewDidLoad);
    }
    return c->view;
}
static void vc_setView(struct ovc *c, SEL s, struct oview *v) {
    (void) s;
    if (c->view == v) return;
    if (c->view && ((struct oview *) c->view)->vc == c) ((struct oview *) c->view)->vc = NULL;
    dset(&c->view, v);
    if (v) { v->vc = c; c->next = v->next; v->next = c; }
}
static long vc_loaded(struct ovc *c, SEL s) { (void) s; return c->view != NULL; }
static void *vc_title(struct ovc *c, SEL s) { (void) s; return c->title; }
static void vc_setTitle(struct ovc *c, SEL s, void *t) { (void) s; dset(&c->title, t); }
static void *vc_rep(struct ovc *c, SEL s) { (void) s; return c->rep; }
static void vc_setRep(struct ovc *c, SEL s, void *r) { (void) s; dset(&c->rep, r); }
static NSSize vc_pref(struct ovc *c, SEL s) { (void) s; return c->pref; }
static void vc_setPref(struct ovc *c, SEL s, NSSize z) { (void) s; c->pref = z; }
static void vc_dealloc(struct ovc *c, SEL s) {
    (void) s;
    if (c->view && ((struct oview *) c->view)->vc == c) { ((struct oview *) c->view)->vc = NULL; if (((struct oview *) c->view)->next == c) ((struct oview *) c->view)->next = NULL; }
    objc_release(c->view); objc_release(c->title); objc_release(c->rep); objc_release(c->nib);
    objc_dispose(c);
}
static void *vc_viewWin(struct ovc *c, SEL s) { (void) s; return c->view ? ((struct oview *) c->view)->win : NULL; }
static void vc_addChild(struct ovc *c, SEL s, void *ch) { (void) c; (void) s; (void) ch; }
static void *wc_initWin(struct owc *c, SEL s, struct owin *w) { (void) s; c->win = objc_retain(w); if (w) w->wc = c; return c; }
static void *wc_initNib(struct owc *c, SEL s, void *nib) {
    (void) s;
    fprintf(stderr, "machorun: nib (%s) は読めません。窓はコードで作ってください\n", str_c(nib));
    return c;
}
static void *wc_window(struct owc *c, SEL s) {
    (void) s;
    if (!c->win && dhas(c, "loadWindow")) dcall0(c, "loadWindow");
    return c->win;
}
static void wc_setWindow(struct owc *c, SEL s, struct owin *w) { (void) s; dset((void **) &c->win, w); if (w) w->wc = c; }
static void wc_show(struct owc *c, SEL s, void *sender) { (void) sender; struct owin *w = wc_window(c, s); if (w) wn_makeKeyFront(w, s, c); }
static void wc_close(struct owc *c, SEL s) { if (c->win) call0(c->win, sel_intern("close")); (void) s; }
static void *wc_vc(struct owc *c, SEL s) { return c->win ? wn_vc(c->win, s) : NULL; }
static void wc_setVC(struct owc *c, SEL s, void *vc) { if (c->win) wn_setVC(c->win, s, vc); }
static void wc_dealloc(struct owc *c, SEL s) { (void) s; if (c->win && c->win->wc == c) c->win->wc = NULL; objc_release(c->win); objc_dispose(c); }

/* ---------------------------------------------------------------- 画面への接続と、描いて送ること */

static int ak_fd = -1;
static int ak_warned;
static const char *ak_frames_dir;
static long ak_frame_no;
static struct cgctx *ak_ctx;
static int ak_mode_w, ak_mode_h;
static double ak_scale = 2;
static NSRect ak_union;
static double ak_last_render;
static int ak_render_pending;
static int send_all(int fd, const void *p, size_t n) {
    const uint8_t *b = p;
    while (n > 0) {
        ssize_t w = send(fd, b, n, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        b += w;
        n -= (size_t) w;
    }
    return 0;
}
static int ak_send(uint32_t type, const void *a, size_t alen, const void *b, size_t blen) {
    if (ak_fd < 0) return -1;
    uint32_t h[2] = {type, (uint32_t) (alen + blen)};
    if (send_all(ak_fd, h, 8) < 0 || (alen && send_all(ak_fd, a, alen) < 0) || (blen && send_all(ak_fd, b, blen) < 0)) {
        close(ak_fd);
        ak_fd = -1;
        rl_display_fd = -1;
        return -1;
    }
    return 0;
}
static void ak_on_display(void);
static void ak_before_wait(void);
static void ak_connect(void) {
    static int tried;
    if (tried) return;
    tried = 1;
    ak_frames_dir = getenv("MACHORUN_FRAMES");
    const char *sc = getenv("MACHORUN_SCALE");
    if (sc && atof(sc) > 0.2 && atof(sc) <= 4) ak_scale_max = atof(sc);
    rl_before_wait = ak_before_wait;
    rl_on_display = ak_on_display;
    const char *env = getenv("BR_DISPLAY");
    if (!env || strlen(env) >= 256) {
        if (!ak_frames_dir && !ak_warned) {
            ak_warned = 1;
            fprintf(stderr, "machorun: 画面 (BR_DISPLAY) が無いので、窓は見えません。Bionic Runner のシェルから動かしてください\n");
        }
        return;
    }
    char spec[256];
    snprintf(spec, sizeof(spec), "%s", env);
    char *port = strchr(spec, ':'), *token = port ? strchr(port + 1, ':') : NULL;
    if (!port || !token) return;
    *port++ = 0;
    *token++ = 0;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t) atoi(port));
    if (inet_pton(AF_INET, spec, &addr.sin_addr) != 1) return;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    if (connect(fd, (struct sockaddr *) &addr, sizeof(addr)) != 0) {
        close(fd);
        fprintf(stderr, "machorun: 画面につなげませんでした\n");
        return;
    }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    ak_fd = fd;
    ak_send(1, token, strlen(token), NULL, 0);
    rl_display_fd = fd;
}
static void draw_titlebar(struct cgctx *c, struct owin *w) {
    double W = w->frame.s.w, H = w->frame.s.h, th = title_h(w);
    if (th <= 0) return;
    int key = key_win == w;
    sh_SetRGBFill(c, key ? 0.84 : 0.92, key ? 0.86 : 0.92, key ? 0.9 : 0.93, 1);
    sh_FillRect(c, (CGRect) {{0, H - th}, {W, th}});
    sh_SetRGBFill(c, 0.7, 0.7, 0.72, 1);
    sh_FillRect(c, (CGRect) {{0, H - th}, {W, 1}});
    struct ogctx *g = gctx_cur;
    int of = g ? g->flipped : 0;
    if (g) g->flipped = 0;
    void *tc = color_make(0.15, 0.15, 0.18, key ? 1 : 0.55);
    void *bf = font_make(&fn_helvb, 13);
    double right = (w->style & 2) ? 34 : 8;
    text_line_in(w->title, bf, tc, 0, (NSRect) {{10, H - th}, {W - 10 - right, th}}, 0);
    if (w->style & 2) {
        /* × ボタン (右のはし) */
        NSRect b = {{W - 28, H - th + 5}, {20, 18}};
        sh_SetRGBFill(c, 0.75, 0.3, 0.3, key ? 0.9 : 0.4);
        round_rect(c, b, 4, 0);
        sh_SetRGBStroke(c, 1, 1, 1, 1);
        sh_SetLineWidth(c, 1.6);
        double cx = b.o.x + b.s.w / 2, cy = b.o.y + b.s.h / 2;
        sh_BeginPath(c);
        sh_MoveToPoint(c, cx - 4, cy - 4); sh_AddLineToPoint(c, cx + 4, cy + 4);
        sh_MoveToPoint(c, cx - 4, cy + 4); sh_AddLineToPoint(c, cx + 4, cy - 4);
        sh_StrokePath(c);
    }
    objc_release(tc);
    sh_CFRelease(bf);
    if (g) g->flipped = of;
}
static void ak_write_png(void) {
    char path[4096];
    snprintf(path, sizeof(path), "%s/frame%04ld.png", ak_frames_dir, ak_frame_no++);
    struct rgba im = {ak_mode_w, ak_mode_h, NULL, 0, 0, 0, 0};
    size_t n = (size_t) ak_mode_w * (size_t) ak_mode_h * 4;
    im.p = malloc(n);
    for (int y = 0; y < ak_mode_h; y++) memcpy(im.p + (size_t) y * (size_t) ak_mode_w * 4, ak_ctx->p.data + (size_t) y * ak_ctx->p.bpr, (size_t) ak_mode_w * 4);
    struct cfdata *o = cfdata_make(NULL, 0);
    if (png_encode(&im, o)) write_file(path, o->bytes, (size_t) o->len);
    sh_CFRelease(o);
    free(im.p);
}
static void ak_render(void) {
    ak_dirty = 0;
    ak_render_pending = 0;
    ak_last_render = now_sec();
    if (ak_fd < 0 && !ak_frames_dir) return;
    if (!ak_windows) return;
    NSRect U = {{0, 0}, {0, 0}};
    int any = 0;
    for (long i = 0; i < ak_windows->n; i++) {
        struct owin *w = ak_windows->v[i];
        if (!w->visible) continue;
        U = any ? sh_NSUnionRect(U, w->frame) : w->frame;
        any = 1;
    }
    if (!any || U.s.w < 1 || U.s.h < 1) return;
    double s = ak_scale_max;
    s = fmin(s, 4096 / U.s.w);
    s = fmin(s, 4096 / U.s.h);
    s = fmin(s, sqrt(8e6 / (U.s.w * U.s.h)));
    int W = (int) ceil(U.s.w * s), H = (int) ceil(U.s.h * s);
    if (W < 1 || H < 1) return;
    if (!ak_ctx || W != ak_mode_w || H != ak_mode_h) {
        sh_CFRelease(ak_ctx);
        void *cs = sh_CGColorSpaceCreateDeviceRGB();
        ak_ctx = sh_CGBitmapContextCreate(NULL, (size_t) W, (size_t) H, 8, (size_t) W * 4, cs, 1);
        sh_CFRelease(cs);
        if (!ak_ctx) return;
        ak_mode_w = W;
        ak_mode_h = H;
        const char *t = "";
        if (key_win && sh_CFStringGetLength(key_win->title)) t = str_c(key_win->title);
        for (long i = ak_windows->n - 1; i >= 0 && !*t; i--) {
            struct owin *o = ak_windows->v[i];
            if (o->visible && sh_CFStringGetLength(o->title)) t = str_c(o->title);
        }
        uint32_t wh[2] = {(uint32_t) W, (uint32_t) H};
        ak_send(2, wh, 8, t, strlen(t));
    }
    ak_scale = s;
    ak_union = U;
    struct cgctx *c = ak_ctx;
    c->sp = 0;
    c->g.ctm = at_identity;
    c->g.clip[0] = 0; c->g.clip[1] = 0; c->g.clip[2] = W; c->g.clip[3] = H;
    c->g.alpha = 1;
    sh_SetRGBFill(c, 0.22, 0.23, 0.26, 1);
    sh_FillRect(c, (CGRect) {{0, 0}, {(double) W, (double) H}});
    draw_g.isa = C_NSGraphicsContext;
    draw_g.cg = c;
    draw_g.flipped = 0;
    gctx_push(&draw_g);
    for (long i = 0; i < ak_windows->n; i++) {
        struct owin *w = ak_windows->v[i];
        if (!w->visible) continue;
        void *pool = sh_objc_autoreleasePoolPush();
        sh_CGContextSaveGState(c);
        sh_CGContextScaleCTM(c, s, s);
        sh_CGContextTranslateCTM(c, w->frame.o.x - U.o.x, w->frame.o.y - U.o.y);
        sh_ClipToRect(c, (CGRect) {{0, 0}, {w->frame.s.w, w->frame.s.h}});
        double bg[4];
        col_or(w->bg, bg, 0.93, 0.93, 0.93, 1);
        sh_SetRGBFill(c, bg[0], bg[1], bg[2], 1);
        sh_FillRect(c, (CGRect) {{0, 0}, {w->frame.s.w, w->frame.s.h}});
        draw_g.flipped = 0;
        draw_view(c, w->content, 0);
        draw_g.flipped = 0;
        draw_titlebar(c, w);
        sh_SetRGBStroke(c, 0.45, 0.45, 0.48, 1);
        sh_SetLineWidth(c, 1 / s);
        sh_StrokeRect(c, (CGRect) {{0.5 / s, 0.5 / s}, {w->frame.s.w - 1 / s, w->frame.s.h - 1 / s}});
        sh_CGContextRestoreGState(c);
        sh_objc_autoreleasePoolPop(pool);
    }
    gctx_pop();
    if (ak_fd >= 0) {
        uint32_t wh[2] = {(uint32_t) W, (uint32_t) H};
        ak_send(3, wh, 8, c->p.data, (size_t) W * (size_t) H * 4);
    }
    if (ak_frames_dir) ak_write_png();
}
static void ak_timer_cb(void *p) { (void) p; }
static void ak_before_wait(void) {
    if (!ak_dirty) return;
    double since = now_sec() - ak_last_render;
    if (since >= 1.0 / 60) ak_render();
    else if (!ak_render_pending) { ak_render_pending = 1; rl_timer(1.0 / 60 - since, 0, 0, ak_timer_cb, NULL); }
}

/* 画面から知らせを読む。キーの中身は書き出さない */
static const uint8_t sdl_to_mac[256] = {
    [4] = 0, [5] = 11, [6] = 8, [7] = 2, [8] = 14, [9] = 3, [10] = 5, [11] = 4, [12] = 34, [13] = 38, [14] = 40, [15] = 37, [16] = 46,
    [17] = 45, [18] = 31, [19] = 35, [20] = 12, [21] = 15, [22] = 1, [23] = 17, [24] = 32, [25] = 9, [26] = 13, [27] = 7, [28] = 16,
    [29] = 6, [30] = 18, [31] = 19, [32] = 20, [33] = 21, [34] = 23, [35] = 22, [36] = 26, [37] = 28, [38] = 25, [39] = 29, [40] = 36,
    [41] = 53, [42] = 51, [43] = 48, [44] = 49, [45] = 27, [46] = 24, [47] = 33, [48] = 30, [49] = 42, [50] = 42, [51] = 41, [52] = 39,
    [53] = 50, [54] = 43, [55] = 47, [56] = 44, [57] = 57, [58] = 122, [59] = 120, [60] = 99, [61] = 118, [62] = 96, [63] = 97,
    [64] = 98, [65] = 100, [66] = 101, [67] = 109, [68] = 103, [69] = 111, [73] = 114, [74] = 115, [75] = 116, [76] = 117, [77] = 119,
    [78] = 121, [79] = 124, [80] = 123, [81] = 125, [82] = 126, [88] = 76, [224] = 59, [225] = 56, [226] = 58, [227] = 55, [228] = 62,
    [229] = 60, [230] = 61, [231] = 54,
};
static uint16_t special_char(int sc) {
    switch (sc) {
        case 40: case 88: return '\r';
        case 41: return 0x1b;
        case 42: return 0x7f;
        case 43: return '\t';
        case 44: return ' ';
        case 79: return 0xf703;
        case 80: return 0xf702;
        case 81: return 0xf701;
        case 82: return 0xf700;
        case 74: return 0xf729;
        case 77: return 0xf72b;
        case 75: return 0xf72c;
        case 78: return 0xf72d;
        case 76: return 0xf728;
        case 73: return 0xf727;
        default:
            if (sc >= 58 && sc <= 69) return (uint16_t) (0xf704 + sc - 58);
            if (sc >= 4 && sc <= 29) return (uint16_t) ('a' + sc - 4);
            if (sc >= 30 && sc <= 38) return (uint16_t) ('1' + sc - 30);
            if (sc == 39) return '0';
            return 0;
    }
}
static unsigned long mod_bit(int sc) {
    switch (sc) {
        case 225: case 229: return 1ul << 17;
        case 224: case 228: return 1ul << 18;
        case 226: case 230: return 1ul << 19;
        case 227: case 231: return 1ul << 20;
        case 57: return 1ul << 16;
        default: return 0;
    }
}
static void *u16_str_cp(uint32_t cp) {
    uint16_t u[2];
    long n = 1;
    if (cp >= 0x10000) { cp -= 0x10000; u[0] = (uint16_t) (0xd800 + (cp >> 10)); u[1] = (uint16_t) (0xdc00 + (cp & 0x3ff)); n = 2; }
    else u[0] = (uint16_t) cp;
    return str_new_u16(u, n);
}
static void ev_push(void *e) {
    if (!ev_queue) ev_queue = arr_new(1);
    arr_push(ev_queue, e);
    objc_release(e);
}
static struct owin *win_at(NSPoint sp) {
    for (long i = ak_windows ? ak_windows->n - 1 : -1; i >= 0; i--) {
        struct owin *w = ak_windows->v[i];
        if (w->visible && sh_NSPointInRect(sp, w->frame)) return w;
    }
    return NULL;
}
static NSPoint px_to_screen(int x, int y) {
    double s = ak_scale > 0 ? ak_scale : 1;
    return (NSPoint) {ak_union.o.x + (x + 0.5) / s, ak_union.o.y + ak_union.s.h - (y + 0.5) / s};
}
static struct owin *mouse_win; /* 押している間の窓 */
static int pend_key = -1;
static void flush_pending_key(uint32_t cp) {
    if (pend_key < 0) return;
    int sc = pend_key;
    pend_key = -1;
    struct owin *w = key_win;
    NSPoint loc = w ? (NSPoint) {ak_mouse_screen.x - w->frame.o.x, ak_mouse_screen.y - w->frame.o.y} : ak_mouse_screen;
    struct oevent *e = ev_make(EV_KDOWN, loc, w);
    e->key = sc >= 0 && sc < 256 ? sdl_to_mac[sc] : 0;
    uint16_t sp = special_char(sc);
    if (cp && !(ak_mods & ((1ul << 18) | (1ul << 20)))) {
        e->chars = u16_str_cp(cp);
        e->chars_ign = sp && sp < 0x80 && sp != '\r' && sp != '\t' && sp != 0x7f && sp != 0x1b ? u16_str_cp(sp) : objc_retain(e->chars);
    } else if (sp) {
        e->chars = u16_str_cp(sp);
        e->chars_ign = objc_retain(e->chars);
    }
    ev_push(e);
}
static void handle_raw(const int32_t *ev) {
    switch (ev[0]) {
        case 1: { /* キー */
            int sc = ev[1], down = ev[2];
            unsigned long mb = mod_bit(sc);
            if (mb) {
                flush_pending_key(0);
                if (down) ak_mods |= mb; else ak_mods &= ~mb;
                struct oevent *e = ev_make(EV_FLAGS, (NSPoint) {0, 0}, key_win);
                e->key = sc >= 0 && sc < 256 ? sdl_to_mac[sc] : 0;
                ev_push(e);
                break;
            }
            if (down) { flush_pending_key(0); pend_key = sc; }
            else {
                flush_pending_key(0);
                struct oevent *e = ev_make(EV_KUP, (NSPoint) {0, 0}, key_win);
                e->key = sc >= 0 && sc < 256 ? sdl_to_mac[sc] : 0;
                uint16_t sp = special_char(sc);
                if (sp) { e->chars = u16_str_cp(sp); e->chars_ign = objc_retain(e->chars); }
                ev_push(e);
            }
            break;
        }
        case 5: /* 文字 */
            if (pend_key >= 0) flush_pending_key((uint32_t) ev[1]);
            else {
                pend_key = 0x10000; /* キー無しの文字 (IME など) */
                int keep = pend_key;
                (void) keep;
                pend_key = -1;
                struct oevent *e = ev_make(EV_KDOWN, (NSPoint) {0, 0}, key_win);
                e->key = 0xffff;
                e->chars = u16_str_cp((uint32_t) ev[1]);
                e->chars_ign = objc_retain(e->chars);
                ev_push(e);
            }
            break;
        case 2: case 3: { /* マウス */
            flush_pending_key(0);
            NSPoint sp = px_to_screen(ev[1], ev[2]);
            ak_mouse_screen = sp;
            long type;
            struct owin *w;
            if (ev[0] == 3) {
                ak_mouse_down = ev[3] ? 1 : 0;
                type = ev[3] ? EV_LDOWN : EV_LUP;
                w = ev[3] ? win_at(sp) : mouse_win;
                mouse_win = ev[3] ? w : NULL;
            } else {
                type = ak_mouse_down ? EV_LDRAG : EV_MOVED;
                w = ak_mouse_down ? mouse_win : win_at(sp);
            }
            struct oevent *e = ev_make(type, w ? (NSPoint) {sp.x - w->frame.o.x, sp.y - w->frame.o.y} : sp, w);
            if (type == EV_LDOWN) {
                double t = now_sec();
                if (t - last_click_t < 0.5 && fabs(sp.x - last_click_p.x) < 4 && fabs(sp.y - last_click_p.y) < 4) click_count++;
                else click_count = 1;
                last_click_t = t;
                last_click_p = sp;
            }
            e->clicks = type == EV_MOVED ? 0 : click_count;
            ev_push(e);
            break;
        }
        case 4: { /* 閉じる */
            struct oevent *e = ev_make(EV_APPDEF, (NSPoint) {0, 0}, NULL);
            e->subtype = 0x7171;
            ev_push(e);
            break;
        }
        default: break;
    }
}
static uint8_t ak_rbuf[4096];
static size_t ak_rlen;
static void ak_on_display(void) {
    if (ak_fd < 0) return;
    for (;;) {
        ssize_t r = recv(ak_fd, ak_rbuf + ak_rlen, sizeof(ak_rbuf) - ak_rlen, MSG_DONTWAIT);
        if (r == 0) { /* 切れた: 閉じる */
            close(ak_fd);
            ak_fd = -1;
            rl_display_fd = -1;
            int32_t q[4] = {4, 0, 0, 0};
            handle_raw(q);
            break;
        }
        if (r < 0) break;
        ak_rlen += (size_t) r;
        size_t off = 0;
        while (ak_rlen - off >= 16) {
            int32_t ev[4];
            memcpy(ev, ak_rbuf + off, 16);
            handle_raw(ev);
            off += 16;
        }
        memmove(ak_rbuf, ak_rbuf + off, ak_rlen - off);
        ak_rlen -= off;
    }
    /* 文字が後から来るかもしれないので、少しだけ待つ */
    if (pend_key >= 0 && ak_fd >= 0) {
        struct pollfd p = {ak_fd, POLLIN, 0};
        if (poll(&p, 1, 15) > 0) { ak_on_display(); return; }
        flush_pending_key(0);
    }
    memset(ak_rbuf, 0, 0);
}

/* ---------------------------------------------------------------- 知らせを配る */

static void view_track(struct owin *w, NSPoint loc, struct oevent *e) {
    if (!w->content) return;
    struct oview *v = ((void *(*)(void *, SEL, NSPoint)) objc_imp(w->content, s_hitTest))(w->content, s_hitTest, loc);
    struct oview *old = w->hover;
    if (v != old) {
        if (old && old->tracking && old->tracking->n) call1(old, s_mouseExited, e);
        w->hover = v;
        if (v && v->tracking && v->tracking->n) call1(v, s_mouseEntered, e);
    }
    if (v && ((v->tracking && v->tracking->n) || w->accepts_moved)) call1(v, s_mouseMoved, e);
    else if (w->accepts_moved && w->first) call1(w->first, s_mouseMoved, e);
}
static void deliver_event(struct owin *w, struct oevent *e) {
    if (!w) return;
    double th = title_h(w);
    switch (e->type) {
        case EV_LDOWN: {
            if (key_win != w && !(w->is_panel && 0)) { win_order_front(w); win_set_key(w); }
            if (th > 0 && e->loc.y >= w->frame.s.h - th) {
                if ((w->style & 2) && e->loc.x >= w->frame.s.w - 30) wn_performClose(w, NULL, w);
                w->mouse_target = NULL;
                return;
            }
            if (!w->content) return;
            struct oview *v = ((void *(*)(void *, SEL, NSPoint)) objc_imp(w->content, s_hitTest))(w->content, s_hitTest, e->loc);
            if (!v) return;
            if (responds(v, s_acceptsFirstResponder) && callL0(v, s_acceptsFirstResponder)) wmake_first(w, v);
            w->mouse_target = v;
            call1(v, s_mouseDown, e);
            break;
        }
        case EV_LDRAG: if (w->mouse_target) call1(w->mouse_target, s_mouseDragged, e); break;
        case EV_LUP: {
            void *t = w->mouse_target;
            w->mouse_target = NULL;
            if (t) call1(t, s_mouseUp, e);
            break;
        }
        case EV_MOVED: view_track(w, e->loc, e); break;
        case EV_KDOWN: {
            if (e->flags & ((1ul << 20) | (1ul << 18))) {
                SEL q = s_performKeyEquivalent;
                if (w->content && responds(w->content, q) && callL1(w->content, q, e)) return;
            }
            void *r = w->first ? w->first : w->content;
            if (e->key == 36 && (!r || !(obj_kind(r) == K_OBJ && cls_is_sub(obj_class(r), C_NSControl) && ((struct oview *) r)->editable))) {
                /* 決めのボタン */
                struct cfarr *all = arr_new(0);
                struct oview *stack[256];
                int n = 0;
                if (w->content) stack[n++] = w->content;
                struct oview *def = NULL;
                while (n > 0 && !def) {
                    struct oview *x = stack[--n];
                    if (x->kind == KV_BUTTON && x->is_default && !x->hidden && x->enabled) def = x;
                    for (long i = 0; x->subs && i < x->subs->n && n < 256; i++) stack[n++] = x->subs->v[i];
                }
                sh_CFRelease(all);
                if (def) { nc_perform(def, NULL, def); return; }
            }
            if (r) call1(r, s_keyDown, e);
            break;
        }
        case EV_KUP: { void *r = w->first ? w->first : w->content; if (r) call1(r, s_keyUp, e); break; }
        case EV_FLAGS: { void *r = w->first ? w->first : w->content; if (r) call1(r, s_flagsChanged, e); break; }
        default: break;
    }
}
static void app_terminate(void *sender);
static void nap_sendEvent(struct oapp *a, SEL s, struct oevent *e) {
    (void) s;
    if (!e) return;
    dset(&a->cur_event, e);
    if (e->type == EV_APPDEF && e->subtype == 0x7171) { app_terminate(a); return; }
    if (e->type == EV_KDOWN && (e->flags & (1ul << 20))) {
        if (a->main_menu && menu_key(a->main_menu, e)) return;
        const char *c = str_c(e->chars_ign ? e->chars_ign : e->chars);
        if (strcmp(c, "q") == 0) { app_terminate(a); return; }
        if (strcmp(c, "w") == 0 && key_win && (key_win->style & 2)) { wn_performClose(key_win, NULL, a); return; }
    }
    struct owin *w = e->win;
    if (!w && (e->type == EV_KDOWN || e->type == EV_KUP || e->type == EV_FLAGS)) w = key_win;
    if (w && !w->closed) call1(w, s_sendEvent, e);
}
/* キュー (待っている知らせ) から 1 つ取る */
static void *ev_take(unsigned long long mask, int dequeue) {
    for (long i = 0; ev_queue && i < ev_queue->n; i++) {
        struct oevent *e = ev_queue->v[i];
        if (!(mask & ev_mask(e->type)) && mask != ~0ull) continue;
        objc_retain(e);
        if (dequeue) sh_CFArrayRemoveValueAtIndex(ev_queue, i);
        return ar(e);
    }
    return NULL;
}
static void ak_dispatch_all(void) {
    for (;;) {
        struct oevent *e = ev_take(~0ull, 1);
        if (!e) break;
        e = ev_monitored(e);
        if (e && NSApp_v) call1(NSApp_v, s_sendEvent, e);
    }
}
static void *nap_nextEvent(struct oapp *a, SEL s, unsigned long long mask, void *until, void *mode, int deq) {
    (void) a; (void) s; (void) mode;
    double end = date_val(until);
    if (end > 1e299) end = 1e300;
    for (;;) {
        void *e = ev_take(mask, B(deq));
        if (e) return e;
        double w = end - ref_now();
        if (w <= 0) return NULL;
        rl_run_once(w);
    }
}
static void nap_postEvent(struct oapp *a, SEL s, struct oevent *e, int atStart) {
    (void) a; (void) s;
    if (!e) return;
    if (!ev_queue) ev_queue = arr_new(1);
    if (B(atStart)) sh_CFArrayInsertValueAtIndex(ev_queue, 0, e);
    else arr_push(ev_queue, e);
    rl_wake();
}
static void nap_discard(struct oapp *a, SEL s, unsigned long long mask, void *ev) {
    (void) a; (void) s; (void) ev;
    for (long i = ev_queue ? ev_queue->n - 1 : -1; i >= 0; i--)
        if (mask & ev_mask(((struct oevent *) ev_queue->v[i])->type)) sh_CFArrayRemoveValueAtIndex(ev_queue, i);
}

/* ---------------------------------------------------------------- NSApplication */

static void *nap_shared(ocls *c, SEL s) {
    (void) s;
    if (!NSApp_v) {
        if (!is_class_ptr(c) || c->info->meta) c = C_NSApplication;
        NSApp_v = class_createInstance_(c, 0);
        NSApp_sym[0] = NSApp_v;
        if (responds(NSApp_v, s_init)) {
            void *r = call0(NSApp_v, s_init);
            if (r) NSApp_v = r, NSApp_sym[0] = r;
        }
    }
    return NSApp_v;
}
static void *nap_init(struct oapp *a, SEL s) { (void) s; return a; }
static void *nap_delegate(struct oapp *a, SEL s) { (void) s; return a->delegate; }
static void nap_setDelegate(struct oapp *a, SEL s, void *d) { (void) s; a->delegate = d; }
static void *nap_mainMenu(struct oapp *a, SEL s) { (void) s; return a->main_menu; }
static void nap_setMainMenu(struct oapp *a, SEL s, void *m) { (void) s; dset(&a->main_menu, m); }
static void *nap_windows(struct oapp *a, SEL s) { (void) a; (void) s; return ak_windows ? ar(arr_from((const void *const *) ak_windows->v, ak_windows->n)) : ar(arr_new(1)); }
static void *nap_keyWindow(struct oapp *a, SEL s) { (void) a; (void) s; return key_win; }
static void *nap_curEvent(struct oapp *a, SEL s) { (void) s; return a->cur_event; }
static long nap_policy(struct oapp *a, SEL s) { (void) s; return a->policy; }
static long nap_setPolicy(struct oapp *a, SEL s, long p) { (void) s; a->policy = p; return 1; }
static long nap_isRunning(struct oapp *a, SEL s) { (void) s; return a->running; }
static long nap_isActive(struct oapp *a, SEL s) { (void) a; (void) s; return 1; }
static void nap_nop1(void *a, SEL s, void *x) { (void) a; (void) s; (void) x; }
static long nap_attention(void *a, SEL s, long t) { (void) a; (void) s; (void) t; return 0; }
static void *app_note(const char *name) { return ar(note_make(objc_autorelease(str_new_c(name)), NSApp_v, NULL)); }
static int app_launched;
static void nap_finishLaunching(struct oapp *a, SEL s) {
    (void) s;
    if (app_launched) return;
    app_launched = 1;
    void *n = app_note("NSApplicationWillFinishLaunchingNotification");
    dcall1(a->delegate, "applicationWillFinishLaunching:", n);
    note_post(n);
    n = app_note("NSApplicationDidFinishLaunchingNotification");
    dcall1(a->delegate, "applicationDidFinishLaunching:", n);
    note_post(n);
    ak_connect();
}
static void exit_after_cb(void *p) { (void) p; app_terminate(NSApp_v); }
static void ak_pump(double wait) {
    void *pool = sh_objc_autoreleasePoolPush();
    rl_run_once(ev_queue && ev_queue->n ? 0 : wait);
    ak_dispatch_all();
    sh_objc_autoreleasePoolPop(pool);
}
static void nap_run(struct oapp *a, SEL s) {
    nap_finishLaunching(a, s);
    const char *ea = getenv("MACHORUN_EXIT_AFTER");
    if (ea && atof(ea) > 0) rl_timer(atof(ea), 0, 0, exit_after_cb, NULL);
    a->running = 1;
    a->stop = 0;
    while (!a->stop) ak_pump(1e9);
    a->running = 0;
}
static void nap_stop(struct oapp *a, SEL s, void *sender) {
    (void) s; (void) sender;
    a->stop = 1;
    struct oevent *e = ev_make(EV_APPDEF, (NSPoint) {0, 0}, NULL);
    ev_push(e);
    rl_wake();
}
static void app_terminate(void *sender) {
    (void) sender;
    struct oapp *a = NSApp_v;
    if (a) {
        SEL q = sel_intern("applicationShouldTerminate:");
        if (a->delegate && responds(a->delegate, q) && callL1(a->delegate, q, a) == 0) return;
        void *n = app_note("NSApplicationWillTerminateNotification");
        dcall1(a->delegate, "applicationWillTerminate:", n);
        note_post(n);
    }
    fflush(stdout);
    fflush(stderr);
    exit(0);
}
static void nap_terminate(struct oapp *a, SEL s, void *sender) { (void) a; (void) s; app_terminate(sender); }
static void nap_replyTerminate(struct oapp *a, SEL s, int b) { (void) a; (void) s; if (B(b)) { fflush(stdout); exit(0); } }
static void app_check_last_window(void) {
    struct oapp *a = NSApp_v;
    if (!a || !a->delegate) return;
    for (long i = 0; ak_windows && i < ak_windows->n; i++) if (((struct owin *) ak_windows->v[i])->visible) return;
    SEL q = sel_intern("applicationShouldTerminateAfterLastWindowClosed:");
    if (responds(a->delegate, q) && callL1(a->delegate, q, a)) {
        struct oevent *e = ev_make(EV_APPDEF, (NSPoint) {0, 0}, NULL);
        e->subtype = 0x7171;
        ev_push(e);
        rl_wake();
    }
}
/* 動き (action) を送る相手を探す */
static void *target_for(SEL a, void *to, void *from) {
    (void) from;
    if (to) return responds(to, a) ? to : NULL;
    struct owin *w = key_win;
    if (w) {
        for (void *r = w->first ? w->first : w->content; r; ) {
            if (responds(r, a)) return r;
            if (obj_kind(r) == K_OBJ && cls_is_sub(obj_class(r), C_NSResponder)) r = ((struct oresp *) r)->next;
            else break;
        }
        if (responds(w, a)) return w;
        if (w->delegate && responds(w->delegate, a)) return w->delegate;
        if (w->wc && responds(w->wc, a)) return w->wc;
    }
    if (NSApp_v && responds(NSApp_v, a)) return NSApp_v;
    if (NSApp_v && NSApp_v->delegate && responds(NSApp_v->delegate, a)) return NSApp_v->delegate;
    return NULL;
}
static long send_action(SEL a, void *to, void *from) {
    if (!a) return 0;
    void *t = target_for(a, to, from);
    if (!t) return 0;
    call1(t, a, from);
    return 1;
}
static long nap_sendAction(struct oapp *app, SEL s, SEL a, void *to, void *from) { (void) app; (void) s; return send_action(a, to, from); }
static void *nap_targetFor(struct oapp *app, SEL s, SEL a) { (void) app; (void) s; return target_for(a, NULL, NULL); }
static void *nap_targetFor3(struct oapp *app, SEL s, SEL a, void *to, void *from) { (void) app; (void) s; return target_for(a, to, from); }
/* 窓だけを相手にする (modal) */
static long run_modal(struct owin *w) {
    struct oapp *a = NSApp_v;
    if (!a) return -1000;
    nap_finishLaunching(a, NULL);
    int keep_in = a->in_modal;
    void *keep_win = a->modal_win;
    a->in_modal = 1;
    a->modal_win = w;
    a->modal_code = -1000;
    if (w) { win_order_front(w); win_set_key(w); }
    int keep_stop = a->stop;
    a->stop = 0;
    while (a->in_modal && !(w && !w->visible)) ak_pump(1e9);
    a->stop = keep_stop;
    long r = a->modal_code;
    a->in_modal = keep_in;
    a->modal_win = keep_win;
    return r;
}
static long nap_runModal(struct oapp *a, SEL s, struct owin *w) { (void) a; (void) s; return run_modal(w); }
static void nap_stopModal(struct oapp *a, SEL s) { (void) s; a->in_modal = 0; a->modal_code = -1000; rl_wake(); }
static void nap_stopModalCode(struct oapp *a, SEL s, long c) { (void) s; a->in_modal = 0; a->modal_code = c; rl_wake(); }
static void *nap_modalWin(struct oapp *a, SEL s) { (void) s; return a->in_modal ? a->modal_win : NULL; }
static void nap_hide(struct oapp *a, SEL s, void *x) { (void) a; (void) s; (void) x; }
static void *nap_icon(struct oapp *a, SEL s) { (void) a; (void) s; return NULL; }
static void *nap_appearance(struct oapp *a, SEL s) { (void) a; (void) s; return NULL; }
/* NSApplicationMain: nib は読めないので、NSApplicationDelegate を守るクラスを探して代わりにする */
static int sh_NSApplicationMain(int argc, const char **argv) {
    (void) argc; (void) argv;
    struct oapp *a = nap_shared(C_NSApplication, NULL);
    if (!a->delegate) {
        ocls *found = NULL;
        pthread_mutex_lock(&rt_lock);
        for (int i = 0; i < nall_classes && !found; i++) {
            struct cinfo *ci = all_classes[i];
            if (ci->meta || ci->builtin) continue;
            if (class_conforms(ci->cls, "NSApplicationDelegate")) found = ci->cls;
        }
        pthread_mutex_unlock(&rt_lock);
        if (found) {
            fprintf(stderr, "machorun: nib・storyboard は読めないので、%s を delegate にします\n", found->info->name);
            void *d = call0(call0(found, s_alloc), s_init);
            a->delegate = d;
        } else {
            fprintf(stderr, "machorun: このアプリは nib・storyboard で窓を作るので、動かせません (nib・storyboard は読めません)\n");
            exit(1);
        }
    }
    call0(a, sel_intern("run"));
    return 0;
}

/* ---------------------------------------------------------------- 知らせの窓 (NSAlert) */

static void *al_init(struct oalert *a, SEL s) { (void) s; a->buttons = arr_new(1); a->msg = objc_retain(&cf_empty_str); a->info = objc_retain(&cf_empty_str); return a; }
static void al_dealloc(struct oalert *a, SEL s) { (void) s; sh_CFRelease(a->buttons); objc_release(a->msg); objc_release(a->info); objc_release(a->accessory); objc_dispose(a); }
static void al_setMsg(struct oalert *a, SEL s, void *t) { (void) s; dset(&a->msg, t); }
static void al_setInfo(struct oalert *a, SEL s, void *t) { (void) s; dset(&a->info, t); }
static void *al_msg(struct oalert *a, SEL s) { (void) s; return a->msg; }
static void *al_info(struct oalert *a, SEL s) { (void) s; return a->info; }
static void al_setStyle(struct oalert *a, SEL s, long st) { (void) s; a->style = st; }
static void al_setAccessory(struct oalert *a, SEL s, void *v) { (void) s; dset(&a->accessory, v); }
static void *al_accessory(struct oalert *a, SEL s) { (void) s; return a->accessory; }
static void alert_clicked(struct oview *b);
static void *al_addButton(struct oalert *a, SEL s, void *t) {
    (void) s;
    struct oview *b = btn_make(t, NULL, NULL, sel_intern("__alertClicked:"), 7);
    b->tag = 1000 + a->buttons->n;
    if (a->buttons->n == 0) b->is_default = 1;
    arr_push(a->buttons, b);
    return b;
}
static void *al_buttons(struct oalert *a, SEL s) { (void) s; return ar(arr_from((const void *const *) a->buttons->v, a->buttons->n)); }
static long alert_result;
static void alert_btn_cb(struct oview *b, SEL s, void *sender) { (void) s; (void) sender; if (NSApp_v) nap_stopModalCode(NSApp_v, NULL, b->tag); }
static long al_runModal(struct oalert *a, SEL s) {
    (void) s;
    if (a->buttons->n == 0) al_addButton(a, s, objc_autorelease(str_new_c("OK")));
    double W = 420;
    void *bf = font_make(&fn_helvb, 13), *nf = font_make(&fn_helv, 12);
    struct cfastr *m = astr_with(a->msg, bf, NULL, -1, 1), *inf = astr_with(a->info, nf, NULL, -1, 1);
    NSSize mz = astr_measure(m, W - 40), iz = astr_measure(inf, W - 40);
    sh_CFRelease(m);
    sh_CFRelease(inf);
    struct oview *acc = a->accessory;
    double accH = acc ? acc->frame.s.h + 10 : 0;
    double H = 20 + mz.h + 8 + (sh_CFStringGetLength(a->info) ? iz.h + 8 : 0) + accH + 16 + 24 + 16;
    struct owin *w = class_createInstance_(C_NSPanel, 0);
    NSRect at = {{(1440 - W) / 2, (900 - H) * 2 / 3}, {W, H}};
    if (key_win && key_win->visible) { /* 開いている窓の上の真ん中に出す */
        NSRect k = key_win->frame;
        at.o.x = floor(k.o.x + (k.s.w - W) / 2);
        at.o.y = floor(k.o.y + k.s.h - TITLE_H - 12 - (H + TITLE_H));
        if (at.o.y < k.o.y) at.o.y = k.o.y;
    }
    wn_initRect(w, NULL, at, 1, 2, 0);
    w->released_when_closed = 0;
    w->level = 8;
    wn_setTitle(w, NULL, &cf_empty_str);
    struct oview *cv = w->content;
    double y = H - 20 - mz.h;
    struct oview *ml = tf_make(a->msg, 1, 1);
    nc_setFont(ml, NULL, bf);
    view_set_frame(ml, (NSRect) {{20, y}, {W - 40, mz.h + 2}});
    view_add(cv, ml, -1);
    if (sh_CFStringGetLength(a->info)) {
        y -= 8 + iz.h;
        struct oview *il = tf_make(a->info, 1, 1);
        nc_setFont(il, NULL, nf);
        view_set_frame(il, (NSRect) {{20, y}, {W - 40, iz.h + 2}});
        view_add(cv, il, -1);
    }
    if (acc) {
        y -= accH;
        view_set_frame(acc, (NSRect) {{20, y}, acc->frame.s});
        view_add(cv, acc, -1);
    }
    double x = W - 20;
    for (long i = 0; i < a->buttons->n; i++) {
        struct oview *b = a->buttons->v[i];
        nc_sizeToFit(b, NULL);
        double bw = fmax(b->frame.s.w, 80);
        x -= bw;
        view_set_frame(b, (NSRect) {{x, 16}, {bw, 24}});
        x -= 8;
        b->target = b;
        b->action = sel_intern("__alertClicked:");
        view_add(cv, b, -1);
    }
    sh_CFRelease(bf);
    sh_CFRelease(nf);
    long r = run_modal(w);
    if (acc) view_detach(acc);
    win_remove(w);
    objc_release(w);
    return r == -1000 ? 1000 : r;
}
static void al_beginSheet(struct oalert *a, SEL s, void *win, void *handler) {
    long r = al_runModal(a, s);
    (void) win;
    if (handler) ((void (*)(void *, long)) ((struct blk *) handler)->invoke)(handler, r);
}
static void *al_cl_withError(void *c, SEL s, void *err) {
    (void) c;
    struct oalert *a = al_init(class_createInstance_(C_NSAlert, 0), s);
    void *d = err ? call0(err, sel_intern("localizedDescription")) : NULL;
    if (d) al_setMsg(a, s, d);
    return ar(a);
}
static void *al_window(struct oalert *a, SEL s) { (void) a; (void) s; return NULL; }
static void *al_layout(struct oalert *a, SEL s) { (void) a; (void) s; return NULL; }

CSTR(an_fg, "NSColor")
CSTR(an_bg, "NSBackgroundColor")
CSTR(an_strokec, "NSStrokeColor")
CSTR(an_shadow, "NSShadow")
CSTR(an_link, "NSLink")
CSTR(an_obl, "NSObliqueness")
CSTR(an_tooltip, "NSToolTip")
CSTR(pbt_string, "public.utf8-plain-text")
CSTR(pbt_png, "public.png")
CSTR(pbt_tiff, "public.tiff")
CSTR(pbt_url, "public.url")
CSTR(pbt_file, "public.file-url")
CSTR(nn_appDidFinish, "NSApplicationDidFinishLaunchingNotification")
CSTR(nn_appWillFinish, "NSApplicationWillFinishLaunchingNotification")
CSTR(nn_appWillTerm, "NSApplicationWillTerminateNotification")
CSTR(nn_appDidBecome, "NSApplicationDidBecomeActiveNotification")
CSTR(nn_winWillClose, "NSWindowWillCloseNotification")
CSTR(nn_winDidKey, "NSWindowDidBecomeKeyNotification")
CSTR(nn_winDidResign, "NSWindowDidResignKeyNotification")
CSTR(nn_winDidResize, "NSWindowDidResizeNotification")
CSTR(nn_winDidMove, "NSWindowDidMoveNotification")
CSTR(nn_ctlDidChange, "NSControlTextDidChangeNotification")
CSTR(nn_ctlDidEnd, "NSControlTextDidEndEditingNotification")
CSTR(nn_textDidChange, "NSTextDidChangeNotification")
CSTR(nn_viewFrame, "NSViewFrameDidChangeNotification")
CSTR(ik_cal, "NSCalibratedRGBColorSpace")
CSTR(ik_dev, "NSDeviceRGBColorSpace")
CSTR(ik_imgName, "NSApplicationIcon")
CSTR(ak_ver_dummy, "")

/* ---------------------------------------------------------------- その他 (NSCursor・NSPasteboard・NSOpenPanel・NSWorkspace) */

static struct { struct ohdr h; void *isa; } the_cursor = {{OHDR_MAGIC, -1, 0, 0}, NULL}, the_pboard = {{OHDR_MAGIC, -1, 0, 0}, NULL},
                                            the_ws = {{OHDR_MAGIC, -1, 0, 0}, NULL};
static void *cu_any(void *c, SEL s) { (void) c; (void) s; return &the_cursor.isa; }
static struct cfdict *pb_d;
static void *pb_general(void *c, SEL s) { (void) c; (void) s; if (!pb_d) pb_d = dict_new(1); return &the_pboard.isa; }
static long pb_clear(void *p, SEL s) { (void) p; (void) s; if (pb_d) sh_CFDictionaryRemoveAllValues(pb_d); return 1; }
static long pb_setString(void *p, SEL s, void *str, void *type) { (void) p; (void) s; if (str && type) dict_set(pb_d, type, str); return 1; }
static void *pb_string(void *p, SEL s, void *type) { (void) p; (void) s; return type ? (void *) dict_get(pb_d, type) : NULL; }
static long pb_write(void *p, SEL s, struct cfarr *objs) {
    (void) p; (void) s;
    for (long i = 0; is_arr(objs) && i < objs->n; i++) if (is_str(objs->v[i])) dict_set(pb_d, &pbt_string, objs->v[i]);
    return 1;
}
static void *op_panel(void *c, SEL s) { (void) s; return ar(class_createInstance_(c, 0)); }
static long op_runModal(void *p, SEL s) {
    (void) p; (void) s;
    fprintf(stderr, "machorun: ファイルを選ぶ窓 (NSOpenPanel・NSSavePanel) はまだありません (取り消しにします)\n");
    return 0;
}
static void op_begin(void *p, SEL s, void *win, void *handler) { (void) win; long r = op_runModal(p, s); if (handler) ((void (*)(void *, long)) ((struct blk *) handler)->invoke)(handler, r); }
static void op_beginNoWin(void *p, SEL s, void *handler) { op_begin(p, s, NULL, handler); }
static void *op_urls(void *p, SEL s) { (void) p; (void) s; return ar(arr_new(1)); }
static void *ws_shared(void *c, SEL s) { (void) c; (void) s; return &the_ws.isa; }
static long ws_open(void *w, SEL s, void *u) { (void) w; (void) s; (void) u; fprintf(stderr, "machorun: NSWorkspace で開くことはできません\n"); return 0; }

/* ---------------------------------------------------------------- 名前の表と、クラスをそろえること */

static double ak_appkit_version = 2299.0;
static double ak_zero_d;

#define APPKIT_ENTRIES \
    S("_NSApp", NSApp_sym), S("_NSApplicationMain", sh_NSApplicationMain), S("_NSRectFill", sh_NSRectFill), \
    S("_NSRectFillUsingOperation", sh_NSRectFillUsingOperation), S("_NSRectFillList", sh_NSRectFillList), \
    S("_NSFrameRect", sh_NSFrameRect), S("_NSFrameRectWithWidth", sh_NSFrameRectWithWidth), S("_NSEraseRect", sh_NSEraseRect), \
    S("_NSRectClip", sh_NSRectClip), S("_NSRectClipList", sh_NSRectClipList), S("_NSBeep", sh_NSBeep), \
    S("_NSDrawWindowBackground", sh_NSDrawWindowBackground), \
    S("_NSFontAttributeName", &k_font_p), S("_NSForegroundColorAttributeName", &an_fg_p), \
    S("_NSBackgroundColorAttributeName", &an_bg_p), S("_NSParagraphStyleAttributeName", &k_para_p), \
    S("_NSKernAttributeName", &k_kern_p), S("_NSUnderlineStyleAttributeName", &k_ul_p), \
    S("_NSUnderlineColorAttributeName", &k_nsulcol_p), S("_NSStrokeWidthAttributeName", &k_strokew_p), \
    S("_NSStrokeColorAttributeName", &an_strokec_p), S("_NSBaselineOffsetAttributeName", &k_nsbaseoff_p), \
    S("_NSLigatureAttributeName", &k_lig_p), S("_NSShadowAttributeName", &an_shadow_p), S("_NSLinkAttributeName", &an_link_p), \
    S("_NSObliquenessAttributeName", &an_obl_p), S("_NSToolTipAttributeName", &an_tooltip_p), \
    S("_NSPasteboardTypeString", &pbt_string_p), S("_NSPasteboardTypePNG", &pbt_png_p), S("_NSPasteboardTypeTIFF", &pbt_tiff_p), \
    S("_NSPasteboardTypeURL", &pbt_url_p), S("_NSPasteboardTypeFileURL", &pbt_file_p), S("_NSStringPboardType", &pbt_string_p), \
    S("_NSApplicationDidFinishLaunchingNotification", &nn_appDidFinish_p), \
    S("_NSApplicationWillFinishLaunchingNotification", &nn_appWillFinish_p), \
    S("_NSApplicationWillTerminateNotification", &nn_appWillTerm_p), \
    S("_NSApplicationDidBecomeActiveNotification", &nn_appDidBecome_p), S("_NSWindowWillCloseNotification", &nn_winWillClose_p), \
    S("_NSWindowDidBecomeKeyNotification", &nn_winDidKey_p), S("_NSWindowDidResignKeyNotification", &nn_winDidResign_p), \
    S("_NSWindowDidResizeNotification", &nn_winDidResize_p), S("_NSWindowDidMoveNotification", &nn_winDidMove_p), \
    S("_NSControlTextDidChangeNotification", &nn_ctlDidChange_p), S("_NSControlTextDidEndEditingNotification", &nn_ctlDidEnd_p), \
    S("_NSTextDidChangeNotification", &nn_textDidChange_p), S("_NSViewFrameDidChangeNotification", &nn_viewFrame_p), \
    S("_NSCalibratedRGBColorSpace", &ik_cal_p), S("_NSDeviceRGBColorSpace", &ik_dev_p), \
    S("_NSImageNameApplicationIcon", &ik_imgName_p), S("_NSAppKitVersionNumber", &ak_appkit_version), \
    S("_NSFontWeightRegular", &ak_zero_d), S("_NSFontWeightBold", &ak_bold_w), S("_NSFontWeightMedium", &ak_med_w), \
    S("_NSFontWeightSemibold", &ak_semi_w), S("_NSFontWeightLight", &ak_light_w), S("_NSFontWeightHeavy", &ak_heavy_w), \
    S("_NSFontWeightThin", &ak_thin_w), S("_NSFontWeightBlack", &ak_black_w), S("_NSFontWeightUltraLight", &ak_ulight_w),
static double ak_bold_w = 0.4, ak_med_w = 0.23, ak_semi_w = 0.3, ak_light_w = -0.4, ak_heavy_w = 0.56, ak_thin_w = -0.6, ak_black_w = 0.62,
              ak_ulight_w = -0.8;

static void appkit_init(void) {
    nscolor_rgba = nscolor_get;
    s_mouseDown = sel_intern("mouseDown:"); s_mouseUp = sel_intern("mouseUp:"); s_mouseDragged = sel_intern("mouseDragged:");
    s_mouseMoved = sel_intern("mouseMoved:"); s_mouseEntered = sel_intern("mouseEntered:"); s_mouseExited = sel_intern("mouseExited:");
    s_keyDown = sel_intern("keyDown:"); s_keyUp = sel_intern("keyUp:"); s_flagsChanged = sel_intern("flagsChanged:");
    s_hitTest = sel_intern("hitTest:"); s_isFlipped = sel_intern("isFlipped");
    s_acceptsFirstResponder = sel_intern("acceptsFirstResponder"); s_becomeFirstResponder = sel_intern("becomeFirstResponder");
    s_resignFirstResponder = sel_intern("resignFirstResponder"); s_scrollWheel = sel_intern("scrollWheel:");
    s_rightMouseDown = sel_intern("rightMouseDown:"); s_rightMouseUp = sel_intern("rightMouseUp:");
    s_viewDidMoveToWindow = sel_intern("viewDidMoveToWindow"); s_viewWillMoveToWindow = sel_intern("viewWillMoveToWindow:");
    s_layout = sel_intern("layout"); s_sendEvent = sel_intern("sendEvent:"); s_performKeyEquivalent = sel_intern("performKeyEquivalent:");
    s_insertText = sel_intern("insertText:"); s_doCommandBySelector = sel_intern("doCommandBySelector:");
    s_viewDidLoad = sel_intern("viewDidLoad"); s_loadView = sel_intern("loadView");
    s_updateTrackingAreas = sel_intern("updateTrackingAreas"); s_isOpaque = sel_intern("isOpaque");
    s_drawInteriorWithFrame = sel_intern("drawInteriorWithFrame:inView:");
    rl_send_events = ak_dispatch_all;
    ocls *O = C_NSObject, *c;

    /* 文字を描く (NSString・NSAttributedString に足す) */
    c = C_NSString;
    bmeth(c, "-drawAtPoint:withAttributes:", ns_str_drawAt); bmeth(c, "-drawInRect:withAttributes:", ns_str_drawIn);
    bmeth(c, "-drawWithRect:options:attributes:context:", ns_str_drawWith); bmeth(c, "-sizeWithAttributes:", ns_str_size);
    bmeth(c, "-boundingRectWithSize:options:attributes:context:", ns_str_bounding);
    c = C_NSAttrStr;
    bmeth(c, "-drawAtPoint:", ns_astr_drawAt); bmeth(c, "-drawInRect:", ns_astr_drawIn); bmeth(c, "-size", ns_astr_size);
    bmeth(c, "-boundingRectWithSize:options:", ns_astr_bounding); bmeth(c, "-boundingRectWithSize:options:context:", ns_astr_bounding2);

    /* 色 */
    C_NSColor = bclass("NSColor", O, sizeof(struct ocolor));
    c = C_NSColor;
#define CREG(sel, f) bmeth(c, "+" sel, cl_##f);
    CREG("blackColor", black) CREG("whiteColor", white) CREG("redColor", red) CREG("greenColor", green) CREG("blueColor", blue)
    CREG("grayColor", gray) CREG("lightGrayColor", lightGray) CREG("darkGrayColor", darkGray) CREG("clearColor", clear)
    CREG("yellowColor", yellow) CREG("orangeColor", orange) CREG("purpleColor", purple) CREG("brownColor", brown)
    CREG("cyanColor", cyan) CREG("magentaColor", magenta) CREG("systemRedColor", sysRed) CREG("systemGreenColor", sysGreen)
    CREG("systemBlueColor", sysBlue) CREG("systemOrangeColor", sysOrange) CREG("systemYellowColor", sysYellow)
    CREG("systemPurpleColor", sysPurple) CREG("systemPinkColor", sysPink) CREG("systemTealColor", sysTeal)
    CREG("systemIndigoColor", sysIndigo) CREG("systemBrownColor", sysBrown) CREG("systemGrayColor", sysGray)
    CREG("windowBackgroundColor", winBg) CREG("controlBackgroundColor", ctlBg) CREG("textBackgroundColor", ctlBg)
    CREG("labelColor", label) CREG("textColor", label) CREG("controlTextColor", label) CREG("secondaryLabelColor", label2)
    CREG("tertiaryLabelColor", label3) CREG("placeholderTextColor", label3) CREG("disabledControlTextColor", label3)
    CREG("controlColor", ctl) CREG("separatorColor", sep) CREG("gridColor", sep) CREG("controlAccentColor", accent)
    CREG("linkColor", accent) CREG("keyboardFocusIndicatorColor", accent) CREG("selectedTextBackgroundColor", selBg)
    CREG("selectedControlColor", selBg) CREG("underPageBackgroundColor", winBg) CREG("windowFrameColor", gray)
    CREG("alternateSelectedControlColor", accent) CREG("selectedContentBackgroundColor", accent) CREG("headerTextColor", label)
    bmeth(c, "+colorWithRed:green:blue:alpha:", cl_rgba); bmeth(c, "+colorWithCalibratedRed:green:blue:alpha:", cl_rgba);
    bmeth(c, "+colorWithDeviceRed:green:blue:alpha:", cl_rgba); bmeth(c, "+colorWithSRGBRed:green:blue:alpha:", cl_rgba);
    bmeth(c, "+colorWithDisplayP3Red:green:blue:alpha:", cl_rgba); bmeth(c, "+colorWithWhite:alpha:", cl_white_a);
    bmeth(c, "+colorWithCalibratedWhite:alpha:", cl_white_a); bmeth(c, "+colorWithDeviceWhite:alpha:", cl_white_a);
    bmeth(c, "+colorWithGenericGamma22White:alpha:", cl_white_a);
    bmeth(c, "+colorWithHue:saturation:brightness:alpha:", cl_hsba); bmeth(c, "+colorWithCalibratedHue:saturation:brightness:alpha:", cl_hsba);
    bmeth(c, "+colorWithDeviceHue:saturation:brightness:alpha:", cl_hsba); bmeth(c, "+colorWithCGColor:", cl_cg);
    bmeth(c, "+colorWithPatternImage:", cl_pattern);
    bmeth(c, "-set", col_set); bmeth(c, "-setFill", col_set_fill); bmeth(c, "-setStroke", col_set_stroke); bmeth(c, "-CGColor", col_cg);
    bmeth(c, "-redComponent", col_r); bmeth(c, "-greenComponent", col_g); bmeth(c, "-blueComponent", col_b);
    bmeth(c, "-alphaComponent", col_a); bmeth(c, "-whiteComponent", col_white); bmeth(c, "-getRed:green:blue:alpha:", col_getRGBA);
    bmeth(c, "-getHue:saturation:brightness:alpha:", col_getHSBA); bmeth(c, "-hueComponent", col_hue);
    bmeth(c, "-saturationComponent", col_sat); bmeth(c, "-brightnessComponent", col_bri);
    bmeth(c, "-colorWithAlphaComponent:", col_withAlpha); bmeth(c, "-blendedColorWithFraction:ofColor:", col_blend);
    bmeth(c, "-highlightWithLevel:", col_highlight); bmeth(c, "-shadowWithLevel:", col_shadow);
    bmeth(c, "-colorUsingColorSpace:", col_self1); bmeth(c, "-colorUsingColorSpaceName:", col_self1);
    bmeth(c, "-colorUsingType:", col_self1); bmeth(c, "-dealloc", col_dealloc); bmeth(c, "-isEqual:", col_isEqual);
    bmeth(c, "-description", col_desc); bmeth(c, "-copyWithZone:", ns_self_copy);

    /* 文字の形 */
    C_NSFont = bclass("NSFont", O, 0);
    c = C_NSFont;
    bmeth(c, "+systemFontOfSize:", nf_system); bmeth(c, "+boldSystemFontOfSize:", nf_bold); bmeth(c, "+systemFontOfSize:weight:", nf_weight);
    bmeth(c, "+monospacedSystemFontOfSize:weight:", nf_mono); bmeth(c, "+monospacedDigitSystemFontOfSize:weight:", nf_weight);
    bmeth(c, "+userFixedPitchFontOfSize:", nf_mono1); bmeth(c, "+userFontOfSize:", nf_system); bmeth(c, "+labelFontOfSize:", nf_system);
    bmeth(c, "+messageFontOfSize:", nf_system); bmeth(c, "+menuFontOfSize:", nf_system); bmeth(c, "+titleBarFontOfSize:", nf_bold);
    bmeth(c, "+controlContentFontOfSize:", nf_system); bmeth(c, "+toolTipsFontOfSize:", nf_system);
    bmeth(c, "+fontWithName:size:", nf_named); bmeth(c, "+systemFontSize", nf_sysSize); bmeth(c, "+smallSystemFontSize", nf_smallSize);
    bmeth(c, "+labelFontSize", nf_labelSize);
    bmeth(c, "-pointSize", nf_size); bmeth(c, "-fontName", nf_name); bmeth(c, "-familyName", nf_family); bmeth(c, "-displayName", nf_display);
    bmeth(c, "-ascender", nf_asc); bmeth(c, "-descender", nf_desc); bmeth(c, "-leading", nf_lead); bmeth(c, "-capHeight", nf_cap);
    bmeth(c, "-xHeight", nf_xh); bmeth(c, "-fontWithSize:", nf_withSize); bmeth(c, "-boundingRectForFont", nf_bbox);
    bmeth(c, "-set", font_set); bmeth(c, "-copyWithZone:", ns_self_copy);

    /* 描くところ */
    C_NSGraphicsContext = bclass("NSGraphicsContext", O, sizeof(struct ogctx));
    gctx_main.g.isa = C_NSGraphicsContext;
    c = C_NSGraphicsContext;
    bmeth(c, "+currentContext", ng_current); bmeth(c, "+setCurrentContext:", ng_setCurrent);
    bmeth(c, "+saveGraphicsState", ng_save); bmeth(c, "+restoreGraphicsState", ng_restore);
    bmeth(c, "+graphicsContextWithCGContext:flipped:", ng_withCG); bmeth(c, "+graphicsContextWithBitmapImageRep:", ng_withRep);
    bmeth(c, "-CGContext", ng_cg); bmeth(c, "-graphicsPort", ng_cg); bmeth(c, "-isFlipped", ng_flipped);
    bmeth(c, "-saveGraphicsState", ng_save); bmeth(c, "-restoreGraphicsState", ng_restore);
    bmeth(c, "-setShouldAntialias:", ng_setAA); bmeth(c, "-setImageInterpolation:", nc_setNop); bmeth(c, "-flushGraphics", o_nop);
    bmeth(c, "-setCompositingOperation:", nc_setNop); bmeth(c, "-dealloc", ng_dealloc);

    /* 形・変形・影 */
    C_NSBezierPath = bclass("NSBezierPath", O, sizeof(struct obez));
    c = C_NSBezierPath;
    bmeth(c, "+bezierPath", nb_path); bmeth(c, "+bezierPathWithRect:", nb_rect); bmeth(c, "+bezierPathWithOvalInRect:", nb_oval);
    bmeth(c, "+bezierPathWithRoundedRect:xRadius:yRadius:", nb_round); bmeth(c, "+fillRect:", nb_fillRect);
    bmeth(c, "+strokeRect:", nb_strokeRect); bmeth(c, "+strokeLineFromPoint:toPoint:", nb_strokeLine);
    bmeth(c, "+setDefaultLineWidth:", nb_setDefaultLW);
    bmeth(c, "-fill", nb_fill); bmeth(c, "-stroke", nb_stroke); bmeth(c, "-addClip", nb_addClip); bmeth(c, "-setClip", nb_addClip);
    bmeth(c, "-moveToPoint:", nb_move); bmeth(c, "-lineToPoint:", nb_line); bmeth(c, "-relativeMoveToPoint:", nb_rmove);
    bmeth(c, "-relativeLineToPoint:", nb_rline); bmeth(c, "-curveToPoint:controlPoint1:controlPoint2:", nb_curve);
    bmeth(c, "-closePath", nb_close); bmeth(c, "-appendBezierPathWithRect:", nb_appRect);
    bmeth(c, "-appendBezierPathWithOvalInRect:", nb_appOval); bmeth(c, "-appendBezierPathWithRoundedRect:xRadius:yRadius:", nb_appRound);
    bmeth(c, "-appendBezierPathWithArcWithCenter:radius:startAngle:endAngle:", nb_appArc);
    bmeth(c, "-appendBezierPathWithArcWithCenter:radius:startAngle:endAngle:clockwise:", nb_appArcCW);
    bmeth(c, "-appendBezierPath:", nb_appPath); bmeth(c, "-setLineWidth:", nb_setLW); bmeth(c, "-lineWidth", nb_lw);
    bmeth(c, "-setWindingRule:", nb_setWinding); bmeth(c, "-setLineCapStyle:", nb_setInt); bmeth(c, "-setLineJoinStyle:", nb_setInt);
    bmeth(c, "-setLineDash:count:phase:", nb_setDash); bmeth(c, "-setFlatness:", nb_setInt); bmeth(c, "-setMiterLimit:", nb_setInt);
    bmeth(c, "-containsPoint:", nb_contains); bmeth(c, "-bounds", nb_bounds); bmeth(c, "-controlPointBounds", nb_bounds);
    bmeth(c, "-isEmpty", nb_empty); bmeth(c, "-removeAllPoints", nb_removeAll); bmeth(c, "-currentPoint", nb_cur);
    bmeth(c, "-transformUsingAffineTransform:", nb_transform); bmeth(c, "-copyWithZone:", nb_copy); bmeth(c, "-CGPath", nb_cgpath);
    bmeth(c, "-dealloc", nb_dealloc);
    C_NSAffineTransform = bclass("NSAffineTransform", O, sizeof(struct oat));
    c = C_NSAffineTransform;
    bmeth(c, "+transform", na_transform); bmeth(c, "-init", na_init); bmeth(c, "-translateXBy:yBy:", na_translate);
    bmeth(c, "-rotateByDegrees:", na_rotDeg); bmeth(c, "-rotateByRadians:", na_rotRad); bmeth(c, "-scaleBy:", na_scale);
    bmeth(c, "-scaleXBy:yBy:", na_scaleXY); bmeth(c, "-appendTransform:", na_append); bmeth(c, "-prependTransform:", na_prepend);
    bmeth(c, "-invert", na_invert); bmeth(c, "-transformPoint:", na_point); bmeth(c, "-transformSize:", na_size);
    bmeth(c, "-concat", na_concat); bmeth(c, "-set", na_concat); bmeth(c, "-transformStruct", na_struct);
    bmeth(c, "-setTransformStruct:", na_setStruct); bmeth(c, "-copyWithZone:", na_copy);
    C_NSShadow = bclass("NSShadow", O, sizeof(struct oshadow));
    c = C_NSShadow;
    bmeth(c, "-init", nsh_init); bmeth(c, "-setShadowOffset:", nsh_setOff); bmeth(c, "-setShadowBlurRadius:", nsh_setBlur);
    bmeth(c, "-setShadowColor:", nsh_setColor); bmeth(c, "-set", o_nop);

    /* 絵 */
    C_NSImage = bclass("NSImage", O, sizeof(struct oimage));
    c = C_NSImage;
    bmeth(c, "+imageNamed:", ni_named); bmeth(c, "+imageWithSystemSymbolName:accessibilityDescription:", ni_symbol);
    bmeth(c, "+imageWithSize:flipped:drawingHandler:", ni_withSizeHandler);
    bmeth(c, "-initWithContentsOfFile:", ni_initFile); bmeth(c, "-initByReferencingFile:", ni_initFile);
    bmeth(c, "-initWithContentsOfURL:", ni_initURL); bmeth(c, "-initByReferencingURL:", ni_initURL);
    bmeth(c, "-initWithData:", ni_initData); bmeth(c, "-initWithSize:", ni_initSize); bmeth(c, "-initWithCGImage:size:", ni_initCG);
    bmeth(c, "-size", ni_size); bmeth(c, "-setSize:", ni_setSize); bmeth(c, "-isValid", ni_valid); bmeth(c, "-setTemplate:", ni_setTemplate);
    bmeth(c, "-isTemplate", ni_template); bmeth(c, "-name", ni_name); bmeth(c, "-drawInRect:", ni_drawInRect);
    bmeth(c, "-drawInRect:fromRect:operation:fraction:", ni_drawInRectFrac);
    bmeth(c, "-drawInRect:fromRect:operation:fraction:respectFlipped:hints:", ni_drawInRectFull);
    bmeth(c, "-drawAtPoint:fromRect:operation:fraction:", ni_drawAtPoint);
    bmeth(c, "-CGImageForProposedRect:context:hints:", ni_cgimage); bmeth(c, "-lockFocus", ni_lockFocus);
    bmeth(c, "-unlockFocus", ni_unlockFocus); bmeth(c, "-TIFFRepresentation", ni_tiff); bmeth(c, "-representations", ni_reps);
    bmeth(c, "-addRepresentation:", ni_addRep); bmeth(c, "-copyWithZone:", ni_copy); bmeth(c, "-dealloc", ni_dealloc);
    bmeth(c, "-setName:", o_nop1); bmeth(c, "-setCacheMode:", nc_setNop); bmeth(c, "-recache", o_nop);
    C_NSBitmapImageRep = bclass("NSBitmapImageRep", O, sizeof(struct orep));
    bclass("NSImageRep", O, sizeof(struct orep));
    c = C_NSBitmapImageRep;
    bmeth(c, "+imageRepWithData:", nr_withData); bmeth(c, "-initWithCGImage:", nr_initCG); bmeth(c, "-initWithData:", nr_initData);
    bmeth(c, "-initWithBitmapDataPlanes:pixelsWide:pixelsHigh:bitsPerSample:samplesPerPixel:hasAlpha:isPlanar:colorSpaceName:bytesPerRow:bitsPerPixel:", nr_initPlanes);
    bmeth(c, "-CGImage", nr_cg); bmeth(c, "-pixelsWide", nr_w); bmeth(c, "-pixelsHigh", nr_h); bmeth(c, "-size", nr_size);
    bmeth(c, "-bitmapData", nr_data); bmeth(c, "-bytesPerRow", nr_bpr); bmeth(c, "-representationUsingType:properties:", nr_rep);
    bmeth(c, "-TIFFRepresentation", nr_tiff); bmeth(c, "-colorAtX:y:", nr_colorAt); bmeth(c, "-setColor:atX:y:", nr_setColorAt);
    bmeth(c, "-setSize:", nc_setNop); bmeth(c, "-dealloc", nr_dealloc);

    /* 知らせ */
    C_NSEvent = bclass("NSEvent", O, sizeof(struct oevent));
    C_NSEventMonitor = bclass("_NSEventMonitor", O, 0);
    c = C_NSEvent;
    bmeth(c, "-type", ev_type); bmeth(c, "-locationInWindow", ev_loc); bmeth(c, "-window", ev_win); bmeth(c, "-windowNumber", ev_winNum);
    bmeth(c, "-modifierFlags", ev_flags); bmeth(c, "-timestamp", ev_ts); bmeth(c, "-characters", ev_chars);
    bmeth(c, "-charactersIgnoringModifiers", ev_charsIgn); bmeth(c, "-keyCode", ev_key); bmeth(c, "-clickCount", ev_clicks);
    bmeth(c, "-deltaX", ev_dx); bmeth(c, "-deltaY", ev_dy); bmeth(c, "-scrollingDeltaX", ev_dx); bmeth(c, "-scrollingDeltaY", ev_dy);
    bmeth(c, "-isARepeat", ev_repeat); bmeth(c, "-buttonNumber", ev_button); bmeth(c, "-pressure", ev_pressure);
    bmeth(c, "-subtype", ev_subtype); bmeth(c, "-data1", ev_d1); bmeth(c, "-data2", ev_d2); bmeth(c, "-hasPreciseScrollingDeltas", o_no);
    bmeth(c, "-phase", o_no); bmeth(c, "-momentumPhase", o_no); bmeth(c, "-dealloc", ev_dealloc);
    bmeth(c, "+mouseLocation", ev_cl_mouse); bmeth(c, "+modifierFlags", ev_cl_mods); bmeth(c, "+pressedMouseButtons", ev_cl_buttons);
    bmeth(c, "+doubleClickInterval", ev_cl_dbl);
    bmeth(c, "+otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:", ev_cl_other);
    bmeth(c, "+keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:characters:charactersIgnoringModifiers:isARepeat:keyCode:", ev_cl_key);
    bmeth(c, "+mouseEventWithType:location:modifierFlags:timestamp:windowNumber:context:eventNumber:clickCount:pressure:", ev_cl_mouseEv);
    bmeth(c, "+addLocalMonitorForEventsMatchingMask:handler:", ev_cl_addMonitor);
    bmeth(c, "+addGlobalMonitorForEventsMatchingMask:handler:", ev_cl_addGlobal); bmeth(c, "+removeMonitor:", ev_cl_removeMonitor);

    /* 受け手 (NSResponder) と view */
    C_NSResponder = bclass("NSResponder", O, sizeof(struct oresp));
    c = C_NSResponder;
    bmeth(c, "-nextResponder", nr_next); bmeth(c, "-setNextResponder:", nr_setNext);
    const char *fwd[] = {"mouseDown:", "mouseUp:", "mouseDragged:", "mouseMoved:", "mouseEntered:", "mouseExited:", "rightMouseDown:",
                         "rightMouseUp:", "rightMouseDragged:", "otherMouseDown:", "otherMouseUp:", "otherMouseDragged:", "scrollWheel:",
                         "keyUp:", "flagsChanged:", "magnifyWithEvent:", "rotateWithEvent:", "swipeWithEvent:", "cursorUpdate:"};
    for (size_t i = 0; i < sizeof(fwd) / sizeof(fwd[0]); i++) {
        char b[64];
        snprintf(b, sizeof(b), "-%s", fwd[i]);
        bmeth(c, strdup(b), nr_fwd);
    }
    bmeth(c, "-keyDown:", nr_keyDown); bmeth(c, "-acceptsFirstResponder", o_no); bmeth(c, "-becomeFirstResponder", o_yes);
    bmeth(c, "-resignFirstResponder", o_yes); bmeth(c, "-tryToPerform:with:", nr_tryPerform); bmeth(c, "-noResponderFor:", o_nop1);
    bmeth(c, "-interpretKeyEvents:", nr_interpret); bmeth(c, "-doCommandBySelector:", nr_doCommand); bmeth(c, "-performKeyEquivalent:", o_no);
    bmeth(c, "-validateMenuItem:", o_yes); bmeth(c, "-presentError:", o_no);
    C_NSView = bclass("NSView", C_NSResponder, sizeof(struct oview));
    c = C_NSView;
    bmeth(c, "-initWithFrame:", nv_initFrame); bmeth(c, "-init", nv_init); bmeth(c, "-initWithCoder:", nv_initCoder);
    bmeth(c, "-dealloc", nv_dealloc); bmeth(c, "-frame", nv_frame); bmeth(c, "-bounds", nv_bounds); bmeth(c, "-setFrame:", nv_setFrame);
    bmeth(c, "-setFrameOrigin:", nv_setFrameOrigin); bmeth(c, "-setFrameSize:", nv_setFrameSize); bmeth(c, "-setBounds:", nv_setBounds);
    bmeth(c, "-setBoundsOrigin:", nv_setBoundsOrigin); bmeth(c, "-setBoundsSize:", nv_setBoundsSize);
    bmeth(c, "-translateOriginToPoint:", nv_translateOrigin); bmeth(c, "-scaleUnitSquareToSize:", nv_scaleUnit);
    bmeth(c, "-addSubview:", nv_addSub); bmeth(c, "-addSubview:positioned:relativeTo:", nv_addSubPos);
    bmeth(c, "-removeFromSuperview", nv_remove); bmeth(c, "-subviews", nv_subs); bmeth(c, "-setSubviews:", nv_setSubs);
    bmeth(c, "-superview", nv_super); bmeth(c, "-window", nv_window); bmeth(c, "-setNeedsDisplay:", nv_setNeeds);
    bmeth(c, "-setNeedsDisplayInRect:", nv_setNeedsRect); bmeth(c, "-needsDisplay", nv_needs); bmeth(c, "-display", nv_display);
    bmeth(c, "-displayIfNeeded", nv_displayIfNeeded); bmeth(c, "-isHidden", nv_isHidden); bmeth(c, "-setHidden:", nv_setHidden);
    bmeth(c, "-isHiddenOrHasHiddenAncestor", nv_hiddenOrAnc); bmeth(c, "-isFlipped", o_no); bmeth(c, "-isOpaque", o_no);
    bmeth(c, "-drawRect:", nv_drawRect); bmeth(c, "-tag", nv_tag); bmeth(c, "-setTag:", nv_setTag); bmeth(c, "-viewWithTag:", nv_viewWithTag);
    bmeth(c, "-autoresizingMask", nv_autoresize); bmeth(c, "-setAutoresizingMask:", nv_setAutoresize);
    bmeth(c, "-setAutoresizesSubviews:", nc_setNop); bmeth(c, "-resizeSubviewsWithOldSize:", nv_resizeSubs);
    bmeth(c, "-wantsLayer", nv_wantsLayer); bmeth(c, "-setWantsLayer:", nv_setWantsLayer); bmeth(c, "-layer", nv_layer);
    bmeth(c, "-alphaValue", nv_alpha); bmeth(c, "-setAlphaValue:", nv_setAlpha); bmeth(c, "-setToolTip:", nv_setToolTip);
    bmeth(c, "-toolTip", nv_toolTip); bmeth(c, "-isDescendantOf:", nv_isDesc); bmeth(c, "-visibleRect", nv_visibleRect);
    bmeth(c, "-centerScanRect:", nv_centerScan); bmeth(c, "-intrinsicContentSize", nv_intrinsic); bmeth(c, "-fittingSize", nv_fitting);
    bmeth(c, "-hitTest:", nv_hitTest); bmeth(c, "-convertPoint:fromView:", nv_convFrom); bmeth(c, "-convertPoint:toView:", nv_convTo);
    bmeth(c, "-convertRect:fromView:", nv_convRectFrom); bmeth(c, "-convertRect:toView:", nv_convRectTo);
    bmeth(c, "-convertRectToBacking:", nv_backing); bmeth(c, "-convertRectFromBacking:", nv_backing);
    bmeth(c, "-backingAlignedRect:options:", nv_centerScan);
    bmeth(c, "-mouse:inRect:", nv_mouseInRect); bmeth(c, "-addTrackingArea:", nv_addTracking);
    bmeth(c, "-removeTrackingArea:", nv_removeTracking); bmeth(c, "-trackingAreas", nv_trackings); bmeth(c, "-updateTrackingAreas", o_nop);
    bmeth(c, "-acceptsFirstMouse:", o_yes); bmeth(c, "-lockFocus", nv_lockFocus); bmeth(c, "-unlockFocus", nv_unlockFocus);
    bmeth(c, "-setTranslatesAutoresizingMaskIntoConstraints:", nc_setNop); bmeth(c, "-setNeedsLayout:", nc_setNop);
    bmeth(c, "-layoutSubtreeIfNeeded", o_nop); bmeth(c, "-layout", o_nop); bmeth(c, "-viewDidMoveToWindow", o_nop);
    bmeth(c, "-viewWillMoveToWindow:", o_nop1); bmeth(c, "-viewDidMoveToSuperview", o_nop); bmeth(c, "-didAddSubview:", o_nop1);
    bmeth(c, "-setFocusRingType:", nc_setNop); bmeth(c, "-menu", nv_menu); bmeth(c, "-setMenu:", o_nop1);
    bmeth(c, "-setAppearance:", o_nop1); bmeth(c, "-effectiveAppearance", o_nil); bmeth(c, "-setPostsFrameChangedNotifications:", nc_setNop);
    bmeth(c, "-setCanDrawConcurrently:", nc_setNop); bmeth(c, "-setLayerContentsRedrawPolicy:", nc_setNop);
    bmeth(c, "-addCursorRect:cursor:", o_nop2); bmeth(c, "-discardCursorRects", o_nop); bmeth(c, "-resetCursorRects", o_nop);
    bmeth(c, "-setFrameRotation:", nc_setNop); bmeth(c, "-setBoundsRotation:", nc_setNop); bmeth(c, "-registerForDraggedTypes:", o_nop1);
    bmeth(c, "-inLiveResize", o_no); bmeth(c, "-preservesContentDuringLiveResize", o_no); bmeth(c, "-allowsVibrancy", o_no);
    C_NSTrackingArea = bclass("NSTrackingArea", O, sizeof(struct otrack));
    c = C_NSTrackingArea;
    bmeth(c, "-initWithRect:options:owner:userInfo:", nt_init); bmeth(c, "-rect", nt_rect); bmeth(c, "-options", nt_opts);
    bmeth(c, "-owner", nt_owner); bmeth(c, "-userInfo", nt_info);

    /* 部品 */
    C_NSControl = bclass("NSControl", C_NSView, 0);
    c = C_NSControl;
    bmeth(c, "-initWithFrame:", nc_initFrame); bmeth(c, "-target", nc_target); bmeth(c, "-setTarget:", nc_setTarget);
    bmeth(c, "-action", nc_action); bmeth(c, "-setAction:", nc_setAction); bmeth(c, "-isEnabled", nc_enabled);
    bmeth(c, "-setEnabled:", nc_setEnabled); bmeth(c, "-isContinuous", nc_continuous); bmeth(c, "-setContinuous:", nc_setContinuous);
    bmeth(c, "-stringValue", nc_str); bmeth(c, "-setStringValue:", nc_setStr); bmeth(c, "-doubleValue", nc_dval);
    bmeth(c, "-setDoubleValue:", nc_setDval); bmeth(c, "-intValue", nc_ival); bmeth(c, "-integerValue", nc_lval);
    bmeth(c, "-floatValue", nc_fval); bmeth(c, "-setIntValue:", nc_setIval); bmeth(c, "-setIntegerValue:", nc_setLval);
    bmeth(c, "-setFloatValue:", nc_setFval); bmeth(c, "-objectValue", nc_objVal); bmeth(c, "-setObjectValue:", nc_setObjVal);
    bmeth(c, "-attributedStringValue", nc_astr); bmeth(c, "-setAttributedStringValue:", nc_setAstr);
    bmeth(c, "-font", nc_getFont); bmeth(c, "-setFont:", nc_setFont); bmeth(c, "-alignment", nc_align); bmeth(c, "-setAlignment:", nc_setAlign);
    bmeth(c, "-cell", nc_cell); bmeth(c, "-selectedCell", nc_cell); bmeth(c, "-sendAction:to:", nc_sendAction);
    bmeth(c, "-performClick:", nc_perform); bmeth(c, "-sizeToFit", nc_sizeToFit); bmeth(c, "-intrinsicContentSize", nc_intrinsic);
    bmeth(c, "-fittingSize", nc_intrinsic);
    bmeth(c, "-setControlSize:", nc_setNop); bmeth(c, "-controlSize", nc_zero); bmeth(c, "-setLineBreakMode:", tf_setLB);
    bmeth(c, "-setUsesSingleLineMode:", nc_setNop); bmeth(c, "-setTruncatesLastVisibleLine:", nc_setNop);
    bmeth(c, "-setScrollable:", nc_setNop); bmeth(c, "-setWraps:", tf_setWraps); bmeth(c, "-setFormatter:", o_nop1);
    bmeth(c, "-setRefusesFirstResponder:", nc_setNop); bmeth(c, "-setHighlighted:", nb_setHighlighted);
    bmeth(c, "-isHighlighted", o_no); bmeth(c, "-acceptsFirstResponder", nc_acceptsFR); bmeth(c, "-drawRect:", nc_drawRect);
    bmeth(c, "-isFlipped", nc_flipped); bmeth(c, "-mouseDown:", nc_mouseDown); bmeth(c, "-mouseDragged:", nc_mouseDragged);
    bmeth(c, "-mouseUp:", nc_mouseUp); bmeth(c, "-keyDown:", nc_keyDown); bmeth(c, "-insertText:", nc_insertText);
    bmeth(c, "-setBezelStyle:", nb_setBezel); bmeth(c, "-setTitle:", nb_setTitle); bmeth(c, "-title", nb_title);
    bmeth(c, "-setImage:", nb_setImage); bmeth(c, "-image", nb_image); bmeth(c, "-setImageScaling:", iv_setScaling);
    bmeth(c, "-setImagePosition:", nc_setNop); bmeth(c, "-setImageAlignment:", nc_setNop); bmeth(c, "-setImageFrameStyle:", nc_setNop);
    bmeth(c, "-setEditable:", tf_setEditable); bmeth(c, "-isEditable", tf_editable); bmeth(c, "-setSelectable:", tf_setSelectable);
    bmeth(c, "-isSelectable", tf_selectable); bmeth(c, "-setBezeled:", tf_setBezeled); bmeth(c, "-isBezeled", tf_bezeled);
    bmeth(c, "-setBordered:", tf_setBordered); bmeth(c, "-isBordered", tf_bordered); bmeth(c, "-setDrawsBackground:", tf_setDrawsBg);
    bmeth(c, "-drawsBackground", tf_drawsBg); bmeth(c, "-setTextColor:", tf_setTextColor); bmeth(c, "-textColor", tf_textColor);
    bmeth(c, "-setBackgroundColor:", tf_setBgColor); bmeth(c, "-backgroundColor", tf_bgColor);
    bmeth(c, "-setPlaceholderString:", tf_setPlaceholder); bmeth(c, "-placeholderString", tf_placeholder);
    bmeth(c, "-setPlaceholderAttributedString:", tf_setPlaceholder);
    bmeth(c, "-setDelegate:", tf_setDelegate); bmeth(c, "-delegate", tf_delegate); bmeth(c, "-setMaximumNumberOfLines:", tf_setMaxLines);
    bmeth(c, "-setPreferredMaxLayoutWidth:", nc_setNop); bmeth(c, "-selectText:", tf_selectText); bmeth(c, "-currentEditor", tf_currentEditor);
    bmeth(c, "-validateEditing", o_nop); bmeth(c, "-abortEditing", o_no); bmeth(c, "-setAllowsEditingTextAttributes:", nc_setNop);
    bmeth(c, "-setImportsGraphics:", nc_setNop); bmeth(c, "-setBezelColor:", o_nop1); bmeth(c, "-setContentTintColor:", o_nop1);
    C_NSButton = bclass("NSButton", C_NSControl, 0);
    c = C_NSButton;
    bmeth(c, "+buttonWithTitle:target:action:", nb_cl_title); bmeth(c, "+buttonWithImage:target:action:", nb_cl_image);
    bmeth(c, "+buttonWithTitle:image:target:action:", nb_cl_titleImage); bmeth(c, "+checkboxWithTitle:target:action:", nb_cl_check);
    bmeth(c, "+radioButtonWithTitle:target:action:", nb_cl_radio);
    bmeth(c, "-setButtonType:", nb_setType); bmeth(c, "-bezelStyle", nb_bezel); bmeth(c, "-state", nb_state); bmeth(c, "-setState:", nb_setState);
    bmeth(c, "-setKeyEquivalent:", nb_setKey); bmeth(c, "-keyEquivalent", nb_key); bmeth(c, "-setKeyEquivalentModifierMask:", nc_setNop);
    bmeth(c, "-setBordered:", nb_setBordered); bmeth(c, "-isBordered", nb_bordered); bmeth(c, "-highlight:", nb_highlight);
    bmeth(c, "-setAlternateTitle:", o_nop1); bmeth(c, "-setAllowsMixedState:", nc_setNop); bmeth(c, "-setShowsBorderOnlyWhileMouseInside:", nc_setNop);
    bmeth(c, "-setSound:", o_nop1); bmeth(c, "-setAttributedTitle:", nc_setAstr); bmeth(c, "-attributedTitle", nc_astr);
    bmeth(c, "-setHasDestructiveAction:", nc_setNop);
    C_NSTextField = bclass("NSTextField", C_NSControl, 0);
    c = C_NSTextField;
    bmeth(c, "+labelWithString:", tf_cl_label); bmeth(c, "+wrappingLabelWithString:", tf_cl_wrapping);
    bmeth(c, "+textFieldWithString:", tf_cl_field); bmeth(c, "+labelWithAttributedString:", tf_cl_alabel);
    C_NSSecureTextField = bclass("NSSecureTextField", C_NSTextField, 0);
    bclass("NSSearchField", C_NSTextField, 0);
    bclass("NSComboBox", C_NSTextField, 0);
    C_NSSlider = bclass("NSSlider", C_NSControl, 0);
    c = C_NSSlider;
    bmeth(c, "+sliderWithValue:minValue:maxValue:target:action:", sl_cl_make); bmeth(c, "-minValue", sl_min); bmeth(c, "-maxValue", sl_max);
    bmeth(c, "-setMinValue:", sl_setMin); bmeth(c, "-setMaxValue:", sl_setMax); bmeth(c, "-setVertical:", sl_setVertical);
    bmeth(c, "-isVertical", sl_vertical); bmeth(c, "-setNumberOfTickMarks:", nc_setNop); bmeth(c, "-setAllowsTickMarkValuesOnly:", nc_setNop);
    bmeth(c, "-setSliderType:", nc_setNop); bmeth(c, "-setTrackFillColor:", o_nop1);
    C_NSImageView = bclass("NSImageView", C_NSControl, 0);
    bmeth(C_NSImageView, "+imageViewWithImage:", iv_cl_image);
    bmeth(C_NSImageView, "-setImageScaling:", iv_setScaling); bmeth(C_NSImageView, "-setAnimates:", nc_setNop);
    C_NSProgress = bclass("NSProgressIndicator", C_NSView, 0);
    c = C_NSProgress;
    bmeth(c, "-initWithFrame:", pi_initFrame); bmeth(c, "-doubleValue", nc_dval); bmeth(c, "-setDoubleValue:", nc_setDval);
    bmeth(c, "-minValue", sl_min); bmeth(c, "-maxValue", sl_max); bmeth(c, "-setMinValue:", sl_setMin); bmeth(c, "-setMaxValue:", sl_setMax);
    bmeth(c, "-setIndeterminate:", pi_setIndet); bmeth(c, "-isIndeterminate", pi_indet); bmeth(c, "-incrementBy:", pi_inc);
    bmeth(c, "-startAnimation:", pi_anim); bmeth(c, "-stopAnimation:", pi_anim); bmeth(c, "-setStyle:", nc_setNop);
    bmeth(c, "-setUsesThreadedAnimation:", nc_setNop); bmeth(c, "-setDisplayedWhenStopped:", nc_setNop); bmeth(c, "-drawRect:", nc_drawRect);
    bmeth(c, "-setControlSize:", nc_setNop);
    C_NSTextView = bclass("NSTextView", C_NSView, 0);
    bclass("NSText", C_NSView, 0);
    c = C_NSTextView;
    bmeth(c, "+scrollableTextView", tv_scrollable); bmeth(c, "-initWithFrame:", tv_initFrame); bmeth(c, "-string", tv_string);
    bmeth(c, "-setString:", tv_setString); bmeth(c, "-textStorage", tv_storage); bmeth(c, "-setEditable:", tf_setEditable);
    bmeth(c, "-isEditable", tf_editable); bmeth(c, "-setSelectable:", tf_setSelectable); bmeth(c, "-setFont:", nc_setFont);
    bmeth(c, "-font", nc_getFont); bmeth(c, "-setTextColor:", tf_setTextColor); bmeth(c, "-textColor", tf_textColor);
    bmeth(c, "-setBackgroundColor:", tf_setBgColor); bmeth(c, "-setDrawsBackground:", tf_setDrawsBg); bmeth(c, "-setAlignment:", nc_setAlign);
    bmeth(c, "-setDelegate:", tf_setDelegate); bmeth(c, "-delegate", tf_delegate); bmeth(c, "-insertText:", nc_insertText);
    bmeth(c, "-drawRect:", nc_drawRect); bmeth(c, "-isFlipped", o_yes); bmeth(c, "-acceptsFirstResponder", o_yes);
    bmeth(c, "-mouseDown:", nc_mouseDown); bmeth(c, "-keyDown:", nc_keyDown); bmeth(c, "-setRichText:", nc_setNop);
    bmeth(c, "-setVerticallyResizable:", nc_setNop); bmeth(c, "-setHorizontallyResizable:", nc_setNop);
    bmeth(c, "-setAutomaticQuoteSubstitutionEnabled:", nc_setNop); bmeth(c, "-setAllowsUndo:", nc_setNop);
    bmeth(c, "-setTextContainerInset:", o_nop2); bmeth(c, "-textContainer", o_nil); bmeth(c, "-layoutManager", o_nil);
    bmeth(c, "-scrollRangeToVisible:", o_nop2); bmeth(c, "-setSelectedRange:", o_nop2);
    C_NSClipView = bclass("NSClipView", C_NSView, 0);
    C_NSScrollView = bclass("NSScrollView", C_NSView, 0);
    c = C_NSScrollView;
    bmeth(c, "-initWithFrame:", sv_initFrame); bmeth(c, "-documentView", sv_doc); bmeth(c, "-setDocumentView:", sv_setDoc);
    bmeth(c, "-contentView", sv_self); bmeth(c, "-contentSize", sv_content); bmeth(c, "-setHasVerticalScroller:", nc_setNop);
    bmeth(c, "-setHasHorizontalScroller:", nc_setNop); bmeth(c, "-setAutohidesScrollers:", nc_setNop); bmeth(c, "-setBorderType:", nc_setNop);
    bmeth(c, "-setDrawsBackground:", nc_setNop); bmeth(c, "-drawRect:", nc_drawRect); bmeth(c, "-isFlipped", sv_flipped);
    bmeth(c, "-setScrollerStyle:", nc_setNop); bmeth(c, "-reflectScrolledClipView:", o_nop1);
    C_NSStackView = bclass("NSStackView", C_NSView, 0);
    c = C_NSStackView;
    bmeth(c, "+stackViewWithViews:", st_cl_views); bmeth(c, "-initWithFrame:", st_initFrame);
    bmeth(c, "-addArrangedSubview:", st_addArranged); bmeth(c, "-addView:inGravity:", st_addArranged);
    bmeth(c, "-setOrientation:", st_setOrient); bmeth(c, "-setSpacing:", st_setSpacing); bmeth(c, "-setAlignment:", st_setAlign);
    bmeth(c, "-setDistribution:", nc_setNop); bmeth(c, "-setEdgeInsets:", o_nop4); bmeth(c, "-arrangedSubviews", st_arranged);
    bmeth(c, "-setFrame:", st_setFrame); bmeth(c, "-isFlipped", o_yes);
    C_NSBox = bclass("NSBox", C_NSView, 0);
    c = C_NSBox;
    bmeth(c, "-initWithFrame:", bx_initFrame); bmeth(c, "-contentView", bx_content); bmeth(c, "-setTitle:", bx_setTitle);
    bmeth(c, "-title", bx_title); bmeth(c, "-drawRect:", nc_drawRect); bmeth(c, "-setBoxType:", nc_setNop);
    bmeth(c, "-setTitlePosition:", nc_setNop); bmeth(c, "-setBorderType:", nc_setNop);

    /* 窓 */
    C_NSWindow = bclass("NSWindow", C_NSResponder, sizeof(struct owin));
    c = C_NSWindow;
    bmeth(c, "-initWithContentRect:styleMask:backing:defer:", wn_initRect);
    bmeth(c, "-initWithContentRect:styleMask:backing:defer:screen:", wn_initRectScreen); bmeth(c, "-init", wn_init);
    bmeth(c, "+windowWithContentViewController:", wn_cl_withVC); bmeth(c, "+contentRectForFrameRect:styleMask:", wn_cl_contentRect);
    bmeth(c, "+frameRectForContentRect:styleMask:", wn_cl_frameRect);
    bmeth(c, "-contentRectForFrameRect:", wn_contentRectFor); bmeth(c, "-frameRectForContentRect:", wn_frameRectFor);
    bmeth(c, "-contentView", wn_content); bmeth(c, "-setContentView:", wn_setContent); bmeth(c, "-title", wn_title);
    bmeth(c, "-setTitle:", wn_setTitle); bmeth(c, "-makeKeyAndOrderFront:", wn_makeKeyFront); bmeth(c, "-orderFront:", wn_orderFront);
    bmeth(c, "-orderFrontRegardless", wn_orderFront); bmeth(c, "-makeKeyWindow", wn_makeKey); bmeth(c, "-makeMainWindow", o_nop);
    bmeth(c, "-orderOut:", wn_orderOut); bmeth(c, "-orderBack:", wn_orderFront); bmeth(c, "-setIsVisible:", wn_setVisible);
    bmeth(c, "-close", wn_close); bmeth(c, "-performClose:", wn_performClose); bmeth(c, "-miniaturize:", o_nop1);
    bmeth(c, "-performMiniaturize:", o_nop1); bmeth(c, "-zoom:", o_nop1); bmeth(c, "-performZoom:", o_nop1);
    bmeth(c, "-isVisible", wn_isVisible); bmeth(c, "-isKeyWindow", wn_isKey); bmeth(c, "-isMainWindow", wn_isKey);
    bmeth(c, "-isMiniaturized", o_no); bmeth(c, "-isZoomed", o_no); bmeth(c, "-canBecomeKeyWindow", o_yes);
    bmeth(c, "-canBecomeMainWindow", o_yes); bmeth(c, "-frame", wn_frame); bmeth(c, "-contentLayoutRect", wn_contentLayoutRect);
    bmeth(c, "-setFrame:display:", wn_setFrameDisplay); bmeth(c, "-setFrame:display:animate:", wn_setFrameDisplayAnim);
    bmeth(c, "-setFrameOrigin:", wn_setFrameOrigin); bmeth(c, "-setFrameTopLeftPoint:", wn_setFrameTopLeft);
    bmeth(c, "-cascadeTopLeftFromPoint:", wn_cascade); bmeth(c, "-setContentSize:", wn_setContentSize); bmeth(c, "-center", wn_center);
    bmeth(c, "-delegate", wn_delegate); bmeth(c, "-setDelegate:", wn_setDelegate); bmeth(c, "-firstResponder", wn_first);
    bmeth(c, "-makeFirstResponder:", wn_makeFirst); bmeth(c, "-setAcceptsMouseMovedEvents:", wn_setAccMoved);
    bmeth(c, "-acceptsMouseMovedEvents", wn_accMoved); bmeth(c, "-setBackgroundColor:", wn_setBg); bmeth(c, "-backgroundColor", wn_bg);
    bmeth(c, "-setReleasedWhenClosed:", wn_setRWC); bmeth(c, "-isReleasedWhenClosed", wn_RWC); bmeth(c, "-styleMask", wn_style);
    bmeth(c, "-setStyleMask:", wn_setStyle); bmeth(c, "-setLevel:", wn_setLevel); bmeth(c, "-level", wn_level);
    bmeth(c, "-backingScaleFactor", wn_scale); bmeth(c, "-windowNumber", wn_num); bmeth(c, "-windowController", wn_wc);
    bmeth(c, "-setWindowController:", wn_setWC); bmeth(c, "-contentViewController", wn_vc); bmeth(c, "-setContentViewController:", wn_setVC);
    bmeth(c, "-initialFirstResponder", wn_initialFirst); bmeth(c, "-setInitialFirstResponder:", wn_setInitialFirst);
    bmeth(c, "-display", wn_display); bmeth(c, "-displayIfNeeded", wn_display); bmeth(c, "-setViewsNeedDisplay:", wn_setViewsNeed);
    bmeth(c, "-setMinSize:", wn_setMin); bmeth(c, "-minSize", wn_min); bmeth(c, "-setMaxSize:", o_nop2); bmeth(c, "-setContentMinSize:", wn_setMin);
    bmeth(c, "-setContentMaxSize:", o_nop2); bmeth(c, "-setContentAspectRatio:", o_nop2); bmeth(c, "-setAspectRatio:", o_nop2);
    bmeth(c, "-convertPointToScreen:", wn_toScreen); bmeth(c, "-convertPointFromScreen:", wn_fromScreen);
    bmeth(c, "-convertRectToScreen:", wn_rectToScreen); bmeth(c, "-convertRectFromScreen:", wn_rectFromScreen);
    bmeth(c, "-convertRectToBacking:", nv_backing); bmeth(c, "-convertBaseToScreen:", wn_toScreen);
    bmeth(c, "-mouseLocationOutsideOfEventStream", wn_mouseLoc); bmeth(c, "-screen", wn_screen); bmeth(c, "-dealloc", wn_dealloc);
    bmeth(c, "-fieldEditor:forObject:", wn_fieldEditor); bmeth(c, "-keyDown:", wn_keyDown); bmeth(c, "-sendEvent:", wn_sendEvent);
    bmeth(c, "-standardWindowButton:", wn_standardButton); bmeth(c, "-endEditingFor:", o_nop1); bmeth(c, "-selectNextKeyView:", o_nop1);
    bmeth(c, "-setTitlebarAppearsTransparent:", nc_setNop); bmeth(c, "-setTitleVisibility:", nc_setNop);
    bmeth(c, "-setCollectionBehavior:", nc_setNop); bmeth(c, "-toggleFullScreen:", o_nop1); bmeth(c, "-setOpaque:", nc_setNop);
    bmeth(c, "-setHasShadow:", nc_setNop); bmeth(c, "-setMovableByWindowBackground:", nc_setNop); bmeth(c, "-setMovable:", nc_setNop);
    bmeth(c, "-setRestorable:", nc_setNop); bmeth(c, "-setTabbingMode:", nc_setNop); bmeth(c, "-setFrameAutosaveName:", o_yes);
    bmeth(c, "-setAppearance:", o_nop1); bmeth(c, "-setShowsResizeIndicator:", nc_setNop); bmeth(c, "-invalidateCursorRectsForView:", o_nop1);
    bmeth(c, "-update", o_nop); bmeth(c, "-setAutorecalculatesKeyViewLoop:", nc_setNop); bmeth(c, "-disableScreenUpdatesUntilFlush", o_nop);
    bmeth(c, "-setToolbar:", o_nop1); bmeth(c, "-toolbar", o_nil); bmeth(c, "-setAllowsConcurrentViewDrawing:", nc_setNop);
    bmeth(c, "-setPreventsApplicationTerminationWhenModal:", nc_setNop); bmeth(c, "-setHidesOnDeactivate:", nc_setNop);
    bmeth(c, "-setIgnoresMouseEvents:", nc_setNop); bmeth(c, "-setAlphaValue:", nc_setNop); bmeth(c, "-setSubtitle:", o_nop1);
    bmeth(c, "-setDocumentEdited:", nc_setNop); bmeth(c, "-setRepresentedURL:", o_nop1); bmeth(c, "-setStyleMask:", wn_setStyle);
    bmeth(c, "-orderWindow:relativeTo:", o_nop2); bmeth(c, "-setAnimationBehavior:", nc_setNop); bmeth(c, "-setSharingType:", nc_setNop);
    bmeth(c, "-setDefaultButtonCell:", o_nop1); bmeth(c, "-flushWindow", o_nop); bmeth(c, "-attachedSheet", o_nil);
    bmeth(c, "-sheetParent", o_nil); bmeth(c, "-parentWindow", o_nil); bmeth(c, "-childWindows", o_nil);
    C_NSPanel = bclass("NSPanel", C_NSWindow, 0);
    bmeth(C_NSPanel, "-setFloatingPanel:", nc_setNop); bmeth(C_NSPanel, "-setBecomesKeyOnlyIfNeeded:", nc_setNop);
    bmeth(C_NSPanel, "-setWorksWhenModal:", nc_setNop);
    C_NSScreen = bclass("NSScreen", O, 0);
    main_screen.isa = C_NSScreen;
    c = C_NSScreen;
    bmeth(c, "+mainScreen", sc_main); bmeth(c, "+deepestScreen", sc_main); bmeth(c, "+screens", sc_screens);
    bmeth(c, "-frame", sc_frame); bmeth(c, "-visibleFrame", sc_visible); bmeth(c, "-backingScaleFactor", sc_scale);
    bmeth(c, "-deviceDescription", sc_desc); bmeth(c, "-localizedName", sc_name);

    /* 献立 */
    C_NSMenu = bclass("NSMenu", O, sizeof(struct omenu));
    c = C_NSMenu;
    bmeth(c, "-init", mn_init); bmeth(c, "-initWithTitle:", mn_initTitle); bmeth(c, "-dealloc", mn_dealloc); bmeth(c, "-addItem:", mn_add);
    bmeth(c, "-addItemWithTitle:action:keyEquivalent:", mn_addWith); bmeth(c, "-insertItem:atIndex:", mn_insert);
    bmeth(c, "-removeItemAtIndex:", mn_removeAt); bmeth(c, "-removeAllItems", mn_removeAll); bmeth(c, "-itemArray", mn_items);
    bmeth(c, "-items", mn_items); bmeth(c, "-numberOfItems", mn_count); bmeth(c, "-itemAtIndex:", mn_itemAt);
    bmeth(c, "-itemWithTitle:", mn_itemTitled); bmeth(c, "-itemWithTag:", mn_itemTag); bmeth(c, "-setSubmenu:forItem:", mn_setSub);
    bmeth(c, "-title", mn_title); bmeth(c, "-setTitle:", mn_setTitle); bmeth(c, "-setAutoenablesItems:", mn_setAutoenable);
    bmeth(c, "-setDelegate:", o_nop1); bmeth(c, "-update", o_nop); bmeth(c, "+setMenuBarVisible:", nc_setNop);
    bmeth(c, "-popUpMenuPositioningItem:atLocation:inView:", o_no);
    C_NSMenuItem = bclass("NSMenuItem", O, sizeof(struct omitem));
    c = C_NSMenuItem;
    bmeth(c, "+separatorItem", mi_sep); bmeth(c, "-init", mi_init); bmeth(c, "-initWithTitle:action:keyEquivalent:", mi_initFull);
    bmeth(c, "-dealloc", mi_dealloc); bmeth(c, "-title", mi_title); bmeth(c, "-setTitle:", mi_setTitle);
    bmeth(c, "-keyEquivalent", mi_key); bmeth(c, "-setKeyEquivalent:", mi_setKey); bmeth(c, "-submenu", mi_submenu);
    bmeth(c, "-setSubmenu:", mi_setSubmenu); bmeth(c, "-representedObject", mi_rep); bmeth(c, "-setRepresentedObject:", mi_setRep);
    bmeth(c, "-image", mi_image); bmeth(c, "-setImage:", mi_setImage); bmeth(c, "-target", mi_target); bmeth(c, "-setTarget:", mi_setTarget);
    bmeth(c, "-action", mi_action); bmeth(c, "-setAction:", mi_setAction); bmeth(c, "-keyEquivalentModifierMask", mi_mask);
    bmeth(c, "-setKeyEquivalentModifierMask:", mi_setMask); bmeth(c, "-tag", mi_tag); bmeth(c, "-setTag:", mi_setTag);
    bmeth(c, "-state", mi_state); bmeth(c, "-setState:", mi_setState); bmeth(c, "-isEnabled", mi_enabled); bmeth(c, "-setEnabled:", mi_setEnabled);
    bmeth(c, "-isHidden", mi_hidden); bmeth(c, "-setHidden:", mi_setHidden); bmeth(c, "-isSeparatorItem", mi_isSep);
    bmeth(c, "-hasSubmenu", mi_hasSub); bmeth(c, "-setToolTip:", o_nop1); bmeth(c, "-setIndentationLevel:", nc_setNop);

    /* コントローラ */
    C_NSViewController = bclass("NSViewController", C_NSResponder, sizeof(struct ovc));
    c = C_NSViewController;
    bmeth(c, "-init", vc_init); bmeth(c, "-initWithNibName:bundle:", vc_initNib); bmeth(c, "-loadView", vc_loadView);
    bmeth(c, "-view", vc_view); bmeth(c, "-setView:", vc_setView); bmeth(c, "-isViewLoaded", vc_loaded); bmeth(c, "-viewDidLoad", o_nop);
    bmeth(c, "-viewWillAppear", o_nop); bmeth(c, "-viewDidAppear", o_nop); bmeth(c, "-viewWillDisappear", o_nop);
    bmeth(c, "-viewDidDisappear", o_nop); bmeth(c, "-viewWillLayout", o_nop); bmeth(c, "-viewDidLayout", o_nop);
    bmeth(c, "-title", vc_title); bmeth(c, "-setTitle:", vc_setTitle); bmeth(c, "-representedObject", vc_rep);
    bmeth(c, "-setRepresentedObject:", vc_setRep); bmeth(c, "-preferredContentSize", vc_pref); bmeth(c, "-setPreferredContentSize:", vc_setPref);
    bmeth(c, "-dealloc", vc_dealloc); bmeth(c, "-viewIfLoaded", nr_next); bmeth(c, "-addChildViewController:", vc_addChild);
    bmeth(c, "-loadViewIfNeeded", vc_view);
    (void) vc_viewWin;
    C_NSWindowController = bclass("NSWindowController", C_NSResponder, sizeof(struct owc));
    c = C_NSWindowController;
    bmeth(c, "-initWithWindow:", wc_initWin); bmeth(c, "-initWithWindowNibName:", wc_initNib); bmeth(c, "-window", wc_window);
    bmeth(c, "-setWindow:", wc_setWindow); bmeth(c, "-showWindow:", wc_show); bmeth(c, "-close", wc_close); bmeth(c, "-windowDidLoad", o_nop);
    bmeth(c, "-windowWillLoad", o_nop); bmeth(c, "-contentViewController", wc_vc); bmeth(c, "-setContentViewController:", wc_setVC);
    bmeth(c, "-document", o_nil); bmeth(c, "-dealloc", wc_dealloc); bmeth(c, "-isWindowLoaded", o_yes);
    bmeth(c, "-setShouldCascadeWindows:", nc_setNop);

    /* アプリ */
    C_NSApplication = bclass("NSApplication", C_NSResponder, sizeof(struct oapp));
    c = C_NSApplication;
    bmeth(c, "+sharedApplication", nap_shared); bmeth(c, "-init", nap_init); bmeth(c, "-delegate", nap_delegate);
    bmeth(c, "-setDelegate:", nap_setDelegate); bmeth(c, "-mainMenu", nap_mainMenu); bmeth(c, "-setMainMenu:", nap_setMainMenu);
    bmeth(c, "-windows", nap_windows); bmeth(c, "-keyWindow", nap_keyWindow); bmeth(c, "-mainWindow", nap_keyWindow);
    bmeth(c, "-currentEvent", nap_curEvent); bmeth(c, "-activationPolicy", nap_policy); bmeth(c, "-setActivationPolicy:", nap_setPolicy);
    bmeth(c, "-isRunning", nap_isRunning); bmeth(c, "-isActive", nap_isActive); bmeth(c, "-activateIgnoringOtherApps:", nc_setNop);
    bmeth(c, "-activate", o_nop); bmeth(c, "-finishLaunching", nap_finishLaunching); bmeth(c, "-run", nap_run); bmeth(c, "-stop:", nap_stop);
    bmeth(c, "-terminate:", nap_terminate); bmeth(c, "-replyToApplicationShouldTerminate:", nap_replyTerminate);
    bmeth(c, "-sendEvent:", nap_sendEvent); bmeth(c, "-nextEventMatchingMask:untilDate:inMode:dequeue:", nap_nextEvent);
    bmeth(c, "-postEvent:atStart:", nap_postEvent); bmeth(c, "-discardEventsMatchingMask:beforeEvent:", nap_discard);
    bmeth(c, "-sendAction:to:from:", nap_sendAction); bmeth(c, "-targetForAction:", nap_targetFor);
    bmeth(c, "-targetForAction:to:from:", nap_targetFor3); bmeth(c, "-runModalForWindow:", nap_runModal);
    bmeth(c, "-stopModal", nap_stopModal); bmeth(c, "-stopModalWithCode:", nap_stopModalCode); bmeth(c, "-abortModal", nap_stopModal);
    bmeth(c, "-modalWindow", nap_modalWin); bmeth(c, "-hide:", nap_hide); bmeth(c, "-unhide:", nap_hide);
    bmeth(c, "-unhideAllApplications:", nap_hide); bmeth(c, "-hideOtherApplications:", nap_hide);
    bmeth(c, "-orderFrontStandardAboutPanel:", nap_nop1); bmeth(c, "-orderFrontStandardAboutPanelWithOptions:", nap_nop1);
    bmeth(c, "-setApplicationIconImage:", nap_nop1); bmeth(c, "-applicationIconImage", nap_icon); bmeth(c, "-setWindowsMenu:", nap_nop1);
    bmeth(c, "-setServicesMenu:", nap_nop1); bmeth(c, "-setHelpMenu:", nap_nop1); bmeth(c, "-requestUserAttention:", nap_attention);
    bmeth(c, "-updateWindows", o_nop); bmeth(c, "-effectiveAppearance", nap_appearance); bmeth(c, "-setAppearance:", nap_nop1);
    bmeth(c, "-setPresentationOptions:", nc_setNop); bmeth(c, "-presentationOptions", nc_zero); bmeth(c, "-dockTile", o_nil);
    bmeth(c, "-arrangeInFront:", nap_nop1); bmeth(c, "-miniaturizeAll:", nap_nop1); bmeth(c, "-registerForRemoteNotifications", o_nop);
    bmeth(c, "-setAutomaticCustomizeTouchBarMenuItemEnabled:", nc_setNop);

    /* 知らせの窓・その他 */
    C_NSAlert = bclass("NSAlert", O, sizeof(struct oalert));
    c = C_NSAlert;
    bmeth(c, "+alertWithError:", al_cl_withError); bmeth(c, "-init", al_init); bmeth(c, "-dealloc", al_dealloc);
    bmeth(c, "-setMessageText:", al_setMsg); bmeth(c, "-setInformativeText:", al_setInfo); bmeth(c, "-messageText", al_msg);
    bmeth(c, "-informativeText", al_info); bmeth(c, "-setAlertStyle:", al_setStyle); bmeth(c, "-addButtonWithTitle:", al_addButton);
    bmeth(c, "-buttons", al_buttons); bmeth(c, "-runModal", al_runModal); bmeth(c, "-setAccessoryView:", al_setAccessory);
    bmeth(c, "-accessoryView", al_accessory); bmeth(c, "-beginSheetModalForWindow:completionHandler:", al_beginSheet);
    bmeth(c, "-window", al_window); bmeth(c, "-layout", al_layout); bmeth(c, "-setIcon:", o_nop1); bmeth(c, "-setShowsHelp:", nc_setNop);
    bmeth(c, "-setShowsSuppressionButton:", nc_setNop);
    bmeth(C_NSButton, "-__alertClicked:", alert_btn_cb);
    (void) alert_result; (void) alert_clicked;
    C_NSCursor = bclass("NSCursor", O, 0);
    the_cursor.isa = C_NSCursor;
    c = C_NSCursor;
    const char *curs[] = {"+arrowCursor", "+IBeamCursor", "+pointingHandCursor", "+crosshairCursor", "+openHandCursor",
                          "+closedHandCursor", "+resizeLeftRightCursor", "+resizeUpDownCursor", "+currentCursor",
                          "+operationNotAllowedCursor", "+dragCopyCursor", "+disappearingItemCursor"};
    for (size_t i = 0; i < sizeof(curs) / sizeof(curs[0]); i++) bmeth(c, curs[i], cu_any);
    bmeth(c, "+hide", o_nop); bmeth(c, "+unhide", o_nop); bmeth(c, "+setHiddenUntilMouseMoves:", nc_setNop);
    bmeth(c, "-set", o_nop); bmeth(c, "-push", o_nop); bmeth(c, "-pop", o_nop); bmeth(c, "+pop", o_nop);
    bmeth(c, "-initWithImage:hotSpot:", o_self);
    C_NSPasteboard = bclass("NSPasteboard", O, 0);
    the_pboard.isa = C_NSPasteboard;
    c = C_NSPasteboard;
    bmeth(c, "+generalPasteboard", pb_general); bmeth(c, "-clearContents", pb_clear); bmeth(c, "-setString:forType:", pb_setString);
    bmeth(c, "-stringForType:", pb_string); bmeth(c, "-writeObjects:", pb_write); bmeth(c, "-declareTypes:owner:", nc_zero);
    C_NSSavePanel = bclass("NSSavePanel", C_NSPanel, 0);
    C_NSOpenPanel = bclass("NSOpenPanel", C_NSSavePanel, 0);
    c = C_NSSavePanel;
    bmeth(c, "+savePanel", op_panel); bmeth(c, "+openPanel", op_panel); bmeth(c, "-runModal", op_runModal);
    bmeth(c, "-beginSheetModalForWindow:completionHandler:", op_begin); bmeth(c, "-beginWithCompletionHandler:", op_beginNoWin);
    bmeth(c, "-URLs", op_urls); bmeth(c, "-URL", o_nil); bmeth(c, "-setCanChooseFiles:", nc_setNop);
    bmeth(c, "-setCanChooseDirectories:", nc_setNop); bmeth(c, "-setAllowsMultipleSelection:", nc_setNop);
    bmeth(c, "-setAllowedFileTypes:", o_nop1); bmeth(c, "-setAllowedContentTypes:", o_nop1); bmeth(c, "-setNameFieldStringValue:", o_nop1);
    bmeth(c, "-setDirectoryURL:", o_nop1); bmeth(c, "-setMessage:", o_nop1); bmeth(c, "-setPrompt:", o_nop1);
    bmeth(c, "-setCanCreateDirectories:", nc_setNop);
    C_NSWorkspace = bclass("NSWorkspace", O, 0);
    the_ws.isa = C_NSWorkspace;
    bmeth(C_NSWorkspace, "+sharedWorkspace", ws_shared); bmeth(C_NSWorkspace, "-openURL:", ws_open); bmeth(C_NSWorkspace, "-openFile:", ws_open);
    bmeth(C_NSWorkspace, "-notificationCenter", ns_nc_default);
    (void) ak_ver_dummy;
}
static void alert_clicked(struct oview *b) { (void) b; }
static void nv_lockFocus(struct oview *v, SEL s) {
    (void) s;
    /* 窓の中の view にあとから描く: 次の画面で描き直す */
    view_mark(v);
}
static void nv_unlockFocus(struct oview *v, SEL s) { (void) v; (void) s; }
