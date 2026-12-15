#ifndef KERNEL_BSOD_H
#define KERNEL_BSOD_H

#include <stdint.h>

/* Fatal blue screen (BSOD) with an informative stop-code report.
 * Implemented in kernel/bsod.c; bsod_fatal() draws the full-screen VGA
 * message, emits the same report to COM1 for tests, then halts the CPU. */
void bsod_fatal(uint32_t code, const char *detail,
                const uint32_t *frame, uint32_t cr2);

#endif /* KERNEL_BSOD_H */
