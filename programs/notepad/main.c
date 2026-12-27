/* programs/notepad/main.c — Notepad для DeltaOS.
 *
 * Классический текстовый редактор в стиле Windows Notepad: строка меню
 * File/Edit/View/Help, область редактирования, вертикальная и горизонтальная
 * полосы прокрутки, динамический заголовок окна с именем файла и признаком
 * несохранённых изменений (*). Работает через Meteorit TUI; при отсутствии
 * meteoritd остаётся простой VGA/клавиатурный fallback.
 */
#include "libdelta.h"
#include "meteorit_tui.h"

#define NP_MAX       262144u
#define NP_CLIP_MAX  32768u
#define NP_PATH_MAX  256u
#define NP_TITLE_MAX 128u

#define NP_BG    7u   /* VGA_LIGHTGRAY — серый фон окна */
#define NP_FG    0u   /* VGA_BLACK */
#define NP_LIGHT 15u  /* VGA_BRIGHTWHITE */
#define NP_DARK  8u   /* VGA_DARKGRAY */
#define NP_BLUE  1u
#define NP_WHITE 15u

#define MENU_FILE 1
#define MENU_EDIT 2
#define MENU_VIEW 3
#define MENU_HELP 4

#define PROMPT_NONE 0
#define PROMPT_OPEN 1
#define PROMPT_SAVEAS 2

#define ACT_NONE 0
#define ACT_NEW 1
#define ACT_OPEN 2
#define ACT_EXIT 3

static char *g_buf;
static unsigned g_len;
static unsigned g_cursor;
static unsigned g_top_line;
static unsigned g_left_col;
static int g_dirty;
static int g_sel_active;
static unsigned g_sel_anchor;
static char g_path[NP_PATH_MAX];
static char g_title[NP_TITLE_MAX];

static char *g_clip;
static unsigned g_clip_len;
static char *g_undo;
static unsigned g_undo_len;
static unsigned g_undo_cursor;
static int g_undo_valid;

static int g_tui;
static int g_cols;
static int g_rows;
static int g_running = 1;
static int g_menu;          /* 0 closed, MENU_* open */
static int g_menu_sel;
static int g_prompt_mode;
static char g_prompt[NP_PATH_MAX];
static unsigned g_prompt_len;
static int g_prompt_after_action;
static int g_confirm_active;
static int g_confirm_action;
static char g_message[NP_PATH_MAX];
static int g_message_active;
static unsigned g_last_buttons;

static const char *const g_menu_titles[4] = { "File", "Edit", "View", "Help" };
static const int g_menu_x[4] = { 1, 7, 13, 19 };
static const char *const g_file_items[5] = {
    "New", "Open...", "Save", "Save As...", "Exit"
};
static const char *const g_edit_items[5] = {
    "Undo", "Cut", "Copy", "Paste", "Select All"
};
static const char *const g_view_items[1] = { "Refresh" };
static const char *const g_help_items[1] = { "About Notepad" };

/* --- базовые строковые/UTF-8 helpers ------------------------------------ */

static unsigned np_slen(const char *s)
{
    unsigned n = 0u;
    while (s && s[n])
        n++;
    return n;
}

static void np_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0u;
    if (!dst || !cap)
        return;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void np_append(char *dst, unsigned cap, unsigned *pos, const char *src)
{
    if (!dst || !cap || !pos)
        return;
    while (src && *src && *pos + 1u < cap)
        dst[(*pos)++] = *src++;
    dst[*pos] = '\0';
}

static int np_starts_with(const char *s, const char *pre)
{
    if (!s || !pre)
        return 0;
    while (*pre) {
        if (*s != *pre)
            return 0;
        s++;
        pre++;
    }
    return 1;
}

static unsigned np_utf8_size(unsigned char c)
{
    if (c < 0x80u)
        return 1u;
    if ((c & 0xE0u) == 0xC0u)
        return 2u;
    if ((c & 0xF0u) == 0xE0u)
        return 3u;
    if ((c & 0xF8u) == 0xF0u)
        return 4u;
    return 1u;
}

static unsigned np_utf8_encode(int cp, char *out)
{
    unsigned n = 0u;
    if (cp < 0)
        cp = '?';
    if (cp < 0x80) {
        out[n++] = (char)cp;
    } else if (cp < 0x800) {
        out[n++] = (char)(0xC0 | (cp >> 6));
        out[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out[n++] = (char)(0xE0 | (cp >> 12));
        out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        out[n++] = (char)(0xF0 | (cp >> 18));
        out[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[n++] = (char)(0x80 | (cp & 0x3F));
    }
    return n;
}

static uint32_t np_utf8_decode(const char *s, unsigned len, unsigned *used)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned n = 1u;
    uint32_t cp;
    if (!len) {
        if (used) *used = 0u;
        return 0u;
    }
    if (p[0] < 0x80u) {
        cp = p[0];
    } else if ((p[0] & 0xE0u) == 0xC0u && len >= 2u &&
               (p[1] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
        n = 2u;
    } else if ((p[0] & 0xF0u) == 0xE0u && len >= 3u &&
               (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x0Fu) << 12) |
             ((uint32_t)(p[1] & 0x3Fu) << 6) |
             (uint32_t)(p[2] & 0x3Fu);
        n = 3u;
    } else if ((p[0] & 0xF8u) == 0xF0u && len >= 4u &&
               (p[1] & 0xC0u) == 0x80u && (p[2] & 0xC0u) == 0x80u &&
               (p[3] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x07u) << 18) |
             ((uint32_t)(p[1] & 0x3Fu) << 12) |
             ((uint32_t)(p[2] & 0x3Fu) << 6) |
             (uint32_t)(p[3] & 0x3Fu);
        n = 4u;
    } else {
        cp = p[0];
    }
    if (used)
        *used = n;
    return cp;
}

static unsigned np_prev_pos(unsigned pos)
{
    if (pos == 0u)
        return 0u;
    pos--;
    while (pos > 0u && ((unsigned char)g_buf[pos] & 0xC0u) == 0x80u)
        pos--;
    return pos;
}

static unsigned np_next_pos(unsigned pos)
{
    unsigned n;
    if (pos >= g_len)
        return g_len;
    n = np_utf8_size((unsigned char)g_buf[pos]);
    if (pos + n > g_len)
        n = 1u;
    return pos + n;
}

/* --- заголовок окна и файл ---------------------------------------------- */

static const char *np_basename(const char *path)
{
    const char *base = path ? path : "";
    const char *p;
    for (p = base; *p; p++)
        if (*p == '/' || *p == ':' || *p == '\\')
            base = p + 1;
    return base;
}

static void np_update_title(void)
{
    const char *base = np_basename(g_path);
    unsigned pos = 0u;
    if (!base || !base[0])
        base = "Untitled.txt";
    g_title[0] = '\0';
    np_append(g_title, sizeof(g_title), &pos, base);
    if (g_dirty)
        np_append(g_title, sizeof(g_title), &pos, "*");
    np_append(g_title, sizeof(g_title), &pos, " - Notepad");
    if (g_tui)
        (void)meteorit_tui_set_title(g_title);
    (void)delta_set_process_name(g_title);
}

static void np_mark_dirty(void)
{
    if (!g_dirty) {
        g_dirty = 1;
        np_update_title();
    }
}

static void np_capture_undo(void)
{
    unsigned i;
    if (!g_undo)
        return;
    for (i = 0u; i < g_len; i++)
        g_undo[i] = g_buf[i];
    g_undo_len = g_len;
    g_undo_cursor = g_cursor;
    g_undo_valid = 1;
}

static void np_restore_undo(void)
{
    unsigned i;
    if (!g_undo_valid || !g_undo)
        return;
    for (i = 0u; i < g_undo_len; i++)
        g_buf[i] = g_undo[i];
    g_len = g_undo_len;
    g_cursor = g_undo_cursor;
    g_dirty = 1;
    g_sel_active = 0;
    g_undo_valid = 0;
    np_update_title();
}

static void np_replace_buffer(const char *data, unsigned len, int dirty,
                              const char *path)
{
    unsigned i;
    if (len > NP_MAX)
        len = NP_MAX;
    for (i = 0u; i < len; i++)
        g_buf[i] = data[i];
    g_len = len;
    g_cursor = 0u;
    g_top_line = 0u;
    g_left_col = 0u;
    g_sel_active = 0;
    g_undo_valid = 0;
    g_dirty = dirty ? 1 : 0;
    if (path)
        np_copy(g_path, sizeof(g_path), path);
    else
        g_path[0] = '\0';
    np_update_title();
}

static int np_load_path(const char *path)
{
    unsigned len = 0u;
    if (!path || !path[0])
        return 0;
    if (!fs_file_read(path, g_buf, NP_MAX, &len))
        return 0;
    if (len > NP_MAX)
        len = NP_MAX;
    np_replace_buffer(g_buf, len, 0, path);
    return 1;
}

static int np_save_path(const char *path)
{
    if (!path || !path[0])
        return 0;
    if (!fs_file_write(path, g_buf, g_len))
        return 0;
    np_copy(g_path, sizeof(g_path), path);
    g_dirty = 0;
    np_update_title();
    return 1;
}

static void np_parse_args(void)
{
    char args[NP_PATH_MAX];
    unsigned n;
    char *p;
    args[0] = '\0';
    n = delta_prog_args(args, (unsigned)sizeof(args) - 1u);
    if (n >= sizeof(args))
        n = (unsigned)sizeof(args) - 1u;
    args[n] = '\0';
    p = args;
    while (*p == ' ' || *p == '\t')
        p++;
    if (np_starts_with(p, "--open=")) {
        p += 7;
    } else if (np_starts_with(p, "--exec=")) {
        p += 7;
    }
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p)
        return;
    {
        unsigned i = 0u;
        while (p[i] && p[i] != ' ' && p[i] != '\t' && i + 1u < sizeof(g_path)) {
            g_path[i] = p[i];
            i++;
        }
        g_path[i] = '\0';
    }
    if (g_path[0] && !np_load_path(g_path)) {
        /* Новый файл с именем united.txt: до сохранения он считается
         * изменённым и в заголовке стоит звёздочка. */
        np_replace_buffer("", 0u, 1, g_path);
    }
}

/* --- буфер и редактирование --------------------------------------------- */

static void np_sel_bounds(unsigned *lo, unsigned *hi)
{
    if (!g_sel_active) {
        *lo = *hi = g_cursor;
        return;
    }
    if (g_sel_anchor < g_cursor) {
        *lo = g_sel_anchor;
        *hi = g_cursor;
    } else {
        *lo = g_cursor;
        *hi = g_sel_anchor;
    }
}

static void np_delete_range(unsigned lo, unsigned hi)
{
    unsigned i;
    if (lo >= hi || hi > g_len)
        return;
    np_capture_undo();
    for (i = hi; i < g_len; i++)
        g_buf[lo + (i - hi)] = g_buf[i];
    g_len -= hi - lo;
    if (g_cursor >= hi)
        g_cursor -= hi - lo;
    else if (g_cursor > lo)
        g_cursor = lo;
    g_sel_active = 0;
    np_mark_dirty();
}

static void np_insert_bytes(unsigned pos, const char *s, unsigned n)
{
    unsigned i;
    if (!s || !n || pos > g_len)
        return;
    if (g_len + n > NP_MAX)
        return;
    np_capture_undo();
    for (i = g_len; i > pos; i--)
        g_buf[i + n - 1u] = g_buf[i - 1u];
    for (i = 0u; i < n; i++)
        g_buf[pos + i] = s[i];
    g_len += n;
    if (g_cursor >= pos)
        g_cursor += n;
    np_mark_dirty();
}

static void np_delete_selection_or(void)
{
    unsigned lo, hi;
    np_sel_bounds(&lo, &hi);
    if (g_sel_active && lo < hi) {
        np_delete_range(lo, hi);
    }
}

static void np_insert_codepoint(int cp)
{
    char tmp[4];
    unsigned n;
    np_delete_selection_or();
    n = np_utf8_encode(cp, tmp);
    np_insert_bytes(g_cursor, tmp, n);
}

static void np_backspace(void)
{
    unsigned lo, hi;
    if (g_sel_active) {
        np_sel_bounds(&lo, &hi);
        if (lo < hi)
            np_delete_range(lo, hi);
        return;
    }
    if (g_cursor == 0u)
        return;
    lo = np_prev_pos(g_cursor);
    np_delete_range(lo, g_cursor);
}

static void np_delete_key(void)
{
    unsigned lo, hi;
    if (g_sel_active) {
        np_sel_bounds(&lo, &hi);
        if (lo < hi)
            np_delete_range(lo, hi);
        return;
    }
    if (g_cursor >= g_len)
        return;
    hi = np_next_pos(g_cursor);
    np_delete_range(g_cursor, hi);
}

static void np_copy_selection(void)
{
    unsigned lo, hi, n, i;
    if (!g_sel_active)
        return;
    np_sel_bounds(&lo, &hi);
    n = hi - lo;
    if (n > NP_CLIP_MAX)
        n = NP_CLIP_MAX;
    for (i = 0u; i < n; i++)
        g_clip[i] = g_buf[lo + i];
    g_clip_len = n;
}

static void np_cut_selection(void)
{
    unsigned lo, hi;
    if (!g_sel_active)
        return;
    np_sel_bounds(&lo, &hi);
    if (lo >= hi)
        return;
    np_copy_selection();
    np_delete_range(lo, hi);
}

static void np_paste_clipboard(void)
{
    if (!g_clip_len)
        return;
    np_delete_selection_or();
    np_insert_bytes(g_cursor, g_clip, g_clip_len);
}

static void np_select_all(void)
{
    g_sel_anchor = 0u;
    g_cursor = g_len;
    g_sel_active = (g_len > 0u);
}

/* --- строки и курсор ---------------------------------------------------- */

static unsigned np_line_start(unsigned pos)
{
    unsigned s = pos;
    if (s > g_len)
        s = g_len;
    while (s > 0u && g_buf[s - 1u] != '\n')
        s--;
    return s;
}

static unsigned np_line_end(unsigned pos)
{
    unsigned e = pos;
    if (e > g_len)
        e = g_len;
    while (e < g_len && g_buf[e] != '\n')
        e++;
    return e;
}

static unsigned np_line_index(unsigned pos)
{
    unsigned i, line = 0u;
    if (pos > g_len)
        pos = g_len;
    for (i = 0u; i < pos; i++)
        if (g_buf[i] == '\n')
            line++;
    return line;
}

static unsigned np_col_index(unsigned pos)
{
    unsigned i = np_line_start(pos);
    unsigned col = 0u;
    while (i < pos && i < g_len) {
        i = np_next_pos(i);
        col++;
    }
    return col;
}

static void np_find_line(unsigned target, unsigned *start, unsigned *end)
{
    unsigned pos = 0u, line = 0u;
    while (pos <= g_len) {
        unsigned s = pos;
        if (line == target) {
            while (pos < g_len && g_buf[pos] != '\n')
                pos++;
            *start = s;
            *end = pos;
            return;
        }
        while (pos < g_len && g_buf[pos] != '\n')
            pos++;
        if (pos >= g_len)
            break;
        pos++;
        line++;
    }
    *start = g_len;
    *end = g_len;
}

static unsigned np_pos_at_line_col(unsigned line, unsigned col)
{
    unsigned s, e, pos, c = 0u;
    np_find_line(line, &s, &e);
    pos = s;
    while (pos < e && c < col) {
        pos = np_next_pos(pos);
        c++;
    }
    return pos;
}

static unsigned np_line_count(void)
{
    return np_line_index(g_len) + 1u;
}

static int np_text_cols(void)
{
    int c = g_cols - 1;
    if (c < 1)
        c = 1;
    return c;
}

static int np_text_rows(void)
{
    int r = g_rows - 2;
    if (r < 1)
        r = 1;
    return r;
}

static void np_ensure_visible(void)
{
    unsigned line = np_line_index(g_cursor);
    unsigned col = np_col_index(g_cursor);
    unsigned rows = (unsigned)np_text_rows();
    unsigned cols = (unsigned)np_text_cols();
    if (line < g_top_line)
        g_top_line = line;
    if (line >= g_top_line + rows)
        g_top_line = line - rows + 1u;
    if (col < g_left_col)
        g_left_col = col;
    if (col >= g_left_col + cols)
        g_left_col = col - cols + 1u;
    if (g_top_line > 0u && g_top_line + rows > np_line_count())
        g_top_line = np_line_count() > rows ? np_line_count() - rows : 0u;
}

static void np_move_home(int ctrl)
{
    int extend = 0;
    (void)extend;
    g_cursor = ctrl ? 0u : np_line_start(g_cursor);
}

static void np_move_end(int ctrl)
{
    g_cursor = ctrl ? g_len : np_line_end(g_cursor);
}

static void np_move_vertical(int delta)
{
    unsigned line = np_line_index(g_cursor);
    unsigned col = np_col_index(g_cursor);
    long target = (long)line + delta;
    unsigned total = np_line_count();
    if (target < 0)
        target = 0;
    if ((unsigned)target >= total)
        target = (long)(total - 1u);
    g_cursor = np_pos_at_line_col((unsigned)target, col);
}

/* --- отрисовка ---------------------------------------------------------- */

static void np_cell(int x, int y, char ch, unsigned short fg, unsigned short bg)
{
    if (x < 0 || y < 0 || x >= g_cols || y >= g_rows)
        return;
    if (g_tui)
        meteorit_tui_put_cell(x, y, ch, fg, bg);
    else
        vga_put_cell(x, y, ch, fg, bg);
}

static void np_fill(int x, int y, int w, int h, unsigned short fg,
                    unsigned short bg)
{
    int yy, xx;
    for (yy = y; yy < y + h; yy++)
        for (xx = x; xx < x + w; xx++)
            np_cell(xx, yy, ' ', fg, bg);
}

static void np_draw_text(int x, int y, const char *s, unsigned short fg,
                         unsigned short bg, int max_chars)
{
    int i = 0;
    if (!s)
        return;
    while (s[i] && i < max_chars) {
        np_cell(x + i, y, s[i], fg, bg);
        i++;
    }
}

static void np_draw_box(int x, int y, int w, int h, unsigned short bg)
{
    int i;
    np_fill(x, y, w, h, NP_FG, bg);
    for (i = 0; i < w; i++) {
        np_cell(x + i, y, '-', NP_FG, NP_LIGHT);
        np_cell(x + i, y + h - 1, '-', NP_FG, NP_LIGHT);
    }
    for (i = 0; i < h; i++) {
        np_cell(x, y + i, '|', NP_FG, NP_LIGHT);
        np_cell(x + w - 1, y + i, '|', NP_FG, NP_LIGHT);
    }
    np_cell(x, y, '+', NP_FG, NP_LIGHT);
    np_cell(x + w - 1, y, '+', NP_FG, NP_LIGHT);
    np_cell(x, y + h - 1, '+', NP_FG, NP_LIGHT);
    np_cell(x + w - 1, y + h - 1, '+', NP_FG, NP_LIGHT);
}

static int np_menu_item_count(int menu)
{
    switch (menu) {
    case MENU_FILE: return 5;
    case MENU_EDIT: return 5;
    case MENU_VIEW: return 1;
    case MENU_HELP: return 1;
    default: return 0;
    }
}

static const char *const *np_menu_items(int menu)
{
    switch (menu) {
    case MENU_FILE: return g_file_items;
    case MENU_EDIT: return g_edit_items;
    case MENU_VIEW: return g_view_items;
    case MENU_HELP: return g_help_items;
    default: return 0;
    }
}

static void np_menu_popup_rect(int *x, int *y, int *w, int *h)
{
    int menu = g_menu;
    int count = np_menu_item_count(menu);
    const char *const *items = np_menu_items(menu);
    int mw = 8;
    int i;
    for (i = 0; i < count; i++) {
        int l = (int)np_slen(items[i]) + 4;
        if (l > mw) mw = l;
    }
    if (mw > g_cols - 2) mw = g_cols - 2;
    if (mw < 6) mw = 6;
    *x = menu >= 1 && menu <= 4 ? g_menu_x[menu - 1] : 1;
    if (*x + mw > g_cols) *x = g_cols - mw;
    if (*x < 0) *x = 0;
    *y = 1;
    *w = mw;
    *h = count + 2;
}

static void np_draw_menu_bar(void)
{
    int i;
    np_fill(0, 0, g_cols, 1, NP_FG, NP_BG);
    for (i = 0; i < 4; i++) {
        int len = (int)np_slen(g_menu_titles[i]);
        unsigned short fg = NP_FG, bg = NP_BG;
        if (g_menu == i + 1) {
            fg = NP_WHITE;
            bg = NP_BLUE;
        }
        np_draw_text(g_menu_x[i], 0, g_menu_titles[i], fg, bg, len);
    }
}

static void np_draw_popup(void)
{
    int px, py, pw, ph, i;
    const char *const *items;
    int count;
    if (!g_menu)
        return;
    np_menu_popup_rect(&px, &py, &pw, &ph);
    np_draw_box(px, py, pw, ph, NP_BG);
    count = np_menu_item_count(g_menu);
    items = np_menu_items(g_menu);
    for (i = 0; i < count; i++) {
        unsigned short fg = NP_FG, bg = NP_BG;
        if (i == g_menu_sel) {
            fg = NP_WHITE;
            bg = NP_BLUE;
        }
        np_fill(px + 1, py + 1 + i, pw - 2, 1, fg, bg);
        np_draw_text(px + 2, py + 1 + i, items[i], fg, bg, pw - 4);
    }
}

static void np_draw_scrollbars(void)
{
    int rows = np_text_rows();
    int cols = np_text_cols();
    int total_lines = (int)np_line_count();
    int max_width = 1;
    unsigned pos;
    int i;
    int vx = g_cols - 1;
    int hy = g_rows - 1;
    /* вертикальная полоса */
    if (vx >= 0) {
        np_fill(vx, 1, 1, g_rows - 1, NP_FG, NP_BG);
        np_cell(vx, 1, '^', NP_FG, NP_LIGHT);
        np_cell(vx, g_rows - 2, 'v', NP_FG, NP_LIGHT);
        if (rows >= 3) {
            int track_y = 2;
            int track_h = g_rows - 3 - 1;
            if (track_h > 0) {
                int thumb_h, thumb_y;
                if (total_lines <= rows) {
                    thumb_h = track_h;
                    thumb_y = track_y;
                } else {
                    int max_top = total_lines - rows;
                    if (max_top < 1) max_top = 1;
                    thumb_h = (track_h * rows) / total_lines;
                    if (thumb_h < 1) thumb_h = 1;
                    if (thumb_h > track_h) thumb_h = track_h;
                    thumb_y = track_y +
                        (int)(((long)g_top_line * (track_h - thumb_h)) / max_top);
                }
                for (i = 0; i < track_h; i++) {
                    int y = track_y + i;
                    int in_thumb = (i >= thumb_y - track_y &&
                                    i < thumb_y - track_y + thumb_h);
                    np_cell(vx, y, ' ', NP_FG, in_thumb ? NP_LIGHT : NP_BG);
                }
            }
        }
        np_cell(vx, g_rows - 1, ' ', NP_FG, NP_BG);
    }
    /* горизонтальная полоса */
    if (hy >= 0) {
        np_fill(0, hy, g_cols - 1, 1, NP_FG, NP_BG);
        np_cell(0, hy, '<', NP_FG, NP_LIGHT);
        np_cell(g_cols - 2, hy, '>', NP_FG, NP_LIGHT);
        for (pos = 0u; pos < g_len; ) {
            unsigned s = pos, e;
            int w = 0;
            while (pos < g_len && g_buf[pos] != '\n')
                pos++;
            e = pos;
            while (s < e) {
                unsigned used;
                (void)np_utf8_decode(g_buf + s, e - s, &used);
                if (!used) used = 1u;
                s += used;
                w++;
            }
            if (w > max_width) max_width = w;
            if (pos < g_len) pos++;
        }
        if (cols >= 3) {
            int track_x = 1;
            int track_w = cols - 2;
            int thumb_w = track_w;
            int thumb_x = track_x;
            if (max_width > cols) {
                int max_left = max_width - cols;
                thumb_w = (track_w * cols) / max_width;
                if (thumb_w < 1) thumb_w = 1;
                if (thumb_w > track_w) thumb_w = track_w;
                thumb_x = track_x +
                    (int)(((long)g_left_col * (track_w - thumb_w)) / max_left);
            }
            for (i = 0; i < track_w; i++) {
                int x = track_x + i;
                int in_thumb = (i >= thumb_x - track_x &&
                                i < thumb_x - track_x + thumb_w);
                np_cell(x, hy, ' ', NP_FG, in_thumb ? NP_LIGHT : NP_BG);
            }
        }
    }
}

static void np_draw_text_area(void)
{
    int rows = np_text_rows();
    int cols = np_text_cols();
    unsigned sel_lo = 0u, sel_hi = 0u;
    int sel = 0;
    int cur_row = -1, cur_col = -1;
    int r;
    if (g_sel_active) {
        np_sel_bounds(&sel_lo, &sel_hi);
        if (sel_lo < sel_hi)
            sel = 1;
    }
    if (!g_menu && !g_prompt_mode && !g_confirm_active && !g_message_active) {
        unsigned cl = np_line_index(g_cursor);
        unsigned cc = np_col_index(g_cursor);
        if (cl >= g_top_line && cl < g_top_line + (unsigned)rows &&
            cc >= g_left_col && cc < g_left_col + (unsigned)cols) {
            cur_row = 1 + (int)(cl - g_top_line);
            cur_col = (int)(cc - g_left_col);
        }
    }
    for (r = 0; r < rows; r++) {
        unsigned line = g_top_line + (unsigned)r;
        unsigned ls, le, bp;
        int col = 0;
        np_fill(0, 1 + r, cols, 1, NP_FG, NP_BG);
        np_find_line(line, &ls, &le);
        bp = ls;
        while (bp < le) {
            unsigned used;
            uint32_t cp = np_utf8_decode(g_buf + bp, le - bp, &used);
            if (!used) break;
            if (col >= (int)g_left_col) {
                int x = col - (int)g_left_col;
                unsigned short fg = NP_FG, bg = NP_BG;
                if (x >= cols)
                    break;
                if (sel && bp >= sel_lo && bp < sel_hi) {
                    fg = NP_WHITE;
                    bg = NP_BLUE;
                }
                if (1 + r == cur_row && x == cur_col) {
                    unsigned short tf = fg, tb = bg;
                    fg = tb;
                    bg = tf;
                }
                if (g_tui)
                    meteorit_tui_put_cell_cp(x, 1 + r, cp, fg, bg);
                else
                    np_cell(x, 1 + r, (char)(cp < 128 ? cp : '?'), fg, bg);
            }
            bp += used;
            col++;
        }
        if (cur_row == 1 + r && cur_col >= 0 && cur_col < cols) {
            /* курсор в пустой позиции конца строки или после текста */
            int text_cols = col - (int)g_left_col;
            if (cur_col >= text_cols) {
                unsigned short fg = NP_BG, bg = NP_FG;
                np_cell(cur_col, 1 + r, ' ', fg, bg);
            }
        }
    }
}

static void np_draw_prompt(void)
{
    int bw = g_cols - 8;
    int bh = 6;
    int bx, by;
    int len;
    if (bw > 64) bw = 64;
    if (bw < 24) bw = 24;
    if (bw > g_cols) bw = g_cols;
    if (bh > g_rows) bh = g_rows;
    bx = (g_cols - bw) / 2;
    by = (g_rows - bh) / 2;
    np_draw_box(bx, by, bw, bh, NP_BG);
    np_fill(bx + 1, by + 1, bw - 2, 1, NP_WHITE, NP_BLUE);
    np_draw_text(bx + 2, by + 1,
                 g_prompt_mode == PROMPT_OPEN ? "Open" : "Save As",
                 NP_WHITE, NP_BLUE, bw - 4);
    np_draw_text(bx + 2, by + 2,
                 g_prompt_mode == PROMPT_OPEN ? "File name:" : "Save as:",
                 NP_FG, NP_BG, bw - 4);
    np_fill(bx + 2, by + 3, bw - 4, 1, NP_FG, NP_LIGHT);
    len = (int)np_slen(g_prompt);
    if (len > bw - 5) len = bw - 5;
    if (len < 0) len = 0;
    np_draw_text(bx + 3, by + 3, g_prompt + (np_slen(g_prompt) - (unsigned)len),
                 NP_FG, NP_LIGHT, len);
    np_cell(bx + 3 + len, by + 3, '_', NP_FG, NP_LIGHT);
    np_draw_text(bx + 2, by + 4, "Enter=OK  Esc=Cancel", NP_FG, NP_BG, bw - 4);
}

static void np_draw_confirm(void)
{
    int bw = 48, bh = 6, bx, by;
    if (bw > g_cols) bw = g_cols;
    if (bh > g_rows) bh = g_rows;
    bx = (g_cols - bw) / 2;
    by = (g_rows - bh) / 2;
    np_draw_box(bx, by, bw, bh, NP_BG);
    np_fill(bx + 1, by + 1, bw - 2, 1, NP_WHITE, NP_BLUE);
    np_draw_text(bx + 2, by + 1, "Notepad", NP_WHITE, NP_BLUE, bw - 4);
    np_draw_text(bx + 2, by + 2, "Save changes before closing?", NP_FG, NP_BG, bw - 4);
    np_draw_text(bx + 2, by + 4, "[Y] Yes   [N] No   [Esc] Cancel",
                 NP_FG, NP_BG, bw - 4);
}

static void np_draw_message(void)
{
    int bw = (int)np_slen(g_message) + 6;
    int bh = 5, bx, by;
    if (bw < 28) bw = 28;
    if (bw > g_cols) bw = g_cols;
    if (bh > g_rows) bh = g_rows;
    bx = (g_cols - bw) / 2;
    by = (g_rows - bh) / 2;
    np_draw_box(bx, by, bw, bh, NP_BG);
    np_fill(bx + 1, by + 1, bw - 2, 1, NP_WHITE, NP_BLUE);
    np_draw_text(bx + 2, by + 1, "Notepad", NP_WHITE, NP_BLUE, bw - 4);
    np_draw_text(bx + 2, by + 2, g_message, NP_FG, NP_BG, bw - 4);
    np_draw_text(bx + 2, by + 3, "Press Enter or Esc", NP_FG, NP_BG, bw - 4);
}

static void np_draw(void)
{
    if (g_cols <= 0 || g_rows <= 0)
        return;
    if (g_tui)
        meteorit_tui_cursor_visibility(0);
    np_fill(0, 0, g_cols, g_rows, NP_FG, NP_BG);
    np_draw_menu_bar();
    np_draw_text_area();
    np_draw_scrollbars();
    if (g_menu)
        np_draw_popup();
    if (g_prompt_mode)
        np_draw_prompt();
    if (g_confirm_active)
        np_draw_confirm();
    if (g_message_active)
        np_draw_message();
    if (g_tui)
        meteorit_tui_present();
}

/* --- действия меню/файлов ----------------------------------------------- */

static void np_show_message(const char *msg)
{
    np_copy(g_message, sizeof(g_message), msg ? msg : "");
    g_message_active = 1;
    g_menu = 0;
}

static void np_prompt_start(int mode, const char *initial)
{
    g_prompt_mode = mode;
    g_prompt[0] = '\0';
    if (initial) {
        np_copy(g_prompt, sizeof(g_prompt), initial);
    } else if (mode == PROMPT_SAVEAS && g_path[0]) {
        np_copy(g_prompt, sizeof(g_prompt), g_path);
    }
    g_prompt_len = np_slen(g_prompt);
    g_menu = 0;
}

static void np_execute_action(int act);

static void np_request_action(int act)
{
    if (act == ACT_EXIT && !g_dirty) {
        g_running = 0;
        return;
    }
    if (!g_dirty) {
        np_execute_action(act);
        return;
    }
    g_confirm_action = act;
    g_confirm_active = 1;
    g_menu = 0;
}

static void np_execute_action(int act)
{
    if (act == ACT_NEW) {
        np_replace_buffer("", 0u, 0, 0);
        g_top_line = 0u;
        g_left_col = 0u;
    } else if (act == ACT_OPEN) {
        g_prompt_after_action = 0;
        np_prompt_start(PROMPT_OPEN, "");
    } else if (act == ACT_EXIT) {
        g_running = 0;
    }
}

static void np_do_save(void)
{
    if (!g_path[0]) {
        np_prompt_start(PROMPT_SAVEAS, "");
        return;
    }
    if (!np_save_path(g_path))
        np_show_message("Unable to save file");
}

static void np_menu_activate(int menu, int item)
{
    g_menu = 0;
    if (menu == MENU_FILE) {
        if (item == 0) np_request_action(ACT_NEW);
        else if (item == 1) np_request_action(ACT_OPEN);
        else if (item == 2) np_do_save();
        else if (item == 3) np_prompt_start(PROMPT_SAVEAS, g_path);
        else if (item == 4) np_request_action(ACT_EXIT);
    } else if (menu == MENU_EDIT) {
        if (item == 0) { np_restore_undo(); np_ensure_visible(); }
        else if (item == 1) np_cut_selection();
        else if (item == 2) np_copy_selection();
        else if (item == 3) np_paste_clipboard();
        else if (item == 4) np_select_all();
    } else if (menu == MENU_VIEW) {
        /* Refresh — просто перерисуем. */
    } else if (menu == MENU_HELP) {
        np_show_message("Notepad for DeltaOS");
    }
    np_ensure_visible();
}

static void np_prompt_confirm(void)
{
    int mode = g_prompt_mode;
    char path[NP_PATH_MAX];
    np_copy(path, sizeof(path), g_prompt);
    g_prompt_mode = PROMPT_NONE;
    if (!path[0])
        return;
    if (mode == PROMPT_OPEN) {
        if (!np_load_path(path))
            np_show_message("File not found");
    } else if (mode == PROMPT_SAVEAS) {
        if (np_save_path(path)) {
            int act = g_prompt_after_action;
            g_prompt_after_action = 0;
            if (act)
                np_execute_action(act);
        } else {
            np_show_message("Unable to save file");
        }
    }
}

/* --- обработка клавиатуры ------------------------------------------------ */

static int np_ctrl_letter(int key, unsigned mods)
{
    if (key >= 1 && key <= 26)
        return 'a' + key - 1;
    if ((mods & 1u) && ((key >= 'a' && key <= 'z') ||
                        (key >= 'A' && key <= 'Z'))) {
        if (key >= 'A' && key <= 'Z')
            key = key - 'A' + 'a';
        return key;
    }
    return 0;
}

static void np_move_selection(int extend)
{
    if (!extend) {
        g_sel_active = 0;
    } else if (!g_sel_active) {
        g_sel_anchor = g_cursor;
        g_sel_active = 1;
    }
}

static void np_handle_menu_key(int key)
{
    int count = np_menu_item_count(g_menu);
    if (key == 27 || key == KEY_F10) {
        g_menu = 0;
        return;
    }
    if (key == KEY_UP) {
        g_menu_sel--;
        if (g_menu_sel < 0) g_menu_sel = count - 1;
    } else if (key == KEY_DOWN) {
        g_menu_sel++;
        if (g_menu_sel >= count) g_menu_sel = 0;
    } else if (key == KEY_LEFT) {
        g_menu = (g_menu == MENU_FILE) ? MENU_HELP : g_menu - 1;
        g_menu_sel = 0;
    } else if (key == KEY_RIGHT) {
        g_menu = (g_menu == MENU_HELP) ? MENU_FILE : g_menu + 1;
        g_menu_sel = 0;
    } else if (key == '\n' || key == '\r') {
        int menu = g_menu;
        int item = g_menu_sel;
        np_menu_activate(menu, item);
    } else if (key >= 32 && key < 127) {
        if (key == 'f' || key == 'F') { g_menu = MENU_FILE; g_menu_sel = 0; }
        else if (key == 'e' || key == 'E') { g_menu = MENU_EDIT; g_menu_sel = 0; }
        else if (key == 'v' || key == 'V') { g_menu = MENU_VIEW; g_menu_sel = 0; }
        else if (key == 'h' || key == 'H') { g_menu = MENU_HELP; g_menu_sel = 0; }
    }
}

static void np_handle_prompt_key(int key)
{
    if (key == 27) {
        g_prompt_mode = PROMPT_NONE;
        g_prompt_after_action = 0;
        return;
    }
    if (key == '\n' || key == '\r') {
        np_prompt_confirm();
        return;
    }
    if (key == 8 || key == 127 || key == KEY_DEL) {
        if (g_prompt_len > 0u) {
            g_prompt_len--;
            while (g_prompt_len > 0u &&
                   ((unsigned char)g_prompt[g_prompt_len] & 0xC0u) == 0x80u)
                g_prompt_len--;
            g_prompt[g_prompt_len] = '\0';
        }
        return;
    }
    if (key >= 32 && key != 127 && key < 0x110000) {
        char tmp[4];
        unsigned n = np_utf8_encode(key, tmp);
        if (g_prompt_len + n + 1u < sizeof(g_prompt)) {
            unsigned i;
            for (i = 0u; i < n; i++)
                g_prompt[g_prompt_len++] = tmp[i];
            g_prompt[g_prompt_len] = '\0';
        }
    }
}

static void np_handle_key(int key, unsigned mods)
{
    int ctrl;
    int shift = (mods & 2u) != 0u;
    if (g_message_active) {
        if (key)
            g_message_active = 0;
        return;
    }
    if (g_confirm_active) {
        if (key == 'y' || key == 'Y') {
            g_confirm_active = 0;
            if (g_path[0]) {
                if (np_save_path(g_path))
                    np_execute_action(g_confirm_action);
            } else {
                g_prompt_after_action = g_confirm_action;
                np_prompt_start(PROMPT_SAVEAS, "");
            }
        } else if (key == 'n' || key == 'N') {
            g_confirm_active = 0;
            np_execute_action(g_confirm_action);
        } else if (key == 27 || key == 'c' || key == 'C') {
            g_confirm_active = 0;
        }
        return;
    }
    if (g_prompt_mode) {
        np_handle_prompt_key(key);
        return;
    }
    if (g_menu) {
        np_handle_menu_key(key);
        return;
    }
    ctrl = np_ctrl_letter(key, mods);
    if (ctrl) {
        if (ctrl == 'q') { np_request_action(ACT_EXIT); return; }
        if (ctrl == 'n') { np_request_action(ACT_NEW); return; }
        if (ctrl == 'o') { np_request_action(ACT_OPEN); return; }
        if (ctrl == 's') {
            if ((mods & 2u) || !g_path[0])
                np_prompt_start(PROMPT_SAVEAS, g_path);
            else
                np_do_save();
            return;
        }
        if (ctrl == 'a') { np_select_all(); np_ensure_visible(); return; }
        if (ctrl == 'c') { np_copy_selection(); return; }
        if (ctrl == 'x') { np_cut_selection(); np_ensure_visible(); return; }
        if (ctrl == 'v') { np_paste_clipboard(); np_ensure_visible(); return; }
        if (ctrl == 'z') { np_restore_undo(); np_ensure_visible(); return; }
        return;
    }
    if (key == KEY_F10) {
        g_menu = MENU_FILE;
        g_menu_sel = 0;
        return;
    }
    if (key == KEY_F1) {
        np_show_message("Notepad for DeltaOS");
        return;
    }
    if (key == 27) {
        g_sel_active = 0;
        return;
    }
    if (key == KEY_UP) {
        np_move_selection(shift);
        np_move_vertical(-1);
        np_ensure_visible();
        return;
    }
    if (key == KEY_DOWN) {
        np_move_selection(shift);
        np_move_vertical(1);
        np_ensure_visible();
        return;
    }
    if (key == KEY_LEFT) {
        np_move_selection(shift);
        if (g_cursor > 0u)
            g_cursor = np_prev_pos(g_cursor);
        if (shift && g_cursor == g_sel_anchor)
            g_sel_active = 0;
        np_ensure_visible();
        return;
    }
    if (key == KEY_RIGHT) {
        np_move_selection(shift);
        if (g_cursor < g_len)
            g_cursor = np_next_pos(g_cursor);
        if (shift && g_cursor == g_sel_anchor)
            g_sel_active = 0;
        np_ensure_visible();
        return;
    }
    if (key == KEY_HOME) {
        np_move_selection(shift);
        np_move_home((mods & 1u) != 0u);
        np_ensure_visible();
        return;
    }
    if (key == KEY_END) {
        np_move_selection(shift);
        np_move_end((mods & 1u) != 0u);
        np_ensure_visible();
        return;
    }
    if (key == KEY_PGUP) {
        np_move_selection(shift);
        np_move_vertical(-np_text_rows());
        np_ensure_visible();
        return;
    }
    if (key == KEY_PGDN) {
        np_move_selection(shift);
        np_move_vertical(np_text_rows());
        np_ensure_visible();
        return;
    }
    if (key == KEY_DEL) {
        np_delete_key();
        np_ensure_visible();
        return;
    }
    if (key == 8 || key == 127) {
        np_backspace();
        np_ensure_visible();
        return;
    }
    if (key == '\n' || key == '\r') {
        np_insert_codepoint('\n');
        np_ensure_visible();
        return;
    }
    if (key == '\t') {
        np_insert_bytes(g_cursor, "    ", 4u);
        np_ensure_visible();
        return;
    }
    if (key >= 32 && key != 127 && key < 0x110000) {
        np_insert_codepoint(key);
        np_ensure_visible();
    }
}

/* --- мышь --------------------------------------------------------------- */

static int np_menu_title_at(int x)
{
    int i;
    for (i = 0; i < 4; i++) {
        int len = (int)np_slen(g_menu_titles[i]);
        if (x >= g_menu_x[i] - 1 && x <= g_menu_x[i] + len)
            return i + 1;
    }
    return 0;
}

static void np_mouse_click(int mx, int my)
{
    if (g_message_active) {
        g_message_active = 0;
        return;
    }
    if (g_confirm_active) {
        return;
    }
    if (g_prompt_mode)
        return;
    if (g_menu) {
        int px, py, pw, ph, count, item;
        const char *const *items;
        np_menu_popup_rect(&px, &py, &pw, &ph);
        count = np_menu_item_count(g_menu);
        items = np_menu_items(g_menu);
        (void)items;
        if (mx >= px && mx < px + pw && my >= py && my < py + ph) {
            item = my - (py + 1);
            if (item >= 0 && item < count) {
                int menu = g_menu;
                np_menu_activate(menu, item);
            } else {
                g_menu = 0;
            }
            return;
        }
        {
            int hit = np_menu_title_at(mx);
            if (my == 0 && hit) {
                if (g_menu == hit)
                    g_menu = 0;
                else {
                    g_menu = hit;
                    g_menu_sel = 0;
                }
            } else {
                g_menu = 0;
            }
        }
        return;
    }
    if (my == 0) {
        int hit = np_menu_title_at(mx);
        if (hit) {
            g_menu = hit;
            g_menu_sel = 0;
        }
        return;
    }
    if (mx == g_cols - 1 && my >= 1 && my < g_rows - 1) {
        int rows = np_text_rows();
        if (my == 1) {
            if (g_top_line > 0u) g_top_line--;
        } else if (my == g_rows - 2) {
            if (g_top_line + (unsigned)rows < np_line_count())
                g_top_line++;
        } else {
            int track_y = 2;
            int track_h = g_rows - 4;
            if (track_h > 0) {
                int rel = my - track_y;
                if (rel < 0) rel = 0;
                if (rel >= track_h) rel = track_h - 1;
                if (np_line_count() > (unsigned)rows) {
                    unsigned max_top = np_line_count() - (unsigned)rows;
                    g_top_line = (unsigned)(((long)rel * max_top) /
                                            (track_h > 1 ? track_h - 1 : 1));
                }
            }
        }
        return;
    }
    if (my == g_rows - 1 && mx >= 0 && mx < g_cols - 1) {
        int cols = np_text_cols();
        if (mx == 0) {
            if (g_left_col > 0u) g_left_col--;
        } else if (mx == g_cols - 2) {
            g_left_col++;
        } else if (cols > 2) {
            int rel = mx - 1;
            int track_w = cols - 2;
            if (rel >= track_w) rel = track_w - 1;
            g_left_col = (unsigned)(rel * 4);
        }
        return;
    }
    if (my >= 1 && my <= np_text_rows() && mx >= 0 && mx < np_text_cols()) {
        int row = (my - 1) + (int)g_top_line;
        unsigned col = (unsigned)(mx + (int)g_left_col);
        unsigned total = np_line_count();
        if (row < 0) row = 0;
        if ((unsigned)row >= total) row = (int)(total - 1u);
        g_cursor = np_pos_at_line_col((unsigned)row, col);
        g_sel_active = 0;
        np_ensure_visible();
    }
}

static int np_handle_mouse(void)
{
    int mx = 0, my = 0;
    unsigned buttons = 0;
    int pressed;
    if (g_tui) {
        int cw = meteorit_tui_cell_width();
        int ch = meteorit_tui_cell_height();
        if (!meteorit_tui_mouse_state(&mx, &my, &buttons))
            return 0;
        if (cw > 0) mx /= cw;
        if (ch > 0) my /= ch;
    } else {
        struct sys_mouse_info mi;
        if (!delta_mouse_state(&mi))
            return 0;
        mx = (int)mi.x / 12;
        my = (int)mi.y / 24;
        buttons = mi.buttons;
    }
    pressed = (buttons & 1u) && !(g_last_buttons & 1u);
    g_last_buttons = buttons;
    if (pressed) {
        np_mouse_click(mx, my);
        return 1;
    }
    return 0;
}

/* --- основной цикл ------------------------------------------------------ */

int delta_main(unsigned drive)
{
    int need_redraw = 1;
    (void)drive;
    g_buf = (char *)delta_alloc(NP_MAX);
    g_clip = (char *)delta_alloc(NP_CLIP_MAX);
    g_undo = (char *)delta_alloc(NP_MAX);
    if (!g_buf || !g_clip || !g_undo) {
        delta_serial_print("NOTEPAD: out of memory\n");
        return 1;
    }
    g_buf[0] = '\0';
    g_clip_len = 0u;
    g_len = 0u;
    g_cursor = 0u;
    g_dirty = 0;
    g_path[0] = '\0';
    g_sel_active = 0;
    g_menu = 0;
    g_prompt_mode = PROMPT_NONE;
    g_confirm_active = 0;
    g_message_active = 0;
    np_parse_args();
    if (!g_path[0]) {
        np_replace_buffer("", 0u, 0, 0);
    } else {
        np_update_title();
    }
    /* Notepad — самостоятельное окно (не viewport DeltaTerminal), поэтому
     * создаём окно напрямую, даже если запущен из командной строки. */
    g_tui = meteorit_tui_init_window(g_title, -1, -1, 720u, 480u);
    if (g_tui) {
        g_cols = meteorit_tui_cols();
        g_rows = meteorit_tui_rows();
        meteorit_tui_clear();
    } else {
        g_cols = (int)vga_screen_cols();
        g_rows = (int)vga_screen_rows();
        vga_cursor_set_visibility(0);
    }
    if (g_cols < 20) g_cols = 20;
    if (g_rows < 6) g_rows = 6;
    np_update_title();
    np_ensure_visible();
    delta_serial_print("NOTEPAD READY\n");
    while (g_running) {
        int key;
        unsigned mods;
        int cw = g_cols, cr = g_rows;
        if (g_tui) {
            cw = meteorit_tui_cols();
            cr = meteorit_tui_rows();
            if (cw != g_cols || cr != g_rows) {
                g_cols = cw;
                g_rows = cr;
                if (g_cols < 20) g_cols = 20;
                if (g_rows < 6) g_rows = 6;
                np_ensure_visible();
                need_redraw = 1;
            }
        }
        key = g_tui ? meteorit_tui_poll_key() : keyboard_poll_key();
        mods = g_tui ? meteorit_tui_mods() : keyboard_mods();
        if (key) {
            np_handle_key(key, mods);
            need_redraw = 1;
        }
        if (np_handle_mouse())
            need_redraw = 1;
        if (need_redraw) {
            np_draw();
            need_redraw = 0;
        }
        if (!key)
            delta_sleep_idle(g_tui ? 5u : 10u);
    }
    if (g_tui)
        meteorit_tui_shutdown();
    else
        vga_cursor_set_visibility(1);
    delta_free(g_undo);
    delta_free(g_clip);
    delta_free(g_buf);
    delta_serial_print("NOTEPAD QUIT\n");
    return 0;
}
