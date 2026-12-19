/* waylandtest — проверка Wayland-слоя DeltaOS (TODO 4.2.1/4.2.2) в QEMU:
 * wire/loopback, wl_display/wl_registry, wl_surface/wl_buffer, wl_shm,
 * wl_drm, xdg_shell (configure/ack, title, maximize/fullscreen),
 * xdg-decoration, wl_seat/input, gtk_shell и интеграция с DRM WM и SHM. */

#include "libdelta.h"
#include "deltaway.h"

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static int fails;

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

#define MAX_REC 128
typedef struct rec_msg {
    uint32_t object;
    uint16_t opcode;
    uint16_t size;
    uint8_t payload[64];
    uint32_t plen;
} rec_msg_t;

typedef struct collector {
    rec_msg_t msgs[MAX_REC];
    uint32_t count;
} collector_t;

static wl_server_t g_srv;
static wl_client_state_t g_cli;
static wl_drm_backend_t g_backend;
static wl_input_state_t g_input;
static collector_t g_col;
static int g_slot;

static void collect_cb(void *user, const wl_msg_t *m)
{
    collector_t *c = (collector_t *)user;
    rec_msg_t *r;
    uint32_t i, n;
    if (c->count >= MAX_REC)
        return;
    r = &c->msgs[c->count++];
    r->object = m->object;
    r->opcode = m->opcode;
    r->size = m->size;
    n = m->payload_len;
    if (n > sizeof(r->payload))
        n = (uint32_t)sizeof(r->payload);
    r->plen = n;
    for (i = 0; i < n; i++)
        r->payload[i] = m->payload[i];
}

static int pump(void)
{
    g_col.count = 0;
    if (wl_loopback_submit(&g_srv, &g_cli, g_slot) != 0)
        return -1;
    if (wl_client_dispatch(&g_cli, collect_cb, &g_col) != 0)
        return -1;
    return 0;
}

static const rec_msg_t *rec_find(const collector_t *c, uint32_t object,
                                 uint16_t opcode, uint32_t idx)
{
    uint32_t i, n = 0;
    for (i = 0; i < c->count; i++) {
        if (c->msgs[i].object == object && c->msgs[i].opcode == opcode) {
            if (n == idx)
                return &c->msgs[i];
            n++;
        }
    }
    return 0;
}

static uint32_t rec_count(const collector_t *c, uint32_t object,
                          uint16_t opcode)
{
    uint32_t i, n = 0;
    for (i = 0; i < c->count; i++) {
        if (c->msgs[i].object == object && c->msgs[i].opcode == opcode)
            n++;
    }
    return n;
}

static void rec_reader(const rec_msg_t *m, wl_reader_t *r)
{
    wl_reader_init(r, m->payload, m->plen);
}

static uint32_t reg_id, comp_id, shm_id, seat_id, wm_id, drm_id, deco_mgr_id,
    gtk_shell_id;

static int bind_all(void)
{
    uint32_t i, name, version, fmt[2], nfmt = 0;
    char iface[64];
    wl_reader_t r;
    const rec_msg_t *m;

    reg_id = wl_client_get_registry(&g_cli);
    if (!check(reg_id != 0 && pump() == 0, "get_registry") ||
        !check(rec_count(&g_col, reg_id, 0) == 7, "7 globals advertised"))
        return 0;
    for (i = 0; i < 7u; i++) {
        m = rec_find(&g_col, reg_id, 0, i);
        if (!check(m != 0, "global event"))
            return 0;
        rec_reader(m, &r);
        if (!check(wl_get_u32(&r, &name) == 0 &&
                   wl_get_string(&r, iface, sizeof(iface)) == 0 &&
                   wl_get_u32(&r, &version) == 0 && iface[0] && version > 0,
                   "global payload"))
            return 0;
    }
    comp_id = wl_client_registry_bind(&g_cli, reg_id, WL_GLOBAL_COMPOSITOR,
                                      "wl_compositor",
                                      WL_COMPOSITOR_VERSION);
    shm_id = wl_client_registry_bind(&g_cli, reg_id, WL_GLOBAL_SHM, "wl_shm",
                                     WL_SHM_VERSION);
    seat_id = wl_client_registry_bind(&g_cli, reg_id, WL_GLOBAL_SEAT,
                                      "wl_seat", WL_SEAT_VERSION);
    wm_id = wl_client_registry_bind(&g_cli, reg_id, WL_GLOBAL_XDG_WM_BASE,
                                    "xdg_wm_base",
                                    WL_XDG_WM_BASE_VERSION);
    drm_id = wl_client_registry_bind(&g_cli, reg_id, WL_GLOBAL_DRM, "wl_drm",
                                     WL_DRM_VERSION);
    deco_mgr_id = wl_client_registry_bind(&g_cli, reg_id, WL_GLOBAL_DECORATION,
                                          "zxdg_decoration_manager_v1",
                                          WL_DECORATION_VERSION);
    gtk_shell_id = wl_client_registry_bind(&g_cli, reg_id, WL_GLOBAL_GTK_SHELL,
                                           "gtk_shell1",
                                           WL_GTK_SHELL_VERSION);
    if (!check(comp_id && shm_id && seat_id && wm_id && drm_id &&
               deco_mgr_id && gtk_shell_id && pump() == 0, "bind all"))
        return 0;
    for (i = 0; i < g_col.count && nfmt < 2u; i++) {
        if (g_col.msgs[i].object == shm_id && g_col.msgs[i].opcode == 0) {
            rec_reader(&g_col.msgs[i], &r);
            if (wl_get_u32(&r, &fmt[nfmt]) == 0)
                nfmt++;
        }
    }
    check(nfmt == 2 && fmt[0] == WL_SHM_FORMAT_ARGB8888 &&
          fmt[1] == WL_SHM_FORMAT_XRGB8888, "wl_shm formats");
    m = rec_find(&g_col, seat_id, 0, 0);
    check(m != 0, "seat capabilities event");
    if (m) {
        rec_reader(m, &r);
        check(wl_get_u32(&r, &name) == 0 &&
              (name & WL_SEAT_CAPABILITY_KEYBOARD) &&
              (name & WL_SEAT_CAPABILITY_POINTER), "seat capabilities bits");
    }
    m = rec_find(&g_col, drm_id, 0, 0);
    check(m != 0, "wl_drm device event");
    if (m) {
        rec_reader(m, &r);
        check(wl_get_string(&r, iface, sizeof(iface)) == 0 &&
              iface[0], "wl_drm device name");
    }
    check(rec_count(&g_col, drm_id, 1) == 2, "wl_drm formats");
    m = rec_find(&g_col, gtk_shell_id, 0, 0);
    check(m != 0, "gtk_shell capabilities event");
    check(wl_client_drm_authenticate(&g_cli, drm_id, 1u) == 0 &&
          pump() == 0 && rec_find(&g_col, drm_id, 2, 0) != 0,
          "wl_drm authenticated");
    return 1;
}

static int win_lookup(unsigned win_id, struct sys_drm_win_info *info)
{
    struct sys_drm_win_info list[DRM_WIN_MAX];
    int n, i;
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    for (i = 0; i < n; i++) {
        if (list[i].id == win_id) {
            if (info)
                *info = list[i];
            return 1;
        }
    }
    return 0;
}

static int find_display_error(void)
{
    wl_reader_t r;
    uint32_t object = 0, code = 0;
    char text[64];
    const rec_msg_t *m = rec_find(&g_col, WL_DISPLAY_ID, 0, 0);
    if (!m)
        return 0;
    rec_reader(m, &r);
    if (wl_get_u32(&r, &object) != 0 || wl_get_u32(&r, &code) != 0 ||
        wl_get_string(&r, text, sizeof(text)) != 0 || text[0] == '\0')
        return 0;
    return 1;
}

static void say_display_error(void)
{
    wl_reader_t r;
    uint32_t object = 0, code = 0;
    char text[64];
    const rec_msg_t *m = rec_find(&g_col, WL_DISPLAY_ID, 0, 0);
    if (!m) {
        say("display: no error event\n");
        return;
    }
    rec_reader(m, &r);
    if (wl_get_u32(&r, &object) == 0 && wl_get_u32(&r, &code) == 0 &&
        wl_get_string(&r, text, sizeof(text)) == 0) {
        say("display error: ");
        say(text);
        say("\n");
    }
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

static uint32_t rgb_raw(uint32_t format, uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xFFu;
    uint32_t g = (rgb >> 8) & 0xFFu;
    uint32_t b = rgb & 0xFFu;

    if (format == 1u)
        return (b << 16) | (g << 8) | r;
    return (r << 16) | (g << 8) | b;
}

static uint32_t g_shmid;

static void cleanup_all(void)
{
    struct sys_drm_fb_info fi;
    uint32_t id;

    if (g_slot >= 0) {
        wl_server_remove_client(&g_srv, g_slot);
        g_slot = -1;
    }
    if (g_shmid) {
        (void)delta_shm_destroy((int)g_shmid);
        g_shmid = 0;
    }
    for (id = 1; id <= DRM_WIN_MAX; id++)
        (void)delta_drm_win_destroy(id);
    for (id = 2; id <= DRM_MAX_FBS; id++) {
        if (delta_drm_fb_info(0, id, &fi) == 1)
            (void)delta_drm_fb_destroy(0, id);
    }
}

static uint32_t latest_configure_serial(uint32_t xdg_obj, int *ok)
{
    const rec_msg_t *m = rec_find(&g_col, xdg_obj, 0, 0);
    wl_reader_t r;
    uint32_t s = 0;

    *ok = 0;
    if (!m)
        return 0;
    rec_reader(m, &r);
    if (wl_get_u32(&r, &s) == 0 && s != 0)
        *ok = 1;
    return s;
}

static int toplevel_configure_info(uint32_t tl_obj, int32_t *w, int32_t *h,
                                   uint32_t *states, uint32_t *nstates)
{
    const rec_msg_t *m = rec_find(&g_col, tl_obj, 0, 0);
    wl_reader_t r, sr;
    const uint8_t *data = 0;
    uint32_t len = 0, i;

    if (!m)
        return 0;
    rec_reader(m, &r);
    if (wl_get_i32(&r, w) != 0 || wl_get_i32(&r, h) != 0 ||
        wl_get_array(&r, &data, &len) != 0)
        return 0;
    *nstates = len / 4u;
    if (*nstates > 8u)
        *nstates = 8u;
    wl_reader_init(&sr, data, len);
    for (i = 0; i < *nstates; i++) {
        if (wl_get_u32(&sr, &states[i]) != 0)
            return 0;
    }
    return 1;
}

int test_wayland_run(unsigned drive)
{
    struct sys_drm_info dinfo;
    struct sys_drm_fb_info fi;
    struct sys_drm_win_info wi, list[DRM_WIN_MAX];
    const rec_msg_t *m;
    wl_reader_t r;
    uint32_t surface, xdg_surface, toplevel, pool, buffer1, buffer2, frame;
    uint32_t deco, gtk_gs, kb, ptr;
    uint32_t serial, oserial, nstates, states[8], evs[5];
    uint32_t fb1, fb2, drmsfb = 0;
    int32_t cw, ch, sx, sy, fixed_x, fixed_y;
    int shmid, ok, n;
    void *shm_ptr, *map;
    volatile uint32_t *px;
    unsigned i;

    (void)drive;
    fails = 0;
    g_slot = -1;
    g_shmid = 0;
    cleanup_all();
    if (!check(delta_drm_info(0, &dinfo) == 1 && dinfo.width && dinfo.height,
               "DRM info")) {
        cleanup_all();
        return 1;
    }
    if (!check(wl_drm_backend_init(&g_backend, &g_srv) == 0,
               "DRM backend init")) {
        cleanup_all();
        return 1;
    }
    g_slot = wl_server_add_client(&g_srv);
    if (!check(g_slot >= 0, "add Wayland client")) {
        cleanup_all();
        return 1;
    }
    wl_client_init(&g_cli);
    wl_input_state_init(&g_input);

    shmid = delta_shm_create(0, 32768);
    if (!check(shmid > 0, "shm create")) {
        cleanup_all();
        return 1;
    }
    g_shmid = (uint32_t)shmid;
    shm_ptr = delta_shm_attach(shmid);
    if (!check(shm_ptr != 0, "shm attach")) {
        cleanup_all();
        return 1;
    }
    px = (volatile uint32_t *)shm_ptr;
    for (i = 0; i < 64u * 64u; i++)
        px[i] = 0xFF00FF00u;
    for (i = 0; i < 64u * 64u; i++)
        px[64u * 64u + i] = 0xFF0000FFu;
    (void)delta_shm_detach(shm_ptr);

    if (!bind_all()) {
        cleanup_all();
        return 1;
    }

    surface = wl_client_compositor_create_surface(&g_cli, comp_id);
    xdg_surface = wl_client_xdg_wm_base_get_xdg_surface(&g_cli, wm_id,
                                                        surface);
    toplevel = wl_client_xdg_surface_get_toplevel(&g_cli, xdg_surface);
    if (!check(surface && xdg_surface && toplevel, "create toplevel objects") ||
        !check(wl_client_xdg_toplevel_set_title(&g_cli, toplevel,
                                                "wayland-demo") == 0,
               "set title") ||
        !check(wl_client_xdg_toplevel_set_app_id(&g_cli, toplevel,
                                                 "deltaos.wayland") == 0,
               "set app_id")) {
        cleanup_all();
        return 1;
    }
    pool = wl_client_shm_create_pool(&g_cli, shm_id, (int32_t)g_shmid, 32768);
    buffer1 = wl_client_shm_pool_create_buffer(&g_cli, pool, 0, 64, 64, 256,
                                               WL_SHM_FORMAT_ARGB8888);
    if (!check(pool && buffer1, "shm pool and buffer") ||
        !check(wl_client_surface_attach(&g_cli, surface, buffer1, 0, 0) == 0,
               "attach buffer1") ||
        !check(wl_client_surface_damage(&g_cli, surface, 0, 0, 64, 64) == 0,
               "damage") ||
        !check(wl_client_surface_commit(&g_cli, surface) == 0 &&
               pump() == 0, "initial commit")) {
        cleanup_all();
        return 1;
    }
    m = rec_find(&g_col, toplevel, 0, 0);
    if (!check(m != 0, "initial toplevel configure")) {
        say_display_error();
        cleanup_all();
        return 1;
    }
    rec_reader(m, &r);
    check(wl_get_i32(&r, &cw) == 0 && wl_get_i32(&r, &ch) == 0 &&
          cw == 0 && ch == 0, "configure size 0x0");
    {
        const uint8_t *states_data = 0;
        uint32_t states_len = 0;
        check(wl_get_array(&r, &states_data, &states_len) == 0 &&
              states_len == 0, "configure states empty");
    }
    serial = latest_configure_serial(xdg_surface, &ok);
    check(ok, "initial configure serial");
    check(g_srv.surfaces[0].has_buffer && !g_srv.surfaces[0].mapped &&
          g_srv.surfaces[0].fb_id > 1u, "shm buffer copied into DRM fb");
    check(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                              serial) == 0 &&
          pump() == 0, "ack configure");
    check(g_srv.surfaces[0].mapped && g_srv.surfaces[0].win_id != 0,
          "surface mapped");
    fb1 = g_srv.surfaces[0].fb_id;
    if (check(win_lookup(g_srv.surfaces[0].win_id, &wi), "window listed")) {
        check(wi.fb_id == fb1 && wi.w == 64 && wi.h == 64 &&
              (wi.flags & DRM_WIN_F_DECORATED) &&
              str_eq(wi.title, "wayland-demo"),
              "window fb/geometry/decor/title");
    }
    map = delta_drm_fb_map(0, fb1);
    if (check(map != 0, "map fb1")) {
        uint32_t raw = ((volatile uint32_t *)map)[0] & 0x00FFFFFFu;
        uint32_t expect = rgb_raw(dinfo.format, 0x00FF00) & 0x00FFFFFFu;
        check(raw == expect, "fb1 pixel is green");
        (void)delta_drm_fb_unmap(0, fb1, map);
    }

    frame = wl_client_surface_frame(&g_cli, surface);
    check(frame != 0 && wl_client_surface_commit(&g_cli, surface) == 0 &&
          pump() == 0, "frame commit");
    check(rec_find(&g_col, frame, 0, 0) != 0, "frame callback done");

    buffer2 = wl_client_shm_pool_create_buffer(&g_cli, pool, 16384, 64, 64,
                                               256, WL_SHM_FORMAT_XRGB8888);
    check(buffer2 != 0 &&
          wl_client_surface_attach(&g_cli, surface, buffer2, 0, 0) == 0 &&
          wl_client_surface_commit(&g_cli, surface) == 0 &&
          pump() == 0, "attach buffer2");
    check(rec_find(&g_col, buffer1, 0, 0) != 0, "buffer1 released");
    fb2 = g_srv.surfaces[0].fb_id;
    check(fb2 != fb1 && delta_drm_fb_info(0, fb1, &fi) != 1,
          "old fb destroyed");
    check(win_lookup(g_srv.surfaces[0].win_id, &wi) && wi.fb_id == fb2,
          "window switched to fb2");
    map = delta_drm_fb_map(0, fb2);
    if (check(map != 0, "map fb2")) {
        uint32_t raw = ((volatile uint32_t *)map)[0] & 0x00FFFFFFu;
        uint32_t expect = rgb_raw(dinfo.format, 0x0000FF) & 0x00FFFFFFu;
        check(raw == expect, "fb2 pixel is blue");
        (void)delta_drm_fb_unmap(0, fb2, map);
    }

    deco = wl_client_decoration_get_toplevel_decoration(&g_cli, deco_mgr_id,
                                                        toplevel);
    check(deco != 0 && pump() == 0, "get decoration");
    m = rec_find(&g_col, deco, 0, 0);
    if (check(m != 0, "decoration configure")) {
        rec_reader(m, &r);
        check(wl_get_u32(&r, &oserial) == 0 &&
              oserial == WL_DECORATION_MODE_SERVER_SIDE,
              "decoration server-side");
    }
    check(wl_client_decoration_set_mode(&g_cli, deco,
                                        WL_DECORATION_MODE_CLIENT_SIDE) == 0 &&
          pump() == 0, "decoration client-side request");
    m = rec_find(&g_col, deco, 0, 0);
    if (check(m != 0, "decoration client configure")) {
        rec_reader(m, &r);
        check(wl_get_u32(&r, &oserial) == 0 &&
              oserial == WL_DECORATION_MODE_CLIENT_SIDE,
              "decoration client-side mode");
    }
    check(win_lookup(g_srv.surfaces[0].win_id, &wi) &&
          !(wi.flags & DRM_WIN_F_DECORATED),
          "window undecorated in client-side mode");
    check(wl_client_decoration_set_mode(&g_cli, deco,
                                        WL_DECORATION_MODE_SERVER_SIDE) == 0 &&
          pump() == 0 && win_lookup(g_srv.surfaces[0].win_id, &wi) &&
          (wi.flags & DRM_WIN_F_DECORATED),
          "window decorated restored");

    check(wl_client_xdg_toplevel_set_maximized(&g_cli, toplevel) == 0 &&
          pump() == 0, "maximize");
    check(toplevel_configure_info(toplevel, &cw, &ch, states, &nstates) &&
          cw == 0 && ch == 0 && nstates == 1 &&
          states[0] == WL_XDG_TOPLEVEL_STATE_MAXIMIZED,
          "maximized configure");
    serial = latest_configure_serial(xdg_surface, &ok);
    check(ok && wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                                    serial) == 0 &&
          pump() == 0, "ack maximize");
    check(g_srv.toplevels[0].maximized == 1, "toplevel maximized flag");
    check(wl_client_xdg_toplevel_set_fullscreen(&g_cli, toplevel) == 0 &&
          pump() == 0, "fullscreen");
    check(toplevel_configure_info(toplevel, &cw, &ch, states, &nstates) &&
          cw == 0 && ch == 0 && nstates == 2 &&
          states[0] == WL_XDG_TOPLEVEL_STATE_MAXIMIZED &&
          states[1] == WL_XDG_TOPLEVEL_STATE_FULLSCREEN,
          "fullscreen configure states");
    serial = latest_configure_serial(xdg_surface, &ok);
    check(ok && wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                                    serial) == 0 &&
          pump() == 0, "ack fullscreen");
    check(g_srv.toplevels[0].fullscreen == 1,
          "toplevel fullscreen flag");
    check(wl_client_xdg_toplevel_unset_fullscreen(&g_cli, toplevel) == 0 &&
          pump() == 0, "unset fullscreen");
    serial = latest_configure_serial(xdg_surface, &ok);
    check(ok && wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                                    serial) == 0 &&
          pump() == 0 && g_srv.toplevels[0].fullscreen == 0,
          "fullscreen cleared");
    check(wl_client_xdg_toplevel_unset_maximized(&g_cli, toplevel) == 0 &&
          pump() == 0, "unset maximized");
    serial = latest_configure_serial(xdg_surface, &ok);
    check(ok && wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                                    serial) == 0 &&
          pump() == 0 && g_srv.toplevels[0].maximized == 0,
          "maximized cleared");

    kb = wl_client_seat_get_keyboard(&g_cli, seat_id);
    ptr = wl_client_seat_get_pointer(&g_cli, seat_id);
    check(kb != 0 && ptr != 0 && pump() == 0, "get keyboard/pointer");
    check(g_srv.kb_focus_client == g_slot &&
          g_srv.kb_focus_surface == surface, "keyboard focus set");
    check(wl_server_seat_key(&g_srv, 1234u, 30u,
                             WL_KEYBOARD_KEY_STATE_PRESSED) == 0 &&
          pump() == 0, "seat key");
    m = rec_find(&g_col, kb, 3, 0);
    if (check(m != 0, "key event")) {
        uint32_t ev0 = 0, ev1 = 0, ev2 = 0, ev3 = 0;
        rec_reader(m, &r);
        check(wl_get_u32(&r, &ev0) == 0 && wl_get_u32(&r, &ev1) == 0 &&
              wl_get_u32(&r, &ev2) == 0 && wl_get_u32(&r, &ev3) == 0 &&
              ev0 != 0 && ev1 == 1234u && ev2 == 30u &&
              ev3 == WL_KEYBOARD_KEY_STATE_PRESSED, "key payload");
    }
    check(wl_server_seat_modifiers(&g_srv, 4u, 0u, 0u, 0u) == 0 &&
          pump() == 0, "seat modifiers");
    m = rec_find(&g_col, kb, 4, 0);
    if (check(m != 0, "modifiers event")) {
        uint32_t ev0 = 0, ev1 = 0;
        rec_reader(m, &r);
        check(wl_get_u32(&r, &ev0) == 0 && ev0 != 0 &&
              wl_get_u32(&r, &ev1) == 0 && ev1 == 4u,
              "modifiers payload");
    }

    sx = g_srv.surfaces[0].x;
    sy = g_srv.surfaces[0].y;
    check(wl_server_pointer_motion(&g_srv, 1500u, sx + 10, sy + 20) == 0 &&
          pump() == 0, "pointer motion");
    m = rec_find(&g_col, ptr, 0, 0);
    if (check(m != 0, "pointer enter event")) {
        uint32_t surf_obj = 0;
        rec_reader(m, &r);
        check(wl_get_u32(&r, &evs[0]) == 0 &&
              wl_get_u32(&r, &surf_obj) == 0 && surf_obj == surface &&
              wl_get_fixed(&r, &fixed_x) == 0 && fixed_x == (10 << 8) &&
              wl_get_fixed(&r, &fixed_y) == 0 && fixed_y == (20 << 8),
              "pointer enter payload");
    }
    m = rec_find(&g_col, ptr, 2, 0);
    if (check(m != 0, "pointer motion event")) {
        rec_reader(m, &r);
        check(wl_get_u32(&r, &evs[0]) == 0 && evs[0] == 1500u &&
              wl_get_fixed(&r, &fixed_x) == 0 && fixed_x == (10 << 8) &&
              wl_get_fixed(&r, &fixed_y) == 0 && fixed_y == (20 << 8),
              "pointer motion payload");
    }
    check(rec_find(&g_col, ptr, 5, 0) != 0, "pointer frame");
    check(wl_server_pointer_button(&g_srv, 1501u, WL_BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_PRESSED) == 0 &&
          pump() == 0, "pointer button");
    m = rec_find(&g_col, ptr, 3, 0);
    if (check(m != 0, "pointer button event")) {
        rec_reader(m, &r);
        check(wl_get_u32(&r, &evs[0]) == 0 &&
              wl_get_u32(&r, &evs[1]) == 0 && evs[1] == 1501u &&
              wl_get_u32(&r, &evs[2]) == 0 && evs[2] == WL_BTN_LEFT &&
              wl_get_u32(&r, &evs[3]) == 0 &&
              evs[3] == WL_POINTER_BUTTON_STATE_PRESSED,
              "pointer button payload");
    }
    check(rec_find(&g_col, ptr, 5, 0) != 0, "frame after button");
    check(wl_server_pointer_axis(&g_srv, 1502u, 0u, 120) == 0 &&
          pump() == 0, "pointer axis");
    m = rec_find(&g_col, ptr, 4, 0);
    if (check(m != 0, "pointer axis event")) {
        rec_reader(m, &r);
        check(wl_get_u32(&r, &evs[0]) == 0 && evs[0] == 1502u &&
              wl_get_u32(&r, &evs[1]) == 0 && evs[1] == 0u &&
              wl_get_fixed(&r, &fixed_x) == 0 && fixed_x == 120,
              "pointer axis payload");
    }
    check(wl_server_pointer_motion(&g_srv, 1503u, sx - 10, sy - 10) == 0 &&
          pump() == 0, "pointer move outside");
    check(rec_find(&g_col, ptr, 1, 0) != 0 &&
          g_srv.ptr_focus_client == -1, "pointer leave");
    check(wl_evdev_key_from_delta('a') == 30u &&
          wl_evdev_key_from_delta('1') == 2u &&
          wl_evdev_key_from_delta(KEY_UP) == 103u &&
          wl_evdev_key_from_delta(' ') == 57u &&
          wl_evdev_key_from_delta('?') == 0u, "evdev key mapping");
    wl_server_poll_input(&g_srv, &g_input);
    wl_server_poll_input(&g_srv, &g_input);

    gtk_gs = wl_client_gtk_get_gtk_surface(&g_cli, gtk_shell_id, surface);
    check(gtk_gs != 0 && pump() == 0, "get gtk_surface");
    m = rec_find(&g_col, gtk_gs, 0, 0);
    if (check(m != 0, "gtk configure event")) {
        const uint8_t *gdata = 0;
        uint32_t glen = 0;
        rec_reader(m, &r);
        check(wl_get_u32(&r, &oserial) == 0 && oserial != 0 &&
              wl_get_array(&r, &gdata, &glen) == 0 && glen == 0,
              "gtk configure empty states");
    }
    check(wl_client_gtk_set_startup_id(&g_cli, gtk_shell_id,
                                       "wayland-startup") == 0 &&
          pump() == 0 &&
          str_eq(g_srv.clients[g_slot].startup_id, "wayland-startup"),
          "gtk startup id");
    check(wl_client_gtk_surface_set_dbus_properties(
              &g_cli, gtk_gs, "app.demo", "/menu", "/bar", "/win", "/app",
              "bus.name") == 0 && pump() == 0 &&
          g_srv.gtk_surfaces[0].used &&
          str_eq(g_srv.gtk_surfaces[0].application_id, "app.demo"),
          "gtk dbus properties");
    check(wl_client_gtk_surface_set_modal(&g_cli, gtk_gs, 1) == 0 &&
          pump() == 0, "gtk modal on");
    m = rec_find(&g_col, gtk_gs, 0, 0);
    if (check(m != 0, "gtk modal configure")) {
        const uint8_t *gdata = 0;
        uint32_t glen = 0, stval = 0;
        wl_reader_t gr;
        rec_reader(m, &r);
        check(wl_get_u32(&r, &oserial) == 0 && oserial != 0 &&
              wl_get_array(&r, &gdata, &glen) == 0 && glen == 4,
              "gtk modal states array");
        wl_reader_init(&gr, gdata, glen);
        check(wl_get_u32(&gr, &stval) == 0 &&
              stval == WL_GTK_SURFACE_STATE_MODAL, "gtk modal state bit");
    }
    check(g_srv.gtk_surfaces[0].modal == 1 &&
          wl_client_gtk_surface_set_modal(&g_cli, gtk_gs, 0) == 0 &&
          pump() == 0 && g_srv.gtk_surfaces[0].modal == 0,
          "gtk modal toggle");

    serial = 0;
    check(wl_server_send_ping(&g_srv, g_slot, &serial) == 0 && pump() == 0,
          "send ping");
    m = rec_find(&g_col, wm_id, 0, 0);
    if (check(m != 0, "ping event")) {
        uint32_t ping_serial = 0;
        rec_reader(m, &r);
        check(wl_get_u32(&r, &ping_serial) == 0 &&
              ping_serial == serial, "ping serial");
    }
    check(wl_client_xdg_wm_base_pong(&g_cli, wm_id, serial) == 0 &&
          pump() == 0 && wl_server_last_pong(&g_srv, g_slot) == serial,
          "pong recorded");
    check(wl_server_send_close(&g_srv, g_slot, toplevel) == 0 &&
          pump() == 0 && rec_find(&g_col, toplevel, 1, 0) != 0,
          "close event");

    check(delta_drm_fb_create(0, dinfo.width, dinfo.height, 32, dinfo.format,
                              &drmsfb) == 0 &&
          drmsfb > 1u, "create gpu fb");
    if (drmsfb > 1u) {
        void *gmap = delta_drm_fb_map(0, drmsfb);
        if (check(gmap != 0, "map gpu fb")) {
            struct sys_drm_fb_info gfi;
            uint32_t raw = rgb_raw(dinfo.format, 0xFF0000);
            check(delta_drm_fb_info(0, drmsfb, &gfi) == 1, "gpu fb info");
            {
                uint32_t stride = gfi.pitch / 4u;
                uint32_t y, x;
                for (y = 0; y < 32u; y++)
                    for (x = 0; x < 32u; x++)
                        ((volatile uint32_t *)gmap)[y * stride + x] = raw;
            }
            check(delta_drm_fb_unmap(0, drmsfb, gmap) == 0,
                  "unmap gpu fb");
        }
        {
            uint32_t s2 = wl_client_compositor_create_surface(&g_cli,
                                                               comp_id);
            uint32_t x2 = wl_client_xdg_wm_base_get_xdg_surface(&g_cli, wm_id,
                                                                 s2);
            uint32_t t2 = wl_client_xdg_surface_get_toplevel(&g_cli, x2);
            uint32_t dbuf = wl_client_drm_create_buffer(
                &g_cli, drm_id, drmsfb, 32, 32, 128,
                WL_SHM_FORMAT_ARGB8888);
            check(s2 && x2 && t2 && dbuf, "create wl_drm objects");
            check(wl_client_xdg_toplevel_set_title(&g_cli, t2, "gpu") == 0,
                  "wl_drm title");
            check(wl_client_surface_attach(&g_cli, s2, dbuf, 0, 0) == 0 &&
                  wl_client_surface_commit(&g_cli, s2) == 0 &&
                  pump() == 0, "wl_drm commit");
            serial = latest_configure_serial(x2, &ok);
            check(ok && wl_client_xdg_surface_ack_configure(&g_cli, x2,
                                                            serial) == 0 &&
                  pump() == 0, "wl_drm ack");
            check(g_srv.surfaces[1].used && g_srv.surfaces[1].mapped &&
                  g_srv.surfaces[1].fb_id == drmsfb &&
                  g_srv.surfaces[1].owns_fb == 0,
                  "wl_drm buffer used directly");
            check(win_lookup(g_srv.surfaces[1].win_id, &wi) &&
                  wi.fb_id == drmsfb && wi.w == 32 && wi.h == 32 &&
                  str_eq(wi.title, "gpu"), "wl_drm window attrs");
            check(wl_client_xdg_toplevel_destroy(&g_cli, t2) == 0 &&
                  wl_client_xdg_surface_destroy(&g_cli, x2) == 0 &&
                  wl_client_surface_destroy(&g_cli, s2) == 0 &&
                  wl_client_buffer_destroy(&g_cli, dbuf) == 0 &&
                  pump() == 0, "wl_drm cleanup");
            check(delta_drm_fb_info(0, drmsfb, &fi) == 1,
                  "client destroy keeps drm fb");
            check(delta_drm_fb_destroy(0, drmsfb) == 0,
                  "destroy gpu fb");
        }
    }

    check(wl_client_registry_bind(&g_cli, reg_id, 12345u,
                                  "unknown.interface", 1u) != 0 &&
          pump() == 0 && find_display_error(),
          "invalid global bind produces display error");

    check(wl_client_decoration_destroy(&g_cli, deco) == 0, "destroy deco");
    check(wl_client_xdg_toplevel_destroy(&g_cli, toplevel) == 0 &&
          wl_client_xdg_surface_destroy(&g_cli, xdg_surface) == 0 &&
          wl_client_surface_destroy(&g_cli, surface) == 0 &&
          wl_client_buffer_destroy(&g_cli, buffer1) == 0 &&
          wl_client_buffer_destroy(&g_cli, buffer2) == 0 &&
          wl_client_shm_pool_destroy(&g_cli, pool) == 0 &&
          pump() == 0, "destroy client objects");

    if (g_slot >= 0) {
        wl_server_remove_client(&g_srv, g_slot);
        g_slot = -1;
    }
    if (g_shmid) {
        check(delta_shm_destroy((int)g_shmid) == 0, "destroy shm segment");
        g_shmid = 0;
    }
    n = delta_drm_win_list(list, DRM_WIN_MAX);
    check(n == 0, "no leftover DRM windows");
    for (i = 2; i <= DRM_MAX_FBS; i++) {
        if (delta_drm_fb_info(0, i, &fi) == 1) {
            check(0, "no leftover DRM fb");
            (void)delta_drm_fb_destroy(0, i);
        }
    }
    check(delta_drm_win_compose(0) == 0, "final compose");
    check(delta_drm_info(0, &dinfo) == 1 && dinfo.width == 1280u &&
          dinfo.height == 1024u && dinfo.current_fb == 1u,
          "final 1280x1024 console state");
    if (fails) {
        cleanup_all();
        say("WAYLAND TEST: FAIL\n");
        return 1;
    }
    say("WAYLAND TEST: PASS surface=1 shm=1 drm=1 xdg=1 input=1 gtk=1\n");
    return 0;
}
