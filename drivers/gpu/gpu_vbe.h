#ifndef DELTA_GPU_VBE_H
#define DELTA_GPU_VBE_H

#include "gpu/gpu_driver.h"
#include "libdelta.h"

/* Общие операции Bochs VBE (8.3.7): используются qemu-vga, stdvga,
 * vboxvideo и драйвером drm-kms, чтобы не дублировать программирование. */

static inline unsigned gpu_vbe_read(unsigned index)
{
    (void)delta_drv_io_write(GPU_VBE_INDEX_PORT, 2, index);
    return (unsigned)(uint16_t)delta_drv_io_read(GPU_VBE_DATA_PORT, 2);
}

static inline void gpu_vbe_write(unsigned index, unsigned value)
{
    (void)delta_drv_io_write(GPU_VBE_INDEX_PORT, 2, index);
    (void)delta_drv_io_write(GPU_VBE_DATA_PORT, 2, value & 0xFFFFu);
}

/* Проверка поддержки VBE ID записью в INDEX_ID (нужна VBoxVideo для
 * ID_VBOX_VIDEO/ID_HGSMI/ID_ANYX). Для QEMU ID только читается. */
static inline int gpu_vbe_check_id(unsigned id)
{
    gpu_vbe_write(GPU_VBE_INDEX_ID, id);
    return gpu_vbe_read(GPU_VBE_INDEX_ID) == (unsigned)(uint16_t)id;
}

static inline int gpu_vbe_program(unsigned width, unsigned height,
                                  unsigned bpp)
{
    gpu_vbe_write(GPU_VBE_INDEX_ENABLE, 0);
    gpu_vbe_write(GPU_VBE_INDEX_XRES, width);
    gpu_vbe_write(GPU_VBE_INDEX_YRES, height);
    gpu_vbe_write(GPU_VBE_INDEX_VIRT_WIDTH, width);
    gpu_vbe_write(GPU_VBE_INDEX_BPP, bpp);
    gpu_vbe_write(GPU_VBE_INDEX_ENABLE,
                  GPU_VBE_ENABLED | GPU_VBE_LFB_ENABLED);
    /* Смещения задаются после ENABLE: и QEMU, и VirtualBox сбрасывают
     * X/Y_OFFSET при включении режима. */
    gpu_vbe_write(GPU_VBE_INDEX_X_OFFSET, 0);
    gpu_vbe_write(GPU_VBE_INDEX_Y_OFFSET, 0);
    return gpu_vbe_read(GPU_VBE_INDEX_XRES) == (uint16_t)width &&
           gpu_vbe_read(GPU_VBE_INDEX_YRES) == (uint16_t)height &&
           gpu_vbe_read(GPU_VBE_INDEX_BPP) == (uint16_t)bpp &&
           (gpu_vbe_read(GPU_VBE_INDEX_ENABLE) & GPU_VBE_ENABLED) != 0u;
}

/* Общие операции VBE-драйверов для gpu_driver_ops_t (8.3.7).
 * Реальный modeset выполняет Bochs VBE; BO/flip обслуживает сервис
 * drm-kms, поэтому для инициализирующих VBE-драйверов эти хуки являются
 * честными заглушками. */
static inline int gpu_vbe_ops_modeset(uint32_t width, uint32_t height,
                                      uint32_t bpp)
{
    if (width < GPU_DRIVER_MIN_WIDTH || width > GPU_DRIVER_MAX_WIDTH ||
        height < GPU_DRIVER_MIN_HEIGHT || height > GPU_DRIVER_MAX_HEIGHT ||
        bpp != 32u)
        return -1;
    return gpu_vbe_program(width, height, bpp) ? 0 : -1;
}

static inline int gpu_vbe_ops_flip(uint32_t id, uint32_t flags)
{
    (void)id;
    (void)flags;
    return -1;
}

static inline int gpu_vbe_ops_fb_create(uint32_t width, uint32_t height,
                                        uint32_t format, uint32_t flags,
                                        uint32_t *id_out)
{
    (void)width;
    (void)height;
    (void)format;
    (void)flags;
    if (id_out)
        *id_out = 0u;
    return -1;
}

static inline int gpu_vbe_ops_fb_destroy(uint32_t id)
{
    (void)id;
    return -1;
}

static inline int gpu_vbe_ops_event_poll(void *out)
{
    (void)out;
    return 0;
}

#define GPU_VBE_OPS_INITIALIZER { \
    GPU_DRIVER_OPS_ABI_VERSION, \
    gpu_vbe_ops_modeset, \
    gpu_vbe_ops_flip, \
    gpu_vbe_ops_fb_create, \
    gpu_vbe_ops_fb_destroy, \
    gpu_vbe_ops_event_poll, \
    0, 0, 0, 0, 0, 0 \
}

#endif /* DELTA_GPU_VBE_H */
