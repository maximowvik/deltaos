/* tests/printk_test.c — host-тесты раннего printk/klog (пункт 1.1.4 TODO).
 *
 * Линкуется с настоящим kernel/printk.c. Backend klog_putchar()
 * переопределён здесь сильной версией (слабая в printk.c отбрасывается
 * линкером) и собирает вывод в память — так же, как в QEMU его собирает
 * debugcon порта 0xE9.
 *
 * Покрывает 1.1.4.T1 (форматтер) и 1.1.4.T2 (журнал, уровни, кольцо).
 */

#define _POSIX_C_SOURCE 200809L
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "kernel/printk.h"

static int failures = 0;

#define CHECK(cond, ...)                                                  \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                   \
            printf(__VA_ARGS__);                                          \
            printf("\n");                                                 \
            failures++;                                                   \
        }                                                                 \
    } while (0)

/* --- Захват backend'а --------------------------------------------------- */

static char captured[16384];
static size_t captured_len = 0;

void klog_putchar(char c)
{
    if (captured_len < sizeof(captured) - 1) {
        captured[captured_len++] = c;
        captured[captured_len] = '\0';
    }
}

static void reset_state(void)
{
    klog_init();
    captured_len = 0;
    memset(captured, 0, sizeof(captured));
}

/* --- Прямой вызов kvsnprintf через обёртку --- */

static int wrap_vsnprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    int result;
    va_start(ap, fmt);
    result = kvsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return result;
}

/* --- 1.1.4.T1: форматтер ------------------------------------------------ */

static void test_basic_conversions(void)
{
    char buf[128];
    int n;

    n = ksnprintf(buf, sizeof(buf), "plain text");
    CHECK(n == 10 && strcmp(buf, "plain text") == 0,
          "literal: n=%d buf='%s'", n, buf);

    n = ksnprintf(buf, sizeof(buf), "%d %i %d", 42, -7, 0);
    CHECK(n == 7 && strcmp(buf, "42 -7 0") == 0, "%%d: '%s' n=%d", buf, n);

    n = ksnprintf(buf, sizeof(buf), "%u", 4294967295u);
    CHECK(strcmp(buf, "4294967295") == 0, "%%u max: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "%x %X", 0xbeefu, 0xbeefu);
    CHECK(strcmp(buf, "beef BEEF") == 0, "%%x/%%X: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "%x", 0u);
    CHECK(strcmp(buf, "0") == 0, "%%x zero: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "%c%c%c", 'D', 'e', 'l');
    CHECK(strcmp(buf, "Del") == 0, "%%c: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "100%%");
    CHECK(n == 4 && strcmp(buf, "100%") == 0, "%%%%: '%s' n=%d", buf, n);

    /* %p на хосте сверяем с libc-oracle для того же указателя. */
    {
        char expected[64];
        int value = 0;
        snprintf(expected, sizeof(expected), "%p", (void *)&value);
        n = ksnprintf(buf, sizeof(buf), "%p", (void *)&value);
        CHECK(strcmp(buf, expected) == 0, "%%p: '%s' != libc '%s'", buf, expected);
    }
}

static void test_int_edges_and_nulls(void)
{
    char buf[128];
    int n;

    n = ksnprintf(buf, sizeof(buf), "%d", INT_MIN);
    CHECK(strcmp(buf, "-2147483648") == 0, "INT_MIN: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "%lld", LLONG_MIN);
    CHECK(strcmp(buf, "-9223372036854775808") == 0, "LLONG_MIN: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "%llu", ULLONG_MAX);
    CHECK(strcmp(buf, "18446744073709551615") == 0, "ULLONG_MAX: '%s'", buf);

    /* NULL-строка и NULL-указатель: "(null)", как у glibc/Linux printk. */
    n = ksnprintf(buf, sizeof(buf), "[%s]", (const char *)NULL);
    CHECK(strcmp(buf, "[(null)]") == 0, "NULL %%s: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "[%p]", (void *)NULL);
    CHECK(strcmp(buf, "[(null)]") == 0, "NULL %%p: '%s'", buf);

    /* %c с NUL: байт вставляется, длина его учитывает, строка не рвётся. */
    memset(buf, '?', sizeof(buf));
    n = ksnprintf(buf, sizeof(buf), "A%cB", 0);
    CHECK(n == 3 && buf[0] == 'A' && buf[1] == '\0' && buf[2] == 'B' &&
              buf[3] == '\0',
          "%%c NUL: n=%d bytes=%d,%d,%d,%d", n, buf[0], buf[1], buf[2], buf[3]);

    /* Модификаторы длины читают аргумент своим типом. */
    n = ksnprintf(buf, sizeof(buf), "%ld", (long)-123456789L);
    CHECK(strcmp(buf, "-123456789") == 0, "%%ld: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "%zu %zx", (size_t)12345, (size_t)0xabc);
    CHECK(strcmp(buf, "12345 abc") == 0, "%%z: '%s'", buf);
}

static void test_width_and_padding(void)
{
    char buf[512];
    int n;

    n = ksnprintf(buf, sizeof(buf), "[%5d]", 42);
    CHECK(strcmp(buf, "[   42]") == 0, "%%5d: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "[%-5d]", 42);
    CHECK(strcmp(buf, "[42   ]") == 0, "%%-5d: '%s'", buf);

    /* Нули — после знака, как в printf. */
    n = ksnprintf(buf, sizeof(buf), "%05d", -42);
    CHECK(strcmp(buf, "-0042") == 0, "%%05d negative: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "%08x", 0xbeefu);
    CHECK(strcmp(buf, "0000beef") == 0, "%%08x: '%s'", buf);

    /* '-' отменяет '0'. */
    n = ksnprintf(buf, sizeof(buf), "[%-05d]", 42);
    CHECK(strcmp(buf, "[42   ]") == 0, "%%-05d: '%s'", buf);

    /* '0' для строк игнорируется (пробелы), как в printf. */
    n = ksnprintf(buf, sizeof(buf), "[%05s]", "ab");
    CHECK(strcmp(buf, "[   ab]") == 0, "%%05s: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "[%3s|%-3s|%3c]", "a", "b", 'x');
    CHECK(strcmp(buf, "[  a|b  |  x]") == 0, "str/char width: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "[%5%]");
    CHECK(strcmp(buf, "[    %]") == 0, "%%5%%%%: '%s'", buf);

    /* Ширина больше KLOG_MAX_WIDTH насыщается, а не крутит цикл вечно. */
    n = ksnprintf(buf, sizeof(buf), "%300d", 1);
    CHECK(n == (int)KLOG_MAX_WIDTH && buf[KLOG_MAX_WIDTH - 1] == '1' &&
              buf[0] == ' ',
          "width saturation: n=%d", n);
}

static void test_truncation_and_invalid(void)
{
    char buf[16];
    int n;

    /* snprintf-семантика: возврат — длина без NUL, хвост усечён. */
    n = ksnprintf(buf, 5, "hello world");
    CHECK(n == 11 && strcmp(buf, "hell") == 0,
          "truncate mid: n=%d buf='%s'", n, buf);

    n = ksnprintf(buf, 5, "%s-%d", "opcode", -7);
    CHECK(n == 9 && strcmp(buf, "opco") == 0,
          "truncate fmt: n=%d buf='%s'", n, buf);

    buf[0] = 'Z';
    n = ksnprintf(buf, 1, "abc");
    CHECK(n == 3 && buf[0] == '\0', "size 1: n=%d buf[0]=%d", n, buf[0]);

    n = ksnprintf(NULL, 0, "count %d", 3);
    CHECK(n == 7, "size 0 counting: n=%d", n);

    /* Невалидные аргументы: -1 и никакой записи вслепую. */
    n = ksnprintf(buf, sizeof(buf), NULL);
    CHECK(n == -1, "NULL fmt: n=%d", n);
    n = ksnprintf(NULL, 4, "abc");
    CHECK(n == -1, "NULL buf with size: n=%d", n);

    /* Обёртка над kvsnprintf тем же путём. */
    n = wrap_vsnprintf(buf, sizeof(buf), "v=%u", 9u);
    CHECK(n == 3 && strcmp(buf, "v=9") == 0, "kvsnprintf: '%s'", buf);
}

static void test_unknown_conversions(void)
{
    char buf[128];
    int n;

    /* Неизвестная конверсия печатается буквально и НЕ потребляет аргумент:
     * следующий %d читает свой 7, а не мусор. */
    n = ksnprintf(buf, sizeof(buf), "%q %d", 7);
    CHECK(n == 4 && strcmp(buf, "%q 7") == 0, "unknown %%q: '%s' n=%d", buf, n);

    n = ksnprintf(buf, sizeof(buf), "tail%");
    CHECK(n == 5 && strcmp(buf, "tail%") == 0, "trailing %%: '%s'", buf);

    n = ksnprintf(buf, sizeof(buf), "a%5");
    CHECK(n == 3 && strcmp(buf, "a%5") == 0, "trailing %%5: '%s'", buf);
}

static char emit_buf[256];
static size_t emit_len = 0;

static void collecting_emit(char c)
{
    if (emit_len < sizeof(emit_buf) - 1) {
        emit_buf[emit_len++] = c;
        emit_buf[emit_len] = '\0';
    }
}

static int call_format_to(const char *fmt, ...)
{
    va_list ap;
    int result;
    va_start(ap, fmt);
    result = kformat_to(collecting_emit, fmt, ap);
    va_end(ap);
    return result;
}

static void test_format_to(void)
{
    int n;

    emit_len = 0;
    emit_buf[0] = '\0';
    n = call_format_to("%s=0x%02x", "cr2", 0xfeu);
    CHECK(n == 8 && strcmp(emit_buf, "cr2=0xfe") == 0,
          "kformat_to: n=%d '%s'", n, emit_buf);

    emit_len = 0;
    n = call_format_to(NULL);
    CHECK(n == -1 && emit_len == 0, "kformat_to NULL fmt: n=%d len=%zu",
          n, emit_len);
}

/* --- 1.1.4.T2: потоки, уровни, журнал ----------------------------------- */

static void test_levels_and_stream(void)
{
    int n;

    reset_state();
    /* По умолчанию порог INFO: DEBUG отфильтрован полностью. */
    CHECK(klog_get_min_level() == KLOG_INFO, "default level=%d",
          klog_get_min_level());
    n = klog_print(KLOG_DEBUG, "hidden-debug");
    CHECK(n == 0 && captured_len == 0 && klog_len() == 0,
          "DEBUG filtered: n=%d cap=%zu len=%zu", n, captured_len, klog_len());

    n = klog_print(KLOG_ERR, "err %d", 3);
    CHECK(n == 5 && strcmp(captured, "err 3") == 0 && klog_len() == 5,
          "ERR passes: n=%d cap='%s' len=%zu", n, captured, klog_len());

    /* kprintk обходит фильтр всегда (как panic через kputs). */
    klog_set_min_level(KLOG_EMERG);
    captured_len = 0;
    captured[0] = '\0';
    n = kprintk("always");
    CHECK(n == 6 && strcmp(captured, "always") == 0,
          "kprintk bypass: n=%d cap='%s'", n, captured);

    /* Зажим порога в обе стороны. */
    klog_set_min_level(99);
    CHECK(klog_get_min_level() == KLOG_DEBUG, "clamp high=%d",
          klog_get_min_level());
    klog_set_min_level(-5);
    CHECK(klog_get_min_level() == KLOG_EMERG, "clamp low=%d",
          klog_get_min_level());

    /* Уровень сообщения тоже зажимается: 99 ведёт себя как DEBUG. */
    klog_set_min_level(KLOG_INFO);
    captured_len = 0;
    captured[0] = '\0';
    n = klog_print(99, "clamped");
    CHECK(n == 0 && captured_len == 0, "msg level clamp: n=%d", n);

    /* klog_init возвращает порог по умолчанию. */
    klog_init();
    CHECK(klog_get_min_level() == KLOG_INFO && klog_len() == 0,
          "init resets: level=%d len=%zu", klog_get_min_level(), klog_len());
}

static void test_kputs_and_nul(void)
{
    reset_state();

    kputs(NULL);
    CHECK(strcmp(captured, "(null)") == 0, "kputs NULL: '%s'", captured);
    CHECK(klog_len() == 6, "kputs NULL in ring: len=%zu", klog_len());

    /* NUL уходит в debugcon, но не в журнал (нельзя было бы скопировать). */
    captured_len = 0;
    kputc('\0');
    kputc('x');
    CHECK(captured_len == 2 && captured[0] == '\0' && captured[1] == 'x',
          "NUL to backend: len=%zu", captured_len);
    CHECK(klog_len() == 7 && captured_len == 2,
          "NUL not in ring: ring=%zu", klog_len());
}

static void test_ring_copy_and_dump(void)
{
    char copy[64];
    size_t n;

    reset_state();
    kputs("abc");
    kputs("def");
    CHECK(klog_len() == 6 && klog_dropped() == 0,
          "ring len/dropped: %zu/%zu", klog_len(), klog_dropped());

    n = klog_copy(copy, sizeof(copy));
    CHECK(n == 6 && strcmp(copy, "abcdef") == 0, "copy full: '%s'", copy);

    n = klog_copy(copy, 4);
    CHECK(n == 3 && strcmp(copy, "abc") == 0, "copy trunc: n=%zu '%s'", n, copy);

    copy[0] = 'Z';
    n = klog_copy(copy, 1);
    CHECK(n == 0 && copy[0] == '\0', "copy cap1: n=%zu", n);

    CHECK(klog_copy(copy, 0) == 0, "copy cap0");
    CHECK(klog_copy(NULL, 8) == 0, "copy NULL");

    /* dump отдаёт те же байты, что copy, в том же порядке. */
    emit_len = 0;
    emit_buf[0] = '\0';
    klog_dump(collecting_emit);
    CHECK(strcmp(emit_buf, "abcdef") == 0, "dump: '%s'", emit_buf);
    klog_dump(NULL); /* не падает */
}

static char big_copy[KLOG_RING_SIZE + 1];

static void test_ring_wrap(void)
{
    const size_t extra = 100; /* столько байт поверх полного кольца */
    size_t total = KLOG_RING_SIZE + extra;
    size_t i, n;

    reset_state();
    /* Детерминированный паттерн без NUL: i-й байт — 'A' + (i % 26). */
    for (i = 0; i < total; i++)
        kputc((char)('A' + (i % 26)));

    CHECK(klog_len() == KLOG_RING_SIZE, "wrapped len=%zu", klog_len());
    CHECK(klog_dropped() == extra, "wrapped dropped=%zu", klog_dropped());

    n = klog_copy(big_copy, sizeof(big_copy));
    CHECK(n == KLOG_RING_SIZE, "wrapped copy n=%zu", n);

    /* Остался хвост потока: первый сохранённый байт — с индексом 100. */
    for (i = 0; i < KLOG_RING_SIZE; i++) {
        char expected = (char)('A' + ((extra + i) % 26));
        if (big_copy[i] != expected) {
            CHECK(0, "wrap byte %zu: got '%c' want '%c'", i, big_copy[i],
                  expected);
            break;
        }
    }
    CHECK(big_copy[KLOG_RING_SIZE] == '\0', "wrap copy NUL-terminated");

    /* dump == copy и после переполнения. */
    CHECK(captured_len == total, "backend got all %zu bytes, got %zu",
          total, captured_len);
}

int main(void)
{
    test_basic_conversions();
    test_int_edges_and_nulls();
    test_width_and_padding();
    test_truncation_and_invalid();
    test_unknown_conversions();
    test_format_to();

    test_levels_and_stream();
    test_kputs_and_nul();
    test_ring_copy_and_dump();
    test_ring_wrap();

    if (failures != 0) {
        printf("printk tests FAILED: %d checks failed\n", failures);
        return 1;
    }
    printf("Printk tests passed (formatter, levels, ring buffer)\n");
    return 0;
}
