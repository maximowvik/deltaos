/* programs/common/deltagfx_render.c — software renderer и double-buffer
 * swap-chain для GFX-010. Модуль не использует syscall-ов и собирается на
 * host (tests/test_deltagfx_golden.c). */

#include "deltagfx_render.h"

typedef struct dgx_clip_save {
    dgx_rect_t clip;
    int enabled;
} dgx_clip_save_t;

static void dgx_renderer_clip_intersect(dgx_rect_t *out,
                                        const dgx_rect_t *a,
                                        const dgx_rect_t *b)
{
    int64_t x0, y0, x1, y1, bx0, by0, bx1, by1;

    x0 = a->x;
    y0 = a->y;
    x1 = x0 + (int64_t)a->w;
    y1 = y0 + (int64_t)a->h;
    bx0 = b->x;
    by0 = b->y;
    bx1 = bx0 + (int64_t)b->w;
    by1 = by0 + (int64_t)b->h;
    if (x0 < bx0) x0 = bx0;
    if (y0 < by0) y0 = by0;
    if (x1 > bx1) x1 = bx1;
    if (y1 > by1) y1 = by1;
    if (x1 <= x0 || y1 <= y0) {
        out->x = 0;
        out->y = 0;
        out->w = 0u;
        out->h = 0u;
        return;
    }
    out->x = (int32_t)x0;
    out->y = (int32_t)y0;
    out->w = (uint32_t)(x1 - x0);
    out->h = (uint32_t)(y1 - y0);
}

/* Объединяет clip renderer-а с clip поверхности и возвращает 1, если
 * destination не пуст. Сохранённый clip поверхности восстанавливается
 * вызывающим после backend-операции. */
static int dgx_renderer_begin_op(dgx_renderer_t *r, dgx_rect_t dest,
                                 dgx_rect_t *clipped,
                                 dgx_clip_save_t *save)
{
    if (!r || !r->target || dgx_surface_validate(r->target) != DGX_OK)
        return DGX_ERR_INVALID;
    save->clip = r->target->clip;
    save->enabled = r->target->clip_enabled;
    if (r->clip_enabled) {
        dgx_rect_t effective = r->clip;
        if (r->target->clip_enabled)
            dgx_renderer_clip_intersect(&effective, &r->clip,
                                        &r->target->clip);
        r->target->clip = effective;
        r->target->clip_enabled = 1;
    }
    *clipped = dest;
    if (!dgx_surface_clip_rect(r->target, clipped)) {
        r->target->clip = save->clip;
        r->target->clip_enabled = save->enabled;
        r->clipped_ops++;
        return 0;
    }
    return 1;
}

static void dgx_renderer_end_op(dgx_renderer_t *r, const dgx_clip_save_t *save)
{
    r->target->clip = save->clip;
    r->target->clip_enabled = save->enabled;
}

static int dgx_renderer_damage_add(dgx_renderer_t *r, dgx_rect_t rect)
{
    if (!r || r->damage_full || rect.w == 0u || rect.h == 0u)
        return 0;
    if (!dgx_damage_add(&r->damage, rect)) {
        if (r->damage.full) {
            r->damage_full = 1;
            dgx_damage_init(&r->damage);
        }
        return 0;
    }
    r->damaged_rects++;
    return 1;
}

static uint64_t dgx_damage_pixels(const dgx_surface_t *s,
                                  const dgx_damage_t *d)
{
    uint64_t area = 0u;
    uint32_t i;

    if (!s)
        return 0u;
    if (!d || d->full)
        return (uint64_t)s->width * (uint64_t)s->height;
    for (i = 0u; i < d->count && i < DGX_MAX_DAMAGE; i++) {
        dgx_rect_t rr = d->rects[i];
        if (!dgx_rect_clip(&rr, s->width, s->height))
            continue;
        area += (uint64_t)rr.w * (uint64_t)rr.h;
    }
    return area;
}

/* --- Renderer ----------------------------------------------------------- */

void dgx_renderer_init(dgx_renderer_t *r, const dgx_backend_t *backend)
{
    if (!r)
        return;
    if (backend)
        r->backend = *backend;
    else
        dgx_backend_init_sw(&r->backend);
    r->target = 0;
    r->clip.x = 0;
    r->clip.y = 0;
    r->clip.w = 0u;
    r->clip.h = 0u;
    r->clip_enabled = 0;
    dgx_damage_init(&r->damage);
    r->damage_full = 0;
    r->ops = 0u;
    r->clipped_ops = 0u;
    r->damaged_rects = 0u;
    r->presented_pixels = 0u;
    r->presented_bytes = 0u;
    r->present_rects = 0u;
}

void dgx_renderer_set_target(dgx_renderer_t *r, dgx_surface_t *target)
{
    if (r)
        r->target = target;
}

void dgx_renderer_set_clip(dgx_renderer_t *r, int32_t x, int32_t y,
                           uint32_t w, uint32_t h)
{
    if (!r)
        return;
    r->clip.x = x;
    r->clip.y = y;
    r->clip.w = w;
    r->clip.h = h;
    r->clip_enabled = 1;
}

void dgx_renderer_reset_clip(dgx_renderer_t *r)
{
    if (!r)
        return;
    r->clip.x = 0;
    r->clip.y = 0;
    r->clip.w = r->target ? r->target->width : 0u;
    r->clip.h = r->target ? r->target->height : 0u;
    r->clip_enabled = 0;
}

void dgx_renderer_clear_damage(dgx_renderer_t *r)
{
    if (!r)
        return;
    dgx_damage_init(&r->damage);
    r->damage_full = 0;
}

void dgx_renderer_invalidate(dgx_renderer_t *r)
{
    if (!r)
        return;
    dgx_damage_init(&r->damage);
    r->damage_full = 1;
}

int dgx_renderer_note_damage(dgx_renderer_t *r, dgx_rect_t rect)
{
    return dgx_renderer_damage_add(r, rect);
}

int dgx_renderer_fill(dgx_renderer_t *r, dgx_rect_t rect, uint32_t color)
{
    dgx_rect_t clipped;
    dgx_clip_save_t save;
    int rc, st;

    if (!r)
        return DGX_ERR_INVALID;
    st = dgx_renderer_begin_op(r, rect, &clipped, &save);
    if (st == DGX_ERR_INVALID)
        return st;
    if (st == 0)
        return DGX_OK;
    rc = dgx_backend_fill(&r->backend, r->target, rect, color);
    dgx_renderer_end_op(r, &save);
    r->ops++;
    if (clipped.x != rect.x || clipped.y != rect.y ||
        clipped.w != rect.w || clipped.h != rect.h)
        r->clipped_ops++;
    if (rc == DGX_OK)
        (void)dgx_renderer_damage_add(r, clipped);
    return rc;
}

int dgx_renderer_blit(dgx_renderer_t *r, const dgx_surface_t *src,
                      dgx_rect_t dr, dgx_rect_t sr)
{
    dgx_rect_t clipped;
    dgx_clip_save_t save;
    int rc, st;

    if (!r || !src || dgx_surface_validate(src) != DGX_OK)
        return DGX_ERR_INVALID;
    if (dr.w == 0u || dr.h == 0u || sr.w == 0u || sr.h == 0u)
        return DGX_OK;
    st = dgx_renderer_begin_op(r, dr, &clipped, &save);
    if (st == DGX_ERR_INVALID)
        return st;
    if (st == 0)
        return DGX_OK;
    rc = dgx_backend_blit(&r->backend, r->target, src, dr, sr);
    dgx_renderer_end_op(r, &save);
    r->ops++;
    if (clipped.x != dr.x || clipped.y != dr.y ||
        clipped.w != dr.w || clipped.h != dr.h)
        r->clipped_ops++;
    if (rc == DGX_OK)
        (void)dgx_renderer_damage_add(r, clipped);
    return rc;
}

int dgx_renderer_blend(dgx_renderer_t *r, const dgx_surface_t *src,
                       dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha)
{
    dgx_rect_t clipped;
    dgx_clip_save_t save;
    int rc, st;

    if (!r || !src || dgx_surface_validate(src) != DGX_OK)
        return DGX_ERR_INVALID;
    if (dr.w == 0u || dr.h == 0u || sr.w == 0u || sr.h == 0u)
        return DGX_OK;
    st = dgx_renderer_begin_op(r, dr, &clipped, &save);
    if (st == DGX_ERR_INVALID)
        return st;
    if (st == 0)
        return DGX_OK;
    rc = dgx_backend_blend(&r->backend, r->target, src, dr, sr, alpha);
    dgx_renderer_end_op(r, &save);
    r->ops++;
    if (clipped.x != dr.x || clipped.y != dr.y ||
        clipped.w != dr.w || clipped.h != dr.h)
        r->clipped_ops++;
    if (rc == DGX_OK)
        (void)dgx_renderer_damage_add(r, clipped);
    return rc;
}

int dgx_renderer_blend_add(dgx_renderer_t *r, const dgx_surface_t *src,
                           dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha)
{
    dgx_rect_t clipped;
    dgx_clip_save_t save;
    int rc, st;

    if (!r || !src || dgx_surface_validate(src) != DGX_OK)
        return DGX_ERR_INVALID;
    if (dr.w == 0u || dr.h == 0u || sr.w == 0u || sr.h == 0u)
        return DGX_OK;
    st = dgx_renderer_begin_op(r, dr, &clipped, &save);
    if (st == DGX_ERR_INVALID)
        return st;
    if (st == 0)
        return DGX_OK;
    rc = dgx_backend_blend_add(&r->backend, r->target, src, dr, sr, alpha);
    dgx_renderer_end_op(r, &save);
    r->ops++;
    if (clipped.x != dr.x || clipped.y != dr.y ||
        clipped.w != dr.w || clipped.h != dr.h)
        r->clipped_ops++;
    if (rc == DGX_OK)
        (void)dgx_renderer_damage_add(r, clipped);
    return rc;
}

int dgx_renderer_present(dgx_renderer_t *r, dgx_surface_t *scanout)
{
    int full;
    uint64_t pixels;
    uint32_t rects;
    int rc;

    if (!r || !r->target || !scanout)
        return DGX_ERR_INVALID;
    if (dgx_surface_validate(r->target) != DGX_OK ||
        dgx_surface_validate(scanout) != DGX_OK)
        return DGX_ERR_INVALID;
    if (!dgx_present_compatible(scanout, r->target))
        return DGX_ERR_BOUNDS;
    full = (r->damage_full || r->damage.full) ? 1 : 0;
    if (!full && r->damage.count == 0u)
        return DGX_OK;
    pixels = full ? (uint64_t)r->target->width * r->target->height
                  : dgx_damage_pixels(r->target, &r->damage);
    rects = full ? 1u : r->damage.count;
    rc = dgx_backend_present(&r->backend, scanout, r->target,
                             full ? 0 : &r->damage);
    if (rc != DGX_OK)
        return rc;
    r->presented_pixels += pixels;
    r->presented_bytes += pixels * 4u;
    r->present_rects += rects;
    dgx_renderer_clear_damage(r);
    return DGX_OK;
}

/* --- Swap chain --------------------------------------------------------- */

int dgx_swapchain_init(dgx_swapchain_t *sc, dgx_surface_t *buf0,
                       dgx_surface_t *buf1)
{
    uint32_t i;

    if (!sc || !buf0 || dgx_surface_validate(buf0) != DGX_OK)
        return DGX_ERR_INVALID;
    sc->buffers[0] = buf0;
    sc->buffers[1] = 0;
    sc->buffer_count = 1u;
    if (buf1) {
        if (dgx_surface_validate(buf1) != DGX_OK)
            return DGX_ERR_INVALID;
        if (buf1->width != buf0->width || buf1->height != buf0->height)
            return DGX_ERR_BOUNDS;
        sc->buffers[1] = buf1;
        sc->buffer_count = 2u;
    }
    /* Первый кадр рисуется в buffer 0; для double buffering «предыдущий
     * front» начинается с buffer 1, чтобы после flip back стал buffer 1. */
    sc->front = (sc->buffer_count == 2u) ? 1u : 0u;
    sc->back = 0u;
    for (i = 0u; i < DGX_RENDER_MAX_BUFFERS; i++) {
        dgx_damage_init(&sc->retained[i]);
        sc->retained_full[i] = 0;
        sc->valid[i] = 0;
    }
    sc->frame_active = 0;
    sc->frame_redraw_full = 0;
    sc->frame_back = 0u;
    sc->flip_count = 0u;
    sc->pixels_copied = 0u;
    sc->bytes_copied = 0u;
    sc->present_rects = 0u;
    return DGX_OK;
}

int dgx_swapchain_begin_frame(dgx_swapchain_t *sc, dgx_renderer_t *r,
                              dgx_damage_t *redraw)
{
    uint32_t b, i;
    int full;

    if (!sc || !r || sc->buffer_count == 0u ||
        sc->back >= sc->buffer_count || sc->frame_active)
        return DGX_ERR_INVALID;
    b = sc->back;
    if (!sc->buffers[b])
        return DGX_ERR_INVALID;
    dgx_renderer_set_target(r, sc->buffers[b]);
    dgx_renderer_clear_damage(r);
    full = (!sc->valid[b] || sc->retained_full[b] || sc->retained[b].full);
    if (redraw) {
        dgx_damage_init(redraw);
        if (!full) {
            for (i = 0u; i < sc->retained[b].count &&
                         i < DGX_MAX_DAMAGE; i++) {
                if (!dgx_damage_add(redraw, sc->retained[b].rects[i]) &&
                    redraw->full) {
                    full = 1;
                    break;
                }
            }
        }
        if (full) {
            dgx_damage_init(redraw);
            redraw->full = 1u;
        }
    }
    sc->frame_redraw_full = full ? 1 : 0;
    sc->frame_back = b;
    sc->frame_active = 1;
    dgx_damage_init(&sc->retained[b]);
    sc->retained_full[b] = 0;
    return DGX_OK;
}

static int dgx_swapchain_merge_damage(dgx_damage_t *dst,
                                      const dgx_damage_t *src,
                                      const dgx_surface_t *surface)
{
    uint32_t i;

    if (!dst || !src || !surface)
        return 0;
    if (src->full) {
        dst->full = 1u;
        dst->count = 0u;
        return 1;
    }
    for (i = 0u; i < src->count && i < DGX_MAX_DAMAGE; i++) {
        dgx_rect_t r = src->rects[i];
        if (!dgx_rect_clip(&r, surface->width, surface->height))
            continue;
        if (!dgx_damage_add(dst, r) && dst->full)
            return 1;
    }
    return 0;
}

int dgx_swapchain_flip(dgx_swapchain_t *sc, dgx_renderer_t *r,
                       dgx_surface_t *scanout,
                       const dgx_damage_t *new_damage, int new_full)
{
    uint32_t b, j, i;
    int present_full, prop_full, rc;
    uint64_t pixels;
    uint32_t rects;
    dgx_damage_t present_dmg, prop_dmg;

    if (!sc || !r || !scanout || !sc->frame_active)
        return DGX_ERR_INVALID;
    b = sc->frame_back;
    if (b >= sc->buffer_count || !sc->buffers[b] ||
        r->target != sc->buffers[b])
        return DGX_ERR_INVALID;
    if (!dgx_present_compatible(scanout, sc->buffers[b]))
        return DGX_ERR_BOUNDS;

    present_full = (r->damage_full || r->damage.full ||
                    sc->frame_redraw_full) ? 1 : 0;
    dgx_damage_init(&present_dmg);
    if (!present_full) {
        for (i = 0u; i < r->damage.count && i < DGX_MAX_DAMAGE; i++) {
            if (!dgx_damage_add(&present_dmg, r->damage.rects[i]) &&
                present_dmg.full) {
                present_full = 1;
                break;
            }
        }
    }

    pixels = 0u;
    rects = 0u;
    rc = DGX_OK;
    if (present_full) {
        pixels = (uint64_t)sc->buffers[b]->width *
                 (uint64_t)sc->buffers[b]->height;
        rects = 1u;
        rc = dgx_backend_present(&r->backend, scanout, sc->buffers[b], 0);
    } else if (present_dmg.count > 0u) {
        pixels = dgx_damage_pixels(sc->buffers[b], &present_dmg);
        rects = present_dmg.count;
        rc = dgx_backend_present(&r->backend, scanout, sc->buffers[b],
                                 &present_dmg);
    }
    if (rc != DGX_OK)
        return rc;
    sc->pixels_copied += pixels;
    sc->bytes_copied += pixels * 4u;
    sc->present_rects += rects;

    /* История второго буфера: изменения этого кадра, а не принудительная
     * полная перерисовка невалидного back-буфера. */
    dgx_damage_init(&prop_dmg);
    prop_full = new_full ? 1 : 0;
    if (!prop_full && new_damage)
        prop_full = dgx_swapchain_merge_damage(&prop_dmg, new_damage,
                                               sc->buffers[b]);
    for (j = 0u; j < sc->buffer_count; j++) {
        if (j == b)
            continue;
        if (prop_full) {
            sc->retained_full[j] = 1;
            dgx_damage_init(&sc->retained[j]);
        } else if (prop_dmg.count > 0u) {
            if (dgx_swapchain_merge_damage(&sc->retained[j], &prop_dmg,
                                           sc->buffers[b])) {
                sc->retained_full[j] = 1;
                dgx_damage_init(&sc->retained[j]);
            }
        }
    }

    sc->valid[b] = 1;
    if (sc->buffer_count == 2u) {
        uint32_t old_front = sc->front;
        sc->front = b;
        sc->back = old_front;
    } else {
        sc->front = 0u;
        sc->back = 0u;
    }
    dgx_renderer_clear_damage(r);
    sc->frame_active = 0;
    sc->frame_redraw_full = 0;
    sc->frame_back = 0u;
    sc->flip_count++;
    return DGX_OK;
}
