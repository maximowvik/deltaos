/* kernel/ringpolicy.c — логические ring-классы и матрица syscall. */

#include "ringpolicy.h"

#include "syscall.h"

#include <string.h>

static int rp_streq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int rp_contains(const char *s, const char *needle)
{
    int nlen;

    if (!s || !needle)
        return 0;
    nlen = (int)strlen(needle);
    if (nlen == 0)
        return 0;
    while (*s) {
        int i = 0;
        while (i < nlen && s[i] == needle[i])
            i++;
        if (i == nlen)
            return 1;
        s++;
    }
    return 0;
}

static const char *rp_basename(const char *path)
{
    const char *base = path;
    const char *p;

    if (!path)
        return "";
    for (p = path; *p; p++) {
        if (*p == '/')
            base = p + 1;
    }
    return base;
}

static int rp_ends_with(const char *s, const char *suffix)
{
    int slen;
    int suflen;

    if (!s || !suffix)
        return 0;
    slen = (int)strlen(s);
    suflen = (int)strlen(suffix);
    if (suflen > slen)
        return 0;
    return rp_streq(s + slen - suflen, suffix);
}

int ringpolicy_classify_path(const char *path)
{
    const char *base;

    if (!path || !path[0])
        return RING_CLASS_USER;
    base = rp_basename(path);
    if (rp_streq(base, "deltaos_comand_line_interpretator.elf") || rp_streq(base, "cmd.elf"))
        return RING_CLASS_SYSTEM;
    if (rp_streq(base, "delta-driver.elf"))
        return RING_CLASS_SERVICE;
    if (rp_streq(base, "testmenu.elf"))
        return RING_CLASS_SERVICE;
    if (rp_streq(base, "meteorit-wm.elf") ||
        rp_streq(base, "meteorit-compositor.elf") ||
        rp_streq(base, "meteoritd.elf"))
        return RING_CLASS_SERVICE;
    if (rp_contains(path, "/system/drivers/") || rp_ends_with(base, ".drv"))
        return RING_CLASS_SERVICE;
    if (rp_contains(path, "/system/"))
        return RING_CLASS_SERVICE;
    return RING_CLASS_USER;
}

int ringpolicy_manifest_ring_valid(uint32_t ring)
{
    return ring == (uint32_t)RING_CLASS_SYSTEM ||
           ring == (uint32_t)RING_CLASS_SERVICE;
}

const char *ringpolicy_name(int ring)
{
    switch (ring) {
    case RING_CLASS_KERNEL:  return "kernel";
    case RING_CLASS_SYSTEM:  return "system";
    case RING_CLASS_SERVICE: return "service";
    case RING_CLASS_USER:    return "user";
    default:                 return "?";
    }
}

static int rp_is_driver_syscall(uint32_t nr)
{
    switch (nr) {
    case SYS_DRV_PCI_FIND:
    case SYS_DRV_PCI_READ:
    case SYS_DRV_PCI_WRITE:
    case SYS_DRV_IO_READ:
    case SYS_DRV_IO_WRITE:
    case SYS_DRV_MMIO_MAP:
    case SYS_DRV_DMA_ALLOC:
    case SYS_DRV_SHM_PHYS:
    case SYS_DRV_FB_GET:
    case SYS_DRV_FB_SET:
    case SYS_DRV_PCI_FIND_CLASS:
    case SYS_DRV_PKG_COUNT:
    case SYS_DRV_PKG_INFO:
    case SYS_DRV_PKG_LOAD:
    case SYS_DRV_PKG_UNLOAD:
    case SYS_DRV_PKG_RESTART:
    case SYS_HW_MATCH:
    case SYS_DRV_USB_CLAIM:
    case SYS_DRV_USB_DEVICE_ADD:
    case SYS_DRV_USB_KEY_EVENT:
    case SYS_DRV_USB_REPORT:
    case SYS_DRV_ACPI_CLAIM:
    case SYS_DRV_ACPI_NOTIFY:
    case SYS_DRV_NET_REGISTER:
    case SYS_DRV_NET_UNREGISTER:
    case SYS_DRV_NET_TX_POP:
    case SYS_DRV_NET_RX_PUSH:
    case SYS_DRV_DISPLAY_EVENT:
    case SYS_DRV_DRM_FLIP_DONE:
        return 1;
    default:
        return 0;
    }
}

static int rp_is_admin_syscall(uint32_t nr)
{
    switch (nr) {
    case SYS_SHELL_INIT:
    case SYS_SHELL_CMD:
    case SYS_UI_POLL:
    case SYS_SCROLL:
    case SYS_SHELL_INFO:
    case SYS_BSOD:
    case SYS_SELFTEST:
    case SYS_DELTA_CREATE_DEVICE:
    case SYS_DELTA_CREATE_BLOCKDEV:
    case SYS_DELTA_DRIVER_LOAD:
    case SYS_DELTA_DRIVER_UNLOAD:
    case SYS_USERDRV_REGISTER:
    case SYS_USERDRV_LOAD:
    case SYS_USERDRV_UNLOAD:
    case SYS_USERDRV_INFO:
    case SYS_LXMOD_REGISTER:
    case SYS_LXMOD_LOAD:
    case SYS_LXMOD_UNLOAD:
    case SYS_LXMOD_INFO:
    case SYS_DRM_SET_MODE:
    case SYS_DRM_SET_MODE_AUTO:
        return 1;
    default:
        return 0;
    }
}

int ringpolicy_allows_syscall(int ring, int driver_id, uint32_t nr)
{
    if (ring < RING_CLASS_KERNEL)
        ring = RING_CLASS_KERNEL;
    if (ring > RING_CLASS_MAX)
        ring = RING_CLASS_USER;

    /* Ядро и системный shell доверены; драйверы дополнительно ограничены
     * usrdrv-allowlist в syscall_dispatch. */
    if (ring <= RING_CLASS_SYSTEM)
        return 1;
    if (ring == RING_CLASS_SERVICE)
        return 1;
    if (driver_id > 0)
        return 1;

    /* ring3: обычные пользовательские программы не получают доступ к
     * shell-бэкенду, драйверной/административной подсистеме и сырому
     * оборудованию. */
    if (rp_is_driver_syscall(nr))
        return 0;
    if (rp_is_admin_syscall(nr))
        return 0;
    return 1;
}
