/* programs/notepad/main.c — графический Notepad для DeltaOS.
 *
 * Классический Windows Notepad: строка меню File/Edit/Search/Help,
 * белая область редактирования с полосами прокрутки, диалоги и работа
 * с файлами. Весь интерфейс построен на системной библиотеке виджетов
 * meterorit-widgets (MW_MENUBAR, MW_MENU, MW_MULTIEDIT, MW_SCROLLBAR,
 * MW_WINDOW, MW_EDIT, MW_BUTTON, MW_STATIC, MW_CHECKBOX), без ручной
 * отрисовки контролов.
 */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "resources.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"
#include "meteorit_audio_client.h"

#define NP_MAX       262144u
#define NP_CLIP_MAX  32768u
#define NP_PATH_MAX  256u
#define NP_TITLE_MAX 128u

/* Идентификаторы виджетов. */
#define ID_MENUBAR       10
#define ID_EDIT          11
#define ID_VSCROLL       12
#define ID_HSCROLL       13
#define ID_MENU_POPUP    20
#define ID_DLG_WIN       30
#define ID_DLG_LABEL     31
#define ID_DLG_EDIT      32
#define ID_DLG_CHECK     33
#define ID_DLG_OK        34
#define ID_DLG_NO        35
#define ID_DLG_CANCEL    36

/* Действия пунктов меню (хранятся в mw_item_t.level). */
#define MA_NONE          0
#define MA_FILE_NEW      1
#define MA_FILE_OPEN     2
#define MA_FILE_SAVE     3
#define MA_FILE_SAVEAS   4
#define MA_FILE_EXIT     5
#define MA_EDIT_UNDO     6
#define MA_EDIT_CUT      7
#define MA_EDIT_COPY     8
#define MA_EDIT_PASTE    9
#define MA_EDIT_DELETE   10
#define MA_EDIT_SELALL   11
#define MA_EDIT_TIME     12
#define MA_SEARCH_FIND   13
#define MA_SEARCH_NEXT   14
#define MA_HELP_TOPICS   15
#define MA_HELP_ABOUT    16

/* Состояния диалогов. */
#define DLG_NONE    0
#define DLG_OPEN    1
#define DLG_SAVEAS  2
#define DLG_FIND    3
#define DLG_CONFIRM 4
#define DLG_MESSAGE 5
#define DLG_ABOUT   6

/* Действия после диалога/подтверждения. */
#define ACT_NONE 0
#define ACT_NEW  1
#define ACT_OPEN 2
#define ACT_EXIT 3

typedef struct np_menu_def {
    const char *label;
    const char *detail;
    int flags;
    int action;
} np_menu_def_t;

static const np_menu_def_t g_file_def[] = {
    { "New",       "Ctrl+N",      0,                MA_FILE_NEW },
    { "Open...",   "Ctrl+O",      0,                MA_FILE_OPEN },
    { "Save",      "Ctrl+S",      0,                MA_FILE_SAVE },
    { "Save As...", "Ctrl+Shift+S", 0,              MA_FILE_SAVEAS },
    { "",          "",            MW_ITEM_SEPARATOR, MA_NONE },
    { "Exit",      "",            0,                MA_FILE_EXIT }
};

static const np_menu_def_t g_edit_def[] = {
    { "Undo",      "Ctrl+Z",      0, MA_EDIT_UNDO },
    { "",          "",            MW_ITEM_SEPARATOR, MA_NONE },
    { "Cut",       "Ctrl+X",      0, MA_EDIT_CUT },
    { "Copy",      "Ctrl+C",      0, MA_EDIT_COPY },
    { "Paste",     "Ctrl+V",      0, MA_EDIT_PASTE },
    { "Delete",    "Del",         0, MA_EDIT_DELETE },
    { "",          "",            MW_ITEM_SEPARATOR, MA_NONE },
    { "Select All", "Ctrl+A",     0, MA_EDIT_SELALL },
    { "",          "",            MW_ITEM_SEPARATOR, MA_NONE },
    { "Time/Date", "F5",          0, MA_EDIT_TIME }
};

static const np_menu_def_t g_search_def[] = {
    { "Find...",   "Ctrl+F",      0, MA_SEARCH_FIND },
    { "Find Next", "F3",          0, MA_SEARCH_NEXT }
};

static const np_menu_def_t g_help_def[] = {
    { "Help Topics", "F1",        0, MA_HELP_TOPICS },
    { "",          "",            MW_ITEM_SEPARATOR, MA_NONE },
    { "About Notepad", "",        0, MA_HELP_ABOUT }
};

static mw_item_t g_mb_items[4];
static mw_item_t g_file_items[sizeof(g_file_def) / sizeof(g_file_def[0])];
static mw_item_t g_edit_items[sizeof(g_edit_def) / sizeof(g_edit_def[0])];
static mw_item_t g_search_items[sizeof(g_search_def) / sizeof(g_search_def[0])];
static mw_item_t g_help_items[sizeof(g_help_def) / sizeof(g_help_def[0])];

static char *g_buf;
static unsigned g_len;
static char *g_clip;
static unsigned g_clip_len;
static char *g_undo;
static unsigned g_undo_len;
static int g_undo_cursor, g_undo_anchor, g_undo_sel;
static int g_undo_scroll_x, g_undo_scroll_y;
static int g_undo_valid;

static char g_path[NP_PATH_MAX];
static char g_title[NP_TITLE_MAX];
static int g_dirty;
static char g_find[MW_TEXT_MAX];
static int g_find_case;

static mw_context_t g_widgets;
static mw_widget_t *g_mb;
static mw_widget_t *g_edit;
static mw_widget_t *g_vsb;
static mw_widget_t *g_hsb;
static mw_widget_t *g_popup;
static mw_widget_t *g_dlg_win;
static mw_widget_t *g_dlg_label;
static mw_widget_t *g_dlg_edit;
static mw_widget_t *g_dlg_check;
static mw_widget_t *g_dlg_ok;
static mw_widget_t *g_dlg_no;
static mw_widget_t *g_dlg_cancel;

static MeteoritWindow *g_win;
static MeteoritDisplay *g_dpy;
static DGLContext *g_ctx;
static DGLFont *g_font;
static mg_canvas_t g_cv;
static mg_theme_t g_theme;
static int g_win_w = 760, g_win_h = 520;
static int g_cell_w = 12, g_cell_h = 24;
static int g_running = 1;
static unsigned g_frame;
static int g_redraw = 1;
static int g_menu_open;
static int g_dialog;
static int g_after_action;
static int g_confirm_action;
static char g_message[NP_PATH_MAX];

/* --- строковые помощники ------------------------------------------------ */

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

static const char *np_basename(const char *path)
{
    const char *base = path ? path : "";
    const char *p;
    for (p = base; *p; p++)
        if (*p == '/' || *p == ':' || *p == '\\') base = p + 1;
    return base;
}

static unsigned np_current_len(void)
{
    int n;
    if (!g_edit) return g_len;
    n = g_edit->text_len;
    if (n < 0) n = 0;
    if (n > (int)NP_MAX) n = (int)NP_MAX;
    return (unsigned)n;
}

/* --- заголовок и файл ---------------------------------------------------- */

static void np_update_title(void)
{
    const char *base = np_basename(g_path);
    char full[NP_TITLE_MAX];
    unsigned pos = 0u;
    if (!base || !base[0]) base = "Untitled";
    full[0] = '\0';
    np_append(full, sizeof(full), &pos, base);
    np_append(full, sizeof(full), &pos, " - Notepad");
    np_copy(g_title, sizeof(g_title), full);
    if (g_win)
        (void)meteorit_window_set_title(g_win, g_title);
    (void)delta_set_process_name(g_title);
}

static void np_reset_view(void)
{
    if (g_edit) {
        g_edit->cursor = 0;
        g_edit->sel_anchor = 0;
        g_edit->sel_active = 0;
        g_edit->scroll_x = 0;
        g_edit->scroll_y = 0;
        g_edit->goal_col = -1;
        mw_multiedit_sync_scroll(&g_widgets, g_edit);
    }
    g_undo_valid = 0;
}

static void np_replace_buffer(const char *data, unsigned len, int dirty,
                              const char *path)
{
    unsigned i;
    if (len > NP_MAX) len = NP_MAX;
    for (i = 0u; i < len; i++) g_buf[i] = data ? data[i] : '\0';
    if (len < NP_MAX) g_buf[len] = '\0';
    g_len = len;
    if (g_edit) {
        mw_multiedit_bind(g_edit, g_buf, (int)NP_MAX, (int)len);
        mw_multiedit_sync_scroll(&g_widgets, g_edit);
    }
    g_dirty = dirty ? 1 : 0;
    if (path) np_copy(g_path, sizeof(g_path), path);
    else g_path[0] = '\0';
    g_undo_valid = 0;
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
    if (g_buf && len < NP_MAX) g_buf[len] = '\0';
    if (g_edit) {
        mw_multiedit_bind(g_edit, g_buf, (int)NP_MAX, (int)len);
        mw_multiedit_sync_scroll(&g_widgets, g_edit);
    }
    np_reset_view();
    g_dirty = 0;
    np_copy(g_path, sizeof(g_path), path);
    np_update_title();
    g_redraw = 1;
    return 1;
}

static int np_save_path(const char *path)
{
    unsigned len = np_current_len();
    if (!path || !path[0]) return 0;
    if (!fs_file_write(path, g_buf, len)) return 0;
    g_len = len;
    np_copy(g_path, sizeof(g_path), path);
    g_dirty = 0;
    np_update_title();
    g_redraw = 1;
    return 1;
}

static int np_starts_with(const char *s, const char *pre)
{
    if (!s || !pre) return 0;
    while (*pre) { if (*s != *pre) return 0; s++; pre++; }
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
        np_replace_buffer("", 0u, 1, g_path);
    }
}

/* --- буфер/выделение/undo ------------------------------------------------ */

static void np_capture_undo(void)
{
    unsigned len = np_current_len(), i;
    if (!g_undo) return;
    if (len > NP_MAX) len = NP_MAX;
    for (i = 0u; i < len; i++) g_undo[i] = g_buf[i];
    g_undo_len = len;
    g_undo_cursor = g_edit ? g_edit->cursor : 0;
    g_undo_anchor = g_edit ? g_edit->sel_anchor : 0;
    g_undo_sel = g_edit ? g_edit->sel_active : 0;
    g_undo_scroll_x = g_edit ? g_edit->scroll_x : 0;
    g_undo_scroll_y = g_edit ? g_edit->scroll_y : 0;
    g_undo_valid = 1;
}

static void np_restore_undo(void)
{
    unsigned i;
    if (!g_undo_valid || !g_undo || !g_edit) return;
    for (i = 0u; i < g_undo_len; i++) g_buf[i] = g_undo[i];
    if (g_undo_len < NP_MAX) g_buf[g_undo_len] = '\0';
    g_len = g_undo_len;
    g_edit->text_len = (int)g_undo_len;
    g_edit->cursor = g_undo_cursor;
    g_edit->sel_anchor = g_undo_anchor;
    g_edit->sel_active = g_undo_sel;
    g_edit->scroll_x = g_undo_scroll_x;
    g_edit->scroll_y = g_undo_scroll_y;
    g_edit->goal_col = -1;
    g_undo_valid = 0;
    g_dirty = 1;
    mw_multiedit_ensure_visible(&g_widgets, g_edit);
    mw_multiedit_sync_scroll(&g_widgets, g_edit);
    g_redraw = 1;
}

static void np_edit_copy(void)
{
    int n;
    if (!g_edit) return;
    n = mw_multiedit_copy(g_edit, g_clip, (int)NP_CLIP_MAX);
    if (n > 0) g_clip_len = (unsigned)n;
}

static void np_edit_cut(void)
{
    int lo, hi;
    if (!g_edit) return;
    if (!mw_multiedit_selection(g_edit, &lo, &hi)) return;
    np_capture_undo();
    np_edit_copy();
    if (mw_multiedit_delete_selection(g_edit)) {
        g_dirty = 1;
        mw_multiedit_sync_scroll(&g_widgets, g_edit);
        g_redraw = 1;
    }
}

static void np_edit_paste(void)
{
    if (!g_edit || g_clip_len == 0u) return;
    np_capture_undo();
    if (mw_multiedit_insert(g_edit, g_clip, (int)g_clip_len)) {
        g_dirty = 1;
        mw_multiedit_sync_scroll(&g_widgets, g_edit);
        g_redraw = 1;
    }
}

static void np_edit_delete(void)
{
    int lo, hi;
    if (!g_edit) return;
    if (!mw_multiedit_selection(g_edit, &lo, &hi)) return;
    np_capture_undo();
    if (mw_multiedit_delete_selection(g_edit)) {
        g_dirty = 1;
        mw_multiedit_sync_scroll(&g_widgets, g_edit);
        g_redraw = 1;
    }
}

static void np_edit_select_all(void)
{
    if (!g_edit) return;
    mw_multiedit_select_all(g_edit);
    g_redraw = 1;
}

static void np_edit_time_date(void)
{
    struct sys_datetime dt;
    char out[48];
    unsigned pos = 0u;
    if (!g_edit) return;
    if (!delta_datetime(&dt)) return;
    np_capture_undo();
    {
        char hh[3], mm[3], dd[3], mo[3], yy[5];
        hh[0] = (char)('0' + (dt.hour / 10) % 10);
        hh[1] = (char)('0' + dt.hour % 10);
        hh[2] = '\0';
        mm[0] = (char)('0' + (dt.minute / 10) % 10);
        mm[1] = (char)('0' + dt.minute % 10);
        mm[2] = '\0';
        dd[0] = (char)('0' + (dt.day / 10) % 10);
        dd[1] = (char)('0' + dt.day % 10);
        dd[2] = '\0';
        mo[0] = (char)('0' + (dt.month / 10) % 10);
        mo[1] = (char)('0' + dt.month % 10);
        mo[2] = '\0';
        yy[0] = (char)('0' + (dt.year / 1000) % 10);
        yy[1] = (char)('0' + (dt.year / 100) % 10);
        yy[2] = (char)('0' + (dt.year / 10) % 10);
        yy[3] = (char)('0' + dt.year % 10);
        yy[4] = '\0';
        np_append(out, sizeof(out), &pos, hh);
        np_append(out, sizeof(out), &pos, ":");
        np_append(out, sizeof(out), &pos, mm);
        np_append(out, sizeof(out), &pos, " ");
        np_append(out, sizeof(out), &pos, dd);
        np_append(out, sizeof(out), &pos, ".");
        np_append(out, sizeof(out), &pos, mo);
        np_append(out, sizeof(out), &pos, ".");
        np_append(out, sizeof(out), &pos, yy);
    }
    if (mw_multiedit_insert(g_edit, out, (int)np_slen(out))) {
        g_dirty = 1;
        mw_multiedit_sync_scroll(&g_widgets, g_edit);
        g_redraw = 1;
    }
}

/* --- поиск --------------------------------------------------------------- */

static int np_char_eq(unsigned char a, unsigned char b, int cs)
{
    if (cs) return a == b;
    if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
    return a == b;
}

static int np_match_at(const char *buf, unsigned pos, const char *needle,
                       unsigned nlen)
{
    unsigned i;
    for (i = 0u; i < nlen; i++)
        if (!np_char_eq((unsigned char)buf[pos + i],
                        (unsigned char)needle[i], g_find_case))
            return 0;
    return 1;
}

static int np_find_next(int show_message)
{
    unsigned len = np_current_len();
    unsigned nlen = np_slen(g_find);
    unsigned start = 0u;
    int lo = 0, hi = 0;

    if (!nlen) {
        np_copy(g_message, sizeof(g_message), "Cannot find text");
        return 0;
    }
    if (g_edit) {
        if (mw_multiedit_selection(g_edit, &lo, &hi))
            start = (unsigned)hi;
        else
            start = (unsigned)(g_edit->cursor > 0 ? g_edit->cursor : 0);
    }
    if (start > len) start = 0u;
    {
        int pass;
        for (pass = 0; pass < 2; pass++) {
            unsigned s = pass == 0 ? start : 0u;
            unsigned e = pass == 0 ? len : start;
            unsigned p;
            if (e < nlen) continue;
            for (p = s; p + nlen <= e; p++) {
                if (!np_match_at(g_buf, p, g_find, nlen)) continue;
                if (g_edit) {
                    g_edit->sel_anchor = (int)p;
                    g_edit->cursor = (int)(p + nlen);
                    g_edit->sel_active = 1;
                    g_edit->goal_col = -1;
                    mw_multiedit_ensure_visible(&g_widgets, g_edit);
                    mw_multiedit_sync_scroll(&g_widgets, g_edit);
                }
                g_redraw = 1;
                return 1;
            }
            if (start == 0u) break;
        }
    }
    (void)show_message;
    return 0;
}

/* --- меню ---------------------------------------------------------------- */

static void np_init_items(mw_item_t *dst, const np_menu_def_t *def, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        mw_item_init(&dst[i], def[i].label, def[i].detail, def[i].action);
        dst[i].flags = def[i].flags;
    }
}

static void np_init_menus(void)
{
    static const char *titles[4] = { "File", "Edit", "Search", "Help" };
    int i;
    for (i = 0; i < 4; i++)
        mw_item_init(&g_mb_items[i], titles[i], "", 0);
    np_init_items(g_file_items, g_file_def,
                  (int)(sizeof(g_file_def) / sizeof(g_file_def[0])));
    np_init_items(g_edit_items, g_edit_def,
                  (int)(sizeof(g_edit_def) / sizeof(g_edit_def[0])));
    np_init_items(g_search_items, g_search_def,
                  (int)(sizeof(g_search_def) / sizeof(g_search_def[0])));
    np_init_items(g_help_items, g_help_def,
                  (int)(sizeof(g_help_def) / sizeof(g_help_def[0])));
}

static void np_menu_get(int which, mw_item_t **items, int *count)
{
    if (which == 1) {
        *items = g_file_items;
        *count = (int)(sizeof(g_file_def) / sizeof(g_file_def[0]));
    } else if (which == 2) {
        *items = g_edit_items;
        *count = (int)(sizeof(g_edit_def) / sizeof(g_edit_def[0]));
    } else if (which == 3) {
        *items = g_search_items;
        *count = (int)(sizeof(g_search_def) / sizeof(g_search_def[0]));
    } else {
        *items = g_help_items;
        *count = (int)(sizeof(g_help_def) / sizeof(g_help_def[0]));
    }
}

static void np_layout_main(void)
{
    int menu_h = g_cell_h + 4;
    int sb = 16;
    int edit_x = 2, edit_y = menu_h + 2;
    int edit_w = g_win_w - 4 - sb;
    int edit_h = g_win_h - edit_y - 2 - sb;
    if (edit_w < 20) edit_w = 20;
    if (edit_h < 20) edit_h = 20;
    if (g_mb) {
        g_mb->rect.x = 0; g_mb->rect.y = 0;
        g_mb->rect.w = g_win_w; g_mb->rect.h = menu_h;
    }
    if (g_edit) {
        g_edit->rect.x = edit_x;
        g_edit->rect.y = edit_y;
        g_edit->rect.w = edit_w;
        g_edit->rect.h = edit_h;
    }
    if (g_vsb) {
        g_vsb->rect.x = edit_x + edit_w;
        g_vsb->rect.y = edit_y;
        g_vsb->rect.w = sb;
        g_vsb->rect.h = edit_h;
    }
    if (g_hsb) {
        g_hsb->rect.x = edit_x;
        g_hsb->rect.y = edit_y + edit_h;
        g_hsb->rect.w = edit_w;
        g_hsb->rect.h = sb;
    }
    if (g_edit)
        mw_multiedit_sync_scroll(&g_widgets, g_edit);
}

static void np_place_dialog(void)
{
    int w = 440, h = 170;
    int x, y, client_y, bw = 82, bh = 28, by;
    int cancel_x, no_x, ok_x;
    mg_rect_t r;
    if (!g_dlg_win || g_dialog == DLG_NONE) return;
    if (g_dialog == DLG_FIND) h = 184;
    else if (g_dialog == DLG_CONFIRM || g_dialog == DLG_MESSAGE ||
             g_dialog == DLG_ABOUT) h = 160;
    x = (g_win_w - w) / 2;
    y = (g_win_h - h) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    g_dlg_win->rect.x = x;
    g_dlg_win->rect.y = y;
    g_dlg_win->rect.w = w;
    g_dlg_win->rect.h = h;
    client_y = y + 3 + 24;
    r.x = x + 14; r.y = client_y + 14; r.w = w - 28; r.h = 26;
    g_dlg_label->rect = r;
    r.x = x + 14; r.y = client_y + 42; r.w = w - 28; r.h = g_cell_h + 4;
    g_dlg_edit->rect = r;
    r.x = x + 14; r.y = client_y + 76; r.w = 180; r.h = 22;
    g_dlg_check->rect = r;
    by = y + h - 40;
    cancel_x = x + w - 14 - bw;
    no_x = cancel_x - 10 - bw;
    ok_x = no_x - 10 - bw;
    if (g_dialog != DLG_CONFIRM)
        ok_x = cancel_x - 10 - bw;
    g_dlg_ok->rect.x = ok_x;
    g_dlg_ok->rect.y = by;
    g_dlg_ok->rect.w = bw;
    g_dlg_ok->rect.h = bh;
    g_dlg_no->rect.x = no_x;
    g_dlg_no->rect.y = by;
    g_dlg_no->rect.w = bw;
    g_dlg_no->rect.h = bh;
    g_dlg_cancel->rect.x = cancel_x;
    g_dlg_cancel->rect.y = by;
    g_dlg_cancel->rect.w = bw;
    g_dlg_cancel->rect.h = bh;
}

static void np_layout(void)
{
    np_layout_main();
    if (g_dialog != DLG_NONE)
        np_place_dialog();
}

static void np_close_menu(void)
{
    if (g_popup) mw_set_visible(g_popup, 0);
    if (g_mb) g_mb->selected = -1;
    g_menu_open = 0;
    if (g_dialog == DLG_NONE)
        mw_set_focus(&g_widgets, ID_EDIT);
    g_redraw = 1;
}

static void np_open_menu(int which)
{
    mw_item_t *items = 0;
    int count = 0, i;
    int px, py, pw, ph;
    if (!g_popup || !g_mb) return;
    np_menu_get(which + 1, &items, &count);
    mw_set_items(g_popup, items, count, count);
    g_popup->selected = 0;
    for (i = 0; i < count; i++) {
        if (!(items[i].flags & (MW_ITEM_SEPARATOR | MW_ITEM_DISABLED))) {
            g_popup->selected = i;
            break;
        }
    }
    px = g_mb->rect.x + 2;
    for (i = 0; i < which; i++) {
        int cells = 0;
        const char *s = g_mb_items[i].label;
        while (s && *s) { cells++; s++; }
        if (cells < 1) cells = 1;
        px += cells * g_cell_w + 16;
    }
    py = g_mb->rect.y + g_mb->rect.h;
    pw = 120;
    for (i = 0; i < count; i++) {
        int lc = 0, dc = 0;
        const char *s = items[i].label;
        while (s && *s) { lc++; s++; }
        s = items[i].detail;
        while (s && *s) { dc++; s++; }
        {
            int iw = (lc > 0 ? lc : 1) * g_cell_w + 28;
            if (dc > 0) iw += dc * g_cell_w + 16;
            if (iw > pw) pw = iw;
        }
    }
    ph = 4;
    for (i = 0; i < count; i++)
        ph += (items[i].flags & MW_ITEM_SEPARATOR) ? 8 : (g_cell_h + 4);
    g_popup->rect.x = px;
    g_popup->rect.y = py;
    g_popup->rect.w = pw;
    g_popup->rect.h = ph;
    mw_set_visible(g_popup, 1);
    g_mb->selected = which;
    g_menu_open = which + 1;
    mw_set_focus(&g_widgets, ID_MENU_POPUP);
    g_redraw = 1;
}

static int np_menubar_index_at(int x)
{
    int i, ix;
    if (!g_mb) return -1;
    ix = g_mb->rect.x + 2;
    for (i = 0; i < g_mb->count; i++) {
        const char *s = g_mb_items[i].label;
        int cells = 0;
        int iw;
        while (s && *s) { cells++; s++; }
        if (cells < 1) cells = 1;
        iw = cells * g_cell_w + 16;
        if (x >= ix && x < ix + iw) return i;
        ix += iw;
    }
    return -1;
}

/* --- диалоги ------------------------------------------------------------- */

static void np_set_dialog_visible(int visible)
{
    if (!g_dlg_win) return;
    if (visible) {
        mw_set_visible(g_dlg_win, 1);
        mw_set_visible(g_dlg_label, 1);
        mw_set_visible(g_dlg_ok, 1);
    } else {
        mw_set_visible(g_dlg_win, 0);
        mw_set_visible(g_dlg_label, 0);
        mw_set_visible(g_dlg_edit, 0);
        mw_set_visible(g_dlg_check, 0);
        mw_set_visible(g_dlg_ok, 0);
        mw_set_visible(g_dlg_no, 0);
        mw_set_visible(g_dlg_cancel, 0);
    }
}

static void np_set_main_enabled(int enabled)
{
    if (g_mb) mw_set_enabled(g_mb, enabled);
    if (g_edit) mw_set_enabled(g_edit, enabled);
    if (g_vsb) mw_set_enabled(g_vsb, enabled);
    if (g_hsb) mw_set_enabled(g_hsb, enabled);
}

static void np_show_dialog(int kind, const char *title, const char *label,
                           const char *edit_text)
{
    if (!g_dlg_win) return;
    if (g_menu_open) np_close_menu();
    g_dialog = kind;
    g_dlg_win->style = MW_WIN_CLOSE;
    mw_set_text(g_dlg_win, title ? title : "Notepad");
    mw_set_text(g_dlg_label, label ? label : "");
    np_set_dialog_visible(1);
    mw_set_visible(g_dlg_edit, 0);
    mw_set_visible(g_dlg_check, 0);
    mw_set_visible(g_dlg_no, 0);
    mw_set_visible(g_dlg_cancel, 0);
    if (kind == DLG_OPEN || kind == DLG_SAVEAS || kind == DLG_FIND) {
        mw_set_visible(g_dlg_edit, 1);
        mw_set_text(g_dlg_edit, edit_text ? edit_text : "");
        g_dlg_edit->cursor = g_dlg_edit->text_len;
        mw_set_visible(g_dlg_cancel, 1);
        mw_set_text(g_dlg_ok, kind == DLG_OPEN ? "Open" :
                              kind == DLG_SAVEAS ? "Save" : "Find Next");
        if (kind == DLG_FIND) {
            mw_set_visible(g_dlg_check, 1);
            g_dlg_check->checked = g_find_case ? 1 : 0;
            mw_set_text(g_dlg_label, "Find what:");
        } else {
            mw_set_text(g_dlg_label, "File name:");
        }
    } else if (kind == DLG_CONFIRM) {
        mw_set_visible(g_dlg_no, 1);
        mw_set_visible(g_dlg_cancel, 1);
        mw_set_text(g_dlg_ok, "Yes");
        mw_set_text(g_dlg_no, "No");
        mw_set_text(g_dlg_cancel, "Cancel");
    } else {
        mw_set_text(g_dlg_ok, "OK");
        if (kind == DLG_ABOUT)
            mw_set_text(g_dlg_label, "DeltaOS Notepad 1.0");
    }
    np_set_main_enabled(0);
    np_place_dialog();
    if (g_dlg_edit && (g_dlg_edit->flags & MW_F_VISIBLE))
        mw_set_focus(&g_widgets, ID_DLG_EDIT);
    else
        mw_set_focus(&g_widgets, ID_DLG_OK);
    g_redraw = 1;
}

static void np_close_dialog(void)
{
    np_set_dialog_visible(0);
    g_dialog = DLG_NONE;
    g_after_action = ACT_NONE;
    g_confirm_action = ACT_NONE;
    np_set_main_enabled(1);
    mw_set_focus(&g_widgets, ID_EDIT);
    g_redraw = 1;
}

static void np_do_action(int action);
static void np_save(void);

static void np_dialog_ok(void)
{
    if (g_dialog == DLG_OPEN) {
        char path[NP_PATH_MAX];
        np_copy(path, sizeof(path), g_dlg_edit ? g_dlg_edit->text : "");
        if (!path[0]) return;
        if (np_load_path(path)) {
            np_close_dialog();
        } else {
            np_show_dialog(DLG_MESSAGE, "Notepad", "File not found", 0);
        }
    } else if (g_dialog == DLG_SAVEAS) {
        char path[NP_PATH_MAX];
        int action = g_after_action;
        np_copy(path, sizeof(path), g_dlg_edit ? g_dlg_edit->text : "");
        if (!path[0]) return;
        if (np_save_path(path)) {
            g_after_action = ACT_NONE;
            np_close_dialog();
            if (action) np_do_action(action);
        } else {
            np_show_dialog(DLG_MESSAGE, "Notepad", "Cannot save file", 0);
        }
    } else if (g_dialog == DLG_FIND) {
        np_copy(g_find, sizeof(g_find), g_dlg_edit ? g_dlg_edit->text : "");
        g_find_case = g_dlg_check ? (g_dlg_check->checked ? 1 : 0) : 0;
        np_close_dialog();
        if (g_find[0] && !np_find_next(1)) {
            np_show_dialog(DLG_MESSAGE, "Notepad", "Cannot find text", 0);
        }
    } else if (g_dialog == DLG_CONFIRM) {
        int action = g_confirm_action;
        if (g_path[0]) {
            if (!np_save_path(g_path)) {
                np_show_dialog(DLG_MESSAGE, "Notepad", "Cannot save file", 0);
                return;
            }
            g_confirm_action = ACT_NONE;
            np_close_dialog();
            np_do_action(action);
        } else {
            g_after_action = action;
            np_show_dialog(DLG_SAVEAS, "Save As", "File name:", "Untitled.txt");
        }
    } else {
        np_close_dialog();
    }
}

static void np_dialog_no(void)
{
    int action = g_confirm_action;
    if (g_dialog != DLG_CONFIRM) return;
    g_confirm_action = ACT_NONE;
    np_close_dialog();
    np_do_action(action);
}

static void np_dialog_cancel(void)
{
    np_close_dialog();
}

static void np_request(int action)
{
    if (g_dirty && (action == ACT_EXIT || action == ACT_NEW ||
                    action == ACT_OPEN)) {
        char msg[NP_PATH_MAX];
        const char *base = np_basename(g_path);
        unsigned pos = 0u;
        if (!base || !base[0]) base = "Untitled";
        msg[0] = '\0';
        np_append(msg, sizeof(msg), &pos, "Save changes to ");
        np_append(msg, sizeof(msg), &pos, base);
        np_append(msg, sizeof(msg), &pos, "?");
        np_copy(g_message, sizeof(g_message), msg);
        g_confirm_action = action;
        np_show_dialog(DLG_CONFIRM, "Notepad", g_message, 0);
    } else {
        np_do_action(action);
    }
}

static void np_do_action(int action)
{
    if (action == ACT_NEW) {
        np_replace_buffer("", 0u, 0, 0);
        if (g_dialog != DLG_NONE) np_close_dialog();
    } else if (action == ACT_OPEN) {
        np_show_dialog(DLG_OPEN, "Open", "File name:",
                       g_path[0] ? g_path : "");
    } else if (action == ACT_EXIT) {
        g_running = 0;
    }
}

static void np_save(void)
{
    if (g_path[0]) {
        if (!np_save_path(g_path)) {
            np_show_dialog(DLG_MESSAGE, "Notepad", "Cannot save file", 0);
        }
    } else {
        g_after_action = ACT_NONE;
        np_show_dialog(DLG_SAVEAS, "Save As", "File name:", "Untitled.txt");
    }
}

static void np_menu_action(int action)
{
    switch (action) {
    case MA_FILE_NEW: np_request(ACT_NEW); break;
    case MA_FILE_OPEN: np_request(ACT_OPEN); break;
    case MA_FILE_SAVE: np_save(); break;
    case MA_FILE_SAVEAS:
        g_after_action = ACT_NONE;
        np_show_dialog(DLG_SAVEAS, "Save As", "File name:",
                       g_path[0] ? g_path : "Untitled.txt");
        break;
    case MA_FILE_EXIT: np_request(ACT_EXIT); break;
    case MA_EDIT_UNDO: np_restore_undo(); break;
    case MA_EDIT_CUT: np_edit_cut(); break;
    case MA_EDIT_COPY: np_edit_copy(); break;
    case MA_EDIT_PASTE: np_edit_paste(); break;
    case MA_EDIT_DELETE: np_edit_delete(); break;
    case MA_EDIT_SELALL: np_edit_select_all(); break;
    case MA_EDIT_TIME: np_edit_time_date(); break;
    case MA_SEARCH_FIND:
        np_show_dialog(DLG_FIND, "Find", "Find what:", g_find);
        break;
    case MA_SEARCH_NEXT:
        if (!g_find[0]) {
            np_show_dialog(DLG_FIND, "Find", "Find what:", g_find);
        } else if (!np_find_next(1)) {
            np_show_dialog(DLG_MESSAGE, "Notepad", "Cannot find text", 0);
        }
        break;
    case MA_HELP_TOPICS:
    case MA_HELP_ABOUT:
        np_show_dialog(DLG_ABOUT, "About Notepad", "DeltaOS Notepad 1.0", 0);
        break;
    default: break;
    }
    g_redraw = 1;
}

/* --- ввод событий -------------------------------------------------------- */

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

static int np_is_edit_key(unsigned key)
{
    return key == MW_KEY_BACKSPACE || key == MW_KEY_DELETE ||
           key == MW_KEY_ENTER || key == MW_KEY_TAB;
}

static void np_clear_changed(void)
{
    int i;
    for (i = 0; i < g_widgets.count; i++)
        mw_clear_changed(&g_widgets.widgets[i]);
}

static mw_widget_t *np_dispatch(const mw_input_t *in)
{
    mw_widget_t *w;
    unsigned ch;
    w = mw_ctx_event(&g_widgets, in);
    if (w) {
        ch = w->changed;
        if (w->id == ID_MENUBAR && (ch & MW_CH_CLICK)) {
            int idx = w->selected;
            if (idx >= 0 && idx < g_mb->count) {
                if (g_menu_open == idx + 1) np_close_menu();
                else np_open_menu(idx);
            }
        } else if (w->id == ID_MENU_POPUP && (ch & MW_CH_CLICK)) {
            int idx = w->selected;
            int action = MA_NONE;
            if (w->items && idx >= 0 && idx < w->count)
                action = w->items[idx].level;
            np_close_menu();
            if (action) np_menu_action(action);
        } else if ((w->id == ID_VSCROLL || w->id == ID_HSCROLL) &&
                   (ch & (MW_CH_SCROLL | MW_CH_VALUE))) {
            if (g_edit) {
                if (w->id == ID_VSCROLL) g_edit->scroll_y = w->value;
                else g_edit->scroll_x = w->value;
                mw_multiedit_sync_scroll(&g_widgets, g_edit);
            }
            mw_set_focus(&g_widgets, ID_EDIT);
        } else if (w->id == ID_DLG_WIN && (ch & MW_CH_CLOSE)) {
            np_dialog_cancel();
        } else if (w->id == ID_DLG_WIN && g_dialog != DLG_NONE) {
            if (g_dlg_edit && (g_dlg_edit->flags & MW_F_VISIBLE))
                mw_set_focus(&g_widgets, ID_DLG_EDIT);
            else
                mw_set_focus(&g_widgets, ID_DLG_OK);
        } else if (w->id == ID_DLG_OK && (ch & MW_CH_CLICK)) {
            np_dialog_ok();
        } else if (w->id == ID_DLG_NO && (ch & MW_CH_CLICK)) {
            np_dialog_no();
        } else if (w->id == ID_DLG_CANCEL && (ch & MW_CH_CLICK)) {
            np_dialog_cancel();
        } else if (w->id == ID_EDIT && g_edit) {
            mw_multiedit_sync_scroll(&g_widgets, g_edit);
        }
    }
    np_clear_changed();
    g_redraw = 1;
    return w;
}

static void np_handle_key(unsigned key, unsigned mods)
{
    mw_input_t in;
    int ctrl = (mods & METEORIT_MOD_CTRL) != 0u;
    int shift = (mods & METEORIT_MOD_SHIFT) != 0u;

    if (g_dialog != DLG_NONE) {
        if (key == MW_KEY_ESC) { np_dialog_cancel(); return; }
        if (key == MW_KEY_ENTER) { np_dialog_ok(); return; }
        memset(&in, 0, sizeof(in));
        in.type = MW_EV_KEY;
        in.key = (int)key;
        in.mods = mods;
        np_dispatch(&in);
        return;
    }
    if (g_menu_open) {
        if (key == MW_KEY_ESC) { np_close_menu(); return; }
        if (key == MW_KEY_LEFT || key == MW_KEY_RIGHT) {
            int next = g_menu_open - 1 + (key == MW_KEY_LEFT ? -1 : 1);
            if (next < 0) next = 3;
            if (next > 3) next = 0;
            np_open_menu(next);
            return;
        }
        memset(&in, 0, sizeof(in));
        in.type = MW_EV_KEY;
        in.key = (int)key;
        in.mods = mods;
        np_dispatch(&in);
        return;
    }
    if (ctrl) {
        int ch = np_ctrl_letter(key);
        if (ch == 'n') { np_request(ACT_NEW); return; }
        if (ch == 'o') { np_request(ACT_OPEN); return; }
        if (ch == 's') {
            if (shift) {
                g_after_action = ACT_NONE;
                np_show_dialog(DLG_SAVEAS, "Save As", "File name:",
                               g_path[0] ? g_path : "Untitled.txt");
            } else np_save();
            return;
        }
        if (ch == 'z') { np_restore_undo(); return; }
        if (ch == 'x') { np_edit_cut(); return; }
        if (ch == 'c') { np_edit_copy(); return; }
        if (ch == 'v') { np_edit_paste(); return; }
        if (ch == 'a') { np_edit_select_all(); return; }
        if (ch == 'f') {
            np_show_dialog(DLG_FIND, "Find", "Find what:", g_find);
            return;
        }
    }
    if (key == 59) { np_menu_action(MA_HELP_TOPICS); return; } /* F1 */
    if (key == 61) { np_menu_action(MA_SEARCH_NEXT); return; } /* F3 */
    if (key == 63) { np_menu_action(MA_EDIT_TIME); return; }   /* F5 */
    if (key == MW_KEY_ESC) {
        if (g_edit && g_edit->sel_active) {
            g_edit->sel_active = 0;
            g_redraw = 1;
        }
        return;
    }
    if (np_is_edit_key(key)) np_capture_undo();
    memset(&in, 0, sizeof(in));
    in.type = MW_EV_KEY;
    in.key = (int)key;
    in.mods = mods;
    np_dispatch(&in);
}

static void np_handle_text(uint32_t cp)
{
    mw_input_t in;
    if (!cp) return;
    if (g_dialog != DLG_NONE) {
        memset(&in, 0, sizeof(in));
        in.type = MW_EV_TEXT;
        in.codepoint = cp;
        np_dispatch(&in);
        return;
    }
    if (g_menu_open) np_close_menu();
    if (cp >= 32u) np_capture_undo();
    memset(&in, 0, sizeof(in));
    in.type = MW_EV_TEXT;
    in.codepoint = cp;
    np_dispatch(&in);
}

static void np_handle_mouse_button(int x, int y, int pressed, unsigned button)
{
    mw_input_t in;
    if (!(button == 0u || button == 1u)) return;
    if (pressed && g_menu_open) {
        int inside = 0;
        if (g_popup && x >= g_popup->rect.x &&
            x < g_popup->rect.x + g_popup->rect.w &&
            y >= g_popup->rect.y &&
            y < g_popup->rect.y + g_popup->rect.h)
            inside = 1;
        if (!inside) {
            if (g_mb && y >= g_mb->rect.y &&
                y < g_mb->rect.y + g_mb->rect.h) {
                int idx = np_menubar_index_at(x);
                if (idx >= 0 && idx != g_menu_open - 1) {
                    np_open_menu(idx);
                    return;
                }
            }
            np_close_menu();
            return;
        }
    }
    memset(&in, 0, sizeof(in));
    in.type = pressed ? MW_EV_DOWN : MW_EV_UP;
    in.x = x;
    in.y = y;
    in.button = 1;
    np_dispatch(&in);
}

static void np_handle_mouse_move(int x, int y)
{
    mw_input_t in;
    int shape;
    shape = mw_cursor_at(&g_widgets, x, y);
    (void)meteorit_window_set_cursor(g_win, (unsigned)shape);
    memset(&in, 0, sizeof(in));
    in.type = MW_EV_MOVE;
    in.x = x;
    in.y = y;
    np_dispatch(&in);
    if (g_menu_open && g_mb && y >= g_mb->rect.y &&
        y < g_mb->rect.y + g_mb->rect.h) {
        int idx = np_menubar_index_at(x);
        if (idx >= 0 && idx != g_menu_open - 1) np_open_menu(idx);
    }
}

/* --- создание виджетов --------------------------------------------------- */

static void np_create_widgets(void)
{
    int menu_h = g_cell_h + 4;
    int sb = 16;
    int edit_x = 2, edit_y = menu_h + 2;
    int edit_w = g_win_w - 4 - sb;
    int edit_h = g_win_h - edit_y - 2 - sb;
    mg_rect_t r;

    np_init_menus();
    g_mb = mw_add(&g_widgets, MW_MENUBAR, ID_MENUBAR, 0, 0, g_win_w, menu_h);
    if (g_mb) {
        mw_set_items(g_mb, g_mb_items, 4, 4);
        g_mb->selected = -1;
    }
    g_edit = mw_add(&g_widgets, MW_MULTIEDIT, ID_EDIT, edit_x, edit_y,
                    edit_w, edit_h);
    if (g_edit) {
        g_edit->vscroll_id = ID_VSCROLL;
        g_edit->hscroll_id = ID_HSCROLL;
        mw_multiedit_bind(g_edit, g_buf, (int)NP_MAX, (int)g_len);
    }
    g_vsb = mw_add(&g_widgets, MW_SCROLLBAR, ID_VSCROLL,
                   edit_x + edit_w, edit_y, sb, edit_h);
    if (g_vsb) g_vsb->vertical = MW_SCROLL_VERT;
    g_hsb = mw_add(&g_widgets, MW_SCROLLBAR, ID_HSCROLL,
                   edit_x, edit_y + edit_h, edit_w, sb);
    if (g_hsb) g_hsb->vertical = MW_SCROLL_HORZ;
    g_popup = mw_add(&g_widgets, MW_MENU, ID_MENU_POPUP, 0, menu_h, 120, 80);
    if (g_popup) mw_set_visible(g_popup, 0);

    r.x = 100; r.y = 100; r.w = 440; r.h = 170;
    g_dlg_win = mw_add(&g_widgets, MW_WINDOW, ID_DLG_WIN,
                       r.x, r.y, r.w, r.h);
    if (g_dlg_win) g_dlg_win->style = MW_WIN_CLOSE;
    g_dlg_label = mw_add(&g_widgets, MW_STATIC, ID_DLG_LABEL,
                         110, 130, 420, 26);
    g_dlg_edit = mw_add(&g_widgets, MW_EDIT, ID_DLG_EDIT,
                        110, 158, 420, g_cell_h + 4);
    g_dlg_check = mw_add(&g_widgets, MW_CHECKBOX, ID_DLG_CHECK,
                         110, 192, 180, 22);
    if (g_dlg_check) mw_set_text(g_dlg_check, "Match case");
    g_dlg_ok = mw_add(&g_widgets, MW_BUTTON, ID_DLG_OK, 220, 230, 82, 28);
    g_dlg_no = mw_add(&g_widgets, MW_BUTTON, ID_DLG_NO, 310, 230, 82, 28);
    g_dlg_cancel = mw_add(&g_widgets, MW_BUTTON, ID_DLG_CANCEL,
                          310, 230, 82, 28);
    if (g_dlg_ok) mw_set_text(g_dlg_ok, "OK");
    if (g_dlg_no) mw_set_text(g_dlg_no, "No");
    if (g_dlg_cancel) mw_set_text(g_dlg_cancel, "Cancel");
    if (g_dlg_win) {
        mw_layout_add(g_dlg_win, ID_DLG_LABEL);
        mw_layout_add(g_dlg_win, ID_DLG_EDIT);
        mw_layout_add(g_dlg_win, ID_DLG_CHECK);
        mw_layout_add(g_dlg_win, ID_DLG_OK);
        mw_layout_add(g_dlg_win, ID_DLG_NO);
        mw_layout_add(g_dlg_win, ID_DLG_CANCEL);
    }
    np_set_dialog_visible(0);
    mw_set_focus(&g_widgets, ID_EDIT);
    np_layout();
}

/* --- поверхность и отрисовка --------------------------------------------- */

static int np_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    if (!g_win || !g_ctx) return -1;
    s = meteorit_window_surface(g_win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0)
        return -1;
    if (g_cv.pixels == s->pixels && g_cv.width == s->width &&
        g_cv.height == s->height && g_cv.pitch == s->pitch &&
        g_cv.format == s->format)
        return 0;
    memset(&ds, 0, sizeof(ds));
    ds.pixels = s->pixels;
    ds.width = s->width;
    ds.height = s->height;
    ds.pitch = s->pitch;
    ds.format = s->format;
    (void)dglAttachSurface(g_ctx, &ds, 0);
    dglMakeCurrent(g_ctx);
    mg_canvas_set_context(&g_cv, g_ctx, g_font, s->pixels,
                          s->width, s->height, s->pitch, s->format);
    g_win_w = s->width;
    g_win_h = s->height;
    mg_prepare_2d(g_ctx, s->width, s->height);
    return 0;
}

static void np_render(void)
{
    if (np_sync_surface() != 0) return;
    dglMakeCurrent(g_ctx);
    mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, 0xFFC0C0C0u);
    mw_ctx_draw(&g_widgets, &g_cv);
    (void)meteorit_window_present(g_win, g_frame++);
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
    g_len = 0u;
    g_clip_len = 0u;
    g_dirty = 0;
    g_path[0] = '\0';
    g_find[0] = '\0';
    g_find_case = 0;
    g_menu_open = 0;
    g_dialog = DLG_NONE;
    np_parse_args();
    if (!g_path[0]) np_update_title();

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
    np_copy(wd.icon, sizeof(wd.icon), "Notepad.png");
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_MAX |
                 METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("NOTEPAD: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win, wd.title);
    (void)meteorit_window_set_icon(g_win, "Notepad.png");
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
    mw_ctx_init(&g_widgets, &g_theme);
    mw_ctx_set_metrics(&g_widgets, g_cell_w, g_cell_h);
    np_create_widgets();
    np_update_title();
    g_redraw = 1;

    delta_serial_print("NOTEPAD READY\n");
    if (g_path[0])
        (void)meteorit_audio_play_event("file_open");
    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                np_request(ACT_EXIT);
            } else if (ev.type == METEORIT_EVENT_CONFIGURE) {
                (void)np_sync_surface();
                np_layout();
                g_redraw = 1;
            } else if (ev.type == METEORIT_EVENT_KEY) {
                if (ev.pressed) np_handle_key((unsigned)ev.key, ev.mods);
            } else if (ev.type == METEORIT_EVENT_TEXT) {
                uint32_t cp = ev.codepoint ? ev.codepoint :
                              (uint32_t)(unsigned char)ev.text[0];
                np_handle_text(cp);
            } else if (ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
                np_handle_mouse_button(ev.x, ev.y, ev.pressed, ev.button);
            } else if (ev.type == METEORIT_EVENT_MOUSE_MOVE) {
                np_handle_mouse_move(ev.x, ev.y);
            } else if (ev.type == METEORIT_EVENT_MOUSE_WHEEL) {
                mw_input_t in;
                if (g_dialog == DLG_NONE && !g_menu_open) {
                    memset(&in, 0, sizeof(in));
                    in.type = MW_EV_WHEEL;
                    in.x = ev.x;
                    in.y = ev.y;
                    in.wheel = ev.wheel;
                    np_dispatch(&in);
                }
            }
        }
        if (g_redraw || !got) {
            if (g_redraw) { np_render(); g_redraw = 0; }
            else (void)delta_ipc_wait(0u, 250u);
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
