/* drmtest — проверка DRM/KMS card0 (TODO 4.1.1):
 * direct GPU access (map VRAM-буфера), buffer management, mode setting
 * и page flipping. Подкоманды:
 *   (без аргумента) — полный набор проверок с возвратом режима 1024x768;
 *   hold            — создать буфер, залить зелёным и оставить на экране;
 *   small           — переключить режим на 800x600 и оставить;
 *   restore         — вернуть консольный буфер, удалить буферы и режим 1024x768. */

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
        (info.width != 1024u || info.height != 768u || info.bpp != 32u)) {
        if (!check(delta_drm_set_mode(0, 1024, 768, 32) == 0,
                   "restore: set mode 1024x768"))
            return -1;
    }
    if (!check(delta_drm_info(0, &info) == 1 && info.width == 1024u &&
               info.height == 768u && info.current_fb == 1u &&
               info.fb_count == 1u,
               "restore: final 1024x768 console state"))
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
        !check(info.width == 1024u && info.height == 768u &&
               info.bpp == 32u && info.pitch == 4096u &&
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
        if (mode.width == 1024u && mode.height == 768u &&
            (mode.flags & DRM_MODE_PREFERRED))
            found_preferred = 1;
        if (mode.width == 800u && mode.height == 600u)
            found_800 = 1;
    }
    check(found_preferred, "preferred 1024x768 present");
    check(found_800, "800x600 mode present");
    check(delta_drm_mode_get(0, 999, &mode) == 0, "invalid mode index rejected");

    /* Buffer management: два буфера, проверка геометрии и выравнивания. */
    if (!check(delta_drm_fb_create(0, 1024, 768, 32, info.format, &id2) == 0 &&
               delta_drm_fb_create(0, 1024, 768, 32, info.format, &id3) == 0 &&
               id2 != id3 && id2 != 1u && id3 != 1u,
               "create two scanout buffers"))
        return 1;
    check(delta_drm_fb_create(0, 800, 600, 32, info.format, &id2) < 0,
          "wrong geometry rejected");
    check(delta_drm_fb_create(0, 1024, 768, 16, info.format, &id2) < 0,
          "wrong bpp rejected");
    check(delta_drm_fb_create(0, 1024, 768, 32, info.format ^ 1u, &id2) < 0,
          "wrong format rejected");
    if (!check(delta_drm_fb_info(0, id2, &a) == 1 &&
               delta_drm_fb_info(0, id3, &b) == 1,
               "fb info"))
        return 1;
    check(a.width == 1024u && a.height == 768u && a.bpp == 32u &&
          a.pitch == 4096u && a.format == info.format &&
          a.size >= 1024u * 768u * 4u &&
          (a.offset % 4096u) == 0u && (a.offset % a.pitch) == 0u &&
          (a.phys_lo != 0 || a.phys_hi != 0) && a.owner != 0u &&
          (a.flags & DRM_FB_SCANOUT),
          "first buffer geometry/phys/owner");
    check(b.width == 1024u && b.height == 768u && b.size >= 1024u * 768u * 4u &&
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

    /* Mode setting: 800x600 с новым буфером, затем возврат 1024x768. */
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
    if (!check(delta_drm_set_mode(0, 1024, 768, 32) == 0,
               "restore mode 1024x768"))
        return 1;
    check(delta_drm_info(0, &info2) == 1 && info2.width == 1024u &&
          info2.height == 768u && info2.pitch == 4096u &&
          info2.fb_count == 1u && info2.current_fb == 1u &&
          info2.mode_sets == mode_sets + 2u, "final info 1024x768");
    check(vga_screen_cols() == 85u && vga_screen_rows() == 32u,
          "console reinitialized for 1024x768");

    if (fails) {
        say("DRM TEST: FAIL\n");
        return 1;
    }
    say("DRM TEST: PASS\n");
    return 0;
}

int test_drm_run(unsigned drive)
{
    char args[64];
    char *p;

    (void)drive;
    fails = 0;
    args[0] = '\0';
    delta_prog_args(args, sizeof(args));
    p = args;
    while (*p == ' ' || *p == '\t')
        p++;
    if (str_eq(p, "hold"))
        return run_hold();
    if (str_eq(p, "small"))
        return run_small();
    if (str_eq(p, "restore"))
        return restore_console_state();
    return run_full();
}
