#include "shell.h"

#include <string.h>
#include "drivers/filesystem/fs.h"
#include "drivers/filesystem/block.h"
#include "drivers/filesystem/part.h"
#include "elf.h"
#include "drivers/video/vga.h"
#include "drivers/video/font.h"
#include "drivers/system/power.h"
#include "shutdown.h"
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
#include "syscall.h"
#include "drm.h"
#include "drm_lease.h"
#include "meteorit_perf.h"
#include "driverpkg.h"
#include "ipc.h"
#include "timer.h"
#include "drv_ipc.h"

/* DeltaIPC-протокол delta-debug.elf (см. programs/common/delta_debug_proto.h). */
#define SHELL_DEBUG_IPC_CMD  0x44424743u /* 'DBGC' */
#define SHELL_DEBUG_IPC_RESP 0x44424752u /* 'DBGR' */

/* The normal interactive shell is the user-space program
 * programs/deltaos_comand_line_interpretator/deltaos_comand_line_interpretator.elf;
 * the kernel exposes its command implementations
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
    cmd_len = (int)strlen(cmd_line);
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
    dbg_print("  ls [path]       - List directory contents\n");
    dbg_print("  lsblk           - List disks, partitions and filesystems\n");
    dbg_print("  lsusb           - List USB controllers and devices\n");
    dbg_print("  pwd             - Show current directory\n");
    dbg_print("  cd [path]       - Change directory (cd - returns to previous)\n");
    dbg_print("  mkdir path      - Create directory\n");
    dbg_print("  touch path      - Create an empty file\n");
    dbg_print("  cat file        - Print file contents\n");
    dbg_print("  rm file         - Remove a file\n");
    dbg_print("  rm -rf path     - Remove a directory tree\n");
    dbg_print("  cp SRC DST      - Copy a file (also across volumes)\n");
    dbg_print("  mv SRC DST      - Move or rename a file/directory\n");
    dbg_print("  rename OLD NEW  - Rename a file/directory\n");
    dbg_print("  mkfs [-t fat32|exfat|deltafs] vol - Format a volume, e.g. sdb1:\n");
    dbg_print("  date [+FORMAT]  - Show formatted RTC date and time\n");
    dbg_print("  dmesg           - Print full boot/kernel/program log\n");
    dbg_print("  /system/bin/delta-driver.elf [list|info|load|unload|autoload|set-resolution] - manage drivers\n");
    dbg_print("  delta-debug <cmd> - input/output debug service (delta-debug help)\n");
    dbg_print("  set-resolution WxH [bpp] - change screen resolution through DRM driver\n");
    dbg_print("  drmperf         - Print Meteorit performance report to COM1\n");
    dbg_print("  power off|reboot|sleep - Power management\n");
    dbg_print("  clear           - Clear the screen\n");
    dbg_print("  help            - Show this help\n");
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
    char header[96];
    if (klog_len() == 0) {
        dbg_print("dmesg: kernel log is empty\n");
        return;
    }
    if (klog_dropped() > 0)
        ksnprintf(header, sizeof(header),
                  "--- kernel log (dropped %u bytes) ---\n",
                  (unsigned)klog_dropped());
    else
        ksnprintf(header, sizeof(header), "--- kernel log ---\n");
    dbg_print(header);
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
    ksnprintf(buf, sizeof(buf),
              "heap diag: alloc=%u free=%u double-free=%u "
              "invalid-free=%u freelist-corrupt=%u\n",
              st.allocations, st.frees, st.double_frees,
              st.invalid_frees, st.freelist_corruptions);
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
    uint64_t low = exc_stack_low();
    uint64_t high = exc_stack_high();
    uint64_t esp = exc_current_esp();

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
        uint64_t used = (esp < high && esp >= low) ? (high - esp) : 0;

        ksnprintf(buf, sizeof(buf),
                  "exc: stack 0x%llx-0x%llx (%u KiB) esp=0x%llx used=%u B "
                  "canary=%s guard=0x%llx(%s)\n",
                  (unsigned long long)low, (unsigned long long)high,
                  (unsigned)((high - low) >> 10),
                  (unsigned long long)esp, (unsigned)used,
                  exc_stack_canary_intact() ? "intact" : "SMASHED",
                  (unsigned long long)exc_stack_guard_address(),
                  exc_guard_page_active() ? "on" : "off");
    } else {
        ksnprintf(buf, sizeof(buf),
                  "exc: stack bounds not configured (esp=0x%llx)\n",
                  (unsigned long long)esp);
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


/* --- Алиасы запущенных программ и IPC-серверу delta-driver --- */

static int shell_ends_with(const char *s, const char *suffix)
{
    unsigned n = 0, m = 0;
    if (!s || !suffix) return 0;
    while (s[n]) n++;
    while (suffix[m]) m++;
    if (m > n) return 0;
    return str_eq(s + (n - m), suffix);
}

static int shell_is_system_path(const char *path)
{
    const char *p = path ? path : "";
    while (*p) {
        if (p[0] == '/' && p[1] == 's' && p[2] == 'y' && p[3] == 's' &&
            p[4] == 't' && p[5] == 'e' && p[6] == 'm' && p[7] == '/')
            return 1;
        p++;
    }
    return 0;
}

static const char *shell_tok_base(const char *path)
{
    const char *base = path ? path : "";
    const char *p;
    for (p = base; *p; p++)
        if (*p == '/' || *p == ':')
            base = p + 1;
    return base;
}

static int shell_name_matches(const char *proc_path, const char *proc_name,
                              const char *token)
{
    const char *tb = shell_tok_base(token);
    const char *pb = shell_tok_base(proc_path && proc_path[0] ? proc_path : proc_name);
    unsigned tl = 0, pl = 0;
    while (tb[tl]) tl++;
    while (pb[pl]) pl++;
    if (tl == pl && str_eq(tb, pb)) return 1;
    if (tl > 4 && shell_ends_with(tb, ".elf")) {
        if (pl == tl && str_eq(tb, pb)) return 1;
        if (pl + 4 == tl && pb[0] && str_eq(tb + (tl - 4), ".elf")) {
            int i;
            for (i = 0; pb[i]; i++)
                if (tb[i] != pb[i]) return 0;
            return pb[i] == '\0';
        }
        return 0;
    }
    if (pl > 4 && shell_ends_with(pb, ".elf") && pl == tl + 4) {
        int i;
        for (i = 0; tb[i]; i++)
            if (tb[i] != pb[i]) return 0;
        return pb[tl] == '.' && pb[tl + 1] == 'e' && pb[tl + 2] == 'l' &&
               pb[tl + 3] == 'f';
    }
    return 0;
}

static int shell_is_delta_name(const char *token)
{
    const char *b = shell_tok_base(token);
    return str_eq(b, "delta-driver") || str_eq(b, "delta-driver.elf");
}

static int shell_is_debug_name(const char *token)
{
    const char *b = shell_tok_base(token);
    return str_eq(b, "delta-debug") || str_eq(b, "delta-debug.elf");
}

static int shell_is_bare_token(const char *token)
{
    const char *p = token ? token : "";
    if (!*p || shell_ends_with(p, ".elf")) return 0;
    while (*p) {
        if (*p == '/' || *p == ':' || *p == ' ') return 0;
        p++;
    }
    return 1;
}

static int shell_find_running_proc(const char *token, char *name_out,
                                   unsigned cap)
{
    int slot;
    for (slot = 0; slot < PROC_MAX; slot++) {
        const process_t *p = proc_at(slot);
        if (!p || p->state == PROC_STATE_FREE || p->state == PROC_STATE_ZOMBIE)
            continue;
        if (!p->is_user)
            continue;
        {
            const char *pname = p->name;
            if (p->pid == PROC_PID_INIT && p->system_prog) {
                if (p->init_prog == 1) pname = "deltaos_comand_line_interpretator.elf";
                else if (p->init_prog == 2) pname = "deltainit.elf";
            }
            if (!shell_name_matches(0, pname, token))
                continue;
        }
        if (name_out && cap) {
            const char *src = p->name;
            if (p->pid == PROC_PID_INIT && p->system_prog) {
                if (p->init_prog == 1) src = "deltaos_comand_line_interpretator.elf";
                else if (p->init_prog == 2) src = "deltainit.elf";
            }
            unsigned i = 0;
            while (src[i] && i + 1 < cap) { name_out[i] = src[i]; i++; }
            name_out[i] = '\0';
        }
        return p->pid;
    }
    return 0;
}

static int shell_driver_alias_call(int pid, const char *args)
{
    static uint32_t seq = 1;
    drv_ipc_request_t req;
    ipc_msg_t msg;
    unsigned got = 0, total = 0, i;
    int complete = 0;
    int32_t status = -1;
    uint32_t start;

    if (pid <= 0) return -1;
    for (i = 0; i < sizeof(req); i++) ((uint8_t *)&req)[i] = 0;
    req.seq = seq++;
    if (req.seq == 0) req.seq = seq++;
    req.pid = (uint32_t)proc_current_pid();
    if (args) {
        while (*args == ' ' || *args == '\t') args++;
        for (i = 0; *args && i < DRV_IPC_CMD_MAX; i++, args++)
            req.cmd[i] = *args;
        req.cmd[i] = '\0';
    }
    if (ipc_mail_send(pid, DRV_IPC_REQ_TYPE, &req, sizeof(req)) != 0) {
        out("alias: cannot reach delta-driver\n", VGA_LIGHTRED);
        return -1;
    }
    start = timer_get_ticks();
    while (!complete) {
        int r = ipc_mail_recv(proc_current_pid(), DRV_IPC_RESP_TYPE, &msg);
        if (r == 1) {
            if (msg.len >= DRV_IPC_HDR_SIZE) {
                const drv_ipc_chunk_t *h = (const drv_ipc_chunk_t *)msg.data;
                if (h->seq == req.seq) {
                    uint32_t chunk = msg.len - DRV_IPC_HDR_SIZE;
                    const uint8_t *data = msg.data + DRV_IPC_HDR_SIZE;
                    if (chunk > DRV_IPC_DATA_MAX) chunk = DRV_IPC_DATA_MAX;
                    status = h->status;
                    total = h->total;
                    if (h->offset == got) {
                        if (chunk) {
                            char tmp[DRV_IPC_DATA_MAX + 1];
                            unsigned k;
                            for (k = 0; k < chunk; k++)
                                tmp[k] = (char)data[k];
                            tmp[chunk] = '\0';
                            out(tmp, VGA_LIGHTGRAY);
                        }
                        got += chunk;
                    }
                    if (got >= total) complete = 1;
                }
            }
        } else {
            uint32_t elapsed = (uint32_t)(timer_get_ticks() - start);
            if (elapsed >= 3000u) {
                out("alias: delta-driver timeout\n", VGA_LIGHTRED);
                return -1;
            }
            if (!sched_block_wait(SCHED_WAIT_MAIL, proc_current_pid(),
                                  DRV_IPC_RESP_TYPE, 3000u - elapsed))
                sched_yield();
        }
    }
    return status == 0 ? 0 : -1;
}

/* Передать текстовую команду запущенному delta-debug.elf по DeltaIPC и
 * напечатать его ответ (VGA + COM1). */
static int shell_debug_alias_call(int pid, const char *args)
{
    ipc_msg_t msg;
    static char cmd[IPC_MSG_MAX];
    unsigned n = 0;
    uint32_t start;

    if (pid <= 0)
        return -1;
    while (args && (*args == ' ' || *args == '\t'))
        args++;
    if (args) {
        while (*args && n + 1u < sizeof(cmd))
            cmd[n++] = *args++;
    }
    if (n == 0u) {
        const char *h = "help";
        while (*h && n + 1u < sizeof(cmd))
            cmd[n++] = *h++;
    }
    if (ipc_mail_send(pid, SHELL_DEBUG_IPC_CMD, cmd, n) != 0) {
        out("delta-debug: cannot reach service\n", VGA_LIGHTRED);
        return -1;
    }
    start = timer_get_ticks();
    for (;;) {
        int r = ipc_mail_recv(proc_current_pid(), SHELL_DEBUG_IPC_RESP, &msg);
        if (r == 1) {
            char tmp[IPC_MSG_MAX + 1];
            unsigned k, len = msg.len;
            if (len > IPC_MSG_MAX)
                len = IPC_MSG_MAX;
            for (k = 0; k < len; k++)
                tmp[k] = (char)msg.data[k];
            tmp[len] = '\0';
            if (len > 0u)
                out(tmp, VGA_LIGHTGRAY);
            return 0;
        }
        {
            uint32_t elapsed = (uint32_t)(timer_get_ticks() - start);
            if (elapsed >= 3000u) {
                out("delta-debug: timeout\n", VGA_LIGHTRED);
                return -1;
            }
            if (!sched_block_wait(SCHED_WAIT_MAIL, proc_current_pid(),
                                  SHELL_DEBUG_IPC_RESP, 3000u - elapsed))
                sched_yield();
        }
    }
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
        const char *base = shell_tok_base(path);
        int alias_pid = shell_find_running_proc(base, 0, 0);
        if (alias_pid > 0 && shell_is_delta_name(base)) {
            while (*p == ' ' || *p == '\t') ++p;
            (void)shell_driver_alias_call(alias_pid, p);
            return;
        }
        if (alias_pid > 0 && shell_is_debug_name(base)) {
            (void)shell_debug_alias_call(alias_pid, p);
            return;
        }
        if (alias_pid > 0 && shell_is_system_path(path)) {
            out("exec: system program already running: ", VGA_LIGHTRED);
            out(base, VGA_LIGHTRED);
            out("\n", VGA_LIGHTRED);
            return;
        }
    }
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

/* --- Process management diagnostics (TODO 1.5.1) --------- */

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
                  "prio=%d exit=%d name=%s ring=%d\n",
                  slot, p->pid, p->ppid, p->pgid,
                  proc_state_name(p->state), p->task_id, p->priority,
                  p->exit_code, p->name, p->ring);
        out(buf, VGA_LIGHTGRAY);
    }
}

/* Diagnostics and debug/test commands were removed from the interactive
 * shell and are handled by SYS_SHELL_INFO. This backend keeps their kernel-side
 * implementations reachable through SYS_SHELL_INFO; the interactive shell
 * itself rejects them as unknown commands. Returns 1 when handled. */
int shell_info_execute(const char *cmd) {
    if (!cmd) return 0;
    if (str_eq(cmd, "dmesg")) {
        shell_dmesg();
        return 1;
    }
    if (str_eq(cmd, "vmem")) {
        shell_vmem();
        return 1;
    }
    if (str_eq(cmd, "heap")) {
        shell_heap();
        return 1;
    }
    if (str_eq(cmd, "exc")) {
        shell_exc();
        return 1;
    }
    if (str_eq(cmd, "sched")) {
        shell_sched();
        return 1;
    }
    if (str_eq(cmd, "smp")) {
        shell_smp();
        return 1;
    }
    if (str_eq(cmd, "proc")) {
        shell_proc();
        return 1;
    }
    if (str_eq(cmd, "fonts")) {
        char line[160];
        ksnprintf(line, sizeof(line),
                  "FONTS: builtin=%u loaded=%u files=%u cell=%ux%u\n",
                  font_builtin_count(), font_glyph_count(),
                  font_file_count(), font_cell_w(), font_cell_h());
        out(line, VGA_LIGHTCYAN);
        return 1;
    }
    if (str_eq(cmd, "fonttest")) {
        static const char sample[] =
            "FONT TEST: Привет, мир! Ёжик №1\n";
        vga_clear_screen();
        vga_update_cursor(0, 2);
        print_string(sample, VGA_LIGHTCYAN, COLOR_DEFAULT);
        serial_print(sample);
        vga_update_cursor(0, 6);
        return 1;
    }
    if (str_eq(cmd, "refresh") ||
        (cmd[0] == 'r' && cmd[1] == 'e' && cmd[2] == 'f' &&
         cmd[3] == 'r' && cmd[4] == 'e' && cmd[5] == 's' &&
         cmd[6] == 'h' && cmd[7] == ' ')) {
        char line[96];
        if (cmd[7] == ' ') {
            unsigned hz = 0;
            const char *p = cmd + 8;
            while (*p == ' ' || *p == '\t')
                p++;
            while (*p >= '0' && *p <= '9') {
                if (hz < 1000u)
                    hz = hz * 10u + (unsigned)(*p - '0');
                p++;
            }
            if (hz == 0u) {
                out("Usage: refresh [hz]\n", VGA_YELLOW);
            } else {
                (void)status_set_refresh_hz(hz);
                ksnprintf(line, sizeof(line), "REFRESH: rate=%u Hz\n",
                          status_refresh_hz());
                out(line, VGA_LIGHTCYAN);
            }
        } else {
            ksnprintf(line, sizeof(line),
                      "REFRESH: rate=%u Hz frames=%u\n",
                      status_refresh_hz(), (unsigned)status_frame_count());
            out(line, VGA_LIGHTCYAN);
        }
        return 1;
    }
    if (str_eq(cmd, "drm")) {
        struct sys_drm_info di;
        char line[192];

        if (!drm_kms_info(0, &di)) {
            out("DRM: card0 not available\n", VGA_YELLOW);
            return 1;
        }
        ksnprintf(line, sizeof(line),
                  "DRM: card0 driver=%s mode=%ux%ux%u pitch=%u fb_count=%u active=%u vram=%u/%u mode_sets=%u flips=%u caps=%u\n",
                  di.driver, di.width, di.height, di.bpp, di.pitch,
                  di.fb_count, di.current_fb, di.vram_used, di.vram_size,
                  di.mode_sets, di.page_flips, di.caps);
        out(line, VGA_LIGHTCYAN);
        for (unsigned i = 0; i < di.mode_count; i++) {
            struct sys_drm_mode m;
            if (!drm_kms_mode_get(0, i, &m))
                continue;
            ksnprintf(line, sizeof(line),
                      "DRM: mode[%u]=%ux%u@%u bpp=%u%s\n",
                      i, m.width, m.height, m.refresh, m.bpp,
                      (m.flags & DRM_MODE_PREFERRED) ? " preferred" : "");
            out(line, VGA_LIGHTGRAY);
        }
        return 1;
    }
    if (str_eq(cmd, "drmperf")) {
        meteorit_perf_report();
        out("DRMPERF: Meteorit baseline report written to COM1\n",
            VGA_LIGHTCYAN);
        return 1;
    }
    if (str_eq(cmd, "drivers")) {
        int count = driverpkg_count();
        char line[160];
        unsigned i;

        ksnprintf(line, sizeof(line), "DRIVERS: count=%d\n", count);
        out(line, count ? VGA_LIGHTGREEN : VGA_LIGHTGRAY);
        if (count == 0)
            out("DRIVERS: only built-in kernel drivers active\n",
                VGA_LIGHTGRAY);
        for (i = 0; i < (unsigned)count; i++) {
            driverpkg_info_t info;
            const char *state = "unknown";
            if (!driverpkg_info_at(i, &info))
                continue;
            if (info.state == USRDRV_STATE_RUNNING)
                state = "RUNNING";
            else if (info.state == USRDRV_STATE_STOPPED)
                state = "STOPPED";
            else if (info.state == USRDRV_STATE_CRASHED)
                state = "CRASHED";
            else if (info.state == USRDRV_STATE_FAILED)
                state = "FAILED";
            ksnprintf(line, sizeof(line),
                      "DRIVERS: [%u] %s %s type=%u state=%s pid=%d path=%s%s%s\n",
                      i, info.name, info.version, info.driver_type, state,
                      info.pid, info.path,
                      info.has_conf ? " conf=" : "",
                      info.has_conf ? info.conf : "");
            out(line, VGA_LIGHTGRAY);
        }
        return 1;
    }
    if (str_eq(cmd, "usb")) {
        char buf[112];
        int present = usb_keyboard_present();
        ksnprintf(buf, sizeof(buf),
                  "USB: controllers=%u keyboard=%s reports=%u keys=%u hubs=%u\n",
                  (unsigned)usb_controller_count(), present ? "yes" : "no",
                  usb_keyboard_reports(), usb_keyboard_keystrokes(),
                  usb_hub_count());
        out(buf, present ? VGA_LIGHTGREEN : VGA_LIGHTGRAY);
        return 1;
    }
    if (str_eq(cmd, "mouse")) {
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
        return 1;
    }
    if (str_eq(cmd, "fault")) {
        shell_fault("");
        return 1;
    }
    if (cmd[0] == 'f' && cmd[1] == 'a' && cmd[2] == 'u' && cmd[3] == 'l' &&
        cmd[4] == 't' && (cmd[5] == ' ' || cmd[5] == '\t')) {
        shell_fault(cmd + 6);
        return 1;
    }
    return 0;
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

static const char *shell_skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

static int shell_next_arg(const char **cursor, char *out, unsigned cap)
{
    const char *p;
    char quote = 0;
    unsigned n = 0;

    if (!cursor || !out || cap == 0) return 0;
    p = shell_skip_ws(*cursor);
    if (!*p) { out[0] = '\0'; *cursor = p; return 0; }
    if (*p == '\'' || *p == '"') quote = *p++;
    while (*p) {
        if (quote) {
            if (*p == quote) { ++p; break; }
        } else if (*p == ' ' || *p == '\t') {
            break;
        }
        if (n + 1 < cap) out[n++] = *p;
        ++p;
    }
    out[n] = '\0';
    *cursor = shell_skip_ws(p);
    return n > 0;
}

static int shell_two_args(const char *arg, char *src, unsigned src_cap,
                          char *dst, unsigned dst_cap)
{
    const char *p = arg ? arg : "";
    if (!shell_next_arg(&p, src, src_cap))
        return 0;
    if (!shell_next_arg(&p, dst, dst_cap))
        return 0;
    return 1;
}

static const char *shell_basename(const char *path)
{
    const char *base = path ? path : "";
    const char *p;
    for (p = base; *p; ++p)
        if (*p == '/' || *p == ':') base = p + 1;
    return base;
}

static int shell_join_path(char *out, unsigned cap, const char *dir,
                           const char *name)
{
    unsigned n = 0;
    while (dir && *dir && n + 1 < cap) out[n++] = *dir++;
    if (n == 0 || (out[n - 1] != '/' && out[n - 1] != ':')) {
        if (n + 1 < cap) out[n++] = '/';
    } else if (out[n - 1] == ':') {
        if (n + 1 < cap) out[n++] = '/';
    }
    while (name && *name && n + 1 < cap) out[n++] = *name++;
    out[n] = '\0';
    return name && *name == '\0';
}

static void shell_fs_error(const char *op, const char *msg, const char *path)
{
    char line[FS_PATH_CAP + 64];
    ksnprintf(line, sizeof(line), "%s: %s: %s\n", op, msg, path ? path : "");
    out(line, VGA_LIGHTRED);
}

static int shell_resolve_dest(const char *src, const char *dst_arg,
                              char *out, unsigned cap)
{
    uint32_t size = 0;
    int is_dir = 0;
    const char *base;

    if (!dst_arg || !*dst_arg) return 0;
    if (fs_stat_path(dst_arg, &size, &is_dir) && is_dir) {
        base = shell_basename(src);
        if (!base || !*base) return 0;
        if (!shell_join_path(out, cap, dst_arg, base)) return 0;
    } else {
        unsigned i = 0;
        while (dst_arg[i] && i + 1 < cap) { out[i] = dst_arg[i]; ++i; }
        out[i] = '\0';
    }
    return 1;
}

static int shell_copy_file(const char *op, const char *src, const char *dst)
{
    uint32_t size = 0;
    int is_dir = 0;
    char *buf = NULL;
    char dummy = 0;
    unsigned got = 0;

    if (!fs_stat_path(src, &size, &is_dir)) {
        shell_fs_error(op, "source not found", src);
        return 0;
    }
    if (is_dir) {
        shell_fs_error(op, "is a directory", src);
        return 0;
    }
    if (size > 4u * 1024u * 1024u) {
        shell_fs_error(op, "file too large", src);
        return 0;
    }
    if (size) {
        buf = (char *)kmalloc(size);
        if (!buf) {
            shell_fs_error(op, "out of memory", src);
            return 0;
        }
        if (!fs_read_file_full(src, buf, size, &got)) {
            kfree(buf);
            shell_fs_error(op, "cannot read source", src);
            return 0;
        }
        size = got;
    }
    if (!fs_write_file_full(dst, buf ? buf : &dummy, size)) {
        if (buf) kfree(buf);
        shell_fs_error(op, "cannot write destination", dst);
        return 0;
    }
    if (buf) kfree(buf);
    return 1;
}

static void shell_cp(const char *arg)
{
    char src[FS_PATH_CAP], dst[FS_PATH_CAP], target[FS_PATH_CAP];
    if (!shell_two_args(arg, src, sizeof(src), dst, sizeof(dst))) {
        out("cp: usage: cp SRC DST\n", VGA_YELLOW);
        return;
    }
    if (!shell_resolve_dest(src, dst, target, sizeof(target))) {
        out("cp: invalid destination\n", VGA_LIGHTRED);
        return;
    }
    if (shell_copy_file("cp", src, target))
        klog_print(KLOG_INFO, "[fs] cp %s -> %s\n", src, target);
}

static void shell_rename(const char *arg)
{
    char src[FS_PATH_CAP], dst[FS_PATH_CAP];
    if (!shell_two_args(arg, src, sizeof(src), dst, sizeof(dst))) {
        out("rename: usage: rename OLD NEW\n", VGA_YELLOW);
        return;
    }
    if (!fs_rename_path(src, dst))
        shell_fs_error("rename", "cannot rename", src);
    else
        klog_print(KLOG_INFO, "[fs] rename %s -> %s\n", src, dst);
}

static void shell_mv(const char *arg)
{
    char src[FS_PATH_CAP], dst[FS_PATH_CAP], target[FS_PATH_CAP];
    uint32_t size = 0;
    int is_dir = 0;
    fs_stat_info_t fi;

    if (!shell_two_args(arg, src, sizeof(src), dst, sizeof(dst))) {
        out("mv: usage: mv SRC DST\n", VGA_YELLOW);
        return;
    }
    if (!shell_resolve_dest(src, dst, target, sizeof(target))) {
        out("mv: invalid destination\n", VGA_LIGHTRED);
        return;
    }
    if (!fs_stat_path(src, &size, &is_dir)) {
        shell_fs_error("mv", "source not found", src);
        return;
    }
    if (fs_rename_path(src, target)) {
        klog_print(KLOG_INFO, "[fs] mv %s -> %s\n", src, target);
        return;
    }
    if (!is_dir) {
        int readonly = fs_stat_detailed(src, &fi) && fi.readonly;
        if (!readonly && shell_copy_file("mv", src, target)) {
            if (!fs_unlink_path(src)) {
                shell_fs_error("mv", "cannot remove source after copy", src);
                return;
            }
            klog_print(KLOG_INFO, "[fs] mv(copy) %s -> %s\n", src, target);
            return;
        }
    }
    shell_fs_error("mv", "cannot move", src);
}

static const char *shell_usb_name(unsigned vendor, unsigned product)
{
    static const struct {
        unsigned short vendor, product;
        const char *name;
    } names[] = {
        { 0x1d6b, 0x0001, "Linux Foundation 1.1 root hub" },
        { 0x1d6b, 0x0002, "Linux Foundation 2.0 root hub" },
        { 0x1d6b, 0x0003, "Linux Foundation 3.0 root hub" },
        { 0x05e3, 0x0608, "Genesys Logic, Inc. Hub" },
        { 0x0bda, 0x0129, "Realtek Semiconductor Corp. RTS5129 Card Reader Controller" },
        { 0x25a7, 0xfa7b, "Areson Technology Corp. 2.4G Dual Mode Mouse" },
        { 0x090c, 0x1000, "Silicon Motion, Inc. Flash Drive" },
        { 0x0bda, 0xc822, "Realtek Semiconductor Corp. Bluetooth Radio" },
        { 0x0627, 0x0001, "QEMU USB Tablet/Keyboard" },
        { 0x46f4, 0x0001, "QEMU USB Storage" },
    };
    unsigned i;

    for (i = 0; i < (unsigned)(sizeof(names) / sizeof(names[0])); i++)
        if (names[i].vendor == vendor && names[i].product == product)
            return names[i].name;
    return 0;
}

static void shell_lsusb(void)
{
    char buf[256];
    int count;
    unsigned i, bus;
    int controllers = usb_controller_count();

    if (!usb_ready() || controllers <= 0) {
        out("lsusb: no USB controllers\n", VGA_LIGHTGRAY);
        return;
    }
    count = usb_device_count();
    for (bus = 1u; bus <= 8u; bus++) {
        int shown = 0;
        for (i = 0; i < (unsigned)count; i++) {
            usb_device_info_t info;
            unsigned dev_bus;
            if (!usb_device_get((int)i, &info))
                continue;
            dev_bus = info.hcd ? info.hcd : 1u;
            if (dev_bus != bus)
                continue;
            if (!shown) {
                int n = 0;
                unsigned k;
                for (k = 0; k < (unsigned)count; k++) {
                    usb_device_info_t tmp;
                    if (usb_device_get((int)k, &tmp) &&
                        (tmp.hcd ? tmp.hcd : 1u) == bus)
                        n++;
                }
                ksnprintf(buf, sizeof(buf), "Bus %03u: %d device(s)\n",
                          bus, n);
                out(buf, VGA_LIGHTCYAN);
                shown = 1;
            }
            {
                const char *kind = "device";
                const char *speed;
                const char *name;
                if (info.root_hub) kind = "root hub";
                else if (info.kind == USB_DEVICE_KEYBOARD) kind = "keyboard";
                else if (info.kind == USB_DEVICE_HUB) kind = "hub";
                else if (info.kind == USB_DEVICE_MOUSE) kind = "mouse";
                else if (info.kind == USB_DEVICE_STORAGE) kind = "storage";
                else if (info.kind == USB_DEVICE_AUDIO) kind = "audio";
                if (info.speed == 1u || (!info.speed && info.low_speed))
                    speed = "low";
                else if (info.speed == 3u)
                    speed = "high";
                else if (info.speed == 4u)
                    speed = "super";
                else
                    speed = "full";
                name = shell_usb_name(info.vendor, info.product);
                if (name)
                    ksnprintf(buf, sizeof(buf),
                              "Bus %03u Device %03u: ID %04x:%04x %s class=%02x %s speed=%s\n",
                              bus, info.addr, info.vendor, info.product,
                              name, info.interface_class, kind, speed);
                else
                    ksnprintf(buf, sizeof(buf),
                              "Bus %03u Device %03u: ID %04x:%04x class=%02x %s speed=%s\n",
                              bus, info.addr, info.vendor, info.product,
                              info.interface_class, kind, speed);
                out(buf, VGA_LIGHTGRAY);
            }
        }
    }
}


static int shell_parse_u32(const char *s, unsigned *out)
{
    unsigned v = 0;
    int digits = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        if (v > 100000u) return 0;
        v = v * 10u + (unsigned)(*s - '0');
        digits++;
        s++;
    }
    while (*s == ' ' || *s == '\t') s++;
    if (!digits || *s) return 0;
    *out = v;
    return 1;
}

static void shell_set_resolution(const char *arg)
{
    char a[32], b[32], c[16];
    const char *p = arg ? arg : "";
    char *sep = 0;
    unsigned w = 0, h = 0, bpp = 32;
    struct sys_drm_mode_req req;
    char line[128];
    unsigned i;

    if (!shell_next_arg(&p, a, sizeof(a))) {
        out("Usage: set-resolution WxH [bpp] | set-resolution W H [bpp]\n",
            VGA_YELLOW);
        return;
    }
    for (i = 0; a[i]; i++)
        if (a[i] == 'x' || a[i] == 'X') { sep = &a[i]; break; }
    if (sep) {
        *sep = '\0';
        if (!shell_parse_u32(a, &w) || !shell_parse_u32(sep + 1, &h)) {
            out("set-resolution: invalid resolution\n", VGA_LIGHTRED);
            return;
        }
    } else {
        if (!shell_parse_u32(a, &w) || !shell_next_arg(&p, b, sizeof(b)) ||
            !shell_parse_u32(b, &h)) {
            out("set-resolution: expected WxH or W H\n", VGA_LIGHTRED);
            return;
        }
    }
    if (shell_next_arg(&p, c, sizeof(c))) {
        if (!shell_parse_u32(c, &bpp)) {
            out("set-resolution: invalid bpp\n", VGA_LIGHTRED);
            return;
        }
    }
    if (w == 0 || h == 0) {
        out("set-resolution: invalid resolution\n", VGA_LIGHTRED);
        return;
    }
    req.width = w;
    req.height = h;
    req.bpp = bpp;
    {
        struct sys_drm_lease_info li;
        if (drm_lease_info(&li) && !drm_lease_check(proc_current_pid())) {
            out("SET-RESOLUTION: denied: display owned by meteoritd\n",
                VGA_LIGHTRED);
            return;
        }
    }
    if (drm_kms_set_mode(0, &req) != 0) {
        ksnprintf(line, sizeof(line),
                  "SET-RESOLUTION: failed %ux%ux%u (driver not initialized or mode unsupported)\n",
                  w, h, bpp);
        out(line, VGA_LIGHTRED);
        return;
    }
    ksnprintf(line, sizeof(line), "SET-RESOLUTION: ok %ux%ux%u\n", w, h, bpp);
    out(line, VGA_LIGHTCYAN);
}

static void shell_execute(const char* cmd) {
    char alias_line[256];
    char alias_norm[256];
    const char *p = cmd ? cmd : "";
    const char *line;
    const char *rest;
    char tok[96];
    char running_name[64];
    int forced_alias = 0;
    int running_pid;
    unsigned tn = 0;

    while (*p == ' ' || *p == '\t') p++;
    if (!*p) return;
    {
        unsigned n = 0;
        while (*p && n + 1 < sizeof(alias_line)) alias_line[n++] = *p++;
        alias_line[n] = '\0';
    }
    p = alias_line;
    if (*p == '>') {
        forced_alias = 1;
        p++;
        while (*p == ' ' || *p == '\t') p++;
    }
    line = p;
    {
        const char *q = line;
        while (*q && *q != ' ' && *q != '\t' && tn + 1 < sizeof(tok))
            tok[tn++] = *q++;
        tok[tn] = '\0';
        while (*q == ' ' || *q == '\t') q++;
        rest = q;
    }
    running_pid = shell_find_running_proc(tok, running_name,
                                          sizeof(running_name));
    if (forced_alias) {
        if (running_pid <= 0) {
            out("alias: no running program: ", VGA_LIGHTRED);
            out(tok, VGA_LIGHTRED);
            out("\n", VGA_LIGHTRED);
            return;
        }
        if (shell_is_delta_name(tok) || shell_is_delta_name(running_name)) {
            (void)shell_driver_alias_call(running_pid, rest);
            return;
        }
        if (shell_is_debug_name(tok) || shell_is_debug_name(running_name)) {
            (void)shell_debug_alias_call(running_pid, rest);
            return;
        }
        out("alias: already running: ", VGA_YELLOW);
        out(running_name, VGA_LIGHTGRAY);
        out("\n", VGA_YELLOW);
        return;
    }
    if (running_pid > 0 && shell_is_delta_name(tok)) {
        (void)shell_driver_alias_call(running_pid, rest);
        return;
    }
    if (running_pid > 0 && shell_is_debug_name(tok)) {
        (void)shell_debug_alias_call(running_pid, rest);
        return;
    }
    if (running_pid > 0 && shell_is_bare_token(tok)) {
        const process_t *rp = proc_find(running_pid);
        if (rp && rp->system_prog) {
            out("alias: system program already running: ", VGA_YELLOW);
            out(running_name, VGA_LIGHTGRAY);
            out("\n", VGA_YELLOW);
            return;
        }
    }
    if (running_pid > 0 && shell_is_system_path(tok)) {
        out("exec: system program already running: ", VGA_LIGHTRED);
        out(running_name, VGA_LIGHTRED);
        out("\n", VGA_LIGHTRED);
        return;
    }
    if (str_eq(tok, "delta-driver") || str_eq(tok, "delta-driver.elf")) {
        const char *path = "/system/bin/delta-driver.elf";
        unsigned n = 0;
        while (path[n]) { alias_norm[n] = path[n]; n++; }
        if (*rest) {
            const char *r = rest;
            alias_norm[n++] = ' ';
            while (*r && n + 1 < sizeof(alias_norm)) alias_norm[n++] = *r++;
        }
        alias_norm[n] = '\0';
        line = alias_norm;
    } else if (str_eq(tok, "delta-debug") || str_eq(tok, "delta-debug.elf")) {
        const char *path = "/system/bin/delta-debug.elf";
        unsigned n = 0;
        while (path[n]) { alias_norm[n] = path[n]; n++; }
        if (*rest) {
            const char *r = rest;
            alias_norm[n++] = ' ';
            while (*r && n + 1 < sizeof(alias_norm)) alias_norm[n++] = *r++;
        }
        alias_norm[n] = '\0';
        line = alias_norm;
    }
    cmd = line;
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
    } else if (str_eq(cmd, "lsusb")) {
        shell_lsusb();
    } else if (str_eq(cmd, "dmesg")) {
        shell_dmesg();
    } else if (str_eq(cmd, "cp")) {
        shell_cp("");
    } else if (cmd[0] == 'c' && cmd[1] == 'p' && (cmd[2] == ' ' || cmd[2] == '\t')) {
        shell_cp(cmd + 2);
    } else if (str_eq(cmd, "mv")) {
        shell_mv("");
    } else if (cmd[0] == 'm' && cmd[1] == 'v' && (cmd[2] == ' ' || cmd[2] == '\t')) {
        shell_mv(cmd + 2);
    } else if (str_eq(cmd, "rename")) {
        shell_rename("");
    } else if (cmd[0] == 'r' && cmd[1] == 'e' && cmd[2] == 'n' && cmd[3] == 'a' &&
               cmd[4] == 'm' && cmd[5] == 'e' && (cmd[6] == ' ' || cmd[6] == '\t')) {
        shell_rename(cmd + 6);
    } else if (str_eq(cmd, "pwd")) {
        print_cur_dir();
        dbg_print("\n");
    } else if (str_eq(cmd, "date")) {
        shell_date("");
    } else if (cmd[0] == 'd' && cmd[1] == 'a' && cmd[2] == 't' && cmd[3] == 'e' &&
               (cmd[4] == ' ' || cmd[4] == '\t')) {
        shell_date(cmd + 5);
    } else if (str_eq(cmd, "drmperf")) {
        meteorit_perf_report();
        out("DRMPERF: Meteorit baseline report written to COM1\n",
            VGA_LIGHTCYAN);
    } else if (str_eq(cmd, "power off")) {
        out("Powering off...\n", VGA_YELLOW);
        kernel_poweroff();
    } else if (str_eq(cmd, "power reboot")) {
        out("Rebooting...\n", VGA_YELLOW);
        kernel_reboot();
    } else if (str_eq(cmd, "power sleep")) {
        out("Sleep (S3) is not supported yet. System stays on.\n", VGA_YELLOW);
    } else if (str_eq(cmd, "clear")) {
        shell_clear();
    } else if (str_eq(cmd, "help")) {
        shell_help();
    } else if (str_eq(cmd, "set-resolution")) {
        shell_set_resolution("");
    } else if (cmd[0] == 's' && cmd[1] == 'e' && cmd[2] == 't' && cmd[3] == '-' &&
               cmd[4] == 'r' && cmd[5] == 'e' && cmd[6] == 's' && cmd[7] == 'o' &&
               cmd[8] == 'l' && cmd[9] == 'u' && cmd[10] == 't' && cmd[11] == 'i' &&
               cmd[12] == 'o' && cmd[13] == 'n' &&
               (cmd[14] == ' ' || cmd[14] == '\t')) {
        shell_set_resolution(cmd + 15);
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

    shell_size(physmem_installed_bytes(), line, sizeof(line));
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
    vga_clear_screen();
    shell_print_summary();
    out("\n", VGA_LIGHTGRAY);
    out("DeltaOS Shell v" DELTA_OS_VERSION "\n", VGA_LIGHTCYAN);
    out("Type 'help' for available commands.\n\n", VGA_LIGHTGRAY);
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

static int shell_kill_one(int pid) {
    const process_t *p = proc_find(pid);
    int tid;
    if (pid <= 1 || !p || p->state == PROC_STATE_FREE ||
        p->state == PROC_STATE_ZOMBIE)
        return 0;
    tid = proc_task_id(pid);
    if (tid > 0)
        (void)sched_terminate_task(tid);
    (void)proc_exit(pid, 128 + 9);
    return 1;
}

int shell_interrupt(int pid, int children) {
    int killed = 0;
    int i;
    if (pid <= 0)
        return 0;
    if (!children)
        return shell_kill_one(pid);
    for (i = 0; i < PROC_MAX; i++) {
        const process_t *p = proc_at(i);
        if (!p || p->state == PROC_STATE_FREE ||
            p->state == PROC_STATE_ZOMBIE)
            continue;
        if (p->ppid == pid && p->pid > 1)
            killed += shell_kill_one(p->pid);
    }
    return killed;
}

/* Fallback in-kernel shell loop, used only when
 * /system/bin/deltaos_comand_line_interpretator.elf cannot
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