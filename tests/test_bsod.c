/* tests/test_bsod.c — host-тест диагностики BSOD (пункт INT-002).
 *
 * Собирается (цель `make test-bsod`) с НАСТОЯЩИМИ kernel/bsod.c,
 * kernel/panic.c и kernel/printk.c; подменяются только точки железа:
 *   - vga_* / rtc_* / process / sched / acpi / exceptions — заглушки;
 *   - bsod_test_inb()/bsod_test_outb() — COM1 (0x3F8) и debugcon (0xE9);
 *   - bsod_test_code_low/high — границы «кода ядра» для stack trace.
 *
 * Проверяет:
 *   1. Кадр исключения: останов, регистры из кадра, CPU ERROR, DIAG #PF,
 *      TASK, stack trace с адресами из кода и отрисовка на экране.
 *   2. Недоступная консоль (нулевой размер экрана): полный отчёт уходит
 *      в COM1, вызовов vga_put_cell нет.
 *   3. Программный останов (frame == NULL): дамп захваченных регистров,
 *      CPU ERROR: none, DIAG: software stop.
 *   4. Таймаут UART: вывод переключается на debugcon 0xE9, без зависания.
 *   5. panic() вызывает bsod_fatal() и после него delta_panic_halt().
 */

#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/bsod.h"
#include "kernel/panic.h"
#include "kernel/printk.h"
#include "kernel/exceptions.h"
#include "kernel/process.h"
#include "kernel/sched.h"
#include "drivers/video/vga.h"
#include "drivers/rtc/rtc.h"
#include "kernel/rtc_format.h"
#include "drivers/acpi/acpi.h"

#define OUT_CAP 32768u

static char serial_out[OUT_CAP];
static size_t serial_len;
static char debug_out[OUT_CAP];
static size_t debug_len;
static int serial_ready = 1;

static unsigned host_cols = 80;
static unsigned host_rows = 25;
static char screen[32][96];
static int vga_calls;

static uint64_t fake_stack[256];
static uint64_t fake_stack_low;
static uint64_t fake_stack_high;
uint64_t bsod_test_code_low;
uint64_t bsod_test_code_high;
static uint8_t fake_code[256];

static int panic_halted;

/* --- Заглушки hardware/ОС --------------------------------------------- */

uint8_t bsod_test_inb(uint16_t port)
{
    if (port == 0x3F8 + 5)
        return serial_ready ? 0x20 : 0;
    return 0;
}

static void append_char(char *buf, size_t *len, char c)
{
    if (*len + 1u < OUT_CAP) {
        buf[*len] = c;
        (*len)++;
        buf[*len] = '\0';
    }
}

void bsod_test_outb(uint16_t port, uint8_t value)
{
    if (port == 0x3F8)
        append_char(serial_out, &serial_len, (char)value);
    else if (port == 0xE9)
        append_char(debug_out, &debug_len, (char)value);
}

void vga_put_cell(int x, int y, char c, unsigned short fg, unsigned short bg)
{
    (void)fg;
    (void)bg;
    if (x >= 0 && x < 96 && y >= 0 && y < 32)
        screen[y][x] = c;
    vga_calls++;
}

unsigned vga_screen_cols(void) { return host_cols; }
unsigned vga_screen_rows(void) { return host_rows; }
void vga_cursor_set_visibility(int visible) { (void)visible; }

int rtc_read_datetime(rtc_datetime_t *datetime)
{
    if (!datetime)
        return 0;
    memset(datetime, 0, sizeof(*datetime));
    datetime->year = 2026;
    datetime->month = 1;
    datetime->day = 2;
    return 1;
}

int rtc_format_datetime(char *buffer, size_t size, const char *format,
                        const rtc_datetime_t *datetime)
{
    (void)format;
    (void)datetime;
    if (!buffer || size == 0)
        return RTC_FORMAT_INVALID;
    return snprintf(buffer, size, "2 January 2026  12:00");
}

int proc_current_pid(void) { return 42; }
const process_t *proc_find(int pid) { (void)pid; return NULL; }
const char *proc_state_name(proc_state_t state)
{
    (void)state;
    return "RUNNING";
}
int sched_current_cpu(void) { return 0; }
int sched_current_id(void) { return 1; }

void acpi_poweroff(void) { }
void acpi_reboot(void) { }
int acpi_poll_power_button(void) { return 0; }

const char *exception_name(uint32_t vector)
{
    switch (vector) {
    case EXC_VEC_DIVIDE_ERROR: return "divide-error";
    case EXC_VEC_NMI: return "nmi";
    case EXC_VEC_INVALID_OPCODE: return "invalid-opcode";
    case EXC_VEC_DOUBLE_FAULT: return "double-fault";
    case EXC_VEC_GENERAL_PROT: return "general-protection";
    case EXC_VEC_PAGE_FAULT: return "page-fault";
    case EXC_VEC_MACHINE_CHECK: return "machine-check";
    default: return "unknown";
    }
}

void exc_decode_page_fault(uint32_t err_code, exc_pf_info_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    out->present = (err_code & 1u) != 0;
    out->write = (err_code & 2u) != 0;
    out->user = (err_code & 4u) != 0;
    out->reserved = (err_code & 8u) != 0;
    out->instruction_fetch = (err_code & 16u) != 0;
    out->protection_key = (err_code & 32u) != 0;
    out->shadow_stack = (err_code & 64u) != 0;
}

void exc_decode_segment_error(uint32_t err_code, exc_segment_error_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    out->selector = err_code;
    out->index = (err_code >> 3) & 0x1FFFu;
    out->ti = (err_code & 4u) != 0;
    out->idt = (err_code & 2u) != 0;
    out->external = (err_code & 1u) != 0;
}

uint64_t exc_stack_low(void) { return fake_stack_low; }
uint64_t exc_stack_high(void) { return fake_stack_high; }

void klog_putchar(char c) { (void)c; }
void delta_panic_halt(void) { panic_halted = 1; }

/* --- Вспомогательные функции теста ------------------------------------ */

static void reset_state(void)
{
    unsigned x, y;

    serial_len = 0;
    debug_len = 0;
    serial_out[0] = '\0';
    debug_out[0] = '\0';
    serial_ready = 1;
    host_cols = 80;
    host_rows = 25;
    vga_calls = 0;
    for (y = 0; y < 32; y++)
        for (x = 0; x < 96; x++)
            screen[y][x] = ' ';
    memset(fake_stack, 0, sizeof(fake_stack));
    fake_stack_low = (uint64_t)(uintptr_t)fake_stack;
    fake_stack_high = fake_stack_low + sizeof(fake_stack);
    bsod_test_code_low = (uint64_t)(uintptr_t)fake_code;
    bsod_test_code_high = bsod_test_code_low + sizeof(fake_code);
    panic_halted = 0;
}

static void screen_row(int y, char *out, size_t cap)
{
    size_t i;

    if (cap == 0)
        return;
    for (i = 0; i + 1u < cap && i < 96u; i++)
        out[i] = screen[y][i];
    out[i] = '\0';
}

static void make_pf_frame(uint64_t *frame)
{
    memset(frame, 0, 23u * sizeof(uint64_t));
    fake_stack[0] = bsod_test_code_low + 16u;
    fake_stack[1] = bsod_test_code_low + 48u;

    frame[0] = 0x1111111111111111ull; /* rdi */
    frame[1] = 0x2222222222222222ull; /* rsi */
    frame[2] = fake_stack_low;        /* rbp */
    frame[3] = fake_stack_low;        /* rsp */
    frame[4] = 0x4444444444444444ull; /* rbx */
    frame[5] = 0x5555555555555555ull; /* rdx */
    frame[6] = 0x6666666666666666ull; /* rcx */
    frame[7] = 0x7777777777777777ull; /* rax */
    frame[17] = 0x7u;                 /* #PF: present, write, user */
    frame[18] = bsod_test_code_low + 4u;
    frame[19] = 0x08u;                /* kernel CS */
    frame[20] = 0x202u;               /* RFLAGS */
}

/* --- Тесты ------------------------------------------------------------- */

static void test_exception_frame(void)
{
    uint64_t frame[23];
    char row[97];
    char hex[32];

    reset_state();
    make_pf_frame(frame);
    bsod_fatal(0x00000100u | EXC_VEC_PAGE_FAULT, "page-fault", frame,
               0x12345678u);

    assert(strstr(serial_out, "DELTAOS_BSOD: code=0x0000010E name=page-fault"));
    assert(strstr(serial_out, "STOP CODE: 0x0000010E") != NULL);
    assert(strstr(serial_out, "WHAT FAILED: page-fault") != NULL);
    assert(strstr(serial_out, "DETAIL: Fatal CPU exception.") != NULL);
    assert(strstr(serial_out, "NOTE: page-fault") != NULL);
    assert(strstr(serial_out, "RAX: 0x7777777777777777") != NULL);
    assert(strstr(serial_out, "RBX: 0x4444444444444444") != NULL);
    assert(strstr(serial_out, "CPU ERROR: 0x00000007  present write user")
           != NULL);
    assert(strstr(serial_out, "DIAG: PF at CR2=0x12345678: protection write")
           != NULL);
    assert(strstr(serial_out, "TASK: pid=42") != NULL);
    assert(strstr(serial_out, "STACK: #0 0x") != NULL);

    snprintf(hex, sizeof(hex), "0x%llX",
             (unsigned long long)(bsod_test_code_low + 16u));
    assert(strstr(serial_out, hex) != NULL);

    assert(vga_calls > 0);
    screen_row(24, row, sizeof(row));
    assert(strstr(row, "Press Ctrl+Alt+Del") != NULL);
    screen_row(22, row, sizeof(row));
    assert(strstr(row, "STACK:") != NULL);
    printf("exception frame + stack trace — OK\n");
}

static void test_console_fallback(void)
{
    uint64_t frame[23];

    reset_state();
    make_pf_frame(frame);
    host_cols = 0;
    host_rows = 0;

    bsod_fatal(0x00000100u | EXC_VEC_PAGE_FAULT, "page-fault", frame, 1u);

    assert(vga_calls == 0);
    assert(strstr(serial_out, "DeltaOS 1.0 | Kernel 1.0") != NULL);
    assert(strstr(serial_out, "Fatal system error.") != NULL);
    assert(strstr(serial_out, "Restart required.") != NULL);
    assert(strstr(serial_out, "TECHNICAL INFORMATION") != NULL);
    assert(strstr(serial_out, "STOP CODE: 0x0000010E") != NULL);
    assert(strstr(serial_out, "STACK: #0 0x") != NULL);
    assert(strstr(serial_out, "Press Ctrl+Alt+Del or power off to restart.")
           != NULL);
    printf("console fallback to COM1 — OK\n");
}

static void test_software_stop(void)
{
    reset_state();
    bsod_fatal(0x00000001u, "panic test", NULL, 0);

    assert(strstr(serial_out, "DELTAOS_BSOD: code=0x00000001 name=KERNEL_PANIC")
           != NULL);
    assert(strstr(serial_out, "DETAIL: Kernel panic().") != NULL);
    assert(strstr(serial_out, "NOTE: panic test") != NULL);
    assert(strstr(serial_out, "RIP: 0x") != NULL);
    assert(strstr(serial_out, "RAX: 0x") != NULL);
    assert(strstr(serial_out, "RBP: 0x") != NULL);
    assert(strstr(serial_out, "RSP: 0x") != NULL);
    assert(strstr(serial_out, "CPU ERROR: none") != NULL);
    assert(strstr(serial_out, "DIAG: software stop") != NULL);
    assert(strstr(serial_out, "STACK:") != NULL);
    assert(vga_calls > 0);
    printf("software stop register dump — OK\n");
}

static void test_serial_timeout(void)
{
    reset_state();
    serial_ready = 0;

    bsod_fatal(0x0000DEADu, "timeout", NULL, 0);

    assert(serial_len == 0);
    assert(strstr(debug_out, "DELTAOS_BSOD") != NULL);
    assert(strstr(debug_out, "CPU ERROR: none") != NULL);
    printf("UART timeout -> debugcon — OK\n");
}

static void test_panic_uses_bsod(void)
{
    reset_state();
    panic("boom");

    assert(panic_halted == 1);
    assert(strstr(serial_out, "DELTAOS_BSOD: code=0x00000001") != NULL);
    assert(strstr(serial_out, "NOTE: boom") != NULL);
    assert(strstr(serial_out, "CPU ERROR: none") != NULL);
    printf("panic() -> BSOD — OK\n");
}

int main(void)
{
    test_exception_frame();
    test_console_fallback();
    test_software_stop();
    test_serial_timeout();
    test_panic_uses_bsod();
    puts("BSOD tests passed");
    return 0;
}
