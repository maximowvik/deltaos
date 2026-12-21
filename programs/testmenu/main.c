#include "libdelta.h"
#include "kernel/selftest.h"

int test_deltafs_run(unsigned drive);
int test_deltaipc_run(unsigned drive);
int test_delta_run(unsigned drive);
int test_dev_run(unsigned drive);
int test_input_run(unsigned drive);
int test_ipc_run(unsigned drive);
int test_posix_run(unsigned drive);
int test_syscall_run(unsigned drive);
int test_threads_run(unsigned drive);
int test_userfork_run(unsigned drive);
int test_vfs_run(unsigned drive);
int test_bsod_run(unsigned drive);
int test_execchild_run(unsigned drive);
int test_msgchild_run(unsigned drive);
int test_lxmod_run(unsigned drive);
int test_lxtypes_run(unsigned drive);
int test_usrdrv_run(unsigned drive);
int test_drm_run(unsigned drive);
int test_wayland_run(unsigned drive);
int test_evdev_run(unsigned drive);
int test_gl_run(unsigned drive);
int test_meteorit_ipc_run(unsigned drive);

enum {
    TEST_KIND_KERNEL = 0,
    TEST_KIND_SUITE = 1,
    TEST_KIND_INFO = 2
};

struct test_entry {
    const char *name;
    const char *description;
    unsigned char kind;
    unsigned char selftest_id;
    unsigned char boot_safe;
    int (*suite)(unsigned drive);
};

static const struct test_entry test_entries[] = {
    { "schedtest", "scheduler timer preemption", TEST_KIND_KERNEL, SELFTEST_SCHED, 1, 0 },
    { "mlfqtest", "MLFQ demotion and aging", TEST_KIND_KERNEL, SELFTEST_MLFQ, 1, 0 },
    { "smptest", "SMP affinity and load balancing", TEST_KIND_KERNEL, SELFTEST_SMP, 1, 0 },
    { "proctest", "process fork/exec/wait/groups", TEST_KIND_KERNEL, SELFTEST_PROC, 1, 0 },
    { "kthreadtest", "kernel threads, TLS, mutex, semaphore", TEST_KIND_KERNEL, SELFTEST_KTHREAD, 1, 0 },
    { "deltafstest", "DeltaFS superblock, files, ACL, xattr, crypto", TEST_KIND_SUITE, 0, 1, test_deltafs_run },
    { "deltaipctest", "DeltaIPC protocol, D-Bus, SHM and MQ", TEST_KIND_SUITE, 0, 1, test_deltaipc_run },
    { "deltatest", "delta_spawn, IPC, create devices and drivers", TEST_KIND_SUITE, 0, 0, test_delta_run },
    { "devtest", "block and device API (/disks, /dev)", TEST_KIND_SUITE, 0, 0, test_dev_run },
    { "inputtest", "keyboard input via SYS_READ(0) and SYS_WAIT_KEY", TEST_KIND_SUITE, 0, 0, test_input_run },
    { "iptest", "pipes, signals, shared memory and message queues", TEST_KIND_SUITE, 0, 1, test_ipc_run },
    { "posixtest", "POSIX file, process, mmap and ioctl layer", TEST_KIND_SUITE, 0, 0, test_posix_run },
    { "syscalltest", "standard system calls", TEST_KIND_SUITE, 0, 0, test_syscall_run },
    { "threads", "pthreads, TLS, mutex and semaphore", TEST_KIND_SUITE, 0, 1, test_threads_run },
    { "userfork", "ELF isolation and user fork/exec/wait", TEST_KIND_SUITE, 0, 1, test_userfork_run },
    { "vfstest", "VFS and typed objects", TEST_KIND_SUITE, 0, 1, test_vfs_run },
    { "lxmodtest", "Linux driver compatibility modules", TEST_KIND_SUITE, 0, 0, test_lxmod_run },
    { "lxtypetest", "driver types input/DRM/ALSA/network", TEST_KIND_SUITE, 0, 0, test_lxtypes_run },
    { "usrdrvtest", "user-space drivers, sandbox, crash recovery", TEST_KIND_SUITE, 0, 0, test_usrdrv_run },
    { "drmtest", "DRM/KMS modeset, page flip, VRAM buffers", TEST_KIND_SUITE, 0, 0, test_drm_run },
    { "waylandtest", "Wayland protocol: registry, surface, shm/drm, xdg_shell, seat", TEST_KIND_SUITE, 0, 0, test_wayland_run },
    { "meteoritipctest", "Meteorit stage 2 D-Bus/DeltaIPC services, ACL, fast-path", TEST_KIND_SUITE, 0, 0, test_meteorit_ipc_run },
    { "evdevtest", "evdev input devices, touch injection, seats and keymap", TEST_KIND_SUITE, 0, 0, test_evdev_run },
    { "gltest", "software OpenGL 1.1 pipeline and 2D accelerator", TEST_KIND_SUITE, 0, 0, test_gl_run },
    { "bsod", "trigger BSOD (destructive)", TEST_KIND_SUITE, 0, 0, test_bsod_run },
};

/* Info/diagnostic commands formerly built into the shell. Each entry
 * forwards to the kernel backend through SYS_SHELL_INFO and prints the
 * same output the shell used to produce. */
struct info_entry {
    const char *name;
    const char *cmd;
    const char *description;
};

static const struct info_entry info_entries[] = {
    { "sched", "sched", "scheduler state" },
    { "smp", "smp", "CPU topology and per-CPU queues" },
    { "proc", "proc", "process table" },
    { "vmem", "vmem", "paging and mapped pages" },
    { "heap", "heap", "kernel slab allocator statistics" },
    { "exc", "exc", "exception statistics and stack guard" },
    { "dmesg", "dmesg", "early kernel log" },
    { "fonts", "fonts", "font atlas statistics" },
    { "fonttest", "fonttest", "Latin/Cyrillic font sample" },
    { "drm", "drm", "DRM/KMS card0 state and modes" },
    { "drmperf", "drmperf", "Meteorit baseline performance report" },
    { "drivers", "drivers", "external driver packages" },
    { "usb", "usb", "USB controller and keyboard status" },
    { "mouse", "mouse", "PS/2 mouse state" },
    { "refresh", "refresh", "display refresh rate (optional Hz)" },
    { "fault", "fault", "deliberate exception (CLI: div0|gp|pf)" },
};

#define TEST_COUNT (sizeof(test_entries) / sizeof(test_entries[0]))
#define INFO_COUNT (sizeof(info_entries) / sizeof(info_entries[0]))

static void say(const char *s)
{
    delta_vga_print(s);
    delta_serial_print(s);
}

static void say_char(char c)
{
    char buf[2];
    buf[0] = c;
    buf[1] = '\0';
    say(buf);
}

static void say_uint(unsigned value)
{
    char buf[12];
    unsigned pos = 0;

    if (value == 0) {
        say("0");
        return;
    }
    while (value > 0 && pos + 1 < sizeof(buf)) {
        buf[pos++] = (char)('0' + value % 10);
        value /= 10;
    }
    while (pos > 0)
        say_char(buf[--pos]);
}

static const char *skip_spaces(const char *s)
{
    while (*s == ' ' || *s == '\t')
        ++s;
    return s;
}

static unsigned token_len(const char *s)
{
    unsigned n = 0;
    while (s[n] && s[n] != ' ' && s[n] != '\t')
        ++n;
    return n;
}

static int token_eq(const char *token, unsigned len, const char *text)
{
    unsigned i = 0;
    while (i < len && text[i]) {
        if (token[i] != text[i])
            return 0;
        ++i;
    }
    return i == len && text[i] == '\0';
}

static int parse_uint(const char *token, unsigned len, unsigned *out)
{
    unsigned value = 0;

    if (len == 0)
        return 0;
    for (unsigned i = 0; i < len; ++i) {
        if (token[i] < '0' || token[i] > '9')
            return 0;
        value = value * 10u + (unsigned)(token[i] - '0');
        if (value > 1000u)
            return 0;
    }
    *out = value;
    return 1;
}

/* Resolve a menu token to a flat entry index: 0..TEST_COUNT-1 are tests,
 * TEST_COUNT..TEST_COUNT+INFO_COUNT-1 are info commands. Returns -2 for
 * "0" when allow_zero, -1 when not found. */
static int find_test(const char *token, unsigned len, int allow_zero)
{
    unsigned number;
    unsigned i;

    if (parse_uint(token, len, &number)) {
        if (number == 0 && allow_zero)
            return -2;
        if (number >= 1 && number <= TEST_COUNT + INFO_COUNT)
            return (int)(number - 1);
        return -1;
    }
    for (i = 0; i < TEST_COUNT; ++i) {
        if (token_eq(token, len, test_entries[i].name))
            return (int)i;
    }
    for (i = 0; i < INFO_COUNT; ++i) {
        if (token_eq(token, len, info_entries[i].name))
            return (int)(TEST_COUNT + i);
    }
    return -1;
}

static int run_test(unsigned index, unsigned drive, const char *args,
                    const char *restore_args)
{
    const struct test_entry *entry = &test_entries[index];
    int ret;

    if (entry->kind == TEST_KIND_KERNEL) {
        ret = delta_selftest(entry->selftest_id);
    } else {
        delta_set_prog_args(args ? args : "");
        ret = entry->suite ? entry->suite(drive) : 1;
        delta_set_prog_args(restore_args ? restore_args : "");
    }
    return ret;
}

static int run_info(unsigned index, const char *tail)
{
    char cmd[128];
    unsigned n = 0;
    const char *src = info_entries[index].cmd;

    while (src[n] && n + 1 < sizeof(cmd)) {
        cmd[n] = src[n];
        ++n;
    }
    tail = skip_spaces(tail ? tail : "");
    if (*tail && n + 1 < sizeof(cmd)) {
        cmd[n++] = ' ';
        while (*tail && n + 1 < sizeof(cmd))
            cmd[n++] = *tail++;
    }
    cmd[n] = '\0';
    return delta_shell_info(cmd) ? 0 : 1;
}

static void print_result(const char *name, int ret)
{
    if (ret == 0)
        say("[PASS] ");
    else if (ret == 2)
        say("[SKIP] ");
    else
        say("[FAIL] ");
    say(name);
    say("\n");
}

static void print_menu(void)
{
    say("\nDeltaOS test menu\n");
    for (unsigned i = 0; i < TEST_COUNT; ++i) {
        say("  ");
        say_uint(i + 1);
        say(") ");
        say(test_entries[i].name);
        say(" - ");
        say(test_entries[i].description);
        say("\n");
    }
    say("Diagnostics:\n");
    for (unsigned i = 0; i < INFO_COUNT; ++i) {
        say("  ");
        say_uint(TEST_COUNT + i + 1);
        say(") ");
        say(info_entries[i].name);
        say(" - ");
        say(info_entries[i].description);
        say("\n");
    }
    say("  0) exit\n");
}

static int read_menu_line(char *buf, unsigned cap)
{
    unsigned len = 0;

    for (;;) {
        int key = keyboard_wait_key();
        if (key == '\n' || key == '\r') {
            buf[len] = '\0';
            say("\n");
            return (int)len;
        }
        if (key == '\b' || key == 0x7F) {
            if (len > 0) {
                --len;
                say("\b \b");
            }
            continue;
        }
        if (key >= 32 && key < 127 && len + 1 < cap) {
            buf[len++] = (char)key;
            say_char((char)key);
        }
    }
}

static void print_usage(void)
{
    say("usage: testmenu.elf [test|1-");
    say_uint(TEST_COUNT + INFO_COUNT);
    say("] [args]\n");
    say("tests: schedtest mlfqtest smptest proctest kthreadtest deltafstest\n");
    say("       deltaipctest deltatest devtest inputtest iptest posixtest\n");
    say("       syscalltest threads userfork vfstest lxmodtest lxtypetest\n");
    say("       usrdrvtest drmtest waylandtest evdevtest gltest bsod\n");
    say("info:  sched smp proc vmem heap exc dmesg fonts fonttest drm drivers\n");
    say("       usb mouse refresh [hz] drmperf fault [div0|gp|pf]\n");
}

static int cli_mode(unsigned drive, const char *args, const char *orig_args)
{
    const char *p = skip_spaces(args);
    unsigned len = token_len(p);
    const char *tail;
    int index;

    if (len == 0)
        return -1;
    if (token_eq(p, len, "--help") || token_eq(p, len, "help") ||
        token_eq(p, len, "-h")) {
        print_usage();
        return 0;
    }
    index = find_test(p, len, 0);
    if (index < 0) {
        say("testmenu: unknown test\n");
        print_usage();
        return 1;
    }
    tail = skip_spaces(p + len);
    if (index >= (int)TEST_COUNT)
        return run_info((unsigned)(index - (int)TEST_COUNT), tail);
    return run_test((unsigned)index, drive, tail, orig_args);
}

int delta_main(unsigned drive)
{
    char args[128];
    char line[32];
    const char *first;
    unsigned first_len;

    args[0] = '\0';
    delta_prog_args(args, sizeof(args));
    first = skip_spaces(args);
    first_len = token_len(first);
    if (token_eq(first, first_len, "--execchild"))
        return test_execchild_run(drive);
    if (token_eq(first, first_len, "--msgchild"))
        return test_msgchild_run(drive);
    if (first_len > 0) {
        int ret = cli_mode(drive, args, args);
        if (ret >= 0)
            return ret;
    }

    print_menu();
    for (;;) {
        const char *p;
        unsigned len;
        int index;
        int ret;
        const char *name;

        say("\nSelect test [1-");
        say_uint(TEST_COUNT + INFO_COUNT);
        say(", 0/q to exit]: ");
        read_menu_line(line, sizeof(line));
        p = skip_spaces(line);
        len = token_len(p);
        if (len == 0)
            continue;
        if (token_eq(p, len, "q") || token_eq(p, len, "Q") ||
            token_eq(p, len, "exit"))
            return 0;
        index = find_test(p, len, 1);
        if (index == -2)
            return 0;
        if (index < 0) {
            say("Unknown test. Enter 1-");
            say_uint(TEST_COUNT + INFO_COUNT);
            say(", 0/q to exit.\n");
            continue;
        }
        if (index >= (int)TEST_COUNT) {
            ret = run_info((unsigned)(index - (int)TEST_COUNT), "");
            if (ret)
                say("[FAIL] info command\n");
            print_menu();
            continue;
        }
        name = test_entries[index].name;
        ret = run_test((unsigned)index, drive, "", args);
        print_result(name, ret);
        print_menu();
    }
    return 0;
}
