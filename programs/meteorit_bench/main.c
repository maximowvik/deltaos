/* programs/meteorit_bench/main.c — измерительный клиент для baseline 9.1.3.
 *
 * Режимы (аргумент в строке delta_prog_args):
 *   windows — два перекрывающихся окна, серия частичных damage-кадров;
 *   modes   — переключение режимов 800x600/1024x768/1280x1024/1368x768
 *             через meteorit_set_mode() с возвратом исходного режима.
 * Метрики сервера снимаются из shell командой drmperf. */
#include "libdelta.h"
#include "meteorit/meteorit.h"

static void bout(const char *s)
{
    delta_serial_print(s);
    delta_vga_print(s);
}

static void bnum(const char *prefix, unsigned v, const char *suffix)
{
    char buf[64];
    unsigned p = 0, n = 0;
    char tmp[12];
    while (prefix && prefix[p] && p + 1 < sizeof(buf)) {
        buf[p] = prefix[p];
        p++;
    }
    if (!v)
        tmp[n++] = '0';
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    }
    while (n && p + 1 < sizeof(buf))
        buf[p++] = tmp[--n];
    while (suffix && *suffix && p + 1 < sizeof(buf))
        buf[p++] = *suffix++;
    buf[p] = '\0';
    bout(buf);
}

static int arg_has(const char *args, const char *needle)
{
    unsigned i, j;
    for (i = 0; args && args[i]; i++) {
        for (j = 0; needle[j] && args[i + j] == needle[j]; j++)
            ;
        if (!needle[j])
            return 1;
    }
    return 0;
}

static void fill_surface(MeteoritSurface *s, uint32_t color)
{
    int y, x;
    unsigned pitch = s->pitch;
    unsigned char *base = (unsigned char *)s->pixels;
    if (!base || s->width <= 0 || s->height <= 0 || pitch < (unsigned)s->width * 4u)
        return;
    for (y = 0; y < s->height; y++) {
        uint32_t *row = (uint32_t *)(void *)(base + (unsigned)y * pitch);
        for (x = 0; x < s->width; x++)
            row[x] = color;
    }
}

static void fill_rect(MeteoritSurface *s, int x0, int y0, int w, int h,
                      uint32_t color)
{
    int y, x;
    unsigned pitch = s->pitch;
    unsigned char *base = (unsigned char *)s->pixels;
    if (!base || s->width <= 0 || s->height <= 0)
        return;
    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > s->width) w = s->width - x0;
    if (y0 + h > s->height) h = s->height - y0;
    for (y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)(void *)(base + (unsigned)(y0 + y) * pitch) +
                        (unsigned)x0;
        for (x = 0; x < w; x++)
            row[x] = color;
    }
}

static int make_win(MeteoritDisplay *dpy, int x, int y, unsigned w,
                    unsigned h, const char *title, uint32_t color,
                    MeteoritWindow **out)
{
    MeteoritWindowDesc wd;
    MeteoritWindow *win = 0;
    MeteoritSurface *s;
    unsigned i;
    for (i = 0; i < sizeof(wd); i++)
        ((unsigned char *)&wd)[i] = 0;
    wd.x = x;
    wd.y = y;
    wd.width = w;
    wd.height = h;
    wd.flags = METEORIT_WINDOW_DECORATED;
    wd.background = color;
    for (i = 0; title && title[i] && i + 1 < sizeof(wd.title); i++)
        wd.title[i] = title[i];
    wd.title[i] = '\0';
    if (meteorit_window_create(dpy, &wd, &win) != 0 || !win)
        return -1;
    s = meteorit_window_surface(win);
    if (!s || !s->pixels) {
        meteorit_window_destroy(win);
        return -1;
    }
    fill_surface(s, color);
    *out = win;
    return 0;
}

static int run_windows(MeteoritDisplay *dpy)
{
    MeteoritWindow *a = 0, *b = 0;
    MeteoritSurface *sa, *sb;
    uint32_t t0, t1;
    unsigned i;
    if (make_win(dpy, 120, 100, 360, 260, "bench-a", 0xFFD04020u, &a) != 0 ||
        make_win(dpy, 300, 210, 360, 260, "bench-b", 0xFF20C060u, &b) != 0) {
        bout("BENCH WINDOWS: FAIL create\n");
        if (a) meteorit_window_destroy(a);
        if (b) meteorit_window_destroy(b);
        return 1;
    }
    sa = meteorit_window_surface(a);
    sb = meteorit_window_surface(b);
    (void)meteorit_window_present(a, 0);
    (void)meteorit_window_present(b, 0);
    t0 = delta_uptime_ms();
    for (i = 0; i < 24u; i++) {
        fill_rect(sa, 16 + (int)(i * 4u), 20, 64, 48,
                  (i & 1u) ? 0xFFFFE040u : 0xFF4080FFu);
        fill_rect(sb, 40, 30 + (int)(i * 3u), 64, 48,
                  (i & 1u) ? 0xFFB060FFu : 0xFF40FFFFu);
        (void)meteorit_window_present_rect(a, i + 1u, 8, 12, 96, 72);
        (void)meteorit_window_present_rect(b, i + 1u, 24, 12, 96, 72);
        delta_sleep(4u);
    }
    (void)meteorit_window_wait_frame(a, 1000u, 0);
    (void)meteorit_window_wait_frame(b, 1000u, 0);
    t1 = delta_uptime_ms();
    bnum("BENCH WINDOWS: done frames=24 ms=", t1 - t0, "\n");
    meteorit_window_destroy(a);
    meteorit_window_destroy(b);
    return 0;
}

static int run_modes(MeteoritDisplay *dpy)
{
    static const unsigned modes[][2] = {
        {800u, 600u}, {1024u, 768u}, {1280u, 1024u}, {1368u, 768u}
    };
    MeteoritDisplayInfo info;
    unsigned orig_w = 0, orig_h = 0;
    unsigned i;
    if (meteorit_get_display_info(dpy, &info) != 0) {
        bout("BENCH MODES: FAIL info\n");
        return 1;
    }
    orig_w = info.width;
    orig_h = info.height;
    for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        uint32_t t0 = delta_uptime_ms();
        int rc = meteorit_set_mode(dpy, modes[i][0], modes[i][1], 32u);
        uint32_t dt = delta_uptime_ms() - t0;
        if (meteorit_get_display_info(dpy, &info) != 0)
            info.width = info.height = 0;
        bnum("BENCH MODE: req=", modes[i][0], "x");
        bnum("", modes[i][1], " rc=");
        bnum("", rc == 0 ? 1u : 0u, " actual=");
        bnum("", info.width, "x");
        bnum("", info.height, " ms=");
        bnum("", dt, "\n");
        if (rc != 0) {
            bout("BENCH MODES: FAIL\n");
            return 1;
        }
    }
    if (orig_w && orig_h) {
        (void)meteorit_set_mode(dpy, orig_w, orig_h, 32u);
    }
    bout("BENCH MODES: done\n");
    return 0;
}

int delta_main(unsigned drive)
{
    char args[128];
    MeteoritDisplay *dpy = 0;
    int rc;
    (void)drive;
    args[0] = '\0';
    (void)delta_prog_args(args, sizeof(args));
    if (meteorit_init(&dpy) != 0 || !dpy) {
        bout("BENCH: FAIL meteorit_init\n");
        return 1;
    }
    if (arg_has(args, "modes"))
        rc = run_modes(dpy);
    else
        rc = run_windows(dpy);
    meteorit_shutdown(dpy);
    return rc;
}
