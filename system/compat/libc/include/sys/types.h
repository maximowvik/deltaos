#ifndef DELTA_COMPAT_SYS_TYPES_H
#define DELTA_COMPAT_SYS_TYPES_H
#include <stddef.h>
#include <stdint.h>
#ifndef _DELTA_COMPAT_SSIZE_T
#define _DELTA_COMPAT_SSIZE_T
typedef int ssize_t;
#endif
typedef int pid_t;
typedef int off_t;
typedef unsigned int mode_t;
#endif
