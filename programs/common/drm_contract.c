/* programs/common/drm_contract.c — software-реализация единого контракта
 * DRM/KMS (GFX-008). Host-тестируемая модель без syscall-ов: проверяет
 * версию API/capabilities, владельца экрана, создание/маппинг/удаление
 * буферов, set mode, commit и очередь событий. */

#include "drm_contract.h"

#include <string.h>

static void drmc_copy_name(char *dst, uint32_t cap, const char *src)
{
    uint32_t i = 0u;

    if (!dst || cap == 0u)
        return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static drmc_fb_slot_t *drmc_find_fb(drmc_dev_t *dev, uint32_t id)
{
    uint32_t i;

    if (!dev || id == 0u)
        return 0;
    for (i = 0u; i < DRMC_MAX_FBS; i++) {
        if (dev->fbs[i].in_use && dev->fbs[i].id == id)
            return &dev->fbs[i];
    }
    return 0;
}

static int drmc_id_in_use(const drmc_dev_t *dev, uint32_t id)
{
    uint32_t i;

    if (!dev || id == 0u)
        return 0;
    for (i = 0u; i < DRMC_MAX_FBS; i++) {
        if (dev->fbs[i].in_use && dev->fbs[i].id == id)
            return 1;
    }
    return 0;
}

static void drmc_push_event(drmc_dev_t *dev, uint32_t type, uint32_t fb_id,
                            uint32_t width, uint32_t height, uint32_t bpp,
                            int32_t pid, int32_t status)
{
    drmc_event_t *ev;

    if (dev->ev_count >= DRMC_MAX_EVENTS) {
        dev->events_dropped++;
        return;
    }
    ev = &dev->events[dev->ev_tail];
    memset(ev, 0, sizeof(*ev));
    ev->type = type;
    ev->seq = ++dev->ev_seq;
    ev->fb_id = fb_id;
    ev->width = width;
    ev->height = height;
    ev->bpp = bpp;
    ev->pid = pid;
    ev->status = status;
    dev->ev_tail = (dev->ev_tail + 1u) % DRMC_MAX_EVENTS;
    dev->ev_count++;
}

uint32_t drmc_abi_version(void)
{
    return DRMC_ABI_VERSION;
}

const char *drmc_error_name(int code)
{
    switch (code) {
    case DRMC_OK: return "OK";
    case DRMC_ERR_INVALID: return "INVALID";
    case DRMC_ERR_ABI: return "ABI";
    case DRMC_ERR_CAP: return "CAP";
    case DRMC_ERR_FORMAT: return "FORMAT";
    case DRMC_ERR_PITCH: return "PITCH";
    case DRMC_ERR_SIZE: return "SIZE";
    case DRMC_ERR_PERM: return "PERM";
    case DRMC_ERR_NOENT: return "NOENT";
    case DRMC_ERR_BUSY: return "BUSY";
    case DRMC_ERR_NOMEM: return "NOMEM";
    case DRMC_ERR_MODE: return "MODE";
    case DRMC_ERR_STATE: return "STATE";
    default: return "?";
    }
}

int drmc_init(drmc_dev_t *dev, uint8_t *vram, uint32_t vram_size,
              uint32_t caps, uint32_t max_width, uint32_t max_height)
{
    if (!dev || !vram || vram_size == 0u || max_width == 0u ||
        max_height == 0u)
        return DRMC_ERR_INVALID;
    if (max_width > DRMC_MAX_DIM || max_height > DRMC_MAX_DIM)
        return DRMC_ERR_SIZE;
    if ((caps & ~DRMC_CAP_ALL) != 0u)
        return DRMC_ERR_INVALID;
    memset(dev, 0, sizeof(*dev));
    dev->vram = vram;
    dev->vram_size = vram_size;
    delta_vram_init(&dev->alloc, vram_size);
    dev->caps = caps;
    dev->max_width = max_width;
    dev->max_height = max_height;
    dev->next_fb_id = 1u;
    return DRMC_OK;
}

int drmc_query_caps(const drmc_dev_t *dev, const drmc_caps_req_t *req,
                    drmc_caps_info_t *out)
{
    if (!dev || !req || !out)
        return DRMC_ERR_INVALID;
    if (req->abi_version != DRMC_ABI_VERSION)
        return DRMC_ERR_ABI;
    if ((req->required & ~DRMC_CAP_ALL) != 0u ||
        (req->required & ~dev->caps) != 0u)
        return DRMC_ERR_CAP;
    memset(out, 0, sizeof(*out));
    out->abi_version = DRMC_ABI_VERSION;
    out->caps = dev->caps;
    out->max_width = dev->max_width;
    out->max_height = dev->max_height;
    out->vram_size = dev->vram_size;
    out->formats = DRMC_FORMAT_MASK;
    out->mode_count = dev->mode_count;
    return DRMC_OK;
}

int drmc_mode_add(drmc_dev_t *dev, const drmc_mode_t *m)
{
    uint32_t i, bytes_per_px, min_pitch, pitch;
    uint64_t p64;

    if (!dev || !m)
        return DRMC_ERR_INVALID;
    if (m->width == 0u || m->height == 0u)
        return DRMC_ERR_INVALID;
    if (m->width > dev->max_width || m->height > dev->max_height ||
        m->width > DRMC_MAX_DIM || m->height > DRMC_MAX_DIM)
        return DRMC_ERR_SIZE;
    if (m->bpp != 16u && m->bpp != 24u && m->bpp != 32u)
        return DRMC_ERR_MODE;
    if ((m->flags & ~DRM_MODE_PREFERRED) != 0u)
        return DRMC_ERR_INVALID;
    bytes_per_px = m->bpp / 8u;
    p64 = (uint64_t)m->width * bytes_per_px;
    if (p64 > 0xFFFFFFFFu)
        return DRMC_ERR_SIZE;
    min_pitch = (uint32_t)p64;
    pitch = m->pitch;
    if (pitch == 0u)
        pitch = (min_pitch + 3u) & ~3u;
    if (pitch < min_pitch)
        return DRMC_ERR_PITCH;
    if ((pitch % bytes_per_px) != 0u || pitch > DRMC_MAX_PITCH)
        return DRMC_ERR_PITCH;
    for (i = 0u; i < dev->mode_count; i++) {
        if (dev->modes[i].width == m->width &&
            dev->modes[i].height == m->height &&
            dev->modes[i].bpp == m->bpp)
            return DRMC_ERR_BUSY;
    }
    if (dev->mode_count >= DRMC_MAX_MODES)
        return DRMC_ERR_NOMEM;
    dev->modes[dev->mode_count].width = m->width;
    dev->modes[dev->mode_count].height = m->height;
    dev->modes[dev->mode_count].bpp = m->bpp;
    dev->modes[dev->mode_count].pitch = pitch;
    dev->modes[dev->mode_count].refresh = m->refresh;
    dev->modes[dev->mode_count].flags = m->flags;
    dev->mode_count++;
    return DRMC_OK;
}

int drmc_set_mode(drmc_dev_t *dev, int32_t pid, uint32_t width,
                  uint32_t height, uint32_t bpp)
{
    uint32_t i;
    const drmc_mode_t *sel = 0;

    if (!dev || pid <= 0 || width == 0u || height == 0u)
        return DRMC_ERR_INVALID;
    if ((dev->caps & DRMC_CAP_MODESET) == 0u)
        return DRMC_ERR_CAP;
    if (dev->screen_owner != pid)
        return DRMC_ERR_PERM;
    for (i = 0u; i < dev->mode_count; i++) {
        if (dev->modes[i].width == width &&
            dev->modes[i].height == height &&
            (bpp == 0u || dev->modes[i].bpp == bpp)) {
            sel = &dev->modes[i];
            break;
        }
    }
    if (!sel)
        return DRMC_ERR_MODE;
    if (dev->cur_fb != 0u &&
        (dev->cur_width != sel->width || dev->cur_height != sel->height ||
         dev->cur_bpp != sel->bpp)) {
        dev->cur_fb = 0u;
    }
    dev->cur_width = sel->width;
    dev->cur_height = sel->height;
    dev->cur_bpp = sel->bpp;
    dev->cur_pitch = sel->pitch;
    dev->mode_set = 1u;
    dev->mode_sets++;
    drmc_push_event(dev, DRMC_EVT_MODE_SET, 0u, sel->width, sel->height,
                    sel->bpp, pid, 0);
    return DRMC_OK;
}

int drmc_screen_claim(drmc_dev_t *dev, int32_t pid, const char *name)
{
    if (!dev || pid <= 0 || !name || name[0] == '\0')
        return DRMC_ERR_INVALID;
    if (dev->screen_owner == pid) {
        drmc_copy_name(dev->owner_name, DRM_LEASE_OWNER_MAX, name);
        return DRMC_OK;
    }
    if (dev->screen_owner != 0)
        return DRMC_ERR_BUSY;
    dev->screen_owner = pid;
    drmc_copy_name(dev->owner_name, DRM_LEASE_OWNER_MAX, name);
    drmc_push_event(dev, DRMC_EVT_OWNER_SET, 0u, 0u, 0u, 0u, pid, 0);
    return DRMC_OK;
}

int drmc_screen_release(drmc_dev_t *dev, int32_t pid)
{
    uint32_t i;

    if (!dev || pid <= 0)
        return DRMC_ERR_INVALID;
    if (dev->screen_owner != pid)
        return DRMC_ERR_PERM;
    for (i = 0u; i < DRMC_MAX_FBS; i++) {
        if (dev->fbs[i].in_use && dev->fbs[i].owner_pid == pid) {
            delta_vram_free(&dev->alloc, dev->fbs[i].offset,
                            dev->fbs[i].size);
            memset(&dev->fbs[i], 0, sizeof(dev->fbs[i]));
        }
    }
    dev->cur_fb = 0u;
    dev->screen_owner = 0;
    dev->owner_name[0] = '\0';
    drmc_push_event(dev, DRMC_EVT_OWNER_RELEASED, 0u, 0u, 0u, 0u, pid, 0);
    return DRMC_OK;
}

int32_t drmc_screen_owner(const drmc_dev_t *dev)
{
    return dev ? dev->screen_owner : 0;
}

int drmc_fb_create(drmc_dev_t *dev, int32_t pid, const drmc_fb_req_t *req,
                   uint32_t *id_out)
{
    uint32_t fmt, bpp, bytes_per_px, min_pitch, pitch, allowed;
    uint32_t vis, i, slot_idx = DRMC_MAX_FBS, offset = 0u, id;
    uint64_t size64;
    drmc_fb_req_t r;

    if (!dev || !req || !id_out || pid <= 0)
        return DRMC_ERR_INVALID;
    if (dev->screen_owner != pid)
        return DRMC_ERR_PERM;
    r = *req;
    fmt = r.format;
    if (!delta_fmt_valid(fmt) || (DRMC_FORMAT_MASK & (1u << fmt)) == 0u)
        return DRMC_ERR_FORMAT;
    bpp = delta_fmt_bpp(fmt);
    if (r.bpp != 0u && r.bpp != bpp)
        return DRMC_ERR_FORMAT;
    bytes_per_px = delta_fmt_bytes_per_px(fmt);
    if (bytes_per_px == 0u)
        return DRMC_ERR_FORMAT;
    if (r.width == 0u || r.height == 0u)
        return DRMC_ERR_INVALID;
    if (r.width > dev->max_width || r.height > dev->max_height ||
        r.width > DRMC_MAX_DIM || r.height > DRMC_MAX_DIM)
        return DRMC_ERR_SIZE;
    allowed = DRM_FB_SCANOUT | DRM_FB_CURSOR | DRM_FB_OVERLAY |
              DRM_FB_OFFSCREEN | DRM_FB_RENDER;
    if (r.flags == 0u || (r.flags & ~allowed) != 0u)
        return DRMC_ERR_INVALID;
    if ((r.flags & DRM_FB_RENDER) != 0u && !drm_render_flags_valid(r.flags))
        return DRMC_ERR_INVALID;
    vis = r.flags & (DRM_FB_SCANOUT | DRM_FB_CURSOR | DRM_FB_OVERLAY);
    if ((vis & (vis - 1u)) != 0u)
        return DRMC_ERR_INVALID;
    if (vis != 0u && (r.flags & (DRM_FB_OFFSCREEN | DRM_FB_RENDER)) != 0u)
        return DRMC_ERR_INVALID;
    if ((r.flags & DRM_FB_CURSOR) != 0u) {
        if (fmt != DELTA_FMT_ARGB8888_LE)
            return DRMC_ERR_FORMAT;
        if (r.width != DRMC_CURSOR_SIZE || r.height != DRMC_CURSOR_SIZE)
            return DRMC_ERR_SIZE;
    }
    if ((uint64_t)r.width * bytes_per_px > 0xFFFFFFFFu)
        return DRMC_ERR_SIZE;
    min_pitch = r.width * bytes_per_px;
    pitch = r.pitch;
    if (pitch == 0u)
        pitch = (min_pitch + 3u) & ~3u;
    if (pitch < min_pitch)
        return DRMC_ERR_PITCH;
    if ((pitch % bytes_per_px) != 0u)
        return DRMC_ERR_PITCH;
    size64 = (uint64_t)pitch * r.height;
    if (size64 > 0xFFFFFFFFu)
        return DRMC_ERR_SIZE;
    if (pitch > DRMC_MAX_PITCH)
        return DRMC_ERR_PITCH;
    if (size64 > dev->vram_size)
        return DRMC_ERR_NOMEM;
    for (i = 0u; i < DRMC_MAX_FBS; i++) {
        if (!dev->fbs[i].in_use) {
            slot_idx = i;
            break;
        }
    }
    if (slot_idx == DRMC_MAX_FBS)
        return DRMC_ERR_NOMEM;
    if (delta_vram_alloc(&dev->alloc, (uint32_t)size64, DRMC_FB_ALIGN,
                         &offset) != 0)
        return DRMC_ERR_NOMEM;
    id = dev->next_fb_id++;
    if (dev->next_fb_id == 0u)
        dev->next_fb_id = 1u;
    while (drmc_id_in_use(dev, id)) {
        id = dev->next_fb_id++;
        if (dev->next_fb_id == 0u)
            dev->next_fb_id = 1u;
    }
    memset(&dev->fbs[slot_idx], 0, sizeof(dev->fbs[slot_idx]));
    dev->fbs[slot_idx].in_use = 1u;
    dev->fbs[slot_idx].id = id;
    dev->fbs[slot_idx].owner_pid = pid;
    dev->fbs[slot_idx].width = r.width;
    dev->fbs[slot_idx].height = r.height;
    dev->fbs[slot_idx].bpp = bpp;
    dev->fbs[slot_idx].pitch = pitch;
    dev->fbs[slot_idx].format = fmt;
    dev->fbs[slot_idx].flags = r.flags;
    dev->fbs[slot_idx].offset = offset;
    dev->fbs[slot_idx].size = (uint32_t)size64;
    *id_out = id;
    return DRMC_OK;
}

int drmc_fb_destroy(drmc_dev_t *dev, int32_t pid, uint32_t id)
{
    drmc_fb_slot_t *slot;

    if (!dev || pid <= 0)
        return DRMC_ERR_INVALID;
    slot = drmc_find_fb(dev, id);
    if (!slot)
        return DRMC_ERR_NOENT;
    if (slot->owner_pid != pid)
        return DRMC_ERR_PERM;
    if (dev->cur_fb == id)
        return DRMC_ERR_BUSY;
    if (slot->mapped)
        return DRMC_ERR_BUSY;
    delta_vram_free(&dev->alloc, slot->offset, slot->size);
    memset(slot, 0, sizeof(*slot));
    return DRMC_OK;
}

int drmc_fb_map(drmc_dev_t *dev, int32_t pid, uint32_t id,
                void **ptr_out, uint32_t *size_out)
{
    drmc_fb_slot_t *slot;

    if (!dev || !ptr_out || !size_out || pid <= 0)
        return DRMC_ERR_INVALID;
    if ((dev->caps & DRMC_CAP_MAP_FB) == 0u)
        return DRMC_ERR_CAP;
    slot = drmc_find_fb(dev, id);
    if (!slot)
        return DRMC_ERR_NOENT;
    if (slot->owner_pid != pid)
        return DRMC_ERR_PERM;
    slot->mapped = 1u;
    *ptr_out = dev->vram + slot->offset;
    *size_out = slot->size;
    return DRMC_OK;
}

int drmc_fb_unmap(drmc_dev_t *dev, int32_t pid, uint32_t id)
{
    drmc_fb_slot_t *slot;

    if (!dev || pid <= 0)
        return DRMC_ERR_INVALID;
    slot = drmc_find_fb(dev, id);
    if (!slot)
        return DRMC_ERR_NOENT;
    if (slot->owner_pid != pid)
        return DRMC_ERR_PERM;
    if (!slot->mapped)
        return DRMC_ERR_STATE;
    slot->mapped = 0u;
    return DRMC_OK;
}

int drmc_fb_info(drmc_dev_t *dev, int32_t pid, uint32_t id,
                 drmc_fb_info_t *out)
{
    drmc_fb_slot_t *slot;

    if (!dev || !out || pid <= 0)
        return DRMC_ERR_INVALID;
    slot = drmc_find_fb(dev, id);
    if (!slot)
        return DRMC_ERR_NOENT;
    if (slot->owner_pid != pid && dev->screen_owner != pid)
        return DRMC_ERR_PERM;
    memset(out, 0, sizeof(*out));
    out->id = slot->id;
    out->owner_pid = slot->owner_pid;
    out->width = slot->width;
    out->height = slot->height;
    out->bpp = slot->bpp;
    out->pitch = slot->pitch;
    out->format = slot->format;
    out->flags = slot->flags |
                 (dev->cur_fb == slot->id ? DRM_FB_ACTIVE : 0u);
    out->offset = slot->offset;
    out->size = slot->size;
    out->ptr = slot->mapped ? (dev->vram + slot->offset) : 0;
    return DRMC_OK;
}

int drmc_commit(drmc_dev_t *dev, int32_t pid, uint32_t fb_id)
{
    drmc_fb_slot_t *slot;

    if (!dev || pid <= 0 || fb_id == 0u)
        return DRMC_ERR_INVALID;
    if ((dev->caps & DRMC_CAP_PAGE_FLIP) == 0u)
        return DRMC_ERR_CAP;
    if (dev->screen_owner != pid)
        return DRMC_ERR_PERM;
    if (!dev->mode_set)
        return DRMC_ERR_STATE;
    slot = drmc_find_fb(dev, fb_id);
    if (!slot)
        return DRMC_ERR_NOENT;
    if (slot->owner_pid != pid)
        return DRMC_ERR_PERM;
    if ((slot->flags & DRM_FB_SCANOUT) == 0u)
        return DRMC_ERR_INVALID;
    if (slot->width != dev->cur_width || slot->height != dev->cur_height ||
        slot->bpp != dev->cur_bpp)
        return DRMC_ERR_SIZE;
    dev->cur_fb = fb_id;
    dev->page_flips++;
    drmc_push_event(dev, DRMC_EVT_FLIP_COMPLETE, fb_id, slot->width,
                    slot->height, slot->bpp, pid, 0);
    return DRMC_OK;
}

int drmc_event_poll(drmc_dev_t *dev, drmc_event_t *out)
{
    if (!dev || !out)
        return DRMC_ERR_INVALID;
    if (dev->ev_count == 0u)
        return 0;
    *out = dev->events[dev->ev_head];
    dev->ev_head = (dev->ev_head + 1u) % DRMC_MAX_EVENTS;
    dev->ev_count--;
    return 1;
}

uint32_t drmc_event_pending(const drmc_dev_t *dev)
{
    return dev ? dev->ev_count : 0u;
}

uint32_t drmc_events_dropped(const drmc_dev_t *dev)
{
    return dev ? dev->events_dropped : 0u;
}

uint32_t drmc_vram_used(const drmc_dev_t *dev)
{
    return dev ? delta_vram_used(&dev->alloc) : 0u;
}

uint32_t drmc_active_fb(const drmc_dev_t *dev)
{
    return dev ? dev->cur_fb : 0u;
}
