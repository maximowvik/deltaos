#include "ff.h"
#include "drivers/rtc/rtc.h"

#if !FF_FS_READONLY && !FF_FS_NORTC
DWORD get_fattime(void)
{
    rtc_datetime_t date;
    /* FAT supports 1980..2107. Use the previous fixed date if RTC is invalid
     * or outside that range; do not let a negative year wrap the bit field. */
    if (!rtc_read_datetime(&date) || date.year < 1980 || date.year > 2107)
        return ((DWORD)(2025 - 1980) << 25) | ((DWORD)1 << 21) | ((DWORD)1 << 16);

    /* FAT timestamps are wall-clock local time with two-second precision.
     * The RTC has no timezone, so it must already be configured accordingly. */
    return ((DWORD)(date.year - 1980) << 25) | ((DWORD)date.month << 21) |
           ((DWORD)date.day << 16) | ((DWORD)date.hour << 11) |
           ((DWORD)date.minute << 5) | ((DWORD)date.second >> 1);
}
#endif
