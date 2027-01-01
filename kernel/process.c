/* kernel/process.c — таблица процессов, fork/exec/wait/exit и группы. */

#include "process.h"
#include "sys_fd.h"

#include <stddef.h>

#include "ringpolicy.h"
#include "spinlock.h"

#ifdef PROC_HOST_TEST
#include <stdlib.h>
#define PROC_ARGS_ALLOC malloc
#define PROC_ARGS_FREE free
static int g_host_current_pid = 1;
#else
#define PROC_ARGS_ALLOC kmalloc
#define PROC_ARGS_FREE kfree
#include "sched.h"
#include "vmem.h"
#include "heap.h"
#include "physmem.h"
#include "elf.h"
#include "thread.h"
#include "ipc.h"
#include "syscall.h"
#include "usrdrv.h"
#include "drm.h"
#include "drm_lease.h"
#include "drm_fence.h"
#include "delta_mem.h"
#include "gdt.h"
#include "ringpolicy.h"
#include "exceptions.h"
#include "drivers/filesystem/fs.h"
#include "printk.h"

extern void user_resume_ctx(void);

/* SMP-001: таблица процессов и spawn-пути сериализуются рекурсивным
 * spinlock'ом (порядок: proc -> sched -> vm/heap/physmem). */
static spinlock_t g_proc_lock = SPINLOCK_INIT;

static uint32_t proc_irq_save(void)
{
    return spin_lock_irqsave(&g_proc_lock);
}

static void proc_irq_restore(uint32_t flags)
{
    spin_unlock_irqrestore(&g_proc_lock, flags);
}
#endif

static process_t g_procs[PROC_MAX];
static int g_next_pid = 2;
static int g_last_exit_status;

typedef struct proc_args_node {
    int pid;
    char *args;
    struct proc_args_node *next;
} proc_args_node_t;

static proc_args_node_t *g_prog_args;

static void proc_copy_name(char *dst, const char *src)
{
    unsigned i = 0;

    if (!dst)
        return;
    if (!src)
        src = "";
    while (src[i] && i + 1 < PROC_NAME_MAX) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

#ifndef PROC_HOST_TEST
static int proc_streq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}
#endif

static void proc_args_remove(int pid)
{
    proc_args_node_t **pp = &g_prog_args;
    while (*pp) {
        proc_args_node_t *n = *pp;
        if (n->pid == pid) {
            *pp = n->next;
            if (n->args)
                PROC_ARGS_FREE(n->args);
            PROC_ARGS_FREE(n);
            return;
        }
        pp = &n->next;
    }
}

static void proc_heap_release(process_t *p)
{
    if (!p)
        return;
    if (p->heap) {
        PROC_ARGS_FREE(p->heap);
        p->heap = 0;
    }
    p->heap_count = 0;
    p->heap_capacity = 0;
}

static int proc_heap_reserve(process_t *p, uint32_t need)
{
    uint32_t cap;
    proc_heap_block_t *nb;
    uint32_t i;

    if (!p)
        return -1;
    if (need <= p->heap_capacity)
        return 0;
    cap = p->heap_capacity ? p->heap_capacity : PROC_USER_HEAP_INIT;
    while (cap < need) {
        if (cap > 0x20000000u) {
            cap = need;
            break;
        }
        cap <<= 1;
    }
    nb = (proc_heap_block_t *)PROC_ARGS_ALLOC(
        sizeof(proc_heap_block_t) * cap);
    if (!nb)
        return -1;
    for (i = 0; i < p->heap_count; i++)
        nb[i] = p->heap[i];
    if (p->heap)
        PROC_ARGS_FREE(p->heap);
    p->heap = nb;
    p->heap_capacity = cap;
    return 0;
}

static void proc_clear_slot(process_t *p)
{
    if (p)
        proc_args_remove(p->pid);
#ifndef PROC_HOST_TEST
    /* GFX-011: незавершённый fork/spawn или reap не должен оставлять
     * handles/объекты DeltaMemObject в системном реестре. */
    if (p && p->pid > 0)
        (void)delta_mem_registry_process_exit(p->pid);
#endif
    p->pid = 0;
    p->ppid = 0;
    p->pgid = 0;
    p->state = PROC_STATE_FREE;
    p->exit_code = 0;
    p->task_id = 0;
    p->priority = 0;
    p->name[0] = '\0';
    p->system_prog = 0;
    p->protected_proc = 0;
    p->resources_released = 0;
    p->oom_backgrounded = 0;
    p->init_prog = 0;
    p->entry = 0;
    p->arg = 0;
    p->is_user = 0;
    p->driver_id = 0;
    p->vt_id = 0;
    p->ring = RING_CLASS_USER;
    p->vm = 0;
    p->vm_old = 0;
    p->page_dir = 0;
    for (int i = 0; i < PROC_MMAP_MAX; i++) {
        p->mmaps[i].base = 0;
        p->mmaps[i].pages = 0;
        p->mmaps[i].prot = 0;
    }
    p->mmap_count = 0;
    proc_heap_release(p);
#ifndef PROC_HOST_TEST
    if (p->ext_maps) {
        kfree(p->ext_maps);
        p->ext_maps = 0;
    }
    if (p->dma_blocks) {
        kfree(p->dma_blocks);
        p->dma_blocks = 0;
    }
#else
    p->ext_maps = 0;
    p->dma_blocks = 0;
#endif
    p->ext_map_count = 0;
    p->dma_count = 0;
}

#ifndef PROC_HOST_TEST
static int proc_record_ext_map(process_t *p, uint32_t base, uint32_t pages)
{
    if (!p || pages == 0 || p->ext_map_count >= PROC_EXT_MAP_MAX)
        return -1;
    if (!p->ext_maps) {
        p->ext_maps = (proc_ext_map_region_t *)kmalloc(
            sizeof(proc_ext_map_region_t) * PROC_EXT_MAP_MAX);
        if (!p->ext_maps)
            return -1;
    }
    p->ext_maps[p->ext_map_count].base = base;
    p->ext_maps[p->ext_map_count].pages = pages;
    p->ext_map_count++;
    return 0;
}

static void proc_forget_ext_map(process_t *p, uint32_t base, uint32_t pages)
{
    uint32_t i;

    if (!p || !p->ext_maps || pages == 0)
        return;
    for (i = 0; i < p->ext_map_count; ) {
        uint32_t eb = p->ext_maps[i].base;
        uint32_t ep = p->ext_maps[i].pages;
        uint64_t ee = (uint64_t)eb + (uint64_t)ep * VM_PAGE_SIZE;
        uint64_t re = (uint64_t)base + (uint64_t)pages * VM_PAGE_SIZE;
        if ((uint64_t)base < ee && re > (uint64_t)eb) {
            for (uint32_t j = i; j + 1 < p->ext_map_count; j++)
                p->ext_maps[j] = p->ext_maps[j + 1];
            p->ext_map_count--;
            continue;
        }
        i++;
    }
}

static void proc_release_external_maps(process_t *p, vm_space_t *vm)
{
    uint32_t i;

    if (!p)
        return;
    if (vm && p->ext_maps) {
        for (i = 0; i < p->ext_map_count; i++)
            (void)vm_unmap_range(vm, p->ext_maps[i].base,
                                 p->ext_maps[i].pages);
    }
    p->ext_map_count = 0;
    if (p->dma_blocks) {
        for (i = 0; i < p->dma_count; i++) {
            if (p->dma_blocks[i].phys && p->dma_blocks[i].pages)
                free_pages(p->dma_blocks[i].phys, p->dma_blocks[i].pages);
            p->dma_blocks[i].phys = 0;
            p->dma_blocks[i].pages = 0;
        }
        kfree(p->dma_blocks);
        p->dma_blocks = 0;
    }
    p->dma_count = 0;
    if (p->ext_maps) {
        kfree(p->ext_maps);
        p->ext_maps = 0;
    }
}
#endif

#ifndef PROC_HOST_TEST
typedef struct proc_deferred_vm {
    vm_space_t *vm;
    int owner_task;
} proc_deferred_vm_t;

static proc_deferred_vm_t g_deferred_vms[PROC_MAX];
static spinlock_t g_deferred_lock = SPINLOCK_INIT;

static void proc_defer_vm_destroy(vm_space_t *vm, int owner_task)
{
    uint32_t flags;
    int i;

    if (!vm)
        return;
    flags = spin_lock_irqsave(&g_deferred_lock);
    for (i = 0; i < PROC_MAX; i++) {
        if (!g_deferred_vms[i].vm) {
            g_deferred_vms[i].vm = vm;
            g_deferred_vms[i].owner_task = owner_task;
            spin_unlock_irqrestore(&g_deferred_lock, flags);
            return;
        }
    }
    spin_unlock_irqrestore(&g_deferred_lock, flags);
    /* Очередь переполнена — крайний случай: уничтожаем сразу. */
    vm_space_destroy(vm);
    kfree(vm);
}

void proc_release_deferred_vms(void)
{
    for (;;) {
        vm_space_t *vm = 0;
        uint32_t flags = spin_lock_irqsave(&g_deferred_lock);
        int i, cpu;

        for (i = 0; i < PROC_MAX; i++) {
            int busy = 0;
            if (!g_deferred_vms[i].vm)
                continue;
            for (cpu = 0; cpu < sched_cpu_count(); cpu++) {
                if (sched_cpu_current_id(cpu) ==
                    g_deferred_vms[i].owner_task) {
                    busy = 1;
                    break;
                }
            }
            if (!busy) {
                vm = g_deferred_vms[i].vm;
                g_deferred_vms[i].vm = 0;
                g_deferred_vms[i].owner_task = 0;
                break;
            }
        }
        spin_unlock_irqrestore(&g_deferred_lock, flags);
        if (!vm)
            break;
        vm_space_destroy(vm);
        kfree(vm);
    }
}
#endif

static void proc_release_user_vm_mode(process_t *p, int defer_active, int owner_task)
{
#ifdef PROC_HOST_TEST
    (void)p;
    (void)defer_active;
    (void)owner_task;
#else
    vm_space_t *vm;

    if (!p || p->resources_released)
        return;
    ipc_process_exit(p->pid);
    thread_free_pid(p->pid);
    vm = (vm_space_t *)p->vm;
    proc_release_external_maps(p, vm);
    if (vm) {
        if (defer_active)
            proc_defer_vm_destroy(vm, owner_task);
        else {
            vm_space_destroy(vm);
            kfree(vm);
        }
        p->vm = 0;
    }
    if (p->vm_old) {
        vm_space_destroy((vm_space_t *)p->vm_old);
        kfree(p->vm_old);
        p->vm_old = 0;
    }
    p->is_user = 0;
    p->page_dir = 0;
    p->mmap_count = 0;
    proc_heap_release(p);
    p->resources_released = 1;
#endif
}

static void proc_release_user_vm(process_t *p)
{
    proc_release_user_vm_mode(p, 0, 0);
}

#ifndef PROC_HOST_TEST
static void proc_free_old_vm(process_t *p)
{
    if (!p || !p->is_user || !p->vm_old)
        return;
    vm_space_destroy((vm_space_t *)p->vm_old);
    kfree(p->vm_old);
    p->vm_old = 0;
}
#endif

static process_t *proc_find_mut(int pid)
{
    if (pid <= 0)
        return 0;
    for (int i = 0; i < PROC_MAX; i++) {
        if (g_procs[i].state != PROC_STATE_FREE && g_procs[i].pid == pid)
            return &g_procs[i];
    }
    return 0;
}

int proc_ring(int pid)
{
    process_t *p = proc_find_mut(pid);

    if (!p || p->state == PROC_STATE_FREE)
        return RING_CLASS_USER;
    return p->ring;
}

static int proc_alloc_slot(void)
{
    for (int i = 0; i < PROC_MAX; i++) {
        if (g_procs[i].state == PROC_STATE_FREE)
            return i;
    }
    return -1;
}

static int proc_alloc_pid(void)
{
    for (int tries = 0; tries < PROC_MAX * 2; tries++) {
        int pid = g_next_pid++;
        if (g_next_pid < 2)
            g_next_pid = 2;
        if (pid <= 1) {
            pid = 2;
            g_next_pid = 3;
        }
        if (!proc_find_mut(pid))
            return pid;
    }
    return -1;
}

void proc_init(void)
{
    for (int i = 0; i < PROC_MAX; i++)
        proc_clear_slot(&g_procs[i]);
    g_next_pid = 2;
    g_last_exit_status = 0;
#ifdef PROC_HOST_TEST
    g_host_current_pid = 1;
#endif
    g_procs[0].pid = PROC_PID_INIT;
    g_procs[0].ppid = 0;
    g_procs[0].pgid = PROC_PID_INIT;
    g_procs[0].state = PROC_STATE_RUNNING;
    g_procs[0].exit_code = 0;
    g_procs[0].task_id = 1;
    g_procs[0].priority = 120;
    g_procs[0].vt_id = 0;
    g_procs[0].ring = RING_CLASS_KERNEL;
    proc_copy_name(g_procs[0].name, "init");
}

int proc_set_prog_args(int pid, const char *s)
{
    process_t *p = proc_find_mut(pid);
    proc_args_node_t *n;
    char *copy;
    unsigned len = 0, i;

    if (!p || p->state == PROC_STATE_FREE)
        return -1;
    if (!s)
        s = "";
    while (s[len] && len + 1u < 128u)
        len++;
    if (len == 0u) {
        proc_args_remove(pid);
        return 0;
    }
    for (n = g_prog_args; n; n = n->next)
        if (n->pid == pid)
            break;
    copy = (char *)PROC_ARGS_ALLOC(len + 1u);
    if (!copy)
        return -1;
    for (i = 0; i < len; i++)
        copy[i] = s[i];
    copy[len] = '\0';
    if (!n) {
        n = (proc_args_node_t *)PROC_ARGS_ALLOC(sizeof(*n));
        if (!n) {
            PROC_ARGS_FREE(copy);
            return -1;
        }
        n->pid = pid;
        n->args = 0;
        n->next = g_prog_args;
        g_prog_args = n;
    }
    if (n->args)
        PROC_ARGS_FREE(n->args);
    n->args = copy;
    return 0;
}

const char *proc_get_prog_args(int pid)
{
    proc_args_node_t *n;
    if (pid <= 0)
        return "";
    for (n = g_prog_args; n; n = n->next)
        if (n->pid == pid)
            return n->args ? n->args : "";
    return "";
}

int proc_current_pid(void)
{
#ifdef PROC_HOST_TEST
    return g_host_current_pid;
#else
    int task = sched_current_id();
    int thread_pid = thread_pid_for_task(task);
    if (thread_pid >= 0)
        return thread_pid;
    for (int i = 0; i < PROC_MAX; i++) {
        if (g_procs[i].state != PROC_STATE_FREE &&
            g_procs[i].task_id == task)
            return g_procs[i].pid;
    }
    return PROC_PID_INIT;
#endif
}

int proc_last_exit_status(void)
{
    return g_last_exit_status;
}

int proc_set_vt(int pid, int vt_id)
{
    process_t *p = proc_find_mut(pid);
    if (!p || p->state == PROC_STATE_FREE)
        return -1;
    p->vt_id = vt_id;
    return 0;
}

int proc_current_vt(void)
{
    const process_t *p = proc_find(proc_current_pid());
    return p ? p->vt_id : 0;
}

void proc_clear_vt(int vt_id)
{
    int i;
    if (vt_id <= 0)
        return;
    for (i = 0; i < PROC_MAX; i++) {
        if (g_procs[i].state != PROC_STATE_FREE &&
            g_procs[i].vt_id == vt_id)
            g_procs[i].vt_id = 0;
    }
}

int proc_count(void)
{
    int n = 0;
    for (int i = 0; i < PROC_MAX; i++)
        if (g_procs[i].state != PROC_STATE_FREE)
            n++;
    return n;
}

const process_t *proc_find(int pid)
{
    return proc_find_mut(pid);
}

const process_t *proc_at(int slot)
{
    if (slot < 0 || slot >= PROC_MAX)
        return 0;
    return &g_procs[slot];
}

static int proc_ci_name_eq(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb - 'A' + 'a');
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

int proc_find_by_name(const char *name)
{
    const char *base = name;
    int i;
    if (!name || !*name)
        return 0;
    for (i = 0; name[i]; i++)
        if (name[i] == '/' || name[i] == ':')
            base = name + i + 1;
    if (!*base)
        return 0;
    for (i = 0; i < PROC_MAX; i++) {
        const process_t *p = &g_procs[i];
        if (p->state == PROC_STATE_FREE || p->state == PROC_STATE_ZOMBIE ||
            !p->is_user)
            continue;
        if (proc_ci_name_eq(p->name, base))
            return p->pid;
    }
    return 0;
}

const char *proc_state_name(proc_state_t state)
{
    switch (state) {
    case PROC_STATE_FREE:    return "free";
    case PROC_STATE_READY:   return "ready";
    case PROC_STATE_RUNNING: return "running";
    case PROC_STATE_ZOMBIE:  return "zombie";
    default:                 return "?";
    }
}

int proc_task_id(int pid)
{
    process_t *p = proc_find_mut(pid);
    if (!p)
        return -1;
    return p->task_id;
}

int proc_bind_task(int pid, int task_id)
{
    process_t *p = proc_find_mut(pid);
    if (!p || task_id < 0)
        return -1;
    p->task_id = task_id;
    return 0;
}

static int proc_fork_impl(int parent_pid, int inherit_memory)
{
    process_t *parent = proc_find_mut(parent_pid);
    process_t *child;
    int slot;
    int pid;

    if (!parent || parent->state == PROC_STATE_FREE ||
        parent->state == PROC_STATE_ZOMBIE)
        return -1;
    slot = proc_alloc_slot();
    if (slot < 0)
        return -1;
    pid = proc_alloc_pid();
    if (pid < 0)
        return -1;
    child = &g_procs[slot];
    child->pid = pid;
    child->ppid = parent->pid;
    child->pgid = parent->pgid;
    child->state = PROC_STATE_READY;
    child->exit_code = 0;
    child->task_id = 0;
    child->priority = parent->priority;
    proc_copy_name(child->name, parent->name);
    child->system_prog = parent->system_prog;
    /* Наследование параметров: потомок защищённого процесса также защищён. */
    child->protected_proc = (parent->protected_proc ||
        parent->pid == PROC_PID_INIT || parent->driver_id > 0 ||
        (parent->system_prog && parent->ppid == PROC_PID_INIT)) ? 1u : 0u;
    child->resources_released = 0;
    child->oom_backgrounded = 0;
    child->init_prog = parent->init_prog;
    child->entry = parent->entry;
    child->arg = parent->arg;
    child->is_user = 0;
    child->driver_id = 0;
    child->vt_id = parent->vt_id;
    child->ring = parent->ring;
    /* Память потомка всегда начинается с чистого адресного пространства.
     * Для обычного fork клиентские регионы копируются отдельно (eager,
     * приватные страницы); spawn/exec получают новую VM без метаданных
     * родителя. Ни vm, ни page_dir, ни внешние маппинги не наследуются. */
    child->vm = 0;
    child->vm_old = 0;
    child->page_dir = 0;
    child->ext_maps = 0;
    child->ext_map_count = 0;
    child->dma_blocks = 0;
    child->dma_count = 0;
    child->mmap_count = 0;
    proc_heap_release(child);
    for (int i = 0; i < PROC_MMAP_MAX; i++) {
        child->mmaps[i].base = 0;
        child->mmaps[i].pages = 0;
        child->mmaps[i].prot = 0;
    }
    if (inherit_memory) {
        child->mmap_count = parent->mmap_count;
        for (int i = 0; i < PROC_MMAP_MAX; i++)
            child->mmaps[i] = parent->mmaps[i];
        if (parent->heap_count) {
            if (proc_heap_reserve(child, parent->heap_count) != 0) {
                proc_clear_slot(child);
                return -1;
            }
            for (uint32_t i = 0; i < parent->heap_count; i++)
                child->heap[i] = parent->heap[i];
            child->heap_count = parent->heap_count;
        }
    }
    if (proc_set_prog_args(pid, proc_get_prog_args(parent_pid)) != 0) {
        proc_clear_slot(child);
        return -1;
    }
#ifndef PROC_HOST_TEST
    /* GFX-011: обычный fork наследует handles и shared mappings;
     * spawn/exec (inherit_memory=0) стартует с пустой таблицей. */
    if (inherit_memory &&
        delta_mem_registry_fork(parent_pid, pid) != DMEM_OK) {
        proc_clear_slot(child);
        return -1;
    }
#endif
    return pid;
}

int proc_fork(int parent_pid)
{
    return proc_fork_impl(parent_pid, 1);
}

int proc_exec(int pid, const char *name, proc_entry_t entry, void *arg)
{
    process_t *p = proc_find_mut(pid);

    if (!p || p->state != PROC_STATE_READY || p->task_id != 0)
        return -1;
    if (!name || !entry)
        return -1;
    proc_copy_name(p->name, name);
    p->entry = entry;
    p->arg = arg;
    p->exit_code = 0;
    return 0;
}

int proc_exit(int pid, int status)
{
    process_t *p = proc_find_mut(pid);
#ifndef PROC_HOST_TEST
    int parent_pid;
#endif

    if (!p || p->state == PROC_STATE_FREE)
        return -1;
    if (p->state == PROC_STATE_ZOMBIE)
        return 0;
#ifndef PROC_HOST_TEST
    parent_pid = p->ppid;
#endif
    p->exit_code = status;
    for (int i = 0; i < PROC_MAX; i++) {
        if (g_procs[i].state != PROC_STATE_FREE &&
            g_procs[i].pid != pid && g_procs[i].ppid == pid)
            g_procs[i].ppid = PROC_PID_INIT;
    }
    /* Очистка может уступать планировщику (DRM RPC), поэтому процесс
     * остаётся RUNNING до её завершения: иначе родитель отчитает зомби
     * раньше времени и proc_current_pid() сломается посреди очистки. */
#ifndef PROC_HOST_TEST
    sys_fd_cleanup_pid(pid);
    usrdrv_on_process_exit(pid, status);
    /* 10.1.2: освобождаем объекты/импорты/маппинги DeltaMemObject до
     * отзыва DRM lease и очистки пользовательской VM. */
    (void)delta_mem_registry_process_exit(pid);
    drm_map_release_pid(pid);
    drm_lease_on_process_exit(pid);
    drm_fence_release_pid(pid);
    ipc_mail_notify_process_exit(pid, status);
    klog_print(KLOG_INFO, "[prog] pid=%d exit name=%s status=%d\n",
               p->pid, p->name, status);
#endif
    /* Освобождаем VM/DMA/heap сразу при закрытии, не дожидаясь wait/reap.
     * Активную VM задачи (текущей или исполняемой на другом CPU) разрушаем
     * только после переключения CR3. */
    {
        int active = (pid == proc_current_pid());
        int owner_task = p->task_id;
#ifndef PROC_HOST_TEST
        if (owner_task > 0) {
            int cpu_count = sched_cpu_count();
            for (int cpu = 0; cpu < cpu_count; cpu++) {
                if (sched_cpu_current_id(cpu) == owner_task) {
                    active = 1;
                    break;
                }
            }
        }
#endif
        proc_release_user_vm_mode(p, active, owner_task);
    }
    p->state = PROC_STATE_ZOMBIE;
    p->task_id = 0; /* scheduler slot is free to reuse; zombie keeps pid only */
#ifndef PROC_HOST_TEST
    sched_wake_proc(parent_pid);
#endif
    return 0;
}

int proc_wait_ready(int parent_pid, int target)
{
    process_t *parent = proc_find_mut(parent_pid);
    int live = 0;

    if (!parent || parent->state == PROC_STATE_FREE)
        return -1;
    for (int i = 0; i < PROC_MAX; i++) {
        process_t *p = &g_procs[i];
        int matches;
        if (p->state == PROC_STATE_FREE || p->ppid != parent_pid)
            continue;
        if (target > 0)
            matches = (p->pid == target);
        else if (target < 0)
            matches = (p->pgid == -target);
        else
            matches = 1;
        if (!matches)
            continue;
        if (p->state == PROC_STATE_ZOMBIE)
            return 1;
        live = 1;
    }
    return live ? 0 : -1;
}

void proc_exit_current(int status)
{
    int pid = proc_current_pid();

    if (pid > PROC_PID_INIT) {
        if (proc_exit(pid, status) != 0)
            g_last_exit_status = status;
    } else {
        g_last_exit_status = status;
    }
}

int proc_wait(int parent_pid, int target, int *status_out)
{
    process_t *parent = proc_find_mut(parent_pid);

    if (!parent || parent->state == PROC_STATE_FREE)
        return -1;
    for (int i = 0; i < PROC_MAX; i++) {
        process_t *p = &g_procs[i];
        int matches;
        if (p->state == PROC_STATE_FREE || p->ppid != parent_pid)
            continue;
        if (target > 0)
            matches = (p->pid == target);
        else if (target < 0)
            matches = (p->pgid == -target);
        else
            matches = 1;
        if (!matches)
            continue;
        if (p->state == PROC_STATE_ZOMBIE) {
            int cpid = p->pid;
            if (status_out)
                *status_out = p->exit_code;
            proc_release_user_vm(p);
            proc_clear_slot(p);
            return cpid;
        }
        if (target > 0)
            return 0;
        /* Any matching live child means wait would block. */
        int live = 0;
        for (int j = i; j < PROC_MAX; j++) {
            process_t *q = &g_procs[j];
            if (q->state == PROC_STATE_FREE || q->ppid != parent_pid)
                continue;
            if (target < 0 && q->pgid != -target)
                continue;
            if (q->state == PROC_STATE_ZOMBIE) {
                int cpid = q->pid;
                if (status_out)
                    *status_out = q->exit_code;
                proc_release_user_vm(q);
                proc_clear_slot(q);
                return cpid;
            }
            live = 1;
        }
        return live ? 0 : -1;
    }
    return -1;
}

int proc_wait_nohang(int parent_pid, int target, int *status_out)
{
    process_t *parent = proc_find_mut(parent_pid);
    int live = 0;

    if (!parent || parent->state == PROC_STATE_FREE)
        return -1;
    for (int i = 0; i < PROC_MAX; i++) {
        process_t *p = &g_procs[i];
        int matches;
        if (p->state == PROC_STATE_FREE || p->ppid != parent_pid)
            continue;
        if (target > 0)
            matches = (p->pid == target);
        else if (target < 0)
            matches = (p->pgid == -target);
        else
            matches = 1;
        if (!matches)
            continue;
        if (p->state == PROC_STATE_ZOMBIE) {
            int cpid = p->pid;
            if (status_out)
                *status_out = p->exit_code;
            proc_release_user_vm(p);
            proc_clear_slot(p);
            return cpid;
        }
        live = 1;
    }
    return live ? 0 : -1;
}

int proc_getppid(int pid)
{
    process_t *p = proc_find_mut(pid);
    if (!p)
        return -1;
    return p->ppid;
}

int proc_set_ppid(int pid, int ppid)
{
    process_t *p = proc_find_mut(pid);
    process_t *np = proc_find_mut(ppid);

    if (!p || !np || p->state == PROC_STATE_FREE ||
        np->state == PROC_STATE_FREE)
        return -1;
    p->ppid = ppid;
    return 0;
}

int proc_is_descendant(int pid, int ancestor)
{
    int cur = pid;
    unsigned depth = 0;

    if (pid <= 0 || ancestor <= 0)
        return 0;
    while (cur > 0 && depth++ < 64u) {
        if (cur == ancestor)
            return 1;
        cur = proc_getppid(cur);
        if (cur <= 1)
            return cur == ancestor;
    }
    return 0;
}

int proc_group_count(int pgid)
{
    int count = 0;

    if (pgid <= 0)
        return 0;
    for (int i = 0; i < PROC_MAX; i++) {
        if (g_procs[i].state != PROC_STATE_FREE &&
            g_procs[i].pgid == pgid)
            count++;
    }
    return count;
}

int proc_setpgid(int caller_pid, int pid, int pgid)
{
    process_t *caller = proc_find_mut(caller_pid);
    process_t *target;
    int pg_exists;

    if (!caller || caller->state == PROC_STATE_FREE ||
        caller->state == PROC_STATE_ZOMBIE)
        return -1;
    if (pid == 0)
        pid = caller_pid;
    target = proc_find_mut(pid);
    if (!target || target->state == PROC_STATE_FREE ||
        target->state == PROC_STATE_ZOMBIE)
        return -1;
    if (target->pid != caller_pid && target->ppid != caller_pid)
        return -1;
    if (pgid == 0)
        pgid = target->pid;
    if (pgid < 0)
        return -1;
    pg_exists = (pgid == target->pid);
    if (!pg_exists) {
        process_t *leader = proc_find_mut(pgid);
        if (leader && leader->state != PROC_STATE_FREE)
            pg_exists = 1;
        if (proc_group_count(pgid) > 0)
            pg_exists = 1;
    }
    if (!pg_exists)
        return -1;
    target->pgid = pgid;
    return 0;
}

int proc_getpgid(int pid)
{
    process_t *p = proc_find_mut(pid);

    if (!p || p->state == PROC_STATE_FREE)
        return -1;
    return p->pgid;
}

#ifdef PROC_HOST_TEST
int proc_spawn_elf(const char *path, unsigned drive)
{
    (void)path;
    (void)drive;
    return -1;
}

int proc_spawn_elf_from(int parent_pid, const char *path, unsigned drive)
{
    (void)parent_pid;
    (void)path;
    (void)drive;
    return -1;
}

int proc_spawn_elf_driver_ring(int parent_pid, const char *path,
                               unsigned drive, int driver_id, int ring)
{
    (void)parent_pid;
    (void)path;
    (void)drive;
    (void)driver_id;
    (void)ring;
    return -1;
}

int proc_spawn_elf_driver(int parent_pid, const char *path, unsigned drive,
                          int driver_id)
{
    (void)parent_pid;
    (void)path;
    (void)drive;
    (void)driver_id;
    return -1;
}

int proc_reap_pid(int pid, int *status_out)
{
    (void)pid;
    (void)status_out;
    return -1;
}

int proc_driver_id(int pid)
{
    process_t *p = proc_find_mut(pid);

    if (!p || p->state == PROC_STATE_FREE)
        return 0;
    return p->driver_id;
}

int proc_is_protected(int pid)
{
    process_t *p = proc_find_mut(pid);

    if (!p || p->state == PROC_STATE_FREE)
        return 0;
    if (p->pid == PROC_PID_INIT)
        return 1;
    if (p->protected_proc)
        return 1;
    if (p->driver_id > 0)
        return 1;
    /* Системные сервисы, запущенные напрямую от init (delta-driver,
     * meteorit-wm/meteoritd, log_system и т.п.). */
    if (p->system_prog && p->ppid == PROC_PID_INIT)
        return 1;
    return 0;
}

int proc_set_current_name(const char *name)
{
    process_t *p = proc_find_mut(proc_current_pid());

    if (!p || !name || !name[0])
        return -1;
    proc_copy_name(p->name, name);
    return 0;
}

int proc_start_init_elf(const char *path)
{
    (void)path;
    return -1;
}

int proc_current_is_user(void)
{
    return 0;
}

int proc_user_fork_current(void *syscall_regs)
{
    (void)syscall_regs;
    return -1;
}

int proc_user_exec_current(const char *path, unsigned drive,
                           uint64_t *cr3_out, uint64_t *frame_out)
{
    (void)path;
    (void)drive;
    (void)cr3_out;
    (void)frame_out;
    return -1;
}

int proc_user_thread_create(int pid, uint32_t start, uint32_t arg,
                            uint32_t trampoline)
{
    (void)pid;
    (void)start;
    (void)arg;
    (void)trampoline;
    return -1;
}

int proc_user_map_shared(int pid, const uint64_t *phys, uint32_t pages,
                         uint32_t *virt_out)
{
    (void)pid;
    (void)phys;
    (void)pages;
    (void)virt_out;
    return -1;
}

int proc_user_unmap_shared(int pid, uint32_t virt, uint32_t pages)
{
    (void)pid;
    (void)virt;
    (void)pages;
    return -1;
}

int proc_user_map_phys_current(uint64_t phys, uint32_t length,
                               uint32_t *addr_out)
{
    (void)phys;
    (void)length;
    (void)addr_out;
    return -1;
}

int proc_user_map_fb_current(uint64_t phys, uint32_t length,
                             uint32_t *addr_out)
{
    (void)phys;
    (void)length;
    (void)addr_out;
    return -1;
}

int proc_user_dma_alloc_current(uint32_t length, uint32_t *virt_out,
                                uint64_t *phys_out)
{
    (void)length;
    (void)virt_out;
    (void)phys_out;
    return -1;
}

int proc_user_heap_alloc_current(uint32_t size, uint32_t *addr_out)
{
    (void)size;
    (void)addr_out;
    return -1;
}

int proc_user_heap_free_current(uint32_t addr)
{
    (void)addr;
    return -1;
}

int proc_user_heap_realloc_current(uint32_t addr, uint32_t size,
                                   uint32_t *addr_out)
{
    (void)addr;
    (void)size;
    (void)addr_out;
    return -1;
}

void proc_set_host_current(int pid)
{
    g_host_current_pid = pid;
}

void proc_user_fault_current(uint32_t vector, uint32_t err_code, uint64_t cr2)
{
    (void)vector;
    (void)err_code;
    (void)cr2;
}

void proc_release_deferred_vms(void)
{
}

int proc_oom_check(void)
{
    return 0;
}

int proc_oom_background_one(void)
{
    return -1;
}

int proc_oom_kill_one(void)
{
    return -1;
}

uint32_t proc_oom_kill_count(void)
{
    return 0;
}
#else

/* Layout must match user_resume_ctx in kernel/sched_asm.S. */
typedef struct user_fork_ctx {
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rbp;
    uint64_t rbx;
    uint64_t rdx;
    uint64_t rcx;
    uint64_t rax;
    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r11;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t rip;
    uint64_t rflags;
    uint64_t rsp;
} user_fork_ctx_t;

static int proc_path_is_system(const char *path);

static int proc_name_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

/* L1.5: композитор и GPU-драйверы получают приоритет выше обычных задач
 * (меньший номер — выше в MLFQ), фоновые задачи остаются на дефолтном.
 * Возвращает -1, если путь не входит в политику. */
static int proc_path_priority(const char *path, int driver_id)
{
    const char *base = path ? path : "";
    const char *q;
    for (q = base; *q; q++)
        if (*q == '/' || *q == ':')
            base = q + 1;
    if (driver_id > 0)
        return SCHED_PRIO_DEFAULT - 10;
    if (proc_name_eq(base, "meteorit-wm.elf") ||
        proc_name_eq(base, "meteorit-compositor.elf") ||
        proc_name_eq(base, "meteorit-audio.elf") ||
        proc_name_eq(base, "meteoritd.elf"))
        return SCHED_PRIO_DEFAULT - 20;
    /* L1.5: фоновые анимации (демо-кубы и т.п.) уступают интерактивным
     * задачам и композитору — понижаем их эффективный приоритет MLFQ. */
    if (proc_name_eq(base, "windows_gl_cube.elf") ||
        proc_name_eq(base, "meteorit_bench.elf"))
        return SCHED_PRIO_DEFAULT + 10;
    if (proc_name_eq(base, "vboxvideo.drv") ||
        proc_name_eq(base, "qemu-vga.drv") ||
        proc_name_eq(base, "stdvga.drv") ||
        proc_name_eq(base, "drm-kms.drv") ||
        proc_name_eq(base, "virtio-gpu.drv"))
        return SCHED_PRIO_DEFAULT - 10;
    return -1;
}

static void proc_set_name_from_path(process_t *p, const char *path)
{
    const char *base = path ? path : "user";
    const char *q;
    for (q = base; *q; q++)
        if (*q == '/' || *q == ':')
            base = q + 1;
    proc_copy_name(p->name, base);
    p->system_prog = proc_path_is_system(path) ? 1u : 0u;
}

static int proc_path_is_system(const char *path)
{
    const char *p = path ? path : "";

    while (*p) {
        if (p[0] == '/' && p[1] == 's' && p[2] == 'y' && p[3] == 's' &&
            p[4] == 't' && p[5] == 'e' && p[6] == 'm' && p[7] == '/')
            return 1;
        p++;
    }
    return 0;
}

static void proc_fill_user_frame(uint64_t *frame, uint64_t entry, uint64_t arg)
{
    unsigned i;

    for (i = 0; i < 23; i++)
        frame[i] = 0;
    frame[0] = arg;                    /* RDI: drive argument for delta_main */
    frame[18] = entry;                 /* RIP */
    frame[19] = GDT_SEL_USER_CS;       /* CS: ring3 */
    frame[20] = 0x202u;                /* RFLAGS: IF=1 */
    frame[21] = USER_VA_STACK_TOP;     /* RSP */
    frame[22] = GDT_SEL_USER_SS;       /* SS: ring3 */
}

/* Copy only the parent's private user pages into a fresh address space.
 * Supervisor/kernel mappings and explicit external/shared mappings
 * (MMIO/framebuffer/IPC/DMA, VM_PAGE_NO_REF) are skipped: a new process
 * must not alias kernel frames or steal parent-owned memory. Every copied
 * page gets a fresh private physical frame. */
static int proc_clone_user_space(const vm_space_t *parent, vm_space_t *child)
{
    uint32_t va;

    if (vm_user_space_create(child) != VM_OK)
        return -1;
    for (va = USER_VA_PROG_BASE; va < USER_VA_END; va += VM_PAGE_SIZE) {
        uint64_t pphys = 0, cphys = 0;
        uint8_t *src, *dst;
        unsigned i;

        uint32_t pflags = 0;
        if (!vm_translate(parent, va, &pphys, &pflags))
            continue;
        if (!(pflags & VM_PAGE_USER))
            continue; /* ядровое/служебное отображение в окне процесса */
        if (vm_user_page_shared(parent, va))
            continue; /* внешний/разделяемый ресурс, не приватная память */
        pflags &= VM_PAGE_WRITABLE | VM_PAGE_USER | VM_PAGE_PWT |
                  VM_PAGE_PCD | VM_PAGE_PAT | VM_PAGE_NX;
        if (vm_user_alloc_page(child, va,
                               (pflags | VM_PAGE_USER) & ~VM_PAGE_NO_REF,
                               &cphys) != VM_OK)
            return -1;
        src = (uint8_t *)(uintptr_t)(pphys & VM_PAGE_MASK);
        dst = (uint8_t *)(uintptr_t)(cphys & VM_PAGE_MASK);
        for (i = 0; i < VM_PAGE_SIZE; i++)
            dst[i] = src[i];
    }
    return 0;
}

static int proc_prepare_fork_space(vm_space_t *space,
                                   const struct syscall_regs *regs,
                                   uint64_t *frame_out)
{
    const uint64_t *raw = (const uint64_t *)(const void *)regs;
    uint64_t phys = 0; uint32_t flags = 0;
    uint8_t *page;
    user_fork_ctx_t *ctx;
    unsigned i;

    if (!space || !regs || !frame_out)
        return -1;
    if (!vm_translate(space, USER_VA_CTX_PAGE, &phys, &flags) ||
        !(flags & VM_PAGE_WRITABLE))
        return -1;
    page = (uint8_t *)(uintptr_t)(phys & VM_PAGE_MASK);
    for (i = 0; i < VM_PAGE_SIZE; i++)
        page[i] = 0;

    /* Initial scheduler frame: enter user_resume_ctx in ring0 with RDI =
     * fork context. R13 (kernel stack top) is patched by sched.c; the
     * frame itself is copied into supervisor-only scheduler storage. */
    for (i = 0; i < 23; i++)
        frame_out[i] = 0;
    frame_out[0] = USER_VA_CTX_PAGE + 0x100u;
    frame_out[18] = (uint64_t)(uintptr_t)user_resume_ctx;
    frame_out[19] = GDT_SEL_RING0_CODE;
    frame_out[20] = 0x002u; /* IF=0 until user_resume_ctx irets to ring3 */
    frame_out[22] = GDT_SEL_RING0_DATA;

    ctx = (user_fork_ctx_t *)(void *)(page + 0x100u);
    ctx->rdi = regs->edi;
    ctx->rsi = regs->esi;
    ctx->rbp = regs->ebp;
    ctx->rbx = regs->ebx;
    ctx->rdx = regs->edx;
    ctx->rcx = regs->ecx;
    ctx->rax = 0; /* fork() returns 0 in the child */
    ctx->r8 = raw[8];
    ctx->r9 = raw[9];
    ctx->r10 = raw[10];
    ctx->r11 = raw[11];
    ctx->r12 = raw[12];
    ctx->r13 = raw[13];
    ctx->r14 = raw[14];
    ctx->r15 = raw[15];
    ctx->rip = raw[16];
    ctx->rflags = raw[18];
    ctx->rsp = raw[19];
    return 0;
}

static int proc_spawn_elf_common_locked(int parent_pid, const char *path,
                                        unsigned drive, int driver_id,
                                        int ring_override)
{
    int pid;
    process_t *p;
    vm_space_t *vm;
    uint64_t entry = 0;
    uint64_t user_frame[23];
    uint32_t flags;
    int tid;
    int main_tid;
    int child_ring;
    int parent_ring;

    if (!path || !*path || !vmem_paging_enabled() || parent_pid <= 0 ||
        driver_id < 0)
        return -1;
    if (!proc_find_mut(parent_pid))
        return -1;
    child_ring = ring_override >= 0 ? ring_override
                                    : ringpolicy_classify_path(path);
    if (child_ring < RING_CLASS_KERNEL || child_ring > RING_CLASS_MAX)
        child_ring = RING_CLASS_USER;
    parent_ring = RING_CLASS_KERNEL;
    {
        const process_t *parent = proc_find(parent_pid);
        if (parent && parent->is_user)
            parent_ring = parent->ring;
    }
    /* Процесс не может повысить класс относительно родителя: exec/spawn
     * из ring3 в системный образ остаётся ring3. */
    if (child_ring < parent_ring)
        child_ring = parent_ring;
    {
        uint32_t fsize = 0;
        int is_dir = 0;
        if (!fs_stat_path(path, &fsize, &is_dir) || is_dir) {
            klog_print(KLOG_WARNING, "[spawn] stat failed path=%s free=%u\n",
                       path, (unsigned)physmem_free_pages());
            return -1;
        }
    }
    pid = proc_fork_impl(parent_pid, 0);
    if (pid <= 0) {
        klog_print(KLOG_WARNING, "[spawn] fork failed pid=%d free=%u\n",
                   (int)pid, (unsigned)physmem_free_pages());
        return -1;
    }
    p = proc_find_mut(pid);
    if (!p) {
        klog_print(KLOG_WARNING, "[spawn] slot lost pid=%d\n", pid);
        return -1;
    }
    p->mmap_count = 0;
    p->heap_count = 0;
    vm = (vm_space_t *)kmalloc(sizeof(vm_space_t));
    if (!vm) {
        klog_print(KLOG_WARNING, "[spawn] kmalloc vm failed free=%u\n",
                   (unsigned)physmem_free_pages());
        proc_clear_slot(p);
        return -1;
    }
    if (vm_user_space_create(vm) != VM_OK) {
        klog_print(KLOG_WARNING, "[spawn] vm_space_create failed free=%u\n",
                   (unsigned)physmem_free_pages());
        kfree(vm);
        proc_clear_slot(p);
        return -1;
    }
    if (elf_load_into_space(path, vm, &entry) != 0) {
        klog_print(KLOG_WARNING, "[spawn] elf load failed path=%s free=%u\n",
                   path, (unsigned)physmem_free_pages());
        vm_space_destroy(vm);
        kfree(vm);
        proc_clear_slot(p);
        return -1;
    }
    proc_fill_user_frame(user_frame, entry, drive);
    proc_set_name_from_path(p, path);
    {
        int prio = proc_path_priority(path, driver_id);
        if (prio >= 0)
            p->priority = prio;
    }
    p->entry = 0;
    p->arg = 0;
    main_tid = thread_alloc_user(pid, p->name, 1, 1);
    if (main_tid < 0) {
        klog_print(KLOG_WARNING, "[spawn] thread_alloc_user failed pid=%d free=%u\n",
                   pid, (unsigned)physmem_free_pages());
        vm_space_destroy(vm);
        kfree(vm);
        proc_clear_slot(p);
        return -1;
    }
    flags = proc_irq_save();
    tid = sched_create_user_task(p->name, user_frame, vm,
                                 vm->pd_phys, p->priority);
    if (tid < 0) {
        proc_irq_restore(flags);
        klog_print(KLOG_WARNING, "[spawn] sched_create_user_task failed pid=%d free=%u\n",
                   pid, (unsigned)physmem_free_pages());
        thread_free(main_tid);
        vm_space_destroy(vm);
        kfree(vm);
        proc_clear_slot(p);
        return -1;
    }
    (void)thread_set_task_stack(main_tid, tid, 0, 0);
    p->task_id = tid;
    p->is_user = 1;
    p->driver_id = driver_id;
    p->ring = child_ring;
    p->vm = vm;
    p->page_dir = vm->pd_phys;
    p->state = PROC_STATE_READY;
    (void)sys_fd_fork(parent_pid, pid);
    proc_irq_restore(flags);
    klog_print(KLOG_INFO, "[prog] pid=%d start %s ring=%d (%s)\n",
               pid, path, p->ring, ringpolicy_name(p->ring));
    return pid;
}

/* ELF scratch-буфер и RPC внешней ФС не допускают одновременный spawn из
 * разных задач: один загрузчик должен пройти stat/load/fork целиком. */
static volatile int g_spawn_lock;

static int proc_spawn_elf_common(int parent_pid, const char *path,
                                 unsigned drive, int driver_id, int ring_override)
{
    int pid;
    while (__sync_lock_test_and_set(&g_spawn_lock, 1) != 0)
        sched_yield();
    pid = proc_spawn_elf_common_locked(parent_pid, path, drive,
                                       driver_id, ring_override);
    __sync_lock_release(&g_spawn_lock);
    return pid;
}

int proc_spawn_elf_from(int parent_pid, const char *path, unsigned drive)
{
    return proc_spawn_elf_common(parent_pid, path, drive, 0, -1);
}

int proc_spawn_elf_driver_ring(int parent_pid, const char *path,
                               unsigned drive, int driver_id, int ring)
{
    if (driver_id <= 0)
        return -1;
    return proc_spawn_elf_common(parent_pid, path, drive, driver_id, ring);
}

int proc_spawn_elf_driver(int parent_pid, const char *path, unsigned drive,
                          int driver_id)
{
    return proc_spawn_elf_driver_ring(parent_pid, path, drive, driver_id, -1);
}

int proc_spawn_elf(const char *path, unsigned drive)
{
    return proc_spawn_elf_from(PROC_PID_INIT, path, drive);
}

int proc_reap_pid(int pid, int *status_out)
{
    process_t *p = proc_find_mut(pid);

    if (!p)
        return -1;
    if (p->state != PROC_STATE_ZOMBIE)
        return 0;
    if (status_out)
        *status_out = p->exit_code;
    proc_release_user_vm(p);
    proc_clear_slot(p);
    return pid;
}

int proc_shutdown_all(int keep_pid)
{
    int count = 0;
    int i;

    if (keep_pid <= 0)
        keep_pid = proc_current_pid();
    for (i = 0; i < PROC_MAX; i++) {
        process_t *p = &g_procs[i];
        int pid, task_id, status = 0;
        if (p->state == PROC_STATE_FREE || p->pid <= 0)
            continue;
        pid = p->pid;
        if (pid == keep_pid)
            continue;
        task_id = p->task_id;
        if (task_id > 0)
            (void)sched_terminate_task(task_id);
        /* При выключении не выполняем тяжёлый proc_exit/proc_reap_pid:
         * RPC к выгружаемым DRM-драйверам и разрушение чужих VM в
         * syscall-контексте приводили к kernel panic. Машина сейчас
         * уйдёт в S5/halt, поэтому слот просто освобождаем. */
        (void)status;
        proc_clear_slot(p);
        count++;
    }
    return count;
}

static uint32_t g_oom_kills;
static uint32_t g_oom_backgrounds;

static uint32_t proc_oom_score(const process_t *p)
{
    uint32_t pages = 0;

    if (!p)
        return 0;
    for (uint32_t i = 0; i < p->mmap_count && i < PROC_MMAP_MAX; i++)
        pages += p->mmaps[i].pages;
    if (p->heap) {
        for (uint32_t i = 0; i < p->heap_count; i++)
            pages += p->heap[i].pages;
    }
    if (p->dma_blocks) {
        for (uint32_t i = 0; i < p->dma_count && i < PROC_DMA_MAX; i++)
            pages += p->dma_blocks[i].pages;
    }
    if (p->ext_maps) {
        for (uint32_t i = 0; i < p->ext_map_count && i < PROC_EXT_MAP_MAX; i++)
            pages += p->ext_maps[i].pages;
    }
    return pages;
}

static int proc_oom_candidate(const process_t *p, int not_backgrounded)
{
    if (!p || p->state == PROC_STATE_FREE || p->state == PROC_STATE_ZOMBIE)
        return 0;
    if (p->pid <= PROC_PID_INIT || !p->is_user)
        return 0;
    if (p->protected_proc || p->system_prog || p->driver_id > 0)
        return 0;
    if (p->pid == proc_current_pid())
        return 0;
    if (not_backgrounded && p->oom_backgrounded)
        return 0;
    return 1;
}

static int proc_oom_pick_victim(int not_backgrounded)
{
    int best = -1;
    uint32_t best_score = 0;
    int best_prio = -1;

    for (int i = 0; i < PROC_MAX; i++) {
        process_t *p = &g_procs[i];
        uint32_t score;
        if (!proc_oom_candidate(p, not_backgrounded))
            continue;
        score = proc_oom_score(p);
        if (best < 0 || score > best_score ||
            (score == best_score && p->priority > best_prio)) {
            best = i;
            best_score = score;
            best_prio = p->priority;
        }
    }
    return best;
}

static int proc_oom_background_current(void)
{
    process_t *p = proc_find_mut(proc_current_pid());

    if (!p || !p->is_user || p->protected_proc || p->oom_backgrounded ||
        p->driver_id > 0 || p->pid <= PROC_PID_INIT)
        return -1;
    p->oom_backgrounded = 1;
    if (p->task_id > 0)
        (void)sched_set_priority(p->task_id, SCHED_PRIO_MAX);
    else
        p->priority = SCHED_PRIO_MAX;
    g_oom_backgrounds++;
    klog_print(KLOG_WARNING,
               "[oom] background pid=%d name=%s pages=%u free=%u\n",
               p->pid, p->name, (unsigned)proc_oom_score(p),
               (unsigned)physmem_free_pages());
    return p->pid;
}

int proc_oom_background_one(void)
{
    int idx = proc_oom_pick_victim(1);
    process_t *p;

    if (idx < 0)
        return -1;
    p = &g_procs[idx];
    p->oom_backgrounded = 1;
    if (p->task_id > 0)
        (void)sched_set_priority(p->task_id, SCHED_PRIO_MAX);
    else
        p->priority = SCHED_PRIO_MAX;
    g_oom_backgrounds++;
    klog_print(KLOG_WARNING,
               "[oom] background pid=%d name=%s pages=%u free=%u\n",
               p->pid, p->name, (unsigned)proc_oom_score(p),
               (unsigned)physmem_free_pages());
    return p->pid;
}

int proc_oom_kill_one(void)
{
    int idx = proc_oom_pick_victim(0);
    process_t *p;
    char name[PROC_NAME_MAX];
    int pid, task_id;
    uint32_t pages;

    if (idx < 0)
        return -1;
    p = &g_procs[idx];
    pid = p->pid;
    task_id = p->task_id;
    pages = proc_oom_score(p);
    proc_copy_name(name, p->name);
    if (task_id > 0 && sched_terminate_task(task_id) != 0)
        return -1;
    (void)proc_exit(pid, 128 + 9);
    g_oom_kills++;
    klog_print(KLOG_WARNING,
               "[oom] killed pid=%d name=%s pages=%u free=%u\n",
               pid, name, (unsigned)pages,
               (unsigned)physmem_free_pages());
    return pid;
}

int proc_oom_check(void)
{
    uint32_t total, free_pages, low, critical;
    int r;

    proc_release_deferred_vms();
    total = physmem_usable_pages();
    if (total == 0)
        return 0;
    free_pages = physmem_free_pages();
    low = total / 32u;
    if (low < 64u)
        low = 64u;
    if (free_pages >= low)
        return 0;
    critical = low / 4u;
    if (critical < 16u)
        critical = 16u;
    if (free_pages < critical) {
        r = proc_oom_kill_one();
        if (r < 0)
            r = proc_oom_background_one();
        if (r < 0)
            r = proc_oom_background_current();
        return r;
    }
    r = proc_oom_background_one();
    if (r < 0)
        r = proc_oom_background_current();
    if (r < 0)
        r = proc_oom_kill_one();
    return r;
}

uint32_t proc_oom_kill_count(void)
{
    return g_oom_kills;
}

int proc_driver_id(int pid)
{
    process_t *p = proc_find_mut(pid);

    if (!p || p->state == PROC_STATE_FREE)
        return 0;
    return p->driver_id;
}

int proc_is_protected(int pid)
{
    process_t *p = proc_find_mut(pid);

    if (!p || p->state == PROC_STATE_FREE)
        return 0;
    if (p->pid == PROC_PID_INIT)
        return 1;
    if (p->protected_proc)
        return 1;
    if (p->driver_id > 0)
        return 1;
    /* Системные сервисы, запущенные напрямую от init (delta-driver,
     * meteorit-wm/meteoritd, log_system и т.п.). */
    if (p->system_prog && p->ppid == PROC_PID_INIT)
        return 1;
    return 0;
}

int proc_set_current_name(const char *name)
{
    process_t *p = proc_find_mut(proc_current_pid());

    if (!p || !name || !name[0])
        return -1;
    proc_copy_name(p->name, name);
    return 0;
}

int proc_start_init_elf(const char *path)
{
    process_t *p = proc_find_mut(PROC_PID_INIT);
    vm_space_t *vm;
    uint64_t entry = 0;
    uint64_t user_frame[23];
    uintptr_t frame_addr;
    int main_tid;

    if (!p || !path || !*path || !vmem_paging_enabled())
        return -1;
    vm = (vm_space_t *)kmalloc(sizeof(vm_space_t));
    if (!vm)
        return -1;
    if (vm_user_space_create(vm) != VM_OK) {
        kfree(vm);
        return -1;
    }
    if (elf_load_into_space(path, vm, &entry) != 0) {
        vm_space_destroy(vm);
        kfree(vm);
        return -1;
    }
    proc_fill_user_frame(user_frame, entry, 0);
    elf_set_prog_args("");
    p->system_prog = proc_path_is_system(path) ? 1u : 0u;
    {
        const char *bn = path, *qq;
        for (qq = path; *qq; qq++) if (*qq == '/' || *qq == ':') bn = qq + 1;
        if (proc_streq(bn, "deltainit.elf")) p->init_prog = 2u;
        else if (proc_streq(bn, "deltaos_comand_line_interpretator.elf")) p->init_prog = 1u;
        else p->init_prog = 0u;
    }
    main_tid = thread_alloc_user(PROC_PID_INIT, p->name, 1, 1);
    if (main_tid < 0) {
        vm_space_destroy(vm);
        kfree(vm);
        return -1;
    }
    (void)thread_set_task_stack(main_tid, 1, 0, 0);
    frame_addr = sched_current_install_frame(user_frame);
    if (!frame_addr) {
        vm_space_destroy(vm);
        kfree(vm);
        return -1;
    }
    p->is_user = 1;
    p->vm = vm;
    p->page_dir = vm->pd_phys;
    p->state = PROC_STATE_RUNNING;
    p->entry = 0;
    p->arg = 0;
    sched_current_set_space(vm, vm->pd_phys, frame_addr);
    p->ring = ringpolicy_classify_path(path);
    klog_print(KLOG_INFO, "[prog] pid=1 start %s ring=%d (%s)\n",
               path, p->ring, ringpolicy_name(p->ring));
    elf_enter_user_frame(frame_addr, vmem_cr3_for_space(vm), vm);
    return 0; /* not reached */
}

int proc_current_is_user(void)
{
    int pid = proc_current_pid();
    process_t *p = proc_find_mut(pid);
    return p && p->is_user ? 1 : 0;
}

void proc_user_fault_current(uint32_t vector, uint32_t err_code, uint64_t cr2)
{
    int pid = proc_current_pid();
    int status = 128 + (int)vector;

    if (vector == 14u && cr2 >= (uint64_t)USER_VA_STACK_GUARD &&
        cr2 < (uint64_t)USER_VA_STACK_GUARD + (uint64_t)VM_PAGE_SIZE) {
        klog_print(KLOG_WARNING,
                   "[userfault] pid=%d stack-overflow: cr2=0x%llx in user stack guard page\n",
                   pid, (unsigned long long)cr2);
    }
    klog_print(KLOG_WARNING,
               "[userfault] pid=%d vector=%u (%s) err=0x%x cr2=0x%llx status=%d\n",
               pid, vector, exception_name(vector), err_code,
               (unsigned long long)cr2, status);
    thread_mark_current_exit(status);
    proc_exit_current(status);
    sched_exit_current(); /* never returns */
}

int proc_user_fork_current(void *syscall_regs)
{
    int ppid = proc_current_pid();
    process_t *parent = proc_find_mut(ppid);
    process_t *child;
    vm_space_t *cvm;
    uint64_t user_frame[23];
    int cpid, tid;
    int main_tid;
    uint32_t flags;

    if (!parent || !parent->is_user || !parent->vm)
        return -1;
    cpid = proc_fork(ppid);
    if (cpid <= 0)
        return -1;
    child = proc_find_mut(cpid);
    if (!child) {
        return -1;
    }
    cvm = (vm_space_t *)kmalloc(sizeof(vm_space_t));
    if (!cvm) {
        proc_clear_slot(child);
        return -1;
    }
    if (proc_clone_user_space((const vm_space_t *)parent->vm, cvm) != 0) {
        vm_space_destroy(cvm);
        kfree(cvm);
        proc_clear_slot(child);
        return -1;
    }
    if (proc_prepare_fork_space(cvm,
                                (const struct syscall_regs *)syscall_regs,
                                user_frame) != 0) {
        vm_space_destroy(cvm);
        kfree(cvm);
        proc_clear_slot(child);
        return -1;
    }
    main_tid = thread_alloc_user(cpid, child->name, 1, 1);
    if (main_tid < 0) {
        vm_space_destroy(cvm);
        kfree(cvm);
        proc_clear_slot(child);
        return -1;
    }
    flags = proc_irq_save();
    tid = sched_create_user_task(child->name, user_frame, cvm,
                                 cvm->pd_phys, parent->priority);
    if (tid < 0) {
        proc_irq_restore(flags);
        thread_free(main_tid);
        vm_space_destroy(cvm);
        kfree(cvm);
        proc_clear_slot(child);
        return -1;
    }
    (void)thread_set_task_stack(main_tid, tid, 0, 0);
    thread_inherit_tls(main_tid);
    child->task_id = tid;
    child->is_user = 1;
    child->vm = cvm;
    child->page_dir = cvm->pd_phys;
    child->priority = parent->priority;
    child->state = PROC_STATE_READY;
    (void)sys_fd_fork(ppid, cpid);
    proc_irq_restore(flags);
    return cpid;
}

int proc_user_exec_current(const char *path, unsigned drive,
                           uint64_t *cr3_out, uint64_t *frame_out)
{
    int pid = proc_current_pid();
    process_t *p = proc_find_mut(pid);
    vm_space_t *nvm;
    vm_space_t *old;
    uint64_t entry = 0;
    uint64_t user_frame[23];
    uintptr_t frame_addr;

    if (!p || !p->is_user || !p->vm || !path || !*path ||
        !cr3_out || !frame_out)
        return -1;
    {
        uint32_t fsize = 0;
        int is_dir = 0;
        if (!fs_stat_path(path, &fsize, &is_dir) || is_dir)
            return -1;
    }
    proc_free_old_vm(p);
    nvm = (vm_space_t *)kmalloc(sizeof(vm_space_t));
    if (!nvm)
        return -1;
    if (vm_user_space_create(nvm) != VM_OK) {
        kfree(nvm);
        return -1;
    }
    if (elf_load_into_space(path, nvm, &entry) != 0) {
        vm_space_destroy(nvm);
        kfree(nvm);
        return -1;
    }
    proc_fill_user_frame(user_frame, entry, drive);
    frame_addr = sched_current_install_frame(user_frame);
    if (!frame_addr) {
        vm_space_destroy(nvm);
        kfree(nvm);
        return -1;
    }
    old = (vm_space_t *)p->vm;
    proc_release_external_maps(p, old);
#ifndef PROC_HOST_TEST
    /* GFX-011: exec заменяет адресное пространство — старые handles,
     * mappings и объекты образа закрываются до установки новой VM. */
    (void)delta_mem_registry_exec(pid);
#endif
    p->vm = nvm;
    p->ext_map_count = 0;
    p->dma_count = 0;
    p->page_dir = nvm->pd_phys;
    p->vm_old = old;
    p->is_user = 1;
    p->exit_code = 0;
    p->entry = 0;
    p->mmap_count = 0;
    p->heap_count = 0;
    proc_set_name_from_path(p, path);
    {
        int new_ring = ringpolicy_classify_path(path);
        if (new_ring < p->ring)
            new_ring = p->ring;
        p->ring = new_ring;
    }
    sched_current_set_space(nvm, nvm->pd_phys, frame_addr);
    *cr3_out = vmem_cr3_for_space(nvm);
    *frame_out = frame_addr;
    klog_print(KLOG_INFO, "[prog] pid=%d exec %s ring=%d (%s)\n",
               pid, path, p->ring, ringpolicy_name(p->ring));
    return 0;
}

static void proc_fill_thread_frame(uint64_t *frame, uint32_t trampoline,
                                   uint32_t start, uint32_t arg,
                                   uint32_t stack_top)
{
    unsigned i;

    for (i = 0; i < 23; i++)
        frame[i] = 0;
    frame[0] = arg;                    /* RDI */
    frame[12] = start;                 /* R12 */
    frame[18] = trampoline;            /* RIP */
    frame[19] = GDT_SEL_USER_CS;       /* CS: ring3 */
    frame[20] = 0x202u;                /* RFLAGS: IF=1 */
    frame[21] = stack_top;             /* RSP: top of thread stack */
    frame[22] = GDT_SEL_USER_SS;       /* SS: ring3 */
}

static int proc_find_free_block(vm_space_t *vm, uint32_t pages,
                                uint32_t *base_out)
{
    uint32_t va;
    uint32_t run = 0;
    uint32_t best = 0;
    uint32_t best_end = 0;

    if (!vm || !base_out || pages == 0)
        return -1;
    if (!user_va_regular_size_valid((uint64_t)pages * VM_PAGE_SIZE))
        return -1;
    va = USER_VA_LOAD_LIMIT;
    while (va > USER_VA_PROG_BASE) {
        va -= VM_PAGE_SIZE;
        if (vm_translate(vm, va, 0, 0)) {
            run = 0;
        } else {
            run++;
            if (run > best) {
                best = run;
                best_end = va;
            }
            if (run >= pages) {
                *base_out = va;
                return 0;
            }
        }
    }
    if (best < pages)
        klog_print(KLOG_WARNING,
                   "[vm] no free block: need=%u pages best=%u pages end=0x%lx\n",
                   (unsigned)pages, (unsigned)best,
                   (unsigned long)(best_end + best * VM_PAGE_SIZE));
    return -1;
}

/* Отдельный аллокатор для больших MMIO-маппингов (VRAM/FB/PCI BAR).
 * Ищет непрерывный блок в [USER_VA_MMIO_BASE, USER_VA_MMIO_LIMIT) —
 * regular-область не тратится на VRAM и остаётся для ELF/heap/stack. */
static int proc_find_free_mmio_block(vm_space_t *vm, uint32_t pages,
                                     uint32_t *base_out)
{
    uint32_t va;
    uint32_t run = 0;
    uint32_t best = 0;
    uint32_t best_end = 0;

    if (!vm || !base_out || pages == 0)
        return -1;
    if (!user_va_mmio_size_valid((uint64_t)pages * VM_PAGE_SIZE))
        return -1;
    va = USER_VA_MMIO_LIMIT;
    while (va > USER_VA_MMIO_BASE) {
        va -= VM_PAGE_SIZE;
        if (vm_translate(vm, va, 0, 0)) {
            run = 0;
        } else {
            run++;
            if (run > best) {
                best = run;
                best_end = va;
            }
            if (run >= pages) {
                *base_out = va;
                return 0;
            }
        }
    }
    if (best < pages) {
        klog_print(KLOG_WARNING,
                   "[vm] no free MMIO block: need=%u pages best=%u pages end=0x%lx\n",
                   (unsigned)pages, (unsigned)best,
                   (unsigned long)(best_end + best * VM_PAGE_SIZE));
        return -1;
    }
    return -1;
}

static int proc_map_user_stack(vm_space_t *vm, uint32_t *base_out)
{
    uint32_t stack_size = THREAD_STACK_PAGES * VM_PAGE_SIZE;
    uint32_t base, va;

    if (proc_find_free_block(vm, THREAD_STACK_PAGES, &base) != 0)
        return -1;
    for (va = base; va < base + stack_size; va += VM_PAGE_SIZE) {
        if (vm_user_ensure_writable_page(vm, va, 0) != VM_OK) {
            (void)vm_unmap_range(vm, base, (va - base) / VM_PAGE_SIZE);
            return -1;
        }
    }
    *base_out = base;
    return 0;
}

int proc_user_map_shared(int pid, const uint64_t *phys, uint32_t pages,
                         uint32_t *virt_out)
{
    process_t *p = proc_find_mut(pid);
    vm_space_t *vm;
    uint32_t base = 0;
    uint32_t i;

    if (!p || !p->is_user || !p->vm || !phys || !pages || !virt_out)
        return -1;
    vm = (vm_space_t *)p->vm;
    if (proc_find_free_block(vm, pages, &base) != 0) {
        /* Регулярный регион занят ELF/heap/рамой окна (особенно у WM с
         * несколькими клиентскими окнами): общие буферы можно положить в
         * свободную часть MMIO-региона — для пользователя это обычная WB
         * память, а capacity окна не исчерпывается после первого клиента. */
        if (proc_find_free_mmio_block(vm, pages, &base) != 0)
            return -1;
    }
    for (i = 0; i < pages; i++) {
        if (map_memory(vm, base + i * VM_PAGE_SIZE, phys[i],
                       VM_PAGE_WRITABLE | VM_PAGE_USER |
                       VM_PAGE_NO_REF | VM_PAGE_NX) != VM_OK) {
            if (i)
                (void)vm_unmap_range(vm, base, i);
            return -1;
        }
    }
    *virt_out = base;
    return 0;
}

int proc_user_unmap_shared(int pid, uint32_t virt, uint32_t pages)
{
    process_t *p = proc_find_mut(pid);
    vm_space_t *vm;

    if (!p || !p->is_user || !p->vm || pages == 0)
        return -1;
    vm = (vm_space_t *)p->vm;
    if (vm_unmap_range(vm, virt, pages) != VM_OK)
        return -1;
    proc_forget_ext_map(p, virt, pages);
    return 0;
}

int proc_user_map_phys_current(uint64_t phys, uint32_t length,
                               uint32_t *addr_out)
{
    process_t *p = proc_find_mut(proc_current_pid());
    vm_space_t *vm;
    uint32_t pages, base = 0, i;
    uint64_t span;

    if (!p || !p->is_user || !p->vm || !addr_out ||
        !vm_size_to_pages(length, &pages))
        return -1;
    if (!vm_pages_to_bytes(pages, &span) || span > USER_VA_MMIO_MAP_MAX ||
        !vm_phys_range_ok(phys, pages))
        return -1;
    vm = (vm_space_t *)p->vm;
    if (proc_find_free_mmio_block(vm, pages, &base) != 0)
        return -1;
    for (i = 0; i < pages; i++) {
        if (map_memory(vm, base + (uintptr_t)i * VM_PAGE_SIZE,
                       phys + (uint64_t)i * VM_PAGE_SIZE,
                       VM_PAGE_WRITABLE | VM_PAGE_USER | VM_PAGE_PCD |
                       VM_PAGE_PWT | VM_PAGE_NO_REF | VM_PAGE_NX) != VM_OK) {
            if (i)
                (void)vm_unmap_range(vm, base, i);
            return -1;
        }
    }
    if (proc_record_ext_map(p, base, pages) != 0) {
        (void)vm_unmap_range(vm, base, pages);
        return -1;
    }
    *addr_out = base;
    return 0;
}

int proc_user_map_fb_current(uint64_t phys, uint32_t length,
                             uint32_t *addr_out)
{
    process_t *p = proc_find_mut(proc_current_pid());
    vm_space_t *vm;
    uint32_t pages, base = 0, i;
    uint64_t span;

    if (!p || !p->is_user || !p->vm || !addr_out ||
        !vm_size_to_pages(length, &pages))
        return -1;
    if (!vm_pages_to_bytes(pages, &span) || span > USER_VA_MMIO_MAP_MAX ||
        !vm_phys_range_ok(phys, pages))
        return -1;
    vm = (vm_space_t *)p->vm;
    if (proc_find_free_mmio_block(vm, pages, &base) != 0)
        return -1;
    for (i = 0; i < pages; i++) {
        /* VRAM/scanout: PAT index 4 = WC (единообразно с kernel identity
         * map и MTRR WC для framebuffer); MMIO-регистры остаются UC. */
        if (map_memory(vm, base + (uintptr_t)i * VM_PAGE_SIZE,
                       phys + (uint64_t)i * VM_PAGE_SIZE,
                       VM_PAGE_WRITABLE | VM_PAGE_USER |
                       VM_PAGE_NO_REF | VM_PAGE_PAT | VM_PAGE_NX) != VM_OK) {
            if (i)
                (void)vm_unmap_range(vm, base, i);
            return -1;
        }
    }
    if (proc_record_ext_map(p, base, pages) != 0) {
        (void)vm_unmap_range(vm, base, pages);
        return -1;
    }
    *addr_out = base;
    return 0;
}

int proc_user_dma_alloc_current(uint32_t length, uint32_t *virt_out,
                                uint64_t *phys_out)
{
    process_t *p = proc_find_mut(proc_current_pid());
    uint64_t phys, arr[64], n;
    uint32_t pages, i;
    uint8_t *dst;

    if (!p || !p->is_user || !p->vm || !virt_out || !phys_out ||
        !vm_size_to_pages(length, &pages) || pages == 0 || pages > 64)
        return -1;
    if (p->dma_count >= PROC_DMA_MAX ||
        p->ext_map_count >= PROC_EXT_MAP_MAX)
        return -1;
    phys = alloc_pages(pages);
    if (!phys)
        return -1;
    if (!vm_pages_to_bytes(pages, &n) ||
        !vm_range_within_limit(phys, n, 0x100000000ULL)) {
        free_pages(phys, pages);
        return -1;
    }
    dst = (uint8_t *)(uintptr_t)phys;
    for (uint64_t j = 0; j < n; j++)
        dst[j] = 0;
    for (i = 0; i < pages; i++)
        arr[i] = phys + (uint64_t)i * VM_PAGE_SIZE;
    if (proc_user_map_shared(p->pid, arr, pages, virt_out) != 0) {
        free_pages(phys, pages);
        return -1;
    }
    if (proc_record_ext_map(p, *virt_out, pages) != 0) {
        (void)proc_user_unmap_shared(p->pid, *virt_out, pages);
        free_pages(phys, pages);
        return -1;
    }
    if (!p->dma_blocks) {
        p->dma_blocks = (proc_dma_block_t *)kmalloc(
            sizeof(proc_dma_block_t) * PROC_DMA_MAX);
        if (!p->dma_blocks) {
            (void)proc_user_unmap_shared(p->pid, *virt_out, pages);
            free_pages(phys, pages);
            return -1;
        }
    }
    p->dma_blocks[p->dma_count].phys = phys;
    p->dma_blocks[p->dma_count].pages = pages;
    p->dma_count++;
    *phys_out = phys;
    return 0;
}

static int proc_mmap_range_free(vm_space_t *vm, uint32_t base, uint32_t pages,
                                const process_t *p)
{
    uint32_t i;
    uint64_t span, base_end;

    if (!vm_pages_to_bytes(pages, &span))
        return 0;
    if (!user_va_regular_range_valid(base, span))
        return 0;
    if ((base & (VM_PAGE_SIZE - 1u)) != 0)
        return 0;
    base_end = (uint64_t)base + span;
    for (i = 0; i < pages; i++) {
        if (vm_translate(vm, (uintptr_t)((uint64_t)base +
                                         (uint64_t)i * VM_PAGE_SIZE), 0, 0))
            return 0;
    }
    for (i = 0; i < p->mmap_count; i++) {
        uint64_t rbase = p->mmaps[i].base;
        uint64_t rend = rbase + (uint64_t)p->mmaps[i].pages * VM_PAGE_SIZE;
        if ((uint64_t)base < rend && base_end > rbase)
            return 0;
    }
    return 1;
}

int proc_user_mmap_current(const void *src, uint32_t src_size,
                           uint32_t file_offset, uint32_t hint,
                           uint32_t length, uint32_t prot, uint32_t flags,
                           uint32_t *addr_out)
{
    process_t *p = proc_find_mut(proc_current_pid());
    vm_space_t *vm;
    uint32_t pages, base = 0, i;
    uint32_t pte_flags;
    uint64_t span;
    int is_anon;

    if (!p || !p->is_user || !p->vm || !addr_out ||
        !vm_size_to_pages(length, &pages))
        return -1;
    if (prot & ~(DELTA_PROT_READ | DELTA_PROT_WRITE | DELTA_PROT_EXEC))
        return -1;
    if ((prot & DELTA_PROT_READ) == 0 && (prot & DELTA_PROT_WRITE) == 0)
        return -1;
    if ((prot & DELTA_PROT_WRITE) && (prot & DELTA_PROT_EXEC))
        return -1; /* W^X */
    if (flags & DELTA_MAP_SHARED)
        return -1;
    if ((flags & (DELTA_MAP_PRIVATE | DELTA_MAP_ANONYMOUS)) == 0)
        return -1;
    if (p->mmap_count >= PROC_MMAP_MAX)
        return -1;
    if (!vm_pages_to_bytes(pages, &span) ||
        !user_va_regular_size_valid(span))
        return -1;
    vm = (vm_space_t *)p->vm;
    is_anon = (flags & DELTA_MAP_ANONYMOUS) != 0;
    if (!is_anon) {
        if (!src || (file_offset & (VM_PAGE_SIZE - 1u)) != 0)
            return -1;
        if (file_offset >= src_size)
            return -1;
    }

    if (flags & DELTA_MAP_FIXED) {
        if ((hint & (VM_PAGE_SIZE - 1u)) != 0 ||
            !proc_mmap_range_free(vm, hint, pages, p))
            return -1;
        base = hint;
    } else {
        if (hint && (hint & (VM_PAGE_SIZE - 1u)) == 0 &&
            proc_mmap_range_free(vm, hint, pages, p)) {
            base = hint;
        } else if (proc_find_free_block(vm, pages, &base) != 0) {
            return -1;
        }
    }

    pte_flags = VM_PAGE_USER;
    if (prot & DELTA_PROT_WRITE)
        pte_flags |= VM_PAGE_WRITABLE;
    if (!(prot & DELTA_PROT_EXEC))
        pte_flags |= (uint32_t)VM_PAGE_NX;
    for (i = 0; i < pages; i++) {
        uint64_t phys = 0;
        uint8_t *dst;
        if (vm_user_alloc_page(vm, base + i * VM_PAGE_SIZE,
                               pte_flags, &phys) != VM_OK) {
            if (i)
                (void)vm_unmap_range(vm, base, i);
            return -1;
        }
        dst = (uint8_t *)(uintptr_t)(phys & VM_PAGE_MASK);
        if (!is_anon) {
            uint64_t off64 = (uint64_t)file_offset +
                             (uint64_t)i * VM_PAGE_SIZE;
            uint32_t n = 0;
            if (off64 < src_size) {
                uint32_t off = (uint32_t)off64;
                n = src_size - off;
                if ((uint64_t)n > VM_PAGE_SIZE)
                    n = (uint32_t)VM_PAGE_SIZE;
                for (uint32_t j = 0; j < n; j++)
                    dst[j] = ((const uint8_t *)src)[off + j];
            }
        }
    }
    p->mmaps[p->mmap_count].base = base;
    p->mmaps[p->mmap_count].pages = pages;
    p->mmaps[p->mmap_count].prot = prot;
    p->mmap_count++;
    *addr_out = base;
    return 0;
}

int proc_user_munmap_current(uint32_t addr, uint32_t length)
{
    process_t *p = proc_find_mut(proc_current_pid());
    vm_space_t *vm;
    uint32_t pages, i;
    uint64_t span, end;
    uint32_t found = 0;

    if (!p || !p->is_user || !p->vm || length == 0)
        return -1;
    if ((addr & (VM_PAGE_SIZE - 1u)) != 0)
        return -1;
    if (!vm_size_to_pages(length, &pages) ||
        !vm_pages_to_bytes(pages, &span))
        return -1;
    if (!user_va_regular_range_valid(addr, span))
        return -1;
    end = (uint64_t)addr + span;
    vm = (vm_space_t *)p->vm;
    for (i = 0; i < p->mmap_count; i++) {
        uint64_t rbase = p->mmaps[i].base;
        uint64_t rend = rbase + (uint64_t)p->mmaps[i].pages * VM_PAGE_SIZE;
        if ((uint64_t)addr >= rbase && end <= rend) {
            found = i + 1;
            break;
        }
    }
    if (!found)
        return -1;
    i = found - 1;
    {
        uint32_t rbase = p->mmaps[i].base;
        uint32_t rpages = p->mmaps[i].pages;
        uint32_t left = (addr - rbase) / VM_PAGE_SIZE;
        uint32_t right = rpages - left - pages;
        if (left > 0 && right > 0 && p->mmap_count >= PROC_MMAP_MAX)
            return -1;
        if (vm_unmap_range(vm, addr, pages) != VM_OK)
            return -1;
        if (left == 0 && right == 0) {
            for (uint32_t j = i; j + 1 < p->mmap_count; j++)
                p->mmaps[j] = p->mmaps[j + 1];
            p->mmap_count--;
        } else if (left == 0) {
            p->mmaps[i].base = (uint32_t)end;
            p->mmaps[i].pages = right;
        } else if (right == 0) {
            p->mmaps[i].pages = left;
        } else {
            uint32_t idx = p->mmap_count++;
            p->mmaps[idx].base = (uint32_t)end;
            p->mmaps[idx].pages = right;
            p->mmaps[idx].prot = p->mmaps[i].prot;
            p->mmaps[i].pages = left;
        }
    }
    return 0;
}

static int proc_copy_user_range(vm_space_t *vm, uint32_t dst, uint32_t src,
                                uint32_t len)
{
    while (len > 0) {
        uint64_t dphys = 0, sphys = 0;
        uint32_t chunk, drem, srem;
        uint8_t *d;
        const uint8_t *s;
        if (!vm_translate(vm, dst, &dphys, 0) ||
            !vm_translate(vm, src, &sphys, 0))
            return -1;
        drem = VM_PAGE_SIZE - (dst & (VM_PAGE_SIZE - 1u));
        srem = VM_PAGE_SIZE - (src & (VM_PAGE_SIZE - 1u));
        chunk = len;
        if (chunk > drem) chunk = drem;
        if (chunk > srem) chunk = srem;
        d = (uint8_t *)(uintptr_t)dphys;
        s = (const uint8_t *)(uintptr_t)sphys;
        for (uint32_t i = 0; i < chunk; i++)
            d[i] = s[i];
        dst += chunk;
        src += chunk;
        len -= chunk;
    }
    return 0;
}

int proc_user_heap_alloc_current(uint32_t size, uint32_t *addr_out)
{
    process_t *p = proc_find_mut(proc_current_pid());
    vm_space_t *vm;
    uint64_t span;
    uint32_t pages, base = 0, i;

    if (!p || !p->is_user || !p->vm || !addr_out ||
        !vm_size_to_pages(size, &pages))
        return -1;
    if (!vm_pages_to_bytes(pages, &span) ||
        !user_va_regular_size_valid(span))
        return -1;
    if (proc_heap_reserve(p, p->heap_count + 1u) != 0)
        return -1;
    vm = (vm_space_t *)p->vm;
    if (proc_find_free_block(vm, pages, &base) != 0)
        return -1;
    for (i = 0; i < pages; i++) {
        if (vm_user_ensure_writable_page(vm,
                                         base + (uintptr_t)i * VM_PAGE_SIZE,
                                         0) != VM_OK) {
            if (i)
                (void)vm_unmap_range(vm, base, i);
            return -1;
        }
    }
    p->heap[p->heap_count].base = base;
    p->heap[p->heap_count].pages = pages;
    p->heap[p->heap_count].size = size;
    p->heap_count++;
    *addr_out = base;
    return 0;
}

int proc_user_heap_free_current(uint32_t addr)
{
    process_t *p = proc_find_mut(proc_current_pid());
    vm_space_t *vm;
    int found = -1;
    int rc;

    if (!p || !p->is_user || !p->vm)
        return -1;
    if (addr == 0)
        return 0;
    for (uint32_t i = 0; i < p->heap_count; i++) {
        if (p->heap[i].base == addr) {
            found = (int)i;
            break;
        }
    }
    if (found < 0)
        return -1;
    vm = (vm_space_t *)p->vm;
    rc = vm_unmap_range(vm, addr, p->heap[found].pages);
    for (uint32_t i = (uint32_t)found; i + 1u < p->heap_count; i++)
        p->heap[i] = p->heap[i + 1u];
    p->heap_count--;
    return rc == VM_OK ? 0 : -1;
}

int proc_user_heap_realloc_current(uint32_t addr, uint32_t size,
                                   uint32_t *addr_out)
{
    process_t *p = proc_find_mut(proc_current_pid());
    int found = -1;
    uint32_t capacity, newaddr = 0, copy_len;

    if (!p || !p->is_user || !p->vm || !addr_out)
        return -1;
    if (addr == 0)
        return proc_user_heap_alloc_current(size, addr_out);
    if (size == 0) {
        if (proc_user_heap_free_current(addr) != 0)
            return -1;
        *addr_out = 0;
        return 0;
    }
    for (uint32_t i = 0; i < p->heap_count; i++) {
        if (p->heap[i].base == addr) {
            found = (int)i;
            break;
        }
    }
    if (found < 0)
        return -1;
    capacity = p->heap[found].pages * (uint32_t)VM_PAGE_SIZE;
    if (size <= capacity) {
        p->heap[found].size = size;
        *addr_out = addr;
        return 0;
    }
    {
        uint32_t old_size = p->heap[found].size;
        if (proc_user_heap_alloc_current(size, &newaddr) != 0)
            return -1;
        copy_len = old_size < size ? old_size : size;
    }
    if (copy_len &&
        proc_copy_user_range((vm_space_t *)p->vm, newaddr, addr, copy_len) != 0) {
        (void)proc_user_heap_free_current(newaddr);
        return -1;
    }
    (void)proc_user_heap_free_current(addr);
    *addr_out = newaddr;
    return 0;
}

int proc_user_thread_create(int pid, uint32_t start, uint32_t arg,
                            uint32_t trampoline)
{
    process_t *p = proc_find_mut(pid);
    vm_space_t *vm;
    uint32_t stack_base = 0;
    uint32_t stack_size = THREAD_STACK_PAGES * VM_PAGE_SIZE;
    uint64_t user_frame[23];
    uint32_t flags;
    int tid;
    int task_id;
    thread_t *t;

    if (!p || !p->is_user || !p->vm || !start || !trampoline)
        return -1;
    vm = (vm_space_t *)p->vm;
    tid = thread_alloc_user(pid, "worker", 0, 1);
    if (tid < 0)
        return -1;
    if (proc_map_user_stack(vm, &stack_base) != 0) {
        thread_free(tid);
        return -1;
    }
    proc_fill_thread_frame(user_frame, trampoline, start, arg,
                           stack_base + stack_size);
    t = thread_find(tid);
    if (t) {
        t->user_start = start;
        t->user_arg = arg;
    }
    flags = proc_irq_save();
    task_id = sched_create_user_task(t ? t->name : "worker", user_frame,
                                     p->vm, p->page_dir, p->priority);
    if (task_id < 0) {
        proc_irq_restore(flags);
        (void)vm_unmap_range(vm, stack_base, THREAD_STACK_PAGES);
        thread_free(tid);
        return -1;
    }
    (void)thread_set_task_stack(tid, task_id, stack_base, stack_size);
    proc_irq_restore(flags);
    return tid;
}

static void proc_task_entry(void *arg)
{
    int pid = (int)(uintptr_t)arg;
    process_t *p = proc_find_mut(pid);
    int status = 0;

    proc_bind_task(pid, sched_current_id());
    if (p) {
        p->state = PROC_STATE_RUNNING;
        if (p->entry)
            status = p->entry(p->arg);
    }
    proc_exit(pid, status);
    sched_exit_current();
}

int proc_start(int pid, int priority)
{
    process_t *p = proc_find_mut(pid);
    int tid;
    int prio;

    if (!p || p->state != PROC_STATE_READY || p->task_id != 0)
        return -1;
    prio = priority < 0 ? p->priority : priority;
    tid = sched_create_task_prio(p->name, proc_task_entry,
                                 (void *)(uintptr_t)pid, prio);
    if (tid < 0)
        return -1;
    p->priority = prio;
    p->task_id = tid;
    return tid;
}

#endif /* PROC_HOST_TEST */
