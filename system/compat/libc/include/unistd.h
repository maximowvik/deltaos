#ifndef DELTA_COMPAT_UNISTD_H
#define DELTA_COMPAT_UNISTD_H
#include <stddef.h>
#include "sys/types.h"
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
int close(int fd);
ssize_t read(int fd, void *buf, size_t count);
ssize_t write(int fd, const void *buf, size_t count);
off_t lseek(int fd, off_t offset, int whence);
pid_t fork(void);
int execv(const char *path, char *const argv[]);
int execve(const char *path, char *const argv[], char *const envp[]);
pid_t waitpid(pid_t pid, int *status, int options);
pid_t wait(int *status);
void _exit(int status) __attribute__((noreturn));
void exit(int status) __attribute__((noreturn));
void *mmap(void *addr, size_t length, int prot, int flags, int fd, off_t offset);
int munmap(void *addr, size_t length);
int ioctl(int fd, int request, void *arg);
pid_t getpid(void);
pid_t getppid(void);
int usleep(unsigned int usec);
unsigned int sleep(unsigned int seconds);
int access(const char *path, int mode);
int isatty(int fd);
char *getcwd(char *buf, size_t size);
int chdir(const char *path);
int unlink(const char *path);
int rmdir(const char *path);
int fsync(int fd);
#define R_OK 4
#define W_OK 2
#define X_OK 1
#define F_OK 0
#endif
