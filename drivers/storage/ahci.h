#ifndef DELTA_AHCI_H
#define DELTA_AHCI_H

#include <stdint.h>

/* AHCI (SATA) host-controller driver: PCI class 01:06:01 controllers,
 * polled DMA commands (IDENTIFY, READ/WRITE DMA EXT), 512-byte sectors,
 * and ATAPI packet commands for SATA CD/DVD drives (2048-byte blocks).
 * Ports are addressed by a flat index across all controllers found. */
#define AHCI_MAX_PORTS 16

void ahci_init(void);
unsigned ahci_count(void);
uint32_t ahci_sector_count(unsigned port);
int ahci_present(unsigned port);
int ahci_is_atapi(unsigned port);
void ahci_model(unsigned port, char *buffer, unsigned capacity);
int ahci_read_sector(unsigned port, uint32_t lba, void *buffer);
int ahci_write_sector(unsigned port, uint32_t lba, const void *buffer);
uint32_t ahci_atapi_block_count(unsigned port);
uint32_t ahci_atapi_refresh(unsigned port);
int ahci_atapi_eject(unsigned port);
int ahci_atapi_read_blocks(unsigned port, uint32_t lba, unsigned count,
                           void *buffer);

#endif
