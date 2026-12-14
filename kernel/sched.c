/* kernel/sched.c — базовый планировщик (TODO 1.4.1).
 *
 * Round-robin по слотам PCB с квантом времени SCHED_QUANTUM_TICKS.
 * Таймерный IRQ0 вызывает sched_tick(); при исчерпании кванта текущая
 * задача сохраняет указатель на свой кадр прерывания (pushal) и
 * sched_switch_esp указывает на кадр следующей READY-задачи. Общий
 * stub в kernel/idt_asm.S после возврата из C-обработчика проверяет
 * sched_switch_esp и переключает ESP до popal/iret.
 *
 * Кооперативный yield использует программный вектор 0x81, который
 * идёт через тот же stub и ту же операцию сохранения/восстановления
 * кадра — отдельного второго формата контекста нет.
 */

#include "sched.h"

#ifndef SCHED_HOST_TEST
#include "heap.h"
#include "exceptions.h"
#endif

#ifdef SCHED_HOST_TEST
/* Host test supplies stack storage. */
extern void *sched_test_alloc_stack(uint32_t size);
#endif

static sched_task_t g_tasks[SCHED_MAX_TASKS];
static int g_current = -1;
static int g_initialized;
static uint32_t g_ticks;
static uint32_t g_switches;
static uint32_t g_preempts;
static uint32_t *g_irq_frame;

static uint32_t irq_save(void)
{
#ifdef SCHED_HOST_TEST
    return 0;
#else
    uint32_t flags;
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    return flags;
#endif
}

static void irq_restore(uint32_t flags)
{
#ifndef SCHED_HOST_TEST
    if (flags & 0x200u)
        __asm__ volatile("sti" : : : "memory");
#endif
    (void)flags;
}

static void *sched_alloc_stack(uint32_t size)
{
#ifdef SCHED_HOST_TEST
    return sched_test_alloc_stack(size);
#else
    return kzalloc(size);
#endif
}

static void sched_set_stack_check(int kernel_stack)
{
#ifndef SCHED_HOST_TEST
    exc_set_stack_check_enabled(kernel_stack);
#else
    (void)kernel_stack;
#endif
}

static void sched_zero_mem(void *ptr, uint32_t size)
{
    uint8_t *p = (uint8_t *)ptr;
    for (uint32_t i = 0; i < size; i++)
        p[i] = 0;
}

static void sched_reset_task(sched_task_t *t)
{
    t->id = 0;
    t->name = 0;
    t->state = SCHED_STATE_FREE;
    t->esp = 0;
    t->stack_base = 0;
    t->stack_size = 0;
    t->quantum_left = 0;
    t->switches = 0;
    t->ticks = 0;
    t->entry = 0;
    t->arg = 0;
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
    uint32_t *frame = (uint32_t *)(top - 13u * 4u);

    for (unsigned i = 0; i < 13; i++)
        frame[i] = 0;
    frame[1] = (uint32_t)(uintptr_t)t->arg;                 /* ESI */
    frame[3] = (uint32_t)top;                                /* ESP (ignored by popal) */
    frame[4] = (uint32_t)(uintptr_t)t->entry;               /* EBX */
    frame[10] = (uint32_t)(uintptr_t)sched_task_trampoline; /* EIP */
    frame[11] = 0x08u;                                       /* CS */
    frame[12] = 0x202u;                                      /* EFLAGS: IF=1 */
    t->esp = (uintptr_t)frame;
}

static int sched_find_ready_after(int current)
{
    for (int n = 1; n <= SCHED_MAX_TASKS; n++) {
        int idx = (current + n) % SCHED_MAX_TASKS;
        if (g_tasks[idx].state == SCHED_STATE_READY)
            return idx;
    }
    return -1;
}

static void sched_switch_to(int next_idx, uint32_t *frame, int preempt)
{
    int cur_idx = g_current;
    sched_task_t *old;
    sched_task_t *next;

    if (next_idx < 0 || next_idx >= SCHED_MAX_TASKS)
        return;
    next = &g_tasks[next_idx];
    if (!next->esp)
        return;
    if (next_idx == cur_idx) {
        if (frame && next->state != SCHED_STATE_TERMINATED)
            next->esp = (uintptr_t)frame;
        if (next->state != SCHED_STATE_TERMINATED)
            next->state = SCHED_STATE_RUNNING;
        next->quantum_left = SCHED_QUANTUM_TICKS;
        return;
    }

    if (cur_idx >= 0)
        old = &g_tasks[cur_idx];
    else
        old = 0;

    if (old && old->state != SCHED_STATE_TERMINATED && frame)
        old->esp = (uintptr_t)frame;
    if (old && old->state == SCHED_STATE_RUNNING)
        old->state = SCHED_STATE_READY;

    next->state = SCHED_STATE_RUNNING;
    next->quantum_left = SCHED_QUANTUM_TICKS;
    next->switches++;
    g_current = next_idx;
    g_switches++;
    if (preempt)
        g_preempts++;
    sched_set_stack_check(next_idx == 0);
    sched_switch_esp = next->esp;
}

void sched_init(void)
{
    for (int i = 0; i < SCHED_MAX_TASKS; i++)
        sched_reset_task(&g_tasks[i]);
    g_tasks[0].id = 1;
    g_tasks[0].name = "kernel";
    g_tasks[0].state = SCHED_STATE_RUNNING;
    g_tasks[0].quantum_left = SCHED_QUANTUM_TICKS;
    g_current = 0;
    g_initialized = 1;
    g_ticks = 0;
    g_switches = 0;
    g_preempts = 0;
    g_irq_frame = 0;
    sched_switch_esp = 0;
    sched_set_stack_check(1);
}

int sched_create_task(const char *name, void (*entry)(void *), void *arg)
{
    uint32_t flags;
    int slot = -1;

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

    if (g_tasks[slot].stack_base == 0) {
        g_tasks[slot].stack_base =
            (uintptr_t)sched_alloc_stack(SCHED_STACK_SIZE);
        g_tasks[slot].stack_size = SCHED_STACK_SIZE;
    }
    if (g_tasks[slot].stack_base == 0) {
        sched_reset_task(&g_tasks[slot]);
        irq_restore(flags);
        return -1;
    }

    sched_zero_mem((void *)g_tasks[slot].stack_base,
                   g_tasks[slot].stack_size);
    g_tasks[slot].id = slot + 1;
    g_tasks[slot].name = name ? name : "task";
    g_tasks[slot].state = SCHED_STATE_READY;
    g_tasks[slot].quantum_left = 0;
    g_tasks[slot].switches = 0;
    g_tasks[slot].ticks = 0;
    g_tasks[slot].entry = entry;
    g_tasks[slot].arg = arg;
    sched_build_initial_frame(&g_tasks[slot]);

    irq_restore(flags);
    return g_tasks[slot].id;
}

void sched_set_irq_frame(uint32_t *regs)
{
    g_irq_frame = regs;
}

void sched_tick(void)
{
    sched_task_t *cur;
    int next;

    if (!g_initialized || g_current < 0)
        return;
    g_ticks++;
    cur = &g_tasks[g_current];
    cur->ticks++;
    if (cur->quantum_left > 0)
        cur->quantum_left--;
    if (cur->quantum_left > 0)
        return;

    next = sched_find_ready_after(g_current);
    if (next < 0) {
        cur->quantum_left = SCHED_QUANTUM_TICKS;
        return;
    }
    sched_switch_to(next, g_irq_frame, 1);
}

void sched_handle_yield_trap(uint32_t *regs)
{
    sched_task_t *cur;
    int next;

    if (!g_initialized || g_current < 0)
        return;
    cur = &g_tasks[g_current];
    if (cur->state == SCHED_STATE_RUNNING)
        cur->state = SCHED_STATE_READY;

    next = sched_find_ready_after(g_current);
    if (next < 0) {
        if (cur->state != SCHED_STATE_TERMINATED) {
            cur->state = SCHED_STATE_RUNNING;
            cur->quantum_left = SCHED_QUANTUM_TICKS;
        }
        return;
    }
    sched_switch_to(next, regs, 0);
}

void sched_yield(void)
{
#ifdef SCHED_HOST_TEST
    sched_handle_yield_trap(0);
#else
    __asm__ volatile("int $0x81" ::: "memory");
#endif
}

void sched_exit_current(void)
{
    if (g_initialized && g_current > 0)
        g_tasks[g_current].state = SCHED_STATE_TERMINATED;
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
    if (!g_initialized || g_current < 0)
        return 1;
    return g_tasks[g_current].id;
}

int sched_current_slot(void)
{
    return g_initialized ? g_current : -1;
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

const char *sched_state_name(sched_state_t state)
{
    switch (state) {
    case SCHED_STATE_FREE:       return "free";
    case SCHED_STATE_READY:      return "ready";
    case SCHED_STATE_RUNNING:    return "running";
    case SCHED_STATE_TERMINATED: return "terminated";
    default:                     return "?";
    }
}
