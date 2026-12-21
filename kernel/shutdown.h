#ifndef KERNEL_SHUTDOWN_H
#define KERNEL_SHUTDOWN_H

/* Orderly shutdown: unload drivers, terminate processes, then power off/reboot. */
void kernel_shutdown_prepare(void);
void kernel_poweroff(void) __attribute__((noreturn));
void kernel_reboot(void) __attribute__((noreturn));

#endif
