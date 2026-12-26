#ifndef METEORIT_GUI_H
#define METEORIT_GUI_H

#include <stdint.h>
#include "GL/dgl.h"
#include "drivers/gpu/delta_fmt.h"

/* libmeteorit-gui — минимальный GUI-toolkit DeltaOS (пункт 5.4).
 *
 * Живёт в процессе приложения и рисует в его swapchain-буфер через
 * DGL/2D-слой Meteorit. Содержит общие примитивы виджетов: канвас,
 * прямоугольники, текст (UTF-8→ячейки шрифта), bevel-рамки и кнопки.
 * libmeteorit-tui строится поверх этого слоя. */

typedef struct mg_canvas {
    DGLContext *ctx;       /* nullptr — прямой CPU-путь через meteorit2d */
    DGLFont *font;
    void *pixels;
    int width;
    int height;
    unsigned pitch;
    unsigned format;
} mg_canvas_t;

/* Декодировать следующий UTF-8 code point; возвращает 0 в конце строки. */
static inline uint32_t mg_utf8_next(const char **pp)
{
    const unsigned char *p;
    uint32_t cp;
    if (!pp || !*pp || !**pp)
        return 0u;
    p = (const unsigned char *)*pp;
    if (p[0] < 0x80u) {
        *pp += 1;
        return p[0];
    }
    if ((p[0] & 0xE0u) == 0xC0u && (p[1] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x1Fu) << 6) |
             (uint32_t)(p[1] & 0x3Fu);
        *pp += 2;
        return cp;
    }
    if ((p[0] & 0xF0u) == 0xE0u && (p[1] & 0xC0u) == 0x80u &&
        (p[2] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x0Fu) << 12) |
             ((uint32_t)(p[1] & 0x3Fu) << 6) |
             (uint32_t)(p[2] & 0x3Fu);
        *pp += 3;
        return cp;
    }
    if ((p[0] & 0xF8u) == 0xF0u && (p[1] & 0xC0u) == 0x80u &&
        (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x07u) << 18) |
             ((uint32_t)(p[1] & 0x3Fu) << 12) |
             ((uint32_t)(p[2] & 0x3Fu) << 6) |
             (uint32_t)(p[3] & 0x3Fu);
        *pp += 4;
        return cp;
    }
    *pp += 1;
    return '?';
}

/* Упаковать 0x00RRGGBB в 32bpp формат поверхности. */
static inline uint32_t mg_pack_rgb(unsigned format, uint32_t rgb)
{
    unsigned r = (rgb >> 16) & 255u;
    unsigned g = (rgb >> 8) & 255u;
    unsigned b = rgb & 255u;
    if (format == DELTA_FMT_XBGR8888_LE)
        return r | (g << 8) | (b << 16);
    return (r << 16) | (g << 8) | b;
}

/* 0x00RRGGBB -> 0xFFRRGGBB (для DGL API). */
static inline uint32_t mg_argb(uint32_t rgb)
{
    return 0xFF000000u | (rgb & 0x00FFFFFFu);
}

static inline int mg_rect_contains(int x, int y, int w, int h,
                                   int px, int py)
{
    return w > 0 && h > 0 && px >= x && py >= y &&
           px < x + w && py < y + h;
}

void mg_canvas_init(mg_canvas_t *cv, DGLContext *ctx, DGLFont *font,
                    void *pixels, int width, int height,
                    unsigned pitch, unsigned format);
void mg_canvas_set_context(mg_canvas_t *cv, DGLContext *ctx, DGLFont *font,
                           void *pixels, int width, int height,
                           unsigned pitch, unsigned format);
void mg_prepare_2d(DGLContext *ctx, int width, int height);

void mg_fill_rect(mg_canvas_t *cv, int x, int y, int w, int h,
                  uint32_t argb);
/* Заливка в уже упакованном формате поверхности (для TUI/кэшей). */
void mg_fill_rect_raw(mg_canvas_t *cv, int x0, int y0, int x1, int y1,
                      uint32_t raw);
void mg_draw_cells(mg_canvas_t *cv, int x, int y, int cols, int rows,
                   const dgl_cell_t *cells);
int mg_draw_text(mg_canvas_t *cv, int x, int y, const char *text,
                 uint32_t fg, uint32_t bg, int max_cells);
void mg_draw_bevel(mg_canvas_t *cv, int x, int y, int w, int h,
                   uint32_t face, int sunken);
void mg_draw_button(mg_canvas_t *cv, int x, int y, int w, int h,
                    const char *label, uint32_t face, uint32_t fg,
                    int sunken, int max_cells);

#endif /* METEORIT_GUI_H */
