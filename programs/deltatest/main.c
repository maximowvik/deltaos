/* deltatest — проверка DeltaOS-специфичных вызовов (TODO 1.8.2):
 * delta_yield, delta_spawn, delta_ipc_send/recv, delta_create_*,
 * delta_driver_load/unload. Запуск: cd /programs/debug && ./deltatest.elf */

#include "libdelta.h"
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

static int bytes_eq(const char *a, const char *b, unsigned n)
{
    while (n--) {
        if (*a++ != *b++)
            return 0;
    }
    return 1;
}

static void zero_bytes(void *p, unsigned n)
{
    unsigned char *b = (unsigned char *)p;
    while (n--)
        *b++ = 0;
}

int delta_main(unsigned drive)
{
    object_info_t info;
    blockdev_info_t bdi;
    char buf[32];
    uint8_t sec[512];
    int fd, n, status = 0, i;
    unsigned fsize = 0;
    int is_dir = 0;
    int pid, did;
    char work[32], path_file[64], path_dir[64];
    int have_work;

    delta_yield();

    /* delta_spawn: дочерний экземпляр testmenu получает ppid родителя и код возврата */
    delta_set_prog_args("--execchild");
    pid = delta_spawn("/programs/debug/testmenu.elf", drive);
    check(pid > 0, "delta_spawn execchild");
    if (pid > 0) {
        status = 0;
        check(delta_wait(pid, &status) == pid && status == 42,
              "delta_spawn child exit status");
    }

    /* delta_ipc_send: дочерний экземпляр шлёт сообщение родителю */
    delta_set_prog_args("--msgchild");
    pid = delta_spawn("/programs/debug/testmenu.elf", drive);
    check(pid > 0, "delta_spawn msgchild");
    if (pid > 0) {
        status = 0;
        check(delta_wait(pid, &status) == pid && status == 23,
              "msgchild exit status");
    }
    delta_set_prog_args("");
    zero_bytes(buf, sizeof(buf));
    n = delta_ipc_recv(7, buf, sizeof(buf));
    check(n == 12 && bytes_eq(buf, "hello-parent", 12),
          "delta_ipc_send/recv payload");
    check(delta_ipc_recv(7, buf, sizeof(buf)) < 0, "mailbox empty after recv");
    check(delta_ipc_send(999, 1, "x", 1) < 0, "ipc send unknown pid fails");

    /* delta_create_file / delta_create_directory */
    have_work = testfs_find_writable(work, sizeof(work));
    if (have_work) {
        testfs_join(path_file, sizeof(path_file), work, "dt_file");
        testfs_join(path_dir, sizeof(path_dir), work, "dt_dir");
        fs_unlink(path_file);
        fs_unlink(path_dir);
        check(delta_create_file(path_file, 0600) == 0, "create file");
        check(fs_stat(path_file, &fsize, &is_dir) == 1 && !is_dir,
              "created file stat");
        check(delta_create_file(path_file, 0600) < 0,
              "create file duplicate fails");
        check(fs_unlink(path_file) == 1, "unlink created file");
        check(delta_create_directory(path_dir, 0700) == 0, "create directory");
        check(fs_stat(path_dir, &fsize, &is_dir) == 1 && is_dir,
              "created dir stat");
        check(delta_create_directory(path_dir, 0700) < 0,
              "create directory duplicate fails");
        check(fs_unlink(path_dir) == 1, "remove created directory");
    } else {
        say("NOTE: read-only media: file/dir checks skipped\n");
    }

    /* delta_create_device: динамический /dev-узел */
    check(delta_create_device("/dev/dtdev", DELTA_DEV_ZERO, 0600) == 0,
          "create device");
    check(delta_stat_into("/dev/dtdev", &info) == 1 &&
          info.type == OBJ_TYPE_DEVICE, "created device stat");
    check(delta_create_device("/dev/dtdev", DELTA_DEV_ZERO, 0600) < 0,
          "create device duplicate fails");
    check(delta_create_device("dt_bad", DELTA_DEV_ZERO, 0600) < 0,
          "create device bad path fails");
    fd = delta_device_open("/dev/dtdev", SYS_O_RDONLY);
    check(fd >= 3, "open created device");
    if (fd >= 3) {
        zero_bytes(buf, sizeof(buf));
        check(delta_device_read(fd, buf, 8) == 8 && buf[0] == 0 &&
              buf[7] == 0, "read created zero device");
        check(delta_device_close(fd) == 0, "close created device");
    }

    /* delta_create_blockdev: RAM-блочное устройство на 4 сектора */
    check(delta_create_blockdev("/disks/dtram", 4, 0600) == 0,
          "create blockdev");
    check(delta_stat_into("/disks/dtram", &info) == 1 &&
          info.type == OBJ_TYPE_BLOCKDEV && info.size == 4 * 512,
          "created blockdev stat");
    check(delta_create_blockdev("/disks/dtram", 4, 0600) < 0,
          "create blockdev duplicate fails");
    check(delta_create_blockdev("/disks/dtsize", 99, 0600) < 0,
          "create blockdev oversize fails");
    fd = delta_blockdev_open("/disks/dtram");
    check(fd >= 3, "open created blockdev");
    if (fd >= 3) {
        zero_bytes(&bdi, sizeof(bdi));
        check(delta_blockdev_info_into(fd, &bdi) == 1 &&
              bdi.total_blocks == 4 && bdi.block_size == 512,
              "created blockdev info");
        for (i = 0; i < 512; i++)
            sec[i] = (uint8_t)(i ^ 0x5A);
        check(delta_blockdev_write(fd, sec, 1, 1) == 1,
              "created blockdev write");
        zero_bytes(sec, sizeof(sec));
        check(delta_blockdev_read(fd, sec, 1, 1) == 1 &&
              sec[0] == (uint8_t)(0 ^ 0x5A) &&
              sec[511] == (uint8_t)((511 ^ 0x5A) & 0xFF),
              "created blockdev read back");
        check(delta_blockdev_close(fd) == 0, "close created blockdev");
    }

    /* delta_driver_load/unload: ramdisk */
    did = delta_driver_load("ramdisk");
    check(did > 0, "load ramdisk driver");
    check(delta_driver_load("/drivers/ramdisk.drv") < 0,
          "double load ramdisk fails");
    check(delta_stat_into("/disks/ram0", &info) == 1 &&
          info.type == OBJ_TYPE_BLOCKDEV && info.size == 8 * 512,
          "ramdisk node created");
    fd = delta_blockdev_open("/disks/ram0");
    check(fd >= 3, "open driver ramdisk");
    check(delta_driver_unload(did) < 0, "unload busy ramdisk fails");
    if (fd >= 3) {
        zero_bytes(&bdi, sizeof(bdi));
        check(delta_blockdev_info_into(fd, &bdi) == 1 &&
              bdi.total_blocks == 8, "driver ramdisk info");
        check(delta_blockdev_close(fd) == 0, "close driver ramdisk");
    }
    check(delta_driver_unload(did) == 0, "unload ramdisk");
    check(delta_stat_into("/disks/ram0", &info) == 0,
          "ramdisk node removed");
    check(delta_driver_unload(did) < 0, "double unload ramdisk fails");
    did = delta_driver_load("/drivers/ramdisk.drv");
    check(did > 0, "reload ramdisk by path");
    if (did > 0)
        check(delta_driver_unload(did) == 0, "unload reloaded ramdisk");

    /* delta_driver_load/unload: nullchar */
    did = delta_driver_load("nullchar");
    check(did > 0, "load nullchar driver");
    check(delta_stat_into("/dev/drvnull", &info) == 1 &&
          info.type == OBJ_TYPE_DEVICE, "nullchar node created");
    fd = delta_device_open("/dev/drvnull", SYS_O_RDWR);
    check(fd >= 3, "open nullchar driver node");
    check(delta_driver_unload(did) < 0, "unload busy nullchar fails");
    if (fd >= 3) {
        check(delta_device_write(fd, "abc", 3) == 3, "write nullchar");
        check(delta_device_read(fd, buf, 4) == 0, "read nullchar EOF");
        check(delta_device_close(fd) == 0, "close nullchar");
    }
    check(delta_driver_unload(did) == 0, "unload nullchar");
    check(delta_stat_into("/dev/drvnull", &info) == 0,
          "nullchar node removed");

    if (fails) {
        say("DELTA TEST: FAIL\n");
        return 1;
    }
    say("DELTA TEST: PASS spawn=2 ipc=1 create=4 driver=2\n");
    return 0;
}
