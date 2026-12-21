/* drivers/system/services/compositor/main.c — сервисный user-space драйвер
 * композитора DeltaOS (TODO 4.3). Собирается в /system/services/compositor/
 * compositor.drv по манифесту compositor.dsys и загружается из
 * композитора через SYS_USERDRV_REGISTER/LOAD (usrdrv sandbox:
 * SYS_WRITE_SERIAL, SYS_INPUT_DEV_COUNT/INFO, SYS_YIELD, SYS_DELTA_IPC_RECV). */

#include "driver_entry.h"
#include "libdelta.h"

static void comp_drv_say(const char *s)
{
    delta_serial_print(s);
}

static void comp_drv_uint(unsigned v)
{
    char buf[12];
    unsigned n = 0, i;

    if (v == 0) {
        comp_drv_say("0");
        return;
    }
    while (v && n + 1 < sizeof(buf)) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    for (i = 0; i < n / 2; i++) {
        char t = buf[i];
        buf[i] = buf[n - 1 - i];
        buf[n - 1 - i] = t;
    }
    buf[n] = '\0';
    comp_drv_say(buf);
}

static int comp_drv_init(unsigned arg)
{
    int n;

    (void)arg;
    n = delta_input_dev_count();
    comp_drv_say("[compositor.drv] ready devices=");
    comp_drv_uint((unsigned)(n < 0 ? 0 : n));
    comp_drv_say(" abi=1\n");
    return 0;
}

static void comp_drv_exit(void)
{
    comp_drv_say("[compositor.drv] exit\n");
}

DELTA_DRIVER_REGISTER("compositor", "1.0.0", "input",
                      comp_drv_init, comp_drv_exit);
