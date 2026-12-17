/* posixtest — проверка POSIX-совместимого слоя (TODO 1.8.1):
 * open/close/read/write/lseek, fork/execv/waitpid/exit, mmap/munmap,
 * ioctl. Запуск: cd /programs/debug && ./posixtest.elf. */

#include "libdelta.h"
#include "posix.h"
#include "testfs.h"

static int fails;

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static void check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
}

static void zero_bytes(void *p, unsigned n)
{
    unsigned char *b = (unsigned char *)p;
    while (n--)
        *b++ = 0;
}

static int bytes_eq(const char *a, const char *b, unsigned n)
{
    while (n--) {
        if (*a++ != *b++)
            return 0;
    }
    return 1;
}

int delta_main(unsigned drive)
{
    char buf[32];
    struct sys_winsize ws;
    int fd, n, avail, status = 0;
    pid_t pid, waited;
    char *anon;
    char *filemap;
    unsigned size = 0;
    int is_dir = 0;
    static const char sample[] = "HELLO-MAP";
    char work[32], tmp_path[64], map_path[64];
    int have_work;

    (void)drive;

    have_work = testfs_find_writable(work, sizeof(work));
    if (have_work) {
        testfs_join(tmp_path, sizeof(tmp_path), work, "posixtest.tmp");
        testfs_join(map_path, sizeof(map_path), work, "posixtest.map");
    } else {
        say("NOTE: read-only media: file write/mapping checks skipped\n");
    }

    if (have_work) {
    /* open/close/read/write/lseek and POSIX flags */
    fd = open(tmp_path, O_CREAT | O_RDWR | O_TRUNC, 0600);
    check(fd >= 3, "open O_CREAT|O_RDWR|O_TRUNC");
    if (fd >= 3) {
        check(write(fd, "alpha", 5) == 5, "write file");
        check(lseek(fd, 0, SYS_SEEK_SET) == 0, "lseek SET");
        zero_bytes(buf, sizeof(buf));
        n = read(fd, buf, 5);
        check(n == 5 && bytes_eq(buf, "alpha", 5), "read file");
        check(lseek(fd, 0, SYS_SEEK_END) == 5, "lseek END");
        check(close(fd) == 0, "close file");
    }

    check(open(tmp_path, O_CREAT | O_EXCL | O_WRONLY, 0600) == -1,
          "O_CREAT|O_EXCL existing fails");

    fd = open(tmp_path, O_RDWR | O_APPEND);
    check(fd >= 3, "open O_APPEND");
    if (fd >= 3) {
        check(lseek(fd, 0, SYS_SEEK_SET) == 0, "append lseek reset");
        check(write(fd, "!", 1) == 1, "write O_APPEND");
        check(close(fd) == 0, "close append");
    }

    fd = open(tmp_path, O_RDONLY);
    check(fd >= 3, "open O_RDONLY");
    if (fd >= 3) {
        avail = 0;
        check(ioctl(fd, FIONREAD, &avail) == 0 && avail == 6,
              "ioctl FIONREAD");
        zero_bytes(buf, sizeof(buf));
        n = read(fd, buf, 6);
        check(n == 6 && bytes_eq(buf, "alpha!", 6), "read appended file");
        check(close(fd) == 0, "close readonly");
    }

    fd = open(tmp_path, O_WRONLY | O_TRUNC);
    check(fd >= 3, "open O_TRUNC");
    if (fd >= 3) {
        check(close(fd) == 0, "close truncated");
        check(fs_stat(tmp_path, &size, &is_dir) == 1 &&
              size == 0 && !is_dir, "O_TRUNC empties file");
    }
    }

    /* ioctl on the console descriptor */
    zero_bytes(&ws, sizeof(ws));
    check(ioctl(1, TIOCGWINSZ, &ws) == 0 &&
          ws.ws_row > 0 && ws.ws_col > 0, "ioctl TIOCGWINSZ stdout");

    /* anonymous read/write mapping, page zeroing and partial munmap */
    anon = (char *)mmap(0, 8192, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    check(anon != MAP_FAILED, "mmap anonymous");
    if (anon != MAP_FAILED) {
        check(anon[0] == 0 && anon[4095] == 0 && anon[4096] == 0,
              "anon mapping zeroed");
        anon[0] = 'A';
        anon[4096] = 'B';
        check(anon[0] == 'A' && anon[4096] == 'B', "anon mapping rw");
        check(munmap(anon + 4096, 4096) == 0, "munmap partial tail");
        check(anon[0] == 'A', "mapping prefix survives partial munmap");
        check(munmap(anon, 4096) == 0, "munmap remaining prefix");
        check(munmap(anon, 4096) == -1, "double munmap fails");
    }
    check(mmap(0, 4096, PROT_READ | PROT_WRITE,
               MAP_SHARED | MAP_ANONYMOUS, -1, 0) == MAP_FAILED,
          "MAP_SHARED rejected");
    check(mmap(0, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) ==
          MAP_FAILED, "PROT_NONE rejected");

    /* read-only private file mapping */
    if (have_work) {
    fd = open(map_path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    check(fd >= 3, "open map source");
    if (fd >= 3) {
        check(write(fd, sample, 9) == 9, "write map source");
        check(close(fd) == 0, "close map source");
        fd = open(map_path, O_RDONLY);
        check(fd >= 3, "open map readonly");
        if (fd >= 3) {
            filemap = (char *)mmap(0, 8192, PROT_READ, MAP_PRIVATE, fd, 0);
            check(filemap != MAP_FAILED, "mmap private file");
            if (filemap != MAP_FAILED) {
                check(bytes_eq(filemap, sample, 9), "file mapping content");
                check(filemap[4096] == 0, "file mapping tail zeroed");
                check(munmap(filemap, 8192) == 0, "munmap file mapping");
            }
            check(mmap(0, 4096, PROT_READ, MAP_PRIVATE, fd, 1) == MAP_FAILED,
                  "unaligned file mmap offset rejected");
            check(close(fd) == 0, "close map readonly");
        }
    }
    check(fs_unlink(map_path) == 1, "unlink map source");
    }

    /* device descriptor fallback for ioctl (devfs reserves fd >= 3) */
    fd = delta_device_open("/dev/null", SYS_O_RDWR);
    check(fd >= 3, "device open /dev/null");
    if (fd >= 3) {
        check(ioctl(fd, DELTA_DEV_IOCTL_FLUSH, 0) == 0,
              "ioctl device flush");
        check(delta_device_close(fd) == 0, "device close /dev/null");
    }

    /* fork/waitpid/exit and private mmap inheritance */
    anon = (char *)mmap(0, 4096, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    check(anon != MAP_FAILED, "mmap before fork");
    if (anon != MAP_FAILED) {
        anon[0] = 'P';
        anon[1] = 'P';
        pid = fork();
        if (pid == 0) {
            if (anon[0] != 'P')
                _exit(99);
            anon[1] = 'C';
            _exit(7);
        }
        check(pid > 0, "fork child");
        if (pid > 0) {
            waited = waitpid(pid, &status, 0);
            check(waited == pid && status == 7, "waitpid child exit status");
            check(anon[0] == 'P' && anon[1] == 'P',
                  "child writes isolated from parent mmap");
        }
        check(munmap(anon, 4096) == 0, "munmap after fork");
    }

    /* execv failure leaves the caller alive; execv success replaces it */
    check(execv("posixtest-missing.elf", 0) < 0, "execv missing fails");
    pid = fork();
    if (pid == 0) {
        delta_set_prog_args("--execchild");
        if (execv("/programs/debug/testmenu.elf", 0) < 0) {
            say("FAIL: execv self testmenu returned error\n");
            _exit(77);
        }
        _exit(78);
    }
    check(pid > 0, "fork for execv");
    if (pid > 0) {
        status = 0;
        waited = waitpid(pid, &status, 0);
        check(waited == pid && status == 42, "execv child exit status");
    }

    /* POSIX close on console is a no-op success */
    check(close(1) == 0, "close stdout no-op");

    if (have_work)
        check(fs_unlink(tmp_path) == 1, "unlink temp file");

    if (fails) {
        say("POSIX TEST: FAIL\n");
        return 1;
    }
    say("POSIX TEST: PASS\n");
    return 0;
}
