#ifndef METEORIT_GL_H
#define METEORIT_GL_H

#include <stdint.h>
#include "GL/gl.h"
#include "GL/dgl.h"
#include "meteorit/meteorit.h"

/* libmeteorit-gl — клиентская libGL DeltaOS (пункт 5.5).
 *
 * Бэкенд №1 — программный DGL (GL/gl.h + dgl.c). Второй бэкенд — virgl HW:
 * DGL-контекст инициализирует virgl-ресурс при глубине > 0 и наличии
 * виртуального GPU; активный бэкенд фиксируется в контексте. Present всегда
 * идёт через протокол meteoritd (MeteoritWindow), без прямого DRM-scanout. */

#define METEORIT_GL_BACKEND_AUTO   0u
#define METEORIT_GL_BACKEND_DGL    1u   /* программный DGL — бэкенд №1 */
#define METEORIT_GL_BACKEND_VIRGL  2u   /* virgl/Mesa HW */

typedef struct meteorit_gl_config {
    uint32_t backend;       /* METEORIT_GL_BACKEND_* */
    int depth_bits;         /* 0 — без z-буфера; 24 — типичный 3D */
    int double_buffer;      /* 1 — back-буфер DGL + dglSwapBuffers */
    int allow_virgl;        /* 1 — разрешить virgl, если он доступен */
} meteorit_gl_config_t;

typedef struct meteorit_gl_context {
    DGLContext *dgl;
    dgl_surface_t surface;
    uint32_t requested_backend;
    uint32_t active_backend;
    int depth_bits;
    int double_buffer;
    int virgl_ready;
} meteorit_gl_context_t;

static inline const char *meteorit_gl_backend_name(uint32_t backend)
{
    switch (backend) {
    case METEORIT_GL_BACKEND_DGL:   return "dgl";
    case METEORIT_GL_BACKEND_VIRGL: return "virgl";
    case METEORIT_GL_BACKEND_AUTO:  return "auto";
    default:                        return "unknown";
    }
}

static inline void meteorit_gl_config_default(meteorit_gl_config_t *cfg)
{
    if (!cfg)
        return;
    cfg->backend = METEORIT_GL_BACKEND_DGL;
    cfg->depth_bits = 24;
    cfg->double_buffer = 0;
    cfg->allow_virgl = 0;
}

int meteorit_gl_create(meteorit_gl_context_t *gl, const dgl_surface_t *surface,
                       const meteorit_gl_config_t *cfg);
void meteorit_gl_destroy(meteorit_gl_context_t *gl);
void meteorit_gl_make_current(meteorit_gl_context_t *gl);
DGLContext *meteorit_gl_native(meteorit_gl_context_t *gl);
int meteorit_gl_attach_surface(meteorit_gl_context_t *gl,
                               const dgl_surface_t *surface);
int meteorit_gl_virgl_ready(const meteorit_gl_context_t *gl);

/* Present только через протокол meteoritd (MeteoritWindow). */
int meteorit_gl_present(MeteoritWindow *window, unsigned frame);
int meteorit_gl_present_rect(MeteoritWindow *window, unsigned frame,
                             int x, int y, unsigned width, unsigned height);
int meteorit_gl_present_damage(MeteoritWindow *window, unsigned frame,
                               const MeteoritRect *rects, unsigned count);

#endif /* METEORIT_GL_H */
