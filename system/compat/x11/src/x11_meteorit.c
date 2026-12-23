#include "../include/X11/Xlib.h"
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/gl.h"
#include "GL/dgl.h"
#include "../../libc/include/string.h"

#define XW_MAX 8
#define XGC_MAX 16
#define XEVQ_MAX 64

typedef struct x_window {
    int used;
    int mapped;
    int x, y, w, h;
    unsigned long bg;
    unsigned long border;
    MeteoritWindow *mw;
    MeteoritContext *ctx;
    char title[64];
    long mask;
} x_window_t;

typedef struct x_gc {
    int used;
    unsigned long fg;
} x_gc_t;

struct delta_x_display {
    MeteoritDisplay *md;
    MeteoritDisplayInfo info;
    int screen_w, screen_h;
    x_window_t wins[XW_MAX];
    x_gc_t gcs[XGC_MAX];
    DGLFont *font;
    XEvent events[XEVQ_MAX];
    int head, tail, count;
    unsigned frame;
    int known_mouse;
    int last_mx, last_my;
    unsigned last_buttons;
};

static x_window_t *xw_find(Display *d, Window win)
{
    if (!d || win == 0 || win > XW_MAX) return 0;
    return d->wins[win - 1].used ? &d->wins[win - 1] : 0;
}

static void xq_push(Display *d, const XEvent *ev)
{
    if (!d || d->count >= XEVQ_MAX) return;
    d->events[d->tail] = *ev;
    d->tail = (d->tail + 1) % XEVQ_MAX;
    d->count++;
}
static int xq_pop(Display *d, XEvent *ev)
{
    if (!d || d->count <= 0) return 0;
    if (ev) *ev = d->events[d->head];
    d->head = (d->head + 1) % XEVQ_MAX;
    d->count--;
    return 1;
}
static uint32_t x_argb(unsigned long pixel)
{
    return 0xFF000000u | (uint32_t)(pixel & 0xFFFFFFu);
}
static void x_load_font(Display *d)
{
    if (!d || d->font) return;
    d->font = dglFontLoadBuiltin(0);
    if (d->font) {
        (void)dglFontLoadFile(d->font, "/system/fonts/cyrillic.dfnt");
        (void)dglFontLoadFile(d->font, "/system/fonts/latin.dfnt");
        dglSetFont(d->font);
    }
}
static void x_make_current(Display *d, x_window_t *w)
{
    if (!d || !w || !w->ctx) return;
    meteorit_make_current(w->ctx);
}
static void x_prepare_gl(Display *d, x_window_t *w)
{
    (void)d;
    if (!w) return;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
}

Display *XOpenDisplay(const char *name)
{
    Display *d;
    (void)name;
    d = (Display *)delta_alloc(sizeof(*d));
    if (!d) return 0;
    memset(d, 0, sizeof(*d));
    if (meteorit_init(&d->md) != 0 || !d->md) {
        delta_free(d);
        return 0;
    }
    (void)meteorit_get_display_info(d->md, &d->info);
    d->screen_w = (int)d->info.width;
    d->screen_h = (int)d->info.height;
    if (d->screen_w <= 0 || d->screen_h <= 0) {
        d->screen_w = 1368; d->screen_h = 768;
    }
    x_load_font(d);
    return d;
}
int XCloseDisplay(Display *d)
{
    if (!d) return -1;
    for (int i = 0; i < XW_MAX; i++) {
        if (!d->wins[i].used) continue;
        if (d->wins[i].ctx) meteorit_context_destroy(d->wins[i].ctx);
        if (d->wins[i].mw) meteorit_window_destroy(d->wins[i].mw);
        d->wins[i].used = 0;
    }
    if (d->font) dglFontFree(d->font);
    if (d->md) meteorit_shutdown(d->md);
    delta_free(d);
    return 0;
}
int XDefaultScreen(Display *d) { (void)d; return 0; }
int XDisplayWidth(Display *d, int s) { (void)s; return d ? d->screen_w : 0; }
int XDisplayHeight(Display *d, int s) { (void)s; return d ? d->screen_h : 0; }
unsigned long XBlackPixel(Display *d, int s) { (void)d; (void)s; return 0x000000UL; }
unsigned long XWhitePixel(Display *d, int s) { (void)d; (void)s; return 0xFFFFFFUL; }
int XDefaultDepth(Display *d, int s) { (void)d; (void)s; return 32; }
Atom XInternAtom(Display *d, const char *name, Bool only) { (void)d; (void)name; (void)only; return XA_WM_NAME; }
int XSetWMProtocols(Display *d, Window w, Atom *p, int n) { (void)d; (void)w; (void)p; (void)n; return 1; }
int XFreeGC(Display *d, GC gc)
{
    if (d && gc > 0 && gc <= XGC_MAX) d->gcs[gc - 1].used = 0;
    return 0;
}
void XFree(void *p) { (void)p; }
int XAllocColor(Display *d, Colormap cmap, XColor *c) { (void)d; (void)cmap; (void)c; return 0; }

Window XCreateSimpleWindow(Display *d, Window parent, int x, int y,
                           unsigned int width, unsigned int height,
                           unsigned int border_width, unsigned long border,
                           unsigned long background)
{
    (void)parent; (void)border_width;
    if (!d) return 0;
    for (int i = 0; i < XW_MAX; i++) {
        if (d->wins[i].used) continue;
        memset(&d->wins[i], 0, sizeof(d->wins[i]));
        d->wins[i].used = 1;
        d->wins[i].x = x; d->wins[i].y = y;
        d->wins[i].w = (int)(width ? width : 480);
        d->wins[i].h = (int)(height ? height : 320);
        d->wins[i].bg = background;
        d->wins[i].border = border;
        return (Window)(i + 1);
    }
    return 0;
}
int XDestroyWindow(Display *d, Window win)
{
    x_window_t *w = xw_find(d, win);
    if (!w) return -1;
    if (w->ctx) meteorit_context_destroy(w->ctx);
    if (w->mw) meteorit_window_destroy(w->mw);
    w->used = 0;
    return 0;
}
int XMapWindow(Display *d, Window win)
{
    x_window_t *w = xw_find(d, win);
    MeteoritWindowDesc wd;
    if (!w || !d) return -1;
    if (w->mapped) return 0;
    memset(&wd, 0, sizeof(wd));
    wd.x = w->x; wd.y = w->y;
    wd.width = (unsigned)w->w; wd.height = (unsigned)w->h;
    wd.flags = METEORIT_WINDOW_DECORATED;
    wd.background = 0xFF000000u | ((uint32_t)w->bg & 0xFFFFFFu);
    strncpy(wd.title, w->title, sizeof(wd.title) - 1);
    if (meteorit_window_create(d->md, &wd, &w->mw) != 0 || !w->mw) return -1;
    w->ctx = meteorit_context_create(meteorit_window_surface(w->mw), 0);
    if (!w->ctx) { meteorit_window_destroy(w->mw); w->mw = 0; return -1; }
    w->mapped = 1;
    x_make_current(d, w);
    x_load_font(d);
    x_prepare_gl(d, w);
    XEvent ev; memset(&ev, 0, sizeof(ev));
    ev.type = Expose; ev.xexpose.display = d; ev.xexpose.window = win;
    ev.xexpose.width = w->w; ev.xexpose.height = w->h;
    xq_push(d, &ev);
    return 0;
}
int XUnmapWindow(Display *d, Window win)
{
    x_window_t *w = xw_find(d, win);
    (void)d;
    if (w) w->mapped = 0;
    return 0;
}
int XSelectInput(Display *d, Window win, long mask)
{
    x_window_t *w = xw_find(d, win);
    if (w) w->mask = mask;
    return 0;
}
int XFlush(Display *d)
{
    if (!d) return -1;
    for (int i = 0; i < XW_MAX; i++) {
        x_window_t *w = &d->wins[i];
        if (!w->used || !w->mapped || !w->mw) continue;
        x_make_current(d, w);
        x_prepare_gl(d, w);
        (void)meteorit_window_present(w->mw, d->frame++);
    }
    return 0;
}
int XSync(Display *d, Bool discard) { (void)discard; return XFlush(d); }
GC XCreateGC(Display *d, Window win, unsigned long mask, void *values)
{
    (void)win; (void)mask; (void)values;
    if (!d) return 0;
    for (int i = 0; i < XGC_MAX; i++) {
        if (d->gcs[i].used) continue;
        d->gcs[i].used = 1;
        d->gcs[i].fg = 0xFFFFFFUL;
        return (GC)(i + 1);
    }
    return 0;
}
int XSetForeground(Display *d, GC gc, unsigned long pixel)
{
    if (!d || gc == 0 || gc > XGC_MAX || !d->gcs[gc - 1].used) return -1;
    d->gcs[gc - 1].fg = pixel;
    return 0;
}
static x_gc_t *xgc_get(Display *d, GC gc)
{
    if (!d || gc == 0 || gc > XGC_MAX || !d->gcs[gc - 1].used) return 0;
    return &d->gcs[gc - 1];
}
int XFillRectangle(Display *d, Window win, GC gc, int x, int y,
                   unsigned int width, unsigned int height)
{
    x_window_t *w = xw_find(d, win);
    x_gc_t *g = xgc_get(d, gc);
    if (!w || !w->mapped || !w->ctx || !g) return -1;
    x_make_current(d, w);
    meteorit_fill_rect(w->ctx, x, y, (int)width, (int)height, x_argb(g->fg));
    return 0;
}
int XDrawRectangle(Display *d, Window win, GC gc, int x, int y,
                   unsigned int width, unsigned int height)
{
    if (XFillRectangle(d, win, gc, x, y, width, 1) != 0) return -1;
    if (XFillRectangle(d, win, gc, x, y + (int)height - 1, width, 1) != 0) return -1;
    if (XFillRectangle(d, win, gc, x, y, 1, height) != 0) return -1;
    if (XFillRectangle(d, win, gc, x + (int)width - 1, y, 1, height) != 0) return -1;
    return 0;
}
int XDrawLine(Display *d, Window win, GC gc, int x1, int y1, int x2, int y2)
{
    x_window_t *w = xw_find(d, win);
    x_gc_t *g = xgc_get(d, gc);
    if (!w || !w->mapped || !w->ctx || !g) return -1;
    x_make_current(d, w);
    meteorit_line(w->ctx, x1, y1, x2, y2, x_argb(g->fg));
    return 0;
}
static int x_draw_text(Display *d, Window win, GC gc, int x, int y,
                       const char *text, int length)
{
    x_window_t *w = xw_find(d, win);
    x_gc_t *g = xgc_get(d, gc);
    char tmp[256];
    int n;
    if (!w || !w->mapped || !w->ctx || !g || !text) return -1;
    n = length < 0 ? (int)strlen(text) : length;
    if (n < 0) n = 0;
    if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
    memcpy(tmp, text, (size_t)n);
    tmp[n] = 0;
    x_make_current(d, w);
    x_prepare_gl(d, w);
    x_load_font(d);
    if (d->font) dglDrawTextGL(d->font, x, y, tmp, (uint32_t)(g->fg & 0xFFFFFFu), 0);
    return 0;
}
int XDrawString(Display *d, Window win, GC gc, int x, int y,
                const char *text, int length)
{
    return x_draw_text(d, win, gc, x, y, text, length);
}
int XDrawImageString(Display *d, Window win, GC gc, int x, int y,
                     const char *text, int length)
{
    return x_draw_text(d, win, gc, x, y, text, length);
}
int XStoreName(Display *d, Window win, const char *name)
{
    x_window_t *w = xw_find(d, win);
    if (!w) return -1;
    if (name) strncpy(w->title, name, sizeof(w->title) - 1);
    if (w->mw) (void)meteorit_window_set_title(w->mw, w->title);
    return 0;
}

static void x_poll_events(Display *d)
{
    MeteoritEvent ev;
    if (!d) return;
    while (meteorit_display_poll_event(d->md, &ev)) {
        XEvent xe;
        memset(&xe, 0, sizeof(xe));
        if (ev.type == METEORIT_EVENT_MOUSE_MOVE) {
            xe.type = MotionNotify;
            xe.xmotion.x = ev.x; xe.xmotion.y = ev.y;
            xe.xmotion.x_root = ev.x; xe.xmotion.y_root = ev.y;
            xe.xmotion.state = ev.buttons;
            for (int i = 0; i < XW_MAX; i++) {
                x_window_t *w = &d->wins[i];
                if (!w->used || !w->mapped) continue;
                if (ev.x >= w->x && ev.x < w->x + w->w &&
                    ev.y >= w->y && ev.y < w->y + w->h) {
                    xe.xmotion.window = (Window)(i + 1);
                    xe.xmotion.display = d;
                    xe.xmotion.x -= w->x; xe.xmotion.y -= w->y;
                    xq_push(d, &xe);
                    break;
                }
            }
        } else if (ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
            xe.type = ev.pressed ? ButtonPress : ButtonRelease;
            xe.xbutton.window = 1;
            xe.xbutton.display = d;
            xe.xbutton.x = ev.x; xe.xbutton.y = ev.y;
            xe.xbutton.x_root = ev.x; xe.xbutton.y_root = ev.y;
            xe.xbutton.button = (unsigned)(ev.button > 0 ? ev.button : 1);
            xe.xbutton.state = ev.buttons;
            xq_push(d, &xe);
        } else if (ev.type == METEORIT_EVENT_KEY && ev.pressed) {
            xe.type = KeyPress;
            xe.xkey.display = d;
            xe.xkey.window = 1;
            xe.xkey.keycode = (unsigned)ev.key;
            xq_push(d, &xe);
        }
    }
}
int XPending(Display *d)
{
    if (!d) return 0;
    x_poll_events(d);
    return d->count;
}
int XNextEvent(Display *d, XEvent *event)
{
    if (!d || !event) return -1;
    for (;;) {
        x_poll_events(d);
        if (xq_pop(d, event)) return 0;
        delta_sleep(10);
    }
}
int XCheckTypedEvent(Display *d, int type, XEvent *event)
{
    if (!d) return 0;
    x_poll_events(d);
    for (int i = 0; i < d->count; i++) {
        int idx = (d->head + i) % XEVQ_MAX;
        if (d->events[idx].type == type) {
            if (event) *event = d->events[idx];
            for (int j = i; j + 1 < d->count; j++) {
                int a = (d->head + j) % XEVQ_MAX;
                int b = (d->head + j + 1) % XEVQ_MAX;
                d->events[a] = d->events[b];
            }
            d->tail = (d->tail + XEVQ_MAX - 1) % XEVQ_MAX;
            d->count--;
            return 1;
        }
    }
    return 0;
}
int XPeekEvent(Display *d, XEvent *event)
{
    if (!d || !event) return -1;
    x_poll_events(d);
    if (!d->count) return -1;
    *event = d->events[d->head];
    return 0;
}
