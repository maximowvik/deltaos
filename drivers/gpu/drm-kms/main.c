/* drivers/gpu/drm-kms/main.c — внешний DRM/KMS-драйвер DeltaOS (4.1.1).
 *
 * Пакет /system/drivers/drm-kms/ (driver_manifest.json, type drm_kms)
 * реализует всё состояние DRM/KMS-ядра: перечисление режимов, modeset и
 * page flip через Bochs VBE (port I/O), пул VRAM-буферов. С ядром драйвер
 * общается по IPC-протоколу kernel/drm_rpc.h: ядро (kernel/drm.c) остаётся
 * только syscall-мостом и маппит физический адрес буфера в адресное
 * пространство клиента через proc_user_map_phys_current(). */

#include "driver_entry.h"
#include "gpu/gpu_driver.h"
#include "libdelta.h"
#include "kernel/drm_rpc.h"
#include "boot/bootinfo.h"

#define DRM_CARD_NAME       "card0"
#define DRM_MAX_WIDTH       1920u
#define DRM_MAX_HEIGHT      1200u
#define DRM_VRAM_BYTES      (16u * 1024u * 1024u)
#define DRM_PAGE_SIZE       4096u
#define DRM_CONSOLE_FB_ID   1u
#define DRM_MAX_MODES       10u

static int drm_kms_ops_modeset(uint32_t width, uint32_t height,
                               uint32_t bpp);
static int drm_kms_ops_flip(uint32_t id, uint32_t flags);
static int drm_kms_ops_fb_create(uint32_t width, uint32_t height,
                                 uint32_t format, uint32_t flags,
                                 uint32_t *id_out);
static int drm_kms_ops_fb_destroy(uint32_t id);
static int drm_kms_ops_event_poll(void *out);

static const gpu_driver_ops_t g_drm_kms_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    drm_kms_ops_modeset,
    drm_kms_ops_flip,
    drm_kms_ops_fb_create,
    drm_kms_ops_fb_destroy,
    drm_kms_ops_event_poll,
    0, 0, 0, 0, 0, 0
};

static const gpu_driver_desc_t g_drm_kms_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "drm-kms", "1.0.0", "drm_kms",
    0u, 0u, DRM_MAX_WIDTH, DRM_MAX_HEIGHT,
    GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
    GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
    GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_FB_POOL |
    GPU_DRIVER_CAP_ACCEL2D,
    &g_drm_kms_ops
};

#define DRM_VBE_INDEX_PORT  0x1CEu
#define DRM_VBE_DATA_PORT   0x1CFu
#define DRM_VBE_ID          0u
#define DRM_VBE_XRES        1u
#define DRM_VBE_YRES        2u
#define DRM_VBE_BPP         3u
#define DRM_VBE_ENABLE      4u
#define DRM_VBE_VIRT_WIDTH  6u
#define DRM_VBE_X_OFFSET    8u
#define DRM_VBE_Y_OFFSET    9u
#define DRM_VBE_ENABLED     0x01u
#define DRM_VBE_LFB         0x40u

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

typedef struct drm_fb_slot {
    uint8_t used;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t format;
    uint32_t offset;
    uint32_t size;
    uint32_t owner;
    uint32_t flags;
} drm_fb_slot_t;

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
    char driver[16];
    drm_fb_slot_t fbs[DRM_MAX_FBS];
} drm_state_t;

static drm_state_t g_drm;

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

static unsigned drm_vbe_read(unsigned index)
{
    (void)delta_drv_io_write(DRM_VBE_INDEX_PORT, 2, index);
    return (unsigned)(uint16_t)delta_drv_io_read(DRM_VBE_DATA_PORT, 2);
}

static void drm_vbe_write(unsigned index, unsigned value)
{
    (void)delta_drv_io_write(DRM_VBE_INDEX_PORT, 2, index);
    (void)delta_drv_io_write(DRM_VBE_DATA_PORT, 2, value & 0xFFFFu);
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

static uint32_t drm_query_vram_size(uint32_t id)
{
    uint32_t bytes;
    unsigned blocks;

    /* VirtualBox при 32-битном чтении DATA-порта возвращает размер VRAM,
     * если выбранный ID отличается от CFG. Для QEMU/Bochs это значение
     * отбраковывается по диапазону, и используется VBE-регистр 64K. */
    bytes = (uint32_t)delta_drv_io_read(DRM_VBE_DATA_PORT, 4);
    if (bytes >= (1u * 1024u * 1024u) &&
        bytes <= (256u * 1024u * 1024u))
        return bytes;
    blocks = drm_vbe_read(0x0Au);
    if (blocks) {
        uint64_t b = (uint64_t)blocks * 65536ull;
        if (b >= (1u * 1024u * 1024u) && b <= (256u * 1024u * 1024u))
            return (uint32_t)b;
    }
    (void)id;
    return DRM_VRAM_BYTES;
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

static int drm_fb_size(uint32_t width, uint32_t height, uint32_t bpp,
                       uint32_t *pitch_out, uint32_t *size_out)
{
    uint32_t pitch, step, bytes_step;
    uint64_t raw, alloc;

    if (!pitch_out || !size_out || !width || !height || bpp != 32u)
        return -1;
    pitch = width * 4u;
    step = DRM_PAGE_SIZE / drm_gcd(pitch, DRM_PAGE_SIZE);
    bytes_step = step * pitch;
    raw = (uint64_t)height * pitch;
    if (raw == 0 || raw > 0xFFFFFFFFu || bytes_step == 0)
        return -1;
    alloc = ((raw + bytes_step - 1u) / bytes_step) * bytes_step;
    if (alloc > 0xFFFFFFFFu)
        return -1;
    *pitch_out = pitch;
    *size_out = (uint32_t)alloc;
    return 0;
}

static drm_fb_slot_t *drm_fb_find(uint32_t id)
{
    drm_fb_slot_t *slot;

    if (id == 0 || id > DRM_MAX_FBS)
        return 0;
    slot = &g_drm.fbs[id - 1u];
    return slot->used ? slot : 0;
}

static void drm_setup_console_fb(void)
{
    drm_fb_slot_t *slot = &g_drm.fbs[0];
    uint32_t pitch = 0, size = 0;

    drm_zero(slot, sizeof(*slot));
    slot->used = 1;
    slot->width = g_drm.width;
    slot->height = g_drm.height;
    slot->bpp = g_drm.bpp;
    slot->pitch = g_drm.pitch;
    slot->format = g_drm.format;
    slot->offset = 0;
    slot->owner = 0;
    slot->flags = DRM_FB_SCANOUT;
    if (drm_fb_size(g_drm.width, g_drm.height, g_drm.bpp, &pitch, &size) == 0) {
        slot->size = size;
    } else {
        uint64_t raw = (uint64_t)g_drm.pitch * g_drm.height;
        slot->size = raw > 0xFFFFFFFFu ? 0xFFFFFFFFu
                                       : drm_align_up((uint32_t)raw,
                                                      DRM_PAGE_SIZE);
    }
}

static uint32_t drm_vram_used(void)
{
    uint32_t used = 0;
    unsigned i;

    for (i = 0; i < DRM_MAX_FBS; i++) {
        if (g_drm.fbs[i].used)
            used += g_drm.fbs[i].size;
    }
    return used;
}

static uint32_t drm_fb_count(void)
{
    uint32_t count = 0;
    unsigned i;

    for (i = 0; i < DRM_MAX_FBS; i++) {
        if (g_drm.fbs[i].used)
            count++;
    }
    return count;
}

static void drm_vbe_program(uint32_t width, uint32_t height)
{
    drm_vbe_write(DRM_VBE_ENABLE, 0);
    drm_vbe_write(DRM_VBE_XRES, (uint16_t)width);
    drm_vbe_write(DRM_VBE_YRES, (uint16_t)height);
    drm_vbe_write(DRM_VBE_BPP, 32);
    drm_vbe_write(DRM_VBE_VIRT_WIDTH, (uint16_t)width);
    drm_vbe_write(DRM_VBE_X_OFFSET, 0);
    drm_vbe_write(DRM_VBE_Y_OFFSET, 0);
    drm_vbe_write(DRM_VBE_ENABLE, DRM_VBE_ENABLED | DRM_VBE_LFB);
}

static int drm_vbe_readback(uint32_t width, uint32_t height)
{
    return drm_vbe_read(DRM_VBE_XRES) == (uint16_t)width &&
           drm_vbe_read(DRM_VBE_YRES) == (uint16_t)height &&
           drm_vbe_read(DRM_VBE_BPP) == 32u;
}

static int drm_attach_fb(void)
{
    struct sys_drv_fb_info info;
    uint16_t id;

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
    g_drm.format = info.format;

    id = (uint16_t)drm_vbe_read(DRM_VBE_ID);
    g_drm.bga_id = id;
    /* VirtualBox может оставить в регистре ID один из своих ID
     * (0xBE00..0xBE03) после проверки HGSMI/ANYX; VBE-порты при этом
     * продолжают работать как Bochs VBE. */
    g_drm.bga = ((id >= 0xB0C0u && id <= 0xB0C6u) ||
                 (id >= 0xBE00u && id <= 0xBE03u)) ? 1 : 0;
    drm_copy_text(g_drm.driver, sizeof(g_drm.driver),
                  (id >= 0xBE00u && id <= 0xBE03u) ? "vbox-vbe" :
                  (g_drm.bga ? "bochs-vbe" : "firmware-fb"));
    g_drm.vram_size = g_drm.bga ? drm_query_vram_size(id) : 0u;
    g_drm.current_fb = DRM_CONSOLE_FB_ID;
    drm_setup_console_fb();
    if (!g_drm.bga || g_drm.fbs[0].size > g_drm.vram_size)
        g_drm.vram_size = g_drm.fbs[0].size;
    return 1;
}

static int32_t drm_apply_mode(uint32_t width, uint32_t height, uint32_t bpp)
{
    struct sys_drv_fb_info out;
    uint32_t old_w, old_h, pitch, size;

    if (g_drm.width == width && g_drm.height == height && g_drm.bpp == bpp)
        return 0;

    old_w = g_drm.width;
    old_h = g_drm.height;
    drm_vbe_program(width, height);
    if (!drm_vbe_readback(width, height)) {
        drm_vbe_program(old_w, old_h);
        (void)drm_vbe_readback(old_w, old_h);
        return -1;
    }
    pitch = width * 4u;
    if (drm_fb_size(width, height, bpp, &pitch, &size) != 0)
        return -1;
    (void)size;

    g_drm.width = width;
    g_drm.height = height;
    g_drm.bpp = bpp;
    g_drm.pitch = pitch;
    g_drm.format = FB_FORMAT_BGR;
    g_drm.current_fb = DRM_CONSOLE_FB_ID;
    drm_zero(g_drm.fbs, sizeof(g_drm.fbs));
    drm_setup_console_fb();

    out.addr_lo = (uint32_t)(g_drm.fb_base & 0xFFFFFFFFu);
    out.addr_hi = (uint32_t)(g_drm.fb_base >> 32);
    out.pitch = g_drm.pitch;
    out.width = g_drm.width;
    out.height = g_drm.height;
    out.bpp = g_drm.bpp;
    out.format = g_drm.format;
    if (delta_drv_fb_set(&out) != 0)
        return -1;
    g_drm.mode_sets++;
    return 0;
}

static int32_t drm_op_set_mode(uint32_t width, uint32_t height, uint32_t bpp);

static int32_t drm_op_init(void)
{
    unsigned i, best = 0;

    if (!drm_attach_fb())
        return 0;
    /* Драйвер экрана (vboxvideo/qemu-vga/прошивка) уже выбрал доступное
     * разрешение — сохраняем его и не перезаписываем максимумом из
     * статического списка. Modeset по умолчанию нужен только если
     * текущий режим явно непригоден (например, 8bpp). */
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
    out->max_height = g_drm.height > DRM_MAX_HEIGHT ? g_drm.height : DRM_MAX_HEIGHT;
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
    if (!g_drm.ready || !g_drm.has_fb || !g_drm.bga)
        return -1;
    if (!drm_mode_supported(width, height, bpp))
        return -1;
    return drm_apply_mode(width, height, bpp);
}

static int32_t drm_op_set_mode_auto(uint32_t width, uint32_t height,
                                    uint32_t bpp)
{
    if (!g_drm.ready || !g_drm.has_fb || !g_drm.bga)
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
    uint32_t pitch = 0, size = 0;
    uint32_t bytes_step, offset = 0;
    unsigned i;
    drm_fb_slot_t *slot = 0;

    if (!g_drm.ready || !g_drm.has_fb || !g_drm.bga || g_drm.bpp != 32u)
        return -1;
    width = width ? width : g_drm.width;
    height = height ? height : g_drm.height;
    bpp = bpp ? bpp : g_drm.bpp;
    if (width != g_drm.width || height != g_drm.height ||
        bpp != g_drm.bpp || format != g_drm.format)
        return -1;
    if (flags != 0 && flags != DRM_FB_SCANOUT)
        return -1;
    if (drm_fb_size(width, height, bpp, &pitch, &size) != 0)
        return -1;
    bytes_step = (DRM_PAGE_SIZE / drm_gcd(pitch, DRM_PAGE_SIZE)) * pitch;
    if (bytes_step == 0 || size > g_drm.vram_size)
        return -1;

    for (i = 1; i < DRM_MAX_FBS; i++) {
        if (!g_drm.fbs[i].used) {
            slot = &g_drm.fbs[i];
            break;
        }
    }
    if (!slot)
        return -1;

    while ((uint64_t)offset + size <= g_drm.vram_size) {
        uint32_t next = 0;
        int conflict = 0;

        for (i = 0; i < DRM_MAX_FBS; i++) {
            drm_fb_slot_t *used = &g_drm.fbs[i];
            uint32_t end;

            if (!used->used)
                continue;
            end = used->offset + used->size;
            if (offset < end &&
                (uint64_t)offset + size > used->offset) {
                conflict = 1;
                if (end > next)
                    next = end;
            }
        }
        if (!conflict)
            break;
        if (next <= offset)
            return -1;
        offset = drm_align_up(next, bytes_step);
    }
    if ((uint64_t)offset + size > g_drm.vram_size)
        return -1;

    drm_zero(slot, sizeof(*slot));
    slot->used = 1;
    slot->width = width;
    slot->height = height;
    slot->bpp = bpp;
    slot->pitch = pitch;
    slot->format = format;
    slot->offset = offset;
    slot->size = size;
    slot->owner = owner;
    slot->flags = DRM_FB_SCANOUT;
    return (int32_t)((uint32_t)(slot - g_drm.fbs) + 1u);
}

static int32_t drm_op_fb_destroy(uint32_t id)
{
    drm_fb_slot_t *slot;

    if (!g_drm.ready || !g_drm.has_fb ||
        id == DRM_CONSOLE_FB_ID || id == g_drm.current_fb)
        return -1;
    slot = drm_fb_find(id);
    if (!slot)
        return -1;
    drm_zero(slot, sizeof(*slot));
    return 0;
}

static int32_t drm_op_fb_info(uint32_t id, struct sys_drm_fb_info *out)
{
    drm_fb_slot_t *slot;
    uint64_t phys;

    if (!out || !g_drm.ready || !g_drm.has_fb)
        return 0;
    slot = drm_fb_find(id);
    if (!slot)
        return 0;
    phys = g_drm.fb_base + (uint64_t)slot->offset;
    drm_zero(out, sizeof(*out));
    out->id = id;
    out->width = slot->width;
    out->height = slot->height;
    out->bpp = slot->bpp;
    out->pitch = slot->pitch;
    out->format = slot->format;
    out->size = slot->size;
    out->offset = slot->offset;
    out->phys_lo = (uint32_t)(phys & 0xFFFFFFFFu);
    out->phys_hi = (uint32_t)(phys >> 32);
    out->owner = slot->owner;
    out->flags = slot->flags |
                 (g_drm.current_fb == id ? DRM_FB_ACTIVE : 0u);
    return 1;
}

static int32_t drm_op_flip(uint32_t id, uint32_t flags)
{
    drm_fb_slot_t *slot;
    uint32_t y_offset, old_offset;

    if (!g_drm.ready || !g_drm.has_fb || !g_drm.bga || flags != 0)
        return -1;
    slot = drm_fb_find(id);
    if (!slot || slot->width != g_drm.width ||
        slot->height != g_drm.height || slot->pitch != g_drm.pitch ||
        slot->bpp != g_drm.bpp || slot->format != g_drm.format ||
        slot->offset % g_drm.pitch != 0)
        return -1;
    y_offset = slot->offset / g_drm.pitch;
    old_offset = drm_vbe_read(DRM_VBE_Y_OFFSET);
    drm_vbe_write(DRM_VBE_X_OFFSET, 0);
    drm_vbe_write(DRM_VBE_Y_OFFSET, (uint16_t)y_offset);
    if (drm_vbe_read(DRM_VBE_Y_OFFSET) != (uint16_t)y_offset) {
        drm_vbe_write(DRM_VBE_Y_OFFSET, (uint16_t)old_offset);
        return -1;
    }
    g_drm.current_fb = id;
    g_drm.page_flips++;
    return 0;
}

static int drm_kms_ops_modeset(uint32_t width, uint32_t height, uint32_t bpp)
{
    return (int)drm_op_set_mode(width, height, bpp);
}

static int drm_kms_ops_flip(uint32_t id, uint32_t flags)
{
    return (int)drm_op_flip(id, flags);
}

static int drm_kms_ops_fb_create(uint32_t width, uint32_t height,
                                 uint32_t format, uint32_t flags,
                                 uint32_t *id_out)
{
    int32_t id;

    if (!id_out)
        return -1;
    *id_out = 0u;
    id = drm_op_fb_create(width, height, 32u, format, flags, 0u);
    if (id <= 0)
        return id < 0 ? (int)id : -1;
    *id_out = (uint32_t)id;
    return 0;
}

static int drm_kms_ops_fb_destroy(uint32_t id)
{
    return (int)drm_op_fb_destroy(id);
}

static int drm_kms_ops_event_poll(void *out)
{
    (void)out;
    return 0;
}

static void drm_send_reply(uint32_t pid, uint32_t seq, int32_t status,
                           const void *data, uint32_t total)
{
    const uint8_t *src = (const uint8_t *)data;
    uint32_t offset = 0;
    uint8_t msg[DRM_RPC_MSG_MAX];
    unsigned tries;

    if (pid == 0)
        return;
    for (;;) {
        uint32_t chunk = total - offset;
        drm_rpc_chunk_t *h = (drm_rpc_chunk_t *)msg;

        if (chunk > DRM_RPC_CHUNK_DATA_MAX)
            chunk = DRM_RPC_CHUNK_DATA_MAX;
        h->seq = seq;
        h->status = status;
        h->offset = offset;
        h->total = total;
        if (chunk && src)
            drm_copy_bytes(msg + DRM_RPC_CHUNK_HDR_SIZE, src + offset, chunk);
        for (tries = 0; tries < 2000u; tries++) {
            if (delta_ipc_send((int)pid, DRM_RPC_RESP_TYPE, msg,
                               DRM_RPC_CHUNK_HDR_SIZE + chunk) == 0)
                break;
            delta_yield();
        }
        offset += chunk;
        if (offset >= total)
            break;
    }
}

static void drm_handle_request(const drm_rpc_request_t *req)
{
    uint8_t payload[128];
    uint32_t plen = 0;
    int32_t status = -1;

    drm_zero(payload, sizeof(payload));
    switch (req->op) {
    case DRM_RPC_OP_INIT:
        status = drm_op_init();
        break;
    case DRM_RPC_OP_INFO:
        status = drm_op_info((struct sys_drm_info *)payload);
        if (status == 1)
            plen = sizeof(struct sys_drm_info);
        break;
    case DRM_RPC_OP_MODE_GET:
        status = drm_op_mode_get(req->args[1], (struct sys_drm_mode *)payload);
        if (status == 1)
            plen = sizeof(struct sys_drm_mode);
        break;
    case DRM_RPC_OP_SET_MODE:
        status = drm_op_set_mode(req->args[1], req->args[2],
                                 req->args[3]);
        break;
    case DRM_RPC_OP_SET_MODE_AUTO:
        status = drm_op_set_mode_auto(req->args[1], req->args[2],
                                      req->args[3]);
        break;
    case DRM_RPC_OP_FB_CREATE:
        status = drm_op_fb_create(req->args[1], req->args[2], req->args[3],
                                  req->args[4], req->args[5], req->pid);
        break;
    case DRM_RPC_OP_FB_DESTROY:
        status = drm_op_fb_destroy(req->args[1]);
        break;
    case DRM_RPC_OP_FB_INFO:
        status = drm_op_fb_info(req->args[1],
                                (struct sys_drm_fb_info *)payload);
        if (status == 1)
            plen = sizeof(struct sys_drm_fb_info);
        break;
    case DRM_RPC_OP_FLIP:
        status = drm_op_flip(req->args[1], req->args[2]);
        break;
    case DRM_RPC_OP_SYNC:
        status = 0;
        break;
    default:
        status = -1;
        break;
    }
    drm_send_reply(req->pid, req->seq, status, plen ? payload : 0, plen);
}

static int drm_kms_driver_init(unsigned arg)
{
    (void)arg;
    if (!gpu_driver_desc_valid(&g_drm_kms_gpu_desc))
        return 1;
    delta_serial_print("DRM-KMS: external driver ready\n");
    return 0;
}

int delta_driver_service(void)
{
    unsigned i;

    for (i = 0; i < 32u; i++) {
        uint8_t buf[DRM_RPC_MSG_MAX];
        int n = delta_ipc_recv(DRM_RPC_REQ_TYPE, buf, sizeof(buf));

        if (n < (int)sizeof(drm_rpc_request_t))
            break;
        drm_handle_request((const drm_rpc_request_t *)buf);
    }
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return DELTA_DRIVER_SERVICE_WAIT;
}

DELTA_DRIVER_REGISTER("drm-kms", "1.0.0", "drm_kms",
                      drm_kms_driver_init, 0);
