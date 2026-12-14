#ifndef DELTA_FS_H
#define DELTA_FS_H

#include <stdint.h>
/* 127 path bytes, plus an optional volume prefix and the terminating NUL. */
#define FS_PATH_CAP 130
#define FS_DRIVE_COUNT 16 /* mirrors BLOCK_DRIVE_COUNT (block.h): IDE + AHCI + floppy + RAID slots */
void fs_set_output(void (*writer)(const char *text, unsigned short color));
void fs_command(const char *command, const char *argument);
/* Returns nonzero only when the current directory was changed successfully. */
int fs_change_dir(const char *path);
const char *fs_get_cur_dir(void);
/* Physical IDE drive (0..3) owning the current directory:
 * 0 = primary master, 1 = secondary master, 2 = primary slave,
 * 3 = secondary slave. */
unsigned fs_get_cur_drive(void);
/* Partition slot of the current volume for "NpM:" display paths:
 * 0 = whole-disk/auto volume ("N:/..."), >=1 = partition M ("NpM:/..."). */
unsigned fs_get_cur_slot(void);
/* Always-explicit locator of the current directory ("N:/bare" or
 * "NpM:/bare"), suitable as a cd argument even for drive 0 slot 0. */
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
/* Write a whole regular file on the current (or prefixed N:/NpM:) volume,
 * creating/truncating it. Only FAT volumes are writable; NTFS is read-only
 * here, so an NTFS target returns 0. Returns 1 on success. */
int fs_write_file_full(const char *path, const void *buffer, unsigned length);
/* Used/total capacity of the first mounted FAT volume on a present drive
 * (drives scanned in order, boot disk first). Returns 1 and fills the
 * outputs on success; NTFS (no free-space query) and empty drives are
 * skipped. Used by the boot summary and shell. */
int fs_usage(unsigned *drive, uint64_t *used_bytes, uint64_t *total_bytes);
/* Path metadata on the current or prefixed volume: fills *size and
 * *is_dir (either may be NULL). Returns 1 when the path exists. Works
 * on FAT, NTFS and ISO9660 (read-only for the latter two). */
int fs_stat_path(const char *path, uint32_t *size, int *is_dir);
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
