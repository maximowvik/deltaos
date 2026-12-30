/* entry.c — каркас внешнего KMD-пакета amd-stoney (Stoney Ridge).
 *
 * Milestone 1 checklist (TODO):
 *  1. PCI: включить Bus Master + Memory Space, проверить/замапить BAR0 256K.
 *  2. Доступ к регистрам: прямой MMIO и MM_INDEX/MM_DATA (см. reg.c).
 *  3. vi_common: тактирование DCE и отключение power gating (TODO).
 *  4. gmc_v8_0: aperture, MC_SHARED_CHMAP, UMA carve-out (TODO).
 *  5. Загрузчик stoney_*.bin из /system/firmware/amdgpu/ (TODO).
 *  6. dce_v11_0: golden registers, VGA off, CRTC init (TODO).
 *  7. Первый скан-аут: подхват GOP-режима (TODO).
 *  8. Page flip (CRTC_UPDATE_LOCK/GRPH_UPDATE) + polling vblank (TODO).
 *
 * Сейчас драйвер НЕ пишет в GPU/DCE/MC-регистры. Он только находит
 * 1002:98E4, включает PCI command bits, мапит BAR0 и логирует состояние. */

#include "driver_entry.h"
#include "libdelta.h"
#include "amd_stoney.h"

static stoney_regs_t g_regs;
static void *g_mmio;
static uint32_t g_pci;

static char *stoney_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *stoney_uint(char *p, unsigned value)
{
    char tmp[12];
    unsigned n = 0;
    if (value == 0u) {
        *p++ = '0';
        return p;
    }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static char *stoney_hex32(char *p, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    int shift;
    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = digits[(value >> shift) & 0xFu];
    return p;
}

static uint64_t stoney_bar0_addr(unsigned pci)
{
    uint32_t low = delta_drv_pci_read(pci, 0x10u);
    uint64_t addr;

    if (low == 0u || (low & 1u) != 0u)
        return 0u;
    addr = (uint64_t)(low & ~0xFu);
    if ((low & 0x6u) == 0x4u)
        addr |= ((uint64_t)delta_drv_pci_read(pci, 0x14u)) << 32;
    return addr;
}

static int stoney_init(unsigned arg)
{
    int pci;
    uint32_t id, cmd;
    uint64_t bar0;
    struct sys_drv_fb_info fb;
    int fb_active;
    char line[256];
    char *p;

    (void)arg;
    g_pci = 0u;
    g_mmio = 0;

    pci = delta_drv_pci_find(AMD_STONEY_VENDOR_ID, AMD_STONEY_DEVICE_ID);
    if (pci < 0) {
        delta_serial_print("AMD-STONEY: device 1002:98E4 not present\n");
        return 0;
    }
    g_pci = (uint32_t)pci;
    id = delta_drv_pci_read(g_pci, 0x00u);

    /* TODO(1): подтвердить полный набор PCI-битов по реальному BAR0. */
    cmd = delta_drv_pci_read(g_pci, 0x04u);
    if ((cmd & 0x6u) != 0x6u) {
        (void)delta_drv_pci_write(g_pci, 0x04u, cmd | 0x6u);
        cmd = delta_drv_pci_read(g_pci, 0x04u);
    }
    bar0 = stoney_bar0_addr(g_pci);
    if (bar0 == 0u) {
        delta_serial_print("AMD-STONEY: BAR0 missing/invalid\n");
        return 1;
    }
    g_mmio = delta_drv_mmio_map(bar0, AMD_STONEY_MMIO_SIZE);
    if (g_mmio && stoney_regs_init(&g_regs, g_mmio,
                                   AMD_STONEY_MMIO_SIZE) != 0)
        g_mmio = 0;

    fb_active = delta_drv_fb_get(&fb);

    p = line;
    p = stoney_str(p, "AMD-STONEY ready device=0x");
    p = stoney_hex32(p, (id >> 16) & 0xFFFFu);
    p = stoney_str(p, " bar0=0x");
    p = stoney_hex32(p, (uint32_t)bar0);
    p = stoney_str(p, " cmd=0x");
    p = stoney_hex32(p, cmd & 0xFFFFu);
    p = stoney_str(p, g_mmio ? " mmio=ok" : " mmio=fail");
    p = stoney_str(p, " indirect=");
    p = stoney_str(p, stoney_reg_indirect_ready(&g_regs) ? "ready" : "todo");
    p = stoney_str(p, " gop=");
    p = stoney_uint(p, fb_active ? fb.width : 0u);
    p = stoney_str(p, "x");
    p = stoney_uint(p, fb_active ? fb.height : 0u);
    p = stoney_str(p, " todo=vi_common,gmc_v8,dce_v11,scanout,flip\n");
    *p = '\0';
    delta_serial_print(line);
    if (!g_mmio)
        return 1;
    return 0;
}

static void stoney_exit(void)
{
    delta_serial_print("AMD-STONEY: exit\n");
    g_mmio = 0;
}

DELTA_DRIVER_REGISTER("amd-stoney", "0.1.0", "drm_kms", stoney_init,
                      stoney_exit);
