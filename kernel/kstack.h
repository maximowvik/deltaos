#ifndef KERNEL_KSTACK_H
#define KERNEL_KSTACK_H

#include <stdint.h>

/* kernel/kstack.h — фиксированные kernel-стеки задач с guard-страницами.
 *
 * Пул из KSTACK_MAX_SLOTS слотов (по одному на task-slot 1..31) в
 * отдельном 2-МиБ виртуальном окне. Окно исключается из 2-МиБ identity-
 * карты ядра в vmem_init(), а slot-страницы маппятся 4-КиБ PTE при
 * kstack_init() до создания любых user-пространств (поэтому все
 * последующие CR3 клонируют готовые маппинги). Guard-страница ниже
 * каждого стека остаётся unmapped. */

#define KSTACK_VA_BASE      0xE0000000u
#define KSTACK_WINDOW_SIZE  0x00200000u /* одно 2-МиБ окно */
#define KSTACK_MAX_SLOTS    31u         /* SCHED_MAX_TASKS - 1 (slot 0 = boot) */
#define KSTACK_GUARD_PAGES  1u
#define KSTACK_STACK_PAGES  4u
#define KSTACK_SLOT_PAGES   (KSTACK_GUARD_PAGES + KSTACK_STACK_PAGES)
#define KSTACK_STACK_SIZE   (KSTACK_STACK_PAGES * 4096u)
#define KSTACK_SLOT_SIZE    (KSTACK_SLOT_PAGES * 4096u)

/* Отдельные IST-стеки (#DF/NMI/#MC) в свободной части окна kstack. */
#define KSTACK_IST_BASE         0xE00C0000u
#define KSTACK_IST_COUNT        3u
#define KSTACK_IST_DF           0u
#define KSTACK_IST_NMI          1u
#define KSTACK_IST_MC           2u
#define KSTACK_IST_GUARD_PAGES  1u
#define KSTACK_IST_STACK_PAGES  2u
#define KSTACK_IST_SLOT_PAGES   (KSTACK_IST_GUARD_PAGES + KSTACK_IST_STACK_PAGES)
#define KSTACK_IST_STACK_SIZE   (KSTACK_IST_STACK_PAGES * 4096u)
#define KSTACK_IST_SLOT_SIZE    (KSTACK_IST_SLOT_PAGES * 4096u)

int kstack_init(void);
int kstack_ready(void);
unsigned kstack_slot_count(void);
void *kstack_stack_base(unsigned slot);
uint32_t kstack_stack_size(void);
uint32_t kstack_slot_guard(unsigned slot);
uint32_t kstack_slot_top(unsigned slot);

int kstack_ist_ready(void);
uint32_t kstack_ist_top(unsigned idx);

#endif /* KERNEL_KSTACK_H */
