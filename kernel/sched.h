#ifndef KERNEL_SCHED_H
#define KERNEL_SCHED_H

#include <stdint.h>

/* kernel/sched.h — базовый вытесняющий планировщик задач (TODO 1.4.1).
 *
 * Задачи — kernel threads в плоском ring-0 адресном пространстве.
 * Каждая задача имеет собственный стек и сохраняет полный кадр
 * прерывания (pushal + CPU iret-рамка), поэтому переключение работает
 * одинаково из таймерного IRQ0 и из кооперативного yield (int 0x81).
 */

#define SCHED_MAX_TASKS      8
#define SCHED_STACK_SIZE     4096u
#define SCHED_QUANTUM_TICKS  2u
#define SCHED_YIELD_VECTOR   0x81u

typedef enum {
    SCHED_STATE_FREE = 0,
    SCHED_STATE_READY,
    SCHED_STATE_RUNNING,
    SCHED_STATE_TERMINATED
} sched_state_t;

/* Process Control Block (PCB) — описание задачи. */
typedef struct sched_task {
    int id;                         /* 1-based task id (slot 0 = kernel) */
    const char *name;               /* static debug name */
    sched_state_t state;
    uintptr_t esp;                  /* saved trap-frame pointer (pushal) */
    uintptr_t stack_base;           /* stack memory, 0 for kernel task */
    uint32_t stack_size;
    uint32_t quantum_left;          /* ticks until preemption */
    uint32_t switches;              /* how often this task was scheduled */
    uint32_t ticks;                 /* timer ticks spent running */
    void (*entry)(void *);          /* kernel entry point */
    void *arg;
} sched_task_t;

/* Initialize the scheduler and register the boot context as task 0
 * (id 1, name "kernel"). Call once after heap_init() and before sti. */
void sched_init(void);

/* Create a READY kernel task on its own stack. Returns the 1-based task
 * id (>= 2), or -1 if all PCB slots are busy / no memory. */
int sched_create_task(const char *name, void (*entry)(void *), void *arg);

/* Called by idt.c for timer IRQ0 (passes the interrupt frame), and for
 * software yield vector 0x81. */
void sched_set_irq_frame(uint32_t *regs);
void sched_handle_yield_trap(uint32_t *regs);

/* Timer hook, invoked from irq0_handler() after EOI. */
void sched_tick(void);

/* Cooperative yield: executes int 0x81; returns after this task is
 * scheduled again. */
void sched_yield(void);

/* Terminate the current task and switch away (never returns). */
void sched_exit_current(void) __attribute__((noreturn));

/* Observability. */
int sched_current_id(void);         /* 1-based current task id */
int sched_current_slot(void);       /* 0-based slot or -1 */
int sched_task_count(void);         /* occupied PCB slots */
const sched_task_t *sched_task_at(int slot);
uint32_t sched_switch_count(void);  /* all context switches */
uint32_t sched_preempt_count(void); /* switches caused by timer IRQ */
uint32_t sched_ticks(void);
const char *sched_state_name(sched_state_t state);

/* Assembly entry (kernel/sched_asm.S); also stubbed by host tests. */
void sched_task_trampoline(void);

/* Set by the scheduler to the next task's saved frame pointer; consumed
 * by idt_common_stub after idt_exception_handler returns. Defined in
 * kernel/sched_asm.S (or by a host test). */
extern volatile uintptr_t sched_switch_esp;

#endif /* KERNEL_SCHED_H */
