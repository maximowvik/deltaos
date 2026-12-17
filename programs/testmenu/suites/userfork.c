/* userfork — проверка изоляции адресных пространств, fork/exec/wait.
 * Запуск из shell: cd /programs/debug && ./testmenu.elf userfork
 * Печатает USERFORK TEST: PASS или FAIL. */

#include "libdelta.h"

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static int fails;

static void check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
}

static volatile int shared_value = 7;

int delta_main(unsigned drive)
{
    int pid;
    int status = 0;

    (void)drive;
    check(delta_getpid() >= 2, "parent pid");
    check(delta_getppid() > 0, "parent ppid");
    check(shared_value == 7, "initial shared value");

    /* Child changes the global in its private address space. */
    pid = delta_fork();
    if (pid == 0) {
        shared_value = 99;
        return 42;
    }
    check(pid > 0, "fork child1");
    if (pid > 0) {
        int r = delta_wait(pid, &status);
        check(r == pid, "wait child1");
        check(status == 42, "child1 exit status");
        check(shared_value == 7, "parent global isolated after fork");
    }

    /* Child execs the unified test program in execchild mode. */
    pid = delta_fork();
    if (pid == 0) {
        delta_set_prog_args("--execchild");
        int e = delta_exec("/programs/debug/testmenu.elf");
        return e < 0 ? 77 : 78; /* unreachable on successful exec */
    }
    check(pid > 0, "fork child2");
    if (pid > 0) {
        status = 0;
        int r = delta_wait(pid, &status);
        check(r == pid, "wait child2");
        check(status == 42, "exec child exit status");
    }
    check(shared_value == 7, "parent global isolated after exec");

    if (fails) {
        say("USERFORK TEST: FAIL\n");
        return 1;
    }
    say("USERFORK TEST: PASS\n");
    return 0;
}
