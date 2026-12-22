/* Host-test stubs for the kernel-only external filesystem RPC client. */
#include <stdint.h>
#include "drivers/filesystem/fs_ext.h"

int fs_ext_available(int kind)
{
    (void)kind;
    return 0;
}

int fs_ext_mount(int kind, unsigned drive, uint32_t start, uint32_t count)
{
    (void)kind; (void)drive; (void)start; (void)count;
    return -1;
}

int fs_ext_stat(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, uint64_t *size, int *is_dir,
                uint32_t *attrib, uint32_t *mtime)
{
    (void)kind; (void)drive; (void)start; (void)count; (void)path;
    (void)size; (void)is_dir; (void)attrib; (void)mtime;
    return -1;
}

int fs_ext_list(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, fs_ext_list_cb cb, void *ctx)
{
    (void)kind; (void)drive; (void)start; (void)count; (void)path;
    (void)cb; (void)ctx;
    return 0;
}

int fs_ext_read(int kind, unsigned drive, uint32_t start, uint32_t count,
                const char *path, uint32_t offset, void *buf, uint32_t cap,
                uint32_t *got)
{
    (void)kind; (void)drive; (void)start; (void)count; (void)path;
    (void)offset; (void)buf; (void)cap;
    if (got) *got = 0;
    return -1;
}

int fs_ext_write(int kind, unsigned drive, uint32_t start, uint32_t count,
                 const char *path, uint32_t offset, const void *buf,
                 uint32_t len, int truncate)
{
    (void)kind; (void)drive; (void)start; (void)count; (void)path;
    (void)offset; (void)buf; (void)len; (void)truncate;
    return -1;
}

int fs_ext_mkdir(int kind, unsigned drive, uint32_t start, uint32_t count,
                 const char *path)
{
    (void)kind; (void)drive; (void)start; (void)count; (void)path;
    return -1;
}

int fs_ext_unlink(int kind, unsigned drive, uint32_t start, uint32_t count,
                  const char *path)
{
    (void)kind; (void)drive; (void)start; (void)count; (void)path;
    return -1;
}

int fs_ext_rename(int kind, unsigned drive, uint32_t start, uint32_t count,
                  const char *old_path, const char *new_path)
{
    (void)kind; (void)drive; (void)start; (void)count;
    (void)old_path; (void)new_path;
    return -1;
}

int fs_ext_label(int kind, unsigned drive, uint32_t start, uint32_t count,
                 char *buf, unsigned cap)
{
    (void)kind; (void)drive; (void)start; (void)count;
    (void)buf; (void)cap;
    return -1;
}
