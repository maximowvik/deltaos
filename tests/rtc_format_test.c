/* Host tests: explicit edge cases plus comparison against C-locale strftime. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "kernel/rtc_format.h"

static void expect(const rtc_datetime_t *date, const char *format, const char *expected)
{
    char buf[512];
    int n = rtc_format_datetime(buf, sizeof(buf), format, date);
    if (n != (int)strlen(expected) || strcmp(buf, expected)) {
        fprintf(stderr, "format %s: got '%s' (%d), expected '%s'\n",
                format, buf, n, expected);
        abort();
    }
}

static void test_examples(void)
{
    rtc_datetime_t d = { 2024, 2, 29, 23, 4, 5 };
    expect(&d, "%Y %y %C %m %d %e %H %k %I %l %M %S %p %P",
           "2024 24 20 02 29 29 23 23 11 11 04 05 PM pm");
    expect(&d, "%a %A %b %B %h %j %u %w %q", "Thu Thursday Feb February Feb 060 4 4 1");
    expect(&d, "%F|%T|%R|%D|%c|%x|%X|%r",
           "2024-02-29|23:04:05|23:04|02/29/24|Thu Feb 29 23:04:05 2024|02/29/24|23:04:05|11:04:05 PM");
    expect(&d, "%% %n%t%Q %-d %z %Z %s %N %", "% \n\t%Q 29 %z %Z %s %N %");
    d = (rtc_datetime_t){ 2023, 1, 1, 0, 0, 0 };
    expect(&d, "%F %a %e %H %k %I %l %p %P %j %u %w %U %W %G-%V-%g",
           "2023-01-01 Sun  1 00  0 12 12 AM am 001 7 0 01 00 2022-52-22");
    d.hour = 12;
    expect(&d, "%I %p %P", "12 PM pm");
    d.hour = 1;
    expect(&d, "%I %l %p", "01  1 AM");
    d = (rtc_datetime_t){ 2021, 1, 1, 12, 0, 0 };
    expect(&d, "%G-%V %U %W", "2020-53 00 00");
    d = (rtc_datetime_t){ 2018, 12, 31, 12, 0, 0 };
    expect(&d, "%G-%V", "2019-01");
    d = (rtc_datetime_t){ 1, 1, 1, 0, 0, 0 };
    expect(&d, "%F %a %j %G-%V", "0001-01-01 Mon 001 0001-01");
    d = (rtc_datetime_t){ 9999, 12, 31, 23, 59, 59 };
    expect(&d, "%F %a %j", "9999-12-31 Fri 365");
}

static void test_modifiers(void)
{
    rtc_datetime_t d = { 2024, 2, 5, 3, 4, 5 };
    expect(&d, "%-d|%_m|%^B|%#B|%#p|%^P", "5| 2|FEBRUARY|FEBRUARY|am|am");
    expect(&d, "%1d|%4d|%-4d|%_4d|%04d|%04e", "5|0005|5|   5|0005|0005");
    expect(&d, "%12B|%012B|%-12B|%^12B", "    February|0000February|February|    FEBRUARY");
    expect(&d, "%12F|%_12F|%-12F|%012T|%12R|%^c|%#c",
           "002024-02-05|  2024-02-05|2024-02-05|000003:04:05|       03:04|MON FEB  5 03:04:05 2024|Mon Feb  5 03:04:05 2024");
    expect(&d, "%_0d|%0_d|%-_4d|%_-4d", "05| 5|   5|5");
    expect(&d, "%05Q|%5%|%_", "0%05Q|   %5%|%_");
    d.year = 1;
    expect(&d, "%F|%-F|%_F|%0F|%8F|%_10F", "0001-02-05|1-02-05|1-02-05|1-02-05|01-02-05|   1-02-05");
    {
        char buf[5] = { 'x', 'x', 'x', 'x', 'x' };
        assert(rtc_format_datetime(buf, 4, "%999999999999999999999999999999999999999d", &d) == RTC_FORMAT_NO_SPACE);
        assert(!strcmp(buf, "000") && buf[4] == 'x');
        assert(rtc_format_datetime(buf, 4, "%-999999999999999999999999999999999999999d", &d) == 1);
        assert(!strcmp(buf, "5") && buf[4] == 'x');
    }
}

static void test_buffer_and_errors(void)
{
    rtc_datetime_t d = { 2000, 2, 29, 12, 0, 0 };
    char buf[16];
    const char *expected = "2000-02-29";
    for (size_t size = 1; size <= 12; ++size) {
        memset(buf, 'X', sizeof(buf));
        int r = rtc_format_datetime(buf, size, "%F", &d);
        if (size <= 10) {
            assert(r == RTC_FORMAT_NO_SPACE);
            assert(buf[size - 1] == '\0');
            assert(!strncmp(buf, expected, size - 1));
        } else {
            assert(r == 10 && !strcmp(buf, expected));
        }
        assert(buf[size] == 'X');
    }
    assert(rtc_format_datetime(buf, 1, "", &d) == 0 && buf[0] == '\0');
    assert(rtc_format_datetime(buf, 0, "", &d) == RTC_FORMAT_INVALID);
    assert(rtc_format_datetime(NULL, 2, "", &d) == RTC_FORMAT_INVALID);
    assert(rtc_format_datetime(buf, sizeof buf, NULL, &d) == RTC_FORMAT_INVALID && !buf[0]);
    assert(rtc_format_datetime(buf, sizeof buf, "%F", NULL) == RTC_FORMAT_INVALID && !buf[0]);
    d.year = 1900;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID && !buf[0]);
    d.year = 2100;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.year = 2000; d.month = 0;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.month = 13;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.month = 4; d.day = 31;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.day = 0;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.day = 1; d.hour = 24;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.hour = 0; d.minute = 60;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.minute = 0; d.second = 60;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.second = 0; d.year = 0;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
    d.year = 10000;
    assert(rtc_format_datetime(buf, sizeof buf, "%F", &d) == RTC_FORMAT_INVALID);
}

static void compare_host(void)
{
    const char *format = "%a %A %b %B %Y %y %C %m %d %e %H %I %M %S %p %j %u %w %U %W %V %G %g %F %T %R %D %c %r %x %X";
    char expected[512];
    /* A 401-year span exercises the whole Gregorian leap/weekday cycle,
       including 1900, 2000 and ISO year/week boundaries. */
    for (int year = 1600; year <= 2000; ++year) {
        for (int month = 1; month <= 12; ++month) {
            for (int day = 1; day <= 31; ++day) {
                struct tm t = { 0 };
                rtc_datetime_t d;
                t.tm_year = year - 1900; t.tm_mon = month - 1; t.tm_mday = day;
                t.tm_hour = 13; t.tm_min = 7; t.tm_sec = 8; t.tm_isdst = -1;
                (void)mktime(&t);
                if (t.tm_mon != month - 1) continue;
                d = (rtc_datetime_t){ (uint16_t)year, (uint8_t)month, (uint8_t)day, 13, 7, 8 };
                assert(strftime(expected, sizeof(expected), format, &t) != 0);
                expect(&d, format, expected);
            }
        }
    }
}

int main(void)
{
    assert(setlocale(LC_ALL, "C"));
    assert(setenv("TZ", "UTC0", 1) == 0);
    tzset();
    test_examples();
    test_modifiers();
    test_buffer_and_errors();
    compare_host();
    puts("RTC format tests passed");
    return 0;
}
