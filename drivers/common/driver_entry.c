/* drivers/common/driver_entry.c — стандартная точка входа внешнего драйвера.
 *
 * Драйвер регистрирует init/exit макросом DELTA_DRIVER_REGISTER из
 * driver_entry.h. init(arg) возвращает 0 при успешной инициализации;
 * ненулевой код завершает драйвер с этим кодом. После успешной init
 * драйвер ждёт IPC-сообщение USRDRV_MSG_UNLOAD, затем вызывает exit(). */

#include "driver_entry.h"
#include "kernel/syscall.h"

extern int delta_ipc_recv(unsigned type, void *data, unsigned capacity);
extern int delta_ipc_wait(unsigned type, unsigned timeout_ms);
/* Слабая ссылка: в реальных образах драйверов libdelta.o даёт сильный
 * символ; host-тест driver_entry_test.c линкуется без libdelta. */
extern int delta_log_send(const char *component, const char *msg)
    __attribute__((weak));

static void driver_log(const char *name, const char *msg)
{
    if (delta_log_send)
        (void)delta_log_send(name ? name : "driver", msg);
}

__attribute__((weak)) int delta_driver_service(void)
{
    return 0;
}

__attribute__((weak)) unsigned delta_driver_service_interval_ms(void)
{
    return 0u;
}

extern const delta_driver_desc_t delta_driver_descriptor;

int delta_main(unsigned arg)
{
    const delta_driver_desc_t *desc = &delta_driver_descriptor;
    int rc;

    if (!desc || !desc->init)
        return 1;
    driver_log(desc->name, "driver init");
    rc = desc->init(arg);
    if (rc != 0) {
        driver_log(desc->name, "driver init failed");
        return rc;
    }
    driver_log(desc->name, "driver started");

    for (;;) {
        unsigned interval = delta_driver_service_interval_ms();
        uint32_t timeout;

        if (interval == 0u) {
            if (delta_ipc_wait(USRDRV_MSG_UNLOAD, 0u) > 0 &&
                delta_ipc_recv(USRDRV_MSG_UNLOAD, 0, 0) >= 0)
                break;
            continue;
        }
        if (interval == DELTA_DRIVER_SERVICE_CONTINUOUS) {
            if (delta_ipc_recv(USRDRV_MSG_UNLOAD, 0, 0) >= 0)
                break;
            (void)delta_driver_service();
            continue;
        }
        timeout = interval == DELTA_DRIVER_SERVICE_WAIT ? 0u : interval;
        if (delta_ipc_wait(0u, timeout) > 0 &&
            delta_ipc_recv(USRDRV_MSG_UNLOAD, 0, 0) >= 0)
            break;
        (void)delta_driver_service();
    }
    driver_log(desc->name, "driver stop");
    if (desc->exit)
        desc->exit();
    return 0;
}
