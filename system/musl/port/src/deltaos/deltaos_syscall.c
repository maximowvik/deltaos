/* deltaos_syscall.c — трансляция Linux syscall ABI musl в syscall DeltaOS.
 * Номера DeltaOS берутся из kernel/syscall.h (вручную, т.к. musl-сборка
 * идёт с -nostdinc и не должна тянуть заголовки ядра). */
#include <stdint.h>
#include <sys/syscall.h>
#include <errno.h>
#include <stddef.h>

/* kernel/syscall.h: SYS_FSTAT — минимальный fstat по fd. */
#define D_SYS_FSTAT 269

#define D_S_IFDIR  0040000u
#define D_S_IFREG  0100000u
#define D_S_IFIFO  0010000u
#define D_S_IFCHR  0020000u
#define D_S_IFSOCK 0140000u

/* Точная раскладка struct kstat x86_64 musl (arch/x86_64/kstat.h). */
struct d_kstat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t __pad0;
    uint64_t st_rdev;
    int64_t st_size;
    int64_t st_blksize;
    int64_t st_blocks;
    int64_t st_atime_sec;
    int64_t st_atime_nsec;
    int64_t st_mtime_sec;
    int64_t st_mtime_nsec;
    int64_t st_ctime_sec;
    int64_t st_ctime_nsec;
    int64_t __unused[3];
};

/* Слой порта (deltaos_extras.c / deltaos_net.c). */
extern void __deltaos_signals_init(void);
extern void __deltaos_signals_deliver(void);
extern long __deltaos_sigaction(int sig, const void *sa, void *old);
extern long __deltaos_sigprocmask(int how, const void *set, void *old,
                                  unsigned long size);
extern long __deltaos_sigpending(void *set, unsigned long size);
extern long __deltaos_sigsuspend(const void *mask, unsigned long size);
extern long __deltaos_sigaltstack(const void *ss, void *old);
extern long __deltaos_sigkill(int pid, int sig);
extern long __deltaos_sigtkill(int tgid, int tid, int sig);
extern long __deltaos_futex(void *uaddr, int op, int val, long arg4,
                            void *uaddr2, int val3);
extern int __deltaos_is_socket_fd(int fd);
extern int __deltaos_socket_close(int fd);
extern long __deltaos_socket(int domain, int type, int protocol);
extern long __deltaos_socketpair(int domain, int type, int protocol,
                                 int *sv);
extern long __deltaos_bind(int fd, const void *addr, unsigned len);
extern long __deltaos_connect(int fd, const void *addr, unsigned len);
extern long __deltaos_listen(int fd, int backlog);
extern long __deltaos_accept4(int fd, void *addr, void *lenp, int flags);
extern long __deltaos_sendto(int fd, const void *buf, unsigned len,
                             int flags, const void *addr, unsigned alen);
extern long __deltaos_recvfrom(int fd, void *buf, unsigned len, int flags,
                               void *addr, void *alenp);
extern long __deltaos_shutdown(int fd, int how);
extern long __deltaos_setsockopt(int fd, int level, int opt,
                                 const void *val, unsigned len);
extern long __deltaos_getsockopt(int fd, int level, int opt, void *val,
                                 void *lenp);
extern long __deltaos_getsockname(int fd, void *addr, void *lenp);
extern long __deltaos_getpeername(int fd, void *addr, void *lenp);
extern long __deltaos_poll(void *fds, unsigned nfds, int timeout_ms);
extern long __deltaos_ppoll(void *fds, unsigned nfds, const void *ts,
                            const void *sigmask, unsigned sigsz);
extern long __deltaos_select(int nfds, void *rfds, void *wfds, void *efds,
                             const void *timeout);
extern long __deltaos_pselect6(int nfds, void *rfds, void *wfds, void *efds,
                               const void *ts, const void *sigmask);
extern long __deltaos_fcntl(int fd, int cmd, long arg);

volatile uintptr_t __deltaos_tp;

static long delta_raw(long nr, long a1, long a2, long a3, long a4, long a5,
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

static int d_open_flags(int lflags)
{
    int f = 0;
    if ((lflags & 3) == 1) f |= 1;       /* SYS_O_WRONLY */
    else if ((lflags & 3) == 2) f |= 2;  /* SYS_O_RDWR */
    if (lflags & 0x40) f |= 0x4;         /* O_CREAT  -> SYS_O_CREAT */
    if (lflags & 0x200) f |= 0x8;        /* O_TRUNC  -> SYS_O_TRUNC */
    if (lflags & 0x400) f |= 0x10;       /* O_APPEND -> SYS_O_APPEND */
    return f;
}

struct d_mmap_args {
    uint32_t addr;
    uint32_t length;
    uint32_t prot;
    uint32_t flags;
    int32_t fd;
    uint32_t offset;
};

struct d_iovec {
    void *iov_base;
    unsigned long iov_len;
};

static long d_writev(int fd, const struct d_iovec *iov, int cnt)
{
    long total = 0;
    int i;
    if (cnt < 0 || cnt > 1024) return -EINVAL;
    for (i = 0; i < cnt; i++) {
        unsigned long len = iov[i].iov_len;
        const unsigned char *p = (const unsigned char *)iov[i].iov_base;
        while (len > 0) {
            unsigned chunk = len > 0x7FFFFFFFu ? 0x7FFFFFFFu : (unsigned)len;
            long r = delta_raw(33, fd, (long)p, chunk, 0, 0, 0);
            if (r < 0) return total ? total : -EIO;
            if (r == 0) return total;
            total += r;
            p += r;
            len -= (unsigned long)r;
        }
    }
    return total;
}

static long d_readv(int fd, const struct d_iovec *iov, int cnt)
{
    long total = 0;
    int i;
    if (cnt < 0 || cnt > 1024) return -EINVAL;
    for (i = 0; i < cnt; i++) {
        unsigned long len = iov[i].iov_len;
        unsigned char *p = (unsigned char *)iov[i].iov_base;
        while (len > 0) {
            unsigned chunk = len > 0x7FFFFFFFu ? 0x7FFFFFFFu : (unsigned)len;
            long r = delta_raw(32, fd, (long)p, len > chunk ? chunk : (unsigned)len,
                               0, 0, 0);
            if (r < 0) return total ? total : -EIO;
            if (r == 0) return total;
            total += r;
            p += r;
            len -= (unsigned long)r;
        }
    }
    return total;
}

static uintptr_t g_brk_base;
static uintptr_t g_brk_cur;
static uintptr_t g_brk_end;

static long d_brk(uintptr_t want)
{
    if (!g_brk_base) {
        struct d_mmap_args ma;
        long p;
        ma.addr = 0;
        ma.length = 2u * 1024u * 1024u;
        ma.prot = 3;          /* READ|WRITE */
        ma.flags = 0x02 | 0x20; /* PRIVATE|ANONYMOUS */
        ma.fd = -1;
        ma.offset = 0;
        p = delta_raw(115, (long)&ma, 0, 0, 0, 0, 0);
        if (p <= 0)
            return 0;
        g_brk_base = (uintptr_t)p;
        g_brk_cur = g_brk_base;
        g_brk_end = g_brk_base + ma.length;
    }
    if (want == 0)
        return (long)g_brk_cur;
    if (want < g_brk_base || want > g_brk_end)
        return (long)g_brk_cur;
    g_brk_cur = want;
    return (long)g_brk_cur;
}

static long d_getcwd(char *buf, unsigned long size)
{
    long r;
    if (!buf || size == 0)
        return -EINVAL;
    r = delta_raw(46, (long)buf, (long)size, 0, 0, 0, 0);
    if (r < 0) return -EIO;
    return r == 0 ? -ERANGE : r;
}

static long d_time(long *out)
{
    long t = delta_raw(23, 0, 0, 0, 0, 0, 0);
    if (t < 0) t = 0;
    if (out) *out = t;
    return t;
}

static long d_gettimeofday(long *tv, long *tz)
{
    long t = delta_raw(23, 0, 0, 0, 0, 0, 0);
    if (tv) {
        tv[0] = t;
        tv[1] = 0;
    }
    if (tz) {
        tz[0] = 0;
        tz[1] = 0;
    }
    return 0;
}

static long d_clock_gettime(int clk, long *ts)
{
    long sec = 0, nsec = 0;
    if (clk == 1 || clk == 4 || clk == 6 || clk == 7) {
        long ms = delta_raw(168, 0, 0, 0, 0, 0, 0);
        if (ms < 0) ms = 0;
        sec = ms / 1000;
        nsec = (ms % 1000) * 1000000L;
    } else {
        sec = delta_raw(23, 0, 0, 0, 0, 0, 0);
        if (sec < 0) sec = 0;
    }
    if (ts) {
        ts[0] = sec;
        ts[1] = nsec;
    }
    return 0;
}

static long d_nanosleep(const long *req, long *rem)
{
    long ms = 0;
    if (req) {
        ms = req[0] * 1000L + (req[1] + 999999L) / 1000000L;
        if (ms < 0) ms = 0;
    }
    if (ms > 0)
        (void)delta_raw(26, ms, 0, 0, 0, 0, 0);
    if (rem) {
        rem[0] = 0;
        rem[1] = 0;
    }
    return 0;
}

static long d_access(const char *path)
{
    unsigned size = 0;
    int is_dir = 0;
    long r = delta_raw(36, (long)path, (long)&size, (long)&is_dir, 0, 0, 0);
    return r == 1 ? 0 : -ENOENT;
}

static long d_kstat_fill(void *buf, uint64_t size, int is_dir,
                         uint32_t kind)
{
    struct d_kstat *st;
    unsigned char *p;
    unsigned long i;
    if (!buf)
        return -EFAULT;
    p = (unsigned char *)buf;
    for (i = 0; i < sizeof(struct d_kstat); i++)
        p[i] = 0;
    st = (struct d_kstat *)buf;
    st->st_dev = 0;
    st->st_ino = 1;
    st->st_nlink = (is_dir || kind == 1u) ? 2 : 1;
    if (is_dir || kind == 1u)
        st->st_mode = D_S_IFDIR | 0755u;
    else if (kind == 2u)
        st->st_mode = D_S_IFIFO | 0644u;
    else if (kind == 3u)
        st->st_mode = D_S_IFCHR | 0666u;
    else if (kind == 4u)
        st->st_mode = D_S_IFSOCK | 0600u;
    else
        st->st_mode = D_S_IFREG | 0644u;
    st->st_size = (int64_t)size;
    st->st_blksize = 4096;
    st->st_blocks = (int64_t)((size + 511u) / 512u);
    return 0;
}

static long d_kstat_path(const char *path, void *buf)
{
    unsigned size = 0;
    int is_dir = 0;
    long r;
    if (!path)
        return -EFAULT;
    r = delta_raw(36, (long)path, (long)&size, (long)&is_dir, 0, 0, 0);
    if (r != 1)
        return -ENOENT;
    return d_kstat_fill(buf, (uint64_t)size, is_dir, 0u);
}

static long d_kstat_fd(int fd, void *buf)
{
    uint32_t size = 0;
    int is_dir = 0;
    uint32_t kind = 0;
    long r;
    if (!buf)
        return -EFAULT;
    if (fd < 0)
        return -EBADF;
    r = delta_raw(D_SYS_FSTAT, (long)fd, (long)&size, (long)&is_dir,
                  (long)&kind, 0, 0);
    if (r == 1)
        return d_kstat_fill(buf, (uint64_t)size, is_dir, kind);
    if (__deltaos_is_socket_fd(fd))
        return d_kstat_fill(buf, 0u, 0, 4u);
    return -EBADF;
}

static long d_kstat_at(int dirfd, const char *path, void *buf, int flags)
{
    if (!path)
        return -EFAULT;
    if ((flags & 0x1000) && !*path)
        return d_kstat_fd(dirfd, buf);
    return d_kstat_path(path, buf);
}

static unsigned g_rng = 0x9E3779B9u;
static long d_getrandom(void *buf, unsigned long len, unsigned flags)
{
    unsigned char *p = (unsigned char *)buf;
    unsigned long i;
    unsigned x;
    (void)flags;
    if (!p) return -EFAULT;
    x = g_rng;
    if (!x) x = (unsigned)delta_raw(168, 0, 0, 0, 0, 0, 0) ^ 0xA5A5A5A5u;
    if (!x) x = 0x1234567u;
    for (i = 0; i < len; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        p[i] = (unsigned char)x;
    }
    g_rng = x;
    return (long)len;
}

static long deltaos_syscall_inner(long n, long a1, long a2, long a3,
                                  long a4, long a5, long a6)
{
    switch (n) {
    case SYS_read:
        if (__deltaos_is_socket_fd((int)a1))
            return __deltaos_recvfrom((int)a1, (void *)a2, (unsigned)a3,
                                      0, 0, 0);
        return delta_raw(32, a1, a2, a3, 0, 0, 0);
    case SYS_write:
        if (__deltaos_is_socket_fd((int)a1))
            return __deltaos_sendto((int)a1, (const void *)a2,
                                    (unsigned)a3, 0, 0, 0);
        return delta_raw(33, a1, a2, a3, 0, 0, 0);
    case SYS_open:
        return delta_raw(31, a1, d_open_flags((int)a2), 0, 0, 0, 0);
    case SYS_openat:
        if ((int)a1 == -100)
            return delta_raw(31, a2, d_open_flags((int)a3), 0, 0, 0, 0);
        return -ENOSYS;
    case SYS_close:
        if (__deltaos_socket_close((int)a1))
            return 0;
        return delta_raw(34, a1, 0, 0, 0, 0, 0);
    case SYS_lseek:
        return delta_raw(35, a1, a2, a3, 0, 0, 0);
    case SYS_writev:
        return d_writev((int)a1, (const struct d_iovec *)a2, (int)a3);
    case SYS_readv:
        return d_readv((int)a1, (const struct d_iovec *)a2, (int)a3);
    case SYS_mmap: {
        struct d_mmap_args ma;
        long r;
        ma.addr = (uint32_t)a1;
        ma.length = (uint32_t)a2;
        ma.prot = (uint32_t)a3;
        ma.flags = (uint32_t)a4;
        ma.fd = (int32_t)a5;
        ma.offset = (uint32_t)a6;
        r = delta_raw(115, (long)&ma, 0, 0, 0, 0, 0);
        return r > 0 ? r : -ENOMEM;
    }
    case SYS_munmap: {
        long r = delta_raw(116, a1, a2, 0, 0, 0, 0);
        return r == 0 ? 0 : -EINVAL;
    }
    case SYS_brk:
        return d_brk((uintptr_t)a1);
    case SYS_mprotect:
        return 0;
    case SYS_madvise:
        return 0;
    case SYS_ioctl:
        return delta_raw(117, a1, a2, a3, 0, 0, 0);
    case SYS_access:
        return d_access((const char *)a1);
    case SYS_pipe: {
        long r = delta_raw(82, a1, 0, 0, 0, 0, 0);
        return r == 0 ? 0 : -EIO;
    }
    case SYS_sched_yield:
        return delta_raw(27, 0, 0, 0, 0, 0, 0);
    case SYS_nanosleep:
        return d_nanosleep((const long *)a1, (long *)a2);
    case SYS_getpid:
        return delta_raw(25, 0, 0, 0, 0, 0, 0);
    case SYS_getppid:
        return delta_raw(47, 0, 0, 0, 0, 0, 0);
    case SYS_getuid:
    case SYS_geteuid:
    case SYS_getgid:
    case SYS_getegid:
        return 0;
    case SYS_fork:
        return delta_raw(50, 0, 0, 0, 0, 0, 0);
    case SYS_execve:
        return delta_raw(51, a1, 0, 0, 0, 0, 0);
    case SYS_exit:
        /* musl использует SYS_exit для завершения потока (pthread);
         * завершение процесса идёт через SYS_exit_group. */
        (void)delta_raw(66, a1, 0, 0, 0, 0, 0);
        for (;;) { }
    case SYS_exit_group:
        (void)delta_raw(1, a1, 0, 0, 0, 0, 0);
        for (;;) { }
    case SYS_wait4: {
        long pid = a1;
        if ((int)pid < 0) pid = 0;
        return delta_raw(52, pid, a2, 0, 0, 0, 0);
    }
    case SYS_getcwd:
        return d_getcwd((char *)a1, (unsigned long)a2);
    case SYS_chdir:
        return delta_raw(247, a1, 0, 0, 0, 0, 0);
    case SYS_mkdir: {
        long r = delta_raw(38, a1, 0, 0, 0, 0, 0);
        return r == 1 ? 0 : -EIO;
    }
    case SYS_unlink:
    case SYS_rmdir: {
        long r = delta_raw(37, a1, 0, 0, 0, 0, 0);
        return r == 1 ? 0 : -ENOENT;
    }
    case SYS_rename: {
        long r = delta_raw(39, a1, a2, 0, 0, 0, 0);
        return r == 1 ? 0 : -EIO;
    }
    case SYS_dup2:
        return delta_raw(246, a1, a2, 0, 0, 0, 0);
    case SYS_time:
        return d_time((long *)a1);
    case SYS_gettimeofday:
        return d_gettimeofday((long *)a1, (long *)a2);
    case SYS_clock_gettime:
        return d_clock_gettime((int)a1, (long *)a2);
    case SYS_gettid:
        return delta_raw(68, 0, 0, 0, 0, 0, 0);
    case SYS_set_tid_address:
        return delta_raw(68, 0, 0, 0, 0, 0, 0);
    case SYS_set_robust_list:
        return 0;
    case SYS_arch_prctl:
        return -ENOSYS;
    case SYS_futex:
        return __deltaos_futex((void *)a1, (int)a2, (int)a3, a4,
                               (void *)a5, (int)a6);
    case SYS_clone:
        return -ENOSYS;
    case SYS_clone3:
        return -ENOSYS;
    case SYS_poll:
        return __deltaos_poll((void *)a1, (unsigned)a2, (int)a3);
    case SYS_ppoll:
        return __deltaos_ppoll((void *)a1, (unsigned)a2, (const void *)a3,
                               (const void *)a4, (unsigned)a5);
    case SYS_select:
        return __deltaos_select((int)a1, (void *)a2, (void *)a3,
                                (void *)a4, (const void *)a5);
    case SYS_pselect6:
        return __deltaos_pselect6((int)a1, (void *)a2, (void *)a3,
                                  (void *)a4, (const void *)a5,
                                  (const void *)a6);
    case SYS_fcntl:
        return __deltaos_fcntl((int)a1, (int)a2, a3);
    case SYS_getrandom:
        return d_getrandom((void *)a1, (unsigned long)a2, (unsigned)a3);
    case SYS_rseq:
        return -ENOSYS;
    case SYS_rt_sigaction:
        return __deltaos_sigaction((int)a1, (const void *)a2, (void *)a3);
    case SYS_rt_sigprocmask:
        return __deltaos_sigprocmask((int)a1, (const void *)a2, (void *)a3,
                                     (unsigned long)a4);
    case SYS_rt_sigpending:
        return __deltaos_sigpending((void *)a1, (unsigned long)a2);
    case SYS_rt_sigsuspend:
        return __deltaos_sigsuspend((const void *)a1, (unsigned long)a2);
    case SYS_rt_sigreturn:
        return -ENOSYS;
    case SYS_sigaltstack:
        return __deltaos_sigaltstack((const void *)a1, (void *)a2);
    case SYS_kill:
        return __deltaos_sigkill((int)a1, (int)a2);
    case SYS_tkill:
        return __deltaos_sigtkill(0, (int)a1, (int)a2);
    case SYS_tgkill:
        return __deltaos_sigtkill((int)a1, (int)a2, (int)a3);
    case SYS_socket:
        return __deltaos_socket((int)a1, (int)a2, (int)a3);
    case SYS_socketpair:
        return __deltaos_socketpair((int)a1, (int)a2, (int)a3, (int *)a4);
    case SYS_bind:
        return __deltaos_bind((int)a1, (const void *)a2, (unsigned)a3);
    case SYS_connect:
        return __deltaos_connect((int)a1, (const void *)a2, (unsigned)a3);
    case SYS_listen:
        return __deltaos_listen((int)a1, (int)a2);
    case SYS_accept:
        return __deltaos_accept4((int)a1, (void *)a2, (void *)a3, 0);
    case SYS_accept4:
        return __deltaos_accept4((int)a1, (void *)a2, (void *)a3, (int)a4);
    case SYS_sendto:
        return __deltaos_sendto((int)a1, (const void *)a2, (unsigned)a3,
                                (int)a4, (const void *)a5, (unsigned)a6);
    case SYS_recvfrom:
        return __deltaos_recvfrom((int)a1, (void *)a2, (unsigned)a3,
                                  (int)a4, (void *)a5, (void *)a6);
    case SYS_shutdown:
        return __deltaos_shutdown((int)a1, (int)a2);
    case SYS_setsockopt:
        return __deltaos_setsockopt((int)a1, (int)a2, (int)a3,
                                    (const void *)a4, (unsigned)a5);
    case SYS_getsockopt:
        return __deltaos_getsockopt((int)a1, (int)a2, (int)a3, (void *)a4,
                                    (void *)a5);
    case SYS_getsockname:
        return __deltaos_getsockname((int)a1, (void *)a2, (void *)a3);
    case SYS_getpeername:
        return __deltaos_getpeername((int)a1, (void *)a2, (void *)a3);
    case SYS_sendmsg:
    case SYS_recvmsg:
    case SYS_sendmmsg:
    case SYS_recvmmsg:
        return -EOPNOTSUPP;
    case SYS_uname:
        return -ENOSYS;
    case SYS_stat:
    case SYS_lstat:
        return d_kstat_path((const char *)a1, (void *)a2);
    case SYS_fstat:
        return d_kstat_fd((int)a1, (void *)a2);
    case SYS_newfstatat:
        return d_kstat_at((int)a1, (const char *)a2, (void *)a3, (int)a4);
    default:
        return -ENOSYS;
    }
}

long __deltaos_syscall(long n, long a1, long a2, long a3, long a4, long a5,
                       long a6)
{
    long r = deltaos_syscall_inner(n, a1, a2, a3, a4, a5, a6);
    __deltaos_signals_deliver();
    return r;
}
