/* tests/test_amd_gpu.c — host-тест чистой логики AMD GPU-драйвера
 * (таблица device ID, проверка режима/размера framebuffer, caps). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gpu/gpu_driver.h"
#include "gpu/amd-gpu/amd_gpu_ids.h"

static int g_failures;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s\n", msg); \
        g_failures++; \
    } \
} while (0)

int main(void)
{
    uint64_t bytes = 0u;

    CHECK(AMD_GPU_VENDOR_ID == 0x1002u, "vendor id is AMD/ATI 0x1002");
    CHECK(strcmp(amd_gpu_family(0x4752u), "rage-xl") == 0,
          "QEMU ati-vga / Rage XL family");
    CHECK(strcmp(amd_gpu_family(0x67DFu), "polaris") == 0,
          "Polaris family");
    CHECK(strcmp(amd_gpu_family(0x98E4u), "stoney") == 0,
          "Stoney Ridge Radeon R5/R4 family");
    CHECK(strcmp(amd_gpu_family(0x9874u), "carrizo") == 0,
          "Carrizo/Bristol Ridge GPU family");
    CHECK(strcmp(amd_gpu_family(0x9999u), AMD_GPU_GENERIC_FAMILY) == 0,
          "unknown AMD display device falls back to generic family");

    CHECK(amd_gpu_mode_valid(1280u, 1024u, 32u, 1280u * 4u),
          "valid 1280x1024x32 mode");
    CHECK(amd_gpu_mode_valid(3840u, 2160u, 32u, 3840u * 4u),
          "valid 3840x2160x32 mode");
    CHECK(!amd_gpu_mode_valid(1280u, 1024u, 16u, 1280u * 2u),
          "16 bpp rejected");
    CHECK(!amd_gpu_mode_valid(100u, 1024u, 32u, 100u * 4u),
          "too small width rejected");
    CHECK(!amd_gpu_mode_valid(1280u, 100u, 32u, 1280u * 4u),
          "too small height rejected");
    CHECK(!amd_gpu_mode_valid(1280u, 1024u, 32u, 1280u * 4u - 4u),
          "pitch shorter than width rejected");
    CHECK(!amd_gpu_mode_valid(8192u, 4320u, 32u, 0x20000u),
          "absurd pitch rejected");

    CHECK(amd_gpu_fb_bytes(1280u, 1024u, 32u, 1280u * 4u, &bytes) &&
          bytes == (uint64_t)1280u * 1024u * 4u,
          "framebuffer byte size computed correctly");
    CHECK(!amd_gpu_fb_bytes(8192u, 4320u, 32u, 8192u * 4u, &bytes),
          "framebuffer above 64 MiB limit rejected");
    CHECK(!amd_gpu_fb_bytes(1280u, 1024u, 32u, 1280u * 4u, NULL),
          "NULL bytes_out rejected");

    CHECK((amd_gpu_base_caps() & GPU_DRIVER_CAP_MODESET) != 0u,
          "MODESET cap present");
    CHECK((amd_gpu_base_caps() & GPU_DRIVER_CAP_PAGE_FLIP) != 0u,
          "PAGE_FLIP cap present");
    CHECK((amd_gpu_base_caps() & GPU_DRIVER_CAP_MAP_FB) != 0u,
          "MAP_FB cap present");
    CHECK((amd_gpu_base_caps() & GPU_DRIVER_CAP_MMIO) != 0u,
          "MMIO cap present");
    CHECK((amd_gpu_base_caps() & GPU_DRIVER_CAP_VBLANK) != 0u,
          "VBLANK cap present");
    CHECK((amd_gpu_base_caps() & GPU_DRIVER_CAP_VBE) == 0u,
          "AMD driver does not claim Bochs VBE cap");

    if (g_failures) {
        fprintf(stderr, "AMD GPU logic tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("PASS: AMD GPU ids, mode validation, framebuffer bounds, caps\n");
    return 0;
}
