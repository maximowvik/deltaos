/* kernel/ap.c — запуск AP (trampoline/INIT-SIPI), LAPIC и TLB shootdown. */

#include "ap.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "smp.h"
#include "lapic.h"
#include "percpu.h"
#include "gdt.h"
#include "tss.h"
#include "idt.h"
#include "syscall.h"
#include "vmem.h"
#include "physmem.h"
#include "sched.h"
#include "timer.h"
#include "spinlock.h"
#include "heap.h"
#include "printk.h"

#define AP_TRAMP_ADDR 0x8000ULL
#define AP_TRAMP_SIZE 0x1000u
#define AP_TRAMP_VARS 0x8E00ULL
#define AP_TRAMP_ENTRY (AP_TRAMP_VARS + 0x00ULL)
#define AP_TRAMP_CPU   (AP_TRAMP_VARS + 0x08ULL)
#define AP_TRAMP_STACK (AP_TRAMP_VARS + 0x10ULL)
#define AP_TRAMP_CR3   (AP_TRAMP_VARS + 0x18ULL)

extern const unsigned char _binary_ap_tramp_bin_start[];
extern const unsigned char _binary_ap_tramp_bin_end[];
extern char _bootstrap_stack_end;

static spinlock_t g_tlb_lock = SPINLOCK_INIT;
static volatile uint64_t g_tlb_virt;
static volatile uint16_t g_tlb_gen[SMP_MAX_CPUS];
static volatile uint16_t g_tlb_ack[SMP_MAX_CPUS];
static volatile uint8_t g_tlb_full[SMP_MAX_CPUS];
static volatile uint16_t g_tlb_seq;
static volatile uint32_t g_tlb_count;
static volatile uint32_t g_test_ipi_ack;
static volatile uint32_t g_tlb_ack_events;
static volatile uint8_t g_tlb_if0_mode;
static volatile uint8_t g_tlb_if0_entered;
static volatile uint8_t g_tlb_if0_release;
static volatile uint32_t g_tlb_full_flushes;
static uint64_t g_bsp_cr0;
static uint64_t g_bsp_cr4;
static uint64_t g_bsp_xcr0;
static uint8_t g_bsp_has_xcr0;

static void ap_idle_task(void *arg)
{
    (void)arg;
    sched_set_waiting(1);
    for (;;) {
        __asm__ volatile("sti; hlt");
    }
}

static void ap_delay_ms(uint32_t ms)
{
    uint32_t t0 = timer_get_ticks();
    while ((uint32_t)(timer_get_ticks() - t0) < ms) {
        __asm__ volatile("pause");
    }
}

/* C-точка входа AP (вызывается из ap_tramp.asm с rdi=cpu_index). */
void ap_main(uint64_t cpu_index)
{
    uint32_t cpu = (uint32_t)cpu_index;
    const smp_cpu_t *info = smp_cpu_at((int)cpu);
    uint32_t apic_id = info ? info->apic_id : 0u;
    uint64_t stack_top = *(volatile uint64_t *)(uintptr_t)AP_TRAMP_STACK;

    /* Сначала загружаем kernel GDT (сбрасывает GS.base), затем включаем
     * per-CPU GS и инициализируем TSS/IDT/syscall-состояние. */
    gdt_load();
    percpu_init_cpu(cpu, apic_id);
    (void)tss_init_cpu(cpu, stack_top);

    /* Отдельные IST-стеки для локального CPU (не делим с BSP). */
    for (unsigned ist = 1u; ist <= 3u; ist++) {
        uint64_t pages = alloc_pages(2u);
        if (pages)
            (void)tss_set_ist(cpu, ist, pages + 2u * 4096u);
    }
    idt_load();
    vmem_enable_cpu();
    /* AP после INIT не наследует CR0/CR4 BSP: без CR4.OSFXSR/OSXMMEXCPT
     * SSE-инструкции пользовательских ELF дают #UD, а без CR0.MP/NE/TS=0
     * ломается FPU-контекст. */
    {
        uint64_t cr4 = g_bsp_cr4;
        uint64_t cr0 = g_bsp_cr0;
        __asm__ volatile("mov %0, %%cr4" : : "r"(cr4) : "memory");
        __asm__ volatile("mov %0, %%cr0" : : "r"(cr0) : "memory");
        __asm__ volatile("fninit" : : : "memory");
        if (g_bsp_has_xcr0) {
            uint32_t lo = (uint32_t)g_bsp_xcr0;
            uint32_t hi = (uint32_t)(g_bsp_xcr0 >> 32);
            __asm__ volatile("xsetbv" : : "c"(0u), "a"(lo), "d"(hi) : "memory");
        }
    }
    syscall_init();
    lapic_init_ap();
    lapic_timer_start_ap();
    smp_mark_cpu_started((int)cpu);

    for (;;) {
        __asm__ volatile("sti; hlt");
    }
}

static void ap_write_var(uint64_t addr, uint64_t value)
{
    *(volatile uint64_t *)(uintptr_t)addr = value;
}

static int ap_copy_trampoline(void)
{
    const unsigned char *src = _binary_ap_tramp_bin_start;
    size_t size = (size_t)(_binary_ap_tramp_bin_end - src);
    volatile unsigned char *dst = (volatile unsigned char *)(uintptr_t)AP_TRAMP_ADDR;

    if (size == 0 || size > (AP_TRAMP_VARS - AP_TRAMP_ADDR)) {
        klog_print(KLOG_WARNING, "[smp] AP trampoline size invalid: %u\n",
                   (unsigned)size);
        return -1;
    }
    for (size_t i = 0; i < size; i++)
        dst[i] = src[i];
    for (uint64_t a = AP_TRAMP_VARS; a < AP_TRAMP_VARS + 0x40u; a += 8u)
        *(volatile uint64_t *)(uintptr_t)a = 0;
    __asm__ volatile("mfence" ::: "memory");
    return 0;
}

int smp_start_aps(void)
{
    int count = smp_cpu_count();
    int started = 0;

    if (count <= 1)
        return 0;
    /* Запоминаем CPU-состояние BSP для AP (FPU/SSE/AVX, WP, PCID). */
    __asm__ volatile("mov %%cr0, %0" : "=r"(g_bsp_cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(g_bsp_cr4));
    if (g_bsp_cr4 & (1ULL << 18)) { /* CR4.OSXSAVE */
        uint32_t lo, hi;
        __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0u));
        g_bsp_xcr0 = ((uint64_t)hi << 32) | lo;
        g_bsp_has_xcr0 = 1u;
    }
    if (ap_copy_trampoline() != 0)
        return 0;

    ap_write_var(AP_TRAMP_ENTRY, (uint64_t)(uintptr_t)&ap_main);
    ap_write_var(AP_TRAMP_CR3, vmem_kernel_pd_phys());

    for (int i = 1; i < count; i++) {
        const smp_cpu_t *c = smp_cpu_at(i);
        uint64_t stack_phys;
        uint64_t stack_top;
        int tid;

        if (!c || !c->enabled)
            continue;
        tid = sched_create_task_prio("ap-idle", ap_idle_task,
                                     (void *)(uintptr_t)i, SCHED_PRIO_MAX);
        if (tid < 0) {
            klog_print(KLOG_WARNING, "[smp] ap-idle task create failed cpu=%d\n", i);
            smp_mark_cpu_failed(i);
            continue;
        }
        if (sched_set_affinity(tid, 1u << i) == 0)
            sched_set_idle_task(tid);
        stack_phys = alloc_pages(4u);
        if (!stack_phys) {
            klog_print(KLOG_WARNING, "[smp] AP stack alloc failed cpu=%d\n", i);
            smp_mark_cpu_failed(i);
            continue;
        }
        stack_top = stack_phys + 4u * 4096u;
        ap_write_var(AP_TRAMP_CPU, (uint64_t)i);
        ap_write_var(AP_TRAMP_STACK, stack_top);
        __asm__ volatile("mfence" ::: "memory");

#ifdef DELTA_SMP_TEST_FAIL_AP_IDX
        if (i == DELTA_SMP_TEST_FAIL_AP_IDX) {
            /* Тестовая инъекция: AP получает INIT/SIPI не будет и уйдёт в timeout. */
        } else
#endif
        {
            lapic_send_init(c->apic_id);
            ap_delay_ms(10u);
            lapic_send_init_deassert(c->apic_id);
            ap_delay_ms(2u);
            lapic_send_sipi(c->apic_id, (uint8_t)(AP_TRAMP_ADDR >> 12));
            ap_delay_ms(2u);
            lapic_send_sipi(c->apic_id, (uint8_t)(AP_TRAMP_ADDR >> 12));
        }

        {
            uint32_t t0 = timer_get_ticks();
            while ((uint32_t)(timer_get_ticks() - t0) < 1000u) {
                if (smp_cpu_at(i) && smp_cpu_at(i)->hw_started)
                    break;
                __asm__ volatile("pause");
            }
        }
        if (smp_cpu_at(i) && smp_cpu_at(i)->hw_started) {
            started++;
            klog_print(KLOG_INFO, "[smp] AP%d online apic=%u\n",
                       i, c->apic_id);
        } else {
            klog_print(KLOG_WARNING, "[smp] AP%d startup timeout apic=%u\n",
                       i, c->apic_id);
            smp_mark_cpu_failed(i);
            /* Сбросить не стартовавший AP, чтобы он не стартовал позже
             * с перезаписанными параметрами трамплина. */
            lapic_send_init(c->apic_id);
            ap_delay_ms(10u);
            lapic_send_init_deassert(c->apic_id);
        }
    }
    return started;
}

void smp_tlb_shootdown_handler(void)
{
    uint32_t cpu = delta_cpu_id();
    uint64_t virt;

    if (cpu >= SMP_MAX_CPUS)
        return;
    virt = g_tlb_virt;
    if (g_tlb_full[cpu]) {
        /* Один или несколько shootdown не были подтверждены (целевой CPU
         * был с IF=0); сбрасываем весь TLB, чтобы не потерять инвалидации. */
        uint64_t cr3;
        __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
        __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
        g_tlb_full[cpu] = 0u;
        __atomic_add_fetch(&g_tlb_full_flushes, 1u, __ATOMIC_SEQ_CST);
    } else if (virt != 0) {
        __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    }
    __asm__ volatile("mfence" ::: "memory");
    g_tlb_ack[cpu] = g_tlb_gen[cpu];
    __atomic_add_fetch(&g_tlb_ack_events, 1u, __ATOMIC_SEQ_CST);
}

void smp_test_ipi_handler(void)
{
    g_test_ipi_ack++;
    if (g_tlb_if0_mode != 0u && delta_cpu_id() != 0u) {
        /* Остаёмся в interrupt gate с IF=0: LAPIC TLB IPI останется
         * pending до возврата, а BSP получит timeout и g_tlb_full. */
        __atomic_add_fetch(&g_tlb_if0_entered, 1u, __ATOMIC_SEQ_CST);
        while (__atomic_load_n(&g_tlb_if0_release, __ATOMIC_SEQ_CST) == 0u)
            __asm__ volatile("pause" ::: "memory");
        __atomic_sub_fetch(&g_tlb_if0_entered, 1u, __ATOMIC_SEQ_CST);
    }
}

static void smp_tlb_shootdown_impl(uint64_t virt, uint32_t spin_limit)
{
    uint32_t flags;
    uint32_t self;
    uint16_t seq;
    uint32_t targets = 0;
    int count;

    if (smp_hw_count() <= 1)
        return;
    flags = spin_lock_irqsave(&g_tlb_lock);
    self = delta_cpu_id();
    seq = ++g_tlb_seq;
    if (seq == 0u)
        seq = ++g_tlb_seq;
    g_tlb_virt = virt;
    count = smp_cpu_count();
    for (int i = 0; i < count && i < SMP_MAX_CPUS; i++) {
        const smp_cpu_t *c = smp_cpu_at(i);
        if ((uint32_t)i == self || !c || !c->hw_started)
            continue;
        g_tlb_gen[i] = seq;
        g_tlb_ack[i] = 0u;
        targets++;
    }
    __asm__ volatile("mfence" ::: "memory");
    if (targets) {
        lapic_send_ipi_all_others(LAPIC_TLB_VECTOR);
        /* Ограниченное ожидание: CPU в kernel с IF=0 не получит IPI,
         * поэтому не блокируем ядро навсегда. */
        bool timed_out = true;
        for (uint32_t spin = 0; spin < spin_limit; spin++) {
            bool pending = false;
            for (int i = 0; i < count && i < SMP_MAX_CPUS; i++) {
                if (g_tlb_gen[i] == seq && g_tlb_ack[i] != seq) {
                    /* CPU крутится в spin_lock_irqsave с IF=0: его IPI
                     * будет обработан после выхода из критической секции.
                     * Не ждём его здесь, чтобы не получить livelock. */
                    if (spin_cpu_waiting((uint32_t)i)) {
                        __atomic_store_n(&g_tlb_full[i], 1u,
                                         __ATOMIC_RELEASE);
                        continue;
                    }
                    pending = true;
                    break;
                }
            }
            if (!pending) {
                timed_out = false;
                break;
            }
            __asm__ volatile("pause");
        }
        if (timed_out) {
            /* CPU с длительным IF=0 обработает IPI позже; помечаем ему
             * полный сброс TLB, чтобы не потерять эту инвалидацию. */
            __asm__ volatile("mfence" ::: "memory");
            for (int i = 0; i < count && i < SMP_MAX_CPUS; i++) {
                if (g_tlb_gen[i] == seq && g_tlb_ack[i] != seq)
                    g_tlb_full[i] = 1u;
            }
            __asm__ volatile("mfence" ::: "memory");
        }
    }
    g_tlb_count++;
    spin_unlock_irqrestore(&g_tlb_lock, flags);
}

void smp_tlb_shootdown(uint64_t virt)
{
    smp_tlb_shootdown_impl(virt, 2000000u);
}

uint32_t smp_tlb_shootdown_count(void)
{
    return g_tlb_count;
}

/* Проверка pending-ветки TLB shootdown: AP входит в тестовый IPI-handler
 * с IF=0, BSP запускает shootdown (timeout -> g_tlb_full), затем отпускает
 * AP; отложенный TLB IPI должен сбросить TLB и подтвердить ack. */
static int smp_tlb_if0_selftest(void)
{
    uint32_t ap_count = (uint32_t)(smp_hw_count() - 1);
    uint32_t flushes_before;
    uint32_t ack_before;
    uint32_t spin;
    int ok = 0;

    if (ap_count == 0u)
        return 0;
    flushes_before = __atomic_load_n(&g_tlb_full_flushes, __ATOMIC_SEQ_CST);
    ack_before = __atomic_load_n(&g_tlb_ack_events, __ATOMIC_SEQ_CST);
    g_tlb_if0_release = 0u;
    g_tlb_if0_entered = 0u;
    g_tlb_if0_mode = 1u;
    __asm__ volatile("mfence" ::: "memory");
    lapic_send_ipi_all_others(LAPIC_TEST_VECTOR);
    for (spin = 0; spin < 2000000u; spin++) {
        if (__atomic_load_n(&g_tlb_if0_entered, __ATOMIC_SEQ_CST) >= ap_count)
            break;
        __asm__ volatile("pause");
    }
    if (spin < 2000000u) {
        smp_tlb_shootdown_impl(0x12346000ULL, 200000u);
        __atomic_store_n(&g_tlb_if0_release, 1u, __ATOMIC_SEQ_CST);
        for (spin = 0; spin < 2000000u; spin++) {
            if (__atomic_load_n(&g_tlb_if0_entered, __ATOMIC_SEQ_CST) == 0u &&
                __atomic_load_n(&g_tlb_full_flushes, __ATOMIC_SEQ_CST) >
                    flushes_before &&
                __atomic_load_n(&g_tlb_ack_events, __ATOMIC_SEQ_CST) >
                    ack_before) {
                ok = 1;
                break;
            }
            __asm__ volatile("pause");
        }
    }
    __atomic_store_n(&g_tlb_if0_release, 1u, __ATOMIC_SEQ_CST);
    g_tlb_if0_mode = 0u;
    if (ok) {
        klog_print(KLOG_INFO,
                   "[smp] TLB IF=0 test PASS (full_flush=%u)\n",
                   g_tlb_full_flushes);
        return 1;
    }
    klog_print(KLOG_WARNING, "[smp] TLB IF=0 test FAIL\n");
    return -1;
}

int smp_runtime_selftest(void)
{
    uint32_t ipi_before;
    uint32_t tlb_before;
    uint32_t timer_before;
    uint32_t i;

    if (smp_hw_count() <= 1)
        return 0;
    ipi_before = g_test_ipi_ack;
    tlb_before = __atomic_load_n(&g_tlb_ack_events, __ATOMIC_SEQ_CST);
    lapic_send_ipi_all_others(LAPIC_TEST_VECTOR);
    for (i = 0; i < 2000000u && g_test_ipi_ack == ipi_before; i++)
        __asm__ volatile("pause");
    smp_tlb_shootdown(0x12345000ULL);
    if (g_test_ipi_ack <= ipi_before ||
        __atomic_load_n(&g_tlb_ack_events, __ATOMIC_SEQ_CST) <= tlb_before)
        return -1;
    if (smp_tlb_if0_selftest() <= 0)
        return -1;

    /* LAPIC timer AP: >=2 IRQ на каждый online AP. Это проверяет также
     * повторный EOI: без EOI второй IRQ не придёт. Само ожидание
     * опирается на BSP-таймер, т.е. проверяет и его EOI. */
    timer_before = lapic_timer_irq_count();
    ap_delay_ms(32u);
    return (lapic_timer_irq_count() - timer_before >=
            (uint32_t)(smp_hw_count() - 1) * 2u) ? 1 : -1;
}

/* Стресс-тест миграции: две kernel-задачи стартуют на CPU0, затем
 * affinity переключается CPU0 -> CPU1 -> CPU0; проверяем, что каждая
 * задача реально исполнялась на обоих CPU (migrate_pending/balance). */
typedef struct smp_mig_worker {
    int tid;
    volatile uint32_t last_cpu;
    volatile uint16_t heap_ops;
    volatile uint8_t done;
} smp_mig_worker_t;

static smp_mig_worker_t g_mig_workers[2];
static volatile uint32_t g_mig_release;

static void smp_mig_worker_fn(void *arg)
{
    smp_mig_worker_t *w = (smp_mig_worker_t *)arg;

    for (;;) {
        uint32_t cpu = delta_cpu_id();
        void *p;

        __atomic_store_n(&w->last_cpu, cpu, __ATOMIC_SEQ_CST);
        p = kmalloc(64u);
        if (!p) {
            w->heap_ops = 0u;
            break;
        }
        kfree(p);
        w->heap_ops++;
        if (__atomic_load_n(&g_mig_release, __ATOMIC_SEQ_CST) != 0u)
            break;
        for (volatile uint32_t i = 0; i < 100u; i++)
            __asm__ volatile("pause" ::: "memory");
        sched_yield();
    }
    __atomic_store_n(&w->done, 1u, __ATOMIC_SEQ_CST);
}

static int smp_mig_wait_cpu(int idx, uint32_t cpu, uint32_t timeout_ticks)
{
    uint32_t t0 = timer_get_ticks();

    while ((uint32_t)(timer_get_ticks() - t0) < timeout_ticks) {
        if (__atomic_load_n(&g_mig_workers[idx].last_cpu,
                            __ATOMIC_SEQ_CST) == cpu)
            return 0;
        sched_yield();
    }
    return __atomic_load_n(&g_mig_workers[idx].last_cpu, __ATOMIC_SEQ_CST) ==
                   cpu ? 0 : -1;
}

static int smp_mig_wait_done(int idx, uint32_t timeout_ticks)
{
    uint32_t t0 = timer_get_ticks();

    while ((uint32_t)(timer_get_ticks() - t0) < timeout_ticks) {
        if (__atomic_load_n(&g_mig_workers[idx].done, __ATOMIC_SEQ_CST) != 0u)
            return 0;
        sched_yield();
    }
    return __atomic_load_n(&g_mig_workers[idx].done, __ATOMIC_SEQ_CST) != 0u
               ? 0 : -1;
}

int smp_sched_migration_selftest(void)
{
    uint32_t moves = 0u;
    int native_prio;
    int boot_id;
    int failed = 0;

    if (smp_hw_count() <= 1)
        return 0;
    boot_id = sched_current_id();
    native_prio = sched_get_priority(boot_id);
    if (boot_id > 0)
        (void)sched_set_priority(boot_id, SCHED_PRIO_DEFAULT - 10);
    g_mig_release = 0u;
    for (int i = 0; i < 2; i++) {
        int tid;
        g_mig_workers[i].tid = -1;
        g_mig_workers[i].last_cpu = 0xFFFFFFFFu;
        g_mig_workers[i].done = 0u;
        g_mig_workers[i].heap_ops = 0u;
        tid = sched_create_task_prio("smp-mig", smp_mig_worker_fn,
                                     &g_mig_workers[i], SCHED_PRIO_MAX);
        if (tid < 0 || sched_set_affinity(tid, 1u) != 0) {
            failed = 1;
            break;
        }
        g_mig_workers[i].tid = tid;
    }
    if (!failed) {
        for (int i = 0; i < 2; i++) {
            if (smp_mig_wait_cpu(i, 0u, 1000u) != 0) {
                failed = 1;
                break;
            }
            if (sched_set_affinity(g_mig_workers[i].tid, 2u) != 0 ||
                smp_mig_wait_cpu(i, 1u, 1500u) != 0) {
                failed = 1;
                break;
            }
            if (sched_set_affinity(g_mig_workers[i].tid, 1u) != 0 ||
                smp_mig_wait_cpu(i, 0u, 1500u) != 0) {
                failed = 1;
                break;
            }
            moves += 2u;
        }
    }
    __atomic_store_n(&g_mig_release, 1u, __ATOMIC_SEQ_CST);
    if (!failed) {
        for (int i = 0; i < 2; i++) {
            if (smp_mig_wait_done(i, 1500u) != 0) {
                failed = 1;
                break;
            }
        }
    }
    if (g_mig_workers[0].heap_ops == 0u ||
        g_mig_workers[1].heap_ops == 0u)
        failed = 1;
    if (native_prio >= 0 && boot_id > 0)
        (void)sched_set_priority(boot_id, native_prio);
    if (failed) {
        klog_print(KLOG_WARNING,
                   "[smp] sched migration test FAIL (moves=%u)\n", moves);
        return -1;
    }
    klog_print(KLOG_INFO,
               "[smp] sched migration test PASS "
               "(workers=2 moves=%u heap_ops=%u)\n",
               moves, (unsigned)g_mig_workers[0].heap_ops +
                     (unsigned)g_mig_workers[1].heap_ops);
    return 1;
}

/* Стресс-тест live-миграции RUNNING-задач: worker непрерывно крутится на
 * CPU1, BSP меняет affinity на CPU0 -> scheduler IPI (0xFA) должен
 * немедленно переселить RUNNING-задачу; затем READY-миграция обратно на
 * CPU1 пробуждает AP через IPI. Повторяется два цикла. */
typedef struct smp_live_worker {
    int tid;
    volatile uint32_t last_cpu;
    volatile uint32_t loops;
    volatile uint8_t done;
    volatile uint8_t stop;
} smp_live_worker_t;

static smp_live_worker_t g_live_worker;

static void smp_live_worker_fn(void *arg)
{
    smp_live_worker_t *w = (smp_live_worker_t *)arg;

    for (;;) {
        __atomic_store_n(&w->last_cpu, delta_cpu_id(), __ATOMIC_SEQ_CST);
        __atomic_add_fetch(&w->loops, 1u, __ATOMIC_RELAXED);
        if (__atomic_load_n(&w->stop, __ATOMIC_SEQ_CST))
            break;
        for (volatile uint32_t i = 0; i < 64u; i++)
            __asm__ volatile("pause" ::: "memory");
    }
    __atomic_store_n(&w->done, 1u, __ATOMIC_SEQ_CST);
}

static int smp_live_wait(uint32_t cpu, int need_current, uint32_t timeout_ticks)
{
    uint32_t t0 = timer_get_ticks();

    while ((uint32_t)(timer_get_ticks() - t0) < timeout_ticks) {
        if (__atomic_load_n(&g_live_worker.last_cpu, __ATOMIC_SEQ_CST) ==
            cpu &&
            (!need_current ||
             sched_cpu_current_id((int)cpu) == g_live_worker.tid))
            return 0;
        sched_yield();
    }
    return -1;
}

int smp_sched_live_selftest(void)
{
    const smp_cpu_t *c1;
    int boot_id;
    int native_prio;
    int tid;
    int moves = 0;
    int failed = 0;
    uint32_t live_before;
    uint32_t live_delta;

    if (smp_hw_count() <= 1)
        return 0;
    c1 = smp_cpu_at(1);
    if (!c1 || !c1->hw_started || !c1->online)
        return 0;
    boot_id = sched_current_id();
    native_prio = sched_get_priority(boot_id);
    if (boot_id > 0)
        (void)sched_set_priority(boot_id, SCHED_PRIO_MIN);
    g_live_worker.tid = -1;
    g_live_worker.last_cpu = 0xFFFFFFFFu;
    g_live_worker.loops = 0u;
    g_live_worker.done = 0u;
    g_live_worker.stop = 0u;
    tid = sched_create_task_prio("smp-live", smp_live_worker_fn,
                                 &g_live_worker, SCHED_PRIO_MIN);
    g_live_worker.tid = tid;
    if (tid < 0 || sched_set_affinity(tid, 0x2u) != 0)
        failed = 1;
    live_before = sched_live_migration_count();
    for (int iter = 0; !failed && iter < 2; iter++) {
        (void)sched_set_priority(tid, SCHED_PRIO_MIN);
        if (sched_set_affinity(tid, 0x2u) != 0 ||
            smp_live_wait(1u, 1, 600u) != 0) {
            failed = 1;
            break;
        }
        if (sched_cpu_current_id(1) != tid) {
            failed = 1;
            break;
        }
        if (sched_set_affinity(tid, 0x1u) != 0 ||
            smp_live_wait(0u, 0, 600u) != 0) {
            failed = 1;
            break;
        }
        moves++;
    }
    live_delta = sched_live_migration_count() - live_before;
    __atomic_store_n(&g_live_worker.stop, 1u, __ATOMIC_SEQ_CST);
    {
        uint32_t t0 = timer_get_ticks();
        while (__atomic_load_n(&g_live_worker.done, __ATOMIC_SEQ_CST) == 0u &&
               (uint32_t)(timer_get_ticks() - t0) < 600u)
            sched_yield();
    }
    if (g_live_worker.done == 0u || g_live_worker.loops == 0u ||
        live_delta == 0u)
        failed = 1;
    if (native_prio >= 0 && boot_id > 0)
        (void)sched_set_priority(boot_id, native_prio);
    if (failed) {
        klog_print(KLOG_WARNING,
                   "[smp] sched live migration test FAIL "
                   "(moves=%d live=%u)\n", moves, live_delta);
        return -1;
    }
    klog_print(KLOG_INFO,
               "[smp] sched live migration test PASS "
               "(moves=%d live=%u ipi=%u)\n",
               moves, live_delta, sched_ipi_notify_count());
    return 1;
}
