#ifndef DELTA_VBOXVIDEO_SVGA3_H
#define DELTA_VBOXVIDEO_SVGA3_H

#include <stdint.h>

/* Минимальный набор определений VMware SVGA II / SVGA3 (L2.3).
 * Имена и layout соответствуют публичному интерфейсу VMware SVGA
 * (svga_reg.h / svga3d_cmd.h, MIT) и используются для FIFO-транспорта
 * в VirtualBox VMSVGA (15AD:0405). */

#define SVGA3_PCI_VENDOR              0x15ADu
#define SVGA3_PCI_DEVICE              0x0405u

#define SVGA3_ID_3                    0x90000003u
#define SVGA3_ID_2                    0x90000002u
#define SVGA3_ID_1                    0x90000001u
#define SVGA3_ID_0                    0x90000000u

#define SVGA3_IO_INDEX_PORT           0x0u
#define SVGA3_IO_VALUE_PORT           0x1u
#define SVGA3_IO_IRQSTATUS_PORT       0x8u

/* Register indices. */
#define SVGA3_REG_ID                  0u
#define SVGA3_REG_ENABLE              1u
#define SVGA3_REG_WIDTH               2u
#define SVGA3_REG_HEIGHT              3u
#define SVGA3_REG_MAX_WIDTH           4u
#define SVGA3_REG_MAX_HEIGHT          5u
#define SVGA3_REG_DEPTH               6u
#define SVGA3_REG_BITS_PER_PIXEL      7u
#define SVGA3_REG_PSEUDOCOLOR         8u
#define SVGA3_REG_RED_MASK            9u
#define SVGA3_REG_GREEN_MASK          10u
#define SVGA3_REG_BLUE_MASK           11u
#define SVGA3_REG_BYTES_PER_LINE      12u
#define SVGA3_REG_FB_START            13u
#define SVGA3_REG_FB_OFFSET           14u
#define SVGA3_REG_VRAM_SIZE           15u
#define SVGA3_REG_FB_SIZE             16u
#define SVGA3_REG_CAPABILITIES        17u
#define SVGA3_REG_MEM_START           18u
#define SVGA3_REG_MEM_SIZE            19u
#define SVGA3_REG_CONFIG_DONE         20u
#define SVGA3_REG_SYNC                21u
#define SVGA3_REG_BUSY                22u
#define SVGA3_REG_GUEST_ID            23u
#define SVGA3_REG_CURSOR_ID           24u
#define SVGA3_REG_CURSOR_X            25u
#define SVGA3_REG_CURSOR_Y            26u
#define SVGA3_REG_CURSOR_ON           27u
#define SVGA3_REG_HOST_BITS_PER_PIXEL 28u
#define SVGA3_REG_SCRATCH_SIZE        29u
#define SVGA3_REG_MEM_REGS            30u
#define SVGA3_REG_PITCHLOCK           32u
#define SVGA3_REG_GMR_ID              41u
#define SVGA3_REG_GMR_DESCRIPTOR      42u
#define SVGA3_REG_GMR_MAX_IDS         43u
#define SVGA3_REG_GMR_MAX_DESCRIPTOR_LENGTH 44u
#define SVGA3_REG_MEMORY_SIZE         47u
#define SVGA3_REG_FIFO_CAPS           68u
#define SVGA3_REG_FENCE               69u
#define SVGA3_REG_TOP                 85u

#define SVGA3_ENABLE_DISABLE          0u
#define SVGA3_ENABLE_ENABLE           1u
#define SVGA3_ENABLE_HIDE             2u

#define SVGA3_CAP_RECT_COPY           0x00000002u
#define SVGA3_CAP_CURSOR              0x00000020u
#define SVGA3_CAP_CURSOR_BYPASS       0x00000040u
#define SVGA3_CAP_CURSOR_BYPASS_2     0x00000080u
#define SVGA3_CAP_8BIT_EMULATION      0x00000100u
#define SVGA3_CAP_ALPHA_CURSOR        0x00000200u
#define SVGA3_CAP_3D                  0x00004000u
#define SVGA3_CAP_EXTENDED_FIFO       0x00008000u
#define SVGA3_CAP_MULTIMON            0x00010000u
#define SVGA3_CAP_PITCHLOCK           0x00020000u
#define SVGA3_CAP_GMR                 0x00100000u
#define SVGA3_CAP_GMR2                0x00400000u
#define SVGA3_CAP_SCREEN_OBJECT_2     0x00800000u
#define SVGA3_CAP_COMMAND_BUFFERS     0x01000000u
#define SVGA3_CAP_GBOBJECTS           0x08000000u

/* FIFO register indices (dword offsets from start of FIFO BAR). */
#define SVGA3_FIFO_MIN                0u
#define SVGA3_FIFO_MAX                1u
#define SVGA3_FIFO_NEXT_CMD           2u
#define SVGA3_FIFO_STOP               3u
#define SVGA3_FIFO_CAPABILITIES       4u
#define SVGA3_FIFO_FLAGS              5u
#define SVGA3_FIFO_FENCE              6u
#define SVGA3_FIFO_3D_HWVERSION       7u
#define SVGA3_FIFO_PITCHLOCK          8u
#define SVGA3_FIFO_CURSOR_ON          9u
#define SVGA3_FIFO_CURSOR_X           10u
#define SVGA3_FIFO_CURSOR_Y           11u
#define SVGA3_FIFO_RESERVED           14u
#define SVGA3_FIFO_3D_HWVERSION_REVISED 17u
#define SVGA3_FIFO_GUEST_3D_HWVERSION 288u
#define SVGA3_FIFO_FENCE_GOAL         289u
#define SVGA3_FIFO_BUSY               290u
#define SVGA3_FIFO_NUM_REGS           291u

#define SVGA3_FIFO_CAP_FENCE          0x00000001u
#define SVGA3_FIFO_CAP_RESERVE        0x00000040u
#define SVGA3_FIFO_CAP_GMR2           0x00000100u
#define SVGA3_FIFO_CAP_3D_HWVERSION_REVISED SVGA3_FIFO_CAP_GMR2

#define SVGA3_SYNC_GENERIC            1u
#define SVGA3_SYNC_FIFOFULL           2u

#define SVGA3_GMR_FRAMEBUFFER         0xFFFFFFFEu
#define SVGA3_GMR_NULL                0xFFFFFFFFu

/* Legacy FIFO command ids. */
#define SVGA3_CMD_UPDATE              1u
#define SVGA3_CMD_RECT_COPY           3u
#define SVGA3_CMD_RECT_ROP_COPY       14u
#define SVGA3_CMD_DEFINE_CURSOR       19u
#define SVGA3_CMD_DEFINE_ALPHA_CURSOR 22u
#define SVGA3_CURSOR_ON_HIDE          0u
#define SVGA3_CURSOR_ON_SHOW          1u
#define SVGA3_CMD_FENCE               30u
#define SVGA3_CMD_DEFINE_GMRFB        36u
#define SVGA3_CMD_BLIT_GMRFB_TO_SCREEN 37u
#define SVGA3_CMD_DEFINE_GMR2         41u
#define SVGA3_CMD_REMAP_GMR2          42u
#define SVGA3_CMD_NOP                 45u

/* SVGA3D command ids. */
#define SVGA3_3D_CMD_BASE             1040u
#define SVGA3_3D_CMD_SURFACE_DEFINE   1040u
#define SVGA3_3D_CMD_SURFACE_DESTROY  1041u
#define SVGA3_3D_CMD_SURFACE_COPY     1042u
#define SVGA3_3D_CMD_SURFACE_STRETCHBLT 1043u
#define SVGA3_3D_CMD_SURFACE_DMA      1044u
#define SVGA3_3D_CMD_CONTEXT_DEFINE   1045u
#define SVGA3_3D_CMD_CONTEXT_DESTROY  1046u
#define SVGA3_3D_CMD_CLEAR            1057u
#define SVGA3_3D_CMD_PRESENT          1058u
#define SVGA3_3D_CMD_BLIT_SURFACE_TO_SCREEN 1069u
#define SVGA3_3D_CMD_SURFACE_DEFINE_V2 1070u
#define SVGA3_3D_CMD_NOP              1119u
#define SVGA3_3D_CMD_MAX              1303u

#define SVGA3_3D_FORMAT_X8R8G8B8      1u
#define SVGA3_3D_FORMAT_A8R8G8B8      2u
#define SVGA3_3D_FACE_POSX            0u
#define SVGA3_3D_MAX_SURFACE_FACES    6u
#define SVGA3_3D_CLEAR_COLOR          0x1u
#define SVGA3_3D_TRANSFER_WRITE_HOST_VRAM 1u
#define SVGA3_3D_TRANSFER_READ_HOST_VRAM  2u
#define SVGA3_ID_INVALID              0xFFFFFFFFu

typedef struct __attribute__((packed)) {
    uint32_t cmd;
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
} svga3_fifo_update_t;

typedef struct __attribute__((packed)) {
    uint32_t cmd;
    uint32_t srcX;
    uint32_t srcY;
    uint32_t destX;
    uint32_t destY;
    uint32_t width;
    uint32_t height;
} svga3_fifo_rect_copy_t;

typedef struct __attribute__((packed)) {
    uint32_t cmd;
    uint32_t fence;
} svga3_fifo_fence_t;

typedef struct __attribute__((packed)) {
    uint32_t gmrId;
    uint32_t offset;
    uint32_t pitch;
} svga3_guest_image_t;

typedef struct __attribute__((packed)) {
    uint32_t sid;
    uint32_t face;
    uint32_t mipmap;
} svga3_surface_image_id_t;

typedef struct __attribute__((packed)) {
    uint32_t sid;
    uint32_t flags;
    uint32_t format;
    struct __attribute__((packed)) {
        uint32_t numMipLevels;
    } face[SVGA3_3D_MAX_SURFACE_FACES];
} svga3_cmd_define_surface_t;

typedef struct __attribute__((packed)) {
    uint32_t sid;
    uint32_t flags;
    uint32_t format;
    struct __attribute__((packed)) {
        uint32_t numMipLevels;
    } face[SVGA3_3D_MAX_SURFACE_FACES];
    uint32_t multisampleCount;
    uint32_t autogenFilter;
} svga3_cmd_define_surface_v2_t;

typedef struct __attribute__((packed)) {
    uint32_t sid;
} svga3_cmd_destroy_surface_t;

typedef struct __attribute__((packed)) {
    uint32_t cid;
} svga3_cmd_define_context_t;

typedef struct __attribute__((packed)) {
    uint32_t cid;
} svga3_cmd_destroy_context_t;

typedef struct __attribute__((packed)) {
    uint32_t cid;
    uint32_t clearFlag;
    uint32_t color;
    float depth;
    uint32_t stencil;
} svga3_cmd_clear_t;

typedef struct __attribute__((packed)) {
    uint32_t cid;
    uint32_t primitiveCount;
    uint32_t startVertexLocation;
    uint8_t primitiveType;
    uint8_t padding[3];
} svga3_cmd_draw_t;

typedef struct __attribute__((packed)) {
    uint32_t sid;
} svga3_cmd_present_t;

typedef struct __attribute__((packed)) {
    uint32_t x;
    uint32_t y;
    uint32_t z;
    uint32_t w;
    uint32_t h;
    uint32_t d;
    uint32_t srcx;
    uint32_t srcy;
    uint32_t srcz;
} svga3_copy_box_t;

typedef struct __attribute__((packed)) {
    svga3_copy_box_t box;
    svga3_guest_image_t guest;
    svga3_surface_image_id_t host;
    uint32_t transfer;
} svga3_surface_transfer_t;

typedef struct __attribute__((packed)) {
    uint32_t id;
    uint32_t size;
} svga3_cmd_header_t;

typedef struct __attribute__((packed)) {
    svga3_guest_image_t guest;
    svga3_surface_image_id_t host;
    uint32_t transfer;
} svga3_cmd_surface_dma_t;

typedef struct __attribute__((packed)) {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} svga3_signed_rect_t;

typedef struct __attribute__((packed)) {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
} svga3_rect_t;

typedef struct __attribute__((packed)) {
    svga3_surface_image_id_t srcImage;
    svga3_signed_rect_t srcRect;
    uint32_t destScreenId;
    svga3_signed_rect_t destRect;
} svga3_cmd_blit_surface_to_screen_t;

typedef struct __attribute__((packed)) {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
    uint32_t srcx;
    uint32_t srcy;
} svga3_copy_rect_t;

typedef struct {
    uint32_t id;
    uint32_t capabilities;
    uint32_t fifo_caps;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t fb_offset;
    uint32_t fb_size;
    uint32_t vram_size;
    uint32_t hwversion;
    uint32_t has_3d;
} svga3_mode_t;

static inline int svga3_3d_cmd_valid(uint32_t cmd, uint32_t len, const void *data)
{
    if (cmd < SVGA3_3D_CMD_BASE || cmd >= SVGA3_3D_CMD_MAX)
        return 0;
    if (len > 65536u || (len & 3u) != 0u)
        return 0;
    if (len != 0u && !data)
        return 0;
    return 1;
}

int svga3_init(uint32_t io_base, uint64_t fb_bar_phys, uint64_t fifo_bar_phys,
               uint32_t want_w, uint32_t want_h, svga3_mode_t *out);
int svga3_ready(void);
int svga3_has_3d(void);
const svga3_mode_t *svga3_mode(void);
int svga3_present(int32_t x, int32_t y, uint32_t w, uint32_t h);
int svga3_rect_copy(uint32_t sx, uint32_t sy, uint32_t dx, uint32_t dy,
                    uint32_t w, uint32_t h);
int svga3_submit_3d(uint32_t cmd, const void *data, uint32_t len);

/* --- SVGA3D: управление контекстом и поверхностями --- */
int svga3_3d_context_define(uint32_t cid);
int svga3_3d_context_destroy(uint32_t cid);
int svga3_3d_surface_define(uint32_t sid, uint32_t format, uint32_t flags,
                            const uint32_t num_mip_levels[SVGA3_3D_MAX_SURFACE_FACES]);
int svga3_3d_surface_define_v2(uint32_t sid, uint32_t format, uint32_t flags,
                               const uint32_t num_mip_levels[SVGA3_3D_MAX_SURFACE_FACES],
                               uint32_t multisample_count,
                               uint32_t autogen_filter);
int svga3_3d_surface_destroy(uint32_t sid);
int svga3_3d_clear(uint32_t cid, uint32_t clear_flag, uint32_t color,
                   float depth, uint32_t stencil);
int svga3_3d_present(uint32_t sid);
/* Аппаратный блит поверхности в экран (srcRect — x0,y0,x1,y1). */
int svga3_3d_blit_to_screen(uint32_t sid, uint32_t face, uint32_t mipmap,
                            int32_t sx0, int32_t sy0, int32_t sx1, int32_t sy1,
                            uint32_t dest_screen_id,
                            int32_t dx0, int32_t dy0, int32_t dx1, int32_t dy1);
int svga3_3d_surface_dma(const svga3_cmd_surface_dma_t *dma);
int svga3_3d_flush(void);

int svga3_sync(void);
int svga3_has_alpha_cursor(void);
int svga3_cursor_define(uint32_t hot_x, uint32_t hot_y, uint32_t w,
                        uint32_t h, const uint32_t *pixels,
                        uint32_t pitch_pixels);
int svga3_cursor_move(int32_t x, int32_t y);
int svga3_cursor_hide(void);

#endif /* DELTA_VBOXVIDEO_SVGA3_H */
