/* system/meteorit/src/mgl.c — обёртка MGL над платформенным DGL. */

#include "meteorit/mgl.h"

#define MGL_WINDOW_MAP_MAX 8u
static struct {
    MGLContext *ctx;
    MeteoritWindow *win;
} g_mgl_windows[MGL_WINDOW_MAP_MAX];

static int mgl_window_slot(MGLContext *ctx)
{
    unsigned i;
    for (i = 0; i < MGL_WINDOW_MAP_MAX; i++)
        if (g_mgl_windows[i].ctx == ctx)
            return (int)i;
    return -1;
}

int mglAttachWindow(MGLContext *context, MeteoritWindow *window)
{
    int slot;
    unsigned i;
    if (!context)
        return -1;
    slot = mgl_window_slot(context);
    if (!window) {
        if (slot >= 0) {
            g_mgl_windows[slot].ctx = 0;
            g_mgl_windows[slot].win = 0;
        }
        return 0;
    }
    if (slot < 0) {
        for (i = 0; i < MGL_WINDOW_MAP_MAX; i++) {
            if (!g_mgl_windows[i].ctx) {
                slot = (int)i;
                break;
            }
        }
    }
    if (slot < 0)
        return -1;
    g_mgl_windows[slot].ctx = context;
    g_mgl_windows[slot].win = window;
    return 0;
}

MeteoritWindow *mglGetWindow(MGLContext *context)
{
    int slot = context ? mgl_window_slot(context) : -1;
    return slot >= 0 ? g_mgl_windows[slot].win : 0;
}

MGLContext *mglCreateContextWindow(MeteoritWindow *window,
                                   int depth_bits, int double_buffer)
{
    MeteoritSurface *ms;
    MGLSurface surf;
    MGLContext *ctx;
    if (!window)
        return 0;
    ms = meteorit_window_surface(window);
    if (!ms || !ms->pixels || ms->width <= 0 || ms->height <= 0)
        return 0;
    surf.pixels = ms->pixels;
    surf.width = ms->width;
    surf.height = ms->height;
    surf.pitch = ms->pitch;
    surf.format = ms->format;
    ctx = dglCreateContextSurface(&surf, 0, depth_bits, double_buffer);
    if (!ctx)
        return 0;
    if (mglAttachWindow(ctx, window) != 0) {
        dglDestroyContext(ctx);
        return 0;
    }
    return ctx;
}

MGLContext *mglCreateContext(int width, int height, int depth_bits,
                             int double_buffer)
{
    return dglCreateContext(width, height, depth_bits, double_buffer);
}

MGLContext *mglCreateContextSurface(const MGLSurface *surface,
                                    int depth_bits, int double_buffer)
{
    return dglCreateContextSurface(surface, 0, depth_bits, double_buffer);
}

void mglDestroyContext(MGLContext *context)
{
    if (context)
        (void)mglAttachWindow(context, 0);
    dglDestroyContext(context);
}

void mglMakeCurrent(MGLContext *context)
{
    dglMakeCurrent(context);
}

MGLContext *mglGetCurrentContext(void)
{
    return dglGetCurrentContext();
}

int mglAttachSurface(MGLContext *context, const MGLSurface *surface)
{
    return dglAttachSurface(context, surface, 0);
}

void mglSwapBuffers(MGLContext *context)
{
    MeteoritWindow *win;
    dglSwapBuffers(context);
    win = mglGetWindow(context);
    if (win && meteorit_window_present(win, 0) != 0)
        (void)meteorit_window_present(win, 0);
}

void mglGetStats(MGLContext *context, MGLStats *out)
{
    dglGetStats(context, out);
}

const char *mglVersion(void)
{
    return "MGL 1.1 (Meteorit; OpenGL 1.1, Mesa headers, llvmpipe SIMD backend)";
}
