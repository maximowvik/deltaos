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

static uint32_t g_present_calls;
static uint32_t g_present_color;
static uint32_t g_present_frame;

static int test_present_cb(void *user, const void *pixels, uint32_t w,
                           uint32_t h, uint32_t pitch, uint32_t frame)
{
    const uint8_t *p = (const uint8_t *)pixels;
    (void)user;
    g_present_calls++;
    g_present_frame = frame;
    if (!p || w == 0u || h == 0u || pitch < w * 4u)
        return -1;
    g_present_color = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                      ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    return 0;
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

    /* L2.2: Venus stream codec + программное исполнение команд потока. */
    {
        uint8_t sbuf[128];
        uint32_t len = 0u, off = 0u;
        uint32_t args[4] = { 0x11223344u, 7u, 9u, 11u };
        met_vk_venus_view_t view;
        CHECK(met_vk_venus_stream_emit(sbuf, sizeof(sbuf), &len,
                                       MET_VK_VENUS_CMD_NOP, 0u, args, 4u) == 1,
              "venus codec emit");
        CHECK(len == MET_VK_VENUS_HDR_SIZE + 16u, "venus codec length");
        CHECK(met_vk_venus_stream_parse(sbuf, len, &off, &view) == 1 &&
              view.opcode == MET_VK_VENUS_CMD_NOP && view.dwords == 4u &&
              met_vk_venus_get32(view.payload, 0u) == 0x11223344u,
              "venus codec parse payload");
        CHECK(met_vk_venus_stream_parse(sbuf, len, &off, &view) == 0,
              "venus codec end");
        off = 0u;
        sbuf[0] = 0u;
        CHECK(met_vk_venus_stream_parse(sbuf, len, &off, &view) == -1,
              "venus codec bad magic");
    }
    CHECK(met_vk_venus_reset(&vk) == MET_VK_SUCCESS, "venus stream reset");
    CHECK(met_vk_venus_emit_fill(&vk, b1.mem_id, 0u, 128u, 0x55667788u) ==
          MET_VK_SUCCESS, "venus emit fill");
    CHECK(met_vk_venus_emit_copy(&vk, b2.mem_id, 0u, b1.mem_id, 0u, 128u) ==
          MET_VK_SUCCESS, "venus emit copy");
    CHECK(met_vk_venus_emit_dispatch(&vk, b1.mem_id, 1u, 1u, 1u) ==
          MET_VK_SUCCESS, "venus emit dispatch");
    CHECK(met_vk_venus_emit_present(&vk, b1.mem_id, 8u, 4u) ==
          MET_VK_SUCCESS, "venus emit present");
    CHECK(met_vk_venus_exec(&vk, 0u, 0u, 0) == MET_VK_SUCCESS,
          "venus exec software backend");
    for (i = 0; i < 32; i++)
        CHECK(px1[i] == 0x55667788u && px2[i] == 0x55667788u,
              "venus software fill/copy pixels");
    CHECK(vk.venus_submits == 1u && vk.venus_presents == 1u,
          "venus exec submit/present counters");

    /* L2.2: syncobj timeline. */
    {
        uint32_t sync_id = 0u;
        CHECK(met_vk_syncobj_create(&vk, &sync_id) == MET_VK_SUCCESS &&
              sync_id != 0u, "syncobj create");
        CHECK(met_vk_syncobj_wait(&vk, sync_id, 1u, 0u) ==
              MET_VK_ERROR_BUSY, "syncobj wait unsignaled");
        CHECK(met_vk_syncobj_signal(&vk, sync_id, 3u) == MET_VK_SUCCESS,
              "syncobj signal");
        CHECK(met_vk_syncobj_wait(&vk, sync_id, 3u, 0u) == MET_VK_SUCCESS,
              "syncobj wait signaled");
        CHECK(met_vk_syncobj_destroy(&vk, sync_id) == MET_VK_SUCCESS,
              "syncobj destroy");
        CHECK(met_vk_syncobj_wait(&vk, sync_id, 3u, 0u) ==
              MET_VK_ERROR_INVALID_ARGUMENT, "syncobj destroyed rejected");
    }

    /* L2.2: WSI surface/swapchain (present callback). */
    {
        met_vk_surface_t surf;
        met_vk_swapchain_t sc;
        uint32_t idx = 0u;
        g_present_calls = 0u;
        g_present_frame = 999u;
        CHECK(met_vk_surface_create(&surf, 8u, 4u, test_present_cb, 0) ==
              MET_VK_SUCCESS, "surface create");
        CHECK(met_vk_swapchain_create(&vk, &sc, &surf, 2u, DMEM_FMT_RGB) ==
              MET_VK_SUCCESS && sc.image_count == 2u,
              "swapchain create");
        CHECK(met_vk_swapchain_acquire_next_image(&sc, &idx) ==
              MET_VK_SUCCESS && idx == 0u, "swapchain acquire");
        CHECK(met_vk_buffer_fill(&vk, &sc.images[idx], 0u, 8u * 4u * 4u,
                                 0x00AA5533u) == MET_VK_SUCCESS,
              "swapchain image fill");
        CHECK(met_vk_swapchain_present(&vk, &sc, idx) == MET_VK_SUCCESS,
              "swapchain present");
        CHECK(g_present_calls == 1u && g_present_frame == 0u &&
              g_present_color == 0x00AA5533u, "present callback args");
        CHECK(met_vk_swapchain_acquire_next_image(&sc, &idx) ==
              MET_VK_SUCCESS && idx == 1u, "swapchain next image");
        met_vk_swapchain_destroy(&vk, &sc);
        met_vk_surface_destroy(&surf);
        CHECK(sc.initialized == 0 && surf.initialized == 0,
              "swapchain/surface destroyed");
    }

    /* L2.2: минимальный ICD/loader слой. */
    {
        uint32_t inst = 0u, count = 0u, ids[2] = { 9u, 9u };
        met_vk_device_t *icd_dev = 0;
        CHECK(met_vk_icd_create_instance(1u, &inst) == MET_VK_ICD_SUCCESS &&
              inst != 0u, "icd create instance");
        CHECK(met_vk_icd_enumerate_physical_devices(inst, &count, ids) ==
              MET_VK_ICD_SUCCESS && count == 1u, "icd enumerate count");
        CHECK(met_vk_icd_enumerate_physical_devices(inst, &count, ids) ==
              MET_VK_ICD_SUCCESS && count == 1u && ids[0] == 0u,
              "icd enumerate ids");
        CHECK(met_vk_icd_create_device(0u, MET_VK_BACKEND_SOFTWARE, 11,
                                       &icd_dev) == MET_VK_ICD_SUCCESS &&
              icd_dev && met_vk_device_backend(icd_dev) ==
              (int)MET_VK_BACKEND_SOFTWARE, "icd create device");
        CHECK(met_vk_icd_get_proc_addr(inst,
                                       "met_vk_icd_create_instance") != 0,
              "icd proc addr known");
        CHECK(met_vk_icd_get_proc_addr(inst, "no_such_proc") == 0,
              "icd proc addr unknown");
        met_vk_icd_destroy_device(icd_dev);
        CHECK(met_vk_icd_destroy_instance(inst) == MET_VK_ICD_SUCCESS,
              "icd destroy instance");
    }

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
