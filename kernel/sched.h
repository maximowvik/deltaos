#ifndef KERNEL_SCHED_H
#define KERNEL_SCHED_H

#include <stdint.h>

/* kernel/sched.h — вытесняющий MLFQ-планировщик задач (TODO 1.4.1–1.4.3).
 *
 * Поддерживаются 140 очередей READY по приоритетам 0..139, динамическая
 * корректировка приоритета (demotion при исчерпании кванта), aging и
 * SMP-модель: до SCHED_MAX_CPUS логических CPU с собственными очередями,
 * текущей задачей и статистикой, масками affinity у задач и балансировкой
 * READY-задач между CPU. Kernel-задачи работают в ring0; пользовательские
 * ELF — в ring3 на своём адресном пространстве, но каждая задача имеет
 * собственный kernel-стек (TSS.RSP0) для syscall/исключений. Контекст
 * сохраняется как 64-битный кадр idt_common_stub.
 */

#define SCHED_MAX_TASKS       64
#define SCHED_MAX_CPUS        8
#define SCHED_STACK_SIZE      16384u
#define SCHED_QUANTUM_TICKS   2u
/* L1.5: квант зависит от приоритета: композитор и GPU-драйверы получают
 * больше времени до вытеснения, фоновые анимации — меньше. */
#define SCHED_QUANTUM_HIGH_TICKS 4u
#define SCHED_QUANTUM_MID_TICKS  3u
#define SCHED_QUANTUM_LOW_TICKS  1u
#define SCHED_QUANTUM_HIGH_PRIO  (SCHED_PRIO_DEFAULT - 20)
#define SCHED_QUANTUM_MID_PRIO   (SCHED_PRIO_DEFAULT - 10)
#define SCHED_QUANTUM_LOW_PRIO   (SCHED_PRIO_DEFAULT + 10)
#define SCHED_YIELD_VECTOR    0x81u
#define SCHED_BALANCE_INTERVAL 16u

/* Приоритеты MLFQ (меньшее число — более высокий приоритет). */
#define SCHED_PRIO_MIN        0
#define SCHED_PRIO_MAX        139
#define SCHED_PRIO_COUNT      140
#define SCHED_PRIO_DEFAULT    120
#define SCHED_DEMOTE_STEP     10
#define SCHED_AGING_STEP      20
#define SCHED_AGING_TICKS     8

/* L1.5: виды событий, на которых может блокироваться задача. */
#define SCHED_WAIT_MAIL       1u   /* почта IPC: wait_pid=pid, wait_type=type (0=любой) */
#define SCHED_WAIT_INPUT      2u   /* ввод: любое новое событие */
#define SCHED_WAIT_FENCE      4u   /* DRM fence: wait_pid=id, wait_type=generation */
#define SCHED_WAIT_PROC       8u   /* завершение потомка: wait_pid=parent, wait_type=target */
#define SCHED_WAIT_THREAD     16u  /* завершение потока: wait_pid=tid */

typedef enum {
    SCHED_STATE_FREE = 0,
    SCHED_STATE_READY,
    SCHED_STATE_RUNNING,
    SCHED_STATE_TERMINATED,
    SCHED_STATE_BLOCKED
} sched_state_t;

/* Process Control Block (PCB) — описание задачи. */
typedef struct sched_task {
    int id;                         /* 1-based task id (slot 0 = kernel) */
    const char *name;               /* static debug name */
    sched_state_t state;
    uintptr_t esp;                  /* saved trap-frame pointer (pushal) */
    uintptr_t stack_base;           /* stack memory base (guard page below) */
    uint32_t stack_size;
    uintptr_t stack_guard;          /* guard page base, 0 if none */
    uint32_t quantum_left;          /* ticks until preemption */
    int base_priority;              /* priority assigned explicitly */
    int priority;                   /* effective MLFQ priority 0..139 */
    uint32_t wait_ticks;            /* ticks spent READY (aging) */
    uint32_t promotions;            /* aging promotions of this task */
    uint32_t demotions;             /* quantum-expiry demotions */
    uint32_t switches;              /* how often this task was scheduled */
    uint32_t ticks;                 /* timer ticks spent running */
    uint32_t wait_idle;             /* 1 = задача спит в SYS_SLEEP_IDLE */
    uint32_t wait_kind;             /* L1.5: битовая маска SCHED_WAIT_* */
    uint32_t wait_pid;              /* L1.5: идентификатор ожидаемого объекта */
    uint32_t wait_type;             /* L1.5: тип/доп. параметр ожидания */
    uint32_t wait_deadline;         /* L1.5: тик пробуждения по таймауту */
    int cpu;                        /* CPU index owning this task */
    uint32_t affinity_mask;         /* allowed CPU bitmask */
    int migrate_pending;            /* RUNNING task must move when preempted */
    void (*entry)(void *);          /* kernel entry point */
    void *arg;
    void *vm_space;                 /* vm_space_t* for user process */
    uint64_t page_dir;              /* CR3 for user process, 0 = kernel */
} sched_task_t;

/* Configure number of logical CPUs before sched_init() (1..SCHED_MAX_CPUS).
 * Default is 1; kernel calls this with result of smp_init(). Host tests may
 * call it before sched_init() to model an SMP machine. */
void sched_configure_cpus(int cpu_count);

/* Initialize the scheduler and register the boot context as task 0
 * (id 1, name "kernel", priority SCHED_PRIO_DEFAULT, CPU 0). Call once after
 * heap_init() and before sti. */
void sched_init(void);

/* Create a READY kernel task on its own stack with default priority 120.
 * The task is placed on the least-loaded CPU allowed by the current default
 * affinity mask. Returns the 1-based task id (>= 2), or -1 if all PCB slots
 * are busy / no memory. */
int sched_create_task(const char *name, void (*entry)(void *), void *arg);

/* Same as sched_create_task(), but with an explicit MLFQ priority
 * (clamped to 0..139). */
int sched_create_task_prio(const char *name, void (*entry)(void *), void *arg,
                           int priority);

/* Create a READY user task. user_frame points to a 23-qword initial
 * idt_common_stub frame in KERNEL memory (16 GP regs, 2 dummy slots,
 * RIP/CS/RFLAGS/RSP/SS); it is copied into scheduler-owned supervisor
 * storage so ring3 code can never tamper with it. For ring0 trampoline
 * frames (CS RPL=0) R13 is filled with the task's kernel stack top. */
int sched_create_user_task(const char *name, const uint64_t *user_frame,
                           void *vm_space, uint64_t page_dir, int priority);

/* Copy a 23-qword frame into the current task's kernel-owned frame storage,
 * set its saved ESP and return the frame address (0 on error). Used for
 * init entry and SYS_EXEC redirect. */
uintptr_t sched_current_install_frame(const uint64_t *frame_src);

/* Update the current task's address space and saved user frame pointer
 * (used by SYS_EXEC before syscall_entry redirects to the new image). */
void sched_current_set_space(void *vm_space, uint64_t page_dir,
                             uintptr_t frame_esp);

/* Change the base and effective priority of a live task (clamped to
 * 0..139). Moves a READY task to the corresponding queue on its CPU.
 * Returns 0 on success, -1 for an unknown/terminated task. */
int sched_set_priority(int task_id, int priority);
int sched_get_priority(int task_id);

/* CPU affinity. Mask bits correspond to CPU indices 0..cpu_count-1 and are
 * clipped to valid CPUs; a zero mask is rejected (-1). A READY task whose
 * affinity no longer includes its CPU is migrated immediately to the
 * least-loaded allowed CPU; a RUNNING task is migrated when it next becomes
 * READY (migrate_pending). Returns 0 or -1. */
int sched_set_affinity(int task_id, uint32_t mask);
uint32_t sched_get_affinity(int task_id);
int sched_task_cpu(int task_id);

/* Register the per-CPU idle task. It is used when the current task blocks
 * and no READY task exists on that CPU, instead of resurrecting the blocked
 * task in a busy loop. */
void sched_set_idle_task(int task_id);

/* Default affinity for tasks created without explicit affinity (kernel
 * sets it to CPU 0 because only BSP actually executes tasks). */
void sched_set_default_affinity(uint32_t mask);
uint32_t sched_default_affinity(void);

/* Load balancing: move READY tasks from overloaded CPU queues to
 * under-loaded CPUs allowed by their affinity (when load difference > 1).
 * Returns number of migrated tasks and accumulates sched_balance_count().
 * Also invoked periodically from timer ticks when more than one CPU is
 * configured. */
int sched_balance(void);
uint32_t sched_balance_count(void);

/* Called by idt.c for timer IRQ0 (passes the interrupt frame), and for
 * software yield vector 0x81. */
void sched_set_irq_frame(uint64_t *regs);
void sched_handle_yield_trap(uint64_t *regs);

/* Timer hook, invoked from irq0_handler() after EOI. Ticks CPU 0 and
 * performs an actual context switch request via sched_switch_esp. */
void sched_tick(void);

/* Per-CPU scheduling entry points for SMP tests/logical CPUs. They update
 * that CPU's current task and queues without touching sched_switch_esp
 * (hardware context switch only happens on the BSP trap path). Returns the
 * current 1-based task id on that CPU, or 0 if it is idle. */
int sched_tick_cpu(int cpu);
int sched_yield_cpu(int cpu);

/* Scheduler IPI (LAPIC_RESCHED_VECTOR): немедленно пересматривает решение
 * планировщика на текущем CPU — переключает на более приоритетную
 * READY-задачу, будит idle-цепочку или мигрирует RUNNING-задачу с
 * migrate_pending на разрешённый CPU. */
void sched_handle_resched_trap(uint64_t *regs);
/* То же для явно заданного CPU без аппаратного переключения (host-тесты). */
int sched_resched_cpu(int cpu);
uint32_t sched_live_migration_count(void);
uint32_t sched_ipi_notify_count(void);

/* Cooperative yield: executes int 0x81; returns after this task is
 * scheduled again. Does not demote the yielding task. */
void sched_yield(void);
/* Пометка текущей задачи как ожидающей (SYS_SLEEP_IDLE): её тики
 * учитываются как простой CPU и не идут в процессорное время процесса. */
void sched_set_waiting(int waiting);
int sched_current_waiting(void);
/* L1.5: общее событийное блокирующее ожидание. Задача переводится в
 * SCHED_STATE_BLOCKED и снимается с выполнения до прихода события из kinds
 * (SCHED_WAIT_MAIL/INPUT/FENCE/PROC/THREAD) или истечения timeout_ticks
 * (0 = без таймаута). id/aux — параметры ожидания. Возвращает 1, если
 * событие уже наступило/задача пробуждена, 0 — если переключиться было не
 * на кого (вызывающий проверяет условие и повторяет). */
int sched_block_wait(uint32_t kinds, int id, uint32_t aux,
                     uint32_t timeout_ticks);
void sched_wake_mail(int pid, uint32_t type);
void sched_wake_input(void);
void sched_wake_fence(uint32_t id);
void sched_wake_proc(int pid);
void sched_wake_thread(int tid);
/* Forcibly mark a non-current task TERMINATED and remove it from READY queues. */
int sched_terminate_task(int task_id);

/* Terminate the current task and switch away (never returns). */
void sched_exit_current(void) __attribute__((noreturn));

/* Observability (global aggregates and CPU 0 compatibility helpers). */
int sched_current_id(void);         /* 1-based current task id on active CPU */
int sched_current_slot(void);       /* 0-based slot on active CPU or -1 */
int sched_current_cpu(void);        /* active CPU (BSP = 0) */
int sched_cpu_count(void);
int sched_task_count(void);         /* occupied PCB slots */
const sched_task_t *sched_task_at(int slot);
uint32_t sched_switch_count(void);  /* all context switches */
uint32_t sched_preempt_count(void); /* switches caused by timer IRQ */
uint32_t sched_ticks(void);
uint32_t sched_demotion_count(void); /* quantum-expiry demotions */
uint32_t sched_promotion_count(void); /* aging promotions */
uint32_t sched_aging_count(void);     /* aging events (same as promotions) */
int sched_ready_count(void);         /* READY tasks on all CPUs */
int sched_queue_depth(int priority); /* READY tasks at priority on all CPUs */
int sched_highest_ready_priority(void); /* 0..139 or -1 across all CPUs */
const char *sched_state_name(sched_state_t state);

/* Per-CPU observability. */
int sched_cpu_current_id(int cpu);   /* 1-based id on CPU or 0 if idle */
int sched_cpu_current_slot(int cpu);
int sched_cpu_ready_count(int cpu);
int sched_cpu_load(int cpu);         /* ready + running (0..tasks) */
int sched_cpu_queue_depth(int cpu, int priority);
int sched_cpu_highest_ready_priority(int cpu);
uint32_t sched_cpu_ticks(int cpu);
uint32_t sched_cpu_switch_count(int cpu);
uint32_t sched_cpu_preempt_count(int cpu);
uint32_t sched_cpu_total_ticks(int cpu); /* все тики, включая простой */
uint32_t sched_cpu_idle_ticks(int cpu);  /* тики простоя/фоновой петли */
/* Средние загрузки (сотые доли 100=1.00) и текущее число готовых задач. */
void sched_loadavg(uint32_t *load1, uint32_t *load5, uint32_t *load15,
                   uint32_t *running);

/* Assembly entry (kernel/sched_asm.S); also stubbed by host tests. */
void sched_task_trampoline(void);

/* Set by the scheduler to the next task's saved frame pointer; consumed
 * by idt_common_stub after idt_exception_handler returns. Defined in
 * kernel/sched_asm.S (or by a host test). */
extern volatile uintptr_t sched_switch_esp;
/* Encoded CR3 (PCID + no-flush bit) and vm_space selected for the same
 * hard switch (sched.c). The assembly stubs load CR3 and set
 * vmem_current_space after moving ESP to the next task's frame (safe
 * with shared kernel mappings). */
extern volatile uint64_t sched_switch_cr3;
extern volatile void *sched_switch_space;

#ifdef SCHED_HOST_TEST
/* Тестовый хук: перевести задачу в BLOCKED (без trap/переключения),
 * чтобы проверить межпроцессорное пробуждение через sched_wake_*(). */
void sched_test_block_task(int task_id, uint32_t kind, uint32_t deadline);
#endif

#endif /* KERNEL_SCHED_H */
