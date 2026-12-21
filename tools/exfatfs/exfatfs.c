/* tools/exfatfs/exfatfs.c — host-утилита для exFAT-образов DeltaOS.
 *
 * Команды (смещение и размер — в байтах внутри файла-образа):
 *   exfatfs mkfs  <img> <offset> <size> [bootcode.bin]
 *   exfatfs put   <img> <offset> <src> <guest_path>
 *   exfatfs mkdir <img> <offset> <guest_path>
 *   exfatfs rmrf  <img> <offset> <guest_path>
 *   exfatfs ls    <img> <offset> <guest_path>
 *
 * Размер тома для mount/put определяется по размеру файла минус offset.
 * mkfs принимает явный размер раздела, чтобы образ мог быть создан заранее.
 */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "ff.h"
#include "diskio.h"

static int g_fd = -1;
static uint64_t g_offset;
static uint64_t g_sectors;
static uint32_t g_sector_size = 512;

static int host_open(const char *path, int writable, int create)
{
    int flags = writable ? O_RDWR : O_RDONLY;
    if (create)
        flags |= O_CREAT;
    if (create && writable)
        flags |= O_TRUNC;
    g_fd = open(path, flags, 0644);
    if (g_fd < 0) {
        fprintf(stderr, "exfatfs: open %s: %s\n", path, strerror(errno));
        return -1;
    }
    return 0;
}

static int host_size(uint64_t *size_out)
{
    struct stat st;
    if (fstat(g_fd, &st) != 0)
        return -1;
    *size_out = (uint64_t)st.st_size;
    return 0;
}

static int host_set_volume(const char *image, uint64_t offset, int create)
{
    uint64_t size = 0;
    if (host_open(image, 1, create) != 0)
        return -1;
    if (host_size(&size) != 0 || size <= offset) {
        fprintf(stderr, "exfatfs: image too small for offset %llu\n",
                (unsigned long long)offset);
        return -1;
    }
    g_offset = offset;
    g_sectors = (size - offset) / 512u;
    return 0;
}

static void host_close(void)
{
    if (g_fd >= 0)
        close(g_fd);
    g_fd = -1;
}

static int read_at(uint64_t off, void *buf, size_t len)
{
    uint8_t *p = (uint8_t *)buf;
    while (len) {
        ssize_t n = pread(g_fd, p, len, (off_t)(g_offset + off));
        if (n <= 0)
            return -1;
        p += n;
        off += (uint64_t)n;
        len -= (size_t)n;
    }
    return 0;
}

static int write_at(uint64_t off, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    while (len) {
        ssize_t n = pwrite(g_fd, p, len, (off_t)(g_offset + off));
        if (n <= 0)
            return -1;
        p += n;
        off += (uint64_t)n;
        len -= (size_t)n;
    }
    return 0;
}

DSTATUS disk_status(BYTE pdrv)
{
    return pdrv == 0 ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    return pdrv == 0 ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || !buff)
        return RES_PARERR;
    if ((uint64_t)sector + count > g_sectors)
        return RES_PARERR;
    if (read_at((uint64_t)sector * g_sector_size, buff,
                (size_t)count * g_sector_size) != 0)
        return RES_ERROR;
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || !buff)
        return RES_PARERR;
    if ((uint64_t)sector + count > g_sectors)
        return RES_PARERR;
    if (write_at((uint64_t)sector * g_sector_size, buff,
                 (size_t)count * g_sector_size) != 0)
        return RES_ERROR;
    return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv != 0)
        return RES_PARERR;
    switch (cmd) {
    case CTRL_SYNC:
        return fsync(g_fd) == 0 ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = (LBA_t)g_sectors;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buff = (WORD)g_sector_size;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buff = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

DWORD get_fattime(void)
{
    /* 2026-12-21 12:00:00 */
    return ((DWORD)(2026 - 1980) << 25) | ((DWORD)12 << 21) |
           ((DWORD)21 << 16) | ((DWORD)12 << 11);
}

static uint32_t exfat_checksum(const uint8_t *data, size_t len)
{
    uint32_t sum = 0;
    size_t i;
    for (i = 0; i < len; i++) {
        if (i == 106 || i == 107 || i == 112)
            continue;
        sum = ((sum & 1u) ? 0x80000000u : 0u) + (sum >> 1) + data[i];
    }
    return sum;
}

static int patch_boot_region(const char *bootcode_path)
{
    uint8_t sector[512];
    uint8_t boot[11 * 512];
    uint8_t csum_sector[512];
    uint32_t sum;
    FILE *f;
    size_t got;
    unsigned i;

    if (read_at(0, boot, 11 * 512) != 0)
        return -1;
    if (memcmp(boot + 3, "EXFAT   ", 8) != 0) {
        fprintf(stderr, "exfatfs: mkfs produced non-exFAT boot sector\n");
        return -1;
    }
    if (bootcode_path) {
        memset(boot + 120, 0, 390);
        f = fopen(bootcode_path, "rb");
        if (!f) {
            fprintf(stderr, "exfatfs: open bootcode %s: %s\n",
                    bootcode_path, strerror(errno));
            return -1;
        }
        got = fread(boot + 120, 1, 390, f);
        fclose(f);
        if (got == 0) {
            fprintf(stderr, "exfatfs: empty bootcode %s\n", bootcode_path);
            return -1;
        }
    }
    /* exFAT boot sector signature */
    boot[510] = 0x55;
    boot[511] = 0xAA;
    if (write_at(0, boot, 11 * 512) != 0)
        return -1;
    sum = exfat_checksum(boot, 11 * 512);
    for (i = 0; i < 512 / 4; i++) {
        csum_sector[i * 4 + 0] = (uint8_t)(sum & 0xFF);
        csum_sector[i * 4 + 1] = (uint8_t)((sum >> 8) & 0xFF);
        csum_sector[i * 4 + 2] = (uint8_t)((sum >> 16) & 0xFF);
        csum_sector[i * 4 + 3] = (uint8_t)((sum >> 24) & 0xFF);
    }
    if (write_at(11 * 512, csum_sector, 512) != 0)
        return -1;
    /* Backup boot region: sectors 12..23 are copies of 0..11. */
    if (write_at(12 * 512, boot, 11 * 512) != 0 ||
        write_at(23 * 512, csum_sector, 512) != 0)
        return -1;
    if (read_at(0, sector, 512) != 0 || sector[510] != 0x55)
        return -1;
    return 0;
}

static int fs_mount(void)
{
    static FATFS fs;
    FRESULT r = f_mount(&fs, "0:", 1);
    if (r != FR_OK) {
        fprintf(stderr, "exfatfs: mount failed (%d)\n", (int)r);
        return -1;
    }
    return 0;
}

static void fs_unmount(void)
{
    (void)f_mount(NULL, "0:", 0);
}

static void guest_to_fat(const char *guest, char *out, size_t cap)
{
    size_t i = 0;
    out[i++] = '0';
    out[i++] = ':';
    if (!guest || guest[0] != '/')
        out[i++] = '/';
    while (guest && *guest && i + 1 < cap)
        out[i++] = *guest++;
    out[i] = '\0';
}

static int ensure_parents(const char *guest_path)
{
    char tmp[512];
    char fat[600];
    size_t len, i;
    if (!guest_path || !guest_path[0])
        return -1;
    len = strlen(guest_path);
    if (len >= sizeof(tmp))
        return -1;
    memcpy(tmp, guest_path, len + 1);
    for (i = 1; i < len; i++) {
        if (tmp[i] != '/')
            continue;
        tmp[i] = '\0';
        if (tmp[0] && tmp[1]) {
            guest_to_fat(tmp, fat, sizeof(fat));
            FRESULT r = f_mkdir(fat);
            if (r != FR_OK && r != FR_EXIST) {
                fprintf(stderr, "exfatfs: mkdir %s failed (%d)\n", fat, (int)r);
                return -1;
            }
        }
        tmp[i] = '/';
    }
    return 0;
}

static int cmd_mkfs(int argc, char **argv)
{
    uint64_t offset, size;
    MKFS_PARM opt;
    DWORD work[512];
    FRESULT r;
    const char *bootcode = argc > 5 ? argv[5] : NULL;
    uint64_t file_size;

    if (argc < 5) {
        fprintf(stderr, "usage: exfatfs mkfs <img> <offset> <size> [bootcode]\n");
        return 2;
    }
    offset = strtoull(argv[3], NULL, 0);
    size = strtoull(argv[4], NULL, 0);
    if (size < 1024 * 1024 || (size % 512) != 0) {
        fprintf(stderr, "exfatfs: invalid volume size\n");
        return 2;
    }
    if (host_open(argv[2], 1, 0) != 0)
        return 1;
    if (host_size(&file_size) != 0 || file_size < offset + size) {
        if (ftruncate(g_fd, (off_t)(offset + size)) != 0) {
            fprintf(stderr, "exfatfs: cannot size image: %s\n", strerror(errno));
            host_close();
            return 1;
        }
    }
    g_offset = offset;
    g_sectors = size / 512u;
    memset(&opt, 0, sizeof(opt));
    opt.fmt = FM_EXFAT | FM_SFD;
    opt.n_fat = 1;
    r = f_mkfs("0:", &opt, work, sizeof(work));
    if (r != FR_OK) {
        fprintf(stderr, "exfatfs: f_mkfs failed (%d)\n", (int)r);
        host_close();
        return 1;
    }
    if (patch_boot_region(bootcode) != 0) {
        host_close();
        return 1;
    }
    host_close();
    return 0;
}

static int cmd_put(int argc, char **argv)
{
    FILE *f;
    FIL fp;
    FRESULT r;
    uint8_t buf[16384];
    size_t n;
    uint64_t off;
    char fat[600];

    if (argc < 6) {
        fprintf(stderr, "usage: exfatfs put <img> <offset> <src> <guest_path>\n");
        return 2;
    }
    off = strtoull(argv[3], NULL, 0);
    if (host_set_volume(argv[2], off, 0) != 0)
        return 1;
    f = fopen(argv[4], "rb");
    if (!f) {
        fprintf(stderr, "exfatfs: open %s: %s\n", argv[4], strerror(errno));
        host_close();
        return 1;
    }
    if (fs_mount() != 0) {
        fclose(f); host_close(); return 1;
    }
    if (ensure_parents(argv[5]) != 0) {
        fclose(f); fs_unmount(); host_close(); return 1;
    }
    guest_to_fat(argv[5], fat, sizeof(fat));
    r = f_open(&fp, fat, FA_CREATE_ALWAYS | FA_WRITE);
    if (r != FR_OK) {
        fprintf(stderr, "exfatfs: open %s failed (%d)\n", fat, (int)r);
        fclose(f); fs_unmount(); host_close(); return 1;
    }
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        UINT bw = 0;
        r = f_write(&fp, buf, (UINT)n, &bw);
        if (r != FR_OK || bw != n) {
            fprintf(stderr, "exfatfs: write %s failed (%d)\n", fat, (int)r);
            f_close(&fp); fclose(f); fs_unmount(); host_close(); return 1;
        }
    }
    fclose(f);
    f_close(&fp);
    fs_unmount();
    host_close();
    return 0;
}

static int cmd_mkdir(int argc, char **argv)
{
    uint64_t off;
    char fat[600];
    if (argc < 5) {
        fprintf(stderr, "usage: exfatfs mkdir <img> <offset> <guest_path>\n");
        return 2;
    }
    off = strtoull(argv[3], NULL, 0);
    if (host_set_volume(argv[2], off, 0) != 0)
        return 1;
    if (fs_mount() != 0) { host_close(); return 1; }
    if (ensure_parents(argv[4]) != 0) {
        fs_unmount(); host_close(); return 1;
    }
    guest_to_fat(argv[4], fat, sizeof(fat));
    {
        FRESULT r = f_mkdir(fat);
        if (r != FR_OK && r != FR_EXIST) {
            fprintf(stderr, "exfatfs: mkdir %s failed (%d)\n", fat, (int)r);
            fs_unmount(); host_close(); return 1;
        }
    }
    fs_unmount();
    host_close();
    return 0;
}

static int rm_rf_path(const char *fat)
{
    DIR dp;
    FILINFO fi;
    FRESULT r = f_opendir(&dp, fat);
    if (r == FR_OK) {
        char child[700];
        while ((r = f_readdir(&dp, &fi)) == FR_OK && fi.fname[0]) {
            if (!strcmp(fi.fname, ".") || !strcmp(fi.fname, ".."))
                continue;
            snprintf(child, sizeof(child), "%s/%s", fat, fi.fname);
            if (fi.fattrib & AM_DIR)
                (void)rm_rf_path(child);
            else
                (void)f_unlink(child);
        }
        f_closedir(&dp);
        return f_unlink(fat) == FR_OK ? 0 : -1;
    }
    return f_unlink(fat) == FR_OK ? 0 : -1;
}

static int cmd_rmrf(int argc, char **argv)
{
    uint64_t off;
    char fat[600];
    if (argc < 5) {
        fprintf(stderr, "usage: exfatfs rmrf <img> <offset> <guest_path>\n");
        return 2;
    }
    off = strtoull(argv[3], NULL, 0);
    if (host_set_volume(argv[2], off, 0) != 0)
        return 1;
    if (fs_mount() != 0) { host_close(); return 1; }
    guest_to_fat(argv[4], fat, sizeof(fat));
    if (rm_rf_path(fat) != 0) {
        fprintf(stderr, "exfatfs: rmrf %s failed\n", fat);
        fs_unmount(); host_close(); return 1;
    }
    fs_unmount();
    host_close();
    return 0;
}

static int cmd_ls(int argc, char **argv)
{
    uint64_t off;
    char fat[600];
    DIR dp;
    FILINFO fi;
    FRESULT r;
    if (argc < 5) {
        fprintf(stderr, "usage: exfatfs ls <img> <offset> <guest_path>\n");
        return 2;
    }
    off = strtoull(argv[3], NULL, 0);
    if (host_set_volume(argv[2], off, 0) != 0)
        return 1;
    if (fs_mount() != 0) { host_close(); return 1; }
    guest_to_fat(argv[4], fat, sizeof(fat));
    r = f_opendir(&dp, fat);
    if (r != FR_OK) {
        fprintf(stderr, "exfatfs: opendir %s failed (%d)\n", fat, (int)r);
        fs_unmount(); host_close(); return 1;
    }
    while ((r = f_readdir(&dp, &fi)) == FR_OK && fi.fname[0]) {
        if (!strcmp(fi.fname, ".") || !strcmp(fi.fname, ".."))
            continue;
        printf("%s %llu\n", fi.fname, (unsigned long long)fi.fsize);
    }
    f_closedir(&dp);
    fs_unmount();
    host_close();
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "usage: exfatfs mkfs|put|mkdir|rmrf|ls ...\n");
        return 2;
    }
    if (!strcmp(argv[1], "mkfs")) return cmd_mkfs(argc, argv);
    if (!strcmp(argv[1], "put")) return cmd_put(argc, argv);
    if (!strcmp(argv[1], "mkdir")) return cmd_mkdir(argc, argv);
    if (!strcmp(argv[1], "rmrf")) return cmd_rmrf(argc, argv);
    if (!strcmp(argv[1], "ls")) return cmd_ls(argc, argv);
    fprintf(stderr, "exfatfs: unknown command %s\n", argv[1]);
    return 2;
}
