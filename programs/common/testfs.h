#ifndef DELTA_TESTFS_H
#define DELTA_TESTFS_H

/* Helpers for test programs that must not assume the current directory is
 * writable (e.g. tests launched from the read-only CD /programs/debug). */

#include "libdelta.h"

static int testfs_join(char *dst, unsigned cap, const char *prefix,
                       const char *name)
{
    unsigned n = 0, i = 0;
    if (!dst || cap == 0 || !prefix || !name)
        return 0;
    while (prefix[n] && n + 1 < cap) {
        dst[n] = prefix[n];
        n++;
    }
    while (name[i] && n + 1 < cap) {
        dst[n++] = name[i++];
    }
    dst[n] = '\0';
    return name[i] == '\0';
}

static int testfs_try_volume(const char *name, char *prefix, unsigned cap)
{
    char spec[32];
    object_info_t info;
    unsigned n = 0;

    if (!name || !name[0])
        return 0;
    while (name[n] && n + 2 < sizeof(spec)) {
        spec[n] = name[n];
        n++;
    }
    if (name[n] || n == 0)
        return 0;
    spec[n++] = ':';
    spec[n] = '\0';
    if (!delta_stat_into(spec, &info) || info.type != OBJ_TYPE_VOLUME)
        return 0;
    if ((info.flags & VFS_OBJ_FLAG_READONLY) != 0)
        return 0;
    if ((info.permissions & VFS_PERM_WRITE) == 0)
        return 0;
    n = 0;
    while (name[n] && n + 3 < cap) {
        prefix[n] = name[n];
        n++;
    }
    if (name[n] || n + 3 > cap)
        return 0;
    prefix[n++] = ':';
    prefix[n++] = '/';
    prefix[n] = '\0';
    return 1;
}

/* Find a writable FS volume; prefix gets "sda1:/" or "sr0:/". */
static int testfs_find_writable(char *prefix, unsigned cap)
{
    char name[24];
    int d, part;

    if (!prefix || cap < 4)
        return 0;
    prefix[0] = '\0';
    for (d = 0; d < BLOCK_DRIVE_COUNT; d++) {
        if (!block_present(d) || block_kind(d) == BLOCK_KIND_ATAPI)
            continue;
        block_name(d, name, sizeof(name));
        if (testfs_try_volume(name, prefix, cap))
            return 1;
        for (part = 1; part <= 4; part++) {
            block_part_name(d, part, name, sizeof(name));
            if (testfs_try_volume(name, prefix, cap))
                return 1;
        }
    }
    return 0;
}

#endif /* DELTA_TESTFS_H */
