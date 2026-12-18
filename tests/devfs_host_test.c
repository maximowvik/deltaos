/* Host test for devices/block devices (TODO 1.7.5): devfs /disks and /dev
 * VFS backend, blockdev_info_t, delta_blockdev_* and delta_device_* on a
 * mocked block layer (drive 0 = writable sda, drive 1 = read-only sr0). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "drivers/filesystem/devfs.h"
#include "drivers/filesystem/block.h"
#include "drivers/filesystem/vfs.h"
#include "drivers/filesystem/fs.h"
#include "kernel/syscall.h"

#define SDA_SECTORS 16u
#define CD_SECTORS  8u

static uint8_t sda_disk[SDA_SECTORS * BLOCK_SECTOR_SIZE];
static uint8_t cd_disk[CD_SECTORS * BLOCK_SECTOR_SIZE];
static unsigned checks, failures;

#define CHECK(condition, ...) do { \
    ++checks; \
    if (!(condition)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
    } \
} while (0)

/* --- fs.c stubs required by vfs.c --- */
int fs_stat_detailed(const char *path, fs_stat_info_t *out)
{
    (void)path; (void)out;
    return 0;
}

int fs_list_dir(const char *path, fs_list_cb cb, void *ctx)
{
    (void)path; (void)cb; (void)ctx;
    return 0;
}

int fs_volume_stat(unsigned drive, unsigned slot, fs_volume_stat_t *out)
{
    (void)drive; (void)slot; (void)out;
    return 0;
}

/* --- mocked block layer --- */
int block_present(unsigned drive)
{
    return drive == 0 || drive == 1;
}

int block_kind(unsigned drive)
{
    if (drive == 0)
        return BLOCK_KIND_IDE;
    if (drive == 1)
        return BLOCK_KIND_ATAPI;
    return BLOCK_KIND_NONE;
}

uint32_t block_sector_count(unsigned drive)
{
    if (drive == 0)
        return SDA_SECTORS;
    if (drive == 1)
        return CD_SECTORS;
    return 0;
}

void block_model(unsigned drive, char *buffer, unsigned capacity)
{
    const char *src = drive == 0 ? "MOCK SDA" : drive == 1 ? "MOCK CD" : "";
    unsigned i = 0;
    if (!buffer || capacity == 0)
        return;
    while (src[i] && i + 1 < capacity) {
        buffer[i] = src[i];
        i++;
    }
    buffer[i] = '\0';
}

void block_name(unsigned drive, char *buffer, unsigned capacity)
{
    const char *src = drive == 0 ? "sda" : drive == 1 ? "sr0" : "?";
    unsigned i = 0;
    if (!buffer || capacity == 0)
        return;
    while (src[i] && i + 1 < capacity) {
        buffer[i] = src[i];
        i++;
    }
    buffer[i] = '\0';
}

void block_part_name(unsigned drive, unsigned part, char *buffer,
                     unsigned capacity)
{
    const char *base = drive == 0 ? "sda" : drive == 1 ? "sr0" : "";
    unsigned i = 0, n = 0;
    char digits[12];
    if (!buffer || capacity == 0) return;
    buffer[0] = '\0';
    while (base[i] && i + 1 < capacity) { buffer[i] = base[i]; i++; }
    if (part) {
        while (part) { digits[n++] = (char)('0' + part % 10); part /= 10; }
        while (n && i + 1 < capacity) buffer[i++] = digits[--n];
    }
    buffer[i] = '\0';
}

int block_resolve_name(const char *name, unsigned *drive_out,
                       unsigned *part_out)
{
    const char *p = name;
    unsigned part = 0, digits = 0;
    if (!name || !*name) return 0;
    if (p[0] == '/' && p[1] == 'd' && p[2] == 'e' && p[3] == 'v' && p[4] == '/')
        p += 5;
    if (!(p[0] == 's' && p[1] == 'd' && p[2] == 'a')) return 0;
    p += 3;
    while (*p) {
        if (*p < '0' || *p > '9') return 0;
        part = part * 10u + (unsigned)(*p - '0');
        digits++;
        p++;
    }
    if (digits && !part) return 0;
    if (drive_out) *drive_out = 0;
    if (part_out) *part_out = part;
    return 1;
}

int block_read(unsigned drive, uint32_t lba, void *buffer)
{
    const uint8_t *disk;
    uint32_t sectors;
    if (!buffer)
        return 0;
    if (drive == 0) {
        disk = sda_disk;
        sectors = SDA_SECTORS;
    } else if (drive == 1) {
        disk = cd_disk;
        sectors = CD_SECTORS;
    } else {
        return 0;
    }
    if (lba >= sectors)
        return 0;
    memcpy(buffer, disk + (size_t)lba * BLOCK_SECTOR_SIZE, BLOCK_SECTOR_SIZE);
    return 1;
}

int block_write(unsigned drive, uint32_t lba, const void *buffer)
{
    uint8_t *disk;
    uint32_t sectors;
    if (!buffer || drive == 1) /* ATAPI is read-only */
        return 0;
    if (drive != 0)
        return 0;
    disk = sda_disk;
    sectors = SDA_SECTORS;
    if (lba >= sectors)
        return 0;
    memcpy(disk + (size_t)lba * BLOCK_SECTOR_SIZE, buffer, BLOCK_SECTOR_SIZE);
    return 1;
}

static void fill_pattern(uint8_t *buf, uint32_t n, uint32_t seed, uint32_t mul)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        buf[i] = (uint8_t)(seed + i * mul);
}

typedef struct list_state {
    object_info_t items[8];
    unsigned count;
} list_state_t;

static void list_cb(const object_info_t *info, void *ctx)
{
    list_state_t *st = (list_state_t *)ctx;
    if (st->count < 8)
        st->items[st->count] = *info;
    st->count++;
}

static int list_has(const list_state_t *st, const char *name, uint32_t type)
{
    unsigned i;
    for (i = 0; i < st->count && i < 8; i++)
        if (strcmp(st->items[i].name, name) == 0 &&
            st->items[i].type == type)
            return 1;
    return 0;
}

static int test_vfs_nodes(void)
{
    object_info_t info;
    list_state_t ls;

    CHECK(vfs_mount_count() == 4, "root + /disks + /dev + /dev/input mounted");
    CHECK(vfs_stat("/disks", &info) == 1 &&
          info.type == OBJ_TYPE_DIRECTORY &&
          (info.flags & VFS_OBJ_FLAG_DIRECTORY) != 0, "stat /disks dir");
    CHECK(vfs_is_directory("/disks") == 1, "is_directory /disks");
    CHECK(vfs_stat("/disks/sda", &info) == 1 &&
          info.type == OBJ_TYPE_BLOCKDEV &&
          strcmp(info.name, "sda") == 0 && info.size == 16u * 512u &&
          (info.flags & VFS_OBJ_FLAG_READONLY) == 0 &&
          (info.permissions & VFS_PERM_READ) != 0 &&
          (info.permissions & VFS_PERM_WRITE) != 0, "stat /disks/sda");
    CHECK(vfs_is_blockdev("/disks/sda") == 1, "is_blockdev sda");
    CHECK(vfs_get_type("/disks/sr0") == OBJ_TYPE_BLOCKDEV,
          "get_type sr0 blockdev");
    CHECK(vfs_stat("/disks/sr0", &info) == 1 &&
          info.type == OBJ_TYPE_BLOCKDEV &&
          strcmp(info.name, "sr0") == 0 && info.size == 8u * 512u &&
          (info.flags & VFS_OBJ_FLAG_READONLY) != 0 &&
          (info.permissions & VFS_PERM_WRITE) == 0, "stat /disks/sr0");
    CHECK(vfs_stat("/disks/missing", &info) == 0, "stat missing disk");
    CHECK(vfs_stat("/disks/sd", &info) == 0, "stat bad disk name");

    memset(&ls, 0, sizeof(ls));
    CHECK(vfs_list_dir("/disks", list_cb, &ls) == 1 && ls.count == 2 &&
          list_has(&ls, "sda", OBJ_TYPE_BLOCKDEV) &&
          list_has(&ls, "sr0", OBJ_TYPE_BLOCKDEV), "list /disks");

    CHECK(vfs_stat("/dev", &info) == 1 &&
          info.type == OBJ_TYPE_DIRECTORY, "stat /dev dir");
    CHECK(vfs_stat("/dev/null", &info) == 1 &&
          info.type == OBJ_TYPE_DEVICE &&
          (info.permissions & (VFS_PERM_READ | VFS_PERM_WRITE)) ==
          (VFS_PERM_READ | VFS_PERM_WRITE), "stat /dev/null");
    CHECK(vfs_is_device("/dev/zero") == 1, "is_device /dev/zero");
    memset(&ls, 0, sizeof(ls));
    CHECK(vfs_list_dir("/dev", list_cb, &ls) == 1 && ls.count == 3 &&
          list_has(&ls, "null", OBJ_TYPE_DEVICE) &&
          list_has(&ls, "zero", OBJ_TYPE_DEVICE) &&
          list_has(&ls, "input", OBJ_TYPE_DIRECTORY), "list /dev");
    return 0;
}

static int test_blockdev_api(void)
{
    blockdev_info_t info;
    uint8_t wbuf[1024], rbuf[1024];
    int fd;

    fd = devfs_blockdev_open("/disks/sda");
    CHECK(fd >= 0, "blockdev open sda");
    memset(&info, 0, sizeof(info));
    CHECK(devfs_blockdev_info(fd, &info) == 1 &&
          info.total_blocks == SDA_SECTORS &&
          info.block_size == BLOCK_SECTOR_SIZE &&
          info.free_blocks == 0 &&
          strcmp(info.model, "MOCK SDA") == 0 &&
          info.serial[0] == '\0', "blockdev info sda");
    fill_pattern(wbuf, sizeof(wbuf), 17, 5);
    CHECK(devfs_blockdev_write(fd, wbuf, 2, 2) == 2,
          "blockdev write sda 2 blocks");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(devfs_blockdev_read(fd, rbuf, 2, 2) == 2 &&
          memcmp(rbuf, wbuf, sizeof(wbuf)) == 0,
          "blockdev read sda 2 blocks");
    CHECK(devfs_blockdev_read(fd, rbuf, 1, SDA_SECTORS - 1) == 1,
          "blockdev read last sector");
    CHECK(devfs_blockdev_read(fd, rbuf, 2, SDA_SECTORS - 1) == -1,
          "blockdev read past end rejected");
    CHECK(devfs_blockdev_read(fd, rbuf, 1, SDA_SECTORS) == -1,
          "blockdev read at end rejected");
    CHECK(devfs_blockdev_read(fd, rbuf, 1, (uint64_t)1 << 40) == -1,
          "blockdev huge offset rejected");
    CHECK(devfs_blockdev_flush(fd) == 0, "blockdev flush sda");
    CHECK(devfs_blockdev_close(fd) == 0, "blockdev close sda");
    CHECK(devfs_blockdev_close(fd) == -1, "blockdev double close");
    CHECK(devfs_blockdev_open("/disks/missing") == -1, "blockdev missing");
    CHECK(devfs_blockdev_open("/dev/null") == -1,
          "blockdev open on char device rejected");

    fd = devfs_blockdev_open("/disks/sr0");
    CHECK(fd >= 0, "blockdev open sr0");
    memset(&info, 0, sizeof(info));
    CHECK(devfs_blockdev_info(fd, &info) == 1 &&
          info.total_blocks == CD_SECTORS &&
          info.block_size == BLOCK_SECTOR_SIZE &&
          strcmp(info.model, "MOCK CD") == 0, "blockdev info sr0");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(devfs_blockdev_read(fd, rbuf, 1, 0) == 1 &&
          rbuf[0] == cd_disk[0] && rbuf[511] == cd_disk[511],
          "blockdev read sr0");
    memset(wbuf, 0x5A, sizeof(wbuf));
    CHECK(devfs_blockdev_write(fd, wbuf, 1, 0) == -1,
          "blockdev write sr0 read-only refused");
    CHECK(devfs_blockdev_flush(fd) == 0, "blockdev flush sr0");
    CHECK(devfs_blockdev_close(fd) == 0, "blockdev close sr0");
    return 0;
}

static int test_device_api(void)
{
    blockdev_info_t info;
    uint8_t wbuf[32], rbuf[32];
    int fd, i;
    int fds[16];

    /* block-backed char-style device, sequential read */
    fd = devfs_device_open("/disks/sda", SYS_O_RDONLY);
    CHECK(fd >= 0, "device open sda rdonly");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(devfs_device_read(fd, rbuf, 20) == 20 &&
          rbuf[0] == sda_disk[0] && rbuf[19] == sda_disk[19],
          "device read sda sequential");
    CHECK(devfs_device_read(fd, rbuf, 16) == 16 &&
          rbuf[0] == sda_disk[20], "device read sda advances pos");
    CHECK(devfs_device_write(fd, "x", 1) == -1,
          "device write denied on rdonly open");
    CHECK(devfs_device_ioctl(fd, DELTA_DEV_IOCTL_GET_INFO, &info) == 0 &&
          info.total_blocks == SDA_SECTORS &&
          info.block_size == BLOCK_SECTOR_SIZE, "device ioctl get_info");
    CHECK(devfs_device_ioctl(fd, DELTA_DEV_IOCTL_FLUSH, 0) == 0,
          "device ioctl flush");
    CHECK(devfs_device_ioctl(fd, 999, 0) == -1, "device ioctl unknown");
    CHECK(devfs_device_close(fd) == 0, "device close sda");

    /* device write with RDWR on writable disk */
    fd = devfs_device_open("/disks/sda", SYS_O_RDWR);
    CHECK(fd >= 0, "device open sda rdwr");
    memset(wbuf, 0, sizeof(wbuf));
    for (i = 0; i < 7; i++)
        wbuf[i] = (uint8_t)('A' + i);
    CHECK(devfs_device_write(fd, wbuf, 7) == 7, "device write sda 7 bytes");
    CHECK(devfs_device_close(fd) == 0, "device close sda rdwr");
    fd = devfs_device_open("/disks/sda", SYS_O_RDONLY);
    CHECK(fd >= 0 && devfs_device_read(fd, rbuf, 7) == 7 &&
          memcmp(rbuf, wbuf, 7) == 0, "device read back written bytes");
    CHECK(devfs_device_close(fd) == 0, "device close sda 2");

    /* read-only ATAPI via device API */
    CHECK(devfs_device_open("/disks/sr0", SYS_O_RDWR) == -1,
          "device open sr0 rdwr refused");
    CHECK(devfs_device_open("/disks/sr0", SYS_O_WRONLY) == -1,
          "device open sr0 wronly refused");
    fd = devfs_device_open("/disks/sr0", SYS_O_RDONLY);
    CHECK(fd >= 0, "device open sr0 rdonly");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(devfs_device_read(fd, rbuf, 8) == 8 &&
          memcmp(rbuf, cd_disk, 8) == 0, "device read sr0");
    CHECK(devfs_device_write(fd, "x", 1) == -1,
          "device write sr0 refused");
    CHECK(devfs_device_close(fd) == 0, "device close sr0");

    /* /dev/null and /dev/zero */
    fd = devfs_device_open("/dev/null", SYS_O_RDWR);
    CHECK(fd >= 0, "device open /dev/null");
    CHECK(devfs_device_write(fd, "abcd", 4) == 4, "write /dev/null");
    CHECK(devfs_device_read(fd, rbuf, 4) == 0, "read /dev/null EOF");
    CHECK(devfs_device_ioctl(fd, DELTA_DEV_IOCTL_FLUSH, 0) == 0,
          "ioctl flush /dev/null");
    CHECK(devfs_device_ioctl(fd, DELTA_DEV_IOCTL_GET_INFO, &info) == -1,
          "ioctl get_info on /dev/null fails");
    CHECK(devfs_device_close(fd) == 0, "close /dev/null");

    fd = devfs_device_open("/dev/zero", SYS_O_RDONLY);
    CHECK(fd >= 0, "device open /dev/zero");
    memset(rbuf, 0xAA, sizeof(rbuf));
    CHECK(devfs_device_read(fd, rbuf, 16) == 16 &&
          rbuf[0] == 0 && rbuf[15] == 0, "read /dev/zero");
    CHECK(devfs_device_write(fd, "x", 1) == -1,
          "write /dev/zero rdonly refused");
    CHECK(devfs_device_close(fd) == 0, "close /dev/zero");
    fd = devfs_device_open("/dev/zero", SYS_O_RDWR);
    CHECK(fd >= 0 && devfs_device_write(fd, rbuf, 8) == 8,
          "write /dev/zero rdwr");
    CHECK(devfs_device_close(fd) == 0, "close /dev/zero 2");

    CHECK(devfs_device_open("/dev/missing", SYS_O_RDONLY) == -1,
          "device open missing");
    CHECK(devfs_device_open("/disks/missing", SYS_O_RDONLY) == -1,
          "device open missing disk");

    /* fd table exhaustion and reuse */
    for (i = 0; i < 16; i++) {
        fds[i] = devfs_device_open("/dev/null", SYS_O_RDONLY);
        CHECK(fds[i] >= 0, "slot open %d", i);
    }
    CHECK(devfs_device_open("/dev/null", SYS_O_RDONLY) == -1,
          "17th handle rejected");
    for (i = 0; i < 16; i++)
        CHECK(devfs_device_close(fds[i]) == 0, "slot close %d", i);
    fd = devfs_device_open("/dev/null", SYS_O_RDONLY);
    CHECK(fd >= 0, "slot reuse open");
    CHECK(devfs_device_close(fd) == 0, "slot reuse close");
    return 0;
}

static int test_dynamic_nodes(void)
{
    object_info_t oi;
    blockdev_info_t info;
    uint8_t wbuf[512], rbuf[512];
    int fd, i;

    CHECK(devfs_create_device("/dev/hostzero", DELTA_DEV_ZERO, 0600, 1) == 0,
          "create dynamic device");
    CHECK(vfs_stat("/dev/hostzero", &oi) == 1 &&
          oi.type == OBJ_TYPE_DEVICE, "dynamic device stat");
    CHECK(devfs_create_device("/dev/hostzero", DELTA_DEV_ZERO, 0600, 1) == -1,
          "duplicate dynamic device rejected");
    CHECK(devfs_create_device("/dev/hostbad", 99, 0600, 0) == -1,
          "unknown dynamic device id rejected");
    fd = devfs_device_open("/dev/hostzero", SYS_O_RDONLY);
    CHECK(fd >= 0, "open dynamic device");
    CHECK(devfs_driver_busy(1) == 1, "dynamic device marks driver busy");
    memset(rbuf, 0xAA, sizeof(rbuf));
    CHECK(devfs_device_read(fd, rbuf, 8) == 8 && rbuf[0] == 0 && rbuf[7] == 0,
          "dynamic zero device read");
    CHECK(devfs_device_close(fd) == 0, "close dynamic device");
    CHECK(devfs_driver_busy(1) == 0, "dynamic device busy clears after close");
    CHECK(devfs_remove_driver_nodes(1) == 0, "remove dynamic device node");
    CHECK(vfs_stat("/dev/hostzero", &oi) == 0, "dynamic device removed");

    CHECK(devfs_create_blockdev("/disks/hostram", 4, 0600, 2) == 0,
          "create dynamic blockdev");
    CHECK(vfs_stat("/disks/hostram", &oi) == 1 &&
          oi.type == OBJ_TYPE_BLOCKDEV && oi.size == 4u * 512u,
          "dynamic blockdev stat");
    CHECK(devfs_create_blockdev("/disks/hostram", 4, 0600, 2) == -1,
          "duplicate dynamic blockdev rejected");
    CHECK(devfs_create_blockdev("/disks/hostbig",
                                DELTA_BLOCKDEV_RAM_MAX_SECTORS + 1,
                                0600, 0) == -1,
          "dynamic blockdev oversize rejected");
    fd = devfs_blockdev_open("/disks/hostram");
    CHECK(fd >= 0, "open dynamic blockdev");
    CHECK(devfs_driver_busy(2) == 1, "dynamic blockdev marks driver busy");
    memset(&info, 0, sizeof(info));
    CHECK(devfs_blockdev_info(fd, &info) == 1 && info.total_blocks == 4 &&
          info.block_size == 512, "dynamic blockdev info");
    for (i = 0; i < 512; i++)
        wbuf[i] = (uint8_t)(i ^ 0x3C);
    CHECK(devfs_blockdev_write(fd, wbuf, 1, 1) == 1,
          "dynamic blockdev write");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(devfs_blockdev_read(fd, rbuf, 1, 1) == 1 &&
          memcmp(wbuf, rbuf, 512) == 0, "dynamic blockdev read back");
    CHECK(devfs_remove_driver_nodes(2) == -1,
          "cannot remove open dynamic blockdev");
    CHECK(devfs_blockdev_close(fd) == 0, "close dynamic blockdev");
    CHECK(devfs_driver_busy(2) == 0, "dynamic blockdev busy clears");
    CHECK(devfs_remove_driver_nodes(2) == 0, "remove dynamic blockdev node");
    CHECK(vfs_stat("/disks/hostram", &oi) == 0, "dynamic blockdev removed");
    return 0;
}

int main(void)
{
    fill_pattern(sda_disk, sizeof(sda_disk), 3, 7);
    fill_pattern(cd_disk, sizeof(cd_disk), 5, 11);
    vfs_init();
    devfs_init();
    test_vfs_nodes();
    test_blockdev_api();
    test_device_api();
    test_dynamic_nodes();
    if (failures) {
        fprintf(stderr, "%u checks, %u failures\n", checks, failures);
        return 1;
    }
    printf("PASS: devfs /disks, /dev, blockdev_info_t and device/blockdev APIs (%u checks)\n",
           checks);
    return 0;
}
