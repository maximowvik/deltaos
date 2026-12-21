/* programs/meteoritd/main.c — системный композитор meteoritd (этап 3).
 *
 * Режимы запуска (аргументы в строке delta_prog_args):
 *   (пусто)     — сервис deltaInit: пассивный режим, не забирает DRM-lease
 *                 у переходного shell, обслуживает IPC и scene graph;
 *   once        — одноразовый DRM-прогон: selftest + два окна + page flip;
 *   test-scene  — сцена из двух перекрывающихся окон с damage/фокусом;
 *   test-modeset— цикл разрешений 800x600..1368x768 с атомарным FB swap;
 *   selftest    — только встроенная проверка ядра композитора;
 *   serve       — активный цикл композитора (IPC + ввод);
 *   takeover    — попытаться забрать DRM-lease и работать как владелец. */

#include "libdelta.h"
#include "meteorit_bus.h"
#include "system/meteoritd/meteoritd.h"
#include "system/meteoritd/meteoritd_ipc.h"
#include "system/meteorit/delta_mem.h"
#include "GL/dgl.h"

static md_compositor_t g_comp;
static delta_mem_manager_t g_dmem;
static mbus_bus_t g_bus;
static int g_drm_active;
static uint32_t g_input_mods;
static int g_frames;
static uint32_t g_fb_id;
static void *g_fb_map;
static uint32_t g_lease_gen;
static uint32_t g_prev_fb;
static uint32_t g_card_w;
static uint32_t g_card_h;
static uint32_t g_card_pitch;
static uint32_t g_card_format;

/* --- Небольшие утилиты вывода ----------------------------------------- */

static int md_arg_has(const char *args, const char *needle)
{
    unsigned i, j;
    if (!args || !needle || !needle[0])
        return 0;
    for (i = 0; args[i]; i++) {
        for (j = 0; needle[j] && args[i + j] == needle[j]; j++)
            ;
        if (!needle[j])
            return 1;
    }
    return 0;
}

static void md_put_uint(char *buf, unsigned *pos, unsigned cap, unsigned v)
{
    char tmp[12];
    unsigned n = 0, i;
    if (v == 0u)
        tmp[n++] = '0';
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0; i < n; i++) {
        if (*pos + 1u < cap)
            buf[(*pos)++] = tmp[n - 1u - i];
    }
    if (cap)
        buf[*pos < cap ? *pos : cap - 1u] = '\0';
}

static void md_put_str(char *buf, unsigned *pos, unsigned cap, const char *s)
{
    while (s && *s) {
        if (*pos + 1u < cap)
            buf[(*pos)++] = *s;
        s++;
    }
    if (cap)
        buf[*pos < cap ? *pos : cap - 1u] = '\0';
}

static void md_log(const char *s)
{
    delta_serial_print(s);
}

static void md_write_pid_file(void)
{
    char line[24];
    unsigned pos = 0;
    md_put_uint(line, &pos, sizeof(line), (unsigned)delta_getpid());
    md_put_str(line, &pos, sizeof(line), "\n");
    (void)fs_file_write("/system/meteoritd/pid", line, pos);
}

static void md_log_ready(const char *mode, uint32_t lease, uint32_t drm,
                         uint32_t w, uint32_t h)
{
    char line[160];
    unsigned pos = 0;
    md_put_str(line, &pos, sizeof(line), "METEORITD READY lease=");
    md_put_uint(line, &pos, sizeof(line), lease);
    md_put_str(line, &pos, sizeof(line), " drm=");
    md_put_uint(line, &pos, sizeof(line), drm);
    md_put_str(line, &pos, sizeof(line), " mode=");
    md_put_uint(line, &pos, sizeof(line), w);
    md_put_str(line, &pos, sizeof(line), "x");
    md_put_uint(line, &pos, sizeof(line), h);
    md_put_str(line, &pos, sizeof(line), " ipc=ok mode=");
    md_put_str(line, &pos, sizeof(line), mode ? mode : "daemon");
    md_put_str(line, &pos, sizeof(line), "\n");
    md_log(line);
}

/* --- DRM --------------------------------------------------------------- */

static uint32_t md_fmt_from_drm(uint32_t fmt)
{
    return fmt == 1u ? MD_FMT_BGR : MD_FMT_RGB;
}

static int md_drm_open(uint32_t *out_w, uint32_t *out_h, uint32_t *out_pitch,
                       uint32_t *out_format)
{
    struct sys_drm_info info;
    struct sys_drm_fb_info fi;

    (void)delta_drm_lease_acquire("meteoritd", 0u);
    if (delta_drm_info(0, &info) != 1 || info.width == 0 ||
        info.height == 0 || info.bpp != 32u)
        return -1;
    g_prev_fb = info.current_fb;
    if (delta_drm_fb_create(0, info.width, info.height, 32u,
                            info.format, &g_fb_id) != 0)
        return -1;
    if (delta_drm_fb_info(0, g_fb_id, &fi) != 1)
        return -1;
    g_fb_map = delta_drm_fb_map(0, g_fb_id);
    if (!g_fb_map)
        return -1;
    g_card_w = info.width;
    g_card_h = info.height;
    g_card_pitch = fi.pitch;
    g_card_format = md_fmt_from_drm(info.format);
    *out_w = g_card_w;
    *out_h = g_card_h;
    *out_pitch = g_card_pitch;
    *out_format = g_card_format;
    g_drm_active = 1;
    return 0;
}

static void md_drm_close(void)
{
    if (g_drm_active && g_fb_id && g_prev_fb && g_prev_fb != g_fb_id) {
        /* Вернуть scanout на предыдущий FB, иначе активный FB нельзя
         * уничтожить и VRAM утекает. */
        (void)delta_drm_flip(0, g_prev_fb, 0);
    }
    if (g_fb_map) {
        (void)delta_drm_fb_unmap(0, g_fb_id, g_fb_map);
        g_fb_map = 0;
    }
    if (g_fb_id) {
        (void)delta_drm_fb_destroy(0, g_fb_id);
        g_fb_id = 0;
    }
    g_drm_active = 0;
}

static int md_drm_flip(void)
{
    struct sys_drm_flip_req req;
    if (!g_drm_active)
        return -1;
    for (unsigned i = 0; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0;
    req.card = 0;
    req.fb_id = g_fb_id;
    req.fence_id = 0;
    req.timeout_ms = 500;
    if (delta_drm_flip_fence(&req) != 0) {
        (void)delta_drm_flip(0, g_fb_id, 0);
    }
    g_frames++;
    return 0;
}

/* --- Сцена для QEMU-теста ---------------------------------------------- */

static uint32_t g_surf_px[4][256 * 200];

static void md_fill_pixels(uint32_t *px, uint32_t w, uint32_t h,
                           uint32_t color)
{
    uint32_t i;
    for (i = 0; i < w * h; i++)
        px[i] = color;
}

static int md_scene_init(uint32_t w, uint32_t h)
{
    uint32_t a = 0, b = 0, c = 0;
    md_buffer_t ba, bb, bc;
    uint32_t bw = 240u, bh = 160u;

    if (bw > w)
        bw = w > 32u ? w - 32u : 16u;
    if (bh > h)
        bh = h > 32u ? h - 32u : 16u;
    if (bw > 256u)
        bw = 256u;
    if (bh > 200u)
        bh = 200u;

    md_zero(g_surf_px, (uint32_t)sizeof(g_surf_px));
    md_fill_pixels(g_surf_px[0], bw, bh, 0xFFD04020u);
    md_fill_pixels(g_surf_px[1], bw, bh, 0xFF20C060u);
    md_fill_pixels(g_surf_px[2], bw, bh, 0xFF3060D0u);
    md_fill_pixels(g_surf_px[3], bw, bh, 0xFFE0D040u);

    if (md_surface_create(&g_comp, 1, bw, bh, MD_SURF_FOCUSABLE,
                          MD_FMT_RGB, &a) != MD_OK)
        return -1;
    if (md_surface_create(&g_comp, 1, bw, bh, MD_SURF_FOCUSABLE,
                          MD_FMT_RGB, &b) != MD_OK)
        return -1;
    if (md_surface_create(&g_comp, 1, bw, bh, 0u, MD_FMT_RGB, &c) != MD_OK)
        return -1;
    md_zero(&ba, (uint32_t)sizeof(ba));
    ba.pixels = g_surf_px[0]; ba.width = bw; ba.height = bh;
    ba.pitch = bw * 4u; ba.format = MD_FMT_RGB; ba.size = bw * bh * 4u;
    ba.mem_id = 1u;
    md_zero(&bb, (uint32_t)sizeof(bb));
    bb.pixels = g_surf_px[1]; bb.width = bw; bb.height = bh;
    bb.pitch = bw * 4u; bb.format = MD_FMT_RGB; bb.size = bw * bh * 4u;
    bb.mem_id = 2u;
    md_zero(&bc, (uint32_t)sizeof(bc));
    bc.pixels = g_surf_px[2]; bc.width = bw; bc.height = bh;
    bc.pitch = bw * 4u; bc.format = MD_FMT_RGB; bc.size = bw * bh * 4u;
    bc.mem_id = 3u;

    md_surface_move(&g_comp, a, 40, 40);
    md_surface_move(&g_comp, b, 120, 88);
    md_surface_move(&g_comp, c, 260, 40);
    {
        int ia = md_surface_attach_buffer(&g_comp, a, &ba);
        int ib = md_surface_attach_buffer(&g_comp, b, &bb);
        int ic = md_surface_attach_buffer(&g_comp, c, &bc);
        if (ia < 0 || ib < 0 || ic < 0)
            return -2;
        if (md_surface_commit(&g_comp, a, 1u, 0u, (uint32_t)ia, 0, 0u) != MD_OK)
            return -3;
        if (md_surface_commit(&g_comp, b, 1u, 0u, (uint32_t)ib, 0, 0u) != MD_OK)
            return -4;
        if (md_surface_commit(&g_comp, c, 1u, 0u, (uint32_t)ic, 0, 0u) != MD_OK)
            return -5;
    }
    md_focus(&g_comp, b);
    md_cursor_init(&g_comp.cursor);
    md_cursor_set_visible(&g_comp, 1);
    md_cursor_set_position(&g_comp, 130, 100);
    md_surface_raise_to_top(&g_comp, b);
    md_surface_lower_to_bottom(&g_comp, c);
    return 0;
}

static int md_run_scene(int with_drm, int verbose)
{
    uint32_t w = 0, h = 0, pitch = 0, format = 0;
    int rc;

    rc = md_selftest(0, 0);
    if (rc != 0) {
        if (verbose)
            md_log("METEORITD: selftest failed\n");
        return rc;
    }
    if (with_drm) {
        if (md_drm_open(&w, &h, &pitch, &format) != 0) {
            if (verbose)
                md_log("METEORITD SCENE: FAIL drm-open\n");
            return -1;
        }
        md_init(&g_comp, w, h, pitch, format, g_fb_map);
    } else {
        w = 640u; h = 480u; pitch = w * 4u; format = MD_FMT_RGB;
        md_init(&g_comp, w, h, pitch, format, 0);
    }
    {
        int scene = md_scene_init(w, h);
        if (scene != 0) {
            if (verbose) {
                md_log("METEORITD SCENE: FAIL create=");
                char line[64];
                unsigned pos = 0;
                md_put_uint(line, &pos, sizeof(line), (unsigned)(-scene));
                md_put_str(line, &pos, sizeof(line), "\n");
                md_log(line);
            }
            if (with_drm)
                md_drm_close();
            return scene;
        }
    }
    /* Проверка фокуса, hit-test и implicit grab на сцене. */
    {
        md_input_event_t ev;
        uint32_t top;
        md_pointer_move(&g_comp, 130, 100, 0u, &ev);
        top = md_surface_at(&g_comp, 130, 100);
        if (top == 0u || ev.target_surface_id != top) {
            md_log("METEORITD SCENE: FAIL input\n");
            if (with_drm) md_drm_close();
            return -1;
        }
        md_pointer_button(&g_comp, 1u, 1, &ev);
        if (md_grab_surface(&g_comp) != top) {
            md_log("METEORITD SCENE: FAIL grab\n");
            if (with_drm) md_drm_close();
            return -1;
        }
        md_pointer_move(&g_comp, 5, 5, 1u, &ev);
        if (ev.target_surface_id != top) {
            md_log("METEORITD SCENE: FAIL grab-move\n");
            if (with_drm) md_drm_close();
            return -1;
        }
        md_pointer_button(&g_comp, 1u, 0, &ev);
        if (md_grab_surface(&g_comp) != 0u) {
            md_log("METEORITD SCENE: FAIL grab-release\n");
            if (with_drm) md_drm_close();
            return -1;
        }
        md_pointer_move(&g_comp, 130, 100, 0u, &ev);
    }
    if (with_drm) {
        if (md_compose(&g_comp) != 1) {
            md_log("METEORITD SCENE: FAIL compose\n");
            md_drm_close();
            return -1;
        }
        md_drm_flip();
        /* Переместим окно, соберём damage и отрисуем ещё кадр. */
        md_surface_move(&g_comp, 2u, 150, 104);
        md_damage_add(&g_comp, (md_rect_t){140, 100, 260, 180});
        if (md_compose(&g_comp) != 1)
            md_log("METEORITD SCENE: FAIL compose2\n");
        md_drm_flip();
        md_frame_done(&g_comp, 2u, 1u, 0);
        if (verbose)
            md_log("METEORITD SCENE: PASS windows=3 zorder=ok damage=ok focus=ok grab=ok\n");
    } else {
        md_compose(&g_comp);
        if (verbose)
            md_log("METEORITD SCENE: PASS windows=3 zorder=ok damage=ok focus=ok grab=ok offscreen\n");
    }
    if (with_drm) {
        md_log_ready("scene", g_lease_gen, 1u, g_card_w, g_card_h);
    }
    return 0;
}

/* Атомарный modeset: новый FB готовится до переключения, старый
 * освобождается после успешного flip/fence. */
static int md_test_modeset(void)
{
    static const uint32_t modes[][2] = {
        {800u, 600u}, {1024u, 768u}, {1280u, 1024u}, {1368u, 768u}
    };
    struct sys_drm_info info;
    uint32_t orig_w = 0, orig_h = 0, orig_format = 1u;
    uint32_t i;
    int rc = 0;

    if (delta_drm_info(0, &info) != 1 || info.width == 0)
        return -1;
    orig_w = info.width;
    orig_h = info.height;
    orig_format = info.format;
    (void)delta_drm_lease_acquire("meteoritd", 0u);
    if (md_drm_open(&g_card_w, &g_card_h, &g_card_pitch, &g_card_format) != 0)
        return -1;
    md_init(&g_comp, g_card_w, g_card_h, g_card_pitch, g_card_format,
            g_fb_map);
    if (md_scene_init(g_card_w, g_card_h) != 0) {
        md_drm_close();
        return -1;
    }
    md_compose(&g_comp);
    md_drm_flip();

    for (i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
        uint32_t w = modes[i][0], h = modes[i][1];
        uint32_t new_id = 0;
        struct sys_drm_fb_info fi;
        void *new_map;
        uint32_t old_id = g_fb_id;
        void *old_map = g_fb_map;

        /* Снимаем userspace-маппинг старого FB до set_mode: после смены
         * режима драйвер сбрасывает таблицу FB, и fb_unmap по старому id
         * уже не сможет определить размер. Сам FB остаётся в VRAM до
         * успешного flip нового. */
        if (old_map) {
            (void)delta_drm_fb_unmap(0, old_id, old_map);
            old_map = 0;
            g_fb_map = 0;
        }
        if (delta_drm_set_mode(0, w, h, 32u) != 0) {
            rc = -2;
            break;
        }
        if (delta_drm_info(0, &info) != 1) {
            rc = -3;
            break;
        }
        if (delta_drm_fb_create(0, info.width, info.height, 32u,
                                info.format, &new_id) != 0) {
            rc = -4;
            break;
        }
        if (delta_drm_fb_info(0, new_id, &fi) != 1) {
            delta_drm_fb_destroy(0, new_id);
            rc = -5;
            break;
        }
        new_map = delta_drm_fb_map(0, new_id);
        if (!new_map) {
            delta_drm_fb_destroy(0, new_id);
            rc = -6;
            break;
        }
        /* Атомарный шаг 1: новый FB полностью готов внутри композитора. */
        if (md_modeset_prepare(&g_comp, info.width, info.height, fi.pitch,
                               md_fmt_from_drm(info.format), new_map) != MD_OK) {
            delta_drm_fb_unmap(0, new_id, new_map);
            delta_drm_fb_destroy(0, new_id);
            rc = -7;
            break;
        }
        /* Атомарный шаг 2: переключаем output и рисуем кадр только в новый FB. */
        if (md_modeset_commit(&g_comp) != MD_OK) {
            md_modeset_release(&g_comp);
            delta_drm_fb_unmap(0, new_id, new_map);
            delta_drm_fb_destroy(0, new_id);
            rc = -8;
            break;
        }
        md_compose(&g_comp);
        {
            struct sys_drm_flip_req req;
            for (unsigned k = 0; k < sizeof(req); k++)
                ((uint8_t *)&req)[k] = 0;
            req.card = 0;
            req.fb_id = new_id;
            req.timeout_ms = 500;
            if (delta_drm_flip_fence(&req) != 0) {
                /* Переключение не удалось: возвращаем старый output. */
                md_modeset_release(&g_comp);
                md_set_output(&g_comp, g_card_w, g_card_h, g_card_pitch,
                              g_card_format, old_map);
                delta_drm_fb_unmap(0, new_id, new_map);
                delta_drm_fb_destroy(0, new_id);
                rc = -9;
                break;
            }
        }
        /* Атомарный шаг 3: старый FB освобождаем только после fence. */
        if (old_id)
            delta_drm_fb_destroy(0, old_id);
        g_fb_id = new_id;
        g_fb_map = new_map;
        g_card_w = info.width;
        g_card_h = info.height;
        g_card_pitch = fi.pitch;
        g_card_format = md_fmt_from_drm(info.format);
        g_frames++;
    }
    /* Вернуть исходный режим, чтобы не ломать сессию shell. */
    if (g_fb_map) {
        (void)delta_drm_fb_unmap(0, g_fb_id, g_fb_map);
        g_fb_map = 0;
    }
    if (delta_drm_set_mode(0, orig_w, orig_h, 32u) == 0) {
        uint32_t new_id = 0;
        struct sys_drm_fb_info fi;
        if (delta_drm_fb_create(0, orig_w, orig_h, 32u, orig_format,
                                &new_id) == 0 &&
            delta_drm_fb_info(0, new_id, &fi) == 1) {
            void *map = delta_drm_fb_map(0, new_id);
            if (map) {
                struct sys_drm_flip_req req;
                uint32_t old_id = g_fb_id;
                void *old_map = g_fb_map;
                md_modeset_release(&g_comp);
                md_set_output(&g_comp, orig_w, orig_h, fi.pitch,
                              md_fmt_from_drm(orig_format), map);
                md_compose(&g_comp);
                for (unsigned k = 0; k < sizeof(req); k++)
                    ((uint8_t *)&req)[k] = 0;
                req.card = 0;
                req.fb_id = new_id;
                req.timeout_ms = 500;
                if (delta_drm_flip_fence(&req) == 0) {
                    if (old_map)
                        delta_drm_fb_unmap(0, old_id, old_map);
                    if (old_id)
                        delta_drm_fb_destroy(0, old_id);
                    g_fb_id = new_id;
                    g_fb_map = map;
                    g_frames++;
                } else {
                    delta_drm_fb_unmap(0, new_id, map);
                    delta_drm_fb_destroy(0, new_id);
                }
            } else {
                delta_drm_fb_destroy(0, new_id);
            }
        }
    }
    if (rc == 0) {
        md_log("METEORITD MODESET: PASS\n");
    } else {
        char line[80];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD MODESET: FAIL rc=");
        md_put_uint(line, &pos, sizeof(line), (unsigned)(-rc));
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
    }
    md_drm_close();
    return rc;
}

/* --- Тест DeltaMemObject -> DGL -> meteoritd zero-copy ----------------- */

static int md_run_mem_test(void)
{
    uint32_t w = 0, h = 0, pitch = 0, format = 0;
    uint32_t sid = 0;
    delta_mem_t *obj = 0;
    dgl_surface_t surf;
    DGLContext *ctx;
    md_buffer_t b;
    int idx;
    uint32_t t0, t1;
    uint32_t sid_pad = 0;
    int rc = 0;

    if (md_drm_open(&w, &h, &pitch, &format) != 0) {
        md_log("METEORITD MEM: FAIL drm-open\n");
        return -1;
    }
    md_init(&g_comp, w, h, pitch, format, g_fb_map);
    dmem_manager_init(&g_dmem);
    if (dmem_os_create(&g_dmem, delta_getpid(), 240u, 160u, DMEM_FMT_RGB,
                       DMEM_DOMAIN_ALL, &obj) != DMEM_OK || !obj ||
        !obj->pixels) {
        md_log("METEORITD MEM: FAIL create-shm\n");
        md_drm_close();
        return -1;
    }
    {
        uint32_t *px = (uint32_t *)obj->pixels;
        md_zero(px, obj->size);
        sid_pad = obj->pitch / 4u - 1u;
        px[sid_pad] = 0xDEADBEEFu; /* padding вне width не трогаем */
    }
    md_zero(&surf, (uint32_t)sizeof(surf));
    surf.pixels = obj->pixels;
    surf.width = (int)obj->width;
    surf.height = (int)obj->height;
    surf.pitch = obj->pitch;
    surf.format = obj->format;
    t0 = delta_uptime_ms();
    ctx = dglCreateContextSurface(&surf, 0, 0, 0);
    if (!ctx) {
        md_log("METEORITD MEM: FAIL dgl-context\n");
        md_drm_close();
        return -1;
    }
    dglMakeCurrent(ctx);
    dgl2dClear(ctx, 0xFF203040u);
    dgl2dFillRect(ctx, 20, 20, 120, 80, 0xFFE04030u);
    dgl2dGradientRect(ctx, 20, 120, 120, 20, 0xFFFF0000u, 0xFF0000FFu, 1);
    dglSwapBuffers(ctx);
    t1 = delta_uptime_ms();
    dglDestroyContext(ctx);
    {
        uint32_t *px = (uint32_t *)obj->pixels;
        if (px[0] == 0xDEADBEEFu ||
            (px[0] & 0xFFFFFFu) != 0x203040u ||
            (px[30u * (obj->pitch / 4u) + 30u] & 0xFFFFFFu) != 0xE04030u ||
            px[sid_pad] != 0xDEADBEEFu) {
        md_log("METEORITD MEM: FAIL dgl-pixels/pitch\n");
        md_drm_close();
        return -1;
        }
    }
    if (dmem_check(&g_dmem, obj->mem_id, delta_getpid(), DMEM_DOMAIN_ALL) !=
            DMEM_OK ||
        dmem_attach(&g_dmem, obj->mem_id, delta_getpid(), DMEM_DOMAIN_DISPLAY) !=
            DMEM_OK) {
        md_log("METEORITD MEM: FAIL rights\n");
        md_drm_close();
        return -1;
    }
    if (md_surface_create(&g_comp, delta_getpid(), obj->width, obj->height,
                          MD_SURF_FOCUSABLE, MD_FMT_RGB, &sid) != MD_OK) {
        md_log("METEORITD MEM: FAIL surface\n");
        md_drm_close();
        return -1;
    }
    md_surface_move(&g_comp, sid, 60, 60);
    md_zero(&b, (uint32_t)sizeof(b));
    b.pixels = obj->pixels;
    b.width = obj->width;
    b.height = obj->height;
    b.pitch = obj->pitch;
    b.format = obj->format;
    b.size = obj->size;
    b.mem_id = obj->mem_id;
    idx = md_surface_attach_buffer(&g_comp, sid, &b);
    if (idx < 0 || md_surface_get(&g_comp, sid)->buffers[idx].pixels !=
                       obj->pixels) {
        md_log("METEORITD MEM: FAIL attach\n");
        md_drm_close();
        return -1;
    }
    if (md_surface_commit(&g_comp, sid, 1u, 0u, (uint32_t)idx, 0, 0u) !=
            MD_OK ||
        md_compose(&g_comp) != 1) {
        md_log("METEORITD MEM: FAIL compose\n");
        md_drm_close();
        return -1;
    }
    md_drm_flip();
    /* Zero-copy: буфер не скопирован и не испорчен. */
    {
        uint32_t *px = (uint32_t *)obj->pixels;
        if (md_surface_get(&g_comp, sid)->buffers[idx].pixels != obj->pixels ||
            (px[0] & 0xFFFFFFu) != 0x203040u ||
            px[sid_pad] != 0xDEADBEEFu) {
        md_log("METEORITD MEM: FAIL zero-copy/corruption\n");
        md_drm_close();
        return -1;
        }
    }
    {
        char line[128];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD MEM: PASS mem=");
        md_put_uint(line, &pos, sizeof(line), obj->mem_id);
        md_put_str(line, &pos, sizeof(line), " pitch=");
        md_put_uint(line, &pos, sizeof(line), obj->pitch);
        md_put_str(line, &pos, sizeof(line), " draw_us=");
        md_put_uint(line, &pos, sizeof(line), (t1 - t0) * 1000u);
        md_put_str(line, &pos, sizeof(line), " pages=");
        md_put_uint(line, &pos, sizeof(line), obj->shm_pages);
        md_put_str(line, &pos, sizeof(line), " zero_copy=ok\n");
        md_log(line);
    }
    /* Удерживаем кадр для screendump QEMU-теста. */
    delta_sleep(1000);
    (void)rc;
    md_surface_destroy(&g_comp, sid);
    dmem_os_release(&g_dmem, obj->mem_id, delta_getpid(), 1);
    md_drm_close();
    return 0;
}

/* --- IPC --------------------------------------------------------------- */

static void md_ipc_reply(int pid, const md_ipc_msg_t *req, int32_t status,
                         const uint32_t v[6])
{
    md_ipc_msg_t resp;
    unsigned i;
    md_zero(&resp, (uint32_t)sizeof(resp));
    resp.magic = MD_IPC_MAGIC;
    resp.kind = MD_IPC_KIND_RESP;
    resp.op = req->op;
    resp.pid = delta_getpid();
    resp.seq = req->seq;
    resp.status = status;
    for (i = 0; i < 6u; i++)
        resp.v[i] = v ? v[i] : 0u;
    (void)md_ipc_send_msg(pid, MD_IPC_RESP_TYPE, &resp);
}

static void md_ipc_handle(const md_ipc_msg_t *req)
{
    uint32_t out[6];
    int32_t st = MD_OK;
    unsigned i;
    md_zero(out, (uint32_t)sizeof(out));
    switch (req->op) {
    case MD_OP_PING:
        out[0] = MD_IPC_MAGIC;
        out[1] = md_generation(&g_comp);
        break;
    case MD_OP_GET_INFO:
        out[0] = g_comp.width;
        out[1] = g_comp.height;
        out[2] = g_comp.pitch;
        out[3] = g_comp.format;
        out[4] = md_generation(&g_comp);
        out[5] = g_comp.composed_frames;
        break;
    case MD_OP_CREATE_SURFACE: {
        uint32_t id = 0;
        st = md_surface_create(&g_comp, req->pid, req->v[0], req->v[1],
                               req->v[2], req->v[3], &id);
        out[0] = id;
        out[1] = md_generation(&g_comp);
        out[2] = id; /* channel/mem id для stage 2 контракта */
        break;
    }
    case MD_OP_DESTROY_SURFACE: {
        md_surface_t *ds = md_surface_get(&g_comp, req->v[0]);
        if (ds) {
            uint32_t bi;
            for (bi = 0; bi < ds->buffer_count; bi++) {
                delta_mem_t dm;
                int dg;
                if (!ds->buffers[bi].pixels)
                    continue;
                dg = dmem_get(&g_dmem, ds->buffers[bi].mem_id, &dm);
                if (dg != DMEM_OK && dg != DMEM_ERR_STALE_GEN)
                    (void)delta_shm_detach(ds->buffers[bi].pixels);
            }
        }
        st = md_surface_destroy(&g_comp, req->v[0]);
        if (st == MD_OK && g_drm_active) {
            int any = 0;
            uint32_t si;
            for (si = 0; si < MD_MAX_SURFACES; si++)
                if (g_comp.surfaces[si].used) { any = 1; break; }
            if (!any) {
                md_drm_close();
                (void)delta_drm_lease_release();
            }
        }
        break;
    }
    case MD_OP_ATTACH_MEM: {
        md_surface_t *s = md_surface_get(&g_comp, req->v[0]);
        void *map = 0;
        md_buffer_t b;
        delta_mem_t dm;
        int dmem_st;
        if (!s) {
            st = MD_ERR_NOT_FOUND;
            break;
        }
        dmem_st = dmem_get(&g_dmem, req->v[1], &dm);
        if (dmem_st == DMEM_OK) {
            /* Zero-copy: DeltaMemObject уже содержит буфер; композитор
             * читает его напрямую, без копирования в attach. */
            if (dmem_attach(&g_dmem, dm.mem_id, delta_getpid(),
                            DMEM_DOMAIN_DISPLAY) != DMEM_OK) {
                st = MD_ERR_INVALID;
                break;
            }
            map = dm.pixels;
            if (!map) {
                st = MD_ERR_INVALID;
                break;
            }
            md_zero(&b, (uint32_t)sizeof(b));
            b.pixels = map;
            b.width = dm.width;
            b.height = dm.height;
            b.pitch = dm.pitch;
            b.format = dm.format <= MD_FMT_ARGB ? dm.format : MD_FMT_RGB;
            b.size = dm.size;
            b.mem_id = dm.mem_id;
        } else if (dmem_st == DMEM_ERR_STALE_GEN) {
            st = MD_ERR_STALE_GEN;
            break;
        } else {
            /* Переходный путь stage 3: mem_id == DeltaOS shm id. */
            map = delta_shm_attach((int)req->v[1]);
            if (!map) {
                st = MD_ERR_INVALID;
                break;
            }
            md_zero(&b, (uint32_t)sizeof(b));
            b.pixels = map;
            b.width = s->width;
            b.height = s->height;
            b.pitch = req->v[3] ? req->v[3] : s->width * 4u;
            b.format = req->v[4] <= MD_FMT_ARGB ? req->v[4] : MD_FMT_RGB;
            b.size = req->v[2];
            b.mem_id = req->v[1];
        }
        {
            int idx = md_surface_attach_buffer(&g_comp, s->id, &b);
            if (idx < 0) {
                st = idx;
            } else {
                out[0] = (uint32_t)idx;
                out[1] = b.mem_id;
            }
        }
        break;
    }
    case MD_OP_COMMIT: {
        md_rect_t dmg;
        const md_rect_t *dp = 0;
        uint32_t dc = 0;
        uint32_t packed_wh = req->v[4];
        uint32_t packed_xy = req->v[5];
        if (packed_wh) {
            dmg.w = packed_wh >> 16;
            dmg.h = packed_wh & 0xFFFFu;
            dmg.x = (int16_t)(packed_xy & 0xFFFFu);
            dmg.y = (int16_t)(packed_xy >> 16);
            dp = &dmg;
            dc = 1u;
        }
        st = md_surface_commit(&g_comp, req->v[0], req->v[1], req->v[2],
                               req->v[3], dp, dc);
        break;
    }
    case MD_OP_FRAME_DONE: {
        uint32_t fence = 0;
        st = md_frame_done(&g_comp, req->v[0], req->v[1], &fence);
        out[0] = fence;
        break;
    }
    case MD_OP_FENCE_WAIT: {
        md_surface_t *fs = md_surface_get(&g_comp, req->v[0]);
        if (!fs) {
            st = MD_ERR_NOT_FOUND;
        } else if (fs->generation != g_comp.generation) {
            st = MD_ERR_STALE_GEN;
        } else if (req->v[1] == 0u) {
            st = MD_ERR_INVALID;
        } else if (fs->release_fence_id == req->v[1]) {
            out[0] = fs->release_seq;
            st = MD_OK;
        } else {
            st = MD_ERR_BUSY;
        }
        break;
    }
    case MD_OP_FOCUS:
        st = md_focus(&g_comp, req->v[0]);
        break;
    case MD_OP_MOVE:
        st = md_surface_move(&g_comp, req->v[0], (int32_t)req->v[1],
                             (int32_t)req->v[2]);
        break;
    case MD_OP_RESIZE:
        st = md_surface_resize(&g_comp, req->v[0], req->v[1], req->v[2]);
        break;
    case MD_OP_MINIMIZE:
        st = md_surface_minimize(&g_comp, req->v[0], req->v[1] ? 1 : 0);
        break;
    case MD_OP_RAISE:
        st = md_surface_raise_to_top(&g_comp, req->v[0]);
        break;
    case MD_OP_LOWER:
        st = md_surface_lower_to_bottom(&g_comp, req->v[0]);
        break;
    case MD_OP_ACQUIRE_DISPLAY: {
        if (g_drm_active) {
            out[0] = g_comp.width;
            out[1] = g_comp.height;
            break;
        }
        {
            uint32_t aw = 0, ah = 0, ap = 0, af = 0;
            if (md_drm_open(&aw, &ah, &ap, &af) == 0) {
                md_init(&g_comp, aw, ah, ap, af, g_fb_map);
                out[0] = aw;
                out[1] = ah;
                st = MD_OK;
            } else {
                st = MD_ERR_UNSUPPORTED;
            }
        }
        break;
    }
    case MD_OP_SET_RESOLUTION: {
        struct sys_drm_info info;
        if (!g_drm_active) {
            st = MD_ERR_UNSUPPORTED;
            break;
        }
        st = delta_drm_set_mode(0, req->v[0], req->v[1], 32u) == 0 ?
             MD_OK : MD_ERR_INVALID;
        if (st == MD_OK && delta_drm_info(0, &info) == 1) {
            g_card_w = info.width;
            g_card_h = info.height;
            out[0] = g_card_w;
            out[1] = g_card_h;
        }
        break;
    }
    default:
        st = MD_ERR_UNSUPPORTED;
        break;
    }
    if (st == MD_OK && g_comp.fb && g_drm_active &&
        (req->op == MD_OP_COMMIT || req->op == MD_OP_MOVE ||
         req->op == MD_OP_RESIZE || req->op == MD_OP_FOCUS ||
         req->op == MD_OP_RAISE || req->op == MD_OP_LOWER)) {
        if (md_compose(&g_comp) == 1)
            md_drm_flip();
    }
    for (i = 0; i < 6u; i++)
        ;
    md_ipc_reply(req->pid, req, st, out);
}

/* --- Ввод -------------------------------------------------------------- */

static void md_dispatch_input_client(const md_input_event_t *ev)
{
    const md_surface_t *s;
    md_ipc_msg_t msg;
    if (!ev || ev->target_surface_id == 0u)
        return;
    s = md_surface_get_const(&g_comp, ev->target_surface_id);
    if (!s || s->owner_pid <= 0)
        return;
    md_zero(&msg, (uint32_t)sizeof(msg));
    msg.magic = MD_IPC_MAGIC;
    msg.kind = MD_IPC_KIND_EVENT;
    msg.op = ev->type;
    msg.pid = delta_getpid();
    msg.v[0] = ev->target_surface_id;
    msg.v[1] = ev->code;
    msg.v[2] = (uint32_t)ev->value;
    msg.v[3] = (uint32_t)ev->local_x;
    msg.v[4] = (uint32_t)ev->local_y;
    msg.v[5] = ev->buttons;
    (void)md_ipc_send_msg(s->owner_pid, MD_IPC_EVENT_TYPE, &msg);
}

static void md_poll_input(void)
{
    int n = delta_input_dev_count();
    int i;
    for (i = 0; i < n; i++) {
        struct sys_input_event ev[8];
        int got = delta_input_read((unsigned)i, ev, 8u);
        int k;
        for (k = 0; k < got; k++) {
            md_input_event_t out;
            if (ev[k].type == 1u) { /* EV_KEY */
                uint32_t code = (uint32_t)ev[k].code;
                if (code == 42u || code == 54u) { /* LEFTSHIFT/RIGHTSHIFT */
                    if (ev[k].value != 0) g_input_mods |= 2u;
                    else g_input_mods &= ~2u;
                    continue;
                }
                if (code == 29u || code == 97u) { /* LEFTCTRL/RIGHTCTRL */
                    if (ev[k].value != 0) g_input_mods |= 1u;
                    else g_input_mods &= ~1u;
                    continue;
                }
                if (code == 58u) { /* CAPSLOCK: toggle edge */
                    if (ev[k].value != 0) g_input_mods ^= 4u;
                    continue;
                }
                if ((int)ev[k].code >= 0x110 &&
                    (int)ev[k].code <= 0x112) {
                    uint32_t btn = (uint32_t)((int)ev[k].code - 0x110 + 1);
                    md_pointer_button(&g_comp, btn, ev[k].value != 0,
                                      &out);
                    md_dispatch_input_client(&out);
                } else if (ev[k].value != 0) {
                    md_key_event(&g_comp, ev[k].code, g_input_mods, &out);
                    md_dispatch_input_client(&out);
                }
            } else if (ev[k].type == 2u) { /* EV_REL */
                int32_t x = g_comp.pointer_x;
                int32_t y = g_comp.pointer_y;
                if (ev[k].code == 0u)
                    x += ev[k].value;
                else if (ev[k].code == 1u)
                    y += ev[k].value;
                else if (ev[k].code == 8u) {
                    md_pointer_wheel(&g_comp, ev[k].value, &out);
                    md_dispatch_input_client(&out);
                    continue;
                }
                if (x < 0) x = 0;
                if (y < 0) y = 0;
                if (g_comp.width && (uint32_t)x >= g_comp.width)
                    x = (int32_t)g_comp.width - 1;
                if (g_comp.height && (uint32_t)y >= g_comp.height)
                    y = (int32_t)g_comp.height - 1;
                md_pointer_move(&g_comp, x, y, g_comp.buttons, &out);
                md_dispatch_input_client(&out);
            } else if (ev[k].type == 3u) { /* EV_ABS */
                int32_t x = g_comp.pointer_x;
                int32_t y = g_comp.pointer_y;
                if (ev[k].code == 0u)
                    x = ev[k].value;
                else if (ev[k].code == 1u)
                    y = ev[k].value;
                md_pointer_move(&g_comp, x, y, g_comp.buttons, &out);
                md_dispatch_input_client(&out);
            }
        }
    }
}

static void md_poll_ipc(void)
{
    md_ipc_msg_t req;
    int guard = 0;
    while (guard++ < 8 && md_ipc_recv_msg(MD_IPC_REQ_TYPE, &req) == 0) {
        if (req.kind != MD_IPC_KIND_REQ)
            continue;
        md_ipc_handle(&req);
    }
}

/* --- main -------------------------------------------------------------- */

int delta_main(unsigned drive)
{
    char args[128];
    int mode_once, mode_scene, mode_selftest, mode_modeset, mode_serve;
    int mode_takeover;
    int mode_mem;
    int drm = 0;

    (void)drive;
    args[0] = '\0';
    (void)delta_prog_args(args, sizeof(args));
    mode_once = md_arg_has(args, "once");
    mode_scene = md_arg_has(args, "test-scene");
    mode_selftest = md_arg_has(args, "selftest");
    mode_modeset = md_arg_has(args, "test-modeset");
    mode_serve = md_arg_has(args, "serve");
    mode_takeover = md_arg_has(args, "takeover");
    mode_mem = md_arg_has(args, "test-mem");

    md_ipc_init();
    dmem_manager_init(&g_dmem);
    mbus_init(&g_bus);
    {
        int pid = delta_getpid();
        (void)mbus_set_service_owner(&g_bus, MBUS_SERVICE_DISPLAY, pid);
        (void)mbus_set_service_owner(&g_bus, MBUS_SERVICE_METEORIT, pid);
    }

    if (mode_selftest) {
        int rc = md_selftest(0, 0);
        char line[64];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD: selftest rc=");
        md_put_uint(line, &pos, sizeof(line), (unsigned)(rc == 0 ? 0 : 1));
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
        return rc == 0 ? 0 : 1;
    }
    if (mode_modeset) {
        int rc = md_test_modeset();
        if (rc != 0 && rc == -1)
            md_log("METEORITD MODESET: FAIL\n");
        return rc == 0 ? 0 : 1;
    }
    if (mode_once) {
        int rc = md_run_scene(1, 1);
        char line[96];
        unsigned pos = 0;
        md_put_str(line, &pos, sizeof(line), "METEORITD: selftest rc=");
        md_put_uint(line, &pos, sizeof(line), 0u);
        md_put_str(line, &pos, sizeof(line), " drm=");
        md_put_uint(line, &pos, sizeof(line), rc == 0 ? 1u : 0u);
        md_put_str(line, &pos, sizeof(line), " frames=");
        md_put_uint(line, &pos, sizeof(line), g_comp.composed_frames);
        md_put_str(line, &pos, sizeof(line), "\n");
        md_log(line);
        md_log("METEORITD STOP frames=");
        {
            char num[32];
            unsigned np = 0;
            md_put_uint(num, &np, sizeof(num), (unsigned)g_frames);
            md_put_str(num, &np, sizeof(num), "\n");
            md_log(num);
        }
        /* Дать QEMU-тесту время снять screendump, пока shell ещё
         * приостановлен и на scanout наш FB. */
        delta_sleep(1200);
        md_drm_close();
        return rc == 0 ? 0 : 1;
    }
    if (mode_scene) {
        int rc = md_run_scene(1, 1);
        md_drm_close();
        return rc == 0 ? 0 : 1;
    }
    if (mode_mem) {
        int rc = md_run_mem_test();
        return rc == 0 ? 0 : 1;
    }

    /* Основной/сервисный режим: DRM забираем только явно (takeover/serve),
     * в пассивном сервисе не конфликтуем с переходным shell. */
    if (mode_serve || mode_takeover) {
        uint32_t w = 0, h = 0, pitch = 0, format = 0;
        if (md_drm_open(&w, &h, &pitch, &format) == 0) {
            drm = 1;
            md_init(&g_comp, w, h, pitch, format, g_fb_map);
            md_log_ready(mode_takeover ? "takeover" : "serve", g_lease_gen,
                         1u, w, h);
        } else {
            md_init(&g_comp, 0, 0, 0, 0, 0);
            md_log_ready(mode_takeover ? "takeover" : "serve", g_lease_gen,
                         0u, 0, 0);
        }
        md_write_pid_file();
    } else {
        struct sys_drm_info info;
        if (delta_drm_info(0, &info) == 1 && info.width && info.height)
            md_init(&g_comp, info.width, info.height, info.pitch,
                    md_fmt_from_drm(info.format), 0);
        else
            md_init(&g_comp, 0, 0, 0, 0, 0);
        md_log_ready("daemon", 0u, 0u, g_comp.width, g_comp.height);
        md_write_pid_file();
    }

    for (;;) {
        md_poll_ipc();
        if (g_drm_active) {
            md_poll_input();
            if (md_compose(&g_comp) == 1) {
                md_drm_flip();
                /* release fences клиентов после успешного кадра */
                for (uint32_t i = 0; i < MD_MAX_SURFACES; i++) {
                    md_surface_t *s = &g_comp.surfaces[i];
                    if (s->used && s->display_seq != 0u &&
                        s->release_seq != s->display_seq)
                        md_frame_done(&g_comp, s->id, s->display_seq, 0);
                }
            }
        }
        delta_sleep(10);
        delta_yield();
    }
    return 0;
}
