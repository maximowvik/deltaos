/* meterorit_widgets_draw.c — отрисовка виджетов через libmeteorit-gui. */
#include "mw_internal.h"

#define MW_WHITE 0xFFFFFFFFu
#define MW_BLACK 0xFF000000u

static uint32_t mw_d_mix(uint32_t a, uint32_t b, int t);

/* Крупный шрифт для заголовка панели описания (как в Проводнике 98). */
static DGLFont *mw_d_banner_font(void)
{
    static DGLFont *font;
    static int tried;
    if (!tried) {
        tried = 1;
        font = dglFontLoadBuiltin(0);
        if (font)
            (void)dglFontLoadTrueType(font,
                "/system/resources/fonts/OpenSans-Regular.ttf", 20);
    }
    if (font && dglFontIsTrueType(font))
        return font;
    return 0;
}

static void mw_d_image_dest(const mw_bitmap_t *bm, const mg_rect_t *area,
                            int mode, int *dx, int *dy, int *dw, int *dh);
static void mw_d_blit(mg_canvas_t *cv, const mw_bitmap_t *bm,
                      int dx, int dy, int dw, int dh, const mg_rect_t *clip);
static void mw_d_image_placeholder(mg_canvas_t *cv, const mw_context_t *ctx,
                                   const mg_rect_t *r, int with_text);

static int mw_d_isqrt(int n)
{
    int x = 0;
    if (n <= 0) return 0;
    while ((x + 1) * (x + 1) <= n) x++;
    return x;
}

/* Clipping как в user32/win32k: каждый контрол рисует только в своём
 * прямоугольнике и в клиентской области родителя (окно/layout). */
static mg_rect_t g_mw_clip;
static int g_mw_clip_on;

typedef struct mw_d_clip_save {
    mg_rect_t rect;
    int active;
} mw_d_clip_save_t;

static void mw_d_clip_bounds(const mg_canvas_t *cv,
                             int *x0, int *y0, int *x1, int *y1)
{
    int cx0 = 0, cy0 = 0;
    int cx1 = cv ? cv->width : 0;
    int cy1 = cv ? cv->height : 0;
    if (cx1 < 0) cx1 = 0;
    if (cy1 < 0) cy1 = 0;
    if (g_mw_clip_on) {
        if (g_mw_clip.x > cx0) cx0 = g_mw_clip.x;
        if (g_mw_clip.y > cy0) cy0 = g_mw_clip.y;
        if (g_mw_clip.x + g_mw_clip.w < cx1)
            cx1 = g_mw_clip.x + g_mw_clip.w;
        if (g_mw_clip.y + g_mw_clip.h < cy1)
            cy1 = g_mw_clip.y + g_mw_clip.h;
    }
    *x0 = cx0;
    *y0 = cy0;
    *x1 = cx1;
    *y1 = cy1;
}

static void mw_d_clip_enter(const mg_canvas_t *cv, const mg_rect_t *r,
                            mw_d_clip_save_t *save)
{
    int x0, y0, x1, y1;
    if (!save) return;
    save->active = g_mw_clip_on;
    save->rect = g_mw_clip;
    if (!r || r->w <= 0 || r->h <= 0) {
        g_mw_clip_on = 1;
        g_mw_clip.x = g_mw_clip.y = g_mw_clip.w = g_mw_clip.h = 0;
        return;
    }
    x0 = r->x; y0 = r->y;
    x1 = r->x + r->w; y1 = r->y + r->h;
    if (save->active) {
        if (save->rect.x > x0) x0 = save->rect.x;
        if (save->rect.y > y0) y0 = save->rect.y;
        if (save->rect.x + save->rect.w < x1)
            x1 = save->rect.x + save->rect.w;
        if (save->rect.y + save->rect.h < y1)
            y1 = save->rect.y + save->rect.h;
    }
    if (cv) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > cv->width) x1 = cv->width;
        if (y1 > cv->height) y1 = cv->height;
    }
    g_mw_clip_on = 1;
    g_mw_clip.x = x0;
    g_mw_clip.y = y0;
    g_mw_clip.w = x1 > x0 ? x1 - x0 : 0;
    g_mw_clip.h = y1 > y0 ? y1 - y0 : 0;
}

static void mw_d_clip_leave(const mw_d_clip_save_t *save)
{
    if (!save) return;
    g_mw_clip_on = save->active;
    g_mw_clip = save->rect;
}

static void mw_d_fill(mg_canvas_t *cv, int x, int y, int w, int h,
                      uint32_t argb)
{
    int cx0, cy0, cx1, cy1;
    int x0, y0, x1, y1;
    if (!cv || w <= 0 || h <= 0) return;
    mw_d_clip_bounds(cv, &cx0, &cy0, &cx1, &cy1);
    x0 = x; y0 = y; x1 = x + w; y1 = y + h;
    if (x0 < cx0) x0 = cx0;
    if (y0 < cy0) y0 = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x1 <= x0 || y1 <= y0) return;
    mg_fill_rect(cv, x0, y0, x1 - x0, y1 - y0, argb);
}

static void mw_d_bevel(mg_canvas_t *cv, int x, int y, int w, int h,
                       uint32_t face, int sunken)
{
    if (!cv || w <= 0 || h <= 0) return;
    mw_d_fill(cv, x, y, w, h, face);
    if (!sunken) {
        mw_d_fill(cv, x, y, w, 2, 0xFFFFFFFFu);
        mw_d_fill(cv, x, y, 2, h, 0xFFFFFFFFu);
        mw_d_fill(cv, x, y + h - 2, w, 2, 0xFF808080u);
        mw_d_fill(cv, x + w - 2, y, 2, h, 0xFF000000u);
    } else {
        mw_d_fill(cv, x, y, w, 2, 0xFF808080u);
        mw_d_fill(cv, x, y, 2, h, 0xFF808080u);
        mw_d_fill(cv, x, y + h - 2, w, 2, 0xFFFFFFFFu);
        mw_d_fill(cv, x + w - 2, y, 2, h, 0xFFFFFFFFu);
    }
}

static void mw_d_panel(mg_canvas_t *cv, const mg_theme_t *t,
                       const mg_rect_t *r, int sunken)
{
    if (!cv || !t || !r || r->w <= 0 || r->h <= 0) return;
    mw_d_fill(cv, r->x, r->y, r->w, r->h, t->panel_bg);
    if (t->border_w > 0) {
        mw_d_fill(cv, r->x, r->y, r->w, t->border_w,
                  sunken ? t->window_shadow : t->border_dark);
        mw_d_fill(cv, r->x, r->y, t->border_w, r->h,
                  sunken ? t->window_shadow : t->border_dark);
        mw_d_fill(cv, r->x, r->y + r->h - t->border_w, r->w,
                  t->border_w, sunken ? t->window_light : t->border_dark);
        mw_d_fill(cv, r->x + r->w - t->border_w, r->y,
                  t->border_w, r->h, sunken ? t->window_light : t->border_dark);
    }
}

static void mw_d_frame(mg_canvas_t *cv, const mg_theme_t *t,
                       int x, int y, int w, int h, int sunken)
{
    if (!cv || !t || w <= 0 || h <= 0) return;
    mw_d_fill(cv, x, y, w, 1, sunken ? t->window_shadow : t->window_light);
    mw_d_fill(cv, x, y, 1, h, sunken ? t->window_shadow : t->window_light);
    mw_d_fill(cv, x, y + h - 1, w, 1, sunken ? t->window_light : t->window_dark);
    mw_d_fill(cv, x + w - 1, y, 1, h, sunken ? t->window_light : t->window_dark);
}

static const char *mw_d_skip_cells(const char *s, int cells)
{
    const char *p = s;
    while (p && *p && cells > 0) {
        const char *start = p;
        (void)mg_utf8_next(&p);
        if (p == start) break;
        cells--;
    }
    return p;
}

static int mw_d_ttf(const mg_canvas_t *cv)
{
    return cv && cv->font && dglFontIsTrueType(cv->font);
}

static int mw_d_text_w(const mg_canvas_t *cv, const mw_context_t *ctx,
                       const char *s)
{
    int h = 0;
    if (!s) return 0;
    if (mw_d_ttf(cv))
        return dglTextWidth(cv->font, s, &h);
    return mw_utf8_cells(s) * ((ctx && ctx->cell_w > 0) ? ctx->cell_w : 12);
}

static int mw_d_fit_chars(const mg_canvas_t *cv, const char *s, int maxw)
{
    char buf[256];
    const char *p = s;
    int len = 0, n = 0, th = 0;
    if (!s || !*s || maxw <= 0) return 0;
    while (*p && len + 5 < (int)sizeof(buf)) {
        const char *st = p;
        uint32_t cp = mg_utf8_next(&p);
        int cl = (int)(p - st), k;
        if (!cp) break;
        for (k = 0; k < cl; k++) buf[len + k] = st[k];
        len += cl;
        buf[len] = '\0';
        if (dglTextWidth(cv->font, buf, &th) > maxw) break;
        n++;
    }
    return n;
}

static int mw_d_split2(const mg_canvas_t *cv, const mw_context_t *ctx,
                       const char *s, int maxw,
                       char *l1, int cap1, char *l2, int cap2)
{
    const char *p = s, *best = 0;
    int len, th;
    if (!s || !*s || cap1 <= 1) return 0;
    if (mw_d_text_w(cv, ctx, s) <= maxw) {
        len = 0;
        while (s[len] && len + 1 < cap1) { l1[len] = s[len]; len++; }
        l1[len] = '\0';
        if (l2 && cap2 > 0) l2[0] = '\0';
        return 1;
    }
    if (!mw_d_ttf(cv)) {
        len = 0;
        while (s[len] && len + 1 < cap1) { l1[len] = s[len]; len++; }
        l1[len] = '\0';
        if (l2 && cap2 > 0) l2[0] = '\0';
        return 1;
    }
    {
        char buf[256];
        const char *q = s;
        int bl = 0;
        while (*q) {
            if (*q == ' ') {
                int k;
                for (k = 0; k < bl && k + 1 < (int)sizeof(buf); k++)
                    buf[k] = s[k];
                buf[bl] = '\0';
                if (dglTextWidth(cv->font, buf, &th) <= maxw) best = q;
            }
            q++;
            bl++;
            if (bl >= (int)sizeof(buf) - 1) break;
        }
    }
    if (!best) {
        len = 0;
        while (s[len] && len + 1 < cap1) { l1[len] = s[len]; len++; }
        l1[len] = '\0';
        if (l2 && cap2 > 0) l2[0] = '\0';
        return 1;
    }
    len = (int)(best - s);
    if (len > cap1 - 1) len = cap1 - 1;
    {
        int k;
        for (k = 0; k < len; k++) l1[k] = s[k];
        l1[len] = '\0';
    }
    p = best;
    while (*p == ' ') p++;
    if (l2 && cap2 > 0) {
        int k = 0;
        while (p[k] && k + 1 < cap2) { l2[k] = p[k]; k++; }
        l2[k] = '\0';
        if (k > 0) return 2;
    }
    return 1;
}

static void mw_d_txt(mg_canvas_t *cv, const mw_context_t *ctx,
                     int x, int ycenter, const char *s,
                     uint32_t fg, uint32_t bg, int maxw)
{
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int ch = ctx->cell_h > 0 ? ctx->cell_h : 24;
    int maxc, total, y;
    int cx0, cy0, cx1, cy1;
    const char *shown = s;
    if (!cv || !s || !*s || maxw <= 0) return;
    mw_d_clip_bounds(cv, &cx0, &cy0, &cx1, &cy1);
    y = ycenter - ch / 2;
    if (y + ch <= cy0 || y >= cy1) return;
    if (x < cx0) {
        int skip = (cx0 - x + cw - 1) / cw;
        if (skip > 0) {
            shown = mw_d_skip_cells(shown, skip);
            x += skip * cw;
        }
    }
    if (!shown || !*shown || x >= cx1) return;
    if (maxw > cx1 - x) maxw = cx1 - x;
    if (maxw <= 0) return;
    if (mw_d_ttf(cv)) {
        total = mw_d_fit_chars(cv, shown, maxw);
        if (total < 1) return;
        if (total > 64) total = 64;
    } else {
        maxc = maxw / cw;
        if (maxc < 1) maxc = 1;
        if (maxc > 64) maxc = 64;
        total = mw_utf8_cells(shown);
        if (total > maxc) total = maxc;
        if (total <= 0) return;
    }
    (void)bg;
    /* Только буквы: подложка под текстом прозрачная, фон уже нарисован
     * родительским виджетом/панелью. */
    mg_draw_text(cv, x, y, shown, fg, 0u, total);
}

static void mw_d_focus(mg_canvas_t *cv, const mw_context_t *ctx,
                       const mg_rect_t *r)
{
    const mg_theme_t *t = &ctx->theme;
    int x0, y0, x1, y1;
    if (!cv || !r || r->w < 5 || r->h < 5) return;
    x0 = r->x + 2;
    y0 = r->y + 2;
    x1 = r->x + r->w - 3;
    y1 = r->y + r->h - 3;
    if (x1 <= x0 || y1 <= y0) return;
    mw_d_fill(cv, x0, y0, x1 - x0 + 1, 1, t->accent);
    mw_d_fill(cv, x0, y1, x1 - x0 + 1, 1, t->accent);
    mw_d_fill(cv, x0, y0, 1, y1 - y0 + 1, t->accent);
    mw_d_fill(cv, x1, y0, 1, y1 - y0 + 1, t->accent);
}

static void mw_d_field(mg_canvas_t *cv, const mw_context_t *ctx,
                       int x, int y, int w, int h, uint32_t inner_bg)
{
    const mg_theme_t *t = &ctx->theme;
    mw_d_frame(cv, t, x, y, w, h, 1);
    if (w > 2 && h > 2)
        mw_d_fill(cv, x + 1, y + 1, w - 2, h - 2, inner_bg);
}

static void mw_d_tri(mg_canvas_t *cv, int cx, int cy, int size, int dir,
                     uint32_t argb)
{
    int i;
    if (size < 2) size = 2;
    if (dir == 0) { /* вверх */
        for (i = 0; i < size; i++) {
            int wd = i * 2 + 1;
            mw_d_fill(cv, cx - i, cy - size / 2 + i, wd, 1, argb);
        }
    } else if (dir == 1) { /* вниз */
        for (i = 0; i < size; i++) {
            int wd = (size - i) * 2 - 1;
            mw_d_fill(cv, cx - (size - i - 1), cy - size / 2 + i, wd, 1, argb);
        }
    } else if (dir == 2) { /* влево */
        for (i = 0; i < size; i++) {
            int ht = i * 2 + 1;
            mw_d_fill(cv, cx - size / 2 + i, cy - i, 1, ht, argb);
        }
    } else { /* вправо */
        for (i = 0; i < size; i++) {
            int ht = (size - i) * 2 - 1;
            mw_d_fill(cv, cx - size / 2 + i, cy - (size - i - 1), 1, ht, argb);
        }
    }
}

static void mw_d_circle(mg_canvas_t *cv, int cx, int cy, int r, uint32_t argb)
{
    int dy;
    if (r < 1) return;
    for (dy = -r; dy <= r; dy++) {
        int rem = r * r - dy * dy;
        int half = mw_d_isqrt(rem);
        mw_d_fill(cv, cx - half, cy + dy, half * 2 + 1, 1, argb);
    }
}

static void mw_d_centered(mg_canvas_t *cv, const mw_context_t *ctx,
                          const mg_rect_t *r, const char *s,
                          int ycenter, uint32_t fg, uint32_t bg)
{
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int cells = mw_utf8_cells(s);
    int maxc = r->w / cw;
    int x, tw;
    if (!cv || !r || !s || !*s || r->w <= 0) return;
    if (mw_d_ttf(cv)) {
        int fit = mw_d_fit_chars(cv, s, r->w);
        char sub[256];
        int len = 0;
        const char *p = s;
        int i;
        for (i = 0; i < fit && *p; i++) {
            const char *st = p;
            uint32_t cp = mg_utf8_next(&p);
            int cl = (int)(p - st), k;
            if (!cp) break;
            for (k = 0; k < cl && len + 1 < (int)sizeof(sub); k++)
                sub[len++] = st[k];
        }
        if (i < 1) return;
        sub[len] = '\0';
        tw = mw_d_text_w(cv, ctx, sub);
        x = r->x + (r->w - tw) / 2;
        if (x < r->x) x = r->x;
        mw_d_txt(cv, ctx, x, ycenter, sub, fg, bg, r->w - (x - r->x));
        return;
    }
    if (maxc < 1) return;
    if (cells > maxc) cells = maxc;
    x = r->x + (r->w - cells * cw) / 2;
    if (x < r->x) x = r->x;
    mw_d_txt(cv, ctx, x, ycenter, s, fg, bg, r->w - (x - r->x));
}

static void mw_d_button_face(mg_canvas_t *cv, const mw_context_t *ctx,
                             const mg_rect_t *r, const char *label,
                             int pressed, int disabled, int focused)
{
    const mg_theme_t *t = &ctx->theme;
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int ch = ctx->cell_h > 0 ? ctx->cell_h : 24;
    int maxc = (r->w - 16) / cw;
    if (maxc < 1) maxc = 1;
    if (maxc > 64) maxc = 64;
    mw_d_bevel(cv, r->x, r->y, r->w, r->h, t->button_face, pressed ? 1 : 0);
    if (focused) mw_d_focus(cv, ctx, r);
    if (label && *label) {
        int off = pressed ? 1 : 0;
        mw_d_centered(cv, ctx, r, label, r->y + r->h / 2 + off,
                      disabled ? t->disabled_fg : t->button_fg,
                      t->button_face);
    }
    (void)ch;
}

/* --- конкретные виджеты -------------------------------------------------- */

static void draw_static(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    uint32_t bg = t->window_bg;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->window_fg;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    if (w->style == MW_STATIC_EXPLORER) {
        int i, ch = ctx->cell_h > 0 ? ctx->cell_h : 24;
        static const uint32_t grad[6] = {
            0xFFE6F2FD, 0xFFEDF6FE, 0xFFF4FAFF, 0xFFF9FCFF,
            0xFFFFFFFF, 0xFFFFFFFF
        };
        mw_d_fill(cv, x, y, wd, ht, MW_WHITE);
        {
            int band = (wd - 2) / 6;
            if (band < 1) band = 1;
            for (i = 0; i < 6; i++)
                mw_d_fill(cv, x + 1 + i * band, y + 1, band + 1, ht - 2,
                          grad[i]);
        }
        mw_d_fill(cv, x + wd - 1, y, 1, ht, t->window_light);
        if (w->image_path[0]) {
            mw_bitmap_t *bm = mw_image_ensure(w);
            if (bm) {
                mg_rect_t area;
                int dx, dy, dw, dh;
                area.x = x + 12; area.y = y + 18;
                area.w = 44; area.h = 44;
                mw_d_image_dest(bm, &area, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
                mw_d_blit(cv, bm, dx, dy, dw, dh, &w->rect);
            }
        }
        {
            int title_bottom = y + 68;
            if (w->text[0]) {
                /* Заголовок панели как в Проводнике 98: перенос по словам
                 * на две-три строки крупным шрифтом, затем полоска под ним. */
                const char *p = w->text;
                int ty = y + 64;
                int lines = 0;
                DGLFont *bf = mw_d_banner_font();
                if (bf) {
                    const int maxpx = wd - 24;
                    while (*p && lines < 3) {
                        char line[80];
                        int ln = 0, th = 0;
                        while (*p == ' ') p++;
                        for (;;) {
                            const char *word = p;
                            int wl = 0, k;
                            char cand[128];
                            int cl = 0;
                            while (*p && *p != ' ') { p++; wl++; }
                            for (k = 0; k < ln && cl + 1 < (int)sizeof(cand);
                                 k++)
                                cand[cl++] = line[k];
                            if (ln > 0 && cl + 1 < (int)sizeof(cand))
                                cand[cl++] = ' ';
                            for (k = 0; k < wl && cl + 1 < (int)sizeof(cand);
                                 k++)
                                cand[cl++] = word[k];
                            cand[cl] = '\0';
                            if (ln > 0 &&
                                dglTextWidth(bf, cand, &th) > maxpx) {
                                p = word;
                                break;
                            }
                            for (k = 0; k < cl; k++) line[k] = cand[k];
                            ln = cl;
                            line[ln] = '\0';
                            if (*p != ' ') break;
                        }
                        if (ln > 0) {
                            dglMakeCurrent(cv->ctx);
                            /* Двойной проход — имитация полужирного. */
                            dglDrawStringGL(bf, x + 12, ty, line, MW_BLACK);
                            dglDrawStringGL(bf, x + 13, ty, line, MW_BLACK);
                            ty += 24;
                            lines++;
                        }
                        if (!*p || ln == 0) break;
                    }
                } else {
                    const int max_cells = (wd - 24 + ch / 2) /
                                          (ctx->cell_w > 0 ? ctx->cell_w : 12);
                    while (*p && lines < 3) {
                        char line[80];
                        int ln = 0, cells = 0;
                        while (*p == ' ') p++;
                        for (;;) {
                            const char *word = p;
                            int wcells = 0;
                            while (*p && *p != ' ') { p++; wcells++; }
                            if (ln == 0) {
                                int k;
                                for (k = 0;
                                     k < wcells && ln + 2 < (int)sizeof(line);
                                     k++)
                                    line[ln++] = word[k];
                                cells = wcells;
                            } else if (cells + 1 + wcells <= max_cells) {
                                int k;
                                line[ln++] = ' ';
                                for (k = 0;
                                     k < wcells && ln + 2 < (int)sizeof(line);
                                     k++)
                                    line[ln++] = word[k];
                                cells += 1 + wcells;
                            } else {
                                p = word;
                                break;
                            }
                            if (*p != ' ') break;
                            if (cells + 1 + 1 > max_cells) break;
                        }
                        line[ln] = '\0';
                        mw_d_txt(cv, ctx, x + 12, ty, line, MW_BLACK,
                                 MW_WHITE, wd - 18);
                        mw_d_txt(cv, ctx, x + 13, ty, line, MW_BLACK,
                                 MW_WHITE, wd - 18);
                        ty += 20;
                        lines++;
                        if (!*p) break;
                    }
                }
                title_bottom = ty;
            }
            {
                /* Горизонтальный градиент: красный -> жёлтый -> синий. */
                int ry = title_bottom + 4, rx = x + 10, rw = wd - 20;
                for (i = 0; i < rw; i++) {
                    int t = rw > 1 ? i * 256 / (rw - 1) : 0;
                    uint32_t c;
                    if (t < 128)
                        c = mw_d_mix(0xFFFF3300u, 0xFFFFCC00u, t * 2);
                    else
                        c = mw_d_mix(0xFFFFCC00u, 0xFF0099FFu,
                                     (t - 128) * 2);
                    mw_d_fill(cv, rx + i, ry, 1, 2, c);
                }
            }
        }
        if (w->subtext[0]) {
            char line[MW_TEXT_MAX];
            int ln = 0, ly = y + ht - 84;
            const char *p = w->subtext;
            while (*p && ly < y + ht - 8) {
                if (*p == '\n' || ln >= MW_TEXT_MAX - 1) {
                    line[ln] = '\0';
                    mw_d_txt(cv, ctx, x + 12, ly + ch / 2, line,
                             MW_BLACK, MW_WHITE, wd - 20);
                    ln = 0;
                    ly += ch;
                    if (*p == '\n') p++;
                    if (!*p) break;
                } else {
                    line[ln++] = *p++;
                }
            }
            if (ln > 0) {
                line[ln] = '\0';
                mw_d_txt(cv, ctx, x + 12, ly + ch / 2, line,
                         MW_BLACK, MW_WHITE, wd - 20);
            }
        }
        return;
    }
    if (w->style == MW_STATIC_SEP) {
        if (ht >= wd) {
            int cx = x + wd / 2;
            mw_d_fill(cv, cx - 1, y + 2, 1, ht - 4, t->window_shadow);
            mw_d_fill(cv, cx, y + 2, 1, ht - 4, t->window_light);
        } else {
            int cy = y + ht / 2;
            mw_d_fill(cv, x + 2, cy - 1, wd - 4, 1, t->window_shadow);
            mw_d_fill(cv, x + 2, cy, wd - 4, 1, t->window_light);
        }
        return;
    }
    if (w->style == MW_STATIC_BANNER) {
        /* Полоса баннера рисуется владельцем меню; здесь только крупная
         * светлая буква поверх неё, без собственной подложки. */
        if (w->text[0])
            mw_d_centered(cv, ctx, &w->rect, w->text,
                          w->rect.y + w->rect.h / 2,
                          t->window_light, t->window_shadow);
        return;
    }
    if (w->style == MW_STATIC_DISPLAY) {
        mw_d_fill(cv, x, y, wd, ht, MW_BLACK);
        if (w->text[0])
            mw_d_txt(cv, ctx, x + 8, y + ht / 2, w->text,
                     MW_WHITE, MW_BLACK, wd - 16);
        return;
    }
    if (w->style == MW_STATIC_FRAME) {
        mw_d_panel(cv, t, &w->rect, 1);
    }
    if (w->style == MW_STATIC_ICON) {
        int s = 24;
        int iy = w->rect.y + (w->rect.h - s) / 2;
        if (iy < w->rect.y) iy = w->rect.y;
        if (w->value == 1) {
            mw_d_circle(cv, w->rect.x + 10, iy + 10, 9, 0xFF1E7E34u);
            mw_d_txt(cv, ctx, w->rect.x + 7, iy + 10, "v", MW_WHITE,
                     0xFF1E7E34u, 12);
        } else if (w->value == 2) {
            mw_d_circle(cv, w->rect.x + 10, iy + 10, 9, 0xFFB8860Bu);
            mw_d_txt(cv, ctx, w->rect.x + 8, iy + 10, "!", MW_WHITE,
                     0xFFB8860Bu, 12);
        } else {
            mw_d_circle(cv, w->rect.x + 10, iy + 10, 9, t->accent);
            mw_d_txt(cv, ctx, w->rect.x + 9, iy + 10, "i", MW_WHITE,
                     t->accent, 12);
        }
        if (w->text[0])
            mw_d_txt(cv, ctx, w->rect.x + 26, w->rect.y + w->rect.h / 2,
                     w->text, fg, bg, w->rect.w - 28);
        return;
    }
    if (w->text[0])
        mw_d_txt(cv, ctx, w->rect.x + 2, w->rect.y + w->rect.h / 2,
                 w->text, fg, bg, w->rect.w - 4);
}

static void draw_edit(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int ch = ctx->cell_h > 0 ? ctx->cell_h : 24;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int inner_x = x + 4;
    int inner_y = y + 2;
    int text_h = ht - 4;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    int maxw = wd - 8;
    char mask[MW_TEXT_MAX];
    const char *shown = w->text;
    (void)text_h;
    mw_d_field(cv, ctx, x, y, wd, ht, bg);
    if (w->password && w->text_len > 0) {
        int n = 0, pos = 0;
        uint32_t cp;
        while (pos < w->text_len && n < MW_TEXT_MAX - 1) {
            int step = mw_i_utf8_decode(w->text, w->text_len, pos, &cp);
            (void)cp;
            if (step < 1) step = 1;
            pos += step;
            mask[n++] = '*';
        }
        mask[n] = '\0';
        shown = mask;
    }
    mw_d_txt(cv, ctx, inner_x, y + ht / 2, shown, fg, bg, maxw);
    if (w->focused && !(w->flags & MW_F_DISABLED) && !(w->flags & MW_F_READONLY)) {
        int cells = 0, pos = 0;
        while (pos < w->cursor && pos < w->text_len) {
            int step = mw_i_utf8_decode(w->text, w->text_len, pos, 0);
            if (step < 1) step = 1;
            pos += step;
            cells++;
        }
        {
            int cx = inner_x + cells * cw;
            if (cx > x + wd - 4) cx = x + wd - 4;
            mw_d_fill(cv, cx, inner_y, 1, ht - 4, MW_BLACK);
        }
    }
    (void)ch;
}

static void draw_checkbox(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int box = 16;
    int by;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->window_fg;
    if (box > w->rect.h) box = w->rect.h;
    if (box < 8) box = 8;
    by = w->rect.y + (w->rect.h - box) / 2;
    mw_d_bevel(cv, w->rect.x, by, box, box, t->button_face, 1);
    mw_d_fill(cv, w->rect.x + 2, by + 2, box - 4, box - 4, MW_WHITE);
    if (w->checked && box >= 10) {
        /* галочка ступеньками */
        int c = t->accent;
        int ox = w->rect.x + 3, oy = by + box / 2;
        mw_d_fill(cv, ox, oy, 3, 2, c);
        mw_d_fill(cv, ox + 2, oy + 2, 3, 2, c);
        mw_d_fill(cv, ox + 4, oy + 4, 3, 2, c);
        mw_d_fill(cv, ox + 6, oy + 2, 3, 2, c);
        mw_d_fill(cv, ox + 8, oy, 3, 2, c);
    }
    if (w->text[0])
        mw_d_txt(cv, ctx, w->rect.x + box + 8, w->rect.y + w->rect.h / 2,
                 w->text, fg, t->window_bg,
                 w->rect.w - box - 10);
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_radio(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int r = 8;
    int cx = w->rect.x + 9;
    int cy = w->rect.y + w->rect.h / 2;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->window_fg;
    if (w->rect.h < 18) r = w->rect.h / 2;
    if (r < 4) r = 4;
    mw_d_circle(cv, cx, cy, r, t->window_shadow);
    mw_d_circle(cv, cx, cy, r - 2, MW_WHITE);
    if (w->checked)
        mw_d_circle(cv, cx, cy, r - 4, t->accent);
    if (w->text[0])
        mw_d_txt(cv, ctx, w->rect.x + 2 * r + 8, cy,
                 w->text, fg, t->window_bg, w->rect.w - 2 * r - 10);
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_groupbox(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int ch = ctx->cell_h > 0 ? ctx->cell_h : 24;
    int lw;
    if (wd < 2 || ht < 2) return;
    /* рамка (вдавленная) */
    mw_d_fill(cv, x, y, wd, 1, t->window_shadow);
    mw_d_fill(cv, x, y, 1, ht, t->window_shadow);
    mw_d_fill(cv, x, y + ht - 1, wd, 1, t->window_light);
    mw_d_fill(cv, x + wd - 1, y, 1, ht, t->window_light);
    if (w->text[0]) {
        lw = mw_utf8_cells(w->text) * (ctx->cell_w > 0 ? ctx->cell_w : 12) + 8;
        if (lw > wd - 8) lw = wd - 8;
        mw_d_fill(cv, x + 6, y, lw, ch, t->window_bg);
        mw_d_txt(cv, ctx, x + 10, y + ch / 2, w->text,
                 t->window_fg, t->window_bg, lw - 2);
    }
}

static void draw_listbox(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int rows, k, x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    mw_d_field(cv, ctx, x, y, wd, ht, bg);
    if (!w->items) return;
    rows = (ht - 4) / MW_ROW_H;
    if (rows < 1) rows = 1;
    for (k = 0; k < rows; k++) {
        int idx = w->top + k;
        int ry = y + 2 + k * MW_ROW_H;
        if (idx < 0 || idx >= w->count) break;
        if (idx == w->selected) {
            mw_d_fill(cv, x + 2, ry, wd - 4, MW_ROW_H, t->selection_bg);
            mw_d_txt(cv, ctx, x + 6, ry + MW_ROW_H / 2, w->items[idx].label,
                     t->selection_fg, t->selection_bg, wd - 12);
        } else {
            mw_d_txt(cv, ctx, x + 6, ry + MW_ROW_H / 2, w->items[idx].label,
                     fg, bg, wd - 12);
        }
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_combobox_base(mw_context_t *ctx, mg_canvas_t *cv,
                               mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int aw = MW_COMBO_ARROW_W;
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int ch = ctx->cell_h > 0 ? ctx->cell_h : 24;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    int field_w = wd - aw;
    if (field_w < 4) field_w = 4;
    mw_d_field(cv, ctx, x, y, field_w, ht, bg);
    {
        int text_x = x + 4;
        int address = (w->style & MW_COMBO_ADDRESS) != 0;
        if (address) {
            mw_bitmap_t *bm = mw_image_ensure(w);
            if (bm) {
                mg_rect_t ia;
                int dx, dy, dw, dh;
                ia.x = x + 4;
                ia.y = y + (ht - 16) / 2;
                ia.w = 16; ia.h = 16;
                mw_d_image_dest(bm, &ia, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
                mw_d_blit(cv, bm, dx, dy, dw, dh, &w->rect);
            }
            text_x = x + 24;
        }
        if (w->text[0])
            mw_d_txt(cv, ctx, text_x, y + ht / 2, w->text, fg, bg,
                     x + field_w - 4 - text_x);
        if (w->focused && !(w->flags & MW_F_READONLY)) {
            int pos = w->cursor, cells = 0;
            while (pos > 0) {
                uint32_t cp;
                int step;
                if (w->text_len <= 0) break;
                pos = mw_i_prev_pos(w->text, pos);
                step = mw_i_utf8_decode(w->text, w->text_len, pos, &cp);
                (void)cp; (void)step;
                cells++;
            }
            {
                int cx = text_x + cells * cw;
                if (cx > x + field_w - 4) cx = x + field_w - 4;
                mw_d_fill(cv, cx, y + 3, 1, ht - 6, MW_BLACK);
            }
        }
    }
    (void)ch;
    /* стрелка */
    mw_d_bevel(cv, x + field_w, y, aw, ht, t->button_face, 0);
    mw_d_tri(cv, x + field_w + aw / 2, y + ht / 2, 5, 1, t->button_fg);
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_combobox_drop(mw_context_t *ctx, mg_canvas_t *cv,
                               mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    mg_rect_t dr;
    int rows, k;
    mw_combo_drop_rect(w, &dr);
    mw_d_bevel(cv, dr.x, dr.y, dr.w, dr.h, t->button_face, 0);
    mw_d_fill(cv, dr.x + 2, dr.y + 2, dr.w - 4, dr.h - 4, MW_WHITE);
    rows = mw_combo_rows(w);
    for (k = 0; k < rows; k++) {
        int idx = w->top + k;
        int ry = dr.y + 2 + k * MW_ROW_H;
        if (idx < 0 || idx >= w->count) break;
        if (idx == w->selected) {
            mw_d_fill(cv, dr.x + 2, ry, dr.w - 4, MW_ROW_H, t->selection_bg);
            mw_d_txt(cv, ctx, dr.x + 6, ry + MW_ROW_H / 2,
                     w->items[idx].label, t->selection_fg, t->selection_bg,
                     dr.w - 12);
        } else {
            mw_d_txt(cv, ctx, dr.x + 6, ry + MW_ROW_H / 2,
                     w->items[idx].label, MW_BLACK, MW_WHITE, dr.w - 12);
        }
    }
}

static void draw_scrollbar(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int arrow, track_pos, track_len, thumb_pos, thumb_len;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    uint32_t face = (w->flags & MW_F_DISABLED) ? t->window_bg : t->button_face;
    mw_sb_geometry(w, &arrow, &track_pos, &track_len, &thumb_pos, &thumb_len);
    mw_d_fill(cv, x, y, wd, ht, t->window_bg);
    if (w->vertical) {
        int ax = x + (wd - arrow) / 2;
        mw_d_bevel(cv, x, y, wd, arrow, face, 0);
        mw_d_tri(cv, x + wd / 2, y + arrow / 2, 5, 0,
                 (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->button_fg);
        mw_d_bevel(cv, x, y + ht - arrow, wd, arrow, face, 0);
        mw_d_tri(cv, x + wd / 2, y + ht - arrow / 2, 5, 1,
                 (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->button_fg);
        (void)ax;
        if (track_len > 0)
            mw_d_fill(cv, x + 2, track_pos, wd - 4, track_len,
                      (w->flags & MW_F_DISABLED) ? t->window_bg : 0xFFDFDFDFu);
        if (thumb_len > 0)
            mw_d_bevel(cv, x + 1, thumb_pos, wd - 2, thumb_len, face, 0);
    } else {
        mw_d_bevel(cv, x, y, arrow, ht, face, 0);
        mw_d_tri(cv, x + arrow / 2, y + ht / 2, 5, 2,
                 (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->button_fg);
        mw_d_bevel(cv, x + wd - arrow, y, arrow, ht, face, 0);
        mw_d_tri(cv, x + wd - arrow / 2, y + ht / 2, 5, 3,
                 (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->button_fg);
        if (track_len > 0)
            mw_d_fill(cv, track_pos, y + 2, track_len, ht - 4,
                      (w->flags & MW_F_DISABLED) ? t->window_bg : 0xFFDFDFDFu);
        if (thumb_len > 0)
            mw_d_bevel(cv, thumb_pos, y + 1, thumb_len, ht - 2, face, 0);
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

#define MW_ME_MAX_CELLS 256

static void draw_multiedit(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int ch = ctx->cell_h > 0 ? ctx->cell_h : 24;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int inner_x = x + 4, inner_y = y + 2;
    int vis_cols = (wd - 8) / cw;
    int vis_rows = (ht - 4) / ch;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    const char *buf = w->buf ? w->buf : w->text;
    int len = w->text_len;
    int sel_lo = 0, sel_hi = 0, has_sel = w->sel_active;
    int r, pos = 0, line_no = 0;
    int maxlen = w->buf ? w->buf_cap : MW_TEXT_MAX;
    if (len < 0) len = 0;
    if (len > maxlen) len = maxlen;
    if (vis_cols < 1) vis_cols = 1;
    if (vis_rows < 1) vis_rows = 1;
    if (has_sel) {
        sel_lo = w->sel_anchor;
        sel_hi = w->cursor;
        if (sel_lo > sel_hi) { int tmp = sel_lo; sel_lo = sel_hi; sel_hi = tmp; }
        if (sel_lo < 0) sel_lo = 0;
        if (sel_hi > len) sel_hi = len;
        if (sel_lo >= sel_hi) has_sel = 0;
    }
    mw_d_field(cv, ctx, x, y, wd, ht, bg);
    while (line_no < w->scroll_y && pos < len) {
        if (buf[pos] == '\n') line_no++;
        pos++;
    }
    for (r = 0; r < vis_rows; r++) {
        int line_start = pos;
        int line_end = pos;
        int p, col = 0, n = 0;
        dgl_cell_t cells[MW_ME_MAX_CELLS];
        while (line_end < len && buf[line_end] != '\n') line_end++;
        p = line_start;
        while (p < line_end && col - w->scroll_x < MW_ME_MAX_CELLS) {
            uint32_t cp = 0;
            int step = mw_i_utf8_decode(buf, len, p, &cp);
            int next_col;
            int sel;
            if (step < 1) step = 1;
            next_col = col + (cp == '\t'
                ? ((col / MW_TAB_COLS + 1) * MW_TAB_COLS - col) : 1);
            sel = has_sel && p >= sel_lo && p < sel_hi;
            if (next_col > w->scroll_x) {
                int c0 = col - w->scroll_x;
                if (cp == '\t') {
                    int c1 = next_col - w->scroll_x;
                    int k;
                    if (c0 < 0) c0 = 0;
                    if (c1 > MW_ME_MAX_CELLS) c1 = MW_ME_MAX_CELLS;
                    for (k = c0; k < c1; k++) {
                        cells[k].ch = ' ';
                        cells[k].fg = sel ? MW_WHITE : fg;
                        cells[k].bg = sel ? 0xFF000080u : bg;
                        cells[k].fg_idx = 0;
                        cells[k].bg_idx = 0;
                        if (k + 1 > n) n = k + 1;
                    }
                } else if (c0 >= 0 && c0 < MW_ME_MAX_CELLS) {
                    cells[c0].ch = cp;
                    cells[c0].fg = sel ? MW_WHITE : fg;
                    cells[c0].bg = sel ? 0xFF000080u : bg;
                    cells[c0].fg_idx = 0;
                    cells[c0].bg_idx = 0;
                    if (c0 + 1 > n) n = c0 + 1;
                }
            }
            col = next_col;
            p += step;
        }
        if (n > 0)
            mg_draw_cells(cv, inner_x, inner_y + r * ch, n, 1, cells);
        pos = line_end;
        if (pos < len && buf[pos] == '\n')
            pos++;
    }
    if (w->focused && !(w->flags & MW_F_DISABLED) &&
        !(w->flags & MW_F_READONLY)) {
        int i = 0, l = 0, c = 0;
        int limit = w->cursor;
        if (limit < 0) limit = 0;
        if (limit > len) limit = len;
        while (i < limit) {
            uint32_t cp = 0;
            int step = mw_i_utf8_decode(buf, len, i, &cp);
            if (step < 1) step = 1;
            if (cp == '\n') { l++; c = 0; }
            else c += (cp == '\t'
                ? ((c / MW_TAB_COLS + 1) * MW_TAB_COLS - c) : 1);
            i += step;
        }
        if (l >= w->scroll_y && l < w->scroll_y + vis_rows &&
            c >= w->scroll_x && c < w->scroll_x + vis_cols) {
            int cx = inner_x + (c - w->scroll_x) * cw;
            int cy = inner_y + (l - w->scroll_y) * ch;
            mw_d_fill(cv, cx, cy + 2, 2, ch - 4, MW_BLACK);
        }
    }
}

static void draw_menubar(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int i, ix = x + 2;
    uint32_t face = t->window_bg;
    mw_d_fill(cv, x, y, wd, ht, face);
    mw_d_fill(cv, x, y + ht - 1, wd, 1, t->window_shadow);
    if (w->image_path[0]) {
        mw_bitmap_t *bm = mw_image_ensure(w);
        if (bm) {
            mg_rect_t ia;
            int dx, dy, dw, dh;
            ia.x = x + wd - 20;
            ia.y = y + (ht - 16) / 2;
            ia.w = 16; ia.h = 16;
            mw_d_image_dest(bm, &ia, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
            mw_d_blit(cv, bm, dx, dy, dw, dh, &w->rect);
        }
    }
    if (!w->items) return;
    for (i = 0; i < w->count; i++) {
        int iw = mw_menubar_item_w(ctx, w, i);
        if (i == w->selected) {
            mg_rect_t r;
            r.x = ix; r.y = y + 1; r.w = iw; r.h = ht - 3;
            mw_d_fill(cv, ix, y + 1, iw, ht - 3, t->selection_bg);
            mw_d_centered(cv, ctx, &r, w->items[i].label,
                          y + 1 + (ht - 3) / 2, t->selection_fg,
                          t->selection_bg);
        } else {
            mw_d_txt(cv, ctx, ix + MW_MENU_ITEM_PAD, y + ht / 2,
                     w->items[i].label,
                     (w->flags & MW_F_DISABLED) ? t->disabled_fg
                                                : t->button_fg,
                     face, iw - 2 * MW_MENU_ITEM_PAD);
        }
        ix += iw;
    }
}

static void draw_menu(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int i, ry = y + 2;
    mw_d_bevel(cv, x, y, wd, ht, t->button_face, 0);
    mw_d_fill(cv, x + 2, y + 2, wd - 4, ht - 4, t->window_bg);
    if (!w->items) return;
    for (i = 0; i < w->count; i++) {
        mw_item_t *it = &w->items[i];
        int ih = mw_menu_item_h(ctx, it);
        if (it->flags & MW_ITEM_SEPARATOR) {
            mw_d_fill(cv, x + 6, ry + 3, wd - 12, 1, t->window_shadow);
            mw_d_fill(cv, x + 6, ry + 4, wd - 12, 1, t->window_light);
        } else {
            int selected = (i == w->selected);
            int disabled = (it->flags & MW_ITEM_DISABLED) != 0;
            uint32_t fg = disabled ? t->disabled_fg :
                          (selected ? t->selection_fg : t->button_fg);
            uint32_t bg = selected ? t->selection_bg : t->window_bg;
            int tx = x + 22;
            if (selected)
                mw_d_fill(cv, x + 3, ry, wd - 6, ih, bg);
            if (it->flags & MW_ITEM_CHECKED)
                mw_d_txt(cv, ctx, x + 7, ry + ih / 2, "v", fg, bg, 10);
            mw_d_txt(cv, ctx, tx, ry + ih / 2, it->label, fg, bg,
                     x + wd - 8 - tx);
            if (it->detail[0]) {
                int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
                int dc = mw_utf8_cells(it->detail);
                int sx = x + wd - 8 - dc * cw;
                if (sx < tx) sx = tx;
                mw_d_txt(cv, ctx, sx, ry + ih / 2, it->detail, fg, bg,
                         x + wd - 8 - sx);
            }
        }
        ry += ih;
    }
}

static void draw_mdi(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int pass, i;
    mw_d_field(cv, ctx, x, y, wd, ht, 0xFF808080u);
    if (!w->items || w->count <= 0) {
        if (w->text[0])
            mw_d_txt(cv, ctx, x + 6, y + ht / 2, w->text,
                     t->disabled_fg, 0xFF808080u, wd - 12);
        return;
    }
    for (pass = 0; pass < 2; pass++) {
        for (i = 0; i < w->count; i++) {
            mw_item_t *it = &w->items[i];
            int cx, cy, cw, ch, active;
            if (it->flags & MW_ITEM_HIDDEN) continue;
            active = (i == w->selected);
            if ((pass == 0 && active) || (pass == 1 && !active)) continue;
            if (it->w < 60 || it->h < MW_MDI_TITLE_H + 4) continue;
            cx = x + it->x;
            cy = y + it->y;
            cw = it->w;
            ch = it->h;
            mw_d_frame(cv, t, cx, cy, cw, ch, 0);
            mw_d_fill(cv, cx + 1, cy + 1, cw - 2, MW_MDI_TITLE_H - 1,
                      active ? t->selection_bg : t->window_shadow);
            mw_d_txt(cv, ctx, cx + 5, cy + MW_MDI_TITLE_H / 2, it->label,
                     active ? t->selection_fg : t->window_fg, 
                     active ? t->selection_bg : t->window_shadow,
                     cw - MW_MDI_CLOSE_W - 8);
            /* кнопка закрытия */
            {
                int bx = cx + cw - MW_MDI_CLOSE_W;
                int by = cy + 3;
                int bs = MW_MDI_CLOSE_W - 6;
                int k;
                mw_d_bevel(cv, bx, by, bs, bs, t->button_face, 0);
                for (k = 2; k < bs - 2; k++) {
                    mw_d_fill(cv, bx + k, by + k, 1, 1, MW_BLACK);
                    mw_d_fill(cv, bx + bs - 1 - k, by + k, 1, 1, MW_BLACK);
                }
            }
            /* содержимое */
            mw_d_field(cv, ctx, cx + 1, cy + MW_MDI_TITLE_H, cw - 2,
                       ch - MW_MDI_TITLE_H - 1, MW_WHITE);
            if (it->detail[0])
                mw_d_txt(cv, ctx, cx + 6, cy + MW_MDI_TITLE_H + 4 + ctx->cell_h / 2,
                         it->detail, MW_BLACK, MW_WHITE, cw - 12);
        }
    }
}

static void draw_progress(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int range = w->maxv - w->minv;
    int permille = 0;
    if (range > 0)
        permille = (mw_i_clamp(w->value, w->minv, w->maxv) - w->minv) * 1000 / range;
    if (w->vertical) {
        int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
        mw_d_bevel(cv, x, y, wd, ht, t->button_face, 1);
        if (wd > 4 && ht > 4) {
            int fill_h = (ht - 4) * permille / 1000;
            mw_d_fill(cv, x + 2, y + ht - 2 - fill_h, wd - 4, fill_h, t->accent);
        }
    } else {
        int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
        mw_d_bevel(cv, x, y, wd, ht, t->button_face, 1);
        if (wd > 4 && ht > 4) {
            int fill_w = (wd - 4) * permille / 1000;
            mw_d_fill(cv, x + 2, y + 2, fill_w, ht - 4, t->accent);
        }
    }
}

static void draw_trackbar(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int tx, ty, tw, th;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    uint32_t face = (w->flags & MW_F_DISABLED) ? t->window_bg : t->button_face;
    mw_track_thumb_rect(w, &tx, &ty, &tw, &th);
    if (w->vertical) {
        int gx = x + wd / 2 - 2;
        mw_d_fill(cv, gx, y + 4, 4, ht - 8, t->window_shadow);
        mw_d_fill(cv, gx + 3, y + 4, 1, ht - 8, t->window_light);
    } else {
        int gy = y + ht / 2 - 2;
        mw_d_fill(cv, x + 4, gy, wd - 8, 4, t->window_shadow);
        mw_d_fill(cv, x + 4, gy + 3, wd - 8, 1, t->window_light);
    }
    mw_d_bevel(cv, tx, ty, tw, th, face, 0);
    if (w->focused) {
        mg_rect_t fr;
        fr.x = tx - 2; fr.y = ty - 2; fr.w = tw + 4; fr.h = th + 4;
        mw_d_focus(cv, ctx, &fr);
    }
}

static int mw_d_tree_children(const mw_widget_t *w, int idx)
{
    if (!w->items || idx < 0 || idx + 1 >= w->count) return 0;
    return w->items[idx + 1].level > w->items[idx].level;
}

static void draw_treeview(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int vis[MW_MAX_WIDGETS];
    int n, k, rows;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    mw_d_field(cv, ctx, x, y, wd, ht, bg);
    if (!w->items) return;
    n = mw_tree_visible(w, vis, MW_MAX_WIDGETS);
    rows = (ht - 4) / MW_ROW_H;
    if (rows < 1) rows = 1;
    for (k = 0; k < rows; k++) {
        int pos = w->top + k;
        int idx, ry, lx, ex;
        mw_item_t *it;
        if (pos < 0 || pos >= n) break;
        idx = vis[pos];
        it = &w->items[idx];
        ry = y + 2 + k * MW_ROW_H;
        lx = x + 4 + it->level * 12;
        if (idx == w->selected) {
            mw_d_fill(cv, x + 2, ry, wd - 4, MW_ROW_H, t->selection_bg);
        }
        /* раскрывающий квадрат */
        if (mw_d_tree_children(w, idx)) {
            ex = lx;
            mw_d_fill(cv, ex, ry + 5, 9, 9, MW_WHITE);
            mw_d_frame(cv, t, ex, ry + 5, 9, 9, 0);
            mw_d_fill(cv, ex + 2, ry + 9, 5, 1, MW_BLACK);
            if (!it->expanded)
                mw_d_fill(cv, ex + 4, ry + 7, 1, 5, MW_BLACK);
            lx += 13;
        } else {
            lx += 13;
        }
        mw_d_txt(cv, ctx, lx, ry + MW_ROW_H / 2, it->label,
                 idx == w->selected ? t->selection_fg : fg,
                 idx == w->selected ? t->selection_bg : bg,
                 x + wd - lx - 4);
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_listview(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int rows, k, col1;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    mw_d_field(cv, ctx, x, y, wd, ht, bg);
    if (!w->items) return;
    col1 = wd * 3 / 5;
    rows = (ht - 4) / MW_ROW_H;
    if (rows < 1) rows = 1;
    mw_d_fill(cv, x + 2 + col1, y + 2, 1, ht - 4, t->window_shadow);
    for (k = 0; k < rows; k++) {
        int idx = w->top + k;
        int ry = y + 2 + k * MW_ROW_H;
        uint32_t rfg = fg, rbg = bg;
        if (idx < 0 || idx >= w->count) break;
        if (idx == w->selected) {
            mw_d_fill(cv, x + 2, ry, wd - 4, MW_ROW_H, t->selection_bg);
            rfg = t->selection_fg;
            rbg = t->selection_bg;
        }
        mw_d_txt(cv, ctx, x + 6, ry + MW_ROW_H / 2, w->items[idx].label,
                 rfg, rbg, col1 - 10);
        if (w->items[idx].detail[0])
            mw_d_txt(cv, ctx, x + col1 + 6, ry + MW_ROW_H / 2,
                     w->items[idx].detail, rfg, rbg, wd - col1 - 12);
        if (k + 1 < rows)
            mw_d_fill(cv, x + 2, ry + MW_ROW_H - 1, wd - 4, 1, 0xFFE8E8E8u);
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_tabcontrol(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int i, cur = x + 2;
    if (ht < 4) return;
    mw_d_fill(cv, x, y, wd, ht, t->window_bg);
    /* нижняя линия */
    mw_d_fill(cv, x, y + ht - 1, wd, 1, t->window_shadow);
    if (!w->items) return;
    for (i = 0; i < w->count; i++) {
        int tw = mw_tab_width(ctx, w, i);
        int sel = (i == w->selected);
        int th = sel ? ht : ht - 3;
        int ty = y + (sel ? 0 : 3);
        if (cur + tw > x + wd) tw = x + wd - cur;
        if (tw < 8) break;
        mw_d_bevel(cv, cur, ty, tw, th, t->button_face, 0);
        if (sel) {
            mw_d_fill(cv, cur + 2, y + th - 2, tw - 4, 2, t->window_bg);
            mw_d_fill(cv, cur, y + ht - 1, tw, 1, t->window_bg);
        }
        mw_d_txt(cv, ctx, cur + 8, ty + th / 2, w->items[i].label,
                 (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->button_fg,
                 t->button_face, tw - 12);
        if (sel && w->focused) {
            mg_rect_t fr;
            fr.x = cur + 2; fr.y = ty + 2; fr.w = tw - 4; fr.h = th - 5;
            mw_d_focus(cv, ctx, &fr);
        }
        cur += tw;
    }
}

static void draw_statusbar(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int i, cur, parts, fixed = 0, used = 0;
    mw_d_fill(cv, x, y, wd, ht, t->button_face);
    mw_d_fill(cv, x, y, wd, 1, t->window_light);
    mw_d_fill(cv, x, y + ht - 1, wd, 1, t->window_shadow);
    parts = (w->items && w->count > 0) ? w->count : 0;
    if (parts == 0) {
        if (w->text[0])
            mw_d_txt(cv, ctx, x + 6, y + ht / 2, w->text,
                     t->window_fg, t->button_face, wd - 12);
        return;
    }
    for (i = 0; i < parts && i < MW_MAX_PARTS; i++) {
        if (w->part_w[i] > 0) fixed += w->part_w[i];
    }
    cur = x + 2;
    used = 0;
    for (i = 0; i < parts && i < MW_MAX_PARTS; i++) {
        int pw;
        if (w->part_w[i] > 0)
            pw = w->part_w[i];
        else {
            int flex_parts = 0, j;
            for (j = i; j < parts && j < MW_MAX_PARTS; j++)
                if (w->part_w[j] <= 0) flex_parts++;
            /* Гибкие части делят остаток после всех фиксированных. */
            pw = flex_parts > 0 ? (wd - 4 - fixed) / flex_parts : 0;
            if (pw < 20) pw = 20;
        }
        if (cur + pw > x + wd - 2) pw = x + wd - 2 - cur;
        if (pw <= 0) break;
        mw_d_fill(cv, cur, y + 3, pw - 2, ht - 6, t->button_face);
        mw_d_fill(cv, cur, y + 3, pw - 2, 1, t->window_shadow);
        mw_d_fill(cv, cur, y + 3, 1, ht - 6, t->window_shadow);
        mw_d_fill(cv, cur, y + ht - 4, pw - 2, 1, t->window_light);
        mw_d_fill(cv, cur + pw - 3, y + 3, 1, ht - 6, t->window_light);
        {
            int tx = cur + 5;
            if (i == parts - 1 && w->image_path[0]) {
                mw_bitmap_t *bm = mw_image_ensure(w);
                if (bm) {
                    mg_rect_t ia;
                    int dx, dy, dw, dh;
                    ia.x = cur + 4;
                    ia.y = y + (ht - 16) / 2;
                    ia.w = 16; ia.h = 16;
                    mw_d_image_dest(bm, &ia, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
                    mw_d_blit(cv, bm, dx, dy, dw, dh, &w->rect);
                    tx = cur + 24;
                }
            }
            mw_d_txt(cv, ctx, tx, y + ht / 2, w->items[i].label,
                     t->window_fg, t->button_face, cur + pw - 5 - tx);
        }
        cur += pw;
        used += (w->part_w[i] > 0 ? w->part_w[i] : pw);
    }
    /* ручка изменения размера */
    {
        int gx = x + wd - 12, gy = y + ht - 12;
        int k;
        for (k = 0; k < 4; k++) {
            mw_d_fill(cv, gx + 8 - k * 2, gy + 2 + k * 2, 1, 1, t->window_shadow);
            mw_d_fill(cv, gx + 2 + k * 2, gy + 8 - k * 2, 1, 1, t->window_light);
        }
    }
}

static void draw_toolbar(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int cur = x + 2, i;
    mw_d_fill(cv, x, y, wd, ht, t->button_face);
    mw_d_fill(cv, x, y, wd, 1, t->window_light);
    mw_d_fill(cv, x, y + ht - 1, wd, 1, t->window_shadow);
    if (!w->items) return;
    for (i = 0; i < w->count; i++) {
        mw_item_t *it = &w->items[i];
        int iw = mw_toolbar_item_w(ctx, it);
        int bh = ht - 6;
        if (cur + iw > x + wd - 2) break;
        if (mw_toolbar_is_sep(it)) {
            mw_d_fill(cv, cur + 3, y + 5, 1, ht - 10, t->window_shadow);
            mw_d_fill(cv, cur + 4, y + 5, 1, ht - 10, t->window_light);
            cur += iw + 2;
            continue;
        }
        if (bh < 8) bh = ht - 2;
        {
            int pressed = (w->pressed && w->drag_active && w->selected == i);
            mg_rect_t br;
            br.x = cur; br.y = y + 3; br.w = iw; br.h = bh;
            mw_d_button_face(cv, ctx, &br, it->label, pressed,
                             (w->flags & MW_F_DISABLED) != 0, 0);
        }
        cur += iw + 2;
    }
}

static void draw_datepicker(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int spin_x = x + wd - MW_DP_SPIN_W;
    int field_w = wd - MW_DP_SPIN_W;
    char buf[16];
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    int iy = y + ht / 2;
    if (field_w < 8) field_w = 8;
    mw_d_field(cv, ctx, x, y, field_w, ht, bg);
    mw_i_format_date(w, buf, sizeof(buf));
    mw_d_txt(cv, ctx, x + 4, iy, buf, fg, bg, field_w - 8);
    if (w->focused && !(w->flags & MW_F_DISABLED)) {
        int start[3] = {0, 3, 6};
        int lens[3] = {2, 2, 4};
        int seg = mw_i_clamp(w->sel_part, 0, 2);
        int sx = x + 4 + start[seg] * cw;
        int sw = lens[seg] * cw;
        if (sx + sw > x + field_w - 3) sw = x + field_w - 3 - sx;
        if (sw > 0) {
            mw_d_fill(cv, sx, y + 2, sw, ht - 4, t->selection_bg);
            mw_d_txt(cv, ctx, sx, iy, buf + start[seg],
                     t->selection_fg, t->selection_bg, sw);
        }
    }
    /* спиннер вправо */
    {
        int half = ht / 2;
        mw_d_bevel(cv, spin_x, y, MW_DP_SPIN_W, half, t->button_face, 0);
        mw_d_tri(cv, spin_x + MW_DP_SPIN_W / 2, y + half / 2, 4, 0,
                 (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->button_fg);
        mw_d_bevel(cv, spin_x, y + half, MW_DP_SPIN_W, ht - half,
                   t->button_face, 0);
        mw_d_tri(cv, spin_x + MW_DP_SPIN_W / 2, y + half + (ht - half) / 2,
                 4, 1, (w->flags & MW_F_DISABLED) ? t->disabled_fg :
                 t->button_fg);
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static const char *const mw_month_names[12] = {
    "January", "February", "March", "April", "May", "June",
    "July", "August", "September", "October", "November", "December"
};

static const char *const mw_weekday_names[7] = {
    "Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"
};

static void draw_monthcal(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int hdr_h, wd_h, row_h, col_w;
    int i, col, row, off, dom, days;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    char title[32];
    int pos = 0, m;
    mw_d_field(cv, ctx, x, y, wd, ht, bg);
    mw_cal_geom(w, &hdr_h, &wd_h, &row_h, &col_w);
    /* заголовок: месяц год */
    m = mw_i_clamp(w->month, 1, 12);
    {
        const char *s = mw_month_names[m - 1];
        while (*s && pos < 30) title[pos++] = *s++;
        title[pos++] = ' ';
        mw_i_fmt_int(title + pos, 12, w->year);
        title[31] = '\0';
    }
    {
        mg_rect_t hr;
        hr.x = x + 22; hr.y = y + 2; hr.w = wd - 44; hr.h = hdr_h - 2;
        mw_d_centered(cv, ctx, &hr, title, y + hdr_h / 2,
                      (w->flags & MW_F_DISABLED) ? t->disabled_fg :
                      t->selection_bg, bg);
    }
    /* стрелки переключения месяца */
    mw_d_tri(cv, x + 12, y + hdr_h / 2, 5, 2, t->button_fg);
    mw_d_tri(cv, x + wd - 12, y + hdr_h / 2, 5, 3, t->button_fg);
    /* дни недели */
    for (i = 0; i < 7; i++) {
        mg_rect_t cr;
        cr.x = x + i * col_w;
        cr.y = y + hdr_h;
        cr.w = col_w;
        cr.h = wd_h;
        mw_d_centered(cv, ctx, &cr, mw_weekday_names[i],
                      y + hdr_h + wd_h / 2,
                      (i >= 5) ? 0xFF800000u : t->window_fg, bg);
    }
    off = mw_date_weekday(w->year, m, 1);
    days = mw_date_days_in_month(w->year, m);
    for (row = 0; row < 6; row++) {
        for (col = 0; col < 7; col++) {
            char num[8];
            mg_rect_t cr;
            int cx, cy;
            dom = row * 7 + col - off + 1;
            if (dom < 1 || dom > days) continue;
            cx = x + col * col_w;
            cy = y + hdr_h + wd_h + row * row_h;
            cr.x = cx; cr.y = cy; cr.w = col_w; cr.h = row_h;
            if (dom == w->day && !(w->flags & MW_F_DISABLED)) {
                mw_d_fill(cv, cx + 1, cy, col_w - 2, row_h, t->selection_bg);
                mw_i_fmt_int(num, sizeof(num), dom);
                mw_d_centered(cv, ctx, &cr, num, cy + row_h / 2,
                              t->selection_fg, t->selection_bg);
            } else {
                mw_d_fill(cv, cx + 1, cy, col_w - 2, row_h, bg);
                mw_i_fmt_int(num, sizeof(num), dom);
                mw_d_centered(cv, ctx, &cr, num, cy + row_h / 2, fg, bg);
            }
        }
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_hotkey(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    char buf[64];
    mw_d_field(cv, ctx, w->rect.x, w->rect.y, w->rect.w, w->rect.h, bg);
    mw_hotkey_format(w->mods, w->key, buf, sizeof(buf));
    if (buf[0]) {
        mw_d_txt(cv, ctx, w->rect.x + 5, w->rect.y + w->rect.h / 2,
                 buf, fg, bg, w->rect.w - 10);
    } else {
        const char *ph = w->focused ? "Press..." : "(not set)";
        mw_d_txt(cv, ctx, w->rect.x + 5, w->rect.y + w->rect.h / 2,
                 ph, t->disabled_fg, bg, w->rect.w - 10);
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_updown(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int half = ht / 2;
    uint32_t face = (w->flags & MW_F_DISABLED) ? t->window_bg : t->button_face;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : t->button_fg;
    mw_d_bevel(cv, x, y, wd, half, face, 0);
    mw_d_tri(cv, x + wd / 2, y + half / 2, 4, 0, fg);
    mw_d_bevel(cv, x, y + half, wd, ht - half, face, 0);
    mw_d_tri(cv, x + wd / 2, y + half + (ht - half) / 2, 4, 1, fg);
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_header(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int i;
    mw_d_fill(cv, w->rect.x, w->rect.y, w->rect.w, w->rect.h,
              t->button_face);
    if (!w->items || w->count <= 0) {
        if (w->text[0])
            mw_d_txt(cv, ctx, w->rect.x + 4, w->rect.y + w->rect.h / 2,
                     w->text, t->window_fg, t->button_face, w->rect.w - 8);
        return;
    }
    for (i = 0; i < w->count; i++) {
        int cx, cw;
        int sel = (i == w->selected);
        mw_header_col(w, i, &cx, &cw);
        if (cw < 2) continue;
        mw_d_bevel(cv, cx, w->rect.y, cw, w->rect.h, t->button_face,
                   sel ? 1 : 0);
        mw_d_txt(cv, ctx, cx + 5, w->rect.y + w->rect.h / 2,
                 w->items[i].label, t->button_fg, t->button_face,
                 cw - (sel ? 22 : 10));
        if (sel) {
            int ax = cx + cw - 12;
            int ay = w->rect.y + w->rect.h / 2;
            mw_d_tri(cv, ax, ay, 4, w->sort_dir ? 1 : 0, t->accent);
        }
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_rebar(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int i;
    mw_d_fill(cv, w->rect.x, w->rect.y, w->rect.w, w->rect.h,
              t->button_face);
    mw_d_fill(cv, w->rect.x, w->rect.y, w->rect.w, 1, t->window_light);
    mw_d_fill(cv, w->rect.x, w->rect.y + w->rect.h - 1, w->rect.w, 1,
              t->window_shadow);
    if (!w->items) return;
    for (i = 0; i < w->count; i++) {
        int bx = mw_rebar_band_x(w, i);
        int bw = mw_rebar_band_w(&w->items[i]);
        int sel = (i == w->selected);
        int dragging = (w->drag_active && w->drag_index == i);
        if (bx + bw > w->rect.x + w->rect.w - 2) bw = w->rect.x + w->rect.w - 2 - bx;
        if (bw < 8) break;
        if (dragging)
            mw_d_bevel(cv, bx, w->rect.y + 2, bw, w->rect.h - 4,
                       t->button_face, 1);
        else if (sel)
            mw_d_bevel(cv, bx, w->rect.y + 2, bw, w->rect.h - 4,
                       t->button_face, 1);
        /* ручка-гриппер */
        mw_d_fill(cv, bx + 2, w->rect.y + 6, 2, w->rect.h - 12,
                  t->window_shadow);
        mw_d_fill(cv, bx + 5, w->rect.y + 6, 2, w->rect.h - 12,
                  t->window_light);
        mw_d_txt(cv, ctx, bx + 10, w->rect.y + w->rect.h / 2,
                 w->items[i].label, sel ? t->accent : t->button_fg,
                 t->button_face, bw - 14);
        if (i + 1 < w->count)
            mw_d_fill(cv, bx + bw - 1, w->rect.y + 3, 1, w->rect.h - 6,
                      t->window_shadow);
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_pager(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int aw = 20;
    int maxp = w->count > 0 ? w->count - 1 : 0;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    mw_d_field(cv, ctx, x, y, wd, ht, bg);
    /* стрелки */
    mw_d_bevel(cv, x, y, aw, ht, t->button_face, 0);
    mw_d_tri(cv, x + aw / 2, y + ht / 2, 4, 2,
             (w->value <= 0 || (w->flags & MW_F_DISABLED)) ?
             t->disabled_fg : t->button_fg);
    mw_d_bevel(cv, x + wd - aw, y, aw, ht, t->button_face, 0);
    mw_d_tri(cv, x + wd - aw / 2, y + ht / 2, 4, 3,
             (w->value >= maxp || (w->flags & MW_F_DISABLED)) ?
             t->disabled_fg : t->button_fg);
    if (w->items && w->count > 0) {
        int p = mw_i_clamp(w->value, 0, w->count - 1);
        mw_d_txt(cv, ctx, x + aw + 6, y + ht / 2, w->items[p].label,
                 (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK,
                 bg, wd - 2 * aw - 12);
    } else if (w->text[0]) {
        mw_d_txt(cv, ctx, x + aw + 6, y + ht / 2, w->text, MW_BLACK,
                 bg, wd - 2 * aw - 12);
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_animation(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int ix = x + 4, iy = y + 4, iw = wd - 8, ih = ht - 8;
    int f = mw_i_clamp(w->frame, 0, 7);
    static const int bounce[8] = { 0, -2, -4, -5, -4, -2, 0, 2 };
    int r = 5, cx, cy;
    mw_d_field(cv, ctx, x, y, wd, ht, MW_WHITE);
    if (iw < 16) iw = 16;
    if (ih < 16) ih = 16;
    cx = ix + 8 + f * (iw - 16 - 2 * r - 4) / 7 + r;
    if (cx > ix + iw - r - 2) cx = ix + iw - r - 2;
    if (cx < ix + r + 2) cx = ix + r + 2;
    cy = iy + ih / 2 + bounce[f];
    if (cy < iy + r + 2) cy = iy + r + 2;
    if (cy > iy + ih - r - 2) cy = iy + ih - r - 2;
    /* дорожка */
    mw_d_fill(cv, ix + 4, iy + ih / 2 + r + 2, iw - 8, 1, 0xFFC0C0C0u);
    mw_d_circle(cv, cx, cy, r, t->accent);
    mw_d_circle(cv, cx - 2, cy - 2, 2, 0xFF8080FFu);
    /* индикатор play/pause в левом верхнем углу */
    if (w->playing) {
        mw_d_fill(cv, ix + 3, iy + 3, 2, 8, t->selection_bg);
        mw_d_fill(cv, ix + 7, iy + 3, 2, 8, t->selection_bg);
    } else {
        mw_d_tri(cv, ix + 6, iy + 7, 4, 3, t->selection_bg);
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

static void draw_ipaddress(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int i;
    int bw = mw_ip_box_w(ctx, w);
    int ht = w->rect.h;
    int y = w->rect.y;
    uint32_t bg = (w->flags & MW_F_DISABLED) ? t->window_bg : MW_WHITE;
    uint32_t fg = (w->flags & MW_F_DISABLED) ? t->disabled_fg : MW_BLACK;
    for (i = 0; i < 4; i++) {
        int bx = mw_ip_box_x(ctx, w, i);
        char num[8];
        int active = (w->focused && w->sel_part == i &&
                      !(w->flags & MW_F_DISABLED));
        uint32_t cbg = active ? t->selection_bg : bg;
        uint32_t cfg = active ? t->selection_fg : fg;
        mw_d_field(cv, ctx, bx, y, bw, ht, cbg);
        mw_i_fmt_int(num, sizeof(num), w->ip[i]);
        mw_d_centered(cv, ctx, &(mg_rect_t){ bx, y, bw, ht }, num,
                      y + ht / 2, cfg, cbg);
        if (i < 3) {
            int gx = bx + bw + ctx->cell_w / 2 - (ctx->cell_w > 0 ? 2 : 0);
            mw_d_txt(cv, ctx, gx, y + ht / 2, ".", fg, t->window_bg, 12);
        }
    }
    if (w->focused) mw_d_focus(cv, ctx, &w->rect);
}

/* --- изображения, окно и контейнеры -------------------------------------- */

static void mw_d_image_dest(const mw_bitmap_t *bm, const mg_rect_t *area,
                            int mode, int *dx, int *dy, int *dw, int *dh)
{
    int bw = bm->w > 0 ? bm->w : 1;
    int bh = bm->h > 0 ? bm->h : 1;
    int aw = area->w > 0 ? area->w : 1;
    int ah = area->h > 0 ? area->h : 1;
    if (mode == MW_IMAGE_STRETCH) {
        *dx = area->x;
        *dy = area->y;
        *dw = aw;
        *dh = ah;
        return;
    }
    if (mode == MW_IMAGE_CENTER) {
        *dw = bw;
        *dh = bh;
        *dx = area->x + (aw - bw) / 2;
        *dy = area->y + (ah - bh) / 2;
        return;
    }
    if ((int64_t)bw * ah <= (int64_t)bh * aw) {
        *dh = ah;
        *dw = (int)((int64_t)bw * ah / bh);
        if (*dw < 1) *dw = 1;
    } else {
        *dw = aw;
        *dh = (int)((int64_t)bh * aw / bw);
        if (*dh < 1) *dh = 1;
    }
    *dx = area->x + (aw - *dw) / 2;
    *dy = area->y + (ah - *dh) / 2;
}

static void mw_d_blend_pixel(mg_canvas_t *cv, int x, int y, uint32_t px)
{
    uint32_t a, sr, sg, sb, old, dr, dg, db, nr, ng, nb;
    uint8_t *row;
    uint32_t *p;
    int cx0, cy0, cx1, cy1;
    if (!cv || !cv->pixels || cv->pitch < 4u)
        return;
    mw_d_clip_bounds(cv, &cx0, &cy0, &cx1, &cy1);
    if (x < cx0 || y < cy0 || x >= cx1 || y >= cy1)
        return;
    a = px >> 24;
    if (a == 0u)
        return;
    row = (uint8_t *)cv->pixels + (uint64_t)(unsigned)y * cv->pitch;
    p = (uint32_t *)row + (unsigned)x;
    sr = (px >> 16) & 255u;
    sg = (px >> 8) & 255u;
    sb = px & 255u;
    if (a >= 255u) {
        nr = sr; ng = sg; nb = sb;
    } else {
        old = *p;
        if (cv->format == DELTA_FMT_XBGR8888_LE) {
            db = old & 255u;
            dg = (old >> 8) & 255u;
            dr = (old >> 16) & 255u;
        } else {
            dr = (old >> 16) & 255u;
            dg = (old >> 8) & 255u;
            db = old & 255u;
        }
        nr = (sr * a + dr * (255u - a)) / 255u;
        ng = (sg * a + dg * (255u - a)) / 255u;
        nb = (sb * a + db * (255u - a)) / 255u;
    }
    *p = mg_pack_rgb(cv->format, (nr << 16) | (ng << 8) | nb);
}

static void mw_d_blit(mg_canvas_t *cv, const mw_bitmap_t *bm,
                      int dx, int dy, int dw, int dh, const mg_rect_t *clip)
{
    int x0 = dx, y0 = dy, x1 = dx + dw, y1 = dy + dh;
    int x, y;
    int cx0, cy0, cx1, cy1;
    if (!bm || !bm->pixels || bm->w <= 0 || bm->h <= 0 || dw <= 0 || dh <= 0)
        return;
    if (clip) {
        if (x0 < clip->x) x0 = clip->x;
        if (y0 < clip->y) y0 = clip->y;
        if (x1 > clip->x + clip->w) x1 = clip->x + clip->w;
        if (y1 > clip->y + clip->h) y1 = clip->y + clip->h;
    }
    mw_d_clip_bounds(cv, &cx0, &cy0, &cx1, &cy1);
    if (x0 < cx0) x0 = cx0;
    if (y0 < cy0) y0 = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x1 <= x0 || y1 <= y0) return;
    for (y = y0; y < y1; y++) {
        int sy = (int)((int64_t)(y - dy) * bm->h / dh);
        if (sy < 0) sy = 0;
        if (sy >= bm->h) sy = bm->h - 1;
        for (x = x0; x < x1; x++) {
            int sx = (int)((int64_t)(x - dx) * bm->w / dw);
            uint32_t px;
            if (sx < 0) sx = 0;
            if (sx >= bm->w) sx = bm->w - 1;
            px = bm->pixels[sy * bm->w + sx];
            if ((px >> 24) == 0u)
                continue;
            mw_d_blend_pixel(cv, x, y, px);
        }
    }
}

static void mw_d_image_placeholder(mg_canvas_t *cv, const mw_context_t *ctx,
                                   const mg_rect_t *r, int with_text)
{
    int x = r->x, y = r->y, wd = r->w, ht = r->h;
    int k;
    if (wd <= 2 || ht <= 2) return;
    mw_d_field(cv, ctx, x, y, wd, ht, 0xFFDFDFDFu);
    for (k = 0; k < 8; k++) {
        int cx = x + wd / 2 - 4 + k;
        int cy = y + ht / 2 - 4 + k;
        mw_d_fill(cv, cx, cy, 1, 1, ctx->theme.window_shadow);
        mw_d_fill(cv, x + wd / 2 + 4 - k, cy, 1, 1,
                  ctx->theme.window_shadow);
    }
    if (with_text && wd >= 96) {
        mw_d_centered(cv, ctx, r, "No image", y + ht - 14,
                      ctx->theme.disabled_fg, 0xFFDFDFDFu);
    }
}

static void draw_image(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    mw_bitmap_t *bm = mw_image_ensure(w);
    mg_rect_t area = w->rect;
    int dx, dy, dw, dh, mode;
    if (!bm) {
        mw_d_image_placeholder(cv, ctx, &area, 1);
        return;
    }
    mode = w->style;
    if (mode != MW_IMAGE_CENTER && mode != MW_IMAGE_FIT &&
        mode != MW_IMAGE_STRETCH)
        mode = MW_IMAGE_FIT;
    mw_d_image_dest(bm, &area, mode, &dx, &dy, &dw, &dh);
    mw_d_blit(cv, bm, dx, dy, dw, dh, &area);
}

static void draw_image_button(mw_context_t *ctx, mg_canvas_t *cv,
                              mw_widget_t *w, int with_text)
{
    const mg_theme_t *t = &ctx->theme;
    mw_bitmap_t *bm = mw_image_ensure(w);
    int disabled = (w->flags & MW_F_DISABLED) != 0;
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    const char *label = (with_text && w->text[0]) ? w->text : 0;
    int menu_style = (w->style & MW_BUTTON_MENU) != 0;
    int grid_style = (w->style & MW_BUTTON_GRID) != 0;
    int toolbar_style = (w->style & MW_BUTTON_TOOLBAR) != 0;
    int submenu = menu_style && (w->style & MW_BUTTON_SUBMENU) != 0;
    int selected = menu_style ? (w->pressed || w->focused || w->hover)
                              : (grid_style && (w->pressed || w->focused));
    uint32_t face = menu_style ? (selected ? t->selection_bg : t->window_bg)
                               : t->button_face;
    uint32_t fg = disabled ? t->disabled_fg :
                  ((menu_style && selected) ? t->selection_fg : t->button_fg);

    if (toolbar_style) {
        int hot = w->pressed || w->hover || w->focused;
        int isz = w->rect.h >= 50 ? 28 : 16;
        int has_label = (label != 0);
        mg_rect_t ia, lr;
        int dx, dy, dw, dh;
        mw_d_fill(cv, w->rect.x, w->rect.y, w->rect.w, w->rect.h,
                  t->button_face);
        if (w->pressed)
            mw_d_bevel(cv, w->rect.x, w->rect.y, w->rect.w, w->rect.h,
                       t->button_face, 1);
        else if (hot)
            mw_d_bevel(cv, w->rect.x, w->rect.y, w->rect.w, w->rect.h,
                       t->button_face, 0);
        if (isz > w->rect.w - 8) isz = w->rect.w - 8;
        if (isz < 10) isz = 10;
        ia.x = w->rect.x + (w->rect.w - isz) / 2;
        ia.y = w->rect.y + (has_label ? 2 : (w->rect.h - isz) / 2);
        ia.w = isz; ia.h = isz;
        if (bm) {
            mw_d_image_dest(bm, &ia, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
            mw_d_blit(cv, bm, dx, dy, dw, dh, &w->rect);
        } else {
            mw_d_image_placeholder(cv, ctx, &ia, 0);
        }
        if (label) {
            int lh = w->rect.h - (isz + 2) - 1;
            if (lh < 10) lh = 10;
            lr.x = w->rect.x + 2;
            lr.y = w->rect.y + isz + 2;
            lr.w = w->rect.w - 4;
            lr.h = lh;
            if (lr.y + lr.h > w->rect.y + w->rect.h)
                lr.h = w->rect.y + w->rect.h - lr.y;
            if (lr.h > 0)
                mw_d_centered(cv, ctx, &lr, label, lr.y + lr.h / 2,
                              disabled ? t->disabled_fg : t->button_fg,
                              t->button_face);
        }
        return;
    }

    if (grid_style) {
        mg_rect_t ia;
        int dx, dy, dw, dh;
        int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
        uint32_t bg = 0xFFFFFFFFu;
        int lcy;
        mw_d_fill(cv, w->rect.x, w->rect.y, w->rect.w, w->rect.h, bg);
        ia.w = 48;
        ia.h = 48;
        if (ia.w > w->rect.w - 4) ia.w = w->rect.w - 4;
        if (ia.h > w->rect.h - 20) ia.h = w->rect.h - 20;
        if (ia.w < 8) ia.w = 8;
        if (ia.h < 8) ia.h = 8;
        ia.x = w->rect.x + (w->rect.w - ia.w) / 2;
        ia.y = w->rect.y + 2;
        if (ia.x < w->rect.x + 2) ia.x = w->rect.x + 2;
        /* Подпись идёт сразу под иконкой, без пустоты до низа ячейки. */
        lcy = ia.y + ia.h + 8;
        if (bm) {
            mw_d_image_dest(bm, &ia, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
            mw_d_blit(cv, bm, dx, dy, dw, dh, &ia);
        } else {
            mw_d_image_placeholder(cv, ctx, &ia, 0);
        }
        if (label) {
            uint32_t fg2 = disabled ? t->disabled_fg : MW_BLACK;
            if (mw_d_ttf(cv)) {
                char l1[128], l2[128];
                int maxw = w->rect.w - 8;
                int nl = mw_d_split2(cv, ctx, label, maxw,
                                     l1, (int)sizeof(l1),
                                     l2, (int)sizeof(l2));
                int tw1 = mw_d_text_w(cv, ctx, l1);
                int tw2 = (nl == 2) ? mw_d_text_w(cv, ctx, l2) : 0;
                int tw = tw1 > tw2 ? tw1 : tw2;
                int lcy1 = lcy, lcy2 = lcy, lx;
                if (nl == 2)
                    lcy2 = lcy1 + 15;
                if (selected) {
                    int px0 = w->rect.x + (w->rect.w - tw) / 2 - 4;
                    int py0 = lcy1 - 8;
                    int rw2 = tw + 8;
                    int hh = (nl == 2) ? 32 : 18;
                    int k;
                    if (px0 < w->rect.x + 1) px0 = w->rect.x + 1;
                    for (k = 0; k < rw2; k += 4) {
                        mw_d_fill(cv, px0 + k, py0, 2, 1, MW_BLACK);
                        mw_d_fill(cv, px0 + k, py0 + hh - 1, 2, 1, MW_BLACK);
                    }
                    for (k = 0; k < hh; k += 4) {
                        mw_d_fill(cv, px0, py0 + k, 1, 2, MW_BLACK);
                        mw_d_fill(cv, px0 + rw2 - 1, py0 + k, 1, 2, MW_BLACK);
                    }
                }
                lx = w->rect.x + (w->rect.w - tw1) / 2;
                if (lx < w->rect.x + 2) lx = w->rect.x + 2;
                mw_d_txt(cv, ctx, lx, lcy1, l1, fg2, bg, maxw);
                if (nl == 2) {
                    lx = w->rect.x + (w->rect.w - tw2) / 2;
                    if (lx < w->rect.x + 2) lx = w->rect.x + 2;
                    mw_d_txt(cv, ctx, lx, lcy2, l2, fg2, bg, maxw);
                }
            } else {
                int cells = mw_utf8_cells(label);
                int maxc = (w->rect.w - 8) / cw;
                int showc = cells;
                int tw, lx;
                if (maxc < 1) maxc = 1;
                if (showc > maxc) showc = maxc;
                tw = showc * cw;
                lx = w->rect.x + (w->rect.w - tw) / 2;
                if (lx < w->rect.x + 2) lx = w->rect.x + 2;
                if (selected) {
                    int px0 = lx - 3, py0 = lcy - 11;
                    int rw2 = tw + 6, hh = 22, k;
                    for (k = 0; k < rw2; k += 4) {
                        mw_d_fill(cv, px0 + k, py0, 2, 1, MW_BLACK);
                        mw_d_fill(cv, px0 + k, py0 + hh - 1, 2, 1, MW_BLACK);
                    }
                    for (k = 0; k < hh; k += 4) {
                        mw_d_fill(cv, px0, py0 + k, 1, 2, MW_BLACK);
                        mw_d_fill(cv, px0 + rw2 - 1, py0 + k, 1, 2, MW_BLACK);
                    }
                }
                mw_d_txt(cv, ctx, lx, lcy, label,
                         fg2, bg, w->rect.w - (lx - w->rect.x) - 2);
            }
        }
        return;
    }
    if (menu_style)
        mw_d_fill(cv, w->rect.x, w->rect.y, w->rect.w, w->rect.h, face);
    else
        mw_d_button_face(cv, ctx, &w->rect, 0, w->pressed, disabled,
                         w->focused);

    if (!label) {
        mg_rect_t area;
        int dx, dy, dw, dh;
        area.x = w->rect.x + 5;
        area.y = w->rect.y + 5;
        area.w = w->rect.w - 10;
        area.h = w->rect.h - 10;
        if (area.w < 1) area.w = 1;
        if (area.h < 1) area.h = 1;
        if (!bm) {
            mw_d_image_placeholder(cv, ctx, &area, 0);
            return;
        }
        mw_d_image_dest(bm, &area, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
        mw_d_blit(cv, bm, dx, dy, dw, dh, &area);
        return;
    }
    {
        int isz = w->rect.h - 10;
        int tx, max_label_w;
        mg_rect_t area;
        int dx, dy, dw, dh;
        int label_cells;
        if (isz < 10) isz = 10;
        if (isz > 28) isz = 28;
        area.x = w->rect.x + 6;
        area.y = w->rect.y + (w->rect.h - isz) / 2;
        area.w = isz;
        area.h = isz;
        if (bm) {
            mw_d_image_dest(bm, &area, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
            mw_d_blit(cv, bm, dx, dy, dw, dh, &area);
        } else {
            mw_d_image_placeholder(cv, ctx, &area, 0);
        }
        tx = w->rect.x + 6 + isz + 6;
        max_label_w = w->rect.x + w->rect.w - 6 - tx;
        label_cells = mw_utf8_cells(label) * cw;
        if (submenu) {
            int ax = w->rect.x + w->rect.w - 15;
            int ay = w->rect.y + w->rect.h / 2;
            uint32_t ac = disabled ? t->disabled_fg :
                          (selected ? t->selection_fg : t->button_fg);
            int r;
            if (max_label_w > 18) max_label_w -= 16;
            for (r = 0; r < 6; r++) {
                int hh = 11 - r * 2;
                mw_d_fill(cv, ax + r, ay - hh / 2, 1, hh, ac);
            }
        }
        if (!menu_style && label_cells < max_label_w &&
            w->rect.w >= label_cells + isz + 18) {
            int lx = w->rect.x + (w->rect.w - (isz + 6 + label_cells)) / 2;
            tx = lx + isz + 6;
            if (tx < w->rect.x + 6) tx = w->rect.x + 6;
        }
        mw_d_txt(cv, ctx, tx, w->rect.y + w->rect.h / 2 +
                 ((!menu_style && w->pressed) ? 1 : 0),
                 label, fg, face, max_label_w);
    }
}

static uint32_t mw_d_mix(uint32_t a, uint32_t b, int t)
{
    int ar = (int)((a >> 16) & 0xFFu);
    int ag = (int)((a >> 8) & 0xFFu);
    int ab = (int)(a & 0xFFu);
    int br = (int)((b >> 16) & 0xFFu);
    int bg = (int)((b >> 8) & 0xFFu);
    int bb = (int)(b & 0xFFu);
    int r = ar + ((br - ar) * t) / 256;
    int g = ag + ((bg - ag) * t) / 256;
    int bl = ab + ((bb - ab) * t) / 256;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) |
           (uint32_t)bl;
}

/* Горизонтальный градиент заголовка как на эталоне: тёмно-синий слева
 * переходит в светло-голубой справа. */
static uint32_t mw_d_title_grad(int px, int x0, int wd, int focused)
{
    uint32_t c0 = focused ? 0xFF0542B5u : 0xFF6E6E6Eu;
    uint32_t c1 = focused ? 0xFF4AA6DEu : 0xFFB0B0B0u;
    int t;
    if (wd <= 1) return c0;
    t = ((px - x0) * 256) / (wd - 1);
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    return mw_d_mix(c0, c1, t);
}

static void mw_d_title_fill(mg_canvas_t *cv, int x, int y, int wd, int ht,
                            int focused)
{
    int i;
    if (wd <= 0 || ht <= 0) return;
    for (i = 0; i < wd; i++)
        mw_d_fill(cv, x + i, y, 1, ht,
                  mw_d_title_grad(x + i, x, wd, focused));
    if (ht >= 4) {
        for (i = 0; i < wd; i++) {
            uint32_t g = mw_d_title_grad(x + i, x, wd, focused);
            mw_d_fill(cv, x + i, y, 1, 1,
                      mw_d_mix(g, 0xFFFFFFFFu, 105));
            mw_d_fill(cv, x + i, y + 1, 1, 1,
                      mw_d_mix(g, 0xFFFFFFFFu, 45));
            mw_d_fill(cv, x + i, y + ht - 2, 1, 1,
                      mw_d_mix(g, 0xFFFFFFFFu, 70));
            mw_d_fill(cv, x + i, y + ht - 1, 1, 1,
                      focused ? 0xFFBECDD9u : 0xFFD0D0D0u);
        }
    }
}

/* Белый текст заголовка рисуется только глифами: подложка под буквами
 * полностью прозрачная, градиент заголовка остаётся видимым между буквами. */
static void mw_d_title_text(mg_canvas_t *cv, const mw_context_t *ctx,
                            int x, int y, int x0, int wd, int focused,
                            const char *s, int maxw)
{
    dgl_cell_t cells[64];
    int cw = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int ch = ctx->cell_h > 0 ? ctx->cell_h : 24;
    int maxc, n = 0;
    const char *p = s ? s : "";
    uint32_t fg = focused ? 0xFFFFFFFFu : 0xFFF0F0F0u;
    int cx0, cy0, cx1, cy1;
    if (!cv || !s || !*s || maxw <= 0) return;
    mw_d_clip_bounds(cv, &cx0, &cy0, &cx1, &cy1);
    if (y + ch <= cy0 || y >= cy1) return;
    if (x < cx0) {
        int skip = (cx0 - x + cw - 1) / cw;
        if (skip > 0) {
            p = mw_d_skip_cells(p, skip);
            x += skip * cw;
        }
    }
    if (!p || !*p || x >= cx1) return;
    if (maxw > cx1 - x) maxw = cx1 - x;
    if (maxw <= 0) return;
    maxc = maxw / cw;
    if (maxc < 1) maxc = 1;
    if (maxc > 64) maxc = 64;
    if (dglFontIsTrueType(cv->font)) {
        char sub[256];
        int sl = 0;
        while (*p && n < maxc) {
            const char *start = p;
            uint32_t cp = mg_utf8_next(&p);
            int len;
            if (!cp) break;
            len = (int)(p - start);
            if (sl + len >= (int)sizeof(sub)) break;
            while (len-- > 0)
                sub[sl++] = *start++;
            n++;
        }
        sub[sl] = '\0';
        while (sl > 0) {
            int th = 0;
            int tw = dglTextWidth(cv->font, sub, &th);
            if (tw <= maxw) break;
            sl = mw_i_prev_pos(sub, sl);
            sub[sl] = '\0';
        }
        if (sl > 0) {
            dglMakeCurrent(cv->ctx);
            dglDrawStringGL(cv->font, x, y, sub, fg);
        }
        return;
    }
    {
        int out_n = 0, start_cell = -1;
        while (*p && n < maxc) {
            uint32_t cp = 0;
            int step = 1;
            unsigned char c0 = (unsigned char)p[0];
            if (c0 < 0x80u) {
                cp = c0;
            } else if ((c0 & 0xE0u) == 0xC0u && p[1]) {
                cp = ((uint32_t)(c0 & 0x1Fu) << 6) |
                     (uint32_t)((unsigned char)p[1] & 0x3Fu);
                step = 2;
            } else if ((c0 & 0xF0u) == 0xE0u && p[1] && p[2]) {
                cp = ((uint32_t)(c0 & 0x0Fu) << 12) |
                     ((uint32_t)((unsigned char)p[1] & 0x3Fu) << 6) |
                     (uint32_t)((unsigned char)p[2] & 0x3Fu);
                step = 3;
            } else if ((c0 & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) {
                cp = ((uint32_t)(c0 & 0x07u) << 18) |
                     ((uint32_t)((unsigned char)p[1] & 0x3Fu) << 12) |
                     ((uint32_t)((unsigned char)p[2] & 0x3Fu) << 6) |
                     (uint32_t)((unsigned char)p[3] & 0x3Fu);
                step = 4;
            } else {
                cp = '?';
            }
            p += step;
            {
                int px = x + n * cw;
                if (px + cw > cx0 && px < cx1) {
                    if (start_cell < 0) start_cell = n;
                    cells[out_n].ch = cp;
                    cells[out_n].fg = fg;
                    cells[out_n].bg = 0u;
                    cells[out_n].fg_idx = 0u;
                    cells[out_n].bg_idx = 0u;
                    out_n++;
                }
            }
            n++;
        }
        if (out_n > 0)
            mg_draw_cells(cv, x + start_cell * cw, y, out_n, 1, cells);
    }
}

static void mw_d_win_button(mg_canvas_t *cv, const mw_context_t *ctx,
                            int bx, int by, int bw, int bh, int kind)
{
    const mg_theme_t *t = &ctx->theme;
    uint32_t face = t->button_face;
    uint32_t ink = 0xFF101010u;
    mw_d_bevel(cv, bx, by, bw, bh, face, 0);
    if (kind == MW_WINDOW_BTN_CLOSE) {
        int k, a = 5, b = bw - 6;
        for (k = 0; k <= b - a; k++) {
            mw_d_fill(cv, bx + a + k, by + a + k, 2, 1, ink);
            mw_d_fill(cv, bx + a + k, by + a + k + 1, 2, 1, ink);
            mw_d_fill(cv, bx + b - k, by + a + k, 2, 1, ink);
            mw_d_fill(cv, bx + b - k, by + a + k + 1, 2, 1, ink);
        }
    } else if (kind == MW_WINDOW_BTN_MAX) {
        int bx0 = bx + 4, by0 = by + 4;
        mw_d_fill(cv, bx0, by0, 10, 2, ink);
        mw_d_fill(cv, bx0, by0 + 8, 10, 2, ink);
        mw_d_fill(cv, bx0, by0, 2, 10, ink);
        mw_d_fill(cv, bx0 + 8, by0, 2, 10, ink);
    } else {
        mw_d_fill(cv, bx + 4, by + bh - 6, 10, 2, ink);
    }
}

static void draw_window(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    const mg_theme_t *t = &ctx->theme;
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int border = MW_WINDOW_BORDER;
    int ty, th, client_y, client_h, title_x, title_max;
    int btn_x, btn_y, has_icon;
    mw_bitmap_t *bm;
    if (wd < 12 || ht < MW_WINDOW_TITLE_H + 8) return;
    /* Классическая выпуклая рамка окна. */
    mw_d_bevel(cv, x, y, wd, ht, t->button_face, 0);
    ty = y + border;
    th = MW_WINDOW_TITLE_H;
    if (wd > 2 * border && ht > 2 * border) {
        int tw = wd - 2 * border;
        /* Заголовок всегда активный синий, как в эталоне. */
        mw_d_title_fill(cv, x + border, ty, tw, th, 1);
        bm = w->image_path[0] ? mw_image_ensure(w) : 0;
        has_icon = (bm != 0);
        if (bm) {
            mg_rect_t ia;
            int dx, dy, dw, dh;
            ia.x = x + border + 4;
            ia.y = ty + (th - 16) / 2;
            ia.w = 16;
            ia.h = 16;
            if (ia.y < ty) ia.y = ty;
            mw_d_image_dest(bm, &ia, MW_IMAGE_FIT, &dx, &dy, &dw, &dh);
            mw_d_blit(cv, bm, dx, dy, dw, dh, &ia);
        }
        /* Кнопки справа: кнопка закрытия видна всегда, свернуть/развернуть —
         * по битам MW_WIN_MIN / MW_WIN_MAX в поле style. */
        btn_y = ty + (th - MW_WINDOW_BTN_H) / 2;
        btn_x = x + wd - border - MW_WINDOW_BTN_RIGHT - MW_WINDOW_BTN_W;
        mw_d_win_button(cv, ctx, btn_x, btn_y, MW_WINDOW_BTN_W,
                        MW_WINDOW_BTN_H, MW_WINDOW_BTN_CLOSE);
        if (w->style & MW_WIN_MAX) {
            btn_x -= MW_WINDOW_BTN_W + MW_WINDOW_BTN_GAP;
            mw_d_win_button(cv, ctx, btn_x, btn_y, MW_WINDOW_BTN_W,
                            MW_WINDOW_BTN_H, MW_WINDOW_BTN_MAX);
        }
        if (w->style & MW_WIN_MIN) {
            btn_x -= MW_WINDOW_BTN_W + MW_WINDOW_BTN_GAP;
            mw_d_win_button(cv, ctx, btn_x, btn_y, MW_WINDOW_BTN_W,
                            MW_WINDOW_BTN_H, MW_WINDOW_BTN_MIN);
        }
        title_x = x + border + (has_icon ? 4 + 16 + 4 : 6);
        title_max = btn_x - 4 - title_x;
        if (title_max < 0) title_max = 0;
        mw_d_title_text(cv, ctx, title_x,
                        ty + (th - ctx->cell_h) / 2,
                        x + border, tw, 1, w->text, title_max);
    }
    /* Клиентская область — ровная серая, как в эталоне. */
    client_y = y + border + MW_WINDOW_TITLE_H;
    client_h = ht - 2 * border - MW_WINDOW_TITLE_H;
    if (client_h > 0 && wd > 2 * border)
        mw_d_fill(cv, x + border, client_y, wd - 2 * border, client_h,
                  t->window_bg);
}

static void draw_layout(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int i;
    if (!(w->style & MW_LAYOUT_FRAME)) return;
    if (wd < 2 || ht < 2) return;
    for (i = 0; i < wd; i += 4) {
        mw_d_fill(cv, x + i, y, 2, 1, ctx->theme.window_shadow);
        mw_d_fill(cv, x + i, y + ht - 1, 2, 1, ctx->theme.window_shadow);
    }
    for (i = 0; i < ht; i += 4) {
        mw_d_fill(cv, x, y + i, 1, 2, ctx->theme.window_shadow);
        mw_d_fill(cv, x + wd - 1, y + i, 1, 2, ctx->theme.window_shadow);
    }
}

static void draw_spacer(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    int x = w->rect.x, y = w->rect.y, wd = w->rect.w, ht = w->rect.h;
    int i;
    if (!(w->style & MW_SPACER_VISIBLE)) return;
    if (wd >= ht) {
        for (i = x + 3; i < x + wd - 3; i += 6)
            mw_d_fill(cv, i, y + ht / 2, 2, 1, ctx->theme.window_shadow);
    } else {
        for (i = y + 3; i < y + ht - 3; i += 6)
            mw_d_fill(cv, x + wd / 2, i, 1, 2, ctx->theme.window_shadow);
    }
}

/* --- диспетчер ----------------------------------------------------------- */

static int mw_d_rect_intersect(mg_rect_t *a, const mg_rect_t *b)
{
    int x0, y0, x1, y1;
    if (!a || !b) return 0;
    x0 = a->x > b->x ? a->x : b->x;
    y0 = a->y > b->y ? a->y : b->y;
    x1 = a->x + a->w < b->x + b->w ? a->x + a->w : b->x + b->w;
    y1 = a->y + a->h < b->y + b->h ? a->y + a->h : b->y + b->h;
    if (x1 <= x0 || y1 <= y0) {
        a->w = a->h = 0;
        return 0;
    }
    a->x = x0;
    a->y = y0;
    a->w = x1 - x0;
    a->h = y1 - y0;
    return 1;
}

/* Клиппинг дочернего виджета по клиентской области окна/контейнера и
 * всем его предкам (аналог clip region/IntersectClipRect в user32). */
static int mw_d_parent_clip(const mw_context_t *ctx, const mw_widget_t *w,
                            mg_rect_t *clip, int depth)
{
    int i, j;
    if (!ctx || !w || !clip || depth > 8) return 1;
    for (i = 0; i < ctx->count && i < MW_MAX_WIDGETS; i++) {
        const mw_widget_t *c = &ctx->widgets[i];
        if (c == w) continue;
        if (c->type != MW_WINDOW && c->type != MW_VLAYOUT &&
            c->type != MW_HLAYOUT)
            continue;
        for (j = 0; j < c->child_count && j < MW_MAX_CHILDREN; j++) {
            mg_rect_t pc;
            if (c->child_ids[j] != w->id) continue;
            if (c->type == MW_WINDOW) {
                pc.x = c->rect.x + MW_WINDOW_BORDER;
                pc.y = c->rect.y + MW_WINDOW_BORDER + MW_WINDOW_TITLE_H;
                pc.w = c->rect.w - 2 * MW_WINDOW_BORDER;
                pc.h = c->rect.h - 2 * MW_WINDOW_BORDER - MW_WINDOW_TITLE_H;
            } else {
                pc = c->rect;
            }
            if (!mw_d_rect_intersect(clip, &pc)) return 0;
            return mw_d_parent_clip(ctx, c, clip, depth + 1);
        }
    }
    return 1;
}

void mw_widget_draw(mw_context_t *ctx, mg_canvas_t *cv, mw_widget_t *w)
{
    mg_rect_t clip;
    mw_d_clip_save_t save;
    if (!ctx || !cv || !w) return;
    if (!(w->flags & MW_F_VISIBLE)) return;
    clip.x = 0;
    clip.y = 0;
    clip.w = cv->width;
    clip.h = cv->height;
    if (!mw_d_parent_clip(ctx, w, &clip, 0)) return;
    if (!mw_d_rect_intersect(&clip, &w->rect)) return;
    mw_d_clip_enter(cv, &clip, &save);
    switch (w->type) {
    case MW_STATIC: draw_static(ctx, cv, w); break;
    case MW_EDIT: draw_edit(ctx, cv, w); break;
    case MW_MULTIEDIT: draw_multiedit(ctx, cv, w); break;
    case MW_MENUBAR: draw_menubar(ctx, cv, w); break;
    case MW_MENU: draw_menu(ctx, cv, w); break;
    case MW_BUTTON:
        if (w->style & MW_BUTTON_MENU) {
            int selected = w->pressed || w->focused || w->hover;
            uint32_t face = selected ? ctx->theme.selection_bg
                                     : ctx->theme.window_bg;
            uint32_t fg = (w->flags & MW_F_DISABLED) ? ctx->theme.disabled_fg :
                          (selected ? ctx->theme.selection_fg
                                    : ctx->theme.button_fg);
            mw_d_fill(cv, w->rect.x, w->rect.y, w->rect.w, w->rect.h, face);
            if (w->text[0])
                mw_d_centered(cv, ctx, &w->rect, w->text,
                              w->rect.y + w->rect.h / 2, fg, face);
        } else {
            mw_d_button_face(cv, ctx, &w->rect, w->text, w->pressed,
                             (w->flags & MW_F_DISABLED) != 0, w->focused);
        }
        break;
    case MW_CHECKBOX: draw_checkbox(ctx, cv, w); break;
    case MW_RADIO: draw_radio(ctx, cv, w); break;
    case MW_GROUPBOX: draw_groupbox(ctx, cv, w); break;
    case MW_LISTBOX: draw_listbox(ctx, cv, w); break;
    case MW_COMBOBOX: draw_combobox_base(ctx, cv, w); break;
    case MW_SCROLLBAR: draw_scrollbar(ctx, cv, w); break;
    case MW_MDI_CLIENT: draw_mdi(ctx, cv, w); break;
    case MW_PROGRESS: draw_progress(ctx, cv, w); break;
    case MW_TRACKBAR: draw_trackbar(ctx, cv, w); break;
    case MW_TREEVIEW: draw_treeview(ctx, cv, w); break;
    case MW_LISTVIEW: draw_listview(ctx, cv, w); break;
    case MW_TABCONTROL: draw_tabcontrol(ctx, cv, w); break;
    case MW_STATUSBAR: draw_statusbar(ctx, cv, w); break;
    case MW_TOOLBAR: draw_toolbar(ctx, cv, w); break;
    case MW_DATEPICKER: draw_datepicker(ctx, cv, w); break;
    case MW_MONTHCAL: draw_monthcal(ctx, cv, w); break;
    case MW_HOTKEY: draw_hotkey(ctx, cv, w); break;
    case MW_UPDOWN: draw_updown(ctx, cv, w); break;
    case MW_HEADER: draw_header(ctx, cv, w); break;
    case MW_REBAR: draw_rebar(ctx, cv, w); break;
    case MW_PAGER: draw_pager(ctx, cv, w); break;
    case MW_ANIMATION: draw_animation(ctx, cv, w); break;
    case MW_IPADDRESS: draw_ipaddress(ctx, cv, w); break;
    case MW_IMAGE: draw_image(ctx, cv, w); break;
    case MW_ICONBUTTON: draw_image_button(ctx, cv, w, 0); break;
    case MW_ICONTEXTBUTTON: draw_image_button(ctx, cv, w, 1); break;
    case MW_WINDOW: draw_window(ctx, cv, w); break;
    case MW_VLAYOUT:
    case MW_HLAYOUT: draw_layout(ctx, cv, w); break;
    case MW_SPACER: draw_spacer(ctx, cv, w); break;
    default: break;
    }
    mw_d_clip_leave(&save);
}

void mw_ctx_draw(mw_context_t *ctx, mg_canvas_t *cv)
{
    int i;
    if (!ctx || !cv) return;
    for (i = 0; i < ctx->count; i++)
        mw_widget_draw(ctx, cv, &ctx->widgets[i]);
    /* Открытый список combobox — отдельный popup поверх всех виджетов;
     * клип только по канвасу, а не по rect самого combobox. */
    for (i = 0; i < ctx->count; i++) {
        mw_widget_t *w = &ctx->widgets[i];
        if (w->type == MW_COMBOBOX && w->pressed &&
            (w->flags & MW_F_VISIBLE)) {
            mg_rect_t area;
            mw_d_clip_save_t save;
            area.x = 0; area.y = 0; area.w = cv->width; area.h = cv->height;
            mw_d_clip_enter(cv, &area, &save);
            draw_combobox_drop(ctx, cv, w);
            mw_d_clip_leave(&save);
        }
    }
}
