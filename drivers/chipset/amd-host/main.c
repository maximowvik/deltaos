/* amd-host — внешний драйвер host bridge / root complex AMD (vendor 0x1022). */

#include "driver_entry.h"
#include "libdelta.h"
#include "chipset/amd_common.h"

typedef struct amd_host_id {
    uint16_t device;
    const char *chip;
} amd_host_id_t;

static const amd_host_id_t g_hosts[] = {
    { 0x1100u, "k8-host" },
    { 0x1200u, "family10h-host" },
    { 0x1300u, "family11h-host" },
    { 0x1400u, "family15h-host" },
    { 0x1440u, "family17h-host" },
    { 0x1576u, "stoney-host" },
    { 0x1450u, "family17h-host" },
    { 0x1480u, "family17h-host" }
};

static int amd_host_init(unsigned arg)
{
    const amd_host_id_t *found = 0;
    int pci = -1;
    uint32_t id, cls, cmd;
    char line[224];
    char *p;
    unsigned i;

    (void)arg;
    for (i = 0; i < sizeof(g_hosts) / sizeof(g_hosts[0]); i++) {
        pci = delta_drv_pci_find(AMD_CHIPSET_VENDOR, g_hosts[i].device);
        if (pci >= 0) {
            found = &g_hosts[i];
            break;
        }
    }
    if (pci < 0) {
        /* Fallback: любое host bridge (class 06:00:00) AMD. */
        for (i = 0; i < 16u; i++) {
            int cand = delta_drv_pci_find_class(0x060000u, i);
            uint32_t cid;
            if (cand < 0)
                break;
            cid = delta_drv_pci_read((unsigned)cand, 0x00u);
            if ((cid & 0xFFFFu) == AMD_CHIPSET_VENDOR) {
                pci = cand;
                break;
            }
        }
    }
    if (pci < 0) {
        delta_serial_print("AMD-HOST: device not present\n");
        return 0;
    }

    id = delta_drv_pci_read((unsigned)pci, 0x00u);
    cls = delta_drv_pci_read((unsigned)pci, 0x08u);
    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);

    p = line;
    p = amd_str(p, "AMD-HOST ready chip=");
    p = amd_str(p, found ? found->chip : "amd-host");
    p = amd_str(p, " pci=");
    p = amd_pci_bdf(p, (unsigned)pci);
    p = amd_str(p, " vendor=0x");
    p = amd_hex32(p, id & 0xFFFFu);
    p = amd_str(p, " device=0x");
    p = amd_hex32(p, (id >> 16) & 0xFFFFu);
    p = amd_str(p, " rev=0x");
    p = amd_hex32(p, (cls >> 24) & 0xFFu);
    p = amd_str(p, " class=0x");
    p = amd_hex32(p, cls >> 8);
    p = amd_str(p, " cmd=0x");
    p = amd_hex32(p, cmd & 0xFFFFu);
    p = amd_str(p, "\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("amd-host", "1.0.0", "generic", amd_host_init, 0);
