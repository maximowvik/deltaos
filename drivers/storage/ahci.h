#ifndef DELTA_AHCI_H
#define DELTA_AHCI_H

#include <stdint.h>

/* AHCI (SATA) host-controller driver: PCI class 01:06:01 controllers,
 * polled DMA commands (IDENTIFY, READ/WRITE DMA EXT), 512-byte sectors.
 * Ports are addressed by a flat index across all controllers found.
 * ATAPI devices on ports are reported as absent (no packet commands),
 * exactly like the IDE driver treats CD-ROMs. */
#define AHCI_MAX_PORTS 16

void ahci_init(void);
unsigned ahci_count(void); /* ports given a slot (present ATA disks only?) no: enumerated ATA ports */
uint32_t ahci_sector_count(unsigned port);
int ahci_present(unsigned port);
void ahci_model(unsigned port, char *buffer, unsigned capacity);
int ahci_read_sector(unsigned port, uint32_t lba, void *buffer);
int ahci_write_sector(unsigned port, uint32_t lba, const void *buffer);

#endif
