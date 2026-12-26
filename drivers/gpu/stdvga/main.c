/* stdvga — стандартный fallback-драйвер видеоадаптера.
 *
 * Используется менеджером драйверов, если специализированный драйвер
 * (qemu-vga/vboxvideo) не запускается или исчерпал лимит перезапусков.
 * Работает с уже активным framebuffer, а при его отсутствии программирует
 * стандартный Bochs VBE 1280x1024x32 (fallback 1024x768x32). */

#include "driver_entry.h"
#include "gpu/gpu_driver.h"
#include "gpu/gpu_vbe.h"
#include "gpu/gpu_plane.h"
#include "libdelta.h"
#include "boot/bootinfo.h"

#define VBE_INDEX_PORT  0x1CEu
#define VBE_DATA_PORT   0x1CFu
#define VBE_DISPI_INDEX_ID         0u
#define VBE_DISPI_INDEX_XRES       1u
#define VBE_DISPI_INDEX_YRES       2u
#define VBE_DISPI_INDEX_BPP        3u
#define VBE_DISPI_INDEX_ENABLE     4u
#define VBE_DISPI_INDEX_VIRT_WIDTH 6u
#define VBE_DISPI_ENABLED          0x01u
#define VBE_DISPI_LFB_ENABLED      0x40u

static uint8_t *g_fb_map;
static uint32_t g_fb_width;
static uint32_t g_fb_height;
static uint32_t g_fb_pitch;
static gpu_sw_cursor_t g_sw_cursor;
static gpu_vblank_pacer_t g_vblank;

static int stdvga_ops_fill(uint32_t x, uint32_t y, uint32_t w,
                           uint32_t h, uint32_t argb);
static int stdvga_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                           uint32_t dy, uint32_t w, uint32_t h);
static int stdvga_ops_blit_locked(uint32_t dx, uint32_t dy,
                                  const uint32_t *src, uint32_t w,
                                  uint32_t h);
static int stdvga_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
                                 uint32_t h, const uint32_t *argb);
static int stdvga_ops_vblank_wait(uint32_t timeout_ms);

static const gpu_driver_ops_t g_stdvga_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    gpu_vbe_ops_modeset,
    gpu_vbe_ops_flip,
    gpu_vbe_ops_fb_create,
    gpu_vbe_ops_fb_destroy,
    gpu_vbe_ops_event_poll,
    stdvga_ops_fill,
    stdvga_ops_copy,
    0,
    stdvga_ops_blit_locked,
    stdvga_ops_cursor_set,
    stdvga_ops_vblank_wait
};

static gpu_driver_desc_t g_stdvga_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "stdvga", "1.0.0", "drm_kms",
    0u, 0u, 1920u, 1200u,
    GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
    GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
    GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_MMIO |
    GPU_DRIVER_CAP_VBE | GPU_DRIVER_CAP_VBLANK,
    &g_stdvga_ops
};

static int stdvga_ops_fill(uint32_t x, uint32_t y, uint32_t w,
                           uint32_t h, uint32_t argb)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_fill(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, (int32_t)x, (int32_t)y,
                          w, h, argb);
}

static int stdvga_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                           uint32_t dy, uint32_t w, uint32_t h)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_copy(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, sx, sy, dx, dy, w, h);
}

static int stdvga_ops_blit_locked(uint32_t dx, uint32_t dy,
                                  const uint32_t *src, uint32_t w,
                                  uint32_t h)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_blit(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, dx, dy, src, w, h);
}

static int stdvga_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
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

static int stdvga_ops_vblank_wait(uint32_t timeout_ms)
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

static char *append_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *append_uint(char *p, unsigned value)
{
    char tmp[12];
    unsigned n = 0;

    if (value == 0) { *p++ = '0'; return p; }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static int stdvga_init(unsigned arg)
{
    int active = 0, set_ok = 0, mapped = 0;
    int pci = -1;
    uint32_t bar0 = 0;
    uint32_t width = 0, height = 0, bpp = 0, pitch = 0;
    uint32_t virt_width;
    uint64_t fb_phys = 0, fb_size;
    struct sys_drv_fb_info info;
    char line[192];
    char *p;
    void *fb;
    (void)arg;
    g_fb_map = 0;
    g_fb_width = 0;
    g_fb_height = 0;
    g_fb_pitch = 0;
    gpu_sw_cursor_reset(&g_sw_cursor);
    gpu_vblank_init(&g_vblank, GPU_PLANE_REFRESH_DEFAULT_HZ);

    (void)gpu_vbe_read(VBE_DISPI_INDEX_ID);
    if (!gpu_driver_desc_valid(&g_stdvga_gpu_desc) ||
        !gpu_driver_ops_valid(&g_stdvga_ops))
        return 1;
    active = delta_drv_fb_get(&info);
    if (active) {
        fb_phys = (uint64_t)info.addr_lo | ((uint64_t)info.addr_hi << 32);
        width = info.width;
        height = info.height;
        bpp = info.bpp;
        pitch = info.pitch;
    } else {
        unsigned id;
        for (unsigned i = 0; i < 8u; i++) {
            pci = delta_drv_pci_find_class(0x030000u, i);
            if (pci >= 0)
                break;
        }
        if (pci >= 0)
            bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
        id = gpu_vbe_read(VBE_DISPI_INDEX_ID);
        if (id >= 0xB0C0u && id <= 0xB0C6u) {
            if (!gpu_vbe_program(1280u, 1024u, 32u))
                (void)gpu_vbe_program(1024u, 768u, 32u);
        }
        width = gpu_vbe_read(VBE_DISPI_INDEX_XRES);
        height = gpu_vbe_read(VBE_DISPI_INDEX_YRES);
        bpp = gpu_vbe_read(VBE_DISPI_INDEX_BPP);
        virt_width = gpu_vbe_read(VBE_DISPI_INDEX_VIRT_WIDTH);
        if (virt_width < width || virt_width > 8192u)
            virt_width = width;
        if (bpp != 8u && bpp != 32u)
            bpp = 32u;
        pitch = virt_width * (bpp / 8u);
        if ((bar0 & 1u) == 0 && bar0 != 0)
            fb_phys = (uint64_t)(bar0 & ~0xFu);
        if (fb_phys != 0 && width >= 320u && height >= 200u &&
            width <= 4096u && height <= 2160u &&
            pitch >= width * (bpp / 8u)) {
            struct sys_drv_fb_info out;
            out.addr_lo = (uint32_t)fb_phys;
            out.addr_hi = (uint32_t)(fb_phys >> 32);
            out.pitch = pitch;
            out.width = width;
            out.height = height;
            out.bpp = bpp;
            out.format = FB_FORMAT_BGR;
            if (delta_drv_fb_set(&out) == 0)
                set_ok = 1;
        }
    }

    fb_size = (uint64_t)pitch * height;
    fb = 0;
    if (fb_phys != 0 && width >= 320u && height >= 200u && pitch != 0 &&
        fb_size != 0 && fb_size <= 0x600000u) {
        fb = delta_drv_vram_map(fb_phys, (unsigned)fb_size);
        if (!fb)
            fb = delta_drv_mmio_map(fb_phys, (unsigned)fb_size);
    }
    if (fb) {
        mapped = 1;
        g_fb_map = (uint8_t *)fb;
        g_fb_width = width;
        g_fb_height = height;
        g_fb_pitch = pitch;
        g_stdvga_gpu_desc.caps |= GPU_DRIVER_CAP_ACCEL2D |
                                  GPU_DRIVER_CAP_CURSOR_PLANE;
        if (bpp == 32u) {
            volatile uint32_t *last = (volatile uint32_t *)((uint8_t *)fb +
                (uint64_t)(height - 1u) * pitch + (uint64_t)(width - 1u) * 4u);
            uint32_t old = *last;
            *last = ~old;
            *last = old;
        }
    }

    p = line;
    p = append_str(p, "STDVGA ready active=");
    p = append_uint(p, (unsigned)active);
    p = append_str(p, set_ok ? " set=ok" : " set=no");
    p = append_str(p, " mode=");
    p = append_uint(p, width);
    p = append_str(p, "x");
    p = append_uint(p, height);
    p = append_str(p, " bpp=");
    p = append_uint(p, bpp);
    p = append_str(p, mapped ? " map=ok" : " map=fail");
    p = append_str(p, " abi=");
    p = append_uint(p, g_stdvga_gpu_desc.abi_version);
    p = append_str(p, " caps=0x");
    {
        static const char digits[] = "0123456789ABCDEF";
        int shift;
        for (shift = 28; shift >= 0; shift -= 4)
            *p++ = digits[(g_stdvga_gpu_desc.caps >> shift) & 0xFu];
    }
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    delta_serial_print(mapped ?
        "STDVGA 2D: fill=1 copy=1 blit=1 cursor=sw vblank=sw\n" :
        "STDVGA 2D: fill=0 copy=0 blit=0 cursor=0 vblank=sw\n");
    return (active || set_ok || mapped) ? 0 : 1;
}

DELTA_DRIVER_REGISTER("stdvga", "1.0.0", "drm_kms", stdvga_init, 0);
