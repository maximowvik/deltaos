#include "driver_entry.h"
#include "libdelta.h"

#define INTEL_VENDOR 0x8086u
#define PIIX4_SMBUS_DEVICE 0x7113u
#define PIIX4_SMBBA 0x90u
#define PIIX4_SMBHSTCFG_D2 0xD0u

static char *p_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *p_uint(char *p, unsigned v)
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

static char *p_hex(char *p, uint32_t v)
{
    static const char d[] = "0123456789ABCDEF";
    int shift;
    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = d[(v >> shift) & 0xFu];
    return p;
}

static int piix4_smbus_init(unsigned arg)
{
    int pci;
    uint32_t smbba, cmd, cfg;
    unsigned base, enabled, status, rev;
    char line[192];
    char *p;

    (void)arg;
    pci = delta_drv_pci_find(INTEL_VENDOR, PIIX4_SMBUS_DEVICE);
    if (pci < 0) {
        delta_serial_print("PIIX4-SMBUS: device not present\n");
        return 0;
    }

    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    if ((cmd & 1u) == 0) {
        (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 1u);
        cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    }
    smbba = delta_drv_pci_read((unsigned)pci, PIIX4_SMBBA);
    base = (unsigned)(smbba & 0xFFE0u);
    enabled = (unsigned)(smbba & 1u);
    if (base < 0x100u || base > 0xFFE0u) {
        delta_serial_print("PIIX4-SMBUS: invalid SMBBA, disabled\n");
        return 0;
    }

    cfg = delta_drv_pci_read((unsigned)pci, PIIX4_SMBHSTCFG_D2);
    if ((cfg & 0x00010000u) == 0) {
        (void)delta_drv_pci_write((unsigned)pci, PIIX4_SMBHSTCFG_D2,
                                  cfg | 0x00010000u);
        cfg = delta_drv_pci_read((unsigned)pci, PIIX4_SMBHSTCFG_D2);
    }
    rev = (cfg >> 24) & 0xFFu;
    status = (unsigned)delta_drv_io_read(base, 1) & 0xFFu;

    p = line;
    p = p_str(p, "PIIX4-SMBUS ready base=0x");
    p = p_hex(p, base);
    p = p_str(p, " ioen=");
    p = p_uint(p, enabled);
    p = p_str(p, " cfg=0x");
    p = p_hex(p, (cfg >> 16) & 0xFFu);
    p = p_str(p, " rev=0x");
    p = p_hex(p, rev);
    p = p_str(p, " status=0x");
    p = p_hex(p, status);
    p = p_str(p, " cmd=0x");
    p = p_hex(p, cmd & 0xFFFFu);
    p = p_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("piix4-smbus", "1.0.0", "generic",
                      piix4_smbus_init, 0);
