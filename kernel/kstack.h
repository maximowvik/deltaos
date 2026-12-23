#ifndef KERNEL_KSTACK_H
#define KERNEL_KSTACK_H

#include <stdint.h>

/* kernel/kstack.h — фиксированные kernel-стеки задач с guard-страницами.
 *
 * Пул из KSTACK_MAX_SLOTS слотов (по одному на task-slot 1..31) в
 * отдельном 2-МиБ виртуальном окне в верхней половине адресного
 * пространства (не пересекается с identity-картой и MMIO-адресами вроде
 * framebuffer BAR0). Slot-страницы маппятся 4-КиБ PTE при kstack_init()
 * до создания любых user-пространств (поэтому все последующие CR3
 * клонируют готовые маппинги). Guard-страница ниже каждого стека
 * остаётся unmapped. */

#define KSTACK_VA_BASE      0xFFFF800000000000ULL
#define KSTACK_WINDOW_SIZE  0x00400000ULL /* одно 4-МиБ окно */
#define KSTACK_MAX_SLOTS    63u         /* SCHED_MAX_TASKS - 1 (slot 0 = boot) */
#define KSTACK_GUARD_PAGES  1u
/* 48 КиБ на задачу: файловые операции DeltaFS держат на стеке несколько
 * 4-КиБ блоков (create -> txn_commit -> checkpoint -> journal). */
#define KSTACK_STACK_PAGES  12u
#define KSTACK_SLOT_PAGES   (KSTACK_GUARD_PAGES + KSTACK_STACK_PAGES)
#define KSTACK_STACK_SIZE   (KSTACK_STACK_PAGES * 4096u)
#define KSTACK_SLOT_SIZE    (KSTACK_SLOT_PAGES * 4096u)

/* Отдельные IST-стеки (#DF/NMI/#MC) в свободной части окна kstack:
 * 63 слота по 13 страниц занимают 0x333000, IST-область — 0x380000..0x389000. */
#define KSTACK_IST_BASE         (KSTACK_VA_BASE + 0x00380000ULL)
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
uint64_t kstack_slot_guard(unsigned slot);
uint64_t kstack_slot_top(unsigned slot);

int kstack_ist_ready(void);
uint64_t kstack_ist_top(unsigned idx);

#endif /* KERNEL_KSTACK_H */
