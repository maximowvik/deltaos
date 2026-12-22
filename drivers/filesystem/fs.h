#ifndef DELTA_FS_H
#define DELTA_FS_H

#include <stdint.h>
/* 127 path bytes, plus a volume prefix ("sda1:" etc.) and the NUL. */
#define FS_PATH_CAP 160
#define FS_DRIVE_COUNT 21 /* mirrors BLOCK_DRIVE_COUNT (block.h): IDE + AHCI + floppy + RAID + RAM ISO + external */
void fs_set_output(void (*writer)(const char *text, unsigned short color));
void fs_command(const char *command, const char *argument);
/* Returns nonzero only when the current directory was changed successfully. */
int fs_change_dir(const char *path);
const char *fs_get_cur_dir(void);
/* Physical IDE drive (0..3) owning the current directory:
 * 0 = primary master, 1 = secondary master, 2 = primary slave,
 * 3 = secondary slave. */
unsigned fs_get_cur_drive(void);
/* Partition number of the current volume for display paths:
 * 0 = whole-disk/auto volume ("sda:/..."), >=1 = partition ("sda1:/..."). */
unsigned fs_get_cur_slot(void);
/* Always-explicit name-based locator of the current directory
 * ("sda:/bare" or "sda1:/bare"), suitable as a cd argument. */
void fs_format_cur_locator(char *buffer, unsigned capacity);
/* Drop every cached volume/table for a physical drive (after its
 * partition table was rewritten) and reset the cwd if it was on it. */
void fs_invalidate_drive(unsigned drive);
/* Read one whole regular file (FAT or read-only NTFS) into buffer.
 * Returns 1 on success; fails when the file is missing, is a directory
 * or is larger than capacity. *out_len (when given) receives the byte
 * count. Used by the ELF loader in kernel/elf.c. */
int fs_read_file_full(const char *path, void *buffer, unsigned capacity,
                      unsigned *out_len);
/* Write a whole regular file on the current (or prefixed sda:/sda1:) volume,
 * creating/truncating it. Only FAT volumes are writable; NTFS is read-only
 * here, so an NTFS target returns 0. Returns 1 on success. */
int fs_write_file_full(const char *path, const void *buffer, unsigned length);
/* Used/total capacity of the first mounted FAT volume on a present drive
 * (drives scanned in order, boot disk first). Returns 1 and fills the
 * outputs on success; NTFS (no free-space query) and empty drives are
 * skipped. Used by the boot summary and shell. */
int fs_usage(unsigned *drive, uint64_t *used_bytes, uint64_t *total_bytes);
/* То же для конкретного физического диска (auto-том FAT): 1 при успехе. */
int fs_drive_usage(unsigned drive, uint64_t *used_bytes, uint64_t *total_bytes);
/* Path metadata on the current or prefixed volume: fills *size and
 * *is_dir (either may be NULL). Returns 1 when the path exists. Works
 * on FAT, NTFS and ISO9660 (read-only for the latter two). */
int fs_stat_path(const char *path, uint32_t *size, int *is_dir);

/* Portable attribute bits for fs_stat_detailed(). These intentionally
 * mirror the most useful FAT attribute bits without exposing FatFs. */
#define FS_ATTR_READONLY   0x01u
#define FS_ATTR_HIDDEN     0x02u
#define FS_ATTR_SYSTEM     0x04u
#define FS_ATTR_DIRECTORY  0x10u
#define FS_ATTR_ARCHIVE    0x20u
#define FS_ATTR_VOLUME     0x08u

/* Driver-level metadata used by the VFS layer (TODO 1.7.1). */
typedef struct fs_stat_info {
    uint32_t size;       /* bytes; 0 for directories */
    uint32_t attrib;     /* FS_ATTR_* mask */
    uint32_t mtime;      /* Unix seconds, 0 if unavailable */
    uint32_t ctime;      /* Unix seconds, 0 if unavailable */
    uint8_t is_dir;
    uint8_t readonly;    /* filesystem/volume is read-only */
    uint8_t kind;        /* enum fs_kind */
    uint8_t reserved;
} fs_stat_info_t;
int fs_stat_detailed(const char *path, fs_stat_info_t *out);

/* Volume locator information for canonical names ("sda:" / "sda1:").
 * The volume is mounted lazily; returns 1 on success. */
typedef struct fs_volume_stat {
    unsigned drive;
    unsigned slot;       /* 0 = auto/whole disk, >=1 partition slot */
    uint32_t sectors;
    uint8_t kind;        /* enum fs_kind */
    uint8_t readonly;
    uint16_t reserved;
    char label[32];
} fs_volume_stat_t;
int fs_volume_stat(unsigned drive, unsigned slot, fs_volume_stat_t *out);
/* Enumerate a directory (FAT/exFAT, NTFS, ISO9660).  Calls cb for every
 * entry except "." and ".."; cb receives name, size (0 for NTFS/ISO),
 * is_dir flag and the caller context.  Returns 1 on success. */
typedef void (*fs_list_cb)(const char *name, uint32_t size, int is_dir, void *ctx);
int fs_list_dir(const char *path, fs_list_cb cb, void *ctx);
/* Mutations on writable FAT volumes; 1 on success. unlink removes a
 * file or an empty directory, mkdir creates one directory, rename
 * requires both paths on the same volume. */
int fs_unlink_path(const char *path);
int fs_mkdir_path(const char *path);
int fs_rename_path(const char *old_path, const char *new_path);
#endif
