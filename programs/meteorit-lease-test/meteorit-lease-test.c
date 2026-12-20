/* Тест этапа 1 Meteorit: эксклюзивный DRM-lease, запрет прямого доступа,
 * fence page_flip, FRAME_DONE и очередь DriverEvent. */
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
    struct sys_drm_lease_info li;
    struct sys_drm_info di;
    struct sys_drm_fb_info fi;
    struct sys_drm_win_req req;
    struct sys_drm_flip_req fr;
    struct sys_drm_fence_info fni;
    struct sys_driver_event ev;
    struct sys_userdrv_info ui;
    unsigned fb_id = 0;
    unsigned win_id;
    unsigned fence_id = 0;
    unsigned gen1 = 0, gen2 = 0;
    int saw_crash = 0, saw_restart = 0;
    int saw_failed = 0;
    int ok_frame_event;
    volatile uint32_t *map;
    (void)drive;

    say("METEORIT-LEASE: start\n");

    /* 1. Сторонний процесс без lease: прямой доступ запрещён. */
    check(delta_drm_lease_info(&li) == 0 && li.held == 0,
          "lease initially free");
    map = (volatile uint32_t *)delta_drm_fb_map(0, 1u);
    check(map == NULL, "fb map denied without lease");
    check(delta_drm_flip(0, 1u, 0) != 0, "flip denied without lease");
    check(delta_drm_set_mode(0, 640u, 480u, 32u) != 0,
          "set_mode denied without lease");
    {
        struct sys_drm_flip_req deny;
        for (unsigned i = 0; i < sizeof(deny); i++)
            ((unsigned char *)&deny)[i] = 0;
        deny.card = 0; deny.fb_id = 1u; deny.timeout_ms = 100u;
        check(delta_drm_flip_fence(&deny) != 0,
              "flip_fence denied without lease");
    }
    check(delta_drm_lease_acquire("intruder", 0u) < 0,
          "foreign owner rejected");

    /* 2. Выдача lease владельцу meteoritd. */
    gen1 = (unsigned)delta_drm_lease_acquire("meteoritd", 0u);
    check(gen1 > 0, "lease acquire");
    check(delta_drm_lease_info(&li) == 1 && li.held == 1 &&
          li.generation == gen1, "lease info after acquire");
    say_u("METEORIT-LEASE: gen=", gen1);
    say("\n");

    /* 3. Владелец получает DRM и рисует кадр с fence. */
    check(delta_drm_info(0, &di) == 1 && di.width > 0 && di.height > 0,
          "drm info");
    check(delta_drm_fb_create(0, di.width, di.height, di.bpp,
                              di.format, &fb_id) == 0 && fb_id >= 2,
          "create fb");
    if (check(delta_drm_fb_info(0, fb_id, &fi) == 1, "fb info")) {
        map = (volatile uint32_t *)delta_drm_fb_map(0, fb_id);
        if (check(map != NULL, "fb map with lease")) {
            fill_rect(map, fi.pitch / 4u, 0, 0,
                      fi.width < 256u ? fi.width : 256u,
                      fi.height < 192u ? fi.height : 192u,
                      0x002060C0u);
            (void)delta_drm_fb_unmap(0, fb_id, (void *)map);
        }
    }
    delta_drm_win_req_default(&req, fb_id);
    req.x = 24; req.y = 24;
    req.w = 256; req.h = 192;
    req.src_w = 256; req.src_h = 192;
    req.alpha = 255u;
    req.title[0] = 'L'; req.title[1] = 'e'; req.title[2] = 'a';
    req.title[3] = 's'; req.title[4] = 'e'; req.title[5] = 0;
    win_id = (unsigned)delta_drm_win_create(&req);
    if (check((int)win_id > 0, "create WM window")) {
        check(delta_drm_win_compose(0u) == 0, "WM compose");
        for (unsigned i = 0; i < sizeof(fr); i++)
            ((unsigned char *)&fr)[i] = 0;
        fr.card = 0u;
        fr.fb_id = fb_id;
        fr.flags = 0u;
        fr.fence_id = 0u;
        fr.timeout_ms = 1000u;
        check(delta_drm_flip_fence(&fr) == 0 && fr.status == 0,
              "flip with fence");
        fence_id = fr.fence_id;
        check(fence_id != 0u, "fence id assigned");
        check(fr.generation == gen1, "flip fence generation");
        check(delta_drm_fence_info(fence_id, &fni) == 1 &&
              fni.signaled == 1u && fni.generation == gen1,
              "fence signaled");
        /* drain older boot DriverEvent-записи */
        while (delta_drv_event_poll(&ev) == 1)
            ;
        check(delta_drm_flip(0, fb_id, 0) == 0, "page flip owner");
        check(delta_drm_flip(0, 1u, 0) == 0, "page flip back");
        (void)delta_drm_win_destroy(win_id);
    }
    (void)delta_drm_fb_destroy(0, fb_id);

    /* 4. DriverEvent: видео-событие frame_done + crash-recovery usrdrv. */
    {
        struct sys_drm_flip_req fr2;
        for (unsigned i = 0; i < sizeof(fr2); i++)
            ((unsigned char *)&fr2)[i] = 0;
        fr2.card = 0u;
        fr2.fb_id = 1u;
        fr2.timeout_ms = 1000u;
        if (delta_drm_flip_fence(&fr2) == 0)
            fence_id = fr2.fence_id;
    }
    ok_frame_event = 0;
    for (unsigned i = 0; i < 16u; i++) {
        if (delta_drv_event_poll(&ev) == 1) {
            if (ev.type == DRIVER_EVENT_FRAME_DONE &&
                ev.generation == gen1 && ev.status > 0)
                ok_frame_event = 1;
        }
        delta_yield();
    }
    check(ok_frame_event, "DriverEvent FRAME_DONE delivered");
    say_u("METEORIT-LEASE: fence=", fence_id);
    say("\n");

    if (check(delta_userdrv_register("fbprobe", "1.0.0",
                                     "/programs/fbprobe.elf",
                                     USRDRV_ABI_VERSION, 0) > 0,
              "register fbprobe") &&
        check(delta_userdrv_load("fbprobe", 0) > 0, "load fbprobe")) {
        for (unsigned i = 0; i < 300u; i++) {
            if (delta_userdrv_info("fbprobe", &ui) == 1 &&
                ui.state == USRDRV_STATE_FAILED)
                break;
            delta_sleep(10);
            delta_yield();
        }
        check(delta_userdrv_info("fbprobe", &ui) == 1,
              "fbprobe status");
    }
    if (check(delta_userdrv_register("leasecrash", "1.0.0",
                                     "/programs/udrv.elf",
                                     USRDRV_ABI_VERSION, 1) > 0,
              "register crash test") &&
        check(delta_userdrv_load("leasecrash", 1) > 0,
              "load crash test")) {
        int done = 0;
        for (unsigned i = 0; i < 300u; i++) {
            if (delta_userdrv_info("leasecrash", &ui) == 1 &&
                ui.state == USRDRV_STATE_FAILED) {
                done = 1;
                break;
            }
            delta_sleep(10);
            delta_yield();
        }
        check(done, "crash test reached FAILED");
    }
    for (unsigned i = 0; i < 64u; i++) {
        if (delta_drv_event_poll(&ev) != 1)
            break;
        if (ev.generation == 0u)
            continue;
        if (ev.type == DRIVER_EVENT_CRASH)
            saw_crash = 1;
        if (ev.type == DRIVER_EVENT_RESTART)
            saw_restart = 1;
        if (ev.type == DRIVER_EVENT_FAILED)
            saw_failed = 1;
    }
    check(saw_crash && saw_restart && saw_failed,
          "DriverEvent crash/restart/failed delivered");

    /* 5. Отзыв и повторная выдача с новым generation. */
    check(delta_drm_lease_release() == 0, "lease release");
    check(delta_drm_lease_info(&li) == 0 && li.held == 0,
          "lease free after release");
    check(delta_drm_flip(0, 1u, 0) != 0, "flip denied after release");
    gen2 = (unsigned)delta_drm_lease_acquire("meteoritd", 0u);
    check(gen2 > gen1, "lease reacquire increments generation");
    check(delta_drm_flip(0, 1u, 0) == 0, "flip after reacquire");
    say_u("METEORIT-LEASE: reacquired=", gen2);
    say("\n");

    say("METEORIT-LEASE: ");
    say(failures == 0 ? "PASS" : "FAIL");
    say("\n");
    delta_sleep(300);
    return failures == 0 ? 0 : 1;
}
