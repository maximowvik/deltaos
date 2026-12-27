/* shell.c — точка входа bash-совместимого обработчика команд DeltaOS.
 *
 * DeltaTerminal (cmd.elf) владеет вводом/выводом и строковым редактором: он присылает готовую
 * строку команды фрагментами через DeltaIPC (DTTY_IPC_CMD, завершение — NUL)
 * и ждёт DTTY_IPC_DONE со статусом. deltaos_comand_line_interpretator.elf разбирает и исполняет строку
 * как bash: переменные, кавычки, подстановки, конвейеры, перенаправления,
 * управляющие конструкции, функции и встроенные команды. */
#include "myshell.h"

static int sh_execute_line(const char *line)
{
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return 0;
    return sh_run_line(p);
}

int delta_main(unsigned drive)
{
    char line[DTTY_CMD_MAX];
    unsigned len = 0;
    char buf[64];
    (void)drive;

    sh_init_state();

    for (;;) {
        int from = 0;
        int n = delta_ipc_recv_from(DTTY_IPC_CMD, buf,
                                    (unsigned)sizeof(buf), &from);
        int i;
        if (n <= 0) {
            (void)delta_ipc_wait(DTTY_IPC_CMD, 0u);
            continue;
        }
        for (i = 0; i < n; i++) {
            if (buf[i] == '\0') {
                int32_t status;
                line[len] = '\0';
                len = 0;
                status = sh_execute_line(line);
                (void)delta_ipc_send(from, DTTY_IPC_DONE, &status,
                                     (unsigned)sizeof(status));
                if (sh_status != status)
                    sh_status = status;
            } else if (len + 1u < (unsigned)sizeof(line)) {
                line[len++] = buf[i];
            }
        }
    }
    return 0;
}
