#include "ff.h"
#include "diskio.h"
#include "block.h"
#include "fatmap.h"

static int translate(BYTE drive, uint32_t sector, unsigned drive_out[1], uint32_t *phys_sector)
{
    int physical;
    uint64_t absolute;
    if (drive >= FF_VOLUMES) return 0;
    physical = delta_fatmap_physical[drive];
    if (physical < 0) return 0;
    absolute = (uint64_t)delta_fatmap_offset[drive] + sector;
    if (absolute > 0xffffffffULL) return 0;
    drive_out[0] = (unsigned)physical;
    *phys_sector = (uint32_t)absolute;
    return 1;
}

DSTATUS disk_initialize(BYTE drive)
{
    unsigned physical;
    uint32_t sector;
    if (!translate(drive, 0, &physical, &sector)) return STA_NOINIT;
    return block_present(physical) ? 0 : STA_NOINIT;
}

DSTATUS disk_status(BYTE drive) { return disk_initialize(drive); }

static DRESULT check_range(BYTE drive, const void *buffer, uint32_t sector, UINT count,
                           unsigned *physical_out, uint32_t *sector_out)
{
    unsigned physical;
    uint32_t first;
    uint32_t total;
    if (!translate(drive, sector, &physical, &first)) return RES_NOTRDY;
    total = block_sector_count(physical);
    if (!total) return RES_NOTRDY;
    if (!buffer || !count) return RES_PARERR;
    if (first >= total || count > total - first) return RES_PARERR;
    *physical_out = physical;
    *sector_out = first;
    return RES_OK;
}

DRESULT disk_read(BYTE drive, BYTE *buffer, LBA_t sector, UINT count)
{
    unsigned physical;
    uint32_t first;
    DRESULT r = check_range(drive, buffer, (uint32_t)sector, count, &physical, &first);
    if (r != RES_OK) return r;
    for (UINT i = 0; i < count; ++i)
        if (!block_read(physical, first + i, buffer + i * 512)) return RES_ERROR;
    return RES_OK;
}

DRESULT disk_write(BYTE drive, const BYTE *buffer, LBA_t sector, UINT count)
{
    unsigned physical;
    uint32_t first;
    DRESULT r = check_range(drive, buffer, (uint32_t)sector, count, &physical, &first);
    if (r != RES_OK) return r;
    for (UINT i = 0; i < count; ++i)
        if (!block_write(physical, first + i, buffer + i * 512)) return RES_ERROR;
    return RES_OK;
}

DRESULT disk_ioctl(BYTE drive, BYTE cmd, void *buffer)
{
    unsigned physical;
    uint32_t total;
    if (drive >= FF_VOLUMES || delta_fatmap_physical[drive] < 0) return RES_NOTRDY;
    physical = (unsigned)delta_fatmap_physical[drive];
    total = block_sector_count(physical);
    if (!total) return RES_NOTRDY;
    if (cmd == CTRL_SYNC) return RES_OK; /* each ATA write flushes the device */
    if (cmd == GET_SECTOR_COUNT && buffer) {
        uint64_t volume_sectors = total - delta_fatmap_offset[drive];
        if (volume_sectors > 0xffffffffULL) volume_sectors = 0xffffffffULL;
        *(LBA_t *)buffer = (LBA_t)volume_sectors;
        return RES_OK;
    }
    if (cmd == GET_SECTOR_SIZE && buffer) { *(WORD *)buffer = 512; return RES_OK; }
    if (cmd == GET_BLOCK_SIZE && buffer) { *(DWORD *)buffer = 1; return RES_OK; }
    return RES_PARERR;
}
