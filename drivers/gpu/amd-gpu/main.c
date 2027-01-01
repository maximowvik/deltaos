/* amd-gpu — внешний DRM/KMS-драйвер AMD/ATI GPU (vendor 0x1002).
 *
 * Драйвер работает с уже активным firmware framebuffer (UEFI GOP или
 * legacy VBE, переданным загрузчиком/ядром через SYS_DRV_FB_GET) и
 * предоставляет общий контракт gpu_driver_ops_t: software 2D
 * fill/copy/blit, software cursor и vblank-пейсер. Аппаратный modeset
 * AMD display engine не выполняется: при несовпадении запрошенного
 * режима с активным modeset возвращает ошибку, чтобы не повредить
 * состояние дисплея. PCI BAR0/BAR2 читаются для диагностики, MMIO-запись
 * в GPU-регистры не выполняется.
 *
 * Интеграция: etc/drivers.conf и programs/delta-driver/main.c загружают
 * пакет по политике `pci-vendor:1002` (см. sys_hw_match). */

#include "driver_entry.h"
#include "gpu/gpu_driver.h"
#include "gpu/gpu_plane.h"
#include "libdelta.h"
#include "boot/bootinfo.h"
#include "amd_gpu_ids.h"

#define AMD_GPU_MAX_WIDTH       3840u
#define AMD_GPU_MAX_HEIGHT      2160u
#define AMD_GPU_MMIO_PROBE_SIZE 0x10000u
#define AMD_GPU_FB_MAX_BYTES    0x4000000ULL

static uint8_t *g_fb_map;
static uint32_t g_fb_width;
static uint32_t g_fb_height;
static uint32_t g_fb_pitch;
static gpu_sw_cursor_t g_sw_cursor;
static gpu_vblank_pacer_t g_vblank;

static int amd_ops_modeset(uint32_t width, uint32_t height, uint32_t bpp);
static int amd_ops_flip(uint32_t id, uint32_t flags);
static int amd_ops_fb_create(uint32_t width, uint32_t height,
                             uint32_t format, uint32_t flags,
                             uint32_t *id_out);
static int amd_ops_fb_destroy(uint32_t id);
static int amd_ops_event_poll(void *out);
static int amd_ops_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                        uint32_t argb);
static int amd_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy,
                        uint32_t w, uint32_t h);
static int amd_ops_blit_locked(uint32_t dx, uint32_t dy,
                               const uint32_t *src, uint32_t w, uint32_t h);
static int amd_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
                              uint32_t h, const uint32_t *argb);
static int amd_ops_vblank_wait(uint32_t timeout_ms);

static const gpu_driver_ops_t g_amd_gpu_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    amd_ops_modeset,
    amd_ops_flip,
    amd_ops_fb_create,
    amd_ops_fb_destroy,
    amd_ops_event_poll,
    amd_ops_fill,
    amd_ops_copy,
    0,
    amd_ops_blit_locked,
    amd_ops_cursor_set,
    amd_ops_vblank_wait
};

static gpu_driver_desc_t g_amd_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "amd-gpu", "1.0.0", "drm_kms",
    AMD_GPU_VENDOR_ID, 0u,
    AMD_GPU_MAX_WIDTH, AMD_GPU_MAX_HEIGHT,
    GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
    GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
    GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_MMIO |
    GPU_DRIVER_CAP_VBLANK,
    &g_amd_gpu_ops
};

static uint32_t amd_pci_read(unsigned pci, unsigned offset)
{
    return delta_drv_pci_read(pci, offset);
}

static uint64_t amd_pci_bar(unsigned pci, unsigned offset)
{
    uint32_t low = amd_pci_read(pci, offset);
    uint64_t addr;

    if (low == 0u || (low & 1u) != 0u)
        return 0u; /* отсутствует или I/O BAR */
    addr = (uint64_t)(low & ~0xFu);
    if ((low & 0x6u) == 0x4u) { /* 64-bit memory BAR */
        uint32_t high = amd_pci_read(pci, offset + 4u);
        addr |= ((uint64_t)high) << 32;
    }
    return addr;
}

static int amd_find_gpu(unsigned *packed_out)
{
    static const uint32_t classes[] = { 0x030000u, 0x030200u };
    unsigned c, i;

    for (c = 0; c < sizeof(classes) / sizeof(classes[0]); c++) {
        for (i = 0; i < 16u; i++) {
            int pci = delta_drv_pci_find_class(classes[c], i);
            uint32_t id;
            if (pci < 0)
                break;
            id = amd_pci_read((unsigned)pci, 0x00u);
            if ((id & 0xFFFFu) == AMD_GPU_VENDOR_ID) {
                *packed_out = (unsigned)pci;
                return 0;
            }
        }
    }
    /* Резервный поиск по таблице известных device ID (если класс
     * нестандартный из-за firmware/виртуализации). */
    for (i = 0; i < sizeof(g_amd_gpu_ids) / sizeof(g_amd_gpu_ids[0]); i++) {
        int pci = delta_drv_pci_find(AMD_GPU_VENDOR_ID,
                                     g_amd_gpu_ids[i].device);
        if (pci >= 0) {
            *packed_out = (unsigned)pci;
            return 0;
        }
    }
    return -1;
}

static int amd_ops_modeset(uint32_t width, uint32_t height, uint32_t bpp)
{
    /* Аппаратный modeset не реализован; принимаем только текущий
     * активный режим, не меняя регистры GPU. */
    if (g_fb_map && width == g_fb_width && height == g_fb_height &&
        bpp == 32u)
        return 0;
    return -1;
}

static int amd_ops_flip(uint32_t id, uint32_t flags)
{
    (void)id;
    (void)flags;
    return -1;
}

static int amd_ops_fb_create(uint32_t width, uint32_t height,
                             uint32_t format, uint32_t flags,
                             uint32_t *id_out)
{
    (void)width; (void)height; (void)format; (void)flags;
    if (id_out)
        *id_out = 0u;
    return -1;
}

static int amd_ops_fb_destroy(uint32_t id)
{
    (void)id;
    return -1;
}

static int amd_ops_event_poll(void *out)
{
    (void)out;
    return 0;
}

static int amd_ops_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                        uint32_t argb)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_fill(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, (int32_t)x, (int32_t)y,
                          w, h, argb);
}

static int amd_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy,
                        uint32_t w, uint32_t h)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_copy(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, sx, sy, dx, dy, w, h);
}

static int amd_ops_blit_locked(uint32_t dx, uint32_t dy,
                               const uint32_t *src, uint32_t w, uint32_t h)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_blit(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, dx, dy, src, w, h);
}

static int amd_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
                              uint32_t h, const uint32_t *argb)
{
    if (!g_fb_map)
        return -1;
    if (!argb || w == 0u || h == 0u) {
        (void)gpu_sw_cursor_restore(g_fb_map, g_fb_width, g_fb_height,
                                    g_fb_pitch, &g_sw_cursor);
        return 0;
    }
    return gpu_sw_cursor_update(g_fb_map, g_fb_width, g_fb_height,
                                g_fb_pitch, GPU_PLANE_FMT_BGR,
                                &g_sw_cursor, (int32_t)x, (int32_t)y,
                                w, h, 0, 0, argb);
}

static int amd_ops_vblank_wait(uint32_t timeout_ms)
{
    uint32_t now, deadline, start, limit;

    now = delta_uptime_ms();
    deadline = gpu_vblank_next_ms(&g_vblank, now);
    if (deadline == now) {
        gpu_vblank_mark(&g_vblank, now ? now : 1u);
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
    return 0;
}

static char *amd_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *amd_uint(char *p, unsigned value)
{
    char tmp[12];
    unsigned n = 0;
    if (value == 0u) {
        *p++ = '0';
        return p;
    }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static char *amd_hex32(char *p, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    int shift;
    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = digits[(value >> shift) & 0xFu];
    return p;
}

static int amd_gpu_init(unsigned arg)
{
    unsigned pci = 0u;
    uint32_t id, cls, cmd;
    uint32_t device, rev, class_code;
    uint64_t bar0, bar2, bar5, mmio_base, fb_phys = 0u, fb_size = 0u;
    uint32_t width = 0u, height = 0u, bpp = 0u, pitch = 0u;
    int active = 0, mmio_ok = 0, mapped = 0;
    struct sys_drv_fb_info info;
    void *fb = 0, *mmio = 0;
    const char *family;
    char line[256];
    char *p;

    (void)arg;
    g_fb_map = 0;
    g_fb_width = 0u;
    g_fb_height = 0u;
    g_fb_pitch = 0u;
    gpu_sw_cursor_reset(&g_sw_cursor);
    gpu_vblank_init(&g_vblank, GPU_PLANE_REFRESH_DEFAULT_HZ);

    if (!gpu_driver_desc_valid(&g_amd_gpu_desc) ||
        !gpu_driver_ops_valid(&g_amd_gpu_ops))
        return 1;
    if (amd_find_gpu(&pci) != 0) {
        delta_serial_print("AMD-GPU: device not present\n");
        return 0;
    }

    id = amd_pci_read(pci, 0x00u);
    cls = amd_pci_read(pci, 0x08u);
    device = (id >> 16) & 0xFFFFu;
    rev = cls & 0xFFu;
    class_code = cls >> 8;
    family = amd_gpu_family((uint16_t)device);

    cmd = amd_pci_read(pci, 0x04u);
    if ((cmd & 0x7u) != 0x7u) {
        (void)delta_drv_pci_write(pci, 0x04u, cmd | 0x7u);
        cmd = amd_pci_read(pci, 0x04u);
    }
    bar0 = amd_pci_bar(pci, 0x10u);
    bar2 = amd_pci_bar(pci, 0x18u);
    bar5 = amd_pci_bar(pci, 0x24u);

    mmio_base = bar0 ? bar0 : bar5;
    if (mmio_base != 0u) {
        mmio = delta_drv_mmio_map(mmio_base, AMD_GPU_MMIO_PROBE_SIZE);
        mmio_ok = mmio != 0;
    }

    active = delta_drv_fb_get(&info);
    if (active) {
        fb_phys = (uint64_t)info.addr_lo |
                  ((uint64_t)info.addr_hi << 32);
        width = info.width;
        height = info.height;
        bpp = info.bpp;
        pitch = info.pitch;
        if (amd_gpu_fb_bytes(width, height, bpp, pitch, &fb_size)) {
            fb = delta_drv_vram_map(fb_phys, (unsigned)fb_size);
            if (!fb)
                fb = delta_drv_mmio_map(fb_phys, (unsigned)fb_size);
        }
    }
    if (fb && fb_size <= AMD_GPU_FB_MAX_BYTES) {
        mapped = 1;
        g_fb_map = (uint8_t *)fb;
        g_fb_width = width;
        g_fb_height = height;
        g_fb_pitch = pitch;
        g_amd_gpu_desc.caps |= GPU_DRIVER_CAP_ACCEL2D |
                               GPU_DRIVER_CAP_CURSOR_PLANE;
    }

    p = line;
    p = amd_str(p, "AMD-GPU ready family=");
    p = amd_str(p, family);
    p = amd_str(p, " pci=");
    p = amd_uint(p, (pci >> 16) & 0xFFu);
    p = amd_str(p, ":");
    p = amd_uint(p, (pci >> 8) & 0x1Fu);
    p = amd_str(p, ".");
    p = amd_uint(p, pci & 7u);
    p = amd_str(p, " vendor=0x");
    p = amd_hex32(p, id & 0xFFFFu);
    p = amd_str(p, " device=0x");
    p = amd_hex32(p, device);
    p = amd_str(p, " rev=0x");
    p = amd_hex32(p, rev);
    p = amd_str(p, " class=0x");
    p = amd_hex32(p, class_code);
    p = amd_str(p, " cmd=0x");
    p = amd_hex32(p, cmd & 0xFFFFu);
    p = amd_str(p, " bar0=0x");
    p = amd_hex32(p, (uint32_t)bar0);
    p = amd_str(p, " bar2=0x");
    p = amd_hex32(p, (uint32_t)bar2);
    p = amd_str(p, " bar5=0x");
    p = amd_hex32(p, (uint32_t)bar5);
    p = amd_str(p, mmio_ok ? " mmio=ok" : " mmio=fail");
    p = amd_str(p, active ? " active=1" : " active=0");
    p = amd_str(p, mapped ? " map=ok" : " map=fail");
    p = amd_str(p, " mode=");
    p = amd_uint(p, width);
    p = amd_str(p, "x");
    p = amd_uint(p, height);
    p = amd_str(p, " bpp=");
    p = amd_uint(p, bpp);
    p = amd_str(p, " abi=");
    p = amd_uint(p, g_amd_gpu_desc.abi_version);
    p = amd_str(p, " caps=0x");
    p = amd_hex32(p, g_amd_gpu_desc.caps);
    p = amd_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    if (mapped) {
        delta_serial_print("AMD-GPU 2D: fill=1 copy=1 blit=1 cursor=sw "
                           "vblank=sw modeset=firmware-only\n");
    } else {
        delta_serial_print("AMD-GPU 2D: fill=0 copy=0 blit=0 cursor=0 "
                           "vblank=sw modeset=unsupported\n");
    }
    /* Отсутствие firmware framebuffer (например, при загрузке через
     * Ventoy/BIOS без GOP/VBE) не должно завершать процесс драйвера:
     * для критичного usrdrv-пакета это давало BSOD 0xC2 DRIVER_CRASHED.
     * Драйвер остаётся жив без 2D/modeset и отдаёт место fallback. */
    return 0;
}

DELTA_DRIVER_REGISTER("amd-gpu", "1.0.0", "drm_kms", amd_gpu_init, 0);
