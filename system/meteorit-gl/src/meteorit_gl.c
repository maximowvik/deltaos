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
    return meteorit_window_present_rect(window, frame, x, y,
                                        width, height) == 0 ? 0 : -1;
}

int meteorit_gl_present_damage(MeteoritWindow *window, unsigned frame,
                               const MeteoritRect *rects, unsigned count)
{
    if (!window)
        return -1;
    return meteorit_window_present_damage(window, frame, rects, count) == 0 ?
           0 : -1;
}
