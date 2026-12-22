#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/fs_rpc.h"
#include "fs_driver.h"
#include "drivers/filesystem/ntfs/ntfs_delta.h"

static delta_ntfs_t g_vol;
static int g_mounted;
static unsigned g_drive;
static uint32_t g_start;

static int ntfs_ensure(uint32_t drive, uint32_t start)
{
    if (g_mounted && drive == g_drive && start == g_start)
        return 0;
    if (g_mounted) {
        delta_ntfs_unmount(&g_vol);
        g_mounted = 0;
    }
    if (!delta_ntfs_mount(&g_vol, drive, start))
        return -1;
    g_drive = drive;
    g_start = start;
    g_mounted = 1;
    delta_serial_print("NTFS-FS ready\n");
    return 0;
}

struct ntfs_list_ctx {
    uint8_t *out;
    uint32_t cap;
    uint32_t pos;
};

static int ntfs_list_cb(const char *name, int is_dir, void *vctx)
{
    struct ntfs_list_ctx *c = (struct ntfs_list_ctx *)vctx;
    uint32_t nlen = 0;
    fs_rpc_entry_t e;
    if (!name || !name[0] || (name[0] == '.' && !name[1]) ||
        (name[0] == '.' && name[1] == '.' && !name[2]))
        return 0;
    if (name[0] == '$') return 0;
    while (name[nlen] && nlen < 63) nlen++;
    if (c->pos + sizeof(e) + nlen > c->cap) return 1;
    e.name_len = (uint16_t)nlen;
    e.is_dir = is_dir ? 1 : 0;
    e.reserved = 0;
    e.size = 0;
    {
        uint8_t *p = (uint8_t *)&e;
        for (unsigned i = 0; i < sizeof(e); i++) c->out[c->pos + i] = p[i];
    }
    c->pos += sizeof(e);
    for (uint32_t i = 0; i < nlen; i++) c->out[c->pos + i] = (uint8_t)name[i];
    c->pos += nlen;
    return 0;
}

static int ntfs_op(uint32_t op, uint32_t drive, uint32_t start,
                   uint32_t count, const char *path, const char *path2,
                   uint32_t offset, const uint8_t *data, uint32_t data_len,
                   uint8_t *out, uint32_t out_cap, uint32_t *out_len)
{
    (void)count; (void)path2; (void)data; (void)data_len;
    *out_len = 0;
    if (ntfs_ensure(drive, start) != 0)
        return -1;
    switch (op) {
    case FS_RPC_OP_MOUNT:
        return 0;
    case FS_RPC_OP_STAT: {
        int is_dir = 0;
        uint64_t size = 0;
        fs_rpc_stat_t st;
        if (!delta_ntfs_stat(&g_vol, path ? path : "/", &is_dir, &size))
            return -1;
        st.size = size;
        st.attrib = is_dir ? 0x10u : 0u;
        st.mtime = 0;
        st.is_dir = is_dir ? 1u : 0u;
        st.reserved = 0;
        if (out_cap < sizeof(st)) return -1;
        {
            uint8_t *s = (uint8_t *)&st;
            for (unsigned i = 0; i < sizeof(st); i++) out[i] = s[i];
        }
        *out_len = sizeof(st);
        return 0;
    }
    case FS_RPC_OP_LIST: {
        struct ntfs_list_ctx c;
        c.out = out; c.cap = out_cap; c.pos = 0;
        if (!delta_ntfs_list(&g_vol, path ? path : "/", ntfs_list_cb, &c))
            return -1;
        *out_len = c.pos;
        return 0;
    }
    case FS_RPC_OP_READ: {
        int is_dir = 0;
        uint64_t size = 0;
        delta_ntfs_file_t *file = 0;
        uint8_t skip[512];
        uint32_t left = offset, got = 0;
        if (!delta_ntfs_stat(&g_vol, path, &is_dir, &size) || is_dir)
            return -1;
        if (!delta_ntfs_open_file(&g_vol, path, &file))
            return -1;
        while (left > 0) {
            unsigned want = left > sizeof(skip) ? sizeof(skip) : left;
            int n = delta_ntfs_read_file(file, skip, want);
            if (n <= 0) { delta_ntfs_close_file(file); return -1; }
            left -= (unsigned)n;
        }
        while (got < out_cap) {
            int n = delta_ntfs_read_file(file, out + got,
                                         out_cap - got > 1024u ? 1024u
                                                               : out_cap - got);
            if (n < 0) { delta_ntfs_close_file(file); return -1; }
            if (n == 0) break;
            got += (uint32_t)n;
        }
        delta_ntfs_close_file(file);
        *out_len = got;
        return 0;
    }
    case FS_RPC_OP_LABEL: {
        uint32_t got = 0;
        if (!delta_ntfs_label(&g_vol, (char *)out, out_cap))
            return 0;
        while (got < out_cap && out[got]) got++;
        *out_len = got;
        return 0;
    }
    default:
        return -1;
    }
}

static const struct fs_drv_ops g_ops = { ntfs_op };

int delta_driver_service(void)
{
    fs_drv_service(&g_ops);
    return 0;
}

static int ntfs_init(unsigned arg)
{
    (void)arg;
    g_mounted = 0;
    delta_serial_print("NTFS-FS loaded\n");
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return DELTA_DRIVER_SERVICE_WAIT;
}

DELTA_DRIVER_REGISTER("ntfs", "1.0.0", "generic", ntfs_init, 0);
