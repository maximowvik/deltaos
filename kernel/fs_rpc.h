#ifndef DELTA_FS_RPC_H
#define DELTA_FS_RPC_H

#include <stdint.h>

/* kernel/fs_rpc.h — RPC между файловым слоем ядра (drivers/filesystem/fs.c)
 * и внешним пользовательским драйвером ФС (exfat, ntfs, ext).
 * Запрос: заголовок FS_RPC_REQ_TYPE, затем пути чанками FS_RPC_PATH_TYPE
 * и данные записи чанками FS_RPC_DATA_TYPE. Ответ приходит чанками
 * FS_RPC_RESP_TYPE в формате fs_rpc_chunk_t. */

#define FS_RPC_REQ_TYPE     0x46530001u
#define FS_RPC_PATH_TYPE    0x46530002u
#define FS_RPC_DATA_TYPE    0x46530003u
#define FS_RPC_RESP_TYPE    0x46530004u

#define FS_RPC_MSG_MAX      512u
#define FS_RPC_CHUNK_HDR    16u
#define FS_RPC_CHUNK_DATA   (FS_RPC_MSG_MAX - FS_RPC_CHUNK_HDR)
#define FS_RPC_MAX_PATH     127u
#define FS_RPC_MAX_DATA     2048u
#define FS_RPC_MAX_RESP     2048u

#define FS_RPC_OP_MOUNT     1u
#define FS_RPC_OP_STAT      2u
#define FS_RPC_OP_LIST      3u
#define FS_RPC_OP_READ      4u
#define FS_RPC_OP_WRITE     5u
#define FS_RPC_OP_MKDIR     6u
#define FS_RPC_OP_UNLINK    7u
#define FS_RPC_OP_RENAME    8u
#define FS_RPC_OP_LABEL     9u

typedef struct fs_rpc_request {
    uint32_t seq;
    uint32_t op;
    uint32_t pid;
    uint32_t drive;
    uint32_t start;
    uint32_t count;
    uint32_t path_len;
    uint32_t path2_len;
    uint32_t data_len;
    uint32_t offset;
    uint32_t arg0;
    uint32_t arg1;
} fs_rpc_request_t;

typedef struct fs_rpc_chunk {
    uint32_t seq;
    int32_t  status;
    uint32_t offset;
    uint32_t total;
} fs_rpc_chunk_t;

/* Fixed response payloads. */
typedef struct fs_rpc_stat {
    uint64_t size;
    uint32_t attrib;
    uint32_t mtime;
    uint32_t is_dir;
    uint32_t reserved;
} fs_rpc_stat_t;

typedef struct fs_rpc_entry {
    uint16_t name_len;
    uint8_t  is_dir;
    uint8_t  reserved;
    uint32_t size;
} fs_rpc_entry_t;

#endif /* DELTA_FS_RPC_H */
