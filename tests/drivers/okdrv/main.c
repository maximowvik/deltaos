#include "libdelta.h"

int delta_main(unsigned arg)
{
    (void)arg;
    delta_serial_print("OKDRV ready\n");
    for (;;) {
        int n = delta_ipc_recv(USRDRV_MSG_UNLOAD, 0, 0);
        if (n >= 0)
            return 0;
        delta_sleep(20);
    }
}
