#ifndef METERORIT_WIDGETS_INTERNAL_H
#define METERORIT_WIDGETS_INTERNAL_H

#include "../include/meterorit_widgets.h"

/* Внутренние геометрические соглашения: общие для логики и отрисовки. */

#define MW_ROW_H          24
#define MW_SB_ARROW_MAX   18
#define MW_COMBO_ROWS     6
#define MW_COMBO_ARROW_W  20
#define MW_DP_SPIN_W      18
#define MW_MDI_TITLE_H    24
#define MW_MDI_CLOSE_W    18
#define MW_TRACK_THUMB    12
#define MW_TRACK_PAD      10
#define MW_TOOLBAR_MIN_W  28
#define MW_REBAR_DEF_W    96
#define MW_TAB_MIN_W      56
#define MW_MOD_CTRL       1u
#define MW_MOD_SHIFT      2u
#define MW_MOD_ALT        8u
#define MW_CAL_HDR_H      24
#define MW_CAL_WD_H       24
#define MW_WINDOW_TITLE_H   24
#define MW_WINDOW_BTN_W     18
#define MW_WINDOW_BTN_H     18
#define MW_WINDOW_BTN_GAP   2
#define MW_WINDOW_BTN_RIGHT 2
#define MW_WINDOW_BORDER    3

/* Декодированное изображение (0xAARRGGBB), принадлежит виджету. */
typedef struct mw_bitmap {
    int w, h;
    uint32_t *pixels;
} mw_bitmap_t;

/* Реализация в meterorit_widgets_image.c (png/jpg/svg/ico через resources). */
mw_bitmap_t *mw_image_ensure(mw_widget_t *w);
void mw_image_release(mw_widget_t *w);

static inline int mw_i_clamp(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline int mw_utf8_cells(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    int n = 0;
    if (!p)
        return 0;
    while (*p) {
        if (*p < 0x80u) p += 1;
        else if ((*p & 0xE0u) == 0xC0u && p[1]) p += 2;
        else if ((*p & 0xF0u) == 0xE0u && p[1] && p[2]) p += 3;
        else if ((*p & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) p += 4;
        else p += 1;
        n++;
    }
    return n;
}

static inline int mw_sb_arrow_size(const mw_widget_t *w)
{
    int t = w->vertical ? w->rect.w : w->rect.h;
    if (t < 6) t = 6;
    return t < MW_SB_ARROW_MAX ? t : MW_SB_ARROW_MAX;
}

static inline void mw_sb_geometry(const mw_widget_t *w, int *arrow,
                                  int *track_pos, int *track_len,
                                  int *thumb_pos, int *thumb_len)
{
    int total = w->vertical ? w->rect.h : w->rect.w;
    int start = w->vertical ? w->rect.y : w->rect.x;
    int a = mw_sb_arrow_size(w);
    int tl = total - 2 * a;
    int range = w->maxv - w->minv;
    int pg = w->page > 0 ? w->page : 1;
    int units, th, tp, pos, v;
    if (tl < 0) tl = 0;
    if (range < 0) range = 0;
    units = range + pg;
    if (units < 1) units = 1;
    th = tl > 0 ? tl * pg / units : 0;
    if (th < 12 && tl >= 12) th = 12;
    if (th > tl) th = tl;
    tp = start + a;
    v = mw_i_clamp(w->value, w->minv, w->maxv);
    pos = 0;
    if (range > 0 && tl > th)
        pos = (tl - th) * (v - w->minv) / range;
    *arrow = a;
    *track_pos = tp;
    *track_len = tl;
    *thumb_pos = tp + pos;
    *thumb_len = th;
}

static inline int mw_combo_rows(const mw_widget_t *w)
{
    int n = w->count < MW_COMBO_ROWS ? w->count : MW_COMBO_ROWS;
    return n < 1 ? 1 : n;
}

static inline void mw_combo_drop_rect(const mw_widget_t *w, mg_rect_t *r)
{
    r->x = w->rect.x;
    r->y = w->rect.y + w->rect.h;
    r->w = w->rect.w;
    r->h = mw_combo_rows(w) * MW_ROW_H;
}

static inline int mw_toolbar_is_sep(const mw_item_t *it)
{
    return it->level == 1 || (it->label[0] == '|' && it->label[1] == '\0');
}

static inline int mw_toolbar_item_w(const mw_context_t *ctx,
                                    const mw_item_t *it)
{
    int cells, wd;
    if (mw_toolbar_is_sep(it))
        return 8;
    cells = mw_utf8_cells(it->label);
    if (cells < 1) cells = 1;
    wd = cells * ctx->cell_w + 12;
    return wd < MW_TOOLBAR_MIN_W ? MW_TOOLBAR_MIN_W : wd;
}

static inline int mw_tab_width(const mw_context_t *ctx, const mw_widget_t *w,
                               int idx)
{
    int cells = mw_utf8_cells(w->items[idx].label);
    int wd = cells * ctx->cell_w + 20;
    return wd < MW_TAB_MIN_W ? MW_TAB_MIN_W : wd;
}

static inline void mw_cal_geom(const mw_widget_t *w, int *hdr_h, int *wd_h,
                               int *row_h, int *col_w)
{
    int rh = (w->rect.h - MW_CAL_HDR_H - MW_CAL_WD_H) / 6;
    int cw = w->rect.w / 7;
    if (rh < 12) rh = 12;
    if (cw < 8) cw = 8;
    *hdr_h = MW_CAL_HDR_H;
    *wd_h = MW_CAL_WD_H;
    *row_h = rh;
    *col_w = cw;
}

static inline int mw_ip_gap(const mw_context_t *ctx)
{
    return ctx->cell_w;
}

static inline int mw_ip_box_w(const mw_context_t *ctx, const mw_widget_t *w)
{
    int gap = mw_ip_gap(ctx);
    int bw = (w->rect.w - 3 * gap) / 4;
    if (bw < ctx->cell_w * 2)
        bw = ctx->cell_w * 2;
    return bw;
}

static inline int mw_ip_box_x(const mw_context_t *ctx, const mw_widget_t *w,
                              int idx)
{
    return w->rect.x + idx * (mw_ip_box_w(ctx, w) + mw_ip_gap(ctx));
}

static inline void mw_header_col(const mw_widget_t *w, int idx,
                                 int *x, int *wd)
{
    int n = w->count > 0 ? w->count : 1;
    int k, cur = w->rect.x;
    int defw = w->rect.w / n;
    if (defw < 1) defw = 1;
    for (k = 0; k < idx; k++) {
        int kw = (w->items && k < w->count && w->items[k].width > 0)
                     ? w->items[k].width : defw;
        cur += kw;
    }
    *x = cur;
    *wd = (w->items && idx < w->count && w->items[idx].width > 0)
              ? w->items[idx].width : defw;
}

static inline int mw_rebar_band_w(const mw_item_t *it)
{
    return it->width > 0 ? it->width : MW_REBAR_DEF_W;
}

static inline int mw_rebar_band_x(const mw_widget_t *w, int idx)
{
    int x = w->rect.x + 2;
    int k;
    for (k = 0; k < idx && k < w->count; k++)
        x += mw_rebar_band_w(&w->items[k]);
    return x;
}

static inline void mw_track_thumb_rect(const mw_widget_t *w, int *tx, int *ty,
                                       int *tw, int *th)
{
    int range = w->maxv - w->minv;
    int v = mw_i_clamp(w->value, w->minv, w->maxv);
    if (range < 1) range = 1;
    if (w->vertical) {
        int len = w->rect.h - 2 * MW_TRACK_PAD - MW_TRACK_THUMB;
        int pos;
        if (len < 1) len = 1;
        pos = w->rect.y + MW_TRACK_PAD + (v - w->minv) * len / range;
        *tx = w->rect.x + (w->rect.w - MW_TRACK_THUMB) / 2;
        *ty = pos;
        *tw = MW_TRACK_THUMB;
        *th = MW_TRACK_THUMB;
    } else {
        int len = w->rect.w - 2 * MW_TRACK_PAD - MW_TRACK_THUMB;
        int pos;
        if (len < 1) len = 1;
        pos = w->rect.x + MW_TRACK_PAD + (v - w->minv) * len / range;
        *tx = pos;
        *ty = w->rect.y + (w->rect.h - MW_TRACK_THUMB) / 2;
        *tw = MW_TRACK_THUMB;
        *th = MW_TRACK_THUMB;
    }
}

static inline int mw_tree_visible(const mw_widget_t *w, int *out, int max)
{
    int i, n = 0, hide_level = -1;
    for (i = 0; i < w->count && n < max; i++) {
        mw_item_t *it = &w->items[i];
        if (hide_level >= 0) {
            if (it->level > hide_level)
                continue;
            hide_level = -1;
        }
        out[n++] = i;
        if (!it->expanded)
            hide_level = it->level;
    }
    return n;
}

static inline int mw_list_rows(const mw_widget_t *w)
{
    int rows = (w->rect.h - 4) / MW_ROW_H;
    return rows < 1 ? 1 : rows;
}

static inline void mw_i_fmt_int(char *out, int cap, int v)
{
    char tmp[16];
    int n = 0, i = 0, neg = 0;
    if (!out || cap <= 0) return;
    if (v < 0) { neg = 1; v = -v; }
    if (v == 0) tmp[n++] = '0';
    while (v > 0 && n < 15) {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    if (neg && i + 1 < cap) out[i++] = '-';
    while (n > 0 && i + 1 < cap) out[i++] = tmp[--n];
    out[i] = '\0';
}

static inline void mw_i_format_date(const mw_widget_t *w, char *out, int cap)
{
    if (!out || cap < 11) {
        if (out && cap > 0) out[0] = '\0';
        return;
    }
    out[0] = (char)('0' + (w->day / 10) % 10);
    out[1] = (char)('0' + w->day % 10);
    out[2] = '.';
    out[3] = (char)('0' + (w->month / 10) % 10);
    out[4] = (char)('0' + w->month % 10);
    out[5] = '.';
    out[6] = (char)('0' + ((w->year / 1000) % 10));
    out[7] = (char)('0' + ((w->year / 100) % 10));
    out[8] = (char)('0' + ((w->year / 10) % 10));
    out[9] = (char)('0' + (w->year % 10));
    out[10] = '\0';
}

static inline int mw_i_utf8_decode(const char *s, int len, int pos,
                                   uint32_t *cp)
{
    const unsigned char *p;
    if (!s || pos < 0 || pos >= len) {
        if (cp) *cp = 0;
        return 0;
    }
    p = (const unsigned char *)s + pos;
    if (p[0] < 0x80u) { if (cp) *cp = p[0]; return 1; }
    if ((p[0] & 0xE0u) == 0xC0u && pos + 1 < len &&
        (p[1] & 0xC0u) == 0x80u) {
        if (cp) *cp = ((uint32_t)(p[0] & 0x1Fu) << 6) |
                      (uint32_t)(p[1] & 0x3Fu);
        return 2;
    }
    if ((p[0] & 0xF0u) == 0xE0u && pos + 2 < len &&
        (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) {
        if (cp) *cp = ((uint32_t)(p[0] & 0x0Fu) << 12) |
                      ((uint32_t)(p[1] & 0x3Fu) << 6) |
                      (uint32_t)(p[2] & 0x3Fu);
        return 3;
    }
    if ((p[0] & 0xF8u) == 0xF0u && pos + 3 < len &&
        (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u &&
        (p[3] & 0xC0u) == 0x80u) {
        if (cp) *cp = ((uint32_t)(p[0] & 0x07u) << 18) |
                      ((uint32_t)(p[1] & 0x3Fu) << 12) |
                      ((uint32_t)(p[2] & 0x3Fu) << 6) |
                      (uint32_t)(p[3] & 0x3Fu);
        return 4;
    }
    if (cp) *cp = '?';
    return 1;
}

static inline int mw_i_prev_pos(const char *s, int pos)
{
    int p;
    if (!s || pos <= 0) return 0;
    p = pos - 1;
    while (p > 0 && ((unsigned char)s[p] & 0xC0u) == 0x80u) p--;
    return p;
}

/* --- меню и многострочный редактор -------------------------------------- */

#define MW_MENU_SEP_H     8
#define MW_MENU_ITEM_PAD  8
#define MW_TAB_COLS       8

static inline int mw_menubar_item_w(const mw_context_t *ctx,
                                    const mw_widget_t *w, int idx)
{
    int cw = (ctx && ctx->cell_w > 0) ? ctx->cell_w : 12;
    int cells = 0;
    if (w && w->items && idx >= 0 && idx < w->count)
        cells = mw_utf8_cells(w->items[idx].label);
    if (cells < 1) cells = 1;
    return cells * cw + 16;
}

static inline int mw_menubar_item_x(const mw_context_t *ctx,
                                    const mw_widget_t *w, int idx)
{
    int k, x = w ? w->rect.x + 2 : 0;
    for (k = 0; k < idx; k++)
        x += mw_menubar_item_w(ctx, w, k);
    return x;
}

static inline int mw_menu_item_h(const mw_context_t *ctx,
                                 const mw_item_t *it)
{
    int ch = (ctx && ctx->cell_h > 0) ? ctx->cell_h : 24;
    if (it && (it->flags & MW_ITEM_SEPARATOR))
        return MW_MENU_SEP_H;
    return ch + 4;
}

static inline int mw_menu_item_w(const mw_context_t *ctx,
                                 const mw_item_t *it)
{
    int cw = (ctx && ctx->cell_w > 0) ? ctx->cell_w : 12;
    int lc = it ? mw_utf8_cells(it->label) : 0;
    int dc = (it && it->detail[0]) ? mw_utf8_cells(it->detail) : 0;
    int wd = (lc > 0 ? lc : 1) * cw + 28;
    if (dc > 0) wd += dc * cw + 16;
    return wd;
}

static inline int mw_menu_total_h(const mw_context_t *ctx,
                                  const mw_widget_t *w)
{
    int i, h = 4;
    if (!w || !w->items) return h;
    for (i = 0; i < w->count; i++)
        h += mw_menu_item_h(ctx, &w->items[i]);
    return h;
}

static inline int mw_menu_total_w(const mw_context_t *ctx,
                                  const mw_widget_t *w)
{
    int i, wd = 80;
    if (!w || !w->items) return wd;
    for (i = 0; i < w->count; i++) {
        int iw = mw_menu_item_w(ctx, &w->items[i]);
        if (iw > wd) wd = iw;
    }
    return wd;
}

/* Какая кнопка заголовка окна под точкой (x,y), 0 — не кнопка. */
static inline int mw_window_btn_at(const mw_widget_t *w, int x, int y)
{
    int bx, by, ty;
    if (!w || w->type != MW_WINDOW) return 0;
    ty = w->rect.y + MW_WINDOW_BORDER;
    by = ty + (MW_WINDOW_TITLE_H - MW_WINDOW_BTN_H) / 2;
    if (y < by || y >= by + MW_WINDOW_BTN_H) return 0;
    bx = w->rect.x + w->rect.w - MW_WINDOW_BORDER - MW_WINDOW_BTN_RIGHT -
         MW_WINDOW_BTN_W;
    /* Кнопка закрытия видна и активна всегда. */
    if (x >= bx && x < bx + MW_WINDOW_BTN_W)
        return MW_WINDOW_BTN_CLOSE;
    if (w->style & MW_WIN_MAX) {
        bx -= MW_WINDOW_BTN_W + MW_WINDOW_BTN_GAP;
        if (x >= bx && x < bx + MW_WINDOW_BTN_W)
            return MW_WINDOW_BTN_MAX;
    }
    if (w->style & MW_WIN_MIN) {
        bx -= MW_WINDOW_BTN_W + MW_WINDOW_BTN_GAP;
        if (x >= bx && x < bx + MW_WINDOW_BTN_W)
            return MW_WINDOW_BTN_MIN;
    }
    return 0;
}

#endif /* METERORIT_WIDGETS_INTERNAL_H */
