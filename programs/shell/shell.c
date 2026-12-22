/* programs/shell/shell.c — обработчик команд DeltaOS (аналог sh/bash/cmd).
 *
 * shell.elf не владеет вводом-выводом и строковым редактором: их
 * предоставляет dtty. Получив очередную строку команды по DeltaIPC от
 * dtty, shell передаёт её встроенному backend ядра (SYS_SHELL_CMD), где
 * выполняются встроенные команды и запускаются ELF-программы, и отвечает
 * dtty сообщением DTTY_IPC_DONE. */
#include "libdelta.h"
#include "dtty_proto.h"

int delta_main(unsigned drive)
{
    char line[DTTY_CMD_MAX];
    unsigned len = 0;
    char buf[64];
    (void)drive;

    for (;;) {
        int from = 0;
        int n = delta_ipc_recv_from(DTTY_IPC_CMD, buf,
                                    (unsigned)sizeof(buf), &from);
        unsigned i;
        if (n <= 0) {
            delta_sleep(2);
            delta_yield();
            continue;
        }
        for (i = 0u; i < (unsigned)n; i++) {
            if (buf[i] == '\0') {
                int32_t status = 0;
                line[len] = '\0';
                delta_shell_cmd(line);
                (void)delta_ipc_send(from, DTTY_IPC_DONE, &status,
                                     (unsigned)sizeof(status));
                len = 0u;
            } else if (len + 1u < DTTY_CMD_MAX) {
                line[len++] = buf[i];
            }
        }
    }
    return 0;
}
