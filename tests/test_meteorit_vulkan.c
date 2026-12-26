/* Host-тест libmeteorit-vulkan (пункт 5.6): выбор бэкенда, software
 * fallback для venus и CPU-операции fill/copy над DeltaMemObject. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "meteorit_vulkan.h"
#include "delta_mem.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int name_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

int main(void)
{
    delta_mem_manager_t mem;
    met_vk_device_t vk, vk2;
    met_vk_buffer_create_info_t info;
    met_vk_buffer_t b1, b2;
    uint32_t px1[32], px2[32];
    int i;

    CHECK(name_eq(met_vk_backend_name(MET_VK_BACKEND_SOFTWARE), "software"),
          "software backend name");
    CHECK(name_eq(met_vk_backend_name(MET_VK_BACKEND_VENUS), "venus"),
          "venus backend name");
    CHECK(name_eq(met_vk_backend_name(99u), "unknown"),
          "unknown backend name");
    CHECK(met_vk_backend_available(MET_VK_BACKEND_SOFTWARE) == 1,
          "software backend available");
    CHECK(met_vk_backend_available(MET_VK_BACKEND_VENUS) == 0,
          "venus backend unavailable (fallback)");
    CHECK(met_vk_backend_available(99u) == 0, "unknown backend unavailable");

    dmem_manager_init(&mem);
    CHECK(met_vk_create_device_ex(&vk, &mem, 11, 99u) ==
          MET_VK_ERROR_INVALID_ARGUMENT, "invalid backend rejected");
    CHECK(met_vk_create_device(&vk, &mem, 11) == MET_VK_SUCCESS,
          "default device create");
    CHECK(vk.initialized == 1 && vk.backend_requested ==
          MET_VK_BACKEND_SOFTWARE &&
          vk.backend_active == MET_VK_BACKEND_SOFTWARE,
          "default software backend fields");
    CHECK(met_vk_device_backend(&vk) == (int)MET_VK_BACKEND_SOFTWARE,
          "device backend query");

    CHECK(met_vk_create_device_ex(&vk2, &mem, 11,
                                  MET_VK_BACKEND_VENUS) == MET_VK_SUCCESS,
          "venus request falls back to software");
    CHECK(vk2.backend_requested == MET_VK_BACKEND_VENUS &&
          vk2.backend_active == MET_VK_BACKEND_SOFTWARE &&
          met_vk_device_backend(&vk2) == (int)MET_VK_BACKEND_SOFTWARE,
          "venus fallback active backend");
    CHECK(vk2.venus_capset_id == 0u && vk2.venus_ctx_id == 0u,
          "venus fallback has no context");
    CHECK(met_vk_venus_submit(&vk2, px1, 4u) ==
          MET_VK_ERROR_INVALID_DEVICE,
          "venus submit rejected on software backend");
    CHECK(met_vk_venus_submit(&vk2, px1, 0u) ==
          MET_VK_ERROR_INVALID_ARGUMENT, "venus submit empty rejected");
    CHECK(met_vk_venus_submit(&vk2, px1, MET_VK_VENUS_STREAM_MAX + 1u) ==
          MET_VK_ERROR_INVALID_ARGUMENT, "venus submit oversized rejected");

    memset(px1, 0, sizeof(px1));
    memset(px2, 0, sizeof(px2));
    memset(&info, 0, sizeof(info));
    info.width = 8;
    info.height = 4;
    info.format = DMEM_FMT_RGB;
    info.domain_mask = DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU;
    info.pixels = px1;
    CHECK(met_vk_create_buffer(&vk, &info, &b1) == MET_VK_SUCCESS &&
          b1.mem_id != 0u, "buffer 1 create");
    info.pixels = px2;
    CHECK(met_vk_create_buffer(&vk, &info, &b2) == MET_VK_SUCCESS &&
          b2.mem_id != 0u, "buffer 2 create");

    CHECK(met_vk_buffer_fill(&vk, &b1, 0u, 128u, 0x11223344u) ==
          MET_VK_SUCCESS, "software fill");
    for (i = 0; i < 32; i++)
        CHECK(px1[i] == 0x11223344u, "software fill pixels");
    CHECK(met_vk_buffer_copy(&vk, &b2, 0u, &b1, 0u, 128u) ==
          MET_VK_SUCCESS, "software copy");
    CHECK(memcmp(px1, px2, sizeof(px1)) == 0, "software copy pixels");
    CHECK(met_vk_buffer_fill(&vk, &b1, 5000u, 16u, 0u) ==
          MET_VK_ERROR_INVALID_ARGUMENT, "fill out of bounds rejected");
    CHECK(met_vk_buffer_copy(&vk, &b2, 0u, &b1, 0u, 5000u) ==
          MET_VK_ERROR_INVALID_ARGUMENT, "copy out of bounds rejected");

    CHECK(met_vk_destroy_buffer(&vk, &b1) == MET_VK_SUCCESS &&
          b1.mem_id == 0u, "buffer 1 destroy");
    CHECK(met_vk_destroy_buffer(&vk, &b2) == MET_VK_SUCCESS &&
          b2.mem_id == 0u, "buffer 2 destroy");
    met_vk_destroy_device(&vk2);
    met_vk_destroy_device(&vk);
    CHECK(vk.initialized == 0 && met_vk_device_backend(&vk) == 0,
          "device destroyed");

    printf("METEORIT VULKAN TEST: PASS\n");
    return 0;
}
