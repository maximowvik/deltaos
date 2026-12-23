#ifndef METEORIT_ACCEL_H
#define METEORIT_ACCEL_H

#include <stdint.h>

/* 2D-ускорение Meteorit: SSE2-заливка/копирование строк 32bpp.
 * Заголовок header-only, чтобы одинаково использоваться DGL, композитором
 * и графическими приложениями без дополнительных объектных зависимостей. */
#define METEORIT_ACCEL_CAP_FILL   0x0001u
#define METEORIT_ACCEL_CAP_BLIT   0x0002u
#define METEORIT_ACCEL_CAP_SSE2   0x0004u
#define METEORIT_ACCEL_CAP_SWAP   0x0008u
#define METEORIT_ACCEL_CAP_BLEND  0x0010u

typedef uint32_t meteorit_v4u __attribute__((vector_size(16), aligned(4)));

static inline unsigned meteorit_accel_caps(void)
{
    return METEORIT_ACCEL_CAP_FILL | METEORIT_ACCEL_CAP_BLIT |
           METEORIT_ACCEL_CAP_SSE2 | METEORIT_ACCEL_CAP_SWAP |
           METEORIT_ACCEL_CAP_BLEND;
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


/* Копирование строки с OR-маской (например, установка alpha=0xFF при
 * RGB/BGR->XRGB/ARGB) через SSE2; для count<4/невыровненных — скалярно. */
static inline void meteorit_accel_copy_row_or(uint32_t *dst, unsigned dx,
                                              const uint32_t *src,
                                              unsigned sx, unsigned count,
                                              uint32_t or_mask)
{
    unsigned i = 0;
    if (!dst || !src || count == 0u)
        return;
    if (!or_mask) {
        meteorit_accel_copy_row(dst, dx, src, sx, count);
        return;
    }
    while (i < count && ((((uintptr_t)(dst + dx + i)) & 15u) != 0u ||
                         (((uintptr_t)(src + sx + i)) & 15u) != 0u)) {
        dst[dx + i] = src[sx + i] | or_mask;
        i++;
    }
    {
        meteorit_v4u m = { or_mask, or_mask, or_mask, or_mask };
        while (i + 4u <= count) {
            meteorit_v4u v =
                *(const meteorit_v4u *)(const void *)(src + sx + i);
            v = v | m;
            *(meteorit_v4u *)(void *)(dst + dx + i) = v;
            i += 4u;
        }
    }
    while (i < count) {
        dst[dx + i] = src[sx + i] | or_mask;
        i++;
    }
}

/* Swap R/B в упакованных 0xAARRGGBB (для конвертации RGB<->BGR).
 * SSE2-вектор: (v & 0xFF00FF00) | ((v>>16)&0xFF) | ((v&0xFF)<<16). */
static inline uint32_t meteorit_accel_swap_rb_scalar(uint32_t v)
{
    return (v & 0xFF00FF00u) | ((v >> 16) & 0x000000FFu) |
           ((v & 0x000000FFu) << 16);
}

static inline void meteorit_accel_swap_rb_row(uint32_t *dst, unsigned dx,
                                              const uint32_t *src,
                                              unsigned sx, unsigned count)
{
    unsigned i = 0;
    if (!dst || !src || count == 0u)
        return;
    while (i < count && ((((uintptr_t)(dst + dx + i)) & 15u) != 0u ||
                         (((uintptr_t)(src + sx + i)) & 15u) != 0u)) {
        dst[dx + i] = meteorit_accel_swap_rb_scalar(src[sx + i]);
        i++;
    }
    {
        meteorit_v4u keep = { 0xFF00FF00u, 0xFF00FF00u,
                              0xFF00FF00u, 0xFF00FF00u };
        meteorit_v4u low = { 0x000000FFu, 0x000000FFu,
                             0x000000FFu, 0x000000FFu };
        while (i + 4u <= count) {
            meteorit_v4u v =
                *(const meteorit_v4u *)(const void *)(src + sx + i);
            v = (v & keep) | ((v >> 16) & low) | ((v & low) << 16);
            *(meteorit_v4u *)(void *)(dst + dx + i) = v;
            i += 4u;
        }
    }
    while (i < count) {
        dst[dx + i] = meteorit_accel_swap_rb_scalar(src[sx + i]);
        i++;
    }
}

/* Быстрое деление на 255 для [0,65025]. */
static inline uint32_t meteorit_accel_div255(uint32_t v)
{
    uint32_t t = v + 128u;
    return (t + (t >> 8)) >> 8;
}

/* ARGB over ARGB построчно с fast-path alpha=0/255. */
static inline unsigned meteorit_accel_blend_argb_row(uint32_t *dst,
                                                     const uint32_t *src,
                                                     unsigned count)
{
    unsigned i, blended = 0u;
    if (!dst || !src)
        return 0u;
    for (i = 0; i < count; i++) {
        uint32_t sv = src[i];
        uint32_t a = sv >> 24;
        uint32_t dv, dr, dg, db, sr, sg, sb, r, g, b, ia;
        if (a == 0u)
            continue;
        if (a == 255u) {
            dst[i] = sv | 0xFF000000u;
            continue;
        }
        dv = dst[i];
        dr = (dv >> 16) & 0xFFu; dg = (dv >> 8) & 0xFFu; db = dv & 0xFFu;
        sr = (sv >> 16) & 0xFFu; sg = (sv >> 8) & 0xFFu; sb = sv & 0xFFu;
        ia = 255u - a;
        r = meteorit_accel_div255(sr * a + dr * ia);
        g = meteorit_accel_div255(sg * a + dg * ia);
        b = meteorit_accel_div255(sb * a + db * ia);
        dst[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
        blended++;
    }
    return blended;
}

/* Масштабирование nearest-neighbor одной строки с фиксированной точкой
 * 16.16; dst_x_count пикселей, sx_acc начальное значение 16.16; step_x_q16 — шаг 16.16. */
static inline void meteorit_accel_scale_nn_row(uint32_t *dst, unsigned dx,
                                               const uint32_t *src,
                                               unsigned count,
                                               uint32_t step_x_q16,
                                               uint32_t *sx_acc)
{
    unsigned i;
    uint32_t acc = sx_acc ? *sx_acc : 0u;
    if (!dst || !src)
        return;
    for (i = 0; i < count; i++) {
        dst[dx + i] = src[acc >> 16];
        acc += step_x_q16;
    }
    if (sx_acc)
        *sx_acc = acc;
}

#endif
