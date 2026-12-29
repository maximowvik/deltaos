#ifndef PIC_H
#define PIC_H

#include <stdint.h>

/* PIC ports */
#define PIC1_COMMAND   0x20
#define PIC1_DATA      0x21
#define PIC2_COMMAND   0xA0
#define PIC2_DATA      0xA1

/* ICW commands */
#define ICW1_MASTER   0x11   /* edge-triggered, cascaded */
#define ICW2_MASTER   0x20   /* base vector = 0x20 → IRQ0..7 → vectors 32..39 */
#define ICW3_MASTER   0x04   /* slave on IR2 of master */
#define ICW4_MASTER   0x01   /* 8086 mode */
#define ICW1_SLAVE    0x11   /* edge-triggered, cascaded */
#define ICW2_SLAVE    0x28   /* base vector = 0x28 → IRQ8..15 → vectors 40..47 */
#define ICW3_SLAVE    0x02   /* slave ID = 2 → on IR2 of master */
#define ICW4_SLAVE    0x01   /* 8086 mode */

/* Masks */
#define PIC1_MASK  0x01
#define PIC2_MASK  0x04

/* Enable IRQ0 (timer) */
#define PIC1_ENABLE 0x01

/* PIC initialization */
void pic_init(void);
void pic_enable_irq(uint8_t irq);
void pic_disable_irq(uint8_t irq);
void pic_disable_all(void);
void pic_set_irq_trigger(uint8_t irq, int level);

/* Send EOI (End Of Interrupt) to the PIC(s).
 * irq = 0..15, or 0xFF to send EOI to both PICs. */
void pic_send_eoi(uint8_t irq);

#endif /* PIC_H */