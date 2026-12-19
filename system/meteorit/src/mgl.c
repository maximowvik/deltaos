/* system/meteorit/src/mgl.c — обёртка MGL над платформенным DGL. */

#include "meteorit/mgl.h"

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
    dglSwapBuffers(context);
}

void mglGetStats(MGLContext *context, MGLStats *out)
{
    dglGetStats(context, out);
}

const char *mglVersion(void)
{
    return "MGL 1.1 (Meteorit; OpenGL 1.1 compatible, Mesa headers vendored)";
}
