#include "driver_entry.h"
#include "gpu/gpu_driver.h"
#include "gpu/gpu_vbe.h"
#include "gpu/gpu_plane.h"
#include "libdelta.h"
#include "boot/bootinfo.h"
#include "kernel/gpu3d_rpc.h"
#include "svga3.h"

#define VBOXVIDEO_VENDOR 0x80EEu
#define VBOXVIDEO_DEVICE 0xBEEFu
/* VMSVGA — VMware SVGA II, используемый VirtualBox при graphicscontroller=vmsvga. */
#define VMSVGA_VENDOR    0x15ADu
#define VMSVGA_DEVICE    0x0405u

#define VBOXVIDEO_MAX_WIDTH        1920u
#define VBOXVIDEO_MAX_HEIGHT       1200u
#define VBOXVIDEO_DEFAULT_WIDTH    1280u
#define VBOXVIDEO_DEFAULT_HEIGHT   1024u
#define VBOXVIDEO_FALLBACK_WIDTH   1024u
#define VBOXVIDEO_FALLBACK_HEIGHT  768u
#define VBOXVIDEO_MIN_WIDTH        320u
#define VBOXVIDEO_MIN_HEIGHT       200u
#define VBOXVIDEO_DEFAULT_VRAM     (16u * 1024u * 1024u)

static unsigned char *g_fb_map;
static uint32_t g_fb_map_width;
static uint32_t g_fb_map_height;
static uint32_t g_fb_map_pitch;
static int g_is_vmsvga;
static uint8_t *g_cursor_map;
static uint64_t g_cursor_map_phys;
static int g_vmm_poll_enabled = 1;
static gpu_sw_cursor_t g_sw_cursor;
static gpu_vblank_pacer_t g_vblank;

static int vboxvideo_ops_fill(uint32_t x, uint32_t y, uint32_t w,
                              uint32_t h, uint32_t argb);
static int vboxvideo_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                              uint32_t dy, uint32_t w, uint32_t h);
static int vboxvideo_ops_submit_3d(uint32_t cmd, const void *data,
                                   uint32_t len);
static int vboxvideo_ops_blit_locked(uint32_t dx, uint32_t dy,
                                     const uint32_t *src, uint32_t w,
                                     uint32_t h);
static int vboxvideo_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
                                    uint32_t h, const uint32_t *argb);
static int vboxvideo_ops_vblank_wait(uint32_t timeout_ms);

static const gpu_driver_ops_t g_vboxvideo_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    gpu_vbe_ops_modeset,
    gpu_vbe_ops_flip,
    gpu_vbe_ops_fb_create,
    gpu_vbe_ops_fb_destroy,
    gpu_vbe_ops_event_poll,
    vboxvideo_ops_fill,
    vboxvideo_ops_copy,
    vboxvideo_ops_submit_3d,
    vboxvideo_ops_blit_locked,
    vboxvideo_ops_cursor_set,
    vboxvideo_ops_vblank_wait
};

static gpu_driver_desc_t g_vboxvideo_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "vboxvideo", "1.1.0", "drm_kms",
    VBOXVIDEO_VENDOR, VBOXVIDEO_DEVICE,
    VBOXVIDEO_MAX_WIDTH, VBOXVIDEO_MAX_HEIGHT,
    GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
    GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
    GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_HOTPLUG |
    GPU_DRIVER_CAP_MMIO | GPU_DRIVER_CAP_VBE |
    GPU_DRIVER_CAP_VBLANK,
    &g_vboxvideo_ops
};

#define VBOXGUEST_VENDOR            0x80EEu
#define VBOXGUEST_DEVICE            0xCAFEu
#define VMMDEV_REQUEST_HEADER_VER   0x00010001u
#define VMMDEV_REQUESTOR_USR_DRV    1u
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
    g_vmm_next_poll = delta_uptime_ms() + 250u;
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
    vmm_put32(g_vmm_dma, 20, VMMDEV_REQUESTOR_USR_DRV);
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
    /* VMMDevDisplayChangeRequest2: header(24) + xres/yres/bpp/eventAck/display. */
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
    if (xres < VBOXVIDEO_MIN_WIDTH || yres < VBOXVIDEO_MIN_HEIGHT ||
        xres > VBOXVIDEO_MAX_WIDTH || yres > VBOXVIDEO_MAX_HEIGHT)
        return 0;
    if (bits != 0 && bits != 32u)
        return 0;
    *w = (unsigned)xres;
    *h = (unsigned)yres;
    *bpp = 32u;
    return 1;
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

static int vboxvideo_ops_fill(uint32_t x, uint32_t y, uint32_t w,
                              uint32_t h, uint32_t argb)
{
    int rc;

    if (!g_fb_map)
        return -1;
    rc = gpu_plane_fill(g_fb_map, g_fb_map_width, g_fb_map_height,
                        g_fb_map_pitch, GPU_PLANE_FMT_BGR,
                        (int32_t)x, (int32_t)y, w, h, argb);
    if (rc == 0 && svga3_ready())
        (void)svga3_present((int32_t)x, (int32_t)y, w, h);
    return rc;
}

static int vboxvideo_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                              uint32_t dy, uint32_t w, uint32_t h)
{
    int rc;

    if (!g_fb_map)
        return -1;
    if (svga3_rect_copy(sx, sy, dx, dy, w, h) == 0) {
        if (svga3_ready())
            (void)svga3_present((int32_t)dx, (int32_t)dy, w, h);
        return 0;
    }
    rc = gpu_plane_copy(g_fb_map, g_fb_map_width, g_fb_map_height,
                        g_fb_map_pitch, GPU_PLANE_FMT_BGR,
                        sx, sy, dx, dy, w, h);
    if (rc == 0 && svga3_ready())
        (void)svga3_present((int32_t)dx, (int32_t)dy, w, h);
    return rc;
}

static int vboxvideo_ops_submit_3d(uint32_t cmd, const void *data, uint32_t len)
{
    if (!svga3_has_3d())
        return -1;
    return svga3_submit_3d(cmd, data, len);
}

static int vboxvideo_ops_blit_locked(uint32_t dx, uint32_t dy,
                                     const uint32_t *src, uint32_t w,
                                     uint32_t h)
{
    int rc;

    if (!g_fb_map)
        return -1;
    rc = gpu_plane_blit(g_fb_map, g_fb_map_width, g_fb_map_height,
                        g_fb_map_pitch, GPU_PLANE_FMT_BGR,
                        dx, dy, src, w, h);
    if (rc == 0 && svga3_ready())
        (void)svga3_present((int32_t)dx, (int32_t)dy, w, h);
    return rc;
}

static int vboxvideo_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
                                    uint32_t h, const uint32_t *argb)
{
    int had_old;
    int32_t old_x = g_sw_cursor.saved_x;
    int32_t old_y = g_sw_cursor.saved_y;
    uint32_t old_w = g_sw_cursor.saved_w;
    uint32_t old_h = g_sw_cursor.saved_h;
    int rc;

    if (!g_fb_map)
        return -1;
    had_old = g_sw_cursor.saved;
    if (!argb || w == 0u || h == 0u) {
        (void)gpu_sw_cursor_restore(g_fb_map, g_fb_map_width,
                                    g_fb_map_height, g_fb_map_pitch,
                                    &g_sw_cursor);
        if (svga3_ready() && had_old)
            (void)svga3_present(old_x, old_y, old_w, old_h);
        return 0;
    }
    rc = gpu_sw_cursor_update(g_fb_map, g_fb_map_width, g_fb_map_height,
                              g_fb_map_pitch, GPU_PLANE_FMT_BGR,
                              &g_sw_cursor, (int32_t)x, (int32_t)y,
                              w, h, 0, 0, argb);
    if (rc == 0 && svga3_ready()) {
        if (had_old)
            (void)svga3_present(old_x, old_y, old_w, old_h);
        (void)svga3_present((int32_t)x, (int32_t)y, w, h);
    }
    return rc;
}

static int vboxvideo_ops_vblank_wait(uint32_t timeout_ms)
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

static uint32_t vbox_vbe_read_vram_size(void)
{
    uint32_t vram;

    /* VirtualBox отдаёт размер VRAM при 32-битном чтении DATA-порта,
     * если в INDEX_ID записан ID, отличный от VBE_DISPI_ID_CFG. После
     * проверки ANYX/HGSMI текущий ID гарантированно не CFG. */
    vram = (uint32_t)delta_drv_io_read(GPU_VBE_DATA_PORT, 4);
    if (vram < (1u * 1024u * 1024u) ||
        vram > (256u * 1024u * 1024u))
        vram = VBOXVIDEO_DEFAULT_VRAM;
    return vram;
}

static int vbox_vbe_program_mode(uint32_t width, uint32_t height,
                                 uint32_t vram_bytes, uint32_t *out_w,
                                 uint32_t *out_h, uint32_t *out_bpp,
                                 uint32_t *out_pitch)
{
    uint32_t got_w, got_h, got_bpp, virt_width, enable;
    uint64_t fb_size;

    if (width < VBOXVIDEO_MIN_WIDTH || width > VBOXVIDEO_MAX_WIDTH ||
        height < VBOXVIDEO_MIN_HEIGHT || height > VBOXVIDEO_MAX_HEIGHT)
        return 0;
    if (!gpu_vbe_program(width, height, 32u))
        return 0;
    got_w = gpu_vbe_read(GPU_VBE_INDEX_XRES);
    got_h = gpu_vbe_read(GPU_VBE_INDEX_YRES);
    got_bpp = gpu_vbe_read(GPU_VBE_INDEX_BPP);
    enable = gpu_vbe_read(GPU_VBE_INDEX_ENABLE);
    if (got_w != width || got_h != height || got_bpp != 32u ||
        (enable & GPU_VBE_ENABLED) == 0u)
        return 0;
    virt_width = gpu_vbe_read(GPU_VBE_INDEX_VIRT_WIDTH);
    if (virt_width < got_w || virt_width > 8192u)
        virt_width = got_w;
    fb_size = (uint64_t)virt_width * 4ull * got_h;
    if (!fb_size || fb_size > vram_bytes ||
        fb_size > (64ull * 1024ull * 1024ull))
        return 0;
    if (out_w) *out_w = got_w;
    if (out_h) *out_h = got_h;
    if (out_bpp) *out_bpp = got_bpp;
    if (out_pitch) *out_pitch = virt_width * 4u;
    return 1;
}

static int vboxvideo_init(unsigned arg)
{
    int pci;
    int active = 0, set_ok = 0, programmed = 0;
    int vbox_video_ok = 0, hgsmi_ok = 0, anyx_ok = 0;
    uint32_t bar0, bar1, command;
    uint32_t id, width = 0, height = 0, bpp = 0, pitch = 0;
    uint32_t bytes_per_pixel;
    uint32_t mode_us = 0;
    uint32_t vram;
    uint64_t fb_phys;
    uint64_t fb_size;
    uint64_t fb_bar_phys = 0;
    uint64_t fifo_phys = 0;
    uint32_t io_base = 0;
    int svga3_ok = 0;
    svga3_mode_t svga3_m;
    struct sys_drv_fb_info info;
    char line[256];
    char *p;

    (void)arg;
    if (!gpu_driver_desc_valid(&g_vboxvideo_gpu_desc) ||
        !gpu_driver_ops_valid(&g_vboxvideo_ops))
        return 1;
    if (arg & 2u)
        g_vmm_poll_enabled = 0;
    g_is_vmsvga = 0;
    pci = delta_drv_pci_find(VBOXVIDEO_VENDOR, VBOXVIDEO_DEVICE);
    if (pci < 0) {
        pci = delta_drv_pci_find(VMSVGA_VENDOR, VMSVGA_DEVICE);
        if (pci >= 0)
            g_is_vmsvga = 1;
    }
    if (pci < 0) {
        delta_serial_print("VBOXVIDEO: device not present\n");
        return 0;
    }

    command = delta_drv_pci_read((unsigned)pci, 0x04);
    (void)delta_drv_pci_write((unsigned)pci, 0x04, command | 0x0007u);
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    bar1 = delta_drv_pci_read((unsigned)pci, 0x14);
    if (g_is_vmsvga) {
        /* У VMware SVGA II BAR0 — порты регистров/индекса, BAR1 — framebuffer,
         * BAR2 — FIFO-память SVGA3. */
        if ((bar0 & 1u) == 0u || (bar1 & 1u) != 0u) {
            delta_serial_print("VBOXVIDEO ERROR: invalid VMSVGA BAR0/BAR1\n");
            return 1;
        }
        io_base = bar0 & ~3u;
        fb_phys = (uint64_t)(bar1 & ~0xFu);
        if ((bar1 & 0x6u) == 0x4u) {
            fb_phys |= (uint64_t)delta_drv_pci_read((unsigned)pci, 0x18) << 32;
            {
                uint32_t bar2 = delta_drv_pci_read((unsigned)pci, 0x1Cu);
                if ((bar2 & 1u) == 0u) {
                    fifo_phys = (uint64_t)(bar2 & ~0xFu);
                    if ((bar2 & 0x6u) == 0x4u)
                        fifo_phys |= (uint64_t)delta_drv_pci_read((unsigned)pci,
                                                                  0x20u) << 32;
                }
            }
        } else {
            uint32_t bar2 = delta_drv_pci_read((unsigned)pci, 0x18u);
            if ((bar2 & 1u) == 0u) {
                fifo_phys = (uint64_t)(bar2 & ~0xFu);
                if ((bar2 & 0x6u) == 0x4u)
                    fifo_phys |= (uint64_t)delta_drv_pci_read((unsigned)pci,
                                                              0x1Cu) << 32;
            }
        }
        fb_bar_phys = fb_phys;
    } else {
        if ((bar0 & 1u) != 0) {
            delta_serial_print("VBOXVIDEO ERROR: invalid PCI BAR0\n");
            return 1;
        }
        fb_phys = (uint64_t)(bar0 & ~0xFu);
        if ((bar0 & 0x6u) == 0x4u)
            fb_phys |= (uint64_t)bar1 << 32;
    }

    id = gpu_vbe_read(GPU_VBE_INDEX_ID);
    vbox_video_ok = g_is_vmsvga ? 0 : gpu_vbe_check_id(GPU_VBE_ID_VBOX_VIDEO);
    hgsmi_ok = g_is_vmsvga ? 0 : gpu_vbe_check_id(GPU_VBE_ID_HGSMI);
    anyx_ok = g_is_vmsvga ? 0 : gpu_vbe_check_id(GPU_VBE_ID_ANYX);
    (void)vbox_video_ok;
    vram = vbox_vbe_read_vram_size();
    /* VirtualBox запоминает ID, записанный gpu_vbe_check_id(), и после
     * проверок ANYX/HGSMI регистр ID перестаёт быть Bochs VBE ID. Это
     * ломает определение bga в drm-kms (caps MODESET/PAGE_FLIP и пул FB).
     * Возвращаем исходный VBE ID, уже прочитав размер VRAM. */
    if (id >= GPU_VBE_ID0 && id <= GPU_VBE_ID5)
        gpu_vbe_write(GPU_VBE_INDEX_ID, (unsigned)id);
    vbox_vmmdev_report_guest_info();
    vbox_vmmdev_report_caps();
    active = delta_drv_fb_get(&info);
    if (active) {
        fb_phys = (uint64_t)info.addr_lo |
                  ((uint64_t)info.addr_hi << 32);
        width = info.width;
        height = info.height;
        bpp = info.bpp;
        pitch = info.pitch;
        if (width && height) {
            g_video_width = width;
            g_video_height = height;
        }
    } else {
        unsigned req_w = 0, req_h = 0, req_bpp = 0;
        unsigned cur_w, cur_h, cur_bpp, enable;
        int have_mode = 0;
        uint32_t mt0 = delta_uptime_ms();

        if (vbox_vmmdev_display_request(&req_w, &req_h, &req_bpp, 1) ||
            vbox_vmmdev_display_request(&req_w, &req_h, &req_bpp, 0))
            have_mode = 1;
        if (!have_mode) {
            enable = gpu_vbe_read(GPU_VBE_INDEX_ENABLE);
            cur_w = gpu_vbe_read(GPU_VBE_INDEX_XRES);
            cur_h = gpu_vbe_read(GPU_VBE_INDEX_YRES);
            cur_bpp = gpu_vbe_read(GPU_VBE_INDEX_BPP);
            if ((enable & GPU_VBE_ENABLED) &&
                cur_w >= VBOXVIDEO_MIN_WIDTH &&
                cur_h >= VBOXVIDEO_MIN_HEIGHT && cur_bpp == 32u &&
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

        if (vbox_vbe_program_mode(req_w, req_h, vram,
                                  &width, &height, &bpp, &pitch) ||
            vbox_vbe_program_mode(VBOXVIDEO_FALLBACK_WIDTH,
                                  VBOXVIDEO_FALLBACK_HEIGHT, vram,
                                  &width, &height, &bpp, &pitch) ||
            vbox_vbe_program_mode(800u, 600u, vram,
                                  &width, &height, &bpp, &pitch)) {
            programmed = 1;
        }
        if (!programmed) {
            /* Режим мог остаться от BIOS: используем его, если он валиден. */
            enable = gpu_vbe_read(GPU_VBE_INDEX_ENABLE);
            width = gpu_vbe_read(GPU_VBE_INDEX_XRES);
            height = gpu_vbe_read(GPU_VBE_INDEX_YRES);
            bpp = gpu_vbe_read(GPU_VBE_INDEX_BPP);
            if ((enable & GPU_VBE_ENABLED) && bpp == 32u &&
                width >= VBOXVIDEO_MIN_WIDTH && height >= VBOXVIDEO_MIN_HEIGHT &&
                width <= VBOXVIDEO_MAX_WIDTH && height <= VBOXVIDEO_MAX_HEIGHT) {
                unsigned virt_width = gpu_vbe_read(GPU_VBE_INDEX_VIRT_WIDTH);
                if (virt_width < width || virt_width > 8192u)
                    virt_width = width;
                pitch = virt_width * 4u;
            } else {
                width = height = bpp = pitch = 0;
            }
        }
        if (programmed) {
            g_video_width = width;
            g_video_height = height;
        }
        bytes_per_pixel = bpp == 8u ? 1u : (bpp == 16u ? 2u :
                           (bpp == 24u ? 3u : 4u));
        fb_size = (uint64_t)pitch * height;
        if (programmed && width && height && bpp == 32u &&
            fb_phys != 0 && (fb_phys & 0xFFFu) == 0 &&
            pitch >= width * bytes_per_pixel && fb_size != 0 &&
            fb_size <= vram && fb_size <= (64ull * 1024ull * 1024ull)) {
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

    if (g_is_vmsvga && io_base && fb_bar_phys && fifo_phys) {
        uint32_t want_w = (width >= VBOXVIDEO_MIN_WIDTH &&
                           width <= VBOXVIDEO_MAX_WIDTH) ?
                          width : VBOXVIDEO_DEFAULT_WIDTH;
        uint32_t want_h = (height >= VBOXVIDEO_MIN_HEIGHT &&
                           height <= VBOXVIDEO_MAX_HEIGHT) ?
                          height : VBOXVIDEO_DEFAULT_HEIGHT;
        /* drm-kms для Bochs VBE предпочитает 1280x720 вместо 1280x1024;
         * выбираем тот же режим сразу для SVGA3, чтобы VBE и FIFO-режим
         * не расходились после инициализации drm-kms. */
        if (want_w == 1280u && want_h == 1024u)
            want_h = 720u;
        uint32_t t0 = delta_uptime_ms();
        svga3_mode_t sm;
        if (svga3_init(io_base, fb_bar_phys, fifo_phys,
                       want_w, want_h, &sm) == 0) {
            struct sys_drv_fb_info out;
            svga3_ok = 1;
            svga3_m = sm;
            width = sm.width;
            height = sm.height;
            bpp = 32u;
            pitch = sm.pitch;
            fb_phys = fb_bar_phys + sm.fb_offset;
            vram = sm.vram_size;
            g_video_width = width;
            g_video_height = height;
            out.addr_lo = (uint32_t)fb_phys;
            out.addr_hi = (uint32_t)(fb_phys >> 32);
            out.pitch = pitch;
            out.width = width;
            out.height = height;
            out.bpp = 32u;
            out.format = FB_FORMAT_BGR;
            if (delta_drv_fb_set(&out) == 0)
                set_ok = 1;
            mode_us = (delta_uptime_ms() - t0) * 1000u;
        }
    }

    if (width && height && pitch && bpp == 32u && fb_phys != 0) {
        uint64_t map_size = (uint64_t)pitch * height;
        if (map_size != 0 && map_size <= (64ull * 1024ull * 1024ull)) {
            g_fb_map = (unsigned char *)delta_drv_vram_map(
                (uint64_t)fb_phys, (unsigned)map_size);
            if (!g_fb_map)
                g_fb_map = (unsigned char *)delta_drv_mmio_map(
                    (uint64_t)fb_phys, (unsigned)map_size);
            if (g_fb_map) {
                g_fb_map_width = width;
                g_fb_map_height = height;
                g_fb_map_pitch = pitch;
                g_vboxvideo_gpu_desc.caps |= GPU_DRIVER_CAP_ACCEL2D |
                                             GPU_DRIVER_CAP_CURSOR_PLANE;
                if (svga3_has_alpha_cursor())
                    g_vboxvideo_gpu_desc.caps |= GPU_DRIVER_CAP_HW_CURSOR;
                if (svga3_has_3d())
                    g_vboxvideo_gpu_desc.caps |= GPU_DRIVER_CAP_ACCEL3D;
                gpu_sw_cursor_reset(&g_sw_cursor);
                gpu_vblank_init(&g_vblank, GPU_PLANE_REFRESH_DEFAULT_HZ);
            }
        }
    }
    if (g_is_vmsvga) {
        g_vboxvideo_gpu_desc.vendor_id = VMSVGA_VENDOR;
        g_vboxvideo_gpu_desc.device_id = VMSVGA_DEVICE;
    }

    p = line;
    p = append_str(p, "VBOXVIDEO ready id=0x");
    p = append_hex32(p, id);
    p = append_str(p, active ? " active=1" : " active=0");
    p = append_str(p, set_ok ? " set=ok" : " set=no");
    p = append_str(p, " ctrl=");
    p = append_str(p, g_is_vmsvga ? "vmsvga" : "vbox-vbe");
    p = append_str(p, " accel2d=");
    p = append_uint(p, (g_vboxvideo_gpu_desc.caps & GPU_DRIVER_CAP_ACCEL2D) ? 1u : 0u);
    p = append_str(p, " accel3d=");
    p = append_uint(p, (g_vboxvideo_gpu_desc.caps & GPU_DRIVER_CAP_ACCEL3D) ? 1u : 0u);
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
    p = append_str(p, " hgsmi=");
    p = append_uint(p, (unsigned)hgsmi_ok);
    p = append_str(p, " anyx=");
    p = append_uint(p, (unsigned)anyx_ok);
    p = append_str(p, " abi=");
    p = append_uint(p, g_vboxvideo_gpu_desc.abi_version);
    p = append_str(p, " caps=0x");
    p = append_hex32(p, g_vboxvideo_gpu_desc.caps);
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    if (g_fb_map)
        delta_serial_print(svga3_has_alpha_cursor() ?
            "VBOXVIDEO 2D: accel2d=1 blit=1 cursor=hw resize=event vblank=sw\n" :
            "VBOXVIDEO 2D: accel2d=1 blit=1 cursor=sw resize=event vblank=sw\n");
    else
        delta_serial_print("VBOXVIDEO 2D: accel2d=0 blit=0 cursor=0 resize=event vblank=sw\n");
    if (g_is_vmsvga) {
        char sline[192];
        char *q = sline;
        if (svga3_ok) {
            q = append_str(q, "VMSVGA SVGA3: ready=1 id=0x");
            q = append_hex32(q, svga3_m.id);
            q = append_str(q, " fifo_caps=0x");
            q = append_hex32(q, svga3_m.fifo_caps);
            q = append_str(q, " hwver=0x");
            q = append_hex32(q, svga3_m.hwversion);
            q = append_str(q, " 3d=");
            q = append_uint(q, svga3_m.has_3d);
            q = append_str(q, " caps=0x");
            q = append_hex32(q, svga3_m.capabilities);
            q = append_str(q, "\n");
        } else {
            q = append_str(q, "VMSVGA SVGA3: ready=0 (VBE fallback)\n");
        }
        *q = '\0';
        delta_serial_print(sline);
    }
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

/* --- GPU3D RPC: native SVGA3 backend для DGL/meteoritGL --- */

static void vbox_copy_bytes(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i;
    for (i = 0u; i < n; i++)
        d[i] = s[i];
}

static void vbox_zero_bytes(void *dst, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t i;
    for (i = 0u; i < n; i++)
        d[i] = 0u;
}

static void vbox_rpc_reply(int pid, uint32_t seq, int32_t status,
                           uint32_t value, const void *data, uint32_t len)
{
    gpu3d_rpc_response_t resp;

    if (pid <= 0)
        return;
    vbox_zero_bytes(&resp, (uint32_t)sizeof(resp));
    resp.seq = seq;
    resp.status = status;
    resp.value = value;
    if (len > (uint32_t)sizeof(resp.data))
        len = (uint32_t)sizeof(resp.data);
    resp.len = len;
    if (len && data)
        vbox_copy_bytes(resp.data, data, len);
    (void)delta_ipc_send(pid, GPU3D_RPC_RESP_TYPE, &resp,
                         (unsigned)sizeof(resp));
}

static int vbox_cursor_rpc(const uint32_t a[6])
{
    uint64_t phys = (uint64_t)a[0] | ((uint64_t)a[1] << 32);
    int32_t x = (int16_t)(a[2] & 0xFFFFu);
    int32_t y = (int16_t)(a[2] >> 16);
    uint32_t w = a[3] & 0xFFFFu;
    uint32_t h = a[3] >> 16;
    uint32_t hot_x = a[4] & 0xFFFFu;
    uint32_t hot_y = a[4] >> 16;

    if (!svga3_has_alpha_cursor())
        return -1;
    if (!a[5] || !phys) {
        (void)svga3_cursor_hide();
        return 0;
    }
    if (w == 0u || h == 0u || w > 64u || h > 64u)
        return -1;
    if (!g_cursor_map || g_cursor_map_phys != phys) {
        g_cursor_map = (uint8_t *)delta_drv_vram_map(phys, 64u * 64u * 4u);
        if (!g_cursor_map)
            g_cursor_map = (uint8_t *)delta_drv_mmio_map(phys,
                                                         64u * 64u * 4u);
        g_cursor_map_phys = phys;
    }
    if (!g_cursor_map)
        return -1;
    if (svga3_cursor_define(hot_x, hot_y, w, h,
                            (const uint32_t *)g_cursor_map, 64u) != 0)
        return -1;
    return svga3_cursor_move(x, y);
}

static int vbox_present_rect_shm(uint32_t shm_id, uint32_t off,
                                 uint32_t x, uint32_t y,
                                 uint32_t w, uint32_t h, uint32_t src_pitch)
{
    uint8_t *base;
    uint32_t row;

    if (!g_fb_map || !w || !h || src_pitch < w * 4u)
        return -1;
    if (x >= g_fb_map_width || y >= g_fb_map_height ||
        w > g_fb_map_width - x || h > g_fb_map_height - y)
        return -1;
    base = (uint8_t *)delta_shm_attach((int)shm_id);
    if (!base)
        return -1;
    for (row = 0u; row < h; row++) {
        uint8_t *dst = g_fb_map +
                       (uint64_t)(y + row) * g_fb_map_pitch + x * 4u;
        const uint8_t *src = base + (uint64_t)off +
                             (uint64_t)(y + row) * src_pitch + x * 4u;
        vbox_copy_bytes(dst, src, w * 4u);
    }
    (void)delta_shm_detach(base);
    if (svga3_ready())
        (void)svga3_present((int32_t)x, (int32_t)y, w, h);
    return 0;
}

static int vbox_present_shm(uint32_t shm_id, uint32_t off,
                            uint32_t width, uint32_t height,
                            int32_t dst_x, int32_t dst_y)
{
    uint8_t *base;
    uint64_t bytes;
    uint32_t row;

    if (!g_fb_map || !width || !height)
        return -1;
    if (width > g_fb_map_width || height > g_fb_map_height ||
        dst_x < 0 || dst_y < 0 ||
        (uint32_t)dst_x > g_fb_map_width - width ||
        (uint32_t)dst_y > g_fb_map_height - height)
        return -1;
    bytes = (uint64_t)width * (uint64_t)height * 4u;
    if (bytes == 0u || bytes > (64ull * 1024ull * 1024ull))
        return -1;
    base = (uint8_t *)delta_shm_attach((int)shm_id);
    if (!base)
        return -1;
    for (row = 0u; row < height; row++) {
        uint8_t *dst = g_fb_map +
                       (uint64_t)((uint32_t)dst_y + row) * g_fb_map_pitch +
                       (uint32_t)dst_x * 4u;
        const uint8_t *src = base + (uint64_t)off +
                            (uint64_t)row * (uint64_t)width * 4u;
        vbox_copy_bytes(dst, src, width * 4u);
    }
    (void)delta_shm_detach(base);
    if (svga3_ready())
        (void)svga3_present(dst_x, dst_y, width, height);
    return 0;
}

static void vbox_rpc_handle(const gpu3d_rpc_request_t *req, int sender)
{
    int pid = sender > 0 ? sender : (int)req->pid;
    int32_t status = -1;
    uint32_t value = 0u;

    switch (req->op) {
    case GPU3D_RPC_OP_SVGA3_INFO: {
        uint32_t dims[4];
        dims[0] = g_fb_map_width;
        dims[1] = g_fb_map_height;
        dims[2] = 1u; /* формат B8G8R8A8/X8R8G8B8 */
        dims[3] = svga3_has_3d() ? 1u : 0u;
        value = svga3_ready() ? 1u : 0u;
        vbox_rpc_reply(pid, req->seq, 0, value, dims,
                       (uint32_t)sizeof(dims));
        return;
    }
    case GPU3D_RPC_OP_SVGA3_SUBMIT: {
        uint32_t cmd = req->args[0];
        if (svga3_has_3d() &&
            svga3_submit_3d(cmd, req->len ? req->data : 0,
                            req->len) == 0)
            status = 0;
        break;
    }
    case GPU3D_RPC_OP_SVGA3_SYNC:
        if (svga3_ready() && svga3_sync() == 0)
            status = 0;
        break;
    case GPU3D_RPC_OP_SVGA3_PRESENT_SHM:
        if (vbox_present_shm(req->args[0], req->args[1], req->args[2],
                             req->args[3], (int32_t)req->args[4],
                             (int32_t)req->args[5]) == 0)
            status = 0;
        break;
    case GPU3D_RPC_OP_SVGA3_PRESENT_RECT:
        if (vbox_present_rect_shm(req->args[0], req->args[1],
                                  req->args[2] & 0xFFFFu,
                                  req->args[2] >> 16,
                                  req->args[3] & 0xFFFFu,
                                  req->args[3] >> 16,
                                  req->args[4]) == 0)
            status = 0;
        break;
    case GPU3D_RPC_OP_SVGA3_CURSOR:
        if (g_is_vmsvga && vbox_cursor_rpc(req->args) == 0)
            status = 0;
        break;
    default:
        break;
    }
    vbox_rpc_reply(pid, req->seq, status, value, 0, 0u);
}

static void vbox_poll_host_resize(void)
{
    unsigned w = 0u, h = 0u, bpp = 0u;
    uint32_t now;

    if (!g_vmm_poll_enabled || !g_vmm_ready ||
        !g_video_width || !g_video_height)
        return;
    now = delta_uptime_ms();
    if ((int32_t)(now - g_vmm_next_poll) < 0)
        return;
    g_vmm_next_poll = now + 250u;
    if (!vbox_vmmdev_display_request(&w, &h, &bpp, 1))
        return;
    if (w == g_video_width && h == g_video_height)
        return;
    /* Host-resize публикует событие владельцу экрана (meteoritd), который
     * применяет новый режим через DRM/KMS. */
    if (delta_drv_display_event(w, h, 32u) == 0) {
        char line[96];
        char *p = line;
        p = append_str(p, "VBOXVIDEO: host resize event=");
        p = append_uint(p, w);
        p = append_str(p, "x");
        p = append_uint(p, h);
        p = append_str(p, " bpp=32\n");
        *p = '\0';
        delta_serial_print(line);
        g_video_width = w;
        g_video_height = h;
    }
}

int delta_driver_service(void)
{
    unsigned i;

    for (i = 0u; i < 16u; i++) {
        uint8_t buf[GPU3D_RPC_MSG_MAX];
        int sender = 0;
        int n = delta_ipc_recv_from(GPU3D_RPC_REQ_TYPE, buf,
                                    (unsigned)sizeof(buf), &sender);
        if (n < (int)sizeof(gpu3d_rpc_request_t))
            break;
        vbox_rpc_handle((const gpu3d_rpc_request_t *)(const void *)buf,
                        sender);
    }
    vbox_poll_host_resize();
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    /* VMMDev опрашивается раз в 250 мс; IPC-запросы GPU3D будят цикл
     * сразу через delta_ipc_wait(). */
    return (g_vmm_ready && g_vmm_poll_enabled) ? 50u :
                                                  DELTA_DRIVER_SERVICE_WAIT;
}

DELTA_DRIVER_REGISTER("vboxvideo", "1.1.0", "drm_kms", vboxvideo_init, 0);
