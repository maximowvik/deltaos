#ifndef KERNEL_SMP_H
#define KERNEL_SMP_H

#include <stdint.h>

/* kernel/smp.h — топология CPU и SMP-контекст планировщика (TODO 1.4.3).
 *
 * smp_init() определяет CPU по ACPI MADT (RSDT/XSDT) с откатом на
 * CPUID/boot_info->num_cpu и создаёт логические per-CPU дескрипторы.
 * Реальный запуск AP через INIT-SIPI и LAPIC-таймер в этой итерации не
 * выполняется: BSP запускает задачи, остальные CPU инициализированы как
 * per-CPU контексты планировщика (см. Documents/os/1.4.3-smp.md).
 */

#define SMP_MAX_CPUS 8
#define SMP_MAX_IOAPICS 4
#define SMP_MAX_ISOS 32

typedef struct smp_ioapic {
    uint32_t id;
    uint32_t addr;
    uint32_t gsi_base;
} smp_ioapic_t;

typedef struct smp_iso {
    uint8_t bus;
    uint8_t irq;
    uint32_t gsi;
    uint16_t flags;
} smp_iso_t;

typedef struct smp_cpu {
    int cpu_id;          /* логический индекс 0..SMP_MAX_CPUS-1 */
    uint32_t apic_id;    /* Local APIC ID из MADT/CPUID */
    int present;         /* описан прошивкой/MADT */
    int enabled;         /* разрешён (MADT flags bit0) */
    int online;          /* per-CPU контекст планировщика инициализирован */
    int hw_started;      /* реально запущен; сейчас только BSP */
    const char *source;  /* "bsp", "madt", "cpuid" */
} smp_cpu_t;

/* Инициализация топологии в ядре. Возвращает число логических CPU (>=1). */
int smp_init(void);

/* Сброс и разбор MADT без обращения к железу (host-тесты). */
void smp_reset(void);
int smp_parse_madt(const void *table, uint32_t length);
void smp_set_bsp_apic(uint32_t apic_id);

int smp_cpu_count(void);
int smp_present_count(void);
int smp_online_count(void);
int smp_hw_count(void);
int smp_madt_found(void);
uint32_t smp_apic_base(void);
uint32_t smp_bsp_apic_id(void);
const smp_cpu_t *smp_cpu_at(int index);

/* I/O APIC и Interrupt Source Override из MADT (для ioapic.c). */
int smp_ioapic_count(void);
const smp_ioapic_t *smp_ioapic_at(int index);
int smp_iso_count(void);
const smp_iso_t *smp_iso_at(int index);
uint32_t smp_irq_gsi(uint8_t irq, uint16_t *flags_out);

/* AP handshake: отметить CPU реально запущенным после локальной init. */
void smp_mark_cpu_started(int cpu_index);

#endif /* KERNEL_SMP_H */
