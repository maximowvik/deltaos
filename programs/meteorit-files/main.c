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

#define FM_W 550
#define FM_H 360
#define FM_MIN_W 480
#define FM_MIN_H 300
#define FM_MAX_ENTRIES 256
#define FM_MAX_ITEMS 256
#define FM_MAX_VOLUMES 16
#define FM_MAX_VISIBLE 16
#define FM_COLS 4
#define FM_PATH_MAX 256
#define FM_HIST_MAX 16
#define FM_MENU_H 24
#define FM_TOOLBAR_H 36
#define FM_ADDR_H 24
#define FM_STATUS_H 24

/* Идентификаторы виджетов. */
#define FM_ID_MENUBAR 10
#define FM_ID_POPUP 11
#define FM_ID_BACK 20
#define FM_ID_FORWARD 21
#define FM_ID_UP 22
#define FM_ID_CUT 23
#define FM_ID_COPY 24
#define FM_ID_PASTE 25
#define FM_ID_UNDO 26
#define FM_ID_DELETE 27
#define FM_ID_ADDR 30
#define FM_ID_BANNER 32
#define FM_ID_SCROLL 40
#define FM_ID_STATUS 41
#define FM_ID_GRID 1000
#define FM_ID_SEP1 60
#define FM_ID_SEP2 61
#define FM_ID_SEP3 62
#define FM_ID_DLG_WIN 70
#define FM_ID_DLG_ICON 71
#define FM_ID_DLG_TEXT 72
#define FM_ID_DLG_INFO 73
#define FM_ID_DLG_OK 74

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
static int g_last_click = -1;
static unsigned g_last_click_ms;
static char g_back[FM_HIST_MAX][FM_PATH_MAX];
static int g_back_count;
static char g_fwd[FM_HIST_MAX][FM_PATH_MAX];
static int g_fwd_count;
static int g_menu_open; /* 0..6 */
static int g_msg_open;
static int g_msg_kind;
static char g_msg_title[96];
static char g_msg_text[MW_TEXT_MAX];
static char g_msg_info[MW_TEXT_MAX];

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

static int g_letter_reserved[26];
static int g_letter_used[26];

static char fm_pick_letter(char pref, int first)
{
    int c;
    if (first && pref >= 'A' && pref <= 'Z' &&
        !g_letter_used[pref - 'A']) {
        g_letter_used[pref - 'A'] = 1;
        return pref;
    }
    for (c = 'C'; c <= 'Z'; c++) {
        if (!g_letter_used[c - 'A'] && !g_letter_reserved[c - 'A']) {
            g_letter_used[c - 'A'] = 1;
            return (char)c;
        }
    }
    return 0;
}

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
    char base[64];
    char letter;
    unsigned pos = 0u;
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
    v->size_bytes = di->size_bytes;
    v->free_bytes = di->free_bytes;
    v->used_bytes = di->used_bytes;
    letter = fm_pick_letter(block_letter(di->drive), first);
    v->letter = letter;
    if (di->kind == BLOCK_KIND_FLOPPY) {
        fm_copy(base, sizeof(base), "3½ Floppy");
        fm_copy(v->icon, sizeof(v->icon), "/system/resources/icons/FloppyDisk.png");
    } else if (di->kind == BLOCK_KIND_ATAPI) {
        fm_copy(base, sizeof(base), di->label[0] ? di->label : "CD-ROM");
        fm_copy(v->icon, sizeof(v->icon), "/system/resources/icons/CD-ROM.png");
    } else {
        if (di->label[0]) fm_copy(base, sizeof(base), di->label);
        else base[0] = '\0';
        fm_copy(v->icon, sizeof(v->icon), "/system/resources/icons/DiskManagement.png");
    }
    {
        char suf[8];
        suf[0] = '\0';
        if (letter) {
            suf[0] = ' ';
            suf[1] = '(';
            suf[2] = letter;
            suf[3] = ':';
            suf[4] = ')';
            suf[5] = '\0';
        }
        pos = 0u;
        if (base[0]) {
            fm_copy(v->grid_label, sizeof(v->grid_label), base);
            fm_append(v->grid_label, sizeof(v->grid_label), &pos, suf);
        } else {
            fm_copy(v->grid_label, sizeof(v->grid_label), suf[0] ? suf + 1 : partname);
        }
        pos = 0u;
        if (base[0]) {
            fm_copy(v->pane_title, sizeof(v->pane_title), base);
            fm_append(v->pane_title, sizeof(v->pane_title), &pos, suf);
        } else {
            fm_copy(v->pane_title, sizeof(v->pane_title), "Local Disk");
            fm_append(v->pane_title, sizeof(v->pane_title), &pos, suf);
        }
        if (letter) {
            v->addr[0] = letter;
            v->addr[1] = ':';
            v->addr[2] = '\\';
            v->addr[3] = '\0';
        } else {
            fm_copy(v->addr, sizeof(v->addr), partname);
        }
    }
    g_vol_count++;
}

static void fm_scan_volumes(void)
{
    struct sys_disk_info disks[16];
    int n = 0, i;
    int p;
    for (i = 0; i < 26; i++) {
        g_letter_reserved[i] = 0;
        g_letter_used[i] = 0;
    }
    g_vol_count = 0;
    for (i = 0; i < 16; i++) {
        struct sys_disk_info di;
        if (!delta_disk_stats((unsigned)i, &di)) break;
        if (!di.present) continue;
        disks[n++] = di;
    }
    for (i = 0; i < n; i++) {
        char L = block_letter(disks[i].drive);
        if (L >= 'A' && L <= 'Z')
            g_letter_reserved[L - 'A'] = 1;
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
            unsigned maxpart = di->part_count;
            if (maxpart <= 4u) maxpart = 4u;
            if (maxpart > 16u) maxpart = 16u;
            for (p = 1; p <= (int)maxpart; p++) {
                char pn[24];
                int before = g_vol_count;
                block_part_name(di->drive, (unsigned)p, pn, sizeof(pn));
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
    if (g_win) {
        (void)meteorit_window_set_title(g_win, g_display);
        (void)meteorit_window_set_icon(g_win, g_window_icon);
    }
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
    return "File";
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
        it = &g_items[g_count++];
        fm_copy(it->name, sizeof(it->name), ents[i].name);
        fm_copy(it->display, sizeof(it->display), ents[i].name);
        fm_join_locator(loc, ents[i].name, it->locator, sizeof(it->locator));
        it->is_dir = ents[i].is_dir ? 1 : 0;
        it->size = ents[i].size;
        it->kind = it->is_dir ? 0 : 1;
        it->vol_idx = -1;
        it->special = -1;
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
    fm_copy(cur, sizeof(cur), g_computer ? "" : g_locator);
    fm_scan_volumes();
    if (g_computer || !fm_navigate_raw(cur)) {
        (void)fm_navigate_raw("");
    }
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

/* --- сообщения и ошибки -------------------------------------------------- */

static void fm_apply_message_state(void)
{
    mw_widget_t *win, *icon, *text, *info, *ok;
    int i;
    if (!g_ctx.count) return;
    win = mw_find(&g_ctx, FM_ID_DLG_WIN);
    icon = mw_find(&g_ctx, FM_ID_DLG_ICON);
    text = mw_find(&g_ctx, FM_ID_DLG_TEXT);
    info = mw_find(&g_ctx, FM_ID_DLG_INFO);
    ok = mw_find(&g_ctx, FM_ID_DLG_OK);
    if (!win || !icon || !text || !info || !ok) return;
    if (g_msg_open) {
        mw_set_text(win, g_msg_title[0] ? g_msg_title : "Error");
        mw_set_text(text, g_msg_text);
        mw_set_text(info, g_msg_info);
        mw_set_image(icon, g_msg_kind == 1 ? "/system/resources/icons/w98_msg_error.ico" :
                            g_msg_kind == 2 ? "/system/resources/icons/w98_msg_warning.ico" :
                            "/system/resources/icons/Information.png");
        mw_set_visible(win, 1);
        mw_set_visible(icon, 1);
        mw_set_visible(text, 1);
        mw_set_visible(info, 1);
        mw_set_visible(ok, 1);
        for (i = 0; i < g_ctx.count; i++) {
            mw_widget_t *w = &g_ctx.widgets[i];
            if (w->id != FM_ID_DLG_WIN && w->id != FM_ID_DLG_ICON &&
                w->id != FM_ID_DLG_TEXT && w->id != FM_ID_DLG_INFO &&
                w->id != FM_ID_DLG_OK)
                mw_set_enabled(w, 0);
        }
        mw_set_focus(&g_ctx, FM_ID_DLG_OK);
    } else {
        mw_set_visible(win, 0);
        mw_set_visible(icon, 0);
        mw_set_visible(text, 0);
        mw_set_visible(info, 0);
        mw_set_visible(ok, 0);
    }
}

static void fm_show_message(int kind, const char *title,
                            const char *text, const char *info)
{
    g_msg_open = 1;
    g_msg_kind = kind;
    fm_copy(g_msg_title, sizeof(g_msg_title), title ? title : "Error");
    fm_copy(g_msg_text, sizeof(g_msg_text), text ? text : "");
    fm_copy(g_msg_info, sizeof(g_msg_info), info ? info : "");
    fm_apply_message_state();
    g_need_redraw = 1;
}

static void fm_close_message(void)
{
    g_msg_open = 0;
    g_need_rebuild = 1;
    g_need_redraw = 1;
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

static void fm_open_item(int idx)
{
    char args[FM_PATH_MAX + 16];
    unsigned pos = 0u;
    fm_item_t *it;
    int pid;
    if (idx < 0 || idx >= g_count) return;
    it = &g_items[idx];
    if (it->kind == 2) {
        (void)fm_navigate(it->locator, 1);
        return;
    }
    if (it->kind == 3) {
        fm_show_message(0, it->display, it->display,
                        "This item is not available in DeltaOS.");
        return;
    }
    if (it->is_dir) {
        (void)fm_navigate(it->locator, 1);
        return;
    }
    if (fm_ends_with_ci(it->name, ".elf")) {
        pid = fm_spawn(it->locator, "");
        if (pid <= 0) fm_launch_error(it->display);
        return;
    }
    args[0] = '\0';
    fm_append(args, sizeof(args), &pos, "--open=");
    fm_append(args, sizeof(args), &pos, it->locator);
    pid = fm_spawn("/programs/notepad.elf", args);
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
        mw_set_readonly(wv, 1);
        mw_set_image(wv, g_banner_icon[0] ? g_banner_icon :
                         "/system/resources/icons/MyComputer.png");
        mw_set_text(wv, g_display);
        wv->selected = g_computer ? 0 : (g_vol_cur >= 0 ? g_vol_cur + 1 : 0);
        wv->cursor = wv->text_len;
    }

    /* Сетка значков: число рядов считаем до разметки, чтобы знать,
     * нужна ли полоса прокрутки. */
    gy = main_y + 12;
    gh = main_h - 20;
    cell_h = 96;
    {
        int rows = gh / cell_h;
        if (rows < 1) rows = 1;
        if (rows > 4) rows = 4;
        g_grid_rows = rows;
        cell_h = gh / rows;
        if (cell_h > 112) cell_h = 112;
    }
    max_scroll = g_count > g_grid_rows * g_grid_cols ?
                 g_count - g_grid_rows * g_grid_cols : 0;
    if (g_scroll > max_scroll) g_scroll = max_scroll;
    if (g_scroll < 0) g_scroll = 0;
    /* Левая панель описания. */
    if (g_computer) {
        int banner_w = 150;
        if (banner_w > main_w / 2) banner_w = main_w / 2;
        wv = mw_add(&g_ctx, MW_STATIC, FM_ID_BANNER, main_x + 1,
                    main_y + 1, banner_w, main_h - 2);
        if (wv) {
            wv->style = MW_STATIC_EXPLORER;
            mw_set_image(wv, g_banner_icon);
            mw_set_text(wv, g_banner_title);
            mw_set_subtext(wv, "Select an item to\nview its\ndescription.");
        }
        gx = main_x + banner_w + 8;
        gw = main_w - banner_w - 8 - (max_scroll > 0 ? 20 : 4);
    } else {
        gx = main_x + 8;
        gw = main_w - 16 - (max_scroll > 0 ? 20 : 4);
    }
    cell_w = gw / g_grid_cols;
    if (cell_w < 64) cell_w = 64;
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

    /* Модальное окно сообщения/ошибки. */
    {
        int dw = 470, dh = 156;
        int wx = (g_win_w - dw) / 2, wy = (g_win_h - dh) / 2;
        if (wx < 0) wx = 0;
        if (wy < 0) wy = 0;
        wv = mw_add(&g_ctx, MW_WINDOW, FM_ID_DLG_WIN, wx, wy, dw, dh);
        if (wv) wv->style = MW_WIN_CLOSE;
        wv = mw_add(&g_ctx, MW_IMAGE, FM_ID_DLG_ICON, wx + 22,
                    wy + 50, 32, 32);
        if (wv) wv->style = MW_IMAGE_FIT;
        wv = mw_add(&g_ctx, MW_STATIC, FM_ID_DLG_TEXT, wx + 68,
                    wy + 38, dw - 84, 26);
        wv = mw_add(&g_ctx, MW_STATIC, FM_ID_DLG_INFO, wx + 68,
                    wy + 68, dw - 84, 26);
        wv = mw_add(&g_ctx, MW_BUTTON, FM_ID_DLG_OK, wx + dw - 96,
                    wy + dh - 42, 82, 28);
        if (wv) mw_set_text(wv, "OK");
        mw_layout_add(mw_find(&g_ctx, FM_ID_DLG_WIN), FM_ID_DLG_ICON);
        mw_layout_add(mw_find(&g_ctx, FM_ID_DLG_WIN), FM_ID_DLG_TEXT);
        mw_layout_add(mw_find(&g_ctx, FM_ID_DLG_WIN), FM_ID_DLG_INFO);
        mw_layout_add(mw_find(&g_ctx, FM_ID_DLG_WIN), FM_ID_DLG_OK);
        mw_set_visible(mw_find(&g_ctx, FM_ID_DLG_WIN), 0);
        mw_set_visible(mw_find(&g_ctx, FM_ID_DLG_ICON), 0);
        mw_set_visible(mw_find(&g_ctx, FM_ID_DLG_TEXT), 0);
        mw_set_visible(mw_find(&g_ctx, FM_ID_DLG_INFO), 0);
        mw_set_visible(mw_find(&g_ctx, FM_ID_DLG_OK), 0);
    }
    fm_apply_message_state();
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
    if (w->id == FM_ID_BACK || w->id == FM_ID_FORWARD ||
        w->id == FM_ID_UP) {
        fm_handle_toolbar(w->id);
        return;
    }
    if (w->id == FM_ID_ADDR + 1) {
        int sel = w->selected;
        if (sel == 0) (void)fm_navigate("", 1);
        else if (sel - 1 >= 0 && sel - 1 < g_vol_count)
            (void)fm_navigate(g_vols[sel - 1].locator, 1);
        return;
    }
    if (w->id == FM_ID_DLG_OK || w->id == FM_ID_DLG_WIN) {
        if (g_msg_open) fm_close_message();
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
            g_need_redraw = 1;
        }
        (void)rebuild;
        return;
    }
}

static void fm_handle_key(int key)
{
    if (g_msg_open) {
        if (key == MW_KEY_ESC || key == MW_KEY_ENTER)
            fm_close_message();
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

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    int redraw = 1;
    (void)drive;

    fm_init_menus();
    fm_scan_volumes();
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
    fm_copy(wd.title, sizeof(wd.title), "My Computer");
    fm_copy(wd.icon, sizeof(wd.icon), "MyComputer.png");
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_MAX |
                 METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("METEORIT-FILES: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win, "My Computer");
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

    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        fm_reap_children();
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
            if (ev.type == METEORIT_EVENT_MOUSE_WHEEL) {
                if (!g_msg_open && !g_menu_open) {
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
            if (g_msg_open) {
                mw_widget_t *ch = fm_widget_event(&ev);
                if (ch && (ch->changed & (MW_CH_CLICK | MW_CH_CLOSE))) {
                    if (ch->id == FM_ID_DLG_OK || ch->id == FM_ID_DLG_WIN) {
                        fm_close_message();
                        redraw = 1;
                    }
                }
                continue;
            }
            {
                mw_widget_t *ch = fm_widget_event(&ev);
                if (ch) {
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
    mw_ctx_free_images(&g_ctx);
    if (g_font) dglFontFree(g_font);
    if (g_dgl) dglDestroyContext(g_dgl);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    return 0;
}
