/* Тест этапа 0 Meteorit: baseline METEORIT_PERF (QEMU/VirtualBox). */
#include "libdelta.h"

static int failures;

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static void say_u(const char *k, unsigned v)
{
    char b[16];
    int n = 0;
    say(k);
    if (v == 0) { say("0"); return; }
    while (v && n < 15) { b[n++] = (char)('0' + v % 10u); v /= 10u; }
    while (n > 0) { char c[2] = { b[--n], 0 }; say(c); }
}

static int check(int ok, const char *what)
{
    if (!ok) {
        failures++;
        say("FAIL: ");
        say(what);
        say("\n");
    }
    return ok;
}

static void fill_rect(volatile uint32_t *p, unsigned stride,
                      unsigned x, unsigned y, unsigned w, unsigned h,
                      uint32_t color)
{
    for (unsigned yy = 0; yy < h; yy++)
        for (unsigned xx = 0; xx < w; xx++)
            p[(uint64_t)(y + yy) * stride + x + xx] = color;
}

int delta_main(unsigned drive)
{
    struct sys_drm_info di;
    struct sys_drm_fb_info fi;
    struct sys_drm_win_req req;
    struct sys_userdrv_info ui;
    unsigned fb_id = 0;
    unsigned win_id;
    volatile uint32_t *map;
    int ok = 1;
    (void)drive;

    say("METEORIT-BASELINE: start\n");
    if (!check(delta_drm_lease_acquire("meteoritd", 0u) > 0,
               "acquire DRM lease")) {
        say("METEORIT-BASELINE: FAIL\n");
        return 1;
    }
    if (!check(delta_drm_info(0, &di) == 1 && di.width > 0 && di.height > 0,
               "DRM card0 info available")) {
        say("METEORIT-BASELINE: FAIL\n");
        return 1;
    }
    say_u("METEORIT-BASELINE: mode=", di.width);
    say("x"); say_u("", di.height);
    say("\n");

    if (!check(delta_drm_fb_create(0, di.width, di.height, di.bpp,
                                   di.format, &fb_id) == 0 && fb_id >= 2,
               "create scanout fb")) {
        say("METEORIT-BASELINE: FAIL\n");
        return 1;
    }
    if (check(delta_drm_fb_info(0, fb_id, &fi) == 1, "fb info")) {
        map = (volatile uint32_t *)delta_drm_fb_map(0, fb_id);
        if (check(map != NULL, "map fb")) {
            fill_rect(map, fi.pitch / 4u, 0, 0,
                      fi.width < 256u ? fi.width : 256u,
                      fi.height < 192u ? fi.height : 192u,
                      0x002060C0u);
            (void)delta_drm_fb_unmap(0, fb_id, map);
        }
    }
    delta_drm_win_req_default(&req, fb_id);
    req.x = 24; req.y = 24;
    req.w = 256; req.h = 192;
    req.src_x = 0; req.src_y = 0;
    req.src_w = 256; req.src_h = 192;
    req.alpha = 255u;
    req.blend = DRM_WIN_BLEND_NONE;
    req.scale_mode = DRM_WIN_SCALE_STRETCH;
    req.shader = DRM_WIN_SHADER_NONE;
    req.decor_color = 0x00FFFFFFu;
    req.title[0] = 'B'; req.title[1] = 'a'; req.title[2] = 's';
    req.title[3] = 'e'; req.title[4] = 'l'; req.title[5] = 'i';
    req.title[6] = 'n'; req.title[7] = 'e'; req.title[8] = 0;
    win_id = (unsigned)delta_drm_win_create(&req);
    if (check((int)win_id > 0, "create WM window")) {
        for (unsigned i = 0; i < 4; i++)
            check(delta_drm_win_compose(i) == 0, "WM compose");
        check(delta_drm_flip(0, fb_id, 0) == 0, "page flip to test fb");
        check(delta_drm_flip(0, 1u, 0) == 0, "page flip back to console");
        (void)delta_drm_win_destroy(win_id);
    }
    (void)delta_drm_fb_destroy(0, fb_id);

    /* usrdrv crash recovery: событие restart должно попасть в METEORIT_PERF
     * без паники ядра. */
    if (check(delta_userdrv_register("basecrash", "1.0.0", "/programs/udrv.elf",
                                     USRDRV_ABI_VERSION, 1) > 0,
              "register usrdrv crash test") &&
        check(delta_userdrv_load("basecrash", 1) > 0, "load usrdrv crash test")) {
        int restarted = 0;
        for (unsigned i = 0; i < 500; i++) {
            if (delta_userdrv_info("basecrash", &ui) == 1 &&
                ui.state == USRDRV_STATE_FAILED)
                break;
            if (delta_userdrv_info("basecrash", &ui) == 1 && ui.restarts > 0)
                restarted = 1;
            delta_sleep(10);
            delta_yield();
        }
        check(restarted || (delta_userdrv_info("basecrash", &ui) == 1 &&
                            ui.restarts > 0),
              "usrdrv restart recorded");
        check(delta_userdrv_info("basecrash", &ui) == 1 &&
              ui.state == USRDRV_STATE_FAILED,
              "usrdrv test reached FAILED without panic");
    }

    say("METEORIT-BASELINE: report\n");
    (void)delta_shell_info("drmperf");
    say("METEORIT-BASELINE: ");
    say(failures == 0 ? "PASS" : "FAIL");
    say("\n");
    (void)ok;
    delta_sleep(200);
    return failures == 0 ? 0 : 1;
}
