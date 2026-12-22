#include "driver_entry.h"
#include "libdelta.h"
#include "kernel/fs_rpc.h"
#include "fs_driver.h"

static unsigned g_drive;
static uint32_t g_start, g_count;
static int g_mounted;
static int g_ready_printed;
static uint32_t g_bs, g_bpc, g_first_data, g_blocks_count;
static uint32_t g_bpg, g_ipg, g_inode_size, g_desc_size;
static uint32_t g_compat, g_incompat;
static uint8_t g_sb[1024];
static uint8_t g_io[4096];
static uint8_t g_dir[4096];
static uint8_t g_inode[512];

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int read_block(uint32_t blk, uint8_t *out)
{
    uint32_t sec = blk * g_bpc;
    if (g_bpc > 8 || (uint64_t)sec + g_bpc > g_count)
        return 0;
    for (uint32_t i = 0; i < g_bpc; i++)
        if (!delta_drv_block_read(g_drive, g_start + sec + i,
                                  out + i * 512u))
            return 0;
    return 1;
}

static int ext_mount_vol(uint32_t drive, uint32_t start, uint32_t count)
{
    if (g_mounted && drive == g_drive && start == g_start &&
        count == g_count)
        return 0;
    g_mounted = 0;
    g_drive = drive; g_start = start; g_count = count;
    if (!delta_drv_block_read(drive, start + 2, g_sb) ||
        !delta_drv_block_read(drive, start + 3, g_sb + 512))
        return -1;
    if (le16(g_sb + 0x38) != 0xEF53)
        return -1;
    g_bs = 1024u << le32(g_sb + 24);
    if (g_bs < 1024u || g_bs > 4096u)
        return -1;
    g_bpc = g_bs / 512u;
    g_blocks_count = le32(g_sb + 4);
    g_first_data = le32(g_sb + 20);
    g_bpg = le32(g_sb + 32);
    g_ipg = le32(g_sb + 40);
    g_inode_size = le16(g_sb + 88);
    if (g_inode_size < 128u || g_inode_size > 512u) g_inode_size = 128u;
    g_compat = le32(g_sb + 92);
    g_incompat = le32(g_sb + 96);
    g_desc_size = (g_incompat & 0x80u) ? le16(g_sb + 254) : 32u;
    if (g_desc_size < 32u || g_desc_size > 1024u) g_desc_size = 32u;
    if (!g_bpg || !g_ipg) return -1;
    g_mounted = 1;
    if (!g_ready_printed) {
        delta_serial_print("EXT-FS ready\n");
        g_ready_printed = 1;
    }
    return 0;
}

static int group_desc(uint32_t group, uint32_t *inode_table)
{
    uint32_t gdt_block = g_first_data + 1u;
    uint32_t off = group * g_desc_size;
    uint32_t blk = gdt_block + off / g_bs;
    if (!read_block(blk, g_io)) return 0;
    *inode_table = le32(g_io + (off % g_bs) + 8);
    return 1;
}

static int read_inode(uint32_t ino, uint8_t *out)
{
    uint32_t group, index, table;
    uint64_t byteoff;
    uint32_t blk, off;
    if (ino == 0) return 0;
    group = (ino - 1u) / g_ipg;
    index = (ino - 1u) % g_ipg;
    if (!group_desc(group, &table)) return 0;
    byteoff = (uint64_t)table * g_bs + (uint64_t)index * g_inode_size;
    blk = (uint32_t)(byteoff / g_bs);
    off = (uint32_t)(byteoff % g_bs);
    if (!read_block(blk, g_io)) return 0;
    for (uint32_t i = 0; i < g_inode_size; i++)
        out[i] = (off + i < g_bs) ? g_io[off + i] : 0;
    return 1;
}

static int map_indirect(uint32_t blkptr, unsigned level, uint32_t logical,
                        uint32_t *out)
{
    uint32_t per = g_bs / 4u;
    uint32_t idx;
    if (!blkptr) return 0;
    if (level == 1u) {
        if (logical >= per) return 0;
        idx = logical;
    } else {
        uint32_t span = 1;
        for (unsigned i = 1; i < level; i++) span *= per;
        if (logical >= span * per) return 0;
        idx = logical / span;
        {
            uint32_t next;
            if (!read_block(blkptr, g_io)) return 0;
            next = le32(g_io + idx * 4u);
            return map_indirect(next, level - 1u, logical % span, out);
        }
    }
    if (!read_block(blkptr, g_io)) return 0;
    idx = logical;
    *out = le32(g_io + idx * 4u);
    return 1;
}

static int map_extent(uint32_t ino, uint32_t logical, uint32_t *out)
{
    uint8_t node[512];
    const uint8_t *p = g_inode + 40u;
    unsigned entries = le16(p + 2);
    unsigned depth = le16(p + 6);
    (void)ino;
    while (depth > 0) {
        unsigned i, idx = 0;
        uint32_t next = 0;
        int found = 0;
        const uint8_t *e = p + 12u;
        for (i = 0; i < entries; i++, e += 12u) {
            uint32_t start = le32(e);
            if (start <= logical) { idx = i; found = 1; }
        }
        if (!found) return 0;
        e = p + 12u + idx * 12u;
        next = le32(e + 4u);
        if (!read_block(next, node)) return 0;
        p = node;
        entries = le16(p + 2);
        depth = le16(p + 6);
        if (entries > 340u) return 0;
    }
    {
        const uint8_t *e = p + 12u;
        for (unsigned i = 0; i < entries; i++, e += 12u) {
            uint32_t start = le32(e);
            uint16_t len = le16(e + 4);
            uint16_t hi = le16(e + 6);
            uint32_t lo = le32(e + 8);
            uint32_t actual = len & 0x7FFFu;
            if (logical >= start && logical < start + actual) {
                *out = (lo | ((uint32_t)hi << 16)) +
                       (logical - start);
                return 1;
            }
        }
    }
    return 0;
}

static int map_block(const uint8_t *inode, uint32_t logical, uint32_t *out)
{
    uint32_t flags = le32(inode + 32);
    if ((flags & 0x80000u) && le16(inode + 40) == 0xF30A &&
        (inode[40] || inode[41])) {
        /* Copy extent header into g_inode-compatible buffer not needed:
         * map_extent reads from g_inode passed via pointer below. */
    }
    if (flags & 0x80000u) {
        /* map_extent currently reads g_inode+40; copy inode header there. */
        for (unsigned i = 0; i < 512u; i++) g_inode[i] = inode[i];
        return map_extent(0, logical, out);
    }
    if (logical < 12u) {
        *out = le32(inode + 40u + logical * 4u);
        return 1;
    }
    logical -= 12u;
    {
        uint32_t per = g_bs / 4u;
        if (logical < per)
            return map_indirect(le32(inode + 40u + 12u * 4u), 1,
                                logical, out);
        logical -= per;
        if (logical < per * per)
            return map_indirect(le32(inode + 40u + 13u * 4u), 2,
                                logical, out);
        logical -= per * per;
        return map_indirect(le32(inode + 40u + 14u * 4u), 3,
                            logical, out);
    }
}

static int lookup_in_dir(uint32_t dir_ino, const char *name, uint32_t *out)
{
    uint8_t inode[512];
    uint32_t size, blocks;
    if (!read_inode(dir_ino, inode)) return 0;
    if ((le16(inode) & 0xF000u) != 0x4000u) return 0;
    size = le32(inode + 4);
    blocks = (size + g_bs - 1u) / g_bs;
    for (uint32_t b = 0; b < blocks; b++) {
        uint32_t phys;
        if (!map_block(inode, b, &phys)) continue;
        if (!read_block(phys, g_io)) return 0;
        for (uint32_t off = 0; off + 8 <= g_bs; ) {
            uint32_t ino = le32(g_io + off);
            uint16_t rec = le16(g_io + off + 4);
            unsigned nlen;
            const uint8_t *nm;
            if (rec < 8u || off + rec > g_bs) break;
            if (g_incompat & 0x2u) {
                nlen = g_io[off + 6];
                nm = g_io + off + 8;
            } else {
                nlen = le16(g_io + off + 6);
                nm = g_io + off + 8;
            }
            if (ino && nlen < 256u && off + 8u + nlen <= g_bs) {
                unsigned k = 0;
                while (k < nlen && name[k] && name[k] == (char)nm[k]) k++;
                if (k == nlen && name[k] == '\0') {
                    *out = ino;
                    return 1;
                }
            }
            off += rec;
        }
    }
    return 0;
}

static int lookup_path(const char *path, uint32_t *out_ino)
{
    uint32_t ino = 2;
    const char *p = path ? path : "/";
    while (*p == '/') p++;
    while (*p) {
        char comp[64];
        unsigned n = 0;
        while (*p && *p != '/') {
            if (n + 1 >= sizeof(comp)) return 0;
            comp[n++] = *p++;
        }
        comp[n] = '\0';
        while (*p == '/') p++;
        if (!n || (n == 1 && comp[0] == '.')) continue;
        if (!lookup_in_dir(ino, comp, &ino)) return 0;
    }
    *out_ino = ino;
    return 1;
}

static int emit_entry(uint8_t *out, uint32_t cap, uint32_t *pos,
                      const char *name, uint32_t size, int is_dir)
{
    uint32_t nlen = 0;
    fs_rpc_entry_t e;
    while (name[nlen] && nlen < 63) nlen++;
    if (*pos + sizeof(e) + nlen > cap) return 0;
    e.name_len = (uint16_t)nlen;
    e.is_dir = is_dir ? 1 : 0;
    e.reserved = 0;
    e.size = size;
    {
        uint8_t *s = (uint8_t *)&e;
        for (unsigned i = 0; i < sizeof(e); i++) out[*pos + i] = s[i];
    }
    *pos += sizeof(e);
    for (uint32_t i = 0; i < nlen; i++) out[*pos + i] = (uint8_t)name[i];
    *pos += nlen;
    return 1;
}

static int ext_op(uint32_t op, uint32_t drive, uint32_t start,
                  uint32_t count, const char *path, const char *path2,
                  uint32_t offset, const uint8_t *data, uint32_t data_len,
                  uint8_t *out, uint32_t out_cap, uint32_t *out_len)
{
    uint32_t ino;
    uint8_t inode[512];
    (void)path2; (void)data; (void)data_len;
    *out_len = 0;
    if (ext_mount_vol(drive, start, count) != 0)
        return -1;
    if (op == FS_RPC_OP_MOUNT)
        return 0;
    if (!lookup_path(path ? path : "/", &ino) || !read_inode(ino, inode))
        return -1;
    switch (op) {
    case FS_RPC_OP_STAT: {
        fs_rpc_stat_t st;
        uint16_t mode = le16(inode);
        uint64_t size = le32(inode + 4);
        if ((mode & 0xF000u) == 0x8000u)
            size |= (uint64_t)le32(inode + 108) << 32;
        st.size = ((mode & 0xF000u) == 0x4000u) ? 0 : size;
        st.attrib = ((mode & 0xF000u) == 0x4000u) ? 0x10u : 0u;
        st.mtime = le32(inode + 16);
        st.is_dir = ((mode & 0xF000u) == 0x4000u) ? 1u : 0u;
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
        uint16_t mode = le16(inode);
        uint32_t size = le32(inode + 4), blocks;
        uint32_t pos = 0;
        if ((mode & 0xF000u) != 0x4000u) return -1;
        blocks = (size + g_bs - 1u) / g_bs;
        for (uint32_t b = 0; b < blocks; b++) {
            uint32_t phys;
            if (!map_block(inode, b, &phys)) continue;
            if (!read_block(phys, g_dir)) return -1;
            for (uint32_t off = 0; off + 8 <= g_bs; ) {
                uint32_t eino = le32(g_dir + off);
                uint16_t rec = le16(g_dir + off + 4);
                unsigned nlen;
                const uint8_t *nm;
                if (rec < 8u || off + rec > g_bs) break;
                if (g_incompat & 0x2u) {
                    nlen = g_dir[off + 6];
                    nm = g_dir + off + 8;
                } else {
                    nlen = le16(g_dir + off + 6);
                    nm = g_dir + off + 8;
                }
                if (eino && nlen && nlen < 64u && off + 8u + nlen <= g_bs) {
                    char name[64];
                    int is_dir = 0;
                    uint32_t esize = 0;
                    uint8_t einode[512];
                    for (unsigned i = 0; i < nlen; i++) name[i] = (char)nm[i];
                    name[nlen] = '\0';
                    if (!(nlen == 1 && name[0] == '.') &&
                        !(nlen == 2 && name[0] == '.' && name[1] == '.')) {
                        if (read_inode(eino, einode)) {
                            uint16_t em = le16(einode);
                            is_dir = (em & 0xF000u) == 0x4000u;
                            esize = is_dir ? 0 : le32(einode + 4);
                        }
                        if (!emit_entry(out, out_cap, &pos, name, esize, is_dir))
                            break;
                    }
                }
                off += rec;
            }
        }
        *out_len = pos;
        return 0;
    }
    case FS_RPC_OP_READ: {
        uint16_t mode = le16(inode);
        uint64_t size = le32(inode + 4);
        uint32_t got = 0;
        if ((mode & 0xF000u) == 0x4000u) return -1;
        if ((mode & 0xF000u) == 0x8000u)
            size |= (uint64_t)le32(inode + 108) << 32;
        while (got < out_cap && (uint64_t)offset + got < size) {
            uint32_t blk = (offset + got) / g_bs;
            uint32_t boff = (offset + got) % g_bs;
            uint32_t phys;
            uint32_t chunk = g_bs - boff;
            if (chunk > out_cap - got) chunk = out_cap - got;
            if ((uint64_t)offset + got + chunk > size)
                chunk = (uint32_t)(size - offset - got);
            if (!map_block(inode, blk, &phys) || !read_block(phys, g_io))
                return -1;
            for (uint32_t i = 0; i < chunk; i++)
                out[got + i] = g_io[boff + i];
            got += chunk;
        }
        *out_len = got;
        return 0;
    }
    case FS_RPC_OP_LABEL: {
        uint32_t n = 0;
        for (uint32_t i = 0; i < 16u && i < out_cap - 1u; i++) {
            uint8_t c = g_sb[120u + i];
            if (!c) break;
            out[n++] = c;
        }
        out[n] = '\0';
        *out_len = n;
        return 0;
    }
    default:
        return -1; /* read-only ext driver */
    }
}

static const struct fs_drv_ops g_ops = { ext_op };

int delta_driver_service(void)
{
    fs_drv_service(&g_ops);
    return 0;
}

static int ext_init(unsigned arg)
{
    (void)arg;
    g_mounted = 0;
    g_ready_printed = 0;
    delta_serial_print("EXT-FS loaded\n");
    return 0;
}

unsigned delta_driver_service_interval_ms(void)
{
    return DELTA_DRIVER_SERVICE_WAIT;
}

DELTA_DRIVER_REGISTER("ext", "1.0.0", "generic", ext_init, 0);
