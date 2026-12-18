/* programs/ringtest/main.c — проверка ring3-исполнения и ring-политики.
 *
 * Режимы (первый аргумент в SYS_GET_ARGS):
 *   ok   — просто напечатать маркер успешного запуска в ring3;
 *   deny — убедиться, что привилегированные syscall из ring3 возвращают -1;
 *   priv — выполнить cli (в ring3 это #GP; процесс должен быть завершён
 *          ядром, а система остаться работоспособной).
 */
#include "libdelta.h"

static int arg_is(const char *args, const char *want)
{
    unsigned i = 0;

    while (args[i] && args[i] != ' ' && args[i] != '\t') {
        if (!want[i] || args[i] != want[i])
            return 0;
        i++;
    }
    return want[i] == '\0' && i > 0;
}

int delta_main(unsigned drive)
{
    char args[64];
    int selftest_ret;
    int io_ret;

    (void)drive;
    args[0] = '\0';
    (void)delta_prog_args(args, sizeof(args));

    if (arg_is(args, "priv")) {
        delta_serial_print("RINGTEST: exec cli in ring3\n");
        __asm__ volatile("cli" ::: "memory");
        delta_serial_print("RINGTEST: FAIL priv returned\n");
        return 1;
    }
    if (arg_is(args, "deny")) {
        selftest_ret = delta_selftest(0);
        io_ret = delta_drv_io_read(0x80, 1);
        if (selftest_ret == -1 && io_ret == -1) {
            delta_serial_print("RINGTEST: deny ok\n");
            return 0;
        }
        delta_serial_print("RINGTEST: FAIL deny not enforced\n");
        return 1;
    }
    delta_serial_print("RINGTEST: ring3 ok\n");
    return 0;
}
