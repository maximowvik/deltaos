#ifndef DELTA_BLOCK_RPC_H
#define DELTA_BLOCK_RPC_H

#include <stdint.h>

/* kernel/block_rpc.h — RPC-протокол между ядром и внешним блочным
 * драйвером (cd-dvd, usb-storage). Ядро кладёт запрос в почтовый ящик
 * процесса драйвера, передаёт данные записи чанками и принимает ответ
 * чанками. */

#define BLOCK_RPC_REQ_TYPE       0x424C0001u
#define BLOCK_RPC_DATA_TYPE      0x424C0003u
#define BLOCK_RPC_RESP_TYPE      0x424C0002u

#define BLOCK_RPC_OP_READ        1u
#define BLOCK_RPC_OP_WRITE       2u
#define BLOCK_RPC_OP_EJECT       3u

#define BLOCK_RPC_MAX_DATA       2048u
#define BLOCK_RPC_MSG_MAX        64u
#define BLOCK_RPC_CHUNK_HDR_SIZE 16u
#define BLOCK_RPC_CHUNK_DATA_MAX (BLOCK_RPC_MSG_MAX - BLOCK_RPC_CHUNK_HDR_SIZE)

typedef struct block_rpc_request {
    uint32_t seq;
    uint32_t op;
    uint32_t pid;
    uint32_t slot;
    uint32_t lba;
    uint32_t count;
} block_rpc_request_t;

typedef struct block_rpc_data_hdr {
    uint32_t seq;
    uint32_t offset;
    uint32_t total;
    uint32_t len;
} block_rpc_data_hdr_t;

typedef struct block_rpc_chunk {
    uint32_t seq;
    int32_t status;
    uint32_t offset;
    uint32_t total;
} block_rpc_chunk_t;

#endif /* DELTA_BLOCK_RPC_H */
