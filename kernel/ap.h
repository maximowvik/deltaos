#ifndef KERNEL_AP_H
#define KERNEL_AP_H

#include <stdint.h>

/* kernel/ap.h — запуск AP, TLB shootdown и AP idle (SMP-003/004/005). */

/* Запустить все enabled AP из топологии, создать для них idle-задачи,
 * выполнить INIT-SIPI и дождаться handshake. Возвращает число
 * реально запущенных AP (hw_started). */
int smp_start_aps(void);

/* IPv4/TLB shootdown IPI (вызывается из idt.c) и запрос очистки TLB
 * на всех CPU. Вызов безопасен при <2 запущенных CPU. */
void smp_tlb_shootdown(uint64_t virt);
void smp_tlb_shootdown_handler(void);
void smp_test_ipi_handler(void);
uint32_t smp_tlb_shootdown_count(void);
/* Boot-time проверка: broadcast IPI + TLB shootdown на AP и IF=0
 * pending-ветка; 1 = PASS. */
int smp_runtime_selftest(void);
/* Boot-time стресс-тест миграции задач CPU0<->CPU1; 1 = PASS. */
int smp_sched_migration_selftest(void);
/* Boot-time стресс-тест live-миграции RUNNING-задачи через scheduler IPI. */
int smp_sched_live_selftest(void);

#endif /* KERNEL_AP_H */
