#ifndef DELTA_DELTAFS_VFS_H
#define DELTA_DELTAFS_VFS_H

#include "vfs.h"
#include "deltafs.h"

typedef struct deltafs_vfs_ctx {
    deltafs_t *fs;
    const char *prefix;
} deltafs_vfs_ctx_t;

const vfs_ops_t *deltafs_vfs_ops(void);

#endif
