#include "irq.h"
#include "pic.h"
#include "printk.h"
#include "idt.h"
#include "exceptions.h"
#include "sched.h"
#include "meteorit_perf.h"
#include "input.h"
#include "lapic.h"
#include "percpu.h"
#include "ioapic.h"

#define IRQ_COUNT 16

static uint16_t g_irq_enabled;
static uint16_t g_irq_trigger_set;
static uint8_t g_irq_trigger_level[IRQ_COUNT];

/* Forward declarations */
void irq0_handler(uint8_t irq);
void irq_default_handler(uint8_t irq);

/* IRQ handler table */
static void (*irq_handlers[IRQ_COUNT])(uint8_t) = {
    [0]  = irq0_handler,
    [1]  = irq_default_handler,
    [2]  = irq_default_handler,
    [3]  = irq_default_handler,
    [4]  = irq_default_handler,
    [5]  = irq_default_handler,
    [6]  = irq_default_handler,
    [7]  = irq_default_handler,
    [8]  = irq_default_handler,
    [9]  = irq_default_handler,
    [10] = irq_default_handler,
    [11] = irq_default_handler,
    [12] = irq_default_handler,
    [13] = irq_default_handler,
    [14] = irq_default_handler,
    [15] = irq_default_handler,
};

void irq_enable(uint8_t irq)
{
    if (irq >= IRQ_COUNT)
        return;
    g_irq_enabled |= (uint16_t)(1u << irq);
    if (ioapic_active()) {
        if (ioapic_route_irq(irq) != 0)
            klog_print(KLOG_WARNING,
                       "[irq] failed to route IRQ%u via IOAPIC\n",
                       (unsigned)irq);
    } else {
        pic_enable_irq(irq);
    }
}

void irq_disable(uint8_t irq)
{
    if (irq >= IRQ_COUNT)
        return;
    g_irq_enabled &= (uint16_t)~(1u << irq);
    if (ioapic_active())
        ioapic_mask_irq(irq);
    else
        pic_disable_irq(irq);
}

void irq_set_trigger(uint8_t irq, int level)
{
    if (irq >= IRQ_COUNT)
        return;
    g_irq_trigger_set |= (uint16_t)(1u << irq);
    g_irq_trigger_level[irq] = level ? 1u : 0u;
    if (ioapic_active())
        (void)ioapic_route_irq(irq);
    else
        pic_set_irq_trigger(irq, level);
}

int irq_get_trigger_level(uint8_t irq)
{
    if (irq >= IRQ_COUNT || !(g_irq_trigger_set & (1u << irq)))
        return -1;
    return (int)g_irq_trigger_level[irq];
}

uint16_t irq_enabled_mask(void)
{
    return g_irq_enabled;
}

void irq_eoi(uint8_t irq)
{
    if (ioapic_active())
        lapic_eoi();
    else
        pic_send_eoi(irq);
}

/* Default handler for any IRQ without a registered handler */
void irq_default_handler(uint8_t irq)
{
    irq_eoi(irq);
    klog_print(KLOG_INFO, "![irq] irq=%d\\n", irq);
}

/* Register an IRQ handler. irq is 0..IRQ_COUNT-1. */
int irq_register_handler(uint8_t irq, void (*handler)(uint8_t))
{
    if (irq >= IRQ_COUNT || handler == NULL) {
        return -1;
    }
    irq_handlers[irq] = handler;
    return 0;
}

/* Dispatch to the appropriate IRQ handler based on vector (vector = 32 + irq) */
void irq_dispatch(uint8_t irq)
{
    if (irq < IRQ_COUNT && irq_handlers[irq] != NULL) {
        irq_handlers[irq](irq);
    } else {
        irq_default_handler(irq);
    }
}

/* IRQ0 (timer) handler - increments tick counter */
void irq0_handler(uint8_t irq)
{
    extern uint32_t tick_count;
    uint32_t cpu = delta_cpu_id();
    (void)irq;
    if (cpu == 0u) {
        tick_count++;
        /* Stack-overflow detection (TODO 1.3.2): раз в tick проверяем,
         * что текущий стек не в критической близости к низу и canary цел. */
        exc_stack_check_now();
        /* L1.5: событийное пробуждение по вводу. */
        (void)input_poll_devices();
        meteorit_perf_poll(); /* неблокирующий дренаж буфера COM1 */
        /* EOI уже отправлен в idt_exception_handler до входа в обработчик. */
    } else {
        lapic_note_timer_irq();
        /* LAPIC EOI уже отправлен в idt_exception_handler. */
    }
    /* Во время калибровки LAPIC timer (BSP, до старта AP) не вытесняем
     * загрузочную задачу — тики только считаются. */
    if (!lapic_calibrating())
        sched_tick();
}

/* Entry point used by idt_exception_handler for IRQ vectors (vector >= 32).
 * vector = 32 + irq, so pass irq = vector - 32. */
void irq_handler_entry(uint8_t irq)
{
    irq_dispatch(irq);
}