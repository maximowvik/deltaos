#include "rtc_format.h"

/* GCC's built-in limit avoids depending on hosted libc's limits.h in -m32. */
#define RTC_FORMAT_INT_MAX __INT_MAX__

/* English C-locale names; weekday zero is Sunday. */
static const char *const weekdays_short[] =
    { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char *const weekdays_long[] =
    { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *const months_short[] =
    { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
static const char *const months_long[] =
    { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static const unsigned char month_days[] =
    { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31, 30, 31 };

typedef struct {
    char *buffer;
    size_t size;
    size_t length;
    int full;
} writer_t;

typedef struct {
    const rtc_datetime_t *date;
    unsigned yday; /* 1..366 */
    unsigned wday; /* Sunday = 0 */
    unsigned iso_week, iso_year;
} calendar_t;

static int leap(unsigned year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

/* 0001-01-01 was Monday. The accepted range makes all arithmetic bounded. */
static unsigned jan1_weekday(unsigned year)
{
    unsigned y = year - 1;
    return (1 + y * 365 + y / 4 - y / 100 + y / 400) % 7;
}

static unsigned iso_weeks_in_year(unsigned year)
{
    unsigned jan1 = jan1_weekday(year);
    return jan1 == 4 || (jan1 == 3 && leap(year)) ? 53 : 52;
}

static int calendar_init(calendar_t *cal, const rtc_datetime_t *date)
{
    unsigned days, iso_wday;
    int iso_week;
    if (!date || date->year < 1 || date->year > 9999 ||
        date->month < 1 || date->month > 12 || date->day < 1 ||
        date->hour > 23 || date->minute > 59 || date->second > 59)
        return 0;
    days = month_days[date->month - 1];
    if (date->month == 2 && leap(date->year)) ++days;
    if (date->day > days) return 0;
    cal->date = date;
    cal->yday = date->day;
    for (unsigned i = 1; i < date->month; ++i) {
        cal->yday += month_days[i - 1];
        if (i == 2 && leap(date->year)) ++cal->yday;
    }
    cal->wday = (jan1_weekday(date->year) + cal->yday - 1) % 7;
    iso_wday = cal->wday ? cal->wday : 7;
    iso_week = ((int)cal->yday + 10 - (int)iso_wday) / 7;
    cal->iso_year = date->year;
    if (iso_week == 0) {
        --cal->iso_year;
        iso_week = (int)iso_weeks_in_year(cal->iso_year);
    } else if ((unsigned)iso_week > iso_weeks_in_year(cal->iso_year)) {
        ++cal->iso_year;
        iso_week = 1;
    }
    cal->iso_week = (unsigned)iso_week;
    return 1;
}

static void put_char(writer_t *out, char c)
{
    if (out->full) return;
    /* Also keep the successful byte count representable as int. */
    if (out->length >= out->size - 1 || out->length >= (size_t)RTC_FORMAT_INT_MAX) {
        out->full = 1;
        return;
    }
    out->buffer[out->length++] = c;
}

static void put_string(writer_t *out, const char *s)
{
    while (*s && !out->full) put_char(out, *s++);
}

static void put_number(writer_t *out, unsigned value, unsigned width, char pad)
{
    char digits[10];
    unsigned length = 0;
    do {
        digits[length++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    while (width > length) {
        put_char(out, pad);
        --width;
    }
    while (length) put_char(out, digits[--length]);
}

/* Pad one complete field, not the fields inside a composite directive.
 * A saturated width never causes an unbounded loop: stop as soon as full. */
static void put_field(writer_t *out, const char *text, size_t length,
                      size_t width, char pad, int upper, int lower)
{
    while (width > length && !out->full) {
        put_char(out, pad);
        --width;
    }
    for (size_t i = 0; i < length && !out->full; ++i) {
        char c = text[i];
        if (upper && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (lower && c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        put_char(out, c);
    }
}

static void format_into(writer_t *out, const char *format, const calendar_t *cal)
{
    const rtc_datetime_t *d = cal->date;
    while (*format && !out->full) {
        const char *start = format;
        char c = *format++;
        char pad_flag = 0, default_pad = ' ';
        int upper = 0, swap = 0, has_width = 0, numeric = 0;
        size_t width = 0, default_width = 0;
        unsigned value = 0;
        char field[128];
        writer_t part = { field, sizeof(field), 0, 0 };
        if (c != '%') {
            put_char(out, c);
            continue;
        }
        /* GNU permits repeated flags; the last padding flag wins. */
        while (*format == '-' || *format == '_' || *format == '0' ||
               *format == '^' || *format == '#') {
            c = *format++;
            if (c == '^') upper = 1;
            else if (c == '#') swap = 1;
            else pad_flag = c;
        }
        while (*format >= '0' && *format <= '9') {
            unsigned digit = (unsigned)(*format++ - '0');
            has_width = 1;
            if (width > ((size_t)-1 - digit) / 10) width = (size_t)-1;
            else width = width * 10 + digit;
        }
        c = *format;
        if (c) ++format;
        switch (c) {
        case '%':
            /* GNU only treats unmodified %% as a literal percent. */
            if (format - start == 2) { put_char(&part, '%'); break; }
            goto unknown;
        case 'n': put_char(&part, '\n'); break;
        case 't': put_char(&part, '\t'); break;
        case 'Y': value = d->year; default_width = 4; goto number;
        case 'y': value = d->year % 100; goto number2;
        case 'C': value = d->year / 100; goto number2;
        case 'm': value = d->month; goto number2;
        case 'd': value = d->day; goto number2;
        case 'e': value = d->day; default_pad = ' '; goto number2_space;
        case 'H': value = d->hour; goto number2;
        case 'k': value = d->hour; default_pad = ' '; goto number2_space;
        case 'I': case 'l':
            value = d->hour % 12;
            if (!value) value = 12;
            if (c == 'l') { default_pad = ' '; goto number2_space; }
            goto number2;
        case 'M': value = d->minute; goto number2;
        case 'S': value = d->second; goto number2;
        case 'p': put_string(&part, d->hour < 12 ? "AM" : "PM"); break;
        case 'P': put_string(&part, d->hour < 12 ? "am" : "pm"); break;
        case 'a': put_string(&part, weekdays_short[cal->wday]); break;
        case 'A': put_string(&part, weekdays_long[cal->wday]); break;
        case 'b': case 'h': put_string(&part, months_short[d->month - 1]); break;
        case 'B': put_string(&part, months_long[d->month - 1]); break;
        case 'j': value = cal->yday; default_width = 3; goto number;
        case 'u': value = cal->wday ? cal->wday : 7; goto number1;
        case 'w': value = cal->wday; goto number1;
        case 'q': value = (d->month - 1) / 3 + 1; goto number1;
        case 'U': value = (cal->yday - 1 + 7 - cal->wday) / 7; goto number2;
        case 'W': value = (cal->yday - 1 + 7 - (cal->wday + 6) % 7) / 7; goto number2;
        case 'V': value = cal->iso_week; goto number2;
        case 'G': value = cal->iso_year; default_width = 4; goto number;
        case 'g': value = cal->iso_year % 100; goto number2;
        case 'F':
            /* With a padding flag or width, GNU applies it to the entire
             * date and suppresses the year component's own default width. */
            format_into(&part, (has_width || pad_flag) ? "%-Y-%m-%d" : "%Y-%m-%d", cal);
            default_pad = '0';
            break;
        case 'T': case 'X': format_into(&part, "%H:%M:%S", cal); break;
        case 'R': format_into(&part, "%H:%M", cal); break;
        case 'D': case 'x': format_into(&part, "%m/%d/%y", cal); break;
        case 'r': format_into(&part, "%I:%M:%S %p", cal); break;
        case 'c': format_into(&part, "%a %b %e %T %-Y", cal); break;
        default:
        unknown:
            /* GNU pads a modified percent as if the final '%' were not part
             * of the literal, then emits it too. */
            if (c == '%' && has_width && width != (size_t)-1) ++width;
            /* Preserve unsupported conversions, modifiers and a trailing %. */
            put_field(out, start, (size_t)(format - start),
                      has_width && pad_flag != '-' ? width : 0,
                      pad_flag == '0' ? '0' : ' ', 0, 0);
            continue;
        number1:
            default_width = 1;
            goto number;
        number2:
            default_pad = '0';
        number2_space:
            default_width = 2;
            goto numeric_output;
        number:
            default_pad = '0';
        numeric_output:
            numeric = 1;
            put_number(&part, value, 0, '0');
            break;
        }
        if (!has_width) width = numeric ? default_width : 0;
        if (pad_flag == '-') width = 0;
        if (pad_flag == '_') default_pad = ' ';
        else if (pad_flag == '0') default_pad = '0';
        /* GNU # uppercases names, but lowercases %p; it does not alter
         * composites. %P stays lowercase even in the presence of ^. */
        if (swap && (c == 'a' || c == 'A' || c == 'b' || c == 'B' || c == 'h')) upper = 1;
        if (c == 'P') upper = 0;
        put_field(out, field, part.length, width, default_pad, upper,
                  swap && c == 'p');
    }
}

int rtc_format_datetime(char *buffer, size_t size, const char *format,
                        const rtc_datetime_t *datetime)
{
    calendar_t cal;
    writer_t out;
    if (!buffer || !size) return RTC_FORMAT_INVALID;
    buffer[0] = '\0';
    if (!format || !calendar_init(&cal, datetime)) return RTC_FORMAT_INVALID;
    out.buffer = buffer;
    out.size = size;
    out.length = 0;
    out.full = 0;
    format_into(&out, format, &cal);
    buffer[out.length] = '\0';
    return out.full ? RTC_FORMAT_NO_SPACE : (int)out.length;
}
