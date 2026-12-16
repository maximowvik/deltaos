/* kernel/bsod.c — красивый информативный синий экран смерти (BSOD).
 *
 * Вызывается из panic(), фатальных CPU-исключений и syscall SYS_BSOD
 * (программа /programs/debug/bsod.elf). Рисует полноэкранный синий
 * экран через vga_put_cell (работает и в VGA text, и в framebuffer),
 * дублирует отчёт в COM1 (маркер DELTAOS_BSOD) и останавливает CPU. */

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
#include <stddef.h>

#define BSOD_BG     VGA_BLUE
#define BSOD_FG     VGA_BRIGHTWHITE
#define BSOD_ACCENT VGA_LIGHTCYAN
#define BSOD_WARN   VGA_YELLOW
#define BSOD_DIM    VGA_LIGHTGRAY

typedef struct bsod_stop {
    uint32_t code;
    const char *name;
    const char *desc;
} bsod_stop_t;

static const bsod_stop_t g_bsod_stops[] = {
    { 0x00000001u, "KERNEL_PANIC", "Kernel panic() was called." },
    { 0x00000002u, "ASSERTION_FAILED", "A kernel assertion failed." },
    { 0x00000003u, "DEBUG_TRIGGER", "Debug BSOD program was invoked." },
    { 0x00000050u, "PAGE_FAULT_IN_NONPAGED_AREA",
      "Invalid memory was referenced." },
    { 0x000000C0u, "DRIVER_PACKAGE_INVALID",
      "A driver package in /system/drivers is broken or invalid." },
    { 0x000000C1u, "DRIVER_SANDBOX_VIOLATION",
      "A driver attempted a forbidden operation." },
    { 0x000000C2u, "DRIVER_CRASHED",
      "A loaded driver terminated unexpectedly." },
    { 0x0000007Bu, "DRIVER_IRQL_NOT_LESS_OR_EQUAL",
      "A driver accessed an invalid address." },
    { 0x000000D1u, "IRQL_NOT_LESS_OR_EQUAL",
      "A kernel routine used an invalid IRQL." },
    { 0x0000DEADu, "DEBUG_STOP", "A debug stop was requested." },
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
        *desc = "A fatal CPU exception occurred in the kernel.";
        return;
    }
    *name = "UNKNOWN_STOP_CODE";
    *desc = "An unknown stop code was reported to DeltaOS.";
}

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

static void bsod_serial_char(char c)
{
    while (!(bsod_inb(0x3F8 + 5) & 0x20)) { }
    bsod_outb(0x3F8, (uint8_t)c);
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
}

static void bsod_rule(int y, char ch, unsigned short fg)
{
    unsigned cols = vga_screen_cols();
    unsigned x;
    for (x = 0; x < cols; x++)
        vga_put_cell((int)x, y, ch, fg, BSOD_BG);
}

static void bsod_draw(uint32_t code, const char *detail,
                      const uint64_t *frame, uint64_t cr2)
{
    const char *name, *desc;
    char line[128];
    char when[48];

    bsod_lookup(code, &name, &desc);
    bsod_clear();

    bsod_put(2, 0, "DeltaOS " DELTA_OS_VERSION " | Kernel " DELTA_KERNEL_VERSION,
             BSOD_ACCENT);
    {
        rtc_datetime_t now;
        if (rtc_read_datetime(&now) &&
            rtc_format_datetime(when, sizeof(when), "%d %B %Y  %T", &now) >= 0)
            bsod_put((int)(vga_screen_cols() > 32 ? vga_screen_cols() - 30 : 2),
                     0, when, BSOD_ACCENT);
    }
    bsod_rule(1, '=', BSOD_ACCENT);

    bsod_center(3, "DeltaOS :(", BSOD_FG);
    bsod_center(4, "A fatal system error has occurred.", BSOD_ACCENT);
    bsod_center(5, "Your system needs to restart.", BSOD_FG);
    bsod_center(6, "Collecting error information... 100%", BSOD_WARN);
    bsod_rule(7, '-', BSOD_DIM);

    ksnprintf(line, sizeof(line), "STOP CODE: 0x%08X", code);
    bsod_put(2, 9, line, BSOD_FG);
    ksnprintf(line, sizeof(line), "WHAT FAILED: %s", name);
    bsod_put(2, 10, line, BSOD_WARN);
    ksnprintf(line, sizeof(line), "DETAIL: %s", desc);
    bsod_put(2, 11, line, BSOD_FG);
    if (detail && detail[0]) {
        ksnprintf(line, sizeof(line), "NOTE: %s", detail);
        bsod_put(2, 12, line, BSOD_DIM);
    }

    bsod_rule(13, '-', BSOD_DIM);
    bsod_put(2, 14, "TECHNICAL INFORMATION", BSOD_ACCENT);
    if (frame) {
        ksnprintf(line, sizeof(line),
                  "EIP: 0x%08X  CS: 0x%04X  EFLAGS: 0x%08X",
                  frame[18], frame[19], frame[20]);
        bsod_put(2, 15, line, BSOD_FG);
        ksnprintf(line, sizeof(line),
                  "EAX: 0x%08X  EBX: 0x%08X  ECX: 0x%08X",
                  frame[7], frame[4], frame[6]);
        bsod_put(2, 16, line, BSOD_FG);
        ksnprintf(line, sizeof(line),
                  "EDX: 0x%08X  ESI: 0x%08X  EDI: 0x%08X",
                  frame[5], frame[1], frame[0]);
        bsod_put(2, 17, line, BSOD_FG);
        ksnprintf(line, sizeof(line),
                  "EBP: 0x%08X  ESP: 0x%08X  CR2: 0x%08X",
                  frame[2], frame[3], cr2);
        bsod_put(2, 18, line, BSOD_FG);
    } else {
        ksnprintf(line, sizeof(line),
                  "Register dump unavailable (triggered by %s).", detail ? detail : "software");
        bsod_put(2, 15, line, BSOD_FG);
        ksnprintf(line, sizeof(line), "CR2: 0x%08X", cr2);
        bsod_put(2, 16, line, BSOD_FG);
    }
    ksnprintf(line, sizeof(line), "TASK: pid=%d  CPU=%d  VERSION: DeltaOS %s",
              proc_current_pid(), sched_current_id(), DELTA_OS_VERSION);
    bsod_put(2, 19, line, BSOD_FG);

    bsod_rule(20, '=', BSOD_ACCENT);
    bsod_put(2, 21, "If this is the first time you've seen this stop screen, restart your computer.",
             BSOD_DIM);
    bsod_put(2, 22, "Press Ctrl+Alt+Del or power off to restart.", BSOD_FG);
    ksnprintf(line, sizeof(line), "Error code: 0x%08X", code);
    bsod_put(2, 23, line, BSOD_WARN);

    {
        char marker[96];
        ksnprintf(marker, sizeof(marker), "DELTAOS_BSOD: code=0x%08X name=%s",
                  code, name);
        bsod_serial_line(marker);
        ksnprintf(marker, sizeof(marker), "STOP CODE: 0x%08X", code);
        bsod_serial_line(marker);
        ksnprintf(marker, sizeof(marker), "WHAT FAILED: %s", name);
        bsod_serial_line(marker);
        ksnprintf(marker, sizeof(marker), "DETAIL: %s", desc);
        bsod_serial_line(marker);
        if (detail && detail[0]) {
            ksnprintf(marker, sizeof(marker), "NOTE: %s", detail);
            bsod_serial_line(marker);
        }
    }
}

/* --- Выход из BSOD: Ctrl+Alt+Del и ACPI power button ------------------ */

static int g_bsod_ctrl1, g_bsod_alt1, g_bsod_e0_1;
static int g_bsod_ctrl2, g_bsod_alt2, g_bsod_e0_2, g_bsod_f0_2;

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

static void bsod_wait_forever(void)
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
    __asm__ volatile("cli");
    g_bsod_ctrl1 = g_bsod_alt1 = g_bsod_e0_1 = 0;
    g_bsod_ctrl2 = g_bsod_alt2 = g_bsod_e0_2 = g_bsod_f0_2 = 0;
    bsod_draw(code, detail, frame, cr2);
    bsod_wait_forever();
}
