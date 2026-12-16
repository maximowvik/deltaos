#ifndef KERNEL_LCOMPAT_H
#define KERNEL_LCOMPAT_H

#include <stdint.h>

#include "hal.h"
#include "syscall.h"

/* kernel/lcompat.h — Linux Driver Compatibility Layer (TODO 2.2.1).
 *
 * Слой состоит из трёх частей:
 *   1. Конвертер Linux-style API → HAL API: обёртки linuxk_* над
 *      hal_device_* и адаптер linuxk_file_operations_t →
 *      hal_device_ops_t для регистрации устройств в HAL.
 *   2. Таблица символов: встроенные экспорты (linuxk_*) и экспорты
 *      загруженных модулей; импорты проверяются до запуска ELF.
 *   3. Менеджер модулей: метаданные (имя, версия, путь, зависимости,
 *      импорты, экспорты), рекурсивное разрешение зависимостей с
 *      обнаружением циклов и загрузка через существующий usrdrv.
 *
 * Состояния модулей совпадают с состояниями usrdrv:
 * LCOMPAT_STATE_STOPPED/RUNNING/CRASHED/FAILED. lcompat не ведёт
 * собственный жизненный цикл процессов: register/load/unload/info
 * делегируются usrdrv, а lcompat хранит только метаданные и символы. */

#define LCOMPAT_HAL_ADAPTER_MAX 8u

typedef enum linuxk_device_type {
    LINUXK_DEV_CHAR = 1,
    LINUXK_DEV_BLOCK = 2,
    LINUXK_DEV_OTHER = 3
} linuxk_device_type_t;

/* Подмножество Linux file_operations, достаточное для адаптера. */
typedef struct linuxk_file_operations {
    int (*open)(void *ctx, int flags);
    int (*release)(void *ctx, int fd);
    int (*read)(void *ctx, int fd, void *buf, uint32_t count);
    int (*write)(void *ctx, int fd, const void *buf, uint32_t count);
    int (*unlocked_ioctl)(void *ctx, int fd, unsigned int cmd,
                          unsigned long arg);
} linuxk_file_operations_t;

typedef struct linuxk_device_desc {
    const char *name;
    const char *path;
    const char *driver;      /* необязательно; NULL -> "lcompat" */
    linuxk_device_type_t type;
    uint32_t flags;
    const linuxk_file_operations_t *ops;
    void *ctx;
} linuxk_device_desc_t;

void lcompat_init(void);
int lcompat_ready(void);

/* Конвертер kernel API → HAL API. */
hal_device_t *linuxk_open(const char *path, int flags);
int linuxk_close(hal_device_t *dev);
int linuxk_read(hal_device_t *dev, void *buf, uint32_t count);
int linuxk_write(hal_device_t *dev, const void *buf, uint32_t count);
int linuxk_ioctl(hal_device_t *dev, unsigned int cmd, unsigned long arg);
int linuxk_register_device(const linuxk_device_desc_t *desc);
int linuxk_unregister_device(const char *path);

/* Таблица символов. owner_id=0 — встроенный символ. */
int lcompat_symbol_register(const char *name, uintptr_t value,
                            unsigned owner_id, unsigned flags);
int lcompat_symbol_unregister(const char *name, unsigned owner_id);
int lcompat_symbol_unregister_owner(unsigned owner_id);
int lcompat_symbol_lookup(const char *name, uintptr_t *value_out,
                          unsigned *owner_out, unsigned *flags_out);
int lcompat_symbol_count(void);

/* Менеджер модулей. */
int lcompat_register_module(const struct sys_lxmod_desc *desc);
int lcompat_load_module(const char *name);
int lcompat_unload_module(const char *name);
int lcompat_module_info(const char *name, struct sys_lxmod_info *out);
int lcompat_module_count(void);
void lcompat_poll(void);

#endif /* KERNEL_LCOMPAT_H */
