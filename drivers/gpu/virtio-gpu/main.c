/* virtio-gpu — задел драйвера Virtio GPU (этап 7, 7.1.2).
 *
 * Драйвер реализует общий контракт регистрации drm_kms: проверяет
 * наличие PCI-устройства 1AF4:1050 и сообщает capabilities. Полноценный
 * обмен через VirtIO queue/DRM/KMS будет добавлен отдельным этапом; до
 * этого задел безопасно пропускается на системах без Virtio GPU. */

#include "driver_entry.h"
#include "libdelta.h"
#include "boot/bootinfo.h"
#include "gpu/gpu_driver.h"

#define VIRTIO_GPU_VENDOR       0x1AF4u
#define VIRTIO_GPU_DEVICE       0x1050u

static int virtio_gpu_ops_modeset(uint32_t w, uint32_t h, uint32_t bpp)
{
    (void)w; (void)h; (void)bpp;
    return -1;
}
static int virtio_gpu_ops_flip(uint32_t id, uint32_t flags)
{
    (void)id; (void)flags;
    return -1;
}
static int virtio_gpu_ops_fb_create(uint32_t w, uint32_t h, uint32_t fmt,
                                    uint32_t flags, uint32_t *id_out)
{
    (void)w; (void)h; (void)fmt; (void)flags;
    if (id_out)
        *id_out = 0u;
    return -1;
}
static int virtio_gpu_ops_fb_destroy(uint32_t id) { (void)id; return -1; }
static int virtio_gpu_ops_event_poll(void *out) { (void)out; return 0; }

static const gpu_driver_ops_t g_virtio_gpu_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    virtio_gpu_ops_modeset,
    virtio_gpu_ops_flip,
    virtio_gpu_ops_fb_create,
    virtio_gpu_ops_fb_destroy,
    virtio_gpu_ops_event_poll
};

static const gpu_driver_desc_t g_virtio_gpu_desc = {
    GPU_DRIVER_ABI_VERSION, "virtio-gpu", "0.1.0", "drm_kms",
    VIRTIO_GPU_VENDOR, VIRTIO_GPU_DEVICE,
    1920u, 1200u,
    /* Задел без реальной VirtIO-реализации не объявляет caps (8.3.7). */
    0u,
    &g_virtio_gpu_ops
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

static int virtio_gpu_init(unsigned arg)
{
    int pci;
    uint32_t bar0, bar1;
    char line[192];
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
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10);
    bar1 = delta_drv_pci_read((unsigned)pci, 0x14);
    p = line;
    p = append_str(p, "VIRTIO-GPU ready abi=");
    p = append_uint(p, g_virtio_gpu_desc.abi_version);
    p = append_str(p, " caps=0x");
    p = append_hex32(p, g_virtio_gpu_desc.caps);
    p = append_str(p, " bar0=0x");
    p = append_hex32(p, bar0);
    p = append_str(p, " bar1=0x");
    p = append_hex32(p, bar1);
    p = append_str(p, " stub=1\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("virtio-gpu", "0.1.0", "drm_kms",
                      virtio_gpu_init, 0);
