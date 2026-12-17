/* deltafstest — проверка DeltaFS в 32-битном freestanding окружении
 * (1.7.2 + 1.7.3: файловые операции, ACL, xattr, AES-256-XTS). */

#include "libdelta.h"
#include "drivers/filesystem/deltafs.h"

#define TEST_BLOCKS 128u

static uint8_t image[TEST_BLOCKS * DFS_BLOCK_SIZE];
static uint8_t snap[DFS_BLOCK_SIZE];
static int fails;

static void say(const char *s)
{
    vga_print(s);
    serial_print(s);
}

static void check(int ok, const char *what)
{
    if (!ok) {
        ++fails;
        say("FAIL: ");
        say(what);
        say("\n");
    }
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

static int streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void dir_cb(const char *name, uint32_t ino, uint16_t type, void *ctx)
{
    int *seen = (int *)ctx;
    (void)ino;
    if (type == DFS_INODE_FILE && streq(name, "hello.bin"))
        *seen |= 1;
    if (type == DFS_INODE_DIR && streq(name, "sub"))
        *seen |= 2;
}

static void fill_pat(uint8_t *buf, uint32_t n, uint32_t seed)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        buf[i] = (uint8_t)(seed + i * 7u + (i >> 4));
}

typedef struct xseen {
    int mask;
} xseen_t;

static void xattr_cb(const char *name, uint16_t vlen, void *ctx)
{
    xseen_t *s = (xseen_t *)ctx;
    if (streq(name, "user.a") && vlen == 3)
        s->mask |= 1;
    if (streq(name, "user.b") && vlen == 2)
        s->mask |= 2;
}

static void test_file_ops(deltafs_t *fs)
{
    delta_file_t f;
    deltafs_inode_t in;
    uint8_t wbuf[600];
    uint8_t rbuf[600];
    uint32_t ino = 0, out_len = 0, i;

    fill_pat(wbuf, sizeof(wbuf), 21);
    check(delta_file_open(fs, "/ops.bin", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "open create ops.bin");
    check(delta_file_write(&f, wbuf, sizeof(wbuf), &out_len) == DFS_OK &&
          out_len == sizeof(wbuf), "write ops.bin");
    check(delta_file_seek(&f, 0) == DFS_OK, "seek ops.bin");
    memset(rbuf, 0, sizeof(rbuf));
    check(delta_file_read(&f, rbuf, sizeof(rbuf), &out_len) == DFS_OK &&
          out_len == sizeof(rbuf) &&
          memcmp(rbuf, wbuf, sizeof(wbuf)) == 0, "read ops.bin");
    check(delta_file_close(&f) == DFS_OK, "close ops.bin");
    check(deltafs_lookup_path(fs, "/ops.bin", &ino) == DFS_OK, "lookup ops.bin");

    check(delta_file_truncate(fs, ino, 100, NULL) == DFS_OK,
          "truncate ops.bin 100");
    check(deltafs_get_inode(fs, ino, &in) == DFS_OK && in.size == 100,
          "inode size after truncate");
    check(delta_file_open(fs, "/ops.bin", DFS_O_RDONLY, 0, NULL, &f) == DFS_OK,
          "reopen ops.bin");
    memset(rbuf, 0xAA, sizeof(rbuf));
    check(delta_file_read(&f, rbuf, 200, &out_len) == DFS_OK &&
          out_len == 100 && memcmp(rbuf, wbuf, 100) == 0,
          "read truncated ops.bin");
    check(delta_file_close(&f) == DFS_OK, "close ops.bin 2");
    check(delta_file_truncate(fs, ino, 0, NULL) == DFS_OK,
          "truncate ops.bin 0");
    check(deltafs_get_inode(fs, ino, &in) == DFS_OK && in.size == 0 &&
          in.blocks[0] == 0, "truncate zero frees block");

    /* delete closed file */
    check(delta_file_open(fs, "/gone.bin", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create gone.bin");
    check(delta_file_write(&f, wbuf, 64, &out_len) == DFS_OK,
          "write gone.bin");
    check(delta_file_close(&f) == DFS_OK, "close gone.bin");
    check(delta_file_delete(fs, "/gone.bin") == DFS_OK, "delete gone.bin");
    check(deltafs_lookup_path(fs, "/gone.bin", &ino) == DFS_ERR_NOTFOUND,
          "gone.bin removed");

    /* delete while open: handle still reads, close frees */
    check(delta_file_open(fs, "/open.bin", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create open.bin");
    check(delta_file_write(&f, wbuf, 128, &out_len) == DFS_OK,
          "write open.bin");
    check(delta_file_delete(fs, "/open.bin") == DFS_OK,
          "delete open.bin while open");
    check(deltafs_lookup_path(fs, "/open.bin", &ino) == DFS_ERR_NOTFOUND,
          "open.bin entry removed");
    check(delta_file_seek(&f, 0) == DFS_OK, "seek open.bin");
    memset(rbuf, 0, sizeof(rbuf));
    check(delta_file_read(&f, rbuf, 128, &out_len) == DFS_OK &&
          out_len == 128 && memcmp(rbuf, wbuf, 128) == 0,
          "open handle reads deleted open.bin");
    check(delta_file_close(&f) == DFS_OK, "close open.bin");
    (void)i;
}

static void test_acl_xattr(deltafs_t *fs)
{
    delta_file_t f;
    deltafs_inode_t in;
    uint8_t val[16];
    uint16_t vlen = 0, acl = 0;
    uint32_t ino = 0;
    xseen_t seen;

    check(delta_file_open(fs, "/meta.bin", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create meta.bin");
    check(delta_file_close(&f) == DFS_OK, "close meta.bin");
    check(deltafs_lookup_path(fs, "/meta.bin", &ino) == DFS_OK, "lookup meta.bin");

    {
        uint16_t a = DFS_ACL_MAKE(7, 4, 0, 7);
        check(deltafs_acl_set(fs, ino, a) == DFS_OK, "acl set");
        check(deltafs_acl_get(fs, ino, &acl) == DFS_OK && acl == a,
              "acl get");
        check(deltafs_acl_check(fs, ino, 0, 0,
              DFS_MODE_READ | DFS_MODE_WRITE | DFS_MODE_EXEC) == 1,
              "acl owner rwx");
        check(deltafs_acl_check(fs, ino, 1, 0, DFS_MODE_READ) == 1,
              "acl group read");
        check(deltafs_acl_check(fs, ino, 1, 0, DFS_MODE_WRITE) == 0,
              "acl group write denied");
        check(deltafs_acl_check(fs, ino, 7, 7, DFS_MODE_READ) == 0,
              "acl other denied");
        check(deltafs_acl_set(fs, ino, 0) == DFS_OK, "acl clear");
        check(deltafs_acl_check(fs, ino, 5, 5, DFS_MODE_READ) == 1,
              "acl fallback mode read");
    }

    check(deltafs_xattr_set(fs, ino, "user.a", "abc", 3) == DFS_OK,
          "xattr set a");
    check(deltafs_xattr_set(fs, ino, "user.b", "ok", 2) == DFS_OK,
          "xattr set b");
    check(deltafs_get_inode(fs, ino, &in) == DFS_OK &&
          in.xattr_block != 0, "xattr block allocated");
    check(deltafs_xattr_get(fs, ino, "user.a", val, sizeof(val), &vlen) ==
          DFS_OK && vlen == 3 && memcmp(val, "abc", 3) == 0, "xattr get a");
    seen.mask = 0;
    check(deltafs_xattr_list(fs, ino, xattr_cb, &seen) == DFS_OK &&
          seen.mask == 3, "xattr list");
    check(deltafs_xattr_set(fs, ino, "user.a", "zz", 2) == DFS_OK,
          "xattr replace a");
    check(deltafs_xattr_get(fs, ino, "user.a", val, sizeof(val), &vlen) ==
          DFS_OK && vlen == 2 && memcmp(val, "zz", 2) == 0,
          "xattr a replaced");
    check(deltafs_xattr_remove(fs, ino, "user.a") == DFS_OK, "xattr remove a");
    check(deltafs_xattr_remove(fs, ino, "user.b") == DFS_OK, "xattr remove b");
    check(deltafs_get_inode(fs, ino, &in) == DFS_OK &&
          in.xattr_block == 0, "xattr block freed");
}

static void test_crypto(deltafs_t *fs, deltafs_bdev_t *b)
{
    delta_file_t f;
    deltafs_inode_t in;
    uint8_t key[64], wrong[64];
    uint8_t wbuf[512], rbuf[512];
    uint32_t ino = 0, out_len = 0, i;
    uint32_t same_prefix = 0;

    for (i = 0; i < 64; i++) {
        key[i] = (uint8_t)(i * 3u + 1u);
        wrong[i] = (uint8_t)(i * 5u + 9u);
    }
    fill_pat(wbuf, sizeof(wbuf), 55);

    check(delta_file_open(fs, "/sec.bin",
                          DFS_O_RDWR | DFS_O_CREAT | DFS_O_ENCRYPT, 7,
                          key, &f) == DFS_OK, "create encrypted sec.bin");
    check(delta_file_write(&f, wbuf, sizeof(wbuf), &out_len) == DFS_OK &&
          out_len == sizeof(wbuf), "write encrypted");
    check(delta_file_seek(&f, 0) == DFS_OK, "seek encrypted");
    memset(rbuf, 0, sizeof(rbuf));
    check(delta_file_read(&f, rbuf, sizeof(rbuf), &out_len) == DFS_OK &&
          out_len == sizeof(rbuf) &&
          memcmp(rbuf, wbuf, sizeof(wbuf)) == 0, "read encrypted");
    check(delta_file_close(&f) == DFS_OK, "close encrypted");
    check(deltafs_lookup_path(fs, "/sec.bin", &ino) == DFS_OK, "lookup sec.bin");
    check(deltafs_get_inode(fs, ino, &in) == DFS_OK &&
          (in.dflags & DFS_DFLAG_ENCRYPTED) != 0 && in.blocks[0] != 0,
          "inode encrypted flag");
    for (i = 0; i < 64; i++)
        if (image[(size_t)in.blocks[0] * DFS_BLOCK_SIZE + i] == wbuf[i])
            same_prefix++;
    check(same_prefix < 64, "ciphertext differs from plaintext");

    deltafs_unmount(fs);
    check(deltafs_mount(fs, b) == DFS_OK, "remount crypto");
    check(delta_file_open(fs, "/sec.bin", DFS_O_RDONLY, 0, NULL, &f) ==
          DFS_ERR_NOKEY, "encrypted without key");
    check(delta_file_open(fs, "/sec.bin", DFS_O_RDONLY, 0, wrong, &f) ==
          DFS_OK, "encrypted wrong key open");
    memset(rbuf, 0, sizeof(rbuf));
    check(delta_file_read(&f, rbuf, sizeof(rbuf), &out_len) == DFS_OK &&
          out_len == sizeof(rbuf) &&
          memcmp(rbuf, wbuf, sizeof(wbuf)) != 0, "wrong key garbage");
    check(delta_file_close(&f) == DFS_OK, "close wrong key");
    check(delta_file_open(fs, "/sec.bin", DFS_O_RDONLY, 0, key, &f) ==
          DFS_OK, "encrypted correct key open");
    memset(rbuf, 0, sizeof(rbuf));
    check(delta_file_read(&f, rbuf, sizeof(rbuf), &out_len) == DFS_OK &&
          out_len == sizeof(rbuf) &&
          memcmp(rbuf, wbuf, sizeof(wbuf)) == 0, "correct key decrypts");
    check(delta_file_close(&f) == DFS_OK, "close encrypted final");
}

typedef struct qwalk {
    int count;
    int saw_r2;
    int saw_file;
} qwalk_t;

static int qwalk_cb(const char *path, uint32_t ino, uint16_t type,
                    uint32_t depth, void *ctx)
{
    qwalk_t *s = (qwalk_t *)ctx;
    (void)ino;
    s->count++;
    if (streq(path, "/qdir/r1/r2") && type == DFS_INODE_DIR && depth == 3)
        s->saw_r2 = 1;
    if (streq(path, "/qdir/a.txt") && type == DFS_INODE_FILE && depth == 2)
        s->saw_file = 1;
    return 0;
}

static void test_dir_ops(deltafs_t *fs, deltafs_bdev_t *b)
{
    delta_file_t f;
    delta_dirent_t ents[8];
    uint8_t wbuf[32], rbuf[32];
    uint32_t ino = 0, ino_q = 0, ino_r2 = 0, count = 0, out_len = 0;
    qwalk_t ws;
    char longname[32];
    uint32_t i;

    check(delta_dir_cwd(fs) == 1 && streq(delta_dir_cwd_path(fs), "/"),
          "initial cwd root");
    check(delta_dir_create(fs, 1, "qdir", &ino_q) == DFS_OK, "dir create qdir");
    check(delta_dir_create(fs, 1, "qdir", &ino) == DFS_ERR_EXIST,
          "dir duplicate");
    check(delta_dir_create(fs, 1, ".", &ino) == DFS_ERR_INVAL,
          "dir dot invalid");
    for (i = 0; i < 27; i++)
        longname[i] = 'b';
    longname[27] = '\0';
    check(delta_dir_create(fs, 1, longname, &ino) == DFS_ERR_NAMETOOLONG,
          "dir long name invalid");
    check(delta_dir_is_empty(fs, ino_q) == 1, "qdir empty");

    for (i = 0; i < sizeof(wbuf); i++)
        wbuf[i] = (uint8_t)(i * 5u + 2u);
    check(delta_file_open(fs, "/qdir/a.txt", DFS_O_RDWR | DFS_O_CREAT, 7,
                          NULL, &f) == DFS_OK, "create qdir/a.txt");
    check(delta_file_write(&f, wbuf, sizeof(wbuf), &out_len) == DFS_OK,
          "write qdir/a.txt");
    check(delta_file_close(&f) == DFS_OK, "close qdir/a.txt");
    check(delta_dir_list(fs, ino_q, ents, 8, &count) == DFS_OK && count == 1 &&
          ents[0].type == DFS_INODE_FILE && streq(ents[0].name, "a.txt"),
          "list qdir");
    check(delta_dir_is_empty(fs, ino_q) == 0, "qdir not empty");

    check(delta_dir_create(fs, ino_q, "empty", &ino) == DFS_OK,
          "create qdir/empty");
    check(delta_dir_is_empty(fs, ino) == 1, "empty is empty");
    check(delta_dir_delete(fs, ino_q, "empty") == DFS_OK, "delete empty dir");
    check(delta_dir_delete(fs, 1, "qdir") == DFS_ERR_NOTEMPTY,
          "delete non-empty qdir refused");

    check(delta_dir_change(fs, "/qdir") == DFS_OK &&
          delta_dir_cwd(fs) == ino_q &&
          streq(delta_dir_cwd_path(fs), "/qdir"), "cd qdir");
    check(delta_dir_change(fs, ".") == DFS_OK, "cd dot");
    check(delta_dir_change(fs, "..") == DFS_OK && delta_dir_cwd(fs) == 1,
          "cd dotdot");
    check(delta_dir_change(fs, "qdir") == DFS_OK &&
          delta_dir_cwd(fs) == ino_q, "cd relative qdir");
    check(delta_dir_delete(fs, ino_q, "a.txt") == DFS_ERR_NOTDIR,
          "dir delete on file refused");

    check(delta_dir_create_recursive(fs, "/qdir/r1/r2", &ino_r2) == DFS_OK,
          "recursive create r1/r2");
    check(delta_dir_change(fs, "..") == DFS_OK && delta_dir_cwd(fs) == 1,
          "cd root before walk");
    ws.count = 0;
    ws.saw_r2 = 0;
    ws.saw_file = 0;
    check(delta_dir_walk(fs, 1, qwalk_cb, &ws) == DFS_OK &&
          ws.saw_r2 == 1 && ws.saw_file == 1 && ws.count >= 5, "dir walk");

    check(delta_dir_change(fs, "/qdir/r1/r2") == DFS_OK, "cd qdir/r1/r2");
    check(delta_file_open(fs, "/qdir/r1/r2/keep.bin",
                          DFS_O_RDWR | DFS_O_CREAT, 7, NULL, &f) == DFS_OK,
          "create keep.bin");
    check(delta_file_write(&f, wbuf, 16, &out_len) == DFS_OK,
          "write keep.bin");
    check(delta_dir_change(fs, "/qdir") == DFS_OK, "cd qdir");
    check(delta_dir_delete_recursive(fs, "r1") == DFS_OK,
          "recursive delete r1");
    check(deltafs_resolve_path(fs, "/qdir/r1", &ino) == DFS_ERR_NOTFOUND,
          "r1 removed");
    check(delta_file_seek(&f, 0) == DFS_OK, "seek open keep.bin");
    memset(rbuf, 0, sizeof(rbuf));
    check(delta_file_read(&f, rbuf, 16, &out_len) == DFS_OK &&
          out_len == 16 && memcmp(rbuf, wbuf, 16) == 0,
          "open handle reads after rm");
    check(delta_file_close(&f) == DFS_OK, "close deleted keep.bin");

    check(delta_dir_change(fs, "/") == DFS_OK, "cd root");
    check(delta_dir_delete_recursive(fs, "/qdir") == DFS_OK,
          "recursive delete qdir");
    check(deltafs_resolve_path(fs, "/qdir", &ino) == DFS_ERR_NOTFOUND,
          "qdir removed");
    check(delta_dir_delete_recursive(fs, "/") == DFS_ERR_INVAL,
          "delete root refused");

    check(delta_dir_create_recursive(fs, "/cd/sub", &ino) == DFS_OK,
          "create /cd/sub");
    check(delta_dir_change(fs, "/cd/sub") == DFS_OK, "cd /cd/sub");
    check(delta_dir_delete_recursive(fs, "/cd") == DFS_OK, "rm /cd inside");
    check(delta_dir_cwd(fs) == 1 &&
          streq(delta_dir_cwd_path(fs), "/"), "cwd repaired");

    check(delta_dir_create_recursive(fs, "/pdir/sub", &ino) == DFS_OK,
          "create /pdir/sub");
    deltafs_unmount(fs);
    check(deltafs_mount(fs, b) == DFS_OK, "remount dirs");
    check(delta_dir_cwd(fs) == 1 && streq(delta_dir_cwd_path(fs), "/"),
          "cwd reset after remount");
    check(deltafs_resolve_path(fs, "/pdir/sub", &ino) == DFS_OK,
          "dir survives remount");
    check(delta_dir_delete_recursive(fs, "/pdir") == DFS_OK,
          "delete pdir after remount");
    check(deltafs_resolve_path(fs, "/pdir", &ino) == DFS_ERR_NOTFOUND,
          "pdir gone");
}

int delta_main(unsigned drive)
{
    deltafs_bdev_t b;
    deltafs_t fs;
    deltafs_inode_t in;
    uint8_t buf[5000];
    uint8_t got[5000];
    uint8_t seed[16];
    uint32_t i, ino = 0, ino_sub = 0, ino_nested = 0, out_len = 0;
    uint32_t old_block, new_block, iblock, ioff, seen = 0;
    int ok;

    (void)drive;
    memset(image, 0, sizeof(image));
    b.ctx = image;
    b.block_count = TEST_BLOCKS;
    b.read = mem_read;
    b.write = mem_write;
    b.sync = mem_sync;

    check(deltafs_format(&b, DFS_FLAG_COW) == DFS_OK, "format");
    check(deltafs_probe(&b) == 1, "probe");
    check(deltafs_mount(&fs, &b) == DFS_OK, "mount");
    ok = deltafs_create(&fs, 1, "hello.bin", DFS_INODE_FILE, 7, &ino) == DFS_OK;
    check(ok, "create hello.bin");
    ok = deltafs_create(&fs, 1, "sub", DFS_INODE_DIR, 7, &ino_sub) == DFS_OK;
    check(ok, "create sub");
    ok = deltafs_create(&fs, ino_sub, "nested", DFS_INODE_FILE, 4,
                        &ino_nested) == DFS_OK;
    check(ok, "create nested");
    check(deltafs_lookup_path(&fs, "/sub/nested", &i) == DFS_OK &&
          i == ino_nested, "lookup path");
    check(deltafs_readdir(&fs, 1, dir_cb, &seen) == DFS_OK && seen == 3,
          "readdir");

    for (i = 0; i < sizeof(buf); i++)
        buf[i] = (uint8_t)(i * 7u + 3u);
    check(deltafs_write(&fs, ino, 0, buf, sizeof(buf)) == DFS_OK, "write 5000");
    check(deltafs_read(&fs, ino, 0, got, sizeof(got), &out_len) == DFS_OK &&
          out_len == sizeof(got) && memcmp(buf, got, sizeof(got)) == 0,
          "read 5000");
    check(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.blocks[0] != 0 &&
          in.blocks[1] != 0 && in.blocks[2] == 0, "inode direct blocks");
    old_block = in.blocks[0];
    memcpy(snap, image + (size_t)old_block * DFS_BLOCK_SIZE, DFS_BLOCK_SIZE);
    memset(seed, 'Z', sizeof(seed));
    check(deltafs_write(&fs, ino, 512, seed, sizeof(seed)) == DFS_OK,
          "cow overwrite");
    check(deltafs_get_inode(&fs, ino, &in) == DFS_OK, "inode after cow");
    new_block = in.blocks[0];
    check(new_block != old_block, "cow new block");
    check(memcmp(snap, image + (size_t)old_block * DFS_BLOCK_SIZE,
                 DFS_BLOCK_SIZE) == 0, "old block unchanged");
    check(deltafs_read(&fs, ino, 512, got, sizeof(seed), &out_len) == DFS_OK &&
          out_len == sizeof(seed) && memcmp(got, seed, sizeof(seed)) == 0,
          "read after cow");

    iblock = fs.inode_start + ino / DFS_INODES_PER_BLOCK;
    ioff = (ino % DFS_INODES_PER_BLOCK) * DFS_INODE_SIZE;
    {
        deltafs_txn_t txn;
        uint8_t mod[DFS_INODE_SIZE];
        memcpy(mod, image + (size_t)iblock * DFS_BLOCK_SIZE + ioff,
               DFS_INODE_SIZE);
        mod[24] = 0x34;
        mod[25] = 0x12;
        check(deltafs_txn_begin(&fs, &txn) == DFS_OK &&
              deltafs_txn_add_diff(&txn, iblock, (uint16_t)ioff, mod,
                                   DFS_INODE_SIZE) == DFS_OK &&
              deltafs_txn_commit(&txn, DFS_TXN_PREPARE) == DFS_OK,
              "journal prepare");
    }
    deltafs_unmount(&fs);
    check(deltafs_mount(&fs, &b) == DFS_OK, "remount ignore prepare");
    check(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0,
          "prepare ignored");
    {
        deltafs_txn_t txn;
        uint8_t mod[DFS_INODE_SIZE];
        memcpy(mod, image + (size_t)iblock * DFS_BLOCK_SIZE + ioff,
               DFS_INODE_SIZE);
        mod[24] = 0x34;
        mod[25] = 0x12;
        check(deltafs_txn_begin(&fs, &txn) == DFS_OK &&
              deltafs_txn_add_diff(&txn, iblock, (uint16_t)ioff, mod,
                                   DFS_INODE_SIZE) == DFS_OK &&
              deltafs_txn_commit(&txn, DFS_TXN_DEFER) == DFS_OK,
              "journal defer");
    }
    deltafs_unmount(&fs);
    check(deltafs_mount(&fs, &b) == DFS_OK, "remount replay");
    check(deltafs_get_inode(&fs, ino, &in) == DFS_OK && in.uid == 0x1234,
          "journal replay applied");
    check(deltafs_sync(&fs) == DFS_OK, "sync");

    test_file_ops(&fs);
    test_acl_xattr(&fs);
    test_crypto(&fs, &b);
    test_dir_ops(&fs, &b);
    deltafs_unmount(&fs);

    if (fails) {
        say("DELTAFS TEST: FAIL\n");
        return 1;
    }
    say("DELTAFS TEST: PASS super=1 inode=1 cow=1 journal=1 file=1 acl=1 xattr=1 crypt=1 dir=1\n");
    return 0;
}
