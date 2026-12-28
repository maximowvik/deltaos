#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "drivers/gpu/gpu_driver.h"
#include "drivers/gpu/gpu_plane.h"
#include "drivers/gpu/delta_fmt.h"
#include "drivers/gpu/drm-kms/vram_alloc.h"
#include "kernel/drm_rpc.h"
#include "kernel/drm_ring.h"
#include "kernel/gpu3d_rpc.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int dummy_modeset(uint32_t w, uint32_t h, uint32_t bpp)
{
    (void)w; (void)h; (void)bpp;
    return 0;
}
static int dummy_flip(uint32_t id, uint32_t flags)
{
    (void)id; (void)flags;
    return 0;
}
static int dummy_fb_create(uint32_t w, uint32_t h, uint32_t fmt,
                           uint32_t flags, uint32_t *id_out)
{
    (void)w; (void)h; (void)fmt; (void)flags;
    if (id_out)
        *id_out = 1u;
    return 0;
}
static int dummy_fb_destroy(uint32_t id) { (void)id; return 0; }
static int dummy_event_poll(void *out) { (void)out; return 0; }

static const gpu_driver_ops_t dummy_ops = {
    GPU_DRIVER_OPS_ABI_VERSION,
    dummy_modeset,
    dummy_flip,
    dummy_fb_create,
    dummy_fb_destroy,
    dummy_event_poll,
    0, 0, 0,
    0, 0, 0
};

static int test_contract(void)
{
    gpu_driver_desc_t good = {
        GPU_DRIVER_ABI_VERSION, "qemu-vga", "1.0.0", "drm_kms",
        0x1234u, 0x1111u, 1280u, 1024u,
        GPU_DRIVER_CAP_MODESET | GPU_DRIVER_CAP_PAGE_FLIP |
        GPU_DRIVER_CAP_MAP_FB | GPU_DRIVER_CAP_LEASE |
        GPU_DRIVER_CAP_FENCE | GPU_DRIVER_CAP_MMIO |
        GPU_DRIVER_CAP_VBE | GPU_DRIVER_CAP_ACCEL2D |
        GPU_DRIVER_CAP_CURSOR_PLANE | GPU_DRIVER_CAP_OVERLAY_PLANE |
        GPU_DRIVER_CAP_HW_CURSOR | GPU_DRIVER_CAP_VBLANK,
        &dummy_ops
    };
    gpu_driver_desc_t bad;
    gpu_driver_ops_t ops;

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
    CHECK(DRM_CAP_CURSOR_PLANE != 0u && DRM_CAP_OVERLAY_PLANE != 0u &&
          DRM_CAP_HW_CURSOR != 0u && DRM_CAP_VBLANK != 0u,
          "DRM plane/cursor/vblank caps defined");
    CHECK(DRM_PLANE_COUNT ==
          (DRM_PLANE_OVERLAY + DRM_PLANE_OVERLAY_MAX) &&
          DRM_PLANE_PRIMARY == 0u &&
          DRM_PLANE_CURSOR == 1u && DRM_PLANE_OVERLAY == 2u &&
          DRM_PLANE_OVERLAY_MAX >= 1u,
          "DRM plane ids");
    CHECK(DRM_FB_CURSOR != 0u && DRM_FB_CURSOR != DRM_FB_SCANOUT &&
          DRM_FB_OVERLAY != 0u && DRM_FB_OVERLAY != DRM_FB_CURSOR,
          "DRM cursor/overlay BO flags");
    CHECK(gpu_driver_has_cap(&good, GPU_DRIVER_CAP_ACCEL2D) &&
          gpu_driver_has_cap(&good, GPU_DRIVER_CAP_CURSOR_PLANE) &&
          gpu_driver_has_cap(&good, GPU_DRIVER_CAP_VBLANK),
          "GPU 2D/cursor/vblank caps present");
    CHECK((GPU_DRIVER_CAP_ALL & GPU_DRIVER_CAP_CURSOR_PLANE) != 0u &&
          (GPU_DRIVER_CAP_ALL & GPU_DRIVER_CAP_VBLANK) != 0u,
          "new GPU caps part of capability mask");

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
    bad = good;
    bad.ops = 0;
    CHECK(!gpu_driver_desc_valid(&bad), "descriptor without ops rejected");
    CHECK(gpu_driver_has_cap(&good, GPU_DRIVER_CAP_VIRTIO) == 0,
          "missing virtio cap reported false");
    CHECK(GPU_VBE_INDEX_PORT == 0x1CEu && GPU_VBE_DATA_PORT == 0x1CFu,
          "shared VBE ports");

    /* 8.3.7: vtable операций */
    memset(&ops, 0, sizeof(ops));
    CHECK(!gpu_driver_ops_valid(&ops), "empty ops rejected");
    ops.abi_version = GPU_DRIVER_OPS_ABI_VERSION;
    ops.modeset = dummy_modeset;
    ops.flip = dummy_flip;
    ops.fb_create = dummy_fb_create;
    ops.fb_destroy = dummy_fb_destroy;
    ops.event_poll = dummy_event_poll;
    CHECK(gpu_driver_ops_valid(&ops), "complete ops accepted");
    ops.flip = 0;
    CHECK(!gpu_driver_ops_valid(&ops), "ops without flip rejected");
    return 0;
}

static int test_formats(void)
{
    uint8_t r, g, b, a;

    CHECK(delta_fmt_valid(DELTA_FMT_XRGB8888_LE), "xrgb valid");
    CHECK(delta_fmt_valid(DELTA_FMT_XBGR8888_LE), "xbgr valid");
    CHECK(delta_fmt_valid(DELTA_FMT_ARGB8888_LE), "argb valid");
    CHECK(delta_fmt_valid(DELTA_FMT_RGB565_LE), "rgb565 valid");
    CHECK(!delta_fmt_valid(99u), "unknown format rejected");
    CHECK(delta_fmt_bytes_per_px(DELTA_FMT_XRGB8888_LE) == 4u,
          "xrgb bytes/px");
    CHECK(delta_fmt_bytes_per_px(DELTA_FMT_RGB565_LE) == 2u,
          "rgb565 bytes/px");
    CHECK(delta_fmt_bpp(DELTA_FMT_ARGB8888_LE) == 32u, "argb bpp");
    CHECK(DELTA_FMT_XRGB8888_LE == 0u && DELTA_FMT_XBGR8888_LE == 1u,
          "format values stay compatible with FB_FORMAT_*");
    CHECK(DELTA_PIXEL_FORMAT_RGB565_LE == DELTA_FMT_RGB565_LE,
          "canonical alias");

    CHECK(delta_fmt_pack(DELTA_FMT_XRGB8888_LE, 0x12, 0x34, 0x56, 0xFF) ==
          0x00123456u, "xrgb pack");
    CHECK(delta_fmt_pack(DELTA_FMT_XBGR8888_LE, 0x12, 0x34, 0x56, 0xFF) ==
          0x00563412u, "xbgr pack");
    CHECK(delta_fmt_pack(DELTA_FMT_ARGB8888_LE, 0x12, 0x34, 0x56, 0xAB) ==
          0xAB123456u, "argb pack");
    CHECK(delta_fmt_pack(DELTA_FMT_RGB565_LE, 0xFF, 0x00, 0x00, 0xFF) ==
          0xF800u, "rgb565 red");
    CHECK(delta_fmt_pack(DELTA_FMT_RGB565_LE, 0x00, 0xFF, 0x00, 0xFF) ==
          0x07E0u, "rgb565 green");
    CHECK(delta_fmt_pack(DELTA_FMT_RGB565_LE, 0x00, 0x00, 0xFF, 0xFF) ==
          0x001Fu, "rgb565 blue");

    delta_fmt_unpack(DELTA_FMT_XRGB8888_LE, 0x00123456u, &r, &g, &b, &a);
    CHECK(r == 0x12 && g == 0x34 && b == 0x56 && a == 0xFF, "xrgb unpack");
    delta_fmt_unpack(DELTA_FMT_XBGR8888_LE, 0x00563412u, &r, &g, &b, &a);
    CHECK(r == 0x12 && g == 0x34 && b == 0x56 && a == 0xFF, "xbgr unpack");
    delta_fmt_unpack(DELTA_FMT_ARGB8888_LE, 0xAB123456u, &r, &g, &b, &a);
    CHECK(r == 0x12 && g == 0x34 && b == 0x56 && a == 0xAB, "argb unpack");
    delta_fmt_unpack(DELTA_FMT_RGB565_LE, 0xF800u, &r, &g, &b, &a);
    /* 5-bit max реплицируется в старшие биты: 0x1F -> 0xFF. */
    CHECK(r == 0xFF && g == 0 && b == 0 && a == 0xFF, "rgb565 unpack");
    return 0;
}

static int test_vram_allocator(void)
{
    delta_vram_alloc_t a;
    uint32_t off0 = 0, off1 = 0, off2 = 0;

    delta_vram_init(&a, 4096u);
    CHECK(delta_vram_used(&a) == 0u, "fresh allocator used=0");
    CHECK(delta_vram_alloc(&a, 1024u, 1u, &off0) == 0 && off0 == 0u,
          "alloc first block");
    CHECK(delta_vram_alloc(&a, 2048u, 1u, &off1) == 0 && off1 == 1024u,
          "alloc split block");
    CHECK(delta_vram_used(&a) == 3072u, "used accounting");
    CHECK(delta_vram_alloc(&a, 2048u, 1u, &off2) != 0, "oom rejected");
    delta_vram_free(&a, off0, 1024u);
    delta_vram_free(&a, off1, 2048u);
    CHECK(delta_vram_used(&a) == 0u, "merge adjacent free blocks");
    CHECK(delta_vram_alloc(&a, 4096u, 1u, &off2) == 0 && off2 == 0u,
          "whole merged region alloc");

    /* Выравнивание со смещением. */
    delta_vram_init(&a, 8192u);
    CHECK(delta_vram_alloc(&a, 1000u, 512u, &off0) == 0 && off0 == 0u,
          "aligned first block");
    CHECK(delta_vram_alloc(&a, 1000u, 512u, &off1) == 0 && off1 == 1024u,
          "aligned second block");
    CHECK(delta_vram_alloc(&a, 100u, 9000u, &off2) != 0,
          "alignment overflow rejected");
    return 0;
}

static int test_ring_protocol(void)
{
    drm_ring_slot_t *slot;
    drm_ring_t ring;

    CHECK(sizeof(drm_ring_t) <= DRM_RING_BYTES, "ring fits one shm page");
    CHECK(sizeof(drm_ring_t) == DRM_RING_BYTES || sizeof(drm_ring_t) < DRM_RING_BYTES,
          "ring size bounded");
    CHECK(DRM_RING_SLOTS >= 2u && DRM_RING_SLOTS <= 8u, "ring slot count");
    CHECK(DRM_RING_FREE == 0u && DRM_RING_REQUEST == 1u &&
          DRM_RING_PROCESSING == 2u && DRM_RING_DONE == 3u,
          "slot states");
    CHECK(sizeof(drm_rpc_fb_info_batch_req_t) <= DRM_RING_REQ_MAX,
          "fb batch request fits ring slot");
    CHECK(sizeof(drm_rpc_fb_info_batch_resp_t) <= DRM_RING_RESP_MAX,
          "fb batch response fits ring slot");
    CHECK(sizeof(drm_rpc_flip_batch_req_t) <= DRM_RING_REQ_MAX,
          "flip batch request fits ring slot");
    CHECK(sizeof(drm_rpc_flip_batch_resp_t) <= DRM_RING_RESP_MAX,
          "flip batch response fits ring slot");
    CHECK(DRM_RPC_MAX_BATCH >= 2u && DRM_RPC_MAX_BATCH <= 8u, "batch size");
    CHECK(drm_rpc_priority_for_op(DRM_RPC_OP_FLIP) == DRM_RPC_PRIO_HIGH,
          "flip has high priority");
    CHECK(drm_rpc_priority_for_op(DRM_RPC_OP_SYNC) == DRM_RPC_PRIO_HIGH,
          "sync has high priority");
    CHECK(drm_rpc_priority_for_op(DRM_RPC_OP_FLIP_BATCH) == DRM_RPC_PRIO_HIGH,
          "flip batch has high priority");
    CHECK(drm_rpc_priority_for_op(DRM_RPC_OP_INFO) == DRM_RPC_PRIO_NORMAL,
          "info has normal priority");
    CHECK(drm_rpc_priority_for_op(DRM_RPC_OP_MODE_GET) == DRM_RPC_PRIO_NORMAL,
          "mode_get has normal priority");
    CHECK(drm_rpc_priority_for_op(DRM_RPC_OP_FB_CREATE) == DRM_RPC_PRIO_NORMAL,
          "fb_create has normal priority");
    CHECK(drm_rpc_priority_for_op(DRM_RPC_OP_PLANE_SET) == DRM_RPC_PRIO_HIGH,
          "plane set has high priority");
    CHECK(drm_rpc_priority_for_op(DRM_RPC_OP_VBLANK_WAIT) == DRM_RPC_PRIO_HIGH,
          "vblank wait has high priority");
    memset(&ring, 0, sizeof(ring));
    ring.magic = DRM_RING_MAGIC;
    ring.slots = DRM_RING_SLOTS;
    slot = &ring.slot[0];
    slot->state = DRM_RING_DONE;
    slot->priority = DRM_RPC_PRIO_HIGH;
    slot->status = 0;
    CHECK(slot->state == DRM_RING_DONE && slot->priority == DRM_RPC_PRIO_HIGH,
          "ring slot fields writable");
    return 0;
}

static int test_planes_ops(void)
{
    uint8_t fb[16 * 16 * 4];
    uint8_t fb_rgb[4 * 4 * 4];
    uint32_t *px = (uint32_t *)fb;
    uint32_t *px_rgb = (uint32_t *)fb_rgb;
    uint32_t argb[4] = { 0xFFFF0000u, 0x8000FF00u, 0x00000000u, 0xFF0000FFu };
    uint32_t src[4] = { 0x00111111u, 0x00222222u,
                        0x00333333u, 0x00444444u };
    gpu_sw_cursor_t cur;
    gpu_vblank_pacer_t pacer;
    uint32_t bg = 0x00102030u;

    memset(fb, 0, sizeof(fb));
    CHECK(gpu_plane_fill(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                         2, 3, 4u, 2u, 0x00112233u) == 0, "plane fill");
    CHECK(px[3u * 16u + 2u] == 0x00112233u &&
          px[4u * 16u + 5u] == 0x00112233u,
          "plane fill pixels");
    CHECK(gpu_plane_fill(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                         -2, -1, 4u, 4u, 0x00445566u) == 0,
          "plane fill clipped negative");
    CHECK(px[0] == 0x00445566u, "plane fill clip pixel");

    CHECK(gpu_plane_copy(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                         2u, 3u, 8u, 8u, 4u, 2u) == 0, "plane copy");
    CHECK(px[8u * 16u + 8u] == 0x00112233u &&
          px[9u * 16u + 11u] == 0x00112233u, "plane copy pixels");
    px[0] = 1u; px[1] = 2u; px[2] = 3u; px[3] = 4u;
    CHECK(gpu_plane_copy(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                         0u, 0u, 1u, 0u, 3u, 1u) == 0,
          "plane copy overlap");
    CHECK(px[0] == 1u && px[1] == 1u && px[2] == 2u && px[3] == 3u,
          "plane copy overlap direction");

    memset(fb, 0, sizeof(fb));
    px[0u * 16u] = 1u;
    px[1u * 16u] = 2u;
    px[2u * 16u] = 3u;
    CHECK(gpu_plane_copy(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                         0u, 0u, 0u, 1u, 1u, 3u) == 0,
          "plane copy vertical overlap");
    CHECK(px[1u * 16u] == 1u && px[2u * 16u] == 2u && px[3u * 16u] == 3u,
          "plane copy vertical overlap direction");

    CHECK(gpu_plane_blit(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                         10u, 10u, src, 2u, 2u) == 0, "plane blit");
    CHECK(px[10u * 16u + 10u] == 0x00111111u &&
          px[11u * 16u + 11u] == 0x00444444u, "plane blit pixels");

    memset(fb_rgb, 0, sizeof(fb_rgb));
    CHECK(gpu_plane_fill(fb_rgb, 4u, 4u, 16u, GPU_PLANE_FMT_RGB,
                         0, 0, 1u, 1u, 0x00123456u) == 0,
          "plane fill RGB");
    CHECK(px_rgb[0] == 0x00563412u, "plane RGB channel order");
    {
        uint32_t one = 0x00112233u;
        CHECK(gpu_plane_blit(fb_rgb, 4u, 4u, 16u, GPU_PLANE_FMT_RGB,
                             1u, 0u, &one, 1u, 1u) == 0,
              "plane blit RGB");
        CHECK(px_rgb[1] == 0x00332211u, "plane blit RGB channel order");
    }

    memset(fb, 0, sizeof(fb));
    CHECK(gpu_plane_fill(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                         0, 0, 16u, 16u, bg) == 0, "cursor background");
    gpu_sw_cursor_reset(&cur);
    CHECK(gpu_sw_cursor_update(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                               &cur, 2, 3, 2u, 2u, 1, 1, argb) == 0,
          "cursor draw");
    CHECK(px[3u * 16u + 2u] == 0x00FF0000u, "cursor opaque pixel");
    CHECK(px[3u * 16u + 3u] ==
          gpu_plane_blend_pixel(bg, argb[1], GPU_PLANE_FMT_BGR),
          "cursor alpha blend");
    CHECK(px[4u * 16u + 2u] == bg, "cursor transparent pixel");
    CHECK(px[4u * 16u + 3u] == 0x000000FFu, "cursor blue pixel");
    CHECK(gpu_sw_cursor_update(fb, 16u, 16u, 64u, GPU_PLANE_FMT_BGR,
                               &cur, 8, 8, 2u, 2u, 0, 0, argb) == 0,
          "cursor move");
    CHECK(px[3u * 16u + 2u] == bg && px[3u * 16u + 3u] == bg,
          "cursor old position restored");
    CHECK(px[8u * 16u + 8u] == 0x00FF0000u, "cursor new position");
    CHECK(gpu_sw_cursor_restore(fb, 16u, 16u, 64u, &cur) == 0,
          "cursor hide");
    CHECK(px[8u * 16u + 8u] == bg, "cursor hide restores background");

    gpu_vblank_init(&pacer, 60u);
    CHECK(pacer.period_ms == 16u, "vblank 60Hz period");
    gpu_vblank_mark(&pacer, 100u);
    CHECK(gpu_vblank_next_ms(&pacer, 100u) == 116u, "vblank next deadline");
    CHECK(gpu_vblank_next_ms(&pacer, 120u) == 120u, "vblank overdue deadline");
    gpu_vblank_init(&pacer, 0u);
    CHECK(pacer.period_ms == 16u, "vblank default period");
    return 0;
}

static int test_gpu3d_rpc(void)
{
    CHECK(sizeof(gpu3d_info_t) <= GPU3D_RPC_RESP_DATA_MAX,
          "gpu3d_info_t fits RPC response data");
    CHECK(sizeof(gpu3d_rpc_request_t) <= GPU3D_RPC_MSG_MAX,
          "gpu3d_rpc_request_t fits IPC message");
    CHECK(sizeof(gpu3d_rpc_response_t) <= GPU3D_RPC_MSG_MAX,
          "gpu3d_rpc_response_t fits IPC message");
    CHECK(GPU3D_SHM_MODE_2D == 0u && GPU3D_SHM_MODE_3D == 1u &&
          GPU3D_SHM_MODE_BLOB == 2u, "shm import modes");
    CHECK(GPU3D_RPC_OP_CREATE_SHM == 17u &&
          GPU3D_RPC_OP_SUBMIT_SHM == 18u &&
          GPU3D_RPC_OP_FENCE_WAIT == 19u, "zero-copy RPC op ids");
    return 0;
}

int main(void)
{
    if (test_contract() != 0)
        return 1;
    if (test_formats() != 0)
        return 1;
    if (test_vram_allocator() != 0)
        return 1;
    if (test_ring_protocol() != 0)
        return 1;
    if (test_planes_ops() != 0)
        return 1;
    if (test_gpu3d_rpc() != 0)
        return 1;
    printf("GPU CONTRACT TEST: PASS\n");
    return 0;
}
