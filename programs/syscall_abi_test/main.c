/* programs/syscall_abi_test — ring3 regression test for SYS-003:
 * user -> kernel -> user transition, register/RSP/RFLAGS preservation,
 * repeated syscalls and bad-argument rejection at the syscall boundary. */
#include "libdelta.h"
#include <stdint.h>

extern void syscall_probe_regs(void);
extern uint64_t g_syscall_probe_regs[16];
extern uint64_t g_syscall_probe_sp_before;
extern uint64_t g_syscall_probe_sp_after;
extern uint64_t g_syscall_probe_rflags_before;
extern uint64_t g_syscall_probe_rflags_after;

static void fail(const char *what)
{
    delta_serial_print("SYSCALL_ABI_TEST: FAIL ");
    delta_serial_print(what);
    delta_serial_print("\n");
}

static int expect_int(const char *what, int got, int want)
{
    if (got != want) {
        fail(what);
        return 0;
    }
    return 1;
}

static int64_t raw_syscall0(uint64_t nr)
{
    int64_t ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static int64_t raw_syscall1(uint64_t nr, uint64_t a1)
{
    int64_t ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static int64_t raw_syscall2(uint64_t nr, uint64_t a1, uint64_t a2)
{
    int64_t ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static int64_t raw_syscall3(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3)
{
    int64_t ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "memory", "cc");
    return ret;
}

static int raw_ret32(int64_t value)
{
    return (int)(int32_t)(uint32_t)value;
}

static uint64_t read_rflags(void)
{
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags));
    return flags;
}

static int test_register_abi(void)
{
    static const uint64_t sentinel[12] = {
        0x1111111111111111ULL, 0x2222222222222222ULL,
        0x3333333333333333ULL, 0x4444444444444444ULL,
        0x5555555555555555ULL, 0x6666666666666666ULL,
        0x7777777777777777ULL, 0x8888888888888888ULL,
        0x9999999999999999ULL, 0xAAAAAAAAAAAAAAAAULL,
        0xBBBBBBBBBBBBBBBBULL, 0xCCCCCCCCCCCCCCCCULL,
    };
    unsigned i;
    int pid;

    syscall_probe_regs();
    for (i = 0; i < 12u; i++) {
        if (g_syscall_probe_regs[i] != sentinel[i]) {
            fail("register changed across syscall");
            return 0;
        }
    }
    if ((int)g_syscall_probe_regs[12] <= 0) {
        fail("SYS_GETPID return value");
        return 0;
    }
    pid = delta_getpid();
    if ((int)g_syscall_probe_regs[12] != pid) {
        fail("raw SYS_GETPID differs from wrapper");
        return 0;
    }
    if (g_syscall_probe_sp_before != g_syscall_probe_sp_after) {
        fail("user RSP changed across syscall");
        return 0;
    }
    if ((g_syscall_probe_rflags_before & 0x200ULL) == 0) {
        fail("user IF clear before syscall");
        return 0;
    }
    if ((g_syscall_probe_rflags_after & 0x200ULL) == 0) {
        fail("user IF clear after syscall");
        return 0;
    }
    if ((g_syscall_probe_rflags_after & 0x400ULL) == 0) {
        fail("user DF not restored after syscall");
        return 0;
    }
    return 1;
}

static int test_argument_errors(void)
{
    char buf[64];
    unsigned size = 0;
    int is_dir = 0;
    struct sys_datetime dt;
    struct sys_mouse_info mi;
    struct sys_system_info si;
    struct sys_mmap_args ma;
    uint64_t ro = (uint64_t)(uintptr_t)syscall_probe_regs;
    int len;
    int ret;
    int ok = 1;

    ok &= expect_int("unknown syscall",
                     raw_ret32(raw_syscall0(0x7FFFFFFFULL)), -1);
    ok &= expect_int("SYS_OPEN null path",
                     raw_ret32(raw_syscall1(SYS_OPEN, 0)), -1);
    ok &= expect_int("SYS_OPEN invalid path",
                     raw_ret32(raw_syscall1(SYS_OPEN, 0x1000ULL)), -1);
    ok &= expect_int("SYS_CHDIR null path",
                     raw_ret32(raw_syscall1(SYS_CHDIR, 0)), -1);
    ok &= expect_int("SYS_CHDIR invalid path",
                     raw_ret32(raw_syscall1(SYS_CHDIR, 0x1000ULL)), -1);
    ok &= expect_int("SYS_STAT null path",
                     raw_ret32(raw_syscall3(SYS_STAT, 0,
                                            (uint64_t)(uintptr_t)&size,
                                            (uint64_t)(uintptr_t)&is_dir)), 0);
    ok &= expect_int("SYS_READ_DIR null path",
                     raw_ret32(raw_syscall3(SYS_READ_DIR, 0,
                                            (uint64_t)(uintptr_t)buf, 1u)), -1);
    ok &= expect_int("SYS_READ_DIR null entries",
                     raw_ret32(raw_syscall3(SYS_READ_DIR,
                                            (uint64_t)(uintptr_t)"/", 0, 1u)), -1);
    ok &= expect_int("SYS_READ bad fd",
                     raw_ret32(raw_syscall3(SYS_READ, 999u,
                                            (uint64_t)(uintptr_t)buf, 1u)), -1);
    ok &= expect_int("SYS_READ null buffer",
                     raw_ret32(raw_syscall3(SYS_READ, 999u, 0, 1u)), -1);
    ok &= expect_int("SYS_READ huge count",
                     raw_ret32(raw_syscall3(SYS_READ, 999u,
                                            (uint64_t)(uintptr_t)buf,
                                            0x100000000ULL)), -1);
    ok &= expect_int("SYS_WRITE null buffer",
                     raw_ret32(raw_syscall3(SYS_WRITE, 1u, 0, 1u)), -1);
    ok &= expect_int("SYS_WRITE bad fd",
                     raw_ret32(raw_syscall3(SYS_WRITE, 999u,
                                            (uint64_t)(uintptr_t)buf, 1u)), -1);
    ok &= expect_int("SYS_WRITE huge count",
                     raw_ret32(raw_syscall3(SYS_WRITE, 1u,
                                            (uint64_t)(uintptr_t)buf,
                                            0x100000000ULL)), -1);
    ok &= expect_int("SYS_GET_CWD null buffer",
                     raw_ret32(raw_syscall2(SYS_GET_CWD, 0, 16u)), -1);
    ok &= expect_int("SYS_GET_CWD zero capacity",
                     raw_ret32(raw_syscall2(SYS_GET_CWD,
                                            (uint64_t)(uintptr_t)buf, 0)), -1);
    ok &= expect_int("SYS_GET_CWD huge capacity",
                     raw_ret32(raw_syscall2(SYS_GET_CWD,
                                            (uint64_t)(uintptr_t)buf,
                                            0x100000000ULL)), -1);
    ok &= expect_int("SYS_GET_CWD read-only destination",
                     raw_ret32(raw_syscall2(SYS_GET_CWD, ro, 16u)), -1);
    len = raw_ret32(raw_syscall2(SYS_GET_CWD,
                                 (uint64_t)(uintptr_t)buf,
                                 (uint64_t)sizeof(buf)));
    ok &= expect_int("SYS_GET_CWD valid path", len >= 0 ? 1 : 0, 1);
    if (len >= 0 && len < (int)sizeof(buf))
        ok &= expect_int("SYS_GET_CWD terminator", buf[len] == '\0' ? 1 : 0, 1);

    ok &= expect_int("SYS_GET_CWD_LOCATOR null buffer",
                     raw_ret32(raw_syscall2(SYS_GET_CWD_LOCATOR, 0, 16u)), -1);
    ok &= expect_int("SYS_GET_DATETIME null",
                     raw_ret32(raw_syscall1(SYS_GET_DATETIME, 0)), 0);
    ok &= expect_int("SYS_GET_DATETIME read-only destination",
                     raw_ret32(raw_syscall1(SYS_GET_DATETIME, ro)), 0);
    ret = raw_ret32(raw_syscall1(SYS_GET_DATETIME,
                                 (uint64_t)(uintptr_t)&dt));
    ok &= expect_int("SYS_GET_DATETIME valid", ret, 1);
    if (ret)
        ok &= expect_int("SYS_GET_DATETIME year", dt.year >= 1970 ? 1 : 0, 1);

    ok &= expect_int("SYS_MOUSE_STATE null",
                     raw_ret32(raw_syscall1(SYS_MOUSE_STATE, 0)), -1);
    ok &= expect_int("SYS_MOUSE_STATE read-only destination",
                     raw_ret32(raw_syscall1(SYS_MOUSE_STATE, ro)), -1);
    ok &= expect_int("SYS_MOUSE_STATE valid",
                     raw_ret32(raw_syscall1(SYS_MOUSE_STATE,
                                            (uint64_t)(uintptr_t)&mi)), 1);

    ok &= expect_int("SYS_SYSINFO null",
                     raw_ret32(raw_syscall1(SYS_SYSINFO, 0)), 0);
    ok &= expect_int("SYS_SYSINFO read-only destination",
                     raw_ret32(raw_syscall1(SYS_SYSINFO, ro)), 0);
    ok &= expect_int("SYS_SYSINFO valid",
                     raw_ret32(raw_syscall1(SYS_SYSINFO,
                                            (uint64_t)(uintptr_t)&si)), 1);

    ok &= expect_int("SYS_MMAP null args",
                     raw_ret32(raw_syscall1(SYS_MMAP, 0)), 0);
    ma.addr = 0;
    ma.length = 4096u;
    ma.prot = DELTA_PROT_WRITE | DELTA_PROT_EXEC;
    ma.flags = DELTA_MAP_PRIVATE | DELTA_MAP_ANONYMOUS;
    ma.fd = -1;
    ma.offset = 0;
    ok &= expect_int("SYS_MMAP W+X rejected",
                     raw_ret32(raw_syscall1(SYS_MMAP,
                                            (uint64_t)(uintptr_t)&ma)), 0);
    ma.addr = 0;
    ma.length = 4096u;
    ma.prot = DELTA_PROT_READ | DELTA_PROT_WRITE;
    ma.flags = DELTA_MAP_PRIVATE | DELTA_MAP_ANONYMOUS;
    {
        int64_t map = raw_syscall1(SYS_MMAP, (uint64_t)(uintptr_t)&ma);
        ok &= expect_int("SYS_MMAP anonymous",
                         map > 0 ? 1 : 0, 1);
        if (map > 0) {
            volatile unsigned char *p =
                (volatile unsigned char *)(uintptr_t)map;
            *p = 0x5A;
            ok &= expect_int("SYS_MMAP writable page", *p == 0x5A ? 1 : 0, 1);
            ok &= expect_int("SYS_MUNMAP",
                             raw_ret32(raw_syscall2(SYS_MUNMAP,
                                                    (uint64_t)map, 4096u)), 0);
        }
    }
    ok &= expect_int("SYS_LSEEK bad fd",
                     raw_ret32(raw_syscall3(SYS_LSEEK, 999u, 0, 0)), -1);
    ok &= expect_int("SYS_CLOSE bad fd",
                     raw_ret32(raw_syscall1(SYS_CLOSE, 999u)), -1);
    return ok;
}

static int test_repeated_transitions(void)
{
    int pid = delta_getpid();
    unsigned i;

    if (pid <= 0) {
        fail("getpid before loop");
        return 0;
    }
    for (i = 0; i < 256u; i++) {
        int got = raw_ret32(raw_syscall0(SYS_GETPID));
        int cursor;
        if (got != pid) {
            fail("SYS_GETPID changed in loop");
            return 0;
        }
        cursor = raw_ret32(raw_syscall0(SYS_GET_CURSOR));
        (void)cursor;
        if ((i & 63u) == 63u)
            (void)raw_syscall0(SYS_YIELD);
    }
    if ((read_rflags() & 0x200ULL) == 0) {
        fail("IF clear after transition loop");
        return 0;
    }
    return 1;
}

int delta_main(unsigned drive)
{
    int ok = 1;
    (void)drive;

    ok &= test_register_abi();
    ok &= test_argument_errors();
    ok &= test_repeated_transitions();
    if (!ok) {
        delta_serial_print("SYSCALL_ABI_TEST: FAILED\n");
        return 1;
    }
    delta_serial_print("SYSCALL_ABI_TEST: PASS\n");
    return 0;
}
