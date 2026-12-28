/* deltaos_clone.c — мост musl __clone() на DeltaOS SYS_THREAD_CREATE.
 *
 * Kernel proc_user_thread_create создаёт поток с собственным стеком ядра
 * и запускает trampoline с RDI=arg, R12=start. Мы размещаем небольшой
 * bridge-объект в области стека musl (kernel-стек отдельный, поэтому
 * область остаётся валидной до старта потока), а в новом потоке
 * устанавливаем per-thread TP через SYS_TLS_SET и вызываем musl start. */
#include <stdint.h>
#include <stddef.h>
#include <errno.h>

#define DELTA_SYS_THREAD_CREATE 65
#define DELTA_SYS_THREAD_SELF   68
#define DELTA_SYS_TLS_SET       71
#define DELTA_SYS_THREAD_EXIT   66
#define DELTA_TLS_TP_KEY        15

extern long __deltaos_raw_syscall(long nr, long a1, long a2, long a3,
                                  long a4, long a5, long a6);

struct deltaos_clone_bridge {
    void *func;
    void *arg;
    void *tls;
    int *ptid;
    int *ctid;
    int flags;
};

__asm__(
    ".text\n"
    ".global __deltaos_thread_trampoline\n"
    ".hidden __deltaos_thread_trampoline\n"
    ".type __deltaos_thread_trampoline,@function\n"
    "__deltaos_thread_trampoline:\n"
    "\tandq $-16, %rsp\n"
    "\tcall *%r12\n"
    "\tmovl %eax, %edi\n"
    "\tmovl $66, %eax\n"
    "\tsyscall\n"
    "1:\tjmp 1b\n"
);

extern void __deltaos_thread_trampoline(void);

static int deltaos_clone_thread(void *p)
{
    struct deltaos_clone_bridge *b = (struct deltaos_clone_bridge *)p;
    long tid;
    int (*fn)(void *);
    int rc;

    if (!b)
        return 0;
    tid = __deltaos_raw_syscall(DELTA_SYS_THREAD_SELF, 0, 0, 0, 0, 0, 0);
    if (tid > 0 && b->ptid)
        *b->ptid = (int)tid;
    if (b->tls)
        (void)__deltaos_raw_syscall(DELTA_SYS_TLS_SET, DELTA_TLS_TP_KEY,
                                    (long)(uintptr_t)b->tls, 0, 0, 0, 0);
    fn = (int (*)(void *))b->func;
    rc = fn ? fn(b->arg) : 0;
    if (b->ctid)
        *b->ctid = 0;
    return rc;
}

int __deltaos_clone(int (*func)(void *), void *stack, int flags, void *arg,
                    int *ptid, void *tls, int *ctid)
{
    struct deltaos_clone_bridge *b;
    uintptr_t sp;
    long r;
    int tid;

    if (!func || !stack)
        return -EFAULT;
    sp = (uintptr_t)stack;
    sp -= (uintptr_t)sizeof(*b);
    sp &= ~(uintptr_t)15;
    b = (struct deltaos_clone_bridge *)sp;
    b->func = (void *)func;
    b->arg = arg;
    b->tls = tls;
    b->ptid = ptid;
    b->ctid = ctid;
    b->flags = flags;

    r = __deltaos_raw_syscall(DELTA_SYS_THREAD_CREATE,
                              (long)(uintptr_t)deltaos_clone_thread,
                              (long)(uintptr_t)b,
                              (long)(uintptr_t)__deltaos_thread_trampoline,
                              0, 0, 0);
    tid = (int)(int32_t)r;
    if (tid <= 0)
        return -1;
    if (ptid)
        *ptid = tid;
    return tid;
}
