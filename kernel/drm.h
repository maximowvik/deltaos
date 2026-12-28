#ifndef DELTA_DRM_H
#define DELTA_DRM_H

#include <stdint.h>

#include "syscall.h"

/* kernel/drm.h — ядро DRM/KMS-моста (TODO 4.1.1).
 *
 * Вся логика DRM/KMS (перечень режимов, modeset/page flip через Bochs VBE,
 * пул VRAM-буферов) вынесена во внешний драйвер пакета
 * /system/drivers/drm-kms/. Здесь остаётся только IPC-транспорт к нему и
 * маппинг физического адреса буфера в адресное пространство клиента. */

void drm_kms_init(void);
int drm_kms_ready(void);
/* Уведомление моста о hot-restart/fallback display-драйвера. */
void drm_kms_driver_changed(const char *name);
/* Аварийный переход на стандартную framebuffer-консоль ядра. */
void drm_kms_fallback_standard(void);

int drm_kms_info(uint32_t card, struct sys_drm_info *out);
int drm_kms_mode_get(uint32_t card, uint32_t index, struct sys_drm_mode *out);
int drm_kms_set_mode(uint32_t card, const struct sys_drm_mode_req *req);
int drm_kms_set_mode_auto(uint32_t card, uint32_t width, uint32_t height,
                          uint32_t bpp);

int drm_kms_fb_create(uint32_t card, const struct sys_drm_fb_req *req,
                      uint32_t *id_out);
int drm_kms_fb_destroy(uint32_t card, uint32_t id);
int drm_kms_fb_info(uint32_t card, uint32_t id, struct sys_drm_fb_info *out);
int drm_kms_fb_map(uint32_t card, uint32_t id, uint32_t *virt_out);
int drm_kms_fb_unmap(uint32_t card, uint32_t id, uint32_t virt);
int drm_kms_flip(uint32_t card, uint32_t id, uint32_t flags);
int drm_kms_flip_fence(uint32_t card, uint32_t id, uint32_t flags,
                       uint32_t fence_id, uint32_t generation);
int drm_kms_plane_set(uint32_t card, const struct sys_drm_plane_req *req);
int drm_kms_plane_get(uint32_t card, uint32_t plane,
                      struct sys_drm_plane_info *out);
int drm_kms_vblank_wait(uint32_t card, uint32_t timeout_ms);
/* Destroy framebuffers owned by a dead process (lifecycle cleanup). */
int drm_kms_release_owner(int pid);
/* Снять записи о framebuffer-маппингах завершившегося процесса. */
void drm_map_release_pid(int pid);

/* L2.4: владение offscreen/render BO для render-node клиентов. */
int drm_render_fb_track(uint32_t id, int owner_pid);
int drm_render_fb_owned(uint32_t id, int owner_pid);
void drm_render_fb_forget(uint32_t id);
void drm_render_release_owner(int pid);

#endif /* DELTA_DRM_H */
