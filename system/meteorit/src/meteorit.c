/* system/meteorit/src/meteorit.c — единый API подсистемы Meteorit.
 *
 * Meteorit работает поверх DRM/KMS и оконного композитора ядра (DRM/WM):
 * драйвер drm-kms владеет режимами/VRAM и scanout, приложение получает
 * DRM-FB, рисует в него напрямую (2D/OpenGL через MGL/DGL) и отдаёт окно
 * композитору. Ни X.Org, ни Wayland в стеке не участвуют. */

#include "meteorit/meteorit.h"
#include "meteorit/mgl.h"
#include "libdelta.h"

struct meteorit_display {
    struct sys_drm_info info;
    unsigned refresh_hz;
    int driver_backed;
};

struct meteorit_window {
    MeteoritDisplay *display;
    unsigned fb_id;
    void *fb_map;
    int win_id;
    MeteoritSurface surface;
    struct sys_drm_win_req req;
};

struct meteorit_context {
    DGLContext *dgl;
};

static void mt_zero(void *dst, unsigned len)
{
    unsigned char *p = (unsigned char *)dst;
    unsigned i;

    for (i = 0; i < len; i++)
        p[i] = 0;
}

static void mt_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void mt_fill_surface(MeteoritSurface *s, uint32_t argb)
{
    unsigned x, y;
    uint32_t *p;

    if (!s || !s->pixels || s->width <= 0 || s->height <= 0)
        return;
    p = (uint32_t *)s->pixels;
    for (y = 0; y < (unsigned)s->height; y++) {
        uint32_t *row = (uint32_t *)((unsigned char *)p +
                                     (uint64_t)y * s->pitch);
        for (x = 0; x < (unsigned)s->width; x++) {
            unsigned r = (argb >> 16) & 0xFFu;
            unsigned g = (argb >> 8) & 0xFFu;
            unsigned b = argb & 0xFFu;
            if (s->format == 1u)
                row[x] = (b << 16) | (g << 8) | r;
            else
                row[x] = (r << 16) | (g << 8) | b;
        }
    }
}

const char *meteorit_version(void)
{
    return METEORIT_VERSION_STRING;
}

static void mt_fallback_info(struct sys_drm_info *info)
{
    mt_zero(info, (unsigned)sizeof(*info));
    info->width = METEORIT_FALLBACK_WIDTH;
    info->height = METEORIT_FALLBACK_HEIGHT;
    info->bpp = METEORIT_FALLBACK_BPP;
    info->pitch = METEORIT_FALLBACK_WIDTH * (METEORIT_FALLBACK_BPP / 8u);
    info->format = 1u;
    info->max_width = METEORIT_FALLBACK_WIDTH;
    info->max_height = METEORIT_FALLBACK_HEIGHT;
    info->vram_size = info->pitch * info->height;
    info->mode_count = 1u;
    mt_copy(info->name, sizeof(info->name), "fb0");
    mt_copy(info->driver, sizeof(info->driver), "fallback");
}

int meteorit_init(MeteoritDisplay **out)
{
    MeteoritDisplay *d;
    struct sys_drm_info info;
    int driver_ok;

    if (!out)
        return -1;
    *out = 0;
    driver_ok = delta_drm_info(0, &info) == 1 && info.bpp == 32u &&
                info.width != 0 && info.height != 0 && info.pitch != 0;
    if (!driver_ok)
        mt_fallback_info(&info);
    d = (MeteoritDisplay *)delta_alloc((unsigned)sizeof(*d));
    if (!d)
        return -1;
    mt_zero(d, (unsigned)sizeof(*d));
    d->info = info;
    d->driver_backed = driver_ok ? 1 : 0;
    d->refresh_hz = delta_get_refresh_hz();
    if (!d->refresh_hz)
        d->refresh_hz = 60u;
    *out = d;
    return 0;
}

void meteorit_shutdown(MeteoritDisplay *display)
{
    if (display)
        delta_free(display);
}

int meteorit_get_display_info(MeteoritDisplay *display,
                              MeteoritDisplayInfo *out)
{
    struct sys_drm_info info;

    if (!display || !out)
        return -1;
    if (delta_drm_info(0, &info) == 1 && info.bpp == 32u &&
        info.width != 0 && info.height != 0 && info.pitch != 0) {
        display->info = info;
        display->driver_backed = 1;
    }
    mt_zero(out, (unsigned)sizeof(*out));
    out->width = display->info.width;
    out->height = display->info.height;
    out->bpp = display->info.bpp;
    out->pitch = display->info.pitch;
    out->format = display->info.format;
    out->max_width = display->info.max_width;
    out->max_height = display->info.max_height;
    out->vram_size = display->info.vram_size;
    out->vram_used = display->info.vram_used;
    out->fb_count = display->info.fb_count;
    out->mode_sets = display->info.mode_sets;
    out->page_flips = display->info.page_flips;
    out->refresh_hz = display->refresh_hz ? display->refresh_hz : 60u;
    mt_copy(out->driver, sizeof(out->driver), display->info.driver);
    mt_copy(out->name, sizeof(out->name), display->info.name);
    return 0;
}

int meteorit_set_mode(MeteoritDisplay *display, unsigned width,
                      unsigned height, unsigned bpp)
{
    if (!display || delta_drm_set_mode(0, width, height, bpp) != 0)
        return -1;
    return delta_drm_info(0, &display->info) == 1 ? 0 : -1;
}

int meteorit_window_create(MeteoritDisplay *display,
                           const MeteoritWindowDesc *desc,
                           MeteoritWindow **out)
{
    MeteoritWindow *w;
    struct sys_drm_fb_info fi;
    struct sys_drm_win_req req;
    unsigned ww, hh, sx, sy;
    unsigned flags;

    if (!display || !desc || !out)
        return -1;
    *out = 0;
    w = (MeteoritWindow *)delta_alloc((unsigned)sizeof(*w));
    if (!w)
        return -1;
    mt_zero(w, (unsigned)sizeof(*w));
    w->display = display;

    flags = desc->flags & (METEORIT_WINDOW_DECORATED |
                           METEORIT_WINDOW_FULLSCREEN);
    if (flags & METEORIT_WINDOW_FULLSCREEN) {
        ww = display->info.width;
        hh = display->info.height;
        sx = 0;
        sy = 0;
    } else {
        ww = desc->width ? desc->width : display->info.width;
        hh = desc->height ? desc->height : display->info.height;
        if (ww > display->info.width) ww = display->info.width;
        if (hh > display->info.height) hh = display->info.height;
        sx = desc->x < 0 ? 0u : (unsigned)desc->x;
        sy = desc->y < 0 ? 0u : (unsigned)desc->y;
        if (sx + ww > display->info.width)
            sx = display->info.width > ww ? display->info.width - ww : 0u;
        if (sy + hh > display->info.height)
            sy = display->info.height > hh ? display->info.height - hh : 0u;
    }

    if (!display->driver_backed) {
        unsigned bytes = display->info.pitch * display->info.height;
        if (bytes == 0) {
            delta_free(w);
            return -1;
        }
        w->fb_map = delta_alloc(bytes);
        if (!w->fb_map) {
            delta_free(w);
            return -1;
        }
        w->fb_id = 0;
        w->win_id = 0;
        w->surface.pixels = w->fb_map;
        w->surface.width = (int)display->info.width;
        w->surface.height = (int)display->info.height;
        w->surface.pitch = display->info.pitch;
        w->surface.format = display->info.format;
        delta_drm_win_req_default(&req, 0);
        req.x = (int32_t)sx;
        req.y = (int32_t)sy;
        req.w = ww;
        req.h = hh;
        req.src_w = ww;
        req.src_h = hh;
        req.flags = flags;
        mt_copy(req.title, sizeof(req.title), desc->title);
        w->req = req;
        if (desc->background != 0u)
            mt_fill_surface(&w->surface, desc->background);
        *out = w;
        return 0;
    }

    if (delta_drm_fb_create(0, display->info.width, display->info.height,
                            32, display->info.format, &w->fb_id) != 0) {
        delta_free(w);
        return -1;
    }
    if (delta_drm_fb_info(0, w->fb_id, &fi) != 1) {
        (void)delta_drm_fb_destroy(0, w->fb_id);
        delta_free(w);
        return -1;
    }
    w->fb_map = delta_drm_fb_map(0, w->fb_id);
    if (!w->fb_map) {
        (void)delta_drm_fb_destroy(0, w->fb_id);
        delta_free(w);
        return -1;
    }
    w->surface.pixels = w->fb_map;
    w->surface.width = (int)fi.width;
    w->surface.height = (int)fi.height;
    w->surface.pitch = fi.pitch;
    w->surface.format = fi.format;

    delta_drm_win_req_default(&req, w->fb_id);
    req.x = (int32_t)sx;
    req.y = (int32_t)sy;
    req.w = ww;
    req.h = hh;
    req.src_x = 0;
    req.src_y = 0;
    req.src_w = ww;
    req.src_h = hh;
    req.flags = flags;
    mt_copy(req.title, sizeof(req.title), desc->title);
    w->req = req;
    w->win_id = delta_drm_win_create(&req);
    if (w->win_id < 0) {
        (void)delta_drm_fb_unmap(0, w->fb_id, w->fb_map);
        (void)delta_drm_fb_destroy(0, w->fb_id);
        delta_free(w);
        return -1;
    }
    if (desc->background != 0u)
        mt_fill_surface(&w->surface, desc->background);
    *out = w;
    return 0;
}

void meteorit_window_destroy(MeteoritWindow *window)
{
    if (!window)
        return;
    if (window->win_id > 0)
        (void)delta_drm_win_destroy((unsigned)window->win_id);
    if (window->fb_id) {
        if (window->fb_map)
            (void)delta_drm_fb_unmap(0, window->fb_id, window->fb_map);
        (void)delta_drm_fb_destroy(0, window->fb_id);
    } else if (window->fb_map) {
        delta_free(window->fb_map);
    }
    delta_free(window);
}

int meteorit_window_set_rect(MeteoritWindow *window, int x, int y,
                             unsigned width, unsigned height)
{
    struct sys_drm_win_req req;

    if (!window || width == 0 || height == 0)
        return -1;
    req = window->req;
    req.x = x;
    req.y = y;
    req.w = width;
    req.h = height;
    req.src_w = width;
    req.src_h = height;
    if (window->win_id > 0 &&
        delta_drm_win_set_attr((unsigned)window->win_id, &req) != 0)
        return -1;
    window->req = req;
    return 0;
}

int meteorit_window_set_title(MeteoritWindow *window, const char *title)
{
    struct sys_drm_win_req req;

    if (!window)
        return -1;
    req = window->req;
    mt_copy(req.title, sizeof(req.title), title);
    if (window->win_id > 0 &&
        delta_drm_win_set_attr((unsigned)window->win_id, &req) != 0)
        return -1;
    window->req = req;
    return 0;
}

MeteoritSurface *meteorit_window_surface(MeteoritWindow *window)
{
    return window ? &window->surface : 0;
}

int meteorit_window_present(MeteoritWindow *window, unsigned frame)
{
    if (!window)
        return -1;
    if (window->win_id <= 0)
        return 0; /* fallback-режим: поверхность только в памяти */
    return delta_drm_win_compose(frame) == 0 ? 0 : -1;
}

MeteoritContext *meteorit_context_create(MeteoritSurface *surface,
                                         unsigned flags)
{
    MeteoritContext *ctx;
    dgl_surface_t ds;
    int depth;

    if (!surface || !surface->pixels || surface->width <= 0 ||
        surface->height <= 0)
        return 0;
    ctx = (MeteoritContext *)delta_alloc((unsigned)sizeof(*ctx));
    if (!ctx)
        return 0;
    mt_zero(ctx, (unsigned)sizeof(*ctx));
    ds.pixels = surface->pixels;
    ds.width = surface->width;
    ds.height = surface->height;
    ds.pitch = surface->pitch;
    ds.format = surface->format;
    depth = (flags & METEORIT_CONTEXT_DEPTH) ? 24 : 0;
    ctx->dgl = dglCreateContextSurface(&ds, 0, depth, 0);
    if (!ctx->dgl) {
        delta_free(ctx);
        return 0;
    }
    return ctx;
}

void meteorit_context_destroy(MeteoritContext *context)
{
    if (!context)
        return;
    if (dglGetCurrentContext() == context->dgl)
        dglMakeCurrent(0);
    dglDestroyContext(context->dgl);
    delta_free(context);
}

void meteorit_make_current(MeteoritContext *context)
{
    dglMakeCurrent(context ? context->dgl : 0);
}

void meteorit_context_swap(MeteoritContext *context)
{
    if (context && context->dgl)
        dglSwapBuffers(context->dgl);
}

void *meteorit_context_native(MeteoritContext *context)
{
    return context ? (void *)context->dgl : 0;
}

void meteorit_clear(MeteoritContext *context, uint32_t argb)
{
    if (context && context->dgl)
        dgl2dClear(context->dgl, argb);
}

void meteorit_fill_rect(MeteoritContext *context, int x, int y,
                        int width, int height, uint32_t argb)
{
    if (context && context->dgl)
        dgl2dFillRect(context->dgl, x, y, width, height, argb);
}

void meteorit_gradient_rect(MeteoritContext *context, int x, int y,
                            int width, int height, uint32_t top,
                            uint32_t bottom, int vertical)
{
    if (context && context->dgl)
        dgl2dGradientRect(context->dgl, x, y, width, height, top, bottom,
                          vertical);
}

void meteorit_line(MeteoritContext *context, int x0, int y0,
                   int x1, int y1, uint32_t argb)
{
    if (context && context->dgl)
        dgl2dLine(context->dgl, x0, y0, x1, y1, argb);
}

int meteorit_poll_event(MeteoritEvent *event)
{
    static int known;
    static int lx, ly;
    static unsigned lbuttons;
    struct sys_mouse_info mi;
    int key, wheel;

    if (!event)
        return 0;
    mt_zero(event, (unsigned)sizeof(*event));
    key = keyboard_poll_key();
    if (key) {
        event->type = METEORIT_EVENT_KEY;
        event->key = key;
        return 1;
    }
    if (delta_mouse_state(&mi)) {
        if (!known) {
            known = 1;
            lx = mi.x;
            ly = mi.y;
            lbuttons = mi.buttons;
        }
        if (mi.buttons != lbuttons) {
            lbuttons = mi.buttons;
            event->type = METEORIT_EVENT_MOUSE_BUTTON;
            event->x = mi.x;
            event->y = mi.y;
            event->buttons = mi.buttons;
            return 1;
        }
        if (mi.x != lx || mi.y != ly) {
            lx = mi.x;
            ly = mi.y;
            event->type = METEORIT_EVENT_MOUSE_MOVE;
            event->x = mi.x;
            event->y = mi.y;
            event->buttons = mi.buttons;
            return 1;
        }
    }
    wheel = delta_ui_poll();
    if (wheel) {
        event->type = METEORIT_EVENT_MOUSE_WHEEL;
        event->wheel = wheel;
        return 1;
    }
    return 0;
}
