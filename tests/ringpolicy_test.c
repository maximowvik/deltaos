/* Host test for kernel/ringpolicy.c (logical ring classes and syscall matrix). */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kernel/ringpolicy.h"
#include "kernel/syscall.h"

static void test_classify(void)
{
    assert(ringpolicy_classify_path("/system/bin/deltaos_comand_line_interpretator.elf") == RING_CLASS_SYSTEM);
    assert(ringpolicy_classify_path("sda:/system/bin/deltaos_comand_line_interpretator.elf") == RING_CLASS_SYSTEM);
    assert(ringpolicy_classify_path("/system/bin/cmd.elf") == RING_CLASS_SYSTEM);
    assert(ringpolicy_classify_path("/system/bin/delta-driver.elf") == RING_CLASS_SERVICE);
    assert(ringpolicy_classify_path("/system/drivers/drm-kms/drm-kms.drv") ==
           RING_CLASS_SERVICE);
    assert(ringpolicy_classify_path("sda:/system/drivers/sb16/sb16.drv") ==
           RING_CLASS_SERVICE);
    assert(ringpolicy_classify_path("/programs/debug/testmenu.elf") ==
           RING_CLASS_SERVICE);
    assert(ringpolicy_classify_path("/programs/example.elf") == RING_CLASS_USER);
    assert(ringpolicy_classify_path("./nano.elf") == RING_CLASS_USER);
    assert(ringpolicy_classify_path("") == RING_CLASS_USER);
    assert(ringpolicy_manifest_ring_valid(1) == 1);
    assert(ringpolicy_manifest_ring_valid(2) == 1);
    assert(ringpolicy_manifest_ring_valid(0) == 0);
    assert(ringpolicy_manifest_ring_valid(3) == 0);
}

static void test_matrix(void)
{
    /* kernel/system/service may use everything */
    assert(ringpolicy_allows_syscall(0, 0, SYS_SELFTEST) == 1);
    assert(ringpolicy_allows_syscall(1, 0, SYS_SHELL_CMD) == 1);
    assert(ringpolicy_allows_syscall(2, 0, SYS_DRV_IO_READ) == 1);
    assert(ringpolicy_allows_syscall(2, 0, SYS_DRM_INFO) == 1);

    /* ordinary user programs: normal services allowed */
    assert(ringpolicy_allows_syscall(3, 0, SYS_OPEN) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_READ) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_FORK) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_EXEC) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_THREAD_CREATE) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DELTA_SPAWN) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DELTA_IPC_SEND) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_INFO) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_MODE_GET) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_FB_CREATE) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_FB_DESTROY) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_FB_INFO) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_FB_MAP) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_FB_UNMAP) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_FLIP) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_WIN_CREATE) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_WIN_COMPOSE) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_WIN_COMPOSE_RECT) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_GET_REFRESH_HZ) == 1);

    /* ordinary user programs: privileged operations denied */
    assert(ringpolicy_allows_syscall(3, 0, SYS_SHELL_CMD) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_SHELL_INIT) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_SHELL_INFO) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_BSOD) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_SELFTEST) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRV_IO_READ) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRV_PCI_FIND) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRV_MMIO_MAP) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRV_USB_CLAIM) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRV_NET_REGISTER) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRV_NET_TX_POP) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_NET_OPEN) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_NET_SEND) == 1);
    assert(ringpolicy_allows_syscall(3, 0, SYS_HW_MATCH) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DELTA_DRIVER_LOAD) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_USERDRV_REGISTER) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_LXMOD_LOAD) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRV_PKG_LOAD) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DRM_SET_MODE) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DELTA_CREATE_DEVICE) == 0);
    assert(ringpolicy_allows_syscall(3, 0, SYS_DELTA_CREATE_BLOCKDEV) == 0);

    /* unbounded values are clamped to the most restrictive class */
    assert(ringpolicy_allows_syscall(99, 0, SYS_SELFTEST) == 0);
    assert(strcmp(ringpolicy_name(RING_CLASS_SERVICE), "service") == 0);
}

int main(void)
{
    test_classify();
    test_matrix();
    puts("ringpolicy: OK");
    return 0;
}
