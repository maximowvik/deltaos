/* lxdrv — демонстрационный user-space модуль для lcompat (TODO 2.2.1).
 * При запуске печатает свой аргумент в COM1 и ждёт USRDRV_MSG_UNLOAD. */

#include "libdelta.h"

static void say(const char *s)
{
    delta_serial_print(s);
}

static void say_uint(unsigned value)
{
    char buf[12];
    unsigned pos = 0;

    if (value == 0) {
        say("0");
        return;
    }
    while (value > 0 && pos + 1 < sizeof(buf)) {
        buf[pos++] = (char)('0' + value % 10);
        value /= 10;
    }
    while (pos > 0) {
        char out[2];
        out[0] = buf[--pos];
        out[1] = '\0';
        say(out);
    }
}

int delta_main(unsigned arg)
{
    say("LXDRV arg=");
    say_uint(arg);
    say(" ready\n");

    for (;;) {
        int n = delta_ipc_recv(USRDRV_MSG_UNLOAD, 0, 0);
        if (n >= 0)
            return 0;
        delta_sleep(5);
    }
}
