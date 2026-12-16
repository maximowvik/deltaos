#include "driver_entry.h"
#include "libdelta.h"

static int okdrv_init(unsigned arg)
{
    (void)arg;
    delta_serial_print("OKDRV ready\n");
    return 0;
}

DELTA_DRIVER_REGISTER("okdrv", "1.0.0", "net", okdrv_init, 0);
