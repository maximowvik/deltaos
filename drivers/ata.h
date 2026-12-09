#ifndef DELTA_ATA_H
#define DELTA_ATA_H

#include <stdint.h>

/* IDE drives, PIO, 512-byte sectors, LBA28. Logical numbering:
 *   0 = primary master (QEMU index=0, the boot disk)
 *   1 = secondary master (QEMU index=2, historical data disk)
 *   2 = primary slave    (QEMU index=1)
 *   3 = secondary slave  (QEMU index=3)
 * Returns 0 / no medium for absent drives and ATAPI (CD-ROM) devices. */
#define ATA_DRIVE_COUNT 4
uint32_t ata_sector_count(unsigned drive);
int ata_present(unsigned drive);
void ata_model(unsigned drive, char *buffer, unsigned capacity);
int ata_read_sector(unsigned drive, uint32_t lba, void *buffer);
int ata_write_sector(unsigned drive, uint32_t lba, const void *buffer);

#endif
