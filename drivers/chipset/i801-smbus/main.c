#include "driver_entry.h"
#include "libdelta.h"

#define INTEL_VENDOR 0x8086u

typedef struct smbus_id {
    uint16_t device;
    const char *chip;
} smbus_id_t;

static const smbus_id_t g_smbus[] = {
    { 0x2413u, "ich" },
    { 0x2443u, "ich2" },
    { 0x24C3u, "ich4" },
    { 0x24D3u, "ich5" },
    { 0x266Au, "ich6" },
    { 0x27DAu, "ich7" },
    { 0x283Eu, "ich8" },
    { 0x2930u, "ich9" },
    { 0x3A30u, "ich10" }
};

static char *s_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *s_uint(char *p, unsigned v)
{
    char tmp[12];
    unsigned n = 0;
    if (!v) {
        *p++ = '0';
        return p;
    }
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static char *s_hex(char *p, uint32_t v)
{
    static const char d[] = "0123456789ABCDEF";
    int shift;
    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = d[(v >> shift) & 0xFu];
    return p;
}

static int i801_smbus_init(unsigned arg)
{
    const smbus_id_t *found = 0;
    int pci = -1;
    uint32_t bar0, bar4, bar, cmd;
    unsigned base, status;
    char line[192];
    char *p;

    (void)arg;
    for (unsigned i = 0; i < sizeof(g_smbus) / sizeof(g_smbus[0]); i++) {
        pci = delta_drv_pci_find(INTEL_VENDOR, g_smbus[i].device);
        if (pci >= 0) {
            found = &g_smbus[i];
            break;
        }
    }
    if (pci < 0 || !found) {
        delta_serial_print("I801-SMBUS: device not present\n");
        return 0;
    }

    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    if ((cmd & 1u) == 0) {
        (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 1u);
        cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    }
    bar4 = delta_drv_pci_read((unsigned)pci, 0x20u);
    bar0 = delta_drv_pci_read((unsigned)pci, 0x10u);
    if ((bar4 & 1u) != 0)
        bar = bar4;
    else if ((bar0 & 1u) != 0)
        bar = bar0;
    else
        bar = 0;
    base = (unsigned)(bar & ~0x3Fu);
    if (base < 0x100u || base >= 0x10000u) {
        delta_serial_print("I801-SMBUS: I/O BAR missing or invalid\n");
        return 0;
    }
    status = (unsigned)delta_drv_io_read(base, 1) & 0xFFu;

    p = line;
    p = s_str(p, "I801-SMBUS ready chip=");
    p = s_str(p, found->chip);
    p = s_str(p, " base=0x");
    p = s_hex(p, base);
    p = s_str(p, " status=0x");
    p = s_hex(p, status);
    p = s_str(p, " cmd=0x");
    p = s_hex(p, cmd & 0xFFFFu);
    p = s_str(p, " bar=0x");
    p = s_hex(p, bar & 0xFFFFu);
    p = s_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("i801-smbus", "1.0.0", "generic",
                      i801_smbus_init, 0);
