#ifndef DELTA_GRUB_DISK_H
#define DELTA_GRUB_DISK_H
#include <grub/types.h>
#include <grub/err.h>

#define GRUB_DISK_SECTOR_SIZE 0x200
#define GRUB_DISK_SECTOR_BITS 9

typedef grub_err_t (*grub_disk_read_hook_t)(grub_disk_addr_t sector,
                                            unsigned offset, unsigned length,
                                            char *buf, void *data);

/* deltaos disk handle: a physical IDE drive plus the partition start
 * sector that GRUB sector numbers are relative to. */
struct grub_disk {
    unsigned drive;
    grub_disk_addr_t partition_start;
    grub_disk_read_hook_t read_hook;
    void *read_hook_data;
};
typedef struct grub_disk *grub_disk_t;

grub_err_t grub_disk_read(grub_disk_t disk, grub_disk_addr_t sector,
                          grub_uint32_t offset, grub_uint32_t size, void *buf);
#endif
