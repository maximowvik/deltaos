#ifndef KERNEL_PROCESS_H
#define KERNEL_PROCESS_H

#include <stdint.h>

/* kernel/process.h — управление процессами (TODO 1.5.1).
 *
 * Модель процессов ядра: таблица PCB (pid, ppid, pgid, состояние,
 * exit code, привязка к задаче планировщика). Поддерживаются fork()
 * (клонирование PCB и образа), exec() (замена образа процесса),
 * wait() (ожидание/пожинание потомка), exit() (зомби с кодом возврата)
 * и группы процессов (pgid). Пользовательские ELF-программы пока
 * исполняются синхронно в контексте init/shell (pid 1) без изоляции
 * адресного пространства; kernel-процессы получают собственные задачи
 * планировщика через proc_start().
 */

#define PROC_MAX        16
#define PROC_NAME_MAX   32
#define PROC_PID_INIT   1

typedef enum {
    PROC_STATE_FREE = 0,
    PROC_STATE_READY,
    PROC_STATE_RUNNING,
    PROC_STATE_ZOMBIE
} proc_state_t;

typedef int (*proc_entry_t)(void *arg);

typedef struct process {
    int pid;
    int ppid;
    int pgid;
    proc_state_t state;
    int exit_code;
    int task_id;                 /* scheduler task id (0 if not started) */
    int priority;                /* MLFQ priority for proc_start() */
    char name[PROC_NAME_MAX];
    proc_entry_t entry;          /* kernel entry (NULL for ELF/init) */
    void *arg;
    int is_user;                 /* isolated ELF process */
    void *vm;                    /* vm_space_t* of current user image */
    void *vm_old;                /* previous image after exec, freed safely */
    uint32_t page_dir;           /* physical page directory for CR3 */
} process_t;

/* Reset table and create init/shell process pid=1 (ppid=0, pgid=1,
 * RUNNING, task_id=1). Call after sched_init(). */
void proc_init(void);

/* Current process of the running scheduler task (pid=1 fallback). */
int proc_current_pid(void);
int proc_last_exit_status(void);

/* Table inspection. */
int proc_count(void);
const process_t *proc_find(int pid);
const process_t *proc_at(int slot);
const char *proc_state_name(proc_state_t state);
int proc_task_id(int pid);
int proc_bind_task(int pid, int task_id);

/* fork(): clone parent process metadata/image into a READY child with a
 * new pid, inherited ppid/pgid/name/entry/arg/priority. Returns child pid
 * or -1. */
int proc_fork(int parent_pid);

/* exec(): replace the image (name/entry/arg) of a READY process that has
 * no scheduler task yet. Keeps pid/ppid/pgid; resets exit_code. Returns 0
 * or -1. */
int proc_exec(int pid, const char *name, proc_entry_t entry, void *arg);

/* Start a READY kernel process on a scheduler task (kernel only; host
 * test stub returns -1). Priority < 0 keeps the process priority.
 * Returns scheduler task id or -1. */
int proc_start(int pid, int priority);

/* wait(): reap a zombie child. target=0 — any child; target>0 — exact
 * pid; target<0 — any child in process group -target. Returns reaped pid,
 * 0 if matching live child exists but is not a zombie yet, -1 if no
 * matching child. */
int proc_wait(int parent_pid, int target, int *status_out);

/* exit(): mark process ZOMBIE, store exit status, reparent its children
 * to init (pid 1). Returns 0 or -1 for unknown process. */
int proc_exit(int pid, int status);
void proc_exit_current(int status);

/* Process groups. */
int proc_getppid(int pid);
int proc_setpgid(int caller_pid, int pid, int pgid);
int proc_getpgid(int pid);
int proc_group_count(int pgid);

/* Isolated user ELF processes (kernel only; host stubs return -1/0). */
int proc_spawn_elf(const char *path, unsigned drive);
/* Boot-time helper: load `path` as the image of process pid 1 (init) and
 * enter it directly on the boot task. Does not return on success; returns
 * -1 on load error. Used to start the user-space shell at boot. */
int proc_start_init_elf(const char *path);
int proc_current_is_user(void);
int proc_user_fork_current(void *syscall_regs);
int proc_user_exec_current(const char *path, unsigned drive,
                           uint32_t *cr3_out, uint32_t *frame_out);
/* Create a user thread in an isolated ELF process; returns thread id >= 1
 * or -1. The initial frame enters `trampoline` with EBX=start, ESI=arg. */
int proc_user_thread_create(int pid, uint32_t start, uint32_t arg,
                            uint32_t trampoline);
/* Map/unmap shared-memory physical pages into a user process PDE1. */
int proc_user_map_shared(int pid, const uint32_t *phys, uint32_t pages,
                         uint32_t *virt_out);
int proc_user_unmap_shared(int pid, uint32_t virt, uint32_t pages);

#ifdef PROC_HOST_TEST
void proc_set_host_current(int pid);
#endif

#endif /* KERNEL_PROCESS_H */
