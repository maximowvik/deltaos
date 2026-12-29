#include "timer.h"
#include "pic.h"
#include "printk.h"
#include "irq.h"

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

volatile uint32_t tick_count = 0;

/* IRQ0 (timer) handler - increments tick counter.
 * Defined in irq.c; forward-declared here for registration.
 */
extern void irq0_handler(uint8_t irq);

void timer_init(void)
{
    /* PIT channel 0 commands: channel 0, lobyte/hibyte, mode 3 (square wave), binary */
    outb(0x43, 0x36);

    /* Divisor = 1193182 / TIMER_HZ → 250 Hz (меньше VM-exit в VirtualBox). */
    uint16_t divisor = (uint16_t)(1193182u / TIMER_HZ);
    outb(0x40, divisor & 0xFF);
    outb(0x40, (divisor >> 8) & 0xFF);

    /* Register IRQ0 handler (defined in irq.c) */
    irq_register_handler(0, irq0_handler);

    /* Enable IRQ0 (PIC until ioapic_init_bsp(), затем IOAPIC). */
    irq_enable(0);
}

void timer_enable(void)
{
    irq_enable(0);
}

void timer_disable(void)
{
    irq_disable(0);
}

uint32_t timer_get_ticks(void)
{
    return tick_count * TIMER_MS_PER_TICK;
}