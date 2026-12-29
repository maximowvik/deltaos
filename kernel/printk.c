/* kernel/printk.c — ранний printk и журнал klog (пункт 1.1.4 TODO).
 *
 * См. описание API и поддерживаемых конверсий в printk.h.
 * Реализация специально не зависит от libc (memcpy/memset не вызываются):
 * ядро обязано уметь печатать до любой инициализации, а panic() и
 * обработчик исключений IDT не должны ждать ни кучи, ни VGA.
 */

#include "printk.h"

#include <stdint.h>

#include "timer.h"

#define KLOG_INT_MAX __INT_MAX__

/* --- Backend: debugcon (порт 0xE9) ------------------------------------ */

/* Слабый по умолчанию: хост-тесты (tests/printk_test.c, tests/test_panic.c)
 * линкуют этот файл и переопределяют klog_putchar сильной версией,
 * собирающей вывод в буфер; линкер отбрасывает слабую. */
#if defined(__i386__) || defined(__x86_64__)
__attribute__((weak)) void klog_putchar(char c)
{
    __asm__ volatile("outb %0, %1" : : "a"((uint8_t)c), "Nd"((uint16_t)0xE9));
}
#else
__attribute__((weak)) void klog_putchar(char c)
{
    (void)c;
}
#endif

/* --- Кольцевой журнал -------------------------------------------------- */

static char klog_static_ring[KLOG_RING_SIZE];
static char *klog_ring = klog_static_ring;
static size_t klog_cap = KLOG_RING_SIZE;
static size_t klog_ring_head;    /* индекс следующей записи */
static size_t klog_ring_len;     /* сколько байт сейчас хранится */
static size_t klog_ring_dropped; /* сколько байт перезаписано старыми */
static int klog_min_level = KLOG_DEFAULT_LEVEL;

static int klog_clamp_level(int level)
{
    if (level < KLOG_EMERG)
        return KLOG_EMERG;
    if (level > KLOG_DEBUG)
        return KLOG_DEBUG;
    return level;
}

/* Старт самой старой записи: head всегда указывает за последней. */
static size_t klog_ring_start(void)
{
    if (!klog_cap)
        return 0;
    return (klog_ring_head + klog_cap - klog_ring_len) % klog_cap;
}

static void klog_ring_putc(char c)
{
    if (c == '\0')
        return; /* NUL в журнал не кладём: его нельзя скопировать строкой */
    if (!klog_ring || !klog_cap)
        return;
    klog_ring[klog_ring_head] = c;
    klog_ring_head = (klog_ring_head + 1) % klog_cap;
    if (klog_ring_len < klog_cap)
        klog_ring_len++;
    else
        klog_ring_dropped++; /* только что перезаписан самый старый байт */
}

static int klog_ring_line_start = 1;
static int klog_debug_line_start = 1;
static void klog_emit_timed_char(char c, int to_debug, int to_ring);

void klog_init(void)
{
    size_t i;
    klog_ring = klog_static_ring;
    klog_cap = KLOG_RING_SIZE;
    for (i = 0; i < KLOG_RING_SIZE; i++)
        klog_static_ring[i] = '\0';
    klog_ring_head = 0;
    klog_ring_len = 0;
    klog_ring_dropped = 0;
    klog_min_level = KLOG_DEFAULT_LEVEL;
    klog_ring_line_start = 1;
    klog_debug_line_start = 1;
}

void klog_set_storage(char *buffer, size_t capacity)
{
    size_t old_len = klog_ring_len;
    size_t old_start;
    size_t keep;
    size_t drop;
    size_t i;

    if (!buffer || capacity < 2)
        return;
    old_start = klog_ring_start();
    keep = old_len < capacity ? old_len : capacity;
    drop = old_len - keep;
    for (i = 0; i < keep; i++) {
        size_t old_pos = (old_start + drop + i) % klog_cap;
        buffer[i] = klog_ring[old_pos];
    }
    klog_ring = buffer;
    klog_cap = capacity;
    klog_ring_len = keep;
    klog_ring_head = keep % capacity;
    klog_ring_dropped += drop;
}

void klog_set_min_level(int level)
{
    klog_min_level = klog_clamp_level(level);
}

int klog_get_min_level(void)
{
    return klog_min_level;
}

size_t klog_len(void)
{
    return klog_ring_len;
}

size_t klog_dropped(void)
{
    return klog_ring_dropped;
}

size_t klog_copy(char *dst, size_t cap)
{
    size_t n, start, i;

    if (!dst || cap == 0)
        return 0;
    n = klog_ring_len < cap - 1 ? klog_ring_len : cap - 1;
    start = klog_ring_start();
    for (i = 0; i < n; i++)
        dst[i] = klog_ring[(start + i) % klog_cap];
    dst[n] = '\0';
    return n;
}

void klog_dump(klog_emit_fn emit)
{
    size_t start, i;

    if (!emit)
        return;
    start = klog_ring_start();
    for (i = 0; i < klog_ring_len; i++)
        emit(klog_ring[(start + i) % klog_cap]);
}

/* --- Приёмники символов форматтера ------------------------------------- */

typedef struct {
    void (*put)(void *ctx, char c);
    void *ctx;
    size_t count; /* сколько символов отдано приёмнику (would-be длина) */
} ksink_t;

static void ksink_putc(ksink_t *sink, char c)
{
    sink->count++;
    sink->put(sink->ctx, c);
}

static void ksink_write(ksink_t *sink, const char *s, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++)
        ksink_putc(sink, s[i]);
}

static int ksink_result(const ksink_t *sink)
{
    return sink->count > (size_t)KLOG_INT_MAX ? KLOG_INT_MAX : (int)sink->count;
}

/* Буферный приёмник (ksnprintf): пишет до size-1, остальное только считает. */
typedef struct {
    char *buf;
    size_t size;
    size_t pos;
} kbuf_t;

static void kbuf_putc(void *ctx, char c)
{
    kbuf_t *buf = (kbuf_t *)ctx;
    if (buf->size > 0 && buf->pos < buf->size - 1)
        buf->buf[buf->pos++] = c;
}

/* Приёмник-функция (kformat_to): прямой вызов пользовательского emit. */
static void kfn_putc(void *ctx, char c)
{
    ((klog_emit_fn)ctx)(c);
}

/* Потоковый приёмник (kprintk): debugcon + журнал, без промежуточного буфера. */
static void kstream_putc(void *ctx, char c)
{
    (void)ctx;
    klog_emit_timed_char(c, 1, 1);
}

/* --- Форматтер ---------------------------------------------------------- */

/* Поле из n символов text с выравниванием по width. zero_pad действует
 * только для чисел (для строк/символов — пробелы, как в printf) и
 * применяется после знака (см. emit_number). */
static void emit_field(ksink_t *sink, const char *text, size_t len,
                       unsigned width, int left)
{
    unsigned pad = width > len ? width - (unsigned)len : 0;
    unsigned i;

    if (!left)
        for (i = 0; i < pad; i++)
            ksink_putc(sink, ' ');
    ksink_write(sink, text, len);
    if (left)
        for (i = 0; i < pad; i++)
            ksink_putc(sink, ' ');
}

/* Число: digits — уже в прямом порядке, без знака. */
static void emit_number(ksink_t *sink, char sign, const char *digits,
                        size_t len, unsigned width, int left, int zero_pad)
{
    size_t total = len + (sign != '\0' ? 1u : 0u);
    unsigned pad = width > total ? width - (unsigned)total : 0;
    unsigned i;

    if (!left && !zero_pad)
        for (i = 0; i < pad; i++)
            ksink_putc(sink, ' ');
    if (sign != '\0')
        ksink_putc(sink, sign);
    if (!left && zero_pad)
        for (i = 0; i < pad; i++)
            ksink_putc(sink, '0');
    ksink_write(sink, digits, len);
    if (left)
        for (i = 0; i < pad; i++)
            ksink_putc(sink, ' ');
}

/* unsigned long long -> цифры в прямом порядке (буфер от вызывающего,
 * минимум 22 байта: 20 десятичных цифр / 16 шестнадцатеричных). */
static size_t u64_to_digits(char *out, unsigned long long value,
                            unsigned base, int upper)
{
    char rev[22];
    size_t n = 0, i;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    do {
        rev[n++] = digits[value % base];
        value /= base;
    } while (value != 0);
    for (i = 0; i < n; i++)
        out[i] = rev[n - 1 - i];
    return n;
}

enum klen {
    KLEN_NONE,
    KLEN_L,
    KLEN_LL,
    KLEN_Z
};

static int kformat_into(ksink_t *sink, const char *fmt, va_list ap)
{
    while (*fmt != '\0') {
        const char *spec_start;
        unsigned width = 0;
        int left = 0, zero_pad = 0;
        enum klen lenmod = KLEN_NONE;
        char conv;
        char digits[22];
        size_t digit_len;

        if (*fmt != '%') {
            ksink_putc(sink, *fmt++);
            continue;
        }
        spec_start = fmt++;
        while (*fmt == '-' || *fmt == '0') {
            if (*fmt == '-')
                left = 1;
            else
                zero_pad = 1;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            /* Ширина насыщается: журнал/консоль не нуждаются в полях шире. */
            if (width <= KLOG_MAX_WIDTH)
                width = width * 10u + (unsigned)(*fmt - '0');
            if (width > KLOG_MAX_WIDTH)
                width = KLOG_MAX_WIDTH;
            fmt++;
        }
        if (*fmt == 'l') {
            if (fmt[1] == 'l') {
                lenmod = KLEN_LL;
                fmt += 2;
            } else {
                lenmod = KLEN_L;
                fmt++;
            }
        } else if (*fmt == 'z') {
            lenmod = KLEN_Z;
            fmt++;
        }
        conv = *fmt;
        if (conv != '\0')
            fmt++;

        switch (conv) {
        case '%':
            emit_field(sink, "%", 1, width, left);
            break;
        case 'c': {
            char ch = (char)va_arg(ap, int);
            emit_field(sink, &ch, 1, width, left);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            size_t len = 0;
            if (s == NULL)
                s = "(null)";
            while (s[len] != '\0')
                len++;
            emit_field(sink, s, len, width, left);
            break;
        }
        case 'd':
        case 'i': {
            long long value;
            unsigned long long magnitude;
            char sign = '\0';

            if (lenmod == KLEN_LL)
                value = va_arg(ap, long long);
            else if (lenmod == KLEN_L)
                value = va_arg(ap, long);
            else if (lenmod == KLEN_Z)
                value = va_arg(ap, ptrdiff_t);
            else
                value = va_arg(ap, int);

            if (value < 0) {
                sign = '-';
                /* -(v+1)+1 работает и для INT_MIN/LLONG_MIN. */
                magnitude = (unsigned long long)(-(value + 1)) + 1u;
            } else {
                magnitude = (unsigned long long)value;
            }
            digit_len = u64_to_digits(digits, magnitude, 10, 0);
            emit_number(sink, sign, digits, digit_len, width, left, zero_pad);
            break;
        }
        case 'u':
        case 'x':
        case 'X': {
            unsigned long long value;

            if (lenmod == KLEN_LL)
                value = va_arg(ap, unsigned long long);
            else if (lenmod == KLEN_L)
                value = va_arg(ap, unsigned long);
            else if (lenmod == KLEN_Z)
                value = va_arg(ap, size_t);
            else
                value = va_arg(ap, unsigned int);

            digit_len = u64_to_digits(digits, value, conv == 'u' ? 10u : 16u,
                                       conv == 'X');
            emit_number(sink, '\0', digits, digit_len, width, left, zero_pad);
            break;
        }
        case 'p': {
            void *ptr = va_arg(ap, void *);
            if (ptr == NULL) {
                emit_field(sink, "(null)", 6, width, left);
            } else {
                char text[2 + 16];
                size_t hex_len = u64_to_digits(
                    text + 2, (unsigned long long)(uintptr_t)ptr, 16, 0);
                text[0] = '0';
                text[1] = 'x';
                emit_field(sink, text, hex_len + 2, width, left);
            }
            break;
        }
        default:
            /* Неизвестная конверсия (или голый '%' в конце строки):
             * печатаем спецификатор буквально, аргумент не потребляем. */
            ksink_write(sink, spec_start, (size_t)(fmt - spec_start));
            break;
        }
    }
    return 0;
}

int kformat_to(klog_emit_fn emit, const char *fmt, va_list ap)
{
    ksink_t sink;

    if (!emit || !fmt)
        return -1;
    sink.put = kfn_putc;
    sink.ctx = (void *)emit;
    sink.count = 0;
    kformat_into(&sink, fmt, ap);
    return ksink_result(&sink);
}

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    kbuf_t kbuf;
    ksink_t sink;

    if (!fmt || (size > 0 && buf == NULL))
        return -1;
    kbuf.buf = buf;
    kbuf.size = size;
    kbuf.pos = 0;
    sink.put = kbuf_putc;
    sink.ctx = &kbuf;
    sink.count = 0;
    kformat_into(&sink, fmt, ap);
    if (size > 0)
        buf[kbuf.pos] = '\0';
    return ksink_result(&sink);
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    int result;

    va_start(ap, fmt);
    result = kvsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return result;
}

static void klog_timestamp_text(char *buf, unsigned cap)
{
#if !(defined(__STDC_HOSTED__) && __STDC_HOSTED__)
    uint32_t ms = timer_get_ticks();
    uint32_t sec = ms / 1000u;
    uint32_t frac = ms % 1000u;
    if (!buf || !cap)
        return;
    ksnprintf(buf, cap, "[%5u.%03u] ", (unsigned)sec, (unsigned)frac);
#else
    if (cap)
        buf[0] = '\0';
#endif
}

static void klog_emit_timed_char(char c, int to_debug, int to_ring)
{
    char ts[32];
    size_t i;
    int need_ts = 0;

    if ((to_debug && klog_debug_line_start && c != '\n') ||
        (to_ring && klog_ring_line_start && c != '\n'))
        need_ts = 1;
    if (need_ts) {
        klog_timestamp_text(ts, (unsigned)sizeof(ts));
        if (to_debug) {
            if (klog_debug_line_start && c != '\n') {
                for (i = 0; ts[i]; i++)
                    klog_putchar(ts[i]);
                klog_debug_line_start = 0;
            }
        }
        if (to_ring) {
            if (klog_ring_line_start && c != '\n') {
                for (i = 0; ts[i]; i++)
                    klog_ring_putc(ts[i]);
                klog_ring_line_start = 0;
            }
        }
    }
    if (to_debug)
        klog_putchar(c);
    if (to_ring)
        klog_ring_putc(c);
    if (to_debug && c == '\n')
        klog_debug_line_start = 1;
    if (to_ring && c == '\n')
        klog_ring_line_start = 1;
}

/* --- Ранний вывод -------------------------------------------------------- */

void kputc(char c)
{
    klog_emit_timed_char(c, 1, 1);
}

void kputs(const char *s)
{
    if (s == NULL)
        s = "(null)";
    while (*s != '\0')
        kputc(*s++);
}

static int kvprintk(const char *fmt, va_list ap)
{
    ksink_t sink;

    sink.put = kstream_putc;
    sink.ctx = NULL;
    sink.count = 0;
    kformat_into(&sink, fmt, ap);
    return ksink_result(&sink);
}

int klog_write(const char *s)
{
    if (!s)
        return 0;
    return kprintk("%s", s);
}

void klog_append(const char *s)
{
    if (!s)
        return;
    while (*s)
        klog_emit_timed_char(*s++, 0, 1);
}

int kprintk(const char *fmt, ...)
{
    va_list ap;
    int result;

    if (!fmt)
        return -1;
    va_start(ap, fmt);
    result = kvprintk(fmt, ap);
    va_end(ap);
    return result;
}

int klog_print(int level, const char *fmt, ...)
{
    va_list ap;
    int result;

    if (!fmt)
        return -1;
    if (klog_clamp_level(level) > klog_min_level)
        return 0; /* отфильтровано: ни в debugcon, ни в журнал */
    va_start(ap, fmt);
    result = kvprintk(fmt, ap);
    va_end(ap);
    return result;
}
