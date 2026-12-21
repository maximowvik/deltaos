/* drmtest — проверка DRM/KMS card0 (TODO 4.1.1):
 * direct GPU access (map VRAM-буфера), buffer management, mode setting
 * и page flipping. Подкоманды:
 *   (без аргумента) — полный набор проверок с возвратом режима 1280x1024;
 *   hold            — создать буфер, залить зелёным и оставить на экране;
 *   small           — переключить режим на 800x600 и оставить;
 *   restore         — вернуть консольный буфер, удалить буферы и режим 1280x1024. */

#include "libdelta.h"

static int fails;

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static void say_u(char *buf, unsigned *pos, unsigned cap, unsigned value)
{
    char tmp[12];
    unsigned n = 0;

    if (value == 0) {
        tmp[n++] = '0';
    } else {
        while (value && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + value % 10u);
            value /= 10u;
        }
    }
    while (n && *pos + 1 < cap)
        buf[(*pos)++] = tmp[--n];
}

static void say_text(char *buf, unsigned *pos, unsigned cap, const char *s)
{
    while (s && *s && *pos + 1 < cap)
        buf[(*pos)++] = *s++;
}

static void say_pair(const char *prefix, unsigned a, const char *sep,
                     unsigned b, const char *suffix)
{
    char buf[160];
    unsigned pos = 0;

    say_text(buf, &pos, sizeof(buf), prefix);
    say_u(buf, &pos, sizeof(buf), a);
    say_text(buf, &pos, sizeof(buf), sep);
    say_u(buf, &pos, sizeof(buf), b);
    say_text(buf, &pos, sizeof(buf), suffix);
    buf[pos] = '\0';
    say(buf);
}

static void say_value(const char *prefix, unsigned value, const char *suffix)
{
    char buf[160];
    unsigned pos = 0;

    say_text(buf, &pos, sizeof(buf), prefix);
    say_u(buf, &pos, sizeof(buf), value);
    say_text(buf, &pos, sizeof(buf), suffix);
    buf[pos] = '\0';
    say(buf);
}

static int check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
    return ok;
}

static int str_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void fill_fb(volatile uint32_t *p, unsigned width, unsigned height,
                    unsigned pitch, uint32_t color)
{
    unsigned x, y, stride = pitch / 4u;

    for (y = 0; y < height; y++) {
        volatile uint32_t *row = p + (uint32_t)y * stride;
        for (x = 0; x < width; x++)
            row[x] = color;
    }
}

static int restore_console_state(void)
{
    struct sys_drm_info info;
    unsigned id;

    if (delta_drm_info(0, &info) == 1 && info.current_fb != 1) {
        if (!check(delta_drm_flip(0, 1, 0) == 0,
                   "restore: flip back to console fb"))
            return -1;
    }
    for (id = 2; id <= DRM_MAX_FBS; id++) {
        struct sys_drm_fb_info fi;
        if (delta_drm_fb_info(0, id, &fi) == 1) {
            (void)delta_drm_fb_destroy(0, id);
        }
    }
    if (delta_drm_info(0, &info) == 1 &&
        (info.width != 1280u || info.height != 1024u || info.bpp != 32u)) {
        if (!check(delta_drm_set_mode(0, 1280, 1024, 32) == 0,
                   "restore: set mode 1280x1024"))
            return -1;
    }
    if (!check(delta_drm_info(0, &info) == 1 && info.width == 1280u &&
               info.height == 1024u && info.current_fb == 1u &&
               info.fb_count == 1u,
               "restore: final 1280x1024 console state"))
        return -1;
    say_pair("DRM RESTORE: ok mode=", info.width, "x", info.height,
             " active=1 fb_count=1\n");
    return 0;
}

static int run_hold(void)
{
    struct sys_drm_info info;
    struct sys_drm_fb_info fi;
    unsigned id = 0;
    void *map;

    if (!check(delta_drm_info(0, &info) == 1, "hold: info"))
        return 1;
    if (!check(delta_drm_fb_create(0, info.width, info.height, info.bpp,
                                   info.format, &id) == 0,
               "hold: create fb"))
        return 1;
    if (!check(delta_drm_fb_info(0, id, &fi) == 1, "hold: fb info"))
        return 1;
    map = delta_drm_fb_map(0, id);
    if (!check(map != NULL, "hold: map fb"))
        return 1;
    fill_fb((volatile uint32_t *)map, fi.width, fi.height, fi.pitch,
            0x0000FF00u);
    if (!check(delta_drm_fb_unmap(0, id, map) == 0, "hold: unmap fb"))
        return 1;
    if (!check(delta_drm_flip(0, id, 0) == 0, "hold: flip"))
        return 1;
    say_value("DRM HOLD: active=1 id=", id, " color=00FF00\n");
    return 0;
}

static int run_small(void)
{
    struct sys_drm_info info;

    if (!check(delta_drm_set_mode(0, 800, 600, 32) == 0,
               "small: set mode 800x600"))
        return 1;
    if (!check(delta_drm_info(0, &info) == 1 && info.width == 800u &&
               info.height == 600u && info.pitch == 3200u &&
               info.fb_count == 1u && info.current_fb == 1u,
               "small: info after modeset"))
        return 1;
    say_pair("DRM MODE: ", info.width, "x", info.height,
             " bpp=32 pitch=3200\n");
    return 0;
}

static int run_full(void)
{
    struct sys_drm_info info, info2;
    struct sys_drm_mode mode;
    struct sys_drm_fb_info a, b;
    unsigned id2 = 0, id3 = 0, mode_sets, flips;
    int found_preferred = 0, found_800 = 0;
    volatile uint32_t *map;

    say("drmtest: DRM/KMS card0 direct GPU, modeset, flip, buffers\n");

    if (!check(delta_drm_info(0, &info) == 1, "info card0") ||
        !check(info.width == 1280u && info.height == 1024u &&
               info.bpp == 32u && info.pitch == 5120u &&
               info.current_fb == 1u && info.fb_count == 1u,
               "initial mode and console fb") ||
        !check(info.driver[0] != '\0' && info.name[0] != '\0',
               "driver/device name") ||
        !check((info.caps & (DRM_CAP_MODESET | DRM_CAP_PAGE_FLIP |
                             DRM_CAP_MAP_FB)) ==
               (DRM_CAP_MODESET | DRM_CAP_PAGE_FLIP | DRM_CAP_MAP_FB),
               "modeset/flip/map capabilities") ||
        !check(info.vram_size >= 8u * 1024u * 1024u && info.mode_count >= 5u,
               "vram and mode list"))
        return 1;

    for (unsigned i = 0; i < info.mode_count; i++) {
        if (!check(delta_drm_mode_get(0, i, &mode) == 1 && mode.bpp == 32u &&
                   mode.pitch == mode.width * 4u && mode.refresh != 0u,
                   "mode entry"))
            continue;
        if (mode.width == 1280u && mode.height == 1024u &&
            (mode.flags & DRM_MODE_PREFERRED))
            found_preferred = 1;
        if (mode.width == 800u && mode.height == 600u)
            found_800 = 1;
    }
    check(found_preferred, "preferred 1280x1024 present");
    check(found_800, "800x600 mode present");
    check(delta_drm_mode_get(0, 999, &mode) == 0, "invalid mode index rejected");

    /* Buffer management: два буфера, проверка геометрии и выравнивания. */
    if (!check(delta_drm_fb_create(0, 1280, 1024, 32, info.format, &id2) == 0 &&
               delta_drm_fb_create(0, 1280, 1024, 32, info.format, &id3) == 0 &&
               id2 != id3 && id2 != 1u && id3 != 1u,
               "create two scanout buffers"))
        return 1;
    check(delta_drm_fb_create(0, 800, 600, 32, info.format, &id2) < 0,
          "wrong geometry rejected");
    check(delta_drm_fb_create(0, 1280, 1024, 16, info.format, &id2) < 0,
          "wrong bpp rejected");
    check(delta_drm_fb_create(0, 1280, 1024, 32, info.format ^ 1u, &id2) < 0,
          "wrong format rejected");
    if (!check(delta_drm_fb_info(0, id2, &a) == 1 &&
               delta_drm_fb_info(0, id3, &b) == 1,
               "fb info"))
        return 1;
    check(a.width == 1280u && a.height == 1024u && a.bpp == 32u &&
          a.pitch == 5120u && a.format == info.format &&
          a.size >= 1280u * 1024u * 4u &&
          (a.offset % 4096u) == 0u && (a.offset % a.pitch) == 0u &&
          (a.phys_lo != 0 || a.phys_hi != 0) && a.owner != 0u &&
          (a.flags & DRM_FB_SCANOUT),
          "first buffer geometry/phys/owner");
    check(b.width == 1280u && b.height == 1024u && b.size >= 1280u * 1024u * 4u &&
          (b.offset % 4096u) == 0u && (b.offset % b.pitch) == 0u &&
          (b.offset >= a.offset + a.size || a.offset >= b.offset + b.size),
          "second buffer does not overlap first");
    check(delta_drm_fb_destroy(0, 1) < 0, "console fb cannot be destroyed");
    check(delta_drm_fb_destroy(0, 99) < 0, "unknown fb destroy rejected");
    check(delta_drm_fb_map(0, 99) == NULL, "unknown fb map rejected");
    check(delta_drm_fb_destroy(0, id3) == 0 && delta_drm_fb_destroy(0, id3) < 0,
          "destroy reusable buffer once");
    check(delta_drm_info(0, &info2) == 1 && info2.fb_count == 2u,
          "fb_count after destroy");

    /* Direct GPU access: map VRAM-буфера в user-space и записать пиксели. */
    map = (volatile uint32_t *)delta_drm_fb_map(0, id2);
    if (!check(map != NULL, "map fb into user-space"))
        return 1;
    map[0] = 0x00112233u;
    map[(a.height - 1u) * (a.pitch / 4u) + (a.width - 1u)] = 0x00445566u;
    check(map[0] == 0x00112233u &&
          map[(a.height - 1u) * (a.pitch / 4u) + (a.width - 1u)] == 0x00445566u,
          "direct GPU write/readback via mapping");
    fill_fb(map, a.width, a.height, a.pitch, 0x0000FF00u);
    check(map[0] == 0x0000FF00u &&
          map[(a.height - 1u) * (a.pitch / 4u) + (a.width - 1u)] == 0x0000FF00u,
          "fill whole buffer through mapping");

    /* Page flipping: переключение scanout и возврат консоли. */
    flips = info.page_flips;
    check(delta_drm_flip(0, 99, 0) < 0, "flip unknown fb rejected");
    check(delta_drm_flip(0, id2, 0) == 0, "flip to user fb");
    check(delta_drm_info(0, &info2) == 1 && info2.current_fb == id2 &&
          info2.page_flips == flips + 1u, "info after flip");
    check(delta_drm_fb_info(0, id2, &a) == 1 && (a.flags & DRM_FB_ACTIVE),
          "fb active flag after flip");
    check(delta_drm_flip(0, id3, 0) < 0, "flip to destroyed fb rejected");
    check(delta_drm_flip(0, 1, 0) == 0, "flip back to console fb");
    check(delta_drm_info(0, &info2) == 1 && info2.current_fb == 1u &&
          info2.page_flips == flips + 2u, "info after flip back");
    check(delta_drm_fb_unmap(0, id2, (void *)map) == 0, "unmap fb");
    check(delta_drm_fb_destroy(0, id2) == 0, "destroy user fb");
    check(delta_drm_info(0, &info2) == 1 && info2.fb_count == 1u,
          "fb_count after cleanup");

    /* Mode setting: 800x600 с новым буфером, затем возврат 1280x1024. */
    mode_sets = info2.mode_sets;
    check(delta_drm_set_mode(0, 777, 444, 32) < 0, "unsupported mode rejected");
    check(delta_drm_set_mode(0, 800, 600, 24) < 0, "unsupported bpp rejected");
    if (!check(delta_drm_set_mode(0, 800, 600, 32) == 0, "set mode 800x600"))
        return 1;
    if (!check(delta_drm_info(0, &info2) == 1 && info2.width == 800u &&
               info2.height == 600u && info2.bpp == 32u &&
               info2.pitch == 3200u && info2.fb_count == 1u &&
               info2.current_fb == 1u && info2.mode_sets == mode_sets + 1u,
               "info after set mode 800x600"))
        return 1;
    check(vga_screen_cols() == 66u && vga_screen_rows() == 25u,
          "console reinitialized for 800x600");
    check(delta_drm_fb_create(0, 800, 600, 32, info2.format, &id2) == 0 &&
          delta_drm_fb_info(0, id2, &a) == 1 && a.pitch == 3200u &&
          (a.offset % 4096u) == 0u && (a.offset % a.pitch) == 0u &&
          a.size >= 800u * 600u * 4u,
          "buffer at 800x600");
    map = (volatile uint32_t *)delta_drm_fb_map(0, id2);
    if (check(map != NULL, "map 800x600 fb")) {
        fill_fb(map, a.width, a.height, a.pitch, 0x000000FFu);
        check(delta_drm_flip(0, id2, 0) == 0 &&
              delta_drm_info(0, &info2) == 1 && info2.current_fb == id2,
              "flip 800x600 fb");
        check(delta_drm_flip(0, 1, 0) == 0, "restore 800x600 console fb");
        check(delta_drm_fb_unmap(0, id2, (void *)map) == 0,
              "unmap 800x600 fb");
    }
    check(delta_drm_fb_destroy(0, id2) == 0, "destroy 800x600 fb");
    if (!check(delta_drm_set_mode(0, 1280, 1024, 32) == 0,
               "restore mode 1280x1024"))
        return 1;
    check(delta_drm_info(0, &info2) == 1 && info2.width == 1280u &&
          info2.height == 1024u && info2.pitch == 5120u &&
          info2.fb_count == 1u && info2.current_fb == 1u &&
          info2.mode_sets == mode_sets + 2u, "final info 1280x1024");
    check(vga_screen_cols() == 96u && vga_screen_rows() == 42u,
          "console reinitialized for 1280x1024");

    if (fails) {
        say("DRM TEST: FAIL\n");
        return 1;
    }
    say("DRM TEST: PASS\n");
    return 0;
}

/* --- 4.1.2 rendering / 4.1.3 window manager tests ----------------------- */

static volatile uint32_t *g_wm_screen;
static uint32_t g_wm_sw, g_wm_sh, g_wm_stride, g_wm_format;

static uint32_t wm_rgb_raw(uint32_t format, uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xFFu;
    uint32_t g = (rgb >> 8) & 0xFFu;
    uint32_t b = rgb & 0xFFu;

    if (format == 1u)
        return (b << 16) | (g << 8) | r;
    return (r << 16) | (g << 8) | b;
}

static uint32_t wm_pixel_raw(int x, int y)
{
    if (!g_wm_screen || x < 0 || y < 0 ||
        (uint32_t)x >= g_wm_sw || (uint32_t)y >= g_wm_sh)
        return 0;
    return g_wm_screen[(uint32_t)y * g_wm_stride + (uint32_t)x];
}

static uint32_t wm_blend_expected(uint32_t format, uint32_t dst_rgb,
                                  uint32_t src_rgb, uint32_t alpha)
{
    uint32_t dr = (dst_rgb >> 16) & 0xFFu;
    uint32_t dg = (dst_rgb >> 8) & 0xFFu;
    uint32_t db = dst_rgb & 0xFFu;
    uint32_t sr = (src_rgb >> 16) & 0xFFu;
    uint32_t sg = (src_rgb >> 8) & 0xFFu;
    uint32_t sb = src_rgb & 0xFFu;
    uint32_t ia = 255u - alpha;
    uint32_t r = (uint32_t)(((uint64_t)dr * ia + (uint64_t)sr * alpha) / 255u);
    uint32_t g = (uint32_t)(((uint64_t)dg * ia + (uint64_t)sg * alpha) / 255u);
    uint32_t b = (uint32_t)(((uint64_t)db * ia + (uint64_t)sb * alpha) / 255u);

    return wm_rgb_raw(format, (r << 16) | (g << 8) | b);
}

static void wm_paint_fb(unsigned id, uint32_t raw)
{
    struct sys_drm_fb_info fi;
    volatile uint32_t *p;

    if (delta_drm_fb_info(0, id, &fi) != 1)
        return;
    p = (volatile uint32_t *)delta_drm_fb_map(0, id);
    if (!p)
        return;
    fill_fb(p, fi.width, fi.height, fi.pitch, raw);
    (void)delta_drm_fb_unmap(0, id, (void *)p);
}

static void wm_paint_checker(unsigned id, uint32_t c0, uint32_t c1)
{
    struct sys_drm_fb_info fi;
    volatile uint32_t *p;
    unsigned stride;

    if (delta_drm_fb_info(0, id, &fi) != 1)
        return;
    p = (volatile uint32_t *)delta_drm_fb_map(0, id);
    if (!p)
        return;
    stride = fi.pitch / 4u;
    for (unsigned y = 0; y < 64u; y++) {
        for (unsigned x = 0; x < 64u; x++) {
            unsigned block = (x / 8u) + (y / 8u);
            p[y * stride + x] = (block & 1u) ? c1 : c0;
        }
    }
    (void)delta_drm_fb_unmap(0, id, (void *)p);
}

static struct sys_drm_win_req wm_make_req(unsigned fb, int x, int y,
                                          unsigned w, unsigned h)
{
    struct sys_drm_win_req r;

    delta_drm_win_req_default(&r, fb);
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    r.src_x = 0;
    r.src_y = 0;
    r.src_w = w;
    r.src_h = h;
    return r;
}

static void wm_set_title(struct sys_drm_win_req *r, const char *s)
{
    unsigned i = 0;

    if (!r || !s)
        return;
    while (s[i] && i + 1 < DRM_WIN_TITLE_MAX) {
        r->title[i] = s[i];
        i++;
    }
    r->title[i] = '\0';
}

static void wm_clear_windows(void)
{
    for (unsigned id = 1; id <= DRM_WIN_MAX; id++)
        (void)delta_drm_win_destroy(id);
}

static void wm_cleanup_all(void)
{
    wm_clear_windows();
    for (unsigned id = 2; id <= DRM_MAX_FBS; id++) {
        struct sys_drm_fb_info fi;
        if (delta_drm_fb_info(0, id, &fi) == 1)
            (void)delta_drm_fb_destroy(0, id);
    }
}

static int wm_expect_win(struct sys_drm_win_info *list, int n, int idx,
                         unsigned id)
{
    return n > idx && list[idx].id == id;
}

static int run_wm(void)
{
    struct sys_drm_info info;
    struct sys_drm_fb_info tfi;
    struct sys_drm_win_req r;
    struct sys_drm_win_info list[DRM_WIN_MAX];
    uint32_t raw_bg, raw_blue, raw_red, raw_green, raw_yellow, raw_white, raw_orange;
    uint32_t ids[4] = { 0, 0, 0, 0 };
    unsigned w1, w2, w3, w4;
    int n;

    wm_cleanup_all();
    if (!check(delta_drm_set_mode(0, 640, 480, 32) == 0,
               "wm: set mode 640x480"))
        return 1;
    if (!check(delta_drm_info(0, &info) == 1 && info.width == 640u &&
               info.height == 480u && info.fb_count == 1u,
               "wm: info after 640x480"))
        return 1;
    for (unsigned i = 0; i < 4u; i++) {
        if (!check(delta_drm_fb_create(0, 640, 480, 32, info.format,
                                       &ids[i]) == 0 && ids[i] >= 2u,
                   "wm: create window fb"))
            return 1;
    }
    if (!check(ids[0] != ids[1] && ids[1] != ids[2] && ids[2] != ids[3],
               "wm: distinct window fbs"))
        return 1;
    if (!check(delta_drm_fb_info(0, 1, &tfi) == 1, "wm: console fb info"))
        return 1;
    g_wm_screen = (volatile uint32_t *)delta_drm_fb_map(0, 1);
    if (!check(g_wm_screen != NULL, "wm: map console fb"))
        return 1;
    g_wm_sw = tfi.width;
    g_wm_sh = tfi.height;
    g_wm_stride = tfi.pitch / 4u;
    g_wm_format = tfi.format;

    raw_bg = wm_rgb_raw(g_wm_format, 0x000000u);
    raw_blue = wm_rgb_raw(g_wm_format, 0x0000FFu);
    raw_red = wm_rgb_raw(g_wm_format, 0xFF0000u);
    raw_green = wm_rgb_raw(g_wm_format, 0x00FF00u);
    raw_yellow = wm_rgb_raw(g_wm_format, 0xFFFF00u);
    raw_white = wm_rgb_raw(g_wm_format, 0xFFFFFFu);
    raw_orange = wm_rgb_raw(g_wm_format, 0xFF8000u);

    /* 4.1.2.a Композитинг: перекрытие и z-порядок. */
    wm_paint_fb(ids[0], raw_blue);
    wm_paint_fb(ids[1], raw_red);
    r = wm_make_req(ids[0], 20, 20, 200, 150);
    w1 = (unsigned)delta_drm_win_create(&r);
    r = wm_make_req(ids[1], 120, 60, 200, 150);
    w2 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && w2 > 0 && w1 != w2, "wm 4.1.2.a: create windows");
    check(delta_drm_win_compose(0) == 0, "wm 4.1.2.a: compose");
    check(wm_pixel_raw(50, 50) == raw_blue, "wm 4.1.2.a: bottom window");
    check(wm_pixel_raw(250, 150) == raw_red, "wm 4.1.2.a: top window");
    check(wm_pixel_raw(150, 100) == raw_red, "wm 4.1.2.a: overlap top");
    check(wm_pixel_raw(500, 400) == raw_bg, "wm 4.1.2.a: background");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 2 && wm_expect_win(list, n, 0, w1) &&
          wm_expect_win(list, n, 1, w2), "wm 4.1.2.a: list order");

    /* 4.1.2.b Alpha blending (src-over). */
    wm_clear_windows();
    wm_paint_fb(ids[0], raw_blue);
    wm_paint_fb(ids[1], raw_red);
    r = wm_make_req(ids[0], 100, 100, 100, 100);
    w1 = (unsigned)delta_drm_win_create(&r);
    r = wm_make_req(ids[1], 100, 100, 100, 100);
    r.alpha = 128u;
    r.blend = DRM_WIN_BLEND_ALPHA;
    w2 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && w2 > 0, "wm 4.1.2.b: create alpha windows");
    check(delta_drm_win_compose(0) == 0, "wm 4.1.2.b: compose");
    check(wm_pixel_raw(150, 150) ==
          wm_blend_expected(g_wm_format, 0x0000FFu, 0xFF0000u, 128u),
          "wm 4.1.2.b: exact src-over blend");
    check(wm_pixel_raw(300, 300) == raw_bg,
          "wm 4.1.2.b: outside alpha window");

    /* 4.1.2.c Scaling: nearest 64x64 checkboard -> 128x128 и aspect-fit. */
    wm_clear_windows();
    wm_paint_checker(ids[0], raw_green, raw_red);
    r = wm_make_req(ids[0], 40, 40, 128, 128);
    r.src_x = 0;
    r.src_y = 0;
    r.src_w = 64;
    r.src_h = 64;
    r.scale_mode = DRM_WIN_SCALE_STRETCH;
    w1 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0, "wm 4.1.2.c: create scaled window");
    check(delta_drm_win_compose(0) == 0, "wm 4.1.2.c: compose stretch");
    for (unsigned sy = 0; sy < 64u; sy += 8u) {
        for (unsigned sx = 0; sx < 64u; sx += 8u) {
            unsigned dx = 40u + 2u * sx + 1u;
            unsigned dy = 40u + 2u * sy + 1u;
            unsigned block = (sx / 8u) + (sy / 8u);
            uint32_t expect = (block & 1u) ? raw_red : raw_green;
            if (!check(wm_pixel_raw((int)dx, (int)dy) == expect,
                       "wm 4.1.2.c: nearest scale sample"))
                break;
        }
    }
    wm_clear_windows();
    r = wm_make_req(ids[0], 300, 100, 200, 100);
    r.src_x = 0;
    r.src_y = 0;
    r.src_w = 64;
    r.src_h = 64;
    r.scale_mode = DRM_WIN_SCALE_FIT;
    w1 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && delta_drm_win_compose(0) == 0,
          "wm 4.1.2.c: fit compose");
    check(wm_pixel_raw(310, 150) == raw_bg,
          "wm 4.1.2.c: fit leaves letterbox");
    check(wm_pixel_raw(360, 110) == raw_green,
          "wm 4.1.2.c: fit content inside");

    /* 4.1.2.d Shaders: fade, slide, wipe. */
    wm_clear_windows();
    wm_paint_fb(ids[0], raw_green);
    r = wm_make_req(ids[0], 50, 50, 200, 150);
    r.alpha = 255u;
    r.blend = DRM_WIN_BLEND_ALPHA;
    r.shader = DRM_WIN_SHADER_FADE;
    r.shader_frames = 4u;
    w1 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0, "wm 4.1.2.d: create fade window");
    for (unsigned fn = 0; fn <= 4u; fn++) {
        uint32_t eff = (255u * fn) / 4u;
        uint32_t expect = wm_rgb_raw(g_wm_format, (eff << 8));
        check(delta_drm_win_compose(fn) == 0 &&
              wm_pixel_raw(100, 100) == expect,
              "wm 4.1.2.d: fade frame value");
    }
    wm_clear_windows();
    wm_paint_fb(ids[0], raw_red);
    r = wm_make_req(ids[0], 100, 100, 100, 50);
    r.shader = DRM_WIN_SHADER_SLIDE;
    r.shader_frames = 4u;
    w1 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && delta_drm_win_compose(0) == 0,
          "wm 4.1.2.d: slide frame0");
    check(wm_pixel_raw(150, 120) == raw_bg &&
          wm_pixel_raw(250, 120) == raw_red,
          "wm 4.1.2.d: slide frame0 offset");
    check(delta_drm_win_compose(2) == 0, "wm 4.1.2.d: slide frame2");
    check(wm_pixel_raw(150, 120) == raw_red &&
          wm_pixel_raw(220, 120) == raw_red &&
          wm_pixel_raw(260, 120) == raw_bg,
          "wm 4.1.2.d: slide frame2 offset");
    check(delta_drm_win_compose(4) == 0, "wm 4.1.2.d: slide frame4");
    check(wm_pixel_raw(150, 120) == raw_red &&
          wm_pixel_raw(220, 120) == raw_bg,
          "wm 4.1.2.d: slide frame4 offset");
    wm_clear_windows();
    wm_paint_fb(ids[0], raw_yellow);
    r = wm_make_req(ids[0], 100, 100, 100, 50);
    r.shader = DRM_WIN_SHADER_WIPE;
    r.shader_frames = 4u;
    w1 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && delta_drm_win_compose(0) == 0,
          "wm 4.1.2.d: wipe frame0");
    check(wm_pixel_raw(110, 120) == raw_bg,
          "wm 4.1.2.d: wipe frame0 hidden");
    check(delta_drm_win_compose(2) == 0, "wm 4.1.2.d: wipe frame2");
    check(wm_pixel_raw(110, 120) == raw_yellow &&
          wm_pixel_raw(180, 120) == raw_bg,
          "wm 4.1.2.d: wipe frame2 reveal");
    check(delta_drm_win_compose(4) == 0, "wm 4.1.2.d: wipe frame4");
    check(wm_pixel_raw(180, 120) == raw_yellow,
          "wm 4.1.2.d: wipe frame4 full");

    /* 4.1.3.a/b Stacking и z-order management. */
    wm_clear_windows();
    wm_paint_fb(ids[0], raw_blue);
    wm_paint_fb(ids[1], raw_green);
    wm_paint_fb(ids[2], raw_red);
    r = wm_make_req(ids[0], 100, 100, 200, 100);
    w1 = (unsigned)delta_drm_win_create(&r);
    r = wm_make_req(ids[1], 100, 100, 200, 100);
    w2 = (unsigned)delta_drm_win_create(&r);
    r = wm_make_req(ids[2], 100, 100, 200, 100);
    w3 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && w2 > 0 && w3 > 0, "wm 4.1.3.a: create stack");
    check(delta_drm_win_compose(0) == 0 &&
          wm_pixel_raw(150, 150) == raw_red,
          "wm 4.1.3.a: top of stack C");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 3 && list[0].id == w1 && list[1].id == w2 &&
          list[2].id == w3 && list[2].z_index == 2u,
          "wm 4.1.3.a: stacking list back->front");
    check(delta_drm_win_zorder(w1, DRM_ZOP_RAISE, 0) == 0,
          "wm 4.1.3.b: raise");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 3 && list[0].id == w2 && list[1].id == w1 &&
          list[2].id == w3, "wm 4.1.3.b: raise order");
    check(delta_drm_win_zorder(w1, DRM_ZOP_TOP, 0) == 0 &&
          delta_drm_win_compose(0) == 0 &&
          wm_pixel_raw(150, 150) == raw_blue,
          "wm 4.1.3.b: top changes pixels");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 3 && list[0].id == w2 && list[1].id == w3 &&
          list[2].id == w1, "wm 4.1.3.b: top order");
    check(delta_drm_win_zorder(w1, DRM_ZOP_LOWER, 0) == 0,
          "wm 4.1.3.b: lower");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 3 && list[0].id == w2 && list[1].id == w1 &&
          list[2].id == w3, "wm 4.1.3.b: lower order");
    check(delta_drm_win_zorder(w1, DRM_ZOP_BOTTOM, 0) == 0,
          "wm 4.1.3.b: bottom");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 3 && list[0].id == w1 && list[1].id == w2 &&
          list[2].id == w3, "wm 4.1.3.b: bottom order");
    check(delta_drm_win_zorder(w1, DRM_ZOP_ABOVE, w3) == 0,
          "wm 4.1.3.b: above");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 3 && list[0].id == w2 && list[1].id == w3 &&
          list[2].id == w1, "wm 4.1.3.b: above order");
    check(delta_drm_win_zorder(w1, DRM_ZOP_BELOW, w2) == 0,
          "wm 4.1.3.b: below");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 3 && list[0].id == w1 && list[1].id == w2 &&
          list[2].id == w3, "wm 4.1.3.b: below order");
    check(delta_drm_win_zorder(w1, 99, 0) < 0 &&
          delta_drm_win_zorder(w1, DRM_ZOP_ABOVE, 99) < 0,
          "wm 4.1.3.b: invalid z-order rejected");

    /* 4.1.3.c Window decorations (border + title bar). */
    wm_clear_windows();
    wm_paint_fb(ids[0], raw_blue);
    r = wm_make_req(ids[0], 100, 100, 100, 80);
    r.flags = DRM_WIN_F_DECORATED;
    r.decor_color = 0xFFFF00u;
    wm_set_title(&r, "WIN1");
    w1 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && delta_drm_win_compose(0) == 0,
          "wm 4.1.3.c: decorated compose");
    check(wm_pixel_raw(150, 140) == raw_blue,
          "wm 4.1.3.c: content preserved");
    check(wm_pixel_raw(98, 140) == raw_yellow,
          "wm 4.1.3.c: left border");
    check(wm_pixel_raw(150, 90) == raw_yellow,
          "wm 4.1.3.c: title bar");
    check(wm_pixel_raw(150, 181) == raw_yellow,
          "wm 4.1.3.c: bottom border");
    check(wm_pixel_raw(150, 210) == raw_bg,
          "wm 4.1.3.c: outside decoration");
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 1 && (list[0].flags & DRM_WIN_F_DECORATED) &&
          list[0].title[0] == 'W' && list[0].title[3] == '1',
          "wm 4.1.3.c: title/flags in list");

    /* 4.1.3.d Fullscreen mode (flip on window FB and back). */
    wm_clear_windows();
    wm_paint_fb(ids[0], raw_yellow);
    wm_paint_fb(ids[1], raw_green);
    r = wm_make_req(ids[1], 10, 10, 50, 50);
    w2 = (unsigned)delta_drm_win_create(&r);
    r = wm_make_req(ids[0], 0, 0, 640, 480);
    r.src_x = 0;
    r.src_y = 0;
    r.src_w = 640;
    r.src_h = 480;
    r.flags = DRM_WIN_F_FULLSCREEN;
    w1 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && w2 > 0 && delta_drm_win_compose(0) == 0,
          "wm 4.1.3.d: fullscreen compose");
    check(delta_drm_info(0, &info) == 1 && info.current_fb == ids[0],
          "wm 4.1.3.d: scanout switched to window fb");
    r = wm_make_req(ids[0], 400, 300, 50, 50);
    check(delta_drm_win_set_attr(w1, &r) == 0 &&
          delta_drm_win_compose(0) == 0,
          "wm 4.1.3.d: exit fullscreen");
    check(delta_drm_info(0, &info) == 1 && info.current_fb == 1u,
          "wm 4.1.3.d: scanout back to console");
    check(wm_pixel_raw(20, 20) == raw_green &&
          wm_pixel_raw(300, 300) == raw_bg,
          "wm 4.1.3.d: composition restored under fullscreen exit");

    /* Финальная showcase-сцена для QEMU screendump. Окна размещены ниже
     * верхних консольных строк: после возврата из теста shell печатает
     * приглашение в fb1, не задевая showcase. */
    wm_clear_windows();
    wm_paint_fb(ids[0], raw_blue);
    wm_paint_fb(ids[1], raw_red);
    r = wm_make_req(ids[0], 40, 180, 180, 120);
    r.flags = DRM_WIN_F_DECORATED;
    r.decor_color = 0xFFFFFFu;
    wm_set_title(&r, "BASE");
    w1 = (unsigned)delta_drm_win_create(&r);
    r = wm_make_req(ids[1], 120, 240, 180, 120);
    r.alpha = 128u;
    r.blend = DRM_WIN_BLEND_ALPHA;
    w2 = (unsigned)delta_drm_win_create(&r);
    check(w1 > 0 && w2 > 0 && delta_drm_win_compose(0) == 0,
          "wm: final showcase compose");
    check(wm_pixel_raw(500, 400) == raw_bg &&
          wm_pixel_raw(60, 200) == raw_blue &&
          wm_pixel_raw(150, 260) ==
              wm_blend_expected(g_wm_format, 0x0000FFu, 0xFF0000u, 128u) &&
          wm_pixel_raw(38, 240) == raw_white &&
          wm_pixel_raw(80, 170) == raw_white,
          "wm: final showcase pixels");
    (void)raw_orange;

    (void)delta_drm_fb_unmap(0, 1, (void *)g_wm_screen);
    g_wm_screen = NULL;
    if (fails) {
        say("DRM WM TEST: FAIL\n");
        return 1;
    }
    say("DRM WM TEST: PASS\n");
    return 0;
}

static int run_wmfull(void)
{
    struct sys_drm_info info;
    struct sys_drm_win_req r;
    unsigned id = 0, win;
    uint32_t raw_orange;

    wm_cleanup_all();
    if (!check(delta_drm_set_mode(0, 640, 480, 32) == 0,
               "wmfull: set mode 640x480"))
        return 1;
    if (!check(delta_drm_info(0, &info) == 1, "wmfull: info"))
        return 1;
    raw_orange = wm_rgb_raw(info.format, 0xFF8000u);
    if (!check(delta_drm_fb_create(0, 640, 480, 32, info.format, &id) == 0,
               "wmfull: create fb"))
        return 1;
    wm_paint_fb(id, raw_orange);
    r = wm_make_req(id, 0, 0, 640, 480);
    r.src_x = 0;
    r.src_y = 0;
    r.src_w = 640;
    r.src_h = 480;
    r.flags = DRM_WIN_F_FULLSCREEN;
    win = (unsigned)delta_drm_win_create(&r);
    check(win > 0 && delta_drm_win_compose(0) == 0,
          "wmfull: create/compose fullscreen");
    check(delta_drm_info(0, &info) == 1 && info.current_fb == id,
          "wmfull: active fullscreen fb");
    if (fails) {
        say("DRM WM FULL: FAIL\n");
        return 1;
    }
    say_value("DRM WM FULL: active=1 id=", id, " color=FF8000\n");
    return 0;
}

static int run_wmrestore(void)
{
    struct sys_drm_info info;

    wm_cleanup_all();
    if (!check(delta_drm_set_mode(0, 1280, 1024, 32) == 0,
               "wmrestore: set mode 1280x1024"))
        return 1;
    if (!check(delta_drm_info(0, &info) == 1 && info.width == 1280u &&
               info.height == 1024u && info.current_fb == 1u &&
               info.fb_count == 1u,
               "wmrestore: final 1280x1024 console state"))
        return 1;
    if (fails) {
        say("DRM WM RESTORE: FAIL\n");
        return 1;
    }
    say("DRM WM RESTORE: ok mode=1280x1024\n");
    return 0;
}

static int run_stress(void)
{
    static const unsigned modes[4][2] = {
        { 1280u, 1024u }, { 800u, 600u },
        { 1024u, 768u },  { 640u, 480u }
    };
    unsigned i, flips = 0;
    struct sys_drm_info info;

    say("DRM STRESS: start cycles=4\n");
    for (i = 0; i < 4u; i++) {
        struct sys_drm_fb_info fi;
        unsigned id = 0, w = modes[i][0], h = modes[i][1];
        volatile uint32_t *map;

        if (!check(delta_drm_set_mode(0, w, h, 32) == 0,
                   "stress: set mode") ||
            !check(delta_drm_info(0, &info) == 1 && info.width == w &&
                   info.height == h && info.bpp == 32u &&
                   info.current_fb == 1u && info.fb_count == 1u,
                   "stress: mode info") ||
            !check(delta_drm_fb_create(0, w, h, 32, info.format, &id) == 0 &&
                   id >= 2u &&
                   delta_drm_fb_info(0, id, &fi) == 1,
                   "stress: fb create"))
            return 1;
        map = (volatile uint32_t *)delta_drm_fb_map(0, id);
        if (!check(map != NULL, "stress: fb map"))
            return 1;
        fill_fb(map, fi.width, fi.height, fi.pitch, 0x0000FF00u);
        if (!check(map[0] == 0x0000FF00u &&
                   map[(fi.height - 1u) * (fi.pitch / 4u) +
                       fi.width - 1u] == 0x0000FF00u,
                   "stress: fb fill") ||
            !check(delta_drm_flip(0, id, 0) == 0 &&
                   delta_drm_info(0, &info) == 1 &&
                   info.current_fb == id, "stress: flip to fb"))
            return 1;
        flips++;
        if (!check(delta_drm_flip(0, 1, 0) == 0 &&
                   delta_drm_info(0, &info) == 1 &&
                   info.current_fb == 1u, "stress: flip back"))
            return 1;
        flips++;
        if (!check(delta_drm_fb_unmap(0, id, (void *)map) == 0 &&
                   delta_drm_fb_destroy(0, id) == 0 &&
                   delta_drm_info(0, &info) == 1 &&
                   info.fb_count == 1u, "stress: fb cleanup"))
            return 1;
    }
    if (!check(delta_drm_set_mode(0, 1280, 1024, 32) == 0,
               "stress: restore mode") ||
        !check(delta_drm_info(0, &info) == 1 && info.width == 1280u &&
               info.height == 1024u && info.current_fb == 1u &&
               info.fb_count == 1u, "stress: final state"))
        return 1;
    say_value("DRM STRESS: cycles=4 flips=", flips, " PASS\n");
    return 0;
}

static int drmtest_lease_acquire(int *acquired)
{
    struct sys_drm_lease_info li;

    *acquired = 0;
    if (delta_drm_lease_info(&li) == 1 && li.held)
        return 0;
    if (delta_drm_lease_acquire("meteoritd", 0u) > 0) {
        *acquired = 1;
        return 0;
    }
    return -1;
}

int test_drm_run(unsigned drive)
{
    char args[64];
    char *p;
    int acquired = 0;
    int rc;

    (void)drive;
    fails = 0;
    args[0] = '\0';
    delta_prog_args(args, sizeof(args));
    if (drmtest_lease_acquire(&acquired) != 0) {
        say("FAIL: acquire DRM lease\n");
        return 1;
    }
    p = args;
    while (*p == ' ' || *p == '\t')
        p++;
    if (str_eq(p, "hold"))
        rc = run_hold();
    else if (str_eq(p, "small"))
        rc = run_small();
    else if (str_eq(p, "restore"))
        rc = restore_console_state();
    else if (str_eq(p, "wm"))
        rc = run_wm();
    else if (str_eq(p, "wmfull"))
        rc = run_wmfull();
    else if (str_eq(p, "wmrestore"))
        rc = run_wmrestore();
    else if (str_eq(p, "stress"))
        rc = run_stress();
    else
        rc = run_full();
    if (acquired)
        (void)delta_drm_lease_release();
    return rc;
}
