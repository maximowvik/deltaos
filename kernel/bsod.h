#ifndef KERNEL_BSOD_H
#define KERNEL_BSOD_H

#include <stdint.h>

/* Fatal blue screen (BSOD) with an informative stop-code report.
 * Implemented in kernel/bsod.c; bsod_fatal() draws the full-screen VGA
 * message, emits the same report to COM1 for tests, then halts the CPU. */
#define BSOD_STOP_DRIVER_PACKAGE_INVALID   0x000000C0u
#define BSOD_STOP_DRIVER_SANDBOX_VIOLATION 0x000000C1u
#define BSOD_STOP_DRIVER_CRASHED           0x000000C2u

void bsod_fatal(uint32_t code, const char *detail,
                const uint64_t *frame, uint64_t cr2);

#endif /* KERNEL_BSOD_H */
