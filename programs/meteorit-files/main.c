/* programs/meteorit-files/main.c — графический файловый менеджер DeltaOS.
 * Классический проводник Windows 98: меню File/Edit/View/Go/Favorites/Help,
 * панель инструментов с иконками, адресная строка с иконкой, левая панель
 * описания, белая область значков с полосой прокрутки и строка состояния.
 * «Мой компьютер» показывает реальные диски/тома DeltaOS.
 */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"
#include "meteorit_audio_client.h"

#define FM_W 550
#define FM_H 360
#define FM_MIN_W 480
#define FM_MIN_H 300
#define FM_MAX_ENTRIES 256
#define FM_MAX_ITEMS 256
#define FM_MAX_VOLUMES 16
#define FM_MAX_VISIBLE 128
#define FM_COLS 4
#define FM_ICON_SIZE 48
#define FM_CELL_MIN_W 100
#define FM_PANEL_W 170
#define FM_DLG_INFO_MAX 512
#define FM_PATH_MAX 256
#define FM_HIST_MAX 16
#define FM_MENU_H 24
#define FM_TOOLBAR_H 36
#define FM_ADDR_H 24
#define FM_STATUS_H 24

/* Идентификаторы виджетов. */
#define FM_ID_MENUBAR 10
#define FM_ID_POPUP 11
#define FM_ID_CTX 12
#define FM_ID_BACK 20
#define FM_ID_FORWARD 21
#define FM_ID_UP 22
#define FM_ID_CUT 23
#define FM_ID_COPY 24
#define FM_ID_PASTE 25
#define FM_ID_UNDO 26
#define FM_ID_DELETE 27
#define FM_ID_EJECT 28
#define FM_ID_ADDR 30
#define FM_ID_BANNER 32
#define FM_ID_SCROLL 40
#define FM_ID_STATUS 41
#define FM_ID_GRID 1000
#define FM_ID_SEP1 60
#define FM_ID_SEP2 61
#define FM_ID_SEP3 62
#define FM_DLG_ID_ICON 1
#define FM_DLG_ID_TEXT 2
#define FM_DLG_ID_INFO 10
#define FM_DLG_ID_OK 20

/* Действия меню (mw_item_t.level). */
#define MA_NONE 0
#define MA_OPEN 1
#define MA_REFRESH 2
#define MA_CLOSE 3
#define MA_BACK 4
#define MA_FORWARD 5
#define MA_UP 6
#define MA_MYCOMPUTER 7
#define MA_ABOUT 8
#define MA_VIEW_ICONS 9
#define MA_CUT 10
#define MA_COPY 11
#define MA_PASTE 12
#define MA_DELETE 13
#define MA_UNDO 14
#define MA_FAVORITE 15
#define MA_COPY_PATH 16
#define MA_PROPERTIES 17
#define MA_NEW_FOLDER 18
#define MA_TERMINAL 19
#define MA_EJECT 20

typedef struct fm_menu_def {
    const char *label;
    int flags;
    int action;
} fm_menu_def_t;

typedef struct fm_vol {
    int valid;
    char name[24];
    char locator[64];
    char letter;
    char label[48];
    char model[48];
    char fs_name[16];
    char grid_label[80];
    char pane_title[96];
    char addr[64];
    char icon[128];
    int kind;
    unsigned drive;
    int removable;
    int ejectable;
    uint64_t size_bytes, free_bytes, used_bytes;
} fm_vol_t;

typedef struct fm_item {
    char name[128];
    char display[128];
    char locator[FM_PATH_MAX];
    char icon[128];
    char type_desc[64];
    int kind;      /* 0=dir, 1=file, 2=volume, 3=special */
    int is_dir;
    unsigned size;
    int vol_idx;
    int special;
} fm_item_t;

/* Отдельное системное окно свойств/сообщения. Это полноценное окно
 * композитора (в панели задач, перемещаемое, сворачиваемое), но
 * немодальное только по флагу вызывающего. */
typedef struct fm_dlg_view {
    int open;
    MeteoritWindow *win;
    DGLContext *dgl;
    DGLFont *font;
    mg_canvas_t cv;
    mw_context_t wctx;
    int w, h;
    int frame;
    int redraw;
    int kind;
    char title[MW_TEXT_MAX];
    char text[MW_TEXT_MAX];
    char info[FM_DLG_INFO_MAX];
    char icon[256];
} fm_dlg_view_t;

static const fm_menu_def_t g_file_def[] = {
    { "Open", 0, MA_OPEN },
    { "Refresh", 0, MA_REFRESH },
    { "", MW_ITEM_SEPARATOR, MA_NONE },
    { "Close", 0, MA_CLOSE }
};
static const fm_menu_def_t g_edit_def[] = {
    { "Cut", 0, MA_CUT },
    { "Copy", 0, MA_COPY },
    { "Paste", 0, MA_PASTE },
    { "Delete", 0, MA_DELETE },
    { "Undo", 0, MA_UNDO }
};
static const fm_menu_def_t g_view_def[] = {
    { "Large Icons", MW_ITEM_CHECKED, MA_VIEW_ICONS },
    { "Refresh", 0, MA_REFRESH }
};
static const fm_menu_def_t g_go_def[] = {
    { "Back", 0, MA_BACK },
    { "Forward", 0, MA_FORWARD },
    { "Up", 0, MA_UP },
    { "My Computer", 0, MA_MYCOMPUTER }
};
static const fm_menu_def_t g_fav_def[] = {
    { "Add to Favorites", 0, MA_FAVORITE },
    { "Links", 0, MA_NONE }
};
static const fm_menu_def_t g_help_def[] = {
    { "About File Manager", 0, MA_ABOUT }
};

static mw_item_t g_mb_items[6];
static mw_item_t g_menu_items[6][8];
static int g_menu_counts[6];
static mw_item_t g_addr_items[FM_MAX_VOLUMES + 1];
static mw_item_t g_status_items[3];
static mw_item_t g_ctx_items[10];
static int g_ctx_count;
static int g_ctx_open;
static int g_ctx_target = -1;
static char g_clip_path[FM_PATH_MAX];
static char g_path_clip[FM_PATH_MAX];
static int g_clip_mode; /* 0=none, 1=copy, 2=cut */

static MeteoritDisplay *g_dpy;
static MeteoritWindow *g_win;
static DGLContext *g_dgl;
static DGLFont *g_font;
static mg_theme_t g_theme;
static mg_canvas_t g_cv;
static mw_context_t g_ctx;
static int g_win_w = FM_W;
static int g_win_h = FM_H;
static unsigned g_frame;
static int g_running = 1;
static int g_need_redraw = 1;
static int g_need_rebuild = 0;
static int g_cursor_shape = MW_CURSOR_ARROW;

static fm_vol_t g_vols[FM_MAX_VOLUMES];
static int g_vol_count;
static uint32_t g_vol_hash;
static uint32_t g_next_vol_scan_ms;
static int g_computer = 1;
static char g_locator[FM_PATH_MAX];
static char g_display[FM_PATH_MAX];
static int g_vol_cur = -1;
static char g_banner_icon[128];
static char g_banner_title[128];
static char g_window_icon[64];
static fm_item_t g_items[FM_MAX_ITEMS];
static int g_count;
static int g_selected = -1;
static int g_scroll;
static int g_grid_rows;
static int g_grid_cols = FM_COLS;
static int g_grid_x, g_grid_y, g_grid_w, g_grid_h;
static int g_last_click = -1;
static unsigned g_last_click_ms;
static char g_back[FM_HIST_MAX][FM_PATH_MAX];
static int g_back_count;
static char g_fwd[FM_HIST_MAX][FM_PATH_MAX];
static int g_fwd_count;
static int g_menu_open; /* 0..6 */
static int g_pick_mode; /* --pick=audio: выбор файла для плеера */
static fm_dlg_view_t g_dlg;
static int g_disp_w = METEORIT_FALLBACK_WIDTH;
static int g_disp_h = METEORIT_FALLBACK_HEIGHT;

static void fm_refresh(void);
static void fm_show_message(int kind, const char *title,
                            const char *text, const char *info);
static void fm_fill_computer_items(void);
static void fm_update_display(void);
static int fm_navigate_raw(const char *loc);

/* --- строки и числа ------------------------------------------------------ */

static unsigned fm_slen(const char *s)
{
    unsigned n = 0u;
    if (!s) return 0u;
    while (s[n]) n++;
    return n;
}

static void fm_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0u;
    if (!dst || !cap) return;
    while (src && src[i] && i + 1u < cap) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void fm_append(char *dst, unsigned cap, unsigned *pos, const char *src)
{
    if (!dst || !pos || !src) return;
    while (*src && *pos + 1u < cap) dst[(*pos)++] = *src++;
    dst[*pos] = '\0';
}

static void fm_append_uint(char *dst, unsigned cap, unsigned *pos, unsigned v)
{
    char tmp[16];
    unsigned n = 0u;
    if (v == 0u) { fm_append(dst, cap, pos, "0"); return; }
    while (v > 0u && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) {
        char one[2];
        one[0] = tmp[--n];
        one[1] = '\0';
        fm_append(dst, cap, pos, one);
    }
}

static int fm_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

static int fm_eq_ci(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a - 'A' + 'a') : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b - 'A' + 'a') : *b;
        if (ca != cb) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int fm_starts_with(const char *s, const char *pref)
{
    if (!s || !pref) return 0;
    while (*pref) {
        if (*s != *pref) return 0;
        s++;
        pref++;
    }
    return 1;
}

static char fm_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int fm_contains(const char *s, const char *needle)
{
    if (!s || !needle || !needle[0]) return 0;
    while (*s) {
        const char *a = s, *b = needle;
        while (*a && *b && fm_lower(*a) == fm_lower(*b)) { a++; b++; }
        if (!*b) return 1;
        s++;
    }
    return 0;
}

static int fm_ends_with_ci(const char *s, const char *suf)
{
    unsigned n = fm_slen(s), m = fm_slen(suf), i;
    if (!s || !suf || m > n) return 0;
    for (i = 0u; i < m; i++)
        if (fm_lower(s[n - m + i]) != fm_lower(suf[i])) return 0;
    return 1;
}

static void fm_format_size(uint64_t bytes, char *out, unsigned cap)
{
    unsigned pos = 0u;
    char frac[4];
    unsigned whole, f;
    if (!out || !cap) return;
    out[0] = '\0';
    if (bytes >= (uint64_t)1024 * 1024 * 1024) {
        uint64_t unit = (uint64_t)1024 * 1024 * 1024;
        whole = (unsigned)(bytes / unit);
        f = (unsigned)(((bytes % unit) * 100u) / unit);
        fm_append_uint(out, cap, &pos, whole);
        frac[0] = '.';
        frac[1] = (char)('0' + (f / 10) % 10);
        frac[2] = (char)('0' + f % 10);
        frac[3] = '\0';
        fm_append(out, cap, &pos, frac);
        fm_append(out, cap, &pos, " GB");
    } else if (bytes >= (uint64_t)1024 * 1024) {
        uint64_t unit = (uint64_t)1024 * 1024;
        whole = (unsigned)(bytes / unit);
        f = (unsigned)(((bytes % unit) * 100u) / unit);
        fm_append_uint(out, cap, &pos, whole);
        frac[0] = '.';
        frac[1] = (char)('0' + (f / 10) % 10);
        frac[2] = (char)('0' + f % 10);
        frac[3] = '\0';
        fm_append(out, cap, &pos, frac);
        fm_append(out, cap, &pos, " MB");
    } else if (bytes >= 1024u) {
        fm_append_uint(out, cap, &pos, (unsigned)(bytes / 1024u));
        fm_append(out, cap, &pos, " KB");
    } else {
        fm_append_uint(out, cap, &pos, (unsigned)bytes);
        fm_append(out, cap, &pos, " bytes");
    }
}

/* --- тома, «Мой компьютер» и пути --------------------------------------- */

static int fm_probe_locator(const char *loc)
{
    static struct sys_dirent tmp[1];
    if (!loc || !loc[0]) return 0;
    return delta_read_dir(loc, tmp, 1) >= 0;
}

static void fm_locator_from_name(const char *name, char *out, unsigned cap)
{
    unsigned pos = 0u;
    out[0] = '\0';
    fm_append(out, cap, &pos, name ? name : "");
    fm_append(out, cap, &pos, ":/");
}

static void fm_add_volume(const struct sys_disk_info *di,
                          const char *partname, int first)
{
    fm_vol_t *v;
    char loc[64];
    char name[24];
    unsigned pos = 0u;
    (void)first;
    if (!di || g_vol_count >= FM_MAX_VOLUMES) return;
    if (!partname || !partname[0]) {
        block_name(di->drive, name, sizeof(name));
        partname = name;
    }
    fm_locator_from_name(partname, loc, sizeof(loc));
    if (!fm_probe_locator(loc)) return;
    v = &g_vols[g_vol_count];
    for (pos = 0; pos < sizeof(*v); pos++) ((char *)v)[pos] = 0;
    v->valid = 1;
    fm_copy(v->name, sizeof(v->name), partname);
    fm_copy(v->locator, sizeof(v->locator), loc);
    fm_copy(v->fs_name, sizeof(v->fs_name), di->fs_name);
    fm_copy(v->label, sizeof(v->label), di->label);
    fm_copy(v->model, sizeof(v->model), di->model);
    v->kind = (int)di->kind;
    v->drive = di->drive;
    v->removable = di->removable ? 1 : 0;
    v->ejectable = di->ejectable ? 1 : 0;
    v->size_bytes = di->size_bytes;
    v->free_bytes = di->free_bytes;
    v->used_bytes = di->used_bytes;
    /* Вместо букв C/D/E показываем реальное имя блочного устройства
     * (sda, sdb, sr0, fd0 и т.п.), как его знают DeltaFS/HAL. */
    fm_copy(v->grid_label, sizeof(v->grid_label), partname);
    fm_copy(v->pane_title, sizeof(v->pane_title), partname);
    if (di->label[0] && !fm_eq(di->label, partname)) {
        pos = fm_slen(v->pane_title);
        fm_append(v->pane_title, sizeof(v->pane_title), &pos, " - ");
        fm_append(v->pane_title, sizeof(v->pane_title), &pos, di->label);
    }
    pos = 0u;
    fm_append(v->addr, sizeof(v->addr), &pos, partname);
    fm_append(v->addr, sizeof(v->addr), &pos, ":/");
    if (di->kind == BLOCK_KIND_FLOPPY) {
        fm_copy(v->icon, sizeof(v->icon),
                "/system/resources/icons/FloppyDisk.png");
    } else if (di->kind == BLOCK_KIND_ATAPI) {
        fm_copy(v->icon, sizeof(v->icon),
                "/system/resources/icons/CD-ROM.png");
    } else {
        fm_copy(v->icon, sizeof(v->icon),
                "/system/resources/icons/HDDDisak.png");
    }
    g_vol_count++;
}

static void fm_scan_volumes(void)
{
    struct sys_disk_info disks[16];
    int n = 0, i;
    g_vol_count = 0;
    for (i = 0; i < 16; i++) {
        struct sys_disk_info di;
        if (!delta_disk_stats((unsigned)i, &di)) break;
        if (!di.present) continue;
        disks[n++] = di;
    }
    for (i = 0; i < n; i++) {
        struct sys_disk_info *di = &disks[i];
        char nm[24];
        int added = 0;
        block_name(di->drive, nm, sizeof(nm));
        if (di->kind == BLOCK_KIND_FLOPPY ||
            di->kind == BLOCK_KIND_ATAPI || di->part_count == 0) {
            int before = g_vol_count;
            fm_add_volume(di, nm, 1);
            if (g_vol_count > before) added = 1;
        } else {
            /* Номера разделов — реальные слоты MBR/GPT (1..N), поэтому
             * перебираем слоты, а не только количество разделов. */
            unsigned p;
            for (p = 1u; p <= 16u; p++) {
                char pn[24];
                int before = g_vol_count;
                block_part_name(di->drive, p, pn, sizeof(pn));
                fm_add_volume(di, pn, added == 0);
                if (g_vol_count > before) added = 1;
            }
            if (!added) {
                int before = g_vol_count;
                fm_add_volume(di, nm, 1);
                if (g_vol_count > before) added = 1;
            }
        }
        (void)added;
    }
}

static uint32_t fm_vols_hash(void)
{
    uint32_t h = 2166136261u;
    int i;
    const char *p;

    h ^= (uint32_t)g_vol_count;
    h *= 16777619u;
    for (i = 0; i < g_vol_count; i++) {
        p = g_vols[i].locator;
        while (p && *p) { h ^= (unsigned char)*p++; h *= 16777619u; }
        p = g_vols[i].grid_label;
        while (p && *p) { h ^= (unsigned char)*p++; h *= 16777619u; }
        h ^= (uint32_t)g_vols[i].kind;
        h *= 16777619u;
        h ^= (uint32_t)g_vols[i].drive;
        h *= 16777619u;
        h ^= (uint32_t)(g_vols[i].size_bytes ^ (g_vols[i].size_bytes >> 32));
        h *= 16777619u;
        h ^= (uint32_t)g_vols[i].removable;
        h *= 16777619u;
        h ^= (uint32_t)g_vols[i].ejectable;
        h *= 16777619u;
    }
    return h;
}

static int fm_eject_label(void)
{
    int idx = g_selected;
    if (g_ctx_open && g_ctx_target >= 0) idx = g_ctx_target;
    if (idx >= 0 && idx < g_count && g_items[idx].kind == 2 &&
        g_items[idx].vol_idx >= 0 && g_items[idx].vol_idx < g_vol_count)
        return g_vols[g_items[idx].vol_idx].ejectable ? 1 : 0;
    if (!g_computer && g_vol_cur >= 0 && g_vol_cur < g_vol_count)
        return g_vols[g_vol_cur].ejectable ? 1 : 0;
    return 0;
}

static int fm_eject_target_drive(void)
{
    int idx = g_selected;
    if (g_ctx_open && g_ctx_target >= 0) idx = g_ctx_target;
    if (idx >= 0 && idx < g_count && g_items[idx].kind == 2 &&
        g_items[idx].vol_idx >= 0 && g_items[idx].vol_idx < g_vol_count) {
        fm_vol_t *v = &g_vols[g_items[idx].vol_idx];
        if (v->removable || v->ejectable) return (int)v->drive;
    }
    if (!g_computer && g_vol_cur >= 0 && g_vol_cur < g_vol_count) {
        fm_vol_t *v = &g_vols[g_vol_cur];
        if (v->removable || v->ejectable) return (int)v->drive;
    }
    return -1;
}

static void fm_eject_selected(void)
{
    int drive = fm_eject_target_drive();
    if (drive < 0) return;
    if (delta_block_eject((unsigned)drive) != 0) {
        fm_show_message(1, "Remove Device", "Cannot remove device",
                        "The device is busy or is not removable.");
        return;
    }
    fm_refresh();
}

static void fm_update_eject_button(void)
{
    mw_widget_t *w = mw_find(&g_ctx, FM_ID_EJECT);
    if (!w) return;
    mw_set_text(w, fm_eject_label() ? "Eject" : "Unmount");
    if (fm_eject_target_drive() >= 0)
        w->flags &= ~MW_F_DISABLED;
    else
        w->flags |= MW_F_DISABLED;
}

static void fm_sync_volumes(int force)
{
    char cur[FM_PATH_MAX];
    int was_computer = g_computer;
    uint32_t h;

    fm_copy(cur, sizeof(cur), g_computer ? "" : g_locator);
    fm_scan_volumes();
    h = fm_vols_hash();
    if (!force && h == g_vol_hash)
        return;
    g_vol_hash = h;
    if (was_computer) {
        g_computer = 1;
        g_locator[0] = '\0';
        fm_fill_computer_items();
        fm_update_display();
    } else if (!fm_navigate_raw(cur)) {
        (void)fm_navigate_raw("");
    }
    g_need_rebuild = 1;
    g_need_redraw = 1;
}

static int fm_find_volume_for_locator(const char *loc)
{
    int i;
    unsigned n;
    if (!loc || !loc[0]) return -1;
    for (i = 0; i < g_vol_count; i++) {
        n = fm_slen(g_vols[i].locator);
        if (n > 0u && fm_eq(g_vols[i].locator, loc)) return i;
        if (n > 0u && fm_slen(loc) > n) {
            unsigned k;
            for (k = 0u; k < n; k++)
                if (g_vols[i].locator[k] != loc[k]) break;
            if (k == n) return i;
        }
    }
    return -1;
}

static void fm_display_from_locator(const char *loc, char *out, unsigned cap)
{
    int v;
    unsigned pos = 0u;
    const char *rel;
    if (!out || !cap) return;
    out[0] = '\0';
    if (!loc || !loc[0]) {
        fm_copy(out, cap, "My Computer");
        return;
    }
    v = fm_find_volume_for_locator(loc);
    if (v < 0) {
        fm_copy(out, cap, loc);
        return;
    }
    rel = loc + fm_slen(g_vols[v].locator);
    fm_append(out, cap, &pos, g_vols[v].addr);
    if (rel && rel[0]) {
        unsigned n = fm_slen(rel);
        unsigned i;
        while (n > 0u && rel[n - 1u] == '/') n--;
        for (i = 0u; i < n; i++) {
            char ch = rel[i] == '/' ? '\\' : rel[i];
            if (pos + 1u < cap) {
                out[pos++] = ch;
                out[pos] = '\0';
            }
        }
    }
}

/* WM хранит имя иконки окна в 20-байтовом буфере (MD_OP_SET_ICON),
 * поэтому окну передаётся только короткое имя файла, без каталога. */
static const char *fm_icon_short(const char *path)
{
    const char *base = path ? path : "";
    const char *p;
    for (p = base; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    return base;
}

static void fm_update_display(void)
{
    if (g_computer) {
        fm_copy(g_display, sizeof(g_display), "My Computer");
        fm_copy(g_window_icon, sizeof(g_window_icon), "MyComputer.png");
        fm_copy(g_banner_icon, sizeof(g_banner_icon),
                "/system/resources/icons/MyComputer.png");
        fm_copy(g_banner_title, sizeof(g_banner_title), "My Computer");
    } else {
        fm_display_from_locator(g_locator, g_display, sizeof(g_display));
        g_vol_cur = fm_find_volume_for_locator(g_locator);
        if (g_vol_cur >= 0 && fm_eq(g_locator, g_vols[g_vol_cur].locator)) {
            fm_copy(g_window_icon, sizeof(g_window_icon),
                    fm_icon_short(g_vols[g_vol_cur].icon));
            fm_copy(g_banner_icon, sizeof(g_banner_icon), g_vols[g_vol_cur].icon);
            fm_copy(g_banner_title, sizeof(g_banner_title),
                    g_vols[g_vol_cur].pane_title);
        } else {
            const char *base = g_display;
            const char *p;
            fm_copy(g_window_icon, sizeof(g_window_icon), "FolderClosed.png");
            fm_copy(g_banner_icon, sizeof(g_banner_icon),
                    "/system/resources/icons/FolderClosed.png");
            for (p = g_display; *p; p++)
                if (*p == '\\' || *p == '/') base = p + 1;
            fm_copy(g_banner_title, sizeof(g_banner_title),
                    base && base[0] ? base : g_display);
        }
    }
    if (g_pick_mode) {
        fm_copy(g_banner_title, sizeof(g_banner_title), "Open File");
    }
    if (g_win) {
        (void)meteorit_window_set_title(g_win,
                                        g_pick_mode ? "Open File" : g_display);
        (void)meteorit_window_set_icon(g_win, g_window_icon);
    }
}

static int fm_is_audio_file(const char *name)
{
    return fm_ends_with_ci(name, ".mp3") || fm_ends_with_ci(name, ".wav") ||
           fm_ends_with_ci(name, ".aiff") || fm_ends_with_ci(name, ".aif") ||
           fm_ends_with_ci(name, ".au") || fm_ends_with_ci(name, ".flac") ||
           fm_ends_with_ci(name, ".ogg") || fm_ends_with_ci(name, ".oga") ||
           fm_ends_with_ci(name, ".m3u") || fm_ends_with_ci(name, ".m3u8") ||
           fm_ends_with_ci(name, ".pls");
}

static int fm_is_audio_playable(const char *name)
{
    return fm_is_audio_file(name) &&
           !fm_ends_with_ci(name, ".m3u") &&
           !fm_ends_with_ci(name, ".m3u8") &&
           !fm_ends_with_ci(name, ".pls");
}

static const char *fm_entry_icon(const char *name, int is_dir)
{
    if (is_dir) return "/system/resources/icons/FolderClosed.png";
    if (fm_ends_with_ci(name, ".elf")) {
        if (fm_contains(name, "notepad")) return "/system/resources/icons/Notepad.png";
        if (fm_contains(name, "cmd") || fm_contains(name, "terminal"))
            return "/system/resources/icons/CommandPrompt.png";
        if (fm_contains(name, "btop")) return "/system/resources/icons/TaskManager.png";
        if (fm_contains(name, "gallery")) return "/system/resources/icons/ControlPanel.png";
        if (fm_contains(name, "gl_cube")) return "/system/resources/icons/GameController.png";
        if (fm_contains(name, "files")) return "/system/resources/icons/Explorer.png";
        if (fm_contains(name, "power")) return "/system/resources/icons/Power.png";
        return "/system/resources/icons/ApplicationWindow.png";
    }
    if (fm_is_audio_file(name))
        return "/system/resources/icons/player.ico";
    if (fm_ends_with_ci(name, ".ini") || fm_ends_with_ci(name, ".conf"))
        return "/system/resources/icons/RegistryDocument.png";
    if (fm_ends_with_ci(name, ".txt") || fm_ends_with_ci(name, ".md") ||
        fm_ends_with_ci(name, ".log"))
        return "/system/resources/icons/GenericTextDocument.png";
    if (fm_ends_with_ci(name, ".drv")) return "/system/resources/icons/ControlPanel.png";
    if (fm_ends_with_ci(name, ".png") || fm_ends_with_ci(name, ".jpg") ||
        fm_ends_with_ci(name, ".bmp") || fm_ends_with_ci(name, ".svg") ||
        fm_ends_with_ci(name, ".ico"))
        return "/system/resources/icons/MyPictures.png";
    return "/system/resources/icons/GenericDocument.png";
}

static const char *fm_entry_type(const char *name, int is_dir)
{
    if (is_dir) return "File Folder";
    if (fm_ends_with_ci(name, ".elf")) return "Application";
    if (fm_ends_with_ci(name, ".txt") || fm_ends_with_ci(name, ".md") ||
        fm_ends_with_ci(name, ".log") || fm_ends_with_ci(name, ".conf") ||
        fm_ends_with_ci(name, ".ini"))
        return "Text Document";
    if (fm_is_audio_file(name)) return "Audio File";
    if (fm_ends_with_ci(name, ".png") || fm_ends_with_ci(name, ".jpg") ||
        fm_ends_with_ci(name, ".jpeg") || fm_ends_with_ci(name, ".ico") ||
        fm_ends_with_ci(name, ".svg"))
        return "Image";
    return "File";
}

static int fm_is_image_file(const char *name)
{
    return fm_ends_with_ci(name, ".png") || fm_ends_with_ci(name, ".jpg") ||
           fm_ends_with_ci(name, ".jpeg") || fm_ends_with_ci(name, ".ico") ||
           fm_ends_with_ci(name, ".svg");
}

static void fm_join_locator(const char *base, const char *name,
                            char *out, unsigned cap)
{
    unsigned pos = 0u;
    out[0] = '\0';
    if (!base || !base[0] || !name || !name[0]) return;
    fm_append(out, cap, &pos, base);
    fm_append(out, cap, &pos, name);
    fm_append(out, cap, &pos, "/");
}

static int fm_item_cmp(const fm_item_t *a, const fm_item_t *b)
{
    int i;
    if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
    for (i = 0; a->name[i] && b->name[i]; i++) {
        char ca = fm_lower(a->name[i]), cb = fm_lower(b->name[i]);
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    if (a->name[i] == b->name[i]) return 0;
    return a->name[i] ? 1 : -1;
}

static void fm_sort_items(void)
{
    int i, j;
    for (i = 1; i < g_count; i++) {
        fm_item_t key = g_items[i];
        j = i - 1;
        while (j >= 0 && fm_item_cmp(&key, &g_items[j]) < 0) {
            g_items[j + 1] = g_items[j];
            j--;
        }
        g_items[j + 1] = key;
    }
}

static void fm_fill_computer_items(void)
{
    static const char *special_names[5] = {
        "Printers", "Control Panel", "Dial-Up Networking",
        "Scheduled Tasks", "Web Folders"
    };
    static const char *special_icons[5] = {
        "/system/resources/icons/Printer.png",
        "/system/resources/icons/Appearance.png",
        "/system/resources/icons/DialUpConnection.png",
        "/system/resources/icons/TaskManager.png",
        "/system/resources/icons/NetworkFolder.png"
    };
    int i;
    g_count = 0;
    for (i = 0; i < g_vol_count && g_count < FM_MAX_ITEMS; i++) {
        fm_item_t *it = &g_items[g_count++];
        fm_vol_t *v = &g_vols[i];
        fm_copy(it->name, sizeof(it->name), v->grid_label);
        fm_copy(it->display, sizeof(it->display), v->grid_label);
        fm_copy(it->locator, sizeof(it->locator), v->locator);
        fm_copy(it->icon, sizeof(it->icon), v->icon);
        if (v->kind == BLOCK_KIND_FLOPPY)
            fm_copy(it->type_desc, sizeof(it->type_desc), "3½ Floppy");
        else if (v->kind == BLOCK_KIND_ATAPI)
            fm_copy(it->type_desc, sizeof(it->type_desc), "CD-ROM Drive");
        else
            fm_copy(it->type_desc, sizeof(it->type_desc), "Local Disk");
        it->kind = 2;
        it->is_dir = 1;
        it->vol_idx = i;
        it->special = -1;
    }
    for (i = 0; i < 5 && g_count < FM_MAX_ITEMS; i++) {
        fm_item_t *it = &g_items[g_count++];
        fm_copy(it->name, sizeof(it->name), special_names[i]);
        fm_copy(it->display, sizeof(it->display), special_names[i]);
        it->locator[0] = '\0';
        fm_copy(it->icon, sizeof(it->icon), special_icons[i]);
        fm_copy(it->type_desc, sizeof(it->type_desc), "System Folder");
        it->kind = 3;
        it->is_dir = 1;
        it->vol_idx = -1;
        it->special = i;
    }
    g_selected = g_count > 0 ? 0 : -1;
    g_scroll = 0;
}

static void fm_fill_dir_items(const char *loc, struct sys_dirent *ents, int n)
{
    int i;
    g_count = 0;
    for (i = 0; i < n && g_count < FM_MAX_ITEMS; i++) {
        fm_item_t *it;
        if (fm_eq(ents[i].name, ".") || fm_eq(ents[i].name, ".."))
            continue;
        if (g_pick_mode && !ents[i].is_dir &&
            !fm_is_audio_playable(ents[i].name))
            continue;
        it = &g_items[g_count++];
        fm_copy(it->name, sizeof(it->name), ents[i].name);
        fm_copy(it->display, sizeof(it->display), ents[i].name);
        it->is_dir = ents[i].is_dir ? 1 : 0;
        if (it->is_dir) {
            fm_join_locator(loc, ents[i].name, it->locator,
                            sizeof(it->locator));
        } else {
            unsigned ppos = 0u;
            it->locator[0] = '\0';
            fm_append(it->locator, sizeof(it->locator), &ppos, loc);
            fm_append(it->locator, sizeof(it->locator), &ppos, ents[i].name);
        }
        it->size = ents[i].size;
        it->kind = it->is_dir ? 0 : 1;
        it->vol_idx = -1;
        it->special = -1;
        if (!it->is_dir && fm_is_image_file(ents[i].name))
            fm_copy(it->icon, sizeof(it->icon), it->locator);
        else
            fm_copy(it->icon, sizeof(it->icon),
                    fm_entry_icon(ents[i].name, it->is_dir));
        fm_copy(it->type_desc, sizeof(it->type_desc),
                fm_entry_type(ents[i].name, it->is_dir));
    }
    fm_sort_items();
    g_selected = g_count > 0 ? 0 : -1;
    g_scroll = 0;
}

static void fm_history_push(char hist[FM_HIST_MAX][FM_PATH_MAX],
                            int *count, const char *loc)
{
    int i;
    const char *p = loc ? loc : "";
    if (*count > 0 && fm_eq(hist[*count - 1], p)) return;
    if (*count >= FM_HIST_MAX) {
        for (i = 1; i < FM_HIST_MAX; i++)
            fm_copy(hist[i - 1], FM_PATH_MAX, hist[i]);
        *count = FM_HIST_MAX - 1;
    }
    fm_copy(hist[(*count)++], FM_PATH_MAX, p);
}

static int fm_navigate_raw(const char *loc)
{
    static struct sys_dirent tmp[FM_MAX_ENTRIES];
    if (!loc || !loc[0]) {
        g_computer = 1;
        g_locator[0] = '\0';
        fm_fill_computer_items();
        fm_update_display();
        g_last_click = -1;
        g_need_rebuild = 1;
        g_need_redraw = 1;
        return 1;
    }
    {
        char norm[FM_PATH_MAX];
        unsigned n = fm_slen(loc), pos = 0u;
        if (n + 2u >= sizeof(norm)) return 0;
        norm[0] = '\0';
        fm_append(norm, sizeof(norm), &pos, loc);
        if (pos == 0u || norm[pos - 1u] != '/') {
            norm[pos++] = '/';
            norm[pos] = '\0';
        }
        n = (unsigned)delta_read_dir(norm, tmp, FM_MAX_ENTRIES);
        if ((int)n < 0) return 0;
        g_computer = 0;
        fm_copy(g_locator, sizeof(g_locator), norm);
        fm_fill_dir_items(g_locator, tmp, (int)n);
        fm_update_display();
        g_last_click = -1;
        g_need_rebuild = 1;
        g_need_redraw = 1;
        return 1;
    }
}

static int fm_navigate(const char *loc, int push)
{
    char cur[FM_PATH_MAX];
    if (push) fm_copy(cur, sizeof(cur), g_computer ? "" : g_locator);
    if (!fm_navigate_raw(loc)) return 0;
    if (push) {
        fm_history_push(g_back, &g_back_count, cur);
        g_fwd_count = 0;
    }
    return 1;
}

static void fm_refresh(void)
{
    char cur[FM_PATH_MAX];
    (void)delta_block_rescan();
    fm_copy(cur, sizeof(cur), g_computer ? "" : g_locator);
    fm_scan_volumes();
    g_vol_hash = fm_vols_hash();
    if (g_computer || !fm_navigate_raw(cur)) {
        (void)fm_navigate_raw("");
    }
    g_need_rebuild = 1;
    g_need_redraw = 1;
}

static void fm_go_up(void)
{
    char loc[FM_PATH_MAX];
    unsigned n;
    int vol;
    if (g_computer) return;
    vol = fm_find_volume_for_locator(g_locator);
    if (vol >= 0 && fm_eq(g_locator, g_vols[vol].locator)) {
        (void)fm_navigate("", 1);
        return;
    }
    fm_copy(loc, sizeof(loc), g_locator);
    n = fm_slen(loc);
    while (n > 0u && loc[n - 1u] == '/') n--;
    while (n > 0u && loc[n - 1u] != '/') n--;
    loc[n] = '\0';
    if (n == 0u || !loc[0]) {
        (void)fm_navigate("", 1);
        return;
    }
    if (vol >= 0 && fm_slen(loc) < fm_slen(g_vols[vol].locator))
        fm_copy(loc, sizeof(loc), g_vols[vol].locator);
    (void)fm_navigate(loc, 1);
}

static void fm_go_back(void)
{
    char cur[FM_PATH_MAX];
    char target[FM_PATH_MAX];
    if (g_back_count <= 0) return;
    fm_copy(cur, sizeof(cur), g_computer ? "" : g_locator);
    fm_copy(target, sizeof(target), g_back[--g_back_count]);
    fm_history_push(g_fwd, &g_fwd_count, cur);
    (void)fm_navigate_raw(target);
}

static void fm_go_forward(void)
{
    char cur[FM_PATH_MAX];
    char target[FM_PATH_MAX];
    if (g_fwd_count <= 0) return;
    fm_copy(cur, sizeof(cur), g_computer ? "" : g_locator);
    fm_copy(target, sizeof(target), g_fwd[--g_fwd_count]);
    fm_history_push(g_back, &g_back_count, cur);
    (void)fm_navigate_raw(target);
}

static int fm_spawn(const char *path, const char *args)
{
    char saved[192];
    unsigned n;
    int pid;
    if (!path || !path[0]) return -1;
    saved[0] = '\0';
    n = delta_prog_args(saved, (unsigned)sizeof(saved) - 1u);
    if (n >= sizeof(saved)) n = (unsigned)sizeof(saved) - 1u;
    saved[n] = '\0';
    (void)delta_set_prog_args(args ? args : "");
    pid = delta_spawn(path, 0u);
    (void)delta_set_prog_args(saved);
    return pid;
}

/* Открытые из файлового менеджера приложения — его дети; без ожидания
 * после закрытия они остаются зомби. */
static void fm_reap_children(void)
{
    int status = 0;
    int guard = 0;
    while (guard++ < 16) {
        int pid = delta_try_wait(0, &status);
        if (pid <= 0)
            break;
    }
}

/* --- отдельные системные окна сообщений и свойств ----------------------- */

static void fm_dlg_build_ui(void)
{
    mw_widget_t *wv;
    int i, line = 0;
    char lines[4][MW_TEXT_MAX];
    unsigned pos = 0u;
    int w = g_dlg.w > 0 ? g_dlg.w : 360;
    int h = g_dlg.h > 0 ? g_dlg.h : 140;
    int text_w = w - 72;
    int chars = text_w / 7;
    int tlines = 1, th;
    unsigned ti;
    int info_y;

    if (chars < 8) chars = 8;
    for (ti = 0u; g_dlg.text[ti]; ti++) {
        if (g_dlg.text[ti] == '\n') { tlines++; continue; }
        if ((ti + 1u) % (unsigned)chars == 0u) tlines++;
    }
    th = tlines * 17 + 4;
    if (th < 32) th = 32;

    mw_ctx_free_images(&g_dlg.wctx);
    mw_ctx_init(&g_dlg.wctx, &g_theme);
    mw_ctx_set_metrics(&g_dlg.wctx, 12, 22);

    wv = mw_add(&g_dlg.wctx, MW_IMAGE, FM_DLG_ID_ICON, 16, 18, 32, 32);
    if (wv) {
        wv->style = MW_IMAGE_FIT;
        mw_set_image(wv, g_dlg.icon[0] ? g_dlg.icon :
                         "/system/resources/icons/Information.png");
    }
    wv = mw_add(&g_dlg.wctx, MW_STATIC, FM_DLG_ID_TEXT, 58, 16, text_w,
                th < 20 ? 20 : th);
    if (wv) mw_set_text(wv, g_dlg.text);

    for (i = 0; i < 4; i++) lines[i][0] = '\0';
    for (i = 0; g_dlg.info[i] && line < 4; i++) {
        unsigned n = 0u;
        while (g_dlg.info[i] && g_dlg.info[i] != '\n' &&
               line < 4 && n + 1u < MW_TEXT_MAX) {
            lines[line][n++] = g_dlg.info[i++];
        }
        lines[line][n] = '\0';
        line++;
        if (g_dlg.info[i] == '\n') i++;
        if (!g_dlg.info[i]) break;
    }
    info_y = 16 + (th > 32 ? th : 32) + 8;
    for (i = 0; i < line; i++) {
        wv = mw_add(&g_dlg.wctx, MW_STATIC, FM_DLG_ID_INFO + i,
                    58, info_y + i * 18, text_w, 16);
        if (wv) mw_set_text(wv, lines[i]);
    }
    wv = mw_add(&g_dlg.wctx, MW_BUTTON, FM_DLG_ID_OK,
                (w - 75) / 2, h - 14 - 24, 75, 24);
    if (wv) mw_set_text(wv, "OK");
    mw_set_focus(&g_dlg.wctx, FM_DLG_ID_OK);
    (void)pos;
    (void)h;
}

static void fm_dlg_close(void)
{
    if (!g_dlg.open && !g_dlg.win) return;
    mw_ctx_free_images(&g_dlg.wctx);
    if (g_dlg.font) dglFontFree(g_dlg.font);
    g_dlg.font = 0;
    if (g_dlg.dgl) {
        dglMakeCurrent(g_dlg.dgl);
        dglDestroyContext(g_dlg.dgl);
    }
    g_dlg.dgl = 0;
    if (g_dlg.win) meteorit_window_destroy(g_dlg.win);
    g_dlg.win = 0;
    memset(&g_dlg, 0, sizeof(g_dlg));
    g_need_redraw = 1;
}

static int fm_dlg_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    int resized;
    if (!g_dlg.open || !g_dlg.win || !g_dlg.dgl) return -1;
    s = meteorit_window_surface(g_dlg.win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0) return -1;
    if (g_dlg.cv.pixels == s->pixels && g_dlg.cv.width == s->width &&
        g_dlg.cv.height == s->height && g_dlg.cv.pitch == s->pitch &&
        g_dlg.cv.format == s->format)
        return 0;
    resized = (g_dlg.w != s->width || g_dlg.h != s->height);
    memset(&ds, 0, sizeof(ds));
    ds.pixels = s->pixels;
    ds.width = s->width;
    ds.height = s->height;
    ds.pitch = s->pitch;
    ds.format = s->format;
    (void)dglAttachSurface(g_dlg.dgl, &ds, 0);
    dglMakeCurrent(g_dlg.dgl);
    mg_canvas_set_context(&g_dlg.cv, g_dlg.dgl, g_dlg.font, s->pixels,
                          s->width, s->height, s->pitch, s->format);
    g_dlg.w = s->width;
    g_dlg.h = s->height;
    mg_prepare_2d(g_dlg.dgl, s->width, s->height);
    if (resized) fm_dlg_build_ui();
    return 0;
}

static void fm_dlg_draw(void)
{
    if (!g_dlg.open || !g_dlg.dgl) return;
    if (fm_dlg_sync_surface() != 0) return;
    dglMakeCurrent(g_dlg.dgl);
    mg_fill_rect(&g_dlg.cv, 0, 0, g_dlg.w, g_dlg.h, g_theme.window_bg);
    mw_ctx_draw(&g_dlg.wctx, &g_dlg.cv);
    (void)meteorit_window_present(g_dlg.win, (unsigned)g_dlg.frame++);
    g_dlg.redraw = 0;
}

static void fm_dlg_open(int kind, const char *icon, const char *title,
                        const char *text, const char *info)
{
    MeteoritWindowDesc wd;
    MeteoritSurface *s;
    dgl_surface_t ds;
    int dw = 360, dh = 140;
    {
        int chars = (dw - 72) / 7;
        int tl = 1, il = 1;
        unsigned ti, col = 0u;
        if (chars < 8) chars = 8;
        for (ti = 0u; text && text[ti]; ti++) {
            if (text[ti] == '\n') {
                tl++;
                col = 0u;
            } else {
                col++;
                if (col >= (unsigned)chars) {
                    tl++;
                    col = 0u;
                }
            }
        }
        for (ti = 0u; info && info[ti]; ti++)
            if (info[ti] == '\n') il++;
        dh = 16 + tl * 17 + 8
             + (info && info[0] ? il * 18 : 0)
             + 14 + 24 + 14;
        if (dh < 102) dh = 102;
        if (dh > 220) dh = 220;
    }

    if (g_dlg.open) fm_dlg_close();
    memset(&g_dlg, 0, sizeof(g_dlg));
    g_dlg.kind = kind;
    fm_copy(g_dlg.title, sizeof(g_dlg.title), title ? title : "DeltaOS");
    fm_copy(g_dlg.text, sizeof(g_dlg.text), text ? text : "");
    fm_copy(g_dlg.info, sizeof(g_dlg.info), info ? info : "");
    if (icon && icon[0]) {
        fm_copy(g_dlg.icon, sizeof(g_dlg.icon), icon);
    } else if (kind == 1) {
        fm_copy(g_dlg.icon, sizeof(g_dlg.icon),
                "/system/resources/icons/w98_msg_error.ico");
    } else if (kind == 2) {
        fm_copy(g_dlg.icon, sizeof(g_dlg.icon),
                "/system/resources/icons/w98_msg_warning.ico");
    } else {
        fm_copy(g_dlg.icon, sizeof(g_dlg.icon),
                "/system/resources/icons/Information.png");
    }
    if (dw > g_disp_w - 20) dw = g_disp_w - 20;
    if (dh > g_disp_h - 60) dh = g_disp_h - 60;
    if (dw < 240) dw = 240;
    if (dh < 150) dh = 150;
    memset(&wd, 0, sizeof(wd));
    wd.width = (unsigned)dw;
    wd.height = (unsigned)dh;
    wd.flags = METEORIT_WINDOW_DECORATED | METEORIT_WINDOW_DIALOG |
               METEORIT_WINDOW_PARENT_MODAL;
    wd.parent_pid = 0; /* свой процесс: блокирует главное окно FM */
    wd.buttons = METEORIT_WINDOW_BUTTON_CLOSE;
    wd.x = (g_disp_w - dw) / 2;
    wd.y = (g_disp_h - dh) / 2;
    if (wd.x < 0) wd.x = 0;
    if (wd.y < 0) wd.y = 0;
    fm_copy(wd.title, sizeof(wd.title), g_dlg.title);
    {
        const char *short_icon = fm_icon_short(g_dlg.icon);
        if (short_icon && short_icon[0])
            fm_copy(wd.icon, sizeof(wd.icon), short_icon);
        else
            fm_copy(wd.icon, sizeof(wd.icon), "ApplicationWindow.png");
    }
    if (meteorit_window_create(g_dpy, &wd, &g_dlg.win) != 0 || !g_dlg.win) {
        g_dlg.win = 0;
        delta_serial_print("METEORIT-FILES: dialog create failed\n");
        return;
    }
    (void)meteorit_window_set_title(g_dlg.win, g_dlg.title);
    if (wd.icon[0]) (void)meteorit_window_set_icon(g_dlg.win, wd.icon);
    s = meteorit_window_surface(g_dlg.win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0) {
        fm_dlg_close();
        return;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = s->pixels;
    ds.width = s->width;
    ds.height = s->height;
    ds.pitch = s->pitch;
    ds.format = s->format;
    g_dlg.dgl = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!g_dlg.dgl) {
        fm_dlg_close();
        return;
    }
    mg_prepare_2d(g_dlg.dgl, s->width, s->height);
    g_dlg.font = mg_font_create_default();
    if (!g_dlg.font) {
        fm_dlg_close();
        return;
    }
    (void)dglFontLoadTrueType(g_dlg.font,
                              "/system/resources/fonts/OpenSans-Regular.ttf",
                              13);
    mg_canvas_init(&g_dlg.cv, g_dlg.dgl, g_dlg.font, s->pixels, s->width,
                   s->height, s->pitch, s->format);
    g_dlg.w = s->width;
    g_dlg.h = s->height;
    g_dlg.open = 1;
    g_dlg.redraw = 1;
    fm_dlg_build_ui();
}

static int fm_dlg_event(const MeteoritEvent *ev)
{
    mw_input_t in;
    mw_widget_t *ch;
    unsigned i;
    if (!g_dlg.open || !ev) return 0;
    if (ev->type == METEORIT_EVENT_CLOSE) {
        fm_dlg_close();
        return 1;
    }
    if (ev->type == METEORIT_EVENT_CONFIGURE) {
        if (fm_dlg_sync_surface() == 0) g_dlg.redraw = 1;
        return 1;
    }
    if (ev->type == METEORIT_EVENT_KEY && ev->pressed) {
        if (ev->key == MW_KEY_ESC || ev->key == MW_KEY_ENTER ||
            ev->key == 28) {
            fm_dlg_close();
            return 1;
        }
    }
    for (i = 0u; i < sizeof(in); i++) ((char *)&in)[i] = 0;
    if (ev->type == METEORIT_EVENT_MOUSE_MOVE) {
        in.type = MW_EV_MOVE;
        in.x = ev->x;
        in.y = ev->y;
    } else if (ev->type == METEORIT_EVENT_MOUSE_BUTTON) {
        if (ev->button == 2) return 0;
        in.type = ev->pressed ? MW_EV_DOWN : MW_EV_UP;
        in.x = ev->x;
        in.y = ev->y;
        in.button = ev->button;
    } else if (ev->type == METEORIT_EVENT_KEY) {
        if (!ev->pressed) return 0;
        in.type = MW_EV_KEY;
        in.key = ev->key;
        in.mods = ev->mods;
    } else if (ev->type == METEORIT_EVENT_TEXT) {
        in.type = MW_EV_TEXT;
        in.codepoint = ev->codepoint ? ev->codepoint :
                       (uint32_t)(unsigned char)ev->text[0];
        in.mods = ev->mods;
    } else {
        return 0;
    }
    ch = mw_ctx_event(&g_dlg.wctx, &in);
    if (ch && ch->id == FM_DLG_ID_OK && (ch->changed & MW_CH_CLICK)) {
        fm_dlg_close();
        return 1;
    }
    g_dlg.redraw = 1;
    return 1;
}

static int fm_dlg_poll(void)
{
    MeteoritEvent ev;
    int got = 0;
    if (!g_dlg.open || !g_dlg.win) return 0;
    while (meteorit_window_poll_event(g_dlg.win, &ev)) {
        got = 1;
        (void)fm_dlg_event(&ev);
        if (!g_dlg.open) break;
    }
    if (g_dlg.open && g_dlg.redraw) fm_dlg_draw();
    return got;
}

static void fm_show_message(int kind, const char *title,
                            const char *text, const char *info)
{
    fm_dlg_open(kind, 0, title ? title : "Error",
                text ? text : "", info ? info : "");
}

static void fm_launch_error(const char *name)
{
    char text[MW_TEXT_MAX];
    unsigned pos = 0u;
    text[0] = '\0';
    fm_append(text, sizeof(text), &pos, "Cannot start \"");
    fm_append(text, sizeof(text), &pos, name ? name : "program");
    fm_append(text, sizeof(text), &pos, "\".");
    fm_show_message(1, "Error Starting Application", text,
                    "The file is not a valid DeltaOS ELF application.");
}

static void fm_append_quoted(char *dst, unsigned cap, unsigned *pos,
                             const char *s)
{
    fm_append(dst, cap, pos, "\"");
    if (s) {
        while (*s && *pos + 1u < cap)
            dst[(*pos)++] = *s++;
    }
    if (*pos < cap)
        dst[*pos] = '\0';
    fm_append(dst, cap, pos, "\"");
}

static void fm_open_item(int idx)
{
    char args[FM_PATH_MAX + 32];
    unsigned pos = 0u;
    fm_item_t *it;
    int pid;
    if (idx < 0 || idx >= g_count) return;
    it = &g_items[idx];
    if (it->kind == 2) {
        (void)fm_navigate(it->locator, 1);
        (void)meteorit_audio_play_event("folder_open");
        return;
    }
    if (it->kind == 3) {
        fm_show_message(0, it->display, it->display,
                        "This item is not available in DeltaOS.");
        return;
    }
    if (it->is_dir) {
        (void)fm_navigate(it->locator, 1);
        (void)meteorit_audio_play_event("folder_open");
        return;
    }
    if (g_pick_mode) {
        if (!fm_is_audio_playable(it->name)) {
            fm_show_message(1, "Open File", "Select an audio file",
                            it->display[0] ? it->display : it->name);
            return;
        }
        args[0] = '\0';
        pos = 0u;
        fm_append(args, sizeof(args), &pos, "--play=");
        fm_append_quoted(args, sizeof(args), &pos, it->locator);
        (void)meteorit_audio_play_event("file_open");
        pid = fm_spawn("/system/bin/meteorit/meteorit-player.elf", args);
        if (pid <= 0) {
            fm_show_message(1, "Error Playing Audio",
                            "Cannot play this file.",
                            "Meteorit Player could not be started.");
            return;
        }
        g_running = 0;
        return;
    }
    if (fm_ends_with_ci(it->name, ".elf")) {
        (void)meteorit_audio_play_event("open");
        pid = fm_spawn(it->locator, "");
        if (pid <= 0) fm_launch_error(it->display);
        return;
    }
    args[0] = '\0';
    fm_append(args, sizeof(args), &pos, "--open=");
    fm_append(args, sizeof(args), &pos, it->locator);
    if (fm_is_image_file(it->name)) {
        (void)meteorit_audio_play_event("file_open");
        pid = fm_spawn("/system/bin/meteorit/meteorit-viewer.elf", args);
        if (pid <= 0) {
            fm_show_message(1, "Error Opening Image",
                            "Cannot open this image.",
                            "Meteorit Viewer could not be started.");
        }
        return;
    }
    if (fm_is_audio_file(it->name)) {
        args[0] = '\0';
        pos = 0u;
        fm_append(args, sizeof(args), &pos, "--play=");
        fm_append_quoted(args, sizeof(args), &pos, it->locator);
        (void)meteorit_audio_play_event("file_open");
        pid = fm_spawn("/system/bin/meteorit/meteorit-player.elf", args);
        if (pid <= 0) {
            fm_show_message(1, "Error Playing Audio",
                            "Cannot play this file.",
                            "Meteorit Player could not be started.");
        }
        return;
    }
    (void)meteorit_audio_play_event("file_open");
    pid = fm_spawn("/system/bin/apps/notepad.elf", args);
    if (pid <= 0) {
        fm_show_message(1, "Error Opening File",
                        "Cannot open this file.",
                        "Notepad could not be started.");
    }
}

/* --- меню ---------------------------------------------------------------- */

static void fm_init_menu_table(mw_item_t *dst, const fm_menu_def_t *def,
                               int n)
{
    int i;
    for (i = 0; i < n; i++) {
        mw_item_init(&dst[i], def[i].label, "", def[i].action);
        dst[i].flags = def[i].flags;
    }
}

static void fm_init_menus(void)
{
    static const char *titles[6] = {
        "File", "Edit", "View", "Go", "Favorites", "Help"
    };
    int i;
    for (i = 0; i < 6; i++)
        mw_item_init(&g_mb_items[i], titles[i], "", 0);
    g_menu_counts[0] = (int)(sizeof(g_file_def) / sizeof(g_file_def[0]));
    g_menu_counts[1] = (int)(sizeof(g_edit_def) / sizeof(g_edit_def[0]));
    g_menu_counts[2] = (int)(sizeof(g_view_def) / sizeof(g_view_def[0]));
    g_menu_counts[3] = (int)(sizeof(g_go_def) / sizeof(g_go_def[0]));
    g_menu_counts[4] = (int)(sizeof(g_fav_def) / sizeof(g_fav_def[0]));
    g_menu_counts[5] = (int)(sizeof(g_help_def) / sizeof(g_help_def[0]));
    fm_init_menu_table(g_menu_items[0], g_file_def, g_menu_counts[0]);
    fm_init_menu_table(g_menu_items[1], g_edit_def, g_menu_counts[1]);
    fm_init_menu_table(g_menu_items[2], g_view_def, g_menu_counts[2]);
    fm_init_menu_table(g_menu_items[3], g_go_def, g_menu_counts[3]);
    fm_init_menu_table(g_menu_items[4], g_fav_def, g_menu_counts[4]);
    fm_init_menu_table(g_menu_items[5], g_help_def, g_menu_counts[5]);
}

static int fm_menubar_index_at(int x)
{
    int i, ix = 2;
    for (i = 0; i < 6; i++) {
        int cells = (int)fm_slen(g_mb_items[i].label);
        int iw;
        if (cells < 1) cells = 1;
        iw = cells * 8 + 16;
        if (x >= ix && x < ix + iw) return i;
        ix += iw;
    }
    return -1;
}

static void fm_close_menu(void)
{
    mw_widget_t *popup = mw_find(&g_ctx, FM_ID_POPUP);
    mw_widget_t *mb = mw_find(&g_ctx, FM_ID_MENUBAR);
    if (popup) mw_set_visible(popup, 0);
    if (mb) mb->selected = -1;
    g_menu_open = 0;
    mw_set_focus(&g_ctx, -1);
    g_need_redraw = 1;
}

static void fm_open_menu(int idx)
{
    mw_widget_t *popup = mw_find(&g_ctx, FM_ID_POPUP);
    mw_widget_t *mb = mw_find(&g_ctx, FM_ID_MENUBAR);
    int i, x = 2, w = 120, h = 4, count;
    if (!popup || !mb || idx < 0 || idx >= 6) return;
    for (i = 0; i < idx; i++) {
        int cells = (int)fm_slen(g_mb_items[i].label);
        if (cells < 1) cells = 1;
        x += cells * 8 + 16;
    }
    count = g_menu_counts[idx];
    for (i = 0; i < count; i++) {
        int lc = (int)fm_slen(g_menu_items[idx][i].label);
        int iw = (lc > 0 ? lc : 1) * 8 + 28;
        if (iw > w) w = iw;
        h += (g_menu_items[idx][i].flags & MW_ITEM_SEPARATOR) ? 8 : 22;
    }
    if (x + w > g_win_w - 2) x = g_win_w - w - 2;
    if (x < 0) x = 0;
    mw_set_items(popup, g_menu_items[idx], count, count);
    popup->selected = 0;
    for (i = 0; i < count; i++) {
        if (!(g_menu_items[idx][i].flags &
              (MW_ITEM_SEPARATOR | MW_ITEM_DISABLED))) {
            popup->selected = i;
            break;
        }
    }
    popup->rect.x = x;
    popup->rect.y = FM_MENU_H;
    popup->rect.w = w;
    popup->rect.h = h;
    mw_set_visible(popup, 1);
    mb->selected = idx;
    g_menu_open = idx + 1;
    mw_set_focus(&g_ctx, FM_ID_POPUP);
    g_need_redraw = 1;
}

static void fm_geometry(int *menu_h, int *toolbar_y, int *toolbar_h,
                        int *addr_y, int *addr_h, int *status_y,
                        int *main_x, int *main_y, int *main_w, int *main_h);
static void fm_set_grid_focus(int selected);

static void fm_close_ctx(void)
{
    mw_widget_t *ctx = mw_find(&g_ctx, FM_ID_CTX);
    if (ctx) mw_set_visible(ctx, 0);
    g_ctx_open = 0;
    mw_set_focus(&g_ctx, -1);
    g_need_redraw = 1;
}

static int fm_grid_item_at(int x, int y)
{
    int i;
    for (i = 0; i < FM_MAX_VISIBLE; i++) {
        mw_widget_t *w = mw_find(&g_ctx, FM_ID_GRID + i);
        int idx;
        if (!w || !(w->flags & MW_F_VISIBLE)) continue;
        if (x < w->rect.x || y < w->rect.y ||
            x >= w->rect.x + w->rect.w ||
            y >= w->rect.y + w->rect.h)
            continue;
        idx = g_scroll + i;
        if (idx >= 0 && idx < g_count) return idx;
    }
    return -1;
}

static void fm_open_ctx_at(int x, int y)
{
    mw_widget_t *ctx = mw_find(&g_ctx, FM_ID_CTX);
    int mh, ty, th, ay, ah, sy, mx, my, mw, mhgt;
    int i, w = 120, h = 4;
    int idx;
    if (!ctx) return;
    fm_geometry(&mh, &ty, &th, &ay, &ah, &sy, &mx, &my, &mw, &mhgt);
    idx = fm_grid_item_at(x, y);
    if (idx < 0 && !(x >= mx && x < mx + mw && y >= my && y < my + mhgt))
        return;
    if (g_menu_open) fm_close_menu();
    if (idx >= 0) {
        int n = 0;
        g_ctx_target = idx;
        g_selected = idx;
        fm_set_grid_focus(idx);
        fm_update_eject_button();
        mw_item_init(&g_ctx_items[n++], "Open", "", MA_OPEN);
        if (g_items[idx].kind == 0 || g_items[idx].kind == 1) {
            mw_item_init(&g_ctx_items[n++], "Cut", "", MA_CUT);
            mw_item_init(&g_ctx_items[n++], "Copy", "", MA_COPY);
            mw_item_init(&g_ctx_items[n++], "Delete", "", MA_DELETE);
        }
        if (g_items[idx].kind == 2 && g_items[idx].vol_idx >= 0 &&
            g_items[idx].vol_idx < g_vol_count) {
            fm_vol_t *v = &g_vols[g_items[idx].vol_idx];
            if (v->removable || v->ejectable)
                mw_item_init(&g_ctx_items[n++],
                             v->ejectable ? "Eject" : "Unmount",
                             "", MA_EJECT);
        }
        mw_item_init(&g_ctx_items[n++], "Copy Path", "", MA_COPY_PATH);
        mw_item_init(&g_ctx_items[n++], "Properties", "", MA_PROPERTIES);
        g_ctx_count = n;
    } else {
        g_ctx_target = -1;
        g_ctx_count = 0;
        mw_item_init(&g_ctx_items[g_ctx_count++], "Refresh", "", MA_REFRESH);
        mw_item_init(&g_ctx_items[g_ctx_count++], "Up", "", MA_UP);
        if (g_computer) g_ctx_items[g_ctx_count - 1].flags = MW_ITEM_DISABLED;
        mw_item_init(&g_ctx_items[g_ctx_count++], "New Folder", "",
                     MA_NEW_FOLDER);
        if (g_computer) g_ctx_items[g_ctx_count - 1].flags = MW_ITEM_DISABLED;
        if (g_clip_mode) {
            mw_item_init(&g_ctx_items[g_ctx_count++], "Paste", "", MA_PASTE);
            if (g_computer) g_ctx_items[g_ctx_count - 1].flags =
                MW_ITEM_DISABLED;
        }
        mw_item_init(&g_ctx_items[g_ctx_count++], "", "", MA_NONE);
        g_ctx_items[g_ctx_count - 1].flags = MW_ITEM_SEPARATOR;
        mw_item_init(&g_ctx_items[g_ctx_count++], "Copy Path", "",
                     MA_COPY_PATH);
        mw_item_init(&g_ctx_items[g_ctx_count++], "Properties", "",
                     MA_PROPERTIES);
    }
    for (i = 0; i < g_ctx_count; i++) {
        int lc = (int)fm_slen(g_ctx_items[i].label);
        int iw = (lc > 0 ? lc : 1) * 8 + 28;
        if (iw > w) w = iw;
        h += (g_ctx_items[i].flags & MW_ITEM_SEPARATOR) ? 8 : 22;
    }
    if (x + w > g_win_w - 2) x = g_win_w - w - 2;
    if (y + h > g_win_h - 2) y = g_win_h - h - 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    mw_set_items(ctx, g_ctx_items, g_ctx_count, 10);
    ctx->selected = 0;
    for (i = 0; i < g_ctx_count; i++) {
        if (!(g_ctx_items[i].flags &
              (MW_ITEM_SEPARATOR | MW_ITEM_DISABLED))) {
            ctx->selected = i;
            break;
        }
    }
    ctx->rect.x = x;
    ctx->rect.y = y;
    ctx->rect.w = w;
    ctx->rect.h = h;
    mw_set_visible(ctx, 1);
    g_ctx_open = 1;
    mw_set_focus(&g_ctx, FM_ID_CTX);
    g_need_redraw = 1;
}

static void fm_copy_path(void)
{
    if (g_ctx_target >= 0 && g_ctx_target < g_count)
        fm_copy(g_path_clip, sizeof(g_path_clip), g_items[g_ctx_target].locator);
    else
        fm_copy(g_path_clip, sizeof(g_path_clip),
                g_locator[0] ? g_locator : "My Computer");
}

static void fm_show_properties(void)
{
    char info[FM_DLG_INFO_MAX];
    char sz[32];
    unsigned pos = 0u;
    const char *icon = "/system/resources/icons/GenericDocument.png";
    if (g_ctx_target >= 0 && g_ctx_target < g_count) {
        fm_item_t *it = &g_items[g_ctx_target];
        info[0] = '\0';
        fm_append(info, sizeof(info), &pos, "Type: ");
        fm_append(info, sizeof(info), &pos,
                  it->type_desc[0] ? it->type_desc : "File");
        fm_append(info, sizeof(info), &pos, "\n");
        if (!it->is_dir) {
            fm_format_size((uint64_t)it->size, sz, sizeof(sz));
            fm_append(info, sizeof(info), &pos, "Size: ");
            fm_append(info, sizeof(info), &pos, sz);
        } else {
            fm_append(info, sizeof(info), &pos, "Size: <DIR>");
        }
        fm_append(info, sizeof(info), &pos, "\nLocation: ");
        fm_append(info, sizeof(info), &pos, it->locator);
        if (it->icon[0] && it->icon[0] == '/') icon = it->icon;
        fm_dlg_open(3, icon, "Properties",
                    it->display[0] ? it->display : it->name, info);
    } else {
        info[0] = '\0';
        fm_append(info, sizeof(info), &pos, "Type: Folder\nLocation: ");
        fm_append(info, sizeof(info), &pos,
                  g_locator[0] ? g_locator : "My Computer");
        if (g_banner_icon[0] && g_banner_icon[0] == '/')
            icon = g_banner_icon;
        fm_dlg_open(3, icon, "Properties",
                    g_display[0] ? g_display : "My Computer", info);
    }
}

static int fm_item_name_taken(const char *name)
{
    int i;
    for (i = 0; i < g_count; i++)
        if (fm_eq(g_items[i].name, name)) return 1;
    return 0;
}

static void fm_new_folder(void)
{
    char name[48];
    char path[FM_PATH_MAX];
    unsigned n;
    if (g_computer || !g_locator[0]) return;
    for (n = 1u; n < 100u; n++) {
        unsigned pos = 0u;
        name[0] = '\0';
        fm_append(name, sizeof(name), &pos, "New Folder");
        if (n > 1u) {
            fm_append(name, sizeof(name), &pos, " ");
            fm_append_uint(name, sizeof(name), &pos, n);
        }
        if (!fm_item_name_taken(name)) break;
    }
    fm_join_locator(g_locator, name, path, sizeof(path));
    if (delta_create_directory(path, 0755u) < 0) {
        fm_show_message(1, "New Folder", "Cannot create folder",
                        name);
        return;
    }
    fm_refresh();
}

static void fm_trim_trailing_slashes(char *path)
{
    unsigned n;
    if (!path) return;
    n = fm_slen(path);
    while (n > 1u && path[n - 1u] == '/') path[--n] = '\0';
}

static int fm_path_child(const char *base, const char *name,
                         char *out, unsigned cap)
{
    unsigned blen, nlen, pos = 0u;
    int slash;
    if (!base || !name || !out || !cap) return 0;
    blen = fm_slen(base);
    nlen = fm_slen(name);
    slash = (blen > 0u && base[blen - 1u] != '/' && base[blen - 1u] != ':');
    if (blen + (slash ? 1u : 0u) + nlen + 1u > cap) return 0;
    out[0] = '\0';
    fm_append(out, cap, &pos, base);
    if (slash || (blen > 0u && base[blen - 1u] == ':'))
        fm_append(out, cap, &pos, "/");
    fm_append(out, cap, &pos, name);
    return out[0] != '\0';
}

static void fm_base_name_of(const char *path, char *out, unsigned cap)
{
    char tmp[FM_PATH_MAX];
    unsigned n, i, start = 0u;
    if (!out || !cap) return;
    out[0] = '\0';
    if (!path) return;
    fm_copy(tmp, sizeof(tmp), path);
    n = fm_slen(tmp);
    while (n > 1u && tmp[n - 1u] == '/') tmp[--n] = '\0';
    for (i = 0u; tmp[i]; i++)
        if (tmp[i] == '/' || tmp[i] == ':') start = i + 1u;
    fm_copy(out, cap, tmp + start);
}

static int fm_make_unique_path(const char *dir, const char *name,
                               char *out, unsigned cap)
{
    char cand[FM_PATH_MAX];
    char stem[128];
    char ext[32];
    char variant[192];
    unsigned nlen, dot, i, k, size = 0u;
    int is_dir = 0;
    if (!fm_path_child(dir, name, cand, sizeof(cand))) return 0;
    if (!fs_stat(cand, &size, &is_dir)) {
        fm_copy(out, cap, cand);
        return 1;
    }
    nlen = fm_slen(name);
    dot = nlen;
    for (i = nlen; i > 0u; i--) {
        if (name[i - 1u] == '.') { dot = i - 1u; break; }
    }
    if (dot == 0u || nlen - dot >= sizeof(ext)) dot = nlen;
    if (dot >= sizeof(stem)) return 0;
    stem[0] = '\0';
    for (i = 0u; i < dot; i++) stem[i] = name[i];
    stem[dot] = '\0';
    ext[0] = '\0';
    fm_copy(ext, sizeof(ext), name + dot);
    for (k = 2u; k < 1000u; k++) {
        unsigned pos = 0u;
        variant[0] = '\0';
        fm_append(variant, sizeof(variant), &pos, stem);
        fm_append(variant, sizeof(variant), &pos, " (");
        fm_append_uint(variant, sizeof(variant), &pos, k);
        fm_append(variant, sizeof(variant), &pos, ")");
        fm_append(variant, sizeof(variant), &pos, ext);
        if (!fm_path_child(dir, variant, cand, sizeof(cand))) return 0;
        if (!fs_stat(cand, &size, &is_dir)) {
            fm_copy(out, cap, cand);
            return 1;
        }
    }
    return 0;
}

static int fm_path_is_under(const char *path, const char *dir)
{
    unsigned n, i;
    if (!path || !dir) return 0;
    n = fm_slen(dir);
    if (n == 0u) return 0;
    for (i = 0u; i < n; i++)
        if (path[i] != dir[i]) return 0;
    return path[n] == '\0' || path[n] == '/';
}

static int fm_copy_file(const char *src, const char *dst)
{
    unsigned size = 0u, got = 0u;
    int is_dir = 0;
    char dummy = 0;
    char *buf;
    int ok;
    if (!fs_stat(src, &size, &is_dir) || is_dir) return 0;
    if (size == 0u) return fs_file_write(dst, &dummy, 0u) != 0;
    if (size > 4u * 1024u * 1024u) return 0;
    buf = (char *)delta_alloc(size);
    if (!buf) return 0;
    ok = fs_file_read(src, buf, size, &got) != 0 && got == size &&
         fs_file_write(dst, buf, size) != 0;
    delta_free(buf);
    return ok;
}

static int fm_copy_tree(const char *src, const char *dst, int depth)
{
    struct sys_dirent *ents;
    unsigned size = 0u;
    int is_dir = 0, n, i, ok = 1;
    if (!src || !dst || depth > 16) return 0;
    if (!fs_stat(src, &size, &is_dir)) return 0;
    if (!is_dir) return fm_copy_file(src, dst);
    if (!fs_mkdir(dst)) return 0;
    ents = (struct sys_dirent *)delta_alloc(sizeof(*ents) * FM_MAX_ENTRIES);
    if (!ents) return 0;
    n = delta_read_dir(src, ents, FM_MAX_ENTRIES);
    if (n < 0) { delta_free(ents); return 0; }
    for (i = 0; i < n && ok; i++) {
        char sp[FM_PATH_MAX], dp[FM_PATH_MAX];
        if (fm_eq(ents[i].name, ".") || fm_eq(ents[i].name, ".."))
            continue;
        if (!fm_path_child(src, ents[i].name, sp, sizeof(sp)) ||
            !fm_path_child(dst, ents[i].name, dp, sizeof(dp))) {
            ok = 0;
            break;
        }
        ok = fm_copy_tree(sp, dp, depth + 1);
    }
    delta_free(ents);
    return ok;
}

static int fm_remove_tree(const char *path, int depth)
{
    struct sys_dirent *ents;
    unsigned size = 0u;
    int is_dir = 0, n, i, ok = 1;
    if (!path || depth > 16) return 0;
    if (!fs_stat(path, &size, &is_dir)) return 0;
    if (is_dir) {
        ents = (struct sys_dirent *)delta_alloc(sizeof(*ents) * FM_MAX_ENTRIES);
        if (!ents) return 0;
        n = delta_read_dir(path, ents, FM_MAX_ENTRIES);
        if (n < 0) { delta_free(ents); return 0; }
        for (i = 0; i < n && ok; i++) {
            char child[FM_PATH_MAX];
            if (fm_eq(ents[i].name, ".") || fm_eq(ents[i].name, ".."))
                continue;
            if (!fm_path_child(path, ents[i].name, child, sizeof(child))) {
                ok = 0;
                break;
            }
            ok = fm_remove_tree(child, depth + 1);
        }
        delta_free(ents);
        if (!ok) return 0;
    }
    return fs_unlink(path) != 0;
}

static void fm_clip_selected(int cut)
{
    if (g_computer || g_selected < 0 || g_selected >= g_count) return;
    if (g_items[g_selected].kind != 0 && g_items[g_selected].kind != 1)
        return;
    fm_copy(g_clip_path, sizeof(g_clip_path), g_items[g_selected].locator);
    fm_trim_trailing_slashes(g_clip_path);
    g_clip_mode = cut ? 2 : 1;
}

static void fm_delete_selected(void)
{
    char path[FM_PATH_MAX];
    if (g_computer || g_selected < 0 || g_selected >= g_count) return;
    if (g_items[g_selected].kind != 0 && g_items[g_selected].kind != 1)
        return;
    fm_copy(path, sizeof(path), g_items[g_selected].locator);
    fm_trim_trailing_slashes(path);
    if (!fm_remove_tree(path, 0))
        fm_show_message(1, "Delete", "Cannot delete item", path);
    fm_refresh();
}

static void fm_paste_clip(void)
{
    char src[FM_PATH_MAX];
    char name[128];
    char cand[FM_PATH_MAX];
    char dst[FM_PATH_MAX];
    unsigned size = 0u;
    int is_dir = 0, ok = 0;

    if (!g_clip_mode || g_computer || !g_locator[0] || !g_clip_path[0])
        return;
    fm_copy(src, sizeof(src), g_clip_path);
    fm_trim_trailing_slashes(src);
    fm_base_name_of(src, name, sizeof(name));
    if (!name[0]) return;
    if (!fs_stat(src, &size, &is_dir)) {
        g_clip_mode = 0;
        return;
    }
    if (is_dir && fm_path_is_under(g_locator, src)) {
        fm_show_message(1, "Paste", "Cannot copy or move a folder into itself",
                        name);
        return;
    }
    if (!fm_path_child(g_locator, name, cand, sizeof(cand))) {
        fm_show_message(1, "Paste", "Path is too long", name);
        return;
    }
    if (fm_eq(cand, src)) {
        if (g_clip_mode == 2) g_clip_mode = 0;
        return;
    }
    if (g_clip_mode == 2) {
        if (fs_stat(cand, &size, &is_dir)) {
            if (!fm_make_unique_path(g_locator, name, dst, sizeof(dst))) {
                fm_show_message(1, "Move", "Cannot paste item", name);
                return;
            }
        } else {
            fm_copy(dst, sizeof(dst), cand);
        }
        if (fs_rename(src, dst)) {
            ok = 1;
        } else if (fm_copy_tree(src, dst, 0)) {
            if (fm_remove_tree(src, 0)) {
                ok = 1;
            } else {
                fm_show_message(1, "Move",
                                "Copied, but cannot remove the source",
                                "The source volume may be read-only.");
                g_clip_mode = 0;
                fm_refresh();
                return;
            }
        }
    } else {
        if (!fm_make_unique_path(g_locator, name, dst, sizeof(dst))) {
            fm_show_message(1, "Copy", "Cannot paste item", name);
            return;
        }
        ok = fm_copy_tree(src, dst, 0);
    }
    if (!ok)
        fm_show_message(1, g_clip_mode == 2 ? "Move" : "Copy",
                        "Cannot paste item",
                        "Destination may be read-only, full, or path too long.");
    else if (g_clip_mode == 2)
        g_clip_mode = 0;
    fm_refresh();
}

static void fm_menu_action(int action)
{
    switch (action) {
    case MA_OPEN:
        fm_open_item(g_selected);
        break;
    case MA_REFRESH:
        fm_refresh();
        break;
    case MA_CLOSE:
        g_running = 0;
        break;
    case MA_BACK:
        fm_go_back();
        break;
    case MA_FORWARD:
        fm_go_forward();
        break;
    case MA_UP:
        fm_go_up();
        break;
    case MA_MYCOMPUTER:
        fm_navigate("", 1);
        break;
    case MA_ABOUT:
        fm_show_message(0, "About File Manager", "DeltaOS File Manager",
                        "Classic Windows 98 style Explorer.");
        break;
    case MA_VIEW_ICONS:
        g_need_redraw = 1;
        break;
    case MA_FAVORITE:
        fm_show_message(0, "Favorites", "Favorites",
                        "This folder is not available.");
        break;
    case MA_CUT:
        fm_clip_selected(1);
        break;
    case MA_COPY:
        fm_clip_selected(0);
        break;
    case MA_PASTE:
        fm_paste_clip();
        break;
    case MA_DELETE:
        fm_delete_selected();
        break;
    case MA_UNDO:
        fm_show_message(0, "Undo", "Undo is not available",
                        "Copy, move and delete operations cannot be undone.");
        break;
    case MA_COPY_PATH:
        fm_copy_path();
        break;
    case MA_PROPERTIES:
        fm_show_properties();
        break;
    case MA_NEW_FOLDER:
        fm_new_folder();
        break;
    case MA_EJECT:
        fm_eject_selected();
        break;
    default:
        break;
    }
}

/* --- виджеты и отрисовка ------------------------------------------------- */

static void fm_geometry(int *menu_h, int *toolbar_y, int *toolbar_h,
                        int *addr_y, int *addr_h, int *status_y,
                        int *main_x, int *main_y, int *main_w, int *main_h)
{
    int sy;
    *menu_h = FM_MENU_H;
    *toolbar_y = FM_MENU_H;
    *toolbar_h = FM_TOOLBAR_H;
    *addr_y = *toolbar_y + *toolbar_h + 1;
    *addr_h = FM_ADDR_H;
    sy = g_win_h - FM_STATUS_H;
    *status_y = sy;
    *main_x = 4;
    *main_y = *addr_y + *addr_h + 4;
    *main_w = g_win_w - 8;
    *main_h = sy - *main_y - 4;
    if (*main_w < 120) *main_w = 120;
    if (*main_h < 80) *main_h = 80;
}

static void fm_set_grid_focus(int selected)
{
    int i;
    for (i = 0; i < FM_MAX_VISIBLE; i++) {
        mw_widget_t *w = mw_find(&g_ctx, FM_ID_GRID + i);
        int idx = g_scroll + i;
        if (!w) continue;
        w->focused = (idx == selected) ? 1 : 0;
    }
}

static void fm_add_tool_button(int id, int x, int y, int w, int h,
                               const char *icon, const char *label,
                               int enabled)
{
    mw_widget_t *wv = mw_add(&g_ctx, MW_ICONTEXTBUTTON, id, x, y, w, h);
    if (!wv) return;
    wv->style = MW_BUTTON_TOOLBAR;
    mw_set_image(wv, icon);
    mw_set_text(wv, label);
    if (!enabled) mw_set_enabled(wv, 0);
}

static void fm_build_widgets(void)
{
    int menu_h, toolbar_y, toolbar_h, addr_y, addr_h, status_y;
    int main_x, main_y, main_w, main_h;
    int x, i;
    int gw, gh, gx, gy;
    int cell_w, cell_h, max_scroll;
    mw_widget_t *wv;
    char status0[48], status1[48], status2[128];
    unsigned pos;

    mw_ctx_free_images(&g_ctx);
    mw_ctx_init(&g_ctx, &g_theme);
    mw_ctx_set_metrics(&g_ctx, 8, 16);
    fm_geometry(&menu_h, &toolbar_y, &toolbar_h, &addr_y, &addr_h,
                &status_y, &main_x, &main_y, &main_w, &main_h);

    /* Строка меню. */
    wv = mw_add(&g_ctx, MW_MENUBAR, FM_ID_MENUBAR, 0, 0, g_win_w, menu_h);
    if (wv) {
        mw_set_items(wv, g_mb_items, 6, 6);
        mw_set_image(wv, "/system/resources/icons/Logo_32x32_4.png");
        wv->selected = -1;
    }

    /* Панель инструментов. */
    x = 8;
    fm_add_tool_button(FM_ID_BACK, x, toolbar_y + 2, 48, toolbar_h - 4,
                       "/system/resources/icons/Back.png", "Back",
                       g_back_count > 0);
    x += 48 + 2;
    fm_add_tool_button(FM_ID_FORWARD, x, toolbar_y + 2, 64, toolbar_h - 4,
                       "/system/resources/icons/Forward.png", "Forward",
                       g_fwd_count > 0);
    x += 64 + 2;
    fm_add_tool_button(FM_ID_UP, x, toolbar_y + 2, 44, toolbar_h - 4,
                       "/system/resources/icons/Up.png", "Up", !g_computer);
    x += 44 + 4;
    wv = mw_add(&g_ctx, MW_STATIC, FM_ID_SEP1, x, toolbar_y + 4, 8,
                toolbar_h - 8);
    if (wv) wv->style = MW_STATIC_SEP;
    x += 10;
    fm_add_tool_button(FM_ID_CUT, x, toolbar_y + 2, 44, toolbar_h - 4,
                       "/system/resources/icons/Cut.png", "Cut", 1);
    x += 44 + 2;
    fm_add_tool_button(FM_ID_COPY, x, toolbar_y + 2, 46, toolbar_h - 4,
                       "/system/resources/icons/Copy.png", "Copy", 1);
    x += 46 + 2;
    fm_add_tool_button(FM_ID_PASTE, x, toolbar_y + 2, 46, toolbar_h - 4,
                       "/system/resources/icons/Paste.png", "Paste", 1);
    x += 46 + 4;
    wv = mw_add(&g_ctx, MW_STATIC, FM_ID_SEP2, x, toolbar_y + 4, 8,
                toolbar_h - 8);
    if (wv) wv->style = MW_STATIC_SEP;
    x += 10;
    fm_add_tool_button(FM_ID_UNDO, x, toolbar_y + 2, 46, toolbar_h - 4,
                       "/system/resources/icons/Undo.png", "Undo", 1);
    x += 46 + 4;
    wv = mw_add(&g_ctx, MW_STATIC, FM_ID_SEP3, x, toolbar_y + 4, 8,
                toolbar_h - 8);
    if (wv) wv->style = MW_STATIC_SEP;
    x += 10;
    fm_add_tool_button(FM_ID_DELETE, x, toolbar_y + 2, 54, toolbar_h - 4,
                       "/system/resources/icons/Delete.png", "Delete", 1);
    x += 54 + 4;
    fm_add_tool_button(FM_ID_EJECT, x, toolbar_y + 2, 64, toolbar_h - 4,
                       "/system/resources/icons/CD-ROM.png",
                       fm_eject_label() ? "Eject" : "Unmount",
                       fm_eject_target_drive() >= 0);

    /* Адресная строка. */
    wv = mw_add(&g_ctx, MW_STATIC, FM_ID_ADDR, 6, addr_y, 64, addr_h);
    if (wv) mw_set_text(wv, "Address");
    wv = mw_add(&g_ctx, MW_COMBOBOX, FM_ID_ADDR + 1, 70, addr_y,
                g_win_w - 78, addr_h);
    if (wv) {
        g_addr_items[0].label[0] = '\0';
        mw_item_init(&g_addr_items[0], "My Computer", "", 0);
        for (i = 0; i < g_vol_count && i + 1 < FM_MAX_VOLUMES + 1; i++)
            mw_item_init(&g_addr_items[i + 1], g_vols[i].grid_label, "", 0);
        mw_set_items(wv, g_addr_items, g_vol_count + 1, FM_MAX_VOLUMES + 1);
        wv->style = MW_COMBO_ADDRESS;
        mw_set_readonly(wv, 0);
        mw_set_image(wv, g_banner_icon[0] ? g_banner_icon :
                         "/system/resources/icons/MyComputer.png");
        mw_set_text(wv, g_display);
        wv->selected = g_computer ? 0 : (g_vol_cur >= 0 ? g_vol_cur + 1 : 0);
        wv->cursor = wv->text_len;
    }

    /* Левая панель с информацией о текущей директории — всегда видна. */
    {
        int panel_w = FM_PANEL_W;
        char info[MW_TEXT_MAX];
        unsigned ipos = 0u;
        if (panel_w > main_w / 2) panel_w = main_w / 2;
        if (panel_w < 120) panel_w = 120;
        info[0] = '\0';
        if (g_computer) {
            fm_append_uint(info, sizeof(info), &ipos, (unsigned)g_count);
            fm_append(info, sizeof(info), &ipos, " object(s)\n");
            fm_append_uint(info, sizeof(info), &ipos, (unsigned)g_vol_count);
            fm_append(info, sizeof(info), &ipos, " volume(s)");
        } else {
            fm_append(info, sizeof(info), &ipos, "Location:\n");
            fm_append(info, sizeof(info), &ipos, g_display);
            fm_append(info, sizeof(info), &ipos, "\n");
            fm_append_uint(info, sizeof(info), &ipos, (unsigned)g_count);
            fm_append(info, sizeof(info), &ipos, " object(s)");
            if (g_vol_cur >= 0 && g_vols[g_vol_cur].free_bytes > 0) {
                char sz[32];
                fm_format_size(g_vols[g_vol_cur].free_bytes, sz, sizeof(sz));
                fm_append(info, sizeof(info), &ipos, "\nFree: ");
                fm_append(info, sizeof(info), &ipos, sz);
            }
        }
        wv = mw_add(&g_ctx, MW_STATIC, FM_ID_BANNER, main_x + 1,
                    main_y + 1, panel_w, main_h - 2);
        if (wv) {
            wv->style = MW_STATIC_EXPLORER;
            mw_set_image(wv, g_banner_icon[0] ? g_banner_icon :
                             "/system/resources/icons/FolderClosed.png");
            mw_set_text(wv, g_banner_title[0] ? g_banner_title : g_display);
            mw_set_subtext(wv, info);
        }
        gx = main_x + panel_w + 8;
        gw = main_w - panel_w - 8 - 20;
    }
    gy = main_y + 12;
    gh = main_h - 20;
    if (gw < FM_CELL_MIN_W) gw = FM_CELL_MIN_W;
    {
        int cols = gw / FM_CELL_MIN_W;
        int rows;
        if (cols < 1) cols = 1;
        if (cols > FM_MAX_VISIBLE) cols = FM_MAX_VISIBLE;
        g_grid_cols = cols;
        rows = gh / 96;
        if (rows < 1) rows = 1;
        if (rows > FM_MAX_VISIBLE / cols)
            rows = FM_MAX_VISIBLE / cols;
        if (rows < 1) rows = 1;
        g_grid_rows = rows;
        cell_h = gh / rows;
        if (cell_h < 88) cell_h = 88;
        if (cell_h > 128) cell_h = 128;
        max_scroll = g_count > g_grid_rows * g_grid_cols ?
                     g_count - g_grid_rows * g_grid_cols : 0;
        if (max_scroll == 0) {
            /* Полоса прокрутки не нужна — возвращаем её ширину сетке. */
            gw += 20;
            cols = gw / FM_CELL_MIN_W;
            if (cols < 1) cols = 1;
            if (cols > FM_MAX_VISIBLE) cols = FM_MAX_VISIBLE;
            g_grid_cols = cols;
            if (g_grid_rows * cols > FM_MAX_VISIBLE) {
                g_grid_rows = FM_MAX_VISIBLE / cols;
                if (g_grid_rows < 1) g_grid_rows = 1;
            }
            cell_h = gh / g_grid_rows;
            if (cell_h < 88) cell_h = 88;
            if (cell_h > 128) cell_h = 128;
            max_scroll = g_count > g_grid_rows * g_grid_cols ?
                         g_count - g_grid_rows * g_grid_cols : 0;
        }
    }
    if (g_scroll > max_scroll) g_scroll = max_scroll;
    if (g_scroll < 0) g_scroll = 0;
    g_grid_x = gx;
    g_grid_y = gy;
    g_grid_w = gw;
    g_grid_h = gh;
    cell_w = gw / g_grid_cols;
    if (cell_w < FM_CELL_MIN_W) cell_w = FM_CELL_MIN_W;
    if (cell_w > 128) cell_w = 128;
    for (i = 0; i < FM_MAX_VISIBLE; i++) {
        int idx = g_scroll + i;
        int col = i % g_grid_cols;
        int row = i / g_grid_cols;
        if (row >= g_grid_rows || idx >= g_count) break;
        wv = mw_add(&g_ctx, MW_ICONTEXTBUTTON, FM_ID_GRID + i,
                    gx + col * cell_w, gy + row * cell_h,
                    cell_w - 4, cell_h - 4);
        if (wv) {
            wv->style = MW_BUTTON_GRID;
            mw_set_image(wv, g_items[idx].icon);
            mw_set_text(wv, g_items[idx].display);
            if (idx == g_selected) wv->focused = 1;
        }
    }
    if (g_count == 0) {
        wv = mw_add(&g_ctx, MW_STATIC, FM_ID_GRID - 1, gx + 24,
                    gy + 24, gw - 48, 26);
        if (wv) mw_set_text(wv, "This folder is empty.");
    }
    /* Скроллбар показываем только когда содержимое не помещается. */
    if (max_scroll > 0) {
        wv = mw_add(&g_ctx, MW_SCROLLBAR, FM_ID_SCROLL,
                    main_x + main_w - 20, main_y + 2, 16, main_h - 4);
        if (wv) {
            wv->vertical = 1;
            wv->page = g_grid_rows * g_grid_cols;
            mw_set_range(wv, 0, max_scroll, g_scroll);
        }
    }

    /* Строка состояния. */
    pos = 0u;
    status0[0] = '\0';
    fm_append_uint(status0, sizeof(status0), &pos, (unsigned)g_count);
    fm_append(status0, sizeof(status0), &pos, " object(s)");
    status1[0] = '\0';
    status2[0] = '\0';
    if (!g_computer && g_vol_cur >= 0) {
        uint64_t sz = g_vols[g_vol_cur].free_bytes > 0 ?
                      g_vols[g_vol_cur].free_bytes :
                      g_vols[g_vol_cur].size_bytes;
        fm_format_size(sz, status1, sizeof(status1));
    } else if (g_computer) {
        fm_copy(status2, sizeof(status2), "My Computer");
    }
    if (!status2[0]) fm_copy(status2, sizeof(status2), g_display);
    mw_item_init(&g_status_items[0], status0, "", 0);
    mw_item_init(&g_status_items[1], status1, "", 0);
    mw_item_init(&g_status_items[2], status2, "", 0);
    wv = mw_add(&g_ctx, MW_STATUSBAR, FM_ID_STATUS, 0, status_y,
                g_win_w, FM_STATUS_H);
    if (wv) {
        mw_set_items(wv, g_status_items, 3, 3);
        mw_set_image(wv, "/system/resources/icons/MyComputer.png");
        wv->part_w[0] = g_win_w * 43 / 100;
        wv->part_w[1] = g_win_w * 16 / 100;
        wv->part_w[2] = 0;
    }

    /* Popup-меню (поверх содержимого). */
    wv = mw_add(&g_ctx, MW_MENU, FM_ID_POPUP, 2, menu_h, 140, 100);
    if (wv) mw_set_visible(wv, 0);
    g_menu_open = 0;

    /* Контекстное меню по правой кнопке мыши. */
    wv = mw_add(&g_ctx, MW_MENU, FM_ID_CTX, 0, 0, 140, 100);
    if (wv) mw_set_visible(wv, 0);
    g_ctx_open = 0;
    g_ctx_target = -1;

    g_need_rebuild = 0;
    g_need_redraw = 1;
}

static int fm_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    int resized;
    if (!g_win || !g_dgl) return -1;
    s = meteorit_window_surface(g_win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0) return -1;
    if (g_cv.pixels == s->pixels && g_cv.width == s->width &&
        g_cv.height == s->height && g_cv.pitch == s->pitch &&
        g_cv.format == s->format)
        return 0;
    resized = (g_win_w != s->width || g_win_h != s->height);
    ds.pixels = s->pixels;
    ds.width = s->width;
    ds.height = s->height;
    ds.pitch = s->pitch;
    ds.format = s->format;
    (void)dglAttachSurface(g_dgl, &ds, 0);
    dglMakeCurrent(g_dgl);
    mg_canvas_set_context(&g_cv, g_dgl, g_font, s->pixels, s->width,
                          s->height, s->pitch, s->format);
    g_win_w = s->width;
    g_win_h = s->height;
    mg_prepare_2d(g_dgl, s->width, s->height);
    if (resized) fm_build_widgets();
    return 0;
}

static void fm_draw(void)
{
    int menu_h, toolbar_y, toolbar_h, addr_y, addr_h, status_y;
    int main_x, main_y, main_w, main_h;
    if (fm_sync_surface() != 0) return;
    dglMakeCurrent(g_dgl);
    mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, g_theme.window_bg);
    fm_geometry(&menu_h, &toolbar_y, &toolbar_h, &addr_y, &addr_h,
                &status_y, &main_x, &main_y, &main_w, &main_h);
    mg_fill_rect(&g_cv, 0, toolbar_y, g_win_w, 1, g_theme.window_light);
    mg_fill_rect(&g_cv, 0, toolbar_y + toolbar_h - 1, g_win_w, 1,
                 g_theme.window_shadow);
    mg_fill_rect(&g_cv, 0, addr_y + addr_h + 1, g_win_w, 2,
                 g_theme.window_shadow);
    mg_fill_rect(&g_cv, 0, addr_y + addr_h + 3, g_win_w, 1,
                 g_theme.window_light);
    mg_fill_rect(&g_cv, main_x, main_y, main_w, main_h, 0xFFFFFFFFu);
    mg_fill_rect(&g_cv, main_x, main_y, main_w, 1, g_theme.window_shadow);
    mg_fill_rect(&g_cv, main_x, main_y, 1, main_h, g_theme.window_shadow);
    mg_fill_rect(&g_cv, main_x, main_y + main_h - 1, main_w, 1,
                 g_theme.window_light);
    mg_fill_rect(&g_cv, main_x + main_w - 1, main_y, 1, main_h,
                 g_theme.window_light);
    mw_ctx_draw(&g_ctx, &g_cv);
    (void)meteorit_window_present(g_win, g_frame++);
}

/* --- события ------------------------------------------------------------- */

static mw_widget_t *fm_widget_event(const MeteoritEvent *ev)
{
    mw_input_t in;
    unsigned i;
    if (!ev) return 0;
    for (i = 0u; i < sizeof(in); i++) ((char *)&in)[i] = 0;
    if (ev->type == METEORIT_EVENT_MOUSE_MOVE) {
        in.type = MW_EV_MOVE;
        in.x = ev->x;
        in.y = ev->y;
    } else if (ev->type == METEORIT_EVENT_MOUSE_BUTTON) {
        /* ПКМ (button == 2) обрабатывается контекстным меню приложения,
         * а не виджетами: иначе он имитировал бы обычный клик. */
        if (ev->button == 2) return 0;
        in.type = ev->pressed ? MW_EV_DOWN : MW_EV_UP;
        in.x = ev->x;
        in.y = ev->y;
        in.button = ev->button;
    } else if (ev->type == METEORIT_EVENT_KEY) {
        if (!ev->pressed) return 0;
        in.type = MW_EV_KEY;
        in.key = ev->key;
        in.mods = ev->mods;
    } else if (ev->type == METEORIT_EVENT_TEXT) {
        in.type = MW_EV_TEXT;
        in.codepoint = ev->codepoint ? ev->codepoint :
                       (uint32_t)(unsigned char)ev->text[0];
        in.mods = ev->mods;
    } else {
        return 0;
    }
    return mw_ctx_event(&g_ctx, &in);
}

static void fm_move_selection(int delta)
{
    int vis = g_grid_rows * g_grid_cols;
    if (g_count <= 0) return;
    if (g_selected < 0) g_selected = 0;
    g_selected += delta;
    if (g_selected < 0) g_selected = 0;
    if (g_selected >= g_count) g_selected = g_count - 1;
    if (g_selected < g_scroll) g_scroll = g_selected;
    if (g_selected >= g_scroll + vis) g_scroll = g_selected - vis + 1;
    {
        int max = g_count > vis ? g_count - vis : 0;
        if (g_scroll > max) g_scroll = max;
        if (g_scroll < 0) g_scroll = 0;
    }
    g_need_rebuild = 1;
    g_need_redraw = 1;
}

static void fm_handle_toolbar(int id)
{
    switch (id) {
    case FM_ID_BACK: fm_go_back(); break;
    case FM_ID_FORWARD: fm_go_forward(); break;
    case FM_ID_UP: fm_go_up(); break;
    case FM_ID_CUT: fm_menu_action(MA_CUT); break;
    case FM_ID_COPY: fm_menu_action(MA_COPY); break;
    case FM_ID_PASTE: fm_menu_action(MA_PASTE); break;
    case FM_ID_UNDO: fm_menu_action(MA_UNDO); break;
    case FM_ID_DELETE: fm_menu_action(MA_DELETE); break;
    case FM_ID_EJECT: fm_eject_selected(); break;
    default: break;
    }
}

static void fm_handle_widget_click(mw_widget_t *w, int *rebuild)
{
    if (!w) return;
    if (w->id == FM_ID_MENUBAR) {
        int idx = w->selected;
        if (idx >= 0 && idx < 6) {
            if (g_menu_open == idx + 1) fm_close_menu();
            else fm_open_menu(idx);
        }
        return;
    }
    if (w->id == FM_ID_POPUP && (w->changed & MW_CH_CLICK)) {
        int action = MA_NONE;
        if (w->items && w->selected >= 0 && w->selected < w->count)
            action = w->items[w->selected].level;
        fm_close_menu();
        if (action) fm_menu_action(action);
        return;
    }
    if (w->id == FM_ID_CTX && (w->changed & MW_CH_CLICK)) {
        int action = MA_NONE;
        if (w->items && w->selected >= 0 && w->selected < w->count)
            action = w->items[w->selected].level;
        fm_close_ctx();
        if (action) fm_menu_action(action);
        return;
    }
    if (w->id == FM_ID_BACK || w->id == FM_ID_FORWARD ||
        w->id == FM_ID_UP || w->id == FM_ID_CUT ||
        w->id == FM_ID_COPY || w->id == FM_ID_PASTE ||
        w->id == FM_ID_UNDO || w->id == FM_ID_DELETE ||
        w->id == FM_ID_EJECT) {
        fm_handle_toolbar(w->id);
        return;
    }
    if (w->id >= FM_ID_GRID && w->id < FM_ID_GRID + FM_MAX_VISIBLE) {
        int idx = g_scroll + (w->id - FM_ID_GRID);
        unsigned now = delta_uptime_ms();
        if (idx < 0 || idx >= g_count) return;
        if (g_last_click == idx && now - g_last_click_ms <= 700u) {
            g_last_click = -1;
            fm_open_item(idx);
        } else {
            g_selected = idx;
            g_last_click = idx;
            g_last_click_ms = now;
            fm_set_grid_focus(g_selected);
            fm_update_eject_button();
            g_need_redraw = 1;
        }
        (void)rebuild;
        return;
    }
}

static void fm_addr_submit(void)
{
    mw_widget_t *w = mw_find(&g_ctx, FM_ID_ADDR + 1);
    char raw[MW_TEXT_MAX];
    char loc[FM_PATH_MAX];
    unsigned i, pos = 0u;
    int ok = 0;
    if (!w) return;
    fm_copy(raw, sizeof(raw), w->text);
    for (i = 0u; raw[i]; i++) {
        if (raw[i] == '\\') raw[i] = '/';
    }
    /* Убираем пробелы по краям. */
    {
        unsigned a = 0u, b = fm_slen(raw);
        while (raw[a] == ' ') a++;
        while (b > a && raw[b - 1u] == ' ') b--;
        if (a > 0u) {
            unsigned j = 0u;
            for (i = a; i < b; i++) raw[j++] = raw[i];
            raw[j] = '\0';
        } else {
            raw[b] = '\0';
        }
    }
    if (!raw[0] || fm_eq_ci(raw, "my computer") ||
        fm_eq_ci(raw, "my computer/")) {
        if (fm_navigate("", 1)) return;
    } else if (fm_contains(raw, ":")) {
        /* Локатор вида sda1:/path или sda1:\path. */
        pos = 0u;
        loc[0] = '\0';
        for (i = 0u; raw[i] && pos + 2u < sizeof(loc); i++) {
            loc[pos++] = raw[i];
            if (raw[i] == ':' && raw[i + 1u] != '/')
                loc[pos++] = '/';
        }
        loc[pos] = '\0';
        ok = fm_navigate(loc, 1);
    } else if (g_locator[0]) {
        /* Относительный путь от корня текущего тома, затем от текущей
         * директории. */
        const char *cur = g_locator;
        unsigned k = 0u;
        while (cur[k] && cur[k] != ':') k++;
        pos = 0u;
        loc[0] = '\0';
        if (cur[k] == ':') {
            for (i = 0u; i <= k && pos + 2u < sizeof(loc); i++)
                loc[pos++] = cur[i];
            loc[pos++] = '/';
            i = (raw[0] == '/') ? 1u : 0u;
            fm_append(loc, sizeof(loc), &pos, raw + i);
            loc[pos] = '\0';
            ok = fm_navigate(loc, 1);
        }
        if (!ok) {
            pos = 0u;
            loc[0] = '\0';
            fm_append(loc, sizeof(loc), &pos, g_locator);
            i = (raw[0] == '/') ? 1u : 0u;
            fm_append(loc, sizeof(loc), &pos, raw + i);
            ok = fm_navigate(loc, 1);
        }
    } else {
        /* Из «Мой компьютер»: имя тома без двоеточия. */
        pos = 0u;
        loc[0] = '\0';
        fm_append(loc, sizeof(loc), &pos, raw);
        if (pos + 2u < sizeof(loc)) {
            loc[pos++] = ':';
            loc[pos++] = '/';
            loc[pos] = '\0';
        }
        ok = fm_navigate(loc, 1);
    }
    if (!ok)
        fm_show_message(1, "Location", "Cannot open location",
                        raw[0] ? raw : "(empty)");
    g_need_rebuild = 1;
    g_need_redraw = 1;
}

static void fm_handle_key(int key)
{
    if (g_ctx_open) {
        if (key == MW_KEY_ESC) {
            fm_close_ctx();
            return;
        }
        {
            mw_input_t in;
            unsigned i;
            for (i = 0u; i < sizeof(in); i++) ((char *)&in)[i] = 0;
            in.type = MW_EV_KEY;
            in.key = key;
            {
                mw_widget_t *w = mw_ctx_event(&g_ctx, &in);
                if (w && (w->changed & MW_CH_CLICK)) {
                    int action = MA_NONE;
                    if (w->items && w->selected >= 0 &&
                        w->selected < w->count)
                        action = w->items[w->selected].level;
                    fm_close_ctx();
                    if (action) fm_menu_action(action);
                }
            }
        }
        return;
    }
    if (g_menu_open) {
        if (key == MW_KEY_ESC) {
            fm_close_menu();
            return;
        }
        if (key == MW_KEY_LEFT || key == MW_KEY_RIGHT) {
            int next = g_menu_open - 1 + (key == MW_KEY_LEFT ? -1 : 1);
            if (next < 0) next = 5;
            if (next > 5) next = 0;
            fm_open_menu(next);
            return;
        }
        {
            mw_input_t in;
            unsigned i;
            for (i = 0u; i < sizeof(in); i++) ((char *)&in)[i] = 0;
            in.type = MW_EV_KEY;
            in.key = key;
            {
                mw_widget_t *w = mw_ctx_event(&g_ctx, &in);
                if (w && (w->changed & MW_CH_CLICK)) {
                    int action = MA_NONE;
                    if (w->items && w->selected >= 0 &&
                        w->selected < w->count)
                        action = w->items[w->selected].level;
                    fm_close_menu();
                    if (action) fm_menu_action(action);
                }
            }
        }
        return;
    }
    switch (key) {
    case 28: /* Enter */
        fm_open_item(g_selected);
        break;
    case 14: /* Backspace */
        fm_go_up();
        break;
    case MW_KEY_UP:
        fm_move_selection(-g_grid_cols);
        break;
    case MW_KEY_DOWN:
        fm_move_selection(g_grid_cols);
        break;
    case MW_KEY_LEFT:
        fm_move_selection(-1);
        break;
    case MW_KEY_RIGHT:
        fm_move_selection(1);
        break;
    case MW_KEY_PAGEUP:
        fm_move_selection(-(g_grid_rows * g_grid_cols));
        break;
    case MW_KEY_PAGEDOWN:
        fm_move_selection(g_grid_rows * g_grid_cols);
        break;
    case MW_KEY_HOME:
        g_selected = 0;
        g_need_rebuild = 1;
        g_need_redraw = 1;
        break;
    case MW_KEY_END:
        g_selected = g_count > 0 ? g_count - 1 : -1;
        g_need_rebuild = 1;
        g_need_redraw = 1;
        break;
    case 59: /* F1 */
        fm_menu_action(MA_ABOUT);
        break;
    case 63: /* F5 */
        fm_refresh();
        break;
    default:
        break;
    }
}

static void fm_parse_args(void)
{
    char args[192];
    unsigned n, i = 0u;
    args[0] = '\0';
    n = delta_prog_args(args, (unsigned)sizeof(args) - 1u);
    if (n >= sizeof(args))
        n = (unsigned)sizeof(args) - 1u;
    args[n] = '\0';
    while (args[i]) {
        char tok[48];
        unsigned ti = 0u;
        while (args[i] == ' ' || args[i] == '\t')
            i++;
        if (!args[i])
            break;
        while (args[i] && args[i] != ' ' && args[i] != '\t' &&
               ti + 1u < sizeof(tok))
            tok[ti++] = args[i++];
        tok[ti] = '\0';
        if (fm_eq(tok, "--pick") || fm_starts_with(tok, "--pick="))
            g_pick_mode = 1;
    }
}

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    int redraw = 1;
    (void)drive;

    fm_parse_args();
    fm_init_menus();
    (void)delta_block_rescan();
    fm_scan_volumes();
    g_vol_hash = fm_vols_hash();
    g_computer = 1;
    g_locator[0] = '\0';
    fm_fill_computer_items();
    fm_update_display();

    if (meteorit_init(&g_dpy) != 0 || !g_dpy ||
        meteorit_get_display_info(g_dpy, &di) != 0 ||
        di.width == 0u || di.height == 0u || di.bpp != 32u) {
        delta_serial_print("METEORIT-FILES: FAIL no display\n");
        if (g_dpy) meteorit_shutdown(g_dpy);
        return 1;
    }
    g_disp_w = (int)di.width;
    g_disp_h = (int)di.height;
    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED;
    wd.width = FM_W;
    wd.height = FM_H;
    if (wd.width > di.width) wd.width = di.width;
    if (wd.height > di.height) wd.height = di.height;
    wd.x = ((int)di.width - (int)wd.width) / 2;
    wd.y = ((int)di.height - (int)wd.height) / 2;
    if (wd.x < 0) wd.x = 0;
    if (wd.y < 0) wd.y = 0;
    fm_copy(wd.title, sizeof(wd.title),
            g_pick_mode ? "Open File" : "My Computer");
    fm_copy(wd.icon, sizeof(wd.icon), "MyComputer.png");
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_MAX |
                 METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("METEORIT-FILES: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win,
                                    g_pick_mode ? "Open File" : "My Computer");
    (void)meteorit_window_set_icon(g_win, "MyComputer.png");
    {
        MeteoritSurface *s = meteorit_window_surface(g_win);
        dgl_surface_t ds;
        if (!s || !s->pixels || s->width <= 0 || s->height <= 0) {
            delta_serial_print("METEORIT-FILES: FAIL surface\n");
            meteorit_window_destroy(g_win);
            meteorit_shutdown(g_dpy);
            return 1;
        }
        memset(&ds, 0, sizeof(ds));
        ds.pixels = s->pixels;
        ds.width = s->width;
        ds.height = s->height;
        ds.pitch = s->pitch;
        ds.format = s->format;
        g_dgl = dglCreateContextSurface(&ds, 0, 0, 0);
        if (!g_dgl) {
            delta_serial_print("METEORIT-FILES: FAIL dgl\n");
            meteorit_window_destroy(g_win);
            meteorit_shutdown(g_dpy);
            return 1;
        }
        mg_prepare_2d(g_dgl, s->width, s->height);
        g_font = mg_font_create_default();
        if (!g_font) {
            delta_serial_print("METEORIT-FILES: FAIL font\n");
            dglDestroyContext(g_dgl);
            meteorit_window_destroy(g_win);
            meteorit_shutdown(g_dpy);
            return 1;
        }
        /* Кегль 13px даёт пропорции надписей как в эталоне (окно 552x391). */
        (void)dglFontLoadTrueType(g_font,
                                  "/system/resources/fonts/OpenSans-Regular.ttf",
                                  13);
        mg_theme_init_default(&g_theme);
        mg_canvas_init(&g_cv, g_dgl, g_font, s->pixels, s->width,
                       s->height, s->pitch, s->format);
        g_win_w = s->width;
        g_win_h = s->height;
    }
    fm_update_display();
    fm_build_widgets();
    delta_serial_print("METEORIT-FILES: READY\n");

    g_next_vol_scan_ms = delta_uptime_ms() + 700u;
    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        uint32_t now_ms = delta_uptime_ms();
        fm_reap_children();
        if ((int32_t)(now_ms - g_next_vol_scan_ms) >= 0) {
            g_next_vol_scan_ms = now_ms + 700u;
            (void)delta_block_rescan();
            fm_sync_volumes(0);
        }
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                g_running = 0;
                continue;
            }
            if (ev.type == METEORIT_EVENT_CONFIGURE) {
                unsigned nw = ev.width, nh = ev.height;
                if (nw < FM_MIN_W) nw = FM_MIN_W;
                if (nh < FM_MIN_H) nh = FM_MIN_H;
                if (ev.width > 0u && ev.height > 0u)
                    (void)meteorit_window_set_rect(g_win, ev.x, ev.y, nw, nh);
                if (fm_sync_surface() == 0) {
                    g_win_w = g_cv.width;
                    g_win_h = g_cv.height;
                    fm_build_widgets();
                    redraw = 1;
                }
                continue;
            }
            if (g_dlg.open && ev.type != METEORIT_EVENT_CLOSE &&
                ev.type != METEORIT_EVENT_CONFIGURE)
                continue;
            if (ev.type == METEORIT_EVENT_MOUSE_WHEEL) {
                if (!g_menu_open) {
                    int vis = g_grid_rows * g_grid_cols;
                    int max = g_count > vis ? g_count - vis : 0;
                    g_scroll += ev.wheel > 0 ? -g_grid_cols : g_grid_cols;
                    if (g_scroll < 0) g_scroll = 0;
                    if (g_scroll > max) g_scroll = max;
                    g_need_rebuild = 1;
                    g_need_redraw = 1;
                }
                continue;
            }
            if (ev.type == METEORIT_EVENT_KEY && ev.pressed) {
                mw_widget_t *fw = g_ctx.focus;
                if (fw && fw->id == FM_ID_ADDR + 1 &&
                    (fw->flags & MW_F_VISIBLE) &&
                    !(fw->flags & MW_F_READONLY)) {
                    if (ev.key == MW_KEY_ENTER || ev.key == 28) {
                        fm_addr_submit();
                        redraw = 1;
                        continue;
                    }
                    if (ev.key == MW_KEY_ESC) {
                        mw_set_text(fw, g_display);
                        mw_set_focus(&g_ctx, -1);
                        redraw = 1;
                        continue;
                    }
                    {
                        mw_input_t in;
                        unsigned i;
                        for (i = 0u; i < sizeof(in); i++)
                            ((char *)&in)[i] = 0;
                        in.type = MW_EV_KEY;
                        in.key = ev.key;
                        in.mods = ev.mods;
                        (void)mw_ctx_event(&g_ctx, &in);
                    }
                    redraw = 1;
                    continue;
                }
                fm_handle_key(ev.key);
                redraw = 1;
                continue;
            }
            if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
                int shape = mw_cursor_at(&g_ctx, ev.x, ev.y);
                if (shape != g_cursor_shape) {
                    g_cursor_shape = shape;
                    (void)meteorit_window_set_cursor(g_win, (unsigned)shape);
                }
            }
            if (g_menu_open && ev.type == METEORIT_EVENT_MOUSE_MOVE &&
                ev.y >= 0 && ev.y < FM_MENU_H) {
                int idx = fm_menubar_index_at(ev.x);
                if (idx >= 0 && idx != g_menu_open - 1) fm_open_menu(idx);
            }
            if (ev.type == METEORIT_EVENT_MOUSE_BUTTON && ev.pressed &&
                ev.button == 2) {
                if (g_menu_open) fm_close_menu();
                if (g_ctx_open) fm_close_ctx();
                fm_open_ctx_at(ev.x, ev.y);
                redraw = 1;
                continue;
            }
            if (g_ctx_open && ev.type == METEORIT_EVENT_MOUSE_BUTTON &&
                ev.pressed) {
                mw_widget_t *cm = mw_find(&g_ctx, FM_ID_CTX);
                int inside = cm && (cm->flags & MW_F_VISIBLE) &&
                             ev.x >= cm->rect.x &&
                             ev.x < cm->rect.x + cm->rect.w &&
                             ev.y >= cm->rect.y &&
                             ev.y < cm->rect.y + cm->rect.h;
                if (!inside) {
                    fm_close_ctx();
                    redraw = 1;
                    continue;
                }
            }
            {
                mw_widget_t *ch = fm_widget_event(&ev);
                if (ch) {
                    redraw = 1;
                    if (ch->id == FM_ID_MENUBAR) {
                        if (ch->changed & MW_CH_CLICK)
                            fm_handle_widget_click(ch, 0);
                    } else if (ch->id == FM_ID_POPUP) {
                        if (ch->changed & MW_CH_CLICK)
                            fm_handle_widget_click(ch, 0);
                    } else if (ch->changed & MW_CH_CLICK) {
                        fm_handle_widget_click(ch, 0);
                    } else if (ch->type == MW_SCROLLBAR &&
                               (ch->changed & (MW_CH_VALUE | MW_CH_SCROLL))) {
                        g_scroll = ch->value;
                        g_need_rebuild = 1;
                    } else if (ch->id == FM_ID_ADDR + 1 &&
                               (ch->changed & MW_CH_SELECT)) {
                        int sel = ch->selected;
                        if (sel == 0) (void)fm_navigate("", 1);
                        else if (sel - 1 >= 0 && sel - 1 < g_vol_count)
                            (void)fm_navigate(g_vols[sel - 1].locator, 1);
                    }
                }
                if (ev.type == METEORIT_EVENT_MOUSE_BUTTON && ev.pressed &&
                    g_menu_open) {
                    /* клик вне popup закрывает меню */
                    mw_widget_t *popup = mw_find(&g_ctx, FM_ID_POPUP);
                    if (popup && !(ev.x >= popup->rect.x &&
                                   ev.x < popup->rect.x + popup->rect.w &&
                                   ev.y >= popup->rect.y &&
                                   ev.y < popup->rect.y + popup->rect.h)) {
                        int idx = ev.y < FM_MENU_H ?
                                  fm_menubar_index_at(ev.x) : -1;
                        if (idx < 0) fm_close_menu();
                    }
                }
            }
        }
        if (g_dlg.open) {
            if (fm_dlg_poll()) got = 1;
            if (g_dlg.open && g_dlg.redraw) fm_dlg_draw();
        }
        if (g_need_rebuild) {
            fm_build_widgets();
            redraw = 1;
        }
        if (g_need_redraw || redraw) {
            fm_draw();
            g_need_redraw = 0;
            redraw = 0;
        }
        if (!got) delta_sleep_idle(16);
    }
    delta_serial_print("METEORIT-FILES: QUIT\n");
    if (g_dlg.open) fm_dlg_close();
    mw_ctx_free_images(&g_ctx);
    if (g_font) dglFontFree(g_font);
    if (g_dgl) dglDestroyContext(g_dgl);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    return 0;
}
