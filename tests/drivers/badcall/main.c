#include "driver_entry.h"
#include "libdelta.h"

static int badcall_init(unsigned arg)
{
    (void)arg;
    delta_serial_print("BADCALL start\n");
    (void)delta_driver_load("nullchar");
    return 0;
}

DELTA_DRIVER_REGISTER("badcall", "1.0.0", "generic", badcall_init, 0);
