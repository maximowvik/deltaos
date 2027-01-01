#ifndef DELTA_DRM_GFX_H
#define DELTA_DRM_GFX_H

#include <stdint.h>

#include "../programs/common/deltagfx.h"
#include "syscall.h"

/* kernel/drm_gfx.h — VRAM backend независимого Graphics API для drm_wm.
 *
 * Единственное место в ядре (вне drm.c/cpu map), где физический адрес
 * framebuffer-а из sys_drm_fb_info превращается в dgx_surface_t для
 * identity-mapped VRAM. Композитор/WM работает только с dgx_surface_t и
 * dgx_backend_*; прямых записей в VRAM из drm_wm.c нет. */

/* Описать framebuffer как поверхность. Формат FB_FORMAT_RGB (bytes R,G,B,X)
 * отображается в DGX_FMT_XBGR8888, остальные 32bpp — в DGX_FMT_XRGB8888. */
int drm_gfx_surface_from_fb(const struct sys_drm_fb_info *fi, uint32_t flags,
                            dgx_surface_t *out);

/* Backend с ops, работающими с VRAM-поверхностями (identity mapping). */
dgx_backend_t *drm_gfx_backend(void);

#endif /* DELTA_DRM_GFX_H */
