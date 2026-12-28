#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "meteorit/llvmpipe.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static uint32_t g_fb[256u * 256u];
static uint32_t g_src[16u * 16u];

int main(void)
{
    unsigned x, y;
    llvmpipe_stats_t st;
    uint32_t *row;

    CHECK(llvmpipe_available() == 1u, "llvmpipe available");
    CHECK(llvmpipe_init(4u) == 0, "llvmpipe init");
    CHECK(llvmpipe_threads() == 4u, "llvmpipe threads configured");
    CHECK(llvmpipe_version() != 0 && llvmpipe_version()[0] != '\0',
          "llvmpipe version");
    llvmpipe_reset_stats();

    memset(g_fb, 0, sizeof(g_fb));
    CHECK(llvmpipe_fill_rect(g_fb, 64, 64, 64u, 0, 0, 64u, 64u,
                             0x11223344u) == 0, "fill full");
    for (y = 0u; y < 64u; y++)
        for (x = 0u; x < 64u; x++)
            CHECK(g_fb[y * 64u + x] == 0x11223344u, "fill full pixel");
    llvmpipe_get_stats(&st);
    CHECK(st.fill_calls == 1u && st.pixels_written == 4096u,
          "fill stats");

    memset(g_fb, 0, sizeof(g_fb));
    CHECK(llvmpipe_fill_rect(g_fb, 64, 64, 64u, -4, -4, 8u, 8u,
                             0xAABBCCDDu) == 0, "fill clipped");
    CHECK(g_fb[0] == 0xAABBCCDDu && g_fb[3u * 64u + 3u] == 0xAABBCCDDu,
          "fill clipped inside");
    CHECK(g_fb[4u] == 0u && g_fb[4u * 64u] == 0u,
          "fill clipped outside");

    for (y = 0u; y < 16u; y++)
        for (x = 0u; x < 16u; x++)
            g_src[y * 16u + x] = 0x10000000u | (y << 8) | x;
    memset(g_fb, 0, sizeof(g_fb));
    CHECK(llvmpipe_blit_rect(g_fb, 32, 32, 32u, 4, 4,
                             g_src, 16, 16, 16u, -2, -2,
                             8u, 8u) == 0, "blit clipped");
    CHECK(g_fb[6u * 32u + 6u] == g_src[0] &&
          g_fb[(6u + 5u) * 32u + (6u + 5u)] == g_src[5u * 16u + 5u],
          "blit clipped pixels");
    CHECK(g_fb[5u * 32u + 5u] == 0u, "blit clipped outside");

    for (x = 0u; x < 8u; x++)
        g_fb[x] = x;
    CHECK(llvmpipe_blit_rect(g_fb, 8, 8, 8u, 1, 0,
                             g_fb, 8, 8, 8u, 0, 0, 7u, 1u) == 0,
          "overlapping blit");
    CHECK(g_fb[0] == 0u && g_fb[1] == 0u && g_fb[7] == 6u,
          "overlapping blit preserves source");
    for (x = 1u; x < 8u; x++)
        CHECK(g_fb[x] == x - 1u, "overlapping blit shifted row");

    memset(g_fb, 0, 16u * 16u * sizeof(uint32_t));
    CHECK(llvmpipe_draw_triangle(g_fb, 16, 16, 16u,
                                 0.0f, 0.0f, 16.0f, 0.0f,
                                 0.0f, 16.0f, 0x55667788u) == 0,
          "triangle draw");
    CHECK(g_fb[1u * 16u + 1u] == 0x55667788u, "triangle center");
    CHECK(g_fb[15u * 16u + 0u] == 0x55667788u, "triangle left edge");
    CHECK(g_fb[15u * 16u + 15u] == 0u, "triangle outside");

    memset(g_fb, 0, sizeof(g_fb));
    CHECK(llvmpipe_fill_rect(g_fb, 256, 256, 256u, 0, 0, 256u, 256u,
                             0x01020304u) == 0, "large fill");
    llvmpipe_get_stats(&st);
    CHECK(st.last_threads >= 2u, "large fill uses worker threads");
    for (y = 0u; y < 256u; y++) {
        row = g_fb + y * 256u;
        for (x = 0u; x < 256u; x++)
            CHECK(row[x] == 0x01020304u, "large fill pixel");
    }

    llvmpipe_reset_stats();
    llvmpipe_get_stats(&st);
    CHECK(st.fill_calls == 0u && st.pixels_written == 0u,
          "stats reset");
    CHECK(st.simd == 0u || st.simd == 1u, "simd flag");

    puts("LLVMPIPE TEST: PASS");
    return 0;
}
