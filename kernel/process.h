#ifndef KERNEL_PROCESS_H
#define KERNEL_PROCESS_H

#include <stdint.h>

/* kernel/process.h — управление процессами (TODO 1.5.1).
 *
 * Модель процессов ядра: PCB (pid, ppid, pgid, состояние, exit code,
 * привязка к задаче планировщика, логический ring-класс). Поддерживаются
 * fork()/exec()/wait()/exit() и группы процессов. Изолированные ELF
 * исполняются в ring3 с отдельным адресным пространством и per-task
 * kernel-стеком; логические классы ring (0 ядро, 1 система, 2 сервисы/
 * драйверы, 3 пользователь) ограничивают syscall матрицей ringpolicy.
 * kernel-процессы получают задачи через proc_start().
 */

#define PROC_MAX        32
#define PROC_NAME_MAX   64
#define PROC_PID_INIT   1
#define PROC_MMAP_MAX   16
#define PROC_USER_HEAP_INIT 16
#define PROC_EXT_MAP_MAX 32
#define PROC_DMA_MAX    16

typedef struct proc_mmap_region {
    uint32_t base;
    uint32_t pages;
    uint32_t prot;
} proc_mmap_region_t;

typedef struct proc_heap_block {
    uint32_t base;
    uint32_t pages;
    uint32_t size;
} proc_heap_block_t;

/* Учёт физических MMIO/framebuffer-диапазонов, отображённых в процесс. */
typedef struct proc_ext_map_region {
    uint32_t base;
    uint32_t pages;
} proc_ext_map_region_t;

/* DMA-блоки, выделенные процессу: освобождаются при его завершении. */
typedef struct proc_dma_block {
    uint64_t phys;
    uint32_t pages;
} proc_dma_block_t;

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
    unsigned char system_prog; /* образ из /system (одиночный запуск) */
    unsigned char protected_proc; /* наследуемая защита от kill */
    unsigned char resources_released; /* VM/потоки/IPC уже освобождены */
    unsigned char oom_backgrounded; /* OOMKiller уже понизил приоритет */
    unsigned char init_prog;   /* 1=deltaos_comand_line_interpretator.elf, 2=deltainit.elf (pid 1) */
    proc_entry_t entry;          /* kernel entry (NULL for ELF/init) */
    void *arg;
    int is_user;                 /* isolated ELF process */
    int driver_id;               /* 1-based usrdrv id, 0 for ordinary process */
    int vt_id;                   /* virtual terminal (0 = global VGA console) */
    int ring;                    /* logical ring class 0..3 (see ringpolicy.h) */
    void *vm;                    /* vm_space_t* of current user image */
    void *vm_old;                /* previous image after exec, freed safely */
    uint64_t page_dir;           /* physical PML4 for CR3 */
    proc_mmap_region_t mmaps[PROC_MMAP_MAX];
    uint32_t mmap_count;
    proc_heap_block_t *heap;
    uint32_t heap_count;
    uint32_t heap_capacity;
    proc_ext_map_region_t *ext_maps;
    uint32_t ext_map_count;
    proc_dma_block_t *dma_blocks;
    uint32_t dma_count;
} process_t;

/* Reset table and create init/shell process pid=1 (ppid=0, pgid=1,
 * RUNNING, task_id=1). Call after sched_init(). */
void proc_init(void);

/* Current process of the running scheduler task (pid=1 fallback). */
int proc_current_pid(void);
int proc_last_exit_status(void);
/* Виртуальный терминал процесса (vt_id; 0 — глобальная VGA-консоль). */
int proc_set_vt(int pid, int vt_id);
int proc_current_vt(void);
void proc_clear_vt(int vt_id);
/* Аргументы текущего/заданного процесса (SYS_GET_ARGS/SYS_SET_PROG_ARGS). */
int proc_set_prog_args(int pid, const char *s);
const char *proc_get_prog_args(int pid);

/* Table inspection. */
int proc_count(void);
const process_t *proc_find(int pid);
/* Find a live user process by basename (case-insensitive, optional leading path). */
int proc_find_by_name(const char *name);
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
/* Неблокирующий wait (WNOHANG): пожинает готового зомби-потомка и
 * возвращает его pid, 0 если готового потомка нет, -1 если подходящих
 * потомков нет. */
int proc_wait_nohang(int parent_pid, int target, int *status_out);
/* Неразрушающая проверка: 1 — есть готовый зомби-потомок, 0 — есть
 * живой подходящий потомок, -1 — подходящих потомков нет. */
int proc_wait_ready(int parent_pid, int target);

/* exit(): mark process ZOMBIE, store exit status, reparent its children
 * to init (pid 1). Returns 0 or -1 for unknown process. */
int proc_exit(int pid, int status);
void proc_exit_current(int status);

/* OOMKiller: проверка нехватки страниц, перевод процессов в фон
 * (понижение приоритета MLFQ) и завершение жертвы с освобождением VM. */
void proc_release_deferred_vms(void);
int proc_oom_check(void);
int proc_oom_background_one(void);
int proc_oom_kill_one(void);
uint32_t proc_oom_kill_count(void);

/* Process groups. */
int proc_getppid(int pid);
int proc_set_ppid(int pid, int ppid);
int proc_is_descendant(int pid, int ancestor);
int proc_setpgid(int caller_pid, int pid, int pgid);
int proc_getpgid(int pid);
int proc_group_count(int pgid);

/* Isolated user ELF processes (kernel only; host stubs return -1/0). */
int proc_spawn_elf(const char *path, unsigned drive);
/* Spawn a child of `parent_pid` (ppid = parent_pid, so the parent can
 * wait for it). Used by SYS_DELTA_SPAWN (TODO 1.8.2). */
int proc_spawn_elf_from(int parent_pid, const char *path, unsigned drive);
/* Spawn a user-space driver ELF and tag it with 1-based usrdrv id (TODO
 * 2.1.2). The tag is installed before the task becomes schedulable. */
int proc_spawn_elf_driver(int parent_pid, const char *path, unsigned drive,
                          int driver_id);
/* Reap a zombie process regardless of its parent. Returns pid, 0 when
 * the process is still alive, or -1 when unknown. */
int proc_reap_pid(int pid, int *status_out);
/* Terminate all processes except keep_pid (best effort for shutdown). */
int proc_shutdown_all(int keep_pid);
/* 1-based usrdrv id of the process, or 0 for an ordinary process. */
int proc_driver_id(int pid);
/* L0/GUI: переименовать текущий процесс (отображается в ps/дереве/заголовке). */
int proc_set_current_name(const char *name);
/* 1 для системного процесса (init, образ из /system, драйвер), который
 * нельзя убить сигналом извне; 0 для пользовательского процесса. */
int proc_is_protected(int pid);
/* Logical ring class of the process (0 kernel, 1 system, 2 service, 3 user). */
int proc_ring(int pid);
/* Spawn a user-space driver ELF with an explicit logical ring class
 * (1 or 2; 0 means classify by path). */
int proc_spawn_elf_driver_ring(int parent_pid, const char *path,
                               unsigned drive, int driver_id, int ring);
/* Boot-time helper: load `path` as the image of process pid 1 (init) and
 * enter it directly on the boot task. Does not return on success; returns
 * -1 on load error. Used to start the user-space shell at boot. */
int proc_start_init_elf(const char *path);
int proc_current_is_user(void);
/* Исключение из ring3: завершить текущий процесс с кодом 128+vector и
 * переключиться прочь (не возвращается на железе). */
void proc_user_fault_current(uint32_t vector, uint32_t err_code, uint64_t cr2);
int proc_user_fork_current(void *syscall_regs);
int proc_user_exec_current(const char *path, unsigned drive,
                           uint64_t *cr3_out, uint64_t *frame_out);
/* Create a user thread in an isolated ELF process; returns thread id >= 1
 * or -1. The initial frame enters `trampoline` with EBX=start, ESI=arg. */
int proc_user_thread_create(int pid, uint32_t start, uint32_t arg,
                            uint32_t trampoline);
/* Map/unmap shared-memory physical pages into a user process PDE1. */
int proc_user_map_shared(int pid, const uint64_t *phys, uint32_t pages,
                         uint32_t *virt_out);
int proc_user_unmap_shared(int pid, uint32_t virt, uint32_t pages);
/* mmap(2)/munmap(2) for the current user process (TODO 1.8.1).
 * `src` is the read-only backing bytes for a file mapping (NULL for
 * MAP_ANONYMOUS); `file_offset` is page-aligned. Returns 0 on success
 * with *addr_out set, -1 on error. */
int proc_user_mmap_current(const void *src, uint32_t src_size,
                           uint32_t file_offset, uint32_t hint,
                           uint32_t length, uint32_t prot, uint32_t flags,
                           uint32_t *addr_out);
int proc_user_munmap_current(uint32_t addr, uint32_t length);
/* Map a physical MMIO range into the current user process (driver only). */
int proc_user_map_phys_current(uint64_t phys, uint32_t length,
                               uint32_t *addr_out);
/* 9.6.4: framebuffer/VRAM mapping for the compositor uses WB (cacheable)
 * PTE attributes instead of MMIO UC: in KVM UC writes made compose
 * hundreds of ms; device registers still use proc_user_map_phys_current. */
int proc_user_map_fb_current(uint64_t phys, uint32_t length,
                             uint32_t *addr_out);
/* Allocate a physically contiguous DMA buffer and map it into the current
 * user process (driver only). Returns 0 on success. */
int proc_user_dma_alloc_current(uint32_t length, uint32_t *virt_out,
                                uint64_t *phys_out);
/* SYS_MEM_ALLOC/FREE/REALLOC: allocate pages in the current user process
 * regular-область (USER_VA_PROG_BASE..USER_VA_LOAD_LIMIT) and map them
 * via vm_user_ensure_page. */
int proc_user_heap_alloc_current(uint32_t size, uint32_t *addr_out);
int proc_user_heap_free_current(uint32_t addr);
int proc_user_heap_realloc_current(uint32_t addr, uint32_t size,
                                   uint32_t *addr_out);

#ifdef PROC_HOST_TEST
void proc_set_host_current(int pid);
#endif

#endif /* KERNEL_PROCESS_H */
