/* programs/common/deltagfx.c — реализация независимого Graphics API DeltaOS
 * (целевая архитектура 17.3, GFX-009/GFX-010): поверхности в RAM,
 * fill/blit/blend/blend_add, clipping, damage-tracking, present и
 * backend-контракт (software по умолчанию; VRAM/GPU подключаются ops-ами).
 *
 * Модуль не использует syscall-ов — собирается и тестируется на хосте
 * (tests/test_deltagfx.c), а также компилируется в ядро для drm_wm.
 * Пиксели форматов 32bpp: little-endian word 0xAARRGGBB / 0x00RRGGBB
 * (раскладка байт соответствует drivers/gpu/delta_fmt.h). */

#include "deltagfx.h"

static unsigned dgx_fmt_bpp(uint32_t fmt)
{
    switch (fmt) {
    case DGX_FMT_XRGB8888:
    case DGX_FMT_ARGB8888:
    case DGX_FMT_XBGR8888:
    case DGX_FMT_ABGR8888:
        return 4u;
    default:
        return 0u;
    }
}

static int dgx_fmt_valid(uint32_t fmt)
{
    return fmt < DGX_FMT_COUNT && dgx_fmt_bpp(fmt) != 0u;
}

/* Форматы с собственным альфа-каналом (остальные — XRGB/XBGR, alpha=IGNORE). */
static int dgx_fmt_has_alpha(uint32_t fmt)
{
    return fmt == DGX_FMT_ARGB8888 || fmt == DGX_FMT_ABGR8888;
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
    s->clip.x = 0;
    s->clip.y = 0;
    s->clip.w = width;
    s->clip.h = height;
    s->clip_enabled = 0;
    rc = dgx_surface_validate(s);
    if (rc != DGX_OK)
        s->pixels = 0;
    return rc;
}

void dgx_surface_set_clip(dgx_surface_t *s, int32_t x, int32_t y,
                          uint32_t w, uint32_t h)
{
    if (!s)
        return;
    s->clip.x = x;
    s->clip.y = y;
    s->clip.w = w;
    s->clip.h = h;
    s->clip_enabled = 1;
}

void dgx_surface_reset_clip(dgx_surface_t *s)
{
    if (!s)
        return;
    s->clip.x = 0;
    s->clip.y = 0;
    s->clip.w = s->width;
    s->clip.h = s->height;
    s->clip_enabled = 0;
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

/* Обрезка по границам поверхности и её активной области clip. */
int dgx_surface_clip_rect(const dgx_surface_t *s, dgx_rect_t *r)
{
    int64_t x0, y0, x1, y1, cx0, cy0, cx1, cy1;

    if (!dgx_rect_clip(r, s->width, s->height))
        return 0;
    if (!s->clip_enabled)
        return 1;
    x0 = r->x;
    y0 = r->y;
    x1 = x0 + (int64_t)r->w;
    y1 = y0 + (int64_t)r->h;
    cx0 = s->clip.x;
    cy0 = s->clip.y;
    cx1 = cx0 + (int64_t)s->clip.w;
    cy1 = cy0 + (int64_t)s->clip.h;
    if (x0 < cx0) x0 = cx0;
    if (y0 < cy0) y0 = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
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

/* Чтение/запись пикселя как канонический word 0xAARRGGBB. */
static uint32_t dgx_px_get(const dgx_surface_t *s, uint32_t x, uint32_t y)
{
    const uint8_t *p = s->pixels + (size_t)y * s->stride + (size_t)x * 4u;
    uint32_t r, g, b, a;

    if (s->format == DGX_FMT_XBGR8888 || s->format == DGX_FMT_ABGR8888) {
        r = p[0];
        g = p[1];
        b = p[2];
        a = (s->format == DGX_FMT_ABGR8888) ? (uint32_t)p[3] : 0xFFu;
    } else {
        b = p[0];
        g = p[1];
        r = p[2];
        a = (s->format == DGX_FMT_ARGB8888) ? (uint32_t)p[3] : 0xFFu;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static void dgx_px_put(dgx_surface_t *s, uint32_t x, uint32_t y, uint32_t c)
{
    uint8_t *p = s->pixels + (size_t)y * s->stride + (size_t)x * 4u;
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    uint32_t a = (c >> 24) & 0xFFu;

    if (s->format == DGX_FMT_XBGR8888 || s->format == DGX_FMT_ABGR8888) {
        p[0] = (uint8_t)r;
        p[1] = (uint8_t)g;
        p[2] = (uint8_t)b;
        p[3] = (s->format == DGX_FMT_ABGR8888) ? (uint8_t)a : 0u;
    } else {
        p[0] = (uint8_t)b;
        p[1] = (uint8_t)g;
        p[2] = (uint8_t)r;
        p[3] = (s->format == DGX_FMT_ARGB8888) ? (uint8_t)a : 0u;
    }
}

/* Упаковать канонический цвет 0xAARRGGBB в 32-битное слово памяти формата
 * (little-endian: bytes B,G,R,A/X для ARGB/XRGB; R,G,B,A/X для ABGR/XBGR). */
static uint32_t dgx_pack_word(uint32_t fmt, uint32_t c)
{
    uint32_t r = (c >> 16) & 0xFFu;
    uint32_t g = (c >> 8) & 0xFFu;
    uint32_t b = c & 0xFFu;
    uint32_t a = (c >> 24) & 0xFFu;

    switch (fmt) {
    case DGX_FMT_ARGB8888:
        return (a << 24) | (r << 16) | (g << 8) | b;
    case DGX_FMT_ABGR8888:
        return (a << 24) | (b << 16) | (g << 8) | r;
    case DGX_FMT_XBGR8888:
        return (b << 16) | (g << 8) | r;
    default:
        return (r << 16) | (g << 8) | b;
    }
}

void dgx_fill(dgx_surface_t *dst, dgx_rect_t r, uint32_t color)
{
    uint32_t y, x, word;

    if (dgx_surface_validate(dst) != DGX_OK)
        return;
    if (!dgx_surface_clip_rect(dst, &r))
        return;
    if (!dgx_fmt_has_alpha(dst->format))
        color |= 0xFF000000u;
    word = dgx_pack_word(dst->format, color);
    if ((((uintptr_t)dst->pixels | (uintptr_t)dst->stride) & 3u) == 0u) {
        for (y = 0; y < r.h; y++) {
            uint32_t *row = (uint32_t *)(dst->pixels +
                (size_t)((uint32_t)r.y + y) * dst->stride) +
                (uint32_t)r.x;
            for (x = 0; x < r.w; x++)
                row[x] = word;
        }
        return;
    }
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
    if (!dgx_surface_clip_rect(dst, &clipped))
        return;
    /* Быстрый путь 1:1 (present, прокрутка, копия курсора): без делений
     * на каждый пиксель. Для одинаковых форматов — построчное копирование
     * 32-битных слов (в 20–50 раз быстрее побитового цикла с делением). */
    if (dr.w == sr.w && dr.h == sr.h) {
        int64_t sy0 = (int64_t)sr.y + ((int64_t)clipped.y - dr.y);
        int64_t sx0 = (int64_t)sr.x + ((int64_t)clipped.x - dr.x);
        if (sy0 >= 0 && sx0 >= 0 &&
            (uint64_t)sy0 + clipped.h <= src->height &&
            (uint64_t)sx0 + clipped.w <= src->width) {
            if (dst->format == src->format &&
                (((uintptr_t)dst->pixels | (uintptr_t)src->pixels |
                  (uintptr_t)dst->stride | (uintptr_t)src->stride) & 3u)
                    == 0u) {
                int has_alpha = dgx_fmt_has_alpha(dst->format);
                uint32_t y, x;
                for (y = 0; y < clipped.h; y++) {
                    uint32_t *drow = (uint32_t *)(dst->pixels +
                        (size_t)((uint32_t)clipped.y + y) * dst->stride) +
                        (uint32_t)clipped.x;
                    const uint32_t *srow = (const uint32_t *)(src->pixels +
                        (size_t)((uint32_t)sy0 + y) * src->stride) +
                        (uint32_t)sx0;
                    if (has_alpha) {
                        for (x = 0; x < clipped.w; x++)
                            drow[x] = srow[x];
                    } else {
                        for (x = 0; x < clipped.w; x++)
                            drow[x] = srow[x] & 0x00FFFFFFu;
                    }
                }
                return;
            }
            {
                uint32_t y, x;
                for (y = 0; y < clipped.h; y++) {
                    uint32_t dyv = (uint32_t)clipped.y + y;
                    uint32_t syv = (uint32_t)sy0 + y;
                    for (x = 0; x < clipped.w; x++)
                        dgx_px_put(dst, (uint32_t)clipped.x + x, dyv,
                                   dgx_px_get(src, (uint32_t)sx0 + x, syv));
                }
                return;
            }
        }
    }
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
    if (!dgx_surface_clip_rect(dst, &clipped))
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
            if (!dgx_fmt_has_alpha(dst->format))
                out |= 0xFF000000u;
            dgx_px_put(dst, (uint32_t)dx, (uint32_t)dy, out);
        }
    }
}

void dgx_blend_add(dgx_surface_t *dst, const dgx_surface_t *src,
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
    if (!dgx_surface_clip_rect(dst, &clipped))
        return;
    for (dy = clipped.y; dy < clipped.y + (int32_t)clipped.h; dy++) {
        for (dx = clipped.x; dx < clipped.x + (int32_t)clipped.w; dx++) {
            uint32_t sx, sy, sp, dp;
            uint32_t sr_, sg, sb, dr_, dg, db, r, g, b;
            if (!dgx_map_src(&dr, &sr, dx, dy, &sx, &sy))
                continue;
            if (sx >= src->width || sy >= src->height)
                continue;
            sp = dgx_px_get(src, sx, sy);
            dp = dgx_px_get(dst, (uint32_t)dx, (uint32_t)dy);
            sr_ = (sp >> 16) & 0xFFu;
            sg = (sp >> 8) & 0xFFu;
            sb = sp & 0xFFu;
            dr_ = (dp >> 16) & 0xFFu;
            dg = (dp >> 8) & 0xFFu;
            db = dp & 0xFFu;
            r = dr_ + (uint32_t)(((uint64_t)sr_ * alpha) / 255u);
            g = dg + (uint32_t)(((uint64_t)sg * alpha) / 255u);
            b = db + (uint32_t)(((uint64_t)sb * alpha) / 255u);
            if (r > 255u) r = 255u;
            if (g > 255u) g = 255u;
            if (b > 255u) b = 255u;
            {
                uint32_t da = (dp >> 24) & 0xFFu;
                uint32_t out = (da << 24) | (r << 16) | (g << 8) | b;
                if (!dgx_fmt_has_alpha(dst->format))
                    out |= 0xFF000000u;
                dgx_px_put(dst, (uint32_t)dx, (uint32_t)dy, out);
            }
        }
    }
}

void dgx_damage_init(dgx_damage_t *d)
{
    if (!d)
        return;
    d->count = 0u;
    d->full = 0u;
}

static int dgx_rect_touch_or_overlap(const dgx_rect_t *a, const dgx_rect_t *b)
{
    int64_t ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
    if (!a || !b || a->w == 0u || a->h == 0u || b->w == 0u || b->h == 0u)
        return 0;
    ax0 = a->x;
    ay0 = a->y;
    ax1 = ax0 + (int64_t)a->w;
    ay1 = ay0 + (int64_t)a->h;
    bx0 = b->x;
    by0 = b->y;
    bx1 = bx0 + (int64_t)b->w;
    by1 = by0 + (int64_t)b->h;
    return ax0 <= bx1 && bx0 <= ax1 && ay0 <= by1 && by0 <= ay1;
}

static void dgx_rect_union(dgx_rect_t *a, const dgx_rect_t *b)
{
    int64_t x0, y0, x1, y1;
    if (!a || !b)
        return;
    x0 = a->x;
    y0 = a->y;
    x1 = (int64_t)a->x + (int64_t)a->w;
    y1 = (int64_t)a->y + (int64_t)a->h;
    if ((int64_t)b->x < x0) x0 = b->x;
    if ((int64_t)b->y < y0) y0 = b->y;
    if ((int64_t)b->x + (int64_t)b->w > x1) x1 = (int64_t)b->x + (int64_t)b->w;
    if ((int64_t)b->y + (int64_t)b->h > y1) y1 = (int64_t)b->y + (int64_t)b->h;
    a->x = (int32_t)x0;
    a->y = (int32_t)y0;
    a->w = (uint32_t)(x1 - x0);
    a->h = (uint32_t)(y1 - y0);
}

int dgx_damage_add(dgx_damage_t *d, dgx_rect_t r)
{
    uint32_t i;
    int merged;

    if (!d || r.w == 0u || r.h == 0u)
        return 0;
    if (d->full)
        return 0;
    /* Схлопываем пересекающиеся/касающиеся области, чтобы список не
     * переполнялся от повторных перерисовок одного региона. */
    do {
        merged = 0;
        for (i = 0u; i < d->count; i++) {
            if (dgx_rect_touch_or_overlap(&d->rects[i], &r)) {
                dgx_rect_t merged_rect = d->rects[i];
                dgx_rect_union(&merged_rect, &r);
                d->rects[i] = d->rects[d->count - 1u];
                d->count--;
                r = merged_rect;
                merged = 1;
                break;
            }
        }
    } while (merged);
    if (d->count >= DGX_MAX_DAMAGE) {
        d->full = 1u;
        d->count = 0u;
        return 0;
    }
    d->rects[d->count++] = r;
    return 1;
}

void dgx_damage_clear(dgx_damage_t *d)
{
    if (d) {
        d->count = 0u;
        d->full = 0u;
    }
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
    if (!dmg || dmg->full || dmg->count == 0u) {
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

/* --- backend-контракт ------------------------------------------------ */

static int dgx_sw_fill_op(void *ctx, dgx_surface_t *dst, dgx_rect_t r,
                          uint32_t color)
{
    (void)ctx;
    dgx_fill(dst, r, color);
    return DGX_OK;
}

static int dgx_sw_blit_op(void *ctx, dgx_surface_t *dst,
                          const dgx_surface_t *src,
                          dgx_rect_t dr, dgx_rect_t sr)
{
    (void)ctx;
    dgx_blit(dst, src, dr, sr);
    return DGX_OK;
}

static int dgx_sw_blend_op(void *ctx, dgx_surface_t *dst,
                           const dgx_surface_t *src,
                           dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha)
{
    (void)ctx;
    dgx_blend(dst, src, dr, sr, alpha);
    return DGX_OK;
}

static int dgx_sw_blend_add_op(void *ctx, dgx_surface_t *dst,
                               const dgx_surface_t *src,
                               dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha)
{
    (void)ctx;
    dgx_blend_add(dst, src, dr, sr, alpha);
    return DGX_OK;
}

static int dgx_sw_present_op(void *ctx, dgx_surface_t *dst,
                             const dgx_surface_t *src,
                             const dgx_damage_t *dmg)
{
    (void)ctx;
    dgx_present(dst, src, dmg);
    return DGX_OK;
}

static void dgx_sw_flush_op(void *ctx)
{
    (void)ctx;
}

const dgx_backend_ops_t dgx_sw_ops = {
    .name = "software",
    .fill = dgx_sw_fill_op,
    .blit = dgx_sw_blit_op,
    .blend = dgx_sw_blend_op,
    .blend_add = dgx_sw_blend_add_op,
    .present = dgx_sw_present_op,
    .flush = dgx_sw_flush_op,
};

void dgx_backend_init_sw(dgx_backend_t *b)
{
    if (!b)
        return;
    b->name = "software";
    b->ops = &dgx_sw_ops;
    b->ctx = 0;
}

int dgx_backend_fill(dgx_backend_t *b, dgx_surface_t *dst,
                     dgx_rect_t r, uint32_t color)
{
    if (b && b->ops && b->ops->fill)
        return b->ops->fill(b->ctx, dst, r, color);
    dgx_fill(dst, r, color);
    return DGX_OK;
}

int dgx_backend_blit(dgx_backend_t *b, dgx_surface_t *dst,
                     const dgx_surface_t *src, dgx_rect_t dr, dgx_rect_t sr)
{
    if (b && b->ops && b->ops->blit)
        return b->ops->blit(b->ctx, dst, src, dr, sr);
    dgx_blit(dst, src, dr, sr);
    return DGX_OK;
}

int dgx_backend_blend(dgx_backend_t *b, dgx_surface_t *dst,
                      const dgx_surface_t *src, dgx_rect_t dr, dgx_rect_t sr,
                      uint32_t alpha)
{
    if (b && b->ops && b->ops->blend)
        return b->ops->blend(b->ctx, dst, src, dr, sr, alpha);
    dgx_blend(dst, src, dr, sr, alpha);
    return DGX_OK;
}

int dgx_backend_blend_add(dgx_backend_t *b, dgx_surface_t *dst,
                          const dgx_surface_t *src, dgx_rect_t dr,
                          dgx_rect_t sr, uint32_t alpha)
{
    if (b && b->ops && b->ops->blend_add)
        return b->ops->blend_add(b->ctx, dst, src, dr, sr, alpha);
    dgx_blend_add(dst, src, dr, sr, alpha);
    return DGX_OK;
}

int dgx_backend_present(dgx_backend_t *b, dgx_surface_t *dst,
                        const dgx_surface_t *src,
                        const dgx_damage_t *dmg)
{
    if (b && b->ops && b->ops->present)
        return b->ops->present(b->ctx, dst, src, dmg);
    dgx_present(dst, src, dmg);
    return DGX_OK;
}

void dgx_backend_flush(dgx_backend_t *b)
{
    if (b && b->ops && b->ops->flush)
        b->ops->flush(b->ctx);
}
