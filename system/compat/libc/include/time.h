#ifndef DELTA_COMPAT_TIME_H
#define DELTA_COMPAT_TIME_H
#include <stdint.h>
typedef long time_t;
time_t time(time_t *out);
unsigned int sleep(unsigned int seconds);
#endif
