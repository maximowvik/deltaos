#ifndef DELTA_NTFS_DELTA_H
#define DELTA_NTFS_DELTA_H

#include <stdint.h>

/* deltaos-facing API over GRUB's NTFS driver (see drivers/filesystem/ntfs/README.md).
 * Read-only: listing directories, stat and reading files. Compressed and
 * encrypted files are reported as errors, matching GRUB without its
 * ntfscomp decompression module. Paths are absolute from the volume
 * root and always start with '/'. Name matching follows GRUB/NTFS
 * (case-insensitive for DOS-namespace names). */

typedef struct delta_ntfs {
    void *disk; /* struct grub_disk (wrapper-internal) */
    void *data; /* struct grub_ntfs_data (wrapper-internal) */
    unsigned drive;
    uint32_t start_sector;
} delta_ntfs_t;

typedef int (*delta_ntfs_list_cb)(const char *name, int is_dir, void *ctx);

/* Open volume at (drive, start_sector). Returns 1 on success. */
int delta_ntfs_mount(delta_ntfs_t *vol, unsigned drive, uint32_t start_sector);
void delta_ntfs_unmount(delta_ntfs_t *vol);

/* 1 when path exists; fills is_dir/size when non-NULL. */
int delta_ntfs_stat(delta_ntfs_t *vol, const char *path, int *is_dir, uint64_t *size);
/* 1 on success; cb returns nonzero to stop early. */
int delta_ntfs_list(delta_ntfs_t *vol, const char *path, delta_ntfs_list_cb cb, void *ctx);
/* Volume label ($Volume) into buffer; 1 when a label was read. */
int delta_ntfs_label(delta_ntfs_t *vol, char *buffer, unsigned capacity);

typedef struct delta_ntfs_file delta_ntfs_file_t;
int delta_ntfs_open_file(delta_ntfs_t *vol, const char *path, delta_ntfs_file_t **out);
uint64_t delta_ntfs_file_size(delta_ntfs_file_t *file);
/* Bytes read (0 at EOF, -1 on hard error). */
int delta_ntfs_read_file(delta_ntfs_file_t *file, void *buffer, unsigned length);
void delta_ntfs_close_file(delta_ntfs_file_t *file);

#endif
