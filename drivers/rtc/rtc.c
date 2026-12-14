#include "rtc.h"

#define CMOS_INDEX 0x70
#define CMOS_DATA  0x71
#define RTC_UIP    0x80
#define RTC_SET    0x80
#define RTC_BINARY 0x04
#define RTC_24H    0x02
#define RTC_VALID  0x80
#define RTC_WAIT_LIMIT 100000u
#define RTC_RETRIES 8u

/* RTC_TEST_IO replaces the privileged I/O with a mock in host tests. */
#ifdef RTC_TEST_IO
extern uint8_t rtc_test_read_register(uint8_t reg);
static uint8_t cmos_read(uint8_t reg)
{
    return rtc_test_read_register(reg);
}
#else
static uint8_t cmos_read(uint8_t reg)
{
    uint32_t flags;
    uint8_t value;
    /* Keep an interrupt handler from changing the index between the two I/O
     * operations. Restore the caller's IF, including when it was already 0. */
    __asm__ volatile("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    __asm__ volatile("outb %0, %1" : : "a"(reg), "Nd"((uint16_t)CMOS_INDEX));
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"((uint16_t)CMOS_DATA));
    if (flags & (1u << 9)) __asm__ volatile("sti" : : : "memory");
    return value;
}
#endif

typedef struct {
    uint8_t second, minute, hour, day, month, year, mode;
} rtc_sample_t;

static int read_sample(rtc_sample_t *sample)
{
    unsigned i;
    for (i = 0; i < RTC_WAIT_LIMIT; ++i)
        if (!(cmos_read(0x0a) & RTC_UIP)) break;
    if (i == RTC_WAIT_LIMIT) return 0;

    sample->mode = cmos_read(0x0b);
    sample->second = cmos_read(0x00);
    sample->minute = cmos_read(0x02);
    sample->hour = cmos_read(0x04);
    sample->day = cmos_read(0x07);
    sample->month = cmos_read(0x08);
    sample->year = cmos_read(0x09);
    /* Discard the sample if an update started or the format changed. */
    return !(cmos_read(0x0a) & RTC_UIP) &&
           sample->mode == cmos_read(0x0b);
}

static int samples_equal(const rtc_sample_t *a, const rtc_sample_t *b)
{
    return a->second == b->second && a->minute == b->minute &&
           a->hour == b->hour && a->day == b->day &&
           a->month == b->month && a->year == b->year && a->mode == b->mode;
}

static int decode(uint8_t raw, int binary, uint8_t *value)
{
    if (!binary) {
        if ((raw & 0x0f) > 9 || (raw >> 4) > 9) return 0;
        raw = (raw >> 4) * 10 + (raw & 0x0f);
    }
    *value = raw;
    return 1;
}

static int convert_sample(const rtc_sample_t *sample, rtc_datetime_t *result)
{
    static const uint8_t days_in_month[] =
        { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    rtc_datetime_t date;
    uint8_t year, hour;
    int binary = (sample->mode & RTC_BINARY) != 0;
    int pm = (sample->hour & 0x80) != 0;

    if ((sample->mode & RTC_SET) ||
        !decode(sample->second, binary, &date.second) ||
        !decode(sample->minute, binary, &date.minute) ||
        !decode(sample->hour & 0x7f, binary, &hour) ||
        !decode(sample->day, binary, &date.day) ||
        !decode(sample->month, binary, &date.month) ||
        !decode(sample->year, binary, &year) || year > 99)
        return 0;

    if (sample->mode & RTC_24H) {
        if (pm || hour > 23) return 0;
        date.hour = hour;
    } else {
        if (hour < 1 || hour > 12) return 0;
        date.hour = (hour % 12) + (pm ? 12 : 0);
    }
    date.year = (year < 70 ? 2000 : 1900) + year;
    if (date.second > 59 || date.minute > 59 || date.month < 1 ||
        date.month > 12 || date.day < 1) return 0;
    unsigned max_day = days_in_month[date.month - 1];
    if (date.month == 2 && date.year % 4 == 0 &&
        (date.year % 100 != 0 || date.year % 400 == 0)) ++max_day;
    if (date.day > max_day) return 0;
    *result = date;
    return 1;
}

int rtc_read_datetime(rtc_datetime_t *datetime)
{
    rtc_sample_t first, second;
    if (!datetime || !(cmos_read(0x0d) & RTC_VALID)) return 0;
    for (unsigned i = 0; i < RTC_RETRIES; ++i) {
        if (!read_sample(&first) || !read_sample(&second)) continue;
        if (samples_equal(&first, &second) && (cmos_read(0x0d) & RTC_VALID))
            return convert_sample(&second, datetime);
    }
    return 0;
}
