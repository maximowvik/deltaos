/* Temporary stub: md assembly is added as the next step of this change
 * set; for now no arrays are detected. */
#include "raid.h"

void raid_init(void) { }
int raid_read_sector(unsigned array, uint32_t lba, void *buffer)
{
    (void)array; (void)lba; (void)buffer;
    return 0;
}
int raid_write_sector(unsigned array, uint32_t lba, const void *buffer)
{
    (void)array; (void)lba; (void)buffer;
    return 0;
}
