#include <stdio.h>
#include <stdint.h>

#include "drivers/gpu/gpu_driver.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

int main(void)
{
    gpu_driver_desc_t good = {
        GPU_DRIVER_ABI_VERSION, "qemu-vga", "1.0.0", "drm_kms",
        0x1234u, 0x1111u, 1280u, 1024u,
        GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
        GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
        GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_MMIO |
        GPU_DRIVER_CAP_VBE
    };
    gpu_driver_desc_t bad;

    CHECK(gpu_driver_abi_version() == 1u, "ABI version");
    CHECK(gpu_driver_desc_valid(&good), "valid display descriptor");
    CHECK(gpu_driver_desc_is_drm(&good), "drm_kms type detected");
    CHECK(gpu_driver_has_cap(&good, GPU_DRIVER_CAP_LEASE),
          "lease cap present");
    CHECK(gpu_driver_has_cap(&good, GPU_DRIVER_CAP_FENCE),
          "fence cap present");
    CHECK((gpu_driver_lease_fence_caps() &
           (GPU_DRIVER_CAP_LEASE | GPU_DRIVER_CAP_FENCE)) ==
          (GPU_DRIVER_CAP_LEASE | GPU_DRIVER_CAP_FENCE),
          "lease/fence contract mask");
    CHECK(GPU_DRIVER_CAP_MODESET == DRM_CAP_MODESET &&
          GPU_DRIVER_CAP_PAGE_FLIP == DRM_CAP_PAGE_FLIP &&
          GPU_DRIVER_CAP_MAP_FB == DRM_CAP_MAP_FB,
          "contract caps match DRM caps");
    CHECK(DRM_CAP_LEASE != 0u && DRM_CAP_FENCE != 0u,
          "DRM lease/fence caps defined");

    bad = good;
    bad.abi_version = GPU_DRIVER_ABI_VERSION + 1u;
    CHECK(!gpu_driver_desc_valid(&bad), "wrong ABI rejected");
    bad = good;
    bad.name = 0;
    CHECK(!gpu_driver_desc_valid(&bad), "NULL name rejected");
    bad = good;
    bad.type = "other";
    CHECK(!gpu_driver_desc_is_drm(&bad), "non-DRM type rejected");
    bad = good;
    bad.max_width = GPU_DRIVER_MIN_WIDTH - 1u;
    CHECK(!gpu_driver_desc_valid(&bad), "small width rejected");
    bad = good;
    bad.max_height = GPU_DRIVER_MAX_HEIGHT + 1u;
    CHECK(!gpu_driver_desc_valid(&bad), "large height rejected");
    bad = good;
    bad.caps |= 0x80000000u;
    CHECK(!gpu_driver_desc_valid(&bad), "unknown capability rejected");
    CHECK(gpu_driver_has_cap(&good, GPU_DRIVER_CAP_VIRTIO) == 0,
          "missing virtio cap reported false");
    CHECK(GPU_VBE_INDEX_PORT == 0x1CEu && GPU_VBE_DATA_PORT == 0x1CFu,
          "shared VBE ports");

    printf("GPU CONTRACT TEST: PASS\n");
    return 0;
}
