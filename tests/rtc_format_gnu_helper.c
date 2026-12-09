#include <stdio.h>
#include <string.h>
#include "kernel/rtc_format.h"

int main(int argc, char **argv)
{
    rtc_datetime_t d = { 2024, 2, 5, 3, 4, 5 };
    char buf[32768];
    if (argc != 3) return 2;
    if (!strcmp(argv[1], "early")) d.year = 1;
    if (rtc_format_datetime(buf, sizeof(buf), argv[2], &d) < 0) return 1;
    return fputs(buf, stdout) == EOF ? 1 : 0;
}
