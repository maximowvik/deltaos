#ifndef KERNEL_GDT_H
#define KERNEL_GDT_H

#include <stdint.h>

/* kernel/gdt.h — собственная GDT ядра DeltaOS.
 *
 * Селекторы 0x08/0x10 сохранены как ring0 code/data (их использует
 * существующий код входа/IDT), добавлены селекторы ring1..ring3 и
 * 16-байтовые TSS64-дескрипторы (по два слота GDT на CPU). */

#define GDT_SEL_RING0_CODE   0x08u
#define GDT_SEL_RING0_DATA   0x10u
#define GDT_SEL_RING1_CODE   0x18u
#define GDT_SEL_RING1_DATA   0x20u
#define GDT_SEL_RING2_CODE   0x28u
#define GDT_SEL_RING2_DATA   0x30u
/* Для SYSRET нужен порядок data=base+8, code=base+16:
 * STAR[63:48]=0x33 (RPL3) -> SS=0x33+8=0x3B, CS=0x33+16=0x43. */
#define GDT_SEL_RING3_DATA   0x38u
#define GDT_SEL_RING3_CODE   0x40u

/* Пользовательские селекторы ring3 с RPL=3 (CS/SS в iret-кадрах). */
#define GDT_SEL_USER_CS      0x43u
#define GDT_SEL_USER_SS      0x3Bu

/* Базы селекторов для IA32_STAR: kernel CS=0x08/SS=0x10,
 * user base=0x33 (уже с RPL3): SS=0x3B, CS=0x43. */
#define GDT_STAR_KERNEL_BASE 0x08u
#define GDT_STAR_USER_BASE   0x33u

#define GDT_TSSABLE_INDEX    9u
#define GDT_SEL_TSS_BASE     0x48u
#define GDT_TSS_MAX          8u
#define GDT_ENTRY_COUNT      (GDT_TSSABLE_INDEX + GDT_TSS_MAX * 2u)

/* Инициализировать статическую таблицу GDT и загрузить её (lgdt). */
void gdt_init(void);

/* Повторно загрузить активную GDT (после записи TSS-дескриптора). */
void gdt_load(void);

/* Записать 16-байтовый TSS64-дескриптор CPU в GDT. */
void gdt_set_tss_descriptor(unsigned cpu, uint64_t base, uint32_t limit);

/* Селектор TSS для CPU (0 — если CPU вне диапазона). */
uint16_t gdt_tss_selector(unsigned cpu);

/* Кодирование стандартных 64-битных code/data дескрипторов (для тестов
 * и будущей инициализации). */
uint64_t gdt_make_code_desc(unsigned dpl);
uint64_t gdt_make_data_desc(unsigned dpl);

#ifdef GDT_HOST_TEST
uint64_t gdt_host_entry(unsigned index);
uint16_t gdt_host_limit(void);
#endif

#endif /* KERNEL_GDT_H */
