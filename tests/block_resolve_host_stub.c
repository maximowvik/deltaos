/* Host-test stub for volume-name resolution without the full block layer. */
#include <stddef.h>

int block_resolve_name(const char *name, unsigned *drive_out,
                       unsigned *part_out)
{
    (void)name;
    if (drive_out) *drive_out = 0;
    if (part_out) *part_out = 0;
    return 0;
}
