#ifndef KERNEL_LAPIC_H
#define KERNEL_LAPIC_H

#include <stdint.h>

/* kernel/lapic.h — Local APIC: EOI, IPI и таймер для AP (SMP-003/005). */

#define LAPIC_TIMER_VECTOR   32u   /* тот же вектор, что IRQ0 (sched_tick) */
#define LAPIC_TLB_VECTOR     0xFBu /* IPI TLB shootdown */
#define LAPIC_TEST_VECTOR    0xFCu /* IPI самопроверки */
#define LAPIC_RESCHED_VECTOR 0xFAu /* scheduler IPI: resched/migration */
#define LAPIC_SPURIOUS_VECTOR 0xFFu /* spurious interrupt LAPIC (без EOI) */

void lapic_init_bsp(void);
void lapic_init_ap(void);
void lapic_timer_start_ap(void);
void lapic_eoi(void);
int lapic_vector_in_service(uint32_t vector);
void lapic_send_ipi(uint32_t apic_id, uint32_t vector);
void lapic_send_ipi_all_others(uint32_t vector);
void lapic_send_init(uint32_t apic_id);
void lapic_send_init_deassert(uint32_t apic_id);
void lapic_send_sipi(uint32_t apic_id, uint8_t vector);
uint32_t lapic_id(void);
int lapic_x2apic_mode(void);

/* Диагностика/тесты. */
uint32_t lapic_ipi_count(void);
uint32_t lapic_timer_irq_count(void);
void lapic_note_timer_irq(void);
/* 1 во время калибровки LAPIC timer: irq0 не должен вызывать sched_tick. */
int lapic_calibrating(void);

#endif /* KERNEL_LAPIC_H */
