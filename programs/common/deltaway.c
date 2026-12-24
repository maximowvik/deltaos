/* deltaway.c — минимальный Wayland-протокол для DeltaOS (TODO 4.2.1/4.2.2).
 * Wire-формат совместим с Wayland, кроме fd-аргумента wl_shm.create_pool:
 * он передаётся 32-битным id разделяемой памяти DeltaOS. Транспорт
 * абстрактный: wl_server_handle_bytes()/wl_client_feed_events() двигают
 * байтовые потоки, а wl_loopback_submit() связывает клиента и сервер
 * в одном процессе. */

#include "deltaway.h"

#ifdef DELTAWAY_HOST_TEST
#include <string.h>
#else
#include <string.h>
#endif

static void *wl_memcpy(void *d, const void *s, uint32_t n)
{
    uint8_t *dp = (uint8_t *)d;
    const uint8_t *sp = (const uint8_t *)s;
    while (n--)
        *dp++ = *sp++;
    return d;
}

static void *wl_memset(void *d, int c, uint32_t n)
{
    uint8_t *p = (uint8_t *)d;
    while (n--)
        *p++ = (uint8_t)c;
    return d;
}

static uint32_t wl_strlen(const char *s)
{
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int wl_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static void copy_str(char *dst, uint32_t cap, const char *src)
{
    uint32_t i = 0;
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

/* --- Wire codec -------------------------------------------------------- */

void wl_writer_init(wl_writer_t *w, uint8_t *buf, uint32_t cap)
{
    if (!w)
        return;
    w->buf = buf;
    w->cap = cap;
    w->pos = 0;
    w->error = 0;
}

uint32_t wl_writer_len(const wl_writer_t *w)
{
    return w ? w->pos : 0;
}

int wl_writer_ok(const wl_writer_t *w)
{
    return w && !w->error;
}

static int wl_reserve(wl_writer_t *w, uint32_t n)
{
    if (!w || w->error || !w->buf)
        return -1;
    if (n > w->cap || w->pos > w->cap - n) {
        w->error = 1;
        return -1;
    }
    return 0;
}

static int wl_write_raw(wl_writer_t *w, const void *data, uint32_t len)
{
    if (wl_reserve(w, len) != 0)
        return -1;
    if (len)
        wl_memcpy(w->buf + w->pos, data, len);
    w->pos += len;
    return 0;
}

static int wl_write_u16(wl_writer_t *w, uint16_t v)
{
    uint8_t b[2];
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    return wl_write_raw(w, b, 2);
}

int wl_put_u32(wl_writer_t *w, uint32_t v)
{
    uint8_t b[4];
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
    return wl_write_raw(w, b, 4);
}

int wl_put_i32(wl_writer_t *w, int32_t v)
{
    return wl_put_u32(w, (uint32_t)v);
}

int wl_put_fixed(wl_writer_t *w, int32_t fixed)
{
    return wl_put_u32(w, (uint32_t)fixed);
}

int wl_put_fd(wl_writer_t *w, int32_t handle)
{
    return wl_put_u32(w, (uint32_t)handle);
}

static uint32_t wl_align4(uint32_t n)
{
    return (n + 3u) & ~3u;
}

int wl_put_string(wl_writer_t *w, const char *s)
{
    uint32_t len = 0;
    uint32_t pad;
    if (!s) {
        return wl_put_u32(w, 0);
    }
    len = wl_strlen(s) + 1u;
    if (wl_put_u32(w, len) != 0)
        return -1;
    if (wl_write_raw(w, s, len) != 0)
        return -1;
    pad = wl_align4(len) - len;
    while (pad--) {
        uint8_t z = 0;
        if (wl_write_raw(w, &z, 1) != 0)
            return -1;
    }
    return 0;
}

int wl_put_array(wl_writer_t *w, const void *data, uint32_t len)
{
    uint32_t pad;
    if (len && !data)
        return -1;
    if (wl_put_u32(w, len) != 0)
        return -1;
    if (len && wl_write_raw(w, data, len) != 0)
        return -1;
    pad = wl_align4(len) - len;
    while (pad--) {
        uint8_t z = 0;
        if (wl_write_raw(w, &z, 1) != 0)
            return -1;
    }
    return 0;
}

int wl_msg_begin(wl_writer_t *w, uint32_t object, uint16_t opcode,
                 uint32_t *start_out)
{
    uint32_t start;
    if (!w || w->error)
        return -1;
    if (w->pos & 3u) {
        w->error = 1;
        return -1;
    }
    start = w->pos;
    if (wl_put_u32(w, object) != 0 || wl_write_u16(w, opcode) != 0 ||
        wl_write_u16(w, 0) != 0)
        return -1;
    if (start_out)
        *start_out = start;
    return 0;
}

int wl_msg_end(wl_writer_t *w, uint32_t start)
{
    uint32_t size;
    if (!w || w->error || !w->buf || start > w->pos)
        return -1;
    size = w->pos - start;
    if (size < 8u || size > 65535u || (size & 3u)) {
        w->error = 1;
        return -1;
    }
    w->buf[start + 6] = (uint8_t)(size & 0xFFu);
    w->buf[start + 7] = (uint8_t)((size >> 8) & 0xFFu);
    return 0;
}

void wl_reader_init(wl_reader_t *r, const uint8_t *buf, uint32_t len)
{
    if (!r)
        return;
    r->buf = buf;
    r->len = len;
    r->pos = 0;
    r->error = 0;
}

uint32_t wl_reader_remaining(const wl_reader_t *r)
{
    if (!r || r->error || r->pos > r->len)
        return 0;
    return r->len - r->pos;
}

int wl_reader_ok(const wl_reader_t *r)
{
    return r && !r->error;
}

int wl_get_u32(wl_reader_t *r, uint32_t *v)
{
    const uint8_t *p;
    if (!r || r->error || !v || r->pos > r->len || r->len - r->pos < 4u) {
        if (r)
            r->error = 1;
        return -1;
    }
    p = r->buf + r->pos;
    *v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    r->pos += 4u;
    return 0;
}

int wl_get_i32(wl_reader_t *r, int32_t *v)
{
    uint32_t u;
    if (wl_get_u32(r, &u) != 0)
        return -1;
    if (v)
        *v = (int32_t)u;
    return 0;
}

int wl_get_fixed(wl_reader_t *r, int32_t *fixed)
{
    return wl_get_i32(r, fixed);
}

int wl_get_fd(wl_reader_t *r, int32_t *handle)
{
    return wl_get_i32(r, handle);
}

int wl_get_string(wl_reader_t *r, char *out, uint32_t cap)
{
    uint32_t len, padded, i;
    if (wl_get_u32(r, &len) != 0)
        return -1;
    if (len == 0) {
        if (out && cap)
            out[0] = '\0';
        return 0;
    }
    padded = wl_align4(len);
    if (padded < len || r->pos > r->len || r->len - r->pos < padded) {
        r->error = 1;
        return -1;
    }
    if (out && cap) {
        uint32_t n = len < cap - 1u ? len : cap - 1u;
        for (i = 0; i < n; i++)
            out[i] = (char)r->buf[r->pos + i];
        out[n] = '\0';
        if (n > 0 && out[n - 1] == '\0' && len <= cap)
            out[n - 1] = '\0';
    }
    r->pos += padded;
    return 0;
}

int wl_get_array(wl_reader_t *r, const uint8_t **data, uint32_t *len)
{
    uint32_t n, padded;
    if (wl_get_u32(r, &n) != 0)
        return -1;
    padded = wl_align4(n);
    if (padded < n || r->pos > r->len || r->len - r->pos < padded) {
        r->error = 1;
        return -1;
    }
    if (data)
        *data = n ? r->buf + r->pos : (const uint8_t *)0;
    if (len)
        *len = n;
    r->pos += padded;
    return 0;
}

int wl_decode_message(const uint8_t *data, uint32_t len, wl_msg_t *msg,
                      uint32_t *consumed)
{
    uint32_t object;
    uint16_t opcode, size;
    if (!data || !msg || len < 8u)
        return -1;
    object = (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
             ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
    opcode = (uint16_t)((uint16_t)data[4] | ((uint16_t)data[5] << 8));
    size = (uint16_t)((uint16_t)data[6] | ((uint16_t)data[7] << 8));
    if (size < 8u || (size & 3u) || size > len || size > WL_WIRE_MAX_MESSAGE)
        return -1;
    msg->object = object;
    msg->opcode = opcode;
    msg->size = size;
    msg->payload = data + 8u;
    msg->payload_len = (uint32_t)size - 8u;
    if (consumed)
        *consumed = size;
    return 0;
}

void wl_msg_reader(const wl_msg_t *msg, wl_reader_t *r)
{
    if (!msg || !r)
        return;
    wl_reader_init(r, msg->payload, msg->payload_len);
}

/* --- Server core ------------------------------------------------------- */

static const struct wl_global_def {
    uint32_t name;
    const char *iface;
    uint32_t version;
} g_wl_globals[] = {
    { WL_GLOBAL_COMPOSITOR, "wl_compositor", WL_COMPOSITOR_VERSION },
    { WL_GLOBAL_SHM, "wl_shm", WL_SHM_VERSION },
    { WL_GLOBAL_SEAT, "wl_seat", WL_SEAT_VERSION },
    { WL_GLOBAL_XDG_WM_BASE, "xdg_wm_base", WL_XDG_WM_BASE_VERSION },
    { WL_GLOBAL_DRM, "wl_drm", WL_DRM_VERSION },
    { WL_GLOBAL_DECORATION, "zxdg_decoration_manager_v1", WL_DECORATION_VERSION },
    { WL_GLOBAL_GTK_SHELL, "gtk_shell1", WL_GTK_SHELL_VERSION },
};
#define WL_GLOBAL_COUNT (sizeof(g_wl_globals) / sizeof(g_wl_globals[0]))

static void surface_unmap(wl_server_t *s, wl_surface_res_t *surf);
static void surface_release_res(wl_server_t *s, wl_surface_res_t *surf);
static void pointer_clear_focus(wl_server_t *s);
static void keyboard_clear_focus(wl_server_t *s);

static void server_clear_state(wl_server_t *s)
{
    wl_server_ops_t ops = s->ops;
    uint32_t i;

    wl_memset(s, 0, (uint32_t)sizeof(*s));
    s->ops = ops;
    s->next_serial = 1u;
    s->frame_time = 1u;
    s->z_counter = 0u;
    s->next_pos_x = 48;
    s->next_pos_y = 48;
    s->kb_focus_client = -1;
    s->ptr_focus_client = -1;
    for (i = 0; i < WL_MAX_SURFACES; i++)
        s->surfaces[i].xdg_surface_idx = -1;
    for (i = 0; i < WL_MAX_XDG_SURFACES; i++)
        s->xdg_surfaces[i].toplevel_idx = -1;
    for (i = 0; i < WL_MAX_TOPLEVELS; i++) {
        s->toplevels[i].decoration_idx = -1;
        s->toplevels[i].gtk_surface_idx = -1;
        s->toplevels[i].decoration_mode = WL_DECORATION_MODE_SERVER_SIDE;
    }
}

void wl_server_init(wl_server_t *s, const wl_server_ops_t *ops)
{
    if (!s)
        return;
    wl_memset(s, 0, (uint32_t)sizeof(*s));
    if (ops)
        s->ops = *ops;
    server_clear_state(s);
}

void wl_server_reset(wl_server_t *s)
{
    if (!s)
        return;
    server_clear_state(s);
}

static wl_object_t *obj_find(wl_client_slot_t *cl, uint32_t id)
{
    uint32_t i;
    if (!cl || id == 0)
        return 0;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        if (cl->objects[i].used && cl->objects[i].id == id)
            return &cl->objects[i];
    }
    return 0;
}

static wl_object_t *obj_add(wl_client_slot_t *cl, uint32_t id, uint8_t type,
                            void *res)
{
    uint32_t i;
    wl_object_t *free_slot = 0;
    if (!cl || id < 2u)
        return 0;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        if (cl->objects[i].used) {
            if (cl->objects[i].id == id)
                return 0;
        } else if (!free_slot) {
            free_slot = &cl->objects[i];
        }
    }
    if (!free_slot)
        return 0;
    free_slot->id = id;
    free_slot->type = type;
    free_slot->used = 1;
    free_slot->res = res;
    return free_slot;
}

static int obj_remove(wl_client_slot_t *cl, uint32_t id)
{
    wl_object_t *o = obj_find(cl, id);
    if (!o)
        return -1;
    o->used = 0;
    o->res = 0;
    return 0;
}

int wl_server_add_client(wl_server_t *s)
{
    uint32_t i;
    if (!s)
        return -1;
    for (i = 0; i < WL_MAX_CLIENTS; i++) {
        if (!s->clients[i].used) {
            wl_client_slot_t *cl = &s->clients[i];
            wl_memset(cl, 0, (uint32_t)sizeof(*cl));
            cl->used = 1;
            cl->next_serial = 1u;
            /* wl_display is always object 1 on each client connection. */
            cl->objects[0].id = WL_DISPLAY_ID;
            cl->objects[0].type = WL_OBJ_DISPLAY;
            cl->objects[0].used = 1;
            cl->objects[0].res = 0;
            return (int)i;
        }
    }
    return -1;
}

void wl_server_remove_client(wl_server_t *s, int slot)
{
    uint32_t i;
    if (!s || slot < 0 || slot >= WL_MAX_CLIENTS ||
        !s->clients[slot].used)
        return;
    for (i = 0; i < WL_MAX_SURFACES; i++) {
        wl_surface_res_t *surf = &s->surfaces[i];
        if (surf->used && surf->client == slot)
            surface_release_res(s, surf);
    }
    for (i = 0; i < WL_MAX_BUFFERS; i++) {
        if (s->buffers[i].used && s->buffers[i].client == slot)
            s->buffers[i].used = 0;
    }
    for (i = 0; i < WL_MAX_POOLS; i++) {
        if (s->pools[i].used && s->pools[i].client == slot)
            s->pools[i].used = 0;
    }
    for (i = 0; i < WL_MAX_XDG_SURFACES; i++) {
        if (s->xdg_surfaces[i].used &&
            s->xdg_surfaces[i].client == slot) {
            s->xdg_surfaces[i].used = 0;
            s->xdg_surfaces[i].toplevel_idx = -1;
        }
    }
    for (i = 0; i < WL_MAX_TOPLEVELS; i++) {
        if (s->toplevels[i].used && s->toplevels[i].client == slot) {
            s->toplevels[i].used = 0;
            s->toplevels[i].decoration_idx = -1;
            s->toplevels[i].gtk_surface_idx = -1;
        }
    }
    for (i = 0; i < WL_MAX_DECORATIONS; i++) {
        if (s->decorations[i].used && s->decorations[i].client == slot)
            s->decorations[i].used = 0;
    }
    for (i = 0; i < WL_MAX_GTK_SURFACES; i++) {
        if (s->gtk_surfaces[i].used && s->gtk_surfaces[i].client == slot)
            s->gtk_surfaces[i].used = 0;
    }
    if (s->kb_focus_client == slot)
        s->kb_focus_client = -1;
    if (s->ptr_focus_client == slot)
        s->ptr_focus_client = -1;
    wl_memset(&s->clients[slot], 0, (uint32_t)sizeof(s->clients[slot]));
}

static int ev_begin(wl_server_t *s, int slot, wl_writer_t *w, uint32_t obj,
                    uint16_t opcode, uint32_t *start)
{
    wl_client_slot_t *cl;
    if (slot < 0 || slot >= WL_MAX_CLIENTS)
        return -1;
    cl = &s->clients[slot];
    if (!cl->used || cl->events_len >= WL_EVENT_BUF_SIZE)
        return -1;
    wl_writer_init(w, cl->events + cl->events_len,
                   WL_EVENT_BUF_SIZE - cl->events_len);
    if (wl_msg_begin(w, obj, opcode, start) != 0) {
        cl->events_overflow = 1;
        return -1;
    }
    return 0;
}

static void ev_commit(wl_server_t *s, int slot, wl_writer_t *w, uint32_t start)
{
    wl_client_slot_t *cl = &s->clients[slot];
    if (wl_msg_end(w, start) != 0 || !wl_writer_ok(w)) {
        cl->events_overflow = 1;
        return;
    }
    cl->events_len += wl_writer_len(w);
}

static void server_error(wl_server_t *s, int slot, uint32_t object,
                         uint32_t code, const char *message)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, WL_DISPLAY_ID, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, object);
    (void)wl_put_u32(&w, code);
    (void)wl_put_string(&w, message ? message : "protocol error");
    ev_commit(s, slot, &w, start);
}

uint32_t wl_server_take_events(wl_server_t *s, int slot, uint8_t *out,
                               uint32_t cap)
{
    wl_client_slot_t *cl;
    uint32_t n, i;
    if (!s || !out || slot < 0 || slot >= WL_MAX_CLIENTS)
        return 0;
    cl = &s->clients[slot];
    if (!cl->used || cl->events_len == 0)
        return 0;
    n = cl->events_len < cap ? cl->events_len : cap;
    for (i = 0; i < n; i++)
        out[i] = cl->events[i];
    for (i = n; i < cl->events_len; i++)
        cl->events[i - n] = cl->events[i];
    cl->events_len -= n;
    return n;
}

static int read_new_id(wl_server_t *s, int slot, wl_reader_t *r,
                       uint32_t *id_out)
{
    uint32_t id;
    if (wl_get_u32(r, &id) != 0 || id < 2u ||
        obj_find(&s->clients[slot], id)) {
        server_error(s, slot, WL_DISPLAY_ID,
                     WL_DISPLAY_ERROR_INVALID_OBJECT, "invalid new object id");
        return -1;
    }
    if (id_out)
        *id_out = id;
    return 0;
}

/* --- Protocol event helpers ------------------------------------------- */

static void send_global(wl_server_t *s, int slot, uint32_t registry_obj,
                        const struct wl_global_def *g)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, registry_obj, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, g->name);
    (void)wl_put_string(&w, g->iface);
    (void)wl_put_u32(&w, g->version);
    ev_commit(s, slot, &w, start);
}

static void send_format(wl_server_t *s, int slot, uint32_t obj, uint32_t fmt)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, fmt);
    ev_commit(s, slot, &w, start);
}

static void send_seat_info(wl_server_t *s, int slot, uint32_t obj)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, WL_SEAT_CAPABILITY_POINTER |
                         WL_SEAT_CAPABILITY_KEYBOARD);
    ev_commit(s, slot, &w, start);
    if (ev_begin(s, slot, &w, obj, 1u, &start) != 0)
        return;
    (void)wl_put_string(&w, "seat0");
    ev_commit(s, slot, &w, start);
}

static void send_drm_info(wl_server_t *s, int slot, uint32_t obj)
{
    wl_writer_t w;
    uint32_t start;
    uint32_t fmts[2];
    uint32_t i;

    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_string(&w, "drm-kms");
    ev_commit(s, slot, &w, start);
    fmts[0] = WL_SHM_FORMAT_ARGB8888;
    fmts[1] = WL_SHM_FORMAT_XRGB8888;
    for (i = 0; i < 2u; i++) {
        if (ev_begin(s, slot, &w, obj, 1u, &start) != 0)
            return;
        (void)wl_put_u32(&w, fmts[i]);
        ev_commit(s, slot, &w, start);
    }
}

static void send_drm_authenticated(wl_server_t *s, int slot, uint32_t obj)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, obj, 2u, &start) != 0)
        return;
    ev_commit(s, slot, &w, start);
}

static void send_gtk_capabilities(wl_server_t *s, int slot, uint32_t obj)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, WL_GTK_SHELL_CAPABILITY_GLOBAL_MENU);
    ev_commit(s, slot, &w, start);
}

static void send_callback_done(wl_server_t *s, int slot, uint32_t obj,
                               uint32_t data)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, data);
    ev_commit(s, slot, &w, start);
}

static void send_buffer_release(wl_server_t *s, int slot, uint32_t obj)
{
    wl_client_slot_t *cl = &s->clients[slot];
    wl_object_t *o = obj_find(cl, obj);
    wl_writer_t w;
    uint32_t start;
    if (!o || o->type != WL_OBJ_BUFFER)
        return;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    ev_commit(s, slot, &w, start);
}

static void send_xdg_surface_configure(wl_server_t *s, int slot, uint32_t obj,
                                       uint32_t serial)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, serial);
    ev_commit(s, slot, &w, start);
}

static void send_toplevel_configure(wl_server_t *s, int slot, uint32_t obj,
                                    int32_t width, int32_t height,
                                    const wl_toplevel_res_t *tl)
{
    wl_writer_t w;
    uint32_t start;
    uint32_t states[2];
    uint32_t n = 0;
    if (tl && tl->maximized)
        states[n++] = WL_XDG_TOPLEVEL_STATE_MAXIMIZED;
    if (tl && tl->fullscreen)
        states[n++] = WL_XDG_TOPLEVEL_STATE_FULLSCREEN;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_i32(&w, width);
    (void)wl_put_i32(&w, height);
    (void)wl_put_array(&w, n ? states : 0, n * 4u);
    ev_commit(s, slot, &w, start);
}

static void send_decoration_configure(wl_server_t *s, int slot, uint32_t obj,
                                      uint32_t mode)
{
    wl_writer_t w;
    uint32_t start;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, mode);
    ev_commit(s, slot, &w, start);
}

static void send_gtk_configure(wl_server_t *s, int slot, uint32_t obj,
                               int modal)
{
    wl_writer_t w;
    uint32_t start;
    uint32_t state = WL_GTK_SURFACE_STATE_MODAL;
    uint32_t serial = s->next_serial++;
    if (ev_begin(s, slot, &w, obj, 0u, &start) != 0)
        return;
    (void)wl_put_u32(&w, serial);
    (void)wl_put_array(&w, modal ? &state : 0, modal ? 4u : 0u);
    ev_commit(s, slot, &w, start);
}

/* --- Focus and surface helpers ---------------------------------------- */

static void send_keyboard_leave(wl_server_t *s, int slot, uint32_t surface_obj)
{
    wl_client_slot_t *cl = &s->clients[slot];
    uint32_t i, serial = s->next_serial++;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        wl_writer_t w;
        uint32_t st;
        if (!cl->objects[i].used ||
            cl->objects[i].type != WL_OBJ_KEYBOARD)
            continue;
        if (ev_begin(s, slot, &w, cl->objects[i].id, 2u, &st) != 0)
            continue;
        (void)wl_put_u32(&w, serial);
        (void)wl_put_u32(&w, surface_obj);
        ev_commit(s, slot, &w, st);
    }
}

static void send_keyboard_enter(wl_server_t *s, int slot, uint32_t surface_obj)
{
    wl_client_slot_t *cl = &s->clients[slot];
    uint32_t i, serial = s->next_serial++;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        wl_writer_t w;
        uint32_t st;
        if (!cl->objects[i].used ||
            cl->objects[i].type != WL_OBJ_KEYBOARD)
            continue;
        if (ev_begin(s, slot, &w, cl->objects[i].id, 1u, &st) != 0)
            continue;
        (void)wl_put_u32(&w, serial);
        (void)wl_put_u32(&w, surface_obj);
        (void)wl_put_array(&w, 0, 0);
        ev_commit(s, slot, &w, st);
    }
}

static void keyboard_clear_focus(wl_server_t *s)
{
    if (s->kb_focus_client >= 0 &&
        s->kb_focus_client < WL_MAX_CLIENTS &&
        s->clients[s->kb_focus_client].used)
        send_keyboard_leave(s, s->kb_focus_client, s->kb_focus_surface);
    s->kb_focus_client = -1;
    s->kb_focus_surface = 0;
}

static void keyboard_focus_surface(wl_server_t *s, int slot,
                                   uint32_t surface_obj)
{
    if (s->kb_focus_client == slot && s->kb_focus_surface == surface_obj)
        return;
    keyboard_clear_focus(s);
    if (slot < 0 || slot >= WL_MAX_CLIENTS || !s->clients[slot].used)
        return;
    s->kb_focus_client = slot;
    s->kb_focus_surface = surface_obj;
    send_keyboard_enter(s, slot, surface_obj);
}

static void send_pointer_leave(wl_server_t *s, int slot, uint32_t surface_obj)
{
    wl_client_slot_t *cl = &s->clients[slot];
    uint32_t i, serial = s->next_serial++;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        wl_writer_t w;
        uint32_t st;
        if (!cl->objects[i].used ||
            cl->objects[i].type != WL_OBJ_POINTER)
            continue;
        if (ev_begin(s, slot, &w, cl->objects[i].id, 1u, &st) != 0)
            continue;
        (void)wl_put_u32(&w, serial);
        (void)wl_put_u32(&w, surface_obj);
        ev_commit(s, slot, &w, st);
    }
}

static void pointer_clear_focus(wl_server_t *s)
{
    if (s->ptr_focus_client >= 0 &&
        s->ptr_focus_client < WL_MAX_CLIENTS &&
        s->clients[s->ptr_focus_client].used)
        send_pointer_leave(s, s->ptr_focus_client, s->ptr_focus_surface);
    s->ptr_focus_client = -1;
    s->ptr_focus_surface = 0;
}

static wl_toplevel_res_t *surface_toplevel(wl_server_t *s,
                                           wl_surface_res_t *surf)
{
    wl_xdg_surface_res_t *xs;
    if (!surf || surf->xdg_surface_idx < 0 ||
        surf->xdg_surface_idx >= WL_MAX_XDG_SURFACES)
        return 0;
    xs = &s->xdg_surfaces[surf->xdg_surface_idx];
    if (!xs->used || xs->toplevel_idx < 0 ||
        xs->toplevel_idx >= WL_MAX_TOPLEVELS)
        return 0;
    if (!s->toplevels[xs->toplevel_idx].used)
        return 0;
    return &s->toplevels[xs->toplevel_idx];
}

static void surface_release_res(wl_server_t *s, wl_surface_res_t *surf)
{
    if (!s || !surf || !surf->used)
        return;
    surface_unmap(s, surf);
    surf->used = 0;
    surf->pending_attach = 0;
    surf->pending_buffer_null = 0;
    surf->has_buffer = 0;
    surf->configured = 0;
    surf->waiting_ack = 0;
    surf->frame_count = 0;
    surf->xdg_surface_idx = -1;
}

static void surface_unmap(wl_server_t *s, wl_surface_res_t *surf)
{
    if (!surf)
        return;
    if (surf->mapped && surf->win_id && s->ops.win_destroy)
        s->ops.win_destroy(s->ops.ctx, surf->win_id);
    surf->mapped = 0;
    surf->win_id = 0;
    if (surf->owns_fb && surf->fb_id && s->ops.fb_destroy)
        s->ops.fb_destroy(s->ops.ctx, surf->fb_id);
    surf->owns_fb = 0;
    surf->fb_id = 0;
    surf->has_buffer = 0;
    surf->current_buffer_obj = 0;
    surf->current_is_drm = 0;
    surf->shm_id = 0;
    surf->shm_size = 0;
    surf->shm_offset = 0;
    surf->shm_stride = 0;
    surf->shm_format = 0;
    if (surf->used && surf->client >= 0 &&
        surf->client < WL_MAX_CLIENTS && s->clients[surf->client].used) {
        if (s->kb_focus_client == surf->client &&
            s->kb_focus_surface == surf->obj_id) {
            send_keyboard_leave(s, surf->client, surf->obj_id);
            s->kb_focus_client = -1;
            s->kb_focus_surface = 0;
        }
        if (s->ptr_focus_client == surf->client &&
            s->ptr_focus_surface == surf->obj_id) {
            send_pointer_leave(s, surf->client, surf->obj_id);
            s->ptr_focus_client = -1;
            s->ptr_focus_surface = 0;
        }
    }
}

static void surface_build_desc(wl_server_t *s, wl_surface_res_t *surf,
                               wl_win_desc_t *desc)
{
    wl_toplevel_res_t *tl = surface_toplevel(s, surf);
    wl_memset(desc, 0, (uint32_t)sizeof(*desc));
    desc->fb_id = surf->fb_id;
    desc->x = surf->x;
    desc->y = surf->y;
    desc->w = surf->width;
    desc->h = surf->height;
    desc->decorated = 1;
    if (tl) {
        desc->decorated =
            (tl->decoration_mode == WL_DECORATION_MODE_SERVER_SIDE) ? 1u : 0u;
        desc->fullscreen = tl->fullscreen ? 1u : 0u;
        if (tl->title[0])
            copy_str(desc->title, (uint32_t)sizeof(desc->title), tl->title);
        else if (tl->app_id[0])
            copy_str(desc->title, (uint32_t)sizeof(desc->title), tl->app_id);
        else
            copy_str(desc->title, (uint32_t)sizeof(desc->title), "window");
    } else {
        copy_str(desc->title, (uint32_t)sizeof(desc->title), "surface");
    }
}

static int surface_map(wl_server_t *s, int slot, wl_surface_res_t *surf)
{
    wl_win_desc_t desc;
    uint32_t win = 0;
    int idx;
    if (!surf || !surf->used || !surf->has_buffer || !surf->fb_id)
        return -1;
    if (surf->x == 0 && surf->y == 0) {
        idx = (int)(surf - s->surfaces);
        surf->x = 24 + (idx % 4) * 100;
        surf->y = 24 + (idx / 4) * 100;
    }
    surface_build_desc(s, surf, &desc);
    if (!s->ops.win_create)
        return -1;
    if (s->ops.win_create(s->ops.ctx, &desc, &win) != 0 || !win)
        return -1;
    surf->mapped = 1;
    surf->win_id = win;
    surf->z_order = ++s->z_counter;
    keyboard_focus_surface(s, slot, surf->obj_id);
    if (s->ops.compose)
        (void)s->ops.compose(s->ops.ctx, s->frame_time);
    return 0;
}

static int surface_update_window(wl_server_t *s, wl_surface_res_t *surf)
{
    wl_win_desc_t desc;
    if (!surf || !surf->mapped || !surf->win_id || !s->ops.win_set)
        return -1;
    surface_build_desc(s, surf, &desc);
    if (s->ops.win_set(s->ops.ctx, surf->win_id, &desc) != 0)
        return -1;
    if (s->ops.compose)
        (void)s->ops.compose(s->ops.ctx, s->frame_time);
    return 0;
}

static void toplevel_reconfigure(wl_server_t *s, int slot,
                                 wl_toplevel_res_t *tl, int32_t width,
                                 int32_t height)
{
    wl_object_t *xo;
    uint32_t serial, i;
    send_toplevel_configure(s, slot, tl->obj_id, width, height, tl);
    serial = s->next_serial++;
    send_xdg_surface_configure(s, slot, tl->xdg_surface_obj, serial);
    xo = obj_find(&s->clients[slot], tl->xdg_surface_obj);
    if (xo && xo->type == WL_OBJ_XDG_SURFACE && xo->res) {
        wl_xdg_surface_res_t *xs = (wl_xdg_surface_res_t *)xo->res;
        xs->configure_serial = serial;
        xs->waiting_ack = 1;
    }
    for (i = 0; i < WL_MAX_SURFACES; i++) {
        if (s->surfaces[i].used && s->surfaces[i].client == slot &&
            s->surfaces[i].obj_id == tl->surface_obj) {
            s->surfaces[i].configure_serial = serial;
            s->surfaces[i].waiting_ack = 1;
        }
    }
}

static int buffer_obj_res(wl_server_t *s, int slot, uint32_t buf_obj,
                          wl_buffer_res_t **out)
{
    wl_object_t *o = obj_find(&s->clients[slot], buf_obj);
    if (!o || o->type != WL_OBJ_BUFFER || !o->res)
        return -1;
    *out = (wl_buffer_res_t *)o->res;
    return 0;
}

int wl_buffer_export_mem(wl_buffer_res_t *buf, uint32_t mem_id,
                         uint32_t mem_generation, uint64_t mem_handle)
{
    if (!buf || !buf->used || mem_id == 0u)
        return -1;
    buf->mem_id = mem_id;
    buf->mem_generation = mem_generation;
    buf->mem_handle = mem_handle;
    return 0;
}

static void surface_commit(wl_server_t *s, int slot, wl_surface_res_t *surf)
{
    int changed = 0;
    if (surf->pending_attach) {
        wl_buffer_res_t *nb = 0;
        if (!surf->pending_buffer_null) {
            if (buffer_obj_res(s, slot, surf->pending_buffer_obj, &nb) != 0) {
                server_error(s, slot, surf->obj_id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT, "invalid buffer");
                surf->pending_attach = 0;
                return;
            }
        }
        if (surf->current_buffer_obj &&
            (!nb || surf->pending_buffer_obj != surf->current_buffer_obj))
            send_buffer_release(s, slot, surf->current_buffer_obj);
        if (!nb) {
            surface_unmap(s, surf);
            changed = 1;
        } else {
            uint32_t new_fb = 0;
            uint32_t old_fb = surf->fb_id;
            int old_owns = surf->owns_fb;
            int was_mapped = surf->mapped;
            int new_owns = 0;
            if (nb->is_drm) {
                if (s->ops.drm_fb_check) {
                    uint32_t fw = 0, fh = 0, ff = 0;
                    if (s->ops.drm_fb_check(s->ops.ctx, nb->fb_id, &fw, &fh,
                                            &ff) != 0 ||
                        fw < nb->width || fh < nb->height) {
                        server_error(s, slot, surf->obj_id,
                                     WL_DISPLAY_ERROR_INVALID_METHOD,
                                     "invalid drm buffer");
                        surf->pending_attach = 0;
                        return;
                    }
                }
                new_fb = nb->fb_id;
            } else {
                if (!s->ops.shm_to_fb ||
                    s->ops.shm_to_fb(s->ops.ctx, nb->shmid, nb->shm_size,
                                     nb->shm_offset, nb->width, nb->height,
                                     nb->stride, nb->format, &new_fb) != 0) {
                    server_error(s, slot, surf->obj_id,
                                 WL_DISPLAY_ERROR_INVALID_METHOD,
                                 "shm buffer map failed");
                    surf->pending_attach = 0;
                    return;
                }
                new_owns = 1;
            }
            surf->current_buffer_obj = surf->pending_buffer_obj;
            surf->current_is_drm = nb->is_drm;
            surf->width = nb->width;
            surf->height = nb->height;
            surf->fb_id = new_fb;
            surf->owns_fb = (uint8_t)new_owns;
            surf->has_buffer = 1;
            surf->shm_id = nb->shmid;
            surf->shm_size = nb->shm_size;
            surf->shm_offset = nb->shm_offset;
            surf->shm_stride = nb->stride;
            surf->shm_format = nb->format;
            if (was_mapped) {
                (void)surface_update_window(s, surf);
                if (old_owns && old_fb && old_fb != new_fb &&
                    s->ops.fb_destroy)
                    (void)s->ops.fb_destroy(s->ops.ctx, old_fb);
            } else if (old_owns && old_fb && s->ops.fb_destroy) {
                (void)s->ops.fb_destroy(s->ops.ctx, old_fb);
            }
            changed = 1;
        }
        surf->pending_attach = 0;
        surf->pending_buffer_null = 0;
        surf->pending_buffer_obj = 0;
    } else if (surf->has_buffer && !surf->current_is_drm && surf->owns_fb &&
               surf->mapped) {
        if (s->ops.shm_refresh)
            (void)s->ops.shm_refresh(s->ops.ctx, surf->fb_id, surf->shm_id,
                                     surf->shm_size, surf->shm_offset,
                                     surf->width, surf->height,
                                     surf->shm_stride, surf->shm_format);
        if (s->ops.compose)
            (void)s->ops.compose(s->ops.ctx, s->frame_time);
    }
    if (surf->xdg_surface_idx >= 0 &&
        surf->xdg_surface_idx < WL_MAX_XDG_SURFACES) {
        wl_xdg_surface_res_t *xs = &s->xdg_surfaces[surf->xdg_surface_idx];
        wl_toplevel_res_t *tl = surface_toplevel(s, surf);
        if (xs->used && tl && !xs->configured && !xs->waiting_ack) {
            toplevel_reconfigure(s, slot, tl, 0, 0);
        } else if (xs->used && tl && xs->configured) {
            if (!surf->mapped && surf->has_buffer)
                (void)surface_map(s, slot, surf);
            else if (surf->mapped)
                (void)surface_update_window(s, surf);
        }
    }
    if (surf->frame_count) {
        uint32_t t = s->frame_time++;
        uint32_t i;
        for (i = 0; i < surf->frame_count; i++)
            send_callback_done(s, slot, surf->pending_frames[i], t);
        surf->frame_count = 0;
    }
    if (changed && s->ops.compose)
        (void)s->ops.compose(s->ops.ctx, s->frame_time);
}

/* --- Request dispatch (core objects) ---------------------------------- */

static int dispatch_request(wl_server_t *s, int slot, wl_object_t *obj,
                            const wl_msg_t *msg)
{
    wl_reader_t r;
    wl_msg_reader(msg, &r);
    switch (obj->type) {
    case WL_OBJ_DISPLAY: {
        if (msg->opcode == 0u) { /* sync(new_id callback) */
            uint32_t id;
            if (read_new_id(s, slot, &r, &id) != 0)
                return 0;
            if (!obj_add(&s->clients[slot], id, WL_OBJ_CALLBACK, 0)) {
                server_error(s, slot, WL_DISPLAY_ID,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
                return 0;
            }
            send_callback_done(s, slot, id, s->frame_time++);
        } else if (msg->opcode == 1u) { /* get_registry(new_id) */
            uint32_t id, i;
            if (read_new_id(s, slot, &r, &id) != 0)
                return 0;
            if (!obj_add(&s->clients[slot], id, WL_OBJ_REGISTRY, 0)) {
                server_error(s, slot, WL_DISPLAY_ID,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
                return 0;
            }
            for (i = 0; i < WL_GLOBAL_COUNT; i++)
                send_global(s, slot, id, &g_wl_globals[i]);
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_display request");
        }
        return 0;
    }
    case WL_OBJ_REGISTRY: {
        uint32_t name, version, new_id, i;
        char iface[64];
        uint8_t type;
        const struct wl_global_def *g = 0;
        if (msg->opcode != 0u) {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_registry request");
            return 0;
        }
        if (wl_get_u32(&r, &name) != 0 ||
            wl_get_string(&r, iface, (uint32_t)sizeof(iface)) != 0 ||
            wl_get_u32(&r, &version) != 0 ||
            read_new_id(s, slot, &r, &new_id) != 0) {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "bad bind arguments");
            return 0;
        }
        for (i = 0; i < WL_GLOBAL_COUNT; i++) {
            if (g_wl_globals[i].name == name) {
                g = &g_wl_globals[i];
                break;
            }
        }
        if (!g || wl_strcmp(iface, g->iface) != 0 || version == 0u ||
            version > g->version) {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_OBJECT,
                         "unknown or incompatible global");
            return 0;
        }
        if (wl_strcmp(iface, "wl_compositor") == 0)
            type = WL_OBJ_COMPOSITOR;
        else if (wl_strcmp(iface, "wl_shm") == 0)
            type = WL_OBJ_SHM;
        else if (wl_strcmp(iface, "wl_seat") == 0)
            type = WL_OBJ_SEAT;
        else if (wl_strcmp(iface, "xdg_wm_base") == 0)
            type = WL_OBJ_XDG_WM_BASE;
        else if (wl_strcmp(iface, "wl_drm") == 0)
            type = WL_OBJ_WL_DRM;
        else if (wl_strcmp(iface, "zxdg_decoration_manager_v1") == 0)
            type = WL_OBJ_DECORATION_MANAGER;
        else if (wl_strcmp(iface, "gtk_shell1") == 0)
            type = WL_OBJ_GTK_SHELL;
        else {
            server_error(s, slot, obj->id,
                         WL_DISPLAY_ERROR_INVALID_OBJECT,
                         "unsupported global interface");
            return 0;
        }
        if (!obj_add(&s->clients[slot], new_id, type, 0)) {
            server_error(s, slot, obj->id,
                         WL_DISPLAY_ERROR_INVALID_OBJECT, "no object slots");
            return 0;
        }
        if (type == WL_OBJ_SHM) {
            send_format(s, slot, new_id, WL_SHM_FORMAT_ARGB8888);
            send_format(s, slot, new_id, WL_SHM_FORMAT_XRGB8888);
        } else if (type == WL_OBJ_SEAT) {
            send_seat_info(s, slot, new_id);
        } else if (type == WL_OBJ_WL_DRM) {
            send_drm_info(s, slot, new_id);
        } else if (type == WL_OBJ_GTK_SHELL) {
            send_gtk_capabilities(s, slot, new_id);
        }
        return 0;
    }
    case WL_OBJ_COMPOSITOR: {
        uint32_t id;
        if (msg->opcode == 0u) { /* create_surface */
            uint32_t i;
            wl_surface_res_t *surf = 0;
            if (read_new_id(s, slot, &r, &id) != 0)
                return 0;
            for (i = 0; i < WL_MAX_SURFACES; i++) {
                if (!s->surfaces[i].used) {
                    surf = &s->surfaces[i];
                    break;
                }
            }
            if (!surf) {
                server_error(s, slot, obj->id, WL_DISPLAY_ERROR_NO_MEMORY,
                             "no surface slots");
                return 0;
            }
            wl_memset(surf, 0, (uint32_t)sizeof(*surf));
            surf->used = 1;
            surf->client = slot;
            surf->obj_id = id;
            surf->xdg_surface_idx = -1;
            if (!obj_add(&s->clients[slot], id, WL_OBJ_SURFACE, surf))
                surf->used = 0;
        } else if (msg->opcode == 1u) { /* create_region */
            if (read_new_id(s, slot, &r, &id) == 0 &&
                !obj_add(&s->clients[slot], id, WL_OBJ_REGION, 0))
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_compositor request");
        }
        return 0;
    }
    case WL_OBJ_SURFACE: {
        wl_surface_res_t *surf = (wl_surface_res_t *)obj->res;
        if (!surf || !surf->used)
            return 0;
        if (msg->opcode == 0u) { /* destroy */
            surface_release_res(s, surf);
            obj_remove(&s->clients[slot], obj->id);
        } else if (msg->opcode == 1u) { /* attach(buffer, x, y) */
            uint32_t buf;
            int32_t x, y;
            if (wl_get_u32(&r, &buf) != 0 || wl_get_i32(&r, &x) != 0 ||
                wl_get_i32(&r, &y) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad attach arguments");
                return 0;
            }
            if (buf != 0u) {
                wl_object_t *bo = obj_find(&s->clients[slot], buf);
                if (!bo || bo->type != WL_OBJ_BUFFER || !bo->res) {
                    server_error(s, slot, obj->id,
                                 WL_DISPLAY_ERROR_INVALID_OBJECT,
                                 "attach: invalid buffer");
                    return 0;
                }
                surf->pending_buffer_obj = buf;
                surf->pending_buffer_null = 0;
            } else {
                surf->pending_buffer_obj = 0;
                surf->pending_buffer_null = 1;
            }
            surf->pending_attach = 1;
        } else if (msg->opcode == 2u || msg->opcode == 9u) { /* damage* */
            int32_t x, y, w, h;
            if (wl_get_i32(&r, &x) != 0 || wl_get_i32(&r, &y) != 0 ||
                wl_get_i32(&r, &w) != 0 || wl_get_i32(&r, &h) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad damage arguments");
                return 0;
            }
            surf->damage_x = x;
            surf->damage_y = y;
            surf->damage_w = (uint32_t)w;
            surf->damage_h = (uint32_t)h;
        } else if (msg->opcode == 3u) { /* frame(new_id callback) */
            uint32_t id;
            if (read_new_id(s, slot, &r, &id) != 0)
                return 0;
            if (surf->frame_count >= WL_SURFACE_MAX_FRAMES) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY,
                             "frame callback queue full");
                return 0;
            }
            if (!obj_add(&s->clients[slot], id, WL_OBJ_CALLBACK, 0)) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
                return 0;
            }
            surf->pending_frames[surf->frame_count++] = id;
        } else if (msg->opcode == 4u || msg->opcode == 5u) { /* region */
            uint32_t reg;
            if (wl_get_u32(&r, &reg) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad region argument");
                return 0;
            }
            if (reg != 0u) {
                wl_object_t *ro = obj_find(&s->clients[slot], reg);
                if (!ro || ro->type != WL_OBJ_REGION)
                    server_error(s, slot, obj->id,
                                 WL_DISPLAY_ERROR_INVALID_OBJECT,
                                 "invalid region");
            }
        } else if (msg->opcode == 6u) { /* commit */
            surface_commit(s, slot, surf);
        } else if (msg->opcode == 7u) { /* set_buffer_transform */
            int32_t xform;
            if (wl_get_i32(&r, &xform) != 0 || xform < 0 || xform > 8) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad transform");
                return 0;
            }
        } else if (msg->opcode == 8u) { /* set_buffer_scale */
            int32_t scale;
            if (wl_get_i32(&r, &scale) != 0 || scale <= 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad scale");
                return 0;
            }
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_surface request");
        }
        return 0;
    }
    case WL_OBJ_BUFFER: {
        wl_buffer_res_t *buf = (wl_buffer_res_t *)obj->res;
        if (msg->opcode != 0u) {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_buffer request");
            return 0;
        }
        obj_remove(&s->clients[slot], obj->id);
        if (buf)
            buf->used = 0;
        return 0;
    }
    case WL_OBJ_SHM: {
        uint32_t id;
        int32_t handle, size;
        if (msg->opcode != 0u) {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_shm request");
            return 0;
        }
        if (read_new_id(s, slot, &r, &id) != 0 ||
            wl_get_fd(&r, &handle) != 0 || wl_get_i32(&r, &size) != 0 ||
            handle <= 0 || size <= 0) {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "bad create_pool arguments");
            return 0;
        }
        if (s->ops.shm_validate &&
            s->ops.shm_validate(s->ops.ctx, (uint32_t)handle,
                                (uint32_t)size) != 0) {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "invalid shm pool");
            return 0;
        }
        {
            uint32_t i;
            wl_shm_pool_res_t *pool = 0;
            for (i = 0; i < WL_MAX_POOLS; i++) {
                if (!s->pools[i].used) {
                    pool = &s->pools[i];
                    break;
                }
            }
            if (!pool) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY, "no pool slots");
                return 0;
            }
            wl_memset(pool, 0, (uint32_t)sizeof(*pool));
            pool->used = 1;
            pool->client = slot;
            pool->obj_id = id;
            pool->shmid = (uint32_t)handle;
            pool->size = (uint32_t)size;
            if (!obj_add(&s->clients[slot], id, WL_OBJ_SHM_POOL, pool)) {
                pool->used = 0;
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
            }
        }
        return 0;
    }
    case WL_OBJ_SHM_POOL: {
        wl_shm_pool_res_t *pool = (wl_shm_pool_res_t *)obj->res;
        if (!pool || !pool->used)
            return 0;
        if (msg->opcode == 0u) { /* create_buffer */
            uint32_t id, format;
            int32_t offset, w, h, stride;
            uint64_t end;
            uint32_t i;
            wl_buffer_res_t *buf = 0;
            if (read_new_id(s, slot, &r, &id) != 0 ||
                wl_get_i32(&r, &offset) != 0 ||
                wl_get_i32(&r, &w) != 0 || wl_get_i32(&r, &h) != 0 ||
                wl_get_i32(&r, &stride) != 0 ||
                wl_get_u32(&r, &format) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad create_buffer arguments");
                return 0;
            }
            if (offset < 0 || w <= 0 || h <= 0 ||
                stride < (int32_t)((uint32_t)w * 4u) ||
                format > WL_SHM_FORMAT_XRGB8888) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "invalid shm buffer geometry");
                return 0;
            }
            end = (uint64_t)(uint32_t)offset +
                  (uint64_t)(uint32_t)stride * (uint32_t)h;
            if (end > pool->size) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "shm buffer exceeds pool");
                return 0;
            }
            for (i = 0; i < WL_MAX_BUFFERS; i++) {
                if (!s->buffers[i].used) {
                    buf = &s->buffers[i];
                    break;
                }
            }
            if (!buf) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY, "no buffer slots");
                return 0;
            }
            wl_memset(buf, 0, (uint32_t)sizeof(*buf));
            buf->used = 1;
            buf->is_drm = 0;
            buf->client = slot;
            buf->obj_id = id;
            buf->width = (uint32_t)w;
            buf->height = (uint32_t)h;
            buf->stride = (uint32_t)stride;
            buf->format = format;
            buf->shmid = pool->shmid;
            buf->shm_size = pool->size;
            buf->shm_offset = (uint32_t)offset;
            if (!obj_add(&s->clients[slot], id, WL_OBJ_BUFFER, buf)) {
                buf->used = 0;
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
            }
        } else if (msg->opcode == 1u) { /* destroy */
            obj_remove(&s->clients[slot], obj->id);
            pool->used = 0;
        } else if (msg->opcode == 2u) { /* resize */
            int32_t size;
            if (wl_get_i32(&r, &size) != 0 || size <= 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad resize");
                return 0;
            }
            pool->size = (uint32_t)size;
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_shm_pool request");
        }
        return 0;
    }
    case WL_OBJ_SEAT: {
        uint32_t id;
        if (msg->opcode <= 2u) {
            uint8_t type = msg->opcode == 0u ? WL_OBJ_POINTER :
                           msg->opcode == 1u ? WL_OBJ_KEYBOARD : WL_OBJ_TOUCH;
            if (read_new_id(s, slot, &r, &id) != 0)
                return 0;
            if (!obj_add(&s->clients[slot], id, type, 0))
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
        } else if (msg->opcode == 3u) { /* release */
            obj_remove(&s->clients[slot], obj->id);
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_seat request");
        }
        return 0;
    }
    case WL_OBJ_KEYBOARD:
    case WL_OBJ_TOUCH:
        if (msg->opcode == 0u)
            obj_remove(&s->clients[slot], obj->id);
        else
            server_error(s, slot, obj->id,
                         WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown input device request");
        return 0;
    case WL_OBJ_POINTER: {
        if (msg->opcode == 0u) { /* set_cursor(serial, surface, hx, hy) */
            uint32_t serial, surf_id;
            int32_t hx, hy;
            if (wl_get_u32(&r, &serial) != 0 ||
                wl_get_u32(&r, &surf_id) != 0 ||
                wl_get_i32(&r, &hx) != 0 || wl_get_i32(&r, &hy) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad set_cursor arguments");
                return 0;
            }
            (void)serial;
            (void)hx;
            (void)hy;
            if (surf_id != 0u) {
                wl_object_t *so = obj_find(&s->clients[slot], surf_id);
                if (!so || so->type != WL_OBJ_SURFACE)
                    server_error(s, slot, obj->id,
                                 WL_DISPLAY_ERROR_INVALID_OBJECT,
                                 "invalid cursor surface");
            }
        } else if (msg->opcode == 1u) { /* release */
            obj_remove(&s->clients[slot], obj->id);
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_pointer request");
        }
        return 0;
    }
    default:
        break;
    }
    /* Remaining object types are dispatched in the second table below. */
    return -2;
}

static int dispatch_request_ext(wl_server_t *s, int slot, wl_object_t *obj,
                                const wl_msg_t *msg)
{
    wl_reader_t r;
    wl_msg_reader(msg, &r);
    switch (obj->type) {
    case WL_OBJ_XDG_WM_BASE: {
        uint32_t id;
        if (msg->opcode == 0u) { /* destroy */
            obj_remove(&s->clients[slot], obj->id);
        } else if (msg->opcode == 1u) { /* create_positioner */
            if (read_new_id(s, slot, &r, &id) == 0 &&
                !obj_add(&s->clients[slot], id, WL_OBJ_XDG_POSITIONER, 0))
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
        } else if (msg->opcode == 2u) { /* get_xdg_surface */
            uint32_t surf_id, i;
            wl_object_t *so;
            wl_surface_res_t *surf;
            wl_xdg_surface_res_t *xs = 0;
            if (read_new_id(s, slot, &r, &id) != 0 ||
                wl_get_u32(&r, &surf_id) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad get_xdg_surface arguments");
                return 0;
            }
            so = obj_find(&s->clients[slot], surf_id);
            if (!so || so->type != WL_OBJ_SURFACE || !so->res) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "invalid surface");
                return 0;
            }
            surf = (wl_surface_res_t *)so->res;
            if (surf->xdg_surface_idx >= 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "surface already has a role");
                return 0;
            }
            for (i = 0; i < WL_MAX_XDG_SURFACES; i++) {
                if (!s->xdg_surfaces[i].used) {
                    xs = &s->xdg_surfaces[i];
                    break;
                }
            }
            if (!xs) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY,
                             "no xdg_surface slots");
                return 0;
            }
            wl_memset(xs, 0, (uint32_t)sizeof(*xs));
            xs->used = 1;
            xs->client = slot;
            xs->obj_id = id;
            xs->surface_obj = surf_id;
            xs->toplevel_idx = -1;
            surf->xdg_surface_idx = (int)(xs - s->xdg_surfaces);
            if (!obj_add(&s->clients[slot], id, WL_OBJ_XDG_SURFACE, xs)) {
                xs->used = 0;
                surf->xdg_surface_idx = -1;
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
            }
        } else if (msg->opcode == 3u) { /* pong(serial) */
            uint32_t serial;
            if (wl_get_u32(&r, &serial) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad pong arguments");
                return 0;
            }
            if (serial == s->clients[slot].ping_serial)
                s->clients[slot].pong_serial = serial;
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown xdg_wm_base request");
        }
        return 0;
    }
    case WL_OBJ_XDG_POSITIONER: {
        if (msg->opcode == 0u) {
            obj_remove(&s->clients[slot], obj->id);
            return 0;
        }
        if (msg->opcode == 1u || msg->opcode == 6u ||
            msg->opcode == 8u) {
            int32_t a, b;
            if (wl_get_i32(&r, &a) != 0 || wl_get_i32(&r, &b) != 0)
                goto bad_pos;
        } else if (msg->opcode == 2u) {
            int32_t a, b, c, d;
            if (wl_get_i32(&r, &a) != 0 || wl_get_i32(&r, &b) != 0 ||
                wl_get_i32(&r, &c) != 0 || wl_get_i32(&r, &d) != 0)
                goto bad_pos;
        } else if (msg->opcode == 3u || msg->opcode == 4u ||
                   msg->opcode == 5u || msg->opcode == 9u) {
            uint32_t a;
            if (wl_get_u32(&r, &a) != 0)
                goto bad_pos;
        } else if (msg->opcode == 7u) {
            /* set_reactive has no arguments */
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown xdg_positioner request");
            return 0;
        }
        (void)r;
        return 0;
    bad_pos:
        server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                     "bad xdg_positioner arguments");
        return 0;
    }
    case WL_OBJ_XDG_SURFACE: {
        wl_xdg_surface_res_t *xs = (wl_xdg_surface_res_t *)obj->res;
        if (!xs || !xs->used)
            return 0;
        if (msg->opcode == 0u) { /* destroy */
            wl_object_t *so = obj_find(&s->clients[slot], xs->surface_obj);
            if (so && so->type == WL_OBJ_SURFACE && so->res) {
                wl_surface_res_t *surf = (wl_surface_res_t *)so->res;
                surface_unmap(s, surf);
                if (surf->xdg_surface_idx == (int)(xs - s->xdg_surfaces))
                    surf->xdg_surface_idx = -1;
            }
            if (xs->toplevel_idx >= 0)
                s->toplevels[xs->toplevel_idx].used = 0;
            xs->used = 0;
            xs->toplevel_idx = -1;
            obj_remove(&s->clients[slot], obj->id);
        } else if (msg->opcode == 1u) { /* get_toplevel */
            uint32_t id, i;
            wl_toplevel_res_t *tl = 0;
            if (read_new_id(s, slot, &r, &id) != 0)
                return 0;
            if (xs->toplevel_idx >= 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "xdg_surface already has a role");
                return 0;
            }
            for (i = 0; i < WL_MAX_TOPLEVELS; i++) {
                if (!s->toplevels[i].used) {
                    tl = &s->toplevels[i];
                    break;
                }
            }
            if (!tl) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY,
                             "no toplevel slots");
                return 0;
            }
            wl_memset(tl, 0, (uint32_t)sizeof(*tl));
            tl->used = 1;
            tl->client = slot;
            tl->obj_id = id;
            tl->surface_obj = xs->surface_obj;
            tl->xdg_surface_obj = xs->obj_id;
            tl->decoration_mode = WL_DECORATION_MODE_SERVER_SIDE;
            tl->decoration_idx = -1;
            tl->gtk_surface_idx = -1;
            xs->toplevel_idx = (int)(tl - s->toplevels);
            if (!obj_add(&s->clients[slot], id, WL_OBJ_XDG_TOPLEVEL, tl)) {
                tl->used = 0;
                xs->toplevel_idx = -1;
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
            }
        } else if (msg->opcode == 2u) { /* get_popup */
            server_error(s, slot, obj->id,
                         WL_DISPLAY_ERROR_IMPLEMENTATION,
                         "xdg_popup is not implemented");
        } else if (msg->opcode == 3u) { /* set_window_geometry */
            int32_t x, y, w, h;
            if (wl_get_i32(&r, &x) != 0 || wl_get_i32(&r, &y) != 0 ||
                wl_get_i32(&r, &w) != 0 || wl_get_i32(&r, &h) != 0 ||
                w <= 0 || h <= 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad window geometry");
                return 0;
            }
            xs->geom_x = (uint32_t)x;
            xs->geom_y = (uint32_t)y;
            xs->geom_w = (uint32_t)w;
            xs->geom_h = (uint32_t)h;
        } else if (msg->opcode == 4u) { /* ack_configure */
            uint32_t serial;
            wl_object_t *so;
            if (wl_get_u32(&r, &serial) != 0 ||
                !xs->waiting_ack || serial != xs->configure_serial) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "invalid configure serial");
                return 0;
            }
            xs->waiting_ack = 0;
            xs->configured = 1;
            if (xs->toplevel_idx >= 0)
                s->toplevels[xs->toplevel_idx].configured = 1;
            so = obj_find(&s->clients[slot], xs->surface_obj);
            if (so && so->type == WL_OBJ_SURFACE && so->res) {
                wl_surface_res_t *surf = (wl_surface_res_t *)so->res;
                surf->waiting_ack = 0;
                surf->configured = 1;
                if (!surf->mapped && surf->has_buffer)
                    (void)surface_map(s, slot, surf);
            }
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown xdg_surface request");
        }
        return 0;
    }
    case WL_OBJ_XDG_TOPLEVEL: {
        wl_toplevel_res_t *tl = (wl_toplevel_res_t *)obj->res;
        if (!tl || !tl->used)
            return 0;
        if (msg->opcode == 0u) { /* destroy */
            wl_object_t *so =
                obj_find(&s->clients[slot], tl->surface_obj);
            if (so && so->type == WL_OBJ_SURFACE && so->res) {
                wl_surface_res_t *surf = (wl_surface_res_t *)so->res;
                surface_unmap(s, surf);
            }
            {
                wl_object_t *xo =
                    obj_find(&s->clients[slot], tl->xdg_surface_obj);
                if (xo && xo->type == WL_OBJ_XDG_SURFACE && xo->res) {
                    wl_xdg_surface_res_t *xs =
                        (wl_xdg_surface_res_t *)xo->res;
                    if (xs->toplevel_idx == (int)(tl - s->toplevels))
                        xs->toplevel_idx = -1;
                }
            }
            if (tl->decoration_idx >= 0)
                s->decorations[tl->decoration_idx].used = 0;
            if (tl->gtk_surface_idx >= 0)
                s->gtk_surfaces[tl->gtk_surface_idx].used = 0;
            tl->used = 0;
            obj_remove(&s->clients[slot], obj->id);
        } else if (msg->opcode == 1u) { /* set_parent */
            uint32_t parent;
            if (wl_get_u32(&r, &parent) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad set_parent");
                return 0;
            }
            if (parent != 0u) {
                wl_object_t *po = obj_find(&s->clients[slot], parent);
                if (!po || po->type != WL_OBJ_XDG_TOPLEVEL)
                    server_error(s, slot, obj->id,
                                 WL_DISPLAY_ERROR_INVALID_OBJECT,
                                 "invalid parent");
            }
        } else if (msg->opcode == 2u || msg->opcode == 3u) { /* title/app_id */
            char str[64];
            if (wl_get_string(&r, str, (uint32_t)sizeof(str)) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad string");
                return 0;
            }
            if (msg->opcode == 2u)
                copy_str(tl->title, (uint32_t)sizeof(tl->title), str);
            else
                copy_str(tl->app_id, (uint32_t)sizeof(tl->app_id), str);
            {
                wl_object_t *so =
                    obj_find(&s->clients[slot], tl->surface_obj);
                if (so && so->type == WL_OBJ_SURFACE && so->res)
                    (void)surface_update_window(
                        s, (wl_surface_res_t *)so->res);
            }
        } else if (msg->opcode == 4u) { /* show_window_menu */
            uint32_t seat, serial;
            int32_t x, y;
            if (wl_get_u32(&r, &seat) != 0 ||
                wl_get_u32(&r, &serial) != 0 ||
                wl_get_i32(&r, &x) != 0 || wl_get_i32(&r, &y) != 0)
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad show_window_menu");
        } else if (msg->opcode == 5u) { /* move */
            uint32_t seat, serial;
            if (wl_get_u32(&r, &seat) != 0 ||
                wl_get_u32(&r, &serial) != 0)
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad move");
        } else if (msg->opcode == 6u) { /* resize */
            uint32_t seat, serial, edges;
            if (wl_get_u32(&r, &seat) != 0 ||
                wl_get_u32(&r, &serial) != 0 ||
                wl_get_u32(&r, &edges) != 0)
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad resize");
        } else if (msg->opcode == 7u || msg->opcode == 8u) { /* size hints */
            int32_t a, b;
            if (wl_get_i32(&r, &a) != 0 || wl_get_i32(&r, &b) != 0 ||
                a < 0 || b < 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad size hint");
                return 0;
            }
            if (msg->opcode == 7u) {
                tl->max_w = (uint32_t)a;
                tl->max_h = (uint32_t)b;
            } else {
                tl->min_w = (uint32_t)a;
                tl->min_h = (uint32_t)b;
            }
        } else if (msg->opcode == 9u || msg->opcode == 10u ||
                   msg->opcode == 11u || msg->opcode == 12u) {
            /* set/unset maximized/fullscreen(output) */
            if (msg->opcode == 11u) {
                uint32_t output;
                if (wl_get_u32(&r, &output) != 0) {
                    server_error(s, slot, obj->id,
                                 WL_DISPLAY_ERROR_INVALID_METHOD,
                                 "bad set_fullscreen");
                    return 0;
                }
            }
            if (msg->opcode == 9u)
                tl->maximized = 1;
            else if (msg->opcode == 10u)
                tl->maximized = 0;
            else if (msg->opcode == 11u)
                tl->fullscreen = 1;
            else
                tl->fullscreen = 0;
            toplevel_reconfigure(s, slot, tl, 0, 0);
            {
                wl_object_t *so =
                    obj_find(&s->clients[slot], tl->surface_obj);
                if (so && so->type == WL_OBJ_SURFACE && so->res)
                    (void)surface_update_window(
                        s, (wl_surface_res_t *)so->res);
            }
        } else if (msg->opcode == 13u) { /* set_minimized */
            wl_object_t *so =
                obj_find(&s->clients[slot], tl->surface_obj);
            tl->minimized = 1;
            if (so && so->type == WL_OBJ_SURFACE && so->res) {
                wl_surface_res_t *surf = (wl_surface_res_t *)so->res;
                if (surf->mapped && surf->win_id &&
                    s->ops.win_destroy) {
                    s->ops.win_destroy(s->ops.ctx, surf->win_id);
                    surf->mapped = 0;
                    surf->win_id = 0;
                    if (s->ops.compose)
                        (void)s->ops.compose(s->ops.ctx,
                                             s->frame_time);
                }
            }
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown xdg_toplevel request");
        }
        return 0;
    }
    case WL_OBJ_WL_DRM: {
        if (msg->opcode == 0u) { /* authenticate */
            uint32_t drm_id;
            if (wl_get_u32(&r, &drm_id) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad authenticate");
                return 0;
            }
            send_drm_authenticated(s, slot, obj->id);
        } else if (msg->opcode == 1u) { /* create_buffer */
            uint32_t id, name, format, i;
            int32_t w, h, stride;
            wl_buffer_res_t *buf = 0;
            if (read_new_id(s, slot, &r, &id) != 0 ||
                wl_get_u32(&r, &name) != 0 || wl_get_i32(&r, &w) != 0 ||
                wl_get_i32(&r, &h) != 0 ||
                wl_get_i32(&r, &stride) != 0 ||
                wl_get_u32(&r, &format) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad create_buffer arguments");
                return 0;
            }
            if (w <= 0 || h <= 0 ||
                stride < (int32_t)((uint32_t)w * 4u) ||
                format > WL_SHM_FORMAT_XRGB8888) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "invalid drm buffer geometry");
                return 0;
            }
            if (s->ops.drm_fb_check) {
                uint32_t fw = 0, fh = 0, ff = 0;
                if (s->ops.drm_fb_check(s->ops.ctx, name, &fw, &fh,
                                        &ff) != 0 ||
                    fw < (uint32_t)w || fh < (uint32_t)h) {
                    server_error(s, slot, obj->id,
                                 WL_DISPLAY_ERROR_INVALID_METHOD,
                                 "invalid drm fb");
                    return 0;
                }
            }
            for (i = 0; i < WL_MAX_BUFFERS; i++) {
                if (!s->buffers[i].used) {
                    buf = &s->buffers[i];
                    break;
                }
            }
            if (!buf) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY, "no buffer slots");
                return 0;
            }
            wl_memset(buf, 0, (uint32_t)sizeof(*buf));
            buf->used = 1;
            buf->is_drm = 1;
            buf->client = slot;
            buf->obj_id = id;
            buf->width = (uint32_t)w;
            buf->height = (uint32_t)h;
            buf->stride = (uint32_t)stride;
            buf->format = format;
            buf->fb_id = name;
            if (!obj_add(&s->clients[slot], id, WL_OBJ_BUFFER, buf)) {
                buf->used = 0;
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
            }
        } else if (msg->opcode == 2u) { /* create_planar_buffer */
            uint32_t id, name, format, i;
            int32_t w, h, off0, stride0, off1, stride1, off2, stride2;
            wl_buffer_res_t *buf = 0;
            if (read_new_id(s, slot, &r, &id) != 0 ||
                wl_get_u32(&r, &name) != 0 || wl_get_i32(&r, &w) != 0 ||
                wl_get_i32(&r, &h) != 0 || wl_get_u32(&r, &format) != 0 ||
                wl_get_i32(&r, &off0) != 0 ||
                wl_get_i32(&r, &stride0) != 0 ||
                wl_get_i32(&r, &off1) != 0 ||
                wl_get_i32(&r, &stride1) != 0 ||
                wl_get_i32(&r, &off2) != 0 ||
                wl_get_i32(&r, &stride2) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad create_planar_buffer arguments");
                return 0;
            }
            (void)off0; (void)off1; (void)stride1;
            (void)off2; (void)stride2;
            if (w <= 0 || h <= 0 ||
                stride0 < (int32_t)((uint32_t)w * 4u) ||
                format > WL_SHM_FORMAT_XRGB8888) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "invalid planar drm buffer");
                return 0;
            }
            if (s->ops.drm_fb_check) {
                uint32_t fw = 0, fh = 0, ff = 0;
                if (s->ops.drm_fb_check(s->ops.ctx, name, &fw, &fh,
                                        &ff) != 0 ||
                    fw < (uint32_t)w || fh < (uint32_t)h) {
                    server_error(s, slot, obj->id,
                                 WL_DISPLAY_ERROR_INVALID_METHOD,
                                 "invalid drm fb");
                    return 0;
                }
            }
            for (i = 0; i < WL_MAX_BUFFERS; i++) {
                if (!s->buffers[i].used) {
                    buf = &s->buffers[i];
                    break;
                }
            }
            if (!buf) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY, "no buffer slots");
                return 0;
            }
            wl_memset(buf, 0, (uint32_t)sizeof(*buf));
            buf->used = 1;
            buf->is_drm = 1;
            buf->client = slot;
            buf->obj_id = id;
            buf->width = (uint32_t)w;
            buf->height = (uint32_t)h;
            buf->stride = (uint32_t)stride0;
            buf->format = format;
            buf->fb_id = name;
            if (!obj_add(&s->clients[slot], id, WL_OBJ_BUFFER, buf)) {
                buf->used = 0;
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
            }
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown wl_drm request");
        }
        return 0;
    }
    case WL_OBJ_DECORATION_MANAGER: {
        uint32_t id, tl_id, i;
        if (msg->opcode == 0u) {
            obj_remove(&s->clients[slot], obj->id);
        } else if (msg->opcode == 1u) {
            wl_object_t *to;
            wl_decoration_res_t *deco = 0;
            if (read_new_id(s, slot, &r, &id) != 0 ||
                wl_get_u32(&r, &tl_id) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad get_toplevel_decoration");
                return 0;
            }
            to = obj_find(&s->clients[slot], tl_id);
            if (!to || to->type != WL_OBJ_XDG_TOPLEVEL || !to->res) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "invalid toplevel");
                return 0;
            }
            for (i = 0; i < WL_MAX_DECORATIONS; i++) {
                if (!s->decorations[i].used) {
                    deco = &s->decorations[i];
                    break;
                }
            }
            if (!deco) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY,
                             "no decoration slots");
                return 0;
            }
            wl_memset(deco, 0, (uint32_t)sizeof(*deco));
            deco->used = 1;
            deco->client = slot;
            deco->obj_id = id;
            deco->toplevel_obj = tl_id;
            deco->mode = WL_DECORATION_MODE_SERVER_SIDE;
            if (((wl_toplevel_res_t *)to->res)->decoration_idx < 0)
                ((wl_toplevel_res_t *)to->res)->decoration_idx =
                    (int)(deco - s->decorations);
            if (!obj_add(&s->clients[slot], id, WL_OBJ_DECORATION, deco)) {
                deco->used = 0;
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
                return 0;
            }
            send_decoration_configure(s, slot, id, deco->mode);
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown decoration manager request");
        }
        return 0;
    }
    case WL_OBJ_DECORATION: {
        wl_decoration_res_t *deco = (wl_decoration_res_t *)obj->res;
        if (!deco || !deco->used)
            return 0;
        if (msg->opcode == 0u) { /* destroy */
            wl_object_t *to =
                obj_find(&s->clients[slot], deco->toplevel_obj);
            if (to && to->type == WL_OBJ_XDG_TOPLEVEL && to->res) {
                wl_toplevel_res_t *tl = (wl_toplevel_res_t *)to->res;
                if (tl->decoration_idx == (int)(deco - s->decorations))
                    tl->decoration_idx = -1;
                tl->decoration_mode = WL_DECORATION_MODE_SERVER_SIDE;
            }
            deco->used = 0;
            obj_remove(&s->clients[slot], obj->id);
        } else if (msg->opcode == 1u || msg->opcode == 2u) { /* set/unset */
            uint32_t mode = WL_DECORATION_MODE_SERVER_SIDE;
            wl_object_t *to;
            if (msg->opcode == 1u) {
                if (wl_get_u32(&r, &mode) != 0 ||
                    (mode != WL_DECORATION_MODE_CLIENT_SIDE &&
                     mode != WL_DECORATION_MODE_SERVER_SIDE)) {
                    server_error(s, slot, obj->id,
                                 WL_DISPLAY_ERROR_INVALID_METHOD,
                                 "bad decoration mode");
                    return 0;
                }
            }
            deco->mode = mode;
            to = obj_find(&s->clients[slot], deco->toplevel_obj);
            if (to && to->type == WL_OBJ_XDG_TOPLEVEL && to->res) {
                wl_toplevel_res_t *tl = (wl_toplevel_res_t *)to->res;
                tl->decoration_mode = mode;
                send_decoration_configure(s, slot, obj->id, mode);
                {
                    wl_object_t *so =
                        obj_find(&s->clients[slot], tl->surface_obj);
                    if (so && so->type == WL_OBJ_SURFACE && so->res)
                        (void)surface_update_window(
                            s, (wl_surface_res_t *)so->res);
                }
            }
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown decoration request");
        }
        return 0;
    }
    case WL_OBJ_GTK_SHELL: {
        if (msg->opcode == 0u) { /* get_gtk_surface */
            uint32_t id, surf_id, i;
            wl_object_t *so;
            wl_gtk_surface_res_t *gs = 0;
            if (read_new_id(s, slot, &r, &id) != 0 ||
                wl_get_u32(&r, &surf_id) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad get_gtk_surface arguments");
                return 0;
            }
            so = obj_find(&s->clients[slot], surf_id);
            if (!so || so->type != WL_OBJ_SURFACE || !so->res) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "invalid surface");
                return 0;
            }
            for (i = 0; i < WL_MAX_GTK_SURFACES; i++) {
                if (!s->gtk_surfaces[i].used) {
                    gs = &s->gtk_surfaces[i];
                    break;
                }
            }
            if (!gs) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_NO_MEMORY,
                             "no gtk_surface slots");
                return 0;
            }
            wl_memset(gs, 0, (uint32_t)sizeof(*gs));
            gs->used = 1;
            gs->client = slot;
            gs->obj_id = id;
            gs->surface_obj = surf_id;
            if (!obj_add(&s->clients[slot], id, WL_OBJ_GTK_SURFACE, gs)) {
                gs->used = 0;
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_OBJECT,
                             "no object slots");
                return 0;
            }
            send_gtk_configure(s, slot, id, 0);
        } else if (msg->opcode == 1u) { /* set_startup_id */
            char idbuf[64];
            if (wl_get_string(&r, idbuf, (uint32_t)sizeof(idbuf)) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad startup id");
                return 0;
            }
            copy_str(s->clients[slot].startup_id,
                     (uint32_t)sizeof(s->clients[slot].startup_id),
                     idbuf);
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown gtk_shell1 request");
        }
        return 0;
    }
    case WL_OBJ_GTK_SURFACE: {
        wl_gtk_surface_res_t *gs = (wl_gtk_surface_res_t *)obj->res;
        if (!gs || !gs->used)
            return 0;
        if (msg->opcode == 0u) { /* set_dbus_properties */
            char app_id[64], s1[64], s2[64], s3[64], s4[64], s5[64];
            if (wl_get_string(&r, app_id, (uint32_t)sizeof(app_id)) != 0 ||
                wl_get_string(&r, s1, (uint32_t)sizeof(s1)) != 0 ||
                wl_get_string(&r, s2, (uint32_t)sizeof(s2)) != 0 ||
                wl_get_string(&r, s3, (uint32_t)sizeof(s3)) != 0 ||
                wl_get_string(&r, s4, (uint32_t)sizeof(s4)) != 0 ||
                wl_get_string(&r, s5, (uint32_t)sizeof(s5)) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad dbus properties");
                return 0;
            }
            copy_str(gs->application_id,
                     (uint32_t)sizeof(gs->application_id), app_id);
        } else if (msg->opcode == 1u || msg->opcode == 2u) { /* modal */
            gs->modal = msg->opcode == 1u ? 1u : 0u;
            send_gtk_configure(s, slot, obj->id, gs->modal);
        } else if (msg->opcode >= 3u && msg->opcode <= 5u) {
            uint32_t obj_id;
            if (wl_get_u32(&r, &obj_id) != 0) {
                server_error(s, slot, obj->id,
                             WL_DISPLAY_ERROR_INVALID_METHOD,
                             "bad gtk_surface object argument");
                return 0;
            }
            if (msg->opcode == 3u)
                gs->app_menu_set = 1;
            else if (msg->opcode == 4u)
                gs->menubar_set = 1;
            else
                gs->titlebar_fixed = 1;
        } else {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unknown gtk_surface1 request");
        }
        return 0;
    }
    default:
        break;
    }
    return -2;
}

/* --- Incoming request handling ---------------------------------------- */

int wl_server_handle_bytes(wl_server_t *s, int slot, const uint8_t *data,
                           uint32_t len)
{
    uint32_t pos = 0;
    if (!s || !data || slot < 0 || slot >= WL_MAX_CLIENTS ||
        !s->clients[slot].used)
        return -1;
    while (pos < len) {
        wl_msg_t msg;
        uint32_t consumed = 0;
        wl_object_t *obj;
        int rc;
        if (wl_decode_message(data + pos, len - pos, &msg, &consumed) != 0) {
            server_error(s, slot, WL_DISPLAY_ID,
                         WL_DISPLAY_ERROR_INVALID_METHOD,
                         "malformed message");
            return -1;
        }
        pos += consumed;
        obj = obj_find(&s->clients[slot], msg.object);
        if (!obj) {
            server_error(s, slot, WL_DISPLAY_ID,
                         WL_DISPLAY_ERROR_INVALID_OBJECT,
                         "unknown object");
            continue;
        }
        rc = dispatch_request(s, slot, obj, &msg);
        if (rc == -2)
            rc = dispatch_request_ext(s, slot, obj, &msg);
        if (rc == -2) {
            server_error(s, slot, obj->id, WL_DISPLAY_ERROR_INVALID_METHOD,
                         "unsupported object");
            rc = 0;
        }
        if (rc < 0)
            return rc;
    }
    return 0;
}

/* --- Compositor-initiated events and input ---------------------------- */

int wl_server_send_ping(wl_server_t *s, int slot, uint32_t *serial_out)
{
    wl_client_slot_t *cl;
    uint32_t i, serial;
    wl_writer_t w;
    uint32_t st;
    if (!s || slot < 0 || slot >= WL_MAX_CLIENTS ||
        !s->clients[slot].used)
        return -1;
    cl = &s->clients[slot];
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        if (cl->objects[i].used &&
            cl->objects[i].type == WL_OBJ_XDG_WM_BASE)
            break;
    }
    if (i == WL_OBJECTS_PER_CLIENT)
        return -1;
    serial = s->next_serial++;
    cl->ping_serial = serial;
    if (ev_begin(s, slot, &w, cl->objects[i].id, 0u, &st) != 0)
        return -1;
    (void)wl_put_u32(&w, serial);
    ev_commit(s, slot, &w, st);
    if (serial_out)
        *serial_out = serial;
    return 0;
}

uint32_t wl_server_last_pong(const wl_server_t *s, int slot)
{
    if (!s || slot < 0 || slot >= WL_MAX_CLIENTS)
        return 0;
    return s->clients[slot].pong_serial;
}

int wl_server_send_close(wl_server_t *s, int slot, uint32_t toplevel_obj)
{
    wl_object_t *o;
    wl_writer_t w;
    uint32_t st;
    if (!s || slot < 0 || slot >= WL_MAX_CLIENTS ||
        !s->clients[slot].used)
        return -1;
    o = obj_find(&s->clients[slot], toplevel_obj);
    if (!o || o->type != WL_OBJ_XDG_TOPLEVEL)
        return -1;
    if (ev_begin(s, slot, &w, toplevel_obj, 1u, &st) != 0)
        return -1;
    ev_commit(s, slot, &w, st);
    return 0;
}

int wl_server_seat_key(wl_server_t *s, uint32_t time, uint32_t key,
                       uint32_t state)
{
    wl_client_slot_t *cl;
    uint32_t i, serial;
    if (!s || s->kb_focus_client < 0 ||
        s->kb_focus_client >= WL_MAX_CLIENTS)
        return 0;
    cl = &s->clients[s->kb_focus_client];
    if (!cl->used)
        return 0;
    serial = s->next_serial++;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        wl_writer_t w;
        uint32_t st;
        if (!cl->objects[i].used ||
            cl->objects[i].type != WL_OBJ_KEYBOARD)
            continue;
        if (ev_begin(s, s->kb_focus_client, &w, cl->objects[i].id, 3u,
                     &st) != 0)
            continue;
        (void)wl_put_u32(&w, serial);
        (void)wl_put_u32(&w, time);
        (void)wl_put_u32(&w, key);
        (void)wl_put_u32(&w, state);
        ev_commit(s, s->kb_focus_client, &w, st);
    }
    return 0;
}

int wl_server_seat_modifiers(wl_server_t *s, uint32_t depressed,
                             uint32_t latched, uint32_t locked,
                             uint32_t group)
{
    wl_client_slot_t *cl;
    uint32_t i, serial;
    if (!s || s->kb_focus_client < 0 ||
        s->kb_focus_client >= WL_MAX_CLIENTS)
        return 0;
    cl = &s->clients[s->kb_focus_client];
    if (!cl->used)
        return 0;
    serial = s->next_serial++;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        wl_writer_t w;
        uint32_t st;
        if (!cl->objects[i].used ||
            cl->objects[i].type != WL_OBJ_KEYBOARD)
            continue;
        if (ev_begin(s, s->kb_focus_client, &w, cl->objects[i].id, 4u,
                     &st) != 0)
            continue;
        (void)wl_put_u32(&w, serial);
        (void)wl_put_u32(&w, depressed);
        (void)wl_put_u32(&w, latched);
        (void)wl_put_u32(&w, locked);
        (void)wl_put_u32(&w, group);
        ev_commit(s, s->kb_focus_client, &w, st);
    }
    return 0;
}

int wl_server_surface_at(const wl_server_t *s, int32_t x, int32_t y,
                         int *slot_out, uint32_t *surface_obj_out)
{
    const wl_surface_res_t *best = 0;
    uint32_t i;
    if (!s)
        return 0;
    for (i = 0; i < WL_MAX_SURFACES; i++) {
        const wl_surface_res_t *surf = &s->surfaces[i];
        if (!surf->used || !surf->mapped)
            continue;
        if (x < surf->x || y < surf->y ||
            x >= surf->x + (int32_t)surf->width ||
            y >= surf->y + (int32_t)surf->height)
            continue;
        if (!best || surf->z_order > best->z_order)
            best = surf;
    }
    if (!best)
        return 0;
    if (slot_out)
        *slot_out = best->client;
    if (surface_obj_out)
        *surface_obj_out = best->obj_id;
    return 1;
}

static const wl_surface_res_t *find_surface_res(const wl_server_t *s,
                                                int slot, uint32_t obj)
{
    uint32_t i;
    for (i = 0; i < WL_MAX_SURFACES; i++) {
        if (s->surfaces[i].used && s->surfaces[i].client == slot &&
            s->surfaces[i].obj_id == obj)
            return &s->surfaces[i];
    }
    return 0;
}

int wl_server_pointer_motion(wl_server_t *s, uint32_t time, int32_t x,
                             int32_t y)
{
    int new_slot = -1;
    uint32_t new_obj = 0, i;
    int found;
    int32_t fx = 0, fy = 0;
    if (!s)
        return -1;
    s->ptr_x = x;
    s->ptr_y = y;
    found = wl_server_surface_at(s, x, y, &new_slot, &new_obj);
    if (!found) {
        new_slot = -1;
        new_obj = 0;
    }
    if (new_slot != s->ptr_focus_client ||
        new_obj != s->ptr_focus_surface) {
        pointer_clear_focus(s);
        if (found) {
            const wl_surface_res_t *surf =
                find_surface_res(s, new_slot, new_obj);
            wl_client_slot_t *cl = &s->clients[new_slot];
            uint32_t serial = s->next_serial++;
            if (surf) {
                fx = (x - surf->x) << 8;
                fy = (y - surf->y) << 8;
            }
            for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
                wl_writer_t w;
                uint32_t st;
                if (!cl->objects[i].used ||
                    cl->objects[i].type != WL_OBJ_POINTER)
                    continue;
                if (ev_begin(s, new_slot, &w, cl->objects[i].id, 0u,
                             &st) != 0)
                    continue;
                (void)wl_put_u32(&w, serial);
                (void)wl_put_u32(&w, new_obj);
                (void)wl_put_fixed(&w, fx);
                (void)wl_put_fixed(&w, fy);
                ev_commit(s, new_slot, &w, st);
            }
            s->ptr_focus_client = new_slot;
            s->ptr_focus_surface = new_obj;
        }
    }
    if (s->ptr_focus_client >= 0 && found) {
        const wl_surface_res_t *surf =
            find_surface_res(s, s->ptr_focus_client,
                             s->ptr_focus_surface);
        wl_client_slot_t *cl = &s->clients[s->ptr_focus_client];
        if (surf) {
            fx = (x - surf->x) << 8;
            fy = (y - surf->y) << 8;
        }
        for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
            wl_writer_t w;
            uint32_t st;
            if (!cl->objects[i].used ||
                cl->objects[i].type != WL_OBJ_POINTER)
                continue;
            if (ev_begin(s, s->ptr_focus_client, &w, cl->objects[i].id,
                         2u, &st) != 0)
                continue;
            (void)wl_put_u32(&w, time);
            (void)wl_put_fixed(&w, fx);
            (void)wl_put_fixed(&w, fy);
            ev_commit(s, s->ptr_focus_client, &w, st);
            if (ev_begin(s, s->ptr_focus_client, &w, cl->objects[i].id,
                         5u, &st) == 0)
                ev_commit(s, s->ptr_focus_client, &w, st);
        }
    }
    return 0;
}

int wl_server_pointer_button(wl_server_t *s, uint32_t time, uint32_t button,
                             uint32_t state)
{
    wl_client_slot_t *cl;
    uint32_t i, serial;
    if (!s || s->ptr_focus_client < 0 ||
        s->ptr_focus_client >= WL_MAX_CLIENTS)
        return 0;
    cl = &s->clients[s->ptr_focus_client];
    if (!cl->used)
        return 0;
    serial = s->next_serial++;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        wl_writer_t w;
        uint32_t st;
        if (!cl->objects[i].used ||
            cl->objects[i].type != WL_OBJ_POINTER)
            continue;
        if (ev_begin(s, s->ptr_focus_client, &w, cl->objects[i].id, 3u,
                     &st) != 0)
            continue;
        (void)wl_put_u32(&w, serial);
        (void)wl_put_u32(&w, time);
        (void)wl_put_u32(&w, button);
        (void)wl_put_u32(&w, state);
        ev_commit(s, s->ptr_focus_client, &w, st);
        if (ev_begin(s, s->ptr_focus_client, &w, cl->objects[i].id, 5u,
                     &st) == 0)
            ev_commit(s, s->ptr_focus_client, &w, st);
    }
    return 0;
}

int wl_server_pointer_axis(wl_server_t *s, uint32_t time, uint32_t axis,
                           int32_t value_fixed)
{
    wl_client_slot_t *cl;
    uint32_t i;
    if (!s || s->ptr_focus_client < 0 ||
        s->ptr_focus_client >= WL_MAX_CLIENTS)
        return 0;
    cl = &s->clients[s->ptr_focus_client];
    if (!cl->used)
        return 0;
    for (i = 0; i < WL_OBJECTS_PER_CLIENT; i++) {
        wl_writer_t w;
        uint32_t st;
        if (!cl->objects[i].used ||
            cl->objects[i].type != WL_OBJ_POINTER)
            continue;
        if (ev_begin(s, s->ptr_focus_client, &w, cl->objects[i].id, 4u,
                     &st) != 0)
            continue;
        (void)wl_put_u32(&w, time);
        (void)wl_put_u32(&w, axis);
        (void)wl_put_fixed(&w, value_fixed);
        ev_commit(s, s->ptr_focus_client, &w, st);
        if (ev_begin(s, s->ptr_focus_client, &w, cl->objects[i].id, 5u,
                     &st) == 0)
            ev_commit(s, s->ptr_focus_client, &w, st);
    }
    return 0;
}

/* --- Client-side helpers ---------------------------------------------- */

void wl_client_init(wl_client_state_t *c)
{
    if (!c)
        return;
    wl_memset(c, 0, (uint32_t)sizeof(*c));
    c->next_id = 2u;
    c->serial = 1u;
}

int wl_client_feed_events(wl_client_state_t *c, const uint8_t *data,
                          uint32_t len)
{
    if (!c || (len && !data) || len > WL_CLIENT_BUF_SIZE ||
        c->in_len > WL_CLIENT_BUF_SIZE - len)
        return -1;
    if (len)
        wl_memcpy(c->in + c->in_len, data, len);
    c->in_len += len;
    return 0;
}

int wl_client_dispatch(wl_client_state_t *c, wl_client_event_fn cb,
                       void *user)
{
    uint32_t pos = 0, i;
    if (!c)
        return -1;
    while (pos < c->in_len) {
        wl_msg_t msg;
        uint32_t consumed = 0;
        if (wl_decode_message(c->in + pos, c->in_len - pos, &msg,
                              &consumed) != 0)
            return -1;
        pos += consumed;
        if (cb)
            cb(user, &msg);
    }
    for (i = pos; i < c->in_len; i++)
        c->in[i - pos] = c->in[i];
    c->in_len -= pos;
    return 0;
}

int wl_loopback_submit(wl_server_t *s, wl_client_state_t *c, int slot)
{
    uint8_t tmp[WL_CLIENT_BUF_SIZE];
    if (!s || !c || slot < 0 || slot >= WL_MAX_CLIENTS)
        return -1;
    if (c->out_len) {
        int rc = wl_server_handle_bytes(s, slot, c->out, c->out_len);
        c->out_len = 0;
        if (rc != 0)
            return rc;
    }
    for (;;) {
        uint32_t n = wl_server_take_events(s, slot, tmp,
                                           (uint32_t)sizeof(tmp));
        if (n == 0)
            break;
        if (wl_client_feed_events(c, tmp, n) != 0)
            return -1;
    }
    return 0;
}

static int client_begin(wl_client_state_t *c, uint32_t object,
                        uint16_t opcode, wl_writer_t *w, uint32_t *start)
{
    if (!c || c->error || c->out_len > WL_CLIENT_BUF_SIZE)
        return -1;
    wl_writer_init(w, c->out + c->out_len, WL_CLIENT_BUF_SIZE - c->out_len);
    if (wl_msg_begin(w, object, opcode, start) != 0) {
        c->error = 1;
        return -1;
    }
    return 0;
}

static int client_end(wl_client_state_t *c, wl_writer_t *w, uint32_t start)
{
    if (wl_msg_end(w, start) != 0 || !wl_writer_ok(w)) {
        c->error = 1;
        return -1;
    }
    c->out_len += wl_writer_len(w);
    return 0;
}

static uint32_t client_alloc_id(wl_client_state_t *c)
{
    uint32_t id;
    if (!c)
        return 0;
    if (c->next_id < 2u)
        c->next_id = 2u;
    id = c->next_id++;
    if (c->next_id < 2u)
        c->next_id = 2u;
    return id;
}

uint32_t wl_client_sync(wl_client_state_t *c)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, WL_DISPLAY_ID, 0u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

uint32_t wl_client_get_registry(wl_client_state_t *c)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, WL_DISPLAY_ID, 1u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

uint32_t wl_client_registry_bind(wl_client_state_t *c, uint32_t registry,
                                 uint32_t name, const char *iface,
                                 uint32_t version)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, registry, 0u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, name);
    (void)wl_put_string(&w, iface);
    (void)wl_put_u32(&w, version);
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

uint32_t wl_client_compositor_create_surface(wl_client_state_t *c,
                                             uint32_t compositor)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, compositor, 0u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

uint32_t wl_client_compositor_create_region(wl_client_state_t *c,
                                            uint32_t compositor)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, compositor, 1u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

int wl_client_surface_destroy(wl_client_state_t *c, uint32_t surface)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, surface, 0u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

int wl_client_surface_attach(wl_client_state_t *c, uint32_t surface,
                             uint32_t buffer, int32_t x, int32_t y)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, surface, 1u, &w, &st) != 0)
        return -1;
    (void)wl_put_u32(&w, buffer);
    (void)wl_put_i32(&w, x);
    (void)wl_put_i32(&w, y);
    return client_end(c, &w, st);
}

int wl_client_surface_damage(wl_client_state_t *c, uint32_t surface,
                             int32_t x, int32_t y, int32_t w, int32_t h)
{
    uint32_t st;
    wl_writer_t wr;
    if (client_begin(c, surface, 2u, &wr, &st) != 0)
        return -1;
    (void)wl_put_i32(&wr, x);
    (void)wl_put_i32(&wr, y);
    (void)wl_put_i32(&wr, w);
    (void)wl_put_i32(&wr, h);
    return client_end(c, &wr, st);
}

int wl_client_surface_damage_buffer(wl_client_state_t *c, uint32_t surface,
                                    int32_t x, int32_t y, int32_t w,
                                    int32_t h)
{
    uint32_t st;
    wl_writer_t wr;
    if (client_begin(c, surface, 9u, &wr, &st) != 0)
        return -1;
    (void)wl_put_i32(&wr, x);
    (void)wl_put_i32(&wr, y);
    (void)wl_put_i32(&wr, w);
    (void)wl_put_i32(&wr, h);
    return client_end(c, &wr, st);
}

uint32_t wl_client_surface_frame(wl_client_state_t *c, uint32_t surface)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, surface, 3u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

int wl_client_surface_set_buffer_scale(wl_client_state_t *c, uint32_t surface,
                                       int32_t scale)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, surface, 8u, &w, &st) != 0)
        return -1;
    (void)wl_put_i32(&w, scale);
    return client_end(c, &w, st);
}

int wl_client_surface_set_buffer_transform(wl_client_state_t *c,
                                           uint32_t surface, int32_t xform)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, surface, 7u, &w, &st) != 0)
        return -1;
    (void)wl_put_i32(&w, xform);
    return client_end(c, &w, st);
}

int wl_client_surface_commit(wl_client_state_t *c, uint32_t surface)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, surface, 6u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

uint32_t wl_client_shm_create_pool(wl_client_state_t *c, uint32_t shm,
                                   int32_t shmid, int32_t size)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, shm, 0u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    (void)wl_put_fd(&w, shmid);
    (void)wl_put_i32(&w, size);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

uint32_t wl_client_shm_pool_create_buffer(wl_client_state_t *c,
                                          uint32_t pool, int32_t offset,
                                          int32_t width, int32_t height,
                                          int32_t stride, uint32_t format)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, pool, 0u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    (void)wl_put_i32(&w, offset);
    (void)wl_put_i32(&w, width);
    (void)wl_put_i32(&w, height);
    (void)wl_put_i32(&w, stride);
    (void)wl_put_u32(&w, format);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

int wl_client_shm_pool_destroy(wl_client_state_t *c, uint32_t pool)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, pool, 1u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

int wl_client_shm_pool_resize(wl_client_state_t *c, uint32_t pool,
                              int32_t size)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, pool, 2u, &w, &st) != 0)
        return -1;
    (void)wl_put_i32(&w, size);
    return client_end(c, &w, st);
}

int wl_client_buffer_destroy(wl_client_state_t *c, uint32_t buffer)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, buffer, 0u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

static uint32_t client_seat_get(wl_client_state_t *c, uint32_t seat,
                                uint16_t opcode)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, seat, opcode, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

uint32_t wl_client_seat_get_pointer(wl_client_state_t *c, uint32_t seat)
{
    return client_seat_get(c, seat, 0u);
}

uint32_t wl_client_seat_get_keyboard(wl_client_state_t *c, uint32_t seat)
{
    return client_seat_get(c, seat, 1u);
}

uint32_t wl_client_seat_get_touch(wl_client_state_t *c, uint32_t seat)
{
    return client_seat_get(c, seat, 2u);
}

int wl_client_seat_release(wl_client_state_t *c, uint32_t seat)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, seat, 3u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

uint32_t wl_client_xdg_wm_base_get_xdg_surface(wl_client_state_t *c,
                                               uint32_t wm_base,
                                               uint32_t surface)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, wm_base, 2u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    (void)wl_put_u32(&w, surface);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

uint32_t wl_client_xdg_wm_base_create_positioner(wl_client_state_t *c,
                                                  uint32_t wm_base)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, wm_base, 1u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

int wl_client_xdg_wm_base_pong(wl_client_state_t *c, uint32_t wm_base,
                               uint32_t serial)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, wm_base, 3u, &w, &st) != 0)
        return -1;
    (void)wl_put_u32(&w, serial);
    return client_end(c, &w, st);
}

int wl_client_xdg_wm_base_destroy(wl_client_state_t *c, uint32_t wm_base)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, wm_base, 0u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

uint32_t wl_client_xdg_surface_get_toplevel(wl_client_state_t *c,
                                            uint32_t xdg_surface)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, xdg_surface, 1u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

int wl_client_xdg_surface_ack_configure(wl_client_state_t *c,
                                        uint32_t xdg_surface,
                                        uint32_t serial)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, xdg_surface, 4u, &w, &st) != 0)
        return -1;
    (void)wl_put_u32(&w, serial);
    return client_end(c, &w, st);
}

int wl_client_xdg_surface_set_window_geometry(wl_client_state_t *c,
                                              uint32_t xdg_surface,
                                              int32_t x, int32_t y, int32_t w,
                                              int32_t h)
{
    uint32_t st;
    wl_writer_t wr;
    if (client_begin(c, xdg_surface, 3u, &wr, &st) != 0)
        return -1;
    (void)wl_put_i32(&wr, x);
    (void)wl_put_i32(&wr, y);
    (void)wl_put_i32(&wr, w);
    (void)wl_put_i32(&wr, h);
    return client_end(c, &wr, st);
}

int wl_client_xdg_surface_destroy(wl_client_state_t *c, uint32_t xdg_surface)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, xdg_surface, 0u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

int wl_client_xdg_toplevel_set_title(wl_client_state_t *c, uint32_t toplevel,
                                     const char *title)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, toplevel, 2u, &w, &st) != 0)
        return -1;
    (void)wl_put_string(&w, title ? title : "");
    return client_end(c, &w, st);
}

int wl_client_xdg_toplevel_set_app_id(wl_client_state_t *c, uint32_t toplevel,
                                      const char *app_id)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, toplevel, 3u, &w, &st) != 0)
        return -1;
    (void)wl_put_string(&w, app_id ? app_id : "");
    return client_end(c, &w, st);
}

int wl_client_xdg_toplevel_set_parent(wl_client_state_t *c, uint32_t toplevel,
                                      uint32_t parent)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, toplevel, 1u, &w, &st) != 0)
        return -1;
    (void)wl_put_u32(&w, parent);
    return client_end(c, &w, st);
}

static int client_toplevel_simple(wl_client_state_t *c, uint32_t toplevel,
                                  uint16_t opcode)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, toplevel, opcode, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

int wl_client_xdg_toplevel_set_maximized(wl_client_state_t *c,
                                         uint32_t toplevel)
{
    return client_toplevel_simple(c, toplevel, 9u);
}

int wl_client_xdg_toplevel_unset_maximized(wl_client_state_t *c,
                                           uint32_t toplevel)
{
    return client_toplevel_simple(c, toplevel, 10u);
}

int wl_client_xdg_toplevel_set_fullscreen(wl_client_state_t *c,
                                          uint32_t toplevel)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, toplevel, 11u, &w, &st) != 0)
        return -1;
    (void)wl_put_u32(&w, 0u);
    return client_end(c, &w, st);
}

int wl_client_xdg_toplevel_unset_fullscreen(wl_client_state_t *c,
                                            uint32_t toplevel)
{
    return client_toplevel_simple(c, toplevel, 12u);
}

int wl_client_xdg_toplevel_set_minimized(wl_client_state_t *c,
                                         uint32_t toplevel)
{
    return client_toplevel_simple(c, toplevel, 13u);
}

int wl_client_xdg_toplevel_destroy(wl_client_state_t *c, uint32_t toplevel)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, toplevel, 0u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

int wl_client_drm_authenticate(wl_client_state_t *c, uint32_t drm,
                               uint32_t drm_id)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, drm, 0u, &w, &st) != 0)
        return -1;
    (void)wl_put_u32(&w, drm_id);
    return client_end(c, &w, st);
}

uint32_t wl_client_drm_create_buffer(wl_client_state_t *c, uint32_t drm,
                                     uint32_t name, int32_t width,
                                     int32_t height, int32_t stride,
                                     uint32_t format)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, drm, 1u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    (void)wl_put_u32(&w, name);
    (void)wl_put_i32(&w, width);
    (void)wl_put_i32(&w, height);
    (void)wl_put_i32(&w, stride);
    (void)wl_put_u32(&w, format);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

uint32_t wl_client_decoration_get_toplevel_decoration(wl_client_state_t *c,
                                                      uint32_t manager,
                                                      uint32_t toplevel)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, manager, 1u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    (void)wl_put_u32(&w, toplevel);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

int wl_client_decoration_set_mode(wl_client_state_t *c, uint32_t decoration,
                                  uint32_t mode)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, decoration, 1u, &w, &st) != 0)
        return -1;
    (void)wl_put_u32(&w, mode);
    return client_end(c, &w, st);
}

int wl_client_decoration_destroy(wl_client_state_t *c, uint32_t decoration)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, decoration, 0u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}

uint32_t wl_client_gtk_get_gtk_surface(wl_client_state_t *c, uint32_t shell,
                                       uint32_t surface)
{
    uint32_t id = client_alloc_id(c), st;
    wl_writer_t w;
    if (!id || client_begin(c, shell, 0u, &w, &st) != 0)
        return 0;
    (void)wl_put_u32(&w, id);
    (void)wl_put_u32(&w, surface);
    if (client_end(c, &w, st) != 0)
        return 0;
    return id;
}

int wl_client_gtk_set_startup_id(wl_client_state_t *c, uint32_t shell,
                                 const char *startup_id)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, shell, 1u, &w, &st) != 0)
        return -1;
    (void)wl_put_string(&w, startup_id ? startup_id : "");
    return client_end(c, &w, st);
}

int wl_client_gtk_surface_set_dbus_properties(wl_client_state_t *c,
                                              uint32_t gtk_surface,
                                              const char *application_id,
                                              const char *app_menu,
                                              const char *menubar,
                                              const char *window_path,
                                              const char *app_path,
                                              const char *bus_name)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, gtk_surface, 0u, &w, &st) != 0)
        return -1;
    (void)wl_put_string(&w, application_id ? application_id : "");
    (void)wl_put_string(&w, app_menu ? app_menu : "");
    (void)wl_put_string(&w, menubar ? menubar : "");
    (void)wl_put_string(&w, window_path ? window_path : "");
    (void)wl_put_string(&w, app_path ? app_path : "");
    (void)wl_put_string(&w, bus_name ? bus_name : "");
    return client_end(c, &w, st);
}

int wl_client_gtk_surface_set_modal(wl_client_state_t *c,
                                    uint32_t gtk_surface, int modal)
{
    uint32_t st;
    wl_writer_t w;
    if (client_begin(c, gtk_surface, modal ? 1u : 2u, &w, &st) != 0)
        return -1;
    return client_end(c, &w, st);
}
