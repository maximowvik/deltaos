#include "pci.h"

/* PCI type-1 configuration mechanism: 0xCF8 = address, 0xCFC = data. */

static inline void pci_out32(uint16_t port, uint32_t value)
{
    __asm__ volatile("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint32_t pci_in32(uint16_t port)
{
    uint32_t value;
    /* NOTE: the textbook form ("inl %1, %0" : "=a"(value), ...) makes
     * this GCC (16.x) reject the TU with a bogus operand error once an
     * outl asm is present; spelling %%eax literally works around it. */
    __asm__ volatile("inl %1, %%eax" : "=a"(value) : "Nd"(port), "a"(0));
    return value;
}

static uint32_t config_address(unsigned bus, unsigned device,
                               unsigned function, unsigned offset)
{
    return 0x80000000u | ((bus & 0xFFu) << 16) | ((device & 0x1Fu) << 11) |
           ((function & 0x7u) << 8) | (offset & 0xFCu);
}

uint32_t pci_config_read32(unsigned bus, unsigned device, unsigned function,
                           unsigned offset)
{
    pci_out32(0xCF8, config_address(bus, device, function, offset));
    return pci_in32(0xCFC);
}

uint16_t pci_config_read16(unsigned bus, unsigned device, unsigned function,
                           unsigned offset)
{
    return (uint16_t)(pci_config_read32(bus, device, function, offset & ~3u) >>
                      ((offset & 2u) * 8));
}

uint8_t pci_config_read8(unsigned bus, unsigned device, unsigned function,
                         unsigned offset)
{
    return (uint8_t)(pci_config_read32(bus, device, function, offset & ~3u) >>
                     ((offset & 3u) * 8));
}

void pci_config_write32(unsigned bus, unsigned device, unsigned function,
                        unsigned offset, uint32_t value)
{
    pci_out32(0xCF8, config_address(bus, device, function, offset));
    pci_out32(0xCFC, value);
}

void pci_config_write16(unsigned bus, unsigned device, unsigned function,
                        unsigned offset, uint16_t value)
{
    uint32_t old = pci_config_read32(bus, device, function, offset & ~3u);
    unsigned shift = (offset & 2u) * 8;
    uint32_t updated = (old & ~(0xFFFFu << shift)) |
                       ((uint32_t)value << shift);
    pci_config_write32(bus, device, function, offset & ~3u, updated);
}

/* Walk one bus; for each bridge found, recurse into its secondary bus
 * once (visited[] guards against config-space cycles). */
static unsigned walk_bus(unsigned bus, unsigned char *visited,
                           pci_device_callback callback, void *context)
{
    unsigned count = 0;
    unsigned device;
    visited[bus & 0xFFu] = 1;
    for (device = 0; device < 32; ++device) {
        uint16_t vendor = pci_config_read16(bus, device, 0, 0x00);
        unsigned function, functions;
        if (vendor == 0xFFFFu) continue;
        functions = (pci_config_read8(bus, device, 0, 0x0E) & 0x80u) ? 8 : 1;
        for (function = 0; function < functions; ++function) {
            uint16_t v = pci_config_read16(bus, device, function, 0x00);
            uint32_t class_code;
            if (v == 0xFFFFu) continue;
            callback(bus, device, function, context);
            ++count;
            class_code = pci_config_read32(bus, device, function, 0x08);
            /* PCI-PCI bridge: base class 06, subclass 04. */
            if ((class_code >> 16) == 0x0604u) {
                unsigned secondary =
                    pci_config_read8(bus, device, function, 0x19);
                if (secondary < 256 && !visited[secondary])
                    count += walk_bus(secondary, visited, callback, context);
            }
        }
    }
    return count;
}

unsigned pci_enumerate(pci_device_callback callback, void *context)
{
    static unsigned char visited[256];
    unsigned i;
    for (i = 0; i < 256; ++i) visited[i] = 0;
    return walk_bus(0, visited, callback, context);
}
