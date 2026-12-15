/* Host test for DeltaFS (TODO 1.7.2): superblock, inode table, CoW,
 * journaling/replay and VFS adapter. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "drivers/filesystem/vfs.h"
#include "drivers/filesystem/deltafs_vfs.h"
#include "drivers/filesystem/deltafs_crypt.h"
#include "drivers/filesystem/fs.h"

#define TEST_BLOCKS 256u

static uint8_t image[TEST_BLOCKS * DFS_BLOCK_SIZE];
static uint8_t old_snap[DFS_BLOCK_SIZE];
static unsigned checks, failures;

#define CHECK(cond, ...) do { \
    ++checks; \
    if (!(cond)) { \
        ++failures; \
        fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
    } \
} while (0)

/* Stubs for the legacy fs.c backend referenced by vfs.c; only the
 * DeltaFS backend is exercised in this test. */
int fs_stat_detailed(const char *path, fs_stat_info_t *out)
{
    (void)path; (void)out;
    return 0;
}

int fs_list_dir(const char *path, fs_list_cb cb, void *ctx)
{
    (void)path; (void)cb; (void)ctx;
    return 0;
}

int fs_volume_stat(unsigned drive, unsigned slot, fs_volume_stat_t *out)
{
    (void)drive; (void)slot; (void)out;
    return 0;
}

static int mem_read(void *ctx, uint32_t block, void *buf)
{
    uint8_t *mem = (uint8_t *)ctx;
    if (block >= TEST_BLOCKS || !buf)
        return -1;
    memcpy(buf, mem + (size_t)block * DFS_BLOCK_SIZE, DFS_BLOCK_SIZE);
    return 0;
}

static int mem_write(void *ctx, uint32_t block, const void *buf)
{
    uint8_t *mem = (uint8_t *)ctx;
    if (block >= TEST_BLOCKS || !buf)
        return -1;
    memcpy(mem + (size_t)block * DFS_BLOCK_SIZE, buf, DFS_BLOCK_SIZE);
    return 0;
}

static int mem_sync(void *ctx) { (void)ctx; return 0; }

static void reset_image(void)
{
    memset(image, 0, sizeof(image));
}

static deltafs_bdev_t make_bdev(void)
{
    deltafs_bdev_t b;
    b.ctx = image;
    b.block_count = TEST_BLOCKS;
    b.read = mem_read;
    b.write = mem_write;
    b.sync = mem_sync;
    return b;
}

struct vfs_test_list_state {
    int count;
};

static void vfs_test_list_cb(const object_info_t *o, void *ctx)
{
    struct vfs_test_list_state *s = (struct vfs_test_list_state *)ctx;
    if (!strcmp(o->name, "hello.txt") || !strcmp(o->name, "sub") ||
        !strcmp(o->name, "sparse"))
        s->count++;
}

static void fill_pattern(uint8_t *buf, uint32_t n, uint32_t seed)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        buf[i] = (uint8_t)(seed + i * 7u + (i >> 4));
}

static int test_superblock(void)
{
    deltafs_bdev_t b = make_bdev();
    deltafs_t fs;
    deltafs_inode_t root;
    uint8_t sb_copy[DFS_BLOCK_SIZE];

    reset_image();
    CHECK(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format");
    CHECK(deltafs_probe(&b) == 1, "probe formatted");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount");
    CHECK(fs.total_blocks == TEST_BLOCKS, "total blocks");
    CHECK(fs.flags == DFS_FLAG_COW, "flags");
    CHECK(fs.root_ino == 1, "root ino");
    CHECK(deltafs_get_inode(&fs, 1, &root) == DFS_OK &&
          root.type == DFS_INODE_DIR && root.blocks[0] != 0,
          "root inode directory");
    CHECK(root.mode == (DFS_MODE_READ | DFS_MODE_WRITE | DFS_MODE_EXEC),
          "root mode");

    memcpy(sb_copy, image, sizeof(sb_copy));
    image[0] = 'X';
    CHECK(deltafs_probe(&b) == 0, "probe bad magic");
    {
        deltafs_t bad;
        CHECK(deltafs_mount(&bad, &b) != DFS_OK, "mount bad magic");
    }
    image[0] = 'D';
    image[60] ^= 0xFFu;
    CHECK(deltafs_probe(&b) == 0, "probe bad sb checksum");
    memcpy(image, sb_copy, sizeof(sb_copy));
    CHECK(deltafs_probe(&b) == 1, "probe restored");
    deltafs_unmount(&fs);
    return 0;
}

static void dir_cb(const char *name, uint32_t ino, uint16_t type, void *ctx)
{
    int *seen_mask = (int *)ctx;
    (void)ino;
    if (strcmp(name, "hello.txt") == 0 && type == DFS_INODE_FILE)
        *seen_mask |= 1;
    if (strcmp(name, "sub") == 0 && type == DFS_INODE_DIR)
        *seen_mask |= 2;
    if (strcmp(name, "nested.bin") == 0 && type == DFS_INODE_FILE)
        *seen_mask |= 4;
}

static int test_inodes_and_vfs(void)
{
    deltafs_bdev_t b = make_bdev();
    deltafs_t fs;
    deltafs_inode_t in;
    uint8_t buf[32768];
    uint8_t got[32768];
    uint32_t ino_hello = 0, ino_sub = 0, ino_nested = 0, ino_sparse = 0;
    uint32_t ino_tmp = 0, out_len = 0;
    int seen = 0;

    reset_image();
    CHECK(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format inodes");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount inodes");

    CHECK(deltafs_create(&fs, 1, "hello.txt", DFS_INODE_FILE,
                         DFS_MODE_READ | DFS_MODE_WRITE, &ino_hello) == DFS_OK,
          "create hello.txt");
    CHECK(ino_hello >= 2, "hello ino");
    CHECK(deltafs_create(&fs, 1, "sub", DFS_INODE_DIR,
                         DFS_MODE_READ | DFS_MODE_WRITE | DFS_MODE_EXEC,
                         &ino_sub) == DFS_OK, "create sub");
    CHECK(deltafs_create(&fs, ino_sub, "nested.bin", DFS_INODE_FILE,
                         DFS_MODE_READ, &ino_nested) == DFS_OK,
          "create nested.bin");
    CHECK(deltafs_create(&fs, 1, "hello.txt", DFS_INODE_FILE, 7,
                         &ino_tmp) == DFS_ERR_EXIST, "duplicate create");
    CHECK(deltafs_lookup(&fs, 1, "hello.txt", &ino_tmp) == DFS_OK &&
          ino_tmp == ino_hello, "lookup hello");
    CHECK(deltafs_lookup(&fs, 1, "missing", &ino_tmp) == DFS_ERR_NOTFOUND,
          "lookup missing");
    CHECK(deltafs_lookup_path(&fs, "/sub/nested.bin", &ino_tmp) == DFS_OK &&
          ino_tmp == ino_nested, "lookup_path nested");
    CHECK(deltafs_lookup_path(&fs, "/no/such", &ino_tmp) == DFS_ERR_NOTFOUND,
          "lookup_path missing");
    CHECK(deltafs_get_inode(&fs, ino_hello, &in) == DFS_OK &&
          in.type == DFS_INODE_FILE && in.mode ==
          (DFS_MODE_READ | DFS_MODE_WRITE), "hello inode");
    CHECK(deltafs_get_inode(&fs, ino_sub, &in) == DFS_OK &&
          in.type == DFS_INODE_DIR, "sub inode");

    CHECK(deltafs_readdir(&fs, 1, dir_cb, &seen) == DFS_OK &&
          seen == 3, "readdir root");
    seen = 0;
    CHECK(deltafs_readdir(&fs, ino_sub, dir_cb, &seen) == DFS_OK &&
          seen == 4, "readdir sub");

    fill_pattern(buf, 5000, 5);
    CHECK(deltafs_write(&fs, ino_hello, 0, buf, 5000) == DFS_OK,
          "write 5000");
    CHECK(deltafs_get_inode(&fs, ino_hello, &in) == DFS_OK &&
          in.size == 5000 && in.blocks[0] != 0 && in.blocks[1] != 0 &&
          in.blocks[2] == 0, "inode blocks after 5000");
    memset(got, 0, sizeof(got));
    CHECK(deltafs_read(&fs, ino_hello, 0, got, 5000, &out_len) == DFS_OK &&
          out_len == 5000 && memcmp(got, buf, 5000) == 0, "read 5000");

    fill_pattern(buf, 32768, 99);
    CHECK(deltafs_write(&fs, ino_hello, 0, buf, 32768) == DFS_OK,
          "write 32KiB");
    CHECK(deltafs_read(&fs, ino_hello, 0, got, 32768, &out_len) == DFS_OK &&
          out_len == 32768 && memcmp(got, buf, 32768) == 0, "read 32KiB");
    CHECK(deltafs_get_inode(&fs, ino_hello, &in) == DFS_OK &&
          in.size == 32768 && in.blocks[7] != 0, "8 direct blocks");
    CHECK(deltafs_write(&fs, ino_hello, 32768, buf, 1) != DFS_OK,
          "write beyond direct limit");
    CHECK(deltafs_read(&fs, ino_hello, 32700, got, 100, &out_len) == DFS_OK &&
          out_len == 68 && memcmp(got, buf + 32700, 68) == 0,
          "read near EOF");
    CHECK(deltafs_read(&fs, ino_hello, 32768, got, 10, &out_len) == DFS_OK &&
          out_len == 0, "read EOF");

    CHECK(deltafs_create(&fs, 1, "sparse", DFS_INODE_FILE, 7,
                         &ino_sparse) == DFS_OK, "create sparse");
    CHECK(deltafs_write(&fs, ino_sparse, 8192, "Z", 1) == DFS_OK,
          "sparse write");
    memset(got, 0xAA, 16);
    CHECK(deltafs_read(&fs, ino_sparse, 0, got, 16, &out_len) == DFS_OK &&
          out_len == 16 && got[0] == 0 && got[15] == 0, "sparse zero hole");
    CHECK(deltafs_read(&fs, ino_sparse, 8192, got, 1, &out_len) == DFS_OK &&
          out_len == 1 && got[0] == 'Z', "sparse data");

    /* VFS adapter registered at /mnt. */
    {
        deltafs_vfs_ctx_t vc;
        object_info_t info;
        struct vfs_test_list_state ls = {0};
        vfs_init();
        vc.fs = &fs;
        vc.prefix = "/mnt";
        CHECK(vfs_mount("/mnt", deltafs_vfs_ops(), &vc) == 0, "vfs mount");
        CHECK(vfs_stat("/mnt", &info) == 1 &&
              info.type == OBJ_TYPE_DIRECTORY &&
              (info.flags & VFS_OBJ_FLAG_DIRECTORY) != 0,
              "vfs stat mount root");
        CHECK(vfs_stat("/mnt/hello.txt", &info) == 1 &&
              info.type == OBJ_TYPE_FILE && info.size == 32768 &&
              strcmp(info.name, "hello.txt") == 0 &&
              info.reserved == 0 &&
              (info.permissions & VFS_PERM_READ) != 0 &&
              (info.permissions & VFS_PERM_WRITE) != 0,
              "vfs stat file");
        CHECK(vfs_stat("/mnt/sub/nested.bin", &info) == 1 &&
              info.type == OBJ_TYPE_FILE &&
              (info.permissions & VFS_PERM_WRITE) == 0 &&
              (info.flags & VFS_OBJ_FLAG_READONLY) != 0,
              "vfs stat read-only file");
        CHECK(vfs_get_type("/mnt/missing") == OBJ_TYPE_UNKNOWN,
              "vfs missing");
        CHECK(vfs_list_dir("/mnt", vfs_test_list_cb, &ls) == 1 &&
              ls.count == 3, "vfs list mount root");
        CHECK(vfs_unmount("/mnt") == 0, "vfs unmount");
    }

    CHECK(deltafs_sync(&fs) == DFS_OK, "sync");
    deltafs_unmount(&fs);
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "remount");
    CHECK(deltafs_read(&fs, ino_hello, 0, got, 32768, &out_len) == DFS_OK &&
          out_len == 32768 && memcmp(got, buf, 32768) == 0,
          "persisted after remount");
    deltafs_unmount(&fs);
    return 0;
}

static int test_cow(void)
{
    deltafs_bdev_t b = make_bdev();
    deltafs_t fs;
    deltafs_inode_t in;
    uint32_t ino = 0, old_block, new_block;
    uint8_t buf[DFS_BLOCK_SIZE];
    uint8_t got[DFS_BLOCK_SIZE];
    uint32_t out_len = 0;

    reset_image();
    CHECK(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format cow");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount cow");
    CHECK(deltafs_create(&fs, 1, "cow.bin", DFS_INODE_FILE, 7, &ino) == DFS_OK,
          "create cow.bin");
    memset(buf, 'A', sizeof(buf));
    CHECK(deltafs_write(&fs, ino, 0, buf, sizeof(buf)) == DFS_OK,
          "write A block");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.blocks[0] != 0,
          "get cow inode");
    old_block = in.blocks[0];
    memcpy(old_snap, image + (size_t)old_block * DFS_BLOCK_SIZE,
           DFS_BLOCK_SIZE);
    memset(buf, 'B', 128);
    CHECK(deltafs_write(&fs, ino, 512, buf, 128) == DFS_OK,
          "cow overwrite");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK, "get cow inode 2");
    new_block = in.blocks[0];
    CHECK(new_block != old_block, "cow allocated new block");
    CHECK(memcmp(image + (size_t)old_block * DFS_BLOCK_SIZE, old_snap,
                 DFS_BLOCK_SIZE) == 0, "old block unchanged");
    CHECK(image[(size_t)new_block * DFS_BLOCK_SIZE] == 'A' &&
          image[(size_t)new_block * DFS_BLOCK_SIZE + 512] == 'B',
          "new block contents");
    CHECK(deltafs_read(&fs, ino, 0, got, sizeof(got), &out_len) == DFS_OK &&
          out_len == sizeof(got) && got[0] == 'A' &&
          got[511] == 'A' && got[512] == 'B' && got[639] == 'B' &&
          got[640] == 'A', "read after cow");
    {
        uint8_t *bitmap = image + (size_t)fs.bitmap_start * DFS_BLOCK_SIZE;
        CHECK(((bitmap[old_block >> 3] >> (old_block & 7)) & 1) == 0,
              "old block freed after commit");
        CHECK(((bitmap[new_block >> 3] >> (new_block & 7)) & 1) == 1,
              "new block marked used");
    }

    reset_image();
    CHECK(deltafs_format(&b, 0) == DFS_OK, "format non-cow");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount non-cow");
    CHECK(deltafs_create(&fs, 1, "direct.bin", DFS_INODE_FILE, 7, &ino) ==
          DFS_OK, "create direct.bin");
    memset(buf, 'C', sizeof(buf));
    CHECK(deltafs_write(&fs, ino, 0, buf, sizeof(buf)) == DFS_OK,
          "direct write 1");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK, "direct inode 1");
    old_block = in.blocks[0];
    memset(buf, 'D', 16);
    CHECK(deltafs_write(&fs, ino, 0, buf, 16) == DFS_OK,
          "direct overwrite");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK &&
          in.blocks[0] == old_block, "non-cow keeps block");
    CHECK(image[(size_t)old_block * DFS_BLOCK_SIZE] == 'D',
          "non-cow overwrites in place");
    deltafs_unmount(&fs);
    return 0;
}

static int test_journal(void)
{
    deltafs_bdev_t b = make_bdev();
    deltafs_t fs;
    deltafs_inode_t in;
    uint32_t ino = 0, iblk, ioff;
    uint8_t rec[DFS_INODE_SIZE];
    uint8_t mod[DFS_INODE_SIZE];
    deltafs_txn_t txn;

    reset_image();
    CHECK(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format journal");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount journal");
    CHECK(deltafs_create(&fs, 1, "journal.bin", DFS_INODE_FILE, 7, &ino) ==
          DFS_OK, "create journal.bin");
    CHECK(deltafs_write(&fs, ino, 0, "data", 4) == DFS_OK, "write journal data");
    iblk = fs.inode_start + ino / DFS_INODES_PER_BLOCK;
    ioff = (ino % DFS_INODES_PER_BLOCK) * DFS_INODE_SIZE;
    memcpy(rec, image + (size_t)iblk * DFS_BLOCK_SIZE + ioff, DFS_INODE_SIZE);
    memcpy(mod, rec, DFS_INODE_SIZE);
    mod[24] = 0xAA;
    mod[25] = 0x55; /* uid = 0x55AA */

    /* Prepared but not committed transaction must be ignored on mount. */
    CHECK(deltafs_txn_begin(&fs, &txn) == DFS_OK, "txn prep begin");
    CHECK(deltafs_txn_add_diff(&txn, iblk, (uint16_t)ioff, mod,
                               DFS_INODE_SIZE) == DFS_OK, "txn prep diff");
    CHECK(deltafs_txn_commit(&txn, DFS_TXN_PREPARE) == DFS_OK,
          "txn prepare");
    deltafs_unmount(&fs);
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "remount after prepare");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0,
          "uncommitted txn ignored");

    /* Deferred committed transaction is replayed on next mount. */
    CHECK(deltafs_txn_begin(&fs, &txn) == DFS_OK, "txn defer begin");
    CHECK(deltafs_txn_add_diff(&txn, iblk, (uint16_t)ioff, mod,
                               DFS_INODE_SIZE) == DFS_OK, "txn defer diff");
    CHECK(deltafs_txn_commit(&txn, DFS_TXN_DEFER) == DFS_OK,
          "txn defer commit");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0,
          "deferred not applied before replay");
    deltafs_unmount(&fs);
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "remount replay");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0x55AA,
          "committed txn replayed");
    CHECK(fs.journal_committed == fs.journal_checkpoint &&
          fs.journal_committed > 0, "checkpoint after replay");

    /* Uncommitted txn after a committed one is still ignored. */
    memcpy(mod, rec, DFS_INODE_SIZE);
    mod[24] = 0x34;
    mod[25] = 0x12;
    CHECK(deltafs_txn_begin(&fs, &txn) == DFS_OK &&
          deltafs_txn_add_diff(&txn, iblk, (uint16_t)ioff, mod,
                               DFS_INODE_SIZE) == DFS_OK &&
          deltafs_txn_commit(&txn, DFS_TXN_PREPARE) == DFS_OK,
          "prepare after commit");
    deltafs_unmount(&fs);
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "remount ignore prepare");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0x55AA,
          "second uncommitted ignored");

    /* Sync checkpoints a deferred transaction. */
    memcpy(mod, rec, DFS_INODE_SIZE);
    mod[24] = 0x77;
    mod[25] = 0x77;
    CHECK(deltafs_txn_begin(&fs, &txn) == DFS_OK &&
          deltafs_txn_add_diff(&txn, iblk, (uint16_t)ioff, mod,
                               DFS_INODE_SIZE) == DFS_OK &&
          deltafs_txn_commit(&txn, DFS_TXN_DEFER) == DFS_OK,
          "defer before sync");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0x55AA,
          "defer not visible before sync");
    CHECK(deltafs_sync(&fs) == DFS_OK, "sync");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0x7777,
          "sync applies deferred txn");

    /* Several deferred transactions replay in order. */
    mod[24] = 0x11; mod[25] = 0x11;
    CHECK(deltafs_txn_begin(&fs, &txn) == DFS_OK &&
          deltafs_txn_add_diff(&txn, iblk, (uint16_t)ioff, mod,
                               DFS_INODE_SIZE) == DFS_OK &&
          deltafs_txn_commit(&txn, DFS_TXN_DEFER) == DFS_OK, "defer 1");
    mod[24] = 0x22; mod[25] = 0x22;
    CHECK(deltafs_txn_begin(&fs, &txn) == DFS_OK &&
          deltafs_txn_add_diff(&txn, iblk, (uint16_t)ioff, mod,
                               DFS_INODE_SIZE) == DFS_OK &&
          deltafs_txn_commit(&txn, DFS_TXN_DEFER) == DFS_OK, "defer 2");
    deltafs_unmount(&fs);
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "remount two deferred");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0x2222,
          "two deferred replayed in order");
    deltafs_unmount(&fs);
    return 0;
}

struct xattr_seen {
    int mask;
};

static void xattr_test_cb(const char *name, uint16_t vlen, void *ctx)
{
    struct xattr_seen *s = (struct xattr_seen *)ctx;
    if (strcmp(name, "user.tag1") == 0 && vlen == 3)
        s->mask |= 1;
    if (strcmp(name, "user.tag2") == 0 && vlen == 5)
        s->mask |= 2;
}

static int test_file_ops(void)
{
    deltafs_bdev_t b = make_bdev();
    deltafs_t fs;
    deltafs_inode_t in;
    delta_file_t f;
    uint8_t wbuf[6000];
    uint8_t rbuf[6000];
    uint32_t ino = 0, out_len = 0;

    reset_image();
    CHECK(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format files");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount files");

    fill_pattern(wbuf, 6000, 11);
    CHECK(delta_file_open(&fs, "/file.bin", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "open create file");
    CHECK(f.ino >= 2, "file ino");
    CHECK(delta_file_write(&f, wbuf, 6000, &out_len) == DFS_OK &&
          out_len == 6000, "file write 6000");
    CHECK(delta_file_tell(&f) == 6000, "file tell");
    CHECK(delta_file_seek(&f, 0) == DFS_OK, "file seek");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(delta_file_read(&f, rbuf, 6000, &out_len) == DFS_OK &&
          out_len == 6000 && memcmp(rbuf, wbuf, 6000) == 0, "file read 6000");
    CHECK(delta_file_close(&f) == DFS_OK, "file close");
    CHECK(deltafs_lookup_path(&fs, "/file.bin", &ino) == DFS_OK &&
          ino == f.ino, "lookup file");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.size == 6000 &&
          in.dflags == 0, "file inode size");

    /* Write permission checks. */
    CHECK(delta_file_open(&fs, "/file.bin", DFS_O_RDONLY, 0, NULL, &f) ==
          DFS_OK, "open read-only");
    CHECK(delta_file_write(&f, "x", 1, &out_len) == DFS_ERR_INVAL,
          "write denied on rdonly");
    CHECK(delta_file_close(&f) == DFS_OK, "close rdonly");

    /* Truncate down inside a block: tail must read as zero. */
    CHECK(delta_file_truncate(&fs, ino, 100, NULL) == DFS_OK,
          "truncate down 100");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.size == 100,
          "inode after truncate down");
    CHECK(delta_file_open(&fs, "/file.bin", DFS_O_RDONLY, 0, NULL, &f) ==
          DFS_OK, "open after truncate");
    memset(rbuf, 0xAA, sizeof(rbuf));
    CHECK(delta_file_read(&f, rbuf, 200, &out_len) == DFS_OK &&
          out_len == 100 && memcmp(rbuf, wbuf, 100) == 0, "read truncated");
    CHECK(delta_file_close(&f) == DFS_OK, "close truncated");

    /* Truncate up: extension is a zero-filled hole. */
    CHECK(delta_file_truncate(&fs, ino, 5000, NULL) == DFS_OK,
          "truncate up 5000");
    CHECK(delta_file_open(&fs, "/file.bin", DFS_O_RDONLY, 0, NULL, &f) ==
          DFS_OK, "open after extend");
    memset(rbuf, 0x55, sizeof(rbuf));
    CHECK(delta_file_read(&f, rbuf, 5000, &out_len) == DFS_OK &&
          out_len == 5000 && memcmp(rbuf, wbuf, 100) == 0 &&
          rbuf[100] == 0 && rbuf[4999] == 0, "extend reads zero hole");
    CHECK(delta_file_close(&f) == DFS_OK, "close extended");

    /* Truncate to zero frees blocks. */
    CHECK(delta_file_truncate(&fs, ino, 0, NULL) == DFS_OK,
          "truncate to zero");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.size == 0 &&
          in.blocks[0] == 0, "truncate zero frees block");

    /* Delete a closed file. */
    CHECK(delta_file_open(&fs, "/del.bin", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create del.bin");
    CHECK(delta_file_write(&f, wbuf, 100, &out_len) == DFS_OK,
          "write del.bin");
    CHECK(delta_file_close(&f) == DFS_OK, "close del.bin");
    CHECK(delta_file_delete(&fs, "/del.bin") == DFS_OK, "delete del.bin");
    CHECK(deltafs_lookup_path(&fs, "/del.bin", &ino) == DFS_ERR_NOTFOUND,
          "deleted file lookup");

    /* Delete while open: entry disappears, handle keeps reading, close frees. */
    CHECK(delta_file_open(&fs, "/open.bin", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create open.bin");
    CHECK(delta_file_write(&f, wbuf, 300, &out_len) == DFS_OK,
          "write open.bin");
    CHECK(delta_file_delete(&fs, "/open.bin") == DFS_OK,
          "delete open.bin while open");
    CHECK(deltafs_lookup_path(&fs, "/open.bin", &ino) == DFS_ERR_NOTFOUND,
          "open.bin entry removed");
    CHECK(delta_file_seek(&f, 0) == DFS_OK, "seek open deleted");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(delta_file_read(&f, rbuf, 300, &out_len) == DFS_OK &&
          out_len == 300 && memcmp(rbuf, wbuf, 300) == 0,
          "open handle reads deleted file");
    CHECK(delta_file_close(&f) == DFS_OK, "close deleted open.bin");
    CHECK(deltafs_lookup_path(&fs, "/open.bin", &ino) == DFS_ERR_NOTFOUND,
          "deleted file stays gone after close");

    deltafs_unmount(&fs);
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "remount files");
    CHECK(deltafs_lookup_path(&fs, "/file.bin", &ino) == DFS_OK,
          "file persists");
    deltafs_unmount(&fs);
    return 0;
}

static int test_acl_and_xattr(void)
{
    deltafs_bdev_t b = make_bdev();
    deltafs_t fs;
    deltafs_inode_t in;
    delta_file_t f;
    uint8_t val[16];
    uint16_t vlen = 0, acl = 0;
    uint32_t ino = 0;
    struct xattr_seen seen = {0};

    reset_image();
    CHECK(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format acl/xattr");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount acl/xattr");
    CHECK(delta_file_open(&fs, "/meta.bin", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create meta.bin");
    CHECK(delta_file_close(&f) == DFS_OK, "close meta.bin");
    CHECK(deltafs_lookup_path(&fs, "/meta.bin", &ino) == DFS_OK, "lookup meta");

    /* ACL: owner rwx, group r, other none, mask rwx. */
    {
        uint16_t a = DFS_ACL_MAKE(7, 4, 0, 7);
        CHECK(deltafs_acl_set(&fs, ino, a) == DFS_OK, "acl set");
        CHECK(deltafs_acl_get(&fs, ino, &acl) == DFS_OK && acl == a,
              "acl get");
        CHECK(deltafs_acl_check(&fs, ino, 0, 0, DFS_MODE_READ | DFS_MODE_WRITE | DFS_MODE_EXEC) == 1,
              "acl owner rwx");
        CHECK(deltafs_acl_check(&fs, ino, 0, 0, DFS_MODE_EXEC) == 1,
              "acl owner exec");
        CHECK(deltafs_acl_check(&fs, ino, 1, 0, DFS_MODE_READ) == 1,
              "acl group read allowed");
        CHECK(deltafs_acl_check(&fs, ino, 1, 0, DFS_MODE_WRITE) == 0,
              "acl group write denied");
        CHECK(deltafs_acl_check(&fs, ino, 7, 7, DFS_MODE_READ) == 0,
              "acl other denied");
        /* Mask cuts group permissions. */
        CHECK(deltafs_acl_set(&fs, ino, DFS_ACL_MAKE(7, 4, 0, 0)) == DFS_OK,
              "acl set mask 0");
        CHECK(deltafs_acl_check(&fs, ino, 1, 0, DFS_MODE_READ) == 0,
              "acl mask blocks group");
        /* acl == 0 falls back to classic mode bits. */
        CHECK(deltafs_acl_set(&fs, ino, 0) == DFS_OK, "acl clear");
        CHECK(deltafs_acl_check(&fs, ino, 5, 5, DFS_MODE_READ) == 1,
              "acl fallback mode read");
        CHECK(deltafs_acl_check(&fs, ino, 5, 5,
              DFS_MODE_READ | DFS_MODE_WRITE | DFS_MODE_EXEC) == 1,
              "acl fallback mode rwx");
    }

    /* xattr set/get/list/remove. */
    CHECK(deltafs_xattr_get(&fs, ino, "user.tag1", val, sizeof(val), &vlen) ==
          DFS_ERR_NOTFOUND, "xattr missing");
    CHECK(deltafs_xattr_set(&fs, ino, "user.tag1", "abc", 3) == DFS_OK,
          "xattr set 1");
    CHECK(deltafs_xattr_set(&fs, ino, "user.tag2", "12345", 5) == DFS_OK,
          "xattr set 2");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK &&
          in.xattr_block != 0, "xattr block allocated");
    CHECK(deltafs_xattr_get(&fs, ino, "user.tag1", val, sizeof(val), &vlen) ==
          DFS_OK && vlen == 3 && memcmp(val, "abc", 3) == 0, "xattr get 1");
    CHECK(deltafs_xattr_get(&fs, ino, "user.tag2", val, 2, &vlen) == DFS_OK &&
          vlen == 5 && memcmp(val, "12", 2) == 0, "xattr get capped");
    CHECK(deltafs_xattr_list(&fs, ino, xattr_test_cb, &seen) == DFS_OK &&
          seen.mask == 3, "xattr list");
    CHECK(deltafs_xattr_set(&fs, ino, "user.tag1", "zz", 2) == DFS_OK,
          "xattr replace");
    CHECK(deltafs_xattr_get(&fs, ino, "user.tag1", val, sizeof(val), &vlen) ==
          DFS_OK && vlen == 2 && memcmp(val, "zz", 2) == 0, "xattr replaced");
    CHECK(deltafs_xattr_remove(&fs, ino, "user.tag1") == DFS_OK,
          "xattr remove 1");
    CHECK(deltafs_xattr_get(&fs, ino, "user.tag1", val, sizeof(val), &vlen) ==
          DFS_ERR_NOTFOUND, "xattr removed");
    CHECK(deltafs_xattr_remove(&fs, ino, "user.tag2") == DFS_OK,
          "xattr remove 2");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK &&
          in.xattr_block == 0, "xattr block freed on last remove");
    CHECK(deltafs_xattr_get(&fs, ino, "user.tag2", val, sizeof(val), &vlen) ==
          DFS_ERR_NOTFOUND, "xattr empty after remove");
    deltafs_unmount(&fs);
    return 0;
}

static int test_crypto(void)
{
    deltafs_bdev_t b = make_bdev();
    deltafs_t fs;
    deltafs_inode_t in;
    delta_file_t f;
    uint8_t key[64], wrong_key[64];
    uint8_t wbuf[4096];
    uint8_t rbuf[4096];
    uint8_t kat_in[16] = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,
                          0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
    uint8_t kat_key[32], kat_out[16];
    uint8_t kat_exp[16] = {0x8e,0xa2,0xb7,0xca,0x51,0x67,0x45,0xbf,
                           0xea,0xfc,0x49,0x90,0x4b,0x49,0x60,0x89};
    uint32_t ino = 0, out_len = 0;
    uint32_t i;

    for (i = 0; i < 32; i++)
        kat_key[i] = (uint8_t)i;
    dfs_aes256_block(kat_key, kat_in, kat_out);
    CHECK(memcmp(kat_out, kat_exp, 16) == 0, "AES-256 KAT");

    for (i = 0; i < 64; i++) {
        key[i] = (uint8_t)(i * 3u + 1u);
        wrong_key[i] = (uint8_t)(i * 5u + 9u);
    }

    reset_image();
    CHECK(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format crypto");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount crypto");
    fill_pattern(wbuf, sizeof(wbuf), 77);
    CHECK(delta_file_open(&fs, "/sec.bin",
                          DFS_O_RDWR | DFS_O_CREAT | DFS_O_ENCRYPT, 7,
                          key, &f) == DFS_OK, "create encrypted file");
    CHECK(delta_file_write(&f, wbuf, sizeof(wbuf), &out_len) == DFS_OK &&
          out_len == sizeof(wbuf), "write encrypted");
    CHECK(delta_file_seek(&f, 0) == DFS_OK, "seek encrypted");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(delta_file_read(&f, rbuf, sizeof(rbuf), &out_len) == DFS_OK &&
          out_len == sizeof(rbuf) && memcmp(rbuf, wbuf, sizeof(wbuf)) == 0,
          "read encrypted");
    CHECK(delta_file_close(&f) == DFS_OK, "close encrypted");
    CHECK(deltafs_lookup_path(&fs, "/sec.bin", &ino) == DFS_OK, "lookup sec");
    CHECK(deltafs_get_inode(&fs, ino, &in) == DFS_OK &&
          (in.dflags & DFS_DFLAG_ENCRYPTED) != 0 && in.blocks[0] != 0,
          "inode marked encrypted");
    /* Plaintext must not be present in the raw image block. */
    CHECK(memcmp(image + (size_t)in.blocks[0] * DFS_BLOCK_SIZE, wbuf,
                 sizeof(wbuf)) != 0, "ciphertext differs from plaintext");
    {
        uint32_t j, same = 0;
        const uint8_t *blk = image + (size_t)in.blocks[0] * DFS_BLOCK_SIZE;
        for (j = 0; j < 64; j++)
            if (blk[j] == wbuf[j])
                same++;
        CHECK(same < 64, "ciphertext not plaintext prefix");
    }

    /* Remount clears the in-memory key: open without key fails. */
    deltafs_unmount(&fs);
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "remount crypto");
    CHECK(delta_file_open(&fs, "/sec.bin", DFS_O_RDONLY, 0, NULL, &f) ==
          DFS_ERR_NOKEY, "open encrypted without key");
    /* Wrong key gives garbage, not the plaintext. */
    CHECK(delta_file_open(&fs, "/sec.bin", DFS_O_RDONLY, 0, wrong_key, &f) ==
          DFS_OK, "open with wrong key");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(delta_file_read(&f, rbuf, sizeof(rbuf), &out_len) == DFS_OK &&
          out_len == sizeof(rbuf) && memcmp(rbuf, wbuf, sizeof(wbuf)) != 0,
          "wrong key yields garbage");
    CHECK(delta_file_close(&f) == DFS_OK, "close wrong key");

    /* Correct key still decrypts after remount. */
    CHECK(delta_file_open(&fs, "/sec.bin", DFS_O_RDONLY, 0, key, &f) ==
          DFS_OK, "open with correct key");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(delta_file_read(&f, rbuf, sizeof(rbuf), &out_len) == DFS_OK &&
          out_len == sizeof(rbuf) && memcmp(rbuf, wbuf, sizeof(wbuf)) == 0,
          "correct key decrypts");
    CHECK(delta_file_close(&f) == DFS_OK, "close encrypted final");
    deltafs_unmount(&fs);
    return 0;
}

struct dir_walk_state {
    int count;
    int files;
    int dirs;
    int saw_deep;
    int stop_first;
};

static int dir_walk_cb(const char *path, uint32_t ino, uint16_t type,
                       uint32_t depth, void *ctx)
{
    struct dir_walk_state *s = (struct dir_walk_state *)ctx;
    (void)ino;
    s->count++;
    if (type == DFS_INODE_DIR)
        s->dirs++;
    else
        s->files++;
    if (strcmp(path, "/dir1/sub/deep.txt") == 0 &&
        type == DFS_INODE_FILE && depth == 3)
        s->saw_deep = 1;
    if (strcmp(path, "/r1/r2/r3/keep.bin") == 0 &&
        type == DFS_INODE_FILE && depth == 4)
        s->saw_deep = 1;
    if (s->stop_first)
        return 1;
    return 0;
}

static int test_dir_ops(void)
{
    deltafs_bdev_t b = make_bdev();
    deltafs_t fs;
    delta_file_t f;
    delta_dirent_t ents[16];
    uint8_t wbuf[64], rbuf[64], small[16];
    uint32_t ino = 0, ino_dir1 = 0, ino_sub = 0, ino_r1 = 0, ino_r3 = 0;
    uint32_t ino_x = 0, count = 0, out_len = 0;
    char longname[32];
    struct dir_walk_state ws;
    int i;

    reset_image();
    CHECK(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format dirs");
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "mount dirs");
    CHECK(delta_dir_cwd(&fs) == 1 && strcmp(delta_dir_cwd_path(&fs), "/") == 0,
          "initial cwd is root");

    /* create/duplicate/invalid names */
    CHECK(delta_dir_create(&fs, 1, "dir1", &ino_dir1) == DFS_OK,
          "dir create dir1");
    CHECK(ino_dir1 >= 2, "dir1 ino");
    CHECK(delta_dir_create(&fs, 1, "dir1", &ino) == DFS_ERR_EXIST,
          "dir duplicate");
    CHECK(delta_dir_create(&fs, 1, ".", &ino) == DFS_ERR_INVAL,
          "dir create dot invalid");
    CHECK(delta_dir_create(&fs, 1, "..", &ino) == DFS_ERR_INVAL,
          "dir create dotdot invalid");
    CHECK(delta_dir_create(&fs, 1, "a/b", &ino) == DFS_ERR_INVAL,
          "dir create slash invalid");
    for (i = 0; i < 27; i++)
        longname[i] = 'a';
    longname[27] = '\0';
    CHECK(delta_dir_create(&fs, 1, longname, &ino) == DFS_ERR_NAMETOOLONG,
          "dir create long name");

    /* list root and created directory */
    CHECK(delta_dir_list(&fs, 1, ents, 16, &count) == DFS_OK && count == 1 &&
          ents[0].ino == ino_dir1 && ents[0].type == DFS_INODE_DIR &&
          strcmp(ents[0].name, "dir1") == 0, "list root dir1");
    CHECK(delta_dir_list(&fs, ino_dir1, ents, 16, &count) == DFS_OK &&
          count == 0, "list empty dir1");
    CHECK(delta_dir_is_empty(&fs, ino_dir1) == 1, "dir1 empty");
    CHECK(delta_dir_is_empty(&fs, 1) == 0, "root not empty");

    /* file inside dir1 */
    fill_pattern(wbuf, sizeof(wbuf), 33);
    CHECK(delta_file_open(&fs, "/dir1/f.txt", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create dir1/f.txt");
    CHECK(delta_file_write(&f, wbuf, sizeof(wbuf), &out_len) == DFS_OK &&
          out_len == sizeof(wbuf), "write dir1/f.txt");
    CHECK(delta_file_close(&f) == DFS_OK, "close dir1/f.txt");
    CHECK(delta_dir_list(&fs, ino_dir1, ents, 16, &count) == DFS_OK &&
          count == 1 && ents[0].type == DFS_INODE_FILE &&
          strcmp(ents[0].name, "f.txt") == 0, "list dir1 with file");
    CHECK(delta_dir_delete(&fs, 1, "dir1") == DFS_ERR_NOTEMPTY,
          "delete non-empty dir1 refused");

    /* create/delete empty directory and create dir through file path */
    CHECK(delta_dir_create(&fs, 1, "empty", &ino) == DFS_OK,
          "create empty dir");
    CHECK(delta_dir_is_empty(&fs, ino) == 1, "empty dir is empty");
    CHECK(delta_dir_delete(&fs, 1, "empty") == DFS_OK, "delete empty dir");
    CHECK(deltafs_lookup_path(&fs, "/empty", &ino) == DFS_ERR_NOTFOUND,
          "empty dir removed");
    CHECK(delta_file_open(&fs, "/plain.txt", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create plain.txt");
    CHECK(delta_file_close(&f) == DFS_OK, "close plain.txt");
    CHECK(delta_dir_delete(&fs, 1, "plain.txt") == DFS_ERR_NOTDIR,
          "dir delete on file refused");

    /* cwd and path resolution */
    CHECK(delta_dir_change(&fs, "/dir1") == DFS_OK, "cd /dir1");
    CHECK(delta_dir_cwd(&fs) == ino_dir1 &&
          strcmp(delta_dir_cwd_path(&fs), "/dir1") == 0, "cwd is /dir1");
    CHECK(delta_dir_change(&fs, ".") == DFS_OK &&
          strcmp(delta_dir_cwd_path(&fs), "/dir1") == 0, "cd . stays");
    CHECK(delta_dir_change(&fs, "..") == DFS_OK && delta_dir_cwd(&fs) == 1 &&
          strcmp(delta_dir_cwd_path(&fs), "/") == 0, "cd .. to root");
    CHECK(delta_dir_change(&fs, "/dir1") == DFS_OK, "cd /dir1 again");
    CHECK(delta_dir_create(&fs, ino_dir1, "sub", &ino_sub) == DFS_OK,
          "create dir1/sub");
    CHECK(delta_dir_change(&fs, "sub") == DFS_OK &&
          delta_dir_cwd(&fs) == ino_sub &&
          strcmp(delta_dir_cwd_path(&fs), "/dir1/sub") == 0,
          "cd relative sub");
    CHECK(delta_dir_change(&fs, "..") == DFS_OK &&
          delta_dir_cwd(&fs) == ino_dir1, "cd .. to dir1");
    CHECK(delta_dir_change(&fs, "missing") == DFS_ERR_NOTFOUND,
          "cd missing");
    CHECK(delta_dir_cwd(&fs) == ino_dir1, "failed cd keeps cwd");
    CHECK(delta_dir_change(&fs, "/dir1/f.txt") == DFS_ERR_NOTDIR,
          "cd file refused");
    CHECK(deltafs_resolve_path(&fs, "f.txt", &ino) == DFS_OK &&
          ino != 0, "resolve relative file");
    CHECK(deltafs_resolve_path(&fs, "sub", &ino) == DFS_OK &&
          ino == ino_sub, "resolve relative sub");
    CHECK(deltafs_resolve_path(&fs, "../dir1/sub", &ino) == DFS_OK &&
          ino == ino_sub, "resolve dotdot path");
    CHECK(deltafs_resolve_path(&fs, ".", &ino) == DFS_OK &&
          ino == ino_dir1, "resolve dot");
    CHECK(deltafs_resolve_path(&fs, "/", &ino) == DFS_OK && ino == 1,
          "resolve root");
    CHECK(deltafs_resolve_path(&fs, "nope", &ino) == DFS_ERR_NOTFOUND,
          "resolve missing");
    CHECK(delta_dir_change(&fs, "/") == DFS_OK && delta_dir_cwd(&fs) == 1,
          "cd root");

    /* recursive create */
    CHECK(delta_dir_create_recursive(&fs, "/r1/r2/r3", &ino_r3) == DFS_OK,
          "create recursive /r1/r2/r3");
    CHECK(deltafs_resolve_path(&fs, "/r1", &ino_r1) == DFS_OK &&
          ino_r1 != 0, "resolve /r1");
    CHECK(deltafs_resolve_path(&fs, "/r1/r2/r3", &ino) == DFS_OK &&
          ino == ino_r3, "resolve /r1/r2/r3");
    CHECK(delta_dir_create_recursive(&fs, "/r1/r2/r3", &ino) == DFS_OK &&
          ino == ino_r3, "recursive create existing ok");
    CHECK(delta_dir_change(&fs, "/r1") == DFS_OK, "cd /r1");
    CHECK(delta_dir_create_recursive(&fs, "x/y", &ino_x) == DFS_OK,
          "recursive create relative x/y");
    CHECK(deltafs_resolve_path(&fs, "/r1/x/y", &ino) == DFS_OK &&
          ino == ino_x, "resolve /r1/x/y");
    CHECK(delta_dir_change(&fs, "/dir1") == DFS_OK, "cd dir1 before bad mkdir");
    CHECK(delta_dir_create_recursive(&fs, "f.txt/nested", &ino) ==
          DFS_ERR_NOTDIR, "recursive create through file refused");
    CHECK(deltafs_resolve_path(&fs, "/dir1/f.txt/nested", &ino) ==
          DFS_ERR_NOTDIR, "resolve through file not dir");

    /* file in deep tree for walk + recursive delete with open handle */
    fill_pattern(wbuf, sizeof(wbuf), 44);
    CHECK(delta_file_open(&fs, "/r1/r2/r3/keep.bin",
                          DFS_O_RDWR | DFS_O_CREAT, 7, NULL, &f) == DFS_OK,
          "create keep.bin");
    CHECK(delta_file_write(&f, wbuf, sizeof(wbuf), &out_len) == DFS_OK,
          "write keep.bin");
    CHECK(delta_file_close(&f) == DFS_OK, "close keep.bin");
    fill_pattern(small, sizeof(small), 55);
    CHECK(delta_file_open(&fs, "/dir1/sub/deep.txt",
                          DFS_O_RDWR | DFS_O_CREAT, 7, NULL, &f) == DFS_OK,
          "create sub/deep.txt");
    CHECK(delta_file_write(&f, small, sizeof(small), &out_len) == DFS_OK,
          "write sub/deep.txt");
    CHECK(delta_file_close(&f) == DFS_OK, "close sub/deep.txt");

    /* walk from root */
    memset(&ws, 0, sizeof(ws));
    CHECK(delta_dir_walk(&fs, 1, dir_walk_cb, &ws) == DFS_OK &&
          ws.saw_deep == 1 && ws.count >= 10 && ws.dirs >= 6 &&
          ws.files >= 3, "walk tree");
    ws.count = 0;
    ws.dirs = 0;
    ws.files = 0;
    ws.stop_first = 1;
    CHECK(delta_dir_walk(&fs, 1, dir_walk_cb, &ws) == 1 && ws.count == 1,
          "walk stop on first");

    /* recursive delete with an open file inside */
    CHECK(delta_file_open(&fs, "/r1/r2/r3/keep.bin", DFS_O_RDONLY, 0, NULL,
                          &f) == DFS_OK, "reopen keep.bin");
    CHECK(delta_dir_delete_recursive(&fs, "/r1") == DFS_OK,
          "delete recursive /r1");
    CHECK(deltafs_resolve_path(&fs, "/r1", &ino) == DFS_ERR_NOTFOUND,
          "/r1 gone");
    CHECK(deltafs_resolve_path(&fs, "/r1/r2/r3/keep.bin", &ino) ==
          DFS_ERR_NOTFOUND, "/r1 tree gone");
    CHECK(delta_file_seek(&f, 0) == DFS_OK, "seek open keep.bin");
    memset(rbuf, 0, sizeof(rbuf));
    CHECK(delta_file_read(&f, rbuf, sizeof(wbuf), &out_len) == DFS_OK &&
          out_len == sizeof(wbuf) &&
          memcmp(rbuf, wbuf, sizeof(wbuf)) == 0,
          "read open handle after rm");
    CHECK(delta_file_close(&f) == DFS_OK, "close deleted keep.bin");
    CHECK(delta_dir_delete_recursive(&fs, "/r1") == DFS_ERR_NOTFOUND,
          "delete recursive missing");

    /* relative recursive delete, errors, cwd repair */
    CHECK(delta_dir_delete_recursive(&fs, "/") == DFS_ERR_INVAL,
          "delete recursive root refused");
    CHECK(delta_dir_delete_recursive(&fs, "/plain.txt") == DFS_ERR_NOTDIR,
          "delete recursive on file refused");
    CHECK(delta_dir_change(&fs, "/dir1") == DFS_OK, "cd dir1 for relative rm");
    CHECK(delta_dir_delete_recursive(&fs, "sub") == DFS_OK,
          "delete recursive relative sub");
    CHECK(deltafs_resolve_path(&fs, "/dir1/sub", &ino) == DFS_ERR_NOTFOUND,
          "/dir1/sub gone");
    CHECK(deltafs_resolve_path(&fs, "/dir1", &ino) == DFS_OK,
          "parent dir1 kept");
    CHECK(delta_dir_change(&fs, "/dir1/sub2") == DFS_ERR_NOTFOUND,
          "cd missing sub2");
    CHECK(delta_dir_create_recursive(&fs, "/cwdtest/sub", &ino) == DFS_OK,
          "create /cwdtest/sub");
    CHECK(delta_dir_change(&fs, "/cwdtest/sub") == DFS_OK,
          "cd /cwdtest/sub");
    CHECK(delta_dir_delete_recursive(&fs, "/cwdtest") == DFS_OK,
          "rm /cwdtest while inside");
    CHECK(delta_dir_cwd(&fs) == 1 &&
          strcmp(delta_dir_cwd_path(&fs), "/") == 0,
          "cwd repaired to root after rm");

    /* persistence after remount: dirs survive, cwd resets */
    CHECK(delta_dir_create_recursive(&fs, "/persist/sub", &ino) == DFS_OK,
          "create /persist/sub");
    CHECK(delta_file_open(&fs, "/persist/sub/p.bin",
                          DFS_O_RDWR | DFS_O_CREAT, 7, NULL, &f) == DFS_OK,
          "create persist p.bin");
    CHECK(delta_file_write(&f, wbuf, 8, &out_len) == DFS_OK &&
          delta_file_close(&f) == DFS_OK, "write/close p.bin");
    CHECK(delta_dir_change(&fs, "/persist/sub") == DFS_OK, "cd persist/sub");
    deltafs_unmount(&fs);
    CHECK(deltafs_mount(&fs, &b) == DFS_OK, "remount dirs");
    CHECK(delta_dir_cwd(&fs) == 1 &&
          strcmp(delta_dir_cwd_path(&fs), "/") == 0,
          "cwd resets on remount");
    CHECK(deltafs_resolve_path(&fs, "/persist/sub/p.bin", &ino) == DFS_OK,
          "persist path survives remount");
    CHECK(delta_dir_delete_recursive(&fs, "/persist") == DFS_OK,
          "delete persist tree after remount");
    CHECK(deltafs_resolve_path(&fs, "/persist", &ino) == DFS_ERR_NOTFOUND,
          "persist tree gone");
    deltafs_unmount(&fs);
    return 0;
}

int main(void)
{
    test_superblock();
    test_inodes_and_vfs();
    test_cow();
    test_journal();
    test_file_ops();
    test_acl_and_xattr();
    test_crypto();
    test_dir_ops();
    if (failures) {
        fprintf(stderr, "%u checks, %u failures\n", checks, failures);
        return 1;
    }
    printf("PASS: DeltaFS superblock, inode table, CoW, journaling, VFS adapter, file ops, ACL, xattr, AES-256-XTS, dir ops (%u checks)\n",
           checks);
    return 0;
}
