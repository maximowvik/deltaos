#include "driver_entry.h"
#include "libdelta.h"

static int depdrv_init(unsigned arg)
{
    (void)arg;
    delta_serial_print("DEPDRV ready\n");
    return 0;
}

DELTA_DRIVER_REGISTER("depdrv", "1.0.0", "generic", depdrv_init, 0);
