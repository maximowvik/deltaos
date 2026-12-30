/* kernel/sched.c — вытесняющий MLFQ + SMP-планировщик (TODO 1.4.1–1.4.3).
 *
 * Каждый логический CPU имеет 140 FIFO-очередей READY по приоритетам
 * 0..139 (меньшее число — выше приоритет), собственную текущую задачу,
 * ready_count и статистику. Выбор следующей задачи — из непустой очереди
 * с минимальным приоритетом на этом CPU.
 *
 * Динамическая корректировка: задача, исчерпавшая квант при наличии
 * другой READY-задачи на своём CPU, понижается на SCHED_DEMOTE_STEP.
 * Aging: READY-задача, ожидающая SCHED_AGING_TICKS тиков CPU, повышается
 * на SCHED_AGING_STEP.
 *
 * SMP-часть: affinity_mask задачи ограничивает допустимые CPU; READY-задача
 * при смене маски мигрирует в очередь подходящего CPU, RUNNING-задача
 * помечается migrate_pending. sched_balance() переносит READY-задачи с
 * перегруженного CPU на недогруженный (разница load > 1), учитывая маску.
 *
 * Контекстное переключение на BSP по-прежнему идёт через сохранённый кадр
 * pushal в idt_common_stub. Для логических CPU 1..N sched_tick_cpu()/
 * sched_yield_cpu() обновляют состояние планировщика без изменения
 * sched_switch_esp (аппаратный запуск AP и LAPIC-таймер пока не
 * реализованы — см. Documents/os/1.4.3-smp.md).
 */

#include "sched.h"
#include "spinlock.h"
#include "timer.h"

#ifndef SCHED_HOST_TEST
#include "heap.h"
#include "exceptions.h"
#include "vmem.h"
#include "kstack.h"
#include "tss.h"
#include "runtime_stack.h"
#include "ipc.h"
#include "process.h"
#include "thread.h"
#include "drm_fence.h"
#include "percpu.h"
#include "lapic.h"
#include "smp.h"
extern char _bootstrap_stack_end;
#endif

#ifdef SCHED_HOST_TEST
/* Host test supplies stack storage and records scheduler IPI delivery. */
extern void *sched_test_alloc_stack(uint32_t size);
extern void sched_test_send_ipi(int cpu);
#endif

typedef struct {
    int8_t head;   /* -1 или слот задачи 0..63 */
    int8_t tail;
    uint8_t count; /* 0..SCHED_MAX_TASKS */
} sched_queue_t;

typedef struct {
    int current;                        /* slot or -1 when idle */
    sched_queue_t queues[SCHED_PRIO_COUNT];
    int ready_count;
    uint32_t ticks;
    uint32_t switches;
    uint32_t preempts;
    uint32_t total_ticks;               /* все тики таймера, включая простой */
    uint32_t idle_ticks;                /* простой: нет задачи или фоновая петля ядра */
} sched_cpu_t;

static sched_task_t *g_tasks;
/* Initial iret frames of user tasks live in supervisor-only kernel memory:
 * if they stayed in user-writable stacks, another thread of the same process
 * could rewrite CS/RIP before iretq and enter ring0. */
static uint64_t (*g_initial_frames)[23];
#ifdef SCHED_HOST_TEST
static sched_task_t g_tasks_storage[SCHED_MAX_TASKS];
static uint64_t g_initial_frames_storage[SCHED_MAX_TASKS][23];
#endif
static sched_cpu_t g_cpus[SCHED_MAX_CPUS];
static int g_queue_next[SCHED_MAX_TASKS];
static uint8_t g_in_queue[SCHED_MAX_TASKS];
static int g_cpu_count = 1;
static int g_initialized;
static uint32_t g_default_affinity = 1u;
static uint32_t g_ticks;
static uint32_t g_switches;
static uint32_t g_preempts;
static uint32_t g_demotions;
static uint32_t g_promotions;
static uint32_t g_aging;
static uint32_t g_balance_moves;
static uint32_t g_load1_q; /* Q16.16: среднее число готовых задач */
static uint32_t g_load5_q;
static uint32_t g_load15_q;
static uint32_t g_load_acc_active;
static uint32_t g_load_samples;
static uint64_t *g_irq_frames[SCHED_MAX_CPUS];
/* SMP-001: сериализует очереди/состояния задач всех CPU. Порядок
 * захвата: sched -> vm/heap/physmem; обратного порядка нет. */
static spinlock_t g_sched_lock = SPINLOCK_INIT;
static int g_idle_slots[SCHED_MAX_CPUS];
static uint32_t g_live_migrations;
static uint32_t g_ipi_notifies;

volatile uint64_t sched_switch_cr3;
volatile void *sched_switch_space;

static int sched_cpu_valid(int cpu)
{
    return cpu >= 0 && cpu < g_cpu_count && cpu < SCHED_MAX_CPUS;
}

static uint32_t sched_valid_mask(void)
{
    if (g_cpu_count >= 32)
        return 0xFFFFFFFFu;
    return (1u << g_cpu_count) - 1u;
}

static uint32_t irq_save(void)
{
    return spin_lock_irqsave(&g_sched_lock);
}

static void irq_restore(uint32_t flags)
{
    spin_unlock_irqrestore(&g_sched_lock, flags);
}

/* Отметить CPU, которому нужен scheduler IPI: после освобождения
 * g_sched_lock ему уйдёт LAPIC_RESCHED_VECTOR (или хук host-теста). */
static void sched_want_cpu_locked(uint32_t *notify, int cpu)
{
    if (!notify || !sched_cpu_valid(cpu))
        return;
    *notify |= 1u << cpu;
}

/* Отправить scheduler IPI (вне g_sched_lock): на стартовавшие CPU —
 * LAPIC_RESCHED_VECTOR, в host-тесте — хук sched_test_send_ipi(). */
static void sched_notify_mask(uint32_t mask)
{
    mask &= sched_valid_mask();
    if (!mask)
        return;
    for (int cpu = 0; cpu < g_cpu_count; cpu++) {
        if (!(mask & (1u << cpu)))
            continue;
#ifdef SCHED_HOST_TEST
        sched_test_send_ipi(cpu);
#else
        {
            const smp_cpu_t *c = smp_cpu_at(cpu);
            if (!c || !c->hw_started)
                continue;
            lapic_send_ipi(c->apic_id, LAPIC_RESCHED_VECTOR);
        }
#endif
        g_ipi_notifies++;
    }
}

static void *sched_alloc_stack(uint32_t size)
{
#ifdef SCHED_HOST_TEST
    return sched_test_alloc_stack(size);
#else
    return kzalloc(size);
#endif
}

#ifdef SCHED_HOST_TEST
static void sched_set_stack_check(int kernel_stack)
{
    (void)kernel_stack;
}
#endif

#ifndef SCHED_HOST_TEST
static uintptr_t sched_stack_top(const sched_task_t *t)
{
    if (!t || t->stack_base == 0 || t->stack_size == 0)
        return 0;
    return (t->stack_base + t->stack_size) & ~(uintptr_t)0xFu;
}

static void sched_apply_task_stack(int cpu, int idx)
{
    sched_task_t *t;
    uintptr_t top;

    if (idx < 0 || idx >= SCHED_MAX_TASKS)
        return;
    t = &g_tasks[idx];
    top = sched_stack_top(t);
    if (top && cpu >= 0 && (unsigned)cpu < TSS_MAX_CPUS)
        (void)tss_set_rsp0((unsigned)cpu, (uint64_t)top);
    /* С этапа 3a пользовательские задачи работают в ring3, а все
     * прерывания/syscall приходят на их kernel-стек (TSS.RSP0), поэтому
     * границы стека задаём для любой задачи с выделенным kernel-стеком. */
    if (t->stack_base && top) {
        uint64_t low = (uint64_t)t->stack_base;
        uint64_t guard = (uint64_t)t->stack_guard;
        exc_set_task_stack_bounds(low, (uint64_t)top, guard,
                                  guard ? guard + 4096u : 0u);
        exc_set_stack_check_enabled(1);
    } else {
        exc_set_stack_check_enabled(0);
    }
}
#endif

static int sched_prepare_task_stack(int slot)
{
    sched_task_t *t = &g_tasks[slot];

#ifndef SCHED_HOST_TEST
    {
        void *base = kstack_stack_base((unsigned)(slot - 1));
        uint64_t guard = kstack_slot_guard((unsigned)(slot - 1));
        if (base && guard) {
            t->stack_base = (uintptr_t)base;
            t->stack_size = KSTACK_STACK_SIZE;
            t->stack_guard = (uintptr_t)guard;
            return 0;
        }
    }
    if (t->stack_base == 0) {
        t->stack_base = (uintptr_t)sched_alloc_stack(SCHED_STACK_SIZE);
        t->stack_size = SCHED_STACK_SIZE;
        t->stack_guard = 0;
    }
    return t->stack_base != 0 ? 0 : -1;
#else
    if (t->stack_base == 0) {
        t->stack_base = (uintptr_t)sched_alloc_stack(SCHED_STACK_SIZE);
        t->stack_size = SCHED_STACK_SIZE;
        t->stack_guard = 0;
    }
    return t->stack_base != 0 ? 0 : -1;
#endif
}

static void sched_zero_mem(void *ptr, uint32_t size)
{
    uint8_t *p = (uint8_t *)ptr;
    for (uint32_t i = 0; i < size; i++)
        p[i] = 0;
}

static int sched_clamp_priority(int priority)
{
    if (priority < SCHED_PRIO_MIN)
        return SCHED_PRIO_MIN;
    if (priority > SCHED_PRIO_MAX)
        return SCHED_PRIO_MAX;
    return priority;
}

static int sched_cpu_load_locked(int cpu)
{
    sched_cpu_t *c;

    if (!sched_cpu_valid(cpu))
        return 0;
    c = &g_cpus[cpu];
    return c->ready_count + (c->current >= 0 ? 1 : 0);
}

static int sched_choose_cpu_locked(uint32_t mask)
{
    int best = -1;
    int best_load = 0x7FFFFFFF;

    mask &= sched_valid_mask();
    for (int cpu = 0; cpu < g_cpu_count; cpu++) {
        int load;
        if (!(mask & (1u << cpu)))
            continue;
        load = sched_cpu_load_locked(cpu);
        if (best < 0 || load < best_load) {
            best = cpu;
            best_load = load;
        }
    }
    return best;
}

static void sched_queue_init(void)
{
    for (int cpu = 0; cpu < SCHED_MAX_CPUS; cpu++) {
        g_cpus[cpu].current = -1;
        g_cpus[cpu].ready_count = 0;
        g_cpus[cpu].ticks = 0;
        g_cpus[cpu].switches = 0;
        g_cpus[cpu].preempts = 0;
        g_cpus[cpu].total_ticks = 0;
        g_cpus[cpu].idle_ticks = 0;
        for (int p = 0; p < SCHED_PRIO_COUNT; p++) {
            g_cpus[cpu].queues[p].head = -1;
            g_cpus[cpu].queues[p].tail = -1;
            g_cpus[cpu].queues[p].count = 0;
        }
    }
    for (int i = 0; i < SCHED_MAX_TASKS; i++) {
        g_queue_next[i] = -1;
        g_in_queue[i] = 0;
    }
}

static void sched_ready_remove(int slot)
{
    sched_queue_t *q;
    sched_task_t *t;
    int cpu;
    int p;
    int prev = -1;
    int cur;

    if (slot < 0 || slot >= SCHED_MAX_TASKS || !g_in_queue[slot])
        return;
    t = &g_tasks[slot];
    cpu = t->cpu;
    if (!sched_cpu_valid(cpu)) {
        g_in_queue[slot] = 0;
        g_queue_next[slot] = -1;
        return;
    }
    p = sched_clamp_priority(t->priority);
    q = &g_cpus[cpu].queues[p];
    cur = q->head;
    while (cur >= 0 && cur != slot) {
        prev = cur;
        cur = g_queue_next[cur];
    }
    if (cur < 0) {
        g_in_queue[slot] = 0;
        g_queue_next[slot] = -1;
        return;
    }
    if (prev < 0)
        q->head = g_queue_next[cur];
    else
        g_queue_next[prev] = g_queue_next[cur];
    if (q->tail == slot)
        q->tail = prev;
    if (q->count > 0)
        q->count--;
    g_queue_next[slot] = -1;
    g_in_queue[slot] = 0;
    if (g_cpus[cpu].ready_count > 0)
        g_cpus[cpu].ready_count--;
}

static void sched_ready_push(int slot)
{
    sched_queue_t *q;
    sched_task_t *t;
    int cpu;
    int p;

    if (slot < 0 || slot >= SCHED_MAX_TASKS || g_in_queue[slot])
        return;
    t = &g_tasks[slot];
    cpu = t->cpu;
    if (!sched_cpu_valid(cpu))
        return;
    p = sched_clamp_priority(t->priority);
    q = &g_cpus[cpu].queues[p];
    g_queue_next[slot] = -1;
    if (q->tail < 0)
        q->head = slot;
    else
        g_queue_next[q->tail] = slot;
    q->tail = slot;
    q->count++;
    g_in_queue[slot] = 1;
    g_cpus[cpu].ready_count++;
}

static int sched_ready_pop_highest(int cpu)
{
    sched_cpu_t *c;

    if (!sched_cpu_valid(cpu))
        return -1;
    c = &g_cpus[cpu];
    for (int p = SCHED_PRIO_MIN; p <= SCHED_PRIO_MAX; p++) {
        sched_queue_t *q = &c->queues[p];
        int slot;
        if (q->head < 0)
            continue;
        slot = q->head;
        q->head = g_queue_next[slot];
        if (q->head < 0)
            q->tail = -1;
        if (q->count > 0)
            q->count--;
        g_queue_next[slot] = -1;
        g_in_queue[slot] = 0;
        if (c->ready_count > 0)
            c->ready_count--;
        return slot;
    }
    return -1;
}

/* Put a task that just became READY into the appropriate CPU queue,
 * honoring affinity/migrate_pending. */
static int sched_place_ready(int slot)
{
    sched_task_t *t = &g_tasks[slot];
    uint32_t mask = t->affinity_mask & sched_valid_mask();
    int target = t->cpu;

    if (!mask)
        mask = 1u;
    if (!sched_cpu_valid(target) || !(mask & (1u << target)) ||
        t->migrate_pending) {
        int chosen = sched_choose_cpu_locked(mask);
        if (chosen >= 0)
            target = chosen;
        t->migrate_pending = 0;
    }
    if (target != t->cpu) {
        if (g_in_queue[slot])
            sched_ready_remove(slot);
        t->cpu = target;
    }
    t->wait_ticks = 0;
    sched_ready_push(slot);
    return t->cpu;
}

static void sched_reset_task(sched_task_t *t)
{
    t->id = 0;
    t->name = 0;
    t->state = SCHED_STATE_FREE;
    t->esp = 0;
    t->stack_base = 0;
    t->stack_size = 0;
    t->stack_guard = 0;
    t->quantum_left = 0;
    t->base_priority = SCHED_PRIO_DEFAULT;
    t->priority = SCHED_PRIO_DEFAULT;
    t->wait_ticks = 0;
    t->promotions = 0;
    t->demotions = 0;
    t->switches = 0;
    t->ticks = 0;
    t->wait_idle = 0;
    t->wait_kind = 0;
    t->wait_pid = 0;
    t->wait_type = 0;
    t->wait_deadline = 0;
    t->cpu = 0;
    t->affinity_mask = 1u;
    t->migrate_pending = 0;
    t->entry = 0;
    t->arg = 0;
    t->vm_space = 0;
    t->page_dir = 0;
}

/* Build the initial iret/pushal frame expected by idt_common_stub.
 * Layout at saved ESP:
 *   [0..7]  EDI,ESI,EBP,ESP,EBX,EDX,ECX,EAX (pushal)
 *   [8]     vector (dummy)   [9] errcode (dummy)
 *   [10]    eip              [11] cs (0x08)   [12] eflags (IF=1)
 * The trampoline reads the entry from EBX and the argument from ESI.
 */
static void sched_build_initial_frame(sched_task_t *t)
{
    uintptr_t top = (t->stack_base + t->stack_size) & ~(uintptr_t)0xFu;
    uint64_t *frame = (uint64_t *)(top - 23u * 8u);

    for (unsigned i = 0; i < 23; i++)
        frame[i] = 0;
    frame[12] = (uint64_t)(uintptr_t)t->entry;               /* R12 */
    frame[13] = (uint64_t)(uintptr_t)t->arg;                 /* R13 */
    frame[18] = (uint64_t)(uintptr_t)sched_task_trampoline;  /* RIP */
    frame[19] = 0x08u;                                       /* CS */
    frame[20] = 0x202u;                                      /* RFLAGS: IF=1 */
    frame[21] = top;                                         /* RSP */
    frame[22] = 0x10u;                                       /* SS */
    t->esp = (uintptr_t)frame;
}

static void sched_demote_task(sched_task_t *t)
{
    int old = t->priority;
    int next = old + SCHED_DEMOTE_STEP;

    if (next > SCHED_PRIO_MAX)
        next = SCHED_PRIO_MAX;
    if (next != old) {
        t->priority = next;
        t->demotions++;
        g_demotions++;
    }
}

static void sched_age_ready_tasks(int cpu)
{
    if (!sched_cpu_valid(cpu))
        return;
    for (int slot = 0; slot < SCHED_MAX_TASKS; slot++) {
        sched_task_t *t = &g_tasks[slot];
        int old;
        int promoted;

        if (t->state != SCHED_STATE_READY || t->cpu != cpu)
            continue;
        t->wait_ticks++;
        if (t->wait_ticks < SCHED_AGING_TICKS)
            continue;
        t->wait_ticks = 0;
        if (t->priority <= SCHED_PRIO_MIN)
            continue;

        sched_ready_remove(slot);
        old = t->priority;
        promoted = old - SCHED_AGING_STEP;
        if (promoted < SCHED_PRIO_MIN)
            promoted = SCHED_PRIO_MIN;
        t->priority = promoted;
        t->promotions++;
        g_promotions++;
        g_aging++;
        sched_ready_push(slot);
    }
}

static uint64_t sched_task_page_dir(const sched_task_t *t)
{
#ifdef SCHED_HOST_TEST
    return t->page_dir;
#else
    if (t->page_dir)
        return t->page_dir;
    return vmem_kernel_pd_phys();
#endif
}

static void *sched_task_vm_space(const sched_task_t *t)
{
#ifdef SCHED_HOST_TEST
    return t->vm_space;
#else
    if (t->vm_space)
        return t->vm_space;
    return vmem_kernel_space();
#endif
}

static void sched_request_switch(const sched_task_t *next)
{
    sched_switch_esp = next->esp;
#ifndef SCHED_HOST_TEST
    {
        vm_space_t *space = (vm_space_t *)sched_task_vm_space(next);
        if (space) {
            sched_switch_cr3 = vmem_cr3_for_space(space);
            sched_switch_space = space;
        } else {
            sched_switch_cr3 = sched_task_page_dir(next);
            sched_switch_space = 0;
        }
    }
#else
    sched_switch_cr3 = sched_task_page_dir(next);
    sched_switch_space = sched_task_vm_space(next);
#endif
#ifndef SCHED_HOST_TEST
    {
        cpu_local_t *pc = percpu_this();
        pc->switch_esp = (uint64_t)sched_switch_esp;
        pc->switch_cr3 = sched_switch_cr3;
        pc->switch_space = (void *)sched_switch_space;
    }
#endif
}

/* L1.5: длительность кванта зависит от эффективного приоритета задачи. */
static uint32_t sched_quantum_for(const sched_task_t *t)
{
    if (!t)
        return SCHED_QUANTUM_TICKS;
    if (t->priority == SCHED_QUANTUM_HIGH_PRIO)
        return SCHED_QUANTUM_HIGH_TICKS;
    if (t->priority == SCHED_QUANTUM_MID_PRIO)
        return SCHED_QUANTUM_MID_TICKS;
    if (t->priority >= SCHED_QUANTUM_LOW_PRIO)
        return SCHED_QUANTUM_LOW_TICKS;
    return SCHED_QUANTUM_TICKS;
}

static void sched_commit_switch(int cpu, int next_idx, int preempt, int hard)
{
    sched_task_t *next = &g_tasks[next_idx];

    next->state = SCHED_STATE_RUNNING;
    next->quantum_left = sched_quantum_for(next);
    next->wait_ticks = 0;
    next->switches++;
    g_cpus[cpu].current = next_idx;
    g_cpus[cpu].switches++;
    if (preempt)
        g_cpus[cpu].preempts++;
    g_switches++;
    if (preempt)
        g_preempts++;
#ifndef SCHED_HOST_TEST
    sched_apply_task_stack(cpu, next_idx);
#else
    if (cpu == 0)
        sched_set_stack_check(next_idx == 0);
#endif
    if (hard)
        sched_request_switch(next);
}

static int sched_switch_to_idle_locked(int cpu, int prev_idx, int hard)
{
    int idle;
    sched_task_t *t;

    if (!sched_cpu_valid(cpu))
        return 0;
    idle = g_idle_slots[cpu];
    if (idle < 0 || idle >= SCHED_MAX_TASKS || idle == prev_idx)
        return 0;
    t = &g_tasks[idle];
    if (t->state == SCHED_STATE_FREE ||
        t->state == SCHED_STATE_TERMINATED)
        return 0;
    sched_commit_switch(cpu, idle, 0, hard);
    return t->id;
}

static int sched_idle_start(int cpu, int hard)
{
    int next;
    sched_task_t *t;

    if (!sched_cpu_valid(cpu) || g_cpus[cpu].ready_count == 0)
        return 0;
    next = sched_ready_pop_highest(cpu);
    if (next < 0)
        return 0;
    t = &g_tasks[next];
    t->state = SCHED_STATE_RUNNING;
    t->quantum_left = sched_quantum_for(t);
    t->wait_ticks = 0;
    t->switches++;
    g_cpus[cpu].current = next;
    g_cpus[cpu].switches++;
    g_switches++;
#ifndef SCHED_HOST_TEST
    sched_apply_task_stack(cpu, next);
#else
    if (cpu == 0)
        sched_set_stack_check(next == 0);
#endif
    if (hard)
        sched_request_switch(t);
    return t->id;
}

void sched_configure_cpus(int cpu_count)
{
    if (cpu_count < 1)
        cpu_count = 1;
    if (cpu_count > SCHED_MAX_CPUS)
        cpu_count = SCHED_MAX_CPUS;
    g_cpu_count = cpu_count;
}

int sched_cpu_count(void)
{
    return g_cpu_count;
}

int sched_current_cpu(void)
{
#ifndef SCHED_HOST_TEST
    uint32_t cpu = delta_cpu_id();
    if (cpu < (uint32_t)g_cpu_count)
        return (int)cpu;
#endif
    return 0;
}

void sched_set_default_affinity(uint32_t mask)
{
    mask &= sched_valid_mask();
    if (!mask)
        mask = 1u;
    g_default_affinity = mask;
}

void sched_set_idle_task(int task_id)
{
    uint32_t flags;
    int slot;
    int cpu;

    if (!g_initialized || task_id < 1 || task_id > SCHED_MAX_TASKS)
        return;
    slot = task_id - 1;
    flags = irq_save();
    cpu = g_tasks[slot].cpu;
    if (sched_cpu_valid(cpu))
        g_idle_slots[cpu] = slot;
    irq_restore(flags);
}

uint32_t sched_default_affinity(void)
{
    return g_default_affinity;
}

void sched_init(void)
{
#ifdef SCHED_HOST_TEST
    g_tasks = g_tasks_storage;
    g_initial_frames = g_initial_frames_storage;
#else
    if (!g_tasks)
        g_tasks = (sched_task_t *)kzalloc(
            (uint32_t)(sizeof(sched_task_t) * SCHED_MAX_TASKS));
    if (!g_initial_frames)
        g_initial_frames = (uint64_t (*)[23])kzalloc(
            (uint32_t)(sizeof(*g_initial_frames) * SCHED_MAX_TASKS));
    if (!g_tasks || !g_initial_frames) {
        g_initialized = 0;
        return;
    }
#endif
    for (int i = 0; i < SCHED_MAX_TASKS; i++)
        sched_reset_task(&g_tasks[i]);
    sched_queue_init();
    if (g_cpu_count < 1)
        g_cpu_count = 1;
    if (g_cpu_count > SCHED_MAX_CPUS)
        g_cpu_count = SCHED_MAX_CPUS;

    g_tasks[0].id = 1;
    g_tasks[0].name = "kernel";
    g_tasks[0].state = SCHED_STATE_RUNNING;
    g_tasks[0].base_priority = SCHED_PRIO_DEFAULT;
    g_tasks[0].priority = SCHED_PRIO_DEFAULT;
    g_tasks[0].quantum_left = sched_quantum_for(&g_tasks[0]);
    g_tasks[0].cpu = 0;
    g_tasks[0].affinity_mask = 1u;
#ifndef SCHED_HOST_TEST
    if (rt_stack_ready()) {
        g_tasks[0].stack_base = (uintptr_t)rt_stack_top() - (uintptr_t)rt_stack_size();
        g_tasks[0].stack_size = (uintptr_t)rt_stack_size();
        g_tasks[0].stack_guard = (uintptr_t)rt_stack_top() - (uintptr_t)rt_stack_size();
    } else {
        g_tasks[0].stack_base = (uintptr_t)&_bootstrap_stack_end - 0x2000u;
        g_tasks[0].stack_size = 0x2000u;
        g_tasks[0].stack_guard = (uintptr_t)&_bootstrap_stack_end - 0x2000u;
    }
#endif
    for (int i = 0; i < SCHED_MAX_CPUS; i++) {
        g_cpus[i].current = -1;
        g_idle_slots[i] = -1;
    }
    g_cpus[0].current = 0;
    g_initialized = 1;
    g_default_affinity = sched_valid_mask();
    g_ticks = 0;
    g_switches = 0;
    g_preempts = 0;
    g_demotions = 0;
    g_promotions = 0;
    g_aging = 0;
    g_balance_moves = 0;
    g_load1_q = 0;
    g_load5_q = 0;
    g_load15_q = 0;
    g_load_acc_active = 0u;
    g_load_samples = 0u;
    for (int i = 0; i < SCHED_MAX_CPUS; i++)
        g_irq_frames[i] = 0;
    sched_switch_esp = 0;
    sched_switch_cr3 = 0;
    sched_switch_space = 0;
#ifndef SCHED_HOST_TEST
    {
        cpu_local_t *pc = percpu_this();
        pc->switch_esp = 0;
        pc->switch_cr3 = 0;
        pc->switch_space = 0;
    }
#endif
#ifndef SCHED_HOST_TEST
    sched_apply_task_stack(0, 0);
#else
    sched_set_stack_check(1);
#endif
}

int sched_create_task_prio(const char *name, void (*entry)(void *), void *arg,
                           int priority)
{
    uint32_t flags;
    uint32_t notify = 0;
    int slot = -1;
    int prio;
    uint32_t mask;
    int cpu;

    if (!g_initialized || !entry)
        return -1;
    flags = irq_save();
    for (int i = 1; i < SCHED_MAX_TASKS; i++) {
        if (g_tasks[i].state == SCHED_STATE_FREE ||
            g_tasks[i].state == SCHED_STATE_TERMINATED) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        irq_restore(flags);
        return -1;
    }

    if (sched_prepare_task_stack(slot) != 0) {
        sched_reset_task(&g_tasks[slot]);
        irq_restore(flags);
        return -1;
    }

    sched_zero_mem((void *)g_tasks[slot].stack_base,
                   g_tasks[slot].stack_size);
    if (g_in_queue[slot])
        sched_ready_remove(slot);
    prio = sched_clamp_priority(priority);
    mask = g_default_affinity & sched_valid_mask();
    if (!mask)
        mask = 1u;
    cpu = sched_choose_cpu_locked(mask);
    if (cpu < 0)
        cpu = 0;

    g_tasks[slot].id = slot + 1;
    g_tasks[slot].name = name ? name : "task";
    g_tasks[slot].state = SCHED_STATE_READY;
    g_tasks[slot].quantum_left = 0;
    g_tasks[slot].base_priority = prio;
    g_tasks[slot].priority = prio;
    g_tasks[slot].wait_ticks = 0;
    g_tasks[slot].promotions = 0;
    g_tasks[slot].demotions = 0;
    g_tasks[slot].switches = 0;
    g_tasks[slot].ticks = 0;
    g_tasks[slot].wait_idle = 0;
    g_tasks[slot].wait_kind = 0;
    g_tasks[slot].wait_pid = 0;
    g_tasks[slot].wait_type = 0;
    g_tasks[slot].wait_deadline = 0;
    g_tasks[slot].cpu = cpu;
    g_tasks[slot].affinity_mask = mask;
    g_tasks[slot].migrate_pending = 0;
    g_tasks[slot].entry = entry;
    g_tasks[slot].arg = arg;
    g_tasks[slot].vm_space = 0;
    g_tasks[slot].page_dir = 0;
    sched_build_initial_frame(&g_tasks[slot]);
    sched_ready_push(slot);
    sched_want_cpu_locked(&notify, cpu);

    irq_restore(flags);
    sched_notify_mask(notify);
    return slot + 1;
}

int sched_create_task(const char *name, void (*entry)(void *), void *arg)
{
    return sched_create_task_prio(name, entry, arg, SCHED_PRIO_DEFAULT);
}

int sched_create_user_task(const char *name, const uint64_t *user_frame,
                           void *vm_space, uint64_t page_dir, int priority)
{
    uint32_t flags;
    uint32_t notify = 0;
    int slot = -1;
    int prio;
    uint32_t mask;
    int cpu;

    if (!g_initialized || !user_frame || !vm_space || !page_dir)
        return -1;
    flags = irq_save();
    for (int i = 1; i < SCHED_MAX_TASKS; i++) {
        if (g_tasks[i].state == SCHED_STATE_FREE ||
            g_tasks[i].state == SCHED_STATE_TERMINATED) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        irq_restore(flags);
        return -1;
    }
    if (g_in_queue[slot])
        sched_ready_remove(slot);
    prio = sched_clamp_priority(priority);
    mask = g_default_affinity & sched_valid_mask();
    if (!mask)
        mask = 1u;
    cpu = sched_choose_cpu_locked(mask);
    if (cpu < 0)
        cpu = 0;

    g_tasks[slot].id = slot + 1;
    g_tasks[slot].name = name ? name : "user";
    g_tasks[slot].state = SCHED_STATE_READY;
#ifndef SCHED_HOST_TEST
    {
        void *kbase = kstack_stack_base((unsigned)(slot - 1));
        uint64_t kguard = kstack_slot_guard((unsigned)(slot - 1));
        if (kbase && kguard) {
            g_tasks[slot].stack_base = (uintptr_t)kbase;
            g_tasks[slot].stack_size = KSTACK_STACK_SIZE;
            g_tasks[slot].stack_guard = (uintptr_t)kguard;
        } else {
            g_tasks[slot].stack_base = 0;
            g_tasks[slot].stack_size = 0;
            g_tasks[slot].stack_guard = 0;
        }
    }
#endif
    for (int i = 0; i < 23; i++)
        g_initial_frames[slot][i] = user_frame[i];
#ifndef SCHED_HOST_TEST
    /* ring0-трамплин (fork: user_resume_ctx) получает верх kernel-стека
     * задачи в R13, чтобы строить ring3-кадр уже на kernel-стеке. */
    if ((g_initial_frames[slot][19] & 3u) == 0) {
        uintptr_t top = (g_tasks[slot].stack_base && g_tasks[slot].stack_size)
            ? ((g_tasks[slot].stack_base + g_tasks[slot].stack_size) & ~(uintptr_t)0xFu)
            : 0;
        g_initial_frames[slot][13] = (uint64_t)top;
    }
#endif
    g_tasks[slot].esp = (uintptr_t)&g_initial_frames[slot][0];
    g_tasks[slot].quantum_left = 0;
    g_tasks[slot].base_priority = prio;
    g_tasks[slot].priority = prio;
    g_tasks[slot].wait_ticks = 0;
    g_tasks[slot].promotions = 0;
    g_tasks[slot].demotions = 0;
    g_tasks[slot].switches = 0;
    g_tasks[slot].ticks = 0;
    g_tasks[slot].wait_idle = 0;
    g_tasks[slot].wait_kind = 0;
    g_tasks[slot].wait_pid = 0;
    g_tasks[slot].wait_type = 0;
    g_tasks[slot].wait_deadline = 0;
    g_tasks[slot].cpu = cpu;
    g_tasks[slot].affinity_mask = mask;
    g_tasks[slot].migrate_pending = 0;
    g_tasks[slot].entry = 0;
    g_tasks[slot].arg = 0;
    g_tasks[slot].vm_space = vm_space;
    g_tasks[slot].page_dir = page_dir;
    sched_ready_push(slot);
    sched_want_cpu_locked(&notify, cpu);

    irq_restore(flags);
    sched_notify_mask(notify);
    return slot + 1;
}

uintptr_t sched_current_install_frame(const uint64_t *frame_src)
{
    int slot;

    if (!g_initialized || !frame_src)
        return 0;
    slot = g_cpus[sched_current_cpu()].current;
    if (slot < 0 || slot >= SCHED_MAX_TASKS)
        return 0;
    for (int i = 0; i < 23; i++)
        g_initial_frames[slot][i] = frame_src[i];
    g_tasks[slot].esp = (uintptr_t)&g_initial_frames[slot][0];
    return g_tasks[slot].esp;
}

void sched_current_set_space(void *vm_space, uint64_t page_dir,
                             uintptr_t frame_esp)
{
    int slot;

    if (!g_initialized)
        return;
    slot = g_cpus[sched_current_cpu()].current;
    if (slot < 0 || slot >= SCHED_MAX_TASKS)
        return;
    g_tasks[slot].vm_space = vm_space;
    g_tasks[slot].page_dir = page_dir;
    if (frame_esp)
        g_tasks[slot].esp = frame_esp;
}

int sched_set_priority(int task_id, int priority)
{
    uint32_t flags;
    uint32_t notify = 0;
    int slot;
    int prio;
    sched_task_t *t;

    if (!g_initialized || task_id < 1 || task_id > SCHED_MAX_TASKS)
        return -1;
    slot = task_id - 1;
    t = &g_tasks[slot];
    if (t->state == SCHED_STATE_FREE || t->state == SCHED_STATE_TERMINATED)
        return -1;
    prio = sched_clamp_priority(priority);
    flags = irq_save();
    if (g_in_queue[slot])
        sched_ready_remove(slot);
    t->priority = prio;
    t->base_priority = prio;
    t->wait_ticks = 0;
    if (t->state == SCHED_STATE_READY)
        sched_ready_push(slot);
    if (t->state == SCHED_STATE_RUNNING && sched_cpu_valid(t->cpu) &&
        g_cpus[t->cpu].current == slot)
        t->quantum_left = sched_quantum_for(t);
    if ((t->state == SCHED_STATE_READY || t->state == SCHED_STATE_RUNNING) &&
        sched_cpu_valid(t->cpu))
        sched_want_cpu_locked(&notify, t->cpu);
    irq_restore(flags);
    sched_notify_mask(notify);
    return 0;
}

int sched_get_priority(int task_id)
{
    if (!g_initialized || task_id < 1 || task_id > SCHED_MAX_TASKS)
        return -1;
    if (g_tasks[task_id - 1].state == SCHED_STATE_FREE ||
        g_tasks[task_id - 1].state == SCHED_STATE_TERMINATED)
        return -1;
    return g_tasks[task_id - 1].priority;
}

int sched_set_affinity(int task_id, uint32_t mask)
{
    uint32_t flags;
    uint32_t notify = 0;
    int slot;
    sched_task_t *t;
    int target;
    int old_cpu;

    if (!g_initialized || task_id < 1 || task_id > SCHED_MAX_TASKS)
        return -1;
    slot = task_id - 1;
    t = &g_tasks[slot];
    if (t->state == SCHED_STATE_FREE || t->state == SCHED_STATE_TERMINATED)
        return -1;
    mask &= sched_valid_mask();
    if (!mask)
        return -1;
    flags = irq_save();
    old_cpu = t->cpu;
    t->affinity_mask = mask;
    if (t->state == SCHED_STATE_READY) {
        if (g_in_queue[slot])
            sched_ready_remove(slot);
        target = sched_cpu_valid(t->cpu) ? t->cpu : -1;
        if (target < 0 || !(mask & (1u << target)))
            target = sched_choose_cpu_locked(mask);
        if (target >= 0)
            t->cpu = target;
        t->wait_ticks = 0;
        t->migrate_pending = 0;
        sched_ready_push(slot);
        if (target >= 0 && target != old_cpu)
            sched_want_cpu_locked(&notify, target);
    } else if (t->state == SCHED_STATE_RUNNING) {
        if (!sched_cpu_valid(t->cpu) || !(mask & (1u << t->cpu))) {
            t->migrate_pending = 1;
            if (sched_cpu_valid(old_cpu))
                sched_want_cpu_locked(&notify, old_cpu);
        } else {
            t->migrate_pending = 0;
        }
    }
    irq_restore(flags);
    sched_notify_mask(notify);
    return 0;
}

uint32_t sched_get_affinity(int task_id)
{
    if (!g_initialized || task_id < 1 || task_id > SCHED_MAX_TASKS)
        return 0;
    if (g_tasks[task_id - 1].state == SCHED_STATE_FREE ||
        g_tasks[task_id - 1].state == SCHED_STATE_TERMINATED)
        return 0;
    return g_tasks[task_id - 1].affinity_mask;
}

int sched_task_cpu(int task_id)
{
    if (!g_initialized || task_id < 1 || task_id > SCHED_MAX_TASKS)
        return -1;
    if (g_tasks[task_id - 1].state == SCHED_STATE_FREE ||
        g_tasks[task_id - 1].state == SCHED_STATE_TERMINATED)
        return -1;
    return g_tasks[task_id - 1].cpu;
}

static int sched_balance_locked(uint32_t *notify)
{
    int moved = 0;

    for (int iter = 0; iter < SCHED_MAX_TASKS; iter++) {
        int best_slot = -1;
        int best_src = -1;
        int best_dst = -1;
        int best_diff = 0;

        for (int slot = 0; slot < SCHED_MAX_TASKS; slot++) {
            sched_task_t *t = &g_tasks[slot];
            int src;
            int src_load;
            int dst = -1;
            int dst_load = 0x7FFFFFFF;

            if (t->state != SCHED_STATE_READY || !g_in_queue[slot])
                continue;
            src = t->cpu;
            if (!sched_cpu_valid(src))
                continue;
            src_load = sched_cpu_load_locked(src);
            for (int cpu = 0; cpu < g_cpu_count; cpu++) {
                int load;
                if (cpu == src)
                    continue;
                if (!(t->affinity_mask & (1u << cpu)))
                    continue;
                load = sched_cpu_load_locked(cpu);
                if (load < dst_load) {
                    dst = cpu;
                    dst_load = load;
                }
            }
            if (dst < 0)
                continue;
            if (src_load - dst_load > 1 && src_load - dst_load > best_diff) {
                best_diff = src_load - dst_load;
                best_slot = slot;
                best_src = src;
                best_dst = dst;
            }
        }
        if (best_slot < 0)
            break;
        sched_ready_remove(best_slot);
        g_tasks[best_slot].cpu = best_dst;
        g_tasks[best_slot].wait_ticks = 0;
        sched_ready_push(best_slot);
        sched_want_cpu_locked(notify, best_dst);
        moved++;
        (void)best_src;
    }
    g_balance_moves += (uint32_t)moved;
    return moved;
}

int sched_balance(void)
{
    uint32_t flags;
    uint32_t notify = 0;
    int moved;

    if (!g_initialized || g_cpu_count <= 1)
        return 0;
    flags = irq_save();
    moved = sched_balance_locked(&notify);
    irq_restore(flags);
    sched_notify_mask(notify);
    return moved;
}

uint32_t sched_balance_count(void)
{
    return g_balance_moves;
}

uint32_t sched_live_migration_count(void)
{
    return g_live_migrations;
}

uint32_t sched_ipi_notify_count(void)
{
    return g_ipi_notifies;
}

void sched_set_irq_frame(uint64_t *regs)
{
    g_irq_frames[sched_current_cpu()] = regs;
}

/* Число реально готовых/исполняемых пользовательских задач: idle-петля
 * ядра (slot 0) и задачи в SYS_SLEEP/SYS_SLEEP_IDLE/IPC-wait не должны
 * раздувать loadavg. */
static uint32_t sched_active_tasks(void)
{
    uint32_t active = 0;
    int cpu, slot;

    for (slot = 1; slot < SCHED_MAX_TASKS; slot++) {
        sched_task_t *t = &g_tasks[slot];
        if (t->state == SCHED_STATE_READY && !t->wait_idle)
            active++;
    }
    for (cpu = 0; cpu < g_cpu_count && cpu < SCHED_MAX_CPUS; cpu++) {
        int cur = g_cpus[cpu].current;
        if (cur > 0 && g_tasks[cur].state == SCHED_STATE_RUNNING &&
            !g_tasks[cur].wait_idle)
            active++;
    }
    return active;
}

/* Экспоненциальное среднее числа готовых/исполняемых задач.
 * Интегрируем по 1000 тикам (1 с): точечная выборка раз в секунду давала
 * ложные всплески из-за фазы периодических пробуждений GUI-задач, а
 * целочисленное деление в сотых долях обнуляло load5/load15. Внутри
 * храним Q16.16, наружу отдаём сотые доли. */
static void sched_update_loadavg(void)
{
    uint32_t active;
#ifdef SCHED_HOST_TEST
    const uint32_t window = 1000u;
#else
    const uint32_t window = TIMER_HZ;
#endif

    if (!g_initialized || g_cpu_count <= 0)
        return;
    active = sched_active_tasks();
    if (active > 1000u)
        active = 1000u;
    g_load_acc_active += active;
    g_load_samples++;
    if (g_load_samples < window)
        return;
    {
        uint64_t avg_q = ((uint64_t)g_load_acc_active << 16) /
                         (uint64_t)g_load_samples;
        g_load1_q = (uint32_t)(((uint64_t)g_load1_q * 59u + avg_q + 30u) / 60u);
        g_load5_q = (uint32_t)(((uint64_t)g_load5_q * 299u + avg_q + 150u) / 300u);
        g_load15_q = (uint32_t)(((uint64_t)g_load15_q * 899u + avg_q + 450u) / 900u);
    }
    g_load_acc_active = 0u;
    g_load_samples = 0u;
}

static void sched_wake_slot_locked(int slot, uint32_t *notify)
{
    sched_task_t *t = &g_tasks[slot];
    t->wait_kind = 0u;
    t->wait_pid = 0u;
    t->wait_type = 0u;
    t->wait_deadline = 0u;
    t->state = SCHED_STATE_READY;
    t->wait_ticks = 0u;
    sched_want_cpu_locked(notify, sched_place_ready(slot));
}

static void sched_kick_current_locked(void)
{
    int cur = g_cpus[sched_current_cpu()].current;
    if (cur >= 0 && cur < SCHED_MAX_TASKS &&
        g_tasks[cur].state == SCHED_STATE_RUNNING &&
        g_tasks[cur].quantum_left > 1u)
        g_tasks[cur].quantum_left = 1u;
}

/* L1.5: будим задачи, ожидающие событие с истёкшим таймаутом. */
static void sched_wake_expired(uint32_t now, uint32_t *notify)
{
    int slot;
    for (slot = 0; slot < SCHED_MAX_TASKS; slot++) {
        sched_task_t *t = &g_tasks[slot];
        if (t->state != SCHED_STATE_BLOCKED || t->wait_deadline == 0u)
            continue;
        if ((int32_t)(now - t->wait_deadline) < 0)
            continue;
        sched_wake_slot_locked(slot, notify);
    }
}

static int sched_tick_on_locked(int cpu, int hard, uint32_t *notify)
{
    sched_task_t *cur;
    int cur_idx;
    int next;
    int target;

    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    g_cpus[cpu].total_ticks++;
    /* Глобальные часы планировщика и таймеры пробуждения ведёт только BSP:
     * иначе каждый AP ускоряет timeout'ы, loadavg и балансировку в N раз. */
    if (cpu == 0) {
        g_ticks++;
        sched_update_loadavg();
        sched_wake_expired(g_ticks, notify);
        if (g_cpu_count > 1 &&
            (g_ticks % SCHED_BALANCE_INTERVAL) == 0)
            (void)sched_balance_locked(notify);
    }
    if (g_cpus[cpu].current < 0) {
        g_cpus[cpu].idle_ticks++;
        return sched_idle_start(cpu, hard);
    }
    cur_idx = g_cpus[cpu].current;
    cur = &g_tasks[cur_idx];
    if (cur_idx == 0 || cur->wait_idle)
        g_cpus[cpu].idle_ticks++; /* фоновая петля ядра или SYS_SLEEP_IDLE */
    g_cpus[cpu].ticks++;
    if (!cur->wait_idle)
        cur->ticks++;
    sched_age_ready_tasks(cpu);

    if (cur->quantum_left > 0)
        cur->quantum_left--;
    if (cur->quantum_left > 0)
        return cur->id;

    if (g_cpus[cpu].ready_count == 0) {
        cur->quantum_left = sched_quantum_for(cur);
        return cur->id;
    }

    if (hard && g_irq_frames[cpu])
        cur->esp = (uintptr_t)g_irq_frames[cpu];
    cur->state = SCHED_STATE_READY;
    sched_demote_task(cur);
    target = sched_place_ready(cur_idx);
    if (target != cpu)
        sched_want_cpu_locked(notify, target);

    next = sched_ready_pop_highest(cpu);
    if (next < 0) {
        if (cur->cpu != cpu) {
            g_cpus[cpu].current = -1;
            return 0;
        }
        cur->state = SCHED_STATE_RUNNING;
        cur->quantum_left = sched_quantum_for(cur);
        return cur->id;
    }
    if (next == cur_idx) {
        cur->state = SCHED_STATE_RUNNING;
        cur->quantum_left = sched_quantum_for(cur);
        cur->wait_ticks = 0;
        return cur->id;
    }
    sched_commit_switch(cpu, next, 1, hard);
    return g_tasks[next].id;
}

static int sched_tick_on(int cpu, int hard)
{
    uint32_t flags = irq_save();
    uint32_t notify = 0;
    int ret = sched_tick_on_locked(cpu, hard, &notify);
    irq_restore(flags);
    sched_notify_mask(notify);
    return ret;
}

void sched_tick(void)
{
    (void)sched_tick_on(sched_current_cpu(), 1);
}

int sched_tick_cpu(int cpu)
{
    return sched_tick_on(cpu, 0);
}

static int sched_yield_on_locked(int cpu, uint64_t *regs, int hard,
                                 uint32_t *notify)
{
    sched_task_t *cur;
    int cur_idx;
    int next;
    int target;

    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    cur_idx = g_cpus[cpu].current;
    if (cur_idx < 0)
        return sched_idle_start(cpu, hard);
    cur = &g_tasks[cur_idx];
    if (cur->state == SCHED_STATE_BLOCKED) {
        if (hard && regs)
            cur->esp = (uintptr_t)regs;
        next = sched_ready_pop_highest(cpu);
        if (next < 0) {
            int idle_id = sched_switch_to_idle_locked(cpu, cur_idx, hard);
            if (idle_id > 0)
                return idle_id;
            /* Нет готовых задач и idle-задачи: возвращаемся, вызывающий
             * повторит попытку (host-тесты без зарегистрированного idle). */
            cur->state = SCHED_STATE_RUNNING;
            cur->quantum_left = sched_quantum_for(cur);
            return cur->id;
        }
        sched_commit_switch(cpu, next, 0, hard);
        return g_tasks[next].id;
    }
    if (cur->state == SCHED_STATE_RUNNING) {
        if (hard && regs)
            cur->esp = (uintptr_t)regs;
        /* Выбираем другую READY-задачу до постановки текущей в очередь:
         * иначе задача с более высоким приоритетом (после aging) снова
         * выбирала бы сама себя и yield в цикле ожидания голодал детей. */
        next = sched_ready_pop_highest(cpu);
        if (next >= 0) {
            cur->state = SCHED_STATE_READY;
            target = sched_place_ready(cur_idx);
            if (target != cpu)
                sched_want_cpu_locked(notify, target);
            sched_commit_switch(cpu, next, 0, hard);
            return g_tasks[next].id;
        }
        cur->state = SCHED_STATE_RUNNING;
        cur->quantum_left = sched_quantum_for(cur);
        cur->wait_ticks = 0;
        return cur->id;
    }

    next = sched_ready_pop_highest(cpu);
    if (next < 0) {
        int idle_id = sched_switch_to_idle_locked(cpu, cur_idx, hard);
        if (idle_id > 0)
            return idle_id;
        if (cur->state != SCHED_STATE_TERMINATED) {
            if (cur->cpu != cpu) {
                g_cpus[cpu].current = -1;
                return 0;
            }
            cur->state = SCHED_STATE_RUNNING;
            cur->quantum_left = sched_quantum_for(cur);
            cur->wait_ticks = 0;
            return cur->id;
        }
        g_cpus[cpu].current = -1;
        return 0;
    }
    sched_commit_switch(cpu, next, 0, hard);
    return g_tasks[next].id;
}

static int sched_yield_on(int cpu, uint64_t *regs, int hard)
{
    uint32_t flags = irq_save();
    uint32_t notify = 0;
    int ret = sched_yield_on_locked(cpu, regs, hard, &notify);
    irq_restore(flags);
    sched_notify_mask(notify);
    return ret;
}

void sched_handle_yield_trap(uint64_t *regs)
{
    (void)sched_yield_on(sched_current_cpu(), regs, 1);
}

int sched_yield_cpu(int cpu)
{
    return sched_yield_on(cpu, 0, 0);
}

/* Scheduler IPI: пересмотреть выбор на CPU. Мигрирует RUNNING-задачу с
 * migrate_pending (и увеличивает g_live_migrations), либо вытесняет
 * текущую задачу более приоритетной READY / будит idle-цепочку. */
static int sched_resched_on_locked(int cpu, uint64_t *regs, int hard,
                                   uint32_t *notify)
{
    sched_task_t *cur;
    int cur_idx;
    int next;
    int target;
    int has_ready;
    int hp;
    int migrate;

    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    cur_idx = g_cpus[cpu].current;
    if (cur_idx < 0)
        return sched_idle_start(cpu, hard);
    cur = &g_tasks[cur_idx];
    if (cur->state != SCHED_STATE_RUNNING)
        return sched_yield_on_locked(cpu, regs, hard, notify);

    has_ready = g_cpus[cpu].ready_count > 0;
    hp = has_ready ? sched_cpu_highest_ready_priority(cpu) : -1;
    migrate = cur->migrate_pending ||
              !(cur->affinity_mask & (1u << cpu));
    if (migrate)
        cur->migrate_pending = 1;
    if (!migrate && !(cur->wait_idle && has_ready) &&
        !(has_ready && hp >= 0 && hp < cur->priority))
        return cur->id;

    if (hard && regs)
        cur->esp = (uintptr_t)regs;
    if (migrate) {
        cur->state = SCHED_STATE_READY;
        target = sched_place_ready(cur_idx);
        if (target >= 0 && target != cpu) {
            g_live_migrations++;
            sched_want_cpu_locked(notify, target);
        }
        next = sched_ready_pop_highest(cpu);
        if (next >= 0) {
            sched_commit_switch(cpu, next, 1, hard);
            return g_tasks[next].id;
        }
        {
            int idle_id = sched_switch_to_idle_locked(cpu, cur_idx, hard);
            if (idle_id > 0)
                return idle_id;
        }
        g_cpus[cpu].current = -1;
        return 0;
    }

    next = sched_ready_pop_highest(cpu);
    if (next < 0) {
        cur->quantum_left = sched_quantum_for(cur);
        return cur->id;
    }
    cur->state = SCHED_STATE_READY;
    (void)sched_place_ready(cur_idx);
    sched_commit_switch(cpu, next, 1, hard);
    return g_tasks[next].id;
}

static int sched_resched_on(int cpu, uint64_t *regs, int hard)
{
    uint32_t flags;
    uint32_t notify = 0;
    int ret;

    flags = irq_save();
    ret = sched_resched_on_locked(cpu, regs, hard, &notify);
    irq_restore(flags);
    sched_notify_mask(notify);
    return ret;
}

void sched_handle_resched_trap(uint64_t *regs)
{
    (void)sched_resched_on(sched_current_cpu(), regs, 1);
}

int sched_resched_cpu(int cpu)
{
    return sched_resched_on(cpu, 0, 0);
}

void sched_set_waiting(int waiting)
{
    int slot;

    if (!g_initialized)
        return;
    slot = g_cpus[sched_current_cpu()].current;
    if (slot < 0 || slot >= SCHED_MAX_TASKS)
        return;
    g_tasks[slot].wait_idle = waiting ? 1u : 0u;
}

int sched_current_waiting(void)
{
    int slot;

    if (!g_initialized)
        return 0;
    slot = g_cpus[sched_current_cpu()].current;
    if (slot < 0 || slot >= SCHED_MAX_TASKS)
        return 0;
    return (int)g_tasks[slot].wait_idle;
}

void sched_yield(void)
{
#ifdef SCHED_HOST_TEST
    sched_handle_yield_trap(0);
#else
    /* Enable interrupts around the yield trap so timer aging/preemption can
     * run while a task spins in a blocking loop inside a syscall (e.g.
     * wait/mutex/pipe wait): the old in-kernel shell ran with IF=1, but an
     * syscall/sysret enters with IF=0. With both ends of a wait ping-pong
     * at IF=0 the PIT never fires and lower-priority READY tasks starve. */
    __asm__ volatile("sti\n\tint $0x81" ::: "memory");
#endif
}

/* L1.5: общее событийное блокирующее ожидание. Под прерываниями
 * проверяем готовность объекта (без потери пробуждения), затем переводим
 * задачу в SCHED_STATE_BLOCKED. Возврат после пробуждения/таймаута;
 * вызывающий повторно проверяет условие. */
/* Внутренний бит ожидания только по таймауту: нужен, чтобы woken не
 * путался с kinds==0 (у которого wait_kind изначально нулевой). */
#define SCHED_WAIT_TIMEOUT_BIT 0x80000000u

int sched_block_wait(uint32_t kinds, int id, uint32_t aux,
                     uint32_t timeout_ticks)
{
    uint32_t flags;
    uint32_t wait_kinds;
    uint32_t wait_ticks;
    int slot;
    int woken;

    if (!g_initialized || (kinds == 0u && timeout_ticks == 0u))
        return 0;
    flags = irq_save();
    slot = g_cpus[sched_current_cpu()].current;
    if (slot < 0 || slot >= SCHED_MAX_TASKS) {
        irq_restore(flags);
        return 0;
    }
#ifndef SCHED_HOST_TEST
    if ((kinds & SCHED_WAIT_MAIL) && ipc_mail_has(id, aux)) {
        irq_restore(flags);
        return 1;
    }
    if ((kinds & SCHED_WAIT_FENCE) &&
        drm_fence_is_signaled((uint32_t)id, aux)) {
        irq_restore(flags);
        return 1;
    }
    if ((kinds & SCHED_WAIT_PROC) && proc_wait_ready(id, (int)aux) > 0) {
        irq_restore(flags);
        return 1;
    }
    if ((kinds & SCHED_WAIT_THREAD) && thread_join_ready(id)) {
        irq_restore(flags);
        return 1;
    }
#endif
    wait_kinds = kinds ? kinds : SCHED_WAIT_TIMEOUT_BIT;
#ifdef SCHED_HOST_TEST
    wait_ticks = timeout_ticks;
#else
    /* Вызывающие передают timeout в миллисекундах; g_ticks идёт с частотой
     * TIMER_HZ (250 Гц), поэтому переводим мс в тики планировщика. */
    wait_ticks = timeout_ticks ?
        (timeout_ticks + TIMER_MS_PER_TICK - 1u) / TIMER_MS_PER_TICK : 0u;
#endif
    g_tasks[slot].wait_kind = wait_kinds;
    g_tasks[slot].wait_pid = (uint32_t)id;
    g_tasks[slot].wait_type = aux;
    g_tasks[slot].wait_deadline = wait_ticks ?
        (uint32_t)(g_ticks + wait_ticks) : 0u;
    g_tasks[slot].state = SCHED_STATE_BLOCKED;
    /* Прерывания остаются выключенными до трапа (чтобы тик не увидел
     * текущую задачу BLOCKED до переключения), но spinlock обязательно
     * освобождаем: контекстный switch внутри int 0x81 оставил бы его
     * захваченным другим задачам/CPU. */
#ifdef SCHED_HOST_TEST
    sched_handle_yield_trap(0);
#else
    /* flag=0: снимаем g_sched_lock, но оставляем IF=0 до trap. */
    spin_unlock_irqrestore(&g_sched_lock, 0u);
    __asm__ volatile("int $0x81" ::: "memory");
    {
        uint32_t reacquired = spin_lock_irqsave(&g_sched_lock);
        (void)reacquired;
    }
#endif
    woken = g_tasks[slot].wait_kind == 0u;
    g_tasks[slot].wait_kind = 0u;
    g_tasks[slot].wait_pid = 0u;
    g_tasks[slot].wait_type = 0u;
    g_tasks[slot].wait_deadline = 0u;
    irq_restore(flags);
    return woken;
}

static int sched_wake_waiters(uint32_t kindbit, int id, int match_id,
                              uint32_t type, int match_type)
{
    uint32_t flags;
    uint32_t notify = 0;
    int slot;
    int woke = 0;

    if (!g_initialized)
        return 0;
    flags = irq_save();
    for (slot = 0; slot < SCHED_MAX_TASKS; slot++) {
        sched_task_t *t = &g_tasks[slot];
        if (t->state != SCHED_STATE_BLOCKED ||
            !(t->wait_kind & kindbit))
            continue;
        if (match_id && t->wait_pid != (uint32_t)id)
            continue;
        if (match_type && type != 0u && t->wait_type != 0u &&
            t->wait_type != type)
            continue;
        sched_wake_slot_locked(slot, &notify);
        woke = 1;
    }
    if (woke)
        sched_kick_current_locked();
    irq_restore(flags);
    sched_notify_mask(notify);
    return woke;
}

void sched_wake_mail(int pid, uint32_t type)
{
    (void)sched_wake_waiters(SCHED_WAIT_MAIL, pid, 1, type, 1);
}

void sched_wake_input(void)
{
    (void)sched_wake_waiters(SCHED_WAIT_INPUT, 0, 0, 0u, 0);
}

void sched_wake_fence(uint32_t id)
{
    (void)sched_wake_waiters(SCHED_WAIT_FENCE, (int)id, 1, 0u, 0);
}

void sched_wake_proc(int pid)
{
    (void)sched_wake_waiters(SCHED_WAIT_PROC, pid, 1, 0u, 0);
}

void sched_wake_thread(int tid)
{
    (void)sched_wake_waiters(SCHED_WAIT_THREAD, tid, 1, 0u, 0);
}

int sched_terminate_task(int task_id)
{
    uint32_t flags;
    int slot;
    sched_task_t *t;
    int cpu;

    if (!g_initialized || task_id < 1 || task_id > SCHED_MAX_TASKS)
        return -1;
    slot = task_id - 1;
    if (slot == 0)
        return -1;
    flags = irq_save();
    t = &g_tasks[slot];
    if (t->state == SCHED_STATE_FREE) {
        irq_restore(flags);
        return -1;
    }
    for (cpu = 0; cpu < g_cpu_count; cpu++) {
        if (sched_cpu_valid(cpu) && g_cpus[cpu].current == slot) {
            irq_restore(flags);
            return -1; /* current task must exit itself */
        }
    }
    if (g_in_queue[slot])
        sched_ready_remove(slot);
    t->state = SCHED_STATE_TERMINATED;
    t->vm_space = 0;
    t->page_dir = 0;
    irq_restore(flags);
    return 0;
}

void sched_exit_current(void)
{
    uint32_t flags = irq_save();
    if (g_initialized) {
        int cur_idx = g_cpus[sched_current_cpu()].current;
        if (cur_idx > 0) {
            if (g_in_queue[cur_idx])
                sched_ready_remove(cur_idx);
            g_tasks[cur_idx].state = SCHED_STATE_TERMINATED;
        }
    }
    irq_restore(flags);
    sched_yield();
#ifdef SCHED_HOST_TEST
    for (;;) { }
#else
    for (;;)
        __asm__ volatile("cli; hlt");
#endif
}

int sched_current_id(void)
{
    if (!g_initialized)
        return 1;
    return sched_cpu_current_id(sched_current_cpu());
}

int sched_current_slot(void)
{
    if (!g_initialized)
        return -1;
    return g_cpus[sched_current_cpu()].current;
}

int sched_task_count(void)
{
    int count = 0;
    for (int i = 0; i < SCHED_MAX_TASKS; i++)
        if (g_tasks[i].state != SCHED_STATE_FREE)
            count++;
    return count;
}

const sched_task_t *sched_task_at(int slot)
{
    if (slot < 0 || slot >= SCHED_MAX_TASKS)
        return 0;
    return &g_tasks[slot];
}

uint32_t sched_switch_count(void)
{
    return g_switches;
}

uint32_t sched_preempt_count(void)
{
    return g_preempts;
}

uint32_t sched_ticks(void)
{
    return g_ticks;
}

uint32_t sched_demotion_count(void)
{
    return g_demotions;
}

uint32_t sched_promotion_count(void)
{
    return g_promotions;
}

uint32_t sched_aging_count(void)
{
    return g_aging;
}

int sched_ready_count(void)
{
    int total = 0;
    for (int cpu = 0; cpu < g_cpu_count; cpu++)
        total += g_cpus[cpu].ready_count;
    return total;
}

int sched_queue_depth(int priority)
{
    int total = 0;
    if (priority < SCHED_PRIO_MIN || priority > SCHED_PRIO_MAX)
        return 0;
    for (int cpu = 0; cpu < g_cpu_count; cpu++)
        total += (int)g_cpus[cpu].queues[priority].count;
    return total;
}

int sched_highest_ready_priority(void)
{
    int best = -1;
    for (int cpu = 0; cpu < g_cpu_count; cpu++) {
        int p = sched_cpu_highest_ready_priority(cpu);
        if (p >= 0 && (best < 0 || p < best))
            best = p;
    }
    return best;
}

int sched_cpu_current_id(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu) || g_cpus[cpu].current < 0)
        return 0;
    return g_tasks[g_cpus[cpu].current].id;
}

int sched_cpu_current_slot(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return -1;
    return g_cpus[cpu].current;
}

int sched_cpu_ready_count(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    return g_cpus[cpu].ready_count;
}

int sched_cpu_load(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    return sched_cpu_load_locked(cpu);
}

int sched_cpu_queue_depth(int cpu, int priority)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    if (priority < SCHED_PRIO_MIN || priority > SCHED_PRIO_MAX)
        return 0;
    return (int)g_cpus[cpu].queues[priority].count;
}

int sched_cpu_highest_ready_priority(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return -1;
    for (int p = SCHED_PRIO_MIN; p <= SCHED_PRIO_MAX; p++)
        if (g_cpus[cpu].queues[p].head >= 0)
            return p;
    return -1;
}

uint32_t sched_cpu_ticks(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    return g_cpus[cpu].ticks;
}

uint32_t sched_cpu_switch_count(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    return g_cpus[cpu].switches;
}

uint32_t sched_cpu_preempt_count(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    return g_cpus[cpu].preempts;
}

uint32_t sched_cpu_total_ticks(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    return g_cpus[cpu].total_ticks;
}

uint32_t sched_cpu_idle_ticks(int cpu)
{
    if (!g_initialized || !sched_cpu_valid(cpu))
        return 0;
    return g_cpus[cpu].idle_ticks;
}

void sched_loadavg(uint32_t *load1, uint32_t *load5, uint32_t *load15,
                   uint32_t *running)
{
    uint32_t active = 0;

    if (g_initialized)
        active = sched_active_tasks();
    if (load1)
        *load1 = (uint32_t)(((uint64_t)g_load1_q * 100u + 32768u) >> 16);
    if (load5)
        *load5 = (uint32_t)(((uint64_t)g_load5_q * 100u + 32768u) >> 16);
    if (load15)
        *load15 = (uint32_t)(((uint64_t)g_load15_q * 100u + 32768u) >> 16);
    if (running)
        *running = active;
}

const char *sched_state_name(sched_state_t state)
{
    switch (state) {
    case SCHED_STATE_FREE:       return "free";
    case SCHED_STATE_READY:      return "ready";
    case SCHED_STATE_RUNNING:    return "running";
    case SCHED_STATE_TERMINATED: return "terminated";
    case SCHED_STATE_BLOCKED:    return "blocked";
    default:                     return "?";
    }
}

#ifdef SCHED_HOST_TEST
void sched_test_block_task(int task_id, uint32_t kind, uint32_t deadline)
{
    uint32_t flags;
    int slot;

    if (!g_initialized || task_id < 1 || task_id > SCHED_MAX_TASKS)
        return;
    slot = task_id - 1;
    flags = irq_save();
    if (g_in_queue[slot])
        sched_ready_remove(slot);
    g_tasks[slot].state = SCHED_STATE_BLOCKED;
    g_tasks[slot].wait_kind = kind;
    g_tasks[slot].wait_deadline = deadline;
    irq_restore(flags);
}
#endif
