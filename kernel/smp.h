#ifndef KERNEL_SMP_H
#define KERNEL_SMP_H

#include <stdint.h>

/* kernel/smp.h — топология CPU и SMP-контекст планировщика (TODO 1.4.3).
 *
 * smp_init() определяет CPU по ACPI MADT (выбор XSDT/RSDT из RSDP с
 * проверкой checksum, 64-битные адреса SDT). Если валидной MADT нет,
 * остаётся безопасный BSP-only fallback без синтеза APIC ID.
 * Реальный запуск AP через INIT-SIPI и LAPIC-таймер выполняется
 * отдельным этапом (TODO SMP-003); без него BSP запускает задачи один.
 * См. Documents/os/1.4.3-smp.md.
 */

#define SMP_MAX_CPUS 8
#define SMP_MAX_IOAPICS 4
#define SMP_MAX_ISOS 16

typedef struct __attribute__((packed)) smp_ioapic {
    uint8_t id;
    uint32_t addr;
    uint32_t gsi_base;
} smp_ioapic_t;

typedef struct smp_iso {
    uint32_t gsi;
    uint16_t flags;
    uint8_t bus;
    uint8_t irq;
} smp_iso_t;

typedef struct smp_cpu {
    const char *source;  /* "bsp", "madt", "cpuid" */
    uint32_t apic_id;    /* Local APIC ID из MADT/CPUID */
    uint8_t cpu_id;      /* логический индекс 0..SMP_MAX_CPUS-1 */
    uint8_t present : 1;     /* описан прошивкой/MADT */
    uint8_t enabled : 1;     /* разрешён (MADT flags bit0) */
    uint8_t online : 1;      /* локальная инициализация завершена (handshake) */
    uint8_t hw_started : 1;  /* реально запущен; сейчас только BSP/AP */
    uint8_t failed : 1;      /* запуск AP завершился ошибкой/таймаутом */
} smp_cpu_t;

/* Инициализация топологии в ядре. Возвращает число логических CPU (>=1). */
int smp_init(void);

/* Сброс и разбор MADT без обращения к железу (host-тесты). */
void smp_reset(void);
int smp_parse_madt(const void *table, uint32_t length);
uint64_t smp_rsdp_find_madt(const void *rsdp);
void smp_set_bsp_apic(uint32_t apic_id);

int smp_cpu_count(void);
int smp_present_count(void);
int smp_online_count(void);
int smp_hw_count(void);
uint32_t smp_online_mask(void);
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
/* AP не запустился/завис: исключить CPU из online-маски. */
void smp_mark_cpu_failed(int cpu_index);

#endif /* KERNEL_SMP_H */
