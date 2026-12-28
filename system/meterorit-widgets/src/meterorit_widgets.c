/* meterorit_widgets.c — логика виджетов без зависимости от DGL.
 * Тестируется на host (tests/test_meterorit_widgets.c). Отрисовка —
 * в meterorit_widgets_draw.c. */
#include "mw_internal.h"

/* --- строковые и числовые помощники (без libc) --------------------------- */

static int mw_slen(const char *s)
{
    int n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static void mw_scpy(char *dst, int cap, const char *src)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void mw_zero(void *p, int n)
{
    unsigned char *b = (unsigned char *)p;
    int i;
    for (i = 0; i < n; i++) b[i] = 0;
}

static void mw_fmt_int(char *out, int cap, int v)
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

static int mw_utf8_decode(const char *s, int len, int pos, uint32_t *cp)
{
    const unsigned char *p;
    if (!s || pos < 0 || pos >= len) {
        if (cp) *cp = 0;
        return 0;
    }
    p = (const unsigned char *)s + pos;
    if (p[0] < 0x80u) {
        if (cp) *cp = p[0];
        return 1;
    }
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

static int mw_utf8_encode(uint32_t cp, char *out)
{
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

static int mw_prev_pos(const char *s, int pos)
{
    int p;
    if (pos <= 0) return 0;
    p = pos - 1;
    while (p > 0 && ((unsigned char)s[p] & 0xC0u) == 0x80u)
        p--;
    return p;
}

static int mw_next_pos(const char *s, int len, int pos)
{
    int n;
    if (pos >= len) return len;
    n = mw_utf8_decode(s, len, pos, 0);
    if (n < 1) n = 1;
    if (pos + n > len) n = len - pos;
    return pos + n;
}

static int mw_insert_cp(mw_widget_t *w, uint32_t cp)
{
    char buf[4];
    int n, i, cur;
    n = mw_utf8_encode(cp, buf);
    if (w->text_len < 0) w->text_len = 0;
    if (w->text_len >= MW_TEXT_MAX - 1) return 0;
    if (w->text_len + n > MW_TEXT_MAX - 1) return 0;
    cur = mw_i_clamp(w->cursor, 0, w->text_len);
    for (i = w->text_len; i >= cur; i--)
        w->text[i + n] = w->text[i];
    for (i = 0; i < n; i++)
        w->text[cur + i] = buf[i];
    w->text_len += n;
    w->cursor = cur + n;
    return 1;
}

static void mw_remove_range(mw_widget_t *w, int from, int to)
{
    int i;
    if (from < 0) from = 0;
    if (to > w->text_len) to = w->text_len;
    if (to <= from) return;
    for (i = to; i <= w->text_len; i++)
        w->text[i - (to - from)] = w->text[i];
    w->text_len -= (to - from);
    w->cursor = from;
}

/* --- даты ---------------------------------------------------------------- */

static const int mw_mdays[12] = {
    31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
};

int mw_date_days_in_month(int year, int month)
{
    int leap;
    if (month < 1) month = 1;
    if (month > 12) month = 12;
    leap = ((year % 4) == 0 && (year % 100) != 0) || ((year % 400) == 0);
    if (month == 2 && leap) return 29;
    return mw_mdays[month - 1];
}

/* 0=Пн .. 6=Вс (формула Сакамото, 0=Вс -> сдвиг). */
int mw_date_weekday(int year, int month, int day)
{
    static const int t[12] = {
        0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4
    };
    int y = year;
    int w;
    if (month < 1) month = 1;
    if (month > 12) month = 12;
    if (month < 3) y--;
    w = (y + y / 4 - y / 100 + y / 400 + t[month - 1] + day) % 7;
    if (w < 0) w += 7;
    return (w + 6) % 7;
}

void mw_date_add_days(int *year, int *month, int *day, int delta)
{
    int y, m, d;
    if (!year || !month || !day) return;
    y = *year; m = *month; d = *day;
    while (m < 1) { m += 12; y--; }
    while (m > 12) { m -= 12; y++; }
    d += delta;
    while (d < 1) {
        m--;
        if (m < 1) { m = 12; y--; }
        d += mw_date_days_in_month(y, m);
    }
    while (d > mw_date_days_in_month(y, m)) {
        d -= mw_date_days_in_month(y, m);
        m++;
        if (m > 12) { m = 1; y++; }
    }
    *year = y; *month = m; *day = d;
}

void mw_date_add_months(int *year, int *month, int *day, int delta)
{
    int y, m, d, dim;
    if (!year || !month || !day) return;
    y = *year; m = *month; d = *day;
    m += delta;
    while (m < 1) { m += 12; y--; }
    while (m > 12) { m -= 12; y++; }
    dim = mw_date_days_in_month(y, m);
    if (d < 1) d = 1;
    if (d > dim) d = dim;
    *year = y; *month = m; *day = d;
}

/* --- клавиши и горячие клавиши ------------------------------------------ */

static const char *mw_letter_name(int key)
{
    switch (key) {
    case 2: return "1";
    case 3: return "2";
    case 4: return "3";
    case 5: return "4";
    case 6: return "5";
    case 7: return "6";
    case 8: return "7";
    case 9: return "8";
    case 10: return "9";
    case 11: return "0";
    case 16: return "Q";
    case 17: return "W";
    case 18: return "E";
    case 19: return "R";
    case 20: return "T";
    case 21: return "Y";
    case 22: return "U";
    case 23: return "I";
    case 24: return "O";
    case 25: return "P";
    case 30: return "A";
    case 31: return "S";
    case 32: return "D";
    case 33: return "F";
    case 34: return "G";
    case 35: return "H";
    case 36: return "J";
    case 37: return "K";
    case 38: return "L";
    case 44: return "Z";
    case 45: return "X";
    case 46: return "C";
    case 47: return "V";
    case 48: return "B";
    case 49: return "N";
    case 50: return "M";
    default: return 0;
    }
}

void mw_key_name(int key, char *out, int cap)
{
    const char *s = 0;
    char tmp[8];
    if (!out || cap <= 0) return;
    out[0] = '\0';
    if (key >= 59 && key <= 68) {
        tmp[0] = 'F';
        mw_fmt_int(tmp + 1, cap < 6 ? cap : 6, key - 58);
        mw_scpy(out, cap, tmp);
        return;
    }
    switch (key) {
    case MW_KEY_ESC: s = "Esc"; break;
    case MW_KEY_TAB: s = "Tab"; break;
    case MW_KEY_ENTER: s = "Enter"; break;
    case MW_KEY_BACKSPACE: s = "Backspace"; break;
    case MW_KEY_SPACE: s = "Space"; break;
    case 54: s = "Shift"; break;
    case 97: s = "Ctrl"; break;
    case 100: s = "Alt"; break;
    case MW_KEY_F11: s = "F11"; break;
    case MW_KEY_F12: s = "F12"; break;
    case MW_KEY_HOME: s = "Home"; break;
    case MW_KEY_END: s = "End"; break;
    case MW_KEY_UP: s = "Up"; break;
    case MW_KEY_DOWN: s = "Down"; break;
    case MW_KEY_LEFT: s = "Left"; break;
    case MW_KEY_RIGHT: s = "Right"; break;
    case MW_KEY_PAGEUP: s = "PgUp"; break;
    case MW_KEY_PAGEDOWN: s = "PgDn"; break;
    case 110: s = "Ins"; break;
    case MW_KEY_DELETE: s = "Del"; break;
    default:
        s = mw_letter_name(key);
        break;
    }
    if (s) mw_scpy(out, cap, s);
    else {
        tmp[0] = 'K';
        mw_fmt_int(tmp + 1, 6, key);
        mw_scpy(out, cap, tmp);
    }
}

void mw_hotkey_format(unsigned mods, int key, char *out, int cap)
{
    char name[24];
    int pos = 0;
    if (!out || cap <= 0) return;
    out[0] = '\0';
    if (key <= 0) return;
    if (mods & MW_MOD_CTRL) {
        const char *s = "Ctrl+";
        while (*s && pos + 1 < cap) out[pos++] = *s++;
    }
    if (mods & MW_MOD_SHIFT) {
        const char *s = "Shift+";
        while (*s && pos + 1 < cap) out[pos++] = *s++;
    }
    if (mods & MW_MOD_ALT) {
        const char *s = "Alt+";
        while (*s && pos + 1 < cap) out[pos++] = *s++;
    }
    out[pos] = '\0';
    mw_key_name(key, name, sizeof(name));
    mw_scpy(out + pos, cap - pos, name);
}

/* --- инициализация ------------------------------------------------------- */

void mw_widget_init(mw_widget_t *w, mw_type_t type, int id,
                    int x, int y, int wd, int ht)
{
    if (!w) return;
    mw_zero(w, (int)sizeof(*w));
    w->type = type;
    w->id = id;
    w->rect.x = x;
    w->rect.y = y;
    w->rect.w = wd;
    w->rect.h = ht;
    w->flags = MW_F_VISIBLE;
    w->changed = MW_CH_NONE;
    w->minv = 0;
    w->maxv = 100;
    w->value = 0;
    w->page = 10;
    w->buddy_id = -1;
    w->year = 2026;
    w->month = 12;
    w->day = 27;
    w->playing = (type == MW_ANIMATION) ? 1 : 0;
    w->pad = 4;
    w->gap = 4;
    w->image_state = 0;
    w->vscroll_id = -1;
    w->hscroll_id = -1;
    w->goal_col = -1;
    if (type == MW_WINDOW)
        w->style = MW_WIN_ALL;
    if (type == MW_SCROLLBAR)
        w->vertical = MW_SCROLL_VERT;
    if (type == MW_IPADDRESS) {
        w->ip[0] = 127;
        w->ip[1] = 0;
        w->ip[2] = 0;
        w->ip[3] = 1;
    }
}

void mw_ctx_init(mw_context_t *ctx, const mg_theme_t *theme)
{
    if (!ctx) return;
    mw_zero(ctx, (int)sizeof(*ctx));
    if (theme) ctx->theme = *theme;
    else mg_theme_init_default(&ctx->theme);
    ctx->cell_w = 12;
    ctx->cell_h = 24;
    ctx->hover_id = -1;
}

void mw_ctx_set_metrics(mw_context_t *ctx, int cell_w, int cell_h)
{
    if (!ctx) return;
    if (cell_w > 0) ctx->cell_w = cell_w;
    if (cell_h > 0) ctx->cell_h = cell_h;
}

mw_widget_t *mw_add(mw_context_t *ctx, mw_type_t type, int id,
                    int x, int y, int wd, int ht)
{
    mw_widget_t *w;
    if (!ctx || ctx->count >= MW_MAX_WIDGETS) return 0;
    w = &ctx->widgets[ctx->count++];
    mw_widget_init(w, type, id, x, y, wd, ht);
    return w;
}

mw_widget_t *mw_find(mw_context_t *ctx, int id)
{
    int i;
    if (!ctx) return 0;
    for (i = 0; i < ctx->count; i++) {
        if (ctx->widgets[i].id == id)
            return &ctx->widgets[i];
    }
    return 0;
}

void mw_set_text(mw_widget_t *w, const char *text)
{
    if (!w) return;
    mw_scpy(w->text, MW_TEXT_MAX, text ? text : "");
    w->text_len = mw_slen(w->text);
    if (w->cursor > w->text_len) w->cursor = w->text_len;
}

void mw_set_subtext(mw_widget_t *w, const char *text)
{
    if (!w) return;
    mw_scpy(w->subtext, MW_TEXT_MAX, text ? text : "");
}

void mw_item_init(mw_item_t *item, const char *label,
                  const char *detail, int level)
{
    if (!item) return;
    mw_zero(item, (int)sizeof(*item));
    mw_scpy(item->label, sizeof(item->label), label ? label : "");
    mw_scpy(item->detail, sizeof(item->detail), detail ? detail : "");
    item->level = level;
    item->expanded = 1;
}

void mw_set_items(mw_widget_t *w, mw_item_t *items, int count, int cap)
{
    if (!w) return;
    w->items = items;
    if (count < 0) count = 0;
    if (cap < count) cap = count;
    w->count = count;
    w->item_cap = cap;
    if (w->selected >= count) w->selected = count > 0 ? count - 1 : 0;
    if (w->selected < 0) w->selected = 0;
}

void mw_set_visible(mw_widget_t *w, int visible)
{
    if (!w) return;
    if (visible) w->flags |= MW_F_VISIBLE;
    else w->flags &= ~MW_F_VISIBLE;
}

void mw_set_enabled(mw_widget_t *w, int enabled)
{
    if (!w) return;
    if (enabled) w->flags &= ~MW_F_DISABLED;
    else w->flags |= MW_F_DISABLED;
}

void mw_set_readonly(mw_widget_t *w, int readonly)
{
    if (!w) return;
    if (readonly) w->flags |= MW_F_READONLY;
    else w->flags &= ~MW_F_READONLY;
}

void mw_clear_changed(mw_widget_t *w)
{
    if (w) w->changed = MW_CH_NONE;
}

void mw_set_range(mw_widget_t *w, int minv, int maxv, int value)
{
    if (!w) return;
    if (maxv < minv) maxv = minv;
    w->minv = minv;
    w->maxv = maxv;
    w->value = mw_i_clamp(value, minv, maxv);
}

static void mw_ctx_focus_ptr(mw_context_t *ctx, mw_widget_t *w)
{
    int i;
    if (!ctx) return;
    for (i = 0; i < ctx->count; i++)
        ctx->widgets[i].focused = 0;
    ctx->focus = w;
    if (w) w->focused = 1;
}

void mw_set_focus(mw_context_t *ctx, int id)
{
    if (!ctx) return;
    mw_ctx_focus_ptr(ctx, id >= 0 ? mw_find(ctx, id) : 0);
}

void mw_statusbar_set(mw_widget_t *w, int part, const char *text)
{
    if (!w || w->type != MW_STATUSBAR) return;
    if (part < 0 || part >= w->count || !w->items) return;
    mw_scpy(w->items[part].label, sizeof(w->items[part].label),
            text ? text : "");
}

void mw_date_set(mw_widget_t *w, int year, int month, int day)
{
    int dim;
    if (!w) return;
    while (month < 1) { month += 12; year--; }
    while (month > 12) { month -= 12; year++; }
    dim = mw_date_days_in_month(year, month);
    if (day < 1) day = 1;
    if (day > dim) day = dim;
    w->year = year;
    w->month = month;
    w->day = day;
}

void mw_ip_set(mw_widget_t *w, int a, int b, int c, int d)
{
    if (!w) return;
    w->ip[0] = mw_i_clamp(a, 0, 255);
    w->ip[1] = mw_i_clamp(b, 0, 255);
    w->ip[2] = mw_i_clamp(c, 0, 255);
    w->ip[3] = mw_i_clamp(d, 0, 255);
    w->sel_part = 0;
    w->edit_len = 0;
}

void mw_set_image(mw_widget_t *w, const char *path)
{
    if (!w) return;
    mw_scpy(w->image_path, sizeof(w->image_path), path ? path : "");
    w->image_data = 0;
    w->image_w = 0;
    w->image_h = 0;
    w->image_state = 0;
}

int mw_layout_add(mw_widget_t *container, int child_id)
{
    if (!container) return 0;
    if (container->child_count >= MW_MAX_CHILDREN) return 0;
    container->child_ids[container->child_count++] = child_id;
    return 1;
}

void mw_window_client_rect(const mw_widget_t *w, mg_rect_t *out)
{
    if (!out) return;
    out->x = 0;
    out->y = 0;
    out->w = 0;
    out->h = 0;
    if (!w) return;
    out->x = w->rect.x + MW_WINDOW_BORDER;
    out->y = w->rect.y + MW_WINDOW_TITLE_H + MW_WINDOW_BORDER;
    out->w = w->rect.w - 2 * MW_WINDOW_BORDER;
    out->h = w->rect.h - MW_WINDOW_TITLE_H - 2 * MW_WINDOW_BORDER;
    if (out->w < 0) out->w = 0;
    if (out->h < 0) out->h = 0;
}

static int mw_pref_text_w(const mw_context_t *ctx, const char *s)
{
    int cw = (ctx && ctx->cell_w > 0) ? ctx->cell_w : 12;
    return mw_utf8_cells(s ? s : "") * cw;
}

static const mw_widget_t *mw_find_c(const mw_context_t *ctx, int id)
{
    int i;
    if (!ctx) return 0;
    for (i = 0; i < ctx->count; i++) {
        if (ctx->widgets[i].id == id)
            return &ctx->widgets[i];
    }
    return 0;
}

static void mw_measure_depth(const mw_context_t *ctx, const mw_widget_t *w,
                             int *out_w, int *out_h, int depth)
{
    int ch = (ctx && ctx->cell_h > 0) ? ctx->cell_h : 24;
    int wd = 0, ht = 0;

    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!w) return;
    if (depth > 8) {
        wd = w->rect.w > 0 ? w->rect.w : 1;
        ht = w->rect.h > 0 ? w->rect.h : 1;
        goto done;
    }
    switch (w->type) {
    case MW_STATIC: {
        int tw = mw_pref_text_w(ctx, w->text);
        if (w->style == MW_STATIC_FRAME) {
            wd = w->rect.w > 0 ? w->rect.w : 120;
            ht = w->rect.h > 0 ? w->rect.h : 60;
        } else if (w->style == MW_STATIC_ICON) {
            wd = w->text[0] ? 26 + tw + 4 : 24;
            ht = ch > 24 ? ch : 24;
        } else {
            wd = tw + 8;
            ht = ch;
            if (w->rect.w > wd) wd = w->rect.w;
            if (w->rect.h > ht) ht = w->rect.h;
        }
        break;
    }
    case MW_BUTTON:
        wd = mw_pref_text_w(ctx, w->text) + 24;
        if (wd < 40) wd = 40;
        ht = ch + 6;
        if (w->rect.w > wd) wd = w->rect.w;
        if (w->rect.h > ht) ht = w->rect.h;
        break;
    case MW_CHECKBOX:
    case MW_RADIO:
        wd = 16 + 8 + mw_pref_text_w(ctx, w->text) + 4;
        ht = ch;
        if (w->rect.w > wd) wd = w->rect.w;
        if (w->rect.h > ht) ht = w->rect.h;
        break;
    case MW_ICONBUTTON:
        wd = ch + 12;
        if (wd < 40) wd = 40;
        ht = ch + 12;
        if (ht < 36) ht = 36;
        if (w->rect.w > wd) wd = w->rect.w;
        if (w->rect.h > ht) ht = w->rect.h;
        break;
    case MW_ICONTEXTBUTTON:
        if (w->text[0]) {
            wd = 22 + 8 + mw_pref_text_w(ctx, w->text) + 20;
            ht = ch + 8;
        } else {
            wd = ch + 12;
            if (wd < 40) wd = 40;
            ht = ch + 8;
        }
        if (ht < 32) ht = 32;
        if (w->rect.w > wd) wd = w->rect.w;
        if (w->rect.h > ht) ht = w->rect.h;
        break;
    case MW_EDIT:
        wd = mw_pref_text_w(ctx, w->text) + 20;
        if (wd < 120) wd = 120;
        ht = ch + 4;
        if (w->rect.w > wd) wd = w->rect.w;
        if (w->rect.h > ht) ht = w->rect.h;
        break;
    case MW_MULTIEDIT:
        wd = w->rect.w > 0 ? w->rect.w : 360;
        ht = w->rect.h > 0 ? w->rect.h : 200;
        break;
    case MW_MENUBAR: {
        int k;
        wd = 4;
        if (w->items)
            for (k = 0; k < w->count; k++)
                wd += mw_menubar_item_w(ctx, w, k);
        if (wd < 80) wd = 80;
        ht = ch + 4;
        if (w->rect.w > wd) wd = w->rect.w;
        if (w->rect.h > ht) ht = w->rect.h;
        break;
    }
    case MW_MENU:
        wd = mw_menu_total_w(ctx, w);
        ht = mw_menu_total_h(ctx, w);
        if (w->rect.w > wd) wd = w->rect.w;
        if (w->rect.h > ht) ht = w->rect.h;
        break;
    case MW_COMBOBOX:
        wd = mw_pref_text_w(ctx, w->text) + 20 + MW_COMBO_ARROW_W;
        if (wd < 120) wd = 120;
        ht = ch + 4;
        if (w->rect.w > wd) wd = w->rect.w;
        if (w->rect.h > ht) ht = w->rect.h;
        break;
    case MW_IMAGE:
        wd = w->rect.w > 0 ? w->rect.w : 64;
        ht = w->rect.h > 0 ? w->rect.h : 64;
        break;
    case MW_GROUPBOX:
        wd = mw_pref_text_w(ctx, w->text) + 24;
        if (w->rect.w > wd) wd = w->rect.w;
        ht = w->rect.h > 0 ? w->rect.h : 80;
        break;
    case MW_WINDOW: {
        int nbtn = 1; /* закрыть всегда */
        if (w->style & MW_WIN_MAX) nbtn++;
        if (w->style & MW_WIN_MIN) nbtn++;
        wd = 2 * MW_WINDOW_BORDER +
             (w->image_path[0] ? 4 + 16 + 4 : 6) +
             mw_pref_text_w(ctx, w->text) + 8 +
             nbtn * MW_WINDOW_BTN_W +
             (nbtn - 1) * MW_WINDOW_BTN_GAP + MW_WINDOW_BTN_RIGHT;
        if (w->rect.w > wd) wd = w->rect.w;
        ht = w->rect.h > 0 ? w->rect.h : 100;
        break;
    }
    case MW_VLAYOUT:
    case MW_HLAYOUT: {
        int vertical = (w->type == MW_VLAYOUT);
        int pad = w->pad > 0 ? w->pad : 0;
        int gap = w->gap > 0 ? w->gap : 0;
        int layout_visible = (w->flags & MW_F_VISIBLE) != 0;
        int n = 0, total_main = 0, max_cross = 0, i;
        for (i = 0; i < w->child_count && i < MW_MAX_CHILDREN; i++) {
            const mw_widget_t *c = mw_find_c(ctx, w->child_ids[i]);
            int cwd = 0, cht = 0;
            if (!c || c == w) continue;
            if (layout_visible && !(c->flags & MW_F_VISIBLE)) continue;
            if (c->type == MW_SPACER && c->value > 0) {
                if (vertical) {
                    if (c->rect.w > max_cross) max_cross = c->rect.w;
                } else {
                    if (c->rect.h > max_cross) max_cross = c->rect.h;
                }
                n++;
                continue;
            }
            mw_measure_depth(ctx, c, &cwd, &cht, depth + 1);
            if (c->type == MW_SPACER) {
                if (vertical) {
                    cht = c->rect.h > 0 ? c->rect.h : cht;
                    cwd = c->rect.w;
                } else {
                    cwd = c->rect.w > 0 ? c->rect.w : cwd;
                    cht = c->rect.h;
                }
            }
            if (vertical) {
                total_main += cht;
                if (cwd > max_cross) max_cross = cwd;
            } else {
                total_main += cwd;
                if (cht > max_cross) max_cross = cht;
            }
            n++;
        }
        if (n > 1) total_main += gap * (n - 1);
        if (vertical) {
            wd = max_cross + 2 * pad;
            ht = total_main + 2 * pad;
        } else {
            wd = total_main + 2 * pad;
            ht = max_cross + 2 * pad;
        }
        break;
    }
    default:
        wd = w->rect.w > 0 ? w->rect.w : 100;
        ht = w->rect.h > 0 ? w->rect.h : ch;
        break;
    }
done:
    if (wd < 1) wd = 1;
    if (ht < 1) ht = 1;
    if (out_w) *out_w = wd;
    if (out_h) *out_h = ht;
}

void mw_widget_preferred_size(const mw_context_t *ctx, const mw_widget_t *w,
                              int *out_w, int *out_h)
{
    mw_measure_depth(ctx, w, out_w, out_h, 0);
}

static void mw_layout_apply_depth(mw_context_t *ctx, mw_widget_t *layout,
                                  int depth)
{
    mw_widget_t *kids[MW_MAX_CHILDREN];
    int flex[MW_MAX_CHILDREN];
    int sizes[MW_MAX_CHILDREN];
    int i, nvis, vertical, content_x, content_y, inner_w, inner_h;
    int used = 0, flex_total = 0, rem, pos, pad, gap;
    if (!ctx || !layout || depth > 8) return;
    if (layout->type != MW_VLAYOUT && layout->type != MW_HLAYOUT) return;
    vertical = (layout->type == MW_VLAYOUT);
    pad = layout->pad > 0 ? layout->pad : 0;
    gap = layout->gap > 0 ? layout->gap : 0;
    content_x = layout->rect.x + pad;
    content_y = layout->rect.y + pad;
    inner_w = layout->rect.w - 2 * pad;
    inner_h = layout->rect.h - 2 * pad;
    if (inner_w < 1) inner_w = 1;
    if (inner_h < 1) inner_h = 1;
    nvis = 0;
    for (i = 0; i < layout->child_count && i < MW_MAX_CHILDREN; i++) {
        mw_widget_t *c = mw_find(ctx, layout->child_ids[i]);
        int pw = 0, ph = 0, sz = 0;
        if (!c || c == layout || !(c->flags & MW_F_VISIBLE)) continue;
        kids[nvis] = c;
        flex[nvis] = (c->type == MW_SPACER && c->value > 0) ? c->value : 0;
        if (flex[nvis] > 0) {
            sz = 0;
            flex_total += flex[nvis];
        } else {
            mw_measure_depth(ctx, c, &pw, &ph, depth + 1);
            if (c->type == MW_SPACER)
                sz = vertical ? (c->rect.h > 0 ? c->rect.h : 0)
                              : (c->rect.w > 0 ? c->rect.w : 0);
            else
                sz = vertical ? ph : pw;
            if (sz < 1) sz = 1;
            used += sz;
        }
        sizes[nvis] = sz;
        nvis++;
    }
    if (nvis > 1) used += gap * (nvis - 1);
    rem = (vertical ? inner_h : inner_w) - used;
    if (rem < 0) rem = 0;
    pos = vertical ? content_y : content_x;
    for (i = 0; i < nvis; i++) {
        mw_widget_t *c = kids[i];
        int size;
        if (flex[i] > 0)
            size = flex_total > 0 ? rem * flex[i] / flex_total : 0;
        else
            size = sizes[i];
        if (size < 1) size = 1;
        if (vertical) {
            c->rect.x = content_x;
            c->rect.w = inner_w;
            c->rect.y = pos;
            c->rect.h = size;
        } else {
            c->rect.y = content_y;
            c->rect.h = inner_h;
            c->rect.x = pos;
            c->rect.w = size;
        }
        if (c->type == MW_VLAYOUT || c->type == MW_HLAYOUT)
            mw_layout_apply_depth(ctx, c, depth + 1);
        pos += size + gap;
    }
}

void mw_layout_apply_widget(mw_context_t *ctx, mw_widget_t *layout)
{
    if (!ctx || !layout) return;
    if (layout->type == MW_VLAYOUT || layout->type == MW_HLAYOUT)
        mw_layout_apply_depth(ctx, layout, 0);
}

void mw_layout_apply(mw_context_t *ctx, int layout_id)
{
    if (!ctx) return;
    mw_layout_apply_widget(ctx, mw_find(ctx, layout_id));
}

static void mw_move_children(mw_context_t *ctx, mw_widget_t *container,
                             int dx, int dy, int depth)
{
    int i;
    if (!ctx || !container || depth > 8) return;
    for (i = 0; i < container->child_count && i < MW_MAX_CHILDREN; i++) {
        mw_widget_t *c = mw_find(ctx, container->child_ids[i]);
        if (!c) continue;
        c->rect.x += dx;
        c->rect.y += dy;
        if (c->type == MW_VLAYOUT || c->type == MW_HLAYOUT)
            mw_layout_apply_depth(ctx, c, 0);
        else if (c->type == MW_WINDOW)
            mw_move_children(ctx, c, dx, dy, depth + 1);
    }
}

/* --- общие помощники событий -------------------------------------------- */

static int mw_pt_in(const mg_rect_t *r, int x, int y)
{
    return r && x >= r->x && y >= r->y &&
           x < r->x + r->w && y < r->y + r->h;
}

static int mw_type_interactive(mw_type_t t)
{
    switch (t) {
    case MW_STATIC:
    case MW_GROUPBOX:
    case MW_PROGRESS:
    case MW_STATUSBAR:
    case MW_IMAGE:
    case MW_VLAYOUT:
    case MW_HLAYOUT:
    case MW_SPACER:
        return 0;
    default:
        return 1;
    }
}

static mw_widget_t *mw_hit(mw_context_t *ctx, int x, int y)
{
    int i;
    if (!ctx) return 0;
    for (i = ctx->count - 1; i >= 0; i--) {
        mw_widget_t *w = &ctx->widgets[i];
        if (!(w->flags & MW_F_VISIBLE)) continue;
        if (w->flags & MW_F_DISABLED) continue;
        if (!mw_type_interactive(w->type)) continue;
        if (mw_pt_in(&w->rect, x, y))
            return w;
    }
    return 0;
}

int mw_cursor_at(const mw_context_t *ctx, int x, int y)
{
    mw_widget_t *w;
    if (!ctx) return MW_CURSOR_ARROW;
    w = mw_hit((mw_context_t *)ctx, x, y);
    if (!w) return MW_CURSOR_ARROW;
    switch (w->type) {
    case MW_EDIT:
    case MW_MULTIEDIT:
    case MW_IPADDRESS:
        return MW_CURSOR_TEXT;
    case MW_MENUBAR:
    case MW_MENU:
        return MW_CURSOR_HAND;
    case MW_BUTTON:
    case MW_CHECKBOX:
    case MW_RADIO:
    case MW_ICONBUTTON:
    case MW_ICONTEXTBUTTON:
    case MW_TOOLBAR:
    case MW_COMBOBOX:
    case MW_TABCONTROL:
    case MW_LISTBOX:
    case MW_LISTVIEW:
    case MW_TREEVIEW:
    case MW_MONTHCAL:
    case MW_DATEPICKER:
    case MW_UPDOWN:
    case MW_HEADER:
    case MW_REBAR:
    case MW_PAGER:
    case MW_ANIMATION:
        return MW_CURSOR_HAND;
    default:
        return MW_CURSOR_ARROW;
    }
}

static mw_widget_t *mw_open_combo(mw_context_t *ctx)
{
    int i;
    for (i = ctx->count - 1; i >= 0; i--) {
        mw_widget_t *w = &ctx->widgets[i];
        if (w->type == MW_COMBOBOX && w->pressed &&
            (w->flags & MW_F_VISIBLE) && !(w->flags & MW_F_DISABLED))
            return w;
    }
    return 0;
}

static mw_widget_t *mw_changed(mw_widget_t *w, unsigned bit)
{
    if (w) w->changed |= bit;
    return w;
}

static void mw_scroll_clamp(mw_widget_t *w, int visible_items)
{
    int rows = mw_list_rows(w);
    int max_top;
    if (visible_items <= 0) {
        w->top = 0;
        return;
    }
    if (rows < 1) rows = 1;
    max_top = visible_items - rows;
    if (max_top < 0) max_top = 0;
    if (w->top > max_top) w->top = max_top;
    if (w->top < 0) w->top = 0;
}

static void mw_combo_pick(mw_widget_t *w, int idx)
{
    if (!w || !w->items || w->count <= 0) return;
    idx = mw_i_clamp(idx, 0, w->count - 1);
    w->selected = idx;
    mw_scpy(w->text, MW_TEXT_MAX, w->items[idx].label);
    w->text_len = mw_slen(w->text);
    w->cursor = w->text_len;
}

static void mw_combo_ensure_top(mw_widget_t *w)
{
    int rows = mw_combo_rows(w);
    int max_top;
    if (w->selected < w->top) w->top = w->selected;
    if (w->selected >= w->top + rows) w->top = w->selected - rows + 1;
    max_top = w->count - rows;
    if (max_top < 0) max_top = 0;
    w->top = mw_i_clamp(w->top, 0, max_top);
}

static int mw_edit_cursor_from_x(const mw_context_t *ctx,
                                 const mw_widget_t *w, int x)
{
    int cell = ctx->cell_w > 0 ? ctx->cell_w : 12;
    int target = (x - w->rect.x - 4) / cell;
    int pos = 0, cells = 0;
    if (target < 0) target = 0;
    while (pos < w->text_len && cells < target) {
        pos = mw_next_pos(w->text, w->text_len, pos);
        cells++;
    }
    return pos;
}

/* --- MW_MULTIEDIT: многострочный редактор ------------------------------- */

static char *mw_me_buf(mw_widget_t *w)
{
    if (!w) return 0;
    return w->buf ? w->buf : w->text;
}

static const char *mw_me_cbuf(const mw_widget_t *w)
{
    if (!w) return 0;
    return w->buf ? w->buf : w->text;
}

static int mw_me_cap(const mw_widget_t *w)
{
    if (!w) return 0;
    return w->buf ? w->buf_cap : MW_TEXT_MAX;
}

static int mw_me_len(const mw_widget_t *w)
{
    int n;
    if (!w) return 0;
    n = w->text_len;
    if (n < 0) n = 0;
    if (n > mw_me_cap(w)) n = mw_me_cap(w);
    return n;
}

static int mw_me_line_start(const char *s, int len, int pos)
{
    if (!s) return 0;
    if (pos > len) pos = len;
    if (pos < 0) pos = 0;
    while (pos > 0 && s[pos - 1] != '\n') pos--;
    return pos;
}

static int mw_me_line_end(const char *s, int len, int pos)
{
    if (!s) return 0;
    if (pos < 0) pos = 0;
    while (pos < len && s[pos] != '\n') pos++;
    return pos;
}

static int mw_me_line_count_buf(const char *s, int len)
{
    int i, n = 1;
    if (!s) return 1;
    for (i = 0; i < len; i++)
        if (s[i] == '\n') n++;
    return n;
}

static int mw_me_next_col(int col, uint32_t cp)
{
    if (cp == '\t')
        return (col / MW_TAB_COLS + 1) * MW_TAB_COLS;
    return col + 1;
}

static void mw_me_line_col(const char *s, int len, int pos,
                           int *line, int *col)
{
    int i = 0, l = 0, c = 0;
    if (!s) { if (line) *line = 0; if (col) *col = 0; return; }
    if (pos > len) pos = len;
    if (pos < 0) pos = 0;
    while (i < pos) {
        uint32_t cp = 0;
        int step = mw_utf8_decode(s, len, i, &cp);
        if (step < 1) step = 1;
        if (cp == '\n') { l++; c = 0; }
        else c = mw_me_next_col(c, cp);
        i += step;
    }
    if (line) *line = l;
    if (col) *col = c;
}

static int mw_me_max_cols(const mw_widget_t *w)
{
    const char *s = mw_me_cbuf(w);
    int len = mw_me_len(w), i = 0, col = 0, maxc = 0;
    while (i < len) {
        uint32_t cp = 0;
        int step = mw_utf8_decode(s, len, i, &cp);
        if (step < 1) step = 1;
        if (cp == '\n') {
            if (col > maxc) maxc = col;
            col = 0;
        } else {
            col = mw_me_next_col(col, cp);
        }
        i += step;
    }
    if (col > maxc) maxc = col;
    return maxc;
}

static int mw_me_pos_at_line_col(const char *s, int len, int line,
                                 int target)
{
    int i = 0, l = 0;
    if (!s) return 0;
    if (line < 0) line = 0;
    while (i <= len) {
        int start = i;
        int end = mw_me_line_end(s, len, i);
        if (l == line) {
            int pos = start, col = 0;
            while (pos < end) {
                uint32_t cp = 0;
                int step = mw_utf8_decode(s, len, pos, &cp);
                int next;
                if (step < 1) step = 1;
                next = mw_me_next_col(col, cp);
                if (target < next) return pos;
                col = next;
                pos += step;
            }
            return end;
        }
        if (end >= len) break;
        i = end + 1;
        l++;
    }
    return len;
}

static int mw_me_remove_range(mw_widget_t *w, int from, int to)
{
    char *s = mw_me_buf(w);
    int len = mw_me_len(w), i;
    if (!s) return 0;
    if (from < 0) from = 0;
    if (to > len) to = len;
    if (to <= from) return 0;
    for (i = to; i < len; i++)
        s[from + (i - to)] = s[i];
    len -= to - from;
    if (len < mw_me_cap(w)) s[len] = '\0';
    w->text_len = len;
    if (w->cursor >= to) w->cursor -= to - from;
    else if (w->cursor > from) w->cursor = from;
    if (w->sel_anchor >= to) w->sel_anchor -= to - from;
    else if (w->sel_anchor > from) w->sel_anchor = from;
    return 1;
}

static int mw_me_insert_bytes(mw_widget_t *w, int pos, const char *data, int n)
{
    char *s = mw_me_buf(w);
    int len = mw_me_len(w), cap = mw_me_cap(w), i;
    if (!s || !data || n <= 0 || pos < 0) return 0;
    if (pos > len) pos = len;
    if (len + n >= cap) return 0;
    for (i = len; i > pos; i--)
        s[i + n - 1] = s[i - 1];
    for (i = 0; i < n; i++)
        s[pos + i] = data[i];
    len += n;
    s[len] = '\0';
    w->text_len = len;
    w->cursor = pos + n;
    return 1;
}

int mw_multiedit_selection(const mw_widget_t *w, int *lo, int *hi)
{
    int a, b, len;
    if (!w) return 0;
    len = mw_me_len(w);
    if (!w->sel_active) {
        if (lo) *lo = w->cursor;
        if (hi) *hi = w->cursor;
        return 0;
    }
    a = mw_i_clamp(w->sel_anchor, 0, len);
    b = mw_i_clamp(w->cursor, 0, len);
    if (a > b) { int t = a; a = b; b = t; }
    if (lo) *lo = a;
    if (hi) *hi = b;
    return b > a;
}

int mw_multiedit_delete_selection(mw_widget_t *w)
{
    int lo, hi;
    if (!w || (w->flags & MW_F_READONLY)) return 0;
    if (!mw_multiedit_selection(w, &lo, &hi)) {
        w->sel_active = 0;
        return 0;
    }
    if (!mw_me_remove_range(w, lo, hi)) return 0;
    w->sel_active = 0;
    w->goal_col = -1;
    return 1;
}

int mw_multiedit_insert(mw_widget_t *w, const char *data, int len)
{
    if (!w || !data || len <= 0 || (w->flags & MW_F_READONLY)) return 0;
    if (w->sel_active)
        (void)mw_multiedit_delete_selection(w);
    if (!mw_me_insert_bytes(w, w->cursor, data, len)) return 0;
    w->sel_active = 0;
    w->goal_col = -1;
    return 1;
}

int mw_multiedit_copy(const mw_widget_t *w, char *out, int cap)
{
    int lo, hi, n, i;
    const char *s;
    if (!w || !out || cap <= 0) return 0;
    if (!mw_multiedit_selection(w, &lo, &hi)) return 0;
    s = mw_me_cbuf(w);
    n = hi - lo;
    if (n > cap - 1) n = cap - 1;
    for (i = 0; i < n; i++) out[i] = s[lo + i];
    out[n] = '\0';
    return n;
}

void mw_multiedit_select_all(mw_widget_t *w)
{
    int len;
    if (!w) return;
    len = mw_me_len(w);
    w->sel_anchor = 0;
    w->cursor = len;
    w->sel_active = (len > 0);
    w->goal_col = -1;
}

int mw_multiedit_line_count(const mw_widget_t *w)
{
    return mw_me_line_count_buf(mw_me_cbuf(w), mw_me_len(w));
}

void mw_multiedit_bind(mw_widget_t *w, char *buf, int cap, int len)
{
    if (!w) return;
    w->buf = buf;
    w->buf_cap = cap > 0 ? cap : 0;
    if (len < 0) len = 0;
    if (len > w->buf_cap) len = w->buf_cap;
    if (w->buf && w->buf_cap > 0 && len < w->buf_cap) w->buf[len] = '\0';
    w->text_len = len;
    w->cursor = 0;
    w->sel_anchor = 0;
    w->sel_active = 0;
    w->scroll_x = 0;
    w->scroll_y = 0;
    w->goal_col = -1;
}

void mw_multiedit_set_length(mw_widget_t *w, int len)
{
    int cap;
    if (!w) return;
    cap = mw_me_cap(w);
    if (len < 0) len = 0;
    if (len > cap) len = cap;
    w->text_len = len;
    if (w->cursor > len) w->cursor = len;
    if (w->cursor < 0) w->cursor = 0;
    if (w->sel_anchor > len) w->sel_anchor = len;
    if (w->sel_anchor < 0) w->sel_anchor = 0;
}

void mw_multiedit_ensure_visible(mw_context_t *ctx, mw_widget_t *w)
{
    int ch = (ctx && ctx->cell_h > 0) ? ctx->cell_h : 24;
    int cw = (ctx && ctx->cell_w > 0) ? ctx->cell_w : 12;
    int rows, cols, line = 0, col = 0, total, max_y;
    if (!w) return;
    rows = (w->rect.h - 4) / ch;
    if (rows < 1) rows = 1;
    cols = (w->rect.w - 8) / cw;
    if (cols < 1) cols = 1;
    total = mw_multiedit_line_count(w);
    mw_me_line_col(mw_me_cbuf(w), mw_me_len(w), w->cursor, &line, &col);
    if (line < w->scroll_y) w->scroll_y = line;
    if (line >= w->scroll_y + rows) w->scroll_y = line - rows + 1;
    max_y = total > rows ? total - rows : 0;
    if (w->scroll_y > max_y) w->scroll_y = max_y;
    if (w->scroll_y < 0) w->scroll_y = 0;
    if (col < w->scroll_x) w->scroll_x = col;
    if (col >= w->scroll_x + cols) w->scroll_x = col - cols + 1;
    if (w->scroll_x < 0) w->scroll_x = 0;
}

void mw_multiedit_sync_scroll(mw_context_t *ctx, mw_widget_t *w)
{
    int ch = (ctx && ctx->cell_h > 0) ? ctx->cell_h : 24;
    int cw = (ctx && ctx->cell_w > 0) ? ctx->cell_w : 12;
    int rows, cols, lines, maxcols;
    mw_widget_t *vsb, *hsb;
    if (!ctx || !w) return;
    rows = (w->rect.h - 4) / ch;
    if (rows < 1) rows = 1;
    cols = (w->rect.w - 8) / cw;
    if (cols < 1) cols = 1;
    lines = mw_multiedit_line_count(w);
    maxcols = mw_me_max_cols(w);
    if (w->vscroll_id >= 0) {
        vsb = mw_find(ctx, w->vscroll_id);
        if (vsb) {
            int maxy = lines > rows ? lines - rows : 0;
            if (w->scroll_y > maxy) w->scroll_y = maxy;
            if (w->scroll_y < 0) w->scroll_y = 0;
            vsb->minv = 0;
            vsb->maxv = maxy;
            vsb->page = rows;
            vsb->value = w->scroll_y;
        }
    }
    if (w->hscroll_id >= 0) {
        hsb = mw_find(ctx, w->hscroll_id);
        if (hsb) {
            int maxx = maxcols > cols ? maxcols - cols : 0;
            if (w->scroll_x > maxx) w->scroll_x = maxx;
            if (w->scroll_x < 0) w->scroll_x = 0;
            hsb->minv = 0;
            hsb->maxv = maxx;
            hsb->page = cols;
            hsb->value = w->scroll_x;
        }
    }
}

static int mw_multiedit_insert_cp(mw_widget_t *w, uint32_t cp)
{
    char tmp[4];
    int n = mw_utf8_encode(cp, tmp);
    return mw_multiedit_insert(w, tmp, n);
}

static void mw_me_cursor_from_point(mw_context_t *ctx, mw_widget_t *w,
                                    int x, int y)
{
    int cw = (ctx && ctx->cell_w > 0) ? ctx->cell_w : 12;
    int ch = (ctx && ctx->cell_h > 0) ? ctx->cell_h : 24;
    int px = x - (w->rect.x + 4);
    int py = y - (w->rect.y + 2);
    int row, col, line, total;
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    row = py / ch;
    col = px / cw;
    line = w->scroll_y + row;
    total = mw_multiedit_line_count(w);
    if (line >= total) line = total > 0 ? total - 1 : 0;
    if (line < 0) line = 0;
    col += w->scroll_x;
    w->cursor = mw_me_pos_at_line_col(mw_me_cbuf(w), mw_me_len(w),
                                      line, col);
    w->goal_col = -1;
}

static void mw_date_part_add(mw_widget_t *w, int dir)
{
    int y = w->year, m = w->month, d = w->day;
    if (w->sel_part == 0) mw_date_add_days(&y, &m, &d, dir);
    else if (w->sel_part == 1) mw_date_add_months(&y, &m, &d, dir);
    else mw_date_add_months(&y, &m, &d, dir * 12);
    w->year = y;
    w->month = m;
    w->day = d;
}

static void mw_track_set_pos(mw_widget_t *w, int x, int y)
{
    int range = w->maxv - w->minv;
    int v;
    if (range <= 0) { w->value = w->minv; return; }
    if (w->vertical) {
        int len = w->rect.h - 2 * MW_TRACK_PAD - MW_TRACK_THUMB;
        int p = y - (w->rect.y + MW_TRACK_PAD) - MW_TRACK_THUMB / 2;
        if (len < 1) len = 1;
        p = mw_i_clamp(p, 0, len);
        v = w->minv + p * range / len;
    } else {
        int len = w->rect.w - 2 * MW_TRACK_PAD - MW_TRACK_THUMB;
        int p = x - (w->rect.x + MW_TRACK_PAD) - MW_TRACK_THUMB / 2;
        if (len < 1) len = 1;
        p = mw_i_clamp(p, 0, len);
        v = w->minv + p * range / len;
    }
    w->value = mw_i_clamp(v, w->minv, w->maxv);
}

static void mw_sb_set_drag(mw_widget_t *w, int x, int y)
{
    int arrow, track_pos, track_len, thumb_pos, thumb_len;
    int range = w->maxv - w->minv;
    int full, span, pos, v;
    mw_sb_geometry(w, &arrow, &track_pos, &track_len, &thumb_pos, &thumb_len);
    (void)arrow;
    full = w->vertical ? w->rect.h : w->rect.w;
    (void)full;
    if (range <= 0) { w->value = w->minv; return; }
    span = track_len - thumb_len;
    if (span < 1) span = 1;
    pos = (w->vertical ? y : x) - (w->vertical ? w->drag_y : w->drag_x);
    pos = mw_i_clamp(pos, track_pos, track_pos + track_len - thumb_len);
    v = w->minv + (pos - track_pos) * range / span;
    w->value = mw_i_clamp(v, w->minv, w->maxv);
}

static void mw_ensure_selected_visible(mw_widget_t *w)
{
    int rows = mw_list_rows(w);
    int max_top = w->count - rows;
    if (max_top < 0) max_top = 0;
    if (w->selected < w->top) w->top = w->selected;
    if (w->selected >= w->top + rows) w->top = w->selected - rows + 1;
    w->top = mw_i_clamp(w->top, 0, max_top);
}

static void mw_tree_ensure_visible(mw_widget_t *w)
{
    int vis[MW_MAX_WIDGETS];
    int n, i, pos = -1, rows = mw_list_rows(w);
    n = mw_tree_visible(w, vis, MW_MAX_WIDGETS);
    for (i = 0; i < n; i++) {
        if (vis[i] == w->selected) { pos = i; break; }
    }
    if (pos < 0) return;
    if (pos < w->top) w->top = pos;
    if (pos >= w->top + rows) w->top = pos - rows + 1;
    if (w->top < 0) w->top = 0;
    if (n > rows) {
        if (w->top > n - rows) w->top = n - rows;
    } else {
        w->top = 0;
    }
}

static int mw_tree_has_children(const mw_widget_t *w, int idx)
{
    if (!w->items || idx < 0 || idx + 1 >= w->count) return 0;
    return w->items[idx + 1].level > w->items[idx].level;
}

static void mw_toolbar_pick_w(const mw_context_t *ctx, const mw_widget_t *w,
                              int x, int *idx, int *ix, int *iw)
{
    int i, cur = w->rect.x + 2;
    *idx = -1;
    *ix = cur;
    *iw = 0;
    if (!w->items) return;
    for (i = 0; i < w->count; i++) {
        int iw2 = mw_toolbar_item_w(ctx, &w->items[i]);
        if (x >= cur && x < cur + iw2) {
            *idx = i;
            *ix = cur;
            *iw = iw2;
            return;
        }
        cur += iw2 + 2;
        if (cur > w->rect.x + w->rect.w) break;
    }
}

static void mw_updown_sync(mw_context_t *ctx, mw_widget_t *w)
{
    mw_widget_t *b;
    char buf[16];
    if (!ctx || w->buddy_id < 0) return;
    b = mw_find(ctx, w->buddy_id);
    if (!b || b->type != MW_EDIT) return;
    mw_fmt_int(buf, sizeof(buf), w->value);
    mw_scpy(b->text, MW_TEXT_MAX, buf);
    b->text_len = mw_slen(b->text);
    b->cursor = b->text_len;
    b->changed |= MW_CH_TEXT;
}

/* --- указатель ----------------------------------------------------------- */

static mw_widget_t *mw_ev_down(mw_context_t *ctx, const mw_input_t *in)
{
    mw_widget_t *open, *w, *changed = 0;
    int x = in->x, y = in->y;
    ctx->px = x;
    ctx->py = y;
    ctx->mouse_down = 1;
    /* ПКМ (button == 2) — контекстное меню приложения, виджет не нажимаем. */
    if (in->button == 2) {
        ctx->mouse_down = 0;
        return changed;
    }

    open = mw_open_combo(ctx);
    if (open) {
        mg_rect_t dr;
        mw_combo_drop_rect(open, &dr);
        if (mw_pt_in(&dr, x, y)) {
            int row = (y - dr.y) / MW_ROW_H;
            int idx = open->top + row;
            if (row >= 0 && row < mw_combo_rows(open) &&
                idx >= 0 && idx < open->count) {
                mw_combo_pick(open, idx);
                open->changed |= MW_CH_SELECT | MW_CH_TEXT | MW_CH_OPEN;
            } else {
                open->changed |= MW_CH_OPEN;
            }
            open->pressed = 0;
            return open;
        }
        if (mw_pt_in(&open->rect, x, y)) {
            open->pressed = 0;
            open->changed |= MW_CH_OPEN;
            return open;
        }
        open->pressed = 0;
        open->changed |= MW_CH_OPEN;
        changed = open;
    }

    w = mw_hit(ctx, x, y);
    if (!w) {
        mw_ctx_focus_ptr(ctx, 0);
        ctx->active = 0;
        return changed;
    }
    mw_ctx_focus_ptr(ctx, w);
    ctx->active = 0;

    switch (w->type) {
    case MW_BUTTON:
    case MW_ICONBUTTON:
    case MW_ICONTEXTBUTTON:
        w->pressed = 1;
        w->drag_active = 1;
        ctx->active = w;
        return changed ? changed : w;
    case MW_WINDOW: {
        int btn = mw_window_btn_at(w, x, y);
        if (btn) {
            w->selected = btn;
            if (btn == MW_WINDOW_BTN_CLOSE)
                w->changed |= MW_CH_CLOSE | MW_CH_WINDOW;
            else
                w->changed |= MW_CH_WINDOW;
            return w;
        }
        if (y >= w->rect.y + MW_WINDOW_BORDER &&
            y < w->rect.y + MW_WINDOW_BORDER + MW_WINDOW_TITLE_H) {
            w->drag_active = 1;
            w->drag_x = x - w->rect.x;
            w->drag_y = y - w->rect.y;
            w->selected = 0;
            ctx->active = w;
            return changed ? changed : w;
        }
        /* Клиентская область: дети окна (если есть) уже обработаны
         * hit-testing'ом выше по списку виджетов. */
        return changed ? changed : w;
    }
    case MW_CHECKBOX:
        w->checked = !w->checked;
        return mw_changed(w, MW_CH_CHECK);
    case MW_RADIO: {
        int i;
        for (i = 0; i < ctx->count; i++) {
            mw_widget_t *o = &ctx->widgets[i];
            if (o->type == MW_RADIO && o->group == w->group)
                o->checked = 0;
        }
        w->checked = 1;
        return mw_changed(w, MW_CH_CHECK);
    }
    case MW_EDIT:
        if (w->flags & MW_F_READONLY) return changed ? changed : w;
        w->cursor = mw_edit_cursor_from_x(ctx, w, x);
        w->drag_active = 1;
        return changed ? changed : w;
    case MW_MULTIEDIT:
        if (w->flags & MW_F_READONLY) return changed ? changed : w;
        mw_me_cursor_from_point(ctx, w, x, y);
        w->sel_anchor = w->cursor;
        w->sel_active = 0;
        w->goal_col = -1;
        w->drag_active = 1;
        ctx->active = w;
        return changed ? changed : w;
    case MW_MENUBAR: {
        int i, ix = w->rect.x + 2;
        if (!w->items) return changed ? changed : w;
        for (i = 0; i < w->count; i++) {
            int iw = mw_menubar_item_w(ctx, w, i);
            if (x >= ix && x < ix + iw) {
                w->selected = i;
                return mw_changed(w, MW_CH_CLICK | MW_CH_SELECT);
            }
            ix += iw;
        }
        return changed ? changed : w;
    }
    case MW_MENU: {
        int i, ry = w->rect.y + 2;
        if (!w->items) return changed ? changed : w;
        for (i = 0; i < w->count; i++) {
            int ih = mw_menu_item_h(ctx, &w->items[i]);
            if (y >= ry && y < ry + ih) {
                if (!(w->items[i].flags &
                      (MW_ITEM_SEPARATOR | MW_ITEM_DISABLED))) {
                    w->selected = i;
                    return mw_changed(w, MW_CH_CLICK | MW_CH_SELECT);
                }
                return changed ? changed : w;
            }
            ry += ih;
        }
        return changed ? changed : w;
    }
    case MW_COMBOBOX: {
        int arrow_x = w->rect.x + w->rect.w - MW_COMBO_ARROW_W;
        int editable_addr = (w->style & MW_COMBO_ADDRESS) != 0 &&
                            !(w->flags & MW_F_READONLY);
        if (!editable_addr || x >= arrow_x) {
            if (!w->pressed) {
                w->pressed = 1;
                w->top = 0;
                if (w->selected >= 0) {
                    int rows = mw_combo_rows(w);
                    if (w->selected >= rows)
                        w->top = w->selected - rows + 1;
                }
                return mw_changed(w, MW_CH_OPEN);
            }
            w->pressed = 0;
            return mw_changed(w, MW_CH_OPEN);
        }
        /* Клик по тексту редактируемой адресной строки — позиционируем
         * курсор, не открывая выпадающий список томов. */
        {
            int off = (w->style & MW_COMBO_ADDRESS) ? 20 : 0;
            w->cursor = mw_edit_cursor_from_x(ctx, w, x - off);
            w->pressed = 0;
            w->drag_active = 0;
            return changed ? changed : w;
        }
    }
    case MW_LISTBOX: {
        int row = (y - w->rect.y - 2) / MW_ROW_H + w->top;
        w->drag_active = 1;
        if (row >= 0 && row < w->count && row != w->selected) {
            w->selected = row;
            return mw_changed(w, MW_CH_SELECT);
        }
        return changed ? changed : w;
    }
    case MW_SCROLLBAR: {
        int arrow, track_pos, track_len, thumb_pos, thumb_len;
        int along = w->vertical ? y : x;
        int rel, a0;
        int step = 1;
        mw_sb_geometry(w, &arrow, &track_pos, &track_len,
                       &thumb_pos, &thumb_len);
        a0 = w->vertical ? w->rect.y : w->rect.x;
        rel = along - a0;
        if (rel >= 0 && rel < arrow) {
            w->value = mw_i_clamp(w->value - step, w->minv, w->maxv);
            return mw_changed(w, MW_CH_VALUE | MW_CH_SCROLL);
        }
        if (rel >= (w->vertical ? w->rect.h : w->rect.w) - arrow) {
            w->value = mw_i_clamp(w->value + step, w->minv, w->maxv);
            return mw_changed(w, MW_CH_VALUE | MW_CH_SCROLL);
        }
        if (along >= thumb_pos && along < thumb_pos + thumb_len) {
            w->drag_active = 1;
            w->drag_index = 1;
            if (w->vertical) w->drag_y = y - thumb_pos;
            else w->drag_x = x - thumb_pos;
            ctx->active = w;
            return changed ? changed : w;
        }
        /* клик по треку — страница */
        {
            int pg = w->page > 0 ? w->page : 1;
            if (along < thumb_pos)
                w->value = mw_i_clamp(w->value - pg, w->minv, w->maxv);
            else
                w->value = mw_i_clamp(w->value + pg, w->minv, w->maxv);
            return mw_changed(w, MW_CH_VALUE | MW_CH_SCROLL);
        }
    }
    case MW_TRACKBAR: {
        int tx, ty, tw, th;
        mw_track_thumb_rect(w, &tx, &ty, &tw, &th);
        if (x >= tx && x < tx + tw && y >= ty && y < ty + th) {
            w->drag_active = 1;
            ctx->active = w;
            return changed ? changed : w;
        }
        mw_track_set_pos(w, x, y);
        w->drag_active = 1;
        ctx->active = w;
        return mw_changed(w, MW_CH_VALUE);
    }
    case MW_TREEVIEW: {
        int vis[MW_MAX_WIDGETS];
        int rows = mw_list_rows(w);
        int n = mw_tree_visible(w, vis, MW_MAX_WIDGETS);
        int row = (y - w->rect.y - 2) / MW_ROW_H + w->top;
        if (row >= 0 && row < n && row < w->top + rows) {
            int idx = vis[row];
            mw_item_t *it = &w->items[idx];
            int ex = w->rect.x + 4 + it->level * 12;
            if (x >= ex && x < ex + 12 && mw_tree_has_children(w, idx)) {
                it->expanded = !it->expanded;
                w->selected = idx;
                mw_tree_ensure_visible(w);
                return mw_changed(w, MW_CH_SELECT);
            }
            if (w->selected != idx) {
                w->selected = idx;
                return mw_changed(w, MW_CH_SELECT);
            }
        }
        return changed ? changed : w;
    }
    case MW_LISTVIEW: {
        int row = (y - w->rect.y - 2) / MW_ROW_H + w->top;
        w->drag_active = 1;
        if (row >= 0 && row < w->count && row != w->selected) {
            w->selected = row;
            return mw_changed(w, MW_CH_SELECT);
        }
        return changed ? changed : w;
    }
    case MW_TABCONTROL: {
        int i, cur = w->rect.x + 2;
        if (!w->items) return changed ? changed : w;
        for (i = 0; i < w->count; i++) {
            int tw = mw_tab_width(ctx, w, i);
            if (x >= cur && x < cur + tw) {
                if (i != w->selected) {
                    w->selected = i;
                    return mw_changed(w, MW_CH_TAB);
                }
                return changed ? changed : w;
            }
            cur += tw;
        }
        return changed ? changed : w;
    }
    case MW_TOOLBAR: {
        int idx, ix, iw;
        mw_toolbar_pick_w(ctx, w, x, &idx, &ix, &iw);
        (void)ix; (void)iw;
        if (idx >= 0 && w->items && !mw_toolbar_is_sep(&w->items[idx])) {
            w->selected = idx;
            w->pressed = 1;
            w->drag_active = 1;
            w->drag_index = idx;
            ctx->active = w;
            return changed ? changed : w;
        }
        return changed ? changed : w;
    }
    case MW_DATEPICKER: {
        int spin_x = w->rect.x + w->rect.w - MW_DP_SPIN_W;
        if (x >= spin_x) {
            int up = y < w->rect.y + w->rect.h / 2;
            mw_date_part_add(w, up ? 1 : -1);
            return mw_changed(w, MW_CH_DATE);
        }
        {
            int cell = ctx->cell_w > 0 ? ctx->cell_w : 12;
            int ci = (x - w->rect.x - 4) / cell;
            if (ci <= 1) w->sel_part = 0;
            else if (ci <= 4) w->sel_part = 1;
            else w->sel_part = 2;
        }
        return changed ? changed : w;
    }
    case MW_MONTHCAL: {
        int hdr_h, wd_h, row_h, col_w;
        int dx, dy, col, row, off, dom;
        mw_cal_geom(w, &hdr_h, &wd_h, &row_h, &col_w);
        if (y < w->rect.y + hdr_h) {
            if (x < w->rect.x + 24) {
                mw_date_add_months(&w->year, &w->month, &w->day, -1);
                return mw_changed(w, MW_CH_DATE);
            }
            if (x >= w->rect.x + w->rect.w - 24) {
                mw_date_add_months(&w->year, &w->month, &w->day, 1);
                return mw_changed(w, MW_CH_DATE);
            }
            return changed ? changed : w;
        }
        dy = y - w->rect.y - hdr_h - wd_h;
        if (dy < 0) return changed ? changed : w;
        dx = x - w->rect.x;
        col = dx / col_w;
        row = dy / row_h;
        if (col < 0 || col > 6 || row < 0 || row > 5)
            return changed ? changed : w;
        off = mw_date_weekday(w->year, w->month, 1);
        dom = row * 7 + col - off + 1;
        if (dom >= 1 && dom <= mw_date_days_in_month(w->year, w->month)) {
            if (dom != w->day) {
                w->day = dom;
                return mw_changed(w, MW_CH_DATE);
            }
        }
        return changed ? changed : w;
    }
    case MW_UPDOWN: {
        int up = y < w->rect.y + w->rect.h / 2;
        w->value = mw_i_clamp(w->value + (up ? 1 : -1), w->minv, w->maxv);
        mw_updown_sync(ctx, w);
        return mw_changed(w, MW_CH_VALUE);
    }
    case MW_HEADER: {
        int i;
        if (!w->items) return changed ? changed : w;
        for (i = 0; i < w->count; i++) {
            int cx, cw;
            mw_header_col(w, i, &cx, &cw);
            if (x >= cx && x < cx + cw) {
                if (w->selected == i) w->sort_dir = !w->sort_dir;
                else { w->selected = i; w->sort_dir = 0; }
                return mw_changed(w, MW_CH_SELECT);
            }
        }
        return changed ? changed : w;
    }
    case MW_REBAR: {
        int i;
        if (!w->items) return changed ? changed : w;
        for (i = 0; i < w->count; i++) {
            int bx = mw_rebar_band_x(w, i);
            int bw = mw_rebar_band_w(&w->items[i]);
            if (x >= bx && x < bx + bw) {
                w->selected = i;
                w->drag_active = 1;
                w->drag_index = i;
                w->drag_x = x;
                w->drag_y = y;
                ctx->active = w;
                return mw_changed(w, MW_CH_SELECT);
            }
        }
        return changed ? changed : w;
    }
    case MW_PAGER: {
        int v = w->value;
        if (x < w->rect.x + 20) v--;
        else if (x >= w->rect.x + w->rect.w - 20) v++;
        v = mw_i_clamp(v, 0, w->count > 0 ? w->count - 1 : 0);
        if (v != w->value) {
            w->value = v;
            return mw_changed(w, MW_CH_PAGER);
        }
        return changed ? changed : w;
    }
    case MW_ANIMATION:
        w->playing = !w->playing;
        return mw_changed(w, MW_CH_ANIM);
    case MW_HOTKEY:
        return changed ? changed : w;
    case MW_IPADDRESS: {
        int i;
        for (i = 0; i < 4; i++) {
            int bx = mw_ip_box_x(ctx, w, i);
            int bw = mw_ip_box_w(ctx, w);
            if (x >= bx && x < bx + bw) {
                if (w->sel_part != i)
                    w->edit_len = 0;
                w->sel_part = i;
                break;
            }
        }
        return changed ? changed : w;
    }
    case MW_MDI_CLIENT: {
        int i, hit = -1;
        int act = w->selected;
        if (w->items && act >= 0 && act < w->count &&
            !(w->items[act].flags & MW_ITEM_HIDDEN)) {
            mw_item_t *it = &w->items[act];
            mg_rect_t r;
            r.x = w->rect.x + it->x;
            r.y = w->rect.y + it->y;
            r.w = it->w;
            r.h = it->h;
            if (mw_pt_in(&r, x, y)) hit = act;
        }
        for (i = w->count - 1; i >= 0 && hit < 0; i--) {
            mw_item_t *it;
            mg_rect_t r;
            if (i == act) continue;
            it = &w->items[i];
            if (it->flags & MW_ITEM_HIDDEN) continue;
            r.x = w->rect.x + it->x;
            r.y = w->rect.y + it->y;
            r.w = it->w;
            r.h = it->h;
            if (mw_pt_in(&r, x, y)) hit = i;
        }
        if (hit >= 0) {
            mw_item_t *it = &w->items[hit];
            int title_y = w->rect.y + it->y;
            int close_x = w->rect.x + it->x + it->w - MW_MDI_CLOSE_W;
            if (w->selected != hit) {
                w->selected = hit;
                w->changed |= MW_CH_MDI;
            }
            if (x >= close_x && y >= title_y &&
                y < title_y + MW_MDI_TITLE_H) {
                it->flags |= MW_ITEM_HIDDEN;
                /* выбрать следующее видимое окно */
                {
                    int k;
                    w->selected = -1;
                    for (k = w->count - 1; k >= 0; k--) {
                        if (!(w->items[k].flags & MW_ITEM_HIDDEN)) {
                            w->selected = k;
                            break;
                        }
                    }
                }
                return mw_changed(w, MW_CH_MDI);
            }
            if (y >= title_y && y < title_y + MW_MDI_TITLE_H) {
                w->drag_active = 1;
                w->drag_index = hit;
                w->drag_x = x - (w->rect.x + it->x);
                w->drag_y = y - (w->rect.y + it->y);
                ctx->active = w;
            }
            return changed ? changed : w;
        }
        return changed ? changed : w;
    }
    default:
        return changed ? changed : w;
    }
}

static mw_widget_t *mw_ev_up(mw_context_t *ctx, const mw_input_t *in)
{
    mw_widget_t *w = ctx->active;
    ctx->px = in->x;
    ctx->py = in->y;
    ctx->mouse_down = 0;
    ctx->active = 0;
    if (!w) return 0;
    switch (w->type) {
    case MW_BUTTON:
    case MW_ICONBUTTON:
    case MW_ICONTEXTBUTTON: {
        int inside = mw_pt_in(&w->rect, in->x, in->y);
        int was = w->pressed && w->drag_active;
        w->pressed = 0;
        w->drag_active = 0;
        if (was && inside)
            return mw_changed(w, MW_CH_CLICK);
        return w;
    }
    case MW_WINDOW:
        w->drag_active = 0;
        return w;
    case MW_TRACKBAR:
    case MW_SCROLLBAR:
    case MW_EDIT:
    case MW_MULTIEDIT:
    case MW_LISTBOX:
    case MW_LISTVIEW:
        w->drag_active = 0;
        if (w->type == MW_MULTIEDIT && w->sel_active &&
            w->cursor == w->sel_anchor)
            w->sel_active = 0;
        return w;
    case MW_TOOLBAR: {
        int idx, ix, iw;
        int was = w->pressed && w->drag_active;
        (void)ix; (void)iw;
        mw_toolbar_pick_w(ctx, w, in->x, &idx, &ix, &iw);
        w->pressed = 0;
        w->drag_active = 0;
        if (was && idx == w->drag_index && idx >= 0) {
            w->selected = idx;
            return mw_changed(w, MW_CH_CLICK);
        }
        return w;
    }
    case MW_MDI_CLIENT:
    case MW_REBAR:
        w->drag_active = 0;
        w->drag_index = -1;
        return w;
    default:
        return w;
    }
}

static mw_widget_t *mw_ev_move(mw_context_t *ctx, const mw_input_t *in)
{
    mw_widget_t *w;
    mw_widget_t *hit;
    int i;
    int hover_changed = 0;
    if (!ctx || !in) return 0;
    ctx->px = in->x;
    ctx->py = in->y;
    hit = mw_hit(ctx, in->x, in->y);
    for (i = 0; i < ctx->count; i++) {
        mw_widget_t *wi = &ctx->widgets[i];
        int hv = (wi == hit) ? 1 : 0;
        if (wi->hover != hv) {
            wi->hover = hv;
            wi->changed |= MW_CH_HOVER;
            hover_changed = 1;
        }
    }
    if (hit && hit->type == MW_MENU && hit->items && hit->count > 0) {
        int i, ry = hit->rect.y + 2;
        for (i = 0; i < hit->count; i++) {
            int ih = mw_menu_item_h(ctx, &hit->items[i]);
            if (in->y >= ry && in->y < ry + ih) {
                if (!(hit->items[i].flags &
                      (MW_ITEM_SEPARATOR | MW_ITEM_DISABLED)) &&
                    hit->selected != i) {
                    hit->selected = i;
                    hit->changed |= MW_CH_SELECT;
                    return hit;
                }
                break;
            }
            ry += ih;
        }
    }
    ctx->hover_id = hit ? hit->id : -1;
    w = ctx->active;
    if (!w) return hover_changed ? hit : 0;
    switch (w->type) {
    case MW_MULTIEDIT:
        if (w->drag_active && !(w->flags & MW_F_READONLY)) {
            w->sel_active = 1;
            mw_me_cursor_from_point(ctx, w, in->x, in->y);
            mw_multiedit_ensure_visible(ctx, w);
            return mw_changed(w, MW_CH_SELECT);
        }
        return 0;
    case MW_TRACKBAR:
        mw_track_set_pos(w, in->x, in->y);
        return mw_changed(w, MW_CH_VALUE);
    case MW_SCROLLBAR:
        mw_sb_set_drag(w, in->x, in->y);
        return mw_changed(w, MW_CH_VALUE | MW_CH_SCROLL);
    case MW_MDI_CLIENT:
        if (w->drag_active && w->items && w->drag_index >= 0 &&
            w->drag_index < w->count) {
            mw_item_t *it = &w->items[w->drag_index];
            int nx = in->x - w->drag_x - w->rect.x;
            int ny = in->y - w->drag_y - w->rect.y;
            int maxx = w->rect.w - 48;
            int maxy = w->rect.h - MW_MDI_TITLE_H;
            if (maxx < 0) maxx = 0;
            if (maxy < 0) maxy = 0;
            it->x = mw_i_clamp(nx, 0, maxx);
            it->y = mw_i_clamp(ny, 0, maxy);
            return mw_changed(w, MW_CH_MDI);
        }
        return 0;
    case MW_REBAR:
        if (w->drag_active && w->items && w->drag_index >= 0 &&
            w->drag_index < w->count) {
            int i = w->drag_index;
            int bx = mw_rebar_band_x(w, i);
            int bw = mw_rebar_band_w(&w->items[i]);
            if (i + 1 < w->count) {
                int nw = mw_rebar_band_w(&w->items[i + 1]);
                if (in->x > bx + bw + nw / 2) {
                    mw_item_t tmp = w->items[i];
                    w->items[i] = w->items[i + 1];
                    w->items[i + 1] = tmp;
                    w->drag_index = i + 1;
                    w->selected = i + 1;
                    return mw_changed(w, MW_CH_SELECT);
                }
            }
            if (i > 0) {
                int pw = mw_rebar_band_w(&w->items[i - 1]);
                int pbx = mw_rebar_band_x(w, i - 1);
                if (in->x < pbx + pw / 2) {
                    mw_item_t tmp = w->items[i];
                    w->items[i] = w->items[i - 1];
                    w->items[i - 1] = tmp;
                    w->drag_index = i - 1;
                    w->selected = i - 1;
                    return mw_changed(w, MW_CH_SELECT);
                }
            }
        }
        return 0;
    case MW_WINDOW:
        if (w->drag_active) {
            int nx = in->x - w->drag_x;
            int ny = in->y - w->drag_y;
            int dx, dy;
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            dx = nx - w->rect.x;
            dy = ny - w->rect.y;
            if (dx != 0 || dy != 0) {
                w->rect.x = nx;
                w->rect.y = ny;
                mw_move_children(ctx, w, dx, dy, 0);
                return mw_changed(w, MW_CH_WINDOW);
            }
        }
        return 0;
    default:
        return 0;
    }
}

static mw_widget_t *mw_ev_wheel(mw_context_t *ctx, const mw_input_t *in)
{
    mw_widget_t *w, *open;
    int x = in->x, y = in->y;
    int up = in->wheel > 0 ? 1 : (in->wheel < 0 ? -1 : 0);
    if (!up) return 0;
    ctx->px = x;
    ctx->py = y;

    open = mw_open_combo(ctx);
    if (open) {
        mg_rect_t dr;
        mw_combo_drop_rect(open, &dr);
        if (mw_pt_in(&dr, x, y)) {
            int max_top = open->count - mw_combo_rows(open);
            if (max_top < 0) max_top = 0;
            open->top = mw_i_clamp(open->top - up * 3, 0, max_top);
            return open;
        }
    }
    w = mw_hit(ctx, x, y);
    if (!w) return 0;
    switch (w->type) {
    case MW_LISTBOX:
    case MW_LISTVIEW:
        mw_scroll_clamp(w, w->count);
        w->top -= up * 3;
        mw_scroll_clamp(w, w->count);
        return w;
    case MW_TREEVIEW: {
        int vis[MW_MAX_WIDGETS];
        int n = mw_tree_visible(w, vis, MW_MAX_WIDGETS);
        mw_scroll_clamp(w, n);
        w->top -= up * 3;
        mw_scroll_clamp(w, n);
        return w;
    }
    case MW_COMBOBOX:
        if (w->pressed) {
            int max_top = w->count - mw_combo_rows(w);
            if (max_top < 0) max_top = 0;
            w->top = mw_i_clamp(w->top - up * 3, 0, max_top);
            return w;
        }
        if (w->count > 0) {
            mw_combo_pick(w, w->selected - up);
            return mw_changed(w, MW_CH_SELECT | MW_CH_TEXT);
        }
        return w;
    case MW_SCROLLBAR: {
        int step = w->page > 0 ? w->page / 4 : 1;
        if (step < 1) step = 1;
        w->value = mw_i_clamp(w->value - up * step, w->minv, w->maxv);
        return mw_changed(w, MW_CH_VALUE | MW_CH_SCROLL);
    }
    case MW_MULTIEDIT: {
        int ch = (ctx && ctx->cell_h > 0) ? ctx->cell_h : 24;
        int rows = (w->rect.h - 4) / ch;
        int total = mw_multiedit_line_count(w);
        int maxy;
        if (rows < 1) rows = 1;
        maxy = total > rows ? total - rows : 0;
        if (w->scroll_y - up * 3 < 0) w->scroll_y = 0;
        else if (w->scroll_y - up * 3 > maxy) w->scroll_y = maxy;
        else w->scroll_y -= up * 3;
        return mw_changed(w, MW_CH_VALUE | MW_CH_SCROLL);
    }
    case MW_TRACKBAR:
        w->value = mw_i_clamp(w->value + up, w->minv, w->maxv);
        return mw_changed(w, MW_CH_VALUE);
    case MW_PAGER:
        w->value = mw_i_clamp(w->value - up, 0,
                              w->count > 0 ? w->count - 1 : 0);
        return mw_changed(w, MW_CH_PAGER);
    case MW_MONTHCAL:
        mw_date_add_months(&w->year, &w->month, &w->day, -up);
        return mw_changed(w, MW_CH_DATE);
    case MW_DATEPICKER:
        mw_date_part_add(w, -up);
        return mw_changed(w, MW_CH_DATE);
    case MW_IPADDRESS:
        w->ip[w->sel_part] = mw_i_clamp(w->ip[w->sel_part] - up, 0, 255);
        return mw_changed(w, MW_CH_IP);
    default:
        return 0;
    }
}

/* --- клавиатура и текст -------------------------------------------------- */

static int mw_hotkey_is_modifier(int key)
{
    return key == MW_KEY_CTRL || key == MW_KEY_SHIFT || key == MW_KEY_ALT ||
           key == 97 || key == 54 || key == 100;
}

static void mw_ip_digit(mw_widget_t *w, int d)
{
    int p = mw_i_clamp(w->sel_part, 0, 3);
    int v = w->ip[p];
    if (w->edit_len <= 0) {
        v = d;
        w->edit_len = 1;
    } else {
        v = v * 10 + d;
        if (v > 255) v = d;
        if (w->edit_len < 3) w->edit_len++;
    }
    w->ip[p] = mw_i_clamp(v, 0, 255);
}

static mw_widget_t *mw_ev_key(mw_context_t *ctx, const mw_input_t *in)
{
    mw_widget_t *w = ctx->focus;
    int key = in->key;
    if (!w || !(w->flags & MW_F_VISIBLE) || (w->flags & MW_F_DISABLED))
        return 0;

    switch (w->type) {
    case MW_BUTTON:
    case MW_ICONBUTTON:
    case MW_ICONTEXTBUTTON:
        if (key == MW_KEY_ENTER || key == MW_KEY_SPACE)
            return mw_changed(w, MW_CH_CLICK);
        return 0;
    case MW_CHECKBOX:
        if (key == MW_KEY_SPACE) {
            w->checked = !w->checked;
            return mw_changed(w, MW_CH_CHECK);
        }
        return 0;
    case MW_RADIO:
        if (key == MW_KEY_SPACE) {
            int i;
            for (i = 0; i < ctx->count; i++) {
                mw_widget_t *o = &ctx->widgets[i];
                if (o->type == MW_RADIO && o->group == w->group)
                    o->checked = 0;
            }
            w->checked = 1;
            return mw_changed(w, MW_CH_CHECK);
        }
        return 0;
    case MW_EDIT:
        if (w->flags & MW_F_READONLY) return 0;
        if (key == MW_KEY_BACKSPACE) {
            int prev;
            if (w->cursor <= 0) return 0;
            prev = mw_prev_pos(w->text, w->cursor);
            mw_remove_range(w, prev, w->cursor);
            return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
        }
        if (key == MW_KEY_DELETE) {
            int next;
            if (w->cursor >= w->text_len) return 0;
            next = mw_next_pos(w->text, w->text_len, w->cursor);
            mw_remove_range(w, w->cursor, next);
            return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
        }
        if (key == MW_KEY_LEFT) {
            w->cursor = mw_prev_pos(w->text, w->cursor);
            return w;
        }
        if (key == MW_KEY_RIGHT) {
            w->cursor = mw_next_pos(w->text, w->text_len, w->cursor);
            return w;
        }
        if (key == MW_KEY_HOME) { w->cursor = 0; return w; }
        if (key == MW_KEY_END) { w->cursor = w->text_len; return w; }
        return 0;
    case MW_MULTIEDIT: {
        char *buf = mw_me_buf(w);
        int len = mw_me_len(w);
        int shift = (in->mods & MW_MOD_SHIFT) != 0;
        int ctrl = (in->mods & MW_MOD_CTRL) != 0;
        if (w->flags & MW_F_READONLY) return 0;
        if (key == MW_KEY_BACKSPACE || key == MW_KEY_DELETE) {
            int lo, hi;
            if (w->sel_active && mw_multiedit_selection(w, &lo, &hi)) {
                if (mw_me_remove_range(w, lo, hi)) {
                    w->sel_active = 0;
                    w->goal_col = -1;
                    mw_multiedit_ensure_visible(ctx, w);
                    return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
                }
                return 0;
            }
            if (key == MW_KEY_BACKSPACE) {
                if (w->cursor <= 0) return 0;
                lo = mw_prev_pos(buf, w->cursor);
                if (!mw_me_remove_range(w, lo, w->cursor)) return 0;
            } else {
                if (w->cursor >= len) return 0;
                hi = mw_next_pos(buf, len, w->cursor);
                if (!mw_me_remove_range(w, w->cursor, hi)) return 0;
            }
            w->sel_active = 0;
            w->goal_col = -1;
            mw_multiedit_ensure_visible(ctx, w);
            return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
        }
        if (key == MW_KEY_ENTER || key == MW_KEY_TAB) {
            char c = key == MW_KEY_ENTER ? '\n' : '\t';
            if (!mw_multiedit_insert(w, &c, 1)) return 0;
            mw_multiedit_ensure_visible(ctx, w);
            return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
        }
        if (key == MW_KEY_LEFT || key == MW_KEY_RIGHT ||
            key == MW_KEY_UP || key == MW_KEY_DOWN ||
            key == MW_KEY_HOME || key == MW_KEY_END ||
            key == MW_KEY_PAGEUP || key == MW_KEY_PAGEDOWN) {
            int line = 0, col = 0;
            if (shift) {
                if (!w->sel_active) {
                    w->sel_anchor = w->cursor;
                    w->sel_active = 1;
                }
            } else {
                w->sel_active = 0;
            }
            if (key == MW_KEY_LEFT) {
                w->cursor = mw_prev_pos(buf, w->cursor);
                w->goal_col = -1;
            } else if (key == MW_KEY_RIGHT) {
                w->cursor = mw_next_pos(buf, len, w->cursor);
                w->goal_col = -1;
            } else if (key == MW_KEY_HOME) {
                w->cursor = ctrl ? 0 : mw_me_line_start(buf, len, w->cursor);
                w->goal_col = -1;
            } else if (key == MW_KEY_END) {
                w->cursor = ctrl ? len : mw_me_line_end(buf, len, w->cursor);
                w->goal_col = -1;
            } else {
                int delta = 0, target, ch, rows, total;
                mw_me_line_col(buf, len, w->cursor, &line, &col);
                if (w->goal_col < 0) w->goal_col = col;
                target = w->goal_col;
                ch = (ctx && ctx->cell_h > 0) ? ctx->cell_h : 24;
                rows = (w->rect.h - 4) / ch;
                if (rows < 1) rows = 1;
                if (key == MW_KEY_UP) delta = -1;
                else if (key == MW_KEY_DOWN) delta = 1;
                else if (key == MW_KEY_PAGEUP) delta = -rows;
                else if (key == MW_KEY_PAGEDOWN) delta = rows;
                line += delta;
                total = mw_multiedit_line_count(w);
                if (line < 0) line = 0;
                if (line >= total) line = total > 0 ? total - 1 : 0;
                w->cursor = mw_me_pos_at_line_col(buf, len, line, target);
            }
            if (shift && w->cursor == w->sel_anchor)
                w->sel_active = 0;
            if (!shift)
                w->goal_col = -1;
            mw_multiedit_ensure_visible(ctx, w);
            return w;
        }
        return 0;
    }
    case MW_MENU: {
        int n = w->count;
        int old = w->selected;
        int i, tries;
        if (n <= 0 || !w->items) return 0;
        if (key == MW_KEY_UP || key == MW_KEY_DOWN) {
            int dir = key == MW_KEY_UP ? -1 : 1;
            i = w->selected;
            for (tries = 0; tries < n; tries++) {
                i += dir;
                if (i < 0) i = n - 1;
                if (i >= n) i = 0;
                if (!(w->items[i].flags &
                      (MW_ITEM_SEPARATOR | MW_ITEM_DISABLED))) {
                    w->selected = i;
                    break;
                }
            }
            if (w->selected != old)
                return mw_changed(w, MW_CH_SELECT);
            return w;
        }
        if (key == MW_KEY_ENTER) {
            if (w->selected >= 0 && w->selected < n &&
                !(w->items[w->selected].flags &
                  (MW_ITEM_SEPARATOR | MW_ITEM_DISABLED)))
                return mw_changed(w, MW_CH_CLICK | MW_CH_SELECT);
            return 0;
        }
        return 0;
    }
    case MW_COMBOBOX:
        if (key == MW_KEY_DOWN) {
            if (!w->pressed) {
                w->pressed = 1;
                w->top = 0;
                if (w->selected >= mw_combo_rows(w))
                    w->top = w->selected - mw_combo_rows(w) + 1;
                return mw_changed(w, MW_CH_OPEN);
            }
            if (w->count > 0) {
                mw_combo_pick(w, w->selected + 1);
                mw_combo_ensure_top(w);
                return mw_changed(w, MW_CH_SELECT | MW_CH_TEXT);
            }
            return 0;
        }
        if (key == MW_KEY_UP) {
            if (w->pressed && w->count > 0) {
                mw_combo_pick(w, w->selected - 1);
                mw_combo_ensure_top(w);
                return mw_changed(w, MW_CH_SELECT | MW_CH_TEXT);
            }
            return 0;
        }
        if (key == MW_KEY_ENTER) {
            if (w->pressed) {
                w->pressed = 0;
                return mw_changed(w, MW_CH_OPEN);
            }
            if (!(w->flags & MW_F_READONLY))
                return mw_changed(w, MW_CH_CLICK);
            return 0;
        }
        if (key == MW_KEY_ESC) {
            if (w->pressed) {
                w->pressed = 0;
                return mw_changed(w, MW_CH_OPEN);
            }
            return 0;
        }
        if (w->flags & MW_F_READONLY) return 0;
        if (key == MW_KEY_BACKSPACE) {
            int prev;
            if (w->cursor <= 0) return 0;
            prev = mw_prev_pos(w->text, w->cursor);
            mw_remove_range(w, prev, w->cursor);
            return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
        }
        if (key == MW_KEY_DELETE) {
            int next;
            if (w->cursor >= w->text_len) return 0;
            next = mw_next_pos(w->text, w->text_len, w->cursor);
            mw_remove_range(w, w->cursor, next);
            return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
        }
        if (key == MW_KEY_LEFT) {
            w->cursor = mw_prev_pos(w->text, w->cursor);
            return w;
        }
        if (key == MW_KEY_RIGHT) {
            w->cursor = mw_next_pos(w->text, w->text_len, w->cursor);
            return w;
        }
        if (key == MW_KEY_HOME) { w->cursor = 0; return w; }
        if (key == MW_KEY_END) { w->cursor = w->text_len; return w; }
        return 0;
    case MW_LISTBOX: {
        int old = w->selected;
        if (w->count <= 0) return 0;
        if (key == MW_KEY_UP) w->selected--;
        else if (key == MW_KEY_DOWN) w->selected++;
        else if (key == MW_KEY_HOME) w->selected = 0;
        else if (key == MW_KEY_END) w->selected = w->count - 1;
        else if (key == MW_KEY_PAGEUP) w->selected -= mw_list_rows(w);
        else if (key == MW_KEY_PAGEDOWN) w->selected += mw_list_rows(w);
        else return 0;
        w->selected = mw_i_clamp(w->selected, 0, w->count - 1);
        mw_ensure_selected_visible(w);
        if (w->selected != old)
            return mw_changed(w, MW_CH_SELECT);
        return w;
    }
    case MW_LISTVIEW: {
        int old = w->selected;
        if (w->count <= 0) return 0;
        if (key == MW_KEY_UP) w->selected--;
        else if (key == MW_KEY_DOWN) w->selected++;
        else if (key == MW_KEY_HOME) w->selected = 0;
        else if (key == MW_KEY_END) w->selected = w->count - 1;
        else if (key == MW_KEY_PAGEUP) w->selected -= mw_list_rows(w);
        else if (key == MW_KEY_PAGEDOWN) w->selected += mw_list_rows(w);
        else return 0;
        w->selected = mw_i_clamp(w->selected, 0, w->count - 1);
        mw_ensure_selected_visible(w);
        if (w->selected != old)
            return mw_changed(w, MW_CH_SELECT);
        return w;
    }
    case MW_TREEVIEW: {
        int vis[MW_MAX_WIDGETS];
        int n, i, pos = -1, cur;
        if (w->count <= 0) return 0;
        n = mw_tree_visible(w, vis, MW_MAX_WIDGETS);
        if (n <= 0) return 0;
        for (i = 0; i < n; i++) {
            if (vis[i] == w->selected) { pos = i; break; }
        }
        if (pos < 0) pos = 0;
        if (key == MW_KEY_DOWN) pos++;
        else if (key == MW_KEY_UP) pos--;
        else if (key == MW_KEY_HOME) pos = 0;
        else if (key == MW_KEY_END) pos = n - 1;
        else if (key == MW_KEY_PAGEUP) pos -= mw_list_rows(w);
        else if (key == MW_KEY_PAGEDOWN) pos += mw_list_rows(w);
        else if (key == MW_KEY_RIGHT) {
            mw_item_t *it = &w->items[w->selected];
            if (mw_tree_has_children(w, w->selected)) {
                if (!it->expanded) {
                    it->expanded = 1;
                    mw_tree_ensure_visible(w);
                    return mw_changed(w, MW_CH_SELECT);
                }
                if (pos + 1 < n) {
                    w->selected = vis[pos + 1];
                    mw_tree_ensure_visible(w);
                    return mw_changed(w, MW_CH_SELECT);
                }
            }
            return w;
        } else if (key == MW_KEY_LEFT) {
            mw_item_t *it = &w->items[w->selected];
            if (mw_tree_has_children(w, w->selected) && it->expanded) {
                it->expanded = 0;
                mw_tree_ensure_visible(w);
                return mw_changed(w, MW_CH_SELECT);
            }
            cur = pos - 1;
            while (cur >= 0 && w->items[vis[cur]].level >= it->level)
                cur--;
            if (cur >= 0) {
                w->selected = vis[cur];
                mw_tree_ensure_visible(w);
                return mw_changed(w, MW_CH_SELECT);
            }
            return w;
        } else return 0;
        pos = mw_i_clamp(pos, 0, n - 1);
        if (w->selected != vis[pos]) {
            w->selected = vis[pos];
            mw_tree_ensure_visible(w);
            return mw_changed(w, MW_CH_SELECT);
        }
        return w;
    }
    case MW_SCROLLBAR: {
        int step = 1, old = w->value, absolute = 0;
        if (key == MW_KEY_LEFT || key == MW_KEY_UP)
            step = -1;
        else if (key == MW_KEY_RIGHT || key == MW_KEY_DOWN)
            step = 1;
        else if (key == MW_KEY_HOME) { w->value = w->minv; absolute = 1; }
        else if (key == MW_KEY_END) { w->value = w->maxv; absolute = 1; }
        else if (key == MW_KEY_PAGEUP) step = -(w->page > 0 ? w->page : 1);
        else if (key == MW_KEY_PAGEDOWN) step = (w->page > 0 ? w->page : 1);
        else return 0;
        if (!absolute)
            w->value = mw_i_clamp(w->value + step, w->minv, w->maxv);
        if (w->value != old)
            return mw_changed(w, MW_CH_VALUE | MW_CH_SCROLL);
        return w;
    }
    case MW_TRACKBAR: {
        int old = w->value;
        if (key == MW_KEY_LEFT || key == MW_KEY_DOWN) w->value--;
        else if (key == MW_KEY_RIGHT || key == MW_KEY_UP) w->value++;
        else if (key == MW_KEY_HOME) w->value = w->minv;
        else if (key == MW_KEY_END) w->value = w->maxv;
        else if (key == MW_KEY_PAGEUP) w->value -= 10;
        else if (key == MW_KEY_PAGEDOWN) w->value += 10;
        else return 0;
        w->value = mw_i_clamp(w->value, w->minv, w->maxv);
        if (w->value != old)
            return mw_changed(w, MW_CH_VALUE);
        return w;
    }
    case MW_TABCONTROL:
        if (w->count <= 0) return 0;
        if (key == MW_KEY_LEFT || key == MW_KEY_RIGHT) {
            int old = w->selected;
            w->selected += (key == MW_KEY_LEFT) ? -1 : 1;
            w->selected = mw_i_clamp(w->selected, 0, w->count - 1);
            if (w->selected != old)
                return mw_changed(w, MW_CH_TAB);
        }
        return w;
    case MW_DATEPICKER:
        if (key == MW_KEY_LEFT) {
            if (w->sel_part > 0) w->sel_part--;
            return w;
        }
        if (key == MW_KEY_RIGHT) {
            if (w->sel_part < 2) w->sel_part++;
            return w;
        }
        if (key == MW_KEY_UP || key == MW_KEY_DOWN) {
            mw_date_part_add(w, key == MW_KEY_UP ? 1 : -1);
            return mw_changed(w, MW_CH_DATE);
        }
        return 0;
    case MW_MONTHCAL: {
        int oldy = w->year, oldm = w->month, oldd = w->day;
        if (key == MW_KEY_LEFT) mw_date_add_days(&w->year, &w->month, &w->day, -1);
        else if (key == MW_KEY_RIGHT) mw_date_add_days(&w->year, &w->month, &w->day, 1);
        else if (key == MW_KEY_UP) mw_date_add_days(&w->year, &w->month, &w->day, -7);
        else if (key == MW_KEY_DOWN) mw_date_add_days(&w->year, &w->month, &w->day, 7);
        else if (key == MW_KEY_PAGEUP) mw_date_add_months(&w->year, &w->month, &w->day, -1);
        else if (key == MW_KEY_PAGEDOWN) mw_date_add_months(&w->year, &w->month, &w->day, 1);
        else return 0;
        if (oldy != w->year || oldm != w->month || oldd != w->day)
            return mw_changed(w, MW_CH_DATE);
        return w;
    }
    case MW_HOTKEY:
        if (key == MW_KEY_ESC) {
            w->key = 0;
            w->mods = 0;
            return mw_changed(w, MW_CH_HOTKEY);
        }
        if (key == MW_KEY_BACKSPACE || key == MW_KEY_DELETE) {
            w->key = 0;
            w->mods = 0;
            return mw_changed(w, MW_CH_HOTKEY);
        }
        if (mw_hotkey_is_modifier(key)) return 0;
        w->key = key;
        w->mods = in->mods & (MW_MOD_CTRL | MW_MOD_SHIFT | MW_MOD_ALT);
        return mw_changed(w, MW_CH_HOTKEY);
    case MW_UPDOWN: {
        int old = w->value;
        if (key == MW_KEY_UP) w->value++;
        else if (key == MW_KEY_DOWN) w->value--;
        else if (key == MW_KEY_HOME) w->value = w->minv;
        else if (key == MW_KEY_END) w->value = w->maxv;
        else return 0;
        w->value = mw_i_clamp(w->value, w->minv, w->maxv);
        if (w->value != old) {
            mw_updown_sync(ctx, w);
            return mw_changed(w, MW_CH_VALUE);
        }
        return w;
    }
    case MW_HEADER:
        if (w->count > 0 && (key == MW_KEY_LEFT || key == MW_KEY_RIGHT)) {
            int old = w->selected;
            w->selected += (key == MW_KEY_LEFT) ? -1 : 1;
            w->selected = mw_i_clamp(w->selected, 0, w->count - 1);
            if (w->selected != old)
                return mw_changed(w, MW_CH_SELECT);
        }
        return w;
    case MW_REBAR:
        if (w->count > 0 && (key == MW_KEY_LEFT || key == MW_KEY_RIGHT)) {
            int old = w->selected;
            w->selected += (key == MW_KEY_LEFT) ? -1 : 1;
            w->selected = mw_i_clamp(w->selected, 0, w->count - 1);
            if (w->selected != old)
                return mw_changed(w, MW_CH_SELECT);
        }
        return w;
    case MW_PAGER:
        if (key == MW_KEY_LEFT || key == MW_KEY_RIGHT) {
            int old = w->value;
            w->value += (key == MW_KEY_LEFT) ? -1 : 1;
            w->value = mw_i_clamp(w->value, 0, w->count > 0 ? w->count - 1 : 0);
            if (w->value != old)
                return mw_changed(w, MW_CH_PAGER);
        }
        return w;
    case MW_ANIMATION:
        if (key == MW_KEY_SPACE) {
            w->playing = !w->playing;
            return mw_changed(w, MW_CH_ANIM);
        }
        return 0;
    case MW_IPADDRESS: {
        int oldpart = w->sel_part;
        int changed_any = 0;
        if (key == MW_KEY_LEFT) {
            if (w->sel_part > 0) w->sel_part--;
            w->edit_len = 0;
        } else if (key == MW_KEY_RIGHT || key == MW_KEY_TAB) {
            if (w->sel_part < 3) w->sel_part++;
            w->edit_len = 0;
        } else if (key == MW_KEY_BACKSPACE || key == MW_KEY_DELETE) {
            int p = mw_i_clamp(w->sel_part, 0, 3);
            if (w->edit_len > 0) {
                w->ip[p] /= 10;
                w->edit_len--;
            } else {
                w->ip[p] = 0;
            }
            changed_any = 1;
        } else if (key == MW_KEY_UP || key == MW_KEY_DOWN) {
            int p = mw_i_clamp(w->sel_part, 0, 3);
            w->ip[p] = mw_i_clamp(w->ip[p] + (key == MW_KEY_UP ? 1 : -1), 0, 255);
            w->edit_len = 0;
            changed_any = 1;
        } else {
            return 0;
        }
        if (changed_any)
            return mw_changed(w, MW_CH_IP | MW_CH_EDIT);
        if (oldpart != w->sel_part)
            return w;
        return w;
    }
    default:
        return 0;
    }
}

static mw_widget_t *mw_ev_text(mw_context_t *ctx, const mw_input_t *in)
{
    mw_widget_t *w = ctx->focus;
    uint32_t cp = in->codepoint;
    if (!w || !(w->flags & MW_F_VISIBLE) || (w->flags & MW_F_DISABLED))
        return 0;
    if (cp == 0) return 0;
    switch (w->type) {
    case MW_EDIT:
        if (w->flags & MW_F_READONLY) return 0;
        if (cp < 32u) return 0;
        if (!mw_insert_cp(w, cp)) return 0;
        return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
    case MW_MULTIEDIT:
        if (w->flags & MW_F_READONLY) return 0;
        if (cp < 32u) return 0;
        if (!mw_multiedit_insert_cp(w, cp)) return 0;
        mw_multiedit_ensure_visible(ctx, w);
        return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
    case MW_COMBOBOX:
        if (w->flags & MW_F_READONLY) return 0;
        if (cp < 32u) return 0;
        if (!mw_insert_cp(w, cp)) return 0;
        return mw_changed(w, MW_CH_TEXT | MW_CH_EDIT);
    case MW_IPADDRESS:
        if (cp >= '0' && cp <= '9') {
            mw_ip_digit(w, (int)(cp - '0'));
            return mw_changed(w, MW_CH_IP | MW_CH_EDIT);
        }
        if (cp == '.' || cp == ' ') {
            if (w->sel_part < 3) w->sel_part++;
            w->edit_len = 0;
            return w;
        }
        return 0;
    default:
        return 0;
    }
}

mw_widget_t *mw_ctx_event(mw_context_t *ctx, const mw_input_t *in)
{
    if (!ctx || !in) return 0;
    switch (in->type) {
    case MW_EV_MOVE: return mw_ev_move(ctx, in);
    case MW_EV_DOWN: return mw_ev_down(ctx, in);
    case MW_EV_UP: return mw_ev_up(ctx, in);
    case MW_EV_WHEEL: return mw_ev_wheel(ctx, in);
    case MW_EV_KEY: return mw_ev_key(ctx, in);
    case MW_EV_TEXT: return mw_ev_text(ctx, in);
    case MW_EV_TICK:
        mw_ctx_tick(ctx, in->dt_ms);
        return 0;
    default:
        return 0;
    }
}

void mw_ctx_tick(mw_context_t *ctx, int dt_ms)
{
    int i;
    if (!ctx || dt_ms <= 0) return;
    for (i = 0; i < ctx->count; i++) {
        mw_widget_t *w = &ctx->widgets[i];
        if (w->type == MW_ANIMATION && w->playing &&
            (w->flags & MW_F_VISIBLE)) {
            w->tick_ms += dt_ms;
            while (w->tick_ms >= 120) {
                w->tick_ms -= 120;
                w->frame = (w->frame + 1) % 8;
            }
        }
    }
}

int mw_ctx_is_animating(const mw_context_t *ctx)
{
    int i;
    if (!ctx) return 0;
    for (i = 0; i < ctx->count; i++) {
        const mw_widget_t *w = &ctx->widgets[i];
        if (w->type == MW_ANIMATION && w->playing &&
            (w->flags & MW_F_VISIBLE))
            return 1;
    }
    return 0;
}
