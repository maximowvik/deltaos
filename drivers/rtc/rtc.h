#ifndef DELTA_RTC_H
#define DELTA_RTC_H

#include <stdint.h>

/* Calendar fields are decimal, with hours in 24-hour format. The RTC has no
 * timezone information: these values are whatever the firmware clock stores. */
typedef struct {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
} rtc_datetime_t;

/* Read a consistent CMOS RTC snapshot. Returns 1 on success; on failure
 * returns 0 and leaves *datetime unchanged. No initialization is needed.
 * Since the century register is platform-specific and not discovered here,
 * years 00..69 are interpreted as 2000..2069 and 70..99 as 1970..1999.
 * This is a wall clock, not a monotonic timer; it has one-second resolution.
 *
 * Port 0x70 writes leave NMIs enabled, as expected by this kernel. Do not use
 * this API while another subsystem intentionally has NMIs masked. It protects
 * each index/data access from maskable interrupts on the current CPU, but is
 * not synchronized with NMI handlers or other CPUs using CMOS ports. */
int rtc_read_datetime(rtc_datetime_t *datetime);

#endif
