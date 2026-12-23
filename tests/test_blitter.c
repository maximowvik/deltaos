/* Host-тест общих CPU-примитивов Meteorit (9.3.6 / accel.h). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "meteorit/blitter.h"

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) { fails++; printf("FAIL: %s\n", what); }
}

static uint32_t pattern(unsigned i)
{
    return 0xFF000000u | ((i * 37u) & 0xFFu) << 16 |
           ((i * 17u) & 0xFFu) << 8 | ((i * 7u) & 0xFFu);
}

int main(void)
{
    uint32_t src[64], dst[64];
    unsigned n, off;
    for (unsigned i = 0; i < 64; i++) src[i] = pattern(i);

    /* fill_row: выравнивание/хвосты для разных смещений и длин. */
    for (off = 0; off < 4; off++) {
        for (n = 1; n <= 20; n++) {
            for (unsigned i = 0; i < 64; i++) dst[i] = 0;
            meteorit_accel_fill_row(dst, off, off + n, 0x11223344u);
            for (unsigned i = 0; i < off; i++)
                check(dst[i] == 0, "fill left untouched");
            for (unsigned i = off; i < off + n; i++)
                check(dst[i] == 0x11223344u, "fill body");
            for (unsigned i = off + n; i < 64; i++)
                check(dst[i] == 0, "fill right untouched");
        }
    }

    /* copy_row и copy_row_or. */
    for (off = 0; off < 4; off++) {
        for (n = 1; n <= 20; n++) {
            for (unsigned i = 0; i < 64; i++) dst[i] = 0;
            meteorit_accel_copy_row(dst, off, src, off, n);
            for (unsigned i = 0; i < n; i++)
                check(dst[off + i] == src[off + i], "copy row");
            for (unsigned i = 0; i < 64; i++) dst[i] = 0;
            meteorit_accel_copy_row_or(dst, off, src, off, n, 0xFF000000u);
            for (unsigned i = 0; i < n; i++)
                check(dst[off + i] == (src[off + i] | 0xFF000000u),
                      "copy row alpha");
        }
    }

    /* swap R/B (SSE2 + scalar). */
    for (unsigned i = 0; i < 64; i++) src[i] = 0xFF123456u + i;
    for (off = 0; off < 4; off++) {
        for (n = 1; n <= 20; n++) {
            for (unsigned i = 0; i < 64; i++) dst[i] = 0;
            meteorit_accel_swap_rb_row(dst, off, src, off, n);
            for (unsigned i = 0; i < n; i++)
                check(dst[off + i] ==
                      (0xFF000000u | ((src[off + i] & 0xFFu) << 16) |
                       (src[off + i] & 0xFF00u) |
                       ((src[off + i] >> 16) & 0xFFu)),
                      "swap rb");
        }
    }

    /* blend_argb_row: alpha 0/255/128. */
    dst[0] = 0xFF000000u; dst[1] = 0xFF112233u; dst[2] = 0xFF445566u;
    src[0] = 0x00FFFFFFu; src[1] = 0xFFFF0000u; src[2] = 0x8000FF00u;
    {
        unsigned blended = meteorit_accel_blend_argb_row(dst, src, 3u);
        check(blended == 1u, "blend count");
        check(dst[0] == 0xFF000000u, "alpha 0 leaves dst");
        check(dst[1] == 0xFFFF0000u, "alpha 255 replaces");
        check(dst[2] == 0xFF22AA33u, "alpha 128 blends");
    }

    /* scale_nn_row: 16.16 шаг без делений. */
    {
        uint32_t s[4] = { 0xFF000001u, 0xFF000002u, 0xFF000003u, 0xFF000004u };
        uint32_t d[8] = { 0 };
        uint32_t acc = 0u;
        meteorit_accel_scale_nn_row(d, 0u, s, 8u, 0x8000u, &acc);
        check(d[0] == s[0] && d[1] == s[0] && d[2] == s[1] &&
              d[3] == s[1] && d[6] == s[3] && d[7] == s[3], "scale nn");
    }

    if (fails) {
        printf("BLITTER TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("BLITTER TEST: PASS\n");
    return 0;
}
