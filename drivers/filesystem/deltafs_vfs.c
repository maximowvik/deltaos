/* drivers/filesystem/deltafs_vfs.c — VFS-адаптер для DeltaFS. */

#include "deltafs_vfs.h"

static void dv_copy(char *dst, uint32_t cap, const char *src)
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

static uint32_t dv_strlen(const char *s)
{
    uint32_t n = 0;
    while (s && s[n])
        n++;
    return n;
}

static int dv_prefix_chars(const char *a, const char *b, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static int dv_rel_path(const deltafs_vfs_ctx_t *ctx, const char *path,
                       char *out, uint32_t cap)
{
    const char *prefix;
    const char *rel;
    uint32_t plen, rlen;

    if (!ctx || !ctx->fs || !ctx->prefix || !path || !out || cap == 0)
        return 0;
    prefix = ctx->prefix;
    plen = dv_strlen(prefix);
    if (plen == 1 && prefix[0] == '/') {
        rel = path;
    } else {
        if (!dv_prefix_chars(path, prefix, plen))
            return 0;
        if (path[plen] == '\0')
            rel = "/";
        else if (path[plen] == '/')
            rel = path + plen;
        else
            return 0;
    }
    rlen = dv_strlen(rel);
    if (rlen + 1 > cap)
        return 0;
    dv_copy(out, cap, rel);
    return 1;
}

static void dv_fill_info(const deltafs_inode_t *in, const char *name,
                         object_info_t *out)
{
    vfs_object_info_init(out);
    out->type = in->type == DFS_INODE_DIR ? OBJ_TYPE_DIRECTORY
                                          : OBJ_TYPE_FILE;
    if (in->type == DFS_INODE_DIR)
        out->flags |= VFS_OBJ_FLAG_DIRECTORY;
    if (!(in->mode & DFS_MODE_WRITE))
        out->flags |= VFS_OBJ_FLAG_READONLY;
    out->size = in->type == DFS_INODE_FILE ? in->size : 0;
    if (in->mode & DFS_MODE_READ)
        out->permissions |= VFS_PERM_READ;
    if (in->mode & DFS_MODE_WRITE)
        out->permissions |= VFS_PERM_WRITE;
    if (in->mode & DFS_MODE_EXEC)
        out->permissions |= VFS_PERM_EXEC;
    out->owner_uid = in->uid;
    out->owner_gid = in->gid;
    out->created = in->ctime;
    out->modified = in->mtime;
    out->accessed = in->atime;
    out->reserved = 0;
    dv_copy(out->name, sizeof(out->name), name);
}

static void dv_basename(const char *path, char *out, uint32_t cap)
{
    uint32_t len, start;
    if (!out || cap == 0)
        return;
    out[0] = '\0';
    if (!path || !*path)
        return;
    len = dv_strlen(path);
    while (len > 1 && path[len - 1] == '/')
        len--;
    if (len == 1 && path[0] == '/') {
        dv_copy(out, cap, "/");
        return;
    }
    start = len;
    while (start > 0 && path[start - 1] != '/')
        start--;
    {
        uint32_t n = len - start;
        if (n + 1 > cap)
            n = cap - 1;
        {
            uint32_t i;
            for (i = 0; i < n; i++)
                out[i] = path[start + i];
            out[n] = '\0';
        }
    }
}

static int deltafs_vfs_stat(void *ctx, const char *path, object_info_t *out)
{
    deltafs_vfs_ctx_t *vc = (deltafs_vfs_ctx_t *)ctx;
    deltafs_inode_t in;
    char rel[160];
    char name[VFS_NAME_MAX];
    uint32_t ino = 0;
    int rc;

    if (!vc || !out || !path)
        return 0;
    vfs_object_info_init(out);
    if (!dv_rel_path(vc, path, rel, sizeof(rel)))
        return 0;
    rc = deltafs_lookup_path(vc->fs, rel, &ino);
    if (rc != DFS_OK)
        return 0;
    rc = deltafs_get_inode(vc->fs, ino, &in);
    if (rc != DFS_OK)
        return 0;
    dv_basename(rel, name, sizeof(name));
    dv_fill_info(&in, name, out);
    return 1;
}

typedef struct dv_list_ctx {
    deltafs_t *fs;
    vfs_list_cb cb;
    void *cb_ctx;
} dv_list_ctx_t;

static void dv_list_entry(const char *name, uint32_t ino, uint16_t type,
                          void *ctx)
{
    dv_list_ctx_t *lc = (dv_list_ctx_t *)ctx;
    deltafs_inode_t in;
    object_info_t info;

    (void)type;
    if (!lc || !lc->cb || !name)
        return;
    if (deltafs_get_inode(lc->fs, ino, &in) != DFS_OK)
        return;
    dv_fill_info(&in, name, &info);
    lc->cb(&info, lc->cb_ctx);
}

static int deltafs_vfs_list(void *ctx, const char *path, vfs_list_cb cb,
                            void *cb_ctx)
{
    deltafs_vfs_ctx_t *vc = (deltafs_vfs_ctx_t *)ctx;
    deltafs_inode_t in;
    char rel[160];
    uint32_t ino = 0;
    int rc;
    dv_list_ctx_t lc;

    if (!vc || !cb || !path)
        return 0;
    if (!dv_rel_path(vc, path, rel, sizeof(rel)))
        return 0;
    rc = deltafs_lookup_path(vc->fs, rel, &ino);
    if (rc != DFS_OK)
        return 0;
    rc = deltafs_get_inode(vc->fs, ino, &in);
    if (rc != DFS_OK || in.type != DFS_INODE_DIR)
        return 0;
    lc.fs = vc->fs;
    lc.cb = cb;
    lc.cb_ctx = cb_ctx;
    return deltafs_readdir(vc->fs, ino, dv_list_entry, &lc) == DFS_OK ? 1 : 0;
}

static const vfs_ops_t deltafs_vfs_backend = {
    "deltafs",
    deltafs_vfs_stat,
    deltafs_vfs_list
};

const vfs_ops_t *deltafs_vfs_ops(void)
{
    return &deltafs_vfs_backend;
}
