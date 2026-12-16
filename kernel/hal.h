#ifndef KERNEL_HAL_H
#define KERNEL_HAL_H

#include <stdint.h>

/* kernel/hal.h — базовый Hardware Abstraction Layer (TODO 2.1.1).
 *
 * HAL предоставляет ядру и драйверам единый реестр устройств и
 * платформенно-независимые дескрипторы:
 *
 *   - hal_register_device()/hal_unregister_device() — регистрация
 *     устройства с таблицей операций (open/close/read/write/ioctl);
 *   - hal_device_open()/hal_device_open_flags() — открыть устройство
 *     по пути и получить непрозрачный hal_device_t *;
 *   - hal_device_ioctl() — выполнить управляющую команду;
 *   - hal_device_read()/hal_device_write() — операции ввода-вывода;
 *   - hal_device_close() — закрыть дескриптор.
 *
 * Встроенные устройства devfs (/dev/null, /dev/zero) регистрируются
 * при hal_init() через мост hal -> devfs. Если путь не найден в
 * реестре HAL, hal_device_open_flags() прозрачно открывает его через
 * devfs, поэтому существующие узлы /dev, /disks и драйверов
 * остаются доступны без дополнительной регистрации.
 *
 * Дескрипторы и записи реестра статические (без malloc); один слот
 * устройства может быть открыт несколько раз. Регистрация и выгрузка
 * устройства не потокобезопасны и выполняются из контекста ядра
 * (как и devfs). */

#define HAL_MAX_DEVICES 16u
#define HAL_MAX_HANDLES 16u
#define HAL_NAME_MAX    32u
#define HAL_PATH_MAX    64u
#define HAL_DRIVER_MAX  32u

typedef enum hal_device_type {
    HAL_DEVICE_CHAR = 1,
    HAL_DEVICE_BLOCK = 2,
    HAL_DEVICE_OTHER = 3
} hal_device_type_t;

/* Подсказки о возможностях устройства для пользователей реестра. */
#define HAL_DEV_READABLE 0x01u
#define HAL_DEV_WRITABLE 0x02u
#define HAL_DEV_IOCTL    0x04u

/* Операции устройства. open() возвращает backend-fd >= 0; close(),
 * read(), write() и ioctl() получают этот fd. ctx — контекст драйвера,
 * переданный при регистрации. Для устройства обязательны open и close;
 * остальные операции могут быть NULL. */
typedef struct hal_device_ops {
    int (*open)(void *ctx, int flags);
    int (*close)(void *ctx, int fd);
    int (*read)(void *ctx, int fd, void *buf, uint32_t count);
    int (*write)(void *ctx, int fd, const void *buf, uint32_t count);
    int (*ioctl)(void *ctx, int fd, int request, void *arg);
} hal_device_ops_t;

typedef struct hal_device_desc {
    const char *name;
    const char *path;
    const char *driver;      /* необязательно; NULL -> "" */
    hal_device_type_t type;
    uint32_t flags;
    const hal_device_ops_t *ops;
    void *ctx;
} hal_device_desc_t;

typedef struct hal_device_info {
    char name[HAL_NAME_MAX];
    char path[HAL_PATH_MAX];
    char driver[HAL_DRIVER_MAX];
    hal_device_type_t type;
    uint32_t flags;
} hal_device_info_t;

typedef struct hal_device hal_device_t;

/* Сбросить реестр и дескрипторы, зарегистрировать встроенные устройства. */
void hal_init(void);
int hal_ready(void);

/* Регистрация устройства. Возвращает 1-based id или -1 (неверные поля,
 * переполнение таблицы, дубликат имени/пути). */
int hal_register_device(const hal_device_desc_t *desc);
/* Удалить зарегистрированное устройство; -1 если не найдено или открыто. */
int hal_unregister_device(const char *path);

/* Интроспекция реестра. */
int hal_device_count(void);
int hal_device_info_at(unsigned index, hal_device_info_t *out);
int hal_device_is_registered(const char *path);

/* Открыть устройство. hal_device_open() использует SYS_O_RDONLY;
 * hal_device_open_flags() принимает SYS_O_* флаги devfs/посикса. */
hal_device_t *hal_device_open(const char *path);
hal_device_t *hal_device_open_flags(const char *path, int flags);

int hal_device_read(hal_device_t *dev, void *buf, uint32_t count);
int hal_device_write(hal_device_t *dev, const void *buf, uint32_t count);
int hal_device_ioctl(hal_device_t *dev, int request, void *arg);
void hal_device_close(hal_device_t *dev);

#endif /* KERNEL_HAL_H */
