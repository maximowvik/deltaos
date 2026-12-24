/* virtio-gpu — драйвер VirtIO GPU (PCI 1AF4:1050), этап 9.5.3.
 *
 * Реализован 2D-бэкенд через legacy virtio-pci control queue:
 * feature negotiation (VIRGL не запрашиваем), RESOURCE_CREATE_2D/
 * ATTACH_BACKING/TRANSFER_TO_HOST_2D/SET_SCANOUT/RESOURCE_FLUSH,
 * cursor plane (UPDATE_CURSOR). При отсутствии legacy I/O BAR или
 * устройства драйвер честно сообщает caps=0 и не притворяется
 * ускорителем; программный fallback остаётся за композитором. */

#include "driver_entry.h"
#include "libdelta.h"
#include "boot/bootinfo.h"
#include "gpu/gpu_driver.h"
#include "gpu/gpu_plane.h"
#include <string.h>

#define VIRTIO_GPU_VENDOR       0x1AF4u
#define VIRTIO_GPU_DEVICE       0x1050u

/* VirtIO legacy PCI I/O registers. */
#define VIO_REG_FEATURES        0x00u
#define VIO_REG_GUEST_FEATURES  0x04u
#define VIO_REG_QUEUE_PFN       0x08u
#define VIO_REG_QUEUE_SIZE      0x0Cu
#define VIO_REG_QUEUE_SELECT    0x0Eu
#define VIO_REG_QUEUE_NOTIFY    0x10u
#define VIO_REG_STATUS          0x12u
#define VIO_REG_ISR             0x13u

#define VIO_STATUS_ACK          1u
#define VIO_STATUS_DRIVER       2u
#define VIO_STATUS_DRIVER_OK    4u
#define VIO_STATUS_FAILED       128u

#define VG_CMD_GET_DISPLAY_INFO       0x0100u
#define VG_CMD_RESOURCE_CREATE_2D     0x0101u
#define VG_CMD_RESOURCE_UNREF         0x0102u
#define VG_CMD_SET_SCANOUT            0x0103u
#define VG_CMD_TRANSFER_TO_HOST_2D    0x0104u
#define VG_CMD_RESOURCE_FLUSH         0x0105u
#define VG_CMD_RESOURCE_ATTACH_BACKING 0x0106u
#define VG_CMD_UPDATE_CURSOR          0x0300u
#define VG_RESP_OK_NODATA             0x1100u
#define VG_RESP_OK_DISPLAY_INFO       0x1101u
#define VG_FMT_B8G8R8A8_UNORM         1u

#define VG_FB_MAX 4
#define VG_REQ_OFF 0u
#define VG_RESP_OFF 512u
#define VG_RESP_MAX 512u
#define VG_DMA_SIZE 16384u

typedef struct vg_fb {
    int used;
    uint32_t id;
    uint32_t res_id;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t format;
    uint32_t size;
    uint32_t phys;
    unsigned char *pixels;
} vg_fb_t;

static uint32_t g_io_base;
static int g_ready;
static int g_queue_ready;
static unsigned char *g_queue;
static uint32_t g_queue_phys;
static uint32_t g_queue_size;
static uint32_t g_desc_off, g_avail_off, g_used_off;
static uint32_t g_avail_idx;
static uint32_t g_last_used;
static unsigned char *g_dma;
static uint32_t g_dma_phys;
static uint32_t g_next_res_id = 1u;
static vg_fb_t g_fbs[VG_FB_MAX];
static vg_fb_t *g_active_fb;
static uint32_t g_display_w, g_display_h;
static uint32_t g_cursor_res;
static unsigned char *g_cursor_pixels;
static uint32_t g_cursor_phys;

static uint32_t get32(const unsigned char *p, unsigned off)
{
    return (uint32_t)p[off] | ((uint32_t)p[off + 1u] << 8) |
           ((uint32_t)p[off + 2u] << 16) | ((uint32_t)p[off + 3u] << 24);
}

static void put32(unsigned char *p, unsigned off, uint32_t v)
{
    p[off] = (unsigned char)(v & 0xFFu);
    p[off + 1] = (unsigned char)((v >> 8) & 0xFFu);
    p[off + 2] = (unsigned char)((v >> 16) & 0xFFu);
    p[off + 3] = (unsigned char)((v >> 24) & 0xFFu);
}

static void put64(unsigned char *p, unsigned off, uint64_t v)
{
    put32(p, off, (uint32_t)v);
    put32(p, off + 4u, (uint32_t)(v >> 32));
}

static void put16(unsigned char *p, unsigned off, uint16_t v)
{
    p[off] = (unsigned char)(v & 0xFFu);
    p[off + 1u] = (unsigned char)(v >> 8);
}

static void vg_hdr(unsigned char *p, uint32_t type)
{
    unsigned i;
    for (i = 0; i < 24u; i++) p[i] = 0;
    put32(p, 0, type);
}

static void vg_barrier(void)
{
    __asm__ volatile("" ::: "memory");
}

static int vg_wait_used(uint32_t timeout_ms)
{
    uint32_t start = delta_uptime_ms();
    uint32_t target = g_last_used + 1u;
    while (*(volatile uint16_t *)(g_queue + g_used_off + 2u) !=
           (uint16_t)target) {
        if ((uint32_t)(delta_uptime_ms() - start) >= timeout_ms)
            return -1;
        delta_yield();
        delta_sleep(1u);
    }
    g_last_used = target;
    return 0;
}

static int vg_submit(unsigned req_len, unsigned resp_len)
{
    unsigned char *desc = g_queue + g_desc_off;
    unsigned char *avail = g_queue + g_avail_off;
    uint16_t slot;

    if (!g_queue_ready || req_len == 0u || resp_len < 24u ||
        resp_len > VG_RESP_MAX)
        return -1;
    put64(desc, 0u, (uint64_t)g_dma_phys + VG_REQ_OFF);
    put32(desc, 8u, req_len);
    put16(desc, 12u, 0x1u); /* VRING_DESC_F_NEXT */
    put16(desc, 14u, 1u);
    put64(desc, 16u, (uint64_t)g_dma_phys + VG_RESP_OFF);
    put32(desc, 24u, resp_len);
    put16(desc, 28u, 0x2u); /* VRING_DESC_F_WRITE */
    put16(desc, 30u, 0u);
    slot = (uint16_t)(g_avail_idx % g_queue_size);
    *(volatile uint16_t *)(avail + 4u + slot * 2u) = 0u;
    vg_barrier();
    g_avail_idx++;
    *(volatile uint16_t *)(avail + 2u) = (uint16_t)g_avail_idx;
    vg_barrier();
    if (g_io_base) {
        (void)delta_drv_io_write(g_io_base + VIO_REG_QUEUE_NOTIFY, 2u, 0u);
    }
    return vg_wait_used(1000u);
}

static int vg_cmd(uint32_t type, unsigned req_len, unsigned resp_len,
                  uint32_t expect_resp)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    unsigned char *resp = g_dma + VG_RESP_OFF;
    uint32_t got;
    vg_hdr(req, type);
    memset(resp, 0, VG_RESP_MAX);
    if (vg_submit(req_len, resp_len) != 0)
        return -1;
    got = get32(resp, 0u);
    if (got != expect_resp)
        return -1;
    return 0;
}

static void vg_log(const char *prefix, uint32_t value, const char *suffix)
{
    char line[160];
    char *p = line;
    const char *s;
    char tmp[12];
    unsigned n = 0;

    for (s = prefix; s && *s; s++) *p++ = *s;
    if (value == 0u) {
        tmp[n++] = '0';
    } else {
        while (value && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + value % 10u);
            value /= 10u;
        }
    }
    while (n) *p++ = tmp[--n];
    for (s = suffix; s && *s; s++) *p++ = *s;
    *p = '\0';
    delta_serial_print(line);
}

static int vg_init_queue(uint32_t pci)
{
    uint32_t qsize, need;
    uint32_t bar0 = delta_drv_pci_read(pci, 0x10u);
    uint32_t cmd = delta_drv_pci_read(pci, 0x04u);
    (void)delta_drv_pci_write(pci, 0x04u, cmd | 0x0007u);
    if ((bar0 & 1u) == 0u || (bar0 & ~0x3u) == 0u) {
        delta_serial_print("VIRTIO-GPU: legacy I/O BAR missing, fallback\n");
        return -1;
    }
    g_io_base = bar0 & ~0x3u;
    (void)delta_drv_io_write(g_io_base + VIO_REG_STATUS, 1u, 0u);
    (void)delta_drv_io_write(g_io_base + VIO_REG_STATUS, 1u, VIO_STATUS_ACK);
    (void)delta_drv_io_write(g_io_base + VIO_REG_STATUS, 1u,
                             VIO_STATUS_ACK | VIO_STATUS_DRIVER);
    /* Виртуальный GPU 2D не требует feature bits; VIRGL опционально
     * отклоняется (в лог попадает факт наличия). */
    {
        uint32_t features = (uint32_t)delta_drv_io_read(
            g_io_base + VIO_REG_FEATURES, 4u);
        if (features & 1u)
            delta_serial_print("VIRTIO-GPU: VIRGL offered (not negotiated)\n");
    }
    (void)delta_drv_io_write(g_io_base + VIO_REG_GUEST_FEATURES, 4u, 0u);
    (void)delta_drv_io_write(g_io_base + VIO_REG_QUEUE_SELECT, 2u, 0u);
    qsize = (uint32_t)delta_drv_io_read(g_io_base + VIO_REG_QUEUE_SIZE, 2u);
    if (qsize < 2u || qsize > 256u) {
        vg_log("VIRTIO-GPU: invalid queue size ", qsize, "\n");
        return -1;
    }
    g_queue = (unsigned char *)delta_drv_dma_alloc(32768u, &g_queue_phys);
    if (!g_queue || (g_queue_phys & 0xFFFu) != 0u) {
        delta_serial_print("VIRTIO-GPU: queue DMA failed\n");
        return -1;
    }
    g_queue_size = qsize;
    g_desc_off = 0u;
    g_avail_off = (uint32_t)(qsize * 16u);
    /* used-ring должен быть выровнен на 4096. */
    need = g_avail_off + 4u + (uint32_t)(qsize * 2u);
    g_used_off = (need + 4095u) & ~4095u;
    if (g_used_off + 6u + (uint32_t)(qsize * 8u) > 32768u) {
        delta_serial_print("VIRTIO-GPU: queue layout overflow\n");
        return -1;
    }
    memset(g_queue, 0, 32768u);
    (void)delta_drv_io_write(g_io_base + VIO_REG_QUEUE_PFN, 4u,
                             g_queue_phys >> 12);
    (void)delta_drv_io_write(g_io_base + VIO_REG_STATUS, 1u,
                             VIO_STATUS_ACK | VIO_STATUS_DRIVER |
                             VIO_STATUS_DRIVER_OK);
    g_dma = (unsigned char *)delta_drv_dma_alloc(VG_DMA_SIZE, &g_dma_phys);
    if (!g_dma) {
        delta_serial_print("VIRTIO-GPU: request DMA failed\n");
        return -1;
    }
    memset(g_dma, 0, VG_DMA_SIZE);
    g_queue_ready = 1;
    g_last_used = *(volatile uint16_t *)(g_queue + g_used_off + 2u);
    g_avail_idx = *(volatile uint16_t *)(g_queue + g_avail_off + 2u);
    return 0;
}

static vg_fb_t *vg_fb_by_id(uint32_t id)
{
    unsigned i;
    for (i = 0; i < VG_FB_MAX; i++)
        if (g_fbs[i].used && g_fbs[i].id == id)
            return &g_fbs[i];
    return 0;
}

static int vg_transfer_flush(vg_fb_t *fb, uint32_t x, uint32_t y,
                             uint32_t w, uint32_t h)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb || !fb->used || !g_queue_ready) return -1;
    if (x >= fb->width || y >= fb->height) return -1;
    if (w > fb->width - x) w = fb->width - x;
    if (h > fb->height - y) h = fb->height - y;
    if (!w || !h) return -1;
    vg_hdr(req, VG_CMD_TRANSFER_TO_HOST_2D);
    put32(req, 24u, x);
    put32(req, 28u, y);
    put32(req, 32u, w);
    put32(req, 36u, h);
    put64(req, 40u, 0u);
    put32(req, 48u, fb->res_id);
    if (vg_cmd(VG_CMD_TRANSFER_TO_HOST_2D, 56u, 24u,
               VG_RESP_OK_NODATA) != 0)
        return -1;
    vg_hdr(req, VG_CMD_RESOURCE_FLUSH);
    put32(req, 24u, 0u);
    put32(req, 28u, 0u);
    put32(req, 32u, fb->width);
    put32(req, 36u, fb->height);
    put32(req, 40u, fb->res_id);
    return vg_cmd(VG_CMD_RESOURCE_FLUSH, 48u, 24u, VG_RESP_OK_NODATA);
}

static int vg_set_scanout(vg_fb_t *fb)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb || !fb->used) return -1;
    vg_hdr(req, VG_CMD_SET_SCANOUT);
    put32(req, 24u, 0u);
    put32(req, 28u, 0u);
    put32(req, 32u, fb->width);
    put32(req, 36u, fb->height);
    put32(req, 40u, 0u); /* scanout_id */
    put32(req, 44u, fb->res_id);
    if (vg_cmd(VG_CMD_SET_SCANOUT, 48u, 24u, VG_RESP_OK_NODATA) != 0)
        return -1;
    return vg_transfer_flush(fb, 0, 0, fb->width, fb->height);
}

static vg_fb_t *vg_alloc_fb(uint32_t w, uint32_t h, uint32_t fmt,
                            uint32_t *id_out)
{
    unsigned i;
    vg_fb_t *fb = 0;
    unsigned char *req = g_dma + VG_REQ_OFF;
    uint32_t pitch, size, res_id, phys;
    unsigned char *pixels;

    if (!g_queue_ready || w == 0u || h == 0u || w > 4096u || h > 2160u)
        return 0;
    for (i = 0; i < VG_FB_MAX; i++) {
        if (!g_fbs[i].used) {
            fb = &g_fbs[i];
            break;
        }
    }
    if (!fb) return 0;
    pitch = w * 4u;
    size = pitch * h;
    if (size < pitch || size > (64u * 1024u * 1024u))
        return 0;
    pixels = (unsigned char *)delta_drv_dma_alloc(size, &phys);
    if (!pixels) return 0;
    memset(pixels, 0, size);
    res_id = g_next_res_id++;
    if (res_id == 0u) res_id = g_next_res_id++;
    vg_hdr(req, VG_CMD_RESOURCE_CREATE_2D);
    put32(req, 24u, res_id);
    put32(req, 28u, VG_FMT_B8G8R8A8_UNORM);
    put32(req, 32u, w);
    put32(req, 36u, h);
    put32(req, 40u, 1u); /* flags */
    if (vg_cmd(VG_CMD_RESOURCE_CREATE_2D, 44u, 24u,
               VG_RESP_OK_NODATA) != 0) {
        delta_serial_print("VIRTIO-GPU: RESOURCE_CREATE_2D failed\n");
        return 0;
    }
    vg_hdr(req, VG_CMD_RESOURCE_ATTACH_BACKING);
    put32(req, 24u, res_id);
    put32(req, 28u, 1u); /* nr_entries */
    put64(req, 32u, (uint64_t)phys);
    put32(req, 40u, size);
    put32(req, 44u, 0u);
    if (vg_cmd(VG_CMD_RESOURCE_ATTACH_BACKING, 48u, 24u,
               VG_RESP_OK_NODATA) != 0) {
        delta_serial_print("VIRTIO-GPU: ATTACH_BACKING failed\n");
        return 0;
    }
    memset(fb, 0, sizeof(*fb));
    fb->used = 1;
    fb->id = (uint32_t)(fb - g_fbs) + 1u;
    fb->res_id = res_id;
    fb->width = w;
    fb->height = h;
    fb->pitch = pitch;
    fb->format = fmt;
    fb->size = size;
    fb->phys = phys;
    fb->pixels = pixels;
    if (id_out) *id_out = fb->id;
    return fb;
}

static int virtio_gpu_ops_modeset(uint32_t w, uint32_t h, uint32_t bpp)
{
    vg_fb_t *fb = 0;
    unsigned i;
    if (!g_ready || bpp != 32u) return -1;
    for (i = 0; i < VG_FB_MAX; i++) {
        if (g_fbs[i].used && g_fbs[i].width == w && g_fbs[i].height == h) {
            fb = &g_fbs[i];
            break;
        }
    }
    if (!fb) {
        uint32_t id = 0;
        fb = vg_alloc_fb(w, h, 0u, &id);
        if (!fb) return -1;
    }
    g_active_fb = fb;
    return vg_set_scanout(fb);
}

static int virtio_gpu_ops_flip(uint32_t id, uint32_t flags)
{
    vg_fb_t *fb;
    (void)flags;
    if (!g_ready) return -1;
    fb = vg_fb_by_id(id);
    if (!fb) return -1;
    g_active_fb = fb;
    return vg_set_scanout(fb);
}

static int virtio_gpu_ops_fb_create(uint32_t w, uint32_t h, uint32_t fmt,
                                    uint32_t flags, uint32_t *id_out)
{
    vg_fb_t *fb;
    uint32_t id = 0;
    (void)flags;
    if (!g_ready) return -1;
    fb = vg_alloc_fb(w, h, fmt, &id);
    if (!fb) return -1;
    if (id_out) *id_out = id;
    return 0;
}

static int virtio_gpu_ops_fb_destroy(uint32_t id)
{
    vg_fb_t *fb = vg_fb_by_id(id);
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb) return -1;
    if (g_queue_ready) {
        vg_hdr(req, VG_CMD_RESOURCE_UNREF);
        put32(req, 24u, fb->res_id);
        (void)vg_cmd(VG_CMD_RESOURCE_UNREF, 28u, 24u, VG_RESP_OK_NODATA);
    }
    if (g_active_fb == fb) g_active_fb = 0;
    fb->used = 0;
    return 0;
}

static int virtio_gpu_ops_event_poll(void *out)
{
    (void)out;
    return 0;
}

static int virtio_gpu_ops_fill(uint32_t x, uint32_t y, uint32_t w,
                               uint32_t h, uint32_t argb)
{
    vg_fb_t *fb = g_active_fb;
    uint32_t raw;
    if (!g_ready || !fb || !fb->pixels) return -1;
    if (x >= fb->width || y >= fb->height) return -1;
    if (w > fb->width - x || h > fb->height - y) return -1;
    raw = gpu_plane_pixel_pack(argb, fb->format);
    for (uint32_t yy = 0; yy < h; yy++) {
        uint32_t *row = (uint32_t *)(fb->pixels +
                           (uint64_t)(y + yy) * fb->pitch) + x;
        for (uint32_t xx = 0; xx < w; xx++) row[xx] = raw;
    }
    return vg_transfer_flush(fb, x, y, w, h);
}

static int virtio_gpu_ops_copy(uint32_t sx, uint32_t sy, uint32_t dx,
                               uint32_t dy, uint32_t w, uint32_t h)
{
    vg_fb_t *fb = g_active_fb;
    uint32_t *pixels;
    uint32_t stride;
    if (!g_ready || !fb || !fb->pixels) return -1;
    if (sx + w > fb->width || sy + h > fb->height ||
        dx + w > fb->width || dy + h > fb->height)
        return -1;
    pixels = (uint32_t *)fb->pixels;
    stride = fb->pitch / 4u;
    /* При перекрытии по вертикали копируем снизу вверх, если dst ниже src. */
    for (uint32_t i = 0; i < h; i++) {
        uint32_t ry = (dy > sy) ? (h - 1u - i) : i;
        uint32_t *s = pixels + (uint64_t)(sy + ry) * stride + sx;
        uint32_t *d = pixels + (uint64_t)(dy + ry) * stride + dx;
        if (dy == sy && dx > sx) {
            uint32_t n = w;
            while (n) { n--; d[n] = s[n]; }
        } else {
            for (uint32_t k = 0; k < w; k++) d[k] = s[k];
        }
    }
    return vg_transfer_flush(fb, dx, dy, w, h);
}

static int virtio_gpu_ops_blit_locked(uint32_t dx, uint32_t dy,
                                      const uint32_t *src, uint32_t w,
                                      uint32_t h)
{
    vg_fb_t *fb = g_active_fb;
    uint32_t *pixels;
    uint32_t stride;
    if (!g_ready || !fb || !fb->pixels || !src) return -1;
    if (dx + w > fb->width || dy + h > fb->height) return -1;
    pixels = (uint32_t *)fb->pixels;
    stride = fb->pitch / 4u;
    for (uint32_t yy = 0; yy < h; yy++) {
        uint32_t *d = pixels + (uint64_t)(dy + yy) * stride + dx;
        for (uint32_t xx = 0; xx < w; xx++)
            d[xx] = gpu_plane_pixel_pack(src[(uint64_t)yy * w + xx] |
                                         0xFF000000u, fb->format);
    }
    return vg_transfer_flush(fb, dx, dy, w, h);
}

static int virtio_gpu_ops_cursor_set(uint32_t x, uint32_t y, uint32_t w,
                                     uint32_t h, const uint32_t *argb)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!g_ready || !g_queue_ready) return -1;
    if (!argb || w == 0u || h == 0u || w > 64u || h > 64u)
        return -1;
    if (!g_cursor_res) {
        uint32_t phys = 0;
        g_cursor_pixels = (unsigned char *)delta_drv_dma_alloc(64u * 64u * 4u,
                                                               &phys);
        if (!g_cursor_pixels) return -1;
        g_cursor_phys = phys;
        g_cursor_res = g_next_res_id++;
        memset(g_cursor_pixels, 0, 64u * 64u * 4u);
        vg_hdr(req, VG_CMD_RESOURCE_CREATE_2D);
        put32(req, 24u, g_cursor_res);
        put32(req, 28u, VG_FMT_B8G8R8A8_UNORM);
        put32(req, 32u, 64u);
        put32(req, 36u, 64u);
        put32(req, 40u, 1u);
        if (vg_cmd(VG_CMD_RESOURCE_CREATE_2D, 44u, 24u,
                   VG_RESP_OK_NODATA) != 0)
            return -1;
        vg_hdr(req, VG_CMD_RESOURCE_ATTACH_BACKING);
        put32(req, 24u, g_cursor_res);
        put32(req, 28u, 1u);
        put64(req, 32u, (uint64_t)g_cursor_phys);
        put32(req, 40u, 64u * 64u * 4u);
        put32(req, 44u, 0u);
        if (vg_cmd(VG_CMD_RESOURCE_ATTACH_BACKING, 48u, 24u,
                   VG_RESP_OK_NODATA) != 0)
            return -1;
    }
    memset(g_cursor_pixels, 0, 64u * 64u * 4u);
    for (uint32_t yy = 0; yy < h; yy++)
        memcpy(g_cursor_pixels + yy * 64u * 4u,
               (const unsigned char *)argb + yy * w * 4u, w * 4u);
    vg_hdr(req, VG_CMD_TRANSFER_TO_HOST_2D);
    put32(req, 24u, 0u);
    put32(req, 28u, 0u);
    put32(req, 32u, 64u);
    put32(req, 36u, 64u);
    put64(req, 40u, 0u);
    put32(req, 48u, g_cursor_res);
    if (vg_cmd(VG_CMD_TRANSFER_TO_HOST_2D, 56u, 24u,
               VG_RESP_OK_NODATA) != 0)
        return -1;
    vg_hdr(req, VG_CMD_UPDATE_CURSOR);
    put32(req, 24u, x);
    put32(req, 28u, y);
    put32(req, 32u, 0u); /* hotspot x */
    put32(req, 36u, 0u); /* hotspot y */
    put32(req, 40u, g_cursor_res);
    return vg_cmd(VG_CMD_UPDATE_CURSOR, 48u, 24u, VG_RESP_OK_NODATA);
}

static int virtio_gpu_ops_vblank_wait(uint32_t timeout_ms)
{
    (void)timeout_ms;
    /* VirtIO GPU 2D не предоставляет отдельного vblank-события; пусть
     * композитор использует программный frame pacing. */
    return -1;
}

static const gpu_driver_ops_t g_virtio_gpu_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    virtio_gpu_ops_modeset,
    virtio_gpu_ops_flip,
    virtio_gpu_ops_fb_create,
    virtio_gpu_ops_fb_destroy,
    virtio_gpu_ops_event_poll,
    virtio_gpu_ops_fill,
    virtio_gpu_ops_copy,
    0,
    virtio_gpu_ops_blit_locked,
    virtio_gpu_ops_cursor_set,
    virtio_gpu_ops_vblank_wait
};

static gpu_driver_desc_t g_virtio_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "virtio-gpu", "0.2.0", "drm_kms",
    VIRTIO_GPU_VENDOR, VIRTIO_GPU_DEVICE,
    4096u, 2160u,
    0u, /* caps выставляются только после реальной инициализации очереди */
    &g_virtio_gpu_ops
};

static char *append_str(char *p, const char *s)
{
    while (*s) *p++ = *s++;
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
    while (n) *p++ = tmp[--n];
    return p;
}

static char *append_hex32(char *p, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    for (int shift = 28; shift >= 0; shift -= 4)
        *p++ = digits[(value >> shift) & 0xFu];
    return p;
}

static int virtio_gpu_init(unsigned arg)
{
    int pci;
    uint32_t bar0, bar1;
    unsigned char *req;
    char line[256];
    char *p;
    (void)arg;
    if (!gpu_driver_desc_valid(&g_virtio_gpu_desc) ||
        !gpu_driver_ops_valid(&g_virtio_gpu_ops))
        return 1;
    pci = delta_drv_pci_find(VIRTIO_GPU_VENDOR, VIRTIO_GPU_DEVICE);
    if (pci < 0) {
        delta_serial_print("VIRTIO-GPU: device not present\n");
        return 0;
    }
    g_io_base = 0;
    g_ready = 0;
    g_queue_ready = 0;
    g_active_fb = 0;
    memset(g_fbs, 0, sizeof(g_fbs));
    if (vg_init_queue((uint32_t)pci) != 0) {
        g_virtio_gpu_desc.caps = 0u;
        p = line;
        p = append_str(p, "VIRTIO-GPU fallback: no legacy queue, caps=0x");
        p = append_hex32(p, g_virtio_gpu_desc.caps);
        p = append_str(p, "\n");
        *p = '\0';
        delta_serial_print(line);
        return 0;
    }
    g_ready = 1;
    req = g_dma + VG_REQ_OFF;
    vg_hdr(req, VG_CMD_GET_DISPLAY_INFO);
    if (vg_cmd(VG_CMD_GET_DISPLAY_INFO, 24u, 408u,
               VG_RESP_OK_DISPLAY_INFO) == 0) {
        /* pmodes[0].rect начинается с offset 24: x,y,w,h. */
        uint32_t w = get32(g_dma + VG_RESP_OFF, 24u + 8u);
        uint32_t h = get32(g_dma + VG_RESP_OFF, 24u + 12u);
        if (w && h) {
            g_display_w = w;
            g_display_h = h;
            g_virtio_gpu_desc.max_width = w;
            g_virtio_gpu_desc.max_height = h;
        }
    }
    g_virtio_gpu_desc.caps = GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
                             GPU_DRIVER_CAP_VIRTIO | GPU_DRIVER_CAP_ACCEL2D |
                             GPU_DRIVER_CAP_CURSOR_PLANE |
                             GPU_DRIVER_CAP_HW_CURSOR;
    p = line;
    p = append_str(p, "VIRTIO-GPU ready queue=legacy qsize=");
    p = append_uint(p, g_queue_size);
    p = append_str(p, " display=");
    p = append_uint(p, g_display_w);
    p = append_str(p, "x");
    p = append_uint(p, g_display_h);
    p = append_str(p, " caps=0x");
    p = append_hex32(p, g_virtio_gpu_desc.caps);
    p = append_str(p, " bar0=0x");
    p = append_hex32(p, delta_drv_pci_read((unsigned)pci, 0x10u));
    p = append_str(p, " bar1=0x");
    p = append_hex32(p, delta_drv_pci_read((unsigned)pci, 0x14u));
    p = append_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    (void)bar0;
    (void)bar1;
    return 0;
}

DELTA_DRIVER_REGISTER("virtio-gpu", "0.2.0", "drm_kms",
                      virtio_gpu_init, 0);
