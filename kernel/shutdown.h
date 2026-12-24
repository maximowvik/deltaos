#ifndef KERNEL_SHUTDOWN_H
#define KERNEL_SHUTDOWN_H

/* Orderly shutdown: unload drivers, terminate processes, then power off/reboot. */
void kernel_shutdown_prepare(void);
/* 1 во время штатного выключения/перезагрузки: подавляет BSOD драйверов. */
int kernel_shutdown_in_progress(void);
void kernel_poweroff(void) __attribute__((noreturn));
void kernel_reboot(void) __attribute__((noreturn));

#endif
