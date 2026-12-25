#ifndef METEORIT_ACCEL_H
#define METEORIT_ACCEL_H

#include <stdint.h>
#include "drivers/gpu/delta_fmt.h"
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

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
    if (format == DELTA_FMT_XBGR8888_LE)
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

/* Swap R/B за один проход с OR-маской (например, RGB/BGR->ARGB с
 * alpha=0xFF); заменяет пару swap_rb_row + copy_row_or без лишнего
 * чтения/записи назначения. */
static inline void meteorit_accel_swap_rb_or_row(uint32_t *dst, unsigned dx,
                                                 const uint32_t *src,
                                                 unsigned sx, unsigned count,
                                                 uint32_t or_mask)
{
    unsigned i = 0;
    if (!dst || !src || count == 0u)
        return;
    while (i < count && ((((uintptr_t)(dst + dx + i)) & 15u) != 0u ||
                         (((uintptr_t)(src + sx + i)) & 15u) != 0u)) {
        dst[dx + i] = meteorit_accel_swap_rb_scalar(src[sx + i]) | or_mask;
        i++;
    }
    {
        meteorit_v4u keep = { 0xFF00FF00u, 0xFF00FF00u,
                              0xFF00FF00u, 0xFF00FF00u };
        meteorit_v4u low = { 0x000000FFu, 0x000000FFu,
                             0x000000FFu, 0x000000FFu };
        meteorit_v4u m = { or_mask, or_mask, or_mask, or_mask };
        while (i + 4u <= count) {
            meteorit_v4u v =
                *(const meteorit_v4u *)(const void *)(src + sx + i);
            v = (v & keep) | ((v >> 16) & low) | ((v & low) << 16);
            v = v | m;
            *(meteorit_v4u *)(void *)(dst + dx + i) = v;
            i += 4u;
        }
    }
    while (i < count) {
        dst[dx + i] = meteorit_accel_swap_rb_scalar(src[sx + i]) | or_mask;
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
 * 16.16; dst_x_count пикселей, sx_acc начальное значение 16.16; step_x_q16 — шаг 16.16.
 * 9.6.3: SSE2-быстрые пути для 1:1, 2x и 4x увеличения (с выравниванием
 * аккумулятора), остальное — скалярный fallback. or_mask применяется к
 * результату (например, 0xFF000000 для RGB/BGR->ARGB). */
static inline void meteorit_accel_scale_nn_row_mask(uint32_t *dst, unsigned dx,
                                                    const uint32_t *src,
                                                    unsigned count,
                                                    uint32_t step_x_q16,
                                                    uint32_t *sx_acc,
                                                    uint32_t or_mask)
{
    unsigned i = 0;
    uint32_t acc = sx_acc ? *sx_acc : 0u;
    if (!dst || !src || count == 0u)
        return;
    if (step_x_q16 == 0x10000u) {
        unsigned sx = acc >> 16;
        if (or_mask)
            meteorit_accel_copy_row_or(dst, dx, src, sx, count, or_mask);
        else
            meteorit_accel_copy_row(dst, dx, src, sx, count);
        acc += count * 0x10000u;
        if (sx_acc)
            *sx_acc = acc;
        return;
    }
#if defined(__SSE2__)
    if ((step_x_q16 == 0x8000u || step_x_q16 == 0x4000u)) {
        unsigned factor = (step_x_q16 == 0x8000u) ? 2u : 4u;
        uint32_t mask_bits = or_mask;
        /* Головная часть до выравнивания acc по целому пикселю. */
        while (i < count && (acc & 0xFFFFu) != 0u) {
            uint32_t v = src[acc >> 16];
            dst[dx + i] = mask_bits ? (v | mask_bits) : v;
            acc += step_x_q16;
            i++;
        }
        if (factor == 2u) {
            while (i + 8u <= count) {
                const uint32_t *sp = src + (acc >> 16);
                __m128i v = _mm_loadu_si128((const __m128i *)(const void *)sp);
                __m128i lo = _mm_unpacklo_epi32(v, v);
                __m128i hi = _mm_unpackhi_epi32(v, v);
                if (mask_bits) {
                    __m128i m = _mm_set1_epi32((int)mask_bits);
                    lo = _mm_or_si128(lo, m);
                    hi = _mm_or_si128(hi, m);
                }
                _mm_storeu_si128((__m128i *)(void *)(dst + dx + i), lo);
                _mm_storeu_si128((__m128i *)(void *)(dst + dx + i + 4u), hi);
                i += 8u;
                acc += 8u * 0x8000u;
            }
        } else {
            while (i + 16u <= count) {
                const uint32_t *sp = src + (acc >> 16);
                __m128i v = _mm_loadu_si128((const __m128i *)(const void *)sp);
                __m128i v0 = _mm_shuffle_epi32(v, 0x00);
                __m128i v1 = _mm_shuffle_epi32(v, 0x55);
                __m128i v2 = _mm_shuffle_epi32(v, 0xAA);
                __m128i v3 = _mm_shuffle_epi32(v, 0xFF);
                if (mask_bits) {
                    __m128i m = _mm_set1_epi32((int)mask_bits);
                    v0 = _mm_or_si128(v0, m);
                    v1 = _mm_or_si128(v1, m);
                    v2 = _mm_or_si128(v2, m);
                    v3 = _mm_or_si128(v3, m);
                }
                _mm_storeu_si128((__m128i *)(void *)(dst + dx + i), v0);
                _mm_storeu_si128((__m128i *)(void *)(dst + dx + i + 4u), v1);
                _mm_storeu_si128((__m128i *)(void *)(dst + dx + i + 8u), v2);
                _mm_storeu_si128((__m128i *)(void *)(dst + dx + i + 12u), v3);
                i += 16u;
                acc += 16u * 0x4000u;
            }
        }
    }
#endif
    for (; i < count; i++) {
        uint32_t v = src[acc >> 16];
        dst[dx + i] = or_mask ? (v | or_mask) : v;
        acc += step_x_q16;
    }
    if (sx_acc)
        *sx_acc = acc;
}

static inline void meteorit_accel_scale_nn_row(uint32_t *dst, unsigned dx,
                                               const uint32_t *src,
                                               unsigned count,
                                               uint32_t step_x_q16,
                                               uint32_t *sx_acc)
{
    meteorit_accel_scale_nn_row_mask(dst, dx, src, count, step_x_q16,
                                     sx_acc, 0u);
}

/* L1.3: глиф-маска A8 поверх 32bpp (каналы уже в порядке кадра, alpha-байт
 * принудительно 0xFF). Быстрый путь — SSE2, аппроксимация
 * (fg*a + dst*(255-a)) >> 8; края a=0 (dst без изменений) и a=255 (чистый fg)
 * точны. Возвращает число частично смешанных пикселей (скалярный путь). */
static inline unsigned meteorit_accel_blend_mask_row(uint32_t *dst,
                                                     const uint8_t *mask,
                                                     unsigned count,
                                                     uint32_t fg)
{
    unsigned i = 0, blended = 0;
    if (!dst || !mask || count == 0u)
        return 0;
#if defined(__SSE2__)
    {
        const __m128i zero = _mm_setzero_si128();
        const __m128i c255 = _mm_set1_epi16(255);
        const __m128i one = _mm_set1_epi16(1);
        const __m128i amask = _mm_set1_epi32((int)0xFF000000u);
        __m128i fgv = _mm_set1_epi32((int)fg);
        __m128i fgw = _mm_unpacklo_epi8(fgv, zero);
        while (i + 2u <= count) {
            uint32_t m16 = (uint32_t)mask[i] |
                           ((uint32_t)mask[i + 1u] << 8);
            __m128i mv = _mm_cvtsi32_si128((int)m16);
            __m128i a2 = _mm_unpacklo_epi8(mv, zero);
            __m128i a4 = _mm_unpacklo_epi16(a2, a2);
            __m128i aw = _mm_unpacklo_epi16(a4, a4);
            __m128i ia = _mm_sub_epi16(c255, aw);
            __m128i dv = _mm_loadl_epi64(
                (const __m128i *)(const void *)(dst + i));
            __m128i dw = _mm_unpacklo_epi8(dv, zero);
            __m128i p1 = _mm_srli_epi16(_mm_mullo_epi16(aw, fgw), 8);
            __m128i p2 = _mm_srli_epi16(_mm_mullo_epi16(ia, dw), 8);
            __m128i res = _mm_add_epi16(p1, p2);
            __m128i full = _mm_cmpeq_epi16(aw, c255);
            __m128i none = _mm_cmpeq_epi16(aw, zero);
            res = _mm_add_epi16(res, _mm_and_si128(full, one));
            res = _mm_or_si128(_mm_and_si128(none, dw),
                               _mm_andnot_si128(none, res));
            res = _mm_packus_epi16(res, res);
            res = _mm_or_si128(res, amask);
            _mm_storel_epi64((__m128i *)(void *)(dst + i), res);
            i += 2u;
        }
    }
#endif
    for (; i < count; i++) {
        uint32_t a = mask[i];
        uint32_t d, c0, c1, c2, ia;
        if (a == 0u)
            continue;
        if (a == 255u) {
            dst[i] = fg | 0xFF000000u;
            continue;
        }
        d = dst[i];
        ia = 255u - a;
        c0 = (((d & 0xFFu) * ia) >> 8) + (((fg & 0xFFu) * a) >> 8);
        c1 = ((((d >> 8) & 0xFFu) * ia) >> 8) +
             ((((fg >> 8) & 0xFFu) * a) >> 8);
        c2 = ((((d >> 16) & 0xFFu) * ia) >> 8) +
             ((((fg >> 16) & 0xFFu) * a) >> 8);
        dst[i] = 0xFF000000u | (c2 << 16) | (c1 << 8) | c0;
        blended++;
    }
    return blended;
}

#endif
