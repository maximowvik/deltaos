/* virtio-gpu — драйвер VirtIO GPU (PCI 1AF4:1050), этап 9.5.3.
 *
 * Реализован 2D-бэкенд через legacy virtio-pci control queue:
 * RESOURCE_CREATE_2D/ATTACH_BACKING/TRANSFER_TO_HOST_2D/SET_SCANOUT/
 * RESOURCE_FLUSH, cursor plane (UPDATE_CURSOR). Если хост предлагает
 * VIRTIO_GPU_F_VIRGL, драйвер согласует 3D, запрашивает capset virgl,
 * создаёт контекст и разрешает raw virgl command stream через submit_3d
 * (GPU_DRIVER_CAP_ACCEL3D только после успешного создания контекста).
 * При отсутствии legacy I/O BAR, VIRGL или maste контекста драйвер
 * остаётся 2D-fallback и не притворяется ускорителем. */

#include "driver_entry.h"
#include "libdelta.h"
#include "boot/bootinfo.h"
#include "gpu/gpu_driver.h"
#include "gpu/gpu_plane.h"
#include "kernel/gpu3d_rpc.h"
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
#define VIO_FEATURES_OK         8u

/* Modern virtio-pci (VIRTIO_F_VERSION_1) capability layout. */
#define VG_PCI_CAP_VNDR         0x09u
#define VG_PCI_CAP_COMMON_CFG   1u
#define VG_PCI_CAP_NOTIFY_CFG   2u
#define VG_PCI_CAP_DEVICE_CFG   4u
#define VG_PCI_CAP_CFG_TYPE     3u
#define VG_PCI_CAP_BAR          4u
#define VG_PCI_CAP_OFFSET       8u
#define VG_PCI_CAP_LENGTH       12u
#define VG_PCI_CAP_NOTIFY_MULT  16u
#define VG_COMMON_DFSELECT      0u
#define VG_COMMON_DF            4u
#define VG_COMMON_GFSELECT      8u
#define VG_COMMON_GF            12u
#define VG_COMMON_NUMQ          18u
#define VG_COMMON_STATUS        20u
#define VG_COMMON_Q_SELECT      22u
#define VG_COMMON_Q_SIZE        24u
#define VG_COMMON_Q_ENABLE      28u
#define VG_COMMON_Q_NOFF        30u
#define VG_COMMON_Q_DESCLO      32u
#define VG_COMMON_Q_DESCHI      36u
#define VG_COMMON_Q_AVAILLO     40u
#define VG_COMMON_Q_AVAILHI     44u
#define VG_COMMON_Q_USEDLO      48u
#define VG_COMMON_Q_USEDHI      52u
#define VG_FEAT_VERSION_1_HI    0x00000001u

#define VG_CMD_GET_DISPLAY_INFO       0x0100u
#define VG_CMD_RESOURCE_CREATE_2D     0x0101u
#define VG_CMD_RESOURCE_UNREF         0x0102u
#define VG_CMD_SET_SCANOUT            0x0103u
#define VG_CMD_RESOURCE_FLUSH         0x0104u
#define VG_CMD_TRANSFER_TO_HOST_2D    0x0105u
#define VG_CMD_RESOURCE_ATTACH_BACKING 0x0106u
#define VG_CMD_GET_CAPSET_INFO        0x0108u
#define VG_CMD_GET_CAPSET             0x0109u
#define VG_CMD_RESOURCE_ASSIGN_UUID   0x010Bu
#define VG_CMD_RESOURCE_CREATE_BLOB   0x010Cu
#define VG_CMD_SET_SCANOUT_BLOB       0x010Du
#define VG_CMD_RESOURCE_MAP_BLOB      0x010Eu
#define VG_CMD_RESOURCE_UNMAP_BLOB    0x010Fu
#define VG_CMD_UPDATE_CURSOR          0x0300u
#define VG_CMD_CTX_CREATE             0x0200u
#define VG_CMD_CTX_DESTROY            0x0201u
#define VG_CMD_CTX_ATTACH_RESOURCE    0x0202u
#define VG_CMD_CTX_DETACH_RESOURCE    0x0203u
#define VG_CMD_RESOURCE_CREATE_3D     0x0204u
#define VG_CMD_TRANSFER_TO_HOST_3D    0x0205u
#define VG_CMD_TRANSFER_FROM_HOST_3D  0x0206u
#define VG_CMD_SUBMIT_3D              0x0207u
#define VG_RESP_OK_NODATA             0x1100u
#define VG_RESP_OK_DISPLAY_INFO       0x1101u
#define VG_RESP_OK_CAPSET_INFO        0x1102u
#define VG_RESP_OK_CAPSET             0x1103u
#define VG_RESP_OK_RESOURCE_UUID      0x1105u
#define VG_RESP_OK_MAP_INFO           0x1106u
#define VG_FMT_B8G8R8A8_UNORM         1u
/* virtio-gpu feature bits (virtio_gpu.h): VIRGL=0, UUID=1, BLOB=2,
 * CONTEXT_INIT=3, VENUS=4. */
#define VG_FEAT_VIRGL                 0x0001u
#define VG_FEAT_RESOURCE_UUID         0x0002u
#define VG_FEAT_RESOURCE_BLOB         0x0004u
#define VG_FEAT_CONTEXT_INIT          0x0008u
#define VG_FEAT_VENUS                 0x0010u
#define VG_CAPSET_VIRGL               1u
#define VG_CAPSET_VIRGL2              2u
#define VG_CAPSET_VENUS               4u
#define VG_CTX_DEFAULT                1u
#define VG_CTX_VENUS                  2u
#define VG_FLAG_FENCE                 0x0001u

#define VG_FB_MAX 32
#define VG_SHM_MAX_PAGES 2048u
#define VG_SHM_MAX_BYTES (VG_SHM_MAX_PAGES * 4096u)
#define VG_VKR1_MAGIC 0x564B5231u
#define VG_REQ_OFF 0u
#define VG_REQ_MAX 65536u
#define VG_RESP_OFF VG_REQ_MAX
#define VG_RESP_MAX 1024u
#define VG_DMA_SIZE 131072u
#define VG_3D_HEADER_SIZE 32u
#define VG_3D_STREAM_MAX (VG_REQ_MAX - VG_3D_HEADER_SIZE)
#define VG_VENUS_STREAM_MAX VG_3D_STREAM_MAX
#define VG_SYNCOBJ_MAX 16

typedef struct vg_fb {
    int used;
    int is_3d;
    int is_blob;
    int mapped;
    uint32_t id;
    uint32_t res_id;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t format;
    uint32_t size;
    uint32_t phys;
    unsigned char *pixels;
    uint32_t ctx_id;
    uint32_t blob_mem;
    uint32_t blob_flags;
    uint32_t map_offset;
    uint8_t uuid[16];
    int has_uuid;
    /* L2.5: ресурс с zero-copy backing из shm клиента. */
    int is_shm;
    uint32_t shm_id;
    uint8_t *shm_virt;
    uint32_t shm_size;
} vg_fb_t;

typedef struct vg_syncobj {
    int used;
    uint32_t id;
    uint32_t value;
    uint32_t signaled;
} vg_syncobj_t;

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
static int g_modern;
static volatile uint8_t *g_common_cfg;
static volatile uint8_t *g_notify_cfg;
static uint32_t g_notify_off_multiplier;
static uint32_t g_queue_notify_off;
static uint32_t g_host_features;
static uint32_t g_guest_features;
static int g_virgl;
static int g_virgl_ctx_ready;
static uint32_t g_virgl_capset_id;
static uint32_t g_virgl_capset_version;
static uint32_t g_virgl_capset_size;
static int g_venus_ctx_ready;
static uint32_t g_venus_capset_id;
static uint32_t g_venus_capset_version;
static uint32_t g_venus_capset_size;
static uint32_t g_venus_feature;
static uint8_t g_venus_accum[VG_VENUS_STREAM_MAX];
static uint32_t g_venus_accum_len;
static uint32_t g_venus_accum_total;
static uint32_t g_venus_accum_flags;
static uint32_t g_venus_accum_fence;
static uint32_t g_venus_next_fence = 1u;
static uint32_t g_venus_submits;
static vg_syncobj_t g_syncobjs[VG_SYNCOBJ_MAX];
static uint32_t g_shm_phys[VG_SHM_MAX_PAGES];
static uint32_t g_last_fence;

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

    if (!g_queue_ready || req_len == 0u || req_len > VG_REQ_MAX ||
        resp_len < 24u || resp_len > VG_RESP_MAX ||
        VG_RESP_OFF + resp_len > VG_DMA_SIZE)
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
    if (g_modern && g_notify_cfg) {
        /* Modern notify: запись 16-битного queue_index по адресу
         * notify_base + queue_notify_off * multiplier. */
        uint32_t mult = g_notify_off_multiplier ?
                        g_notify_off_multiplier : 1u;
        volatile uint16_t *notify = (volatile uint16_t *)
            (g_notify_cfg + (uint64_t)g_queue_notify_off * (uint64_t)mult);
        *notify = 0u;
        vg_barrier();
    } else if (g_io_base) {
        (void)delta_drv_io_write(g_io_base + VIO_REG_QUEUE_NOTIFY, 2u, 0u);
    }
    return vg_wait_used(1000u);
}

static int vg_cmd_ctx(uint32_t type, uint32_t ctx_id, unsigned req_len,
                      unsigned resp_len, uint32_t expect_resp)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    unsigned char *resp = g_dma + VG_RESP_OFF;
    uint32_t got;
    vg_hdr(req, type);
    if (ctx_id)
        put32(req, 16u, ctx_id);
    memset(resp, 0, VG_RESP_MAX);
    if (vg_submit(req_len, resp_len) != 0)
        return -1;
    got = get32(resp, 0u);
    if (got != expect_resp)
        return -1;
    return 0;
}

static int vg_cmd(uint32_t type, unsigned req_len, unsigned resp_len,
                  uint32_t expect_resp)
{
    return vg_cmd_ctx(type, 0u, req_len, resp_len, expect_resp);
}

/* L2.1/L2.2: запрос capset у хоста. Нас интересуют VIRGL/VIRGL2 и VENUS;
 * для virgl выбираем VIRGL2, если доступны оба варианта. */
static int vg_query_capset(void)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    unsigned index;

    for (index = 0u; index < 16u; index++) {
        uint32_t id, version, size;
        memset(req, 0, 32u);
        put32(req, 24u, index); /* capset_index */
        if (vg_cmd(VG_CMD_GET_CAPSET_INFO, 32u, 40u,
                   VG_RESP_OK_CAPSET_INFO) != 0)
            break;
        id = get32(g_dma + VG_RESP_OFF, 24u);
        version = get32(g_dma + VG_RESP_OFF, 28u);
        size = get32(g_dma + VG_RESP_OFF, 32u);
        if (id == VG_CAPSET_VENUS) {
            g_venus_capset_id = id;
            g_venus_capset_version = version;
            g_venus_capset_size = size;
            continue;
        }
        if (id != VG_CAPSET_VIRGL && id != VG_CAPSET_VIRGL2)
            continue;
        if (g_virgl_capset_id == VG_CAPSET_VIRGL2 &&
            id == VG_CAPSET_VIRGL)
            continue;
        g_virgl_capset_id = id;
        g_virgl_capset_version = version;
        g_virgl_capset_size = size;
    }
    return (g_virgl_capset_id || g_venus_capset_id) ? 0 : -1;
}

/* L2.1/L2.2: создать 3D-контекст с capset_id. Для virgl на legacy-хост
 * допускаем context_init=0; venus требует CONTEXT_INIT с id capset. */
static int vg_create_context(uint32_t ctx_id, uint32_t capset_id,
                             int allow_legacy)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    const char name[] = "deltaos";
    const uint32_t nlen = (uint32_t)(sizeof(name) - 1u);
    uint32_t context_init = 0u;
    unsigned attempt;

    if (!g_queue_ready || !g_virgl || !capset_id || !ctx_id)
        return -1;
    if (g_guest_features & (VG_FEAT_CONTEXT_INIT | VG_FEAT_VENUS))
        context_init = capset_id & 0xFFu;
    else if (!allow_legacy)
        return -1;

    for (attempt = 0u; attempt < 2u; attempt++) {
        uint32_t init = attempt == 0u ? context_init : 0u;
        if (attempt == 1u && context_init == 0u)
            break;
        memset(req, 0, 96u);
        put32(req, 24u, nlen);
        put32(req, 28u, init);
        memcpy(req + 32u, name, nlen);
        if (vg_cmd_ctx(VG_CMD_CTX_CREATE, ctx_id, 96u, 24u,
                       VG_RESP_OK_NODATA) == 0)
            return 0;
    }
    return -1;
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

static uint8_t vg_pci_r8(uint32_t pci, uint32_t off)
{
    uint32_t v = delta_drv_pci_read(pci, off & ~3u);
    return (uint8_t)(v >> ((off & 3u) * 8u));
}

static uint32_t vg_pci_r32u(uint32_t pci, uint32_t off)
{
    return (uint32_t)vg_pci_r8(pci, off) |
           ((uint32_t)vg_pci_r8(pci, off + 1u) << 8) |
           ((uint32_t)vg_pci_r8(pci, off + 2u) << 16) |
           ((uint32_t)vg_pci_r8(pci, off + 3u) << 24);
}

static uint64_t vg_pci_bar_addr(uint32_t pci, uint8_t bar)
{
    uint32_t lo;
    if (bar >= 6u)
        return 0u;
    lo = delta_drv_pci_read(pci, 0x10u + (uint32_t)bar * 4u);
    if (lo & 1u)
        return 0u;
    if ((lo & 0x6u) == 0x4u && bar < 5u) {
        uint32_t hi = delta_drv_pci_read(pci, 0x14u + (uint32_t)bar * 4u);
        return ((uint64_t)hi << 32) | (uint64_t)(lo & ~0xFu);
    }
    return (uint64_t)(lo & ~0xFu);
}

static void *vg_map_bar_cap(uint32_t pci, uint8_t bar, uint32_t off,
                            uint32_t len)
{
    uint64_t bar_phys = vg_pci_bar_addr(pci, bar);
    uint64_t phys, page;
    uint32_t page_off, map_len;
    unsigned char *p;
    if (!bar_phys || !len)
        return 0;
    phys = bar_phys + (uint64_t)off;
    page_off = (uint32_t)(phys & 0xFFFu);
    page = phys & ~0xFFFu;
    map_len = (page_off + len + 0xFFFu) & ~0xFFFu;
    p = (unsigned char *)delta_drv_mmio_map(page, map_len);
    if (!p)
        return 0;
    return (void *)(p + page_off);
}

static uint8_t vg_cfg_r8(uint32_t off)
{
    return *(volatile uint8_t *)(g_common_cfg + off);
}

static uint16_t vg_cfg_r16(uint32_t off)
{
    return *(volatile uint16_t *)(g_common_cfg + off);
}

static uint32_t vg_cfg_r32(uint32_t off)
{
    return *(volatile uint32_t *)(g_common_cfg + off);
}

static void vg_cfg_w8(uint32_t off, uint8_t v)
{
    *(volatile uint8_t *)(g_common_cfg + off) = v;
    vg_barrier();
}

static void vg_cfg_w16(uint32_t off, uint16_t v)
{
    *(volatile uint16_t *)(g_common_cfg + off) = v;
    vg_barrier();
}

static void vg_cfg_w32(uint32_t off, uint32_t v)
{
    *(volatile uint32_t *)(g_common_cfg + off) = v;
    vg_barrier();
}

static uint16_t vg_pick_qsize(uint16_t max)
{
    uint16_t limit = max < 256u ? max : 256u;
    uint16_t q = 1u;
    while ((uint32_t)q * 2u <= limit)
        q = (uint16_t)(q * 2u);
    return q >= 2u ? q : 0u;
}

/* L2.2: согласование фич 3D/Venus. RESOURCE_BLOB и RESOURCE_UUID нужны
 * venus-контексту для blob-ресурсов с UUID; VENUS (bit 4) разрешает
 * context_init = capset_id в CTX_CREATE. */
static uint32_t vg_negotiate_features(uint32_t host)
{
    uint32_t guest = 0u;
    g_host_features = host;
    g_venus_feature = (host & VG_FEAT_VENUS) ? 1u : 0u;
    g_virgl = 0;
    if (!(host & VG_FEAT_VIRGL))
        return 0u;
    guest |= VG_FEAT_VIRGL;
    g_virgl = 1;
    if (host & VG_FEAT_RESOURCE_UUID)
        guest |= VG_FEAT_RESOURCE_UUID;
    if (host & VG_FEAT_RESOURCE_BLOB)
        guest |= VG_FEAT_RESOURCE_BLOB;
    if (host & VG_FEAT_CONTEXT_INIT)
        guest |= VG_FEAT_CONTEXT_INIT;
    if (host & VG_FEAT_VENUS)
        guest |= VG_FEAT_VENUS;
    delta_serial_print("VIRTIO-GPU: VIRGL offered, negotiating 3D\n");
    return guest;
}

/* L2.1: modern virtio-pci (VIRTIO_F_VERSION_1). QEMU 11.2 отдаёт
 * virtio-gpu-pci только как modern-устройство без legacy I/O BAR, поэтому
 * именно этот путь нужен для реального запуска с virtio-gpu/virgl. */
static int vg_init_modern(uint32_t pci)
{
    uint32_t cmd;
    uint32_t cap_ptr;
    uint32_t common_bar = 0u, common_off = 0u, common_len = 0u;
    uint32_t notify_bar = 0u, notify_off = 0u, notify_len = 0u;
    uint32_t notify_mult = 0u;
    int have_common = 0, have_notify = 0;
    unsigned guard;
    uint32_t host_lo, host_hi, guest;
    uint8_t status;
    uint16_t qmax, qsize;
    uint32_t need;

    cmd = delta_drv_pci_read(pci, 0x04u);
    if ((cmd & (1u << 20)) == 0u) /* capabilities list present */
        return -1;
    cap_ptr = delta_drv_pci_read(pci, 0x34u) & 0xFFu;
    for (guard = 0u; cap_ptr && guard < 48u; guard++) {
        uint8_t cap_id = vg_pci_r8(pci, cap_ptr);
        uint8_t cap_next = vg_pci_r8(pci, cap_ptr + 1u);
        uint8_t cap_len = vg_pci_r8(pci, cap_ptr + 2u);
        if (cap_id == VG_PCI_CAP_VNDR && cap_len >= 16u) {
            uint8_t cfg_type = vg_pci_r8(pci, cap_ptr + VG_PCI_CAP_CFG_TYPE);
            uint8_t bar = vg_pci_r8(pci, cap_ptr + VG_PCI_CAP_BAR);
            uint32_t off = vg_pci_r32u(pci, cap_ptr + VG_PCI_CAP_OFFSET);
            uint32_t len = vg_pci_r32u(pci, cap_ptr + VG_PCI_CAP_LENGTH);
            if (cfg_type == VG_PCI_CAP_COMMON_CFG) {
                common_bar = bar;
                common_off = off;
                common_len = len;
                have_common = 1;
            } else if (cfg_type == VG_PCI_CAP_NOTIFY_CFG && cap_len >= 20u) {
                notify_bar = bar;
                notify_off = off;
                notify_len = len;
                notify_mult = vg_pci_r32u(pci, cap_ptr + VG_PCI_CAP_NOTIFY_MULT);
                have_notify = 1;
            }
        }
        if (!cap_next || cap_next == cap_ptr)
            break;
        cap_ptr = cap_next;
    }
    if (!have_common || !have_notify)
        return -1;

    (void)delta_drv_pci_write(pci, 0x04u, cmd | 0x0007u);
    g_common_cfg = (volatile uint8_t *)vg_map_bar_cap(pci, (uint8_t)common_bar,
                                                      common_off, common_len);
    g_notify_cfg = (volatile uint8_t *)vg_map_bar_cap(pci, (uint8_t)notify_bar,
                                                      notify_off, notify_len);
    if (!g_common_cfg || !g_notify_cfg) {
        g_common_cfg = 0;
        g_notify_cfg = 0;
        return -1;
    }
    g_notify_off_multiplier = notify_mult;
    g_modern = 1;
    vg_cfg_w8(VG_COMMON_STATUS, 0u);
    vg_cfg_w8(VG_COMMON_STATUS, VIO_STATUS_ACK);
    vg_cfg_w8(VG_COMMON_STATUS, VIO_STATUS_ACK | VIO_STATUS_DRIVER);

    vg_cfg_w32(VG_COMMON_DFSELECT, 0u);
    host_lo = vg_cfg_r32(VG_COMMON_DF);
    vg_cfg_w32(VG_COMMON_DFSELECT, 1u);
    host_hi = vg_cfg_r32(VG_COMMON_DF);
    if (!(host_hi & VG_FEAT_VERSION_1_HI))
        return -1;

    guest = vg_negotiate_features(host_lo);
    g_guest_features = guest;
    vg_cfg_w32(VG_COMMON_GFSELECT, 0u);
    vg_cfg_w32(VG_COMMON_GF, guest);
    vg_cfg_w32(VG_COMMON_GFSELECT, 1u);
    vg_cfg_w32(VG_COMMON_GF, VG_FEAT_VERSION_1_HI);
    vg_cfg_w8(VG_COMMON_STATUS,
              VIO_STATUS_ACK | VIO_STATUS_DRIVER | VIO_FEATURES_OK);
    status = vg_cfg_r8(VG_COMMON_STATUS);
    if ((status & VIO_FEATURES_OK) == 0u)
        return -1;

    vg_cfg_w16(VG_COMMON_Q_SELECT, 0u);
    qmax = vg_cfg_r16(VG_COMMON_Q_SIZE);
    qsize = vg_pick_qsize(qmax);
    if (!qsize) {
        vg_log("VIRTIO-GPU: invalid modern queue size ", qmax, "\n");
        return -1;
    }
    g_queue = (unsigned char *)delta_drv_dma_alloc(32768u, &g_queue_phys);
    if (!g_queue || (g_queue_phys & 0xFFFu) != 0u) {
        delta_serial_print("VIRTIO-GPU: queue DMA failed\n");
        return -1;
    }
    g_queue_size = qsize;
    g_desc_off = 0u;
    g_avail_off = (uint32_t)qsize * 16u;
    need = g_avail_off + 4u + (uint32_t)qsize * 2u;
    g_used_off = (need + 4095u) & ~0xFFFu;
    if (g_used_off + 6u + (uint32_t)qsize * 8u > 32768u) {
        delta_serial_print("VIRTIO-GPU: queue layout overflow\n");
        return -1;
    }
    memset(g_queue, 0, 32768u);
    vg_cfg_w16(VG_COMMON_Q_SIZE, qsize);
    vg_cfg_w32(VG_COMMON_Q_DESCLO, g_queue_phys + g_desc_off);
    vg_cfg_w32(VG_COMMON_Q_DESCHI, 0u);
    vg_cfg_w32(VG_COMMON_Q_AVAILLO, g_queue_phys + g_avail_off);
    vg_cfg_w32(VG_COMMON_Q_AVAILHI, 0u);
    vg_cfg_w32(VG_COMMON_Q_USEDLO, g_queue_phys + g_used_off);
    vg_cfg_w32(VG_COMMON_Q_USEDHI, 0u);
    g_queue_notify_off = vg_cfg_r16(VG_COMMON_Q_NOFF);
    vg_cfg_w16(VG_COMMON_Q_ENABLE, 1u);
    vg_cfg_w8(VG_COMMON_STATUS,
              VIO_STATUS_ACK | VIO_STATUS_DRIVER | VIO_FEATURES_OK |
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
    /* L2.1: база — 2D; VIRGL согласуем только если хост его предлагает. */
    {
        uint32_t features = (uint32_t)delta_drv_io_read(
            g_io_base + VIO_REG_FEATURES, 4u);
        uint32_t guest = vg_negotiate_features(features);
        g_guest_features = guest;
        (void)delta_drv_io_write(g_io_base + VIO_REG_GUEST_FEATURES, 4u,
                                 guest);
    }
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

static int vg_flush_resource(vg_fb_t *fb)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb || !fb->used) return -1;
    vg_hdr(req, VG_CMD_RESOURCE_FLUSH);
    put32(req, 24u, 0u);
    put32(req, 28u, 0u);
    put32(req, 32u, fb->width);
    put32(req, 36u, fb->height);
    put32(req, 40u, fb->res_id);
    put32(req, 44u, 0u);
    return vg_cmd(VG_CMD_RESOURCE_FLUSH, 48u, 24u, VG_RESP_OK_NODATA);
}

static int vg_transfer_3d(vg_fb_t *fb, int to_host)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    uint32_t cmd;
    if (!fb || !fb->used || !fb->is_3d) return -1;
    memset(req, 0, 72u);
    cmd = to_host ? VG_CMD_TRANSFER_TO_HOST_3D :
                    VG_CMD_TRANSFER_FROM_HOST_3D;
    vg_hdr(req, cmd);
    put32(req, 24u, 0u); /* box.x */
    put32(req, 28u, 0u); /* box.y */
    put32(req, 32u, 0u); /* box.z */
    put32(req, 36u, fb->width);
    put32(req, 40u, fb->height);
    put32(req, 44u, 1u);
    put64(req, 48u, 0u);
    put32(req, 56u, fb->res_id);
    put32(req, 60u, 0u); /* level */
    put32(req, 64u, fb->pitch);
    put32(req, 68u, 0u); /* layer_stride */
    return vg_cmd_ctx(cmd, fb->ctx_id ? fb->ctx_id : VG_CTX_DEFAULT,
                      72u, 24u, VG_RESP_OK_NODATA);
}

static int vg_set_scanout_blob(vg_fb_t *fb)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb || !fb->used || !fb->res_id) return -1;
    memset(req, 0, 96u);
    vg_hdr(req, VG_CMD_SET_SCANOUT_BLOB);
    put32(req, 24u, 0u);
    put32(req, 28u, 0u);
    put32(req, 32u, fb->width);
    put32(req, 36u, fb->height);
    put32(req, 40u, 0u); /* scanout_id */
    put32(req, 44u, fb->res_id);
    put32(req, 48u, fb->width);
    put32(req, 52u, fb->height);
    put32(req, 56u, VG_FMT_B8G8R8A8_UNORM);
    put32(req, 60u, 0u);
    put32(req, 64u, fb->pitch);
    put32(req, 68u, 0u);
    put32(req, 72u, 0u);
    put32(req, 76u, 0u);
    if (vg_cmd(VG_CMD_SET_SCANOUT_BLOB, 96u, 24u, VG_RESP_OK_NODATA) != 0)
        return -1;
    return vg_flush_resource(fb);
}

static int vg_set_scanout(vg_fb_t *fb)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb || !fb->used) return -1;
    if (fb->is_blob)
        return vg_set_scanout_blob(fb);
    vg_hdr(req, VG_CMD_SET_SCANOUT);
    put32(req, 24u, 0u);
    put32(req, 28u, 0u);
    put32(req, 32u, fb->width);
    put32(req, 36u, fb->height);
    put32(req, 40u, 0u); /* scanout_id */
    put32(req, 44u, fb->res_id);
    if (vg_cmd(VG_CMD_SET_SCANOUT, 48u, 24u, VG_RESP_OK_NODATA) != 0)
        return -1;
    if (fb->is_3d)
        return vg_flush_resource(fb);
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

static vg_fb_t *vg_alloc_fb3d(uint32_t w, uint32_t h, uint32_t fmt,
                              uint32_t bind, uint32_t *id_out,
                              uint32_t *res_out)
{
    unsigned i;
    vg_fb_t *fb = 0;
    unsigned char *req = g_dma + VG_REQ_OFF;
    uint32_t pitch, size, res_id, phys;
    unsigned char *pixels;

    if (!g_queue_ready || !(g_virgl_ctx_ready || g_venus_ctx_ready) ||
        w == 0u || h == 0u || w > 4096u || h > 2160u)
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
    memset(req, 0, 68u);
    vg_hdr(req, VG_CMD_RESOURCE_CREATE_3D);
    put32(req, 24u, res_id);
    put32(req, 28u, 2u); /* PIPE_TEXTURE_2D */
    put32(req, 32u, fmt ? fmt : VG_FMT_B8G8R8A8_UNORM);
    put32(req, 36u, bind ? bind :
          (2u | (1u << 18))); /* render target | scanout */
    put32(req, 40u, w);
    put32(req, 44u, h);
    put32(req, 48u, 1u); /* depth */
    put32(req, 52u, 1u); /* array_size */
    put32(req, 56u, 0u); /* last_level */
    put32(req, 60u, 0u); /* nr_samples */
    put32(req, 64u, 1u); /* Y_0_TOP */
    if (vg_cmd(VG_CMD_RESOURCE_CREATE_3D, 68u, 24u,
               VG_RESP_OK_NODATA) != 0) {
        delta_serial_print("VIRTIO-GPU: RESOURCE_CREATE_3D failed\n");
        return 0;
    }
    vg_hdr(req, VG_CMD_RESOURCE_ATTACH_BACKING);
    put32(req, 24u, res_id);
    put32(req, 28u, 1u);
    put64(req, 32u, (uint64_t)phys);
    put32(req, 40u, size);
    put32(req, 44u, 0u);
    if (vg_cmd(VG_CMD_RESOURCE_ATTACH_BACKING, 48u, 24u,
               VG_RESP_OK_NODATA) != 0) {
        delta_serial_print("VIRTIO-GPU: 3D ATTACH_BACKING failed\n");
        return 0;
    }
    {
        uint32_t ctx_id = g_virgl_ctx_ready ? VG_CTX_DEFAULT : VG_CTX_VENUS;
        memset(req, 0, 32u);
        vg_hdr(req, VG_CMD_CTX_ATTACH_RESOURCE);
        put32(req, 24u, res_id);
        put32(req, 28u, 0u);
        if (vg_cmd_ctx(VG_CMD_CTX_ATTACH_RESOURCE, ctx_id,
                       32u, 24u, VG_RESP_OK_NODATA) != 0) {
            delta_serial_print("VIRTIO-GPU: CTX_ATTACH_RESOURCE failed\n");
            return 0;
        }
        memset(fb, 0, sizeof(*fb));
        fb->ctx_id = ctx_id;
    }
    fb->used = 1;
    fb->is_3d = 1;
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
    if (res_out) *res_out = res_id;
    return fb;
}

static int vg_ctx_attach_res(uint32_t res_id, uint32_t ctx_id)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!g_queue_ready || !res_id) return -1;
    memset(req, 0, 32u);
    vg_hdr(req, VG_CMD_CTX_ATTACH_RESOURCE);
    put32(req, 24u, res_id);
    put32(req, 28u, 0u);
    return vg_cmd_ctx(VG_CMD_CTX_ATTACH_RESOURCE, ctx_id, 32u, 24u,
                      VG_RESP_OK_NODATA);
}

static int vg_ctx_detach_res(uint32_t res_id, uint32_t ctx_id)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!g_queue_ready || !res_id) return -1;
    memset(req, 0, 32u);
    vg_hdr(req, VG_CMD_CTX_DETACH_RESOURCE);
    put32(req, 24u, res_id);
    put32(req, 28u, 0u);
    return vg_cmd_ctx(VG_CMD_CTX_DETACH_RESOURCE, ctx_id, 32u, 24u,
                      VG_RESP_OK_NODATA);
}

/* L2.5: zero-copy shm backing. Клиент создаёт shm-сегмент и отдаёт его
 * драйверу; драйвер привязывает физические страницы к ресурсу virtio-gpu
 * (ATTACH_BACKING с массивом записей), поэтому пиксели/команды передаются
 * без IPC-чанков. */
static int vg_shm_query(uint32_t shm_id, uint32_t *size_out,
                        uint32_t *pages_out)
{
    uint32_t size = 0u, pages = 0u;
    if (!shm_id || delta_drv_shm_phys((int)shm_id, &size, &pages, 0, 0u) <= 0)
        return -1;
    if (size_out) *size_out = size;
    if (pages_out) *pages_out = pages;
    return 0;
}

static int vg_shm_phys_list(uint32_t shm_id, uint32_t *pages_out)
{
    uint32_t size = 0u, pages = 0u;
    int n = delta_drv_shm_phys((int)shm_id, &size, &pages, g_shm_phys,
                               VG_SHM_MAX_PAGES);
    if (n <= 0 || (uint32_t)n != pages || pages == 0u ||
        pages > VG_SHM_MAX_PAGES)
        return -1;
    if (pages_out) *pages_out = pages;
    return 0;
}

static int vg_attach_pages(uint32_t res_id, const uint32_t *phys,
                           uint32_t page_start, uint32_t npages,
                           uint32_t byte_len)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    uint32_t req_len = 32u + npages * 16u;
    uint32_t i;
    if (!g_queue_ready || !res_id || !phys || npages == 0u ||
        req_len > VG_REQ_MAX)
        return -1;
    memset(req, 0, req_len);
    vg_hdr(req, VG_CMD_RESOURCE_ATTACH_BACKING);
    put32(req, 24u, res_id);
    put32(req, 28u, npages);
    for (i = 0u; i < npages; i++) {
        uint32_t left = byte_len - i * 4096u;
        uint32_t len = left > 4096u ? 4096u : left;
        put64(req, 32u + i * 16u, (uint64_t)phys[page_start + i]);
        put32(req, 32u + i * 16u + 8u, len);
        put32(req, 32u + i * 16u + 12u, 0u);
    }
    return vg_cmd(VG_CMD_RESOURCE_ATTACH_BACKING, req_len, 24u,
                  VG_RESP_OK_NODATA);
}

static int vg_assign_uuid(vg_fb_t *fb, uint8_t *out)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb || !fb->res_id) return -1;
    if (!(g_guest_features & VG_FEAT_RESOURCE_UUID)) {
        if (out) memcpy(out, fb->uuid, 16u);
        return 0;
    }
    vg_hdr(req, VG_CMD_RESOURCE_ASSIGN_UUID);
    put32(req, 24u, fb->res_id);
    put32(req, 28u, 0u);
    if (vg_cmd(VG_CMD_RESOURCE_ASSIGN_UUID, 32u, 40u,
               VG_RESP_OK_RESOURCE_UUID) != 0)
        return -1;
    memcpy(fb->uuid, g_dma + VG_RESP_OFF + 24u, 16u);
    fb->has_uuid = 1;
    if (out) memcpy(out, fb->uuid, 16u);
    return 0;
}

static int vg_map_blob(vg_fb_t *fb, uint32_t offset)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb || !fb->res_id || !(g_guest_features & VG_FEAT_RESOURCE_BLOB))
        return -1;
    vg_hdr(req, VG_CMD_RESOURCE_MAP_BLOB);
    put32(req, 24u, fb->res_id);
    put32(req, 28u, 0u);
    put64(req, 32u, (uint64_t)offset);
    if (vg_cmd(VG_CMD_RESOURCE_MAP_BLOB, 40u, 32u,
               VG_RESP_OK_MAP_INFO) != 0)
        return -1;
    fb->mapped = 1;
    fb->map_offset = offset;
    return 0;
}

static int vg_unmap_blob(vg_fb_t *fb)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    if (!fb || !fb->res_id) return -1;
    vg_hdr(req, VG_CMD_RESOURCE_UNMAP_BLOB);
    put32(req, 24u, fb->res_id);
    put32(req, 28u, 0u);
    if (vg_cmd(VG_CMD_RESOURCE_UNMAP_BLOB, 32u, 24u,
               VG_RESP_OK_NODATA) != 0)
        return -1;
    fb->mapped = 0;
    return 0;
}

static vg_fb_t *vg_alloc_blob(uint32_t size, uint32_t blob_mem,
                              uint32_t blob_flags, uint32_t *id_out,
                              uint32_t shm_id)
{
    unsigned i;
    vg_fb_t *fb = 0;
    unsigned char *req = g_dma + VG_REQ_OFF;
    unsigned char *pixels = 0;
    uint32_t res_id, phys = 0u, req_len;
    int guest_backed;
    int use_shm = shm_id != 0u;
    uint32_t shm_size = 0u, shm_pages = 0u, npages = 0u;
    uint8_t *shm_virt = 0;

    if (!g_queue_ready || !g_venus_ctx_ready || size == 0u ||
        size > (64u * 1024u * 1024u))
        return 0;
    for (i = 0; i < VG_FB_MAX; i++) {
        if (!g_fbs[i].used) { fb = &g_fbs[i]; break; }
    }
    if (!fb) return 0;
    if (blob_mem == 0u) blob_mem = GPU3D_BLOB_MEM_GUEST;
    guest_backed = (blob_mem != GPU3D_BLOB_MEM_HOST3D);
    if (use_shm) {
        if (!guest_backed)
            return 0;
        if (vg_shm_query(shm_id, &shm_size, &shm_pages) != 0 ||
            size > shm_size)
            return 0;
        if (vg_shm_phys_list(shm_id, &shm_pages) != 0)
            return 0;
        npages = (size + 4095u) >> 12;
        if (npages == 0u || npages > shm_pages ||
            npages > VG_SHM_MAX_PAGES)
            return 0;
        shm_virt = (uint8_t *)delta_shm_attach((int)shm_id);
        if (!shm_virt)
            return 0;
        pixels = shm_virt;
    } else if (guest_backed) {
        pixels = (unsigned char *)delta_drv_dma_alloc(size, &phys);
        if (!pixels) return 0;
        memset(pixels, 0, size);
    }
    res_id = g_next_res_id++;
    if (res_id == 0u) res_id = g_next_res_id++;
    memset(req, 0, 56u);
    vg_hdr(req, VG_CMD_RESOURCE_CREATE_BLOB);
    put32(req, 24u, res_id);
    put32(req, 28u, blob_mem);
    put32(req, 32u, blob_flags);
    put64(req, 40u, 0u);
    put64(req, 48u, (uint64_t)size);
    if (guest_backed) {
        if (use_shm) {
            put32(req, 36u, npages);
            req_len = 56u + npages * 16u;
            if (req_len > VG_REQ_MAX) {
                (void)delta_shm_detach(shm_virt);
                return 0;
            }
            for (i = 0; i < npages; i++) {
                uint32_t left = size - i * 4096u;
                uint32_t len = left > 4096u ? 4096u : left;
                put64(req, 56u + i * 16u, (uint64_t)g_shm_phys[i]);
                put32(req, 56u + i * 16u + 8u, len);
                put32(req, 56u + i * 16u + 12u, 0u);
            }
        } else {
            put32(req, 36u, 1u);
            put64(req, 56u, (uint64_t)phys);
            put32(req, 64u, size);
            put32(req, 68u, 0u);
            req_len = 72u;
        }
    } else {
        put32(req, 36u, 0u);
        req_len = 56u;
    }
    if (vg_cmd(VG_CMD_RESOURCE_CREATE_BLOB, req_len, 24u,
               VG_RESP_OK_NODATA) != 0) {
        delta_serial_print("VIRTIO-GPU: RESOURCE_CREATE_BLOB failed\n");
        if (shm_virt) (void)delta_shm_detach(shm_virt);
        return 0;
    }
    memset(fb, 0, sizeof(*fb));
    fb->used = 1;
    fb->is_blob = 1;
    fb->is_3d = 1;
    fb->id = (uint32_t)(fb - g_fbs) + 1u;
    fb->res_id = res_id;
    fb->width = size;
    fb->pitch = size;
    fb->size = size;
    fb->phys = phys;
    fb->pixels = pixels;
    fb->blob_mem = blob_mem;
    fb->blob_flags = blob_flags;
    fb->ctx_id = VG_CTX_VENUS;
    if (use_shm) {
        fb->is_shm = 1;
        fb->shm_id = shm_id;
        fb->shm_virt = shm_virt;
        fb->shm_size = shm_size;
    }
    if (vg_ctx_attach_res(res_id, VG_CTX_VENUS) != 0) {
        delta_serial_print("VIRTIO-GPU: venus attach failed\n");
        if (shm_virt) (void)delta_shm_detach(shm_virt);
        fb->used = 0;
        return 0;
    }
    (void)vg_assign_uuid(fb, 0);
    if (id_out) *id_out = fb->id;
    return fb;
}

/* L2.5: ресурс virtio-gpu с backing из shm клиента (2D/3D/blob). */
static vg_fb_t *vg_alloc_shm(uint32_t shm_id, uint32_t offset, uint32_t size,
                             uint32_t w, uint32_t h, uint32_t mode,
                             uint32_t *id_out, uint32_t *res_out)
{
    unsigned i;
    vg_fb_t *fb = 0;
    unsigned char *req = g_dma + VG_REQ_OFF;
    uint32_t shm_size = 0u, shm_pages = 0u, page_start, npages;
    uint32_t res_id, pitch, fmt = VG_FMT_B8G8R8A8_UNORM;
    uint8_t *base;
    int mode3d;

    if (!g_queue_ready || !shm_id || !size || (offset & 0xFFFu) != 0u ||
        mode > GPU3D_SHM_MODE_BLOB)
        return 0;
    if (vg_shm_query(shm_id, &shm_size, &shm_pages) != 0 ||
        offset > shm_size || size > shm_size - offset)
        return 0;
    page_start = offset >> 12;
    npages = (size + 4095u) >> 12;
    if (npages == 0u || page_start + npages > shm_pages ||
        npages > VG_SHM_MAX_PAGES)
        return 0;
    if (mode == GPU3D_SHM_MODE_BLOB) {
        if (!g_venus_ctx_ready ||
            !(g_guest_features & VG_FEAT_RESOURCE_BLOB) || offset != 0u)
            return 0;
    } else {
        if (!w || !h || w > 4096u || h > 2160u || size < w * h * 4u)
            return 0;
        if (mode == GPU3D_SHM_MODE_3D && !g_virgl_ctx_ready)
            return 0;
    }
    if (vg_shm_phys_list(shm_id, &shm_pages) != 0)
        return 0;
    base = (uint8_t *)delta_shm_attach((int)shm_id);
    if (!base)
        return 0;
    for (i = 0; i < VG_FB_MAX; i++) {
        if (!g_fbs[i].used) { fb = &g_fbs[i]; break; }
    }
    if (!fb) {
        (void)delta_shm_detach(base);
        return 0;
    }
    res_id = g_next_res_id++;
    if (res_id == 0u) res_id = g_next_res_id++;
    pitch = w ? w * 4u : size;
    if (mode == GPU3D_SHM_MODE_2D) {
        memset(req, 0, 44u);
        vg_hdr(req, VG_CMD_RESOURCE_CREATE_2D);
        put32(req, 24u, res_id);
        put32(req, 28u, fmt);
        put32(req, 32u, w);
        put32(req, 36u, h);
        put32(req, 40u, 1u);
        if (vg_cmd(VG_CMD_RESOURCE_CREATE_2D, 44u, 24u,
                   VG_RESP_OK_NODATA) != 0 ||
            vg_attach_pages(res_id, g_shm_phys, page_start, npages,
                            size) != 0) {
            (void)delta_shm_detach(base);
            return 0;
        }
        mode3d = 0;
    } else if (mode == GPU3D_SHM_MODE_3D) {
        memset(req, 0, 68u);
        vg_hdr(req, VG_CMD_RESOURCE_CREATE_3D);
        put32(req, 24u, res_id);
        put32(req, 28u, 2u); /* PIPE_TEXTURE_2D */
        put32(req, 32u, fmt);
        put32(req, 36u, GPU3D_BIND_RENDER_TARGET | GPU3D_BIND_SCANOUT);
        put32(req, 40u, w);
        put32(req, 44u, h);
        put32(req, 48u, 1u);
        put32(req, 52u, 1u);
        put32(req, 56u, 0u);
        put32(req, 60u, 0u);
        put32(req, 64u, 1u);
        if (vg_cmd(VG_CMD_RESOURCE_CREATE_3D, 68u, 24u,
                   VG_RESP_OK_NODATA) != 0 ||
            vg_attach_pages(res_id, g_shm_phys, page_start, npages,
                            size) != 0 ||
            vg_ctx_attach_res(res_id, VG_CTX_DEFAULT) != 0) {
            (void)delta_shm_detach(base);
            return 0;
        }
        mode3d = 1;
    } else {
        uint32_t req_len = 56u + npages * 16u;
        memset(req, 0, 56u);
        vg_hdr(req, VG_CMD_RESOURCE_CREATE_BLOB);
        put32(req, 24u, res_id);
        put32(req, 28u, GPU3D_BLOB_MEM_GUEST);
        put32(req, 32u, GPU3D_BLOB_FLAG_USE_MAPPABLE);
        put32(req, 36u, npages);
        put64(req, 40u, 0u);
        put64(req, 48u, (uint64_t)size);
        if (req_len > VG_REQ_MAX) {
            (void)delta_shm_detach(base);
            return 0;
        }
        for (i = 0; i < npages; i++) {
            uint32_t left = size - i * 4096u;
            uint32_t len = left > 4096u ? 4096u : left;
            put64(req, 56u + i * 16u, (uint64_t)g_shm_phys[page_start + i]);
            put32(req, 56u + i * 16u + 8u, len);
            put32(req, 56u + i * 16u + 12u, 0u);
        }
        if (vg_cmd(VG_CMD_RESOURCE_CREATE_BLOB, req_len, 24u,
                   VG_RESP_OK_NODATA) != 0 ||
            vg_ctx_attach_res(res_id, VG_CTX_VENUS) != 0) {
            (void)delta_shm_detach(base);
            return 0;
        }
        mode3d = 1;
    }
    memset(fb, 0, sizeof(*fb));
    fb->used = 1;
    fb->is_shm = 1;
    fb->shm_id = shm_id;
    fb->shm_virt = base;
    fb->shm_size = shm_size;
    fb->id = (uint32_t)(fb - g_fbs) + 1u;
    fb->res_id = res_id;
    fb->width = w ? w : size;
    fb->height = h;
    fb->pitch = pitch;
    fb->format = fmt;
    fb->size = size;
    fb->pixels = base + offset;
    fb->is_3d = mode3d;
    fb->ctx_id = (mode == GPU3D_SHM_MODE_3D) ? VG_CTX_DEFAULT :
                 ((mode == GPU3D_SHM_MODE_BLOB) ? VG_CTX_VENUS : 0u);
    if (mode == GPU3D_SHM_MODE_BLOB) {
        fb->is_blob = 1;
        fb->blob_mem = GPU3D_BLOB_MEM_GUEST;
        fb->blob_flags = GPU3D_BLOB_FLAG_USE_MAPPABLE;
        (void)vg_assign_uuid(fb, 0);
    }
    if (id_out) *id_out = fb->id;
    if (res_out) *res_out = res_id;
    return fb;
}

/* L2.5: локальное исполнение VKR1-потока (наши venus-команды) над
 * shm-ресурсами: fill/copy/dispatch/submit/present. Не-VKR1 потоки
 * по-прежнему уходят в реальный venus-контекст virtio-gpu. */
static int vg_venus_fill(vg_fb_t *fb, uint32_t off, uint32_t bytes,
                         uint32_t color)
{
    uint8_t *p;
    uint32_t i;
    if (!fb || !fb->pixels || off > fb->size || bytes > fb->size - off)
        return -1;
    p = fb->pixels + off;
    for (i = 0u; i < bytes; i++)
        p[i] = (uint8_t)((color >> ((i & 3u) * 8u)) & 0xFFu);
    return 0;
}

static int vg_venus_copy(vg_fb_t *d, uint32_t doff, vg_fb_t *s, uint32_t soff,
                         uint32_t bytes)
{
    uint8_t *dp, *sp;
    uint32_t i;
    if (!d || !s || !d->pixels || !s->pixels || doff > d->size ||
        soff > s->size || bytes > d->size - doff || bytes > s->size - soff)
        return -1;
    dp = d->pixels + doff;
    sp = s->pixels + soff;
    if (dp > sp && dp < sp + bytes) {
        for (i = bytes; i > 0u; i--)
            dp[i - 1u] = sp[i - 1u];
    } else {
        for (i = 0u; i < bytes; i++)
            dp[i] = sp[i];
    }
    return 0;
}

static int vg_venus_exec_vkr(const uint8_t *d, uint32_t len, uint32_t fence,
                             uint32_t *fence_out)
{
    uint32_t off = 0u;
    if (!d || len < 16u)
        return -1;
    while (off < len) {
        uint32_t magic, op, flags, argc, total;
        const unsigned char *a;
        if (len - off < 16u)
            return -1;
        magic = get32((const unsigned char *)d, off);
        if (magic != VG_VKR1_MAGIC)
            return -1;
        op = get32((const unsigned char *)d, off + 4u);
        flags = get32((const unsigned char *)d, off + 8u);
        argc = get32((const unsigned char *)d, off + 12u);
        if (argc > (len - off - 16u) / 4u)
            return -1;
        total = 16u + argc * 4u;
        a = (const unsigned char *)d + off + 16u;
        switch (op) {
        case 0u: /* NOP */
        case 1u: /* CREATE_BUFFER */
        case 2u: /* DESTROY_BUFFER */
        case 8u: /* CREATE_BLOB */
        case 9u: /* SET_DEVICE_MEMORY */
            break;
        case 3u: /* FILL_BUFFER: id, offset, bytes, color */
            if (argc < 4u ||
                vg_venus_fill(vg_fb_by_id(get32(a, 0u)), get32(a, 4u),
                              get32(a, 8u), get32(a, 12u)) != 0)
                return -1;
            break;
        case 4u: /* COPY_BUFFER: dst, dst_off, src, src_off, bytes */
            if (argc < 5u ||
                vg_venus_copy(vg_fb_by_id(get32(a, 0u)), get32(a, 4u),
                              vg_fb_by_id(get32(a, 8u)), get32(a, 12u),
                              get32(a, 16u)) != 0)
                return -1;
            break;
        case 5u: /* DISPATCH: id, gx, gy, gz */
            if (argc < 4u || !vg_fb_by_id(get32(a, 0u)))
                return -1;
            (void)flags;
            break;
        case 6u: { /* SUBMIT: [fence] */
            uint32_t f = argc >= 1u ? get32(a, 0u) : 0u;
            if (f && f > g_last_fence)
                g_last_fence = f;
            if (fence_out && f)
                *fence_out = f;
            break;
        }
        case 7u: { /* PRESENT: id, w, h */
            vg_fb_t *fb;
            if (argc < 1u)
                return -1;
            fb = vg_fb_by_id(get32(a, 0u));
            if (!fb)
                return -1;
            if (argc >= 3u) {
                uint32_t pw = get32(a, 4u), ph = get32(a, 8u);
                if (pw && ph) {
                    fb->width = pw;
                    fb->height = ph;
                    fb->pitch = pw * 4u;
                }
            }
            g_active_fb = fb;
            if (vg_set_scanout(fb) != 0)
                return -1;
            break;
        }
        default:
            return -1;
        }
        off += total;
    }
    if (fence) {
        if (fence > g_last_fence)
            g_last_fence = fence;
        if (fence_out)
            *fence_out = fence;
    }
    return 0;
}

static int vg_submit_3d_raw(uint32_t ctx_kind, const void *data, uint32_t len,
                            uint32_t fence_id, uint32_t *fence_out)
{
    unsigned char *req = g_dma + VG_REQ_OFF;
    unsigned char *resp = g_dma + VG_RESP_OFF;
    uint32_t ctx_id;

    if (!g_ready || !g_queue_ready || !data || len == 0u ||
        len > VG_3D_STREAM_MAX)
        return -1;
    if (ctx_kind == GPU3D_CTX_VENUS) {
        if (!g_venus_ctx_ready) return -1;
        ctx_id = VG_CTX_VENUS;
    } else {
        if (!g_virgl_ctx_ready) return -1;
        ctx_id = VG_CTX_DEFAULT;
    }
    memset(req, 0, VG_3D_HEADER_SIZE);
    put32(req, 0u, VG_CMD_SUBMIT_3D);
    if (fence_id) {
        put32(req, 4u, VG_FLAG_FENCE);
        put32(req, 8u, fence_id);
    }
    put32(req, 16u, ctx_id);
    put32(req, 24u, len);
    put32(req, 28u, 0u);
    memcpy(req + VG_3D_HEADER_SIZE, data, len);
    memset(resp, 0, VG_RESP_MAX);
    if (vg_submit(VG_3D_HEADER_SIZE + len, 24u) != 0)
        return -1;
    if (get32(resp, 0u) != VG_RESP_OK_NODATA)
        return -1;
    if (fence_out)
        *fence_out = get32(resp, 8u) ? get32(resp, 8u) : fence_id;
    if (fence_id && fence_id > g_last_fence)
        g_last_fence = fence_id;
    return 0;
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
        if (fb->is_3d && fb->res_id) {
            uint32_t ctx = fb->ctx_id ? fb->ctx_id : VG_CTX_DEFAULT;
            (void)vg_ctx_detach_res(fb->res_id, ctx);
        }
        vg_hdr(req, VG_CMD_RESOURCE_UNREF);
        put32(req, 24u, fb->res_id);
        (void)vg_cmd(VG_CMD_RESOURCE_UNREF, 28u, 24u, VG_RESP_OK_NODATA);
    }
    if (fb->is_shm && fb->shm_virt) {
        (void)delta_shm_detach(fb->shm_virt);
        fb->shm_virt = 0;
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

static int virtio_gpu_ops_submit_3d(uint32_t cmd, const void *data,
                                    uint32_t len)
{
    return vg_submit_3d_raw(cmd == GPU3D_CTX_VENUS ? GPU3D_CTX_VENUS :
                            GPU3D_CTX_VIRGL, data, len, 0u, 0);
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
    virtio_gpu_ops_submit_3d,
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
    g_modern = 0;
    g_common_cfg = 0;
    g_notify_cfg = 0;
    g_notify_off_multiplier = 0u;
    g_queue_notify_off = 0u;
    g_host_features = 0u;
    g_guest_features = 0u;
    g_virgl = 0;
    g_virgl_ctx_ready = 0;
    g_virgl_capset_id = 0u;
    g_virgl_capset_version = 0u;
    g_virgl_capset_size = 0u;
    g_venus_ctx_ready = 0;
    g_venus_capset_id = 0u;
    g_venus_capset_version = 0u;
    g_venus_capset_size = 0u;
    g_venus_feature = 0u;
    g_venus_accum_len = 0u;
    g_venus_accum_total = 0u;
    g_venus_accum_flags = 0u;
    g_venus_accum_fence = 0u;
    g_venus_next_fence = 1u;
    g_venus_submits = 0u;
    g_last_fence = 0u;
    memset(g_syncobjs, 0, sizeof(g_syncobjs));
    memset(g_fbs, 0, sizeof(g_fbs));
    if (vg_init_modern((uint32_t)pci) != 0) {
        g_modern = 0;
        g_common_cfg = 0;
        g_notify_cfg = 0;
        g_notify_off_multiplier = 0u;
        g_queue_notify_off = 0u;
        g_host_features = 0u;
        g_guest_features = 0u;
        g_virgl = 0;
        if (vg_init_queue((uint32_t)pci) != 0) {
            g_virgl = 0;
            g_virgl_ctx_ready = 0;
            g_venus_ctx_ready = 0;
            g_virtio_gpu_desc.caps = 0u;
            p = line;
            p = append_str(p, "VIRTIO-GPU fallback: no modern/legacy queue, caps=0x");
            p = append_hex32(p, g_virtio_gpu_desc.caps);
            p = append_str(p, "\n");
            *p = '\0';
            delta_serial_print(line);
            return 0;
        }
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
    if (g_virgl && (g_host_features & VG_FEAT_VIRGL)) {
        (void)vg_query_capset();
        if (g_virgl_capset_id &&
            vg_create_context(VG_CTX_DEFAULT, g_virgl_capset_id, 1) == 0) {
            g_virgl_ctx_ready = 1;
            delta_serial_print("VIRTIO-GPU: virgl context ready\n");
        } else {
            delta_serial_print("VIRTIO-GPU: virgl context failed\n");
            g_virgl_ctx_ready = 0;
        }
        if (g_venus_capset_id) {
            if (vg_create_context(VG_CTX_VENUS, g_venus_capset_id, 0) == 0) {
                g_venus_ctx_ready = 1;
                delta_serial_print("VIRTIO-GPU: venus context ready\n");
            } else {
                delta_serial_print("VIRTIO-GPU: venus context failed\n");
                g_venus_ctx_ready = 0;
            }
        } else {
            delta_serial_print("VIRTIO-GPU: venus capset not offered\n");
        }
    }
    g_virtio_gpu_desc.caps = GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
                             GPU_DRIVER_CAP_VIRTIO | GPU_DRIVER_CAP_ACCEL2D |
                             GPU_DRIVER_CAP_CURSOR_PLANE |
                             GPU_DRIVER_CAP_HW_CURSOR;
    if (g_virgl_ctx_ready || g_venus_ctx_ready)
        g_virtio_gpu_desc.caps |= GPU_DRIVER_CAP_ACCEL3D;
    p = line;
    p = append_str(p, "VIRTIO-GPU ready queue=");
    p = append_str(p, g_modern ? "modern" : "legacy");
    p = append_str(p, " qsize=");
    p = append_uint(p, g_queue_size);
    p = append_str(p, " display=");
    p = append_uint(p, g_display_w);
    p = append_str(p, "x");
    p = append_uint(p, g_display_h);
    p = append_str(p, " caps=0x");
    p = append_hex32(p, g_virtio_gpu_desc.caps);
    p = append_str(p, " virgl=");
    p = append_uint(p, g_virgl_ctx_ready ? 1u : 0u);
    p = append_str(p, " capset=");
    p = append_uint(p, g_virgl_capset_id);
    p = append_str(p, " ver=");
    p = append_uint(p, g_virgl_capset_version);
    p = append_str(p, " capset_size=");
    p = append_uint(p, g_virgl_capset_size);
    p = append_str(p, " venus=");
    p = append_uint(p, g_venus_ctx_ready ? 1u : 0u);
    p = append_str(p, " vcapset=");
    p = append_uint(p, g_venus_capset_id);
    p = append_str(p, " vcapver=");
    p = append_uint(p, g_venus_capset_version);
    p = append_str(p, " vcapset_size=");
    p = append_uint(p, g_venus_capset_size);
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

static void vg_rpc_reply(int pid, uint32_t seq, int32_t status,
                         uint32_t value, const void *data, uint32_t len)
{
    gpu3d_rpc_response_t resp;
    if (pid <= 0)
        return;
    memset(&resp, 0, sizeof(resp));
    resp.seq = seq;
    resp.status = status;
    resp.value = value;
    if (len > sizeof(resp.data))
        len = (uint32_t)sizeof(resp.data);
    resp.len = len;
    if (len && data)
        memcpy(resp.data, data, len);
    (void)delta_ipc_send(pid, GPU3D_RPC_RESP_TYPE, &resp,
                         (unsigned)sizeof(resp));
}

static uint32_t g_rpc_submit_count;

static vg_syncobj_t *vg_sync_find(uint32_t id)
{
    int i;
    for (i = 0; i < VG_SYNCOBJ_MAX; i++)
        if (g_syncobjs[i].used && g_syncobjs[i].id == id)
            return &g_syncobjs[i];
    return 0;
}

static uint32_t vg_sync_create(uint32_t want)
{
    int i;
    for (i = 0; i < VG_SYNCOBJ_MAX; i++) {
        if (!g_syncobjs[i].used) {
            memset(&g_syncobjs[i], 0, sizeof(g_syncobjs[i]));
            g_syncobjs[i].used = 1;
            g_syncobjs[i].id = want ? want : (uint32_t)(i + 1);
            return g_syncobjs[i].id;
        }
    }
    return 0u;
}

static int vg_sync_wait(vg_syncobj_t *s, uint32_t value, uint32_t timeout_ms)
{
    uint32_t start = delta_uptime_ms();
    if (!s) return -1;
    while (s->value < value) {
        if ((uint32_t)(delta_uptime_ms() - start) >= timeout_ms)
            return -1;
        delta_yield();
        delta_sleep(1u);
    }
    return 0;
}

static void vg_rpc_handle(const gpu3d_rpc_request_t *req, int sender)
{
    int pid = sender > 0 ? sender : (int)req->pid;
    int32_t status = -1;
    uint32_t value = 0u;

    switch (req->op) {
    case GPU3D_RPC_OP_INFO: {
        gpu3d_info_t info;
        memset(&info, 0, sizeof(info));
        info.present = g_ready ? 1u : 0u;
        info.virgl = g_virgl_ctx_ready ? 1u : 0u;
        info.accel3d = (g_virtio_gpu_desc.caps & GPU_DRIVER_CAP_ACCEL3D) ?
                       1u : 0u;
        info.max_width = g_virtio_gpu_desc.max_width;
        info.max_height = g_virtio_gpu_desc.max_height;
        info.capset_id = g_virgl_capset_id;
        info.capset_version = g_virgl_capset_version;
        info.venus = g_venus_ctx_ready ? 1u : 0u;
        info.venus_capset_id = g_venus_capset_id;
        info.venus_capset_version = g_venus_capset_version;
        info.venus_ctx_id = VG_CTX_VENUS;
        info.venus_blob = (g_guest_features & VG_FEAT_RESOURCE_BLOB) ? 1u : 0u;
        info.venus_features = g_guest_features;
        info.venus_capset_size = g_venus_capset_size;
        info.shm = 1u;
        info.max_shm_pages = VG_SHM_MAX_PAGES;
        status = 0;
        vg_rpc_reply(pid, req->seq, status, 0u, &info,
                     (uint32_t)sizeof(info));
        return;
    }
    case GPU3D_RPC_OP_CREATE: {
        uint32_t id = 0u, res = 0u;
        vg_fb_t *fb = vg_alloc_fb3d(req->args[0], req->args[1],
                                    req->args[2], req->args[3], &id, &res);
        if (fb) {
            vg_log("VIRTIO-GPU: rpc create3d id=", id, "\n");
            vg_rpc_reply(pid, req->seq, 0, id, &res, 4u);
            return;
        }
        break;
    }
    case GPU3D_RPC_OP_CREATE_SHM: {
        uint32_t id = 0u, res = 0u;
        vg_fb_t *fb = vg_alloc_shm(req->args[0], req->args[1], req->args[2],
                                   req->args[3], req->args[4], req->args[5],
                                   &id, &res);
        if (fb) {
            vg_rpc_reply(pid, req->seq, 0, id, &res, 4u);
            return;
        }
        break;
    }
    case GPU3D_RPC_OP_SUBMIT_SHM: {
        uint32_t shm_id = req->args[0], off = req->args[1];
        uint32_t len = req->args[2];
        uint32_t ctx_kind = req->args[3] == GPU3D_CTX_VENUS ?
                            GPU3D_CTX_VENUS : GPU3D_CTX_VIRGL;
        uint32_t fence = req->args[4], f = 0u;
        uint32_t shm_size = 0u, shm_pages = 0u;
        uint8_t *base;
        if (!len || len > VG_3D_STREAM_MAX ||
            vg_shm_query(shm_id, &shm_size, &shm_pages) != 0 ||
            off > shm_size || len > shm_size - off)
            break;
        base = (uint8_t *)delta_shm_attach((int)shm_id);
        if (!base)
            break;
        if (ctx_kind == GPU3D_CTX_VENUS && len >= 4u &&
            get32(base + off, 0u) == VG_VKR1_MAGIC) {
            status = vg_venus_exec_vkr(base + off, len, fence, &f);
        } else {
            status = vg_submit_3d_raw(ctx_kind, base + off, len, fence, &f);
        }
        (void)delta_shm_detach(base);
        if (status == 0) {
            value = f ? f : fence;
            if (ctx_kind == GPU3D_CTX_VENUS)
                g_venus_submits++;
            else
                g_rpc_submit_count++;
        }
        break;
    }
    case GPU3D_RPC_OP_FENCE_WAIT: {
        uint32_t want = req->args[0], timeout = req->args[1];
        uint32_t start = delta_uptime_ms();
        status = 0;
        while (want && g_last_fence < want) {
            if (timeout && (uint32_t)(delta_uptime_ms() - start) >= timeout) {
                status = -1;
                break;
            }
            delta_yield();
            delta_sleep(1u);
        }
        value = g_last_fence;
        break;
    }
    case GPU3D_RPC_OP_DESTROY:
        status = virtio_gpu_ops_fb_destroy(req->args[0]);
        break;
    case GPU3D_RPC_OP_WRITE: {
        vg_fb_t *fb = vg_fb_by_id(req->args[0]);
        uint32_t off = req->args[1];
        if (fb && fb->pixels && off <= fb->size &&
            req->len <= fb->size - off) {
            memcpy(fb->pixels + off, req->data, req->len);
            status = 0;
        } else {
            delta_serial_print("VIRTIO-GPU: rpc write failed\n");
        }
        break;
    }
    case GPU3D_RPC_OP_TRANSFER: {
        vg_fb_t *fb = vg_fb_by_id(req->args[0]);
        if (fb && fb->is_3d)
            status = vg_transfer_3d(fb, req->args[1] != 0u);
        break;
    }
    case GPU3D_RPC_OP_SUBMIT: {
        uint32_t ctx_kind = req->args[0] == GPU3D_CTX_VENUS ?
                            GPU3D_CTX_VENUS : GPU3D_CTX_VIRGL;
        uint32_t fence = req->args[1], f = 0u;
        if (ctx_kind == GPU3D_CTX_VENUS && req->len >= 4u &&
            get32(req->data, 0u) == VG_VKR1_MAGIC)
            status = vg_venus_exec_vkr(req->data, req->len, fence, &f);
        else
            status = vg_submit_3d_raw(ctx_kind, req->data, req->len,
                                      fence, &f);
        value = f ? f : fence;
        if (status == 0) {
            if (g_rpc_submit_count < 3u)
                delta_serial_print("VIRTIO-GPU: rpc submit3d ok\n");
            g_rpc_submit_count++;
        }
        break;
    }
    case GPU3D_RPC_OP_FLUSH: {
        vg_fb_t *fb = vg_fb_by_id(req->args[0]);
        if (fb) {
            if (fb->is_blob) {
                status = vg_flush_resource(fb);
            } else if (fb->is_3d) {
                status = vg_transfer_3d(fb, 1);
                if (status != 0)
                    delta_serial_print("VIRTIO-GPU: rpc flush transfer failed\n");
                else
                    status = vg_flush_resource(fb);
            } else {
                status = vg_transfer_flush(fb, 0u, 0u, fb->width, fb->height);
            }
        }
        if (status != 0)
            delta_serial_print("VIRTIO-GPU: rpc flush failed\n");
        break;
    }
    case GPU3D_RPC_OP_SCANOUT: {
        vg_fb_t *fb = vg_fb_by_id(req->args[0]);
        if (fb) {
            g_active_fb = fb;
            status = vg_set_scanout(fb);
            if (status == 0)
                delta_serial_print("VIRTIO-GPU: rpc scanout ok\n");
            else
                delta_serial_print("VIRTIO-GPU: rpc scanout failed\n");
        }
        break;
    }
    case GPU3D_RPC_OP_CREATE_BLOB: {
        uint32_t id = 0u;
        vg_fb_t *fb = vg_alloc_blob(req->args[0], req->args[1], req->args[2],
                                    &id, req->args[4]);
        if (fb) {
            uint8_t bd[20];
            uint32_t rid = fb->res_id;
            memcpy(bd, &rid, 4u);
            memcpy(bd + 4u, fb->uuid, 16u);
            vg_rpc_reply(pid, req->seq, 0, id, bd, (uint32_t)sizeof(bd));
            return;
        }
        break;
    }
    case GPU3D_RPC_OP_ASSIGN_UUID: {
        vg_fb_t *fb = vg_fb_by_id(req->args[0]);
        uint8_t uuid[16];
        if (fb && vg_assign_uuid(fb, uuid) == 0) {
            vg_rpc_reply(pid, req->seq, 0, fb->res_id, uuid, 16u);
            return;
        }
        break;
    }
    case GPU3D_RPC_OP_MAP_BLOB: {
        vg_fb_t *fb = vg_fb_by_id(req->args[0]);
        if (fb && vg_map_blob(fb, req->args[1]) == 0) {
            status = 0;
            value = fb->map_offset;
        }
        break;
    }
    case GPU3D_RPC_OP_UNMAP_BLOB: {
        vg_fb_t *fb = vg_fb_by_id(req->args[0]);
        if (fb) status = vg_unmap_blob(fb);
        break;
    }
    case GPU3D_RPC_OP_CTX_ATTACH:
    case GPU3D_RPC_OP_CTX_DETACH: {
        vg_fb_t *fb = vg_fb_by_id(req->args[0]);
        uint32_t ctx = req->args[1] == GPU3D_CTX_VENUS ? VG_CTX_VENUS :
                       VG_CTX_DEFAULT;
        if (fb) {
            if (req->op == GPU3D_RPC_OP_CTX_ATTACH)
                status = vg_ctx_attach_res(fb->res_id, ctx);
            else
                status = vg_ctx_detach_res(fb->res_id, ctx);
        }
        break;
    }
    case GPU3D_RPC_OP_VENUS_SUBMIT: {
        uint32_t off = req->args[0], total = req->args[1];
        uint32_t flags = req->args[2], fence = req->args[3];
        if (total > 0u && total <= VG_VENUS_STREAM_MAX && off <= total &&
            req->len <= total - off) {
            if (off == 0u) {
                g_venus_accum_len = 0u;
                g_venus_accum_total = total;
                g_venus_accum_flags = flags;
                g_venus_accum_fence = fence;
            }
            if (off == g_venus_accum_len && total == g_venus_accum_total) {
                memcpy(g_venus_accum + off, req->data, req->len);
                g_venus_accum_len = off + req->len;
                if (g_venus_accum_len >= total) {
                    uint32_t f = 0u;
                    uint32_t fz = (flags & GPU3D_VENUS_SUBMIT_FENCE) ?
                                  fence : 0u;
                    if (total >= 4u &&
                        get32(g_venus_accum, 0u) == VG_VKR1_MAGIC)
                        status = vg_venus_exec_vkr(g_venus_accum, total,
                                                   fz, &f);
                    else
                        status = vg_submit_3d_raw(GPU3D_CTX_VENUS,
                                                  g_venus_accum, total,
                                                  fz, &f);
                    value = f ? f : fz;
                    g_venus_accum_len = 0u;
                    if (status == 0)
                        g_venus_submits++;
                } else {
                    status = 0;
                }
            }
        }
        break;
    }
    case GPU3D_RPC_OP_SYNCOBJ: {
        uint32_t id = req->args[0], op = req->args[1];
        uint32_t val = req->args[2], timeout = req->args[3];
        vg_syncobj_t *s = vg_sync_find(id);
        if (op == GPU3D_SYNCOBJ_CREATE) {
            uint32_t nid = vg_sync_create(id);
            if (nid) { status = 0; value = nid; }
        } else if (op == GPU3D_SYNCOBJ_DESTROY && s) {
            s->used = 0; status = 0;
        } else if (op == GPU3D_SYNCOBJ_SIGNAL && s) {
            if (val > s->value) s->value = val;
            s->signaled = 1; status = 0; value = s->value;
        } else if (op == GPU3D_SYNCOBJ_WAIT && s) {
            status = vg_sync_wait(s, val, timeout ? timeout : 1000u);
            value = s->value;
        } else if (op == GPU3D_SYNCOBJ_RESET && s) {
            s->value = val; s->signaled = 0; status = 0; value = s->value;
        }
        break;
    }
    default:
        status = -1;
        break;
    }
    vg_rpc_reply(pid, req->seq, status, value, 0, 0u);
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
        vg_rpc_handle((const gpu3d_rpc_request_t *)(const void *)buf, sender);
    }
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return DELTA_DRIVER_SERVICE_WAIT;
}

DELTA_DRIVER_REGISTER("virtio-gpu", "0.2.0", "drm_kms",
                      virtio_gpu_init, 0);
