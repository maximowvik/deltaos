#include "shell.h"
#include "drivers/filesystem/fs.h"
#include "drivers/filesystem/block.h"
#include "drivers/filesystem/part.h"
#include "elf.h"
#include "drivers/video/vga.h"
#include "drivers/system/power.h"
#include "drivers/acpi/acpi.h"
#include "drivers/rtc/rtc.h"
#include "printk.h"
#include "vmem.h"
#include "exceptions.h"
#include "heap.h"
#include "physmem.h"
#include "cpu.h"
#include "rtc_format.h"
#include "status.h"
#include "version.h"
#include "sched.h"
#include "smp.h"
#include "process.h"
#include "thread.h"
#include "input/keyboard/keyboard.h"
#include "input/keyboard/ps2.h"
#include "input/mouse/mouse.h"
#include "drivers/usb/usb.h"

/* The normal interactive shell is the user-space program
 * programs/shell/shell.elf; the kernel exposes its command implementations
 * via SYS_SHELL_INIT / SYS_SHELL_CMD. A compact in-kernel line editor and
 * loop below is kept as a fallback for media without that ELF (e.g. a
 * CD-only boot where the ISO image has no /programs directory). */
#define SHELL_CMD_MAX 128
#define SHELL_HISTORY_MAX 10

static char cmd_line[SHELL_CMD_MAX];
static int cmd_len = 0;
static int cmd_pos = 0;
static int cmd_overflow = 0;

static char cmd_history[SHELL_HISTORY_MAX][SHELL_CMD_MAX];
static int cmd_history_count = 0;
static int cmd_history_pos = -1; /* -1: editing current draft */
static char cmd_draft[SHELL_CMD_MAX];

static int cmd_origin_x = 0;
static int cmd_origin_y = 0;
static int cmd_drawn = 0;

/* Serial COM1 output */
static inline u8 ser_inb(u16 port) {
    u8 val;
    __asm__ volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void ser_outb(u16 port, u8 val) {
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline void serial_out(u8 val) {
    u16 port = 0x3F8;
    while (!(ser_inb(port + 5) & 0x20)) { }
    ser_outb(port, val);
}

static void serial_print(const char* s) {
    while (*s) serial_out(*s++);
}

/* Print to both VGA (с цветом) и serial */
static void out(const char* s, unsigned short fg) {
    print_string(s, fg, COLOR_DEFAULT);
    serial_print(s);
}

/* Print to both VGA (default color) and serial */
static void dbg_print(const char* s) {
    vga_print(s);
    serial_print(s);
}

/* Print a 16-bit value as hex to both VGA and serial (e.g. 0x0604) */
static void dbg_print_hex16(unsigned short v) {
    static const char hexdig[] = "0123456789ABCDEF";
    char buf[5];
    buf[0] = hexdig[(v >> 12) & 0xF];
    buf[1] = hexdig[(v >> 8) & 0xF];
    buf[2] = hexdig[(v >> 4) & 0xF];
    buf[3] = hexdig[v & 0xF];
    buf[4] = '\0';
    print_string(buf, VGA_YELLOW, COLOR_DEFAULT);
    serial_print(buf);
}

static void fs_output(const char *s, unsigned short fg) {
    print_string(s, fg, COLOR_DEFAULT);
    serial_print(s);
}

static void shell_prompt(void) {
    char locator[FS_PATH_CAP];
    char prompt[FS_PATH_CAP + 16];
    const char *src;
    const char *suffix = "] deltaos> ";
    unsigned n = 0, len = 0, i;
    fs_format_cur_locator(locator, sizeof(locator));
    while (locator[len]) ++len;
    prompt[n++] = '[';
    if (len > 52) {
        prompt[n++] = '.';
        prompt[n++] = '.';
        prompt[n++] = '.';
        src = locator + (len - 49);
    } else {
        src = locator;
    }
    while (*src && n + 16 < sizeof(prompt)) prompt[n++] = *src++;
    for (i = 0; suffix[i] && n + 1 < sizeof(prompt); ++i)
        prompt[n++] = suffix[i];
    prompt[n] = '\0';
    print_string(prompt, VGA_LIGHTGREEN, COLOR_DEFAULT);
    serial_print(prompt);
    vga_get_cursor(&cmd_origin_x, &cmd_origin_y);
    cmd_drawn = 0;
}

static unsigned shell_strlen(const char *s) {
    unsigned n = 0;
    while (s && s[n]) ++n;
    return n;
}

static void shell_strncpy(char *dst, const char *src, unsigned cap) {
    unsigned i = 0;
    if (!dst || cap == 0) return;
    while (src && src[i] && i + 1 < cap) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

/* Redraw the prompt input from its recorded origin and put the VGA cursor
 * at cmd_pos. Also clears characters left over from a longer line. */
static void shell_line_draw(void) {
    int cols = (int)vga_screen_cols();
    int rows = (int)vga_screen_rows();
    int i, x, y;

    if (cols <= 0) cols = 80;
    if (rows <= 0) rows = 25;

    vga_update_cursor(cmd_origin_x, cmd_origin_y);
    for (i = 0; i < cmd_len; i++)
        print_char(cmd_line[i], COLOR_DEFAULT, COLOR_DEFAULT);
    for (i = cmd_len; i < cmd_drawn; i++)
        print_char(' ', COLOR_DEFAULT, COLOR_DEFAULT);
    cmd_drawn = cmd_len;

    x = cmd_origin_x + cmd_pos;
    y = cmd_origin_y + x / cols;
    x %= cols;
    if (y >= rows) y = rows - 1;
    vga_update_cursor(x, y);
}

static void shell_history_add(const char *line) {
    int i;
    if (!line || !line[0]) return;
    if (cmd_history_count < SHELL_HISTORY_MAX) {
        shell_strncpy(cmd_history[cmd_history_count], line, SHELL_CMD_MAX);
        cmd_history_count++;
    } else {
        for (i = 1; i < SHELL_HISTORY_MAX; i++)
            shell_strncpy(cmd_history[i - 1], cmd_history[i], SHELL_CMD_MAX);
        shell_strncpy(cmd_history[SHELL_HISTORY_MAX - 1], line, SHELL_CMD_MAX);
    }
}

static void shell_history_load(int index) {
    const char *src = (index < 0) ? cmd_draft : cmd_history[index];
    shell_strncpy(cmd_line, src, SHELL_CMD_MAX);
    cmd_len = (int)shell_strlen(cmd_line);
    cmd_pos = cmd_len;
    shell_line_draw();
}

static void shell_history_up(void) {
    if (cmd_history_count == 0) return;
    if (cmd_history_pos < 0) {
        shell_strncpy(cmd_draft, cmd_line, SHELL_CMD_MAX);
        cmd_history_pos = cmd_history_count - 1;
    } else if (cmd_history_pos > 0) {
        cmd_history_pos--;
    } else {
        return;
    }
    shell_history_load(cmd_history_pos);
}

static void shell_history_down(void) {
    if (cmd_history_pos < 0) return;
    if (cmd_history_pos + 1 < cmd_history_count) {
        cmd_history_pos++;
        shell_history_load(cmd_history_pos);
    } else {
        cmd_history_pos = -1;
        shell_history_load(-1);
    }
}

static void shell_cursor_left(void) {
    if (cmd_pos > 0) { cmd_pos--; shell_line_draw(); }
}

static void shell_cursor_right(void) {
    if (cmd_pos < cmd_len) { cmd_pos++; shell_line_draw(); }
}

static void shell_backspace(void) {
    int i;
    if (cmd_pos <= 0) return;
    for (i = cmd_pos - 1; i < cmd_len; i++)
        cmd_line[i] = cmd_line[i + 1];
    cmd_len--;
    cmd_pos--;
    cmd_line[cmd_len] = '\0';
    shell_line_draw();
}

static void shell_delete_char(void) {
    int i;
    if (cmd_pos >= cmd_len) return;
    for (i = cmd_pos; i < cmd_len; i++)
        cmd_line[i] = cmd_line[i + 1];
    cmd_len--;
    cmd_line[cmd_len] = '\0';
    shell_line_draw();
}

static void shell_insert_char(char c) {
    int i;
    if (cmd_len >= SHELL_CMD_MAX - 1) {
        cmd_overflow = 1;
        return;
    }
    for (i = cmd_len; i >= cmd_pos; i--)
        cmd_line[i + 1] = cmd_line[i];
    cmd_line[cmd_pos] = c;
    cmd_len++;
    cmd_pos++;
    shell_line_draw();
    serial_out(c);
}

static void shell_clear(void) {
    vga_clear_screen();
}

static void shell_help(void) {
    out("Available commands:\n", VGA_LIGHTCYAN);
    dbg_print("  ls [path], mkdir path, touch path, cat file\n  rm file, rm -rf path\n");
    dbg_print("  cd [path]    - Change directory (cd - returns to previous)\n");
    dbg_print("  drives/lsblk - List disks (sda, sdb...) and partitions (sda1...)\n");
    dbg_print("  mkfs [-t fat32|exfat|deltafs] vol - Format volume, e.g. mkfs -t exfat sdb1:\n");
    dbg_print("  pwd          - Show current directory\n");
    dbg_print("  date [+FORMAT] - Show formatted RTC date and time\n");
    dbg_print("    e.g. date '+%d %B %Y %T'\n");
    dbg_print("  dmesg        - Show the early kernel log (printk ring)\n");
    dbg_print("  vmem         - Show virtual memory / paging status (1.2.2)\n");
    dbg_print("  heap         - Show kernel slab allocator statistics (1.2.3)\n");
    dbg_print("  exc          - Show CPU exception statistics (1.3.2)\n");
    dbg_print("  sched        - Show MLFQ tasks, priorities, queues and timer preemptions\n");
    dbg_print("  schedtest    - Run two kernel workers and check timer preemption\n");
    dbg_print("  mlfqtest     - Run high/low workers and check MLFQ demotion/aging\n");
    dbg_print("  smp          - Show CPU topology, per-CPU queues and affinity status\n");
    dbg_print("  smptest      - Check CPU affinity and load balancing (needs 2+ CPUs)\n");
    dbg_print("  proc         - Show process table (pid/ppid/pgid/state/exit)\n");
    dbg_print("  proctest     - Check fork/exec/wait/exit and process groups\n");
    dbg_print("  kthreadtest  - Check kernel threads, TLS, mutex and semaphore\n");
    dbg_print("  usb          - Show UHCI controller and USB keyboard status\n");
    dbg_print("  fault KIND   - Deliberately raise an exception (debug): div0|gp|pf\n");

    print_string("  power off    ", VGA_YELLOW, COLOR_DEFAULT);
    vga_print("- Shut down the system\n");

    print_string("  power reboot ", VGA_YELLOW, COLOR_DEFAULT);
    vga_print("- Reboot the system\n");

    print_string("  power sleep  ", VGA_YELLOW, COLOR_DEFAULT);
    vga_print("- Show sleep support status\n");

    print_string("  acpi info    ", VGA_YELLOW, COLOR_DEFAULT);
    vga_print("- Show ACPI details (PM1a_CNT, XSDT)\n");

    print_string("  clear        ", VGA_YELLOW, COLOR_DEFAULT);
    vga_print("- Clear the screen\n");

    print_string("  help         ", VGA_YELLOW, COLOR_DEFAULT);
    vga_print("- Show this help\n");
}

static int str_eq(const char* a, const char* b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == *b;
}

static void shell_date(const char *arg) {
    rtc_datetime_t date;
    char format[128];
    char text[1024];
    const char *spec = "%F %T";
    char quote = 0;
    unsigned n = 0;

    while (*arg == ' ' || *arg == '\t') ++arg;
    if (*arg) {
        if (*arg == '\'' || *arg == '"') quote = *arg++;
        if (*arg++ != '+') { dbg_print("date: expected +FORMAT\n"); return; }
        if (!quote && (*arg == '\'' || *arg == '"')) quote = *arg++;
        while (*arg && (!quote || *arg != quote)) {
            if (n >= sizeof(format) - 1) { dbg_print("date: format too long\n"); return; }
            format[n++] = *arg++;
        }
        if (quote) {
            if (*arg++ != quote) { dbg_print("date: unterminated quote\n"); return; }
            while (*arg == ' ' || *arg == '\t') ++arg;
            if (*arg) { dbg_print("date: unexpected argument\n"); return; }
        }
        format[n] = '\0';
        spec = format;
    }
    if (!rtc_read_datetime(&date)) {
        out("date: RTC unavailable or invalid\n", VGA_LIGHTRED);
        return;
    }
    if (rtc_format_datetime(text, sizeof(text), spec, &date) < 0) {
        out("date: formatted output too long or invalid\n", VGA_LIGHTRED);
        return;
    }
    dbg_print(text);
    dbg_print("\n");
}

/* Emit для klog_dump(): символ — на экран и в serial, как весь shell-вывод.
 * Последний символ запоминаем, чтобы после дампа закрыть строку, если
 * журнал не закончился переводом строки. */
static char dmesg_last_char = '\0';
static void shell_dmesg_emit(char c) {
    dmesg_last_char = c;
    vga_put_char(c);
    serial_out((u8)c);
}

static void shell_dmesg(void) {
    if (klog_len() == 0) {
        dbg_print("dmesg: kernel log is empty\n");
        return;
    }
    dbg_print("--- kernel log ---\n");
    dmesg_last_char = '\0';
    klog_dump(shell_dmesg_emit);
    if (dmesg_last_char != '\n')
        shell_dmesg_emit('\n');
}

/* Статус виртуальной памяти (TODO 1.2.2): включён ли paging и сколько
 * страниц замаплено в ядре. Форматируем через ksnprintf, печатаем как
 * весь shell-вывод — на экран и в serial. */
static void shell_vmem(void) {
    char buf[160];
    vm_space_t *sp = vmem_current_space();

    if (sp && vmem_paging_enabled()) {
        ksnprintf(buf, sizeof(buf),
                  "vmem: paging on (4 KiB pages), pd=0x%x, mapped=%u pages\n",
                  vmem_kernel_pd_phys(), vm_mapped_pages(sp));
    } else if (sp) {
        ksnprintf(buf, sizeof(buf),
                  "vmem: page tables built (pd=0x%x) but paging off\n",
                  vmem_kernel_pd_phys());
    } else {
        ksnprintf(buf, sizeof(buf), "vmem: unavailable (paging off)\n");
    }
    dbg_print(buf);
}

/* Статистика кучи ядра (TODO 1.2.3): slab-кэши и крупные аллокации. */
static void shell_heap(void) {
    char buf[160];
    heap_stats_t st;
    uint32_t i, n;

    if (!heap_ready()) {
        dbg_print("heap: unavailable (not initialised)\n");
        return;
    }

    heap_get_stats(&st);
    ksnprintf(buf, sizeof(buf),
              "heap: %u/%u bytes, %u/%u objects, %u slabs, "
              "%u large (%u bytes)\n",
              st.bytes_used, st.bytes_total, st.objects_used,
              st.objects_total, st.slabs, st.large_count, st.large_bytes);
    dbg_print(buf);

    n = heap_cache_count();
    for (i = 0; i < n; i++) {
        kmem_cache_t *c = heap_cache_at(i);
        if (!c || c->total_objects == 0)
            continue;
        ksnprintf(buf, sizeof(buf), "  %-6s %4u B: %u/%u objects, %u slabs\n",
                  c->name, c->obj_size, c->used_objects,
                  c->total_objects, c->slab_count);
        dbg_print(buf);
    }
}

/* Статистика исключений и состояние защиты стека (TODO 1.3.2). */
static void shell_exc(void) {
    char buf[192];
    exc_stats_t st;
    uint32_t low = exc_stack_low();
    uint32_t high = exc_stack_high();
    uint32_t esp = exc_current_esp();

    exc_get_stats(&st);
    ksnprintf(buf, sizeof(buf),
              "exc: total=%u fatal=%u cow-resolved=%u stack-faults=%u\n",
              st.total, st.fatal, st.cow_resolved, st.stack_faults);
    dbg_print(buf);
    ksnprintf(buf, sizeof(buf),
              "exc: last vector=%u (%s) err=0x%x eip=0x%x cr2=0x%x\n",
              st.last_vector, exception_name(st.last_vector),
              st.last_err, st.last_eip, st.last_cr2);
    dbg_print(buf);
    if (low && high > low) {
        uint32_t used = (esp < high && esp >= low) ? (high - esp) : 0;

        ksnprintf(buf, sizeof(buf),
                  "exc: stack 0x%x-0x%x (%u KiB) esp=0x%x used=%u B "
                  "canary=%s guard=0x%x(%s)\n",
                  low, high, (high - low) >> 10, esp, used,
                  exc_stack_canary_intact() ? "intact" : "SMASHED",
                  exc_stack_guard_address(),
                  exc_guard_page_active() ? "on" : "off");
    } else {
        ksnprintf(buf, sizeof(buf),
                  "exc: stack bounds not configured (esp=0x%x)\n", esp);
    }
    dbg_print(buf);
}

/* Намеренная генерация исключения для отладки и QEMU-теста 1.3.2.
 * Каждое срабатывание фатально (ядро останавливается после дампа),
 * поэтому QEMU-тест гоняет их в отдельных загрузках. */
static void shell_fault_div0(void) {
    volatile uint32_t one = 1;
    volatile uint32_t zero = 0;
    volatile uint32_t result = 0;

    __asm__ volatile("xorl %%edx, %%edx\n\t"
                     "movl %1, %%eax\n\t"
                     "divl %2\n\t"
                     "movl %%eax, %0"
                     : "=m"(result)
                     : "r"(one), "r"(zero)
                     : "eax", "edx", "cc");
    (void)result;
}

static void shell_fault_gp(void) {
    /* Селектор за пределами GDT (индекс 0x1FFF, TI=1): mov в DS — #GP. */
    uint16_t bad_selector = 0xFFFFu;

    __asm__ volatile("movw %0, %%ds" : : "r"(bad_selector) : "memory");
}

static void shell_fault_pf(void) {
    volatile uint8_t *guard;
    volatile uint8_t value;

    if (!exc_guard_page_active() || exc_stack_guard_address() == 0) {
        dbg_print("fault pf: stack guard page is not active "
                  "(paging off?)\n");
        return;
    }
    guard = (volatile uint8_t *)(uintptr_t)exc_stack_guard_address();
    value = *guard; /* #PF: обработчик классифицирует как stack-overflow */
    (void)value;
}

static void shell_fault(const char *arg) {
    while (*arg == ' ' || *arg == '\t') ++arg;
    if (str_eq(arg, "div0")) {
        shell_fault_div0();
    } else if (str_eq(arg, "gp")) {
        shell_fault_gp();
    } else if (str_eq(arg, "pf")) {
        shell_fault_pf();
    } else {
        dbg_print("fault: usage: fault div0|gp|pf (raises a fatal exception)\n");
    }
}

static void copy_string(char *dest, const char *src) {
    while ((*dest++ = *src++) != '\0') { }
}

/* Current directory for display: always uses the canonical volume name,
 * e.g. "sda:/NEWDIR" or "sdb1:/TEST". */
static void print_cur_dir(void) {
    char locator[FS_PATH_CAP];
    fs_format_cur_locator(locator, sizeof(locator));
    dbg_print(locator);
}

static void shell_cd(const char *arg) {
    static char previous[FS_PATH_CAP]; /* canonical "sda:/bare" or "sda1:/bare" */
    char old_locator[FS_PATH_CAP];
    char path[FS_PATH_CAP];
    unsigned old_drive;
    int length = 0;
    int print_dir = 0;

    while (*arg == ' ' || *arg == '\t') ++arg;
    while (*arg && length < (int)sizeof(path) - 1) path[length++] = *arg++;
    while (length && (path[length - 1] == ' ' || path[length - 1] == '\t')) --length;
    path[length] = '\0';
    if (str_eq(path, "-")) {
        if (!previous[0]) { dbg_print("cd: OLDPWD not set\n"); return; }
        copy_string(path, previous);
        print_dir = 1;
    } else if (!path[0] || str_eq(path, "~")) {
        copy_string(path, "/");
    } else if (path[0] == '~' && path[1] == '/') {
        int i = 0;
        do { path[i] = path[i + 1]; } while (path[i++]);
    }
    fs_format_cur_locator(old_locator, sizeof(old_locator));
    old_drive = fs_get_cur_drive();
    (void)old_drive;
    if (fs_change_dir(path)) {
        copy_string(previous, old_locator);
        if (print_dir) { print_cur_dir(); dbg_print("\n"); }
    }
}

/* Parse a device argument for ELF programs: canonical disk name such as
 * "sda", "/dev/sdb" (optionally with a trailing ':'). Returns 1 (drive_out
 * set), 0 (not a device token / empty) or -1 (malformed/unknown device).
 * Partition names are rejected because the ELF argument is a whole disk. */
static int parse_drive_arg(const char *arg, unsigned *drive_out)
{
    char spec[32];
    unsigned n = 0, drive = 0, part = 0;
    while (*arg == ' ' || *arg == '\t') ++arg;
    if (!*arg) return 0;
    while (*arg && *arg != ' ' && *arg != '\t') {
        if (n + 1 >= sizeof(spec)) return 0;
        spec[n++] = *arg++;
    }
    spec[n] = '\0';
    while (*arg == ' ' || *arg == '\t') ++arg;
    if (*arg) return 0; /* more than one token: not a device argument */
    if (spec[n - 1] == ':') spec[n - 1] = '\0';
    if (!spec[0]) return 0;
    if (block_resolve_name(spec, &drive, &part)) {
        if (part != 0) return -1;
        *drive_out = drive;
        return 1;
    }
    if (spec[0] == '/' && spec[1] == 'd' && spec[2] == 'e' &&
        spec[3] == 'v' && spec[4] == '/')
        return -1;
    return 0;
}



/* Try one candidate path for an ELF fallback in /programs. Checks that
 * the file exists first so failed candidates do not print scary
 * "elf: cannot open or read file" diagnostics. */
static int shell_try_elf_path(const char *prefix, const char *base,
                              unsigned drive)
{
    char alt[128];
    uint32_t fsize = 0;
    int is_dir = 0;
    unsigned m = 0;
    while (*prefix && m + 1 < sizeof(alt)) alt[m++] = *prefix++;
    while (*base && m + 1 < sizeof(alt)) alt[m++] = *base++;
    alt[m] = '\0';
    if (!fs_stat_path(alt, &fsize, &is_dir) || is_dir)
        return 0;
    return elf_load_and_run(alt, drive) == 0;
}

/* "<path>.elf [device] [args...]" / "./<name>.elf [device] [args...]":
 * run an ELF program given by path (relative to cwd, like cat), falling
 * back to /programs/<basename> on the current volume. The rest of the
 * command line (after the optional device argument) is stored as the
 * program's argument string (SYS_GET_ARGS); a canonical disk name such as
 * "sda" or "/dev/sdb" selects the drive passed in EBX instead. */
static void run_elf_command(const char *cmd)
{
    char path[96];
    unsigned drive = fs_get_cur_drive();
    unsigned n = 0;
    const char *p = cmd;
    const char *base;
    int parsed;

    while (*p && *p != ' ' && *p != '\t') {
        if (n + 1 < sizeof(path)) path[n++] = *p;
        ++p;
    }
    path[n] = '\0';
    {
        /* Try to interpret the first argument as a device. If it is one,
         * consume it as the drive and keep the tail as program args;
         * otherwise keep the whole tail as args (e.g. a filename). */
        const char *first;
        unsigned first_end = 0;
        while (*p == ' ' || *p == '\t') ++p;
        first = p;
        while (first[first_end] && first[first_end] != ' ' &&
               first[first_end] != '\t') ++first_end;
        {
            char dev[48];
            unsigned dn = 0;
            while (dn < first_end && dn + 1 < sizeof(dev)) {
                dev[dn] = first[dn];
                ++dn;
            }
            dev[dn] = '\0';
            parsed = parse_drive_arg(dev, &drive);
        }
        if (parsed > 0) {
            p = first + first_end;           /* device consumed */
        } else if (parsed < 0) {
            out("exec: no such device\n", VGA_LIGHTRED);
            return;
        } else {
            /* Not a device argument: treat the whole tail as args and
             * keep the current drive (a failure to parse a device should
             * not abort; the program may accept arbitrary text). */
            drive = fs_get_cur_drive();
        }
    }
    {
        static char args[128];
        unsigned an = 0;
        while (*p == ' ' || *p == '\t') ++p;
        while (*p && an + 1 < sizeof(args)) {
            args[an++] = *p++;
        }
        args[an] = '\0';
        elf_set_prog_args(args);
    }
    /* Only try the literal path if it exists: a bare "./name.elf" typed
     * from the volume root is expected to fall back to /programs without
     * printing a confusing "cannot open or read" error first. */
    {
        uint32_t fsize = 0;
        int is_dir = 0;
        if (fs_stat_path(path, &fsize, &is_dir) && !is_dir)
            if (elf_load_and_run(path, drive) == 0) return;
    }
    /* Fall back to <volume>:/programs/<basename>. Prefer the boot volume
     * (sr0 ISO when booted from CD, sda for an HDD boot), then inspect all
     * present volumes, then the current volume root. This lets programs be
     * launched while the shell cwd is on another disk (e.g. sda1 DeltaFS).
     * Candidate existence is probed silently before running. */
    base = path;
    for (p = path; *p; ++p)
        if (*p == '/') base = p + 1;
    {
        char prefix[24];
        char dev[16];
        unsigned boot = block_boot_slot();
        unsigned d;
        block_name(boot, dev, sizeof(dev));
        if (dev[0]) {
            ksnprintf(prefix, sizeof(prefix), "%s:/programs/", dev);
            if (shell_try_elf_path(prefix, base, drive)) return;
        }
        for (d = 0; d < BLOCK_DRIVE_COUNT; ++d) {
            if (d == boot || !block_present(d)) continue;
            block_name(d, dev, sizeof(dev));
            if (!dev[0]) continue;
            ksnprintf(prefix, sizeof(prefix), "%s:/programs/", dev);
            if (shell_try_elf_path(prefix, base, drive)) return;
        }
        if (shell_try_elf_path("/programs/", base, drive)) return;
    }
    out("exec: cannot run ", VGA_LIGHTRED);
    out(path, VGA_LIGHTRED);
    out("\n", VGA_LIGHTRED);
}

/* --- Scheduler self-test and MLFQ check (TODO 1.4.1/1.4.2) ---------- */

static volatile uint32_t sched_test_a;
static volatile uint32_t sched_test_b;
static volatile int sched_test_done_a;
static volatile int sched_test_done_b;
static volatile uint32_t mlfq_test_high;
static volatile uint32_t mlfq_test_low;
static volatile int mlfq_test_done_high;
static volatile int mlfq_test_done_low;
static volatile int mlfq_test_first;
static volatile int mlfq_test_started;

static void sched_test_worker_a(void *arg)
{
    (void)arg;
    for (uint32_t i = 0; i < 4000000u; i++)
        sched_test_a++;
    sched_test_done_a = 1;
}

static void sched_test_worker_b(void *arg)
{
    (void)arg;
    for (uint32_t i = 0; i < 4000000u; i++)
        sched_test_b++;
    sched_test_done_b = 1;
}

static void shell_sched(void)
{
    char buf[256];

    ksnprintf(buf, sizeof(buf),
              "SCHED: current=%d tasks=%d switches=%u preempts=%u ticks=%u "
              "ready=%d top=%d prom=%u dem=%u aging=%u cpus=%d\n",
              sched_current_id(), sched_task_count(),
              sched_switch_count(), sched_preempt_count(), sched_ticks(),
              sched_ready_count(), sched_highest_ready_priority(),
              sched_promotion_count(), sched_demotion_count(),
              sched_aging_count(), sched_cpu_count());
    out(buf, VGA_LIGHTCYAN);
    for (int slot = 0; slot < SCHED_MAX_TASKS; slot++) {
        const sched_task_t *t = sched_task_at(slot);
        if (!t || t->state == SCHED_STATE_FREE)
            continue;
        ksnprintf(buf, sizeof(buf),
                  "  slot=%d id=%d name=%s state=%s esp=0x%x q=%u sw=%u "
                  "ticks=%u prio=%d base=%d wait=%u prom=%u dem=%u "
                  "cpu=%d aff=0x%x\n",
                  slot, t->id, t->name ? t->name : "-",
                  sched_state_name(t->state), (unsigned)t->esp,
                  t->quantum_left, t->switches, t->ticks,
                  t->priority, t->base_priority, t->wait_ticks,
                  t->promotions, t->demotions, t->cpu, t->affinity_mask);
        out(buf, VGA_LIGHTGRAY);
    }
}

static void shell_smp(void)
{
    char buf[256];

    ksnprintf(buf, sizeof(buf),
              "SMP: cpus=%d present=%d online=%d hw=%d madt=%d apic=0x%x\n",
              smp_cpu_count(), smp_present_count(), smp_online_count(),
              smp_hw_count(), smp_madt_found(), smp_apic_base());
    out(buf, VGA_LIGHTCYAN);
    for (int i = 0; i < smp_cpu_count(); i++) {
        const smp_cpu_t *c = smp_cpu_at(i);
        if (!c)
            continue;
        ksnprintf(buf, sizeof(buf),
                  "  cpu=%d apic=%u present=%d enabled=%d online=%d hw=%d "
                  "source=%s cur=%d ready=%d load=%d\n",
                  c->cpu_id, c->apic_id, c->present, c->enabled, c->online,
                  c->hw_started, c->source ? c->source : "-",
                  sched_cpu_current_id(i), sched_cpu_ready_count(i),
                  sched_cpu_load(i));
        out(buf, VGA_LIGHTGRAY);
    }
}

static void shell_schedtest(void)
{
    uint32_t before = sched_preempt_count();
    int ida, idb, ok;
    char buf[192];

    sched_test_a = sched_test_b = 0;
    sched_test_done_a = sched_test_done_b = 0;
    ida = sched_create_task("worker-a", sched_test_worker_a, 0);
    idb = sched_create_task("worker-b", sched_test_worker_b, 0);
    if (ida < 0 || idb < 0) {
        out("SCHED TEST: FAIL create\n", VGA_LIGHTRED);
        return;
    }
    while (!sched_test_done_a || !sched_test_done_b)
        sched_yield();

    ok = sched_test_a > 0 && sched_test_b > 0 &&
         sched_preempt_count() > before;
    ksnprintf(buf, sizeof(buf),
              "SCHED TEST: %s a=%u b=%u switches=%u preempts=%u\n",
              ok ? "PASS" : "FAIL",
              (unsigned)sched_test_a, (unsigned)sched_test_b,
              sched_switch_count(), sched_preempt_count());
    out(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
}

static void mlfq_test_worker_high(void *arg)
{
    (void)arg;
    if (mlfq_test_first == 0)
        mlfq_test_first = 1;
    while (!mlfq_test_started)
        sched_yield();
    for (uint32_t i = 0; i < 2000000u; i++)
        mlfq_test_high++;
    mlfq_test_done_high = 1;
}

static void mlfq_test_worker_low(void *arg)
{
    (void)arg;
    if (mlfq_test_first == 0)
        mlfq_test_first = 2;
    while (!mlfq_test_started)
        sched_yield();
    for (uint32_t i = 0; i < 2000000u; i++)
        mlfq_test_low++;
    mlfq_test_done_low = 1;
}

static void shell_mlfqtest(void)
{
    uint32_t dem_before = sched_demotion_count();
    uint32_t prom_before = sched_promotion_count();
    uint32_t age_before = sched_aging_count();
    int idh, idl, ok;
    char buf[256];

    mlfq_test_high = mlfq_test_low = 0;
    mlfq_test_done_high = mlfq_test_done_low = 0;
    mlfq_test_first = 0;
    mlfq_test_started = 0;

    idh = sched_create_task_prio("mlfq-high", mlfq_test_worker_high, 0,
                                 SCHED_PRIO_DEFAULT - 50);
    idl = sched_create_task_prio("mlfq-low", mlfq_test_worker_low, 0,
                                 SCHED_PRIO_MAX);
    if (idh < 0 || idl < 0) {
        out("MLFQ TEST: FAIL create\n", VGA_LIGHTRED);
        return;
    }
    mlfq_test_started = 1;
    while (!mlfq_test_done_high || !mlfq_test_done_low)
        sched_yield();

    ok = mlfq_test_first == 1 &&
         mlfq_test_high > 0 && mlfq_test_low > 0 &&
         sched_demotion_count() > dem_before &&
         sched_promotion_count() > prom_before &&
         sched_aging_count() > age_before;
    ksnprintf(buf, sizeof(buf),
              "MLFQ TEST: %s first=%d hi=%u lo=%u dem=%u prom=%u aging=%u\n",
              ok ? "PASS" : "FAIL", mlfq_test_first,
              (unsigned)mlfq_test_high, (unsigned)mlfq_test_low,
              (unsigned)sched_demotion_count(),
              (unsigned)sched_promotion_count(),
              (unsigned)sched_aging_count());
    out(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
}

/* --- SMP affinity/load-balancing self-test (TODO 1.4.3) ------------ */

static volatile uint32_t smp_test_counts[3];
static volatile int smp_test_done[3];

static void smp_test_worker(void *arg)
{
    uint32_t idx = (uint32_t)(uintptr_t)arg;
    if (idx >= 3)
        return;
    for (uint32_t i = 0; i < 200000u; i++)
        smp_test_counts[idx]++;
    smp_test_done[idx] = 1;
}

static void shell_smptest(void)
{
    int cpus = sched_cpu_count();
    int ids[3];
    uint32_t moved_before = sched_balance_count();
    uint32_t moved_delta;
    int ok = 1;
    char buf[256];

    if (cpus < 2) {
        ksnprintf(buf, sizeof(buf), "SMP TEST: SKIP cpus=%d\n", cpus);
        out(buf, VGA_YELLOW);
        return;
    }
    for (int i = 0; i < 3; i++) {
        smp_test_counts[i] = 0;
        smp_test_done[i] = 0;
        ids[i] = sched_create_task("smp-worker", smp_test_worker,
                                   (void *)(uintptr_t)i);
        if (ids[i] < 0)
            ok = 0;
    }
    if (!ok) {
        out("SMP TEST: FAIL create\n", VGA_LIGHTRED);
        return;
    }

    for (int i = 0; i < 3; i++) {
        if (sched_set_affinity(ids[i], 0x2u) != 0)
            ok = 0;
    }
    if (sched_cpu_ready_count(1) != 3 || sched_cpu_ready_count(0) != 0)
        ok = 0;
    for (int i = 0; i < 3; i++) {
        if (sched_set_affinity(ids[i], 0x3u) != 0)
            ok = 0;
    }
    (void)sched_balance();
    moved_delta = sched_balance_count() - moved_before;
    if (moved_delta == 0 || sched_cpu_ready_count(0) < 1 ||
        sched_cpu_ready_count(1) < 1)
        ok = 0;

    for (int i = 0; i < 3; i++) {
        if (sched_set_affinity(ids[i], 0x1u) != 0)
            ok = 0;
    }
    if (sched_cpu_ready_count(1) != 0 || sched_cpu_ready_count(0) != 3)
        ok = 0;

    while (!smp_test_done[0] || !smp_test_done[1] || !smp_test_done[2])
        sched_yield();
    if (smp_test_counts[0] == 0 || smp_test_counts[1] == 0 ||
        smp_test_counts[2] == 0)
        ok = 0;

    ksnprintf(buf, sizeof(buf),
              "SMP TEST: %s cpus=%d moved=%u ready0=%d ready1=%d\n",
              ok ? "PASS" : "FAIL", cpus, moved_delta,
              sched_cpu_ready_count(0), sched_cpu_ready_count(1));
    out(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
}

/* --- Process management diagnostics/self-test (TODO 1.5.1) --------- */

static void shell_proc(void)
{
    char buf[256];

    ksnprintf(buf, sizeof(buf),
              "PROC: count=%d current=%d last_exit=%d\n",
              proc_count(), proc_current_pid(), proc_last_exit_status());
    out(buf, VGA_LIGHTCYAN);
    for (int slot = 0; slot < PROC_MAX; slot++) {
        const process_t *p = proc_at(slot);
        if (!p || p->state == PROC_STATE_FREE)
            continue;
        ksnprintf(buf, sizeof(buf),
                  "  slot=%d pid=%d ppid=%d pgid=%d state=%s task=%d "
                  "prio=%d exit=%d name=%s\n",
                  slot, p->pid, p->ppid, p->pgid,
                  proc_state_name(p->state), p->task_id, p->priority,
                  p->exit_code, p->name);
        out(buf, VGA_LIGHTGRAY);
    }
}

static volatile uint32_t proc_test_ran_a;
static volatile uint32_t proc_test_ran_b;

static int proc_test_worker_a(void *arg)
{
    (void)arg;
    proc_test_ran_a++;
    return 11;
}

static int proc_test_worker_b(void *arg)
{
    (void)arg;
    proc_test_ran_b++;
    return 22;
}

static void shell_proctest(void)
{
    int p1 = -1, p2 = -1, status = 0;
    int reaped = 0, seen_a = 0, seen_b = 0, started = 0;
    int ok = 1;
    int guard = 0;
    char buf[256];

    proc_test_ran_a = proc_test_ran_b = 0;
    if (proc_current_pid() != 1)
        ok = 0;
    p1 = proc_fork(proc_current_pid());
    p2 = proc_fork(proc_current_pid());
    if (p1 <= 1 || p2 <= 1 || p1 == p2)
        ok = 0;
    if (ok) {
        if (proc_getppid(p1) != 1 || proc_getppid(p2) != 1)
            ok = 0;
        if (proc_exec(p1, "proc-a", proc_test_worker_a, 0) != 0)
            ok = 0;
        if (proc_exec(p2, "proc-b", proc_test_worker_b, 0) != 0)
            ok = 0;
        if (proc_setpgid(1, p1, p1) != 0)
            ok = 0;
        if (proc_setpgid(1, p2, p1) != 0)
            ok = 0;
        if (proc_getpgid(p1) != p1 || proc_getpgid(p2) != p1 ||
            proc_group_count(p1) != 2)
            ok = 0;
        if (proc_start(p1, SCHED_PRIO_DEFAULT) >= 0)
            started++;
        else
            ok = 0;
        if (proc_start(p2, SCHED_PRIO_DEFAULT) >= 0)
            started++;
        else
            ok = 0;
    }

    while (reaped < started && guard < 2000000) {
        int r = proc_wait(1, -p1, &status);
        if (r > 0) {
            reaped++;
            if (status == 11)
                seen_a = 1;
            else if (status == 22)
                seen_b = 1;
            else
                ok = 0;
        } else if (r == 0) {
            sched_yield();
            guard++;
        } else {
            break;
        }
    }
    if (started != 2 || reaped != 2 || !seen_a || !seen_b)
        ok = 0;
    if (proc_test_ran_a != 1 || proc_test_ran_b != 1)
        ok = 0;
    if (proc_group_count(p1) != 0)
        ok = 0;
    if (proc_wait(1, -p1, &status) != -1)
        ok = 0;
    if (proc_current_pid() != 1)
        ok = 0;

    ksnprintf(buf, sizeof(buf),
              "PROC TEST: %s forked=2 exec=2 waited=%d pgid=%d\n",
              ok ? "PASS" : "FAIL", reaped, p1);
    out(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
}

/* --- Kernel threads, TLS and synchronization self-test (TODO 1.5.2) -- */

static volatile uint32_t kthread_test_counter;
static thread_mutex_t kthread_test_mutex;
static thread_sem_t kthread_test_sem;

static int kthread_test_worker_a(void *arg)
{
    uint32_t tls = 0;
    (void)arg;
    if (kthread_tls_set(0, 0xA1B2C3D4u) != 0)
        return 90;
    for (int i = 0; i < 30; i++) {
        thread_mutex_lock(&kthread_test_mutex);
        kthread_test_counter++;
        thread_mutex_unlock(&kthread_test_mutex);
        if ((i % 3) == 0)
            sched_yield();
    }
    if (kthread_tls_get(0, &tls) != 0 || tls != 0xA1B2C3D4u)
        return 91;
    thread_sem_post(&kthread_test_sem);
    return 11;
}

static int kthread_test_worker_b(void *arg)
{
    uint32_t tls = 0;
    (void)arg;
    if (kthread_tls_set(0, 0x5A5A5A5Au) != 0)
        return 92;
    for (int i = 0; i < 30; i++) {
        thread_mutex_lock(&kthread_test_mutex);
        kthread_test_counter++;
        thread_mutex_unlock(&kthread_test_mutex);
        if ((i % 2) == 0)
            sched_yield();
    }
    if (kthread_tls_get(0, &tls) != 0 || tls != 0x5A5A5A5Au)
        return 93;
    thread_sem_post(&kthread_test_sem);
    return 22;
}

static void shell_kthreadtest(void)
{
    char buf[256];
    int ok = 1;
    int a = -1, b = -1;
    int sa = 0, sb = 0;

    kthread_test_counter = 0;
    thread_mutex_init(&kthread_test_mutex);
    thread_sem_init(&kthread_test_sem, 0);

    a = kthread_create("kwa", kthread_test_worker_a, 0, SCHED_PRIO_DEFAULT);
    b = kthread_create("kwb", kthread_test_worker_b, 0, SCHED_PRIO_DEFAULT);
    if (a <= 0 || b <= 0)
        ok = 0;
    if (ok) {
        if (kthread_join(a, &sa) != 0 || sa != 11)
            ok = 0;
        if (kthread_join(b, &sb) != 0 || sb != 22)
            ok = 0;
    }
    if (kthread_test_counter != 60)
        ok = 0;
    thread_sem_wait(&kthread_test_sem);
    thread_sem_wait(&kthread_test_sem);
    if (thread_sem_trywait(&kthread_test_sem) == 0)
        ok = 0;

    ksnprintf(buf, sizeof(buf),
              "KTHREAD TEST: %s threads=2 mutex=%u sem=ok\n",
              ok ? "PASS" : "FAIL", (unsigned)kthread_test_counter);
    out(buf, ok ? VGA_LIGHTGREEN : VGA_LIGHTRED);
}

/* True when the first token of cmd looks like an ELF program name:
 * "./foo", "foo.elf" or "/path/foo.elf". */
static int is_elf_command(const char *cmd)
{
    unsigned n = 0;
    while (cmd[n] && cmd[n] != ' ' && cmd[n] != '\t') ++n;
    if (n >= 2 && cmd[0] == '.' && cmd[1] == '/') return 1;
    return n >= 4 && cmd[n - 4] == '.' && cmd[n - 3] == 'e' &&
           cmd[n - 2] == 'l' && cmd[n - 1] == 'f';
}

static void shell_execute(const char* cmd) {
    if (cmd[0] == '\0') {
        return;
    }

    if (str_eq(cmd, "ls")) {
        fs_command("ls", "");
    } else if (cmd[0] == 'l' && cmd[1] == 's' && cmd[2] == ' ') {
        fs_command("ls", cmd + 3);
    } else if (cmd[0] == 'm' && cmd[1] == 'k' && cmd[2] == 'd' && cmd[3] == 'i' && cmd[4] == 'r' && cmd[5] == ' ') {
        fs_command("mkdir", cmd + 6);
    } else if (cmd[0] == 't' && cmd[1] == 'o' && cmd[2] == 'u' && cmd[3] == 'c' && cmd[4] == 'h' && cmd[5] == ' ') {
        fs_command("touch", cmd + 6);
    } else if (cmd[0] == 'm' && cmd[1] == 'k' && cmd[2] == 'f' && cmd[3] == 's' &&
               (cmd[4] == ' ' || cmd[4] == '\t')) {
        fs_command("mkfs", cmd + 5);
    } else if (str_eq(cmd, "mkfs")) {
        fs_command("mkfs", "");
    } else if (cmd[0] == 'r' && cmd[1] == 'm' && cmd[2] == ' ') {
        const char *arg = cmd + 3;
        if (arg[0] == '-' && arg[1] == 'r' && arg[2] == 'f' && arg[3] == ' ')
            fs_command("rm -rf", arg + 4);
        else if (*arg == '-') vga_print("Invalid rm option\n");
        else fs_command("rm", arg);
    } else if (str_eq(cmd, "cd")) {
        shell_cd("");
    } else if (cmd[0] == 'c' && cmd[1] == 'd' && (cmd[2] == ' ' || cmd[2] == '\t')) {
        shell_cd(cmd + 3);
    } else if (cmd[0] == 'c' && cmd[1] == 'a' && cmd[2] == 't' && cmd[3] == ' ') {
        fs_command("cat", cmd + 4);
    } else if (str_eq(cmd, "cat")) {
        fs_command("cat", "");
    } else if (str_eq(cmd, "drives")) {
        fs_command("drives", "");
    } else if (str_eq(cmd, "lsblk")) {
        fs_command("lsblk", "");
    } else if (str_eq(cmd, "pwd")) {
        print_cur_dir();
        dbg_print("\n");
    } else if (str_eq(cmd, "date")) {
        shell_date("");
    } else if (cmd[0] == 'd' && cmd[1] == 'a' && cmd[2] == 't' && cmd[3] == 'e' &&
               (cmd[4] == ' ' || cmd[4] == '\t')) {
        shell_date(cmd + 5);
    } else if (str_eq(cmd, "dmesg")) {
        shell_dmesg();
    } else if (str_eq(cmd, "vmem")) {
        shell_vmem();
    } else if (str_eq(cmd, "heap")) {
        shell_heap();
    } else if (str_eq(cmd, "exc")) {
        shell_exc();
    } else if (str_eq(cmd, "sched")) {
        shell_sched();
    } else if (str_eq(cmd, "schedtest")) {
        shell_schedtest();
    } else if (str_eq(cmd, "mlfqtest")) {
        shell_mlfqtest();
    } else if (str_eq(cmd, "smp")) {
        shell_smp();
    } else if (str_eq(cmd, "smptest")) {
        shell_smptest();
    } else if (str_eq(cmd, "proc")) {
        shell_proc();
    } else if (str_eq(cmd, "proctest")) {
        shell_proctest();
    } else if (str_eq(cmd, "kthreadtest")) {
        shell_kthreadtest();
    } else if (str_eq(cmd, "usb")) {
        char buf[112];
        int present = usb_keyboard_present();
        ksnprintf(buf, sizeof(buf),
                  "USB: controllers=%u keyboard=%s reports=%u keys=%u hubs=%u\n",
                  (unsigned)usb_controller_count(), present ? "yes" : "no",
                  usb_keyboard_reports(), usb_keyboard_keystrokes(),
                  usb_hub_count());
        out(buf, present ? VGA_LIGHTGREEN : VGA_LIGHTGRAY);
    } else if (str_eq(cmd, "mouse")) {
        char buf[128];
        int mx = 0, my = 0;
        unsigned buttons = 0;
        mouse_get_state(&mx, &my, &buttons);
        ksnprintf(buf, sizeof(buf),
                  "Mouse: present=%s graphics=%s x=%d y=%d buttons=%u packets=%u\n",
                  mouse_present() ? "yes" : "no",
                  vga_mouse_supported() ? "yes" : "no",
                  mx, my, buttons, mouse_packet_count());
        out(buf, mouse_present() ? VGA_LIGHTGREEN : VGA_LIGHTGRAY);
    } else if (str_eq(cmd, "fault")) {
        shell_fault("");
    } else if (cmd[0] == 'f' && cmd[1] == 'a' && cmd[2] == 'u' && cmd[3] == 'l' &&
               cmd[4] == 't' && (cmd[5] == ' ' || cmd[5] == '\t')) {
        shell_fault(cmd + 6);
    } else if (str_eq(cmd, "power off")) {
        out("Powering off...\n", VGA_YELLOW);
        acpi_poweroff();
        hw_poweroff();
    } else if (str_eq(cmd, "power reboot")) {
        out("Rebooting...\n", VGA_YELLOW);
        acpi_reboot();
    } else if (str_eq(cmd, "power sleep")) {
        out("Sleep (S3) is not supported yet. System stays on.\n", VGA_YELLOW);
    } else if (str_eq(cmd, "acpi info")) {
        vga_print("ACPI: ");
        serial_print("ACPI: ");
        if (acpi_available()) {
            out("available", VGA_LIGHTGREEN);
            vga_print(" (PM1a_CNT at 0x");
            serial_print(" (PM1a_CNT at 0x");
            dbg_print_hex16(acpi_pm1a_cnt_port());
            vga_print(")");
            serial_print(")");
            if (acpi_xsdt_addr() != 0) {
                vga_print(", XSDT present\n");
                serial_print(", XSDT present\n");
            } else {
                vga_print(", RSDT only\n");
                serial_print(", RSDT only\n");
            }
        } else {
            out("not available\n", VGA_LIGHTRED);
        }
    } else if (str_eq(cmd, "clear")) {
        shell_clear();
    } else if (str_eq(cmd, "help")) {
        shell_help();
    } else if (is_elf_command(cmd)) {
        run_elf_command(cmd);
    } else {
        print_string("Unknown command: ", VGA_LIGHTRED, COLOR_DEFAULT);
        serial_print("Unknown command: ");
        vga_print(cmd);
        serial_print(cmd);
        vga_print("\n");
        serial_print("\n");
    }
}

/* Handle one key from the PS/2 driver (ASCII or KEY_* extended code). */
static void shell_handle_key(int key) {
    if (key == KEY_PGUP) { vga_scrollback(3); return; }
    if (key == KEY_PGDN) { vga_scrollback(-3); return; }
    vga_scrollback(0);
    if (key == '\n' || key == '\r') {
        cmd_line[cmd_len] = '\0';
        vga_put_char('\n');
        serial_print("\n");
        if (cmd_overflow) {
            dbg_print("Command too long; not executed.\n");
        } else {
            shell_history_add(cmd_line);
            shell_execute(cmd_line);
        }
        status_refresh();
        cmd_len = 0;
        cmd_pos = 0;
        cmd_overflow = 0;
        cmd_history_pos = -1;
        cmd_draft[0] = '\0';
        shell_prompt();
        return;
    }
    if (key == '\b' || key == 0x7F) { shell_backspace(); return; }
    if (key == KEY_DEL) { shell_delete_char(); return; }
    if (key == KEY_LEFT) { shell_cursor_left(); return; }
    if (key == KEY_RIGHT) { shell_cursor_right(); return; }
    if (key == KEY_UP) { shell_history_up(); return; }
    if (key == KEY_DOWN) { shell_history_down(); return; }
    if (key == KEY_HOME) { cmd_pos = 0; shell_line_draw(); return; }
    if (key == KEY_END) { cmd_pos = cmd_len; shell_line_draw(); return; }
    if (key >= 32 && key < 127)
        shell_insert_char((char)key);
}

/* Размер в человекочитаемом виде: КиБ до 1 МиБ, дальше МиБ с десятыми. */
static void shell_size(uint64_t bytes, char *buf, unsigned capacity)
{
    uint32_t mib;
    uint32_t frac;

    if (capacity == 0) return;
    if (bytes < (1024ull * 1024ull)) {
        ksnprintf(buf, capacity, "%u KiB", (uint32_t)(bytes >> 10));
        return;
    }
    mib = (uint32_t)(bytes >> 20);
    frac = (uint32_t)((bytes >> 10) & 0x3FFu) * 10u / 1024u;
    ksnprintf(buf, capacity, "%u.%u MiB", mib, frac);
}

/* Короткая сводка перед баннером: процессор, ОЗУ, занято/всего на диске. */
static void shell_print_summary(void)
{
    char cpu[64];
    char used[24];
    char total[24];
    char line[96];
    uint64_t used_bytes = 0;
    uint64_t total_bytes = 0;
    unsigned drive = 0;

    cpu_name(cpu, sizeof(cpu));
    out("CPU: ", VGA_CYAN);
    out(cpu[0] ? cpu : "unknown", VGA_LIGHTGRAY);
    out("\n", VGA_LIGHTGRAY);

    shell_size((uint64_t)physmem_total_pages() * PHYS_PAGE_SIZE,
               line, sizeof(line));
    out("RAM: ", VGA_CYAN);
    out(line, VGA_LIGHTGRAY);
    out(" installed\n", VGA_LIGHTGRAY);

    if (fs_usage(&drive, &used_bytes, &total_bytes)) {
        char dev[16];
        block_name(drive, dev, sizeof(dev));
        shell_size(used_bytes, used, sizeof(used));
        shell_size(total_bytes, total, sizeof(total));
        ksnprintf(line, sizeof(line), "Disk %s: ", dev[0] ? dev : "?");
        out(line, VGA_CYAN);
        out(used, VGA_LIGHTGRAY);
        out(" used / ", VGA_LIGHTGRAY);
        out(total, VGA_LIGHTGRAY);
        out(" total\n", VGA_LIGHTGRAY);
    } else {
        fs_volume_stat_t vs;
        unsigned boot = fs_get_cur_drive();
        if (fs_volume_stat(boot, 0, &vs) && vs.kind == FSK_ISO9660) {
            char dev[16];
            block_name(boot, dev, sizeof(dev));
            shell_size((uint64_t)vs.sectors * 512u, total, sizeof(total));
            ksnprintf(line, sizeof(line), "CD/DVD %s: ", dev[0] ? dev : "?");
            out(line, VGA_CYAN);
            out(total, VGA_LIGHTGRAY);
            out(" ISO9660", VGA_LIGHTGRAY);
            if (vs.label[0]) {
                out(" ", VGA_LIGHTGRAY);
                out(vs.label, VGA_LIGHTGRAY);
            }
            out(" (read-only)\n", VGA_LIGHTGRAY);
        } else {
            out("Disk: no FAT volume\n", VGA_LIGHTGRAY);
        }
    }
}

/* Print the startup summary and banner (called from the user-space shell
 * through SYS_SHELL_INIT) and wire the filesystem output writer. */
void shell_boot(void) {
    shell_print_summary();
    out("\n", VGA_LIGHTGRAY);
    out("DeltaOS Shell v" DELTA_OS_VERSION "\n", VGA_LIGHTCYAN);
    out("Type 'help' for available commands.\n\n", VGA_LIGHTGRAY);
    acpi_init();
    if (acpi_available()) {
        klog_print(KLOG_INFO, "[acpi] found, PM1a_CNT at 0x%x\n",
                   acpi_pm1a_cnt_port());
    } else {
        klog_print(KLOG_WARNING, "[acpi] not found\n");
    }
    fs_set_output(fs_output);
}

/* Execute one command line on behalf of the user-space shell and refresh
 * the status bar (same behaviour as the old in-kernel shell loop). */
int shell_run_command(const char *cmd) {
    if (!cmd)
        return -1;
    shell_execute(cmd);
    status_refresh();
    return 0;
}

/* Fallback in-kernel shell loop, used only when /programs/shell.elf cannot
 * be loaded (e.g. a CD-only boot whose ISO carries no programs). */
void shell_main(void) {
    shell_boot();
    shell_prompt();
    while (1) {
        int key = keyboard_poll_key();
        int wheel;
        if (key)
            shell_handle_key(key);
        mouse_poll();
        wheel = mouse_take_wheel();
        if (wheel)
            vga_scrollback(wheel);
        status_poll();
    }
}