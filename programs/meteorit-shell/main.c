/* programs/meteorit-shell/main.c — внешний shell-UI DeltaOS.
 * Классическая панель задач и меню «Пуск» (стиль DeltaOS 95/98), целиком
 * построенные на meterorit-widgets. Текст берётся из english.lang. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "system/meteorit/src/meteorit_client.h"
#include "GL/dgl.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"
#include "meteorit_lang.h"
#include "meteorit_audio_client.h"
#include "system/meteoritd/meteoritd_ipc.h"
#include "system/meteoritd/meteoritd.h"

#define SHELL_BAR_H       36
#define SHELL_START_W     104
#define SHELL_START_GAP   3
#define SHELL_MENU_W      250
#define SHELL_MENU_H      300
#define SHELL_MENU_BANNER_W 28
#define SHELL_MENU_CONTENT_X 34
#define SHELL_MENU_PAD    4
#define SHELL_MENU_ROW_H  40
#define SHELL_MENU_SHD_H  40
#define SHELL_MENU_SEP_H  10
#define SHELL_SUB_W       240
#define SHELL_SUB_ROW_H   38
#define SHELL_SUB_PAD     4
#define SHELL_MAX_ITEMS   12
#define SHELL_ITEM_LABEL  32
#define SHELL_ITEM_EXEC   128
#define SHELL_CLASSIC_ITEMS 6

typedef struct shell_item {
    char label[SHELL_ITEM_LABEL];
    char exec[SHELL_ITEM_EXEC];
    char icon[128];
} shell_item_t;

static shell_item_t g_items[SHELL_MAX_ITEMS];
static unsigned g_item_count;

/* Текущий размер экрана и панели задач (обновляется при смене разрешения). */
static int g_screen_w;
static int g_screen_h;
static int g_shell_bar_h = SHELL_BAR_H;

static MeteoritWindow *g_menu_win;
static DGLContext *g_menu_ctx;
static unsigned g_menu_frame;
static int g_menu_x, g_menu_y;
static MeteoritWindow *g_sub_win;
static DGLContext *g_sub_ctx;
static unsigned g_sub_frame;
static mg_theme_t g_theme;
static mw_context_t g_bar_widgets;
static mw_context_t g_menu_widgets;
static mw_context_t g_sub_widgets;
static int g_menu_active = -1;
static int g_bar_cursor = MW_CURSOR_ARROW;
static int g_menu_cursor = MW_CURSOR_ARROW;
static int g_sub_cursor = MW_CURSOR_ARROW;

/* Кнопки открытых окон на панели задач. */
#define SHELL_TB_MAX      16
#define SHELL_TB_ID_BASE  100
typedef struct shell_tb_entry {
    uint32_t sid;
    int minimized;
    int focused;
    char title[25];
    char icon[25];
} shell_tb_entry_t;
static shell_tb_entry_t g_tb_wins[SHELL_TB_MAX];
static int g_tb_count;
static int g_tb_visible;
/* Постоянные виджеты панели задач: не пересоздаём их на каждый тик часов,
 * иначе теряется состояние нажатия/наведения и каждый кадр заново грузятся
 * иконки (лишние блоки кучи и мигание). */
static mw_widget_t *g_bar_clock_w;
static int g_bar_built;
static int g_bar_w, g_bar_h;

static const char *const g_classic_ids[SHELL_CLASSIC_ITEMS] = {
    "menu_programs", "menu_documents", "menu_settings",
    "menu_find", "menu_help", "menu_run"
};
static const char *const g_classic_fallbacks[SHELL_CLASSIC_ITEMS] = {
    "Programs", "Documents", "Settings", "Find", "Help", "Run..."
};
static const char *const g_classic_icons[SHELL_CLASSIC_ITEMS] = {
    "/system/resources/icons/Programs.png",
    "/system/resources/icons/MyDocuments.png",
    "/system/resources/icons/ControlPanel.png",
    "/system/resources/icons/Search.png",
    "/system/resources/icons/HelpandSupport.png",
    "/system/resources/icons/CommandPrompt.png"
};

static void sh_copy(char *dst, unsigned cap, const char *src)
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

static void sh_append(char *dst, unsigned cap, const char *src)
{
    unsigned n = 0u;
    if (!dst || !cap)
        return;
    while (n + 1u < cap && dst[n])
        n++;
    while (src && *src && n + 1u < cap)
        dst[n++] = *src++;
    dst[n] = '\0';
}

static int sh_ends_with(const char *s, const char *suf)
{
    unsigned n = 0u, m = 0u;
    if (!s || !suf)
        return 0;
    while (s[n]) n++;
    while (suf[m]) m++;
    if (m > n)
        return 0;
    while (m--)
        if (s[n - 1u] != suf[m])
            return 0;
        else
            n--;
    return 1;
}

static int sh_contains(const char *s, const char *needle)
{
    if (!s || !needle || !needle[0])
        return 0;
    while (*s) {
        const char *a = s, *b = needle;
        while (*a && *b && *a == *b) { a++; b++; }
        if (!*b)
            return 1;
        s++;
    }
    return 0;
}

static int sh_key_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

static void sh_trim(char *s)
{
    unsigned n = 0u, i = 0u;
    char *p = s;
    if (!s)
        return;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    while (p[n]) n++;
    while (n > 0u && (p[n - 1u] == ' ' || p[n - 1u] == '\t' ||
                      p[n - 1u] == '\r' || p[n - 1u] == '\n'))
        n--;
    for (i = 0u; i < n; i++)
        s[i] = p[i];
    s[n] = '\0';
}

static void sh_unquote(char *s)
{
    unsigned n;
    if (!s)
        return;
    sh_trim(s);
    n = 0u;
    while (s[n]) n++;
    if (n >= 2u && ((s[0] == '"' && s[n - 1u] == '"') ||
                    (s[0] == '\'' && s[n - 1u] == '\''))) {
        unsigned i;
        for (i = 1u; i + 1u < n; i++)
            s[i - 1u] = s[i];
        s[n - 2u] = '\0';
    }
}

static unsigned sh_cells(const char *s)
{
    unsigned n = 0u;
    const unsigned char *p = (const unsigned char *)s;
    if (!p)
        return 0u;
    while (*p) {
        if ((*p & 0xC0u) != 0x80u)
            n++;
        p++;
    }
    return n;
}

static void shell_add_item(const char *label, const char *exec,
                           const char *icon)
{
    shell_item_t *it;
    if (!label || !label[0] || !exec || !exec[0] ||
        g_item_count >= SHELL_MAX_ITEMS)
        return;
    it = &g_items[g_item_count++];
    sh_copy(it->label, sizeof(it->label), label);
    sh_copy(it->exec, sizeof(it->exec), exec);
    sh_copy(it->icon, sizeof(it->icon), icon ? icon : "");
}

static void shell_load_items(void)
{
    struct sys_dirent ents[48];
    int n, i;
    g_item_count = 0u;
    n = delta_read_dir("/etc/start_menu", ents, 48);
    if (n > 0) {
        for (i = 0; i < n && i < 48 && g_item_count < SHELL_MAX_ITEMS; i++) {
            const char *name = ents[i].name;
            char path[160];
            char label[SHELL_ITEM_LABEL];
            char tips[SHELL_ITEM_LABEL];
            char buf[512];
            char exec[SHELL_ITEM_EXEC];
            char icon[SHELL_ITEM_EXEC];
            unsigned len = 0u, k, nl = 0u;
            if (ents[i].is_dir || name[0] == '.' ||
                !sh_ends_with(name, ".link"))
                continue;
            while (name[nl]) nl++;
            if (nl <= 5u)
                continue;
            k = nl - 5u;
            if (k >= sizeof(label))
                k = (unsigned)sizeof(label) - 1u;
            for (unsigned j = 0u; j < k; j++)
                label[j] = name[j];
            label[k] = '\0';
            sh_copy(path, sizeof(path), "/etc/start_menu/");
            sh_append(path, sizeof(path), name);
            tips[0] = '\0';
            exec[0] = '\0';
            icon[0] = '\0';
            len = 0u;
            if (fs_file_read(path, buf, (unsigned)sizeof(buf) - 1u, &len) &&
                len) {
                char *p, *end;
                if (len >= sizeof(buf))
                    len = (unsigned)sizeof(buf) - 1u;
                buf[len] = '\0';
                p = buf;
                end = buf + len;
                while (p < end && *p) {
                    char line[192];
                    char *next = p;
                    unsigned ln;
                    while (next < end && *next && *next != '\n')
                        next++;
                    ln = (unsigned)(next - p);
                    if (ln >= sizeof(line))
                        ln = (unsigned)sizeof(line) - 1u;
                    for (unsigned j = 0u; j < ln; j++)
                        line[j] = p[j];
                    line[ln] = '\0';
                    sh_trim(line);
                    if (line[0] && line[0] != '#') {
                        char *eq = line;
                        while (*eq && *eq != '=')
                            eq++;
                        if (*eq == '=') {
                            char *key = line, *val = eq + 1;
                            *eq = '\0';
                            sh_trim(key);
                            sh_trim(val);
                            sh_unquote(val);
                            if (sh_key_eq(key, "exec") && val[0])
                                sh_copy(exec, sizeof(exec), val);
                            else if (sh_key_eq(key, "tips") && val[0])
                                sh_copy(tips, sizeof(tips), val);
                            else if (sh_key_eq(key, "icon") && val[0])
                                sh_copy(icon, sizeof(icon), val);
                        }
                    }
                    if (next >= end || !*next)
                        break;
                    p = next + 1;
                }
            }
            if (exec[0])
                shell_add_item(tips[0] ? tips : label, exec, icon);
        }
    }
    if (g_item_count == 0u) {
        shell_add_item("DeltaTerminal", "/system/bin/cmd.elf", "");
        shell_add_item("System Monitor", "/system/bin/cmd.elf --open=/programs/btop.elf", "");
        shell_add_item("OpenGL 3D Cube", "/programs/windows_gl_cube.elf", "");
        shell_add_item("Notepad", "/system/bin/apps/notepad.elf", "");
        shell_add_item("File Manager", "/system/bin/apps/filemanager.elf", "");
        shell_add_item("Widgets Gallery", "/programs/widgets-gallery.elf", "");
        shell_add_item("Meteorit Player", "/system/bin/meteorit/meteorit-player.elf",
                       "/system/resources/icons/player.ico");
        shell_add_item("Meteorit Viewer", "/system/bin/meteorit/meteorit-viewer.elf",
                       "/system/resources/icons/MyPictures.png");
    }
}

static const char *shell_app_title(const char *exec, const char *fallback)
{
    if (!exec)
        return fallback ? fallback : "";
    if (sh_contains(exec, "btop.elf"))
        return ml_get("app_btop", "System Monitor");
    if (sh_contains(exec, "filemanager.elf") || sh_contains(exec, "meteorit-files.elf"))
        return ml_get("app_mc", "File Manager");
    if (sh_contains(exec, "widgets-gallery.elf"))
        return ml_get("app_gallery", "Widgets Gallery");
    if (sh_contains(exec, "windows_gl_cube.elf"))
        return ml_get("app_glcube", "OpenGL Cube");
    if (sh_contains(exec, "notepad.elf"))
        return ml_get("app_notepad", "Notepad");
    if (sh_contains(exec, "meteorit-player.elf"))
        return ml_get("app_player", "Meteorit Player");
    if (sh_contains(exec, "meteorit-viewer.elf"))
        return ml_get("app_viewer", "Meteorit Viewer");
    if (sh_contains(exec, "cmd.elf"))
        return ml_get("app_terminal", "Terminal");
    return (fallback && fallback[0]) ? fallback : "Application";
}

static const char *shell_app_icon(const char *exec)
{
    if (!exec)
        return "/system/resources/icons/FolderClosed.png";
    if (sh_contains(exec, "btop.elf"))
        return "/system/resources/icons/TaskManager.png";
    if (sh_contains(exec, "filemanager.elf") || sh_contains(exec, "meteorit-files.elf"))
        return "/system/resources/icons/Explorer.png";
    if (sh_contains(exec, "widgets-gallery.elf"))
        return "/system/resources/icons/ControlPanel.png";
    if (sh_contains(exec, "windows_gl_cube.elf"))
        return "/system/resources/icons/GameController.png";
    if (sh_contains(exec, "notepad.elf"))
        return "/system/resources/icons/Notepad.png";
    if (sh_contains(exec, "meteorit-player.elf"))
        return "/system/resources/icons/win7-windows-media-player/player.ico";
    if (sh_contains(exec, "meteorit-viewer.elf"))
        return "/system/resources/icons/MyPictures.png";
    if (sh_contains(exec, "cmd.elf"))
        return "/system/resources/icons/CommandPrompt.png";
    return "/system/resources/icons/ApplicationWindow.png";
}

static int shell_sync_surface(MeteoritWindow *win, DGLContext *ctx,
                              dgl_surface_t *ds)
{
    MeteoritSurface *s;
    if (!win || !ctx || !ds)
        return -1;
    s = meteorit_window_surface(win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0)
        return -1;
    if (ds->pixels == s->pixels && ds->width == s->width &&
        ds->height == s->height && ds->pitch == s->pitch &&
        ds->format == s->format)
        return 0;
    ds->pixels = s->pixels;
    ds->width = s->width;
    ds->height = s->height;
    ds->pitch = s->pitch;
    ds->format = s->format;
    (void)dglAttachSurface(ctx, ds, 0);
    dglMakeCurrent(ctx);
    return 0;
}

static void shell_make_clock(char *out, unsigned cap)
{
    struct sys_datetime dt;
    if (!out || cap < 6u)
        return;
    out[0] = '-'; out[1] = '-'; out[2] = ':'; out[3] = '-'; out[4] = '-';
    out[5] = '\0';
    if (delta_datetime(&dt) != 1)
        return;
    out[0] = (char)('0' + (dt.hour / 10) % 10);
    out[1] = (char)('0' + dt.hour % 10);
    out[2] = ':';
    out[3] = (char)('0' + (dt.minute / 10) % 10);
    out[4] = (char)('0' + dt.minute % 10);
    out[5] = '\0';
}

static void shell_draw_raised_frame(mg_canvas_t *cv, int w, int h)
{
    mg_fill_rect(cv, 0, 0, w, h, 0xFFC0C0C0u);
    mg_fill_rect(cv, 0, 0, w, 2, 0xFFFFFFFFu);
    mg_fill_rect(cv, 0, 0, 2, h, 0xFFFFFFFFu);
    mg_fill_rect(cv, 0, h - 2, w, 2, 0xFF808080u);
    mg_fill_rect(cv, w - 2, 0, 2, h, 0xFF808080u);
    mg_fill_rect(cv, 0, h - 1, w, 1, 0xFF000000u);
    mg_fill_rect(cv, w - 1, 0, 1, h, 0xFF000000u);
}

static void shell_update_cursor(MeteoritWindow *win, int *last,
                                const mw_context_t *wctx, int x, int y)
{
    int shape;
    if (!win || !last || !wctx)
        return;
    shape = mw_cursor_at(wctx, x, y);
    if (shape == *last)
        return;
    *last = shape;
    (void)meteorit_window_set_cursor(win, (unsigned)shape);
}

static void shell_attach_canvas(DGLContext *ctx, DGLFont *font,
                                MeteoritSurface *ws, mg_canvas_t *cv)
{
    dgl_surface_t ds;
    if (!ctx || !font || !ws || !ws->pixels || !cv)
        return;
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    (void)dglAttachSurface(ctx, &ds, 0);
    dglMakeCurrent(ctx);
    mg_prepare_2d(ctx, ws->width, ws->height);
    mg_canvas_init(cv, ctx, font, ws->pixels, ws->width, ws->height,
                   ws->pitch, ws->format);
}

static void shell_draw_taskbar(DGLContext *ctx, DGLFont *font,
                               MeteoritSurface *ws, const char *clock,
                               int rebuild)
{
    mg_canvas_t cv;
    mw_widget_t *wv;
    int cw = 12, ch;
    int w, h;
    int clock_x = 0;
    int i;
    if (!ctx || !font || !ws || !ws->pixels)
        return;
    w = ws->width;
    h = ws->height;
    if (w <= 0 || h <= 0)
        return;
    ch = dglFontCellH(font);
    if (ch <= 0)
        ch = 16;
    if (rebuild || !g_bar_built || g_bar_w != w || g_bar_h != h) {
        mw_ctx_free_images(&g_bar_widgets);
        mw_ctx_init(&g_bar_widgets, &g_theme);
        mw_ctx_set_metrics(&g_bar_widgets, cw, ch);
        g_bar_clock_w = 0;
        wv = mw_add(&g_bar_widgets, MW_ICONTEXTBUTTON, 1, 2, SHELL_START_GAP,
                    SHELL_START_W, h - SHELL_START_GAP * 2);
        if (wv) {
            mw_set_image(wv, "/system/resources/icons/Logo_32x32_4.png");
            mw_set_text(wv, ml_get("start", "Start"));
        }
        if (w > SHELL_START_W + 24) {
            int cw_w = 68;
            clock_x = w - cw_w - 4;
            wv = mw_add(&g_bar_widgets, MW_STATIC, 2, clock_x,
                        SHELL_START_GAP, cw_w, h - SHELL_START_GAP * 2);
            if (wv) {
                wv->style = MW_STATIC_FRAME;
                mw_set_text(wv, clock);
                g_bar_clock_w = wv;
            }
        }
        /* Кнопки уже открытых окон между Start и часами. */
        {
            int btn_x = 2 + SHELL_START_W + SHELL_START_GAP;
            int right = clock_x ? clock_x - 4 : w - 4;
            int avail = right - btn_x;
            int gap = 3;
            int n = g_tb_count;
            int vis = 0, bw = 0;
            if (n > SHELL_TB_MAX)
                n = SHELL_TB_MAX;
            if (avail > 60 && n > 0) {
                bw = (avail - gap * (n - 1)) / n;
                if (bw < 72) {
                    vis = (avail + gap) / (72 + gap);
                    if (vis > n)
                        vis = n;
                } else {
                    vis = n;
                }
                if (vis > 0) {
                    bw = (avail - gap * (vis - 1)) / vis;
                    if (bw > 170)
                        bw = 170;
                    if (bw < 40)
                        vis = 0;
                }
            }
            g_tb_visible = vis;
            for (i = 0; i < vis; i++) {
                char path[128];
                wv = mw_add(&g_bar_widgets, MW_ICONTEXTBUTTON,
                            SHELL_TB_ID_BASE + i, btn_x, SHELL_START_GAP,
                            bw, h - SHELL_START_GAP * 2);
                if (wv) {
                    path[0] = '\0';
                    if (g_tb_wins[i].icon[0]) {
                        sh_copy(path, sizeof(path),
                                "/system/resources/icons/");
                        sh_append(path, sizeof(path), g_tb_wins[i].icon);
                    } else {
                        sh_copy(path, sizeof(path),
                                "/system/resources/icons/ApplicationWindow.png");
                    }
                    mw_set_image(wv, path);
                    mw_set_text(wv, g_tb_wins[i].title[0] ?
                                g_tb_wins[i].title :
                                ml_get("tb_window", "Window"));
                    wv->pressed = g_tb_wins[i].focused ? 1 : 0;
                }
                btn_x += bw + gap;
            }
        }
        g_bar_built = 1;
        g_bar_w = w;
        g_bar_h = h;
    } else if (g_bar_clock_w) {
        mw_set_text(g_bar_clock_w, clock);
    }
    shell_attach_canvas(ctx, font, ws, &cv);
    mg_fill_rect(&cv, 0, 0, w, h, g_theme.window_bg);
    mg_fill_rect(&cv, 0, 0, w, g_theme.bevel_w, g_theme.window_light);
    mg_fill_rect(&cv, 0, g_theme.bevel_w, w, 1, g_theme.window_shadow);
    mw_ctx_draw(&g_bar_widgets, &cv);
}

static void shell_paint_menu(DGLContext *ctx, DGLFont *font,
                             MeteoritSurface *ws)
{
    mg_canvas_t cv;
    int w, h;
    if (!ctx || !font || !ws || !ws->pixels)
        return;
    w = ws->width;
    h = ws->height;
    if (w <= 0 || h <= 0)
        return;
    shell_attach_canvas(ctx, font, ws, &cv);
    shell_draw_raised_frame(&cv, w, h);
    mg_fill_rect(&cv, 3, 3, SHELL_MENU_BANNER_W, h - 6, 0xFF808080u);
    mg_fill_rect(&cv, 3 + SHELL_MENU_BANNER_W - 1, 3, 1, h - 6,
                 0xFF808080u);
    mw_ctx_draw(&g_menu_widgets, &cv);
}

static void shell_draw_menu(DGLContext *ctx, DGLFont *font,
                            MeteoritSurface *ws)
{
    mw_widget_t *wv;
    int cw = 12, ch;
    int w, h, y;
    const char *banner;
    unsigned i, n, step;
    if (!ctx || !font || !ws || !ws->pixels || ws->width <= 0 ||
        ws->height <= 0)
        return;
    w = ws->width;
    h = ws->height;
    ch = dglFontCellH(font);
    if (ch <= 0)
        ch = 16;
    mw_ctx_free_images(&g_menu_widgets);
    mw_ctx_init(&g_menu_widgets, &g_theme);
    mw_ctx_set_metrics(&g_menu_widgets, cw, ch);

    /* Вертикальная панель DeltaOS 95 (отдельные виджеты-буквы поверх
     * серой полосы, которую рисует shell_paint_menu). */
    banner = ml_get("menu_banner", "DeltaOS 95");
    n = 0u;
    while (banner && banner[n]) n++;
    step = n ? (unsigned)(h - 20) / n : 20u;
    if (step < 18u)
        step = 18u;
    for (i = 0u; i < n; i++) {
        char one[2];
        int by;
        if (banner[i] == ' ')
            continue;
        by = h - 10 - (int)(i + 1u) * (int)step;
        if (by + 24 > h - 2)
            by = h - 26;
        if (by < 2)
            continue;
        one[0] = banner[i];
        one[1] = '\0';
        wv = mw_add(&g_menu_widgets, MW_STATIC, 3000 + (int)i,
                    3, by, SHELL_MENU_BANNER_W, 24);
        if (wv) {
            wv->style = MW_STATIC_BANNER;
            mw_set_text(wv, one);
        }
    }

    y = SHELL_MENU_PAD;
    for (i = 0u; i < SHELL_CLASSIC_ITEMS; i++) {
        wv = mw_add(&g_menu_widgets, MW_ICONTEXTBUTTON, 2000 + (int)i,
                    SHELL_MENU_CONTENT_X, y,
                    w - SHELL_MENU_CONTENT_X - 4, SHELL_MENU_ROW_H);
        if (wv) {
            wv->style = MW_BUTTON_MENU;
            if (i < 4u)
                wv->style |= MW_BUTTON_SUBMENU;
            mw_set_image(wv, g_classic_icons[i]);
            mw_set_text(wv, ml_get(g_classic_ids[i],
                                   g_classic_fallbacks[i]));
            if ((int)i == g_menu_active)
                wv->focused = 1;
        }
        y += SHELL_MENU_ROW_H;
    }
    /* Разделитель. */
    wv = mw_add(&g_menu_widgets, MW_STATIC, 901,
                SHELL_MENU_CONTENT_X, y + 2,
                w - SHELL_MENU_CONTENT_X - 4, 2);
    if (wv)
        wv->style = MW_STATIC_FRAME;
    y += SHELL_MENU_SEP_H;
    wv = mw_add(&g_menu_widgets, MW_ICONTEXTBUTTON, 2011,
                SHELL_MENU_CONTENT_X, y,
                w - SHELL_MENU_CONTENT_X - 4, SHELL_MENU_SHD_H);
    if (wv) {
        wv->style = MW_BUTTON_MENU;
        mw_set_image(wv, "/system/resources/icons/Power.png");
        mw_set_text(wv, ml_get("menu_shutdown", "Shut Down..."));
    }
    shell_paint_menu(ctx, font, ws);
}

static void shell_paint_submenu(DGLContext *ctx, DGLFont *font,
                                MeteoritSurface *ws)
{
    mg_canvas_t cv;
    int w, h;
    if (!ctx || !font || !ws || !ws->pixels)
        return;
    w = ws->width;
    h = ws->height;
    if (w <= 0 || h <= 0)
        return;
    shell_attach_canvas(ctx, font, ws, &cv);
    shell_draw_raised_frame(&cv, w, h);
    mw_ctx_draw(&g_sub_widgets, &cv);
}

static void shell_draw_submenu(DGLContext *ctx, DGLFont *font,
                               MeteoritSurface *ws)
{
    mw_widget_t *wv;
    int cw = 12, ch;
    unsigned i;
    int y, w, h;
    if (!ctx || !font || !ws || !ws->pixels || ws->width <= 0 ||
        ws->height <= 0)
        return;
    w = ws->width;
    h = ws->height;
    ch = dglFontCellH(font);
    if (ch <= 0)
        ch = 16;
    mw_ctx_free_images(&g_sub_widgets);
    mw_ctx_init(&g_sub_widgets, &g_theme);
    mw_ctx_set_metrics(&g_sub_widgets, cw, ch);
    y = SHELL_SUB_PAD;
    for (i = 0u; i < g_item_count; i++) {
        wv = mw_add(&g_sub_widgets, MW_ICONTEXTBUTTON, 4000 + (int)i,
                    SHELL_SUB_PAD, y, w - 2 * SHELL_SUB_PAD,
                    SHELL_SUB_ROW_H);
        if (wv) {
            const char *icon = g_items[i].icon[0] ? g_items[i].icon :
                               shell_app_icon(g_items[i].exec);
            const char *label = g_items[i].label[0] ? g_items[i].label :
                                shell_app_title(g_items[i].exec, "");
            wv->style = MW_BUTTON_MENU;
            mw_set_image(wv, icon);
            mw_set_text(wv, label);
        }
        y += SHELL_SUB_ROW_H;
    }
    shell_paint_submenu(ctx, font, ws);
}

static unsigned shell_submenu_width(void)
{
    unsigned i, maxc = 0u, w;
    for (i = 0u; i < g_item_count && i < SHELL_MAX_ITEMS; i++) {
        const char *s = g_items[i].label[0] ? g_items[i].label :
                        shell_app_title(g_items[i].exec, "");
        unsigned c = sh_cells(s);
        if (c > maxc)
            maxc = c;
    }
    w = maxc * 12u + 66u;
    if (w < SHELL_SUB_W)
        w = SHELL_SUB_W;
    return w;
}

static mw_widget_t *shell_widget_event(mw_context_t *wctx,
                                       const MeteoritEvent *ev)
{
    mw_input_t in;
    unsigned i;
    if (!wctx || !ev)
        return 0;
    for (i = 0u; i < sizeof(in); i++)
        ((char *)&in)[i] = 0;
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
        in.type = MW_EV_KEY;
        in.key = ev->key;
        in.mods = ev->mods;
    } else if (ev->type == METEORIT_EVENT_TEXT) {
        in.type = MW_EV_TEXT;
        in.codepoint = ev->codepoint;
    } else {
        return 0;
    }
    return mw_ctx_event(wctx, &in);
}

static MeteoritWindow *shell_create_window(MeteoritDisplay *dpy, int x, int y,
                                           unsigned w, unsigned h,
                                           const char *title)
{
    MeteoritWindowDesc wd;
    MeteoritWindow *win = 0;
    memset(&wd, 0, sizeof(wd));
    wd.x = x;
    wd.y = y;
    wd.width = w;
    wd.height = h;
    wd.flags = 0u;
    wd.buttons = 0u;
    sh_copy(wd.title, sizeof(wd.title), title);
    if (meteorit_window_create(dpy, &wd, &win) != 0)
        return 0;
    return win;
}

static void shell_close_submenu(void)
{
    if (g_sub_ctx) {
        dglDestroyContext(g_sub_ctx);
        g_sub_ctx = 0;
        dglMakeCurrent(0);
    }
    if (g_sub_win) {
        meteorit_window_destroy(g_sub_win);
        g_sub_win = 0;
    }
    mw_ctx_free_images(&g_sub_widgets);
    g_sub_cursor = MW_CURSOR_ARROW;
}

static void shell_close_menu(void)
{
    int had_menu = g_menu_win != 0;
    shell_close_submenu();
    if (g_menu_ctx) {
        dglDestroyContext(g_menu_ctx);
        g_menu_ctx = 0;
        dglMakeCurrent(0);
    }
    if (g_menu_win) {
        meteorit_window_destroy(g_menu_win);
        g_menu_win = 0;
    }
    mw_ctx_free_images(&g_menu_widgets);
    g_menu_active = -1;
    g_menu_cursor = MW_CURSOR_ARROW;
    if (had_menu)
        (void)meteorit_audio_play_event("menu_close");
}

static int shell_open_submenu(MeteoritDisplay *dpy, DGLFont *font,
                              int screen_w, int screen_h, int bar_h)
{
    unsigned sw = shell_submenu_width();
    unsigned sh;
    int sx, sy;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    if (!dpy || !font || !g_menu_win || g_item_count == 0u)
        return -1;
    sh = g_item_count * SHELL_SUB_ROW_H + SHELL_SUB_PAD * 2u;
    sx = g_menu_x + SHELL_MENU_W - 2;
    if (sx + (int)sw > screen_w)
        sx = screen_w - (int)sw;
    if (sx < 0)
        sx = 0;
    sy = g_menu_y + 4;
    if (sy + (int)sh > screen_h - bar_h)
        sy = screen_h - bar_h - (int)sh;
    if (sy < 0)
        sy = 0;
    shell_close_submenu();
    g_menu_active = 0;
    g_sub_cursor = MW_CURSOR_ARROW;
    g_sub_win = shell_create_window(dpy, sx, sy, sw, sh, "meteorit-shell-sub");
    if (!g_sub_win)
        return -1;
    ws = meteorit_window_surface(g_sub_win);
    if (!ws || !ws->pixels) {
        shell_close_submenu();
        return -1;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    g_sub_ctx = mg_context_create_surface(&ds, 0, 0);
    if (!g_sub_ctx) {
        shell_close_submenu();
        return -1;
    }
    shell_draw_submenu(g_sub_ctx, font, ws);
    (void)meteorit_window_present(g_sub_win, g_sub_frame++);
    (void)meteorit_audio_play_event("menu_select");
    if (g_menu_ctx && g_menu_win) {
        MeteoritSurface *mws = meteorit_window_surface(g_menu_win);
        if (mws && mws->pixels) {
            shell_draw_menu(g_menu_ctx, font, mws);
            (void)meteorit_window_present(g_menu_win, g_menu_frame++);
        }
    }
    return 0;
}

static int shell_open_menu(MeteoritDisplay *dpy, DGLFont *font,
                           int screen_w, int screen_h, int bar_h)
{
    unsigned mw = SHELL_MENU_W;
    unsigned mh = SHELL_MENU_H;
    int mx = 2;
    int my;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    if (!dpy || !font)
        return -1;
    if (mw > (unsigned)screen_w)
        mw = (unsigned)screen_w;
    if (mh + (unsigned)bar_h > (unsigned)screen_h)
        mh = (unsigned)screen_h > (unsigned)bar_h ?
             (unsigned)screen_h - (unsigned)bar_h : 1u;
    my = screen_h - bar_h - (int)mh;
    if (my < 0)
        my = 0;
    shell_close_menu();
    g_menu_win = shell_create_window(dpy, mx, my, mw, mh, "meteorit-shell-menu");
    if (!g_menu_win)
        return -1;
    ws = meteorit_window_surface(g_menu_win);
    if (!ws || !ws->pixels) {
        shell_close_menu();
        return -1;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    g_menu_ctx = mg_context_create_surface(&ds, 0, 0);
    if (!g_menu_ctx) {
        shell_close_menu();
        return -1;
    }
    g_menu_x = mx;
    g_menu_y = my;
    g_menu_active = -1;
    g_menu_cursor = MW_CURSOR_ARROW;
    shell_draw_menu(g_menu_ctx, font, ws);
    (void)meteorit_window_present(g_menu_win, g_menu_frame++);
    (void)meteorit_audio_play_event("menu_open");
    return 0;
}

static int32_t shell_find_server(void)
{
    int32_t pid = (int32_t)delta_find_process("meteoritd.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteorit-compositor.elf");
    if (pid <= 0)
        pid = (int32_t)delta_find_process("meteoritd");
    return pid;
}

static void shell_tb_decode_str(const uint32_t w[6], char *out, unsigned cap)
{
    unsigned i, n = 0u;
    if (!out || cap == 0u)
        return;
    for (i = 0u; i < 24u && n + 1u < cap; i++) {
        char c = (char)((w[i / 4u] >> ((i % 4u) * 8u)) & 0xFFu);
        if (!c)
            break;
        out[n++] = c;
    }
    out[n] = '\0';
}

/* Опросить meteoritd и обновить список открытых окон для панели задач. */
static int shell_tb_refresh(void)
{
    shell_tb_entry_t next[SHELL_TB_MAX];
    int next_count = 0;
    int changed = 0, i;
    int32_t pid = shell_find_server();
    int32_t self = (int32_t)delta_getpid();
    uint32_t ca[6] = {0, 0, 0, 0, 0, 0};
    uint32_t co[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    uint32_t n, idx;

    memset(next, 0, sizeof(next));
    if (pid > 0 &&
        md_ipc_call(pid, MD_OP_WM_COUNT, ca, &st, co, 200u) == 0 &&
        st == MD_OK) {
        n = co[3];
        if (n > 64u)
            n = 64u;
        for (idx = 0u; idx < n && next_count < SHELL_TB_MAX; idx++) {
            uint32_t a0[6] = { idx, 0u, 0u, 0u, 0u, 0u };
            uint32_t a1[6] = { idx, 1u, 0u, 0u, 0u, 0u };
            uint32_t a2[6] = { idx, 2u, 0u, 0u, 0u, 0u };
            uint32_t a3[6] = { idx, 3u, 0u, 0u, 0u, 0u };
            uint32_t p0[6], p1[6], p2[6], p3[6];
            uint32_t flags, sid;
            int32_t owner;
            if (md_ipc_call(pid, MD_OP_WM_SURFACE, a0, &st, p0, 200u) != 0 ||
                st != MD_OK)
                continue;
            sid = p0[0];
            owner = (int32_t)p0[1];
            if (!sid || owner == self)
                continue;
            if (md_ipc_call(pid, MD_OP_WM_SURFACE, a1, &st, p1, 200u) != 0 ||
                st != MD_OK)
                continue;
            flags = p1[0];
            if (!(flags & MD_SURF_DECORATED))
                continue;
            if (flags & (MD_SURF_POPUP | MD_SURF_MENU |
                         MD_SURF_OVERRIDE_REDIRECT))
                continue;
            next[next_count].sid = sid;
            next[next_count].minimized = p1[2] ? 1 : 0;
            next[next_count].focused = p1[3] ? 1 : 0;
            memset(p2, 0, sizeof(p2));
            memset(p3, 0, sizeof(p3));
            if (md_ipc_call(pid, MD_OP_WM_SURFACE, a2, &st, p2, 200u) == 0 &&
                st == MD_OK)
                shell_tb_decode_str(p2, next[next_count].title,
                                    sizeof(next[next_count].title));
            if (md_ipc_call(pid, MD_OP_WM_SURFACE, a3, &st, p3, 200u) == 0 &&
                st == MD_OK)
                shell_tb_decode_str(p3, next[next_count].icon,
                                    sizeof(next[next_count].icon));
            next_count++;
        }
    }
    if (next_count != g_tb_count) {
        changed = 1;
    } else {
        for (i = 0; i < next_count; i++) {
            if (next[i].sid != g_tb_wins[i].sid ||
                next[i].minimized != g_tb_wins[i].minimized ||
                next[i].focused != g_tb_wins[i].focused ||
                !sh_key_eq(next[i].title, g_tb_wins[i].title) ||
                !sh_key_eq(next[i].icon, g_tb_wins[i].icon)) {
                changed = 1;
                break;
            }
        }
    }
    if (changed) {
        for (i = 0; i < next_count; i++)
            g_tb_wins[i] = next[i];
        g_tb_count = next_count;
    }
    return changed;
}

static void shell_tb_click(uint32_t sid)
{
    int32_t pid = shell_find_server();
    uint32_t a[6] = {0, 0, 0, 0, 0, 0};
    uint32_t o[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    int i, minimized = 0, focused = 0;
    if (pid <= 0 || !sid)
        return;
    for (i = 0; i < g_tb_count; i++) {
        if (g_tb_wins[i].sid == sid) {
            minimized = g_tb_wins[i].minimized;
            focused = g_tb_wins[i].focused;
            break;
        }
    }
    a[0] = sid;
    if (minimized) {
        a[1] = 0u;
        (void)md_ipc_call(pid, MD_OP_WM_MINIMIZE, a, &st, o, 200u);
        (void)md_ipc_call(pid, MD_OP_WM_FOCUS, a, &st, o, 200u);
        (void)md_ipc_call(pid, MD_OP_WM_RAISE, a, &st, o, 200u);
    } else if (focused) {
        a[1] = 1u;
        (void)md_ipc_call(pid, MD_OP_WM_MINIMIZE, a, &st, o, 200u);
    } else {
        (void)md_ipc_call(pid, MD_OP_WM_FOCUS, a, &st, o, 200u);
        (void)md_ipc_call(pid, MD_OP_WM_RAISE, a, &st, o, 200u);
    }
}

static uint32_t shell_program_id(const char *line)
{
    char token[96];
    const char *p = line;
    unsigned n = 0u;
    if (!line || !*line)
        return 0u;
    while (*p == ' ' || *p == '\t') p++;
    while (*p && *p != ' ' && *p != '\t' && n + 1u < sizeof(token))
        token[n++] = *p++;
    token[n] = '\0';
    if (sh_ends_with(token, "cmd.elf") || sh_ends_with(token, "cmd")) {
        if (sh_contains(line, "--open=/programs/btop.elf"))
            return MD_PROGRAM_BTOP;
        if (sh_contains(line, "--open=/system/bin/apps/filemanager.elf"))
            return MD_PROGRAM_MC;
        return MD_PROGRAM_TERMINAL;
    }
    if (sh_ends_with(token, "windows_gl_cube.elf"))
        return MD_PROGRAM_GLCUBE;
    if (sh_ends_with(token, "notepad.elf"))
        return MD_PROGRAM_NOTEPAD;
    if (sh_ends_with(token, "widgets-gallery.elf"))
        return MD_PROGRAM_GALLERY;
    if (sh_ends_with(token, "meteorit-sound.elf"))
        return MD_PROGRAM_SOUND;
    if (sh_ends_with(token, "meteorit-player.elf"))
        return MD_PROGRAM_PLAYER;
    if (sh_ends_with(token, "meteorit-viewer.elf"))
        return MD_PROGRAM_VIEWER;
    if (sh_ends_with(token, "env-desktop.elf"))
        return MD_PROGRAM_ENV_DESKTOP;
    if (sh_ends_with(token, "filemanager.elf") ||
        sh_ends_with(token, "meteorit-files.elf"))
        return MD_PROGRAM_FILES;
    if (sh_key_eq(token, "@shutdown") ||
        sh_ends_with(token, "meteorit-power-dialog.elf"))
        return MD_PROGRAM_SHUTDOWN;
    return 0u;
}

static void shell_launch(const char *line)
{
    int32_t pid = shell_find_server();
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t out[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    if (!line || !*line || pid <= 0)
        return;
    args[0] = shell_program_id(line);
    if (args[0] == 0u) {
        delta_serial_print("METEORIT-SHELL: unsupported program\n");
        return;
    }
    (void)meteorit_audio_play_event("menu_command");
    (void)md_ipc_call(pid, MD_OP_WM_LAUNCH, args, &st, out, 500u);
}

static void shell_register_service(void)
{
    int32_t pid = shell_find_server();
    uint32_t args[6] = { MD_SERVICE_SHELL, 0, 0, 0, 0, 0 };
    uint32_t out[6] = {0, 0, 0, 0, 0, 0};
    int32_t st = 0;
    if (pid > 0)
        (void)md_ipc_call(pid, MD_OP_SERVICE_REGISTER, args, &st, out, 500u);
}

static void shell_classic_action(MeteoritDisplay *dpy, DGLFont *font,
                                 int screen_w, int screen_h, int bar_h,
                                 int row)
{
    switch (row) {
    case 0:
        (void)shell_open_submenu(dpy, font, screen_w, screen_h, bar_h);
        break;
    case 1:
        shell_close_menu();
        shell_launch("/system/bin/apps/notepad.elf");
        break;
    case 2:
        shell_close_menu();
        shell_launch("/programs/widgets-gallery.elf");
        break;
    case 5:
        shell_close_menu();
        shell_launch("/system/bin/cmd.elf");
        break;
    default:
        shell_close_menu();
        break;
    }
}

int delta_main(unsigned drive)
{
    MeteoritDisplay *dpy = 0;
    MeteoritDisplayInfo di;
    MeteoritWindow *bar_win = 0;
    MeteoritSurface *ws;
    DGLContext *ctx = 0;
    DGLFont *font = 0;
    dgl_surface_t ds;
    char clock[8];
    unsigned frame = 0;
    unsigned last_tick;
    int running = 1;
    (void)drive;

    ml_init();
    mg_theme_init_default(&g_theme);
    shell_load_items();
    if (meteorit_init(&dpy) != 0 || !dpy ||
        meteorit_get_display_info(dpy, &di) != 0 ||
        di.width == 0u || di.height == 0u || di.bpp != 32u) {
        delta_serial_print("METEORIT-SHELL: FAIL no display\n");
        if (dpy)
            meteorit_shutdown(dpy);
        return 1;
    }
    shell_register_service();
    g_screen_w = (int)di.width;
    g_screen_h = (int)di.height;
    g_shell_bar_h = SHELL_BAR_H;
    if ((unsigned)g_shell_bar_h > di.height)
        g_shell_bar_h = (int)di.height;
    if (g_shell_bar_h < 1)
        g_shell_bar_h = 1;
    bar_win = shell_create_window(dpy, 0, g_screen_h - g_shell_bar_h,
                                  (unsigned)g_screen_w,
                                  (unsigned)g_shell_bar_h, "meteorit-shell");
    if (!bar_win) {
        delta_serial_print("METEORIT-SHELL: FAIL window\n");
        meteorit_shutdown(dpy);
        return 1;
    }
    ws = meteorit_window_surface(bar_win);
    if (!ws || !ws->pixels) {
        meteorit_window_destroy(bar_win);
        meteorit_shutdown(dpy);
        return 1;
    }
    memset(&ds, 0, sizeof(ds));
    ds.pixels = ws->pixels;
    ds.width = ws->width;
    ds.height = ws->height;
    ds.pitch = ws->pitch;
    ds.format = ws->format;
    ctx = mg_context_create_surface(&ds, 0, 0);
    if (!ctx) {
        meteorit_window_destroy(bar_win);
        meteorit_shutdown(dpy);
        return 1;
    }
    font = mg_font_create_default();
    shell_make_clock(clock, sizeof(clock));
    (void)shell_tb_refresh();
    if (shell_sync_surface(bar_win, ctx, &ds) == 0)
        shell_draw_taskbar(ctx, font, ws, clock, 1);
    (void)meteorit_window_present(bar_win, frame++);
    delta_serial_print("METEORIT-SHELL: READY\n");
    if (delta_find_process("meteorit-audio.elf") <= 0)
        (void)delta_spawn("/system/bin/meteorit/meteorit-audio.elf", 0u);
    if (meteorit_audio_play_event("shell_startup") == 0)
        delta_serial_print("METEORIT-SHELL: audio event sent\n");
    else
        delta_serial_print("METEORIT-SHELL: audio event failed\n");
    last_tick = delta_uptime_ms();
    {
        unsigned last_tb_ms = 0u;
        unsigned last_mode_ms = 0u;
        int bar_rebuild = 0;
    while (running) {
        MeteoritEvent ev;
        int bar_dirty = 0;
        while (meteorit_window_poll_event(bar_win, &ev)) {
            if (ev.type == METEORIT_EVENT_CLOSE) {
                running = 0;
            } else if (ev.type == METEORIT_EVENT_CONFIGURE) {
                /* WM/композитор изменил геометрию панели — применить размер
                 * и перерисовать панель задач под новую ширину/высоту. */
                if (ev.width && ev.height) {
                    MeteoritSurface *bws = meteorit_window_surface(bar_win);
                    if (!bws || (unsigned)bws->width != ev.width ||
                        (unsigned)bws->height != ev.height) {
                        (void)meteorit_window_set_rect(bar_win, ev.x, ev.y,
                                                       ev.width, ev.height);
                        bar_rebuild = 1;
                        bar_dirty = 1;
                    }
                }
            } else {
                mw_widget_t *ch = shell_widget_event(&g_bar_widgets, &ev);
                if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                    ev.type == METEORIT_EVENT_MOUSE_BUTTON)
                    shell_update_cursor(bar_win, &g_bar_cursor,
                                        &g_bar_widgets, ev.x, ev.y);
                if (ch && (ch->changed & MW_CH_CLICK)) {
                    if (ch->id == 1) {
                        if (g_menu_win)
                            shell_close_menu();
                        else
                            (void)shell_open_menu(dpy, font, g_screen_w,
                                                  g_screen_h, g_shell_bar_h);
                    } else if (ch->id >= SHELL_TB_ID_BASE &&
                               ch->id < SHELL_TB_ID_BASE + g_tb_visible &&
                               ch->id - SHELL_TB_ID_BASE < g_tb_count) {
                        shell_tb_click(g_tb_wins[ch->id -
                                                 SHELL_TB_ID_BASE].sid);
                        (void)shell_tb_refresh();
                        bar_rebuild = 1;
                        bar_dirty = 1;
                    }
                    if (ch->id == 1)
                        bar_dirty = 1;
                }
            }
        }
        if (g_menu_win) {
            while (meteorit_window_poll_event(g_menu_win, &ev)) {
                if (ev.type == METEORIT_EVENT_CLOSE) {
                    shell_close_menu();
                    break;
                } else {
                    mw_widget_t *ch = shell_widget_event(&g_menu_widgets, &ev);
                    if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                        ev.type == METEORIT_EVENT_MOUSE_BUTTON)
                        shell_update_cursor(g_menu_win, &g_menu_cursor,
                                            &g_menu_widgets, ev.x, ev.y);
                    if (ev.type == METEORIT_EVENT_MOUSE_MOVE && g_menu_ctx) {
                        MeteoritSurface *mws =
                            meteorit_window_surface(g_menu_win);
                        if (mws && mws->pixels) {
                            shell_paint_menu(g_menu_ctx, font, mws);
                            (void)meteorit_window_present(g_menu_win,
                                                          g_menu_frame++);
                        }
                    }
                    if (ch && (ch->changed & MW_CH_CLICK)) {
                        if (ch->id >= 2000 &&
                            ch->id < 2000 + SHELL_CLASSIC_ITEMS) {
                            shell_classic_action(dpy, font, g_screen_w,
                                                 g_screen_h, g_shell_bar_h,
                                                 ch->id - 2000);
                        } else if (ch->id == 2011) {
                            shell_close_menu();
                            shell_launch("@shutdown");
                        }
                    }
                }
            }
        }
        if (g_sub_win) {
            while (meteorit_window_poll_event(g_sub_win, &ev)) {
                if (ev.type == METEORIT_EVENT_CLOSE) {
                    shell_close_menu();
                    break;
                } else {
                    mw_widget_t *ch = shell_widget_event(&g_sub_widgets, &ev);
                    if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                        ev.type == METEORIT_EVENT_MOUSE_BUTTON)
                        shell_update_cursor(g_sub_win, &g_sub_cursor,
                                            &g_sub_widgets, ev.x, ev.y);
                    if (ev.type == METEORIT_EVENT_MOUSE_MOVE && g_sub_ctx) {
                        MeteoritSurface *sws =
                            meteorit_window_surface(g_sub_win);
                        if (sws && sws->pixels) {
                            shell_paint_submenu(g_sub_ctx, font, sws);
                            (void)meteorit_window_present(g_sub_win,
                                                          g_sub_frame++);
                        }
                    }
                    if (ch && (ch->changed & MW_CH_CLICK) &&
                        ch->id >= 4000 &&
                        ch->id < 4000 + (int)g_item_count) {
                        int row = ch->id - 4000;
                        char exec[SHELL_ITEM_EXEC];
                        sh_copy(exec, sizeof(exec), g_items[row].exec);
                        shell_close_menu();
                        shell_launch(exec);
                        break;
                    }
                }
            }
        }
        {
            unsigned now = delta_uptime_ms();
            /* GFX-shell: автоматически подстраиваться под смену разрешения
             * (host-resize, set-resolution, meteorit_set_mode). */
            if (now - last_mode_ms >= 250u) {
                MeteoritDisplayInfo cur;
                last_mode_ms = now;
                if (meteorit_get_display_info(dpy, &cur) == 0 &&
                    cur.width && cur.height && cur.bpp == 32u &&
                    ((int)cur.width != g_screen_w ||
                     (int)cur.height != g_screen_h)) {
                    int nw = (int)cur.width;
                    int nh = (int)cur.height;
                    int nbar = SHELL_BAR_H;
                    if ((unsigned)nbar > cur.height)
                        nbar = (int)cur.height;
                    if (nbar < 1)
                        nbar = 1;
                    if (meteorit_window_set_rect(bar_win, 0, nh - nbar,
                                                 (unsigned)nw,
                                                 (unsigned)nbar) == 0) {
                        g_screen_w = nw;
                        g_screen_h = nh;
                        g_shell_bar_h = nbar;
                        shell_close_menu();
                        bar_rebuild = 1;
                        bar_dirty = 1;
                        delta_serial_print("METEORIT-SHELL: resize\n");
                    }
                }
            }
            if (now - last_tb_ms >= 250u) {
                last_tb_ms = now;
                if (shell_tb_refresh()) {
                    bar_rebuild = 1;
                    bar_dirty = 1;
                }
            }
            if (now - last_tick >= 1000u) {
                last_tick = now;
                shell_make_clock(clock, sizeof(clock));
                bar_dirty = 1;
            }
            if (bar_dirty) {
                ws = meteorit_window_surface(bar_win);
                if (shell_sync_surface(bar_win, ctx, &ds) == 0 &&
                    ws && ws->pixels)
                    shell_draw_taskbar(ctx, font, ws, clock, bar_rebuild);
                bar_rebuild = 0;
                (void)meteorit_window_present(bar_win, frame++);
            }
        }
        (void)delta_ipc_wait(MCL_IPC_EVENT_TYPE, 250u);
    }
    }
    shell_close_menu();
    if (font)
        dglFontFree(font);
    dglDestroyContext(ctx);
    dglMakeCurrent(0);
    meteorit_window_destroy(bar_win);
    meteorit_shutdown(dpy);
    delta_serial_print("METEORIT-SHELL: QUIT\n");
    return 0;
}
