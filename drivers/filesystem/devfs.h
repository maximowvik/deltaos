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

#endif /* DELTA_DEVFS_H */
