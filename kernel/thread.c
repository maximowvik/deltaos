/* kernel/thread.c — потоки, TLS и примитивы синхронизации (TODO 1.5.2). */

#include "thread.h"

#include <stddef.h>

#ifdef THREAD_HOST_TEST
#define THREAD_YIELD() do { } while (0)
#else
#include "heap.h"
#include "sched.h"
#define THREAD_YIELD() do { \
    if (!sched_block_wait(0u, 0, 0u, 1u)) \
        sched_yield(); \
} while (0)
#endif

#ifndef THREAD_HOST_TEST
static uint32_t thread_irq_save(void)
{
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return (uint32_t)flags;
}

static void thread_irq_restore(uint32_t flags)
{
    if (flags & 0x200u)
        __asm__ volatile("sti" : : : "memory");
}
#else
static uint32_t thread_irq_save(void) { return 0; }
static void thread_irq_restore(uint32_t flags) { (void)flags; }
#endif

static thread_t *g_threads;
#ifdef THREAD_HOST_TEST
static thread_t g_threads_storage[THREAD_MAX];
#endif

static void thread_copy_name(char *dst, const char *src)
{
    unsigned i = 0;
    if (!dst)
        return;
    if (!src)
        src = "";
    while (src[i] && i + 1 < THREAD_NAME_MAX) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void thread_clear(thread_t *t)
{
    t->tid = 0;
    t->pid = 0;
    t->task_id = 0;
    t->state = THREAD_STATE_FREE;
    t->exit_code = 0;
    t->joinable = 1;
    t->is_user = 0;
    t->is_main = 0;
    t->name[0] = '\0';
    t->kentry = 0;
    t->karg = 0;
    t->user_start = 0;
    t->user_arg = 0;
    t->user_stack_base = 0;
    t->user_stack_size = 0;
    for (int i = 0; i < THREAD_TLS_SLOTS; i++)
        t->tls_values[i] = 0;
}

void thread_init(void)
{
#ifdef THREAD_HOST_TEST
    g_threads = g_threads_storage;
#else
    if (!g_threads)
        g_threads = (thread_t *)kzalloc(
            (uint32_t)(sizeof(thread_t) * THREAD_MAX));
    if (!g_threads)
        return;
#endif
    for (int i = 0; i < THREAD_MAX; i++)
        thread_clear(&g_threads[i]);
}

thread_t *thread_find(int tid)
{
    if (tid < 1 || tid > THREAD_MAX)
        return 0;
    if (g_threads[tid - 1].state == THREAD_STATE_FREE)
        return 0;
    return &g_threads[tid - 1];
}

static thread_t *thread_by_task(int task_id)
{
    if (task_id <= 0)
        return 0;
    for (int i = 0; i < THREAD_MAX; i++) {
        if (g_threads[i].state != THREAD_STATE_FREE &&
            g_threads[i].task_id == task_id)
            return &g_threads[i];
    }
    return 0;
}

thread_t *thread_current(void)
{
#ifdef THREAD_HOST_TEST
    return 0;
#else
    return thread_by_task(sched_current_id());
#endif
}

int thread_current_tid(void)
{
    thread_t *t = thread_current();
    return t ? t->tid : 0;
}

int thread_pid_for_task(int task_id)
{
    thread_t *t = thread_by_task(task_id);
    if (!t)
        return -1;
    return t->pid;
}

static int thread_alloc_slot(const char *name)
{
    int slot = -1;

    for (int i = 0; i < THREAD_MAX; i++) {
        if (g_threads[i].state == THREAD_STATE_FREE ||
            (g_threads[i].state == THREAD_STATE_ZOMBIE &&
             !g_threads[i].joinable)) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return -1;
    thread_clear(&g_threads[slot]);
    g_threads[slot].tid = slot + 1;
    g_threads[slot].state = THREAD_STATE_READY;
    thread_copy_name(g_threads[slot].name, name ? name : "thread");
    return g_threads[slot].tid;
}

int thread_alloc_user(int pid, const char *name, int is_main, int joinable)
{
    int tid;

    if (pid <= 0)
        return -1;
    tid = thread_alloc_slot(name);
    if (tid < 0)
        return -1;
    thread_t *t = thread_find(tid);
    t->pid = pid;
    t->is_user = 1;
    t->is_main = is_main ? 1 : 0;
    t->joinable = joinable ? 1 : 0;
    return tid;
}

int thread_set_task_stack(int tid, int task_id, uint32_t stack_base,
                          uint32_t stack_size)
{
    thread_t *t = thread_find(tid);

    if (!t || task_id <= 0)
        return -1;
    for (int i = 0; i < THREAD_MAX; i++) {
        if (g_threads[i].state != THREAD_STATE_FREE &&
            g_threads[i].tid != tid && g_threads[i].task_id == task_id)
            g_threads[i].task_id = 0;
    }
    t->task_id = task_id;
    t->state = THREAD_STATE_READY;
    t->user_stack_base = stack_base;
    t->user_stack_size = stack_size;
    return 0;
}

int thread_register_main(int pid, int task_id)
{
    int tid = thread_alloc_user(pid, "main", 1, 1);

    if (tid < 0)
        return -1;
    if (thread_set_task_stack(tid, task_id, 0, 0) != 0) {
        thread_free(tid);
        return -1;
    }
    return tid;
}

void thread_inherit_tls(int tid)
{
    thread_t *dst = thread_find(tid);
    thread_t *src = thread_current();

    if (!dst)
        return;
    for (int i = 0; i < THREAD_TLS_SLOTS; i++)
        dst->tls_values[i] = src ? src->tls_values[i] : 0;
}

void thread_mark_running(int tid)
{
    thread_t *t = thread_find(tid);
    if (t && t->state != THREAD_STATE_ZOMBIE)
        t->state = THREAD_STATE_RUNNING;
}

void thread_mark_zombie(int tid, int status)
{
    thread_t *t = thread_find(tid);
    if (!t)
        return;
    t->exit_code = status;
    t->state = THREAD_STATE_ZOMBIE;
#ifndef THREAD_HOST_TEST
    sched_wake_thread(tid);
#endif
}

void thread_mark_current_exit(int status)
{
    thread_t *t = thread_current();
    if (t) {
        t->exit_code = status;
        t->state = THREAD_STATE_ZOMBIE;
#ifndef THREAD_HOST_TEST
        sched_wake_thread(t->tid);
#endif
    }
}

int thread_join_ready(int tid)
{
    thread_t *t = thread_find(tid);
    return t && t->state == THREAD_STATE_ZOMBIE ? 1 : 0;
}

void thread_free(int tid)
{
    thread_t *t = thread_find(tid);
    if (!t)
        return;
    thread_clear(t);
}

void thread_free_pid(int pid)
{
    if (pid <= 0)
        return;
    for (int i = 0; i < THREAD_MAX; i++) {
        if (g_threads[i].state != THREAD_STATE_FREE &&
            g_threads[i].pid == pid)
            thread_clear(&g_threads[i]);
    }
}

/* --- TLS --------------------------------------------------------------- */

int thread_tls_get_tid(int tid, int key, uint32_t *value_out)
{
    thread_t *t = thread_find(tid);

    if (!t || key < 0 || key >= THREAD_TLS_SLOTS || !value_out)
        return -1;
    *value_out = t->tls_values[key];
    return 0;
}

int thread_tls_set_tid(int tid, int key, uint32_t value)
{
    thread_t *t = thread_find(tid);

    if (!t || key < 0 || key >= THREAD_TLS_SLOTS)
        return -1;
    t->tls_values[key] = value;
    return 0;
}

int thread_tls_get_current(int key, uint32_t *value_out)
{
    int tid = thread_current_tid();
    if (tid <= 0)
        return -1;
    return thread_tls_get_tid(tid, key, value_out);
}

int thread_tls_set_current(int key, uint32_t value)
{
    int tid = thread_current_tid();
    if (tid <= 0)
        return -1;
    return thread_tls_set_tid(tid, key, value);
}

int kthread_tls_get(int key, uint32_t *value_out)
{
    return thread_tls_get_current(key, value_out);
}

int kthread_tls_set(int key, uint32_t value)
{
    return thread_tls_set_current(key, value);
}

/* --- Kernel threads ---------------------------------------------------- */

#ifndef THREAD_HOST_TEST
static void kthread_trampoline(void *arg)
{
    int tid = (int)(uintptr_t)arg;
    thread_t *t = thread_find(tid);
    int status = 0;

    if (t) {
        thread_mark_running(tid);
        if (t->kentry)
            status = t->kentry(t->karg);
    }
    thread_mark_zombie(tid, status);
    sched_exit_current();
}
#endif

int kthread_create(const char *name, int (*entry)(void *), void *arg,
                   int priority)
{
    int tid;
    thread_t *t;

    if (!entry)
        return -1;
    tid = thread_alloc_slot(name ? name : "kthread");
    if (tid < 0)
        return -1;
    t = thread_find(tid);
    t->pid = 0;
    t->is_user = 0;
    t->is_main = 0;
    t->joinable = 1;
    t->kentry = entry;
    t->karg = arg;
#ifdef THREAD_HOST_TEST
    (void)priority;
    t->task_id = 100 + tid;
    return tid;
#else
    {
        uint32_t flags = thread_irq_save();
        int task = sched_create_task_prio(t->name, kthread_trampoline,
                                          (void *)(uintptr_t)tid, priority);
        if (task < 0) {
            thread_irq_restore(flags);
            thread_free(tid);
            return -1;
        }
        t->task_id = task;
        thread_irq_restore(flags);
    }
    return tid;
#endif
}

static int thread_join_common(int tid, int *status_out, int owner_pid,
                              int require_user)
{
    if (tid <= 0)
        return -1;
    for (;;) {
        thread_t *t = thread_find(tid);
        if (!t)
            return -1;
        if (tid == thread_current_tid())
            return -1;
        if (!t->joinable)
            return -1;
        if (require_user) {
            if (!t->is_user || t->pid != owner_pid)
                return -1;
        } else {
            if (t->is_user)
                return -1;
        }
        if (t->state == THREAD_STATE_ZOMBIE) {
            if (status_out)
                *status_out = t->exit_code;
            thread_free(tid);
            return 0;
        }
#ifdef THREAD_HOST_TEST
        return -1;
#else
        if (!sched_block_wait(SCHED_WAIT_THREAD, tid, 0u, 0u))
            sched_yield();
#endif
    }
}

int kthread_join(int tid, int *status_out)
{
    return thread_join_common(tid, status_out, 0, 0);
}

int thread_user_join(int pid, int tid, int *status_out)
{
    return thread_join_common(tid, status_out, pid, 1);
}

int thread_user_detach(int pid, int tid)
{
    thread_t *t = thread_find(tid);

    if (!t || !t->is_user || t->pid != pid || !t->joinable)
        return -1;
    if (tid == thread_current_tid()) {
        t->joinable = 0;
        return 0;
    }
    t->joinable = 0;
    if (t->state == THREAD_STATE_ZOMBIE)
        thread_free(tid);
    return 0;
}

void thread_exit_current(int status)
{
    thread_mark_current_exit(status);
#ifdef THREAD_HOST_TEST
    for (;;) { }
#else
    sched_exit_current();
#endif
}

int kthread_self(void)
{
    return thread_current_tid();
}

void kthread_exit(int status)
{
    thread_exit_current(status);
}

#ifdef THREAD_HOST_TEST
void thread_host_finish(int tid, int status)
{
    thread_mark_zombie(tid, status);
}
#endif

/* --- Mutex / semaphore primitives ------------------------------------- */

void thread_mutex_init(thread_mutex_t *m)
{
    if (!m)
        return;
    m->locked = 0;
    m->owner = 0;
}

int thread_mutex_trylock(thread_mutex_t *m)
{
    uint32_t flags;
    int ok = -1;

    if (!m)
        return -1;
    flags = thread_irq_save();
    if (!m->locked) {
        m->locked = 1;
        m->owner = thread_current_tid();
        ok = 0;
    }
    thread_irq_restore(flags);
    return ok;
}

void thread_mutex_lock(thread_mutex_t *m)
{
    if (!m)
        return;
#ifdef THREAD_HOST_TEST
    (void)thread_mutex_trylock(m);
#else
    while (thread_mutex_trylock(m) != 0)
        THREAD_YIELD();
#endif
}

void thread_mutex_unlock(thread_mutex_t *m)
{
    uint32_t flags;

    if (!m)
        return;
    flags = thread_irq_save();
    m->locked = 0;
    m->owner = 0;
    thread_irq_restore(flags);
}

void thread_sem_init(thread_sem_t *s, int initial)
{
    if (!s)
        return;
    s->count = initial < 0 ? 0 : initial;
}

int thread_sem_trywait(thread_sem_t *s)
{
    uint32_t flags;
    int ok = -1;

    if (!s)
        return -1;
    flags = thread_irq_save();
    if (s->count > 0) {
        s->count--;
        ok = 0;
    }
    thread_irq_restore(flags);
    return ok;
}

void thread_sem_wait(thread_sem_t *s)
{
    if (!s)
        return;
#ifdef THREAD_HOST_TEST
    (void)thread_sem_trywait(s);
#else
    while (thread_sem_trywait(s) != 0)
        THREAD_YIELD();
#endif
}

void thread_sem_post(thread_sem_t *s)
{
    uint32_t flags;

    if (!s)
        return;
    flags = thread_irq_save();
    if (s->count < 0x7FFFFFFF)
        s->count++;
    thread_irq_restore(flags);
}

/* --- Kernel-backed synchronization handles for pthreads ---------------- */

#define THREAD_SYNC_MAX 24

static thread_mutex_t g_mutex_handles[THREAD_SYNC_MAX];
static uint8_t g_mutex_used[THREAD_SYNC_MAX];
static thread_sem_t g_sem_handles[THREAD_SYNC_MAX];
static uint8_t g_sem_used[THREAD_SYNC_MAX];

int thread_mutex_create(void)
{
    for (int i = 0; i < THREAD_SYNC_MAX; i++) {
        if (!g_mutex_used[i]) {
            g_mutex_used[i] = 1;
            thread_mutex_init(&g_mutex_handles[i]);
            return i + 1;
        }
    }
    return -1;
}

static thread_mutex_t *thread_mutex_lookup(int handle)
{
    int idx = handle - 1;
    if (idx < 0 || idx >= THREAD_SYNC_MAX || !g_mutex_used[idx])
        return 0;
    return &g_mutex_handles[idx];
}

int thread_mutex_lock_handle(int handle)
{
    thread_mutex_t *m = thread_mutex_lookup(handle);
    if (!m)
        return -1;
    thread_mutex_lock(m);
    return 0;
}

int thread_mutex_trylock_handle(int handle)
{
    thread_mutex_t *m = thread_mutex_lookup(handle);
    if (!m)
        return -1;
    return thread_mutex_trylock(m);
}

int thread_mutex_unlock_handle(int handle)
{
    thread_mutex_t *m = thread_mutex_lookup(handle);
    if (!m)
        return -1;
    thread_mutex_unlock(m);
    return 0;
}

int thread_mutex_destroy_handle(int handle)
{
    thread_mutex_t *m = thread_mutex_lookup(handle);
    int idx = handle - 1;
    if (!m)
        return -1;
    if (m->locked)
        return -1;
    g_mutex_used[idx] = 0;
    return 0;
}

int thread_sem_create(int initial)
{
    if (initial < 0)
        return -1;
    for (int i = 0; i < THREAD_SYNC_MAX; i++) {
        if (!g_sem_used[i]) {
            g_sem_used[i] = 1;
            thread_sem_init(&g_sem_handles[i], initial);
            return i + 1;
        }
    }
    return -1;
}

static thread_sem_t *thread_sem_lookup(int handle)
{
    int idx = handle - 1;
    if (idx < 0 || idx >= THREAD_SYNC_MAX || !g_sem_used[idx])
        return 0;
    return &g_sem_handles[idx];
}

int thread_sem_wait_handle(int handle)
{
    thread_sem_t *s = thread_sem_lookup(handle);
    if (!s)
        return -1;
    thread_sem_wait(s);
    return 0;
}

int thread_sem_trywait_handle(int handle)
{
    thread_sem_t *s = thread_sem_lookup(handle);
    if (!s)
        return -1;
    return thread_sem_trywait(s);
}

int thread_sem_post_handle(int handle)
{
    thread_sem_t *s = thread_sem_lookup(handle);
    if (!s)
        return -1;
    thread_sem_post(s);
    return 0;
}

int thread_sem_destroy_handle(int handle)
{
    int idx = handle - 1;
    if (!thread_sem_lookup(handle))
        return -1;
    g_sem_used[idx] = 0;
    return 0;
}
