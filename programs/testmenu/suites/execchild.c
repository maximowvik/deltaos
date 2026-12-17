/* execchild — образ, подменяемый через SYS_EXEC в тесте userfork. */

#include "libdelta.h"

int delta_main(unsigned drive)
{
    (void)drive;
    vga_print("EXEC CHILD: running\n");
    serial_print("EXEC CHILD: running\n");
    return 42;
}
