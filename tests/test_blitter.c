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

    /* 9.6.1: swap R/B + OR alpha за один проход (SSE2 и хвосты). */
    for (unsigned i = 0; i < 64; i++) src[i] = 0x00123456u + i;
    for (off = 0; off < 4; off++) {
        for (n = 1; n <= 20; n++) {
            for (unsigned i = 0; i < 64; i++) dst[i] = 0;
            meteorit_accel_swap_rb_or_row(dst, off, src, off, n,
                                          0xFF000000u);
            for (unsigned i = 0; i < n; i++)
                check(dst[off + i] ==
                      (0xFF000000u | ((src[off + i] & 0xFFu) << 16) |
                       (src[off + i] & 0xFF00u) |
                       ((src[off + i] >> 16) & 0xFFu)),
                      "swap rb or alpha");
            for (unsigned i = 0; i < off; i++)
                check(dst[i] == 0, "swap rb or left untouched");
            for (unsigned i = off + n; i < 64; i++)
                check(dst[i] == 0, "swap rb or right untouched");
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

    /* 9.6.3: SSE2 nearest-neighbor scaling строки (1:1, 2x, 4x, fallback). */
    {
        uint32_t ss[96], sd[128];
        static const uint32_t steps[] = {
            0x10000u, 0x8000u, 0x4000u, 0x6000u, 0xC000u, 0x20000u
        };
        static const uint32_t accs[] = { 0u, 0x8000u, 0x4000u };
        static const uint32_t masks[] = { 0u, 0xFF000000u };
        for (unsigned i = 0; i < 96u; i++)
            ss[i] = 0x00200000u + i * 3u;
        for (unsigned si = 0; si < sizeof(steps) / sizeof(steps[0]); si++) {
            for (unsigned ai = 0; ai < sizeof(accs) / sizeof(accs[0]); ai++) {
                for (unsigned mi = 0; mi < sizeof(masks) / sizeof(masks[0]); mi++) {
                    for (unsigned off = 0; off < 4u; off++) {
                        for (unsigned n = 1u; n <= 24u; n++) {
                            uint32_t acc = accs[ai], ref[24], acc2 = accs[ai];
                            for (unsigned i = 0; i < 128u; i++)
                                sd[i] = 0xDEADBEEFu;
                            for (unsigned i = 0; i < n; i++) {
                                uint32_t v = ss[acc >> 16];
                                ref[i] = masks[mi] ? (v | masks[mi]) : v;
                                acc += steps[si];
                            }
                            meteorit_accel_scale_nn_row_mask(
                                sd, off, ss, n, steps[si], &acc2, masks[mi]);
                            check(acc2 == acc, "scale acc matches");
                            for (unsigned i = 0; i < n; i++)
                                check(sd[off + i] == ref[i],
                                      "scale pixel matches");
                            for (unsigned i = 0; i < off; i++)
                                check(sd[i] == 0xDEADBEEFu,
                                      "scale left untouched");
                            for (unsigned i = off + n; i < 128u; i++)
                                check(sd[i] == 0xDEADBEEFu,
                                      "scale right untouched");
                        }
                    }
                }
            }
        }
        /* Упрощённая обёртка без маски. */
        {
            uint32_t acc = 0u, acc2 = 0u;
            uint32_t r[8];
            for (unsigned i = 0; i < 8u; i++) {
                r[i] = ss[acc >> 16];
                acc += 0x8000u;
            }
            meteorit_accel_scale_nn_row(sd, 1u, ss, 8u, 0x8000u, &acc2);
            check(acc2 == acc, "scale wrapper acc");
            for (unsigned i = 0; i < 8u; i++)
                check(sd[1u + i] == r[i], "scale wrapper pixel");
        }
    }

    if (fails) {
        printf("BLITTER TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("BLITTER TEST: PASS\n");
    return 0;
}
