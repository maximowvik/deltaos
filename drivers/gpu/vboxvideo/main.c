#include "driver_entry.h"
#include "libdelta.h"
#include "boot/bootinfo.h"

#define VBOXVIDEO_VENDOR 0x80EEu
#define VBOXVIDEO_DEVICE 0xBEEFu
#define VBE_INDEX_PORT  0x1CEu
#define VBE_DATA_PORT   0x1CFu
#define VBE_DISPI_INDEX_ID         0u
#define VBE_DISPI_INDEX_XRES       1u
#define VBE_DISPI_INDEX_YRES       2u
#define VBE_DISPI_INDEX_BPP        3u
#define VBE_DISPI_INDEX_ENABLE     4u
#define VBE_DISPI_INDEX_VIRT_WIDTH 6u
#define VBE_DISPI_INDEX_VBOX_VIDEO 0x0Au
#define VBE_DISPI_ENABLED          0x01u
#define VBE_DISPI_LFB_ENABLED      0x40u

static unsigned vbe_read(unsigned index)
{
    (void)delta_drv_io_write(VBE_INDEX_PORT, 2, index);
    return (unsigned)(uint16_t)delta_drv_io_read(VBE_DATA_PORT, 2);
}

static uint32_t vbe_read32(unsigned index)
{
    (void)delta_drv_io_write(VBE_INDEX_PORT, 2, index);
    return (uint32_t)delta_drv_io_read(VBE_DATA_PORT, 4);
}

static void vbe_write(unsigned index, unsigned value)
{
    (void)delta_drv_io_write(VBE_INDEX_PORT, 2, index);
    (void)delta_drv_io_write(VBE_DATA_PORT, 2, value & 0xFFFFu);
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

static int vboxvideo_init(unsigned arg)
{
    int pci;
    int active = 0, set_ok = 0;
    uint32_t bar0, command;
    uint32_t id, width = 0, height = 0, bpp = 0, pitch = 0;
    uint32_t bytes_per_pixel;
    uint32_t vram;
    uint64_t fb_phys;
    struct sys_drv_fb_info info;
    char line[224];
    char *p;

    (void)arg;
    pci = delta_drv_pci_find(VBOXVIDEO_VENDOR, VBOXVIDEO_DEVICE);
    if (pci < 0) {
        delta_serial_print("VBOXVIDEO: device not present\n");
        return 0;
    }

    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    command = delta_drv_pci_read((unsigned)pci, 0x04);
    (void)delta_drv_pci_write((unsigned)pci, 0x04, command | 0x0007u);
    if ((bar0 & 1u) != 0) {
        delta_serial_print("VBOXVIDEO ERROR: invalid PCI BAR0\n");
        return 1;
    }
    fb_phys = (uint64_t)(bar0 & ~0xFu);
    if ((bar0 & 0x6u) == 0x4u)
        fb_phys |= (uint64_t)delta_drv_pci_read((unsigned)pci, 0x14) << 32;

    vram = vbe_read32(VBE_DISPI_INDEX_VBOX_VIDEO);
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

        vbe_write(VBE_DISPI_INDEX_ENABLE, 0);
        vbe_write(VBE_DISPI_INDEX_XRES, 1024);
        vbe_write(VBE_DISPI_INDEX_YRES, 768);
        vbe_write(VBE_DISPI_INDEX_BPP, 32);
        vbe_write(VBE_DISPI_INDEX_VIRT_WIDTH, 1024);
        vbe_write(VBE_DISPI_INDEX_ENABLE,
                  VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);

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

        if (fb_phys != 0 && (fb_phys & 0xFFFu) == 0 &&
            width >= 320u && height >= 200u &&
            width <= 4096u && height <= 2160u &&
            (bpp == 8u || bpp == 32u) &&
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

    p = line;
    p = append_str(p, "VBOXVIDEO ready id=0x");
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
    p = append_hex32(p, vram);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("vboxvideo", "1.0.0", "drm_kms", vboxvideo_init, 0);
