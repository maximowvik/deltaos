#ifndef DELTA_GLCURSOR_H
#define DELTA_GLCURSOR_H

/* Shared software mouse-pointer overlay for DRM/OpenGL clients (shell_gl,
 * glcube). The VGA driver only paints the pointer into the legacy console
 * framebuffer, which is hidden while another DRM framebuffer is scanned out;
 * applications rendering their own DRM surface draw it here. */

#include "libdelta.h"
#include "GL/dgl.h"
#include "drivers/video/mouse_cursor.h"

static inline uint32_t glcursor_div255(uint32_t v)
{
    uint32_t t = v + 128u;
    return (t + (t >> 8)) >> 8;
}

static inline void glcursor_draw_pixels(void *pixels, int width, int height,
                                        unsigned pitch, unsigned format,
                                        int mx, int my)
{
    uint32_t *fb = (uint32_t *)pixels;
    uint32_t stride;
    int ox, oy, y, x;

    if (!fb || width <= 0 || height <= 0 || pitch < (unsigned)width * 4u)
        return;
    stride = pitch / 4u;
    ox = mx - MOUSE_CURSOR_HOTSPOT_X;
    oy = my - MOUSE_CURSOR_HOTSPOT_Y;

    for (y = 0; y < MOUSE_CURSOR_HEIGHT; y++) {
        int dy = oy + y;
        if (dy < 0 || dy >= height) continue;
        for (x = 0; x < MOUSE_CURSOR_WIDTH; x++) {
            int dx = ox + x;
            uint32_t a, old, dr, dg, db, sr, sg, sb, nr, ng, nb, rgb;
            if (dx < 0 || dx >= width) continue;
            a = mouse_cursor_alpha[y][x];
            if (!a) continue;
            old = fb[(uint64_t)dy * stride + (uint32_t)dx];
            if (format == 1u) {
                dr = old & 255u;
                dg = (old >> 8) & 255u;
                db = (old >> 16) & 255u;
            } else {
                dr = (old >> 16) & 255u;
                dg = (old >> 8) & 255u;
                db = old & 255u;
            }
            rgb = dglFontPaletteGet(mouse_cursor_color[y][x]);
            sr = (rgb >> 16) & 255u;
            sg = (rgb >> 8) & 255u;
            sb = rgb & 255u;
            if (a >= 255u) {
                nr = sr; ng = sg; nb = sb;
            } else {
                uint32_t ia = 255u - a;
                nr = glcursor_div255(sr * a + dr * ia);
                ng = glcursor_div255(sg * a + dg * ia);
                nb = glcursor_div255(sb * a + db * ia);
            }
            if (format == 1u)
                fb[(uint64_t)dy * stride + (uint32_t)dx] =
                    nr | (ng << 8) | (nb << 16);
            else
                fb[(uint64_t)dy * stride + (uint32_t)dx] =
                    (nr << 16) | (ng << 8) | nb;
        }
    }
}

static inline void glcursor_draw(DGLContext *ctx, int mx, int my)
{
    dgl_surface_t s;
    if (!ctx || dglGetSurface(ctx, &s) != 0 || !s.pixels) return;
    glcursor_draw_pixels(s.pixels, s.width, s.height, s.pitch, s.format,
                         mx, my);
}

#endif /* DELTA_GLCURSOR_H */
