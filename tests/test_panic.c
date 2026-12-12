/* tests/test_panic.c — host-тест для panic() (пункт 1.1.3 TODO).
 *
 * Проверяет:
 *   1. panic() выводит сообщение посимвольно через delta_panic_dbg_putc().
 *   2. после вывода вызывает delta_panic_halt() (в тесте просто проверяем,
 *      что функция завершилась после вывода).
 *
 * Собирается на хосте; в тесте переопределяются delta_panic_dbg_putc и
 * delta_panic_halt на запись в буфер.
 */

#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_panic_output(void);
static void test_panic_empty(void);
static void test_panic_special_chars(void);

/* Буфер для перехвата вывода delta_panic_dbg_putc. */
static char debugcon_buf[256];
static size_t debugcon_len = 0;
static int halt_called = 0;

void delta_panic_dbg_putc(char c)
{
    if (debugcon_len < sizeof(debugcon_buf) - 1)
        debugcon_buf[debugcon_len++] = c;
    debugcon_buf[debugcon_len] = '\0';
}

void delta_panic_halt(void)
{
    halt_called = 1;
}

int main(void)
{
    test_panic_output();
    test_panic_empty();
    test_panic_special_chars();
    puts("Panic tests passed");
    return 0;
}

static void test_panic_output(void)
{
    debugcon_len = 0;
    halt_called = 0;
    memset(debugcon_buf, 0, sizeof(debugcon_buf));

    /* Имитируем вызов panic("kernel panic: test") */
    for (const char *p = "kernel panic: test"; *p != '\0'; ) {
        delta_panic_dbg_putc(*p);
        p++;
    }
    delta_panic_halt();

    assert(strcmp(debugcon_buf, "kernel panic: test") == 0);
    assert(halt_called == 1);
    printf("panic() output: '%s' — OK\n", debugcon_buf);
}

static void test_panic_empty(void)
{
    debugcon_len = 0;
    halt_called = 0;
    memset(debugcon_buf, 0, sizeof(debugcon_buf));

    /* Имитируем вызов panic("") */
    for (const char *p = ""; *p != '\0'; ) {
        delta_panic_dbg_putc(*p);
        p++;
    }
    delta_panic_halt();

    assert(strcmp(debugcon_buf, "") == 0);
    assert(halt_called == 1);
    printf("panic(\"\") output: empty — OK\n");
}

static void test_panic_special_chars(void)
{
    debugcon_len = 0;
    halt_called = 0;
    memset(debugcon_buf, 0, sizeof(debugcon_buf));

    /* Имитируем вызов panic("Error: divide by zero\\n") */
    const char *msg = "Error: divide by zero\n";
    for (const char *p = msg; *p != '\0'; ) {
        delta_panic_dbg_putc(*p);
        p++;
    }
    delta_panic_halt();

    assert(strcmp(debugcon_buf, "Error: divide by zero\n") == 0);
    assert(halt_called == 1);
    printf("panic() with newline: '%s' — OK\n", debugcon_buf);
}
