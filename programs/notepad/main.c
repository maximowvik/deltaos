/* programs/notepad/main.c — графический Notepad для DeltaOS.
 *
 * Полностью построен на Meteorit GUI/DGL и системных виджетах
 * libmeteorit-gui (mg_*), без TUI/VGA. Классический интерфейс Windows
 * Notepad: меню File/Edit/View/Help, область редактирования, полосы
 * прокрутки, диалоги открытия/сохранения/подтверждения, динамический
 * заголовок с именем файла и признаком несохранённых изменений (*).
 */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "resources.h"
#include "meteorit_gui.h"

#define NP_MAX       262144u
#define NP_CLIP_MAX  32768u
#define NP_PATH_MAX  256u
#define NP_TITLE_MAX 128u

#define MENU_FILE 1
#define MENU_EDIT 2
#define MENU_VIEW 3
#define MENU_HELP 4

#define DLG_NONE    0
#define DLG_OPEN    1
#define DLG_SAVEAS  2
#define DLG_CONFIRM 3
#define DLG_MESSAGE 4

#define ACT_NONE 0
#define ACT_NEW  1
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

static MeteoritWindow *g_win;
static MeteoritDisplay *g_dpy;
static DGLContext *g_ctx;
static DGLFont *g_font;
static mg_canvas_t g_cv;
static mg_theme_t g_theme;
static int g_win_w = 720, g_win_h = 480;
static int g_cell_w = 12, g_cell_h = 24;
static int g_running = 1;
static unsigned g_frame;
static int g_redraw = 1;

static int g_menu;
static int g_menu_sel;
static int g_dialog;
static char g_prompt[NP_PATH_MAX];
static unsigned g_prompt_len;
static int g_after_action;
static int g_confirm_action;
static char g_message[NP_PATH_MAX];

/* --- строки и UTF-8 ------------------------------------------------------ */

static unsigned np_slen(const char *s)
{
    unsigned n = 0u;
    while (s && s[n]) n++;
    return n;
}

static void np_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0u;
    if (!dst || !cap) return;
    while (src && src[i] && i + 1u < cap) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void np_append(char *dst, unsigned cap, unsigned *pos, const char *src)
{
    if (!dst || !cap || !pos) return;
    while (src && *src && *pos + 1u < cap) dst[(*pos)++] = *src++;
    dst[*pos] = '\0';
}

static int np_starts_with(const char *s, const char *pre)
{
    if (!s || !pre) return 0;
    while (*pre) { if (*s != *pre) return 0; s++; pre++; }
    return 1;
}

static unsigned np_utf8_size(unsigned char c)
{
    if (c < 0x80u) return 1u;
    if ((c & 0xE0u) == 0xC0u) return 2u;
    if ((c & 0xF0u) == 0xE0u) return 3u;
    if ((c & 0xF8u) == 0xF0u) return 4u;
    return 1u;
}

static unsigned np_utf8_encode(int cp, char *out)
{
    unsigned n = 0u;
    if (cp < 0) cp = '?';
    if (cp < 0x80) out[n++] = (char)cp;
    else if (cp < 0x800) {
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
    if (!len) { if (used) *used = 0u; return 0u; }
    if (p[0] < 0x80u) cp = p[0];
    else if ((p[0] & 0xE0u) == 0xC0u && len >= 2u && (p[1] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu); n = 2u;
    } else if ((p[0] & 0xF0u) == 0xE0u && len >= 3u && (p[1] & 0xC0u) == 0x80u &&
               (p[2] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x0Fu) << 12) |
             ((uint32_t)(p[1] & 0x3Fu) << 6) | (uint32_t)(p[2] & 0x3Fu); n = 3u;
    } else if ((p[0] & 0xF8u) == 0xF0u && len >= 4u && (p[1] & 0xC0u) == 0x80u &&
               (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(p[0] & 0x07u) << 18) | ((uint32_t)(p[1] & 0x3Fu) << 12) |
             ((uint32_t)(p[2] & 0x3Fu) << 6) | (uint32_t)(p[3] & 0x3Fu); n = 4u;
    } else { cp = '?'; }
    if (used) *used = n;
    return cp;
}

/* --- заголовок и файл ---------------------------------------------------- */

static const char *np_basename(const char *path)
{
    const char *base = path ? path : "";
    const char *p;
    for (p = base; *p; p++)
        if (*p == '/' || *p == ':' || *p == '\\') base = p + 1;
    return base;
}

static void np_update_title(void)
{
    const char *base = np_basename(g_path);
    char full[NP_TITLE_MAX];
    unsigned pos = 0u;
    if (!base || !base[0]) base = "Untitled.txt";
    full[0] = '\0';
    np_append(full, sizeof(full), &pos, base);
    if (g_dirty) np_append(full, sizeof(full), &pos, "*");
    np_append(full, sizeof(full), &pos, " - Notepad");
    np_copy(g_title, sizeof(g_title), full);
    if (g_win) {
        char t[32];
        np_copy(t, sizeof(t), g_title);
        (void)meteorit_window_set_title(g_win, t);
    }
    (void)delta_set_process_name(g_title);
}

static void np_mark_dirty(void)
{
    if (!g_dirty) { g_dirty = 1; np_update_title(); }
}

static void np_capture_undo(void)
{
    unsigned i;
    if (!g_undo) return;
    for (i = 0u; i < g_len; i++) g_undo[i] = g_buf[i];
    g_undo_len = g_len;
    g_undo_cursor = g_cursor;
    g_undo_valid = 1;
}

static void np_restore_undo(void)
{
    unsigned i;
    if (!g_undo_valid || !g_undo) return;
    for (i = 0u; i < g_undo_len; i++) g_buf[i] = g_undo[i];
    g_len = g_undo_len;
    g_cursor = g_undo_cursor;
    g_dirty = 1;
    g_sel_active = 0;
    g_undo_valid = 0;
    np_update_title();
    g_redraw = 1;
}

static void np_reset_view(void)
{
    g_cursor = 0u;
    g_top_line = 0u;
    g_left_col = 0u;
    g_sel_active = 0;
    g_undo_valid = 0;
}

static void np_replace_buffer(const char *data, unsigned len, int dirty,
                              const char *path)
{
    unsigned i;
    if (len > NP_MAX) len = NP_MAX;
    for (i = 0u; i < len; i++) g_buf[i] = data[i];
    g_len = len;
    np_reset_view();
    g_dirty = dirty ? 1 : 0;
    if (path) np_copy(g_path, sizeof(g_path), path);
    else g_path[0] = '\0';
    np_update_title();
    g_redraw = 1;
}

static int np_load_path(const char *path)
{
    unsigned len = 0u;
    if (!path || !path[0]) return 0;
    if (!fs_file_read(path, g_buf, NP_MAX, &len)) return 0;
    if (len > NP_MAX) len = NP_MAX;
    g_len = len;
    np_reset_view();
    g_dirty = 0;
    np_copy(g_path, sizeof(g_path), path);
    np_update_title();
    g_redraw = 1;
    return 1;
}

static int np_save_path(const char *path)
{
    if (!path || !path[0]) return 0;
    if (!fs_file_write(path, g_buf, g_len)) return 0;
    np_copy(g_path, sizeof(g_path), path);
    g_dirty = 0;
    np_update_title();
    g_redraw = 1;
    return 1;
}

static void np_parse_args(void)
{
    char args[NP_PATH_MAX];
    unsigned n;
    char *p;
    args[0] = '\0';
    n = delta_prog_args(args, (unsigned)sizeof(args) - 1u);
    if (n >= sizeof(args)) n = (unsigned)sizeof(args) - 1u;
    args[n] = '\0';
    p = args;
    while (*p == ' ' || *p == '\t') p++;
    if (np_starts_with(p, "--open=")) p += 7;
    else if (np_starts_with(p, "--exec=")) p += 7;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return;
    {
        unsigned i = 0u;
        while (p[i] && p[i] != ' ' && p[i] != '\t' && i + 1u < sizeof(g_path)) {
            g_path[i] = p[i]; i++;
        }
        g_path[i] = '\0';
    }
    if (g_path[0] && !np_load_path(g_path)) {
        /* Новый файл с именем united.txt: до сохранения он считается
         * изменённым и в заголовке стоит звёздочка. */
        np_replace_buffer("", 0u, 1, g_path);
    }
}

/* --- редактирование буфера ----------------------------------------------- */

static unsigned np_prev_pos(unsigned pos)
{
    if (pos == 0u) return 0u;
    pos--;
    while (pos > 0u && ((unsigned char)g_buf[pos] & 0xC0u) == 0x80u) pos--;
    return pos;
}

static unsigned np_next_pos(unsigned pos)
{
    if (pos >= g_len) return g_len;
    pos += np_utf8_size((unsigned char)g_buf[pos]);
    if (pos > g_len) pos = g_len;
    return pos;
}

static void np_sel_bounds(unsigned *lo, unsigned *hi)
{
    if (!g_sel_active) { *lo = *hi = g_cursor; return; }
    if (g_sel_anchor < g_cursor) { *lo = g_sel_anchor; *hi = g_cursor; }
    else { *lo = g_cursor; *hi = g_sel_anchor; }
}

static void np_delete_range(unsigned lo, unsigned hi)
{
    unsigned i;
    if (lo >= hi || hi > g_len) return;
    np_capture_undo();
    for (i = hi; i < g_len; i++) g_buf[lo + (i - hi)] = g_buf[i];
    g_len -= hi - lo;
    if (g_cursor >= hi) g_cursor -= hi - lo;
    else if (g_cursor > lo) g_cursor = lo;
    g_sel_active = 0;
    np_mark_dirty();
    g_redraw = 1;
}

static void np_insert_bytes(unsigned pos, const char *s, unsigned n)
{
    unsigned i;
    if (!s || !n || pos > g_len) return;
    if (g_len + n > NP_MAX) return;
    np_capture_undo();
    for (i = g_len; i > pos; i--) g_buf[i + n - 1u] = g_buf[i - 1u];
    for (i = 0u; i < n; i++) g_buf[pos + i] = s[i];
    g_len += n;
    if (g_cursor >= pos) g_cursor += n;
    np_mark_dirty();
    g_redraw = 1;
}

static void np_delete_selection_or(void)
{
    unsigned lo, hi;
    np_sel_bounds(&lo, &hi);
    if (g_sel_active && lo < hi) np_delete_range(lo, hi);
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
        if (lo < hi) np_delete_range(lo, hi);
        return;
    }
    if (g_cursor == 0u) return;
    lo = np_prev_pos(g_cursor);
    np_delete_range(lo, g_cursor);
}

static void np_delete_key(void)
{
    unsigned lo, hi;
    if (g_sel_active) {
        np_sel_bounds(&lo, &hi);
        if (lo < hi) np_delete_range(lo, hi);
        return;
    }
    if (g_cursor >= g_len) return;
    hi = np_next_pos(g_cursor);
    np_delete_range(g_cursor, hi);
}

static void np_copy_selection(void)
{
    unsigned lo, hi, n, i;
    if (!g_sel_active) return;
    np_sel_bounds(&lo, &hi);
    n = hi - lo;
    if (n > NP_CLIP_MAX) n = NP_CLIP_MAX;
    for (i = 0u; i < n; i++) g_clip[i] = g_buf[lo + i];
    g_clip_len = n;
}

static void np_cut_selection(void)
{
    unsigned lo, hi;
    if (!g_sel_active) return;
    np_sel_bounds(&lo, &hi);
    if (lo >= hi) return;
    np_copy_selection();
    np_delete_range(lo, hi);
}

static void np_paste_clipboard(void)
{
    if (!g_clip_len) return;
    np_delete_selection_or();
    np_insert_bytes(g_cursor, g_clip, g_clip_len);
}

static void np_select_all(void)
{
    g_sel_anchor = 0u;
    g_cursor = g_len;
    g_sel_active = (g_len > 0u);
    g_redraw = 1;
}

/* --- строки и курсор ----------------------------------------------------- */

static unsigned np_line_start(unsigned pos)
{
    unsigned s = pos;
    if (s > g_len) s = g_len;
    while (s > 0u && g_buf[s - 1u] != '\n') s--;
    return s;
}

static unsigned np_line_end(unsigned pos)
{
    unsigned e = pos;
    if (e > g_len) e = g_len;
    while (e < g_len && g_buf[e] != '\n') e++;
    return e;
}

static unsigned np_line_index(unsigned pos)
{
    unsigned i, line = 0u;
    if (pos > g_len) pos = g_len;
    for (i = 0u; i < pos; i++) if (g_buf[i] == '\n') line++;
    return line;
}

static unsigned np_col_index(unsigned pos)
{
    unsigned i = np_line_start(pos);
    unsigned col = 0u;
    while (i < pos && i < g_len) { i = np_next_pos(i); col++; }
    return col;
}

static void np_find_line(unsigned target, unsigned *start, unsigned *end)
{
    unsigned pos = 0u, line = 0u;
    while (pos <= g_len) {
        unsigned s = pos;
        if (line == target) {
            while (pos < g_len && g_buf[pos] != '\n') pos++;
            *start = s; *end = pos; return;
        }
        while (pos < g_len && g_buf[pos] != '\n') pos++;
        if (pos >= g_len) break;
        pos++; line++;
    }
    *start = g_len; *end = g_len;
}

static unsigned np_pos_at_line_col(unsigned line, unsigned col)
{
    unsigned s, e, pos, c = 0u;
    np_find_line(line, &s, &e);
    pos = s;
    while (pos < e && c < col) { pos = np_next_pos(pos); c++; }
    return pos;
}

static unsigned np_line_count(void)
{
    return np_line_index(g_len) + 1u;
}

static int np_text_cols(void)
{
    int w = g_win_w - 4 - 18;
    int c = w / (g_cell_w > 0 ? g_cell_w : 12);
    if (c < 1) c = 1;
    return c;
}

static int np_text_rows(void)
{
    int h = g_win_h - g_cell_h - 20 - 4;
    int r = h / (g_cell_h > 0 ? g_cell_h : 24);
    if (r < 1) r = 1;
    return r;
}

static void np_ensure_visible(void)
{
    unsigned line = np_line_index(g_cursor);
    unsigned col = np_col_index(g_cursor);
    unsigned rows = (unsigned)np_text_rows();
    unsigned cols = (unsigned)np_text_cols();
    if (line < g_top_line) g_top_line = line;
    if (line >= g_top_line + rows) g_top_line = line - rows + 1u;
    if (col < g_left_col) g_left_col = col;
    if (col >= g_left_col + cols) g_left_col = col - cols + 1u;
    if (g_top_line > 0u && g_top_line + rows > np_line_count())
        g_top_line = np_line_count() > rows ? np_line_count() - rows : 0u;
}

static void np_move_home(int ctrl)
{
    g_cursor = ctrl ? 0u : np_line_start(g_cursor);
    g_sel_active = 0;
    np_ensure_visible();
    g_redraw = 1;
}

static void np_move_end(int ctrl)
{
    g_cursor = ctrl ? g_len : np_line_end(g_cursor);
    g_sel_active = 0;
    np_ensure_visible();
    g_redraw = 1;
}

static void np_move_vertical(int delta)
{
    unsigned line = np_line_index(g_cursor);
    unsigned col = np_col_index(g_cursor);
    long target = (long)line + delta;
    unsigned total = np_line_count();
    if (target < 0) target = 0;
    if ((unsigned)target >= total) target = (long)(total - 1u);
    g_cursor = np_pos_at_line_col((unsigned)target, col);
    g_sel_active = 0;
    np_ensure_visible();
    g_redraw = 1;
}

/* --- рисование через системные виджеты mg_* ------------------------------ */

static void np_draw_text(int x, int y, const char *s, uint32_t fg, uint32_t bg,
                         int max_cells)
{
    if (!s || max_cells <= 0) return;
    (void)mg_draw_text(&g_cv, x, y, s, fg, bg, max_cells);
}

static int np_menu_count(int menu)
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
    static const char *const fi[] = { "New", "Open...", "Save", "Save As...", "Exit" };
    static const char *const ei[] = { "Undo", "Cut", "Copy", "Paste", "Select All" };
    static const char *const vi[] = { "Refresh" };
    static const char *const hi[] = { "About Notepad" };
    switch (menu) {
    case MENU_FILE: return fi;
    case MENU_EDIT: return ei;
    case MENU_VIEW: return vi;
    case MENU_HELP: return hi;
    default: return 0;
    }
}

static int np_menu_bar_h(void) { return g_cell_h + 4; }
static int np_menu_title_x(int i)
{
    static const int off[4] = { 6, 70, 134, 206 };
    return off[i];
}

static void np_menu_popup_rect(int *x, int *y, int *w, int *h)
{
    int menu = g_menu;
    int count = np_menu_count(menu);
    const char *const *items = np_menu_items(menu);
    int mw = 8, i;
    for (i = 0; i < count; i++) {
        int len = (int)np_slen(items[i]) * g_cell_w + 28;
        if (len > mw) mw = len;
    }
    if (mw > g_win_w - 3) mw = g_win_w - 3;
    *x = np_menu_title_x(menu - 1);
    if (*x + mw > g_win_w - 2) *x = g_win_w - mw - 2;
    if (*x < 0) *x = 0;
    *y = np_menu_bar_h();
    *w = mw;
    *h = count * (g_cell_h + 2) + 4;
}

static void np_draw_text_area(void)
{
    int menu_h = np_menu_bar_h();
    int sb_w = 16, sb_h = 16;
    int tx = 2, ty = menu_h + 1;
    int tw = g_win_w - tx - sb_w - 2;
    int th = g_win_h - ty - sb_h - 2;
    int cols = np_text_cols(), rows = np_text_rows();
    unsigned line, lo = 0u, hi = 0u;
    mg_rect_t r;
    if (g_sel_active) np_sel_bounds(&lo, &hi);
    r.x = tx - 1; r.y = ty - 1; r.w = tw + 2; r.h = th + 2;
    mg_draw_panel(&g_cv, &g_theme, &r, 1);
    (void)mg_fill_rect(&g_cv, tx, ty, tw, th, 0xFFFFFFFFu);
    for (line = g_top_line; line < g_top_line + (unsigned)rows && line < np_line_count(); line++) {
        unsigned s, e, pos;
        unsigned col = 0u;
        dgl_cell_t cells[96];
        int n = 0;
        int y = ty + (int)(line - g_top_line) * g_cell_h;
        np_find_line(line, &s, &e);
        pos = s;
        while (pos < e) {
            unsigned used = 0u;
            uint32_t cp = np_utf8_decode(g_buf + pos, e - pos, &used);
            int selected = (g_sel_active && pos >= lo && pos < hi);
            if (col >= g_left_col && col < g_left_col + (unsigned)cols) {
                if (n < 96) {
                    cells[n].ch = cp;
                    cells[n].fg = selected ? 0xFFFFFFFFu : 0xFF000000u;
                    cells[n].bg = selected ? 0xFF000080u : 0xFFFFFFFFu;
                    cells[n].fg_idx = 0u;
                    cells[n].bg_idx = 0u;
                    n++;
                }
            }
            if (!used) used = 1u;
            pos += used;
            col++;
        }
        if (n > 0)
            mg_draw_cells(&g_cv, tx + (int)(g_left_col > 0u ? 0u : 0u), y, n, 1, cells);
        (void)cols;
    }
    /* Курсор: вертикальная чёрная полоска в позиции ввода. */
    if (!g_dialog) {
        unsigned cl = np_line_index(g_cursor);
        unsigned cc = np_col_index(g_cursor);
        if (cl >= g_top_line && cl < g_top_line + (unsigned)rows &&
            cc >= g_left_col && cc < g_left_col + (unsigned)cols) {
            int cx = tx + (int)(cc - g_left_col) * g_cell_w;
            int cy = ty + (int)(cl - g_top_line) * g_cell_h;
            mg_fill_rect(&g_cv, cx, cy + 2, 2, g_cell_h - 4, 0xFF000000u);
        }
    }
    /* Полосы прокрутки (системные bevel-панели + бегунки). */
    {
        mg_rect_t vs = { g_win_w - sb_w - 1, ty, sb_w, g_win_h - ty - sb_h - 2 };
        mg_rect_t hs = { tx, g_win_h - sb_h - 1, tw, sb_h };
        mg_rect_t vthumb, hthumb;
        int total = (int)np_line_count(), vis = rows;
        int track = vs.h - 4;
        int th2 = total > 0 ? track * vis / total : track;
        if (th2 < 14) th2 = 14;
        if (th2 > track) th2 = track;
        int vpos = total > vis ? (int)(g_top_line * (unsigned)(track - th2)) / (total - vis) : 0;
        mg_draw_panel(&g_cv, &g_theme, &vs, 1);
        vthumb.x = vs.x + 2; vthumb.y = vs.y + 2 + vpos; vthumb.w = vs.w - 4; vthumb.h = th2;
        mg_fill_rect(&g_cv, vthumb.x, vthumb.y, vthumb.w, vthumb.h, 0xFFC0C0C0u);
        mg_draw_bevel(&g_cv, vthumb.x, vthumb.y, vthumb.w, vthumb.h, 0xFFC0C0C0u, 0);
        mg_draw_panel(&g_cv, &g_theme, &hs, 1);
        hthumb.x = hs.x + 2; hthumb.y = hs.y + 2; hthumb.h = hs.h - 4;
        hthumb.w = (int)np_text_cols() > 0 ? (cols * hs.w) / (cols + 20) : 20;
        if (hthumb.w < 14) hthumb.w = 14;
        if (hthumb.w > hs.w - 4) hthumb.w = hs.w - 4;
        mg_draw_bevel(&g_cv, hthumb.x, hthumb.y, hthumb.w, hthumb.h, 0xFFC0C0C0u, 0);
    }
}

static void np_draw_menu_bar(void)
{
    static const char *titles[4] = { "File", "Edit", "View", "Help" };
    int h = np_menu_bar_h();
    int i;
    mg_fill_rect(&g_cv, 0, 0, g_win_w, h, 0xFFC0C0C0u);
    mg_fill_rect(&g_cv, 0, h - 2, g_win_w, 2, 0xFF808080u);
    for (i = 0; i < 4; i++) {
        int x = np_menu_title_x(i);
        int w = (int)np_slen(titles[i]) * g_cell_w + 12;
        if (g_menu == i + 1) {
            mg_fill_rect(&g_cv, x, 1, w, h - 3, 0xFF000080u);
            np_draw_text(x + 6, 2, titles[i], 0xFFFFFFFFu, 0xFF000080u, 16);
        } else {
            np_draw_text(x + 6, 2, titles[i], 0xFF000000u, 0xFFC0C0C0u, 16);
        }
    }
}

static void np_draw_popup(void)
{
    int px, py, pw, ph, i, count;
    const char *const *items;
    if (!g_menu) return;
    items = np_menu_items(g_menu);
    count = np_menu_count(g_menu);
    np_menu_popup_rect(&px, &py, &pw, &ph);
    mg_draw_bevel(&g_cv, px, py, pw, ph, 0xFFC0C0C0u, 0);
    for (i = 0; i < count; i++) {
        int row_h = g_cell_h + 2;
        int ry = py + 2 + i * row_h;
        uint32_t fg = 0xFF000000u, bg = 0xFFC0C0C0u;
        if (i == g_menu_sel) { fg = 0xFFFFFFFFu; bg = 0xFF000080u; mg_fill_rect(&g_cv, px + 2, ry, pw - 4, row_h, bg); }
        np_draw_text(px + 8, ry + 1, items[i], fg, bg, 40);
    }
}

static void np_draw_dialog(void)
{
    int w = 470, h = 170;
    int x = (g_win_w - w) / 2, y = (g_win_h - h) / 2;
    int bw = 82, bh = 28, by;
    mg_rect_t br;
    if (!g_dialog) return;
    if (g_dialog == DLG_CONFIRM || g_dialog == DLG_MESSAGE) h = 160;
    y = (g_win_h - h) / 2;
    mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, 0xFF808080u);
    mg_draw_bevel(&g_cv, x, y, w, h, 0xFFC0C0C0u, 0);
    mg_fill_rect(&g_cv, x + 3, y + 3, w - 6, 26, 0xFF000080u);
    np_draw_text(x + 10, y + 5, g_dialog == DLG_OPEN ? "Open" :
                 g_dialog == DLG_SAVEAS ? "Save As" :
                 g_dialog == DLG_CONFIRM ? "Notepad" : "About Notepad",
                 0xFFFFFFFFu, 0xFF000080u, 30);
    if (g_dialog == DLG_OPEN || g_dialog == DLG_SAVEAS) {
        np_draw_text(x + 12, y + 46,
                     g_dialog == DLG_OPEN ? "File name:" : "File name:",
                     0xFF000000u, 0xFFC0C0C0u, 30);
        {
            mg_rect_t er = { x + 12, y + 74, w - 24, 28 };
            mg_draw_panel(&g_cv, &g_theme, &er, 1);
            mg_fill_rect(&g_cv, er.x + 1, er.y + 1, er.w - 2, er.h - 2, 0xFFFFFFFFu);
            np_draw_text(er.x + 4, er.y + 2, g_prompt, 0xFF000000u, 0xFFFFFFFFu, 48);
            mg_fill_rect(&g_cv, er.x + 4 + (int)g_prompt_len * g_cell_w,
                         er.y + 4, 2, g_cell_h - 4, 0xFF000000u);
        }
        by = y + h - 42;
        br.x = x + w - bw * 2 - 24; br.y = by; br.w = bw; br.h = bh;
        mg_draw_button_ex(&g_cv, &g_theme, &br, "OK", 0, 8);
        br.x = x + w - bw - 12;
        mg_draw_button_ex(&g_cv, &g_theme, &br, "Cancel", 0, 10);
    } else if (g_dialog == DLG_CONFIRM) {
        np_draw_text(x + 18, y + 52, g_message, 0xFF000000u, 0xFFC0C0C0u, 48);
        np_draw_text(x + 18, y + 82, "Save changes before closing?", 0xFF000000u, 0xFFC0C0C0u, 48);
        by = y + h - 42;
        br.x = x + 18; br.y = by; br.w = bw; br.h = bh;
        mg_draw_button_ex(&g_cv, &g_theme, &br, "Yes", 0, 8);
        br.x = x + 18 + bw + 10;
        mg_draw_button_ex(&g_cv, &g_theme, &br, "No", 0, 8);
        br.x = x + 18 + (bw + 10) * 2;
        mg_draw_button_ex(&g_cv, &g_theme, &br, "Cancel", 0, 10);
    } else {
        np_draw_text(x + 18, y + 52, g_message, 0xFF000000u, 0xFFC0C0C0u, 48);
        np_draw_text(x + 18, y + 80, "DeltaOS Notepad — Meteorit GUI", 0xFF000000u, 0xFFC0C0C0u, 48);
        by = y + h - 42;
        br.x = x + (w - bw) / 2; br.y = by; br.w = bw; br.h = bh;
        mg_draw_button_ex(&g_cv, &g_theme, &br, "OK", 0, 8);
    }
}

static void np_draw_status(void)
{
    /* Небольшая строка состояния под меню не нужна: поле редактирования
     * занимает всё окно, как в классическом Notepad. */
}

static void np_render(void)
{
    if (!g_dialog) {
        mg_fill_rect(&g_cv, 0, np_menu_bar_h(), g_win_w,
                     g_win_h - np_menu_bar_h(), 0xFFC0C0C0u);
    }
    np_draw_text_area();
    np_draw_menu_bar();
    np_draw_popup();
    if (g_dialog) np_draw_dialog();
    np_draw_status();
    (void)meteorit_window_present(g_win, g_frame++);
}

/* --- диалоги и действия -------------------------------------------------- */

static void np_do_action(int action)
{
    g_menu = 0;
    if (action == ACT_NEW) {
        np_replace_buffer("", 0u, 0, 0);
        g_dialog = DLG_NONE;
    } else if (action == ACT_OPEN) {
        g_dialog = DLG_OPEN;
        np_copy(g_prompt, sizeof(g_prompt), g_path[0] ? g_path : "");
        g_prompt_len = np_slen(g_prompt);
    } else if (action == ACT_EXIT) {
        g_running = 0;
    }
    g_redraw = 1;
}

static void np_request(int action)
{
    if (g_dirty && (action == ACT_EXIT || action == ACT_NEW || action == ACT_OPEN)) {
        g_dialog = DLG_CONFIRM;
        g_confirm_action = action;
        np_copy(g_message, sizeof(g_message),
                action == ACT_EXIT ? "Exit Notepad?" :
                action == ACT_NEW ? "Start a new document?" : "Open another file?");
        g_redraw = 1;
    } else {
        np_do_action(action);
    }
}

static void np_open_dialog_confirm(void)
{
    if (g_confirm_action == ACT_EXIT) np_do_action(ACT_EXIT);
    else if (g_confirm_action == ACT_NEW) np_do_action(ACT_NEW);
    else if (g_confirm_action == ACT_OPEN) np_do_action(ACT_OPEN);
}

static void np_confirm_yes(void)
{
    g_dialog = DLG_NONE;
    if (g_path[0]) {
        if (!np_save_path(g_path)) {
            g_dialog = DLG_MESSAGE;
            np_copy(g_message, sizeof(g_message), "Cannot save file");
            return;
        }
        np_open_dialog_confirm();
    } else {
        g_dialog = DLG_SAVEAS;
        g_prompt[0] = '\0';
        g_prompt_len = 0u;
        g_after_action = g_confirm_action;
    }
    g_redraw = 1;
}

static void np_save(void)
{
    if (g_path[0]) {
        if (!np_save_path(g_path)) {
            g_dialog = DLG_MESSAGE;
            np_copy(g_message, sizeof(g_message), "Cannot save file");
        }
    } else {
        g_dialog = DLG_SAVEAS;
        g_prompt[0] = '\0';
        g_prompt_len = 0u;
    }
    g_redraw = 1;
}

static void np_save_as_done(void)
{
    if (!g_prompt[0]) return;
    if (!np_save_path(g_prompt)) {
        g_dialog = DLG_MESSAGE;
        np_copy(g_message, sizeof(g_message), "Cannot save file");
        g_after_action = ACT_NONE;
        return;
    }
    g_dialog = DLG_NONE;
    if (g_after_action) {
        int a = g_after_action;
        g_after_action = ACT_NONE;
        np_do_action(a);
    }
}

static void np_open_done(void)
{
    if (!g_prompt[0]) return;
    if (!np_load_path(g_prompt)) {
        g_dialog = DLG_MESSAGE;
        np_copy(g_message, sizeof(g_message), "File not found");
        return;
    }
    g_dialog = DLG_NONE;
    g_redraw = 1;
}

static void np_menu_action(int menu, int item)
{
    if (menu == MENU_FILE) {
        if (item == 0) np_request(ACT_NEW);
        else if (item == 1) np_request(ACT_OPEN);
        else if (item == 2) np_save();
        else if (item == 3) {
            g_dialog = DLG_SAVEAS;
            np_copy(g_prompt, sizeof(g_prompt), g_path);
            g_prompt_len = np_slen(g_prompt);
            g_after_action = ACT_NONE;
        } else if (item == 4) np_request(ACT_EXIT);
    } else if (menu == MENU_EDIT) {
        if (item == 0) np_restore_undo();
        else if (item == 1) np_cut_selection();
        else if (item == 2) np_copy_selection();
        else if (item == 3) np_paste_clipboard();
        else if (item == 4) np_select_all();
    } else if (menu == MENU_VIEW) {
        g_redraw = 1;
    } else if (menu == MENU_HELP) {
        g_dialog = DLG_MESSAGE;
        np_copy(g_message, sizeof(g_message), "Notepad 1.0 — DeltaOS");
    }
    if (g_dialog == DLG_NONE) g_menu = 0;
    g_redraw = 1;
}

/* --- ввод ---------------------------------------------------------------- */

static int np_ctrl_letter(unsigned key)
{
    switch (key) {
    case 30: return 'a'; case 48: return 'b'; case 46: return 'c';
    case 32: return 'd'; case 18: return 'e'; case 33: return 'f';
    case 34: return 'g'; case 35: return 'h'; case 23: return 'i';
    case 36: return 'j'; case 37: return 'k'; case 38: return 'l';
    case 50: return 'm'; case 49: return 'n'; case 24: return 'o';
    case 25: return 'p'; case 16: return 'q'; case 19: return 'r';
    case 31: return 's'; case 20: return 't'; case 22: return 'u';
    case 47: return 'v'; case 17: return 'w'; case 45: return 'x';
    case 21: return 'y'; case 44: return 'z';
    default: return 0;
    }
}

static void np_prompt_key(unsigned key, unsigned mods, uint32_t cp, int text_ev)
{
    if (text_ev) {
        if (cp >= 32u && cp < 127u || cp >= 128u) {
            if (g_prompt_len + 1u < sizeof(g_prompt)) {
                if (cp < 127u) g_prompt[g_prompt_len++] = (char)cp;
                else g_prompt_len += np_utf8_encode((int)cp, g_prompt + g_prompt_len);
                g_prompt[g_prompt_len] = '\0';
                g_redraw = 1;
            }
        }
        return;
    }
    if (key == 14) { /* Backspace */
        if (g_prompt_len > 0u) {
            unsigned p = g_prompt_len - 1u;
            while (p > 0u && ((unsigned char)g_prompt[p] & 0xC0u) == 0x80u) p--;
            g_prompt_len = p;
            g_prompt[p] = '\0';
            g_redraw = 1;
        }
    } else if (key == 28) { /* Enter */
        if (g_dialog == DLG_OPEN) np_open_done();
        else if (g_dialog == DLG_SAVEAS) np_save_as_done();
    }
    (void)mods;
}

static void np_handle_key(unsigned key, unsigned mods)
{
    int ctrl = (mods & METEORIT_MOD_CTRL) != 0u;
    int shift = (mods & METEORIT_MOD_SHIFT) != 0u;
    unsigned old_cursor = g_cursor;
    if (g_dialog == DLG_CONFIRM) {
        if (key == 1) { g_dialog = DLG_NONE; g_redraw = 1; }
        else if (key == 21 || key == 49) { np_confirm_yes(); }
        else if (key == 48 || key == 14) { g_dialog = DLG_NONE; np_do_action(g_confirm_action); }
        return;
    }
    if (g_dialog == DLG_MESSAGE) {
        if (key == 1 || key == 28 || key == 57) { g_dialog = DLG_NONE; g_redraw = 1; }
        return;
    }
    if (g_dialog == DLG_OPEN || g_dialog == DLG_SAVEAS) return;
    if (ctrl) {
        int ch = np_ctrl_letter(key);
        if (ch == 'q') { np_request(ACT_EXIT); return; }
        if (ch == 'n') { np_request(ACT_NEW); return; }
        if (ch == 'o') { np_request(ACT_OPEN); return; }
        if (ch == 's') { np_save(); return; }
        if (ch == 'a') { np_select_all(); return; }
        if (ch == 'c') { np_copy_selection(); return; }
        if (ch == 'x') { np_cut_selection(); return; }
        if (ch == 'v') { np_paste_clipboard(); return; }
        if (ch == 'z') { np_restore_undo(); return; }
    }
    if (key == 59) { /* F1 */
        g_menu = 0; np_menu_action(MENU_HELP, 0); return;
    }
    if (key == 68) { /* F10 */
        g_menu = MENU_FILE; g_menu_sel = 0; g_redraw = 1; return;
    }
    if (key == 1) {
        if (g_dialog == DLG_OPEN || g_dialog == DLG_SAVEAS) { g_dialog = DLG_NONE; g_after_action = ACT_NONE; }
        else if (g_menu) g_menu = 0;
        g_redraw = 1;
        return;
    }
    if (g_menu) {
        int count = np_menu_count(g_menu);
        if (key == 103) { if (g_menu_sel > 0) g_menu_sel--; g_redraw = 1; return; }
        if (key == 108) { if (g_menu_sel + 1 < count) g_menu_sel++; g_redraw = 1; return; }
        if (key == 28) { np_menu_action(g_menu, g_menu_sel); return; }
        g_menu = 0;
    }
    if (key == 14) { np_backspace(); return; }
    if (key == 111) { np_delete_key(); return; }
    if (key == 28) { np_insert_codepoint('\n'); return; }
    if (key == 15) { np_insert_codepoint('\t'); return; }
    if (key == 105 || key == 106 || key == 103 || key == 108 ||
        key == 102 || key == 107 || key == 104 || key == 109) {
        if (shift) { if (!g_sel_active) { g_sel_active = 1; g_sel_anchor = old_cursor; } }
        else g_sel_active = 0;
        if (key == 105) g_cursor = np_prev_pos(g_cursor);
        else if (key == 106) g_cursor = np_next_pos(g_cursor);
        else if (key == 103) { np_move_vertical(-1); return; }
        else if (key == 108) { np_move_vertical(1); return; }
        else if (key == 102) { np_move_home(ctrl); return; }
        else if (key == 107) { np_move_end(ctrl); return; }
        else if (key == 104) { np_move_vertical(-(int)np_text_rows()); return; }
        else if (key == 109) { np_move_vertical((int)np_text_rows()); return; }
        if (g_cursor > g_len) g_cursor = g_len;
        np_ensure_visible();
        g_redraw = 1;
        return;
    }
}

static void np_handle_text(uint32_t cp)
{
    if (g_dialog == DLG_OPEN || g_dialog == DLG_SAVEAS) {
        np_prompt_key(0, 0, cp, 1);
        return;
    }
    if (g_dialog == DLG_CONFIRM) {
        if (cp == 'y' || cp == 'Y') { np_confirm_yes(); }
        else if (cp == 'n' || cp == 'N') { g_dialog = DLG_NONE; np_do_action(g_confirm_action); }
        return;
    }
    if (g_dialog == DLG_MESSAGE) {
        if (cp == '\n' || cp == '\r' || cp == 27u) { g_dialog = DLG_NONE; g_redraw = 1; }
        return;
    }
    if (g_menu) { g_menu = 0; }
    if (cp == '\n' || cp == '\r') { np_insert_codepoint('\n'); return; }
    if (cp == '\t') { np_insert_codepoint('\t'); return; }
    if (cp >= 32u) {
        if (g_sel_active) np_delete_selection_or();
        np_insert_codepoint((int)cp);
    }
}

static void np_handle_mouse(int x, int y, int pressed)
{
    if (!pressed) return;
    if (g_dialog == DLG_OPEN || g_dialog == DLG_SAVEAS) {
        int w = 470, h = 170;
        int dx = (g_win_w - w) / 2, dy = (g_win_h - h) / 2;
        int bw = 82, bh = 28, by = dy + h - 42;
        if (y >= by && y <= by + bh) {
            if (x >= dx + w - bw * 2 - 24 && x <= dx + w - bw - 24) {
                if (g_dialog == DLG_OPEN) np_open_done(); else np_save_as_done();
            } else if (x >= dx + w - bw - 12 && x <= dx + w - 12) {
                g_dialog = DLG_NONE; g_after_action = ACT_NONE; g_redraw = 1;
            }
        }
        return;
    }
    if (g_dialog == DLG_CONFIRM) {
        int w = 470, h = 160;
        int dx = (g_win_w - w) / 2, dy = (g_win_h - h) / 2;
        int bw = 82, bh = 28, by = dy + h - 42;
        if (y >= by && y <= by + bh) {
            if (x >= dx + 18 && x <= dx + 18 + bw) { np_confirm_yes(); }
            else if (x >= dx + 18 + bw + 10 && x <= dx + 18 + bw * 2 + 10) {
                g_dialog = DLG_NONE; np_do_action(g_confirm_action);
            } else if (x >= dx + 18 + (bw + 10) * 2 && x <= dx + 18 + (bw + 10) * 2 + bw) {
                g_dialog = DLG_NONE; g_redraw = 1;
            }
        }
        return;
    }
    if (g_dialog == DLG_MESSAGE) {
        int w = 470, h = 160;
        int dx = (g_win_w - w) / 2, dy = (g_win_h - h) / 2;
        int bw = 82, bh = 28, by = dy + h - 42;
        if (y >= by && y <= by + bh && x >= dx + (w - bw) / 2 && x <= dx + (w + bw) / 2) {
            g_dialog = DLG_NONE; g_redraw = 1;
        }
        return;
    }
    if (y < np_menu_bar_h()) {
        int i;
        for (i = 0; i < 4; i++) {
            int mx = np_menu_title_x(i);
            int mw = (int)np_slen(i == 0 ? "File" : i == 1 ? "Edit" : i == 2 ? "View" : "Help") * g_cell_w + 12;
            if (x >= mx && x < mx + mw) {
                if (g_menu == i + 1) g_menu = 0;
                else { g_menu = i + 1; g_menu_sel = 0; }
                g_redraw = 1;
                return;
            }
        }
        g_menu = 0;
        g_redraw = 1;
        return;
    }
    if (g_menu) {
        int px, py, pw, ph, item;
        np_menu_popup_rect(&px, &py, &pw, &ph);
        if (x >= px && x < px + pw && y >= py && y < py + ph) {
            item = (y - py - 2) / (g_cell_h + 2);
            if (item >= 0 && item < np_menu_count(g_menu)) np_menu_action(g_menu, item);
        } else g_menu = 0;
        g_redraw = 1;
        return;
    }
    /* Клик по области текста — поставить курсор. */
    {
        int tx = 2, ty = np_menu_bar_h() + 1;
        int tw = g_win_w - tx - 16 - 2;
        int th = g_win_h - ty - 16 - 2;
        if (x >= tx && x < tx + tw && y >= ty && y < ty + th) {
            unsigned line = g_top_line + (unsigned)((y - ty) / (g_cell_h > 0 ? g_cell_h : 24));
            unsigned col = g_left_col + (unsigned)((x - tx) / (g_cell_w > 0 ? g_cell_w : 12));
            if (line >= np_line_count()) line = np_line_count() - 1u;
            g_cursor = np_pos_at_line_col(line, col);
            if (g_cursor > g_len) g_cursor = g_len;
            g_sel_active = 0;
            g_redraw = 1;
        }
    }
}

/* --- основной цикл ------------------------------------------------------- */

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    int want_w, want_h;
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
    g_dialog = DLG_NONE;
    np_parse_args();
    if (!g_path[0]) np_replace_buffer("", 0u, 0, 0);
    else np_update_title();

    if (meteorit_init(&g_dpy) != 0 || !g_dpy ||
        meteorit_get_display_info(g_dpy, &di) != 0 ||
        di.width == 0 || di.height == 0 || di.bpp != 32u) {
        delta_serial_print("NOTEPAD: FAIL no Meteorit display\n");
        if (g_dpy) meteorit_shutdown(g_dpy);
        return 1;
    }
    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED;
    want_w = (int)di.width - 120;
    want_h = (int)di.height - 140;
    if (want_w > 760) want_w = 760;
    if (want_h > 520) want_h = 520;
    if (want_w < 360) want_w = 360;
    if (want_h < 240) want_h = 240;
    wd.x = (int)(di.width - (unsigned)want_w) / 2;
    wd.y = (int)(di.height - (unsigned)want_h) / 2;
    wd.width = (unsigned)want_w;
    wd.height = (unsigned)want_h;
    np_update_title();
    np_copy(wd.title, sizeof(wd.title), g_title);
    np_copy(wd.icon, sizeof(wd.icon), "notepad.ico");
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_MAX |
                 METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("NOTEPAD: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win, wd.title);
    (void)meteorit_window_set_icon(g_win, "notepad.ico");
    (void)meteorit_window_set_buttons(g_win, METEORIT_WINDOW_BUTTON_MIN |
                                      METEORIT_WINDOW_BUTTON_MAX |
                                      METEORIT_WINDOW_BUTTON_CLOSE);
    ws = meteorit_window_surface(g_win);
    if (!ws || !ws->pixels || ws->width <= 0 || ws->height <= 0) {
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    g_ctx = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!g_ctx) {
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    mg_prepare_2d(g_ctx, ws->width, ws->height);
    g_font = mg_font_create_default();
    if (!g_font) {
        delta_serial_print("NOTEPAD: FAIL font\n");
        dglDestroyContext(g_ctx);
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    g_cell_w = dglFontCellW(g_font);
    g_cell_h = dglFontCellH(g_font);
    if (g_cell_w <= 0) g_cell_w = 12;
    if (g_cell_h <= 0) g_cell_h = 24;
    mg_theme_init_default(&g_theme);
    g_theme.row_h = g_cell_h + 4;
    mg_canvas_init(&g_cv, g_ctx, g_font, ws->pixels, ws->width, ws->height,
                   ws->pitch, ws->format);
    g_win_w = ws->width;
    g_win_h = ws->height;
    np_update_title();
    np_ensure_visible();
    delta_serial_print("NOTEPAD READY\n");

    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                np_request(ACT_EXIT);
            } else if (ev.type == METEORIT_EVENT_CONFIGURE) {
                ws = meteorit_window_surface(g_win);
                if (ws && ws->pixels) {
                    g_win_w = ws->width;
                    g_win_h = ws->height;
                    mg_canvas_set_context(&g_cv, g_ctx, g_font, ws->pixels,
                                          ws->width, ws->height, ws->pitch,
                                          ws->format);
                    mg_prepare_2d(g_ctx, ws->width, ws->height);
                }
                g_redraw = 1;
            } else if (ev.type == METEORIT_EVENT_KEY) {
                if (ev.pressed) {
                    if (g_dialog == DLG_OPEN || g_dialog == DLG_SAVEAS) {
                        np_prompt_key((unsigned)ev.key, ev.mods, 0u, 0);
                        if (ev.key == 1) { g_dialog = DLG_NONE; g_after_action = ACT_NONE; g_redraw = 1; }
                    } else {
                        np_handle_key((unsigned)ev.key, ev.mods);
                    }
                    g_redraw = 1;
                }
            } else if (ev.type == METEORIT_EVENT_TEXT) {
                np_handle_text(ev.codepoint ? ev.codepoint : (uint32_t)(unsigned char)ev.text[0]);
                g_redraw = 1;
            } else if (ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
                if (ev.pressed && (ev.button == 1 || ev.button == 0)) {
                    np_handle_mouse(ev.x, ev.y, 1);
                    g_redraw = 1;
                }
            } else if (ev.type == METEORIT_EVENT_MOUSE_WHEEL) {
                if (ev.wheel > 0) np_move_vertical(-3);
                else if (ev.wheel < 0) np_move_vertical(3);
            } else if (ev.type == METEORIT_EVENT_MOUSE_MOVE && g_menu) {
                int px, py, pw, ph;
                np_menu_popup_rect(&px, &py, &pw, &ph);
                if (ev.x >= px && ev.x < px + pw && ev.y >= py && ev.y < py + ph) {
                    int item = (ev.y - py - 2) / (g_cell_h + 2);
                    if (item >= 0 && item < np_menu_count(g_menu) && item != g_menu_sel) {
                        g_menu_sel = item;
                        g_redraw = 1;
                    }
                }
            }
        }
        if (g_redraw || !got) {
            if (g_redraw) { np_render(); g_redraw = 0; }
            else delta_sleep_idle(10);
        }
    }
    delta_serial_print("NOTEPAD: QUIT\n");
    if (g_font) dglFontFree(g_font);
    dglDestroyContext(g_ctx);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    delta_free(g_undo);
    delta_free(g_clip);
    delta_free(g_buf);
    return 0;
}
