/* Host tests for the basic scheduler policy (TODO 1.4.1).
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

    /* Initial frame layout expected by idt_common_stub. */
    const uint32_t *f = (const uint32_t *)(uintptr_t)a->esp;
    CHECK(f[1] == (uint32_t)(uintptr_t)(void *)0x1234, "frame ESI=arg");
    CHECK(f[4] == (uint32_t)(uintptr_t)(void *)worker_a, "frame EBX=entry");
    CHECK(f[10] == (uint32_t)(uintptr_t)(void *)sched_task_trampoline,
          "frame EIP=trampoline");
    CHECK(f[11] == 0x08, "frame CS");
    CHECK(f[12] == 0x202, "frame EFLAGS IF");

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
    uint32_t frame[13];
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
    uint32_t frame[13];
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

int main(void)
{
    if (test_init_and_create() != 0)
        return 1;
    if (test_timer_preemption() != 0)
        return 1;
    if (test_cooperative_yield() != 0)
        return 1;
    printf("PASS: scheduler PCB, frames, round-robin and preemption\n");
    return 0;
}
