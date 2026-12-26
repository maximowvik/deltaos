#include "irq.h"
#include "pic.h"
#include "printk.h"
#include "idt.h"
#include "exceptions.h"
#include "sched.h"
#include "meteorit_perf.h"
#include "input.h"

#define IRQ_COUNT 16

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

/* Default handler for any IRQ without a registered handler */
void irq_default_handler(uint8_t irq)
{
    pic_send_eoi(irq);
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
    (void)irq;
    tick_count++;
    /* Stack-overflow detection (TODO 1.3.2): раз в tick проверяем, что
     * текущий стек не в критической близости к низу и canary цел;
     * провал — лог и остановка внутри проверки. До
     * exc_init_kernel_stack() проверка — no-op. */
    exc_stack_check_now();
    /* L1.5: событийное пробуждение по вводу — опрашиваем устройства
     * каждый тик и будим ожидающих через sched_wake_input() в in_push(). */
    (void)input_poll_devices();
    meteorit_perf_poll(); /* неблокирующий дренаж буфера COM1 */
    pic_send_eoi(0);  // Acknowledge the interrupt
    /* Таймерная преемпция (TODO 1.4.1): уменьшает квант текущей задачи
     * и при необходимости выставляет sched_switch_esp; фактическое
     * переключение выполнит idt_common_stub после возврата из handler'а. */
    sched_tick();
}

/* Entry point used by idt_exception_handler for IRQ vectors (vector >= 32).
 * vector = 32 + irq, so pass irq = vector - 32. */
void irq_handler_entry(uint8_t irq)
{
    irq_dispatch(irq);
}