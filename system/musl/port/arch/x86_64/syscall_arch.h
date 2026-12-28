#ifndef _DELTAOS_SYSCALL_ARCH_H
#define _DELTAOS_SYSCALL_ARCH_H

/* DeltaOS, x86_64: musl syscall entry. Все вызовы уходят в
 * __deltaos_syscall(), который транслирует Linux-номера SYS_* в
 * syscall-номера DeltaOS (kernel/syscall.h) и при необходимости
 * преобразует аргументы/результаты. */
#define __SYSCALL_LL_E(x) (x)
#define __SYSCALL_LL_O(x) (x)

extern long __deltaos_syscall(long n, long a1, long a2, long a3,
                              long a4, long a5, long a6);

static inline long __syscall0(long n)
{
    return __deltaos_syscall(n, 0, 0, 0, 0, 0, 0);
}

static inline long __syscall1(long n, long a1)
{
    return __deltaos_syscall(n, a1, 0, 0, 0, 0, 0);
}

static inline long __syscall2(long n, long a1, long a2)
{
    return __deltaos_syscall(n, a1, a2, 0, 0, 0, 0);
}

static inline long __syscall3(long n, long a1, long a2, long a3)
{
    return __deltaos_syscall(n, a1, a2, a3, 0, 0, 0);
}

static inline long __syscall4(long n, long a1, long a2, long a3, long a4)
{
    return __deltaos_syscall(n, a1, a2, a3, a4, 0, 0);
}

static inline long __syscall5(long n, long a1, long a2, long a3, long a4,
                              long a5)
{
    return __deltaos_syscall(n, a1, a2, a3, a4, a5, 0);
}

static inline long __syscall6(long n, long a1, long a2, long a3, long a4,
                              long a5, long a6)
{
    return __deltaos_syscall(n, a1, a2, a3, a4, a5, a6);
}

#define IPC_64 0

#endif
