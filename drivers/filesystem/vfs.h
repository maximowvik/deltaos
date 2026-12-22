#ifndef DELTA_VFS_H
#define DELTA_VFS_H

#include <stdint.h>

/* VFS (TODO 1.7.1): типизированная модель объектов, object_info_t и
 * слой монтирования/маршрутизации поверх драйверов файловых систем. */

#define VFS_NAME_MAX      64
#define VFS_PREFIX_MAX    32
#define VFS_MAX_MOUNTS    16
#define VFS_CACHE_MAX     8
#define VFS_CACHE_PATH_MAX 64

typedef enum object_type {
    OBJ_TYPE_UNKNOWN = 0,
    OBJ_TYPE_FILE = 1,
    OBJ_TYPE_DIRECTORY = 2,
    OBJ_TYPE_VOLUME = 3,
    OBJ_TYPE_DEVICE = 4,
    OBJ_TYPE_BLOCKDEV = 5,
    OBJ_TYPE_SOCKET = 6,
    OBJ_TYPE_PIPE = 7
} object_type_t;

/* Имена из DeltaOS Design Document. */
#define OBJ_FILE       OBJ_TYPE_FILE
#define OBJ_DIRECTORY  OBJ_TYPE_DIRECTORY
#define OBJ_VOLUME     OBJ_TYPE_VOLUME
#define OBJ_DEVICE     OBJ_TYPE_DEVICE
#define OBJ_BLOCKDEV   OBJ_TYPE_BLOCKDEV
#define OBJ_SOCKET     OBJ_TYPE_SOCKET
#define OBJ_PIPE       OBJ_TYPE_PIPE

#define VFS_OBJ_FLAG_READONLY  0x01u
#define VFS_OBJ_FLAG_HIDDEN    0x02u
#define VFS_OBJ_FLAG_SYSTEM    0x04u
#define VFS_OBJ_FLAG_ARCHIVE   0x08u
#define VFS_OBJ_FLAG_VOLUME    0x10u
#define VFS_OBJ_FLAG_DIRECTORY 0x20u

#define VFS_PERM_READ   0x4u
#define VFS_PERM_WRITE  0x2u
#define VFS_PERM_EXEC   0x1u

/* POD-структура для передачи через syscall; без указателей и malloc. */
typedef struct object_info {
    uint32_t type;         /* object_type_t */
    uint32_t flags;        /* VFS_OBJ_FLAG_* */
    uint32_t size;         /* размер в байтах (0 для каталогов) */
    uint32_t permissions;  /* VFS_PERM_* */
    uint32_t owner_uid;
    uint32_t owner_gid;
    uint32_t created;      /* Unix-время, 0 если недоступно */
    uint32_t modified;
    uint32_t accessed;
    uint32_t reserved;     /* всегда 0 */
    char name[VFS_NAME_MAX];
} object_info_t;

typedef void (*vfs_list_cb)(const object_info_t *info, void *ctx);
typedef int (*vfs_stat_fn)(void *ctx, const char *path, object_info_t *out);
typedef int (*vfs_list_fn)(void *ctx, const char *path, vfs_list_cb cb,
                           void *cb_ctx);
typedef struct vfs_ops {
    const char *name;
    vfs_stat_fn stat;
    vfs_list_fn list;
} vfs_ops_t;

void vfs_init(void);
void vfs_cache_invalidate(const char *prefix);
void vfs_object_info_init(object_info_t *info);
const char *vfs_type_name(object_type_t type);

/* Регистрация/удаление точки монтирования; 0 при успехе, -1 при ошибке. */
int vfs_mount(const char *prefix, const vfs_ops_t *ops, void *ctx);
int vfs_unmount(const char *prefix);
unsigned vfs_mount_count(void);

/* Метаданные объекта: 1 — успех, 0 — не найден/ошибка. */
int vfs_stat(const char *path, object_info_t *out);
object_type_t vfs_get_type(const char *path);
int vfs_is_file(const char *path);
int vfs_is_directory(const char *path);
int vfs_is_device(const char *path);
int vfs_is_blockdev(const char *path);
int vfs_list_dir(const char *path, vfs_list_cb cb, void *ctx);

#endif /* DELTA_VFS_H */
