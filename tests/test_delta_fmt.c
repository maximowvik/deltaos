/* tests/test_delta_fmt.c — host-тест канонических форматов DeltaOS
 * (TODO 10.1.3): значения/алиасы, раскладка байт, альфа-правила,
 * pack/unpack, конверсии пикселей и строк, NV12-задел. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "drivers/gpu/delta_fmt.h"
#include "system/meteoritd/meteoritd.h"
#include "system/meteorit/delta_mem.h"

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

static void test_values_and_aliases(void)
{
    check(DELTA_FMT_XRGB8888_LE == 0u, "xrgb value");
    check(DELTA_FMT_XBGR8888_LE == 1u, "xbgr value");
    check(DELTA_FMT_ARGB8888_LE == 2u, "argb value");
    check(DELTA_FMT_RGB565_LE == 3u, "rgb565 value");
    check(DELTA_FMT_A8 == 4u, "a8 value");
    check(DELTA_FMT_RGB8 == 5u, "rgb8 value");
    check(DELTA_FMT_RGBA8888_LE == 6u, "rgba value");
    check(DELTA_FMT_NV12 == 7u, "nv12 value");
    check(DELTA_FMT_COUNT == 8u && !delta_fmt_valid(8u) &&
          !delta_fmt_valid(DELTA_FMT_INVALID), "invalid rejected");
    check(DELTA_PIXEL_FORMAT_XRGB8888_LE == DELTA_FMT_XRGB8888_LE &&
          DELTA_PIXEL_FORMAT_XBGR8888_LE == DELTA_FMT_XBGR8888_LE &&
          DELTA_PIXEL_FORMAT_ARGB8888_LE == DELTA_FMT_ARGB8888_LE &&
          DELTA_PIXEL_FORMAT_RGB565_LE == DELTA_FMT_RGB565_LE &&
          DELTA_PIXEL_FORMAT_A8 == DELTA_FMT_A8 &&
          DELTA_PIXEL_FORMAT_RGB8 == DELTA_FMT_RGB8 &&
          DELTA_PIXEL_FORMAT_RGBA8888_LE == DELTA_FMT_RGBA8888_LE &&
          DELTA_PIXEL_FORMAT_NV12 == DELTA_FMT_NV12, "pixel aliases");
    check(MD_FMT_RGB == DELTA_FMT_XRGB8888_LE &&
          MD_FMT_BGR == DELTA_FMT_XBGR8888_LE &&
          MD_FMT_ARGB == DELTA_FMT_ARGB8888_LE, "meteoritd aliases");
    check(DMEM_FMT_RGB == DELTA_FMT_XRGB8888_LE &&
          DMEM_FMT_BGR == DELTA_FMT_XBGR8888_LE &&
          DMEM_FMT_ARGB == DELTA_FMT_ARGB8888_LE &&
          DMEM_FMT_COUNT == DELTA_FMT_COUNT, "memobj aliases");
    check(DELTA_FMT_RGBA8888 == DELTA_FMT_RGBA8888_LE &&
          DELTA_FMT_YUV420SP_NV12 == DELTA_FMT_NV12, "format synonyms");
}

static void test_layout_and_alpha(void)
{
    uint8_t r, g, b, a;
    check(delta_fmt_bytes_per_px(DELTA_FMT_XRGB8888_LE) == 4u &&
          delta_fmt_bytes_per_px(DELTA_FMT_RGB565_LE) == 2u &&
          delta_fmt_bytes_per_px(DELTA_FMT_A8) == 1u &&
          delta_fmt_bytes_per_px(DELTA_FMT_RGB8) == 3u &&
          delta_fmt_bytes_per_px(DELTA_FMT_RGBA8888_LE) == 4u &&
          delta_fmt_bytes_per_px(DELTA_FMT_NV12) == 0u, "bytes per px");
    check(delta_fmt_bpp(DELTA_FMT_XRGB8888_LE) == 32u &&
          delta_fmt_bpp(DELTA_FMT_RGB565_LE) == 16u &&
          delta_fmt_bpp(DELTA_FMT_A8) == 8u &&
          delta_fmt_bpp(DELTA_FMT_RGB8) == 24u &&
          delta_fmt_bpp(DELTA_FMT_NV12) == 12u, "bpp");
    check(delta_fmt_plane_count(DELTA_FMT_NV12) == 2u &&
          delta_fmt_plane_count(DELTA_FMT_RGB565_LE) == 1u &&
          delta_fmt_plane_bytes(DELTA_FMT_NV12, 5, 3, 0) == 15u &&
          delta_fmt_plane_bytes(DELTA_FMT_NV12, 5, 3, 1) == 12u &&
          delta_fmt_plane_bytes(DELTA_FMT_NV12, 5, 3, 2) == 0u &&
          delta_fmt_plane_bytes(DELTA_FMT_RGB8, 5, 3, 0) == 45u,
          "plane bytes");

    check(delta_fmt_has_alpha(DELTA_FMT_ARGB8888_LE) &&
          delta_fmt_has_alpha(DELTA_FMT_RGBA8888_LE) &&
          delta_fmt_has_alpha(DELTA_FMT_A8) &&
          !delta_fmt_has_alpha(DELTA_FMT_XRGB8888_LE) &&
          !delta_fmt_has_alpha(DELTA_FMT_XBGR8888_LE) &&
          !delta_fmt_has_alpha(DELTA_FMT_RGB565_LE) &&
          !delta_fmt_has_alpha(DELTA_FMT_RGB8) &&
          !delta_fmt_has_alpha(DELTA_FMT_NV12), "has alpha");
    check(delta_fmt_alpha_mode(DELTA_FMT_ARGB8888_LE) ==
          DELTA_ALPHA_STRAIGHT &&
          delta_fmt_alpha_mode(DELTA_FMT_XRGB8888_LE) ==
          DELTA_ALPHA_IGNORE, "alpha mode");
    check(delta_fmt_alpha_mode_ex(DELTA_FMT_ARGB8888_LE,
          DELTA_ALPHA_FLAG_PREMULTIPLIED) == DELTA_ALPHA_PREMULTIPLIED &&
          delta_fmt_alpha_mode_ex(DELTA_FMT_XRGB8888_LE,
          DELTA_ALPHA_FLAG_PREMULTIPLIED) == DELTA_ALPHA_IGNORE,
          "alpha premult flag");

    check(delta_fmt_pack(DELTA_FMT_XRGB8888_LE, 0x12, 0x34, 0x56, 0xFF) ==
          0x00123456u, "xrgb pack");
    check(delta_fmt_pack(DELTA_FMT_XBGR8888_LE, 0x12, 0x34, 0x56, 0xFF) ==
          0x00563412u, "xbgr pack");
    check(delta_fmt_pack(DELTA_FMT_ARGB8888_LE, 0x12, 0x34, 0x56, 0xAB) ==
          0xAB123456u, "argb pack");
    check(delta_fmt_pack(DELTA_FMT_RGBA8888_LE, 0x12, 0x34, 0x56, 0xAB) ==
          0xAB563412u, "rgba pack");
    check(delta_fmt_pack(DELTA_FMT_RGB565_LE, 0xFF, 0xFF, 0xFF, 0xFF) ==
          0xFFFFu, "rgb565 white");
    check(delta_fmt_pack(DELTA_FMT_A8, 0x12, 0x34, 0x56, 0x5A) == 0x5Au,
          "a8 pack");
    check(delta_fmt_pack(DELTA_FMT_RGB8, 0x12, 0x34, 0x56, 0xFF) ==
          0x563412u, "rgb8 pack");

    delta_fmt_unpack(DELTA_FMT_XRGB8888_LE, 0x00123456u, &r, &g, &b, &a);
    check(r == 0x12 && g == 0x34 && b == 0x56 && a == 0xFF, "xrgb unpack");
    delta_fmt_unpack(DELTA_FMT_XBGR8888_LE, 0x00563412u, &r, &g, &b, &a);
    check(r == 0x12 && g == 0x34 && b == 0x56 && a == 0xFF, "xbgr unpack");
    delta_fmt_unpack(DELTA_FMT_ARGB8888_LE, 0xAB123456u, &r, &g, &b, &a);
    check(r == 0x12 && g == 0x34 && b == 0x56 && a == 0xAB, "argb unpack");
    delta_fmt_unpack(DELTA_FMT_RGBA8888_LE, 0xAB563412u, &r, &g, &b, &a);
    check(r == 0x12 && g == 0x34 && b == 0x56 && a == 0xAB, "rgba unpack");
    delta_fmt_unpack(DELTA_FMT_RGB565_LE, 0xF800u, &r, &g, &b, &a);
    check(r == 0xFF && g == 0 && b == 0 && a == 0xFF, "rgb565 red unpack");
    delta_fmt_unpack(DELTA_FMT_RGB565_LE, 0x07E0u, &r, &g, &b, &a);
    check(r == 0 && g == 0xFF && b == 0 && a == 0xFF, "rgb565 green unpack");
    delta_fmt_unpack(DELTA_FMT_A8, 0x5Au, &r, &g, &b, &a);
    check(r == 0 && g == 0 && b == 0 && a == 0x5A, "a8 unpack");
    delta_fmt_unpack(DELTA_FMT_RGB8, 0x563412u, &r, &g, &b, &a);
    check(r == 0x12 && g == 0x34 && b == 0x56 && a == 0xFF, "rgb8 unpack");
    check(delta_fmt_unpack(DELTA_FMT_NV12, 0u, &r, &g, &b, &a) != 0,
          "nv12 unpack unsupported");

    /* Проверка байтовой раскладки в памяти на little-endian хосте. */
    {
        uint32_t p = delta_fmt_pack(DELTA_FMT_RGBA8888_LE, 0x11, 0x22, 0x33, 0x44);
        uint8_t *bp = (uint8_t *)&p;
        check(bp[0] == 0x11 && bp[1] == 0x22 && bp[2] == 0x33 && bp[3] == 0x44,
              "rgba memory bytes");
    }
    {
        uint16_t p16 = (uint16_t)delta_fmt_pack(DELTA_FMT_RGB565_LE, 0xF8, 0x00, 0x00, 0xFF);
        uint8_t *bp = (uint8_t *)&p16;
        check(bp[0] == 0x00 && bp[1] == 0xF8, "rgb565 LE bytes");
    }
}

static void test_conversions(void)
{
    uint32_t dst = 0;
    check(delta_fmt_convert_pixel(DELTA_FMT_XRGB8888_LE, 0x00123456u,
          DELTA_FMT_XBGR8888_LE, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0x00563412u, "xrgb->xbgr");
    check(delta_fmt_convert_pixel(DELTA_FMT_XRGB8888_LE, 0x00123456u,
          DELTA_FMT_ARGB8888_LE, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0xFF123456u, "xrgb->argb alpha=ff");
    check(delta_fmt_convert_pixel(DELTA_FMT_ARGB8888_LE, 0x80123456u,
          DELTA_FMT_XRGB8888_LE, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0x00123456u, "argb->xrgb alpha ignored");
    check(delta_fmt_convert_pixel(DELTA_FMT_ARGB8888_LE, 0x80123456u,
          DELTA_FMT_RGBA8888_LE, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0x80563412u, "argb->rgba");
    check(delta_fmt_convert_pixel(DELTA_FMT_ARGB8888_LE, 0x80123456u,
          DELTA_FMT_XRGB8888_LE, &dst,
          DELTA_ALPHA_FLAG_PREMULTIPLIED) == DELTA_FMT_CONV_PREMULT_LOSS,
          "premult->xrgb refused");
    check(delta_fmt_convert_pixel(DELTA_FMT_RGB565_LE, 0xF800u,
          DELTA_FMT_XRGB8888_LE, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0x00FF0000u, "rgb565->xrgb replication");
    check(delta_fmt_convert_pixel(DELTA_FMT_A8, 0x80u,
          DELTA_FMT_ARGB8888_LE, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0x80000000u, "a8->argb");
    check(delta_fmt_convert_pixel(DELTA_FMT_RGB8, 0x563412u,
          DELTA_FMT_XRGB8888_LE, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0x00123456u, "rgb8->xrgb");
    check(delta_fmt_convert_pixel(DELTA_FMT_ARGB8888_LE, 0x80123456u,
          DELTA_FMT_A8, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0x80u, "argb->a8");
    check(delta_fmt_convert_pixel(DELTA_FMT_XRGB8888_LE, 0x00123456u,
          DELTA_FMT_A8, &dst, 0) == DELTA_FMT_CONV_OK &&
          dst == 0xFFu, "xrgb->a8 alpha=ff");
    check(delta_fmt_convert_pixel(DELTA_FMT_NV12, 0u,
          DELTA_FMT_XRGB8888_LE, &dst, 0) == DELTA_FMT_CONV_UNSUPPORTED &&
          delta_fmt_convert_pixel(DELTA_FMT_XRGB8888_LE, 0u,
          DELTA_FMT_NV12, &dst, 0) == DELTA_FMT_CONV_UNSUPPORTED,
          "nv12 conversions unsupported");
    check(delta_fmt_convert_pixel(99u, 0u, DELTA_FMT_XRGB8888_LE, &dst, 0) ==
          DELTA_FMT_CONV_UNSUPPORTED, "invalid format rejected");

    /* Строчная конверсия: 2 XRGB -> RGBA. */
    {
        uint8_t src[8];
        uint8_t dst_row[8];
        uint32_t p0 = 0x00112233u, p1 = 0x00445566u;
        memcpy(src, &p0, 4);
        memcpy(src + 4, &p1, 4);
        check(delta_fmt_convert_row(DELTA_FMT_XRGB8888_LE, src,
              DELTA_FMT_RGBA8888_LE, dst_row, 2u, 0u) == DELTA_FMT_CONV_OK,
              "row convert ok");
        check(dst_row[0] == 0x11 && dst_row[1] == 0x22 &&
              dst_row[2] == 0x33 && dst_row[3] == 0xFF &&
              dst_row[4] == 0x44 && dst_row[5] == 0x55 &&
              dst_row[6] == 0x66 && dst_row[7] == 0xFF, "row rgba bytes");
    }
    {
        uint8_t src[3] = { 0x12, 0x34, 0x56 };
        uint8_t dst_row[2] = { 0, 0 };
        check(delta_fmt_convert_row(DELTA_FMT_RGB8, src,
              DELTA_FMT_RGB565_LE, dst_row, 1u, 0u) == DELTA_FMT_CONV_OK &&
              ((uint16_t *)dst_row)[0] == 0x11AAu, "row rgb8->rgb565");
    }
}

int main(void)
{
    test_values_and_aliases();
    test_layout_and_alpha();
    test_conversions();
    if (fails) {
        printf("DELTA FMT TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("DELTA FMT TEST: PASS\n");
    return 0;
}
