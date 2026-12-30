#include "pic.h"
#include <stdint.h>

/* Minimal port I/O */
static inline void outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

void pic_init(void)
{
    /* ── Master PIC ────────────────────────────────────────────── */
    outb(PIC1_COMMAND, ICW1_MASTER); /* ICW1: edge-triggered, cascaded */
    outb(PIC1_DATA, ICW2_MASTER);    /* ICW2: base = 0x20 (vector 32) */
    outb(PIC1_DATA, ICW3_MASTER);    /* ICW3: slave on IR2 of master */
    outb(PIC1_DATA, ICW4_MASTER);    /* ICW4: 8086 mode */

    /* ── Slave PIC ─────────────────────────────────────────────── */
    outb(PIC2_COMMAND, ICW1_SLAVE);  /* ICW1: edge-triggered, cascaded */
    outb(PIC2_DATA, ICW2_SLAVE);     /* ICW2: base = 0x28 (vector 40) */
    outb(PIC2_DATA, ICW3_SLAVE);     /* ICW3: slave ID = 2 → on IR2 of master */
    outb(PIC2_DATA, ICW4_SLAVE);     /* ICW4: 8086 mode */

    /* ── Disable all IRQs ──────────────────────────────────────── */
    outb(PIC1_DATA, 0xFF);  /* master mask: all disabled */
    outb(PIC2_DATA, 0xFF);  /* slave mask: all disabled */
}

void pic_enable_irq(uint8_t irq)
{
    if (irq < 8) {
        /* IRQ 0..7 → master PIC data port 0x21 */
        uint8_t mask = inb(PIC1_DATA) & ~(1u << irq);
        outb(PIC1_DATA, mask);
    } else {
        /* IRQ 8..15 → slave PIC data port 0xA1; master must also unmask
         * the cascade IRQ2 or slave interrupts never reach the CPU. */
        uint8_t master = inb(PIC1_DATA) & ~(1u << 2);
        outb(PIC1_DATA, master);
        uint8_t mask = inb(PIC2_DATA) & ~(1u << (irq - 8));
        outb(PIC2_DATA, mask);
    }
}

/* ELCR1/ELCR2: bit=1 selects level-triggered for an IRQ. IRQ0,1,2,8,13
 * are fixed edge-triggered by PC/AT convention. */
void pic_disable_irq(uint8_t irq)
{
    if (irq < 8) {
        uint8_t mask = inb(PIC1_DATA) | (uint8_t)(1u << irq);
        outb(PIC1_DATA, mask);
    } else if (irq < 16) {
        uint8_t mask = inb(PIC2_DATA) | (uint8_t)(1u << (irq - 8));
        outb(PIC2_DATA, mask);
    }
}

void pic_disable_all(void)
{
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);
}

void pic_set_irq_trigger(uint8_t irq, int level)
{
    static const uint8_t fixed_edge[] = { 0, 1, 2, 8, 13 };
    uint8_t port;
    uint8_t bit;

    if (irq >= 16)
        return;
    for (unsigned i = 0; i < sizeof(fixed_edge) / sizeof(fixed_edge[0]); i++) {
        if (irq == fixed_edge[i])
            return;
    }

    port = irq < 8 ? 0x4D0 : 0x4D1;
    bit = (uint8_t)(1u << (irq & 7u));
    if (level)
        outb(port, inb(port) | bit);
    else
        outb(port, inb(port) & (uint8_t)~bit);
}

int pic_irq_spurious_action(uint8_t irq)
{
    uint8_t port;

    if (irq != 7u && irq != 15u)
        return 0;
    port = (irq == 7u) ? PIC1_COMMAND : PIC2_COMMAND;
    outb(port, 0x0Bu); /* OCW3: read ISR */
    return pic_spurious_action(irq, inb(port));
}

void pic_send_eoi(uint8_t irq)
{
    if (irq == 0xFF) {
        outb(PIC1_COMMAND, 0x20);
        outb(PIC2_COMMAND, 0x20);
        return;
    }
    if (irq < 8) {
        outb(PIC1_COMMAND, 0x20);
    } else {
        /* IRQ 8..15 приходят через каскад master'а на IR2 — EOI
         * нужен обоим контроллерам, иначе master не примет
         * следующее прерывание от slave. */
        outb(PIC2_COMMAND, 0x20);
        outb(PIC1_COMMAND, 0x20);
    }
}