/* programs/common/deltagfx.c — реализация независимого Graphics API DeltaOS
 * (целевая архитектура 17.3, GFX-009/GFX-010): поверхности в RAM,
 * fill/blit/blend (src-over), clipping, damage-tracking, present.
 *
 * Модуль не использует syscall-ов — собирается и тестируется на хосте
 * (tests/test_deltagfx.c). Пиксели форматов 32bpp: bytes B,G,R,A/X
 * (little-endian word 0xAARRGGBB / 0x00RRGGBB, как в delta_fmt.h). */

#include "deltagfx.h"

static unsigned dgx_fmt_bpp(uint32_t fmt)
{
    switch (fmt) {
    case DGX_FMT_XRGB8888:
    case DGX_FMT_ARGB8888:
        return 4u;
    default:
        return 0u;
    }
}

static int dgx_fmt_valid(uint32_t fmt)
{
    return fmt < DGX_FMT_COUNT && dgx_fmt_bpp(fmt) != 0u;
}

int dgx_surface_validate(const dgx_surface_t *s)
{
    uint64_t need;

    if (!s || !s->pixels)
        return DGX_ERR_INVALID;
    if (s->width == 0u || s->height == 0u)
        return DGX_ERR_INVALID;
    if (s->width > DGX_MAX_DIM || s->height > DGX_MAX_DIM)
        return DGX_ERR_BOUNDS;
    if (!dgx_fmt_valid(s->format))
        return DGX_ERR_FORMAT;
    need = (uint64_t)s->width * dgx_fmt_bpp(s->format);
    if (need > 0xFFFFFFFFu || (uint64_t)s->stride < need)
        return DGX_ERR_BOUNDS;
    if ((uint64_t)s->stride * (uint64_t)s->height > 0x7FFFFFFFULL)
        return DGX_ERR_OVERFLOW;
    return DGX_OK;
}

uint64_t dgx_surface_bytes(const dgx_surface_t *s)
{
    if (dgx_surface_validate(s) != DGX_OK)
        return 0;
    return (uint64_t)s->stride * (uint64_t)s->height;
}

int dgx_surface_init(dgx_surface_t *s, uint8_t *pixels,
                     uint32_t width, uint32_t height,
                     uint32_t stride, uint32_t format, uint32_t flags)
{
    int rc;

    if (!s)
        return DGX_ERR_INVALID;
    s->pixels = pixels;
    s->width = width;
    s->height = height;
    s->stride = stride;
    s->format = format;
    s->flags = flags;
    rc = dgx_surface_validate(s);
    if (rc != DGX_OK)
        s->pixels = 0;
    return rc;
}

int dgx_rect_clip(dgx_rect_t *r, uint32_t bound_w, uint32_t bound_h)
{
    int64_t x0, y0, x1, y1;

    if (!r)
        return 0;
    if (r->w == 0u || r->h == 0u) {
        r->w = 0u;
        r->h = 0u;
        return 0;
    }
    x0 = r->x;
    y0 = r->y;
    x1 = x0 + (int64_t)r->w;
    y1 = y0 + (int64_t)r->h;
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int64_t)bound_w)
        x1 = (int64_t)bound_w;
    if (y1 > (int64_t)bound_h)
        y1 = (int64_t)bound_h;
    if (x1 <= x0 || y1 <= y0) {
        r->x = 0;
        r->y = 0;
        r->w = 0u;
        r->h = 0u;
        return 0;
    }
    r->x = (int32_t)x0;
    r->y = (int32_t)y0;
    r->w = (uint32_t)(x1 - x0);
    r->h = (uint32_t)(y1 - y0);
    return 1;
}

/* Чтение/запись пикселя как word 0xAARRGGBB (bytes: B,G,R,A). */
static uint32_t dgx_px_get(const dgx_surface_t *s, uint32_t x, uint32_t y)
{
    const uint8_t *p = s->pixels + (size_t)y * s->stride + (size_t)x * 4u;
    uint32_t a = (s->format == DGX_FMT_ARGB8888) ? (uint32_t)p[3] : 0xFFu;
    return (a << 24) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[1] << 8) | (uint32_t)p[0];
}

static void dgx_px_put(dgx_surface_t *s, uint32_t x, uint32_t y, uint32_t c)
{
    uint8_t *p = s->pixels + (size_t)y * s->stride + (size_t)x * 4u;
    p[0] = (uint8_t)(c & 0xFFu);
    p[1] = (uint8_t)((c >> 8) & 0xFFu);
    p[2] = (uint8_t)((c >> 16) & 0xFFu);
    p[3] = (s->format == DGX_FMT_ARGB8888) ? (uint8_t)((c >> 24) & 0xFFu) : 0u;
}

void dgx_fill(dgx_surface_t *dst, dgx_rect_t r, uint32_t color)
{
    uint32_t y, x;

    if (dgx_surface_validate(dst) != DGX_OK)
        return;
    if (!dgx_rect_clip(&r, dst->width, dst->height))
        return;
    if (dst->format == DGX_FMT_XRGB8888)
        color |= 0xFF000000u;
    for (y = 0; y < r.h; y++) {
        uint32_t py = (uint32_t)r.y + y;
        for (x = 0; x < r.w; x++)
            dgx_px_put(dst, (uint32_t)r.x + x, py, color);
    }
}

/* Отображение пикселя dst(dx,dy) в источник (sr) при масштабировании. */
static int dgx_map_src(const dgx_rect_t *dr, const dgx_rect_t *sr,
                       int32_t dx, int32_t dy,
                       uint32_t *sx_out, uint32_t *sy_out)
{
    uint64_t ox, oy;

    if (dr->w == 0u || dr->h == 0u || sr->w == 0u || sr->h == 0u)
        return 0;
    ox = (uint64_t)(dx - dr->x);
    oy = (uint64_t)(dy - dr->y);
    {
        uint64_t sx = (uint64_t)sr->x + ox * (uint64_t)sr->w / (uint64_t)dr->w;
        uint64_t sy = (uint64_t)sr->y + oy * (uint64_t)sr->h / (uint64_t)dr->h;
        *sx_out = (uint32_t)sx;
        *sy_out = (uint32_t)sy;
    }
    return 1;
}

void dgx_blit(dgx_surface_t *dst, const dgx_surface_t *src,
              dgx_rect_t dr, dgx_rect_t sr)
{
    dgx_rect_t clipped;
    int32_t dx, dy;

    if (dgx_surface_validate(dst) != DGX_OK ||
        dgx_surface_validate(src) != DGX_OK)
        return;
    if (dr.w == 0u || dr.h == 0u || sr.w == 0u || sr.h == 0u)
        return;
    clipped = dr;
    if (!dgx_rect_clip(&clipped, dst->width, dst->height))
        return;
    for (dy = clipped.y; dy < clipped.y + (int32_t)clipped.h; dy++) {
        for (dx = clipped.x; dx < clipped.x + (int32_t)clipped.w; dx++) {
            uint32_t sx, sy;
            if (!dgx_map_src(&dr, &sr, dx, dy, &sx, &sy))
                continue;
            if (sx >= src->width || sy >= src->height)
                continue;
            dgx_px_put(dst, (uint32_t)dx, (uint32_t)dy,
                       dgx_px_get(src, sx, sy));
        }
    }
}

void dgx_blend(dgx_surface_t *dst, const dgx_surface_t *src,
               dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha)
{
    dgx_rect_t clipped;
    int32_t dx, dy;

    if (dgx_surface_validate(dst) != DGX_OK ||
        dgx_surface_validate(src) != DGX_OK)
        return;
    if (dr.w == 0u || dr.h == 0u || sr.w == 0u || sr.h == 0u)
        return;
    if (alpha > 255u)
        alpha = 255u;
    clipped = dr;
    if (!dgx_rect_clip(&clipped, dst->width, dst->height))
        return;
    for (dy = clipped.y; dy < clipped.y + (int32_t)clipped.h; dy++) {
        for (dx = clipped.x; dx < clipped.x + (int32_t)clipped.w; dx++) {
            uint32_t sx, sy, sp, dp, a, out;
            uint32_t sr_, sg, sb, dr_, dg, db;
            if (!dgx_map_src(&dr, &sr, dx, dy, &sx, &sy))
                continue;
            if (sx >= src->width || sy >= src->height)
                continue;
            sp = dgx_px_get(src, sx, sy);
            dp = dgx_px_get(dst, (uint32_t)dx, (uint32_t)dy);
            a = ((sp >> 24) & 0xFFu) * alpha / 255u;
            sr_ = (sp >> 16) & 0xFFu;
            sg = (sp >> 8) & 0xFFu;
            sb = sp & 0xFFu;
            dr_ = (dp >> 16) & 0xFFu;
            dg = (dp >> 8) & 0xFFu;
            db = dp & 0xFFu;
            {
                uint32_t r = (sr_ * a + dr_ * (255u - a)) / 255u;
                uint32_t g = (sg * a + dg * (255u - a)) / 255u;
                uint32_t b = (sb * a + db * (255u - a)) / 255u;
                uint32_t da = (dp >> 24) & 0xFFu;
                uint32_t oa = a + da * (255u - a) / 255u;
                out = (oa << 24) | (r << 16) | (g << 8) | b;
            }
            if (dst->format == DGX_FMT_XRGB8888)
                out |= 0xFF000000u;
            dgx_px_put(dst, (uint32_t)dx, (uint32_t)dy, out);
        }
    }
}

void dgx_damage_init(dgx_damage_t *d)
{
    if (!d)
        return;
    d->count = 0u;
}

int dgx_damage_add(dgx_damage_t *d, dgx_rect_t r)
{
    if (!d || r.w == 0u || r.h == 0u)
        return 0;
    if (d->count >= DGX_MAX_DAMAGE)
        return 0;
    d->rects[d->count++] = r;
    return 1;
}

void dgx_damage_clear(dgx_damage_t *d)
{
    if (d)
        d->count = 0u;
}

void dgx_present(dgx_surface_t *dst, const dgx_surface_t *src,
                 const dgx_damage_t *dmg)
{
    dgx_rect_t full;
    uint32_t i;

    if (dgx_surface_validate(dst) != DGX_OK ||
        dgx_surface_validate(src) != DGX_OK)
        return;
    if (dst->width != src->width || dst->height != src->height)
        return;
    if (!dmg || dmg->count == 0u) {
        full.x = 0;
        full.y = 0;
        full.w = dst->width;
        full.h = dst->height;
        dgx_blit(dst, src, full, full);
        return;
    }
    for (i = 0; i < dmg->count && i < DGX_MAX_DAMAGE; i++) {
        dgx_rect_t r = dmg->rects[i];
        if (!dgx_rect_clip(&r, dst->width, dst->height))
            continue;
        dgx_blit(dst, src, r, r);
    }
}

int dgx_present_compatible(const dgx_surface_t *dst, const dgx_surface_t *src)
{
    if (dgx_surface_validate(dst) != DGX_OK ||
        dgx_surface_validate(src) != DGX_OK)
        return 0;
    if (dst->width != src->width || dst->height != src->height)
        return 0;
    return dgx_fmt_valid(dst->format) && dgx_fmt_valid(src->format);
}
