#include "driver_entry.h"
#include "libdelta.h"

#define INTEL_VENDOR 0x8086u

typedef struct lpc_id {
    uint16_t device;
    const char *chip;
} lpc_id_t;

static const lpc_id_t g_lpcs[] = {
    { 0x7000u, "piix3" },
    { 0x7110u, "piix4" },
    { 0x2440u, "ich2" },
    { 0x24D0u, "ich5" },
    { 0x27B8u, "ich7" },
    { 0x2918u, "ich9" },
    { 0x3A18u, "ich10" }
};

static char *l_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *l_uint(char *p, unsigned v)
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

static char *l_hex(char *p, uint32_t v)
{
    static const char d[] = "0123456789ABCDEF";
    int shift;
    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = d[(v >> shift) & 0xFu];
    return p;
}

static int intel_lpc_init(unsigned arg)
{
    const lpc_id_t *found = 0;
    int pci = -1;
    uint32_t cmd;
    uint32_t pm_raw;
    char line[192];
    char *p;

    (void)arg;
    for (unsigned i = 0; i < sizeof(g_lpcs) / sizeof(g_lpcs[0]); i++) {
        pci = delta_drv_pci_find(INTEL_VENDOR, g_lpcs[i].device);
        if (pci >= 0) {
            found = &g_lpcs[i];
            break;
        }
    }
    if (pci < 0 || !found) {
        delta_serial_print("INTEL-LPC: device not present\n");
        return 0;
    }

    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    if ((cmd & 0x3u) != 0x3u) {
        (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 0x3u);
        cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    }
    pm_raw = delta_drv_pci_read((unsigned)pci, 0x40u);
    {
        unsigned acpi_base = (unsigned)(pm_raw & 0xFFC0u);

        p = line;
        p = l_str(p, "INTEL-LPC ready chip=");
        p = l_str(p, found->chip);
        p = l_str(p, " pci=");
        p = l_uint(p, ((unsigned)pci >> 16) & 0xFEu);
        p = l_str(p, ":");
        p = l_uint(p, ((unsigned)pci >> 8) & 0x1Fu);
        p = l_str(p, ".");
        p = l_uint(p, (unsigned)pci & 7u);
        p = l_str(p, " acpi_base=0x");
        p = l_hex(p, acpi_base & 0xFFFFu);
        p = l_str(p, " cmd=0x");
        p = l_hex(p, cmd & 0xFFFFu);
        p = l_str(p, "\n");
        *p = '\0';
        delta_serial_print(line);
    }
    return 0;
}

DELTA_DRIVER_REGISTER("intel-lpc", "1.0.0", "generic",
                      intel_lpc_init, 0);
