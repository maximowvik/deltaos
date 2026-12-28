#ifndef DELTA_DRIVER_ENTRY_H
#define DELTA_DRIVER_ENTRY_H

/* drivers/common/driver_entry.h — шаблон точки входа внешнего драйвера
 * (TODO 2.3.2). Драйвер определяет init/exit и регистрирует их макросом
 * DELTA_DRIVER_REGISTER; стандартный delta_main() из driver_entry.c
 * вызывает init(), ждёт USRDRV_MSG_UNLOAD и вызывает exit(). */

typedef int (*delta_driver_init_fn)(unsigned arg);
typedef void (*delta_driver_exit_fn)(void);

/* Необязательный сервисный callback: драйвер может определить
 * delta_driver_service() (сильную функцию) для обработки входящих
 * IPC-запросов между итерациями ожидания USRDRV_MSG_UNLOAD.
 * Периодичность задаёт delta_driver_service_interval_ms():
 *   0          — сервис не нужен (ожидание только UNLOAD);
 *   0xFFFFFFFF — сервис по любому IPC-сообщению (RPC), без таймаута;
 *   N > 0      — пробуждать сервис по IPC или раз в N мс. */
#define DELTA_DRIVER_SERVICE_WAIT 0xFFFFFFFFu
/* Сервис сам задаёт темп (например, аудиопоток): delta_driver_service()
 * вызывается непрерывно без дополнительного ожидания IPC. */
#define DELTA_DRIVER_SERVICE_CONTINUOUS 0xFFFFFFFEu
int delta_driver_service(void);
unsigned delta_driver_service_interval_ms(void);

typedef struct delta_driver_desc {
    const char *name;
    const char *version;
    const char *type;
    delta_driver_init_fn init;
    delta_driver_exit_fn exit;
} delta_driver_desc_t;

#define DELTA_DRIVER_REGISTER(drv_name, drv_version, drv_type, drv_init, drv_exit) \
    const delta_driver_desc_t delta_driver_descriptor = { \
        (drv_name), (drv_version), (drv_type), (drv_init), (drv_exit) \
    }

#endif /* DELTA_DRIVER_ENTRY_H */
