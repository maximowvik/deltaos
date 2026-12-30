#ifndef KERNEL_SPINLOCK_H
#define KERNEL_SPINLOCK_H

#include <stdint.h>

#include "smp.h"

/* kernel/spinlock.h — рекурсивный irq-safe spinlock для SMP (SMP-001).
 *
 * spin_lock_irqsave() отключает локальные прерывания до возврата flags,
 * поэтому один CPU не может войти в тот же критический участок из IRQ.
 * Повторный вход с того же CPU увеличивает depth (recursive lock): это
 * позволяет публичным функциям VM/heap/physmem вызывать друг друга без
 * отдельного набора unlocked-вариантов. Хост-тесты компилируются как
 * hosted и получают однопоточные no-op заглушки. */

#if defined(__STDC_HOSTED__) && __STDC_HOSTED__

typedef struct spinlock {
    volatile uint32_t owner;
    volatile uint32_t depth;
}
spinlock_t;

#define SPINLOCK_INIT { 0u, 0u }

static inline uint32_t spin_lock_irqsave(spinlock_t *lock)
{
    if (lock) {
        if (lock->owner == 1u) {
            lock->depth++;
        } else {
            lock->owner = 1u;
            lock->depth = 1u;
        }
    }
    return 0u;
}

static inline void spin_unlock_irqrestore(spinlock_t *lock, uint32_t flags)
{
    (void)flags;
    if (!lock || lock->owner != 1u)
        return;
    if (lock->depth > 1u) {
        lock->depth--;
    } else {
        lock->depth = 0u;
        lock->owner = 0u;
    }
}

static inline int spin_lock_owned(const spinlock_t *lock)
{
    return lock && lock->owner == 1u && lock->depth != 0u;
}

static inline int spin_cpu_waiting(uint32_t cpu)
{
    (void)cpu;
    return 0;
}

#else /* freestanding kernel */

/* 1, пока CPU крутится в spin_lock_irqsave с IF=0 в ожидании владельца.
 * TLB shootdown не должен синхронно ждать такой CPU: его IPI будет
 * обработан позже, а инвалидация отмечается как g_tlb_full. */
extern volatile uint32_t g_spin_waiting[SMP_MAX_CPUS];

static inline int spin_cpu_waiting(uint32_t cpu)
{
    if (cpu >= SMP_MAX_CPUS)
        return 0;
    return __atomic_load_n(&g_spin_waiting[cpu], __ATOMIC_ACQUIRE) != 0u;
}

typedef struct spinlock {
    volatile uint32_t owner;   /* 0 = free, cpu_id + 1 = owner */
    volatile uint32_t depth;   /* recursive acquisition depth */
}
spinlock_t;

#define SPINLOCK_INIT { 0u, 0u }

extern uint32_t delta_cpu_id(void);

static inline uint32_t spin_irq_save(void)
{
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return (uint32_t)flags;
}

static inline void spin_irq_restore(uint32_t flags)
{
    if (flags & 0x200u)
        __asm__ volatile("sti" : : : "memory");
}

static inline uint32_t spin_lock_irqsave(spinlock_t *lock)
{
    uint32_t flags = spin_irq_save();
    uint32_t cpu = delta_cpu_id();
    uint32_t me = cpu + 1u;
    uint32_t waited = 0u;

    if (__atomic_load_n(&lock->owner, __ATOMIC_ACQUIRE) == me) {
        __atomic_add_fetch(&lock->depth, 1u, __ATOMIC_RELAXED);
        return flags;
    }
    for (;;) {
        uint32_t expected = 0u;
        if (__atomic_compare_exchange_n(&lock->owner, &expected, me, false,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            break;
        if (!waited) {
            if (cpu < SMP_MAX_CPUS)
                __atomic_store_n(&g_spin_waiting[cpu], 1u, __ATOMIC_RELEASE);
            waited = 1u;
        }
        while (__atomic_load_n(&lock->owner, __ATOMIC_RELAXED) != 0u)
            __asm__ volatile("pause" : : : "memory");
    }
    if (waited && cpu < SMP_MAX_CPUS)
        __atomic_store_n(&g_spin_waiting[cpu], 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&lock->depth, 1u, __ATOMIC_RELAXED);
    return flags;
}

static inline void spin_unlock_irqrestore(spinlock_t *lock, uint32_t flags)
{
    uint32_t me = delta_cpu_id() + 1u;

    if (__atomic_load_n(&lock->owner, __ATOMIC_RELAXED) != me) {
        spin_irq_restore(flags);
        return;
    }
    if (__atomic_load_n(&lock->depth, __ATOMIC_RELAXED) > 1u) {
        __atomic_sub_fetch(&lock->depth, 1u, __ATOMIC_RELAXED);
        spin_irq_restore(flags);
        return;
    }
    __atomic_store_n(&lock->depth, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&lock->owner, 0u, __ATOMIC_RELEASE);
    spin_irq_restore(flags);
}

static inline int spin_lock_owned(const spinlock_t *lock)
{
    return lock &&
           __atomic_load_n(&lock->owner, __ATOMIC_ACQUIRE) ==
               delta_cpu_id() + 1u &&
           __atomic_load_n(&lock->depth, __ATOMIC_ACQUIRE) != 0u;
}

#endif /* __STDC_HOSTED__ */

#endif /* KERNEL_SPINLOCK_H */
