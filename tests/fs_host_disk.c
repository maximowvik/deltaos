/* Host-only disk backends for deltaos fs tests.
 * FatFs disk_*() receives a logical drive number assigned in
 * drivers/filesystem/fs.c and translated through drivers/filesystem/
 * fatmap.h; block_*() (drivers/filesystem/block.h) receives a
 * physical drive number. Only physical drive 0 exists on the host: it is
 * backed by the image file opened with test_disk_open(). */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#include "drivers/filesystem/fatfs/ff.h"
#include "drivers/filesystem/fatfs/diskio.h"
#include "drivers/filesystem/fatmap.h"

static int image_fd = -1;
static uint64_t sectors;
int test_disk_available = 1;

int test_disk_open(const char *path)
{
    struct stat st;
    image_fd = open(path, O_RDWR);
    if (image_fd < 0 || fstat(image_fd, &st) || st.st_size <= 0 || st.st_size % 512) return 0;
    sectors = (uint64_t)st.st_size / 512;
    return 1;
}

void test_disk_close(void) { if (image_fd >= 0) close(image_fd); }

/* Physical sector transfer on the single host disk (drive 0). */
static int phys_status(unsigned drive)
{
    return drive || image_fd < 0 || !test_disk_available;
}

static DRESULT phys_transfer(unsigned drive, void *buf, uint32_t sector, UINT count, int write_it)
{
    size_t bytes = (size_t)count * 512;
    ssize_t n;
    if (phys_status(drive)) return RES_NOTRDY;
    if (!buf || !count || sector >= sectors || count > sectors - sector) return RES_PARERR;
    n = write_it ? pwrite(image_fd, buf, bytes, (off_t)sector * 512)
                 : pread(image_fd, buf, bytes, (off_t)sector * 512);
    return n == (ssize_t)bytes ? RES_OK : RES_ERROR;
}

/* --- FatFs diskio: logical drive -> (physical, offset) via fatmap --- */
static int translate(BYTE drive, uint32_t sector, unsigned *physical, uint32_t *phys_sector)
{
    uint64_t absolute;
    if (drive >= FF_VOLUMES) return 0;
    if (delta_fatmap_physical[drive] < 0) return 0;
    absolute = (uint64_t)delta_fatmap_offset[drive] + sector;
    if (absolute > 0xffffffffULL) return 0;
    *physical = (unsigned)delta_fatmap_physical[drive];
    *phys_sector = (uint32_t)absolute;
    return 1;
}

DSTATUS disk_status(BYTE drive)
{
    unsigned physical;
    uint32_t sector;
    if (!translate(drive, 0, &physical, &sector)) return STA_NOINIT;
    return phys_status(physical) ? STA_NOINIT : 0;
}
DSTATUS disk_initialize(BYTE drive) { return disk_status(drive); }

DRESULT disk_read(BYTE drive, BYTE *buf, LBA_t sector, UINT count)
{
    unsigned physical;
    uint32_t first;
    if (!translate(drive, (uint32_t)sector, &physical, &first)) return RES_NOTRDY;
    return phys_transfer(physical, buf, first, count, 0);
}
DRESULT disk_write(BYTE drive, const BYTE *buf, LBA_t sector, UINT count)
{
    unsigned physical;
    uint32_t first;
    if (!translate(drive, (uint32_t)sector, &physical, &first)) return RES_NOTRDY;
    return phys_transfer(physical, (void *)buf, first, count, 1);
}
DRESULT disk_ioctl(BYTE drive, BYTE cmd, void *buf)
{
    unsigned physical;
    uint32_t first;
    if (!translate(drive, 0, &physical, &first)) return RES_NOTRDY;
    if (phys_status(physical)) return RES_NOTRDY;
    if (cmd == CTRL_SYNC) return fsync(image_fd) ? RES_ERROR : RES_OK;
    if (cmd == GET_SECTOR_COUNT && buf) {
        uint64_t volume_sectors = sectors - delta_fatmap_offset[drive];
        *(LBA_t *)buf = (LBA_t)volume_sectors;
        return RES_OK;
    }
    if (cmd == GET_SECTOR_SIZE && buf) { *(WORD *)buf = 512; return RES_OK; }
    if (cmd == GET_BLOCK_SIZE && buf) { *(DWORD *)buf = 1; return RES_OK; }
    return RES_PARERR;
}
DWORD get_fattime(void) { return ((DWORD)(2025 - 1980) << 25) | (1u << 21) | (1u << 16); }

/* --- drivers/filesystem/block.h backend: physical drive 0 only --- */
#include "drivers/filesystem/block.h"
uint32_t block_sector_count(unsigned drive)
{
    return phys_status(drive) ? 0 : (uint32_t)sectors;
}
int block_present(unsigned drive) { return block_sector_count(drive) != 0; }
void block_model(unsigned drive, char *buffer, unsigned capacity)
{
    (void)drive;
    if (buffer && capacity) buffer[0] = '\0';
}
int block_read(unsigned drive, uint32_t lba, void *buffer)
{
    return phys_transfer(drive, buffer, lba, 1, 0) == RES_OK;
}
int block_write(unsigned drive, uint32_t lba, const void *buffer)
{
    return phys_transfer(drive, (void *)buffer, lba, 1, 1) == RES_OK;
}
int block_read2048(unsigned drive, uint32_t lba, void *buffer)
{
    (void)drive; (void)lba; (void)buffer;
    return 0; /* host FS tests only exercise FAT/NTFS via 512-byte blocks */
}
int block_kind(unsigned drive)
{
    return drive == 0 ? BLOCK_KIND_IDE : BLOCK_KIND_NONE;
}
void block_name(unsigned drive, char *buffer, unsigned capacity)
{
    unsigned i = 0;
    const char *src = drive == 0 ? "sda" : "";
    if (!buffer || !capacity) return;
    while (src[i] && i + 1 < capacity) { buffer[i] = src[i]; ++i; }
    buffer[i] = '\0';
}
void block_part_name(unsigned drive, unsigned part, char *buffer,
                     unsigned capacity)
{
    unsigned i = 0, n = 0;
    char digits[12];
    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    if (drive != 0) return;
    buffer[i++] = 's'; buffer[i++] = 'd'; buffer[i++] = 'a';
    if (part) {
        while (part) { digits[n++] = (char)('0' + part % 10); part /= 10; }
        while (n && i + 1 < capacity) buffer[i++] = digits[--n];
    }
    if (i >= capacity) i = capacity - 1;
    buffer[i] = '\0';
}
int block_resolve_name(const char *name, unsigned *drive_out,
                       unsigned *part_out)
{
    unsigned part = 0, n = 0;
    const char *p = name;
    if (!name || !*name) return 0;
    if (p[0] == '/' && p[1] == 'd' && p[2] == 'e' && p[3] == 'v' && p[4] == '/')
        p += 5;
    if (!(p[0] == 's' && p[1] == 'd' && p[2] == 'a')) return 0;
    p += 3;
    while (*p) {
        if (*p < '0' || *p > '9') return 0;
        part = part * 10u + (unsigned)(*p - '0');
        ++n;
        ++p;
    }
    if (n == 0) part = 0;
    else if (part == 0) return 0;
    if (drive_out) *drive_out = 0;
    if (part_out) *part_out = part;
    return 1;
}
unsigned block_boot_slot(void) { return 0; }
