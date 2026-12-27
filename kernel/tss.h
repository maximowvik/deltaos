#ifndef KERNEL_TSS_H
#define KERNEL_TSS_H

#include <stdint.h>

/* kernel/tss.h — 64-битный TSS и TSS.RSP0 для переключения kernel-стеков
 * при переходе из ring3/2/1 в ring0. */

#define TSS_MAX_CPUS 8u

typedef struct __attribute__((packed)) tss64 {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved2;
    uint64_t ist[7];
    uint64_t reserved3;
    uint16_t reserved4;
    uint16_t iomap_base;
} tss64_t;

typedef char tss64_size_check[(sizeof(tss64_t) == 104u) ? 1 : -1];

/* Инициализировать TSS CPU0 с заданным RSP0 (обычно _stack_end), записать
 * TSS-дескриптор в GDT и выполнить ltr. */
void tss_init(uint64_t boot_rsp0);

/* Инициализировать TSS для указанного CPU. */
void tss_init_cpu(unsigned cpu, uint64_t rsp0);

/* Обновить TSS.RSP0 (верх kernel-стека текущей задачи). */
int tss_set_rsp0(unsigned cpu, uint64_t rsp0);

/* Зеркало TSS.RSP0 CPU0 для asm-входа syscall (kernel/syscall_asm.S). */
extern volatile uint64_t syscall_kernel_rsp0;
uint64_t tss_get_rsp0(unsigned cpu);
/* IST1..IST7 (ist=1..7) — верх стека для IDT-гейта с тем же IST-индексом. */
int tss_set_ist(unsigned cpu, unsigned ist, uint64_t top);
uint64_t tss_get_ist(unsigned cpu, unsigned ist);
uint16_t tss_selector(unsigned cpu);
const tss64_t *tss_at(unsigned cpu);

#endif /* KERNEL_TSS_H */
