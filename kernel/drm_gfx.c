/* kernel/drm_gfx.c — VRAM backend libdeltagfx для kernel/drm_wm.c (GFX-009).
 *
 * Изолирует преобразование физического адреса framebuffer-а в поверхность
 * API и передаёт операции backend-у libdeltagfx. Никакой другой код WM не
 * вычисляет phys_lo/phys_hi и не пишет пиксели в VRAM напрямую: все
 * fill/blit/blend/present идут через dgx_backend_* и dgx_surface_t. */

#include "drm_gfx.h"

#include "boot/bootinfo.h"

static int drm_gfx_fill_op(void *ctx, dgx_surface_t *dst, dgx_rect_t r,
                           uint32_t color)
{
    (void)ctx;
    dgx_fill(dst, r, color);
    return DGX_OK;
}

static int drm_gfx_blit_op(void *ctx, dgx_surface_t *dst,
                           const dgx_surface_t *src,
                           dgx_rect_t dr, dgx_rect_t sr)
{
    (void)ctx;
    dgx_blit(dst, src, dr, sr);
    return DGX_OK;
}

static int drm_gfx_blend_op(void *ctx, dgx_surface_t *dst,
                            const dgx_surface_t *src,
                            dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha)
{
    (void)ctx;
    dgx_blend(dst, src, dr, sr, alpha);
    return DGX_OK;
}

static int drm_gfx_blend_add_op(void *ctx, dgx_surface_t *dst,
                                const dgx_surface_t *src,
                                dgx_rect_t dr, dgx_rect_t sr, uint32_t alpha)
{
    (void)ctx;
    dgx_blend_add(dst, src, dr, sr, alpha);
    return DGX_OK;
}

static int drm_gfx_present_op(void *ctx, dgx_surface_t *dst,
                              const dgx_surface_t *src,
                              const dgx_damage_t *dmg)
{
    (void)ctx;
    dgx_present(dst, src, dmg);
    return DGX_OK;
}

static void drm_gfx_flush_op(void *ctx)
{
    (void)ctx;
}

static const dgx_backend_ops_t g_drm_gfx_ops = {
    .name = "vram-identity",
    .fill = drm_gfx_fill_op,
    .blit = drm_gfx_blit_op,
    .blend = drm_gfx_blend_op,
    .blend_add = drm_gfx_blend_add_op,
    .present = drm_gfx_present_op,
    .flush = drm_gfx_flush_op,
};

static dgx_backend_t g_drm_gfx_backend = {
    .name = "vram-identity",
    .ops = &g_drm_gfx_ops,
    .ctx = 0,
};

dgx_backend_t *drm_gfx_backend(void)
{
    return &g_drm_gfx_backend;
}

int drm_gfx_surface_from_fb(const struct sys_drm_fb_info *fi, uint32_t flags,
                            dgx_surface_t *out)
{
    uint64_t phys;
    uint32_t fmt;

    if (!fi || !out)
        return DGX_ERR_INVALID;
    if (fi->width == 0 || fi->height == 0 || fi->bpp != 32u ||
        fi->pitch < fi->width * 4u)
        return DGX_ERR_INVALID;
    phys = (uint64_t)fi->phys_lo | ((uint64_t)fi->phys_hi << 32);
    if (phys == 0)
        return DGX_ERR_INVALID;
    /* FB_FORMAT_RGB: память R,G,B,X -> DGX_FMT_XBGR8888; иначе B,G,R,X. */
    fmt = (fi->format == FB_FORMAT_RGB) ? DGX_FMT_XBGR8888 : DGX_FMT_XRGB8888;
    return dgx_surface_init(out, (uint8_t *)(uintptr_t)phys,
                            fi->width, fi->height, fi->pitch, fmt, flags);
}
