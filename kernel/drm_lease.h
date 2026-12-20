#ifndef KERNEL_DRM_LEASE_H
#define KERNEL_DRM_LEASE_H

#include <stdint.h>

#include "syscall.h"

/* Эксклюзивный lease дисплейной подсистемы (этап 1 Meteorit).
 * Владелец экрана один — meteoritd; lease выдаёт ядро (org.deltaos.Kernel)
 * с generation, который меняется при выдаче, освобождении и отзыве. */

#define DRM_LEASE_OWNER_NAME "meteoritd"

void drm_lease_init(void);
void drm_lease_boot_close(void);
void drm_lease_boot_reopen(void);

/* 0 — успех, generation записан в *generation_out; -1 — занято/ошибка. */
int drm_lease_acquire(const char *owner, int pid, uint32_t flags,
                      uint32_t *generation_out);
int drm_lease_release(int pid);
void drm_lease_on_process_exit(int pid);

int drm_lease_is_owner(int pid);
int drm_lease_check(int pid);
uint32_t drm_lease_generation(void);
int drm_lease_info(struct sys_drm_lease_info *out);
void drm_lease_trace(const char *event, int pid, int status);

#endif /* KERNEL_DRM_LEASE_H */
