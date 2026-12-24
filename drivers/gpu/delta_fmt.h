/* drivers/gpu/delta_fmt.h — канонические пиксельные форматы DeltaOS
 * (TODO 10.1.3).
 *
 * Единственный источник правды для pixel format enum, байтовых раскладок,
 * правил альфа-канала и конверсий между packed-форматами. Значения 0..3
 * сохранены совместимыми с уже развёрнутыми DELTA_FMT_* / DELTA_PIXEL_FORMAT_*
 * и legacy MD_FMT_RGB/BGR/ARGB, DMEM_FMT_RGB/BGR/ARGB.
 *
 * Все форматы с суффиксом _LE описывают порядок байт в памяти (little-endian)
 * и слово, которое получается при чтении этих байт как uint32_t/uint16_t. */
#ifndef DELTA_GPU_DELTA_FMT_H
#define DELTA_GPU_DELTA_FMT_H

#include <stdint.h>

#define DELTA_FMT_XRGB8888_LE          0u /* bytes B,G,R,X; word 0x00RRGGBB; alpha=IGNORE */
#define DELTA_FMT_XBGR8888_LE          1u /* bytes R,G,B,X; word 0x00BBGGRR; alpha=IGNORE */
#define DELTA_FMT_ARGB8888_LE          2u /* bytes B,G,R,A; word 0xAARRGGBB; alpha=STRAIGHT */
#define DELTA_FMT_RGB565_LE            3u /* 2 bytes LE: (R5<<11)|(G6<<5)|B5; alpha=IGNORE */
#define DELTA_FMT_A8                   4u /* 1 byte: alpha only; RGB=0; alpha=STRAIGHT */
#define DELTA_FMT_RGB8                 5u /* 3 bytes: R,G,B; word LE = R | G<<8 | B<<16 */
#define DELTA_FMT_RGBA8888_LE          6u /* bytes R,G,B,A; word 0xAABBGGRR; alpha=STRAIGHT */
#define DELTA_FMT_NV12                 7u /* planar YUV 4:2:0: Y plane + interleaved U,V; alpha=IGNORE */
#define DELTA_FMT_RGBA8888             DELTA_FMT_RGBA8888_LE
#define DELTA_FMT_YUV420SP_NV12        DELTA_FMT_NV12
#define DELTA_FMT_COUNT                8u
#define DELTA_FMT_INVALID              0xFFFFFFFFu

/* Совместимые алиасы прежнего имени. */
#define DELTA_PIXEL_FORMAT_XRGB8888_LE DELTA_FMT_XRGB8888_LE
#define DELTA_PIXEL_FORMAT_XBGR8888_LE DELTA_FMT_XBGR8888_LE
#define DELTA_PIXEL_FORMAT_ARGB8888_LE DELTA_FMT_ARGB8888_LE
#define DELTA_PIXEL_FORMAT_RGB565_LE   DELTA_FMT_RGB565_LE
#define DELTA_PIXEL_FORMAT_A8          DELTA_FMT_A8
#define DELTA_PIXEL_FORMAT_RGB8        DELTA_FMT_RGB8
#define DELTA_PIXEL_FORMAT_RGBA8888_LE DELTA_FMT_RGBA8888_LE
#define DELTA_PIXEL_FORMAT_NV12        DELTA_FMT_NV12

/* Правила альфа-канала.
 * ALPHA_IGNORE: байт альфы отсутствует/игнорируется, при расширении A=0xFF.
 * ALPHA_STRAIGHT: RGB не умножен на альфу.
 * ALPHA_PREMULTIPLIED: RGB умножен на альфу; задаётся флагом поверхности. */
#define DELTA_ALPHA_IGNORE             0u
#define DELTA_ALPHA_STRAIGHT           1u
#define DELTA_ALPHA_PREMULTIPLIED      2u
#define DELTA_ALPHA_MODE_MASK          0x3u
#define DELTA_ALPHA_FLAG_PREMULTIPLIED 0x1u

/* Результаты конверсии. */
#define DELTA_FMT_CONV_OK              0
#define DELTA_FMT_CONV_UNSUPPORTED    -1
#define DELTA_FMT_CONV_PREMULT_LOSS   -2

static inline int delta_fmt_valid(uint32_t fmt)
{
    return fmt < DELTA_FMT_COUNT;
}

static inline uint32_t delta_fmt_plane_count(uint32_t fmt)
{
    return fmt == DELTA_FMT_NV12 ? 2u : 1u;
}

static inline uint32_t delta_fmt_bytes_per_px(uint32_t fmt)
{
    switch (fmt) {
    case DELTA_FMT_XRGB8888_LE:
    case DELTA_FMT_XBGR8888_LE:
    case DELTA_FMT_ARGB8888_LE:
    case DELTA_FMT_RGBA8888_LE: return 4u;
    case DELTA_FMT_RGB565_LE:   return 2u;
    case DELTA_FMT_A8:          return 1u;
    case DELTA_FMT_RGB8:        return 3u;
    case DELTA_FMT_NV12:        return 0u; /* planar; см. plane_bytes */
    default:                    return 0u;
    }
}

static inline uint32_t delta_fmt_bpp(uint32_t fmt)
{
    switch (fmt) {
    case DELTA_FMT_XRGB8888_LE:
    case DELTA_FMT_XBGR8888_LE:
    case DELTA_FMT_ARGB8888_LE:
    case DELTA_FMT_RGBA8888_LE: return 32u;
    case DELTA_FMT_RGB565_LE:   return 16u;
    case DELTA_FMT_A8:          return 8u;
    case DELTA_FMT_RGB8:        return 24u;
    case DELTA_FMT_NV12:        return 12u; /* average 12 bpp (YUV 4:2:0) */
    default:                    return 0u;
    }
}

/* Размер плоскости в байтах. Для packed-форматов plane должен быть 0;
 * для NV12: plane 0 — Y (width*height), plane 1 — UV-интерлив
 * (ceil(width/2)*ceil(height/2)*2). Возвращает 0 для неверных аргументов. */
static inline uint32_t delta_fmt_plane_bytes(uint32_t fmt, uint32_t width,
                                             uint32_t height, uint32_t plane)
{
    if (!delta_fmt_valid(fmt) || width == 0u || height == 0u)
        return 0u;
    if (fmt == DELTA_FMT_NV12) {
        if (plane == 0u)
            return width * height;
        if (plane == 1u)
            return ((width + 1u) / 2u) * ((height + 1u) / 2u) * 2u;
        return 0u;
    }
    if (plane != 0u)
        return 0u;
    return width * height * delta_fmt_bytes_per_px(fmt);
}

static inline int delta_fmt_has_alpha(uint32_t fmt)
{
    return fmt == DELTA_FMT_ARGB8888_LE || fmt == DELTA_FMT_RGBA8888_LE ||
           fmt == DELTA_FMT_A8;
}

static inline uint32_t delta_fmt_alpha_mode(uint32_t fmt)
{
    if (delta_fmt_has_alpha(fmt))
        return DELTA_ALPHA_STRAIGHT;
    return DELTA_ALPHA_IGNORE;
}

static inline uint32_t delta_fmt_alpha_mode_ex(uint32_t fmt, uint32_t flags)
{
    uint32_t mode = delta_fmt_alpha_mode(fmt);
    if (mode == DELTA_ALPHA_STRAIGHT &&
        (flags & DELTA_ALPHA_FLAG_PREMULTIPLIED) != 0u)
        return DELTA_ALPHA_PREMULTIPLIED;
    return mode;
}

/* Упаковать цвет в слово памяти (для A8 — alpha, для RGB8 — 24-битное
 * слово R | G<<8 | B<<16; для NV12 — 0, конверсия не поддерживается). */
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
    case DELTA_FMT_A8:
        return (uint32_t)a;
    case DELTA_FMT_RGB8:
        return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16);
    case DELTA_FMT_RGBA8888_LE:
        return (uint32_t)r | ((uint32_t)g << 8) |
               ((uint32_t)b << 16) | ((uint32_t)a << 24);
    case DELTA_FMT_NV12:
    default:
        return 0u;
    }
}

/* Распаковать слово памяти в RGB/A. Возвращает 0 при успехе, -1 для
 * NV12/неизвестного формата. Для форматов без альфы A=0xFF. */
static inline int delta_fmt_unpack(uint32_t fmt, uint32_t px,
                                   uint8_t *r, uint8_t *g,
                                   uint8_t *b, uint8_t *a)
{
    uint8_t rr = 0, gg = 0, bb = 0, aa = 0xFF;
    uint32_t v;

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
        /* Расширение с репликацией старших бит: 5->8 и 6->8. */
        v = (px >> 11) & 0x1Fu;
        rr = (uint8_t)((v << 3) | (v >> 2));
        v = (px >> 5) & 0x3Fu;
        gg = (uint8_t)((v << 2) | (v >> 4));
        v = px & 0x1Fu;
        bb = (uint8_t)((v << 3) | (v >> 2));
        break;
    case DELTA_FMT_A8:
        rr = gg = bb = 0u;
        aa = (uint8_t)(px & 0xFFu);
        break;
    case DELTA_FMT_RGB8:
        rr = (uint8_t)(px & 0xFFu);
        gg = (uint8_t)((px >> 8) & 0xFFu);
        bb = (uint8_t)((px >> 16) & 0xFFu);
        break;
    case DELTA_FMT_RGBA8888_LE:
        rr = (uint8_t)(px & 0xFFu);
        gg = (uint8_t)((px >> 8) & 0xFFu);
        bb = (uint8_t)((px >> 16) & 0xFFu);
        aa = (uint8_t)((px >> 24) & 0xFFu);
        break;
    case DELTA_FMT_NV12:
    default:
        return -1;
    }
    if (r) *r = rr;
    if (g) *g = gg;
    if (b) *b = bb;
    if (a) *a = aa;
    return 0;
}

/* Конвертировать один packed-пиксель. Правила:
 * - NV12 пока не конвертируется (YUV-путь — задел, возврат UNSUPPORTED);
 * - если источник с alpha в режиме PREMULTIPLIED, а приёмник без alpha,
 *   возвращается PREMULT_LOSS (не теряем данные молча);
 * - alpha-форматы сохраняют A (straight); без alpha — A=0xFF;
 * - RGB565 расширяется репликацией, RGB8/A8 — по явным правилам. */
static inline int delta_fmt_convert_pixel(uint32_t src_fmt, uint32_t src_px,
                                          uint32_t dst_fmt, uint32_t *dst_px,
                                          uint32_t surface_flags)
{
    uint8_t r = 0, g = 0, b = 0, a = 0xFF;
    if (!dst_px || !delta_fmt_valid(src_fmt) || !delta_fmt_valid(dst_fmt))
        return DELTA_FMT_CONV_UNSUPPORTED;
    if (src_fmt == DELTA_FMT_NV12 || dst_fmt == DELTA_FMT_NV12)
        return DELTA_FMT_CONV_UNSUPPORTED;
    if (delta_fmt_unpack(src_fmt, src_px, &r, &g, &b, &a) != 0)
        return DELTA_FMT_CONV_UNSUPPORTED;
    if (delta_fmt_alpha_mode_ex(src_fmt, surface_flags) ==
            DELTA_ALPHA_PREMULTIPLIED &&
        !delta_fmt_has_alpha(dst_fmt))
        return DELTA_FMT_CONV_PREMULT_LOSS;
    if (!delta_fmt_has_alpha(dst_fmt))
        a = 0xFFu;
    if (dst_fmt == DELTA_FMT_A8) {
        *dst_px = (uint32_t)a;
        return DELTA_FMT_CONV_OK;
    }
    *dst_px = delta_fmt_pack(dst_fmt, r, g, b, a);
    return DELTA_FMT_CONV_OK;
}

/* Конвертировать строку packed-пикселей (без planar NV12). */
static inline int delta_fmt_convert_row(uint32_t src_fmt, const void *src,
                                        uint32_t dst_fmt, void *dst,
                                        uint32_t width, uint32_t flags)
{
    uint32_t i;
    if (!src || !dst || width == 0u ||
        !delta_fmt_valid(src_fmt) || !delta_fmt_valid(dst_fmt) ||
        src_fmt == DELTA_FMT_NV12 || dst_fmt == DELTA_FMT_NV12)
        return DELTA_FMT_CONV_UNSUPPORTED;
    for (i = 0u; i < width; i++) {
        uint32_t spx = 0u, dpx = 0u;
        const uint8_t *sp = (const uint8_t *)src;
        uint8_t *dp = (uint8_t *)dst;
        if (src_fmt == DELTA_FMT_A8) {
            spx = sp[i];
        } else if (src_fmt == DELTA_FMT_RGB8) {
            spx = (uint32_t)sp[i * 3u] |
                  ((uint32_t)sp[i * 3u + 1u] << 8) |
                  ((uint32_t)sp[i * 3u + 2u] << 16);
        } else if (src_fmt == DELTA_FMT_RGB565_LE) {
            spx = (uint32_t)sp[i * 2u] |
                  ((uint32_t)sp[i * 2u + 1u] << 8);
        } else {
            spx = (uint32_t)sp[i * 4u] |
                  ((uint32_t)sp[i * 4u + 1u] << 8) |
                  ((uint32_t)sp[i * 4u + 2u] << 16) |
                  ((uint32_t)sp[i * 4u + 3u] << 24);
        }
        {
            int rc = delta_fmt_convert_pixel(src_fmt, spx, dst_fmt, &dpx,
                                             flags);
            if (rc != DELTA_FMT_CONV_OK)
                return rc;
        }
        if (dst_fmt == DELTA_FMT_A8) {
            dp[i] = (uint8_t)(dpx & 0xFFu);
        } else if (dst_fmt == DELTA_FMT_RGB8) {
            dp[i * 3u] = (uint8_t)(dpx & 0xFFu);
            dp[i * 3u + 1u] = (uint8_t)((dpx >> 8) & 0xFFu);
            dp[i * 3u + 2u] = (uint8_t)((dpx >> 16) & 0xFFu);
        } else if (dst_fmt == DELTA_FMT_RGB565_LE) {
            dp[i * 2u] = (uint8_t)(dpx & 0xFFu);
            dp[i * 2u + 1u] = (uint8_t)((dpx >> 8) & 0xFFu);
        } else {
            dp[i * 4u] = (uint8_t)(dpx & 0xFFu);
            dp[i * 4u + 1u] = (uint8_t)((dpx >> 8) & 0xFFu);
            dp[i * 4u + 2u] = (uint8_t)((dpx >> 16) & 0xFFu);
            dp[i * 4u + 3u] = (uint8_t)((dpx >> 24) & 0xFFu);
        }
    }
    return DELTA_FMT_CONV_OK;
}

#endif /* DELTA_GPU_DELTA_FMT_H */
