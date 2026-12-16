#include "driver_entry.h"
#include "libdelta.h"

static int crashdrv_init(unsigned arg)
{
    (void)arg;
    delta_serial_print("CRASHDRV start\n");
    return 7;
}

DELTA_DRIVER_REGISTER("crashdrv", "1.0.0", "generic", crashdrv_init, 0);
