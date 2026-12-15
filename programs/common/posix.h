#ifndef DELTA_POSIX_H
#define DELTA_POSIX_H

/* Minimal POSIX-compatible C API for DeltaOS programs (TODO 1.8.1).
 * Include this header (instead of including it transitively) to get the
 * familiar open/read/write/lseek/close, fork/execv/waitpid/exit,
 * mmap/munmap and ioctl names.  Programs that already define their own
 * POSIX symbols (nano/mc) must not include this file.
 *
 * Kernel numbers and flags live in kernel/syscall.h; implementations are
 * thin wrappers in programs/common/libdelta.c. */

#include <stdint.h>
#include <stddef.h>
#include "libdelta.h"

#ifndef _DELTA_SSIZE_T_DEFINED
typedef int ssize_t;
#define _DELTA_SSIZE_T_DEFINED
#endif
#ifndef _DELTA_PID_T_DEFINED
typedef int pid_t;
#define _DELTA_PID_T_DEFINED
#endif
#ifndef _DELTA_OFF_T_DEFINED
typedef int off_t;
#define _DELTA_OFF_T_DEFINED
#endif

#ifndef O_RDONLY
#define O_RDONLY DELTA_O_RDONLY
#define O_WRONLY DELTA_O_WRONLY
#define O_RDWR   DELTA_O_RDWR
#define O_CREAT  DELTA_O_CREAT
#define O_EXCL   DELTA_O_EXCL
#define O_TRUNC  DELTA_O_TRUNC
#define O_APPEND DELTA_O_APPEND
#define O_NONBLOCK DELTA_O_NONBLOCK
#define O_CLOEXEC DELTA_O_CLOEXEC
#endif

#ifndef PROT_NONE
#define PROT_NONE  DELTA_PROT_NONE
#define PROT_READ  DELTA_PROT_READ
#define PROT_WRITE DELTA_PROT_WRITE
#define PROT_EXEC  DELTA_PROT_EXEC
#endif

#ifndef MAP_SHARED
#define MAP_SHARED DELTA_MAP_SHARED
#define MAP_PRIVATE DELTA_MAP_PRIVATE
#define MAP_FIXED DELTA_MAP_FIXED
#define MAP_ANONYMOUS DELTA_MAP_ANONYMOUS
#define MAP_ANON DELTA_MAP_ANONYMOUS
#define MAP_FAILED DELTA_MAP_FAILED
#endif

#ifndef FIONREAD
#define FIONREAD DELTA_IOCTL_FIONREAD
#endif
#ifndef TIOCGWINSZ
#define TIOCGWINSZ DELTA_IOCTL_TIOCGWINSZ
#endif

static inline int open(const char *path, int flags, ...)
{
    return delta_posix_open(path, flags);
}

static inline int close(int fd)
{
    return delta_posix_close(fd);
}

static inline ssize_t read(int fd, void *buffer, size_t count)
{
    return delta_posix_read(fd, buffer, (unsigned)count);
}

static inline ssize_t write(int fd, const void *buffer, size_t count)
{
    return delta_posix_write(fd, buffer, (unsigned)count);
}

static inline off_t lseek(int fd, off_t offset, int whence)
{
    return delta_posix_lseek(fd, offset, whence);
}

static inline pid_t fork(void)
{
    return delta_posix_fork();
}

static inline int execv(const char *path, char *const argv[])
{
    (void)argv;
    return delta_posix_exec(path);
}

static inline int execve(const char *path, char *const argv[],
                         char *const envp[])
{
    (void)argv;
    (void)envp;
    return delta_posix_exec(path);
}

static inline pid_t waitpid(pid_t pid, int *status, int options)
{
    return delta_posix_waitpid(pid, status, options);
}

static inline pid_t wait(int *status)
{
    return delta_posix_waitpid(-1, status, 0);
}

static inline void _exit(int status)
{
    delta_posix_exit(status);
}

static inline void exit(int status)
{
    delta_posix_exit(status);
}

static inline void *mmap(void *addr, size_t length, int prot, int flags,
                         int fd, off_t offset)
{
    return delta_mmap(addr, (unsigned)length, prot, flags, fd,
                      (unsigned)offset);
}

static inline int munmap(void *addr, size_t length)
{
    return delta_munmap(addr, (unsigned)length);
}

static inline int ioctl(int fd, int request, void *arg)
{
    return delta_ioctl(fd, request, arg);
}

static inline pid_t getpid(void)
{
    return delta_getpid();
}

static inline pid_t getppid(void)
{
    return delta_getppid();
}

#endif /* DELTA_POSIX_H */
