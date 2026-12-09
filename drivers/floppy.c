/* Temporary stub: replaced by the real FDC driver below in this change
 * set (kept absent so the block registry can be tested incrementally). */
#include "floppy.h"

void floppy_init(void) { }
int floppy_present(unsigned drive) { (void)drive; return 0; }
uint32_t floppy_sector_count(unsigned drive) { (void)drive; return 0; }
void floppy_model(unsigned drive, char *buffer, unsigned capacity)
{
    (void)drive;
    if (buffer && capacity) buffer[0] = '\0';
}
int floppy_read_sector(unsigned drive, uint32_t lba, void *buffer)
{
    (void)drive; (void)lba; (void)buffer;
    return 0;
}
int floppy_write_sector(unsigned drive, uint32_t lba, const void *buffer)
{
    (void)drive; (void)lba; (void)buffer;
    return 0;
}
