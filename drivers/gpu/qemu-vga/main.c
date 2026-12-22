#include "driver_entry.h"
#include "gpu/gpu_driver.h"
#include "libdelta.h"
#include "boot/bootinfo.h"

#define QEMU_VGA_VENDOR 0x1234u
#define QEMU_VGA_DEVICE 0x1111u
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

/* Максимальный режим, поддерживаемый системой (DRM mode list / консоль). */
#define QEMU_VGA_MAX_WIDTH         1280u
#define QEMU_VGA_MAX_HEIGHT        1024u

static const gpu_driver_desc_t g_qemu_vga_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "qemu-vga", "1.0.0", "drm_kms",
    QEMU_VGA_VENDOR, QEMU_VGA_DEVICE,
    QEMU_VGA_MAX_WIDTH, QEMU_VGA_MAX_HEIGHT,
    GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
    GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
    GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_MMIO |
    GPU_DRIVER_CAP_VBE |
    GPU_DRIVER_CAP_ACCEL2D
};

static unsigned vbe_read(unsigned index)
{
    (void)delta_drv_io_write(VBE_INDEX_PORT, 2, index);
    return (unsigned)(uint16_t)delta_drv_io_read(VBE_DATA_PORT, 2);
}

static void vbe_write(unsigned index, unsigned value)
{
    (void)delta_drv_io_write(VBE_INDEX_PORT, 2, index);
    (void)delta_drv_io_write(VBE_DATA_PORT, 2, value & 0xFFFFu);
}

static int vbe_program_mode(unsigned width, unsigned height)
{
    vbe_write(VBE_DISPI_INDEX_ENABLE, 0);
    vbe_write(VBE_DISPI_INDEX_XRES, width);
    vbe_write(VBE_DISPI_INDEX_YRES, height);
    vbe_write(VBE_DISPI_INDEX_BPP, 32);
    vbe_write(VBE_DISPI_INDEX_VIRT_WIDTH, width);
    vbe_write(VBE_DISPI_INDEX_ENABLE,
              VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);
    return vbe_read(VBE_DISPI_INDEX_XRES) == width &&
           vbe_read(VBE_DISPI_INDEX_YRES) == height &&
           vbe_read(VBE_DISPI_INDEX_BPP) == 32u;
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

static int qemu_vga_init(unsigned arg)
{
    int pci;
    int active = 0, set_ok = 0, mapped = 0, tested = 0;
    uint32_t bar0, id, width = 0, height = 0, bpp = 0, pitch = 0;
    uint32_t bytes_per_pixel;
    uint32_t mmio_us = 0;
    uint64_t fb_phys = 0, fb_size;
    struct sys_drv_fb_info info;
    char line[224];
    char *p;

    (void)arg;
    if (!gpu_driver_desc_valid(&g_qemu_vga_gpu_desc))
        return 1;
    pci = delta_drv_pci_find(QEMU_VGA_VENDOR, QEMU_VGA_DEVICE);
    if (pci < 0) {
        delta_serial_print("QEMU-VGA: device not present\n");
        return 0;
    }

    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    active = delta_drv_fb_get(&info);
    if (active) {
        id = vbe_read(VBE_DISPI_INDEX_ID);
        fb_phys = (uint64_t)info.addr_lo |
                  ((uint64_t)info.addr_hi << 32);
        width = info.width;
        height = info.height;
        bpp = info.bpp;
        pitch = info.pitch;
    } else {
        unsigned virt_width;

        /* BIOS boot: enable Bochs VBE в максимальном режиме 1280x1024x32
         * и передать его системе через SYS_DRV_FB_SET. Если адаптер не
         * принял максимальный режим, откатываемся на 1024x768x32. */
        if (!vbe_program_mode(QEMU_VGA_MAX_WIDTH, QEMU_VGA_MAX_HEIGHT))
            (void)vbe_program_mode(1024u, 768u);

        id = vbe_read(VBE_DISPI_INDEX_ID);
        width = vbe_read(VBE_DISPI_INDEX_XRES);
        height = vbe_read(VBE_DISPI_INDEX_YRES);
        bpp = vbe_read(VBE_DISPI_INDEX_BPP);
        virt_width = vbe_read(VBE_DISPI_INDEX_VIRT_WIDTH);
        if (virt_width < width || virt_width > 8192u)
            virt_width = width;
        bytes_per_pixel = bpp == 8u ? 1u : (bpp == 16u ? 2u :
                           (bpp == 24u ? 3u : 4u));
        pitch = virt_width * bytes_per_pixel;
        fb_phys = (uint64_t)(bar0 & ~0xFu);

        if ((bar0 & 1u) == 0 && width >= 320u && height >= 200u &&
            width <= 4096u && height <= 2160u &&
            (bpp == 8u || bpp == 32u) &&
            pitch >= width * (bpp / 8u) && (fb_phys & 0xFFFu) == 0) {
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

    bytes_per_pixel = bpp == 8u ? 1u : (bpp == 16u ? 2u :
                       (bpp == 24u ? 3u : 4u));
    fb_size = (uint64_t)pitch * height;
    if (fb_phys != 0 && (fb_phys & 0xFFFu) == 0 && width >= 320u &&
        height >= 200u && width <= 4096u && height <= 2160u &&
        (bpp == 8u || bpp == 32u) && pitch != 0 &&
        pitch >= width * bytes_per_pixel && fb_size != 0 &&
        fb_size <= 0x600000u) {
        void *fb = delta_drv_mmio_map(fb_phys, (unsigned)fb_size);
        if (fb) {
            mapped = 1;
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
