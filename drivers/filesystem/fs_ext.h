#ifndef DELTA_FS_EXT_H
#define DELTA_FS_EXT_H

#include <stdint.h>
#include "fs.h"

/* External filesystem driver bridge (fs_rpc.h). */
typedef void (*fs_ext_list_cb)(const char *name, uint32_t size, int is_dir,
                               void *ctx);

int fs_ext_available(int kind);
int fs_ext_mount(int kind, unsigned drive, uint32_t start, uint32_t count);
int fs_ext_stat(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, uint64_t *size, int *is_dir,
                uint32_t *attrib, uint32_t *mtime);
int fs_ext_list(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, fs_ext_list_cb cb, void *ctx);
int fs_ext_read(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, uint32_t offset, void *buf, uint32_t cap,
                uint32_t *got);
int fs_ext_write(int kind, unsigned drive, uint32_t start, uint32_t count,
                 const char *path, uint32_t offset, const void *buf,
                 uint32_t len, int truncate);
int fs_ext_mkdir(int kind, unsigned drive, uint32_t start, uint32_t count,
                 const char *path);
int fs_ext_unlink(int kind, unsigned drive, uint32_t start, uint32_t count,
                  const char *path);
int fs_ext_rename(int kind, unsigned drive, uint32_t start, uint32_t count,
                  const char *old_path, const char *new_path);
int fs_ext_label(int kind, unsigned drive, uint32_t start, uint32_t count,
                 char *buf, unsigned cap);

#endif /* DELTA_FS_EXT_H */
