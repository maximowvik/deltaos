#ifndef DELTA_NANO_TIME_H
#define DELTA_NANO_TIME_H
#include <sys/types.h>
#include <stddef.h>
struct tm {
    int tm_sec;
    int tm_min;
    int tm_hour;
    int tm_mday;
    int tm_mon;
    int tm_year;
    int tm_wday;
    int tm_yday;
    int tm_isdst;
    long tm_gmtoff;
    const char *tm_zone;
};
struct timespec;
#define CLOCKS_PER_SEC 1000000L
time_t time(time_t *tloc);
clock_t clock(void);
double difftime(time_t t1, time_t t0);
struct tm *localtime(const time_t *timep);
struct tm *gmtime(const time_t *timep);
time_t mktime(struct tm *tm);
size_t strftime(char *s, size_t maxsize, const char *format, const struct tm *tm);
int clock_gettime(int clk_id, struct timespec *tp);
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#endif
