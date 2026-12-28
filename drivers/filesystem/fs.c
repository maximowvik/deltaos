#include "fs.h"
#include "fatfs/ff.h"
#include "fatfs/string.h"
#include "drivers/video/vga.h"
#include <string.h>
#include "block.h"
#include "part.h"
#include "fatmap.h"
#include "drivers/filesystem/ntfs/ntfs_delta.h"
#include "fs_ext.h"
#include "kernel/fs_rpc.h"
#include "iso9660.h"
#include "kernel/heap.h"
#ifdef DELTAFS_KERNEL
#include "deltafs.h"
#endif

/* Filesystem layer: physical IDE drive -> volume (whole disk or one
 * MBR/GPT partition) -> FAT12/16/32, exFAT (FatFs), NTFS (read-only,
 * GRUB driver in drivers/filesystem/ntfs/) or ISO9660 on CD/DVD
 * (read-only, drivers/filesystem/iso9660.c). Path prefixes use the
 * canonical block names everywhere in DeltaOS:
 *   sda:/path    auto volume of disk sda (first FAT partition, else
 *                first NTFS/DeltaFS partition, else whole-disk FS)
 *   sda1:/path   partition 1 (1-based MBR/GPT slot) of disk sda
 *   /path        absolute path on the current volume
 *   path         relative to the current directory on the current volume
 * Examples: sdb, sdc1, sr0, fd0, nvme0n1p1, md0p1. */

#define PATH_LIMIT 128 /* bare path: at most 127 chars + NUL */
#define MAX_DEPTH 16
#define FS_MAX_VOLUMES 16

#if defined(DELTA_HOST_TEST)
static FATFS fat_volumes[FF_VOLUMES];
#else
static FATFS *fat_volumes;
#endif
int delta_fatmap_physical[FF_VOLUMES] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
uint32_t delta_fatmap_offset[FF_VOLUMES];
uint32_t delta_fatmap_size[FF_VOLUMES];

typedef struct {
    int used;
    unsigned drive;          /* physical drive 0-3 */
    unsigned slot;           /* real partition slot, 0 = whole disk / auto fallback */
    uint32_t start;          /* first sector of the volume on the drive */
    uint32_t count;          /* sectors, 0 = unknown */
    int kind;                /* enum fs_kind */
    int auto_fallback;       /* probe found nothing: let FatFs auto-search at 0 */
    int fat_logical;         /* FatFs logical drive, -1 = unassigned */
    int fat_mounted;
    delta_ntfs_t ntfs;
    int ntfs_mounted;
    int ext_mounted;
    delta_iso_t iso;
    int iso_mounted;
#ifdef DELTAFS_KERNEL
    deltafs_t dfs;
    int dfs_mounted;
#endif
    int label_ready;
    char label[32];
} fs_volume_t;

#if defined(DELTA_HOST_TEST)
static fs_volume_t volume_tab[FS_MAX_VOLUMES];
#else
static fs_volume_t *volume_tab;
#endif
static int auto_volume[BLOCK_DRIVE_COUNT] = {
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    -1, -1, -1, -1, -1, -1, -1, -1, -1, -1
};
#if defined(DELTA_HOST_TEST)
static part_table_t part_tables[BLOCK_DRIVE_COUNT];
#else
static part_table_t *part_tables;
#endif
static int part_table_valid[BLOCK_DRIVE_COUNT];
#if defined(DELTA_HOST_TEST)
static DIR dirs[MAX_DEPTH];
static FILINFO infos[MAX_DEPTH];
#else
static DIR *dirs;
static FILINFO *infos;
#endif
static char cur_dir[PATH_LIMIT] = "/"; /* bare path, no drive prefix */
static unsigned cur_drive;             /* physical drive of cur volume */
static unsigned cur_slot;              /* display slot: 0 auto, >=1 partition */
static int cur_vol_idx = -1;
static void (*output_writer)(const char *, unsigned short);


#if !defined(DELTA_HOST_TEST)
/* Lazy heap-backed storage in kernel builds: keeps .bss small so the
 * bootstrap stack can grow. Host builds use the static arrays instead. */
static void fs_storage_init(void)
{
    if (volume_tab)
        return;
    fat_volumes = kzalloc(sizeof(fat_volumes[0]) * FF_VOLUMES);
    volume_tab = kzalloc(sizeof(volume_tab[0]) * FS_MAX_VOLUMES);
    part_tables = kzalloc(sizeof(part_tables[0]) * BLOCK_DRIVE_COUNT);
    dirs = kzalloc(sizeof(dirs[0]) * MAX_DEPTH);
    infos = kzalloc(sizeof(infos[0]) * MAX_DEPTH);
}
#else
static void fs_storage_init(void) { }
#endif

static void output(const char *text, unsigned short color)
{
    if (output_writer) output_writer(text, color);
    else print_string(text, color, COLOR_DEFAULT);
}

static void print(const char *text)
{
    output(text, COLOR_DEFAULT);
}

static void error(FRESULT r)
{
    if (r == FR_NO_FILE || r == FR_NO_PATH) {
        output("No such file or directory, or not a directory\n", VGA_LIGHTRED);
    } else if (r == FR_INVALID_NAME) {
        output("Invalid or too long path\n", VGA_LIGHTRED);
    } else if (r == FR_NOT_READY) {
        output("Disk not available\n", VGA_LIGHTRED);
    } else if (r == FR_DENIED || r == FR_WRITE_PROTECTED) {
        output("Access denied (read-only, directory not empty, or disk full)\n", VGA_LIGHTRED);
    } else if (r == FR_EXIST) {
        output("File or directory already exists\n", VGA_LIGHTRED);
    } else if (r == FR_NO_FILESYSTEM) {
        output("No supported filesystem on this volume (format it first with mkfs)\n", VGA_LIGHTRED);
    } else if (r == FR_INVALID_DRIVE || r == FR_NOT_ENABLED) {
        output("No such drive or volume\n", VGA_LIGHTRED);
    } else {
        char code[] = { '0' + r / 10, '0' + r % 10, '\n', 0 };
        output("Filesystem error: ", VGA_LIGHTRED);
        print(code + (r < 10));
    }
}

static int same(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static const part_table_t *get_table(unsigned drive)
{
    if (drive >= BLOCK_DRIVE_COUNT) return 0;
    if (part_table_valid[drive]) return &part_tables[drive];
    if (!part_read_table(drive, &part_tables[drive])) return 0; /* do not cache absence */
    part_table_valid[drive] = 1;
    return &part_tables[drive];
}

static int find_volume_by_start(unsigned drive, uint32_t start)
{
    unsigned i;
    for (i = 0; i < FS_MAX_VOLUMES; ++i)
        if (volume_tab[i].used && volume_tab[i].drive == drive &&
            volume_tab[i].start == start)
            return (int)i;
    return -1;
}

static int create_volume(unsigned drive, uint32_t start, unsigned slot,
                         uint32_t count, int kind, int auto_fallback)
{
    unsigned i;
    int existing = find_volume_by_start(drive, start);
    if (existing >= 0) {
        if (auto_fallback) volume_tab[existing].auto_fallback = 1;
        return existing;
    }
    for (i = 0; i < FS_MAX_VOLUMES; ++i) {
        if (!volume_tab[i].used) {
            fs_volume_t *vol = &volume_tab[i];
            memset(vol, 0, sizeof(*vol));
            vol->used = 1;
            vol->drive = drive;
            vol->slot = slot;
            vol->start = start;
            vol->count = count;
            vol->kind = kind;
            vol->auto_fallback = auto_fallback;
            vol->fat_logical = -1;
            return (int)i;
        }
    }
    return -1;
}

static int get_auto_volume(unsigned drive, FRESULT *err)
{
    const part_table_t *table;
    int kinds[PART_MAX];
    unsigned i;
    int fat_part = -1, ntfs_part = -1, ext_part = -1, deltafs_part = -1;

    *err = FR_OK;
    if (drive >= BLOCK_DRIVE_COUNT) { *err = FR_INVALID_DRIVE; return -1; }
    if (auto_volume[drive] >= 0 && volume_tab[auto_volume[drive]].used)
        return auto_volume[drive];
    if (!block_present(drive)) { *err = FR_NOT_READY; return -1; }
    table = get_table(drive);
    if (!table) { *err = FR_NOT_READY; return -1; }

    if (table->whole_disk_fs) {
        int kind = part_probe_fs(drive, 0);
        int idx = create_volume(drive, 0, 0, block_sector_count(drive), kind, 0);
        if (idx < 0) *err = FR_NOT_ENABLED;
        else auto_volume[drive] = idx;
        return idx;
    }
    for (i = 0; i < table->count; ++i) {
        kinds[i] = part_probe_fs(drive, table->parts[i].start);
        if (fat_part < 0 && (kinds[i] == FSK_FAT12 || kinds[i] == FSK_FAT16 ||
                             kinds[i] == FSK_FAT32 || kinds[i] == FSK_EXFAT))
            fat_part = (int)i;
        if (ntfs_part < 0 && kinds[i] == FSK_NTFS)
            ntfs_part = (int)i;
        if (ext_part < 0 && (kinds[i] == FSK_EXT2 || kinds[i] == FSK_EXT3 ||
                             kinds[i] == FSK_EXT4))
            ext_part = (int)i;
        if (deltafs_part < 0 && kinds[i] == FSK_DELTAFS)
            deltafs_part = (int)i;
    }
    {
        int chosen = fat_part >= 0 ? fat_part
                   : ntfs_part >= 0 ? ntfs_part
                   : ext_part >= 0 ? ext_part : deltafs_part;
        if (chosen >= 0) {
            const part_entry_t *part = &table->parts[chosen];
            int idx = create_volume(drive, part->start, part->slot, part->count,
                                    kinds[chosen], 0);
            if (idx < 0) *err = FR_NOT_ENABLED;
            else auto_volume[drive] = idx;
            return idx;
        }
    }
    /* Nothing probed as a known filesystem: keep the historical FatFs
     * auto-search behaviour on the whole disk as a fallback. */
    {
        int idx = create_volume(drive, 0, 0, block_sector_count(drive), FSK_NONE, 1);
        if (idx < 0) *err = FR_NOT_ENABLED;
        else auto_volume[drive] = idx;
        return idx;
    }
}

static int get_partition_volume(unsigned drive, unsigned slot, FRESULT *err)
{
    const part_table_t *table;
    unsigned i;
    *err = FR_OK;
    if (drive >= BLOCK_DRIVE_COUNT) { *err = FR_INVALID_DRIVE; return -1; }
    if (!block_present(drive)) { *err = FR_NOT_READY; return -1; }
    table = get_table(drive);
    if (!table) { *err = FR_NOT_READY; return -1; }
    for (i = 0; i < table->count; ++i) {
        if (table->parts[i].slot == slot) {
            int kind = part_probe_fs(drive, table->parts[i].start);
            int idx = create_volume(drive, table->parts[i].start, slot,
                                    table->parts[i].count, kind, 0);
            if (idx < 0) *err = FR_NOT_ENABLED;
            return idx;
        }
    }
    *err = FR_NO_PATH;
    return -1;
}

static int volume_is_fat(const fs_volume_t *vol)
{
    return vol->auto_fallback || vol->kind == FSK_FAT12 || vol->kind == FSK_FAT16 ||
           vol->kind == FSK_FAT32 || vol->kind == FSK_EXFAT;
}

static int volume_is_iso(const fs_volume_t *vol)
{
    return vol->kind == FSK_ISO9660 && !vol->auto_fallback;
}

static int volume_ext_active(const fs_volume_t *vol)
{
    /* exFAT обслуживается встроенным FatFs ядра: он не зависит от
     * внешнего RPC-драйвера и работает без таймаутов при загрузке. */
    if (vol->kind == FSK_EXFAT)
        return 0;
    return fs_ext_available(vol->kind);
}

static int volume_is_extfs(const fs_volume_t *vol)
{
    return vol->kind == FSK_EXT2 || vol->kind == FSK_EXT3 ||
           vol->kind == FSK_EXT4;
}

#ifdef DELTAFS_KERNEL
#define DFS_SECTORS_PER_BLOCK (DFS_BLOCK_SIZE / 512u)

static int volume_is_deltafs(const fs_volume_t *vol)
{
    return vol->kind == FSK_DELTAFS && !vol->auto_fallback;
}

static uint32_t deltafs_volume_blocks(const fs_volume_t *vol)
{
    uint32_t blocks = vol->count / DFS_SECTORS_PER_BLOCK;
    if (blocks > DFS_MAX_BLOCKS) blocks = DFS_MAX_BLOCKS;
    return blocks;
}

static int deltafs_io_read(void *ctx, uint32_t block, void *buf)
{
    fs_volume_t *vol = (fs_volume_t *)ctx;
    uint8_t *out = (uint8_t *)buf;
    uint32_t base, i;
    if (!vol || !buf || block >= deltafs_volume_blocks(vol) ||
        block >= DFS_MAX_BLOCKS)
        return -1;
    base = vol->start + block * DFS_SECTORS_PER_BLOCK;
    for (i = 0; i < DFS_SECTORS_PER_BLOCK; ++i)
        if (!block_read(vol->drive, base + i, out + i * 512u))
            return -1;
    return 0;
}

static int deltafs_io_write(void *ctx, uint32_t block, const void *buf)
{
    fs_volume_t *vol = (fs_volume_t *)ctx;
    const uint8_t *in = (const uint8_t *)buf;
    uint32_t base, i;
    if (!vol || !buf || block >= deltafs_volume_blocks(vol) ||
        block >= DFS_MAX_BLOCKS)
        return -1;
    base = vol->start + block * DFS_SECTORS_PER_BLOCK;
    for (i = 0; i < DFS_SECTORS_PER_BLOCK; ++i)
        if (!block_write(vol->drive, base + i, in + i * 512u))
            return -1;
    return 0;
}

static int deltafs_io_sync(void *ctx)
{
    (void)ctx;
    return 0;
}

static int deltafs_make_bdev(fs_volume_t *vol, deltafs_bdev_t *bdev)
{
    uint32_t blocks;
    if (!vol || !bdev) return 0;
    blocks = deltafs_volume_blocks(vol);
    if (blocks < 32) return 0;
    bdev->ctx = vol;
    bdev->block_count = blocks;
    bdev->read = deltafs_io_read;
    bdev->write = deltafs_io_write;
    bdev->sync = deltafs_io_sync;
    return 1;
}

static FRESULT deltafs_rtof(int rc)
{
    switch (rc) {
    case DFS_OK: return FR_OK;
    case DFS_ERR_NOTFOUND: return FR_NO_PATH;
    case DFS_ERR_EXIST: return FR_EXIST;
    case DFS_ERR_NAMETOOLONG:
    case DFS_ERR_INVAL:
    case DFS_ERR_WALK_DEPTH: return FR_INVALID_NAME;
    case DFS_ERR_NOSPC: return FR_DENIED;
    case DFS_ERR_NOTDIR: return FR_NO_PATH;
    case DFS_ERR_ISDIR:
    case DFS_ERR_NOTEMPTY:
    case DFS_ERR_NOTSUP:
    case DFS_ERR_NOKEY: return FR_DENIED;
    case DFS_ERR_IO:
    case DFS_ERR_CORRUPT: return FR_DISK_ERR;
    default: return FR_DENIED;
    }
}

static void deltafs_error(int rc)
{
    if (rc == DFS_OK) return;
    if (rc == DFS_ERR_NOTFOUND)
        output("No such file or directory\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_EXIST)
        output("File or directory already exists\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_NAMETOOLONG)
        output("Invalid or too long path (DeltaFS names up to 26 chars)\n",
               VGA_LIGHTRED);
    else if (rc == DFS_ERR_NOSPC)
        output("DeltaFS volume is full or file is too large (max 32768 bytes)\n",
               VGA_LIGHTRED);
    else if (rc == DFS_ERR_NOTDIR)
        output("Not a directory\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_ISDIR)
        output("Is a directory\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_NOTEMPTY)
        output("Directory not empty\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_NOTSUP)
        output("Operation not supported by DeltaFS\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_NOKEY)
        output("Encrypted file requires a crypt key\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_IO)
        output("DeltaFS I/O error\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_CORRUPT)
        output("DeltaFS volume is corrupt\n", VGA_LIGHTRED);
    else if (rc == DFS_ERR_INVAL || rc == DFS_ERR_WALK_DEPTH)
        output("Invalid path or name\n", VGA_LIGHTRED);
    else
        output("DeltaFS error\n", VGA_LIGHTRED);
}

/* Split an absolute path into parent directory and final name. */
static int deltafs_split_last(const char *path, char *parent, unsigned pcap,
                              char *name, unsigned ncap)
{
    const char *p, *last;
    unsigned nlen, plen;
    if (!path || path[0] != '/') return 0;
    last = path + strlen(path);
    while (last > path && last[-1] == '/') --last;
    if (last == path) return 0;
    p = last;
    while (p > path && p[-1] != '/') --p;
    nlen = (unsigned)(last - p);
    if (nlen == 0 || nlen > DFS_NAME_MAX || nlen + 1 > ncap) return 0;
    memcpy(name, p, nlen);
    name[nlen] = '\0';
    plen = (unsigned)(p - path);
    if (plen == 0) plen = 1;
    if (plen + 1 > pcap) return 0;
    memcpy(parent, path, plen);
    parent[plen] = '\0';
    return 1;
}
#endif

/* NTFS and ISO9660 volumes are read-only. */
static int volume_is_readonly_fs(const fs_volume_t *vol)
{
    return (vol->kind == FSK_NTFS || vol->kind == FSK_ISO9660 ||
            volume_is_extfs(vol)) && !vol->auto_fallback;
}

/* Give a volume a free FatFs logical drive and publish the
 * (physical, offset, size) mapping the diskio layer needs. The size
 * bounds all FatFs I/O to this volume, so reads/writes (and f_mkfs)
 * cannot spill past the end of the partition into the next one. */
static int assign_fat_logical(fs_volume_t *vol)
{
    unsigned i;
    if (vol->fat_logical >= 0) return 1;
    for (i = 0; i < FF_VOLUMES; ++i) {
        if (delta_fatmap_physical[i] < 0) {
            delta_fatmap_physical[i] = (int)vol->drive;
            delta_fatmap_offset[i] = vol->start;
            delta_fatmap_size[i] = vol->count;
            vol->fat_logical = (int)i;
            return 1;
        }
    }
    return 0;
}

static FRESULT ensure_mounted(int vol_idx)
{
    fs_volume_t *vol = &volume_tab[vol_idx];
    if (!block_present(vol->drive)) return FR_NOT_READY;
    if (volume_ext_active(vol)) {
        if (vol->ext_mounted) return FR_OK;
        if (fs_ext_mount(vol->kind, vol->drive, vol->start, vol->count) == 0) {
            vol->ext_mounted = 1;
            return FR_OK;
        }
        return FR_NO_FILESYSTEM;
    }
    if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
        if (vol->ntfs_mounted) return FR_OK;
        if (delta_ntfs_mount(&vol->ntfs, vol->drive, vol->start)) {
            vol->ntfs_mounted = 1;
            return FR_OK;
        }
        return FR_NO_FILESYSTEM;
    }
    if (volume_is_iso(vol)) {
        if (vol->iso_mounted) return FR_OK;
        if (delta_iso_mount(&vol->iso, vol->drive)) {
            vol->iso_mounted = 1;
            return FR_OK;
        }
        return FR_NO_FILESYSTEM;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        deltafs_bdev_t bdev;
        if (vol->dfs_mounted) return FR_OK;
        if (!deltafs_make_bdev(vol, &bdev)) return FR_NO_FILESYSTEM;
        if (deltafs_mount(&vol->dfs, &bdev) != DFS_OK) return FR_NO_FILESYSTEM;
        vol->dfs_mounted = 1;
        return FR_OK;
    }
#endif
    if (!volume_is_fat(vol)) return FR_NO_FILESYSTEM;
    if (vol->fat_mounted) return FR_OK;
    if (!assign_fat_logical(vol)) return FR_NOT_ENABLED;
    {
        char path[3];
        FRESULT r;
        path[0] = (char)('0' + vol->fat_logical);
        path[1] = ':';
        path[2] = '\0';
        r = f_mount(&fat_volumes[vol->fat_logical], path, 1);
        if (r == FR_OK) vol->fat_mounted = 1;
        return r;
    }
}

int fs_drive_usage(unsigned drive, uint64_t *used_bytes, uint64_t *total_bytes)
{
    fs_storage_init();
    FRESULT err = FR_OK;
    int idx;
    fs_volume_t *vol;
    FATFS *fs;
    DWORD nfree = 0;
    char path[3];
    uint64_t cluster_bytes;
    uint64_t total;
    uint64_t free_bytes;

    if (drive >= BLOCK_DRIVE_COUNT) return 0;
    if (!block_present(drive)) return 0;
    idx = get_auto_volume(drive, &err);
    if (idx < 0) return 0;
    vol = &volume_tab[idx];
    if (vol->kind == FSK_NTFS && !vol->auto_fallback) return 0;
    if (!volume_is_fat(vol)) return 0;
    if (ensure_mounted(idx) != FR_OK) return 0;

    path[0] = (char)('0' + vol->fat_logical);
    path[1] = ':';
    path[2] = '\0';
    fs = &fat_volumes[vol->fat_logical];
    if (f_getfree(path, &nfree, &fs) != FR_OK) return 0;

    cluster_bytes = (uint64_t)fs->csize * 512u;
    total = (uint64_t)(fs->n_fatent > 2 ? fs->n_fatent - 2 : 0) *
            cluster_bytes;
    free_bytes = (uint64_t)nfree * cluster_bytes;
    if (free_bytes > total) free_bytes = total;
    if (total == 0) return 0;

    if (total_bytes) *total_bytes = total;
    if (used_bytes) *used_bytes = total - free_bytes;
    return 1;
}

int fs_usage(unsigned *drive, uint64_t *used_bytes, uint64_t *total_bytes)
{
    fs_storage_init();
    unsigned d;

    for (d = 0; d < BLOCK_DRIVE_COUNT; ++d) {
        if (!block_present(d)) continue;
        if (!fs_drive_usage(d, used_bytes, total_bytes)) continue;
        if (drive) *drive = d;
        return 1;
    }
    return 0;
}

static void build_fat_path(const fs_volume_t *vol, const char *bare, char *out)
{
    out[0] = (char)('0' + (vol->fat_logical >= 0 ? vol->fat_logical : 0));
    out[1] = ':';
    memcpy(out + 2, bare, strlen(bare) + 1);
}

static FRESULT check_directory_fatpath(const char *path)
{
    DIR dir;
    FRESULT r = f_opendir(&dir, path);
    if (r == FR_OK) r = f_closedir(&dir);
    return r;
}

static FRESULT check_bare_directory(int vol_idx, const char *bare)
{
    fs_volume_t *vol = &volume_tab[vol_idx];
    if (volume_ext_active(vol)) {
        int is_dir = 0;
        if (!fs_ext_stat(vol->kind, vol->drive, vol->start, vol->count,
                         bare, 0, &is_dir, 0, 0))
            return FR_NO_PATH;
        return is_dir ? FR_OK : FR_NO_PATH;
    }
    if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
        int is_dir = 0;
        if (!delta_ntfs_stat(&vol->ntfs, bare, &is_dir, NULL)) return FR_NO_PATH;
        return is_dir ? FR_OK : FR_NO_PATH;
    }
    if (volume_is_iso(vol)) {
        int is_dir = 0;
        if (!delta_iso_stat(&vol->iso, bare, &is_dir, NULL)) return FR_NO_PATH;
        return is_dir ? FR_OK : FR_NO_PATH;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        uint32_t ino = 0;
        deltafs_inode_t in;
        int rc = deltafs_resolve_path(&vol->dfs, bare, &ino);
        if (rc != DFS_OK) return deltafs_rtof(rc);
        rc = deltafs_get_inode(&vol->dfs, ino, &in);
        if (rc != DFS_OK) return deltafs_rtof(rc);
        return in.type == DFS_INODE_DIR ? FR_OK : FR_NO_PATH;
    }
#endif
    {
        char tmp[FS_PATH_CAP];
        build_fat_path(vol, bare, tmp);
        return check_directory_fatpath(tmp);
    }
}

/* Like rm, refuse explicit final dot components rather than recursively
 * deleting the directory they resolve to (including with trailing slashes). */
static int ends_in_dot_component(const char *path)
{
    size_t end = strlen(path), start;
    while (end && path[end - 1] == '/') --end;
    start = end;
    while (start && path[start - 1] != '/') --start;
    return (end - start == 1 && path[start] == '.') ||
           (end - start == 2 && path[start] == '.' && path[start + 1] == '.');
}

static FRESULT remove_tree(char *path, unsigned depth)
{
    FILINFO *info;
    FRESULT r;
    if (depth >= MAX_DEPTH) return FR_NOT_ENOUGH_CORE;
    info = &infos[depth];
    r = f_stat(path, info);
    if (r != FR_OK) return r;
    if (!(info->fattrib & AM_DIR)) return f_unlink(path);
    r = f_opendir(&dirs[depth], path);
    if (r != FR_OK) return r;
    size_t base = strlen(path);
    for (;;) {
        r = f_readdir(&dirs[depth], info);
        if (r != FR_OK || !info->fname[0]) break;
        if (same(info->fname, ".") || same(info->fname, "..")) continue;
        size_t length = strlen(info->fname);
        if (base + 1 + length >= FS_PATH_CAP) { r = FR_INVALID_NAME; break; }
        path[base] = '/';
        memcpy(path + base + 1, info->fname, length + 1);
        r = remove_tree(path, depth + 1);
        path[base] = 0;
        if (r != FR_OK) break;
        r = f_rewinddir(&dirs[depth]);
        if (r != FR_OK) break;
    }
    FRESULT close_result = f_closedir(&dirs[depth]);
    if (r == FR_OK) r = close_result;
    if (r == FR_OK) r = f_unlink(path);
    return r;
}

typedef struct {
    int vol_idx;
    unsigned drive;        /* physical drive */
    unsigned slot_display; /* 0 = auto/whole ("sda:"), >=1 = partition ("sda1:") */
    char bare[PATH_LIMIT];
    char fatpath[FS_PATH_CAP]; /* valid for FAT volumes */
} resolved_t;

/*
 * Resolve `path` against the current volume (or an explicit sda:/sda1:
 * prefix) to a normalized bare path. "." components are dropped and
 * ".." pops one component, but only after the directory accumulated so
 * far has been verified to exist -- so "missing/.." or "../FILE.TXT/.."
 * fail instead of silently escaping through a non-directory. The bare
 * result is at most 127 bytes, exactly like the historical resolver.
 * When check_final_slash is set and the (post-prefix) input ends in '/',
 * the resolved path itself must be a directory.
 *
 * The selected volume is mounted before any directory is probed; a mount
 * failure is returned as-is and does not poison later attempts.
 */
static FRESULT resolve_path(const char *path, resolved_t *out, int check_final_slash)
{
    unsigned drive;
    unsigned slot_display;
    const char *segment;
    int vol_idx;
    char bare[PATH_LIMIT];
    const char *p;
    size_t len;
    int trailing_slash;
    FRESULT r;

    if (!path || !*path) return FR_INVALID_NAME;

    /* Parse an optional explicit canonical prefix: "sda:/..." or
     * "sda1:/..." (optionally "/dev/sda1:/..."). A colon before the first
     * path separator marks a volume name; it must be followed by '/' or
     * end-of-string. Numeric/NpM locators are intentionally not accepted. */
    drive = cur_drive;
    slot_display = cur_slot;
    segment = path;
    vol_idx = -1;
    {
        const char *scan = path;
        const char *colon = 0;
        if (scan[0] == '/' && scan[1] == 'd' && scan[2] == 'e' &&
            scan[3] == 'v' && scan[4] == '/')
            scan += 5;
        while (*scan && *scan != '/') {
            if (*scan == ':') { colon = scan; break; }
            ++scan;
        }
        if (colon) {
            char spec[32];
            size_t n = (size_t)(colon - path);
            unsigned d = 0, part = 0;
            if (n == 0 || n + 1 >= sizeof(spec)) return FR_INVALID_NAME;
            memcpy(spec, path, n);
            spec[n] = '\0';
            if (!block_resolve_name(spec, &d, &part))
                return FR_INVALID_DRIVE;
            if (colon[1] == '/') segment = colon + 1;
            else if (colon[1] == '\0') segment = "/";
            else return FR_INVALID_NAME;
            drive = d;
            slot_display = part;
            if (part == 0)
                vol_idx = get_auto_volume(drive, &r);
            else
                vol_idx = get_partition_volume(drive, part, &r);
            if (vol_idx < 0) return r;
        }
    }
    if (vol_idx < 0) {
        /* A bare canonical volume name ("sda", "sda1", "sr0") is accepted
         * as a shortcut for its root: "cd sda1" == "cd sda1:/". */
        const char *q = path;
        int has_sep = 0;
        while (*q) {
            if (*q == '/' || *q == ':') { has_sep = 1; break; }
            ++q;
        }
        if (!has_sep) {
            unsigned d = 0, part = 0;
            if (block_resolve_name(path, &d, &part)) {
                drive = d;
                slot_display = part;
                segment = "/";
                if (part == 0)
                    vol_idx = get_auto_volume(d, &r);
                else
                    vol_idx = get_partition_volume(d, part, &r);
                if (vol_idx < 0) return r;
            }
        }
    }
    if (vol_idx < 0) {
        /* No prefix: the current volume (lazily its drive's auto volume). */
        if (strlen(path) >= PATH_LIMIT) return FR_INVALID_NAME;
        if (cur_vol_idx >= 0 && volume_tab[cur_vol_idx].used &&
            volume_tab[cur_vol_idx].drive == cur_drive) {
            vol_idx = cur_vol_idx;
        } else {
            /* No successful cd yet: the current volume is the boot
             * disk's auto volume (drive 0 on IDE boots, the AHCI slot
             * when UEFI booted from SATA) rather than literal drive 0. */
            unsigned want = (cur_vol_idx >= 0 && volume_tab[cur_vol_idx].used)
                                ? cur_drive : block_boot_slot();
            vol_idx = get_auto_volume(want, &r);
            if (vol_idx < 0) return r;
        }
        drive = volume_tab[vol_idx].drive;
        if (segment != path && segment[0] != '/') {
            /* unreachable: prefixed segments are absolute, handled above */
        }
    } else {
        if (strlen(path) >= FS_PATH_CAP + 8) return FR_INVALID_NAME;
    }

    /* Probe nothing before the volume is mounted. */
    r = ensure_mounted(vol_idx);
    if (r != FR_OK) return r;

    /* Base bare path. Prefixed and absolute paths start at the volume
     * root; relative paths continue in the current directory, which is
     * only meaningful on the current volume (the no-prefix case). */
    if (segment[0] == '/') {
        bare[0] = '/';
        bare[1] = '\0';
    } else {
        memcpy(bare, cur_dir, strlen(cur_dir) + 1);
    }
    len = strlen(bare);

    trailing_slash = strlen(segment) > 0 && segment[strlen(segment) - 1] == '/';
    {
        int allow_space = (volume_tab[vol_idx].kind == FSK_NTFS ||
                           volume_tab[vol_idx].kind == FSK_EXFAT ||
                           volume_tab[vol_idx].kind == FSK_ISO9660 ||
                           volume_tab[vol_idx].kind == FSK_DELTAFS ||
                           volume_tab[vol_idx].kind == FSK_EXT2 ||
                           volume_tab[vol_idx].kind == FSK_EXT3 ||
                           volume_tab[vol_idx].kind == FSK_EXT4);
        p = segment;
        while (*p) {
            const char *start;
            size_t component_len;
            while (*p == '/') ++p;
            if (!*p) break;
            r = check_bare_directory(vol_idx, bare);
            if (r != FR_OK) return r;
            start = p;
            while (*p && *p != '/') {
                unsigned char c = (unsigned char)*p++;
                if ((c <= ' ' && !(allow_space && c == ' ')) || c == ':' ||
                    c == '*' || c == '?' || c == '\\')
                    return FR_INVALID_NAME;
            }
            component_len = (size_t)(p - start);
            if (component_len == 1 && start[0] == '.') continue;
            if (component_len == 2 && start[0] == '.' && start[1] == '.') {
                if (len > 1) {
                    while (len > 1 && bare[len - 1] != '/') --len;
                    if (len > 1) --len;
                    bare[len] = '\0';
                }
                continue;
            }
            if (len + (len > 1 ? 1 : 0) + component_len >= PATH_LIMIT)
                return FR_INVALID_NAME;
            if (len > 1) bare[len++] = '/';
            memcpy(bare + len, start, component_len);
            len += component_len;
            bare[len] = '\0';
        }
    }
    if (check_final_slash && trailing_slash) {
        r = check_bare_directory(vol_idx, bare);
        if (r != FR_OK) return r;
    }

    out->vol_idx = vol_idx;
    out->drive = drive;
    out->slot_display = slot_display;
    memcpy(out->bare, bare, strlen(bare) + 1);
    build_fat_path(&volume_tab[vol_idx], bare, out->fatpath);
    return FR_OK;
}

static void copy_text(char *dst, unsigned capacity, const char *src)
{
    unsigned i = 0;
    if (!dst || !capacity) return;
    while (src && src[i] && i + 1 < capacity) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

static void append_text(char *buf, unsigned capacity, unsigned *len, const char *text)
{
    while (*text && *len + 1 < capacity) buf[(*len)++] = *text++;
    buf[*len] = '\0';
}

static void append_uint(char *buf, unsigned capacity, unsigned *len, unsigned value)
{
    char tmp[12];
    unsigned n = 0;
    if (!value) tmp[n++] = '0';
    while (value) { tmp[n++] = (char)('0' + value % 10); value /= 10; }
    while (n && *len + 1 < capacity) buf[(*len)++] = tmp[--n];
    buf[*len] = '\0';
}

/* Human size from a sector count (512-byte sectors). */
static void format_size(char *buf, unsigned capacity, uint32_t sectors)
{
    unsigned len = 0;
    buf[0] = '\0';
    if (sectors >= 2097152u) {          /* >= 1 GiB */
        append_uint(buf, capacity, &len, sectors / 2097152u);
        append_text(buf, capacity, &len, "G");
    } else if (sectors >= 2048u) {      /* >= 1 MiB */
        append_uint(buf, capacity, &len, sectors / 2048u);
        append_text(buf, capacity, &len, "M");
    } else if (sectors >= 2u) {
        append_uint(buf, capacity, &len, sectors / 2u);
        append_text(buf, capacity, &len, "K");
    } else {
        append_uint(buf, capacity, &len, sectors * 512u);
        append_text(buf, capacity, &len, "B");
    }
}

static void volume_label(int vol_idx, char *buf, unsigned capacity)
{
    fs_volume_t *vol = &volume_tab[vol_idx];
    if (capacity) buf[0] = '\0';
    if (volume_ext_active(vol)) {
        if (ensure_mounted(vol_idx) == FR_OK)
            (void)fs_ext_label(vol->kind, vol->drive, vol->start, vol->count,
                               buf, capacity);
        return;
    }
    if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
        if (!vol->label_ready) {
            vol->label[0] = '\0';
            if (ensure_mounted(vol_idx) == FR_OK)
                (void)delta_ntfs_label(&vol->ntfs, vol->label, sizeof(vol->label));
            vol->label_ready = 1;
        }
        copy_text(buf, capacity, vol->label);
    } else if (volume_is_iso(vol)) {
        if (ensure_mounted(vol_idx) == FR_OK)
            (void)delta_iso_label(&vol->iso, buf, capacity);
    } else if (volume_is_fat(vol)) {
        char tmp[32];
        part_fat_label(vol->drive, vol->start, tmp, sizeof(tmp));
        copy_text(buf, capacity, tmp);
    }
}

static void print_drives(int detailed)
{
    unsigned drive;
    int any = 0;
    for (drive = 0; drive < BLOCK_DRIVE_COUNT; ++drive) {
        char model[48];
        char size[16];
        char disk_name[16];
        char line[192];
        unsigned len;
        const part_table_t *table;
        unsigned i;

        if (!block_present(drive)) continue;
        any = 1;
        block_name(drive, disk_name, sizeof(disk_name));
        if (!disk_name[0]) continue;
        block_model(drive, model, sizeof(model));
        format_size(size, sizeof(size), block_sector_count(drive));
        len = 0;
        line[0] = '\0';
        if (detailed) append_text(line, sizeof(line), &len, "NAME ");
        append_text(line, sizeof(line), &len, disk_name);
        append_text(line, sizeof(line), &len, ": ");
        if (model[0]) append_text(line, sizeof(line), &len, model);
        else append_text(line, sizeof(line), &len, "ATA disk");
        append_text(line, sizeof(line), &len, " ");
        append_text(line, sizeof(line), &len, size);
        if (detailed) {
            append_text(line, sizeof(line), &len,
                        block_kind(drive) == BLOCK_KIND_ATAPI ? " cdrom" : " disk");
        }
        append_text(line, sizeof(line), &len, "\n");
        print(line);

        table = get_table(drive);
        if (!table) continue;
        if (table->is_gpt) print("  GPT partition table\n");
        if (table->whole_disk_fs) {
            int kind = part_probe_fs(drive, 0);
            char label[32];
            char psize[16];
            int idx = get_auto_volume(drive, &(FRESULT){0});
            label[0] = '\0';
            if (idx >= 0) volume_label(idx, label, sizeof(label));
            format_size(psize, sizeof(psize), block_sector_count(drive));
            len = 0; line[0] = '\0';
            append_text(line, sizeof(line), &len, "  ");
            append_text(line, sizeof(line), &len, disk_name);
            append_text(line, sizeof(line), &len, ": ");
            append_text(line, sizeof(line), &len, part_fs_name(kind));
            append_text(line, sizeof(line), &len, " ");
            append_text(line, sizeof(line), &len, psize);
            append_text(line, sizeof(line), &len, " (whole disk)");
            if (label[0]) {
                append_text(line, sizeof(line), &len, " ");
                append_text(line, sizeof(line), &len, label);
            }
            append_text(line, sizeof(line), &len, "\n");
            print(line);
            continue;
        }
        for (i = 0; i < table->count; ++i) {
            const part_entry_t *part = &table->parts[i];
            int kind = part_probe_fs(drive, part->start);
            FRESULT err;
            int idx = get_partition_volume(drive, part->slot, &err);
            char label[32];
            char psize[16];
            label[0] = '\0';
            if (idx >= 0) volume_label(idx, label, sizeof(label));
            format_size(psize, sizeof(psize), part->count);
            len = 0; line[0] = '\0';
            append_text(line, sizeof(line), &len, "  ");
            {
                char pname[24];
                block_part_name(drive, part->slot, pname, sizeof(pname));
                append_text(line, sizeof(line), &len, pname);
            }
            append_text(line, sizeof(line), &len, ": ");
            append_text(line, sizeof(line), &len, part_fs_name(kind));
            append_text(line, sizeof(line), &len, " ");
            append_text(line, sizeof(line), &len, psize);
            if (kind == FSK_NONE)
                append_text(line, sizeof(line), &len, " (unformatted)");
            if (!table->is_gpt) {
                char typebuf[16];
                unsigned tlen = 0;
                typebuf[0] = '\0';
                append_text(typebuf, sizeof(typebuf), &tlen, " type=0x");
                {
                    static const char hex[] = "0123456789ABCDEF";
                    char two[3];
                    two[0] = hex[(part->type >> 4) & 0xF];
                    two[1] = hex[part->type & 0xF];
                    two[2] = '\0';
                    append_text(typebuf, sizeof(typebuf), &tlen, two);
                }
                append_text(line, sizeof(line), &len, typebuf);
            }
            if (label[0]) {
                append_text(line, sizeof(line), &len, " ");
                append_text(line, sizeof(line), &len, label);
            }
            append_text(line, sizeof(line), &len, "\n");
            print(line);
        }
    }
    if (!any) print("No drives found\n");
}

struct ntfs_list_ctx {
    int failed;
};

static int ntfs_list_cb(const char *name, int is_dir, void *ctx)
{
    (void)ctx;
    if (!name || !name[0] || name[0] == '$') return 0; /* hide NTFS system files */
    if (same(name, ".") || same(name, "..")) return 0;
    print(is_dir ? "[dir]  " : "[file] ");
    print(name);
    print("\n");
    return 0;
}

static void print_volume_readonly(void)
{
    output("Read-only filesystem (NTFS and CD/DVD volumes are read-only)\n", VGA_LIGHTRED);
}

/* ISO9660 names arrive decoded (version suffix stripped, Joliet
 * folded to ASCII); "." and ".." are already filtered by the driver. */
static int iso_list_cb(const char *name, int is_dir, void *ctx)
{
    (void)ctx;
    if (!name || !name[0]) return 0;
    print(is_dir ? "[dir]  " : "[file] ");
    print(name);
    print("\n");
    return 0;
}

void fs_set_output(void (*writer)(const char *, unsigned short))
{
    output_writer = writer;
}

/* Case-insensitive compare against a lowercase literal. */
static int same_lower(const char *a, const char *b)
{
    while (*a && *b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca - 'A' + 'a');
        if (ca != cb) return 0;
        ++a; ++b;
    }
    return *a == *b;
}

/* Parse an mkfs target by canonical volume name: "sda1", "sda1:",
 * "sda1:/", "sda", "sda:" (optionally "/dev/sda1:"). Slot 0 means the
 * whole disk. Returns 1 on success. */
static int parse_mkfs_target(const char *arg, unsigned *drive_out,
                             unsigned *slot_out)
{
    char spec[32];
    unsigned n = 0;
    while (*arg == ' ' || *arg == '\t') ++arg;
    if (arg[0] == '/' && arg[1] == 'd' && arg[2] == 'e' &&
        arg[3] == 'v' && arg[4] == '/') {
        const char *pfx = "/dev/";
        while (*pfx && n + 1 < sizeof(spec)) spec[n++] = *pfx++;
        arg += 5;
    }
    while (*arg && *arg != ':' && *arg != '/' && *arg != ' ' && *arg != '\t') {
        if (n + 1 >= sizeof(spec)) return 0;
        spec[n++] = *arg++;
    }
    spec[n] = '\0';
    if (!n) return 0;
    if (*arg == ':') ++arg;
    if (*arg == '/') ++arg;
    while (*arg == ' ' || *arg == '\t') ++arg;
    if (*arg) return 0;
    if (!block_resolve_name(spec, drive_out, slot_out)) return 0;
    if (*drive_out >= BLOCK_DRIVE_COUNT) return 0;
    return 1;
}

/* Keep the MBR partition-type byte in agreement with the filesystem
 * written into the partition: 0x0C (FAT32, LBA) or 0x07 (exFAT/NTFS,
 * IFS). Without this an exFAT volume would keep the FAT32 type that
 * was created for the still-empty partition. Only used for plain
 * MBR primaries (slots 1..4); GPT entries carry a type GUID instead. */
static int update_mbr_partition_type(unsigned drive, unsigned slot,
                                     unsigned char type)
{
    static unsigned char sector[512];
    if (slot < 1 || slot > 4) return 0;
    if (!block_read(drive, 0, sector)) return 0;
    sector[446 + (slot - 1) * 16 + 4] = type;
    return block_write(drive, 0, sector);
}

/* mkfs: format one volume with a filesystem the system knows natively
 * and can write: FAT32 (default), exFAT (both via FatFs f_mkfs) or
 * DeltaFS (drivers/filesystem/deltafs.c, max 8 MiB / 2048 x 4096-byte
 * blocks). NTFS is recognised read-only and HFS/ext are not supported at
 * all, so none of them is offered for formatting. The target is a partition
 * locator ("sda1:"; create it first) or a whole disk
 * without a partition table ("sda:"), which becomes a superfloppy.
 * Unlike the file commands this deliberately does not mount first:
 * a freshly created partition has no filesystem yet. After f_mkfs the
 * drive's cached volumes are dropped, so the next cd/ls re-probes the
 * volume and sees the new FAT32/exFAT filesystem. */
static void do_mkfs(const char *argument)
{
    static unsigned char work[512]; /* one sector: FF_MAX_SS == 512 */
    const char *arg = argument ? argument : "";
    int exfat = 0;
    int deltafs = 0;
    unsigned drive = 0, slot = 0;
    uint32_t start = 0, count = 0;
    const part_table_t *table;
    int vol_idx;
    fs_volume_t *vol;
    MKFS_PARM parm;
    FRESULT r;
    char path[3];

    while (*arg == ' ' || *arg == '\t') ++arg;
    if (arg[0] == '-' && arg[1] == 't' && (arg[2] == ' ' || arg[2] == '\t')) {
        char fstype[16];
        unsigned n = 0;
        arg += 2;
        while (*arg == ' ' || *arg == '\t') ++arg;
        while (*arg && *arg != ' ' && *arg != '\t') {
            if (n + 1 < sizeof(fstype)) fstype[n++] = *arg;
            ++arg;
        }
        fstype[n] = '\0';
        if (same_lower(fstype, "exfat")) exfat = 1;
        else if (same_lower(fstype, "fat32")) exfat = 0;
        else if (same_lower(fstype, "deltafs")) deltafs = 1;
        else {
            print("mkfs: unsupported filesystem (writable modern types: fat32, exfat, deltafs)\n");
            return;
        }
    }
#ifndef DELTAFS_KERNEL
    if (deltafs) {
        print("mkfs: DeltaFS support is not available in this build\n");
        return;
    }
#endif
    if (!parse_mkfs_target(arg, &drive, &slot)) {
        print("mkfs: usage: mkfs [-t fat32|exfat|deltafs] <disk[part]:> (e.g. sda1:)\n");
        return;
    }
    if (drive >= BLOCK_DRIVE_COUNT || !block_present(drive)) {
        print("mkfs: no such drive\n");
        return;
    }
    if (block_kind(drive) == BLOCK_KIND_ATAPI) {
        print("mkfs: CD/DVD drives are read-only media\n");
        return;
    }
    table = get_table(drive);
    if (!table) {
        print("mkfs: no such drive\n");
        return;
    }
    if (slot) {
        unsigned i;
        for (i = 0; i < table->count; ++i) {
            if (table->parts[i].slot == slot) {
                start = table->parts[i].start;
                count = table->parts[i].count;
                break;
            }
        }
        if (!count) {
            print("mkfs: no such partition (create it first)\n");
            return;
        }
    } else {
        if (table->count || table->is_gpt) {
            print("mkfs: drive has a partition table; format a partition (e.g. sda1:)\n");
            return;
        }
        start = 0;
        count = block_sector_count(drive);
    }
    if (!count) {
        print("mkfs: empty volume\n");
        return;
    }

#ifdef DELTAFS_KERNEL
    if (deltafs) {
        deltafs_bdev_t bdev;
        int rc;
        vol_idx = create_volume(drive, start, slot, count, FSK_DELTAFS, 0);
        if (vol_idx < 0) {
            print("mkfs: too many volumes\n");
            return;
        }
        vol = &volume_tab[vol_idx];
        vol->kind = FSK_DELTAFS;
        vol->auto_fallback = 0;
        if (!deltafs_make_bdev(vol, &bdev)) {
            print("mkfs: volume is too small for DeltaFS "
                  "(need at least 32 blocks of 4096 bytes)\n");
            return;
        }
        rc = deltafs_format(&bdev, DFS_FLAG_COW);
        if (rc != DFS_OK) {
            print("mkfs: formatting failed: ");
            deltafs_error(rc);
            fs_invalidate_drive(drive);
            return;
        }
        if (slot && !table->is_gpt &&
            !update_mbr_partition_type(drive, slot, 0x83)) {
            print("mkfs: warning: could not update the partition type\n");
        }
        print("mkfs: volume formatted as DeltaFS");
        if (count / DFS_SECTORS_PER_BLOCK > DFS_MAX_BLOCKS)
            print(" (using the first 2048 blocks, 8 MiB)");
        print("\n");
        fs_invalidate_drive(drive);
        return;
    }
#endif

    vol_idx = create_volume(drive, start, slot, count,
                            exfat ? FSK_EXFAT : FSK_FAT32, 0);
    if (vol_idx < 0) {
        print("mkfs: too many volumes\n");
        return;
    }
    vol = &volume_tab[vol_idx];
    vol->kind = exfat ? FSK_EXFAT : FSK_FAT32;
    vol->auto_fallback = 0;
    if (!assign_fat_logical(vol)) {
        print("mkfs: too many volumes\n");
        return;
    }
    path[0] = (char)('0' + vol->fat_logical);
    path[1] = ':';
    path[2] = '\0';
    if (vol->fat_mounted) {
        (void)f_mount(NULL, path, 0);
        vol->fat_mounted = 0;
    }
    memset(&parm, 0, sizeof(parm));
    /* FM_SFD: the FatFs logical drive already maps to the partition
     * itself (superfloppy view), so f_mkfs must write the boot sector
     * at its sector 0 instead of creating a nested MBR inside it. */
    parm.fmt = (exfat ? FM_EXFAT : FM_FAT32) | FM_SFD;
    parm.n_fat = exfat ? 1 : 2;
    parm.align = 0;
    parm.n_root = 0;
    parm.au_size = 0;
    r = f_mkfs(path, &parm, work, sizeof(work));
    if (r != FR_OK) {
        print("mkfs: formatting failed: ");
        error(r);
        return;
    }
    if (slot && !table->is_gpt &&
        !update_mbr_partition_type(drive, slot, exfat ? 0x07 : 0x0C)) {
        print("mkfs: warning: could not update the partition type\n");
    }
    print("mkfs: volume formatted as ");
    print(exfat ? "exFAT\n" : "FAT32\n");
    /* Drop every cached view of this drive (old volume kind, mounts,
     * cwd inside it); the next access re-probes the new filesystem. */
    fs_invalidate_drive(drive);
}

#ifdef DELTAFS_KERNEL
static void deltafs_fs_command(const char *command, const resolved_t *res,
                               fs_volume_t *vol)
{
    deltafs_t *fs = &vol->dfs;
    int rc = DFS_OK;

    if (same(command, "ls")) {
        static delta_dirent_t entries[128];
        uint32_t ino = 0, count = 0, i;
        deltafs_inode_t in;
        rc = deltafs_resolve_path(fs, res->bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(fs, ino, &in);
        if (rc == DFS_OK && in.type != DFS_INODE_DIR) rc = DFS_ERR_NOTDIR;
        if (rc == DFS_OK) rc = delta_dir_list(fs, ino, entries, 128, &count);
        if (rc != DFS_OK) {
            deltafs_error(rc);
            return;
        }
        for (i = 0; i < count && i < 128; ++i) {
            print(entries[i].type == DFS_INODE_DIR ? "[dir]  " : "[file] ");
            print(entries[i].name);
            print("\n");
        }
        if (count > 128) print("... (more entries not shown)\n");
        return;
    }
    if (same(command, "cat")) {
        static char buf[512];
        delta_file_t file;
        uint32_t ino = 0, got = 0;
        deltafs_inode_t in;
        rc = deltafs_resolve_path(fs, res->bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(fs, ino, &in);
        if (rc == DFS_OK && in.type == DFS_INODE_DIR) {
            output("cat: Is a directory\n", VGA_LIGHTRED);
            return;
        }
        if (rc != DFS_OK) {
            deltafs_error(rc);
            return;
        }
        rc = delta_file_open(fs, res->bare, DFS_O_RDONLY, 0, 0, &file);
        if (rc != DFS_OK) {
            deltafs_error(rc);
            return;
        }
        for (;;) {
            rc = delta_file_read(&file, buf, sizeof(buf) - 1, &got);
            if (rc != DFS_OK) {
                deltafs_error(rc);
                (void)delta_file_close(&file);
                return;
            }
            if (!got) break;
            buf[got] = '\0';
            print(buf);
        }
        (void)delta_file_close(&file);
        return;
    }
    if (same(command, "mkdir")) {
        char parent[PATH_LIMIT];
        char name[DFS_NAME_MAX + 1];
        uint32_t pino = 0, nino = 0;
        deltafs_inode_t in;
        if (!deltafs_split_last(res->bare, parent, sizeof(parent), name,
                                sizeof(name))) {
            deltafs_error(DFS_ERR_NAMETOOLONG);
            return;
        }
        rc = deltafs_resolve_path(fs, parent, &pino);
        if (rc == DFS_OK) rc = deltafs_get_inode(fs, pino, &in);
        if (rc == DFS_OK && in.type != DFS_INODE_DIR) rc = DFS_ERR_NOTDIR;
        if (rc == DFS_OK) rc = delta_dir_create(fs, pino, name, &nino);
        if (rc != DFS_OK) deltafs_error(rc);
        return;
    }
    if (same(command, "touch")) {
        delta_file_t file;
        rc = delta_file_open(fs, res->bare, DFS_O_CREAT | DFS_O_WRONLY, 6, 0,
                             &file);
        if (rc == DFS_OK) rc = delta_file_close(&file);
        if (rc != DFS_OK) deltafs_error(rc);
        return;
    }
    if (same(command, "rm -rf")) {
        uint32_t ino = 0;
        deltafs_inode_t in;
        rc = deltafs_resolve_path(fs, res->bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(fs, ino, &in);
        if (rc == DFS_OK && in.type == DFS_INODE_DIR)
            rc = delta_dir_delete_recursive(fs, res->bare);
        else if (rc == DFS_OK)
            rc = delta_file_delete(fs, res->bare);
        if (rc != DFS_OK) deltafs_error(rc);
        return;
    }
    if (same(command, "rm")) {
        uint32_t ino = 0;
        deltafs_inode_t in;
        rc = deltafs_resolve_path(fs, res->bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(fs, ino, &in);
        if (rc == DFS_OK && in.type == DFS_INODE_DIR) {
            print("rm: directory requires rm -rf\n");
            return;
        }
        if (rc == DFS_OK) rc = delta_file_delete(fs, res->bare);
        if (rc != DFS_OK) deltafs_error(rc);
        return;
    }
    deltafs_error(DFS_ERR_NOTSUP);
}
#endif

static void ext_print_entry(const char *name, uint32_t size, int is_dir, void *ctx)
{
    (void)size; (void)ctx;
    print(is_dir ? "[dir]  " : "[file] ");
    print(name);
    print("\n");
}

static void ext_print_file(fs_volume_t *vol, const char *path)
{
    uint64_t size = 0;
    int is_dir = 0;
    uint32_t off = 0;
    if (!fs_ext_stat(vol->kind, vol->drive, vol->start, vol->count,
                     path, &size, &is_dir, 0, 0) || is_dir) {
        print("cat: file not found\n");
        return;
    }
    while ((uint64_t)off < size) {
        char buf[513];
        uint32_t got = 0;
        uint32_t want = (size - off) > 512u ? 512u : (uint32_t)(size - off);
        if (fs_ext_read(vol->kind, vol->drive, vol->start, vol->count,
                        path, off, buf, want, &got) != 0 || got == 0)
            break;
        buf[got] = '\0';
        output(buf, COLOR_DEFAULT);
        off += got;
    }
}

void fs_command(const char *command, const char *argument)
{
    int list = same(command, "ls");
    int recursive = same(command, "rm -rf");
    int cat = same(command, "cat");
    FRESULT r;
    resolved_t res;
    fs_volume_t *vol;

    if (same(command, "drives")) { print_drives(0); return; }
    if (same(command, "lsblk")) { print_drives(1); return; }
    if (same(command, "mkfs")) { do_mkfs(argument); return; }

    if (!argument || !*argument) {
        if (!list) { print("Missing path.\n"); return; }
        argument = ".";
    }
    if ((recursive || same(command, "rm")) && ends_in_dot_component(argument)) {
        print("rm: refusing to remove . or ..\n");
        return;
    }
    r = resolve_path(argument, &res, !same(command, "mkdir"));
    if (r != FR_OK) { error(r); return; }
    vol = &volume_tab[res.vol_idx];

    if (volume_is_readonly_fs(vol) && !list && !cat) {
        print_volume_readonly();
        return;
    }
    if (!list && !cat && res.bare[1] == '\0') {
        print("Cannot modify the root directory.\n");
        return;
    }
    if (volume_ext_active(vol)) {
        if (list) {
            if (!fs_ext_list(vol->kind, vol->drive, vol->start, vol->count,
                             res.bare, ext_print_entry, 0))
                error(FR_NO_PATH);
            return;
        }
        if (cat) {
            ext_print_file(vol, res.bare);
            return;
        }
        if (same(command, "mkdir")) {
            if (fs_ext_mkdir(vol->kind, vol->drive, vol->start, vol->count,
                             res.bare) != 0)
                error(FR_DENIED);
            return;
        }
        if (same(command, "touch")) {
            if (fs_ext_write(vol->kind, vol->drive, vol->start, vol->count,
                             res.bare, 0, 0, 0, 1) != 0)
                error(FR_DENIED);
            return;
        }
        if (same(command, "rm") || recursive) {
            if (fs_ext_unlink(vol->kind, vol->drive, vol->start, vol->count,
                              res.bare) != 0)
                error(FR_DENIED);
            return;
        }
        return;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        deltafs_fs_command(command, &res, vol);
        return;
    }
#endif

    if (list) {
        if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
            struct ntfs_list_ctx ctx;
            ctx.failed = 0;
            if (!delta_ntfs_list(&vol->ntfs, res.bare, ntfs_list_cb, &ctx))
                error(FR_NO_PATH);
            return;
        }
        if (volume_is_iso(vol)) {
            if (!delta_iso_list(&vol->iso, res.bare, iso_list_cb, 0))
                error(FR_NO_PATH);
            return;
        }
        {
            DIR dir;
            static FILINFO info;
            r = f_opendir(&dir, res.fatpath);
            if (r == FR_OK) {
                while ((r = f_readdir(&dir, &info)) == FR_OK && info.fname[0]) {
                    if (info.fattrib & AM_DIR) print("[dir]  ");
                    else print("[file] ");
                    print(info.fname);
                    print("\n");
                }
                FRESULT close_result = f_closedir(&dir);
                if (r == FR_OK) r = close_result;
            }
        }
    } else if (cat) {
        if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
            int is_dir = 0;
            delta_ntfs_file_t *file = 0;
            static char buf[512];
            if (!delta_ntfs_stat(&vol->ntfs, res.bare, &is_dir, NULL)) {
                error(FR_NO_PATH);
                return;
            }
            if (is_dir) {
                output("cat: Is a directory\n", VGA_LIGHTRED);
                return;
            }
            if (!delta_ntfs_open_file(&vol->ntfs, res.bare, &file)) {
                error(FR_NO_PATH);
                return;
            }
            for (;;) {
                int n = delta_ntfs_read_file(file, buf, sizeof(buf));
                if (n < 0) {
                    delta_ntfs_close_file(file);
                    output("cat: read error\n", VGA_LIGHTRED);
                    return;
                }
                if (n == 0) break;
                buf[n] = '\0';
                print(buf);
            }
            delta_ntfs_close_file(file);
            return;
        }
        if (volume_is_iso(vol)) {
            int is_dir = 0;
            static delta_iso_file_t iso_file;
            static char buf[512];
            if (!delta_iso_stat(&vol->iso, res.bare, &is_dir, NULL)) {
                error(FR_NO_PATH);
                return;
            }
            if (is_dir) {
                output("cat: Is a directory\n", VGA_LIGHTRED);
                return;
            }
            if (!delta_iso_open_file(&vol->iso, res.bare, &iso_file)) {
                error(FR_NO_PATH);
                return;
            }
            for (;;) {
                int n = delta_iso_read_file(&iso_file, buf, sizeof(buf));
                if (n < 0) {
                    output("cat: read error\n", VGA_LIGHTRED);
                    return;
                }
                if (n == 0) break;
                buf[n] = '\0';
                print(buf);
            }
            delta_iso_close_file(&iso_file);
            return;
        }
        {
            FILINFO info;
            FIL file;
            static char buf[512];
            r = f_stat(res.fatpath, &info);
            if (r != FR_OK) { error(r); return; }
            if (info.fattrib & AM_DIR) {
                output("cat: Is a directory\n", VGA_LIGHTRED);
                return;
            }
            r = f_open(&file, res.fatpath, FA_READ);
            if (r == FR_OK) {
                UINT n = 0;
                do {
                    r = f_read(&file, buf, sizeof(buf) - 1, &n);
                    if (r == FR_OK && n) {
                        buf[n] = '\0';
                        print(buf);
                    }
                } while (r == FR_OK && n > 0);
                FRESULT close_result = f_close(&file);
                if (r == FR_OK) r = close_result;
            }
        }
    } else if (same(command, "mkdir")) {
        r = f_mkdir(res.fatpath);
    } else if (same(command, "touch")) {
        FIL file;
        r = f_open(&file, res.fatpath, FA_WRITE | FA_OPEN_ALWAYS);
        if (r == FR_OK) r = f_close(&file);
    } else if (recursive) {
        char copy[FS_PATH_CAP];
        memcpy(copy, res.fatpath, strlen(res.fatpath) + 1);
        r = remove_tree(copy, 0);
    } else {
        FILINFO info;
        r = f_stat(res.fatpath, &info);
        if (r == FR_OK && (info.fattrib & AM_DIR)) {
            print("rm: directory requires rm -rf\n");
            return;
        }
        if (r == FR_OK) r = f_unlink(res.fatpath);
    }
    if (r != FR_OK) error(r);
}

int fs_change_dir(const char *path)
{
    fs_storage_init();
    resolved_t res;
    FRESULT r = resolve_path(path && *path ? path : "/", &res, 1);
    if (r == FR_OK) r = check_bare_directory(res.vol_idx, res.bare);
    if (r != FR_OK) {
        print("cd: ");
        print(path && *path ? path : "/");
        print(": ");
        error(r);
        return 0;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(&volume_tab[res.vol_idx]))
        (void)delta_dir_change(&volume_tab[res.vol_idx].dfs, res.bare);
#endif
    cur_vol_idx = res.vol_idx;
    cur_drive = res.drive;
    cur_slot = res.slot_display;
    memcpy(cur_dir, res.bare, strlen(res.bare) + 1);
    return 1;
}

const char *fs_get_cur_dir(void)
{
    fs_storage_init();
    return cur_dir; /* bare path, no drive prefix */
}

unsigned fs_get_cur_drive(void)
{
    fs_storage_init();
    /* Before the first successful cd the current volume is the boot
     * disk (see resolve_path), which may be an AHCI slot, not drive 0. */
    if (cur_vol_idx >= 0 && volume_tab[cur_vol_idx].used) return cur_drive;
    return block_boot_slot();
}

unsigned fs_get_cur_slot(void)
{
    fs_storage_init();
    return cur_slot;
}

void fs_invalidate_drive(unsigned drive)
{
    fs_storage_init();
    unsigned i;
    int was_current = 0;
    if (drive >= BLOCK_DRIVE_COUNT) return;
    if (cur_vol_idx >= 0 && volume_tab[cur_vol_idx].used &&
        volume_tab[cur_vol_idx].drive == drive)
        was_current = 1;
    for (i = 0; i < FS_MAX_VOLUMES; ++i) {
        fs_volume_t *vol = &volume_tab[i];
        if (!vol->used || vol->drive != drive) continue;
        if (vol->fat_mounted && vol->fat_logical >= 0) {
            char p[3];
            p[0] = (char)('0' + vol->fat_logical);
            p[1] = ':';
            p[2] = '\0';
            (void)f_mount(NULL, p, 0);
        }
        if (vol->fat_logical >= 0) {
            delta_fatmap_physical[vol->fat_logical] = -1;
            delta_fatmap_offset[vol->fat_logical] = 0;
            delta_fatmap_size[vol->fat_logical] = 0;
        }
        if (vol->ntfs_mounted) delta_ntfs_unmount(&vol->ntfs);
#ifdef DELTAFS_KERNEL
        if (vol->dfs_mounted) deltafs_unmount(&vol->dfs);
#endif
        memset(vol, 0, sizeof(*vol));
        vol->fat_logical = -1;
    }
    auto_volume[drive] = -1;
    part_table_valid[drive] = 0;
    memset(&part_tables[drive], 0, sizeof(part_tables[drive]));
    if (was_current) {
        cur_vol_idx = -1;
        cur_slot = 0;
        cur_dir[0] = '/';
        cur_dir[1] = '\0';
        /* cur_drive (physical) intentionally unchanged */
    }
}

int fs_read_file_full(const char *path, void *buffer, unsigned capacity,
                      unsigned *out_len)
{
    fs_storage_init();
    resolved_t res;
    fs_volume_t *vol;
    FRESULT r;

    if (!path || !buffer || !capacity) return 0;
    if (out_len) *out_len = 0;
    r = resolve_path(path, &res, 0);
    if (r != FR_OK) return 0;
    vol = &volume_tab[res.vol_idx];

    if (volume_ext_active(vol)) {
        uint64_t size = 0;
        int is_dir = 0;
        uint32_t total = 0;
        if (!fs_ext_stat(vol->kind, vol->drive, vol->start, vol->count,
                         res.bare, &size, &is_dir, 0, 0) || is_dir ||
            size > capacity)
            return 0;
        while ((uint64_t)total < size) {
            uint32_t got = 0;
            uint32_t want = (size - total) > FS_RPC_MAX_RESP
                                ? FS_RPC_MAX_RESP
                                : (uint32_t)(size - total);
            if (fs_ext_read(vol->kind, vol->drive, vol->start, vol->count,
                            res.bare, total, (char *)buffer + total, want,
                            &got) != 0 || got == 0)
                return 0;
            total += got;
        }
        if (out_len) *out_len = total;
        return 1;
    }

    if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
        int is_dir = 0;
        uint64_t size = 0;
        delta_ntfs_file_t *file = 0;
        unsigned total = 0;
        if (!delta_ntfs_stat(&vol->ntfs, res.bare, &is_dir, &size) || is_dir)
            return 0;
        if (size > capacity) return 0;
        if (!delta_ntfs_open_file(&vol->ntfs, res.bare, &file)) return 0;
        for (;;) {
            int n;
            if (total >= capacity) break;
            n = delta_ntfs_read_file(file, (char *)buffer + total,
                                     capacity - total);
            if (n < 0) {
                delta_ntfs_close_file(file);
                return 0;
            }
            if (n == 0) break;
            total += (unsigned)n;
        }
        delta_ntfs_close_file(file);
        if (out_len) *out_len = total;
        return 1;
    }

    if (volume_is_iso(vol)) {
        static delta_iso_file_t iso_file;
        int is_dir = 0;
        uint64_t size = 0;
        unsigned total = 0;
        if (!delta_iso_stat(&vol->iso, res.bare, &is_dir, &size) || is_dir)
            return 0;
        if (size > capacity) return 0;
        if (!delta_iso_open_file(&vol->iso, res.bare, &iso_file)) return 0;
        for (;;) {
            int n;
            if (total >= capacity) break;
            n = delta_iso_read_file(&iso_file, (char *)buffer + total,
                                    capacity - total);
            if (n < 0) {
                delta_iso_close_file(&iso_file);
                return 0;
            }
            if (n == 0) break;
            total += (unsigned)n;
        }
        delta_iso_close_file(&iso_file);
        if (out_len) *out_len = total;
        return 1;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        deltafs_inode_t in;
        delta_file_t file;
        uint32_t ino = 0, got = 0;
        unsigned total = 0;
        int rc = deltafs_resolve_path(&vol->dfs, res.bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(&vol->dfs, ino, &in);
        if (rc != DFS_OK || in.type != DFS_INODE_FILE) return 0;
        if (in.size > capacity) return 0;
        rc = delta_file_open(&vol->dfs, res.bare, DFS_O_RDONLY, 0, 0, &file);
        if (rc != DFS_OK) return 0;
        while (total < in.size) {
            rc = delta_file_read(&file, (char *)buffer + total,
                                 in.size - total, &got);
            if (rc != DFS_OK || got == 0) break;
            total += got;
        }
        (void)delta_file_close(&file);
        if (rc != DFS_OK) return 0;
        if (out_len) *out_len = total;
        return 1;
    }
#endif

    {
        FILINFO info;
        FIL file;
        unsigned total = 0;
        r = f_stat(res.fatpath, &info);
        if (r != FR_OK || (info.fattrib & AM_DIR)) return 0;
        if (info.fsize > capacity) return 0;
        r = f_open(&file, res.fatpath, FA_READ);
        if (r != FR_OK) return 0;
        while (total < info.fsize) {
            UINT n = 0;
            unsigned want = (unsigned)info.fsize - total;
            if (want > 4096) want = 4096;
            r = f_read(&file, (char *)buffer + total, want, &n);
            if (r != FR_OK || n == 0) {
                f_close(&file);
                return 0;
            }
            total += n;
        }
        f_close(&file);
        if (out_len) *out_len = total;
        return 1;
    }
}

int fs_stat_path(const char *path, uint32_t *size, int *is_dir)
{
    fs_storage_init();
    resolved_t res;
    fs_volume_t *vol;
    FRESULT r;

    if (!path) return 0;
    r = resolve_path(path, &res, 0);
    if (r != FR_OK) return 0;
    vol = &volume_tab[res.vol_idx];

    if (volume_ext_active(vol)) {
        int dir = 0;
        uint64_t sz = 0;
        if (!fs_ext_stat(vol->kind, vol->drive, vol->start, vol->count,
                         res.bare, &sz, &dir, 0, 0)) return 0;
        if (is_dir) *is_dir = dir;
        if (size) *size = sz > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sz;
        return 1;
    }
    if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
        int dir = 0;
        uint64_t sz = 0;
        if (!delta_ntfs_stat(&vol->ntfs, res.bare, &dir, &sz)) return 0;
        if (is_dir) *is_dir = dir;
        if (size) *size = sz > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sz;
        return 1;
    }
    if (volume_is_iso(vol)) {
        int dir = 0;
        uint64_t sz = 0;
        if (!delta_iso_stat(&vol->iso, res.bare, &dir, &sz)) return 0;
        if (is_dir) *is_dir = dir;
        if (size) *size = sz > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sz;
        return 1;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        uint32_t ino = 0;
        deltafs_inode_t in;
        int rc = deltafs_resolve_path(&vol->dfs, res.bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(&vol->dfs, ino, &in);
        if (rc != DFS_OK) return 0;
        if (is_dir) *is_dir = in.type == DFS_INODE_DIR ? 1 : 0;
        if (size) *size = in.type == DFS_INODE_FILE ? in.size : 0;
        return 1;
    }
#endif
    if (!volume_is_fat(vol)) return 0;

    {
        FILINFO info;
        r = f_stat(res.fatpath, &info);
        if (r != FR_OK) return 0;
        if (is_dir) *is_dir = (info.fattrib & AM_DIR) ? 1 : 0;
        if (size) *size = (uint32_t)info.fsize;
        return 1;
    }
}

static int32_t fs_days_from_civil(int y, unsigned m, unsigned d)
{
    int32_t era;
    unsigned yoe;
    unsigned doy;
    unsigned doe;
    int m2;

    y -= m <= 2u;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = (unsigned)(y - era * 400);
    m2 = (int)m + (m > 2u ? -3 : 9);
    doy = (unsigned)((153 * m2 + 2) / 5) + d - 1u;
    doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int32_t)doe - 719468;
}

static uint32_t fs_fat_datetime_to_unix(WORD fdate, WORD ftime)
{
    unsigned year, month, day, hour, minute, second;
    int32_t days;
    int64_t t;

    if (!fdate)
        return 0;
    day = fdate & 31u;
    month = (fdate >> 5) & 15u;
    year = 1980u + ((fdate >> 9) & 127u);
    hour = (ftime >> 11) & 31u;
    minute = (ftime >> 5) & 63u;
    second = (ftime & 31u) * 2u;
    if (month < 1u || month > 12u || day < 1u || day > 31u ||
        hour > 23u || minute > 59u || second > 59u)
        return 0;
    days = fs_days_from_civil((int)year, month, day);
    t = (int64_t)days * 86400 + (int64_t)hour * 3600 +
        (int64_t)minute * 60 + (int64_t)second;
    return t > 0 ? (uint32_t)t : 0;
}

static uint32_t fs_fat_attrib_to_flags(BYTE fattrib)
{
    uint32_t flags = 0;

    if (fattrib & AM_RDO)
        flags |= FS_ATTR_READONLY;
    if (fattrib & AM_HID)
        flags |= FS_ATTR_HIDDEN;
    if (fattrib & AM_SYS)
        flags |= FS_ATTR_SYSTEM;
    if (fattrib & AM_DIR)
        flags |= FS_ATTR_DIRECTORY;
    if (fattrib & AM_ARC)
        flags |= FS_ATTR_ARCHIVE;
    return flags;
}

int fs_stat_detailed(const char *path, fs_stat_info_t *out)
{
    fs_storage_init();
    resolved_t res;
    fs_volume_t *vol;
    FRESULT r;

    if (!path || !out)
        return 0;
    memset(out, 0, sizeof(*out));
    r = resolve_path(path, &res, 0);
    if (r != FR_OK)
        return 0;
    vol = &volume_tab[res.vol_idx];
    out->kind = (uint8_t)vol->kind;
    out->readonly = volume_is_readonly_fs(vol) ? 1 : 0;

    if (volume_ext_active(vol)) {
        int dir = 0;
        uint64_t sz = 0;
        uint32_t attrib = 0, mtime = 0;
        if (!fs_ext_stat(vol->kind, vol->drive, vol->start, vol->count,
                         res.bare, &sz, &dir, &attrib, &mtime))
            return 0;
        out->is_dir = dir ? 1 : 0;
        out->size = sz > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sz;
        out->attrib = attrib;
        out->mtime = mtime;
        return 1;
    }
    if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
        int dir = 0;
        uint64_t sz = 0;
        if (!delta_ntfs_stat(&vol->ntfs, res.bare, &dir, &sz))
            return 0;
        out->is_dir = dir ? 1 : 0;
        out->size = sz > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sz;
        out->attrib = dir ? FS_ATTR_DIRECTORY : 0;
        return 1;
    }
    if (volume_is_iso(vol)) {
        int dir = 0;
        uint64_t sz = 0;
        if (!delta_iso_stat(&vol->iso, res.bare, &dir, &sz))
            return 0;
        out->is_dir = dir ? 1 : 0;
        out->size = sz > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)sz;
        out->attrib = dir ? FS_ATTR_DIRECTORY : 0;
        return 1;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        uint32_t ino = 0;
        deltafs_inode_t in;
        int rc = deltafs_resolve_path(&vol->dfs, res.bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(&vol->dfs, ino, &in);
        if (rc != DFS_OK) return 0;
        out->is_dir = in.type == DFS_INODE_DIR ? 1 : 0;
        out->size = in.type == DFS_INODE_FILE ? in.size : 0;
        out->attrib = out->is_dir ? FS_ATTR_DIRECTORY : 0;
        out->mtime = in.mtime;
        out->ctime = in.ctime;
        return 1;
    }
#endif
    if (!volume_is_fat(vol))
        return 0;
    {
        FILINFO info;
        r = f_stat(res.fatpath, &info);
        if (r != FR_OK)
            return 0;
        out->is_dir = (info.fattrib & AM_DIR) ? 1 : 0;
        out->size = (uint32_t)info.fsize;
        out->attrib = fs_fat_attrib_to_flags(info.fattrib);
        out->mtime = fs_fat_datetime_to_unix(info.fdate, info.ftime);
        out->ctime = 0;
        return 1;
    }
}

int fs_volume_stat(unsigned drive, unsigned slot, fs_volume_stat_t *out)
{
    fs_storage_init();
    FRESULT err = FR_OK;
    int idx;
    fs_volume_t *vol;

    if (!out || drive >= BLOCK_DRIVE_COUNT)
        return 0;
    memset(out, 0, sizeof(*out));
    if (!block_present(drive))
        return 0;
    if (slot == 0)
        idx = get_auto_volume(drive, &err);
    else
        idx = get_partition_volume(drive, slot, &err);
    if (idx < 0)
        return 0;
    vol = &volume_tab[idx];
    if (ensure_mounted(idx) != FR_OK)
        return 0;
    out->drive = vol->drive;
    out->slot = slot;
    out->sectors = vol->count;
    out->kind = (uint8_t)vol->kind;
    out->readonly = volume_is_readonly_fs(vol) ? 1 : 0;
    volume_label(idx, out->label, sizeof(out->label));
    return 1;
}

int fs_unlink_path(const char *path)
{
    fs_storage_init();
    resolved_t res;
    fs_volume_t *vol;
    FRESULT r;

    if (!path) return 0;
    r = resolve_path(path, &res, 0);
    if (r != FR_OK) return 0;
    vol = &volume_tab[res.vol_idx];
    if (volume_ext_active(vol)) {
        if (volume_is_readonly_fs(vol)) return 0;
        return fs_ext_unlink(vol->kind, vol->drive, vol->start, vol->count,
                             res.bare) == 0;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        uint32_t ino = 0;
        deltafs_inode_t in;
        int rc = deltafs_resolve_path(&vol->dfs, res.bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(&vol->dfs, ino, &in);
        if (rc != DFS_OK) return 0;
        if (in.type == DFS_INODE_DIR) {
            char parent[PATH_LIMIT];
            char name[DFS_NAME_MAX + 1];
            uint32_t pino = 0;
            if (!deltafs_split_last(res.bare, parent, sizeof(parent), name,
                                    sizeof(name)))
                return 0;
            rc = deltafs_resolve_path(&vol->dfs, parent, &pino);
            if (rc != DFS_OK) return 0;
            return delta_dir_delete(&vol->dfs, pino, name) == DFS_OK;
        }
        return delta_file_delete(&vol->dfs, res.bare) == DFS_OK;
    }
#endif
    if (volume_is_readonly_fs(vol) || !volume_is_fat(vol)) return 0;
    return f_unlink(res.fatpath) == FR_OK;
}

int fs_mkdir_path(const char *path)
{
    fs_storage_init();
    resolved_t res;
    fs_volume_t *vol;
    FRESULT r;

    if (!path) return 0;
    r = resolve_path(path, &res, 0);
    if (r != FR_OK) return 0;
    vol = &volume_tab[res.vol_idx];
    if (volume_ext_active(vol)) {
        if (volume_is_readonly_fs(vol)) return 0;
        return fs_ext_mkdir(vol->kind, vol->drive, vol->start, vol->count,
                            res.bare) == 0;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        char parent[PATH_LIMIT];
        char name[DFS_NAME_MAX + 1];
        uint32_t pino = 0, nino = 0;
        int rc;
        if (!deltafs_split_last(res.bare, parent, sizeof(parent), name,
                                sizeof(name)))
            return 0;
        rc = deltafs_resolve_path(&vol->dfs, parent, &pino);
        if (rc != DFS_OK) return 0;
        return delta_dir_create(&vol->dfs, pino, name, &nino) == DFS_OK;
    }
#endif
    if (volume_is_readonly_fs(vol) || !volume_is_fat(vol)) return 0;
    return f_mkdir(res.fatpath) == FR_OK;
}

int fs_rename_path(const char *old_path, const char *new_path)
{
    fs_storage_init();
    resolved_t src;
    resolved_t dst;
    fs_volume_t *vol;
    FRESULT r;

    if (!old_path || !new_path) return 0;
    r = resolve_path(old_path, &src, 0);
    if (r != FR_OK) return 0;
    r = resolve_path(new_path, &dst, 0);
    if (r != FR_OK) return 0;
    if (src.vol_idx != dst.vol_idx) return 0;
    vol = &volume_tab[src.vol_idx];
    if (volume_ext_active(vol)) {
        if (volume_is_readonly_fs(vol)) return 0;
        return fs_ext_rename(vol->kind, vol->drive, vol->start, vol->count,
                             src.bare, dst.bare) == 0;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol))
        return 0; /* DeltaFS API has no rename operation yet */
#endif
    if (volume_is_readonly_fs(vol) || !volume_is_fat(vol)) return 0;
    return f_rename(src.fatpath, dst.fatpath) == FR_OK;
}

int fs_write_file_full(const char *path, const void *buffer, unsigned length)
{
    fs_storage_init();
    resolved_t res;
    fs_volume_t *vol;
    FRESULT r;
    FIL file;
    unsigned written = 0;

    if (!path || !buffer) return 0;
    r = resolve_path(path, &res, 0);
    if (r != FR_OK) return 0;
    vol = &volume_tab[res.vol_idx];
    if (volume_is_readonly_fs(vol))
        return 0; /* NTFS and ISO9660 are read-only in DeltaOS */
    if (volume_ext_active(vol)) {
        unsigned off = 0;
        if (length == 0)
            return fs_ext_write(vol->kind, vol->drive, vol->start, vol->count,
                                res.bare, 0, 0, 0, 1) == 0;
        while (off < length) {
            unsigned chunk = length - off;
            if (chunk > 2048u) chunk = 2048u;
            if (fs_ext_write(vol->kind, vol->drive, vol->start, vol->count,
                             res.bare, off, (const char *)buffer + off, chunk,
                             off == 0) != 0)
                return 0;
            off += chunk;
        }
        return 1;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        delta_file_t file;
        uint32_t wrote = 0, done = 0;
        int rc = delta_file_open(&vol->dfs, res.bare,
                                 DFS_O_CREAT | DFS_O_TRUNC | DFS_O_WRONLY,
                                 6, 0, &file);
        if (rc != DFS_OK) return 0;
        while (wrote < length) {
            rc = delta_file_write(&file, (const char *)buffer + wrote,
                                  length - wrote, &done);
            if (rc != DFS_OK || done == 0) {
                (void)delta_file_close(&file);
                return 0;
            }
            wrote += done;
        }
        return delta_file_close(&file) == DFS_OK;
    }
#endif

    r = f_open(&file, res.fatpath, FA_WRITE | FA_CREATE_ALWAYS);
    if (r != FR_OK) return 0;
    while (written < length) {
        UINT n = 0;
        unsigned want = length - written;
        if (want > 4096) want = 4096;
        r = f_write(&file, (const char *)buffer + written, want, &n);
        if (r != FR_OK || n == 0) {
            f_close(&file);
            return 0;
        }
        written += n;
    }
    return f_close(&file) == FR_OK;
}

void fs_format_cur_locator(char *buffer, unsigned capacity)
{
    fs_storage_init();
    unsigned len = 0;
    char name[24];
    if (!buffer || !capacity) return;
    buffer[0] = '\0';
    block_part_name(cur_drive, cur_slot, name, sizeof(name));
    append_text(buffer, capacity, &len, name);
    append_text(buffer, capacity, &len, ":");
    append_text(buffer, capacity, &len, cur_dir);
}

typedef struct {
    fs_list_cb cb;
    void *ctx;
} fs_list_adapter_t;

static int ntfs_list_adapter(const char *name, int is_dir, void *ctx)
{
    fs_list_adapter_t *a = (fs_list_adapter_t *)ctx;
    if (!name || !name[0] || same(name, ".") || same(name, "..")) return 0;
    a->cb(name, 0, is_dir ? 1 : 0, a->ctx);
    return 0;
}

static void fs_ext_list_adapter(const char *name, uint32_t size, int is_dir,
                                void *ctx)
{
    fs_list_adapter_t *a = (fs_list_adapter_t *)ctx;
    if (!a || !a->cb) return;
    a->cb(name, size, is_dir ? 1 : 0, a->ctx);
}

static int iso_list_adapter(const char *name, int is_dir, void *ctx)
{
    fs_list_adapter_t *a = (fs_list_adapter_t *)ctx;
    if (!name || !name[0] || same(name, ".") || same(name, "..")) return 0;
    a->cb(name, 0, is_dir ? 1 : 0, a->ctx);
    return 0;
}

int fs_list_dir(const char *path, fs_list_cb cb, void *ctx)
{
    fs_storage_init();
    resolved_t res;
    fs_volume_t *vol;
    FRESULT r;

    if (!path || !cb) return 0;
    r = resolve_path(path, &res, 0);
    if (r != FR_OK) return 0;
    vol = &volume_tab[res.vol_idx];

    if (volume_ext_active(vol)) {
        fs_list_adapter_t a;
        a.cb = cb;
        a.ctx = ctx;
        return fs_ext_list(vol->kind, vol->drive, vol->start, vol->count,
                           res.bare, fs_ext_list_adapter, &a) ? 1 : 0;
    }
    if (vol->kind == FSK_NTFS && !vol->auto_fallback) {
        fs_list_adapter_t a;
        a.cb = cb;
        a.ctx = ctx;
        return delta_ntfs_list(&vol->ntfs, res.bare, ntfs_list_adapter, &a) ? 1 : 0;
    }
    if (volume_is_iso(vol)) {
        fs_list_adapter_t a;
        a.cb = cb;
        a.ctx = ctx;
        return delta_iso_list(&vol->iso, res.bare, iso_list_adapter, &a) ? 1 : 0;
    }
#ifdef DELTAFS_KERNEL
    if (volume_is_deltafs(vol)) {
        static delta_dirent_t entries[128];
        uint32_t ino = 0, count = 0, i;
        deltafs_inode_t in;
        int rc = deltafs_resolve_path(&vol->dfs, res.bare, &ino);
        if (rc == DFS_OK) rc = deltafs_get_inode(&vol->dfs, ino, &in);
        if (rc != DFS_OK || in.type != DFS_INODE_DIR) return 0;
        rc = delta_dir_list(&vol->dfs, ino, entries, 128, &count);
        if (rc != DFS_OK) return 0;
        for (i = 0; i < count && i < 128; ++i) {
            if (same(entries[i].name, ".") || same(entries[i].name, ".."))
                continue;
            cb(entries[i].name, 0,
               entries[i].type == DFS_INODE_DIR ? 1 : 0, ctx);
        }
        return 1;
    }
#endif
    if (!volume_is_fat(vol)) return 0;

    {
        DIR dir;
        static FILINFO info;
        r = f_opendir(&dir, res.fatpath);
        if (r != FR_OK) return 0;
        while ((r = f_readdir(&dir, &info)) == FR_OK && info.fname[0]) {
            if (same(info.fname, ".") || same(info.fname, "..")) continue;
            cb(info.fname, (uint32_t)info.fsize,
               (info.fattrib & AM_DIR) ? 1 : 0, ctx);
        }
        {
            FRESULT close_result = f_closedir(&dir);
            if (r == FR_OK) r = close_result;
        }
        return r == FR_OK ? 1 : 0;
    }
}
