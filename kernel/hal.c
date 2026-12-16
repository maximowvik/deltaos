/* kernel/hal.c — базовый HAL: реестр устройств и слой дескрипторов
 * (TODO 2.1.1). */

#include <stddef.h>

#include "hal.h"

#include "kernel/syscall.h"
#include "drivers/filesystem/devfs.h"

typedef struct hal_registered_device {
    int used;
    char name[HAL_NAME_MAX];
    char path[HAL_PATH_MAX];
    char driver[HAL_DRIVER_MAX];
    hal_device_type_t type;
    uint32_t flags;
    const hal_device_ops_t *ops;
    void *ctx;
    int open_count;
} hal_registered_device_t;

struct hal_device {
    int used;
    int entry;       /* индекс в g_hal_devices; -1 — прямой мост devfs */
    int backend_fd;
    int flags;
    const hal_device_ops_t *ops;
    void *ctx;
};

static hal_registered_device_t g_hal_devices[HAL_MAX_DEVICES];
static struct hal_device g_hal_handles[HAL_MAX_HANDLES];
static int g_hal_ready;

static unsigned hal_strlen(const char *s)
{
    unsigned n = 0;

    if (!s)
        return 0;
    while (s[n])
        n++;
    return n;
}

static int hal_same(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void hal_copy_text(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;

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

static int hal_find_name(const char *name)
{
    unsigned i;

    if (!name)
        return -1;
    for (i = 0; i < HAL_MAX_DEVICES; i++) {
        if (g_hal_devices[i].used &&
            hal_same(g_hal_devices[i].name, name))
            return (int)i;
    }
    return -1;
}

static int hal_find_path(const char *path)
{
    unsigned i;

    if (!path)
        return -1;
    for (i = 0; i < HAL_MAX_DEVICES; i++) {
        if (g_hal_devices[i].used &&
            hal_same(g_hal_devices[i].path, path))
            return (int)i;
    }
    return -1;
}

static void hal_clear_device(hal_registered_device_t *dev)
{
    dev->used = 0;
    dev->name[0] = '\0';
    dev->path[0] = '\0';
    dev->driver[0] = '\0';
    dev->type = HAL_DEVICE_OTHER;
    dev->flags = 0;
    dev->ops = NULL;
    dev->ctx = NULL;
    dev->open_count = 0;
}

static void hal_clear_handle(struct hal_device *dev)
{
    dev->used = 0;
    dev->entry = -1;
    dev->backend_fd = -1;
    dev->flags = 0;
    dev->ops = NULL;
    dev->ctx = NULL;
}

static struct hal_device *hal_handle_lookup(hal_device_t *dev)
{
    unsigned i;

    if (!dev)
        return NULL;
    for (i = 0; i < HAL_MAX_HANDLES; i++) {
        if (&g_hal_handles[i] == dev && g_hal_handles[i].used)
            return &g_hal_handles[i];
    }
    return NULL;
}

static struct hal_device *hal_handle_alloc(void)
{
    unsigned i;

    for (i = 0; i < HAL_MAX_HANDLES; i++) {
        if (!g_hal_handles[i].used) {
            hal_clear_handle(&g_hal_handles[i]);
            return &g_hal_handles[i];
        }
    }
    return NULL;
}

/* Мост HAL -> devfs для встроенных устройств и fallback-путей. */
static int hal_devfs_open(void *ctx, int flags)
{
    if (!ctx)
        return -1;
    return devfs_device_open((const char *)ctx, flags);
}

static int hal_devfs_close(void *ctx, int fd)
{
    (void)ctx;
    return devfs_device_close(fd);
}

static int hal_devfs_read(void *ctx, int fd, void *buf, uint32_t count)
{
    (void)ctx;
    return devfs_device_read(fd, buf, count);
}

static int hal_devfs_write(void *ctx, int fd, const void *buf, uint32_t count)
{
    (void)ctx;
    return devfs_device_write(fd, buf, count);
}

static int hal_devfs_ioctl(void *ctx, int fd, int request, void *arg)
{
    (void)ctx;
    return devfs_device_ioctl(fd, request, arg);
}

static const hal_device_ops_t g_hal_devfs_ops = {
    hal_devfs_open,
    hal_devfs_close,
    hal_devfs_read,
    hal_devfs_write,
    hal_devfs_ioctl
};

static char hal_null_path[] = "/dev/null";
static char hal_zero_path[] = "/dev/zero";

void hal_init(void)
{
    unsigned i;
    hal_device_desc_t desc;

    g_hal_ready = 0;
    for (i = 0; i < HAL_MAX_DEVICES; i++)
        hal_clear_device(&g_hal_devices[i]);
    for (i = 0; i < HAL_MAX_HANDLES; i++)
        hal_clear_handle(&g_hal_handles[i]);
    g_hal_ready = 1;

    desc.name = "null";
    desc.path = "/dev/null";
    desc.driver = "devfs";
    desc.type = HAL_DEVICE_CHAR;
    desc.flags = HAL_DEV_READABLE | HAL_DEV_WRITABLE | HAL_DEV_IOCTL;
    desc.ops = &g_hal_devfs_ops;
    desc.ctx = hal_null_path;
    (void)hal_register_device(&desc);

    desc.name = "zero";
    desc.path = "/dev/zero";
    desc.driver = "devfs";
    desc.type = HAL_DEVICE_CHAR;
    desc.flags = HAL_DEV_READABLE | HAL_DEV_WRITABLE | HAL_DEV_IOCTL;
    desc.ops = &g_hal_devfs_ops;
    desc.ctx = hal_zero_path;
    (void)hal_register_device(&desc);
}

int hal_ready(void)
{
    return g_hal_ready;
}

int hal_register_device(const hal_device_desc_t *desc)
{
    unsigned i;

    if (!g_hal_ready || !desc || !desc->name || !desc->path || !desc->ops)
        return -1;
    if (!desc->name[0] || desc->path[0] != '/')
        return -1;
    if (desc->type != HAL_DEVICE_CHAR && desc->type != HAL_DEVICE_BLOCK &&
        desc->type != HAL_DEVICE_OTHER)
        return -1;
    if (!desc->ops->open || !desc->ops->close)
        return -1;
    if (hal_strlen(desc->name) >= HAL_NAME_MAX ||
        hal_strlen(desc->path) >= HAL_PATH_MAX)
        return -1;
    if (desc->driver && hal_strlen(desc->driver) >= HAL_DRIVER_MAX)
        return -1;
    if (hal_find_name(desc->name) >= 0 || hal_find_path(desc->path) >= 0)
        return -1;

    for (i = 0; i < HAL_MAX_DEVICES; i++) {
        hal_registered_device_t *dev = &g_hal_devices[i];
        if (dev->used)
            continue;
        hal_clear_device(dev);
        hal_copy_text(dev->name, sizeof(dev->name), desc->name);
        hal_copy_text(dev->path, sizeof(dev->path), desc->path);
        hal_copy_text(dev->driver, sizeof(dev->driver),
                      desc->driver ? desc->driver : "");
        dev->type = desc->type;
        dev->flags = desc->flags;
        dev->ops = desc->ops;
        dev->ctx = desc->ctx;
        dev->used = 1;
        return (int)i + 1;
    }
    return -1;
}

int hal_unregister_device(const char *path)
{
    int idx = hal_find_path(path);

    if (idx < 0)
        return -1;
    if (g_hal_devices[idx].open_count > 0)
        return -1;
    hal_clear_device(&g_hal_devices[idx]);
    return 0;
}

int hal_device_count(void)
{
    unsigned i, n = 0;

    for (i = 0; i < HAL_MAX_DEVICES; i++) {
        if (g_hal_devices[i].used)
            n++;
    }
    return (int)n;
}

int hal_device_info_at(unsigned index, hal_device_info_t *out)
{
    unsigned i, seen = 0;

    if (!out)
        return 0;
    out->name[0] = '\0';
    out->path[0] = '\0';
    out->driver[0] = '\0';
    out->type = HAL_DEVICE_OTHER;
    out->flags = 0;
    for (i = 0; i < HAL_MAX_DEVICES; i++) {
        if (!g_hal_devices[i].used)
            continue;
        if (seen == index) {
            hal_copy_text(out->name, sizeof(out->name),
                          g_hal_devices[i].name);
            hal_copy_text(out->path, sizeof(out->path),
                          g_hal_devices[i].path);
            hal_copy_text(out->driver, sizeof(out->driver),
                          g_hal_devices[i].driver);
            out->type = g_hal_devices[i].type;
            out->flags = g_hal_devices[i].flags;
            return 1;
        }
        seen++;
    }
    return 0;
}

int hal_device_is_registered(const char *path)
{
    return hal_find_path(path) >= 0;
}

hal_device_t *hal_device_open(const char *path)
{
    return hal_device_open_flags(path, SYS_O_RDONLY);
}

hal_device_t *hal_device_open_flags(const char *path, int flags)
{
    struct hal_device *handle;
    int idx;
    int fd;

    if (!g_hal_ready || !path || !path[0])
        return NULL;
    handle = hal_handle_alloc();
    if (!handle)
        return NULL;

    idx = hal_find_path(path);
    if (idx >= 0) {
        hal_registered_device_t *dev = &g_hal_devices[idx];
        if (!dev->ops || !dev->ops->open) {
            hal_clear_handle(handle);
            return NULL;
        }
        fd = dev->ops->open(dev->ctx, flags);
        if (fd < 0) {
            hal_clear_handle(handle);
            return NULL;
        }
        handle->used = 1;
        handle->entry = idx;
        handle->backend_fd = fd;
        handle->flags = flags;
        handle->ops = dev->ops;
        handle->ctx = dev->ctx;
        dev->open_count++;
        return handle;
    }

    /* Прозрачный мост для существующих devfs-путей и драйверов. */
    fd = devfs_device_open(path, flags);
    if (fd < 0) {
        hal_clear_handle(handle);
        return NULL;
    }
    handle->used = 1;
    handle->entry = -1;
    handle->backend_fd = fd;
    handle->flags = flags;
    handle->ops = &g_hal_devfs_ops;
    handle->ctx = NULL;
    return handle;
}

int hal_device_read(hal_device_t *dev, void *buf, uint32_t count)
{
    struct hal_device *handle = hal_handle_lookup(dev);

    if (!handle || !handle->ops || !handle->ops->read)
        return -1;
    return handle->ops->read(handle->ctx, handle->backend_fd, buf, count);
}

int hal_device_write(hal_device_t *dev, const void *buf, uint32_t count)
{
    struct hal_device *handle = hal_handle_lookup(dev);

    if (!handle || !handle->ops || !handle->ops->write)
        return -1;
    return handle->ops->write(handle->ctx, handle->backend_fd, buf, count);
}

int hal_device_ioctl(hal_device_t *dev, int request, void *arg)
{
    struct hal_device *handle = hal_handle_lookup(dev);

    if (!handle || !handle->ops || !handle->ops->ioctl)
        return -1;
    return handle->ops->ioctl(handle->ctx, handle->backend_fd, request, arg);
}

void hal_device_close(hal_device_t *dev)
{
    struct hal_device *handle = hal_handle_lookup(dev);

    if (!handle)
        return;
    if (handle->ops && handle->ops->close)
        (void)handle->ops->close(handle->ctx, handle->backend_fd);
    if (handle->entry >= 0 && handle->entry < (int)HAL_MAX_DEVICES) {
        hal_registered_device_t *entry = &g_hal_devices[handle->entry];
        if (entry->open_count > 0)
            entry->open_count--;
    }
    hal_clear_handle(handle);
}
