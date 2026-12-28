/* programs/delta_removable_devices/main.c — виджет съёмных устройств DeltaOS.
 * Показывает только съёмные накопители и оптические приводы; для них
 * доступно размонтирование (съёмный носитель) или извлечение диска
 * (CD/DVD). Несъёмные диски в список не попадают. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"

#define RD_W 360
#define RD_H 244
#define RD_MAX_DEVICES 10

#define RD_ID_LIST   1
#define RD_ID_STATUS 2
#define RD_ID_ACTION 3
#define RD_ID_RELOAD 4
#define RD_ID_CLOSE  5

static MeteoritDisplay *g_dpy;
static MeteoritWindow *g_win;
static DGLContext *g_dgl;
static DGLFont *g_font;
static mg_theme_t g_theme;
static mg_canvas_t g_cv;
static mw_context_t g_ctx;
static int g_win_w = RD_W;
static int g_win_h = RD_H;
static unsigned g_frame;
static int g_running = 1;
static int g_cursor_shape = MW_CURSOR_ARROW;

static mw_item_t g_items[RD_MAX_DEVICES];
static unsigned g_drives[RD_MAX_DEVICES];
static int g_ejectable[RD_MAX_DEVICES];
static int g_device_count;
static uint32_t g_list_hash;
static uint32_t g_next_scan_ms;

static void rd_set_status(const char *text);
static void rd_update_action_button(void);

static void rd_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0u;
    if (!dst || !cap) return;
    while (src && *src && i + 1u < cap) dst[i++] = *src++;
    dst[i] = '\0';
}

static void rd_append(char *dst, unsigned cap, const char *src)
{
    unsigned n = 0u;
    if (!dst || !cap) return;
    while (dst[n]) n++;
    while (src && *src && n + 1u < cap) dst[n++] = *src++;
    dst[n] = '\0';
}

static void rd_copy_model(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0u;
    if (!dst || !cap) return;
    while (src && *src && i + 1u < cap) {
        char c = *src++;
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        dst[i++] = c;
    }
    dst[i] = '\0';
}

static void rd_build_ui(void)
{
    mw_widget_t *w;

    mw_ctx_free_images(&g_ctx);
    mw_ctx_init(&g_ctx, &g_theme);
    mw_ctx_set_metrics(&g_ctx, 8, 16);

    w = mw_add(&g_ctx, MW_STATIC, 20, 12, 10, RD_W - 24, 18);
    if (w) mw_set_text(w, "Removable devices:");

    w = mw_add(&g_ctx, MW_LISTBOX, RD_ID_LIST, 12, 32,
               RD_W - 24, 132);
    if (w) mw_set_items(w, g_items, g_device_count, RD_MAX_DEVICES);

    w = mw_add(&g_ctx, MW_STATIC, RD_ID_STATUS, 12, 170,
               RD_W - 24, 18);
    if (w) mw_set_text(w, g_device_count ? "" : "No removable devices found.");

    w = mw_add(&g_ctx, MW_BUTTON, RD_ID_ACTION, 12, RD_H - 42, 128, 30);
    if (w) mw_set_text(w, "Eject / Unmount");
    w = mw_add(&g_ctx, MW_BUTTON, RD_ID_RELOAD, 148, RD_H - 42, 96, 30);
    if (w) mw_set_text(w, "Refresh");
    w = mw_add(&g_ctx, MW_BUTTON, RD_ID_CLOSE, 252, RD_H - 42, 96, 30);
    if (w) mw_set_text(w, "Close");
    rd_update_action_button();
}

static void rd_set_status(const char *text)
{
    mw_widget_t *w = mw_find(&g_ctx, RD_ID_STATUS);
    if (w) mw_set_text(w, text ? text : "");
}

static void rd_update_action_button(void)
{
    mw_widget_t *list = mw_find(&g_ctx, RD_ID_LIST);
    mw_widget_t *btn = mw_find(&g_ctx, RD_ID_ACTION);
    int sel = (list && list->selected >= 0) ? list->selected : -1;
    if (!btn) return;
    if (sel >= 0 && sel < g_device_count) {
        mw_set_text(btn, g_ejectable[sel] ? "Eject Disc" : "Unmount");
        btn->flags &= ~MW_F_DISABLED;
    } else {
        mw_set_text(btn, "Eject / Unmount");
        btn->flags |= MW_F_DISABLED;
    }
}

static void rd_refresh_list(int force)
{
    struct sys_disk_info di;
    mw_item_t next[RD_MAX_DEVICES];
    unsigned next_drives[RD_MAX_DEVICES];
    int next_eject[RD_MAX_DEVICES];
    int n = 0;
    int i;
    uint32_t h = 2166136261u;

    for (i = 0; i < (int)RD_MAX_DEVICES; i++) {
        mw_item_init(&next[i], "", "", 0);
        next_drives[i] = 0;
        next_eject[i] = 0;
    }
    for (i = 0; i < 32; i++) {
        if (!delta_disk_stats((unsigned)i, &di)) break;
        if (!di.present) continue;
        if (!di.removable && !di.ejectable) continue;
        if (n >= RD_MAX_DEVICES) break;
        if (di.kind == BLOCK_KIND_ATAPI)
            rd_copy(next[n].label, sizeof(next[n].label), "CD/DVD ");
        else if (di.kind == BLOCK_KIND_FLOPPY)
            rd_copy(next[n].label, sizeof(next[n].label), "Floppy ");
        else
            rd_copy(next[n].label, sizeof(next[n].label), "Disk ");
        rd_append(next[n].label, sizeof(next[n].label), di.name);
        if (di.label[0]) {
            rd_append(next[n].label, sizeof(next[n].label), " - ");
            rd_copy_model(next[n].detail, sizeof(next[n].detail), di.model);
        } else {
            rd_copy_model(next[n].detail, sizeof(next[n].detail), di.model);
        }
        next_drives[n] = di.drive;
        next_eject[n] = (int)(di.ejectable ? 1u : 0u);
        {
            const char *p = next[n].label;
            while (*p) { h ^= (unsigned char)*p++; h *= 16777619u; }
        }
        h ^= di.drive;
        h *= 16777619u;
        h ^= (uint32_t)di.ejectable;
        h *= 16777619u;
        n++;
    }
    if (!force && n == g_device_count && h == g_list_hash)
        return;
    g_list_hash = h;
    g_device_count = n;
    for (i = 0; i < RD_MAX_DEVICES; i++) {
        g_items[i] = next[i];
        g_drives[i] = next_drives[i];
        g_ejectable[i] = next_eject[i];
    }
    {
        mw_widget_t *list = mw_find(&g_ctx, RD_ID_LIST);
        if (list) {
            mw_set_items(list, g_items, g_device_count, RD_MAX_DEVICES);
            list->selected = g_device_count ? 0 : -1;
        }
    }
    rd_set_status(g_device_count ? "" : "No removable devices found.");
    rd_update_action_button();
}

static int rd_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    if (!g_win || !g_dgl) return -1;
    s = meteorit_window_surface(g_win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0) return -1;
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
    (void)dglAttachSurface(g_dgl, &ds, 0);
    dglMakeCurrent(g_dgl);
    mg_canvas_set_context(&g_cv, g_dgl, g_font, s->pixels,
                          s->width, s->height, s->pitch, s->format);
    g_win_w = s->width;
    g_win_h = s->height;
    mg_prepare_2d(g_dgl, s->width, s->height);
    return 0;
}

static mw_widget_t *rd_widget_event(const MeteoritEvent *ev)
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

static void rd_draw(void)
{
    if (rd_sync_surface() != 0) return;
    dglMakeCurrent(g_dgl);
    mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, g_theme.window_bg);
    mw_ctx_draw(&g_ctx, &g_cv);
    (void)meteorit_window_present(g_win, g_frame++);
}

static void rd_do_action(void)
{
    mw_widget_t *list = mw_find(&g_ctx, RD_ID_LIST);
    int sel = (list && list->selected >= 0) ? list->selected : -1;
    unsigned drive;

    if (sel < 0 || sel >= g_device_count) {
        rd_set_status("Select a removable device.");
        return;
    }
    drive = g_drives[sel];
    if (delta_block_eject(drive) != 0) {
        rd_set_status("Cannot remove device: busy or not removable.");
        return;
    }
    rd_set_status(g_ejectable[sel] ? "Disc ejected." : "Device unmounted.");
    (void)delta_block_rescan();
    rd_refresh_list(1);
}

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    int redraw = 1;
    (void)drive;

    if (meteorit_init(&g_dpy) != 0 || !g_dpy ||
        meteorit_get_display_info(g_dpy, &di) != 0 ||
        di.width == 0u || di.height == 0u || di.bpp != 32u) {
        delta_serial_print("DELTA-REMOVABLE: FAIL no display\n");
        if (g_dpy) meteorit_shutdown(g_dpy);
        return 1;
    }
    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED;
    wd.width = RD_W;
    wd.height = RD_H;
    wd.x = (int)((di.width > RD_W) ? (di.width - RD_W) / 2u : 0u);
    wd.y = (int)((di.height > RD_H) ? (di.height - RD_H) / 2u : 0u);
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_CLOSE;
    rd_copy(wd.title, sizeof(wd.title), "Removable Devices");
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("DELTA-REMOVABLE: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win, "Removable Devices");
    {
        MeteoritSurface *s = meteorit_window_surface(g_win);
        dgl_surface_t ds;
        if (!s || !s->pixels || s->width <= 0 || s->height <= 0) {
            delta_serial_print("DELTA-REMOVABLE: FAIL surface\n");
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
            delta_serial_print("DELTA-REMOVABLE: FAIL dgl\n");
            meteorit_window_destroy(g_win);
            meteorit_shutdown(g_dpy);
            return 1;
        }
        mg_prepare_2d(g_dgl, s->width, s->height);
        g_font = mg_font_create_default();
        if (!g_font) {
            delta_serial_print("DELTA-REMOVABLE: FAIL font\n");
            dglDestroyContext(g_dgl);
            meteorit_window_destroy(g_win);
            meteorit_shutdown(g_dpy);
            return 1;
        }
        (void)dglFontLoadTrueType(g_font,
                                  "/system/resources/fonts/OpenSans-Regular.ttf",
                                  13);
        mg_theme_init_default(&g_theme);
        mg_canvas_init(&g_cv, g_dgl, g_font, s->pixels, s->width,
                       s->height, s->pitch, s->format);
        g_win_w = s->width;
        g_win_h = s->height;
    }
    (void)delta_block_rescan();
    rd_refresh_list(1);
    rd_build_ui();
    rd_refresh_list(1);
    delta_serial_print("DELTA-REMOVABLE: READY\n");
    g_next_scan_ms = delta_uptime_ms() + 700u;

    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        uint32_t now = delta_uptime_ms();
        if ((int32_t)(now - g_next_scan_ms) >= 0) {
            g_next_scan_ms = now + 700u;
            (void)delta_block_rescan();
            rd_refresh_list(0);
            redraw = 1;
        }
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                g_running = 0;
                continue;
            }
            if (ev.type == METEORIT_EVENT_CONFIGURE) {
                if (rd_sync_surface() == 0) {
                    g_win_w = g_cv.width;
                    g_win_h = g_cv.height;
                    rd_build_ui();
                    rd_refresh_list(1);
                    redraw = 1;
                }
                continue;
            }
            if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
                int shape = mw_cursor_at(&g_ctx, ev.x, ev.y);
                if (shape != g_cursor_shape) {
                    g_cursor_shape = shape;
                    (void)meteorit_window_set_cursor(g_win,
                                                     (unsigned)shape);
                }
            }
            {
                mw_widget_t *ch = rd_widget_event(&ev);
                if (ch) {
                    redraw = 1;
                    if (ch->id == RD_ID_ACTION &&
                        (ch->changed & MW_CH_CLICK))
                        rd_do_action();
                    else if (ch->id == RD_ID_RELOAD &&
                             (ch->changed & MW_CH_CLICK)) {
                        (void)delta_block_rescan();
                        rd_refresh_list(1);
                    } else if (ch->id == RD_ID_CLOSE &&
                               (ch->changed & MW_CH_CLICK)) {
                        g_running = 0;
                    } else if (ch->id == RD_ID_LIST &&
                               (ch->changed & MW_CH_SELECT)) {
                        rd_set_status("");
                        rd_update_action_button();
                    }
                }
            }
        }
        if (redraw) {
            rd_draw();
            redraw = 0;
        }
        if (!got) delta_sleep_idle(16);
    }
    delta_serial_print("DELTA-REMOVABLE: QUIT\n");
    mw_ctx_free_images(&g_ctx);
    if (g_font) dglFontFree(g_font);
    if (g_dgl) dglDestroyContext(g_dgl);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    return 0;
}
