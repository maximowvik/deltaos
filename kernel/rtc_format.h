#ifndef DELTA_RTC_FORMAT_H
#define DELTA_RTC_FORMAT_H

#include <stddef.h>
#include "drivers/rtc/rtc.h"

/* Format a validated Gregorian RTC snapshot, without reading hardware or using
 * libc. On success return the number of bytes written (excluding the NUL).
 * RTC_FORMAT_INVALID means invalid arguments or date; RTC_FORMAT_NO_SPACE
 * means the result, including NUL, does not fit. If buffer and size are valid,
 * the buffer is always NUL-terminated, including on error. A truncated result
 * must not be used as a successful result. Input and output must not overlap.
 * See kernel/rtc_format.md for directives, locale and timezone semantics. */
#define RTC_FORMAT_INVALID  (-1)
#define RTC_FORMAT_NO_SPACE (-2)
int rtc_format_datetime(char *buffer, size_t size, const char *format,
                        const rtc_datetime_t *datetime);

#endif
