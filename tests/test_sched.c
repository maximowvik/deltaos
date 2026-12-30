/* Host tests for the scheduler policy (TODO 1.4.1/1.4.2).
 *
 * Compiled with -DSCHED_HOST_TEST together with kernel/sched.c. The
 * architecture-dependent parts (stack switch in idt_asm.S, int 0x81,
 * exceptions stack check) are replaced by stubs in this file.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/sched.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

/* Symbols referenced by kernel/sched.c in host mode. */
volatile uintptr_t sched_switch_esp;
void sched_task_trampoline(void) { }

static int ipi_sent[SCHED_MAX_CPUS];

void sched_test_send_ipi(int cpu)
{
    if (cpu >= 0 && cpu < SCHED_MAX_CPUS)
        ipi_sent[cpu]++;
}

static void reset_ipi_counts(void)
{
    for (int i = 0; i < SCHED_MAX_CPUS; i++)
        ipi_sent[i] = 0;
}

static unsigned char host_stacks[SCHED_MAX_TASKS][SCHED_STACK_SIZE]
    __attribute__((aligned(16)));
static int host_stack_next;

void *sched_test_alloc_stack(uint32_t size)
{
    if (size > SCHED_STACK_SIZE || host_stack_next >= SCHED_MAX_TASKS)
        return 0;
    return host_stacks[host_stack_next++];
}

static void worker_a(void *arg) { (void)arg; }
static void worker_b(void *arg) { (void)arg; }

static void reset_host_stacks(void)
{
    host_stack_next = 0;
}

static int test_init_and_create(void)
{
    reset_host_stacks();
    sched_init();
    CHECK(sched_current_id() == 1, "init current id");
    CHECK(sched_current_slot() == 0, "init current slot");
    CHECK(sched_task_count() == 1, "init task count");
    CHECK(sched_task_at(0) && sched_task_at(0)->state == SCHED_STATE_RUNNING,
          "task 0 running");
    CHECK(sched_task_at(0)->name && strcmp(sched_task_at(0)->name, "kernel") == 0,
          "task 0 name");
    CHECK(sched_ticks() == 0 && sched_switch_count() == 0 &&
          sched_preempt_count() == 0, "initial counters");

    CHECK(sched_create_task("a", worker_a, (void *)0x1234) == 2, "create A id");
    CHECK(sched_create_task("b", worker_b, 0) == 3, "create B id");
    CHECK(sched_task_count() == 3, "task count after create");
    const sched_task_t *a = sched_task_at(1);
    const sched_task_t *b = sched_task_at(2);
    CHECK(a && b && a->state == SCHED_STATE_READY &&
          b->state == SCHED_STATE_READY, "new tasks ready");
    CHECK(a->stack_base != 0 && a->stack_size == SCHED_STACK_SIZE &&
          a->esp != 0, "stack/frame allocated");
    CHECK(b->stack_base != 0 && b->esp != 0, "second stack allocated");

    /* Initial 64-bit frame layout expected by idt_common_stub:
     * [12]=R12 entry, [13]=R13 arg, [18]=RIP, [19]=CS, [20]=RFLAGS. */
    const uint64_t *f = (const uint64_t *)(uintptr_t)a->esp;
    CHECK(f[13] == (uint64_t)(uintptr_t)(void *)0x1234, "frame R13=arg");
    CHECK(f[12] == (uint64_t)(uintptr_t)(void *)worker_a, "frame R12=entry");
    CHECK(f[18] == (uint64_t)(uintptr_t)sched_task_trampoline,
          "frame RIP=trampoline");
    CHECK(f[19] == 0x08u, "frame CS");
    CHECK(f[20] == 0x202u, "frame RFLAGS IF");

    /* Fill remaining slots, then refuse one more. */
    int next_id = 4;
    while (sched_task_count() < SCHED_MAX_TASKS) {
        CHECK(sched_create_task("fill", worker_a, 0) == next_id,
              "fill task id");
        next_id++;
    }
    CHECK(sched_create_task("overflow", worker_a, 0) == -1,
          "create rejects full table");
    CHECK(strcmp(sched_state_name(SCHED_STATE_READY), "ready") == 0,
          "state name ready");
    CHECK(strcmp(sched_state_name(SCHED_STATE_TERMINATED), "terminated") == 0,
          "state name terminated");
    return 0;
}

static int test_timer_preemption(void)
{
    uint64_t frame[23] = {0};
    reset_host_stacks();
    sched_init();
    CHECK(sched_create_task("a", worker_a, 0) == 2, "create A");
    CHECK(sched_create_task("b", worker_b, 0) == 3, "create B");
    sched_set_irq_frame(frame);

    for (unsigned i = 0; i + 1 < SCHED_QUANTUM_TICKS; i++) {
        sched_tick();
        CHECK(sched_current_id() == 1, "no switch before quantum expiry");
    }
    sched_tick(); /* quantum expires */
    CHECK(sched_current_id() == 2, "timer switches to task A");
    CHECK(sched_switch_count() == 1 && sched_preempt_count() == 1,
          "preempt counters after first switch");
    CHECK(sched_task_at(0)->state == SCHED_STATE_READY &&
          sched_task_at(1)->state == SCHED_STATE_RUNNING,
          "states after timer switch");
    CHECK(sched_switch_esp == sched_task_at(1)->esp,
          "switch_esp points to next frame");
    sched_switch_esp = 0; /* as idt_common_stub does after consuming it */

    for (unsigned i = 0; i < SCHED_QUANTUM_TICKS; i++)
        sched_tick();
    CHECK(sched_current_id() == 3, "timer round-robins to task B");
    CHECK(sched_preempt_count() == 2, "preempt counter B");
    sched_switch_esp = 0;

    for (unsigned i = 0; i < SCHED_QUANTUM_TICKS; i++)
        sched_tick();
    CHECK(sched_current_id() == 1, "timer wraps back to kernel task");
    CHECK(sched_preempt_count() == 3 && sched_switch_count() == 3,
          "preempt counters after wrap");
    CHECK(sched_ticks() == (uint32_t)(SCHED_QUANTUM_TICKS * 3u),
          "tick counter");
    return 0;
}

static int test_cooperative_yield(void)
{
    uint64_t frame[23] = {0};
    reset_host_stacks();
    sched_init();
    CHECK(sched_create_task("a", worker_a, 0) == 2, "create A");
    CHECK(sched_create_task("b", worker_b, 0) == 3, "create B");

    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == 2, "yield switches to A");
    CHECK(sched_switch_count() == 1 && sched_preempt_count() == 0,
          "yield is not a preemption");
    CHECK(sched_task_at(0)->state == SCHED_STATE_READY &&
          sched_task_at(1)->state == SCHED_STATE_RUNNING,
          "yield states");
    CHECK(sched_switch_esp == sched_task_at(1)->esp,
          "yield switch_esp");
    sched_switch_esp = 0;

    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == 3, "yield switches to B");
    sched_switch_esp = 0;
    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == 1, "yield wraps to kernel task");
    CHECK(sched_switch_esp == sched_task_at(0)->esp,
          "yield restores kernel frame");
    sched_switch_esp = 0;
    CHECK(sched_preempt_count() == 0, "preempt count stays zero on yields");
    return 0;
}

static int test_loadavg_waiting(void)
{
    uint64_t frame[23] = {0};
    uint32_t l1, l5, l15, running;

    reset_host_stacks();
    sched_init();
    CHECK(sched_create_task("a", worker_a, 0) == 2, "create A for loadavg");
    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == 2, "yield to A for loadavg");
    sched_switch_esp = 0;

    sched_loadavg(&l1, &l5, &l15, &running);
    CHECK(running == 1, "active task counted in loadavg");
    sched_set_waiting(1);
    sched_loadavg(&l1, &l5, &l15, &running);
    CHECK(running == 0, "wait_idle task excluded from loadavg");
    sched_set_waiting(0);
    sched_loadavg(&l1, &l5, &l15, &running);
    CHECK(running == 1, "woken task counted in loadavg again");
    return 0;
}

static int test_mlfq_priority_queues(void)
{
    uint64_t frame[23] = {0};
    reset_host_stacks();
    sched_init();
    CHECK(sched_ready_count() == 0, "no ready tasks after init");
    CHECK(sched_highest_ready_priority() == -1, "no highest priority");
    CHECK(sched_task_at(0)->priority == SCHED_PRIO_DEFAULT &&
          sched_task_at(0)->base_priority == SCHED_PRIO_DEFAULT,
          "kernel default priority");

    int high = sched_create_task_prio("high", worker_a, 0, 10);
    int mid = sched_create_task_prio("mid", worker_a, 0, 90);
    int low = sched_create_task_prio("low", worker_a, 0, 139);
    CHECK(high == 2 && mid == 3 && low == 4, "priority task ids");
    CHECK(sched_ready_count() == 3, "ready count after create");
    CHECK(sched_queue_depth(10) == 1 && sched_queue_depth(90) == 1 &&
          sched_queue_depth(139) == 1, "per-priority queue depths");
    CHECK(sched_highest_ready_priority() == 10, "highest ready priority");
    CHECK(sched_task_at(high - 1)->priority == 10 &&
          sched_task_at(mid - 1)->priority == 90 &&
          sched_task_at(low - 1)->priority == 139, "task priorities");
    CHECK(sched_get_priority(high) == 10 &&
          sched_get_priority(low) == 139, "get priority");
    CHECK(sched_set_priority(high, -100) == 0 &&
          sched_task_at(high - 1)->priority == SCHED_PRIO_MIN &&
          sched_queue_depth(SCHED_PRIO_MIN) == 1 &&
          sched_queue_depth(10) == 0, "clamp low priority");
    CHECK(sched_set_priority(high, 1000) == 0 &&
          sched_task_at(high - 1)->priority == SCHED_PRIO_MAX &&
          sched_queue_depth(SCHED_PRIO_MAX) == 2 &&
          sched_queue_depth(SCHED_PRIO_MIN) == 0, "clamp high priority");
    CHECK(sched_set_priority(999, 50) == -1, "invalid priority id");
    CHECK(sched_get_priority(999) == -1, "get invalid priority id");

    /* Restore distinct priorities: 10 (high), 90 (mid), 139 (low). */
    CHECK(sched_set_priority(high, 10) == 0, "restore high priority");
    CHECK(sched_get_priority(1) == SCHED_PRIO_DEFAULT, "kernel priority query");
    CHECK(sched_set_priority(1, 139) == 0, "move kernel to lowest priority");
    sched_set_irq_frame(frame);
    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == high, "highest priority runs first");
    sched_switch_esp = 0;

    CHECK(sched_set_priority(high, 139) == 0, "demote running high task");
    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == mid, "middle priority runs next");
    sched_switch_esp = 0;

    CHECK(sched_set_priority(mid, 139) == 0, "demote running middle task");
    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == low, "lowest priority runs after demotions");
    sched_switch_esp = 0;

    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == 1, "yield returns to kernel");
    sched_switch_esp = 0;

    /* A READY task changes queue when its priority changes. */
    CHECK(sched_queue_depth(139) == 3, "three tasks at priority 139");
    CHECK(sched_set_priority(low, 5) == 0, "boost READY low task");
    CHECK(sched_queue_depth(139) == 2 && sched_queue_depth(5) == 1,
          "queue moved on priority change");
    CHECK(sched_highest_ready_priority() == 5, "boosted task is highest");
    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == low, "priority change affects selection");
    sched_switch_esp = 0;
    return 0;
}

static int test_mlfq_demotion(void)
{
    uint64_t frame[23] = {0};
    reset_host_stacks();
    sched_init();

    int a = sched_create_task_prio("a", worker_a, 0, 95);
    int b = sched_create_task_prio("b", worker_a, 0, 100);
    CHECK(a == 2 && b == 3, "demotion task ids");
    sched_set_irq_frame(frame);
    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == a, "yield to A (95)");
    sched_switch_esp = 0;

    sched_tick();
    CHECK(sched_current_id() == a && sched_task_at(a - 1)->priority == 95 &&
          sched_demotion_count() == 0, "no demotion before quantum expiry");
    sched_tick();
    CHECK(sched_current_id() == b, "demoted A gives way to B (100)");
    CHECK(sched_task_at(a - 1)->priority == 105 &&
          sched_task_at(a - 1)->demotions == 1,
          "A demoted by SCHED_DEMOTE_STEP");
    CHECK(sched_demotion_count() == 1, "global demotion count");
    CHECK(sched_preempt_count() == 1 && sched_switch_count() == 2,
          "preempt and switch counts after demotion");

    /* A lone running task must not be demoted on quantum expiry. */
    reset_host_stacks();
    sched_init();
    sched_set_irq_frame(frame);
    sched_tick();
    sched_tick();
    CHECK(sched_current_id() == 1, "lone task stays current");
    CHECK(sched_task_at(0)->priority == SCHED_PRIO_DEFAULT &&
          sched_demotion_count() == 0, "lone task is not demoted");
    return 0;
}

static int test_mlfq_aging(void)
{
    uint64_t frame[23] = {0};
    reset_host_stacks();
    sched_init();

    int high = sched_create_task_prio("high", worker_a, 0, 0);
    int low = sched_create_task_prio("low", worker_a, 0, 100);
    CHECK(high == 2 && low == 3, "aging task ids");
    sched_set_irq_frame(frame);
    sched_handle_yield_trap(frame);
    CHECK(sched_current_id() == high, "high priority starts");
    sched_switch_esp = 0;

    sched_tick();
    CHECK(sched_task_at(low - 1)->wait_ticks == 1,
          "READY task wait ticks increment");
    CHECK(sched_task_at(low - 1)->priority == 100,
          "no aging before threshold");

    for (int i = 1; i < (int)SCHED_AGING_TICKS; i++) {
        sched_tick();
        sched_switch_esp = 0;
    }
    CHECK(sched_current_id() == high, "high priority still runs");
    CHECK(sched_task_at(low - 1)->wait_ticks == 0,
          "aging wait counter reset");
    CHECK(sched_task_at(low - 1)->priority == 80,
          "low priority promoted by SCHED_AGING_STEP");
    CHECK(sched_task_at(low - 1)->promotions == 1,
          "per-task promotion count");
    CHECK(sched_aging_count() >= 1 && sched_promotion_count() >= 1,
          "global aging/promotion counters");
    CHECK(sched_demotion_count() >= 1,
          "high task demoted while running");

    /* Aging guarantees that the low-priority task eventually runs. */
    int ran_low = 0;
    for (int i = 0; i < 64; i++) {
        sched_tick();
        sched_switch_esp = 0;
        if (sched_current_id() == low) {
            ran_low = 1;
            break;
        }
    }
    CHECK(ran_low, "aging prevents starvation of low-priority task");
    sched_tick();
    sched_switch_esp = 0;
    CHECK(sched_task_at(low - 1)->ticks > 0,
          "aged low-priority task receives CPU time");
    return 0;
}

static int test_smp_per_cpu_scheduling(void)
{
    reset_host_stacks();
    sched_configure_cpus(2);
    sched_init();
    CHECK(sched_cpu_count() == 2, "two logical CPUs");
    CHECK(sched_current_id() == 1 && sched_current_cpu() == 0,
          "BSP running kernel task");
    CHECK(sched_cpu_current_id(1) == 0 && sched_cpu_load(1) == 0,
          "second CPU idle");
    CHECK(sched_default_affinity() == 0x3u, "default affinity all CPUs");

    int a = sched_create_task("a", worker_a, 0);
    int b = sched_create_task("b", worker_b, 0);
    CHECK(a == 2 && b == 3, "SMP task ids");
    CHECK(sched_task_at(a - 1)->cpu == 1,
          "first task placed on least-loaded CPU 1");
    CHECK(sched_task_at(b - 1)->cpu == 0,
          "second task placed on CPU 0");
    CHECK(sched_get_affinity(a) == 0x3u, "default affinity mask");
    CHECK(sched_cpu_ready_count(1) == 1 && sched_cpu_ready_count(0) == 1,
          "per-CPU READY queues");

    /* Move B to CPU 1 to have two READY tasks on that CPU. */
    CHECK(sched_set_affinity(b, 0x2u) == 0, "pin B to CPU 1");
    CHECK(sched_task_at(b - 1)->cpu == 1 &&
          sched_cpu_ready_count(1) == 2 &&
          sched_cpu_ready_count(0) == 0, "B migrated to CPU 1");
    CHECK(sched_task_at(b - 1)->affinity_mask == 0x2u, "B affinity stored");

    CHECK(sched_tick_cpu(1) == a, "CPU 1 starts first queued task A");
    CHECK(sched_cpu_current_id(1) == a && sched_current_id() == 1,
          "per-CPU current tasks are independent");
    CHECK(sched_task_at(a - 1)->state == SCHED_STATE_RUNNING &&
          sched_task_at(b - 1)->state == SCHED_STATE_READY,
          "states after logical CPU 1 tick");
    CHECK(sched_switch_esp == 0,
          "logical CPU tick does not touch BSP switch_esp");

    CHECK(sched_yield_cpu(1) == b, "CPU 1 yield switches to B");
    CHECK(sched_cpu_current_id(1) == b, "CPU 1 current is B");
    CHECK(sched_yield_cpu(1) == a, "CPU 1 yield round-robins back to A");
    CHECK(sched_cpu_current_id(1) == a, "CPU 1 current is A");
    CHECK(sched_switch_esp == 0,
          "logical CPU yield does not touch BSP switch_esp");
    CHECK(sched_cpu_current_id(0) == 1 && sched_current_id() == 1,
          "CPU 0 still runs kernel task");

    /* CPU 0 timer tick stays independent of CPU 1. */
    sched_tick();
    CHECK(sched_current_id() == 1 && sched_cpu_current_id(1) == a,
          "CPU 0 tick leaves CPU 1 current unchanged");
    return 0;
}

static int test_smp_affinity_balance(void)
{
    reset_host_stacks();
    sched_configure_cpus(2);
    sched_init();
    sched_set_default_affinity(0x1u);
    CHECK(sched_default_affinity() == 0x1u, "default affinity CPU 0");

    int tasks[4];
    for (int i = 0; i < 4; i++) {
        tasks[i] = sched_create_task("w", worker_a, 0);
        CHECK(tasks[i] == i + 2, "balanced task id");
        CHECK(sched_task_at(tasks[i] - 1)->cpu == 0,
              "new task starts on default CPU 0");
        CHECK(sched_get_affinity(tasks[i]) == 0x1u,
              "new task affinity from default");
    }
    CHECK(sched_cpu_ready_count(0) == 4 && sched_cpu_ready_count(1) == 0,
          "all READY tasks on CPU 0");
    CHECK(sched_set_affinity(tasks[0], 0) == -1, "zero affinity rejected");
    CHECK(sched_set_affinity(999, 0x3u) == -1, "invalid affinity task");

    for (int i = 0; i < 4; i++) {
        CHECK(sched_set_affinity(tasks[i], 0x3u) == 0,
              "widen affinity to both CPUs");
        CHECK(sched_task_at(tasks[i] - 1)->cpu == 0,
              "widening affinity keeps READY task on CPU 0");
    }
    CHECK(sched_cpu_ready_count(0) == 4 && sched_cpu_ready_count(1) == 0,
          "imbalanced before balancing");

    uint32_t before = sched_balance_count();
    int moved = sched_balance();
    CHECK(moved > 0, "load balancer moves READY tasks");
    CHECK(sched_balance_count() == before + (uint32_t)moved,
          "balance counter updated");
    CHECK(sched_cpu_ready_count(0) > 0 && sched_cpu_ready_count(1) > 0,
          "tasks distributed across CPUs");
    CHECK(sched_cpu_ready_count(0) + sched_cpu_ready_count(1) == 4,
          "all tasks preserved during balance");
    int load0 = sched_cpu_load(0);
    int load1 = sched_cpu_load(1);
    CHECK(load0 - load1 <= 1 && load1 - load0 <= 1,
          "load difference at most 1 after balance");
    CHECK(sched_cpu_current_id(1) == 0, "CPU 1 still idle before tick");

    /* Shrinking affinity migrates all READY tasks back to CPU 0. */
    for (int i = 0; i < 4; i++) {
        CHECK(sched_set_affinity(tasks[i], 0x1u) == 0,
              "pin task back to CPU 0");
        CHECK(sched_task_at(tasks[i] - 1)->cpu == 0,
              "task migrated back to CPU 0");
        CHECK(sched_get_affinity(tasks[i]) == 0x1u,
              "affinity mask updated");
    }
    CHECK(sched_cpu_ready_count(0) == 4 && sched_cpu_ready_count(1) == 0,
          "all tasks back on CPU 0");

    /* Affinity masks are clipped to configured CPUs. */
    CHECK(sched_set_affinity(tasks[0], 0xFFFFFFFFu) == 0,
          "wide affinity accepted");
    CHECK(sched_get_affinity(tasks[0]) == 0x3u,
          "affinity clipped to configured CPUs");
    CHECK(sched_get_affinity(999) == 0 && sched_task_cpu(999) == -1,
          "invalid affinity queries");
    return 0;
}

static int test_smp_ipi_wakeup(void)
{
    reset_host_stacks();
    sched_configure_cpus(2);
    sched_init();
    reset_ipi_counts();
    int t = sched_create_task_prio("ipi", worker_a, 0, 100);
    CHECK(t == 2, "wakeup task id");
    CHECK(sched_cpu_ready_count(1) == 1, "task placed on CPU 1");
    CHECK(ipi_sent[1] >= 1, "creation notifies target CPU via IPI");

    reset_ipi_counts();
    sched_test_block_task(t, SCHED_WAIT_INPUT, 0);
    CHECK(sched_task_at(t - 1)->state == SCHED_STATE_BLOCKED,
          "task blocked before wake");
    CHECK(sched_cpu_ready_count(1) == 0, "blocked task not queued");
    sched_wake_input();
    CHECK(sched_task_at(t - 1)->state == SCHED_STATE_READY,
          "cross-CPU wake marks task READY");
    CHECK(sched_task_at(t - 1)->cpu == 1, "woken task stays on CPU 1");
    CHECK(ipi_sent[1] >= 1, "wake sends scheduler IPI to CPU 1");
    CHECK(sched_resched_cpu(1) == t, "CPU 1 picks woken task");
    CHECK(sched_cpu_current_id(1) == t &&
          sched_task_at(t - 1)->state == SCHED_STATE_RUNNING,
          "woken task running on CPU 1");
    return 0;
}

static int test_smp_ipi_preempt(void)
{
    uint64_t frame[23] = {0};
    (void)frame;
    reset_host_stacks();
    sched_configure_cpus(2);
    sched_init();
    int high = sched_create_task_prio("high", worker_a, 0, 50);
    CHECK(high == 2, "preempt task id");
    CHECK(sched_set_affinity(high, 0x1u) == 0, "pin high task to CPU 0");
    CHECK(sched_cpu_ready_count(0) == 1, "high task READY on CPU 0");
    reset_ipi_counts();
    uint32_t preempt_before = sched_preempt_count();
    CHECK(sched_resched_cpu(0) == high, "scheduler IPI preempts CPU 0");
    CHECK(sched_current_id() == high, "high-priority task is current");
    CHECK(sched_task_at(0)->state == SCHED_STATE_READY,
          "preempted boot task is READY");
    CHECK(sched_preempt_count() == preempt_before + 1,
          "IPI preemption counter");
    CHECK(ipi_sent[0] == 0, "no redundant notify after local resched");
    return 0;
}

static int test_smp_ipi_live_migration(void)
{
    reset_host_stacks();
    sched_configure_cpus(2);
    sched_init();
    int t = sched_create_task_prio("live", worker_a, 0, 100);
    CHECK(t == 2, "live task id");
    CHECK(sched_set_affinity(t, 0x2u) == 0, "pin live task to CPU 1");
    CHECK(sched_resched_cpu(1) == t, "start live task on CPU 1");
    CHECK(sched_cpu_current_id(1) == t &&
          sched_task_at(t - 1)->state == SCHED_STATE_RUNNING,
          "live task RUNNING on CPU 1");

    reset_ipi_counts();
    uint32_t live_before = sched_live_migration_count();
    CHECK(sched_set_affinity(t, 0x1u) == 0, "move affinity to CPU 0");
    CHECK(sched_task_at(t - 1)->migrate_pending == 1,
          "migrate_pending for RUNNING task");
    CHECK(ipi_sent[1] >= 1, "affinity change notifies running CPU 1");

    reset_ipi_counts();
    CHECK(sched_resched_cpu(1) == 0, "CPU 1 becomes idle after migration");
    CHECK(sched_cpu_current_id(1) == 0, "CPU 1 current cleared");
    CHECK(sched_task_at(t - 1)->cpu == 0, "RUNNING task migrated to CPU 0");
    CHECK(sched_task_at(t - 1)->state == SCHED_STATE_READY,
          "migrated task READY on CPU 0");
    CHECK(sched_live_migration_count() == live_before + 1,
          "live migration counter incremented");
    CHECK(ipi_sent[0] >= 1, "destination CPU 0 notified by IPI");
    return 0;
}

int main(void)
{
    if (test_init_and_create() != 0)
        return 1;
    if (test_timer_preemption() != 0)
        return 1;
    if (test_cooperative_yield() != 0)
        return 1;
    if (test_loadavg_waiting() != 0)
        return 1;
    if (test_mlfq_priority_queues() != 0)
        return 1;
    if (test_mlfq_demotion() != 0)
        return 1;
    if (test_mlfq_aging() != 0)
        return 1;
    if (test_smp_per_cpu_scheduling() != 0)
        return 1;
    if (test_smp_affinity_balance() != 0)
        return 1;
    if (test_smp_ipi_wakeup() != 0)
        return 1;
    if (test_smp_ipi_preempt() != 0)
        return 1;
    if (test_smp_ipi_live_migration() != 0)
        return 1;
    printf("PASS: scheduler PCB, frames, MLFQ, SMP per-CPU, affinity, balance "
           "and scheduler IPI\n");
    return 0;
}
