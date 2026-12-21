#ifndef METEORIT_MGL_H
#define METEORIT_MGL_H

/* MGL — OpenGL-совместимый слой Meteorit.
 *
 * Публичные заголовки GL/gl.h, GL/glu.h и платформенный GL/dgl.h остаются
 * API-совместимыми с OpenGL 1.1. MGL даёт единое имя для контекста и
 * обвязки Meteorit; в вендоренном каталоге mesa/ лежат заголовки Mesa
 * (источник https://archive.mesa3d.org/), используемые как эталон API и
 * основа для будущего Gallium/softpipe-бэкенда. */

#include "GL/gl.h"
#include "GL/glu.h"
#include "GL/dgl.h"
#include "meteorit/meteorit.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef DGLContext MGLContext;
typedef dgl_surface_t MGLSurface;
typedef dgl_stats_t MGLStats;

MGLContext *mglCreateContext(int width, int height, int depth_bits,
                             int double_buffer);
MGLContext *mglCreateContextSurface(const MGLSurface *surface,
                                    int depth_bits, int double_buffer);
/* Клиентский режим: контекст рисует в поверхность окна Meteorit, а
 * mglSwapBuffers отправляет SURF_COMMIT через DeltaIPC. */
MGLContext *mglCreateContextWindow(MeteoritWindow *window,
                                   int depth_bits, int double_buffer);
int mglAttachWindow(MGLContext *context, MeteoritWindow *window);
MeteoritWindow *mglGetWindow(MGLContext *context);
void mglDestroyContext(MGLContext *context);
void mglMakeCurrent(MGLContext *context);
MGLContext *mglGetCurrentContext(void);
int mglAttachSurface(MGLContext *context, const MGLSurface *surface);
void mglSwapBuffers(MGLContext *context);
void mglGetStats(MGLContext *context, MGLStats *out);
const char *mglVersion(void);

#ifdef __cplusplus
}
#endif

#endif /* METEORIT_MGL_H */
