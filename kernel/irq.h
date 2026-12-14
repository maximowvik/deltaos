#ifndef IRQ_H
#define IRQ_H

#include <stdint.h>

/* Max number of IRQs (PIC supports 16: 8 master + 8 slave) */
#define IRQ_COUNT 16

/* Register an IRQ handler for IRQ number irq (0..15).
 * Returns 0 on success, non-zero if irq is out of range. */
int irq_register_handler(uint8_t irq, void (*handler)(uint8_t));

/* Default handler - used for IRQs without a registered handler:
 * logs the IRQ number and sends EOI. */
void irq_default_handler(uint8_t irq);

/* Entry point used by idt_exception_handler for IRQ vectors (vector >= 32).
 * vector = 32 + irq, so pass irq = vector - 32. */
void irq_handler_entry(uint8_t irq);

#endif /* IRQ_H */