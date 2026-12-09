#ifndef DELTA_FLOPPY_H
#define DELTA_FLOPPY_H

#include <stdint.h>

/* PC floppy controller (NEC765-compatible, ports 0x3F0-0x3F7, ISA DMA
 * channel 2): drives 0 and 1, 512-byte sectors, polled operation.
 * Media geometry is probed from the BPB of sector 0 (1.44M FAT12 in
 * practice); a drive without readable media reports as absent. */

void floppy_init(void);
int floppy_present(unsigned drive);
uint32_t floppy_sector_count(unsigned drive);
void floppy_model(unsigned drive, char *buffer, unsigned capacity);
int floppy_read_sector(unsigned drive, uint32_t lba, void *buffer);
int floppy_write_sector(unsigned drive, uint32_t lba, const void *buffer);

#endif
