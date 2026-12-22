/* drivers/gpu/drm-kms/main.c — внешний DRM/KMS-драйвер DeltaOS (4.1.1, 8.3).
 *
 * Пакет /system/drivers/drm-kms/ (driver_manifest.json, type drm_kms)
 * реализует состояние DRM/KMS-ядра: перечисление режимов, атомарный modeset
 * и page flip через Bochs VBE (port I/O), GEM-подобные буферы (BO), VRAM-
 * аллокатор с разбиением/слиянием блоков и форматы DELTA_FMT_*. С ядром
 * драйвер общается по IPC-протоколу kernel/drm_rpc.h. */

#include "driver_entry.h"
#include "gpu/gpu_driver.h"
#include "gpu/delta_fmt.h"
#include "gpu/gpu_vbe.h"
#include "vram_alloc.h"
#include "libdelta.h"
#include "kernel/drm_rpc.h"
#include "kernel/drm_ring.h"
#include "boot/bootinfo.h"

#define DRM_CARD_NAME       "card0"
#define DRM_MAX_WIDTH       1920u
#define DRM_MAX_HEIGHT      1200u
#define DRM_VRAM_BYTES      (16u * 1024u * 1024u)
#define DRM_PAGE_SIZE       4096u
#define DRM_CONSOLE_FB_ID   1u
#define DRM_MAX_MODES       10u
#define DRM_VBLANK_MS       4u
#define DRM_SYNC_DEFAULT_MS 1000u

typedef struct drm_mode_entry {
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t refresh;
    uint32_t flags;
} drm_mode_entry_t;

static const drm_mode_entry_t g_drm_modes[DRM_MAX_MODES] = {
    { 640u,  480u,  32u, 60u, 0u },
    { 800u,  600u,  32u, 60u, 0u },
    { 1024u, 768u,  32u, 60u, 0u },
    { 1280u, 720u,  32u, 60u, 0u },
    { 1280u, 1024u, 32u, 60u, DRM_MODE_PREFERRED },
    { 1368u, 768u,  32u, 60u, 0u },
    { 1366u, 768u,  32u, 60u, 0u },
    { 1280u, 800u,  32u, 60u, 0u },
    { 1440u, 900u,  32u, 60u, 0u },
    { 1600u, 900u,  32u, 60u, 0u }
};

/* GEM-подобный объект буфера (8.3.2). */
typedef struct drm_bo {
    uint8_t used;
    uint8_t pending_destroy;
    uint8_t reserved[2];
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t format;
    uint32_t offset;
    uint32_t size;
    uint32_t owner;
    uint32_t flags;
    uint32_t generation;
    uint32_t domain;
    uint32_t refcount;
} drm_bo_t;

typedef struct drm_state {
    int ready;
    int has_fb;
    int bga;
    uint16_t bga_id;
    uint64_t fb_base;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t format;
    uint32_t vram_size;
    uint32_t current_fb;
    uint32_t mode_sets;
    uint32_t page_flips;
    uint32_t pool_generation;
    uint32_t bo_seq;
    uint32_t flip_pending;
    uint32_t flip_due_ms;
    char driver[16];
    delta_vram_alloc_t vram;
    drm_bo_t bos[DRM_MAX_FBS];
} drm_state_t;

static drm_state_t g_drm;
static drm_ring_t *g_ring;
static uint32_t g_ring_virt;
static uint32_t g_ring_shmid;

static int drm_ring_attach(uint32_t virt, uint32_t size, uint32_t shmid)
{
    drm_ring_t *ring;

    if (!virt || size < (uint32_t)sizeof(drm_ring_t))
        return -1;
    ring = (drm_ring_t *)(uintptr_t)virt;
    if (ring->magic != DRM_RING_MAGIC ||
        ring->version != DRM_RING_VERSION ||
        ring->slots != DRM_RING_SLOTS)
        return -1;
    g_ring = ring;
    g_ring_virt = virt;
    g_ring_shmid = shmid;
    __atomic_store_n(&ring->attached, 1u, __ATOMIC_RELEASE);
    return 0;
}

static void drm_zero(void *ptr, unsigned len)
{
    unsigned char *p = (unsigned char *)ptr;

    while (len--)
        *p++ = 0;
}

static void drm_copy_text(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

    if (!dst || cap == 0)
        return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void drm_copy_bytes(void *dst, const void *src, unsigned len)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;

    while (len--)
        *d++ = *s++;
}

static uint32_t drm_align_up(uint32_t value, uint32_t align)
{
    if (align == 0)
        return value;
    return ((value + align - 1u) / align) * align;
}

static uint32_t drm_gcd(uint32_t a, uint32_t b)
{
    while (b) {
        uint32_t t = a % b;
        a = b;
        b = t;
    }
    return a ? a : 1u;
}

static uint32_t drm_pitch_align(uint32_t pitch)
{
    if (pitch == 0)
        return DRM_PAGE_SIZE;
    return (DRM_PAGE_SIZE / drm_gcd(pitch, DRM_PAGE_SIZE)) * pitch;
}

static int drm_mode_supported(uint32_t width, uint32_t height, uint32_t bpp)
{
    unsigned i;

    for (i = 0; i < DRM_MAX_MODES; i++) {
        if (g_drm_modes[i].width == width &&
            g_drm_modes[i].height == height &&
            g_drm_modes[i].bpp == bpp)
            return 1;
    }
    return 0;
}

static int drm_fb_size(uint32_t width, uint32_t height, uint32_t format,
                       uint32_t *pitch_out, uint32_t *size_out)
{
    uint32_t bytes, pitch, bytes_step;
    uint64_t raw, alloc;

    if (!pitch_out || !size_out || !width || !height ||
        !delta_fmt_valid(format))
        return -1;
    bytes = delta_fmt_bytes_per_px(format);
    if (bytes == 0u)
        return -1;
    if ((uint64_t)width * bytes > 0xFFFFFFFFu)
        return -1;
    pitch = width * bytes;
    bytes_step = drm_pitch_align(pitch);
    if (bytes_step == 0u)
        return -1;
    raw = (uint64_t)height * pitch;
    if (raw == 0 || raw > 0xFFFFFFFFu)
        return -1;
    alloc = ((raw + bytes_step - 1u) / bytes_step) * bytes_step;
    if (alloc > 0xFFFFFFFFu)
        return -1;
    *pitch_out = pitch;
    *size_out = (uint32_t)alloc;
    return 0;
}

static drm_bo_t *drm_bo_find(uint32_t id)
{
    drm_bo_t *bo;

    if (id == 0 || id > DRM_MAX_FBS)
        return 0;
    bo = &g_drm.bos[id - 1u];
    return bo->used ? bo : 0;
}

static uint32_t drm_owner_used(uint32_t owner)
{
    uint32_t used = 0;
    unsigned i;

    for (i = 0; i < DRM_MAX_FBS; i++) {
        if (g_drm.bos[i].used && g_drm.bos[i].owner == owner)
            used += g_drm.bos[i].size;
    }
    return used;
}

static uint32_t drm_vram_used(void)
{
    return delta_vram_used(&g_drm.vram);
}

static uint32_t drm_fb_count(void)
{
    uint32_t count = 0;
    unsigned i;

    for (i = 0; i < DRM_MAX_FBS; i++) {
        if (g_drm.bos[i].used)
            count++;
    }
    return count;
}

static void drm_free_pending(void)
{
    unsigned i;

    for (i = 0; i < DRM_MAX_FBS; i++) {
        drm_bo_t *bo = &g_drm.bos[i];
        if (!bo->used || !bo->pending_destroy)
            continue;
        if ((uint32_t)(i + 1u) == g_drm.current_fb)
            continue;
        delta_vram_free(&g_drm.vram, bo->offset, bo->size);
        drm_zero(bo, sizeof(*bo));
    }
}

static int drm_alloc_console_bo(uint32_t width, uint32_t height,
                                uint32_t bpp, uint32_t format,
                                uint32_t *offset_out, uint32_t *size_out,
                                uint32_t *pitch_out)
{
    uint32_t pitch = 0, size = 0, align, offset = 0;

    if (drm_fb_size(width, height, format, &pitch, &size) != 0)
        return -1;
    align = drm_pitch_align(pitch);
    if (delta_vram_alloc(&g_drm.vram, size, align, &offset) != 0)
        return -1;
    if (offset_out)
        *offset_out = offset;
    if (size_out)
        *size_out = size;
    if (pitch_out)
        *pitch_out = pitch;
    (void)bpp;
    return 0;
}

static void drm_fill_console_bo(drm_bo_t *bo, uint32_t width, uint32_t height,
                                uint32_t bpp, uint32_t format, uint32_t offset,
                                uint32_t size, uint32_t pitch)
{
    drm_zero(bo, sizeof(*bo));
    bo->used = 1;
    bo->width = width;
    bo->height = height;
    bo->bpp = bpp;
    bo->pitch = pitch;
    bo->format = format;
    bo->offset = offset;
    bo->size = size;
    bo->owner = 0;
    bo->flags = DRM_FB_SCANOUT;
    bo->generation = ++g_drm.bo_seq;
    bo->domain = DELTA_BO_DOMAIN_CPU | DELTA_BO_DOMAIN_DISPLAY;
    bo->refcount = 1;
}

static int drm_attach_fb(void)
{
    struct sys_drv_fb_info info;
    uint16_t id;
    uint32_t pitch = 0, size = 0, offset = 0, format;

    drm_zero(&g_drm, sizeof(g_drm));
    g_drm.ready = 1;
    drm_copy_text(g_drm.driver, sizeof(g_drm.driver), "none");
    if (!delta_drv_fb_get(&info) || info.width == 0 ||
        info.height == 0 || info.pitch == 0 ||
        (info.addr_lo == 0 && info.addr_hi == 0))
        return 0;

    g_drm.has_fb = 1;
    g_drm.fb_base = (uint64_t)info.addr_lo | ((uint64_t)info.addr_hi << 32);
    g_drm.width = info.width;
    g_drm.height = info.height;
    g_drm.bpp = info.bpp;
    g_drm.pitch = info.pitch;
    format = info.format;
    if (!delta_fmt_valid(format))
        format = DELTA_FMT_XRGB8888_LE;
    g_drm.format = format;

    id = (uint16_t)gpu_vbe_read(GPU_VBE_INDEX_ID);
    g_drm.bga_id = id;
    g_drm.bga = (id >= 0xB0C0u && id <= 0xB0C6u) ? 1 : 0;
    drm_copy_text(g_drm.driver, sizeof(g_drm.driver),
                  g_drm.bga ? "bochs-vbe" : "firmware-fb");
    g_drm.vram_size = g_drm.bga ? DRM_VRAM_BYTES : 0u;

    if (drm_fb_size(g_drm.width, g_drm.height, g_drm.format,
                    &pitch, &size) != 0) {
        uint64_t raw = (uint64_t)g_drm.pitch * g_drm.height;
        pitch = g_drm.pitch;
        size = raw > 0xFFFFFFFFu ? 0xFFFFFFFFu
                                 : drm_align_up((uint32_t)raw,
                                                DRM_PAGE_SIZE);
    }
    if (!g_drm.bga || size > g_drm.vram_size)
        g_drm.vram_size = size;
    delta_vram_init(&g_drm.vram, g_drm.vram_size);
    if (delta_vram_alloc(&g_drm.vram, size, drm_pitch_align(pitch),
                         &offset) != 0) {
        /* Аварийный режим: пула нет, но текущий framebuffer сохраняем. */
        g_drm.vram_size = 0;
        offset = 0;
    }
    g_drm.bo_seq = 0u;
    drm_fill_console_bo(&g_drm.bos[0], g_drm.width, g_drm.height, g_drm.bpp,
                        g_drm.format, offset, size, pitch);
    g_drm.current_fb = DRM_CONSOLE_FB_ID;
    g_drm.pool_generation = 1u;
    return 1;
}

/* Атомарный modeset (8.3.1): новый консольный BO готовится до переключения
 * VBE, пул остальных BO не обнуляется; при ошибке VBE/канвас откатывается,
 * старые объекты и текущий scanout сохраняются. Возвращает 0 — режим
 * изменён, 1 — режим совпал (ничего не тронуто), -1 — ошибка. */
static int32_t drm_apply_mode(uint32_t width, uint32_t height, uint32_t bpp)
{
    struct sys_drv_fb_info out;
    uint32_t new_off = 0, new_size = 0, new_pitch = 0;
    uint32_t old_w, old_h, old_bpp, old_pitch, old_format, old_fb;
    uint32_t old_vbe_y;
    drm_bo_t old_console;
    uint32_t new_format;
    int vbe_ok;

    if (g_drm.width == width && g_drm.height == height &&
        g_drm.bpp == bpp)
        return 1;

    if (!g_drm.bga)
        return -1;
    new_format = DELTA_FMT_XRGB8888_LE;
    if (drm_fb_size(width, height, new_format, &new_pitch, &new_size) != 0)
        return -1;
    if (drm_alloc_console_bo(width, height, bpp, new_format, &new_off,
                             &new_size, &new_pitch) != 0)
        return -1;

    old_w = g_drm.width;
    old_h = g_drm.height;
    old_bpp = g_drm.bpp;
    old_pitch = g_drm.pitch;
    old_format = g_drm.format;
    old_fb = g_drm.current_fb;
    old_console = g_drm.bos[0];
    old_vbe_y = gpu_vbe_read(GPU_VBE_INDEX_Y_OFFSET);

    /* Реальная смена режима: только здесь допустимо снять ENABLE. */
    vbe_ok = gpu_vbe_program(width, height, bpp);
    if (vbe_ok) {
        uint32_t y_off = new_off / new_pitch;
        gpu_vbe_write(GPU_VBE_INDEX_X_OFFSET, 0);
        gpu_vbe_write(GPU_VBE_INDEX_Y_OFFSET, y_off);
        if (gpu_vbe_read(GPU_VBE_INDEX_Y_OFFSET) != (uint16_t)y_off)
            vbe_ok = 0;
    }
    if (!vbe_ok) {
        (void)gpu_vbe_program(old_w, old_h, old_bpp);
        gpu_vbe_write(GPU_VBE_INDEX_X_OFFSET, 0);
        gpu_vbe_write(GPU_VBE_INDEX_Y_OFFSET, old_vbe_y);
        delta_vram_free(&g_drm.vram, new_off, new_size);
        return -1;
    }

    out.addr_lo = (uint32_t)((g_drm.fb_base + new_off) & 0xFFFFFFFFu);
    out.addr_hi = (uint32_t)((g_drm.fb_base + new_off) >> 32);
    out.pitch = new_pitch;
    out.width = width;
    out.height = height;
    out.bpp = bpp;
    out.format = new_format;
    if (delta_drv_fb_set(&out) != 0) {
        (void)gpu_vbe_program(old_w, old_h, old_bpp);
        gpu_vbe_write(GPU_VBE_INDEX_X_OFFSET, 0);
        gpu_vbe_write(GPU_VBE_INDEX_Y_OFFSET, old_vbe_y);
        delta_vram_free(&g_drm.vram, new_off, new_size);
        return -1;
    }

    g_drm.width = width;
    g_drm.height = height;
    g_drm.bpp = bpp;
    g_drm.pitch = new_pitch;
    g_drm.format = new_format;
    g_drm.pool_generation++;
    g_drm.mode_sets++;
    drm_fill_console_bo(&g_drm.bos[0], width, height, bpp, new_format,
                        new_off, new_size, new_pitch);
    delta_vram_free(&g_drm.vram, old_console.offset, old_console.size);
    g_drm.current_fb = DRM_CONSOLE_FB_ID;
    (void)old_fb;
    (void)old_pitch;
    (void)old_format;
    return 0;
}

static int32_t drm_op_set_mode(uint32_t width, uint32_t height, uint32_t bpp);

static int32_t drm_op_init(void)
{
    unsigned i, best = 0;

    if (!drm_attach_fb())
        return 0;
    if (g_drm.bga && (g_drm.width < 320u || g_drm.height < 200u ||
                      g_drm.bpp != 32u)) {
        for (i = 1; i < DRM_MAX_MODES; i++) {
            if (g_drm_modes[i].width * g_drm_modes[i].height >
                g_drm_modes[best].width * g_drm_modes[best].height)
                best = i;
        }
        (void)drm_op_set_mode(g_drm_modes[best].width,
                              g_drm_modes[best].height,
                              g_drm_modes[best].bpp);
    }
    return 1;
}

static int32_t drm_op_info(struct sys_drm_info *out)
{
    if (!out || !g_drm.ready || !g_drm.has_fb)
        return 0;
    drm_zero(out, sizeof(*out));
    out->card = 0;
    out->width = g_drm.width;
    out->height = g_drm.height;
    out->bpp = g_drm.bpp;
    out->pitch = g_drm.pitch;
    out->format = g_drm.format;
    out->max_width = g_drm.width > DRM_MAX_WIDTH ? g_drm.width : DRM_MAX_WIDTH;
    out->max_height = g_drm.height > DRM_MAX_HEIGHT ? g_drm.height
                                                    : DRM_MAX_HEIGHT;
    out->vram_size = g_drm.vram_size;
    out->vram_used = drm_vram_used();
    out->fb_count = drm_fb_count();
    out->current_fb = g_drm.current_fb;
    out->mode_count = DRM_MAX_MODES;
    out->mode_sets = g_drm.mode_sets;
    out->page_flips = g_drm.page_flips;
    out->caps = DRM_CAP_MAP_FB | DRM_CAP_LEASE | DRM_CAP_FENCE |
                (g_drm.bga ? (DRM_CAP_MODESET | DRM_CAP_PAGE_FLIP) : 0u);
    drm_copy_text(out->name, sizeof(out->name), DRM_CARD_NAME);
    drm_copy_text(out->driver, sizeof(out->driver), g_drm.driver);
    out->pool_generation = g_drm.pool_generation;
    return 1;
}

static int32_t drm_op_mode_get(uint32_t index, struct sys_drm_mode *out)
{
    const drm_mode_entry_t *m;

    if (!out || !g_drm.ready || !g_drm.has_fb || index >= DRM_MAX_MODES)
        return 0;
    m = &g_drm_modes[index];
    out->index = index;
    out->width = m->width;
    out->height = m->height;
    out->bpp = m->bpp;
    out->pitch = m->width * (m->bpp / 8u);
    out->refresh = m->refresh;
    out->flags = m->flags;
    return 1;
}

static int32_t drm_op_set_mode(uint32_t width, uint32_t height, uint32_t bpp)
{
    if (!g_drm.ready || !g_drm.has_fb)
        return -1;
    if (!drm_mode_supported(width, height, bpp))
        return -1;
    return drm_apply_mode(width, height, bpp);
}

static int32_t drm_op_set_mode_auto(uint32_t width, uint32_t height,
                                    uint32_t bpp)
{
    if (!g_drm.ready || !g_drm.has_fb)
        return -1;
    if (bpp != 32u || width < 320u || height < 200u ||
        width > DRM_MAX_WIDTH || height > DRM_MAX_HEIGHT)
        return -1;
    return drm_apply_mode(width, height, bpp);
}

static int32_t drm_op_fb_create(uint32_t width, uint32_t height, uint32_t bpp,
                                uint32_t format, uint32_t flags,
                                uint32_t owner)
{
    uint32_t pitch = 0, size = 0, align, offset = 0;
    uint32_t allowed = DRM_FB_SCANOUT | DRM_FB_CURSOR | DRM_FB_RENDER |
                       DRM_FB_SHAREABLE;
    uint32_t domain;
    unsigned i;
    drm_bo_t *bo = 0;

    if (!g_drm.ready || !g_drm.has_fb || g_drm.vram_size == 0)
        return -1;
    width = width ? width : g_drm.width;
    height = height ? height : g_drm.height;
    if (!delta_fmt_valid(format))
        return -1;
    if (bpp == 0u)
        bpp = delta_fmt_bpp(format);
    if (bpp != delta_fmt_bpp(format))
        return -1;
    if (width == 0u || height == 0u || width > 4096u || height > 2160u)
        return -1;
    if ((flags & ~allowed) != 0u)
        return -1;
    if (drm_fb_size(width, height, format, &pitch, &size) != 0)
        return -1;
    if (size > g_drm.vram_size)
        return -1;
    if ((uint64_t)drm_owner_used(owner) + size > g_drm.vram_size)
        return -1;

    for (i = 1; i < DRM_MAX_FBS; i++) {
        if (!g_drm.bos[i].used) {
            bo = &g_drm.bos[i];
            break;
        }
    }
    if (!bo)
        return -1;
    align = drm_pitch_align(pitch);
    if (delta_vram_alloc(&g_drm.vram, size, align, &offset) != 0)
        return -1;
    drm_zero(bo, sizeof(*bo));
    bo->used = 1;
    bo->width = width;
    bo->height = height;
    bo->bpp = bpp;
    bo->pitch = pitch;
    bo->format = format;
    bo->offset = offset;
    bo->size = size;
    bo->owner = owner;
    bo->flags = flags;
    bo->generation = ++g_drm.bo_seq;
    domain = DELTA_BO_DOMAIN_CPU;
    if (flags & DRM_FB_SCANOUT)
        domain |= DELTA_BO_DOMAIN_DISPLAY;
    if (flags & (DRM_FB_RENDER | DRM_FB_SHAREABLE))
        domain |= DELTA_BO_DOMAIN_GPU;
    bo->domain = domain;
    bo->refcount = 1;
    return (int32_t)((uint32_t)(bo - g_drm.bos) + 1u);
}

static int32_t drm_op_fb_destroy(uint32_t id)
{
    drm_bo_t *bo;

    if (!g_drm.ready || !g_drm.has_fb ||
        id == DRM_CONSOLE_FB_ID)
        return -1;
    bo = drm_bo_find(id);
    if (!bo)
        return -1;
    /* Текущий scanout нельзя освободить до успешного flip: откладываем. */
    if (id == g_drm.current_fb) {
        bo->pending_destroy = 1;
        return 0;
    }
    delta_vram_free(&g_drm.vram, bo->offset, bo->size);
    drm_zero(bo, sizeof(*bo));
    return 0;
}

static int32_t drm_op_fb_info(uint32_t id, struct sys_drm_fb_info *out)
{
    drm_bo_t *bo;
    uint64_t phys;

    if (!out || !g_drm.ready || !g_drm.has_fb)
        return 0;
    bo = drm_bo_find(id);
    if (!bo)
        return 0;
    phys = g_drm.fb_base + (uint64_t)bo->offset;
    drm_zero(out, sizeof(*out));
    out->id = id;
    out->width = bo->width;
    out->height = bo->height;
    out->bpp = bo->bpp;
    out->pitch = bo->pitch;
    out->format = bo->format;
    out->size = bo->size;
    out->offset = bo->offset;
    out->phys_lo = (uint32_t)(phys & 0xFFFFFFFFu);
    out->phys_hi = (uint32_t)(phys >> 32);
    out->owner = bo->owner;
    out->flags = bo->flags |
                 (g_drm.current_fb == id ? DRM_FB_ACTIVE : 0u);
    out->generation = bo->generation;
    out->domain = bo->domain;
    out->refcount = bo->refcount;
    return 1;
}

static int32_t drm_op_flip(uint32_t id, uint32_t flags)
{
    drm_bo_t *bo;
    uint32_t y_offset, old_offset;

    if (!g_drm.ready || !g_drm.has_fb || !g_drm.bga || flags != 0)
        return -1;
    bo = drm_bo_find(id);
    if (!bo || bo->width != g_drm.width ||
        bo->height != g_drm.height || bo->pitch != g_drm.pitch ||
        bo->bpp != g_drm.bpp || bo->format != g_drm.format ||
        bo->offset % g_drm.pitch != 0)
        return -1;
    y_offset = bo->offset / g_drm.pitch;
    old_offset = gpu_vbe_read(GPU_VBE_INDEX_Y_OFFSET);
    gpu_vbe_write(GPU_VBE_INDEX_X_OFFSET, 0);
    gpu_vbe_write(GPU_VBE_INDEX_Y_OFFSET, (uint16_t)y_offset);
    if (gpu_vbe_read(GPU_VBE_INDEX_Y_OFFSET) != (uint16_t)y_offset) {
        gpu_vbe_write(GPU_VBE_INDEX_Y_OFFSET, (uint16_t)old_offset);
        return -1;
    }
    g_drm.current_fb = id;
    g_drm.page_flips++;
    g_drm.flip_pending = 1u;
    g_drm.flip_due_ms = delta_uptime_ms() + DRM_VBLANK_MS;
    drm_free_pending();
    return 0;
}

/* Реальная синхронизация (8.3.5): ждём расчётного vblank переключения. */
static int32_t drm_op_sync(uint32_t timeout_ms)
{
    uint32_t start, timeout;

    if (!g_drm.flip_pending)
        return 0;
    timeout = timeout_ms ? timeout_ms : DRM_SYNC_DEFAULT_MS;
    start = delta_uptime_ms();
    while ((int32_t)(delta_uptime_ms() - g_drm.flip_due_ms) < 0) {
        if ((uint32_t)(delta_uptime_ms() - start) >= timeout)
            return -1;
        delta_sleep(1);
    }
    g_drm.flip_pending = 0u;
    drm_free_pending();
    return 0;
}

static void drm_send_reply(uint32_t pid, uint32_t seq, int32_t status,
                           const void *data, uint32_t total)
{
    const uint8_t *src = (const uint8_t *)data;
    uint32_t offset = 0;
    uint8_t msg[DRM_RPC_MSG_MAX];

    if (pid == 0)
        return;
    for (;;) {
        uint32_t chunk = total - offset;
        drm_rpc_chunk_t *h = (drm_rpc_chunk_t *)msg;
        unsigned tries;

        if (chunk > DRM_RPC_CHUNK_DATA_MAX)
            chunk = DRM_RPC_CHUNK_DATA_MAX;
        h->seq = seq;
        h->status = status;
        h->offset = offset;
        h->total = total;
        if (chunk && src)
            drm_copy_bytes(msg + DRM_RPC_CHUNK_HDR_SIZE, src + offset, chunk);
        for (tries = 0; tries < 64u; tries++) {
            if (delta_ipc_send((int)pid, DRM_RPC_RESP_TYPE, msg,
                               DRM_RPC_CHUNK_HDR_SIZE + chunk) == 0)
                break;
            delta_yield();
        }
        if (tries >= 64u) {
            unsigned waits = 0;
            while (waits++ < 200u) {
                if (delta_ipc_send((int)pid, DRM_RPC_RESP_TYPE, msg,
                                   DRM_RPC_CHUNK_HDR_SIZE + chunk) == 0)
                    break;
                delta_sleep(1);
            }
            if (waits > 200u)
                return;
        }
        offset += chunk;
        if (offset >= total)
            break;
    }
}

static int32_t drm_dispatch(uint32_t op, const uint32_t *args, uint32_t pid,
                            const uint8_t *req, uint32_t req_len,
                            uint8_t *out, uint32_t out_cap, uint32_t *out_len)
{
    int32_t status = -1;

    drm_zero(out, out_cap);
    *out_len = 0;
    switch (op) {
    case DRM_RPC_OP_INIT:
        status = drm_op_init();
        break;
    case DRM_RPC_OP_INFO:
        status = drm_op_info((struct sys_drm_info *)out);
        if (status == 1 && out_cap >= sizeof(struct sys_drm_info))
            *out_len = (uint32_t)sizeof(struct sys_drm_info);
        break;
    case DRM_RPC_OP_MODE_GET:
        status = drm_op_mode_get(args[1], (struct sys_drm_mode *)out);
        if (status == 1 && out_cap >= sizeof(struct sys_drm_mode))
            *out_len = (uint32_t)sizeof(struct sys_drm_mode);
        break;
    case DRM_RPC_OP_SET_MODE:
        status = drm_op_set_mode(args[1], args[2], args[3]);
        break;
    case DRM_RPC_OP_SET_MODE_AUTO:
        status = drm_op_set_mode_auto(args[1], args[2], args[3]);
        break;
    case DRM_RPC_OP_FB_CREATE:
        status = drm_op_fb_create(args[1], args[2], args[3], args[4],
                                  args[5], pid);
        break;
    case DRM_RPC_OP_FB_DESTROY:
        status = drm_op_fb_destroy(args[1]);
        break;
    case DRM_RPC_OP_FB_INFO:
        status = drm_op_fb_info(args[1], (struct sys_drm_fb_info *)out);
        if (status == 1 && out_cap >= sizeof(struct sys_drm_fb_info))
            *out_len = (uint32_t)sizeof(struct sys_drm_fb_info);
        break;
    case DRM_RPC_OP_FLIP:
        status = drm_op_flip(args[1], args[2]);
        break;
    case DRM_RPC_OP_SYNC:
        status = drm_op_sync(args[1]);
        break;
    case DRM_RPC_OP_FB_INFO_BATCH: {
        const drm_rpc_fb_info_batch_req_t *br =
            (const drm_rpc_fb_info_batch_req_t *)req;
        drm_rpc_fb_info_batch_resp_t *resp =
            (drm_rpc_fb_info_batch_resp_t *)out;
        uint32_t i, ok = 0;

        if (!req || req_len < sizeof(*br) ||
            br->count > DRM_RPC_MAX_BATCH ||
            out_cap < sizeof(*resp))
            return -1;
        for (i = 0; i < br->count; i++) {
            int32_t r = drm_op_fb_info(br->ids[i], &resp->info[i]);
            resp->status[i] = r;
            if (r == 1)
                ok++;
        }
        *out_len = (uint32_t)sizeof(*resp);
        status = (int32_t)ok;
        break;
    }
    case DRM_RPC_OP_FLIP_BATCH: {
        const drm_rpc_flip_batch_req_t *br =
            (const drm_rpc_flip_batch_req_t *)req;
        drm_rpc_flip_batch_resp_t *resp =
            (drm_rpc_flip_batch_resp_t *)out;
        uint32_t i, ok = 0;

        if (!req || req_len < sizeof(*br) ||
            br->count > DRM_RPC_MAX_BATCH ||
            out_cap < sizeof(*resp))
            return -1;
        for (i = 0; i < br->count; i++) {
            int32_t r = drm_op_flip(br->ids[i], br->flags[i]);
            resp->status[i] = r;
            if (r == 0)
                ok++;
        }
        *out_len = (uint32_t)sizeof(*resp);
        return (int32_t)ok;
    }
    default:
        status = -1;
        break;
    }
    return status;
}

static void drm_handle_request(const drm_rpc_request_t *req)
{
    uint8_t payload[DRM_RING_RESP_MAX];
    uint32_t plen = 0;
    int32_t status;

    if (req->op == DRM_RPC_OP_RING_ATTACH) {
        (void)drm_ring_attach(req->args[0], req->args[1], req->args[2]);
        return;
    }
    status = drm_dispatch(req->op, req->args, req->pid, 0, 0, payload,
                          (uint32_t)sizeof(payload), &plen);
    drm_send_reply(req->pid, req->seq, status, plen ? payload : 0, plen);
}

static void drm_ring_process(void)
{
    drm_ring_t *ring = g_ring;
    unsigned pass, i, budget = 0;

    if (!ring)
        return;
    /* Приоритеты (8.3.6): сначала завершение кадров/SYNC, затем info и
     * регистрационные запросы. */
    for (pass = 0; pass < 2u; pass++) {
        for (i = 0; i < ring->slots && budget < 32u; i++) {
            drm_ring_slot_t *slot = &ring->slot[i];
            uint32_t priority, expected, rlen = 0;
            uint8_t resp[DRM_RING_RESP_MAX];
            int32_t status;

            if (__atomic_load_n(&slot->state, __ATOMIC_ACQUIRE) !=
                DRM_RING_REQUEST)
                continue;
            priority = slot->priority;
            if (pass == 0u && priority != DRM_RPC_PRIO_HIGH)
                continue;
            if (pass == 1u && priority == DRM_RPC_PRIO_HIGH)
                continue;
            expected = DRM_RING_REQUEST;
            if (!__atomic_compare_exchange_n(&slot->state, &expected,
                                             DRM_RING_PROCESSING, 1,
                                             __ATOMIC_ACQ_REL,
                                             __ATOMIC_RELAXED))
                continue;
            drm_zero(resp, sizeof(resp));
            if (slot->req_len > DRM_RING_REQ_MAX)
                status = -1;
            else
                status = drm_dispatch(slot->op, slot->args, slot->pid,
                                      slot->req, slot->req_len, resp,
                                      (uint32_t)sizeof(resp), &rlen);
            if (rlen > sizeof(resp))
                rlen = (uint32_t)sizeof(resp);
            if (rlen)
                drm_copy_bytes(slot->resp, resp, rlen);
            slot->resp_len = rlen;
            slot->status = status;
            if (priority == DRM_RPC_PRIO_HIGH)
                __atomic_fetch_add(&ring->processed_high, 1u,
                                   __ATOMIC_RELAXED);
            else
                __atomic_fetch_add(&ring->processed_normal, 1u,
                                   __ATOMIC_RELAXED);
            __atomic_store_n(&slot->state, DRM_RING_DONE, __ATOMIC_RELEASE);
            budget++;
        }
    }
}

static int drm_ops_modeset(uint32_t width, uint32_t height, uint32_t bpp)
{
    return drm_op_set_mode(width, height, bpp) >= 0 ? 0 : -1;
}

static int drm_ops_flip(uint32_t id, uint32_t flags)
{
    return drm_op_flip(id, flags) == 0 ? 0 : -1;
}

static int drm_ops_fb_create(uint32_t width, uint32_t height,
                             uint32_t format, uint32_t flags, uint32_t *id_out)
{
    int32_t id = drm_op_fb_create(width, height, 0u, format, flags, 0u);
    if (id <= 0)
        return -1;
    if (id_out)
        *id_out = (uint32_t)id;
    return 0;
}

static int drm_ops_fb_destroy(uint32_t id)
{
    return drm_op_fb_destroy(id) == 0 ? 0 : -1;
}

static int drm_ops_event_poll(void *out)
{
    (void)out;
    return 0;
}

static const gpu_driver_ops_t g_drm_kms_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    drm_ops_modeset,
    drm_ops_flip,
    drm_ops_fb_create,
    drm_ops_fb_destroy,
    drm_ops_event_poll
};

static const gpu_driver_desc_t g_drm_kms_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "drm-kms", "1.1.0", "drm_kms",
    0u, 0u, DRM_MAX_WIDTH, DRM_MAX_HEIGHT,
    GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
    GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
    GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_FB_POOL |
    GPU_DRIVER_CAP_ACCEL2D,
    &g_drm_kms_ops
};

static int drm_kms_driver_init(unsigned arg)
{
    (void)arg;
    if (!gpu_driver_desc_valid(&g_drm_kms_gpu_desc) ||
        !gpu_driver_ops_valid(&g_drm_kms_ops))
        return 1;
    delta_serial_print("DRM-KMS: external driver ready\n");
    return 0;
}

int delta_driver_service(void)
{
    unsigned i;

    /* Legacy-запросы (RING_ATTACH и fallback) + пробуждения кольца. */
    for (i = 0; i < 16u; i++) {
        uint8_t buf[DRM_RPC_MSG_MAX];
        int n = delta_ipc_recv(DRM_RPC_REQ_TYPE, buf, sizeof(buf));

        if (n < (int)sizeof(drm_rpc_request_t))
            break;
        drm_handle_request((const drm_rpc_request_t *)buf);
    }
    for (i = 0; i < 32u; i++) {
        uint32_t wake;
        int n = delta_ipc_recv(DRM_RPC_RING_WAKE_TYPE, &wake,
                               (uint32_t)sizeof(wake));
        if (n <= 0)
            break;
    }
    drm_ring_process();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return DELTA_DRIVER_SERVICE_WAIT;
}

DELTA_DRIVER_REGISTER("drm-kms", "1.1.0", "drm_kms",
                      drm_kms_driver_init, 0);
