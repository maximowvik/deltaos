/* drivers/filesystem/vfs.c — VFS, типизированные объекты и object_info_t. */

#include "vfs.h"
#include "fs.h"
#include "block.h"
#include "spinlock.h"

/* SMP-001: VFS mount table и metadata cache защищены рекурсивным lock'ом. */
static spinlock_t g_vfs_lock = SPINLOCK_INIT;
static inline void vfs_guard_release(uint32_t *flags)
{
    spin_unlock_irqrestore(&g_vfs_lock, *flags);
}
#define VFS_GUARD() \
    uint32_t __vfs_flags __attribute__((cleanup(vfs_guard_release))) = \
        spin_lock_irqsave(&g_vfs_lock); \
    (void)__vfs_flags

typedef struct vfs_mount {
    int used;
    char prefix[VFS_PREFIX_MAX];
    const vfs_ops_t *ops;
    void *ctx;
} vfs_mount_t;

typedef struct vfs_meta_cache_entry {
    int used;
    char path[VFS_CACHE_PATH_MAX];
    object_info_t info;
} vfs_meta_cache_entry_t;

static vfs_mount_t vfs_mounts[VFS_MAX_MOUNTS];
static vfs_meta_cache_entry_t vfs_cache[VFS_CACHE_MAX];
static uint32_t vfs_cache_next;

static void vfs_zero(void *dst, uint32_t n);
static void vfs_copy(char *dst, uint32_t cap, const char *src);
static uint32_t vfs_strlen(const char *s);
static int vfs_str_eq(const char *a, const char *b);

static int vfs_cache_is_cached_path(const char *path)
{
    /* Виртуальные метаданные /dev* меняются только через devfs; их
     * повторный stat не должен каждый раз обходить devfs-таблицы. */
    if (!path)
        return 0;
    if (path[0] != '/' || path[1] != 'd' || path[2] != 'e' || path[3] != 'v')
        return 0;
    return path[4] == '\0' || path[4] == '/';
}

void vfs_cache_invalidate(const char *prefix)
{
    VFS_GUARD();
    uint32_t i;
    uint32_t plen = prefix ? vfs_strlen(prefix) : 0;

    for (i = 0; i < VFS_CACHE_MAX; i++) {
        if (!vfs_cache[i].used)
            continue;
        if (!prefix || !*prefix) {
            vfs_cache[i].used = 0;
            continue;
        }
        if (vfs_str_eq(vfs_cache[i].path, prefix) ||
            (vfs_strlen(vfs_cache[i].path) > plen &&
             vfs_cache[i].path[plen] == '/')) {
            uint32_t k;
            int match = 1;
            for (k = 0; k < plen; k++) {
                if (vfs_cache[i].path[k] != prefix[k]) {
                    match = 0;
                    break;
                }
            }
            if (match)
                vfs_cache[i].used = 0;
        }
    }
}

static int vfs_cache_get(const char *path, object_info_t *out)
{
    uint32_t i;

    if (!vfs_cache_is_cached_path(path) || !out)
        return 0;
    for (i = 0; i < VFS_CACHE_MAX; i++) {
        if (vfs_cache[i].used && vfs_str_eq(vfs_cache[i].path, path)) {
            *out = vfs_cache[i].info;
            return 1;
        }
    }
    return 0;
}

static void vfs_cache_put(const char *path, const object_info_t *info)
{
    uint32_t i, slot = VFS_CACHE_MAX;

    if (!vfs_cache_is_cached_path(path) || !info)
        return;
    for (i = 0; i < VFS_CACHE_MAX; i++) {
        if (vfs_cache[i].used && vfs_str_eq(vfs_cache[i].path, path)) {
            slot = i;
            break;
        }
        if (!vfs_cache[i].used && slot == VFS_CACHE_MAX)
            slot = i;
    }
    if (slot == VFS_CACHE_MAX) {
        slot = vfs_cache_next % VFS_CACHE_MAX;
        vfs_cache_next++;
    }
    vfs_cache[slot].used = 1;
    vfs_copy(vfs_cache[slot].path, sizeof(vfs_cache[slot].path), path);
    vfs_cache[slot].info = *info;
}

static void vfs_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void vfs_copy(char *dst, uint32_t cap, const char *src)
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

static uint32_t vfs_strlen(const char *s)
{
    uint32_t n = 0;
    while (s && s[n])
        n++;
    return n;
}

static int vfs_str_eq(const char *a, const char *b)
{
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && a[i] == b[i])
        i++;
    return a[i] == b[i];
}

void vfs_object_info_init(object_info_t *info)
{
    if (!info)
        return;
    vfs_zero(info, sizeof(*info));
    info->type = OBJ_TYPE_UNKNOWN;
    info->reserved = 0;
}

const char *vfs_type_name(object_type_t type)
{
    switch (type) {
    case OBJ_TYPE_FILE:      return "file";
    case OBJ_TYPE_DIRECTORY: return "directory";
    case OBJ_TYPE_VOLUME:    return "volume";
    case OBJ_TYPE_DEVICE:    return "device";
    case OBJ_TYPE_BLOCKDEV:  return "blockdev";
    case OBJ_TYPE_SOCKET:    return "socket";
    case OBJ_TYPE_PIPE:      return "pipe";
    default:                 return "unknown";
    }
}

static void vfs_basename(const char *path, char *out)
{
    uint32_t len, start;

    if (!out)
        return;
    out[0] = '\0';
    if (!path || !*path)
        return;
    len = vfs_strlen(path);
    while (len > 1 && path[len - 1] == '/')
        len--;
    if (len == 1 && path[0] == '/') {
        out[0] = '/';
        out[1] = '\0';
        return;
    }
    start = len;
    while (start > 0 && path[start - 1] != '/')
        start--;
    vfs_copy(out, VFS_NAME_MAX, path + start);
    /* Обрезаем возможный хвост после VFS_NAME_MAX и лишние слэши. */
    if (len - start >= VFS_NAME_MAX) {
        /* vfs_copy уже завершил строку; для длинного имени оставляем
         * префикс из VFS_NAME_MAX-1 символов. */
    }
}

static int vfs_parse_volume(const char *path, unsigned *drive, unsigned *slot)
{
    char spec[32];
    unsigned n = 0;
    if (!path || !path[0]) return 0;
    while (path[n] && path[n] != ':') {
        if (n + 1 >= sizeof(spec)) return 0;
        spec[n] = path[n];
        ++n;
    }
    if (path[n] != ':' || path[n + 1] != '\0' || !n) return 0;
    spec[n] = '\0';
    return block_resolve_name(spec, drive, slot);
}

static int vfs_fill_volume(object_info_t *out, const char *path,
                           unsigned drive, unsigned slot)
{
    fs_volume_stat_t vs;
    uint64_t bytes;

    if (!fs_volume_stat(drive, slot, &vs))
        return 0;
    vfs_object_info_init(out);
    out->type = OBJ_TYPE_VOLUME;
    out->flags = VFS_OBJ_FLAG_VOLUME;
    if (vs.readonly)
        out->flags |= VFS_OBJ_FLAG_READONLY;
    bytes = (uint64_t)vs.sectors * 512u;
    out->size = bytes > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)bytes;
    out->permissions = VFS_PERM_READ |
                       (vs.readonly ? 0u : VFS_PERM_WRITE);
    vfs_copy(out->name, sizeof(out->name), path);
    out->reserved = 0;
    return 1;
}

/* --- Backend поверх существующего fs.c --------------------------------- */

static uint32_t vfs_map_fs_flags(uint32_t attrib)
{
    uint32_t flags = 0;

    if (attrib & FS_ATTR_READONLY)  flags |= VFS_OBJ_FLAG_READONLY;
    if (attrib & FS_ATTR_HIDDEN)    flags |= VFS_OBJ_FLAG_HIDDEN;
    if (attrib & FS_ATTR_SYSTEM)    flags |= VFS_OBJ_FLAG_SYSTEM;
    if (attrib & FS_ATTR_ARCHIVE)   flags |= VFS_OBJ_FLAG_ARCHIVE;
    if (attrib & FS_ATTR_DIRECTORY) flags |= VFS_OBJ_FLAG_DIRECTORY;
    if (attrib & FS_ATTR_VOLUME)    flags |= VFS_OBJ_FLAG_VOLUME;
    return flags;
}

static int vfs_fs_stat(void *ctx, const char *path, object_info_t *out)
{
    fs_stat_info_t fi;

    (void)ctx;
    if (!path || !out || !fs_stat_detailed(path, &fi))
        return 0;
    vfs_object_info_init(out);
    out->type = fi.is_dir ? OBJ_TYPE_DIRECTORY : OBJ_TYPE_FILE;
    out->flags = vfs_map_fs_flags(fi.attrib);
    if (fi.is_dir)
        out->flags |= VFS_OBJ_FLAG_DIRECTORY;
    if (fi.readonly)
        out->flags |= VFS_OBJ_FLAG_READONLY;
    out->size = fi.size;
    out->permissions = fi.is_dir ? (VFS_PERM_READ | VFS_PERM_EXEC)
                                 : VFS_PERM_READ;
    if (!fi.readonly)
        out->permissions |= VFS_PERM_WRITE;
    out->created = fi.ctime;
    out->modified = fi.mtime;
    out->accessed = 0;
    out->owner_uid = 0;
    out->owner_gid = 0;
    out->reserved = 0;
    vfs_basename(path, out->name);
    return 1;
}

typedef struct vfs_fs_list_ctx {
    vfs_list_cb cb;
    void *ctx;
    int readonly;
} vfs_fs_list_ctx_t;

static void vfs_fs_list_entry(const char *name, uint32_t size, int is_dir,
                              void *ctx)
{
    vfs_fs_list_ctx_t *lc = (vfs_fs_list_ctx_t *)ctx;
    object_info_t info;

    if (!lc || !lc->cb)
        return;
    vfs_object_info_init(&info);
    info.type = is_dir ? OBJ_TYPE_DIRECTORY : OBJ_TYPE_FILE;
    if (is_dir)
        info.flags |= VFS_OBJ_FLAG_DIRECTORY;
    if (lc->readonly)
        info.flags |= VFS_OBJ_FLAG_READONLY;
    info.size = size;
    info.permissions = is_dir ? (VFS_PERM_READ | VFS_PERM_EXEC)
                              : VFS_PERM_READ;
    if (!lc->readonly)
        info.permissions |= VFS_PERM_WRITE;
    vfs_copy(info.name, sizeof(info.name), name);
    info.reserved = 0;
    lc->cb(&info, lc->ctx);
}

static int vfs_fs_list(void *ctx, const char *path, vfs_list_cb cb,
                       void *cb_ctx)
{
    vfs_fs_list_ctx_t lc;
    fs_stat_info_t fi;

    (void)ctx;
    if (!path || !cb)
        return 0;
    vfs_zero(&fi, sizeof(fi));
    (void)fs_stat_detailed(path, &fi);
    lc.cb = cb;
    lc.ctx = cb_ctx;
    lc.readonly = fi.readonly ? 1 : 0;
    return fs_list_dir(path, vfs_fs_list_entry, &lc) ? 1 : 0;
}

static const vfs_ops_t vfs_fs_ops = {
    "deltafs",
    vfs_fs_stat,
    vfs_fs_list
};

/* --- Монтирования и маршрутизация -------------------------------------- */

void vfs_init(void)
{
    VFS_GUARD();
    uint32_t i;

    for (i = 0; i < VFS_MAX_MOUNTS; i++)
        vfs_mounts[i].used = 0;
    (void)vfs_mount("/", &vfs_fs_ops, 0);
}

unsigned vfs_mount_count(void)
{
    VFS_GUARD();
    uint32_t i, n = 0;

    for (i = 0; i < VFS_MAX_MOUNTS; i++)
        if (vfs_mounts[i].used)
            n++;
    return n;
}

static vfs_mount_t *vfs_find_exact(const char *prefix)
{
    uint32_t i;

    for (i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (vfs_mounts[i].used &&
            vfs_str_eq(vfs_mounts[i].prefix, prefix))
            return &vfs_mounts[i];
    }
    return 0;
}

int vfs_mount(const char *prefix, const vfs_ops_t *ops, void *ctx)
{
    VFS_GUARD();
    uint32_t i, len;

    if (!prefix || prefix[0] != '/' || !ops || !ops->stat)
        return -1;
    len = vfs_strlen(prefix);
    if (len == 0 || len >= VFS_PREFIX_MAX)
        return -1;
    if (len > 1 && prefix[len - 1] == '/')
        return -1;
    if (vfs_find_exact(prefix))
        return -1;
    for (i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (!vfs_mounts[i].used) {
            vfs_zero(&vfs_mounts[i], sizeof(vfs_mounts[i]));
            vfs_mounts[i].used = 1;
            vfs_copy(vfs_mounts[i].prefix, sizeof(vfs_mounts[i].prefix),
                     prefix);
            vfs_mounts[i].ops = ops;
            vfs_mounts[i].ctx = ctx;
            vfs_cache_invalidate(prefix);
            return 0;
        }
    }
    return -1;
}

int vfs_unmount(const char *prefix)
{
    VFS_GUARD();
    vfs_mount_t *m;

    if (!prefix)
        return -1;
    m = vfs_find_exact(prefix);
    if (!m)
        return -1;
    vfs_zero(m, sizeof(*m));
    vfs_cache_invalidate(prefix);
    return 0;
}

static int vfs_prefix_match(const char *prefix, const char *path)
{
    uint32_t plen = vfs_strlen(prefix);
    uint32_t i;

    /* Корневая точка монтирования обслуживает и относительные пути
     * (их разрешает fs.c относительно текущего каталога). */
    if (plen == 1 && prefix[0] == '/')
        return 1;
    for (i = 0; i < plen; i++) {
        if (!path[i] || path[i] != prefix[i])
            return 0;
    }
    return path[plen] == '\0' || path[plen] == '/';
}

static vfs_mount_t *vfs_find_mount(const char *path)
{
    vfs_mount_t *best = 0;
    uint32_t best_len = 0, i;

    if (!path)
        return 0;
    for (i = 0; i < VFS_MAX_MOUNTS; i++) {
        uint32_t len;
        if (!vfs_mounts[i].used)
            continue;
        if (!vfs_prefix_match(vfs_mounts[i].prefix, path))
            continue;
        len = vfs_strlen(vfs_mounts[i].prefix);
        if (!best || len > best_len) {
            best = &vfs_mounts[i];
            best_len = len;
        }
    }
    return best;
}

int vfs_stat(const char *path, object_info_t *out)
{
    VFS_GUARD();
    vfs_mount_t *m;
    unsigned drive = 0, slot = 0;

    if (out)
        vfs_object_info_init(out);
    if (!path || !*path || !out)
        return 0;
    if (vfs_parse_volume(path, &drive, &slot)) {
        if (vfs_fill_volume(out, path, drive, slot))
            return 1;
        vfs_object_info_init(out);
        return 0;
    }
    m = vfs_find_mount(path);
    if (!m || !m->ops || !m->ops->stat)
        return 0;
    if (vfs_cache_get(path, out))
        return 1;
    if (m->ops->stat(m->ctx, path, out)) {
        out->reserved = 0;
        out->name[VFS_NAME_MAX - 1] = '\0';
        if (!out->name[0])
            vfs_basename(path, out->name);
        vfs_cache_put(path, out);
        return 1;
    }
    vfs_object_info_init(out);
    return 0;
}

object_type_t vfs_get_type(const char *path)
{
    VFS_GUARD();
    object_info_t info;

    if (!vfs_stat(path, &info))
        return OBJ_TYPE_UNKNOWN;
    if (info.type > OBJ_TYPE_PIPE)
        return OBJ_TYPE_UNKNOWN;
    return (object_type_t)info.type;
}

int vfs_is_file(const char *path)
{
    return vfs_get_type(path) == OBJ_TYPE_FILE;
}

int vfs_is_directory(const char *path)
{
    return vfs_get_type(path) == OBJ_TYPE_DIRECTORY;
}

int vfs_is_device(const char *path)
{
    return vfs_get_type(path) == OBJ_TYPE_DEVICE;
}

int vfs_is_blockdev(const char *path)
{
    return vfs_get_type(path) == OBJ_TYPE_BLOCKDEV;
}

int vfs_list_dir(const char *path, vfs_list_cb cb, void *ctx)
{
    VFS_GUARD();
    vfs_mount_t *m;
    unsigned drive = 0, slot = 0;

    if (!path || !cb)
        return 0;
    if (vfs_parse_volume(path, &drive, &slot))
        return 0;
    m = vfs_find_mount(path);
    if (!m || !m->ops || !m->ops->list)
        return 0;
    return m->ops->list(m->ctx, path, cb, ctx) ? 1 : 0;
}
