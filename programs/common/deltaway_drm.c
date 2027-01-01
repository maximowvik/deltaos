/* deltaway_drm.c — интеграция Wayland-слоя с DRM/WM-композитором и
 * вводом DeltaOS (TODO 4.2.1/4.2.2). Реализует wl_server_ops_t на
 * syscall-ах delta_drm_* / delta_shm_* и опрос клавиатуры/мыши. */

#include "libdelta.h"
#include "deltaway.h"
#include "drivers/gpu/delta_fmt.h"
#include "deltagfx.h"

static void copy_title(char *dst, uint32_t cap, const char *src)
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

/* Копирует пиксели из SHM-буфера (ARGB8888/XRGB8888, little-endian,
 * память B,G,R,A) в VRAM-буфер DRM через Graphics API (dgx_blit) с учётом
 * его формата (BGR/RGB). Прямой записи в маппинг VRAM нет. */
static void copy_rows(const uint8_t *src, uint32_t src_stride,
                      uint32_t src_offset, uint32_t width, uint32_t height,
                      uint8_t *dst, uint32_t dst_pitch, uint32_t dst_format)
{
    dgx_surface_t ssrc, sdst;
    dgx_rect_t r = { 0, 0, width, height };
    uint32_t fmt;

    if (!src || !dst || width == 0u || height == 0u)
        return;
    fmt = (dst_format == DELTA_FMT_XBGR8888_LE) ? DGX_FMT_XBGR8888
                                                : DGX_FMT_XRGB8888;
    if (dgx_surface_init(&ssrc, (uint8_t *)(uintptr_t)(src + src_offset),
                         width, height, src_stride, DGX_FMT_ARGB8888, 0)
            != DGX_OK)
        return;
    if (dgx_surface_init(&sdst, dst, width, height, dst_pitch, fmt, 0)
            != DGX_OK)
        return;
    dgx_blit(&sdst, &ssrc, r, r);
}

static int backend_shm_validate(void *ctx, uint32_t shmid, uint32_t size)
{
    void *p;
    (void)ctx;
    if (shmid == 0 || size == 0)
        return -1;
    p = delta_shm_attach((int)shmid);
    if (!p)
        return -1;
    (void)delta_shm_detach(p);
    return 0;
}

static int backend_shm_to_fb(void *ctx, uint32_t shmid, uint32_t size,
                             uint32_t offset, uint32_t width, uint32_t height,
                             uint32_t stride, uint32_t format, uint32_t *fb_out)
{
    wl_drm_backend_t *b = (wl_drm_backend_t *)ctx;
    void *src;
    void *map;
    struct sys_drm_fb_info fi;
    uint32_t fb = 0;

    (void)format;
    if (!b || !fb_out || width == 0 || height == 0)
        return -1;
    if ((uint64_t)offset + (uint64_t)stride * height > (uint64_t)size)
        return -1;
    src = delta_shm_attach((int)shmid);
    if (!src)
        return -1;
    if (delta_drm_fb_create(b->card, b->width, b->height, 32, b->format,
                            &fb) != 0) {
        (void)delta_shm_detach(src);
        return -1;
    }
    map = delta_drm_fb_map(b->card, fb);
    if (!map) {
        (void)delta_drm_fb_destroy(b->card, fb);
        (void)delta_shm_detach(src);
        return -1;
    }
    if (delta_drm_fb_info(b->card, fb, &fi) != 1) {
        (void)delta_drm_fb_unmap(b->card, fb, map);
        (void)delta_drm_fb_destroy(b->card, fb);
        (void)delta_shm_detach(src);
        return -1;
    }
    copy_rows((const uint8_t *)src, stride, offset, width, height,
              (uint8_t *)map, fi.pitch, b->format);
    (void)delta_drm_fb_unmap(b->card, fb, map);
    (void)delta_shm_detach(src);
    *fb_out = fb;
    return 0;
}

static int backend_shm_refresh(void *ctx, uint32_t fb_id, uint32_t shmid,
                               uint32_t size, uint32_t offset, uint32_t width,
                               uint32_t height, uint32_t stride,
                               uint32_t format)
{
    wl_drm_backend_t *b = (wl_drm_backend_t *)ctx;
    void *src;
    void *map;
    struct sys_drm_fb_info fi;

    (void)size;
    (void)format;
    if (!b || width == 0 || height == 0)
        return -1;
    src = delta_shm_attach((int)shmid);
    if (!src)
        return -1;
    map = delta_drm_fb_map(b->card, fb_id);
    if (!map) {
        (void)delta_shm_detach(src);
        return -1;
    }
    if (delta_drm_fb_info(b->card, fb_id, &fi) != 1) {
        (void)delta_drm_fb_unmap(b->card, fb_id, map);
        (void)delta_shm_detach(src);
        return -1;
    }
    copy_rows((const uint8_t *)src, stride, offset, width, height,
              (uint8_t *)map, fi.pitch, b->format);
    (void)delta_drm_fb_unmap(b->card, fb_id, map);
    (void)delta_shm_detach(src);
    return 0;
}

static int backend_fb_destroy(void *ctx, uint32_t fb_id)
{
    wl_drm_backend_t *b = (wl_drm_backend_t *)ctx;
    if (!b)
        return -1;
    return delta_drm_fb_destroy(b->card, fb_id) == 0 ? 0 : -1;
}

static int backend_drm_fb_check(void *ctx, uint32_t fb_id, uint32_t *width_out,
                                uint32_t *height_out, uint32_t *format_out)
{
    wl_drm_backend_t *b = (wl_drm_backend_t *)ctx;
    struct sys_drm_fb_info fi;
    if (!b || fb_id <= 1u)
        return -1;
    if (delta_drm_fb_info(b->card, fb_id, &fi) != 1)
        return -1;
    if (width_out)
        *width_out = fi.width;
    if (height_out)
        *height_out = fi.height;
    if (format_out)
        *format_out = fi.format;
    return 0;
}

static void build_win_req(wl_drm_backend_t *b, const wl_win_desc_t *desc,
                          struct sys_drm_win_req *req)
{
    uint32_t flags = 0;

    delta_drm_win_req_default(req, desc->fb_id);
    req->x = desc->x;
    req->y = desc->y;
    req->w = desc->w;
    req->h = desc->h;
    req->src_x = 0;
    req->src_y = 0;
    req->src_w = desc->w;
    req->src_h = desc->h;
    req->decor_color = 0x003A6EA5u;
    copy_title(req->title, DRM_WIN_TITLE_MAX, desc->title);
    if (desc->decorated)
        flags |= DRM_WIN_F_DECORATED;
    if (desc->fullscreen) {
        struct sys_drm_fb_info fi;
        if (delta_drm_fb_info(b->card, desc->fb_id, &fi) == 1 &&
            fi.width == b->width && fi.height == b->height &&
            fi.format == b->format)
            flags |= DRM_WIN_F_FULLSCREEN;
    }
    req->flags = flags;
}

static int backend_win_create(void *ctx, const wl_win_desc_t *desc,
                              uint32_t *win_id_out)
{
    wl_drm_backend_t *b = (wl_drm_backend_t *)ctx;
    struct sys_drm_win_req req;
    int id;
    if (!b || !desc || !win_id_out)
        return -1;
    build_win_req(b, desc, &req);
    id = delta_drm_win_create(&req);
    if (id <= 0)
        return -1;
    *win_id_out = (uint32_t)id;
    return 0;
}

static int backend_win_set(void *ctx, uint32_t win_id, const wl_win_desc_t *desc)
{
    wl_drm_backend_t *b = (wl_drm_backend_t *)ctx;
    struct sys_drm_win_req req;
    if (!b || !desc)
        return -1;
    build_win_req(b, desc, &req);
    return delta_drm_win_set_attr(win_id, &req) == 0 ? 0 : -1;
}

static int backend_win_destroy(void *ctx, uint32_t win_id)
{
    (void)ctx;
    return delta_drm_win_destroy(win_id) == 0 ? 0 : -1;
}

static int backend_win_raise(void *ctx, uint32_t win_id)
{
    (void)ctx;
    return delta_drm_win_zorder(win_id, DRM_ZOP_TOP, 0) == 0 ? 0 : -1;
}

static int backend_compose(void *ctx, uint32_t frame)
{
    (void)ctx;
    return delta_drm_win_compose(frame) == 0 ? 0 : -1;
}

int wl_drm_backend_init(wl_drm_backend_t *b, wl_server_t *s)
{
    struct sys_drm_info info;
    wl_server_ops_t ops;

    if (!b || !s)
        return -1;
    if (delta_drm_info(0, &info) != 1)
        return -1;
    b->card = 0;
    b->format = info.format;
    b->width = info.width;
    b->height = info.height;
    b->next_x = 24;
    b->next_y = 24;
    ops.ctx = b;
    ops.shm_validate = backend_shm_validate;
    ops.shm_to_fb = backend_shm_to_fb;
    ops.shm_refresh = backend_shm_refresh;
    ops.fb_destroy = backend_fb_destroy;
    ops.drm_fb_check = backend_drm_fb_check;
    ops.win_create = backend_win_create;
    ops.win_set = backend_win_set;
    ops.win_destroy = backend_win_destroy;
    ops.win_raise = backend_win_raise;
    ops.compose = backend_compose;
    wl_server_init(s, &ops);
    return 0;
}

/* --- Input: клавиатура/мышь DeltaOS -> события Wayland ------------- */

uint32_t wl_evdev_key_from_delta(int key)
{
    if (key >= 'a' && key <= 'z')
        return 30u + (uint32_t)(key - 'a');
    if (key >= 'A' && key <= 'Z')
        return 30u + (uint32_t)(key - 'A');
    if (key >= '1' && key <= '9')
        return 2u + (uint32_t)(key - '1');
    if (key == '0')
        return 11u;
    switch (key) {
    case ' ':  return WL_KEY_SPACE;
    case '\n':
    case '\r': return WL_KEY_ENTER;
    case '\b':
    case 0x7F: return WL_KEY_BACKSPACE;
    case '\t': return WL_KEY_TAB;
    case 27:   return WL_KEY_ESC;
    case KEY_UP:    return 103u;
    case KEY_DOWN:  return 108u;
    case KEY_LEFT:  return 105u;
    case KEY_RIGHT: return 106u;
    case KEY_HOME:  return 102u;
    case KEY_END:   return 107u;
    case KEY_PGUP:  return 104u;
    case KEY_PGDN:  return 109u;
    case KEY_INS:   return 110u;
    case KEY_DEL:   return 111u;
    case KEY_F1:    return 59u;
    case KEY_F2:    return 60u;
    case KEY_F3:    return 61u;
    case KEY_F4:    return 62u;
    case KEY_F5:    return 63u;
    case KEY_F6:    return 64u;
    case KEY_F7:    return 65u;
    case KEY_F8:    return 66u;
    case KEY_F9:    return 67u;
    case KEY_F10:   return 68u;
    case KEY_F11:   return 87u;
    case KEY_F12:   return 88u;
    default:
        return 0;
    }
}

void wl_input_state_init(wl_input_state_t *in)
{
    if (!in)
        return;
    for (uint32_t i = 0; i < sizeof(*in); i++)
        ((uint8_t *)in)[i] = 0;
    in->have_last = 0;
}

void wl_server_poll_input(wl_server_t *s, wl_input_state_t *in)
{
    struct sys_mouse_info mi;
    uint32_t time, old_buttons, changed, btn;

    if (!s || !in)
        return;
    time = delta_uptime_ms();
    if (delta_mouse_state(&mi) == 1) {
        if (!in->have_last || mi.x != in->last.x ||
            mi.y != in->last.y) {
            (void)wl_server_pointer_motion(s, time, mi.x, mi.y);
        }
        old_buttons = in->have_last ? in->last.buttons : 0u;
        changed = old_buttons ^ mi.buttons;
        if (changed & 1u) {
            btn = WL_BTN_LEFT;
            (void)wl_server_pointer_button(
                s, time, btn,
                (mi.buttons & 1u) ? WL_POINTER_BUTTON_STATE_PRESSED
                                  : WL_POINTER_BUTTON_STATE_RELEASED);
        }
        if (changed & 2u) {
            btn = WL_BTN_RIGHT;
            (void)wl_server_pointer_button(
                s, time, btn,
                (mi.buttons & 2u) ? WL_POINTER_BUTTON_STATE_PRESSED
                                  : WL_POINTER_BUTTON_STATE_RELEASED);
        }
        if (changed & 4u) {
            btn = WL_BTN_MIDDLE;
            (void)wl_server_pointer_button(
                s, time, btn,
                (mi.buttons & 4u) ? WL_POINTER_BUTTON_STATE_PRESSED
                                  : WL_POINTER_BUTTON_STATE_RELEASED);
        }
        in->last.x = mi.x;
        in->last.y = mi.y;
        in->last.buttons = mi.buttons;
        in->last.packets = mi.packets;
        in->have_last = 1;
    }
    for (;;) {
        int key = keyboard_poll_key();
        uint32_t code, mods, depressed, locked;
        if (key == 0)
            break;
        code = wl_evdev_key_from_delta(key);
        if (code == 0u)
            continue;
        mods = keyboard_mods();
        depressed = (((mods & MOD_CTRL) ? 4u : 0u) |
                     ((mods & MOD_SHIFT) ? 1u : 0u));
        locked = (mods & MOD_CAPS) ? 2u : 0u;
        (void)wl_server_seat_modifiers(s, depressed, 0, locked, 0);
        (void)wl_server_seat_key(s, time, code,
                                 WL_KEYBOARD_KEY_STATE_PRESSED);
        (void)wl_server_seat_key(s, time, code,
                                 WL_KEYBOARD_KEY_STATE_RELEASED);
    }
}
