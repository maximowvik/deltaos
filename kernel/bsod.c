/* kernel/bsod.c — красивый информативный синий экран смерти (BSOD).
 *
 * Вызывается из panic(), фатальных CPU-исключений и syscall SYS_BSOD
 * (программа /programs/debug/bsod.elf). Рисует полноэкранный синий
 * экран через vga_put_cell (работает и в VGA text, и в framebuffer),
 * дублирует отчёт в COM1 (маркер DELTAOS_BSOD) и останавливает CPU.
 *
 * Диагностика:
 *   - при исключении — регистры из кадра idt_common_stub;
 *   - при программном останове (panic/SYS_BSOD/ошибка драйвера) —
 *     регистры на входе bsod_fatal (RAX..RDI, RBP, RSP, RFLAGS, RIP);
 *   - stack trace — ограниченный скан kernel-стека с фильтром адресов
 *     в диапазоне [_start, _code_end) (frame pointers и unwind-таблицы
 *     в ядре не генерируются: -fomit-frame-pointer, -fno-asynchronous-unwind-tables);
 *   - весь отчёт всегда дублируется в COM1, поэтому при недоступной
 *     VGA-консоли (vga_fallback_com1/нулевой размер) диагностика не теряется;
 *     если UART не отвечает (таймаут), вывод уходит в debugcon (порт 0xE9). */

#include "bsod.h"
#include "drivers/video/vga.h"
#include "printk.h"
#include "version.h"
#include "process.h"
#include "sched.h"
#include "exceptions.h"
#include "drivers/rtc/rtc.h"
#include "drivers/acpi/acpi.h"
#include "rtc_format.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Границы исполняемого кода ядра: отличать адреса возврата от данных.
 * _code_end задаётся в kernel.ld сразу после .text (до .rodata). */
#if defined(BSOD_HOST_TEST)
extern uint64_t bsod_test_code_low;
extern uint64_t bsod_test_code_high;
#define BSOD_CODE_START bsod_test_code_low
#define BSOD_CODE_END   bsod_test_code_high
#else
extern char _start[];
extern char _code_end[];
#define BSOD_CODE_START ((uint64_t)(uintptr_t)_start)
#define BSOD_CODE_END   ((uint64_t)(uintptr_t)_code_end)
#endif

#define BSOD_BG     VGA_BLUE
#define BSOD_FG     VGA_BRIGHTWHITE
#define BSOD_ACCENT VGA_LIGHTCYAN
#define BSOD_WARN   VGA_YELLOW
#define BSOD_DIM    VGA_LIGHTGRAY

#define BSOD_SERIAL_SPIN 20000u
#define BSOD_TRACE_MAX   8u

typedef struct bsod_stop {
    uint32_t code;
    const char *name;
    const char *desc;
} bsod_stop_t;

static const bsod_stop_t g_bsod_stops[] = {
    { 0x00000001u, "KERNEL_PANIC", "Kernel panic()." },
    { 0x00000002u, "ASSERTION_FAILED", "Assertion failed." },
    { 0x00000003u, "DEBUG_TRIGGER", "Debug BSOD triggered." },
    { 0x00000050u, "PAGE_FAULT_IN_NONPAGED_AREA", "Invalid memory access." },
    { 0x000000C0u, "DRIVER_PACKAGE_INVALID", "Bad driver package." },
    { 0x000000C1u, "DRIVER_SANDBOX_VIOLATION", "Forbidden driver op." },
    { 0x000000C2u, "DRIVER_CRASHED", "Driver crashed." },
    { 0x0000007Bu, "DRIVER_IRQL_NOT_LESS_OR_EQUAL", "Bad driver address." },
    { 0x000000D1u, "IRQL_NOT_LESS_OR_EQUAL", "Invalid IRQL." },
    { 0x0000DEADu, "DEBUG_STOP", "Debug stop." },
};

static void bsod_lookup(uint32_t code, const char **name, const char **desc)
{
    size_t i;

    for (i = 0; i < sizeof(g_bsod_stops) / sizeof(g_bsod_stops[0]); i++) {
        if (g_bsod_stops[i].code == code) {
            *name = g_bsod_stops[i].name;
            *desc = g_bsod_stops[i].desc;
            return;
        }
    }
    if ((code & 0xFFFFFFE0u) == 0x00000100u) {
        uint32_t vec = code & 0x1Fu;
        *name = exception_name(vec);
        *desc = "Fatal CPU exception.";
        return;
    }
    *name = "UNKNOWN_STOP";
    *desc = "Unknown stop code.";
}

static bool bsod_addr_in_code(uint64_t addr)
{
    return addr >= BSOD_CODE_START && addr < BSOD_CODE_END;
}

/* Похоже ли, что по адресу стоит IRET/IRETD/IRETQ — возврат из обработчика.
 * Байты читаются только для адреса внутри кода ядра. */
static bool bsod_is_iret(uint64_t rip)
{
    const uint8_t *p;

    if (!bsod_addr_in_code(rip) || rip + 1 >= BSOD_CODE_END)
        return false;
    p = (const uint8_t *)(uintptr_t)rip;
    if (p[0] == 0xCFu)
        return true;
    return p[0] == 0x48u && p[1] == 0xCFu;
}

/* Чтение слова с проверкой, что адрес лежит в границах kernel-стека
 * текущей задачи (чтобы не получить #PF внутри BSOD). */
static bool bsod_stack_word(uint64_t addr, uint64_t *out)
{
    uint64_t lo = exc_stack_low();
    uint64_t hi = exc_stack_high();

    if (!out || lo == 0 || hi <= lo || hi < 8u || addr < lo || addr > hi - 8u)
        return false;
    *out = *(const volatile uint64_t *)(uintptr_t)addr;
    return true;
}

/* Расшифровка аппаратного error code исключения (frame[17]).
 * Возвращает false, если для этого вектора код ошибки не определён. */
static bool bsod_decode_cpu_error(uint32_t vector, uint32_t err,
                                  char *out, size_t size)
{
    exc_segment_error_t seg;
    exc_pf_info_t pf;

    switch (vector) {
    case EXC_VEC_GENERAL_PROT:
    case EXC_VEC_STACK_FAULT:
    case EXC_VEC_SEG_NOT_PRESENT:
    case EXC_VEC_INVALID_TSS:
        if (err == 0) {
            ksnprintf(out, size, "no selector");
            return true;
        }
        exc_decode_segment_error(err, &seg);
        /* В error code #GP/#NP/#SS/#TS нет RPL: только index/TI/IDT/EXT.
         * Поэтому «0x38» — это GDT[7], а не обязательно селектор 0x38
         * (это может быть и штатный пользовательский SS=0x3B). */
        ksnprintf(out, size, "idx=%u %s idt=%d ext=%d (RPL n/a)",
                  seg.index, seg.ti ? "LDT" : "GDT",
                  seg.idt ? 1 : 0, seg.external ? 1 : 0);
        return true;
    case EXC_VEC_PAGE_FAULT:
        exc_decode_page_fault(err, &pf);
        ksnprintf(out, size, "%s %s %s%s%s",
                  pf.present ? "present" : "not-present",
                  pf.write ? "write" : "read",
                  pf.user ? "user" : "kernel",
                  pf.instruction_fetch ? " instr" : "",
                  pf.reserved ? " reserved" : "");
        return true;
    default:
        return false;
    }
}

/* Короткий человеческий диагноз: что именно сломалось. */
static void bsod_diagnose(uint32_t vector, uint32_t err, uint64_t rip,
                          uint32_t cs, uint64_t cr2, bool has_frame,
                          char *out, size_t size)
{
    unsigned cpl = cs & 3u;

    switch (vector) {
    case EXC_VEC_GENERAL_PROT:
        if (has_frame && cpl == 0 && bsod_is_iret(rip)) {
            if (err != 0)
                ksnprintf(out, size, "GP on IRET: bad %s[%u] in return frame",
                          (err & 4u) ? "LDT" : "GDT", (err >> 3) & 0x1FFFu);
            else
                ksnprintf(out, size,
                          "GP on IRET: bad RFLAGS/RIP/RSP in return frame");
        } else if (err != 0)
            ksnprintf(out, size, "GP: bad selector 0x%X in ring%u",
                      err & 0xFFF8u, cpl);
        else
            ksnprintf(out, size,
                      "GP: privileged instruction or non-canonical address");
        break;
    case EXC_VEC_PAGE_FAULT: {
        exc_pf_info_t pf;
        exc_decode_page_fault(err, &pf);
        ksnprintf(out, size, "PF at CR2=0x%08X: %s %s %s%s",
                  (uint32_t)cr2,
                  !pf.present ? "not-present" : "protection",
                  pf.write ? "write" : "read",
                  pf.instruction_fetch ? "instr-fetch" : "data",
                  pf.reserved ? " reserved-bit" : "");
        break;
    }
    case EXC_VEC_DIVIDE_ERROR:
        ksnprintf(out, size, "divide error (#DE) at RIP=0x%08X",
                  (uint32_t)rip);
        break;
    case EXC_VEC_INVALID_OPCODE:
        ksnprintf(out, size, "invalid opcode (#UD) at RIP=0x%08X",
                  (uint32_t)rip);
        break;
    case EXC_VEC_DOUBLE_FAULT:
        ksnprintf(out, size, "double fault: broken stack or IDT frame");
        break;
    case EXC_VEC_STACK_FAULT:
        ksnprintf(out, size, "stack fault (#SS): invalid SS/stack");
        break;
    case EXC_VEC_SEG_NOT_PRESENT:
        ksnprintf(out, size, "segment not present (#NP) sel=0x%X", err);
        break;
    case EXC_VEC_INVALID_TSS:
        ksnprintf(out, size, "invalid TSS (#TS) sel=0x%X", err);
        break;
    default:
        if (vector <= 31u)
            ksnprintf(out, size, "fatal exception %u (%s)",
                      vector, exception_name(vector));
        else
            ksnprintf(out, size, "software stop (no CPU fault context)");
        break;
    }
}

/* --- Порт ввода-вывода (в host-тесте подменяется) --------------------- */
#if defined(BSOD_HOST_TEST)
uint8_t bsod_test_inb(uint16_t port);
void bsod_test_outb(uint16_t port, uint8_t value);
static inline uint8_t bsod_inb(uint16_t port) { return bsod_test_inb(port); }
static inline void bsod_outb(uint16_t port, uint8_t value)
{
    bsod_test_outb(port, value);
}
#else
static inline void bsod_outb(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t bsod_inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}
#endif

/* --- COM1 с таймаутом и fallback на debugcon 0xE9 --------------------- */
static bool g_bsod_serial_ok = true;

static void bsod_serial_char(char c)
{
    unsigned n;

    if (g_bsod_serial_ok) {
        for (n = 0; n < BSOD_SERIAL_SPIN; n++) {
            if (bsod_inb(0x3F8 + 5) & 0x20) {
                bsod_outb(0x3F8, (uint8_t)c);
                return;
            }
        }
        g_bsod_serial_ok = false;
    }
    bsod_outb(0xE9, (uint8_t)c);
}

static void bsod_serial(const char *s)
{
    if (!s)
        return;
    while (*s)
        bsod_serial_char(*s++);
}

static void bsod_serial_line(const char *s)
{
    bsod_serial(s);
    bsod_serial("\r\n");
}

/* --- Экран; весь текст дополнительно уходит в COM1 -------------------- */
static void bsod_clear(void)
{
    unsigned cols = vga_screen_cols();
    unsigned rows = vga_screen_rows();
    unsigned x, y;

    if (cols == 0 || rows == 0)
        return;
    for (y = 0; y < rows; y++)
        for (x = 0; x < cols; x++)
            vga_put_cell((int)x, (int)y, ' ', BSOD_FG, BSOD_BG);
    vga_cursor_set_visibility(0);
}

static void bsod_put(int x, int y, const char *s, unsigned short fg)
{
    unsigned cols = vga_screen_cols();

    if (!s || y < 0 || x < 0)
        return;
    while (*s && (unsigned)x < cols) {
        vga_put_cell(x, y, *s++, fg, BSOD_BG);
        x++;
    }
}

static void bsod_center(int y, const char *s, unsigned short fg)
{
    unsigned cols = vga_screen_cols();
    unsigned len = 0;
    int x;

    if (!s)
        return;
    while (s[len])
        len++;
    x = len >= cols ? 0 : (int)((cols - len) / 2);
    bsod_put(x, y, s, fg);
    bsod_serial_line(s);
}

static void bsod_rule(int y, char ch, unsigned short fg)
{
    unsigned cols = vga_screen_cols();
    unsigned x;

    for (x = 0; x < cols; x++)
        vga_put_cell((int)x, y, ch, fg, BSOD_BG);
}

/* Строка отчёта: на экран (с колонки 2) и дубль в COM1. */
static void bsod_line(int y, const char *s, unsigned short fg)
{
    bsod_put(2, y, s, fg);
    bsod_serial_line(s);
}

/* Занять кадр в формате idt_common_stub для программного останова.
 * Значения регистров снимаются на входе bsod_fatal, до любой логики. */
static void bsod_fill_sw_frame(uint64_t *f,
                               uint64_t rax, uint64_t rbx, uint64_t rcx,
                               uint64_t rdx, uint64_t rsi, uint64_t rdi,
                               uint64_t rbp, uint64_t rsp, uint64_t fl,
                               uint64_t rip)
{
    f[0] = rdi;
    f[1] = rsi;
    f[2] = rbp;
    f[3] = rsp;
    f[4] = rbx;
    f[5] = rdx;
    f[6] = rcx;
    f[7] = rax;
    f[17] = 0;
    f[18] = rip;
    f[19] = 0;
    f[20] = fl;
    f[21] = 0;
}

/* Ограниченный скан kernel-стека: кандидаты — адреса в коде ядра.
 * Unwind-таблицы и frame pointers не генерируются, поэтому это
 * эвристика, а не точный backtrace. */
static unsigned bsod_collect_trace(uint64_t rip, uint64_t rsp,
                                   uint64_t *out, unsigned max)
{
    uint64_t lo = exc_stack_low();
    uint64_t hi = exc_stack_high();
    uint64_t addr, val;
    unsigned n = 0;

    if (rip && bsod_addr_in_code(rip) && max)
        out[n++] = rip;
    if (lo == 0 || hi <= lo || rsp < lo || rsp >= hi)
        return n;
    addr = (rsp + 7u) & ~7ull;
    while (n < max && addr < hi && hi - addr >= 8u) {
        if (bsod_stack_word(addr, &val) && val && bsod_addr_in_code(val) &&
            (n == 0 || out[n - 1] != val))
            out[n++] = val;
        addr += 8u;
    }
    return n;
}

static void bsod_draw(uint32_t code, const char *detail,
                      const uint64_t *frame, uint64_t cr2)
{
    const char *name, *desc;
    char line[128];
    char when[48];
    char diag[96];
    uint64_t trace[BSOD_TRACE_MAX];
    unsigned trace_n;
    uint32_t vector = 0xFFFFFFFFu;
    int pid;
    bool have_iret = false;
    bool have_cpu;
    uint64_t iret_words[5];
    uint64_t cs, eflags, rip, err, rsp;
    unsigned cpl;

    bsod_lookup(code, &name, &desc);
    if ((code & 0xFFFFFFE0u) == 0x00000100u)
        vector = code & 0x1Fu;

    bsod_clear();

    bsod_line(0, "DeltaOS " DELTA_OS_VERSION " | Kernel " DELTA_KERNEL_VERSION,
              BSOD_ACCENT);
    {
        rtc_datetime_t now;
        if (rtc_read_datetime(&now) &&
            rtc_format_datetime(when, sizeof(when), "%d %B %Y  %T", &now) >= 0) {
            bsod_put((int)(vga_screen_cols() > 32 ? vga_screen_cols() - 30 : 2),
                     0, when, BSOD_ACCENT);
            bsod_serial_line(when);
        }
    }
    bsod_rule(1, '=', BSOD_ACCENT);

    bsod_center(3, "DeltaOS :(", BSOD_FG);
    bsod_center(4, "Fatal system error.", BSOD_ACCENT);
    bsod_center(5, "Restart required.", BSOD_FG);
    bsod_center(6, "Collecting error info... 100%", BSOD_WARN);
    bsod_rule(7, '-', BSOD_DIM);

    ksnprintf(line, sizeof(line), "DELTAOS_BSOD: code=0x%08X name=%s", code, name);
    bsod_serial_line(line);

    ksnprintf(line, sizeof(line), "STOP CODE: 0x%08X", code);
    bsod_line(9, line, BSOD_FG);
    ksnprintf(line, sizeof(line), "WHAT FAILED: %s", name);
    bsod_line(10, line, BSOD_WARN);
    ksnprintf(line, sizeof(line), "DETAIL: %s", desc);
    bsod_line(11, line, BSOD_FG);
    if (detail && detail[0]) {
        ksnprintf(line, sizeof(line), "NOTE: %s", detail);
        bsod_line(12, line, BSOD_DIM);
    }

    bsod_rule(13, '-', BSOD_DIM);
    bsod_line(14, "TECHNICAL INFORMATION", BSOD_ACCENT);

    cs = frame[19];
    eflags = frame[20];
    rip = frame[18];
    err = frame[17];
    have_cpu = (cs != 0); /* у программного останова CS=0 */
    cpl = (unsigned)(cs & 3u);
    rsp = (cpl == 3u) ? frame[21] : frame[3];

    ksnprintf(line, sizeof(line),
              "RIP: 0x%llX [ring%u] CS: 0x%X RFLAGS: 0x%llX",
              (unsigned long long)rip, cpl, (unsigned)(cs & 0xFFFFu),
              (unsigned long long)eflags);
    bsod_line(15, line, BSOD_FG);
    ksnprintf(line, sizeof(line),
              "RAX: 0x%llX  RBX: 0x%llX  RCX: 0x%llX",
              (unsigned long long)frame[7],
              (unsigned long long)frame[4],
              (unsigned long long)frame[6]);
    bsod_line(16, line, BSOD_FG);
    ksnprintf(line, sizeof(line),
              "RDX: 0x%llX  RSI: 0x%llX  RDI: 0x%llX",
              (unsigned long long)frame[5],
              (unsigned long long)frame[1],
              (unsigned long long)frame[0]);
    bsod_line(17, line, BSOD_FG);
    ksnprintf(line, sizeof(line),
              "RBP: 0x%llX  RSP: 0x%llX  CR2: 0x%llX",
              (unsigned long long)frame[2],
              (unsigned long long)rsp,
              (unsigned long long)cr2);
    bsod_line(18, line, BSOD_FG);

    if (have_cpu) {
        bool have_dec = bsod_decode_cpu_error(vector, (uint32_t)err,
                                              diag, sizeof(diag));
        if (have_dec)
            ksnprintf(line, sizeof(line), "CPU ERROR: 0x%08X  %s",
                      (uint32_t)err, diag);
        else
            ksnprintf(line, sizeof(line), "CPU ERROR: 0x%08X", (uint32_t)err);
        bsod_line(20, line, BSOD_WARN);
    } else {
        bsod_line(20, "CPU ERROR: none", BSOD_DIM);
    }

    bsod_diagnose(vector, (uint32_t)err, rip, (uint32_t)cs, cr2,
                  have_cpu, diag, sizeof(diag));
    ksnprintf(line, sizeof(line), "DIAG: %s", diag);
    bsod_line(21, line, BSOD_ACCENT);

    if (have_cpu && vector == EXC_VEC_GENERAL_PROT && cpl == 0u &&
        bsod_is_iret(rip)) {
        have_iret = true;
        for (unsigned i = 0; i < 5u; i++) {
            if (!bsod_stack_word(rsp + (uint64_t)i * 8u, &iret_words[i])) {
                have_iret = false;
                break;
            }
        }
    }

    pid = proc_current_pid();
    {
        const process_t *p = proc_find(pid);
        const char *pname = (p && p->name[0]) ? p->name : "?";
        const char *pstate = p ? proc_state_name(p->state) : "?";
        ksnprintf(line, sizeof(line),
                  "TASK: pid=%d \"%s\" %s  CPU=%d task=%d",
                  pid, pname, pstate, sched_current_cpu(),
                  sched_current_id());
        bsod_line(19, line, BSOD_FG);
    }

    if (have_iret) {
        ksnprintf(line, sizeof(line),
                  "IRET-> RIP: 0x%llX  CS: 0x%X  RFLAGS: 0x%llX",
                  (unsigned long long)iret_words[0],
                  (unsigned)(iret_words[1] & 0xFFFFu),
                  (unsigned long long)iret_words[2]);
        bsod_line(22, line, BSOD_ACCENT);
        ksnprintf(line, sizeof(line),
                  "       RSP: 0x%llX  SS: 0x%X",
                  (unsigned long long)iret_words[3],
                  (unsigned)(iret_words[4] & 0xFFFFu));
        bsod_line(23, line, BSOD_ACCENT);
    }

    trace_n = bsod_collect_trace(rip, frame[3], trace, BSOD_TRACE_MAX);
    {
        size_t pos;
        int k;
        unsigned i;

        k = ksnprintf(line, sizeof(line), "STACK:");
        pos = (k > 0) ? (size_t)k : 0;
        for (i = 0; i < trace_n && pos + 1u < sizeof(line); i++) {
            k = ksnprintf(line + pos, sizeof(line) - pos,
                          " #%u 0x%llX", i, (unsigned long long)trace[i]);
            if (k <= 0)
                break;
            pos += (size_t)k;
            if (pos >= sizeof(line))
                pos = sizeof(line) - 1u;
        }
        if (trace_n == 0)
            ksnprintf(line, sizeof(line), "STACK: unavailable");
        if (!have_iret)
            bsod_put(2, 22, line, BSOD_ACCENT);
        bsod_serial_line(line);
    }
    bsod_line(24, "Press Ctrl+Alt+Del or power off to restart.", BSOD_FG);
}

/* --- Выход из BSOD: Ctrl+Alt+Del и ACPI power button ------------------ */

static unsigned char g_bsod_ctrl1, g_bsod_alt1, g_bsod_e0_1;
static unsigned char g_bsod_ctrl2, g_bsod_alt2, g_bsod_e0_2, g_bsod_f0_2;

static int bsod_feed_scancode(uint8_t sc)
{
    int cad = 0;

    /* Scan code set 1 (translated 8042 / QEMU / VirtualBox PS/2). */
    if (sc == 0xE0) {
        g_bsod_e0_1 = 1;
    } else {
        uint8_t brk = (uint8_t)(sc & 0x80);
        uint8_t code = (uint8_t)(sc & 0x7F);
        if (!g_bsod_e0_1) {
            if (code == 0x1D)
                g_bsod_ctrl1 = !brk;
            else if (code == 0x38)
                g_bsod_alt1 = !brk;
            else if (code == 0x53 && !brk && g_bsod_ctrl1 && g_bsod_alt1)
                cad = 1;
        } else {
            if (code == 0x1D)
                g_bsod_ctrl1 = !brk;
            else if (code == 0x38)
                g_bsod_alt1 = !brk;
            else if (code == 0x53 && !brk && g_bsod_ctrl1 && g_bsod_alt1)
                cad = 1;
        }
        g_bsod_e0_1 = 0;
    }

    /* Scan code set 2 (some real controllers/keyboards). Separate state,
     * so bytes from set 1 cannot produce a false Ctrl+Alt+Del. */
    if (sc == 0xE0) {
        g_bsod_e0_2 = 1;
    } else if (sc == 0xF0) {
        g_bsod_f0_2 = 1;
    } else {
        int brk2 = g_bsod_f0_2;
        g_bsod_f0_2 = 0;
        if (!g_bsod_e0_2) {
            if (sc == 0x14)
                g_bsod_ctrl2 = !brk2;
            else if (sc == 0x11)
                g_bsod_alt2 = !brk2;
        } else {
            if (sc == 0x14)
                g_bsod_ctrl2 = !brk2;
            else if (sc == 0x11)
                g_bsod_alt2 = !brk2;
            else if (sc == 0x71 && !brk2 && g_bsod_ctrl2 && g_bsod_alt2)
                cad = 1;
        }
        g_bsod_e0_2 = 0;
    }
    return cad;
}

static int bsod_poll_cad(void)
{
    int cad = 0;
    int guard = 0;

    while ((bsod_inb(0x64) & 0x01) && guard++ < 64) {
        uint8_t status = bsod_inb(0x64);
        uint8_t sc = bsod_inb(0x60);
        if (status & 0x20)
            continue; /* PS/2 mouse byte */
        if (bsod_feed_scancode(sc))
            cad = 1;
    }
    return cad;
}

static void bsod_triple_fault(void)
{
    struct {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) idtr = { 0, 0 };

    __asm__ volatile("cli");
    __asm__ volatile("lidt %0" : : "m"(idtr));
    __asm__ volatile("int $3");
    for (;;)
        __asm__ volatile("cli; hlt");
}

static void bsod_reboot_now(void)
{
    bsod_serial_line("DELTAOS_BSOD: Ctrl+Alt+Del reboot");
    acpi_reboot();
    bsod_triple_fault();
}

static void bsod_poweroff_now(void)
{
    bsod_serial_line("DELTAOS_BSOD: power button -> poweroff");
    acpi_poweroff();
}

static __attribute__((unused)) void bsod_wait_forever(void)
{
    for (;;) {
        if (bsod_poll_cad())
            bsod_reboot_now();
        if (acpi_poll_power_button())
            bsod_poweroff_now();
        __asm__ volatile("pause");
    }
}

void bsod_fatal(uint32_t code, const char *detail,
                const uint64_t *frame, uint64_t cr2)
{
    uint64_t swframe[23];
    uint64_t rax = 0, rbx = 0, rcx = 0, rdx = 0, rsi = 0, rdi = 0;
    uint64_t rbp = 0, rsp = 0, fl = 0;

    if (!frame) {
        /* Снимок регистров на входе. Inline-asm объявляет все
         * читаемые регистры выходами, чтобы компилятор не переиспользовал
         * их до снятия. */
        __asm__ volatile(
            "movq %%rsp, %6\n\t"
            "movq %%rbp, %7\n\t"
            "pushfq\n\t"
            "popq %8\n\t"
            : "=a"(rax), "=b"(rbx), "=c"(rcx), "=d"(rdx),
              "=S"(rsi), "=D"(rdi), "=m"(rsp), "=m"(rbp), "=m"(fl)
            :
            : "memory");
        bsod_fill_sw_frame(swframe, rax, rbx, rcx, rdx, rsi, rdi,
                           rbp, rsp, fl,
                           (uint64_t)(uintptr_t)__builtin_return_address(0));
        frame = swframe;
    }

#if !defined(BSOD_HOST_TEST)
    __asm__ volatile("cli");
#endif
    g_bsod_ctrl1 = g_bsod_alt1 = g_bsod_e0_1 = 0;
    g_bsod_ctrl2 = g_bsod_alt2 = g_bsod_e0_2 = g_bsod_f0_2 = 0;
    g_bsod_serial_ok = true;

    bsod_draw(code, detail, frame, cr2);
#if !defined(BSOD_HOST_TEST)
    bsod_wait_forever();
#endif
}
