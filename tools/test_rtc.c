/* Host-side tests for RTC sampling/conversion and FatFs timestamps. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "drivers/rtc/rtc.h"
#include "drivers/filesystem/fatfs/ff.h"

static uint8_t regs[128];
static unsigned seconds_reads;
static int advance_after_first_sample;
static int always_busy;
static int busy_after_sample;
static unsigned status_a_reads;

uint8_t rtc_test_read_register(uint8_t reg)
{
    if (reg == 0x0a) {
        ++status_a_reads;
        if (always_busy || (busy_after_sample && status_a_reads == 2)) return 0x80;
    }
    if (reg == 0x00) {
        ++seconds_reads;
        if (advance_after_first_sample && seconds_reads == 2) regs[0] = 0x59;
    }
    return regs[reg];
}

static void reset_clock(void)
{
    memset(regs, 0, sizeof(regs));
    regs[0x0d] = 0x80;
    regs[0x0b] = 0x02; /* BCD, 24-hour */
    regs[0] = 0x58;
    regs[2] = 0x34;
    regs[4] = 0x12;
    regs[7] = 0x29;
    regs[8] = 0x02;
    regs[9] = 0x24;
    seconds_reads = status_a_reads = 0;
    advance_after_first_sample = always_busy = busy_after_sample = 0;
}

static DWORD packed(unsigned year, unsigned month, unsigned day,
                    unsigned hour, unsigned minute, unsigned second)
{
    return (DWORD)(year - 1980) << 25 | (DWORD)month << 21 | (DWORD)day << 16 |
           (DWORD)hour << 11 | (DWORD)minute << 5 | (DWORD)(second / 2);
}

int main(void)
{
    rtc_datetime_t t, unchanged = { 1234, 1, 2, 3, 4, 5 };
    reset_clock();
    assert(rtc_read_datetime(&t));
    assert(t.year == 2024 && t.month == 2 && t.day == 29 && t.hour == 12 &&
           t.minute == 34 && t.second == 58);
    assert(get_fattime() == packed(2024, 2, 29, 12, 34, 58));
    regs[0] = 0x59;
    assert(get_fattime() == packed(2024, 2, 29, 12, 34, 58));

    /* 12h BCD: midnight, noon and evening. */
    regs[0x0b] = 0;
    regs[4] = 0x12;
    assert(rtc_read_datetime(&t) && t.hour == 0);
    regs[4] = 0x92;
    assert(rtc_read_datetime(&t) && t.hour == 12);
    regs[4] = 0x81;
    assert(rtc_read_datetime(&t) && t.hour == 13);
    regs[4] = 0x00;
    assert(!rtc_read_datetime(&t));

    /* Binary 12h and 24h formats. */
    reset_clock();
    regs[0x0b] = 0x04;
    regs[0] = 59; regs[2] = 42; regs[4] = 0x80 | 11;
    regs[7] = 31; regs[8] = 12; regs[9] = 69;
    assert(rtc_read_datetime(&t) && t.year == 2069 && t.hour == 23 && t.second == 59);
    regs[0x0b] = 0x06; regs[4] = 23; regs[9] = 70;
    assert(rtc_read_datetime(&t) && t.year == 1970 && t.hour == 23);
    assert(get_fattime() == packed(2025, 1, 1, 0, 0, 0));

    reset_clock();
    advance_after_first_sample = 1;
    assert(rtc_read_datetime(&t) && t.second == 59 && seconds_reads >= 4);
    reset_clock();
    busy_after_sample = 1;
    assert(rtc_read_datetime(&t) && status_a_reads > 2);
    reset_clock();
    always_busy = 1;
    t = unchanged;
    assert(!rtc_read_datetime(&t) && t.year == unchanged.year && t.day == unchanged.day);
    assert(get_fattime() == packed(2025, 1, 1, 0, 0, 0));
    reset_clock();
    regs[0x0d] = 0;
    assert(!rtc_read_datetime(&t));
    assert(get_fattime() == packed(2025, 1, 1, 0, 0, 0));
    reset_clock();
    regs[0] = 0x1a;
    assert(!rtc_read_datetime(&t));
    reset_clock();
    regs[9] = 0x23; /* 2023-02-29 is invalid */
    assert(!rtc_read_datetime(&t));
    reset_clock();
    regs[0x0b] |= 0x80; /* clock updates inhibited */
    assert(!rtc_read_datetime(&t));
    assert(!rtc_read_datetime(NULL));
    puts("RTC and FAT timestamp tests passed");
    return 0;
}
