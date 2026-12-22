#include "driver_entry.h"
#include "gpu/gpu_driver.h"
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

/* Максимальный режим, поддерживаемый системой (DRM mode list / консоль). */
#define VBOXVIDEO_MAX_WIDTH        1920u
#define VBOXVIDEO_MAX_HEIGHT       1200u
#define VBOXVIDEO_DEFAULT_WIDTH    1280u
#define VBOXVIDEO_DEFAULT_HEIGHT   1024u

static const gpu_driver_desc_t g_vboxvideo_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "vboxvideo", "1.0.0", "drm_kms",
    VBOXVIDEO_VENDOR, VBOXVIDEO_DEVICE,
    VBOXVIDEO_MAX_WIDTH, VBOXVIDEO_MAX_HEIGHT,
    GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
    GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
    GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_HOTPLUG |
    GPU_DRIVER_CAP_MMIO | GPU_DRIVER_CAP_VBE |
    GPU_DRIVER_CAP_ACCEL2D
};

#define VBOXGUEST_VENDOR            0x80EEu
#define VBOXGUEST_DEVICE            0xCAFEu
#define VMMDEV_REQUEST_HEADER_VER   0x00010001u
#define VMMDEVREQ_REPORT_GUEST_INFO           50u
#define VMMDEVREQ_GET_DISPLAY_CHANGE_REQUEST2 54u
#define VMMDEVREQ_REPORT_GUEST_CAPABILITIES   55u
#define VMMDEV_INTERFACE_VERSION             0x00010004u
#define VMMDEV_GUEST_SUPPORTS_GRAPHICS        0x00000004u
#define VMMDEV_EVENT_DISPLAY_CHANGE_REQUEST   0x00000004u
#define VMMDEV_REQ_MAX 4096u

static unsigned char *g_vmm_dma;
static uint32_t g_vmm_dma_phys;
static unsigned g_vmm_io;
static int g_vmm_ready;
static uint32_t g_video_width;
static uint32_t g_video_height;
static uint32_t g_vmm_next_poll;

static char *append_str(char *p, const char *s);
static char *append_uint(char *p, unsigned value);
static char *append_hex32(char *p, uint32_t value);

static void vmm_put32(unsigned char *p, unsigned off, uint32_t value)
{
    p[off + 0] = (unsigned char)(value & 0xFFu);
    p[off + 1] = (unsigned char)((value >> 8) & 0xFFu);
    p[off + 2] = (unsigned char)((value >> 16) & 0xFFu);
    p[off + 3] = (unsigned char)((value >> 24) & 0xFFu);
}

static uint32_t vmm_get32(const unsigned char *p, unsigned off)
{
    return (uint32_t)p[off + 0] |
           ((uint32_t)p[off + 1] << 8) |
           ((uint32_t)p[off + 2] << 16) |
           ((uint32_t)p[off + 3] << 24);
}

static int vbox_vmmdev_init(void)
{
    int pci;
    uint32_t bar0, command;

    if (g_vmm_ready)
        return 1;
    pci = delta_drv_pci_find(VBOXGUEST_VENDOR, VBOXGUEST_DEVICE);
    if (pci < 0)
        return 0;
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    command = delta_drv_pci_read((unsigned)pci, 0x04);
    (void)delta_drv_pci_write((unsigned)pci, 0x04, command | 0x0007u);
    if ((bar0 & 1u) == 0)
        return 0;
    g_vmm_io = bar0 & ~0x3u;
    if (!g_vmm_io)
        return 0;
    g_vmm_dma = (unsigned char *)delta_drv_dma_alloc(VMMDEV_REQ_MAX,
                                                     &g_vmm_dma_phys);
    if (!g_vmm_dma || !g_vmm_dma_phys) {
        delta_serial_print("VBOXVIDEO: VMMDev DMA failed\n");
        return 0;
    }
    g_vmm_ready = 1;
    g_vmm_next_poll = delta_uptime_ms() + 1000u;
    {
        char line[96];
        char *p = line;
        p = append_str(p, "VBOXVIDEO: VMMDev ready io=0x");
        p = append_hex32(p, g_vmm_io);
        p = append_str(p, "\n");
        *p = '\0';
        delta_serial_print(line);
    }
    return 1;
}

static int vbox_vmmdev_prepare(uint32_t type, uint32_t size)
{
    unsigned i;

    if (!g_vmm_ready)
        return 0;
    for (i = 0; i < size && i < VMMDEV_REQ_MAX; i++)
        g_vmm_dma[i] = 0;
    vmm_put32(g_vmm_dma, 0, size);
    vmm_put32(g_vmm_dma, 4, VMMDEV_REQUEST_HEADER_VER);
    vmm_put32(g_vmm_dma, 8, type);
    vmm_put32(g_vmm_dma, 12, 0xFFFFFFFFu);
    vmm_put32(g_vmm_dma, 16, 0xFFFFFFFFu);
    vmm_put32(g_vmm_dma, 20, 1u);
    return 1;
}

static int vbox_vmmdev_submit(void)
{
    int wr = delta_drv_io_write(g_vmm_io, 4, g_vmm_dma_phys);
    uint32_t rc = vmm_get32(g_vmm_dma, 12);
    if (wr != 0) {
        delta_serial_print("VBOXVIDEO: vmmdev io_write failed\n");
    }
    return (int32_t)rc;
}

static void vbox_vmmdev_report_guest_info(void)
{
    if (!vbox_vmmdev_init())
        return;
    if (!vbox_vmmdev_prepare(VMMDEVREQ_REPORT_GUEST_INFO, 32u))
        return;
    vmm_put32(g_vmm_dma, 24, VMMDEV_INTERFACE_VERSION);
    vmm_put32(g_vmm_dma, 28, 0u);
    (void)vbox_vmmdev_submit();
}

static void vbox_vmmdev_report_caps(void)
{
    if (!vbox_vmmdev_init())
        return;
    if (!vbox_vmmdev_prepare(VMMDEVREQ_REPORT_GUEST_CAPABILITIES, 28u))
        return;
    vmm_put32(g_vmm_dma, 24, VMMDEV_GUEST_SUPPORTS_GRAPHICS);
    (void)vbox_vmmdev_submit();
}

static int vbox_vmmdev_display_request(unsigned *w, unsigned *h,
                                       unsigned *bpp, int ack)
{
    uint32_t xres, yres, bits;
    int rc;

    if (!w || !h || !bpp || !vbox_vmmdev_init())
        return 0;
    if (!vbox_vmmdev_prepare(VMMDEVREQ_GET_DISPLAY_CHANGE_REQUEST2, 44u))
        return 0;
    vmm_put32(g_vmm_dma, 24, 0);
    vmm_put32(g_vmm_dma, 28, 0);
    vmm_put32(g_vmm_dma, 32, 0);
    vmm_put32(g_vmm_dma, 36, ack ? VMMDEV_EVENT_DISPLAY_CHANGE_REQUEST : 0);
    vmm_put32(g_vmm_dma, 40, 0);
    rc = vbox_vmmdev_submit();
    if (rc != 0) {
        static int logged;
        if (ack && !logged) {
            char line[128];
            char *p = line;
            logged = 1;
            p = append_str(p, "VBOXVIDEO: display request rc=0x");
            p = append_hex32(p, (uint32_t)rc);
            p = append_str(p, "\n");
            *p = '\0';
            delta_serial_print(line);
        }
        return 0;
    }
    xres = vmm_get32(g_vmm_dma, 24);
    yres = vmm_get32(g_vmm_dma, 28);
    bits = vmm_get32(g_vmm_dma, 32);
    if (xres < 320u || yres < 200u ||
        xres > VBOXVIDEO_MAX_WIDTH || yres > VBOXVIDEO_MAX_HEIGHT)
        return 0;
    if (bits != 0 && bits != 32u)
        return 0;
    *w = (unsigned)xres;
    *h = (unsigned)yres;
    *bpp = 32u;
    return 1;
}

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
    uint32_t mode_us = 0;
    uint32_t vram;
    uint64_t fb_phys;
    struct sys_drv_fb_info info;
    char line[224];
    char *p;

    (void)arg;
    if (!gpu_driver_desc_valid(&g_vboxvideo_gpu_desc))
        return 1;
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
    vbox_vmmdev_report_guest_info();
    vbox_vmmdev_report_caps();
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
        unsigned req_w = 0, req_h = 0, req_bpp = 0;
        unsigned cur_w, cur_h, cur_bpp, enable;
        int have_mode = 0;
        uint32_t mt0 = delta_uptime_ms();

        if (vbox_vmmdev_display_request(&req_w, &req_h, &req_bpp, 1) ||
            vbox_vmmdev_display_request(&req_w, &req_h, &req_bpp, 0))
            have_mode = 1;
        if (!have_mode) {
            enable = vbe_read(VBE_DISPI_INDEX_ENABLE);
            cur_w = vbe_read(VBE_DISPI_INDEX_XRES);
            cur_h = vbe_read(VBE_DISPI_INDEX_YRES);
            cur_bpp = vbe_read(VBE_DISPI_INDEX_BPP);
            if ((enable & VBE_DISPI_LFB_ENABLED) &&
                cur_w >= 320u && cur_h >= 200u && cur_bpp == 32u &&
                cur_w <= VBOXVIDEO_MAX_WIDTH &&
                cur_h <= VBOXVIDEO_MAX_HEIGHT) {
                req_w = cur_w;
                req_h = cur_h;
                have_mode = 1;
            }
        }
        if (!have_mode) {
            req_w = VBOXVIDEO_DEFAULT_WIDTH;
            req_h = VBOXVIDEO_DEFAULT_HEIGHT;
        }
        g_video_width = req_w;
        g_video_height = req_h;

        vbe_write(VBE_DISPI_INDEX_ENABLE, 0);
        vbe_write(VBE_DISPI_INDEX_XRES, req_w);
        vbe_write(VBE_DISPI_INDEX_YRES, req_h);
        vbe_write(VBE_DISPI_INDEX_BPP, 32);
        vbe_write(VBE_DISPI_INDEX_VIRT_WIDTH, req_w);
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
        mode_us = (delta_uptime_ms() - mt0) * 1000u;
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
    p = append_str(p, " abi=");
    p = append_uint(p, g_vboxvideo_gpu_desc.abi_version);
    p = append_str(p, " caps=0x");
    p = append_hex32(p, g_vboxvideo_gpu_desc.caps);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    {
        char perf[176];
        char *q = perf;
        q = append_str(q, "METEORIT_PERF op=driver_init driver=vboxvideo mode=");
        q = append_uint(q, width);
        q = append_str(q, "x");
        q = append_uint(q, height);
        q = append_str(q, " mode_us=");
        q = append_uint(q, mode_us);
        q = append_str(q, "\n");
        *q = '\0';
        delta_serial_print(perf);
    }
    return 0;
}

int delta_driver_service(void)
{
    unsigned w = 0, h = 0, bpp = 0;
    uint32_t now;

    if (!g_vmm_ready || g_video_width == 0 || g_video_height == 0)
        return 0;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_vmm_next_poll) < 0)
        return 0;
    g_vmm_next_poll = now + 1000u;
    if (!vbox_vmmdev_display_request(&w, &h, &bpp, 1))
        return 0;
    if (w == g_video_width && h == g_video_height)
        return 0;
    if (delta_drm_set_mode_auto(0, w, h, 32) == 0) {
        char line[96];
        char *p = line;
        p = append_str(p, "VBOXVIDEO: host resize mode=");
        p = append_uint(p, w);
        p = append_str(p, "x");
        p = append_uint(p, h);
        p = append_str(p, " bpp=32\n");
        *p = '\0';
        delta_serial_print(line);
        g_video_width = w;
        g_video_height = h;
    }
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return (g_vmm_ready && g_video_width && g_video_height) ? 1000u : 0u;
}

DELTA_DRIVER_REGISTER("vboxvideo", "1.0.0", "drm_kms", vboxvideo_init, 0);
