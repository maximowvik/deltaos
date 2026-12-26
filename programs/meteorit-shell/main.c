/* programs/meteorit-shell/main.c — внешний клиент shell-UI DeltaOS.
 *
 * Минимальный срез пункта 5.1: taskbar, часы и меню «Пуск» как обычное
 * клиентское окно Meteorit SDK. Запускается при `meteoritd --external-shell`;
 * встроенный shell-UI сервера при этом отключён. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "meteorit_gui.h"

#define SHELL_BAR_H       36
#define SHELL_START_W     58
#define SHELL_START_GAP   3
#define SHELL_MENU_W      232
#define SHELL_MENU_ROW_H  22
#define SHELL_MENU_PAD    4
#define SHELL_MAX_ITEMS   8
#define SHELL_ITEM_LABEL  24
#define SHELL_ITEM_EXEC   112

typedef struct shell_item {
    char label[SHELL_ITEM_LABEL];
    char exec[SHELL_ITEM_EXEC];
} shell_item_t;

static shell_item_t g_items[SHELL_MAX_ITEMS];
static unsigned g_item_count;

static MeteoritWindow *g_menu_win;
static DGLContext *g_menu_ctx;
static unsigned g_menu_frame;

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

static int sh_key_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void shell_add_item(const char *label, const char *exec)
{
    shell_item_t *it;
    if (!label || !label[0] || !exec || !exec[0] ||
        g_item_count >= SHELL_MAX_ITEMS)
        return;
    it = &g_items[g_item_count++];
    sh_copy(it->label, sizeof(it->label), label);
    sh_copy(it->exec, sizeof(it->exec), exec);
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
            char buf[512];
            char exec[SHELL_ITEM_EXEC];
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
            exec[0] = '\0';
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
                            if (sh_key_eq(key, "exec") && val[0]) {
                                unsigned vl = 0u;
                                while (val[vl]) vl++;
                                if (vl >= 2u && val[0] == '"' &&
                                    val[vl - 1u] == '"') {
                                    val[vl - 1u] = '\0';
                                    val++;
                                }
                                sh_copy(exec, sizeof(exec), val);
                            }
                        }
                    }
                    if (next >= end || !*next)
                        break;
                    p = next + 1;
                }
            }
            if (exec[0])
                shell_add_item(label, exec);
        }
    }
    if (g_item_count == 0u) {
        shell_add_item("DeltaTerminal", "/system/bin/cmd.elf");
        shell_add_item("btop", "/system/bin/cmd.elf --open=/programs/btop.elf");
        shell_add_item("glcube", "/programs/windows_gl_cube.elf");
        shell_add_item("nano", "/system/bin/cmd.elf --open=/programs/nano.elf");
        shell_add_item("mc", "/system/bin/cmd.elf --open=/programs/mc.elf");
    }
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
    out[0] = '-';
    out[1] = '-';
    out[2] = ':';
    out[3] = '-';
    out[4] = '-';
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

static void shell_draw_taskbar(DGLContext *ctx, DGLFont *font, int w, int h,
                               const char *clock)
{
    mg_canvas_t cv;
    int fh, ty, cw = 76, cx;
    if (!ctx || !font || w <= 0 || h <= 0)
        return;
    mg_canvas_init(&cv, ctx, font, 0, w, h, 0, 0);
    dglMakeCurrent(ctx);
    mg_fill_rect(&cv, 0, 0, w, h, 0xFFC0C0C0u);
    mg_fill_rect(&cv, 0, 0, w, 2, 0xFFFFFFFFu);
    mg_fill_rect(&cv, 0, 2, w, 1, 0xFF808080u);
    mg_draw_button(&cv, 2, SHELL_START_GAP, SHELL_START_W,
                   h - SHELL_START_GAP * 2, "Start",
                   0xFFC0C0C0u, 0xFF000000u, 0, 10);
    fh = dglFontCellH(font);
    if (fh <= 0)
        fh = 16;
    if (w < cw + 4)
        cw = w - 4;
    if (cw < 32)
        cw = 32;
    cx = w - cw;
    mg_draw_bevel(&cv, cx, SHELL_START_GAP, cw, h - SHELL_START_GAP * 2,
                  0xFFC0C0C0u, 1);
    ty = SHELL_START_GAP + ((h - SHELL_START_GAP * 2) - fh) / 2;
    if (ty < 0)
        ty = 0;
    mg_draw_text(&cv, cx + 8, ty, clock, 0xFF000000u,
                 0xFFC0C0C0u, 8);
}

static void shell_draw_menu(DGLContext *ctx, DGLFont *font, int w, int h)
{
    mg_canvas_t cv;
    int fh, y;
    if (!ctx || !font || w <= 0 || h <= 0)
        return;
    mg_canvas_init(&cv, ctx, font, 0, w, h, 0, 0);
    dglMakeCurrent(ctx);
    mg_fill_rect(&cv, 0, 0, w, h, 0xFFC0C0C0u);
    mg_fill_rect(&cv, 0, 0, w, 1, 0xFF000000u);
    mg_fill_rect(&cv, 0, h - 1, w, 1, 0xFF000000u);
    mg_fill_rect(&cv, 0, 0, 1, h, 0xFF000000u);
    mg_fill_rect(&cv, w - 1, 0, 1, h, 0xFF000000u);
    fh = dglFontCellH(font);
    if (fh <= 0)
        fh = 16;
    y = SHELL_MENU_PAD;
    for (unsigned i = 0u; i < g_item_count; i++) {
        int ty = y + (SHELL_MENU_ROW_H - fh) / 2;
        if (ty < y)
            ty = y;
        mg_draw_text(&cv, 8, ty, g_items[i].label, 0xFF000000u,
                     0xFFC0C0C0u, SHELL_ITEM_LABEL - 1);
        y += SHELL_MENU_ROW_H;
    }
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
    wd.flags = 0u; /* shell-панель недекорированная */
    wd.buttons = 0u;
    sh_copy(wd.title, sizeof(wd.title), title);
    if (meteorit_window_create(dpy, &wd, &win) != 0)
        return 0;
    return win;
}

static void shell_close_menu(void)
{
    if (g_menu_ctx) {
        dglDestroyContext(g_menu_ctx);
        g_menu_ctx = 0;
        dglMakeCurrent(0);
    }
    if (g_menu_win) {
        meteorit_window_destroy(g_menu_win);
        g_menu_win = 0;
    }
}

static int shell_open_menu(MeteoritDisplay *dpy, DGLFont *font,
                           int screen_w, int screen_h, int bar_h)
{
    unsigned mw = SHELL_MENU_W;
    unsigned mh = g_item_count * SHELL_MENU_ROW_H + SHELL_MENU_PAD * 2u;
    int mx = 2;
    int my;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    if (!dpy || !font || g_item_count == 0u)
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
    g_menu_ctx = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!g_menu_ctx) {
        shell_close_menu();
        return -1;
    }
    dglMakeCurrent(g_menu_ctx);
    shell_draw_menu(g_menu_ctx, font, ws->width, ws->height);
    (void)meteorit_window_present(g_menu_win, g_menu_frame++);
    return 0;
}

static void shell_launch(const char *line)
{
    char saved[160];
    char token[96];
    char argbuf[160];
    const char *p = line;
    unsigned n = 0u, an = 0u;
    if (!line || !*line)
        return;
    while (*p == ' ' || *p == '\t')
        p++;
    while (*p && *p != ' ' && *p != '\t' && n + 1u < sizeof(token))
        token[n++] = *p++;
    token[n] = '\0';
    while (*p == ' ' || *p == '\t')
        p++;
    while (*p && an + 1u < sizeof(argbuf))
        argbuf[an++] = *p++;
    argbuf[an] = '\0';
    if (!n)
        return;
    saved[0] = '\0';
    n = delta_prog_args(saved, (unsigned)sizeof(saved) - 1u);
    if (n >= sizeof(saved))
        n = (unsigned)sizeof(saved) - 1u;
    saved[n] = '\0';
    (void)delta_set_prog_args(argbuf);
    (void)delta_spawn(token, 0u);
    (void)delta_set_prog_args(saved);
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
    int bar_h = SHELL_BAR_H;
    int running = 1;
    (void)drive;

    shell_load_items();
    if (meteorit_init(&dpy) != 0 || !dpy ||
        meteorit_get_display_info(dpy, &di) != 0 ||
        di.width == 0u || di.height == 0u || di.bpp != 32u) {
        delta_serial_print("METEORIT-SHELL: FAIL no display\n");
        if (dpy)
            meteorit_shutdown(dpy);
        return 1;
    }
    if ((unsigned)bar_h > di.height)
        bar_h = (int)di.height;
    bar_win = shell_create_window(dpy, 0, (int)di.height - bar_h,
                                  di.width, (unsigned)bar_h, "meteorit-shell");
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
    ctx = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!ctx) {
        meteorit_window_destroy(bar_win);
        meteorit_shutdown(dpy);
        return 1;
    }
    dglMakeCurrent(ctx);
    font = dglFontLoadBuiltin(0);
    if (font) {
        (void)dglFontLoadFile(font, "/system/fonts/latin.dfnt");
        (void)dglFontLoadFile(font, "/system/fonts/cyrillic.dfnt");
        (void)dglFontLoadFile(font, "/system/fonts/symbols.dfnt");
        (void)dglFontLoadFile(font, "/system/fonts/emoji.dfnt");
        dglBindFont(font);
    }
    shell_make_clock(clock, sizeof(clock));
    if (shell_sync_surface(bar_win, ctx, &ds) == 0)
        shell_draw_taskbar(ctx, font, ws->width, ws->height, clock);
    (void)meteorit_window_present(bar_win, frame++);
    delta_serial_print("METEORIT-SHELL: READY\n");
    last_tick = delta_uptime_ms();
    while (running) {
        MeteoritEvent ev;
        while (meteorit_window_poll_event(bar_win, &ev)) {
            if (ev.type == METEORIT_EVENT_CLOSE ||
                (ev.type == METEORIT_EVENT_KEY && ev.pressed &&
                 (ev.key == 1 || ev.key == 27)) ||
                (ev.type == METEORIT_EVENT_TEXT && ev.codepoint == 27u)) {
                running = 0;
            } else if (ev.type == METEORIT_EVENT_MOUSE_BUTTON &&
                       ev.pressed && ev.button == 1 && ev.x >= 0 &&
                       ev.x < 70 && ev.y >= 0 && ev.y < bar_h) {
                if (g_menu_win)
                    shell_close_menu();
                else
                    (void)shell_open_menu(dpy, font, (int)di.width,
                                          (int)di.height, bar_h);
            }
        }
        if (g_menu_win) {
            while (meteorit_window_poll_event(g_menu_win, &ev)) {
                if (ev.type == METEORIT_EVENT_CLOSE ||
                    (ev.type == METEORIT_EVENT_KEY && ev.pressed &&
                     ev.key == 27) ||
                    (ev.type == METEORIT_EVENT_TEXT && ev.codepoint == 27u)) {
                    shell_close_menu();
                    break;
                } else if (ev.type == METEORIT_EVENT_MOUSE_BUTTON &&
                           ev.pressed && ev.button == 1) {
                    int row = -1;
                    if (ev.y >= SHELL_MENU_PAD)
                        row = (ev.y - SHELL_MENU_PAD) / SHELL_MENU_ROW_H;
                    if (row >= 0 && (unsigned)row < g_item_count) {
                        char exec[SHELL_ITEM_EXEC];
                        sh_copy(exec, sizeof(exec), g_items[row].exec);
                        shell_close_menu();
                        shell_launch(exec);
                    } else {
                        shell_close_menu();
                    }
                    break;
                }
            }
        }
        {
            unsigned now = delta_uptime_ms();
            if (now - last_tick >= 1000u) {
                last_tick = now;
                shell_make_clock(clock, sizeof(clock));
                if (shell_sync_surface(bar_win, ctx, &ds) == 0)
                    shell_draw_taskbar(ctx, font, ws->width, ws->height, clock);
                (void)meteorit_window_present(bar_win, frame++);
            }
        }
        (void)delta_ipc_wait(0u, 20u);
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
