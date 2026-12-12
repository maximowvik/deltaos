/* tests/test_panic.c — host-тест для panic() (пункты 1.1.3 и 1.1.4 TODO).
 *
 * Собирается (цель `make test-panic`) с НАСТОЯЩИМИ kernel/panic.c и
 * kernel/printk.c; подменяются только точки железа:
 *   - klog_putchar()       — сильная версия вместо слабого outb 0xE9,
 *                            собирает вывод в буфер (аналог debugcon);
 *   - delta_panic_halt()   — сильная версия вместо слабых cli/hlt,
 *                            просто ставит флаг.
 * Так тест проверяет реальный panic(), а не его копию циклом в тесте.
 *
 * Проверяет:
 *   1. panic("...") выводит сообщение целиком и вызывает halt.
 *   2. panic("") выводит ничего, но halt всё равно вызывает.
 *   3. panic с переводом строки сохраняет его как есть.
 *   4. panic(NULL) не падает и печатает "(null)" (пункт 1.1.4).
 *   5. Сообщение panic() попадает в журнал klog (просмотр — `dmesg`).
 */

#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "kernel/panic.h"
#include "kernel/printk.h"

static char debugcon_buf[256];
static size_t debugcon_len = 0;
static int halt_called = 0;

void klog_putchar(char c)
{
    if (debugcon_len < sizeof(debugcon_buf) - 1) {
        debugcon_buf[debugcon_len++] = c;
        debugcon_buf[debugcon_len] = '\0';
    }
}

void delta_panic_halt(void)
{
    halt_called = 1;
}

static void reset_capture(void)
{
    debugcon_len = 0;
    halt_called = 0;
    memset(debugcon_buf, 0, sizeof(debugcon_buf));
    klog_init();
}

static void test_panic_output(void)
{
    char log_copy[256];

    reset_capture();
    panic("kernel panic: test");

    assert(strcmp(debugcon_buf, "kernel panic: test") == 0);
    assert(halt_called == 1);

    /* 1.1.4: тот же текст лежит в кольцевом журнале klog. */
    assert(klog_copy(log_copy, sizeof(log_copy)) == strlen("kernel panic: test"));
    assert(strcmp(log_copy, "kernel panic: test") == 0);
    printf("panic() output: '%s' — OK\n", debugcon_buf);
}

static void test_panic_empty(void)
{
    reset_capture();
    panic("");

    assert(strcmp(debugcon_buf, "") == 0);
    assert(halt_called == 1);
    assert(klog_len() == 0);
    printf("panic(\"\") output: empty — OK\n");
}

static void test_panic_special_chars(void)
{
    reset_capture();
    panic("Error: divide by zero\n");

    assert(strcmp(debugcon_buf, "Error: divide by zero\n") == 0);
    assert(halt_called == 1);
    printf("panic() with newline: '%s' — OK\n", debugcon_buf);
}

static void test_panic_null(void)
{
    reset_capture();
    panic(NULL);

    assert(strcmp(debugcon_buf, "(null)") == 0);
    assert(halt_called == 1);
    printf("panic(NULL) output: '(null)' — OK\n");
}

int main(void)
{
    test_panic_output();
    test_panic_empty();
    test_panic_special_chars();
    test_panic_null();
    puts("Panic tests passed");
    return 0;
}
