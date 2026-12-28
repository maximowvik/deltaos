/* deltaos_extras.c — служебный слой порта musl для DeltaOS:
 * - сырой syscall и per-thread thread pointer (TLS-слот ядра),
 * - futex (пробуждение через epoch, ожидание с проверкой слова/таймаута),
 * - POSIX-сигналы: таблица sigaction, маска, доставка на границах syscall.
 *
 * Сигналы от других процессов приходят через kernel SYS_SIGNAL/SYS_KILL.
 * Ядро вызывает установленный handler в context текущего syscall-возврата;
 * для этого используется крошечный __deltaos_signal_trampoline, который
 * только выставляет бит в памяти процесса. Реальный пользовательский
 * обработчик вызывается ниже, уже вне ядра, из __deltaos_syscall(). */
#include <stdint.h>
#include <stddef.h>
#include <errno.h>

#define D_SYS_GETPID        25
#define D_SYS_SLEEP_IDLE    214
#define D_SYS_GET_UPTIME    168
#define D_SYS_TLS_GET       70
#define D_SYS_TLS_SET       71
#define D_SYS_SIGNAL        83
#define D_SYS_KILL          84
#define D_SYS_EXIT          1
#define D_TP_TLS_KEY        15

extern volatile uintptr_t __deltaos_tp;

static long xraw(long nr, long a1, long a2, long a3, long a4, long a5,
                 long a6)
{
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "r"(r10),
                       "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

long __deltaos_raw_syscall(long nr, long a1, long a2, long a3, long a4,
                           long a5, long a6)
{
    return xraw(nr, a1, a2, a3, a4, a5, a6);
}

uintptr_t __deltaos_get_tp(void)
{
    long v = xraw(D_SYS_TLS_GET, D_TP_TLS_KEY, 0, 0, 0, 0, 0);
    if (v > 0 && v < 0x80000000L)
        return (uintptr_t)(uint32_t)v;
    return __deltaos_tp;
}

int __deltaos_set_tp(uintptr_t tp)
{
    long r = xraw(D_SYS_TLS_SET, D_TP_TLS_KEY, (long)(uint32_t)tp,
                  0, 0, 0, 0);
    if ((int32_t)r != 0) {
        __deltaos_tp = tp;
        return 0;
    }
    return 0;
}

/* ----------------------- POSIX-сигналы --------------------------------- */

struct deltaos_ksigaction {
    void (*handler)(int);
    unsigned long flags;
    void (*restorer)(void);
    unsigned mask[2];
};

#define D_SIG_DFL 0
#define D_SIG_IGN 1
#define D_SA_SIGINFO   0x00000004UL
#define D_SA_NODEFER   0x40000000UL
#define D_SA_RESETHAND 0x80000000UL

static struct deltaos_ksigaction __deltaos_sigact[65];
static uint64_t __deltaos_sig_blocked;
static int __deltaos_sig_inited;
static int __deltaos_in_signal;

volatile uint64_t __deltaos_pending_signals;

extern void __deltaos_signal_trampoline(void);

/* Выполняется ядром при возврате из syscall (в ring0, без стека/локальных
 * переменных): только выставляет бит pending-сигнала в памяти процесса. */
__asm__(
    ".text\n"
    ".global __deltaos_signal_trampoline\n"
    ".hidden __deltaos_signal_trampoline\n"
    ".type __deltaos_signal_trampoline,@function\n"
    "__deltaos_signal_trampoline:\n"
    "\tmovl %edi, %ecx\n"
    "\tmovl $1, %eax\n"
    "\tshll %cl, %eax\n"
    "\torl %eax, __deltaos_pending_signals(%rip)\n"
    "\tret\n"
);

void __deltaos_signals_init(void)
{
    int s;
    if (__deltaos_sig_inited)
        return;
    __deltaos_sig_inited = 1;
    for (s = 1; s < 16; s++) {
        if (s == 9) /* SIGKILL не перехватывается */
            continue;
        (void)xraw(D_SYS_SIGNAL, s,
                   (long)(uintptr_t)__deltaos_signal_trampoline,
                   0, 0, 0, 0);
    }
}

int __deltaos_signal_pending(void)
{
    return (__deltaos_pending_signals & ~__deltaos_sig_blocked) != 0;
}

static int d_default_ignored(int sig)
{
    return sig == 17 || sig == 18 || sig == 19 || sig == 20 ||
           sig == 21 || sig == 22 || sig == 23 || sig == 28;
}

static void d_deliver_one(int sig)
{
    struct deltaos_ksigaction act;
    void (*handler)(int);
    uint64_t old_blocked;
    uint64_t mask;

    if (sig <= 0 || sig >= 64)
        return;
    if (sig != 9 && sig != 19 && (__deltaos_sig_blocked & (1ULL << sig)))
        return;
    act = __deltaos_sigact[sig];
    handler = act.handler;
    if (handler == (void (*)(int))(uintptr_t)D_SIG_IGN)
        return;
    if (handler == (void (*)(int))(uintptr_t)D_SIG_DFL) {
        if (d_default_ignored(sig))
            return;
        (void)xraw(D_SYS_EXIT, 128 + sig, 0, 0, 0, 0, 0);
        for (;;) { }
    }
    old_blocked = __deltaos_sig_blocked;
    if (!(act.flags & D_SA_NODEFER))
        __deltaos_sig_blocked |= (1ULL << sig);
    mask = (uint64_t)act.mask[0] | ((uint64_t)act.mask[1] << 32);
    __deltaos_sig_blocked |= mask;
    if (act.flags & D_SA_SIGINFO) {
        void (*sigh)(int, void *, void *) =
            (void (*)(int, void *, void *))handler;
        sigh(sig, (void *)0, (void *)0);
    } else {
        handler(sig);
    }
    __deltaos_sig_blocked = old_blocked;
    if (act.flags & D_SA_RESETHAND) {
        __deltaos_sigact[sig].handler = (void (*)(int))(uintptr_t)D_SIG_DFL;
        __deltaos_sigact[sig].flags = 0;
    }
}

void __deltaos_signals_deliver(void)
{
    if (__deltaos_in_signal)
        return;
    __deltaos_in_signal = 1;
    for (;;) {
        uint64_t pending;
        int sig;
        pending = __atomic_exchange_n(&__deltaos_pending_signals, 0ULL,
                                      __ATOMIC_SEQ_CST);
        if (!pending)
            break;
        for (sig = 1; sig < 64; sig++) {
            uint64_t bit = 1ULL << sig;
            if (!(pending & bit))
                continue;
            if (sig != 9 && sig != 19 &&
                (__deltaos_sig_blocked & bit)) {
                __atomic_fetch_or(&__deltaos_pending_signals, bit,
                                  __ATOMIC_SEQ_CST);
                continue;
            }
            d_deliver_one(sig);
        }
    }
    __deltaos_in_signal = 0;
}

long __deltaos_sigaction(int sig, const void *sa, void *old)
{
    struct deltaos_ksigaction *act;
    if (sig <= 0 || sig >= 65)
        return -EINVAL;
    if (sig == 9 || sig == 19)
        return -EINVAL;
    if (sa &&
        (uintptr_t)((const struct deltaos_ksigaction *)sa)->handler > 1UL)
        __deltaos_signals_init();
    act = &__deltaos_sigact[sig];
    if (old) {
        *(struct deltaos_ksigaction *)old = *act;
    }
    if (sa) {
        const struct deltaos_ksigaction *src =
            (const struct deltaos_ksigaction *)sa;
        act->handler = src->handler;
        act->flags = src->flags;
        act->restorer = src->restorer;
        act->mask[0] = src->mask[0];
        act->mask[1] = src->mask[1];
    }
    return 0;
}

long __deltaos_sigprocmask(int how, const void *set, void *old,
                           unsigned long size)
{
    uint64_t n = 0;
    (void)size;
    if (old)
        *(uint64_t *)old = __deltaos_sig_blocked;
    if (!set)
        return 0;
    n = *(const uint64_t *)set;
    if (how == 0)          /* SIG_BLOCK */
        __deltaos_sig_blocked |= n;
    else if (how == 1)     /* SIG_UNBLOCK */
        __deltaos_sig_blocked &= ~n;
    else if (how == 2)     /* SIG_SETMASK */
        __deltaos_sig_blocked = n;
    else
        return -EINVAL;
    __deltaos_sig_blocked &= ~((1ULL << 9) | (1ULL << 19));
    return 0;
}

long __deltaos_sigpending(void *set, unsigned long size)
{
    (void)size;
    if (set)
        *(uint64_t *)set = __deltaos_pending_signals;
    return 0;
}

long __deltaos_sigsuspend(const void *mask, unsigned long size)
{
    uint64_t old = __deltaos_sig_blocked;
    (void)size;
    if (mask)
        __deltaos_sig_blocked = *(const uint64_t *)mask;
    __deltaos_sig_blocked &= ~((1ULL << 9) | (1ULL << 19));
    while (!__deltaos_signal_pending())
        (void)xraw(D_SYS_SLEEP_IDLE, 1, 0, 0, 0, 0, 0);
    __deltaos_sig_blocked = old;
    return -EINTR;
}

struct deltaos_sigaltstack {
    void *ss_sp;
    int ss_flags;
    size_t ss_size;
};

static struct deltaos_sigaltstack __deltaos_altstack;

long __deltaos_sigaltstack(const void *ss, void *old)
{
    if (old)
        *(struct deltaos_sigaltstack *)old = __deltaos_altstack;
    if (ss)
        __deltaos_altstack = *(const struct deltaos_sigaltstack *)ss;
    return 0;
}

long __deltaos_sigkill(int pid, int sig)
{
    int cur;
    if (sig < 0 || sig >= 64)
        return -EINVAL;
    if (sig == 0)
        return 0;
    cur = (int)(int32_t)xraw(D_SYS_GETPID, 0, 0, 0, 0, 0, 0);
    if (pid <= 0 || pid == cur) {
        __atomic_fetch_or(&__deltaos_pending_signals, 1ULL << sig,
                          __ATOMIC_SEQ_CST);
        return 0;
    }
    if (sig < 16) {
        long r = xraw(D_SYS_KILL, pid, sig, 0, 0, 0, 0);
        return (int32_t)r == 0 ? 0 : -ESRCH;
    }
    return -EINVAL;
}

long __deltaos_sigtkill(int tgid, int tid, int sig)
{
    int cur;
    (void)tid;
    if (sig < 0 || sig >= 64)
        return -EINVAL;
    if (sig == 0)
        return 0;
    cur = (int)(int32_t)xraw(D_SYS_GETPID, 0, 0, 0, 0, 0, 0);
    if (tgid <= 0 || tgid == cur) {
        __atomic_fetch_or(&__deltaos_pending_signals, 1ULL << sig,
                          __ATOMIC_SEQ_CST);
        return 0;
    }
    if (sig < 16) {
        long r = xraw(D_SYS_KILL, tgid, sig, 0, 0, 0, 0);
        return (int32_t)r == 0 ? 0 : -ESRCH;
    }
    return -EINVAL;
}

/* ------------------------------ futex ---------------------------------- */

#define D_FUTEX_WAIT        0
#define D_FUTEX_WAKE        1
#define D_FUTEX_REQUEUE     3
#define D_FUTEX_CMP_REQUEUE 4
#define D_FUTEX_WAIT_BITSET 9
#define D_FUTEX_WAKE_BITSET 10

static volatile uint32_t g_delta_futex_epoch;

long __deltaos_futex(void *uaddr, int op, int val, long arg4, void *uaddr2,
                     int val3)
{
    volatile int *addr = (volatile int *)uaddr;
    int cmd = op & 0x7f;
    (void)uaddr2;
    (void)val3;

    if (!addr)
        return -EFAULT;
    if (cmd == D_FUTEX_WAIT || cmd == D_FUTEX_WAIT_BITSET) {
        uint32_t epoch;
        int have_to = arg4 != 0;
        uint32_t start_ms = (uint32_t)xraw(D_SYS_GET_UPTIME, 0, 0, 0, 0, 0, 0);
        uint32_t timeout_ms = 0;
        if (have_to) {
            const long *ts = (const long *)arg4;
            long sec = ts[0], ns = ts[1];
            if (sec < 0 || ns < 0)
                return -EINVAL;
            timeout_ms = (uint32_t)(sec * 1000L + (ns + 999999L) / 1000000L);
        }
        if (__atomic_load_n(addr, __ATOMIC_SEQ_CST) != val)
            return -EAGAIN;
        epoch = __atomic_load_n(&g_delta_futex_epoch, __ATOMIC_SEQ_CST);
        for (;;) {
            uint32_t now;
            if (__atomic_load_n(addr, __ATOMIC_SEQ_CST) != val)
                return 0;
            if (__atomic_load_n(&g_delta_futex_epoch, __ATOMIC_SEQ_CST) !=
                epoch)
                return 0;
            if (__deltaos_signal_pending())
                return -EINTR;
            if (have_to) {
                now = (uint32_t)xraw(D_SYS_GET_UPTIME, 0, 0, 0, 0, 0, 0);
                if ((uint32_t)(now - start_ms) >= timeout_ms)
                    return -ETIMEDOUT;
            }
            (void)xraw(D_SYS_SLEEP_IDLE, 1, 0, 0, 0, 0, 0);
        }
    }
    if (cmd == D_FUTEX_WAKE || cmd == D_FUTEX_WAKE_BITSET) {
        if (val <= 0)
            return 0;
        __atomic_fetch_add(&g_delta_futex_epoch, 1u, __ATOMIC_SEQ_CST);
        return 1;
    }
    if (cmd == D_FUTEX_REQUEUE || cmd == D_FUTEX_CMP_REQUEUE) {
        /* В polling-futex отдельного списка ожидающих нет: пробуждаем
         * epoch, чтобы ожидающие перепроверили слово/барьер. */
        __atomic_fetch_add(&g_delta_futex_epoch, 1u, __ATOMIC_SEQ_CST);
        return 0;
    }
    return -ENOSYS;
}
