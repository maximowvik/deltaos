#ifndef METEORIT_ACCEL_H
#define METEORIT_ACCEL_H

#include <stdint.h>

/* 2D-ускорение Meteorit: SSE2-заливка/копирование строк 32bpp.
 * Заголовок header-only, чтобы одинаково использоваться DGL, композитором
 * и графическими приложениями без дополнительных объектных зависимостей. */
#define METEORIT_ACCEL_CAP_FILL   0x0001u
#define METEORIT_ACCEL_CAP_BLIT   0x0002u
#define METEORIT_ACCEL_CAP_SSE2   0x0004u

typedef uint32_t meteorit_v4u __attribute__((vector_size(16), aligned(4)));

static inline unsigned meteorit_accel_caps(void)
{
    return METEORIT_ACCEL_CAP_FILL | METEORIT_ACCEL_CAP_BLIT |
           METEORIT_ACCEL_CAP_SSE2;
}

static inline uint32_t meteorit_accel_pack(uint32_t rgb, unsigned format)
{
    if (format == 1u)
        return 0xFF000000u | ((rgb & 0xFFu) << 16) |
               (rgb & 0xFF00u) | ((rgb >> 16) & 0xFFu);
    return 0xFF000000u | (rgb & 0x00FFFFFFu);
}

static inline void meteorit_accel_fill_row(uint32_t *row, unsigned x0,
                                           unsigned x1, uint32_t raw)
{
    unsigned i = x0;
    meteorit_v4u v = { raw, raw, raw, raw };
    if (!row || x1 <= x0)
        return;
    while (i < x1 && ((((uintptr_t)(row + i)) & 15u) != 0u)) {
        row[i] = raw;
        i++;
    }
    while (i + 4u <= x1) {
        *(meteorit_v4u *)(void *)(row + i) = v;
        i += 4u;
    }
    while (i < x1)
        row[i++] = raw;
    (void)meteorit_accel_caps;
}

static inline void meteorit_accel_copy_row(uint32_t *dst, unsigned dx,
                                           const uint32_t *src, unsigned sx,
                                           unsigned count)
{
    unsigned i = 0;
    if (!dst || !src || count == 0u)
        return;
    while (i < count && ((((uintptr_t)(dst + dx + i)) & 15u) != 0u ||
                         (((uintptr_t)(src + sx + i)) & 15u) != 0u)) {
        dst[dx + i] = src[sx + i];
        i++;
    }
    while (i + 4u <= count) {
        *(meteorit_v4u *)(void *)(dst + dx + i) =
            *(const meteorit_v4u *)(const void *)(src + sx + i);
        i += 4u;
    }
    while (i < count) {
        dst[dx + i] = src[sx + i];
        i++;
    }
}

#endif
