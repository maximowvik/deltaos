/* kernel/driver.c — реестр встроенных драйверов (TODO 1.8.2). */

#include "driver.h"
#include "drivers/filesystem/devfs.h"
#include "spinlock.h"

/* SMP-001: реестр встроенных драйверов. */
static spinlock_t g_driver_lock = SPINLOCK_INIT;
static inline void driver_guard_release(uint32_t *flags)
{
    spin_unlock_irqrestore(&g_driver_lock, *flags);
}
#define DRIVER_GUARD() \
    uint32_t __drv_flags __attribute__((cleanup(driver_guard_release))) = \
        spin_lock_irqsave(&g_driver_lock); \
    (void)__drv_flags

typedef struct delta_driver {
    const char *name;
    int (*init)(void);
    int (*fini)(void);
    int active;
} delta_driver_t;

static int driver_ramdisk_init(void)
{
    return devfs_create_blockdev("/disks/ram0", 8, 0600, 1);
}

static int driver_ramdisk_fini(void)
{
    return devfs_remove_driver_nodes(1);
}

static int driver_nullchar_init(void)
{
    return devfs_create_device("/dev/drvnull", DELTA_DEV_NULL, 0600, 2);
}

static int driver_nullchar_fini(void)
{
    return devfs_remove_driver_nodes(2);
}

static delta_driver_t g_drivers[DELTA_DRIVER_MAX] = {
    { "ramdisk",  driver_ramdisk_init,  driver_ramdisk_fini,  0 },
    { "nullchar", driver_nullchar_init, driver_nullchar_fini, 0 },
};

static void driver_copy_name(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0, start = 0, end;
    if (!dst || !cap)
        return;
    dst[0] = '\0';
    if (!src)
        return;
    while (src[start])
        start++;
    while (start > 0 && src[start - 1] != '/')
        start--;
    for (end = start; src[end] && src[end] != '.'; end++)
        ;
    if (end == start) {
        for (end = start; src[end]; end++)
            ;
    }
    while (start < end && i + 1 < cap) {
        dst[i++] = src[start++];
    }
    dst[i] = '\0';
}

static delta_driver_t *driver_find(const char *path_or_name)
{
    char name[DELTA_DRIVER_NAME_MAX];
    unsigned i;

    driver_copy_name(name, sizeof(name), path_or_name);
    for (i = 0; i < DELTA_DRIVER_MAX; i++) {
        if (g_drivers[i].name &&
            g_drivers[i].name[0] == name[0]) {
            const char *a = g_drivers[i].name;
            const char *b = name;
            while (*a && *a == *b) {
                a++;
                b++;
            }
            if (*a == '\0' && *b == '\0')
                return &g_drivers[i];
        }
    }
    return 0;
}

void driver_init(void)
{
    DRIVER_GUARD();
    unsigned i;
    for (i = 0; i < DELTA_DRIVER_MAX; i++)
        g_drivers[i].active = 0;
}

int driver_load(const char *path_or_name)
{
    DRIVER_GUARD();
    delta_driver_t *drv;
    unsigned i;

    if (!path_or_name || !path_or_name[0])
        return -1;
    drv = driver_find(path_or_name);
    if (!drv || drv->active)
        return -1;
    if (!drv->init || drv->init() != 0)
        return -1;
    for (i = 0; i < DELTA_DRIVER_MAX; i++) {
        if (&g_drivers[i] == drv) {
            drv->active = 1;
            return (int)i + 1;
        }
    }
    return -1;
}

int driver_unload(int id)
{
    DRIVER_GUARD();
    delta_driver_t *drv;
    if (id < 1 || id > DELTA_DRIVER_MAX)
        return -1;
    drv = &g_drivers[id - 1];
    if (!drv->active)
        return -1;
    if (devfs_driver_busy(id))
        return -1;
    if (drv->fini && drv->fini() != 0)
        return -1;
    drv->active = 0;
    return 0;
}

int driver_active(int id)
{
    DRIVER_GUARD();
    if (id < 1 || id > DELTA_DRIVER_MAX)
        return 0;
    return g_drivers[id - 1].active;
}

int driver_count(void)
{
    DRIVER_GUARD();
    unsigned i, n = 0;
    for (i = 0; i < DELTA_DRIVER_MAX; i++)
        if (g_drivers[i].name && g_drivers[i].active)
            n++;
    return (int)n;
}

int driver_shutdown_all(void)
{
    DRIVER_GUARD();
    int i, n = 0;
    for (i = 1; i <= DELTA_DRIVER_MAX; i++) {
        if (!driver_active(i))
            continue;
        (void)driver_unload(i);
        n++;
    }
    return n;
}
