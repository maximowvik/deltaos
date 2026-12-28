/* libmeteorit-gl: клиентская libGL поверх DGL (бэкенд №1) и virgl (5.5). */
#include "../include/meteorit_gl.h"

int meteorit_gl_create(meteorit_gl_context_t *gl, const dgl_surface_t *surface,
                       const meteorit_gl_config_t *cfg)
{
    meteorit_gl_config_t local;
    uint32_t req;
    int depth;
    DGLContext *ctx;

    if (!gl || !surface || !surface->pixels || surface->width <= 0 ||
        surface->height <= 0)
        return -1;
    if (!cfg) {
        meteorit_gl_config_default(&local);
        cfg = &local;
    }
    req = cfg->backend;
    if (req != METEORIT_GL_BACKEND_DGL && req != METEORIT_GL_BACKEND_VIRGL)
        req = METEORIT_GL_BACKEND_DGL;
    depth = cfg->depth_bits;
    if (req == METEORIT_GL_BACKEND_VIRGL && cfg->allow_virgl && depth <= 0)
        depth = 24;
    ctx = dglCreateContextSurface(surface, 0, depth, cfg->double_buffer);
    if (!ctx)
        return -1;
    gl->dgl = ctx;
    gl->surface = *surface;
    gl->requested_backend = req;
    gl->active_backend = METEORIT_GL_BACKEND_DGL;
    gl->depth_bits = depth;
    gl->double_buffer = cfg->double_buffer;
    gl->virgl_ready = 0;
    if (req == METEORIT_GL_BACKEND_VIRGL && cfg->allow_virgl &&
        dglVirglAvailable(ctx)) {
        gl->active_backend = METEORIT_GL_BACKEND_VIRGL;
        gl->virgl_ready = 1;
    }
    return 0;
}

void meteorit_gl_destroy(meteorit_gl_context_t *gl)
{
    if (!gl)
        return;
    if (gl->dgl) {
        dglMakeCurrent(0);
        dglDestroyContext(gl->dgl);
    }
    gl->dgl = 0;
    gl->requested_backend = 0u;
    gl->active_backend = 0u;
    gl->depth_bits = 0;
    gl->double_buffer = 0;
    gl->virgl_ready = 0;
}

void meteorit_gl_make_current(meteorit_gl_context_t *gl)
{
    if (gl && gl->dgl)
        dglMakeCurrent(gl->dgl);
}

DGLContext *meteorit_gl_native(meteorit_gl_context_t *gl)
{
    return gl ? gl->dgl : 0;
}

int meteorit_gl_attach_surface(meteorit_gl_context_t *gl,
                               const dgl_surface_t *surface)
{
    int rc;
    if (!gl || !gl->dgl || !surface)
        return -1;
    rc = dglAttachSurface(gl->dgl, surface, 0);
    if (rc == 0)
        gl->surface = *surface;
    return rc;
}

int meteorit_gl_virgl_ready(const meteorit_gl_context_t *gl)
{
    return gl && gl->virgl_ready ? 1 : 0;
}

int meteorit_gl_present(MeteoritWindow *window, unsigned frame)
{
    if (!window)
        return -1;
    return meteorit_window_present(window, frame) == 0 ? 0 : -1;
}

int meteorit_gl_present_rect(MeteoritWindow *window, unsigned frame,
                             int x, int y, unsigned width, unsigned height)
{
    if (!window)
        return -1;
    if (width && height) {
        DGLContext *ctx = dglGetCurrentContext();
        if (ctx)
            (void)dglVirglPresentDamage(ctx, x, y, width, height);
    }
    return meteorit_window_present_rect(window, frame, x, y,
                                        width, height) == 0 ? 0 : -1;
}

int meteorit_gl_present_damage(MeteoritWindow *window, unsigned frame,
                               const MeteoritRect *rects, unsigned count)
{
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    unsigned i;
    if (!window)
        return -1;
    for (i = 0u; i < count; i++) {
        int32_t rx1, ry1;
        if (!rects || !rects[i].width || !rects[i].height)
            continue;
        rx1 = rects[i].x + (int32_t)rects[i].width;
        ry1 = rects[i].y + (int32_t)rects[i].height;
        if (!x1 && !y1) {
            x0 = rects[i].x;
            y0 = rects[i].y;
            x1 = rx1;
            y1 = ry1;
        } else {
            if (rects[i].x < x0) x0 = rects[i].x;
            if (rects[i].y < y0) y0 = rects[i].y;
            if (rx1 > x1) x1 = rx1;
            if (ry1 > y1) y1 = ry1;
        }
    }
    if (x1 > x0 && y1 > y0) {
        DGLContext *ctx = dglGetCurrentContext();
        if (ctx)
            (void)dglVirglPresentDamage(ctx, x0, y0,
                                        (unsigned)(x1 - x0),
                                        (unsigned)(y1 - y0));
    }
    return meteorit_window_present_damage(window, frame, rects, count) == 0 ?
           0 : -1;
}
