/* drivers/filesystem/devfs.c — устройства и блочные устройства (TODO 1.7.5).
 *
 * Статическая таблица открытых device/blockdev дескрипторов (без malloc),
 * VFS-точки монтирования /disks (имена block_name(): sda, sr1, fd0, md0)
 * и /dev (null, zero), а также обёртки delta_device_* / delta_blockdev_*.
 * Все размеры блочных устройств — в 512-байтных логических секторах
 * (как в block.h); ATAPI-приводы read-only, запись на них запрещена.
 */

#include "devfs.h"
#include "block.h"
#include "vfs.h"

#define DEVFS_FD_MAX        16u
#define DEVFS_KIND_BLOCK    1u
#define DEVFS_KIND_DEVICE   2u
#define DEVFS_SPEC_NONE     0u
#define DEVFS_SPEC_NULL     1u
#define DEVFS_SPEC_ZERO     2u

typedef struct devfs_fd {
    uint8_t used;
    uint8_t kind;
    uint8_t special;
    uint8_t can_read;
    uint8_t can_write;
    int drive;
    uint32_t pos;
} devfs_fd_t;

static devfs_fd_t devfs_fds[DEVFS_FD_MAX];
static uint8_t devfs_sector[BLOCK_SECTOR_SIZE];

static void devfs_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void devfs_copy_bytes(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
}

static uint32_t devfs_strlen(const char *s)
{
    uint32_t n = 0;
    while (s && s[n])
        n++;
    return n;
}

static int devfs_streq(const char *a, const char *b)
{
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && a[i] == b[i])
        i++;
    return a[i] == b[i];
}

static void devfs_copy_text(char *dst, uint32_t cap, const char *src)
{
    uint32_t i = 0;
    if (!dst || cap == 0)
        return;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static int devfs_is_ro(unsigned drive)
{
    return block_kind(drive) == BLOCK_KIND_ATAPI;
}

static int devfs_parse_slot_name(const char *name, int *slot_out)
{
    uint32_t i = 4, value = 0;

    if (!name || name[0] != 's' || name[1] != 'l' ||
        name[2] != 'o' || name[3] != 't')
        return 0;
    if (!name[i])
        return 0;
    while (name[i]) {
        if (name[i] < '0' || name[i] > '9')
            return 0;
        value = value * 10u + (uint32_t)(name[i] - '0');
        if (value >= BLOCK_DRIVE_COUNT)
            return 0;
        i++;
    }
    *slot_out = (int)value;
    return 1;
}

static int devfs_find_drive(const char *name)
{
    unsigned d;
    char buf[16];
    int slot;

    if (!name || !name[0])
        return -1;
    for (d = 0; d < BLOCK_DRIVE_COUNT; d++) {
        if (!block_present(d))
            continue;
        buf[0] = '\0';
        block_name(d, buf, sizeof(buf));
        if (buf[0] && devfs_streq(buf, name))
            return (int)d;
    }
    if (devfs_parse_slot_name(name, &slot) && slot >= 0 &&
        slot < (int)BLOCK_DRIVE_COUNT && block_present((unsigned)slot))
        return slot;
    return -1;
}

static int devfs_split(const char *path, const char *prefix,
                       const char **child)
{
    uint32_t i, plen;

    if (!path || !prefix || !child)
        return 0;
    plen = devfs_strlen(prefix);
    for (i = 0; i < plen; i++) {
        if (path[i] != prefix[i])
            return 0;
    }
    if (path[plen] == '\0') {
        *child = path + plen;
        return 1;
    }
    if (path[plen] != '/')
        return 0;
    *child = path + plen + 1;
    return 1;
}

static int devfs_child_name(const char *child, char *out, uint32_t cap)
{
    uint32_t len, i;

    if (!child || !out || cap == 0)
        return 0;
    len = devfs_strlen(child);
    while (len > 0 && child[len - 1] == '/')
        len--;
    if (len == 0 || len + 1 > cap)
        return 0;
    for (i = 0; i < len; i++) {
        if (child[i] == '/')
            return 0;
        out[i] = child[i];
    }
    out[len] = '\0';
    return 1;
}

static int devfs_is_dir_child(const char *child)
{
    if (!child)
        return 0;
    return child[0] == '\0' || (child[0] == '/' && child[1] == '\0');
}

static void devfs_fill_blockdev_obj(object_info_t *out, unsigned drive,
                                    const char *name)
{
    uint64_t bytes;
    int ro = devfs_is_ro(drive);

    vfs_object_info_init(out);
    out->type = OBJ_TYPE_BLOCKDEV;
    if (ro)
        out->flags |= VFS_OBJ_FLAG_READONLY;
    out->permissions = VFS_PERM_READ;
    if (!ro)
        out->permissions |= VFS_PERM_WRITE;
    bytes = (uint64_t)block_sector_count(drive) * BLOCK_SECTOR_SIZE;
    out->size = bytes > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)bytes;
    devfs_copy_text(out->name, sizeof(out->name), name);
    out->reserved = 0;
}

static int devfs_disks_stat(void *ctx, const char *path, object_info_t *out)
{
    const char *child;
    char name[VFS_NAME_MAX];
    int drive;

    (void)ctx;
    if (!path || !out)
        return 0;
    if (!devfs_split(path, "/disks", &child))
        return 0;
    vfs_object_info_init(out);
    if (devfs_is_dir_child(child)) {
        out->type = OBJ_TYPE_DIRECTORY;
        out->flags = VFS_OBJ_FLAG_DIRECTORY;
        out->permissions = VFS_PERM_READ | VFS_PERM_EXEC;
        devfs_copy_text(out->name, sizeof(out->name), "disks");
        out->reserved = 0;
        return 1;
    }
    if (!devfs_child_name(child, name, sizeof(name)))
        return 0;
    drive = devfs_find_drive(name);
    if (drive < 0)
        return 0;
    devfs_fill_blockdev_obj(out, (unsigned)drive, name);
    return 1;
}

static int devfs_disks_list(void *ctx, const char *path, vfs_list_cb cb,
                            void *cb_ctx)
{
    const char *child;
    unsigned d;

    (void)ctx;
    if (!path || !cb)
        return 0;
    if (!devfs_split(path, "/disks", &child))
        return 0;
    if (!devfs_is_dir_child(child))
        return 0;
    for (d = 0; d < BLOCK_DRIVE_COUNT; d++) {
        char name[16];
        object_info_t info;
        if (!block_present(d))
            continue;
        name[0] = '\0';
        block_name(d, name, sizeof(name));
        if (!name[0])
            continue;
        devfs_fill_blockdev_obj(&info, d, name);
        cb(&info, cb_ctx);
    }
    return 1;
}

static int devfs_dev_stat(void *ctx, const char *path, object_info_t *out)
{
    const char *child;
    char name[VFS_NAME_MAX];

    (void)ctx;
    if (!path || !out)
        return 0;
    if (!devfs_split(path, "/dev", &child))
        return 0;
    vfs_object_info_init(out);
    if (devfs_is_dir_child(child)) {
        out->type = OBJ_TYPE_DIRECTORY;
        out->flags = VFS_OBJ_FLAG_DIRECTORY;
        out->permissions = VFS_PERM_READ | VFS_PERM_EXEC;
        devfs_copy_text(out->name, sizeof(out->name), "dev");
        out->reserved = 0;
        return 1;
    }
    if (!devfs_child_name(child, name, sizeof(name)))
        return 0;
    if (!devfs_streq(name, "null") && !devfs_streq(name, "zero"))
        return 0;
    out->type = OBJ_TYPE_DEVICE;
    out->flags = 0;
    out->size = 0;
    out->permissions = VFS_PERM_READ | VFS_PERM_WRITE;
    devfs_copy_text(out->name, sizeof(out->name), name);
    out->reserved = 0;
    return 1;
}

static int devfs_dev_list(void *ctx, const char *path, vfs_list_cb cb,
                          void *cb_ctx)
{
    static const char *const names[2] = { "null", "zero" };
    const char *child;
    unsigned i;

    (void)ctx;
    if (!path || !cb)
        return 0;
    if (!devfs_split(path, "/dev", &child))
        return 0;
    if (!devfs_is_dir_child(child))
        return 0;
    for (i = 0; i < 2; i++) {
        object_info_t info;
        vfs_object_info_init(&info);
        info.type = OBJ_TYPE_DEVICE;
        info.permissions = VFS_PERM_READ | VFS_PERM_WRITE;
        devfs_copy_text(info.name, sizeof(info.name), names[i]);
        info.reserved = 0;
        cb(&info, cb_ctx);
    }
    return 1;
}

static devfs_fd_t *devfs_get_fd(int fd)
{
    if (fd < 0 || fd >= (int)DEVFS_FD_MAX)
        return 0;
    if (!devfs_fds[fd].used)
        return 0;
    return &devfs_fds[fd];
}

static int devfs_alloc_fd(void)
{
    uint32_t i;
    for (i = 0; i < DEVFS_FD_MAX; i++)
        if (!devfs_fds[i].used)
            return (int)i;
    return -1;
}

static int devfs_release(int fd)
{
    devfs_fd_t *h = devfs_get_fd(fd);
    if (!h)
        return -1;
    devfs_zero(h, sizeof(*h));
    return 0;
}

static int devfs_info_from_handle(const devfs_fd_t *h, blockdev_info_t *out)
{
    if (!h || !out || h->drive < 0 ||
        h->drive >= (int)BLOCK_DRIVE_COUNT ||
        !block_present((unsigned)h->drive))
        return 0;
    devfs_zero(out, sizeof(*out));
    out->total_blocks = block_sector_count((unsigned)h->drive);
    out->block_size = BLOCK_SECTOR_SIZE;
    out->free_blocks = 0;
    block_model((unsigned)h->drive, out->model, sizeof(out->model));
    return 1;
}

int devfs_device_open(const char *path, int flags)
{
    const char *child;
    char name[VFS_NAME_MAX];
    int drive, fd, access;
    devfs_fd_t *h;

    if (!path)
        return -1;
    access = flags & 3;
    if (devfs_split(path, "/disks", &child)) {
        int ro;
        if (!devfs_child_name(child, name, sizeof(name)))
            return -1;
        drive = devfs_find_drive(name);
        if (drive < 0)
            return -1;
        ro = devfs_is_ro((unsigned)drive);
        if (ro && (access == 1 || access == 2))
            return -1;
        fd = devfs_alloc_fd();
        if (fd < 0)
            return -1;
        h = &devfs_fds[fd];
        h->used = 1;
        h->kind = DEVFS_KIND_DEVICE;
        h->special = DEVFS_SPEC_NONE;
        h->can_read = (uint8_t)(access != 1);
        h->can_write = (uint8_t)(access != 0 && !ro);
        h->drive = drive;
        h->pos = 0;
        return fd;
    }
    if (devfs_split(path, "/dev", &child)) {
        int is_null;
        if (!devfs_child_name(child, name, sizeof(name)))
            return -1;
        if (!devfs_streq(name, "null") && !devfs_streq(name, "zero"))
            return -1;
        is_null = devfs_streq(name, "null");
        fd = devfs_alloc_fd();
        if (fd < 0)
            return -1;
        h = &devfs_fds[fd];
        h->used = 1;
        h->kind = DEVFS_KIND_DEVICE;
        h->special = (uint8_t)(is_null ? DEVFS_SPEC_NULL : DEVFS_SPEC_ZERO);
        h->can_read = (uint8_t)(access != 1);
        h->can_write = (uint8_t)(access != 0);
        h->drive = -1;
        h->pos = 0;
        return fd;
    }
    return -1;
}

int devfs_device_read(int fd, void *buf, uint32_t count)
{
    devfs_fd_t *h = devfs_get_fd(fd);
    uint8_t *dst = (uint8_t *)buf;
    uint32_t done = 0;

    if (!h || h->kind != DEVFS_KIND_DEVICE || !h->can_read)
        return -1;
    if (!buf && count)
        return -1;
    if (h->special == DEVFS_SPEC_NULL)
        return 0;
    if (count > 0x7FFFFFFFu)
        count = 0x7FFFFFFFu;
    if (h->special == DEVFS_SPEC_ZERO) {
        devfs_zero(dst, count);
        return (int)count;
    }
    if (h->drive < 0)
        return -1;
    {
        uint64_t total = (uint64_t)block_sector_count((unsigned)h->drive) *
                         BLOCK_SECTOR_SIZE;
        if ((uint64_t)h->pos >= total)
            return 0;
        if ((uint64_t)count > total - (uint64_t)h->pos)
            count = (uint32_t)(total - (uint64_t)h->pos);
        while (done < count) {
            uint32_t sector = h->pos / BLOCK_SECTOR_SIZE;
            uint32_t off = h->pos % BLOCK_SECTOR_SIZE;
            uint32_t chunk = BLOCK_SECTOR_SIZE - off;
            if (chunk > count - done)
                chunk = count - done;
            if (!block_read((unsigned)h->drive, sector, devfs_sector))
                return done ? (int)done : -1;
            devfs_copy_bytes(dst + done, devfs_sector + off, chunk);
            h->pos += chunk;
            done += chunk;
        }
    }
    return (int)done;
}

int devfs_device_write(int fd, const void *buf, uint32_t count)
{
    devfs_fd_t *h = devfs_get_fd(fd);
    const uint8_t *src = (const uint8_t *)buf;
    uint32_t done = 0;

    if (!h || h->kind != DEVFS_KIND_DEVICE || !h->can_write)
        return -1;
    if (!buf && count)
        return -1;
    if (h->special == DEVFS_SPEC_NULL || h->special == DEVFS_SPEC_ZERO) {
        if (count > 0x7FFFFFFFu)
            count = 0x7FFFFFFFu;
        return (int)count;
    }
    if (h->drive < 0 || count > 0x7FFFFFFFu)
        return -1;
    {
        uint64_t total = (uint64_t)block_sector_count((unsigned)h->drive) *
                         BLOCK_SECTOR_SIZE;
        if ((uint64_t)h->pos > total ||
            (uint64_t)count > total - (uint64_t)h->pos)
            return -1;
        while (done < count) {
            uint32_t sector = h->pos / BLOCK_SECTOR_SIZE;
            uint32_t off = h->pos % BLOCK_SECTOR_SIZE;
            uint32_t chunk = BLOCK_SECTOR_SIZE - off;
            if (chunk > count - done)
                chunk = count - done;
            if (off == 0 && chunk == BLOCK_SECTOR_SIZE) {
                if (!block_write((unsigned)h->drive, sector, src + done))
                    return -1;
            } else {
                if (!block_read((unsigned)h->drive, sector, devfs_sector))
                    return -1;
                devfs_copy_bytes(devfs_sector + off, src + done, chunk);
                if (!block_write((unsigned)h->drive, sector, devfs_sector))
                    return -1;
            }
            h->pos += chunk;
            done += chunk;
        }
    }
    return (int)done;
}

int devfs_device_ioctl(int fd, int request, void *arg)
{
    devfs_fd_t *h = devfs_get_fd(fd);

    if (!h)
        return -1;
    if (request == DELTA_DEV_IOCTL_GET_INFO) {
        if (!arg || h->drive < 0)
            return -1;
        return devfs_info_from_handle(h, (blockdev_info_t *)arg) ? 0 : -1;
    }
    if (request == DELTA_DEV_IOCTL_FLUSH) {
        if (h->special != DEVFS_SPEC_NONE)
            return 0;
        return h->drive >= 0 ? 0 : -1;
    }
    return -1;
}

int devfs_device_close(int fd)
{
    return devfs_release(fd);
}

int devfs_blockdev_open(const char *path)
{
    const char *child;
    char name[VFS_NAME_MAX];
    int drive, fd;
    devfs_fd_t *h;

    if (!path)
        return -1;
    if (!devfs_split(path, "/disks", &child))
        return -1;
    if (!devfs_child_name(child, name, sizeof(name)))
        return -1;
    drive = devfs_find_drive(name);
    if (drive < 0)
        return -1;
    fd = devfs_alloc_fd();
    if (fd < 0)
        return -1;
    h = &devfs_fds[fd];
    h->used = 1;
    h->kind = DEVFS_KIND_BLOCK;
    h->special = DEVFS_SPEC_NONE;
    h->can_read = 1;
    h->can_write = (uint8_t)!devfs_is_ro((unsigned)drive);
    h->drive = drive;
    h->pos = 0;
    return fd;
}

int devfs_blockdev_read(int fd, void *buf, uint32_t blocks, uint64_t offset)
{
    devfs_fd_t *h = devfs_get_fd(fd);
    uint8_t *dst = (uint8_t *)buf;
    uint64_t total;
    uint32_t i;

    if (!h || h->kind != DEVFS_KIND_BLOCK || h->drive < 0 || !h->can_read)
        return -1;
    if (!buf && blocks)
        return -1;
    if (blocks == 0)
        return 0;
    if (blocks > 0x7FFFFFFFu)
        return -1;
    total = block_sector_count((unsigned)h->drive);
    if (offset > total || (uint64_t)blocks > total - offset)
        return -1;
    for (i = 0; i < blocks; i++) {
        if (!block_read((unsigned)h->drive, (uint32_t)(offset + i),
                        dst + (uint32_t)i * BLOCK_SECTOR_SIZE))
            return -1;
    }
    return (int)blocks;
}

int devfs_blockdev_write(int fd, const void *buf, uint32_t blocks,
                         uint64_t offset)
{
    devfs_fd_t *h = devfs_get_fd(fd);
    const uint8_t *src = (const uint8_t *)buf;
    uint64_t total;
    uint32_t i;

    if (!h || h->kind != DEVFS_KIND_BLOCK || h->drive < 0 || !h->can_write)
        return -1;
    if (!buf && blocks)
        return -1;
    if (blocks == 0)
        return 0;
    if (blocks > 0x7FFFFFFFu)
        return -1;
    total = block_sector_count((unsigned)h->drive);
    if (offset > total || (uint64_t)blocks > total - offset)
        return -1;
    for (i = 0; i < blocks; i++) {
        if (!block_write((unsigned)h->drive, (uint32_t)(offset + i),
                         src + (uint32_t)i * BLOCK_SECTOR_SIZE))
            return -1;
    }
    return (int)blocks;
}

int devfs_blockdev_flush(int fd)
{
    devfs_fd_t *h = devfs_get_fd(fd);
    if (!h || h->kind != DEVFS_KIND_BLOCK)
        return -1;
    return 0;
}

int devfs_blockdev_close(int fd)
{
    return devfs_release(fd);
}

int devfs_blockdev_info(int fd, blockdev_info_t *out)
{
    devfs_fd_t *h = devfs_get_fd(fd);
    return devfs_info_from_handle(h, out);
}

static const vfs_ops_t devfs_disks_ops = {
    "devfs-disks",
    devfs_disks_stat,
    devfs_disks_list
};

static const vfs_ops_t devfs_dev_ops = {
    "devfs-dev",
    devfs_dev_stat,
    devfs_dev_list
};

void devfs_init(void)
{
    uint32_t i;
    for (i = 0; i < DEVFS_FD_MAX; i++)
        devfs_zero(&devfs_fds[i], sizeof(devfs_fds[i]));
    (void)vfs_mount("/disks", &devfs_disks_ops, 0);
    (void)vfs_mount("/dev", &devfs_dev_ops, 0);
}
