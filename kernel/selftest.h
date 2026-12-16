#ifndef KERNEL_SELFTEST_H
#define KERNEL_SELFTEST_H

enum {
    SELFTEST_SCHED = 0,
    SELFTEST_MLFQ = 1,
    SELFTEST_SMP = 2,
    SELFTEST_PROC = 3,
    SELFTEST_KTHREAD = 4,
    SELFTEST_COUNT = 5
};

int selftest_run(unsigned int id);

#endif
