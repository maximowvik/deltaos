#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

#include "drivers/gpu/vboxvideo/svga3.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

int main(void)
{
    uint32_t payload = 0u;

    CHECK(SVGA3_PCI_VENDOR == 0x15ADu && SVGA3_PCI_DEVICE == 0x0405u,
          "VMware SVGA II PCI ids");
    CHECK(SVGA3_ID_3 == 0x90000003u && SVGA3_ID_2 == 0x90000002u,
          "SVGA protocol ids");
    CHECK(SVGA3_REG_ID == 0u && SVGA3_REG_CAPABILITIES == 17u &&
          SVGA3_REG_MEM_SIZE == 19u && SVGA3_REG_CONFIG_DONE == 20u &&
          SVGA3_REG_SYNC == 21u && SVGA3_REG_FIFO_CAPS == 68u,
          "SVGA register indices");
    CHECK(SVGA3_REG_FIFO_CAPS == 68u || SVGA3_FIFO_CAP_FENCE == 1u,
          "FIFO capability constants");
    CHECK(SVGA3_FIFO_MIN == 0u && SVGA3_FIFO_NEXT_CMD == 2u &&
          SVGA3_FIFO_STOP == 3u && SVGA3_FIFO_CAPABILITIES == 4u &&
          SVGA3_FIFO_RESERVED == 14u && SVGA3_FIFO_BUSY == 290u,
          "FIFO register indices");
    CHECK(SVGA3_FIFO_CAP_FENCE == 1u && SVGA3_FIFO_CAP_RESERVE == 0x40u &&
          SVGA3_FIFO_CAP_3D_HWVERSION_REVISED == 0x100u,
          "FIFO capability bits");

    CHECK(sizeof(svga3_fifo_update_t) == 20u &&
          offsetof(svga3_fifo_update_t, width) == 12u &&
          offsetof(svga3_fifo_update_t, height) == 16u,
          "SVGA_CMD_UPDATE layout");
    CHECK(sizeof(svga3_fifo_rect_copy_t) == 28u &&
          offsetof(svga3_fifo_rect_copy_t, destY) == 16u,
          "SVGA_CMD_RECT_COPY layout");
    CHECK(sizeof(svga3_fifo_fence_t) == 8u, "SVGA_CMD_FENCE layout");
    CHECK(sizeof(svga3_cmd_header_t) == 8u &&
          offsetof(svga3_cmd_header_t, size) == 4u,
          "SVGA3D command header layout");
    CHECK(sizeof(svga3_cmd_define_context_t) == 4u &&
          sizeof(svga3_cmd_destroy_context_t) == 4u,
          "SVGA3D context command layout");
    CHECK(sizeof(svga3_cmd_define_surface_t) == 36u &&
          sizeof(svga3_cmd_define_surface_v2_t) == 44u &&
          sizeof(svga3_cmd_destroy_surface_t) == 4u,
          "SVGA3D surface command layout");
    CHECK(sizeof(svga3_cmd_clear_t) == 20u &&
          offsetof(svga3_cmd_clear_t, depth) == 12u,
          "SVGA3D clear command layout");
    CHECK(sizeof(svga3_copy_box_t) == 36u &&
          sizeof(svga3_guest_image_t) == 12u &&
          sizeof(svga3_surface_image_id_t) == 12u &&
          sizeof(svga3_cmd_surface_dma_t) == 28u,
          "SVGA3D surface DMA layout");
    CHECK(sizeof(svga3_cmd_blit_surface_to_screen_t) == 48u &&
          sizeof(svga3_signed_rect_t) == 16u &&
          sizeof(svga3_rect_t) == 16u &&
          sizeof(svga3_copy_rect_t) == 24u,
          "SVGA3D present/blit layout");

    CHECK(SVGA3_3D_CMD_SURFACE_DEFINE == 1040u &&
          SVGA3_3D_CMD_SURFACE_DMA == 1044u &&
          SVGA3_3D_CMD_CONTEXT_DEFINE == 1045u &&
          SVGA3_3D_CMD_CLEAR == 1057u &&
          SVGA3_3D_CMD_PRESENT == 1058u &&
          SVGA3_3D_CMD_BLIT_SURFACE_TO_SCREEN == 1069u,
          "SVGA3D command ids");
    CHECK(SVGA3_CMD_UPDATE == 1u && SVGA3_CMD_RECT_COPY == 3u &&
          SVGA3_CMD_FENCE == 30u && SVGA3_CMD_DEFINE_GMRFB == 36u,
          "SVGA legacy FIFO command ids");
    CHECK(SVGA3_CAP_RECT_COPY == 0x2u && SVGA3_CAP_3D == 0x4000u &&
          SVGA3_CAP_EXTENDED_FIFO == 0x8000u,
          "SVGA capability bits");
    CHECK(SVGA3_GMR_FRAMEBUFFER == 0xFFFFFFFEu,
          "framebuffer GMR id");

    CHECK(svga3_3d_cmd_valid(SVGA3_3D_CMD_CONTEXT_DEFINE, 4u, &payload),
          "valid context define command");
    CHECK(svga3_3d_cmd_valid(SVGA3_3D_CMD_CLEAR, 20u, &payload),
          "valid clear command");
    CHECK(!svga3_3d_cmd_valid(0u, 4u, &payload),
          "invalid command id rejected");
    CHECK(!svga3_3d_cmd_valid(SVGA3_3D_CMD_CLEAR, 3u, &payload),
          "unaligned command length rejected");
    CHECK(!svga3_3d_cmd_valid(SVGA3_3D_CMD_CLEAR, 4u, NULL),
          "NULL payload rejected");
    CHECK(svga3_3d_cmd_valid(SVGA3_3D_CMD_CLEAR, 0u, NULL),
          "empty payload allowed");
    CHECK(!svga3_3d_cmd_valid(SVGA3_3D_CMD_CLEAR, 65540u, &payload),
          "oversized command rejected");

    puts("SVGA3 PROTOCOL TEST: PASS");
    return 0;
}
