#ifndef DELTA_BLOCK_H
#define DELTA_BLOCK_H

#include <stdint.h>

/* Sector-addressed block devices seen by the filesystem layer.
 * Kernel build: a small registry over the IDE (ATA PIO), AHCI (SATA DMA),
 * floppy (FDC) and software-RAID drivers. Host tests: tests/fs_host_disk.c
 * maps drive 0 onto a disk image file. Sector size is 512 bytes everywhere:
 * ATAPI CD/DVD units (native 2048-byte blocks) are presented in 512-byte
 * units too (block_read slices one native block), and the ISO9660 driver
 * uses block_read2048() to fetch native blocks directly. ATAPI units are
 * read-only (block_write always fails) and get no DOS drive letter.
 *
 * Physical drive slots (the historical IDE numbering comes first):
 *   0..3   IDE: 0 primary master, 1 secondary master, 2 primary slave,
 *          3 secondary slave
 *   4..11  AHCI ports in enumeration order (all controllers)
 *   12..13 floppy drives 0 and 1
 *   14..15 software RAID arrays (Linux md metadata 1.x)
 *
 * Drive letters (DOS style): floppies are A/B by index; hard-disk-like
 * devices (IDE/AHCI disks, RAID arrays) take C, D, E, ... in slot order.
 * When the system boots from a floppy drive, that drive is therefore
 * A (first) or B (second) and the first hard disk is still C; when it
 * boots from CD or HDD the first hard disk is C as before. */

#define BLOCK_SECTOR_SIZE 512u
#define BLOCK_DRIVE_COUNT 16

#define BLOCK_IDE_COUNT 4
#define BLOCK_AHCI_BASE 4
#define BLOCK_AHCI_COUNT 8
#define BLOCK_FLOPPY_BASE 12
#define BLOCK_FLOPPY_COUNT 2
#define BLOCK_RAID_BASE 14
#define BLOCK_RAID_COUNT 2

enum block_kind {
    BLOCK_KIND_NONE = 0,
    BLOCK_KIND_IDE,
    BLOCK_KIND_SATA,
    BLOCK_KIND_FLOPPY,
    BLOCK_KIND_RAID,
    BLOCK_KIND_ATAPI /* IDE CD/DVD-ROM, 2048-byte native blocks */
};

/* Boot media kinds, passed to block_init() from the boot info. */
#define BLOCK_BOOT_UNKNOWN 0u
#define BLOCK_BOOT_FLOPPY  1u /* boot_number = BIOS drive 0/1 */
#define BLOCK_BOOT_HDD     2u /* boot_number = BIOS drive 0x80+n */
#define BLOCK_BOOT_CD      3u

/* Enumerate all controllers/devices once and assign letters.
 * Idempotent; also called lazily with UNKNOWN boot info. */
void block_init(unsigned boot_kind, unsigned boot_number);

uint32_t block_sector_count(unsigned drive); /* 0 when absent */
int block_present(unsigned drive);
void block_model(unsigned drive, char *buffer, unsigned capacity);
int block_read(unsigned drive, uint32_t lba, void *buffer);        /* 1 ok */
int block_write(unsigned drive, uint32_t lba, const void *buffer);  /* 1 ok */
/* One native 2048-byte block: a single ATAPI packet read on CD/DVD
 * units, four 512-byte reads elsewhere (ISO9660 driver; 1 ok). */
int block_read2048(unsigned drive, uint32_t lba, void *buffer);

/* Physical-only transfer used by the RAID layer (array slots refused). */
int block_phys_read(unsigned drive, uint32_t lba, void *buffer);
int block_phys_write(unsigned drive, uint32_t lba, const void *buffer);

int block_kind(unsigned drive); /* enum block_kind */
/* Linux-ish device name without "/dev/": "sda", "fd0", "md0", ... */
void block_name(unsigned drive, char *buffer, unsigned capacity);
/* DOS drive letter ('A'..'Z') or 0 when absent/unlettered. */
char block_letter(unsigned drive);
int block_drive_for_letter(char letter); /* slot (>=0) or -1 */
/* Slot of the boot/current device: the boot floppy for floppy boots,
 * the ATAPI CD/DVD unit for CD boots (even when an HDD is attached),
 * otherwise the first present hard-disk-like device. */
unsigned block_boot_slot(void);

/* Register one virtual (RAID) device; returns its slot or -1.
 * Internal: used by the RAID assembler in drivers/filesystem/raid.c. */
int block_register_virtual(int kind, unsigned sub_index, uint32_t sectors,
                           const char *model, const char *name);

/* Block-device information (TODO 1.7.5). Sizes are in 512-byte logical
 * sectors, matching block_read()/block_write() (ATAPI CD/DVD units are
 * presented in 512-byte units too). free_blocks is 0 when unknown or on
 * read-only media. */
typedef struct blockdev_info {
    uint64_t total_blocks;
    uint64_t block_size;
    uint64_t free_blocks;
    char model[64];
    char serial[64];
} blockdev_info_t;

/* Requests for delta_device_ioctl(). */
#define DELTA_DEV_IOCTL_GET_INFO 1 /* arg = blockdev_info_t *, block-backed only */
#define DELTA_DEV_IOCTL_FLUSH    2 /* arg ignored; 0 on success */

#endif
