#ifndef KERNEL_CPU_H
#define KERNEL_CPU_H

/* kernel/cpu.h — определение процессора (TODO 1.2.3, сводка при старте).
 * CPUID-обёртка без libc: модель из brand string (листья 0x80000002..4),
 * иначе — вендор из листа 0. На не-x86 хосте отдаёт "unknown". */

#include <stdint.h>

/* Записать модель процессора в buf (с завершающим NUL). */
void cpu_name(char *buf, uint32_t size);

/* Поддержка PCID (CPUID.1:ECX[17]). */
int cpu_has_pcid(void);
/* Поддержка NX (CPUID.80000001H:EDX[20]). */
int cpu_has_nx(void);
/* Поддержка MTRR (CPUID.1:EDX[12]) и PAT (CPUID.1:EDX[16]). */
int cpu_has_mtrr(void);
int cpu_has_pat(void);
/* Физическая разрядность адресов (CPUID.80000008H:EAX[7:0], 32..52). */
uint32_t cpu_phys_addr_bits(void);

#endif /* KERNEL_CPU_H */
