/* libmeteorit-gui: общие GUI-примитивы (пункт 5.4). */
#include "../include/meteorit_gui.h"
#include "GL/gl.h"
#include "GL/dgl.h"
#include "meteorit2d.h"

DGLContext *mg_context_create_surface(const dgl_surface_t *surface,
                                      int depth_bits, int double_buffer)
{
    DGLContext *ctx;
    if (!surface)
        return 0;
    ctx = dglCreateContextSurface(surface, 0, depth_bits, double_buffer);
    if (ctx)
        dglMakeCurrent(ctx);
    return ctx;
}

DGLFont *mg_font_create_default(void)
{
    DGLFont *font = dglFontLoadBuiltin(0);
    if (!font)
        return 0;
    (void)dglFontLoadFile(font, "/system/fonts/latin.dfnt");
    (void)dglFontLoadFile(font, "/system/resources/fonts/latin.dfnt");
    (void)dglFontLoadFile(font, "/system/resources/fonts/cyrillic.dfnt");
    (void)dglFontLoadFile(font, "/system/fonts/cyrillic.dfnt");
    (void)dglFontLoadFile(font, "/system/resources/fonts/symbols.dfnt");
    (void)dglFontLoadFile(font, "/system/fonts/symbols.dfnt");
    (void)dglFontLoadFile(font, "/system/resources/fonts/emoji.dfnt");
    (void)dglFontLoadFile(font, "/system/fonts/emoji.dfnt");
    /* GUI-путь использует TrueType-растеризацию (чистая графика), если
     * шрифт есть в образе; DFNT-атлас остаётся fallback для TUI/консоли. */
    if (!dglFontIsTrueType(font)) {
        (void)dglFontLoadTrueType(font,
                                  "/system/resources/fonts/OpenSans-Regular.ttf",
                                  16);
        if (!dglFontIsTrueType(font))
            (void)dglFontLoadTrueType(font, "/system/fonts/OpenSans-Regular.ttf", 16);
        if (!dglFontIsTrueType(font))
            (void)dglFontLoadTrueType(font,
                                      "/system/resources/fonts/OpenSans-Regular.ttf",
                                      16);
    }
    dglBindFont(font);
    return font;
}

void mg_canvas_init(mg_canvas_t *cv, DGLContext *ctx, DGLFont *font,
                    void *pixels, int width, int height,
                    unsigned pitch, unsigned format)
{
    if (!cv)
        return;
    cv->ctx = ctx;
    cv->font = font;
    cv->pixels = pixels;
    cv->width = width;
    cv->height = height;
    cv->pitch = pitch;
    cv->format = format;
}

void mg_canvas_set_context(mg_canvas_t *cv, DGLContext *ctx, DGLFont *font,
                           void *pixels, int width, int height,
                           unsigned pitch, unsigned format)
{
    mg_canvas_init(cv, ctx, font, pixels, width, height, pitch, format);
}

void mg_prepare_2d(DGLContext *ctx, int width, int height)
{
    if (!ctx)
        return;
    dglMakeCurrent(ctx);
    glViewport(0, 0, width, height);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, width, height, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_LIGHTING);
    glDisable(GL_FOG);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(1, 1, 1, 1);
    glDepthMask(0);
}

void mg_fill_rect(mg_canvas_t *cv, int x, int y, int w, int h,
                  uint32_t argb)
{
    if (!cv || w <= 0 || h <= 0)
        return;
    if (cv->ctx) {
        dglMakeCurrent(cv->ctx);
        dgl2dFillRect(cv->ctx, x, y, w, h, argb);
        return;
    }
    if (!cv->pixels || cv->width <= 0 || cv->height <= 0 || cv->pitch < 4u)
        return;
    {
        uint32_t raw = m2d_pack(argb & 0x00FFFFFFu, cv->format);
        int x0 = x < 0 ? 0 : x;
        int y0 = y < 0 ? 0 : y;
        int x1 = x + w > cv->width ? cv->width : x + w;
        int y1 = y + h > cv->height ? cv->height : y + h;
        if (x1 <= x0 || y1 <= y0)
            return;
        for (int row = y0; row < y1; row++) {
            uint32_t *p = (uint32_t *)((uint8_t *)cv->pixels +
                                        (uint64_t)(unsigned)row * cv->pitch);
            m2d_fill_row(p, (unsigned)x0, (unsigned)x1, raw);
        }
    }
}

void mg_fill_rect_raw(mg_canvas_t *cv, int x0, int y0, int x1, int y1,
                      uint32_t raw)
{
    if (!cv || x1 <= x0 || y1 <= y0)
        return;
    if (cv->width > 0) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > cv->width) x1 = cv->width;
        if (y1 > cv->height) y1 = cv->height;
        if (x1 <= x0 || y1 <= y0)
            return;
    }
    if (cv->ctx) {
        uint32_t argb;
        if (cv->format == DELTA_FMT_XBGR8888_LE)
            argb = 0xFF000000u | ((raw & 0xFFu) << 16) |
                   (raw & 0xFF00u) | ((raw >> 16) & 0xFFu);
        else
            argb = 0xFF000000u | (raw & 0xFFFFFFu);
        dglMakeCurrent(cv->ctx);
        dgl2dFillRect(cv->ctx, x0, y0, x1 - x0, y1 - y0, argb);
        return;
    }
    if (!cv->pixels || cv->pitch < 4u)
        return;
    for (int y = y0; y < y1; y++) {
        uint32_t *row = (uint32_t *)((uint8_t *)cv->pixels +
                                     (uint64_t)(unsigned)y * cv->pitch);
        m2d_fill_row(row, (unsigned)x0, (unsigned)x1, raw);
    }
}

void mg_draw_cells(mg_canvas_t *cv, int x, int y, int cols, int rows,
                   const dgl_cell_t *cells)
{
    if (!cv || !cv->ctx || !cv->font || !cells || cols <= 0 || rows <= 0)
        return;
    dglMakeCurrent(cv->ctx);
    dglDrawCellsGL(cv->font, x, y, cols, rows, cells);
}

int mg_draw_text(mg_canvas_t *cv, int x, int y, const char *text,
                 uint32_t fg, uint32_t bg, int max_cells)
{
    dgl_cell_t cells[64];
    int n = 0;
    const char *p = text;
    if (!cv || !cv->ctx || !cv->font || !p)
        return 0;
    if (max_cells <= 0 || max_cells > 64)
        max_cells = 64;
    /* Графический путь: TrueType-глифы растеризуются в пиксели, без
     * терминальной сетки/DFNT-ячеек. */
    if (dglFontIsTrueType(cv->font)) {
        char sub[257];
        int sl = 0;
        int w, h;
        while (*p && n < max_cells) {
            const char *start = p;
            uint32_t cp = mg_utf8_next(&p);
            int len;
            if (!cp)
                break;
            len = (int)(p - start);
            if (sl + len >= (int)sizeof(sub))
                break;
            for (; len > 0; len--)
                sub[sl++] = *start++;
            n++;
        }
        sub[sl] = '\0';
        if (n > 0) {
            w = dglTextWidth(cv->font, sub, &h);
            if (w <= 0)
                w = n * (dglFontCellW(cv->font) > 0 ? dglFontCellW(cv->font) : 12);
            if (h <= 0)
                h = dglFontCellH(cv->font) > 0 ? dglFontCellH(cv->font) : 24;
            /* Только глифы: фон под буквами не заливается и остаётся
             * полностью прозрачным (виден ранее нарисованный фон). */
            (void)bg;
            dglMakeCurrent(cv->ctx);
            dglDrawStringGL(cv->font, x, y, sub, fg);
        }
        return n;
    }
    while (*p && n < max_cells) {
        uint32_t cp = mg_utf8_next(&p);
        if (!cp)
            break;
        cells[n].ch = cp;
        cells[n].fg = fg;
        cells[n].bg = 0u;
        cells[n].fg_idx = 0u;
        cells[n].bg_idx = 0u;
        n++;
    }
    if (n > 0)
        mg_draw_cells(cv, x, y, n, 1, cells);
    return n;
}

void mg_draw_bevel(mg_canvas_t *cv, int x, int y, int w, int h,
                   uint32_t face, int sunken)
{
    if (!cv || w <= 0 || h <= 0)
        return;
    mg_fill_rect(cv, x, y, w, h, face);
    if (!sunken) {
        mg_fill_rect(cv, x, y, w, 2, 0xFFFFFFFFu);
        mg_fill_rect(cv, x, y, 2, h, 0xFFFFFFFFu);
        mg_fill_rect(cv, x, y + h - 2, w, 2, 0xFF808080u);
        mg_fill_rect(cv, x + w - 2, y, 2, h, 0xFF000000u);
    } else {
        mg_fill_rect(cv, x, y, w, 2, 0xFF808080u);
        mg_fill_rect(cv, x, y, 2, h, 0xFF808080u);
        mg_fill_rect(cv, x, y + h - 2, w, 2, 0xFFFFFFFFu);
        mg_fill_rect(cv, x + w - 2, y, 2, h, 0xFFFFFFFFu);
    }
}

void mg_draw_button(mg_canvas_t *cv, int x, int y, int w, int h,
                    const char *label, uint32_t face, uint32_t fg,
                    int sunken, int max_cells)
{
    int fh, ty;
    if (!cv || w <= 0 || h <= 0)
        return;
    mg_draw_bevel(cv, x, y, w, h, face, sunken);
    if (!label || !cv->font)
        return;
    fh = dglFontCellH(cv->font);
    if (fh <= 0)
        fh = 16;
    ty = y + (h - fh) / 2;
    if (ty < y)
        ty = y;
    (void)mg_draw_text(cv, x + 8, ty, label, fg, face, max_cells);
}

void mg_draw_panel(mg_canvas_t *cv, const mg_theme_t *theme,
                   const mg_rect_t *r, int sunken)
{
    if (!cv || !theme || !r || r->w <= 0 || r->h <= 0)
        return;
    mg_fill_rect(cv, r->x, r->y, r->w, r->h, theme->panel_bg);
    if (theme->border_w > 0) {
        mg_fill_rect(cv, r->x, r->y, r->w, theme->border_w,
                     sunken ? theme->window_shadow : theme->border_dark);
        mg_fill_rect(cv, r->x, r->y, theme->border_w, r->h,
                     sunken ? theme->window_shadow : theme->border_dark);
        mg_fill_rect(cv, r->x, r->y + r->h - theme->border_w, r->w,
                     theme->border_w,
                     sunken ? theme->window_light : theme->border_dark);
        mg_fill_rect(cv, r->x + r->w - theme->border_w, r->y,
                     theme->border_w, r->h,
                     sunken ? theme->window_light : theme->border_dark);
    }
}

void mg_draw_label(mg_canvas_t *cv, const mg_theme_t *theme,
                   const mg_rect_t *r, const char *text, int selected)
{
    int fh, ty;
    uint32_t fg, bg;
    if (!cv || !theme || !r || !text || r->w <= 0 || r->h <= 0)
        return;
    fg = selected ? theme->selection_fg : theme->window_fg;
    bg = selected ? theme->selection_bg : theme->window_bg;
    if (selected)
        mg_fill_rect(cv, r->x, r->y, r->w, r->h, bg);
    if (!cv->font)
        return;
    fh = dglFontCellH(cv->font);
    if (fh <= 0)
        fh = 16;
    ty = r->y + (r->h - fh) / 2;
    if (ty < r->y)
        ty = r->y;
    (void)mg_draw_text(cv, r->x + 2, ty, text, fg, bg, r->w / 8);
}

void mg_draw_button_ex(mg_canvas_t *cv, const mg_theme_t *theme,
                       const mg_rect_t *r, const char *label,
                       int pressed, int max_cells)
{
    if (!cv || !theme || !r || r->w <= 0 || r->h <= 0)
        return;
    mg_draw_bevel(cv, r->x, r->y, r->w, r->h, theme->button_face,
                  pressed ? 1 : 0);
    if (label)
        (void)mg_draw_text(cv, r->x + 8,
                           r->y + (r->h - (cv->font ?
                                  dglFontCellH(cv->font) : 16)) / 2,
                           label, theme->button_fg, theme->button_face,
                           max_cells);
}

void mg_draw_checkbox(mg_canvas_t *cv, const mg_theme_t *theme,
                      const mg_rect_t *r, const char *label, int checked)
{
    int box = 14;
    int by;
    if (!cv || !theme || !r || r->w <= 0 || r->h <= 0)
        return;
    if (box > r->h)
        box = r->h;
    by = r->y + (r->h - box) / 2;
    mg_draw_bevel(cv, r->x, by, box, box, theme->button_face, 1);
    if (checked && box >= 8)
        mg_fill_rect(cv, r->x + 4, by + 4, box - 8, box - 8, theme->accent);
    if (label && cv->font) {
        int fh = dglFontCellH(cv->font);
        int ty = r->y + (r->h - (fh > 0 ? fh : 16)) / 2;
        (void)mg_draw_text(cv, r->x + box + 6, ty < r->y ? r->y : ty,
                           label, theme->window_fg, theme->window_bg,
                           r->w / 8);
    }
}

void mg_draw_progress(mg_canvas_t *cv, const mg_theme_t *theme,
                      const mg_rect_t *r, int permille)
{
    int inner_w;
    int fill_w;
    if (!cv || !theme || !r || r->w <= 0 || r->h <= 0)
        return;
    mg_draw_bevel(cv, r->x, r->y, r->w, r->h, theme->button_face, 1);
    if (permille < 0)
        permille = 0;
    if (permille > 1000)
        permille = 1000;
    inner_w = r->w - 4;
    if (inner_w <= 0)
        return;
    fill_w = inner_w * permille / 1000;
    if (fill_w > 0)
        mg_fill_rect(cv, r->x + 2, r->y + 2, fill_w, r->h - 4,
                     theme->accent);
}
