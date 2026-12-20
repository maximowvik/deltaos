#ifndef DELTA_COMPAT_SYS_TIME_H
#define DELTA_COMPAT_SYS_TIME_H
#include <stdint.h>
typedef long time_t;
typedef long suseconds_t;
struct timeval { time_t tv_sec; suseconds_t tv_usec; };
int gettimeofday(struct timeval *tv, void *tz);
#endif
