#ifndef KERNEL_USRDRV_H
#define KERNEL_USRDRV_H

#include <stdint.h>

#include "syscall.h"

/* kernel/usrdrv.h — менеджер user-space драйверов (TODO 2.1.2).
 *
 * Драйвер — обычный изолированный ELF-процесс, зарегистрированный в
 * таблице usrdrv. Загрузчик:
 *   - проверяет версию и ABI драйвера;
 *   - запускает ELF как дочерний процесс init с флагом driver_id;
 *   - ограничивает syscall драйвера sandbox-allowlist;
 *   - после завершения процесса перезапускает драйвер до max_restarts
 *     (crash recovery) либо переводит его в FAILED.
 *
 * Восстановление выполняет низкоприоритетная фоновая задача drvwatch
 * (usrdrv_watchdog_start), которая раз в 100 мс вызывает usrdrv_poll() и
 * lcompat_poll(); путь системных вызовов больше не опрашивает драйверы.
 * Перед перезапуском упавшего драйвера применяется экспоненциальный backoff. */

#define USRDRV_MAX 64u

void usrdrv_init(void);
int usrdrv_ready(void);

/* Регистрация/обновление версии драйвера. Возвращает 1-based id/-1. */
int usrdrv_register(const char *name, const char *version, const char *path,
                    unsigned api_version, unsigned max_restarts);
int usrdrv_load(const char *name, unsigned arg);
int usrdrv_unload(const char *name);
/* Логический ring-класс драйвера (1 system или 2 service). */
int usrdrv_set_ring(const char *name, unsigned ring);
int usrdrv_info(const char *name, struct sys_userdrv_info *out);
/* Помечает драйвер критическим для загрузочной системы: sandbox-нарушение
 * или аварийное завершение такого драйвера приводят к BSOD. */
int usrdrv_set_critical(const char *name, int critical);

/* Разбор версии "major.minor[.patch]" (0/-1) и сравнение (a-b). */
int usrdrv_version_parse(const char *s, unsigned *major, unsigned *minor,
                         unsigned *patch);
int usrdrv_version_compare(unsigned a_major, unsigned a_minor, unsigned a_patch,
                           unsigned b_major, unsigned b_minor,
                           unsigned b_patch);

/* Sandbox и отложенное восстановление. */
int usrdrv_syscall_allowed(int nr);
/* pid относится к доверенному display-драйверу (drm-kms/qemu-vga/vboxvideo):
 * его FB_GET/FB_SET разрешены ядром отдельно от DRM-lease пользователя. */
int usrdrv_is_display_pid(int pid);
/* Переподчинить запущенные драйверы процессу delta-driver.elf. */
void usrdrv_reparent_all(int parent_pid);
void usrdrv_sandbox_deny(int id);
void usrdrv_on_process_exit(int pid, int status);
void usrdrv_poll(void);
/* Запустить фоновую задачу обслуживания/перезапуска драйверов. */
void usrdrv_watchdog_start(void);
/* Request unload of every running user-space driver and wait/reap them. */
void usrdrv_shutdown_all(void);

#endif /* KERNEL_USRDRV_H */
