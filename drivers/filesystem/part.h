#ifndef DELTA_PART_H
#define DELTA_PART_H

#include <stdint.h>

/* Partition tables (MBR primary partitions and GPT) and filesystem
 * probing of a volume boot sector. All access goes through drivers/filesystem/block.h,
 * so this code runs unchanged in the kernel and in host tests. */

#define PART_MAX 16

enum fs_kind {
    FSK_NONE = 0,    /* nothing recognizable / empty */
    FSK_FAT12,
    FSK_FAT16,
    FSK_FAT32,
    FSK_EXFAT,
    FSK_NTFS,
    FSK_ISO9660,     /* CD/DVD volume descriptor (ATAPI whole-disc) */
    FSK_DELTAFS,     /* DeltaFS superblock (magic "DFS1") */
    FSK_EXT2,
    FSK_EXT3,
    FSK_EXT4,
    FSK_UNKNOWN
};

enum gpt_type_kind {
    GPT_OTHER = 0,
    GPT_MS_BASIC,   /* Microsoft Basic Data (Windows data, incl. NTFS/FAT) */
    GPT_EFI_SYSTEM, /* EFI System Partition */
    GPT_LINUX_FS    /* Linux filesystem data */
};

typedef struct {
    unsigned slot;        /* 1-based MBR slot or GPT entry index (sda<slot>) */
    uint32_t start;       /* first sector on the physical drive */
    uint32_t count;       /* sectors (truncated to 32 bits) */
    uint32_t type;        /* MBR: type byte. GPT: enum gpt_type_kind */
    int bootable;         /* MBR only */
} part_entry_t;

typedef struct {
    int present;          /* disk answered at all */
    int is_gpt;           /* GPT table found (protective MBR + EFI PART) */
    int whole_disk_fs;    /* no table, but sector 0 is a filesystem (SFD) */
    unsigned count;
    part_entry_t parts[PART_MAX];
} part_table_t;

/* Returns 1 when the drive is present (table may be empty), 0 otherwise. */
int part_read_table(unsigned drive, part_table_t *table);

/* Filesystem kind of the boot sector at start_sector (0 = whole disk). */
int part_probe_fs(unsigned drive, uint32_t start_sector);

/* Short display name: "FAT32", "NTFS", "..." (also for FSK_NONE). */
const char *part_fs_name(int kind);
/* FAT volume label from the BPB ("" when none). NTFS labels live in
 * $Volume and are read by the NTFS driver instead. */
void part_fat_label(unsigned drive, uint32_t start_sector, char *buffer, unsigned capacity);

/* Raw MBR editing helpers. encode preserves the boot code
 * area and disk signature, and rewrites only the partition entries. */
typedef struct {
    int present;
    int bootable;
    uint8_t type;
    uint32_t start;
    uint32_t count;
} mbr_entry_t;

void part_mbr_decode(const unsigned char sector[512], mbr_entry_t entries[4]);
void part_mbr_encode(unsigned char sector[512], const mbr_entry_t entries[4]);
/* Largest free extent [start, start+count) on a drive of total_sectors,
 * or count==0 when the MBR is full. Returns 1 on success. */
int part_mbr_largest_free(const mbr_entry_t entries[4], uint32_t total_sectors,
                          uint32_t *start, uint32_t *count);

#endif
