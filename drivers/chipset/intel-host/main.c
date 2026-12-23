#include "driver_entry.h"
#include "libdelta.h"

#define INTEL_VENDOR 0x8086u

typedef struct host_id {
    uint16_t device;
    const char *chip;
} host_id_t;

static const host_id_t g_hosts[] = {
    { 0x1237u, "i440fx" },
    { 0x29C0u, "q35-mch" }
};

static char *h_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *h_uint(char *p, unsigned v)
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

static char *h_hex(char *p, uint32_t v)
{
    static const char d[] = "0123456789ABCDEF";
    int shift;
    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = d[(v >> shift) & 0xFu];
    return p;
}

static int intel_host_init(unsigned arg)
{
    const host_id_t *found = 0;
    int pci = -1;
    uint32_t id, cls, cmd;
    char line[192];
    char *p;

    (void)arg;
    for (unsigned i = 0; i < sizeof(g_hosts) / sizeof(g_hosts[0]); i++) {
        pci = delta_drv_pci_find(INTEL_VENDOR, g_hosts[i].device);
        if (pci >= 0) {
            found = &g_hosts[i];
            break;
        }
    }
    if (pci < 0 || !found) {
        delta_serial_print("INTEL-HOST: device not present\n");
        return 0;
    }

    id = delta_drv_pci_read((unsigned)pci, 0x00u);
    cls = delta_drv_pci_read((unsigned)pci, 0x08u);
    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);

    p = line;
    p = h_str(p, "INTEL-HOST ready chip=");
    p = h_str(p, found->chip);
    p = h_str(p, " pci=");
    p = h_uint(p, ((unsigned)pci >> 16) & 0xFEu);
    p = h_str(p, ":");
    p = h_uint(p, ((unsigned)pci >> 8) & 0x1Fu);
    p = h_str(p, ".");
    p = h_uint(p, (unsigned)pci & 7u);
    p = h_str(p, " vendor=");
    p = h_hex(p, id & 0xFFFFu);
    p = h_str(p, " device=");
    p = h_hex(p, (id >> 16) & 0xFFFFu);
    p = h_str(p, " rev=");
    p = h_hex(p, (cls >> 24) & 0xFFu);
    p = h_str(p, " class=");
    p = h_hex(p, cls >> 8);
    p = h_str(p, " cmd=0x");
    p = h_hex(p, cmd & 0xFFFFu);
    p = h_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("intel-host", "1.0.0", "generic",
                      intel_host_init, 0);
