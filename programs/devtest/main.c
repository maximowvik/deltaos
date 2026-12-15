/* devtest — проверка устройств и блочных устройств (TODO 1.7.5):
 * /disks, /dev, blockdev_info_t, delta_blockdev_* и delta_device_*. */

#include "libdelta.h"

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

static int str_eq(const char *a, const char *b)
{
    if (!a || !b)
        return a == b;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

int delta_main(unsigned drive)
{
    object_info_t info;
    blockdev_info_t bdi;
    blockdev_info_t *p;
    uint8_t buf[512];
    int fd, i, ok;

    (void)drive;

    check(delta_stat_into("/disks", &info) == 1 &&
          info.type == OBJ_TYPE_DIRECTORY, "stat /disks dir");
    check(delta_stat_into("/disks/sda", &info) == 1 &&
          info.type == OBJ_TYPE_BLOCKDEV, "stat /disks/sda");
    check(delta_stat_into("/disks/sr1", &info) == 1 &&
          info.type == OBJ_TYPE_BLOCKDEV &&
          (info.flags & VFS_OBJ_FLAG_READONLY) != 0,
          "stat /disks/sr1 readonly");
    check(delta_stat_into("/dev/null", &info) == 1 &&
          info.type == OBJ_TYPE_DEVICE, "stat /dev/null");
    check(delta_stat_into("/dev/zero", &info) == 1 &&
          info.type == OBJ_TYPE_DEVICE, "stat /dev/zero");

    /* blockdev API: writable sda */
    fd = delta_blockdev_open("/disks/sda");
    check(fd >= 0, "blockdev open sda");
    if (fd >= 0) {
        memset(&bdi, 0, sizeof(bdi));
        check(delta_blockdev_info_into(fd, &bdi) == 1 &&
              bdi.total_blocks > 0 && bdi.block_size == 512 &&
              bdi.free_blocks == 0, "blockdev info_into sda");
        p = delta_blockdev_info(fd);
        check(p != 0 && p->total_blocks == bdi.total_blocks &&
              p->block_size == 512 && str_eq(p->model, bdi.model),
              "blockdev info pointer sda");
        memset(buf, 0, sizeof(buf));
        check(delta_blockdev_read(fd, buf, 1, 0) == 1,
              "blockdev read sda sector 0");
        check(delta_blockdev_flush(fd) == 0, "blockdev flush sda");
        check(delta_blockdev_close(fd) == 0, "blockdev close sda");
        check(delta_blockdev_close(fd) < 0, "blockdev double close");
    }

    /* blockdev API: read-only ATAPI sr1 */
    fd = delta_blockdev_open("/disks/sr1");
    check(fd >= 0, "blockdev open sr1");
    if (fd >= 0) {
        memset(&bdi, 0, sizeof(bdi));
        check(delta_blockdev_info_into(fd, &bdi) == 1 &&
              bdi.total_blocks > 0 && bdi.block_size == 512,
              "blockdev info sr1");
        check(delta_blockdev_read(fd, buf, 1, 0) == 1,
              "blockdev read sr1 sector 0");
        memset(buf, 0x5A, sizeof(buf));
        check(delta_blockdev_write(fd, buf, 1, 0) < 0,
              "blockdev write sr1 refused");
        check(delta_blockdev_flush(fd) == 0, "blockdev flush sr1");
        check(delta_blockdev_close(fd) == 0, "blockdev close sr1");
    }
    check(delta_blockdev_open("/disks/missing") < 0,
          "blockdev open missing");
    check(delta_blockdev_open("/dev/null") < 0,
          "blockdev open char device refused");

    /* device API: /dev/zero and /dev/null */
    fd = delta_device_open("/dev/zero", SYS_O_RDONLY);
    check(fd >= 0, "device open /dev/zero");
    if (fd >= 0) {
        memset(buf, 0xAA, sizeof(buf));
        check(delta_device_read(fd, buf, 16) == 16, "device read zero");
        ok = 1;
        for (i = 0; i < 16; i++)
            if (buf[i] != 0)
                ok = 0;
        check(ok, "zero bytes are zeros");
        check(delta_device_write(fd, buf, 1) < 0,
              "zero rdonly write refused");
        check(delta_device_close(fd) == 0, "device close zero");
    }

    fd = delta_device_open("/dev/null", SYS_O_RDWR);
    check(fd >= 0, "device open /dev/null");
    if (fd >= 0) {
        check(delta_device_write(fd, "abcd", 4) == 4, "device write null");
        check(delta_device_read(fd, buf, 4) == 0, "device read null EOF");
        check(delta_device_ioctl(fd, DELTA_DEV_IOCTL_FLUSH, 0) == 0,
              "device ioctl flush null");
        check(delta_device_ioctl(fd, 777, 0) < 0,
              "device ioctl unknown");
        check(delta_device_close(fd) == 0, "device close null");
    }

    /* device API: block-backed /disks/sda */
    fd = delta_device_open("/disks/sda", SYS_O_RDONLY);
    check(fd >= 0, "device open sda rdonly");
    if (fd >= 0) {
        check(delta_device_read(fd, buf, 16) == 16, "device read sda");
        memset(&bdi, 0, sizeof(bdi));
        check(delta_device_ioctl(fd, DELTA_DEV_IOCTL_GET_INFO, &bdi) == 0 &&
              bdi.total_blocks > 0 && bdi.block_size == 512,
              "device ioctl get_info sda");
        check(delta_device_write(fd, "x", 1) < 0,
              "device write sda rdonly refused");
        check(delta_device_close(fd) == 0, "device close sda");
    }

    /* device API: read-only ATAPI sr1 */
    check(delta_device_open("/disks/sr1", SYS_O_RDWR) < 0,
          "device open sr1 rdwr refused");
    fd = delta_device_open("/disks/sr1", SYS_O_RDONLY);
    check(fd >= 0, "device open sr1 rdonly");
    if (fd >= 0) {
        check(delta_device_read(fd, buf, 16) == 16,
              "device read sr1 16 bytes");
        check(delta_device_write(fd, "x", 1) < 0,
              "device write sr1 refused");
        check(delta_device_close(fd) == 0, "device close sr1");
    }
    check(delta_device_close(-1) < 0, "device close invalid fd");
    check(delta_device_open("/dev/missing", SYS_O_RDONLY) < 0,
          "device open missing");

    if (fails) {
        say("DEVICE TEST: FAIL\n");
        return 1;
    }
    say("DEVICE TEST: PASS blockdev=1 device=1 disks=1\n");
    return 0;
}
