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
 * Canonical names in the whole system:
 *   sda, sdb, ...   IDE/AHCI hard disks, numbered compactly in slot order
 *   sda1, sdb2, ... partitions of those disks (number = partition slot)
 *   sr0, sr1, ...   ATAPI CD/DVD-ROM units
 *   fd0, fd1        floppy drives
 *   md0, md1        software RAID arrays
 * Names ending in a digit (nvme0n1, md0) get a 'p' separator for
 * partitions (nvme0n1p1, md0p1), like Linux. DOS drive letters remain
 * only as a compatibility helper in the block layer. */

#define BLOCK_SECTOR_SIZE 512u
#define BLOCK_DRIVE_COUNT 21

#define BLOCK_IDE_COUNT 4
#define BLOCK_AHCI_BASE 4
#define BLOCK_AHCI_COUNT 8
#define BLOCK_FLOPPY_BASE 12
#define BLOCK_FLOPPY_COUNT 2
#define BLOCK_RAID_BASE 14
#define BLOCK_RAID_COUNT 2
#define BLOCK_RAM_BASE 16      /* boot ISO RAM disk (Ventoy/firmware boot) */
#define BLOCK_RAM_COUNT 1
#define BLOCK_EXT_BASE 17      /* external block drivers (cd-dvd, usb-storage) */
#define BLOCK_EXT_COUNT 4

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

/* Register the boot ISO image loaded into RAM by the bootloader (BJOS
 * INT13h / UEFI BlockIO). It is presented as a read-only CD/DVD-like
 * ATAPI device (slot BLOCK_RAM_BASE) so ISO9660 mounts it without any
 * hardware CD drive; needed when booting via Ventoy/GRUB. */
int block_register_ramdisk(uint64_t base, uint64_t size);

uint32_t block_sector_count(unsigned drive); /* 0 when absent */
int block_present(unsigned drive);
void block_model(unsigned drive, char *buffer, unsigned capacity);
/* Накопленная статистика ввода-вывода с момента загрузки (SYS_DISK_STATS). */
void block_io_stats(unsigned drive, uint64_t *read_ops, uint64_t *write_ops,
                    uint64_t *read_bytes, uint64_t *write_bytes);
int block_read(unsigned drive, uint32_t lba, void *buffer);        /* 1 ok */
int block_write(unsigned drive, uint32_t lba, const void *buffer);  /* 1 ok */
/* One native 2048-byte block: a single ATAPI packet read on CD/DVD
 * units, four 512-byte reads elsewhere (ISO9660 driver; 1 ok). */
int block_read2048(unsigned drive, uint32_t lba, void *buffer);

/* Physical-only transfer used by the RAID layer (array slots refused). */
int block_phys_read(unsigned drive, uint32_t lba, void *buffer);
int block_phys_write(unsigned drive, uint32_t lba, const void *buffer);

int block_kind(unsigned drive); /* enum block_kind */
/* Canonical device name without "/dev/": "sda", "sr0", "fd0", "md0", ...
 * Disk names compactly number present hard disks from "sda". */
void block_name(unsigned drive, char *buffer, unsigned capacity);
/* Canonical partition name: "sda1", "nvme0n1p1", "md0p1"; part==0
 * returns the whole-disk name. */
void block_part_name(unsigned drive, unsigned part, char *buffer,
                     unsigned capacity);
/* Resolve "sda", "sda1", "nvme0n1p1" (optionally prefixed with "/dev/")
 * to a drive slot and partition number (0 = whole disk). Returns 1 on
 * success, 0 when no present device matches. */
int block_resolve_name(const char *name, unsigned *drive_out,
                       unsigned *part_out);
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

/* Register a block device served by an external driver process through
 * kernel/block_rpc.h. kind is BLOCK_KIND_ATAPI (read-only CD/DVD) or
 * BLOCK_KIND_SATA (writable USB/ATAPI disk). For ATAPI an existing
 * built-in CD slot is replaced in place to avoid duplicate srN devices.
 * Returns the slot or -1. */
int block_register_external(int owner_pid, int kind, uint32_t sectors,
                            const char *model, int writable);
int block_unregister_external(int slot);
/* Обновить наличие/размер носителя внешнего устройства, не меняя слот
 * и владельца (0 секторов = носитель извлечён/устройство отключено). */
int block_set_external_media(int slot, uint32_t sectors);

/* Съёмное устройство (USB-накопитель, карта памяти, дискета, CD/DVD)
 * и устройство с извлекаемым носителем (CD/DVD). */
int block_removable(unsigned drive);
int block_ejectable(unsigned drive);
/* Пересканировать ATAPI-устройства на наличие/смену диска.
 * Возвращает битовую маску изменившихся слотов. */
uint32_t block_rescan_media(void);
/* Размонтировать съёмный носитель или извлечь диск из CD/DVD.
 * Возвращает 0 при успехе, -1 для отсутствующего/несъёмного устройства. */
int block_eject(unsigned drive);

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
