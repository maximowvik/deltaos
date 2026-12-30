/* amd-lpc — внешний драйвер ISA/LPC bridge AMD (vendor 0x1022).
 * Включает I/O и memory decode у моста; ACPI/PM base берётся из ACPI
 * таблиц/FADT, поэтому конкретные vendor-регистры не программируются. */

#include "driver_entry.h"
#include "libdelta.h"
#include "chipset/amd_common.h"

typedef struct amd_lpc_id {
    uint16_t device;
    const char *chip;
} amd_lpc_id_t;

static const amd_lpc_id_t g_lpcs[] = {
    { 0x439Du, "sb7xx-sb8xx" },
    { 0x780Eu, "hudson" },
    { 0x790Eu, "fch" }
};

static int amd_lpc_init(unsigned arg)
{
    const amd_lpc_id_t *found = 0;
    int pci = -1;
    uint32_t id, cls, cmd;
    unsigned i;
    char line[224];
    char *p;

    (void)arg;
    for (i = 0; i < sizeof(g_lpcs) / sizeof(g_lpcs[0]); i++) {
        pci = delta_drv_pci_find(AMD_CHIPSET_VENDOR, g_lpcs[i].device);
        if (pci >= 0) {
            found = &g_lpcs[i];
            break;
        }
    }
    if (pci < 0) {
        /* Fallback: ISA bridge class 06:01:00 AMD. */
        for (i = 0; i < 16u; i++) {
            int cand = delta_drv_pci_find_class(0x060100u, i);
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
        delta_serial_print("AMD-LPC: device not present\n");
        return 0;
    }

    id = delta_drv_pci_read((unsigned)pci, 0x00u);
    cls = delta_drv_pci_read((unsigned)pci, 0x08u);
    cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    if ((cmd & 0x3u) != 0x3u) {
        (void)delta_drv_pci_write((unsigned)pci, 0x04u, cmd | 0x3u);
        cmd = delta_drv_pci_read((unsigned)pci, 0x04u);
    }

    p = line;
    p = amd_str(p, "AMD-LPC ready chip=");
    p = amd_str(p, found ? found->chip : "amd-lpc");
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
    p = amd_str(p, " acpi=table\n");
    *p = '\0';
    delta_serial_print(line);
    return 0;
}

DELTA_DRIVER_REGISTER("amd-lpc", "1.0.0", "generic", amd_lpc_init, 0);
