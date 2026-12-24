#ifndef DELTA_GPU_PLANE_H
#define DELTA_GPU_PLANE_H

#include <stdint.h>

/* drivers/gpu/gpu_plane.h — общие 2D-операции и программная cursor plane
 * (пункт 9.5.4). Header-only, без зависимостей от ядра/драйверных syscall:
 * используется видеодрайверами (qemu-vga, stdvga, vboxvideo), сервисом
 * drm-kms и host-тестом test_gpu_contract.c.
 *
 * Аппаратные плоскости (при наличии) программируются драйвером; эта
 * библиотека даёт честный software fallback:
 *   - fill/copy/blit_locked по отображённому framebuffer (форматы BGR/RGB);
 *   - cursor plane BO 64x64 ARGB: сохранение фона под курсором, alpha-
 *     блендинг, восстановление при перемещении/скрытии;
 *   - vblank-пейсер по частоте refresh (без аппаратного IRQ). */

#define GPU_PLANE_FMT_BGR              0u /* 0x00RRGGBB в памяти B,G,R,X */
#define GPU_PLANE_FMT_RGB              1u /* 0x00BBGGRR в памяти R,G,B,X */
#define GPU_PLANE_CURSOR_MAX           64u
#define GPU_PLANE_CURSOR_PIXELS        (GPU_PLANE_CURSOR_MAX * GPU_PLANE_CURSOR_MAX)
#define GPU_PLANE_CURSOR_BYTES         (GPU_PLANE_CURSOR_PIXELS * 4u)
#define GPU_PLANE_REFRESH_DEFAULT_HZ   60u

static inline uint32_t gpu_plane_swap_rb(uint32_t p)
{
    return (p & 0xFF000000u) |
           ((p & 0x00FF0000u) >> 16) |
           (p & 0x0000FF00u) |
           ((p & 0x000000FFu) << 16);
}

static inline uint32_t gpu_plane_pixel_pack(uint32_t argb, uint32_t format)
{
    uint32_t p = argb & 0x00FFFFFFu;
    return format == GPU_PLANE_FMT_RGB ? gpu_plane_swap_rb(p) : p;
}

static inline uint32_t gpu_plane_blend_pixel(uint32_t dst_raw, uint32_t src_argb,
                                             uint32_t format)
{
    uint32_t a = (src_argb >> 24) & 0xFFu;
    uint32_t dst;
    uint32_t sr, sg, sb, dr, dg, db, r, g, b;

    if (a == 0u)
        return dst_raw;
    if (a == 0xFFu)
        return gpu_plane_pixel_pack(src_argb, format);
    dst = format == GPU_PLANE_FMT_RGB ? gpu_plane_swap_rb(dst_raw) : dst_raw;
    sr = (src_argb >> 16) & 0xFFu;
    sg = (src_argb >> 8) & 0xFFu;
    sb = src_argb & 0xFFu;
    dr = (dst >> 16) & 0xFFu;
    dg = (dst >> 8) & 0xFFu;
    db = dst & 0xFFu;
    r = (sr * a + dr * (255u - a) + 127u) / 255u;
    g = (sg * a + dg * (255u - a) + 127u) / 255u;
    b = (sb * a + db * (255u - a) + 127u) / 255u;
    dst = (r << 16) | (g << 8) | b;
    return format == GPU_PLANE_FMT_RGB ? gpu_plane_swap_rb(dst) : dst;
}

static inline int gpu_plane_format_valid(uint32_t format)
{
    return format == GPU_PLANE_FMT_BGR || format == GPU_PLANE_FMT_RGB;
}

static inline int gpu_plane_fill(uint8_t *fb, uint32_t fb_w, uint32_t fb_h,
                                 uint32_t pitch, uint32_t format,
                                 int32_t x, int32_t y, uint32_t w, uint32_t h,
                                 uint32_t argb)
{
    int64_t x0, y0, x1, y1, ip;
    uint32_t p;

    if (!fb || pitch < fb_w * 4u || !gpu_plane_format_valid(format) ||
        w == 0u || h == 0u)
        return -1;
    x0 = x;
    y0 = y;
    x1 = x0 + (int64_t)w;
    y1 = y0 + (int64_t)h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)fb_w) x1 = fb_w;
    if (y1 > (int64_t)fb_h) y1 = fb_h;
    if (x0 >= x1 || y0 >= y1)
        return 0;
    p = gpu_plane_pixel_pack(argb, format);
    for (ip = y0; ip < y1; ip++) {
        uint32_t *row = (uint32_t *)(fb + (uint64_t)ip * pitch);
        int64_t ix;
        for (ix = x0; ix < x1; ix++)
            row[ix] = p;
    }
    return 0;
}

static inline int gpu_plane_copy(uint8_t *fb, uint32_t fb_w, uint32_t fb_h,
                                 uint32_t pitch, uint32_t format,
                                 uint32_t sx, uint32_t sy,
                                 uint32_t dx, uint32_t dy,
                                 uint32_t w, uint32_t h)
{
    uint32_t stride, rows = 0u;
    int32_t rstep;

    (void)format;
    if (!fb || pitch < fb_w * 4u || w == 0u || h == 0u)
        return -1;
    if (sx >= fb_w || sy >= fb_h || dx >= fb_w || dy >= fb_h)
        return -1;
    if (w > fb_w - sx || w > fb_w - dx ||
        h > fb_h - sy || h > fb_h - dy)
        return -1;
    stride = pitch / 4u;
    rstep = (dy > sy) ? -1 : 1;
    for (rows = 0u; rows < h; rows++) {
        uint32_t rr = (rstep < 0) ? (h - 1u - rows) : rows;
        uint32_t *s = (uint32_t *)(fb + (uint64_t)(sy + rr) * pitch) + sx;
        uint32_t *d = (uint32_t *)(fb + (uint64_t)(dy + rr) * pitch) + dx;
        if (dy == sy && dx > sx) {
            uint32_t n = w;
            while (n) {
                n--;
                d[n] = s[n];
            }
        } else {
            for (uint32_t k = 0u; k < w; k++)
                d[k] = s[k];
        }
    }
    (void)stride;
    return 0;
}

static inline int gpu_plane_blit(uint8_t *fb, uint32_t fb_w, uint32_t fb_h,
                                 uint32_t pitch, uint32_t format,
                                 uint32_t dx, uint32_t dy,
                                 const uint32_t *src, uint32_t w, uint32_t h)
{
    uint32_t x, y;

    if (!fb || !src || pitch < fb_w * 4u || w == 0u || h == 0u ||
        !gpu_plane_format_valid(format))
        return -1;
    if (dx >= fb_w || dy >= fb_h || w > fb_w - dx || h > fb_h - dy)
        return -1;
    for (y = 0u; y < h; y++) {
        uint32_t *d = (uint32_t *)(fb + (uint64_t)(dy + y) * pitch) + dx;
        const uint32_t *s = src + (uint64_t)y * w;
        for (x = 0u; x < w; x++)
            d[x] = gpu_plane_pixel_pack(s[x] | 0xFF000000u, format);
    }
    return 0;
}

typedef struct gpu_sw_cursor {
    int saved;
    int visible;
    int32_t saved_x;
    int32_t saved_y;
    uint32_t saved_w;
    uint32_t saved_h;
    uint32_t backup[GPU_PLANE_CURSOR_PIXELS];
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    int32_t hot_x;
    int32_t hot_y;
} gpu_sw_cursor_t;

static inline void gpu_sw_cursor_reset(gpu_sw_cursor_t *cur)
{
    uint32_t i;
    if (!cur)
        return;
    cur->saved = 0;
    cur->visible = 0;
    cur->saved_x = 0;
    cur->saved_y = 0;
    cur->saved_w = 0;
    cur->saved_h = 0;
    cur->x = 0;
    cur->y = 0;
    cur->width = 0;
    cur->height = 0;
    cur->hot_x = 0;
    cur->hot_y = 0;
    for (i = 0; i < GPU_PLANE_CURSOR_PIXELS; i++)
        cur->backup[i] = 0u;
}

static inline int gpu_sw_cursor_restore(uint8_t *fb, uint32_t fb_w,
                                        uint32_t fb_h, uint32_t pitch,
                                        gpu_sw_cursor_t *cur)
{
    uint32_t x, y;

    if (!cur || !cur->saved)
        return 0;
    if (fb && pitch >= fb_w * 4u) {
        for (y = 0u; y < cur->saved_h; y++) {
            int64_t fy = (int64_t)cur->saved_y + (int64_t)y;
            uint32_t *row;
            if (fy < 0 || fy >= (int64_t)fb_h)
                continue;
            row = (uint32_t *)(fb + (uint64_t)fy * pitch);
            for (x = 0u; x < cur->saved_w; x++) {
                int64_t fx = (int64_t)cur->saved_x + (int64_t)x;
                if (fx < 0 || fx >= (int64_t)fb_w)
                    continue;
                row[fx] = cur->backup[y * cur->saved_w + x];
            }
        }
    }
    cur->saved = 0;
    cur->visible = 0;
    return 0;
}

static inline int gpu_sw_cursor_update(uint8_t *fb, uint32_t fb_w,
                                       uint32_t fb_h, uint32_t pitch,
                                       uint32_t format, gpu_sw_cursor_t *cur,
                                       int32_t x, int32_t y,
                                       uint32_t w, uint32_t h,
                                       int32_t hot_x, int32_t hot_y,
                                       const uint32_t *argb)
{
    int64_t x0, y0, x1, y1;
    uint32_t cw, ch;

    if (!cur)
        return -1;
    (void)gpu_sw_cursor_restore(fb, fb_w, fb_h, pitch, cur);
    if (!fb || !argb || w == 0u || h == 0u ||
        !gpu_plane_format_valid(format) || pitch < fb_w * 4u)
        return 0;
    if (w > GPU_PLANE_CURSOR_MAX)
        w = GPU_PLANE_CURSOR_MAX;
    if (h > GPU_PLANE_CURSOR_MAX)
        h = GPU_PLANE_CURSOR_MAX;
    cur->x = x;
    cur->y = y;
    cur->width = w;
    cur->height = h;
    cur->hot_x = hot_x;
    cur->hot_y = hot_y;
    cur->visible = 1;
    x0 = x;
    y0 = y;
    x1 = x0 + (int64_t)w;
    y1 = y0 + (int64_t)h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int64_t)fb_w) x1 = fb_w;
    if (y1 > (int64_t)fb_h) y1 = fb_h;
    if (x0 >= x1 || y0 >= y1)
        return 0;
    cw = (uint32_t)(x1 - x0);
    ch = (uint32_t)(y1 - y0);
    cur->saved = 1;
    cur->saved_x = (int32_t)x0;
    cur->saved_y = (int32_t)y0;
    cur->saved_w = cw;
    cur->saved_h = ch;
    for (uint32_t ry = 0u; ry < ch; ry++) {
        int64_t fy = y0 + (int64_t)ry;
        uint32_t *row = (uint32_t *)(fb + (uint64_t)fy * pitch);
        for (uint32_t rx = 0u; rx < cw; rx++) {
            int64_t fx = x0 + (int64_t)rx;
            uint32_t sx = (uint32_t)(fx - x);
            uint32_t sy = (uint32_t)(fy - y);
            uint32_t dst = row[fx];
            uint32_t src = argb[(uint64_t)sy * w + sx];
            cur->backup[ry * cw + rx] = dst;
            if (((src >> 24) & 0xFFu) != 0u)
                row[fx] = gpu_plane_blend_pixel(dst, src, format);
        }
    }
    return 0;
}

typedef struct gpu_vblank_pacer {
    uint32_t last_ms;
    uint32_t period_ms;
} gpu_vblank_pacer_t;

static inline void gpu_vblank_init(gpu_vblank_pacer_t *p, uint32_t refresh_hz)
{
    if (!p)
        return;
    p->last_ms = 0u;
    p->period_ms = refresh_hz ? (1000u / refresh_hz) : 0u;
    if (p->period_ms == 0u)
        p->period_ms = 1000u / GPU_PLANE_REFRESH_DEFAULT_HZ;
}

static inline uint32_t gpu_vblank_next_ms(const gpu_vblank_pacer_t *p,
                                          uint32_t now_ms)
{
    uint32_t period = (p && p->period_ms) ? p->period_ms : 16u;
    uint32_t next;

    if (!p || p->last_ms == 0u)
        return now_ms;
    next = p->last_ms + period;
    if ((int32_t)(next - now_ms) <= 0)
        return now_ms;
    return next;
}

static inline void gpu_vblank_mark(gpu_vblank_pacer_t *p, uint32_t now_ms)
{
    if (p)
        p->last_ms = now_ms ? now_ms : 1u;
}

#endif /* DELTA_GPU_PLANE_H */
