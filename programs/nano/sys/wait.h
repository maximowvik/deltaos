#ifndef DELTA_NANO_SYS_WAIT_H
#define DELTA_NANO_SYS_WAIT_H
#include <sys/types.h>
#define WNOHANG 1
#define WUNTRACED 2
#define WEXITED 4
#define WIFEXITED(status) (((status) & 0xff) == 0)
#define WEXITSTATUS(status) (((status) >> 8) & 0xff)
#define WIFSIGNALED(status) (((status) & 0x7f) != 0 && ((status) & 0x7f) != 0x7f)
#define WTERMSIG(status) ((status) & 0x7f)
#define WIFSTOPPED(status) (((status) & 0xff) == 0x7f)
#define WSTOPSIG(status) (((status) >> 8) & 0xff)
typedef unsigned int id_t;
pid_t wait(int *status);
pid_t waitpid(pid_t pid, int *status, int options);
pid_t waitid(int idtype, id_t id, void *infop, int options);
#endif
