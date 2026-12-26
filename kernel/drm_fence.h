#ifndef KERNEL_DRM_FENCE_H
#define KERNEL_DRM_FENCE_H

#include <stdint.h>

#include "syscall.h"

/* Fence завершения page_flip (этап 1 Meteorit). Fence привязан к generation
 * lease; устаревший generation не может быть подтверждён или ожидаться. */

#define DRM_FENCE_MAX 16u

void drm_fence_init(void);
uint32_t drm_fence_create(int pid, uint32_t generation);
int drm_fence_signal(uint32_t id, uint32_t generation);
int drm_fence_is_signaled(uint32_t id, uint32_t generation);
int drm_fence_wait(uint32_t id, uint32_t generation, uint32_t timeout_ms);
int drm_fence_info(uint32_t id, struct sys_drm_fence_info *out);
void drm_fence_release_pid(int pid);

#endif /* KERNEL_DRM_FENCE_H */
