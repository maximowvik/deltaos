/* system/meteorit/src/meteorit.c — тонкий клиентский SDK Meteorit.
 *
 * Этап 3.1.8/5: клиентские библиотеки не управляют DRM-scanout. Объекты
 * окна/поверхности и вывод кадров идут через DeltaIPC к системному
 * композитору meteoritd; DGL/MGL рисуют только в поверхность клиента. */

#include "meteorit/meteorit.h"
#include "meteorit/mgl.h"
#include "libdelta.h"
#include "meteorit_client.h"
#include "kernel/meteorit_perf.h"
#include "system/meteorit/delta_mem.h"
#include "drivers/gpu/delta_fmt.h"

#define MT_MAX_BUFFERS 3u
/* L1.4: предел одновременно отправленных кадров (совпадает с MD_MAX_PENDING). */
#define MT_MAX_PENDING 2u
/* 9.6.4: всплеск KEY+TEXT+release не должен теряться в очереди событий. */
#define MT_EVENT_QUEUE 128u

typedef struct mt_window_buffer {
    uint32_t shm_id;
    uint32_t mem_id;
    delta_mem_manager_t *mgr;
    void *pixels;
    uint32_t pitch;
    uint32_t size;
    uint32_t server_index;
    uint32_t age;
    uint32_t pending_seq;
    uint32_t acquire_fence;
    uint32_t release_fence;
    int pending;
} mt_window_buffer_t;

struct meteorit_display {
    struct sys_drm_info info;
    unsigned refresh_hz;
    int ipc;
    int ipc_pid;
    uint32_t ipc_generation;
    uint32_t next_seq;
    uint32_t wire_version; /* 2 = v2 attrs, 3 = legacy v[6] */
    uint32_t abi_version;  /* kernel Meteorit ABI, 0 if unavailable */
    delta_mem_manager_t dmem;
    MeteoritWindow *windows;
    struct meteorit_display *next;
    MeteoritEvent evq[MT_EVENT_QUEUE];
    unsigned evq_head, evq_tail, evq_count;
};

struct meteorit_window {
    MeteoritDisplay *display;
    MeteoritSurface surface;
    int ipc;
    uint32_t ipc_surface;
    uint32_t ipc_pitch;
    uint32_t ipc_size;
    uint32_t ipc_seq;
    uint32_t last_frame;
    int have_frame;
    uint32_t ipc_fence;
    uint32_t ipc_acquire_fence;
    uint32_t ipc_flags;
    int parent_pid;
    mt_window_buffer_t buffers[MT_MAX_BUFFERS];
    unsigned buffer_count;
    unsigned back_buffer;
    int x, y;
    unsigned width, height;
    char title[32];
    char icon[32];
    unsigned buttons;
    MeteoritWindow *next;
    MeteoritEvent evq[MT_EVENT_QUEUE];
    unsigned evq_head, evq_tail, evq_count;
};

struct meteorit_context {
    DGLContext *dgl;
    unsigned width;
    unsigned height;
};

/* 9.1.1: client_draw_us — время от первого draw-вызова кадра до present;
 * syscall выполняется один раз на кадр, а не на каждый примитив. */
static uint32_t g_mt_draw_start_us;
static uint32_t g_mt_draw_bytes;

static void mt_draw_mark(uint32_t bytes)
{
    if (!g_mt_draw_start_us)
        g_mt_draw_start_us = delta_perf_now_us();
    g_mt_draw_bytes += bytes;
}

static void mt_perf_flush_draw(void)
{
    if (!g_mt_draw_start_us)
        return;
    delta_perf_record(METEORIT_PERF_CLIENT_DRAW,
                      delta_perf_now_us() - g_mt_draw_start_us,
                      g_mt_draw_bytes);
    g_mt_draw_start_us = 0u;
    g_mt_draw_bytes = 0u;
}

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
            if (s->format == DELTA_FMT_XBGR8888_LE)
                row[x] = (b << 16) | (g << 8) | r;
            else
                row[x] = (r << 16) | (g << 8) | b;
        }
    }
}

/* Список дисплеев для deprecated meteorit_poll_event; новый API
 * (meteorit_display_* / meteorit_window_*) работает с явным указателем. */
static MeteoritDisplay *g_displays;

static int mt_from_mcl(int st)
{
    if (st == MCL_OK)
        return 0;
    if (st == MCL_ERR_STALE_GEN)
        return METEORIT_ERR_STALE_GEN;
    if (st == MCL_ERR_TIMEOUT)
        return METEORIT_ERR_TIMEOUT;
    if (st == MCL_ERR_DENIED)
        return METEORIT_ERR_DENIED;
    if (st == MCL_ERR_BUSY)
        return METEORIT_ERR_BUSY;
    if (st == MCL_ERR_BUS)
        return METEORIT_ERR_BUS;
    if (st == MCL_ERR_SERVER)
        return METEORIT_ERR_SERVER;
    return METEORIT_ERR_SERVER;
}

static int mt_read_pid_path(const char *path)
{
    char buf[32];
    unsigned len = 0, i;
    int pid = 0;
    if (!path || !fs_file_read(path, buf, sizeof(buf) - 1u, &len))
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

static int mt_read_pid_file(void)
{
    int pid = mt_read_pid_path("/system/services/meteorit-compositor/pid");
    if (pid > 0)
        return pid;
    return mt_read_pid_path("/system/services/meteoritd/pid");
}

static int mt_find_pid_once(void)
{
    int pid = delta_find_process("meteorit-compositor.elf");
    if (pid > 0)
        return pid;
    pid = delta_find_process("meteoritd.elf");
    if (pid > 0)
        return pid;
    pid = delta_find_process("meteorit-wm.elf");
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
        uint32_t elapsed = delta_uptime_ms() - start;
        uint32_t remain = timeout_ms - elapsed;
        int wp;
        /* 9.4.1/9.4.2: ожидание ответа по событию mailbox без busy-sleep. */
        wp = delta_ipc_wait(MCL_IPC_RESP_TYPE, remain ? remain : 1u);
        if (wp <= 0)
            break;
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

static int mt_ipc_reload_server(MeteoritDisplay *d);
static int mt_ipc_recreate_window(MeteoritWindow *w);

static void mt_update_surface(MeteoritWindow *w)
{
    mt_window_buffer_t *b;
    if (!w || w->buffer_count == 0u)
        return;
    b = &w->buffers[w->back_buffer % w->buffer_count];
    w->surface.pixels = b->pixels;
    w->surface.width = (int)w->width;
    w->surface.height = (int)w->height;
    w->surface.pitch = b->pitch;
    w->surface.format = 0u;
}

static void mt_window_link(MeteoritWindow *w)
{
    if (!w || !w->display)
        return;
    w->next = w->display->windows;
    w->display->windows = w;
}

static void mt_window_unlink(MeteoritWindow *w)
{
    MeteoritWindow **pp;
    if (!w || !w->display)
        return;
    pp = &w->display->windows;
    while (*pp) {
        if (*pp == w) {
            *pp = w->next;
            break;
        }
        pp = &(*pp)->next;
    }
    w->next = 0;
}

static MeteoritWindow *mt_find_window(MeteoritDisplay *d, uint32_t surface)
{
    MeteoritWindow *w;
    if (!d || !surface)
        return 0;
    for (w = d->windows; w; w = w->next)
        if (w->ipc_surface == surface)
            return w;
    return 0;
}

static void mt_evq_push(MeteoritEvent *q, unsigned *head, unsigned *tail,
                        unsigned *count, const MeteoritEvent *ev)
{
    if (!q || !head || !tail || !count || !ev)
        return;
    if (*count >= MT_EVENT_QUEUE) {
        *head = (*head + 1u) % MT_EVENT_QUEUE;
        (*count)--;
    }
    q[*tail] = *ev;
    *tail = (*tail + 1u) % MT_EVENT_QUEUE;
    (*count)++;
}

static int mt_evq_pop(MeteoritEvent *q, unsigned *head, unsigned *tail,
                      unsigned *count, MeteoritEvent *out)
{
    if (!q || !head || !tail || !count || !out || *count == 0u)
        return 0;
    *out = q[*head];
    *head = (*head + 1u) % MT_EVENT_QUEUE;
    (*count)--;
    (void)tail;
    return 1;
}

static void mt_queue_display_event(MeteoritDisplay *d, const MeteoritEvent *ev)
{
    if (d)
        mt_evq_push(d->evq, &d->evq_head, &d->evq_tail, &d->evq_count, ev);
}

static void mt_queue_window_event(MeteoritWindow *w, const MeteoritEvent *ev)
{
    if (w)
        mt_evq_push(w->evq, &w->evq_head, &w->evq_tail,
                    &w->evq_count, ev);
}

static int mt_pop_display_event(MeteoritDisplay *d, MeteoritEvent *out)
{
    return d ? mt_evq_pop(d->evq, &d->evq_head, &d->evq_tail,
                          &d->evq_count, out) : 0;
}

static int mt_pop_window_event(MeteoritWindow *w, MeteoritEvent *out)
{
    return w ? mt_evq_pop(w->evq, &w->evq_head, &w->evq_tail,
                          &w->evq_count, out) : 0;
}

static unsigned mt_utf8_encode(uint32_t cp, char out[4])
{
    if (!out)
        return 0u;
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1u;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2u;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3u;
    }
    if (cp <= 0x10FFFFu) {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        return 4u;
    }
    return 0u;
}

static int mt_decode_public_event(MeteoritDisplay *d, const mcl_event_t *ev,
                                  MeteoritEvent *event)
{
    if (!ev || !event)
        return 0;
    event->surface_id = ev->target_surface;
    event->ts_ns = ev->ts_ns;
    if (ev->type == MCL_EVENT_SURFACE_LOST) {
        event->type = METEORIT_EVENT_SURFACE_LOST;
        event->owner_pid = (int32_t)ev->code;
        return 1;
    }
    if (ev->type == MCL_EVENT_FRAME_DONE) {
        MeteoritWindow *w = mt_find_window(d, ev->target_surface);
        if (w) {
            unsigned i;
            for (i = 0u; i < w->buffer_count; i++) {
                if (w->buffers[i].pending &&
                    (ev->code == 0u ||
                     w->buffers[i].pending_seq == ev->code)) {
                    w->buffers[i].pending = 0;
                    w->buffers[i].pending_seq = 0u;
                    w->buffers[i].release_fence = ev->fence;
                }
            }
            w->ipc_fence = ev->fence;
        }
        event->type = METEORIT_EVENT_FRAME_DONE;
        event->commit_seq = ev->code;
        event->fence = ev->fence;
        event->present_ts_ns = ev->present_ts_ns;
        event->refresh_period_ns = ev->refresh_period_ns;
        event->present_ms = (uint32_t)(ev->present_ts_ns / 1000000ull);
        return 1;
    }
    if (ev->type == MCL_EVENT_CLOSE) {
        event->type = METEORIT_EVENT_CLOSE;
        return 1;
    }
    if (ev->type == MCL_EVENT_CONFIGURE) {
        event->type = METEORIT_EVENT_CONFIGURE;
        event->x = (int)ev->code;
        event->y = (int)ev->value;
        event->width = (unsigned)ev->local_x;
        event->height = (unsigned)ev->local_y;
        return 1;
    }
    if (ev->type == MCL_EVENT_FOCUS_IN) {
        event->type = METEORIT_EVENT_FOCUS_IN;
        return 1;
    }
    if (ev->type == MCL_EVENT_FOCUS_OUT) {
        event->type = METEORIT_EVENT_FOCUS_OUT;
        return 1;
    }
    if (ev->type == MCL_EVENT_POINTER_ENTER) {
        event->type = METEORIT_EVENT_POINTER_ENTER;
        return 1;
    }
    if (ev->type == MCL_EVENT_POINTER_LEAVE) {
        event->type = METEORIT_EVENT_POINTER_LEAVE;
        return 1;
    }
    if (ev->type == MCL_EVENT_PROPERTY_NOTIFY) {
        event->type = METEORIT_EVENT_PROPERTY_NOTIFY;
        event->property = ev->code;
        return 1;
    }
    if (ev->type == MCL_INPUT_KEY) {
        event->type = METEORIT_EVENT_KEY;
        event->key = (int)ev->code;
        event->mods = (unsigned)ev->value & 0xFFu;
        event->pressed = (ev->value & 0x100) ? 1u : 0u;
        event->repeat = (ev->value & 0x200) ? 1u : 0u;
        return 1;
    }
    if (ev->type == MCL_INPUT_TEXT) {
        event->type = METEORIT_EVENT_TEXT;
        event->codepoint = ev->code;
        event->mods = (unsigned)ev->value & 0xFFu;
        event->text_len = mt_utf8_encode(ev->code, event->text);
        return 1;
    }
    if (ev->type == MCL_INPUT_BUTTON) {
        event->type = METEORIT_EVENT_MOUSE_BUTTON;
        event->button = (int)ev->code;
        event->pressed = ev->value ? 1u : 0u;
        event->x = ev->local_x;
        event->y = ev->local_y;
        event->buttons = ev->buttons;
        return 1;
    }
    if (ev->type == MCL_INPUT_WHEEL) {
        event->type = METEORIT_EVENT_MOUSE_WHEEL;
        event->wheel = ev->value;
        event->x = ev->local_x;
        event->y = ev->local_y;
        event->buttons = ev->buttons;
        return 1;
    }
    if (ev->type == MCL_INPUT_REL || ev->type == MCL_INPUT_ABS) {
        event->type = METEORIT_EVENT_MOUSE_MOVE;
        event->x = ev->local_x;
        event->y = ev->local_y;
        event->buttons = ev->buttons;
        if (ev->type == MCL_INPUT_REL) {
            if (ev->code == 0u)
                event->rel_dx = ev->value;
            else if (ev->code == 1u)
                event->rel_dy = ev->value;
        }
        return 1;
    }
    return 0;
}

static int mt_pump_raw_event(MeteoritDisplay *d)
{
    uint8_t buf[MCL_IPC_MAX_WIRE];
    mcl_msg_t msg;
    mcl_event_t raw;
    MeteoritEvent ev;
    MeteoritWindow *w;
    int n;

    if (!d || !d->ipc)
        return 0;
    n = delta_ipc_recv(MCL_IPC_EVENT_TYPE, buf, (unsigned)sizeof(buf));
    if (n < (int)MCL_IPC_WIRE_SIZE)
        return 0;
    if (mcl_decode(buf, (unsigned)n, &msg) != 0 ||
        mcl_decode_event(&msg, &raw) != 0)
        return 0;
    mt_zero(&ev, (unsigned)sizeof(ev));
    if (!mt_decode_public_event(d, &raw, &ev))
        return 0;
    w = mt_find_window(d, ev.surface_id);
    if (w)
        mt_queue_window_event(w, &ev);
    else
        mt_queue_display_event(d, &ev);
    return 1;
}

static unsigned mt_pump_events(MeteoritDisplay *d, unsigned max_events)
{
    unsigned n = 0u;
    while (n < max_events && mt_pump_raw_event(d))
        n++;
    return n;
}

static void mt_free_buffer(mt_window_buffer_t *b)
{
    if (!b)
        return;
    if (b->mgr && b->mem_id)
        (void)dmem_os_release(b->mgr, b->mem_id, delta_getpid(), 1);
    else {
        if (b->pixels)
            (void)delta_shm_detach(b->pixels);
        if (b->shm_id)
            (void)delta_shm_destroy((int)b->shm_id);
    }
    mt_zero(b, (unsigned)sizeof(*b));
}

static void mt_free_buffers(mt_window_buffer_t *bufs, unsigned count)
{
    unsigned i;
    if (!bufs)
        return;
    for (i = 0u; i < count; i++)
        mt_free_buffer(&bufs[i]);
}

static int mt_alloc_buffers(mt_window_buffer_t *out, unsigned width,
                            unsigned height, uint32_t *pitch_out,
                            uint32_t *size_out, unsigned *count_out,
                            delta_mem_manager_t *mgr)
{
    uint32_t pitch = 0, size = 0;
    unsigned i;
    if (!out || !mgr || width == 0u || height == 0u)
        return METEORIT_ERR_INVALID;
    mt_zero(out, (unsigned)(sizeof(*out) * MT_MAX_BUFFERS));
    for (i = 0u; i < MT_MAX_BUFFERS; i++) {
        delta_mem_t *obj = 0;
        int st = dmem_os_create(mgr, delta_getpid(), width, height,
                                DMEM_FMT_RGB,
                                DMEM_DOMAIN_CPU | DMEM_DOMAIN_DISPLAY,
                                &obj);
        if (st != DMEM_OK || !obj) {
            if (i >= 2u)
                break;
            mt_free_buffers(out, MT_MAX_BUFFERS);
            return METEORIT_ERR_NO_RES;
        }
        out[i].shm_id = dmem_os_shm_id(obj);
        out[i].mem_id = obj->mem_id;
        out[i].mgr = mgr;
        out[i].pixels = obj->pixels;
        out[i].pitch = obj->pitch;
        out[i].size = obj->size;
        out[i].age = 0u;
        out[i].pending = 0;
        pitch = obj->pitch;
        size = obj->size;
    }
    if (i < 2u) {
        mt_free_buffers(out, MT_MAX_BUFFERS);
        return METEORIT_ERR_NO_RES;
    }
    if (pitch_out)
        *pitch_out = pitch;
    if (size_out)
        *size_out = size;
    if (count_out)
        *count_out = i;
    return 0;
}

static int mt_wait_free_buffer(MeteoritWindow *w, unsigned timeout_ms)
{
    uint32_t start;
    uint32_t perf_t0 = delta_perf_now_us();
    if (!w || w->buffer_count == 0u)
        return MCL_ERR_BUS;
    start = delta_uptime_ms();
    for (;;) {
        unsigned off;
        for (off = 1u; off <= w->buffer_count; off++) {
            unsigned i = (w->back_buffer + off) % w->buffer_count;
            if (!w->buffers[i].pending) {
                w->back_buffer = i;
                mt_update_surface(w);
                delta_perf_record(METEORIT_PERF_IPC_QUEUE_WAIT,
                                  delta_perf_now_us() - perf_t0, 0);
                return MCL_OK;
            }
        }
        if (delta_uptime_ms() - start >= timeout_ms) {
            delta_perf_record(METEORIT_PERF_IPC_QUEUE_WAIT,
                              delta_perf_now_us() - perf_t0, 0);
            return MCL_ERR_TIMEOUT;
        }
        if (w->display && mt_pump_raw_event(w->display))
            continue;
        {
            uint32_t elapsed = delta_uptime_ms() - start;
            uint32_t remain = timeout_ms > elapsed ? timeout_ms - elapsed : 1u;
            /* 9.4.2: ждём FRAME_DONE/событие по mailbox, не sleep-поллинг. */
            (void)delta_ipc_wait(0u, remain);
        }
    }
}

static unsigned mt_pending_count(const MeteoritWindow *w)
{
    unsigned i, n = 0u;
    if (!w)
        return 0u;
    for (i = 0u; i < w->buffer_count; i++)
        if (w->buffers[i].pending)
            n++;
    return n;
}

/* L1.4: backpressure — не отправлять новый COMMIT, пока в очереди сервера
 * уже MT_MAX_PENDING кадров (иначе сервер вернёт QUEUE_FULL и кадр будет
 * отброшен). Ждём FRAME_DONE через mailbox, без sleep-поллинга. */
static int mt_wait_pending_below(MeteoritWindow *w, unsigned limit,
                                 unsigned timeout_ms)
{
    uint32_t start;
    if (!w)
        return MCL_ERR_BUS;
    start = delta_uptime_ms();
    while (mt_pending_count(w) >= limit) {
        if (w->display && mt_pump_raw_event(w->display))
            continue;
        {
            uint32_t elapsed = (uint32_t)(delta_uptime_ms() - start);
            if (elapsed >= timeout_ms)
                return MCL_ERR_TIMEOUT;
            (void)delta_ipc_wait(0u, timeout_ms - elapsed);
        }
    }
    return MCL_OK;
}

static int mt_any_pending_frames(const MeteoritWindow *w)
{
    unsigned i;
    if (!w)
        return 0;
    for (i = 0u; i < w->buffer_count; i++)
        if (w->buffers[i].pending)
            return 1;
    return 0;
}

static int mt_ipc_request_frame_retry(MeteoritWindow *w)
{
    unsigned tries;
    for (tries = 0u; tries < 4u; tries++) {
        uint32_t args[6] = {0, 0, 0, 0, 0, 0};
        uint32_t rep[6] = {0, 0, 0, 0, 0, 0};
        int st;
        args[0] = w->ipc_surface;
        st = mt_ipc_call(w->display, MCL_OP_REQUEST_FRAME, args, rep);
        if (st == MCL_OK)
            return 0;
        if (st == MCL_ERR_BUS) {
            if (mt_ipc_reload_server(w->display) != 0)
                return -1;
            continue;
        }
        if (st == MCL_ERR_STALE_GEN) {
            if (mt_ipc_recreate_window(w) != 0)
                return -1;
            continue;
        }
        return -1;
    }
    return -1;
}

static int mt_ipc_attach_surface(MeteoritWindow *w)
{
    uint32_t args[6], rep[6];
    int st;
    unsigned i;
    MeteoritDisplay *d = w->display;

    args[0] = 0u; args[1] = 0u; args[2] = 0u;
    args[3] = 0u; args[4] = 0u; args[5] = 0u;
    st = mt_ipc_call_timeout(d, MCL_OP_ACQUIRE_DISPLAY, args, rep, 8000u);
    if (st != MCL_OK)
        return st;
    args[0] = w->width ? w->width : 1u;
    args[1] = w->height ? w->height : 1u;
    args[2] = w->ipc_flags;
    args[3] = 0u;
    args[4] = (uint32_t)w->parent_pid;
    args[5] = 0u;
    st = mt_ipc_call_timeout(d, MCL_OP_CREATE_SURFACE, args, rep, 8000u);
    if (st != MCL_OK)
        return st;
    w->ipc_surface = rep[0];
    d->ipc_generation = rep[1];
    for (i = 0u; i < w->buffer_count; i++) {
        args[0] = w->ipc_surface;
        args[1] = w->buffers[i].mem_id ? w->buffers[i].mem_id :
                  w->buffers[i].shm_id;
        args[2] = w->ipc_size;
        args[3] = w->ipc_pitch;
        args[4] = 0u;
        args[5] = 0u;
        st = mt_ipc_call_timeout(d, MCL_OP_ATTACH_MEM, args, rep, 8000u);
        if (st != MCL_OK) {
            /* Адресное пространство сервера (28 МиБ) может не вместить
             * три полноэкранных буфера вместе с двумя FB композитора:
             * оставляем двойную буферизацию (2 буфера). */
            if (i >= 2u && st == MCL_ERR_SERVER) {
                unsigned k;
                for (k = i; k < w->buffer_count; k++)
                    mt_free_buffer(&w->buffers[k]);
                w->buffer_count = i;
                break;
            }
            return st;
        }
        w->buffers[i].server_index = rep[0];
        w->buffers[i].pending = 0;
        w->buffers[i].pending_seq = 0u;
        w->buffers[i].acquire_fence = 0u;
        w->buffers[i].release_fence = 0u;
        w->buffers[i].age = 0u;
    }
    w->back_buffer = 0u;
    mt_update_surface(w);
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
    unsigned ww, hh, sx, sy, i;
    uint32_t flags = 0;

    if (!display || !desc || !out)
        return METEORIT_ERR_INVALID;
    *out = 0;
    mt_geometry(display, desc, &ww, &hh, &sx, &sy);
    if (desc->flags & METEORIT_WINDOW_FULLSCREEN)
        flags |= 2u;
    if (desc->flags & METEORIT_WINDOW_DECORATED)
        flags |= 4u;
    if (desc->flags & METEORIT_WINDOW_MODAL)
        flags |= 0x0400u; /* MD_SURF_MODAL */
    if (desc->flags & METEORIT_WINDOW_PARENT_MODAL)
        flags |= 0x0800u; /* MD_SURF_PARENT_MODAL */
    if (desc->flags & (METEORIT_WINDOW_DIALOG | METEORIT_WINDOW_MODAL |
                       METEORIT_WINDOW_PARENT_MODAL)) {
        /* Всплывающие окна всегда декорированы и попадают в панель задач. */
        flags |= 4u | 0x0008u; /* MD_SURF_DECORATED | MD_SURF_DIALOG */
    }
    flags |= 1u;
    w = (MeteoritWindow *)delta_alloc((unsigned)sizeof(*w));
    if (!w)
        return METEORIT_ERR_NO_RES;
    mt_zero(w, (unsigned)sizeof(*w));
    w->display = display;
    w->ipc = 1;
    w->ipc_flags = flags;
    if (desc->flags & METEORIT_WINDOW_PARENT_MODAL) {
        w->parent_pid = desc->parent_pid > 0 ? desc->parent_pid
                                             : (int)delta_getpid();
    }
    w->width = ww;
    w->height = hh;
    {
        int st = mt_alloc_buffers(w->buffers, ww, hh, &w->ipc_pitch,
                                  &w->ipc_size, &w->buffer_count,
                                  &display->dmem);
        if (st != 0) {
            delta_free(w);
            return st;
        }
    }
    /* Буферы окна в dmem не гарантируют нулевое содержимое; до первой
     * отрисовки в новом back-буфере могли показываться мусорные цвета. */
    for (i = 0u; i < w->buffer_count; i++) {
        if (w->buffers[i].pixels && w->buffers[i].size)
            mt_zero(w->buffers[i].pixels, w->buffers[i].size);
    }
    mt_update_surface(w);
    {
        int st = mt_ipc_attach_surface(w);
        if (st != MCL_OK) {
            if (w->ipc_surface)
                (void)mt_ipc_call(display, MCL_OP_DESTROY_SURFACE,
                                  (uint32_t[6]){w->ipc_surface, 0, 0, 0, 0, 0}, 0);
            mt_free_buffers(w->buffers, MT_MAX_BUFFERS);
            delta_free(w);
            return mt_from_mcl(st);
        }
    }
    w->x = (int)sx;
    w->y = (int)sy;
    mt_copy(w->title, sizeof(w->title), desc->title);
    mt_copy(w->icon, sizeof(w->icon), desc->icon);
    w->buttons = desc->buttons ? desc->buttons : METEORIT_WINDOW_BUTTON_ALL;
    if (flags & 0x0008u) {
        /* Диалог: только кнопка закрытия, как в классических системах. */
        w->buttons &= ~(METEORIT_WINDOW_BUTTON_MIN |
                        METEORIT_WINDOW_BUTTON_MAX);
        w->buttons |= METEORIT_WINDOW_BUTTON_CLOSE;
    }
    if (desc->background != 0u) {
        for (i = 0u; i < w->buffer_count; i++) {
            MeteoritSurface tmp;
            tmp.pixels = w->buffers[i].pixels;
            tmp.width = (int)ww;
            tmp.height = (int)hh;
            tmp.pitch = w->buffers[i].pitch;
            tmp.format = 0u;
            mt_fill_surface(&tmp, desc->background);
        }
    }
    mt_window_link(w);
    (void)meteorit_window_set_title(w, desc->title);
    if (w->icon[0]) (void)meteorit_window_set_icon(w, w->icon);
    (void)meteorit_window_set_buttons(w, w->buttons);
    {
        uint32_t margs[6] = { w->ipc_surface, (uint32_t)sx, (uint32_t)sy,
                              0u, 0u, 0u };
        uint32_t mrep[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
        (void)mt_ipc_call(display, MCL_OP_MOVE, margs, mrep);
    }
    *out = w;
    return 0;
}

static int mt_ipc_recreate_window(MeteoritWindow *w)
{
    if (!w || !w->ipc || !w->display)
        return -1;
    if (mt_ipc_attach_surface(w) != MCL_OK)
        return -1;
    w->ipc_seq = 0u;
    w->ipc_fence = 0u;
    mt_update_surface(w);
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

static int mt_ipc_send_damage(MeteoritDisplay *d, uint16_t op,
                              const uint32_t args[6],
                              const int32_t damage[][4], uint32_t damage_count)
{
    mcl_msg_t req;
    uint8_t buf[MCL_IPC_MAX_WIRE];
    unsigned len, i;

    if (!d || !d->ipc || d->ipc_pid <= 0)
        return MCL_ERR_BUS;
    if (damage_count > MCL_IPC_MAX_DAMAGE)
        return MCL_ERR_SERVER;
    if (mcl_make_request_gen(&req, op, delta_getpid(), d->next_seq++,
                             d->ipc_generation, args) != 0)
        return MCL_ERR_BUS;
    req.flags |= MCL_FLAG_NO_REPLY;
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
    return MCL_OK;
}

static int mt_ipc_present_damage_list(MeteoritWindow *w, unsigned frame,
                                      const int32_t (*dmg_in)[4],
                                      uint32_t dc_in)
{
    uint32_t args[6], rep[6];
    int st = MCL_ERR_BUS;
    int32_t dmg[MCL_IPC_MAX_DAMAGE][4];
    uint32_t dc = 0;
    uint32_t packed_wh = 0u, packed_xy = 0u;
    uint32_t acq_fence = 0u;
    unsigned tries, bi, i;
    mt_window_buffer_t *b;
    int swapchain;

    if (!w || !w->display || !w->display->ipc || w->buffer_count == 0u ||
        dc_in > MCL_IPC_MAX_DAMAGE)
        return -1;
    for (i = 0u; i < dc_in; i++) {
        if (!dmg_in || dmg_in[i][2] <= 0 || dmg_in[i][3] <= 0)
            continue;
        dmg[dc][0] = dmg_in[i][0];
        dmg[dc][1] = dmg_in[i][1];
        dmg[dc][2] = dmg_in[i][2];
        dmg[dc][3] = dmg_in[i][3];
        dc++;
    }
    if (dc == 1u) {
        uint32_t dx = (uint32_t)dmg[0][0];
        uint32_t dy = (uint32_t)dmg[0][1];
        uint32_t dw = (uint32_t)dmg[0][2];
        uint32_t dh = (uint32_t)dmg[0][3];
        packed_wh = ((dw & 0xFFFFu) << 16) | (dh & 0xFFFFu);
        packed_xy = ((uint32_t)(uint16_t)(int16_t)dy << 16) |
                    (uint32_t)(uint16_t)(int16_t)dx;
    }
    acq_fence = w->ipc_acquire_fence;
    swapchain = (frame != 0u);
    if (swapchain) {
        if (w->have_frame && frame <= w->last_frame)
            return -1;
        w->last_frame = frame;
        w->have_frame = 1;
        if (mt_pending_count(w) >= MT_MAX_PENDING) {
            if (mt_wait_pending_below(w, MT_MAX_PENDING, 1000u) != MCL_OK)
                return METEORIT_ERR_TIMEOUT;
        }
        if (w->buffers[w->back_buffer].pending) {
            if (mt_wait_free_buffer(w, 1000u) != MCL_OK)
                return METEORIT_ERR_TIMEOUT;
        }
        /* 9.4.5: COMMIT сам инициирует FRAME_DONE; отдельный
         * REQUEST_FRAME в горячем пути больше не нужен. */
    }
    bi = swapchain ? w->back_buffer : 0u;
    if (swapchain) {
        /* 9.6.3: горячий COMMIT не ждёт ответа сервера; FRAME_DONE
         * придёт событием и освободит буфер. */
        args[0] = w->ipc_surface;
        args[1] = ++w->ipc_seq;
        args[2] = acq_fence;
        args[3] = w->buffers[bi].server_index;
        args[4] = packed_wh;
        args[5] = packed_xy;
        for (tries = 0u; tries < 4u; tries++) {
            if (acq_fence != 0u)
                st = mt_ipc_call_damage(w->display, MCL_OP_COMMIT, args,
                                        rep, 2000u, dmg, dc);
            else
                st = mt_ipc_send_damage(w->display, MCL_OP_COMMIT, args,
                                        dmg, dc);
            if (st == MCL_OK)
                break;
            if (st == MCL_ERR_BUSY) {
                (void)mt_pump_raw_event(w->display);
                (void)delta_ipc_wait(0u, 2u);
                continue;
            }
            if (st == MCL_ERR_BUS) {
                if (mt_ipc_reload_server(w->display) != 0)
                    return -1;
                continue;
            }
            if (st == MCL_ERR_STALE_GEN) {
                if (mt_ipc_recreate_window(w) != 0)
                    return METEORIT_ERR_STALE_GEN;
                bi = w->back_buffer;
                args[3] = w->buffers[bi].server_index;
                continue;
            }
            return -1;
        }
    } else {
        for (tries = 0u; tries < 4u; tries++) {
            b = &w->buffers[bi];
            args[0] = w->ipc_surface;
            args[1] = ++w->ipc_seq;
            args[2] = acq_fence;
            args[3] = b->server_index;
            args[4] = packed_wh;
            args[5] = packed_xy;
            st = mt_ipc_call_damage(w->display, MCL_OP_COMMIT, args, rep,
                                    2000u, dmg, dc);
            if (st == MCL_OK)
                break;
            if (st == MCL_ERR_BUS) {
                if (mt_ipc_reload_server(w->display) != 0)
                    return -1;
                continue;
            }
            if (st == MCL_ERR_STALE_GEN) {
                if (mt_ipc_recreate_window(w) != 0)
                    return METEORIT_ERR_STALE_GEN;
                bi = w->back_buffer;
                continue;
            }
            return -1;
        }
    }
    if (st != MCL_OK)
        return -1;
    w->ipc_acquire_fence = 0u;
    if (!swapchain)
        return 0;
    b = &w->buffers[bi];
    b->acquire_fence = acq_fence;
    b->release_fence = 0u;
    b->pending = 1;
    b->pending_seq = w->ipc_seq;
    b->age = 1u;
    {
        for (i = 0u; i < w->buffer_count; i++) {
            if (i != bi && w->buffers[i].age > 0u &&
                w->buffers[i].age < 0xFFFFFFFFu)
                w->buffers[i].age++;
        }
    }
    w->ipc_fence = 0u;
    if (mt_wait_free_buffer(w, 1000u) != MCL_OK)
        return METEORIT_ERR_TIMEOUT;
    return 0;
}

static int mt_ipc_present_damage(MeteoritWindow *w, unsigned frame,
                                   int dx, int dy, unsigned dw, unsigned dh)
{
    int32_t dmg[1][4];
    if (dw != 0u && dh != 0u) {
        dmg[0][0] = dx;
        dmg[0][1] = dy;
        dmg[0][2] = (int32_t)dw;
        dmg[0][3] = (int32_t)dh;
        return mt_ipc_present_damage_list(w, frame, dmg, 1u);
    }
    return mt_ipc_present_damage_list(w, frame, 0, 0u);
}

static int mt_fence_poll(void *ctx)
{
    MeteoritWindow *w = (MeteoritWindow *)ctx;
    uint32_t args[6], rep[6];
    uint32_t perf_t0;
    int st;
    if (!w || !w->display)
        return MCL_ERR_BUS;
    args[0] = w->ipc_surface;
    args[1] = w->ipc_fence;
    args[2] = 0u; args[3] = 0u; args[4] = 0u; args[5] = 0u;
    perf_t0 = delta_perf_now_us();
    st = mt_ipc_call(w->display, MCL_OP_FENCE_WAIT, args, rep);
    delta_perf_record(METEORIT_PERF_FENCE_WAIT,
                      delta_perf_now_us() - perf_t0, 0);
    return st;
}

static void mt_fence_sleep(void *ctx, unsigned ms)
{
    (void)ctx;
    /* Ожидание события/таймера без busy-sleep. */
    (void)delta_ipc_wait(0u, ms ? ms : 1u);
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

/* L1.4: per-buffer release fence. Индекс — слот клиентского буфера
 * (0..buffer_count-1), а не server_index. */
typedef struct mt_buf_fence_ctx {
    MeteoritWindow *window;
    uint32_t fence;
} mt_buf_fence_ctx_t;

static int mt_buf_fence_poll(void *ctx)
{
    mt_buf_fence_ctx_t *c = (mt_buf_fence_ctx_t *)ctx;
    uint32_t args[6], rep[6];
    if (!c || !c->window || !c->window->display || c->fence == 0u)
        return MCL_ERR_BUS;
    args[0] = c->window->ipc_surface;
    args[1] = c->fence;
    args[2] = 0u; args[3] = 0u; args[4] = 0u; args[5] = 0u;
    return mt_ipc_call(c->window->display, MCL_OP_FENCE_WAIT, args, rep);
}

uint32_t meteorit_window_buffer_fence(MeteoritWindow *window, unsigned index)
{
    if (!window || index >= window->buffer_count)
        return 0u;
    return window->buffers[index].release_fence;
}

int meteorit_window_wait_buffer_fence(MeteoritWindow *window, unsigned index,
                                      unsigned timeout_ms)
{
    uint32_t start;
    mt_buf_fence_ctx_t ctx;
    int st;
    if (!window || index >= window->buffer_count)
        return METEORIT_ERR_INVALID;
    if (!timeout_ms)
        timeout_ms = 1000u;
    start = delta_uptime_ms();
    while (window->buffers[index].release_fence == 0u) {
        if (window->buffers[index].pending) {
            if (window->display && mt_pump_raw_event(window->display)) {
                if (window->buffers[index].release_fence != 0u)
                    break;
                continue;
            }
            {
                uint32_t elapsed = (uint32_t)(delta_uptime_ms() - start);
                if (elapsed >= timeout_ms)
                    return METEORIT_ERR_TIMEOUT;
                (void)delta_ipc_wait(0u, timeout_ms - elapsed);
            }
            continue;
        }
        return 0;
    }
    ctx.window = window;
    ctx.fence = window->buffers[index].release_fence;
    st = mcl_wait_fence(timeout_ms, 2u, mt_buf_fence_poll, mt_fence_sleep, &ctx);
    if (st == MCL_ERR_TIMEOUT)
        return METEORIT_ERR_TIMEOUT;
    if (st == MCL_ERR_DENIED)
        return METEORIT_ERR_DENIED;
    if (st == MCL_ERR_SERVER)
        return -1;
    return st;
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
            (void)dmem_manager_init_service(&d->dmem);
            if (mt_ipc_call_timeout(d, MCL_OP_PING, args, rep, 200u) == MCL_OK &&
                rep[0] == MCL_IPC_MAGIC && mt_ipc_refresh_info(d) == 0 &&
                d->info.width > 0 && d->info.height > 0) {
                /* 10.1.1: kernel ABI info (SYS_METEORIT_ABI). */
                d->abi_version = 0;
                {
                    meteorit_abi_call_t ac;
                    mt_zero(&ac, (unsigned)sizeof(ac));
                    ac.version = METEORIT_ABI_VERSION;
                    ac.size = (uint32_t)sizeof(ac);
                    ac.op = METEORIT_ABI_OP_INFO;
                    if (delta_meteorit_abi(&ac) == 0 &&
                        ac.status == METEORIT_STATUS_OK)
                        d->abi_version = ac.abi_version;
                }
                /* 10.1.1: согласование wire v2; старый сервер/ошибка не
                 * ломают запуск — остаёмся на legacy v[6]. */
                d->wire_version = MCL_IPC_VERSION;
                {
                    meteorit_abi_info_t abi;
                    if (meteorit_display_abi_info(d, &abi) == 0 &&
                        abi.wire_version >= MCL_WIRE_VERSION)
                        d->wire_version = abi.wire_version;
                }
                d->refresh_hz = delta_get_refresh_hz();
                if (!d->refresh_hz)
                    d->refresh_hz = 60u;
                d->next = g_displays;
                g_displays = d;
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
    MeteoritDisplay **pp;
    if (!display)
        return;
    pp = &g_displays;
    while (*pp) {
        if (*pp == display) {
            *pp = display->next;
            break;
        }
        pp = &(*pp)->next;
    }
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

int meteorit_display_abi_info(MeteoritDisplay *display,
                              meteorit_abi_info_t *out)
{
    meteorit_wire_msg_t req, resp;
    uint8_t buf[256];
    uint32_t seq, start;
    unsigned len;
    int n, wp;

    if (!display || !out || !display->ipc || display->ipc_pid <= 0)
        return METEORIT_ERR_INVALID;
    seq = display->next_seq++;
    if (!seq)
        seq = display->next_seq++;
    if (mcl_v2_make_request(&req, MCL_OP_ABI_INFO, delta_getpid(), seq,
                            display->ipc_generation) != 0)
        return METEORIT_ERR_INVALID;
    len = mcl_v2_encode(&req, buf, (unsigned)sizeof(buf));
    if (!len || delta_ipc_send(display->ipc_pid, MCL_IPC_REQ_TYPE, buf, len) != 0)
        return METEORIT_ERR_BUS;
    start = delta_uptime_ms();
    while ((uint32_t)(delta_uptime_ms() - start) < 200u) {
        uint32_t elapsed = (uint32_t)(delta_uptime_ms() - start);
        uint32_t remain = 200u - elapsed;
        wp = delta_ipc_wait(MCL_IPC_RESP_TYPE, remain ? remain : 1u);
        if (wp <= 0)
            break;
        n = delta_ipc_recv(MCL_IPC_RESP_TYPE, buf, (unsigned)sizeof(buf));
        if (n <= 0)
            continue;
        if (!mcl_v2_decode(buf, (unsigned)n, &resp))
            continue;
        if (resp.kind != METEORIT_WIRE_KIND_RESP || resp.seq != seq ||
            resp.op != MCL_OP_ABI_INFO)
            continue;
        if (resp.status != 0)
            return METEORIT_ERR_SERVER;
        {
            const meteorit_wire_attr_t *a;
            a = meteorit_wire_attr_find(&resp, METEORIT_ATTR_ABI_VERSION);
            if (!a) return METEORIT_ERR_INVALID;
            out->abi_version = a->value;
            a = meteorit_wire_attr_find(&resp, METEORIT_ATTR_WIRE_VERSION);
            if (!a) return METEORIT_ERR_INVALID;
            out->wire_version = a->value;
            a = meteorit_wire_attr_find(&resp, METEORIT_ATTR_BACKEND_VERSION);
            if (!a) return METEORIT_ERR_INVALID;
            out->backend_version = a->value;
            a = meteorit_wire_attr_find(&resp, METEORIT_ATTR_FEATURES);
            if (!a) return METEORIT_ERR_INVALID;
            out->features = a->value;
        }
        out->size = (uint32_t)sizeof(*out);
        out->min_abi_version = METEORIT_ABI_MIN_VERSION;
        return 0;
    }
    return METEORIT_ERR_TIMEOUT;
}

uint32_t meteorit_display_wire_version(MeteoritDisplay *display)
{
    return display ? display->wire_version : 0u;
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

int meteorit_get_compositor_stats(MeteoritDisplay *display,
                                  MeteoritCompositorStats *out)
{
    uint32_t args[6], rep[6];
    if (!display || !display->ipc || !out)
        return -1;
    args[0] = 0u; args[1] = 0u; args[2] = 0u;
    args[3] = 0u; args[4] = 0u; args[5] = 0u;
    if (mt_ipc_call(display, MCL_OP_GET_STATS, args, rep) != MCL_OK)
        return -1;
    out->composed_frames = rep[0];
    out->composed_rects = rep[1];
    out->last_compose_rects = rep[2];
    out->last_compose_area = rep[3];
    out->full_frame_fallbacks = rep[4];
    out->dropped_commits = rep[5];
    out->frames_presented = 0u;
    out->frames_dropped = 0u;
    out->commits = 0u;
    out->damage_rects = 0u;
    out->damage_area_px = 0u;
    out->pixels_cleared = 0u;
    out->pixels_blended = 0u;
    out->pixels_copied = 0u;
    out->bytes_copied_front_back = 0u;
    out->ipc_messages = 0u;
    out->ipc_roundtrips = 0u;
    out->flip_latency_us = 0u;
    out->fps_x100 = 0u;
    out->frame_time_p95_us = 0u;
    args[0] = 0u;
    if (mt_ipc_call(display, MCL_OP_GET_STATS_EXT, args, rep) == MCL_OK) {
        out->frames_presented = rep[0];
        out->frames_dropped = rep[1];
        out->commits = rep[2];
        out->damage_rects = rep[3];
        out->damage_area_px = rep[4];
        out->pixels_cleared = rep[5];
    }
    args[0] = 1u;
    if (mt_ipc_call(display, MCL_OP_GET_STATS_EXT, args, rep) == MCL_OK) {
        out->pixels_blended = rep[0];
        out->pixels_copied = rep[1];
        out->bytes_copied_front_back = rep[2];
        out->ipc_messages = rep[3];
        out->ipc_roundtrips = rep[4];
        out->flip_latency_us = rep[5];
    }
    args[0] = 2u;
    if (mt_ipc_call(display, MCL_OP_GET_STATS_EXT, args, rep) == MCL_OK) {
        out->fps_x100 = rep[0];
        out->frame_time_p95_us = rep[1];
    }
    return 0;
}

int meteorit_window_create(MeteoritDisplay *display,
                           const MeteoritWindowDesc *desc,
                           MeteoritWindow **out)
{
    if (!display || !display->ipc || !desc || !out)
        return METEORIT_ERR_INVALID;
    *out = 0;
    return mt_ipc_create_window(display, desc, out);
}

void meteorit_window_destroy(MeteoritWindow *window)
{
    unsigned i;
    if (!window)
        return;
    mt_window_unlink(window);
    if (window->display && window->display->ipc && window->ipc_surface) {
        uint32_t args[6] = {window->ipc_surface, 0, 0, 0, 0, 0};
        uint32_t rep[6];
        (void)mt_ipc_call(window->display, MCL_OP_DESTROY_SURFACE,
                          args, rep);
    }
    for (i = 0u; i < window->buffer_count; i++)
        mt_free_buffer(&window->buffers[i]);
    delta_free(window);
}

static int mt_surface_attach_buffers(MeteoritWindow *w,
                                     mt_window_buffer_t *bufs,
                                     unsigned *count_io,
                                     uint32_t size, uint32_t pitch,
                                     int allow_fallback)
{
    uint32_t args[6], rep[6];
    int st;
    unsigned i, n = *count_io;
    for (i = 0u; i < n; i++) {
        args[0] = w->ipc_surface;
        args[1] = bufs[i].mem_id ? bufs[i].mem_id : bufs[i].shm_id;
        args[2] = size;
        args[3] = pitch;
        args[4] = 0u;
        args[5] = 0u;
        st = mt_ipc_call(w->display, MCL_OP_ATTACH_MEM, args, rep);
        if (st != MCL_OK) {
            if (allow_fallback && i >= 2u && st == MCL_ERR_SERVER) {
                unsigned k;
                for (k = i; k < n; k++)
                    mt_free_buffer(&bufs[k]);
                *count_io = i;
                return MCL_OK;
            }
            *count_io = i;
            return st;
        }
        bufs[i].server_index = rep[0];
        bufs[i].pending = 0;
        bufs[i].pending_seq = 0u;
        bufs[i].acquire_fence = 0u;
        bufs[i].release_fence = 0u;
        bufs[i].age = 0u;
    }
    *count_io = n;
    return MCL_OK;
}

static int mt_surface_restore_geometry(MeteoritWindow *w)
{
    uint32_t args[6], rep[6];
    unsigned i;
    if (!w || !w->display || !w->display->ipc)
        return -1;
    args[0] = w->ipc_surface;
    args[1] = (uint32_t)w->width;
    args[2] = (uint32_t)w->height;
    args[3] = 0u; args[4] = 0u; args[5] = 0u;
    if (mt_ipc_call(w->display, MCL_OP_RESIZE, args, rep) != MCL_OK)
        return -1;
    for (i = 0u; i < w->buffer_count; i++) {
        args[0] = w->ipc_surface;
        args[1] = w->buffers[i].mem_id ? w->buffers[i].mem_id :
                  w->buffers[i].shm_id;
        args[2] = w->ipc_size;
        args[3] = w->ipc_pitch;
        args[4] = 0u; args[5] = 0u;
        if (mt_ipc_call(w->display, MCL_OP_ATTACH_MEM, args, rep) != MCL_OK)
            return -1;
        w->buffers[i].server_index = rep[0];
        w->buffers[i].pending = 0;
        w->buffers[i].pending_seq = 0u;
        w->buffers[i].acquire_fence = 0u;
        w->buffers[i].release_fence = 0u;
        w->buffers[i].age = 0u;
    }
    args[0] = w->ipc_surface;
    args[1] = (uint32_t)w->x;
    args[2] = (uint32_t)w->y;
    args[3] = 0u; args[4] = 0u; args[5] = 0u;
    (void)mt_ipc_call(w->display, MCL_OP_MOVE, args, rep);
    w->back_buffer = 0u;
    w->ipc_fence = 0u;
    return 0;
}

int meteorit_window_set_rect(MeteoritWindow *window, int x, int y,
                             unsigned width, unsigned height)
{
    uint32_t args[6], rep[6];
    int st, resized = 0;
    mt_window_buffer_t nb[MT_MAX_BUFFERS];
    uint32_t npitch = 0u, nsize = 0u;
    unsigned i, ncount = MT_MAX_BUFFERS;
    if (!window || !window->display || !window->display->ipc ||
        width == 0u || height == 0u)
        return -1;
    if (width == window->width && height == window->height) {
        args[0] = window->ipc_surface;
        args[1] = (uint32_t)x;
        args[2] = (uint32_t)y;
        args[3] = 0u; args[4] = 0u; args[5] = 0u;
        st = mt_ipc_call(window->display, MCL_OP_MOVE, args, rep);
        if (st != MCL_OK)
            return -1;
        window->x = x;
        window->y = y;
        return 0;
    }
    if (mt_alloc_buffers(nb, width, height, &npitch, &nsize, &ncount,
                         &window->display->dmem) != 0)
        return METEORIT_ERR_NO_RES;
    for (i = 0u; i < ncount; i++) {
        if (nb[i].pixels && nb[i].size)
            mt_zero(nb[i].pixels, nb[i].size);
    }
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
        resized = (st == MCL_OK);
    }
    if (st == MCL_OK)
        st = mt_surface_attach_buffers(window, nb, &ncount, nsize, npitch, 1);
    if (st != MCL_OK) {
        if (ncount < MT_MAX_BUFFERS)
            mt_free_buffers(&nb[ncount], MT_MAX_BUFFERS - ncount);
        if (resized) {
            (void)mt_surface_restore_geometry(window);
        } else {
            args[0] = window->ipc_surface;
            args[1] = (uint32_t)window->x;
            args[2] = (uint32_t)window->y;
            args[3] = 0u; args[4] = 0u; args[5] = 0u;
            (void)mt_ipc_call(window->display, MCL_OP_MOVE, args, rep);
        }
        return -1;
    }
    mt_free_buffers(window->buffers, window->buffer_count);
    for (i = 0u; i < MT_MAX_BUFFERS; i++) {
        if (i < ncount)
            window->buffers[i] = nb[i];
        else
            mt_zero(&window->buffers[i], (unsigned)sizeof(window->buffers[i]));
    }
    window->buffer_count = ncount;
    window->back_buffer = 0u;
    window->ipc_pitch = npitch;
    window->ipc_size = nsize;
    window->ipc_fence = 0u;
    window->x = x;
    window->y = y;
    window->width = width;
    window->height = height;
    mt_update_surface(window);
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

static int mt_encode_short(uint32_t args[6], const char *s)
{
    unsigned len = 0u, k;
    while (s && s[len] && len < 20u) len++;
    for (k = 0u; k < len; k++)
        args[1u + k / 4u] |= (uint32_t)(unsigned char)s[k] << ((k % 4u) * 8u);
    return 0;
}

int meteorit_window_set_icon(MeteoritWindow *window, const char *icon)
{
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t rep[6] = {0, 0, 0, 0, 0, 0};
    if (!window) return -1;
    mt_copy(window->icon, sizeof(window->icon), icon);
    if (!window->display || !window->display->ipc || !window->ipc_surface)
        return 0;
    args[0] = window->ipc_surface;
    (void)mt_encode_short(args, icon);
    if (mt_ipc_call(window->display, MCL_OP_SET_ICON, args, rep) != MCL_OK)
        return -1;
    return 0;
}

int meteorit_window_set_buttons(MeteoritWindow *window, unsigned buttons)
{
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t rep[6] = {0, 0, 0, 0, 0, 0};
    if (!window) return -1;
    window->buttons = buttons & METEORIT_WINDOW_BUTTON_ALL;
    if (window->ipc_flags & 0x0008u) {
        window->buttons &= ~METEORIT_WINDOW_BUTTON_MAX;
        window->buttons |= METEORIT_WINDOW_BUTTON_MIN |
                           METEORIT_WINDOW_BUTTON_CLOSE;
    }
    if (!window->display || !window->display->ipc || !window->ipc_surface)
        return 0;
    args[0] = window->ipc_surface;
    args[1] = window->buttons;
    if (mt_ipc_call(window->display, MCL_OP_SET_BUTTONS, args, rep) != MCL_OK)
        return -1;
    return 0;
}

int meteorit_window_set_cursor(MeteoritWindow *window, unsigned shape)
{
    uint32_t args[6] = {0, 0, 0, 0, 0, 0};
    uint32_t rep[6] = {0, 0, 0, 0, 0, 0};
    if (!window)
        return -1;
    if (shape > METEORIT_CURSOR_HAND)
        shape = METEORIT_CURSOR_ARROW;
    if (!window->display || !window->display->ipc || !window->ipc_surface)
        return 0;
    args[0] = window->ipc_surface;
    args[1] = shape;
    if (mt_ipc_call(window->display, MCL_OP_SET_CURSOR, args, rep) != MCL_OK)
        return -1;
    return 0;
}

MeteoritSurface *meteorit_window_surface(MeteoritWindow *window)
{
    if (!window)
        return 0;
    mt_update_surface(window);
    return &window->surface;
}

int meteorit_window_request_frame(MeteoritWindow *window)
{
    if (!window || !window->display || !window->display->ipc ||
        !window->ipc_surface)
        return -1;
    return mt_ipc_request_frame_retry(window);
}

int meteorit_window_buffer_age(MeteoritWindow *window)
{
    if (!window || window->buffer_count == 0u)
        return 0;
    return (int)window->buffers[window->back_buffer].age;
}

int meteorit_window_set_acquire_fence(MeteoritWindow *window, uint32_t fence_id)
{
    if (!window)
        return -1;
    window->ipc_acquire_fence = fence_id;
    return 0;
}

int meteorit_window_signal_fence(MeteoritWindow *window, uint32_t fence_id)
{
    uint32_t args[6], rep[6];
    if (!window || !window->display || !window->display->ipc ||
        fence_id == 0u)
        return -1;
    args[0] = fence_id;
    args[1] = 0u; args[2] = 0u; args[3] = 0u; args[4] = 0u; args[5] = 0u;
    if (mt_ipc_call(window->display, MCL_OP_FENCE_SIGNAL, args, rep) != MCL_OK)
        return -1;
    return 0;
}

int meteorit_window_present(MeteoritWindow *window, unsigned frame)
{
    uint32_t perf_t0;
    int st;
    if (!window || !window->display || !window->display->ipc)
        return -1;
    mt_perf_flush_draw();
    perf_t0 = delta_perf_now_us();
    st = mt_ipc_present_damage(window, frame, 0, 0, 0, 0);
    delta_perf_record(METEORIT_PERF_CLIENT_PRESENT,
                      delta_perf_now_us() - perf_t0, 0);
    return st;
}

int meteorit_window_present_rect(MeteoritWindow *window, unsigned frame,
                                 int x, int y, unsigned width, unsigned height)
{
    uint32_t perf_t0;
    int st;
    if (!window || !window->display || !window->display->ipc)
        return -1;
    mt_perf_flush_draw();
    perf_t0 = delta_perf_now_us();
    if (!width || !height)
        st = mt_ipc_present_damage(window, frame, 0, 0, 0, 0);
    else
        st = mt_ipc_present_damage(window, frame, x, y, width, height);
    delta_perf_record(METEORIT_PERF_CLIENT_PRESENT,
                      delta_perf_now_us() - perf_t0, 0);
    return st;
}

int meteorit_window_present_damage(MeteoritWindow *window, unsigned frame,
                                   const MeteoritRect *rects, unsigned count)
{
    uint32_t perf_t0;
    int32_t dmg[METEORIT_MAX_DAMAGE][4];
    unsigned i, n = 0u;
    int st;

    if (!window || !window->display || !window->display->ipc)
        return -1;
    if (count > METEORIT_MAX_DAMAGE)
        return -1;
    for (i = 0u; i < count; i++) {
        if (!rects || rects[i].width == 0u || rects[i].height == 0u)
            continue;
        dmg[n][0] = rects[i].x;
        dmg[n][1] = rects[i].y;
        dmg[n][2] = (int32_t)rects[i].width;
        dmg[n][3] = (int32_t)rects[i].height;
        n++;
    }
    mt_perf_flush_draw();
    perf_t0 = delta_perf_now_us();
    if (n)
        st = mt_ipc_present_damage_list(window, frame,
                                        (const int32_t (*)[4])dmg, n);
    else
        st = mt_ipc_present_damage(window, frame, 0, 0, 0, 0);
    delta_perf_record(METEORIT_PERF_CLIENT_PRESENT,
                      delta_perf_now_us() - perf_t0, 0);
    return st;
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
    ctx->width = (unsigned)surface->width;
    ctx->height = (unsigned)surface->height;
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
    if (!context || !context->dgl)
        return;
    mt_draw_mark((uint32_t)(context->width * context->height * 4u));
    dgl2dClear(context->dgl, argb);
}

void meteorit_fill_rect(MeteoritContext *context, int x, int y,
                        int width, int height, uint32_t argb)
{
    if (!context || !context->dgl)
        return;
    mt_draw_mark(width > 0 && height > 0 ?
                 (uint32_t)(width * height * 4) : 0u);
    dgl2dFillRect(context->dgl, x, y, width, height, argb);
}

void meteorit_gradient_rect(MeteoritContext *context, int x, int y,
                            int width, int height, uint32_t top,
                            uint32_t bottom, int vertical)
{
    if (!context || !context->dgl)
        return;
    mt_draw_mark(width > 0 && height > 0 ?
                 (uint32_t)(width * height * 4) : 0u);
    dgl2dGradientRect(context->dgl, x, y, width, height, top, bottom,
                      vertical);
}

void meteorit_line(MeteoritContext *context, int x0, int y0,
                   int x1, int y1, uint32_t argb)
{
    if (!context || !context->dgl)
        return;
    mt_draw_mark(0u);
    dgl2dLine(context->dgl, x0, y0, x1, y1, argb);
}

int meteorit_window_poll_event(MeteoritWindow *window, MeteoritEvent *event)
{
    MeteoritDisplay *d;
    if (!window || !event || !window->display)
        return 0;
    mt_zero(event, (unsigned)sizeof(*event));
    d = window->display;
    if (mt_pop_window_event(window, event))
        return 1;
    if (d->ipc) {
        unsigned free_slots = window->evq_count < MT_EVENT_QUEUE ?
            MT_EVENT_QUEUE - window->evq_count : 0u;
        if (free_slots > 16u)
            free_slots = 16u;
        if (free_slots)
            (void)mt_pump_events(d, free_slots);
    }
    return mt_pop_window_event(window, event);
}

int meteorit_display_poll_event(MeteoritDisplay *display,
                                MeteoritEvent *event)
{
    MeteoritWindow *w;
    if (!display || !event)
        return 0;
    mt_zero(event, (unsigned)sizeof(*event));
    if (mt_pop_display_event(display, event))
        return 1;
    if (display->ipc) {
        unsigned free_slots = display->evq_count < MT_EVENT_QUEUE ?
            MT_EVENT_QUEUE - display->evq_count : 0u;
        if (free_slots > 16u)
            free_slots = 16u;
        if (free_slots)
            (void)mt_pump_events(display, free_slots);
    }
    for (w = display->windows; w; w = w->next) {
        if (mt_pop_window_event(w, event))
            return 1;
    }
    return mt_pop_display_event(display, event);
}

int meteorit_window_wait_frame(MeteoritWindow *window, unsigned timeout_ms,
                               MeteoritEvent *out)
{
    uint32_t start;
    MeteoritEvent ev;
    if (!window || !window->display)
        return METEORIT_ERR_INVALID;
    start = delta_uptime_ms();
    if (!timeout_ms)
        timeout_ms = 1000u;
    for (;;) {
        if (meteorit_window_poll_event(window, &ev)) {
            if (ev.type == METEORIT_EVENT_FRAME_DONE) {
                if (out)
                    *out = ev;
                return 0;
            }
            continue;
        }
        {
            uint32_t elapsed = (uint32_t)(delta_uptime_ms() - start);
            if (elapsed >= timeout_ms)
                return METEORIT_ERR_TIMEOUT;
            /* 9.6.3: ждём FRAME_DONE/событие по mailbox, а не sleep-поллинг. */
            (void)delta_ipc_wait(0u, timeout_ms - elapsed);
        }
    }
}

int meteorit_poll_event(MeteoritEvent *event)
{
    if (!event || !g_displays)
        return 0;
    return meteorit_display_poll_event(g_displays, event);
}
