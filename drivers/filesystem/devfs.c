/* drivers/filesystem/devfs.c — устройства и блочные устройства (TODO 1.7.5).
 *
 * Статическая таблица открытых device/blockdev дескрипторов (без malloc),
 * VFS-точки монтирования /disks (канонические имена block_name(): sda, sr0, fd0, md0)
 * и /dev (null, zero), а также обёртки delta_device_* / delta_blockdev_*.
 * Все размеры блочных устройств — в 512-байтных логических секторах
 * (как в block.h); ATAPI-приводы read-only, запись на них запрещена.
 *
 * С 1.8.2 добавлены динамические узлы /dev/<name> и /disks/<name>
 * (devfs_create_device/blockdev) и простые RAM-блочные устройства.
 */

#include "devfs.h"
#include "block.h"
#include "vfs.h"
#include "kernel/input.h"
#include "kernel/heap.h"

#include <stddef.h>

#define DEVFS_FD_MAX        19u
#define DEVFS_FD_FIRST      3u
#define DEVFS_KIND_BLOCK    1u
#define DEVFS_KIND_DEVICE   2u
#define DEVFS_SPEC_NONE     0u
#define DEVFS_SPEC_NULL     1u
#define DEVFS_SPEC_ZERO     2u
#define DEVFS_SPEC_INPUT    3u
#define DEVFS_NODE_MAX      16u
#define DEVFS_RAM_MAX       2u
#define DEVFS_RAM_BYTES     (DELTA_BLOCKDEV_RAM_MAX_SECTORS * BLOCK_SECTOR_SIZE)

typedef struct devfs_fd {
    uint8_t used;
    uint8_t kind;
    uint8_t special;
    uint8_t can_read;
    uint8_t can_write;
    int drive;
    int ram_id;
    int node_idx;
    int input_idx;
    uint32_t pos;
} devfs_fd_t;

typedef struct devfs_node {
    uint8_t used;
    uint8_t type;              /* OBJ_TYPE_DEVICE or OBJ_TYPE_BLOCKDEV */
    char name[VFS_NAME_MAX];
    uint32_t dev;
    uint32_t mode;
    int driver_id;
    int open_refs;
    int ram_id;
} devfs_node_t;

typedef struct devfs_ram {
    uint8_t used;
    uint32_t sectors;
    uint8_t data[DEVFS_RAM_BYTES];
} devfs_ram_t;

static devfs_fd_t devfs_fds[DEVFS_FD_MAX];
#if defined(DELTA_HOST_TEST)
static devfs_node_t devfs_nodes[DEVFS_NODE_MAX];
static devfs_ram_t devfs_rams[DEVFS_RAM_MAX];
#else
static devfs_node_t *devfs_nodes;
static devfs_ram_t *devfs_rams;
#endif
static uint8_t devfs_sector[BLOCK_SECTOR_SIZE];

#if !defined(DELTA_HOST_TEST)
/* Медленная heap-аллокация в ядре: удерживает .bss маленьким и
 * даёт место для безопасного bootstrap-стека. Host-сборка использует
 * статические массивы. */
static void devfs_storage_init(void)
{
    if (devfs_nodes)
        return;
    devfs_nodes = kzalloc(sizeof(devfs_nodes[0]) * DEVFS_NODE_MAX);
    devfs_rams  = kzalloc(sizeof(devfs_rams[0]) * DEVFS_RAM_MAX);
}
#else
static void devfs_storage_init(void) { }
#endif

static void devfs_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

/* Weak hooks for host builds (devfs_host_test links devfs.c without the
 * kernel input core; the real kernel provides strong input_* symbols). */
__attribute__((weak)) int input_device_count(void) { return 0; }
__attribute__((weak)) int input_device_info(unsigned index,
                                            struct sys_input_dev_info *out)
{
    (void)index;
    if (out)
        devfs_zero(out, (uint32_t)sizeof(*out));
    return 0;
}
__attribute__((weak)) int input_read(unsigned index,
                                     struct sys_input_event *buf,
                                     unsigned max_events)
{
    (void)index; (void)buf; (void)max_events;
    return -1;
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

static int devfs_find_drive(const char *name)
{
    unsigned d;
    char buf[16];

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

static int devfs_find_node(uint8_t type, const char *name)
{
    uint32_t i;
    if (!name)
        return -1;
    for (i = 0; i < DEVFS_NODE_MAX; i++) {
        if (devfs_nodes[i].used && devfs_nodes[i].type == type &&
            devfs_streq(devfs_nodes[i].name, name))
            return (int)i;
    }
    return -1;
}

static int devfs_alloc_node(void)
{
    uint32_t i;
    for (i = 0; i < DEVFS_NODE_MAX; i++)
        if (!devfs_nodes[i].used)
            return (int)i;
    return -1;
}

static int devfs_alloc_ram(uint32_t sectors)
{
    uint32_t i;
    for (i = 0; i < DEVFS_RAM_MAX; i++) {
        if (!devfs_rams[i].used) {
            devfs_zero(&devfs_rams[i], sizeof(devfs_rams[i]));
            devfs_rams[i].used = 1;
            devfs_rams[i].sectors = sectors;
            return (int)i;
        }
    }
    return -1;
}

static uint32_t devfs_node_perms(const devfs_node_t *node)
{
    uint32_t perms = 0;
    uint32_t mode = node ? node->mode : 0600u;
    if (mode & 0444u)
        perms |= VFS_PERM_READ;
    if (mode & 0222u)
        perms |= VFS_PERM_WRITE;
    if (mode & 0111u)
        perms |= VFS_PERM_EXEC;
    return perms;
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

static void devfs_fill_dynamic_block_obj(object_info_t *out,
                                         const devfs_node_t *node)
{
    uint64_t bytes = 0;
    vfs_object_info_init(out);
    out->type = OBJ_TYPE_BLOCKDEV;
    if (node->ram_id >= 0 && node->ram_id < (int)DEVFS_RAM_MAX)
        bytes = (uint64_t)devfs_rams[node->ram_id].sectors * BLOCK_SECTOR_SIZE;
    out->permissions = devfs_node_perms(node);
    if (!(out->permissions & VFS_PERM_WRITE))
        out->flags |= VFS_OBJ_FLAG_READONLY;
    out->size = bytes > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)bytes;
    devfs_copy_text(out->name, sizeof(out->name), node->name);
    out->reserved = 0;
}

static void devfs_fill_dynamic_dev_obj(object_info_t *out,
                                       const devfs_node_t *node)
{
    vfs_object_info_init(out);
    out->type = OBJ_TYPE_DEVICE;
    out->permissions = devfs_node_perms(node);
    out->size = 0;
    devfs_copy_text(out->name, sizeof(out->name), node->name);
    out->reserved = 0;
}

static int devfs_disks_stat(void *ctx, const char *path, object_info_t *out)
{
    const char *child;
    char name[VFS_NAME_MAX];
    int drive, node;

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
    if (drive >= 0) {
        devfs_fill_blockdev_obj(out, (unsigned)drive, name);
        return 1;
    }
    node = devfs_find_node(OBJ_TYPE_BLOCKDEV, name);
    if (node < 0)
        return 0;
    devfs_fill_dynamic_block_obj(out, &devfs_nodes[node]);
    return 1;
}

static int devfs_disks_list(void *ctx, const char *path, vfs_list_cb cb,
                            void *cb_ctx)
{
    const char *child;
    unsigned d, i;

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
    for (i = 0; i < DEVFS_NODE_MAX; i++) {
        object_info_t info;
        if (!devfs_nodes[i].used ||
            devfs_nodes[i].type != OBJ_TYPE_BLOCKDEV)
            continue;
        devfs_fill_dynamic_block_obj(&info, &devfs_nodes[i]);
        cb(&info, cb_ctx);
    }
    return 1;
}

static int devfs_input_event_index(const char *name)
{
    unsigned i = 0;
    uint32_t value = 0;
    unsigned digits = 0;

    if (!name)
        return -1;
    while (i < 5 && name[i])
        i++;
    if (i != 5)
        return -1;
    if (!(name[0] == 'e' && name[1] == 'v' && name[2] == 'e' &&
          name[3] == 'n' && name[4] == 't'))
        return -1;
    for (i = 5; name[i]; i++) {
        char c = name[i];
        if (c < '0' || c > '9')
            return -1;
        if (value > 100000u)
            return -1;
        value = value * 10u + (uint32_t)(c - '0');
        digits++;
    }
    if (!digits || digits > 6)
        return -1;
    return (int)value;
}

static void devfs_input_basename(const char *path, char *out, uint32_t cap)
{
    const char *base = path;
    uint32_t i = 0;

    if (!path || !out || cap == 0)
        return;
    for (i = 0; path[i]; i++) {
        if (path[i] == '/')
            base = path + i + 1;
    }
    devfs_copy_text(out, cap, base);
}

static int devfs_input_stat(void *ctx, const char *path, object_info_t *out)
{
    const char *child;
    char name[VFS_NAME_MAX];
    int idx;

    (void)ctx;
    if (!path || !out)
        return 0;
    if (!devfs_split(path, "/dev/input", &child))
        return 0;
    vfs_object_info_init(out);
    if (devfs_is_dir_child(child)) {
        out->type = OBJ_TYPE_DIRECTORY;
        out->flags = VFS_OBJ_FLAG_DIRECTORY;
        out->permissions = VFS_PERM_READ | VFS_PERM_EXEC;
        devfs_copy_text(out->name, sizeof(out->name), "input");
        out->reserved = 0;
        return 1;
    }
    if (!devfs_child_name(child, name, sizeof(name)))
        return 0;
    idx = devfs_input_event_index(name);
    if (idx < 0 || idx >= input_device_count())
        return 0;
    {
        struct sys_input_dev_info di;
        if (!input_device_info((unsigned)idx, &di))
            return 0;
    }
    out->type = OBJ_TYPE_DEVICE;
    out->permissions = VFS_PERM_READ;
    out->size = 0;
    devfs_copy_text(out->name, sizeof(out->name), name);
    out->reserved = 0;
    return 1;
}

static int devfs_input_list(void *ctx, const char *path, vfs_list_cb cb,
                            void *cb_ctx)
{
    const char *child;
    int n, i;

    (void)ctx;
    if (!path || !cb)
        return 0;
    if (!devfs_split(path, "/dev/input", &child))
        return 0;
    if (!devfs_is_dir_child(child))
        return 0;
    n = input_device_count();
    for (i = 0; i < n; i++) {
        object_info_t info;
        struct sys_input_dev_info di;
        if (!input_device_info((unsigned)i, &di))
            continue;
        vfs_object_info_init(&info);
        info.type = OBJ_TYPE_DEVICE;
        info.permissions = VFS_PERM_READ;
        devfs_input_basename(di.path, info.name, sizeof(info.name));
        if (!info.name[0]) {
            static const char prefix[] = "event";
            uint32_t k = 0, j = 0;
            while (prefix[k] && k + 1 < sizeof(info.name))
                info.name[k] = prefix[k], k++;
            if (i == 0)
                info.name[k++] = '0';
            else {
                char digits[10];
                unsigned dn = 0;
                uint32_t v = (uint32_t)i;
                while (v && dn < sizeof(digits)) {
                    digits[dn++] = (char)('0' + (v % 10u));
                    v /= 10u;
                }
                while (dn > 0 && k + 1 < sizeof(info.name))
                    info.name[k++] = digits[--dn];
            }
            info.name[k] = '\0';
            (void)j;
        }
        info.reserved = 0;
        cb(&info, cb_ctx);
    }
    return 1;
}

static int devfs_dev_stat(void *ctx, const char *path, object_info_t *out)
{
    const char *child;
    char name[VFS_NAME_MAX];
    int node;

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
    if (devfs_streq(name, "input")) {
        out->type = OBJ_TYPE_DIRECTORY;
        out->flags = VFS_OBJ_FLAG_DIRECTORY;
        out->permissions = VFS_PERM_READ | VFS_PERM_EXEC;
        devfs_copy_text(out->name, sizeof(out->name), "input");
        out->reserved = 0;
        return 1;
    }
    if (!devfs_streq(name, "null") && !devfs_streq(name, "zero")) {
        node = devfs_find_node(OBJ_TYPE_DEVICE, name);
        if (node < 0)
            return 0;
        devfs_fill_dynamic_dev_obj(out, &devfs_nodes[node]);
        return 1;
    }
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
    {
        object_info_t info;
        vfs_object_info_init(&info);
        info.type = OBJ_TYPE_DIRECTORY;
        info.flags = VFS_OBJ_FLAG_DIRECTORY;
        info.permissions = VFS_PERM_READ | VFS_PERM_EXEC;
        devfs_copy_text(info.name, sizeof(info.name), "input");
        info.reserved = 0;
        cb(&info, cb_ctx);
    }
    for (i = 0; i < DEVFS_NODE_MAX; i++) {
        object_info_t info;
        if (!devfs_nodes[i].used ||
            devfs_nodes[i].type != OBJ_TYPE_DEVICE)
            continue;
        devfs_fill_dynamic_dev_obj(&info, &devfs_nodes[i]);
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
    /* 0..2 are the console descriptors in the unified POSIX space. */
    for (i = DEVFS_FD_FIRST; i < DEVFS_FD_MAX; i++)
        if (!devfs_fds[i].used)
            return (int)i;
    return -1;
}

static int devfs_release(int fd)
{
    devfs_fd_t *h = devfs_get_fd(fd);
    if (!h)
        return -1;
    if (h->node_idx >= 0 && h->node_idx < (int)DEVFS_NODE_MAX &&
        devfs_nodes[h->node_idx].used &&
        devfs_nodes[h->node_idx].open_refs > 0)
        devfs_nodes[h->node_idx].open_refs--;
    devfs_zero(h, sizeof(*h));
    return 0;
}

static devfs_fd_t *devfs_new_handle(void)
{
    int fd = devfs_alloc_fd();
    devfs_fd_t *h;
    if (fd < 0)
        return 0;
    h = &devfs_fds[fd];
    devfs_zero(h, sizeof(*h));
    h->used = 1;
    h->drive = -1;
    h->ram_id = -1;
    h->node_idx = -1;
    h->input_idx = -1;
    return h;
}

static int devfs_info_from_handle(const devfs_fd_t *h, blockdev_info_t *out)
{
    if (!h || !out)
        return 0;
    devfs_zero(out, sizeof(*out));
    if (h->ram_id >= 0) {
        uint32_t idx = (uint32_t)h->ram_id;
        if (idx >= DEVFS_RAM_MAX || !devfs_rams[idx].used)
            return 0;
        out->total_blocks = devfs_rams[idx].sectors;
        out->block_size = BLOCK_SECTOR_SIZE;
        out->free_blocks = 0;
        devfs_copy_text(out->model, sizeof(out->model), "DELTA-RAM");
        return 1;
    }
    if (h->drive < 0 || h->drive >= (int)BLOCK_DRIVE_COUNT ||
        !block_present((unsigned)h->drive))
        return 0;
    out->total_blocks = block_sector_count((unsigned)h->drive);
    out->block_size = BLOCK_SECTOR_SIZE;
    out->free_blocks = 0;
    block_model((unsigned)h->drive, out->model, sizeof(out->model));
    return 1;
}

static int devfs_backend_read(const devfs_fd_t *h, uint32_t sector, void *buf)
{
    if (h->ram_id >= 0) {
        uint32_t idx = (uint32_t)h->ram_id;
        if (idx >= DEVFS_RAM_MAX || !devfs_rams[idx].used ||
            sector >= devfs_rams[idx].sectors)
            return 0;
        devfs_copy_bytes(buf,
                         devfs_rams[idx].data + (uint32_t)sector * BLOCK_SECTOR_SIZE,
                         BLOCK_SECTOR_SIZE);
        return 1;
    }
    if (h->drive < 0)
        return 0;
    return block_read((unsigned)h->drive, sector, buf);
}

static int devfs_backend_write(devfs_fd_t *h, uint32_t sector, const void *buf)
{
    if (h->ram_id >= 0) {
        uint32_t idx = (uint32_t)h->ram_id;
        if (idx >= DEVFS_RAM_MAX || !devfs_rams[idx].used ||
            sector >= devfs_rams[idx].sectors)
            return 0;
        devfs_copy_bytes(devfs_rams[idx].data +
                             (uint32_t)sector * BLOCK_SECTOR_SIZE,
                         buf, BLOCK_SECTOR_SIZE);
        return 1;
    }
    if (h->drive < 0)
        return 0;
    return block_write((unsigned)h->drive, sector, buf);
}

static uint64_t devfs_backend_total(const devfs_fd_t *h)
{
    if (h->ram_id >= 0) {
        uint32_t idx = (uint32_t)h->ram_id;
        if (idx >= DEVFS_RAM_MAX || !devfs_rams[idx].used)
            return 0;
        return (uint64_t)devfs_rams[idx].sectors * BLOCK_SECTOR_SIZE;
    }
    if (h->drive < 0)
        return 0;
    return (uint64_t)block_sector_count((unsigned)h->drive) * BLOCK_SECTOR_SIZE;
}

int devfs_create_device(const char *path, uint32_t dev, uint32_t mode,
                        int driver_id)
{
    devfs_storage_init();
    const char *child;
    char name[VFS_NAME_MAX];
    int idx;

    if (!path || !devfs_split(path, "/dev", &child) ||
        !devfs_child_name(child, name, sizeof(name)))
        return -1;
    if (devfs_streq(name, "null") || devfs_streq(name, "zero"))
        return -1;
    if (dev != DELTA_DEV_NULL && dev != DELTA_DEV_ZERO)
        return -1;
    if (devfs_find_node(OBJ_TYPE_DEVICE, name) >= 0)
        return -1;
    idx = devfs_alloc_node();
    if (idx < 0)
        return -1;
    devfs_zero(&devfs_nodes[idx], sizeof(devfs_nodes[idx]));
    devfs_nodes[idx].used = 1;
    devfs_nodes[idx].type = OBJ_TYPE_DEVICE;
    devfs_copy_text(devfs_nodes[idx].name, sizeof(devfs_nodes[idx].name), name);
    devfs_nodes[idx].dev = dev;
    devfs_nodes[idx].mode = (mode & 0777u) ? (mode & 0777u) : 0600u;
    devfs_nodes[idx].driver_id = driver_id;
    devfs_nodes[idx].open_refs = 0;
    devfs_nodes[idx].ram_id = -1;
    vfs_cache_invalidate("/dev");
    return 0;
}

int devfs_create_blockdev(const char *path, uint32_t dev, uint32_t mode,
                          int driver_id)
{
    devfs_storage_init();
    const char *child;
    char name[VFS_NAME_MAX];
    uint32_t sectors;
    int idx, ram;

    if (!path || !devfs_split(path, "/disks", &child) ||
        !devfs_child_name(child, name, sizeof(name)))
        return -1;
    if (devfs_find_drive(name) >= 0)
        return -1;
    if (devfs_find_node(OBJ_TYPE_BLOCKDEV, name) >= 0)
        return -1;
    sectors = dev ? dev : 8u;
    if (sectors > DELTA_BLOCKDEV_RAM_MAX_SECTORS)
        return -1;
    ram = devfs_alloc_ram(sectors);
    if (ram < 0)
        return -1;
    idx = devfs_alloc_node();
    if (idx < 0) {
        devfs_rams[ram].used = 0;
        return -1;
    }
    devfs_zero(&devfs_nodes[idx], sizeof(devfs_nodes[idx]));
    devfs_nodes[idx].used = 1;
    devfs_nodes[idx].type = OBJ_TYPE_BLOCKDEV;
    devfs_copy_text(devfs_nodes[idx].name, sizeof(devfs_nodes[idx].name), name);
    devfs_nodes[idx].dev = sectors;
    devfs_nodes[idx].mode = (mode & 0777u) ? (mode & 0777u) : 0600u;
    devfs_nodes[idx].driver_id = driver_id;
    devfs_nodes[idx].open_refs = 0;
    devfs_nodes[idx].ram_id = ram;
    vfs_cache_invalidate(NULL);
    return 0;
}

int devfs_driver_busy(int driver_id)
{
    devfs_storage_init();
    uint32_t i;
    if (driver_id <= 0)
        return 0;
    for (i = 0; i < DEVFS_NODE_MAX; i++) {
        if (devfs_nodes[i].used && devfs_nodes[i].driver_id == driver_id &&
            devfs_nodes[i].open_refs > 0)
            return 1;
    }
    return 0;
}

int devfs_remove_driver_nodes(int driver_id)
{
    devfs_storage_init();
    uint32_t i;
    int removed = 0;
    if (driver_id <= 0 || devfs_driver_busy(driver_id))
        return -1;
    for (i = 0; i < DEVFS_NODE_MAX; i++) {
        devfs_node_t *n = &devfs_nodes[i];
        if (!n->used || n->driver_id != driver_id)
            continue;
        if (n->ram_id >= 0 && n->ram_id < (int)DEVFS_RAM_MAX)
            devfs_rams[n->ram_id].used = 0;
        devfs_zero(n, sizeof(*n));
        removed = 1;
    }
    if (removed)
        vfs_cache_invalidate(NULL);
    return removed ? 0 : -1;
}

int devfs_device_open(const char *path, int flags)
{
    devfs_storage_init();
    const char *child;
    char name[VFS_NAME_MAX];
    int drive, access, node;
    devfs_fd_t *h;

    if (!path)
        return -1;
    access = flags & 3;
    if (devfs_split(path, "/disks", &child)) {
        int ro;
        if (!devfs_child_name(child, name, sizeof(name)))
            return -1;
        drive = devfs_find_drive(name);
        if (drive >= 0) {
            ro = devfs_is_ro((unsigned)drive);
            if (ro && (access == 1 || access == 2))
                return -1;
            h = devfs_new_handle();
            if (!h)
                return -1;
            h->kind = DEVFS_KIND_DEVICE;
            h->special = DEVFS_SPEC_NONE;
            h->can_read = (uint8_t)(access != 1);
            h->can_write = (uint8_t)(access != 0 && !ro);
            h->drive = drive;
            return (int)(h - devfs_fds);
        }
        node = devfs_find_node(OBJ_TYPE_BLOCKDEV, name);
        if (node < 0)
            return -1;
        {
            devfs_node_t *n = &devfs_nodes[node];
            uint32_t perms = devfs_node_perms(n);
            if ((access == 1 || access == 2) && !(perms & VFS_PERM_WRITE))
                return -1;
            h = devfs_new_handle();
            if (!h)
                return -1;
            h->kind = DEVFS_KIND_DEVICE;
            h->special = DEVFS_SPEC_NONE;
            h->can_read = (uint8_t)(access != 1 && (perms & VFS_PERM_READ));
            h->can_write = (uint8_t)(access != 0 && (perms & VFS_PERM_WRITE));
            h->ram_id = n->ram_id;
            h->node_idx = node;
            n->open_refs++;
            return (int)(h - devfs_fds);
        }
    }
    if (devfs_split(path, "/dev/input", &child)) {
        int idx;
        if (!devfs_child_name(child, name, sizeof(name)))
            return -1;
        idx = devfs_input_event_index(name);
        if (idx < 0 || idx >= input_device_count())
            return -1;
        if (access == 1)
            return -1;
        h = devfs_new_handle();
        if (!h)
            return -1;
        h->kind = DEVFS_KIND_DEVICE;
        h->special = DEVFS_SPEC_INPUT;
        h->can_read = (uint8_t)(access != 1);
        h->can_write = 0;
        h->input_idx = idx;
        return (int)(h - devfs_fds);
    }
    if (devfs_split(path, "/dev", &child)) {
        int is_null = 0;
        if (!devfs_child_name(child, name, sizeof(name)))
            return -1;
        if (devfs_streq(name, "null") || devfs_streq(name, "zero")) {
            is_null = devfs_streq(name, "null");
            h = devfs_new_handle();
            if (!h)
                return -1;
            h->kind = DEVFS_KIND_DEVICE;
            h->special = (uint8_t)(is_null ? DEVFS_SPEC_NULL : DEVFS_SPEC_ZERO);
            h->can_read = (uint8_t)(access != 1);
            h->can_write = (uint8_t)(access != 0);
            return (int)(h - devfs_fds);
        }
        node = devfs_find_node(OBJ_TYPE_DEVICE, name);
        if (node < 0)
            return -1;
        {
            devfs_node_t *n = &devfs_nodes[node];
            uint32_t perms = devfs_node_perms(n);
            if (n->dev != DELTA_DEV_NULL && n->dev != DELTA_DEV_ZERO)
                return -1;
            if (access != 1 && !(perms & VFS_PERM_READ))
                return -1;
            if (access != 0 && !(perms & VFS_PERM_WRITE))
                return -1;
            h = devfs_new_handle();
            if (!h)
                return -1;
            h->kind = DEVFS_KIND_DEVICE;
            h->special = (uint8_t)(n->dev == DELTA_DEV_NULL
                                       ? DEVFS_SPEC_NULL
                                       : DEVFS_SPEC_ZERO);
            h->can_read = (uint8_t)(access != 1);
            h->can_write = (uint8_t)(access != 0);
            h->node_idx = node;
            n->open_refs++;
            return (int)(h - devfs_fds);
        }
    }
    return -1;
}

int devfs_device_read(int fd, void *buf, uint32_t count)
{
    devfs_storage_init();
    devfs_fd_t *h = devfs_get_fd(fd);
    uint8_t *dst = (uint8_t *)buf;
    uint32_t done = 0;

    if (!h || h->kind != DEVFS_KIND_DEVICE || !h->can_read)
        return -1;
    if (!buf && count)
        return -1;
    if (h->special == DEVFS_SPEC_NULL)
        return 0;
    if (h->special == DEVFS_SPEC_INPUT) {
        uint32_t esz = (uint32_t)sizeof(struct sys_input_event);
        unsigned max = count / esz;
        int n;
        if (max == 0)
            return -1;
        n = input_read((unsigned)h->input_idx,
                       (struct sys_input_event *)buf, max);
        if (n < 0)
            return -1;
        return (int)((uint32_t)n * esz);
    }
    if (count > 0x7FFFFFFFu)
        count = 0x7FFFFFFFu;
    if (h->special == DEVFS_SPEC_ZERO) {
        devfs_zero(dst, count);
        return (int)count;
    }
    if (h->drive < 0 && h->ram_id < 0)
        return -1;
    {
        uint64_t total = devfs_backend_total(h);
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
            if (!devfs_backend_read(h, sector, devfs_sector))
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
    devfs_storage_init();
    devfs_fd_t *h = devfs_get_fd(fd);
    const uint8_t *src = (const uint8_t *)buf;
    uint32_t done = 0;

    if (!h || h->kind != DEVFS_KIND_DEVICE || !h->can_write)
        return -1;
    if (!buf && count)
        return -1;
    if (h->special == DEVFS_SPEC_INPUT)
        return -1;
    if (h->special == DEVFS_SPEC_NULL || h->special == DEVFS_SPEC_ZERO) {
        if (count > 0x7FFFFFFFu)
            count = 0x7FFFFFFFu;
        return (int)count;
    }
    if ((h->drive < 0 && h->ram_id < 0) || count > 0x7FFFFFFFu)
        return -1;
    {
        uint64_t total = devfs_backend_total(h);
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
                if (!devfs_backend_write(h, sector, src + done))
                    return -1;
            } else {
                if (!devfs_backend_read(h, sector, devfs_sector))
                    return -1;
                devfs_copy_bytes(devfs_sector + off, src + done, chunk);
                if (!devfs_backend_write(h, sector, devfs_sector))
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
    devfs_storage_init();
    devfs_fd_t *h = devfs_get_fd(fd);

    if (!h)
        return -1;
    if (request == DELTA_DEV_IOCTL_GET_INFO) {
        if (!arg)
            return -1;
        return devfs_info_from_handle(h, (blockdev_info_t *)arg) ? 0 : -1;
    }
    if (request == DELTA_DEV_IOCTL_FLUSH) {
        if (h->special != DEVFS_SPEC_NONE || h->ram_id >= 0)
            return 0;
        return h->drive >= 0 ? 0 : -1;
    }
    return -1;
}

int devfs_device_close(int fd)
{
    devfs_storage_init();
    return devfs_release(fd);
}

int devfs_blockdev_open(const char *path)
{
    devfs_storage_init();
    const char *child;
    char name[VFS_NAME_MAX];
    int drive, node;
    devfs_fd_t *h;

    if (!path)
        return -1;
    if (!devfs_split(path, "/disks", &child))
        return -1;
    if (!devfs_child_name(child, name, sizeof(name)))
        return -1;
    drive = devfs_find_drive(name);
    if (drive >= 0) {
        h = devfs_new_handle();
        if (!h)
            return -1;
        h->kind = DEVFS_KIND_BLOCK;
        h->special = DEVFS_SPEC_NONE;
        h->can_read = 1;
        h->can_write = (uint8_t)!devfs_is_ro((unsigned)drive);
        h->drive = drive;
        return (int)(h - devfs_fds);
    }
    node = devfs_find_node(OBJ_TYPE_BLOCKDEV, name);
    if (node < 0)
        return -1;
    {
        devfs_node_t *n = &devfs_nodes[node];
        uint32_t perms = devfs_node_perms(n);
        h = devfs_new_handle();
        if (!h)
            return -1;
        h->kind = DEVFS_KIND_BLOCK;
        h->special = DEVFS_SPEC_NONE;
        h->can_read = (uint8_t)((perms & VFS_PERM_READ) != 0);
        h->can_write = (uint8_t)((perms & VFS_PERM_WRITE) != 0);
        h->ram_id = n->ram_id;
        h->node_idx = node;
        n->open_refs++;
        return (int)(h - devfs_fds);
    }
}

int devfs_blockdev_read(int fd, void *buf, uint32_t blocks, uint64_t offset)
{
    devfs_storage_init();
    devfs_fd_t *h = devfs_get_fd(fd);
    uint8_t *dst = (uint8_t *)buf;
    uint64_t total;
    uint32_t i;

    if (!h || h->kind != DEVFS_KIND_BLOCK ||
        (h->drive < 0 && h->ram_id < 0) || !h->can_read)
        return -1;
    if (!buf && blocks)
        return -1;
    if (blocks == 0)
        return 0;
    if (blocks > 0x7FFFFFFFu)
        return -1;
    if (h->ram_id >= 0) {
        uint32_t idx = (uint32_t)h->ram_id;
        if (idx >= DEVFS_RAM_MAX || !devfs_rams[idx].used)
            return -1;
        total = devfs_rams[idx].sectors;
    } else {
        total = block_sector_count((unsigned)h->drive);
    }
    if (offset > total || (uint64_t)blocks > total - offset)
        return -1;
    for (i = 0; i < blocks; i++) {
        if (!devfs_backend_read(h, (uint32_t)(offset + i),
                                dst + (uint32_t)i * BLOCK_SECTOR_SIZE))
            return -1;
    }
    return (int)blocks;
}

int devfs_blockdev_write(int fd, const void *buf, uint32_t blocks,
                         uint64_t offset)
{
    devfs_storage_init();
    devfs_fd_t *h = devfs_get_fd(fd);
    const uint8_t *src = (const uint8_t *)buf;
    uint64_t total;
    uint32_t i;

    if (!h || h->kind != DEVFS_KIND_BLOCK ||
        (h->drive < 0 && h->ram_id < 0) || !h->can_write)
        return -1;
    if (!buf && blocks)
        return -1;
    if (blocks == 0)
        return 0;
    if (blocks > 0x7FFFFFFFu)
        return -1;
    if (h->ram_id >= 0) {
        uint32_t idx = (uint32_t)h->ram_id;
        if (idx >= DEVFS_RAM_MAX || !devfs_rams[idx].used)
            return -1;
        total = devfs_rams[idx].sectors;
    } else {
        total = block_sector_count((unsigned)h->drive);
    }
    if (offset > total || (uint64_t)blocks > total - offset)
        return -1;
    for (i = 0; i < blocks; i++) {
        if (!devfs_backend_write(h, (uint32_t)(offset + i),
                                 src + (uint32_t)i * BLOCK_SECTOR_SIZE))
            return -1;
    }
    return (int)blocks;
}

int devfs_blockdev_flush(int fd)
{
    devfs_storage_init();
    devfs_fd_t *h = devfs_get_fd(fd);
    if (!h || h->kind != DEVFS_KIND_BLOCK)
        return -1;
    return 0;
}

int devfs_blockdev_close(int fd)
{
    devfs_storage_init();
    return devfs_release(fd);
}

int devfs_blockdev_info(int fd, blockdev_info_t *out)
{
    devfs_storage_init();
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

static const vfs_ops_t devfs_input_ops = {
    "devfs-input",
    devfs_input_stat,
    devfs_input_list
};

void devfs_init(void)
{
    devfs_storage_init();
    uint32_t i;
    for (i = 0; i < DEVFS_FD_MAX; i++)
        devfs_zero(&devfs_fds[i], sizeof(devfs_fds[i]));
    for (i = 0; i < DEVFS_NODE_MAX; i++)
        devfs_zero(&devfs_nodes[i], sizeof(devfs_nodes[i]));
    for (i = 0; i < DEVFS_RAM_MAX; i++)
        devfs_zero(&devfs_rams[i], sizeof(devfs_rams[i]));
    (void)vfs_mount("/disks", &devfs_disks_ops, 0);
    (void)vfs_mount("/dev", &devfs_dev_ops, 0);
    (void)vfs_mount("/dev/input", &devfs_input_ops, 0);
}
