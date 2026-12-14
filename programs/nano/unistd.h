#ifndef DELTA_NANO_UNISTD_H
#define DELTA_NANO_UNISTD_H
#include <sys/types.h>
#include <stddef.h>
#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#define F_OK 0
#define R_OK 4
#define W_OK 2
#define X_OK 1
#define _PC_PATH_MAX 1
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif
ssize_t read(int fd, void *buf, size_t count);
ssize_t write(int fd, const void *buf, size_t count);
off_t lseek(int fd, off_t offset, int whence);
int close(int fd);
int open(const char *pathname, int flags, ...);
int creat(const char *pathname, mode_t mode);
int fcntl(int fd, int cmd, ...);
int isatty(int fd);
int access(const char *pathname, int mode);
long pathconf(const char *path, int name);
long fpathconf(int fd, int name);
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
pid_t getpid(void);
pid_t getppid(void);
int gethostname(char *name, size_t len);
int sethostname(const char *name, size_t len);
char *getcwd(char *buf, size_t size);
int chdir(const char *path);
int unlink(const char *pathname);
int rmdir(const char *pathname);
int fsync(int fd);
int fdatasync(int fd);
int flock(int fd, int operation);
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define LOCK_UN 8
int dup(int oldfd);
int dup2(int oldfd, int newfd);
int pipe(int pipefd[2]);
pid_t fork(void);
int execve(const char *pathname, char *const argv[], char *const envp[]);
int execl(const char *path, const char *arg, ...);
unsigned int sleep(unsigned int seconds);
typedef unsigned int useconds_t;
int usleep(useconds_t usec);
int getopt(int argc, char *argv[], const char *optstring);
extern int optind;
extern int opterr;
extern int optopt;
extern char *optarg;
char *ttyname(int fd);
int tcgetpgrp(int fd);
int tcsetpgrp(int fd, pid_t pgrp);
int ioctl(int fd, unsigned long request, ...);
#endif
