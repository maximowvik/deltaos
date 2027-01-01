#ifndef KERNEL_THREAD_H
#define KERNEL_THREAD_H

#include <stdint.h>

/* kernel/thread.h — потоки (TODO 1.5.2).
 *
 * Единая таблица потоков: kernel threads (kthread_create/join/exit) и
 * user threads (pthreads-совместимый слой в programs/common/pthread.h).
 * Каждый поток привязан к задаче планировщика; user-потоки одного
 * процесса разделяют vm_space/page_dir, но имеют собственный стек.
 * TLS — per-thread массив из THREAD_TLS_SLOTS 32-битных слотов
 * (SYS_TLS_GET/SYS_TLS_SET, pthread_getspecific/setspecific).
 */

#define THREAD_MAX         64
#define THREAD_NAME_MAX    32
#define THREAD_TLS_SLOTS   16
#define THREAD_STACK_PAGES 16u

typedef enum {
    THREAD_STATE_FREE = 0,
    THREAD_STATE_READY,
    THREAD_STATE_RUNNING,
    THREAD_STATE_ZOMBIE
} thread_state_t;

typedef struct thread {
    int tid;
    int pid;                    /* 0 for kernel thread */
    int task_id;                /* scheduler task id */
    thread_state_t state;
    int exit_code;
    int joinable;
    int is_user;
    int is_main;
    char name[THREAD_NAME_MAX];
    int (*kentry)(void *);
    void *karg;
    uint32_t user_start;
    uint32_t user_arg;
    uint32_t user_stack_base;
    uint32_t user_stack_size;
    uint32_t tls_values[THREAD_TLS_SLOTS];
} thread_t;

/* Kernel mutex / semaphore (blocking via sched_yield). */
typedef struct thread_mutex {
    volatile int locked;
    volatile int owner;
} thread_mutex_t;

typedef struct thread_sem {
    volatile int count;
} thread_sem_t;

void thread_init(void);

/* Kernel threads. Return 1-based thread id or -1; join writes exit status
 * and returns 0, or -1 if the thread is missing/detached/self. */
int kthread_create(const char *name, int (*entry)(void *), void *arg,
                   int priority);
void kthread_exit(int status) __attribute__((noreturn));
int kthread_join(int tid, int *status_out);
int kthread_self(void);
/* 1, если поток уже завершился (zombie) и join может его забрать. */
int thread_join_ready(int tid);

/* Thread table / user-thread bookkeeping (used by process.c and syscalls). */
thread_t *thread_find(int tid);
thread_t *thread_current(void);
int thread_current_tid(void);
int thread_pid_for_task(int task_id);
int thread_alloc_user(int pid, const char *name, int is_main, int joinable);
int thread_register_main(int pid, int task_id);
void thread_inherit_tls(int tid);
int thread_set_task_stack(int tid, int task_id, uint32_t stack_base,
                          uint32_t stack_size);
void thread_mark_running(int tid);
void thread_mark_zombie(int tid, int status);
void thread_mark_current_exit(int status);
void thread_free(int tid);
void thread_free_pid(int pid);
void thread_exit_current(int status) __attribute__((noreturn));
int thread_user_join(int pid, int tid, int *status_out);
int thread_user_detach(int pid, int tid);

/* Per-thread TLS (keys 0..THREAD_TLS_SLOTS-1). */
int thread_tls_get_tid(int tid, int key, uint32_t *value_out);
int thread_tls_set_tid(int tid, int key, uint32_t value);
int thread_tls_get_current(int key, uint32_t *value_out);
int thread_tls_set_current(int key, uint32_t value);
int kthread_tls_get(int key, uint32_t *value_out);
int kthread_tls_set(int key, uint32_t value);

/* Kernel synchronization primitives. */
void thread_mutex_init(thread_mutex_t *m);
int thread_mutex_trylock(thread_mutex_t *m);
void thread_mutex_lock(thread_mutex_t *m);
void thread_mutex_unlock(thread_mutex_t *m);
void thread_sem_init(thread_sem_t *s, int initial);
int thread_sem_trywait(thread_sem_t *s);
void thread_sem_wait(thread_sem_t *s);
void thread_sem_post(thread_sem_t *s);

/* Kernel-backed handles for user pthread mutex/semaphore syscalls. */
int thread_mutex_create(void);
int thread_mutex_lock_handle(int handle);
int thread_mutex_trylock_handle(int handle);
int thread_mutex_unlock_handle(int handle);
int thread_mutex_destroy_handle(int handle);
int thread_sem_create(int initial);
int thread_sem_wait_handle(int handle);
int thread_sem_trywait_handle(int handle);
int thread_sem_post_handle(int handle);
int thread_sem_destroy_handle(int handle);

#ifdef THREAD_HOST_TEST
void thread_host_finish(int tid, int status);
#endif

#endif /* KERNEL_THREAD_H */
