/* syscalltest — проверка стандартных системных вызовов (TODO 1.2.4).
 * Запуск из shell: cd /programs && ./syscalltest.elf
 * Печатает SYSCALL TEST: PASS или FAIL и возвращает код ошибки. */

#include "libdelta.h"

static unsigned slen(const char *s)
{
    unsigned n = 0;
    while (s[n]) ++n;
    return n;
}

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

int delta_main(unsigned drive)
{
    char buf[8];
    unsigned size = 0;
    int is_dir = 0;
    int fd;
    int n;
    void *p;
    void *q;
    struct sys_datetime dt;

    (void)drive;

    int my_pid = delta_getpid();
    check(my_pid >= 2, "getpid");
    check(delta_getppid() == 1, "getppid");
    check(delta_getpgid(0) == 1, "getpgid");
    check(delta_setpgid(0, 0) == 0 && delta_getpgid(0) == my_pid, "setpgid");
    check(delta_time() > 0, "get_time");
    check(delta_datetime(&dt) == 1 && dt.year >= 2000, "get_datetime");

    p = delta_alloc(64);
    check(p != NULL, "mem_alloc");
    if (p) {
        ((char *)p)[0] = 'A';
        q = delta_realloc(p, 200);
        check(q != NULL, "mem_realloc");
        if (q) {
            check(((char *)q)[0] == 'A', "realloc keeps data");
            delta_free(q);
        } else {
            delta_free(p);
        }
    }

    fd = fs_open("syscalltest.tmp", SYS_O_CREAT | SYS_O_RDWR | SYS_O_TRUNC);
    check(fd >= 3, "open create");
    if (fd >= 3) {
        n = fs_write(fd, "hello", 5);
        check(n == 5, "write");
        check(fs_seek(fd, 0, SYS_SEEK_SET) == 0, "seek");
        n = fs_read(fd, buf, 5);
        check(n == 5 && buf[0] == 'h' && buf[4] == 'o', "read");
        check(fs_close(fd) == 0, "close");
    }

    check(fs_stat("syscalltest.tmp", &size, &is_dir) == 1 &&
          size == 5 && !is_dir, "stat size");
    check(fs_rename("syscalltest.tmp", "syscalltest2.tmp") == 1, "rename");
    check(fs_stat("syscalltest2.tmp", &size, &is_dir) == 1, "stat renamed");
    check(fs_unlink("syscalltest2.tmp") == 1, "unlink");
    check(fs_stat("syscalltest2.tmp", &size, &is_dir) == 0, "stat after unlink");

    check(fs_mkdir("syscalltest.dir") == 1, "mkdir");
    check(fs_stat("syscalltest.dir", &size, &is_dir) == 1 && is_dir, "stat dir");
    check(fs_unlink("syscalltest.dir") == 1, "rmdir");

    delta_sleep(20);
    delta_yield();

    if (fails) {
        say("SYSCALL TEST: FAIL\n");
        return 1;
    }
    say("SYSCALL TEST: PASS\n");
    return 0;
}
