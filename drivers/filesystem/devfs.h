#ifndef DELTA_DEVFS_H
#define DELTA_DEVFS_H

#include <stdint.h>
#include "block.h"

/* Устройства и блочные устройства (TODO 1.7.5).
 *
 * devfs_init() монтирует в VFS каталоги /disks (блочные устройства:
 * имена из block_name(), например sda/sr1/fd0/md0) и /dev (символьные
 * устройства null и zero). Дескрипторы device/blockdev живут в статической
 * таблице (без malloc) и возвращаются как fd >= 0; ошибки — отрицательные
 * значения. Для записи на read-only ATAPI-устройства возвращается ошибка.
 */

void devfs_init(void);

int devfs_device_open(const char *path, int flags);
int devfs_device_read(int fd, void *buf, uint32_t count);
int devfs_device_write(int fd, const void *buf, uint32_t count);
int devfs_device_ioctl(int fd, int request, void *arg);
int devfs_device_close(int fd);

int devfs_blockdev_open(const char *path);
int devfs_blockdev_read(int fd, void *buf, uint32_t blocks, uint64_t offset);
int devfs_blockdev_write(int fd, const void *buf, uint32_t blocks,
                         uint64_t offset);
int devfs_blockdev_flush(int fd);
int devfs_blockdev_close(int fd);
int devfs_blockdev_info(int fd, blockdev_info_t *out);

/* Dynamic nodes and DeltaOS create_device/create_blockdev (TODO 1.8.2).
 * DeltaOS device number for delta_create_device(): 1 = null semantics
 * (read EOF, write discarded), 2 = zero semantics (read zeros, write
 * discarded). For delta_create_blockdev() the same argument is the size
 * of a new RAM block device in 512-byte sectors (0 = default 8, max 16). */
#define DELTA_DEV_NULL   1u
#define DELTA_DEV_ZERO   2u
#define DELTA_BLOCKDEV_RAM_MAX_SECTORS 16u

/* Create a dynamic /dev/<name> or /disks/<name> node. driver_id 0 means
 * user-created (not owned by a driver, never removed by driver unload). */
int devfs_create_device(const char *path, uint32_t dev, uint32_t mode,
                        int driver_id);
int devfs_create_blockdev(const char *path, uint32_t dev, uint32_t mode,
                          int driver_id);
int devfs_driver_busy(int driver_id);
int devfs_remove_driver_nodes(int driver_id);

#endif /* DELTA_DEVFS_H */
