/* system/meteorit/src/meteorit.c — тонкий клиентский SDK Meteorit.
 *
 * Этап 3.1.8/5: клиентские библиотеки не управляют DRM-scanout. Объекты
 * окна/поверхности и вывод кадров идут через DeltaIPC к системному
 * композитору meteoritd; DGL/MGL рисуют только в поверхность клиента. */

#include "meteorit/meteorit.h"
#include "meteorit/mgl.h"
#include "libdelta.h"
#include "meteorit_client.h"

struct meteorit_display {
    struct sys_drm_info info;
    unsigned refresh_hz;
    int ipc;
    int ipc_pid;
    uint32_t ipc_generation;
    uint32_t next_seq;
};

struct meteorit_window {
    MeteoritDisplay *display;
    MeteoritSurface surface;
    int ipc;
    uint32_t ipc_surface;
    uint32_t ipc_shm_id;
    uint32_t ipc_buffer;
    uint32_t ipc_pitch;
    uint32_t ipc_size;
    uint32_t ipc_seq;
    uint32_t ipc_fence;
    uint32_t ipc_flags;
    int x, y;
    unsigned width, height;
    char title[32];
};

struct meteorit_context {
    DGLContext *dgl;
};

static void mt_zero(void *dst, unsigned len)
{
    unsigned char *p = (unsigned char *)dst;
    unsigned i;

    for (i = 0; i < len; i++)
        p[i] = 0;
}

static void mt_copy(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void mt_fill_surface(MeteoritSurface *s, uint32_t argb)
{
    unsigned x, y;
    uint32_t *p;

    if (!s || !s->pixels || s->width <= 0 || s->height <= 0)
        return;
    p = (uint32_t *)s->pixels;
    for (y = 0; y < (unsigned)s->height; y++) {
        uint32_t *row = (uint32_t *)((unsigned char *)p +
                                     (uint64_t)y * s->pitch);
        for (x = 0; x < (unsigned)s->width; x++) {
            unsigned r = (argb >> 16) & 0xFFu;
            unsigned g = (argb >> 8) & 0xFFu;
            unsigned b = argb & 0xFFu;
            if (s->format == 1u)
                row[x] = (b << 16) | (g << 8) | r;
            else
                row[x] = (r << 16) | (g << 8) | b;
        }
    }
}

static MeteoritDisplay *g_ipc_display;

static int mt_read_pid_file(void)
{
    char buf[32];
    unsigned len = 0, i;
    int pid = 0;
    if (!fs_file_read("/system/services/meteoritd/pid", buf, sizeof(buf) - 1u, &len))
        return 0;
    buf[len] = '\0';
    for (i = 0; i < len; i++) {
        if (buf[i] >= '0' && buf[i] <= '9')
            pid = pid * 10 + (int)(buf[i] - '0');
        else if (pid)
            break;
    }
    return pid;
}

static int mt_find_pid_once(void)
{
    int pid = delta_find_process("meteoritd.elf");
    if (pid > 0)
        return pid;
    return mt_read_pid_file();
}

static int mt_ipc_call_damage(MeteoritDisplay *d, uint16_t op,
                              const uint32_t args[6], uint32_t reply[6],
                              unsigned timeout_ms,
                              const int32_t damage[][4], uint32_t damage_count)
{
    mcl_msg_t req, resp;
    uint8_t buf[MCL_IPC_MAX_WIRE];
    unsigned len, i;
    uint32_t seq, start;
    int n;

    if (!d || !d->ipc || d->ipc_pid <= 0)
        return MCL_ERR_BUS;
    if (damage_count > MCL_IPC_MAX_DAMAGE)
        return MCL_ERR_SERVER;
    seq = d->next_seq++;
    if (mcl_make_request_gen(&req, op, delta_getpid(), seq,
                             d->ipc_generation, args) != 0)
        return MCL_ERR_BUS;
    req.damage_count = damage_count;
    for (i = 0; damage && i < damage_count; i++) {
        req.damage[i][0] = damage[i][0];
        req.damage[i][1] = damage[i][1];
        req.damage[i][2] = damage[i][2];
        req.damage[i][3] = damage[i][3];
    }
    len = mcl_encode(&req, buf, (unsigned)sizeof(buf));
    if (!len || delta_ipc_send(d->ipc_pid, MCL_IPC_REQ_TYPE, buf, len) != 0)
        return MCL_ERR_BUS;
    start = delta_uptime_ms();
    if (!timeout_ms) timeout_ms = 2000u;
    while (delta_uptime_ms() - start < timeout_ms) {
        n = delta_ipc_recv(MCL_IPC_RESP_TYPE, buf, (unsigned)sizeof(buf));
        if (n >= (int)MCL_IPC_WIRE_SIZE &&
            mcl_decode(buf, (unsigned)n, &resp) == 0 &&
            mcl_is_response(&resp, seq)) {
            if (resp.generation != 0u &&
                (resp.status == 0 || d->ipc_generation == 0u))
                d->ipc_generation = resp.generation;
            if (reply) {
                for (i = 0; i < 6u; i++)
                    reply[i] = resp.v[i];
            }
            return mcl_map_status(resp.status);
        }
        delta_sleep(2);
        delta_yield();
    }
    return MCL_ERR_BUS;
}

static int mt_ipc_call_timeout(MeteoritDisplay *d, uint16_t op,
                               const uint32_t args[6], uint32_t reply[6],
                               unsigned timeout_ms)
{
    return mt_ipc_call_damage(d, op, args, reply, timeout_ms, 0, 0u);
}

static int mt_ipc_call(MeteoritDisplay *d, uint16_t op,
                       const uint32_t args[6], uint32_t reply[6])
{
    return mt_ipc_call_timeout(d, op, args, reply, 2000u);
}

static int mt_ipc_refresh_info(MeteoritDisplay *d)
{
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t rep[6] = {0, 0, 0, 0, 0, 0};
    if (mt_ipc_call(d, MCL_OP_GET_INFO, args, rep) != MCL_OK)
        return -1;
    d->info.width = rep[0];
    d->info.height = rep[1];
    d->info.pitch = rep[2];
    d->info.format = rep[3];
    d->info.bpp = 32u;
    d->info.max_width = rep[0];
    d->info.max_height = rep[1];
    d->info.vram_size = rep[2] * rep[1];
    d->info.vram_used = 0u;
    d->info.fb_count = 1u;
    d->info.mode_sets = 0u;
    d->info.page_flips = rep[5];
    d->ipc_generation = rep[4];
    mt_copy(d->info.driver, sizeof(d->info.driver), "meteoritd");
    mt_copy(d->info.name, sizeof(d->info.name), "meteoritd");
    return 0;
}

static void mt_geometry(MeteoritDisplay *display, const MeteoritWindowDesc *desc,
                        unsigned *ww_out, unsigned *hh_out,
                        unsigned *sx_out, unsigned *sy_out)
{
    unsigned ww, hh, sx, sy;
    unsigned flags = desc->flags & (METEORIT_WINDOW_DECORATED |
                                    METEORIT_WINDOW_FULLSCREEN);
    if (flags & METEORIT_WINDOW_FULLSCREEN) {
        ww = display->info.width;
        hh = display->info.height;
        sx = 0;
        sy = 0;
    } else {
        ww = desc->width ? desc->width : display->info.width;
        hh = desc->height ? desc->height : display->info.height;
        if (ww > display->info.width) ww = display->info.width;
        if (hh > display->info.height) hh = display->info.height;
        sx = desc->x < 0 ? 0u : (unsigned)desc->x;
        sy = desc->y < 0 ? 0u : (unsigned)desc->y;
        if (sx + ww > display->info.width)
            sx = display->info.width > ww ? display->info.width - ww : 0u;
        if (sy + hh > display->info.height)
            sy = display->info.height > hh ? display->info.height - hh : 0u;
    }
    if (!ww) ww = 1u;
    if (!hh) hh = 1u;
    *ww_out = ww; *hh_out = hh; *sx_out = sx; *sy_out = sy;
}

static int mt_ipc_attach_surface(MeteoritWindow *w)
{
    uint32_t args[6], rep[6];
    int st;
    MeteoritDisplay *d = w->display;

    args[0] = 0u; args[1] = 0u; args[2] = 0u;
    args[3] = 0u; args[4] = 0u; args[5] = 0u;
    st = mt_ipc_call(d, MCL_OP_ACQUIRE_DISPLAY, args, rep);
    if (st != MCL_OK)
        return st;
    args[0] = w->surface.width > 0 ? (uint32_t)w->surface.width : 1u;
    args[1] = w->surface.height > 0 ? (uint32_t)w->surface.height : 1u;
    args[2] = w->ipc_flags;
    args[3] = 0u; /* MD_FMT_RGB */
    args[4] = 0u; args[5] = 0u;
    st = mt_ipc_call(d, MCL_OP_CREATE_SURFACE, args, rep);
    if (st != MCL_OK)
        return st;
    w->ipc_surface = rep[0];
    d->ipc_generation = rep[1];
    args[0] = w->ipc_surface;
    args[1] = w->ipc_shm_id;
    args[2] = w->ipc_size;
    args[3] = w->ipc_pitch;
    args[4] = 0u;
    args[5] = 0u;
    st = mt_ipc_call(d, MCL_OP_ATTACH_MEM, args, rep);
    if (st != MCL_OK)
        return st;
    w->ipc_buffer = rep[0];
    args[0] = w->ipc_surface;
    args[1] = 0u; args[2] = 0u; args[3] = 0u; args[4] = 0u; args[5] = 0u;
    (void)mt_ipc_call(d, MCL_OP_FOCUS, args, rep);
    return MCL_OK;
}

static int mt_ipc_create_window(MeteoritDisplay *display,
                                const MeteoritWindowDesc *desc,
                                MeteoritWindow **out)
{
    MeteoritWindow *w;
    unsigned ww, hh, sx, sy;
    uint32_t flags = 0;
    int shm_id;
    void *pixels;

    if (!display || !desc || !out)
        return -1;
    *out = 0;
    mt_geometry(display, desc, &ww, &hh, &sx, &sy);
    if (desc->flags & METEORIT_WINDOW_FULLSCREEN)
        flags |= 2u; /* MD_SURF_FULLSCREEN */
    if (desc->flags & METEORIT_WINDOW_DECORATED)
        flags |= 4u; /* MD_SURF_DECORATED */
    flags |= 1u; /* MD_SURF_FOCUSABLE */
    w = (MeteoritWindow *)delta_alloc((unsigned)sizeof(*w));
    if (!w)
        return -1;
    mt_zero(w, (unsigned)sizeof(*w));
    w->display = display;
    w->ipc = 1;
    w->ipc_flags = flags;
    w->ipc_pitch = ((ww * 4u + 255u) & ~255u);
    if (w->ipc_pitch == 0u) w->ipc_pitch = 256u;
    w->ipc_size = w->ipc_pitch * hh;
    shm_id = delta_shm_create(0u, w->ipc_size);
    if (shm_id <= 0) {
        delta_free(w);
        return -1;
    }
    pixels = delta_shm_attach(shm_id);
    if (!pixels) {
        (void)delta_shm_destroy(shm_id);
        delta_free(w);
        return -1;
    }
    w->ipc_shm_id = (uint32_t)shm_id;
    w->surface.pixels = pixels;
    w->surface.width = (int)ww;
    w->surface.height = (int)hh;
    w->surface.pitch = w->ipc_pitch;
    w->surface.format = 0u;
    if (mt_ipc_attach_surface(w) != MCL_OK) {
        if (w->ipc_surface)
            (void)mt_ipc_call(display, MCL_OP_DESTROY_SURFACE,
                              (uint32_t[6]){w->ipc_surface, 0, 0, 0, 0, 0}, 0);
        (void)delta_shm_detach(pixels);
        (void)delta_shm_destroy(shm_id);
        delta_free(w);
        return -1;
    }
    w->x = (int)sx;
    w->y = (int)sy;
    w->width = ww;
    w->height = hh;
    mt_copy(w->title, sizeof(w->title), desc->title);
    if (desc->background != 0u)
        mt_fill_surface(&w->surface, desc->background);
    *out = w;
    return 0;
}

static int mt_ipc_recreate_window(MeteoritWindow *w)
{
    if (!w || !w->ipc || !w->display)
        return -1;
    if (mt_ipc_attach_surface(w) != MCL_OK)
        return -1;
    w->ipc_seq = 0;
    return 0;
}

static int mt_ipc_reload_server(MeteoritDisplay *d)
{
    int pid;
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t rep[6] = {0, 0, 0, 0, 0, 0};
    if (!d)
        return -1;
    pid = mt_find_pid_once();
    if (pid <= 0)
        return -1;
    if (pid != d->ipc_pid) {
        d->ipc_pid = pid;
        d->ipc = 1;
        d->next_seq = 1u;
        d->ipc_generation = 0u;
    }
    if (mt_ipc_call(d, MCL_OP_PING, args, rep) != MCL_OK ||
        rep[0] != MCL_IPC_MAGIC)
        return -1;
    (void)mt_ipc_refresh_info(d);
    return 0;
}

static int mt_ipc_present_damage(MeteoritWindow *w, unsigned frame,
                                   int dx, int dy, unsigned dw, unsigned dh)
{
    uint32_t args[6], rep[6];
    int st;
    int32_t dmg[1][4];
    uint32_t dc = 0;
    uint32_t packed_wh = 0u, packed_xy = 0u;
    (void)frame;
    if (dw && dh) {
        dmg[0][0] = dx;
        dmg[0][1] = dy;
        dmg[0][2] = (int32_t)dw;
        dmg[0][3] = (int32_t)dh;
        dc = 1u;
        packed_wh = ((dw & 0xFFFFu) << 16) | (dh & 0xFFFFu);
        packed_xy = ((uint32_t)(uint16_t)(int16_t)dy << 16) |
                    (uint32_t)(uint16_t)(int16_t)dx;
    }
    args[0] = w->ipc_surface;
    args[1] = ++w->ipc_seq;
    args[2] = 0u;
    args[3] = w->ipc_buffer;
    args[4] = packed_wh;
    args[5] = packed_xy;
    st = mt_ipc_call_damage(w->display, MCL_OP_COMMIT, args, rep, 2000u,
                            dmg, dc);
    if (st == MCL_ERR_BUS || st == MCL_ERR_STALE_GEN) {
        if (mt_ipc_reload_server(w->display) != 0)
            return METEORIT_ERR_STALE_GEN;
        if (st == MCL_ERR_BUS) {
            args[0] = w->ipc_surface;
            args[3] = w->ipc_buffer;
            st = mt_ipc_call_damage(w->display, MCL_OP_COMMIT, args, rep,
                                    2000u, dmg, dc);
        }
    }
    if (st == MCL_ERR_STALE_GEN) {
        if (mt_ipc_recreate_window(w) != 0)
            return METEORIT_ERR_STALE_GEN;
        args[0] = w->ipc_surface;
        args[1] = ++w->ipc_seq;
        args[3] = w->ipc_buffer;
        st = mt_ipc_call_damage(w->display, MCL_OP_COMMIT, args, rep, 2000u,
                                dmg, dc);
    }
    if (st != MCL_OK)
        return -1;
    args[0] = w->ipc_surface;
    args[1] = w->ipc_seq;
    args[2] = 0u; args[3] = 0u; args[4] = 0u; args[5] = 0u;
    st = mt_ipc_call(w->display, MCL_OP_FRAME_DONE, args, rep);
    if (st == MCL_ERR_STALE_GEN)
        return METEORIT_ERR_STALE_GEN;
    if (st != MCL_OK)
        return -1;
    w->ipc_fence = rep[0];
    return 0;
}

static int mt_fence_poll(void *ctx)
{
    MeteoritWindow *w = (MeteoritWindow *)ctx;
    uint32_t args[6], rep[6];
    if (!w || !w->display)
        return MCL_ERR_BUS;
    args[0] = w->ipc_surface;
    args[1] = w->ipc_fence;
    args[2] = 0u; args[3] = 0u; args[4] = 0u; args[5] = 0u;
    return mt_ipc_call(w->display, MCL_OP_FENCE_WAIT, args, rep);
}

static void mt_fence_sleep(void *ctx, unsigned ms)
{
    (void)ctx;
    delta_sleep(ms);
    delta_yield();
}

uint32_t meteorit_window_fence(MeteoritWindow *window)
{
    return window ? window->ipc_fence : 0u;
}

int meteorit_window_wait_fence(MeteoritWindow *window, unsigned timeout_ms)
{
    int st;
    if (!window)
        return -1;
    if (!window->ipc || window->ipc_fence == 0u)
        return 0;
    st = mcl_wait_fence(timeout_ms ? timeout_ms : 1000u, 2u,
                        mt_fence_poll, mt_fence_sleep, window);
    if (st == MCL_ERR_TIMEOUT)
        return METEORIT_ERR_TIMEOUT;
    if (st == MCL_ERR_DENIED)
        return METEORIT_ERR_DENIED;
    if (st == MCL_ERR_SERVER)
        return -1;
    return st;
}

static int mt_evdev_to_key(uint32_t code, unsigned mods)
{
    static const char *row1 = "1234567890";
    static const char *row1s = "!@#$%^&*()";
    static const char *row2 = "qwertyuiop";
    static const char *row3 = "asdfghjkl";
    static const char *row4 = "zxcvbnm";
    int shift = (mods & 2u) != 0;
    int upper = (((mods & 2u) != 0) ^ ((mods & 4u) != 0));
    if (code == 1u) return 27;
    if (code == 14u) return 8;
    if (code == 15u) return '\t';
    if (code == 28u || code == 96u) return '\n';
    if (code == 57u) return ' ';
    if (code >= 2u && code <= 11u)
        return (unsigned char)(shift ? row1s[code - 2u] : row1[code - 2u]);
    if (code == 12u) return shift ? '_' : '-';
    if (code == 13u) return shift ? '+' : '=';
    if (code >= 16u && code <= 25u) {
        char c = row2[code - 16u];
        return upper ? (c - 'a' + 'A') : c;
    }
    if (code == 26u) return shift ? '{' : '[';
    if (code == 27u) return shift ? '}' : ']';
    if (code >= 30u && code <= 38u) {
        char c = row3[code - 30u];
        return upper ? (c - 'a' + 'A') : c;
    }
    if (code == 39u) return shift ? ':' : ';';
    if (code == 40u) return shift ? '"' : '\'';
    if (code == 41u) return shift ? '~' : '`';
    if (code == 43u) return shift ? '|' : '\\';
    if (code >= 44u && code <= 50u) {
        char c = row4[code - 44u];
        return upper ? (c - 'a' + 'A') : c;
    }
    if (code == 51u) return shift ? '<' : ',';
    if (code == 52u) return shift ? '>' : '.';
    if (code == 53u) return shift ? '?' : '/';
    if (code == 59u) return KEY_F1;
    if (code >= 60u && code <= 68u) return KEY_F1 + (int)(code - 59u);
    if (code == 87u) return KEY_F11;
    if (code == 88u) return KEY_F12;
    if (code == 102u) return KEY_HOME;
    if (code == 103u) return KEY_UP;
    if (code == 104u) return KEY_PGUP;
    if (code == 105u) return KEY_LEFT;
    if (code == 106u) return KEY_RIGHT;
    if (code == 107u) return KEY_END;
    if (code == 108u) return KEY_DOWN;
    if (code == 109u) return KEY_PGDN;
    if (code == 110u) return KEY_INS;
    if (code == 111u) return KEY_DEL;
    return 0;
}

const char *meteorit_version(void)
{
    return METEORIT_VERSION_STRING;
}

int meteorit_init(MeteoritDisplay **out)
{
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t rep[6] = {0, 0, 0, 0, 0, 0};
    unsigned attempt;

    if (!out)
        return -1;
    *out = 0;
    for (attempt = 0; attempt < 120u; attempt++) {
        MeteoritDisplay *d;
        int pid = mt_find_pid_once();
        if (pid > 0) {
            d = (MeteoritDisplay *)delta_alloc((unsigned)sizeof(*d));
            if (!d)
                return -1;
            mt_zero(d, (unsigned)sizeof(*d));
            d->ipc_pid = pid;
            d->ipc = 1;
            d->next_seq = 1u;
            if (mt_ipc_call_timeout(d, MCL_OP_PING, args, rep, 200u) == MCL_OK &&
                rep[0] == MCL_IPC_MAGIC && mt_ipc_refresh_info(d) == 0 &&
                d->info.width > 0 && d->info.height > 0) {
                d->refresh_hz = delta_get_refresh_hz();
                if (!d->refresh_hz)
                    d->refresh_hz = 60u;
                g_ipc_display = d;
                *out = d;
                return 0;
            }
            delta_free(d);
        }
        delta_sleep(25);
    }
    return -1;
}

void meteorit_shutdown(MeteoritDisplay *display)
{
    if (g_ipc_display == display)
        g_ipc_display = 0;
    if (display)
        delta_free(display);
}

int meteorit_get_display_info(MeteoritDisplay *display,
                              MeteoritDisplayInfo *out)
{
    if (!display || !out || !display->ipc)
        return -1;
    if (mt_ipc_refresh_info(display) != 0 &&
        (mt_ipc_reload_server(display) != 0 ||
         mt_ipc_refresh_info(display) != 0))
        return -1;
    mt_zero(out, (unsigned)sizeof(*out));
    out->width = display->info.width;
    out->height = display->info.height;
    out->bpp = display->info.bpp;
    out->pitch = display->info.pitch;
    out->format = display->info.format;
    out->max_width = display->info.max_width;
    out->max_height = display->info.max_height;
    out->vram_size = display->info.vram_size;
    out->vram_used = display->info.vram_used;
    out->fb_count = display->info.fb_count;
    out->mode_sets = display->info.mode_sets;
    out->page_flips = display->info.page_flips;
    out->refresh_hz = display->refresh_hz ? display->refresh_hz : 60u;
    mt_copy(out->driver, sizeof(out->driver), display->info.driver);
    mt_copy(out->name, sizeof(out->name), display->info.name);
    return 0;
}

int meteorit_set_mode(MeteoritDisplay *display, unsigned width,
                      unsigned height, unsigned bpp)
{
    uint32_t args[6] = {width, height, bpp, 0, 0, 0};
    uint32_t rep[6];
    if (!display || !display->ipc)
        return -1;
    if (mt_ipc_call(display, MCL_OP_SET_RESOLUTION, args, rep) != MCL_OK)
        return -1;
    return mt_ipc_refresh_info(display) == 0 ? 0 : -1;
}

int meteorit_window_create(MeteoritDisplay *display,
                           const MeteoritWindowDesc *desc,
                           MeteoritWindow **out)
{
    if (!display || !display->ipc || !desc || !out)
        return -1;
    *out = 0;
    return mt_ipc_create_window(display, desc, out);
}

void meteorit_window_destroy(MeteoritWindow *window)
{
    if (!window)
        return;
    if (window->display && window->display->ipc && window->ipc_surface) {
        uint32_t args[6] = {window->ipc_surface, 0, 0, 0, 0, 0};
        uint32_t rep[6];
        (void)mt_ipc_call(window->display, MCL_OP_DESTROY_SURFACE,
                          args, rep);
    }
    if (window->surface.pixels)
        (void)delta_shm_detach(window->surface.pixels);
    if (window->ipc_shm_id)
        (void)delta_shm_destroy((int)window->ipc_shm_id);
    delta_free(window);
}

int meteorit_window_set_rect(MeteoritWindow *window, int x, int y,
                             unsigned width, unsigned height)
{
    uint32_t args[6], rep[6];
    int st;
    if (!window || !window->display || !window->display->ipc ||
        width == 0 || height == 0)
        return -1;
    args[0] = window->ipc_surface;
    args[1] = (uint32_t)x;
    args[2] = (uint32_t)y;
    args[3] = 0u; args[4] = 0u; args[5] = 0u;
    st = mt_ipc_call(window->display, MCL_OP_MOVE, args, rep);
    if (st == MCL_OK) {
        args[0] = window->ipc_surface;
        args[1] = width;
        args[2] = height;
        args[3] = 0u; args[4] = 0u; args[5] = 0u;
        st = mt_ipc_call(window->display, MCL_OP_RESIZE, args, rep);
    }
    if (st != MCL_OK)
        return -1;
    window->x = x;
    window->y = y;
    window->width = width;
    window->height = height;
    return 0;
}

int meteorit_window_set_title(MeteoritWindow *window, const char *title)
{
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t rep[6] = {0, 0, 0, 0, 0, 0};
    unsigned k;
    if (!window)
        return -1;
    mt_copy(window->title, sizeof(window->title), title);
    if (!window->display || !window->display->ipc || !window->ipc_surface)
        return 0;
    args[0] = window->ipc_surface;
    {
        unsigned len = 0u;
        while (title && title[len] && len < 20u)
            len++;
        for (k = 0u; k < len; k++)
            args[1u + k / 4u] |=
                (uint32_t)(unsigned char)title[k] << ((k % 4u) * 8u);
    }
    if (mt_ipc_call(window->display, MCL_OP_SET_TITLE, args, rep) != MCL_OK)
        return -1;
    return 0;
}

MeteoritSurface *meteorit_window_surface(MeteoritWindow *window)
{
    return window ? &window->surface : 0;
}

int meteorit_window_present(MeteoritWindow *window, unsigned frame)
{
    if (!window || !window->display || !window->display->ipc)
        return -1;
    return mt_ipc_present_damage(window, frame, 0, 0, 0, 0);
}

int meteorit_window_present_rect(MeteoritWindow *window, unsigned frame,
                                 int x, int y, unsigned width, unsigned height)
{
    if (!window || !window->display || !window->display->ipc)
        return -1;
    if (!width || !height)
        return mt_ipc_present_damage(window, frame, 0, 0, 0, 0);
    return mt_ipc_present_damage(window, frame, x, y, width, height);
}

MeteoritContext *meteorit_context_create(MeteoritSurface *surface,
                                         unsigned flags)
{
    MeteoritContext *ctx;
    dgl_surface_t ds;
    int depth;

    if (!surface || !surface->pixels || surface->width <= 0 ||
        surface->height <= 0)
        return 0;
    ctx = (MeteoritContext *)delta_alloc((unsigned)sizeof(*ctx));
    if (!ctx)
        return 0;
    mt_zero(ctx, (unsigned)sizeof(*ctx));
    ds.pixels = surface->pixels;
    ds.width = surface->width;
    ds.height = surface->height;
    ds.pitch = surface->pitch;
    ds.format = surface->format;
    depth = (flags & METEORIT_CONTEXT_DEPTH) ? 24 : 0;
    ctx->dgl = dglCreateContextSurface(&ds, 0, depth, 0);
    if (!ctx->dgl) {
        delta_free(ctx);
        return 0;
    }
    return ctx;
}

void meteorit_context_destroy(MeteoritContext *context)
{
    if (!context)
        return;
    if (dglGetCurrentContext() == context->dgl)
        dglMakeCurrent(0);
    dglDestroyContext(context->dgl);
    delta_free(context);
}

void meteorit_make_current(MeteoritContext *context)
{
    dglMakeCurrent(context ? context->dgl : 0);
}

void meteorit_context_swap(MeteoritContext *context)
{
    if (context && context->dgl)
        dglSwapBuffers(context->dgl);
}

void *meteorit_context_native(MeteoritContext *context)
{
    return context ? (void *)context->dgl : 0;
}

void meteorit_clear(MeteoritContext *context, uint32_t argb)
{
    if (context && context->dgl)
        dgl2dClear(context->dgl, argb);
}

void meteorit_fill_rect(MeteoritContext *context, int x, int y,
                        int width, int height, uint32_t argb)
{
    if (context && context->dgl)
        dgl2dFillRect(context->dgl, x, y, width, height, argb);
}

void meteorit_gradient_rect(MeteoritContext *context, int x, int y,
                            int width, int height, uint32_t top,
                            uint32_t bottom, int vertical)
{
    if (context && context->dgl)
        dgl2dGradientRect(context->dgl, x, y, width, height, top, bottom,
                          vertical);
}

void meteorit_line(MeteoritContext *context, int x0, int y0,
                   int x1, int y1, uint32_t argb)
{
    if (context && context->dgl)
        dgl2dLine(context->dgl, x0, y0, x1, y1, argb);
}

int meteorit_poll_event(MeteoritEvent *event)
{
    if (!event)
        return 0;
    mt_zero(event, (unsigned)sizeof(*event));
    if (!g_ipc_display || !g_ipc_display->ipc)
        return 0;
    for (;;) {
        uint8_t buf[MCL_IPC_MAX_WIRE];
        int n = delta_ipc_recv(MCL_IPC_EVENT_TYPE, buf, (unsigned)sizeof(buf));
        mcl_msg_t msg;
        mcl_event_t ev;
        if (n < (int)MCL_IPC_WIRE_SIZE ||
            mcl_decode(buf, (unsigned)n, &msg) != 0 ||
            mcl_decode_event(&msg, &ev) != 0)
            return 0;
        if (ev.type == MCL_EVENT_SURFACE_LOST) {
            event->type = METEORIT_EVENT_SURFACE_LOST;
            event->surface_id = ev.target_surface;
            event->owner_pid = (int32_t)ev.code;
            return 1;
        }
        if (ev.type == MCL_EVENT_FRAME_DONE) {
            event->type = METEORIT_EVENT_FRAME_DONE;
            event->surface_id = ev.target_surface;
            event->commit_seq = ev.code;
            event->present_ms = (uint32_t)ev.value;
            return 1;
        }
        if (ev.type == MCL_INPUT_KEY) {
            int key = mt_evdev_to_key(ev.code, (unsigned)ev.value);
            if (key) {
                event->type = METEORIT_EVENT_KEY;
                event->key = key;
                event->mods = (unsigned)ev.value & 7u;
                return 1;
            }
            continue;
        }
        if (ev.type == MCL_INPUT_WHEEL) {
            event->type = METEORIT_EVENT_MOUSE_WHEEL;
            event->wheel = ev.value;
            return 1;
        }
        if (ev.type == MCL_INPUT_REL || ev.type == MCL_INPUT_ABS) {
            event->x = ev.local_x;
            event->y = ev.local_y;
            event->buttons = ev.buttons;
            if (ev.type == MCL_INPUT_REL && ev.code != 0u)
                event->type = METEORIT_EVENT_MOUSE_BUTTON;
            else
                event->type = METEORIT_EVENT_MOUSE_MOVE;
            return 1;
        }
    }
}
