/* programs/meteorit-power-dialog/main.c — системно-модальный диалог
 * завершения работы DeltaOS в классическом стиле 95/98. Это полноценное
 * окно-процесс; содержимое построено только на виджетах meterorit-widgets. */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "meterorit_widgets.h"
#include "meteorit_lang.h"

#define PD_W 300
#define PD_H 172

#define PD_ID_RADIO_SHUTDOWN 1
#define PD_ID_RADIO_RESTART  2
#define PD_ID_OK             3
#define PD_ID_CANCEL         4
#define PD_ID_HELP           5
#define PD_ID_QUESTION       10
#define PD_ID_ICON           11

static MeteoritDisplay *g_dpy;
static MeteoritWindow *g_win;
static DGLContext *g_dgl;
static DGLFont *g_font;
static mg_theme_t g_theme;
static mg_canvas_t g_cv;
static mw_context_t g_ctx;
static int g_win_w = PD_W;
static int g_win_h = PD_H;
static unsigned g_frame;
static int g_running = 1;
static int g_cursor_shape = MW_CURSOR_ARROW;

static void pd_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0u;
    if (!dst || !cap)
        return;
    while (src && *src && i + 1u < cap)
        dst[i++] = *src++;
    dst[i] = '\0';
}

static void pd_build_ui(void)
{
    mw_widget_t *w;
    int btn_w = 75, btn_gap = 8;
    int bx = (PD_W - (3 * btn_w + 2 * btn_gap)) / 2;
    mw_ctx_init(&g_ctx, &g_theme);
    mw_ctx_set_metrics(&g_ctx, 12, 22);

    w = mw_add(&g_ctx, MW_IMAGE, PD_ID_ICON, 16, 14, 32, 32);
    if (w) {
        mw_set_image(w, "/system/resources/icons/MyComputer.png");
        w->style = MW_IMAGE_FIT;
    }
    w = mw_add(&g_ctx, MW_STATIC, PD_ID_QUESTION, 60, 16, PD_W - 76, 22);
    if (w)
        mw_set_text(w, ml_get("power_question",
                              "Are you sure you want to:"));

    w = mw_add(&g_ctx, MW_RADIO, PD_ID_RADIO_SHUTDOWN, 60, 54,
               PD_W - 76, 22);
    if (w) {
        mw_set_text(w, ml_get("power_shutdown",
                              "Shut down the computer?"));
        w->checked = 1;
        w->group = 1;
    }
    w = mw_add(&g_ctx, MW_RADIO, PD_ID_RADIO_RESTART, 60, 80,
               PD_W - 76, 22);
    if (w) {
        mw_set_text(w, ml_get("power_restart", "Restart the computer?"));
        w->checked = 0;
        w->group = 1;
    }

    w = mw_add(&g_ctx, MW_BUTTON, PD_ID_OK, bx, PD_H - 14 - 24,
               btn_w, 24);
    if (w)
        mw_set_text(w, ml_get("power_ok", "Yes"));
    w = mw_add(&g_ctx, MW_BUTTON, PD_ID_CANCEL,
               bx + btn_w + btn_gap, PD_H - 14 - 24, btn_w, 24);
    if (w)
        mw_set_text(w, ml_get("power_cancel", "No"));
    w = mw_add(&g_ctx, MW_BUTTON, PD_ID_HELP,
               bx + 2 * (btn_w + btn_gap), PD_H - 14 - 24, btn_w, 24);
    if (w)
        mw_set_text(w, ml_get("power_help", "Help"));
    mw_set_focus(&g_ctx, PD_ID_OK);
}

static int pd_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    if (!g_win || !g_dgl)
        return -1;
    s = meteorit_window_surface(g_win);
    if (!s || !s->pixels || s->width <= 0 || s->height <= 0)
        return -1;
    if (g_cv.pixels == s->pixels && g_cv.width == s->width &&
        g_cv.height == s->height && g_cv.pitch == s->pitch &&
        g_cv.format == s->format)
        return 0;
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

static mw_widget_t *pd_widget_event(const MeteoritEvent *ev)
{
    mw_input_t in;
    unsigned i;
    if (!ev)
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
        if (!ev->pressed)
            return 0;
        in.type = MW_EV_KEY;
        in.key = ev->key;
        in.mods = ev->mods;
    } else if (ev->type == METEORIT_EVENT_TEXT) {
        in.type = MW_EV_TEXT;
        in.codepoint = ev->codepoint
                           ? ev->codepoint
                           : (uint32_t)(unsigned char)ev->text[0];
        in.mods = ev->mods;
    } else {
        return 0;
    }
    return mw_ctx_event(&g_ctx, &in);
}

static void pd_draw(void)
{
    if (pd_sync_surface() != 0)
        return;
    dglMakeCurrent(g_dgl);
    mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, g_theme.window_bg);
    mw_ctx_draw(&g_ctx, &g_cv);
    (void)meteorit_window_present(g_win, g_frame++);
}

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    int redraw = 1;
    (void)drive;

    ml_init();
    if (meteorit_init(&g_dpy) != 0 || !g_dpy ||
        meteorit_get_display_info(g_dpy, &di) != 0 ||
        di.width == 0u || di.height == 0u || di.bpp != 32u) {
        delta_serial_print("METEORIT-POWER: FAIL no display\n");
        if (g_dpy)
            meteorit_shutdown(g_dpy);
        return 1;
    }

    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED | METEORIT_WINDOW_MODAL;
    wd.width = PD_W;
    wd.height = PD_H;
    wd.x = (int)((di.width > PD_W) ? (di.width - PD_W) / 2u : 0u);
    wd.y = (int)((di.height > PD_H) ? (di.height - PD_H) / 2u : 0u);
    pd_copy(wd.title, (unsigned)sizeof(wd.title),
            ml_get("power_title", "Shut Down DeltaOS"));
    wd.buttons = METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("METEORIT-POWER: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win,
        ml_get("power_title", "Shut Down DeltaOS"));

    {
        MeteoritSurface *s = meteorit_window_surface(g_win);
        dgl_surface_t ds;
        if (!s || !s->pixels || s->width <= 0 || s->height <= 0) {
            delta_serial_print("METEORIT-POWER: FAIL surface\n");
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
            delta_serial_print("METEORIT-POWER: FAIL dgl\n");
            meteorit_window_destroy(g_win);
            meteorit_shutdown(g_dpy);
            return 1;
        }
        mg_prepare_2d(g_dgl, s->width, s->height);
        g_font = mg_font_create_default();
        if (!g_font) {
            delta_serial_print("METEORIT-POWER: FAIL font\n");
            dglDestroyContext(g_dgl);
            meteorit_window_destroy(g_win);
            meteorit_shutdown(g_dpy);
            return 1;
        }
        mg_theme_init_default(&g_theme);
        mg_canvas_init(&g_cv, g_dgl, g_font, s->pixels, s->width,
                       s->height, s->pitch, s->format);
        g_win_w = s->width;
        g_win_h = s->height;
    }

    pd_build_ui();
    delta_serial_print("METEORIT-POWER: READY\n");

    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE ||
                (ev.type == METEORIT_EVENT_KEY && ev.pressed &&
                 (ev.key == 1 || ev.key == 27)) ||
                (ev.type == METEORIT_EVENT_TEXT && ev.codepoint == 27u)) {
                g_running = 0;
                continue;
            }
            if (ev.type == METEORIT_EVENT_CONFIGURE)
                continue;
            {
                mw_widget_t *ch = pd_widget_event(&ev);
                if (ev.type == METEORIT_EVENT_MOUSE_MOVE ||
                    ev.type == METEORIT_EVENT_MOUSE_BUTTON) {
                    int shape = mw_cursor_at(&g_ctx, ev.x, ev.y);
                    if (shape != g_cursor_shape) {
                        g_cursor_shape = shape;
                        (void)meteorit_window_set_cursor(g_win,
                                                         (unsigned)shape);
                    }
                }
                if (ch && (ch->changed & MW_CH_CLICK)) {
                    if (ch->id == PD_ID_OK) {
                        mw_widget_t *rs = mw_find(&g_ctx,
                                                  PD_ID_RADIO_RESTART);
                        int action = (rs && rs->checked) ? 1 : 0;
                        delta_serial_print(action ? "METEORIT-POWER: REBOOT\n"
                                                  : "METEORIT-POWER: SHUTDOWN\n");
                        (void)delta_power(action);
                        g_running = 0;
                    } else if (ch->id == PD_ID_CANCEL) {
                        g_running = 0;
                    } else if (ch->id == PD_ID_HELP) {
                        mw_widget_t *q = mw_find(&g_ctx, PD_ID_QUESTION);
                        if (q)
                            mw_set_text(q, ml_get("power_help_text",
                                "Select Shut down or Restart, then press OK."));
                    }
                }
            }
            redraw = 1;
        }
        if (redraw) {
            pd_draw();
            redraw = 0;
        }
        if (!got)
            delta_sleep_idle(16);
    }

    delta_serial_print("METEORIT-POWER: QUIT\n");
    mw_ctx_free_images(&g_ctx);
    if (g_font)
        dglFontFree(g_font);
    if (g_dgl)
        dglDestroyContext(g_dgl);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    return 0;
}
