#ifndef METEORIT_GUI_H
#define METEORIT_GUI_H

#include <stdint.h>
#include "GL/dgl.h"
#include "drivers/gpu/delta_fmt.h"

/* libmeteorit-gui — GUI-toolkit DeltaOS (пункт 5.4).
 *
 * Живёт в процессе приложения и рисует в его swapchain-буфер через
 * DGL/2D-слой Meteorit. Содержит канвас, прямоугольники, текст
 * (UTF-8→ячейки шрифта), темы, линейный layout, bevel-рамки, кнопки,
 * панели, чекбоксы и прогресс. libmeteorit-tui строится поверх этого слоя. */

typedef struct mg_canvas {
    DGLContext *ctx;       /* nullptr — прямой CPU-путь через meteorit2d */
    DGLFont *font;
    void *pixels;
    int width;
    int height;
    unsigned pitch;
    unsigned format;
} mg_canvas_t;

typedef struct mg_rect {
    int x;
    int y;
    int w;
    int h;
} mg_rect_t;

/* Классическая win98-подобная тема DeltaOS (цвета 0xAARRGGBB). */
typedef struct mg_theme {
    uint32_t window_bg;
    uint32_t window_fg;
    uint32_t window_light;
    uint32_t window_shadow;
    uint32_t window_dark;
    uint32_t button_face;
    uint32_t button_fg;
    uint32_t panel_bg;
    uint32_t border_dark;
    uint32_t menu_bg;
    uint32_t menu_fg;
    uint32_t selection_bg;
    uint32_t selection_fg;
    uint32_t accent;
    uint32_t disabled_fg;
    int border_w;
    int bevel_w;
    int pad;
    int gap;
    int row_h;
    int button_h;
} mg_theme_t;

static inline void mg_theme_init_default(mg_theme_t *t)
{
    if (!t)
        return;
    t->window_bg = 0xFFC0C0C0u;
    t->window_fg = 0xFF000000u;
    t->window_light = 0xFFFFFFFFu;
    t->window_shadow = 0xFF808080u;
    t->window_dark = 0xFF000000u;
    t->button_face = 0xFFC0C0C0u;
    t->button_fg = 0xFF000000u;
    t->panel_bg = 0xFFC0C0C0u;
    t->border_dark = 0xFF000000u;
    t->menu_bg = 0xFFC0C0C0u;
    t->menu_fg = 0xFF000000u;
    t->selection_bg = 0xFF000080u;
    t->selection_fg = 0xFFFFFFFFu;
    t->accent = 0xFF000080u;
    t->disabled_fg = 0xFF808080u;
    t->border_w = 1;
    t->bevel_w = 2;
    t->pad = 4;
    t->gap = 4;
    t->row_h = 22;
    t->button_h = 24;
}

#define MG_LAYOUT_VERTICAL   0
#define MG_LAYOUT_HORIZONTAL 1

typedef struct mg_layout {
    int x, y, width, height;
    int cursor_x, cursor_y;
    int pad, gap;
    int orientation;
    int row_h;
} mg_layout_t;

static inline void mg_layout_init(mg_layout_t *l, int x, int y,
                                  int width, int height,
                                  int orientation, int pad, int gap)
{
    if (!l)
        return;
    l->x = x; l->y = y; l->width = width; l->height = height;
    l->pad = pad; l->gap = gap; l->orientation = orientation;
    l->row_h = 22;
    l->cursor_x = x + pad;
    l->cursor_y = y + pad;
}

/* Выдать следующий слот layout. 0 — слот не помещается/нет места. */
static inline int mg_layout_next(mg_layout_t *l, int pref_w, int pref_h,
                                 mg_rect_t *out)
{
    if (!l || !out)
        return 0;
    if (l->orientation == MG_LAYOUT_HORIZONTAL) {
        int w = pref_w > 0 ? pref_w : 0;
        int h = pref_h > 0 ? pref_h : l->height - 2 * l->pad;
        if (w <= 0 || h <= 0)
            return 0;
        if (l->cursor_x + w > l->x + l->width - l->pad)
            return 0;
        out->x = l->cursor_x;
        out->y = l->y + l->pad;
        out->w = w;
        out->h = h;
        l->cursor_x += w + l->gap;
        return 1;
    }
    {
        int w = pref_w > 0 ? pref_w : l->width - 2 * l->pad;
        int h = pref_h > 0 ? pref_h : l->row_h;
        if (w <= 0 || h <= 0)
            return 0;
        if (l->cursor_y + h > l->y + l->height - l->pad)
            return 0;
        out->x = l->x + l->pad;
        out->y = l->cursor_y;
        out->w = w;
        out->h = h;
        l->cursor_y += h + l->gap;
        return 1;
    }
}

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

/* Создать DGL-контекст для поверхности (5.4: TUI не вызывает DGL напрямую). */
DGLContext *mg_context_create_surface(const dgl_surface_t *surface,
                                      int depth_bits, int double_buffer);
/* Загрузить встроенный шрифт + стандартные DFNT (кириллица/символы/emoji). */
DGLFont *mg_font_create_default(void);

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

/* Тематизированные виджеты (5.4, дореализация). */
void mg_draw_panel(mg_canvas_t *cv, const mg_theme_t *theme,
                   const mg_rect_t *r, int sunken);
void mg_draw_label(mg_canvas_t *cv, const mg_theme_t *theme,
                   const mg_rect_t *r, const char *text, int selected);
void mg_draw_button_ex(mg_canvas_t *cv, const mg_theme_t *theme,
                       const mg_rect_t *r, const char *label,
                       int pressed, int max_cells);
void mg_draw_checkbox(mg_canvas_t *cv, const mg_theme_t *theme,
                      const mg_rect_t *r, const char *label, int checked);
void mg_draw_progress(mg_canvas_t *cv, const mg_theme_t *theme,
                      const mg_rect_t *r, int permille);

#endif /* METEORIT_GUI_H */
