/* threads — пользовательский тест pthreads/TLS/mutex/semaphore (TODO 1.5.2). */

#include "libdelta.h"
#include "pthread.h"
#include "semaphore.h"

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static int fails;

static void check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
}

#define NTHREADS 3

struct job {
    int idx;
};

static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static sem_t sem;
static pthread_key_t tls_key;
static volatile int counter;
static volatile int self_seen[NTHREADS];
static struct job jobs[NTHREADS];

static void *worker(void *arg)
{
    struct job *j = (struct job *)arg;
    int idx = j->idx;
    uintptr_t expected = (uintptr_t)(0x100 + idx);

    if (pthread_setspecific(tls_key, (const void *)expected) != 0)
        return (void *)(uintptr_t)90;
    self_seen[idx] = (int)pthread_self();

    for (int i = 0; i < 50; i++) {
        if (pthread_mutex_lock(&mtx) != 0)
            return (void *)(uintptr_t)91;
        counter++;
        if (pthread_mutex_unlock(&mtx) != 0)
            return (void *)(uintptr_t)92;
        if ((i % 7) == 0)
            delta_yield();
    }

    if ((uintptr_t)pthread_getspecific(tls_key) != expected)
        return (void *)(uintptr_t)93;
    if (sem_post(&sem) != 0)
        return (void *)(uintptr_t)94;
    return (void *)(uintptr_t)(100 + idx);
}

int delta_main(unsigned drive)
{
    pthread_t main_self, tids[NTHREADS];
    pthread_attr_t attr;
    void *ret = 0;

    (void)drive;
    main_self = pthread_self();
    check(main_self > 0, "pthread_self main");

    check(pthread_key_create(&tls_key, 0) == 0, "pthread_key_create");
    check(pthread_setspecific(tls_key, (const void *)0x777) == 0,
          "main setspecific");
    check(pthread_mutex_init(&mtx, 0) == 0, "mutex init");
    check(sem_init(&sem, 0, 0) == 0, "sem init");
    check(pthread_attr_init(&attr) == 0, "attr init");
    check(pthread_attr_setstacksize(&attr, 16384) == 0, "attr stacksize");
    counter = 0;

    for (int i = 0; i < NTHREADS; i++) {
        jobs[i].idx = i;
        self_seen[i] = 0;
        check(pthread_create(&tids[i], &attr, worker, &jobs[i]) == 0,
              "pthread_create");
    }
    pthread_attr_destroy(&attr);

    for (int i = 0; i < NTHREADS; i++) {
        ret = 0;
        check(pthread_join(tids[i], &ret) == 0, "pthread_join");
        check((uintptr_t)ret == (uintptr_t)(100 + i), "join retval");
    }

    check(counter == NTHREADS * 50, "mutex counter");
    check((uintptr_t)pthread_getspecific(tls_key) == 0x777,
          "main TLS isolated");
    for (int i = 0; i < NTHREADS; i++) {
        check(self_seen[i] > 0, "worker self tid");
        check(self_seen[i] != main_self, "worker tid differs from main");
        for (int j = i + 1; j < NTHREADS; j++)
            check(self_seen[i] != self_seen[j], "worker tids unique");
    }

    for (int i = 0; i < NTHREADS; i++)
        check(sem_wait(&sem) == 0, "sem_wait");
    check(sem_trywait(&sem) != 0, "sem empty after waits");
    check(sem_destroy(&sem) == 0, "sem_destroy");
    check(pthread_mutex_destroy(&mtx) == 0, "mutex destroy");

    if (fails) {
        say("THREAD TEST: FAIL\n");
        return 1;
    }
    say("THREAD TEST: PASS threads=3 counter=150 tls=ok sem=ok\n");
    return 0;
}
