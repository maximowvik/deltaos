/* programs/meteorit-sound/main.c — панель управления звуком DeltaOS.
 *
 * Управляет DeltaAudio Server через клиентский IPC-API:
 *   - профили обработки (обычный / игры / музыка / видео);
 *   - список физических устройств (вывод/вход) и громкость их маршрута;
 *   - захват звука с микрофона (APP_SINK/DEVICE_SOURCE) с индикатором уровня.
 *
 * Интерфейс построен на системной библиотеке виджетов meterorit-widgets.
 */
#include "libdelta.h"
#include "meteorit/meteorit.h"
#include "GL/dgl.h"
#include "meteorit_gui.h"
#include "meterorit_widgets.h"
#include "system/audio/delta_audio_client.h"

#define SND_TITLE "Звук - DeltaOS"
#define SND_ICON  "ControlPanel.png"
#define SND_MAX_W 640
#define SND_MAX_H 460
#define SND_MIN_W 560
#define SND_MIN_H 420

#define ID_TITLE    1
#define ID_PROFLBL  2
#define ID_PROF0    3
#define ID_PROF1    4
#define ID_PROF2    5
#define ID_PROF3    6
#define ID_DEVLBL   7
#define ID_DEVLIST  8
#define ID_VOLLBL   9
#define ID_TRACK    10
#define ID_VOLVAL   11
#define ID_CAP      12
#define ID_CAPVAL   13
#define ID_STATUS   14
#define ID_HINT     15

#define SND_CAP_FRAMES 480u

static MeteoritWindow *g_win;
static MeteoritDisplay *g_dpy;
static DGLContext *g_dgl;
static DGLFont *g_font;
static mg_canvas_t g_cv;
static mg_theme_t g_theme;
static mw_context_t g_ctx;

static int g_win_w;
static int g_win_h;
static int g_running = 1;
static unsigned g_frame;
static int g_redraw = 1;
static uint32_t g_last_cap_ms;

static mw_widget_t *g_w[32];
static mw_item_t g_dev_items[MAX_DEVICES];
static uint32_t g_dev_nodes[MAX_DEVICES];
static uint32_t g_dev_kinds[MAX_DEVICES];
static int g_dev_vol[MAX_DEVICES];
static int g_dev_count;
static int g_sel_dev = -1;
static uint32_t g_profile = AUDIO_PROFILE_DEFAULT;
static delta_audio_capture_stream_t *g_cap;
static int16_t g_cap_buf[SND_CAP_FRAMES];

static void snd_copy(char *dst, int cap, const char *src)
{
    int i = 0;
    if (!dst || cap <= 0) return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void snd_append(char *dst, int cap, int *pos, const char *src)
{
    int i = 0;
    if (!dst || !pos || !src) return;
    while (src[i] && *pos + 1 < cap) {
        dst[*pos] = src[i];
        i++;
        (*pos)++;
    }
    if (*pos < cap) dst[*pos] = '\0';
}

static void snd_int(char *dst, int cap, int *pos, int v)
{
    char tmp[16];
    unsigned n = 0u;
    if (v < 0) {
        if (*pos + 1 < cap) { dst[*pos] = '-'; (*pos)++; }
        v = -v;
    }
    if (v == 0) {
        tmp[n++] = '0';
    } else {
        while (v > 0 && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + v % 10);
            v /= 10;
        }
    }
    while (n > 0) {
        if (*pos + 1 >= cap) break;
        dst[(*pos)++] = tmp[--n];
    }
    if (*pos < cap) dst[*pos] = '\0';
}

static void snd_status(const char *text)
{
    if (g_w[ID_STATUS] && text)
        mw_set_text(g_w[ID_STATUS], text);
    g_redraw = 1;
}

static const char *snd_profile_name(uint32_t pr)
{
    switch (pr) {
    case AUDIO_PROFILE_GAMES: return "Игры";
    case AUDIO_PROFILE_MUSIC: return "Музыка";
    case AUDIO_PROFILE_VIDEO: return "Видео";
    default: return "Обычный";
    }
}

static void snd_update_profile_label(void)
{
    char buf[96];
    int pos = 0;
    if (!g_w[ID_PROFLBL]) return;
    buf[0] = '\0';
    snd_append(buf, (int)sizeof(buf), &pos, "Текущий профиль: ");
    snd_append(buf, (int)sizeof(buf), &pos, snd_profile_name(g_profile));
    mw_set_text(g_w[ID_PROFLBL], buf);
    g_redraw = 1;
}

static void snd_update_volume_label(int value)
{
    char buf[32];
    int pos = 0;
    if (!g_w[ID_VOLVAL]) return;
    buf[0] = '\0';
    snd_int(buf, (int)sizeof(buf), &pos, value);
    snd_append(buf, (int)sizeof(buf), &pos, "%");
    mw_set_text(g_w[ID_VOLVAL], buf);
    g_redraw = 1;
}

static void snd_refresh_devices(void)
{
    struct delta_audio_server_resp resp;
    int i, n = 0;
    char label[80];

    g_dev_count = 0;
    g_sel_dev = -1;
    if (delta_audio_query(&resp) != 0) {
        snd_status("DeltaAudio Server недоступен");
        return;
    }
    g_profile = resp.profile;
    snd_update_profile_label();
    for (i = 0; i < (int)resp.devices && i < (int)MAX_DEVICES; i++) {
        int pos = 0;
        label[0] = '\0';
        snd_append(label, (int)sizeof(label), &pos,
                   resp.device_names[i][0] ? resp.device_names[i]
                                           : "device");
        snd_append(label, (int)sizeof(label), &pos,
                   resp.device_kinds[i] ? " [вход]" : " [вывод]");
        mw_item_init(&g_dev_items[n], label, "", 0);
        g_dev_nodes[n] = resp.device_node_ids[i];
        g_dev_kinds[n] = resp.device_kinds[i];
        g_dev_vol[n] = 80;
        if (!resp.device_kinds[i] && g_sel_dev < 0)
            g_sel_dev = n;
        n++;
    }
    g_dev_count = n;
    if (g_w[ID_DEVLIST]) {
        mw_set_items(g_w[ID_DEVLIST], g_dev_items, n,
                     (int)(sizeof(g_dev_items) / sizeof(g_dev_items[0])));
        g_w[ID_DEVLIST]->selected = g_sel_dev;
        mw_clear_changed(g_w[ID_DEVLIST]);
    }
    if (g_sel_dev >= 0 && g_w[ID_TRACK]) {
        mw_set_range(g_w[ID_TRACK], 0, 100, g_dev_vol[g_sel_dev]);
        mw_clear_changed(g_w[ID_TRACK]);
        snd_update_volume_label(g_dev_vol[g_sel_dev]);
    }
    snd_status(n > 0 ? "Готово" : "Аудиоустройства не найдены");
}

static void snd_on_profile(int idx)
{
    if (delta_audio_set_profile((uint32_t)idx) == 0) {
        g_profile = (uint32_t)idx;
        snd_update_profile_label();
        snd_status("Профиль применён");
    } else {
        snd_status("Не удалось применить профиль");
    }
}

static void snd_on_route_change(void)
{
    float vol;
    if (g_sel_dev < 0 || g_sel_dev >= g_dev_count) return;
    if (!g_w[ID_TRACK]) return;
    g_dev_vol[g_sel_dev] = g_w[ID_TRACK]->value;
    vol = (float)g_dev_vol[g_sel_dev] / 100.0f;
    if (delta_audio_set_device_route(g_dev_nodes[g_sel_dev], vol) != 0)
        snd_status("Не удалось изменить маршрут");
    else
        snd_status("Маршрут обновлён");
}

static void snd_capture_set(int on)
{
    if (on) {
        if (g_cap) return;
        g_cap = delta_audio_capture_create(1u, 1.0f);
        if (!g_cap) {
            if (g_w[ID_CAP]) {
                g_w[ID_CAP]->checked = 0;
                mw_clear_changed(g_w[ID_CAP]);
            }
            if (g_w[ID_CAPVAL])
                mw_set_text(g_w[ID_CAPVAL], "Захват недоступен");
            snd_status("Не удалось открыть захват микрофона");
            return;
        }
        if (g_w[ID_CAPVAL])
            mw_set_text(g_w[ID_CAPVAL], "Захват включён (48 кГц mono)");
        g_last_cap_ms = delta_uptime_ms();
        snd_status("Захват звука включён");
        g_redraw = 1;
    } else {
        if (g_cap) {
            delta_audio_capture_destroy(g_cap);
            g_cap = 0;
        }
        if (g_w[ID_CAPVAL])
            mw_set_text(g_w[ID_CAPVAL], "Захват выключен");
        snd_status("Захват звука выключен");
        g_redraw = 1;
    }
}

static void snd_capture_poll(void)
{
    int got;
    int i;
    int peak = 0;
    char buf[64];
    int pos = 0;
    if (!g_cap) return;
    got = delta_audio_capture_read(g_cap, g_cap_buf, SND_CAP_FRAMES);
    if (got <= 0) got = 0;
    for (i = 0; i < got; i++) {
        int v = g_cap_buf[i];
        if (v < 0) v = -v;
        if (v > peak) peak = v;
    }
    if (peak > 32767) peak = 32767;
    buf[0] = '\0';
    snd_append(buf, (int)sizeof(buf), &pos, "Уровень: ");
    snd_int(buf, (int)sizeof(buf), &pos, (peak * 100) / 32767);
    snd_append(buf, (int)sizeof(buf), &pos, "%");
    if (g_w[ID_CAPVAL]) {
        mw_set_text(g_w[ID_CAPVAL], buf);
        g_redraw = 1;
    }
}

static void snd_sync(mw_widget_t *w)
{
    int m;
    if (!w) return;
    m = w->changed;
    if (w->id == ID_PROF0 || w->id == ID_PROF1 ||
        w->id == ID_PROF2 || w->id == ID_PROF3) {
        if (w->changed & MW_CH_CLICK)
            snd_on_profile(w->id - ID_PROF0);
    } else if (w->id == ID_DEVLIST) {
        if (w->changed & MW_CH_SELECT) {
            int sel = w->selected;
            if (sel >= 0 && sel < g_dev_count) {
                g_sel_dev = sel;
                if (g_w[ID_TRACK]) {
                    mw_set_range(g_w[ID_TRACK], 0, 100,
                                 g_dev_vol[g_sel_dev]);
                    mw_clear_changed(g_w[ID_TRACK]);
                    snd_update_volume_label(g_dev_vol[g_sel_dev]);
                }
            }
        }
    } else if (w->id == ID_TRACK) {
        if (w->changed & MW_CH_VALUE) {
            snd_update_volume_label(w->value);
            snd_on_route_change();
        }
    } else if (w->id == ID_CAP) {
        if (w->changed & MW_CH_CHECK)
            snd_capture_set(w->checked);
    }
    (void)m;
    mw_clear_changed(w);
    g_redraw = 1;
}

static void snd_process_input(const mw_input_t *in)
{
    mw_widget_t *ch = mw_ctx_event(&g_ctx, in);
    if (ch) snd_sync(ch);
    g_redraw = 1;
}

static void snd_event(const MeteoritEvent *ev)
{
    mw_input_t in;
    if (!ev) return;
    memset(&in, 0, sizeof(in));
    if (ev->type == METEORIT_EVENT_MOUSE_MOVE) {
        in.type = MW_EV_MOVE;
        in.x = ev->x;
        in.y = ev->y;
    } else if (ev->type == METEORIT_EVENT_MOUSE_BUTTON) {
        if (ev->button != 0 && ev->button != 1) return;
        in.type = ev->pressed ? MW_EV_DOWN : MW_EV_UP;
        in.x = ev->x;
        in.y = ev->y;
        in.button = ev->button;
    } else if (ev->type == METEORIT_EVENT_MOUSE_WHEEL) {
        in.type = MW_EV_WHEEL;
        in.x = ev->x;
        in.y = ev->y;
        in.wheel = ev->wheel > 0 ? 1 : -1;
    } else if (ev->type == METEORIT_EVENT_KEY) {
        if (!ev->pressed) return;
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
        return;
    }
    snd_process_input(&in);
}

static int snd_sync_surface(void)
{
    MeteoritSurface *s;
    dgl_surface_t ds;
    if (!g_win || !g_dgl) return -1;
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

static mw_widget_t *snd_add(mw_type_t type, int id, int x, int y, int w, int h)
{
    mw_widget_t *p = mw_add(&g_ctx, type, id, x, y, w, h);
    g_w[id] = p;
    return p;
}

static void snd_create_ui(void)
{
    mw_widget_t *p;
    int i;

    snd_add(MW_STATIC, ID_TITLE, 16, 12, 520, 26);
    mw_set_text(g_w[ID_TITLE], "Настройки звука DeltaOS");

    snd_add(MW_STATIC, ID_PROFLBL, 16, 50, 520, 22);
    g_profile = AUDIO_PROFILE_DEFAULT;
    snd_update_profile_label();

    {
        static const char *const names[4] = {
            "Обычный", "Игры", "Музыка", "Видео"
        };
        for (i = 0; i < 4; i++) {
            p = snd_add(MW_BUTTON, ID_PROF0 + i, 16 + i * 132, 78, 124, 28);
            mw_set_text(p, names[i]);
            mw_clear_changed(p);
        }
    }

    snd_add(MW_STATIC, ID_DEVLBL, 16, 120, 300, 22);
    mw_set_text(g_w[ID_DEVLBL], "Устройства вывода/ввода:");

    p = snd_add(MW_LISTBOX, ID_DEVLIST, 16, 146, 300, 150);
    mw_set_items(p, g_dev_items, 0,
                 (int)(sizeof(g_dev_items) / sizeof(g_dev_items[0])));
    mw_clear_changed(p);

    snd_add(MW_STATIC, ID_VOLLBL, 332, 120, 200, 22);
    mw_set_text(g_w[ID_VOLLBL], "Громкость маршрута:");
    p = snd_add(MW_TRACKBAR, ID_TRACK, 332, 146, 220, 26);
    mw_set_range(p, 0, 100, 80);
    mw_clear_changed(p);
    snd_add(MW_STATIC, ID_VOLVAL, 332, 178, 120, 22);
    snd_update_volume_label(80);

    p = snd_add(MW_CHECKBOX, ID_CAP, 16, 314, 460, 24);
    mw_set_text(p, "Захват с микрофона (APP_SINK / DEVICE_SOURCE)");
    mw_clear_changed(p);
    snd_add(MW_STATIC, ID_CAPVAL, 16, 342, 520, 22);
    mw_set_text(g_w[ID_CAPVAL], "Захват выключен");

    snd_add(MW_STATIC, ID_STATUS, 16, 374, 520, 22);
    mw_set_text(g_w[ID_STATUS], "Готово");

    snd_add(MW_STATIC, ID_HINT, 16, 400, 520, 22);
    mw_set_text(g_w[ID_HINT],
                "Профили: эквалайзер и обработка; список — выбор устройства вывода/входа.");
}

int delta_main(unsigned drive)
{
    MeteoritDisplayInfo di;
    MeteoritWindowDesc wd;
    MeteoritSurface *ws;
    dgl_surface_t ds;
    int want_w, want_h, i;
    (void)drive;

    if (meteorit_init(&g_dpy) != 0 || !g_dpy ||
        meteorit_get_display_info(g_dpy, &di) != 0 ||
        di.width == 0 || di.height == 0 || di.bpp != 32u) {
        delta_serial_print("METEORIT-SOUND: FAIL no Meteorit display\n");
        if (g_dpy) meteorit_shutdown(g_dpy);
        return 1;
    }

    memset(&wd, 0, sizeof(wd));
    wd.flags = METEORIT_WINDOW_DECORATED;
    want_w = (int)di.width - 160;
    want_h = (int)di.height - 180;
    if (want_w > SND_MAX_W) want_w = SND_MAX_W;
    if (want_h > SND_MAX_H) want_h = SND_MAX_H;
    if (want_w < SND_MIN_W) want_w = SND_MIN_W;
    if (want_h < SND_MIN_H) want_h = SND_MIN_H;
    wd.x = ((int)di.width - want_w) / 2;
    wd.y = ((int)di.height - want_h) / 2;
    if (wd.x < 0) wd.x = 0;
    if (wd.y < 0) wd.y = 0;
    wd.width = (unsigned)want_w;
    wd.height = (unsigned)want_h;
    snd_copy(wd.title, (int)sizeof(wd.title), SND_TITLE);
    snd_copy(wd.icon, (int)sizeof(wd.icon), SND_ICON);
    wd.buttons = METEORIT_WINDOW_BUTTON_MIN | METEORIT_WINDOW_BUTTON_MAX |
                 METEORIT_WINDOW_BUTTON_CLOSE;
    if (meteorit_window_create(g_dpy, &wd, &g_win) != 0 || !g_win) {
        delta_serial_print("METEORIT-SOUND: FAIL window\n");
        meteorit_shutdown(g_dpy);
        return 1;
    }
    (void)meteorit_window_set_title(g_win, SND_TITLE);
    (void)meteorit_window_set_icon(g_win, SND_ICON);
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
    g_dgl = dglCreateContextSurface(&ds, 0, 0, 0);
    if (!g_dgl) {
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    mg_prepare_2d(g_dgl, ws->width, ws->height);
    g_font = mg_font_create_default();
    if (!g_font) {
        delta_serial_print("METEORIT-SOUND: FAIL font\n");
        dglDestroyContext(g_dgl);
        meteorit_window_destroy(g_win);
        meteorit_shutdown(g_dpy);
        return 1;
    }
    mg_theme_init_default(&g_theme);
    mg_canvas_init(&g_cv, g_dgl, g_font, ws->pixels, ws->width, ws->height,
                   ws->pitch, ws->format);
    g_win_w = ws->width;
    g_win_h = ws->height;

    snd_create_ui();
    for (i = 0; i < g_ctx.count && i < MW_MAX_WIDGETS; i++)
        mw_clear_changed(&g_ctx.widgets[i]);
    snd_refresh_devices();
    g_last_cap_ms = delta_uptime_ms();
    g_redraw = 1;
    delta_serial_print("METEORIT-SOUND READY\n");

    while (g_running) {
        MeteoritEvent ev;
        int got = 0;
        while (meteorit_window_poll_event(g_win, &ev)) {
            got = 1;
            if (ev.type == METEORIT_EVENT_CLOSE) {
                g_running = 0;
            } else if (ev.type == METEORIT_EVENT_CONFIGURE) {
                unsigned nw = ev.width, nh = ev.height;
                if (nw < (unsigned)SND_MIN_W) nw = (unsigned)SND_MIN_W;
                if (nh < (unsigned)SND_MIN_H) nh = (unsigned)SND_MIN_H;
                if (ev.width > 0u && ev.height > 0u)
                    (void)meteorit_window_set_rect(g_win, ev.x, ev.y,
                                                   nw, nh);
                (void)snd_sync_surface();
                g_redraw = 1;
            } else {
                snd_event(&ev);
            }
        }
        if (g_cap) {
            uint32_t now = delta_uptime_ms();
            if ((int32_t)(now - g_last_cap_ms) >= 60) {
                g_last_cap_ms = now;
                snd_capture_poll();
                g_redraw = 1;
            }
        }
        if (g_redraw) {
            (void)snd_sync_surface();
            mg_fill_rect(&g_cv, 0, 0, g_win_w, g_win_h, g_theme.window_bg);
            mw_ctx_draw(&g_ctx, &g_cv);
            (void)meteorit_window_present(g_win, g_frame++);
            g_redraw = 0;
        }
        if (!got) delta_sleep_idle(16);
    }

    if (g_cap) snd_capture_set(0);
    delta_serial_print("METEORIT-SOUND: QUIT\n");
    mw_ctx_free_images(&g_ctx);
    if (g_font) dglFontFree(g_font);
    if (g_dgl) dglDestroyContext(g_dgl);
    dglMakeCurrent(0);
    meteorit_window_destroy(g_win);
    meteorit_shutdown(g_dpy);
    return 0;
}
