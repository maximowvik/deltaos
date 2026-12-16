#include "libdelta.h"

int delta_main(unsigned arg)
{
    (void)arg;
    delta_serial_print("BADCALL start\n");
    (void)delta_driver_load("nullchar");
    for (;;)
        delta_sleep(100);
}
