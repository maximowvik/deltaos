#ifndef DELTA_PCI_H
#define DELTA_PCI_H

#include <stdint.h>

/* Minimal PCI configuration-space access (type-1 mechanism via the
 * 0xCF8/0xCFC ports) plus a bus walk that follows PCI-PCI bridges.
 * Used today by the AHCI driver; also handy for future devices. */

uint32_t pci_config_read32(unsigned bus, unsigned device, unsigned function,
                           unsigned offset);
uint16_t pci_config_read16(unsigned bus, unsigned device, unsigned function,
                           unsigned offset);
uint8_t pci_config_read8(unsigned bus, unsigned device, unsigned function,
                         unsigned offset);
void pci_config_write32(unsigned bus, unsigned device, unsigned function,
                        unsigned offset, uint32_t value);
void pci_config_write16(unsigned bus, unsigned device, unsigned function,
                        unsigned offset, uint16_t value);

/* Called once per non-empty function found on the buses. The walk
 * starts at bus 0 and descends into PCI-PCI bridges (class 06:04). */
typedef void (*pci_device_callback)(unsigned bus, unsigned device,
                                    unsigned function, void *context);
unsigned pci_enumerate(pci_device_callback callback, void *context);

#endif
