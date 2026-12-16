#include "selftest.h"
#include "drivers/video/vga.h"
#include "printk.h"
#include "sched.h"
#include "smp.h"
#include "process.h"
#include "thread.h"
#include <stdint.h>

static inline uint8_t selftest_inb(uint16_t port)
{
    uint8_t val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void selftest_outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static void selftest_serial(const char *s)
{
    while (*s) {
        uint16_t port = 0x3F8;
        while (!(selftest_inb(port + 5) & 0x20)) { }
        selftest_outb(port, (uint8_t)*s++);
    }
}

static void selftest_print(const char *s, unsigned short fg)
{
    print_string(s, fg, COLOR_DEFAULT);
    selftest_serial(s);
}

static volatile uint32_t sched_test_a;
static volatile uint32_t sched_test_b;
static volatile int sched_test_done_a;
static volatile int sched_test_done_b;
static volatile uint32_t mlfq_test_high;
static volatile uint32_t mlfq_test_low;
static volatile int mlfq_test_done_high;
static volatile int mlfq_test_done_low;
static volatile int mlfq_test_first;
static volatile int mlfq_test_started;

static void sched_test_worker_a(void *arg)
{
    (void)arg;
    for (uint32_t i = 0; i < 4000000u; i++)
        sched_test_a++;
    sched_test_done_a = 1;
}

static void sched_test_worker_b(void *arg)
{
    (void)arg;
    for (uint32_t i = 0; i < 4000000u; i++)
        sched_test_b++;
    sched_test_done_b = 1;
}

static int selftest_sched(void)
{
    uint32_t before = sched_preempt_count();
    int ida, idb, ok;
    char buf[192];

    sched_test_a = sched_test_b = 0;
    sched_test_done_a = sched_test_done_b = 0;
    ida = sched_create_task("worker-a", sched_test_worker_a, 0);
    idb = sched_create_task("worker-b", sched_test_worker_b, 0);
    if (ida < 0 || idb < 0) {
        selftest_print("SCHED TEST: FAIL create\n", VGA_LIGHTRED);
        return 1;
    }
    while (!sched_test_done_a || !sched_test_done_b)
        sched_yield();

    ok = sched_test_a > 0 && sched_test_b > 0 &&
         sched_preempt_count() > before;
    ksnprintf(buf, sizeof(buf),
              "SCHED TEST: %s a=%u b=%u switches=%u preempts=%u\n",
              ok ? "PASS" : "FAIL",
              (unsigned)sched_test_a, (unsigned)sched_test_b,
              sched_switch_count(), sched_preempt_count());
    selftest_print(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
    return ok ? 0 : 1;
}

static void mlfq_test_worker_high(void *arg)
{
    (void)arg;
    if (mlfq_test_first == 0)
        mlfq_test_first = 1;
    while (!mlfq_test_started)
        sched_yield();
    for (uint32_t i = 0; i < 2000000u; i++)
        mlfq_test_high++;
    mlfq_test_done_high = 1;
}

static void mlfq_test_worker_low(void *arg)
{
    (void)arg;
    if (mlfq_test_first == 0)
        mlfq_test_first = 2;
    while (!mlfq_test_started)
        sched_yield();
    for (uint32_t i = 0; i < 2000000u; i++)
        mlfq_test_low++;
    mlfq_test_done_low = 1;
}

static int selftest_mlfq(void)
{
    uint32_t dem_before = sched_demotion_count();
    uint32_t prom_before = sched_promotion_count();
    uint32_t age_before = sched_aging_count();
    int idh, idl, ok;
    char buf[256];

    mlfq_test_high = mlfq_test_low = 0;
    mlfq_test_done_high = mlfq_test_done_low = 0;
    mlfq_test_first = 0;
    mlfq_test_started = 0;

    idh = sched_create_task_prio("mlfq-high", mlfq_test_worker_high, 0,
                                 SCHED_PRIO_DEFAULT - 50);
    idl = sched_create_task_prio("mlfq-low", mlfq_test_worker_low, 0,
                                 SCHED_PRIO_MAX);
    if (idh < 0 || idl < 0) {
        selftest_print("MLFQ TEST: FAIL create\n", VGA_LIGHTRED);
        return 1;
    }
    mlfq_test_started = 1;
    while (!mlfq_test_done_high || !mlfq_test_done_low)
        sched_yield();

    ok = mlfq_test_first == 1 &&
         mlfq_test_high > 0 && mlfq_test_low > 0 &&
         sched_demotion_count() > dem_before &&
         sched_promotion_count() > prom_before &&
         sched_aging_count() > age_before;
    ksnprintf(buf, sizeof(buf),
              "MLFQ TEST: %s first=%d hi=%u lo=%u dem=%u prom=%u aging=%u\n",
              ok ? "PASS" : "FAIL", mlfq_test_first,
              (unsigned)mlfq_test_high, (unsigned)mlfq_test_low,
              (unsigned)sched_demotion_count(),
              (unsigned)sched_promotion_count(),
              (unsigned)sched_aging_count());
    selftest_print(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
    return ok ? 0 : 1;
}

#define SMP_TEST_WORKERS 5
static volatile uint32_t smp_test_counts[SMP_TEST_WORKERS];
static volatile int smp_test_done[SMP_TEST_WORKERS];

static void smp_test_worker(void *arg)
{
    uint32_t idx = (uint32_t)(uintptr_t)arg;
    if (idx >= SMP_TEST_WORKERS)
        return;
    for (uint32_t i = 0; i < 200000u; i++)
        smp_test_counts[idx]++;
    smp_test_done[idx] = 1;
}

static int selftest_smp(void)
{
    int cpus = sched_cpu_count();
    int ids[SMP_TEST_WORKERS];
    int base_ready0, base_ready1, ready0, ready1;
    uint32_t moved_before = sched_balance_count();
    uint32_t moved_delta;
    int ok = 1;
    char buf[256];

    if (cpus < 2) {
        ksnprintf(buf, sizeof(buf), "SMP TEST: SKIP cpus=%d\n", cpus);
        selftest_print(buf, VGA_YELLOW);
        return 2;
    }
    base_ready0 = sched_cpu_ready_count(0);
    base_ready1 = sched_cpu_ready_count(1);
    for (int i = 0; i < SMP_TEST_WORKERS; i++) {
        smp_test_counts[i] = 0;
        smp_test_done[i] = 0;
        ids[i] = sched_create_task("smp-worker", smp_test_worker,
                                   (void *)(uintptr_t)i);
        if (ids[i] < 0)
            ok = 0;
    }
    if (!ok) {
        selftest_print("SMP TEST: FAIL create\n", VGA_LIGHTRED);
        return 1;
    }

    for (int i = 0; i < SMP_TEST_WORKERS; i++) {
        if (sched_set_affinity(ids[i], 0x2u) != 0)
            ok = 0;
    }
    if (sched_cpu_ready_count(1) != base_ready1 + SMP_TEST_WORKERS ||
        sched_cpu_ready_count(0) != base_ready0)
        ok = 0;
    for (int i = 0; i < SMP_TEST_WORKERS; i++) {
        if (sched_set_affinity(ids[i], 0x3u) != 0)
            ok = 0;
    }
    (void)sched_balance();
    moved_delta = sched_balance_count() - moved_before;
    if (moved_delta == 0 ||
        sched_cpu_ready_count(0) <= base_ready0 ||
        sched_cpu_ready_count(1) <= base_ready1)
        ok = 0;

    for (int i = 0; i < SMP_TEST_WORKERS; i++) {
        if (sched_set_affinity(ids[i], 0x1u) != 0)
            ok = 0;
    }
    if (sched_cpu_ready_count(1) != base_ready1 ||
        sched_cpu_ready_count(0) != base_ready0 + SMP_TEST_WORKERS)
        ok = 0;

    for (int i = 0; i < SMP_TEST_WORKERS; i++) {
        while (!smp_test_done[i])
            sched_yield();
        if (smp_test_counts[i] == 0)
            ok = 0;
    }

    ready0 = sched_cpu_ready_count(0) - base_ready0;
    ready1 = sched_cpu_ready_count(1) - base_ready1;
    if (ready0 < 0)
        ready0 = 0;
    if (ready1 < 0)
        ready1 = 0;
    ksnprintf(buf, sizeof(buf),
              "SMP TEST: %s cpus=%d moved=%u ready0=%d ready1=%d\n",
              ok ? "PASS" : "FAIL", cpus, moved_delta, ready0, ready1);
    selftest_print(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
    return ok ? 0 : 1;
}

static volatile uint32_t proc_test_ran_a;
static volatile uint32_t proc_test_ran_b;

static int proc_test_worker_a(void *arg)
{
    (void)arg;
    proc_test_ran_a++;
    return 11;
}

static int proc_test_worker_b(void *arg)
{
    (void)arg;
    proc_test_ran_b++;
    return 22;
}

static int selftest_proc(void)
{
    int self = proc_current_pid();
    int p1 = -1, p2 = -1, status = 0;
    int reaped = 0, seen_a = 0, seen_b = 0, started = 0;
    int ok = 1;
    int guard = 0;
    char buf[256];

    if (self <= 1 || proc_getppid(self) < 0)
        ok = 0;
    proc_test_ran_a = proc_test_ran_b = 0;
    if (ok) {
        p1 = proc_fork(self);
        p2 = proc_fork(self);
        if (p1 <= 1 || p2 <= 1 || p1 == p2)
            ok = 0;
    }
    if (ok) {
        if (proc_getppid(p1) != self || proc_getppid(p2) != self)
            ok = 0;
        if (proc_exec(p1, "proc-a", proc_test_worker_a, 0) != 0)
            ok = 0;
        if (proc_exec(p2, "proc-b", proc_test_worker_b, 0) != 0)
            ok = 0;
        if (proc_setpgid(self, p1, p1) != 0)
            ok = 0;
        if (proc_setpgid(self, p2, p1) != 0)
            ok = 0;
        if (proc_getpgid(p1) != p1 || proc_getpgid(p2) != p1 ||
            proc_group_count(p1) != 2)
            ok = 0;
        if (proc_start(p1, SCHED_PRIO_DEFAULT) >= 0)
            started++;
        else
            ok = 0;
        if (proc_start(p2, SCHED_PRIO_DEFAULT) >= 0)
            started++;
        else
            ok = 0;
    }

    while (reaped < started && guard < 2000000) {
        int r = proc_wait(self, -p1, &status);
        if (r > 0) {
            reaped++;
            if (status == 11)
                seen_a = 1;
            else if (status == 22)
                seen_b = 1;
            else
                ok = 0;
        } else if (r == 0) {
            sched_yield();
            guard++;
        } else {
            break;
        }
    }
    if (started != 2 || reaped != 2 || !seen_a || !seen_b)
        ok = 0;
    if (proc_test_ran_a != 1 || proc_test_ran_b != 1)
        ok = 0;
    if (p1 > 0 && proc_group_count(p1) != 0)
        ok = 0;
    if (p1 > 0 && proc_wait(self, -p1, &status) != -1)
        ok = 0;
    if (proc_current_pid() != self)
        ok = 0;
    if (proc_getppid(self) < 0)
        ok = 0;

    ksnprintf(buf, sizeof(buf),
              "PROC TEST: %s forked=2 exec=2 waited=%d pgid=%d\n",
              ok ? "PASS" : "FAIL", reaped, p1);
    selftest_print(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
    return ok ? 0 : 1;
}

static volatile uint32_t kthread_test_counter;
static thread_mutex_t kthread_test_mutex;
static thread_sem_t kthread_test_sem;

static int kthread_test_worker_a(void *arg)
{
    uint32_t tls = 0;
    (void)arg;
    if (kthread_tls_set(0, 0xA1B2C3D4u) != 0)
        return 90;
    for (int i = 0; i < 30; i++) {
        thread_mutex_lock(&kthread_test_mutex);
        kthread_test_counter++;
        thread_mutex_unlock(&kthread_test_mutex);
        if ((i % 3) == 0)
            sched_yield();
    }
    if (kthread_tls_get(0, &tls) != 0 || tls != 0xA1B2C3D4u)
        return 91;
    thread_sem_post(&kthread_test_sem);
    return 11;
}

static int kthread_test_worker_b(void *arg)
{
    uint32_t tls = 0;
    (void)arg;
    if (kthread_tls_set(0, 0x5A5A5A5Au) != 0)
        return 92;
    for (int i = 0; i < 30; i++) {
        thread_mutex_lock(&kthread_test_mutex);
        kthread_test_counter++;
        thread_mutex_unlock(&kthread_test_mutex);
        if ((i % 2) == 0)
            sched_yield();
    }
    if (kthread_tls_get(0, &tls) != 0 || tls != 0x5A5A5A5Au)
        return 93;
    thread_sem_post(&kthread_test_sem);
    return 22;
}

static int selftest_kthread(void)
{
    char buf[256];
    int ok = 1;
    int a = -1, b = -1;
    int sa = 0, sb = 0;

    kthread_test_counter = 0;
    thread_mutex_init(&kthread_test_mutex);
    thread_sem_init(&kthread_test_sem, 0);

    a = kthread_create("kwa", kthread_test_worker_a, 0, SCHED_PRIO_DEFAULT);
    b = kthread_create("kwb", kthread_test_worker_b, 0, SCHED_PRIO_DEFAULT);
    if (a <= 0 || b <= 0)
        ok = 0;
    if (ok) {
        if (kthread_join(a, &sa) != 0 || sa != 11)
            ok = 0;
        if (kthread_join(b, &sb) != 0 || sb != 22)
            ok = 0;
    }
    if (kthread_test_counter != 60)
        ok = 0;
    thread_sem_wait(&kthread_test_sem);
    thread_sem_wait(&kthread_test_sem);
    if (thread_sem_trywait(&kthread_test_sem) == 0)
        ok = 0;

    ksnprintf(buf, sizeof(buf),
              "KTHREAD TEST: %s threads=2 mutex=%u sem=ok\n",
              ok ? "PASS" : "FAIL", (unsigned)kthread_test_counter);
    selftest_print(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
    return ok ? 0 : 1;
}

int selftest_run(unsigned int id)
{
    switch (id) {
    case SELFTEST_SCHED:
        return selftest_sched();
    case SELFTEST_MLFQ:
        return selftest_mlfq();
    case SELFTEST_SMP:
        return selftest_smp();
    case SELFTEST_PROC:
        return selftest_proc();
    case SELFTEST_KTHREAD:
        return selftest_kthread();
    default:
        return -1;
    }
}
