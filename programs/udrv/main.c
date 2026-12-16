/* udrv — демонстрационный user-space драйвер (TODO 2.1.2).
 *
 * Режим передаётся через аргумент usrdrv_load(name, arg):
 *   0 — штатная работа: ждать USRDRV_MSG_UNLOAD и завершиться с кодом 0;
 *   1 — аварийное завершение с кодом 42 (проверка crash recovery);
 *   2 — попытаться выполнить запрещённые sandbox syscalls и ждать unload.
 */

#include "libdelta.h"

static int wait_for_unload(void)
{
    for (;;) {
        int n = delta_ipc_recv(USRDRV_MSG_UNLOAD, 0, 0);
        if (n >= 0)
            return 0;
        delta_sleep(5);
    }
}

int delta_main(unsigned arg)
{
    if (arg == 1)
        return 42;

    if (arg == 2) {
        /* Эти вызовы должны быть отклонены sandbox-политикой менеджера. */
        (void)delta_driver_load("nullchar");
        (void)delta_create_device("/dev/udrv_bad", 1, 0600);
    }

    return wait_for_unload();
}
