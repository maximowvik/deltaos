#ifndef DELTA_AMD_GPU_IDS_H
#define DELTA_AMD_GPU_IDS_H

#include <stdint.h>

#include "gpu/gpu_driver.h"

/* AMD/ATI PCI vendor и таблица известных GPU/display-устройств.
 * Драйвер также принимает любое display-устройство vendor 0x1002
 * (VGA/3D controller), а эта таблица даёт человекочитаемое семейство
 * для журнала и документации. */
#define AMD_GPU_VENDOR_ID 0x1002u
#define AMD_GPU_GENERIC_FAMILY "amd-generic"

typedef struct amd_gpu_id {
    uint16_t device;
    const char *family;
} amd_gpu_id_t;

static const amd_gpu_id_t g_amd_gpu_ids[] = {
    { 0x4752u, "rage-xl" },       /* QEMU ati-vga / Rage XL */
    { 0x515Au, "rage-xl" },
    { 0x4C57u, "radeon-mobility" },
    { 0x5B60u, "radeon-x300" },
    { 0x5B63u, "radeon-x300" },
    { 0x68F9u, "radeon-hd-5000" },
    { 0x67DFu, "polaris" },       /* RX 470/480/570/580 */
    { 0x6980u, "polaris" },
    { 0x699Fu, "polaris" },
    { 0x731Fu, "navi10" },        /* RX 5700/5700 XT */
    { 0x73BFu, "navi21" },        /* RX 6800/6900 */
    { 0x744Cu, "navi31" },        /* RX 7900 XT/XTX */
    { 0x9874u, "carrizo" },       /* Carrizo/Bristol Ridge iGPU (GCN 3, DCE 11) */
    { 0x98E4u, "stoney" },        /* Stoney Ridge Radeon R5/R4 (GCN 3, DCE 11) */
    { 0x1638u, "renoir" },        /* Ryzen 4000/5000 iGPU */
    { 0x164Eu, "rembrandt" },     /* Ryzen 6000/7000 iGPU */
};

static inline const char *amd_gpu_family(uint16_t device)
{
    unsigned i;
    for (i = 0; i < sizeof(g_amd_gpu_ids) / sizeof(g_amd_gpu_ids[0]); i++) {
        if (g_amd_gpu_ids[i].device == device)
            return g_amd_gpu_ids[i].family;
    }
    return AMD_GPU_GENERIC_FAMILY;
}

static inline uint32_t amd_gpu_base_caps(void)
{
    return GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
           GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
           GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_MMIO |
           GPU_DRIVER_CAP_VBLANK;
}

static inline int amd_gpu_mode_valid(uint32_t width, uint32_t height,
                                     uint32_t bpp, uint32_t pitch)
{
    if (width < GPU_DRIVER_MIN_WIDTH || width > GPU_DRIVER_MAX_WIDTH ||
        height < GPU_DRIVER_MIN_HEIGHT || height > GPU_DRIVER_MAX_HEIGHT)
        return 0;
    if (bpp != 32u)
        return 0;
    if (pitch < width * 4u || pitch > 0x10000u)
        return 0;
    return 1;
}

static inline int amd_gpu_fb_bytes(uint32_t width, uint32_t height,
                                   uint32_t bpp, uint32_t pitch,
                                   uint64_t *bytes_out)
{
    uint64_t bytes;

    if (!bytes_out || !amd_gpu_mode_valid(width, height, bpp, pitch))
        return 0;
    bytes = (uint64_t)pitch * (uint64_t)height;
    if (bytes == 0u || bytes > 0x4000000ULL) /* разумный предел 64 MiB */
        return 0;
    *bytes_out = bytes;
    return 1;
}

#endif /* DELTA_AMD_GPU_IDS_H */
