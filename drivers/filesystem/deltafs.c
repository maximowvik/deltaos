/* drivers/filesystem/deltafs.c — DeltaFS (TODO 1.7.2). */

#include "deltafs.h"
#include "deltafs_crypt.h"

#define SB_MAGIC_OFF      0u
#define SB_VERSION_OFF    4u
#define SB_BLOCK_SIZE_OFF 8u
#define SB_TOTAL_OFF      12u
#define SB_BITMAP_OFF     16u
#define SB_BITMAP_BLKS_OFF 20u
#define SB_INODE_OFF      24u
#define SB_INODE_BLKS_OFF 28u
#define SB_INODE_COUNT_OFF 32u
#define SB_FLAGS_OFF      36u
#define SB_JOURNAL_OFF    40u
#define SB_JOURNAL_BLKS_OFF 44u
#define SB_DATA_OFF       48u
#define SB_NEXT_INO_OFF   52u
#define SB_ROOT_INO_OFF   56u
#define SB_CRC_OFF        60u
#define SB_CRC_BYTES      60u

#define JH_MAGIC_OFF      0u
#define JH_VERSION_OFF    8u
#define JH_COMMITTED_OFF  12u
#define JH_CHECKPOINT_OFF 16u
#define JH_CRC_OFF        20u
#define JH_CRC_BYTES      20u

#define REC_MAGIC_OFF     0u
#define REC_SEQ_OFF       8u
#define REC_COUNT_OFF     12u
#define REC_PAYLOAD_OFF   14u
#define REC_CRC_OFF       16u
#define REC_DIFFS_OFF     20u

static const uint8_t sb_magic[4] = {'D', 'F', 'S', '1'};
static const uint8_t jh_magic[8] = {'D', 'F', 'S', 'J', 'R', 'N', 'L', '1'};
static const uint8_t rec_magic[8] = {'D', 'F', 'S', 'R', 'E', 'C', '0', '1'};

static void dfs_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void dfs_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
}

static uint32_t dfs_strlen(const char *s)
{
    uint32_t n = 0;
    while (s && s[n])
        n++;
    return n;
}

static int dfs_name_eq(const uint8_t *rec, const char *name)
{
    uint32_t i;
    for (i = 0; i < DFS_NAME_MAX; i++) {
        if (rec[i] != (uint8_t)name[i])
            return 0;
        if (name[i] == '\0')
            return 1;
    }
    return name[DFS_NAME_MAX] == '\0';
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t dfs_crc_update(uint32_t crc, const uint8_t *p, uint32_t n)
{
    while (n--) {
        uint32_t bit;
        crc ^= *p++;
        for (bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

static uint32_t dfs_crc2(const uint8_t *a, uint32_t alen,
                         const uint8_t *b, uint32_t blen)
{
    uint32_t c = 0xFFFFFFFFu;
    c = dfs_crc_update(c, a, alen);
    if (b && blen)
        c = dfs_crc_update(c, b, blen);
    return ~c;
}

static int dfs_bdev_read(const deltafs_bdev_t *bdev, uint32_t block, void *buf)
{
    if (!bdev || !bdev->read || !buf || block >= bdev->block_count)
        return DFS_ERR_IO;
    return bdev->read(bdev->ctx, block, buf) == 0 ? DFS_OK : DFS_ERR_IO;
}

static int dfs_bdev_write(const deltafs_bdev_t *bdev, uint32_t block,
                          const void *buf)
{
    if (!bdev || !bdev->write || !buf || block >= bdev->block_count)
        return DFS_ERR_IO;
    return bdev->write(bdev->ctx, block, buf) == 0 ? DFS_OK : DFS_ERR_IO;
}

static int dfs_bdev_sync(const deltafs_bdev_t *bdev)
{
    if (!bdev || !bdev->sync)
        return DFS_OK;
    return bdev->sync(bdev->ctx) == 0 ? DFS_OK : DFS_ERR_IO;
}

static int dfs_read_block(deltafs_t *fs, uint32_t block, void *buf)
{
    return dfs_bdev_read(&fs->bdev, block, buf);
}

static int dfs_write_block(deltafs_t *fs, uint32_t block, const void *buf)
{
    return dfs_bdev_write(&fs->bdev, block, buf);
}

static int dfs_parse_sb(const deltafs_bdev_t *bdev, const uint8_t *sb,
                        deltafs_t *fs)
{
    uint32_t total, inode_blocks, jstart, jblocks, data_start;

    if (!bdev || !sb || !fs)
        return DFS_ERR_INVAL;
    if (rd32(sb + SB_MAGIC_OFF) != DFS_SB_MAGIC ||
        rd32(sb + SB_VERSION_OFF) != DFS_VERSION ||
        rd32(sb + SB_BLOCK_SIZE_OFF) != DFS_BLOCK_SIZE)
        return DFS_ERR_CORRUPT;
    if (rd32(sb + SB_CRC_OFF) != dfs_crc2(sb, SB_CRC_BYTES, 0, 0))
        return DFS_ERR_CORRUPT;
    total = rd32(sb + SB_TOTAL_OFF);
    inode_blocks = rd32(sb + SB_INODE_BLKS_OFF);
    jstart = rd32(sb + SB_JOURNAL_OFF);
    jblocks = rd32(sb + SB_JOURNAL_BLKS_OFF);
    data_start = rd32(sb + SB_DATA_OFF);
    if (total < 32 || total > DFS_MAX_BLOCKS || total > bdev->block_count)
        return DFS_ERR_CORRUPT;
    if (rd32(sb + SB_BITMAP_OFF) != 1u ||
        rd32(sb + SB_BITMAP_BLKS_OFF) != 1u)
        return DFS_ERR_CORRUPT;
    if (inode_blocks != 1u && inode_blocks != 2u)
        return DFS_ERR_CORRUPT;
    if (rd32(sb + SB_INODE_COUNT_OFF) != inode_blocks * DFS_INODES_PER_BLOCK)
        return DFS_ERR_CORRUPT;
    if (rd32(sb + SB_INODE_OFF) != 2u ||
        jblocks != DFS_JOURNAL_BLOCKS ||
        jstart < 2u + inode_blocks ||
        jstart + jblocks > data_start ||
        data_start >= total)
        return DFS_ERR_CORRUPT;
    if (rd32(sb + SB_ROOT_INO_OFF) != 1u)
        return DFS_ERR_CORRUPT;
    if (rd32(sb + SB_FLAGS_OFF) & ~DFS_FLAG_COW)
        return DFS_ERR_CORRUPT;
    dfs_zero(fs, sizeof(*fs));
    fs->bdev = *bdev;
    fs->total_blocks = total;
    fs->bitmap_start = 1u;
    fs->bitmap_blocks = 1u;
    fs->inode_start = 2u;
    fs->inode_blocks = inode_blocks;
    fs->inode_count = inode_blocks * DFS_INODES_PER_BLOCK;
    fs->journal_start = jstart;
    fs->journal_blocks = jblocks;
    fs->data_start = data_start;
    fs->next_ino = rd32(sb + SB_NEXT_INO_OFF);
    fs->root_ino = 1u;
    fs->flags = rd32(sb + SB_FLAGS_OFF);
    return DFS_OK;
}

static int dfs_read_sb(const deltafs_bdev_t *bdev, deltafs_t *fs)
{
    uint8_t sb[DFS_BLOCK_SIZE];
    int rc = dfs_bdev_read(bdev, 0, sb);
    if (rc != DFS_OK)
        return rc;
    return dfs_parse_sb(bdev, sb, fs);
}

static int dfs_journal_header_write(deltafs_t *fs, uint32_t committed,
                                    uint32_t checkpoint)
{
    uint8_t buf[DFS_BLOCK_SIZE];
    dfs_zero(buf, sizeof(buf));
    dfs_copy(buf + JH_MAGIC_OFF, jh_magic, sizeof(jh_magic));
    wr32(buf + JH_VERSION_OFF, 1u);
    wr32(buf + JH_COMMITTED_OFF, committed);
    wr32(buf + JH_CHECKPOINT_OFF, checkpoint);
    wr32(buf + JH_CRC_OFF, dfs_crc2(buf, JH_CRC_BYTES, 0, 0));
    return dfs_write_block(fs, fs->journal_start, buf);
}

static int dfs_journal_header_read(deltafs_t *fs)
{
    uint8_t buf[DFS_BLOCK_SIZE];
    uint32_t committed, checkpoint;
    int rc = dfs_read_block(fs, fs->journal_start, buf);
    if (rc != DFS_OK)
        return rc;
    if (buf[0] != jh_magic[0] || buf[1] != jh_magic[1] ||
        buf[2] != jh_magic[2] || buf[3] != jh_magic[3] ||
        buf[4] != jh_magic[4] || buf[5] != jh_magic[5] ||
        buf[6] != jh_magic[6] || buf[7] != jh_magic[7])
        return DFS_ERR_CORRUPT;
    if (rd32(buf + JH_VERSION_OFF) != 1u ||
        rd32(buf + JH_CRC_OFF) != dfs_crc2(buf, JH_CRC_BYTES, 0, 0))
        return DFS_ERR_CORRUPT;
    committed = rd32(buf + JH_COMMITTED_OFF);
    checkpoint = rd32(buf + JH_CHECKPOINT_OFF);
    if (committed < checkpoint ||
        committed - checkpoint > DFS_JOURNAL_SLOTS)
        return DFS_ERR_CORRUPT;
    fs->journal_committed = committed;
    fs->journal_checkpoint = checkpoint;
    return DFS_OK;
}

static int dfs_checkpoint(deltafs_t *fs);

/* TODO 1.7.3 forward declarations. */
static int dfs_free_inode_storage(deltafs_t *fs, uint32_t ino,
                                  const deltafs_inode_t *in);
static void dfs_cleanup_deleted(deltafs_t *fs);

static int dfs_apply_record(deltafs_t *fs, const uint8_t *rec,
                            uint32_t expected_seq)
{
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t seq, count, plen, end, p, i, crc;

    if (!fs || !rec)
        return DFS_ERR_INVAL;
    if (rec[0] != rec_magic[0] || rec[1] != rec_magic[1] ||
        rec[2] != rec_magic[2] || rec[3] != rec_magic[3] ||
        rec[4] != rec_magic[4] || rec[5] != rec_magic[5] ||
        rec[6] != rec_magic[6] || rec[7] != rec_magic[7])
        return DFS_ERR_CORRUPT;
    seq = rd32(rec + REC_SEQ_OFF);
    count = rd16(rec + REC_COUNT_OFF);
    plen = rd16(rec + REC_PAYLOAD_OFF);
    if (seq != expected_seq || count == 0 || count > DFS_MAX_DIFFS ||
        plen > DFS_BLOCK_SIZE - REC_DIFFS_OFF)
        return DFS_ERR_CORRUPT;
    crc = dfs_crc2(rec, 16, rec + REC_DIFFS_OFF, plen);
    if (crc != rd32(rec + REC_CRC_OFF))
        return DFS_ERR_CORRUPT;
    end = REC_DIFFS_OFF + plen;
    p = REC_DIFFS_OFF;
    for (i = 0; i < count; i++) {
        uint32_t block;
        uint16_t off, len;
        if (p + 8u > end)
            return DFS_ERR_CORRUPT;
        block = rd32(rec + p);
        off = rd16(rec + p + 4);
        len = rd16(rec + p + 6);
        p += 8u;
        if (block >= fs->total_blocks || len == 0 ||
            (uint32_t)off + len > DFS_BLOCK_SIZE || p + len > end)
            return DFS_ERR_CORRUPT;
        if (block >= fs->journal_start &&
            block < fs->journal_start + fs->journal_blocks)
            return DFS_ERR_CORRUPT;
        if (dfs_read_block(fs, block, blk) != DFS_OK)
            return DFS_ERR_IO;
        dfs_copy(blk + off, rec + p, len);
        if (dfs_write_block(fs, block, blk) != DFS_OK)
            return DFS_ERR_IO;
        p += len;
    }
    if (p != end)
        return DFS_ERR_CORRUPT;
    return DFS_OK;
}

static int dfs_checkpoint(deltafs_t *fs)
{
    uint32_t seq;

    if (!fs || !fs->mounted)
        return DFS_ERR_INVAL;
    if (fs->journal_committed <= fs->journal_checkpoint)
        return DFS_OK;
    for (seq = fs->journal_checkpoint + 1u; seq <= fs->journal_committed; seq++) {
        uint8_t rec[DFS_BLOCK_SIZE];
        uint32_t slot = (seq - 1u) % DFS_JOURNAL_SLOTS;
        int rc = dfs_read_block(fs, fs->journal_start + 1u + slot, rec);
        if (rc != DFS_OK)
            return rc;
        rc = dfs_apply_record(fs, rec, seq);
        if (rc != DFS_OK)
            return rc;
    }
    if (dfs_journal_header_write(fs, fs->journal_committed,
                                 fs->journal_committed) != DFS_OK)
        return DFS_ERR_IO;
    fs->journal_checkpoint = fs->journal_committed;
    return dfs_bdev_sync(&fs->bdev);
}

static int dfs_encode_inode(uint8_t *rec, const deltafs_inode_t *in)
{
    uint32_t i;
    if (!rec || !in)
        return DFS_ERR_INVAL;
    dfs_zero(rec, DFS_INODE_SIZE);
    wr16(rec + 0, in->type);
    wr16(rec + 2, in->nlink);
    wr16(rec + 4, in->mode);
    wr16(rec + 6, in->flags);
    wr32(rec + 8, in->size);
    wr32(rec + 12, in->atime);
    wr32(rec + 16, in->mtime);
    wr32(rec + 20, in->ctime);
    wr16(rec + 24, in->uid);
    wr16(rec + 26, in->gid);
    for (i = 0; i < DFS_DIRECT_BLOCKS; i++)
        wr32(rec + 28 + i * 4u, in->blocks[i]);
    wr32(rec + 60, in->indirect);
    wr16(rec + 64, in->acl);
    wr16(rec + 66, in->xattr_block);
    wr16(rec + 68, in->dflags);
    wr16(rec + 70, in->pad);
    return DFS_OK;
}

static void dfs_decode_inode(const uint8_t *rec, deltafs_inode_t *in)
{
    uint32_t i;
    dfs_zero(in, sizeof(*in));
    in->type = rd16(rec + 0);
    in->nlink = rd16(rec + 2);
    in->mode = rd16(rec + 4);
    in->flags = rd16(rec + 6);
    in->size = rd32(rec + 8);
    in->atime = rd32(rec + 12);
    in->mtime = rd32(rec + 16);
    in->ctime = rd32(rec + 20);
    in->uid = rd16(rec + 24);
    in->gid = rd16(rec + 26);
    for (i = 0; i < DFS_DIRECT_BLOCKS; i++)
        in->blocks[i] = rd32(rec + 28 + i * 4u);
    in->indirect = rd32(rec + 60);
    in->acl = rd16(rec + 64);
    in->xattr_block = rd16(rec + 66);
    in->dflags = rd16(rec + 68);
    in->pad = rd16(rec + 70);
}

static int dfs_inode_loc(deltafs_t *fs, uint32_t ino, uint32_t *block,
                         uint32_t *offset)
{
    if (!fs || ino >= fs->inode_count)
        return DFS_ERR_INVAL;
    *block = fs->inode_start + ino / DFS_INODES_PER_BLOCK;
    *offset = (ino % DFS_INODES_PER_BLOCK) * DFS_INODE_SIZE;
    return DFS_OK;
}

static int dfs_load_inode(deltafs_t *fs, uint32_t ino, deltafs_inode_t *out)
{
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t block, off;
    int rc;

    if (!fs || !out)
        return DFS_ERR_INVAL;
    rc = dfs_inode_loc(fs, ino, &block, &off);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_read_block(fs, block, blk);
    if (rc != DFS_OK)
        return rc;
    dfs_decode_inode(blk + off, out);
    if (out->type != DFS_INODE_FREE && out->type != DFS_INODE_FILE &&
        out->type != DFS_INODE_DIR)
        return DFS_ERR_CORRUPT;
    return DFS_OK;
}

static int dfs_is_used(const uint8_t *bitmap, uint32_t block)
{
    return (bitmap[block >> 3] >> (block & 7u)) & 1u;
}

static void dfs_set_used(uint8_t *bitmap, uint32_t block, int used)
{
    uint8_t mask = (uint8_t)(1u << (block & 7u));
    if (used)
        bitmap[block >> 3] |= mask;
    else
        bitmap[block >> 3] &= (uint8_t)~mask;
}

static int dfs_bitmap_load(deltafs_t *fs, uint8_t *bitmap)
{
    return dfs_read_block(fs, fs->bitmap_start, bitmap);
}

static int dfs_bitmap_alloc(const deltafs_t *fs, uint8_t *bitmap,
                            uint32_t *block_out)
{
    uint32_t b;
    for (b = fs->data_start; b < fs->total_blocks; b++) {
        if (!dfs_is_used(bitmap, b)) {
            dfs_set_used(bitmap, b, 1);
            *block_out = b;
            return DFS_OK;
        }
    }
    return DFS_ERR_NOSPC;
}

static int dfs_txn_add_bitmap(deltafs_txn_t *txn, deltafs_t *fs,
                              const uint8_t *bitmap)
{
    return deltafs_txn_add_diff(txn, fs->bitmap_start, 0, bitmap,
                                (uint16_t)DFS_BITMAP_BYTES);
}

static int dfs_txn_add_inode(deltafs_txn_t *txn, deltafs_t *fs, uint32_t ino,
                             const deltafs_inode_t *inode)
{
    uint8_t rec[DFS_INODE_SIZE];
    uint32_t block, off;
    int rc = dfs_inode_loc(fs, ino, &block, &off);
    if (rc != DFS_OK)
        return rc;
    dfs_encode_inode(rec, inode);
    return deltafs_txn_add_diff(txn, block, (uint16_t)off, rec,
                                (uint16_t)DFS_INODE_SIZE);
}

static int dfs_find_entry(deltafs_t *fs, uint32_t dir_ino, const char *name,
                          uint32_t *ino_out, uint32_t *block_out,
                          uint16_t *off_out, int *found)
{
    deltafs_inode_t dir;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t bidx;
    int rc;

    *found = 0;
    rc = dfs_load_inode(fs, dir_ino, &dir);
    if (rc != DFS_OK)
        return rc;
    if (dir.type != DFS_INODE_DIR)
        return DFS_ERR_NOTDIR;
    for (bidx = 0; bidx < DFS_DIRECT_BLOCKS; bidx++) {
        uint32_t b = dir.blocks[bidx];
        uint32_t slot;
        if (!b)
            continue;
        rc = dfs_read_block(fs, b, blk);
        if (rc != DFS_OK)
            return rc;
        for (slot = 0; slot < DFS_BLOCK_SIZE / 32u; slot++) {
            uint8_t *rec = blk + slot * 32u;
            if (rd32(rec) == 0)
                continue;
            if (dfs_name_eq(rec + 5, name)) {
                *found = 1;
                if (ino_out)
                    *ino_out = rd32(rec);
                if (block_out)
                    *block_out = b;
                if (off_out)
                    *off_out = (uint16_t)(slot * 32u);
                return DFS_OK;
            }
        }
    }
    return DFS_OK;
}

static void dfs_fill_entry(uint8_t *rec, uint32_t ino, uint16_t type,
                           const char *name)
{
    uint32_t len = dfs_strlen(name);
    dfs_zero(rec, 32);
    wr32(rec, ino);
    rec[4] = (uint8_t)type;
    if (len > DFS_NAME_MAX)
        len = DFS_NAME_MAX;
    dfs_copy(rec + 5, name, len);
}

static int dfs_data_block_decrypt(deltafs_t *fs, uint32_t ino, uint32_t bidx,
                                  uint16_t dflags, uint8_t *blk)
{
    uint64_t lo;
    if (!(dflags & DFS_DFLAG_ENCRYPTED))
        return DFS_OK;
    if (!fs->crypt_key_set)
        return DFS_ERR_NOKEY;
    lo = ((uint64_t)ino << 32) | (uint64_t)bidx;
    dfs_xts_decrypt(fs->crypt_key, 0, lo, blk, DFS_BLOCK_SIZE);
    return DFS_OK;
}

static int dfs_data_block_encrypt(deltafs_t *fs, uint32_t ino, uint32_t bidx,
                                  uint16_t dflags, uint8_t *blk)
{
    uint64_t lo;
    if (!(dflags & DFS_DFLAG_ENCRYPTED))
        return DFS_OK;
    if (!fs->crypt_key_set)
        return DFS_ERR_NOKEY;
    lo = ((uint64_t)ino << 32) | (uint64_t)bidx;
    dfs_xts_encrypt(fs->crypt_key, 0, lo, blk, DFS_BLOCK_SIZE);
    return DFS_OK;
}

/* --- Public API -------------------------------------------------------- */

int deltafs_format(const deltafs_bdev_t *bdev, uint32_t flags)
{
    deltafs_t fs;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t i, total, inode_blocks, data_start, root_block, root_ino_cnt;

    if (!bdev || !bdev->read || !bdev->write ||
        bdev->block_count < 32 || bdev->block_count > DFS_MAX_BLOCKS ||
        (flags & ~DFS_FLAG_COW))
        return DFS_ERR_INVAL;
    total = bdev->block_count;
    inode_blocks = total >= 64 ? 2u : 1u;
    data_start = 2u + inode_blocks + DFS_JOURNAL_BLOCKS;
    if (data_start >= total)
        return DFS_ERR_NOSPC;
    root_block = data_start;
    root_ino_cnt = inode_blocks * DFS_INODES_PER_BLOCK;

    dfs_zero(&fs, sizeof(fs));
    fs.bdev = *bdev;
    fs.total_blocks = total;
    fs.bitmap_start = 1u;
    fs.bitmap_blocks = 1u;
    fs.inode_start = 2u;
    fs.inode_blocks = inode_blocks;
    fs.inode_count = root_ino_cnt;
    fs.journal_start = 2u + inode_blocks;
    fs.journal_blocks = DFS_JOURNAL_BLOCKS;
    fs.data_start = data_start;
    fs.next_ino = 2u;
    fs.root_ino = 1u;
    fs.flags = flags;

    for (i = 0; i <= data_start; i++) {
        dfs_zero(blk, sizeof(blk));
        if (dfs_bdev_write(bdev, i, blk) != DFS_OK)
            return DFS_ERR_IO;
    }
    dfs_zero(blk, sizeof(blk));
    dfs_copy(blk + SB_MAGIC_OFF, sb_magic, sizeof(sb_magic));
    wr32(blk + SB_VERSION_OFF, DFS_VERSION);
    wr32(blk + SB_BLOCK_SIZE_OFF, DFS_BLOCK_SIZE);
    wr32(blk + SB_TOTAL_OFF, total);
    wr32(blk + SB_BITMAP_OFF, 1u);
    wr32(blk + SB_BITMAP_BLKS_OFF, 1u);
    wr32(blk + SB_INODE_OFF, 2u);
    wr32(blk + SB_INODE_BLKS_OFF, inode_blocks);
    wr32(blk + SB_INODE_COUNT_OFF, root_ino_cnt);
    wr32(blk + SB_FLAGS_OFF, flags);
    wr32(blk + SB_JOURNAL_OFF, fs.journal_start);
    wr32(blk + SB_JOURNAL_BLKS_OFF, fs.journal_blocks);
    wr32(blk + SB_DATA_OFF, data_start);
    wr32(blk + SB_NEXT_INO_OFF, 2u);
    wr32(blk + SB_ROOT_INO_OFF, 1u);
    wr32(blk + SB_CRC_OFF, dfs_crc2(blk, SB_CRC_BYTES, 0, 0));
    if (dfs_bdev_write(bdev, 0, blk) != DFS_OK)
        return DFS_ERR_IO;

    dfs_zero(blk, sizeof(blk));
    for (i = 0; i < data_start; i++)
        dfs_set_used(blk, i, 1);
    for (i = total; i < DFS_MAX_BLOCKS; i++)
        dfs_set_used(blk, i, 1);
    dfs_set_used(blk, root_block, 1);
    if (dfs_bdev_write(bdev, 1, blk) != DFS_OK)
        return DFS_ERR_IO;

    {
        deltafs_inode_t root;
        uint8_t rec[DFS_INODE_SIZE];
        dfs_zero(&root, sizeof(root));
        root.type = DFS_INODE_DIR;
        root.nlink = 2;
        root.mode = DFS_MODE_READ | DFS_MODE_WRITE | DFS_MODE_EXEC;
        root.blocks[0] = root_block;
        dfs_encode_inode(rec, &root);
        dfs_zero(blk, sizeof(blk));
        dfs_copy(blk + DFS_INODE_SIZE, rec, DFS_INODE_SIZE);
        if (dfs_bdev_write(bdev, fs.inode_start, blk) != DFS_OK)
            return DFS_ERR_IO;
    }
    dfs_zero(blk, sizeof(blk));
    if (dfs_bdev_write(bdev, root_block, blk) != DFS_OK)
        return DFS_ERR_IO;
    dfs_zero(blk, sizeof(blk));
    dfs_copy(blk + JH_MAGIC_OFF, jh_magic, sizeof(jh_magic));
    wr32(blk + JH_VERSION_OFF, 1u);
    wr32(blk + JH_COMMITTED_OFF, 0u);
    wr32(blk + JH_CHECKPOINT_OFF, 0u);
    wr32(blk + JH_CRC_OFF, dfs_crc2(blk, JH_CRC_BYTES, 0, 0));
    if (dfs_bdev_write(bdev, fs.journal_start, blk) != DFS_OK)
        return DFS_ERR_IO;
    dfs_zero(blk, sizeof(blk));
    for (i = 1; i < DFS_JOURNAL_BLOCKS; i++) {
        if (dfs_bdev_write(bdev, fs.journal_start + i, blk) != DFS_OK)
            return DFS_ERR_IO;
    }
    return dfs_bdev_sync(bdev);
}

int deltafs_probe(const deltafs_bdev_t *bdev)
{
    deltafs_t tmp;
    return dfs_read_sb(bdev, &tmp) == DFS_OK ? 1 : 0;
}

int deltafs_mount(deltafs_t *fs, const deltafs_bdev_t *bdev)
{
    int rc;
    deltafs_inode_t root;

    if (!fs || !bdev)
        return DFS_ERR_INVAL;
    rc = dfs_read_sb(bdev, fs);
    if (rc != DFS_OK)
        return rc;
    fs->mounted = 1;
    rc = dfs_journal_header_read(fs);
    if (rc != DFS_OK) {
        fs->mounted = 0;
        return rc;
    }
    if (fs->journal_committed > fs->journal_checkpoint) {
        rc = dfs_checkpoint(fs);
        if (rc != DFS_OK) {
            fs->mounted = 0;
            return rc;
        }
    }
    rc = dfs_load_inode(fs, fs->root_ino, &root);
    if (rc != DFS_OK || root.type != DFS_INODE_DIR) {
        fs->mounted = 0;
        return DFS_ERR_CORRUPT;
    }
    dfs_cleanup_deleted(fs);
    fs->cwd_ino = fs->root_ino;
    dfs_zero(fs->cwd_path, sizeof(fs->cwd_path));
    fs->cwd_path[0] = '/';
    return DFS_OK;
}

void deltafs_unmount(deltafs_t *fs)
{
    if (fs)
        fs->mounted = 0;
}

int deltafs_sync(deltafs_t *fs)
{
    int rc;
    if (!fs || !fs->mounted)
        return DFS_ERR_INVAL;
    rc = dfs_checkpoint(fs);
    if (rc != DFS_OK)
        return rc;
    return dfs_bdev_sync(&fs->bdev);
}

int deltafs_txn_begin(deltafs_t *fs, deltafs_txn_t *txn)
{
    if (!fs || !txn || !fs->mounted)
        return DFS_ERR_INVAL;
    dfs_zero(txn, sizeof(*txn));
    txn->fs = fs;
    return DFS_OK;
}

int deltafs_txn_add_diff(deltafs_txn_t *txn, uint32_t block, uint16_t offset,
                         const void *data, uint16_t len)
{
    deltafs_diff_t *d;
    if (!txn || !txn->fs || !data || len == 0 ||
        len > DFS_MAX_DIFF_BYTES || txn->diff_count >= DFS_MAX_DIFFS)
        return DFS_ERR_INVAL;
    if (block >= txn->fs->total_blocks ||
        (uint32_t)offset + len > DFS_BLOCK_SIZE)
        return DFS_ERR_INVAL;
    d = &txn->diffs[txn->diff_count++];
    d->block = block;
    d->offset = offset;
    d->len = len;
    dfs_copy(d->data, data, len);
    return DFS_OK;
}

int deltafs_txn_commit(deltafs_txn_t *txn, int mode)
{
    deltafs_t *fs;
    uint8_t rec[DFS_BLOCK_SIZE];
    uint32_t seq, p, payload, slot;
    uint32_t i;
    int rc;

    if (!txn || !txn->fs || !txn->fs->mounted)
        return DFS_ERR_INVAL;
    if (mode != DFS_TXN_PREPARE && mode != DFS_TXN_DEFER &&
        mode != DFS_TXN_FULL)
        return DFS_ERR_INVAL;
    if (txn->diff_count == 0)
        return DFS_OK;
    fs = txn->fs;
    seq = fs->journal_committed + 1u;
    if (seq - fs->journal_checkpoint > DFS_JOURNAL_SLOTS) {
        rc = dfs_checkpoint(fs);
        if (rc != DFS_OK)
            return rc;
        if (seq - fs->journal_checkpoint > DFS_JOURNAL_SLOTS)
            return DFS_ERR_NOSPC;
    }
    dfs_zero(rec, sizeof(rec));
    dfs_copy(rec + REC_MAGIC_OFF, rec_magic, sizeof(rec_magic));
    wr32(rec + REC_SEQ_OFF, seq);
    wr16(rec + REC_COUNT_OFF, (uint16_t)txn->diff_count);
    p = REC_DIFFS_OFF;
    for (i = 0; i < txn->diff_count; i++) {
        deltafs_diff_t *d = &txn->diffs[i];
        if (p + 8u + d->len > DFS_BLOCK_SIZE)
            return DFS_ERR_INVAL;
        wr32(rec + p, d->block);
        wr16(rec + p + 4, d->offset);
        wr16(rec + p + 6, d->len);
        p += 8u;
        dfs_copy(rec + p, d->data, d->len);
        p += d->len;
    }
    payload = p - REC_DIFFS_OFF;
    wr16(rec + REC_PAYLOAD_OFF, (uint16_t)payload);
    wr32(rec + REC_CRC_OFF, dfs_crc2(rec, 16, rec + REC_DIFFS_OFF, payload));
    slot = (seq - 1u) % DFS_JOURNAL_SLOTS;
    rc = dfs_write_block(fs, fs->journal_start + 1u + slot, rec);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_bdev_sync(&fs->bdev);
    if (rc != DFS_OK)
        return rc;
    if (mode == DFS_TXN_PREPARE)
        return DFS_OK;
    rc = dfs_journal_header_write(fs, seq, fs->journal_checkpoint);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_bdev_sync(&fs->bdev);
    if (rc != DFS_OK)
        return rc;
    fs->journal_committed = seq;
    if (mode == DFS_TXN_FULL)
        return dfs_checkpoint(fs);
    return DFS_OK;
}

int deltafs_get_inode(deltafs_t *fs, uint32_t ino, deltafs_inode_t *out)
{
    if (!fs || !fs->mounted || !out)
        return DFS_ERR_INVAL;
    return dfs_load_inode(fs, ino, out);
}

int deltafs_read(deltafs_t *fs, uint32_t ino, uint32_t offset, void *buf,
                 uint32_t len, uint32_t *out_len)
{
    deltafs_inode_t in;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t avail, done = 0;
    int rc;

    if (!fs || !fs->mounted || (!buf && len))
        return DFS_ERR_INVAL;
    if (out_len)
        *out_len = 0;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type != DFS_INODE_FILE)
        return DFS_ERR_ISDIR;
    if (offset >= in.size)
        return DFS_OK;
    avail = in.size - offset;
    if (len > avail)
        len = avail;
    while (done < len) {
        uint32_t pos = offset + done;
        uint32_t bidx = pos / DFS_BLOCK_SIZE;
        uint32_t boff = pos % DFS_BLOCK_SIZE;
        uint32_t chunk = DFS_BLOCK_SIZE - boff;
        if (chunk > len - done)
            chunk = len - done;
        if (bidx >= DFS_DIRECT_BLOCKS)
            return DFS_ERR_NOTSUP;
        if (in.blocks[bidx] == 0) {
            dfs_zero((uint8_t *)buf + done, chunk);
        } else {
            rc = dfs_read_block(fs, in.blocks[bidx], blk);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_data_block_decrypt(fs, ino, bidx, in.dflags, blk);
            if (rc != DFS_OK)
                return rc;
            dfs_copy((uint8_t *)buf + done, blk + boff, chunk);
        }
        done += chunk;
    }
    if (out_len)
        *out_len = done;
    return DFS_OK;
}

int deltafs_write(deltafs_t *fs, uint32_t ino, uint32_t offset,
                  const void *buf, uint32_t len)
{
    deltafs_inode_t in;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint8_t bitmap[DFS_BLOCK_SIZE];
    uint32_t pos = offset, end;
    int rc;

    if (!fs || !fs->mounted || (!buf && len))
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type != DFS_INODE_FILE)
        return DFS_ERR_ISDIR;
    if (offset > DFS_MAX_FILE_SIZE || len > DFS_MAX_FILE_SIZE - offset)
        return DFS_ERR_NOTSUP;
    if (len == 0)
        return DFS_OK;
    end = offset + len;
    if (end > in.size)
        in.size = end;
    while (pos < end) {
        uint32_t bidx = pos / DFS_BLOCK_SIZE;
        uint32_t boff = pos % DFS_BLOCK_SIZE;
        uint32_t chunk = DFS_BLOCK_SIZE - boff;
        uint32_t old_block = in.blocks[bidx];
        deltafs_txn_t txn;
        uint32_t src = pos - offset;

        if (chunk > end - pos)
            chunk = end - pos;
        rc = dfs_bitmap_load(fs, bitmap);
        if (rc != DFS_OK)
            return rc;
        if (old_block && (fs->flags & DFS_FLAG_COW)) {
            uint32_t new_block;
            rc = dfs_bitmap_alloc(fs, bitmap, &new_block);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_read_block(fs, old_block, blk);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_data_block_decrypt(fs, ino, bidx, in.dflags, blk);
            if (rc != DFS_OK)
                return rc;
            dfs_copy(blk + boff, (const uint8_t *)buf + src, chunk);
            rc = dfs_data_block_encrypt(fs, ino, bidx, in.dflags, blk);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_write_block(fs, new_block, blk);
            if (rc != DFS_OK)
                return rc;
            in.blocks[bidx] = new_block;
            rc = deltafs_txn_begin(fs, &txn);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_txn_add_bitmap(&txn, fs, bitmap);
            if (rc == DFS_OK)
                rc = dfs_txn_add_inode(&txn, fs, ino, &in);
            if (rc == DFS_OK)
                rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
            if (rc != DFS_OK)
                return rc;
            dfs_set_used(bitmap, old_block, 0);
            rc = deltafs_txn_begin(fs, &txn);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_txn_add_bitmap(&txn, fs, bitmap);
            if (rc == DFS_OK)
                rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
            if (rc != DFS_OK)
                return rc;
        } else if (old_block) {
            rc = dfs_read_block(fs, old_block, blk);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_data_block_decrypt(fs, ino, bidx, in.dflags, blk);
            if (rc != DFS_OK)
                return rc;
            dfs_copy(blk + boff, (const uint8_t *)buf + src, chunk);
            rc = dfs_data_block_encrypt(fs, ino, bidx, in.dflags, blk);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_write_block(fs, old_block, blk);
            if (rc != DFS_OK)
                return rc;
            rc = deltafs_txn_begin(fs, &txn);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_txn_add_inode(&txn, fs, ino, &in);
            if (rc == DFS_OK)
                rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
            if (rc != DFS_OK)
                return rc;
        } else {
            uint32_t new_block;
            rc = dfs_bitmap_alloc(fs, bitmap, &new_block);
            if (rc != DFS_OK)
                return rc;
            dfs_zero(blk, sizeof(blk));
            dfs_copy(blk + boff, (const uint8_t *)buf + src, chunk);
            rc = dfs_data_block_encrypt(fs, ino, bidx, in.dflags, blk);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_write_block(fs, new_block, blk);
            if (rc != DFS_OK)
                return rc;
            in.blocks[bidx] = new_block;
            rc = deltafs_txn_begin(fs, &txn);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_txn_add_bitmap(&txn, fs, bitmap);
            if (rc == DFS_OK)
                rc = dfs_txn_add_inode(&txn, fs, ino, &in);
            if (rc == DFS_OK)
                rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
            if (rc != DFS_OK)
                return rc;
        }
        pos += chunk;
    }
    return DFS_OK;
}

int deltafs_create(deltafs_t *fs, uint32_t dir_ino, const char *name,
                   uint16_t type, uint16_t mode, uint32_t *out_ino)
{
    deltafs_inode_t parent, child;
    uint8_t bitmap[DFS_BLOCK_SIZE];
    uint8_t blk[DFS_BLOCK_SIZE];
    uint8_t rec[DFS_INODE_SIZE];
    uint8_t entry[32];
    uint32_t nlen, child_ino = 0, child_blk = 0, child_off = 0;
    uint32_t parent_block = 0, bidx, slot, i;
    uint16_t parent_off = 0;
    int found_empty = 0, parent_new_block = 0, bitmap_changed = 0;
    int rc;

    if (!fs || !fs->mounted || !name || !out_ino ||
        (type != DFS_INODE_FILE && type != DFS_INODE_DIR))
        return DFS_ERR_INVAL;
    nlen = dfs_strlen(name);
    if (nlen == 0)
        return DFS_ERR_INVAL;
    if (nlen > DFS_NAME_MAX)
        return DFS_ERR_NAMETOOLONG;
    for (i = 0; i < nlen; i++)
        if (name[i] == '/')
            return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, dir_ino, &parent);
    if (rc != DFS_OK)
        return rc;
    if (parent.type != DFS_INODE_DIR)
        return DFS_ERR_NOTDIR;
    {
        int found = 0;
        rc = dfs_find_entry(fs, dir_ino, name, 0, 0, 0, &found);
        if (rc != DFS_OK)
            return rc;
        if (found)
            return DFS_ERR_EXIST;
    }
    for (i = 0; i < fs->inode_blocks && !child_ino; i++) {
        uint32_t base = i * DFS_INODES_PER_BLOCK;
        rc = dfs_read_block(fs, fs->inode_start + i, blk);
        if (rc != DFS_OK)
            return rc;
        for (slot = 0; slot < DFS_INODES_PER_BLOCK; slot++) {
            uint32_t ino = base + slot;
            if (ino == 0)
                continue;
            if (rd16(blk + slot * DFS_INODE_SIZE) == DFS_INODE_FREE) {
                child_ino = ino;
                child_blk = fs->inode_start + i;
                child_off = slot * DFS_INODE_SIZE;
                break;
            }
        }
    }
    if (!child_ino)
        return DFS_ERR_NOSPC;
    rc = dfs_bitmap_load(fs, bitmap);
    if (rc != DFS_OK)
        return rc;
    for (bidx = 0; bidx < DFS_DIRECT_BLOCKS; bidx++) {
        uint32_t b = parent.blocks[bidx];
        if (!b) {
            uint32_t nb;
            rc = dfs_bitmap_alloc(fs, bitmap, &nb);
            if (rc != DFS_OK)
                return rc;
            bitmap_changed = 1;
            dfs_zero(blk, sizeof(blk));
            rc = dfs_write_block(fs, nb, blk);
            if (rc != DFS_OK)
                return rc;
            parent.blocks[bidx] = nb;
            parent_new_block = 1;
            parent_block = nb;
            parent_off = 0;
            found_empty = 1;
            break;
        }
        rc = dfs_read_block(fs, b, blk);
        if (rc != DFS_OK)
            return rc;
        for (slot = 0; slot < DFS_BLOCK_SIZE / 32u; slot++) {
            if (rd32(blk + slot * 32u) == 0) {
                parent_block = b;
                parent_off = (uint16_t)(slot * 32u);
                found_empty = 1;
                break;
            }
        }
        if (found_empty)
            break;
    }
    if (!found_empty)
        return DFS_ERR_NOSPC;

    dfs_zero(&child, sizeof(child));
    child.type = type;
    child.nlink = type == DFS_INODE_DIR ? 2u : 1u;
    child.mode = mode;
    if (type == DFS_INODE_DIR) {
        uint32_t db;
        rc = dfs_bitmap_alloc(fs, bitmap, &db);
        if (rc != DFS_OK)
            return rc;
        bitmap_changed = 1;
        dfs_zero(blk, sizeof(blk));
        rc = dfs_write_block(fs, db, blk);
        if (rc != DFS_OK)
            return rc;
        child.blocks[0] = db;
    }
    dfs_encode_inode(rec, &child);
    dfs_fill_entry(entry, child_ino, type, name);
    {
        deltafs_txn_t txn;
        uint8_t child_rec[DFS_INODE_SIZE];
        (void)rec;
        rc = deltafs_txn_begin(fs, &txn);
        if (rc != DFS_OK)
            return rc;
        if (bitmap_changed)
            rc = dfs_txn_add_bitmap(&txn, fs, bitmap);
        if (rc == DFS_OK && parent_new_block)
            rc = dfs_txn_add_inode(&txn, fs, dir_ino, &parent);
        if (rc == DFS_OK) {
            dfs_encode_inode(child_rec, &child);
            rc = deltafs_txn_add_diff(&txn, child_blk, (uint16_t)child_off,
                                      child_rec, (uint16_t)DFS_INODE_SIZE);
        }
        if (rc == DFS_OK)
            rc = deltafs_txn_add_diff(&txn, parent_block, parent_off, entry,
                                      (uint16_t)sizeof(entry));
        if (rc == DFS_OK)
            rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
        if (rc != DFS_OK)
            return rc;
    }
    *out_ino = child_ino;
    return DFS_OK;
}

int deltafs_lookup(deltafs_t *fs, uint32_t dir_ino, const char *name,
                   uint32_t *out_ino)
{
    if (!fs || !fs->mounted || !name || !out_ino)
        return DFS_ERR_INVAL;
    {
        int found = 0;
        uint32_t ino = 0;
        int rc = dfs_find_entry(fs, dir_ino, name, &ino, 0, 0, &found);
        if (rc != DFS_OK)
            return rc;
        if (!found)
            return DFS_ERR_NOTFOUND;
        *out_ino = ino;
        return DFS_OK;
    }
}

int deltafs_lookup_path(deltafs_t *fs, const char *path, uint32_t *out_ino)
{
    uint32_t cur;
    const char *p;

    if (!fs || !fs->mounted || !path || !out_ino)
        return DFS_ERR_INVAL;
    cur = fs->root_ino;
    p = path;
    while (*p == '/')
        p++;
    if (!*p) {
        *out_ino = cur;
        return DFS_OK;
    }
    while (*p) {
        char comp[DFS_NAME_MAX + 1];
        uint32_t len = 0, next = 0;
        int rc;
        while (*p && *p != '/') {
            if (len >= DFS_NAME_MAX)
                return DFS_ERR_NAMETOOLONG;
            comp[len++] = *p++;
        }
        comp[len] = '\0';
        rc = deltafs_lookup(fs, cur, comp, &next);
        if (rc != DFS_OK)
            return rc;
        while (*p == '/')
            p++;
        cur = next;
        if (*p) {
            deltafs_inode_t in;
            rc = dfs_load_inode(fs, cur, &in);
            if (rc != DFS_OK)
                return rc;
            if (in.type != DFS_INODE_DIR)
                return DFS_ERR_NOTDIR;
        }
    }
    *out_ino = cur;
    return DFS_OK;
}

int deltafs_readdir(deltafs_t *fs, uint32_t dir_ino, deltafs_dir_cb cb,
                    void *ctx)
{
    deltafs_inode_t dir;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t bidx;
    int rc;

    if (!fs || !fs->mounted || !cb)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, dir_ino, &dir);
    if (rc != DFS_OK)
        return rc;
    if (dir.type != DFS_INODE_DIR)
        return DFS_ERR_NOTDIR;
    for (bidx = 0; bidx < DFS_DIRECT_BLOCKS; bidx++) {
        uint32_t b = dir.blocks[bidx];
        uint32_t slot;
        if (!b)
            continue;
        rc = dfs_read_block(fs, b, blk);
        if (rc != DFS_OK)
            return rc;
        for (slot = 0; slot < DFS_BLOCK_SIZE / 32u; slot++) {
            uint8_t *rec = blk + slot * 32u;
            char name[DFS_NAME_MAX + 1];
            uint32_t ino = rd32(rec);
            uint32_t j;
            if (ino == 0)
                continue;
            dfs_zero(name, sizeof(name));
            for (j = 0; j < DFS_NAME_MAX && rec[5 + j]; j++)
                name[j] = (char)rec[5 + j];
            cb(name, ino, rec[4], ctx);
        }
    }
    return DFS_OK;
}

/* --- TODO 1.7.3: file operations, ACL, xattr, encryption ---------------- */

void deltafs_set_crypt_key(deltafs_t *fs, const uint8_t key[DFS_CRYPT_KEY_BYTES])
{
    if (!fs || !key)
        return;
    dfs_copy(fs->crypt_key, key, DFS_CRYPT_KEY_BYTES);
    fs->crypt_key_set = 1;
}

void deltafs_clear_crypt_key(deltafs_t *fs)
{
    if (!fs)
        return;
    dfs_zero(fs->crypt_key, DFS_CRYPT_KEY_BYTES);
    fs->crypt_key_set = 0;
}

static int dfs_mem_eq(const uint8_t *a, const uint8_t *b, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static int dfs_store_inode(deltafs_t *fs, uint32_t ino,
                           const deltafs_inode_t *in)
{
    deltafs_txn_t txn;
    int rc = deltafs_txn_begin(fs, &txn);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_txn_add_inode(&txn, fs, ino, in);
    if (rc == DFS_OK)
        rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
    return rc;
}

static deltafs_open_slot_t *dfs_slot_find(deltafs_t *fs, uint32_t ino)
{
    uint32_t i;
    for (i = 0; i < DFS_MAX_OPEN; i++)
        if (fs->open_slots[i].refs > 0 && fs->open_slots[i].ino == ino)
            return &fs->open_slots[i];
    return 0;
}

static deltafs_open_slot_t *dfs_slot_alloc(deltafs_t *fs, uint32_t ino)
{
    uint32_t i;
    for (i = 0; i < DFS_MAX_OPEN; i++) {
        if (fs->open_slots[i].refs == 0) {
            dfs_zero(&fs->open_slots[i], sizeof(fs->open_slots[i]));
            fs->open_slots[i].ino = ino;
            return &fs->open_slots[i];
        }
    }
    return 0;
}

static int dfs_get_parent(const char *path, char *parent, uint32_t pcap,
                          char *name, uint32_t ncap)
{
    uint32_t len, slash, plen, nlen, i;

    if (!path || path[0] != '/')
        return DFS_ERR_INVAL;
    len = dfs_strlen(path);
    while (len > 1 && path[len - 1] == '/')
        len--;
    if (len == 1)
        return DFS_ERR_INVAL;
    slash = len;
    while (slash > 0 && path[slash - 1] != '/')
        slash--;
    nlen = len - slash;
    if (nlen == 0)
        return DFS_ERR_INVAL;
    if (nlen > DFS_NAME_MAX || nlen + 1 > ncap)
        return DFS_ERR_NAMETOOLONG;
    for (i = 0; i < nlen; i++)
        name[i] = path[slash + i];
    name[nlen] = '\0';
    plen = slash - 1u;
    if (plen == 0) {
        if (pcap < 2)
            return DFS_ERR_INVAL;
        parent[0] = '/';
        parent[1] = '\0';
    } else {
        if (plen + 1 > pcap)
            return DFS_ERR_INVAL;
        for (i = 0; i < plen; i++)
            parent[i] = path[i];
        parent[plen] = '\0';
    }
    return DFS_OK;
}

static int dfs_free_inode_storage(deltafs_t *fs, uint32_t ino,
                                  const deltafs_inode_t *in)
{
    uint8_t bitmap[DFS_BLOCK_SIZE];
    deltafs_inode_t zero;
    deltafs_txn_t txn;
    uint32_t i;
    int rc;

    rc = dfs_bitmap_load(fs, bitmap);
    if (rc != DFS_OK)
        return rc;
    for (i = 0; i < DFS_DIRECT_BLOCKS; i++)
        if (in->blocks[i])
            dfs_set_used(bitmap, in->blocks[i], 0);
    if (in->xattr_block)
        dfs_set_used(bitmap, in->xattr_block, 0);
    dfs_zero(&zero, sizeof(zero));
    rc = deltafs_txn_begin(fs, &txn);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_txn_add_bitmap(&txn, fs, bitmap);
    if (rc == DFS_OK)
        rc = dfs_txn_add_inode(&txn, fs, ino, &zero);
    if (rc == DFS_OK)
        rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
    return rc;
}

static void dfs_cleanup_deleted(deltafs_t *fs)
{
    uint32_t ino;
    for (ino = 2; ino < fs->inode_count; ino++) {
        deltafs_inode_t in;
        if (dfs_load_inode(fs, ino, &in) != DFS_OK)
            continue;
        if (in.type != DFS_INODE_FREE && (in.dflags & DFS_DFLAG_DELETED))
            dfs_free_inode_storage(fs, ino, &in);
    }
}

int delta_file_open(deltafs_t *fs, const char *path, uint32_t flags,
                    uint32_t mode, const uint8_t crypt_key[DFS_CRYPT_KEY_BYTES],
                    delta_file_t *f)
{
    char parent[160];
    char name[DFS_NAME_MAX + 1];
    uint32_t dir_ino = 0, ino = 0;
    deltafs_inode_t in;
    deltafs_open_slot_t *slot;
    int found = 0, rc;

    if (!fs || !fs->mounted || !path || !f)
        return DFS_ERR_INVAL;
    dfs_zero(f, sizeof(*f));
    rc = dfs_get_parent(path, parent, sizeof(parent), name, sizeof(name));
    if (rc != DFS_OK)
        return rc;
    rc = deltafs_lookup_path(fs, parent, &dir_ino);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_find_entry(fs, dir_ino, name, &ino, 0, 0, &found);
    if (rc != DFS_OK)
        return rc;
    if (found) {
        if ((flags & DFS_O_CREAT) && (flags & DFS_O_EXCL))
            return DFS_ERR_EXIST;
        rc = dfs_load_inode(fs, ino, &in);
        if (rc != DFS_OK)
            return rc;
        if (in.type != DFS_INODE_FILE)
            return DFS_ERR_ISDIR;
    } else {
        if (!(flags & DFS_O_CREAT))
            return DFS_ERR_NOTFOUND;
        rc = deltafs_create(fs, dir_ino, name, DFS_INODE_FILE,
                            (uint16_t)(mode & 7u), &ino);
        if (rc != DFS_OK)
            return rc;
        rc = dfs_load_inode(fs, ino, &in);
        if (rc != DFS_OK)
            return rc;
    }
    if ((flags & DFS_O_ENCRYPT) || (in.dflags & DFS_DFLAG_ENCRYPTED)) {
        if (crypt_key)
            deltafs_set_crypt_key(fs, crypt_key);
        else if (!fs->crypt_key_set)
            return DFS_ERR_NOKEY;
        if ((flags & DFS_O_ENCRYPT) && !(in.dflags & DFS_DFLAG_ENCRYPTED)) {
            in.dflags |= DFS_DFLAG_ENCRYPTED;
            rc = dfs_store_inode(fs, ino, &in);
            if (rc != DFS_OK)
                return rc;
        }
    }
    if (flags & DFS_O_TRUNC) {
        rc = delta_file_truncate(fs, ino, 0, crypt_key);
        if (rc != DFS_OK)
            return rc;
        rc = dfs_load_inode(fs, ino, &in);
        if (rc != DFS_OK)
            return rc;
    }
    slot = dfs_slot_find(fs, ino);
    if (!slot) {
        slot = dfs_slot_alloc(fs, ino);
        if (!slot)
            return DFS_ERR_NOSPC;
        slot->refs = 0;
    }
    slot->refs++;
    f->fs = fs;
    f->ino = ino;
    f->size = in.size;
    f->flags = (uint16_t)flags;
    f->ref = slot->refs;
    f->open = 1;
    f->del_queued = slot->pending_delete;
    if (fs->crypt_key_set && (in.dflags & DFS_DFLAG_ENCRYPTED)) {
        f->has_key = 1;
        dfs_copy(f->crypt_key, fs->crypt_key, DFS_CRYPT_KEY_BYTES);
    }
    return DFS_OK;
}

int delta_file_read(delta_file_t *f, void *buf, uint32_t len,
                    uint32_t *out_len)
{
    uint32_t got = 0;
    int rc;

    if (!f || !f->open || !f->fs || !f->fs->mounted)
        return DFS_ERR_INVAL;
    if ((f->flags & DFS_O_ACCMODE) == DFS_O_WRONLY)
        return DFS_ERR_INVAL;
    if (out_len)
        *out_len = 0;
    rc = deltafs_read(f->fs, f->ino, f->pos, buf, len, &got);
    if (rc != DFS_OK)
        return rc;
    f->pos += got;
    if (out_len)
        *out_len = got;
    return DFS_OK;
}

int delta_file_write(delta_file_t *f, const void *buf, uint32_t len,
                     uint32_t *out_len)
{
    int rc;

    if (!f || !f->open || !f->fs || !f->fs->mounted)
        return DFS_ERR_INVAL;
    if ((f->flags & DFS_O_ACCMODE) == DFS_O_RDONLY)
        return DFS_ERR_INVAL;
    if (out_len)
        *out_len = 0;
    rc = deltafs_write(f->fs, f->ino, f->pos, buf, len);
    if (rc != DFS_OK)
        return rc;
    f->pos += len;
    if (f->pos > f->size)
        f->size = f->pos;
    if (out_len)
        *out_len = len;
    return DFS_OK;
}

int delta_file_close(delta_file_t *f)
{
    deltafs_open_slot_t *slot;
    deltafs_inode_t in;
    int rc = DFS_OK;

    if (!f || !f->open || !f->fs)
        return DFS_ERR_INVAL;
    slot = dfs_slot_find(f->fs, f->ino);
    if (slot) {
        if (slot->refs > 0)
            slot->refs--;
        if (slot->refs == 0) {
            if (slot->pending_delete) {
                if (dfs_load_inode(f->fs, f->ino, &in) == DFS_OK)
                    rc = dfs_free_inode_storage(f->fs, f->ino, &in);
                slot->pending_delete = 0;
            }
            slot->ino = 0;
        }
    }
    f->open = 0;
    return rc;
}

int delta_file_truncate(deltafs_t *fs, uint32_t ino, uint32_t size,
                        const uint8_t crypt_key[DFS_CRYPT_KEY_BYTES])
{
    deltafs_inode_t in;
    uint8_t bitmap[DFS_BLOCK_SIZE];
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t old_size, need_blocks, i;
    int bitmap_changed = 0;
    int rc;

    if (!fs || !fs->mounted)
        return DFS_ERR_INVAL;
    if (size > DFS_MAX_FILE_SIZE)
        return DFS_ERR_NOTSUP;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type != DFS_INODE_FILE)
        return DFS_ERR_ISDIR;
    if (in.dflags & DFS_DFLAG_ENCRYPTED) {
        if (crypt_key)
            deltafs_set_crypt_key(fs, crypt_key);
        if (!fs->crypt_key_set)
            return DFS_ERR_NOKEY;
    }
    old_size = in.size;
    if (size == old_size)
        return DFS_OK;
    need_blocks = (size + DFS_BLOCK_SIZE - 1u) / DFS_BLOCK_SIZE;
    if (size < old_size) {
        rc = dfs_bitmap_load(fs, bitmap);
        if (rc != DFS_OK)
            return rc;
        for (i = need_blocks; i < DFS_DIRECT_BLOCKS; i++) {
            if (in.blocks[i]) {
                dfs_set_used(bitmap, in.blocks[i], 0);
                in.blocks[i] = 0;
                bitmap_changed = 1;
            }
        }
        if (need_blocks > 0 && (size % DFS_BLOCK_SIZE) != 0) {
            uint32_t bidx = need_blocks - 1u;
            if (in.blocks[bidx]) {
                rc = dfs_read_block(fs, in.blocks[bidx], blk);
                if (rc != DFS_OK)
                    return rc;
                rc = dfs_data_block_decrypt(fs, ino, bidx, in.dflags, blk);
                if (rc != DFS_OK)
                    return rc;
                dfs_zero(blk + (size % DFS_BLOCK_SIZE),
                         DFS_BLOCK_SIZE - (size % DFS_BLOCK_SIZE));
                rc = dfs_data_block_encrypt(fs, ino, bidx, in.dflags, blk);
                if (rc != DFS_OK)
                    return rc;
                rc = dfs_write_block(fs, in.blocks[bidx], blk);
                if (rc != DFS_OK)
                    return rc;
            }
        }
    }
    in.size = size;
    {
        deltafs_txn_t txn;
        rc = deltafs_txn_begin(fs, &txn);
        if (rc != DFS_OK)
            return rc;
        if (bitmap_changed)
            rc = dfs_txn_add_bitmap(&txn, fs, bitmap);
        if (rc == DFS_OK)
            rc = dfs_txn_add_inode(&txn, fs, ino, &in);
        if (rc == DFS_OK)
            rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
    }
    return rc;
}

int delta_file_delete(deltafs_t *fs, const char *path)
{
    char parent[160];
    char name[DFS_NAME_MAX + 1];
    uint32_t dir_ino = 0, ino = 0, eblock = 0;
    uint16_t eoff = 0;
    uint8_t zero32[32];
    deltafs_inode_t in;
    deltafs_open_slot_t *slot;
    deltafs_txn_t txn;
    int found = 0, rc;

    if (!fs || !fs->mounted || !path)
        return DFS_ERR_INVAL;
    rc = dfs_get_parent(path, parent, sizeof(parent), name, sizeof(name));
    if (rc != DFS_OK)
        return rc;
    rc = deltafs_lookup_path(fs, parent, &dir_ino);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_find_entry(fs, dir_ino, name, &ino, &eblock, &eoff, &found);
    if (rc != DFS_OK)
        return rc;
    if (!found)
        return DFS_ERR_NOTFOUND;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type != DFS_INODE_FILE)
        return DFS_ERR_ISDIR;
    dfs_zero(zero32, sizeof(zero32));
    rc = deltafs_txn_begin(fs, &txn);
    if (rc != DFS_OK)
        return rc;
    rc = deltafs_txn_add_diff(&txn, eblock, eoff, zero32,
                              (uint16_t)sizeof(zero32));
    if (rc == DFS_OK)
        rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
    if (rc != DFS_OK)
        return rc;
    slot = dfs_slot_find(fs, ino);
    if (slot && slot->refs > 0) {
        slot->pending_delete = 1;
        if (!(in.dflags & DFS_DFLAG_DELETED)) {
            in.dflags |= DFS_DFLAG_DELETED;
            rc = dfs_store_inode(fs, ino, &in);
            if (rc != DFS_OK)
                return rc;
        }
        return DFS_OK;
    }
    return dfs_free_inode_storage(fs, ino, &in);
}

int delta_file_seek(delta_file_t *f, uint32_t pos)
{
    if (!f || !f->open)
        return DFS_ERR_INVAL;
    f->pos = pos;
    return DFS_OK;
}

uint32_t delta_file_tell(const delta_file_t *f)
{
    return f ? f->pos : 0;
}

/* --- ACL ---------------------------------------------------------------- */

int deltafs_acl_get(deltafs_t *fs, uint32_t ino, uint16_t *acl_out)
{
    deltafs_inode_t in;
    int rc;

    if (!fs || !fs->mounted || !acl_out)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    *acl_out = in.acl;
    return DFS_OK;
}

int deltafs_acl_set(deltafs_t *fs, uint32_t ino, uint16_t acl)
{
    deltafs_inode_t in;
    int rc;

    if (!fs || !fs->mounted)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    in.acl = acl;
    return dfs_store_inode(fs, ino, &in);
}

int deltafs_acl_check(deltafs_t *fs, uint32_t ino, uint32_t uid, uint32_t gid,
                      uint16_t want)
{
    deltafs_inode_t in;
    uint16_t perms;
    int rc;

    if (!fs || !fs->mounted)
        return 0;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return 0;
    if (in.acl & DFS_ACL_PRESENT) {
        uint16_t mask = (uint16_t)((in.acl >> DFS_ACL_MASK_SHIFT) & 7u);
        if (uid == (uint32_t)in.uid) {
            perms = (uint16_t)((in.acl >> DFS_ACL_OWNER_SHIFT) & 7u);
        } else if (gid == (uint32_t)in.gid) {
            perms = (uint16_t)(((in.acl >> DFS_ACL_GROUP_SHIFT) & 7u) & mask);
        } else {
            perms = (uint16_t)(((in.acl >> DFS_ACL_OTHER_SHIFT) & 7u) & mask);
        }
    } else {
        perms = (uint16_t)(in.mode & 7u);
    }
    want &= 7u;
    return (perms & want) == want ? 1 : 0;
}

/* --- xattr -------------------------------------------------------------- */

static void dfs_xattr_init(uint8_t *blk)
{
    dfs_zero(blk, DFS_BLOCK_SIZE);
    wr32(blk, DFS_XATTR_MAGIC);
    wr16(blk + 4, 0);
    wr16(blk + 6, DFS_XATTR_HDR_SIZE);
}

static int dfs_xattr_load(deltafs_t *fs, const deltafs_inode_t *in,
                          uint8_t *blk)
{
    int rc;
    if (!in->xattr_block) {
        dfs_xattr_init(blk);
        return DFS_OK;
    }
    rc = dfs_read_block(fs, in->xattr_block, blk);
    if (rc != DFS_OK)
        return rc;
    if (rd32(blk) != DFS_XATTR_MAGIC)
        return DFS_ERR_CORRUPT;
    return DFS_OK;
}

static int dfs_xattr_find(const uint8_t *blk, const char *name,
                          uint32_t name_len, uint32_t *val_off,
                          uint16_t *val_len)
{
    uint16_t count = rd16(blk + 4);
    uint32_t pos = DFS_XATTR_HDR_SIZE;
    uint16_t i;

    for (i = 0; i < count; i++) {
        uint8_t nl;
        uint16_t vl;
        uint32_t vpos;
        if (pos + 3u > DFS_BLOCK_SIZE)
            return 0;
        nl = blk[pos];
        vl = rd16(blk + pos + 1);
        vpos = pos + 3u + nl;
        if (vpos + vl > DFS_BLOCK_SIZE)
            return 0;
        if (nl == name_len &&
            dfs_mem_eq(blk + pos + 3u, (const uint8_t *)name, name_len)) {
            if (val_off)
                *val_off = vpos;
            if (val_len)
                *val_len = vl;
            return 1;
        }
        pos = vpos + vl;
    }
    return 0;
}

int deltafs_xattr_set(deltafs_t *fs, uint32_t ino, const char *name,
                      const void *value, uint16_t vlen)
{
    deltafs_inode_t in;
    uint8_t oldb[DFS_BLOCK_SIZE];
    uint8_t newb[DFS_BLOCK_SIZE];
    uint32_t nlen, old_used, new_used, pos;
    uint16_t count, new_count, i;
    int rc;

    if (!fs || !fs->mounted || !name || (!value && vlen))
        return DFS_ERR_INVAL;
    nlen = dfs_strlen(name);
    if (nlen == 0 || nlen > DFS_XATTR_NAME_MAX)
        return DFS_ERR_INVAL;
    if (vlen > DFS_XATTR_VALUE_MAX)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type == DFS_INODE_FREE)
        return DFS_ERR_NOTFOUND;
    rc = dfs_xattr_load(fs, &in, oldb);
    if (rc != DFS_OK)
        return rc;
    count = rd16(oldb + 4);
    old_used = rd16(oldb + 6);
    if (old_used < DFS_XATTR_HDR_SIZE || old_used > DFS_BLOCK_SIZE)
        return DFS_ERR_CORRUPT;

    dfs_zero(newb, DFS_BLOCK_SIZE);
    wr32(newb, DFS_XATTR_MAGIC);
    new_used = DFS_XATTR_HDR_SIZE;
    new_count = 0;
    pos = DFS_XATTR_HDR_SIZE;
    for (i = 0; i < count; i++) {
        uint8_t nl;
        uint16_t vl;
        uint32_t vpos, ent_len;
        if (pos + 3u > old_used)
            return DFS_ERR_CORRUPT;
        nl = oldb[pos];
        vl = rd16(oldb + pos + 1);
        vpos = pos + 3u + nl;
        if (vpos + vl > old_used)
            return DFS_ERR_CORRUPT;
        ent_len = 3u + nl + vl;
        if (!(nl == nlen &&
              dfs_mem_eq(oldb + pos + 3u, (const uint8_t *)name, nlen))) {
            if (new_used + ent_len > DFS_BLOCK_SIZE)
                return DFS_ERR_NOSPC;
            dfs_copy(newb + new_used, oldb + pos, ent_len);
            new_used += ent_len;
            new_count++;
        }
        pos = vpos + vl;
    }
    {
        uint32_t ent_len = 3u + nlen + vlen;
        if (new_used + ent_len > DFS_BLOCK_SIZE)
            return DFS_ERR_NOSPC;
        newb[new_used] = (uint8_t)nlen;
        wr16(newb + new_used + 1, vlen);
        dfs_copy(newb + new_used + 3u, name, nlen);
        if (vlen)
            dfs_copy(newb + new_used + 3u + nlen, value, vlen);
        new_used += ent_len;
        new_count++;
    }
    wr16(newb + 4, new_count);
    wr16(newb + 6, (uint16_t)new_used);

    if (!in.xattr_block) {
        uint32_t nb;
        deltafs_txn_t txn;
        rc = dfs_bitmap_load(fs, oldb);
        if (rc != DFS_OK)
            return rc;
        rc = dfs_bitmap_alloc(fs, oldb, &nb);
        if (rc != DFS_OK)
            return rc;
        rc = dfs_write_block(fs, nb, newb);
        if (rc != DFS_OK)
            return rc;
        in.xattr_block = (uint16_t)nb;
        rc = deltafs_txn_begin(fs, &txn);
        if (rc != DFS_OK)
            return rc;
        rc = dfs_txn_add_bitmap(&txn, fs, oldb);
        if (rc == DFS_OK)
            rc = dfs_txn_add_inode(&txn, fs, ino, &in);
        if (rc == DFS_OK)
            rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
        return rc;
    }
    return dfs_write_block(fs, in.xattr_block, newb);
}

int deltafs_xattr_get(deltafs_t *fs, uint32_t ino, const char *name,
                      void *out, uint16_t cap, uint16_t *out_len)
{
    deltafs_inode_t in;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t nlen, val_off = 0;
    uint16_t val_len = 0;
    int rc;

    if (out_len)
        *out_len = 0;
    if (!fs || !fs->mounted || !name)
        return DFS_ERR_INVAL;
    nlen = dfs_strlen(name);
    if (nlen == 0 || nlen > DFS_XATTR_NAME_MAX)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (!in.xattr_block)
        return DFS_ERR_NOTFOUND;
    rc = dfs_xattr_load(fs, &in, blk);
    if (rc != DFS_OK)
        return rc;
    if (!dfs_xattr_find(blk, name, nlen, &val_off, &val_len))
        return DFS_ERR_NOTFOUND;
    if (out && cap) {
        uint16_t n = (val_len < cap) ? val_len : cap;
        dfs_copy(out, blk + val_off, n);
    }
    if (out_len)
        *out_len = val_len;
    return DFS_OK;
}

int deltafs_xattr_remove(deltafs_t *fs, uint32_t ino, const char *name)
{
    deltafs_inode_t in;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t nlen, old_used, pos, new_used;
    uint16_t count, new_count, i;
    int found = 0, rc;

    if (!fs || !fs->mounted || !name)
        return DFS_ERR_INVAL;
    nlen = dfs_strlen(name);
    if (nlen == 0 || nlen > DFS_XATTR_NAME_MAX)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (!in.xattr_block)
        return DFS_ERR_NOTFOUND;
    rc = dfs_xattr_load(fs, &in, blk);
    if (rc != DFS_OK)
        return rc;
    count = rd16(blk + 4);
    old_used = rd16(blk + 6);
    if (old_used < DFS_XATTR_HDR_SIZE || old_used > DFS_BLOCK_SIZE)
        return DFS_ERR_CORRUPT;
    new_used = DFS_XATTR_HDR_SIZE;
    new_count = 0;
    pos = DFS_XATTR_HDR_SIZE;
    for (i = 0; i < count; i++) {
        uint8_t nl;
        uint16_t vl;
        uint32_t vpos, ent_len;
        if (pos + 3u > old_used)
            return DFS_ERR_CORRUPT;
        nl = blk[pos];
        vl = rd16(blk + pos + 1);
        vpos = pos + 3u + nl;
        if (vpos + vl > old_used)
            return DFS_ERR_CORRUPT;
        ent_len = 3u + nl + vl;
        if (nl == nlen &&
            dfs_mem_eq(blk + pos + 3u, (const uint8_t *)name, nlen)) {
            found = 1;
        } else {
            if (new_used != pos)
                dfs_copy(blk + new_used, blk + pos, ent_len);
            new_used += ent_len;
            new_count++;
        }
        pos = vpos + vl;
    }
    if (!found)
        return DFS_ERR_NOTFOUND;
    if (new_count == 0) {
        uint8_t bitmap[DFS_BLOCK_SIZE];
        uint32_t blkno = in.xattr_block;
        deltafs_txn_t txn;
        rc = dfs_bitmap_load(fs, bitmap);
        if (rc != DFS_OK)
            return rc;
        dfs_set_used(bitmap, blkno, 0);
        in.xattr_block = 0;
        rc = deltafs_txn_begin(fs, &txn);
        if (rc != DFS_OK)
            return rc;
        rc = dfs_txn_add_bitmap(&txn, fs, bitmap);
        if (rc == DFS_OK)
            rc = dfs_txn_add_inode(&txn, fs, ino, &in);
        if (rc == DFS_OK)
            rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
        return rc;
    }
    wr16(blk + 4, new_count);
    wr16(blk + 6, (uint16_t)new_used);
    return dfs_write_block(fs, in.xattr_block, blk);
}

int deltafs_xattr_list(deltafs_t *fs, uint32_t ino, deltafs_xattr_cb cb,
                       void *ctx)
{
    deltafs_inode_t in;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint16_t count, i;
    uint32_t pos, used;
    int rc;

    if (!fs || !fs->mounted || !cb)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (!in.xattr_block)
        return DFS_OK;
    rc = dfs_xattr_load(fs, &in, blk);
    if (rc != DFS_OK)
        return rc;
    count = rd16(blk + 4);
    used = rd16(blk + 6);
    if (used < DFS_XATTR_HDR_SIZE || used > DFS_BLOCK_SIZE)
        return DFS_ERR_CORRUPT;
    pos = DFS_XATTR_HDR_SIZE;
    for (i = 0; i < count; i++) {
        uint8_t nl;
        uint16_t vl;
        uint32_t vpos;
        char nm[DFS_XATTR_NAME_MAX + 1];
        if (pos + 3u > used)
            return DFS_ERR_CORRUPT;
        nl = blk[pos];
        vl = rd16(blk + pos + 1);
        vpos = pos + 3u + nl;
        if (nl > DFS_XATTR_NAME_MAX || vpos + vl > used)
            return DFS_ERR_CORRUPT;
        dfs_copy(nm, blk + pos + 3u, nl);
        nm[nl] = '\0';
        cb(nm, vl, ctx);
        pos = vpos + vl;
    }
    return DFS_OK;
}

/* --- TODO 1.7.4: directory operations, cwd, recursive ops ----------------- */

static int dfs_str_eq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static int dfs_valid_dir_name(const char *name)
{
    uint32_t len, i;

    if (!name)
        return DFS_ERR_INVAL;
    len = dfs_strlen(name);
    if (len == 0)
        return DFS_ERR_INVAL;
    if (len > DFS_NAME_MAX)
        return DFS_ERR_NAMETOOLONG;
    if (dfs_str_eq(name, ".") || dfs_str_eq(name, ".."))
        return DFS_ERR_INVAL;
    for (i = 0; i < len; i++)
        if (name[i] == '/')
            return DFS_ERR_INVAL;
    return DFS_OK;
}

static int dfs_load_dir(deltafs_t *fs, uint32_t dir_ino,
                        deltafs_inode_t *out)
{
    int rc = dfs_load_inode(fs, dir_ino, out);
    if (rc != DFS_OK)
        return rc;
    if (out->type == DFS_INODE_FREE)
        return DFS_ERR_NOTFOUND;
    if (out->type != DFS_INODE_DIR)
        return DFS_ERR_NOTDIR;
    return DFS_OK;
}

static int dfs_parent_ino(deltafs_t *fs, uint32_t child, uint32_t *parent_out)
{
    uint32_t ino, bidx, slot;
    uint8_t blk[DFS_BLOCK_SIZE];
    int rc;

    if (!fs || !parent_out)
        return DFS_ERR_INVAL;
    if (child == fs->root_ino) {
        *parent_out = fs->root_ino;
        return DFS_OK;
    }
    for (ino = 1; ino < fs->inode_count; ino++) {
        deltafs_inode_t d;
        if (ino == child)
            continue;
        rc = dfs_load_inode(fs, ino, &d);
        if (rc != DFS_OK || d.type != DFS_INODE_DIR)
            continue;
        for (bidx = 0; bidx < DFS_DIRECT_BLOCKS; bidx++) {
            uint32_t b = d.blocks[bidx];
            if (!b)
                continue;
            rc = dfs_read_block(fs, b, blk);
            if (rc != DFS_OK)
                return rc;
            for (slot = 0; slot < DFS_BLOCK_SIZE / 32u; slot++) {
                const uint8_t *rec = blk + slot * 32u;
                if (rd32(rec) == child && rec[4] == DFS_INODE_DIR) {
                    *parent_out = ino;
                    return DFS_OK;
                }
            }
        }
    }
    return DFS_ERR_NOTFOUND;
}

int deltafs_resolve_path(deltafs_t *fs, const char *path, uint32_t *out_ino)
{
    uint32_t cur;
    const char *p;

    if (!fs || !fs->mounted || !path || !*path || !out_ino)
        return DFS_ERR_INVAL;
    cur = (path[0] == '/') ? fs->root_ino : fs->cwd_ino;
    p = path;
    while (*p) {
        char comp[DFS_NAME_MAX + 1];
        uint32_t len = 0, next = 0;
        int rc;
        while (*p == '/')
            p++;
        if (!*p)
            break;
        while (*p && *p != '/') {
            if (len >= DFS_NAME_MAX)
                return DFS_ERR_NAMETOOLONG;
            comp[len++] = *p++;
        }
        comp[len] = '\0';
        if (dfs_str_eq(comp, "."))
            continue;
        if (dfs_str_eq(comp, "..")) {
            if (cur != fs->root_ino) {
                rc = dfs_parent_ino(fs, cur, &cur);
                if (rc != DFS_OK)
                    return rc;
            }
            continue;
        }
        rc = deltafs_lookup(fs, cur, comp, &next);
        if (rc != DFS_OK)
            return rc;
        cur = next;
        {
            const char *q = p;
            while (*q == '/')
                q++;
            if (*q) {
                deltafs_inode_t in;
                rc = dfs_load_inode(fs, cur, &in);
                if (rc != DFS_OK)
                    return rc;
                if (in.type != DFS_INODE_DIR)
                    return DFS_ERR_NOTDIR;
            }
        }
    }
    *out_ino = cur;
    return DFS_OK;
}

static int dfs_clear_entry(deltafs_t *fs, uint32_t block, uint16_t off)
{
    uint8_t zero[32];
    deltafs_txn_t txn;
    int rc;

    dfs_zero(zero, sizeof(zero));
    rc = deltafs_txn_begin(fs, &txn);
    if (rc != DFS_OK)
        return rc;
    rc = deltafs_txn_add_diff(&txn, block, off, zero,
                              (uint16_t)sizeof(zero));
    if (rc == DFS_OK)
        rc = deltafs_txn_commit(&txn, DFS_TXN_FULL);
    return rc;
}

static void dfs_cwd_repair(deltafs_t *fs)
{
    deltafs_inode_t in;

    if (!fs)
        return;
    if (fs->cwd_ino == 0 ||
        dfs_load_inode(fs, fs->cwd_ino, &in) != DFS_OK ||
        in.type != DFS_INODE_DIR) {
        fs->cwd_ino = fs->root_ino;
        dfs_zero(fs->cwd_path, sizeof(fs->cwd_path));
        fs->cwd_path[0] = '/';
    }
}

int delta_dir_is_empty(deltafs_t *fs, uint32_t dir_ino)
{
    deltafs_inode_t dir;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t bidx, slot;
    int rc;

    if (!fs || !fs->mounted)
        return DFS_ERR_INVAL;
    rc = dfs_load_dir(fs, dir_ino, &dir);
    if (rc != DFS_OK)
        return rc;
    for (bidx = 0; bidx < DFS_DIRECT_BLOCKS; bidx++) {
        uint32_t b = dir.blocks[bidx];
        if (!b)
            continue;
        rc = dfs_read_block(fs, b, blk);
        if (rc != DFS_OK)
            return rc;
        for (slot = 0; slot < DFS_BLOCK_SIZE / 32u; slot++) {
            if (rd32(blk + slot * 32u) != 0)
                return 0;
        }
    }
    return 1;
}

int delta_dir_create(deltafs_t *fs, uint32_t dir_ino, const char *name,
                     uint32_t *out_ino)
{
    int rc;

    if (!fs || !fs->mounted || !out_ino)
        return DFS_ERR_INVAL;
    rc = dfs_valid_dir_name(name);
    if (rc != DFS_OK)
        return rc;
    return deltafs_create(fs, dir_ino, name, DFS_INODE_DIR,
                          (uint16_t)(DFS_MODE_READ | DFS_MODE_WRITE |
                                     DFS_MODE_EXEC), out_ino);
}

int delta_dir_delete(deltafs_t *fs, uint32_t dir_ino, const char *name)
{
    deltafs_inode_t in;
    uint32_t ino = 0, eblock = 0;
    uint16_t eoff = 0;
    int found = 0, empty, rc;

    if (!fs || !fs->mounted)
        return DFS_ERR_INVAL;
    rc = dfs_valid_dir_name(name);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_find_entry(fs, dir_ino, name, &ino, &eblock, &eoff, &found);
    if (rc != DFS_OK)
        return rc;
    if (!found)
        return DFS_ERR_NOTFOUND;
    if (ino == fs->root_ino)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type == DFS_INODE_FREE)
        return DFS_ERR_NOTFOUND;
    if (in.type != DFS_INODE_DIR)
        return DFS_ERR_NOTDIR;
    empty = delta_dir_is_empty(fs, ino);
    if (empty < 0)
        return empty;
    if (!empty)
        return DFS_ERR_NOTEMPTY;
    rc = dfs_clear_entry(fs, eblock, eoff);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_free_inode_storage(fs, ino, &in);
    if (rc == DFS_OK)
        dfs_cwd_repair(fs);
    return rc;
}

int delta_dir_list(deltafs_t *fs, uint32_t dir_ino, delta_dirent_t *out,
                   uint32_t max, uint32_t *count)
{
    deltafs_inode_t dir;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t bidx, slot, total = 0;
    int rc;

    if (!fs || !fs->mounted || !count)
        return DFS_ERR_INVAL;
    if (!out)
        max = 0;
    *count = 0;
    rc = dfs_load_dir(fs, dir_ino, &dir);
    if (rc != DFS_OK)
        return rc;
    for (bidx = 0; bidx < DFS_DIRECT_BLOCKS; bidx++) {
        uint32_t b = dir.blocks[bidx];
        if (!b)
            continue;
        rc = dfs_read_block(fs, b, blk);
        if (rc != DFS_OK)
            return rc;
        for (slot = 0; slot < DFS_BLOCK_SIZE / 32u; slot++) {
            const uint8_t *rec = blk + slot * 32u;
            uint32_t ino = rd32(rec);
            if (ino == 0)
                continue;
            if (total < max) {
                delta_dirent_t *e = &out[total];
                uint32_t j;
                e->ino = ino;
                e->type = rec[4];
                e->pad = 0;
                dfs_zero(e->name, sizeof(e->name));
                for (j = 0; j < DFS_NAME_MAX && rec[5 + j]; j++)
                    e->name[j] = (char)rec[5 + j];
            }
            total++;
        }
    }
    *count = total;
    return DFS_OK;
}

uint32_t delta_dir_cwd(const deltafs_t *fs)
{
    return fs ? fs->cwd_ino : 0;
}

const char *delta_dir_cwd_path(const deltafs_t *fs)
{
    if (!fs || !fs->cwd_path[0])
        return "/";
    return fs->cwd_path;
}

int delta_dir_change(deltafs_t *fs, const char *path)
{
    char comps[DFS_MAX_WALK_DEPTH][DFS_NAME_MAX + 1];
    char out[DFS_PATH_MAX];
    uint32_t depth = 0, ino = 0, olen = 0, i;
    const char *p;
    int rc;

    if (!fs || !fs->mounted || !path || !*path)
        return DFS_ERR_INVAL;
    rc = deltafs_resolve_path(fs, path, &ino);
    if (rc != DFS_OK)
        return rc;
    {
        deltafs_inode_t in;
        rc = dfs_load_inode(fs, ino, &in);
        if (rc != DFS_OK)
            return rc;
        if (in.type == DFS_INODE_FREE)
            return DFS_ERR_NOTFOUND;
        if (in.type != DFS_INODE_DIR)
            return DFS_ERR_NOTDIR;
    }
    dfs_zero(out, sizeof(out));
    if (path[0] != '/') {
        const char *cp = fs->cwd_path[0] ? fs->cwd_path : "/";
        p = cp;
        while (*p) {
            char comp[DFS_NAME_MAX + 1];
            uint32_t len = 0, k;
            while (*p == '/')
                p++;
            if (!*p)
                break;
            while (*p && *p != '/') {
                if (len >= DFS_NAME_MAX)
                    return DFS_ERR_NAMETOOLONG;
                comp[len++] = *p++;
            }
            comp[len] = '\0';
            if (depth >= DFS_MAX_WALK_DEPTH)
                return DFS_ERR_WALK_DEPTH;
            for (k = 0; k < len; k++)
                comps[depth][k] = comp[k];
            comps[depth][len] = '\0';
            depth++;
        }
    }
    p = path;
    while (*p) {
        char comp[DFS_NAME_MAX + 1];
        uint32_t len = 0, k;
        while (*p == '/')
            p++;
        if (!*p)
            break;
        while (*p && *p != '/') {
            if (len >= DFS_NAME_MAX)
                return DFS_ERR_NAMETOOLONG;
            comp[len++] = *p++;
        }
        comp[len] = '\0';
        if (dfs_str_eq(comp, "."))
            continue;
        if (dfs_str_eq(comp, "..")) {
            if (depth > 0)
                depth--;
            continue;
        }
        if (depth >= DFS_MAX_WALK_DEPTH)
            return DFS_ERR_WALK_DEPTH;
        for (k = 0; k < len; k++)
            comps[depth][k] = comp[k];
        comps[depth][len] = '\0';
        depth++;
    }
    if (depth == 0) {
        out[0] = '/';
        out[1] = '\0';
    } else {
        for (i = 0; i < depth; i++) {
            uint32_t k, clen = dfs_strlen(comps[i]);
            if (olen + 1u + clen + 1u > sizeof(out))
                return DFS_ERR_NAMETOOLONG;
            out[olen++] = '/';
            for (k = 0; k < clen; k++)
                out[olen++] = comps[i][k];
        }
        out[olen] = '\0';
    }
    fs->cwd_ino = ino;
    dfs_copy(fs->cwd_path, out, (uint32_t)sizeof(fs->cwd_path));
    return DFS_OK;
}

static int dfs_dir_first_entry(deltafs_t *fs, uint32_t dir_ino,
                               char name[DFS_NAME_MAX + 1],
                               uint32_t *ino_out, uint16_t *type_out,
                               uint32_t *block_out, uint16_t *off_out)
{
    deltafs_inode_t dir;
    uint8_t blk[DFS_BLOCK_SIZE];
    uint32_t bidx, slot;
    int rc;

    rc = dfs_load_dir(fs, dir_ino, &dir);
    if (rc != DFS_OK)
        return rc;
    for (bidx = 0; bidx < DFS_DIRECT_BLOCKS; bidx++) {
        uint32_t b = dir.blocks[bidx];
        if (!b)
            continue;
        rc = dfs_read_block(fs, b, blk);
        if (rc != DFS_OK)
            return rc;
        for (slot = 0; slot < DFS_BLOCK_SIZE / 32u; slot++) {
            const uint8_t *rec = blk + slot * 32u;
            uint32_t ino = rd32(rec);
            uint32_t j;
            if (ino == 0)
                continue;
            dfs_zero(name, DFS_NAME_MAX + 1);
            for (j = 0; j < DFS_NAME_MAX && rec[5 + j]; j++)
                name[j] = (char)rec[5 + j];
            *ino_out = ino;
            *type_out = rec[4];
            *block_out = b;
            *off_out = (uint16_t)(slot * 32u);
            return DFS_OK;
        }
    }
    return DFS_ERR_NOTFOUND;
}

static int dfs_unlink_file_entry(deltafs_t *fs, uint32_t ino,
                                 uint32_t eblock, uint16_t eoff)
{
    deltafs_inode_t in;
    deltafs_open_slot_t *slot;
    int rc;

    rc = dfs_load_inode(fs, ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type == DFS_INODE_FREE)
        return DFS_ERR_NOTFOUND;
    rc = dfs_clear_entry(fs, eblock, eoff);
    if (rc != DFS_OK)
        return rc;
    slot = dfs_slot_find(fs, ino);
    if (slot && slot->refs > 0) {
        slot->pending_delete = 1;
        if (!(in.dflags & DFS_DFLAG_DELETED)) {
            in.dflags |= DFS_DFLAG_DELETED;
            rc = dfs_store_inode(fs, ino, &in);
        }
        return rc;
    }
    return dfs_free_inode_storage(fs, ino, &in);
}

static int dfs_delete_contents(deltafs_t *fs, uint32_t dir_ino, uint32_t depth)
{
    if (depth > DFS_MAX_WALK_DEPTH)
        return DFS_ERR_WALK_DEPTH;
    for (;;) {
        char name[DFS_NAME_MAX + 1];
        uint32_t ino = 0, eblock = 0;
        uint16_t eoff = 0, type = 0;
        deltafs_inode_t in;
        int rc;

        rc = dfs_dir_first_entry(fs, dir_ino, name, &ino, &type,
                                 &eblock, &eoff);
        if (rc == DFS_ERR_NOTFOUND)
            return DFS_OK;
        if (rc != DFS_OK)
            return rc;
        rc = dfs_load_inode(fs, ino, &in);
        if (rc != DFS_OK)
            return rc;
        if (in.type == DFS_INODE_DIR) {
            rc = dfs_delete_contents(fs, ino, depth + 1);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_clear_entry(fs, eblock, eoff);
            if (rc != DFS_OK)
                return rc;
            rc = dfs_free_inode_storage(fs, ino, &in);
            if (rc != DFS_OK)
                return rc;
        } else {
            rc = dfs_unlink_file_entry(fs, ino, eblock, eoff);
            if (rc != DFS_OK)
                return rc;
        }
    }
}

int delta_dir_delete_recursive(deltafs_t *fs, const char *path)
{
    char parent_path[DFS_PATH_MAX];
    char name[DFS_NAME_MAX + 1];
    uint32_t plen, last_slash, nlen, i, prefix_len;
    uint32_t parent_ino = 0, child_ino = 0, eblock = 0;
    uint16_t eoff = 0;
    deltafs_inode_t in;
    int found = 0, rc;

    if (!fs || !fs->mounted || !path || !path[0])
        return DFS_ERR_INVAL;
    plen = dfs_strlen(path);
    while (plen > 1 && path[plen - 1] == '/')
        plen--;
    if (plen == 0 || (plen == 1 && path[0] == '/'))
        return DFS_ERR_INVAL;
    last_slash = plen;
    while (last_slash > 0 && path[last_slash - 1] != '/')
        last_slash--;
    nlen = plen - last_slash;
    if (nlen > DFS_NAME_MAX)
        return DFS_ERR_NAMETOOLONG;
    if (nlen == 0)
        return DFS_ERR_INVAL;
    for (i = 0; i < nlen; i++)
        name[i] = path[last_slash + i];
    name[nlen] = '\0';
    rc = dfs_valid_dir_name(name);
    if (rc != DFS_OK)
        return rc;
    prefix_len = last_slash;
    if (prefix_len <= 1) {
        if (path[0] == '/')
            parent_ino = fs->root_ino;
        else
            parent_ino = fs->cwd_ino;
    } else {
        if (prefix_len + 1 > sizeof(parent_path))
            return DFS_ERR_NAMETOOLONG;
        for (i = 0; i < prefix_len; i++)
            parent_path[i] = path[i];
        parent_path[prefix_len] = '\0';
        rc = deltafs_resolve_path(fs, parent_path, &parent_ino);
        if (rc != DFS_OK)
            return rc;
    }
    rc = dfs_find_entry(fs, parent_ino, name, &child_ino, &eblock, &eoff,
                        &found);
    if (rc != DFS_OK)
        return rc;
    if (!found)
        return DFS_ERR_NOTFOUND;
    if (child_ino == fs->root_ino)
        return DFS_ERR_INVAL;
    rc = dfs_load_inode(fs, child_ino, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type == DFS_INODE_FREE)
        return DFS_ERR_NOTFOUND;
    if (in.type != DFS_INODE_DIR)
        return DFS_ERR_NOTDIR;
    rc = dfs_delete_contents(fs, child_ino, 1);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_clear_entry(fs, eblock, eoff);
    if (rc != DFS_OK)
        return rc;
    rc = dfs_free_inode_storage(fs, child_ino, &in);
    if (rc == DFS_OK)
        dfs_cwd_repair(fs);
    return rc;
}

int delta_dir_create_recursive(deltafs_t *fs, const char *path,
                               uint32_t *out_ino)
{
    uint32_t cur;
    const char *p;
    deltafs_inode_t in;
    int rc;

    if (!fs || !fs->mounted || !path || !path[0])
        return DFS_ERR_INVAL;
    cur = (path[0] == '/') ? fs->root_ino : fs->cwd_ino;
    p = path;
    while (*p) {
        char comp[DFS_NAME_MAX + 1];
        uint32_t len = 0, next = 0;
        rc = DFS_OK;
        while (*p == '/')
            p++;
        if (!*p)
            break;
        while (*p && *p != '/') {
            if (len >= DFS_NAME_MAX)
                return DFS_ERR_NAMETOOLONG;
            comp[len++] = *p++;
        }
        comp[len] = '\0';
        if (dfs_str_eq(comp, "."))
            continue;
        if (dfs_str_eq(comp, "..")) {
            if (cur != fs->root_ino) {
                uint32_t par = 0;
                rc = dfs_parent_ino(fs, cur, &par);
                if (rc != DFS_OK)
                    return rc;
                cur = par;
            }
            continue;
        }
        rc = deltafs_lookup(fs, cur, comp, &next);
        if (rc == DFS_ERR_NOTFOUND) {
            rc = delta_dir_create(fs, cur, comp, &next);
            if (rc != DFS_OK)
                return rc;
        } else if (rc != DFS_OK) {
            return rc;
        } else {
            rc = dfs_load_inode(fs, next, &in);
            if (rc != DFS_OK)
                return rc;
            if (in.type != DFS_INODE_DIR)
                return DFS_ERR_NOTDIR;
        }
        cur = next;
    }
    rc = dfs_load_inode(fs, cur, &in);
    if (rc != DFS_OK)
        return rc;
    if (in.type == DFS_INODE_FREE)
        return DFS_ERR_NOTFOUND;
    if (in.type != DFS_INODE_DIR)
        return DFS_ERR_NOTDIR;
    if (out_ino)
        *out_ino = cur;
    return DFS_OK;
}

int delta_dir_walk(deltafs_t *fs, uint32_t root_ino, delta_dir_visit visit,
                   void *ctx)
{
    typedef struct dfs_walk_frame {
        deltafs_inode_t in;
        uint32_t bidx;
        uint32_t slot;
        uint32_t restore_plen;
    } dfs_walk_frame_t;
    dfs_walk_frame_t frames[DFS_MAX_WALK_DEPTH + 1];
    uint8_t blk[DFS_BLOCK_SIZE];
    char path[DFS_PATH_MAX];
    uint32_t depth = 0, plen = 0;
    int rc;

    if (!fs || !fs->mounted || !visit)
        return DFS_ERR_INVAL;
    rc = dfs_load_dir(fs, root_ino, &frames[0].in);
    if (rc != DFS_OK)
        return rc;
    frames[0].bidx = 0;
    frames[0].slot = 0;
    frames[0].restore_plen = 0;
    path[0] = '\0';

    for (;;) {
        dfs_walk_frame_t *fr = &frames[depth];
        uint32_t b, slot;
        int found_entry = 0;

        if (fr->bidx >= DFS_DIRECT_BLOCKS) {
            if (depth == 0)
                break;
            plen = fr->restore_plen;
            path[plen] = '\0';
            depth--;
            continue;
        }
        b = fr->in.blocks[fr->bidx];
        if (!b) {
            fr->bidx++;
            fr->slot = 0;
            continue;
        }
        rc = dfs_read_block(fs, b, blk);
        if (rc != DFS_OK)
            return rc;
        for (slot = fr->slot; slot < DFS_BLOCK_SIZE / 32u; slot++) {
            const uint8_t *rec = blk + slot * 32u;
            uint32_t eino = rd32(rec);
            if (eino == 0)
                continue;
            {
                char name[DFS_NAME_MAX + 1];
                uint32_t j, nlen = 0, old_plen;
                uint16_t etype = rec[4];
                dfs_zero(name, sizeof(name));
                for (j = 0; j < DFS_NAME_MAX && rec[5 + j]; j++)
                    name[j] = (char)rec[5 + j];
                nlen = j;
                fr->slot = slot + 1;
                found_entry = 1;
                old_plen = plen;
                if (plen + 1u + nlen + 1u > sizeof(path))
                    return DFS_ERR_NAMETOOLONG;
                path[plen++] = '/';
                for (j = 0; j < nlen; j++)
                    path[plen++] = name[j];
                path[plen] = '\0';
                rc = visit(path, eino, etype, depth + 1u, ctx);
                if (rc != 0)
                    return rc;
                if (etype == DFS_INODE_DIR) {
                    if (depth + 1u >= DFS_MAX_WALK_DEPTH + 1u)
                        return DFS_ERR_WALK_DEPTH;
                    depth++;
                    frames[depth].restore_plen = old_plen;
                    frames[depth].bidx = 0;
                    frames[depth].slot = 0;
                    rc = dfs_load_inode(fs, eino, &frames[depth].in);
                    if (rc != DFS_OK)
                        return rc;
                    if (frames[depth].in.type != DFS_INODE_DIR) {
                        plen = old_plen;
                        path[plen] = '\0';
                        depth--;
                    }
                } else {
                    plen = old_plen;
                    path[plen] = '\0';
                }
                break;
            }
        }
        if (!found_entry) {
            fr->bidx++;
            fr->slot = 0;
        }
    }
    return DFS_OK;
}
