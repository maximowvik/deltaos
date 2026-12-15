#ifndef DELTA_DELTAFS_H
#define DELTA_DELTAFS_H

#include <stdint.h>

/* DeltaFS (TODO 1.7.2): superblock, inode table, CoW allocation and redo journal.
 * TODO 1.7.3: file operations (open/read/write/close), create/delete/truncate,
 * ACL, xattr and AES-256-XTS block encryption layered on the 1.7.2 on-disk
 * format. The inode record stays 128 bytes; the free on-disk reserve (bytes
 * 64..127) now carries the v2 fields below, so existing 1.7.2 images still
 * mount unchanged (zeros == v1 semantics).
 * TODO 1.7.4: directory operations (delta_dir_create/delete/list/change),
 * cwd/relative path resolution and recursive operations (create, delete,
 * walk). Format unchanged: dot entries are not stored on disk, "."/".." are
 * resolved in RAM. */

#define DFS_BLOCK_SIZE        4096u
#define DFS_MAX_BLOCKS        2048u
#define DFS_INODE_SIZE        128u
#define DFS_INODES_PER_BLOCK  32u
#define DFS_NAME_MAX          26u
#define DFS_DIRECT_BLOCKS     8u
#define DFS_MAX_FILE_SIZE     (DFS_DIRECT_BLOCKS * DFS_BLOCK_SIZE)
#define DFS_MAX_DIFFS         8u
#define DFS_MAX_DIFF_BYTES    256u
#define DFS_JOURNAL_SLOTS     15u
#define DFS_JOURNAL_BLOCKS    (1u + DFS_JOURNAL_SLOTS)
#define DFS_BITMAP_BYTES      256u /* 2048 bits */
#define DFS_SB_MAGIC          0x31534644u /* "DFS1" little-endian */
#define DFS_VERSION           0x00000100u
#define DFS_FLAG_COW          0x00000001u
#define DFS_SB_HEADER_BYTES   64u
#define DFS_INODE_FREE        0u
#define DFS_INODE_FILE        1u
#define DFS_INODE_DIR         2u
#define DFS_MODE_READ         4u
#define DFS_MODE_WRITE        2u
#define DFS_MODE_EXEC         1u
#define DFS_TXN_PREPARE       0
#define DFS_TXN_DEFER         1
#define DFS_TXN_FULL          2

/* Inode v2 per-inode dflags (stored in the reserved inode area, offset 68). */
#define DFS_DFLAG_ENCRYPTED   0x0001u
#define DFS_DFLAG_DELETED     0x0002u

/* ACL packed into one 16-bit field (offset 64, 0 == not set -> fall back to
 * classic mode bits). Layout: owner rwx (0..2), group rwx (3..5), other rwx
 * (6..8), mask rwx (9..11), bit 15 marks an active ACL. */
#define DFS_ACL_PRESENT       0x8000u
#define DFS_ACL_OWNER_SHIFT   0u
#define DFS_ACL_GROUP_SHIFT   3u
#define DFS_ACL_OTHER_SHIFT   6u
#define DFS_ACL_MASK_SHIFT    9u
#define DFS_ACL_MAKE(o, g, x, m) \
    ((uint16_t)(DFS_ACL_PRESENT | (((o) & 7u) << DFS_ACL_OWNER_SHIFT) | \
                (((g) & 7u) << DFS_ACL_GROUP_SHIFT) | \
                (((x) & 7u) << DFS_ACL_OTHER_SHIFT) | \
                (((m) & 7u) << DFS_ACL_MASK_SHIFT)))

/* xattr limits. */
#define DFS_XATTR_NAME_MAX    63u
#define DFS_XATTR_VALUE_MAX   512u
#define DFS_XATTR_MAGIC       0x31544158u /* "XAT1" little-endian */
#define DFS_XATTR_HDR_SIZE    16u

/* File open flags. */
#define DFS_O_RDONLY          0u
#define DFS_O_WRONLY          1u
#define DFS_O_RDWR            2u
#define DFS_O_ACCMODE         3u
#define DFS_O_CREAT           0x10u
#define DFS_O_TRUNC           0x20u
#define DFS_O_EXCL            0x40u
#define DFS_O_ENCRYPT         0x80u

#define DFS_MAX_OPEN          16u
#define DFS_CRYPT_KEY_BYTES   64u

/* TODO 1.7.4: directory/cwd limits. */
#define DFS_PATH_MAX          160u
#define DFS_MAX_WALK_DEPTH    16u

#define DFS_OK                0
#define DFS_ERR_IO            (-1)
#define DFS_ERR_INVAL         (-2)
#define DFS_ERR_NOTFOUND      (-3)
#define DFS_ERR_NOSPC         (-4)
#define DFS_ERR_EXIST         (-5)
#define DFS_ERR_NOTDIR        (-6)
#define DFS_ERR_ISDIR         (-7)
#define DFS_ERR_NAMETOOLONG   (-8)
#define DFS_ERR_NOTSUP        (-9)
#define DFS_ERR_CORRUPT       (-10)
#define DFS_ERR_NOKEY         (-11)
#define DFS_ERR_NOTEMPTY      (-12)
#define DFS_ERR_WALK_DEPTH    (-13)

typedef struct deltafs_bdev {
    void *ctx;
    uint32_t block_count;
    int (*read)(void *ctx, uint32_t block, void *buf);
    int (*write)(void *ctx, uint32_t block, const void *buf);
    int (*sync)(void *ctx);
} deltafs_bdev_t;

typedef struct deltafs_inode {
    uint16_t type;
    uint16_t nlink;
    uint16_t mode;
    uint16_t flags;
    uint32_t size;
    uint32_t atime;
    uint32_t mtime;
    uint32_t ctime;
    uint16_t uid;
    uint16_t gid;
    uint32_t blocks[DFS_DIRECT_BLOCKS];
    uint32_t indirect;
    uint16_t acl;         /* v2: packed ACL (DFS_ACL_*), 0 не задан */
    uint16_t xattr_block; /* v2: блок xattr (0 = нет) */
    uint16_t dflags;      /* v2: DFS_DFLAG_* */
    uint16_t pad;         /* выравнивание */
} deltafs_inode_t;

typedef struct deltafs_open_slot {
    uint32_t ino;
    uint16_t refs;
    uint16_t pending_delete;
} deltafs_open_slot_t;

typedef struct deltafs {
    deltafs_bdev_t bdev;
    uint32_t total_blocks;
    uint32_t bitmap_start;
    uint32_t bitmap_blocks;
    uint32_t inode_start;
    uint32_t inode_blocks;
    uint32_t inode_count;
    uint32_t journal_start;
    uint32_t journal_blocks;
    uint32_t data_start;
    uint32_t next_ino;
    uint32_t root_ino;
    uint32_t flags;
    uint32_t journal_committed;
    uint32_t journal_checkpoint;
    deltafs_open_slot_t open_slots[DFS_MAX_OPEN]; /* TODO 1.7.3: unlink-while-open */
    uint8_t crypt_key[DFS_CRYPT_KEY_BYTES];       /* ключ шифрования тома (RAM) */
    uint16_t crypt_key_set;
    uint16_t reserved_pad;
    uint32_t cwd_ino;                             /* TODO 1.7.4: текущий каталог */
    char cwd_path[DFS_PATH_MAX];                  /* канонический путь cwd */
    int mounted;
} deltafs_t;

typedef struct deltafs_diff {
    uint32_t block;
    uint16_t offset;
    uint16_t len;
    uint8_t data[DFS_MAX_DIFF_BYTES];
} deltafs_diff_t;

typedef struct deltafs_txn {
    deltafs_t *fs;
    uint32_t diff_count;
    deltafs_diff_t diffs[DFS_MAX_DIFFS];
} deltafs_txn_t;

typedef void (*deltafs_dir_cb)(const char *name, uint32_t ino,
                               uint16_t type, void *ctx);

int deltafs_format(const deltafs_bdev_t *bdev, uint32_t flags);
int deltafs_probe(const deltafs_bdev_t *bdev);
int deltafs_mount(deltafs_t *fs, const deltafs_bdev_t *bdev);
void deltafs_unmount(deltafs_t *fs);
int deltafs_sync(deltafs_t *fs);
/* Ключ AES-256-XTS (key1||key2) для шифрованных файлов тома; хранится только
 * в RAM (не на диске). NULL/clear сбрасывает ключ. */
void deltafs_set_crypt_key(deltafs_t *fs,
                           const uint8_t key[DFS_CRYPT_KEY_BYTES]);
void deltafs_clear_crypt_key(deltafs_t *fs);

int deltafs_txn_begin(deltafs_t *fs, deltafs_txn_t *txn);
int deltafs_txn_add_diff(deltafs_txn_t *txn, uint32_t block, uint16_t offset,
                         const void *data, uint16_t len);
int deltafs_txn_commit(deltafs_txn_t *txn, int mode);

int deltafs_get_inode(deltafs_t *fs, uint32_t ino, deltafs_inode_t *out);
int deltafs_read(deltafs_t *fs, uint32_t ino, uint32_t offset, void *buf,
                 uint32_t len, uint32_t *out_len);
int deltafs_write(deltafs_t *fs, uint32_t ino, uint32_t offset,
                  const void *buf, uint32_t len);
int deltafs_create(deltafs_t *fs, uint32_t dir_ino, const char *name,
                   uint16_t type, uint16_t mode, uint32_t *out_ino);
int deltafs_lookup(deltafs_t *fs, uint32_t dir_ino, const char *name,
                   uint32_t *out_ino);
int deltafs_lookup_path(deltafs_t *fs, const char *path, uint32_t *out_ino);
int deltafs_readdir(deltafs_t *fs, uint32_t dir_ino, deltafs_dir_cb cb,
                    void *ctx);

/* --- TODO 1.7.3: file operations, ACL, xattr, encryption ---------------- */

/* Дескриптор открытого файла (caller-owned POD, без malloc). */
typedef struct delta_file {
    deltafs_t *fs;
    uint32_t ino;
    uint32_t pos;
    uint32_t size;      /* снимок размера на момент open */
    uint16_t flags;     /* DFS_O_* */
    uint16_t ref;       /* счётчик ссылок в таблице открытия */
    uint16_t open;      /* 1 = активен */
    uint16_t del_queued;/* 1 = unlink при открытом файле; free при close */
    uint8_t has_key;    /* 1 = crypt_key задан */
    uint8_t crypt_key[DFS_CRYPT_KEY_BYTES]; /* AES-256-XTS key1||key2 */
} delta_file_t;

/* Открыть файл по абсолютному пути. dir_ino/uid/gid используются только
 * при DFS_O_CREAT. key — 64 байта AES-256-XTS (key1||key2); обязателен при
 * DFS_O_ENCRYPT, иначе может быть NULL. Возвращает DFS_OK и заполняет f. */
int delta_file_open(deltafs_t *fs, const char *path, uint32_t flags,
                    uint32_t mode, const uint8_t crypt_key[DFS_CRYPT_KEY_BYTES],
                    delta_file_t *f);
int delta_file_read(delta_file_t *f, void *buf, uint32_t len,
                    uint32_t *out_len);
int delta_file_write(delta_file_t *f, const void *buf, uint32_t len,
                     uint32_t *out_len);
int delta_file_close(delta_file_t *f);
int delta_file_truncate(deltafs_t *fs, uint32_t ino, uint32_t size,
                        const uint8_t crypt_key[DFS_CRYPT_KEY_BYTES]);
int delta_file_delete(deltafs_t *fs, const char *path);
int delta_file_seek(delta_file_t *f, uint32_t pos);
uint32_t delta_file_tell(const delta_file_t *f);

/* ACL: чтение/запись упакованного POSIX-подобного ACL inode. */
int deltafs_acl_get(deltafs_t *fs, uint32_t ino, uint16_t *acl_out);
int deltafs_acl_set(deltafs_t *fs, uint32_t ino, uint16_t acl);
/* Проверка доступа (owner/group/other + mask) для uid/gid.
 * want = биты DFS_ACL_OWNER_SHIFT-класса, т.е. rwx в младших трёх битах. */
int deltafs_acl_check(deltafs_t *fs, uint32_t ino, uint32_t uid, uint32_t gid,
                      uint16_t want);

/* xattr. out возвращает фактически прочитанное число байт значения. */
typedef void (*deltafs_xattr_cb)(const char *name, uint16_t value_len,
                                 void *ctx);
int deltafs_xattr_set(deltafs_t *fs, uint32_t ino, const char *name,
                      const void *value, uint16_t vlen);
int deltafs_xattr_get(deltafs_t *fs, uint32_t ino, const char *name,
                      void *out, uint16_t cap, uint16_t *out_len);
int deltafs_xattr_remove(deltafs_t *fs, uint32_t ino, const char *name);
int deltafs_xattr_list(deltafs_t *fs, uint32_t ino, deltafs_xattr_cb cb,
                       void *ctx);

/* --- TODO 1.7.4: directory operations ----------------------------------- */

typedef struct delta_dirent {
    uint32_t ino;
    uint16_t type;                       /* DFS_INODE_FILE / DFS_INODE_DIR */
    uint16_t pad;
    char name[DFS_NAME_MAX + 1];
} delta_dirent_t;

/* Обход дерева: path — путь элемента от переданного корня с ведущим '/'
 * (для root_ino == 1 это абсолютный путь, для поддерева — путь относительно
 * него), depth — глубина от корня (>=1). Возврат 0 — продолжить, ненулевое —
 * остановить обход и вернуть это значение из delta_dir_walk(). */
typedef int (*delta_dir_visit)(const char *path, uint32_t ino, uint16_t type,
                               uint32_t depth, void *ctx);

int deltafs_resolve_path(deltafs_t *fs, const char *path, uint32_t *out_ino);
int delta_dir_create(deltafs_t *fs, uint32_t dir_ino, const char *name,
                     uint32_t *out_ino);
int delta_dir_delete(deltafs_t *fs, uint32_t dir_ino, const char *name);
/* count — общее число записей каталога; в out записывается не более max. */
int delta_dir_list(deltafs_t *fs, uint32_t dir_ino, delta_dirent_t *out,
                   uint32_t max, uint32_t *count);
int delta_dir_change(deltafs_t *fs, const char *path);
uint32_t delta_dir_cwd(const deltafs_t *fs);
const char *delta_dir_cwd_path(const deltafs_t *fs);
int delta_dir_is_empty(deltafs_t *fs, uint32_t dir_ino);

/* Рекурсивные операции. */
int delta_dir_create_recursive(deltafs_t *fs, const char *path,
                               uint32_t *out_ino);
int delta_dir_delete_recursive(deltafs_t *fs, const char *path);
int delta_dir_walk(deltafs_t *fs, uint32_t root_ino, delta_dir_visit visit,
                   void *ctx);

#endif /* DELTA_DELTAFS_H */
