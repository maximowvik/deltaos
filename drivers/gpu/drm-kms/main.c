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
#include "gpu/gpu_plane.h"
#include "libdelta.h"
#include "kernel/drm_rpc.h"
#include "kernel/gpu3d_rpc.h"
#include "boot/bootinfo.h"

#define DRM_CARD_NAME       "card0"
#define DRM_MAX_WIDTH       1920u
#define DRM_MAX_HEIGHT      1200u
/* Пул VRAM, который драйвер фактически мапит: не весь адаптер (там бывает
 * 2 GiB / 512 MiB / 56 MiB), а только нужный объём под кадры + overlay/cursor
 * (маппинг > 32 MiB не нужен и может не влезть в адресное окно). */
#define DRM_VRAM_MAP_CAP     (32u * 1024u * 1024u)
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
static int drm_kms_ops_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                            uint32_t argb);
static int drm_kms_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                            uint32_t dy, uint32_t w, uint32_t h);
static int drm_kms_ops_blit_locked(uint32_t dx, uint32_t dy,
                                   const uint32_t *src, uint32_t w,
                                   uint32_t h);
static int drm_kms_ops_vblank_wait(uint32_t timeout_ms);

static const gpu_driver_ops_t g_drm_kms_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    drm_kms_ops_modeset,
    drm_kms_ops_flip,
    drm_kms_ops_fb_create,
    drm_kms_ops_fb_destroy,
    drm_kms_ops_event_poll,
    drm_kms_ops_fill,
    drm_kms_ops_copy,
    0,
    drm_kms_ops_blit_locked,
    0, /* cursor_set: только аппаратный cursor plane, у VBE его нет */
    drm_kms_ops_vblank_wait
};

static gpu_driver_desc_t g_drm_kms_gpu_desc = {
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

/* 9.5.4: planes/2D/vblank state. VRAM mapped once for direct 2D
 * fill/copy/blit. Курсор не сохраняется/восстанавливается драйвером в
 * scanout FB: курсорная плоскость объявляется только при наличии
 * аппаратного cursor plane, иначе курсор рисует композитор в RAM-тени. */
static unsigned char *g_drm_vram;
static struct sys_drm_plane_info g_planes[DRM_PLANE_COUNT];
static gpu_vblank_pacer_t g_vblank;
static uint32_t g_vblank_waits;
static uint32_t g_2d_ops;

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
    /* Границы в 64 битах: 4u*1024u*1024u*1024u в 32-битной арифметике
     * переполняется в 0, из-за чего проверка диапазона всегда ложно. */
    const uint64_t vram_min = 1ull * 1024ull * 1024ull;
    const uint64_t vram_max = 4ull * 1024ull * 1024ull * 1024ull;

    /* VirtualBox при 32-битном чтении DATA-порта возвращает размер VRAM,
     * если выбранный ID отличается от CFG. Для QEMU/Bochs это значение
     * отбраковывается по диапазону, и используется VBE-регистр 64K. */
    bytes = (uint32_t)delta_drv_io_read(DRM_VBE_DATA_PORT, 4);
    /* Акцептуем любой разумный объём: 512 MiB / 2 GiB / 56 MiB — иначе
     * система теряла бы реальный размер адаптера и падала на 16 MiB
     * fallback, даже когда адаптер имеет сотни МиБ VRAM. */
    if ((uint64_t)bytes >= vram_min && (uint64_t)bytes <= vram_max)
        return bytes;
    blocks = drm_vbe_read(0x0Au);
    if (blocks) {
        uint64_t b = (uint64_t)blocks * 65536ull;
        if (b >= vram_min && b <= vram_max)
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

static int drm_vbox_cursor_pid(void)
{
    int pid = delta_find_process("vboxvideo.drv");
    if (pid <= 0)
        pid = delta_find_process("vboxvideo");
    return pid;
}

static int drm_cursor_available(void)
{
    /* Аппаратный alpha-курсор есть только у VMSVGA (15AD:0405) и
     * реализуется драйвером vboxvideo через GPU3D RPC. */
    if (delta_drv_pci_find(0x15ADu, 0x0405u) < 0)
        return 0;
    return drm_vbox_cursor_pid() > 0 ? 1 : 0;
}

static int drm_cursor_rpc(const uint32_t args[6])
{
    gpu3d_rpc_request_t req;
    gpu3d_rpc_response_t resp;
    static uint32_t seq = 1u;
    int pid = drm_vbox_cursor_pid();
    int n;
    unsigned i;

    if (pid <= 0)
        return -1;
    for (i = 0u; i < sizeof(req); i++)
        ((uint8_t *)&req)[i] = 0;
    req.seq = seq++;
    if (seq == 0u)
        seq = 1u;
    req.op = GPU3D_RPC_OP_SVGA3_CURSOR;
    for (i = 0u; i < 6u; i++)
        req.args[i] = args[i];
    if (delta_ipc_send(pid, GPU3D_RPC_REQ_TYPE, &req, sizeof(req)) != 0)
        return -1;
    if (delta_ipc_wait(GPU3D_RPC_RESP_TYPE, 100u) <= 0)
        return -1;
    n = delta_ipc_recv(GPU3D_RPC_RESP_TYPE, &resp, sizeof(resp));
    if (n < (int)sizeof(resp) || resp.seq != req.seq || resp.status != 0)
        return -1;
    return 0;
}

static int drm_overlay_available(void)
{
    /* Настоящих аппаратных overlay-плоскостей на VBE нет; программная
     * эмуляция давала двойную попиксельную копию окна через VRAM. */
    return 0;
}

static uint32_t drm_overlay_pixel_argb(uint32_t format, uint32_t raw)
{
    if (format == DELTA_FMT_ARGB8888_LE)
        return raw;
    if (format == DELTA_FMT_XBGR8888_LE)
        return 0xFF000000u |
               ((raw & 0x000000FFu) << 16) |
               (raw & 0x0000FF00u) |
               ((raw & 0x00FF0000u) >> 16);
    return 0xFF000000u | (raw & 0x00FFFFFFu);
}

static int drm_map_vram(void)
{
    void *p;

    if (g_drm_vram)
        return 0;
    if (!g_drm.has_fb || !g_drm.bga || !g_drm.fb_base ||
        g_drm.vram_size < DRM_PAGE_SIZE)
        return -1;
    /* VRAM — обычная RAM эмулятора: кэшируемый WB-маппинг вместо
     * uncached MMIO (PCD|PWT). MMIO-регистры VBE по-прежнему идут через
     * port I/O. При недоступности WB — откат на прежний mmio_map. */
    p = delta_drv_vram_map(g_drm.fb_base, g_drm.vram_size);
    if (!p)
        p = delta_drv_mmio_map(g_drm.fb_base, g_drm.vram_size);
    if (!p)
        return -1;
    g_drm_vram = (unsigned char *)p;
    return 0;
}

static uint8_t *drm_primary_ptr(void)
{
    drm_fb_slot_t *slot = drm_fb_find(g_drm.current_fb);

    if (!slot || !g_drm_vram)
        return 0;
    return g_drm_vram + slot->offset;
}

static int drm_primary_2d_ok(void)
{
    return drm_primary_ptr() != 0 && g_drm.bpp == 32u &&
           gpu_plane_format_valid(g_drm.format);
}

static void drm_planes_init(void)
{
    unsigned i;

    drm_zero(g_planes, sizeof(g_planes));
    for (i = 0; i < DRM_PLANE_COUNT; i++)
        g_planes[i].plane = i;
    g_planes[DRM_PLANE_PRIMARY].supported = g_drm.has_fb ? 1u : 0u;
    g_planes[DRM_PLANE_PRIMARY].fb_id = g_drm.current_fb;
    g_planes[DRM_PLANE_PRIMARY].width = g_drm.width;
    g_planes[DRM_PLANE_PRIMARY].height = g_drm.height;
    g_planes[DRM_PLANE_PRIMARY].flags =
        g_drm.has_fb ? DRM_PLANE_F_ENABLE : 0u;
    g_planes[DRM_PLANE_CURSOR].supported =
        drm_cursor_available() ? 1u : 0u;
    for (i = DRM_PLANE_OVERLAY; i < DRM_PLANE_COUNT; i++)
        g_planes[i].supported = drm_overlay_available() ? 1u : 0u;
    gpu_vblank_init(&g_vblank, GPU_PLANE_REFRESH_DEFAULT_HZ);
}

/* Программная эмуляция overlay-плоскостей: перед flip накладываем
 * включённые overlay FB на целевой scanout FB (снизу вверх по индексу
 * плоскости). В будущем этот шаг заменяется командами GPU 2D/3D. */
static void drm_planes_composite(uint32_t target_id)
{
    drm_fb_slot_t *dst_slot;
    uint8_t *dst;
    uint32_t p;

    if (!drm_overlay_available())
        return;
    dst_slot = drm_fb_find(target_id);
    if (!dst_slot || !g_drm_vram || !gpu_plane_format_valid(g_drm.format))
        return;
    dst = g_drm_vram + dst_slot->offset;
    for (p = DRM_PLANE_OVERLAY; p < DRM_PLANE_COUNT; p++) {
        struct sys_drm_plane_info *pl = &g_planes[p];
        drm_fb_slot_t *src_slot;
        uint8_t *src;
        uint32_t sw, sh;
        int32_t x0, y0, x1, y1;

        if (!(pl->flags & DRM_PLANE_F_ENABLE) || !pl->fb_id)
            continue;
        src_slot = drm_fb_find(pl->fb_id);
        if (!src_slot || !(src_slot->flags & DRM_FB_OVERLAY) ||
            !src_slot->width || !src_slot->height ||
            src_slot->format > DELTA_FMT_ARGB8888_LE ||
            pl->width == 0u || pl->height == 0u)
            continue;
        src = g_drm_vram + src_slot->offset;
        sw = src_slot->width;
        sh = src_slot->height;
        x0 = pl->x;
        y0 = pl->y;
        x1 = pl->x + (int32_t)pl->width;
        y1 = pl->y + (int32_t)pl->height;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > (int32_t)g_drm.width) x1 = (int32_t)g_drm.width;
        if (y1 > (int32_t)g_drm.height) y1 = (int32_t)g_drm.height;
        if (x0 >= x1 || y0 >= y1)
            continue;
        /* Быстрый путь 1:1 без масштабирования и без альфа-канала. */
        if (pl->width == sw && pl->height == sh &&
            x0 == pl->x && y0 == pl->y &&
            x1 == pl->x + (int32_t)pl->width &&
            y1 == pl->y + (int32_t)pl->height &&
            src_slot->format == g_drm.format &&
            src_slot->format != DELTA_FMT_ARGB8888_LE) {
            uint32_t yy;
            for (yy = 0u; yy < sh; yy++) {
                uint32_t *drow = (uint32_t *)(dst +
                                    (uint64_t)((uint32_t)y0 + yy) *
                                    dst_slot->pitch);
                const uint32_t *srow = (const uint32_t *)(src +
                                    (uint64_t)yy * src_slot->pitch);
                uint32_t xx;
                for (xx = 0u; xx < sw; xx++)
                    drow[(uint32_t)x0 + xx] = srow[xx];
            }
            continue;
        }
        {
            int32_t y;
            for (y = y0; y < y1; y++) {
                uint32_t sy = (uint32_t)(((int64_t)(y - pl->y) * sh) /
                                         pl->height);
                uint32_t *drow = (uint32_t *)(dst +
                                    (uint64_t)(uint32_t)y *
                                    dst_slot->pitch);
                int32_t x;
                if (sy >= sh) sy = sh - 1u;
                for (x = x0; x < x1; x++) {
                    uint32_t sx = (uint32_t)(((int64_t)(x - pl->x) * sw) /
                                             pl->width);
                    uint32_t raw;
                    uint32_t argb;
                    if (sx >= sw) sx = sw - 1u;
                    raw = ((const uint32_t *)(src +
                           (uint64_t)sy * src_slot->pitch))[sx];
                    argb = drm_overlay_pixel_argb(src_slot->format, raw);
                    drow[(uint32_t)x] = gpu_plane_blend_pixel(
                        drow[(uint32_t)x], argb, g_drm.format);
                }
            }
        }
    }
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
    if (g_drm.vram_size > DRM_VRAM_MAP_CAP)
        g_drm.vram_size = DRM_VRAM_MAP_CAP;
    g_drm.current_fb = DRM_CONSOLE_FB_ID;
    drm_setup_console_fb();
    if (!g_drm.bga || g_drm.fbs[0].size > g_drm.vram_size)
        g_drm.vram_size = g_drm.fbs[0].size;
    if (g_drm.vram_size > DRM_VRAM_MAP_CAP)
        g_drm.vram_size = DRM_VRAM_MAP_CAP;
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
    drm_planes_init();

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

    g_drm_vram = 0;
    if (!drm_attach_fb())
        return 0;
    /* Драйвер экрана (vboxvideo/qemu-vga/прошивка) уже выбрал доступное
     * разрешение — сохраняем его и не перезаписываем максимумом из
     * статического списка. Modeset по умолчанию нужен только если
     * текущий режим явно непригоден (например, 8bpp). */
    /* L0.8: для отладки производительности предпочитаем 1280x720 вместо
     * 1280x1024 (в 2.2 раза меньше пикселей), если доступен Bochs VBE. */
    if (g_drm.bga && g_drm.width == 1280u && g_drm.height == 1024u) {
        if (drm_op_set_mode(1280u, 720u, 32u) != 0)
            (void)drm_op_set_mode(g_drm.width, g_drm.height, g_drm.bpp);
    }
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
    (void)drm_map_vram();
    drm_planes_init();
    g_drm_kms_gpu_desc.caps =
        GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
        GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
        GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_FB_POOL |
        GPU_DRIVER_CAP_VBLANK;
    if (drm_primary_2d_ok())
        g_drm_kms_gpu_desc.caps |= GPU_DRIVER_CAP_ACCEL2D;
    if (drm_cursor_available())
        g_drm_kms_gpu_desc.caps |= GPU_DRIVER_CAP_CURSOR_PLANE |
                                   GPU_DRIVER_CAP_HW_CURSOR;
    if (drm_overlay_available())
        g_drm_kms_gpu_desc.caps |= GPU_DRIVER_CAP_OVERLAY_PLANE;
    if (!drm_cursor_available() && !drm_overlay_available())
        delta_serial_print(drm_primary_2d_ok() ?
            "DRM-KMS: planes primary=1 cursor=0 overlay=0 accel2d=1 vblank=sw\n" :
            "DRM-KMS: planes primary=1 cursor=0 overlay=0 accel2d=0 vblank=sw\n");
    else if (drm_overlay_available())
        delta_serial_print(drm_cursor_available() ?
            "DRM-KMS: planes primary=1 cursor=1 overlay=1 accel2d=1 vblank=sw\n" :
            "DRM-KMS: planes primary=1 cursor=0 overlay=1 accel2d=1 vblank=sw\n");
    else
        delta_serial_print(drm_cursor_available() ?
            "DRM-KMS: planes primary=1 cursor=1 overlay=0 accel2d=1 vblank=sw\n" :
            "DRM-KMS: planes primary=1 cursor=0 overlay=0 accel2d=1 vblank=sw\n");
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
                DRM_CAP_VBLANK |
                (g_drm.bga ? (DRM_CAP_MODESET | DRM_CAP_PAGE_FLIP) : 0u) |
                (drm_cursor_available() ?
                 (DRM_CAP_CURSOR_PLANE | DRM_CAP_HW_CURSOR) : 0u) |
                (drm_overlay_available() ? DRM_CAP_OVERLAY_PLANE : 0u);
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

    if (!g_drm.ready || !g_drm.has_fb)
        return -1;
    /* L2.4: offscreen/render BO (render-node FB_CREATE). */
    if (flags & (DRM_FB_OFFSCREEN | DRM_FB_RENDER)) {
        if ((flags & ~(DRM_FB_OFFSCREEN | DRM_FB_RENDER)) != 0u ||
            bpp != 32u || width == 0u || height == 0u ||
            width > 4096u || height > 2160u ||
            format > DELTA_FMT_ARGB8888_LE)
            return -1;
        if (drm_fb_size(width, height, bpp, &pitch, &size) != 0)
            return -1;
        bytes_step = (DRM_PAGE_SIZE / drm_gcd(pitch, DRM_PAGE_SIZE)) * pitch;
        if (bytes_step == 0u || size > g_drm.vram_size)
            return -1;
        for (i = 1u; i < DRM_MAX_FBS; i++) {
            if (!g_drm.fbs[i].used) {
                slot = &g_drm.fbs[i];
                break;
            }
        }
        if (!slot)
            return -1;
        while ((uint64_t)offset + size <= g_drm.vram_size) {
            uint32_t next = 0u;
            int conflict = 0;
            for (i = 0u; i < DRM_MAX_FBS; i++) {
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
        slot->flags = flags;
        /* GFX-011: новый VRAM-буфер обнуляется до выдачи handle. */
        if (g_drm_vram && size)
            drm_zero(g_drm_vram + offset, size);
        return (int32_t)((uint32_t)(slot - g_drm.fbs) + 1u);
    }
    if (flags & DRM_FB_OVERLAY) {
        if ((flags & ~(DRM_FB_OVERLAY | DRM_FB_OFFSCREEN)) != 0u ||
            !drm_overlay_available() || g_drm.bpp != 32u || bpp != 32u ||
            width == 0u || height == 0u ||
            width > g_drm.width || height > g_drm.height ||
            format > DELTA_FMT_ARGB8888_LE)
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
        slot->flags = DRM_FB_OVERLAY | (flags & DRM_FB_OFFSCREEN);
        /* GFX-011: новый VRAM-буфер обнуляется до выдачи handle. */
        if (g_drm_vram && size)
            drm_zero(g_drm_vram + offset, size);
        return (int32_t)((uint32_t)(slot - g_drm.fbs) + 1u);
    }
    if (flags & DRM_FB_CURSOR) {
        if ((flags & ~DRM_FB_CURSOR) != 0u || !g_drm.bga ||
            !g_drm_vram || g_drm.bpp != 32u ||
            width != GPU_PLANE_CURSOR_MAX || height != GPU_PLANE_CURSOR_MAX ||
            bpp != 32u || format != DELTA_FMT_ARGB8888_LE)
            return -1;
        pitch = GPU_PLANE_CURSOR_MAX * 4u;
        size = GPU_PLANE_CURSOR_BYTES;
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
                if (offset < end && (uint64_t)offset + size > used->offset) {
                    conflict = 1;
                    if (end > next)
                        next = end;
                }
            }
            if (!conflict)
                break;
            if (next <= offset)
                return -1;
            offset = drm_align_up(next, DRM_PAGE_SIZE);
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
        slot->flags = DRM_FB_CURSOR;
        /* GFX-011: новый VRAM-буфер обнуляется до выдачи handle. */
        if (g_drm_vram && size)
            drm_zero(g_drm_vram + offset, size);
        return (int32_t)((uint32_t)(slot - g_drm.fbs) + 1u);
    }
    if (!g_drm.bga || g_drm.bpp != 32u)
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
    /* GFX-011: новый VRAM-буфер обнуляется до выдачи handle. */
    if (g_drm_vram && size)
        drm_zero(g_drm_vram + offset, size);
    return (int32_t)((uint32_t)(slot - g_drm.fbs) + 1u);
}

static int32_t drm_op_fb_destroy(uint32_t id)
{
    drm_fb_slot_t *slot;

    if (!g_drm.ready || !g_drm.has_fb ||
        id == DRM_CONSOLE_FB_ID || id == g_drm.current_fb)
        return -1;
    if (g_planes[DRM_PLANE_CURSOR].fb_id == id &&
        (g_planes[DRM_PLANE_CURSOR].flags & DRM_PLANE_F_ENABLE))
        return -1;
    {
        uint32_t p;
        for (p = DRM_PLANE_OVERLAY; p < DRM_PLANE_COUNT; p++) {
            if (g_planes[p].fb_id == id &&
                (g_planes[p].flags & DRM_PLANE_F_ENABLE))
                return -1;
        }
    }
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

/* L0.7: очередь фоновых flip. Каждый запрос несёт fence, который драйвер
 * сигналит через ядро только после фактического VBE page flip. */
#define DRM_PENDING_FLIPS 8u
typedef struct drm_pending_flip {
    uint32_t id;
    uint32_t flags;
    uint32_t fence_id;
    uint32_t generation;
} drm_pending_flip_t;
static drm_pending_flip_t g_pending_flips[DRM_PENDING_FLIPS];
static uint32_t g_pending_flip_head;
static uint32_t g_pending_flip_count;

static int drm_flip_valid(uint32_t id, uint32_t flags)
{
    drm_fb_slot_t *slot;
    if (!g_drm.ready || !g_drm.has_fb || !g_drm.bga || flags != 0)
        return 0;
    slot = drm_fb_find(id);
    if (!slot || (slot->flags & DRM_FB_CURSOR) ||
        slot->width != g_drm.width ||
        slot->height != g_drm.height || slot->pitch != g_drm.pitch ||
        slot->bpp != g_drm.bpp || slot->format != g_drm.format ||
        slot->offset % g_drm.pitch != 0)
        return 0;
    return 1;
}

static int32_t drm_op_flip(uint32_t id, uint32_t flags)
{
    drm_fb_slot_t *slot;
    uint32_t y_offset, old_offset;

    if (!drm_flip_valid(id, flags))
        return -1;
    slot = drm_fb_find(id);

    /* Сначала полностью готовим целевой FB и только затем переключаем
     * scanout. Курсор — отдельная аппаратная плоскость (если доступна)
     * либо рисуется композитором в RAM-тени: драйвер не сохраняет и не
     * восстанавливает пиксели курсора в scanout FB на каждом flip. */
    drm_planes_composite(id);

    y_offset = slot->offset / g_drm.pitch;
    old_offset = drm_vbe_read(DRM_VBE_Y_OFFSET);
    drm_vbe_write(DRM_VBE_X_OFFSET, 0);
    drm_vbe_write(DRM_VBE_Y_OFFSET, (uint16_t)y_offset);
    if (drm_vbe_read(DRM_VBE_Y_OFFSET) != (uint16_t)y_offset) {
        drm_vbe_write(DRM_VBE_Y_OFFSET, (uint16_t)old_offset);
        return -1;
    }
    g_drm.current_fb = id;
    g_planes[DRM_PLANE_PRIMARY].fb_id = id;
    g_planes[DRM_PLANE_PRIMARY].width = g_drm.width;
    g_planes[DRM_PLANE_PRIMARY].height = g_drm.height;
    g_planes[DRM_PLANE_PRIMARY].flags = DRM_PLANE_F_ENABLE;
    g_planes[DRM_PLANE_PRIMARY].supported = 1u;
    g_drm.page_flips++;
    return 0;
}

/* L0.7: асинхронная очередь flip. Клиент получает ответ сразу, а дорогой
 * VBE I/O выполняется после yield (уже параллельно подготовке следующего
 * кадра композитором). Очередь сохраняет fence каждого запроса. */
static int32_t drm_queue_flip(uint32_t id, uint32_t flags,
                              uint32_t fence_id, uint32_t generation)
{
    uint32_t idx;

    if (!drm_flip_valid(id, flags))
        return -1;
    if (g_pending_flip_count >= DRM_PENDING_FLIPS)
        return -1;
    idx = (g_pending_flip_head + g_pending_flip_count) % DRM_PENDING_FLIPS;
    g_pending_flips[idx].id = id;
    g_pending_flips[idx].flags = flags;
    g_pending_flips[idx].fence_id = fence_id;
    g_pending_flips[idx].generation = generation;
    g_pending_flip_count++;
    return 0;
}

static void drm_process_pending_flip(void)
{
    while (g_pending_flip_count > 0u) {
        drm_pending_flip_t f = g_pending_flips[g_pending_flip_head];
        g_pending_flip_head = (g_pending_flip_head + 1u) % DRM_PENDING_FLIPS;
        g_pending_flip_count--;
        (void)drm_op_flip(f.id, f.flags);
        if (f.fence_id != 0u)
            (void)delta_drv_drm_flip_done(f.fence_id, f.generation);
    }
}

static int32_t drm_op_plane_set(uint32_t plane, uint32_t fb_id,
                                int32_t x, int32_t y,
                                uint32_t w, uint32_t h,
                                int32_t hot_x, int32_t hot_y,
                                uint32_t flags)
{
    (void)hot_x;
    (void)hot_y;
    if (!g_drm.ready || !g_drm.has_fb || plane >= DRM_PLANE_COUNT)
        return -1;
    if (plane == DRM_PLANE_PRIMARY) {
        if ((flags & DRM_PLANE_F_ENABLE) == 0u || fb_id == 0u)
            return -1;
        if (drm_op_flip(fb_id, 0) != 0)
            return -1;
        g_planes[DRM_PLANE_PRIMARY].fb_id = fb_id;
        g_planes[DRM_PLANE_PRIMARY].x = 0;
        g_planes[DRM_PLANE_PRIMARY].y = 0;
        g_planes[DRM_PLANE_PRIMARY].width = g_drm.width;
        g_planes[DRM_PLANE_PRIMARY].height = g_drm.height;
        g_planes[DRM_PLANE_PRIMARY].flags = DRM_PLANE_F_ENABLE;
        g_planes[DRM_PLANE_PRIMARY].supported = 1u;
        return 0;
    }
    if (plane == DRM_PLANE_CURSOR) {
        struct fb_placeholder { int unused; };
        drm_fb_slot_t *slot = 0;
        uint32_t args[6] = { 0, 0, 0, 0, 0, 0 };
        uint32_t cw, ch;
        uint64_t phys;
        int enabled = (flags & DRM_PLANE_F_ENABLE) != 0u && fb_id != 0u;

        if (!drm_cursor_available())
            return -1;
        if (enabled) {
            slot = drm_fb_find(fb_id);
            if (!slot || !(slot->flags & DRM_FB_CURSOR))
                return -1;
            cw = w ? w : slot->width;
            ch = h ? h : slot->height;
            if (cw == 0u || ch == 0u || cw > 64u || ch > 64u)
                return -1;
            phys = g_drm.fb_base + slot->offset;
            args[0] = (uint32_t)phys;
            args[1] = (uint32_t)(phys >> 32);
            args[2] = (uint32_t)(uint16_t)(int16_t)x |
                      ((uint32_t)(uint16_t)(int16_t)y << 16);
            args[3] = cw | (ch << 16);
            args[4] = ((uint32_t)hot_x & 0xFFFFu) |
                      (((uint32_t)hot_y & 0xFFFFu) << 16);
            args[5] = 1u;
        }
        if (drm_cursor_rpc(args) != 0)
            return -1;
        drm_zero(&g_planes[plane], sizeof(g_planes[plane]));
        g_planes[plane].plane = plane;
        g_planes[plane].supported = 1u;
        g_planes[plane].hw_cursor = 1u;
        if (enabled) {
            g_planes[plane].fb_id = fb_id;
            g_planes[plane].x = x;
            g_planes[plane].y = y;
            g_planes[plane].width = w ? w : slot->width;
            g_planes[plane].height = h ? h : slot->height;
            g_planes[plane].flags = flags;
        }
        return 0;
    }
    if (plane >= DRM_PLANE_OVERLAY && plane < DRM_PLANE_COUNT) {
        drm_fb_slot_t *slot;
        if (!drm_overlay_available())
            return -1;
        drm_zero(&g_planes[plane], sizeof(g_planes[plane]));
        g_planes[plane].plane = plane;
        g_planes[plane].supported = 1u;
        if ((flags & DRM_PLANE_F_ENABLE) == 0u || fb_id == 0u)
            return 0;
        slot = drm_fb_find(fb_id);
        if (!slot || !(slot->flags & DRM_FB_OVERLAY) ||
            slot->format > DELTA_FMT_ARGB8888_LE)
            return -1;
        if (w == 0u) w = slot->width;
        if (h == 0u) h = slot->height;
        if (w == 0u || h == 0u || w > 4096u || h > 4096u)
            return -1;
        g_planes[plane].fb_id = fb_id;
        g_planes[plane].x = x;
        g_planes[plane].y = y;
        g_planes[plane].width = w;
        g_planes[plane].height = h;
        g_planes[plane].flags = DRM_PLANE_F_ENABLE;
        return 0;
    }
    return -1;
}

static int32_t drm_op_plane_get(uint32_t plane, struct sys_drm_plane_info *out)
{
    if (!out || !g_drm.ready || !g_drm.has_fb ||
        plane >= DRM_PLANE_COUNT)
        return 0;
    *out = g_planes[plane];
    out->plane = plane;
    if (plane == DRM_PLANE_PRIMARY) {
        out->supported = 1u;
        out->fb_id = g_drm.current_fb;
        out->x = 0;
        out->y = 0;
        out->width = g_drm.width;
        out->height = g_drm.height;
        out->flags = DRM_PLANE_F_ENABLE;
    } else if (plane == DRM_PLANE_CURSOR) {
        out->supported = drm_cursor_available() ? 1u : 0u;
        out->hw_cursor = drm_cursor_available() ? 1u : 0u;
    } else if (plane >= DRM_PLANE_OVERLAY && plane < DRM_PLANE_COUNT) {
        out->supported = drm_overlay_available() ? 1u : 0u;
        out->plane = plane;
    } else {
        out->supported = 0u;
    }
    return 1;
}

static int32_t drm_op_vblank_wait(uint32_t timeout_ms)
{
    uint32_t now, deadline, start, limit;

    if (!g_drm.ready || !g_drm.has_fb)
        return -1;
    now = delta_uptime_ms();
    deadline = gpu_vblank_next_ms(&g_vblank, now);
    if (deadline == now) {
        gpu_vblank_mark(&g_vblank, now);
        g_vblank_waits++;
        return 0;
    }
    limit = timeout_ms ? timeout_ms : 1000u;
    start = now;
    for (;;) {
        uint32_t cur = delta_uptime_ms();
        uint32_t elapsed = cur - start;
        uint32_t remain;
        if ((int32_t)(cur - deadline) >= 0)
            break;
        if (elapsed >= limit)
            return -1;
        remain = deadline - cur;
        if (remain > limit - elapsed)
            remain = limit - elapsed;
        if (remain == 0u)
            return -1;
        delta_sleep(remain);
    }
    gpu_vblank_mark(&g_vblank, delta_uptime_ms());
    g_vblank_waits++;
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

static int drm_kms_ops_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                            uint32_t argb)
{
    uint8_t *fb;

    if (!drm_primary_2d_ok())
        return -1;
    fb = drm_primary_ptr();
    if (gpu_plane_fill(fb, g_drm.width, g_drm.height, g_drm.pitch,
                       g_drm.format, (int32_t)x, (int32_t)y, w, h,
                       argb) != 0)
        return -1;
    g_2d_ops++;
    return 0;
}

static int drm_kms_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                            uint32_t dy, uint32_t w, uint32_t h)
{
    uint8_t *fb;

    if (!drm_primary_2d_ok())
        return -1;
    fb = drm_primary_ptr();
    if (gpu_plane_copy(fb, g_drm.width, g_drm.height, g_drm.pitch,
                       g_drm.format, sx, sy, dx, dy, w, h) != 0)
        return -1;
    g_2d_ops++;
    return 0;
}

static int drm_kms_ops_blit_locked(uint32_t dx, uint32_t dy,
                                   const uint32_t *src, uint32_t w,
                                   uint32_t h)
{
    uint8_t *fb;

    if (!drm_primary_2d_ok())
        return -1;
    fb = drm_primary_ptr();
    if (gpu_plane_blit(fb, g_drm.width, g_drm.height, g_drm.pitch,
                       g_drm.format, dx, dy, src, w, h) != 0)
        return -1;
    g_2d_ops++;
    return 0;
}

static int drm_kms_ops_vblank_wait(uint32_t timeout_ms)
{
    return (int)drm_op_vblank_wait(timeout_ms);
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
    int no_reply = 0;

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
        status = drm_queue_flip(req->args[1], req->args[2],
                                req->args[3], req->args[4]);
        break;
    case DRM_RPC_OP_FLIP_ASYNC:
        status = drm_queue_flip(req->args[1], req->args[2],
                                req->args[3], req->args[4]);
        no_reply = 1;
        break;
    case DRM_RPC_OP_SYNC:
        status = 0;
        break;
    case DRM_RPC_OP_PLANE_SET: {
        int32_t x = (int16_t)(req->args[3] & 0xFFFFu);
        int32_t y = (int16_t)((req->args[3] >> 16) & 0xFFFFu);
        uint32_t w = req->args[4] & 0xFFFFu;
        uint32_t h = (req->args[4] >> 16) & 0xFFFFu;
        int32_t hx = (int32_t)(req->args[5] & 0xFFu);
        int32_t hy = (int32_t)((req->args[5] >> 8) & 0xFFu);
        uint32_t flags = req->args[5] >> 16;
        status = drm_op_plane_set(req->args[1], req->args[2],
                                  x, y, w, h, hx, hy, flags);
        break;
    }
    case DRM_RPC_OP_PLANE_GET:
        status = drm_op_plane_get(req->args[1],
                                  (struct sys_drm_plane_info *)payload);
        if (status == 1)
            plen = sizeof(struct sys_drm_plane_info);
        break;
    case DRM_RPC_OP_VBLANK_WAIT:
        status = drm_op_vblank_wait(req->args[1]);
        break;
    default:
        status = -1;
        break;
    }
    if (req->op == DRM_RPC_OP_FLIP_ASYNC) {
        if (status == 0) {
            /* Даём композитору начать следующий кадр, затем выполняем
             * дорогой VBE flip и сигналим fence его завершения. */
            delta_yield();
            drm_process_pending_flip();
        }
        return;
    }
    if (req->op == DRM_RPC_OP_FLIP && status == 0)
        drm_process_pending_flip();
    if (!no_reply)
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
