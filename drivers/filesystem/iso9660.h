#ifndef DELTA_ISO9660_H
#define DELTA_ISO9660_H

#include <stdint.h>

/* Read-only ISO9660 driver for CD/DVD-ROM units (ATAPI, 2048-byte
 * blocks via block_read2048). Plain ISO9660 names are normalized for
 * display/lookup ("KERNEL.BIN;1" -> "KERNEL.BIN", ";" version suffix
 * and a trailing "." dropped, matching is case-insensitive). When a
 * Joliet supplementary descriptor ("%/@", "%/C", "%/E") is present its
 * tree is preferred, with UCS-2BE names folded to ASCII ('?' for
 * non-ASCII). Multi-extent files (flag 0x80 chains) are concatenated;
 * at most DELTA_ISO_MAX_EXTENTS segments are followed. Rock Ridge and
 * UDF are not parsed. Paths are absolute from the volume root and
 * start with '/'; "." and ".." components are handled by following
 * the directory entries of the same name. */

typedef struct {
    unsigned drive;
    char label[33];          /* PVD volume id, space-trimmed */
    uint32_t root_extent;    /* 2048-block of the chosen root directory */
    uint32_t root_size;      /* bytes */
    uint32_t volume_blocks;  /* total blocks from the PVD */
    int joliet;              /* root tree comes from a Joliet SVD */
    /* The raw-block cache is driver-internal and shared between mounts
     * (keyed by drive+LBA): the single-threaded kernel embeds one
     * delta_iso_t per volume in fs.c, and 2 KiB x FS_MAX_VOLUMES of
     * BSS would not fit under the kernel stack limit. */
} delta_iso_t;

typedef int (*delta_iso_list_cb)(const char *name, int is_dir, void *ctx);

/* Scan volume descriptors (sector 16 on) and remember the root
 * directory. Returns 1 on success. */
int delta_iso_mount(delta_iso_t *vol, unsigned drive);

/* 1 when path exists; fills is_dir/size when non-NULL. */
int delta_iso_stat(delta_iso_t *vol, const char *path, int *is_dir,
                   uint64_t *size);
/* 1 on success; cb returns nonzero to stop early. "." and ".." are
 * not reported. */
int delta_iso_list(delta_iso_t *vol, const char *path, delta_iso_list_cb cb,
                   void *ctx);
/* PVD volume id into buffer; 1 when mounted. */
int delta_iso_label(delta_iso_t *vol, char *buffer, unsigned capacity);

#define DELTA_ISO_MAX_EXTENTS 8u

/* Caller-owned file handle (no heap): fill via delta_iso_open_file. */
typedef struct {
    delta_iso_t *vol;
    uint32_t extents[DELTA_ISO_MAX_EXTENTS];
    uint32_t sizes[DELTA_ISO_MAX_EXTENTS];
    unsigned nextents;
    unsigned seg;      /* current extent segment */
    uint32_t seg_off;  /* offset within the segment */
    uint64_t total;    /* concatenated size */
} delta_iso_file_t;

int delta_iso_open_file(delta_iso_t *vol, const char *path,
                        delta_iso_file_t *out);
uint64_t delta_iso_file_size(delta_iso_file_t *file);
/* Bytes read (0 at EOF, -1 on hard error). */
int delta_iso_read_file(delta_iso_file_t *file, void *buffer,
                        unsigned length);
void delta_iso_close_file(delta_iso_file_t *file);

#endif
