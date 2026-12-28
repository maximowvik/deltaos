#ifndef DELTA_ATA_H
#define DELTA_ATA_H

#include <stdint.h>

/* IDE drives, PIO, 512-byte sectors, LBA28. Logical numbering:
 *   0 = primary master (QEMU index=0, the boot disk)
 *   1 = secondary master (QEMU index=2, historical data disk)
 *   2 = primary slave    (QEMU index=1)
 *   3 = secondary slave  (QEMU index=3)
 * Returns 0 / no medium for absent drives and ATAPI (CD-ROM) devices;
 * ATAPI units are served by the ata_atapi_* calls below (2048-byte
 * logical blocks, read-only). */
#define ATA_DRIVE_COUNT 4
uint32_t ata_sector_count(unsigned drive);
int ata_present(unsigned drive);
void ata_model(unsigned drive, char *buffer, unsigned capacity);
int ata_read_sector(unsigned drive, uint32_t lba, void *buffer);
int ata_write_sector(unsigned drive, uint32_t lba, const void *buffer);

/* ATAPI (CD/DVD-ROM) units on the same IDE channels, packet commands
 * over PIO. ata_is_atapi() reports an identified ATAPI unit (media may
 * still be absent); ata_atapi_block_count() spins the unit up and
 * returns the disc size in 2048-byte blocks (0 = no media);
 * ata_atapi_read_blocks() reads count blocks (2048 bytes each) starting
 * at a 2048-block LBA. Read-only: there is no write entry point. */
int ata_is_atapi(unsigned drive);
uint32_t ata_atapi_block_count(unsigned drive);
/* Перечитать размер диска после смены носителя (0 = носителя нет). */
uint32_t ata_atapi_refresh(unsigned drive);
/* Извлечь диск (START STOP UNIT, LoEj=1). 1 = команда принята. */
int ata_atapi_eject(unsigned drive);
int ata_atapi_read_blocks(unsigned drive, uint32_t lba, unsigned count,
                          void *buffer);

#endif
