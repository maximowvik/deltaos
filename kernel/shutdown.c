/* kernel/shutdown.c — штатное завершение: драйверы, процессы, ACPI. */
#include "shutdown.h"
#include "driver.h"
#include "process.h"
#include "usrdrv.h"
#include "printk.h"
#include "drivers/acpi/acpi.h"
#include "drivers/system/power.h"
#include "sched.h"

static int g_shutdown_prepared;
static int g_shutdown_in_progress;

int kernel_shutdown_in_progress(void)
{
    return g_shutdown_in_progress;
}

void kernel_shutdown_prepare(void)
{
    int n;
    if (g_shutdown_prepared)
        return;
    g_shutdown_prepared = 1;
    g_shutdown_in_progress = 1;
    klog_print(KLOG_INFO, "[shutdown] begin\n");
    usrdrv_shutdown_all();
    n = driver_shutdown_all();
    klog_print(KLOG_INFO, "[shutdown] builtin drivers unloaded=%d\n", n);
    n = proc_shutdown_all(proc_current_pid());
    klog_print(KLOG_INFO, "[shutdown] processes terminated=%d\n", n);
    klog_print(KLOG_INFO, "[shutdown] complete\n");
}

void kernel_poweroff(void)
{
    kernel_shutdown_prepare();
    klog_print(KLOG_INFO, "[shutdown] poweroff\n");
    acpi_poweroff();
    hw_poweroff();
    for (;;) __asm__ volatile("cli; hlt");
}

void kernel_reboot(void)
{
    kernel_shutdown_prepare();
    klog_print(KLOG_INFO, "[shutdown] reboot\n");
    acpi_reboot();
    hw_reboot();
    for (;;) __asm__ volatile("cli; hlt");
}
