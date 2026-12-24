#ifndef DELTA_GPU_DRIVER_H
#define DELTA_GPU_DRIVER_H

#include <stdint.h>

#include "kernel/syscall.h"

/* Общий контракт GPU-драйверов DeltaOS (этап 7, 7.1.1).
 *
 * Все внешние драйверы класса drm_kms (qemu-vga, vboxvideo, stdvga,
 * virtio-gpu и ядро drm-kms) используют единый ABI-дескриптор и
 * одинаковые caps. Это позволяет менеджеру драйверов и DRM-мосту
 * проверять возможности (modeset, page flip, lease/fence, hotplug,
 * MMIO/VBE/VirtIO) до запуска драйвера. */

#define GPU_DRIVER_ABI_VERSION       1u
#define GPU_DRIVER_CAP_MODESET       DRM_CAP_MODESET
#define GPU_DRIVER_CAP_PAGE_FLIP     DRM_CAP_PAGE_FLIP
#define GPU_DRIVER_CAP_MAP_FB        DRM_CAP_MAP_FB
#define GPU_DRIVER_CAP_LEASE         DRM_CAP_LEASE
#define GPU_DRIVER_CAP_FENCE         DRM_CAP_FENCE
#define GPU_DRIVER_CAP_FB_POOL       32u
#define GPU_DRIVER_CAP_HOTPLUG       64u
#define GPU_DRIVER_CAP_MMIO          128u
#define GPU_DRIVER_CAP_VBE           256u
#define GPU_DRIVER_CAP_VIRTIO        512u
#define GPU_DRIVER_CAP_ACCEL2D       1024u
#define GPU_DRIVER_CAP_ACCEL3D       2048u
#define GPU_DRIVER_CAP_CURSOR_PLANE  4096u
#define GPU_DRIVER_CAP_OVERLAY_PLANE 8192u
#define GPU_DRIVER_CAP_HW_CURSOR     16384u
#define GPU_DRIVER_CAP_VBLANK        32768u
#define GPU_DRIVER_CAP_ALL           (GPU_DRIVER_CAP_MODESET | \
                                      GPU_DRIVER_CAP_PAGE_FLIP | \
                                      GPU_DRIVER_CAP_MAP_FB | \
                                      GPU_DRIVER_CAP_LEASE | \
                                      GPU_DRIVER_CAP_FENCE | \
                                      GPU_DRIVER_CAP_FB_POOL | \
                                      GPU_DRIVER_CAP_HOTPLUG | \
                                      GPU_DRIVER_CAP_MMIO | \
                                      GPU_DRIVER_CAP_VBE | \
                                      GPU_DRIVER_CAP_VIRTIO | \
                                      GPU_DRIVER_CAP_ACCEL2D | \
                                      GPU_DRIVER_CAP_ACCEL3D | \
                                      GPU_DRIVER_CAP_CURSOR_PLANE | \
                                      GPU_DRIVER_CAP_OVERLAY_PLANE | \
                                      GPU_DRIVER_CAP_HW_CURSOR | \
                                      GPU_DRIVER_CAP_VBLANK)

#define GPU_DRIVER_MIN_WIDTH         320u
#define GPU_DRIVER_MIN_HEIGHT        200u
#define GPU_DRIVER_MAX_WIDTH         8192u
#define GPU_DRIVER_MAX_HEIGHT        4320u
#define GPU_DRIVER_NAME_MAX          24u
#define GPU_DRIVER_TYPE_MAX          16u

/* Общие регистры Bochs VBE (используются qemu-vga, vboxvideo, stdvga,
 * drm-kms и заделом virtio-gpu). */
#define GPU_VBE_INDEX_PORT           0x1CEu
#define GPU_VBE_DATA_PORT            0x1CFu
#define GPU_VBE_INDEX_ID             0u
#define GPU_VBE_INDEX_XRES           1u
#define GPU_VBE_INDEX_YRES           2u
#define GPU_VBE_INDEX_BPP            3u
#define GPU_VBE_INDEX_ENABLE         4u
#define GPU_VBE_INDEX_VIRT_WIDTH     6u
#define GPU_VBE_INDEX_X_OFFSET       8u
#define GPU_VBE_INDEX_Y_OFFSET       9u
#define GPU_VBE_INDEX_VIDEO_MEMORY_64K 0x0Au /* QEMU/BGA: размер VRAM в 64K */
#define GPU_VBE_INDEX_VBOX_VIDEO     0x0Au
#define GPU_VBE_INDEX_FB_BASE_HI     0x0Bu
#define GPU_VBE_INDEX_CFG            0x0Cu
#define GPU_VBE_ENABLED              0x01u
#define GPU_VBE_GETCAPS              0x02u
#define GPU_VBE_8BIT_DAC             0x20u
#define GPU_VBE_LFB_ENABLED          0x40u
#define GPU_VBE_NOCLEARMEM           0x80u
#define GPU_VBE_ID0                  0xB0C0u
#define GPU_VBE_ID1                  0xB0C1u
#define GPU_VBE_ID2                  0xB0C2u
#define GPU_VBE_ID3                  0xB0C3u
#define GPU_VBE_ID4                  0xB0C4u
#define GPU_VBE_ID5                  0xB0C5u
#define GPU_VBE_ID_VBOX_VIDEO        0xBE00u
#define GPU_VBE_ID_HGSMI             0xBE01u
#define GPU_VBE_ID_ANYX              0xBE02u
#define GPU_VBE_ID_CFG               0xBE03u

struct gpu_driver_ops;

typedef struct gpu_driver_desc {
    uint32_t abi_version;
    const char *name;
    const char *version;
    const char *type;
    uint32_t vendor_id;
    uint32_t device_id;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t caps;
    const struct gpu_driver_ops *ops;
} gpu_driver_desc_t;

#define GPU_DRIVER_OPS_ABI_VERSION   1u

/* Единый vtable операций DRM/KMS-драйвера (8.3.7). */
typedef struct gpu_driver_ops {
    uint32_t abi_version;
    int (*modeset)(uint32_t width, uint32_t height, uint32_t bpp);
    int (*flip)(uint32_t id, uint32_t flags);
    int (*fb_create)(uint32_t width, uint32_t height, uint32_t format,
                     uint32_t flags, uint32_t *id_out);
    int (*fb_destroy)(uint32_t id);
    int (*event_poll)(void *out);
    /* Необязательные хуки ускорения (нулевой указатель = не поддержано).
     * ABI 1 допускает их отсутствие у старых драйверов. */
    int (*fill)(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                uint32_t argb);
    int (*copy)(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy,
                uint32_t w, uint32_t h);
    int (*submit_3d)(uint32_t cmd, const void *data, uint32_t len);
    /* 9.5.4: необязательные аппаратные плоскости/курсор/ожидание vblank.
     * Нулевой указатель означает software fallback. */
    int (*blit_locked)(uint32_t dx, uint32_t dy, const uint32_t *src,
                       uint32_t w, uint32_t h);
    int (*cursor_set)(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                      const uint32_t *argb);
    int (*vblank_wait)(uint32_t timeout_ms);
} gpu_driver_ops_t;

static inline int gpu_driver_ops_valid(const gpu_driver_ops_t *ops)
{
    if (!ops || ops->abi_version != GPU_DRIVER_OPS_ABI_VERSION)
        return 0;
    if (!ops->modeset || !ops->flip || !ops->fb_create ||
        !ops->fb_destroy || !ops->event_poll)
        return 0;
    return 1;
}

static inline uint32_t gpu_driver_abi_version(void)
{
    return GPU_DRIVER_ABI_VERSION;
}

static inline int gpu_driver_has_cap(const gpu_driver_desc_t *d, uint32_t cap)
{
    return d && cap != 0u && (d->caps & cap) == cap;
}

static inline int gpu_driver_desc_valid(const gpu_driver_desc_t *d)
{
    if (!d || d->abi_version != GPU_DRIVER_ABI_VERSION)
        return 0;
    if (!d->name || !d->name[0] || !d->version || !d->version[0] ||
        !d->type || !d->type[0])
        return 0;
    if (d->max_width < GPU_DRIVER_MIN_WIDTH ||
        d->max_height < GPU_DRIVER_MIN_HEIGHT ||
        d->max_width > GPU_DRIVER_MAX_WIDTH ||
        d->max_height > GPU_DRIVER_MAX_HEIGHT)
        return 0;
    if ((d->caps & ~GPU_DRIVER_CAP_ALL) != 0u)
        return 0;
    if (!d->ops || !gpu_driver_ops_valid(d->ops))
        return 0;
    return 1;
}

static inline int gpu_driver_desc_is_drm(const gpu_driver_desc_t *d)
{
    unsigned i;
    static const char drm_type[] = "drm_kms";

    if (!d || !d->type)
        return 0;
    for (i = 0; i < sizeof(drm_type); i++) {
        if (d->type[i] != drm_type[i])
            return 0;
        if (drm_type[i] == '\0')
            return 1;
    }
    return 0;
}

static inline uint32_t gpu_driver_lease_fence_caps(void)
{
    return GPU_DRIVER_CAP_LEASE | GPU_DRIVER_CAP_FENCE;
}

#endif /* DELTA_GPU_DRIVER_H */
