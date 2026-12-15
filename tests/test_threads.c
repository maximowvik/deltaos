/* tests/test_threads.c — host-тест таблицы потоков, TLS и sync (1.5.2). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/thread.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int worker_entry(void *arg)
{
    (void)arg;
    return 7;
}

static int test_kthreads_and_tls(void)
{
    uint32_t v = 0;
    int s1 = -1, s2 = -1;

    thread_init();
    CHECK(kthread_create("bad", 0, 0, 120) == -1, "null entry rejected");

    int t1 = kthread_create("a", worker_entry, 0, 120);
    int t2 = kthread_create("b", worker_entry, 0, 120);
    CHECK(t1 > 0 && t2 > 0 && t1 != t2, "create two kthreads");
    CHECK(thread_find(t1) && thread_find(t2), "threads found");
    CHECK(thread_find(t1)->pid == 0 && !thread_find(t1)->is_user,
          "kernel thread metadata");

    CHECK(thread_tls_set_tid(t1, 0, 0x1111u) == 0, "tls set t1");
    CHECK(thread_tls_set_tid(t2, 0, 0x2222u) == 0, "tls set t2");
    CHECK(thread_tls_get_tid(t1, 0, &v) == 0 && v == 0x1111u,
          "tls isolated t1");
    CHECK(thread_tls_get_tid(t2, 0, &v) == 0 && v == 0x2222u,
          "tls isolated t2");
    CHECK(thread_tls_get_tid(t1, THREAD_TLS_SLOTS, &v) == -1,
          "tls key bounds");
    CHECK(thread_tls_get_tid(999, 0, &v) == -1, "tls bad tid");

    thread_host_finish(t1, 11);
    thread_host_finish(t2, 22);
    CHECK(kthread_join(t1, &s1) == 0 && s1 == 11, "join t1 status");
    CHECK(kthread_join(t2, &s2) == 0 && s2 == 22, "join t2 status");
    CHECK(thread_find(t1) == 0 && thread_find(t2) == 0,
          "joined records freed");
    CHECK(kthread_join(t1, &s1) == -1, "double join rejected");
    return 0;
}

static int test_user_thread_records(void)
{
    int s = -1;
    int t = thread_alloc_user(5, "worker", 0, 1);
    CHECK(t > 0, "alloc user thread");
    CHECK(thread_find(t)->pid == 5 && thread_find(t)->is_user,
          "user thread metadata");
    CHECK(thread_set_task_stack(t, 55, 0x1000, 0x2000) == 0,
          "set user task/stack");
    CHECK(thread_user_join(5, t, &s) == -1, "live thread join blocks");
    thread_host_finish(t, 33);
    CHECK(thread_user_join(5, t, &s) == 0 && s == 33, "user join status");
    CHECK(thread_find(t) == 0, "user thread reaped");

    int d = thread_alloc_user(5, "detached", 0, 0);
    CHECK(d > 0, "alloc detached");
    CHECK(thread_user_join(5, d, &s) == -1, "detached not joinable");
    CHECK(thread_user_detach(5, d) == -1, "already detached");
    thread_host_finish(d, 44);
    thread_free_pid(5);
    CHECK(thread_find(d) == 0, "thread_free_pid clears");
    return 0;
}

static int test_sync_primitives(void)
{
    thread_mutex_t m;
    thread_sem_t sem;
    int h;

    thread_mutex_init(&m);
    CHECK(thread_mutex_trylock(&m) == 0, "mutex first trylock");
    CHECK(thread_mutex_trylock(&m) == -1, "mutex contended trylock");
    thread_mutex_unlock(&m);
    CHECK(thread_mutex_trylock(&m) == 0, "mutex unlocked");
    thread_mutex_unlock(&m);

    thread_sem_init(&sem, 2);
    CHECK(thread_sem_trywait(&sem) == 0, "sem wait 1");
    CHECK(thread_sem_trywait(&sem) == 0, "sem wait 2");
    CHECK(thread_sem_trywait(&sem) == -1, "sem empty");
    thread_sem_post(&sem);
    CHECK(thread_sem_trywait(&sem) == 0, "sem post/wait");

    h = thread_mutex_create();
    CHECK(h > 0, "mutex handle create");
    CHECK(thread_mutex_lock_handle(h) == 0, "mutex handle lock");
    CHECK(thread_mutex_trylock_handle(h) == -1, "mutex handle busy");
    CHECK(thread_mutex_unlock_handle(h) == 0, "mutex handle unlock");
    CHECK(thread_mutex_destroy_handle(h) == 0, "mutex handle destroy");
    CHECK(thread_mutex_lock_handle(h) == -1, "destroyed handle invalid");

    h = thread_sem_create(1);
    CHECK(h > 0, "sem handle create");
    CHECK(thread_sem_trywait_handle(h) == 0, "sem handle trywait");
    CHECK(thread_sem_trywait_handle(h) == -1, "sem handle empty");
    CHECK(thread_sem_post_handle(h) == 0, "sem handle post");
    CHECK(thread_sem_trywait_handle(h) == 0, "sem handle wait after post");
    CHECK(thread_sem_destroy_handle(h) == 0, "sem handle destroy");
    CHECK(thread_sem_create(-1) == -1, "negative sem rejected");
    return 0;
}

int main(void)
{
    if (test_kthreads_and_tls() != 0)
        return 1;
    if (test_user_thread_records() != 0)
        return 1;
    if (test_sync_primitives() != 0)
        return 1;
    printf("PASS: thread table, kernel threads, TLS, mutex and semaphore\n");
    return 0;
}
