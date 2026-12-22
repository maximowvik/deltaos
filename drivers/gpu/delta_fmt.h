#ifndef DELTA_GPU_DELTA_FMT_H
#define DELTA_GPU_DELTA_FMT_H

#include <stdint.h>

#include "kernel/syscall.h"

/* Канонические пиксельные форматы DeltaOS (8.3.2).
 * Все значения описывают раскладку байт в памяти (little-endian). */

static inline int delta_fmt_valid(uint32_t fmt)
{
    return fmt <= DELTA_FMT_RGB565_LE;
}

static inline uint32_t delta_fmt_bytes_per_px(uint32_t fmt)
{
    if (fmt == DELTA_FMT_RGB565_LE)
        return 2u;
    return 4u;
}

static inline uint32_t delta_fmt_bpp(uint32_t fmt)
{
    return delta_fmt_bytes_per_px(fmt) * 8u;
}

/* Упаковать цвет в 32/16-битное слово памяти (для RGB565 — значение
 * 16-битного слова; при записи в память оно хранится little-endian). */
static inline uint32_t delta_fmt_pack(uint32_t fmt, uint8_t r, uint8_t g,
                                      uint8_t b, uint8_t a)
{
    switch (fmt) {
    case DELTA_FMT_XRGB8888_LE:
        return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    case DELTA_FMT_XBGR8888_LE:
        return ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
    case DELTA_FMT_ARGB8888_LE:
        return ((uint32_t)a << 24) | ((uint32_t)r << 16) |
               ((uint32_t)g << 8) | (uint32_t)b;
    case DELTA_FMT_RGB565_LE:
        return (((uint32_t)(r >> 3)) << 11) |
               (((uint32_t)(g >> 2)) << 5) | (uint32_t)(b >> 3);
    default:
        return 0u;
    }
}

static inline void delta_fmt_unpack(uint32_t fmt, uint32_t px,
                                    uint8_t *r, uint8_t *g,
                                    uint8_t *b, uint8_t *a)
{
    uint8_t rr = 0, gg = 0, bb = 0, aa = 0xFF;

    switch (fmt) {
    case DELTA_FMT_XRGB8888_LE:
        rr = (uint8_t)((px >> 16) & 0xFFu);
        gg = (uint8_t)((px >> 8) & 0xFFu);
        bb = (uint8_t)(px & 0xFFu);
        break;
    case DELTA_FMT_XBGR8888_LE:
        rr = (uint8_t)(px & 0xFFu);
        gg = (uint8_t)((px >> 8) & 0xFFu);
        bb = (uint8_t)((px >> 16) & 0xFFu);
        break;
    case DELTA_FMT_ARGB8888_LE:
        rr = (uint8_t)((px >> 16) & 0xFFu);
        gg = (uint8_t)((px >> 8) & 0xFFu);
        bb = (uint8_t)(px & 0xFFu);
        aa = (uint8_t)((px >> 24) & 0xFFu);
        break;
    case DELTA_FMT_RGB565_LE:
        rr = (uint8_t)(((px >> 11) & 0x1Fu) << 3);
        gg = (uint8_t)(((px >> 5) & 0x3Fu) << 2);
        bb = (uint8_t)((px & 0x1Fu) << 3);
        break;
    default:
        break;
    }
    if (r) *r = rr;
    if (g) *g = gg;
    if (b) *b = bb;
    if (a) *a = aa;
}

#endif /* DELTA_GPU_DELTA_FMT_H */
