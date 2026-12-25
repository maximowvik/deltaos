/* programs/log_system/main.c — подсистема логирования действий DeltaOS.
 *
 * Процесс log_system.elf запускается deltaInit при старте системы.
 * Все компоненты (deltaInit, delta-driver, драйверы и пользовательские
 * процессы) отправляют строки действий в почтовый ящик DeltaIPC с типом
 * DELTA_LOG_IPC_TYPE; log_system вычитывает их и пишет в serial-журнал
 * (он же попадает в UART-лог VM), сохраняя единый хронологический след
 * цепочки deltaInit.elf -> delta-driver.elf -> дочерние драйверы. */
#include "libdelta.h"

#define LOG_SYSTEM_IPC_TYPE 0x4C4F4753u /* 'LOGS' */

int delta_main(unsigned drive)
{
    char buf[IPC_MSG_MAX + 1];
    (void)drive;

    delta_serial_print("[log_system] started\n");
    for (;;) {
        int n;
        if (delta_ipc_wait(LOG_SYSTEM_IPC_TYPE, 50u) <= 0)
            continue;
        n = delta_ipc_recv(LOG_SYSTEM_IPC_TYPE, buf, IPC_MSG_MAX);
        if (n <= 0)
            continue;
        if (n > IPC_MSG_MAX)
            n = IPC_MSG_MAX;
        buf[n] = '\0';
        delta_serial_print("[log] ");
        delta_serial_print(buf);
        delta_serial_print("\n");
    }
    return 0;
}
