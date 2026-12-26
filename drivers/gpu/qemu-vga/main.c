#include "driver_entry.h"
#include "gpu/gpu_driver.h"
#include "gpu/gpu_vbe.h"
#include "gpu/gpu_plane.h"
#include "libdelta.h"
#include "boot/bootinfo.h"

#define QEMU_VGA_VENDOR 0x1234u
#define QEMU_VGA_DEVICE 0x1111u

#define QEMU_VGA_MAX_WIDTH         1920u
#define QEMU_VGA_MAX_HEIGHT        1200u
#define QEMU_VGA_DEFAULT_WIDTH     1280u
#define QEMU_VGA_DEFAULT_HEIGHT    1024u
#define QEMU_VGA_FALLBACK_WIDTH    1024u
#define QEMU_VGA_FALLBACK_HEIGHT   768u
#define QEMU_VGA_MIN_WIDTH         320u
#define QEMU_VGA_MIN_HEIGHT        200u
#define QEMU_VGA_DEFAULT_VRAM      (16u * 1024u * 1024u)

static uint8_t *g_fb_map;
static uint32_t g_fb_width;
static uint32_t g_fb_height;
static uint32_t g_fb_pitch;
static gpu_sw_cursor_t g_sw_cursor;
static gpu_vblank_pacer_t g_vblank;

static int qemu_vga_ops_fill(uint32_t x, uint32_t y, uint32_t w,
                             uint32_t h, uint32_t argb);
static int qemu_vga_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                             uint32_t dy, uint32_t w, uint32_t h);
static int qemu_vga_ops_blit_locked(uint32_t dx, uint32_t dy,
                                    const uint32_t *src, uint32_t w,
                                    uint32_t h);
static int qemu_vga_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
                                   uint32_t h, const uint32_t *argb);
static int qemu_vga_ops_vblank_wait(uint32_t timeout_ms);

static const gpu_driver_ops_t g_qemu_vga_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    gpu_vbe_ops_modeset,
    gpu_vbe_ops_flip,
    gpu_vbe_ops_fb_create,
    gpu_vbe_ops_fb_destroy,
    gpu_vbe_ops_event_poll,
    qemu_vga_ops_fill,
    qemu_vga_ops_copy,
    0,
    qemu_vga_ops_blit_locked,
    qemu_vga_ops_cursor_set,
    qemu_vga_ops_vblank_wait
};

static gpu_driver_desc_t g_qemu_vga_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "qemu-vga", "1.0.0", "drm_kms",
    QEMU_VGA_VENDOR, QEMU_VGA_DEVICE,
    QEMU_VGA_MAX_WIDTH, QEMU_VGA_MAX_HEIGHT,
    GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
    GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
    GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_MMIO |
    GPU_DRIVER_CAP_VBE | GPU_DRIVER_CAP_VBLANK,
    &g_qemu_vga_ops
};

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

    if (value == 0) {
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

static char *append_hex32(char *p, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    int shift;

    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = digits[(value >> shift) & 0xFu];
    return p;
}

static int qemu_vga_vbe_id_valid(unsigned id)
{
    /* QEMU Bochs VBE: VBE_DISPI_ID0..ID5 (0xB0C0..0xB0C5); принимаем
     * также 0xB0C6 как запасной вариант для новых сборок QEMU. */
    return id >= GPU_VBE_ID0 && id <= 0xB0C6u;
}

static uint32_t qemu_vga_vram_bytes(void)
{
    /* VBE_DISPI_INDEX_VIDEO_MEMORY_64K — read-only регистр Bochs VBE:
     * размер видеопамяти в блоках по 64 КиБ. */
    unsigned blocks = gpu_vbe_read(GPU_VBE_INDEX_VIDEO_MEMORY_64K);
    uint64_t bytes;

    if (!blocks)
        return QEMU_VGA_DEFAULT_VRAM;
    bytes = (uint64_t)blocks * 65536ull;
    if (bytes < 1024ull * 1024ull)
        bytes = QEMU_VGA_DEFAULT_VRAM;
    if (bytes > 256ull * 1024ull * 1024ull)
        bytes = 256ull * 1024ull * 1024ull;
    return (uint32_t)bytes;
}

static uint32_t qemu_vga_bpp_bytes(uint32_t bpp)
{
    return bpp == 8u ? 1u : (bpp == 16u ? 2u : (bpp == 24u ? 3u : 4u));
}

static int qemu_vga_ops_fill(uint32_t x, uint32_t y, uint32_t w,
                             uint32_t h, uint32_t argb)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_fill(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, (int32_t)x, (int32_t)y,
                          w, h, argb);
}

static int qemu_vga_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                             uint32_t dy, uint32_t w, uint32_t h)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_copy(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, sx, sy, dx, dy, w, h);
}

static int qemu_vga_ops_blit_locked(uint32_t dx, uint32_t dy,
                                    const uint32_t *src, uint32_t w,
                                    uint32_t h)
{
    if (!g_fb_map)
        return -1;
    return gpu_plane_blit(g_fb_map, g_fb_width, g_fb_height, g_fb_pitch,
                          GPU_PLANE_FMT_BGR, dx, dy, src, w, h);
}

static int qemu_vga_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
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

static int qemu_vga_ops_vblank_wait(uint32_t timeout_ms)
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

static int qemu_vga_program_mode(uint32_t width, uint32_t height,
                                 uint32_t vram_bytes, uint32_t *out_w,
                                 uint32_t *out_h, uint32_t *out_bpp,
                                 uint32_t *out_pitch)
{
    uint32_t got_w, got_h, got_bpp, virt_width, bpp_bytes;
    uint64_t fb_size;

    if (width < QEMU_VGA_MIN_WIDTH || width > QEMU_VGA_MAX_WIDTH ||
        height < QEMU_VGA_MIN_HEIGHT || height > QEMU_VGA_MAX_HEIGHT)
        return 0;
    if (!gpu_vbe_program(width, height, 32u))
        return 0;
    got_w = gpu_vbe_read(GPU_VBE_INDEX_XRES);
    got_h = gpu_vbe_read(GPU_VBE_INDEX_YRES);
    got_bpp = gpu_vbe_read(GPU_VBE_INDEX_BPP);
    if (got_w != width || got_h != height || got_bpp != 32u)
        return 0;
    virt_width = gpu_vbe_read(GPU_VBE_INDEX_VIRT_WIDTH);
    if (virt_width < got_w || virt_width > 8192u)
        virt_width = got_w;
    bpp_bytes = qemu_vga_bpp_bytes(got_bpp);
    fb_size = (uint64_t)virt_width * bpp_bytes * got_h;
    if (!fb_size || fb_size > vram_bytes || fb_size > (64ull * 1024ull * 1024ull))
        return 0;
    if (out_w) *out_w = got_w;
    if (out_h) *out_h = got_h;
    if (out_bpp) *out_bpp = got_bpp;
    if (out_pitch) *out_pitch = virt_width * bpp_bytes;
    return 1;
}

static int qemu_vga_init(unsigned arg)
{
    int pci;
    int active = 0, set_ok = 0, mapped = 0, tested = 0;
    int vbe_ok = 0, programmed = 0;
    uint32_t bar0, command, id, width = 0, height = 0, bpp = 0, pitch = 0;
    uint32_t vram_bytes;
    uint32_t mmio_us = 0;
    uint64_t fb_phys = 0, fb_size;
    struct sys_drv_fb_info info;
    char line[256];
    char *p;

    (void)arg;
    g_fb_map = 0;
    g_fb_width = 0;
    g_fb_height = 0;
    g_fb_pitch = 0;
    gpu_sw_cursor_reset(&g_sw_cursor);
    gpu_vblank_init(&g_vblank, GPU_PLANE_REFRESH_DEFAULT_HZ);
    if (!gpu_driver_desc_valid(&g_qemu_vga_gpu_desc) ||
        !gpu_driver_ops_valid(&g_qemu_vga_ops))
        return 1;
    pci = delta_drv_pci_find(QEMU_VGA_VENDOR, QEMU_VGA_DEVICE);
    if (pci < 0) {
        delta_serial_print("QEMU-VGA: device not present\n");
        return 0;
    }

    /* Разрешить memory и I/O доступ (Bochs VBE использует порты 0x1CE/0x1CF). */
    command = delta_drv_pci_read((unsigned)pci, 0x04);
    (void)delta_drv_pci_write((unsigned)pci, 0x04, command | 0x0007u);

    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    if ((bar0 & 1u) == 0u && bar0 != 0u) {
        fb_phys = (uint64_t)(bar0 & ~0xFu);
        if ((bar0 & 0x6u) == 0x4u)
            fb_phys |= (uint64_t)delta_drv_pci_read((unsigned)pci, 0x14) << 32;
    }

    id = gpu_vbe_read(GPU_VBE_INDEX_ID);
    vbe_ok = qemu_vga_vbe_id_valid(id);
    vram_bytes = vbe_ok ? qemu_vga_vram_bytes() : QEMU_VGA_DEFAULT_VRAM;

    active = delta_drv_fb_get(&info);
    if (active) {
        fb_phys = (uint64_t)info.addr_lo |
                  ((uint64_t)info.addr_hi << 32);
        width = info.width;
        height = info.height;
        bpp = info.bpp;
        pitch = info.pitch;
    } else if (vbe_ok) {
        /* BIOS boot: включаем Bochs VBE в 1280x1024x32 (базовый режим
         * DeltaOS), при отказе — 1024x768x32/800x600x32. */
        if (qemu_vga_program_mode(QEMU_VGA_DEFAULT_WIDTH,
                                  QEMU_VGA_DEFAULT_HEIGHT, vram_bytes,
                                  &width, &height, &bpp, &pitch) ||
            qemu_vga_program_mode(QEMU_VGA_FALLBACK_WIDTH,
                                  QEMU_VGA_FALLBACK_HEIGHT, vram_bytes,
                                  &width, &height, &bpp, &pitch) ||
            qemu_vga_program_mode(800u, 600u, vram_bytes,
                                  &width, &height, &bpp, &pitch)) {
            programmed = 1;
        }
    }

    fb_size = (uint64_t)pitch * height;
    if (!active && programmed && fb_phys != 0 &&
        (fb_phys & 0xFFFu) == 0 && width >= QEMU_VGA_MIN_WIDTH &&
        height >= QEMU_VGA_MIN_HEIGHT && width <= QEMU_VGA_MAX_WIDTH &&
        height <= QEMU_VGA_MAX_HEIGHT && (bpp == 8u || bpp == 32u) &&
        pitch >= width * qemu_vga_bpp_bytes(bpp) && fb_size != 0 &&
        fb_size <= vram_bytes && fb_size <= (64ull * 1024ull * 1024ull)) {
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

    if (fb_phys != 0 && (fb_phys & 0xFFFu) == 0 &&
        width >= QEMU_VGA_MIN_WIDTH && height >= QEMU_VGA_MIN_HEIGHT &&
        width <= QEMU_VGA_MAX_WIDTH && height <= QEMU_VGA_MAX_HEIGHT &&
        (bpp == 8u || bpp == 32u) && pitch != 0 &&
        pitch >= width * qemu_vga_bpp_bytes(bpp) && fb_size != 0 &&
        fb_size <= vram_bytes && fb_size <= (64ull * 1024ull * 1024ull)) {
        void *fb = delta_drv_vram_map(fb_phys, (unsigned)fb_size);
        if (!fb)
            fb = delta_drv_mmio_map(fb_phys, (unsigned)fb_size);
        if (fb) {
            mapped = 1;
            g_fb_map = (uint8_t *)fb;
            g_fb_width = width;
            g_fb_height = height;
            g_fb_pitch = pitch;
            g_qemu_vga_gpu_desc.caps |= GPU_DRIVER_CAP_ACCEL2D |
                                        GPU_DRIVER_CAP_CURSOR_PLANE;
            if (bpp == 32u) {
                volatile uint32_t *last =
                    (volatile uint32_t *)((uint8_t *)fb +
                        (uint64_t)(height - 1u) * pitch +
                        (uint64_t)(width - 1u) * 4u);
                uint32_t t0 = delta_uptime_ms();
                uint32_t original = *last;
                uint32_t changed = ~original;
                *last = changed;
                tested = (*last == changed);
                *last = original;
                mmio_us = (delta_uptime_ms() - t0) * 1000u;
            }
        }
    }

    p = line;
    p = append_str(p, "QEMU-VGA ready id=0x");
    p = append_hex32(p, id);
    p = append_str(p, active ? " active=1" : " active=0");
    p = append_str(p, set_ok ? " set=ok" : " set=no");
    p = append_str(p, " mode=");
    p = append_uint(p, width);
    p = append_str(p, "x");
    p = append_uint(p, height);
    p = append_str(p, " bpp=");
    p = append_uint(p, bpp);
    p = append_str(p, " fb=0x");
    p = append_hex32(p, (uint32_t)fb_phys);
    p = append_str(p, " vram=0x");
    p = append_hex32(p, vram_bytes);
    p = append_str(p, mapped ? " map=ok" : " map=fail");
    if (bpp == 32u)
        p = append_str(p, tested ? " write=ok" : " write=fail");
    p = append_str(p, " abi=");
    p = append_uint(p, g_qemu_vga_gpu_desc.abi_version);
    p = append_str(p, " caps=0x");
    p = append_hex32(p, g_qemu_vga_gpu_desc.caps);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    delta_serial_print(mapped ?
        "QEMU-VGA 2D: fill=1 copy=1 blit=1 cursor=sw vblank=sw\n" :
        "QEMU-VGA 2D: fill=0 copy=0 blit=0 cursor=0 vblank=sw\n");
    if (mapped && tested) {
        char perf[176];
        char *q = perf;
        q = append_str(q, "METEORIT_PERF op=driver_init driver=qemu-vga mode=");
        q = append_uint(q, width);
        q = append_str(q, "x");
        q = append_uint(q, height);
        q = append_str(q, " mmio_copy_us=");
        q = append_uint(q, mmio_us);
        q = append_str(q, " bytes=4\n");
        *q = '\0';
        delta_serial_print(perf);
    }
    return 0;
}

DELTA_DRIVER_REGISTER("qemu-vga", "1.0.0", "drm_kms", qemu_vga_init, 0);
