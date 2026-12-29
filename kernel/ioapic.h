#ifndef KERNEL_IOAPIC_H
#define KERNEL_IOAPIC_H

#include <stdint.h>

/* kernel/ioapic.h — маршрутизация ISA IRQ через I/O APIC (MADT type 1/2). */

/* Инициализация на BSP после lapic_init_bsp(): маскирует PIC, переводит
 * уже включённые irq_enable() линии (0..15) на redirection entries IOAPIC.
 * Возвращает 1, если IOAPIC найден и активирован, 0 — нет IOAPIC,
 * -1 — ошибка. */
int ioapic_init_bsp(void);
int ioapic_active(void);

/* Маршрутизировать/замаскировать линию ISA IRQ с учётом MADT ISO. */
int ioapic_route_irq(uint8_t irq);
void ioapic_mask_irq(uint8_t irq);
uint32_t ioapic_routed_mask(void);
uint32_t ioapic_entries(void);

#endif /* KERNEL_IOAPIC_H */
