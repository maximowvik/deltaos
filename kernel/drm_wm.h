#ifndef DELTA_DRM_WM_H
#define DELTA_DRM_WM_H

#include <stdint.h>

#include "syscall.h"

/* kernel/drm_wm.h — программный композитор и оконный менеджер (4.1.2/4.1.3).
 *
 * Оконный менеджер хранит состояние окон (z-порядок, геометрия dst/src,
 * alpha/blend, масштабирование, shader-анимации, декорации, fullscreen)
 * в ядре. Пиксели читаются/пишутся напрямую в identity-mapped VRAM
 * (kernel vmem отображает [2 MiB, 4 GiB) и framebuffer), а геометрия
 * буферов и переключение scanout запрашиваются у внешнего драйвера
 * drm-kms через существующий RPC-мост drm_kms_*(). */

void drm_wm_init(void);
void drm_wm_reset(void);
void drm_wm_forget_fb(uint32_t fb_id);
void drm_wm_invalidate_card(void);

int drm_wm_create(uint32_t card, const struct sys_drm_win_req *req);
int drm_wm_destroy(uint32_t win_id);
int drm_wm_set_attr(uint32_t win_id, const struct sys_drm_win_req *req);
int drm_wm_zorder(uint32_t win_id, uint32_t op, uint32_t ref_win_id);
int drm_wm_compose(uint32_t card, uint32_t frame, uint32_t flags);
int drm_wm_compose_rect(uint32_t card, uint32_t frame,
                        int32_t x, int32_t y, uint32_t w, uint32_t h);
int drm_wm_list(uint32_t card, struct sys_drm_win_info *out, uint32_t max);

#endif /* DELTA_DRM_WM_H */
