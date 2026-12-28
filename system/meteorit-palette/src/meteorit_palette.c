/* meteorit_palette.c — конвертация цветовой палитры между форматами.
 * Внутреннее представление — 0x00RRGGBB; поддерживаются RGB/BGR888,
 * RGB/BGR565, RGB332, ARGB/RGBA/ABGR/BGRA8888. */
#include "meteorit_palette.h"

#include "libdelta.h"

static void mp_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static int mp_eq(const char *a, const char *b)
{
    unsigned i = 0u;
    while (a && b && a[i] && b[i]) {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb)
            return 0;
        i++;
    }
    return a && b && a[i] == '\0' && b[i] == '\0';
}

const char *meteorit_palette_format_name(meteorit_palette_format_t fmt)
{
    switch (fmt) {
    case METEORIT_PALETTE_RGB888: return "rgb888";
    case METEORIT_PALETTE_BGR888: return "bgr888";
    case METEORIT_PALETTE_RGB565: return "rgb565";
    case METEORIT_PALETTE_BGR565: return "bgr565";
    case METEORIT_PALETTE_RGB332: return "rgb332";
    case METEORIT_PALETTE_ARGB8888: return "argb8888";
    case METEORIT_PALETTE_RGBA8888: return "rgba8888";
    case METEORIT_PALETTE_ABGR8888: return "abgr8888";
    case METEORIT_PALETTE_BGRA8888: return "bgra8888";
    default: return "unknown";
    }
}

int meteorit_palette_format_from_name(const char *name,
                                      meteorit_palette_format_t *out)
{
    if (!name || !out)
        return 0;
    if (mp_eq(name, "rgb888") || mp_eq(name, "rgb")) *out = METEORIT_PALETTE_RGB888;
    else if (mp_eq(name, "bgr888") || mp_eq(name, "bgr")) *out = METEORIT_PALETTE_BGR888;
    else if (mp_eq(name, "rgb565") || mp_eq(name, "565")) *out = METEORIT_PALETTE_RGB565;
    else if (mp_eq(name, "bgr565")) *out = METEORIT_PALETTE_BGR565;
    else if (mp_eq(name, "rgb332") || mp_eq(name, "332")) *out = METEORIT_PALETTE_RGB332;
    else if (mp_eq(name, "argb8888") || mp_eq(name, "argb")) *out = METEORIT_PALETTE_ARGB8888;
    else if (mp_eq(name, "rgba8888") || mp_eq(name, "rgba")) *out = METEORIT_PALETTE_RGBA8888;
    else if (mp_eq(name, "abgr8888") || mp_eq(name, "abgr")) *out = METEORIT_PALETTE_ABGR8888;
    else if (mp_eq(name, "bgra8888") || mp_eq(name, "bgra")) *out = METEORIT_PALETTE_BGRA8888;
    else return 0;
    return 1;
}

static uint32_t mp_unpack(uint32_t c, meteorit_palette_format_t fmt)
{
    uint32_t r, g, b;
    switch (fmt) {
    case METEORIT_PALETTE_RGB888:
        r = (c >> 16) & 0xFFu; g = (c >> 8) & 0xFFu; b = c & 0xFFu; break;
    case METEORIT_PALETTE_BGR888:
        b = (c >> 16) & 0xFFu; g = (c >> 8) & 0xFFu; r = c & 0xFFu; break;
    case METEORIT_PALETTE_RGB565:
        r = ((c >> 11) & 0x1Fu) * 255u / 31u;
        g = ((c >> 5) & 0x3Fu) * 255u / 63u;
        b = (c & 0x1Fu) * 255u / 31u; break;
    case METEORIT_PALETTE_BGR565:
        b = ((c >> 11) & 0x1Fu) * 255u / 31u;
        g = ((c >> 5) & 0x3Fu) * 255u / 63u;
        r = (c & 0x1Fu) * 255u / 31u; break;
    case METEORIT_PALETTE_RGB332:
        r = ((c >> 5) & 7u) * 255u / 7u;
        g = ((c >> 2) & 7u) * 255u / 7u;
        b = (c & 3u) * 255u / 3u; break;
    case METEORIT_PALETTE_ARGB8888:
        r = (c >> 16) & 0xFFu; g = (c >> 8) & 0xFFu; b = c & 0xFFu; break;
    case METEORIT_PALETTE_RGBA8888:
        r = (c >> 24) & 0xFFu; g = (c >> 16) & 0xFFu; b = (c >> 8) & 0xFFu; break;
    case METEORIT_PALETTE_ABGR8888:
        r = (c >> 0) & 0xFFu; g = (c >> 8) & 0xFFu; b = (c >> 16) & 0xFFu; break;
    case METEORIT_PALETTE_BGRA8888:
        b = (c >> 24) & 0xFFu; g = (c >> 16) & 0xFFu; r = (c >> 8) & 0xFFu; break;
    default:
        r = (c >> 16) & 0xFFu; g = (c >> 8) & 0xFFu; b = c & 0xFFu; break;
    }
    return (r << 16) | (g << 8) | b;
}

uint32_t meteorit_palette_convert_color(uint32_t color,
                                        meteorit_palette_format_t in_fmt,
                                        meteorit_palette_format_t out_fmt)
{
    uint32_t rgb = mp_unpack(color, in_fmt);
    uint32_t r = (rgb >> 16) & 0xFFu;
    uint32_t g = (rgb >> 8) & 0xFFu;
    uint32_t b = rgb & 0xFFu;
    switch (out_fmt) {
    case METEORIT_PALETTE_RGB888:
        return rgb;
    case METEORIT_PALETTE_BGR888:
        return (b << 16) | (g << 8) | r;
    case METEORIT_PALETTE_RGB565:
        return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    case METEORIT_PALETTE_BGR565:
        return ((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3);
    case METEORIT_PALETTE_RGB332:
        return ((r >> 5) << 5) | ((g >> 5) << 2) | (b >> 6);
    case METEORIT_PALETTE_ARGB8888:
        return 0xFF000000u | rgb;
    case METEORIT_PALETTE_RGBA8888:
        return (r << 24) | (g << 16) | (b << 8) | 0xFFu;
    case METEORIT_PALETTE_ABGR8888:
        return 0xFF000000u | (b << 16) | (g << 8) | r;
    case METEORIT_PALETTE_BGRA8888:
        return (b << 24) | (g << 16) | (r << 8) | 0xFFu;
    default:
        return rgb;
    }
}

void meteorit_palette_convert(const meteorit_palette_t *in,
                              meteorit_palette_format_t in_fmt,
                              meteorit_palette_format_t out_fmt,
                              meteorit_palette_t *out)
{
    uint32_t i, n;
    if (!in || !out)
        return;
    mp_zero(out, (uint32_t)sizeof(*out));
    n = in->count > 256u ? 256u : in->count;
    out->count = n;
    for (i = 0u; i < n; i++)
        out->colors[i] = meteorit_palette_convert_color(in->colors[i],
                                                        in_fmt, out_fmt);
}

int meteorit_palette_parse_rgb888(const uint8_t *data, uint32_t len,
                                  meteorit_palette_t *out)
{
    uint32_t n, i;
    if (!data || !out || len < 3u || len % 3u != 0u)
        return 0;
    n = len / 3u;
    if (n > 256u)
        n = 256u;
    mp_zero(out, (uint32_t)sizeof(*out));
    out->count = n;
    for (i = 0u; i < n; i++)
        out->colors[i] = ((uint32_t)data[i * 3u] << 16) |
                         ((uint32_t)data[i * 3u + 1u] << 8) |
                         (uint32_t)data[i * 3u + 2u];
    return 1;
}
