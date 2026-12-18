/* tests/test_wayland.c — host-тест Wayland-слоя DeltaOS (TODO 4.2.1/4.2.2):
 * wire-кодек, wl_display/wl_registry, wl_surface/wl_buffer, wl_shm,
 * wl_drm, wl_seat, xdg_shell, xdg-decoration и gtk-shell поверх
 * in-memory loopback и мок-backend. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "deltaway.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

/* --- Мок-backend композитора ------------------------------------------ */

typedef struct mock_backend {
    uint32_t next_fb;
    uint32_t next_win;
    uint32_t fb_created;
    uint32_t fb_destroyed;
    uint32_t fb_destroy_ids[8];
    uint32_t refresh_count;
    uint32_t win_created;
    uint32_t win_set_count;
    uint32_t win_destroyed;
    uint32_t compose_count;
    uint32_t last_win;
    wl_win_desc_t last_desc;
    uint8_t shm[64 * 64 * 4];
    uint32_t shm_size;
} mock_backend_t;

static int mock_shm_validate(void *ctx, uint32_t shmid, uint32_t size)
{
    mock_backend_t *m = (mock_backend_t *)ctx;
    return (shmid == 7u && size <= m->shm_size) ? 0 : -1;
}

static int mock_shm_to_fb(void *ctx, uint32_t shmid, uint32_t size,
                          uint32_t offset, uint32_t width, uint32_t height,
                          uint32_t stride, uint32_t format, uint32_t *fb_out)
{
    mock_backend_t *m = (mock_backend_t *)ctx;
    (void)format;
    if (shmid != 7u || width == 0 || height == 0 || stride < width * 4u)
        return -1;
    if ((uint64_t)offset + (uint64_t)stride * height > size ||
        size > m->shm_size)
        return -1;
    m->next_fb++;
    m->fb_created++;
    *fb_out = m->next_fb;
    return 0;
}

static int mock_shm_refresh(void *ctx, uint32_t fb_id, uint32_t shmid,
                            uint32_t size, uint32_t offset, uint32_t width,
                            uint32_t height, uint32_t stride,
                            uint32_t format)
{
    mock_backend_t *m = (mock_backend_t *)ctx;
    (void)fb_id; (void)shmid; (void)size; (void)offset; (void)width;
    (void)height; (void)stride; (void)format;
    m->refresh_count++;
    return 0;
}

static int mock_fb_destroy(void *ctx, uint32_t fb_id)
{
    mock_backend_t *m = (mock_backend_t *)ctx;
    if (m->fb_destroyed < 8u)
        m->fb_destroy_ids[m->fb_destroyed] = fb_id;
    m->fb_destroyed++;
    return 0;
}

static int mock_drm_fb_check(void *ctx, uint32_t fb_id, uint32_t *width_out,
                             uint32_t *height_out, uint32_t *format_out)
{
    (void)ctx;
    if (fb_id != 200u && fb_id != 300u)
        return -1;
    if (width_out)
        *width_out = fb_id == 200u ? 64u : 32u;
    if (height_out)
        *height_out = fb_id == 200u ? 64u : 32u;
    if (format_out)
        *format_out = WL_SHM_FORMAT_ARGB8888;
    return 0;
}

static int mock_win_create(void *ctx, const wl_win_desc_t *desc,
                           uint32_t *win_id_out)
{
    mock_backend_t *m = (mock_backend_t *)ctx;
    m->next_win++;
    m->win_created++;
    m->last_win = m->next_win;
    m->last_desc = *desc;
    *win_id_out = m->last_win;
    return 0;
}

static int mock_win_set(void *ctx, uint32_t win_id, const wl_win_desc_t *desc)
{
    mock_backend_t *m = (mock_backend_t *)ctx;
    (void)win_id;
    m->win_set_count++;
    m->last_desc = *desc;
    return 0;
}

static int mock_win_destroy(void *ctx, uint32_t win_id)
{
    mock_backend_t *m = (mock_backend_t *)ctx;
    (void)win_id;
    m->win_destroyed++;
    return 0;
}

static int mock_win_raise(void *ctx, uint32_t win_id)
{
    (void)ctx; (void)win_id;
    return 0;
}

static int mock_compose(void *ctx, uint32_t frame)
{
    mock_backend_t *m = (mock_backend_t *)ctx;
    (void)frame;
    m->compose_count++;
    return 0;
}

/* --- Приём событий ---------------------------------------------------- */

#define MAX_REC 256
typedef struct rec_msg {
    uint32_t object;
    uint16_t opcode;
    uint16_t size;
    uint8_t payload[96];
    uint32_t plen;
} rec_msg_t;

typedef struct collector {
    rec_msg_t msgs[MAX_REC];
    uint32_t count;
} collector_t;

static void collect_cb(void *user, const wl_msg_t *m)
{
    collector_t *c = (collector_t *)user;
    rec_msg_t *r;
    if (c->count >= MAX_REC)
        return;
    r = &c->msgs[c->count++];
    r->object = m->object;
    r->opcode = m->opcode;
    r->size = m->size;
    r->plen = m->payload_len < sizeof(r->payload)
                  ? m->payload_len : (uint32_t)sizeof(r->payload);
    if (r->plen)
        memcpy(r->payload, m->payload, r->plen);
}

static const rec_msg_t *rec_find(const collector_t *c, uint32_t object,
                                 uint16_t opcode)
{
    uint32_t i;
    for (i = 0; i < c->count; i++)
        if (c->msgs[i].object == object && c->msgs[i].opcode == opcode)
            return &c->msgs[i];
    return 0;
}

static uint32_t rec_count(const collector_t *c, uint32_t object,
                          uint16_t opcode)
{
    uint32_t i, n = 0;
    for (i = 0; i < c->count; i++)
        if (c->msgs[i].object == object && c->msgs[i].opcode == opcode)
            n++;
    return n;
}

static void rec_reader(const rec_msg_t *m, wl_reader_t *r)
{
    wl_reader_init(r, m->payload, m->plen);
}

/* --- Общее состояние тестов ------------------------------------------- */

static wl_server_t g_srv;
static wl_client_state_t g_cli;
static mock_backend_t g_mock;
static collector_t g_col;
static int g_slot;

static void setup(void)
{
    wl_server_ops_t ops;
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.next_fb = 99u;
    g_mock.next_win = 49u;
    g_mock.shm_size = (uint32_t)sizeof(g_mock.shm);
    memset(&ops, 0, sizeof(ops));
    ops.ctx = &g_mock;
    ops.shm_validate = mock_shm_validate;
    ops.shm_to_fb = mock_shm_to_fb;
    ops.shm_refresh = mock_shm_refresh;
    ops.fb_destroy = mock_fb_destroy;
    ops.drm_fb_check = mock_drm_fb_check;
    ops.win_create = mock_win_create;
    ops.win_set = mock_win_set;
    ops.win_destroy = mock_win_destroy;
    ops.win_raise = mock_win_raise;
    ops.compose = mock_compose;
    wl_server_init(&g_srv, &ops);
    g_slot = wl_server_add_client(&g_srv);
    wl_client_init(&g_cli);
    memset(&g_col, 0, sizeof(g_col));
}

static int flush(void)
{
    g_col.count = 0;
    if (wl_loopback_submit(&g_srv, &g_cli, g_slot) != 0)
        return -1;
    if (wl_client_dispatch(&g_cli, collect_cb, &g_col) != 0)
        return -1;
    return 0;
}

typedef struct bound_ids {
    uint32_t registry;
    uint32_t compositor;
    uint32_t shm;
    uint32_t seat;
    uint32_t wm_base;
    uint32_t drm;
    uint32_t deco_mgr;
    uint32_t gtk_shell;
} bound_ids_t;

static int bind_all(bound_ids_t *ids)
{
    memset(ids, 0, sizeof(*ids));
    ids->registry = wl_client_get_registry(&g_cli);
    CHECK(ids->registry != 0, "get_registry");
    if (flush() != 0)
        return 1;
    ids->compositor = wl_client_registry_bind(&g_cli, ids->registry,
                                              WL_GLOBAL_COMPOSITOR,
                                              "wl_compositor",
                                              WL_COMPOSITOR_VERSION);
    ids->shm = wl_client_registry_bind(&g_cli, ids->registry, WL_GLOBAL_SHM,
                                       "wl_shm", WL_SHM_VERSION);
    ids->seat = wl_client_registry_bind(&g_cli, ids->registry, WL_GLOBAL_SEAT,
                                        "wl_seat", WL_SEAT_VERSION);
    ids->wm_base = wl_client_registry_bind(&g_cli, ids->registry,
                                           WL_GLOBAL_XDG_WM_BASE,
                                           "xdg_wm_base",
                                           WL_XDG_WM_BASE_VERSION);
    ids->drm = wl_client_registry_bind(&g_cli, ids->registry, WL_GLOBAL_DRM,
                                       "wl_drm", WL_DRM_VERSION);
    ids->deco_mgr = wl_client_registry_bind(&g_cli, ids->registry,
                                            WL_GLOBAL_DECORATION,
                                            "zxdg_decoration_manager_v1",
                                            WL_DECORATION_VERSION);
    ids->gtk_shell = wl_client_registry_bind(&g_cli, ids->registry,
                                             WL_GLOBAL_GTK_SHELL,
                                             "gtk_shell1",
                                             WL_GTK_SHELL_VERSION);
    CHECK(ids->compositor && ids->shm && ids->seat && ids->wm_base &&
          ids->drm && ids->deco_mgr && ids->gtk_shell,
          "bind all globals");
    memset(&g_col, 0, sizeof(g_col));
    return 0;
}

static int test_wire(void)
{
    uint8_t buf[128];
    wl_writer_t w;
    wl_reader_t r;
    wl_msg_t msg;
    uint32_t start = 0, consumed = 0, u32 = 0;
    int32_t i32 = 0;
    char s[16];
    const uint8_t *arr = 0;
    uint32_t arr_len = 0;

    wl_writer_init(&w, buf, sizeof(buf));
    CHECK(wl_writer_ok(&w) && wl_writer_len(&w) == 0, "writer init");
    CHECK(wl_msg_begin(&w, 7, 3, &start) == 0 && start == 0,
          "msg begin");
    CHECK(wl_put_u32(&w, 0x11223344u) == 0, "put u32");
    CHECK(wl_put_i32(&w, -7) == 0, "put i32");
    CHECK(wl_put_string(&w, "ab") == 0, "put string");
    CHECK(wl_put_array(&w, "xyz", 3) == 0, "put array");
    CHECK(wl_msg_end(&w, start) == 0 && wl_writer_ok(&w),
          "msg end");
    CHECK(wl_writer_len(&w) % 4 == 0, "wire alignment");
    CHECK(wl_decode_message(buf, wl_writer_len(&w), &msg, &consumed) == 0,
          "decode message");
    CHECK(msg.object == 7 && msg.opcode == 3 &&
          consumed == wl_writer_len(&w), "header fields");
    wl_msg_reader(&msg, &r);
    CHECK(wl_get_u32(&r, &u32) == 0 && u32 == 0x11223344u, "get u32");
    CHECK(wl_get_i32(&r, &i32) == 0 && i32 == -7, "get i32");
    CHECK(wl_get_string(&r, s, sizeof(s)) == 0 && strcmp(s, "ab") == 0,
          "get string");
    CHECK(wl_get_array(&r, &arr, &arr_len) == 0 && arr_len == 3 &&
          memcmp(arr, "xyz", 3) == 0, "get array");
    CHECK(wl_reader_remaining(&r) == 0, "reader consumed");

    /* NULL-строка кодируется как len=0. */
    wl_writer_init(&w, buf, sizeof(buf));
    CHECK(wl_msg_begin(&w, 1, 0, &start) == 0, "null begin");
    CHECK(wl_put_string(&w, 0) == 0 && wl_msg_end(&w, start) == 0,
          "put null string");
    CHECK(wl_decode_message(buf, wl_writer_len(&w), &msg, &consumed) == 0,
          "decode null msg");
    wl_msg_reader(&msg, &r);
    CHECK(wl_get_string(&r, s, sizeof(s)) == 0 && s[0] == '\0',
          "get null string");

    /* Ошибки декодирования и переполнения буфера. */
    CHECK(wl_decode_message(buf, 7, &msg, &consumed) == -1,
          "short header rejected");
    uint8_t bad[12];
    memcpy(bad, buf, 12);
    bad[6] = 9; /* size не кратен 4 */
    CHECK(wl_decode_message(bad, 12, &msg, &consumed) == -1,
          "misaligned size rejected");
    wl_writer_init(&w, buf, 10);
    CHECK(wl_put_u32(&w, 1) == 0 && wl_put_u32(&w, 2) == 0 &&
          wl_put_u32(&w, 3) == -1 && !wl_writer_ok(&w), "writer overflow");
    CHECK(wl_put_u32(&w, 4) == -1, "writer sticky error");
    wl_reader_init(&r, buf, 2);
    CHECK(wl_get_u32(&r, &u32) == -1 && !wl_reader_ok(&r),
          "reader truncated");
    return 0;
}

static int test_registry_bind(void)
{
    bound_ids_t ids;
    const rec_msg_t *m;
    wl_reader_t r;
    uint32_t name, version, i, u32;
    char iface[64];
    uint32_t formatted[2];
    uint32_t nformats = 0;

    setup();
    ids.registry = wl_client_get_registry(&g_cli);
    CHECK(ids.registry != 0, "get registry");
    CHECK(flush() == 0, "registry flush");
    CHECK(rec_count(&g_col, ids.registry, 0) == 7,
          "seven globals advertised");
    for (i = 0; i < 7u; i++) {
        m = &g_col.msgs[i];
        CHECK(m->object == ids.registry && m->opcode == 0, "global msg");
        rec_reader(m, &r);
        CHECK(wl_get_u32(&r, &name) == 0, "global name");
        CHECK(wl_get_string(&r, iface, sizeof(iface)) == 0, "global iface");
        CHECK(wl_get_u32(&r, &version) == 0, "global version");
        CHECK(name >= WL_GLOBAL_COMPOSITOR && name <= WL_GLOBAL_GTK_SHELL,
              "global name range");
        CHECK(iface[0] && version >= 1, "global iface/version");
    }
    memset(&ids, 0, sizeof(ids));
    ids.registry = wl_client_get_registry(&g_cli);
    CHECK(flush() == 0, "registry2 flush");
    ids.compositor = wl_client_registry_bind(&g_cli, ids.registry,
                                             WL_GLOBAL_COMPOSITOR,
                                             "wl_compositor",
                                             WL_COMPOSITOR_VERSION);
    ids.shm = wl_client_registry_bind(&g_cli, ids.registry, WL_GLOBAL_SHM,
                                      "wl_shm", WL_SHM_VERSION);
    ids.seat = wl_client_registry_bind(&g_cli, ids.registry, WL_GLOBAL_SEAT,
                                       "wl_seat", WL_SEAT_VERSION);
    ids.wm_base = wl_client_registry_bind(&g_cli, ids.registry,
                                          WL_GLOBAL_XDG_WM_BASE,
                                          "xdg_wm_base",
                                          WL_XDG_WM_BASE_VERSION);
    ids.drm = wl_client_registry_bind(&g_cli, ids.registry, WL_GLOBAL_DRM,
                                      "wl_drm", WL_DRM_VERSION);
    ids.deco_mgr = wl_client_registry_bind(&g_cli, ids.registry,
                                           WL_GLOBAL_DECORATION,
                                           "zxdg_decoration_manager_v1",
                                           WL_DECORATION_VERSION);
    ids.gtk_shell = wl_client_registry_bind(&g_cli, ids.registry,
                                            WL_GLOBAL_GTK_SHELL,
                                            "gtk_shell1",
                                            WL_GTK_SHELL_VERSION);
    CHECK(flush() == 0, "bind flush");

    /* wl_shm объявляет ARGB8888/XRGB8888. */
    CHECK(rec_count(&g_col, ids.shm, 0) >= 2, "shm format events");
    for (i = 0; i < g_col.count && nformats < 2u; i++) {
        if (g_col.msgs[i].object == ids.shm && g_col.msgs[i].opcode == 0) {
            rec_reader(&g_col.msgs[i], &r);
            if (wl_get_u32(&r, &formatted[nformats]) == 0)
                nformats++;
        }
    }
    CHECK(nformats == 2 && formatted[0] == WL_SHM_FORMAT_ARGB8888 &&
          formatted[1] == WL_SHM_FORMAT_XRGB8888, "shm formats");

    /* wl_seat: capabilities + name. */
    m = rec_find(&g_col, ids.seat, 0);
    CHECK(m != 0, "seat capabilities event");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &name) == 0 &&
          (name & WL_SEAT_CAPABILITY_KEYBOARD) &&
          (name & WL_SEAT_CAPABILITY_POINTER), "seat capabilities bits");
    m = rec_find(&g_col, ids.seat, 1);
    CHECK(m != 0, "seat name event");
    rec_reader(m, &r);
    CHECK(wl_get_string(&r, iface, sizeof(iface)) == 0 &&
          strcmp(iface, "seat0") == 0, "seat name");

    /* gtk_shell1: capabilities (приходит в bind-фазе). */
    m = rec_find(&g_col, ids.gtk_shell, 0);
    CHECK(m != 0, "gtk capabilities");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &name) == 0 && name == WL_GTK_SHELL_CAPABILITY_GLOBAL_MENU,
          "gtk capabilities bits");

    /* wl_drm: device + formats; authenticated только после authenticate. */
    m = rec_find(&g_col, ids.drm, 0);
    CHECK(m != 0, "drm device event");
    rec_reader(m, &r);
    CHECK(wl_get_string(&r, iface, sizeof(iface)) == 0 &&
          strcmp(iface, "drm-kms") == 0, "drm device name");
    CHECK(rec_count(&g_col, ids.drm, 1) == 2, "drm formats");
    CHECK(rec_find(&g_col, ids.drm, 2) == 0, "not authenticated yet");
    CHECK(wl_client_drm_authenticate(&g_cli, ids.drm, 1) == 0,
          "authenticate request");
    CHECK(flush() == 0, "authenticate flush");
    CHECK(rec_find(&g_col, ids.drm, 2) != 0, "authenticated event");

    /* sync -> wl_callback.done. */
    {
        uint32_t cb = wl_client_sync(&g_cli);
        CHECK(cb != 0 && flush() == 0, "sync flush");
        m = rec_find(&g_col, cb, 0);
        CHECK(m != 0, "callback done");
        rec_reader(m, &r);
        CHECK(wl_get_u32(&r, &u32) == 0, "callback data");
    }
    return 0;
}

static int test_surface_lifecycle(void)
{
    bound_ids_t ids;
    uint32_t surface, xdg_surface, toplevel, pool, buffer1, buffer2, frame;
    uint32_t serial, oserial, states_len;
    const rec_msg_t *m;
    wl_reader_t r;
    const uint8_t *states = 0;
    int32_t width, height;

    setup();
    CHECK(bind_all(&ids) == 0, "bind all");
    CHECK(flush() == 0, "bind flush");
    surface = wl_client_compositor_create_surface(&g_cli, ids.compositor);
    xdg_surface = wl_client_xdg_wm_base_get_xdg_surface(&g_cli, ids.wm_base,
                                                        surface);
    toplevel = wl_client_xdg_surface_get_toplevel(&g_cli, xdg_surface);
    CHECK(surface && xdg_surface && toplevel, "create objects");
    CHECK(wl_client_xdg_toplevel_set_title(&g_cli, toplevel, "demo") == 0,
          "set title");
    CHECK(wl_client_xdg_toplevel_set_app_id(&g_cli, toplevel, "app.demo") == 0,
          "set app_id");
    pool = wl_client_shm_create_pool(&g_cli, ids.shm, 7, 64 * 64 * 4);
    CHECK(pool != 0, "create pool");
    buffer1 = wl_client_shm_pool_create_buffer(&g_cli, pool, 0, 64, 64, 256,
                                               WL_SHM_FORMAT_ARGB8888);
    CHECK(buffer1 != 0, "create buffer1");
    CHECK(wl_client_surface_attach(&g_cli, surface, buffer1, 0, 0) == 0,
          "attach buffer1");
    CHECK(wl_client_surface_damage(&g_cli, surface, 0, 0, 64, 64) == 0,
          "damage");
    CHECK(wl_client_surface_commit(&g_cli, surface) == 0, "commit initial");
    CHECK(flush() == 0, "initial commit flush");

    /* Начальный configure: toplevel 0x0 + пустой states, затем xdg_surface serial. */
    m = rec_find(&g_col, toplevel, 0);
    CHECK(m != 0, "initial toplevel configure");
    rec_reader(m, &r);
    CHECK(wl_get_i32(&r, &width) == 0 && wl_get_i32(&r, &height) == 0 &&
          width == 0 && height == 0, "configure size 0x0");
    CHECK(wl_get_array(&r, &states, &states_len) == 0 && states_len == 0,
          "configure states empty");
    m = rec_find(&g_col, xdg_surface, 0);
    CHECK(m != 0, "initial xdg_surface configure");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && serial != 0, "configure serial");
    CHECK(g_srv.surfaces[0].has_buffer && !g_srv.surfaces[0].mapped,
          "buffer prepared but not mapped before ack");
    CHECK(g_mock.fb_created == 1 && g_srv.surfaces[0].fb_id == 100,
          "shm copied into fb 100");
    CHECK(g_mock.win_created == 0, "no window before ack");

    /* frame callback на том же commit. */
    frame = wl_client_surface_frame(&g_cli, surface);
    CHECK(frame != 0 && wl_client_surface_commit(&g_cli, surface) == 0,
          "frame + commit");
    CHECK(flush() == 0, "frame flush");
    m = rec_find(&g_col, frame, 0);
    CHECK(m != 0, "frame callback done");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &oserial) == 0 && oserial != 0, "frame data");
    CHECK(g_mock.refresh_count == 0, "no shm refresh before mapping");

    /* ack_configure мапит окно в композиторе. */
    CHECK(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface, serial) == 0,
          "ack configure");
    CHECK(flush() == 0, "ack flush");
    CHECK(g_srv.surfaces[0].mapped && g_srv.surfaces[0].win_id != 0,
          "surface mapped");
    CHECK(g_mock.win_created == 1 && g_mock.last_desc.fb_id == 100 &&
          g_mock.last_desc.w == 64 && g_mock.last_desc.h == 64 &&
          g_mock.last_desc.decorated == 1 &&
          strcmp(g_mock.last_desc.title, "demo") == 0,
          "window created with attributes");
    CHECK(wl_client_surface_commit(&g_cli, surface) == 0 && flush() == 0,
          "commit mapped surface");
    CHECK(g_mock.refresh_count == 1, "shm refresh on mapped commit");

    /* xdg-decoration: серверная, затем клиентская декорация. */
    {
        uint32_t deco = wl_client_decoration_get_toplevel_decoration(
            &g_cli, ids.deco_mgr, toplevel);
        CHECK(deco != 0 && flush() == 0, "get decoration");
        m = rec_find(&g_col, deco, 0);
        CHECK(m != 0, "initial decoration configure");
        rec_reader(m, &r);
        CHECK(wl_get_u32(&r, &oserial) == 0 &&
              oserial == WL_DECORATION_MODE_SERVER_SIDE,
              "decoration server-side");
        CHECK(wl_client_decoration_set_mode(
                  &g_cli, deco, WL_DECORATION_MODE_CLIENT_SIDE) == 0 &&
              flush() == 0, "set client-side decoration");
        m = rec_find(&g_col, deco, 0);
        CHECK(m != 0, "decoration configure client-side");
        rec_reader(m, &r);
        CHECK(wl_get_u32(&r, &oserial) == 0 &&
              oserial == WL_DECORATION_MODE_CLIENT_SIDE,
              "decoration configure client-side mode");
        CHECK(g_mock.win_set_count >= 1 && g_mock.last_desc.decorated == 0,
              "window updated without decorations");
        CHECK(wl_client_decoration_set_mode(
                  &g_cli, deco, WL_DECORATION_MODE_SERVER_SIDE) == 0 &&
              flush() == 0, "set server-side decoration");
        CHECK(g_mock.last_desc.decorated == 1, "decorations restored");
    }

    /* maximize/fullscreen меняют states и атрибуты окна. */
    CHECK(wl_client_xdg_toplevel_set_maximized(&g_cli, toplevel) == 0 &&
          flush() == 0, "set maximized");
    m = rec_find(&g_col, toplevel, 0);
    CHECK(m != 0, "maximize configure");
    rec_reader(m, &r);
    CHECK(wl_get_i32(&r, &width) == 0 && wl_get_i32(&r, &height) == 0 &&
          wl_get_array(&r, &states, &states_len) == 0 &&
          states_len == 4, "maximized states array");
    {
        wl_reader_t sr;
        uint32_t st = 0;
        wl_reader_init(&sr, states, states_len);
        CHECK(wl_get_u32(&sr, &st) == 0 &&
              st == WL_XDG_TOPLEVEL_STATE_MAXIMIZED, "maximized state bit");
    }
    m = rec_find(&g_col, xdg_surface, 0);
    CHECK(m != 0, "maximize xdg configure");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &oserial) == 0 && oserial != 0,
          "maximize configure serial");
    CHECK(g_srv.toplevels[0].maximized == 1, "toplevel maximized flag");
    CHECK(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                              oserial) == 0 &&
          flush() == 0, "ack maximize");

    CHECK(wl_client_xdg_toplevel_set_fullscreen(&g_cli, toplevel) == 0 &&
          flush() == 0, "set fullscreen");
    m = rec_find(&g_col, toplevel, 0);
    CHECK(m != 0, "fullscreen configure");
    rec_reader(m, &r);
    CHECK(wl_get_i32(&r, &width) == 0 && wl_get_i32(&r, &height) == 0 &&
          wl_get_array(&r, &states, &states_len) == 0 &&
          states_len == 8, "fullscreen+maximized states array");
    {
        wl_reader_t sr;
        uint32_t s0 = 0, s1 = 0;
        wl_reader_init(&sr, states, states_len);
        CHECK(wl_get_u32(&sr, &s0) == 0 && wl_get_u32(&sr, &s1) == 0 &&
              s0 == WL_XDG_TOPLEVEL_STATE_MAXIMIZED &&
              s1 == WL_XDG_TOPLEVEL_STATE_FULLSCREEN,
              "fullscreen state bits");
    }
    CHECK(g_srv.toplevels[0].fullscreen == 1 &&
          g_mock.last_desc.fullscreen == 1, "fullscreen window attr");
    m = rec_find(&g_col, xdg_surface, 0);
    CHECK(m != 0, "fullscreen xdg configure");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &oserial) == 0 && oserial != 0,
          "fullscreen configure serial");
    CHECK(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                              oserial) == 0 &&
          flush() == 0, "ack fullscreen");
    CHECK(wl_client_xdg_toplevel_unset_fullscreen(&g_cli, toplevel) == 0 &&
          flush() == 0, "unset fullscreen");
    CHECK(g_srv.toplevels[0].fullscreen == 0 &&
          g_mock.last_desc.fullscreen == 0, "fullscreen cleared");
    m = rec_find(&g_col, xdg_surface, 0);
    CHECK(m != 0, "unset fullscreen xdg configure");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &oserial) == 0, "unset serial");
    CHECK(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                              oserial) == 0 &&
          flush() == 0, "ack unset fullscreen");

    /* Смена буфера: release старого буфера и удаление старого fb. */
    buffer2 = wl_client_shm_pool_create_buffer(&g_cli, pool, 0, 64, 64, 256,
                                               WL_SHM_FORMAT_XRGB8888);
    CHECK(buffer2 != 0 &&
          wl_client_surface_attach(&g_cli, surface, buffer2, 0, 0) == 0 &&
          wl_client_surface_commit(&g_cli, surface) == 0,
          "attach buffer2 + commit");
    CHECK(flush() == 0, "buffer2 flush");
    CHECK(rec_find(&g_col, buffer1, 0) != 0, "buffer1 released");
    CHECK(g_mock.fb_created == 2 && g_mock.last_desc.fb_id == 101,
          "window switched to fb 101");
    CHECK(g_mock.fb_destroyed == 1 && g_mock.fb_destroy_ids[0] == 100,
          "old fb 100 destroyed");

    /* Detach: окно и fb удаляются, буфер освобождается. */
    CHECK(wl_client_surface_attach(&g_cli, surface, 0, 0, 0) == 0 &&
          wl_client_surface_commit(&g_cli, surface) == 0 &&
          flush() == 0, "detach buffer");
    CHECK(!g_srv.surfaces[0].mapped && g_srv.surfaces[0].win_id == 0,
          "surface unmapped after detach");
    CHECK(g_mock.win_destroyed == 1 && g_mock.fb_destroyed == 2 &&
          g_mock.fb_destroy_ids[1] == 101, "window and fb released");
    CHECK(rec_find(&g_col, buffer2, 0) != 0, "buffer2 released on detach");

    /* Очистка объектов. */
    CHECK(wl_client_xdg_toplevel_destroy(&g_cli, toplevel) == 0, "destroy tl");
    CHECK(wl_client_xdg_surface_destroy(&g_cli, xdg_surface) == 0,
          "destroy xdg_surface");
    CHECK(wl_client_surface_destroy(&g_cli, surface) == 0, "destroy surface");
    CHECK(wl_client_buffer_destroy(&g_cli, buffer1) == 0, "destroy buf1");
    CHECK(wl_client_buffer_destroy(&g_cli, buffer2) == 0, "destroy buf2");
    CHECK(wl_client_shm_pool_destroy(&g_cli, pool) == 0, "destroy pool");
    CHECK(flush() == 0, "cleanup flush");
    CHECK(rec_find(&g_col, WL_DISPLAY_ID, 0) == 0, "no cleanup errors");
    return 0;
}

static int test_drm_gtk(void)
{
    bound_ids_t ids;
    uint32_t surface, xdg_surface, toplevel, d_buf, gs, serial, oserial;
    const rec_msg_t *m;
    wl_reader_t r;

    setup();
    CHECK(bind_all(&ids) == 0 && flush() == 0, "bind all");
    surface = wl_client_compositor_create_surface(&g_cli, ids.compositor);
    xdg_surface = wl_client_xdg_wm_base_get_xdg_surface(&g_cli, ids.wm_base,
                                                        surface);
    toplevel = wl_client_xdg_surface_get_toplevel(&g_cli, xdg_surface);
    CHECK(surface && xdg_surface && toplevel, "create xdg objects");
    CHECK(wl_client_xdg_toplevel_set_title(&g_cli, toplevel, "gpu") == 0,
          "title");
    d_buf = wl_client_drm_create_buffer(&g_cli, ids.drm, 200u, 64, 64, 256,
                                        WL_SHM_FORMAT_ARGB8888);
    CHECK(d_buf != 0, "wl_drm create_buffer");
    CHECK(wl_client_surface_attach(&g_cli, surface, d_buf, 0, 0) == 0 &&
          wl_client_surface_commit(&g_cli, surface) == 0 &&
          flush() == 0, "commit drm buffer");
    m = rec_find(&g_col, xdg_surface, 0);
    CHECK(m != 0, "xdg configure");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && serial != 0, "serial");
    CHECK(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface, serial) == 0 &&
          flush() == 0, "ack");
    CHECK(g_mock.win_created == 1 && g_mock.last_desc.fb_id == 200 &&
          g_srv.surfaces[0].owns_fb == 0 &&
          g_mock.fb_created == 0, "wl_drm buffer used directly");
    CHECK(g_mock.fb_destroyed == 0, "no shm fb to destroy");

    /* ping/pong liveness. */
    CHECK(wl_server_send_ping(&g_srv, g_slot, &serial) == 0 &&
          flush() == 0, "send ping");
    m = rec_find(&g_col, ids.wm_base, 0);
    CHECK(m != 0, "ping event");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &oserial) == 0 && oserial == serial,
          "ping serial");
    CHECK(wl_client_xdg_wm_base_pong(&g_cli, ids.wm_base, serial) == 0 &&
          flush() == 0, "pong");
    CHECK(wl_server_last_pong(&g_srv, g_slot) == serial, "pong recorded");
    CHECK(wl_client_xdg_wm_base_pong(&g_cli, ids.wm_base, serial + 7u) == 0 &&
          flush() == 0, "bad pong ignored");
    CHECK(wl_server_last_pong(&g_srv, g_slot) == serial,
          "bad serial does not overwrite pong");

    /* close event. */
    CHECK(wl_server_send_close(&g_srv, g_slot, toplevel) == 0 &&
          flush() == 0, "send close");
    CHECK(rec_find(&g_col, toplevel, 1) != 0, "toplevel close event");

    /* gtk_shell1 / gtk_surface1. */
    gs = wl_client_gtk_get_gtk_surface(&g_cli, ids.gtk_shell, surface);
    CHECK(gs != 0 && flush() == 0, "get gtk_surface");
    m = rec_find(&g_col, gs, 0);
    CHECK(m != 0, "gtk configure event");
    rec_reader(m, &r);
    {
        uint32_t glen = 0;
        const uint8_t *gdata = 0;
        CHECK(wl_get_u32(&r, &serial) == 0 && serial != 0 &&
              wl_get_array(&r, &gdata, &glen) == 0 && glen == 0,
              "gtk configure empty states");
    }
    CHECK(wl_client_gtk_set_startup_id(&g_cli, ids.gtk_shell, "startup-42") == 0 &&
          flush() == 0, "set startup id");
    CHECK(strcmp(g_srv.clients[g_slot].startup_id, "startup-42") == 0,
          "startup id stored");
    CHECK(wl_client_gtk_surface_set_dbus_properties(
              &g_cli, gs, "app.demo", "/menu", "/bar", "/win", "/app",
              "bus.name") == 0 && flush() == 0, "set dbus properties");
    CHECK(strcmp(g_srv.gtk_surfaces[0].application_id, "app.demo") == 0,
          "application_id stored");
    CHECK(wl_client_gtk_surface_set_modal(&g_cli, gs, 1) == 0 &&
          flush() == 0, "set modal");
    m = rec_find(&g_col, gs, 0);
    CHECK(m != 0, "gtk modal configure");
    rec_reader(m, &r);
    {
        const uint8_t *gdata = 0;
        uint32_t glen = 0, stval = 0;
        wl_reader_t gr;
        CHECK(wl_get_u32(&r, &oserial) == 0 && oserial != 0 &&
              wl_get_array(&r, &gdata, &glen) == 0 && glen == 4,
              "gtk modal states array");
        wl_reader_init(&gr, gdata, glen);
        CHECK(wl_get_u32(&gr, &stval) == 0 &&
              stval == WL_GTK_SURFACE_STATE_MODAL, "gtk modal state");
    }
    CHECK(g_srv.gtk_surfaces[0].modal == 1, "modal flag stored");
    CHECK(wl_client_gtk_surface_set_modal(&g_cli, gs, 0) == 0 &&
          flush() == 0, "unset modal");
    CHECK(g_srv.gtk_surfaces[0].modal == 0, "modal flag cleared");

    CHECK(wl_client_xdg_toplevel_destroy(&g_cli, toplevel) == 0,
          "destroy toplevel");
    CHECK(wl_client_xdg_surface_destroy(&g_cli, xdg_surface) == 0,
          "destroy xdg_surface");
    CHECK(wl_client_surface_destroy(&g_cli, surface) == 0, "destroy surface");
    CHECK(wl_client_buffer_destroy(&g_cli, d_buf) == 0, "destroy drm buffer");
    CHECK(flush() == 0, "cleanup flush");
    CHECK(g_mock.fb_destroyed == 0, "drm fb not destroyed by server");
    return 0;
}

static int test_input(void)
{
    bound_ids_t ids;
    uint32_t surface, xdg_surface, toplevel, pool, buffer, serial;
    uint32_t keyboard, pointer, objs;
    int32_t fixed_x = 0, fixed_y = 0;
    const rec_msg_t *m;
    wl_reader_t r;

    setup();
    CHECK(bind_all(&ids) == 0 && flush() == 0, "bind all");
    surface = wl_client_compositor_create_surface(&g_cli, ids.compositor);
    xdg_surface = wl_client_xdg_wm_base_get_xdg_surface(&g_cli, ids.wm_base,
                                                        surface);
    toplevel = wl_client_xdg_surface_get_toplevel(&g_cli, xdg_surface);
    pool = wl_client_shm_create_pool(&g_cli, ids.shm, 7, 64 * 64 * 4);
    buffer = wl_client_shm_pool_create_buffer(&g_cli, pool, 0, 64, 64, 256,
                                              WL_SHM_FORMAT_ARGB8888);
    CHECK(surface && xdg_surface && toplevel && pool && buffer,
          "create surface objects");
    CHECK(wl_client_surface_attach(&g_cli, surface, buffer, 0, 0) == 0 &&
          wl_client_surface_commit(&g_cli, surface) == 0 &&
          flush() == 0, "commit buffer");
    m = rec_find(&g_col, xdg_surface, 0);
    CHECK(m != 0, "configure");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0, "serial");
    CHECK(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface, serial) == 0 &&
          flush() == 0, "ack maps surface");
    CHECK(g_srv.surfaces[0].mapped, "mapped");
    keyboard = wl_client_seat_get_keyboard(&g_cli, ids.seat);
    pointer = wl_client_seat_get_pointer(&g_cli, ids.seat);
    CHECK(keyboard && pointer && flush() == 0, "get input devices");
    CHECK(g_srv.kb_focus_client == g_slot &&
          g_srv.kb_focus_surface == surface, "keyboard focus on mapped surface");

    /* pointer enter + motion + frame внутри поверхности (24,24)-(88,88). */
    CHECK(wl_server_pointer_motion(&g_srv, 777u, 34, 44) == 0 &&
          flush() == 0, "pointer motion inside");
    m = rec_find(&g_col, pointer, 0);
    CHECK(m != 0, "pointer enter");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && wl_get_u32(&r, &objs) == 0 &&
          objs == surface &&
          wl_get_fixed(&r, &fixed_x) == 0 && fixed_x == (10 << 8) &&
          wl_get_fixed(&r, &fixed_y) == 0 && fixed_y == (20 << 8),
          "pointer enter payload");
    m = rec_find(&g_col, pointer, 2);
    CHECK(m != 0, "pointer motion");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && serial == 777u &&
          wl_get_fixed(&r, &fixed_x) == 0 && fixed_x == (10 << 8) &&
          wl_get_fixed(&r, &fixed_y) == 0 && fixed_y == (20 << 8),
          "pointer motion payload");
    m = rec_find(&g_col, pointer, 5);
    CHECK(m != 0 && m->plen == 0, "pointer frame after motion");

    /* button + frame. */
    CHECK(wl_server_pointer_button(&g_srv, 778u, WL_BTN_LEFT,
                                   WL_POINTER_BUTTON_STATE_PRESSED) == 0 &&
          flush() == 0, "pointer button");
    m = rec_find(&g_col, pointer, 3);
    CHECK(m != 0, "button event");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && serial != 0 &&
          wl_get_u32(&r, &objs) == 0 && objs == 778u &&
          wl_get_u32(&r, &serial) == 0 && serial == WL_BTN_LEFT &&
          wl_get_u32(&r, &objs) == 0 &&
          objs == WL_POINTER_BUTTON_STATE_PRESSED,
          "button payload");
    CHECK(rec_find(&g_col, pointer, 5) != 0, "frame after button");

    /* axis + frame. */
    CHECK(wl_server_pointer_axis(&g_srv, 779u, 0u, 120) == 0 &&
          flush() == 0, "pointer axis");
    m = rec_find(&g_col, pointer, 4);
    CHECK(m != 0, "axis event");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && serial == 779u &&
          wl_get_u32(&r, &objs) == 0 && objs == 0u &&
          wl_get_fixed(&r, &fixed_x) == 0 && fixed_x == 120,
          "axis payload");
    CHECK(rec_find(&g_col, pointer, 5) != 0, "frame after axis");

    /* pointer leave при уходе с поверхности. */
    CHECK(wl_server_pointer_motion(&g_srv, 780u, 500, 500) == 0 &&
          flush() == 0, "pointer motion outside");
    m = rec_find(&g_col, pointer, 1);
    CHECK(m != 0, "pointer leave");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && wl_get_u32(&r, &objs) == 0 &&
          objs == surface, "pointer leave payload");
    CHECK(g_srv.ptr_focus_client == -1, "pointer focus cleared");

    /* keyboard key + modifiers. */
    CHECK(wl_server_seat_key(&g_srv, 800u, 30u,
                             WL_KEYBOARD_KEY_STATE_PRESSED) == 0 &&
          flush() == 0, "keyboard key");
    m = rec_find(&g_col, keyboard, 3);
    CHECK(m != 0, "key event");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && serial != 0 &&
          wl_get_u32(&r, &objs) == 0 && objs == 800u &&
          wl_get_u32(&r, &serial) == 0 && serial == 30u &&
          wl_get_u32(&r, &objs) == 0 && objs == WL_KEYBOARD_KEY_STATE_PRESSED,
          "key payload");
    CHECK(wl_server_seat_modifiers(&g_srv, 4u, 0u, 0u, 0u) == 0 &&
          flush() == 0, "modifiers");
    m = rec_find(&g_col, keyboard, 4);
    CHECK(m != 0, "modifiers event");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && wl_get_u32(&r, &objs) == 0 &&
          objs == 4u, "modifiers depressed");
    CHECK(g_srv.kb_focus_client == g_slot, "keyboard focus kept");

    /* Detach -> keyboard leave и освобождение фокуса. */
    CHECK(wl_client_surface_attach(&g_cli, surface, 0, 0, 0) == 0 &&
          wl_client_surface_commit(&g_cli, surface) == 0 &&
          flush() == 0, "detach");
    m = rec_find(&g_col, keyboard, 2);
    CHECK(m != 0, "keyboard leave on unmap");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0 && wl_get_u32(&r, &objs) == 0 &&
          objs == surface, "keyboard leave payload");
    CHECK(g_srv.kb_focus_client == -1, "keyboard focus cleared");
    return 0;
}

static int queue_raw(uint32_t object, uint16_t opcode,
                     const void *payload, uint32_t len)
{
    uint8_t raw[128];
    wl_writer_t w;
    uint32_t st = 0;
    if (len > sizeof(raw) - 8u)
        return -1;
    wl_writer_init(&w, raw, sizeof(raw));
    if (wl_msg_begin(&w, object, opcode, &st) != 0)
        return -1;
    if (len && wl_put_array(&w, payload, len) != 0)
        return -1;
    /* wl_put_array добавляет u32 длину — для сырого payload пишем байты
     * напрямую через отдельный writer. */
    wl_writer_init(&w, raw, sizeof(raw));
    if (wl_msg_begin(&w, object, opcode, &st) != 0)
        return -1;
    if (len) {
        /* копируем как есть: кратно 4, без length-префикса */
        uint32_t i;
        const uint8_t *p = (const uint8_t *)payload;
        for (i = 0; i < len; i++)
            raw[8u + i] = p[i];
        w.pos = 8u + len;
    }
    if (wl_msg_end(&w, st) != 0)
        return -1;
    if (g_cli.out_len + wl_writer_len(&w) > WL_CLIENT_BUF_SIZE)
        return -1;
    memcpy(g_cli.out + g_cli.out_len, raw, wl_writer_len(&w));
    g_cli.out_len += wl_writer_len(&w);
    return 0;
}

static int expect_error(uint32_t bad_obj, uint32_t bad_code)
{
    const rec_msg_t *m = rec_find(&g_col, WL_DISPLAY_ID, 0);
    wl_reader_t r;
    uint32_t object = 0, code = 0;
    char text[64];
    if (!m)
        return 0;
    rec_reader(m, &r);
    if (wl_get_u32(&r, &object) != 0 || wl_get_u32(&r, &code) != 0 ||
        wl_get_string(&r, text, sizeof(text)) != 0)
        return 0;
    if (text[0] == '\0')
        return 0;
    return object == bad_obj && code == bad_code;
}

static int test_errors(void)
{
    bound_ids_t ids;
    uint32_t surface, xdg_surface, toplevel, pool, serial, oserial;
    const rec_msg_t *m;
    wl_reader_t r;
    uint32_t raw_args[3] = { 12345u, 0u, 1u };

    setup();
    CHECK(bind_all(&ids) == 0 && flush() == 0, "bind all");

    /* bind неизвестного global. */
    CHECK(wl_client_registry_bind(&g_cli, ids.registry, 999u, "unknown",
                                  1u) != 0, "bind unknown id");
    CHECK(flush() == 0 && expect_error(ids.registry,
                                       WL_DISPLAY_ERROR_INVALID_OBJECT),
          "bind error event");

    /* attach несуществующего буфера. */
    surface = wl_client_compositor_create_surface(&g_cli, ids.compositor);
    CHECK(wl_client_surface_attach(&g_cli, surface, 12345u, 0, 0) == 0 &&
          wl_client_surface_commit(&g_cli, surface) == 0 &&
          flush() == 0, "attach invalid buffer");
    CHECK(expect_error(surface, WL_DISPLAY_ERROR_INVALID_OBJECT),
          "invalid buffer error");

    /* Неверный ack_configure, затем правильный. */
    xdg_surface = wl_client_xdg_wm_base_get_xdg_surface(&g_cli, ids.wm_base,
                                                        surface);
    toplevel = wl_client_xdg_surface_get_toplevel(&g_cli, xdg_surface);
    CHECK(xdg_surface && toplevel, "xdg objects");
    CHECK(wl_client_surface_commit(&g_cli, surface) == 0 &&
          flush() == 0, "empty commit");
    m = rec_find(&g_col, xdg_surface, 0);
    CHECK(m != 0, "configure");
    rec_reader(m, &r);
    CHECK(wl_get_u32(&r, &serial) == 0, "configure serial");
    CHECK(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                              serial + 1u) == 0 &&
          flush() == 0, "ack wrong serial");
    CHECK(expect_error(xdg_surface, WL_DISPLAY_ERROR_INVALID_METHOD),
          "bad serial error");
    CHECK(wl_client_xdg_surface_ack_configure(&g_cli, xdg_surface,
                                              serial) == 0 &&
          flush() == 0, "ack correct serial");
    CHECK(rec_find(&g_col, WL_DISPLAY_ID, 0) == 0, "no error on good ack");

    /* Повторная роль на той же поверхности. */
    CHECK(wl_client_xdg_wm_base_get_xdg_surface(&g_cli, ids.wm_base,
                                                surface) != 0 &&
          flush() == 0, "second role request");
    CHECK(expect_error(ids.wm_base, WL_DISPLAY_ERROR_INVALID_METHOD),
          "role conflict error");
    (void)oserial;

    /* Буфер выходит за границы пула. */
    pool = wl_client_shm_create_pool(&g_cli, ids.shm, 7, 128);
    CHECK(pool != 0, "small pool");
    CHECK(wl_client_shm_pool_create_buffer(&g_cli, pool, 0, 64, 64, 256,
                                           WL_SHM_FORMAT_ARGB8888) != 0 &&
          flush() == 0, "oversized buffer request");
    CHECK(expect_error(pool, WL_DISPLAY_ERROR_INVALID_METHOD),
          "exceeds pool error");

    /* popup не поддержан. */
    CHECK(queue_raw(xdg_surface, 2u, raw_args, sizeof(raw_args)) == 0 &&
          flush() == 0, "get_popup raw");
    CHECK(expect_error(xdg_surface, WL_DISPLAY_ERROR_IMPLEMENTATION),
          "popup implementation error");

    /* Неизвестный opcode. */
    CHECK(queue_raw(surface, 99u, 0, 0) == 0 && flush() == 0,
          "unknown opcode");
    CHECK(expect_error(surface, WL_DISPLAY_ERROR_INVALID_METHOD),
          "unknown opcode error");

    /* Неизвестный object id. */
    CHECK(queue_raw(4242u, 0u, 0, 0) == 0 && flush() == 0,
          "unknown object");
    CHECK(expect_error(WL_DISPLAY_ID, WL_DISPLAY_ERROR_INVALID_OBJECT),
          "unknown object error");
    return 0;
}

int main(void)
{
    int fails = 0;
    fails += test_wire();
    fails += test_registry_bind();
    fails += test_surface_lifecycle();
    fails += test_drm_gtk();
    fails += test_input();
    fails += test_errors();
    if (fails) {
        printf("FAIL: %d Wayland test group(s) failed\n", fails);
        return 1;
    }
    printf("PASS: Wayland wire, registry, surface, shm, drm, xdg_shell, "
           "seat, decoration and gtk_shell\n");
    return 0;
}
